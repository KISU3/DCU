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
    int fd = -1;
    size_t used = 0;
    ssize_t count;
    int result = -1;

    fd = open(SECRET_FILE, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        goto out;
    }
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) ||
        st.st_uid != 0 || (st.st_mode & 077) != 0 || st.st_size != 32) {
        errno = EPERM;
        goto out;
    }

    while (used < 32) {
        count = read(fd, out + used, 32 - used);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            goto out;
        }
        if (count == 0) {
            errno = EIO;
            goto out;
        }
        used += (size_t)count;
    }
    result = 0;

out:
    if (fd >= 0) {
        close(fd);
    }
    return result;
}

void to_hex(const unsigned char *src, size_t len, char *dst) {
    static const char digits[] = "0123456789abcdef";
    size_t index;

    for (index = 0; index < len; ++index) {
        dst[index * 2] = digits[src[index] >> 4];
        dst[index * 2 + 1] = digits[src[index] & 0x0f];
    }
    dst[len * 2] = '\0';
}

static int hex_nibble(char character) {
    int result = -1;

    if (character >= '0' && character <= '9') {
        result = character - '0';
    } else if (character >= 'a' && character <= 'f') {
        result = character - 'a' + 10;
    }

    return result;
}

int from_hex_32(const char *src, unsigned char dst[32]) {
    size_t index;
    int high;
    int low;
    int result = -1;

    if (strlen(src) != 64) {
        goto out;
    }
    for (index = 0; index < 32; ++index) {
        high = hex_nibble(src[index * 2]);
        low = hex_nibble(src[index * 2 + 1]);
        if (high < 0 || low < 0) {
            goto out;
        }
        dst[index] = (unsigned char)((high << 4) | low);
    }
    result = 0;

out:
    return result;
}

int write_all(int fd, const char *data, size_t len) {
    ssize_t written;
    int result = -1;

    while (len > 0) {
        written = write(fd, data, len);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            goto out;
        }
        if (written == 0) {
            errno = EIO;
            goto out;
        }
        data += written;
        len -= (size_t)written;
    }
    result = 0;

out:
    return result;
}
