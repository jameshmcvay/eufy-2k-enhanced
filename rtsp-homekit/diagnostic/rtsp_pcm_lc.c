/* Experimental PCM-capable process-only RTSP audio converter for exact T8410 pushMuxer.
 * Fork of the validated rtsp_lc.c, with explicit type-0 PCM input.
 * The HomeKit/SD audio encoder is untouched. FDK decodes raw AAC-ELD and
 * encodes 16kHz mono AAC-LC ADTS before the stock RTSP cache/packetizer.
 * Load in a separate busybox process with EUFY_RTSP_PCM=pcm-selftest first.
 * EUFY_RTSP_PCM=pushMuxer installs a guarded hook before main/worker startup.
 */
#include <stdint.h>
#include <stddef.h>
#include "rtsp_sequence_wrap.h"
#include "aacenc_lib.h"
#include "aacdecoder_lib.h"
extern int printf(const char *,...);
extern int fflush(void *);
extern int snprintf(char *,unsigned,const char *,...);
extern char *getenv(const char *);
extern int strcmp(const char *,const char *);
extern int memcmp(const void *,const void *,unsigned);
extern void *memcpy(void *,const void *,unsigned);
extern void *memmove(void *,const void *,unsigned);
extern void *mmap(void *,unsigned,int,int,int,long);
extern int mprotect(void *,unsigned,int);
extern int cacheflush(void *,int,int);
extern int readlink(const char *,char *,unsigned);
extern int open(const char *,int,...);
extern int close(int);
extern long write(int,const void *,unsigned);
extern long read(int,void *,unsigned);
extern unsigned alarm(unsigned);
extern int nice(int);
extern int gettimeofday(void *,void *);
extern void _exit(int);
struct tv32 {long sec,usec;};
static long milliseconds(void){struct tv32 t;if(gettimeofday(&t,0))_exit(90);return (t.sec%1000000)*1000+t.usec/1000;}
struct audio_frame {uint32_t size,type;uint64_t pts;unsigned char data[4096];};
_Static_assert(offsetof(struct audio_frame,data)==16,"audio_info layout");
_Static_assert(sizeof(INT_PCM)==2,"16-bit PCM required");
static const unsigned char eld_asc[]={0xf8,0xf0,0x31,0x36,0,0x9c,0};
static HANDLE_AACDECODER decoder;
static HANDLE_AACENCODER encoder;
static INT_PCM decoded[2048],pending[4096];
static unsigned pending_count,delay_samples;
static uint64_t base_pts,out_samples,input_expected_pts,test_last_pts;
static unsigned clock_gap_resets,test_gap_seen;
static int input_clock_started;
static int clock_started,busy,active_mode;
static unsigned pcm_inputs,inputs,outputs,decode_errors,encode_errors,format_errors,pass_through,resets,ignored;
static int (*original)(void *,struct audio_frame *);
static int test_fd=-1;
static void *owner;
static void status(void){
    char line[640];int n=snprintf(line,sizeof(line),"{\"clock_gap_resets\":%u,\"pcm_inputs\":%u,\"inputs\":%u,\"lc_outputs\":%u,\"decode_errors\":%u,\"encode_errors\":%u,\"format_errors\":%u,\"lc_passthrough\":%u,\"pending_samples\":%u,\"encoder_delay_samples\":%u,\"resets\":%u,\"ignored_empty_frames\":%u}\n",clock_gap_resets,pcm_inputs,inputs,outputs,decode_errors,encode_errors,format_errors,pass_through,pending_count,delay_samples,resets,ignored);
    int fd=open("/tmp/eufy-rtsp-pcm-status.json",1|0x100|0x200,0600);
    if(fd>=0){if(n>0&&(unsigned)n<sizeof(line))write(fd,line,(unsigned)n);close(fd);}
}
static int initialize(void){
    if(encoder&&decoder)return 0;
    decoder=aacDecoder_Open(TT_MP4_RAW,1);if(!decoder)return -1;
    unsigned char *asc=(unsigned char*)eld_asc;unsigned asclen=sizeof(eld_asc);
    if(aacDecoder_ConfigRaw(decoder,&asc,&asclen))return -2;
    if(aacEncOpen(&encoder,1,1))return -3;
    const int params[][2]={{AACENC_AOT,2},{AACENC_SAMPLERATE,16000},{AACENC_CHANNELMODE,MODE_1},
        {AACENC_CHANNELORDER,1},{AACENC_BITRATE,32000},{AACENC_TRANSMUX,TT_MP4_ADTS},{AACENC_AFTERBURNER,0}};
    for(unsigned i=0;i<sizeof(params)/sizeof(params[0]);i++)if(aacEncoder_SetParam(encoder,params[i][0],params[i][1]))return -4;
    if(aacEncEncode(encoder,0,0,0,0))return -5;
    AACENC_InfoStruct info={0};if(aacEncInfo(encoder,&info)||info.inputChannels!=1||info.frameLength!=1024||info.maxOutBufBytes>4096)return -6;
    delay_samples=info.encoderDelay;return 0;
}
static int emit(void *ctx,struct audio_frame *frame){
    outputs++;
    if(test_fd>=0){if(test_last_pts&&frame->pts>test_last_pts+250)test_gap_seen++;test_last_pts=frame->pts;}
    if(test_fd>=0)return write(test_fd,frame->data,frame->size)==(long)frame->size?0:-1;
    return original(ctx,frame);
}
static int convert(void *ctx,struct audio_frame *frame){
    /* Match the stock dispatch gate before doing any codec work. */
    if(original&&(!ctx||!frame||!*(uint32_t*)((char*)ctx+0xfb0)||!*(uint32_t*)((char*)ctx+0x4c75c)||(frame->type!=1&&frame->type!=0)))return original(ctx,frame);
    if(frame&&!frame->size){ignored++;return 0;}
    if(!frame||frame->size<2||frame->size>4096||(frame->type!=1&&frame->type!=0)||(frame->type==0&&frame->size!=960)){format_errors++;return 0;}
    if(__sync_lock_test_and_set(&busy,1)){format_errors++;return 0;}
    int result=0;
    /* Valid mono 16kHz AAC-LC ADTS can use the stock path directly. */
    unsigned char *p=frame->data;
    if(frame->type==1&&frame->size>=7&&p[0]==255&&(p[1]&0xf6)==0xf0&&(p[2]>>6)==1&&((p[2]>>2)&15)==8&&(((p[2]&1)<<2)|(p[3]>>6))==1){
        unsigned length=((unsigned)(p[3]&3)<<11)|((unsigned)p[4]<<3)|(p[5]>>5);
        if(length==frame->size){pass_through++;active_mode=2;result=original?original(ctx,frame):emit(ctx,frame);goto done;}
    }
    inputs++;
    int wanted_mode=frame->type==0?3:1;
    int gap=input_clock_started&&(frame->pts>=input_expected_pts?frame->pts-input_expected_pts>250:input_expected_pts-frame->pts>250);
    if((owner&&owner!=ctx)||(active_mode&&active_mode!=wanted_mode)||gap){
        if(gap)clock_gap_resets++;
        if(decoder)aacDecoder_Close(decoder);decoder=0;
        if(encoder)aacEncClose(&encoder);encoder=0;
        pending_count=0;clock_started=0;input_clock_started=0;resets++;
        if(initialize()){format_errors++;goto done;}
    }
    active_mode=wanted_mode;
    owner=ctx;
    if(!encoder||!decoder){format_errors++;goto done;}
    int error=0;unsigned samples=0;const void *pcm=0;
    if(frame->type==0){pcm_inputs++;samples=480;pcm=frame->data;}
    else {
        unsigned available=frame->size,size=frame->size;unsigned char *data=frame->data;
        if(aacDecoder_Fill(decoder,&data,&size,&available)||available){decode_errors++;goto done;}
        error=aacDecoder_DecodeFrame(decoder,decoded,2048,0);
        if(error){decode_errors++;goto done;}
        CStreamInfo *info=aacDecoder_GetStreamInfo(decoder);
        if(!info||info->sampleRate!=16000||info->numChannels!=1||info->frameSize<=0||info->frameSize>2048){format_errors++;goto done;}
        samples=(unsigned)info->frameSize;pcm=decoded;
    }
    if(pending_count+samples>4096){format_errors++;goto done;}
    input_expected_pts=frame->pts+samples/16;input_clock_started=1;
    if(!clock_started){base_pts=frame->pts;out_samples=0;clock_started=1;}
    memcpy(pending+pending_count,pcm,samples*sizeof(INT_PCM));pending_count+=samples;
    while(pending_count>=1024){
        struct audio_frame output={0};output.type=1;
        uint64_t elapsed=out_samples/16,delay=delay_samples/16;
        output.pts=base_pts+elapsed>=delay?base_pts+elapsed-delay:0;
        void *ip=pending,*op=output.data;int iid=IN_AUDIO_DATA,oid=OUT_BITSTREAM_DATA,is=2048,os=4096,ie=2,oe=1;
        AACENC_BufDesc in={1,&ip,&iid,&is,&ie},out={1,&op,&oid,&os,&oe};AACENC_InArgs ia={1024,0};AACENC_OutArgs oa={0};
        error=aacEncEncode(encoder,&in,&out,&ia,&oa);
        if(error||oa.numInSamples!=1024||oa.numOutBytes<0||oa.numOutBytes>4096){encode_errors++;pending_count=0;break;}
        pending_count-=1024;memmove(pending,pending+1024,pending_count*sizeof(INT_PCM));
        if(oa.numOutBytes){output.size=(unsigned)oa.numOutBytes;result=emit(ctx,&output);out_samples+=1024;}
    }
done:
    if(((inputs+pass_through)&127)==0)status();
    __sync_lock_release(&busy);return result;
}
static int install(void){
    char exe[128];int len=readlink("/proc/self/exe",exe,sizeof(exe)-1);if(len<0)return -1;exe[len]=0;
    if(strcmp(exe,"/system/bin/pushMuxer"))return -2;
    const uint32_t expected[]={0x27bdffb8,0xafbf0044,0xafbe0040,0x03a0f021};
    uint32_t *entry=(uint32_t*)0x4173bc;
    if(memcmp(entry,expected,sizeof(expected))||
       rtsp_sequence_guard((const uint32_t *)0x4071f4,(const uint32_t *)0x40722c))return -3;
    /* Original AAC-LC SDP and ADTS packetization must be present. */
    if(*(uint32_t*)0x41ddf0!=0x2442fff9||*(uint32_t*)0x41de10!=0x24430007||*(uint32_t*)0x41de18!=0x2442fff9||*(uint32_t*)0x41de34!=0x24420009||memcmp((void*)0x42daa0,"g=%02x%02x",10))return -4;
    uint32_t *trampoline=mmap(0,4096,3,0x802,-1,0);if(trampoline==(void*)-1)return -5;
    memcpy(trampoline,expected,sizeof(expected));
    /* Absolute jump back; t9 must retain the original non-PIC function value. */
    trampoline[4]=0x3c190041;trampoline[5]=0x373973cc;trampoline[6]=0x03200008;trampoline[7]=0;
    rtsp_sequence_bridge(trampoline+8,0x407204);
    rtsp_sequence_bridge(trampoline+17,0x40723c);
    if(cacheflush(trampoline,104,3)||mprotect(trampoline,4096,5))return -6;
    original=(int(*)(void*,struct audio_frame*))trampoline;
    if(mprotect((void*)0x417000,4096,7)||mprotect((void*)0x407000,4096,7))return -7;
    uintptr_t target=(uintptr_t)convert;
    entry[0]=0x3c190000|(target>>16);entry[1]=0x37390000|(target&65535);entry[2]=0x03200008;entry[3]=0;
    rtsp_sequence_jump((uint32_t *)0x4071f4,(uint32_t)(uintptr_t)(trampoline+8));
    rtsp_sequence_jump((uint32_t *)0x40722c,(uint32_t)(uintptr_t)(trampoline+17));
    if(cacheflush(entry,16,3)||mprotect((void*)0x417000,4096,5)||
       cacheflush((void*)0x407000,4096,3)||mprotect((void*)0x407000,4096,5))_exit(92);
    return 0;
}
static int selftest(void){
    alarm(20);nice(10);HANDLE_AACENCODER source=0;
    if(aacEncOpen(&source,0,1))return -1;
    const int params[][2]={{AACENC_AOT,39},{AACENC_SAMPLERATE,16000},{AACENC_CHANNELMODE,MODE_1},
        {AACENC_CHANNELORDER,1},{AACENC_BITRATE,32000},{AACENC_TRANSMUX,TT_MP4_RAW},{AACENC_SBR_MODE,1},{AACENC_GRANULE_LENGTH,480},{AACENC_AFTERBURNER,0}};
    for(unsigned i=0;i<sizeof(params)/sizeof(params[0]);i++)if(aacEncoder_SetParam(source,params[i][0],params[i][1]))return -2;
    if(aacEncEncode(source,0,0,0,0))return -3;
    AACENC_InfoStruct info={0};if(aacEncInfo(source,&info)||info.inputChannels!=1||info.frameLength>2048)return -4;
    printf("{\"synthetic_eld_frame_length\":%u,\"asc\":\"",info.frameLength);for(unsigned i=0;i<info.confSize&&i<64;i++)printf("%02x",info.confBuf[i]);printf("\"}\n");
    unsigned char *source_asc=info.confBuf;unsigned source_asc_size=info.confSize;
    if(aacDecoder_ConfigRaw(decoder,&source_asc,&source_asc_size))return -5;
    test_fd=open("/tmp/eufy-eld-to-lc-synthetic.aac",1|0x100|0x400,0600);if(test_fd<0)return -6;
    INT_PCM pcm[2048];unsigned rng=1;long started=milliseconds();
    for(unsigned f=0;f<1000;f++){
        for(unsigned n=0;n<info.frameLength;n++){rng=rng*1664525u+1013904223u;pcm[n]=(short)((((f*info.frameLength+n)%40)<20?6000:-6000)+(int)(rng>>20)-2048);}
        struct audio_frame frame={0};frame.type=1;frame.pts=10000+(uint64_t)f*info.frameLength/16;
        void *ip=pcm,*op=frame.data;int iid=IN_AUDIO_DATA,oid=OUT_BITSTREAM_DATA,is=info.frameLength*2,os=4096,ie=2,oe=1;
        AACENC_BufDesc in={1,&ip,&iid,&is,&ie},out={1,&op,&oid,&os,&oe};AACENC_InArgs ia={(int)info.frameLength,0};AACENC_OutArgs oa={0};
        if(aacEncEncode(source,&in,&out,&ia,&oa)||oa.numInSamples!=(int)info.frameLength)return -7;
        if(oa.numOutBytes>0){frame.size=(unsigned)oa.numOutBytes;convert((void*)1,&frame);}
    }
    close(test_fd);test_fd=-1;aacEncClose(&source);alarm(0);status();
    printf("{\"synthetic_transcode\":true,\"wall_ms\":%ld,\"inputs\":%u,\"outputs\":%u,\"decode_errors\":%u,\"encode_errors\":%u,\"format_errors\":%u}\n",milliseconds()-started,inputs,outputs,decode_errors,encode_errors,format_errors);
    return decode_errors||encode_errors||format_errors||!outputs?-8:0;
}
static int read_exact(void *buffer,unsigned size){
    unsigned char *p=buffer;unsigned done=0;
    while(done<size){long n=read(0,p+done,size-done);if(n<=0)return done?-1:(int)n;done+=(unsigned)n;}
    return 1;
}
static int stdin_test(void){
    alarm(20);test_fd=1;
    for(unsigned i=0;i<400;i++){
        struct audio_frame frame={0};int r=read_exact(&frame.size,4);if(!r)break;if(r<0||frame.size>4096)return -1;
        if(read_exact(&frame.pts,8)!=1||read_exact(frame.data,frame.size)!=1)return -2;
        frame.type=1;convert((void*)1,&frame);
    }
    status();test_fd=-1;alarm(0);
    return decode_errors||encode_errors||format_errors||!outputs?-3:0;
}
static int pcm_selftest(int gap){
    alarm(30);nice(10);
    test_fd=open(gap?"/tmp/eufy-pcm-gap-v2-synthetic.aac":"/tmp/eufy-pcm-v2-synthetic.aac",1|0x100|0x400,0600);if(test_fd<0)return -1;
    unsigned rng=1;long started=milliseconds();
    for(unsigned f=0;f<1000;f++){
        struct audio_frame frame={0};frame.type=0;frame.size=960;frame.pts=10000+(uint64_t)f*30+(gap&&f>=500?1000:0);
        INT_PCM pcm[480];for(unsigned n=0;n<480;n++){rng=rng*1664525u+1013904223u;pcm[n]=(short)((((f*480+n)%40)<20?6000:-6000)+(int)(rng>>20)-2048);}
        memcpy(frame.data,pcm,960);convert((void*)1,&frame);
    }
    unsigned old_outputs=outputs;
    struct audio_frame bad={0};bad.type=0;bad.size=641;convert((void*)1,&bad);bad.size=961;convert((void*)1,&bad);
    if(format_errors!=2||outputs!=old_outputs)return -3;
    format_errors=0;
    close(test_fd);test_fd=-1;alarm(0);status();
    printf("{\"synthetic_gap_requested\":%d,\"clock_gap_resets\":%u,\"observed_output_gaps\":%u,\"malformed_pcm_rejected\":true}\n",gap,clock_gap_resets,test_gap_seen);
    printf("{\"synthetic_pcm\":true,\"wall_ms\":%ld,\"inputs\":%u,\"pcm_inputs\":%u,\"outputs\":%u,\"decode_errors\":%u,\"encode_errors\":%u,\"format_errors\":%u}\n",milliseconds()-started,inputs,pcm_inputs,outputs,decode_errors,encode_errors,format_errors);
    return decode_errors||encode_errors||format_errors||outputs!=468||clock_gap_resets!=(unsigned)gap||test_gap_seen!=(unsigned)gap?-2:0;
}
__attribute__((constructor)) void rtsp_lc_init(void){
    const char *mode=getenv("EUFY_RTSP_PCM");if(!mode)return;
    if(strcmp(mode,"selftest")&&strcmp(mode,"pcm-selftest")&&strcmp(mode,"pcm-gap-selftest")&&strcmp(mode,"stdin")&&strcmp(mode,"pushMuxer"))return;
    int result=initialize();if(!result)result=!strcmp(mode,"pcm-gap-selftest")?pcm_selftest(1):!strcmp(mode,"pcm-selftest")?pcm_selftest(0):!strcmp(mode,"selftest")?selftest():!strcmp(mode,"stdin")?stdin_test():install();
    if(strcmp(mode,"stdin"))printf("{\"rtsp_lc_init\":%d,\"mode\":\"%s\"}\n",result,mode);
    fflush(0);
    if(result)_exit(93);
}
