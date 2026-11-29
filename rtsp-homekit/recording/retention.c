#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include "retention.h"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
static const char marker[]=".eufy-retention-v1";
static const char magic[]="eufy-plain-mp4-retention-v1\n";
static int marked(int dir){
 int fd=openat(dir,marker,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return -1;
 struct stat st;char b[sizeof(magic)];
 int ok=!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_nlink==1;
 ssize_t n=ok?read(fd,b,sizeof(b)):-1;
 close(fd);return n==(ssize_t)sizeof(magic)-1&&!memcmp(b,magic,sizeof(magic)-1)?0:-1;
}
static DIR *scan(int fd){
 int copy=openat(fd,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
 if(copy<0)return 0;
 DIR *d=fdopendir(copy);if(!d)close(copy);return d;
}
static int prepare(int fd,int shared){
 struct stat st;if(fstat(fd,&st)||!S_ISDIR(st.st_mode))return -1;
 if(!fstatat(fd,marker,&st,AT_SYMLINK_NOFOLLOW))return marked(fd);
 if(errno!=ENOENT)return -1;
 if(!shared){
  DIR *d=scan(fd);if(!d)return -1;int empty=1;struct dirent *e;
  errno=0;while((e=readdir(d)))if(strcmp(e->d_name,".")&&strcmp(e->d_name,"..")){empty=0;break;}
  int bad=errno;closedir(d);if(!empty||bad)return -1;
 }
 int out=openat(fd,marker,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(out<0)return -1;
 size_t at=0;while(at<sizeof(magic)-1){ssize_t n=write(out,magic+at,sizeof(magic)-1-at);if(n<0&&errno==EINTR)continue;if(n<=0)break;at+=(size_t)n;}
 int ok=at==sizeof(magic)-1&&!fsync(out);if(close(out))ok=0;
 return ok&&!fsync(fd)?0:-1;
}
int retention_prepare(int fd){return prepare(fd,0);}
int retention_prepare_shared(int fd){return prepare(fd,1);}
/* YYYYMMDDHHMMSS.mp4: the only other name retention may delete. */
static int stamped(const char *name){
 if(strlen(name)!=18||strcmp(name+14,".mp4"))return 0;
 for(unsigned i=0;i<14;i++)if(name[i]<'0'||name[i]>'9')return 0;
 return 1;
}
static int number(const char *name,uint64_t *value){
 if(strlen(name)!=28||memcmp(name,"segment-",8)||strcmp(name+24,".mp4"))return 0;
 uint64_t v=0;for(unsigned i=8;i<24;i++){
  unsigned c=(unsigned char)name[i],n;
  if(c>='0'&&c<='9')n=c-'0';else if(c>='a'&&c<='f')n=c-'a'+10;else return 0;
  v=(v<<4)|n;
 }
 if(!v)return 0;
 *value=v;return 1;
}
int retention_next(int fd,uint64_t *sequence){
 if(!sequence||marked(fd))return -1;
 DIR *d=scan(fd);if(!d)return -1;
 uint64_t highest=0;struct dirent *e;errno=0;
 while((e=readdir(d))){
  const char *name=e->d_name;if(!strncmp(name,".unfinished-",12))name+=12;
  else if(!strncmp(name,".recover-v1-",12))name+=12;
  uint64_t v;if(number(name,&v)&&v>highest)highest=v;
 }
 int bad=errno;closedir(d);if(bad||highest==UINT64_MAX)return -1;
 *sequence=highest+1;return 0;
}
struct candidate {char name[29];ino_t ino;dev_t dev;};
static int unfinished(int fd,const char *name){
 char marker[48];int n=snprintf(marker,sizeof(marker),".unfinished-%s",name);
 if(n<0||(size_t)n>=sizeof(marker))return -1;
 struct stat st;if(!fstatat(fd,marker,&st,AT_SYMLINK_NOFOLLOW))return 1;
 return errno==ENOENT?0:-1;
}
/* A successfully published recovery keeps its original in this reserved job.
 * Remove the backup BEFORE the ordinary clip, so interrupted cleanup always
 * leaves the playable primary. Unfinished markers already exclude candidates.
 * Empty jobs are valid after interrupted backup deletion. Never adopt extra
 * entries, staging copies, links or another device. Caller holds pool lock. */
static int recovery_cleanup(int pool,const char *name,dev_t device,ino_t inode,int (*space)(void *),void *ctx){
 char jobname[48];int n=snprintf(jobname,sizeof(jobname),".recover-v1-%s",name);
 if(n<0||(size_t)n>=sizeof(jobname))return -1;
 int job=openat(pool,jobname,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
 if(job<0)return errno==ENOENT?0:-1;
 struct stat st;int result=-1;
 if(fstat(job,&st)||st.st_dev!=device)goto out;
 DIR *d=scan(job);if(!d)goto out;
 int bad=0,has_original=0;struct dirent *e;
 for(;;){errno=0;e=readdir(d);if(!e){bad=errno;break;}
  if(!strcmp(e->d_name,"original.mp4"))has_original=1;
  else if(strcmp(e->d_name,".")&&strcmp(e->d_name,"..")){bad=1;break;}
 }
 closedir(d);if(bad)goto out;
 int available=space(ctx);if(available){result=available==1?1:-1;goto out;}
 int pending=unfinished(pool,name);if(pending){result=pending>0?2:-1;goto out;}
 if(fstatat(pool,name,&st,AT_SYMLINK_NOFOLLOW)||!S_ISREG(st.st_mode)||st.st_nlink!=1||
    st.st_dev!=device||st.st_ino!=inode)goto out;
 if(has_original){
  if(fstatat(job,"original.mp4",&st,AT_SYMLINK_NOFOLLOW)||!S_ISREG(st.st_mode)||
     st.st_nlink!=1||st.st_dev!=device||unlinkat(job,"original.mp4",0))goto out;
 }
 if(fsync(job)||unlinkat(pool,jobname,AT_REMOVEDIR)||fsync(pool))goto out;
 result=3;
out:close(job);return result;
}
static int compare(const void*a,const void*b){return strcmp(((const struct candidate*)a)->name,((const struct candidate*)b)->name);}
/* Select by name before touching inodes. Stat-ing an entire large pool can
 * evict live camera pages even though the candidate array itself is bounded.
 * Unsafe entries do not consume the deletion budget: advance through another
 * name window until we have the oldest 32 eligible files or reach the end. */
static int candidates(int fd,const char *active,dev_t device,struct candidate items[32],unsigned *count){
 char after[29]="";*count=0;
 while(*count<32){
  DIR *d=scan(fd);if(!d)return -1;
  struct candidate names[32];unsigned used=0;struct dirent *e;int bad=0;
  for(;;){errno=0;e=readdir(d);if(!e){bad=errno;break;}
   uint64_t seq;
   if((!number(e->d_name,&seq)&&!stamped(e->d_name))||!strcmp(e->d_name,active)||strcmp(e->d_name,after)<=0)continue;
   unsigned slot=used;
   if(used==32){slot=31;if(strcmp(e->d_name,names[slot].name)>=0)continue;}else used++;
   strcpy(names[slot].name,e->d_name);qsort(names,used,sizeof(names[0]),compare);
  }
  closedir(d);if(bad)return -1;
  if(!used)break;
  for(unsigned i=0;i<used&&*count<32;i++){
   struct stat st;
   if(fstatat(fd,names[i].name,&st,AT_SYMLINK_NOFOLLOW)){if(errno==ENOENT)continue;return -1;}
   if(!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_dev!=device)continue;
   int pending=unfinished(fd,names[i].name);if(pending<0)return -1;if(pending)continue;
   struct candidate *out=&items[(*count)++];
   strcpy(out->name,names[i].name);out->ino=st.st_ino;out->dev=st.st_dev;
  }
  strcpy(after,names[used-1].name);
  if(used<32)break;
 }
 return 0;
}
int retention_reclaim(int fd,const char *active,int (*space)(void *),void *ctx,unsigned *removed){
 if(!removed||!space||!active||marked(fd))return -1;
 *removed=0;
 int available=space(ctx);if(available)return available==1?1:-1;
 struct stat dir;if(fstat(fd,&dir)||!S_ISDIR(dir.st_mode))return -1;
 struct candidate items[32];unsigned count=0;
 if(candidates(fd,active,dir.st_dev,items,&count))return -1;
 for(unsigned i=0;i<count;i++){
  available=space(ctx);if(available){if(*removed&&fsync(fd))return -1;return available==1?1:-1;}
  if(marked(fd))return -1;
  struct stat st;if(fstatat(fd,items[i].name,&st,AT_SYMLINK_NOFOLLOW)){if(errno==ENOENT)continue;return -1;}
  if(!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_dev!=items[i].dev||st.st_ino!=items[i].ino)return -1;
  int pending=unfinished(fd,items[i].name);if(pending<0)return -1;if(pending)continue;
  int cleanup=recovery_cleanup(fd,items[i].name,dir.st_dev,items[i].ino,space,ctx);
  if(cleanup==2)continue;
  if(cleanup==3){
   if(fstatat(fd,items[i].name,&st,AT_SYMLINK_NOFOLLOW)||!S_ISREG(st.st_mode)||st.st_nlink!=1||
      st.st_dev!=items[i].dev||st.st_ino!=items[i].ino)return -1;
   pending=unfinished(fd,items[i].name);if(pending<0)return -1;if(pending)continue;
  }else if(cleanup){if(*removed&&fsync(fd))return -1;return cleanup;}
  if(unlinkat(fd,items[i].name,0))return -1;
  (*removed)++;
 }
 if(*removed&&fsync(fd))return -1;
 available=space(ctx);return available==1?1:available==0?0:-1;
}
