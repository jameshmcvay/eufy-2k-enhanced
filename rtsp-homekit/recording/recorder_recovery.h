#ifndef EUFY_RECORDER_RECOVERY_H
#define EUFY_RECORDER_RECOVERY_H
#include "recorder_sink.h"
#include <dirent.h>
/* Worker-owned scanner; never another thread or recursive invocation. The
 * sink's pool lock stays held. Close this before destroying/reopening the sink.
 * service returns zero after servicing live capture/heartbeat, nonzero to
 * abandon recovery (stop request or normal writer failure). It must not destroy
 * the sink or invoke this scanner. Only recovery may be paused by low space;
 * recovery never deletes ordinary footage to make room for its backup copy. */
struct recorder_recovery {
 DIR *directory;
 uint64_t repaired,unsupported,io_failed,deferred,entries,next_scan_ms;
 uint64_t scanned_generation,requested_generation;
 unsigned retry;
};
void rr_init(struct recorder_recovery *);
void rr_close(struct recorder_recovery *);
/* At most 128 directory entries or one unfinished file per call. File planning
 * and copying call service between bounded reads/chunks. 1=work, 0=idle/finished,
 * -1=service/storage interruption. Caller handles its original writer failure.
 * Failed/unsupported files remain marked and retry after 5 minutes. A fully
 * successful scan parks until this exclusive writer leaves another incomplete
 * clip. Initialization and storage recovery force a fresh scan; files added
 * by an unrelated privileged editor are outside the pool-owner contract.
 * now_ms is monotonic and comes from the normal recorder loop. */
int rr_step(struct recorder_recovery *,struct recorder_sink *,uint64_t now_ms,
            int (*service)(void *),void *);
#endif
