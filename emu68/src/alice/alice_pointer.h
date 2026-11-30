/* SPDX-License-Identifier: GPL-2.0-only
 *
 * alice_pointer.h - a modern pointer for the Pi's mice (30 November 2026, docs/09 "The pointer"). .PiInput adds each
 * movement to the Mac's cursor one count to one pixel, as a 1985 mouse of some 200 counts per inch wanted; a USB or
 * Bluetooth mouse of today reports eight times as many counts, often or less often than the Mac's 60 Hz. What the
 * desktop systems settled on (Windows' "Enhance pointer precision", macOS, libinput's adaptive profile; the research
 * behind it in Casiez, Vogel, Balakrishnan and Cockburn 2008, Casiez and Roussel 2011) is done here, before the
 * movement reaches the Mac's input ring:
 *   - a smooth transfer function of speed: a gain below 1 for slow, precise movement, rising along a smoothstep to a
 *     ceiling for fast movement, so there is no lurch anywhere. Speed is measured per 1/60 s from the reports' own
 *     times, so a mouse polled at 1000 Hz and one at 50 Hz feel alike;
 *   - the position kept in 16.16 fixed point and the fraction carried to the next report, so a slow diagonal does
 *     not drift and a gain below 1 does not stop the pointer;
 *   - a drag threshold ("sticky circle"): from a button press, and after its release for the Mac's double-click time,
 *     movement is collected but not applied until it leaves a small circle around the press; then all of it at once.
 *     A click with a little jitter stays a click, a double-click stays on its icon, a drag loses nothing.
 * Classic (ptr_cfg.modern 0) passes every count through as before. The gains follow NewIntuition 46.29's, measured
 * on its A/B rig (0.75 at three counts or fewer per frame, 1.875 at thirty or more). Plain C without the kernel, so
 * that tools/pointer_test.c runs it on the PC; alice_psmac.c uses it.
 */
#ifndef ALICE_POINTER_H
#define ALICE_POINTER_H
#include <stdint.h>

struct ptr_cfg {
    int modern;                                 /* 0: classic, every count a pixel */
    uint32_t speed_pc;                          /* scales the whole curve: 100 the default */
    uint32_t accel_pc;                          /* scales its rise: 100 the default, 0 a constant gain */
    uint32_t drag_px;                           /* the sticky circle's radius in pixels, 0 none */
};
struct ptr_state {
    int32_t rx, ry;                             /* the fractions carried, 16.16 */
    uint32_t prev_q8;                           /* the last report's speed, counts per 1/60 s, 24.8 */
    uint32_t last_ms;                           /* when the last movement came */
    int have_last;
    uint32_t buttons;                           /* the buttons as last seen */
    int sticky;                                 /* the circle is open */
    int32_t sx, sy;                             /* the pixels collected inside it */
    uint32_t sticky_until;                      /* after a release: when it closes (the double-click time) */
    int releasing;
};

#define PTR_LO_Q16   49152u                     /* 0.75 */
#define PTR_HI_Q16   122880u                    /* 1.875 */
#define PTR_S0_Q8    (3u << 8)                  /* the rise starts at 3 counts per frame */
#define PTR_S1_Q8    (30u << 8)                 /* and ends at 30 */

