#include "launchd_internal.h"
extern char **environ;



static void report_child_error(int fd, enum child_setup_stage stage, int error_number) {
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



static void child_fail(int error_fd, enum child_setup_stage stage) {
    int saved_errno = errno;
    report_child_error(error_fd, stage, saved_errno);
    _exit(127);
}



static int reset_child_signal_state(void) {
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



static int redirect_one(const char *path, int target_fd, int flags) {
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



static int close_unneeded_fds(int preserved_fd) {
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



void child_exec(const struct app_config *config, int error_fd) {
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



const char *stage_name(int stage) {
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



int read_exec_result(int fd, struct child_error *child_error) {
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
