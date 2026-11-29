#ifndef EUFY_AUDIO_CAPTURE_EVENT_H
#define EUFY_AUDIO_CAPTURE_EVENT_H
/* Optional diagnostic: single producer, bounded metadata only. No PCM, I/O,
 * allocation, extra sampling or timestamp changes. Freeze once, after the
 * first cursor/counter/overrun fault (or native read error) and 24 more reads.
 * Consumers must require frozen==1 and stable even serial around their read.
 * These records describe read return, before later tag-publication checks.
 */
#include "../research/audio_capture_cursor.h"
enum {ACE_MAGIC=0x41434531,ACE_SLOTS=64,ACE_AFTER=24,
 ACE_BEFORE_VALID=1,ACE_AFTER_VALID=2,ACE_ELIGIBLE=4};
struct ace_record {
 uint32_t read_sequence,reason,flags;
 int32_t native_result;
 struct acc_observation before,after;
 struct acc_interval interval;
};
struct ace_log {
 uint32_t serial,magic,head,count,triggered,trigger_sequence,remaining,frozen;
 struct ace_record records[ACE_SLOTS];
};
_Static_assert(sizeof(struct ace_record)==112,"Fixed event-record ABI");
_Static_assert(sizeof(struct ace_log)==7200,"Bounded event-log ABI");
static inline void ace_push(struct ace_log *s,uint32_t sequence,unsigned reason,
 unsigned flags,int32_t result,const struct acc_observation *before,
 const struct acc_observation *after,const struct acc_interval *interval){
 if(__atomic_load_n(&s->frozen,__ATOMIC_ACQUIRE))return;
 uint32_t serial=__atomic_load_n(&s->serial,__ATOMIC_RELAXED);
 __atomic_store_n(&s->serial,serial+1,__ATOMIC_SEQ_CST);
 s->magic=ACE_MAGIC;
 s->records[s->head]=(struct ace_record){sequence,reason,flags,result,
  (flags&ACE_BEFORE_VALID)?*before:(struct acc_observation){0},
  (flags&ACE_AFTER_VALID)?*after:(struct acc_observation){0},
  reason==ACC_OK?*interval:(struct acc_interval){0}};
 s->head=(s->head+1)&(ACE_SLOTS-1);
 if(s->count<ACE_SLOTS)s->count++;
 if(!s->triggered&&(result<0||reason==ACC_COUNTER||reason==ACC_CURSOR||reason==ACC_OVERRUN)){
  s->triggered=1;s->trigger_sequence=sequence;s->remaining=ACE_AFTER;
 }else if(s->triggered&&s->remaining){
  s->remaining--;
  if(!s->remaining)__atomic_store_n(&s->frozen,1,__ATOMIC_RELEASE);
 }
 __atomic_store_n(&s->serial,serial+2,__ATOMIC_RELEASE);
}
#endif
