/* Bounded, transactional residency plan. No mapping or capture state changes.
 * Caller must supply only validated readable mappings of selected modules.
 */
#ifndef EUFY_AUDIO_RESIDENCY_H
#define EUFY_AUDIO_RESIDENCY_H
#include <stdint.h>
#define AR_PAGE 4096u
#define AR_LIMIT (1024u*1024u)
#define AR_REGIONS 16u
struct ar_region {uintptr_t begin;uint32_t bytes;};
struct ar_plan {struct ar_region region[AR_REGIONS];uint32_t count,bytes,locked;};
struct ar_ops {
 int (*lock)(const void *,unsigned);
 int (*unlock)(const void *,unsigned);
 int (*resident)(void *,unsigned,unsigned char *);
};
static int ar_add(struct ar_plan *p,uintptr_t begin,uintptr_t end){
 if(!p||p->locked||!begin||end<=begin||(begin&(AR_PAGE-1))||(end&(AR_PAGE-1))||
    end-begin>AR_LIMIT||p->count>=AR_REGIONS||p->bytes>AR_LIMIT-(end-begin))return -1;
 for(unsigned i=0;i<p->count;i++)if(begin<p->region[i].begin+p->region[i].bytes&&
     end>p->region[i].begin)return -1;
 p->region[p->count++]=(struct ar_region){begin,(uint32_t)(end-begin)};
 p->bytes+=(uint32_t)(end-begin);return 0;
}
static int ar_release(struct ar_plan *p,const struct ar_ops *ops){
 int failed=0;
 while(p->locked){const struct ar_region *r=&p->region[--p->locked];
  if(ops->unlock((const void *)r->begin,r->bytes))failed=1;
 }
 return failed?-1:0;
}
static int ar_pin(struct ar_plan *p,const struct ar_ops *ops){
 if(!p||!ops||!ops->lock||!ops->unlock||!ops->resident||!p->count||p->locked)return -1;
 unsigned char present[AR_LIMIT/AR_PAGE];
 for(unsigned i=0;i<p->count;i++){
  const struct ar_region *r=&p->region[i];
  if(ops->lock((const void *)r->begin,r->bytes))goto fail;
  p->locked++;
  if(ops->resident((void *)r->begin,r->bytes,present))goto fail;
  for(unsigned j=0;j<r->bytes/AR_PAGE;j++)if(!(present[j]&1))goto fail;
 }
 return 0;
fail:
 return ar_release(p,ops)?-3:-2;
}
#endif
