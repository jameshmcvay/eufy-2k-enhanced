/* Exact T8410 2.3.2.4 process-only experiment; never writes firmware files.
 * PTRACE_POKETEXT uses the kernel's instruction-cache-aware write path.
 * Freeze every thread, validate all original instructions and delay slots,
 * write guarded aligned words, read back, then detach all threads.
 * apply/restore cover only the three NAS-gating instructions. Width modes
 * are separate diagnostic changes; reboot clears ALL process changes.
 * A reboot discards the changes. No injected calls or register changes.
 */
#define _GNU_SOURCE
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <sys/msg.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

_Static_assert(sizeof(long)==4, "MIPS o32 only");
static const uintptr_t addresses[]={0x4ca264,0x4caafc,0x4f9910};
static const uint32_t original[]={0x0c139efe,0x0c139efe,0x14400003};
/* Override HAL physical channel in the call delay slot, preserving logical
 * HomeKit stream IDs. These routing words alone do not arbitrate shared
 * encoder settings; shared1080 adds the separate queue policy below.
 * These six words must be applied/restored together. */
static const uintptr_t route_addr[]={0x486d50,0x487104,0x488e10,0x489544,0x489064,0x48927c};
static const uint32_t route_call[]={0x0c185bba,0x0c185c3a,0x0c185762,0x0c185762,0x0c184fe7,0x0c184fe7};
static const uint32_t route_word[]={0x24060001,0x24060001,0x24040001,0x24040001,0x24040001,0x24040001};
/* Primary-session initialization only. Map quality 7 to preference 9;
 * preserve every other quality. Reuse a logging-only block for space. */
static const uint32_t auto_before[]={0x00401821,0x3c020130,0x2442b774,0xac430354,
    0x24040004,0x00002821,0x0c137127,0x00000000};
static const uint32_t auto_after[]={0x2443fff9,0x24040009,0x0083100a,0x3c030130,
    0xac62bac8,0x24020000,0x00000000,0x00000000};
static const uint32_t promotion_rate_stock=0x24020384;
static const uint32_t promotion_rate_1500=0x240205dc;
/* 1296p hardware/live-view probe only: channel 1 quality 9 is enlarged.
 * The sender recognizes 2304x1296 as the existing top-quality enum. No
 * capabilities are changed; this does NOT implement 1296p HSV negotiation.
 * The recognizer omits only null-argument logging, retaining its error return.
 */
static const uint32_t size1296_before[]={
    0x3c020118,0x8c448d38,0x3c0300b3,0x8fc20030,
    0x24635e9c,0x00021080,0x00022880,0x00a21023,
    0x00621021,0x8c430004,0x8fc20040,0x00021080,
    0x000228c0,0x00a21023,0x00821021,0xac430028,
    0x3c020118,0x8c448d38,0x3c0500b3,0x8fc20030,
    0x00021080,0x00021880,0x00621823,0x24a25e9c,
    0x00621021,0x8c430008,0x8fc20040,0x00021080,
    0x000228c0,0x00a21023,0x00821021,0xac43002c
};
static const uint32_t size1296_after[]={
    0x3c020118,0x8c448d38,0x8fc20040,0x000218c0,
    0x00621823,0x00031880,0x00832021,0x3c0300b3,
    0x24635e9c,0x8fc20030,0x00022840,0x00a22821,
    0x00052880,0x00651821,0x8c650008,0x8c630004,
    0x8fc20040,0x2442ffff,0x14400007,0x00000000,
    0x8fc20030,0x2442fff7,0x14400003,0x00000000,
    0x24030900,0x24050510,0xac830028,0xac85002c,
    0x00000000,0x00000000,0x00000000,0x00000000
};
static const uint32_t type1296_before[]={
    0x2402ffff,0xafc20038,0x8fc2002c,0x1440001d,
    0x00000000,0x24040001,0x00002821,0x0c137127,
    0x00000000,0x10400014,0x00000000,0x0c137111,
    0x00000000,0x10400010,0x00000000,0x24020469,
    0xafa20010,0x24020064,0xafa20014,0x3c020091,
    0x24428220,0xafa20018,0x3c020091,0x24448010,
    0x2405001c,0x3c020091,0x24469254,0x24070017,
    0x0c291f98,0x00000000,0x2402ffff,0x100000a0,
    0x00000000,0x8fc30034,0x24020780,0x1462000d,
    0x00000000,0x8fc30030,0x24020438,0x14620009,
    0x00000000
};
static const uint32_t type1296_after[]={
    0x2402ffff,0xafc20038,0x8fc2002c,0x104000bc,
    0x2402ffff,0x8fc30034,0x24020900,0x14620004,
    0x8fc30030,0x24020510,0x1062001e,0x00000000,
    0x8fc30034,0x24020780,0x14620022,0x00000000,
    0x8fc30030,0x24020438,0x1462001e,0x00000000,
    0x10000014,0x00000000,0x00000000,0x00000000,
    0x00000000,0x00000000,0x00000000,0x00000000,
    0x00000000,0x00000000,0x00000000,0x00000000,
    0x00000000,0x00000000,0x00000000,0x00000000,
    0x00000000,0x00000000,0x00000000,0x00000000,
    0x00000000
};

/* Central queue policy: physical channel 1 stays 1080p/24/2000 while
 * selected HSV is 1080p; idle-recording live qualities 7/9 also use it.
 * Other channels and other selected recording dimensions are unchanged.
 * Replaces only queue assembly/send and omits its failure log. */
static const uint32_t shared1080_before[]={
    0x24020065,0xafc2003c,0x8fc20034,0xafc20040,0x8fc20030,0xafc20048,
    0x8fc2002c,0xafc20050,0x8fc20028,0xafc20044,0x3c0200b3,0x8c435e80,
    0x27c2003c,0x00602021,0x00402821,0x24060024,0x00003821,0x0c2917b8,
    0x00000000,0x00401821,0x2402ffff,0x14620020,0x00000000,0x24040001,
    0x00002821,0x0c137127,0x00000000,0x10400017,0x00000000,0x0c137111,
    0x00000000,0x10400013,0x00000000,0x3c0200b3,0x8c425e80,0x2403171f,
    0xafa30010,0x24030064,0xafa30014,0x3c03009a,0x24637ef4,0xafa30018,
    0xafa2001c,0x3c02009a,0x244466ac,0x24050031,0x3c02009b,0x24468078,
    0x2407001d,0x0c291f98,0x00000000,0x2402ffff,0x10000002,0x00000000
};
static const uint32_t shared1080_after[]={
    0x24020065,0xafc2003c,0x8fc20034,0xafc20040,0x8fc20030,0xafc20048,
    0x8fc2002c,0xafc20050,0x8fc20028,0xafc20044,0x8fc30040,0x24020001,
    0x14620020,0x00000000,0x3c0200b4,0x8c4291d4,0x1040000f,0x00000000,
    0x3c0400b4,0x8c849748,0x10800018,0x00000000,0x9483019a,0x24020780,
    0x14620014,0x00000000,0x9483019c,0x24020438,0x14620010,0x00000000,
    0x10000008,0x00000000,0x8fc30048,0x2462fff9,0x10400004,0x00000000,
    0x2462fff7,0x14400007,0x00000000,0x24020009,0xafc20048,0x240207d0,
    0xafc20044,0x24020018,0xafc20050,0x3c0200b3,0x8c445e80,0x27c5003c,
    0x24060024,0x24070000,0x0c2917b8,0x00000000,0x10000002,0x00000000
};

