#include "diagd_internal.h"

volatile sig_atomic_t stopping;
int reset_reason;
bool reset_reason_valid;

static void on_signal(int sig) {
    (void)sig;
    stopping = 1;
}

int main(int argc, char **argv) {
    const char *bind_address = getenv("DIAGD_BIND_ADDRESS");
    const char *allowed_client = getenv("DIAGD_ALLOWED_CLIENT");
    const char *port_text = getenv("DIAGD_PORT");
    unsigned short port = DEFAULT_PORT;
    unsigned short parsed_port = 0;
    struct in_addr parsed_address;
    bool ok = false;
    struct sigaction action = {0};
    int server_fd = -1;
    int one = 1;
    struct sockaddr_in address = {0};
    fd_set read_set;
    struct timeval interval;
    int ready;
    struct sockaddr_in peer;
    socklen_t peer_length;
    int client_fd;
    size_t event_index;
    uint64_t expirations;
    int result = EXIT_FAILURE;

    if (argc == 2 && strcmp(argv[1], "--self-test") == 0) {
        ok = valid_hello("DCU1 HELLO") &&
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
        result = ok ? EXIT_SUCCESS : EXIT_FAILURE;
        goto out;
    }
    if (argc != 1) {
        goto out;
    }

    if (bind_address == NULL || *bind_address == '\0') {
        bind_address = "0.0.0.0";
    }
    if (allowed_client == NULL || *allowed_client == '\0') {
        allowed_client = "127.0.0.1";
        fputs("diagd: allow-list unset; loopback only\n", stderr);
    }

    if (inet_pton(AF_INET, bind_address, &parsed_address) != 1 ||
        inet_pton(AF_INET, allowed_client, &parsed_address) != 1 ||
        (port_text != NULL && parse_port(port_text, &port) < 0)) {
        fputs("diagd: invalid network configuration\n", stderr);
        goto out;
    }

    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    (void)sigaction(SIGTERM, &action, NULL);
    (void)sigaction(SIGINT, &action, NULL);
    (void)signal(SIGPIPE, SIG_IGN);

    server_fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (server_fd < 0) {
        perror("socket");
        goto out;
    }

    (void)setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    (void)inet_pton(AF_INET, bind_address, &address.sin_addr);

    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
        listen(server_fd, 8) < 0) {
        perror("bind/listen");
        goto out;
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

        FD_ZERO(&read_set);
        FD_SET(server_fd, &read_set);
        interval.tv_sec = 0;
        interval.tv_usec = 500000;
        ready = select(server_fd + 1, &read_set, NULL, NULL, &interval);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ready == 0) {
            continue;
        }

        memset(&peer, 0, sizeof(peer));
        peer_length = sizeof(peer);
        client_fd = accept4(server_fd, (struct sockaddr *)&peer,
                            &peer_length, SOCK_CLOEXEC);
        if (client_fd < 0) {
            continue;
        }
        (void)process_client(client_fd, &peer, allowed_client);
        close(client_fd);
    }

    fputs("diagd: stopped\n", stderr);
    result = EXIT_SUCCESS;

out:
    if (server_fd >= 0) {
        close(server_fd);
    }
    return result;
}
