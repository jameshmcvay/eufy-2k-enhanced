/* Experimental routing core only. No constructor or live patch interface.
 * All hooks install before native workers. On any negative result the caller
 * MUST stop the trial process; never continue with a partially verified graph.
 * Source bind runs before FS2 EnableChn; teardown runs only after DisableChn
 * has drained the source graph. JPEG3/Encoder2 live for this process lifetime:
 * detach their edge on FS2 teardown and reuse them on FS2 reinitialization.
 * Do not destroy a channel while the independent snapshot requester is alive.
 * Full SDK shutdown/reinitialization within the same process is not supported.
 */
#ifndef EUFY_JPEG_SOURCE2_ROUTE_H
#define EUFY_JPEG_SOURCE2_ROUTE_H
#include <stdint.h>
#define JS_TABLE 0x11fed00u
#define JS_CHANNEL (0x11fef88u+3u*776u)
struct js_ops {
 void *opaque;
 int (*read)(void *,uint32_t,uint32_t *);
 int (*source_shape)(void *);
 int (*bind)(void *,unsigned); /* destination0=IVS0,1=Encoder2; source FS2 */
 int (*unbind)(void *,unsigned);
 int (*create_group)(void *),(*register_jpeg)(void *);
};
struct js_state {uint32_t phase,error,source,ivs,encoder,registrations,retained_starts,retained_stops;};
enum {JS_EMPTY,JS_BOUND,JS_REGISTERED,JS_DETACHED,JS_FAILED=255};
#ifndef JS_READ_ONLY
static int js_fail(struct js_state *s,unsigned error){s->phase=JS_FAILED;s->error=error;return -1;}
#endif
static int js_ptr(uint32_t p){return p>=0x10000&&p<=0x7fffee00&&!(p&3);}
static int js_read(const struct js_ops *o,uint32_t at,uint32_t *v){
 return (at&3)||at<0x10000||at>0x7fffeffc||o->read(o->opaque,at,v)?-1:0;
}
static int js_eq(const struct js_ops *o,uint32_t at,uint32_t want){uint32_t v;return !js_read(o,at,&v)&&v==want;}
static int js_node(const struct js_ops *o,uint32_t ptr,unsigned group,unsigned outputs){
 return js_ptr(ptr)&&js_eq(o,ptr+0x12c,ptr)&&js_eq(o,ptr+0x130,group)&&js_eq(o,ptr+0x134,outputs);
}
static int js_empty_observers(const struct js_ops *o,uint32_t ptr,unsigned from){
 for(unsigned i=from;i<5;i++)if(!js_eq(o,ptr+0x14+8*i,0)||!js_eq(o,ptr+0x18+8*i,0))return 0;
 return 1;
}
/* Exact contiguous source slots matter: generic native detach does not compact
 * holes, while notify iterates count. This experiment never removes slot0 first. */
