#ifndef EUFY_VIDEO_EARLY_RELEASE_GATE_H
#define EUFY_VIDEO_EARLY_RELEASE_GATE_H
#include "capture_time_loader.h"
/* Caller validates executable/module mappings and lifetime before calling.
 * Only before native main: no live-thread patching or module unload permitted.
 * Capture-time installation must have completed first. */
static enum capture_install_result video_early_release_install(
        const struct capture_ops *ops, const struct capture_guard *guards,
        unsigned guard_count, uint32_t source_bridge, uint32_t clock_bridge,
        uint32_t finish_bridge) {
    if (!ops || !ops->exclusive || !ops->read || !ops->write || !ops->protect || !ops->flush ||
        !guards || !guard_count || guard_count > 16 || source_bridge < 0x10000 ||
        source_bridge >= 0x7fff0000 || (source_bridge & 3) ||
        clock_bridge < 0x10000 || clock_bridge >= 0x7fff0000 || (clock_bridge & 3) ||
        finish_bridge < 0x10000 || finish_bridge >= 0x7fff0000 || (finish_bridge & 3))
        return CAPTURE_REJECTED;
    if (!ops->exclusive(ops->context)) return CAPTURE_REJECTED;
    const uint32_t source_words[] = {0x3c190000 | (source_bridge >> 16),
        0x37390000 | (source_bridge & 65535), 0x0320f809, 0};
    for (unsigned i = 0; i < 4; i++)
        if (!capture_matches(ops, 0x60db40 + i * 4, source_words[i])) return CAPTURE_REJECTED;
    if (!capture_matches(ops, 0xb36c94, 0) || !capture_matches(ops, 0xb36c98, 1))
        return CAPTURE_REJECTED;
    const struct capture_hook hooks[] = {
        {0x60da30, {0x0c20ca54, 0, 0xafc20070, 0xafc30074}, clock_bridge},
        {0x60dc44, {0x3c0200b3, 0x8fc30060, 0x00031880, 0x24426c94}, finish_bridge}
    };
    /* Recheck the capture hook and physical channel mapping inside the same
     * transaction, including after the page becomes writable. */
    const uint32_t channels[] = {0, 1};
    struct capture_guard combined[18];
    for (unsigned i = 0; i < guard_count; i++) combined[i] = guards[i];
    combined[guard_count] = (struct capture_guard){0x60db40, 4, source_words};
    combined[guard_count + 1] = (struct capture_guard){0xb36c94, 2, channels};
    return capture_install(ops, combined, guard_count + 2, hooks, 2);
}
#endif
