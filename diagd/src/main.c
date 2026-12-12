#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define DEFAULT_PORT 47000
#define KEY_BYTES 32
#define HEX_BYTES (KEY_BYTES * 2)
#define LINE_BYTES 128
#define AUTH_PREFIX "DCU-REBOOT-V1\n"

static volatile sig_atomic_t stopping;

static void on_signal(int sig)
{
    (void)sig;
    stopping = 1;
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
        if (n == 0) return -1;
        text += n;
        left -= (size_t)n;
    }
    return 0;
}

static int read_line(int fd, char *out, size_t capacity)
{
    struct timeval timeout = {.tv_sec = 5, .tv_usec = 0};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0)
        return -1;

    size_t used = 0;
    while (used + 1 < capacity) {
        unsigned char ch;
        ssize_t n = recv(fd, &ch, 1, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = ECONNRESET;
            return -1;
        }
        if (ch == '\n') {
            out[used] = '\0';
            if (used > 0 && out[used - 1] == '\r') out[used - 1] = '\0';
            return 0;
        }
        if (ch < 0x20 || ch > 0x7e) {
            errno = EPROTO;
            return -1;
        }
        out[used++] = (char)ch;
    }
    errno = EMSGSIZE;
    return -1;
}

static int hex_value(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static int decode_hex(const char *text, unsigned char *out, size_t bytes)
{
    if (strlen(text) != bytes * 2) return -1;
    for (size_t i = 0; i < bytes; ++i) {
        int hi = hex_value(text[i * 2]);
        int lo = hex_value(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return 0;
}

static void encode_hex(const unsigned char *data, size_t bytes, char *out)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < bytes; ++i) {
        out[i * 2] = digits[data[i] >> 4];
        out[i * 2 + 1] = digits[data[i] & 0x0f];
    }
    out[bytes * 2] = '\0';
}

/* Key file must be a regular file owned by diagd's effective user, with no
 * group/other permissions. Symlinks and oversized/non-hex files are rejected. */
static int load_key(const char *path, unsigned char key[KEY_BYTES])
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;

    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) ||
        st.st_uid != geteuid() || (st.st_mode & 0077) != 0) {
        close(fd);
        errno = EPERM;
        return -1;
    }

    char text[HEX_BYTES + 3];
    ssize_t n = read(fd, text, sizeof(text) - 1);
    int saved = errno;
    close(fd);
    errno = saved;
    if (n < 0) return -1;
    text[n] = '\0';
    while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r')) text[--n] = '\0';
    if (n != HEX_BYTES || decode_hex(text, key, KEY_BYTES) < 0) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int calculate_mac(const unsigned char key[KEY_BYTES],
                         const char *nonce_hex, unsigned char mac[EVP_MAX_MD_SIZE],
                         unsigned int *mac_len)
{
    char message[sizeof(AUTH_PREFIX) + HEX_BYTES];
    const size_t prefix_len = sizeof(AUTH_PREFIX) - 1;
    memcpy(message, AUTH_PREFIX, prefix_len);
    memcpy(message + prefix_len, nonce_hex, HEX_BYTES);
    return HMAC(EVP_sha256(), key, KEY_BYTES,
                (const unsigned char *)message, prefix_len + HEX_BYTES,
                mac, mac_len) ? 0 : -1;
}

static bool allowed_peer(const struct sockaddr_in *peer, const char *allowed)
{
    char text[INET_ADDRSTRLEN];
    return inet_ntop(AF_INET, &peer->sin_addr, text, sizeof(text)) &&
           strcmp(text, allowed) == 0;
}

static int run_reboot_helper(void)
{
    pid_t child = fork();
    if (child < 0) return -1;
    if (child == 0) {
        execl("/usr/bin/sudo", "sudo", "-n", "/usr/bin/systemctl",
              "start", "dcu-reboot.service", (char *)NULL);
        _exit(127);
    }

    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        errno = EACCES;
        return -1;
    }
    return 0;
}

static int process_client(int fd, const struct sockaddr_in *peer,
                          const char *allowed, const unsigned char key[KEY_BYTES],
                          bool dry_run)
{
    char address[INET_ADDRSTRLEN] = "unknown";
    char nonce_hex[HEX_BYTES + 1];
    char challenge[sizeof("CHALLENGE ") + HEX_BYTES + 1];
    char response[LINE_BYTES];
    char supplied_hex[HEX_BYTES + 1];
    unsigned char nonce[KEY_BYTES];
    unsigned char expected[EVP_MAX_MD_SIZE];
    unsigned char supplied[KEY_BYTES];
    unsigned int expected_len = 0;
    (void)inet_ntop(AF_INET, &peer->sin_addr, address, sizeof(address));

    if (!allowed_peer(peer, allowed)) {
        fprintf(stderr, "diagd: rejected non-allow-listed client %s\n", address);
        (void)send_text(fd, "REJECTED\n");
        return 0;
    }

    if (RAND_bytes(nonce, sizeof(nonce)) != 1) {
        fputs("diagd: secure nonce generation failed\n", stderr);
        (void)send_text(fd, "ERROR\n");
        return -1;
    }
    encode_hex(nonce, sizeof(nonce), nonce_hex);
    (void)snprintf(challenge, sizeof(challenge), "CHALLENGE %s\n", nonce_hex);
    if (send_text(fd, challenge) < 0 || read_line(fd, response, sizeof(response)) < 0) {
        fprintf(stderr, "diagd: incomplete authentication exchange from %s\n", address);
        return 0;
    }

    if (strncmp(response, "REBOOT ", 7) != 0 ||
        strlen(response + 7) != HEX_BYTES ||
        decode_hex(response + 7, supplied, sizeof(supplied)) < 0 ||
        calculate_mac(key, nonce_hex, expected, &expected_len) < 0 ||
        expected_len != KEY_BYTES ||
        CRYPTO_memcmp(expected, supplied, KEY_BYTES) != 0) {
        fprintf(stderr, "diagd: authentication rejected for %s\n", address);
        (void)send_text(fd, "REJECTED\n");
        return 0;
    }

    fprintf(stderr, "diagd: authenticated reboot request from %s\n", address);
    OPENSSL_cleanse(expected, sizeof(expected));
    OPENSSL_cleanse(supplied, sizeof(supplied));
    OPENSSL_cleanse(nonce, sizeof(nonce));

    if (dry_run) {
        fputs("diagd: authenticated dry-run; reboot helper not invoked\n", stderr);
        (void)send_text(fd, "AUTHENTICATED-DRY-RUN\n");
        return 0;
    }

    if (run_reboot_helper() < 0) {
        fprintf(stderr, "diagd: reboot helper failed: %s\n", strerror(errno));
        (void)send_text(fd, "HELPER-FAILED\n");
        return -1;
    }
    fputs("diagd: reboot helper accepted the request\n", stderr);
    (void)send_text(fd, "REBOOTING\n");
    return 0;
}

