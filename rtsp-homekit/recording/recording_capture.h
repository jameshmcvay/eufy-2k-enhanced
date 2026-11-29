#ifndef EUFY_RECORDING_CAPTURE_H
#define EUFY_RECORDING_CAPTURE_H
#include "recording_ipc.h"
enum {RC_FAILURE_INPUT=1,RC_FAILURE_HEADERS,RC_FAILURE_CONFIG,RC_FAILURE_CONVERT,
      RC_FAILURE_TIME_ORDER,RC_FAILURE_TIME_GAP,RC_FAILURE_DURATION,RC_FAILURE_QUEUE};
/* Video callback adapter. One caller/thread; caller-owned nonoverlapping
 * buffers. No allocation, file I/O or waiting. Input is one Annex-B access
 * unit. Retain one frame so its duration follows the next actual timestamp.
 * Timestamps must already use the recorder's common monotonic clock. */
struct recording_capture {
 struct recording_view *view;
 unsigned char *pending,*scratch;
 size_t capacity,bytes;
 unsigned char sps[1024],pps[1024],vps[1024];
 size_t sn,pn,vn;
 unsigned codec;
 uint64_t timestamp;
 /* Optional startup warmup: require this many IDRs with unchanged headers
  * before publishing immutable configuration. Set before the first callback. */
 unsigned warmup_keys,warmup_seen;
 int key,failed;
 unsigned discontinuities;
 /* Published once on failure. Readers acquire failure_reason before reading
  * the immutable timestamps; no media or shared-queue ABI changes. */
 unsigned failure_reason;
 uint64_t failure_previous_us,failure_observed_us;
};
int rc_init(struct recording_capture *,struct recording_view *,void *,void *,size_t);
/* Select once before callbacks. Changing codec requires a fresh mapping. */
int rc_init_hevc(struct recording_capture *,struct recording_view *,void *,void *,size_t);
/* 1 accepted, 0 waiting for headers, 2 queue discontinuity, negative failure.
 * A codec change or malformed input stops this recorder, not native streams. */
int rc_video(struct recording_capture *,const void *,size_t,uint64_t);
/* Video producer only, after its last callback. Caller supplies the measured
 * end of the final frame; does not finish the independent audio producer. */
int rc_finish(struct recording_capture *,uint64_t end_us);
#endif
