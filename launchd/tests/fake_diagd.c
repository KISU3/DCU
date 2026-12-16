#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <time.h>
static volatile sig_atomic_t stopping;
static void on_signal(int sig){(void)sig;stopping=1;}
int main(void){struct sigaction a={0};a.sa_handler=on_signal;sigemptyset(&a.sa_mask);sigaction(SIGTERM,&a,NULL);sigaction(SIGINT,&a,NULL);while(!stopping){struct timespec t={.tv_sec=0,.tv_nsec=100000000L};nanosleep(&t,NULL);}return 0;}
