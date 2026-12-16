#include "diagd_internal.h"



int send_all(int fd, const char *data, size_t len) {
    while (len > 0) {
        ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = EPIPE;
            return -1;
        }
        data += n;
        len -= (size_t)n;
    }
    return 0;
}



int remaining_ms(const struct timespec *deadline) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return -1;

    long long ms = (long long)(deadline->tv_sec - now.tv_sec) * 1000LL +
                   (deadline->tv_nsec - now.tv_nsec) / 1000000LL;
    if (ms <= 0) return 0;
    if (ms > 2147483647LL) return 2147483647;
    return (int)ms;
}



int read_line_timeout(int fd, char *out, size_t cap, int timeout_ms, bool socket_fd) {
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) < 0) return -1;
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    size_t used = 0;
    while (used + 1 < cap) {
        int wait_ms = remaining_ms(&deadline);
        if (wait_ms <= 0) {
            errno = ETIMEDOUT;
            return -1;
        }

        struct pollfd pfd = {.fd = fd, .events = POLLIN | POLLHUP};
        int ready;
        do {
            ready = poll(&pfd, 1, wait_ms);
        } while (ready < 0 && errno == EINTR);
        if (ready <= 0) {
            if (ready == 0) errno = ETIMEDOUT;
            return -1;
        }
        if (pfd.revents & (POLLERR | POLLNVAL)) {
            errno = EIO;
            return -1;
        }

        char c;
        ssize_t n = socket_fd ? recv(fd, &c, 1, 0) : read(fd, &c, 1);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            return -1;
        }
        if (n == 0) {
            errno = EPIPE;
            return -1;
        }
        if (c == '\n') {
            out[used] = '\0';
            return 0;
        }
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) {
            errno = EINVAL;
            return -1;
        }
        out[used++] = c;
    }

    errno = EMSGSIZE;
    return -1;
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
