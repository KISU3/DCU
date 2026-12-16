#include "launchd_internal.h"
static char diagd_path[PATH_MAX];
static char *const diagd_argv[]={"diagd",NULL};
static const struct app_config diagd_config={.name="diagd",.path=diagd_path,.argv=diagd_argv};
static const struct app_config *const app_registry[]={&diagd_config};
size_t app_count;
int epoll_fd=-1, shutdown_timer_fd=-1;
static int signal_fd=-1, monitor_timer_fd=-1;
struct managed_app *managed_apps;
bool shutting_down;



static int resolve_sibling_executable(char *path, size_t path_size, const char *name) {
    ssize_t length = readlink("/proc/self/exe", path, path_size - 1U);
    if (length < 0) return -1;
    if ((size_t)length >= path_size - 1U) {
        errno = ENAMETOOLONG;
        return -1;
    }

    path[length] = '\0';
    char *slash = strrchr(path, '/');
    if (slash == NULL) {
        errno = EINVAL;
        return -1;
    }

    size_t directory_length = (size_t)(slash - path) + 1U;
    int written = snprintf(path + directory_length,
                           path_size - directory_length, "%s", name);
    if (written < 0 || (size_t)written >= path_size - directory_length) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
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
    int fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (fd < 0) return -1;
    struct itimerspec timer = {0};
    timer.it_value.tv_nsec = (long)MONITOR_INTERVAL_MS * 1000000L;
    timer.it_interval = timer.it_value;
    if (timerfd_settime(fd, 0, &timer, NULL) < 0) {
        int e = errno; close(fd); errno = e; return -1;
    }
    return fd;
}



static int initialize_signals(void) {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);

    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0) {
        return -1;
    }

    signal_fd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    if (signal_fd < 0) {
        return -1;
    }

    return add_epoll_fd(signal_fd);
}



static void handle_signal_events(void) {
    struct signalfd_siginfo info;

    for (;;) {
        ssize_t count = read(signal_fd, &info, sizeof(info));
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
    if (resolve_sibling_executable(diagd_path, sizeof(diagd_path), "diagd") < 0) {
        log_errno("resolve sibling diagd executable", NULL);
        return EXIT_FAILURE;
    }

    app_count = sizeof(app_registry) / sizeof(app_registry[0]);

    epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd < 0) {
        log_errno("epoll_create1", NULL);
        return EXIT_FAILURE;
    }

    if (initialize_signals() < 0) {
        log_errno("initialize signalfd", NULL);
        return EXIT_FAILURE;
    }

    managed_apps = calloc(app_count == 0U ? 1U : app_count,
                          sizeof(*managed_apps));
    if (managed_apps == NULL) {
        log_errno("allocate application state", NULL);
        return EXIT_FAILURE;
    }

    for (size_t i = 0; i < app_count; ++i) {
        managed_apps[i].config = app_registry[i];
        managed_apps[i].pid = -1;
        managed_apps[i].pidfd = -1;
    }

    fprintf(stderr, "launchd: starting (%zu registered application(s))\n",
            (size_t)app_count);

    monitor_timer_fd = create_monitor_timer();
    if (monitor_timer_fd < 0 || add_epoll_fd(monitor_timer_fd) < 0) {
        log_errno("initialize 100ms monitor timer", NULL);
        return EXIT_FAILURE;
    }

    struct epoll_event events[MAX_EVENTS];
    while (!shutting_down || !all_apps_stopped()) {
        int count = epoll_wait(epoll_fd, events, MAX_EVENTS, -1);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            log_errno("epoll_wait", NULL);
            begin_shutdown();
            continue;
        }

        for (int event_index = 0; event_index < count; ++event_index) {
            int fd = events[event_index].data.fd;

            if (fd == monitor_timer_fd) {
                uint64_t expirations;
                (void)read(monitor_timer_fd, &expirations, sizeof(expirations));
                if (!shutting_down) monitor_apps();
                continue;
            }

            if (fd == signal_fd) {
                handle_signal_events();
                continue;
            }

            if (fd == shutdown_timer_fd && shutdown_timer_fd >= 0) {
                uint64_t expirations;
                (void)read(shutdown_timer_fd, &expirations, sizeof(expirations));
                remove_epoll_fd(shutdown_timer_fd);
                close(shutdown_timer_fd);
                shutdown_timer_fd = -1;

                for (size_t i = 0; i < app_count; ++i) {
                    if (managed_apps[i].running) {
                        kill(managed_apps[i].pid, SIGKILL);
                    }
                }
                continue;
            }

            for (size_t i = 0; i < app_count; ++i) {
                struct managed_app *app = &managed_apps[i];
                if (fd == app->pidfd && app->running) {
                    handle_child_exit(app);
                    break;
                }
            }
        }
    }

    if (shutdown_timer_fd >= 0) {
        close(shutdown_timer_fd);
    }
    for (size_t i = 0; i < app_count; ++i) {
        if (managed_apps[i].pidfd >= 0) {
            close(managed_apps[i].pidfd);
        }
    }

    free(managed_apps);
    close(monitor_timer_fd);
    close(signal_fd);
    close(epoll_fd);
    fprintf(stderr, "launchd: stopped\n");
    return EXIT_SUCCESS;
}
