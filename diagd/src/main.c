#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_PORT 47000
#ifndef HELPER_PATH
#define HELPER_PATH "/usr/libexec/dcu-diagd-reboot-helper"
#endif
#define MAX_LINE 512
#define IO_TIMEOUT_MS 8000
#define CHILD_EXIT_TIMEOUT_MS 1000

static volatile sig_atomic_t stopping;
static int reset_reason;
static bool reset_reason_valid;

#define RESET_REASON_FILE "/var/lib/dcu-resetreason/resetreason"

static int load_reset_reason(void);

static void on_signal(int sig) {
    (void)sig;
    stopping = 1;
}

static int send_all(int fd, const char *data, size_t len) {
    while (len > 0) {
        ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = EPIPE;
            return -1;
        }
        data += n;
        len -= (size_t)n;
    }
    return 0;
}

static int remaining_ms(const struct timespec *deadline) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return -1;

    long long ms = (long long)(deadline->tv_sec - now.tv_sec) * 1000LL +
                   (deadline->tv_nsec - now.tv_nsec) / 1000000LL;
    if (ms <= 0) return 0;
    if (ms > 2147483647LL) return 2147483647;
    return (int)ms;
}

static int read_line_timeout(int fd, char *out, size_t cap, int timeout_ms, bool socket_fd) {
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) < 0) return -1;
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    size_t used = 0;
    while (used + 1 < cap) {
        int wait_ms = remaining_ms(&deadline);
        if (wait_ms <= 0) {
            errno = ETIMEDOUT;
            return -1;
        }

        struct pollfd pfd = {.fd = fd, .events = POLLIN | POLLHUP};
        int ready;
        do {
            ready = poll(&pfd, 1, wait_ms);
        } while (ready < 0 && errno == EINTR);
        if (ready <= 0) {
            if (ready == 0) errno = ETIMEDOUT;
            return -1;
        }
        if (pfd.revents & (POLLERR | POLLNVAL)) {
            errno = EIO;
            return -1;
        }

        char c;
        ssize_t n = socket_fd ? recv(fd, &c, 1, 0) : read(fd, &c, 1);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            return -1;
        }
        if (n == 0) {
            errno = EPIPE;
            return -1;
        }
        if (c == '\n') {
            out[used] = '\0';
            return 0;
        }
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) {
            errno = EINVAL;
            return -1;
        }
        out[used++] = c;
    }

    errno = EMSGSIZE;
    return -1;
}

static int write_all(int fd, const char *data, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, data, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        data += n;
        len -= (size_t)n;
    }
    return 0;
}

static bool allowed_peer(const struct sockaddr_in *peer, const char *allow) {
    char ip[INET_ADDRSTRLEN];
    return inet_ntop(AF_INET, &peer->sin_addr, ip, sizeof(ip)) &&
           strcmp(ip, allow) == 0;
}

static bool valid_hello(const char *line) {
    return strcmp(line, "DCU1 HELLO") == 0 ||
           strcmp(line, "DCU1 HELLO GET_RESET_REASON") == 0;
}

static int parse_port(const char *text, unsigned short *port) {
    if (!text || !*text) return -1;
    for (const char *p = text; *p; ++p) {
        if (*p < '0' || *p > '9') return -1;
    }

    errno = 0;
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end || value < 1 || value > 65535)
        return -1;

    *port = (unsigned short)value;
    return 0;
}

static pid_t pending_child = -1;

static void reap_pending_child(void) {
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

static int load_reset_reason(void) {
    reset_reason = 0;
    reset_reason_valid = false;

    int p[2] = {-1, -1};
    if (pipe2(p, O_CLOEXEC) < 0) { perror("diagd: resetreason helper pipe"); reset_reason = 0; return -1; }
    pid_t pid = fork();
    if (pid < 0) { perror("diagd: resetreason helper fork"); close(p[0]); close(p[1]); reset_reason = 0; return -1; }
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
    else { fputs("diagd: invalid resetreason helper response; using 0\n", stderr); reset_reason = 0; return -1; }
    reset_reason_valid = true;
    fprintf(stderr, "diagd: resetreason loaded: %d\n", reset_reason);
    return 0;
}
static int process_client(int client_fd, const struct sockaddr_in *peer, const char *allow) {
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

int main(int argc, char **argv) {
    const char *bind_address = getenv("DIAGD_BIND_ADDRESS");
    const char *allowed_client = getenv("DIAGD_ALLOWED_CLIENT");
    const char *port_text = getenv("DIAGD_PORT");
    unsigned short port = DEFAULT_PORT;
    struct in_addr parsed_address;

    if (argc == 2 && !strcmp(argv[1], "--self-test")) {
        unsigned short parsed_port = 0;
        bool ok = valid_hello("DCU1 HELLO") &&
                  valid_hello("DCU1 HELLO GET_RESET_REASON") &&
                  !valid_hello("DCU1 HELLO extra") &&
                  parse_port("1", &parsed_port) == 0 && parsed_port == 1 &&
                  parse_port("65535", &parsed_port) == 0 &&
                  parsed_port == 65535 &&
                  parse_port("0", &parsed_port) < 0 &&
                  parse_port("65536", &parsed_port) < 0 &&
                  parse_port("47000x", &parsed_port) < 0 &&
                  parse_port(" 47000", &parsed_port) < 0;
        puts(ok ? "diagd: protocol self-test passed"
                : "diagd: protocol self-test failed");
        return ok ? 0 : 1;
    }
    if (argc != 1) return 1;

    if (!bind_address || !*bind_address) bind_address = "0.0.0.0";
    if (!allowed_client || !*allowed_client) {
        allowed_client = "127.0.0.1";
        fputs("diagd: allow-list unset; loopback only\n", stderr);
    }

    if (inet_pton(AF_INET, bind_address, &parsed_address) != 1 ||
        inet_pton(AF_INET, allowed_client, &parsed_address) != 1 ||
        (port_text && parse_port(port_text, &port) < 0)) {
        fputs("diagd: invalid network configuration\n", stderr);
        return 1;
    }

    struct sigaction action = {0};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    (void)sigaction(SIGTERM, &action, NULL);
    (void)sigaction(SIGINT, &action, NULL);
    (void)signal(SIGPIPE, SIG_IGN);

    int server_fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (server_fd < 0) {
        perror("socket");
        return 1;
    }

    int one = 1;
    (void)setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    (void)inet_pton(AF_INET, bind_address, &address.sin_addr);

    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
        listen(server_fd, 8) < 0) {
        perror("bind/listen");
        close(server_fd);
        return 1;
    }

    /*
     * Keep the one-shot marker until an instance has a working listener.
     * launchd may restart diagd while network addresses are still coming up.
     */
    (void)load_reset_reason();
    if (!reset_reason_valid) {
        fputs("diagd: resetreason unavailable; continuing with default 0\n",
              stderr);
    }

    fprintf(stderr, "diagd: authenticated listener on %s:%u\n",
            bind_address, port);

    while (!stopping) {
        reap_pending_child();

        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(server_fd, &read_set);
        struct timeval interval = {.tv_usec = 500000};
        int ready = select(server_fd + 1, &read_set, NULL, NULL, &interval);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0) continue;

        struct sockaddr_in peer = {0};
        socklen_t peer_length = sizeof(peer);
        int client_fd = accept4(server_fd, (struct sockaddr *)&peer,
                                &peer_length, SOCK_CLOEXEC);
        if (client_fd < 0) continue;
        (void)process_client(client_fd, &peer, allowed_client);
        close(client_fd);
    }

    close(server_fd);
    fputs("diagd: stopped\n", stderr);
    return 0;
}
