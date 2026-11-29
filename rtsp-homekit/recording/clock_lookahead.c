#include "clock_lookahead.h"
#include "recording_memory.h"
static struct cw_point *point(struct clock_window *s,unsigned i){return &s->points[(s->head+i)&(CW_CAPACITY-1)];}
int cw_init(struct clock_window *s,uint32_t horizon,uint32_t max_gap,int64_t threshold){
 if(!s||!horizon||horizon>=CW_CAPACITY||!max_gap||max_gap>horizon||threshold<=0||threshold>10000000)return CW_INVALID;
 memset(s,0,sizeof(*s));s->horizon=horizon;s->max_observation_gap=max_gap;s->threshold_us=threshold;return CW_READY;
}
int cw_push(struct clock_window *s,uint32_t index,int64_t offset){
 if(!s||!s->horizon||s->ending||offset<=-(1LL<<50)||offset>=(1LL<<50)||
    (s->have_index&&index<=s->last_index))return CW_INVALID;
 if(s->count==CW_CAPACITY)return CW_FULL;
 *point(s,s->count++)=(struct cw_point){index,offset};s->last_index=index;s->have_index=1;return CW_READY;
}
static int take(struct clock_window *s,struct cw_decision *out,int result,int64_t origin){
 out->index=point(s,0)->index;out->origin_us=origin;s->head=(s->head+1)&(CW_CAPACITY-1);s->count--;return result;
}
static int near(struct clock_window *s,int64_t offset){
 int64_t difference=offset-s->anchor_us;return difference>=-s->threshold_us&&difference<=s->threshold_us;
}
int cw_pop(struct clock_window *s,struct cw_decision *out){
 if(!s||!out||!s->horizon||s->ending)return CW_INVALID;
 if(!s->count||point(s,s->count-1)->index-point(s,0)->index<s->horizon)return CW_WAIT;
 struct cw_point first=*point(s,0);int64_t minimum=first.offset_us;unsigned returns=0,coverage=1;
 for(unsigned i=0;i<s->count;i++){
  struct cw_point p=*point(s,i);
  if(i&&p.index-point(s,i-1)->index>s->max_observation_gap)coverage=0;
  if(p.offset_us<minimum)minimum=p.offset_us;
  if(s->anchored&&near(s,p.offset_us))returns=1;
  if(p.index-first.index>=s->horizon)break;
 }
 if(!coverage){s->anchored=0;return take(s,out,CW_UNCERTAIN,first.offset_us);}
 int result=CW_READY;
 if(!s->anchored){
  /* Without a prior anchor, a much earlier future offset could be either
   * initial backlog draining or a real backwards clock step. Do not pretend
   * the earlier packets have a validated origin. */
  if(first.offset_us-minimum>s->threshold_us)return take(s,out,CW_UNCERTAIN,first.offset_us);
  s->anchor_us=minimum;s->anchored=1;
 }
 else if(!near(s,first.offset_us)&&!returns){s->anchor_us=minimum;result=CW_STEP;}
 return take(s,out,result,s->anchor_us);
}
int cw_tail(struct clock_window *s,struct cw_decision *out){
 if(!s||!out||!s->horizon)return CW_INVALID;
 s->ending=1;
 if(!s->count)return CW_WAIT;
 return take(s,out,CW_TAIL,s->anchored?s->anchor_us:point(s,0)->offset_us);
}
