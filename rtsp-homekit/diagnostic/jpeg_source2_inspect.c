/* Read-only readiness for the exact boot-only JPEG module. No SDK calls,
 * queue mutations or media reads. Packet metadata is not rendered acceptance. */
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#endif
#define JS_READ_ONLY
#include "jpeg_source2_route.h"
#include "jpeg_source2_offsets.h"
#ifdef AUDIO_NS48_INSPECTOR
#include "audio_ns48_offsets.h"
#ifndef NS_MODULE_PATH
#define NS_MODULE_PATH "/system/streaming-v1/audio-ns48.so"
#endif
#endif
#ifdef MOTION_CACHE_INSPECTOR
#include "motion_cache_offsets.h"
#include "motion_cache_inspect.h"
#ifndef MC_MODULE_PATH
#define MC_MODULE_PATH "/system/streaming-v1/motion-cache.so"
#endif
#ifndef MC_CORE_PATH
#define MC_CORE_PATH "/system/lib/libmxu_core.so"
#endif
#endif
#ifndef PROC_ROOT
#define PROC_ROOT "/proc"
#endif
#ifndef JS_MODULE_PATH
#define JS_MODULE_PATH "/system/streaming-v1/jpeg-source2.so"
#endif
static int fd;
static int read_word(void *unused,uint32_t at,uint32_t *v){
 (void)unused;return pread(fd,v,4,at)==4?0:-1;
}
static const struct js_ops operations={0,read_word,0,0,0,0,0};
static int word(uint32_t at,uint32_t *v){return js_read(&operations,at,v);}
static int identity(long pid,unsigned long long *ticks){
 char path[128],exe[128],line[2048],*end,*save=0;
 snprintf(path,sizeof(path),PROC_ROOT "/%ld/exe",pid);
 ssize_t n=readlink(path,exe,sizeof(exe)-1);if(n<0||n==(ssize_t)sizeof(exe)-1)return -1;exe[n]=0;
 if(strcmp(exe,"/system/bin/home_security"))return -1;
 snprintf(path,sizeof(path),PROC_ROOT "/%ld/stat",pid);
 FILE *f=fopen(path,"r");if(!f)return -1;
 int ok=fgets(line,sizeof(line),f)!=0;fclose(f);if(!ok||!(end=strrchr(line,')')))return -1;
 char *part=strtok_r(end+1," ",&save);
 for(unsigned field=3;part;field++,part=strtok_r(0," ",&save))if(field==22){
  *ticks=strtoull(part,&end,10);return *end||!*ticks?-1:0;
 }
 return -1;
}
static int module_base(long pid,uint32_t *base,const char *module){
 char path[128],line[1024];struct stat st;
 if(lstat(module,&st)||!S_ISREG(st.st_mode))return -1;
 snprintf(path,sizeof(path),PROC_ROOT "/%ld/maps",pid);
 FILE *f=fopen(path,"r");if(!f)return -1;
 unsigned bases=0;int bad=0;
 while(fgets(line,sizeof(line),f)){
  unsigned a,b,offset,device_major,device_minor;unsigned long long inode;char perm[5],name[512],extra;
  if(!strchr(line,'\n')){bad=1;break;}
  int n=sscanf(line,"%x-%x %4s %x %x:%x %llu %511s %c",&a,&b,perm,&offset,&device_major,&device_minor,&inode,name,&extra);
  if(n<8||strcmp(name,module))continue;
  if(n!=8||device_major!=(unsigned)major(st.st_dev)||device_minor!=(unsigned)minor(st.st_dev)||inode!=(unsigned long long)st.st_ino||a>=b||a<0x10000||b>0x7ffff000||
     perm[3]!='p'||(perm[1]=='w'&&perm[2]=='x')){bad=1;break;}
  if(!offset){
   const char *expected="r--p";
#ifdef MOTION_CACHE_INSPECTOR
   if(!strcmp(module,MC_CORE_PATH))expected="r-xp";
#endif
   if(strcmp(perm,expected)){bad=1;break;}*base=a;bases++;
  }
 }bad|=ferror(f);fclose(f);return bad||bases!=1?-1:0;
}
static int route(uint32_t base,struct js_state *s,uint32_t *pool,uint32_t *slots){
 /* The native JPEG worker exits after one failed grab and returns with the
  * next request, so its flag may be 0; the completed pack is the proof. */
 uint32_t *fields=(uint32_t *)s,worker;
 if(!js_eq(&operations,base+JS_OFFSET_EUFY_JPEG_SOURCE2_INSTALLED,1))return -1;
 for(unsigned i=0;i<sizeof(*s)/4;i++)if(word(base+JS_OFFSET_EUFY_JPEG_SOURCE2_STATE+4*i,fields+i))return -1;
 if(s->phase!=JS_REGISTERED||s->error||s->registrations!=1||
    !js_graph(&operations,s,2)||!js_registered(&operations)||
    word(0x1179bec,&worker)||worker>1||word(JS_CHANNEL+0x230,slots)||
    word(JS_CHANNEL+0x244,pool)||!*slots||*slots>32||!js_ptr(*pool)||
    (uint64_t)*pool+*slots*0x188u>0x7ffff000u)return -1;
 static const uint32_t sites[]={0x629a7c,0x60ab84,0x60a9f4,0x60c994,0x629ee8,0x4cd354};
 static const uint32_t offsets[]={JS_OFFSET_EUFY_JS_BIND_BRIDGE,JS_OFFSET_EUFY_JS_REGISTER_BRIDGE,
  JS_OFFSET_EUFY_JS_START_BRIDGE,JS_OFFSET_EUFY_JS_STOP_BRIDGE,JS_OFFSET_EUFY_JS_UNBIND_BRIDGE,JS_OFFSET_EUFY_JS_PREVIEW_BRIDGE};
 for(unsigned i=0;i<6;i++){
  uint32_t target=base+offsets[i],expected[]={0x3c190000|(target>>16),0x37390000|(target&65535),0x0320f809,0};
  for(unsigned j=0;j<4;j++)if(!js_eq(&operations,sites[i]+4*j,expected[j]))return -1;
 }return 0;
}
/* Bounded metadata only. A completed JPEG pack in the current process proves
 * more than copied channel dimensions, but not successful Home rendering.
 * Repeated reads reject observed races; they do not acquire the SDK mutex. */
