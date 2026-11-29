/* RAM-only HEVC recording trial. Invoked by the exact audio constructor after
 * plain-SD admission. Preserve native GetStream/callback/release bookkeeping. */
#include <stdint.h>
#include <stddef.h>
/* Four production sites, one optional geometry site and one GOP site. */
#define CAPTURE_MAX_HOOKS 6
#include "capture_time_loader.h"
extern int mprotect(void *,unsigned,int),cacheflush(void *,int,int);
extern void *fopen(const char *,const char *);extern char *fgets(char *,int,void *);
extern int fclose(void *),sscanf(const char *,const char *,...);
extern char *getenv(const char *);extern int strcmp(const char *,const char *);
extern void hevc_select_bridge(void),hevc_jpeg_bridge(void);
extern void hevc_gop25_select_bridge(void),hevc_gop25_normalize_bridge(void);
#ifdef HEVC_720P_TRIAL
extern void hevc_720p_bridge(void);
#endif
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FN(a,t) ((t)(uintptr_t)(a))
#ifdef HEVC_RTSP_PROBE
#include "../streaming/hevc_rtp.h"
extern void hevc_nas_key_bridge(void),hevc_nas_check_bridge(void);
int hevc_nas_key(const void *data,int size){
 int key=0;if(size<=0||size>307200||hevc_access_unit_info(data,(size_t)size,&key))return 0;
 return key;
}
int hevc_nas_check(const void *data,int size){
 int key;if(size<=0||size>307200)return -1;
 return hevc_access_unit_info(data,(size_t)size,&key);
}
#endif
static unsigned jpeg_warmups,jpeg_timeouts;
int hevc_jpeg_warmup(int channel,void *stream,int block){
 if(channel==(int)WORD(0xb36ca4)&&WORD(0xb36d08)==1){
  __atomic_fetch_add(&jpeg_warmups,1,__ATOMIC_RELAXED);
  if(FN(0x83b4ec,int(*)(int,int))(channel,100)){
   __atomic_fetch_add(&jpeg_timeouts,1,__ATOMIC_RELAXED);return -1;
  }
  block=0;
 }
 return FN(0x83b330,int(*)(int,void*,int))(channel,stream,block);
}
static int exclusive(void *x){
 (void)x;void *f=fopen("/proc/self/status","r");if(!f)return 0;
 char b[256];int ok=0;while(fgets(b,sizeof(b),f)){unsigned n;if(sscanf(b,"Threads: %u",&n)==1)ok=n==1;}fclose(f);return ok;
}
static int rd(void*x,uint32_t a,uint32_t*v){(void)x;*v=WORD(a);return 0;}
static int wr(void*x,uint32_t a,uint32_t v){(void)x;WORD(a)=v;return 0;}
static int prot(void*x,uint32_t a,int p){(void)x;return mprotect((void*)(uintptr_t)a,4096,p);}
static int flush(void*x,uint32_t a,unsigned n){(void)x;return cacheflush((void*)(uintptr_t)a,n,3);}

int hevc_recording_init(void){
 const char *gop=getenv("EUFY_HEVC_GOP");
 if(gop&&strcmp(gop,"25-v1"))return -1;
 /* Guard the argument construction consumed by the optional bridge, as well
  * as its entry site. Never select it against an unreviewed native layout. */
 if(gop&&(WORD(0x60a59c)!=0x8fc50090||WORD(0x60a5b8)!=0xafa5001c||
          WORD(0x60a5bc)!=0x8fc50058||WORD(0x60a5c0)!=0xafa50020||
          WORD(0x60a5e0)!=0x0c20e580||
          WORD(0x881690)!=0x26110004||WORD(0x8816ac)!=0x26120008||
          WORD(0x8818e4)!=0x02402021||WORD(0x8818ec)!=0x260500b0||
          WORD(0x882b14)!=0x24840008))return -1;
 static const uint32_t start[]={0x8fc20040,0x8c430018,0x3c0200b3,0x8fc40044};
 static const uint32_t jpeg[]={0x8fc4007c,0x00402821,0x24060001,0x0c20eccc};
#ifdef HEVC_RTSP_PROBE
 static const uint32_t key[]={0x8fc40060,0x0c170292,0x00000000,0xafc20070};
 static const uint32_t check[]={0x8fc40060,0x8fc5005c,0x0c16fcf1,0x00000000};
#endif
 static const uint32_t normalize[]={0x004001f4,0xae030008,0x00002812,0x70a21002};
 const struct capture_guard guards[]={{0x60a46c,4,start},{0x60af30,4,jpeg},
#ifdef HEVC_720P_TRIAL
  {0x60a0c0,4,(const uint32_t[]){0x8fc20044,0x000218c0,0x3c020133,0x24426b04}},
#endif
#ifdef HEVC_RTSP_PROBE
  {0x5bf694,4,key},{0x5bf714,4,check},
#endif
  {0x8802d0,4,normalize},
 };
 const struct capture_hook hooks[]={
#ifdef HEVC_720P_TRIAL
  {0x60a0c0,{0x8fc20044,0x000218c0,0x3c020133,0x24426b04},(uint32_t)(uintptr_t)hevc_720p_bridge},
#endif
  {0x60a46c,{0x8fc20040,0x8c430018,0x3c0200b3,0x8fc40044},(uint32_t)(uintptr_t)(gop?hevc_gop25_select_bridge:hevc_select_bridge)},
  {0x60af30,{0x8fc4007c,0x00402821,0x24060001,0x0c20eccc},(uint32_t)(uintptr_t)hevc_jpeg_bridge},
#ifdef HEVC_RTSP_PROBE
  {0x5bf694,{0x8fc40060,0x0c170292,0x00000000,0xafc20070},(uint32_t)(uintptr_t)hevc_nas_key_bridge},
  {0x5bf714,{0x8fc40060,0x8fc5005c,0x0c16fcf1,0x00000000},(uint32_t)(uintptr_t)hevc_nas_check_bridge},
#endif
  {0x8802d0,{0x004001f4,0xae030008,0x00002812,0x70a21002},(uint32_t)(uintptr_t)hevc_gop25_normalize_bridge},
 };
 const struct capture_ops ops={exclusive,rd,wr,prot,flush,0};
 /* The final site is absent unless GOP25 was explicitly selected. */
 unsigned omitted=gop?0u:1u;
 return capture_install(&ops,guards,sizeof(guards)/sizeof(guards[0])-omitted,
                        hooks,sizeof(hooks)/sizeof(hooks[0])-omitted)==CAPTURE_APPLIED?0:-1;
}
