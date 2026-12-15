#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <sys/reboot.h>
#include <linux/reboot.h>

#ifndef SECRET_FILE
#define SECRET_FILE "/etc/dcu/diagd.key"
#endif
#ifndef REPLAY_DIR
#define REPLAY_DIR "/var/lib/dcu-diagd"
#endif
#define REPLAY_NAME "nonces"
#define LOCK_NAME "nonces.lock"
#define CLIENT_ID "windows-admin"
#ifndef DCU_RESET_REASON_DIR
#define DCU_RESET_REASON_DIR "/var/lib/dcu-resetreason"
#endif
#define TTL_SECONDS 30
#define MAX_REPLAY_BYTES (1024U * 1024U)

static int load_secret(unsigned char out[32])
{
    struct stat st;
    int fd = open(SECRET_FILE, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;

    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_uid != 0 ||
        (st.st_mode & 077) != 0 || st.st_size != 32) {
        close(fd);
        errno = EPERM;
        return -1;
    }

    size_t used = 0;
    while (used < 32) {
        ssize_t n = read(fd, out + used, 32 - used);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (n == 0) {
            close(fd);
            errno = EIO;
            return -1;
        }
        used += (size_t)n;
    }

    close(fd);
    return 0;
}

static void to_hex(const unsigned char *src, size_t len, char *dst)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        dst[i * 2] = digits[src[i] >> 4];
        dst[i * 2 + 1] = digits[src[i] & 0x0f];
    }
    dst[len * 2] = '\0';
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int from_hex_32(const char *src, unsigned char dst[32])
{
    if (strlen(src) != 64) return -1;
    for (size_t i = 0; i < 32; ++i) {
        int hi = hex_nibble(src[i * 2]);
        int lo = hex_nibble(src[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        dst[i] = (unsigned char)((hi << 4) | lo);
    }
    return 0;
}

static int write_all(int fd, const char *data, size_t len)
{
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

/* Strictly accepts: decimal timestamp, one space, 64 lowercase hex chars, LF. */
static int parse_replay_record(const char *line, size_t len,
                               unsigned long long *timestamp,
                               char nonce[65])
{
    if (len < 1 + 1 + 64 + 1 || line[len - 1] != '\n') return -1;

    size_t digits = 0;
    unsigned long long value = 0;
    while (digits < len && line[digits] >= '0' && line[digits] <= '9') {
        unsigned int d = (unsigned int)(line[digits] - '0');
        if (value > (ULLONG_MAX - d) / 10) return -1;
        value = value * 10 + d;
        ++digits;
    }

    if (digits == 0 || digits > 20 || digits + 1 + 64 + 1 != len ||
        line[digits] != ' ') return -1;

    for (size_t i = 0; i < 64; ++i) {
        char c = line[digits + 1 + i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return -1;
        nonce[i] = c;
    }
    nonce[64] = '\0';
    *timestamp = value;
    return 0;
}

/*
 * The lock is a separate, stable inode. The nonce database itself is replaced
 * atomically while holding that lock, so a crash cannot leave a truncated file.
 */
static int record_nonce(const char *nonce, time_t now)
{
    int dirfd = -1, lockfd = -1, inputfd = -1, tempfd = -1;
    char *input = NULL, *output = NULL;
    char temp_name[96] = {0};
    int result = -1;

    if (now < 0) return -1;

    dirfd = open(REPLAY_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dirfd < 0) goto cleanup;

    struct stat dir_st;
    if (fstat(dirfd, &dir_st) < 0 || !S_ISDIR(dir_st.st_mode) ||
        dir_st.st_uid != 0 || (dir_st.st_mode & 077) != 0) {
        errno = EPERM;
        goto cleanup;
    }

    lockfd = openat(dirfd, LOCK_NAME,
                    O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lockfd < 0) goto cleanup;

    struct stat lock_st;
    if (fstat(lockfd, &lock_st) < 0 || !S_ISREG(lock_st.st_mode) ||
        lock_st.st_uid != 0 || (lock_st.st_mode & 077) != 0) {
        errno = EPERM;
        goto cleanup;
    }
    if (flock(lockfd, LOCK_EX) < 0) goto cleanup;

    inputfd = openat(dirfd, REPLAY_NAME, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    size_t input_len = 0;
    if (inputfd >= 0) {
        struct stat input_st;
        if (fstat(inputfd, &input_st) < 0 || !S_ISREG(input_st.st_mode) ||
            input_st.st_uid != 0 || (input_st.st_mode & 077) != 0 ||
            input_st.st_size < 0 ||
            (uintmax_t)input_st.st_size > MAX_REPLAY_BYTES) {
            errno = EPERM;
            goto cleanup;
        }
        input_len = (size_t)input_st.st_size;
    } else if (errno != ENOENT) {
        goto cleanup;
    }

    input = calloc(input_len + 1, 1);
    output = calloc(input_len + 128, 1);
    if (!input || !output) goto cleanup;

    if (inputfd >= 0) {
        size_t got = 0;
        while (got < input_len) {
            ssize_t n = read(inputfd, input + got, input_len - got);
            if (n < 0) {
                if (errno == EINTR) continue;
                goto cleanup;
            }
            if (n == 0) {
                errno = EIO;
                goto cleanup;
            }
            got += (size_t)n;
        }
    }

    size_t pos = 0, output_len = 0;
    while (pos < input_len) {
        const char *newline = memchr(input + pos, '\n', input_len - pos);
        if (!newline) {
            errno = EINVAL;
            goto cleanup;
        }

        size_t line_len = (size_t)(newline - (input + pos)) + 1;
        unsigned long long timestamp = 0;
        char saved_nonce[65];
        if (parse_replay_record(input + pos, line_len,
                                &timestamp, saved_nonce) < 0) {
            errno = EINVAL;
            goto cleanup;
        }

        if (timestamp > (unsigned long long)now + TTL_SECONDS) {
            errno = EINVAL;
            goto cleanup;
        }

        if (timestamp + TTL_SECONDS >= (unsigned long long)now) {
            if (CRYPTO_memcmp(saved_nonce, nonce, 64) == 0) {
                errno = EALREADY;
                goto cleanup;
            }

            int n = snprintf(output + output_len,
                             input_len + 128 - output_len,
                             "%llu %s\n", timestamp, saved_nonce);
            if (n < 0 || (size_t)n >= input_len + 128 - output_len) {
                errno = EOVERFLOW;
                goto cleanup;
            }
            output_len += (size_t)n;
        }
        pos += line_len;
    }

    if (output_len > MAX_REPLAY_BYTES - 96) {
        errno = EFBIG;
        goto cleanup;
    }

    int appended = snprintf(output + output_len,
                            input_len + 128 - output_len,
                            "%lld %s\n", (long long)now, nonce);
    if (appended < 0 ||
        (size_t)appended >= input_len + 128 - output_len) {
        errno = EOVERFLOW;
        goto cleanup;
    }
    output_len += (size_t)appended;

    for (unsigned int attempt = 0; attempt < 8; ++attempt) {
        unsigned char random[8];
        size_t random_len = 0;
        while (random_len < sizeof(random)) {
            ssize_t n = getrandom(random + random_len,
                                  sizeof(random) - random_len, 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                OPENSSL_cleanse(random, sizeof(random));
                goto cleanup;
            }
            if (n == 0) {
                OPENSSL_cleanse(random, sizeof(random));
                errno = EIO;
                goto cleanup;
            }
            random_len += (size_t)n;
        }

        unsigned long long suffix = 0;
        memcpy(&suffix, random, sizeof(suffix));
        OPENSSL_cleanse(random, sizeof(random));

        int n = snprintf(temp_name, sizeof(temp_name),
                         ".nonces.%ld.%016llx.tmp",
                         (long)getpid(), suffix);
        if (n < 0 || (size_t)n >= sizeof(temp_name)) {
            errno = EOVERFLOW;
            goto cleanup;
        }

        tempfd = openat(dirfd, temp_name,
                        O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                        0600);
        if (tempfd >= 0) break;
        if (errno != EEXIST) goto cleanup;
    }
    if (tempfd < 0) {
        errno = EEXIST;
        goto cleanup;
    }

    if (fchown(tempfd, 0, 0) < 0 || fchmod(tempfd, 0600) < 0 ||
        write_all(tempfd, output, output_len) < 0 || fsync(tempfd) < 0)
        goto cleanup;

    if (close(tempfd) < 0) {
        tempfd = -1;
        goto cleanup;
    }
    tempfd = -1;

    if (renameat(dirfd, temp_name, dirfd, REPLAY_NAME) < 0 ||
        fsync(dirfd) < 0)
        goto cleanup;

    temp_name[0] = '\0';
    result = 0;

cleanup:
    if (tempfd >= 0) close(tempfd);
    if (dirfd >= 0 && temp_name[0]) unlinkat(dirfd, temp_name, 0);
    if (inputfd >= 0) close(inputfd);
    if (lockfd >= 0) {
        (void)flock(lockfd, LOCK_UN);
        close(lockfd);
    }
    if (dirfd >= 0) close(dirfd);
    if (input) {
        OPENSSL_cleanse(input, input_len + 1);
        free(input);
    }
    if (output) {
        OPENSSL_cleanse(output, input_len + 128);
        free(output);
    }
    return result;
}

static int consume_reset_reason(void) {
    int dirfd = open(DCU_RESET_REASON_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dirfd < 0) { perror("resetreason directory open failed"); return 3; }
    struct stat ds;
    if (fstat(dirfd, &ds) < 0 || !S_ISDIR(ds.st_mode) || ds.st_uid != 0 || (ds.st_mode & 022) != 0) {
        fputs("resetreason directory metadata rejected\n", stderr); close(dirfd); return 3;
    }
    int fd = openat(dirfd, "resetreason", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) { if (errno == ENOENT) { close(dirfd); puts("RESET_REASON 0"); return 0; } perror("resetreason marker open failed"); close(dirfd); return 3; }
    struct stat fs;
    if (fstat(fd, &fs) < 0 || !S_ISREG(fs.st_mode) || fs.st_uid != 0 || (fs.st_mode & 022) != 0 || fs.st_size != 2) {
        fputs("resetreason marker metadata rejected; preserving marker\n", stderr); close(fd); close(dirfd); puts("RESET_REASON 0"); return 0;
    }
    char value[3] = {0}; size_t used = 0;
    while (used < 2) {
        ssize_t n = read(fd, value + used, 2 - used);
        if (n < 0) { if (errno == EINTR) continue; perror("resetreason marker read failed"); close(fd); close(dirfd); return 3; }
        if (n == 0) { fputs("resetreason marker truncated; preserving marker\n", stderr); close(fd); close(dirfd); puts("RESET_REASON 0"); return 0; }
        used += (size_t)n;
    }
    close(fd);
    int reason;
    if (value[0] == '1' && value[1] == '\n') reason = 1;
    else if (value[0] == '0' && value[1] == '\n') reason = 0;
    else { fputs("resetreason marker content rejected; preserving marker\n", stderr); close(dirfd); puts("RESET_REASON 0"); return 0; }
    if (unlinkat(dirfd, "resetreason", 0) < 0 || fsync(dirfd) < 0) { perror("resetreason marker consume failed"); close(dirfd); return 3; }
    close(dirfd); printf("RESET_REASON %d\n", reason); return 0;
}
#ifdef DCU_ENABLE_REAL_REBOOT
static int write_reset_reason(void)
{
    int dirfd = open(DCU_RESET_REASON_DIR,
                     O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dirfd < 0) return -1;

    struct stat dir_st;
    if (fstat(dirfd, &dir_st) < 0 || !S_ISDIR(dir_st.st_mode) ||
        dir_st.st_uid != 0 || (dir_st.st_mode & 022) != 0) {
        close(dirfd);
        errno = EPERM;
        return -1;
    }

    char temp_name[64] = {0};
    int fd = -1;
    for (unsigned int attempt = 0; attempt < 8; ++attempt) {
        unsigned char random[8];
        size_t used = 0;
        while (used < sizeof(random)) {
            ssize_t n = getrandom(random + used, sizeof(random) - used, 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                close(dirfd);
                return -1;
            }
            if (n == 0) { close(dirfd); errno = EIO; return -1; }
            used += (size_t)n;
        }
        unsigned long long suffix = 0;
        memcpy(&suffix, random, sizeof(suffix));
        OPENSSL_cleanse(random, sizeof(random));
        int n = snprintf(temp_name, sizeof(temp_name),
                         ".resetreason.%ld.%016llx.tmp",
                         (long)getpid(), suffix);
        if (n < 0 || (size_t)n >= sizeof(temp_name)) {
            close(dirfd); errno = EOVERFLOW; return -1;
        }
        fd = openat(dirfd, temp_name,
                    O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                    0644);
        if (fd >= 0) break;
        if (errno != EEXIST) { close(dirfd); return -1; }
    }
    if (fd < 0) { close(dirfd); errno = EEXIST; return -1; }

    static const char value[] = "1\n";
    int rc = -1;
    if (fchown(fd, 0, 0) == 0 && fchmod(fd, 0644) == 0 &&
        write_all(fd, value, sizeof(value) - 1) == 0 && fsync(fd) == 0 &&
        close(fd) == 0) {
        fd = -1;
        if (renameat(dirfd, temp_name, dirfd, "resetreason") == 0 &&
            fsync(dirfd) == 0) {
            temp_name[0] = '\0';
            rc = 0;
        }
    }
    int saved = errno;
    if (fd >= 0) close(fd);
    if (temp_name[0]) unlinkat(dirfd, temp_name, 0);
    close(dirfd);
    errno = saved;
    return rc;
}

#endif

int main(int argc, char **argv)
{
    if (argc != 2 ||
        (strcmp(argv[1], "reboot") != 0 &&
         strcmp(argv[1], "get_reset_reason") != 0 &&
         strcmp(argv[1], "consume_reset_reason") != 0)) {
        puts("AUTH-FAILED");
        return 2;
    }
    const char *action = argv[1];
    if (strcmp(action, "consume_reset_reason") == 0)
        return consume_reset_reason();
    unsigned char secret[32] = {0};
    unsigned char nonce[32] = {0};
    unsigned char expected[EVP_MAX_MD_SIZE] = {0};
    unsigned char supplied[32] = {0};
    unsigned int mac_len = 0;
    char nonce_hex[65] = {0};
    char auth[256] = {0};
    char client[64] = {0};
    char mac_hex[129] = {0};
    char payload[256] = {0};

    if (load_secret(secret) < 0) {
        puts("AUTH-FAILED");
        return 2;
    }

    size_t random_len = 0;
    while (random_len < sizeof(nonce)) {
        ssize_t n = getrandom(nonce + random_len,
                              sizeof(nonce) - random_len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            OPENSSL_cleanse(secret, sizeof(secret));
            puts("AUTH-FAILED");
            return 2;
        }
        if (n == 0) {
            OPENSSL_cleanse(secret, sizeof(secret));
            puts("AUTH-FAILED");
            return 2;
        }
        random_len += (size_t)n;
    }

    to_hex(nonce, sizeof(nonce), nonce_hex);
    time_t issued = time(NULL);
    if (issued < 0) {
        OPENSSL_cleanse(secret, sizeof(secret));
        OPENSSL_cleanse(nonce, sizeof(nonce));
        puts("AUTH-FAILED");
        return 2;
    }

    printf("DCU1 CHALLENGE %lld %s\n", (long long)issued, nonce_hex);
    fflush(stdout);

    int consumed = 0;
    if (!fgets(auth, sizeof(auth), stdin) ||
        sscanf(auth, "DCU1 AUTH %63s %128s%n", client, mac_hex, &consumed) != 2 ||
        consumed <= 0 || (size_t)consumed + 1 >= sizeof(auth) ||
        auth[consumed] != '\n' || auth[consumed + 1] != '\0' ||
        strcmp(client, CLIENT_ID) != 0 || strlen(mac_hex) != 64) {
        OPENSSL_cleanse(secret, sizeof(secret));
        OPENSSL_cleanse(nonce, sizeof(nonce));
        puts("AUTH-FAILED");
        return 2;
    }

    int payload_len = snprintf(payload, sizeof(payload),
                               "DCU1\n%s\n%lld\n%s\n%s\n",
                               CLIENT_ID, (long long)issued, nonce_hex, action);

    time_t now = time(NULL);
    int valid = payload_len >= 0 &&
                (size_t)payload_len < sizeof(payload) &&
                HMAC(EVP_sha256(), secret, sizeof(secret),
                     (const unsigned char *)payload, (size_t)payload_len,
                     expected, &mac_len) != NULL &&
                from_hex_32(mac_hex, supplied) == 0 &&
                mac_len == 32 &&
                CRYPTO_memcmp(expected, supplied, 32) == 0 &&
                now >= issued && now - issued <= TTL_SECONDS &&
                record_nonce(nonce_hex, now) == 0;

    OPENSSL_cleanse(secret, sizeof(secret));
    OPENSSL_cleanse(nonce, sizeof(nonce));
    OPENSSL_cleanse(expected, sizeof(expected));
    OPENSSL_cleanse(supplied, sizeof(supplied));
    OPENSSL_cleanse(payload, sizeof(payload));

    if (!valid) {
        puts("AUTH-FAILED");
        return 2;
    }

if (strcmp(action, "get_reset_reason") == 0) {
        puts("AUTH-OK");
        fflush(stdout);
        return 0;
    }

#ifndef DCU_ENABLE_REAL_REBOOT
    puts("DRY-RUN");
    fflush(stdout);
    return 0;
#else
    if (write_reset_reason() < 0) {
        perror("resetreason write failed; reboot cancelled");
        puts("REBOOT-FAILED");
        return 3;
    }
    puts("REBOOTING");
    fflush(stdout);
    sync();
    if (reboot(RB_AUTOBOOT) < 0) {
        puts("REBOOT-FAILED");
        return 3;
    }
    return 0;
#endif
}
