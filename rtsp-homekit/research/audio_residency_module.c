/* Private pre-main candidate. Caller verifies installed components and aborts
 * startup on any error. This file has no constructor and changes no code. */
#include "audio_residency_selection.h"
extern int readlink(const char *,char *,unsigned);
extern void *fopen(const char *,const char *);
extern char *fgets(char *,int,void *);
extern int fclose(void *),sscanf(const char *,const char *,...);
extern int mlock(const void *,unsigned),munlock(const void *,unsigned);
extern int mincore(void *,unsigned,unsigned char *);
_Static_assert(sizeof(uintptr_t)==4,"native MIPS32 mapping addresses required");
static struct ar_selection selection;
struct audio_residency_status {uint32_t version,attempted,requested_bytes,locked_bytes,regions;int32_t result;};
const struct audio_residency_status *eufy_audio_residency_status(void);
static struct audio_residency_status status={1,0,0,0,0,-1};
const struct audio_residency_status *eufy_audio_residency_status(void){return &status;}
int eufy_audio_residency_install(void){
 if(status.attempted)return -1;status.attempted=1;
 char executable[128];int n=readlink("/proc/self/exe",executable,sizeof(executable)-1);
 if(n<=0||n>=(int)sizeof(executable)-1)return status.result=-1;
 executable[n]=0;if(strcmp(executable,AR_NATIVE))return status.result=-1;
 void *file=fopen("/proc/self/maps","r");if(!file)return status.result=-1;
 char line[512],path[256],permissions[5];unsigned begin,end,offset;int result=0;
 while(fgets(line,sizeof(line),file)){
  path[0]=0;
  if(sscanf(line,"%x-%x %4s %x %*s %*s %255s",&begin,&end,permissions,&offset,path)!=5)continue;
  if(ar_select(&selection,begin,end,permissions,path)<0){result=-1;break;}
 }
 fclose(file);
 if(result||!ar_selection_valid(&selection))return status.result=-1;
 status.requested_bytes=selection.plan.bytes;status.regions=selection.plan.count;
 const struct ar_ops ops={mlock,munlock,mincore};result=ar_pin(&selection.plan,&ops);
 if(!result)status.locked_bytes=selection.plan.bytes;
 return status.result=result;
}
