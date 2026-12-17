#include "diagd_internal.h"

static pid_t pending_child = -1;

void reap_pending_child(void) {
    int status = 0;
    pid_t result = -1;

    if (pending_child > 0) {
        result = waitpid(pending_child, &status, WNOHANG);
        if (result == pending_child || (result < 0 && errno == ECHILD)) {
            pending_child = -1;
        }
    }
}

/* Never block indefinitely while cleaning up a timed-out helper child. */
static int terminate_child_bounded(pid_t pid, int timeout_ms) {
    struct timespec deadline;
    int status = 0;
    pid_t child_result = -1;
    int wait_ms = 0;
    int result = -1;

    if (pid <= 0) {
        result = 0;
        goto out;
    }

    if (kill(pid, SIGKILL) < 0 && errno != ESRCH) {
        pending_child = pid;
        goto out;
    }

    if (clock_gettime(CLOCK_MONOTONIC, &deadline) < 0) {
        pending_child = pid;
        goto out;
    }
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    for (;;) {
        child_result = waitpid(pid, &status, WNOHANG);
        if (child_result == pid ||
            (child_result < 0 && errno == ECHILD)) {
            result = 0;
            goto out;
        }
        if (child_result < 0 && errno != EINTR) {
            pending_child = pid;
            goto out;
        }

        wait_ms = remaining_ms(&deadline);
        if (wait_ms <= 0) {
            break;
        }
        (void)poll(NULL, 0, wait_ms > 50 ? 50 : wait_ms);
    }

    pending_child = pid;
    errno = ETIMEDOUT;

out:
    return result;
}

