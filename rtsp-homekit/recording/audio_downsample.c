#include "audio_downsample.h"
/* 95-tap symmetric Hamming-windowed sinc, normalized cutoff 11/48 of input rate
 * (11 kHz at 48 kHz input; 7.333 kHz at 32 kHz input).
 * Q15 normalized DC gain exactly 1; passband through 10/48 of input rate (10 kHz at 48 kHz). Quantized
 * coefficients' frequency response and streaming behavior are regression tested.
 */
static const int16_t coefficients[AUDIO_DOWNSAMPLE_TAPS]={
-18,-5,18,11,-19,-19,18,29,-15,-43,7,58,9,-72,-32,83,
65,-85,-107,75,155,-48,-204,0,250,72,-283,-169,295,289,-274,-430,
210,585,-88,-748,-109,908,408,-1057,-863,1185,1614,-1283,-3184,1345,10337,15026,
10337,1345,-3184,-1283,1614,1185,-863,-1057,408,908,-109,-748,-88,585,210,-430,
-274,289,295,-169,-283,72,250,0,-204,-48,155,75,-107,-85,65,83,
-32,-72,9,58,7,-43,-15,29,18,-19,-19,11,18,-5,-18};
/* Legacy 16 kHz analysis consumers: 7 kHz cutoff at 48 kHz input. */
static const int16_t legacy16_coefficients[AUDIO_DOWNSAMPLE_TAPS]={
-14,-18,-7,11,23,19,-4,-29,-36,-11,31,58,40,-19,-78,-83,
-14,85,134,75,-64,-180,-164,0,200,269,117,-169,-368,-289,59,430,
506,157,-409,-748,-509,243,985,1058,185,-1186,-2018,-1284,1320,5022,8275,9566,
8275,5022,1320,-1284,-2018,-1186,185,1058,985,243,-509,-748,-409,157,506,430,
59,-289,-368,-169,117,269,200,0,-164,-180,-64,75,134,85,-14,-83,
-78,-19,40,58,31,-11,-36,-29,-4,19,23,11,-7,-18,-14};
void audio_downsample_reset(struct audio_downsample *s){if(s)*s=(struct audio_downsample){0};}
static int process(struct audio_downsample *s,const int16_t *in,size_t n,
                   int16_t *out,size_t capacity,const int16_t *taps,unsigned factor){
    if(!s||s->position>=AUDIO_DOWNSAMPLE_TAPS||s->phase>=factor||n>4096||
       (n&&(!in||!out))||(n+s->phase)/factor>capacity)return -1;
    if(n){
        uintptr_t a=(uintptr_t)in,b=(uintptr_t)out;
        size_t bytes=n*sizeof(*in),result=(n+s->phase)/factor*sizeof(*out);
        if(a>UINTPTR_MAX-bytes||b>UINTPTR_MAX-result||
           (result&&a<b+result&&b<a+bytes))return -1;
    }
    size_t produced=0;
    for(size_t k=0;k<n;k++){
        unsigned newest=s->position;
        s->history[newest]=in[k];
        if(++s->position==AUDIO_DOWNSAMPLE_TAPS)s->position=0;
        if(++s->phase==factor){
            s->phase=0;
            int64_t sum=0;
            unsigned left=newest,right=newest+1;
            if(right==AUDIO_DOWNSAMPLE_TAPS)right=0;
            /* Split at ring boundaries so the inner multiply-accumulate
             * loop has no per-tap wrap branches. Unsigned left may wrap only
             * after the last valid access in a span; normalize before reuse.
             * Accumulation order, wide products and state stay bit-identical. */
            unsigned i=0;
            while(i<47){
                unsigned count=47-i;
                if(count>left+1)count=left+1;
                if(count>AUDIO_DOWNSAMPLE_TAPS-right)count=AUDIO_DOWNSAMPLE_TAPS-right;
                unsigned end=i+count;
                for(;i<end;i++){
                    int32_t pair=(int32_t)s->history[left--]+s->history[right++];
                    sum+=(int64_t)taps[i]*pair;
                }
                if(left==(unsigned)-1)left=AUDIO_DOWNSAMPLE_TAPS-1;
                if(right==AUDIO_DOWNSAMPLE_TAPS)right=0;
            }
            sum+=(int64_t)taps[47]*s->history[left];
            /* Defined symmetric rounding; avoid implementation-defined signed shifts. */
            int32_t value=(int32_t)(sum>=0?(sum+16384)/32768:-((-sum+16384)/32768));
            if(value>32767)value=32767;
            if(value< -32768)value= -32768;
            out[produced++]=(int16_t)value;
        }
    }
    return (int)produced;
}

int audio_downsample_process(struct audio_downsample *s,const int16_t *in,size_t n,int16_t *out,size_t capacity){
    return process(s,in,n,out,capacity,coefficients,2);
}
int audio_downsample16_process(struct audio_downsample *s,const int16_t *in,size_t n,int16_t *out,size_t capacity){
    return process(s,in,n,out,capacity,legacy16_coefficients,3);
}
