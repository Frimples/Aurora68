/* SPDX-License-Identifier: GPL-2.0-only
 *
 * pointer_test.c - the modern pointer (emu68/src/alice/alice_pointer.h) on the PC, 30 November 2026, docs/09 "The
 * pointer". Checked: classic passes every count; slow movement is finer than a count a pixel, fast movement goes
 * further, and the same hand movement gives about the same pixels from a mouse polled at 60 Hz and one at 1000 Hz;
 * single counts add up (no drift, no stall below a gain of 1); speed and acceleration scale the curve; a click with
 * jitter does not move the pointer, a double-click stays put, what the circle held comes back afterwards, and a drag
 * lands where it would without the circle. GPL-2.0-only like the header. Run by tools/bt_test.sh.
 */
#include <stdio.h>
#include <string.h>
#include "alice_pointer.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define NOBTN 0xffffffffu

static struct ptr_state st;
static uint32_t t;
/* n reports of (dx, dy) counts, every dt ms; the pixels moved */
static void run(const struct ptr_cfg *c, int n, int dx, int dy, uint32_t dt, int *px, int *py)
{
    *px = 0; *py = 0;
    for (int i = 0; i < n; i++) {
        int32_t x = dx, y = dy;
        t += dt;
        ptr_move(&st, c, &x, &y, NOBTN, t, 533);
        *px += x; *py += y;
    }
}
static void fresh(void) { memset(&st, 0, sizeof st); t += 5000; }

int main(void)
{
    struct ptr_cfg classic = { 0, 100, 100, 3 }, modern = { 1, 100, 100, 0 }, sticky = { 1, 100, 100, 4 };
    int x, y;
    fresh(); run(&classic, 10, 3, -2, 17, &x, &y);
    CHECK(x == 30 && y == -20, "classic: a count a pixel (%d,%d)", x, y);
    fresh(); run(&modern, 5, 2, 0, 17, &x, &y);
    CHECK(x >= 6 && x <= 8, "ten counts, two per frame: finer than a count a pixel (%d; NewIntuition 7)", x);
    fresh(); run(&modern, 4, 15, 0, 17, &x, &y);
    CHECK(x >= 64 && x <= 76, "sixty counts, fifteen per frame: further (%d; NewIntuition 70)", x);
    int fast60 = x;
    fresh(); run(&modern, 67, 1, 0, 1, &x, &y);   /* the same hand speed at 1000 Hz: about 0.9 counts a millisecond */
    CHECK(x * 60 * 100 / (67 * fast60) >= 85 && x * 60 * 100 / (67 * fast60) <= 115,
          "about the same movement at 1000 Hz (67 counts at 16.7 a frame): %d pixels, against %d for 60 at 15 a frame at 60 Hz", x, fast60);
    fresh(); run(&modern, 100, 1, 1, 50, &x, &y);
    CHECK(x >= 70 && x <= 80 && x == y, "single slow counts add up, no drift (%d,%d of 100)", x, y);
    fresh(); run(&modern, 60, -1, 0, 50, &x, &y);
    CHECK(x <= -40, "and the other way (%d)", x);
    { struct ptr_cfg slow = { 1, 50, 100, 0 }; fresh(); run(&slow, 4, 15, 0, 17, &x, &y); CHECK(x >= 28 && x <= 40, "speed 50: half (%d)", x); }
    { struct ptr_cfg flat = { 1, 100, 0, 0 }; fresh(); run(&flat, 4, 15, 0, 17, &x, &y); CHECK(x >= 44 && x <= 46, "acceleration 0: a constant 0.75 (%d)", x); }

    /* the sticky circle */
    fresh();
    { int32_t a = 0, b = 0; t += 17; ptr_move(&st, &sticky, &a, &b, 1, t, 533); CHECK(a == 0 && b == 0 && st.sticky, "a press opens the circle"); }
    run(&sticky, 3, 1, 1, 17, &x, &y);
    CHECK(x == 0 && y == 0, "three counts of jitter with the button down: no movement (%d,%d)", x, y);
    { int32_t a = 0, b = 0; t += 17; ptr_move(&st, &sticky, &a, &b, 0, t, 533); CHECK(a == 0 && b == 0 && st.sticky, "the release: still put, open for the double-click"); }
    { int32_t a = 1, b = 0; t += 100; ptr_move(&st, &sticky, &a, &b, 1, t, 533); CHECK(a == 0 && b == 0, "the second click lands where the first did"); }
    { int32_t a = 0, b = 0; t += 17; ptr_move(&st, &sticky, &a, &b, 0, t, 533); }
    { int32_t a = 1, b = 0; t += 600; ptr_move(&st, &sticky, &a, &b, NOBTN, t, 533); CHECK(!st.sticky && a >= 2 && a <= 6, "after the double-click time what it held comes back (%d)", a); }
    /* a drag: the same pixels as without the circle */
    fresh(); { int32_t a = 0, b = 0; t += 17; ptr_move(&st, &modern, &a, &b, 1, t, 533); } run(&modern, 10, 4, 2, 17, &x, &y);
    int fx = x, fy = y;
    fresh(); { int32_t a = 0, b = 0; t += 17; ptr_move(&st, &sticky, &a, &b, 1, t, 533); } run(&sticky, 10, 4, 2, 17, &x, &y);
    CHECK(x == fx && y == fy && !st.sticky, "a drag lands where it would without the circle (%d,%d against %d,%d)", x, y, fx, fy);
    { int32_t a = 3, b = 0; t += 17; ptr_move(&st, &sticky, &a, &b, NOBTN, t, 533); CHECK(a != 0, "and keeps moving freely"); }
    { int32_t a = 0, b = 0; t += 17; ptr_move(&st, &sticky, &a, &b, 0, t, 533); CHECK(!st.sticky, "a release after a drag opens no circle"); }
    printf("pointer_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
