#include "audio_fanout.h"
#include <stddef.h>
extern void *memcpy(void *,const void *,size_t);
extern void *memmove(void *,const void *,size_t);
extern void *memset(void *,int,size_t);
_Static_assert(sizeof(INT_PCM)==2,"s16 codec ABI required");
void af_close(struct audio_fanout *s) {
    if(!s)return;
    for(unsigned i=0;i<3;i++)if(s->encoder[i])s->api->close(&s->encoder[i]);
    memset(s,0,sizeof(*s));
}
static const struct af_api default_api={aacEncOpen,aacEncClose,aacEncoder_SetParam,aacEncEncode,aacEncInfo};
int af_init(struct audio_fanout *s) {return af_init_with_api(s,&default_api);}
static int init_codec(struct audio_fanout *s,unsigned i) {
        const struct af_api *api=s->api;
        if(api->open(&s->encoder[i],0,1))goto fail;
        const int params[][2]={{AACENC_AOT,i?39:2},{AACENC_SAMPLERATE,i==AF_ELD16?16000:(i?24000:48000)},
          {AACENC_CHANNELMODE,MODE_1},{AACENC_CHANNELORDER,1},{AACENC_BITRATE,i?64000:128000},
          {AACENC_TRANSMUX,TT_MP4_RAW},{AACENC_AFTERBURNER,0}};
        for(unsigned j=0;j<sizeof(params)/sizeof(params[0]);j++)
            if(api->set(s->encoder[i],params[j][0],params[j][1]))goto fail;
        if(i && (api->set(s->encoder[i],AACENC_SBR_MODE,1) ||
                 api->set(s->encoder[i],AACENC_GRANULE_LENGTH,480)))goto fail;
        if(api->encode(s->encoder[i],0,0,0,0))goto fail;
        AACENC_InfoStruct info={0};
        if(api->info(s->encoder[i],&info)||info.inputChannels!=1||
           info.frameLength!=(i?480u:1024u)||info.maxOutBufBytes>sizeof(s->output)||
           !info.confSize||info.confSize>sizeof(s->asc[i]))goto fail;
        memcpy(s->asc[i],info.confBuf,info.confSize);s->asc_size[i]=info.confSize;s->delay[i]=info.encoderDelay;
    return 0;
fail:if(s->encoder[i])api->close(&s->encoder[i]);return -2;
}
int af_init_with_api(struct audio_fanout *s,const struct af_api *api) {
    if(!s || !api || !api->open || !api->close || !api->set || !api->encode || !api->info || s->encoder[0] || s->encoder[1] || s->encoder[2])return -1;
    memset(s,0,sizeof(*s));s->api=api;
    if(init_codec(s,0)||init_codec(s,1)){af_close(s);return -2;}
    s->live_active=1;return 0;
}
static int encode(struct audio_fanout *s,unsigned codec,INT_PCM *pcm,unsigned count,af_emit emit,void *opaque) {
    void *ip=pcm,*op=s->output;
    int iid=IN_AUDIO_DATA,oid=OUT_BITSTREAM_DATA,is=(int)(count*2),os=sizeof(s->output),ie=2,oe=1;
    AACENC_BufDesc in={1,&ip,&iid,&is,&ie},out={1,&op,&oid,&os,&oe};
    AACENC_InArgs ia={(int)count,0};AACENC_OutArgs oa={0};
    if(s->api->encode(s->encoder[codec],&in,&out,&ia,&oa)||oa.numInSamples!=(int)count||
       oa.numOutBytes<0||(unsigned)oa.numOutBytes>sizeof(s->output))return -1;
    if(oa.numOutBytes) {
        struct af_packet p={(enum af_codec)codec,s->output,(unsigned)oa.numOutBytes,
            codec==AF_ELD16?16000u:(codec?24000u:48000u),count,s->delay[codec],codec?47u:0u,s->output_samples[codec]};
        if(emit(opaque,&p))return -1;
        s->output_samples[codec]+=count;
    }
    return 0;
}
int af_process_rates(struct audio_fanout *s,const INT_PCM pcm[960],unsigned live,af_emit emit,void *opaque) {
    if(!s||!pcm||!emit||!s->encoder[0]||s->failed||s->pending_count>1023||s->pending16_count>479||live>3||s->input_samples>UINT64_MAX-960)return -1;
    for(unsigned i=1;i<3;i++) {
        unsigned bit=1u<<(i-1);
        struct audio_downsample *filter=i==AF_ELD24?&s->filter:&s->filter16;
        if(!(live&bit)&&(s->live_active&bit)) {
            if(s->api->close(&s->encoder[i]))goto fail;
            audio_downsample_reset(filter);
            if(i==AF_ELD16)s->pending16_count=0;
            s->live_active&=~bit;
        }
        if(!(live&bit))continue;
        if(!(s->live_active&bit)) {
            if(init_codec(s,i))goto fail;
            s->output_samples[i]=s->input_samples/(i==AF_ELD24?2:3);
            s->live_active|=bit;
        }
        if(i==AF_ELD24) {
            INT_PCM low[480];
            if(audio_downsample_process(filter,pcm,960,low,480)!=480 || encode(s,i,low,480,emit,opaque))goto fail;
        } else {
            if(audio_downsample16_process(filter,pcm,960,s->pending16+s->pending16_count,320)!=320)goto fail;
            s->pending16_count+=320;
            if(s->pending16_count>=480) {
                if(encode(s,i,s->pending16,480,emit,opaque))goto fail;
                s->pending16_count-=480;
                memmove(s->pending16,s->pending16+480,s->pending16_count*sizeof(*pcm));
            }
        }
    }
    memcpy(s->pending+s->pending_count,pcm,960*sizeof(*pcm));s->pending_count+=960;
    if(s->pending_count>=1024) {
        if(encode(s,0,s->pending,1024,emit,opaque))goto fail;
        s->pending_count-=1024;
        memmove(s->pending,s->pending+1024,s->pending_count*sizeof(*pcm));
    }
    s->input_samples+=960;return 0;
fail:s->failed=1;return -2;
}
int af_process(struct audio_fanout *s,const INT_PCM pcm[960],af_emit emit,void *opaque) {
    return af_process_demand(s,pcm,1,emit,opaque);
}

int af_process_demand(struct audio_fanout *s,const INT_PCM pcm[960],unsigned live,af_emit emit,void *opaque) {
    if(live>1)return -1;
    return af_process_rates(s,pcm,live,emit,opaque);
}
