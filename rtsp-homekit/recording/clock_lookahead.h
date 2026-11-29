#ifndef EUFY_CLOCK_LOOKAHEAD_H
#define EUFY_CLOCK_LOOKAHEAD_H
#include <stdint.h>
#define CW_CAPACITY 256u
/* Metadata-only clock classifier. Indices are 20ms
 * capture chunks; offsets use the shared video clock minus the sample count.
 * Caller must retain encoded packets until their mapping decision is ready.
 * No claim is made that read-completion offsets prove physical sample loss. */
struct cw_point {uint32_t index;int64_t offset_us;};
struct cw_decision {uint32_t index;int64_t origin_us;};
struct clock_window {
 struct cw_point points[CW_CAPACITY];
 uint32_t head,count,horizon,max_observation_gap,last_index;
 int64_t threshold_us,anchor_us;
 unsigned have_index,anchored,ending;
};
enum {CW_WAIT=0,CW_READY=1,CW_STEP=2,CW_UNCERTAIN=3,CW_TAIL=4,CW_INVALID=-1,CW_FULL=-2};
int cw_init(struct clock_window *,uint32_t horizon_chunks,uint32_t max_observation_gap,int64_t threshold_us);
/* FULL/INVALID do not discard or mutate queued observations. One owner thread. */
int cw_push(struct clock_window *,uint32_t capture_index,int64_t offset_us);
/* STEP is an explicit segment/clock discontinuity, never silently relabelled
 * as continuous media. UNCERTAIN means observation coverage was insufficient.
 * Excursions lasting longer than the horizon may legitimately produce steps. */
int cw_pop(struct clock_window *,struct cw_decision *);
/* No future evidence exists for the tail. Always marks it provisional, even
 * if an earlier anchor exists; caller must choose an explicit tail policy.
 * Entering tail mode forbids further observations until reinitialized. */
int cw_tail(struct clock_window *,struct cw_decision *);
#endif
