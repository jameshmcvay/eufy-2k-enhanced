/* Temporary native OTA watchdog handoff. NOT a streaming/boot component.
 * inspect reads only. arm redirects the next native main-loop feed to the
 * vendor's disable_wtd; verified native ioctl failure leaves its FD open.
 * A successful handoff must be followed promptly by update or normal reboot.
 * This helper never writes firmware, sets an OTA label or sends an ioctl.
 */
#define main legacy_live_patch_main
#include "live_patch.c"
#undef main
#include "update_watchdog.h"
#include <fcntl.h>

static const struct {uint32_t begin,end,hash;} wd_regions[]={
    {0x4720b0,0x47223c,0xe911edc6}, {0x479aec,0x479d00,0xc5e159a0}
};
static int read_word(int fd,uint32_t address,uint32_t *out){return pread(fd,out,4,address)==4?0:-1;}
static int inspect_wd(pid_t pid){
    char path[100];uint32_t fd,disabled,v;int stock=1,patched=1;
    snprintf(path,sizeof(path),"/proc/%ld/mem",(long)pid);int mem=open(path,O_RDONLY);if(mem<0)return 2;
    if(read_word(mem,0xa5902c,&fd)||read_word(mem,0xb38b7c,&disabled)){close(mem);return 2;}
    for(unsigned i=0;i<3;i++){
        if(read_word(mem,wd_words[i].address,&v)){close(mem);return 2;}
        stock&=v==wd_words[i].before;patched&=v==wd_words[i].after;
    }
    close(mem);
    printf("{\"pid\":%ld,\"stock_code\":%s,\"handoff_code\":%s,\"watchdog_fd\":%d,\"reopen_disabled\":%u,\"native_disable_confirmed\":%s}\n",
           (long)pid,stock?"true":"false",patched?"true":"false",(int32_t)fd,disabled,
           patched&&fd==0xffffffff&&disabled==1?"true":"false");
    return stock||patched?0:3;
}
int main(int argc,char **argv){
    if(argc!=3)return 2;
    char *end;long number=strtol(argv[1],&end,10);if(*end||number<=1||number>4194304)return 2;
    pid_t pid=number;if(identity(pid))return 2;
    if(!strcmp(argv[2],"inspect"))return inspect_wd(pid);
    int check_only=!strcmp(argv[2],"check");
    int arm=check_only||!strcmp(argv[2],"arm");if(!arm&&strcmp(argv[2],"restore-failed"))return 2;
    /* Never interfere with a vendor update already in progress. */
    int label=open("/userdata/user_info/ota_label",O_RDONLY);uint32_t label_value;
    if(label<0)return 2;
    ssize_t n=read(label,&label_value,4);close(label);if(n!=4||label_value)return 2;
    signal(SIGINT,signal_seen);signal(SIGTERM,signal_seen);signal(SIGHUP,signal_seen);
    count=0;interrupted=0;double started=now();deadline=started+3;
    int result=1,attempted=0;uint32_t v,fd,flag,before[3];
    if(freeze(pid)||identity(pid)||expired())goto done;
    if(peek(pid,0xa5902c,&fd)||fd<=2||fd>1024||peek(pid,0xb38b7c,&flag)||flag!=(arm?0u:1u))goto done;
    char path[100],target[100];snprintf(path,sizeof(path),"/proc/%ld/fd/%u",(long)pid,fd);
    n=readlink(path,target,sizeof(target)-1);if(n<0)goto done;target[n]=0;
    if(strcmp(target,"/dev/watchdog"))goto done;
    for(unsigned i=0;i<3;i++)if(peek(pid,wd_words[i].address,&before[i])||before[i]!=(arm?wd_words[i].before:wd_words[i].after))goto done;
    for(unsigned r=0;r<2;r++){
        uint32_t hash=2166136261u;
        for(uint32_t a=wd_regions[r].begin;a<wd_regions[r].end;a+=4){
            if(peek(pid,a,&v)||expired())goto done;
            for(unsigned i=0;i<3;i++)if(a==wd_words[i].address)v=wd_words[i].before;
            for(unsigned k=0;k<4;k++)hash=(hash^((v>>(8*k))&255))*16777619u;
        }
        if(hash!=wd_regions[r].hash)goto done;
    }
    /* Refuse any thread executing/returning into the changed functions. */
    for(int i=0;i<count;i++){
        uint32_t regs[3];const unsigned ids[]={64,31,29};
        for(unsigned k=0;k<3;k++){errno=0;long value=ptrace(PTRACE_PEEKUSER,tids[i],(void*)(uintptr_t)ids[k],0);if(errno)goto done;regs[k]=(uint32_t)value;}
        if(regs[2]<0x10000||regs[2]>0x7ffff000||(regs[2]&3))goto done;
        for(int j=-2;j<192;j++){
            if(j<0)v=regs[j+2];else if(peek(pid,regs[2]+j*4,&v))break;
            if((v>=0x4720b0&&v<0x47223c)||(v>=0x479b8c&&v<0x479c88))goto done;
        }
    }
    if(check_only){result=0;goto done;}
    for(unsigned i=0;i<3;i++){
        if(expired())goto rollback;attempted=i+1;
        if(poke(pid,wd_words[i].address,arm?wd_words[i].after:wd_words[i].before))goto rollback;
    }
    if(!arm&&poke(pid,0xb38b7c,0))goto rollback;
    result=0;goto done;
rollback:
    for(int i=attempted-1;i>=0;i--)if(poke(pid,wd_words[i].address,before[i]))result=3;
done:
    if(thaw())result=4;
    printf("{\"watchdog_action\":\"%s\",\"result\":%d,\"pause_ms\":%.1f,\"firmware_written\":false}\n",argv[2],result,(now()-started)*1000);
    return result;
}
