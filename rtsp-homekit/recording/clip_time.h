#ifndef EUFY_CLIP_TIME_H
#define EUFY_CLIP_TIME_H
#include <stdint.h>
/* Local civil time for clip names from a POSIX TZ rule such as
 * "CET-1CEST,M3.5.0,M10.5.0/3", without the C library's time-zone code.
 * Only the Mm.w.d rule form switches daylight time; a rule that cannot be
 * read gives UTC. out is year, month, day, hour, minute, second. */
/* Seconds from 1970 fit 32 unsigned bits until 2106, which keeps this off
 * the 64-bit division helpers. Days since 1970-01-01 to a civil date. */
static void civil(uint32_t days,int *y,int *m,int *d){
 days+=719468;
 uint32_t era=days/146097,doe=days-era*146097;
 uint32_t yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
 uint32_t doy=doe-(365*yoe+yoe/4-yoe/100),mp=(5*doy+2)/153;
 *d=(int)(doy-(153*mp+2)/5+1);*m=(int)(mp<10?mp+3:mp-9);*y=(int)(yoe+era*400)+(*m<=2);
}
static uint32_t days_from(int y,int m,int d){
 y-=m<=2;
 uint32_t era=(uint32_t)y/400,yoe=(uint32_t)y-era*400,doy=(uint32_t)((153*(m>2?m-3:m+9)+2)/5+d-1);
 return era*146097+yoe*365+yoe/4-yoe/100+doy-719468;
}
static int name(const char **p){
 const char *s=*p;int n=0;
 if(*s=='<'){for(s++;*s&&*s!='>';s++)n++;if(*s!='>')return 0;s++;}
 else for(;(*s>='A'&&*s<='Z')||(*s>='a'&&*s<='z');s++)n++;
 *p=s;return n>=3;
}
static int number(const char **p,int *v){
 const char *s=*p;if(*s<'0'||*s>'9')return 0;
 for(*v=0;*s>='0'&&*s<='9';s++){if(*v>9999)return 0;*v=*v*10+(*s-'0');}
 *p=s;return 1;
}
/* [+-]hh[:mm[:ss]] in seconds. */
static int offset(const char **p,int *seconds){
 const char *s=*p;int sign=1,part,total;
 if(*s=='-'){sign=-1;s++;}else if(*s=='+')s++;
 if(!number(&s,&part)||part>167)return 0;
 total=part*3600;
 for(int unit=60;unit&&*s==':';unit=unit==60?1:0){s++;if(!number(&s,&part)||part>59)return 0;total+=part*unit;}
 *seconds=sign*total;*p=s;return 1;
}
/* ,Mm.w.d[/time]: the change as seconds since 1970 on the local clock. */
static int change(const char **p,int year,uint32_t *at){
 const char *s=*p;int m,w,d,time=7200;
 if(*s++!=','||*s++!='M'||!number(&s,&m)||*s++!='.'||!number(&s,&w)||*s++!='.'||!number(&s,&d)||
    m<1||m>12||w<1||w>5||d>6)return 0;
 if(*s=='/'){s++;if(!offset(&s,&time))return 0;}
 uint32_t first=days_from(year,m,1);
 uint32_t day=((uint32_t)d+7-(first+4)%7)%7+7*(uint32_t)(w-1);
 uint32_t length=days_from(m==12?year+1:year,m==12?1:m+1,1)-first;
 while(day>=length)day-=7;
 *at=(first+day)*86400+(uint32_t)time;*p=s;return 1;
}
static void clip_time(int64_t when,const char *rule,int out[6]){
 uint32_t utc=when<0||when>0xfffffffeLL?0:(uint32_t)when;
 int standard=0,daylight=0,shift=0;
 const char *p=rule;
 if(p&&name(&p)&&offset(&p,&standard)){
  shift=-standard;
  if(name(&p)){
   daylight=standard-3600;
   if(*p&&*p!=',')if(!offset(&p,&daylight))daylight=standard-3600;
   int y,m,d;civil((utc+(uint32_t)shift)/86400,&y,&m,&d);
   uint32_t start,end;
   if(change(&p,y,&start)&&change(&p,y,&end)&&!*p){
    /* Rule times are local: the start in standard time, the end in daylight time. */
    start+=(uint32_t)standard;end+=(uint32_t)daylight;
    if(start<end?(utc>=start&&utc<end):(utc>=start||utc<end))shift=-daylight;
   }
  }
 }
 uint32_t local=utc+(uint32_t)shift,rest=local%86400;
 civil(local/86400,&out[0],&out[1],&out[2]);
 out[3]=(int)(rest/3600);out[4]=(int)(rest/60%60);out[5]=(int)(rest%60);
}
#endif