static int parse_port(const char *text, unsigned short *port)
{
    char *end = NULL;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end || value < 1 || value > 65535) return -1;
    *port = (unsigned short)value;
    return 0;
}

static int self_test(void)
{
    unsigned char key[KEY_BYTES] = {0};
    unsigned char mac[EVP_MAX_MD_SIZE];
    unsigned int mac_len = 0;
    char nonce[HEX_BYTES + 1];
    memset(nonce, 'a', HEX_BYTES);
    nonce[HEX_BYTES] = '\0';
    if (calculate_mac(key, nonce, mac, &mac_len) < 0 || mac_len != KEY_BYTES) {
        fputs("diagd: HMAC self-test failed\n", stderr);
        return EXIT_FAILURE;
    }
    puts("diagd: HMAC self-test passed");
    return EXIT_SUCCESS;
}

int main(int argc, char **argv)
{
    const char *bind_ip = getenv("DIAGD_BIND_ADDRESS");
    const char *allowed_ip = getenv("DIAGD_ALLOWED_CLIENT");
    const char *port_text = getenv("DIAGD_PORT");
    const char *dry_text = getenv("DIAGD_DRY_RUN");
    const char *key_path = getenv("DIAGD_HMAC_KEY_FILE");
    unsigned short port = DEFAULT_PORT;
    bool dry_run = true;
    struct in_addr parsed;
    unsigned char key[KEY_BYTES];

    if (argc == 2 && strcmp(argv[1], "--self-test") == 0) return self_test();
    if (argc != 1) {
        fprintf(stderr, "usage: %s [--self-test]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (!key_path || !*key_path) key_path = "/etc/dcu/diagd.key";
    if (load_key(key_path, key) < 0) {
        fprintf(stderr, "diagd: cannot load protected HMAC key file %s: %s\n",
                key_path, strerror(errno));
        return EXIT_FAILURE;
    }

    if (dry_text && strcmp(dry_text, "0") == 0) {
#ifndef DIAGD_ENABLE_REAL_REBOOT
        fputs("diagd: real reboot helper is disabled in this build; refusing DIAGD_DRY_RUN=0\n", stderr);
        OPENSSL_cleanse(key, sizeof(key));
        return EXIT_FAILURE;
#else
        dry_run = false;
#endif
    } else if (dry_text && strcmp(dry_text, "1") != 0) {
        fputs("diagd: DIAGD_DRY_RUN must be 0 or 1\n", stderr);
        OPENSSL_cleanse(key, sizeof(key));
        return EXIT_FAILURE;
    }

    if (!bind_ip || !*bind_ip) bind_ip = "0.0.0.0";
    if (!allowed_ip || !*allowed_ip) {
        allowed_ip = "127.0.0.1";
        fputs("diagd: DIAGD_ALLOWED_CLIENT is unset; only loopback clients are allowed\n", stderr);
    } else if (inet_pton(AF_INET, allowed_ip, &parsed) != 1) {
        fputs("diagd: DIAGD_ALLOWED_CLIENT must be an IPv4 address\n", stderr);
        OPENSSL_cleanse(key, sizeof(key));
        return EXIT_FAILURE;
    }
    if (inet_pton(AF_INET, bind_ip, &parsed) != 1 ||
        (port_text && parse_port(port_text, &port) < 0)) {
        fputs("diagd: invalid bind address or port configuration\n", stderr);
        OPENSSL_cleanse(key, sizeof(key));
        return EXIT_FAILURE;
    }

    struct sigaction action = {0};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) < 0 ||
        sigaction(SIGINT, &action, NULL) < 0) {
        perror("diagd: sigaction");
        OPENSSL_cleanse(key, sizeof(key));
        return EXIT_FAILURE;
    }

    int server = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (server < 0) {
        perror("diagd: socket");
        OPENSSL_cleanse(key, sizeof(key));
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
        OPENSSL_cleanse(key, sizeof(key));
        return EXIT_FAILURE;
    }

    fprintf(stderr, "diagd: listening on %s:%u; HMAC-SHA256 authentication enabled\n",
            bind_ip, (unsigned int)port);
    if (dry_run) fputs("diagd: DRY RUN enabled; reboot helper disabled\n", stderr);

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
        (void)process_client(client, &peer, allowed_ip, key, dry_run);
        close(client);
    }

    close(server);
    OPENSSL_cleanse(key, sizeof(key));
    fputs("diagd: stopped\n", stderr);
    return EXIT_SUCCESS;
}
