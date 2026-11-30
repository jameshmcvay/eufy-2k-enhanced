#include "rtsp_resolution.h"

/* Read from T8410_v2.3.2.6/appfs/bin/home_security; test_rtsp_resolution checks them. */
static const uint32_t res_stock[RES_WORDS]={
    0x0c153d75,0,0x00401821,0x24020022,0x10620007,0,0x0c153d75,0,0x00401821,0x24020023};
static const uint32_t res_pool_stock[4]={0x3c0200ea,0x3445c000,0x3c02013b,0x3445a000};
static const struct {uint32_t address,word;} res_guards[]={
    {0x477e24,0x00002021},{0x477e38,0x0c20cbbb},{0x477e40,0x24040001},{0x477e54,0x0c20cbbb},
    {0x5bda00,0x00621021},{0x5bda08,0xac43b6a0},   /* the push context, and the store of its width */
    {0x609e68,0xafc40044},{0x609e6c,0xafc50040},   /* channel at 0x44($fp), attributes at 0x40($fp) */
    {0x609f54,0x14400020},{0x60a034,0x3c0200b3},   /* the only way in, and the way out */
    {0x609f50,0x2c4207d1},                         /* the start-up profile's 2000 kbps ceiling */
};

static int res_is(const struct talk_ops *o,uint32_t address,uint32_t expected) {
    uint32_t value;return !o->read(o->context,address,&value)&&value==expected;
}
static int res_put(const struct talk_ops *o,uint32_t site,const uint32_t *words,unsigned count) {
    const uint32_t page=site&~4095u;
    if(o->protect(o->context,page,7))return 1;
    int failed=0;
    for(unsigned i=0;i<count&&!failed;i++)
        failed=o->write(o->context,site+4*i,words[i])||!res_is(o,site+4*i,words[i]);
    /* Restore RX even if a write failed. */
    return o->flush(o->context,site,4*count)|o->protect(o->context,page,5)|failed;
}
static int res_write(const struct talk_ops *o,const uint32_t *code,const uint32_t *pools,uint32_t push) {
    return res_put(o,RES_SITE,code,RES_WORDS)|res_put(o,RES_POOL_SITE,pools,2)|res_put(o,RES_POOL1_SITE,pools+2,2)|
           res_put(o,RES_PUSH_SITE,&push,1);
}

enum talk_result resolution_install(const struct talk_ops *o,uint32_t kbps) {
    if(kbps<RES_MIN_KBPS||kbps>RES_MAX_KBPS||kbps%100)return TALK_REJECTED;
    for(unsigned i=0;i<sizeof res_guards/sizeof res_guards[0];i++)
        if(!res_is(o,res_guards[i].address,res_guards[i].word))return TALK_REJECTED;
    for(unsigned i=0;i<RES_WORDS;i++)if(!res_is(o,RES_SITE+4*i,res_stock[i]))return TALK_REJECTED;
    for(unsigned i=0;i<4;i++)if(!res_is(o,(i<2?RES_POOL_SITE:RES_POOL1_SITE)+4*(i&1),res_pool_stock[i]))return TALK_REJECTED;
    if(!res_is(o,RES_PUSH_SITE,RES_PUSH_STOCK))return TALK_REJECTED;
    const uint32_t pool_words[4]={0x3c020000|RES_POOL0_2K>>16,0x34450000|(RES_POOL0_2K&0xffff),
                                  0x3c020000|RES_POOL1_2K>>16,0x34450000|(RES_POOL1_2K&0xffff)};
    /* if(channel==0){attr->width=2304;attr->height=1296;attr->kbps=kbps;} then continue past the clamp. */
    const uint32_t code[RES_WORDS]={
        0x8fc20044,          /* lw v0,0x44(fp): channel */
        0x14400015,          /* bnez v0,0x60a034 */
        0x8fc30040,          /* lw v1,0x40(fp): attributes */
        0x24020900,0xac620000,
        0x24020510,0xac620004,
        0x24020000|kbps,
        0x1000000e,          /* b 0x60a034 */
        0xac620014};         /* sw v0,0x14(v1), in the delay slot */
    if(!res_write(o,code,pool_words,RES_PUSH_2K))return TALK_INSTALLED;
    /* A failed write may still have changed memory. */
    return res_write(o,res_stock,res_pool_stock,RES_PUSH_STOCK)?TALK_FATAL:TALK_RESTORED;
}
