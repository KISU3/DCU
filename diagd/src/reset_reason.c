#include "helper_internal.h"

int consume_reset_reason(void) {
    int dirfd = -1;
    int fd = -1;
    struct stat directory_stat;
    struct stat marker_stat;
    char value[3] = {0};
    size_t used = 0;
    ssize_t count;
    int reason = 0;
    int result = 3;

    dirfd = open(DCU_RESET_REASON_DIR,
                 O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dirfd < 0) {
        perror("resetreason directory open failed");
        goto out;
    }
    if (fstat(dirfd, &directory_stat) < 0 ||
        !S_ISDIR(directory_stat.st_mode) || directory_stat.st_uid != 0 ||
        (directory_stat.st_mode & 022) != 0) {
        fputs("resetreason directory metadata rejected\n", stderr);
        goto out;
    }

    fd = openat(dirfd, "resetreason",
                O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        if (errno == ENOENT) {
            puts("RESET_REASON 0");
            result = 0;
        } else {
            perror("resetreason marker open failed");
        }
        goto out;
    }

    if (fstat(fd, &marker_stat) < 0 ||
        !S_ISREG(marker_stat.st_mode) || marker_stat.st_uid != 0 ||
        (marker_stat.st_mode & 022) != 0 || marker_stat.st_size != 2) {
        fputs("resetreason marker metadata rejected; preserving marker\n",
              stderr);
        goto out;
    }

    while (used < 2) {
        count = read(fd, value + used, 2 - used);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("resetreason marker read failed");
            goto out;
        }
        if (count == 0) {
            fputs("resetreason marker truncated; preserving marker\n", stderr);
            goto out;
        }
        used += (size_t)count;
    }
    close(fd);
    fd = -1;

    if (value[0] == '1' && value[1] == '\n') {
        reason = 1;
    } else if (value[0] == '0' && value[1] == '\n') {
        reason = 0;
    } else {
        fputs("resetreason marker content rejected; preserving marker\n",
              stderr);
        goto out;
    }

    if (unlinkat(dirfd, "resetreason", 0) < 0 || fsync(dirfd) < 0) {
        perror("resetreason marker consume failed");
        goto out;
    }

    printf("RESET_REASON %d\n", reason);
    result = 0;

out:
    if (fd >= 0) {
        close(fd);
    }
    if (dirfd >= 0) {
        close(dirfd);
    }
    return result;
}

#ifdef DCU_ENABLE_REAL_REBOOT
int write_reset_reason(void) {
    int dirfd = -1;
    struct stat directory_stat;
    char temp_name[64] = {0};
    int fd = -1;
    unsigned char random[8] = {0};
    size_t random_len = 0;
    ssize_t random_count;
    unsigned long long suffix = 0;
    int format_length;
    unsigned int attempt;
    static const char value[] = "1\n";
    int result = -1;
    int saved_errno = 0;

    dirfd = open(DCU_RESET_REASON_DIR,
                 O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dirfd < 0) {
        goto out;
    }

    if (fstat(dirfd, &directory_stat) < 0 ||
        !S_ISDIR(directory_stat.st_mode) || directory_stat.st_uid != 0 ||
        (directory_stat.st_mode & 022) != 0) {
        errno = EPERM;
        goto out;
    }

    for (attempt = 0; attempt < 8; ++attempt) {
        random_len = 0;
        while (random_len < sizeof(random)) {
            random_count = getrandom(random + random_len,
                                     sizeof(random) - random_len, 0);
            if (random_count < 0) {
                if (errno == EINTR) {
                    continue;
                }
                goto out;
            }
            if (random_count == 0) {
                errno = EIO;
                goto out;
            }
            random_len += (size_t)random_count;
        }

        suffix = 0;
        memcpy(&suffix, random, sizeof(suffix));
        OPENSSL_cleanse(random, sizeof(random));
        format_length = snprintf(temp_name, sizeof(temp_name),
                                 ".resetreason.%ld.%016llx.tmp",
                                 (long)getpid(), suffix);
        if (format_length < 0 ||
            (size_t)format_length >= sizeof(temp_name)) {
            errno = EOVERFLOW;
            goto out;
        }

        fd = openat(dirfd, temp_name,
                    O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                    0644);
        if (fd >= 0) {
            break;
        }
        if (errno != EEXIST) {
            goto out;
        }
    }
    if (fd < 0) {
        errno = EEXIST;
        goto out;
    }

    if (fchown(fd, 0, 0) < 0 || fchmod(fd, 0644) < 0 ||
        write_all(fd, value, sizeof(value) - 1) < 0 || fsync(fd) < 0) {
        goto out;
    }
    if (close(fd) < 0) {
        fd = -1;
        goto out;
    }
    fd = -1;

    if (renameat(dirfd, temp_name, dirfd, "resetreason") < 0 ||
        fsync(dirfd) < 0) {
        goto out;
    }

    temp_name[0] = '\0';
    result = 0;

out:
    saved_errno = errno;
    if (fd >= 0) {
        close(fd);
    }
    if (dirfd >= 0 && temp_name[0] != '\0') {
        unlinkat(dirfd, temp_name, 0);
    }
    if (dirfd >= 0) {
        close(dirfd);
    }
    errno = saved_errno;
    return result;
}
#endif
