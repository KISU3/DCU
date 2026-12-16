#ifndef DCU_DIAGD_HELPER_INTERNAL_H
#define DCU_DIAGD_HELPER_INTERNAL_H
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <sys/reboot.h>
#include <linux/reboot.h>
#ifndef SECRET_FILE
#define SECRET_FILE "/etc/dcu/diagd.key"
#endif
#ifndef REPLAY_DIR
#define REPLAY_DIR "/var/lib/dcu-diagd"
#endif
#define REPLAY_NAME "nonces"
#define LOCK_NAME "nonces.lock"
#define CLIENT_ID "windows-admin"
#ifndef DCU_RESET_REASON_DIR
#define DCU_RESET_REASON_DIR "/var/lib/dcu-resetreason"
#endif
#define TTL_SECONDS 30
#define MAX_REPLAY_BYTES (1024U * 1024U)
int load_secret(unsigned char [32]);
void to_hex(const unsigned char *,size_t,char *);
int from_hex_32(const char *,unsigned char [32]);
int write_all(int,const char *,size_t);
int record_nonce(const char *,time_t);
int consume_reset_reason(void);
#ifdef DCU_ENABLE_REAL_REBOOT
int write_reset_reason(void);
#endif
int helper_run_authenticated_action(const char *);
#endif