static int js_graph(const struct js_ops *o,const struct js_state *s,unsigned count){
 if(count>2||!js_node(o,s->source,2,3)||!js_node(o,s->ivs,0,1)||
    !js_eq(o,JS_TABLE+8,s->source)||!js_eq(o,JS_TABLE+18*4,s->ivs)||
    !js_eq(o,s->source+0x10,0)||!js_eq(o,s->source+0x3c,count)||
    !js_eq(o,s->ivs+0x10,count?s->source:0)||!js_empty_observers(o,s->source,count))return 0;
 if(count&&(!js_eq(o,s->source+0x14,s->ivs)||!js_eq(o,s->source+0x18,s->source+0x138)))return 0;
 if(count==2&&(!js_node(o,s->encoder,2,1)||!js_eq(o,JS_TABLE+8*4,s->encoder)||
    !js_eq(o,s->source+0x1c,s->encoder)||!js_eq(o,s->source+0x20,s->source+0x138)||
    !js_eq(o,s->encoder+0x10,s->source)||!js_eq(o,s->encoder+0x3c,0)||
    !js_empty_observers(o,s->encoder,0)))return 0;
 return 1;
}
static int js_group_slots(const struct js_ops *o,uint32_t expected){
 uint32_t table;if(js_read(o,0x11fef80,&table)||!js_ptr(table))return 0;
 uint32_t record=table+2*20+4;
 return js_eq(o,record,2)&&js_eq(o,record+4,!!expected)&&
        js_eq(o,record+8,expected)&&js_eq(o,record+12,0)&&js_eq(o,record+16,0);
}
static int js_registered(const struct js_ops *o){
 uint32_t table,word;
 return !js_read(o,0x11fef80,&table)&&js_ptr(table)&&
        js_eq(o,JS_CHANNEL,3)&&js_eq(o,JS_CHANNEL+4,table+2*20+4)&&
        !js_read(o,JS_CHANNEL+0x108,&word)&&(word&255)==1&&
        js_eq(o,JS_CHANNEL+0x98,0x04000000)&&
        !js_read(o,JS_CHANNEL+0x9c,&word)&&(word>>16)==768&&
        js_eq(o,JS_CHANNEL+0xa0,432)&&js_group_slots(o,JS_CHANNEL);
}
#ifndef JS_READ_ONLY
static int js_owned_encoder(const struct js_ops *o,const struct js_state *s){
 return js_node(o,s->encoder,2,1)&&js_eq(o,JS_TABLE+8*4,s->encoder)&&
        js_eq(o,s->encoder+0x3c,0)&&js_empty_observers(o,s->encoder,0);
}
static int js_prepare(struct js_state *s,const struct js_ops *o){
 unsigned reuse=s->phase==JS_DETACHED;
 if((s->phase!=JS_EMPTY&&!reuse)||s->error||js_read(o,JS_TABLE+8,&s->source)||
    js_read(o,JS_TABLE+18*4,&s->ivs)||!js_graph(o,s,0)||
    o->source_shape(o->opaque))return js_fail(s,1);
 if(reuse){
  if(!js_owned_encoder(o,s)||!js_eq(o,s->encoder+0x10,0)||
     (s->registrations?!js_registered(o):!js_group_slots(o,0)))return js_fail(s,2);
 }else if(!js_eq(o,JS_TABLE+8*4,0))return js_fail(s,2);
 /* Keep the original motion binding, then add the last slot before source enable. */
 if(o->bind(o->opaque,0)||!js_graph(o,s,1))return js_fail(s,3);
 if(!reuse&&(o->create_group(o->opaque)||js_read(o,JS_TABLE+8*4,&s->encoder)||
    !js_owned_encoder(o,s)||!js_eq(o,s->encoder+0x10,0)||!js_group_slots(o,0)))return js_fail(s,4);
 if(o->bind(o->opaque,1)||!js_graph(o,s,2))return js_fail(s,5);
 s->phase=s->registrations?JS_REGISTERED:JS_BOUND;return 0;
}
static int js_register(struct js_state *s,const struct js_ops *o,unsigned group,unsigned channel){
 uint32_t flag;
 if(s->phase!=JS_BOUND||s->error||group!=0||channel!=3||!js_graph(o,s,2)||
    !js_eq(o,JS_CHANNEL,3)||!js_eq(o,JS_CHANNEL+0x170,0)||
    js_read(o,JS_CHANNEL+0x108,&flag)||(flag&255)||!js_group_slots(o,0))return js_fail(s,5);
 if(o->register_jpeg(o->opaque)||!js_registered(o)||!js_eq(o,JS_CHANNEL+0x170,0))return js_fail(s,6);
 s->phase=JS_REGISTERED;s->registrations++;return 0;
}
/* Return1 skips native JPEG creation/destruction,0 executes the original block.
 * Other logical video streams already skip JPEG and retain that behavior. */
static int js_start_decision(struct js_state *s,const struct js_ops *o,unsigned stream){
 if(stream>1||s->error)return js_fail(s,7);
 if(stream)return 1;
 if(!js_graph(o,s,2))return js_fail(s,8);
 if(s->phase==JS_BOUND)return 0;
 if(s->phase!=JS_REGISTERED||!js_registered(o))return js_fail(s,9);
 s->retained_starts++;return 1;
}
static int js_stop_decision(struct js_state *s,const struct js_ops *o,unsigned stream){
 if(stream>1||s->error)return js_fail(s,10);
 if(stream)return 1;
 if(s->phase==JS_EMPTY)return 0;
 if(s->phase==JS_DETACHED){
  if(!s->registrations||!js_owned_encoder(o,s)||!js_eq(o,s->encoder+0x10,0)||!js_registered(o))return js_fail(s,11);
 }else if(!js_graph(o,s,2)||s->phase!=JS_REGISTERED||!js_registered(o))return js_fail(s,11);
 s->retained_stops++;return 1;
}
static int js_drained(const struct js_ops *o,const struct js_state *s){
 return js_eq(o,s->encoder+0xe0,0)&&js_eq(o,s->encoder+0x120,0);
}
static int js_teardown(struct js_state *s,const struct js_ops *o){
 if(s->error||(s->phase!=JS_BOUND&&s->phase!=JS_REGISTERED)||!js_graph(o,s,2)||!js_drained(o,s))return js_fail(s,12);
 if(s->phase==JS_REGISTERED&&!js_registered(o))return js_fail(s,13);
 /* The source has stopped. Remove our LAST edge before the original IVS edge;
  * keep the independent JPEG requester/channel alive for a possible reinit. */
 if(o->unbind(o->opaque,1)||!js_graph(o,s,1)||!js_eq(o,s->encoder+0x10,0))return js_fail(s,14);
 if(o->unbind(o->opaque,0)||!js_graph(o,s,0))return js_fail(s,15);
 s->phase=JS_DETACHED;s->source=s->ivs=0;return 0;
}
#endif /* mutation operations */
#endif
