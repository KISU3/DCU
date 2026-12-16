#include "helper_internal.h"



int consume_reset_reason(void) {
    int dirfd = open(DCU_RESET_REASON_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dirfd < 0) {
        perror("resetreason directory open failed");
        return 3;
    }
    struct stat ds;
    if (fstat(dirfd, &ds) < 0 || !S_ISDIR(ds.st_mode) || ds.st_uid != 0 || (ds.st_mode & 022) != 0) {
        fputs("resetreason directory metadata rejected\n", stderr); close(dirfd); return 3;
    }
    int fd = openat(dirfd, "resetreason", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        if (errno == ENOENT) {
            close(dirfd);
            puts("RESET_REASON 0");
            return 0;
        }
        perror("resetreason marker open failed");
        close(dirfd);
        return 3;
    }
    struct stat fs;
    if (fstat(fd, &fs) < 0 || !S_ISREG(fs.st_mode) || fs.st_uid != 0 || (fs.st_mode & 022) != 0 || fs.st_size != 2) {
        fputs("resetreason marker metadata rejected; preserving marker\n", stderr); close(fd); close(dirfd); return 3;
    }
    char value[3] = {0}; size_t used = 0;
    while (used < 2) {
        ssize_t n = read(fd, value + used, 2 - used);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("resetreason marker read failed");
            close(fd);
            close(dirfd);
            return 3;
        }
        if (n == 0) {
            fputs("resetreason marker truncated; preserving marker\n", stderr);
            close(fd);
            close(dirfd);
            return 3;
        }
        used += (size_t)n;
    }
    close(fd);
    int reason;
    if (value[0] == '1' && value[1] == '\n') reason = 1;
    else if (value[0] == '0' && value[1] == '\n') reason = 0;
    else {
        fputs("resetreason marker content rejected; preserving marker\n", stderr);
        close(dirfd);
        return 3;
    }
    if (unlinkat(dirfd, "resetreason", 0) < 0 || fsync(dirfd) < 0) {
        perror("resetreason marker consume failed");
        close(dirfd);
        return 3;
    }
    close(dirfd); printf("RESET_REASON %d\n", reason); return 0;
}
#ifdef DCU_ENABLE_REAL_REBOOT
int write_reset_reason(void) {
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
            if (n == 0) {
                close(dirfd);
                errno = EIO;
                return -1;
            }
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
        if (errno != EEXIST) {
            close(dirfd);
            return -1;
        }
    }
    if (fd < 0) {
        close(dirfd);
        errno = EEXIST;
        return -1;
    }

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
