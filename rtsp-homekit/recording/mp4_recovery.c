#include "mp4_recovery.h"
#include "plain_mp4.h"
#include "recording_memory.h"
#include <limits.h>

struct span { const unsigned char *p; size_t n; };
static uint32_t be32(const unsigned char *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static uint64_t be64(const unsigned char *p){return (uint64_t)be32(p)<<32|be32(p+4);}
static unsigned be16(const unsigned char *p){return (unsigned)p[0]<<8|p[1];}
/* Find exactly one child while validating all sibling boundaries. */
static int child(struct span parent,const char *name,struct span *out){
    unsigned found=0;
    while(parent.n){
        if(parent.n<8)return -1;
        uint32_t size=be32(parent.p);
        if(size<8||size>parent.n)return -1;
        if(!memcmp(parent.p+4,name,4)){out->p=parent.p+8;out->n=size-8;found++;}
        parent.p+=size;parent.n-=size;
    }
    return found==1?0:-1;
}
struct context {
    const unsigned char *header;size_t header_size;
    struct mp4_timing *timing;struct mp4_recovery_plan *plan;
};
static int mutable_byte(const struct mp4_timing *t,size_t p,unsigned audio){
    if(p>=t->movie_duration&&p-t->movie_duration<8)return 1;
    for(unsigned i=0;i<1+audio;i++){
        if((p>=t->track_duration[i]&&p-t->track_duration[i]<8)||
           (p>=t->media_duration[i]&&p-t->media_duration[i]<8)||
           (p>=t->edit_duration[i]&&p-t->edit_duration[i]<8))return 1;
    }
    return 0;
}
static int compare_header(void *opaque,const void *data,size_t size){
    struct context *c=opaque;const unsigned char *p=data;
    if(size!=c->header_size)return -1;
    for(size_t i=0;i<size;i++)
        if(!mutable_byte(c->timing,i,!!c->plan->audio_rate)&&p[i]!=c->header[i])return -1;
    return 0;
}
static int capture_update(void *opaque,uint64_t offset,const void *data,size_t size){
    struct context *c=opaque;struct mp4_recovery_plan *p=c->plan;
    if(size!=8||p->update_count>=7||offset>p->header_size||size>p->header_size-offset)return -1;
    p->updates[p->update_count].offset=offset;
    p->updates[p->update_count++].value=be64(data);return 0;
}
static int config_track(struct span tr,struct mp4_config *config,uint64_t first[2],
                        unsigned *preroll,struct span *hvcc,unsigned *seen){
    struct span tk,md,mh,ed,el,mi,st,sd,entry,codec;
    if(child(tr,"tkhd",&tk)||tk.n!=96||be32(tk.p)!=0x1000007)return -1;
    unsigned id=be32(tk.p+20);
    if(id<1||id>2||(*seen&(1u<<id)))return -1;
    *seen|=1u<<id;
    if(child(tr,"mdia",&md)||child(md,"mdhd",&mh)||mh.n!=36||be32(mh.p)!=0x1000000||
       child(tr,"edts",&ed)||child(ed,"elst",&el)||el.n<28||be32(el.p)!=0x1000000)return -1;
    unsigned rate=be32(mh.p+20),count=be32(el.p+4);
    if((id==1&&rate!=90000)||(id==2&&rate!=16000&&rate!=48000)||
       (count!=1&&count!=2)||el.n!=8+20*count)return -1;
    unsigned factor=720000/rate;
    first[id-1]=0;
    if(count==2){
        uint64_t delay=be64(el.p+8);
        if(!delay||delay%factor||be64(el.p+16)!=UINT64_MAX||be32(el.p+24)!=0x10000)return -1;
        first[id-1]=delay/factor;
    }
    const unsigned char *last=el.p+8+20*(count-1);uint64_t trim=be64(last+8);
    if(be32(last+16)!=0x10000||(id==1&&trim)||(id==2&&(trim>8192||trim%1024)))return -1;
    if(id==2)*preroll=(unsigned)(trim/1024);
    if(child(md,"minf",&mi)||child(mi,"stbl",&st)||child(st,"stsd",&sd)||
       sd.n<16||be32(sd.p)||be32(sd.p+4)!=1)return -1;
    struct span entries={sd.p+8,sd.n-8};
    if(id==1){
        int hevc=entries.n>=8&&!memcmp(entries.p+4,"hvc1",4);
        if(child(entries,hevc?"hvc1":"avc1",&entry)||entry.n<78)return -1;
        config->width=be16(entry.p+24);config->height=be16(entry.p+26);
        struct span extensions={entry.p+78,entry.n-78};
        if(child(extensions,hevc?"hvcC":"avcC",&codec))return -1;
        if(hevc)*hvcc=codec;
        else {
            if(codec.n<9)return -1;
            size_t sps=be16(codec.p+6);
            if(sps>codec.n-9||codec.n-9-sps<2)return -1;
            size_t pps_at=9+sps,pps=be16(codec.p+pps_at);
            if(pps!=codec.n-pps_at-2)return -1;
            config->sps=codec.p+8;config->sps_size=sps;
            config->pps=codec.p+pps_at+2;config->pps_size=pps;
        }
    }else {
        if(child(entries,"mp4a",&entry)||entry.n<28)return -1;
        config->audio_rate=rate;config->audio_channels=be16(entry.p+16);
    }
    return 0;
}
static int fragment(const unsigned char *m,unsigned size,unsigned sequence,unsigned audio,
                    unsigned *track,uint64_t *dts,unsigned *duration,unsigned *bytes,unsigned *key){
    if(be32(m)!=size||memcmp(m+4,"moof",4)||be32(m+8)!=16||memcmp(m+12,"mfhd",4)||
       be32(m+16)||be32(m+20)!=sequence||be32(m+24)!=size-24||memcmp(m+28,"traf",4)||
       be32(m+32)!=16||memcmp(m+36,"tfhd",4)||be32(m+40)!=0x20000||
       be32(m+48)!=20||memcmp(m+52,"tfdt",4)||be32(m+56)!=0x1000000||
       be32(m+68)!=32||memcmp(m+72,"trun",4)||be32(m+76)!=0x701||be32(m+80)!=1||
       be32(m+84)!=size+8)return -1;
    *track=be32(m+44);*dts=be64(m+60);*duration=be32(m+88);*bytes=be32(m+92);
    unsigned flags=be32(m+96);
    if(*track<1||*track>1+audio||!*duration||!*bytes||*bytes>2*1024*1024||
       (flags!=0x02000000&&flags!=0x01010000))return -1;
    *key=flags==0x02000000;
    if(*track==1)return size==100?0:-1;
    static const unsigned char group[28]={0,0,0,28,'s','b','g','p',0,0,0,0,
        'r','o','l','l',0,0,0,1,0,0,0,1,0,0,0,1};
    return size==128&&*duration==1024&&*bytes<=8191&&*key&&!memcmp(m+100,group,28)?0:-1;
}
int mp4_recovery_plan(mp4_read_at_fn read_at,void *opaque,uint64_t size,struct mp4_recovery_plan *out){
    if(!read_at||!out)return -1;
    memset(out,0,sizeof(*out));out->source_size=size;
    unsigned char header[4096],moof[128],h[8];
    if(size<36)return -1;
    if(read_at(opaque,0,header,36))return -2;
    if(be32(header)!=28||memcmp(header+4,"ftyp",4)||memcmp(header+32,"moov",4))return -1;
    unsigned moov_size=be32(header+28);
    if(moov_size<8||moov_size>sizeof(header)-28||moov_size>size-28)return -1;
    unsigned header_size=28+moov_size;
    if(read_at(opaque,36,header+36,header_size-36))return -2;
    struct span moov={header+36,moov_size-8},hvcc={0};struct mp4_config config={0};
    uint64_t first[2]={0},audio_track=0,audio_boxes[16]={0};unsigned seen=0,preroll=0;
    struct span rest=moov;
    while(rest.n){
        if(rest.n<8)return -1;
        unsigned n=be32(rest.p);
        if(n<8||n>rest.n)return -1;
        if(!memcmp(rest.p+4,"trak",4)){
            struct span tr={rest.p+8,n-8};
            unsigned before=seen;
            if(config_track(tr,&config,first,&preroll,&hvcc,&seen))return -1;
            if(!(before&4)&&(seen&4))audio_track=(uint64_t)(rest.p-header)+4;
        }
        rest.p+=n;rest.n-=n;
    }
    if(seen!=2&&seen!=6)return -1;
    out->header_size=header_size;out->audio_rate=config.audio_rate;out->hevc=!!hvcc.p;
    struct mp4_writer writer;struct mp4_timing timing;
    struct context context={header,header_size,&timing,out};
    if(mp4_begin_timed(&writer,&timing,&config,hvcc.p,hvcc.n,first,preroll,
                       compare_header,capture_update,&context))return -1;
    uint64_t at=header_size;unsigned sequence=1;
    while(at<size){
        if(sequence==UINT32_MAX)return -1;
        if(size-at<8){
            size_t tail=(size_t)(size-at);
            if(read_at(opaque,at,h,tail))return -2;
            static const unsigned char video[8]={0,0,0,100,'m','o','o','f'},audio[8]={0,0,0,128,'m','o','o','f'};
            if(memcmp(h,video,tail)&&(!writer.audio||memcmp(h,audio,tail)))return -1;
            break;
        }
        if(read_at(opaque,at,h,8))return -2;
        unsigned n=be32(h);
        if((n!=100&&n!=128)||memcmp(h+4,"moof",4))return -1;
        if(n>size-at)break;
        if(read_at(opaque,at,moof,n))return -2;
        unsigned track,duration,bytes,key;uint64_t dts;
        if(fragment(moof,n,sequence,writer.audio,&track,&dts,&duration,&bytes,&key))return -1;
        if(size-at-n<8)break;
        if(read_at(opaque,at+n,h,8))return -2;
        if(be32(h)!=bytes+8||memcmp(h+4,"mdat",4))return -1;
        if(bytes>size-at-n-8)break;
        unsigned i=track-1;
        if(dts>UINT64_MAX-duration||dts+duration>UINT64_MAX-first[i]||
           first[i]+dts+duration>UINT64_MAX/timing.factor[i]||
           (!writer.started[i]&&dts)||
           (writer.started[i]&&first[i]+dts<writer.next[i])||
           (i==0&&!writer.started[0]&&!key)||(i==1&&!writer.started[0]))return -1;
        if(i==1&&out->samples[1]<8){
            /* Keep moof/mfhd and its sequence number, retire only the audio
             * traf. Dropping the whole moof makes Apple stop at that gap. */
            audio_boxes[2*out->samples[1]]=at+28;
            audio_boxes[2*out->samples[1]+1]=at+n+4;
        }
        writer.next[i]=first[i]+dts+duration;writer.started[i]=1;out->samples[i]++;
        at+=n+8+bytes;out->complete_size=at;sequence++;
    }
    if(writer.audio&&(!writer.started[1]||writer.next[1]-first[1]<=timing.trim)){
        /* No AAC lies in the presentation interval. Preserve valid video and
         * keep all original bytes in place, but do not expose preroll as sound.
         * The original header was validated byte-for-byte above. */
        struct span mvex;uint64_t audio_trex=0;
        if(!audio_track||out->samples[1]>8||child(moov,"mvex",&mvex))return -1;
        while(mvex.n){
            if(mvex.n<8)return -1;
            unsigned n=be32(mvex.p);if(n<8||n>mvex.n)return -1;
            if(n==32&&!memcmp(mvex.p+4,"trex",4)&&be32(mvex.p+12)==2)
                audio_trex=(uint64_t)(mvex.p-header)+4;
            mvex.p+=n;mvex.n-=n;
        }
        if(!audio_trex)return -1;
        out->free_offsets[out->free_count++]=audio_track;
        out->free_offsets[out->free_count++]=audio_trex;
        for(unsigned i=0;i<2*out->samples[1];i++)out->free_offsets[out->free_count++]=audio_boxes[i];
        writer.audio=0;
    }
    /* Finalize in memory only: all computed updates are captured in the plan. */
    if(!out->complete_size||mp4_finish_timed(&writer)){out->update_count=out->free_count=0;return -1;}
    return 0;
}
