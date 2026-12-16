#include "launchd_internal.h"



int add_epoll_fd(int fd) {
    struct epoll_event event = {
        .events = EPOLLIN,
        .data.fd = fd
    };

    return epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &event);
}



int remove_epoll_fd(int fd) {
    if (fd < 0) {
        return 0;
    }

    if (epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL) < 0 && errno != ENOENT) {
        return -1;
    }

    return 0;
}



int create_timer(unsigned int delay_ms) {
    int fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (fd < 0) {
        return -1;
    }

    struct itimerspec timer = {0};
    timer.it_value.tv_sec = (time_t)(delay_ms / 1000U);
    timer.it_value.tv_nsec = (long)(delay_ms % 1000U) * 1000000L;

    if (timerfd_settime(fd, 0, &timer, NULL) < 0) {
        int saved_errno = errno;
        close(fd);
        errno = saved_errno;
        return -1;
    }

    return fd;
}



int reap_pidfd(struct managed_app *app) {
    siginfo_t info;
    memset(&info, 0, sizeof(info));
    if (waitid((idtype_t)P_PIDFD, (id_t)app->pidfd, &info, WEXITED) < 0) {
        int saved_errno = errno;
        if (saved_errno == EINVAL || saved_errno == ENOSYS) {
            int status;
            pid_t result;
            do {
                result = waitpid(app->pid, &status, 0);
            } while (result < 0 && errno == EINTR);
            if (result != app->pid) {
                if (result >= 0) errno = ECHILD;
                log_errno("waitpid fallback", app->config->name);
                return -1;
            }
        } else {
            errno = saved_errno;
            log_errno("waitid(P_PIDFD)", app->config->name);
            return -1;
        }
    }
    if (remove_epoll_fd(app->pidfd) < 0)
        log_errno("remove exited pidfd", app->config->name);
    close(app->pidfd);
    app->pidfd = -1;
    app->pid = -1;
    app->running = false;
    if (!shutting_down) {
        app->retry_ticks = 10U;
        fprintf(stderr, "launchd: %s exited; restart delayed by 1000ms\n",
                app->config->name);
    }
    return 0;
}



static int start_app_once(struct managed_app *app) {
    int error_pipe[2];
    if (pipe2(error_pipe, O_CLOEXEC) < 0) {
        log_errno("pipe2", app->config->name);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        log_errno("fork", app->config->name);
        close(error_pipe[0]);
        close(error_pipe[1]);
        return -1;
    }

    if (pid == 0) {
        close(error_pipe[0]);
        child_exec(app->config, error_pipe[1]);
        _exit(127);
    }

    close(error_pipe[1]);
    int pidfd = open_pidfd(pid);
    struct child_error child_error = {0};
    int exec_result = read_exec_result(error_pipe[0], &child_error);
    int saved_errno = errno;
    close(error_pipe[0]);
    errno = saved_errno;

    if (exec_result != 0) {
        if (exec_result == 1) {
            fprintf(stderr, "launchd: %s: child %s failed: %s\n",
                    app->config->name, stage_name(child_error.stage),
                    strerror(child_error.error_number));
        } else if (exec_result == -2) {
            fprintf(stderr, "launchd: %s: malformed child error-pipe response\n",
                    app->config->name);
        } else {
            log_errno("read child error pipe", app->config->name);
        }

        if (pidfd >= 0) {
            close(pidfd);
        }
        int status;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        return -1;
    }

    if (pidfd < 0) {
        log_errno("pidfd_open", app->config->name);
        kill(pid, SIGKILL);
        int status;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        return -1;
    }

    app->pid = pid;
    app->pidfd = pidfd;
    app->running = true;

    if (add_epoll_fd(pidfd) < 0) {
        log_errno("register pidfd", app->config->name);
        kill(pid, SIGKILL);
        reap_pidfd(app);
        return -1;
    }

    fprintf(stderr, "launchd: started %s (pid %ld)\n",
            app->config->name, (long)pid);
    return 0;
}



int start_app(struct managed_app *app) {
    int result = start_app_once(app);
    if (result < 0) {
        app->retry_ticks = 10U;
        fprintf(stderr, "launchd: %s start failed; retry delayed by 1000ms\n",
                app->config->name);
    }
    return result;
}



void monitor_apps(void) {
    for (size_t i = 0; i < app_count; ++i) {
        struct managed_app *app = &managed_apps[i];
        struct process_matches matches = {0};
        if (find_app_processes(app->config, &matches) < 0) {
            log_errno("scan registered application processes", app->config->name);
            continue; /* Fail closed: never start when process state is uncertain. */
        }

        if (matches.count > 1U) {
            fprintf(stderr, "launchd: duplicate %s instances (%zu); killing all\n",
                    app->config->name, matches.count);
            app->recovery_pending = true;
            kill_matches(&matches, app->config->name);
            close_matches(&matches);
            continue;
        }

        if (app->recovery_pending) {
            if (matches.count != 0U) {
                kill_matches(&matches, app->config->name);
                close_matches(&matches);
                continue;
            }
            close_matches(&matches);
            if (app->running) continue; /* Wait for child reaping before restart. */
            if (app->retry_ticks > 0U) {
                --app->retry_ticks;
                continue;
            }
            app->recovery_pending = false;
            fprintf(stderr, "launchd: %s duplicate recovery; restarting\n",
                    app->config->name);
            (void)start_app(app);
            continue;
        }

        if (matches.count == 0U && !app->running && !shutting_down) {
            if (app->retry_ticks > 0U) {
                --app->retry_ticks;
            } else {
                (void)start_app(app);
            }
        }
        /* One existing instance, managed or external: do not create another. */
        close_matches(&matches);
    }
}



void begin_shutdown(void) {
    if (shutting_down) {
        return;
    }

    shutting_down = true;
    fprintf(stderr, "launchd: shutdown requested\n");

    for (size_t i = 0; i < app_count; ++i) {
        struct managed_app *app = &managed_apps[i];
        if (app->running) {
            if (kill(app->pid, SIGTERM) < 0 && errno != ESRCH) {
                log_errno("send SIGTERM", app->config->name);
            }
        }
    }

    bool any_running = false;
    for (size_t i = 0; i < app_count; ++i) {
        any_running = any_running || managed_apps[i].running;
    }

    if (any_running) {
        shutdown_timer_fd = create_timer(SHUTDOWN_GRACE_MS);
        if (shutdown_timer_fd >= 0 && add_epoll_fd(shutdown_timer_fd) == 0) {
            return;
        }

        if (shutdown_timer_fd >= 0) {
            close(shutdown_timer_fd);
            shutdown_timer_fd = -1;
        }
        fprintf(stderr, "launchd: unable to create shutdown timer; forcing children to stop\n");
        for (size_t i = 0; i < app_count; ++i) {
            if (managed_apps[i].running) {
                kill(managed_apps[i].pid, SIGKILL);
            }
        }
    }
}



bool all_apps_stopped(void) {
    for (size_t i = 0; i < app_count; ++i) {
        if (managed_apps[i].running) {
            return false;
        }
    }
    return true;
}



void handle_child_exit(struct managed_app *app) {
    fprintf(stderr, "launchd: %s (pid %ld) exited\n",
            app->config->name, (long)app->pid);
    (void)reap_pidfd(app);
}
