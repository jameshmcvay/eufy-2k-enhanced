/* Candidate read-bracket association, not admitted by the firmware launcher.
 * Geometry is the pinned 48 kHz, mono s16, 100 x 960-byte capture ring.
 * Caller must verify the corrected driver, descriptor identity, no pending
 * request, stable SDK clock base and coherent metadata around BOTH snapshots.
 * No audio is consumed here. Failure means unknown timing, never lost media.
 * The interval is in the nominal DMA/SDK clock domain; ADC/filter delay and
 * the provisional rate/observation bounds still require hardware validation.
 */
#ifndef EUFY_AUDIO_CAPTURE_CURSOR_H
#define EUFY_AUDIO_CAPTURE_CURSOR_H
#include <stdint.h>
enum { ACC_RING=96000, ACC_FRAGMENT=960, ACC_READ=3840,
       ACC_RESERVE=4800, ACC_MAX_SPAN_US=2000, ACC_RATE_PPM=1000,
       ACC_OBSERVATION_US=1000 };
struct acc_observation {
 uint64_t clock_lo,clock_hi,reads,bytes;
 uint32_t hw,io;
};
struct acc_interval {uint64_t end_lo,end_hi;};
enum acc_result {
 ACC_OK,ACC_INVALID,ACC_CLOCK,ACC_COUNTER,ACC_CURSOR,ACC_RATE,ACC_OVERRUN
};
static inline int acc_observation_valid(const struct acc_observation *s){
 return s && s->clock_lo && s->clock_hi>=s->clock_lo &&
  s->clock_hi<=INT64_MAX && s->clock_hi-s->clock_lo<=ACC_MAX_SPAN_US &&
  s->hw<ACC_RING && s->io<100 &&
  s->reads<=UINT64_MAX/ACC_READ && s->bytes==s->reads*ACC_READ;
}
static inline unsigned acc_distance(unsigned end,unsigned start){
 return (end+ACC_RING-start)%ACC_RING;
}
static inline enum acc_result acc_associate(const struct acc_observation *before,
 const struct acc_observation *after,struct acc_interval *out){
 if(!out)return ACC_INVALID;
 *out=(struct acc_interval){0};
 if(!acc_observation_valid(before)||!acc_observation_valid(after))return ACC_INVALID;
 if(after->clock_lo<before->clock_hi)return ACC_CLOCK;
 uint64_t elapsed_lo=after->clock_lo-before->clock_hi;
 uint64_t elapsed_hi=after->clock_hi-before->clock_lo;
 /* A complete unseen lap cannot be inferred from modular addresses. */
 if(elapsed_hi>=1000000)return ACC_OVERRUN;
 if(after->reads<=before->reads || after->reads-before->reads!=1 ||
    after->bytes<=before->bytes || after->bytes-before->bytes!=ACC_READ)return ACC_COUNTER;
 if(acc_distance(after->io*ACC_FRAGMENT,before->io*ACC_FRAGMENT)!=ACC_READ)return ACC_CURSOR;
 unsigned advance=acc_distance(after->hw,before->hw);
 uint64_t progress_us=(uint64_t)advance*1000000/ACC_RING;
 uint64_t error=ACC_OBSERVATION_US+elapsed_hi*ACC_RATE_PPM/1000000;
 if(progress_us>elapsed_hi+error || progress_us+error<elapsed_lo)return ACC_RATE;
 unsigned initial_lag=acc_distance(before->hw,before->io*ACC_FRAGMENT);
 /* Conservatively keep the oldest supplied ring slot away from the native
  * five-fragment overwrite guard for the WHOLE read, including descheduling.
  * The extra bound covers observation quantization/rate uncertainty. */
 uint64_t margin=(error*ACC_RING+999999)/1000000;
 if((uint64_t)initial_lag+advance+margin>=ACC_RING-ACC_RESERVE)return ACC_OVERRUN;
 if((uint64_t)initial_lag+advance<ACC_READ)return ACC_CURSOR;
 unsigned lag=acc_distance(after->hw,after->io*ACC_FRAGMENT);
 if(lag!=initial_lag+advance-ACC_READ)return ACC_CURSOR;
 uint64_t lag_us=(uint64_t)lag*1000000/ACC_RING;
 uint64_t uncertainty=ACC_OBSERVATION_US+lag_us*ACC_RATE_PPM/1000000;
 if(after->clock_lo<=lag_us+uncertainty ||
    after->clock_hi>INT64_MAX-uncertainty)return ACC_CLOCK;
 out->end_lo=after->clock_lo-lag_us-uncertainty;
 out->end_hi=after->clock_hi-lag_us+uncertainty;
 return ACC_OK;
}
#endif
