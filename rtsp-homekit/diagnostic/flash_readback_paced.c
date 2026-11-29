/* Read-only firmware verification helper. Never opens a device for writing, never changes
 * other camera processes' scheduling, and bounds its own lifetime. A low-priority process and
 * explicit pauses keep a full flash verification from monopolizing capture.
 * Hardware benefit must be measured; this is not a firmware writer. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#ifndef APPFS_PATH
#define APPFS_PATH "/dev/mtdblock3"
#endif
#ifndef APPFS_BYTES
#define APPFS_BYTES 0xe00000u
#endif
#ifndef KERNEL_PATH
#define KERNEL_PATH "/dev/mtdblock1"
#endif
#ifndef KERNEL_BYTES
#define KERNEL_BYTES 0x280000u
#endif
static int output(const unsigned char *p,size_t n){
 while(n){ssize_t w=write(STDOUT_FILENO,p,n);if(w<0&&errno==EINTR)continue;
  if(w<=0)return -1;
  p+=(size_t)w;n-=(size_t)w;}
 return 0;
}
int main(int argc,char **argv){
 if(argc!=2)return 2;
 const char *path;size_t expected;
 if(!strcmp(argv[1],"appfs")){path=APPFS_PATH;expected=APPFS_BYTES;}
 else if(!strcmp(argv[1],"kernel")){path=KERNEL_PATH;expected=KERNEL_BYTES;}
 else return 2;
 alarm(180);
 if(setpriority(PRIO_PROCESS,0,19))return 3;
 int fd=open(path,O_RDONLY);if(fd<0)return 3;
 unsigned char data[65536];size_t total=0,used=0;
 while(total<expected){
  size_t want=expected-total;if(want>4096)want=4096;
  if(want>sizeof(data)-used)want=sizeof(data)-used;
  ssize_t n=read(fd,data+used,want);
  if(n<0&&errno==EINTR)continue;
  if(n<=0){close(fd);return 4;}
  total+=(size_t)n;used+=(size_t)n;
  if(used==sizeof(data)){if(output(data,used)){close(fd);return 5;}used=0;}
  struct timespec delay={0,20000000};
  while(nanosleep(&delay,&delay)){if(errno!=EINTR){close(fd);return 6;}}
 }
 unsigned char extra;ssize_t n;
 do{n=read(fd,&extra,1);}while(n<0&&errno==EINTR);
 close(fd);if(n!=0)return 4;
 return used&&output(data,used)?5:0;
}
