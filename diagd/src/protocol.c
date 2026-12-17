#include "diagd_internal.h"

bool allowed_peer(const struct sockaddr_in *peer, const char *allow) {
    char ip[INET_ADDRSTRLEN];
    bool result = false;

    if (inet_ntop(AF_INET, &peer->sin_addr, ip, sizeof(ip)) != NULL) {
        result = strcmp(ip, allow) == 0;
    }

    return result;
}

bool valid_hello(const char *line) {
    return strcmp(line, "DCU1 HELLO") == 0 ||
           strcmp(line, "DCU1 HELLO GET_RESET_REASON") == 0;
}

int parse_port(const char *text, unsigned short *port) {
    const char *cursor;
    char *end = NULL;
    long value;
    int result = -1;

    if (text == NULL || *text == '\0') {
        goto out;
    }
    for (cursor = text; *cursor; ++cursor) {
        if (*cursor < '0' || *cursor > '9') {
            goto out;
        }
    }

    errno = 0;
    value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        value < 1 || value > 65535) {
        goto out;
    }

    *port = (unsigned short)value;
    result = 0;

out:
    return result;
}
