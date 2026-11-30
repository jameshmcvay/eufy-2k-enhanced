#ifndef EUFY_FRAME_QUEUE_H
#define EUFY_FRAME_QUEUE_H
#include <stddef.h>
#include <stdint.h>
/* Exactly one producer and one consumer per queue; use separate audio/video
 * queues. Initialize before starting either thread. Storage is caller-owned,
 * non-overlapping, and lives until both threads stop. No I/O/allocation/waits.
 * Timestamps and duration retain the caller's units; no clock conversion here.
 */
struct fq_packet { uint64_t timestamp; uint32_t duration, flags, size, offset; };
/* Shared state contains no process-local pointers. Zero once before either
 * endpoint starts; each endpoint may map the same storage at another address. */
struct fq_state {uint32_t head,tail,byte_tail,lost,byte_head;};
/* Optional fixed-width diagnostics, separate from the shared cursor ABI.
 * Producer owns the first three counters; consumer owns discarded_packets.
 * Each saturates instead of wrapping. Counts packets (including control
 * markers), not decoded frames or a duration of missing footage. */
struct fq_loss_stats {
    uint32_t capacity_events,source_events,rejected_packets,discarded_packets;
};
struct frame_queue {
    unsigned char *bytes;
    struct fq_packet *packets;
    uint32_t byte_capacity, packet_capacity;
    struct fq_state *state;
    struct fq_state local; /* used by fq_init; queue objects must not be moved */
    /* Bind before either endpoint runs; storage is zeroed by its creator.
     * NULL disables diagnostics without changing shared queue layout. */
    struct fq_loss_stats *losses;
};
enum {FQ_KEYFRAME=1,FQ_WATERMARK=2,FQ_BOUNDARY=4,FQ_AAC_PROVENANCE=8,FQ_AAC_FIRST=16};
enum { FQ_EMPTY=0, FQ_OK=1, FQ_GAP=2, FQ_INVALID=-1, FQ_SMALL=-2 };
int fq_init(struct frame_queue *, void *, uint32_t, struct fq_packet *, uint32_t);
/* Bind an endpoint to preinitialized shared state without resetting it.
 * State, bytes and packets must share lifetime; capacity/layout must agree.
 * byte_head is producer-only, even when state is mapped by both endpoints. */
int fq_bind(struct frame_queue *,void *,uint32_t,struct fq_packet *,uint32_t,struct fq_state *);
/* An oversize/full packet marks a discontinuity. Further pushes are rejected
 * until the consumer acknowledges it. Inputs must not alias queue storage. */
int fq_push(struct frame_queue *, const void *, uint32_t, uint64_t, uint32_t, uint32_t);
/* Same single-packet admission/publication using two nonempty source spans.
 * Copies directly into the ring; neither span may alias queue storage. No
 * intermediate payload buffer and no extra descriptor are needed for metadata.
 * Invalid/overflowing span lengths publish nothing. */
int fq_push_pair(struct frame_queue *,const void *,uint32_t,const void *,uint32_t,
                  uint64_t,uint32_t,uint32_t);
/* Producer only: explicitly announce a source discontinuity. Same loss gate
 * as overflow; the consumer closes the segment and acknowledges the gap. */
int fq_discontinuity(struct frame_queue *);
/* GAP flushes queued frames: close the current segment and wait for a new IDR.
 * SMALL preserves the packet for retry; output must not alias queue storage. */
int fq_pop(struct frame_queue *, void *, size_t, struct fq_packet *);
/* Consumer only: deliver every accepted packet before acknowledging GAP.
 * The producer remains gated while that prefix drains. No layout change,
 * extra storage or blocked producer. Caller must handle the resulting gap in
 * media order; it must not flush a held packet merely because lost is set. */
int fq_pop_ordered(struct frame_queue *,void *,size_t,struct fq_packet *);
/* Consumer only: discard the currently published snapshot, preserving any
 * pending loss gate. Acknowledge loss only through fq_pop. Returns packets. */
uint32_t fq_discard(struct frame_queue *);
/* Consumer only: nonzero while pushes are gated or either capacity is 3/4 used. */
int fq_pressed(const struct frame_queue *);
#endif
