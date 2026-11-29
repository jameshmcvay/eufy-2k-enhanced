/* Private standalone SD writer. Native capture only supplies shared encoded
 * queues; filesystem operations and libc structures stay in this process. */
#define _POSIX_C_SOURCE 200809L
#include "recording_ipc.h"
#include "recorder_worker.h"
#include "recorder_sink.h"
#include "recorder_recovery.h"
#include "recording_drain.h"
#include <sys/stat.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#ifndef RECORDING_PROFILE_GATE
#define RECORDING_PROFILE_GATE "/tmp/eufy-streaming/recording-profile-ready"
#endif
/* Bound profile admission, not the absence of removable storage. Startup may
 * spend 300s waiting for native encoders plus the delayed check and its lock.
 * Once that profile is ready, the writer can wait for a card without expiring
 * otherwise healthy streaming. Producer/running-track timers are unchanged. */
#define RECORDING_ADMISSION_MS 480000u
static int profile_ready(void){
 const char *mode=getenv("EUFY_MP4_BOOT_GATE");if(!mode)return 1;
 if(strcmp(mode,"1"))return -1;
 int fd=open(RECORDING_PROFILE_GATE,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
 if(fd<0)return errno==ENOENT?0:-1;
 struct stat st;
 int valid=!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_uid==geteuid()&&
           (st.st_mode&0777)==0600&&st.st_size==0;
 close(fd);return valid?1:-1;
}
struct recording_output {struct recorder_sink *sink;struct recording_view *view;struct recorder_worker *worker;};
/* The writer runs behind capture; name a clip for its first frame, not for now. */
static void backdate(struct recording_output *o){
 int32_t behind=(int32_t)(__atomic_load_n(&o->view->shared->capture_ms,__ATOMIC_ACQUIRE)-(uint32_t)(o->worker->origin/1000));
 o->sink->backdate_s=behind>0&&behind<600000?(unsigned)behind/1000:0;
}
static int output_open(void *opaque,struct mp4_writer *writer,const struct mp4_config *config){
 struct recording_output *o=opaque;struct recording_shared *s=o->view->shared;
 backdate(o);
 if(s->video_codec==RI_HEVC)return rs_open_hevc(o->sink,writer,config,s->hvcc,s->hvcc_size);
 if(s->video_codec==RI_AVC)return rs_open(o->sink,writer,config);
 return -1;
}
static int output_close(void *opaque,int failed){
 return rs_close(((struct recording_output *)opaque)->sink,failed);
}
static int output_open_timed(void *opaque,struct mp4_writer *writer,const struct mp4_config *config,
 const uint64_t first[2],unsigned preroll){
 struct recording_output *o=opaque;struct recording_shared *s=o->view->shared;
 if(s->video_codec!=RI_AVC&&s->video_codec!=RI_HEVC)return -1;
 backdate(o);
 return rs_open_timed(o->sink,writer,config,s->video_codec==RI_HEVC?s->hvcc:0,
                     s->video_codec==RI_HEVC?s->hvcc_size:0,first,preroll);
}
static volatile sig_atomic_t stopping;
static void stop(int sig){(void)sig;stopping=1;}
static uint64_t milliseconds(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
struct recovery_service {
 struct recording_view *view;struct recorder_worker *worker;
 uint64_t *last,*track_seen;uint32_t *heads;
 int writer_failed;unsigned error,busy;
};
/* Recovery runs in this process, under the same pool lock. Between bounded
 * reads/copy chunks, service the NORMAL worker (not a discard-only consumer).
 * Never destroy/reopen a sink recursively; propagate failures to the main loop.
 * Kernel-blocked SD I/O remains subject to the same limitations as recording. */
static int service_recovery(void *opaque){
 struct recovery_service *c=opaque;struct recording_view *v=c->view;
 for(unsigned i=0;i<32;i++){
  if(stopping||ri_stop_requested(v)||__atomic_load_n(&v->shared->producer_done,__ATOMIC_ACQUIRE)||
     __atomic_load_n(&v->shared->producer_error,__ATOMIC_ACQUIRE))return -1;
  int r=rw_step(c->worker);if(r<0){c->writer_failed=1;return -1;}
  uint64_t now=milliseconds();
  if(!now||now<*c->last){c->error=6;return -1;}
  if(r>0)*c->last=now;
  __atomic_store_n(&v->shared->worker_heartbeat_ms,(uint32_t)now,__ATOMIC_RELEASE);
  uint32_t current[2]={__atomic_load_n(&v->shared->video_state.head,__ATOMIC_ACQUIRE),
                       __atomic_load_n(&v->shared->audio_state.head,__ATOMIC_ACQUIRE)};
  for(unsigned t=0;t<2;t++){
   if(current[t]!=c->heads[t]){c->heads[t]=current[t];c->track_seen[t]=now;}
   else if(now-c->track_seen[t]>10000)c->error=7;
  }
  if(now-*c->last>10000)c->error=7;
  if(c->error)return -1;
  if(!r)return 0;
 }
 c->busy=1;return -1; /* Let a large live backlog win over repair work. */
}
static int number(const char *s,unsigned low,unsigned high,unsigned *out){
 char *end;unsigned long n=strtoul(s,&end,10);if(!*s||*end||n<low||n>high)return -1;*out=(unsigned)n;return 0;
}
static void *mapping(int fd,int initialize){
 /* POSIX record locks are process-owned even when the descriptor was inherited
  * from a common launcher. Keep fd open until exit to exclude another writer. */
 struct flock lock={.l_type=F_WRLCK,.l_whence=SEEK_SET};struct stat st;
 if(fcntl(fd,F_SETLK,&lock)||fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||
    (st.st_mode&0777)!=0600||st.st_nlink>1||st.st_size!=(initialize?0:(off_t)sizeof(struct recording_shared)))return MAP_FAILED;
 if(initialize&&ftruncate(fd,sizeof(struct recording_shared)))return MAP_FAILED;
 return mmap(0,sizeof(struct recording_shared),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
}
static int open_sink(struct recorder_sink *sink,char **argv,unsigned managed,const char *layout){
 if(layout&&!strcmp(layout,"events"))return rs_init_folder(sink,argv[3],argv[4],256u*1024*1024,"Camera00",0,(int)managed);
 if(layout)return rs_init_folder(sink,argv[3],argv[4],256u*1024*1024,"video","continue",(int)managed);
 return managed?rs_init_managed(sink,argv[3],argv[4],256u*1024*1024):
                rs_init(sink,argv[3],argv[4],argv[5],256u*1024*1024);
}
int main(int argc,char **argv){
 unsigned fd,seconds=60;
 if(argc<3||number(argv[2],3,1024,&fd))return 2;
 int initialize=!strcmp(argv[1],"init"),resume=!strcmp(argv[1],"resume");
 if((initialize&&argc!=3)||(!initialize&&((strcmp(argv[1],"run")&&!resume)||argc!=7||number(argv[6],1,3600,&seconds))))return 2;
 const char *retention=getenv("EUFY_MP4_RETENTION");
 if(retention&&strcmp(retention,"off")&&strcmp(retention,"oldest"))return 2;
 unsigned managed=retention&&!strcmp(retention,"oldest");
 /* Vendor folders and timestamp names; absent keeps the eufy-mp4 layout. */
 const char *layout=getenv("EUFY_MP4_LAYOUT");
 if(layout&&strcmp(layout,"continuous")&&strcmp(layout,"events"))return 2;
 unsigned events=layout&&!strcmp(layout,"events");
 /* An event clip is split at the vendor's two minutes; argv keeps its shape. */
 if(events)seconds=120;
 if(layout)rs_time_zone("/etc/TZ");
 const char *timing=getenv("EUFY_MP4_TIMED");if(timing&&strcmp(timing,"1"))return 2;
 unsigned timed=timing!=0; /* internal opt-in until hardware/recovery qualification */
 void *mem=mapping((int)fd,initialize);if(mem==MAP_FAILED)return 3;
 if(initialize){int r=ri_init(mem,sizeof(struct recording_shared));munmap(mem,sizeof(struct recording_shared));close((int)fd);return r?4:0;}
 struct recording_view view;
 if(ri_bind(&view,mem,sizeof(struct recording_shared))||__atomic_load_n(&view.shared->worker_state,__ATOMIC_ACQUIRE)!=(resume?RI_READY:RI_CREATED)||
    (resume&&(ri_stop_requested(&view)||
     __atomic_load_n(&view.shared->producer_done,__ATOMIC_ACQUIRE)||
     __atomic_load_n(&view.shared->producer_error,__ATOMIC_ACQUIRE)||
     __atomic_load_n(&view.shared->error,__ATOMIC_ACQUIRE)))){munmap(mem,sizeof(struct recording_shared));close((int)fd);return 4;}
 if((resume&&ri_ordered_stop(&view)!=(int)timed)||(!resume&&timed&&ri_enable_ordered_stop(&view))){
  munmap(mem,sizeof(struct recording_shared));close((int)fd);return 4;
 }
 signal(SIGINT,stop);signal(SIGTERM,stop);signal(SIGHUP,SIG_IGN);signal(SIGPIPE,SIG_IGN);
 struct recorder_sink sink;struct recorder_worker worker;struct mp4_config config;
 struct recorder_recovery recovery;rr_init(&recovery);
 struct recording_output output={&sink,&view,&worker};uint32_t motion_count=0;
 unsigned char *video=malloc(RI_VIDEO_BYTES),audio[AQ_PACKET_BYTES];int sink_ready=0,worker_ready=0;unsigned error=0;
 unsigned recovering=0;uint64_t retry_at=0,resume_sequence=0,discarded=0,total_segments=0,total_bytes=0;
 uint32_t stop_audio_tail=0;
 uint64_t stop_progress=0,stop_started=0,last=milliseconds(),track_seen[2]={last,last};uint32_t heads[2]={0,0};
 if(!video||!last){error=1;goto done;}
 if(resume){
  /* Exclusive mapping lock proves the previous worker has exited. Keep the
   * producers READY; consume stale packets through their normal queue API. */
  recovering=1;retry_at=last;
  __atomic_store_n(&view.shared->storage_state,RI_STORAGE_WAITING,__ATOMIC_RELEASE);
  printf("{\"state\":\"waiting-storage\"}\n");fflush(stdout);
  goto running;
 }
 /* Let native startup proceed: it may be responsible for mounting the SD.
  * Producers remain dormant in WAITING, so no queue can fill during admission. */
 if(ri_worker_state(&view,RI_WAITING,0)){error=3;goto done;}
 uint64_t admission_started=last;unsigned profile_admitted=0;
 for(;;){
  if(ri_stop_requested(&view))goto done;
  uint64_t now=milliseconds();
  if(stopping||!now||now<last){error=2;goto done;}
  int profile=profile_ready();
  if(profile<0||(profile_admitted&&!profile)){error=8;goto done;}
  if(profile){
   profile_admitted=1;
   __atomic_store_n(&view.shared->storage_state,RI_STORAGE_WAITING,__ATOMIC_RELEASE);
   if(!open_sink(&sink,argv,managed,layout))break;
  }else if(now-admission_started>RECORDING_ADMISSION_MS){error=2;goto done;}
  last=now;
  __atomic_store_n(&view.shared->worker_heartbeat_ms,(uint32_t)now,__ATOMIC_RELEASE);
  struct timespec delay={profile?1:0,profile?0:100000000};nanosleep(&delay,0);
 }
 sink_ready=1;
 __atomic_store_n(&view.shared->storage_state,RI_STORAGE_READY,__ATOMIC_RELEASE);
 last=milliseconds();track_seen[0]=track_seen[1]=last;
 __atomic_store_n(&view.shared->worker_heartbeat_ms,(uint32_t)last,__ATOMIC_RELEASE);
 if(ri_worker_state(&view,RI_READY,0)){error=3;goto done;}
 printf("{\"state\":\"ready\"}\n");fflush(stdout);
running:
 for(;;){
  if((stopping||ri_stop_requested(&view))&&!stop_started){
   stop_started=stop_progress=milliseconds();
   stop_audio_tail=__atomic_load_n(&view.audio.state->tail,__ATOMIC_ACQUIRE);
   if(!stop_started||ri_request_stop(&view)){error=9;break;}
  }
  if(stop_started){
   uint64_t now=milliseconds();
   if(!now||now<stop_progress||now-stop_started>(timed?RI_ORDERED_STOP_MAX_MS:RI_STOP_MS)){error=9;break;}
   /* Once audio has stopped producing, its tail advances only as the writer
    * consumes the finite backlog. Video can keep arriving until release. */
   if(timed){
    uint32_t tail=__atomic_load_n(&view.audio.state->tail,__ATOMIC_ACQUIRE);
    if(tail!=stop_audio_tail&&(__atomic_load_n(&view.shared->producers_stopped,__ATOMIC_ACQUIRE)&2u))stop_progress=now;
    stop_audio_tail=tail;
   }
   if(timed&&now-stop_progress>RI_ORDERED_STOP_IDLE_MS){error=9;break;}
  }
  if(__atomic_load_n(&view.shared->producer_error,__ATOMIC_ACQUIRE)){error=4;break;}
  if(recovering){
   uint64_t now=milliseconds();if(!now||now<last){error=6;break;}
   __atomic_store_n(&view.shared->worker_heartbeat_ms,(uint32_t)now,__ATOMIC_RELEASE);
   if(!stop_started&&!__atomic_load_n(&view.shared->producer_done,__ATOMIC_ACQUIRE)&&now>=retry_at){
    retry_at=now+1000;
    int r=open_sink(&sink,argv,managed,layout);
    if(!r){
     if(sink.sequence<resume_sequence)sink.sequence=resume_sequence;
     sink_ready=1;recovering=0;last=now;track_seen[0]=track_seen[1]=now;
     recovery.next_scan_ms=0;
     uint32_t count=__atomic_load_n(&view.shared->storage_recoveries,__ATOMIC_RELAXED);
     if(count<UINT32_MAX)__atomic_store_n(&view.shared->storage_recoveries,count+1,__ATOMIC_RELEASE);
     __atomic_store_n(&view.shared->storage_state,RI_STORAGE_READY,__ATOMIC_RELEASE);
     printf("{\"state\":\"storage-restored\"}\n");fflush(stdout);
     /* Unread packets survived the writer exit. Rejoin the normal worker at
      * its next keyframe instead of discarding them merely because this is
      * a resume. Missing/unavailable storage still drains bounded queues. */
     continue;
    }
   }
   if(recording_drain(&view,video,RI_VIDEO_BYTES,audio,sizeof(audio),&discarded)){error=4;break;}
   if(timed&&stop_started&&(__atomic_load_n(&view.shared->producers_stopped,__ATOMIC_ACQUIRE)&2)&&
      view.audio.state->head==view.audio.state->tail&&ri_release_video(&view)){error=9;break;}
   __atomic_store_n(&view.shared->storage_discards,discarded>UINT32_MAX?UINT32_MAX:(uint32_t)discarded,__ATOMIC_RELEASE);
   if(__atomic_load_n(&view.shared->producer_done,__ATOMIC_ACQUIRE)){error=10;break;}
   struct timespec delay={0,10000000};nanosleep(&delay,0);continue;
  }
  if(!worker_ready&&__atomic_load_n(&view.shared->configured,__ATOMIC_ACQUIRE)){
   if(ri_config(&view,&config)||rw_init(&worker,&view.video,&view.audio,video,RI_VIDEO_BYTES,audio,sizeof(audio),
       &config,(uint64_t)seconds*1000000,output_open,output_close,&output)){error=4;break;}
   if(timed&&rw_enable_timed(&worker,output_open_timed)){error=4;break;}
   worker.statistics=&view.shared->worker_statistics;
   worker.events=events;
   worker_ready=1;last=milliseconds();track_seen[0]=track_seen[1]=last;
   heads[0]=__atomic_load_n(&view.shared->video_state.head,__ATOMIC_ACQUIRE);
   heads[1]=__atomic_load_n(&view.shared->audio_state.head,__ATOMIC_ACQUIRE);
  }
  if(timed&&stop_started&&(__atomic_load_n(&view.shared->producers_stopped,__ATOMIC_ACQUIRE)&2)){
   if(worker_ready){
    if(rw_track_finished(&worker,1)){error=5;break;}
    if(rw_track_drained(&worker,1)&&ri_release_video(&view)){error=9;break;}
   }else if(view.audio.state->head==view.audio.state->tail&&ri_release_video(&view)){error=9;break;}
  }
  if(worker_ready&&events){
   struct recording_shared *s=view.shared;
   uint32_t count=__atomic_load_n(&s->motion_count,__ATOMIC_ACQUIRE);
   if(count!=motion_count){motion_count=count;worker.motion_ms=__atomic_load_n(&s->motion_ms,__ATOMIC_ACQUIRE);worker.motion_seen=1;}
   worker.motion_known=__atomic_load_n(&s->motion_source,__ATOMIC_ACQUIRE)==1;
   worker.newest_ms=__atomic_load_n(&s->capture_ms,__ATOMIC_ACQUIRE);
   worker.event_flush=stop_started!=0;
  }
  if(__atomic_load_n(&view.shared->producer_done,__ATOMIC_ACQUIRE)){
   if(worker_ready&&rw_finish(&worker))error=5;
   break;
  }
  int result=worker_ready?rw_step(&worker):0;
  if(timed&&worker_ready&&result==0&&!stop_started){
   struct recovery_service service={&view,&worker,&last,track_seen,heads,0,0,0};
   int repair=rr_step(&recovery,&sink,milliseconds(),service_recovery,&service);
   if(repair<0){
    rr_close(&recovery);
    /* A recoverable file/storage problem must not force a healthy live writer
     * to restart. Stop and writer failures follow their existing main path. */
    recovery.next_scan_ms=milliseconds()+(service.busy?5000u:300000u);
   }
   if(service.writer_failed)result=-1;
   if(service.error){error=service.error;break;}
  }
  if(result<0){
   if(!sink.storage_failed||stop_started){error=5;break;}
   total_segments+=worker.segments;total_bytes+=sink.bytes;resume_sequence=sink.sequence;
   rr_close(&recovery);rs_destroy(&sink);sink_ready=worker_ready=0;recovering=1;retry_at=milliseconds()+1000;
   __atomic_store_n(&view.shared->storage_state,RI_STORAGE_WAITING,__ATOMIC_RELEASE);
   printf("{\"state\":\"waiting-storage\"}\n");fflush(stdout);continue;
  }
  uint64_t now=milliseconds();if(!now||now<last){error=6;break;}
  __atomic_store_n(&view.shared->worker_heartbeat_ms,(uint32_t)now,__ATOMIC_RELEASE);
  if(worker_ready&&!stop_started){
   uint32_t current[2]={__atomic_load_n(&view.shared->video_state.head,__ATOMIC_ACQUIRE),__atomic_load_n(&view.shared->audio_state.head,__ATOMIC_ACQUIRE)};
   for(unsigned i=0;i<2;i++){if(current[i]!=heads[i]){heads[i]=current[i];track_seen[i]=now;}else if(now-track_seen[i]>10000)error=7;}
   if(error)break;
  }
  if(result>0){last=now;continue;}
  /* Holding media back for an event's lead-in is not a stalled writer. */
  if(events&&worker_ready&&(worker.ready[0]||worker.ready[1]))last=now;
  if(now-last>(worker_ready?10000u:60000u)){error=7;break;}
  struct timespec delay={0,10000000};nanosleep(&delay,0);
 }
done:
 /* SIGTERM requests a bounded two-producer drain. If either callback stalls,
  * error 9 closes available media without claiming a complete shutdown. */
 (void)ri_worker_state(&view,error?RI_FAILED:RI_STOPPING,error);
 if(worker_ready&&rw_stop(&worker)&&!error){error=5;__atomic_store_n(&view.shared->error,error,__ATOMIC_RELEASE);__atomic_store_n(&view.shared->worker_state,RI_FAILED,__ATOMIC_RELEASE);}
 if(!error)(void)ri_worker_state(&view,RI_STOPPED,0);
 printf("{\"state\":\"%s\",\"error\":%u,\"segments\":%llu,\"bytes\":%llu,\"storage_recoveries\":%u,\"storage_discards\":%llu,\"files_repaired\":%llu,\"recovery_unsupported\":%llu,\"recovery_io_failed\":%llu,\"recovery_deferred\":%llu}\n",error?"failed":"stopped",error,
  (unsigned long long)(total_segments+(worker_ready?worker.segments:0)),(unsigned long long)(total_bytes+(sink_ready?sink.bytes:0)),
  __atomic_load_n(&view.shared->storage_recoveries,__ATOMIC_ACQUIRE),(unsigned long long)discarded,
  (unsigned long long)recovery.repaired,(unsigned long long)recovery.unsupported,
  (unsigned long long)recovery.io_failed,(unsigned long long)recovery.deferred);
 rr_close(&recovery);
 if(sink_ready)rs_destroy(&sink);
 free(video);munmap(mem,sizeof(struct recording_shared));close((int)fd);return error?1:0;
}
