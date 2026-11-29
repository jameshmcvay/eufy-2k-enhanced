#include "recording_ingress.h"
#include "recording_memory.h"
static int ready(struct recording_ingress *g){
 return g&&g->view.shared&&__atomic_load_n(&g->view.shared->worker_state,__ATOMIC_ACQUIRE)==RI_READY&&
        !__atomic_load_n(&g->view.shared->producer_error,__ATOMIC_ACQUIRE)&&
        !__atomic_load_n(&g->view.shared->producer_done,__ATOMIC_ACQUIRE);
}
static int configured(struct recording_ingress *g){return ready(g)&&__atomic_load_n(&g->view.shared->configured,__ATOMIC_ACQUIRE)==1;}
static int bad_audio(struct recording_ingress *g){
 g->clock_valid=0;uint32_t clear=0;
 __atomic_compare_exchange_n(&g->view.shared->producer_error,&clear,RI_BAD_AUDIO,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);return -1;
}
static int sample_us(uint64_t samples,int64_t *out){
 /* Well above realistic runtimes, bounded before multiplication/signed math. */
 if(samples>INT64_MAX/1000000)return -1;
 *out=(int64_t)(samples*1000000/48000);return 0;
}
int rg_init(struct recording_ingress *g,void *mem,size_t bytes,void *a,void *b,size_t n){
 if(!g)return -1;
 memset(g,0,sizeof(*g));
 if(ri_bind(&g->view,mem,bytes)||rc_init(&g->capture,&g->view,a,b,n))return -1;
 return 0;
}
int rg_video(struct recording_ingress *g,const void *p,size_t n,uint64_t us){
 if(!ready(g))return FQ_EMPTY;
 return rc_video(&g->capture,p,n,us);
}
int rg_audio_clock(struct recording_ingress *g,uint64_t us,uint64_t index){
 if(!ready(g))return FQ_EMPTY;
 int64_t position;
 if(us>INT64_MAX/2||sample_us(index,&position)||position>INT64_MAX/2||index%960)return bad_audio(g);
 /* Storage may become ready after the shared encoder has already started. */
 if(!g->clock_valid&&g->had_clock&&index)return bad_audio(g);
 if(g->clock_valid&&index&&index!=g->input_index+960)return bad_audio(g);
 int restart=!g->clock_valid||!index;
 int64_t origin=(int64_t)us-position,difference=origin-g->audio_origin_us;
 if(restart||difference>100000||difference< -100000){
  if(g->had_clock){g->discontinuities++;if(configured(g))ri_discontinuity(&g->view,1);}
  g->audio_origin_us=origin;
 }
 g->input_index=index;g->clock_valid=g->had_clock=1;g->muted_valid=0;return FQ_OK;
}
int rg_audio_packet(struct recording_ingress *g,const void *p,uint32_t n,uint64_t index,unsigned delay){
 if(!configured(g))return FQ_EMPTY;
 int64_t position;
 if(!g->clock_valid||delay>9600||sample_us(index,&position)||position>INT64_MAX/2||
    index%1024||!p||!n||n>1024)return bad_audio(g);
 int64_t stamp=g->audio_origin_us+position-(int64_t)delay*1000000/48000;
 if(stamp<0)return FQ_EMPTY;
 return ri_audio(&g->view,p,n,(uint64_t)stamp);
}
int rg_audio_muted(struct recording_ingress *g,uint64_t us){
 if(!ready(g))return FQ_EMPTY;
 g->clock_valid=0;
 if(!configured(g)||us<200000)return FQ_EMPTY;
 uint64_t frontier=us-200000;
 if(g->muted_valid&&frontier<g->muted_frontier){
  /* Ignore small read-completion jitter; a real clock reset must close the
   * current segment before publishing the new timeline. */
  if(g->muted_frontier-frontier<=100000)return FQ_EMPTY;
  g->discontinuities++;ri_discontinuity(&g->view,1);
 }
 g->muted_frontier=frontier;g->muted_valid=1;
 return ri_watermark(&g->view,1,frontier);
}
