#ifndef LAUNCHD_INTERNAL_H
#define LAUNCHD_INTERNAL_H
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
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
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifndef SYS_pidfd_open
#error "This build requires Linux headers that define SYS_pidfd_open"
#endif
#ifndef SYS_pidfd_send_signal
#error "This build requires Linux headers that define SYS_pidfd_send_signal"
#endif
#ifndef P_PIDFD
#define P_PIDFD 3
#endif
#define MAX_EVENTS 32
#define MONITOR_INTERVAL_MS 100U
#define SHUTDOWN_GRACE_MS 5000U
enum child_setup_stage { CHILD_STAGE_SIGNAL_STATE=1, CHILD_STAGE_STDIO, CHILD_STAGE_WORKING_DIRECTORY, CHILD_STAGE_GROUP, CHILD_STAGE_USER, CHILD_STAGE_FILE_DESCRIPTORS, CHILD_STAGE_EXEC };
struct child_error { int stage; int error_number; };
struct app_config { const char *name; const char *path; char *const *argv; char *const *envp; const char *working_directory; const char *stdin_path; const char *stdout_path; const char *stderr_path; bool set_gid; gid_t gid; bool set_uid; uid_t uid; };
struct managed_app { const struct app_config *config; pid_t pid; int pidfd; bool running; bool recovery_pending; unsigned int retry_ticks; };
struct process_match { pid_t pid; int pidfd; };
struct process_matches { struct process_match *items; size_t count; };
extern int epoll_fd, shutdown_timer_fd;
extern struct managed_app *managed_apps;
extern size_t app_count;
extern bool shutting_down;
void log_errno(const char *,const char *);
int add_epoll_fd(int), remove_epoll_fd(int), create_timer(unsigned int);
void child_exec(const struct app_config *,int);
const char *stage_name(int);
int read_exec_result(int,struct child_error *);
int open_pidfd(pid_t);
void close_matches(struct process_matches *);
int find_app_processes(const struct app_config *,struct process_matches *);
void kill_matches(struct process_matches *,const char *);
int start_app(struct managed_app *), reap_pidfd(struct managed_app *);
void monitor_apps(void), begin_shutdown(void);
bool all_apps_stopped(void);
void handle_child_exit(struct managed_app *);
#endif
