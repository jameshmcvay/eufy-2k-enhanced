/* Private startup handoff: anonymous temporary shared memory, writer admission,
 * then exec the camera launcher with a single inherited descriptor. */
#define _POSIX_C_SOURCE 200809L
#include "recording_ipc.h"
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <errno.h>
static uint64_t ms(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
static void cleanup(pid_t child){
 if(child<=0)return;
 kill(child,SIGTERM);
 for(unsigned i=0;i<300;i++){
  pid_t r=waitpid(child,0,WNOHANG);if(r==child||(r<0&&errno==ECHILD))return;
  struct timespec delay={0,10000000};nanosleep(&delay,0);
 }
 kill(child,SIGKILL);
 /* Uninterruptible SD I/O must not make optional-recorder cleanup block
  * camera startup. The kernel will reap the orphan after I/O returns. */
 for(unsigned i=0;i<100;i++){
  pid_t r=waitpid(child,0,WNOHANG);if(r==child||(r<0&&errno==ECHILD))return;
  struct timespec delay={0,10000000};nanosleep(&delay,0);
 }
}
static int camera_only(char **argv){
 /* This branch is reached only before exec. Never replay a camera launch. */
 unsetenv("EUFY_MP4_FD");
 /* Without a recorder mapping, the audio module must not receive the flag
  * that requires verified plain-SD admission. Keep streaming available. */
 unsetenv("EUFY_PLAIN_SD");
 unsetenv("EUFY_MP4_BOOT_GATE");
 unsetenv("EUFY_MP4_RETENTION");
 unsetenv("EUFY_MP4_LAYOUT");
 fprintf(stderr,"Optional recorder unavailable; starting camera without MP4.\n");
 execv(argv[6],argv+6);return 4;
}
int main(int argc,char **argv){
 if(argc<7)return 2;
 umask(077);
 char path[]="/tmp/eufy-recorder-XXXXXX";int fd=mkstemp(path);
 if(fd<0)return camera_only(argv);
 /* Remove the name before sharing: later opens cannot replace/resize it. */
 if(unlink(path)||fchmod(fd,0600)||ftruncate(fd,sizeof(struct recording_shared))||fcntl(fd,F_SETFD,0)){close(fd);return camera_only(argv);}
 if(fd<3){int moved=fcntl(fd,F_DUPFD,3);close(fd);fd=moved;if(fd<0)return camera_only(argv);}
 void *memory=mmap(0,sizeof(struct recording_shared),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
 if(memory==MAP_FAILED){close(fd);return camera_only(argv);}
 if(ri_init(memory,sizeof(struct recording_shared))){munmap(memory,sizeof(struct recording_shared));close(fd);return camera_only(argv);}
 char number[16];snprintf(number,sizeof(number),"%d",fd);
 pid_t child=fork();
 if(!child){
  char *args[]={argv[1],"supervise",number,argv[2],argv[3],argv[4],argv[5],0};
  execv(argv[1],args);_exit(127);
 }
 if(child<0){munmap(memory,sizeof(struct recording_shared));close(fd);return camera_only(argv);}
 struct recording_shared *s=memory;uint64_t start=ms();int ready=0;
 while(start){
  int status;pid_t r=waitpid(child,&status,WNOHANG);
  if(r==child||(r<0&&errno==ECHILD)){child=-1;break;}
  if(r<0){if(errno==EINTR)continue;break;}
  uint32_t state=__atomic_load_n(&s->worker_state,__ATOMIC_ACQUIRE);
  if(state==RI_READY||state==RI_WAITING){ready=1;break;}
  uint64_t now=ms();if(state>=RI_STOPPING||!now||now<start||now-start>5000)break;
  struct timespec delay={0,10000000};nanosleep(&delay,0);
 }
 if(ready&&!setenv("EUFY_MP4_FD",number,1)){
  munmap(memory,sizeof(struct recording_shared));memory=MAP_FAILED;
  execv(argv[6],argv+6);
 }
 cleanup(child);
 if(memory!=MAP_FAILED)munmap(memory,sizeof(struct recording_shared));
 close(fd);return camera_only(argv);
}
