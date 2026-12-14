#define _GNU_SOURCE

#include <errno.h>
#include <dirent.h>
#include <poll.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef SYS_pidfd_open
#error "This build requires Linux headers that define SYS_pidfd_open"
#endif

#ifndef SYS_pidfd_send_signal
#error "This build requires SYS_pidfd_send_signal"
#endif

#ifndef P_PIDFD
#define P_PIDFD 3
#endif

#define MAX_EVENTS 32
#define MONITOR_INTERVAL_MS 100U
#define SHUTDOWN_GRACE_MS 5000U

extern char **environ;

enum child_setup_stage {
    CHILD_STAGE_SIGNAL_STATE = 1,
    CHILD_STAGE_STDIO,
    CHILD_STAGE_WORKING_DIRECTORY,
    CHILD_STAGE_GROUP,
    CHILD_STAGE_USER,
    CHILD_STAGE_FILE_DESCRIPTORS,
    CHILD_STAGE_EXEC
};

struct child_error {
    int stage;
    int error_number;
};

struct app_config {
    const char *name;
    const char *path;
    char *const *argv;
    char *const *envp;
    const char *working_directory;
    const char *stdin_path;
    const char *stdout_path;
    const char *stderr_path;
    bool set_gid;
    gid_t gid;
    bool set_uid;
    uid_t uid;
};

struct managed_app {
    const struct app_config *config;
    pid_t pid;
    int pidfd;
    bool running;
    bool recovery_pending;
    unsigned int retry_ticks;
};

/* launchd and diagd are built into the same directory. */
static char diagd_path[PATH_MAX];
static char *const diagd_argv[] = { "diagd", NULL };
static const struct app_config diagd_config = {
    .name = "diagd",
    .path = diagd_path,
    .argv = diagd_argv
};

static const struct app_config *const app_registry[] = {
    &diagd_config
};

static size_t app_count;

static int resolve_sibling_executable(char *path, size_t path_size,
                                      const char *name)
{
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

static int epoll_fd = -1;
static int signal_fd = -1;
static int shutdown_timer_fd = -1;
static int monitor_timer_fd = -1;
static struct managed_app *managed_apps;
static bool shutting_down;

static void log_errno(const char *operation, const char *app_name)
{
    if (app_name != NULL) {
        fprintf(stderr, "launchd: %s for %s: %s\n",
                operation, app_name, strerror(errno));
    } else {
        fprintf(stderr, "launchd: %s: %s\n", operation, strerror(errno));
    }
}

static int add_epoll_fd(int fd)
{
    struct epoll_event event = {
        .events = EPOLLIN,
        .data.fd = fd
    };

    return epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &event);
}

static int remove_epoll_fd(int fd)
{
    if (fd < 0) {
        return 0;
    }

    if (epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL) < 0 && errno != ENOENT) {
        return -1;
    }

    return 0;
}

