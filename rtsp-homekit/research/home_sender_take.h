/* Private prototype: take an owned packet before releasing the native Home
 * queue lock. Caller holds the queue mutex and supplies bounded scratch space.
 * This is not installed by any firmware profile. Native ABI adapter pending. */
#ifndef EUFY_HOME_SENDER_TAKE_H
#define EUFY_HOME_SENDER_TAKE_H
#include <stdint.h>
#include <stddef.h>
#ifdef __mips__
extern void *memcpy(void *,const void *,size_t);
extern void *memset(void *,int,size_t);
#else
#include <string.h>
#endif
struct hst_ring {
 unsigned char *base,*wrap,*limit,*read,*write;
 uint32_t count,state,closed;
};
enum {HST_INVALID=-1,HST_SPACE=-2,HST_PACKET=1,HST_LAST=2};
static inline uint32_t hst_u32(const unsigned char *p){
 return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static inline int hst_size(const struct hst_ring *q,size_t *bytes){
 if(!q||!bytes||!q->count)return HST_INVALID;
 uintptr_t base=(uintptr_t)q->base,wrap=(uintptr_t)q->wrap,limit=(uintptr_t)q->limit;
 uintptr_t read=(uintptr_t)q->read,write=(uintptr_t)q->write;
 if(!base||base>=limit||wrap<base||wrap>limit||read<base||read>=wrap||
    write<base||write>limit||wrap-read<16)return HST_INVALID;
 if(hst_u32(q->read)!=0x48595a58u)return HST_INVALID;
 unsigned type=(unsigned)q->read[4]|((unsigned)q->read[5]<<8);
 if(type!=0x514&&type!=0x515)return HST_INVALID;
 uint32_t payload=hst_u32(q->read+6);
 if(payload<(type==0x514?22u:16u)||payload>wrap-read-16)return HST_INVALID;
  *bytes=(size_t)payload+16;return HST_PACKET;
}
static inline int hst_take(struct hst_ring *q,void *owned,size_t capacity,size_t *bytes){
 size_t total=0;if(!owned||!bytes||hst_size(q,&total)!=HST_PACKET)return HST_INVALID;
 uintptr_t base=(uintptr_t)q->base,limit=(uintptr_t)q->limit,dst=(uintptr_t)owned;
 if(capacity<total)return HST_SPACE;
 if(dst>UINTPTR_MAX-total||(dst<limit&&dst+total>base))return HST_INVALID;
 /* No shared mutation until the entire original packet is privately owned. */
 memcpy(owned,q->read,total);
 memset(q->read,0,4);
 q->count--;q->read+=total;
 if(q->read==q->wrap){q->read=q->base;q->wrap=q->limit;}
 *bytes=total;
 if(q->read==q->write){
  if(q->closed)return HST_LAST;
  q->state=4;
 }
 return HST_PACKET;
}
#endif
