#ifndef EUFY_AAC_PROVENANCE_H
#define EUFY_AAC_PROVENANCE_H
#include "frame_queue.h"
/* IPC v9 AAC packets optionally prepend two big-endian u32 values: encoder
 * epoch and coded-packet ordinal. A separate first flag prevents reuse after
 * producer replacement even if its local epoch numbering starts over.
 * No metadata bytes are written into an MP4 or sent to RTSP.
 */
#define AQ_AAC_BYTES 1024u
#define AQ_PREFIX_BYTES 8u
#define AQ_PACKET_BYTES (AQ_AAC_BYTES+AQ_PREFIX_BYTES)
struct aac_provenance {uint32_t epoch,index;unsigned first,valid;};
static inline uint32_t aq_u32(const unsigned char *p){
 return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];
}
static inline void aq_put32(unsigned char *p,uint32_t value){
 for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(value>>(24-8*i));
}
/* 0 untagged, 1 tagged, -1 malformed. Untagged audio never proves adjacency. */
static inline int aq_decode(unsigned flags,const void *data,size_t size,struct aac_provenance *out){
 if(!out)return -1;
 *out=(struct aac_provenance){0};
 if(flags<=FQ_KEYFRAME)return 0;
 if((flags!=(FQ_KEYFRAME|FQ_AAC_PROVENANCE)&&
     flags!=(FQ_KEYFRAME|FQ_AAC_PROVENANCE|FQ_AAC_FIRST))||
    !data||size<=AQ_PREFIX_BYTES||size>AQ_PACKET_BYTES)return -1;
 const unsigned char *p=data;uint32_t epoch=aq_u32(p);
 if(!epoch)return -1;
 *out=(struct aac_provenance){epoch,aq_u32(p+4),!!(flags&FQ_AAC_FIRST),1};return 1;
}
static inline int aq_precedes(const struct aac_provenance *before,const struct aac_provenance *after){
 return before&&after&&before->valid==1&&after->valid==1&&!after->first&&
        before->epoch==after->epoch&&before->epoch&&before->index!=UINT32_MAX&&
        after->index==before->index+1;
}
#endif
