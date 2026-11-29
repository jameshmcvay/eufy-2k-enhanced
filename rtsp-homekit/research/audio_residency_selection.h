#ifndef EUFY_AUDIO_RESIDENCY_SELECTION_H
#define EUFY_AUDIO_RESIDENCY_SELECTION_H
#include "audio_residency.h"
extern int strcmp(const char *,const char *);
#define AR_FDK "/system/lib/libfdk-aac.so.2.0.0"
#define AR_DISPATCH "/system/streaming-v1/audio-dispatch48.so"
#define AR_NATIVE "/system/bin/home_security"
struct ar_selection {struct ar_plan plan;unsigned fdk,dispatch,native;};
/* Exact file-backed modules and the two Home enqueue/send code pages only.
 * Anonymous codec allocations, unrelated native code and stack are excluded. */
static int ar_select(struct ar_selection *s,uintptr_t begin,uintptr_t end,
                     const char *permissions,const char *path){
 unsigned *count=0;
 if(!strcmp(path,AR_FDK))count=&s->fdk;
 else if(!strcmp(path,AR_DISPATCH))count=&s->dispatch;
 else if(!strcmp(path,AR_NATIVE)){
  if(end<=0x48d000||begin>=0x48f000)return 0;
  if(begin<0x48d000)begin=0x48d000;if(end>0x48f000)end=0x48f000;
  count=&s->native;
 }else return 0;
 /* Ignore linker reservation gaps; refuse writable executable mappings. */
 if(!strcmp(permissions,"---p"))return 0;
 if(strcmp(permissions,"r--p")&&strcmp(permissions,"r-xp")&&strcmp(permissions,"rw-p"))return -1;
 if(ar_add(&s->plan,begin,end))return -1;
 *count+=(unsigned)(end-begin);return 1;
}
static int ar_selection_valid(const struct ar_selection *s){
 /* Pinned FDK has 700 KiB text/rodata plus 8 KiB writable mappings. */
 return s->fdk==708u*1024&&s->dispatch>=64u*1024&&s->dispatch<=128u*1024&&s->native==8192;
}
#endif
