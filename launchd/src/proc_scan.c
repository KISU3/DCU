#include "launchd_internal.h"



int open_pidfd(pid_t pid) {
    return (int)syscall(SYS_pidfd_open, pid, 0U);
}



void close_matches(struct process_matches *matches) {
    for (size_t i = 0; i < matches->count; ++i) close(matches->items[i].pidfd);
    free(matches->items);
    matches->items = NULL;
    matches->count = 0U;
}



static int pidfd_alive(int fd) {
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int rc;
    do {
        rc = poll(&pfd, 1U, 0);
    } while (rc < 0 && errno == EINTR);
    return rc < 0 ? -1 : (rc == 0 ? 1 : 0);
}



/* Match exact executable identity, not comm/argv; pidfd prevents PID-reuse kills. */
int find_app_processes(const struct app_config *config, struct process_matches *matches) {
    struct stat target;
    if (stat(config->path, &target) < 0) return -1;
    DIR *dir = opendir("/proc");
    if (dir == NULL) return -1;
    size_t inaccessible = 0U;
    static bool access_warning_logged;

    errno = 0;
    struct dirent *entry;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (entry == NULL) break;
        char *end = NULL;
        long n = strtol(entry->d_name, &end, 10);
        if (end == entry->d_name || *end != '\0' || n <= 1 ||
            n > INT32_MAX || (pid_t)n == getpid()) continue;

        int pfd = (int)syscall(SYS_pidfd_open, (pid_t)n, 0U);
        if (pfd < 0) {
            if (errno == ESRCH) continue;
            if (errno == EACCES || errno == EPERM) {
                ++inaccessible;
                errno = 0;
                continue;
            }
            int e = errno; closedir(dir); close_matches(matches); errno = e; return -1;
        }
        int alive = pidfd_alive(pfd);
        if (alive <= 0) {
            int e = errno; close(pfd);
            if (alive < 0) {
                closedir(dir);
                close_matches(matches);
                errno = e;
                return -1;
            }
            continue;
        }

        char link[64];
        struct stat actual;
        (void)snprintf(link, sizeof(link), "/proc/%ld/exe", n);
        if (stat(link, &actual) < 0) {
            int e = errno;
            alive = pidfd_alive(pfd);
            close(pfd);
            if (alive == 0 || e == ENOENT || e == ESRCH) continue;
            if (alive < 0) {
                int poll_error = errno;
                closedir(dir);
                close_matches(matches);
                errno = poll_error;
                return -1;
            }
            if (e == EACCES || e == EPERM) {
                ++inaccessible;
                errno = 0;
                continue;
            }
            /* Unexpected inspection errors are not "inaccessible PIDs":
             * preserve fail-closed behavior for an incomplete scan. */
            closedir(dir);
            close_matches(matches);
            errno = e;
            return -1;
        }
        alive = pidfd_alive(pfd);
        if (alive <= 0) {
            int e = errno; close(pfd);
            if (alive < 0) {
                closedir(dir);
                close_matches(matches);
                errno = e;
                return -1;
            }
            continue;
        }

        if (actual.st_dev == target.st_dev && actual.st_ino == target.st_ino) {
            struct process_match *items =
                realloc(matches->items, (matches->count + 1U) * sizeof(*items));
            if (items == NULL) {
                close(pfd); closedir(dir); close_matches(matches); errno = ENOMEM; return -1;
            }
            matches->items = items;
            items[matches->count].pid = (pid_t)n;
            items[matches->count].pidfd = pfd;
            ++matches->count;
        } else close(pfd);
        errno = 0;
    }
    int e = errno;
    closedir(dir);
    if (e != 0) {
        close_matches(matches);
        errno = e;
        return -1;
    }
    if (inaccessible > 0U && !access_warning_logged) {
        fprintf(stderr,
                "launchd: skipped %zu inaccessible process(es) while scanning %s; "
                "duplicate detection is limited to visible processes\n",
                inaccessible, config->name);
        access_warning_logged = true;
    }
    return 0;
}



void kill_matches(struct process_matches *matches, const char *name) {
    for (size_t i = 0; i < matches->count; ++i) {
        if (syscall(SYS_pidfd_send_signal, matches->items[i].pidfd,
                    SIGKILL, NULL, 0U) < 0 && errno != ESRCH)
            log_errno("send SIGKILL to duplicate instance", name);
    }
}
