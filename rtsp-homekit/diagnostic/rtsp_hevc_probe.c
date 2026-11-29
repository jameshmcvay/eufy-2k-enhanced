/* Exact-vendor, startup-only HEVC adapter for pushMuxer.
 * Authentication, sessions, socket writes and audio stay with the native server.
 * The host must verify pushMuxer SHA-256 before deploying this module:
 * e0904d2f281f32011285bc010e2e4c458be98cf1989145c093de4d9139b90a92
 */
#include <stdint.h>
#include <stddef.h>
#include "capture_time_loader.h"
#include "../streaming/hevc_rtp.h"
#include "../streaming/hevc_rtsp_config.h"
#include "../recording/recording_memory.h"
extern char *getenv(const char *);extern int strcmp(const char *,const char *);
extern int readlink(const char *,char *,unsigned),mprotect(void *,unsigned,int),cacheflush(void *,int,int);
extern void _exit(int);extern void *fopen(const char *,const char *);
extern char *fgets(char *,int,void *);extern int fclose(void *),sscanf(const char *,const char *,...);
#define U32(p,n) (*(uint32_t *)((unsigned char *)(p)+(n)))
#define FN(a,t) ((t)(uintptr_t)(a))
/* The pinned uClibc implementation uses a 24-byte mutex. Reserve aligned
 * storage rather than using the build host/toolchain's different pthread ABI.
 * Initialization happens before hooks are installed, with one native thread.
 * Only parameter publication/snapshot holds this lock, never native callbacks. */
extern int pthread_mutex_init(void *,const void *);
extern int pthread_mutex_lock(void *),pthread_mutex_unlock(void *);
static union {uint64_t align;unsigned char bytes[128];} parameter_mutex;
static void parameter_lock(void){if(pthread_mutex_lock(&parameter_mutex))_exit(91);}
static void parameter_unlock(void){if(pthread_mutex_unlock(&parameter_mutex))_exit(91);}
extern int rtsp_hevc_native_put(void *,void *,void *);
static uint64_t get64(void *p,size_t at){uint64_t n;memcpy(&n,(unsigned char *)p+at,8);return n;}
static void put64(void *p,size_t at,uint64_t n){memcpy((unsigned char *)p+at,&n,8);}
/* Native queues use a parameter-set prefix as their random-access hint, as
 * stock does for SPS. The packetizer independently requires an actual IDR.
 * Calls originate from the native video buffer (>=6 accessible bytes). */
int rtsp_hevc_key(const unsigned char *p){
 if(!p||p[0]||p[1])return 0;
 unsigned skip=p[2]==1?3:(!p[2]&&p[3]==1?4:0);
 if(!skip||(p[skip]&129)||p[skip+1]!=1)return 0;
 unsigned type=(p[skip]>>1)&63;return type==32||type==19||type==20;
}
int rtsp_hevc_parameters(void *writer,const void *data,int bytes){
 if(!writer||bytes<=0)return -1;
 unsigned char packed[256]={0};char sdp[256];
 int n=hevc_rtsp_parameters(packed,sizeof(packed),data,(size_t)bytes);
 if(n<=0)return n;
 if(hevc_rtsp_sdp(sdp,sizeof(sdp),packed,(size_t)n)<0)return -1;
 parameter_lock();
 memcpy((unsigned char *)writer+0x14,packed,sizeof(packed));U32(writer,0x114)=(uint32_t)n;
 parameter_unlock();
 return 1;
}
int rtsp_hevc_description(const unsigned char *packed,char *output){
 if(!packed||!output)return -1;
 unsigned char snapshot[256];
 parameter_lock();memcpy(snapshot,packed,sizeof(snapshot));parameter_unlock();
 packed=snapshot;
 size_t at=0;
 for(unsigned i=0;i<3;i++){
  if(at>252)goto bad;
  uint32_t n;memcpy(&n,packed+at,4);at+=4;
  if(n>256-at)goto bad;
  at+=n;
 }
 if(hevc_rtsp_sdp(output,256,packed,at)>=0)return 0;
bad:output[0]=0;return -1;
}
/* Native ingress only parses headers while its initial cache is empty.
 * Refresh complete parameter sets even after recovery has cleared. P-frames
 * pay only this bounded prefix check; malformed/incomplete sets keep the last
 * valid cache. Queue admission, recovery and return values stay native. */
