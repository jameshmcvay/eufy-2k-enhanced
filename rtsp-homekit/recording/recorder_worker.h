#ifndef EUFY_RECORDER_WORKER_H
#define EUFY_RECORDER_WORKER_H
#include "frame_queue.h"
#include "plain_mp4.h"
#include "aac_provenance.h"
/* Worker-thread only; producer queues contain AVCC access units / raw AAC-LC.
 * Both timestamps use the same microsecond clock. Duration is track ticks:
 * video 90000 Hz, audio configured rate (1024 samples). No B frames.
 * Caller owns buffers, configuration, and queues for the entire worker lifetime.
 * open must initialize the supplied writer; close flushes/closes the sink.
 */
typedef int (*rw_open_fn)(void *,struct mp4_writer *,const struct mp4_config *);
typedef int (*rw_open_timed_fn)(void *,struct mp4_writer *,const struct mp4_config *,
 const uint64_t first[2],unsigned preroll);
typedef int (*rw_close_fn)(void *,int failed);
/* Worker-owned saturating counters, retained across worker replacement by
 * an optional shared binding. Drops distinguish held fronts from packets
 * discarded while waiting for a keyframe or preceding a segment origin. */
struct rw_statistics {uint32_t video_gaps,audio_gaps,audio_boundaries,dropped,held_discards;};
struct recorder_worker {
 struct frame_queue *queue[2];
 void *buffer[2];size_t capacity[2];
 struct fq_packet packet[2];unsigned ready[2];
 struct mp4_config config;struct mp4_writer writer;
 rw_open_fn open;rw_close_fn close;void *opaque;
 uint64_t origin,rotate_us,segments,gaps,dropped,watermark[2],watermark_events;
 unsigned watermark_valid[2];
 unsigned active,failed,ending,audio_boundary_pending;
 struct rw_statistics *statistics; /* set after init, before first step */
 /* Metadata for the held/most recently consumed audio front. It is not a
  * preroll cache; only an explicitly tagged consecutive packet can qualify. */
 struct aac_provenance audio_front;
 unsigned audio_offset;
 /* Optional timed output. One actual encoded predecessor, worker-owned and
  * bounded; no inferred/zero-filled AAC. Lost queues invalidate it. */
 rw_open_timed_fn open_timed;
 struct aac_provenance previous_audio;
 unsigned char previous_payload[AQ_AAC_BYTES];
 unsigned previous_size,audio_trim;
 unsigned track_finished[2];
 /* Events-only recording, off unless events is set after init. The caller
  * refreshes the three marks before each step, in wrapping capture
  * milliseconds: the newest queued video, and the latest frame with motion.
  * Without a readable motion source every clip is kept. */
 unsigned events,event_flush,motion_known,motion_seen;
 uint32_t newest_ms,motion_ms;
 uint64_t skipped;
};
/* A packet waits until this much later video is queued, so a clip can begin
 * at the key frame before the motion. Clips end at the first key frame once
 * no motion has been seen for the tail. */
#define RW_EVENT_AHEAD_MS 7000
#define RW_EVENT_TAIL_MS 10000
int rw_init(struct recorder_worker *,struct frame_queue *video,struct frame_queue *audio,
 void *video_buffer,size_t video_capacity,void *audio_buffer,size_t audio_capacity,
 const struct mp4_config *,uint64_t rotate_us,rw_open_fn,rw_close_fn,void *);
/* Opt-in, before any rw_step: callback must use mp4_begin_timed with exactly
 * the supplied first DTS/preroll and close must finalize successful files.
 * Muted starts use a video-only config; audio resumes at the next IDR.
 * The recording process selects this only with its internal timed opt-in. */
int rw_enable_timed(struct recorder_worker *,rw_open_timed_fn);
/* Consumer only, after the named producer's final publication is acknowledged.
 * This removes only lookahead waits on an empty, finished track, never its
 * queued/held media. The other producer may continue (ordered shutdown). */
int rw_track_finished(struct recorder_worker *,unsigned track);
int rw_track_drained(struct recorder_worker *,unsigned track);
/* 0 waiting, 1 processed, 2 discontinuity, -1 permanent failure. Never sleeps.
 * Waits for both track frontiers or an explicit timestamp watermark. A watermark
 * has flags FQ_WATERMARK, one zero payload byte and duration 1. It promises no
 * subsequent packet on that queue has an earlier timestamp, including after
 * encoder restart. It advances time without writing a media sample, so muted
 * audio need not stall video. Missing producers without watermarks still cause
 * bounded queue overflow rather than blocking capture.
 * An ordered audio boundary remains a reported discontinuity. A forward step
 * retains every packet and its clock gap in the current segment. Classification
 * waits for the next audio packet or a sufficient timestamp watermark, using
 * the same bounded queues as normal interleaving. A backward step preserves
 * the old segment's valid video until the next IDR; audio before the new origin
 * is still counted as dropped in original mode. Timed mode retains leading
 * audio with a positive video offset; without a later IDR at shutdown, drops
 * remain explicit. Timed queue loss drains accepted prefixes: audio loss keeps
 * valid video; video loss closes the old file and waits for an IDR while
 * retaining unrelated AAC. Legacy queue loss retains flush-and-recover.
 */
int rw_step(struct recorder_worker *);
int rw_stop(struct recorder_worker *);
/* Only after producers are quiescent: drain remaining queued samples, then close.
 * Unlike rw_stop, this may perform I/O for every buffered packet. */
int rw_finish(struct recorder_worker *);
#endif
