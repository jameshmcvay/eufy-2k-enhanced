#include "recorder_worker.h"
#include <string.h>
static int end(struct recorder_worker *w,int failed){
 w->audio_boundary_pending=0;
 if(!w->active)return 0;
 w->active=0;return w->close(w->opaque,failed);
}
static void forget_audio(struct recorder_worker *w){
 w->previous_audio=(struct aac_provenance){0};w->previous_size=0;
}
static int fail(struct recorder_worker *w){w->failed=1;forget_audio(w);end(w,1);return -1;}
static void count(uint32_t *p){
 uint32_t old=__atomic_load_n(p,__ATOMIC_RELAXED);
 if(old<UINT32_MAX)__atomic_store_n(p,old+1,__ATOMIC_RELEASE);
}
static void clear_front(struct recorder_worker *w,unsigned track){
 if(w->ready[track]&&w->statistics)count(&w->statistics->held_discards);
 w->ready[track]=0;
 if(track){w->audio_front=(struct aac_provenance){0};w->audio_offset=0;}
}
static void drop(struct recorder_worker *w){
 w->dropped++;if(w->statistics)count(&w->statistics->dropped);
}
int rw_init(struct recorder_worker *w,struct frame_queue *v,struct frame_queue *a,
 void *vb,size_t vc,void *ab,size_t ac,const struct mp4_config *c,uint64_t rotate,
 rw_open_fn open,rw_close_fn close,void *opaque){
 if(!w||!v||!vb||!vc||!c||!open||!close||!rotate||
    (c->audio_rate&&(!a||!ab||!ac||a==v)))return -1;
 memset(w,0,sizeof(*w));w->queue[0]=v;w->queue[1]=c->audio_rate?a:0;
 w->buffer[0]=vb;w->buffer[1]=ab;w->capacity[0]=vc;w->capacity[1]=ac;
 w->config=*c;w->rotate_us=rotate;w->open=open;w->close=close;w->opaque=opaque;return 0;
}
int rw_enable_timed(struct recorder_worker *w,rw_open_timed_fn open){
 if(!w||!open||!w->open||w->active||w->segments||w->ending||w->failed||
    w->ready[0]||w->ready[1]||w->gaps||w->dropped||w->watermark_events||
    (w->config.audio_rate&&w->config.audio_rate!=16000&&w->config.audio_rate!=48000))return -1;
 w->open_timed=open;return 0;
}
/* Signed distance in ms from a packet to a wrapping capture mark. */
static int32_t ahead(uint32_t mark,uint64_t timestamp){return (int32_t)(mark-(uint32_t)(timestamp/1000));}
static int wanted(const struct recorder_worker *w,uint64_t timestamp){
 if(!w->motion_known)return 1;
 return w->motion_seen&&ahead(w->motion_ms,timestamp)>=-RW_EVENT_TAIL_MS;
}
static int ticks(uint64_t us,unsigned rate,uint64_t *out){
 uint64_t seconds=us/1000000,part=((us%1000000)*rate+500000)/1000000;
 if(seconds>(UINT64_MAX-part)/rate)return -1;
 *out=seconds*rate+part;return 0;
}
int rw_track_finished(struct recorder_worker *w,unsigned track){
 if(!w||w->failed||track>1||!w->queue[track])return -1;
 w->track_finished[track]=1;return 0;
}
int rw_track_drained(struct recorder_worker *w,unsigned track){
 if(!w||w->failed||track>1||!w->queue[track]||!w->track_finished[track]||
    w->ready[track]||(track&&w->audio_boundary_pending))return 0;
 struct fq_state *q=w->queue[track]->state;
 return !__atomic_load_n(&q->lost,__ATOMIC_ACQUIRE)&&
        __atomic_load_n(&q->head,__ATOMIC_ACQUIRE)==__atomic_load_n(&q->tail,__ATOMIC_ACQUIRE);
}
/* Can the new audio epoch continue this file without changing its clock?
 * This is the same one-tick quantization tolerance used at sample admission.
 * A forward gap remains in tfdt; only an actual overlap needs a new segment. */
