#include "homekit_talk.h"

#define FN(a,t) ((t)(uintptr_t)(a))
typedef void (*push_packet_fn)(void *,void *,size_t,size_t *,uint64_t);
typedef void (*poll_payload_fn)(void *,void *,size_t,size_t *,uint64_t *);
typedef void (*speaker_push_fn)(void *,void *,const void *,size_t,uint64_t);
typedef void (*speak_timer_fn)(void);
typedef int (*vendor_decode_fn)(int,unsigned char *,int16_t *);
typedef void *(*dec_open_fn)(int,uint32_t);
typedef int (*dec_config_fn)(void *,unsigned char **,const uint32_t *);
typedef int (*dec_param_fn)(void *,int,int);
typedef int (*dec_fill_fn)(void *,unsigned char **,const uint32_t *,uint32_t *);
typedef int (*dec_frame_fn)(void *,int16_t *,int,uint32_t);
typedef const int32_t *(*dec_info_fn)(void *);
typedef void (*dec_close_fn)(void *);

#define TALK_SITE_CALL 0x0c1abffdu    /* jal HAPRTPStreamPushPacket */
#define TALK_DECODE_CALL 0x0c181d6bu  /* jal zx_aac_decoder */

struct talk_stats talk_stats;
static uint32_t talk_table[TALK_STOCK_SERVICES+2];

/* Read from T8410_v2.3.2.6/appfs/bin/home_security; test_homekit_talk checks them. */
static const struct {uint32_t address,word;} talk_guards[]={
    {0x497968,0x8fc40050},{0x49796c,0x0c1abffd},{0x497970,0},{0x497974,0x0c125bdf},
    {0x6afff4,0x3c19006b},{0x6afff8,0x2739fffc},{0x6afffc,0x3c1c00b4},{0x6b0000,0x27bdff98},
    {0x6b0bf0,0x27bdffc8},{0x6b0bf4,0x3c1c00b4},{0x6b0bf8,0xafb00024},{0x6b0bfc,0x279c0a90},
    {0x4d81c4,0x27bdffc0},{0x4d81c8,0xafbf003c},{0x4d81cc,0xafbe0038},{0x4d81d0,0x03a0f021},
    {0x5495cc,0x27bdffc8},{0x5495d0,0xafbf0034},{0x5495d4,0xafbe0030},{0x5495d8,0x03a0f021},
    {0x90ec48,0x60},{0x90ec4c,0},{0x90ec50,0x9cd2f8},{0x90ec64,0xa5a0b8},
    {TALK_SERVICES,TALK_STOCK_TABLE},
    {0x61a6dc,0x8fc60038},{0x61a6e0,0x0c181d6b},{0x61a6e4,0},{0x61a6e8,0xafc20040},
    {0x6075ac,0x27bdffc8},{0x6075b0,0xafbf0034},{0x6e36e8,0x27bdffc8},{0x6e36ec,0xafb1002c},
    {0x6e1218,0x27bdffd0},{0x6e121c,0xafb30024},{0x6e14fc,0x27bdffd0},{0x6e1500,0xafbf002c},
    {0x6e1a3c,0x27bdffc0},{0x6e1a40,0xafb3002c},{0x6e1b10,0x27bdeba8},{0x6e1b14,0xafbf1454},
    {0x6e3904,0x27bdffe0},{0x6e3908,0xafbf001c},{0x6e3648,0x10800025},{0x6e364c,0},
};
static const uint32_t talk_stock[TALK_STOCK_SERVICES+1]={
    0x90e440,0x90e510,0x90e668,0x90e900,0x90ea80,0x90efc0,0x90ed78,0x90f220,0x90eb70,0x90f318,0};

/* Apple's AAC-ELD at 24 kHz: mono, 480 samples, low-delay SBR (headers also in band). */
static unsigned char talk_asc24[7]={0xf8,0xec,0x31,0x24,0xa0,0x8c,0x00};
static void *talk_decoder;
static uint32_t talk_decoder_failed;
static const void *talk_session;
static uint64_t talk_session_ms;
static unsigned char *talk_from,*talk_to;   /* the payload the vendor speaker path is playing */
static int16_t talk_pcm[1024];
static int16_t talk_history[TALK_FRAME_24+TALK_TAPS-1];

/* Phase 0 of a 112-tap Kaiser low-pass at 48 kHz (7.5 kHz, beta 6.5) in Q15; phase 1 is it reversed. */
static const int16_t talk_taps[TALK_TAPS]={
    -3,5,3,-18,13,24,-50,7,81,-92,-44,187,-110,-181,333,-41,-447,471,212,-875,500,819,-1525,197,
    2322,-2847,-1710,13810,19663,5262,-4350,302,2017,-1379,-416,1164,-455,-509,639,-55,-408,296,
    92,-257,99,107,-128,10,71,-47,-13,32,-11,-9,9,0};

