#ifndef DIAGD_INTERNAL_H
#define DIAGD_INTERNAL_H
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#define DEFAULT_PORT 47000
#ifndef HELPER_PATH
#define HELPER_PATH "/usr/libexec/dcu-diagd-reboot-helper"
#endif
#define MAX_LINE 512
#define IO_TIMEOUT_MS 8000
#define CHILD_EXIT_TIMEOUT_MS 1000
extern volatile sig_atomic_t stopping;
extern int reset_reason;
extern bool reset_reason_valid;
int send_all(int,const char *,size_t), remaining_ms(const struct timespec *);
int read_line_timeout(int,char *,size_t,int,bool), write_all(int,const char *,size_t);
bool allowed_peer(const struct sockaddr_in *,const char *);
bool valid_hello(const char *);
int parse_port(const char *,unsigned short *);
int load_reset_reason(void), process_client(int,const struct sockaddr_in *,const char *);
void reap_pending_child(void);
#endif
