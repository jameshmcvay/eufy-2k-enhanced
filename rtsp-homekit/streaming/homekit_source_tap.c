#include "homekit_source_tap.h"
_Static_assert(__atomic_always_lock_free(4,0),"lock-free fan-out required");
static struct hkst_ops sink;
static uint32_t generation,readers[2],bound;
#define LOAD(p) __atomic_load_n((p),__ATOMIC_SEQ_CST)
#define STORE(p,v) __atomic_store_n((p),(v),__ATOMIC_SEQ_CST)
int hkst_active(void){return (int)(LOAD(&generation)&1);}
int hkst_bind(const struct hkst_ops *ops){
 uint32_t g=LOAD(&generation);
 if(!ops||!ops->context||!ops->video||!ops->audio||bound||(g&1)||g>=UINT32_MAX-1||LOAD(&readers[0])||LOAD(&readers[1]))return -1;
 sink=*ops;bound=1;STORE(&generation,g+1);return 0;
}
void hkst_stop(void){uint32_t g=LOAD(&generation);if(g&1)STORE(&generation,g+1);}
int hkst_retire(void){
 if(hkst_active()||LOAD(&readers[0])||LOAD(&readers[1]))return -1;
 sink=(struct hkst_ops){0};bound=0;return 0;
}
static int enter(unsigned track){
 uint32_t g=LOAD(&generation);if(!(g&1))return 0;
 __atomic_fetch_add(&readers[track],1,__ATOMIC_SEQ_CST);
 if(g==LOAD(&generation))return 1;
 __atomic_fetch_sub(&readers[track],1,__ATOMIC_SEQ_CST);return 0;
}
static void leave(unsigned track){__atomic_fetch_sub(&readers[track],1,__ATOMIC_SEQ_CST);}
void hkst_video(const void *data,uint32_t bytes,uint64_t timestamp){
 if(!data||!bytes||!enter(0))return;
 sink.video(sink.context,data,bytes,timestamp);leave(0);
}
void hkst_audio(const int16_t *pcm,uint32_t sequence,uint64_t timestamp,uint32_t valid,uint32_t enabled){
 if(valid>1||enabled>1||!enter(1))return;
 sink.audio(sink.context,valid&&enabled?pcm:0,sequence,timestamp,valid,enabled);leave(1);
}
