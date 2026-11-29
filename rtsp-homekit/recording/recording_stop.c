/* Explicit host-requested drain through a pinned shared mapping. No PID signal:
 * a reused /proc pathname cannot redirect this request after open/mmap. */
#define _POSIX_C_SOURCE 200809L
#include "recording_ipc.h"
#include <sys/stat.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <time.h>
#include <string.h>
static uint64_t stop_ms(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
static int proc_fd_path(const char *p){
 if(strncmp(p,"/proc/",6))return 0;
 p+=6;
 if(*p<'1'||*p>'9')return 0;
 while(*p>='0'&&*p<='9')p++;
 if(strncmp(p,"/fd/",4))return 0;
 p+=4;
 if(*p<'0'||*p>'9')return 0;
 while(*p>='0'&&*p<='9')p++;
 return !*p;
}
/* A WAITING writer has never admitted producers or opened a recording. After
 * its lock is released, distinguish that clean empty stop from an incomplete
 * drain. Configuration is published once and never cleared; also require every
 * queue cursor to be untouched. Do not invent producer acknowledgements. */
static int recording_never_started(const struct recording_shared *s){
#define READ(field) __atomic_load_n(&s->field,__ATOMIC_ACQUIRE)
 if(READ(worker_state)!=RI_STOPPED||READ(error)||READ(producer_error)||
    READ(configured)||READ(producer_done)||READ(producers_stopped)||READ(stop_requested)!=1||
    (READ(storage_state)!=RI_STORAGE_OFF&&READ(storage_state)!=RI_STORAGE_WAITING))return 0;
 const struct fq_state *queues[]={&s->video_state,&s->audio_state};
 for(unsigned i=0;i<2;i++){
  const struct fq_state *q=queues[i];
  if(__atomic_load_n(&q->head,__ATOMIC_ACQUIRE)||__atomic_load_n(&q->tail,__ATOMIC_ACQUIRE)||
     __atomic_load_n(&q->byte_head,__ATOMIC_ACQUIRE)||__atomic_load_n(&q->byte_tail,__ATOMIC_ACQUIRE)||
     __atomic_load_n(&q->lost,__ATOMIC_ACQUIRE))return 0;
 }
 return 1;
#undef READ
}
static int recording_stop_path(const char *path){
 if(!proc_fd_path(path))return 2;
 /* Following this proc fd link is intentional. Require the anonymous private
  * shared regular file and exact version before making any write. */
 int fd=open(path,O_RDWR|O_CLOEXEC);if(fd<0)return 3;
 struct stat st;struct recording_view v;void *mem=MAP_FAILED;int result=3;
 if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||
    (st.st_mode&0777)!=0600||st.st_nlink||st.st_size!=(off_t)sizeof(struct recording_shared))goto out;
 mem=mmap(0,sizeof(struct recording_shared),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
 if(mem==MAP_FAILED||ri_bind(&v,mem,sizeof(struct recording_shared)))goto out;
 unsigned state=__atomic_load_n(&v.shared->worker_state,__ATOMIC_ACQUIRE);
 if(state==RI_READY||state==RI_WAITING){if(ri_request_stop(&v))goto out;}
 else if(state!=RI_STOPPING&&state!=RI_STOPPED&&state!=RI_FAILED)goto out;
 uint64_t start=stop_ms();if(!start)goto out;
 for(;;){
  state=__atomic_load_n(&v.shared->worker_state,__ATOMIC_ACQUIRE);
  struct flock lock={.l_type=F_WRLCK,.l_whence=SEEK_SET};
  if(fcntl(fd,F_GETLK,&lock))goto out;
  if((state==RI_STOPPED||state==RI_FAILED)&&lock.l_type==F_UNLCK){
   printf("{\"writer_released\":true,\"drained\":%s%s,\"error\":%u}\n",
          state==RI_STOPPED&&__atomic_load_n(&v.shared->producer_done,__ATOMIC_ACQUIRE)?"true":"false",
          recording_never_started(v.shared)?",\"not_started\":true":"",
          __atomic_load_n(&v.shared->error,__ATOMIC_ACQUIRE));result=0;break;
  }
  uint64_t limit=(ri_ordered_stop(&v)?RI_ORDERED_STOP_MAX_MS:RI_STOP_MS)+2000u;
  uint64_t now=stop_ms();if(!now||now<start||now-start>limit){result=4;break;}
  struct timespec delay={0,10000000};nanosleep(&delay,0);
 }
out:
 if(mem!=MAP_FAILED)munmap(mem,sizeof(struct recording_shared));
 close(fd);return result;
}
