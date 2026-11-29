/* Experimental constructor only: not included in normal firmware or launchers.
 * Setting EUFY_CAPTURE_TIME=rtsp-probe-v2 or video-probe-v2 opts into guarded pre-main installation.
 * Unrelated inherited child executables are left untouched. A rejected native
 * camera installation terminates before native startup.
 */
#include <stdint.h>
#include <stddef.h>

#include "capture_time_loader.h"
#include "capture_time_sites.h"
#include "capture_time_guards.h"
_Static_assert(sizeof(void *)==4,"MIPS o32 module only");
extern char *getenv(const char *);
extern int strcmp(const char *,const char *);
extern int sscanf(const char *,const char *,...);
extern void *fopen(const char *,const char *);
extern char *fgets(char *,int,void *);
extern int fclose(void *);
extern int readlink(const char *,char *,unsigned);
extern int mprotect(void *,unsigned,int);
extern int cacheflush(void *,int,int);
extern long write(int,const void *,unsigned);
extern void _exit(int);
extern void eufy_source_bridge(void),eufy_wall_bridge(void),eufy_home_wall_bridge(void);
extern uint32_t eufy_capture_homekit_enabled;
static int exclusive(void *unused) {
    (void)unused;
    void *f=fopen("/proc/self/status","r");if(!f)return 0;
    char line[256];int found=0;
    while(fgets(line,sizeof(line),f)) {
        unsigned threads;char extra;
        if(sscanf(line,"Threads: %u %c",&threads,&extra)==1) {found=threads==1;break;}
    }
    fclose(f);return found;
}
static int mapped(void) {
    void *f=fopen("/proc/self/maps","r");if(!f)return 0;
    char line[512];unsigned matched=0;
    while(fgets(line,sizeof(line),f)) {
        unsigned a,b;char permissions[5],path[256];
        if(sscanf(line,"%x-%x %4s %*s %*s %*s %255s",&a,&b,permissions,path)!=4 ||
           strcmp(permissions,"r-xp") || strcmp(path,"/system/bin/home_security"))continue;
        for(unsigned i=0;i<CAPTURE_GUARDS_COUNT;i++)
            if(capture_guards[i].address>=a &&
               (uint64_t)capture_guards[i].address+capture_guards[i].count*4<=b)matched|=1u<<i;
    }
    fclose(f);return matched==((1u<<CAPTURE_GUARDS_COUNT)-1);
}
static int read_word(void *unused,uint32_t address,uint32_t *value) {
    (void)unused;*value=*(volatile uint32_t *)(uintptr_t)address;return 0;
}
static int write_word(void *unused,uint32_t address,uint32_t value) {
    (void)unused;*(volatile uint32_t *)(uintptr_t)address=value;return 0;
}
static int protect(void *unused,uint32_t address,int permission) {
    (void)unused;return mprotect((void *)(uintptr_t)address,4096,permission);
}
static int flush(void *unused,uint32_t address,unsigned length) {
    (void)unused;return cacheflush((void *)(uintptr_t)address,(int)length,3);
}
__attribute__((constructor)) void eufy_capture_time_init(void) {
    const char *mode=getenv("EUFY_CAPTURE_TIME");
    if(!mode)return;
    int home=!strcmp(mode,"video-probe-v2");
    if(!home&&strcmp(mode,"rtsp-probe-v2"))return;
    char executable[128];int length=readlink("/proc/self/exe",executable,sizeof(executable)-1);
    if(length<0 || length>=(int)sizeof(executable)-1)_exit(94);
    executable[length]=0;
    /* LD_PRELOAD and mode are inherited by native system()/popen() helpers.
     * Rejecting those executables kills ordinary shell/network checks. Match
     * audio_dispatch48: do nothing outside the exact native camera process. */
    if(strcmp(executable,"/system/bin/home_security"))return;
    if(!mapped())_exit(94);
    const struct capture_ops ops={exclusive,read_word,write_word,protect,flush,0};
#define CAPTURE_INSTALL_SITE(a,b,c,d,e,target) {a,{b,c,d,e},(uint32_t)(uintptr_t)target},
    const struct capture_hook hooks[]={CAPTURE_TIME_SITES(CAPTURE_INSTALL_SITE)};
#undef CAPTURE_INSTALL_SITE
    enum capture_install_result result=capture_install(&ops,capture_guards,CAPTURE_GUARDS_COUNT,hooks,home?5:2);
    if(result!=CAPTURE_APPLIED) {
        static const char error[]="capture-time probe rejected; camera process stopped before startup\n";
        write(2,error,sizeof(error)-1);_exit(result==CAPTURE_FATAL?96:95);
    }
    eufy_capture_homekit_enabled=(uint32_t)home;
    static const char video[]="{\"capture_time_probe\":\"video-v2\",\"installed_before_workers\":true}\n";
    static const char rtsp[]="{\"capture_time_probe\":\"rtsp-v2\",\"installed_before_workers\":true}\n";
    if(home)write(1,video,sizeof(video)-1);else write(1,rtsp,sizeof(rtsp)-1);
}
