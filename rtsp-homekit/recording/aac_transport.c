#include "aac_transport.h"
extern void *memmove(void *,const void *,size_t);
static int rate_index(unsigned rate){
    static const unsigned rates[]={96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350};
    for(unsigned i=0;i<sizeof(rates)/sizeof(rates[0]);i++)if(rate==rates[i])return (int)i;
    return -1;
}
int aac_lc_asc(unsigned char out[2],unsigned rate){
    int index=rate_index(rate);if(!out||index<0)return -1;
    unsigned value=(2u<<11)|((unsigned)index<<7)|(1u<<3);
    out[0]=(unsigned char)(value>>8);out[1]=(unsigned char)value;return 2;
}
int aac_lc_adts(void *output,size_t capacity,const void *payload,size_t bytes,unsigned rate){
    int index=rate_index(rate);
    if(!output||!payload||!bytes||bytes>8184||capacity<bytes+7||index<0)return -1;
    unsigned length=(unsigned)bytes+7;unsigned char *p=output;
    memmove(p+7,payload,bytes);
    p[0]=0xff;p[1]=0xf1;p[2]=(unsigned char)(0x40|((unsigned)index<<2));
    p[3]=(unsigned char)(0x40|(length>>11));p[4]=(unsigned char)(length>>3);
    p[5]=(unsigned char)((length<<5)|0x1f);p[6]=0xfc;
    return (int)length;
}

int aac_lc_adts_valid(const void *data,size_t bytes,unsigned rate){
    int index=rate_index(rate);const unsigned char *p=data;
    if(!p||bytes<8||bytes>8191||index<0)return 0;
    unsigned length=((unsigned)(p[3]&3)<<11)|((unsigned)p[4]<<3)|(p[5]>>5);
    return p[0]==0xff&&p[1]==0xf1&&(p[2]>>6)==1&&((p[2]>>2)&15)==(unsigned)index&&
        (((p[2]&1)<<2)|(p[3]>>6))==1&&!(p[6]&3)&&length==bytes;
}
