/* Pan and tilt for the HomeKit service, from inside the vendor program.
 *
 * The motor driver admits one owner and the vendor program holds it for as long
 * as it runs, so moves have to come from there. The vendor's led_and_voice_init
 * starts the threads for light and sound; this module adds one of its own there
 * and moves the lens through the same functions the Eufy app's buttons use.
 * (The program also contains a motor_thread, but nothing in it ever starts that.)
 *
 * Optional: if anything differs from the reviewed program, nothing is installed
 * and the camera starts as it would without this module.
 */
#include <stdint.h>
#include <stddef.h>
#define CAPTURE_MAX_HOOKS 1
#include "../diagnostic/capture_time_loader.h"
#include "ptz_move.h"
#include "ptz_guards.h"
_Static_assert(sizeof(void *) == 4, "MIPS o32 only");

extern int strcmp(const char *, const char *), sscanf(const char *, const char *, ...);
extern void *fopen(const char *, const char *);
extern char *fgets(char *, int, void *);
extern int fclose(void *), readlink(const char *, char *, unsigned);
extern int mprotect(void *, unsigned, int), cacheflush(void *, int, int);
extern long write(int, const void *, unsigned);
extern void _exit(int);
extern int socket(int, int, int), bind(int, const void *, unsigned), close(int), unlink(const char *), chmod(const char *, unsigned);
extern long recvfrom(int, void *, unsigned, int, void *, unsigned *), sendto(int, const void *, unsigned, int, const void *, unsigned);
struct pollfd {int fd; short events, revents;};
extern int poll(struct pollfd *, unsigned long, int);

/* Vendor program 2.3.2.6. The first words of each function are guarded. */
#define VENDOR_RUNNING ((const volatile uint8_t *)0xa59eb8)
#define VENDOR_RESETTING ((const volatile uint8_t *)0x1179084)
#define VENDOR_CRUISING ((const volatile int32_t *)0x1179088)
#define VENDOR_SPEED ((const volatile uint8_t *)0x1177036)
#define VENDOR_PLACE ((const volatile uint8_t *)0x117703a) /* Saved lens position: across, up. */
#define VENDOR_CAMERA_ON ((const volatile uint8_t *)0xa5a900) /* The Eufy app's own switch. */
#define vendor_stop ((int (*)(void))0x5ac0f0)
#define vendor_move ((int (*)(int, int))0x5ac4cc)
#define vendor_status ((const uint8_t *(*)(void))0x5ad0ec)
#define vendor_speed ((int (*)(int))0x5ad7e0)
#define vendor_stop_and_save ((void (*)(int))0x5afdd0)
#define vendor_flipped ((int (*)(void))0x52d638)
#define vendor_moving_notice ((int (*)(int))0x62d0e0)
/* led_and_voice_init starts its second thread here: four instructions that end in the call. */
#define VENDOR_START_SITE 0x5aff24
#define vendor_create_thread ((int (*)(void *(*)(void *), void *))0x472b68)
#define vendor_light_thread ((void *(*)(void *))0x5aeb5c)
/* The vendor program records Home's Off here; the owner's wish to park is an empty file. */
#define HOME_STATE "/userdata/user_info/homekit_resume.ini"
#define PARK_WISH "/data/eufy-ptz-state/park"
#define SAVE_EVENT 0x8a
#define MSG_DONTWAIT 0x40

static int32_t unaligned(const volatile uint8_t *p) {
    return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
}
static int status_now(struct ptz_status *out) {
    const uint8_t *raw = vendor_status();
    if (!raw || raw == (const uint8_t *)-1) return -1;
    out->x = unaligned(raw); out->y = unaligned(raw + 4);
    out->moving = unaligned(raw + 8) != 0; out->speed = unaligned(raw + 12);
    return 0;
}
static int vendor_busy(void) {return *VENDOR_RESETTING == 1 || *VENDOR_CRUISING == 1;}

static void answer(struct ptz_state *state, const struct ptz_request *request, struct ptz_reply *reply) {
    struct ptz_status now;
    reply->magic = PTZ_MAGIC;
    reply->result = PTZ_FAILED;
    if (status_now(&now)) return;
    reply->flipped = vendor_flipped() == 1;
    if (request->operation == PTZ_STATUS) reply->result = state->held == PTZ_HELD || ptz_parked(&now) ? PTZ_PARKED : PTZ_OK;
    else if (vendor_busy()) reply->result = PTZ_BUSY;
    else if (request->operation == PTZ_STOP) {
        /* Never stop the vendor's own parking move. */
        reply->result = PTZ_OK;
        if (ptz_parked(&now)) reply->result = PTZ_PARKED;
        else if (state->active) {
            state->active = state->held = 0;
            vendor_stop_and_save(SAVE_EVENT);
            if (status_now(&now)) reply->result = PTZ_FAILED;
        }
    } else {
        unsigned was_active = state->active;
        reply->result = ptz_request_target(state, &now, request, reply->flipped);
        /* The lens turns round at once; the next tick starts from where it stopped. */
        if (reply->result == PTZ_OK && was_active && now.moving) {
            vendor_stop();
            if (status_now(&now)) reply->result = PTZ_FAILED;
        }
    }
    reply->x = now.x; reply->y = now.y; reply->moving = (uint32_t)(now.moving || state->active);
    reply->target_x = state->active ? state->x : now.x;
    reply->target_y = state->active ? state->y : now.y;
}

