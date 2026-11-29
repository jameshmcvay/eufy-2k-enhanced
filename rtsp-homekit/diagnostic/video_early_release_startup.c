/* Explicit opt-in initializer for a future pre-worker trial. Not a constructor:
 * the caller must load/install capture-time first, retain this module until
 * process exit, and terminate startup on ANY nonzero result. Not integrated
 * into the production launcher or firmware yet. */
#include <stdint.h>
#include "video_early_release_gate.h"
#include "early_release_guards.h"
extern char *getenv(const char *);
extern int strcmp(const char *, const char *);
extern int readlink(const char *, char *, unsigned);
extern void *fopen(const char *, const char *);
extern char *fgets(char *, int, void *);
extern int fclose(void *);
extern int sscanf(const char *, const char *, ...);
extern void *dlsym(void *, const char *);
extern int mprotect(void *, unsigned, int);
extern int cacheflush(void *, int, int);
extern void eufy_early_clock_bridge(void), eufy_early_finish_bridge(void);
uint32_t eufy_early_installed;

static int exclusive(void *unused) {
    (void)unused;
    void *file = fopen("/proc/self/status", "r");
    if (!file) return 0;
    char line[256]; int single = 0;
    while (fgets(line, sizeof(line), file)) {
        unsigned threads; char extra;
        if (sscanf(line, "Threads: %u %c", &threads, &extra) == 1) {
            single = threads == 1; break;
        }
    }
    fclose(file);
    return single;
}
static int mappings(uint32_t source) {
    void *file = fopen("/proc/self/maps", "r");
    if (!file) return 0;
    char line[512]; unsigned mask = 0, found = 0, source_site = 0, channel_map = 0;
    while (fgets(line, sizeof(line), file)) {
        unsigned start, end; char permissions[5], path[256];
        if (sscanf(line, "%x-%x %4s %*s %*s %*s %255s", &start, &end, permissions, path) != 4) continue;
        if (!strcmp(path, "/system/bin/home_security") && !strcmp(permissions, "rw-p") &&
            start <= 0xb36c94 && end >= 0xb36c9c) channel_map = 1;
        if (strcmp(permissions, "r-xp")) continue;
        if (!strcmp(path, "/system/streaming-v1/capture-time-v2.so") && source >= start &&
            (uint64_t)source + 4 <= end) found = 1;
        if (strcmp(path, "/system/bin/home_security")) continue;
        if (start <= 0x60db40 && end >= 0x60db50) source_site = 1;
        for (unsigned i = 0; i < EARLY_GUARDS_COUNT; i++)
            if (early_guards[i].address >= start &&
                (uint64_t)early_guards[i].address + early_guards[i].count * 4 <= end)
                mask |= 1u << i;
    }
    fclose(file);
    return found && source_site && channel_map && mask == ((1u << EARLY_GUARDS_COUNT) - 1);
}
static int read_word(void *unused, uint32_t address, uint32_t *out) {
    (void)unused; *out = *(volatile uint32_t *)(uintptr_t)address; return 0;
}
static int write_word(void *unused, uint32_t address, uint32_t value) {
    (void)unused; *(volatile uint32_t *)(uintptr_t)address = value; return 0;
}
static int protect(void *unused, uint32_t address, int permission) {
    (void)unused; return mprotect((void *)(uintptr_t)address, 4096, permission);
}
static int flush(void *unused, uint32_t address, unsigned length) {
    (void)unused; return cacheflush((void *)(uintptr_t)address, (int)length, 3);
}
int eufy_early_install(void *capture_handle) {
    const char *mode = getenv("EUFY_VIDEO_EARLY_RELEASE");
    if (!mode || strcmp(mode, "rtsp-probe-v1") || !capture_handle || eufy_early_installed) return -1;
    char executable[128];
    int size = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (size < 0 || size >= (int)sizeof(executable) - 1) return -1;
    executable[size] = 0;
    if (strcmp(executable, "/system/bin/home_security") || !exclusive(0)) return -1;
    uint32_t source = (uint32_t)(uintptr_t)dlsym(capture_handle, "eufy_source_bridge");
    if (!source || !mappings(source)) return -1;
    const struct capture_ops ops = {exclusive, read_word, write_word, protect, flush, 0};
    enum capture_install_result result = video_early_release_install(&ops,
        early_guards, EARLY_GUARDS_COUNT, source,
        (uint32_t)(uintptr_t)eufy_early_clock_bridge,
        (uint32_t)(uintptr_t)eufy_early_finish_bridge);
    if (result != CAPTURE_APPLIED) return -2 - (int)result;
    eufy_early_installed = 1;
    return 0;
}
