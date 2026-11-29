/* Per-node side metadata. Single native capture producer; downstream readers
 * copy fixed-width atomic words. An uncertain tag remains available explicitly
 * and cannot be mistaken for a zero-delay fallback to the native timestamp.
 */
#ifndef EUFY_AUDIO_CAPTURE_TAGS_H
#define EUFY_AUDIO_CAPTURE_TAGS_H
#include <stdint.h>
enum {ACT_SLOTS=128,ACT_WORDS=11};
struct act_tag {uint32_t node,raw_lo,raw_hi,bytes,epoch,result,
 end_lo_lo,end_lo_hi,end_hi_lo,end_hi_hi,reserved;};
struct act_slot {uint32_t serial,words[ACT_WORDS];};
struct act_tags {struct act_slot slots[ACT_SLOTS];uint32_t next,serial;};
_Static_assert(sizeof(struct act_tag)==ACT_WORDS*4,"Capture tag fixed-width ABI");
static inline void act_publish(struct act_tags *s,const struct act_tag *t){
 uint32_t words[ACT_WORDS];__builtin_memcpy(words,t,sizeof(words));
 struct act_slot *slot=&s->slots[s->next];
 uint32_t serial=s->serial+2;if(!serial)serial=2;s->serial=serial;
 __atomic_store_n(&slot->serial,serial-1,__ATOMIC_RELAXED);
 __atomic_thread_fence(__ATOMIC_RELEASE);
 for(unsigned i=0;i<ACT_WORDS;i++)__atomic_store_n(&slot->words[i],words[i],__ATOMIC_RELAXED);
 __atomic_store_n(&slot->serial,serial,__ATOMIC_RELEASE);
 s->next=(s->next+1)%ACT_SLOTS;
}
static inline int act_lookup(const struct act_tags *s,uint32_t node,uint64_t raw,
 unsigned bytes,struct act_tag *out){
 if(!s||!out||!node||!bytes)return -1;
 *out=(struct act_tag){0};unsigned matches=0;
 for(unsigned slot=0;slot<ACT_SLOTS;slot++){
  const struct act_slot *p=&s->slots[slot];
  uint32_t serial=__atomic_load_n(&p->serial,__ATOMIC_ACQUIRE),words[ACT_WORDS];
  if(!serial||(serial&1))continue;
  for(unsigned i=0;i<ACT_WORDS;i++)words[i]=__atomic_load_n(&p->words[i],__ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  if(__atomic_load_n(&p->serial,__ATOMIC_RELAXED)!=serial)continue;
  struct act_tag t;__builtin_memcpy(&t,words,sizeof(t));
  if(t.node!=node || t.raw_lo!=(uint32_t)raw || t.raw_hi!=(uint32_t)(raw>>32) || t.bytes!=bytes)continue;
  uint64_t lo=((uint64_t)t.end_lo_hi<<32)|t.end_lo_lo;
  uint64_t hi=((uint64_t)t.end_hi_hi<<32)|t.end_hi_lo;
  if(!t.epoch || t.reserved || t.result>10 ||
     (!t.result&&(!lo||hi<lo||hi>INT64_MAX)) || (t.result&&(lo||hi))){
   *out=(struct act_tag){0};return -1;
  }
  *out=t;matches++;
 }
 if(matches!=1){*out=(struct act_tag){0};return -1;}
 return 0;
}
#endif
