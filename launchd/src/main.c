#include "launchd_internal.h"

static char diagd_path[PATH_MAX];
static char *const diagd_argv[] = {"diagd", NULL};
static const struct app_config diagd_config = {
    .name = "diagd",
    .path = diagd_path,
    .argv = diagd_argv
};
static const struct app_config *const app_registry[] = {&diagd_config};
size_t app_count;
int epoll_fd = -1;
int shutdown_timer_fd = -1;
static int signal_fd = -1;
static int monitor_timer_fd = -1;
struct managed_app *managed_apps;
bool shutting_down;

static int resolve_sibling_executable(char *path, size_t path_size,
                                      const char *name) {
    ssize_t length;
    char *slash;
    size_t directory_length;
    int written;
    int result = -1;

    length = readlink("/proc/self/exe", path, path_size - 1U);
    if (length < 0) {
        goto out;
    }
    if ((size_t)length >= path_size - 1U) {
        errno = ENAMETOOLONG;
        goto out;
    }

    path[length] = '\0';
    slash = strrchr(path, '/');
    if (slash == NULL) {
        errno = EINVAL;
        goto out;
    }

    directory_length = (size_t)(slash - path) + 1U;
    written = snprintf(path + directory_length,
                       path_size - directory_length, "%s", name);
    if (written < 0 || (size_t)written >= path_size - directory_length) {
        errno = ENAMETOOLONG;
        goto out;
    }
    result = 0;

out:
    return result;
}

void log_errno(const char *operation, const char *app_name) {
    if (app_name != NULL) {
        fprintf(stderr, "launchd: %s for %s: %s\n",
                operation, app_name, strerror(errno));
    } else {
        fprintf(stderr, "launchd: %s: %s\n", operation, strerror(errno));
    }
}

static int create_monitor_timer(void) {
    int fd = -1;
    struct itimerspec timer = {0};
    int saved_errno = 0;
    int result = -1;

    fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (fd < 0) {
        goto out;
    }
    timer.it_value.tv_nsec = (long)MONITOR_INTERVAL_MS * 1000000L;
    timer.it_interval = timer.it_value;
    if (timerfd_settime(fd, 0, &timer, NULL) < 0) {
        saved_errno = errno;
        close(fd);
        fd = -1;
        errno = saved_errno;
        goto out;
    }
    result = fd;
    fd = -1;

out:
    return result;
}

static int initialize_signals(void) {
    sigset_t mask;
    int result = -1;

    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);

    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0) {
        goto out;
    }

    signal_fd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    if (signal_fd < 0) {
        goto out;
    }

    result = add_epoll_fd(signal_fd);
    if (result < 0) {
        close(signal_fd);
        signal_fd = -1;
    }

out:
    return result;
}

static void handle_signal_events(void) {
    struct signalfd_siginfo info;
    ssize_t count;

    for (;;) {
        count = read(signal_fd, &info, sizeof(info));
        if (count == (ssize_t)sizeof(info)) {
            if (info.ssi_signo == SIGTERM || info.ssi_signo == SIGINT) {
                begin_shutdown();
            }
        } else if (count < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

int main(void) {
    struct epoll_event events[MAX_EVENTS];
    int event_count;
    int fd;
    uint64_t expirations;
    ssize_t read_count;
    size_t event_index;
    size_t index;
    struct managed_app *app;
    int result = EXIT_FAILURE;

    if (resolve_sibling_executable(diagd_path, sizeof(diagd_path), "diagd") < 0) {
        log_errno("resolve sibling diagd executable", NULL);
        goto out;
    }

    app_count = sizeof(app_registry) / sizeof(app_registry[0]);
    epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd < 0) {
        log_errno("epoll_create1", NULL);
        goto out;
    }

    if (initialize_signals() < 0) {
        log_errno("initialize signalfd", NULL);
        goto out;
    }

    managed_apps = calloc(app_count == 0U ? 1U : app_count,
                          sizeof(*managed_apps));
    if (managed_apps == NULL) {
        log_errno("allocate application state", NULL);
        goto out;
    }

    for (index = 0; index < app_count; ++index) {
        managed_apps[index].config = app_registry[index];
        managed_apps[index].pid = -1;
        managed_apps[index].pidfd = -1;
    }

    fprintf(stderr, "launchd: starting (%zu registered application(s))\n",
            (size_t)app_count);

    monitor_timer_fd = create_monitor_timer();
    if (monitor_timer_fd < 0 || add_epoll_fd(monitor_timer_fd) < 0) {
        log_errno("initialize 100ms monitor timer", NULL);
        goto out;
    }

    while (!shutting_down || !all_apps_stopped()) {
        event_count = epoll_wait(epoll_fd, events, MAX_EVENTS, -1);
        if (event_count < 0) {
            if (errno == EINTR) {
                continue;
            }
            log_errno("epoll_wait", NULL);
            begin_shutdown();
            continue;
        }

        for (event_index = 0; event_index < (size_t)event_count;
             ++event_index) {
            fd = events[event_index].data.fd;

            if (fd == monitor_timer_fd) {
                read_count = read(monitor_timer_fd, &expirations, sizeof(expirations));
                if (read_count != (ssize_t)sizeof(expirations) &&
                    !(read_count < 0 && (errno == EAGAIN || errno == EINTR))) {
                    errno = EIO;
                    log_errno("read monitor timer", NULL);
                }
                if (!shutting_down) {
                    monitor_apps();
                }
                continue;
            }

            if (fd == signal_fd) {
                handle_signal_events();
                continue;
            }

            if (fd == shutdown_timer_fd && shutdown_timer_fd >= 0) {
                read_count = read(shutdown_timer_fd, &expirations, sizeof(expirations));
                if (read_count != (ssize_t)sizeof(expirations) &&
                    !(read_count < 0 && (errno == EAGAIN || errno == EINTR))) {
                    errno = EIO;
                    log_errno("read shutdown timer", NULL);
                }
                remove_epoll_fd(shutdown_timer_fd);
                close(shutdown_timer_fd);
                shutdown_timer_fd = -1;

                for (index = 0; index < app_count; ++index) {
                    if (managed_apps[index].running) {
                        kill(managed_apps[index].pid, SIGKILL);
                    }
                }
                continue;
            }

            for (index = 0; index < app_count; ++index) {
                app = &managed_apps[index];
                if (fd == app->pidfd && app->running) {
                    handle_child_exit(app);
                    break;
                }
            }
        }
    }

    result = EXIT_SUCCESS;

out:
    if (shutdown_timer_fd >= 0) {
        close(shutdown_timer_fd);
        shutdown_timer_fd = -1;
    }
    if (managed_apps != NULL) {
        for (index = 0; index < app_count; ++index) {
            if (managed_apps[index].pidfd >= 0) {
                close(managed_apps[index].pidfd);
            }
        }
        free(managed_apps);
        managed_apps = NULL;
    }
    if (monitor_timer_fd >= 0) {
        close(monitor_timer_fd);
        monitor_timer_fd = -1;
    }
    if (signal_fd >= 0) {
        close(signal_fd);
        signal_fd = -1;
    }
    if (epoll_fd >= 0) {
        close(epoll_fd);
        epoll_fd = -1;
    }
    if (result == EXIT_SUCCESS) {
        fprintf(stderr, "launchd: stopped\n");
    }
    return result;
}
