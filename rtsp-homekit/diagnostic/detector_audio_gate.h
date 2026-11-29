#ifndef EUFY_DETECTOR_AUDIO_GATE_H
#define EUFY_DETECTOR_AUDIO_GATE_H
#include <stdint.h>
/* Exact native sound/cry worker gates, audited separately from motion.
 * A registered callback alone does not mean a detector is enabled. Unknown
 * flags or a changing snapshot retain the original callback path. Packed
 * native contexts need an unaligned-safe reader. No native state is written.
 */
static const uint32_t detector_audio_expected_words[4]={
 0x27bdff98,0xafbf0064,0xafbe0060,0x03a0f021
};
static int detector_audio_idle(uint32_t (*read_word)(uintptr_t)){
 uint32_t ctx=read_word(0x1179fe0);
 if(ctx<0x10000||ctx>0x7fffefc8)return 0;
 uint32_t common=read_word(ctx+0x34),cry=read_word(ctx+4),sound=read_word(ctx+8);
 if(common>1||cry>1||sound>1||read_word(0x1179fe0)!=ctx||
    read_word(ctx+0x34)!=common||read_word(ctx+4)!=cry||read_word(ctx+8)!=sound)return 0;
 return !common||(!cry&&!sound);
}
#endif
