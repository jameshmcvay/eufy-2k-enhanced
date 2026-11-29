/* Offline prototype only: no constructor, installer or live patch interface.
 * One native RTSP dispatcher owns this context. Home's separate worker is not
 * hooked. Exact native identity/ABI and pre-worker installation are prerequisites
 * for any future hardware experiment, not supplied by this prototype.
 */
#include <stdint.h>
#include <stddef.h>

struct early_frame {
    uint32_t *owner;
    uint32_t *original_pack;
    uint32_t sequence;
    uint32_t metadata[80];
};
static struct early_frame active;
/* Single writer: native RTSP dispatcher. Read-only diagnostics may sample with
 * repeated reads; counters wrap naturally and are not a frame identity. */
uint32_t eufy_early_frames, eufy_early_late_frames, eufy_early_release_errors;

static int native_release(uint32_t *frame) {
    uint32_t logical = frame[0x60 / 4];
    uint32_t physical = ((volatile uint32_t *)0xb36c94)[logical];
    return ((int (*)(uint32_t, void *))0x83b33c)(physical, frame + 0x78 / 4);
}

void eufy_early_prepare(uint32_t *frame) {
    if (active.owner) __builtin_trap();
    /* Leave unselected/empty/failed copies and unexpected metadata at their
     * original release location. A future loader must guard the channel map. */
    if (frame[0x60 / 4] != 0 || (int32_t)frame[0x58 / 4] <= 0) return;
    uint32_t count = frame[0x88 / 4];
    uintptr_t address = frame[0x84 / 4];
    if (!count || count > 10 || address < 0x10000 || (address & 3) ||
        address > 0x7ffff000u - count * 32u) return;
    uint32_t *pack = (uint32_t *)address;
    for (uint32_t i = 0; i < count * 8; ++i) active.metadata[i] = pack[i];
    active.original_pack = pack;
    active.sequence = frame[0x8c / 4];
    active.owner = frame;
    /* The native caller also ignores ReleaseStream's return. Once attempted,
     * never replay a release at the late site, including an unexpected error. */
    if (native_release(frame)) eufy_early_release_errors++;
    eufy_early_frames++;
    frame[0x84 / 4] = (uint32_t)(uintptr_t)active.metadata;
}

void eufy_early_finish(uint32_t *frame) {
    if (!active.owner) {
        if (native_release(frame)) eufy_early_release_errors++;
        eufy_early_late_frames++;
        return;
    }
    if (active.owner != frame || active.sequence != frame[0x8c / 4] ||
        frame[0x84 / 4] != (uint32_t)(uintptr_t)active.metadata) __builtin_trap();
    frame[0x84 / 4] = (uint32_t)(uintptr_t)active.original_pack;
    active.owner = NULL;
}
