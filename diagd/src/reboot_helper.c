#include "helper_internal.h"

int main(int argc, char **argv) {
    if (argc != 2 ||
        (strcmp(argv[1], "reboot") != 0 &&
         strcmp(argv[1], "get_reset_reason") != 0 &&
         strcmp(argv[1], "consume_reset_reason") != 0)) {
        puts("AUTH-FAILED");
        return 2;
    }

    if (strcmp(argv[1], "consume_reset_reason") == 0) {
        return consume_reset_reason();
    }

    return helper_run_authenticated_action(argv[1]);
}
