/* Pre-main capture-time candidate. No constructor or production admission.
 * Reads kernel metadata and the pinned capture DMA register, never PCM. Native
 * read results and timestamps pass through unchanged, including failures.
 */
#include <stdint.h>
#include "capture_time_loader.h"
#include "audio_capture_sampler.h"
#include "audio_capture_tags.h"
#include "audio_capture_status.h"
#include "audio_capture_cursor_guards.h"
#ifdef EUFY_CAPTURE_NICE
#include "audio_capture_priority.h"
struct acn_status eufy_capture_cursor_priority;
extern int sched_getscheduler(int),getpriority(int,unsigned),setpriority(int,unsigned,int);
static int own_policy(void *unused){(void)unused;return sched_getscheduler(0);}
static int own_nice(void *unused){(void)unused;return getpriority(0,0);}
static int own_set_nice(void *unused,int value){(void)unused;return setpriority(0,0,value);}
static const struct acn_ops priority_ops={own_policy,own_nice,own_set_nice,0};
#endif
#ifdef EUFY_CAPTURE_EVENT_LOG
#include "audio_capture_event.h"
struct ace_log eufy_capture_cursor_event;
#endif
#ifdef EUFY_CAPTURE_CPU_LOG
#ifndef EUFY_CAPTURE_EVENT_LOG
#error CPU context requires the matching first-fault event log
#endif
#include "audio_capture_cpu.h"
struct acp_log eufy_capture_cursor_cpu;
extern int clock_gettime(int,struct acp_timespec *),getrusage(int,struct acp_rusage *);
#endif
extern int close(int),pread64(int,void *,unsigned,int64_t),munmap(void *,unsigned);
extern int open(const char *,int,...);
/* Linux MIPS o32 flags, checked against the target toolchain. No host libc
 * structs or off_t aliases cross the pinned uClibc ABI. */
