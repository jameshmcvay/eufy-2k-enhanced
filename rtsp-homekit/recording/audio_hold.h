#ifndef EUFY_AUDIO_HOLD_H
#define EUFY_AUDIO_HOLD_H
#include <stdint.h>
/* Single audio-thread owner. Encoded LC48 only; no PCM, allocation or I/O.
 * 192 packets hold 4.096 seconds at 48k/1024, including codec startup margin.
 * Callers must drain or explicitly discard before starting another epoch.
 * This queue does not publish watermarks or claim clock decisions are valid. */
#define AH_CAPACITY 192u
#define AH_PACKET_BYTES 1024u
struct ah_packet {
 uint64_t coded_index;
 uint32_t epoch, capture_index, delay, bytes;
 unsigned char data[AH_PACKET_BYTES];
};
struct audio_hold {
 struct ah_packet packets[AH_CAPACITY];
 uint64_t last_index;
 uint32_t head,count,epoch,delay;
 unsigned initialized,have_index,ending;
};
enum {AH_OK=1,AH_EMPTY=0,AH_INVALID=-1,AH_FULL=-2,AH_BUSY=-3};
void ah_init(struct audio_hold *);
/* Epoch must strictly increase. Pending packets prevent transition. */
int ah_begin(struct audio_hold *,uint32_t epoch,uint32_t codec_delay);
/* FULL/INVALID preserve all retained data. No implicit overwrite. Capture
 * index covers the first non-priming input sample represented by this packet.
 * An initial late join is allowed; subsequent coded indices are contiguous. */
int ah_push(struct audio_hold *,const void *,uint32_t bytes,uint64_t coded_index);
const struct ah_packet *ah_front(const struct audio_hold *);
int ah_pop(struct audio_hold *);
/* End stops admission; retained packets still need explicit tail policy. */
int ah_end(struct audio_hold *);
/* Explicit loss policy for abort/mute: returns number discarded, ends epoch. */
uint32_t ah_discard(struct audio_hold *);
#endif
