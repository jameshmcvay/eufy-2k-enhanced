#include "hevc_rtp.h"
#include "../recording/recording_memory.h"
int hevc_rtp_nal(const void *data,size_t size,uint32_t timestamp,int last,
                  size_t limit,void *scratch,size_t capacity,hevc_rtp_emit emit,void *ctx){
    if(!data||size<3||size>2*1024*1024||!emit||!scratch||limit<4||
       limit>65507-12||capacity<limit)return -1;
    const unsigned char *p=data;
    unsigned type=(p[0]>>1)&63;
    if((p[0]&128)||!(p[1]&7)||type>=48)return -1;
    if(size<=limit)return emit(ctx,data,size,timestamp,!!last)?-2:0;
    unsigned char *out=scratch;
    out[0]=(p[0]&129)|(49<<1);out[1]=p[1];
    size_t at=2;
    while(at<size){
        size_t n=size-at;if(n>limit-3)n=limit-3;
        out[2]=(unsigned char)(type|(at==2?128:0)|(at+n==size?64:0));
        memcpy(out+3,p+at,n);
        if(emit(ctx,out,n+3,timestamp,last&&at+n==size))return -2;
        at+=n;
    }
    return 0;
}

static size_t start_code(const unsigned char *p,size_t n){
 if(n>=3&&!p[0]&&!p[1]){
  if(p[2]==1)return 3;
  if(n>=4&&!p[2]&&p[3]==1)return 4;
 }
 return 0;
}
/* Advance across one Annex B NAL; trim trailing_zero_8bits, not RBSP bytes. */
static int next_nal(const unsigned char **p,size_t *remaining,
 const unsigned char **nal,size_t *bytes){
 size_t prefix=start_code(*p,*remaining);if(!prefix)return -1;
 *p+=prefix;*remaining-=prefix;
 size_t n=0;while(n<*remaining&&!start_code(*p+n,*remaining-n))n++;
 *nal=*p;*bytes=n;while(*bytes&&(*nal)[*bytes-1]==0)(*bytes)--;
 *p+=n;*remaining-=n;
 return *bytes<3?-1:0;
}
int hevc_access_unit_info(const void *data,size_t size,int *key){
 if(!data||!size||size>2*1024*1024||!key)return -1;
 *key=0;
 const unsigned char *p=data,*nal;size_t left=size,n;unsigned vcl=0,idr=0;
 /* Restrict to our no-reordering camera path. CRA requires additional leading
  * picture handling and is deliberately not a clean-start signal here. */
 while(left){
  if(next_nal(&p,&left,&nal,&n))goto invalid;
  unsigned type=(nal[0]>>1)&63;
  if((nal[0]&129)||nal[1]!=1)goto invalid;
  if(type==0||type==1||type==19||type==20){
   unsigned key=type==19||type==20;
   if(vcl&&idr!=key)goto invalid;
   vcl++;idr=key;
  }else if(type!=32&&type!=33&&type!=34&&type!=35&&type!=38&&type!=39&&type!=40)goto invalid;
 }
 if(!vcl)goto invalid;
 *key=(int)idr;return 0;
invalid:return -1;
}

int hevc_rtp_access_unit(struct hevc_rtp_session *session,const void *data,size_t size,
 uint32_t ts,size_t limit,void *scratch,size_t capacity,hevc_rtp_emit emit,void *ctx){
 if(!session)return -1;
 if(!data||!size||size>2*1024*1024||!emit||!scratch||limit<4||
    limit>65507-12||capacity<limit){session->ready=0;return -1;}
 int idr;
 if(hevc_access_unit_info(data,size,&idr)){session->ready=0;return -1;}
 const unsigned char *p,*nal;size_t left,n;
 if(!session->ready&&!idr)return 1;
 p=data;left=size;
 while(left){
  if(next_nal(&p,&left,&nal,&n))goto invalid;
  int result=hevc_rtp_nal(nal,n,ts,!left,limit,scratch,capacity,emit,ctx);
  if(result){session->ready=0;return result;}
 }
 session->ready=1;return 0;
invalid:
 session->ready=0;return -1;
}

int hevc_access_unit_lengths(const void *data,size_t size,void *output,size_t capacity,size_t *written){
 if(!written)return -1;
 *written=0;int idr;
 if(!output||hevc_access_unit_info(data,size,&idr))return -1;
 const unsigned char *p=data,*nal;size_t left=size,n,total=0;
 while(left){
  if(next_nal(&p,&left,&nal,&n)||n>UINT32_MAX||total>capacity||capacity-total<4||n>capacity-total-4)return -1;
  total+=4+n;
 }
 p=data;left=size;unsigned char *out=output;size_t used=0;
 while(left){
  if(next_nal(&p,&left,&nal,&n))return -1;
  out[used++]=(unsigned char)(n>>24);out[used++]=(unsigned char)(n>>16);
  out[used++]=(unsigned char)(n>>8);out[used++]=(unsigned char)n;
  memcpy(out+used,nal,n);used+=n;
 }
 *written=total;return 0;
}
