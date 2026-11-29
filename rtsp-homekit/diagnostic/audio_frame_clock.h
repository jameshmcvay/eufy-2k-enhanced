#ifndef EUFY_AUDIO_FRAME_CLOCK_H
#define EUFY_AUDIO_FRAME_CLOCK_H
#include <stdint.h>
/* 48 kHz mono s16, 960 samples per delivered frame. Raw node timestamps are
 * device-read completion times, not proven sensor capture times. All metadata
 * is copied while GetFrame owns the node, before ReleaseFrame. No pointers are
 * retained. Flag 0 uses a copied remainder; 1 a fresh node; 2 a composite. */
struct afc_state {
 uint64_t raw_end,last_end;
 uint32_t remaining,sequence,valid;
};
struct afc_time {uint64_t start_us;int64_t continuity_error_us;unsigned has_previous;};
static int afc_update(struct afc_state *s,unsigned flag,uint32_t sequence,
                     unsigned remaining,uint64_t raw_end,unsigned raw_bytes,
                     struct afc_time *out){
 if(!s||!out)return -1;
 *out=(struct afc_time){0};
 unsigned previous=s->valid&&sequence==(uint32_t)(s->sequence+1);
 if(flag>2||remaining>8192||(remaining&1))goto invalid;
 if(flag==0){
  if(!previous||s->remaining<1920||remaining!=s->remaining-1920)goto invalid;
  raw_end=s->raw_end;
 }else{
  if(!raw_bytes||raw_bytes>8192||(raw_bytes&1)||!raw_end||raw_end>INT64_MAX)goto invalid;
  if(flag==1){if(raw_bytes<1920||remaining!=raw_bytes-1920)goto invalid;}
  else if(!previous||!s->remaining||s->remaining>=1920||
          s->remaining+raw_bytes<1920||remaining!=s->remaining+raw_bytes-1920)goto invalid;
 }
 uint64_t duration=(uint64_t)(remaining+1920)*1000000/96000;
 if(raw_end<duration)goto invalid;
 out->start_us=raw_end-duration;out->has_previous=previous;
 if(previous)out->continuity_error_us=(int64_t)out->start_us-(int64_t)s->last_end;
 s->raw_end=raw_end;s->last_end=out->start_us+20000;
 s->remaining=remaining;s->sequence=sequence;s->valid=1;return 0;
invalid:s->valid=0;return -1;
}
#endif
