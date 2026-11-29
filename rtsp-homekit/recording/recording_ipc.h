#ifndef EUFY_RECORDING_IPC_H
#define EUFY_RECORDING_IPC_H
#include "frame_queue.h"
#include "plain_mp4.h"
#include "recorder_worker.h"
#include "aac_provenance.h"
/* Maximum single encoded frame, including producer and worker scratch buffers. */
#define RI_VIDEO_BYTES (1u<<20)
/* A blocked SD writer can accumulate over 1 MiB across ordinary frames. */
#define RI_VIDEO_QUEUE_BYTES (1u<<21)
/* 48 kHz AAC plus provenance used 71,942 bytes across a measured writer stall. */
#define RI_AUDIO_BYTES (1u<<17)
#define RI_VIDEO_PACKETS 256u
/* With ordinary 48 kHz AAC, 256 descriptors fill before the byte pool. */
#define RI_AUDIO_PACKETS 512u
#define RI_VERSION 14u
#define RI_MAGIC 0x45554d50u
/* All shared fields have fixed-width types. Config becomes immutable when
 * configured is published. Only video producer publishes config; only worker
 * sets worker_state/error. Queue cursors retain SPSC ownership. */
enum {RI_AVC=1,RI_HEVC=2};
enum {RI_CREATED=1,RI_READY=2,RI_STOPPING=3,RI_STOPPED=4,RI_FAILED=5,RI_WAITING=6};
enum {RI_CONFIG_CHANGED=1,RI_BAD_CONFIG=2,RI_BAD_VIDEO=3,RI_BAD_AUDIO=4};
enum {RI_STORAGE_OFF=0,RI_STORAGE_READY=1,RI_STORAGE_WAITING=2};
enum {RI_DRAIN_ORDERED=1,RI_DRAIN_VIDEO_RELEASE=2};
#define RI_STOP_MS 2000u
#define RI_ORDERED_STOP_IDLE_MS 6000u
#define RI_ORDERED_STOP_MAX_MS (2u * RI_ORDERED_STOP_IDLE_MS)
struct recording_shared {
 uint32_t magic,version,bytes,worker_state,error,configured,producer_error,producer_done,worker_heartbeat_ms;
 uint32_t width,height,sps_size,pps_size,audio_rate,audio_channels;
 unsigned char sps[128],pps[128];
 uint32_t video_codec,hvcc_size;
 unsigned char hvcc[3072];
 struct fq_state video_state,audio_state;
 uint32_t stop_requested,producers_stopped;
 /* Delayed audio consumes about 75 video slots at 25 fps before any storage
  * stall. Extra descriptors add 3 KiB; encoded-byte pools remain bounded. */
 struct fq_packet video_packets[RI_VIDEO_PACKETS],audio_packets[RI_AUDIO_PACKETS];
 unsigned char video[RI_VIDEO_QUEUE_BYTES],audio[RI_AUDIO_BYTES];
 /* Worker-owned storage status. READY queues continue while storage waits;
  * discards count consumed packets, not unknown overflow loss. */
 uint32_t storage_state,storage_recoveries,storage_discards,drain_control;
 struct fq_loss_stats video_losses,audio_losses;
 struct rw_statistics worker_statistics;
 /* Video producer only, for event recording. capture_ms is the newest queued
  * video timestamp in milliseconds (wrapping); motion_ms is the capture time
  * of the latest frame seen with motion active and motion_count counts them.
  * motion_source: 0 never reported, 1 readable, 2 unreadable. */
 uint32_t capture_ms,motion_ms,motion_count,motion_source;
};
struct recording_view {struct recording_shared *shared;struct frame_queue video,audio;};
/* Creator only, before endpoints attach. No allocation, paths or camera calls. */
int ri_init(void *,size_t);
int ri_bind(struct recording_view *,void *,size_t);
/* Video producer only. Returns 0 for first/equal config; -2 permanently marks
 * a changed/invalid config. Never relabel queued samples after a codec change. */
int ri_publish(struct recording_view *,const void *sps,size_t,const void *pps,size_t);
int ri_publish_hevc(struct recording_view *,const void *vps,size_t,const void *sps,size_t,const void *pps,size_t);
/* Worker snapshot, pointers remain valid for mapping lifetime. */
int ri_config(struct recording_view *,struct mp4_config *);
/* Worker only; failure/stop cannot be reversed within this mapping. */
int ri_worker_state(struct recording_view *,unsigned state,unsigned error);
/* Producers: same monotonic microsecond clock for both tracks. Video duration
 * is 90kHz ticks; AAC-LC duration is 1024 samples at 48kHz. No storage I/O. */
int ri_video(struct recording_view *,const void *,uint32_t,uint64_t,uint32_t,int key);
int ri_audio(struct recording_view *,const void *,uint32_t,uint64_t);
/* Video producer only, after ri_video for the same frame. No I/O. */
void ri_motion(struct recording_view *,int readable,int active);
/* Optional packet identity for safe decoder preroll. Caller must identify the
 * real encoder epoch/packet ordinal and flag its first successfully enqueued
 * packet (including after producer replacement or suppressed startup packets).
 * All raw AAC bytes and the supplied presentation timestamp are preserved. */
int ri_audio_tagged(struct recording_view *,const void *,uint32_t,uint64_t,
                    uint32_t epoch,uint32_t packet_index,unsigned first);
int ri_discontinuity(struct recording_view *,unsigned track);
/* Caller promises no subsequent packet on this track precedes timestamp.
 * Account for encoder delay on resume; this is not simply wall-clock time. */
int ri_watermark(struct recording_view *,unsigned track,uint64_t timestamp);
/* Ordered audio epoch boundary: preserves preceding audio in the queue. */
int ri_audio_boundary(struct recording_view *);
/* Coordinator only, after BOTH producer callbacks have stopped. Queued data
 * remains available for graceful worker drain; no new production is allowed. */
int ri_finish(struct recording_view *);
/* Worker requests; each producer acknowledges only after its final enqueue.
 * The second acknowledgement publishes done. Track 0 is video, 1 is audio. */
int ri_request_stop(struct recording_view *);
int ri_stop_requested(struct recording_view *);
int ri_producer_stopped(struct recording_view *,unsigned track);
/* Opt-in before READY: audio stops first; video remains available until the
 * consumer has written all queued AND held audio, then explicitly releases it.
 * No native encoder API or IDR request is made by these shared-memory helpers. */
int ri_enable_ordered_stop(struct recording_view *);
int ri_ordered_stop(struct recording_view *);
int ri_track_stop_requested(struct recording_view *,unsigned track);
/* Consumer only, after rw_track_drained(audio), or no worker/held audio exists.
 * Rechecks producer ack and ring emptiness. Never use queue emptiness alone
 * when a worker may hold an already-popped AAC packet. */
int ri_release_video(struct recording_view *);
#endif
