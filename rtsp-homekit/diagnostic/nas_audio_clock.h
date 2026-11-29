#ifndef EUFY_NAS_AUDIO_CLOCK_H
#define EUFY_NAS_AUDIO_CLOCK_H
#include <stdint.h>
/* Only the known NAS callback used by the 48 kHz dispatcher supplies epoch
 * microseconds. Other native callers retain their existing clock behavior. */
static int nas_audio_timestamp(uint32_t caller,uint64_t supplied_us,uint64_t *ms){
 if(caller!=0x5bc988 || !supplied_us)return 0;
 *ms=supplied_us/1000;return 1;
}
#endif
