#ifndef EUFY_RECORDER_SINK_H
#define EUFY_RECORDER_SINK_H
#include "sd_storage.h"
#include "mp4_file.h"
#include "plain_mp4.h"
struct recorder_sink {
 struct sd_storage storage;struct mp4_file file;
 const char *mountpoint,*device;
 char prefix[48];uint64_t sequence,bytes,checkpoints,last_sync_ms;
 unsigned active,failed,retention,storage_failed;
 /* Timestamp names in a vendor folder. Older pools are reclaimed before it:
  * the earlier rolling pool, then the folder of the mode not running. */
 unsigned stamped,older_pools;int older[2];
 /* Seconds between a clip's first frame and the moment it is opened, and
  * the time used for the last name: names never go backwards in one run. */
 unsigned backdate_s;int64_t last_name;
 uint64_t reclaimed;
 /* This sole pool owner left a new incomplete clip. Recovery uses the
  * generation to avoid periodically rescanning an already checked directory. */
 uint64_t recovery_generation;
 struct mp4_timing timing;
 struct mp4_writer *timed_writer;
 int lockfd;
};
/* Worker-thread only. Paths must outlive the sink. Prefix is a unique recording
 * run identity, normally boot UUID. Existing filenames are never overwritten.
 * No deletion, format conversion of old files, retention or native SD changes.
 */
int rs_init(struct recorder_sink *,const char *mountpoint,const char *device,
            const char *prefix,uint64_t reserve_bytes);
/* Explicit oldest-first retention in eufy-mp4/rolling-v1 only. Existing flat
 * recordings are excluded. The caller must opt in; rs_init remains append-only. */
int rs_init_managed(struct recorder_sink *,const char *,const char *,uint64_t);
/* Clips named YYYYMMDDHHMMSS.mp4 by local start time in top[/leaf] under the
 * mount, beside whatever else is there. With retention, the oldest clips of
 * the earlier eufy-mp4/rolling-v1 pool go first, then those of the other
 * vendor folder (video/continue or Camera00), then this folder's own. */
int rs_init_folder(struct recorder_sink *,const char *,const char *,uint64_t,
                   const char *top,const char *leaf,int retention);
/* Local time for clip names: keeps TZ if set, else reads a POSIX rule from path. */
void rs_time_zone(const char *path);
/* Direct callbacks for rw_init. init must succeed first. */
int rs_open(void *,struct mp4_writer *,const struct mp4_config *);
/* HEVC variant with identical storage/rotation/failure semantics. Configuration
 * is consumed synchronously; caller must provide the same encoder epoch for
 * each segment. Use a worker open callback to supply its immutable hvcC. */
int rs_open_hevc(void *,struct mp4_writer *,const struct mp4_config *,const void *,size_t);
/* Opt-in timed output; writer must outlive rs_close. NULL hvcC selects AVC.
 * rs_close finalizes metadata before syncing/closing, never on a failed file.
 * recording_process defaults to the original callbacks. */
int rs_open_timed(void *,struct mp4_writer *,const struct mp4_config *,
 const void *hvcc,size_t,const uint64_t first[2],unsigned preroll);
int rs_close(void *,int failed);
void rs_destroy(struct recorder_sink *);
#endif
