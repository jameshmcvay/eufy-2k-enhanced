#include "recording_ipc.h"
#include "h264_dimensions.h"
#include "hevc_config.h"
#include "recording_memory.h"
#define LOAD(p) __atomic_load_n((p),__ATOMIC_ACQUIRE)
#define STORE(p,v) __atomic_store_n((p),(v),__ATOMIC_RELEASE)
_Static_assert(sizeof(struct fq_packet)==24,"shared packet ABI");
_Static_assert(sizeof(struct fq_state)==20,"shared cursor ABI");
_Static_assert(offsetof(struct recording_shared,video_packets)==3448,"shared header ABI");
_Static_assert(sizeof(struct recording_shared)==2250192,"shared mapping ABI");
int ri_init(void *memory,size_t bytes){
 if(!memory||bytes!=sizeof(struct recording_shared)||(uintptr_t)memory%8)return -1;
 struct recording_shared *s=memory;memset(s,0,bytes);
 s->version=RI_VERSION;s->bytes=(uint32_t)bytes;s->worker_state=RI_CREATED;
 s->audio_rate=48000;s->audio_channels=1;STORE(&s->magic,RI_MAGIC);return 0;
}
int ri_bind(struct recording_view *v,void *memory,size_t bytes){
 if(!v||!memory||bytes!=sizeof(struct recording_shared)||(uintptr_t)memory%8)return -1;
 struct recording_shared *s=memory;
 if(LOAD(&s->magic)!=RI_MAGIC||s->version!=RI_VERSION||s->bytes!=bytes||
    LOAD(&s->worker_state)<RI_CREATED||LOAD(&s->worker_state)>RI_WAITING)return -1;
 memset(v,0,sizeof(*v));v->shared=s;
 if(fq_bind(&v->video,s->video,RI_VIDEO_QUEUE_BYTES,s->video_packets,RI_VIDEO_PACKETS,&s->video_state)!=FQ_OK||
    fq_bind(&v->audio,s->audio,RI_AUDIO_BYTES,s->audio_packets,RI_AUDIO_PACKETS,&s->audio_state)!=FQ_OK)return -1;
 v->video.losses=&s->video_losses;v->audio.losses=&s->audio_losses;
 return 0;
}
static int config_error(struct recording_shared *s,unsigned error){
 uint32_t clear=0;
 __atomic_compare_exchange_n(&s->producer_error,&clear,error,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
 return -2;
}
int ri_publish(struct recording_view *v,const void *sps,size_t sn,const void *pps,size_t pn){
 if(!v||!v->shared)return -1;
 struct recording_shared *s=v->shared;unsigned width,height;
 if(LOAD(&s->producer_error))return -2;
 if(LOAD(&s->worker_state)!=RI_READY)return -1;
 if(!sps||!pps||sn>128||!pn||pn>128||(((const unsigned char *)pps)[0]&0x9f)!=8||
    h264_dimensions(sps,sn,&width,&height))return config_error(s,RI_BAD_CONFIG);
 if(LOAD(&s->configured)){
  if(s->video_codec!=RI_AVC||s->sps_size!=sn||s->pps_size!=pn||memcmp(s->sps,sps,sn)||memcmp(s->pps,pps,pn))return config_error(s,RI_CONFIG_CHANGED);
  return 0;
 }
 memcpy(s->sps,sps,sn);memcpy(s->pps,pps,pn);s->sps_size=(uint32_t)sn;s->pps_size=(uint32_t)pn;
 s->video_codec=RI_AVC;s->width=width;s->height=height;STORE(&s->configured,1);return 0;
}
int ri_publish_hevc(struct recording_view *v,const void *vps,size_t vn,const void *sps,size_t sn,const void *pps,size_t pn){
 if(!v||!v->shared)return -1;
 struct recording_shared *s=v->shared;
 if(LOAD(&s->producer_error))return -2;
 if(LOAD(&s->worker_state)!=RI_READY)return -1;
 struct hevc_config h;
 if(hevc_config_make(&h,vps,vn,sps,sn,pps,pn))return config_error(s,RI_BAD_CONFIG);
 if(LOAD(&s->configured)){
  if(s->video_codec!=RI_HEVC||s->hvcc_size!=h.size||memcmp(s->hvcc,h.hvcc,h.size))return config_error(s,RI_CONFIG_CHANGED);
  return 0;
 }
 memcpy(s->hvcc,h.hvcc,h.size);s->hvcc_size=(uint32_t)h.size;
 s->width=h.width;s->height=h.height;s->video_codec=RI_HEVC;
 STORE(&s->configured,1);return 0;
}
int ri_config(struct recording_view *v,struct mp4_config *c){
 if(!v||!v->shared||!c)return -1;
 struct recording_shared *s=v->shared;unsigned w,h;
 if(LOAD(&s->configured)!=1||LOAD(&s->producer_error)||s->audio_rate!=48000||s->audio_channels!=1)return -1;
 if(s->video_codec==RI_HEVC){
  struct hevc_config hc;
  if(hevc_config_read(&hc,s->hvcc,s->hvcc_size)||hc.width!=s->width||hc.height!=s->height)return -1;
  *c=(struct mp4_config){0,0,0,0,hc.width,hc.height,48000,1};return 0;
 }
 if(s->video_codec!=RI_AVC||s->sps_size>128||!s->pps_size||s->pps_size>128||
    (s->pps[0]&0x9f)!=8||h264_dimensions(s->sps,s->sps_size,&w,&h)||w!=s->width||h!=s->height)return -1;
 *c=(struct mp4_config){s->sps,s->pps,s->sps_size,s->pps_size,w,h,48000,1};return 0;
}
int ri_worker_state(struct recording_view *v,unsigned state,unsigned error){
 if(!v||!v->shared||state<RI_READY||state>RI_WAITING)return -1;
 struct recording_shared *s=v->shared;unsigned old=LOAD(&s->worker_state);
 if(old==RI_STOPPED||old==RI_FAILED||
    (state==RI_WAITING&&old!=RI_CREATED)||
    (state==RI_READY&&old!=RI_CREATED&&old!=RI_WAITING)||(state!=RI_FAILED&&error))return -1;
 STORE(&s->error,error);STORE(&s->worker_state,state);return 0;
}
static int ready(struct recording_view *v){
 return v&&v->shared&&LOAD(&v->shared->worker_state)==RI_READY&&
        LOAD(&v->shared->configured)==1&&!LOAD(&v->shared->producer_error)&&!LOAD(&v->shared->producer_done);
}
int ri_video(struct recording_view *v,const void *p,uint32_t n,uint64_t us,uint32_t duration,int key){
 if(!ready(v)||(LOAD(&v->shared->producers_stopped)&1)||n>RI_VIDEO_BYTES||key<0||key>1)return FQ_INVALID;
 int r=fq_push(&v->video,p,n,us,duration,(uint32_t)key);
 if(r==FQ_OK)__atomic_store_n(&v->shared->capture_ms,(uint32_t)(us/1000),__ATOMIC_RELEASE);
 return r;
}
void ri_motion(struct recording_view *v,int readable,int active){
 if(!v||!v->shared)return;
 struct recording_shared *s=v->shared;
 if(readable&&active){
  __atomic_store_n(&s->motion_ms,__atomic_load_n(&s->capture_ms,__ATOMIC_RELAXED),__ATOMIC_RELEASE);
  __atomic_store_n(&s->motion_count,__atomic_load_n(&s->motion_count,__ATOMIC_RELAXED)+1,__ATOMIC_RELEASE);
 }
 __atomic_store_n(&s->motion_source,readable?1u:2u,__ATOMIC_RELEASE);
}
int ri_audio(struct recording_view *v,const void *p,uint32_t n,uint64_t us){
 if(!ready(v)||(LOAD(&v->shared->producers_stopped)&2)||n>1024)return FQ_INVALID;
 return fq_push(&v->audio,p,n,us,1024,1);
}
int ri_audio_tagged(struct recording_view *v,const void *p,uint32_t n,uint64_t us,
                    uint32_t epoch,uint32_t index,unsigned first){
 if(!ready(v)||(LOAD(&v->shared->producers_stopped)&2)||!p||!n||n>AQ_AAC_BYTES||!epoch||first>1)return FQ_INVALID;
 unsigned char prefix[AQ_PREFIX_BYTES];
 aq_put32(prefix,epoch);aq_put32(prefix+4,index);
 return fq_push_pair(&v->audio,prefix,sizeof(prefix),p,n,us,1024,
                FQ_KEYFRAME|FQ_AAC_PROVENANCE|(first?FQ_AAC_FIRST:0));
}
int ri_discontinuity(struct recording_view *v,unsigned track){
 if(!ready(v)||track>1||(LOAD(&v->shared->producers_stopped)&(1u<<track)))return FQ_INVALID;
 return fq_discontinuity(track?&v->audio:&v->video);
}

int ri_watermark(struct recording_view *v,unsigned track,uint64_t us){
 static const unsigned char zero=0;
 if(!ready(v)||track>1||(LOAD(&v->shared->producers_stopped)&(1u<<track)))return FQ_INVALID;
 return fq_push(track?&v->audio:&v->video,&zero,1,us,1,FQ_WATERMARK);
}

int ri_finish(struct recording_view *v){
 if(!v||!v->shared||LOAD(&v->shared->worker_state)!=RI_READY)return -1;
 if(ri_ordered_stop(v)&&LOAD(&v->shared->producers_stopped)!=3)return -1;
 STORE(&v->shared->producer_done,1);return 0;
}

int ri_audio_boundary(struct recording_view *v){
 static const unsigned char zero=0;
 if(!ready(v)||(LOAD(&v->shared->producers_stopped)&2))return FQ_INVALID;
 return fq_push(&v->audio,&zero,1,0,1,FQ_BOUNDARY);
}

int ri_request_stop(struct recording_view *v){
 if(!v||!v->shared)return -1;
 unsigned state=LOAD(&v->shared->worker_state);if(state!=RI_READY&&state!=RI_WAITING)return -1;
 STORE(&v->shared->stop_requested,1);return 0;
}
int ri_stop_requested(struct recording_view *v){
 return v&&v->shared&&LOAD(&v->shared->stop_requested)==1;
}
int ri_producer_stopped(struct recording_view *v,unsigned track){
 if(!ri_track_stop_requested(v,track))return -1;
 uint32_t bit=1u<<track;
 uint32_t previous=__atomic_fetch_or(&v->shared->producers_stopped,bit,__ATOMIC_ACQ_REL);
 if((previous|bit)==3)STORE(&v->shared->producer_done,1);
 return 0;
}
int ri_enable_ordered_stop(struct recording_view *v){
 if(!v||!v->shared)return -1;
 unsigned state=LOAD(&v->shared->worker_state);
 if((state!=RI_CREATED&&state!=RI_WAITING)||ri_stop_requested(v)||LOAD(&v->shared->drain_control))return -1;
 STORE(&v->shared->drain_control,RI_DRAIN_ORDERED);return 0;
}
int ri_ordered_stop(struct recording_view *v){
 return v&&v->shared&&(LOAD(&v->shared->drain_control)&RI_DRAIN_ORDERED)!=0;
}
int ri_track_stop_requested(struct recording_view *v,unsigned track){
 if(track>1||!ri_stop_requested(v))return 0;
 return track||!ri_ordered_stop(v)||(LOAD(&v->shared->drain_control)&RI_DRAIN_VIDEO_RELEASE)!=0;
}
int ri_release_video(struct recording_view *v){
 if(!ri_ordered_stop(v)||!ri_stop_requested(v))return -1;
 struct recording_shared *s=v->shared;
 if(!(LOAD(&s->producers_stopped)&2)||LOAD(&s->audio_state.lost)||
    LOAD(&s->audio_state.head)!=LOAD(&s->audio_state.tail))return -1;
 __atomic_fetch_or(&s->drain_control,RI_DRAIN_VIDEO_RELEASE,__ATOMIC_RELEASE);return 0;
}
