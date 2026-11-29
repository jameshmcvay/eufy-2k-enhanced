#ifndef EUFY_MP4_RECOVERY_FILE_H
#define EUFY_MP4_RECOVERY_FILE_H
#include "mp4_recovery.h"
/* Offline, inactive source only. Caller must create and own an exclusive new
 * destination file; it must be empty, regular, writable, and not O_APPEND.
 * Original source bytes are NEVER changed. A partial destination on failure is
 * not a recovered recording; caller must not publish it. No paths are opened,
 * renamed, unlinked or truncated. Success fsyncs the destination; the caller
 * still owns closing it and syncing its directory before publication, and must
 * enforce the SD mount/reserve policy when either descriptor is on the camera.
 * Returns 0 success, -1 invalid/unsupported input, -2 I/O/concurrent change.
 * This is not yet connected to recorder startup or a user-facing CLI.
 */
int mp4_recovery_copy(int source_fd,int destination_fd,struct mp4_recovery_plan *);
/* Guarded variants revalidate storage/reserve before the whole copy, each
 * bounded chunk, and completion. check returns zero only when allowed.
 * match reads an already-published destination and requires exact repaired
 * bytes and length; it never writes either descriptor. */
typedef int (*mp4_recovery_check_fn)(void *,uint64_t);
int mp4_recovery_copy_checked(int,int,struct mp4_recovery_plan *,mp4_recovery_check_fn,void *);
int mp4_recovery_match(int,int,struct mp4_recovery_plan *,mp4_recovery_check_fn,void *);
#endif
