/* Bounded side metadata for native raw audio nodes. No media/header mutation.
 * One capture producer; readers use atomic snapshots, never the NS mutex.
 * Identity includes node address, raw read-completion timestamp and byte count.
 * Missing, evicted, ambiguous or concurrently changing metadata is an error,
 * never an excuse to substitute the CURRENT filter configuration.
 */
#ifndef EUFY_AUDIO_NS48_TAGS_H
#define EUFY_AUDIO_NS48_TAGS_H
#include <stdint.h>
enum {NS48_TAG_SLOTS=128,NS48_DELAY_SAMPLES=334};
struct ns48_tag {uint32_t node,end_lo,end_hi,bytes,epoch,delay_samples;};
struct ns48_tag_slot {uint32_t sequence;struct ns48_tag tag;};
struct ns48_tags {struct ns48_tag_slot slots[NS48_TAG_SLOTS];uint32_t next,serial;};
static inline void ns48_tag_publish(struct ns48_tags *s,const struct ns48_tag *tag){
 struct ns48_tag_slot *slot=&s->slots[s->next];
 uint32_t serial=s->serial+2;if(!serial)serial=2;s->serial=serial;
 __atomic_store_n(&slot->sequence,serial-1,__ATOMIC_RELAXED);
 __atomic_thread_fence(__ATOMIC_RELEASE);
#define NS48_STORE(field) __atomic_store_n(&slot->tag.field,tag->field,__ATOMIC_RELAXED)
 NS48_STORE(node);NS48_STORE(end_lo);NS48_STORE(end_hi);NS48_STORE(bytes);
 NS48_STORE(epoch);NS48_STORE(delay_samples);
#undef NS48_STORE
 __atomic_store_n(&slot->sequence,serial,__ATOMIC_RELEASE);
 s->next=(s->next+1)%NS48_TAG_SLOTS;
}
static inline int ns48_tag_lookup(const struct ns48_tags *s,uint32_t node,uint32_t lo,
                           uint32_t hi,uint32_t bytes,struct ns48_tag *out){
 if(!s||!out||!node||!bytes)return -1;
 struct ns48_tag found={0};unsigned matches=0;
 for(unsigned i=0;i<NS48_TAG_SLOTS;i++){
  const struct ns48_tag_slot *slot=&s->slots[i];
  uint32_t before=__atomic_load_n(&slot->sequence,__ATOMIC_ACQUIRE);
  if(!before||(before&1)||__atomic_load_n(&slot->tag.node,__ATOMIC_RELAXED)!=node)continue;
  struct ns48_tag t;
#define NS48_LOAD(field) t.field=__atomic_load_n(&slot->tag.field,__ATOMIC_RELAXED)
  NS48_LOAD(node);NS48_LOAD(end_lo);NS48_LOAD(end_hi);NS48_LOAD(bytes);
  NS48_LOAD(epoch);NS48_LOAD(delay_samples);
#undef NS48_LOAD
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  if(__atomic_load_n(&slot->sequence,__ATOMIC_RELAXED)!=before)continue;
  if(t.node!=node||t.end_lo!=lo||t.end_hi!=hi||t.bytes!=bytes)continue;
  if(!t.epoch||(t.delay_samples!=0&&t.delay_samples!=NS48_DELAY_SAMPLES))return -1;
  found=t;matches++;
 }
 if(matches!=1)return -1;
 *out=found;return 0;
}
#endif