static void advance(struct ptz_state *state) {
    struct ptz_status now;
    int32_t dx, dy;
    if (status_now(&now) || vendor_busy()) {state->active = 0; return;}
    switch (ptz_next(state, &now, &dx, &dy)) {
    case PTZ_MOVE:
        vendor_speed(unaligned(VENDOR_SPEED));
        vendor_moving_notice(1); /* The moving picture is not motion in the room. */
        vendor_move(dx, dy);
        break;
    case PTZ_DONE:
        vendor_stop_and_save(SAVE_EVENT);
        break;
    default:
        break;
    }
}

static int wants_parking(void) {
    void *f = fopen(PARK_WISH, "r");
    if (!f) return 0;
    fclose(f);
    if (!(f = fopen(HOME_STATE, "r"))) return 0;
    char line[160]; int on = 1;
    while (fgets(line, sizeof(line), f)) if (sscanf(line, " camera_onoff_status = %d", &on) == 1) break;
    fclose(f);
    return on == 0;
}
static void park(struct ptz_state *state, int wanted) {
    struct ptz_status now, saved = {0};
    int32_t dy = 0;
    /* Off in the Eufy app: the vendor parks the lens and brings it back itself. */
    if (!*VENDOR_CAMERA_ON) {if (state->held) state->active = state->held = 0; return;}
    if ((!wanted && !state->held) || vendor_busy() || status_now(&now)) return;
    saved.x = unaligned(VENDOR_PLACE); saved.y = unaligned(VENDOR_PLACE + 4);
    if (ptz_hold(state, &now, &saved, wanted, &dy) != PTZ_MOVE) return;
    vendor_speed(unaligned(VENDOR_SPEED));
    vendor_moving_notice(1);
    vendor_move(0, dy);
}

static int listen_socket(void) {
    struct {uint16_t family; char path[108];} address = {1, PTZ_SOCKET};
    int fd = socket(1 /* AF_UNIX */, 1 | 02000000 /* MIPS: SOCK_DGRAM, SOCK_CLOEXEC */, 0);
    if (fd < 0) return -1;
    unlink(PTZ_SOCKET);
    if (bind(fd, &address, sizeof(address)) || chmod(PTZ_SOCKET, 0600)) {close(fd); return -1;}
    return fd;
}

static void *ptz_thread(void *unused) {
    (void)unused;
    struct ptz_state state = {0};
    int fd = listen_socket(), wanted = 0, before = 0;
    unsigned round = 0;
    while (*VENDOR_RUNNING) {
        struct pollfd waiting = {fd, 1 /* POLLIN */, 0};
        int ready = poll(&waiting, 1, state.active ? 100 : 500);
        if (ready > 0 && waiting.revents & 1) {
            struct {uint16_t family; char path[108];} peer;
            unsigned length = sizeof(peer);
            struct ptz_request request;
            struct ptz_reply reply = {0};
            long n = recvfrom(fd, &request, sizeof(request), MSG_DONTWAIT, &peer, &length);
            if (n == (long)sizeof(request) && request.magic == PTZ_MAGIC) {
                answer(&state, &request, &reply);
                sendto(fd, &reply, sizeof(reply), MSG_DONTWAIT, &peer, length);
            }
        }
        if (!(++round & 3)) {
            /* Believed the second time: the vendor rewrites its file in place. */
            int seen = wants_parking();
            if (seen == before) wanted = seen;
            before = seen;
        }
        park(&state, wanted);
        if (state.active) advance(&state);
    }
    return 0;
}

/* Called in place of the vendor's own call, which comes first and as it was. */
static void start_threads(void) {
    vendor_create_thread(vendor_light_thread, 0);
    vendor_create_thread(ptz_thread, 0);
}

static int exclusive(void *unused) {
    (void)unused;
    void *f = fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[256]; int found = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned threads; char extra;
        if (sscanf(line, "Threads: %u %c", &threads, &extra) == 1) {found = threads == 1; break;}
    }
    fclose(f);
    return found;
}
static int read_word(void *unused, uint32_t address, uint32_t *value) {
    (void)unused; *value = *(volatile uint32_t *)(uintptr_t)address; return 0;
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
static int mapped(void) {
    void *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512]; unsigned matched = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned a, b; char permissions[5], path[256];
        if (sscanf(line, "%x-%x %4s %*s %*s %*s %255s", &a, &b, permissions, path) != 4 ||
            strcmp(permissions, "r-xp") || strcmp(path, "/system/bin/home_security")) continue;
        for (unsigned i = 0; i < PTZ_GUARDS_COUNT; i++)
            if (ptz_guards[i].address >= a && ptz_guards[i].address + ptz_guards[i].count * 4 <= b) matched |= 1u << i;
    }
    fclose(f);
    return matched == (1u << PTZ_GUARDS_COUNT) - 1;
}

__attribute__((constructor)) void ptz_init(void) {
    char executable[128];
    int n = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (n < 0 || n >= (int)sizeof(executable) - 1) return;
    executable[n] = 0;
    /* Children of the vendor program inherit LD_PRELOAD. */
    if (strcmp(executable, "/system/bin/home_security") || !mapped()) return;
    const struct capture_ops ops = {exclusive, read_word, write_word, protect, flush, 0};
    const struct capture_hook hook = {VENDOR_START_SITE, PTZ_SITE_WORDS, (uint32_t)(uintptr_t)start_threads};
    enum capture_install_result result = capture_install_transfer(&ops, ptz_guards, PTZ_GUARDS_COUNT, &hook, 1, 1);
    /* Only a half-written jump is unsafe to run; the launcher then falls back to stock. */
    if (result == CAPTURE_FATAL) _exit(96);
    static const char ready[] = "{\"ptz_control\":\"v1\",\"installed_before_workers\":true}\n";
    if (result == CAPTURE_APPLIED) write(1, ready, sizeof(ready) - 1);
}
