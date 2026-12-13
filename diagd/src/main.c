#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define DEFAULT_PORT 47000
#define HELPER_PATH "/usr/libexec/dcu-diagd-reboot-helper"
#define MAX_LINE 512

static volatile sig_atomic_t stopping;

static void on_signal(int sig)
{
    (void)sig;
    stopping = 1;
}

static int send_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t k = send(fd, p, n, MSG_NOSIGNAL);
        if (k < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += k;
        n -= (size_t)k;
    }
    return 0;
}

static int read_line_fd(int fd, char *out, size_t cap)
{
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        ssize_t k = recv(fd, &c, 1, 0);
        if (k < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (k == 0) return -1;
        if (c == '\n') {
            out[n] = '\0';
            return 0;
        }
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) return -1;
        out[n++] = c;
    }
    return -1;
}

static int read_line_pipe(int fd, char *out, size_t cap)
{
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        ssize_t k = read(fd, &c, 1);
        if (k < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (k == 0) return -1;
        if (c == '\n') {
            out[n] = '\0';
            return 0;
        }
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) return -1;
        out[n++] = c;
    }
    return -1;
}

static int write_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t k = write(fd, p, n);
        if (k < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += k;
        n -= (size_t)k;
    }
    return 0;
}

static bool allowed_peer(const struct sockaddr_in *peer, const char *allow)
{
    char ip[INET_ADDRSTRLEN];
    return inet_ntop(AF_INET, &peer->sin_addr, ip, sizeof(ip)) &&
           strcmp(ip, allow) == 0;
}

static bool valid_hello(const char *line)
{
    return strcmp(line, "DCU1 HELLO") == 0;
}

static int parse_port(const char *s, unsigned short *port)
{
    char *end = NULL;
    errno = 0;
    long n = strtol(s, &end, 10);
    if (errno || end == s || *end || n < 1 || n > 65535) return -1;
    *port = (unsigned short)n;
    return 0;
}

static int process_client(int client_fd, const struct sockaddr_in *peer,
                          const char *allow)
{
    struct timeval timeout = {.tv_sec = 8};
    (void)setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO,
                     &timeout, sizeof(timeout));

    if (!allowed_peer(peer, allow)) {
        (void)send_all(client_fd, "REJECTED\n", 9);
        fputs("diagd: IP allow-list rejection\n", stderr);
        return -1;
    }

    char hello[MAX_LINE];
    if (read_line_fd(client_fd, hello, sizeof(hello)) < 0 ||
        !valid_hello(hello)) {
        (void)send_all(client_fd, "INVALID\n", 8);
        return -1;
    }

    int input_pipe[2];
    int output_pipe[2];
    if (pipe(input_pipe) < 0) {
        (void)send_all(client_fd, "UNAVAILABLE\n", 12);
        return -1;
    }
    if (pipe(output_pipe) < 0) {
        close(input_pipe[0]);
        close(input_pipe[1]);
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
            dup2(output_pipe[1], STDOUT_FILENO) < 0) {
            _exit(126);
        }
        close(input_pipe[0]);
        close(input_pipe[1]);
        close(output_pipe[0]);
        close(output_pipe[1]);
        execl("/usr/bin/sudo", "sudo", "-n", HELPER_PATH, (char *)NULL);
        _exit(127);
    }

    close(input_pipe[0]);
    close(output_pipe[1]);

    char challenge[MAX_LINE];
    char auth[MAX_LINE];
    char result[MAX_LINE];
    int rc = -1;
    bool auth_forwarded = false;

    if (read_line_pipe(output_pipe[0], challenge, sizeof(challenge)) == 0 &&
        strncmp(challenge, "DCU1 CHALLENGE ", 15) == 0 &&
        send_all(client_fd, challenge, strlen(challenge)) == 0 &&
        send_all(client_fd, "\n", 1) == 0 &&
        read_line_fd(client_fd, auth, sizeof(auth)) == 0 &&
        strncmp(auth, "DCU1 AUTH ", 10) == 0 &&
        write_all(input_pipe[1], auth, strlen(auth)) == 0 &&
        write_all(input_pipe[1], "\n", 1) == 0) {
        auth_forwarded = true;
    }

    close(input_pipe[1]);

    if (auth_forwarded &&
        read_line_pipe(output_pipe[0], result, sizeof(result)) == 0) {
        if (send_all(client_fd, result, strlen(result)) == 0 &&
            send_all(client_fd, "\n", 1) == 0 &&
            (!strcmp(result, "DRY-RUN") || !strcmp(result, "REBOOTING"))) {
            rc = 0;
        }
    } else {
        (void)send_all(client_fd, "AUTH-FAILED\n", 12);
    }

    close(output_pipe[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        status = -1;
        break;
    }

    if (rc < 0) {
        fputs("diagd: authentication/helper failure\n", stderr);
    } else {
        fputs("diagd: authenticated request processed\n", stderr);
    }
    return rc;
}

int main(int argc, char **argv)
{
    const char *bind_address = getenv("DIAGD_BIND_ADDRESS");
    const char *allowed_client = getenv("DIAGD_ALLOWED_CLIENT");
    const char *port_text = getenv("DIAGD_PORT");
    unsigned short port = DEFAULT_PORT;
    struct in_addr parsed_address;

    if (argc == 2 && !strcmp(argv[1], "--self-test")) {
        unsigned short parsed_port = 0;
        bool ok = valid_hello("DCU1 HELLO") &&
                  !valid_hello("DCU1 HELLO extra") &&
                  parse_port("1", &parsed_port) == 0 && parsed_port == 1 &&
                  parse_port("65535", &parsed_port) == 0 &&
                  parsed_port == 65535 &&
                  parse_port("0", &parsed_port) < 0 &&
                  parse_port("65536", &parsed_port) < 0 &&
                  parse_port("47000x", &parsed_port) < 0;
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

    fprintf(stderr, "diagd: authenticated listener on %s:%u\n",
            bind_address, port);

    while (!stopping) {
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
