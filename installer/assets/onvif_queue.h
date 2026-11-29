/* Bounded per-subscriber history. Caller holds the shared-memory semaphore.
 * Overflow is sticky: only a NEW subscription may clear delivery loss.
 * No durable replay or guarantee beyond the sampled detector state.
 */
#ifndef EUFY_ONVIF_QUEUE_H
#define EUFY_ONVIF_QUEUE_H
#include <stdint.h>
#include <string.h>
#define EUFY_EVENT_CAPACITY 64
struct eufy_event { int64_t utc; uint32_t event; uint8_t state, initialized; };
struct eufy_queue {
    uint32_t head, count, lost;
    struct eufy_event items[EUFY_EVENT_CAPACITY];
};
static void eufy_queue_reset(struct eufy_queue *q) { memset(q,0,sizeof(*q)); }
static void eufy_queue_add(struct eufy_queue *q, unsigned event, int state, int initialized, int64_t utc) {
    if(q->lost)return;
    if(q->count==EUFY_EVENT_CAPACITY){q->lost=1;return;}
    struct eufy_event *e=&q->items[(q->head+q->count)%EUFY_EVENT_CAPACITY];
    e->utc=utc;e->event=event;e->state=!!state;e->initialized=!!initialized;q->count++;
}
static void eufy_queue_drop(struct eufy_queue *q,unsigned count) {
    if(count>q->count){q->lost=1;return;}
    q->head=(q->head+count)%EUFY_EVENT_CAPACITY;q->count-=count;
}
#endif
