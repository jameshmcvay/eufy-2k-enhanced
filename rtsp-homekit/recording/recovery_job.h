#ifndef EUFY_RECOVERY_JOB_H
#define EUFY_RECOVERY_JOB_H
#include "mp4_recovery_file.h"
/* Inactive timed-file recovery transaction. Caller MUST hold the pool's
 * .eufy-writer-v1.lock exclusively for the whole operation; no active source.
 * name is a basename ending in .mp4. Requires its empty .unfinished- marker.
 * check revalidates the pinned mount and reserve before every mutation/chunk.
 * Reserved .recover-v1-<name>/ contains only original.mp4 and copy.mp4;
 * copy.mp4 is disposable staging, never an original or published recording.
 * Never put user files there. Unknown entries and linked files are refused.
 * On success name is the synced repaired file, marker is removed, original is
 * preserved in the job directory for paired oldest-file retention. On failure
 * resume using the same name; never manually replay a rename or delete media.
 * Returns 0 success, -1 invalid/unrecoverable, -2 I/O/storage failure.
 * No scanner/startup wiring yet. Uses cooperative ownership, not protection
 * against a separate privileged process editing the directory concurrently.
 */
int recovery_job_run(int pool_fd,const char *name,mp4_recovery_check_fn,void *,
                     struct mp4_recovery_plan *);
#endif
