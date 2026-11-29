/* Associate copied capture metadata with native GetFrame output while it owns
 * the node. Never retain/dereference a PCM pointer. This is nominal 48 kHz mono
 * s16 timing, not a qualification of ADC or DSP delay. Unknown timing does not
 * invalidate the PCM. It must not become a read-completion-time fallback.
 */
#ifndef EUFY_AUDIO_CAPTURE_FRAME_H
#define EUFY_AUDIO_CAPTURE_FRAME_H
#include "audio_capture_tags.h"
enum {ACF_OK=0,ACF_UNKNOWN=1,ACF_INVALID=-1,
 ACF_MISSING=11,ACF_BAD_TAG=12,ACF_JOIN=13,ACF_GEOMETRY=14};
struct acf_state {struct act_tag tag;uint32_t sequence,remaining,valid;};
struct acf_time {uint64_t start_lo,start_hi;uint32_t epoch,result,previous,epoch_changed;};
typedef int (*acf_lookup_fn)(uint32_t,uint32_t,uint32_t,unsigned,struct act_tag *);
static inline uint64_t acf_lo(const struct act_tag *t){return ((uint64_t)t->end_lo_hi<<32)|t->end_lo_lo;}
static inline uint64_t acf_hi(const struct act_tag *t){return ((uint64_t)t->end_hi_hi<<32)|t->end_hi_lo;}
/* Propagate the observer's provisional 1000 ppm bound through the nominal
 * sample offset too. Rounding outward matters at fractional-microsecond offsets. */
static inline int acf_before(const struct act_tag *t,unsigned bytes,uint64_t *lo,uint64_t *hi){
 uint64_t numerator=(uint64_t)bytes*1000000,duration=numerator/96000;
 uint64_t ceil_duration=(numerator+95999)/96000,error=(ceil_duration+999)/1000;
 if(acf_lo(t)<=ceil_duration+error||acf_hi(t)>INT64_MAX-error)return -1;
 *lo=acf_lo(t)-ceil_duration-error;*hi=acf_hi(t)-duration+error;return 0;
}
static inline int acf_frame(struct acf_state *s,acf_lookup_fn lookup,unsigned flag,
 uint32_t sequence,unsigned remaining,uint32_t node,uint64_t raw,unsigned bytes,
 struct acf_time *out){
 if(!s||!out)return ACF_INVALID;
 *out=(struct acf_time){0};
 unsigned previous=s->valid&&sequence==(uint32_t)(s->sequence+1);
 struct act_tag tag={0};
 if(flag>2||remaining>8192||(remaining&1))goto invalid;
 if(!flag){
  if(!previous||s->remaining<1920||remaining!=s->remaining-1920)goto invalid;
  tag=s->tag;
 }else{
  if(!node||!raw||!bytes||bytes>8192||(bytes&1))goto invalid;
  if(flag==1){if(bytes<1920||remaining!=bytes-1920)goto invalid;}
  else if(!previous||!s->remaining||s->remaining>=1920||
          s->remaining+bytes<1920||remaining!=s->remaining+bytes-1920)goto invalid;
  if(!lookup||lookup(node,(uint32_t)raw,(uint32_t)(raw>>32),bytes,&tag)){
   tag=(struct act_tag){.node=node,.raw_lo=(uint32_t)raw,.raw_hi=(uint32_t)(raw>>32),
                        .bytes=bytes,.result=ACF_MISSING};
  }else if(tag.node!=node||tag.raw_lo!=(uint32_t)raw||tag.raw_hi!=(uint32_t)(raw>>32)||
           tag.bytes!=bytes||!tag.epoch||tag.reserved||tag.result>10||
           (!tag.result&&(!acf_lo(&tag)||acf_hi(&tag)<acf_lo(&tag)||acf_hi(&tag)>INT64_MAX))||
           (tag.result&&(acf_lo(&tag)||acf_hi(&tag)))){
   tag=(struct act_tag){.node=node,.raw_lo=(uint32_t)raw,.raw_hi=(uint32_t)(raw>>32),
                        .bytes=bytes,.result=ACF_BAD_TAG};
  }
 }
 out->previous=previous;out->epoch=tag.epoch;out->result=tag.result;
 out->epoch_changed=previous&&tag.epoch!=s->tag.epoch;
 if(!tag.result){
  if(acf_before(&tag,remaining+1920,&out->start_lo,&out->start_hi))out->result=ACF_BAD_TAG;
  if(flag==2&&!out->result){
   uint64_t left_lo=0,left_hi=0;
   if(s->tag.result)out->result=s->tag.result;
   else if(acf_before(&s->tag,s->remaining,&left_lo,&left_hi))out->result=ACF_BAD_TAG;
   else {
    /* The frame straddles two raw nodes. Both must describe the same join;
     * a new good node alone cannot certify the older part of this frame. */
    if(left_lo>out->start_lo)out->start_lo=left_lo;
    if(left_hi<out->start_hi)out->start_hi=left_hi;
    if(out->start_lo>out->start_hi)out->result=ACF_JOIN;
   }
  }
 }
 s->tag=tag;s->sequence=sequence;s->remaining=remaining;s->valid=1;
 if(out->result){out->start_lo=out->start_hi=0;return ACF_UNKNOWN;}
 return ACF_OK;
invalid:
 s->valid=0;out->result=ACF_GEOMETRY;return ACF_INVALID;
}
#endif
