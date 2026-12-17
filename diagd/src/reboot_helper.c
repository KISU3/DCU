#include "helper_internal.h"

int main(int argc, char **argv) {
    int result = 2;

    if (argc == 2 &&
        (strcmp(argv[1], "reboot") == 0 ||
         strcmp(argv[1], "get_reset_reason") == 0 ||
         strcmp(argv[1], "consume_reset_reason") == 0)) {
        if (strcmp(argv[1], "consume_reset_reason") == 0) {
            result = consume_reset_reason();
        } else {
            result = helper_run_authenticated_action(argv[1]);
        }
    } else {
        puts("AUTH-FAILED");
    }

    return result;
}
