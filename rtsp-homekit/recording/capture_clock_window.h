/* Capture-interval mapping for the existing bounded AAC hold queue. Unlike the
 * read-completion classifier, this does not take a future minimum or suppress
 * returning clock steps. Unknown observations retain sample indices and get
 * an explicit estimated/provisional decision; they never become known data.
 */
#ifndef EUFY_CAPTURE_CLOCK_WINDOW_H
#define EUFY_CAPTURE_CLOCK_WINDOW_H
#include <stdint.h>
#define CCW_CAPACITY 256u
enum {CCW_WAIT=0,CCW_KNOWN=1,CCW_ESTIMATED=2,CCW_STEP=3,
 CCW_UNANCHORED=4,CCW_INVALID=-1,CCW_FULL=-2};
struct ccw_point {int64_t lo,hi;uint32_t index,reason;};
struct ccw_decision {
 uint32_t index,reason,bounded,bracket_conflict;
 int64_t origin_us,origin_lo,origin_hi;
 /* Populated only for STEP: retain the evidence before replacing the anchor. */
 int64_t previous_origin_us;
 struct ccw_point previous_anchor;
};
struct capture_clock_window {
 struct ccw_point points[CCW_CAPACITY],anchor;
 int64_t origin_us;
 uint32_t head,count,horizon,last_index,have_index,have_anchor,have_origin,ending;
};
static inline struct ccw_point *ccw_at(struct capture_clock_window *s,unsigned i){
 return &s->points[(s->head+i)&(CCW_CAPACITY-1)];
}
static inline int ccw_init(struct capture_clock_window *s,unsigned horizon){
 if(!s||!horizon||horizon>=CCW_CAPACITY)return CCW_INVALID;
 *s=(struct capture_clock_window){0};s->horizon=horizon;return CCW_KNOWN;
}
static inline int ccw_push(struct capture_clock_window *s,uint32_t index,
 uint64_t start_lo,uint64_t start_hi,unsigned reason){
 if(!s||!s->horizon||s->ending||
    (s->have_index&&(s->last_index==UINT32_MAX||index!=s->last_index+1))||
    (!reason&&(!start_lo||start_hi<start_lo||start_hi>INT64_MAX/2))||
    (reason&&(start_lo||start_hi)))return CCW_INVALID;
 if(s->count==CCW_CAPACITY)return CCW_FULL;
 int64_t offset=(int64_t)index*20000;
 *ccw_at(s,s->count++)=(struct ccw_point){reason?0:(int64_t)start_lo-offset,
                      reason?0:(int64_t)start_hi-offset,index,reason};
 s->last_index=index;s->have_index=1;return CCW_KNOWN;
}
/* Nominal sample rate has the same provisional 1000 ppm bound as the observer:
 * 20 us per 20 ms chunk, propagated in either direction from an anchor. */
static inline int64_t ccw_error(uint32_t a,uint32_t b){
 return (int64_t)(a>b?a-b:b-a)*20;
}
static inline int ccw_overlap(int64_t a,int64_t b,int64_t c,int64_t d){return a<=d&&c<=b;}
/* Choose one sample-clock origin in the common measured interval. Stop at a
 * conflicting known interval rather than using future minima to erase steps.
 * The chosen origin stays fixed until measured bounds actually exclude it:
 * moving it on each packet would create overlaps in the fixed-rate AAC track. */
static inline int64_t ccw_select(struct capture_clock_window *s,unsigned from,int64_t lo,int64_t hi){
 for(unsigned i=from+1;i<s->count;i++){
  const struct ccw_point *p=ccw_at(s,i);
  if(p->index-ccw_at(s,from)->index>s->horizon)break;
  if(p->reason)continue;
  if(!ccw_overlap(lo,hi,p->lo,p->hi))break;
  if(p->lo>lo)lo=p->lo;
  if(p->hi<hi)hi=p->hi;
 }
 return lo+(hi-lo)/2;
}
static inline int ccw_take(struct capture_clock_window *s,struct ccw_decision *out,unsigned tail){
 if(!s||!out||!s->horizon||(!tail&&s->ending))return CCW_INVALID;
 *out=(struct ccw_decision){0};
 if(!s->count)return CCW_WAIT;
 if(!tail&&ccw_at(s,s->count-1)->index-ccw_at(s,0)->index<s->horizon)return CCW_WAIT;
 struct ccw_point first=*ccw_at(s,0);
 out->index=first.index;out->reason=first.reason;
 int result=CCW_KNOWN;int64_t lo=first.lo,hi=first.hi;
 if(!first.reason){
  if(!s->have_origin||s->origin_us<lo||s->origin_us>hi){
   if(s->have_origin){
    result=CCW_STEP;out->previous_origin_us=s->origin_us;
    out->previous_anchor=s->anchor;
   }
   s->origin_us=ccw_select(s,0,lo,hi);s->have_origin=1;
  }
  s->anchor=first;s->have_anchor=1;out->bounded=1;
 }else{
  const struct ccw_point *future=0;unsigned future_at=0;
  for(unsigned i=1;i<s->count;i++){
   if(ccw_at(s,i)->index-first.index>s->horizon)break;
   if(!ccw_at(s,i)->reason){future=ccw_at(s,i);future_at=i;break;}
  }
  result=CCW_ESTIMATED;
  if(s->have_anchor){
   int64_t error=ccw_error(first.index,s->anchor.index);
   lo=s->anchor.lo-error;hi=s->anchor.hi+error;
   if(future){
    error=ccw_error(first.index,future->index);
    int64_t next_lo=future->lo-error,next_hi=future->hi+error;
    if(ccw_overlap(lo,hi,next_lo,next_hi)){
     if(next_lo>lo)lo=next_lo;
     if(next_hi<hi)hi=next_hi;
     out->bounded=1;
    }else out->bracket_conflict=1;
   }
  }else if(future){
   int64_t error=ccw_error(first.index,future->index);
   lo=future->lo-error;hi=future->hi+error;
  }else {lo=hi=0;result=CCW_UNANCHORED;}
  if(result==CCW_ESTIMATED){
   if(!s->have_origin&&future){
    s->origin_us=ccw_select(s,future_at,future->lo,future->hi);s->have_origin=1;
   }
   if(s->origin_us<lo||s->origin_us>hi)out->bounded=0;
  }
 }
 out->origin_lo=lo;out->origin_hi=hi;
 out->origin_us=result==CCW_UNANCHORED?0:s->origin_us;
 s->head=(s->head+1)&(CCW_CAPACITY-1);s->count--;return result;
}
static inline int ccw_pop(struct capture_clock_window *s,struct ccw_decision *out){return ccw_take(s,out,0);}
static inline int ccw_tail(struct capture_clock_window *s,struct ccw_decision *out){
 if(!s)return CCW_INVALID;
 s->ending=1;return ccw_take(s,out,1);
}
#endif
