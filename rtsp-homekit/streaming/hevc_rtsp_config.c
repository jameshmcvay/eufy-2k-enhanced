#include "hevc_rtsp_config.h"
#include "../recording/hevc_config.h"
#include "../recording/recording_memory.h"
#include <stdint.h>
static size_t prefix(const unsigned char *p,size_t n){
 if(n>=3&&!p[0]&&!p[1]){if(p[2]==1)return 3;if(n>=4&&!p[2]&&p[3]==1)return 4;}
 return 0;
}
static unsigned le32(const unsigned char *p){return (unsigned)p[0]|((unsigned)p[1]<<8)|((unsigned)p[2]<<16)|((unsigned)p[3]<<24);}
static void put32(unsigned char *p,unsigned n){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(n>>(8*i));}
int hevc_rtsp_parameters(void *output,size_t capacity,const void *data,size_t bytes){
 if(!output||!data||!bytes||bytes>2*1024*1024)return -1;
 const unsigned char *p=data,*sets[3]={0};size_t sizes[3]={0};
 while(bytes){
  size_t pre=prefix(p,bytes);if(!pre)return -1;p+=pre;bytes-=pre;
  size_t next=0;while(next<bytes&&!prefix(p+next,bytes-next))next++;
  size_t n=next;while(n&&p[n-1]==0)n--;
  if(n<3||(p[0]&129)||p[1]!=1)return -1;
  unsigned type=(p[0]>>1)&63;
  if(type>=32&&type<=34){
   unsigned i=type-32;
   if(sets[i]&&(sizes[i]!=n||memcmp(sets[i],p,n)))return -1;
   sets[i]=p;sizes[i]=n;
  }else if(type!=0&&type!=1&&type!=19&&type!=20&&type!=35&&type!=38&&type!=39&&type!=40)return -1;
  p+=next;bytes-=next;
 }
 if(!sets[0]||!sets[1]||!sets[2])return 0;
 size_t total=12+sizes[0]+sizes[1]+sizes[2];
 if(total>256||total>capacity)return -1;
 struct hevc_config config;
 if(hevc_config_make(&config,sets[0],sizes[0],sets[1],sizes[1],sets[2],sizes[2]))return -1;
 unsigned char packed[256];size_t at=0;
 for(unsigned i=0;i<3;i++){put32(packed+at,(unsigned)sizes[i]);at+=4;memcpy(packed+at,sets[i],sizes[i]);at+=sizes[i];}
 memcpy(output,packed,total);return (int)total;
}
static int text(char *out,size_t *used,const char *s){
 while(*s){if(*used>=255)return -1;out[(*used)++]=*s++;}return 0;
}
static int base64(char *out,size_t *used,const unsigned char *p,size_t n){
 static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
 for(size_t i=0;i<n;i+=3){
  if(*used>251)return -1;
  unsigned v=(unsigned)p[i]<<16;if(i+1<n)v|=(unsigned)p[i+1]<<8;if(i+2<n)v|=p[i+2];
  out[(*used)++]=alphabet[(v>>18)&63];out[(*used)++]=alphabet[(v>>12)&63];
  out[(*used)++]=i+1<n?alphabet[(v>>6)&63]:'=';out[(*used)++]=i+2<n?alphabet[v&63]:'=';
 }
 return 0;
}
int hevc_rtsp_sdp(char *output,size_t capacity,const void *data,size_t size){
 if(!output||!data||size>256)return -1;
 const unsigned char *p=data,*sets[3];size_t sizes[3],at=0;
 for(unsigned i=0;i<3;i++){
  if(size-at<4)return -1;
  size_t n=le32(p+at);at+=4;if(n>size-at)return -1;
  sets[i]=p+at;sizes[i]=n;at+=n;
 }
 if(at!=size)return -1;
 struct hevc_config config;
 if(hevc_config_make(&config,sets[0],sizes[0],sets[1],sizes[1],sets[2],sizes[2]))return -1;
 char sdp[256];size_t used=0;
 if(text(sdp,&used,"m=video 0 RTP/AVP 96\r\na=rtpmap:96 H265/90000\r\na=fmtp:96 sprop-vps=")||
    base64(sdp,&used,sets[0],sizes[0])||text(sdp,&used,";sprop-sps=")||
    base64(sdp,&used,sets[1],sizes[1])||text(sdp,&used,";sprop-pps=")||
    base64(sdp,&used,sets[2],sizes[2])||text(sdp,&used,"\r\n")||used>=capacity)return -1;
 sdp[used]=0;memcpy(output,sdp,used+1);return (int)used;
}
