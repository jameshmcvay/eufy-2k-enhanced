/* Reversible exact-firmware PCM route for NAS callback slot 3 only.
 * Install/test the PCM-capable pushMuxer module before pcm. eld switches back
 * immediately without changing transport; remove requires the audio queue empty.
 * Reconnection may restore the vendor's ELD callback format: safe fallback.
 */
#define main legacy_live_patch_main
#include "live_patch.c"
#undef main
#include "audio_pcm_route.h"
#include <fcntl.h>
#define NWORDS (sizeof(audio_words)/sizeof(audio_words[0]))
static int pointer(uint32_t p){return p>=0x10000&&p<0x7fff0000&&!(p&3);}
static int pcm_hook(long pid){
    char path[80],line[512],exe[128];snprintf(path,sizeof(path),"/proc/%ld/exe",pid);
    ssize_t n=readlink(path,exe,sizeof(exe)-1);if(n<0)return -1;exe[n]=0;if(strcmp(exe,"/system/bin/pushMuxer"))return -1;
    snprintf(path,sizeof(path),"/proc/%ld/mem",pid);int fd=open(path,O_RDONLY);if(fd<0)return -1;
    uint32_t w[4];int ok=pread(fd,w,sizeof(w),0x4173bc)==sizeof(w);close(fd);
    if(!ok||(w[0]&0xffff0000)!=0x3c190000||(w[1]&0xffff0000)!=0x37390000||w[2]!=0x03200008||w[3])return -1;
    uint32_t target=(w[0]<<16)|(w[1]&65535);
    snprintf(path,sizeof(path),"/proc/%ld/maps",pid);FILE*f=fopen(path,"r");if(!f)return -1;ok=0;
    while(fgets(line,sizeof(line),f)){unsigned a,b;char perm[8];if(sscanf(line,"%x-%x %7s",&a,&b,perm)==3&&strchr(perm,'x')&&target>=a&&target<b&&strstr(line,"/tmp/eufy-rtsp-pcm-lc-v2.so"))ok=1;}
    fclose(f);return ok?0:-1;
}
int main(int argc,char **argv){
    if(argc!=4){fprintf(stderr,"usage: audio_pcm_route MAIN_PID PUSH_PID pcm|eld|remove\n");return 2;}
    char*e;long p=strtol(argv[1],&e,10);if(*e||p<=1||p>4194304)return 2;pid_t pid=p;
    long push=strtol(argv[2],&e,10);if(*e||push<=1||push>4194304)return 2;
    int pcm=!strcmp(argv[3],"pcm"),remove=!strcmp(argv[3],"remove");if(!pcm&&!remove&&strcmp(argv[3],"eld"))return 2;
    if(identity(pid)||(pcm&&pcm_hook(push)))return 2;
    signal(SIGINT,signal_seen);signal(SIGTERM,signal_seen);signal(SIGHUP,signal_seen);
    count=0;interrupted=0;double started=now();deadline=started+3;
    int result=1,attempted=0;uint32_t v,table,format;uintptr_t sites[NWORDS+1];uint32_t before[NWORDS+1],after[NWORDS+1];
    if(freeze(pid)||identity(pid)||expired())goto done;
#define EXPECT(a,b) do{if(peek(pid,(a),&v)||v!=(uint32_t)(b)){fprintf(stderr,"guard mismatch at %08lx\n",(unsigned long)(a));goto done;}}while(0)
    int stock=1,patched=1;
    for(unsigned i=0;i<NWORDS;i++){sites[i]=audio_words[i].address;if(peek(pid,sites[i],&before[i]))goto done;stock&=before[i]==audio_words[i].before;patched&=before[i]==audio_words[i].after;after[i]=remove?audio_words[i].before:audio_words[i].after;}
    if((!stock&&!patched)||(!pcm&&!patched))goto done;
    for(unsigned i=0;i<sizeof(audio_regions)/sizeof(audio_regions[0]);i++){
        uint32_t hash=2166136261u;
        for(uintptr_t a=audio_regions[i].start;a<audio_regions[i].end;a+=4){if(peek(pid,a,&v))goto done;for(unsigned j=0;j<NWORDS;j++)if(a==sites[j])v=audio_words[j].before;for(int k=0;k<4;k++)hash=(hash^((v>>(k*8))&255))*16777619u;}
        if(hash!=audio_regions[i].hash){fprintf(stderr,"audio function hash mismatch\n");goto done;}
    }
    if(peek(pid,0xb36e7c,&table)||!pointer(table)||peek(pid,table+0x6c,&format)||(format!=0&&format!=2))goto done;
    EXPECT(table+20,0x5bc8a4);EXPECT(0xb36e1c,16000);EXPECT(0xb36e20,16);EXPECT(0xb36e24,1);EXPECT(0xb36e30,1);
    EXPECT(0xa5d2f0,1);EXPECT(0xa5d2f4,0);EXPECT(0xa5d304,0);
    uint32_t pool=0xa5d2f0+0x4b6b4,capacity,rp,wp;
    if(peek(pid,pool+0x14,&capacity)||capacity<4096||capacity>1048576)goto done;
    if(remove){
        if(format!=2||peek(pid,pool+0xc,&rp)||peek(pid,pool+0x10,&wp)||rp!=wp){fprintf(stderr,"restore needs ELD route and empty audio queue; retry\n");goto done;}
        EXPECT(0xa5d2f0+0x50,1);
    }
    /* Avoid changing a split instruction sequence or an in-flight sender.
     * The persistent sender thread may sleep elsewhere in its function. */
    for(int i=0;i<count;i++){
        uint32_t regs[3];const unsigned ids[]={64,31,29};for(int k=0;k<3;k++){errno=0;long r=ptrace(PTRACE_PEEKUSER,tids[i],(void*)(uintptr_t)ids[k],0);if(errno)goto done;regs[k]=(uint32_t)r;}
        if(!pointer(regs[2]))goto done;
        for(int j=-2;j<192;j++){
            if(j<0)v=regs[j+2];else if(peek(pid,regs[2]+j*4,&v))break;
            if((v>=0x5ba0b8&&v<0x5ba378)||(v>=0x5c2fd0&&v<0x5c34dc)||(v>=0x5bace4&&v<0x5bb054)||(v>=0x5bfc6c&&v<0x5bfeb0)||(v>=0x5bbb70&&v<0x5bbbd4)||(v>=0x61797c&&v<0x617bbc)){fprintf(stderr,"audio dispatch busy; retry\n");goto done;}
        }
    }
    sites[NWORDS]=table+0x6c;before[NWORDS]=format;after[NWORDS]=pcm?0:2;
    for(unsigned i=0;i<=NWORDS;i++){if(expired())goto rollback;attempted=i+1;if(poke(pid,sites[i],after[i]))goto rollback;}
    result=0;goto done;
rollback:
    for(int i=attempted-1;i>=0;i--)if(poke(pid,sites[i],before[i]))result=3;
done:
    if(thaw())result=4;
    printf("{\"audio_route\":\"%s\",\"result\":%d,\"threads\":%d,\"pause_ms\":%.1f,\"firmware_files_written\":false}\n",argv[3],result,count,(now()-started)*1000);return result;
}
