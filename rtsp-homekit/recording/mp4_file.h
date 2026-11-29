/* Filesystem adapter for a recorder-owned directory; no retention/deletion.
 * The caller must verify that dirfd belongs to the mounted SD filesystem.
 * Never pass /media/mmcblk0p1's underlying flash directory when unmounted.
 */
#ifndef EUFY_MP4_FILE_H
#define EUFY_MP4_FILE_H
#include <stddef.h>
#include <stdint.h>
struct mp4_file { int fd, dirfd, failed; char name[96]; };
/* New files only. id must be a unique, printable ASCII identifier, <=64 bytes.
 * Creates id.mp4 exclusively. The active file remains visible while recording.
 * Original-writer fragments need no finalization. The opt-in timed writer also
 * finalizes duration metadata; complete_prefix only locates complete fragment
 * pairs and does not repair timing metadata or qualify player sample delivery.
 * This works without hard links/rename on FAT/exFAT.
 */
int mp4_file_open(struct mp4_file *, int dirfd, const char *id);
/* Timed sink only: call on the new EMPTY file before writing its header/media.
 * Creates and syncs .unfinished-<filename>; no old files/markers are adopted.
 * The pinned directory and source entry are durable before media is admitted.
 * On any failure retain both entries for inspection/recovery. */
int mp4_file_track(struct mp4_file *);
int mp4_file_write(void *, const void *, size_t);
int mp4_file_write_pair(void *, const void *, size_t, const void *, size_t);
/* Bounded update of existing initialization metadata, preserving append offset.
 * All bytes must already exist within the first 4096 bytes. Not used by the
 * normal recorder until timed-writer/recovery integration is qualified. */
int mp4_file_write_at(void *, uint64_t, const void *, size_t);
int mp4_file_sync(struct mp4_file *);
int mp4_file_finish(struct mp4_file *);
/* Final timed metadata must already be supplied. Sync and close media before
 * removing its marker, then sync the directory. Failure never claims a clean
 * close. Existing markers on other recordings are untouched. */
int mp4_file_finish_tracked(struct mp4_file *);
void mp4_file_close(struct mp4_file *);
/* Read-only inspection of OUR generated file layout. Returns the end of the
 * last complete fragment pair, 0 if none, -1 if an invalid layout is found.
 * Truncated final headers/payloads are allowed; this does not repair/truncate.
 */
int64_t mp4_file_complete_prefix(int fd);
#endif
