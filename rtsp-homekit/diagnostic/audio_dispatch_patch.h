#ifndef EUFY_AUDIO_DISPATCH_PATCH_H
#define EUFY_AUDIO_DISPATCH_PATCH_H
#include <stdint.h>
static const uint32_t audio_dispatch_expected_words[]={
 0x8fc30078,0x000317c3,0x00021782,0x00621821,0x30630003,0x00621023,0x00401821,0x24020001
};
static void audio_dispatch_hook_words(uint32_t p[8],uintptr_t target){
 p[0]=0x27c40060;p[1]=0x8fc5003c;p[2]=0x3c190000|(uint32_t)(target>>16);p[3]=0x37390000|(target&65535);
 p[4]=0x0320f809;p[5]=0;p[6]=0x08185ef0;p[7]=0;
}
/* Accept the complete stock set or complete launcher-prepared set only. */
static inline int audio_transport_state(const uint32_t actual[5],const uint32_t before[5],const uint32_t after[5]){
 unsigned stock=1,prepared=1;
 for(unsigned i=0;i<5;i++){stock&=actual[i]==before[i];prepared&=actual[i]==after[i];}
 return stock?0:prepared?1:-1;
}
/* Match native AAC output gating at 0x617920/0x617934. Raw detector callbacks
 * are independent of this encoded-output gate. */
static inline int audio_encoded_enabled(uint32_t busy,uint32_t enabled){return busy==0&&enabled==1;}
#endif
