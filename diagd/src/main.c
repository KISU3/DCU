#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static volatile sig_atomic_t shutdown_requested;

static void handle_signal(int signal_number)
{
    (void)signal_number;
    shutdown_requested = 1;
}

static int initialize_signals(void)
{
    struct sigaction action = {0};
    action.sa_handler = handle_signal;
    sigemptyset(&action.sa_mask);

    if (sigaction(SIGTERM, &action, NULL) < 0 ||
        sigaction(SIGINT, &action, NULL) < 0) {
        return -1;
    }

    return 0;
}

int main(void)
{
    if (initialize_signals() < 0) {
        perror("diagd: initialize signals");
        return EXIT_FAILURE;
    }

    fprintf(stderr, "diagd: started\n");

    while (!shutdown_requested) {
        struct timespec interval = {
            .tv_sec = 1,
            .tv_nsec = 0
        };

        while (nanosleep(&interval, &interval) < 0) {
            if (errno != EINTR) {
                perror("diagd: nanosleep");
                return EXIT_FAILURE;
            }
            if (shutdown_requested) break;
        }
    }

    fprintf(stderr, "diagd: stopped\n");
    return EXIT_SUCCESS;
}
