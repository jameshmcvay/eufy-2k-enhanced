/* Explicit one-boot trial: pre-main install only. A nonzero installer result
 * MUST abort native startup. No active-process mutation interface. */
#include <stdint.h>
#include <stddef.h>
#include "jpeg_source2_route.h"
#define CAPTURE_MAX_HOOKS 6
#include "capture_time_loader.h"
#include "jpeg_source2_guards.h"
extern char *getenv(const char *);
extern int strcmp(const char *,const char *),readlink(const char *,char *,unsigned);
extern void *fopen(const char *,const char *);
extern char *fgets(char *,int,void *);
extern int fclose(void *),sscanf(const char *,const char *,...);
extern int mprotect(void *,unsigned,int),cacheflush(void *,int,int);
extern void _exit(int);
extern int pthread_mutex_lock(void *),pthread_mutex_unlock(void *);
extern void eufy_js_bind_bridge(void),eufy_js_register_bridge(void),eufy_js_start_bridge(void),eufy_js_stop_bridge(void),eufy_js_unbind_bridge(void),eufy_js_preview_bridge(void);
struct js_state eufy_jpeg_source2_state;
uint32_t eufy_jpeg_source2_installed;
static const uint32_t source_cell[3]={0,2,0},ivs_cell[3]={3,0,0},encoder_cell[3]={1,2,0};
static int read_word(void *p,uint32_t at,uint32_t *v){(void)p;*v=*(volatile uint32_t *)(uintptr_t)at;return 0;}
static int source_shape(void *p){
 (void)p;uint32_t attributes[20];
 return ((int(*)(unsigned,void *))0x84fbb4)(2,attributes)||attributes[0]!=768||attributes[1]!=432||attributes[2]!=10?-1:0;
}
static int native_bind(void *p,unsigned dest){(void)p;return ((int(*)(const void *,const void *))0x832ab8)(source_cell,dest?encoder_cell:ivs_cell);}
static int native_unbind(void *p,unsigned dest){(void)p;return ((int(*)(const void *,const void *))0x832b6c)(source_cell,dest?encoder_cell:ivs_cell);}
static int native_create(void *p){(void)p;return ((int(*)(unsigned))0x838c2c)(2);}
static int native_register(void *p){(void)p;return ((int(*)(unsigned,unsigned))0x83a71c)(2,3);}
static const struct js_ops operations={0,read_word,source_shape,native_bind,native_unbind,native_create,native_register};
static int finish(int result){if(result<0)_exit(97);return result;}
static int cells(const uint32_t *source,const uint32_t *dest){
 if((uintptr_t)source!=0xb38130||(uintptr_t)dest!=0xb3813c)return 0;
 for(unsigned i=0;i<3;i++)if(source[i]!=source_cell[i]||dest[i]!=ivs_cell[i])return 0;
 return 1;
}
int eufy_js_bind(const uint32_t *source,const uint32_t *dest){
 if(!eufy_jpeg_source2_installed||!cells(source,dest))return finish(js_fail(&eufy_jpeg_source2_state,30));
 return finish(js_prepare(&eufy_jpeg_source2_state,&operations));
}
int eufy_js_unbind(const uint32_t *source,const uint32_t *dest){
 if(!eufy_jpeg_source2_installed||!cells(source,dest))return finish(js_fail(&eufy_jpeg_source2_state,31));
 return finish(js_teardown(&eufy_jpeg_source2_state,&operations));
}
int eufy_js_register(unsigned group,unsigned channel){return finish(js_register(&eufy_jpeg_source2_state,&operations,group,channel));}
int eufy_js_start(unsigned stream){return finish(js_start_decision(&eufy_jpeg_source2_state,&operations,stream));}
int eufy_js_stop(unsigned stream){return finish(js_stop_decision(&eufy_jpeg_source2_state,&operations,stream));}
/* The vendor takes a preview picture every 20 s, queues three and hands Home the
 * oldest, 40 to 60 s behind. Hand out the newest instead, and let the next one be
 * taken at the vendor's next tick, so that a Home that keeps asking keeps up. */
