/* Installed before worker threads, only with the 48 kHz audio dispatcher. */
#include "nas_audio_clock.h"
#include "capture_time_loader.h"
extern int mprotect(void *,unsigned,int),cacheflush(void *,int,int);
extern void *fopen(const char *,const char *);extern char *fgets(char *,int,void *);
extern int fclose(void *),sscanf(const char *,const char *,...);
extern void nas_audio_clock_bridge(void);
uint64_t nas_audio_clock(uint32_t caller,uint64_t supplied_us){
 uint64_t ms;
 if(nas_audio_timestamp(caller,supplied_us,&ms))return ms;
 return ((uint64_t (*)(void))(uintptr_t)0x52b480)();
}
static int exclusive(void *x){
 (void)x;void *f=fopen("/proc/self/status","r");if(!f)return 0;
 char b[256];int ok=0;while(fgets(b,sizeof(b),f)){unsigned n;if(sscanf(b,"Threads: %u",&n)==1)ok=n==1;}
 fclose(f);return ok;
}
static int rd(void*x,uint32_t a,uint32_t*v){(void)x;*v=*(volatile uint32_t *)(uintptr_t)a;return 0;}
static int wr(void*x,uint32_t a,uint32_t v){(void)x;*(volatile uint32_t *)(uintptr_t)a=v;return 0;}
static int prot(void*x,uint32_t a,int p){(void)x;return mprotect((void*)(uintptr_t)a,4096,p);}
static int flush(void*x,uint32_t a,unsigned n){(void)x;return cacheflush((void*)(uintptr_t)a,n,3);}
int nas_audio_clock_init(void){
 static const uint32_t site[]={0xafc20038,0xafc3003c,0x0c14ad20,0};
 static const uint32_t callback[]={0x27bdffa8,0xafbf0054,0xafbe0050,0x03a0f021,
  0xafc4003c,0xafc50038,0xafc60030,0xafc70034};
 const struct capture_guard guards[]={{0x5bfd08,4,site},{0x5bc8a4,8,callback},
  {0x5bc980,2,(const uint32_t[]){0x0c16ff1b,0}},
  {0x5bfc6c,6,(const uint32_t[]){0x27bdffa8,0xafbf0054,0xafbe0050,0xafb1004c,0xafb00048,0x03a0f021}}};
 const struct capture_hook hook={0x5bfd08,{0xafc20038,0xafc3003c,0x0c14ad20,0},(uint32_t)(uintptr_t)nas_audio_clock_bridge};
 const struct capture_ops ops={exclusive,rd,wr,prot,flush,0};
 return capture_install(&ops,guards,sizeof(guards)/sizeof(guards[0]),&hook,1)==CAPTURE_APPLIED?0:-1;
}
