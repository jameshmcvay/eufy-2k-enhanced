/* Read-only metadata sampler used by the native read wrapper. All addresses
 * have been resolved and exact driver/getter code checked before this call.
 * A repeated snapshot is a race filter, not a kernel transaction. Never follow
 * PCM, output or linked-request pointers. No retry loop or media I/O here.
 */
#ifndef EUFY_AUDIO_CAPTURE_SAMPLER_H
#define EUFY_AUDIO_CAPTURE_SAMPLER_H
#include "../research/audio_capture_cursor.h"
struct acs_layout {uint32_t pipe,desc,handle,handle_ptr,dma_base;};
struct acs_ops {
 int (*kernel)(void *,uint32_t,void *,unsigned);
 uint32_t (*hardware)(void *);
 uint64_t (*clock)(void *);
 uint64_t (*clock_base)(void *);
 void *context;
};
struct acs_metadata {uint32_t pipe[36],desc[12],format[3];};
static inline int acs_read(const struct acs_ops *o,const struct acs_layout *l,
 struct acs_metadata *s){
 return o->kernel(o->context,l->pipe,s->pipe,sizeof(s->pipe)) ||
  o->kernel(o->context,l->desc,s->desc,sizeof(s->desc)) ||
  o->kernel(o->context,l->pipe+0x8a4,s->format,sizeof(s->format));
}
static inline int acs_valid(const struct acs_layout *l,const struct acs_metadata *s){
 return s->pipe[0]==2 && s->pipe[2]==l->handle_ptr && s->pipe[3]==2 &&
  s->pipe[0x48/4]==l->dma_base && s->pipe[0x54/4]==960 &&
  s->pipe[0x58/4]==100 && s->pipe[0x68/4]<100 && s->pipe[0x6c/4]<100 &&
  s->pipe[0x88/4]==l->pipe+0x88 && s->pipe[0x8c/4]==l->pipe+0x88 &&
  s->desc[0]==l->handle && s->desc[2]==2 &&
  s->format[0]==48000 && s->format[1]==1 && s->format[2]==16;
}
static inline int acs_sample(const struct acs_ops *o,const struct acs_layout *l,
 uint64_t base,struct acc_observation *out){
 *out=(struct acc_observation){0};
 struct acs_metadata a,b;
 uint64_t lo=o->clock(o->context);
 if(o->clock_base(o->context)!=base || acs_read(o,l,&a))return -1;
 uint32_t hw=o->hardware(o->context);
 if(acs_read(o,l,&b) || o->clock_base(o->context)!=base)return -1;
 uint64_t hi=o->clock(o->context);
 /* Compare only initialized words, without padding or torn 64-bit access. */
 for(unsigned i=0;i<36;i++)if(a.pipe[i]!=b.pipe[i])return -1;
 for(unsigned i=0;i<12;i++)if(a.desc[i]!=b.desc[i])return -1;
 for(unsigned i=0;i<3;i++)if(a.format[i]!=b.format[i])return -1;
 if(!acs_valid(l,&a) || hw<l->dma_base || hw-l->dma_base>=ACC_RING)return -1;
 *out=(struct acc_observation){lo,hi,((uint64_t)a.desc[5]<<32)|a.desc[4],
  ((uint64_t)a.desc[7]<<32)|a.desc[6],hw-l->dma_base,a.pipe[0x6c/4]};
 if(!acc_observation_valid(out)){*out=(struct acc_observation){0};return -1;}
 return 0;
}
#endif
