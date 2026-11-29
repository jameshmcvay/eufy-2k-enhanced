/* Pre-worker patch transaction, shared by the constructor and fault fixtures.
 * No live-thread installation or later unload/removal is supported.
 */
#ifndef EUFY_CAPTURE_TIME_LOADER_H
#define EUFY_CAPTURE_TIME_LOADER_H
#include <stdint.h>
#include <stddef.h>
struct capture_guard {uint32_t address,count;const uint32_t *words;};
struct capture_hook {uint32_t address,before[4],target;};
struct capture_ops {
    int (*exclusive)(void *);
    int (*read)(void *,uint32_t,uint32_t *);
    int (*write)(void *,uint32_t,uint32_t);
    int (*protect)(void *,uint32_t,int);
    int (*flush)(void *,uint32_t,unsigned);
    void *context;
};
enum capture_install_result {CAPTURE_APPLIED, CAPTURE_REJECTED, CAPTURE_RESTORED, CAPTURE_FATAL};
static int capture_matches(const struct capture_ops *o,uint32_t a,uint32_t expected) {
    uint32_t value;return !o->read(o->context,a,&value)&&value==expected;
}
static int capture_guards_match(const struct capture_ops *o,const struct capture_guard *g,unsigned n) {
    for(unsigned i=0;i<n;i++)for(uint32_t j=0;j<g[i].count;j++)
        if(!capture_matches(o,g[i].address+j*4,g[i].words[j]))return 0;
    return 1;
}
#ifndef CAPTURE_MAX_HOOKS
#define CAPTURE_MAX_HOOKS 5
#endif
static enum capture_install_result capture_install_transfer(const struct capture_ops *o,
        const struct capture_guard *g,unsigned guards,const struct capture_hook *h,unsigned count,int link) {
    uint32_t pages[CAPTURE_MAX_HOOKS],patch[CAPTURE_MAX_HOOKS][4];
    unsigned owner[CAPTURE_MAX_HOOKS],page_count=0;
    int writable[CAPTURE_MAX_HOOKS]={0};
    if(!count || count>CAPTURE_MAX_HOOKS || !guards)return CAPTURE_REJECTED;
    for(unsigned i=0;i<count;i++) {
        uint32_t page=h[i].address&~4095u;
        if((h[i].address&3) || (h[i].address&4095)>4080 || !h[i].target || (h[i].target&3))return CAPTURE_REJECTED;
        for(unsigned j=0;j<i;j++)
            if((uint64_t)h[i].address<h[j].address+16ull && (uint64_t)h[j].address<h[i].address+16ull)return CAPTURE_REJECTED;
        unsigned index=0;while(index<page_count&&pages[index]!=page)index++;
        if(index==page_count)pages[page_count++]=page;
        owner[i]=index;
        patch[i][0]=0x3c190000|(h[i].target>>16);
        patch[i][1]=0x37390000|(h[i].target&65535);
        patch[i][2]=link?0x0320f809:0x03200008;patch[i][3]=0;
    }
    if(!o->exclusive(o->context) || !capture_guards_match(o,g,guards))return CAPTURE_REJECTED;
    for(unsigned i=0;i<count;i++)for(unsigned j=0;j<4;j++)
        if(!capture_matches(o,h[i].address+j*4,h[i].before[j]))return CAPTURE_REJECTED;
    for(unsigned i=0;i<page_count;i++) {
        if(o->protect(o->context,pages[i],7))goto cleanup;
        writable[i]=1;
    }
    if(!o->exclusive(o->context) || !capture_guards_match(o,g,guards))goto cleanup;
    for(unsigned i=0;i<count;i++)for(unsigned j=0;j<4;j++) {
        /* A failed write can still have changed memory. */
        if(o->write(o->context,h[i].address+j*4,patch[i][j]) ||
           !capture_matches(o,h[i].address+j*4,patch[i][j]))goto rollback;
    }
    for(unsigned i=0;i<count;i++)if(o->flush(o->context,h[i].address,16))goto rollback;
    for(unsigned i=0;i<page_count;i++) {
        if(o->protect(o->context,pages[i],5))goto rollback;
        writable[i]=0;
    }
    for(unsigned i=0;i<count;i++)for(unsigned j=0;j<4;j++)
        if(!capture_matches(o,h[i].address+j*4,patch[i][j]))goto rollback;
    return CAPTURE_APPLIED;
rollback:;
    int failed=0;
    for(unsigned i=0;i<page_count;i++)if(!writable[i]) {
        if(o->protect(o->context,pages[i],7))failed=1;else writable[i]=1;
    }
    for(unsigned i=0;i<count;i++) {
        if(!writable[owner[i]]){failed=1;continue;}
        for(unsigned j=0;j<4;j++)if(o->write(o->context,h[i].address+j*4,h[i].before[j]) ||
               !capture_matches(o,h[i].address+j*4,h[i].before[j]))failed=1;
        if(o->flush(o->context,h[i].address,16))failed=1;
    }
    for(unsigned i=0;i<page_count;i++)if(writable[i]) {
        if(o->protect(o->context,pages[i],5))failed=1;else writable[i]=0;
    }
    for(unsigned i=0;i<count;i++)for(unsigned j=0;j<4;j++)
        if(!capture_matches(o,h[i].address+j*4,h[i].before[j]))failed=1;
    return failed?CAPTURE_FATAL:CAPTURE_RESTORED;
cleanup:;
    int cleanup_failed=0;
    for(unsigned i=0;i<page_count;i++)if(writable[i]&&o->protect(o->context,pages[i],5))cleanup_failed=1;
    return cleanup_failed?CAPTURE_FATAL:CAPTURE_REJECTED;
}
/* Call-site bridges link back after the overwritten instructions. Whole-function
 * replacements tail-jump, preserving the original caller return address. */
static inline enum capture_install_result capture_install(const struct capture_ops *o,
        const struct capture_guard *g,unsigned guards,const struct capture_hook *h,unsigned count) {
    return capture_install_transfer(o,g,guards,h,count,1);
}
#endif
