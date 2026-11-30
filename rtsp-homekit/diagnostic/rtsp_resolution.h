/* RTSP and SD recording at 2304x1296 on the 2.3.2.6 vendor program. Every
 * start of encoder channel 0 goes through jz_stream_start, so its size is
 * set there, before main, whichever vendor path asked for the start.
 */
#ifndef EUFY_RTSP_RESOLUTION_H
#define EUFY_RTSP_RESOLUTION_H
#include "homekit_talk.h"

/* jz_stream_start's size clamp for device types 34 and 35; this camera is 31. */
#define RES_SITE 0x609fd8u
#define RES_WORDS 10u
#define RES_MIN_KBPS 1000u
#define RES_MAX_KBPS 2000u            /* jz_stream_start refuses more (the profile's ceiling) */
/* main's video memory pools: pool0 feeds channel 0, pool1 HomeKit's channel 1.
 * 2K channel 0 needs 21.56 MB and 1080p HomeKit 14.12 MB, so HomeKit must run
 * 1080p; the total stays stock. */
#define RES_POOL_SITE 0x477e28u       /* pool0: lui v0,0xea; ori a1,v0,0xc000 */
#define RES_POOL1_SITE 0x477e44u      /* pool1: lui v0,0x13b; ori a1,v0,0xa000 */
#define RES_POOL0_2K 0x14ba000u
#define RES_POOL1_2K 0xdac000u
/* zx_start_stream's expected RTSP frame width; frames of any other width are dropped. */
#define RES_PUSH_SITE 0x5bda04u       /* addiu v1,zero,1920 */
#define RES_PUSH_STOCK 0x24030780u
#define RES_PUSH_2K 0x24030900u

enum talk_result resolution_install(const struct talk_ops *,uint32_t kbps);
#endif
