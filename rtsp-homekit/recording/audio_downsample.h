#ifndef EUFY_AUDIO_DOWNSAMPLE_H
#define EUFY_AUDIO_DOWNSAMPLE_H
#include <stdint.h>
#include <stddef.h>
/* Streaming 2:1 rate conversion, mono signed 16-bit, low-pass before decimation.
 * Intended high-quality branch: 48 kHz capture -> 24 kHz HomeKit live.
 * The same coefficients also support 32 -> 16 kHz for compatibility tests.
 * No allocation, floating point, I/O or platform dependencies. Caller owns state.
 * Delay: 47 input samples (979.167 us at 48 kHz; 1468.75 us at 32 kHz). Outputs correspond to input indices
 * 1,3,5,... minus that delay; compensate the timestamp at integration time.
 * Reset on discontinuity. Preserve state across ordinary packet boundaries.
 */
#define AUDIO_DOWNSAMPLE_TAPS 95
struct audio_downsample {
    int16_t history[AUDIO_DOWNSAMPLE_TAPS];
    unsigned position, phase;
};
void audio_downsample_reset(struct audio_downsample *);
/* Returns output sample count; -1 for invalid arguments/capacity (no mutation).
 * Input and output must be non-overlapping buffers; count <= 4096 per call.
 */
int audio_downsample_process(struct audio_downsample *, const int16_t *, size_t,
                             int16_t *, size_t);
/* Separate state for the 48->16 kHz legacy analysis branch. Delay: 47 input samples. */
int audio_downsample16_process(struct audio_downsample *,const int16_t *,size_t,int16_t *,size_t);
#endif
