/* Movement decisions, separate from the vendor calls so they can be tested on any computer. */
#ifndef EUFY_PTZ_MOVE_H
#define EUFY_PTZ_MOVE_H
#include "ptz_protocol.h"
/* Limits of the vendor's own app control. Tilt beyond its limit is where the
 * vendor parks the lens in its own privacy mode. Off in Home alone does not park it;
 * the owner can ask for that, see ptz_hold(). */
#define PTZ_MAX_X 3900
#define PTZ_MAX_Y 750
#define PTZ_PARK_Y 1100 /* Where the vendor parks it. */
#define PTZ_PARK_WAIT 10 /* Rounds of the thread, 0.5 s each, before parking is tried again. */
#define PTZ_MAX_LEGS 6
#define PTZ_MAX_TICKS 300 /* 100 ms each */
struct ptz_status {int32_t x, y, moving, speed;};
enum ptz_held {PTZ_FREE, PTZ_HELD, PTZ_RETURNING};
struct ptz_state {int32_t x, y, home_x, home_y; unsigned active, legs, ticks, held, wait;};
enum ptz_action {PTZ_WAIT, PTZ_MOVE, PTZ_DONE, PTZ_ABANDON};

static int32_t ptz_clamp(int32_t value, int32_t limit) {
    return value < 0 ? 0 : value > limit ? limit : value;
}
static int ptz_parked(const struct ptz_status *now) {
    return now->y > PTZ_MAX_Y || now->y < 0 || now->x < 0 || now->x > PTZ_MAX_X;
}
/* Choose the new target. Repeated taps add up instead of restarting from wherever the lens is. */
static enum ptz_result ptz_request_target(struct ptz_state *state, const struct ptz_status *now,
                                          const struct ptz_request *request, int flipped) {
    if (request->operation != PTZ_BY && request->operation != PTZ_TO) return PTZ_INVALID;
    if (request->x < -PTZ_MAX_X || request->x > PTZ_MAX_X ||
        request->y < -PTZ_MAX_X || request->y > PTZ_MAX_X) return PTZ_INVALID;
    if (state->held == PTZ_HELD || ptz_parked(now)) return PTZ_PARKED;
    if (now->moving && !state->active) return PTZ_BUSY; /* The Eufy app is moving it. */
    int32_t x = request->x, y = request->y;
    if (request->operation == PTZ_BY) {
        int32_t sign = flipped ? -1 : 1;
        x = (state->active ? state->x : now->x) + sign * x;
        y = (state->active ? state->y : now->y) + sign * y;
    }
    state->x = ptz_clamp(x, PTZ_MAX_X);
    state->y = ptz_clamp(y, PTZ_MAX_Y);
    state->active = 1;
    state->legs = state->ticks = 0;
    return PTZ_OK;
}
/* One axis at a time, tilt first, as the vendor does. */
static enum ptz_action ptz_next(struct ptz_state *state, const struct ptz_status *now, int32_t *dx, int32_t *dy) {
    if (!state->active) return PTZ_WAIT;
    if (ptz_parked(now) && (state->held != PTZ_RETURNING || state->ticks >= PTZ_MAX_TICKS)) {
        state->active = state->held = 0; /* Never let the parking place be saved as the lens position. */
        return PTZ_ABANDON;
    }
    if (++state->ticks > PTZ_MAX_TICKS) {state->active = state->held = 0; return PTZ_DONE;}
    if (now->moving) return PTZ_WAIT;
    *dx = 0; *dy = state->y - now->y;
    if (!*dy) *dx = state->x - now->x;
    if ((!*dx && !*dy) || state->legs++ >= PTZ_MAX_LEGS) {state->active = state->held = 0; return PTZ_DONE;}
    return PTZ_MOVE;
}
/* Park the lens while the owner wants that, and bring it back afterwards.
 * "saved" is the vendor's own record of where the lens belongs: right after a start
 * the motor does not know yet. Returns PTZ_MOVE with the tilt that parks it. */
static enum ptz_action ptz_hold(struct ptz_state *state, const struct ptz_status *now,
                                const struct ptz_status *saved, int wanted, int32_t *dy) {
    if (wanted && state->held != PTZ_HELD) {
        if (state->held == PTZ_FREE) {
            state->home_x = ptz_clamp(state->active ? state->x : saved->x, PTZ_MAX_X);
            state->home_y = ptz_clamp(state->active ? state->y : saved->y, PTZ_MAX_Y);
        }
        state->held = PTZ_HELD;
        state->active = state->wait = 0;
    } else if (!wanted && (state->held == PTZ_HELD || (state->held == PTZ_RETURNING && !state->active))) {
        state->held = PTZ_RETURNING;
        state->x = state->home_x; state->y = state->home_y;
        state->active = 1;
        state->legs = state->ticks = 0;
    }
    if (state->held != PTZ_HELD) return PTZ_WAIT;
    if (state->wait) {state->wait--; return PTZ_WAIT;}
    if (now->moving || now->y == PTZ_PARK_Y) return PTZ_WAIT;
    *dy = PTZ_PARK_Y - now->y;
    state->wait = PTZ_PARK_WAIT;
    return PTZ_MOVE;
}
#endif
