#include "helper_internal.h"

int helper_run_authenticated_action(const char *action) {
    unsigned char secret[32] = {0};
    unsigned char nonce[32] = {0};
    unsigned char expected[EVP_MAX_MD_SIZE] = {0};
    unsigned char supplied[32] = {0};
    unsigned int mac_len = 0;
    char nonce_hex[65] = {0};
    char auth[256] = {0};
    char client[64] = {0};
    char mac_hex[129] = {0};
    char payload[256] = {0};
    size_t random_len = 0;
    ssize_t random_count;
    time_t issued = 0;
    time_t now = 0;
    int consumed = 0;
    int payload_len = -1;
    int valid = 0;
    int result = 2;
    bool response_sent = false;

    if (load_secret(secret) < 0) {
        goto out;
    }

    while (random_len < sizeof(nonce)) {
        random_count = getrandom(nonce + random_len,
                                 sizeof(nonce) - random_len, 0);
        if (random_count < 0) {
            if (errno == EINTR) {
                continue;
            }
            goto out;
        }
        if (random_count == 0) {
            errno = EIO;
            goto out;
        }
        random_len += (size_t)random_count;
    }

    to_hex(nonce, sizeof(nonce), nonce_hex);
    issued = time(NULL);
    if (issued < 0) {
        goto out;
    }

    printf("DCU1 CHALLENGE %lld %s\n", (long long)issued, nonce_hex);
    fflush(stdout);

    if (!fgets(auth, sizeof(auth), stdin) ||
        sscanf(auth, "DCU1 AUTH %63s %128s%n", client, mac_hex, &consumed) != 2 ||
        consumed <= 0 || (size_t)consumed + 1 >= sizeof(auth) ||
        auth[consumed] != '\n' || auth[consumed + 1] != '\0' ||
        strcmp(client, CLIENT_ID) != 0 || strlen(mac_hex) != 64) {
        goto out;
    }

    payload_len = snprintf(payload, sizeof(payload),
                           "DCU1\n%s\n%lld\n%s\n%s\n",
                           CLIENT_ID, (long long)issued, nonce_hex, action);
    now = time(NULL);
    valid = payload_len >= 0 &&
            (size_t)payload_len < sizeof(payload) &&
            now >= issued && now - issued <= TTL_SECONDS &&
            HMAC(EVP_sha256(), secret, sizeof(secret),
                 (const unsigned char *)payload, (size_t)payload_len,
                 expected, &mac_len) != NULL &&
            from_hex_32(mac_hex, supplied) == 0 &&
            mac_len == 32 &&
            CRYPTO_memcmp(expected, supplied, 32) == 0 &&
            record_nonce(nonce_hex, now) == 0;
    if (!valid) {
        goto out;
    }

    if (strcmp(action, "get_reset_reason") == 0) {
        puts("AUTH-OK");
        fflush(stdout);
        response_sent = true;
        result = 0;
        goto out;
    }

#ifndef DCU_ENABLE_REAL_REBOOT
    puts("DRY-RUN");
    fflush(stdout);
    response_sent = true;
    result = 0;
#else
    if (write_reset_reason() < 0) {
        perror("resetreason write failed; reboot cancelled");
        puts("REBOOT-FAILED");
        response_sent = true;
        result = 3;
        goto out;
    }
    puts("REBOOTING");
    fflush(stdout);
    response_sent = true;
    sync();
    if (reboot(RB_AUTOBOOT) < 0) {
        puts("REBOOT-FAILED");
        result = 3;
    } else {
        result = 0;
    }
#endif

out:
    OPENSSL_cleanse(secret, sizeof(secret));
    OPENSSL_cleanse(nonce, sizeof(nonce));
    OPENSSL_cleanse(expected, sizeof(expected));
    OPENSSL_cleanse(supplied, sizeof(supplied));
    OPENSSL_cleanse(payload, sizeof(payload));
    if (!response_sent && result == 2) {
        puts("AUTH-FAILED");
    }
    return result;
}
