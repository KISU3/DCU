#include "diagd_internal.h"

static pid_t pending_child = -1;



void reap_pending_child(void) {
    if (pending_child <= 0) return;

    int status = 0;
    pid_t result = waitpid(pending_child, &status, WNOHANG);
    if (result == pending_child || (result < 0 && errno == ECHILD))
        pending_child = -1;
}



/* Never block indefinitely while cleaning up a timed-out helper child. */
static int terminate_child_bounded(pid_t pid, int timeout_ms) {
    if (pid <= 0) return 0;

    if (kill(pid, SIGKILL) < 0 && errno != ESRCH) {
        pending_child = pid;
        return -1;
    }

    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) < 0) {
        pending_child = pid;
        return -1;
    }
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    for (;;) {
        int status = 0;
        pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid || (result < 0 && errno == ECHILD))
            return 0;
        if (result < 0 && errno != EINTR) {
            pending_child = pid;
            return -1;
        }

        int wait_ms = remaining_ms(&deadline);
        if (wait_ms <= 0) break;
        (void)poll(NULL, 0, wait_ms > 50 ? 50 : wait_ms);
    }

    pending_child = pid;
    errno = ETIMEDOUT;
    return -1;
}



static int wait_child_bounded(pid_t pid, int *status, int timeout_ms) {
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) < 0) {
        int saved = errno;
        (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
        errno = saved;
        return -1;
    }
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    for (;;) {
        pid_t result = waitpid(pid, status, WNOHANG);
        if (result == pid) return 0;
        if (result < 0) {
            if (errno == EINTR) continue;
            if (errno == ECHILD) return -1;
            int saved = errno;
            (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
            errno = saved;
            return -1;
        }

        int wait_ms = remaining_ms(&deadline);
        if (wait_ms <= 0) break;
        (void)poll(NULL, 0, wait_ms > 50 ? 50 : wait_ms);
    }

    (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
    errno = ETIMEDOUT;
    return -1;
}



int load_reset_reason(void) {
    reset_reason = 0;
    reset_reason_valid = false;

    int p[2] = {-1, -1};
    if (pipe2(p, O_CLOEXEC) < 0) {
        perror("diagd: resetreason helper pipe");
        reset_reason = 0;
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        perror("diagd: resetreason helper fork");
        close(p[0]);
        close(p[1]);
        reset_reason = 0;
        return -1;
    }
    if (pid == 0) {
        if (dup2(p[1], STDOUT_FILENO) < 0) _exit(126);
        close(p[0]); close(p[1]);
        execl(HELPER_PATH, HELPER_PATH, "consume_reset_reason", (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    char result[MAX_LINE] = {0};
    int rr = read_line_timeout(p[0], result, sizeof(result), IO_TIMEOUT_MS, false);
    close(p[0]);
    int status = 0;
    if (rr < 0 || wait_child_bounded(pid, &status, CHILD_EXIT_TIMEOUT_MS) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
        fputs("diagd: resetreason helper failed; using 0\n", stderr); reset_reason = 0; return -1;
    }
    if (!strcmp(result, "RESET_REASON 1")) reset_reason = 1;
    else if (!strcmp(result, "RESET_REASON 0")) reset_reason = 0;
    else {
        fputs("diagd: invalid resetreason helper response; using 0\n", stderr);
        reset_reason = 0;
        return -1;
    }
    reset_reason_valid = true;
    fprintf(stderr, "diagd: resetreason loaded: %d\n", reset_reason);
    return 0;
}


int process_client(int client_fd, const struct sockaddr_in *peer, const char *allow) {
    struct timeval timeout = {.tv_sec = 8};
    (void)setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO,
                     &timeout, sizeof(timeout));

    if (!allowed_peer(peer, allow)) {
        (void)send_all(client_fd, "REJECTED\n", 9);
        fputs("diagd: IP allow-list rejection\n", stderr);
        return -1;
    }

    reap_pending_child();
    if (pending_child > 0) {
        (void)send_all(client_fd, "UNAVAILABLE\n", 12);
        fputs("diagd: previous helper child is still terminating\n", stderr);
        return -1;
    }

    char hello[MAX_LINE];
    if (read_line_timeout(client_fd, hello, sizeof(hello),
                          IO_TIMEOUT_MS, true) < 0 ||
        !valid_hello(hello)) {
        (void)send_all(client_fd, "INVALID\n", 8);
        return -1;
    }

    bool query_reset_reason = strcmp(hello, "DCU1 HELLO GET_RESET_REASON") == 0;
    const char *helper_action = query_reset_reason ? "get_reset_reason" : "reboot";

    int input_pipe[2] = {-1, -1};
    int output_pipe[2] = {-1, -1};
    if (pipe2(input_pipe, O_CLOEXEC) < 0 ||
        pipe2(output_pipe, O_CLOEXEC) < 0) {
        if (input_pipe[0] >= 0) close(input_pipe[0]);
        if (input_pipe[1] >= 0) close(input_pipe[1]);
        if (output_pipe[0] >= 0) close(output_pipe[0]);
        if (output_pipe[1] >= 0) close(output_pipe[1]);
        (void)send_all(client_fd, "UNAVAILABLE\n", 12);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(input_pipe[0]);
        close(input_pipe[1]);
        close(output_pipe[0]);
        close(output_pipe[1]);
        (void)send_all(client_fd, "UNAVAILABLE\n", 12);
        return -1;
    }

    if (pid == 0) {
        if (dup2(input_pipe[0], STDIN_FILENO) < 0 ||
            dup2(output_pipe[1], STDOUT_FILENO) < 0)
            _exit(126);

        close(input_pipe[0]);
        close(input_pipe[1]);
        close(output_pipe[0]);
        close(output_pipe[1]);
        execl(HELPER_PATH, HELPER_PATH, helper_action, (char *)NULL);
        _exit(127);
    }

    close(input_pipe[0]);
    input_pipe[0] = -1;
    close(output_pipe[1]);
    output_pipe[1] = -1;

    char challenge[MAX_LINE] = {0};
    char auth[MAX_LINE] = {0};
    char result[MAX_LINE] = {0};
    bool authenticated_exchange = false;
    int child_status = 0;
    int rc = -1;

    if (read_line_timeout(output_pipe[0], challenge, sizeof(challenge),
                          IO_TIMEOUT_MS, false) == 0 &&
        strncmp(challenge, "DCU1 CHALLENGE ", 15) == 0 &&
        send_all(client_fd, challenge, strlen(challenge)) == 0 &&
        send_all(client_fd, "\n", 1) == 0 &&
        read_line_timeout(client_fd, auth, sizeof(auth),
                          IO_TIMEOUT_MS, true) == 0 &&
        strncmp(auth, "DCU1 AUTH ", 10) == 0 &&
        write_all(input_pipe[1], auth, strlen(auth)) == 0 &&
        write_all(input_pipe[1], "\n", 1) == 0) {
        authenticated_exchange = true;
    }

    close(input_pipe[1]);
    input_pipe[1] = -1;

    bool got_result = authenticated_exchange &&
        read_line_timeout(output_pipe[0], result, sizeof(result),
                          IO_TIMEOUT_MS, false) == 0;
    close(output_pipe[0]);
    output_pipe[0] = -1;

    if (!got_result) {
        (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
        (void)send_all(client_fd, "AUTH-FAILED\n", 12);
        fputs("diagd: helper exchange timed out or failed\n", stderr);
        return -1;
    }

    if (wait_child_bounded(pid, &child_status,
                           CHILD_EXIT_TIMEOUT_MS) < 0) {
        (void)send_all(client_fd, "AUTH-FAILED\n", 12);
        fputs("diagd: helper did not exit within the bounded wait\n", stderr);
        return -1;
    }

    if (!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0 ||
        (query_reset_reason
             ? strcmp(result, "AUTH-OK") != 0
             : (strcmp(result, "DRY-RUN") != 0 &&
                strcmp(result, "REBOOTING") != 0))) {
        (void)send_all(client_fd, "AUTH-FAILED\n", 12);
        fputs("diagd: helper rejected request or exited unsuccessfully\n",
              stderr);
        return -1;
    }

    char response[MAX_LINE];
    const char *client_result = result;
    if (query_reset_reason) {
        (void)snprintf(response, sizeof(response), "RESET_REASON %d", reset_reason);
        client_result = response;
    }
    if (send_all(client_fd, client_result, strlen(client_result)) == 0 &&
        send_all(client_fd, "\n", 1) == 0) {
        rc = 0;
        fputs("diagd: authenticated request processed\n", stderr);
    }
    return rc;
}
