#include "frame_queue.h"
#include "recording_memory.h"
_Static_assert(__atomic_always_lock_free(4, 0), "32-bit lock-free atomics required");
#define LOAD(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p,v) __atomic_store_n((p),(v),__ATOMIC_RELEASE)
static int power(uint32_t n) { return n && !(n&(n-1)) && n<=(1u<<30); }
static void add(uint32_t *counter,uint32_t n){
    uint32_t old=__atomic_load_n(counter,__ATOMIC_RELAXED);
    STORE(counter,n>UINT32_MAX-old?UINT32_MAX:old+n);
}
int fq_discontinuity(struct frame_queue *q){
    if(!q||!q->state)return FQ_INVALID;
    if(q->losses)add(&q->losses->source_events,1);
    STORE(&q->state->lost,1);return FQ_GAP;
}
int fq_bind(struct frame_queue *q,void *bytes,uint32_t capacity,
            struct fq_packet *packets,uint32_t slots,struct fq_state *state) {
    if (!q || !bytes || !packets || !state || !power(capacity) || !power(slots)) return FQ_INVALID;
    memset(q,0,sizeof(*q));q->bytes=bytes;q->packets=packets;
    q->byte_capacity=capacity;q->packet_capacity=slots;q->state=state;return FQ_OK;
}
int fq_init(struct frame_queue *q,void *bytes,uint32_t capacity,struct fq_packet *packets,uint32_t slots){
    if(!q)return FQ_INVALID;
    return fq_bind(q,bytes,capacity,packets,slots,&q->local);
}
static void copy_in(struct frame_queue *q,uint32_t cursor,const void *data,uint32_t size) {
    uint32_t offset=cursor&(q->byte_capacity-1),first=q->byte_capacity-offset;
    if(first>size)first=size;
    memcpy(q->bytes+offset,data,first);
    if(size>first)memcpy(q->bytes,(const unsigned char *)data+first,size-first);
}
static int push(struct frame_queue *q,const void *data,uint32_t first_size,
                const void *second,uint32_t second_size,uint64_t timestamp,uint32_t duration,uint32_t flags) {
    if(!q||!q->state||!data||!first_size||!duration||first_size>UINT32_MAX-second_size)return FQ_INVALID;
    uint32_t size=first_size+second_size;
    if(LOAD(&q->state->lost)){
        if(q->losses)add(&q->losses->rejected_packets,1);
        return FQ_GAP;
    }
    uint32_t head=LOAD(&q->state->head),tail=LOAD(&q->state->tail),used=q->state->byte_head-LOAD(&q->state->byte_tail);
    if(size>q->byte_capacity || head-tail>=q->packet_capacity || size>q->byte_capacity-used) {
        if(q->losses){add(&q->losses->capacity_events,1);add(&q->losses->rejected_packets,1);}
        STORE(&q->state->lost,1);return FQ_GAP;
    }
    uint32_t cursor=q->state->byte_head;
    copy_in(q,cursor,data,first_size);
    if(second_size)copy_in(q,cursor+first_size,second,second_size);
    q->packets[head&(q->packet_capacity-1)]=(struct fq_packet){timestamp,duration,flags,size,cursor};
    q->state->byte_head=cursor+size;STORE(&q->state->head,head+1);return FQ_OK;
}
int fq_push(struct frame_queue *q,const void *data,uint32_t size,
            uint64_t timestamp,uint32_t duration,uint32_t flags) {
    return push(q,data,size,0,0,timestamp,duration,flags);
}
int fq_push_pair(struct frame_queue *q,const void *first,uint32_t first_size,
                  const void *second,uint32_t second_size,uint64_t timestamp,uint32_t duration,uint32_t flags){
    if(!second||!second_size)return FQ_INVALID;
    return push(q,first,first_size,second,second_size,timestamp,duration,flags);
}
int fq_pressed(const struct frame_queue *q){
    if(!q||!q->state)return 0;
    if(LOAD(&q->state->lost))return 1;
    uint32_t head=LOAD(&q->state->head),tail=LOAD(&q->state->tail);
    if(head==tail)return 0;
    if(head-tail>=q->packet_capacity-q->packet_capacity/4)return 1;
    struct fq_packet last=q->packets[(head-1)&(q->packet_capacity-1)];
    return last.offset+last.size-LOAD(&q->state->byte_tail)>=q->byte_capacity-q->byte_capacity/4;
}
uint32_t fq_discard(struct frame_queue *q){
    if(!q||!q->state)return 0;
    uint32_t head=LOAD(&q->state->head),tail=LOAD(&q->state->tail);
    if(head!=tail){
        struct fq_packet last=q->packets[(head-1)&(q->packet_capacity-1)];
        STORE(&q->state->byte_tail,last.offset+last.size);
        STORE(&q->state->tail,head);
        if(q->losses)add(&q->losses->discarded_packets,head-tail);
    }
    return head-tail;
}
static int pop(struct frame_queue *q,void *out,size_t capacity,struct fq_packet *packet,unsigned ordered) {
    if(!q || !q->state || !out || !packet)return FQ_INVALID;
    if(LOAD(&q->state->lost)&&
       (!ordered||LOAD(&q->state->tail)==LOAD(&q->state->head))) {
        /* Producer is stopped at the loss gate. Publish both reclamations
         * before reopening it; never race a producer-owned byte_head read.
         * Ordered consumption reaches this branch only after the accepted
         * prefix has been delivered, so it need not discard any packet. */
        if(!ordered)fq_discard(q);
        STORE(&q->state->lost,0);return FQ_GAP;
    }
    uint32_t tail=LOAD(&q->state->tail),head=LOAD(&q->state->head);
    if(tail==head)return FQ_EMPTY;
    struct fq_packet p=q->packets[tail&(q->packet_capacity-1)];
    if(capacity<p.size)return FQ_SMALL;
    uint32_t offset=p.offset&(q->byte_capacity-1),first=q->byte_capacity-offset;
    if(first>p.size)first=p.size;
    memcpy(out,q->bytes+offset,first);
    if(p.size>first)memcpy((unsigned char *)out+first,q->bytes,p.size-first);
    *packet=p;STORE(&q->state->byte_tail,p.offset+p.size);STORE(&q->state->tail,tail+1);return FQ_OK;
}
int fq_pop(struct frame_queue *q,void *out,size_t capacity,struct fq_packet *packet){
    return pop(q,out,capacity,packet,0);
}
int fq_pop_ordered(struct frame_queue *q,void *out,size_t capacity,struct fq_packet *packet){
    return pop(q,out,capacity,packet,1);
}