static int create_timer(unsigned int delay_ms)
{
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

static void report_child_error(int fd, enum child_setup_stage stage, int error_number)
{
    const struct child_error error = {
        .stage = (int)stage,
        .error_number = error_number
    };
    const char *bytes = (const char *)&error;
    size_t remaining = sizeof(error);

    while (remaining > 0U) {
        ssize_t written = write(fd, bytes, remaining);
        if (written > 0) {
            bytes += written;
            remaining -= (size_t)written;
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

static void child_fail(int error_fd, enum child_setup_stage stage)
{
    int saved_errno = errno;
    report_child_error(error_fd, stage, saved_errno);
    _exit(127);
}

static int reset_child_signal_state(void)
{
    sigset_t empty_set;
    if (sigemptyset(&empty_set) < 0 ||
        sigprocmask(SIG_SETMASK, &empty_set, NULL) < 0) {
        return -1;
    }

    const int signals[] = {
        SIGTERM, SIGINT, SIGQUIT, SIGHUP, SIGPIPE, SIGCHLD
    };
    struct sigaction action = {0};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);

    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); ++i) {
        if (sigaction(signals[i], &action, NULL) < 0) {
            return -1;
        }
    }

    return 0;
}

static int redirect_one(const char *path, int target_fd, int flags)
{
    if (path == NULL) {
        return 0;
    }

    int fd = open(path, flags | O_CLOEXEC, 0644);
    if (fd < 0) {
        return -1;
    }

    if (fd != target_fd) {
        if (dup2(fd, target_fd) < 0) {
            int saved_errno = errno;
            close(fd);
            errno = saved_errno;
            return -1;
        }
        close(fd);
    }

    return 0;
}

static int close_unneeded_fds(int preserved_fd)
{
#ifdef SYS_close_range
    bool first_ok = syscall(SYS_close_range, 3U,
                            (unsigned int)preserved_fd - 1U, 0U) == 0;
    if (preserved_fd == 3) {
        first_ok = true;
    }
    if (first_ok &&
        syscall(SYS_close_range, (unsigned int)preserved_fd + 1U,
                UINT32_MAX, 0U) == 0) {
        return 0;
    }
    if (errno != ENOSYS && errno != EINVAL && errno != EBADF) {
        /* Fall through to the portable descriptor loop. */
    }
#endif

    struct rlimit limit;
    unsigned long max_fd = 65536UL;
    if (getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur != RLIM_INFINITY) {
        max_fd = (unsigned long)limit.rlim_cur;
    }

    for (unsigned long fd = 3UL; fd < max_fd; ++fd) {
        if ((int)fd != preserved_fd) {
            close((int)fd);
        }
    }

    return 0;
}

static void child_exec(const struct app_config *config, int error_fd)
{
    if (reset_child_signal_state() < 0) {
        child_fail(error_fd, CHILD_STAGE_SIGNAL_STATE);
    }

    if (redirect_one(config->stdin_path, STDIN_FILENO, O_RDONLY) < 0 ||
        redirect_one(config->stdout_path, STDOUT_FILENO,
                     O_WRONLY | O_CREAT | O_APPEND) < 0 ||
        redirect_one(config->stderr_path, STDERR_FILENO,
                     O_WRONLY | O_CREAT | O_APPEND) < 0) {
        child_fail(error_fd, CHILD_STAGE_STDIO);
    }

    if (config->working_directory != NULL &&
        chdir(config->working_directory) < 0) {
        child_fail(error_fd, CHILD_STAGE_WORKING_DIRECTORY);
    }

    if (config->set_gid && setgid(config->gid) < 0) {
        child_fail(error_fd, CHILD_STAGE_GROUP);
    }

    if (config->set_uid && setuid(config->uid) < 0) {
        child_fail(error_fd, CHILD_STAGE_USER);
    }

    if (close_unneeded_fds(error_fd) < 0) {
        child_fail(error_fd, CHILD_STAGE_FILE_DESCRIPTORS);
    }

    execve(config->path, config->argv,
           config->envp != NULL ? config->envp : environ);
    child_fail(error_fd, CHILD_STAGE_EXEC);
}

static const char *stage_name(int stage)
{
    switch (stage) {
    case CHILD_STAGE_SIGNAL_STATE: return "signal state";
    case CHILD_STAGE_STDIO: return "standard I/O setup";
    case CHILD_STAGE_WORKING_DIRECTORY: return "working directory";
    case CHILD_STAGE_GROUP: return "group privileges";
    case CHILD_STAGE_USER: return "user privileges";
    case CHILD_STAGE_FILE_DESCRIPTORS: return "file descriptor cleanup";
    case CHILD_STAGE_EXEC: return "execve";
    default: return "unknown child setup stage";
    }
}

static int read_exec_result(int fd, struct child_error *child_error)
{
    size_t received = 0U;
    char *destination = (char *)child_error;

    while (received < sizeof(*child_error)) {
        ssize_t count = read(fd, destination + received,
                             sizeof(*child_error) - received);
        if (count > 0) {
            received += (size_t)count;
        } else if (count == 0) {
            return received == 0U ? 0 : -2;
        } else if (errno == EINTR) {
            continue;
        } else {
            return -1;
        }
    }

    return 1;
}

static int start_app(struct managed_app *app);

static int open_pidfd(pid_t pid)
{
    return (int)syscall(SYS_pidfd_open, pid, 0U);
}

struct process_match { pid_t pid; int pidfd; };
struct process_matches { struct process_match *items; size_t count; };

static void close_matches(struct process_matches *matches)
{
    for (size_t i = 0; i < matches->count; ++i) close(matches->items[i].pidfd);
    free(matches->items);
    matches->items = NULL;
    matches->count = 0U;
}

static int pidfd_alive(int fd)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int rc;
    do { rc = poll(&pfd, 1U, 0); } while (rc < 0 && errno == EINTR);
    return rc < 0 ? -1 : (rc == 0 ? 1 : 0);
}

/* Match exact executable identity, not comm/argv; pidfd prevents PID-reuse kills. */
static int find_app_processes(const struct app_config *config,
                              struct process_matches *matches)
{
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
            if (alive < 0) { closedir(dir); close_matches(matches); errno = e; return -1; }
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
            if (alive < 0) { closedir(dir); close_matches(matches); errno = e; return -1; }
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
    if (e != 0) { close_matches(matches); errno = e; return -1; }
    if (inaccessible > 0U && !access_warning_logged) {
        fprintf(stderr,
                "launchd: skipped %zu inaccessible process(es) while scanning %s; "
                "duplicate detection is limited to visible processes\n",
                inaccessible, config->name);
        access_warning_logged = true;
    }
    return 0;
}

static void kill_matches(struct process_matches *matches, const char *name)
{
    for (size_t i = 0; i < matches->count; ++i) {
        if (syscall(SYS_pidfd_send_signal, matches->items[i].pidfd,
                    SIGKILL, NULL, 0U) < 0 && errno != ESRCH)
            log_errno("send SIGKILL to duplicate instance", name);
    }
}

static void monitor_apps(void)
{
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

static int create_monitor_timer(void)
{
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

static int reap_pidfd(struct managed_app *app)
{
    siginfo_t info;
    memset(&info, 0, sizeof(info));
    if (waitid((idtype_t)P_PIDFD, (id_t)app->pidfd, &info, WEXITED) < 0) {
        int saved_errno = errno;
        if (saved_errno == EINVAL || saved_errno == ENOSYS) {
            int status;
            pid_t result;
            do { result = waitpid(app->pid, &status, 0); }
            while (result < 0 && errno == EINTR);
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

static int start_app_once(struct managed_app *app)
{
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

static int start_app(struct managed_app *app)
{
    int result = start_app_once(app);
    if (result < 0) {
        app->retry_ticks = 10U;
        fprintf(stderr, "launchd: %s start failed; retry delayed by 1000ms\n",
                app->config->name);
    }
    return result;
}

static void begin_shutdown(void)
{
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

static bool all_apps_stopped(void)
{
    for (size_t i = 0; i < app_count; ++i) {
        if (managed_apps[i].running) {
            return false;
        }
    }
    return true;
}

static void handle_child_exit(struct managed_app *app)
{
    fprintf(stderr, "launchd: %s (pid %ld) exited\n",
            app->config->name, (long)app->pid);
    (void)reap_pidfd(app);
}

static int initialize_signals(void)
{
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

static void handle_signal_events(void)
{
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

int main(void)
{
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
