/* Experimental video capture-time prototype. Not in normal firmware/services.
 * Exact vendor T84x0 2.3.2.4 addresses; the test harness guards the stock ELF.
 * This removes video scheduling age, not real capture gaps. Audio is unchanged.
 * Hardware A/V sync and clock-step behaviour remain release gates.
 */
#include <stdint.h>
#include <stddef.h>
#define NAS_CALLBACK 0x5bc718u
#define NAS_CONTEXT 0xa5d2f0u
#define HOME_CONTEXT 0x48746cu
/* Only written by the constructor, before workers. */
uint32_t eufy_capture_homekit_enabled;
/* Diagnostic state: 0 uninitialized, 1 initializing, 2 anchored, 3 latched off.
 * No spin/wait: a competing initializer uses native timing for that frame.
 * A changed IMP origin disables correction until process restart, even if the
 * origin later returns to its old value. Never compare frames across epochs.
 */
volatile uint32_t eufy_capture_epoch_state;
uint32_t eufy_capture_recording_callback;
/* Constructor-only binding: no registration changes after capture begins. */
int eufy_capture_recording_bind(uint32_t callback) {
    if(callback<0x10000u || callback>=0x7fff0000u || (callback&3) ||
       callback==NAS_CALLBACK || callback==HOME_CONTEXT || callback==0x487668u ||
       eufy_capture_epoch_state)return -1;
    uint32_t previous=__sync_val_compare_and_swap(&eufy_capture_recording_callback,0,callback);
    return previous && previous!=callback ? -1 : 0;
}
static uint32_t origin_low,origin_high;
static int epoch_ok(void) {
    volatile uint32_t *offset=(void *)0x11fecf8;
    uint32_t lo=offset[0],hi=offset[1];
    if(lo!=offset[0] || hi!=offset[1]) {
        __sync_lock_test_and_set(&eufy_capture_epoch_state,3);return 0;
    }
    uint32_t stage=__sync_val_compare_and_swap(&eufy_capture_epoch_state,0,1);
    if(stage==0) {
        origin_low=lo;origin_high=hi;__sync_synchronize();
        if(__sync_val_compare_and_swap(&eufy_capture_epoch_state,1,2)!=1)return 0;
    } else if(stage!=2)return 0;
    __sync_synchronize();
    if(origin_low!=lo || origin_high!=hi) {
        __sync_lock_test_and_set(&eufy_capture_epoch_state,3);return 0;
    }
    return eufy_capture_epoch_state==2;
}

uint64_t eufy_capture_select(uint32_t callback, const uint32_t *pack,
                            uint32_t count, uint64_t native) {
    uintptr_t address=(uintptr_t)pack;
    int selected=callback==NAS_CALLBACK ||
                 (eufy_capture_recording_callback && callback==eufy_capture_recording_callback) || (eufy_capture_homekit_enabled &&
                 (callback==0x48746c || callback==0x487668));
    if(!selected || !count || count>10 || address<0x10000 ||
       (address&3) || address>0x7ffff000u-count*32u) return native;
    uint64_t pts=(uint64_t)pack[2]|((uint64_t)pack[3]<<32);
    if(!pts || !epoch_ok())return native;
    for(uint32_t i=1;i<count;i++)
        if(pack[i*8+2]!=(uint32_t)pts || pack[i*8+3]!=(uint32_t)(pts>>32))return native;
    return pts;
}

/* Stateless wall-clock mapping avoids accumulating a once-anchored raw/wall
 * clock-rate error. A <=2 ms sampling bracket bounds scheduling uncertainty.
 * Rejected samples use native wall time. Wall-clock steps are deliberately not
 * hidden: the native audio path and stream bases still follow that clock.
 */
uint64_t eufy_capture_wall(uint64_t capture, uint32_t context) {
    uint64_t (*wall_now)(void)=(void *)0x52b480;
    uint64_t (*imp_now)(void)=(void *)0x832950;
    volatile uint32_t *offset=(void *)0x11fecf8;
    int home=context==HOME_CONTEXT && eufy_capture_homekit_enabled;
    if((context!=NAS_CONTEXT && !home) || !capture || !epoch_ok())return wall_now();
    uint64_t wall=0;
    for(unsigned attempt=0;attempt<3;attempt++) {
        uint32_t lo=offset[0],hi=offset[1];
        uint64_t before=imp_now();
        wall=wall_now();
        uint64_t after=imp_now();
        if(!epoch_ok())return wall;
        if(lo!=offset[0] || hi!=offset[1]) {
            __sync_lock_test_and_set(&eufy_capture_epoch_state,3);return wall;
        }
        if(after<before || after-before>2000)continue;
        uint64_t middle=before+(after-before)/2;
        if(capture>middle || middle-capture>2000000)return wall;
        uint32_t age=(uint32_t)(middle-capture)/1000;
        if(wall<age)return wall;
        uint64_t mapped=wall-age;
        if(home)return mapped;
        /* Native stream timing subtracts this base; prevent a new underflow
         * when the source frame predates a just-created stream. */
        volatile uint32_t *base=(void *)(uintptr_t)(context+0x4b674);
        uint32_t low=base[0],high=base[1];
        if(low!=base[0] || high!=base[1] || mapped<((uint64_t)low|((uint64_t)high<<32)))return wall;
        return mapped;
    }
    return wall;
}
