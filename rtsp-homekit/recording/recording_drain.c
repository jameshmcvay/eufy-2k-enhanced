#include "recording_drain.h"
int recording_drain(struct recording_view *v,void *video,size_t vn,void *audio,size_t an,uint64_t *discarded){
 if(!v||!v->shared||!video||!audio||!discarded)return -1;
 struct frame_queue *queues[2]={&v->video,&v->audio};
 void *buffers[2]={video,audio};size_t capacities[2]={vn,an};
 for(unsigned i=0;i<2;i++){
  struct frame_queue *q=queues[i];
  for(unsigned n=0;n<=q->packet_capacity;n++){
   struct fq_packet p;int r=fq_pop(q,buffers[i],capacities[i],&p);
   if(r==FQ_EMPTY)break;
   if(r==FQ_GAP)continue;
   if(r!=FQ_OK)return -1;
   if(p.flags!=FQ_WATERMARK&&p.flags!=FQ_BOUNDARY&&*discarded!=UINT64_MAX)(*discarded)++;
  }
 }
 return 0;
}