enum {O_RDONLY=0,O_CLOEXEC=02000000,O_NOFOLLOW=0400000,O_SYNC=040020};
extern void *mmap64(void *,unsigned,int,int,int,int64_t);
extern void *fopen(const char *,const char *);
extern char *fgets(char *,int,void *),*getenv(const char *);
extern int fclose(void *),sscanf(const char *,const char *,...),strcmp(const char *,const char *);
extern int readlink(const char *,char *,unsigned),mprotect(void *,unsigned,int),cacheflush(void *,int,int);
extern void eufy_capture_cursor_read_bridge(void),eufy_capture_cursor_stamp_bridge(void);
#define AC_WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
enum {AC_SAMPLE=7,AC_IDENTITY=8,AC_REBASE=9,AC_CONCURRENT=10};
struct ac_statistics eufy_capture_cursor_stats;
#define AC_STORE(field,value) __atomic_store_n(&eufy_capture_cursor_stats.field,(value),__ATOMIC_RELEASE)
#define AC_COUNT(field) __atomic_add_fetch(&eufy_capture_cursor_stats.field,1,__ATOMIC_RELAXED)
struct act_tags eufy_capture_cursor_tags;
static struct acs_layout layout;
static int kmem=-1,mem=-1;
static void *mapping;
static volatile const uint32_t *hardware;
static uint64_t sdk_base;
static uint32_t busy,pending_node,pending_bytes,pending_result,last_valid;
static struct acc_interval pending_time;
static struct acc_observation previous;
static unsigned have_previous;
static uint64_t native_clock(void){return ((uint64_t (*)(void))(uintptr_t)0x832950)();}
static uint64_t base_clock(void *unused){
 (void)unused;uint32_t hi=AC_WORD(0x11fecfc),lo=AC_WORD(0x11fecf8);
 if(hi!=AC_WORD(0x11fecfc))return UINT64_MAX;
 return ((uint64_t)hi<<32)|lo;
}
static int kernel(void *unused,uint32_t at,void *out,unsigned n){
 (void)unused;
 if(!n||n>4096||(at&3)||(n&3)||
    !((at>=0x80010000u&&(uint64_t)at+n<=0x88000000ULL)||
      (at>=0xc0000000u&&(uint64_t)at+n<=0xe0000000ULL)))return -1;
 return pread64(kmem,out,n,(int64_t)(uint64_t)at)==(int)n?0:-1;
}
static int word(uint32_t a,uint32_t *v){
 if(a<0x80010000u||a>0x87fffffcu)return -1;
 return kernel(0,a,v,4);
}
static uint32_t hw(void *unused){(void)unused;return *hardware;}
static uint64_t clock_read(void *unused){(void)unused;return native_clock();}
static const struct acs_ops sampler={kernel,hw,clock_read,base_clock,0};
#ifdef EUFY_CAPTURE_CPU_LOG
static int cpu_clock(void *unused,struct acp_timespec *out){(void)unused;return clock_gettime(3,out);}
static int cpu_usage(void *unused,struct acp_rusage *out){(void)unused;return getrusage(1,out);}
static const struct acp_ops cpu_sampler={clock_read,cpu_clock,cpu_usage,0};
#endif
static uint32_t section(const char *path){
 void *f=fopen(path,"r");if(!f)return 0;
 char line[64],extra;unsigned base=0;
 int ok=fgets(line,sizeof(line),f)&&sscanf(line,"%x %c",&base,&extra)==1;
 fclose(f);return ok&&base>=0xc0000000u&&base<0xe0000000u?base:0;
}
static int bootstrap(void){
 uint32_t text=section("/sys/module/audio/sections/.text"),data=section("/sys/module/audio/sections/.data");
 if(!text||!data)return 1;
 kmem=open("/dev/kmem",O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
 if(kmem<0)return 2;
 uint32_t code[AC_DRIVER_WORDS];
 if(kernel(0,text+AC_DRIVER_OFFSET,code,sizeof(code)))return 3;
 for(unsigned i=0;i<AC_DRIVER_WORDS;i++)if(code[i]!=ac_driver_words[i])return 4;
 uint32_t getter[46];
 if(kernel(0,0x80230f74,getter,sizeof(getter)))return 5;
 for(unsigned i=0;i<46;i++)if(getter[i]!=ac_getter_words[i])return 6;
 uint32_t globals[18],endpoints;
 if(kernel(0,data+0x8d0,globals,sizeof(globals))||globals[9]!=text+0x2a14||
    word(globals[4]+0x60,&endpoints)||word(endpoints+0x64,&layout.pipe))return 7;
 unsigned active=0;
 for(unsigned i=0;i<16;i++){
  uint32_t at=layout.pipe+0x98+i*0x80,mode;
  if(word(at+8,&mode))return 8;
  if(mode==2){active++;layout.desc=at;if(word(at,&layout.handle))return 8;}
 }
 if(active!=1||!layout.handle)return 9;
 uint32_t ops,getpos,direction,register_base,state;
 if(word(layout.pipe+8,&layout.handle_ptr)||word(layout.handle_ptr,&ops)||word(ops+0x38,&getpos)||
    word(layout.pipe+0xc,&direction)||word(layout.handle_ptr+0x94,&register_base)||
    word(layout.pipe+0x48,&layout.dma_base)||word(layout.handle_ptr+0x68,&state))return 10;
 if(getpos!=0x80230f74u||direction!=2||register_base!=0xb34200c0u||state!=0x30001u||
    layout.dma_base<0x00100000u||layout.dma_base>0x07fe8000u||(layout.dma_base&4095))return 11;
 mem=open("/dev/mem",O_RDONLY|O_SYNC|O_CLOEXEC|O_NOFOLLOW);if(mem<0)return 12;
 mapping=mmap64(0,4096,1,1,mem,0x13420000);
 if(mapping==(void *)-1){mapping=0;return 13;}
 hardware=(volatile const uint32_t *)((const unsigned char *)mapping+0xc4);
 (void)native_clock();sdk_base=base_clock(0);
 if(sdk_base==UINT64_MAX)return 14;
 AC_STORE(initialized,1);return 0;
}
static void cleanup(void){
 if(mapping){munmap(mapping,4096);mapping=0;hardware=0;}
 if(mem>=0){close(mem);mem=-1;}
 if(kmem>=0){close(kmem);kmem=-1;}
}
static void epoch(void){uint32_t next=eufy_capture_cursor_stats.epoch+1;AC_STORE(epoch,next?next:1);}
int eufy_capture_cursor_read(uint32_t device,uint32_t channel_state,void *pcm,unsigned flags,unsigned bytes){
 int (*read_native)(uint32_t,unsigned,void *,unsigned,unsigned)=(void *)(uintptr_t)0x8565e4;
 if(device!=0x1201128)return read_native(device,channel_state,pcm,flags,bytes);
 uint32_t expected=0;
 if(!__atomic_compare_exchange_n(&busy,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)){
  __atomic_add_fetch(&eufy_capture_cursor_stats.collisions,1,__ATOMIC_RELEASE);
  return read_native(device,channel_state,pcm,flags,bytes);
 }
 pending_node=(uint32_t)(uintptr_t)pcm-20;pending_bytes=bytes;
 pending_time=(struct acc_interval){0};pending_result=AC_IDENTITY;
 /* Native 0x85c500 initializes s2 to device+0x38, a channel-state pointer,
  * not a numeric device/channel index. Preserve it through the wrapper. */
 unsigned eligible=eufy_capture_cursor_stats.installed&&channel_state==device+0x38&&!flags&&bytes==3840&&
  (uint32_t)(uintptr_t)pcm>=0x10014&&(uint32_t)(uintptr_t)pcm<0x7fff0000&&
  !((uint32_t)(uintptr_t)pcm&3)&&AC_WORD(device+0x10)==48000&&
  AC_WORD(device+0x14)==16&&AC_WORD(device+0x18)==1&&AC_WORD(device+0x20)==1920;
 unsigned retry_bootstrap=0;
 if(eligible&&!eufy_capture_cursor_stats.initialized&&!eufy_capture_cursor_stats.bootstrap_error){
  unsigned failure=bootstrap();
  if(failure){
   cleanup();
   /* The first native read may start the DMA channel. Recheck this layout
    * once after a complete read, using every original guard. Other failures
    * remain terminal; this is not a retry loop or permission to guess timing. */
   if(failure==11)retry_bootstrap=1;
   else AC_STORE(bootstrap_error,failure);
  }
 }
#ifdef EUFY_CAPTURE_NICE
 if(eligible&&eufy_capture_cursor_stats.initialized)
  acn_check(&eufy_capture_cursor_priority,&priority_ops);
#endif
 struct acc_observation before={0},after={0};
#ifdef EUFY_CAPTURE_CPU_LOG
 unsigned cpu_active=!__atomic_load_n(&eufy_capture_cursor_event.frozen,__ATOMIC_ACQUIRE);
 struct acp_observation cpu_before={0},cpu_after={0};
 if(cpu_active)cpu_before=acp_sample(&cpu_sampler);
#endif
 int sampled=eligible&&eufy_capture_cursor_stats.initialized&&!acs_sample(&sampler,&layout,sdk_base,&before);
#ifdef EUFY_CAPTURE_EVENT_LOG
 int after_sampled=0;
#endif
 int result=read_native(device,channel_state,pcm,flags,bytes);
#ifdef EUFY_CAPTURE_CPU_LOG
 if(cpu_active)cpu_after=acp_sample(&cpu_sampler);
#endif
 AC_COUNT(reads);
 if(retry_bootstrap){
  unsigned failure=result==3840?bootstrap():11;
  if(failure){AC_STORE(bootstrap_error,failure);cleanup();}
  /* sampled remains false: no before-read observation exists for this PCM.
   * Only subsequent reads can receive measured capture timestamps. */
 }
 if(result<0){
  have_previous=0;AC_COUNT(read_failures);epoch();
#ifdef EUFY_CAPTURE_EVENT_LOG
  ace_push(&eufy_capture_cursor_event,eufy_capture_cursor_stats.reads,AC_SAMPLE,
   (sampled?ACE_BEFORE_VALID:0)|(eligible?ACE_ELIGIBLE:0),result,&before,&after,&pending_time);
#ifdef EUFY_CAPTURE_CPU_LOG
  if(cpu_active)acp_push(&eufy_capture_cursor_cpu,eufy_capture_cursor_stats.reads,
   &cpu_before,&cpu_after,eufy_capture_cursor_event.frozen);
#endif
#endif
  __atomic_store_n(&busy,0,__ATOMIC_RELEASE);return result;
 }
 pending_bytes=(uint32_t)result;
 if(eligible){
  pending_result=AC_SAMPLE;
  if(sampled&&result==3840&&!acs_sample(&sampler,&layout,sdk_base,&after)){
#ifdef EUFY_CAPTURE_EVENT_LOG
   after_sampled=1;
#endif
   pending_result=acc_associate(&before,&after,&pending_time);
   /* Native work between calls must not invisibly advance the read endpoint. */
   if(have_previous&&(before.reads!=previous.reads||before.bytes!=previous.bytes||before.io!=previous.io)){
    pending_result=ACC_COUNTER;pending_time=(struct acc_interval){0};
   }
   previous=after;have_previous=1;
  }else have_previous=0;
 }
 if(__atomic_load_n(&eufy_capture_cursor_stats.collisions,__ATOMIC_ACQUIRE))pending_result=AC_CONCURRENT;
 if(pending_result!=ACC_OK)pending_time=(struct acc_interval){0};
#ifdef EUFY_CAPTURE_EVENT_LOG
 ace_push(&eufy_capture_cursor_event,eufy_capture_cursor_stats.reads,pending_result,
  (sampled?ACE_BEFORE_VALID:0)|(after_sampled?ACE_AFTER_VALID:0)|(eligible?ACE_ELIGIBLE:0),
  result,&before,&after,&pending_time);
#ifdef EUFY_CAPTURE_CPU_LOG
 if(cpu_active)acp_push(&eufy_capture_cursor_cpu,eufy_capture_cursor_stats.reads,
  &cpu_before,&cpu_after,eufy_capture_cursor_event.frozen);
#endif
#endif
 __atomic_store_n(&busy,2,__ATOMIC_RELEASE);return result;
}
uint64_t eufy_capture_cursor_stamp(uint32_t device,uint32_t node,unsigned bytes){
 uint64_t raw=native_clock();
 if(device!=0x1201128||__atomic_load_n(&busy,__ATOMIC_ACQUIRE)!=2||node!=pending_node)return raw;
 if(bytes!=pending_bytes)pending_result=AC_IDENTITY;
 if(eufy_capture_cursor_stats.initialized&&base_clock(0)!=sdk_base)pending_result=AC_REBASE;
 if(__atomic_load_n(&eufy_capture_cursor_stats.collisions,__ATOMIC_ACQUIRE))pending_result=AC_CONCURRENT;
 unsigned valid=pending_result==ACC_OK;
 if(!eufy_capture_cursor_stats.epoch||!valid||valid!=last_valid)epoch();
 last_valid=valid;
 if(!valid)pending_time=(struct acc_interval){0};
 struct act_tag tag={node,(uint32_t)raw,(uint32_t)(raw>>32),bytes,eufy_capture_cursor_stats.epoch,pending_result,
  (uint32_t)pending_time.end_lo,(uint32_t)(pending_time.end_lo>>32),
  (uint32_t)pending_time.end_hi,(uint32_t)(pending_time.end_hi>>32),0};
 act_publish(&eufy_capture_cursor_tags,&tag);
 AC_COUNT(tags);AC_STORE(last_result,pending_result);
 if(valid)AC_COUNT(valid);else AC_COUNT(uncertain);
 __atomic_store_n(&busy,0,__ATOMIC_RELEASE);return raw;
}
int eufy_capture_cursor_lookup(uint32_t node,uint32_t lo,uint32_t hi,unsigned bytes,struct act_tag *out){
 if(!eufy_capture_cursor_stats.installed)return -1;
 return act_lookup(&eufy_capture_cursor_tags,node,((uint64_t)hi<<32)|lo,bytes,out);
}
static int exclusive(void *unused){
 (void)unused;void *f=fopen("/proc/self/status","r");if(!f)return 0;
 char line[256];unsigned threads=0;
 while(fgets(line,sizeof(line),f))if(sscanf(line,"Threads: %u",&threads)==1)break;
 fclose(f);return threads==1;
}
static int mapped_native(void){
 void *f=fopen("/proc/self/maps","r");if(!f)return 0;
 char line[512],mode[5],path[256];unsigned start,end,mask=0;
 while(fgets(line,sizeof(line),f)){
  if(sscanf(line,"%x-%x %4s %*s %*s %*s %255s",&start,&end,mode,path)!=4||
   strcmp(mode,"r-xp")||strcmp(path,"/system/bin/home_security"))continue;
  for(unsigned i=0;i<AC_GUARD_COUNT;i++)if(ac_guards[i].address>=start&&
   (uint64_t)ac_guards[i].address+ac_guards[i].count*4<=end)mask|=1u<<i;
 }
 fclose(f);return mask==((1u<<AC_GUARD_COUNT)-1);
}
static int rd(void *x,uint32_t a,uint32_t *v){(void)x;*v=AC_WORD(a);return 0;}
static int wr(void *x,uint32_t a,uint32_t v){(void)x;AC_WORD(a)=v;return 0;}
static int protect(void *x,uint32_t a,int mode){(void)x;return mprotect((void *)(uintptr_t)a,4096,mode);}
static int flush(void *x,uint32_t a,unsigned n){(void)x;return cacheflush((void *)(uintptr_t)a,(int)n,3);}
int eufy_capture_cursor_install(void){
 const char *mode=getenv("EUFY_AUDIO_CAPTURE_CURSOR");char exe[128];
 if(!mode||strcmp(mode,"observe-v1")||eufy_capture_cursor_stats.installed||!exclusive(0))return -1;
 int n=readlink("/proc/self/exe",exe,sizeof(exe)-1);if(n<0||n>=(int)sizeof(exe)-1)return -1;exe[n]=0;
 if(strcmp(exe,"/system/bin/home_security")||!mapped_native())return -1;
 const struct capture_ops ops={exclusive,rd,wr,protect,flush,0};
 const struct capture_hook hooks[]={
  {0x85c674,{0x02402821,0x02c03021,0x0c215979,0x02603821},(uint32_t)(uintptr_t)eufy_capture_cursor_read_bridge},
  {0x85c68c,{0x0c20ca54,0,0x3c050120,0x8ca40eb4},(uint32_t)(uintptr_t)eufy_capture_cursor_stamp_bridge}
 };
 if(capture_install(&ops,ac_guards,AC_GUARD_COUNT,hooks,2)!=CAPTURE_APPLIED)return -1;
 AC_STORE(installed,1);return 0;
}
