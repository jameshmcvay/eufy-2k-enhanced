#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include "recorder_sink.h"
#include "retention.h"
#include "clip_time.h"
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <stdlib.h>
/* One cooperating writer/recovery owner per directory, across mappings and
 * processes. The descriptor stays open until destroy. flock also excludes a
 * second independent sink in this process, unlike process-owned fcntl locks.
 * This is not protection against an unrelated privileged file editor. */
static int lock_pool(struct recorder_sink *s){
 int fd=openat(s->storage.dirfd,".eufy-writer-v1.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600);
 if(fd<0)return -1;
 struct stat st,dir;
 if(fstat(fd,&st)||fstat(s->storage.dirfd,&dir)||!S_ISREG(st.st_mode)||st.st_nlink!=1||
    st.st_size||st.st_dev!=dir.st_dev||flock(fd,LOCK_EX|LOCK_NB)){
  close(fd);return -1;
 }
 s->lockfd=fd;return 0;
}
static int clock_ms(uint64_t *value){
 struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t)||t.tv_sec<0)return -1;
 *value=(uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;return 0;
}
int rs_init(struct recorder_sink *s,const char *mount,const char *device,const char *prefix,uint64_t reserve){
 if(!s)return -1;
 memset(s,0,sizeof(*s));s->storage.mountfd=s->storage.dirfd=s->file.fd=s->file.dirfd=s->lockfd=-1;s->failed=1;
 if(!prefix||!prefix[0]||strlen(prefix)>=sizeof(s->prefix))return -1;
 for(const char *p=prefix;*p;p++)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='-'||*p=='_'))return -1;
 if(sd_storage_open(&s->storage,mount,device,reserve))return -1;
 if(lock_pool(s)){sd_storage_close(&s->storage);return -1;}
 s->mountpoint=mount;s->device=device;strcpy(s->prefix,prefix);s->failed=0;return 0;
}
struct reclaim_context {struct recorder_sink *sink;uint64_t next;};
static int reclaim_space(void *opaque){
 struct reclaim_context *c=opaque;struct recorder_sink *s=c->sink;
 return sd_storage_available(&s->storage,s->mountpoint,s->device,c->next);
}
static int ensure_space(struct recorder_sink *s,uint64_t bytes){
 if(bytes>UINT64_MAX-s->storage.reserve_bytes)return -1;
 int available=sd_storage_available(&s->storage,s->mountpoint,s->device,bytes);
 if(available==1)return 0;
 if(available<0||!s->retention){s->storage_failed=1;return -1;}
 if(bytes>UINT64_MAX-16*1024*1024)return -1;
 /* Reclaim a little headroom so ordinary fragments do not rescan the card.
  * One bounded batch per attempt; inability to reclaim is a reported failure. */
 struct reclaim_context c={s,bytes+16*1024*1024};int r=-1;
 for(unsigned i=0;i<=s->older_pools&&r!=1;i++){
  unsigned removed=0,own=i==s->older_pools;
  r=retention_reclaim(own?s->storage.dirfd:s->older[i],own&&s->active?s->file.name:"",reclaim_space,&c,&removed);
  s->reclaimed+=removed;
 }
 if(r==0||(r<0&&sd_storage_available(&s->storage,s->mountpoint,s->device,bytes)<0))s->storage_failed=1;
 return r==1?0:-1;
}
int rs_init_managed(struct recorder_sink *s,const char *mount,const char *device,uint64_t reserve){
 if(!s)return -1;
 memset(s,0,sizeof(*s));s->storage.mountfd=s->storage.dirfd=s->file.fd=s->file.dirfd=s->lockfd=-1;s->failed=1;
 if(sd_storage_open_managed(&s->storage,mount,device,reserve))return -1;
 s->mountpoint=mount;s->device=device;s->retention=1;strcpy(s->prefix,"segment");
 if(retention_prepare(s->storage.dirfd)||lock_pool(s)||retention_next(s->storage.dirfd,&s->sequence)||ensure_space(s,4096)){
  if(s->lockfd>=0){close(s->lockfd);s->lockfd=-1;}sd_storage_close(&s->storage);return -1;
 }
 s->failed=0;return 0;
}
static char zone_rule[64];
void rs_time_zone(const char *path){
 const char *set=getenv("TZ");ssize_t n=-1;
 if(set&&strlen(set)<sizeof(zone_rule)){strcpy(zone_rule,set);return;}
 int fd=path?open(path,O_RDONLY|O_CLOEXEC):-1;
 if(fd>=0){n=read(fd,zone_rule,sizeof(zone_rule)-1);close(fd);}
 while(n>0&&(zone_rule[n-1]=='\n'||zone_rule[n-1]=='\r'||zone_rule[n-1]==' '))n--;
 zone_rule[n>0?n:0]=0;
}
int rs_init_folder(struct recorder_sink *s,const char *mount,const char *device,uint64_t reserve,
 const char *top,const char *leaf,int retention){
 if(!s)return -1;
 memset(s,0,sizeof(*s));s->storage.mountfd=s->storage.dirfd=s->file.fd=s->file.dirfd=s->lockfd=-1;s->failed=1;
 if(sd_storage_open_folder(&s->storage,mount,device,reserve,retention,top,leaf))return -1;
 s->mountpoint=mount;s->device=device;s->retention=!!retention;s->stamped=1;
 if(retention){
  /* Absent or unmarked is fine: retention_reclaim refuses an unmarked pool. */
  static const char *const pools[2][2]={{"eufy-mp4","rolling-v1"},{"video","continue"}};
  for(unsigned i=0;i<2;i++){
   int events=i&&leaf; /* writing video/continue: the other folder is Camera00 */
   int parent=openat(s->storage.mountfd,events?"Camera00":pools[i][0],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
   if(parent<0)continue;
   int pool=events?parent:openat(parent,pools[i][1],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
   if(!events)close(parent);
   if(pool>=0)s->older[s->older_pools++]=pool;
  }
 }
 if((retention&&retention_prepare_shared(s->storage.dirfd))||lock_pool(s)||ensure_space(s,4096)){
  rs_destroy(s);s->failed=1;return -1;
 }
 s->failed=0;return 0;
}
/* Vendor-style name from the local clock. A taken name moves on a second. */
static int open_stamped(struct recorder_sink *s){
 time_t now=time(0);if(now==(time_t)-1)return -1;
 if(s->backdate_s<600&&now>(time_t)s->backdate_s)now-=(time_t)s->backdate_s;
 if((int64_t)now<=s->last_name)now=(time_t)(s->last_name+1);
 for(unsigned tries=0;tries<600;tries++,now++){
  int t[6];char id[16];
  clip_time((int64_t)now,zone_rule,t);
  if(t[0]<1970||t[0]>9999)return -1;
  snprintf(id,sizeof(id),"%04d%02d%02d%02d%02d%02d",t[0],t[1],t[2],t[3],t[4],t[5]);
  if(!mp4_file_open(&s->file,s->storage.dirfd,id)){s->last_name=(int64_t)now;return 0;}
  if(errno!=EEXIST)return -1;
 }
 errno=EEXIST;return -1;
}
static int after_write(struct recorder_sink *s,size_t bytes){
 uint64_t now;
 if(clock_ms(&now))goto fail;
 s->bytes+=bytes;
 if(now<s->last_sync_ms||now-s->last_sync_ms>=1000){
  if(mp4_file_sync(&s->file)){s->storage_failed=1;goto fail;}
  /* A slow sync has already made preceding writes durable. Start the next
   * one-second window at completion; using its start time can make every
   * following sample sync again when storage takes longer than a second. */
  uint64_t completed;
  if(clock_ms(&completed)||completed<now)goto fail;
  s->last_sync_ms=completed;s->checkpoints++;
 }
 return 0;
fail:s->failed=1;return -1;
}
static int write_bytes(void *opaque,const void *data,size_t bytes){
 struct recorder_sink *s=opaque;
 if(s->failed||!s->active||ensure_space(s,bytes))goto fail;
 if(mp4_file_write(&s->file,data,bytes)){s->storage_failed=1;goto fail;}
 return after_write(s,bytes);
fail:s->failed=1;return -1;
}
static int write_pair(void *opaque,const void *header,size_t header_size,const void *data,size_t bytes){
 struct recorder_sink *s=opaque;
 if(s->failed||!s->active||header_size>SIZE_MAX-bytes||ensure_space(s,header_size+bytes))goto fail;
 if(mp4_file_write_pair(&s->file,header,header_size,data,bytes)){s->storage_failed=1;goto fail;}
 return after_write(s,header_size+bytes);
fail:s->failed=1;return -1;
}
static int write_at(void *opaque,uint64_t offset,const void *data,size_t bytes){
 struct recorder_sink *s=opaque;
 /* Rewrites do not extend the file and must not trigger retention. Check
  * mount identity, not free-space reserve, before touching an open card.
  * Filesystem-level write/sync failures still fail the recording. */
 if(s->failed||!s->active)return -1;
 if(sd_storage_available(&s->storage,s->mountpoint,s->device,0)<0||
    mp4_file_write_at(&s->file,offset,data,bytes)){
  s->failed=1;s->storage_failed=1;return -1;
 }
 return 0;
}
static int begin(void *opaque,struct mp4_writer *writer,const struct mp4_config *config,
 const void *hvcc,size_t size,int hevc,const uint64_t *first,unsigned preroll){
 struct recorder_sink *s=opaque;
 if(!s||s->failed||s->active||!writer||!config||s->sequence==UINT64_MAX)return -1;
 if(ensure_space(s,4096))goto fail;
 char id[65];int n=snprintf(id,sizeof(id),"%s-%016llx",s->prefix,(unsigned long long)s->sequence++);
 if(n<=0||(size_t)n>=sizeof(id))goto fail;
 if(s->stamped?open_stamped(s):mp4_file_open(&s->file,s->storage.dirfd,id)){
  if(errno==ENOSPC||errno==EIO||errno==ENODEV||errno==EROFS||errno==ESTALE)s->storage_failed=1;
  goto fail;
 }
 s->active=1;s->timed_writer=0;
 if(first&&mp4_file_track(&s->file)){s->storage_failed=1;goto fail;}
 if(clock_ms(&s->last_sync_ms))goto fail;
 int r=first?mp4_begin_timed(writer,&s->timing,config,hvcc,size,first,preroll,write_bytes,write_at,s):
             (hevc?mp4_begin_hevc(writer,config,hvcc,size,write_bytes,s):mp4_begin(writer,config,write_bytes,s));
 if(r)goto fail;
 if(first)s->timed_writer=writer;
 writer->write_pair=write_pair;
 if(mp4_file_sync(&s->file)||(!first&&fsync(s->file.dirfd))){s->storage_failed=1;goto fail;}
 /* Initial file/header and directory syncs can also stall. They establish
  * the first durability checkpoint, not an already-expired timer. */
 uint64_t completed;
 if(clock_ms(&completed)||completed<s->last_sync_ms)goto fail;
 s->last_sync_ms=completed;
 return 0;
fail:s->failed=1;s->active=0;s->timed_writer=0;mp4_file_close(&s->file);return -1;
}
int rs_open(void *opaque,struct mp4_writer *writer,const struct mp4_config *config){
 return begin(opaque,writer,config,0,0,0,0,0);
}
int rs_open_hevc(void *opaque,struct mp4_writer *writer,const struct mp4_config *config,const void *hvcc,size_t size){
 return begin(opaque,writer,config,hvcc,size,1,0,0);
}
int rs_open_timed(void *opaque,struct mp4_writer *writer,const struct mp4_config *config,
 const void *hvcc,size_t size,const uint64_t first[2],unsigned preroll){
 if(!first)return -1;
 return begin(opaque,writer,config,hvcc,size,!!hvcc,first,preroll);
}
int rs_close(void *opaque,int failed){
 struct recorder_sink *s=opaque;if(!s)return -1;
 if(failed)s->failed=1;
 if(s->active){
  unsigned incomplete=0;
  if(!s->failed&&s->timed_writer){
   int ready=mp4_timed_ready(s->timed_writer);
   if(!ready&&s->timed_writer->started[0]&&s->timed_writer->audio){
    /* A queue gap can close a newly opened clip before its first presented
     * AAC packet. Retain the unmodified, tracked file for normal recovery;
     * this is not a finished audio-bearing clip or a fatal writer error. */
    incomplete=1;
    if(s->recovery_generation<UINT64_MAX)s->recovery_generation++;
    if(sd_storage_available(&s->storage,s->mountpoint,s->device,0)<0||
       mp4_file_sync(&s->file)){s->failed=1;s->storage_failed=1;}
   }else if(ready!=1||mp4_finish_timed(s->timed_writer))s->failed=1;
  }
  if(!s->failed&&!incomplete){
   int invalid=s->timed_writer?sd_storage_available(&s->storage,s->mountpoint,s->device,0)<0:
                               sd_storage_check(&s->storage,s->mountpoint,s->device,0);
   if(invalid||(s->timed_writer?mp4_file_finish_tracked(&s->file):mp4_file_finish(&s->file))){s->failed=1;s->storage_failed=1;}
  }
  mp4_file_close(&s->file);s->active=0;s->timed_writer=0;
 }
 return s->failed?-1:0;
}
void rs_destroy(struct recorder_sink *s){if(s){rs_close(s,s->failed);sd_storage_close(&s->storage);if(s->lockfd>=0){close(s->lockfd);s->lockfd=-1;}while(s->older_pools)close(s->older[--s->older_pools]);}}
