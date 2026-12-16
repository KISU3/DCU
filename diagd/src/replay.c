#include "helper_internal.h"



/* Strictly accepts: decimal timestamp, one space, 64 lowercase hex chars, LF. */
static int parse_replay_record(const char *line, size_t len, unsigned long long *timestamp, char nonce[65]) {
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
int record_nonce(const char *nonce, time_t now) {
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
