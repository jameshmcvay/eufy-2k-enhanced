/* Optional first-fault CPU context, paired by native read sequence with ACE.
 * Single producer; no scheduling changes, PCM access or output. Readers require
 * a frozen log, stable even serial and exact sequence correspondence to ACE.
 */
#ifndef EUFY_AUDIO_CAPTURE_CPU_H
#define EUFY_AUDIO_CAPTURE_CPU_H
#include <stdint.h>
enum {ACP_MAGIC=0x41435031,ACP_SLOTS=64};
struct acp_observation {
 uint64_t clock_lo,clock_hi,cpu_ns;
 uint32_t voluntary,involuntary,valid,reserved;
};
struct acp_record {uint32_t sequence,reserved;struct acp_observation before,after;};
struct acp_log {
 uint32_t serial,magic,last_sequence,frozen_sequence;
 struct acp_record records[ACP_SLOTS];
};
_Static_assert(sizeof(struct acp_observation)==40,"CPU observation ABI");
_Static_assert(sizeof(struct acp_record)==88,"CPU record ABI");
_Static_assert(sizeof(struct acp_log)==5648,"Bounded CPU log ABI");
/* Explicit old-time MIPS o32 libc ABI; no host time_t or struct layouts. */
struct acp_timespec {int32_t seconds,nanoseconds;};
struct acp_rusage {int32_t user_sec,user_usec,system_sec,system_usec,other[12],voluntary,involuntary;};
_Static_assert(sizeof(struct acp_rusage)==72,"Native o32 rusage ABI");
struct acp_ops {
 uint64_t (*clock)(void *);
 int (*cpu)(void *,struct acp_timespec *);
 int (*usage)(void *,struct acp_rusage *);
 void *context;
};
static inline struct acp_observation acp_sample(const struct acp_ops *ops){
 struct acp_observation s={0};struct acp_timespec cpu={0};struct acp_rusage usage={0};
 s.clock_lo=ops->clock(ops->context);
 int rc=ops->cpu(ops->context,&cpu)||ops->usage(ops->context,&usage);
 s.clock_hi=ops->clock(ops->context);
 if(rc||s.clock_hi<s.clock_lo||cpu.seconds<0||cpu.nanoseconds<0||cpu.nanoseconds>=1000000000||
    usage.voluntary<0||usage.involuntary<0)return (struct acp_observation){0};
 s.cpu_ns=(uint64_t)cpu.seconds*1000000000+(uint32_t)cpu.nanoseconds;
 s.voluntary=(uint32_t)usage.voluntary;s.involuntary=(uint32_t)usage.involuntary;s.valid=1;
 return s;
}
static inline void acp_push(struct acp_log *log,uint32_t sequence,
 const struct acp_observation *before,const struct acp_observation *after,unsigned frozen){
 if(__atomic_load_n(&log->frozen_sequence,__ATOMIC_ACQUIRE))return;
 uint32_t serial=__atomic_load_n(&log->serial,__ATOMIC_RELAXED);
 __atomic_store_n(&log->serial,serial+1,__ATOMIC_SEQ_CST);
 log->magic=ACP_MAGIC;
 log->records[sequence&(ACP_SLOTS-1)]=(struct acp_record){sequence,0,*before,*after};
 log->last_sequence=sequence;
 if(frozen)__atomic_store_n(&log->frozen_sequence,sequence,__ATOMIC_RELEASE);
 __atomic_store_n(&log->serial,serial+2,__ATOMIC_RELEASE);
}
#endif