static int wait_child_bounded(pid_t pid, int *status, int timeout_ms) {
    struct timespec deadline;
    int saved_errno = 0;
    pid_t child_result = -1;
    int wait_ms = 0;
    int result = -1;

    if (clock_gettime(CLOCK_MONOTONIC, &deadline) < 0) {
        saved_errno = errno;
        (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
        errno = saved_errno;
        goto out;
    }
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    for (;;) {
        child_result = waitpid(pid, status, WNOHANG);
        if (child_result == pid) {
            result = 0;
            goto out;
        }
        if (child_result < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == ECHILD) {
                goto out;
            }
            saved_errno = errno;
            (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
            errno = saved_errno;
            goto out;
        }

        wait_ms = remaining_ms(&deadline);
        if (wait_ms <= 0) {
            break;
        }
        (void)poll(NULL, 0, wait_ms > 50 ? 50 : wait_ms);
    }

    (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
    errno = ETIMEDOUT;

out:
    return result;
}

int load_reset_reason(void) {
    int pipes[2] = {-1, -1};
    pid_t pid = -1;
    char response[MAX_LINE] = {0};
    int read_result = -1;
    int status = 0;
    int result = -1;

    reset_reason = 0;
    reset_reason_valid = false;

    if (pipe2(pipes, O_CLOEXEC) < 0) {
        perror("diagd: resetreason helper pipe");
        goto out;
    }

    pid = fork();
    if (pid < 0) {
        perror("diagd: resetreason helper fork");
        goto out;
    }
    if (pid == 0) {
        if (dup2(pipes[1], STDOUT_FILENO) < 0) {
            _exit(126);
        }
        close(pipes[0]);
        close(pipes[1]);
        execl(HELPER_PATH, HELPER_PATH, "consume_reset_reason", (char *)NULL);
        _exit(127);
    }

    close(pipes[1]);
    pipes[1] = -1;
    read_result = read_line_timeout(pipes[0], response, sizeof(response),
                                    IO_TIMEOUT_MS, false);
    close(pipes[0]);
    pipes[0] = -1;

    if (read_result < 0 ||
        wait_child_bounded(pid, &status, CHILD_EXIT_TIMEOUT_MS) < 0 ||
        !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
        fputs("diagd: resetreason helper failed; using 0\n", stderr);
        goto out;
    }

    if (strcmp(response, "RESET_REASON 1") == 0) {
        reset_reason = 1;
    } else if (strcmp(response, "RESET_REASON 0") == 0) {
        reset_reason = 0;
    } else {
        fputs("diagd: invalid resetreason helper response; using 0\n", stderr);
        goto out;
    }

    reset_reason_valid = true;
    fprintf(stderr, "diagd: resetreason loaded: %d\n", reset_reason);
    result = 0;

out:
    if (pipes[0] >= 0) {
        close(pipes[0]);
    }
    if (pipes[1] >= 0) {
        close(pipes[1]);
    }
    return result;
}

int process_client(int client_fd, const struct sockaddr_in *peer, const char *allow) {
    struct timeval timeout = {.tv_sec = 8};
    char hello[MAX_LINE] = {0};
    bool query_reset_reason = false;
    const char *helper_action = NULL;
    int input_pipe[2] = {-1, -1};
    int output_pipe[2] = {-1, -1};
    pid_t pid = -1;
    bool child_started = false;
    bool child_reaped = false;
    char challenge[MAX_LINE] = {0};
    char auth[MAX_LINE] = {0};
    char helper_result[MAX_LINE] = {0};
    bool authenticated_exchange = false;
    bool got_result = false;
    int child_status = 0;
    char response[MAX_LINE] = {0};
    const char *client_result = helper_result;
    int result = -1;

    (void)setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO,
                     &timeout, sizeof(timeout));

    if (!allowed_peer(peer, allow)) {
        (void)send_all(client_fd, "REJECTED\n", 9);
        fputs("diagd: IP allow-list rejection\n", stderr);
        goto out;
    }

    reap_pending_child();
    if (pending_child > 0) {
        (void)send_all(client_fd, "UNAVAILABLE\n", 12);
        fputs("diagd: previous helper child is still terminating\n", stderr);
        goto out;
    }

    if (read_line_timeout(client_fd, hello, sizeof(hello),
                          IO_TIMEOUT_MS, true) < 0 ||
        !valid_hello(hello)) {
        (void)send_all(client_fd, "INVALID\n", 8);
        goto out;
    }

    query_reset_reason = strcmp(hello, "DCU1 HELLO GET_RESET_REASON") == 0;
    helper_action = query_reset_reason ? "get_reset_reason" : "reboot";

    if (pipe2(input_pipe, O_CLOEXEC) < 0 ||
        pipe2(output_pipe, O_CLOEXEC) < 0) {
        (void)send_all(client_fd, "UNAVAILABLE\n", 12);
        goto out;
    }

    pid = fork();
    if (pid < 0) {
        (void)send_all(client_fd, "UNAVAILABLE\n", 12);
        goto out;
    }
    if (pid == 0) {
        if (dup2(input_pipe[0], STDIN_FILENO) < 0 ||
            dup2(output_pipe[1], STDOUT_FILENO) < 0) {
            _exit(126);
        }
        close(input_pipe[0]);
        close(input_pipe[1]);
        close(output_pipe[0]);
        close(output_pipe[1]);
        execl(HELPER_PATH, HELPER_PATH, helper_action, (char *)NULL);
        _exit(127);
    }
    child_started = true;

    close(input_pipe[0]);
    input_pipe[0] = -1;
    close(output_pipe[1]);
    output_pipe[1] = -1;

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

    got_result = authenticated_exchange &&
        read_line_timeout(output_pipe[0], helper_result,
                          sizeof(helper_result), IO_TIMEOUT_MS, false) == 0;
    close(output_pipe[0]);
    output_pipe[0] = -1;

    if (!got_result) {
        (void)send_all(client_fd, "AUTH-FAILED\n", 12);
        fputs("diagd: helper exchange timed out or failed\n", stderr);
        goto out;
    }

    if (wait_child_bounded(pid, &child_status, CHILD_EXIT_TIMEOUT_MS) < 0) {
        (void)send_all(client_fd, "AUTH-FAILED\n", 12);
        fputs("diagd: helper did not exit within the bounded wait\n", stderr);
        goto out;
    }
    child_reaped = true;

    if (!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0 ||
        (query_reset_reason
             ? strcmp(helper_result, "AUTH-OK") != 0
             : (strcmp(helper_result, "DRY-RUN") != 0 &&
                strcmp(helper_result, "REBOOTING") != 0))) {
        (void)send_all(client_fd, "AUTH-FAILED\n", 12);
        fputs("diagd: helper rejected request or exited unsuccessfully\n",
              stderr);
        goto out;
    }

    if (query_reset_reason) {
        (void)snprintf(response, sizeof(response), "RESET_REASON %d",
                       reset_reason);
        client_result = response;
    }
    if (send_all(client_fd, client_result, strlen(client_result)) == 0 &&
        send_all(client_fd, "\n", 1) == 0) {
        result = 0;
        fputs("diagd: authenticated request processed\n", stderr);
    }

out:
    if (input_pipe[0] >= 0) {
        close(input_pipe[0]);
    }
    if (input_pipe[1] >= 0) {
        close(input_pipe[1]);
    }
    if (output_pipe[0] >= 0) {
        close(output_pipe[0]);
    }
    if (output_pipe[1] >= 0) {
        close(output_pipe[1]);
    }
    if (child_started && !child_reaped) {
        (void)terminate_child_bounded(pid, CHILD_EXIT_TIMEOUT_MS);
    }
    return result;
}
