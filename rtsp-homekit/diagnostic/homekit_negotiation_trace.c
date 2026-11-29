/* Temporary exact-firmware diagnostic. Records static log-site addresses and
 * five parsed audio bytes at one guarded rejection site. Never reads format
 * strings, variadic arguments, endpoints, session identifiers, keys or media.
 * Activated at process startup by a private root-owned flag; absent by default.
 * While active, replaces non-fault HAP text logging with bounded site receipts.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#ifdef __mips__
/* Vendor o32 libc declarations; this module is linked without a new libc. */
struct timespec {long tv_sec,tv_nsec;};
extern int clock_gettime(int,struct timespec *);
extern int snprintf(char *,size_t,const char *,...);
extern int open(const char *,int,...),close(int),mprotect(void *,size_t,int);
extern long read(int,void *,size_t),write(int,const void *,size_t);
extern int memcmp(const void *,const void *,size_t);
extern void *memcpy(void *,const void *,size_t);
#define O_RDONLY 0
#define O_WRONLY 1
#define O_CREAT 0400
#define O_EXCL 02000
#define O_NONBLOCK 0200
#define O_NOFOLLOW 0400000
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define CLOCK_MONOTONIC 1
#else
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <time.h>
#include <string.h>
#endif
extern int cacheflush(void *,int,int);
#ifndef NEGOTIATION_FLAG
#define NEGOTIATION_FLAG "/data/eufy-streaming/homekit-negotiation-trial"
#endif
#ifndef NEGOTIATION_LOG
#define NEGOTIATION_LOG "/tmp/eufy-homekit-negotiation.log"
#endif
static int trace_fd=-1;
static unsigned trace_count;
static int reject_fd=-1;
static unsigned reject_count;
static void trace_site(const void *category,const char *format,...) {
    (void)category;
    uintptr_t address=(uintptr_t)format;
    if(address<0x900000 || address>=0xa60000)return;
    unsigned sequence=__atomic_fetch_add(&trace_count,1,__ATOMIC_RELAXED);
    if(sequence>=4096)return;
    struct timespec now;
    if(clock_gettime(CLOCK_MONOTONIC,&now))return;
    char line[96];
    int n=snprintf(line,sizeof(line),"%u %lu.%03lu %08lx\n",sequence,
        (unsigned long)now.tv_sec,(unsigned long)now.tv_nsec/1000000,
        (unsigned long)address);
    if(n>0 && n<(int)sizeof(line))(void)write(trace_fd,line,(size_t)n);
}
/* The assembly entry supplies the unmodified native caller SP and return PC.
 * Only SelectedRTPWrite's exact unsupported-audio path permits scalar reads. */
void homekit_trace_with_origin(const void *category,const char *format,
                              uintptr_t caller_sp,uintptr_t return_pc) {
    trace_site(category,format);
    if((uintptr_t)format!=0x9cb4dc||return_pc!=0x6ab6a0||reject_fd<0)return;
#ifdef __mips__
    if(caller_sp<0x10000||caller_sp>0x7ffff000||(caller_sp&7))return;
#endif
    if(__atomic_fetch_add(&reject_count,1,__ATOMIC_RELAXED)>=32)return;
    const volatile unsigned char *frame=(const volatile unsigned char *)caller_sp;
    char line[160];
    int n=snprintf(line,sizeof(line),"{\"codec\":%u,\"channels\":%u,\"bitrate_mask\":%u,\"rate_mask\":%u,\"packet_ms\":%u}\n",
        frame[0x230],frame[0x235],frame[0x236],frame[0x237],frame[0x23c]);
    if(n>0&&n<(int)sizeof(line))(void)write(reject_fd,line,(size_t)n);
}
#ifdef __mips__
extern void homekit_trace_entry(void);
#else
static void homekit_trace_entry(void) {} /* Native-host flag/receipt tests only. */
#endif
int homekit_negotiation_init(void) {
    int fd=open(NEGOTIATION_FLAG,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return 0;
    /* Parent directory is root-only. O_NOFOLLOW rejects a redirected flag.
     * Avoid importing libc stat structures across the vendor/toolchain ABI. */
    char value[3];
    int valid=read(fd,value,sizeof(value))==2&&!memcmp(value,"1\n",2);
    close(fd);
    if(!valid)return -1;
    static const uintptr_t sites[]={0x6bbc80,0x6bbcbc,0x6bbcf8,0x6bbd3c};
    static const uint32_t expected[]={0x27bdffd0,0x27a20038,0xafa60038,0xafa7003c};
    for(unsigned i=0;i<4;i++)if(memcmp((void *)sites[i],expected,sizeof(expected)))return -1;
    static const uint32_t handler[]={0x3c1c00b4,0x27bdf578,0x279c0a90,0xafb30a70};
    const uint32_t guards[][2]={{0x6ad768,0x93a80230},{0x6ad76c,0x93a70235},
        {0x6ad770,0x93a60236},{0x6ad778,0x93a50237},
        {0x6ace20,0x3c0400a6},{0x6ace24,0x3c05009d},
        {0x6ace28,0x248494d4},{0x6ace2c,0x24a5b4dc},
        {0x6ab698,0x0320f809},{0x6ab69c,0},{0x6ac78c,0x93a6023c}};
    if(memcmp((void *)0x6ab3a0,handler,sizeof(handler)))return -1;
    for(unsigned i=0;i<sizeof(guards)/sizeof(guards[0]);i++)
        if(*(volatile uint32_t *)(uintptr_t)guards[i][0]!=guards[i][1])return -1;
    trace_fd=open(NEGOTIATION_LOG,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(trace_fd<0)return -1;
    reject_fd=open("/tmp/eufy-homekit-audio-reject.jsonl",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(reject_fd<0)return -1;
    if(mprotect((void *)0x6bb000,4096,PROT_READ|PROT_WRITE|PROT_EXEC))return -1;
    uintptr_t target=(uintptr_t)homekit_trace_entry;
    uint32_t jump[]={0x3c190000|(uint32_t)(target>>16),
        0x37390000|(uint32_t)(target&65535),0x03200008,0};
    for(unsigned i=0;i<4;i++)memcpy((void *)sites[i],jump,sizeof(jump));
    if(cacheflush((void *)0x6bb000,4096,3)||
       mprotect((void *)0x6bb000,4096,PROT_READ|PROT_EXEC))return -1;
    return 0;
}
