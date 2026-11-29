/* Local ONVIF integration: discovery/media reads and pull events only.
 * Included in the GPL-3.0 upstream CGI; no new camera-control methods.
 */
#include <stdint.h>
#include <sys/file.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include <ctype.h>
static int eufy_method_allowed(const char *service,const char *method){
    if(!strcmp(service,"device_service"))
        return !strcmp(method,"GetSystemDateAndTime")||!strcmp(method,"GetDeviceInformation")||
            !strcmp(method,"GetCapabilities")||!strcmp(method,"GetServices")||
            !strcmp(method,"GetServiceCapabilities")||!strcmp(method,"GetScopes");
    if(!strcmp(service,"media_service"))
        return !strcmp(method,"GetProfiles")||!strcmp(method,"GetProfile")||!strcmp(method,"GetStreamUri")||
            !strcmp(method,"GetVideoSources")||!strcmp(method,"GetAudioSources")||
            !strcmp(method,"GetVideoSourceConfigurations")||!strcmp(method,"GetAudioSourceConfigurations")||
            !strcmp(method,"GetVideoEncoderConfigurations")||!strcmp(method,"GetAudioEncoderConfigurations")||
            !strcmp(method,"GetVideoEncoderConfigurationOptions")||!strcmp(method,"GetAudioEncoderConfigurationOptions")||
            !strcmp(method,"GetServiceCapabilities");
    if(!strcmp(service,"media2_service"))
        return !strcmp(method,"GetProfiles")||!strcmp(method,"GetStreamUri")||
            !strcmp(method,"GetVideoSourceConfigurations")||!strcmp(method,"GetAudioSourceConfigurations")||
            !strcmp(method,"GetVideoEncoderConfigurations")||!strcmp(method,"GetAudioEncoderConfigurations")||
            !strcmp(method,"GetVideoEncoderConfigurationOptions")||!strcmp(method,"GetAudioEncoderConfigurationOptions")||
            !strcmp(method,"GetServiceCapabilities");
    if(!strcmp(service,"events_service"))
        return !strcmp(method,"GetEventProperties")||!strcmp(method,"GetServiceCapabilities")||
            !strcmp(method,"CreatePullPointSubscription")||!strcmp(method,"PullMessages")||
            !strcmp(method,"Renew")||!strcmp(method,"Unsubscribe")||!strcmp(method,"SetSynchronizationPoint");
    return 0;
}
/* Called only AFTER password digest validation. Auth directory is private RAM.
 * Use a locked fixed-size cache across CGI processes; bound storage and expiry.
 */
static int eufy_nonce_fresh(const char *created,const char *nonce){
    if(!created||!nonce||strlen(nonce)<24||strlen(nonce)>88)return 0;
    struct tm tm={0};char *end=strptime(created,"%Y-%m-%dT%H:%M:%S",&tm);
    if(!end)return 0;
    if(*end=='.'){end++;int n=0;while(isdigit((unsigned char)*end)){end++;if(++n>9)return 0;}if(!n)return 0;}
    if(strcmp(end,"Z"))return 0;
    time_t now=time(NULL),stamp=timegm(&tm);
    if(stamp<0||difftime(now,stamp)>300||difftime(stamp,now)>300)return 0;
    const char *path=getenv("EUFY_ONVIF_RUNTIME");if(!path)return 0;
    int fd=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);struct stat st;
    if(fd<0)return 0;
    if(fstat(fd,&st)||st.st_uid!=geteuid()||(st.st_mode&077)){close(fd);return 0;}
    /* A fixed 64 KiB cache avoids one filesystem inode per authenticated request. */
    int cache=openat(fd,"nonce-cache",O_RDWR|O_CREAT|O_NOFOLLOW,0600);close(fd);
    if(cache<0)return 0;
    if(fstat(cache,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||(st.st_mode&077)){close(cache);return 0;}
    if(flock(cache,LOCK_EX|LOCK_NB)){close(cache);return 0;}
    struct entry { int64_t expires; unsigned char digest[20]; unsigned char pad[4]; };
    const size_t bytes=2048*sizeof(struct entry);
    if((st.st_size!=0 && st.st_size!=(off_t)bytes)||ftruncate(cache,bytes)){close(cache);return 0;}
    struct entry *entries=calloc(2048,sizeof(*entries));
    if(!entries){close(cache);return 0;}
    if(pread(cache,entries,bytes,0)!=(ssize_t)bytes){free(entries);close(cache);return 0;}
    unsigned char digest[20];hashSHA1((char*)nonce,strlen(nonce),(char*)digest,20);
    int slot=-1;
    for(int i=0;i<2048;i++){
        if(entries[i].expires<now){if(slot<0)slot=i;}
        else if(!memcmp(entries[i].digest,digest,20)){free(entries);close(cache);return 0;}
    }
    if(slot<0){free(entries);close(cache);return 0;}
    entries[slot].expires=(int64_t)now+600;memcpy(entries[slot].digest,digest,20);
    int ok=pwrite(cache,&entries[slot],sizeof(*entries),(off_t)slot*sizeof(*entries))==sizeof(*entries);
    free(entries);close(cache);return ok;
}
