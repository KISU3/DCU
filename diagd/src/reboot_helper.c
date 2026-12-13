#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <sys/reboot.h>
#include <linux/reboot.h>
#define SECRET_FILE "/etc/dcu/diagd.key"
#define REPLAY_FILE "/var/lib/dcu-diagd/nonces"
#define CLIENT_ID "windows-admin"
#define TTL_SECONDS 30
static int load_secret(unsigned char out[32]){
 struct stat st;int fd=open(SECRET_FILE,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0)return -1;
 if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=0||(st.st_mode&077)!=0||st.st_size!=32){close(fd);errno=EPERM;return -1;}
 size_t n=0;while(n<32){ssize_t k=read(fd,out+n,32-n);if(k<0){if(errno==EINTR)continue;close(fd);return -1;}if(!k){close(fd);return -1;}n+=(size_t)k;}close(fd);return 0;
}
static int tohex(const unsigned char*p,size_t n,char*out){static const char h[]="0123456789abcdef";for(size_t i=0;i<n;i++){out[2*i]=h[p[i]>>4];out[2*i+1]=h[p[i]&15];}out[2*n]=0;return 0;}
static int nibble(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;return -1;}
static int fromhex(const char*s,unsigned char*out,size_t n){if(strlen(s)!=2*n)return -1;for(size_t i=0;i<n;i++){int hi=nibble(s[2*i]),lo=nibble(s[2*i+1]);if(hi<0||lo<0)return -1;out[i]=(unsigned char)((hi<<4)|lo);}return 0;}
static int record_nonce(const char *nonce, time_t now)
{
    int fd = open(REPLAY_FILE, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    struct stat st;
    if (flock(fd, LOCK_EX) < 0 || fstat(fd, &st) ||
        !S_ISREG(st.st_mode) || st.st_uid != 0 ||
        (st.st_mode & 077) != 0 || st.st_size > 1048576) {
        flock(fd, LOCK_UN); close(fd); return -1;
    }

    size_t cap = (size_t)st.st_size + 128;
    char *input = calloc(cap + 1, 1);
    char *output = calloc(cap + 1, 1);
    if (!input || !output) {
        free(input); free(output); flock(fd, LOCK_UN); close(fd); return -1;
    }
    ssize_t got = pread(fd, input, (size_t)st.st_size, 0);
    if (got != st.st_size) {
        free(input); free(output); flock(fd, LOCK_UN); close(fd); return -1;
    }

    size_t used = 0;
    int duplicate = 0;
    char *save = NULL;
    for (char *line = strtok_r(input, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        long ts = 0;
        char saved[65] = {0}, extra = 0;
        if (sscanf(line, "%ld %64[0-9a-f] %c", &ts, saved, &extra) != 2 ||
            strlen(saved) != 64) continue;
        if (ts < (long)(now - TTL_SECONDS)) continue;
        if (CRYPTO_memcmp(saved, nonce, 64) == 0) duplicate = 1;
        int n = snprintf(output + used, cap + 1 - used, "%ld %s\n", ts, saved);
        if (n < 0 || (size_t)n >= cap + 1 - used) {
            duplicate = 1; break;
        }
        used += (size_t)n;
    }
    if (!duplicate) {
        int n = snprintf(output + used, cap + 1 - used, "%ld %s\n",
                         (long)now, nonce);
        if (n < 0 || (size_t)n >= cap + 1 - used) duplicate = 1;
        else used += (size_t)n;
    }
    if (!duplicate && (ftruncate(fd, 0) < 0 ||
        pwrite(fd, output, used, 0) != (ssize_t)used || fsync(fd) < 0))
        duplicate = 1;
    OPENSSL_cleanse(input, cap + 1);
    OPENSSL_cleanse(output, cap + 1);
    free(input); free(output);
    flock(fd, LOCK_UN); close(fd);
    return duplicate ? -1 : 0;
}
int main(void){
 unsigned char secret[32],nonce[32],expected[EVP_MAX_MD_SIZE],supplied[32];unsigned int mlen=0;
 char noncehex[65],auth[256],client[64],machex[129],payload[256];
 if(load_secret(secret)<0){puts("AUTH-FAILED");return 2;}
 size_t random_bytes = 0;
 while (random_bytes < sizeof(nonce)) {
  ssize_t got = getrandom(nonce + random_bytes,
                          sizeof(nonce) - random_bytes, 0);
  if (got < 0) {
   if (errno == EINTR) continue;
   OPENSSL_cleanse(secret, 32);
   puts("AUTH-FAILED");
   return 2;
  }
  if (got == 0) {
   OPENSSL_cleanse(secret, 32);
   puts("AUTH-FAILED");
   return 2;
  }
  random_bytes += (size_t)got;
 }
 tohex(nonce,32,noncehex);time_t issued=time(NULL);printf("DCU1 CHALLENGE %ld %s\n",(long)issued,noncehex);fflush(stdout);
 int used=0;
 if(!fgets(auth,sizeof(auth),stdin)||sscanf(auth,"DCU1 AUTH %63s %128s%n",client,machex,&used)!=2||auth[used]!='\n'||auth[used+1]!='\0'||strcmp(client,CLIENT_ID)||strlen(machex)!=64){OPENSSL_cleanse(secret,32);puts("AUTH-FAILED");return 2;}
 int n=snprintf(payload,sizeof(payload),"DCU1\n%s\n%ld\n%s\nreboot\n",CLIENT_ID,(long)issued,noncehex);
 if(n<0||(size_t)n>=sizeof(payload)||!HMAC(EVP_sha256(),secret,32,(unsigned char*)payload,(size_t)n,expected,&mlen)||fromhex(machex,supplied,32)<0||mlen!=32||CRYPTO_memcmp(expected,supplied,32)!=0||time(NULL)<issued||time(NULL)-issued>TTL_SECONDS||record_nonce(noncehex,time(NULL))<0){
  OPENSSL_cleanse(secret,32);OPENSSL_cleanse(expected,sizeof(expected));OPENSSL_cleanse(supplied,32);puts("AUTH-FAILED");return 2;
 }
 OPENSSL_cleanse(secret,32);OPENSSL_cleanse(expected,sizeof(expected));OPENSSL_cleanse(supplied,32);
#ifndef DCU_ENABLE_REAL_REBOOT
 puts("DRY-RUN");fflush(stdout);return 0;
#else
 puts("REBOOTING");fflush(stdout);sync();if(reboot(RB_AUTOBOOT)<0){puts("REBOOT-FAILED");return 3;}return 0;
#endif
}