struct js_pictures {
 int32_t size;void *slots;int32_t oldest,next,free,filled,waiting,closed,count;
 uint8_t unused[0x38],mutex[24];
};
_Static_assert(offsetof(struct js_pictures,filled)==0x14&&offsetof(struct js_pictures,mutex)==0x5c,"Vendor layout");
int eufy_js_preview(int camera,struct js_pictures *all,void *reader,void *request){
 if(all&&all->size>1&&all->size<=8&&all->slots){
  pthread_mutex_lock(all->mutex);
  if(all->filled>1&&all->filled<=all->size)((void(*)(struct js_pictures *))0x4ae9dc)(all);
  pthread_mutex_unlock(all->mutex);
 }
 int result=((int(*)(int,struct js_pictures *,void *,void *))0x4ae664)(camera,all,reader,request);
 *(volatile uint8_t *)0x12fc920=19; /* Counts seconds; a picture is due at 20. */
 return result;
}
static int exclusive(void *p){
 (void)p;void *f=fopen("/proc/self/status","r");if(!f)return 0;
 char line[256];int found=0;while(fgets(line,sizeof(line),f)){
  unsigned count;char extra;if(sscanf(line,"Threads: %u %c",&count,&extra)==1){found=count==1;break;}
 }fclose(f);return found;
}
static int mappings(void){
 void *f=fopen("/proc/self/maps","r");if(!f)return 0;
 char line[512];unsigned mask=0;
 while(fgets(line,sizeof(line),f)){
  unsigned a,b;char permissions[5],path[256];
  if(sscanf(line,"%x-%x %4s %*s %*s %*s %255s",&a,&b,permissions,path)!=4||
     strcmp(permissions,"r-xp")||strcmp(path,"/system/bin/home_security"))continue;
  for(unsigned i=0;i<JS_GUARD_COUNT;i++)if(js_guards[i].address>=a&&
      (uint64_t)js_guards[i].address+js_guards[i].count*4<=b)mask|=1u<<i;
 }fclose(f);return mask==((1u<<JS_GUARD_COUNT)-1);
}
static int write_word(void *p,uint32_t at,uint32_t v){(void)p;*(volatile uint32_t *)(uintptr_t)at=v;return 0;}
static int protect(void *p,uint32_t at,int permission){(void)p;return mprotect((void *)(uintptr_t)at,4096,permission);}
static int flush(void *p,uint32_t at,unsigned n){(void)p;return cacheflush((void *)(uintptr_t)at,(int)n,3);}
int eufy_jpeg_source2_install(void){
 const char *mode=getenv("EUFY_JPEG_SOURCE2");char exe[128];
 if(!mode||strcmp(mode,"fs2-probe-v1")||eufy_jpeg_source2_installed)return -1;
 int size=readlink("/proc/self/exe",exe,sizeof(exe)-1);if(size<0||size>=(int)sizeof(exe)-1)return -1;exe[size]=0;
 if(strcmp(exe,"/system/bin/home_security")||!exclusive(0)||!mappings())return -1;
 const struct capture_ops ops={exclusive,read_word,write_word,protect,flush,0};
 const struct capture_hook hooks[]={
  {0x629a7c,{0x3c0200b4,0x2445813c,0x0c20caae,0},(uint32_t)(uintptr_t)eufy_js_bind_bridge},
  {0x60ab84,{0x8fc40074,0x8fc5007c,0x0c20e9c7,0},(uint32_t)(uintptr_t)eufy_js_register_bridge},
  {0x60a9f4,{0x8fc20044,0x14400087,0,0x27c20188},(uint32_t)(uintptr_t)eufy_js_start_bridge},
  {0x60c994,{0x8fc20034,0x14400074,0,0x27c2006c},(uint32_t)(uintptr_t)eufy_js_stop_bridge},
  {0x629ee8,{0x3c0200b4,0x2445813c,0x0c20cadb,0},(uint32_t)(uintptr_t)eufy_js_unbind_bridge},
  {0x4cd354,{0x3c02004d,0x2446d0a4,0x8fc7003c,0x0c12b999},(uint32_t)(uintptr_t)eufy_js_preview_bridge}
 };
 enum capture_install_result result=capture_install(&ops,js_guards,JS_GUARD_COUNT,hooks,6);
 if(result!=CAPTURE_APPLIED)return -2-(int)result;
 eufy_jpeg_source2_installed=1;return 0;
}
