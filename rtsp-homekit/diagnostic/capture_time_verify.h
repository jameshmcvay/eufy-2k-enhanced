/* Read-only installed-hook verification for the future pre-main launcher gate.
 * The caller establishes exact process/module identity and mapping ownership.
 * No ptrace attach, memory writes or permission changes occur here.
 */
#ifndef EUFY_CAPTURE_TIME_VERIFY_H
#define EUFY_CAPTURE_TIME_VERIFY_H
#include <stdint.h>
#include "capture_time_sites.h"
#include "capture_time_layout.h"
enum capture_mapping_kind {CAPTURE_NATIVE_RX, CAPTURE_MODULE_RX, CAPTURE_MODULE_RW};
struct capture_verify_ops {
    int (*read)(void *,uint32_t,uint32_t *);
    int (*mapped)(void *,uint32_t,uint32_t,enum capture_mapping_kind);
    void *context;
};
enum capture_verify_result {CAPTURE_VERIFIED, CAPTURE_LATCHED_OFF, CAPTURE_MISMATCH};
static enum capture_verify_result capture_verify(const struct capture_verify_ops *o,
        uint32_t base,int home,int startup,uint32_t *epoch_out) {
    if(!base || (base&4095) || (uint64_t)base+CAPTURE_MODULE_LIMIT>UINT32_MAX ||
       (home!=0&&home!=1) || (startup!=0&&startup!=1))return CAPTURE_MISMATCH;
    static const struct {uint32_t address,before[4],offset,size;} sites[]={
#define CAPTURE_VERIFY_SITE(a,b,c,d,e,target) {a,{b,c,d,e},CAPTURE_OFFSET_##target,CAPTURE_SIZE_##target},
        CAPTURE_TIME_SITES(CAPTURE_VERIFY_SITE)
#undef CAPTURE_VERIFY_SITE
    };
    for(unsigned i=0;i<sizeof(sites)/sizeof(sites[0]);i++) {
        uint32_t target=base+sites[i].offset;
        if(!o->mapped(o->context,sites[i].address,16,CAPTURE_NATIVE_RX) ||
           !o->mapped(o->context,target,sites[i].size,CAPTURE_MODULE_RX))return CAPTURE_MISMATCH;
        const uint32_t patched[]={0x3c190000|(target>>16),0x37390000|(target&65535),0x0320f809,0};
        const uint32_t *expected=(home||i<2)?patched:sites[i].before;
        for(unsigned j=0;j<4;j++) {
            uint32_t value;
            if(o->read(o->context,sites[i].address+4*j,&value) || value!=expected[j])return CAPTURE_MISMATCH;
        }
    }
    uint32_t flag,epoch;
    uint32_t flag_at=base+CAPTURE_OFFSET_eufy_capture_homekit_enabled;
    uint32_t epoch_at=base+CAPTURE_OFFSET_eufy_capture_epoch_state;
    if(!o->mapped(o->context,flag_at,4,CAPTURE_MODULE_RW) ||
       !o->mapped(o->context,epoch_at,4,CAPTURE_MODULE_RW) ||
       o->read(o->context,flag_at,&flag) || flag!=(uint32_t)home ||
       o->read(o->context,epoch_at,&epoch) || epoch>3 || (startup&&epoch))return CAPTURE_MISMATCH;
    *epoch_out=epoch;
    return epoch==3?CAPTURE_LATCHED_OFF:CAPTURE_VERIFIED;
}
#endif