void talk_resample(const int16_t *in,int16_t *out) {
    int16_t *x=talk_history;
    for(unsigned i=0;i<TALK_FRAME_24;i++)x[TALK_TAPS-1+i]=in[i];
    for(unsigned n=0;n<TALK_FRAME_16;n++) {
        /* Output n falls at input 3n/2; the taps' absolute sum keeps this within 32 bits. */
        const int16_t *newest=x+TALK_TAPS-1+(3*n-(n&1))/2;
        int32_t sum=1<<14;
        for(unsigned j=0;j<TALK_TAPS;j++)sum+=(int32_t)talk_taps[n&1?TALK_TAPS-1-j:j]*newest[-(int)j];
        sum>>=15;out[n]=(int16_t)(sum>32767?32767:sum<-32768?-32768:sum);
    }
    for(unsigned i=0;i<TALK_TAPS-1;i++)x[i]=x[TALK_FRAME_24+i];
}

static int talk_open(void) {
    if(talk_decoder||talk_decoder_failed)return talk_decoder!=0;
    /* Raw transport, one layer, as the vendor opens its own 16 kHz decoder. */
    void *h=FN(TALK_DEC_OPEN,dec_open_fn)(0,1);
    unsigned char *config=talk_asc24;const uint32_t length=sizeof talk_asc24;
    if(h&&!FN(TALK_DEC_CONFIG,dec_config_fn)(h,&config,&length)){talk_decoder=h;return 1;}
    if(h)FN(TALK_DEC_CLOSE,dec_close_fn)(h);
    talk_decoder_failed=1;return 0;
}

static volatile int talk_busy;
/* One talker at a time: the vendor play path has static buffers and each decoder one stream's state. */
static int talk_claim(const void *stream,uint64_t ms,uint32_t rate) {
    if(__sync_lock_test_and_set(&talk_busy,1))return 0;
    if((talk_session&&stream!=talk_session&&ms-talk_session_ms<1000)||(rate==24000&&!talk_open())) {
        __sync_lock_release(&talk_busy);return 0;
    }
    return 1;
}

int talk_decode(int length,unsigned char *bytes,int16_t *pcm) {
    if(!talk_decoder||length<=0||bytes<talk_from||bytes>=talk_to||(size_t)(talk_to-bytes)<(size_t)length)
        return FN(TALK_VENDOR_DECODE,vendor_decode_fn)(length,bytes,pcm);
    unsigned char *in=bytes;const uint32_t size=(uint32_t)length;uint32_t valid=size;const int32_t *info;
    if(FN(TALK_DEC_FILL,dec_fill_fn)(talk_decoder,&in,&size,&valid)||
       FN(TALK_DEC_FRAME,dec_frame_fn)(talk_decoder,talk_pcm,sizeof talk_pcm/sizeof talk_pcm[0],0)||
       !(info=FN(TALK_DEC_INFO,dec_info_fn)(talk_decoder))||info[0]!=24000||info[1]!=TALK_FRAME_24||info[2]!=1) {
        talk_stats.errors++;return 0;
    }
    talk_resample(talk_pcm,pcm);talk_stats.decoded++;
    return TALK_FRAME_16;
}

void talk_push_packet(void *stream,void *bytes,size_t length,size_t *payload,uint64_t now) {
    FN(TALK_PUSH_PACKET,push_packet_fn)(stream,bytes,length,payload,now);
    if(talk_stats.mode==TALK_OFF||!stream)return;
    uint32_t rate=((const uint32_t *)stream)[1];
    /* The vendor poll stops the program for any other clock, video included. */
    if(rate!=8000&&rate!=16000&&rate!=24000)return;
    unsigned char audio[TALK_PAYLOAD_MAX];size_t got=0;uint64_t sample=0;
    FN(TALK_POLL_PAYLOAD,poll_payload_fn)(stream,audio,sizeof audio,&got,&sample);
    if(!got)return;
    uint64_t ms=talk_now_ms();
    talk_stats.payloads++;talk_stats.bytes+=got;
    /* The vendor decoder is opened for 16 kHz ELD only; ours takes 24 kHz. */
    int play=((talk_stats.mode==TALK_PLAY||talk_stats.mode==TALK_PLAY24)&&rate==16000)||
             (talk_stats.mode==TALK_PLAY24&&rate==24000);
    if(!play||!talk_claim(stream,ms,rate))talk_stats.skipped++;
    else {
        if(!talk_stats.amplifier||ms-talk_stats.amplifier_ms>=1000) {
            FN(TALK_SPEAK_TIMER,speak_timer_fn)();
            talk_stats.amplifier++;talk_stats.amplifier_ms=ms;
        }
        if(rate==24000) {
            if(stream!=talk_session||ms-talk_session_ms>=1000) {
                FN(TALK_DEC_PARAM,dec_param_fn)(talk_decoder,0x603,1);   /* AAC_TPDEC_CLEAR_BUFFER */
                for(unsigned i=0;i<TALK_TAPS-1;i++)talk_history[i]=0;
            }
            talk_from=audio;talk_to=audio+got;
        }
        talk_session=stream;talk_session_ms=ms;
        FN(TALK_SPEAKER_PUSH,speaker_push_fn)(0,0,audio,got,sample);
        talk_from=talk_to=0;
        talk_stats.played++;
        __sync_lock_release(&talk_busy);
    }
    if(talk_stats.payloads==1||ms-talk_stats.status_ms>=1000){talk_stats.status_ms=ms;talk_report(&talk_stats);}
}

