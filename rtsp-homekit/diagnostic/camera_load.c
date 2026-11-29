/* Bounded CPU/frame-source and JPEG metadata inspectors are read-only.
 * The optional boot-state entry retains its separate inspect/configure modes;
 * configure uses the existing HAL queue. No mode reads media. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>

#ifndef PROC_ROOT
#define PROC_ROOT "/proc"
#endif
#define MAIN_EXE "/system/bin/home_security"
struct task {
    int id, thread;
    char name[64];
    unsigned long long ticks, start;
};
struct sample {
    double when;
    unsigned long long total, idle, fs[3], main_start;
    unsigned fs_mask;
    int main_pid, n;
    struct task tasks[1024];
};

static double clock_s(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1;
    return t.tv_sec + t.tv_nsec / 1e9;
}

static int read_task(const char *path, int thread, struct task *t) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[2048];
    int ok = fgets(line, sizeof(line), f) != NULL;
    fclose(f);
    if (!ok) return -1;
    char *a = strchr(line, '('), *b = strrchr(line, ')');
    if (!a || !b || b <= a) return -1;
    memset(t, 0, sizeof(*t));
    t->id = atoi(line);
    t->thread = thread;
    size_t len = (size_t)(b - a - 1);
    if (len >= sizeof(t->name)) len = sizeof(t->name) - 1;
    memcpy(t->name, a + 1, len);
    for (size_t i = 0; i < len; i++)
        if (t->name[i] == '"' || t->name[i] == '\\' || (unsigned char)t->name[i] < 32)
            t->name[i] = '_';
    char *save, *p = strtok_r(b + 2, " ", &save);
    int field = 3;
    while (p) {
        if (field == 14 || field == 15) t->ticks += strtoull(p, NULL, 10);
        if (field == 22) t->start = strtoull(p, NULL, 10);
        p = strtok_r(NULL, " ", &save);
        field++;
    }
    return field > 22 && t->id > 0 ? 0 : -1;
}

static int main_identity(int id, struct task *t) {
    char path[512], target[512];
    snprintf(path, sizeof(path), PROC_ROOT "/%d/exe", id);
    ssize_t n = readlink(path, target, sizeof(target) - 1);
    if (n < 0 || n >= (ssize_t)sizeof(target) - 1) return -1;
    target[n] = 0;
    if (strcmp(target, MAIN_EXE)) return -1;
    snprintf(path, sizeof(path), PROC_ROOT "/%d/stat", id);
    return read_task(path, 0, t) || t->id != id ? -1 : 0;
}

static int read_sample(struct sample *s) {
    memset(s, 0, sizeof(*s));
    s->when = clock_s();
    FILE *f = fopen(PROC_ROOT "/stat", "r");
    if (!f || s->when < 0) { if (f) fclose(f); return -1; }
    char line[512];
    int ok = fgets(line, sizeof(line), f) != NULL;
    fclose(f);
    if (!ok) return -1;
    unsigned long long v[8];
    if (sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
               v, v+1, v+2, v+3, v+4, v+5, v+6, v+7) != 8) return -1;
    for (int i = 0; i < 8; i++) s->total += v[i];
    s->idle = v[3] + v[4];
    DIR *d = opendir(PROC_ROOT);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d))) {
        char *end;
        long id = strtol(e->d_name, &end, 10);
        if (*end || id <= 0 || id > INT32_MAX) continue;
        char path[512];
        struct task t, identity;
        snprintf(path, sizeof(path), PROC_ROOT "/%ld/stat", id);
        if (!read_task(path, 0, &t)) {
            if (s->n == 1024) { closedir(d); return -1; }
            s->tasks[s->n++] = t;
            if (!main_identity((int)id, &identity)) {
                if (s->main_pid || identity.start != t.start) { closedir(d); return -1; }
                s->main_pid = (int)id;
                s->main_start = t.start;
            }
        }
    }
    closedir(d);
    if (!s->main_pid) return -1;
    char path[512];
    snprintf(path, sizeof(path), PROC_ROOT "/%d/task", s->main_pid);
    d = opendir(path);
    if (!d) return -1;
    while ((e = readdir(d))) {
        char *end;
        long id = strtol(e->d_name, &end, 10);
        if (*end || id <= 0 || id > INT32_MAX || id == s->main_pid) continue;
        struct task t;
        snprintf(path, sizeof(path), PROC_ROOT "/%d/task/%ld/stat", s->main_pid, id);
        if (!read_task(path, 1, &t)) {
            if (s->n == 1024) { closedir(d); return -1; }
            s->tasks[s->n++] = t;
        }
    }
    closedir(d);
    f = fopen(PROC_ROOT "/jz/isp/isp-fs", "r");
    if (!f) return -1;
    int ch = -1;
    while (fgets(line, sizeof(line), f)) {
        char *p = strstr(line, "framesource");
        if (p) ch = atoi(p + 11);
        p = strstr(line, "buf_dqcnt:");
        if (p && ch >= 0 && ch < 3) {
            char *end;
            unsigned long long value = strtoull(p + 10, &end, 10);
            if (end == p + 10) { fclose(f); return -1; }
            s->fs[ch] += value;
            s->fs_mask |= 1u << ch;
        }
    }
    fclose(f);
    struct task identity;
    if (main_identity(s->main_pid, &identity) || identity.start != s->main_start) return -1;
    return s->fs_mask == 7 ? 0 : -1;
}

static int valid_interval(const struct sample *a, const struct sample *b) {
    if (a->main_pid != b->main_pid || a->main_start != b->main_start ||
        b->when <= a->when || b->total <= a->total || b->idle < a->idle ||
        b->idle - a->idle > b->total - a->total || a->fs_mask != 7 || b->fs_mask != 7)
        return 0;
    for (int i = 0; i < 3; i++) if (b->fs[i] < a->fs[i]) return 0;
    return 1;
}

#ifdef JPEG_SOURCE2_INSPECTOR
extern int eufy_jpeg_source2_inspect(int,char **);
#endif
#ifdef AUDIO_NS48_INSPECTOR
extern int eufy_ns48_inspect(int,char **);
#endif
#ifdef MOTION_CACHE_INSPECTOR
extern int eufy_motion_cache_inspect(int,char **);
#endif
#ifdef STREAMING_BOOT_STATE_ENTRY
extern int eufy_streaming_boot_state(int,char **);
#endif
#ifdef HOMEKIT_OBSERVE_ENTRY
extern int eufy_homekit_observe(int,char **);
#endif
int main(int argc, char **argv) {
#if defined(STREAMING_BOOT_STATE_ENTRY) || defined(HOMEKIT_OBSERVE_ENTRY)
    const char *entry=strrchr(argv[0],'/');entry=entry?entry+1:argv[0];
#endif
#ifdef HOMEKIT_OBSERVE_ENTRY
    if(!strcmp(entry,"homekit-observe"))return eufy_homekit_observe(argc,argv);
#endif
#ifdef STREAMING_BOOT_STATE_ENTRY
    if(!strncmp(entry,"streaming-boot-state",sizeof("streaming-boot-state")-1))
        return eufy_streaming_boot_state(argc,argv);
#endif
#ifdef JPEG_SOURCE2_INSPECTOR
    if(argc==3&&!strcmp(argv[1],"jpeg-source2"))return eufy_jpeg_source2_inspect(argc-1,argv+1);
#endif
#ifdef AUDIO_NS48_INSPECTOR
    if(argc==3&&!strcmp(argv[1],"ns48"))return eufy_ns48_inspect(argc-1,argv+1);
#endif
#ifdef MOTION_CACHE_INSPECTOR
    if(argc==3&&!strcmp(argv[1],"motion-cache"))return eufy_motion_cache_inspect(argc-1,argv+1);
#endif
    if (argc != 2) return 2;
    char *end;
    long seconds = strtol(argv[1], &end, 10);
    if (*end || seconds < 10 || seconds > 600) return 2;
    static struct sample a, b;
    if (read_sample(&a)) { fputs("Cannot sample camera identity/counters\n", stderr); return 3; }
    struct timespec delay = {seconds, 0};
    while (nanosleep(&delay, &delay)) if (errno != EINTR) return 3;
    if (read_sample(&b) || !valid_interval(&a, &b)) {
        fputs("Incomplete sample, process changed, or counters reset; no rates emitted\n", stderr);
        return 3;
    }
    double elapsed = b.when - a.when;
    unsigned long long total = b.total - a.total, idle = b.idle - a.idle;
    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) return 3;
    printf("{\"main_pid\":%d,\"main_start_ticks\":%llu,\"elapsed_seconds\":%.3f,"
           "\"clock_ticks_per_second\":%ld,\"system_busy_percent\":%.2f,\"framesource_fps\":[",
           b.main_pid, b.main_start, elapsed, hz, 100.0 * (total-idle) / total);
    for (int i = 0; i < 3; i++) printf("%s%.3f", i ? "," : "", (b.fs[i]-a.fs[i])/elapsed);
    printf("],\"tasks\":[");
    int printed = 0;
    for (int i = 0; i < b.n; i++) for (int j = 0; j < a.n; j++)
        if (b.tasks[i].id == a.tasks[j].id && b.tasks[i].start == a.tasks[j].start &&
            b.tasks[i].thread == a.tasks[j].thread && b.tasks[i].ticks >= a.tasks[j].ticks) {
            double cpu = 100.0 * (b.tasks[i].ticks-a.tasks[j].ticks) / hz / elapsed;
            if (cpu >= 0.2) printf("%s{\"id\":%d,\"scope\":\"%s\",\"name\":\"%s\",\"cpu_percent\":%.2f}",
                                  printed++ ? "," : "", b.tasks[i].id,
                                  b.tasks[i].thread ? "main_thread" : "process", b.tasks[i].name, cpu);
            break;
        }
    puts("],\"task_cpu_values_overlap_process_totals\":true,\"memory_written\":false,\"media_saved\":false}");
    return 0;
}
