/* Camera side of homekit_talk.c: memory, clock and status file. */
#include "homekit_talk.h"
struct talk_timespec {long tv_sec,tv_nsec;};
extern int mprotect(void *,unsigned,int);extern int cacheflush(void *,int,int);
extern void *mmap(void *,unsigned,int,int,int,long);extern int clock_gettime(int,struct talk_timespec *);
extern int snprintf(char *,unsigned,const char *,...);extern int open(const char *,int,...);
extern long write(int,const void *,unsigned);extern int close(int);

static int talk_read(void *c,uint32_t a,uint32_t *v){(void)c;*v=*(volatile uint32_t *)(uintptr_t)a;return 0;}
static int talk_write(void *c,uint32_t a,uint32_t v){(void)c;*(volatile uint32_t *)(uintptr_t)a=v;return 0;}
static int talk_protect(void *c,uint32_t a,int p){(void)c;return mprotect((void *)(uintptr_t)a,4096,p);}
static int talk_flush(void *c,uint32_t a,unsigned n){(void)c;return cacheflush((void *)(uintptr_t)a,(int)n,3);}
static uint32_t talk_map(void *c,uint32_t hint) {
    (void)c;
    /* MAP_PRIVATE|MAP_ANONYMOUS on MIPS; a hint, so the result is checked. */
    void *p=mmap((void *)(uintptr_t)hint,4096,3,0x802,-1,0);
    return p==(void *)-1?0:(uint32_t)(uintptr_t)p;
}
const struct talk_ops talk_camera_ops={talk_read,talk_write,talk_protect,talk_flush,talk_map,0};

uint64_t talk_now_ms(void) {
    struct talk_timespec t;
    if(clock_gettime(1,&t))return 0;
    return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;
}

void talk_report(const struct talk_stats *s) {
    char text[256];
    int n=snprintf(text,sizeof text,"{\"mode\":%u,\"payloads\":%u,\"bytes\":%u,\"played\":%u,\"skipped\":%u,\"amplifier\":%u,"
                   "\"decoded\":%u,\"errors\":%u}\n",s->mode,s->payloads,s->bytes,s->played,s->skipped,s->amplifier,s->decoded,s->errors);
    if(n<=0||n>=(int)sizeof text)return;
    /* O_WRONLY|O_CREAT|O_TRUNC on MIPS. */
    int fd=open("/tmp/eufy-homekit-talk.json",0x301,0644);
    if(fd<0)return;
    write(fd,text,(unsigned)n);close(fd);
}
