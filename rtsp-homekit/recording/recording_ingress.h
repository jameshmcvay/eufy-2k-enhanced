#ifndef EUFY_RECORDING_INGRESS_H
#define EUFY_RECORDING_INGRESS_H
#include "recording_capture.h"
/* Shared-view wrapper for two independent native producer threads. Audio owns
 * clock fields; video owns capture. Initialization precedes both callbacks. */
struct recording_ingress {
 struct recording_view view;
 struct recording_capture capture;
 int64_t audio_origin_us;
 uint64_t input_index,muted_frontier;
 unsigned clock_valid,had_clock,muted_valid;
 uint32_t discontinuities;
};
int rg_init(struct recording_ingress *,void *mapping,size_t,void *video_a,void *video_b,size_t);
int rg_video(struct recording_ingress *,const void *,size_t,uint64_t timestamp);
/* Before af_process: current input chunk's measured start and its first sample
 * index within this codec epoch. First index is zero; each chunk adds 960.
 * A >100 ms clock jump or a codec restart announces a gap to the recorder.
 * Native HomeKit/RTSP sinks and encoder state are not modified by this layer. */
int rg_audio_clock(struct recording_ingress *,uint64_t measured_us,uint64_t input_index);
int rg_audio_packet(struct recording_ingress *,const void *,uint32_t,uint64_t coded_index,unsigned delay_samples);
/* During encoded mute: conservative frontier allowing a codec delay <=200 ms.
 * A new codec epoch is required when audio resumes. */
int rg_audio_muted(struct recording_ingress *,uint64_t measured_us);
#endif
