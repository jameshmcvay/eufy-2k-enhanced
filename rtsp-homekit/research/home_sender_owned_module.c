/* Private opt-in startup hook. Never install into a running multithreaded process. */
#include <stdint.h>
#include <stddef.h>
#include "../diagnostic/capture_time_loader.h"
#include "home_sender_owned_guards.h"
_Static_assert(sizeof(void *)==4,"MIPS o32 only");
extern char *getenv(const char *);
extern int strcmp(const char *,const char *),sscanf(const char *,const char *,...);
extern void *fopen(const char *,const char *);
extern char *fgets(char *,int,void *);
extern int fclose(void *),readlink(const char *,char *,unsigned);
extern int mprotect(void *,unsigned,int),cacheflush(void *,int,int);
extern long write(int,const void *,unsigned);
extern void _exit(int);
extern void home_sender_owned_entry(void);
uint32_t home_sender_owned_installed;
#ifdef EUFY_OWNED_READINESS
#define OWNED_SITE 0x48e1f4
#define OWNED_MODE "owned-readiness-v2"
#define OWNED_VERSION "v2"
#else
#define OWNED_SITE 0x48e25c
#define OWNED_MODE "owned-packet-v1"
#define OWNED_VERSION "v1"
#endif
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
        for(unsigned i=0;i<OWNED_GUARDS_COUNT;i++)
            if(owned_guards[i].address>=a &&
               (uint64_t)owned_guards[i].address+owned_guards[i].count*4<=b)matched|=1u<<i;
    }
    fclose(f);return matched==((1u<<OWNED_GUARDS_COUNT)-1);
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

__attribute__((constructor)) void home_sender_owned_init(void) {
 const char *mode=getenv("EUFY_HOME_SENDER");
 if(!mode||strcmp(mode,OWNED_MODE))return;
 char executable[128];int n=readlink("/proc/self/exe",executable,sizeof(executable)-1);
 if(n<0||n>=(int)sizeof(executable)-1)_exit(94);
 executable[n]=0;
 if(strcmp(executable,"/system/bin/home_security"))return;
 if(!mapped())_exit(94);
 const struct capture_ops ops={exclusive,read_word,write_word,protect,flush,0};
 const struct capture_hook hook={OWNED_SITE,OWNED_SITE_WORDS,(uint32_t)(uintptr_t)home_sender_owned_entry};
 enum capture_install_result r=capture_install_transfer(&ops,owned_guards,OWNED_GUARDS_COUNT,&hook,1,0);
 if(r!=CAPTURE_APPLIED)_exit(r==CAPTURE_FATAL?96:95);
 home_sender_owned_installed=1;
 static const char ready[]="{\"home_sender_owned\":\"" OWNED_VERSION "\",\"installed_before_workers\":true}\n";
 write(1,ready,sizeof(ready)-1);
}
