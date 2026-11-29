#ifndef EUFY_RETENTION_H
#define EUFY_RETENTION_H
#include <stdint.h>
/* Worker-only managed directory. Existing flat/native recordings are never
 * adopted. Only segment-<16 lowercase hex>.mp4 in a marked pool are eligible. */
int retention_prepare(int directory_fd);
/* For a folder shared with files this recorder did not write. Marks it
 * without requiring it to be empty. Only YYYYMMDDHHMMSS.mp4 and segment
 * names are ever eligible, so other files there are never deleted. */
int retention_prepare_shared(int directory_fd);
int retention_next(int directory_fd,uint64_t *sequence);
/* The callback must revalidate the pinned mount/device and report 1=enough,
 * 0=low space, -1=I/O or identity failure. At most 32 files per call; caller may
 * retry a bounded number of batches. Current/open segment must be excluded. */
int retention_reclaim(int directory_fd,const char *active_name,
                      int (*space)(void *),void *context,unsigned *removed);
#endif
