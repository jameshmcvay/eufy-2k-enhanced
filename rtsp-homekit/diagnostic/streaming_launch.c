#ifndef HOMEKIT_TRACE_PRELOAD
#define HOMEKIT_TRACE_PRELOAD ""
#endif
#ifndef HOMEKIT_NATIVE_MODE
#define HOMEKIT_NATIVE_MODE "hevc-v1"
#endif
#ifndef HOMEKIT_NATIVE_COMMAND
#define HOMEKIT_NATIVE_COMMAND "launch-homekit-hevc"
#endif
/* Patch the stock executable at its kernel exec-stop, before any user code.
 * Optional timing builds also gate main after loader constructors have run.
 * No firmware write, injected call, register change or running-thread patch.
 * Only a proven pre-main rejection permits caller fallback; unknown exit does not.
 */
#define _GNU_SOURCE
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#ifdef CAPTURE_TIMING
#include <sys/prctl.h>
#endif

#ifndef LAUNCH_HOST_TEST
_Static_assert(sizeof(long) == 4, "MIPS o32 only");
#endif
#ifndef TARGET_EXE
#define TARGET_EXE "/system/bin/home_security"
#endif
#ifndef PROFILE_HEADER
#define PROFILE_HEADER "streaming_profile.h"
#endif
#ifdef MULTI_PROFILE_HEADER
#include MULTI_PROFILE_HEADER
static const struct patch_word *profile_words=detail_words;
#define NWORDS PROFILE_WORD_COUNT
#else
#include PROFILE_HEADER
#define NWORDS (sizeof(profile_words)/sizeof(profile_words[0]))
#endif
#ifdef UPDATE_GUARD_HEADER
#include UPDATE_GUARD_HEADER
#endif
#ifdef HAP_REFRESH_HEADER
#include HAP_REFRESH_HEADER
#else
#define HAP_REFRESH_NWORDS 0
#endif
#ifdef PAIRING_HEADER
#include PAIRING_HEADER
#else
#define PAIRING_NWORDS 0
#endif
#ifndef PTRACE_O_EXITKILL
#define PTRACE_O_EXITKILL 0x00100000
#endif
static volatile sig_atomic_t interrupted;
static void caught(int sig) { interrupted = sig; }
static double now(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1;
    return t.tv_sec + t.tv_nsec/1e9;
}
static int identity(pid_t pid) {
    char path[80], exe[256];
    snprintf(path, sizeof(path), "/proc/%ld/exe", (long)pid);
    ssize_t n = readlink(path, exe, sizeof(exe)-1);
    if (n < 0) return -1;
    exe[n] = 0;
    return strcmp(exe, TARGET_EXE) ? -1 : 0;
}
static int peek(pid_t pid, uint32_t addr, uint32_t *value) {
    errno = 0;
    long v = ptrace(PTRACE_PEEKTEXT, pid, (void *)(uintptr_t)addr, 0);
    if (errno) return -1;
    *value = (uint32_t)v;
    return 0;
}
#ifdef CAPTURE_TIMING
#include "capture_time_process.h"
#ifndef CAPTURE_RUNTIME
#define CAPTURE_RUNTIME "/tmp/eufy-streaming"
#endif
/* An existing marker forbids any automatic second native initialization. The
 * marker is created while main is still stopped, before PTRACE_DETACH. */
