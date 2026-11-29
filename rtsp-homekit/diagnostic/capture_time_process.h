/* Process readback adapter. Requires an exact immutable module and native file.
 * A startup caller must additionally hold the child at the guarded main stop.
 */
#ifndef EUFY_CAPTURE_TIME_PROCESS_H
#define EUFY_CAPTURE_TIME_PROCESS_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#else
#include <sys/mount.h>
#endif
#include "capture_time_verify.h"
#ifndef CAPTURE_MODULE_PATH
#define CAPTURE_MODULE_PATH "/system/streaming-v1/capture-time-v2.so"
#endif
struct capture_file_id {unsigned major,minor;unsigned long long inode;};
struct capture_map {
    uint32_t start,end,offset;char permissions[5],path[256];struct capture_file_id id;
};
/* The combined recorder/audio process grows past 256 mappings after main
 * (325 observed). Keep a bounded snapshot while allowing normal runtime growth. */
#define CAPTURE_MAX_MAPS 512
struct capture_process {
    struct capture_map maps[CAPTURE_MAX_MAPS];unsigned count;uint32_t base;int fd;
    struct capture_file_id native_id,module_id;
};
static int capture_same_file(struct capture_file_id a,struct capture_file_id b) {
    return a.inode&&a.inode==b.inode&&a.major==b.major&&a.minor==b.minor;
}
static int capture_parse_maps(FILE *f,struct capture_process *p) {
    char line[1024];unsigned bases=0;p->count=0;p->base=0;
    while(fgets(line,sizeof(line),f)) {
        struct capture_map m={0};unsigned long long offset;int consumed=0;
        if(!strchr(line,'\n') || p->count==CAPTURE_MAX_MAPS ||
           sscanf(line,"%x-%x %4s %llx %x:%x %llu %n",&m.start,&m.end,m.permissions,
                  &offset,&m.id.major,&m.id.minor,&m.id.inode,&consumed)!=7 || !consumed ||
           m.start>=m.end || offset>UINT32_MAX || (m.start&4095) || (m.end&4095) || (offset&4095) ||
           (p->count&&p->maps[p->count-1].end>m.start))return -1;
        if(strlen(m.permissions)!=4 || (m.permissions[0]!='r'&&m.permissions[0]!='-') ||
           (m.permissions[1]!='w'&&m.permissions[1]!='-') || (m.permissions[2]!='x'&&m.permissions[2]!='-') ||
           (m.permissions[3]!='p'&&m.permissions[3]!='s'))return -1;
        size_t length=strcspn(line+consumed,"\n");
        if(length>=sizeof(m.path))return -1;
        memcpy(m.path,line+consumed,length);m.path[length]=0;m.offset=(uint32_t)offset;
        if(!strcmp(m.path,CAPTURE_MODULE_PATH)) {
            if(!capture_same_file(m.id,p->module_id))return -1;
            if(!m.offset) {
                if(strcmp(m.permissions,"r--p"))return -1;
                p->base=m.start;bases++;
            }
        }
        p->maps[p->count++]=m;
    }
    return ferror(f)||bases!=1||!p->base?-1:0;
}
static int capture_process_mapped(void *context,uint32_t at,uint32_t size,enum capture_mapping_kind kind) {
    const struct capture_process *p=context;
    const struct capture_map *m=NULL;
    for(unsigned i=0;i<p->count;i++)if(p->maps[i].start<=at&&(uint64_t)at+size<=p->maps[i].end) {
        m=&p->maps[i];break;
    }
    if(!m||!size)return 0;
    if(kind==CAPTURE_NATIVE_RX)
        return !strcmp(m->permissions,"r-xp")&&!strcmp(m->path,TARGET_EXE)&&
               capture_same_file(m->id,p->native_id)&&
               (uint64_t)m->offset+at-m->start==(uint64_t)at-0x400000u;
    if(strcmp(m->path,CAPTURE_MODULE_PATH)||!capture_same_file(m->id,p->module_id)||
       strcmp(m->permissions,kind==CAPTURE_MODULE_RX?"r-xp":"rw-p")||at<p->base)return 0;
    const struct {uint32_t address,file_bytes,memory_bytes,offset,flags;} loads[]={
#define CAPTURE_LOAD(a,b,c,d,e) {a,b,c,d,e},
        CAPTURE_MODULE_LOADS(CAPTURE_LOAD)
#undef CAPTURE_LOAD
    };
    uint32_t relative=at-p->base;
    for(unsigned i=0;i<sizeof(loads)/sizeof(loads[0]);i++) {
        if(relative<loads[i].address || (uint64_t)relative+size>loads[i].address+loads[i].memory_bytes ||
           loads[i].flags!=(kind==CAPTURE_MODULE_RX?5u:6u))continue;
        /* The current exported state fits the final file-backed page. Refuse
         * anonymous/renamed mappings rather than guessing their ownership. */
        return (uint64_t)m->offset+at-m->start==(uint64_t)loads[i].offset+relative-loads[i].address;
    }
    return 0;
}
static int capture_process_read(void *context,uint32_t at,uint32_t *value) {
    struct capture_process *p=context;
    return pread(p->fd,value,4,(off_t)at)==4?0:-1;
}
static int capture_file_id(const char *path,struct capture_file_id *out) {
    struct stat st;struct statvfs fs;
    /* Vendor SquashFS uses uid 1000. Its read-only filesystem, checked here,
     * is the immutability boundary; do not require a fictitious root owner. */
    if(lstat(path,&st)||!S_ISREG(st.st_mode)||(st.st_uid!=0&&st.st_uid!=1000)||
       (st.st_mode&0022)||statvfs(path,&fs))return -1;
    if(!(fs.f_flag&ST_RDONLY)) {
        /* The vendor kernel omits ST_RDONLY for its SquashFS mounts. SquashFS
         * is intrinsically read-only; accept its kernel-reported filesystem
         * type, never a path name or a missing flag on a writable filesystem. */
        struct statfs kernel_fs;
        if(statfs(path,&kernel_fs)||(unsigned long)kernel_fs.f_type!=0x73717368ul)return -1;
    }
    *out=(struct capture_file_id){major(st.st_dev),minor(st.st_dev),st.st_ino};return 0;
}
static enum capture_verify_result capture_process_verify(pid_t pid,int home,int startup,uint32_t *epoch) {
    if(identity(pid))return CAPTURE_MISMATCH;
    struct capture_process *p=calloc(1,sizeof(*p));
    if(!p)return CAPTURE_MISMATCH;
    enum capture_verify_result result=CAPTURE_MISMATCH;char path[80];FILE *f;
    if(capture_file_id(TARGET_EXE,&p->native_id)||capture_file_id(CAPTURE_MODULE_PATH,&p->module_id))goto done;
    snprintf(path,sizeof(path),"/proc/%ld/maps",(long)pid);f=fopen(path,"r");
    if(!f)goto done;
    int bad=capture_parse_maps(f,p);fclose(f);if(bad)goto done;
    if(startup) {
        snprintf(path,sizeof(path),"/proc/%ld/status",(long)pid);f=fopen(path,"r");
        if(!f)goto done;
        char line[256];unsigned threads=0;
        while(fgets(line,sizeof(line),f))if(sscanf(line,"Threads: %u",&threads)==1)break;
        fclose(f);if(threads!=1)goto done;
    }
    snprintf(path,sizeof(path),"/proc/%ld/mem",(long)pid);p->fd=open(path,O_RDONLY);
    if(p->fd<0)goto done;
    struct capture_verify_ops ops={capture_process_read,capture_process_mapped,p};
    result=capture_verify(&ops,p->base,home,startup,epoch);close(p->fd);
    if(identity(pid))result=CAPTURE_MISMATCH;
done:
    free(p);return result;
}
#endif
