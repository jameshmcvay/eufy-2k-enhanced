#include "recording_capture.h"
#include "mp4_packets.h"
#include "recording_memory.h"
#include "annexb_scan.h"
static int failure(struct recording_capture *c,unsigned reason,uint64_t observed){
 if(!c->failed){
  c->failure_previous_us=c->timestamp;c->failure_observed_us=observed;
  __atomic_store_n(&c->failure_reason,reason,__ATOMIC_RELEASE);
 }
 c->failed=1;c->bytes=0;
 uint32_t clear=0;
 __atomic_compare_exchange_n(&c->view->shared->producer_error,&clear,RI_BAD_VIDEO,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
 return -1;
}
int rc_init(struct recording_capture *c,struct recording_view *v,void *a,void *b,size_t n){
 if(!c||!v||!v->shared||!a||!b||a==b||!n||n>RI_VIDEO_BYTES)return -1;
 memset(c,0,sizeof(*c));c->view=v;c->pending=a;c->scratch=b;c->capacity=n;c->codec=RI_AVC;return 0;
}
int rc_init_hevc(struct recording_capture *c,struct recording_view *v,void *a,void *b,size_t n){
 int r=rc_init(c,v,a,b,n);if(!r)c->codec=RI_HEVC;return r;
}
static int headers(struct recording_capture *c,const unsigned char *p,size_t n){
 int vcl=0;
 while(n){
  size_t pre=annexb_prefix(p,n);if(!pre)return -1;p+=pre;n-=pre;
  size_t next=annexb_next(p,n);
  size_t bytes=next;while(bytes&&p[bytes-1]==0)bytes--;
  if(!bytes||(p[0]&0x80))return -1;
  unsigned type=p[0]&31;
  if(c->codec==RI_HEVC){
   if(bytes<3||(p[0]&1)||p[1]!=1)return -1;
   type=(p[0]>>1)&63;
  }
  int parameter=c->codec==RI_HEVC?(type>=32&&type<=34):(type==7||type==8);
  if(parameter){
   unsigned char *out;size_t *length;
   if(c->codec==RI_HEVC&&type==32){out=c->vps;length=&c->vn;}
   else if(type==7||type==33){out=c->sps;length=&c->sn;}
   else{out=c->pps;length=&c->pn;}
   if(bytes>(c->codec==RI_HEVC?1024u:128u))return -1;
   if(*length&&(*length!=bytes||memcmp(out,p,bytes))){
    if(!c->warmup_keys||__atomic_load_n(&c->view->shared->configured,__ATOMIC_ACQUIRE)){
     uint32_t clear=0;
     __atomic_compare_exchange_n(&c->view->shared->producer_error,&clear,RI_CONFIG_CHANGED,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
     return -1;
    }
    c->warmup_seen=0;
   }
   memcpy(out,p,bytes);*length=bytes;
  }else if(c->codec==RI_HEVC){
   if(type==0||type==1||type==19||type==20)vcl|=(type==19||type==20)?3:1;
   else if(type!=35&&type!=38&&type!=39&&type!=40)return -1;
  }else if(type==1||type==5)vcl|=type==5?3:1;
  else if(type!=6&&type!=9&&type!=12)return -1;
  p+=next;n-=next;
 }
 return vcl;
}
static int flush(struct recording_capture *c,uint64_t end){
 if(!c->bytes)return FQ_EMPTY;
 /* Preserve forward capture gaps without stretching the pending frame. The
  * consumer closes its segment and waits for a fresh IDR via the existing loss
  * gate. Malformed input and backwards clocks remain hard failures. */
 if(end<=c->timestamp)return failure(c,RC_FAILURE_TIME_ORDER,end);
 if(end-c->timestamp>1000000){
  int gap=ri_discontinuity(c->view,0);
  if(gap!=FQ_GAP)return failure(c,RC_FAILURE_QUEUE,end);
  c->bytes=0;
  __atomic_add_fetch(&c->discontinuities,1,__ATOMIC_RELAXED);
  return FQ_GAP;
 }
 uint32_t duration=(uint32_t)((end-c->timestamp)*90000/1000000);
 if(!duration)return failure(c,RC_FAILURE_DURATION,end);
 int r=ri_video(c->view,c->pending,(uint32_t)c->bytes,c->timestamp,duration,c->key);
 c->bytes=0;return r;
}
int rc_video(struct recording_capture *c,const void *data,size_t size,uint64_t us){
 if(!c||c->failed)return -1;
 if(!data||!size||size>RI_VIDEO_BYTES)return failure(c,RC_FAILURE_INPUT,us);
 int vcl=headers(c,data,size);if(vcl<0)return failure(c,RC_FAILURE_HEADERS,us);
 if(!c->sn||!c->pn||(c->codec==RI_HEVC&&!c->vn))return 0;
 if(c->warmup_keys&&!__atomic_load_n(&c->view->shared->configured,__ATOMIC_ACQUIRE)){
  if(vcl&2)c->warmup_seen++;
  if(c->warmup_seen<c->warmup_keys)return 0;
 }
 int published=c->codec==RI_HEVC?
  ri_publish_hevc(c->view,c->vps,c->vn,c->sps,c->sn,c->pps,c->pn):
  ri_publish(c->view,c->sps,c->sn,c->pps,c->pn);
 if(published)return failure(c,RC_FAILURE_CONFIG,us);
 if(!vcl)return 0;
 size_t bytes;int key;
 if(c->codec==RI_HEVC){
  struct recording_shared *s=c->view->shared;
  if(mp4_hevc_annexb_convert(s->hvcc,s->hvcc_size,data,size,c->scratch,c->capacity,&bytes,&key))return failure(c,RC_FAILURE_CONVERT,us);
 }else{
  struct mp4_config config;if(ri_config(c->view,&config))return failure(c,RC_FAILURE_CONFIG,us);
  if(mp4_annexb_convert(&config,data,size,c->scratch,c->capacity,&bytes,&key))return failure(c,RC_FAILURE_CONVERT,us);
 }
 int result=flush(c,us);if(result<0)return failure(c,RC_FAILURE_QUEUE,us);
 unsigned char *swap=c->pending;c->pending=c->scratch;c->scratch=swap;
 c->bytes=bytes;c->timestamp=us;c->key=key;
 return result==FQ_GAP?FQ_GAP:FQ_OK;
}
int rc_finish(struct recording_capture *c,uint64_t end){
 if(!c||c->failed)return -1;
 return flush(c,end);
}
