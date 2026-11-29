#ifndef EUFY_RECORDING_NATIVE_H
#define EUFY_RECORDING_NATIVE_H
/* Exact-vendor callback glue, enabled only by an inherited recorder mapping.
 * Included after WORD/FN/pointer and af_packet definitions. Mapping and callback
 * code remain resident until process exit: no concurrent unmap/unload race. */
#include "../recording/recording_ingress.h"
#include "../streaming/homekit_source_tap.h"
#include "../recording/recording_delayed.h"
extern void *malloc(size_t);extern void free(void *);
#ifdef __mips__
_Static_assert(sizeof(void *)==4&&sizeof(long)==4,"native o32 mmap ABI");
extern void *mmap(void *,size_t,int,int,int,long);extern int munmap(void *,size_t);
#else
#include <sys/mman.h>
#endif
extern int clock_gettime(int,void *);
static struct recording_ingress rn_ingress;
static struct recording_delayed *rn_delayed;
static unsigned rn_enabled;
static uint32_t rn_error,rn_registered,rn_video_frames,rn_video_seen,rn_worker_stalled;
static uint32_t rn_heartbeat_sample_ms,rn_heartbeat_seen_ms;
static uint64_t rn_input_index;
static void rn_fail(unsigned error){
 uint32_t empty=0;
 __atomic_compare_exchange_n(&rn_error,&empty,error,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
 if(rn_enabled){
  uint32_t clear=0,error_code=(error==3||error==5)?RI_BAD_VIDEO:RI_BAD_AUDIO;
  __atomic_compare_exchange_n(&rn_ingress.view.shared->producer_error,&clear,error_code,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
 }
}
static int rn_alive(void){
 return rn_enabled&&!__atomic_load_n(&rn_error,__ATOMIC_ACQUIRE)&&
  __atomic_load_n(&rn_ingress.view.shared->worker_state,__ATOMIC_ACQUIRE)==RI_READY;
}
static int rn_attachable(void){
 unsigned state=__atomic_load_n(&rn_ingress.view.shared->worker_state,__ATOMIC_ACQUIRE);
 return state==RI_READY||state==RI_WAITING;
}
/* Events-only recording reads the vendor's HomeKit motion property, the same
 * guarded bytes the ONVIF motion source reads. 0 unchecked, 1 readable, 2 not.
 * Unreadable, or detection switched off, makes the writer keep everything. */
static unsigned rn_events,rn_motion_checked;
static void rn_motion(void){
 if(!rn_motion_checked){
  static const uint32_t guards[][2]={{0x4bcb34,0x3c02010b},{0x4bcb38,0x244227c8},{0x4bcb3c,0x90430014},
   {0x4bbabc,0xa0430014},{0x4bbb44,0xa0400014},{0x5513a4,0xa0437198}};
  rn_motion_checked=1;
  for(unsigned i=0;i<sizeof(guards)/sizeof(guards[0]);i++)if(WORD(guards[i][0])!=guards[i][1])rn_motion_checked=2;
 }
 unsigned value=*(volatile unsigned char *)(uintptr_t)0x10b27dc,on=*(volatile unsigned char *)(uintptr_t)0x1177198;
 int readable=rn_motion_checked==1&&pointer(WORD(0x10b27c8))&&value<=1&&on==1;
 ri_motion(&rn_ingress.view,readable,readable&&value);
}
static int rn_video(const void *data,unsigned size,unsigned a2,unsigned a3,
                    unsigned a4,unsigned a5,unsigned a6,unsigned a7,
                    uint64_t timestamp,unsigned a10,unsigned a11){
 (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;(void)a7;(void)a10;(void)a11;
 hkst_video(data,size,timestamp);
 if(rn_enabled)__atomic_fetch_add(&rn_video_seen,1,__ATOMIC_RELAXED);
 if(rn_alive()){
  if(__atomic_load_n(&rn_ingress.view.shared->producers_stopped,__ATOMIC_ACQUIRE)&1)return 0;
  if(ri_track_stop_requested(&rn_ingress.view,0)){
   if(rc_finish(&rn_ingress.capture,timestamp)<0)rn_fail(5);
   if(ri_producer_stopped(&rn_ingress.view,0))rn_fail(5);
   return 0;
  }
  __atomic_fetch_add(&rn_video_frames,1,__ATOMIC_RELAXED);
  if(rn_events)rn_motion();
  if(rg_video(&rn_ingress,data,size,timestamp)<0)rn_fail(5);
 }
 return 0;
}
static void rn_prepare(void){
 const char *text=getenv("EUFY_MP4_FD");if(!text)return;
 unsigned fd=0;if(!*text){rn_fail(1);return;}
 for(const char *p=text;*p;p++){
  if(*p<'0'||*p>'9'||fd>1024){rn_fail(1);return;}fd=fd*10+(unsigned)(*p-'0');
 }
 if(fd<3||fd>1024||lseek((int)fd,0,2)!=(long)sizeof(struct recording_shared)){rn_fail(1);return;}
 void *mapping=mmap(0,sizeof(struct recording_shared),3,1,(int)fd,0);close((int)fd);
 if(mapping==(void *)-1){rn_fail(1);return;}
 void *a=malloc(RI_VIDEO_BYTES),*b=malloc(RI_VIDEO_BYTES);
 if(!a||!b||rg_init(&rn_ingress,mapping,sizeof(struct recording_shared),a,b,RI_VIDEO_BYTES)||
    !rn_attachable()){
  free(a);free(b);munmap(mapping,sizeof(struct recording_shared));rn_fail(1);return;
 }
 rn_delayed=malloc(sizeof(*rn_delayed));
 if(!rn_delayed){free(a);free(b);munmap(mapping,sizeof(struct recording_shared));rn_fail(1);return;}
 rd_init(rn_delayed,&rn_ingress.view);
 const char *layout=getenv("EUFY_MP4_LAYOUT");
 rn_events=layout&&layout[0]=='e'&&layout[1]=='v'&&layout[2]=='e'&&layout[3]=='n'&&layout[4]=='t'&&layout[5]=='s'&&!layout[6];
 rn_ingress.capture.warmup_keys=2;rn_enabled=1;
}
static void rn_tick(unsigned frame_number){
 unsigned recorder_alive=rn_alive();
 unsigned recorder_waiting=rn_enabled&&!__atomic_load_n(&rn_error,__ATOMIC_ACQUIRE)&&
  __atomic_load_n(&rn_ingress.view.shared->worker_state,__ATOMIC_ACQUIRE)==RI_WAITING&&
  __atomic_load_n(&rn_ingress.view.shared->storage_state,__ATOMIC_ACQUIRE)==RI_STORAGE_WAITING;
 if(!recorder_alive&&!recorder_waiting&&!hkst_active())return;
 if((recorder_alive||recorder_waiting)&&!(frame_number&127)){
  /* Snapshot the heartbeat before sampling time. A publication between a
   * time-first sample and the heartbeat load can be newer by one millisecond;
   * unsigned subtraction would then falsely look like a 49-day timeout. */
  uint32_t beat=__atomic_load_n(&rn_ingress.view.shared->worker_heartbeat_ms,__ATOMIC_ACQUIRE);
  struct {long sec,nsec;} now;
  if(clock_gettime(1,&now)||now.sec<0||now.nsec<0||now.nsec>=1000000000){rn_fail(2);return;}
  uint32_t ms=(uint32_t)((uint64_t)now.sec*1000+(unsigned long)now.nsec/1000000);
  rn_heartbeat_sample_ms=ms;rn_heartbeat_seen_ms=beat;
  /* A blocked storage syscall must not poison the capture queues forever.
   * Keep bounded SPSC production; publish the stall for health/status checks. */
  rn_worker_stalled=(uint32_t)(ms-beat)>5000;
 }
 if(__atomic_load_n(&rn_registered,__ATOMIC_ACQUIRE)||(!hkst_active()&&!audio_encoded_enabled(WORD(0xb38110),WORD(0xb38114))))return;
 uint32_t handler=WORD(0x1179bd8);if(!pointer(handler))return;
 uintptr_t slot=handler+0x60+4*10;
 if(WORD(slot)||WORD(0x6170a8)!=0x27bdffb8){rn_fail(3);return;}
 /* Channel zero, slot ten: shared by recorder and the optional HomeKit tap.
  * The API refuses occupied slots. While a card is absent this callback only
  * counts observed video: it cannot configure or fill the dormant recorder.
  * With no tap, retain the native AAC gate. */
 if(FN(0x6170a8,int(*)(void *,int,int,int))((void *)(uintptr_t)rn_video,10,0,0)||
    WORD(0x1179bd8)!=handler||WORD(slot)!=(uint32_t)(uintptr_t)rn_video){rn_fail(3);return;}
 __atomic_store_n(&rn_registered,1,__ATOMIC_RELEASE);
}
static int rn_audio_stopping(void){
 if(!rn_enabled)return 0;
 if(__atomic_load_n(&rn_ingress.view.shared->producers_stopped,__ATOMIC_ACQUIRE)&2)return 1;
 if(!ri_stop_requested(&rn_ingress.view))return 0;
 if(rd_finish(rn_delayed)<0)rn_fail(4);
 if(ri_producer_stopped(&rn_ingress.view,1))rn_fail(4);
 return 1;
}
static void rn_audio_frame(uint64_t measured,unsigned valid,unsigned new_epoch){
 if(rn_alive()&&rn_audio_stopping())return;
 if(new_epoch)rn_input_index=0;
 if(!rn_alive())return;
 if(!valid){rn_fail(4);return;}
 if(!__atomic_load_n(&rn_ingress.view.shared->configured,__ATOMIC_ACQUIRE))return;
 if(rd_clock(rn_delayed,measured,rn_input_index)<0)rn_fail(4);
 rn_ingress.discontinuities=rn_delayed->boundaries;
}
static inline void rn_audio_capture_frame(uint64_t lo,uint64_t hi,unsigned reason,unsigned new_epoch){
 if(rn_alive()&&rn_audio_stopping())return;
 if(new_epoch)rn_input_index=0;
 if(!rn_alive()||!__atomic_load_n(&rn_ingress.view.shared->configured,__ATOMIC_ACQUIRE))return;
 if(rd_capture_clock(rn_delayed,lo,hi,reason,rn_input_index)<0)rn_fail(4);
 rn_ingress.discontinuities=rn_delayed->boundaries;
}
static inline void rn_audio_capture_muted(uint64_t lo,unsigned reason){
 if(!rn_alive()||rn_audio_stopping())return;
 if(!__atomic_load_n(&rn_ingress.view.shared->configured,__ATOMIC_ACQUIRE))return;
 /* An unknown observation can end/drain existing audio but cannot advance a
  * timestamp watermark. Known lower bounds keep the watermark conservative. */
 int r=reason?rd_end(rn_delayed):rd_muted(rn_delayed,lo);
 if(r<0)rn_fail(4);
 rn_ingress.discontinuities=rn_delayed->boundaries;
}
static void rn_audio_done(void){rn_input_index+=960;}
static void rn_audio_muted(uint64_t measured,unsigned valid){
 if(!rn_alive()||rn_audio_stopping())return;
 if(!valid){rn_fail(4);return;}
 if(!__atomic_load_n(&rn_ingress.view.shared->configured,__ATOMIC_ACQUIRE))return;
 if(rd_muted(rn_delayed,measured)<0)rn_fail(4);
 rn_ingress.discontinuities=rn_delayed->boundaries;
}
static void rn_audio_packet(const struct af_packet *p){
 /* Admission can complete between frame-clock sampling and codec callback.
  * Wait for the next frame's anchor rather than fail or invent a timestamp. */
 if(!rn_alive()||!rn_delayed->active||
    (__atomic_load_n(&rn_ingress.view.shared->producers_stopped,__ATOMIC_ACQUIRE)&2))return;
 if(p->rate!=48000||p->samples!=1024||p->filter_delay_48_samples||
    rd_packet(rn_delayed,p->data,p->bytes,p->coded_sample_index,p->codec_delay_samples)<0)rn_fail(4);
}
#endif
