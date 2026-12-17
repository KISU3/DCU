#include "launchd_internal.h"

int open_pidfd(pid_t pid) {
    return (int)syscall(SYS_pidfd_open, pid, 0U);
}

void close_matches(struct process_matches *matches) {
    size_t index;

    for (index = 0; index < matches->count; ++index) {
        close(matches->items[index].pidfd);
    }
    free(matches->items);
    matches->items = NULL;
    matches->count = 0U;
}

static int pidfd_alive(int fd) {
    struct pollfd descriptor = {.fd = fd, .events = POLLIN};
    int poll_result;
    int result;

    do {
        poll_result = poll(&descriptor, 1U, 0);
    } while (poll_result < 0 && errno == EINTR);

    result = poll_result < 0 ? -1 : (poll_result == 0 ? 1 : 0);
    return result;
}

/* Match exact executable identity, not comm/argv; pidfd prevents PID-reuse kills. */
int find_app_processes(const struct app_config *config,
                       struct process_matches *matches) {
    struct stat target;
    struct stat actual;
    DIR *directory = NULL;
    size_t inaccessible = 0U;
    static bool access_warning_logged;
    struct dirent *entry;
    char *end = NULL;
    long process_id;
    int pidfd = -1;
    int alive;
    char link[64];
    int inspection_error;
    int saved_errno = 0;
    struct process_match *items;
    int result = -1;

    if (stat(config->path, &target) < 0) {
        saved_errno = errno;
        goto out;
    }
    directory = opendir("/proc");
    if (directory == NULL) {
        saved_errno = errno;
        goto out;
    }

    for (;;) {
        errno = 0;
        entry = readdir(directory);
        if (entry == NULL) {
            saved_errno = errno;
            break;
        }

        end = NULL;
        process_id = strtol(entry->d_name, &end, 10);
        if (end == entry->d_name || *end != '\0' || process_id <= 1 ||
            process_id > INT32_MAX || (pid_t)process_id == getpid()) {
            continue;
        }

        pidfd = (int)syscall(SYS_pidfd_open, (pid_t)process_id, 0U);
        if (pidfd < 0) {
            if (errno == ESRCH) {
                continue;
            }
            if (errno == EACCES || errno == EPERM) {
                ++inaccessible;
                continue;
            }
            saved_errno = errno;
            goto out;
        }

        alive = pidfd_alive(pidfd);
        if (alive <= 0) {
            saved_errno = errno;
            close(pidfd);
            pidfd = -1;
            if (alive < 0) {
                goto out;
            }
            continue;
        }

        (void)snprintf(link, sizeof(link), "/proc/%ld/exe", process_id);
        if (stat(link, &actual) < 0) {
            inspection_error = errno;
            alive = pidfd_alive(pidfd);
            close(pidfd);
            pidfd = -1;
            if (alive == 0 || inspection_error == ENOENT ||
                inspection_error == ESRCH) {
                continue;
            }
            if (alive < 0) {
                saved_errno = errno;
                goto out;
            }
            if (inspection_error == EACCES || inspection_error == EPERM) {
                ++inaccessible;
                continue;
            }
            saved_errno = inspection_error;
            goto out;
        }

        alive = pidfd_alive(pidfd);
        if (alive <= 0) {
            saved_errno = errno;
            close(pidfd);
            pidfd = -1;
            if (alive < 0) {
                goto out;
            }
            continue;
        }

        if (actual.st_dev == target.st_dev && actual.st_ino == target.st_ino) {
            items = realloc(matches->items,
                            (matches->count + 1U) * sizeof(*items));
            if (items == NULL) {
                saved_errno = ENOMEM;
                close(pidfd);
                pidfd = -1;
                goto out;
            }
            matches->items = items;
            items[matches->count].pid = (pid_t)process_id;
            items[matches->count].pidfd = pidfd;
            ++matches->count;
            pidfd = -1;
        } else {
            close(pidfd);
            pidfd = -1;
        }
    }

    if (saved_errno != 0) {
        goto out;
    }
    result = 0;

out:
    if (pidfd >= 0) {
        close(pidfd);
    }
    if (directory != NULL) {
        closedir(directory);
    }
    if (result < 0) {
        close_matches(matches);
        if (saved_errno != 0) {
            errno = saved_errno;
        }
    } else if (inaccessible > 0U && !access_warning_logged) {
        fprintf(stderr,
                "launchd: skipped %zu inaccessible process(es) while scanning %s; "
                "duplicate detection is limited to visible processes\n",
                inaccessible, config->name);
        access_warning_logged = true;
    }
    return result;
}

void kill_matches(struct process_matches *matches, const char *name) {
    size_t index;

    for (index = 0; index < matches->count; ++index) {
        if (syscall(SYS_pidfd_send_signal, matches->items[index].pidfd,
                    SIGKILL, NULL, 0U) < 0 && errno != ESRCH) {
            log_errno("send SIGKILL to duplicate instance", name);
        }
    }
}
