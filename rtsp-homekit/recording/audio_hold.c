#include "audio_hold.h"
#include "recording_memory.h"
void ah_init(struct audio_hold *s){if(s)memset(s,0,sizeof(*s));}
int ah_begin(struct audio_hold *s,uint32_t epoch,uint32_t delay){
 if(!s||!epoch||delay>9600||(s->initialized&&epoch<=s->epoch))return AH_INVALID;
 if(s->count)return AH_BUSY;
 s->epoch=epoch;s->delay=delay;s->initialized=1;s->have_index=s->ending=0;
 s->head=0;s->last_index=0;return AH_OK;
}
int ah_push(struct audio_hold *s,const void *data,uint32_t bytes,uint64_t index){
 if(!s||!s->initialized||s->ending||!data||!bytes||bytes>AH_PACKET_BYTES||index%1024||
    index>(uint64_t)UINT32_MAX*960||
    (s->have_index&&index!=s->last_index+1024))return AH_INVALID;
 if(s->count==AH_CAPACITY)return AH_FULL;
 struct ah_packet *p=&s->packets[(s->head+s->count)%AH_CAPACITY];
 p->coded_index=index;p->epoch=s->epoch;p->delay=s->delay;p->bytes=bytes;
 p->capture_index=index>s->delay?(uint32_t)((index-s->delay)/960):0;
 memcpy(p->data,data,bytes);s->count++;s->last_index=index;s->have_index=1;return AH_OK;
}
const struct ah_packet *ah_front(const struct audio_hold *s){
 return s&&s->count?&s->packets[s->head]:0;
}
int ah_pop(struct audio_hold *s){
 if(!s)return AH_INVALID;
 if(!s->count)return AH_EMPTY;
 s->head=(s->head+1)%AH_CAPACITY;s->count--;return AH_OK;
}
int ah_end(struct audio_hold *s){
 if(!s||!s->initialized)return AH_INVALID;
 s->ending=1;return AH_OK;
}
uint32_t ah_discard(struct audio_hold *s){
 if(!s)return 0;
 uint32_t n=s->count;s->count=0;s->head=0;s->ending=1;return n;
}