static int audio_follows(struct recorder_worker *w,uint64_t timestamp){
 if(timestamp<w->origin)return 0;
 uint64_t dts;if(ticks(timestamp-w->origin,w->config.audio_rate,&dts))return -1;
 if(dts>UINT64_MAX-w->audio_trim)return -1;
 dts+=w->audio_trim;
 return dts>=w->writer.next[1]||w->writer.next[1]-dts==1;
}
int rw_step(struct recorder_worker *w){
 if(!w||w->failed)return -1;
 /* Timed tracks drain their accepted prefix, including held packets, before
  * reporting loss. Missing future media does not invalidate earlier payloads.
  * Legacy mode retains its immediate reset policy. */
 for(unsigned i=0;i<2;i++)if(w->queue[i]&&w->ready[i]&&
    !w->open_timed&&
    __atomic_load_n(&w->queue[i]->state->lost,__ATOMIC_ACQUIRE))clear_front(w,i);
 for(unsigned i=0;i<2;i++)if(w->queue[i]&&!w->ready[i]){
  int r=(w->open_timed?fq_pop_ordered:fq_pop)(w->queue[i],w->buffer[i],w->capacity[i],&w->packet[i]);
  if(r==FQ_GAP){
   if(i==1||!w->open_timed)forget_audio(w);
   if(w->statistics)count(i?&w->statistics->audio_gaps:&w->statistics->video_gaps);
   if(i==1&&w->open_timed){
    /* All accepted AAC before the loss is saved. Video has not lost a frame
     * merely because audio overflowed: preserve its held/queued packets.
     * Classify the next audio timestamp through the existing epoch policy;
     * a forward gap stays visible in tfdt, a backward epoch waits for IDR. */
    w->gaps++;w->audio_boundary_pending=w->active;
    w->watermark_valid[0]=w->watermark_valid[1]=0;
    return 2;
   }
   w->gaps++;if(end(w,0))return fail(w);
   if(w->open_timed){
    /* The valid video prefix is now saved. Rejoin only at a new IDR, retaining
     * unrelated queued/held AAC and its proven predecessor for decoder roll.
     * Never manufacture continuity across the rejected video interval. */
    w->watermark_valid[0]=0;
    return 2;
   }
   for(unsigned j=0;j<2;j++){clear_front(w,j);w->watermark_valid[j]=0;if(w->queue[j])fq_discard(w->queue[j]);}
   return 2;
  }
  if(r<0)return fail(w);
  if(r==FQ_OK){
   struct fq_packet *p=&w->packet[i];
   if(i){w->audio_front=(struct aac_provenance){0};w->audio_offset=0;}
   if(p->flags==FQ_BOUNDARY){
    /* All preceding audio has been consumed. Inspect the next audio timestamp
     * before deciding whether this epoch needs a new segment. A forward step
     * is representable as a gap in the existing file, without losing payload. */
    if(i!=1||p->size!=1||p->duration!=1||p->timestamp||*(unsigned char *)w->buffer[i])return fail(w);
    if(w->statistics)count(&w->statistics->audio_boundaries);
    w->gaps++;w->audio_boundary_pending=w->active;
    w->watermark_valid[0]=w->watermark_valid[1]=0;
    return 2;
   }
   if(w->watermark_valid[i]&&p->timestamp<w->watermark[i])return fail(w);
   if(p->flags==FQ_WATERMARK){
    if(p->size!=1||p->duration!=1||*(unsigned char *)w->buffer[i])return fail(w);
    w->watermark[i]=p->timestamp;w->watermark_valid[i]=1;w->watermark_events++;return 1;
   }
   if(i){
    int tagged=aq_decode(p->flags,w->buffer[i],p->size,&w->audio_front);
    if(tagged<0||(tagged&&p->duration!=1024))return fail(w);
    if(tagged){w->audio_offset=AQ_PREFIX_BYTES;p->size-=AQ_PREFIX_BYTES;p->flags=FQ_KEYFRAME;}
   }
   if(p->flags&~1u)return fail(w);
   w->ready[i]=1;
  }
 }
 /* A muted-start file has no audio track. Retain its complete video GOP,
  * then begin an audio-bearing file with the held packet at the next IDR. */
 if(w->open_timed&&w->active&&!w->writer.audio){
  w->audio_boundary_pending=w->ready[1];
 }
 if(w->audio_boundary_pending&&(!w->open_timed||w->writer.audio)){
  if(w->ready[1]||w->watermark_valid[1]){
   int follows=audio_follows(w,w->ready[1]?w->packet[1].timestamp:w->watermark[1]);
   if(follows<0)return fail(w);
   if(follows)w->audio_boundary_pending=0;
   else if(!w->ready[1]&&!w->ending&&!w->track_finished[1])return 0;
  }else if(!w->ending&&!w->track_finished[1])return 0;
  /* Quiescent producers with no remaining audio need no epoch transition.
   * Drain their remaining video using the ordinary rotation policy. */
  if((w->ending||w->track_finished[1])&&!w->ready[1])w->audio_boundary_pending=0;
 }
 unsigned video_tail=0;
 if(w->audio_boundary_pending){
  if(w->ready[0]){
   if(w->packet[0].flags&1){if(end(w,0))return fail(w);}
   else video_tail=1;
  }else if(w->ending&&w->ready[1]){
   /* No further video/keyframe can arrive after producers are quiescent.
    * These new-epoch audio packets cannot join the old segment. */
   w->ready[1]=0;drop(w);return 1;
  }else return 0;
 }
 if(!w->ready[0]&&!w->ready[1])return 0;
 if(!video_tail&&!w->ending&&!w->track_finished[1]&&w->ready[0]&&w->queue[1]&&!w->ready[1]&&
    (!w->watermark_valid[1]||w->watermark[1]<w->packet[0].timestamp))return 0;
 if(!w->ending&&!w->track_finished[0]&&!w->ready[0]&&(!w->watermark_valid[0]||w->watermark[0]<w->packet[1].timestamp))return 0;
 unsigned i=video_tail?0:(!w->ready[0]||(w->ready[1]&&w->packet[1].timestamp<w->packet[0].timestamp)?1:0);
 /* Retain leading AAC while finding the first IDR. The IDR is physically
  * written first, but its movie timestamp can follow the audio's origin. */
 unsigned natural=i;
 if(w->open_timed&&!w->active&&w->ready[0])i=0;
 if(w->events&&!video_tail){
  /* Between events, pass over both tracks in time order so neither front
   * goes stale; once motion is in view, wait for a key frame as usual. */
  const struct fq_packet *q=&w->packet[w->active?i:natural];
  /* The hold gives way under queue pressure: newest_ms stops while pushes are refused. */
  if(!w->ending&&!w->event_flush&&!w->track_finished[0]&&ahead(w->newest_ms,q->timestamp)<RW_EVENT_AHEAD_MS&&
     !fq_pressed(w->queue[0])&&!fq_pressed(w->queue[1]))return 0;
  if(!w->active&&!wanted(w,q->timestamp)){
   w->ready[natural]=0;if(natural)forget_audio(w);
   w->skipped++;return 1;
  }
  if(w->active&&!i&&(q->flags&1)&&!wanted(w,q->timestamp)){
   if(end(w,0))return fail(w);
   forget_audio(w);w->ready[0]=0;w->skipped++;return 1;
  }
 }
 struct fq_packet *p=&w->packet[i];w->ready[i]=0;
 if(p->flags&~1u)return fail(w);
 if(!w->active){
  if(i||!(p->flags&1)){if(w->events)w->skipped++;else drop(w);return 1;}
 }else if(!i&&(p->flags&1)&&p->timestamp>=w->origin&&p->timestamp-w->origin>=w->rotate_us){
  if(end(w,0))return fail(w);
 }
 if(!w->active){
  w->origin=p->timestamp;w->audio_trim=0;
  if(w->open_timed){
   struct mp4_config c=w->config;uint64_t first[2]={0,0};
   if(!w->ready[1]){c.audio_rate=0;c.audio_channels=0;}
   else{
    if(w->packet[1].timestamp<w->origin)w->origin=w->packet[1].timestamp;
    if(ticks(w->packet[1].timestamp-w->origin,c.audio_rate,&first[1]))return fail(w);
    if(w->previous_size&&aq_precedes(&w->previous_audio,&w->audio_front))w->audio_trim=1024;
   }
   if(ticks(p->timestamp-w->origin,90000,&first[0])||
      w->open_timed(w->opaque,&w->writer,&c,first,w->audio_trim/1024))return fail(w);
   /* A miswired callback must fail before any media is admitted. */
   if(!w->writer.timing||w->writer.audio!=!!c.audio_rate||
      w->writer.timing->first[0]!=first[0]||w->writer.timing->first[1]!=first[1]||
      w->writer.timing->trim!=w->audio_trim){
    w->active=1;return fail(w);
   }
  }else if(w->open(w->opaque,&w->writer,&w->config))return fail(w);
  w->active=1;w->segments++;
 }
 if(p->timestamp<w->origin){drop(w);return 1;}
 uint64_t dts;unsigned rate=i?w->config.audio_rate:90000;
 if(ticks(p->timestamp-w->origin,rate,&dts))return fail(w);
 if(i){if(dts>UINT64_MAX-w->audio_trim)return fail(w);dts+=w->audio_trim;}
 /* Microsecond transport quantizes a 48 kHz sample boundary. Correct only
  * the one-tick rounding uncertainty; larger overlaps still fail. */
 if(i&&w->writer.next[1]&&
    ((dts<w->writer.next[1]&&w->writer.next[1]-dts==1)||
     (dts>w->writer.next[1]&&dts-w->writer.next[1]==1)))dts=w->writer.next[1];
 const unsigned char *payload=w->buffer[i];if(i)payload+=w->audio_offset;
 if(mp4_sample(&w->writer,i+1,dts,p->duration,!!(p->flags&1),payload,p->size))return fail(w);
 if(w->open_timed){
  if(i){
   forget_audio(w);
   if(w->audio_front.valid&&p->size<=AQ_AAC_BYTES&&p->duration==1024){
    memcpy(w->previous_payload,payload,p->size);w->previous_size=p->size;w->previous_audio=w->audio_front;
   }
  }else if(w->audio_trim&&!w->writer.started[1]){
   if(mp4_sample(&w->writer,2,w->writer.timing->first[1],1024,1,
                 w->previous_payload,w->previous_size))return fail(w);
  }
 }
 return 1;
}
int rw_stop(struct recorder_worker *w){
 if(!w)return -1;
 int r=end(w,w->failed);forget_audio(w);if(r)w->failed=1;return w->failed?-1:0;
}

int rw_finish(struct recorder_worker *w){
 if(!w)return -1;
 w->ending=1;
 while(rw_step(w)>0){}
 return rw_stop(w);
}
