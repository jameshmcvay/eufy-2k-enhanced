#ifndef EUFY_HOMEKIT_SOURCE_TAP_H
#define EUFY_HOMEKIT_SOURCE_TAP_H
#include <stdint.h>
/* Resident fan-out from the existing channel-zero video and AudioIN producers.
 * Callbacks must copy into bounded queues: no allocation, waits or socket IO.
 * Timestamps are the native capture clock, NOT assumed to be CLOCK_MONOTONIC.
 * Exactly one producer thread per track. PCM is borrowed for this call only. */
struct hkst_ops {
 void *context;
 void (*video)(void *,const void *,uint32_t,uint64_t);
 void (*audio)(void *,const int16_t *,uint32_t,uint64_t,uint32_t,uint32_t);
};
/* One supervisor owns bind/stop/retire. Zero success, -1 invalid/busy.
 * Stop closes admission immediately. Retire returns busy until callbacks have
 * returned; only then may the consumer context/code be released. This module
 * and its native entry wrappers stay resident for the entire process. */
int hkst_bind(const struct hkst_ops *);
void hkst_stop(void);
int hkst_retire(void);
int hkst_active(void);
void hkst_video(const void *,uint32_t,uint64_t);
/* sequence, capture timestamp, timestamp-valid, microphone-enabled. Muted or
 * invalid-clock frames carry NULL PCM, so consumers can close/reset their path. */
void hkst_audio(const int16_t *,uint32_t,uint64_t,uint32_t,uint32_t);
#endif