int rtsp_hevc_put(void *writer,void *header,void *info){
 if(writer&&info&&U32(writer,0)){
  uint32_t bytes;memcpy(&bytes,info,4);
  if(bytes>=6&&bytes<=307200){
   const unsigned char *p=(const unsigned char *)info+0x16;
   unsigned pre=(!p[0]&&!p[1])?(p[2]==1?3:(!p[2]&&p[3]==1?4:0)):0;
   if(pre&&p[pre]==0x40&&p[pre+1]==1)
    (void)rtsp_hevc_parameters(writer,p,(int)bytes);
  }
 }
 return rtsp_hevc_native_put(writer,header,info);
}
struct emit_context {void *session,*writer;uint64_t pts;unsigned initialized;};
static int send_packet(void *opaque,const void *data,size_t size,uint32_t timestamp,int last){
 struct emit_context *c=opaque;
 if(!c->initialized){
  if(!U32(c->writer,0x4c2a8)){put64(c->writer,0x4c290,c->pts);U32(c->writer,0x4c2a8)=1;}
  uint64_t first=get64(c->writer,0x4c290);
  if(first&&!get64(c->writer,0x4c2a0))put64(c->writer,0x4c2a0,first);
  c->initialized=1;
 }
 unsigned remaining=last?1:2;
 uint32_t network=((timestamp&255)<<24)|((timestamp&65280)<<8)|((timestamp>>8)&65280)|(timestamp>>24);
 return FN(0x41cad8,int(*)(void *,void *,const void *,int,uint32_t,unsigned *))
  (c->session,c->writer,data,(int)size,network,&remaining);
}
int rtsp_hevc_video(void *session,void *writer,const void *data,int bytes,int64_t pts){
 if(!session||!writer||!data||bytes<=0||bytes>307200||pts<0)return -1;
 void *track=(void *)(uintptr_t)U32(session,0x8cc);
 if(!track||U32(writer,0xc9c)!=1||U32(writer,0xca0)!=90000)return -1;
 struct hevc_rtp_session state={!(U32(track,4)||U32(writer,0x10))};
 struct emit_context context={session,writer,(uint64_t)pts,0};unsigned char scratch[1200];
 /* Native input uses milliseconds. Keep the native low-word wrap behavior. */
 int r=hevc_rtp_access_unit(&state,data,(size_t)bytes,(uint32_t)pts*90u,
  sizeof(scratch),scratch,sizeof(scratch),send_packet,&context);
 if(r==-2)return -1; /* Native sender closes the session: do not dereference it. */
 if(r){
  U32(track,4)=1;
  /* A joining reader needs its own first IDR. Do not turn that per-reader
   * wait into a shared queue loss: established readers can still decode the
   * current delta. Preserve an already-set native queue recovery flag. */
  if(r==1){FN(0x403170,int(*)(void *))((void *)(uintptr_t)U32(writer,0xd20));return 0;}
  U32(writer,0x10)=1;
  return -1;
 }
 U32(track,4)=0;U32(writer,0x10)=0;return 0;
}
static int exclusive(void *unused){
 (void)unused;void *f=fopen("/proc/self/status","r");if(!f)return 0;
 char line[128];int ok=0;while(fgets(line,sizeof(line),f)){unsigned n;if(sscanf(line,"Threads: %u",&n)==1)ok=n==1;}
 fclose(f);return ok;
}
static int rd(void*x,uint32_t a,uint32_t*v){(void)x;*v=*(uint32_t *)(uintptr_t)a;return 0;}
static int wr(void*x,uint32_t a,uint32_t v){(void)x;*(uint32_t *)(uintptr_t)a=v;return 0;}
static int prot(void*x,uint32_t a,int p){(void)x;return mprotect((void *)(uintptr_t)a,4096,p);}
static int flush(void*x,uint32_t a,unsigned n){(void)x;return cacheflush((void *)(uintptr_t)a,(int)n,3);}
__attribute__((constructor)) void rtsp_hevc_init(void){
 const char *mode=getenv("EUFY_RTSP_HEVC");if(!mode||(strcmp(mode,"probe")&&strcmp(mode,"h265")))return;
 char exe[128];int n=readlink("/proc/self/exe",exe,sizeof(exe)-1);
 if(n<0||n>=(int)sizeof(exe)-1)_exit(91);exe[n]=0;
 if(strcmp(exe,"/system/bin/pushMuxer"))return;
 const char *audio=getenv("EUFY_RTSP_LC48");if(!audio||strcmp(audio,"pushMuxer"))_exit(91);
 extern void rtsp_lc48_init(void);rtsp_lc48_init();
 static const uint32_t key[]={0x27bdffc8,0xafbf0034,0xafbe0030,0x03a0f021};
 static const uint32_t params[]={0x27bdffa0,0xafbf005c,0xafbe0058,0x03a0f021};
 static const uint32_t desc[]={0x27bdffc0,0xafbf003c,0xafbe0038,0x03a0f021};
 static const uint32_t video[]={0x27bdfb80,0xafbf047c,0xafbe0478,0xafb30474};
 static const uint32_t put[]={0x27bdffa0,0xafbf005c,0xafbe0058,0x03a0f021};
 const struct capture_guard guards[]={{0x4122b0,4,key},{0x41d684,4,params},{0x418a54,4,desc},{0x41cfa0,4,video},{0x41e120,4,put}};
 const struct capture_hook hooks[]={
  {0x4122b0,{0x27bdffc8,0xafbf0034,0xafbe0030,0x03a0f021},(uint32_t)(uintptr_t)rtsp_hevc_key},
  {0x41d684,{0x27bdffa0,0xafbf005c,0xafbe0058,0x03a0f021},(uint32_t)(uintptr_t)rtsp_hevc_parameters},
  {0x418a54,{0x27bdffc0,0xafbf003c,0xafbe0038,0x03a0f021},(uint32_t)(uintptr_t)rtsp_hevc_description},
  {0x41cfa0,{0x27bdfb80,0xafbf047c,0xafbe0478,0xafb30474},(uint32_t)(uintptr_t)rtsp_hevc_video},
  {0x41e120,{0x27bdffa0,0xafbf005c,0xafbe0058,0x03a0f021},(uint32_t)(uintptr_t)rtsp_hevc_put}};
 const struct capture_ops ops={exclusive,rd,wr,prot,flush,0};
 if(!exclusive(0)||pthread_mutex_init(&parameter_mutex,0))_exit(91);
 if(capture_install_transfer(&ops,guards,5,hooks,5,0)!=CAPTURE_APPLIED)_exit(91);
 const char *check=getenv("EUFY_RTSP_HEVC_CHECK");
 if(check){if(strcmp(check,"1"))_exit(91);_exit(0);}
}
