/* Bounded, allocation-free reader for the native NAS credential section.
 * No secrets on argv, in environment variables, or in diagnostic output. */
#ifndef RTSP_STARTUP_AUTH_CONFIG_H
#define RTSP_STARTUP_AUTH_CONFIG_H
#include <stddef.h>
#if defined(__mips__)
extern size_t strlen(const char *);
extern int strcmp(const char *,const char *);
extern void *memchr(const void *,int,size_t);
extern char *strchr(const char *,int);
extern void *memcpy(void *,const void *,size_t);
#else
#include <string.h>
#endif
struct rtsp_startup_auth { int enabled, mode; char user[32], password[32]; };
static char *rtsp_trim(char *s) {
    while (*s==' '||*s=='\t'||*s=='\r')s++;
    size_t n=strlen(s);
    while(n&&(s[n-1]==' '||s[n-1]=='\t'||s[n-1]=='\r'))s[--n]=0;
    return s;
}
/* The caller owns a bounded, NUL-terminated buffer. Reject embedded NULs,
 * ambiguous duplicate sections/keys and overlong values rather than guessing. */
static int rtsp_startup_parse(char *text,size_t size,struct rtsp_startup_auth *out) {
    if(!text||!out||!size||size>65536||memchr(text,0,size))return -1;
    struct rtsp_startup_auth c={0};unsigned seen=0;int inside=0,section_seen=0;
    char *cursor=text,*end=text+size;
    while(cursor<end){
        char *next=memchr(cursor,'\n',(size_t)(end-cursor));
        if(next)*next++=0;else next=end;
        char *line=rtsp_trim(cursor);cursor=next;
        if(!*line||*line==';'||*line=='#')continue;
        if(*line=='['){
            size_t n=strlen(line);if(n<3||line[n-1]!=']')return -1;
            inside=!strcmp(line,"[recordinfo]");
            if(inside&&section_seen++)return -1;
            continue;
        }
        if(!inside)continue;
        char *eq=strchr(line,'=');if(!eq)return -1;*eq++=0;
        char *key=rtsp_trim(line),*value=rtsp_trim(eq);unsigned bit=0;
        if(!strcmp(key,"nas_enable"))bit=1;
        else if(!strcmp(key,"nas_auth_mode"))bit=2;
        else if(!strcmp(key,"nas_auth_user"))bit=4;
        else if(!strcmp(key,"nas_auth_passwd"))bit=8;
        if(!bit)continue;
        if(seen&bit)return -1;
        seen|=bit;
        size_t n=strlen(value);
        if(bit<=2){
            if(n!=1||value[0]<'0'||value[0]>(bit==1?'1':'2'))return -1;
            if(bit==1)c.enabled=value[0]-'0';else c.mode=value[0]-'0';
        }else{
            if(n>31)return -1;
            for(size_t i=0;i<n;i++)if((unsigned char)value[i]<33||(unsigned char)value[i]>126)return -1;
            memcpy(bit==4?c.user:c.password,value,n+1);
        }
    }
    if((seen&3)!=3||(c.mode&&((seen&12)!=12||!c.user[0]||!c.password[0])))return -1;
    *out=c;return 0;
}
#endif
