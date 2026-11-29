/* Native worker entry at 0x48e25c, queue lock held.
 * Offline EUFY_OWNED_READINESS candidate enters earlier at 0x48e1f4.
 * Allocations and network sends happen outside that lock. Native session stop
 * joins this same worker; no second thread or delayed-session queue is added. */
#include "home_sender_take.h"
extern void *malloc(size_t);
extern void free(void *);
extern int usleep(unsigned);
#define W(p,o) (*(volatile uint32_t *)((uintptr_t)(p)+(o)))
#define FN(p,t) ((t)(uintptr_t)(p))
struct hso_stats {uint32_t taken,allocation_failures,retries,invalid,send_errors;};
struct hso_stats home_sender_owned_stats;
static void count(uint32_t *p){__atomic_fetch_add(p,1,__ATOMIC_RELAXED);}
static void unlock(uintptr_t q){FN(0xa479b0,int(*)(void *))((void *)(q+0x1c));}
static void lock(uintptr_t q){FN(0xa47e40,int(*)(void *))((void *)(q+0x1c));}
static uintptr_t retry(uintptr_t q){
 count(&home_sender_owned_stats.retries);
 FN(0xa482c0,int(*)(void *))((void *)(q+0x68));usleep(1000);return 0x48e560;
}
static struct hst_ring view(uintptr_t q){
 return (struct hst_ring){(void *)(uintptr_t)W(q,0),(void *)(uintptr_t)W(q,4),
  (void *)(uintptr_t)W(q,8),(void *)(uintptr_t)W(q,12),(void *)(uintptr_t)W(q,16),
  W(q,0x84),W(q,0x78),W(q,0x7c)};
}
static uint64_t u64(const unsigned char *p){return (uint64_t)hst_u32(p)|((uint64_t)hst_u32(p+4)<<32);}
static int16_t i16(const unsigned char *p){return (int16_t)((unsigned)p[0]|((unsigned)p[1]<<8));}
uintptr_t home_sender_owned_step(uintptr_t frame){
 uintptr_t q=W(frame,0x6c),client=W(frame,0x4c),root=W(frame,0x50);
 struct hst_ring ring=view(q);size_t capacity=0;
 /* Queue allocation size is fixed at 1 MiB per native client on this build. */
 if(q!=client+0x3c||root!=0xb39af0||
    (client!=root+12&&client!=root+0x2b0)||
    (uintptr_t)ring.limit-(uintptr_t)ring.base!=1048576||
    hst_size(&ring,&capacity)!=HST_PACKET){
  count(&home_sender_owned_stats.invalid);unlock(q);return 0x48e588;
 }
 unlock(q);
 unsigned char *owned=malloc(capacity);
 if(!owned){count(&home_sender_owned_stats.allocation_failures);return retry(q);}
 lock(q);
 if(!W(client,0x28)){unlock(q);free(owned);return 0x48e588;}
 ring=view(q);size_t bytes=0;int taken=hst_take(&ring,owned,capacity,&bytes);
 if(taken==HST_SPACE){unlock(q);free(owned);return retry(q);}
 if(taken<0){count(&home_sender_owned_stats.invalid);unlock(q);free(owned);return 0x48e588;}
 W(q,4)=(uint32_t)(uintptr_t)ring.wrap;W(q,12)=(uint32_t)(uintptr_t)ring.read;
 W(q,0x84)=ring.count;W(q,0x78)=ring.state;
 unlock(q);count(&home_sender_owned_stats.taken);
 unsigned char *p=owned+16;unsigned type=(unsigned)owned[4]|((unsigned)owned[5]<<8);
 unsigned length=hst_u32(p);int result=0;
#ifdef EUFY_OWNED_READINESS
 /* The native worker's session remains alive until this worker is joined.
  * Retain this private packet across readiness timeouts, never the queue lock.
  * This is an offline candidate, not selected by the firmware builder. */
 while(W(client,0x28)){
  int ready=FN(0x48b8b8,int(*)(const void *,int,int))
   (owned,(int)W(W(frame,0x74),0x368),(int)W(W(frame,0x78),0x368));
  if(ready>0)break;
  if(ready<0){count(&home_sender_owned_stats.invalid);free(owned);return 0x48e588;}
  count(&home_sender_owned_stats.retries);usleep(1000);
 }
 if(!W(client,0x28)){free(owned);return 0x48e588;}
#endif

 if(length>bytes-16-(type==0x514?22u:16u)){
  count(&home_sender_owned_stats.invalid);free(owned);return 0x48e588;
 }
 if(type==0x514){
  result=FN(0x48bd0c,int(*)(uintptr_t,uintptr_t,unsigned,unsigned,int,int,uintptr_t,uintptr_t,const void *,unsigned,uint64_t,unsigned,unsigned))
   (root,client,W(frame,0x54),W(client,0x20),i16(p+10),i16(p+12),
    W(frame,0x74),W(frame,0x7c),p+22,length,u64(p+14),hst_u32(p+4),W(frame,0x58));
 }else if(!W(client,0x24)){
  result=FN(0x48c6c8,int(*)(uintptr_t,uintptr_t,unsigned,unsigned,uintptr_t,uintptr_t,const void *,unsigned,uint64_t,unsigned))
   (root,client,W(frame,0x54),W(client,0x20),W(frame,0x78),W(frame,0x80),p+16,length,u64(p+8),W(frame,0x5c));
 }
 if(result<0)count(&home_sender_owned_stats.send_errors);
 free(owned);return taken==HST_LAST?0x48e588:0x48e560;
}
