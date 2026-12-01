// SPDX-License-Identifier: MPL-2.0
// tools/eq_test.c - the graphic equaliser's checks on the PC (emu68/src/psmac/psmac_eq.h, docs/09 "The equaliser"):
//     cc -O1 -I emu68/src/psmac tools/eq_test.c -lm -o /tmp/eq_test && /tmp/eq_test
#include <math.h>
#include <stdio.h>
#include "psmac_eq.h"

static int fails, checks;
static void check(int ok, const char *what, double got)
{
    checks++;
    if (!ok) {
        fails++;
    }
    printf("%s %s (%.3f)\n", ok ? "ok  " : "FAIL", what, got);
}
// a sine of f Hz at amplitude 8000 through e; the output's amplitude after it settles, in dB against the input
static double gain_db(struct eq *e, double f)
{
    double peak = 0;
    for (int n = 0; n < 48000; n++) {
        int32_t l = (int32_t)(8000 * sin(2 * M_PI * f * n / 48000)), r = l;
        eq_frame(e, &l, &r);
        if (n > 24000 && fabs((double)l) > peak) {
            peak = fabs((double)l);
        }
    }
    return 20 * log10(peak / 8000);
}
int main(void)
{
    static struct eq e;
    int8_t g[EQ_BANDS] = { 0 };
    for (double x = -3; x <= 3; x += 0.37) {
        if (fabs(eq_sin(x) - sin(x)) > 1e-9 || fabs(eq_cos(x) - cos(x)) > 1e-9) {
            check(0, "sin/cos", x);
        }
    }
    check(fabs(eq_pow10(0.3) - pow(10, 0.3)) < 1e-9 && fabs(eq_pow10(-0.6) - pow(10, -0.6)) < 1e-9, "pow10", eq_pow10(0.3));
    check(fabs(eq_log10(0.01f) + 2) < 0.002 && fabs(eq_log10(0.5f) - log10(0.5)) < 0.002, "log10", eq_log10(0.5f));
    eq_init(&e, 48000);
    eq_set(&e, 1, g, 0);
    check(fabs(gain_db(&e, 1000)) < 0.05, "flat: 1 kHz unchanged", gain_db(&e, 1000));
    g[5] = 120;
    eq_init(&e, 48000);
    eq_set(&e, 1, g, 0);
    check(fabs(gain_db(&e, 1000) - 12) < 0.3, "1 kHz +12 dB: 1 kHz up 12 dB", gain_db(&e, 1000));
    check(fabs(gain_db(&e, 100)) < 0.5, "1 kHz +12 dB: 100 Hz about unchanged", gain_db(&e, 100));
    check(fabs(gain_db(&e, 10000)) < 0.5, "1 kHz +12 dB: 10 kHz about unchanged", gain_db(&e, 10000));
    g[5] = 0;
    g[0] = -120;
    eq_init(&e, 48000);
    eq_set(&e, 1, g, 0);
    check(gain_db(&e, 31.25) < -11, "31 Hz -12 dB", gain_db(&e, 31.25));
    g[0] = 0;
    eq_init(&e, 48000);
    eq_set(&e, 1, g, -60);
    check(fabs(gain_db(&e, 440) + 6) < 0.1, "preamp -6 dB", gain_db(&e, 440));
    eq_init(&e, 48000);
    eq_set(&e, 0, g, -60);
    check(fabs(gain_db(&e, 440)) < 0.05, "off: unchanged", gain_db(&e, 440));
    g[9] = 120;
    eq_init(&e, 44100);
    eq_set(&e, 1, g, 0);
    double d = 0;
    for (int n = 0; n < 44100; n++) {
        int32_t l = (int32_t)(8000 * sin(2 * M_PI * 15000.0 * n / 44100)), r = l;
        eq_frame(&e, &l, &r);
        if (n > 22050 && fabs((double)l) > d) {
            d = fabs((double)l);
        }
    }
    check(20 * log10(d / 8000) > 8 && d < 2e9, "44.1 kHz: 16 kHz band boosts 15 kHz, stable", 20 * log10(d / 8000));
    // the meters: a 250 Hz tone lights band 3 more than band 7
    eq_init(&e, 48000);
    e.meters = 1;
    gain_db(&e, 250);
    check(eq_level(&e, 3) > 200 && eq_level(&e, 7) < eq_level(&e, 3) - 60, "meters: 250 Hz in band 3",
          eq_level(&e, 3) - eq_level(&e, 7));
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
