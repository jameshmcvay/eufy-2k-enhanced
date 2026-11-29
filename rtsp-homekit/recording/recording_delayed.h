#ifndef EUFY_RECORDING_DELAYED_H
#define EUFY_RECORDING_DELAYED_H
#include "recording_ipc.h"
#include "clock_lookahead.h"
#include "capture_clock_window.h"
#include "audio_hold.h"
/* First mapper step, metadata only. Frozen until rd_init, including across
 * codec epochs. A step is not evidence of missing ADC samples. No new I/O,
 * allocation, locks, timing changes or payload copies in the decision path. */
struct rd_capture_step {
 uint32_t ready,epoch,index,input_index;
 int64_t previous_origin_us,origin_us,lo,hi;
 struct ccw_point previous_anchor;
 uint32_t tail;
 int32_t boundary_result;
};
/* Single audio producer; shares only the existing IPC with video/worker. */
struct recording_delayed {
 struct recording_view *view;
 union {struct clock_window clock;struct capture_clock_window capture_clock;};
 struct audio_hold hold;
 uint64_t input_index,muted_frontier;
 uint32_t epoch,last_decision,emitted_epoch;
 unsigned active,have_decision,uncertain,muted_valid;
 uint32_t boundaries,discarded,emitted,tail_emitted;
 unsigned capture_mode,capture_estimated;
 uint32_t estimated_frames,unbounded_frames,unanchored_frames,estimated_packets,capture_steps;
 struct rd_capture_step first_step;
};
void rd_init(struct recording_delayed *,struct recording_view *);
int rd_clock(struct recording_delayed *,uint64_t measured_us,uint64_t input_index);
/* Capture intervals are a separate, explicit mode. Unknown observations use
 * zero bounds and a nonzero reason. Encoded payloads remain in the existing
 * bounded hold queue; estimated timing is counted separately from known data.
 * A mode change requires a new codec epoch (input_index zero). */
int rd_capture_clock(struct recording_delayed *,uint64_t start_lo,uint64_t start_hi,
                     unsigned reason,uint64_t input_index);
int rd_packet(struct recording_delayed *,const void *,uint32_t,uint64_t coded_index,unsigned delay);
/* At mute/end, preserve the bounded tail using the last established clock
 * origin and count it separately. Without an anchor, discard explicitly.
 * No fabricated silence; provisional tail timing is not future-validated. */
int rd_muted(struct recording_delayed *,uint64_t measured_us);
int rd_end(struct recording_delayed *);
/* Final producer shutdown: preserve tail without a restart boundary, allowing
 * the worker to drain the final video too after both producers acknowledge. */
int rd_finish(struct recording_delayed *);
#endif
