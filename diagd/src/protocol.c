#include "diagd_internal.h"



bool allowed_peer(const struct sockaddr_in *peer, const char *allow) {
    char ip[INET_ADDRSTRLEN];
    return inet_ntop(AF_INET, &peer->sin_addr, ip, sizeof(ip)) &&
           strcmp(ip, allow) == 0;
}



bool valid_hello(const char *line) {
    return strcmp(line, "DCU1 HELLO") == 0 ||
           strcmp(line, "DCU1 HELLO GET_RESET_REASON") == 0;
}



int parse_port(const char *text, unsigned short *port) {
    if (!text || !*text) return -1;
    for (const char *p = text; *p; ++p) {
        if (*p < '0' || *p > '9') return -1;
    }

    errno = 0;
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end || value < 1 || value > 65535)
        return -1;

    *port = (unsigned short)value;
    return 0;
}
