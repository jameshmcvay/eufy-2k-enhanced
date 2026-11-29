#ifndef EUFY_RECORDING_DRAIN_H
#define EUFY_RECORDING_DRAIN_H
#include "recording_ipc.h"
/* Worker-only discard while storage is unavailable. Producers keep their
 * queues and clocks; this never resets producer cursors or publishes done.
 * Bounded to one queue-capacity pass per track, including loss recovery.
 * Discard count covers consumed media packets, not unknown overflow losses.
 * Buffers must accommodate the largest packet on their track. */
int recording_drain(struct recording_view *,void *,size_t,void *,size_t,uint64_t *discarded);
#endif
