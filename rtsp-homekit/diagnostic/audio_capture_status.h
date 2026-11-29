#ifndef EUFY_AUDIO_CAPTURE_STATUS_H
#define EUFY_AUDIO_CAPTURE_STATUS_H
#include <stdint.h>
/* Fixed-width metadata ABI, read individually with atomic loads. A status
 * sample is not a transaction across producer updates. */
struct ac_statistics {uint32_t installed,initialized,bootstrap_error,reads,tags,
 valid,uncertain,read_failures,collisions,epoch,last_result;};
_Static_assert(sizeof(struct ac_statistics)==44,"Capture observer status ABI");
#endif
