/* Pre-worker RTSP credential restoration. The vendor caller otherwise sends
 * credentials once per home_security lifetime, not once per RTSP lifetime.
 * Enabled only for the prepared custom streaming profile; stock bootstrap
 * retains the vendor initialization path. Invalid/disabled NAS fails closed. */
#include <stdint.h>
#include "rtsp_startup_auth_config.h"
typedef void FILE;
extern char *getenv(const char *);
extern int readlink(const char *,char *,unsigned);
extern void *malloc(unsigned);extern void free(void *);
extern FILE *fopen(const char *,const char *);
extern unsigned fread(void *,unsigned,unsigned,FILE *);
extern int fgetc(FILE *),ferror(FILE *),fclose(FILE *);
extern int memcmp(const void *,const void *,unsigned);
extern void *mmap(void *,unsigned,int,int,int,long);
extern int mprotect(void *,unsigned,int);extern void _exit(int);
#define EOF (-1)
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_PRIVATE 2
#define MAP_ANONYMOUS 0x800
#define MAP_FAILED ((void *)-1)
extern int cacheflush(void *,int,int);
extern int usleep(unsigned);
static struct rtsp_startup_auth saved;
static int (*native_init)(void *,int);
static void (*native_mode)(void);
static unsigned mode_ready;
static void initialize_mode(void) {
    native_mode();
    /* Match the standard NAS IPC handler, after its HB/AES initialization.
     * Publish readiness only after those settings are restored. */
    *(volatile unsigned char *)0x4445d3=0;
    ((void (*)(void))0x402158)();
    __atomic_store_n(&mode_ready,1,__ATOMIC_RELEASE);
}
static int initialize(void *server,int ignored) {
    (void)ignored;
    if(!server)_exit(94);
    /* The server thread has not entered its accept loop yet. Retain native
     * realm/nonce/cache initialization, then replace its default credentials. */
    unsigned tries=0;
    while(!__atomic_load_n(&mode_ready,__ATOMIC_ACQUIRE)){
        if(tries++==50)_exit(94);
        usleep(100000);
    }
    int result=native_init(server,saved.mode);
    if(result)_exit(94);
    memcpy((char *)server+8,saved.user,32);
    memcpy((char *)server+40,saved.password,32);
    return result;
}
__attribute__((constructor)) void rtsp_startup_auth_init(void) {
    const char *enable=getenv("EUFY_RTSP_STARTUP_AUTH");
    if(!enable||strcmp(enable,"1"))return;
    char exe[128];int n=readlink("/proc/self/exe",exe,sizeof(exe)-1);
    if(n<0)_exit(94);
    exe[n]=0;if(strcmp(exe,"/system/bin/pushMuxer"))_exit(94);
    const uint32_t expected[]={0x27bdffc8,0xafbf0034,0xafbe0030,0x03a0f021};
    uint32_t *entry=(uint32_t *)0x424ab0;
    if(memcmp(entry,expected,sizeof(expected)))_exit(94);
    const uint32_t mode_words[]={0x27bdfeb0,0xafbf014c,0xafbe0148,0xafb20144};
    const uint32_t aes_words[]={0x27bdfff8,0xafbe0004,0x03a0f021,0x3c020044,0x244245d0,0xac4000a8};
    if(memcmp((void *)0x40e4fc,mode_words,sizeof(mode_words))||
       memcmp((void *)0x402158,aes_words,sizeof(aes_words)))_exit(94);
    char *buffer=malloc(65537);if(!buffer)_exit(94);
    FILE *f=fopen("/userdata/user_info/record.ini","r");if(!f)_exit(94);
    size_t size=fread(buffer,1,65536,f);int extra=fgetc(f),bad=ferror(f);fclose(f);
    buffer[size]=0;
    if(bad||extra!=EOF||rtsp_startup_parse(buffer,size,&saved)||!saved.enabled)_exit(94);
    for(size_t i=0;i<=size;i++)((volatile char *)buffer)[i]=0;
    free(buffer);
    uint32_t *trampoline=mmap(0,4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(trampoline==MAP_FAILED)_exit(94);
    memcpy(trampoline,expected,sizeof(expected));
    trampoline[4]=0x3c190042;trampoline[5]=0x37394ac0;trampoline[6]=0x03200008;trampoline[7]=0;
    memcpy(trampoline+16,mode_words,sizeof(mode_words));
    trampoline[20]=0x3c190040;trampoline[21]=0x3739e50c;trampoline[22]=0x03200008;trampoline[23]=0;
    native_mode=(void (*)(void))(trampoline+16);
    if(cacheflush(trampoline,96,3)||mprotect(trampoline,4096,PROT_READ|PROT_EXEC))_exit(94);
    native_init=(int (*)(void *,int))trampoline;
    if(mprotect((void *)0x424000,4096,PROT_READ|PROT_WRITE|PROT_EXEC))_exit(94);
    if(mprotect((void *)0x40e000,4096,PROT_READ|PROT_WRITE|PROT_EXEC))_exit(94);
    uint32_t *mode_entry=(uint32_t *)0x40e4fc;
    uintptr_t destination=(uintptr_t)initialize_mode;
    mode_entry[0]=0x3c190000|(destination>>16);mode_entry[1]=0x37390000|(destination&65535);mode_entry[2]=0x03200008;mode_entry[3]=0;
    if(cacheflush((void *)0x40e000,4096,3)||mprotect((void *)0x40e000,4096,PROT_READ|PROT_EXEC))_exit(94);
    destination=(uintptr_t)initialize;
    entry[0]=0x3c190000|(destination>>16);entry[1]=0x37390000|(destination&65535);entry[2]=0x03200008;entry[3]=0;
    if(cacheflush((void *)0x424000,4096,3)||mprotect((void *)0x424000,4096,PROT_READ|PROT_EXEC))_exit(94);
}