/* Recorder-runtime 1296p promotion; saved/controller config stays unchanged.
 * Only 1920x1080 is promoted before buffer selection and MP4 config creation.
 * The original startup informational log is omitted to host the guarded code. */
static const uint32_t hsv1296_start_before[]={
    0x24040004,0x00002821,0x0c137127,0x00000000,0x10400017,0x00000000,
    0x0c137111,0x00000000,0x10400013,0x00000000,0x240203a6,0xafa20010,
    0x24020028,0xafa20014,0x3c020091,0x2442161c,0xafa20018,0x3c020091,
    0x244227bc,0xafa2001c,0x3c020091,0x24441454,0x24050027,0x3c020091,
    0x244627bc,0x2407001f,0x0c291f98,0x00000000
};
static const uint32_t hsv1296_start_after[]={
    0x081300ea,0x00000000,0x97c200cc,0x24030780,0x14430009,0x00000000,
    0x97c200ce,0x24030438,0x14430005,0x00000000,0x24020900,0xa7c200cc,
    0x24020510,0xa7c200ce,0x0813013e,0x00000000,0x00000000,0x00000000,
    0x00000000,0x00000000,0x00000000,0x00000000,0x00000000,0x00000000,
    0x00000000,0x00000000,0x00000000,0x00000000
};
static pid_t tids[512];
static int count;
static volatile sig_atomic_t interrupted;
static double deadline;

