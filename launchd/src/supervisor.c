#include "launchd_internal.h"

int add_epoll_fd(int fd) {
    struct epoll_event event = {
        .events = EPOLLIN,
        .data.fd = fd
    };
    int result;

    result = epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &event);
    return result;
}

int remove_epoll_fd(int fd) {
    int result = 0;

    if (fd >= 0 &&
        epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL) < 0 &&
        errno != ENOENT) {
        result = -1;
    }

    return result;
}

int create_timer(unsigned int delay_ms) {
    int fd = -1;
    struct itimerspec timer = {0};
    int saved_errno = 0;
    int result = -1;

    fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (fd < 0) {
        goto out;
    }

    timer.it_value.tv_sec = (time_t)(delay_ms / 1000U);
    timer.it_value.tv_nsec = (long)(delay_ms % 1000U) * 1000000L;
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

int reap_pidfd(struct managed_app *app) {
    siginfo_t info;
    int saved_errno = 0;
    int status = 0;
    pid_t wait_result = -1;
    int result = 0;

    memset(&info, 0, sizeof(info));
    if (waitid((idtype_t)P_PIDFD, (id_t)app->pidfd, &info, WEXITED) < 0) {
        saved_errno = errno;
        if (saved_errno == EINVAL || saved_errno == ENOSYS) {
            do {
                wait_result = waitpid(app->pid, &status, 0);
            } while (wait_result < 0 && errno == EINTR);
            if (wait_result != app->pid) {
                if (wait_result >= 0) {
                    errno = ECHILD;
                }
                log_errno("waitpid fallback", app->config->name);
                result = -1;
                goto out;
            }
        } else {
            errno = saved_errno;
            log_errno("waitid(P_PIDFD)", app->config->name);
            result = -1;
            goto out;
        }
    }

    if (remove_epoll_fd(app->pidfd) < 0) {
        log_errno("remove exited pidfd", app->config->name);
    }
    close(app->pidfd);
    app->pidfd = -1;
    app->pid = -1;
    app->running = false;
    if (!shutting_down) {
        app->retry_ticks = 10U;
        fprintf(stderr, "launchd: %s exited; restart delayed by 1000ms\n",
                app->config->name);
    }

out:
    return result;
}

static int start_app_once(struct managed_app *app) {
    int error_pipe[2] = {-1, -1};
    pid_t pid = -1;
    int pidfd = -1;
    struct child_error child_error = {0};
    int exec_result = -1;
    int saved_errno = 0;
    int status = 0;
    pid_t wait_result = -1;
    int result = -1;

    if (pipe2(error_pipe, O_CLOEXEC) < 0) {
        log_errno("pipe2", app->config->name);
        goto out;
    }

    pid = fork();
    if (pid < 0) {
        log_errno("fork", app->config->name);
        goto out;
    }

    if (pid == 0) {
        close(error_pipe[0]);
        child_exec(app->config, error_pipe[1]);
        _exit(127);
    }

    close(error_pipe[1]);
    error_pipe[1] = -1;
    pidfd = open_pidfd(pid);
    exec_result = read_exec_result(error_pipe[0], &child_error);
    saved_errno = errno;
    close(error_pipe[0]);
    error_pipe[0] = -1;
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
            pidfd = -1;
        }
        do {
            wait_result = waitpid(pid, &status, 0);
        } while (wait_result < 0 && errno == EINTR);
        goto out;
    }

    if (pidfd < 0) {
        log_errno("pidfd_open", app->config->name);
        (void)kill(pid, SIGKILL);
        do {
            wait_result = waitpid(pid, &status, 0);
        } while (wait_result < 0 && errno == EINTR);
        goto out;
    }

    app->pid = pid;
    app->pidfd = pidfd;
    app->running = true;
    pidfd = -1;

    if (add_epoll_fd(app->pidfd) < 0) {
        log_errno("register pidfd", app->config->name);
        (void)kill(app->pid, SIGKILL);
        (void)reap_pidfd(app);
        goto out;
    }

    fprintf(stderr, "launchd: started %s (pid %ld)\n",
            app->config->name, (long)pid);
    result = 0;

out:
    if (error_pipe[0] >= 0) {
        close(error_pipe[0]);
    }
    if (error_pipe[1] >= 0) {
        close(error_pipe[1]);
    }
    if (pidfd >= 0) {
        close(pidfd);
    }
    return result;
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
    size_t index;
    struct managed_app *app;
    struct process_matches matches;

    for (index = 0; index < app_count; ++index) {
        app = &managed_apps[index];
        matches.items = NULL;
        matches.count = 0U;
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
            if (app->running) {
                continue; /* Wait for child reaping before restart. */
            }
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
    size_t index;
    struct managed_app *app;
    bool any_running = false;
    bool timer_started = false;

    if (!shutting_down) {
        shutting_down = true;
        fprintf(stderr, "launchd: shutdown requested\n");

        for (index = 0; index < app_count; ++index) {
            app = &managed_apps[index];
            if (app->running &&
                kill(app->pid, SIGTERM) < 0 && errno != ESRCH) {
                log_errno("send SIGTERM", app->config->name);
            }
        }

        for (index = 0; index < app_count; ++index) {
            any_running = any_running || managed_apps[index].running;
        }

        if (any_running) {
            shutdown_timer_fd = create_timer(SHUTDOWN_GRACE_MS);
            if (shutdown_timer_fd >= 0 &&
                add_epoll_fd(shutdown_timer_fd) == 0) {
                timer_started = true;
            }

            if (!timer_started) {
                if (shutdown_timer_fd >= 0) {
                    close(shutdown_timer_fd);
                    shutdown_timer_fd = -1;
                }
                fprintf(stderr,
                        "launchd: unable to create shutdown timer; forcing children to stop\n");
                for (index = 0; index < app_count; ++index) {
                    if (managed_apps[index].running) {
                        (void)kill(managed_apps[index].pid, SIGKILL);
                    }
                }
            }
        }
    }
}

bool all_apps_stopped(void) {
    size_t index;
    bool result = true;

    for (index = 0; index < app_count; ++index) {
        if (managed_apps[index].running) {
            result = false;
            break;
        }
    }

    return result;
}

void handle_child_exit(struct managed_app *app) {
    fprintf(stderr, "launchd: %s (pid %ld) exited\n",
            app->config->name, (long)app->pid);
    (void)reap_pidfd(app);
}
