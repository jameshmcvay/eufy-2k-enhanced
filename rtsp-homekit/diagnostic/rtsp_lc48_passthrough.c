/* Shared high-rate encoder receiver. Applied only at exec startup, before
 * worker threads; SDP and RTP clocks change together. No extra audio encoder. */
#include <stdint.h>
#include <stddef.h>
#include "../recording/aac_transport.h"
#include "rtsp_sequence_wrap.h"
extern char *getenv(const char *);extern int strcmp(const char *,const char *);
extern int memcmp(const void *,const void *,unsigned);extern void *memcpy(void *,const void *,unsigned);
extern int readlink(const char *,char *,unsigned);extern void *mmap(void *,unsigned,int,int,int,long);
extern int mprotect(void *,unsigned,int);extern int cacheflush(void *,int,int);extern void _exit(int);
struct audio_frame {uint32_t size,type;uint64_t pts;unsigned char data[4096];};
_Static_assert(offsetof(struct audio_frame,data)==16,"native audio layout");
static int (*original)(void *,struct audio_frame *);
static int forward(void *ctx,struct audio_frame *frame){
    if(!frame||!frame->size)return 0;
    if(frame->type!=1||frame->size>1024||!aac_lc_adts_valid(frame->data,frame->size,48000))return -1;
    return original(ctx,frame);
}
__attribute__((constructor)) void rtsp_lc48_init(void){
    const char *mode=getenv("EUFY_RTSP_LC48");if(!mode||strcmp(mode,"pushMuxer"))return;
    char exe[128];int n=readlink("/proc/self/exe",exe,sizeof(exe)-1);
    if(n<0)_exit(91);
    exe[n]=0;if(strcmp(exe,"/system/bin/pushMuxer"))return;
    const uint32_t words[]={0x27bdffb8,0xafbf0044,0xafbe0040,0x03a0f021};
    uint32_t *entry=(uint32_t *)0x4173bc;
    if(memcmp(entry,words,sizeof(words))||*(uint32_t *)0x418ce8!=0x24023e80||
       *(uint32_t *)0x41dd40!=0x24023e80||*(uint32_t *)0x41ddf0!=0x2442fff9||
       *(uint32_t *)0x41de10!=0x24430007||*(uint32_t *)0x41de18!=0x2442fff9||
       *(uint32_t *)0x41de34!=0x24420009||memcmp((void *)0x42daa0,"g=%02x%02x",10)||
       rtsp_sequence_guard((const uint32_t *)0x4071f4,(const uint32_t *)0x40722c))_exit(91);
    uint32_t *trampoline=mmap(0,4096,3,0x802,-1,0);if(trampoline==(void *)-1)_exit(91);
    memcpy(trampoline,words,sizeof(words));trampoline[4]=0x3c190041;trampoline[5]=0x373973cc;
    trampoline[6]=0x03200008;trampoline[7]=0;
    rtsp_sequence_bridge(trampoline+8,0x407204);
    rtsp_sequence_bridge(trampoline+17,0x40723c);
    if(cacheflush(trampoline,104,3)||mprotect(trampoline,4096,5))_exit(91);
    original=(int (*)(void *,struct audio_frame *))trampoline;
    const uintptr_t pages[]={0x417000,0x418000,0x41d000,0x407000};
    for(unsigned i=0;i<4;i++)if(mprotect((void *)pages[i],4096,7))_exit(91);
    *(uint32_t *)0x418ce8=0x3402bb80;*(uint32_t *)0x41dd40=0x3402bb80;
    uintptr_t dest=(uintptr_t)forward;
    entry[0]=0x3c190000|(dest>>16);entry[1]=0x37390000|(dest&65535);entry[2]=0x03200008;entry[3]=0;
    rtsp_sequence_jump((uint32_t *)0x4071f4,(uint32_t)(uintptr_t)(trampoline+8));
    rtsp_sequence_jump((uint32_t *)0x40722c,(uint32_t)(uintptr_t)(trampoline+17));
    for(unsigned i=0;i<4;i++)if(cacheflush((void *)pages[i],4096,3)||mprotect((void *)pages[i],4096,5))_exit(92);
}
