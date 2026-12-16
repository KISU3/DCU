#include "helper_internal.h"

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

int load_secret(unsigned char out[32]) {
    struct stat st;
    int fd = open(SECRET_FILE, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;

    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_uid != 0 ||
        (st.st_mode & 077) != 0 || st.st_size != 32) {
        close(fd);
        errno = EPERM;
        return -1;
    }

    size_t used = 0;
    while (used < 32) {
        ssize_t n = read(fd, out + used, 32 - used);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (n == 0) {
            close(fd);
            errno = EIO;
            return -1;
        }
        used += (size_t)n;
    }

    close(fd);
    return 0;
}



void to_hex(const unsigned char *src, size_t len, char *dst) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        dst[i * 2] = digits[src[i] >> 4];
        dst[i * 2 + 1] = digits[src[i] & 0x0f];
    }
    dst[len * 2] = '\0';
}



static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}



int from_hex_32(const char *src, unsigned char dst[32]) {
    if (strlen(src) != 64) return -1;
    for (size_t i = 0; i < 32; ++i) {
        int hi = hex_nibble(src[i * 2]);
        int lo = hex_nibble(src[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        dst[i] = (unsigned char)((hi << 4) | lo);
    }
    return 0;
}



int write_all(int fd, const char *data, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, data, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        data += n;
        len -= (size_t)n;
    }
    return 0;
}
