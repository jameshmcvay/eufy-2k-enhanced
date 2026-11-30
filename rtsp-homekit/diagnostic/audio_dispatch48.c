/* Exact-firmware startup integration for 48k capture, LC48 and ELD24.
 * Loaded by a boot trial before native main. No active-process patching. */
#include <stdint.h>
#include <stddef.h>
#include "../recording/audio_fanout.h"
#include "../recording/aac_transport.h"
#include "audio_dispatch_patch.h"
#include "detector_audio_gate.h"
#include "plain_sd_gate.h"
#include "encoder_buffer_gate.h"
#include "audio_vendor_bind.h"
#ifdef AUDIO_RESIDENCY_TRIAL
#include "../research/audio_residency_start.h"
#endif
#include "audio_frame_clock.h"
#include "audio_ns48_timing.h"
#include "audio_capture_status.h"
#include "audio_capture_frame.h"
#include "../streaming/homekit_source_tap.h"
extern char *getenv(const char *);extern int strcmp(const char *,const char *);
extern int readlink(const char *,char *,unsigned);extern int memcmp(const void *,const void *,unsigned);
extern void *memcpy(void *,const void *,unsigned);extern void *memmove(void *,const void *,unsigned);
extern int mprotect(void *,unsigned,int);extern int cacheflush(void *,int,int);extern void _exit(int);
extern int snprintf(char *,unsigned,const char *,...);extern int open(const char *,int,...);
extern long write(int,const void *,unsigned);extern int close(int);
extern int homekit_negotiation_init(void);
extern int nas_audio_clock_init(void);
#include "audio_startup_trace.h"
#include "homekit_talk.h"
#include "rtsp_resolution.h"
extern const struct talk_ops talk_camera_ops;
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FN(a,t) ((t)(uintptr_t)(a))
struct frame {int bits,mode;int16_t *data;uint32_t physical;uint64_t timestamp;uint32_t sequence,bytes;};
_Static_assert(sizeof(struct frame)==32,"native capture frame");
typedef int (*callback)(const void *,unsigned,uint64_t,int,int);
static struct audio_fanout encoder;
static struct audio_downsample legacy_filter;
static int16_t legacy_pending[800];
static unsigned legacy_paused,legacy_skipped,legacy_processed;
static unsigned fatal,legacy_count,initialized,frames,lc_packets,eld_packets,eld16_packets,errors,mismatches,unknown;
static uint32_t last_sequence;static uint64_t last_timestamp,origin_ms;
static unsigned measure_clock,clock_samples;
static uint64_t capture_clock_us,frame_timestamp_us;
static int64_t capture_lag_us;
static struct afc_state frame_clock;
static uint64_t raw_capture_start_us;
static int64_t raw_capture_lag_us;
static unsigned raw_valid_frames,raw_clock_errors,raw_clock_gaps;
static ns48_lookup_fn ns48_lookup;
static struct ns48_timing ns48_timing;
static unsigned ns48_delay_samples,ns48_epoch,ns48_tagged_frames,ns48_errors;
static const struct ac_statistics *cursor_stats;
static acf_lookup_fn capture_lookup;
static struct acf_state capture_frame;
static unsigned capture_known_frames,capture_unknown_frames,capture_invalid_frames;
static uint32_t *current_table;
static unsigned synthetic_live=1,live_input_frames,live_idle_frames,plain_sd_active;
static uint32_t plain_read(uintptr_t p){return WORD(p);}
static void plain_write(uintptr_t p,uint32_t v){WORD(p)=v;}
static int plain_protect(uintptr_t p,unsigned mode){return mprotect((void *)p,4096,(int)mode);}
static int plain_flush(uintptr_t p){return cacheflush((void *)p,4096,3);}
static int pointer(uint32_t p){return p>=0x10000&&p<0x7fff0000&&!(p&3);}
#include "recording_native.h"
static uint64_t wall_ms(void){return FN(0x52b480,uint64_t(*)(void))();}
static void status(void){
 unsigned video_failure=__atomic_load_n(&rn_ingress.capture.failure_reason,__ATOMIC_ACQUIRE);
 struct recording_shared *shared=rn_enabled?rn_ingress.view.shared:0;
#define LOSS(field) (shared?__atomic_load_n(&shared->field,__ATOMIC_ACQUIRE):0u)
 char out[4096];int n=snprintf(out,sizeof(out),"{\"capture_rate\":48000,\"frames\":%u,\"lc48_packets\":%u,\"eld24_packets\":%u,\"eld16_packets\":%u,\"errors\":%u,\"session_mismatches\":%u,\"unknown_callbacks\":%u,\"clock_samples\":%u,\"capture_clock_us\":%llu,\"frame_timestamp_us\":%llu,\"capture_lag_us\":%lld,\"raw_capture_start_us\":%llu,\"raw_capture_lag_us\":%lld,\"raw_valid_frames\":%u,\"raw_clock_errors\":%u,\"raw_clock_gaps\":%u,\"recording_attached\":%u,\"recording_error\":%u,\"recording_video_frames\":%u,\"recording_video_seen\":%u,\"recording_worker_state\":%u,\"recording_clock_gaps\":%u,\"live_input_frames\":%u,\"live_idle_frames\":%u,\"native_sd_blocked\":%u,\"legacy_detector_skipped_frames\":%u,\"legacy_detector_processed_frames\":%u,\"recorder_heartbeat_sample_ms\":%u,\"recorder_heartbeat_seen_ms\":%u,\"recording_tail_packets\":%u,\"recording_discarded_packets\":%u,\"recording_worker_error\":%u,\"recording_stop_requested\":%u,\"recording_producers_stopped\":%u,\"recording_ordered_stop\":%u,\"recording_codec\":%u,\"recording_worker_stalled\":%u,\"recording_storage_state\":%u,\"recording_storage_recoveries\":%u,\"recording_storage_discards\":%u,\"recording_video_discontinuities\":%u,\"recording_video_failure\":%u,\"recording_video_previous_us\":%llu,\"recording_video_observed_us\":%llu,\"recording_queue_diagnostics_version\":%u,\"recording_video_capacity_events\":%u,\"recording_video_source_events\":%u,\"recording_video_rejected_packets\":%u,\"recording_video_discarded_packets\":%u,\"recording_audio_capacity_events\":%u,\"recording_audio_source_events\":%u,\"recording_audio_rejected_packets\":%u,\"recording_audio_discarded_packets\":%u,\"recording_worker_video_gaps\":%u,\"recording_worker_audio_gaps\":%u,\"recording_worker_audio_boundaries\":%u,\"recording_worker_dropped\":%u,\"recording_worker_held_discards\":%u,\"recording_motion_count\":%u,\"recording_motion_source\":%u,\"recording_motion_age_ms\":%u,\"ns48_delay_samples\":%u,\"ns48_epoch\":%u,\"ns48_tagged_frames\":%u,\"ns48_errors\":%u}\n",frames,lc_packets,eld_packets,eld16_packets,errors,mismatches,unknown,clock_samples,(unsigned long long)capture_clock_us,(unsigned long long)frame_timestamp_us,(long long)capture_lag_us,(unsigned long long)raw_capture_start_us,(long long)raw_capture_lag_us,raw_valid_frames,raw_clock_errors,raw_clock_gaps,
 __atomic_load_n(&rn_registered,__ATOMIC_ACQUIRE),__atomic_load_n(&rn_error,__ATOMIC_ACQUIRE),__atomic_load_n(&rn_video_frames,__ATOMIC_RELAXED),__atomic_load_n(&rn_video_seen,__ATOMIC_RELAXED),rn_enabled?__atomic_load_n(&rn_ingress.view.shared->worker_state,__ATOMIC_ACQUIRE):0,rn_ingress.discontinuities,live_input_frames,live_idle_frames,plain_sd_active,legacy_skipped,legacy_processed,rn_heartbeat_sample_ms,rn_heartbeat_seen_ms,rn_delayed?rn_delayed->tail_emitted:0,rn_delayed?rn_delayed->discarded:0,
 rn_enabled?__atomic_load_n(&rn_ingress.view.shared->error,__ATOMIC_ACQUIRE):0,
 rn_enabled?__atomic_load_n(&rn_ingress.view.shared->stop_requested,__ATOMIC_ACQUIRE):0,
 rn_enabled?__atomic_load_n(&rn_ingress.view.shared->producers_stopped,__ATOMIC_ACQUIRE):0,rn_enabled?(unsigned)ri_ordered_stop(&rn_ingress.view):0,rn_enabled?rn_ingress.capture.codec:0,rn_worker_stalled,
 rn_enabled?__atomic_load_n(&rn_ingress.view.shared->storage_state,__ATOMIC_ACQUIRE):0,
 rn_enabled?__atomic_load_n(&rn_ingress.view.shared->storage_recoveries,__ATOMIC_ACQUIRE):0,
 rn_enabled?__atomic_load_n(&rn_ingress.view.shared->storage_discards,__ATOMIC_ACQUIRE):0,
 __atomic_load_n(&rn_ingress.capture.discontinuities,__ATOMIC_RELAXED),video_failure,
 (unsigned long long)(video_failure?rn_ingress.capture.failure_previous_us:0),
 (unsigned long long)(video_failure?rn_ingress.capture.failure_observed_us:0),
 shared?1u:0u,
 LOSS(video_losses.capacity_events),
 LOSS(video_losses.source_events),
 LOSS(video_losses.rejected_packets),
 LOSS(video_losses.discarded_packets),
 LOSS(audio_losses.capacity_events),
 LOSS(audio_losses.source_events),
 LOSS(audio_losses.rejected_packets),
 LOSS(audio_losses.discarded_packets),
 LOSS(worker_statistics.video_gaps),
 LOSS(worker_statistics.audio_gaps),
 LOSS(worker_statistics.audio_boundaries),
 LOSS(worker_statistics.dropped),
 LOSS(worker_statistics.held_discards),LOSS(motion_count),LOSS(motion_source),LOSS(capture_ms)-LOSS(motion_ms),ns48_delay_samples,ns48_epoch,ns48_tagged_frames,ns48_errors);
#undef LOSS
 if(n<=0||(unsigned)n>=sizeof(out))return;
 if(cursor_stats){
#define CURSOR(field) __atomic_load_n(&cursor_stats->field,__ATOMIC_ACQUIRE)
  int added=snprintf(out+n-2,sizeof(out)-(unsigned)n+2,
   ",\"audio_cursor_installed\":%u,\"audio_cursor_initialized\":%u,\"audio_cursor_error\":%u,\"audio_cursor_valid\":%u,\"audio_cursor_uncertain\":%u,\"audio_cursor_collisions\":%u}\n",
   CURSOR(installed),CURSOR(initialized),CURSOR(bootstrap_error),CURSOR(valid),CURSOR(uncertain),CURSOR(collisions));
#undef CURSOR
  if(added<=0||(unsigned)added>=sizeof(out)-(unsigned)n+2)return;
  n+=added-2;
 }
 if(capture_lookup){
#define CAPTURE(field) (rn_delayed?rn_delayed->field:0u)
  int added=snprintf(out+n-2,sizeof(out)-(unsigned)n+2,
   ",\"recording_capture_clock\":1,\"capture_known_frames\":%u,\"capture_unknown_frames\":%u,\"capture_invalid_frames\":%u,\"capture_estimated_frames\":%u,\"capture_unbounded_frames\":%u,\"capture_unanchored_frames\":%u,\"capture_estimated_packets\":%u,\"capture_clock_steps\":%u,\"capture_emitted_packets\":%u}\n",
   capture_known_frames,capture_unknown_frames,capture_invalid_frames,CAPTURE(estimated_frames),
   CAPTURE(unbounded_frames),CAPTURE(unanchored_frames),CAPTURE(estimated_packets),CAPTURE(capture_steps),CAPTURE(emitted));
#undef CAPTURE
  if(added<=0||(unsigned)added>=sizeof(out)-(unsigned)n+2)return;
  n+=added-2;
  if(rn_delayed&&__atomic_load_n(&rn_delayed->first_step.ready,__ATOMIC_ACQUIRE)){
   const struct rd_capture_step *e=&rn_delayed->first_step;
   added=snprintf(out+n-2,sizeof(out)-(unsigned)n+2,
    ",\"capture_first_step\":{\"epoch\":%u,\"index\":%u,\"input_index\":%u,\"old_origin_us\":%lld,\"new_origin_us\":%lld,\"lo\":%lld,\"hi\":%lld,\"prior_index\":%u,\"prior_lo\":%lld,\"prior_hi\":%lld,\"tail\":%u,\"boundary_result\":%d}}\n",
    e->epoch,e->index,e->input_index,(long long)e->previous_origin_us,
    (long long)e->origin_us,(long long)e->lo,(long long)e->hi,
    e->previous_anchor.index,(long long)e->previous_anchor.lo,
    (long long)e->previous_anchor.hi,e->tail,e->boundary_result);
   if(added<=0||(unsigned)added>=sizeof(out)-(unsigned)n+2)return;
   n+=added-2;
  }
 }
 int fd=open("/tmp/eufy-audio48-status.json",1|0x100|0x200,0600);if(fd>=0){write(fd,out,(unsigned)n);close(fd);}
}
static uint64_t packet_ms(const struct af_packet *p){
 /* Signed difference before adding epoch milliseconds avoids startup underflow.
  * Exact source-to-video alignment still needs the integrated A/V measurement. */
 int64_t samples=(int64_t)p->coded_sample_index-p->codec_delay_samples;
 int64_t us=samples*1000000/p->rate-(int64_t)p->filter_delay_48_samples*1000000/48000;
 us-=(int64_t)ns48_delay_samples*1000000/48000;
 return (uint64_t)((int64_t)origin_ms+us/1000);
}
/* Both native slots can independently negotiate either advertised rate. */
static unsigned live_rates(void){
 uint32_t streams=WORD(0xb3a5cc),count=WORD(0xb3a5d0);
 void *root=FN(0x4901d4,void *(*)(int))(0);
 if(!root||count!=2||!pointer(streams))return 0;
 unsigned rates=0;
 for(unsigned i=0;i<2;i++){
  unsigned char *client=(unsigned char *)root+(i?0x2b0:12);
  uintptr_t sdk=streams+i*0x718+0x388;
  if(!WORD((uintptr_t)client+0x28)||!(WORD(sdk)&2))continue;
  uint32_t rate=WORD(sdk+12);
  if(rate==24000)rates|=1;else if(rate==16000)rates|=2;
 }
 return rates;
}
static int emit(void *unused,const struct af_packet *p){
 (void)unused;uint64_t timestamp=packet_ms(p);
 audio_trace(5,"first-emission\n",15);
 if(p->codec==AF_ELD24||p->codec==AF_ELD16){
  if(p->codec==AF_ELD24)eld_packets++;else eld16_packets++;audio_trace(10,"home-live-path\n",15);
  uint32_t streams=WORD(0xb3a5cc),count=WORD(0xb3a5d0);
  void *root=FN(0x4901d4,void *(*)(int))(0);
  if(!root)return 0;
  if(count!=2||!pointer(streams)){mismatches++;return 0;}
  for(unsigned i=0;i<2;i++){
   unsigned char *client=(unsigned char *)root+(i?0x2b0:12);
   uintptr_t sdk=streams+i*0x718+0x388;
   if(!WORD((uintptr_t)client+0x28)||!(WORD(sdk)&2))continue;
   if(WORD(sdk+12)!=p->rate)continue;
   FN(0x48d970,int(*)(void *,void *,int,int,const void *,unsigned,uint64_t))(root,client,0,i,p->data,p->bytes,timestamp);
  }
 }else{
  lc_packets++;unsigned char adts[1024];
  rn_audio_packet(p);
  int size=aac_lc_adts(adts,sizeof(adts),p->data,p->bytes,48000);if(size<0)return -1;
  const uint32_t known[]={0x5e6570,0x50cc34,0,0x5bc8a4};
  for(unsigned i=0;i<4;i++){
   if(i==2)continue;uint32_t cb=current_table[2+i];if(!cb)continue;
   if(cb!=known[i]){unknown++;continue;}
   if(i==0)audio_trace(6,"p2p-callback\n",13);
   else if(i==1)audio_trace(7,"sd-callback\n",12);
   else audio_trace(9,"nas-callback\n",13);
   FN(cb,callback)(adts,(unsigned)size,timestamp*1000,0,1);
  }
  audio_trace(11,"home-record-path\n",17);
  uint32_t recorder=WORD(0xb3a5e8);
  void *record=FN(0x49d60c,void *(*)(int))(0);
  if(record&&WORD((uintptr_t)record+0x14)){
   if(!pointer(recorder)||*(volatile unsigned char *)(uintptr_t)(recorder+0x1b4)!=1||WORD(recorder+0x1c4)!=48000){mismatches++;return 0;}
   FN(0x4a020c,int(*)(void *,int,int,const void *,unsigned,uint64_t))(record,0,WORD((uintptr_t)record+8),p->data,p->bytes,timestamp);
  }
 }
 return 0;
}
/* Unaligned-safe volatile reads of the vendor's packed detector context. */
static uint32_t detector_read_word(uintptr_t address){
 const volatile unsigned char *p=(const volatile unsigned char *)address;
 return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
/* Keep native16k/30ms input when either sound detector is admitted. Motion,
 * HomeKit and recording do not use this legacy analysis queue. */
static int legacy_audio_dispatch(struct frame *f,uint32_t cry){
 if(cry==0x62fd70){
  if(detector_audio_idle(detector_read_word)){
   if(!legacy_paused){legacy_count=0;audio_downsample_reset(&legacy_filter);legacy_paused=1;}
   legacy_skipped++;return 0;
  }
  legacy_paused=0;
  int16_t pcm[320];int n=audio_downsample16_process(&legacy_filter,f->data,960,pcm,320);
  if(n!=320||legacy_count>479){errors++;return -1;}
  legacy_processed++;
  memcpy(legacy_pending+legacy_count,pcm,640);legacy_count+=320;
  if(legacy_count>=480){FN(cry,callback)(legacy_pending,960,f->timestamp,0,0);legacy_count-=480;memmove(legacy_pending,legacy_pending+480,legacy_count*2);}
 }else if(cry)unknown++;
 else {legacy_count=0;audio_downsample_reset(&legacy_filter);legacy_paused=1;}
 return 0;
}
/* Called in the original AudioIN thread after GetFrame, before ReleaseFrame. */
void audio_dispatch48(struct frame *f,uint32_t *table){
 if(fatal)return;
 audio_trace(2,"first-capture-frame\n",20);
 if(!f||!table||f->bits!=16||f->mode!=1||!f->data||f->bytes!=1920){fatal=1;errors++;status();return;}
 uint64_t recording_start=0;unsigned recording_valid=0,ns48_changed=0;
 struct acf_time captured={.result=ACF_GEOMETRY};int capture_result=ACF_INVALID;
 if(measure_clock){
  uint32_t device=WORD(0xb36e10),channel=WORD(0xb36e14);struct afc_time time;
  int valid=0;
  if(device<2&&!channel){
   uintptr_t d=0x1200ec8+device*0x260,c=d+0x38;
   unsigned flag=*(volatile unsigned char *)(c+0x1c4),remaining=WORD(c+0x1b8);
   uint32_t node=flag==1?(uint32_t)(uintptr_t)f->data-20:flag==2?WORD(c+0x1c8):0;
   uint64_t end=0;unsigned size=0;
   if(flag==0||(flag<3&&pointer(node))){
    if(flag){memcpy(&end,(void *)(uintptr_t)(node+8),8);size=WORD(node+16);}
    valid=*(volatile unsigned char *)(d+0x2c)==1&&!afc_update(&frame_clock,flag,f->sequence,remaining,end,size,&time);
    if(capture_lookup&&*(volatile unsigned char *)(d+0x2c)==1)
     capture_result=acf_frame(&capture_frame,capture_lookup,flag,f->sequence,remaining,node,end,size,&captured);
   if(ns48_lookup){
    struct ns48_time processing;
    if(!valid||ns48_timing_lookup(&ns48_timing,ns48_lookup,flag,f->sequence,remaining,
                                  node,end,size,&processing)){
     fatal=1;errors++;ns48_errors++;status();return;
    }
    ns48_delay_samples=processing.delay_samples;ns48_epoch=processing.epoch;
    ns48_changed=processing.changed;ns48_tagged_frames++;
   }
   }
  }
  if(valid){
   recording_start=time.start_us;recording_valid=1;
   raw_valid_frames++;
   if(time.has_previous&&(time.continuity_error_us>20000||time.continuity_error_us< -20000))raw_clock_gaps++;
   if(!(frames&127))raw_capture_start_us=time.start_us;
   /* Preserve raw continuity/lag above. Only media's source-time anchor gets
    * the delay recorded for THIS node, not the current NS configuration. */
   if(ns48_lookup&&ns48_source_time(time.start_us,ns48_delay_samples,&recording_start)){
    fatal=1;errors++;ns48_errors++;status();return;
   }
  }else {frame_clock.valid=0;raw_clock_errors++;if(!(frames&127))raw_capture_start_us=0;}
  if(ns48_lookup&&!valid){fatal=1;errors++;ns48_errors++;status();return;}
 }
 if(capture_lookup){
  if(capture_result==ACF_OK)capture_known_frames++;
  else {capture_unknown_frames++;if(capture_result==ACF_INVALID){capture_frame.valid=0;capture_invalid_frames++;}}
 }
 /* Metadata only, once per status interval. This is the same clock accessor
  * used by native video dispatch, not the wall clock used by HomeKit sinks.
  * Do not use these measurements to alter sink timestamps during this trial. */
 if(measure_clock&&!(frames&127)){
  capture_clock_us=FN(0x832950,uint64_t(*)(void))();frame_timestamp_us=f->timestamp;
  capture_lag_us=(int64_t)capture_clock_us-(int64_t)frame_timestamp_us;clock_samples++;
  raw_capture_lag_us=(int64_t)capture_clock_us-(int64_t)raw_capture_start_us;
 }
 rn_tick(frames);
 unsigned microphone_enabled=audio_encoded_enabled(WORD(0xb38110),WORD(0xb38114));
 hkst_audio(f->data,f->sequence,recording_start,recording_valid,microphone_enabled);
 if(!microphone_enabled){
  if(initialized)af_close(&encoder);
  initialized=0;
  if(capture_lookup)rn_audio_capture_muted(captured.start_lo,captured.result);
  else rn_audio_muted(recording_start,recording_valid);
 }else{
 unsigned new_epoch=0;
 if(!initialized||ns48_changed||f->sequence!=last_sequence+1||f->timestamp<=last_timestamp||f->timestamp-last_timestamp>30000){
  if(initialized)af_close(&encoder);
  initialized=0;legacy_count=0;audio_downsample_reset(&legacy_filter);
  audio_trace(3,"codec-init-start\n",17);
  if(af_init_with_api(&encoder,audio_vendor_api())){fatal=1;errors++;status();return;}
  audio_trace(4,"codec-init-complete\n",20);
  initialized=1;origin_ms=wall_ms();new_epoch=1;
 }
 last_sequence=f->sequence;last_timestamp=f->timestamp;current_table=table;
 if(capture_lookup)rn_audio_capture_frame(captured.start_lo,captured.start_hi,captured.result,new_epoch);
 else rn_audio_frame(recording_start,recording_valid,new_epoch);
 /* Capture and LC stay continuous; encode only negotiated live rates. */
 unsigned live=measure_clock?live_rates():synthetic_live;
 if(af_process_rates(&encoder,f->data,live,emit,0)){
  fatal=1;errors++;af_close(&encoder);initialized=0;status();return;
 }
 if(live)live_input_frames++;else live_idle_frames++;
 rn_audio_done();
 }
 if(legacy_audio_dispatch(f,table[4]))return;
 for(unsigned i=4;i<22;i++)if(i!=7&&i!=8&&table[2+i])unknown++;
 frames++;if(frames==128){audio_trace(15,"frames-128\n",11);audio_trace_close();}
 if(!(frames&127))status();
}
#include "motion_cache_start.h"
__attribute__((constructor)) void audio_dispatch48_init(void){
 const char *mode=getenv("EUFY_AUDIO48");if(!mode||(strcmp(mode,"stream")&&strcmp(mode,"synthetic")))return;
 char exe[128];int n=readlink("/proc/self/exe",exe,sizeof(exe)-1);if(n<0)_exit(91);exe[n]=0;
 if(strcmp(exe,"/system/bin/home_security"))return;
 if(!strcmp(mode,"stream")){audio_trace_open("/data/eufy-streaming/audio-stream-progress");audio_trace(0,"constructor\n",12);}
 /* Capture guards cover native NAS video code. Load and install them before
  * HEVC alters that code; do not depend on inter-library constructor order.
  * The launcher verifies both the module identity and hooks before main. */
 void *capture_module=0;
 const char *capture=getenv("EUFY_CAPTURE_TIME");
 if(capture){
  audio_trace(8,"capture-load-start\n",19);
  if(strcmp(mode,"stream")||(strcmp(capture,"rtsp-probe-v2")&&strcmp(capture,"video-probe-v2"))||
     !(capture_module=dlopen("/system/streaming-v1/capture-time-v2.so",2)))_exit(91);
  audio_trace(12,"capture-load-complete\n",22);
 }
#ifdef HOME_SENDER_OWNED_TRIAL
#if HOME_SENDER_OWNED_TRIAL == 2
#define HOME_SENDER_EXPECTED_MODE "owned-readiness-v2"
#elif HOME_SENDER_OWNED_TRIAL == 1
#define HOME_SENDER_EXPECTED_MODE "owned-packet-v1"
#else
#error Unsupported private Home sender version
#endif
 /* Private build only. Keep the handle resident for the process lifetime. */
 const char *owned_mode=getenv("EUFY_HOME_SENDER");
 if(strcmp(mode,"stream")||!capture_module||!owned_mode||strcmp(owned_mode,HOME_SENDER_EXPECTED_MODE))_exit(91);
 void *owned_module=dlopen("/system/streaming-v1/home-sender-owned.so",2);
 const uint32_t *owned_installed=owned_module?(const uint32_t *)dlsym(owned_module,"home_sender_owned_installed"):0;
 if(!owned_installed||*owned_installed!=1)_exit(91);
#endif
 /* Install before native main/worker creation. Failure exits this process;
  * independent SSH and the existing boot fallback remain available. */
 if(motion_cache_start(mode,capture_module))_exit(91);
 /* One-boot RTSP buffer-lifetime trial. Capture must install first; a missing
  * or rejected initializer aborts this startup before native workers exist.
  * Keep the loaded module resident: its bridges remain installed until exit. */
 const char *early=getenv("EUFY_VIDEO_EARLY_RELEASE");
 if(early){
  const char *plain_request=getenv("EUFY_PLAIN_SD");
  if(strcmp(early,"rtsp-probe-v1")||strcmp(mode,"stream")||!capture_module||
     !plain_request||strcmp(plain_request,"1"))_exit(91);
  void *early_module=dlopen("/system/streaming-v1/video-early-release.so",2);
  int (*install_early)(void *)=early_module?(int(*)(void *))dlsym(early_module,"eufy_early_install"):0;
  if(!install_early||install_early(capture_module))_exit(91);
 }
 /* Explicit pre-main source-separation trial. Never unload installed bridges. */
 const char *jpeg_source2=getenv("EUFY_JPEG_SOURCE2");
 if(jpeg_source2){
  const char *plain_request=getenv("EUFY_PLAIN_SD");
  const char *jpeg_buffers=getenv("EUFY_ENCODER_BUFFERS");
  if(strcmp(jpeg_source2,"fs2-probe-v1")||strcmp(mode,"stream")||early||
     (jpeg_buffers&&strcmp(jpeg_buffers,"rtsp2"))||!plain_request||strcmp(plain_request,"1"))_exit(91);
  void *jpeg_module=dlopen("/system/streaming-v1/jpeg-source2.so",2);
  int (*install_jpeg)(void)=jpeg_module?(int(*)(void))dlsym(jpeg_module,"eufy_jpeg_source2_install"):0;
  if(!install_jpeg||install_jpeg())_exit(91);
 }
 /* Separate hard-float component; pointer/integer API only. This source path
  * is not admitted by production boot scripts until the one-boot gate exists. */
 const char *ns48=getenv("EUFY_NS48");
 if(ns48){
  if(strcmp(ns48,"three-band-probe-v1")||strcmp(mode,"stream")||early||
     jpeg_source2||getenv("EUFY_ENCODER_BUFFERS")||!capture_module)_exit(91);
  void *ns_module=dlopen("/system/streaming-v1/audio-ns48.so",2);
  int (*install_ns)(void)=ns_module?(int(*)(void))dlsym(ns_module,"eufy_ns48_install"):0;
  ns48_lookup=ns_module?(ns48_lookup_fn)dlsym(ns_module,"eufy_ns48_lookup"):0;
  if(!install_ns||!ns48_lookup||install_ns())_exit(91);
 }
 const char *audio_cursor=getenv("EUFY_AUDIO_CAPTURE_CURSOR");
 const char *audio_clock=getenv("EUFY_AUDIO_CAPTURE_CLOCK");
 if(audio_clock&&(!audio_cursor||strcmp(audio_clock,"interval-v1")))_exit(91);
 if(audio_cursor){
  const char *timed=getenv("EUFY_MP4_TIMED"),*gop=getenv("EUFY_HEVC_GOP"),
   *buffers=getenv("EUFY_ENCODER_BUFFERS"),*plain=getenv("EUFY_PLAIN_SD");
  if(strcmp(audio_cursor,"observe-v1")||strcmp(mode,"stream")||!capture_module||early||ns48||
   !jpeg_source2||strcmp(jpeg_source2,"fs2-probe-v1")||!timed||strcmp(timed,"1")||
   !gop||strcmp(gop,"25-v1")||!buffers||strcmp(buffers,"rtsp2")||!plain||strcmp(plain,"1"))_exit(91);
  void *module=dlopen("/system/streaming-v1/audio-capture-cursor.so",2);
  int (*install)(void)=module?(int(*)(void))dlsym(module,"eufy_capture_cursor_install"):0;
  cursor_stats=module?(const struct ac_statistics *)dlsym(module,"eufy_capture_cursor_stats"):0;
  if(audio_clock){
   capture_lookup=module?(acf_lookup_fn)dlsym(module,"eufy_capture_cursor_lookup"):0;
   if(!capture_lookup)_exit(91);
  }
  if(!install||!cursor_stats||install())_exit(91);
 }
 if(homekit_negotiation_init())_exit(91);
 if(memcmp((void *)0x62fd70,detector_audio_expected_words,sizeof(detector_audio_expected_words))||
    memcmp((void *)0x6177b4,audio_dispatch_expected_words,sizeof(audio_dispatch_expected_words))||WORD(0xb36e1c)!=16000||WORD(0xb36e2c)!=480||
    WORD(0x911480)!=0x02010100||WORD(0x9114c4)!=0x02010100||WORD(0xa5a228)!=0x9114d4||WORD(0xa5a240)!=0x9114d4||
    WORD(0x49b31c)!=0x8c45001c||WORD(0x6af0a8)!=0xae570004||WORD(0x4c0cec)!=0xac4301c4||WORD(0x617920)!=0x8c421300||WORD(0x617934)!=0x8c431304||
    WORD(0x832950)!=0x27bdffe0||WORD(0x832958)!=0x0c20b901||
    WORD(0x858f94)!=0x26a50014||WORD(0x858d54)!=0xae1501c8||WORD(0x858fe8)!=0xa20201c4)_exit(91);
 measure_clock=!strcmp(mode,"stream");
 if(measure_clock && nas_audio_clock_init())_exit(91);
 const char *plain=getenv("EUFY_PLAIN_SD");
 if(plain&&(!measure_clock||strcmp(plain,"1")||!getenv("EUFY_MP4_FD")))_exit(91);
 const char *buffers=getenv("EUFY_ENCODER_BUFFERS");
 if(buffers){
  if(!measure_clock||!plain)_exit(91);
  int buffer_result=-1;
  if(!strcmp(buffers,"rtsp2"))
   buffer_result=encoder_buffer_gate_rtsp2(plain_read,plain_write,plain_protect,plain_flush);
  else if(!strcmp(buffers,"bothc"))
   buffer_result=encoder_buffer_gate_compact(plain_read,plain_write,plain_protect,plain_flush);
  else if(!strcmp(buffers,"2")||!strcmp(buffers,"3"))
   buffer_result=encoder_buffer_gate((unsigned)(buffers[0]-'0'),plain_read,plain_write,plain_protect,plain_flush);
  else _exit(91);
  if(buffer_result)_exit(91);
  audio_trace(16,"encoder-buffer-trial-applied\n",29);
 }

 /* Native PCM-transport upper bounds also protect the shared LC queue. */
 const uintptr_t sites[]={0x5ba1bc,0x5ba1c8,0x5c343c,0x5c3440,0x5bafb0};
 const uint32_t before[]={0x28420282,0x24020281,0x24020281,0x28840282,0x28420282};
 const uint32_t after[]={0x28420401,0x24020400,0x24020400,0x28840401,0x28420401};
 uint32_t actual[5];for(unsigned i=0;i<5;i++)actual[i]=WORD(sites[i]);
 if(audio_transport_state(actual,before,after)<0)_exit(91);
 const uintptr_t text[]={0x617000,0x5ba000,0x5c3000};
 for(unsigned i=0;i<3;i++)if(mprotect((void *)text[i],4096,7))_exit(91);
 if(mprotect((void *)0x911000,4096,3)||mprotect((void *)0xa5a000,4096,3))_exit(91);
 WORD(0xb36e1c)=48000;WORD(0xb36e2c)=960;
 /* Both native recording roots must advertise the LC48 packets emitted below. */
 *(volatile unsigned char *)0x911483=6;*(volatile unsigned char *)0x9114c7=32;WORD(0xa5a228)=0x9114cc;WORD(0xa5a240)=0x9114cc;
 for(unsigned i=0;i<5;i++)WORD(sites[i])=after[i];
 audio_dispatch_hook_words((uint32_t *)0x6177b4,(uintptr_t)audio_dispatch48);
 for(unsigned i=0;i<3;i++)if(cacheflush((void *)text[i],4096,3)||mprotect((void *)text[i],4096,5))_exit(92);
 const char *talk=getenv("EUFY_HOMEKIT_TALK");
 if(talk){
  int talk_mode=!strcmp(talk,"count-v1")?TALK_COUNT:!strcmp(talk,"play-v1")?TALK_PLAY:
                !strcmp(talk,"play24-v1")?TALK_PLAY24:TALK_OFF;
  if(!measure_clock||talk_mode==TALK_OFF||
     talk_install(&talk_camera_ops,talk_mode,(uint32_t)(uintptr_t)talk_push_packet,
                  (uint32_t)(uintptr_t)talk_decode)!=TALK_INSTALLED)_exit(91);
  talk_report(&talk_stats);
 }
 const char *resolution=getenv("EUFY_RTSP_RESOLUTION");
 if(resolution){
  /* "2k-" and four digits of kbps; anything else is refused. */
  uint32_t kbps=0;int digits=resolution[0]=='2'&&resolution[1]=='k'&&resolution[2]=='-';
  for(unsigned i=3;digits&&i<7;i++){digits=resolution[i]>='0'&&resolution[i]<='9';kbps=kbps*10+(uint32_t)(resolution[i]-'0');}
  digits=digits&&!resolution[7];
  if(!measure_clock||!digits||resolution_install(&talk_camera_ops,kbps)!=TALK_INSTALLED)_exit(91);
 }
#ifdef AUDIO_RESIDENCY_TRIAL
 if(!measure_clock||!audio_vendor_api()||audio_residency_start())_exit(91);
 audio_trace(17,"audio-residency-ready\n",22);
#endif
 audio_trace(1,"patch-complete\n",15);
 if(measure_clock)rn_prepare();
 if(capture_module&&rn_enabled){
  int (*bind_recording)(uint32_t)=(int(*)(uint32_t))dlsym(capture_module,"eufy_capture_recording_bind");
  if(rn_error||!bind_recording||bind_recording((uint32_t)(uintptr_t)rn_video))_exit(91);
  audio_trace(13,"capture-recorder-bound\n",23);
 }
#ifdef EUFY_HEVC_SUPPORT
 const char *video_codec=getenv("EUFY_VIDEO_CODEC");
#ifdef EUFY_HEVC_FORCE_PROBE
 video_codec="h265";
#endif
 if(video_codec&&strcmp(video_codec,"h264")){
  if(strcmp(video_codec,"h265")||!measure_clock||!plain||!rn_enabled||rn_error)_exit(91);
  rn_ingress.capture.codec=RI_HEVC;
  extern int hevc_recording_init(void);
  if(hevc_recording_init())_exit(91);
 }
#endif
 if(plain){
  if(!rn_enabled||rn_error||plain_sd_gate(plain_read,plain_write,plain_protect,plain_flush))_exit(91);
  plain_sd_active=1;
 }
 if(capture)audio_trace(14,"capture-constructor-complete\n",29);
 status();
 if(!strcmp(mode,"synthetic")){
  /* Isolated child only: no camera main, hardware capture or registered sinks.
   * Exercise the exact dispatcher and shared codecs with generated samples. */
  static int16_t pcm[960];static uint32_t table[46];
  WORD(0xb38110)=0;WORD(0xb38114)=1;
  struct frame f={16,1,pcm,0,1000000,0,sizeof(pcm)};
  for(unsigned block=0;block<250;block++){
   for(unsigned i=0;i<960;i++)pcm[i]=(int16_t)((int)((block*960+i)%100)*200-10000);
   f.sequence=block;f.timestamp=1000000+(uint64_t)block*20000;
   WORD(0xb38114)=(block>=100&&block<110)?0:1;
   WORD(0xb38110)=(block>=110&&block<120)?1:0;
   synthetic_live=!((block>=40&&block<80)||(block>=140&&block<180));
   unsigned before_lc=lc_packets,before_eld=eld_packets;
   audio_dispatch48(&f,table);
   if(block>=100&&block<120&&(lc_packets!=before_lc||eld_packets!=before_eld))_exit(94);
   if(!synthetic_live&&eld_packets!=before_eld)_exit(94);
  }
  status();af_close(&encoder);
  extern int fflush(void *);fflush(0);
  _exit(frames==250&&lc_packets>200&&eld_packets==150&&!errors?0:93);
 }
}
