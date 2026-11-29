/* HomeKit Talk on the 2.3.2.6 vendor program: publish its unused Speaker
 * service and play the audio Home sends back. Installed pre-main only.
 */
#ifndef EUFY_HOMEKIT_TALK_H
#define EUFY_HOMEKIT_TALK_H
#include <stdint.h>
#include <stddef.h>

#define TALK_SITE 0x49796cu          /* UDPInputThread: jal HAPRTPStreamPushPacket */
#define TALK_PUSH_PACKET 0x6afff4u
#define TALK_POLL_PAYLOAD 0x6b0bf0u
#define TALK_SPEAKER_PUSH 0x4d81c4u   /* HAPPlatformSpeakerPushData */
#define TALK_SPEAK_TIMER 0x5495ccu    /* start_speak_en_timer: amplifier on for 5 s */
#define TALK_SERVICES 0x9111acu       /* accessory 0x911188 + 0x24 */
#define TALK_STOCK_TABLE 0xa5a268u
#define TALK_SPEAKER 0x90ec48u
#define TALK_OFFER 0x911480u         /* live audio offer; byte 3 is the rate mask */
#define TALK_OFFER_BOTH 0x06010100u  /* 16 and 24 kHz, as audio_dispatch48 sets it */
#define TALK_OFFER_16 0x02010100u    /* 16 kHz only, the vendor's own offer */
#define TALK_STUB 0x0f000000u         /* jal reaches only the first 256 MiB */
#define TALK_PAYLOAD_MAX 4096u        /* the thread's receive buffer */
#define TALK_STOCK_SERVICES 10u

/* 24 kHz: the vendor's static FDK decoder, opened a second time. */
#define TALK_DECODE_SITE 0x61a6e0u    /* EUFYHAL_FDKAACLC_AudioPlay: jal zx_aac_decoder */
#define TALK_VENDOR_DECODE 0x6075acu  /* zx_aac_decoder(length, bytes, pcm): samples */
#define TALK_DEC_OPEN 0x6e36e8u
#define TALK_DEC_CONFIG 0x6e1218u
#define TALK_DEC_PARAM 0x6e14fcu
#define TALK_DEC_FILL 0x6e1a3cu
#define TALK_DEC_FRAME 0x6e1b10u
#define TALK_DEC_INFO 0x6e3904u
#define TALK_DEC_CLOSE 0x6e3648u
#define TALK_FRAME_24 480u            /* 20 ms at 24 kHz */
#define TALK_FRAME_16 320u            /* the same 20 ms at the speaker's 16 kHz */
#define TALK_TAPS 56u                 /* per phase of the 3:2 resampler */

enum talk_mode {TALK_OFF,TALK_COUNT,TALK_PLAY,TALK_PLAY24};
enum talk_result {TALK_INSTALLED,TALK_REJECTED,TALK_RESTORED,TALK_FATAL};
struct talk_stats {
    uint32_t mode,payloads,bytes,played,skipped,amplifier,decoded,errors;
    uint64_t amplifier_ms,status_ms;
};
struct talk_ops {
    int (*read)(void *,uint32_t,uint32_t *);
    int (*write)(void *,uint32_t,uint32_t);
    int (*protect)(void *,uint32_t,int);
    int (*flush)(void *,uint32_t,unsigned);
    uint32_t (*map)(void *,uint32_t);
    void *context;
};
extern struct talk_stats talk_stats;
enum talk_result talk_install(const struct talk_ops *,int mode,uint32_t push,uint32_t decode);
void talk_push_packet(void *stream,void *bytes,size_t length,size_t *payload,uint64_t now);
int talk_decode(int length,unsigned char *bytes,int16_t *pcm);
void talk_resample(const int16_t *in,int16_t *out);
/* Supplied by the module's platform file, or by the emulation fixture. */
uint64_t talk_now_ms(void);
void talk_report(const struct talk_stats *);
#endif
