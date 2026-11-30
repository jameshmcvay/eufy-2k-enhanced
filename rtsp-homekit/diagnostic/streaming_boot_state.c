/* Exact-profile initialization through the existing HAL queue. No ptrace or
 * direct process-memory writes. inspect is read-only; configure sends only
 * the selected exact sensor / encoder requests when required. */
#define _GNU_SOURCE
#include <sys/msg.h>
#include <sys/stat.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#ifndef PROFILE_HEADER
#define PROFILE_HEADER "streaming_profile.h"
#endif
#ifdef MULTI_PROFILE_HEADER
#include MULTI_PROFILE_HEADER
static const struct patch_word *profile_words=detail_words;
static unsigned profile_width=DETAIL_WIDTH,profile_height=DETAIL_HEIGHT,profile_rate=DETAIL_RATE;
static unsigned profile_fps=25;
#define PROFILE_WIDTH profile_width
#define PROFILE_HEIGHT profile_height
#define PROFILE_RATE profile_rate
#define PROFILE_FPS profile_fps
#define NWORDS PROFILE_WORD_COUNT
#ifdef JPEG_NATIVE_HEADER
#include JPEG_NATIVE_HEADER
#endif
static void select_profile(const char *path){
 const char *name=strrchr(path,'/');name=name?name+1:path;
 int balanced=!strcmp(name,"streaming-boot-state-balanced");
#ifdef JPEG_NATIVE_HEADER
 jpeg_native_requested=!strcmp(name,"streaming-boot-state-jpeg1080")||!strcmp(name,"streaming-boot-state-balanced-jpeg1080");
 balanced=balanced||!strcmp(name,"streaming-boot-state-balanced-jpeg1080");
#endif
#ifdef PROFILE_HAS_FPS20
 int fps20=!strcmp(name,"streaming-boot-state-fps20")||!strcmp(name,"streaming-boot-state-balanced-fps20");
 balanced=balanced||!strcmp(name,"streaming-boot-state-balanced-fps20");
#endif
 profile_words=balanced?balanced_words:detail_words;
 profile_fps=25;
#ifdef PROFILE_HAS_FPS20
 if(fps20){profile_words=profile20_select(profile_words);profile_fps=20;}
#endif
 profile_width=balanced?BALANCED_WIDTH:DETAIL_WIDTH;
 profile_height=balanced?BALANCED_HEIGHT:DETAIL_HEIGHT;
 profile_rate=balanced?BALANCED_RATE:DETAIL_RATE;
}
#else
#include PROFILE_HEADER
#define NWORDS (sizeof(profile_words)/sizeof(profile_words[0]))
#endif
#ifndef PROFILE_WIDTH
#define PROFILE_WIDTH 2304u
#define PROFILE_HEIGHT 1296u
#define PROFILE_RATE 1999u
#endif
#ifndef PROFILE_FPS
#define PROFILE_FPS 25u
#endif
_Static_assert(sizeof(long)==4, "MIPS o32 only");
static int fd;
static int word(uint32_t a,uint32_t *v) {return pread(fd,v,4,a)==4 ? 0:-1;}
static int pointer(uint32_t p) {return p>=0x10000 && p<0x7fff0000 && !(p&3);}
static int not_ready(const char *reason) {
    /* Fixed labels only: no process-memory contents, credentials or media.
     * Keep stdout and exit status compatible with existing boot callers. */
    fprintf(stderr,"{\"event\":\"streaming-not-ready\",\"reason\":\"%s\"}\n",reason);
    return -1;
}
/* Channel 0 as the boot gate serves it: 1080p without the file, else 2K at its bitrate. */
#ifndef RTSP_RESOLUTION_PATH
#define RTSP_RESOLUTION_PATH "/tmp/eufy-streaming/rtsp-resolution"
#endif
static unsigned rtsp_width=1920,rtsp_height=1080,rtsp_rate=1000;
static int served_resolution(void) {
    int f=open(RTSP_RESOLUTION_PATH,O_RDONLY|O_NOFOLLOW);
    if(f<0)return errno==ENOENT?0:not_ready("rtsp-resolution");
    char b[9];ssize_t n=read(f,b,sizeof(b));close(f);
    if(n!=8||memcmp(b,"2k-",3)||b[7]!='\n')return not_ready("rtsp-resolution");
    unsigned kbps=0;
    for(int i=3;i<7;i++){if(b[i]<'0'||b[i]>'9')return not_ready("rtsp-resolution");kbps=kbps*10+(unsigned)(b[i]-'0');}
    if(kbps<1000||kbps>2000||kbps%100)return not_ready("rtsp-resolution");
    rtsp_width=2304;rtsp_height=1296;rtsp_rate=kbps;return 0;
}
struct state {uint32_t hal,queue,sensor_n,sensor_d,fs_n,fs_d,w[2],h[2],rate[2],fps[2],quality[2],cached_rate[2],audio_format,nas_active;};
static int read_state(struct state *s) {
    uint32_t v,dev,sen,fs,table;
    if(served_resolution())return -1;
#ifdef JPEG_NATIVE_HEADER
    if(!jpeg_native_matches(fd))return not_ready("snapshot-profile");
    /* JPEG's cached output geometry must agree with the boot-selected code.
     * This check reads metadata only; it does not invoke a live resize setter. */
    uint32_t codec,width,height,jbase=0x11fef88u+3u*0x308u;
    if(word(jbase+0x98,&codec)||word(jbase+0x9c,&width)||word(jbase+0xa0,&height)||
       codec!=0x04000000u||width>>16!=(jpeg_native_requested?1920u:768u)||
       height!=(jpeg_native_requested?1080u:432u))return not_ready("snapshot-geometry");
    if(jpeg_native_requested){
        /* CreateChn copies attributes before its allocation can fail. Cached
         * dimensions alone therefore do not prove a working snapshot path.
         * Successful creation retains channel ID3; failures reset it to -1.
         * Require the JPEG worker and its bounded stream pool as well. */
        uint32_t channel,worker,slots,pool;
        if(word(jbase,&channel)||word(0x1179becu,&worker)||
           word(jbase+0x230,&slots)||word(jbase+0x244,&pool)||
           channel!=3||worker!=1||!slots||slots>32||!pointer(pool)||
           (uint64_t)pool+(uint64_t)slots*0x188u>0x7ffff000u)return not_ready("snapshot-worker");
    }
#endif
    for(unsigned i=0;i<NWORDS;i++)
        if(word(profile_words[i].address,&v)||v!=profile_words[i].after)return not_ready("profile-instructions");
    if(word(0x1176780,&v)||(v&255)!=1)return not_ready("homekit-state");
    if(word(0x1179b68,&v)||v!=1)return not_ready("indoor-camera-mode");
    if(word(0x1179bd8,&s->hal)||!pointer(s->hal))return not_ready("hal-object");
    if(word(0xb36d20,&s->queue)||s->queue>0x7fffffff)return not_ready("hal-queue");
    if(word(0x1200b88,&dev)||!pointer(dev)||word(dev+0x9c,&sen)||!pointer(sen))return not_ready("sensor-object");
    if(word(0x1200e74,&fs)||!pointer(fs))return not_ready("frame-source-object");
    if(word(sen+12,&s->sensor_n)||word(sen+16,&s->sensor_d)||
       word(fs+4,&s->fs_n)||word(fs+8,&s->fs_d))return not_ready("sensor-rate-metadata");
    if(word(0x1200b90,&v)||v)return not_ready("video-reconfiguration");
    if(word(0xb36e7c,&table)||!pointer(table)||word(table+0x6c,&s->audio_format))return not_ready("audio-format-metadata");
    if(word(0xa5d2f0,&s->nas_active))return not_ready("nas-state-metadata");
    for(int ch=0;ch<2;ch++)
        if(word(s->hal+0x28+ch*28,&s->w[ch])||word(s->hal+0x2c+ch*28,&s->h[ch])||
           word(s->hal+0x3c+ch*28,&s->rate[ch])||word(0xb36d34+ch*4,&s->fps[ch])||
           word(0xb36d24+ch*4,&s->quality[ch])||word(0xb36d2c+ch*4,&s->cached_rate[ch]))return not_ready("encoder-metadata");
    return 0;
}
static int sensor_ready(const struct state *s) {return s->sensor_n==PROFILE_FPS&&s->sensor_d==1&&s->fs_n==PROFILE_FPS&&s->fs_d==1;}
static int channel_ready(const struct state *s,int ch) {
    return s->w[ch]==(ch?PROFILE_WIDTH:rtsp_width)&&s->h[ch]==(ch?PROFILE_HEIGHT:rtsp_height)&&s->rate[ch]==(ch?PROFILE_RATE:rtsp_rate)&&
           s->fps[ch]==PROFILE_FPS&&s->quality[ch]==9&&s->cached_rate[ch]==(ch?PROFILE_RATE:1000u);
}
static int enqueue(uint32_t queue,unsigned type,unsigned ch) {
    struct {long type;uint32_t payload[9];} m={0,{0}};
    m.type=type;
    if(type==103)m.payload[8]=PROFILE_FPS;
    else {m.payload[0]=ch;m.payload[1]=ch?PROFILE_RATE:1000;m.payload[2]=9;m.payload[4]=PROFILE_FPS;}
    return msgsnd((int)queue,&m,36,IPC_NOWAIT);
}
#ifdef STREAMING_BOOT_STATE_ENTRY
int eufy_streaming_boot_state(int argc,char **argv) {
#else
int main(int argc,char **argv) {
#endif
#ifdef MULTI_PROFILE_HEADER
    select_profile(argv[0]);
#endif
    if(argc!=3)return 2;
    int configure=!strcmp(argv[1],"configure");
    if(!configure&&strcmp(argv[1],"inspect"))return 2;
    char *end;long pid=strtol(argv[2],&end,10);if(*end||pid<=1||pid>4194304)return 2;
    char path[128],exe[256];snprintf(path,sizeof(path),"/proc/%ld/exe",pid);
    ssize_t n=readlink(path,exe,sizeof(exe)-1);if(n<0)return 3;exe[n]=0;
    if(strcmp(exe,"/system/bin/home_security"))return 3;
    snprintf(path,sizeof(path),"/proc/%ld/mem",pid);fd=open(path,O_RDONLY);if(fd<0)return 3;
    struct state s={0};if(read_state(&s)){close(fd);return 3;}
    int requested=0;
    if(configure && (!sensor_ready(&s)||!channel_ready(&s,0)||!channel_ready(&s,1))) {
        struct msqid_ds ds;struct stat st;
        if(msgctl((int)s.queue,IPC_STAT,&ds)||ds.msg_perm.uid!=0||ds.msg_qnum){close(fd);return 4;}
        snprintf(path,sizeof(path),"/proc/%ld/task/%ld",pid,(long)ds.msg_lrpid);
        if(stat(path,&st)||!S_ISDIR(st.st_mode)){close(fd);return 4;}
        if(!sensor_ready(&s)) {if(enqueue(s.queue,103,0)){close(fd);return 4;}requested++;}
        else for(unsigned ch=0;ch<2;ch++) if(!channel_ready(&s,ch)) {
            if(enqueue(s.queue,101,ch)){close(fd);return 4;}requested++;
        }
    }
    close(fd);
    int ready=sensor_ready(&s)&&channel_ready(&s,0)&&channel_ready(&s,1);
    printf("{\"pid\":%ld,\"video_ready\":%s,\"sensor_fps\":%u,\"channel0\":[%u,%u,%u,%u],"
           "\"channel1\":[%u,%u,%u,%u],\"nas_active\":%u,\"audio_format\":%u,\"requests_sent\":%d}\n",
           pid,ready?"true":"false",s.sensor_n,s.w[0],s.h[0],s.fps[0],s.rate[0],
           s.w[1],s.h[1],s.fps[1],s.rate[1],s.nas_active,s.audio_format,requested);
    return ready?0:5;
}
