#include "diagd_internal.h"

int send_all(int fd, const char *data, size_t len) {
    ssize_t written;
    int result = -1;

    while (len > 0) {
        written = send(fd, data, len, MSG_NOSIGNAL);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            goto out;
        }
        if (written == 0) {
            errno = EPIPE;
            goto out;
        }
        data += written;
        len -= (size_t)written;
    }
    result = 0;

out:
    return result;
}

int remaining_ms(const struct timespec *deadline) {
    struct timespec now;
    long long milliseconds;
    int result = -1;

    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) {
        goto out;
    }

    milliseconds = (long long)(deadline->tv_sec - now.tv_sec) * 1000LL +
                   (deadline->tv_nsec - now.tv_nsec) / 1000000LL;
    if (milliseconds <= 0) {
        result = 0;
    } else if (milliseconds > 2147483647LL) {
        result = 2147483647;
    } else {
        result = (int)milliseconds;
    }

out:
    return result;
}

int read_line_timeout(int fd, char *out, size_t cap, int timeout_ms, bool socket_fd) {
    struct timespec deadline;
    size_t used = 0;
    int wait_ms;
    struct pollfd descriptor;
    int ready;
    char character;
    ssize_t received;
    int result = -1;

    if (clock_gettime(CLOCK_MONOTONIC, &deadline) < 0) {
        goto out;
    }
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    while (used + 1 < cap) {
        wait_ms = remaining_ms(&deadline);
        if (wait_ms <= 0) {
            errno = ETIMEDOUT;
            goto out;
        }

        descriptor.fd = fd;
        descriptor.events = POLLIN | POLLHUP;
        descriptor.revents = 0;
        do {
            ready = poll(&descriptor, 1, wait_ms);
        } while (ready < 0 && errno == EINTR);
        if (ready <= 0) {
            if (ready == 0) {
                errno = ETIMEDOUT;
            }
            goto out;
        }
        if (descriptor.revents & (POLLERR | POLLNVAL)) {
            errno = EIO;
            goto out;
        }

        received = socket_fd ? recv(fd, &character, 1, 0)
                             : read(fd, &character, 1);
        if (received < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            goto out;
        }
        if (received == 0) {
            errno = EPIPE;
            goto out;
        }
        if (character == '\n') {
            out[used] = '\0';
            result = 0;
            goto out;
        }
        if ((unsigned char)character < 0x20 ||
            (unsigned char)character > 0x7e) {
            errno = EINVAL;
            goto out;
        }
        out[used++] = character;
    }

    errno = EMSGSIZE;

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