static int packet(uint32_t at,uint32_t *sequence){
 static const uint32_t offsets[]={0xc,0x18,0x24,0x28,0x2c};
 uint32_t a[5],b[5];
 for(unsigned i=0;i<5;i++)if(word(at+offsets[i],a+i))return -1;
 for(unsigned i=0;i<5;i++)if(word(at+offsets[i],b+i))return -1;
 if(memcmp(a,b,sizeof(a))||!a[1]||a[1]>10||!a[2]||a[2]>16*1024*1024||(!a[3]&&!a[4]))return 0;
 *sequence=a[0];return 1;
}
#ifdef JPEG_SOURCE2_INSPECTOR
int eufy_jpeg_source2_inspect(int argc,char **argv){
#else
int main(int argc,char **argv){
#endif

 if(argc!=2)return 2;
 char *end,path[128];long pid=strtol(argv[1],&end,10);if(*end||pid<2||pid>4194304)return 2;
 unsigned long long start,finish;uint32_t base=0,again=0;
 if(identity(pid,&start)||module_base(pid,&base,JS_MODULE_PATH))return 3;
 snprintf(path,sizeof(path),PROC_ROOT "/%ld/mem",pid);fd=open(path,O_RDONLY);if(fd<0)return 3;
 struct js_state a,b;uint32_t pool,slots,pool2,slots2,sequence=0;int seen=0;
 if(route(base,&a,&pool,&slots)){close(fd);return 4;}
 for(unsigned i=0;i<slots;i++){
  int r=packet(pool+i*0x188,&sequence);if(r<0){close(fd);return 4;}if(r){seen=1;break;}
 }
 if(!seen||route(base,&b,&pool2,&slots2)||memcmp(&a,&b,sizeof(a))||pool!=pool2||slots!=slots2||
    identity(pid,&finish)||start!=finish||module_base(pid,&again,JS_MODULE_PATH)||base!=again){close(fd);return 5;}
 close(fd);
 printf("{\"route\":\"fs2\",\"initialized\":true,\"packet_metadata_seen\":true,\"sequence\":%u,"
        "\"width\":768,\"height\":432,\"memory_written\":false,\"media_read\":false}\n",sequence);
 return 0;
}
#ifdef AUDIO_NS48_INSPECTOR
/* The shared process/mapping reader avoids another static libc binary. Read
 * only header/counters: never copy filter history or captured audio buffers. */
static int ns_ready(uint32_t base,uint32_t *epoch,uint64_t *frames){
 uint32_t state=base+NS_OFFSET_EUFY_NS48_STATE,handle,lo,hi,again_lo,again_hi;
 if(!js_eq(&operations,base+NS_OFFSET_EUFY_NS48_INSTALLED,1)||
    !js_eq(&operations,base+NS_OFFSET_EUFY_NS48_FAILURE,0)||
    word(base+NS_OFFSET_EUFY_NS48_EPOCH,epoch)||!*epoch||
    word(0x1200ea4,&handle)||!js_ptr(handle)||!js_eq(&operations,state+1200,handle)||
    !js_eq(&operations,state+1204,1)||!js_eq(&operations,state+1208,48000)||
    !js_eq(&operations,0x120129c,1)||!js_eq(&operations,0x1201138,48000)||
    !js_eq(&operations,0x120113c,16)||!js_eq(&operations,0x1201140,1)||
    !js_eq(&operations,0x1201148,1920)||!js_eq(&operations,0x1200ea8,160))return -1;
 const uint32_t sites[]={0x8572fc,0x85c7c0};
 const uint32_t offsets[]={NS_OFFSET_EUFY_NS48_CONFIG_BRIDGE,NS_OFFSET_EUFY_NS48_PROCESS_BRIDGE};
 for(unsigned i=0;i<2;i++){
  uint32_t target=base+offsets[i],expected[]={0x3c190000|(target>>16),0x37390000|(target&65535),0x0320f809,0};
  for(unsigned j=0;j<4;j++)if(!js_eq(&operations,sites[i]+4*j,expected[j]))return -1;
 }
 if(word(state+1224,&lo)||word(state+1228,&hi)||word(state+1224,&again_lo)||
    word(state+1228,&again_hi)||lo!=again_lo||hi!=again_hi)return -1;
 *frames=((uint64_t)hi<<32)|lo;return *frames?0:-1;
}
int eufy_ns48_inspect(int argc,char **argv){
 if(argc!=2)return 2;
 char *end,path[128];long pid=strtol(argv[1],&end,10);if(*end||pid<2||pid>4194304)return 2;
 unsigned long long start,finish;uint32_t base=0,again=0,epoch,epoch2;uint64_t frames,frames2;
 if(identity(pid,&start)||module_base(pid,&base,NS_MODULE_PATH))return 3;
 snprintf(path,sizeof(path),PROC_ROOT "/%ld/mem",pid);fd=open(path,O_RDONLY);if(fd<0)return 3;
 int bad=ns_ready(base,&epoch,&frames)||ns_ready(base,&epoch2,&frames2)||epoch!=epoch2||frames2<frames||
     identity(pid,&finish)||start!=finish||module_base(pid,&again,NS_MODULE_PATH)||base!=again;
 close(fd);if(bad)return 4;
 printf("{\"ns48_ready\":true,\"epoch\":%u,\"capture_frames\":%llu,\"delay_samples\":334,"
        "\"memory_written\":false,\"media_read\":false}\n",epoch,(unsigned long long)frames2);
 return 0;
}
#endif

#ifdef MOTION_CACHE_INSPECTOR
/* Allocator metadata only, outside the media process. Equal repeated reads
 * reject observed changes, but are not a locked/atomic allocator snapshot. */
int eufy_motion_cache_inspect(int argc,char **argv){
 if(argc!=2)return 2;
 char *end,path[128];long pid=strtol(argv[1],&end,10);if(*end||pid<2||pid>4194304)return 2;
 unsigned long long start,finish;uint32_t base=0,core=0,again=0,core_again=0;
 if(identity(pid,&start)||module_base(pid,&base,MC_MODULE_PATH)||module_base(pid,&core,MC_CORE_PATH))return 3;
 snprintf(path,sizeof(path),PROC_ROOT "/%ld/mem",pid);fd=open(path,O_RDONLY);if(fd<0)return 3;
 unsigned char installed=0;uint32_t a[38],b[38];int valid=0;
 if(pread(fd,&installed,1,base+MC_OFFSET_INSTALLED)!=1||installed!=1){close(fd);return 4;}
 const uint32_t sites[]={0x3ed30,0x3ed80},offsets[]={MC_OFFSET_POOLED_ALLOCATE,MC_OFFSET_POOLED_RELEASE};
 for(unsigned i=0;i<2;i++){
  uint32_t target=base+offsets[i],expected[]={0x3c190000|(target>>16),0x37390000|(target&65535),0x03200008,0};
  for(unsigned j=0;j<4;j++)if(!js_eq(&operations,core+sites[i]+4*j,expected[j])){close(fd);return 4;}
 }
 for(unsigned tries=0;tries<8;tries++){
  if(pread(fd,a,sizeof(a),base+MC_OFFSET_POOL)!=(ssize_t)sizeof(a)||
     pread(fd,b,sizeof(b),base+MC_OFFSET_POOL)!=(ssize_t)sizeof(b)){close(fd);return 4;}
  if(!memcmp(a,b,sizeof(a))&&!mc_valid_snapshot(a)){valid=1;break;}
 }
 int bad=!valid||identity(pid,&finish)||start!=finish||
     module_base(pid,&again,MC_MODULE_PATH)||base!=again||
     module_base(pid,&core_again,MC_CORE_PATH)||core!=core_again;
 close(fd);if(bad)return 5;
 unsigned live=0,cached=0,in_flight=0;
 for(unsigned i=0;i<4;i++){unsigned state=a[8+4*i];live+=state==1;cached+=state==2;in_flight+=state==3||state==4;}
 printf("{\"motion_cache_ready\":true,\"hits\":%llu,\"misses\":%llu,\"bypasses\":%llu,\"failures\":%llu,\"evictions\":%llu,"
        "\"reserved_bytes\":%u,\"peak_reserved_bytes\":%u,\"live\":%u,\"cached\":%u,\"in_flight\":%u,"
        "\"memory_written\":false,\"media_read\":false,\"atomic_snapshot\":false}\n",
        mc_counter(a+22),mc_counter(a+24),mc_counter(a+26),mc_counter(a+28),mc_counter(a+30),a[32],a[33],live,cached,in_flight);
 return 0;
}
#endif