static double now(void) {
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t))_exit(90);
    return t.tv_sec+t.tv_nsec/1e9;
}
static void signal_seen(int sig){interrupted=sig;}
static int expired(void){return interrupted || now()>deadline;}
static int already(pid_t tid){for(int i=0;i<count;i++)if(tids[i]==tid)return 1;return 0;}
static int identity(pid_t pid){
    char path[80],buf[256];
    snprintf(path,sizeof(path),"/proc/%ld/exe",(long)pid);
    ssize_t n=readlink(path,buf,sizeof(buf)-1);
    if(n<0)return -1;
    buf[n]=0;
    return strcmp(buf,"/system/bin/home_security") ? -1:0;
}
static int freeze(pid_t pid){
    char path[80];snprintf(path,sizeof(path),"/proc/%ld/task",(long)pid);
    for(int pass=0;pass<8;pass++){
        DIR *d=opendir(path);if(!d)return -1;
        int added=0;struct dirent *e;
        while((e=readdir(d))){
            char *end;long value=strtol(e->d_name,&end,10);
            if(*end||value<=0||already((pid_t)value))continue;
            if(count==512||expired()){closedir(d);return -1;}
            pid_t tid=(pid_t)value;
            if(ptrace(PTRACE_ATTACH,tid,0,0)){closedir(d);return -1;}
            tids[count++]=tid;added++;
            int status;pid_t result;
            do {
                result=waitpid(tid,&status,__WALL|WNOHANG);
                if(result==tid)break;
                if(result<0||expired()){closedir(d);return -1;}
                usleep(1000);
            }while(1);
            if(!WIFSTOPPED(status)||WSTOPSIG(status)!=SIGSTOP){closedir(d);return -1;}
        }
        closedir(d);
        if(!added)return count>0?0:-1;
    }
    return -1;
}
static int peek(pid_t pid,uintptr_t address,uint32_t *value){
    errno=0;long result=ptrace(PTRACE_PEEKTEXT,pid,(void*)address,0);
    if(errno)return -1;
    *value=(uint32_t)result;return 0;
}
static int poke(pid_t pid,uintptr_t address,uint32_t value){
    if(ptrace(PTRACE_POKETEXT,pid,(void*)address,(void*)(uintptr_t)value))return -1;
    uint32_t actual;
    return peek(pid,address,&actual)||actual!=value ? -1:0;
}
static int thaw(void){
    int result=0;
    for(int i=count-1;i>=0;i--){
        if(ptrace(PTRACE_DETACH,tids[i],0,0)&&errno!=ESRCH)result=-1;
    }
    return result;
}
int main(int argc,char **argv){
    if(argc!=3){fprintf(stderr,"usage: live_patch PID inspect|apply|restore|sync-width|width720|advertise1080|advertise-restore|separate|separate-restore|main1080|rate720-requested|rate720-stock|rate720-1000|prefer1080|prefer720|auto1080|auto1080-restore|rate1080-1500|rate1080-stock|probe1296|probe1296-restore|shared1080|shared1080-restore|hsv1296|hsv1296-restore|hsv1296-fps20|hsv1296-fps24|detail-rate4000|detail-rate1999|nas-restart-retry|nas-restart-retry-restore\n");return 2;}
    char *end;long number=strtol(argv[1],&end,10);
    if(*end||number<=1||number>4194304)return 2;
    pid_t pid=(pid_t)number;
    int mode=!strcmp(argv[2],"inspect")?0:!strcmp(argv[2],"apply")?1:!strcmp(argv[2],"restore")?2:!strcmp(argv[2],"sync-width")?3:!strcmp(argv[2],"width720")?4:!strcmp(argv[2],"advertise1080")?5:!strcmp(argv[2],"advertise-restore")?6:!strcmp(argv[2],"separate")?7:!strcmp(argv[2],"separate-restore")?8:!strcmp(argv[2],"main1080")?9:!strcmp(argv[2],"rate720-requested")?10:!strcmp(argv[2],"rate720-stock")?11:!strcmp(argv[2],"rate720-1000")?12:!strcmp(argv[2],"prefer1080")?13:!strcmp(argv[2],"prefer720")?14:!strcmp(argv[2],"auto1080")?15:!strcmp(argv[2],"auto1080-restore")?16:-1;
    if(!strcmp(argv[2],"rate1080-1500"))mode=17;
    if(!strcmp(argv[2],"rate1080-stock"))mode=18;
    if(!strcmp(argv[2],"probe1296"))mode=19;
    if(!strcmp(argv[2],"probe1296-restore"))mode=20;
    if(!strcmp(argv[2],"shared1080"))mode=21;
    if(!strcmp(argv[2],"shared1080-restore"))mode=22;
    if(!strcmp(argv[2],"hsv1296"))mode=23;
    if(!strcmp(argv[2],"hsv1296-restore"))mode=24;
    if(!strcmp(argv[2],"hsv1296-fps20"))mode=25;
    if(!strcmp(argv[2],"hsv1296-fps24"))mode=26;
    if(!strcmp(argv[2],"detail-rate4000"))mode=27;
    if(!strcmp(argv[2],"detail-rate1999"))mode=28;
    if(!strcmp(argv[2],"nas-restart-retry"))mode=29;
    if(!strcmp(argv[2],"nas-restart-retry-restore"))mode=30;
    if(mode<0||identity(pid))return 2;
    signal(SIGINT,signal_seen);signal(SIGTERM,signal_seen);signal(SIGHUP,signal_seen);
    double started=now();deadline=started+3;
    uint32_t before[3]={0},hk=0,nas_enable=0,nas_type=0,camera_on=0,nas_state=0,hb3_flags=0;int result=1,writes=0,config_read=0,send_queue=-1;
    uint32_t request_channel=0,request_rate=1000,request_quality=9,request_fps=24;
    if(freeze(pid)||identity(pid)||expired())goto cleanup;
    if(mode==29||mode==30){
        /* Notification-only retry reset, guarded against the exact vendor block.
         * unlink delay slot resets the local modulo-ten retry counter. */
        const uintptr_t sites[]={0x4f9790,0x4f97a0,0x4f97a8,0x4f97ac,0x4f983c,0x4f9840};
        const uint32_t expected[]={0x14400007,0x0c291b70,0x3c02010b,0xa0403668,0x8fc2003c,0x10400005};
        uint32_t current;
        for(unsigned i=0;i<sizeof(sites)/sizeof(sites[0]);i++)
            if(peek(pid,sites[i],&current)||current!=expected[i])goto cleanup;
        uint32_t from=mode==29?0:0xafc0003c,to=mode==29?0xafc0003c:0;
        if(peek(pid,0x4f97a4,&current)||current!=from||expired())goto cleanup;
        if(poke(pid,0x4f97a4,to)){
            if(poke(pid,0x4f97a4,from))result=3;
            goto cleanup;
        }
        result=0;goto cleanup;
    }
    int stock=1,patched=1;
    for(int i=0;i<3;i++){
        uint32_t delay;
        if(peek(pid,addresses[i],&before[i])||peek(pid,addresses[i]+4,&delay)||delay)goto cleanup;
        stock&=before[i]==original[i];patched&=before[i]==0;
    }
    if((!stock&&!patched)||peek(pid,0x11758e0,&hk))goto cleanup;
    /* Only the live-stream lists: HK Secure Video recording lists are separate.
     * Terminate each list after its existing 1920x1080@30 entry. This changes
     * capabilities, not the encoder, and does not invalidate controller caches.
     * Guard the complete pointer chain and adjacent entries before any write.
     */
    const uintptr_t guard_addr[]={0x9105c8,0xa593f4,0xa593f8,0x910b34,0x910b44,
        0xa593a8,0xa593b8,0x910880,0x91088c,0xa592d0,0xa592fc,
        0xa592d8,0xa59304,0x910800,0x910804};
    const uint32_t guard_val[]={0xa593f4,0x910b34,0x910b44,0xa593a8,0xa593b8,
        0x910878,0x910884,0xa592d0,0xa592fc,0x910800,0x910800,
        0x91080c,0x91080c,0x04380780,0x0500001e};
    for(unsigned i=0;i<sizeof(guard_addr)/sizeof(guard_addr[0]);i++){
        uint32_t value;
        if(peek(pid,guard_addr[i],&value)||value!=guard_val[i])goto cleanup;
    }
    const uintptr_t ads[]={0xa592d4,0xa59300};
    uint32_t ad_before[2],width_instruction;
    if(peek(pid,ads[0],&ad_before[0])||peek(pid,ads[1],&ad_before[1])||
       peek(pid,0x5bda04,&width_instruction))goto cleanup;
    int ad_stock=ad_before[0]==0x910806&&ad_before[1]==0x910806;
    int ad_1080=ad_before[0]==0&&ad_before[1]==0;
    if(!ad_stock&&!ad_1080)goto cleanup;
    printf("{\"advertisement_1080_only\":%s,\"nas_width_instruction\":\"%08x\"}\n",ad_1080?"true":"false",width_instruction);
    if(mode==5||mode==6){
        if((mode==5&&(!ad_stock||!stock||width_instruction!=0x24030780))||
           (mode==6&&!ad_1080)||(hk&255)!=1||expired())goto cleanup;
        int attempted=0,failed=0;
        for(int i=0;i<2;i++){
            if(expired()){failed=1;break;}
            attempted=i+1;
            if(poke(pid,ads[i],mode==5?0:0x910806)){failed=1;break;}
        }
        if(failed){
            for(int i=attempted-1;i>=0;i--)if(poke(pid,ads[i],ad_before[i]))result=3;
        }else result=0;
        goto cleanup;
    }
    if(peek(pid,0x12fc134,&nas_enable)||peek(pid,0x12fc138,&nas_type)||
       peek(pid,0xa59a60,&camera_on)||peek(pid,0x10b3668,&nas_state)||
       peek(pid,0x11761b0,&hb3_flags))goto cleanup;
    config_read=1;
    uint32_t hal=0,width=0,height=0,wanted=0,active=0,channel=0,kind=0;
    if(peek(pid,0x1178d38,&hal)||hal<0x10000||hal>=0x80000000||
       peek(pid,hal+0x28,&width)||peek(pid,hal+0x2c,&height)||
       peek(pid,0xa5c450+0x4b6a0,&wanted)||peek(pid,0xa5c450,&active)||
       peek(pid,0xa5c454,&channel)||peek(pid,0xa5c450+0x4b69c,&kind))goto cleanup;
    printf("{\"encoder_width\":%u,\"encoder_height\":%u,\"rtsp_expected_width\":%u,\"context_active\":%u,\"context_channel\":%u,\"context_kind\":%u}\n",width,height,wanted,active,channel,kind);
    uint32_t route_before[6],queue=0;
    int route_stock=1,route_separate=1;
    for(int i=0;i<6;i++){
        uint32_t call;
        if(peek(pid,route_addr[i]-4,&call)||call!=route_call[i]||
           peek(pid,route_addr[i],&route_before[i]))goto cleanup;
        route_stock&=route_before[i]==0;
        route_separate&=route_before[i]==route_word[i];
    }
    if((!route_stock&&!route_separate)||peek(pid,0xb35e80,&queue))goto cleanup;
    printf("{\"homekit_on_channel1\":%s,\"hal_queue_id\":%u}\n",route_separate?"true":"false",queue);
    if(mode==27||mode==28){
        /* Rate-only experiment on the exact bundled 1296p/25 profile.
         * Channel 0 and all dimensions stay unchanged. Reboot restores the
         * bundled 1999 kbps policy. Reversing this operation also queues it. */
        uint32_t from=mode==27?1999:4000,to=mode==27?4000:1999,value;
        uint32_t limit_from=mode==27?2001:4001,limit_to=mode==27?4001:2001;
        if(!route_separate||!patched||!ad_stock||(hk&255)!=1||
           width!=1920||height!=1080||queue>0x7fffffff||expired())goto cleanup;
        struct msqid_ds queue_info;
        if(msgctl((int)queue,IPC_STAT,&queue_info)||queue_info.msg_qnum)goto cleanup;
        for(int i=0;i<54;i++){
            uint32_t expected=shared1080_after[i];
            if(i==23)expected=0x24020900;
            if(i==27)expected=0x24020510;
            if(i==41)expected=0x24020000|from;
            if(i==43)expected=0x24020019;
            if(peek(pid,0x615ddc+i*4,&value)||value!=expected)goto cleanup;
        }
        if(peek(pid,0x609f50,&value)||value!=(0x2c420000|limit_from)||
           peek(pid,hal+0x28+28,&value)||value!=2304||
           peek(pid,hal+0x2c+28,&value)||value!=1296||
           peek(pid,0xb35e98,&value)||value!=25||
           peek(pid,hal+0x3c+28,&value)||value!=from)goto cleanup;
        const uint32_t ranges[][2]={{0x609ef0,0x60a900},{0x615624,0x615944},{0x615d88,0x615eec}};
        for(int i=0;i<count;i++){
            uint32_t regs[3];const unsigned ids[]={64,31,29};
            for(int k=0;k<3;k++){
                errno=0;long v=ptrace(PTRACE_PEEKUSER,tids[i],(void*)(uintptr_t)ids[k],0);
                if(errno)goto cleanup;regs[k]=(uint32_t)v;
            }
            if(regs[2]<0x10000||regs[2]>0x7ffff000)goto cleanup;
            for(int j=-2;j<256;j++){
                if(j<0)value=regs[j+2];else if(peek(pid,regs[2]+j*4,&value))break;
                for(unsigned k=0;k<sizeof(ranges)/sizeof(ranges[0]);k++)
                    if(value>=ranges[k][0]&&value<ranges[k][1])goto cleanup;
            }
        }
        const uintptr_t sites[]={0x609f50,0x615e80};
        const uint32_t old[]={0x2c420000|limit_from,0x24020000|from};
        const uint32_t next[]={0x2c420000|limit_to,0x24020000|to};
        int attempted=0,failed=0;
        for(int i=0;i<2;i++){
            if(expired()){failed=1;break;}
            attempted=i+1;if(poke(pid,sites[i],next[i])){failed=1;break;}
        }
        if(failed){for(int i=attempted-1;i>=0;i--)if(poke(pid,sites[i],old[i]))result=3;}
        else{result=0;send_queue=(int)queue;request_channel=1;request_rate=to;request_fps=25;}
        printf("{\"homekit_rate_kbps\":%u,\"survives_reboot\":false,\"hardware_verified\":false}\n",to);
        goto cleanup;
    }
    if(mode==25||mode==26){
        uint32_t value,recorder,streams,flags0,flags1;
        uint32_t from=mode==25?24:20,to=mode==25?20:24;
        if(!route_separate||!patched||!ad_stock||(hk&255)!=1||width!=1920||height!=1080||
           queue>0x7fffffff||peek(pid,0x609f50,&value)||value!=0x2c4207d1||
           peek(pid,0xb391d4,&value)||value||
           peek(pid,0xb39748,&recorder)||recorder<0x10000||recorder>0x7fff0000||(recorder&3)||
           peek(pid,recorder+0xd8,&value)||(value&255)||
           peek(pid,0x12fba60,&value)||((value>>16)&255)||
           peek(pid,0xb3972c,&streams)||streams<0x10000||streams>0x7fff0000||(streams&3)||
           peek(pid,streams,&flags0)||peek(pid,streams+0x718,&flags1)||((flags0|flags1)&2))goto cleanup;
        for(int i=0;i<32;i++)if(peek(pid,0x615828+i*4,&value)||value!=size1296_after[i])goto cleanup;
        for(int i=0;i<41;i++)if(peek(pid,0x48a290+i*4,&value)||value!=type1296_after[i])goto cleanup;
        for(int i=0;i<28;i++)if(peek(pid,0x4c0338+i*4,&value)||value!=hsv1296_start_after[i])goto cleanup;
        if(peek(pid,0x4c0474,&value)||value!=0x1040ffb2)goto cleanup;
        for(int i=0;i<54;i++){
            uint32_t expected_word=shared1080_after[i];
            if(i==23)expected_word=0x24020900;
            if(i==27)expected_word=0x24020510;
            if(i==41)expected_word=0x240207cf;
            if(i==43)expected_word=0x24020000|from;
            if(peek(pid,0x615ddc+i*4,&value)||value!=expected_word)goto cleanup;
        }
        for(int i=0;i<count;i++){
            uint32_t regs[3];const unsigned ids[]={64,31,29};
            for(int k=0;k<3;k++){
                errno=0;long r=ptrace(PTRACE_PEEKUSER,tids[i],(void*)(uintptr_t)ids[k],0);
                if(errno)goto cleanup;regs[k]=(uint32_t)r;
            }
            if(regs[2]<0x10000||regs[2]>0x7ffff000)goto cleanup;
            for(int j=-2;j<256;j++){
                if(j<0)value=regs[j+2];else if(peek(pid,regs[2]+j*4,&value))break;
                if(value>=0x615d88&&value<0x615eec)goto cleanup;
            }
        }
        if(expired())goto cleanup;
        if(poke(pid,0x615e88,0x24020000|to)){
            if(poke(pid,0x615e88,0x24020000|from))result=3;
        }else{
            result=0;send_queue=(int)queue;request_channel=1;request_rate=1999;request_fps=to;
        }
        goto cleanup;
    }
    if(mode==23||mode==24){
        uintptr_t sites[105];uint32_t expected[105],replacement[105],value;
        int n=0,apply=mode==23;
        for(int i=0;i<32;i++,n++){
            sites[n]=0x615828+i*4;expected[n]=apply?size1296_before[i]:size1296_after[i];
            replacement[n]=apply?size1296_after[i]:size1296_before[i];
        }
        for(int i=0;i<41;i++,n++){
            sites[n]=0x48a290+i*4;expected[n]=apply?type1296_before[i]:type1296_after[i];
            replacement[n]=apply?type1296_after[i]:type1296_before[i];
        }
        for(int i=0;i<28;i++,n++){
            sites[n]=0x4c0338+i*4;expected[n]=apply?hsv1296_start_before[i]:hsv1296_start_after[i];
            replacement[n]=apply?hsv1296_start_after[i]:hsv1296_start_before[i];
        }
        sites[n]=0x4c0474;expected[n]=apply?0x10400020:0x1040ffb2;
        replacement[n++]=apply?0x1040ffb2:0x10400020;
        const unsigned index[]={23,27,41};
        const uint32_t higher[]={0x24020900,0x24020510,0x240207cf};
        for(int i=0;i<3;i++,n++){
            sites[n]=0x615ddc+index[i]*4;
            expected[n]=apply?shared1080_after[index[i]]:higher[i];
            replacement[n]=apply?higher[i]:shared1080_after[index[i]];
        }
        uint32_t recorder,streams,flags0,flags1;
        if(n!=105||!route_separate||!patched||!ad_stock||(hk&255)!=1||
           width!=1920||height!=1080||queue>0x7fffffff||
           peek(pid,0x609f50,&value)||value!=0x2c4207d1||
           peek(pid,0xb391d4,&value)||value||
           peek(pid,0xb39748,&recorder)||recorder<0x10000||recorder>0x7fff0000||(recorder&3)||
           peek(pid,recorder+0xd8,&value)||(value&255)||
           peek(pid,0x12fba60,&value)||((value>>16)&255)||
           peek(pid,0xb3972c,&streams)||streams<0x10000||streams>0x7fff0000||(streams&3)||
           peek(pid,streams,&flags0)||peek(pid,streams+0x718,&flags1)||((flags0|flags1)&2)||
           peek(pid,0x4c0418,&value)||value!=0x0c12cead||
           peek(pid,0x4c0478,&value)||value||
           peek(pid,0x4c0d08,&value)||value!=0xa443019a||
           peek(pid,0x4c0d14,&value)||value!=0xa443019c)goto cleanup;
        for(int i=0;i<54;i++){
            uint32_t expected_word=shared1080_after[i];
            if(!apply)for(int k=0;k<3;k++)if(i==(int)index[k])expected_word=higher[k];
            if(peek(pid,0x615ddc+i*4,&value)||value!=expected_word)goto cleanup;
        }
        for(int i=0;i<n;i++)if(peek(pid,sites[i],&value)||value!=expected[i])goto cleanup;
        const uint32_t ranges[][2]={{0x615624,0x615944},{0x48a268,0x48a5c4},
            {0x4c02f8,0x4c1570},{0x615d88,0x615eec}};
        for(int i=0;i<count;i++){
            uint32_t regs[3];const unsigned ids[]={64,31,29};
            for(int k=0;k<3;k++){
                errno=0;long r=ptrace(PTRACE_PEEKUSER,tids[i],(void*)(uintptr_t)ids[k],0);
                if(errno)goto cleanup;regs[k]=(uint32_t)r;
            }
            if(regs[2]<0x10000||regs[2]>0x7ffff000)goto cleanup;
            for(int j=-2;j<256;j++){
                if(j<0)value=regs[j+2];else if(peek(pid,regs[2]+j*4,&value))break;
                for(unsigned k=0;k<sizeof(ranges)/sizeof(ranges[0]);k++)
                    if(value>=ranges[k][0]&&value<ranges[k][1])goto cleanup;
            }
        }
        int attempted=0,failed=0;
        for(int i=0;i<n;i++){
            if(expired()){failed=1;break;}
            attempted=i+1;
            if(poke(pid,sites[i],replacement[i])){failed=1;break;}
        }
        if(failed){
            for(int i=attempted-1;i>=0;i--)if(poke(pid,sites[i],expected[i]))result=3;
        }else{
            result=0;send_queue=(int)queue;request_channel=1;request_rate=apply?1999:2000;
        }
        printf("{\"hsv_runtime_resolution_override\":\"%s\",\"advertisements_changed\":false,\"controller_selected_config_changed\":false,\"survives_reboot\":false}\n",apply?"2304x1296":"restored");
        goto cleanup;
    }
    if(mode==21||mode==22){
        const uint32_t *expected=mode==21?shared1080_before:shared1080_after;
        const uint32_t *replacement=mode==21?shared1080_after:shared1080_before;
        uint32_t value,streams,flags0,flags1,recorder,dimensions;
        uint32_t limit_before=mode==21?0x2c420641:0x2c4207d1;
        uint32_t limit_after=mode==21?0x2c4207d1:0x2c420641;
        if(!route_separate||!patched||!ad_stock||(hk&255)!=1||width!=1920||height!=1080||
           peek(pid,0x609f50,&value)||value!=limit_before||
           peek(pid,0x609f3c,&value)||value!=0x2c420064||
           peek(pid,0x609f54,&value)||value!=0x14400020||
           peek(pid,0x615dd4,&value)||value!=0x0c291b50||
           peek(pid,0x615eb4,&value)||value!=0x00001021||
           peek(pid,0x615eb8,&value)||value!=0x3c0300b4||
           peek(pid,0xb391d4,&value)||value!=1||
           peek(pid,0xb39748,&recorder)||recorder<0x10000||recorder>0x7fff0000||(recorder&3)||
           peek(pid,recorder+0x198,&dimensions)||(dimensions>>16)!=1920||
           peek(pid,recorder+0x19c,&dimensions)||(dimensions&65535)!=1080||
           peek(pid,recorder+0xd8,&value)||(value&255)!=1||
           peek(pid,0xb3972c,&streams)||streams<0x10000||streams>0x7fff0000||(streams&3)||
           peek(pid,streams,&flags0)||peek(pid,streams+0x718,&flags1)||((flags0|flags1)&2))goto cleanup;
        for(int i=0;i<32;i++)
            if(peek(pid,0x615828+i*4,&value)||value!=size1296_before[i])goto cleanup;
        for(int i=0;i<54;i++)
            if(peek(pid,0x615ddc+i*4,&value)||value!=expected[i])goto cleanup;
        /* MIPS PEEKUSER register indexes are not byte offsets. Refuse a
         * suspended instruction/return into this function, including returns
         * nested below its logging calls (bounded stack scan, never printed). */
        for(int i=0;i<count;i++){
            errno=0;long pc=ptrace(PTRACE_PEEKUSER,tids[i],(void*)64,0);
            if(errno)goto cleanup;
            errno=0;long ra=ptrace(PTRACE_PEEKUSER,tids[i],(void*)31,0);
            if(errno)goto cleanup;
            errno=0;long sp=ptrace(PTRACE_PEEKUSER,tids[i],(void*)29,0);
            if(errno||(uint32_t)sp<0x10000||(uint32_t)sp>0x7ffff000)goto cleanup;
            if(((uint32_t)pc>=0x615d88&&(uint32_t)pc<=0x615ee8)||
               ((uint32_t)ra>=0x615ddc&&(uint32_t)ra<0x615eb4))goto cleanup;
            for(int j=0;j<256;j++){
                if(peek(pid,(uint32_t)sp+j*4,&value))break;
                if(value>=0x615ddc&&value<0x615eb4)goto cleanup;
            }
        }
        int attempted=0,failed=0;
        for(int i=0;i<55;i++){
            if(expired()){failed=1;break;}
            attempted=i+1;
            if(poke(pid,i==54?0x609f50:0x615ddc+i*4,i==54?limit_after:replacement[i])){failed=1;break;}
        }
        if(failed){
            for(int i=attempted-1;i>=0;i--)
                if(poke(pid,i==54?0x609f50:0x615ddc+i*4,i==54?limit_before:expected[i]))result=3;
        }else{
            result=0;send_queue=(int)queue;request_channel=1;
            request_rate=mode==21?2000:1000;
        }
        printf("{\"shared_homekit_policy\":\"%s\",\"recording_capabilities_changed\":false,\"survives_reboot\":false}\n",mode==21?"1080p24-2000":"restored");
        goto cleanup;
    }
    if(mode==15||mode==16){
        const uint32_t *expected=mode==15?auto_before:auto_after;
        const uint32_t *replacement=mode==15?auto_after:auto_before;
        uint32_t value;
        if(!route_separate||!patched||!ad_stock||(hk&255)!=1||
           peek(pid,0x49a9fc,&value)||value!=0x0c122836||
           peek(pid,0x49aa00,&value)||value||
           peek(pid,0x49aa24,&value)||value!=0x10400040||
           peek(pid,0x49aa28,&value)||value)goto cleanup;
        for(int i=0;i<8;i++)
            if(peek(pid,0x49aa04+i*4,&value)||value!=expected[i])goto cleanup;
        if(mode==15){
            if(width!=1920||height!=1080||
               peek(pid,0x12fbac8,&value)||value!=9||
               peek(pid,0xb35e88,&value)||value!=9||
               peek(pid,hal+0x44,&value)||value!=1920||
               peek(pid,hal+0x48,&value)||value!=1080||
               peek(pid,0x4884a0,&value)||value!=0x240201f4)goto cleanup;
        }
        int attempted=0,failed=0;
        for(int i=0;i<8;i++){
            if(expired()){failed=1;break;}
            attempted=i+1;
            if(poke(pid,0x49aa04+i*4,replacement[i])){failed=1;break;}
        }
        if(failed){
            for(int i=attempted-1;i>=0;i--)if(poke(pid,0x49aa04+i*4,expected[i]))result=3;
        }else result=0;
        printf("{\"primary_720_request_prefers_1080\":%s,\"existing_session_reconfigured\":false,\"survives_reboot\":false}\n",mode==15?"true":"false");
        goto cleanup;
    }
    if(mode==19||mode==20){
        /* Start from one attended live stream with no HSV recorder active.
         * The 1500 -> 1499 bitrate change forces the existing HAL path to
         * restart even when its cached quality/fps are unchanged. Restore
         * returns to 1500 and original dimension selection. No KVS writes.
         */
        uintptr_t sites[74];uint32_t expected[74],replacement[74],value;
        for(int i=0;i<32;i++){
            sites[i]=0x615828+i*4;
            expected[i]=mode==19?size1296_before[i]:size1296_after[i];
            replacement[i]=mode==19?size1296_after[i]:size1296_before[i];
        }
        for(int i=0;i<41;i++){
            sites[32+i]=0x48a290+i*4;
            expected[32+i]=mode==19?type1296_before[i]:type1296_after[i];
            replacement[32+i]=mode==19?type1296_after[i]:type1296_before[i];
        }
        sites[73]=0x4883dc;
        expected[73]=mode==19?promotion_rate_1500:0x240205db;
        replacement[73]=mode==19?0x240205db:promotion_rate_1500;
        uint32_t streams,slots,f0,f1,old_pending;
        if(!route_separate||!patched||!ad_stock||(hk&255)!=1||
           width!=1920||height!=1080||width_instruction!=0x24030780||
           peek(pid,0xb38c8c,&old_pending)||old_pending>1||
           peek(pid,0xb3972c,&streams)||streams<0x10000||streams>0x7fff0000||(streams&3)||
           peek(pid,0xb39730,&slots)||slots!=2||
           peek(pid,streams,&f0)||peek(pid,streams+0x718,&f1)||
           peek(pid,0x6158a8,&value)||value!=0x3c020118||
           peek(pid,0x48a334,&value)||value!=0x24020060||
           peek(pid,0x48a350,&value)||value)goto cleanup;
        for(int i=0;i<74;i++)
            if(peek(pid,sites[i],&value)||value!=expected[i])goto cleanup;
        if(mode==19){
            uint32_t rssi;
            if(!(f0&2)||(f1&2)||old_pending||
               peek(pid,0xb391d4,&value)||value|| /* recorder +0x14 */
               peek(pid,0xa5a238,&value)||value!=31||
               peek(pid,0x12fbac8,&value)||value!=9||
               peek(pid,0xb35e88,&value)||value!=9||
               peek(pid,0xb35e90,&value)||value!=1500||
               peek(pid,hal+0x44,&value)||value!=1920||
               peek(pid,hal+0x48,&value)||value!=1080||
               peek(pid,hal+0x58,&value)||value!=1500||
               peek(pid,0xb38e58,&value)||value!=1280||
               peek(pid,0x11763ac,&rssi)||(int32_t)rssi < -54||(int32_t)rssi > 54)goto cleanup;
            for(int i=0;i<8;i++)
                if(peek(pid,0x49aa04+i*4,&value)||value!=auto_after[i])goto cleanup;
            for(int i=0;i<11;i++)
                if(peek(pid,hal+0x60+(11+i)*4,&value)||value!=(i==7?0x48746c:0))goto cleanup;
        }
        int attempted=0,failed=0,trigger=(f0&2)!=0,pending_attempted=0;
        for(int i=0;i<74;i++){
            if(expired()){failed=1;break;}
            attempted=i+1;
            if(poke(pid,sites[i],replacement[i])){failed=1;break;}
        }
        if(!failed&&trigger){pending_attempted=1;failed=poke(pid,0xb38c8c,1);}
        if(failed){
            if(pending_attempted&&poke(pid,0xb38c8c,old_pending))result=3;
            for(int i=attempted-1;i>=0;i--)
                if(poke(pid,sites[i],expected[i]))result=3;
        }else result=0;
        printf("{\"channel1_quality9_1296_probe\":%s,\"native_reconfiguration_requested\":%s,\"capabilities_changed\":false,\"hardware_verified\":false}\n",mode==19?"true":"false",!failed&&trigger?"true":"false");
        goto cleanup;
    }
    if(mode==17||mode==18){
        /* Change only the strong-RSSI primary 720 -> 1080 promotion rate.
         * Preserve the 700 kbps weak-RSSI path. Rollback accepts an idle
         * session too; active primary playback uses normal reconfiguration.
         */
        const uintptr_t code=0x4883dc,pending=0xb38c8c;
        const uintptr_t guards[]={0x4883d4,0x4883d8,0x4883e0,0x4883e4,
            0x4883e8,0x488490,0x4884a0,0x489e9c};
        const uint32_t values[]={0x24020009,0xafc20040,0xafc2003c,0x10000032,
            0,0x240202bc,0x240201f4,0xac400000};
        uint32_t old_word,old_pending,streams,slots,f0,f1,value;
        for(unsigned i=0;i<sizeof(guards)/sizeof(guards[0]);i++)
            if(peek(pid,guards[i],&value)||value!=values[i])goto cleanup;
        if(!route_separate||!patched||!ad_stock||(hk&255)!=1||
           peek(pid,code,&old_word)||old_word!=(mode==17?promotion_rate_stock:promotion_rate_1500)||
           peek(pid,pending,&old_pending)||old_pending>1||
           peek(pid,0xb3972c,&streams)||streams<0x10000||streams>0x7fff0000||(streams&3)||
           peek(pid,0xb39730,&slots)||slots!=2||
           peek(pid,streams,&f0)||peek(pid,streams+0x718,&f1))goto cleanup;
        if(mode==17){
            uint32_t rssi;
            if(!(f0&2)||(f1&2)||old_pending||width!=1920||height!=1080||
               peek(pid,0x12fbac8,&value)||value!=9||
               peek(pid,0xb35e88,&value)||value!=9||
               peek(pid,0xb35e90,&value)||value!=900||
               peek(pid,hal+0x44,&value)||value!=1920||
               peek(pid,hal+0x48,&value)||value!=1080||
               peek(pid,hal+0x58,&value)||value!=900||
               peek(pid,0xb38e58,&value)||value!=1280||
               peek(pid,0x11763ac,&rssi)||(int32_t)rssi < -54||(int32_t)rssi > 54)goto cleanup;
            for(int i=0;i<8;i++)
                if(peek(pid,0x49aa04+i*4,&value)||value!=auto_after[i])goto cleanup;
            for(int i=0;i<11;i++)
                if(peek(pid,hal+0x60+(11+i)*4,&value)||value!=(i==7?0x48746c:0))goto cleanup;
        }
        if(expired())goto cleanup;
        int trigger=(f0&2)!=0,failed=poke(pid,code,mode==17?promotion_rate_1500:promotion_rate_stock);
        if(!failed&&trigger)failed=poke(pid,pending,1);
        if(failed){
            int rollback_failed=poke(pid,code,old_word);
            if(trigger)rollback_failed|=poke(pid,pending,old_pending);
            result=rollback_failed?3:1;
        }else result=0;
        printf("{\"homekit_promotion_bitrate_kbps\":%d,\"native_reconfiguration_requested\":%s,\"hardware_verified\":false}\n",mode==17?1500:900,!failed&&trigger?"true":"false");
        goto cleanup;
    }
    if(mode==13||mode==14){
        /* Exercise the existing primary-stream 720 -> 1080 promotion policy.
         * Change only its RAM quality preference and normal pending flag.
         * Controller-request fields and capability advertisements stay intact.
         */
        const uintptr_t preference=0x12fbac8,pending=0xb38c8c;
        const uintptr_t guards[]={0x488334,0x488364,0x488368,0x4883d4,
            0x4883dc,0x488414,0x488418,0x488488,0x488490,0x489e9c};
        const uint32_t values[]={0x8c4263ac,0x24020009,0x14620020,0x24020009,
            0x24020384,0x8c430354,0x24020009,0x24020009,0x240202bc,0xac400000};
        uint32_t old_preference,old_pending,rate_word,streams,slots,f0,f1;
        for(unsigned i=0;i<sizeof(guards)/sizeof(guards[0]);i++){
            uint32_t v;if(peek(pid,guards[i],&v)||v!=values[i])goto cleanup;
        }
        if(!route_separate||!patched||!ad_stock||(hk&255)!=1||
           peek(pid,preference,&old_preference)||old_preference!=(mode==13?7:9)||
           peek(pid,pending,&old_pending)||old_pending>1||
           peek(pid,0x4884a0,&rate_word)||rate_word!=0x240201f4||
           peek(pid,0xb3972c,&streams)||streams<0x10000||streams>0x7fff0000||(streams&3)||
           peek(pid,0xb39730,&slots)||slots!=2||peek(pid,streams,&f0)||
           peek(pid,streams+0x718,&f1))goto cleanup;
        if(mode==13){
            uint32_t w,h,q,rate,requested;
            if(!(f0&2)||(f1&2)||old_pending||width!=1920||height!=1080||
               peek(pid,hal+0x44,&w)||w!=1280||peek(pid,hal+0x48,&h)||h!=720||
               peek(pid,0xb35e88,&q)||q!=7||peek(pid,0xb35e90,&rate)||rate!=500||
               peek(pid,0xb38e58,&requested)||requested!=1280)goto cleanup;
            for(int i=0;i<11;i++){
                uint32_t cb;if(peek(pid,hal+0x60+(11+i)*4,&cb)||cb!=(i==7?0x48746c:0))goto cleanup;
            }
        }
        if(expired())goto cleanup;
        int trigger=(f0&2)!=0,failed=poke(pid,preference,mode==13?9:7);
        if(!failed&&trigger)failed=poke(pid,pending,1);
        if(failed){
            int rollback_failed=poke(pid,preference,old_preference);
            if(trigger)rollback_failed|=poke(pid,pending,old_pending);
            result=rollback_failed?3:1;
        }else result=0;
        printf("{\"native_homekit_quality_preference\":%d,\"native_reconfiguration_requested\":%s,\"encoded_resolution_verified\":false}\n",mode==13?9:7,!failed&&trigger?"true":"false");
        goto cleanup;
    }
    if(mode==10||mode==11||mode==12){
        /* The logical-primary 720p fallback discards the earlier bounded
         * request and writes 500. Reload that same local instead. Existing
         * 100..1600 kbps clamp and every other resolution policy remain in
         * requested mode. The separately named fixed-1000 experiment
         * deliberately overrides a 299 kbps request for an attended test.
         * Request normal reconfiguration using the vendor's pending flag;
         * zx_homekit_set_video_encode_param consumes it on its normal path.
         */
        const uintptr_t code=0x4884a0,vendor=0xb38c5c,pending=vendor+0x30;
        const uint32_t stock_word=0x240201f4,requested_word=0x8fc2003c,fixed_word=0x240203e8;
        const uintptr_t guards[]={0x4884a4,0x4884a8,0x4884ac,0x488158,
            0x488184,0x488188,0x489e74,0x489e88,0x489e9c,0x489ef8};
        const uint32_t values[]={0xafc2003c,0x10000236,0,0xafc2003c,
            0x24020640,0xafc2003c,0x24420030,0x8fc20040,0xac400000,0x0c12bf09};
        uint32_t old_word,pending_before,streams,slots,flags0,flags1;
        for(unsigned i=0;i<sizeof(guards)/sizeof(guards[0]);i++){
            uint32_t v;if(peek(pid,guards[i],&v)||v!=values[i])goto cleanup;
        }
        if(!route_separate||!patched||!ad_stock||(hk&255)!=1||
           peek(pid,code,&old_word)||(mode==11?(old_word!=requested_word&&old_word!=fixed_word):old_word!=stock_word)||
           peek(pid,pending,&pending_before)||pending_before>1||
           peek(pid,0xb3972c,&streams)||streams<0x10000||streams>0x7fff0000||
           (streams&3)||peek(pid,0xb39730,&slots)||slots!=2||
           peek(pid,streams,&flags0)||peek(pid,streams+0x718,&flags1))goto cleanup;
        if(mode==10||mode==12){
            uint32_t w,h,rate,q,fps,request_width,request_rate;
            if(!(flags0&2)||(flags1&2)||pending_before||width!=1920||height!=1080||
               peek(pid,hal+0x44,&w)||w!=1280||peek(pid,hal+0x48,&h)||h!=720||
               peek(pid,0xb35e90,&rate)||rate!=500||peek(pid,0xb35e88,&q)||q!=7||
               peek(pid,0xb35e98,&fps)||fps!=24||
               peek(pid,vendor+0x1fc,&request_width)||request_width!=1280||
               peek(pid,vendor+0x228,&request_rate)||
               (mode==10?(request_rate<1000000||request_rate>1600000):request_rate!=299))goto cleanup;
            for(int i=0;i<11;i++){
                uint32_t cb;if(peek(pid,hal+0x60+(11+i)*4,&cb)||cb!=(i==7?0x48746c:0))goto cleanup;
            }
        }
        if(expired())goto cleanup;
        int failed=poke(pid,code,mode==10?requested_word:mode==12?fixed_word:stock_word);
        int trigger=(flags0&2)!=0;
        if(!failed&&trigger)failed=poke(pid,pending,1);
        if(failed){
            int rollback_failed=poke(pid,code,old_word);
            if(trigger)rollback_failed|=poke(pid,pending,pending_before);
            result=rollback_failed?3:1;
        }else result=0;
        printf("{\"homekit_720_bitrate_policy\":\"%s\",\"native_reconfiguration_requested\":%s,\"hardware_verified\":false}\n",mode==10?"bounded-request":mode==12?"experimental-fixed-1000":"stock-500",!failed&&trigger?"true":"false");
        goto cleanup;
    }
    if(mode==9){
        /* Reuse the vendor asynchronous HAL command; no calls injected into
         * the traced process. Only the known 720 -> 1080 channel-0 test. */
        uint32_t cb0,cb1,cbsub,fps,rate,q0,q1,q2;
        struct msqid_ds ds;
        if(!route_separate||!stock||!ad_stock||active||(hk&255)!=1||
           width!=1280||height!=720||queue>0x7fffffff||
           peek(pid,hal+0x60+7*4,&cb0)||cb0||
           peek(pid,hal+0x60+(11+7)*4,&cb1)||cb1!=0x48746c||
           peek(pid,hal+0x60+(11+8)*4,&cbsub)||cbsub||
           peek(pid,hal+0x30,&fps)||fps!=24||
           peek(pid,hal+0x3c,&rate)||rate!=500||
           peek(pid,0xb35e9c+9*12,&q0)||q0!=1024||
           peek(pid,0xb35e9c+9*12+4,&q1)||q1!=1920||
           peek(pid,0xb35e9c+9*12+8,&q2)||q2!=1080||
           msgctl((int)queue,IPC_STAT,&ds)||ds.msg_perm.uid!=0||
           ds.msg_qnum||!already(ds.msg_lrpid)||expired())goto cleanup;
        send_queue=(int)queue;result=0;goto cleanup;
    }
    if(mode==7||mode==8){
        if((mode==7&&(!route_stock||!stock||active||width_instruction!=0x24030780))||
           (mode==8&&!route_separate)||!ad_stock||(hk&255)!=1||expired())goto cleanup;
        /* No active HomeKit callbacks; spare channel must be unclaimed. */
        for(int ch=0;ch<2;ch++)for(int i=0;i<11;i++){
            uint32_t cb;
            if(peek(pid,hal+0x60+(ch*11+i)*4,&cb))goto cleanup;
            if(cb&&(ch==1||i==7||i==8))goto cleanup;
        }
        int attempted=0,failed=0;
        for(int i=0;i<6;i++){
            if(expired()){failed=1;break;}
            attempted=i+1;
            if(poke(pid,route_addr[i],mode==7?route_word[i]:0)){failed=1;break;}
        }
        if(failed){
            for(int i=attempted-1;i>=0;i--)if(poke(pid,route_addr[i],route_before[i]))result=3;
        }else result=0;
        goto cleanup;
    }
    if(mode==0){
        uint32_t indoor_mode;
        if(peek(pid,0x1178cc8,&indoor_mode))goto cleanup;
        printf("{\"indoor_camera_mode\":%u,\"homekit_cached_fps_override_selected\":%s}\n",indoor_mode,indoor_mode==1?"true":"false");
        uint32_t encoder,atype;
        if(peek(pid,0x1178f50,&encoder)||peek(pid,0xb3726c,&atype))goto cleanup;
        if(encoder>=0x10000&&encoder<0x7fffff00){
            uint32_t aot,rate,channels,asc_size,asc,asc2;
            if(peek(pid,encoder+0x18,&aot)||peek(pid,encoder+8,&rate)||
               peek(pid,encoder+12,&channels)||peek(pid,encoder+0x88,&asc_size)||
               peek(pid,encoder+0x48,&asc)||peek(pid,encoder+0x4c,&asc2))goto cleanup;
            printf("{\"audio_type\":%u,\"audio_object_type\":%u,\"sample_rate\":%u,\"audio_channels\":%u,\"asc_size\":%u,\"asc_first_eight_bytes\":\"%02x%02x%02x%02x%02x%02x%02x%02x\"}\n",atype,aot,rate,channels,asc_size,asc&255,(asc>>8)&255,(asc>>16)&255,(asc>>24)&255,asc2&255,(asc2>>8)&255,(asc2>>16)&255,(asc2>>24)&255);
        }
        for(int ch=0;ch<2;ch++){
            uint32_t w,h,fps,rate,enabled;
            if(peek(pid,hal+0x28+ch*28,&w)||peek(pid,hal+0x2c+ch*28,&h)||
               peek(pid,hal+0x30+ch*28,&fps)||peek(pid,hal+0x3c+ch*28,&rate)||
               peek(pid,0x1178ccc+ch*4,&enabled))goto cleanup;
            printf("{\"encoder_channel\":%d,\"width\":%u,\"height\":%u,\"fps\":%u,\"bitrate\":%u,\"enabled_flag\":%u,\"callbacks\":[",ch,w,h,fps,rate,enabled);
            for(int i=0;i<11;i++){
                uint32_t callback;
                if(peek(pid,hal+0x60+(ch*11+i)*4,&callback))goto cleanup;
                printf("%s\"%08x\"",i?",":"",callback);
            }
            printf("]}\n");
            uint32_t cached_quality,cached_fps,cached_rate;
            if(peek(pid,0xb35e84+ch*4,&cached_quality)||
               peek(pid,0xb35e94+ch*4,&cached_fps)||
               peek(pid,0xb35e8c+ch*4,&cached_rate))goto cleanup;
            printf("{\"homekit_hal_cache_channel\":%d,\"quality_index\":%u,\"fps\":%u,\"bitrate\":%u,\"hardware_verified\":false}\n",ch,cached_quality,cached_fps,cached_rate);
        }
        /* Read only cached H.264 codec metadata. Do not read RTP key fields,
         * endpoint identities or video payload pointers. Inactive caches
         * may belong to an earlier session and are labelled accordingly. */
        uint32_t streams,session_count;
        if(peek(pid,0xb3972c,&streams)||peek(pid,0xb39730,&session_count)||session_count!=2)goto cleanup;
        if(streams>=0x10000&&streams<0x7ffff000&&!(streams&3)){
            for(int slot=0;slot<2;slot++){
                uintptr_t base=streams+slot*0x718;
                uint32_t flags,length;
                if(peek(pid,base,&flags)||peek(pid,base+0x1a0,&length))goto cleanup;
                if(length>=4&&length<128){
                    uint32_t words[32]={0};
                    for(unsigned i=0;i<(length+3)/4;i++)
                        if(peek(pid,base+0x120+i*4,&words[i]))goto cleanup;
                    if((words[0]&31)!=7)goto cleanup;
                    printf("{\"homekit_rtp_slot\":%d,\"active\":%s,\"cached_sps_hex\":\"",slot,(flags&2)?"true":"false");
                    for(unsigned i=0;i<length;i++)printf("%02x",(words[i/4]>>((i%4)*8))&255);
                    printf("\",\"media_saved\":false}\n");
                }else printf("{\"homekit_rtp_slot\":%d,\"active\":%s,\"cached_sps_available\":false}\n",slot,(flags&2)?"true":"false");
            }
        }
    }
    if(mode==4){
        uint32_t instruction=0;
        if(!patched||(hk&255)!=1||nas_enable!=1||nas_type!=1||width!=1280||height!=720||
           peek(pid,0x5bda04,&instruction)||instruction!=0x24030780||expired())goto cleanup;
        if(poke(pid,0x5bda04,0x24030500)){
            if(poke(pid,0x5bda04,instruction))result=3;
            goto cleanup;
        }
        if(active==1&&channel==0&&kind==4&&wanted==1920){
            if(poke(pid,0xa5c450+0x4b6a0,width)){
                if(poke(pid,0xa5c450+0x4b6a0,wanted)||poke(pid,0x5bda04,instruction))result=3;
                goto cleanup;
            }
        }
        result=0;goto cleanup;
    }
    if(mode==3){
        /* Bounded data-only hypothesis test: active standalone RTSP only. */
        if(!patched||(hk&255)!=1||active!=1||channel!=0||kind!=4||
           nas_enable!=1||nas_type!=1||wanted!=1920||width!=1280||height!=720||expired())goto cleanup;
        if(poke(pid,0xa5c450+0x4b6a0,width)){
            if(poke(pid,0xa5c450+0x4b6a0,wanted))result=3;
            goto cleanup;
        }
        result=0;goto cleanup;
    }
    if(mode==1&&!stock)goto cleanup;
    if(mode==2&&!patched)goto cleanup;
    if(mode){
        for(int i=0;i<3;i++){
            if(expired())goto rollback;
            /* Count the attempt as well: a failed readback may follow a write. */
            writes=i+1;
            if(poke(pid,addresses[i],mode==1?0:original[i]))goto rollback;
        }
    }
    result=0;goto cleanup;
rollback:
    for(int i=writes-1;i>=0;i--)if(poke(pid,addresses[i],before[i]))result=3;
cleanup:
    if(thaw())result=4;
    if(result==0&&send_queue>=0){
        struct {long type;uint32_t payload[9];} msg={101,{request_channel,request_rate,request_quality,0,request_fps,0,0,0,0}};
        _Static_assert(sizeof(msg)==40,"HAL message layout");
        if(identity(pid)||msgsnd(send_queue,&msg,36,IPC_NOWAIT))result=5;
        printf("{\"hal_request_channel\":%u,\"quality\":%u,\"fps\":%u,\"bitrate_kbps\":%u,\"queued\":%s,\"completion_verified\":false}\n",request_channel,request_quality,request_fps,request_rate,result==0?"true":"false");
    }
    if(config_read)printf("{\"nas_enable_memory\":%u,\"nas_type_memory\":%u,\"camera_on\":%u,\"nas_running_flag\":%u,\"hb3_flags\":%u}\n",nas_enable,nas_type,camera_on&255,(nas_state>>8)&255,(hb3_flags>>16)&65535);
    printf("{\"operation\":\"%s\",\"result\":%d,\"threads\":%d,\"pause_ms\":%.1f,\"homekit_state\":%u,\"before\":[\"%08x\",\"%08x\",\"%08x\"],\"firmware_files_written\":false}\n",argv[2],result,count,(now()-started)*1000,hk&255,before[0],before[1],before[2]);
    return result;
}