static inline int32_t ptr_abs(int32_t v) { return v < 0 ? -v : v; }
/* the gain for a speed, 16.16 */
static inline uint32_t ptr_gain(const struct ptr_cfg *c, uint32_t s_q8)
{
    uint64_t lo = (uint64_t)PTR_LO_Q16 * c->speed_pc / 100u;
    uint64_t hi = lo + (uint64_t)(PTR_HI_Q16 - PTR_LO_Q16) * c->speed_pc / 100u * c->accel_pc / 100u;
    if (s_q8 <= PTR_S0_Q8) {
        return (uint32_t)lo;
    }
    if (s_q8 >= PTR_S1_Q8) {
        return (uint32_t)hi;
    }
    uint64_t t = (uint64_t)(s_q8 - PTR_S0_Q8) * 65536u / (PTR_S1_Q8 - PTR_S0_Q8);          /* 0..1, 16.16 */
    uint64_t sm = t * t / 65536u * (3u * 65536u - 2u * t) / 65536u;                          /* smoothstep */
    return (uint32_t)(lo + (hi - lo) * sm / 65536u);
}
/* the sticky circle's test: the larger axis plus half the smaller, a cheap length */
static inline int ptr_outside(int32_t x, int32_t y, uint32_t r)
{
    int32_t a = ptr_abs(x), b = ptr_abs(y);
    int32_t l = a > b ? a + b / 2 : b + a / 2;
    return (uint32_t)l > r;
}
/* one report: counts *dx, *dy in, pixels out; buttons the union of every mouse's (or 0xffffffff: unchanged); now and
   the double-click time in milliseconds */
static inline void ptr_move(struct ptr_state *s, const struct ptr_cfg *c, int32_t *dx, int32_t *dy, uint32_t buttons,
                            uint32_t now_ms, uint32_t dbl_ms)
{
    if (!c->modern) {
        return;
    }
    int32_t x = *dx, y = *dy;
    int32_t ox = 0, oy = 0;
    if (x || y) {
        /* speed: counts per 1/60 s from the time since the last report; after a pause (or the first) one frame */
        uint32_t len = (uint32_t)(ptr_abs(x) > ptr_abs(y) ? ptr_abs(x) + ptr_abs(y) / 2 : ptr_abs(y) + ptr_abs(x) / 2);
        uint32_t dt = s->have_last ? now_ms - s->last_ms : 1000u;
        uint32_t s_q8;
        if (dt == 0) {
            dt = 1;
        }
        if (dt > 100u) {
            s_q8 = len << 8;
        } else {
            s_q8 = (uint32_t)((uint64_t)len * 256u * 1000u / (60u * dt));
        }
        uint32_t avg = s->have_last && dt <= 100u ? (s_q8 + s->prev_q8) / 2u : s_q8;   /* one jerk does not jump the curve */
        s->prev_q8 = s_q8;
        s->last_ms = now_ms;
        s->have_last = 1;
        uint32_t g = ptr_gain(c, avg);
        int64_t px = (int64_t)x * g + s->rx, py = (int64_t)y * g + s->ry;
        ox = (int32_t)(px >> 16);
        oy = (int32_t)(py >> 16);
        s->rx = (int32_t)(px - ((int64_t)ox << 16));
        s->ry = (int32_t)(py - ((int64_t)oy << 16));
    }
    if (c->drag_px) {
        if (buttons != 0xffffffffu) {
            if (buttons && !s->buttons) {        /* a press: the circle opens (again, within a double-click) */
                if (!s->sticky) {
                    s->sx = 0;
                    s->sy = 0;
                }
                s->sticky = 1;
                s->releasing = 0;
            } else if (!buttons && s->buttons && s->sticky) {   /* a release inside it: open for the double-click time */
                s->releasing = 1;
                s->sticky_until = now_ms + dbl_ms;
            }
            s->buttons = buttons;
        }
        if (s->sticky && s->releasing && (int32_t)(now_ms - s->sticky_until) >= 0) {
            s->sticky = 0;                       /* closed: what it held goes with this movement */
            ox += s->sx;
            oy += s->sy;
            s->sx = 0;
            s->sy = 0;
        }
        if (s->sticky) {
            s->sx += ox;
            s->sy += oy;
            if (ptr_outside(s->sx, s->sy, c->drag_px)) {
                ox = s->sx;                      /* left the circle: all of it at once, a drag loses nothing */
                oy = s->sy;
                s->sx = 0;
                s->sy = 0;
                s->sticky = 0;
            } else {
                ox = 0;
                oy = 0;
            }
        }
    }
    *dx = ox;
    *dy = oy;
}
#endif
