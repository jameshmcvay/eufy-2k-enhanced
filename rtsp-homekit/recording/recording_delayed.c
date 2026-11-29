#include "recording_delayed.h"
#include "recording_memory.h"
void rd_init(struct recording_delayed *s,struct recording_view *v){memset(s,0,sizeof(*s));s->view=v;}
static int boundary(struct recording_delayed *s){
 s->boundaries++;return ri_audio_boundary(s->view);
}
/* Publish only against an explicitly selected origin. Tail publication uses
 * the last established origin, not a claim of future clock validation. */
static int publish(struct recording_delayed *s,const struct cw_decision *d,unsigned provisional){
 const struct ah_packet *p;
 while((p=ah_front(&s->hold))&&p->capture_index<=d->index){
  if(s->uncertain)s->discarded++;
  else {
   int64_t stamp=d->origin_us+(int64_t)(p->coded_index*1000000/48000)-(int64_t)p->delay*1000000/48000;
   if(stamp>=0){
    int r=ri_audio_tagged(s->view,p->data,p->bytes,(uint64_t)stamp,p->epoch,
                          (uint32_t)(p->coded_index/1024),s->emitted_epoch!=p->epoch);
    if(r<0)return r;
    if(r==FQ_OK){s->emitted_epoch=p->epoch;s->emitted++;if(provisional)s->tail_emitted++;
     if(s->capture_estimated)s->estimated_packets++;
    }else s->discarded++;
   }else s->discarded++;
  }
  ah_pop(&s->hold);
 }
 return FQ_OK;
}
static int capture_decision(struct recording_delayed *s,const struct ccw_decision *d,int result,unsigned tail){
 if(result<0)return FQ_INVALID;
 if(result==CCW_STEP||(result==CCW_UNANCHORED&&!s->uncertain)){
  int r=boundary(s);
  if(result==CCW_STEP&&!s->first_step.ready){
   s->first_step=(struct rd_capture_step){0,s->epoch,d->index,
    (uint32_t)(s->input_index/960),d->previous_origin_us,d->origin_us,
    d->origin_lo,d->origin_hi,d->previous_anchor,tail,r};
   /* External readers must acquire ready before copying this immutable record. */
   __atomic_store_n(&s->first_step.ready,1,__ATOMIC_RELEASE);
  }
  if(r<0)return r;
 }
 if(result==CCW_STEP)s->capture_steps++;
 s->uncertain=result==CCW_UNANCHORED;s->capture_estimated=result==CCW_ESTIMATED;
 if(s->uncertain)s->unanchored_frames++;
 if(s->capture_estimated){s->estimated_frames++;if(!d->bounded)s->unbounded_frames++;}
 s->last_decision=d->index;s->have_decision=1;
 struct cw_decision mapping={d->index,d->origin_us};
 return publish(s,&mapping,tail);
}
int rd_finish(struct recording_delayed *s){
 if(!s||!s->view)return FQ_INVALID;
 if(!s->active)return FQ_EMPTY;
 /* Hold the established sample-clock origin through the bounded tail. If
  * no origin survived an uncertain window, do not invent one at shutdown. */
 if(s->capture_mode){
  struct ccw_decision d;int r;
  while((r=ccw_tail(&s->capture_clock,&d))!=CCW_WAIT){
   int written=capture_decision(s,&d,r,1);if(written<0)return written;
  }
 }else if(s->clock.anchored&&!s->uncertain){
  struct cw_decision d;int r;
  while((r=cw_tail(&s->clock,&d))==CW_TAIL){
   int written=publish(s,&d,1);if(written<0)return written;
  }
  if(r!=CW_WAIT)return FQ_INVALID;
 }
 s->discarded+=ah_discard(&s->hold);s->active=0;s->have_decision=0;
 return FQ_OK;
}
int rd_end(struct recording_delayed *s){
 int r=rd_finish(s);return r==FQ_OK?boundary(s):r;
}
static int drain(struct recording_delayed *s){
 struct cw_decision d;int result;
 while((result=cw_pop(&s->clock,&d))!=CW_WAIT){
  if(result<0)return FQ_INVALID;
  if(result==CW_STEP||(result==CW_UNCERTAIN&&!s->uncertain)){
   int r=boundary(s);if(r<0)return r;
  }
  s->uncertain=result==CW_UNCERTAIN;s->last_decision=d.index;s->have_decision=1;
  int r=publish(s,&d,0);if(r<0)return r;
 }
 return FQ_OK;
}
int rd_clock(struct recording_delayed *s,uint64_t us,uint64_t index){
 if(!s||!s->view||us>INT64_MAX/2||index%960||index/960>UINT32_MAX)return FQ_INVALID;
 if(s->active&&index&&index!=s->input_index+960)return FQ_INVALID;
 if(s->active&&index&&s->capture_mode)return FQ_INVALID;
 if(!s->active||!index){
  if(s->active){int r=rd_end(s);if(r<0)return r;}
  if(s->epoch==UINT32_MAX)return FQ_INVALID;
  s->epoch++;s->active=1;s->have_decision=s->uncertain=s->muted_valid=0;
  s->capture_mode=s->capture_estimated=0;
  ah_init(&s->hold);
  if(cw_init(&s->clock,150,1,100000)!=CW_READY)return FQ_INVALID;
 }
 s->input_index=index;
 int64_t origin=(int64_t)us-(int64_t)(index*1000000/48000);
 if(cw_push(&s->clock,(uint32_t)(index/960),origin)!=CW_READY)return FQ_INVALID;
 return drain(s);
}
int rd_capture_clock(struct recording_delayed *s,uint64_t lo,uint64_t hi,unsigned reason,uint64_t index){
 if(!s||!s->view||index%960||index/960>UINT32_MAX||
    (!reason&&(!lo||hi<lo||hi>INT64_MAX/2))||(reason&&(lo||hi)))return FQ_INVALID;
 if(s->active&&index&&(index!=s->input_index+960||!s->capture_mode))return FQ_INVALID;
 if(!s->active||!index){
  if(s->active){int r=rd_end(s);if(r<0)return r;}
  if(s->epoch==UINT32_MAX)return FQ_INVALID;
  s->epoch++;s->active=1;s->have_decision=s->uncertain=s->muted_valid=s->capture_estimated=0;
  s->capture_mode=1;ah_init(&s->hold);
  if(ccw_init(&s->capture_clock,150)!=CCW_KNOWN)return FQ_INVALID;
 }
 s->input_index=index;
 if(ccw_push(&s->capture_clock,(uint32_t)(index/960),lo,hi,reason)!=CCW_KNOWN)return FQ_INVALID;
 struct ccw_decision d;int r;
 while((r=ccw_pop(&s->capture_clock,&d))!=CCW_WAIT){
  int written=capture_decision(s,&d,r,0);if(written<0)return written;
 }
 return FQ_OK;
}
int rd_packet(struct recording_delayed *s,const void *p,uint32_t n,uint64_t index,unsigned delay){
 if(!s||!s->active||delay>9600)return FQ_INVALID;
 if(!s->hold.initialized&&ah_begin(&s->hold,s->epoch,delay)!=AH_OK)return FQ_INVALID;
 if(delay!=s->hold.delay)return FQ_INVALID;
 uint64_t capture=index>delay?(index-delay)/960:0;
 /* The three-second lookahead exceeds the supported codec delay. An already
  * decided packet arriving now violates that bound; do not mislabel it. */
 if(s->have_decision&&capture<=s->last_decision)return FQ_INVALID;
 return ah_push(&s->hold,p,n,index)==AH_OK?FQ_OK:FQ_INVALID;
}
int rd_muted(struct recording_delayed *s,uint64_t us){
 if(!s||!s->view||us>INT64_MAX/2)return FQ_INVALID;
 if(s->active){int r=rd_end(s);if(r<0)return r;}
 if(us<200000)return FQ_EMPTY;
 uint64_t frontier=us-200000;
 if(s->muted_valid&&frontier<s->muted_frontier){
  if(s->muted_frontier-frontier<=100000)return FQ_EMPTY;
  int r=boundary(s);if(r<0)return r;
 }
 s->muted_frontier=frontier;s->muted_valid=1;
 return ri_watermark(s->view,1,frontier);
}
