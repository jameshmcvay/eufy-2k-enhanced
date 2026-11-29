#ifndef EUFY_AUDIO_RESIDENCY_START_H
#define EUFY_AUDIO_RESIDENCY_START_H
#include <stdint.h>
struct ar_status {uint32_t version,attempted,requested_bytes,locked_bytes,regions;int32_t result;};
/* Existing executable and native patch guards run before this caller. The
 * handle deliberately stays loaded: its mappings/state live until exit. */
static int audio_residency_start(void){
 void *module=dlopen("/system/streaming-v1/audio-residency.so",2);
 int (*install)(void)=module?(int(*)(void))dlsym(module,"eufy_audio_residency_install"):0;
 const struct ar_status *(*query)(void)=module?(const struct ar_status *(*)(void))dlsym(module,"eufy_audio_residency_status"):0;
 if(!install||!query||install())return -1;
 const struct ar_status *s=query();
 return !s||s->version!=1||s->attempted!=1||s->result||
        s->requested_bytes<780u*1024||s->requested_bytes>1024u*1024||
        s->locked_bytes!=s->requested_bytes||s->regions<4||s->regions>16?-1:0;
}
#endif
