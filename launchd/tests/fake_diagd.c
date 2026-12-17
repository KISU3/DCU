#include <signal.h>
#include <time.h>

static volatile sig_atomic_t stopping;

static void on_signal(int sig) {
    (void)sig;
    stopping = 1;
}

int main(void) {
    struct sigaction action = {0};
    struct timespec interval = {
        .tv_sec = 0,
        .tv_nsec = 100000000L
    };

    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);

    while (!stopping) {
        nanosleep(&interval, NULL);
    }

    return 0;
}
