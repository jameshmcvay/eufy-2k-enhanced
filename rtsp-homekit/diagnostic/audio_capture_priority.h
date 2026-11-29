/* Optional ordinary-nice policy for the eligible native capture producer.
 * All operations target the calling thread (PRIO_PROCESS, who=0). No RT policy,
 * global process reprioritization, PCM edits, timestamp edits or process stops.
 * Check each eligible read so a restarted producer cannot inherit a stale
 * success receipt. Failed/refused admission is sticky and externally visible;
 * the caller must still deliver the native read unchanged.
 */
#ifndef EUFY_AUDIO_CAPTURE_PRIORITY_H
#define EUFY_AUDIO_CAPTURE_PRIORITY_H
#include <stdint.h>
enum {ACN_PENDING=0,ACN_ACTIVE=1,ACN_REFUSED=2};
enum {ACN_OK=0,ACN_POLICY=1,ACN_NICE=2,ACN_SET=3,
      ACN_VERIFY_RESTORED=4,ACN_RESTORE_FAILED=5};
struct acn_status {
 uint32_t serial,version,state,reason,attempts;
 int32_t original,effective;
};
_Static_assert(sizeof(struct acn_status)==28,"Capture priority status ABI");
struct acn_ops {int (*policy)(void *),(*get)(void *),(*set)(void *,int);void *context;};
static inline void acn_publish(struct acn_status *s,unsigned state,unsigned reason,
 unsigned attempts,int original,int effective){
 uint32_t serial=__atomic_load_n(&s->serial,__ATOMIC_RELAXED);
 __atomic_store_n(&s->serial,serial+1,__ATOMIC_SEQ_CST);
 s->version=1;s->state=state;s->reason=reason;s->attempts=attempts;
 s->original=original;s->effective=effective;
 __atomic_store_n(&s->serial,serial+2,__ATOMIC_RELEASE);
}
static inline void acn_check(struct acn_status *s,const struct acn_ops *ops){
 if(s->state==ACN_REFUSED)return;
 unsigned attempts=s->attempts;
 if(ops->policy(ops->context)!=0){
  acn_publish(s,ACN_REFUSED,ACN_POLICY,attempts,INT32_MAX,INT32_MAX);return;
 }
 int original=ops->get(ops->context);
 /* libc errors return -1, which is also an intentionally unsupported nice.
  * Only these two exact accepted values can authorize a change or success. */
 if(original!=0&&original!=-5){
  acn_publish(s,ACN_REFUSED,ACN_NICE,attempts,original,original);return;
 }
 if(original==-5){
  if(s->state!=ACN_ACTIVE)acn_publish(s,ACN_ACTIVE,ACN_OK,attempts,-5,-5);
  return;
 }
 attempts++;
 if(ops->set(ops->context,-5)){
  acn_publish(s,ACN_REFUSED,ACN_SET,attempts,original,INT32_MAX);return;
 }
 int effective=ops->get(ops->context);
 if(effective==-5){acn_publish(s,ACN_ACTIVE,ACN_OK,attempts,original,effective);return;}
 /* A successful mutation without a valid readback must restore its baseline.
  * Failure remains visible; never claim success merely because set returned0. */
 int restored=ops->set(ops->context,original)==0;
 effective=ops->get(ops->context);restored=restored&&effective==original;
 acn_publish(s,ACN_REFUSED,restored?ACN_VERIFY_RESTORED:ACN_RESTORE_FAILED,
             attempts,original,effective);
}
#endif
