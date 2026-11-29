#ifndef EUFY_AUDIO_FANOUT_H
#define EUFY_AUDIO_FANOUT_H
#include <stdint.h>
#include "aacenc_lib.h"
#include "audio_downsample.h"
enum af_codec { AF_LC48=0, AF_ELD24=1, AF_ELD16=2 };
struct af_packet {
    enum af_codec codec;
    const unsigned char *data; /* valid only during emit */
    unsigned bytes, rate, samples, codec_delay_samples, filter_delay_48_samples;
    uint64_t coded_sample_index; /* per-codec timeline, reset on reinitialization */
};
typedef int (*af_emit)(void *, const struct af_packet *);
struct af_api {
    __typeof__(aacEncOpen) *open;
    __typeof__(aacEncClose) *close;
    __typeof__(aacEncoder_SetParam) *set;
    __typeof__(aacEncEncode) *encode;
    __typeof__(aacEncInfo) *info;
};
struct audio_fanout {
    const struct af_api *api;
    HANDLE_AACENCODER encoder[3];
    unsigned char asc[3][64];
    unsigned asc_size[3], delay[3];
    struct audio_downsample filter, filter16;
    INT_PCM pending16[800];
    unsigned pending16_count;
    INT_PCM pending[1984];
    unsigned pending_count, failed, live_active;
    uint64_t input_samples;
    uint64_t output_samples[3];
    unsigned char output[4096];
};
/* Zero-initialize before first init; close before reinitializing. One owner
 * thread. Fixed 48kHz/mono/s16 capture blocks: 960 samples /20ms. Both encoders
 * can run independently of viewer count, or ELD can follow live demand.
 * Allocations happen in FDK initialization and on ELD resumption.
 * LC is 48kHz/128kbps/1024 samples; ELD is 16 or 24kHz/64kbps/480 samples. Raw AAC
 * payloads require their returned ASC and correct transport clocks.
 */
int af_init(struct audio_fanout *);
/* Explicit codec binding; api must outlive the encoder. */
int af_init_with_api(struct audio_fanout *, const struct af_api *);
void af_close(struct audio_fanout *);
/* Input must not alias the state. No file/network I/O. Emit must copy/enqueue
 * synchronously without blocking. Failure latches: close/reinitialize and mark
 * a discontinuity; never silently continue after partial delivery. Caller must
 * detect capture discontinuities and map codec/filter delay to the A/V clock.
 */
int af_process(struct audio_fanout *, const INT_PCM pcm[960], af_emit, void *);
/* Pausing ELD leaves LC byte-for-byte continuous. Resuming resets only ELD and
 * its filter, anchoring its sample index to the uninterrupted capture epoch. */
int af_process_demand(struct audio_fanout *, const INT_PCM pcm[960], unsigned live,
                      af_emit, void *);
/* rates bit 0: ELD24, bit 1: ELD16. Independent demand and capture epochs. */
int af_process_rates(struct audio_fanout *, const INT_PCM pcm[960], unsigned rates,
                     af_emit, void *);
#endif