static int talk_is(const struct talk_ops *o,uint32_t address,uint32_t expected) {
    uint32_t value;return !o->read(o->context,address,&value)&&value==expected;
}
static int talk_set(const struct talk_ops *o,uint32_t address,uint32_t value) {
    return o->write(o->context,address,value)||!talk_is(o,address,value);
}
static int talk_restore_call(const struct talk_ops *o,uint32_t address,uint32_t call) {
    const uint32_t page=address&~4095u;
    return o->protect(o->context,page,7)||talk_set(o,address,call)||
           o->flush(o->context,address,4)||o->protect(o->context,page,5);
}

enum talk_result talk_install(const struct talk_ops *o,int mode,uint32_t push,uint32_t decode) {
    const uint32_t site=TALK_SITE&~4095u,site24=TALK_DECODE_SITE&~4095u,services=TALK_SERVICES&~4095u,
                   table=(uint32_t)(uintptr_t)talk_table;
    const int play24=mode==TALK_PLAY24;
    if((mode!=TALK_COUNT&&mode!=TALK_PLAY&&!play24)||!push||(push&3)||(play24&&(!decode||(decode&3)))||talk_stats.mode)
        return TALK_REJECTED;
    for(unsigned i=0;i<sizeof talk_guards/sizeof talk_guards[0];i++)
        if(!talk_is(o,talk_guards[i].address,talk_guards[i].word))return TALK_REJECTED;
    for(unsigned i=0;i<=TALK_STOCK_SERVICES;i++)if(!talk_is(o,TALK_STOCK_TABLE+4*i,talk_stock[i]))return TALK_REJECTED;
    if(!talk_is(o,TALK_OFFER,TALK_OFFER_BOTH))return TALK_REJECTED;
    /* The stub stays mapped even if a later step refuses; nothing points at it. */
    const uint32_t stub=o->map(o->context,TALK_STUB),words=play24?8:4;
    const uint32_t code[8]={0x3c190000|push>>16,0x37390000|(push&65535),0x03200008,0,
                            0x3c190000|decode>>16,0x37390000|(decode&65535),0x03200008,0};
    if(stub!=TALK_STUB)return TALK_REJECTED;
    for(unsigned i=0;i<words;i++)if(talk_set(o,stub+4*i,code[i]))return TALK_REJECTED;
    if(o->flush(o->context,stub,4*words)||o->protect(o->context,stub,5))return TALK_REJECTED;
    for(unsigned i=0;i<TALK_STOCK_SERVICES;i++)talk_table[i]=talk_stock[i];
    talk_table[TALK_STOCK_SERVICES]=TALK_SPEAKER;talk_table[TALK_STOCK_SERVICES+1]=0;
    const uint32_t call=0x0c000000|(stub>>2&0x03ffffff),call24=0x0c000000|((stub+16)>>2&0x03ffffff);
    /* Home uses one rate both ways; without our decoder only 16 kHz can play. */
    const uint32_t offer=play24?TALK_OFFER_BOTH:TALK_OFFER_16;
    if(o->protect(o->context,services,3))return TALK_REJECTED;
    if(o->protect(o->context,site,7))return TALK_REJECTED;
    if(play24&&o->protect(o->context,site24,7))return TALK_REJECTED;
    if(talk_set(o,TALK_SERVICES,table)||talk_set(o,TALK_OFFER,offer)||talk_set(o,TALK_SITE,call)||
       (play24&&talk_set(o,TALK_DECODE_SITE,call24))||
       o->flush(o->context,TALK_SITE,4)||o->protect(o->context,site,5)||
       (play24&&(o->flush(o->context,TALK_DECODE_SITE,4)||o->protect(o->context,site24,5)))||
       !talk_is(o,TALK_SITE,call)||!talk_is(o,TALK_SERVICES,table)||!talk_is(o,TALK_OFFER,offer)||
       (play24&&!talk_is(o,TALK_DECODE_SITE,call24))) {
        /* A failed write may still have changed memory. */
        int failed=talk_restore_call(o,TALK_SITE,TALK_SITE_CALL);
        if(play24&&talk_restore_call(o,TALK_DECODE_SITE,TALK_DECODE_CALL))failed=1;
        if(talk_set(o,TALK_SERVICES,TALK_STOCK_TABLE))failed=1;
        if(talk_set(o,TALK_OFFER,TALK_OFFER_BOTH))failed=1;
        return failed?TALK_FATAL:TALK_RESTORED;
    }
    talk_stats.mode=(uint32_t)mode;
    return TALK_INSTALLED;
}
