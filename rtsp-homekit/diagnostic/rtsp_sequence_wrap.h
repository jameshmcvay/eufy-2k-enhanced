/* Exact pushMuxer ProcessVideoData sequence comparison, startup only.
 * The input sequence is 16 bits. Native code compares last+1 as a 32-bit
 * integer, rejecting 65535->0 and subsequent deltas until an IDR arrives.
 * Keep both original branch instructions and all split/loss handling.
 */
#ifndef EUFY_RTSP_SEQUENCE_WRAP_H
#define EUFY_RTSP_SEQUENCE_WRAP_H
#include <stdint.h>
static inline int rtsp_sequence_guard(const uint32_t *first,const uint32_t *second){
 const uint32_t common[]={0x8fc20068,0x94421228,0x24430001,0x97c20054};
 for(unsigned i=0;i<4;i++)if(first[i]!=common[i]||second[i]!=common[i])return -1;
 return first[4]!=0x14620009||first[5]||second[4]!=0x10620011||second[5]?-1:0;
}
static inline void rtsp_sequence_jump(uint32_t *out,uint32_t target){
 out[0]=0x3c190000|(target>>16);out[1]=0x37390000|(target&65535);
 out[2]=0x03200008;out[3]=0;
}
static inline void rtsp_sequence_bridge(uint32_t *out,uint32_t continuation){
 out[0]=0x8fc20068; /* lw v0,0x68(fp): original context */
 out[1]=0x94421228; /* lhu v0,0x1228(v0): previous sequence */
 out[2]=0x24430001; /* addiu v1,v0,1 */
 out[3]=0x3063ffff; /* andi v1,v1,65535: modular successor */
 out[4]=0x97c20054; /* lhu v0,0x54(fp): incoming sequence */
 rtsp_sequence_jump(out+5,continuation);
}
#endif
