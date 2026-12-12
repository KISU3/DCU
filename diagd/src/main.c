#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define DEFAULT_PORT 47000
#define MAX_COMMAND_BYTES 2

static volatile sig_atomic_t stopping;

static void on_signal(int sig)
{
    (void)sig;
    stopping = 1;
}

static bool valid_command(const unsigned char *data, size_t length)
{
    return length == 1 && data[0] == (unsigned char)'0';
}

static int self_test(void)
{
    const unsigned char zero[] = {'0'};
    const unsigned char two[] = {'0', '1'};
    const unsigned char newline[] = {'0', '\n'};
    if (!valid_command(zero, 1) || valid_command(zero, 0) ||
        valid_command(two, sizeof(two)) ||
        valid_command(newline, sizeof(newline))) {
        fputs("diagd: parser self-test failed\n", stderr);
        return EXIT_FAILURE;
    }
    puts("diagd: parser self-test passed");
    return EXIT_SUCCESS;
}

static int send_text(int fd, const char *text)
{
    size_t left = strlen(text);
    while (left) {
        ssize_t n = send(fd, text, left, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        text += n;
        left -= (size_t)n;
    }
    return 0;
}

static int parse_port(const char *text, unsigned short *port)
{
    char *end = NULL;
    errno = 0;
    long n = strtol(text, &end, 10);
    if (errno || end == text || *end || n < 1 || n > 65535) return -1;
    *port = (unsigned short)n;
    return 0;
}

/* The client must send the command byte and then shutdown(SHUT_WR). */
static int read_command(int fd, unsigned char *data, size_t *length)
{
    struct timeval timeout = {.tv_sec = 3, .tv_usec = 0};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0)
        return -1;
    *length = 0;
    for (;;) {
        unsigned char buffer[16];
        ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return 0;
        for (ssize_t i = 0; i < n; ++i) {
            if (*length >= MAX_COMMAND_BYTES) {
                errno = EMSGSIZE;
                return -1;
            }
            data[(*length)++] = buffer[i];
        }
    }
}

static bool allowed_peer(const struct sockaddr_in *peer, const char *allowed)
{
    char text[INET_ADDRSTRLEN];
    return inet_ntop(AF_INET, &peer->sin_addr, text, sizeof(text)) &&
           strcmp(text, allowed) == 0;
}

static int process_client(int fd, const struct sockaddr_in *peer,
                          const char *allowed, bool dry_run)
{
    unsigned char command[MAX_COMMAND_BYTES];
    size_t length = 0;
    char address[INET_ADDRSTRLEN] = "unknown";
    (void)inet_ntop(AF_INET, &peer->sin_addr, address, sizeof(address));

    if (!allowed_peer(peer, allowed)) {
        fprintf(stderr, "diagd: rejected non-allow-listed client %s\n", address);
        (void)send_text(fd, "REJECTED\n");
        return 0;
    }
    if (read_command(fd, command, &length) < 0 ||
        !valid_command(command, length)) {
        fprintf(stderr, "diagd: rejected invalid command from %s\n", address);
        (void)send_text(fd, "INVALID\n");
        return 0;
    }

    fprintf(stderr, "diagd: full-system reboot command accepted from %s\n", address);
    if (dry_run) {
        fputs("diagd: dry-run; reboot syscall skipped\n", stderr);
        (void)send_text(fd, "DRY-RUN\n");
        return 0;
    }

    (void)send_text(fd, "REBOOTING\n");
    fputs("diagd: invoking full-system reboot\n", stderr);
    if (reboot(RB_AUTOBOOT) < 0) {
        fprintf(stderr, "diagd: reboot failed: %s\n", strerror(errno));
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *bind_ip = getenv("DIAGD_BIND_ADDRESS");
    const char *allowed_ip = getenv("DIAGD_ALLOWED_CLIENT");
    const char *port_text = getenv("DIAGD_PORT");
    const char *dry_text = getenv("DIAGD_DRY_RUN");
    unsigned short port = DEFAULT_PORT;
    /* Fail closed: real reboot requires an explicit build-time authorization. */
    bool dry_run = true;
    struct in_addr parsed;

    if (argc == 2 && strcmp(argv[1], "--self-test") == 0) return self_test();
    if (argc != 1) {
        fprintf(stderr, "usage: %s [--self-test]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (dry_text && strcmp(dry_text, "0") == 0) {
#ifndef DIAGD_ENABLE_REAL_REBOOT
        fputs("diagd: real reboot is disabled in this build; refusing DIAGD_DRY_RUN=0\\n", stderr);
        return EXIT_FAILURE;
#else
        dry_run = false;
#endif
    } else if (dry_text && strcmp(dry_text, "1") != 0) {
        fputs("diagd: DIAGD_DRY_RUN must be 0 or 1\\n", stderr);
        return EXIT_FAILURE;
    }

    if (!bind_ip || !*bind_ip) bind_ip = "0.0.0.0";
    if (!allowed_ip || !*allowed_ip) {
        allowed_ip = "127.0.0.1";
        fputs("diagd: DIAGD_ALLOWED_CLIENT is unset; only loopback clients are allowed\n", stderr);
    } else if (inet_pton(AF_INET, allowed_ip, &parsed) != 1) {
        fputs("diagd: DIAGD_ALLOWED_CLIENT must be an IPv4 address\n", stderr);
        return EXIT_FAILURE;
    }
    if (inet_pton(AF_INET, bind_ip, &parsed) != 1 ||
        (port_text && parse_port(port_text, &port) < 0)) {
        fputs("diagd: invalid bind address or port configuration\n", stderr);
        return EXIT_FAILURE;
    }

    struct sigaction action = {0};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) < 0 ||
        sigaction(SIGINT, &action, NULL) < 0) {
        perror("diagd: sigaction");
        return EXIT_FAILURE;
    }

    int server = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (server < 0) {
        perror("diagd: socket");
        return EXIT_FAILURE;
    }
    int reuse = 1;
    (void)setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    (void)inet_pton(AF_INET, bind_ip, &address.sin_addr);
    if (bind(server, (struct sockaddr *)&address, sizeof(address)) < 0 ||
        listen(server, 8) < 0) {
        perror("diagd: bind/listen");
        close(server);
        return EXIT_FAILURE;
    }

    fprintf(stderr, "diagd: listening on %s:%u; client allow-list configured\n",
            bind_ip, (unsigned int)port);
    if (dry_run) fputs("diagd: DRY RUN enabled; reboot syscall disabled\n", stderr);

    while (!stopping) {
        struct timeval timeout = {.tv_sec = 0, .tv_usec = 500000};
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(server, &read_set);
        int ready = select(server + 1, &read_set, NULL, NULL, &timeout);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("diagd: select");
            break;
        }
        if (ready == 0) continue;

        struct sockaddr_in peer = {0};
        socklen_t peer_len = sizeof(peer);
        int client = accept4(server, (struct sockaddr *)&peer, &peer_len, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EINTR) continue;
            perror("diagd: accept");
            continue;
        }
        (void)process_client(client, &peer, allowed_ip, dry_run);
        close(client);
    }

    close(server);
    fputs("diagd: stopped\n", stderr);
    return EXIT_SUCCESS;
}
