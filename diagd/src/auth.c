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

    if (load_secret(secret) < 0) {
        puts("AUTH-FAILED");
        return 2;
    }

    size_t random_len = 0;
    while (random_len < sizeof(nonce)) {
        ssize_t n = getrandom(nonce + random_len,
                              sizeof(nonce) - random_len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            OPENSSL_cleanse(secret, sizeof(secret));
            puts("AUTH-FAILED");
            return 2;
        }
        if (n == 0) {
            OPENSSL_cleanse(secret, sizeof(secret));
            puts("AUTH-FAILED");
            return 2;
        }
        random_len += (size_t)n;
    }

    to_hex(nonce, sizeof(nonce), nonce_hex);
    time_t issued = time(NULL);
    if (issued < 0) {
        OPENSSL_cleanse(secret, sizeof(secret));
        OPENSSL_cleanse(nonce, sizeof(nonce));
        puts("AUTH-FAILED");
        return 2;
    }

    printf("DCU1 CHALLENGE %lld %s\n", (long long)issued, nonce_hex);
    fflush(stdout);

    int consumed = 0;
    if (!fgets(auth, sizeof(auth), stdin) ||
        sscanf(auth, "DCU1 AUTH %63s %128s%n", client, mac_hex, &consumed) != 2 ||
        consumed <= 0 || (size_t)consumed + 1 >= sizeof(auth) ||
        auth[consumed] != '\n' || auth[consumed + 1] != '\0' ||
        strcmp(client, CLIENT_ID) != 0 || strlen(mac_hex) != 64) {
        OPENSSL_cleanse(secret, sizeof(secret));
        OPENSSL_cleanse(nonce, sizeof(nonce));
        puts("AUTH-FAILED");
        return 2;
    }

    int payload_len = snprintf(payload, sizeof(payload),
                               "DCU1\n%s\n%lld\n%s\n%s\n",
                               CLIENT_ID, (long long)issued, nonce_hex, action);

    time_t now = time(NULL);
    int valid = payload_len >= 0 &&
                (size_t)payload_len < sizeof(payload) &&
                HMAC(EVP_sha256(), secret, sizeof(secret),
                     (const unsigned char *)payload, (size_t)payload_len,
                     expected, &mac_len) != NULL &&
                from_hex_32(mac_hex, supplied) == 0 &&
                mac_len == 32 &&
                CRYPTO_memcmp(expected, supplied, 32) == 0 &&
                now >= issued && now - issued <= TTL_SECONDS &&
                record_nonce(nonce_hex, now) == 0;

    OPENSSL_cleanse(secret, sizeof(secret));
    OPENSSL_cleanse(nonce, sizeof(nonce));
    OPENSSL_cleanse(expected, sizeof(expected));
    OPENSSL_cleanse(supplied, sizeof(supplied));
    OPENSSL_cleanse(payload, sizeof(payload));

    if (!valid) {
        puts("AUTH-FAILED");
        return 2;
    }

    if (strcmp(action, "get_reset_reason") == 0) {
        puts("AUTH-OK");
        fflush(stdout);
        return 0;
    }

#ifndef DCU_ENABLE_REAL_REBOOT
    puts("DRY-RUN");
    fflush(stdout);
    return 0;
#else
    if (write_reset_reason() < 0) {
        perror("resetreason write failed; reboot cancelled");
        puts("REBOOT-FAILED");
        return 3;
    }
    puts("REBOOTING");
    fflush(stdout);
    sync();
    if (reboot(RB_AUTOBOOT) < 0) {
        puts("REBOOT-FAILED");
        return 3;
    }
    return 0;
#endif

}
