/* Offline recovery of this project's opt-in timed MP4 layout.
 * Planning is read-only. It ignores mutable duration fields, validates the
 * remaining header against the native writer and scans complete fragments.
 * It does not repair corrupt encoded payloads or infer missing timestamps.
 * The source must be inactive for the entire plan/copy operation.
 */
#ifndef EUFY_MP4_RECOVERY_H
#define EUFY_MP4_RECOVERY_H
#include <stdint.h>
#include <stddef.h>
typedef int (*mp4_read_at_fn)(void *,uint64_t,void *,size_t);
struct mp4_recovery_update { uint64_t offset,value; };
struct mp4_recovery_plan {
    uint64_t source_size,complete_size,samples[2];
    unsigned header_size,update_count,audio_rate,hevc;
    struct mp4_recovery_update updates[7];
    /* If no audio is presentable, retire its track/trex and up to eight
     * decoder-preroll traf/mdat pairs as same-sized free boxes. No payload is
     * invented or moved. audio_rate/samples still describe the original. */
    uint64_t free_offsets[18];
    unsigned free_count;
};
/* read_at returns zero only after reading all requested bytes.
 * 0: plan valid, -1: unsupported/malformed/unrecoverable, -2: I/O failure.
 * A partial trailing fragment is excluded; every complete fragment is retained.
 * Requires complete video. A declared audio track with no presented samples
 * becomes unused space in the repaired copy; any preroll stays unpresented.
 * No paths are opened and no bytes are written by this function. */
int mp4_recovery_plan(mp4_read_at_fn,void *,uint64_t,struct mp4_recovery_plan *);
#endif
