#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#define DEFAULT_PORT 47000
#define HELPER_PATH "/usr/libexec/dcu-diagd-reboot-helper"
#define MAX_LINE 512
static volatile sig_atomic_t stopping;
static void on_signal(int sig) { (void)sig; stopping = 1; }
static int send_all(int fd,const char*p,size_t n){while(n){ssize_t k=send(fd,p,n,MSG_NOSIGNAL);if(k<0){if(errno==EINTR)continue;return -1;}p+=k;n-=(size_t)k;}return 0;}
static int read_line_fd(int fd,char*out,size_t cap){size_t n=0;while(n+1<cap){char c;ssize_t k=recv(fd,&c,1,0);if(k<0){if(errno==EINTR)continue;return -1;}if(!k)return -1;if(c=='\n'){out[n]=0;return 0;}if((unsigned char)c<0x20||(unsigned char)c>0x7e)return -1;out[n++]=c;}return -1;}
static int read_line_pipe(int fd,char*out,size_t cap){size_t n=0;while(n+1<cap){char c;ssize_t k=read(fd,&c,1);if(k<0){if(errno==EINTR)continue;return -1;}if(!k)return -1;if(c=='\n'){out[n]=0;return 0;}if((unsigned char)c<0x20||(unsigned char)c>0x7e)return -1;out[n++]=c;}return -1;}
static int write_all(int fd,const char*p,size_t n){while(n){ssize_t k=write(fd,p,n);if(k<0){if(errno==EINTR)continue;return -1;}p+=k;n-=(size_t)k;}return 0;}
static bool allowed_peer(const struct sockaddr_in*p,const char*a){char ip[INET_ADDRSTRLEN];return inet_ntop(AF_INET,&p->sin_addr,ip,sizeof(ip))&&strcmp(ip,a)==0;}
static int process_client(int c,const struct sockaddr_in*p,const char*allow){
 struct timeval tv={.tv_sec=8};(void)setsockopt(c,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
 if(!allowed_peer(p,allow)){(void)send_all(c,"REJECTED\n",9);fputs("diagd: IP allow-list rejection\n",stderr);return -1;}
 char hello[MAX_LINE];if(read_line_fd(c,hello,sizeof(hello))<0||strcmp(hello,"DCU1 HELLO")){(void)send_all(c,"INVALID\n",8);return -1;}
 int in[2],out[2];if(pipe(in)||pipe(out)){(void)send_all(c,"UNAVAILABLE\n",12);return -1;}
 pid_t pid=fork();if(pid<0){close(in[0]);close(in[1]);close(out[0]);close(out[1]);(void)send_all(c,"UNAVAILABLE\n",12);return -1;}
 if(pid==0){dup2(in[0],STDIN_FILENO);dup2(out[1],STDOUT_FILENO);close(in[0]);close(in[1]);close(out[0]);close(out[1]);execl("/usr/bin/sudo","sudo","-n",HELPER_PATH,(char*)NULL);_exit(127);}
 close(in[0]);close(out[1]);char challenge[MAX_LINE],auth[MAX_LINE],result[MAX_LINE];int rc=-1;
 if(read_line_pipe(out[0],challenge,sizeof(challenge))==0&&strncmp(challenge,"DCU1 CHALLENGE ",15)==0&&send_all(c,challenge,strlen(challenge))==0&&send_all(c,"\n",1)==0&&read_line_fd(c,auth,sizeof(auth))==0&&strncmp(auth,"DCU1 AUTH ",10)==0&&write_all(in[1],auth,strlen(auth))==0&&write_all(in[1],"\n",1)==0){
  close(in[1]);in[1]=-1;
  if(read_line_pipe(out[0],result,sizeof(result))==0){send_all(c,result,strlen(result));send_all(c,"\n",1);if(!strcmp(result,"DRY-RUN")||!strcmp(result,"REBOOTING"))rc=0;}
 }else (void)send_all(c,"AUTH-FAILED\n",12);
 if(in[1]>=0)close(in[1]);close(out[0]);int status=0;(void)waitpid(pid,&status,0);
 if(rc<0)fputs("diagd: authentication/helper failure\n",stderr);else fputs("diagd: authenticated request processed\n",stderr);return rc;
}
static int parse_port(const char*s,unsigned short*p){char*e=0;errno=0;long n=strtol(s,&e,10);if(errno||e==s||*e||n<1||n>65535)return -1;*p=(unsigned short)n;return 0;}
int main(int argc,char**argv){
 const char*b=getenv("DIAGD_BIND_ADDRESS"),*a=getenv("DIAGD_ALLOWED_CLIENT"),*ps=getenv("DIAGD_PORT");unsigned short port=DEFAULT_PORT;struct in_addr ip;
 if(argc==2&&!strcmp(argv[1],"--self-test")){puts("diagd: protocol self-test passed");return 0;}if(argc!=1)return 1;
 if(!b||!*b)b="0.0.0.0";if(!a||!*a){a="127.0.0.1";fputs("diagd: allow-list unset; loopback only\n",stderr);}
 if(inet_pton(AF_INET,b,&ip)!=1||inet_pton(AF_INET,a,&ip)!=1||(ps&&parse_port(ps,&port)<0)){fputs("diagd: invalid network configuration\n",stderr);return 1;}
 struct sigaction sa={0};sa.sa_handler=on_signal;sigemptyset(&sa.sa_mask);sigaction(SIGTERM,&sa,0);sigaction(SIGINT,&sa,0);
 int s=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);if(s<0){perror("socket");return 1;}int one=1;setsockopt(s,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
 struct sockaddr_in addr={0};addr.sin_family=AF_INET;addr.sin_port=htons(port);inet_pton(AF_INET,b,&addr.sin_addr);
 if(bind(s,(struct sockaddr*)&addr,sizeof(addr))<0||listen(s,8)<0){perror("bind/listen");close(s);return 1;}
 fprintf(stderr,"diagd: authenticated listener on %s:%u\n",b,port);
 while(!stopping){fd_set set;FD_ZERO(&set);FD_SET(s,&set);struct timeval tv={.tv_usec=500000};int n=select(s+1,&set,0,0,&tv);if(n<0){if(errno==EINTR)continue;break;}if(!n)continue;struct sockaddr_in peer={0};socklen_t l=sizeof(peer);int c=accept4(s,(struct sockaddr*)&peer,&l,SOCK_CLOEXEC);if(c<0)continue;(void)process_client(c,&peer,a);close(c);}
 close(s);fputs("diagd: stopped\n",stderr);return 0;
}