static int capture_runtime(void) {
    int fd=open(CAPTURE_RUNTIME,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    if(fd<0)return -1;
    struct stat st;
    if(fstat(fd,&st)||st.st_uid!=0||(st.st_mode&0077)) {close(fd);return -1;}
    if(!fstatat(fd,"capture-main-started",&st,AT_SYMLINK_NOFOLLOW)||errno!=ENOENT) {close(fd);return -1;}
    return fd;
}
static int capture_start_marker(int directory,pid_t pid,int home) {
    int fd=openat(directory,"capture-main-started",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0)return -1;
    char value[96];int n=snprintf(value,sizeof(value),"%ld %s\n",(long)pid,home?"video-v2":"rtsp-v2");
    int bad=write(fd,value,(size_t)n)!=n||fsync(fd);if(close(fd))bad=1;
    return bad?-1:0;
}
/* Bounded numeric evidence only. The boot wrapper may preserve this with its
 * existing failure receipt; never copy native logs, arguments or media. */
static void capture_failure(int directory,unsigned stage,double elapsed,
                            int timed_out,int signal_number,int saved_errno) {
    if(directory<0)return;
    int fd=openat(directory,"capture-launch-failure",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0)return;
    if(elapsed<0)elapsed=0;
    if(elapsed>3600000)elapsed=3600000;
    char value[256];
    int n=snprintf(value,sizeof(value),
        "launch_failure_stage=%u\nlaunch_failure_elapsed_ms=%lu\nlaunch_failure_deadline=%d\nlaunch_failure_signal=%d\nlaunch_failure_errno_snapshot=%d\n",
        stage,(unsigned long)elapsed,timed_out,signal_number,saved_errno<0?0:saved_errno);
    if(n>0&&(size_t)n<sizeof(value))(void)write(fd,value,(size_t)n);
    close(fd);
}
/* Optional one-boot startup observation. Only the parent writes two-byte RAM
 * stages; the independent boot observer owns durable storage. A failed receipt
 * must not change launch, deadline, errno or supervision semantics. */
static void capture_phase(int directory,unsigned stage) {
    int saved=errno;
    struct stat st;
    if(directory>=0 && stage>=1 && stage<=8 &&
       !fstatat(directory,"capture-phase-enabled",&st,AT_SYMLINK_NOFOLLOW) &&
       S_ISREG(st.st_mode) && st.st_uid==0 && !(st.st_mode&0077)) {
        int fd=openat(directory,"capture-phase",O_WRONLY|O_CREAT|O_NOFOLLOW|O_NONBLOCK,0600);
        if(fd>=0) {
            if(!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_uid==0 && !(st.st_mode&0077)) {
                char value[2]={(char)('0'+stage),'\n'};
                if(!ftruncate(fd,0))(void)write(fd,value,sizeof(value));
            }
            close(fd);
        }
    }
    errno=saved;
}
/* A supervised native exit is different from refusing its initial launch.
 * Retain only wait-status scalars; failure to write never changes supervision. */
static void capture_main_exit(int directory,double elapsed,int status) {
    if(directory<0||(!WIFEXITED(status)&&!WIFSIGNALED(status)))return;
    int fd=openat(directory,"capture-main-exit",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0)return;
    if(!(elapsed>=0))elapsed=0;
    if(elapsed>4294967295.0)elapsed=4294967295.0;
    unsigned kind=WIFEXITED(status)?1:2;
    unsigned value=WIFEXITED(status)?(unsigned)WEXITSTATUS(status):(unsigned)WTERMSIG(status);
    char receipt[192];
    int n=snprintf(receipt,sizeof(receipt),
        "main_exit_elapsed_ms=%lu\nmain_exit_kind=%u\nmain_exit_status=%u\n",
        (unsigned long)elapsed,kind,value);
    if(n>0&&(size_t)n<sizeof(receipt))(void)write(fd,receipt,(size_t)n);
    close(fd);
}
/* A constructor may exit before the main breakpoint. Record only a terminal
 * status actually returned by waitpid, never our subsequent cleanup signal. */
static void capture_pre_main_exit(int directory,double elapsed,int status) {
    if(directory<0||(!WIFEXITED(status)&&!WIFSIGNALED(status)))return;
    int fd=openat(directory,"capture-pre-main-exit",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0)return;
    if(!(elapsed>=0))elapsed=0;
    if(elapsed>4294967295.0)elapsed=4294967295.0;
    char receipt[192];
    int n=snprintf(receipt,sizeof(receipt),
        "pre_main_exit_elapsed_ms=%lu\npre_main_exit_kind=%u\npre_main_exit_status=%u\n",
        (unsigned long)elapsed,WIFEXITED(status)?1u:2u,
        WIFEXITED(status)?(unsigned)WEXITSTATUS(status):(unsigned)WTERMSIG(status));
    if(n>0&&(size_t)n<sizeof(receipt))(void)write(fd,receipt,(size_t)n);
    close(fd);
}
#endif
#ifdef JPEG_NATIVE_HEADER
#include JPEG_NATIVE_HEADER
#else
#define JPEG_NATIVE_NWORDS 0u
#endif
static int inspect(pid_t pid) {
    if (identity(pid)) return 2;
    char path[80];
    snprintf(path, sizeof(path), "/proc/%ld/mem", (long)pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 3;
    int stock = 1, patched = 1;
    for (unsigned i=0; i<NWORDS; i++) {
        uint32_t value;
        if (pread(fd, &value, 4, profile_words[i].address) != 4) { close(fd); return 3; }
        stock &= value == profile_words[i].before;
        patched &= value == profile_words[i].after;
        if (value != profile_words[i].after)
            fprintf(stderr, "profile difference at %08x: %08x\n", profile_words[i].address, value);
    }
    int updater_stock=1, updater_blocked=0, hap_refresh=0;
#ifdef HAP_REFRESH_HEADER
    hap_refresh=1;
    for (unsigned i=0;i<HAP_REFRESH_NWORDS;i++) {
        uint32_t value;
        if (pread(fd,&value,4,hap_refresh_words[i].address)!=4) {close(fd);return 3;}
        hap_refresh &= value==hap_refresh_words[i].after;
    }
#endif
#ifdef UPDATE_GUARD_HEADER
    updater_blocked=1;
    for (unsigned i=0; i<UPDATER_NWORDS; i++) {
        uint32_t value;
        if (pread(fd,&value,4,updater_words[i].address)!=4) {close(fd);return 3;}
        updater_stock &= value==updater_words[i].before;
        updater_blocked &= value==updater_words[i].after;
    }
#endif
#ifdef JPEG_NATIVE_HEADER
    if(!jpeg_native_matches(fd)){close(fd);return 4;}
#endif
    close(fd);
    if (identity(pid)) return 3;
    printf("{\"pid\":%ld,\"profile_words\":%u,\"stock\":%s,\"profile_matches\":%s,\"memory_written\":false,\"updater_stock\":%s,\"updater_blocked\":%s,\"homekit_refresh_hook\":%s}\n",
           (long)pid, (unsigned)NWORDS, stock ? "true":"false", patched ? "true":"false",updater_stock?"true":"false",updater_blocked?"true":"false",hap_refresh?"true":"false");
    return patched ? 0 : 4;
}
#ifdef AUDIO_STREAM_MODULE_PATH
static int audio48_requested;
#ifdef HOMEKIT_NATIVE_MODULE_PATH
static int homekit_native_requested;
#endif
#endif
/* The optional pan and tilt package is copied here at boot, after its own checks. */
#define PTZ_MODULE_PATH "/tmp/eufy-ptz/ptz-control.so"
static int ptz_preload(void) {
    struct stat st;
    if(lstat(PTZ_MODULE_PATH,&st)||!S_ISREG(st.st_mode)||st.st_uid!=0||(st.st_mode&0022))return 0;
    const char *old=getenv("LD_PRELOAD");
    char value[256];
    /* A list that does not fit is left as it was: this module is the optional one. */
    if((size_t)snprintf(value,sizeof(value),"%s:" PTZ_MODULE_PATH,old?old:"")>=sizeof(value))return 0;
    return setenv("LD_PRELOAD",old?value:PTZ_MODULE_PATH,1);
}
static int launch(int streaming,int timing) {
    struct patch_word selected[NWORDS+33+HAP_REFRESH_NWORDS+JPEG_NATIVE_NWORDS+PAIRING_NWORDS]; unsigned count=0;
    if (streaming) for (unsigned i=0;i<NWORDS;i++) selected[count++]=profile_words[i];
#ifdef JPEG_NATIVE_HEADER
    if(jpeg_native_requested){
        if(!streaming)return 3;
        for(unsigned i=0;i<JPEG_NATIVE_NWORDS;i++)selected[count++]=jpeg_native_words[i];
    }
#endif
#ifdef HAP_REFRESH_HEADER
    int refresh=hap_refresh_requested();
    if(refresh<0)return 3;
    if(refresh)for(unsigned i=0;i<HAP_REFRESH_NWORDS;i++) selected[count++]=hap_refresh_words[i];
#endif
#ifdef PAIRING_HEADER
    /* A convenience, not a policy: an unreadable setting leaves the vendor's check in place. */
    if(pairing_requested()>0)for(unsigned i=0;i<PAIRING_NWORDS;i++) selected[count++]=pairing_words[i];
#endif
#ifdef UPDATE_GUARD_HEADER
    struct stat st;
    if (!lstat(UPDATER_FLAG,&st)) {
        if (!S_ISREG(st.st_mode) || st.st_uid!=0 || (st.st_mode&0022)) return 3;
        _Static_assert(UPDATER_NWORDS<=32,"Updater patch capacity");
        for (unsigned i=0;i<UPDATER_NWORDS;i++) selected[count++]=updater_words[i];
    } else if (errno!=ENOENT) return 3;
#endif
    int directory=-1;
#ifdef CAPTURE_TIMING
    if(timing) {
        struct capture_file_id module;
        if(!streaming||capture_file_id(CAPTURE_MODULE_PATH,&module))return 3;
        if((directory=capture_runtime())<0)return 73;
        selected[count++]=(struct patch_word){CAPTURE_MAIN_ENTRY,CAPTURE_MAIN_WORD,0x0000000d};
    }
#else
    if(timing)return 2;
#endif
    signal(SIGINT, caught); signal(SIGTERM, caught); signal(SIGHUP, caught);
    interrupted=0;
    double started = now(), deadline = started+(timing?10:5);
    if (started < 0) {if(directory>=0)close(directory);return 3;}
#ifdef CAPTURE_TIMING
    pid_t parent=getpid();
#endif
    pid_t child = fork();
    if (child < 0) {if(directory>=0)close(directory);return 3;}
    if (!child) {
        if(directory>=0)close(directory);
        unsetenv("LD_PRELOAD"); unsetenv("EUFY_RTSP_LC"); unsetenv("EUFY_RTSP_PCM");
        unsetenv("EUFY_CAPTURE_TIME");unsetenv("EUFY_AUDIO48");unsetenv("EUFY_RTSP_LC48");
        unsetenv("EUFY_HOMEKIT_NATIVE");unsetenv("EUFY_HOME_SENDER");
#ifdef AUDIO_STREAM_MODULE_PATH
        if(audio48_requested){
            if(!streaming||setenv("LD_PRELOAD",AUDIO_STREAM_MODULE_PATH,1)||
               setenv("EUFY_AUDIO48","stream",1)||
               setenv("LD_LIBRARY_PATH","/tmp/eufy-codec-bench-libs:/system/lib:/lib",1))_exit(122);
        }
#ifdef HOME_SENDER_OWNED_TRIAL
#if HOME_SENDER_OWNED_TRIAL == 2
#define HOME_SENDER_EXPECTED_MODE "owned-readiness-v2"
#elif HOME_SENDER_OWNED_TRIAL == 1
#define HOME_SENDER_EXPECTED_MODE "owned-packet-v1"
#else
#error Unsupported private Home sender version
#endif
        /* Private qualification builds: constructor admission requires the
         * existing guarded timing startup, never an ungated live patch. */
        if(audio48_requested){
            if(!timing||setenv("EUFY_HOME_SENDER",HOME_SENDER_EXPECTED_MODE,1))_exit(122);
        }
#endif
#ifdef HOMEKIT_NATIVE_MODULE_PATH
        if(homekit_native_requested){
            if(!audio48_requested||timing||!streaming||
               setenv("LD_PRELOAD",HOMEKIT_TRACE_PRELOAD "/lib/libdl.so.0:" AUDIO_STREAM_MODULE_PATH ":" HOMEKIT_NATIVE_MODULE_PATH,1)||
               setenv("EUFY_HOMEKIT_NATIVE",HOMEKIT_NATIVE_MODE,1))_exit(122);
        }
#endif
#endif
#ifdef CAPTURE_TIMING
        if(timing) {
            if(prctl(PR_SET_PDEATHSIG,SIGKILL,0,0,0)||getppid()!=parent ||
               (
#ifdef AUDIO_STREAM_MODULE_PATH
                !audio48_requested&&
#endif
                setenv("LD_PRELOAD",CAPTURE_MODULE_PATH,1)) ||
               setenv("EUFY_CAPTURE_TIME",timing==2?"video-probe-v2":"rtsp-probe-v2",1))_exit(122);
        }
#endif
        if(streaming&&ptz_preload())_exit(122);
        if (ptrace(PTRACE_TRACEME, 0, 0, 0)) _exit(120);
        char *args[] = {TARGET_EXE, NULL};
        execv(TARGET_EXE, args);
        _exit(121);
    }
    int status, result = 1,reaped=0;
#ifdef CAPTURE_TIMING
    unsigned failure_stage=1; /* exec stop */
    if(timing)capture_phase(directory,1);
#endif
    for (;;) {
        pid_t r = waitpid(child, &status, WNOHANG);
        if (r == child) {reaped=WIFEXITED(status)||WIFSIGNALED(status);break;}
        if(r<0&&errno==ECHILD)reaped=1;
        if ((r < 0&&errno!=EINTR) || interrupted || now()<0 || now() > deadline) goto fail;
        usleep(1000);
    }
#ifdef CAPTURE_TIMING
    failure_stage=2; /* exec identity and options */
    if(timing)capture_phase(directory,2);
#endif
    if (!WIFSTOPPED(status) || WSTOPSIG(status) != SIGTRAP || identity(child)) goto fail;
    /* Require kernel support before any writes: tracer death must not release
     * a partially patched child. Linux >=3.8 supports EXITKILL. */
    if (ptrace(PTRACE_SETOPTIONS, child, 0, (void *)(uintptr_t)PTRACE_O_EXITKILL)) goto fail;
#ifdef CAPTURE_TIMING
    failure_stage=3; /* guarded instruction reads and writes */
    if(timing)capture_phase(directory,3);
#endif
    for (unsigned i=0; i<count; i++) {
        uint32_t value;
        if (interrupted || now()<0 || now() > deadline || peek(child, selected[i].address, &value) ||
            value != selected[i].before) goto fail;
    }
    for (unsigned i=0; i<count; i++) {
        uint32_t value;
        if (interrupted || now()<0 || now() > deadline ||
            ptrace(PTRACE_POKETEXT, child, (void *)(uintptr_t)selected[i].address,
                   (void *)(uintptr_t)selected[i].after) ||
            peek(child, selected[i].address, &value) || value != selected[i].after) goto fail;
#ifdef TEST_INTERRUPT_AFTER_WRITE
        if (i == 0) raise(SIGTERM);
#endif
    }
#ifdef CAPTURE_TIMING
    if(timing) {
        failure_stage=4; /* constructor/main stop */
        if(timing)capture_phase(directory,4);
        if(ptrace(PTRACE_CONT,child,0,0))goto fail;
        for(;;) {
            pid_t r=waitpid(child,&status,WNOHANG);
            if(r==child) {reaped=WIFEXITED(status)||WIFSIGNALED(status);break;}
            if(r<0&&errno==ECHILD)reaped=1;
            if((r<0&&errno!=EINTR)||interrupted||now()<0||now()>deadline)goto fail;
            usleep(1000);
        }
        failure_stage=5; /* constructor hook and entry verification */
        if(timing)capture_phase(directory,5);
        if(!WIFSTOPPED(status)||WSTOPSIG(status)!=SIGTRAP||identity(child))goto fail;
        /* MIPS PEEKUSER takes register index 64, not a byte offset. */
        errno=0;long pc=ptrace(PTRACE_PEEKUSER,child,(void *)64,0);
        uint32_t epoch,value;
        if(errno||(uint32_t)pc!=CAPTURE_MAIN_ENTRY ||
           capture_process_verify(child,timing==2,1,&epoch)!=CAPTURE_VERIFIED)goto fail;
        for(unsigned i=0;i<count;i++)
            if(peek(child,selected[i].address,&value)||value!=selected[i].after)goto fail;
        failure_stage=6; /* restore main instruction and record admission */
        if(timing)capture_phase(directory,6);
        if(ptrace(PTRACE_POKETEXT,child,(void *)(uintptr_t)CAPTURE_MAIN_ENTRY,
                  (void *)(uintptr_t)CAPTURE_MAIN_WORD)||
           peek(child,CAPTURE_MAIN_ENTRY,&value)||value!=CAPTURE_MAIN_WORD)goto fail;
        if(interrupted||now()<0||now()>deadline||capture_start_marker(directory,child,timing==2))goto fail;
    }
#endif
#ifdef CAPTURE_TIMING
    failure_stage=7; /* final identity/deadline and detach */
    if(timing)capture_phase(directory,7);
#endif
    if (interrupted || now()<0 || now() > deadline || identity(child)) goto fail;
    if (ptrace(PTRACE_DETACH, child, 0, 0)) goto fail;
    /* Keep the already validated directory pinned through timing supervision.
     * The child closed its copy before exec; no media descriptors are retained. */
    printf("{\"launched_pid\":%ld,\"profile_words\":%u,\"exec_pause_ms\":%.1f,\"firmware_written\":false}\n",
           (long)child, count, (now()-started)*1000);
    fflush(stdout);
#ifdef CAPTURE_TIMING
    int supervise=timing;
#ifdef HOMEKIT_NATIVE_MODULE_PATH
    supervise|=homekit_native_requested;
#endif
    if(supervise) {
        failure_stage=8; /* admitted process supervision */
        if(timing)capture_phase(directory,8);
        /* Retain exit status for native HomeKit diagnostics. Timing mode also
         * has the child-death signal installed above. No automatic respawn. */
        while(!interrupted) {
            pid_t r=waitpid(child,&status,WNOHANG);
            if(r==child) {
                if(WIFEXITED(status)||WIFSIGNALED(status)){
                    int code=WIFEXITED(status)?WEXITSTATUS(status):128+WTERMSIG(status);
                    if(timing)capture_main_exit(directory,(now()-started)*1000,status);
                    if(directory>=0){close(directory);directory=-1;}
#ifdef HOMEKIT_NATIVE_MODULE_PATH
                    if(homekit_native_requested){fprintf(stderr,"native_homekit_exit=%d\n",code);fflush(stderr);}
#endif
                    return code;
                }
                goto fail;
            }
            if(r<0&&errno==ECHILD)reaped=1;
            if(r<0&&errno!=EINTR)goto fail;
            usleep(100000);
        }
        goto fail;
    }
#endif
    if(directory>=0)close(directory);
    return 0;
fail:
#ifdef CAPTURE_TIMING
    if(timing&&directory>=0&&failure_stage<8) {
        int saved_errno=errno;
        double failed_at=now();
        if(failure_stage==5&&reaped)
            capture_pre_main_exit(directory,(failed_at-started)*1000,status);
        capture_failure(directory,failure_stage,(failed_at-started)*1000,
                        failed_at>deadline,interrupted,saved_errno);
    }
#endif
    if(directory>=0)close(directory);
    /* Never signal a PID already reaped after a failed exec/constructor.
     * The timing start marker decides whether caller fallback is allowed. */
    if(!reaped) {
        kill(child, SIGKILL);
        for(;;) {
            pid_t r=waitpid(child,&status,0);
            if(r==child) {
                if(WIFEXITED(status)||WIFSIGNALED(status))break;
                continue; /* A queued ptrace stop is not proof of child exit. */
            }
            if(r<0&&errno==EINTR)continue;
            if(r<0&&errno==ECHILD)break;
            result=73;break; /* Caller must not start another process. */
        }
    }
    fprintf(stderr, "camera launch stopped; no automatic timing restart\n");
    return result;
}
int main(int argc, char **argv) {
#ifdef MULTI_PROFILE_HEADER
    const char *name=strrchr(argv[0],'/');name=name?name+1:argv[0];
    profile_words=!strcmp(name,"streaming-launch-balanced")?balanced_words:detail_words;
#ifdef JPEG_NATIVE_HEADER
    jpeg_native_requested=!strcmp(name,"streaming-launch-jpeg1080")||!strcmp(name,"streaming-launch-balanced-jpeg1080");
    if(!strcmp(name,"streaming-launch-balanced-jpeg1080"))profile_words=balanced_words;
#endif
#ifdef PROFILE_HAS_FPS20
    if(!strcmp(name,"streaming-launch-fps20"))profile_words=profile20_select(detail_words);
    if(!strcmp(name,"streaming-launch-balanced-fps20"))profile_words=profile20_select(balanced_words);
#endif
#endif
#ifdef AUDIO_STREAM_MODULE_PATH
#ifdef HOMEKIT_NATIVE_MODULE_PATH
    if(argc==2&&!strcmp(argv[1],HOMEKIT_NATIVE_COMMAND)){
        audio48_requested=1;homekit_native_requested=1;return launch(1,0);
    }
#endif
    if(argc==2&&!strcmp(argv[1],"launch-audio48")){audio48_requested=1;return launch(1,0);}
#ifdef CAPTURE_TIMING
    if(argc==3&&!strcmp(argv[1],"launch-audio48-capture")){
        int timing=!strcmp(argv[2],"rtsp")?1:!strcmp(argv[2],"video")?2:0;
        if(!timing)return 2;
        audio48_requested=1;return launch(1,timing);
    }
#endif
#endif
    if (argc == 2 && !strcmp(argv[1], "launch")) return launch(1,0);
    if (argc == 2 && !strcmp(argv[1], "launch-stock")) return launch(0,0);
#ifdef CAPTURE_TIMING
    if(argc==3&&!strcmp(argv[1],"launch-capture")) {
        if(!strcmp(argv[2],"rtsp"))return launch(1,1);
        if(!strcmp(argv[2],"video"))return launch(1,2);
        return 2;
    }
    if(argc==4&&!strcmp(argv[1],"inspect-capture")) {
        char *end;long pid=strtol(argv[2],&end,10);int home=!strcmp(argv[3],"video");
        if(*end||pid<=1||pid>4194304||(!home&&strcmp(argv[3],"rtsp")))return 2;
        uint32_t epoch=UINT32_MAX;
        enum capture_verify_result result=capture_process_verify((pid_t)pid,home,0,&epoch);
        printf("{\"pid\":%ld,\"capture_mode\":\"%s\",\"hooks_verified\":%s,\"epoch_state\":%u,\"latched_off\":%s,\"memory_written\":false}\n",
            pid,argv[3],result!=CAPTURE_MISMATCH?"true":"false",epoch,result==CAPTURE_LATCHED_OFF?"true":"false");
        return result==CAPTURE_VERIFIED?0:result==CAPTURE_LATCHED_OFF?5:4;
    }
#endif
    if (argc == 3 && !strcmp(argv[1], "inspect")) {
        char *end; long pid = strtol(argv[2], &end, 10);
        if (*end || pid <= 1 || pid > 4194304) return 2;
        return inspect((pid_t)pid);
    }
    fputs("usage: streaming_launch launch | inspect PID\n", stderr);
    return 2;
}
