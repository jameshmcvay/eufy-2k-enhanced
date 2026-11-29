#ifndef EUFY_SD_STORAGE_H
#define EUFY_SD_STORAGE_H
#include <stdint.h>
/* Worker-thread only. No deletion, formatting or native recorder changes.
 * Pins a directory on the mounted SD block device; never creates the mountpoint.
 * Check again before each fragment and stop the segment on any error.
 */
struct sd_storage { int mountfd, dirfd; uint64_t reserve_bytes; };
int sd_storage_open(struct sd_storage *, const char *mountpoint, const char *device, uint64_t reserve_bytes);
int sd_storage_check(struct sd_storage *, const char *mountpoint, const char *device, uint64_t next_bytes);
/* Distinguishes low space (0) from invalid/replaced/read-only storage (-1).
 * Returns 1 only when the pinned card has reserve + next_bytes available. */
int sd_storage_available(struct sd_storage *, const char *mountpoint, const char *device, uint64_t next_bytes);
/* Explicit rolling-recording pool. On a low-space card only an existing pool
 * may be opened; caller must validate its retention marker before deletion.
 * This function never deletes anything or adopts existing flat recordings. */
int sd_storage_open_managed(struct sd_storage *, const char *, const char *, uint64_t);
/* A named folder under the mount, one or two levels deep, created if absent.
 * With managed set, a low-space card may still open an existing folder. */
int sd_storage_open_folder(struct sd_storage *,const char *,const char *,uint64_t,
                           int managed,const char *top,const char *leaf);
void sd_storage_close(struct sd_storage *);
#endif
