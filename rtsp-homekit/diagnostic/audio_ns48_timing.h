/* Delay association follows the same fresh/remainder/composite ownership as
 * audio_frame_clock.h. It never edits that raw clock's state or diagnostics.
 */
#ifndef EUFY_AUDIO_NS48_TIMING_H
#define EUFY_AUDIO_NS48_TIMING_H
#include "audio_ns48_tags.h"
struct ns48_timing {uint32_t valid,sequence,remaining;struct ns48_tag tag;};
struct ns48_time {uint32_t delay_samples,epoch,changed;};
typedef int (*ns48_lookup_fn)(uint32_t,uint32_t,uint32_t,unsigned,struct ns48_tag *);
static inline int ns48_timing_update(struct ns48_timing *s,unsigned flag,uint32_t sequence,
                                     unsigned remaining,const struct ns48_tag *fresh,
                                     struct ns48_time *out){
 if(!s||!out)return -1;
 *out=(struct ns48_time){0};
 unsigned previous=s->valid&&sequence==s->sequence+1;
 if(flag>2||remaining>8192||(remaining&1))goto invalid;
 struct ns48_tag tag;
 if(!flag){
  if(fresh||!previous||s->remaining<1920||remaining!=s->remaining-1920)goto invalid;
  tag=s->tag;
 }else{
  if(!fresh||!fresh->node||!fresh->epoch||!fresh->bytes||fresh->bytes>8192||
     (fresh->bytes&1)||(fresh->delay_samples!=0&&fresh->delay_samples!=NS48_DELAY_SAMPLES))goto invalid;
  tag=*fresh;
  if(flag==1){if(tag.bytes<1920||remaining!=tag.bytes-1920)goto invalid;}
  else if(!previous||!s->remaining||s->remaining>=1920||
          s->remaining+tag.bytes<1920||remaining!=s->remaining+tag.bytes-1920||
          tag.epoch!=s->tag.epoch||tag.delay_samples!=s->tag.delay_samples)goto invalid;
 }
 out->changed=!previous||tag.epoch!=s->tag.epoch||tag.delay_samples!=s->tag.delay_samples;
 out->delay_samples=tag.delay_samples;out->epoch=tag.epoch;
 s->tag=tag;s->sequence=sequence;s->remaining=remaining;s->valid=1;return 0;
invalid:s->valid=0;return -1;
}
static inline int ns48_timing_lookup(struct ns48_timing *s,ns48_lookup_fn lookup,
                                     unsigned flag,uint32_t sequence,unsigned remaining,
                                     uint32_t node,uint64_t end,unsigned bytes,struct ns48_time *out){
 struct ns48_tag tag;
 if(flag&&(!lookup||lookup(node,(uint32_t)end,(uint32_t)(end>>32),bytes,&tag))){
  if(s)s->valid=0;
  return -1;
 }
 return ns48_timing_update(s,flag,sequence,remaining,flag?&tag:0,out);
}
/* Compensate the TOTAL measured DSP delay. Raw read-completion timestamps and
 * their continuity errors remain separately observable, without compensation.
 * Codec and resampler delays must still be accounted for at their own stages. */
static inline int ns48_source_time(uint64_t raw_us,unsigned samples,uint64_t *adjusted){
 if(!adjusted||(samples!=0&&samples!=NS48_DELAY_SAMPLES))return -1;
 uint64_t delay=(uint64_t)samples*1000000/48000;
 if(raw_us<delay)return -1;
 *adjusted=raw_us-delay;return 0;
}
#endif
