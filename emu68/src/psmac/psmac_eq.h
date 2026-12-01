// SPDX-License-Identifier: MPL-2.0
//
// psmac_eq.h - Aurora68 Play's graphic equaliser, run by the sound card on core 1 (docs/09 "The equaliser").
// Ten peaking filters an octave apart (31 Hz to 16 kHz, Q 1.41, the Audio EQ Cookbook's biquads), each -12 to
// +12 dB, and a preamp, on Play's stream and the video card's sound at the output's rate; the Sound Manager's
// sound is left alone. Ten band-pass filters beside them measure what comes out, for the window's meters.
// Plain C without the kernel, so that tools/eq_test.c runs it on the PC.
#ifndef PSMAC_EQ_H
#define PSMAC_EQ_H
#include <stdint.h>

#define EQ_BANDS 10
#define EQ_PI 3.14159265358979323846

struct eq_bq {
    double b0, b1, b2, a1, a2;
};
struct eq {
    int on;                                     // filters applied
    int meters;                                 // levels measured
    uint32_t rate;                              // the output's rate, Hz
    int gain[EQ_BANDS];                         // tenths of a dB
    int pre;                                    // tenths of a dB
    double pre_lin;
    struct eq_bq bq[EQ_BANDS];
    int flat[EQ_BANDS];                         // a band at 0 dB is skipped
    double z1[EQ_BANDS][2], z2[EQ_BANDS][2];
    struct eq_bq an[EQ_BANDS];
    double y1[EQ_BANDS], y2[EQ_BANDS], x1, x2;
    float env[EQ_BANDS];                        // each band's peak, with a slow fall
    float fall;                                 // the fall per sample
};

static const double eq_freq[EQ_BANDS] = { 31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };

// sin, cos and powers of ten without a maths library (the kernel has none)
static inline double eq_sin(double x)
{
    while (x > EQ_PI) {
        x -= 2 * EQ_PI;
    }
    while (x < -EQ_PI) {
        x += 2 * EQ_PI;
    }
    double t = x, s = x, x2 = x * x;
    for (int n = 1; n < 12; n++) {
        t = -t * x2 / ((2 * n) * (2 * n + 1));
        s += t;
    }
    return s;
}
static inline double eq_cos(double x) { return eq_sin(x + EQ_PI / 2); }
static inline double eq_exp(double x)
{
    int halvings = 0;
    while (x > 0.5 || x < -0.5) {
        x /= 2;
        halvings++;
    }
    double t = 1, s = 1;
    for (int n = 1; n < 14; n++) {
        t = t * x / n;
        s += t;
    }
    while (halvings--) {
        s *= s;
    }
    return s;
}
static inline double eq_pow10(double x) { return eq_exp(x * 2.302585092994046); }
// log10 for the meters: the float's exponent and a short series for its mantissa, good to a tenth of a dB
static inline float eq_log10(float v)
{
    union { float f; uint32_t u; } c = { v };
    if (v <= 0) {
        return -10;
    }
    int e = (int)((c.u >> 23) & 0xff) - 127;
    c.u = (c.u & 0x007fffffu) | 0x3f800000u;     // the mantissa, 1 to 2
    float m = c.f, y = (m - 1) / (m + 1), y2 = y * y;
    float ln = 2 * y * (1 + y2 / 3 + y2 * y2 / 5 + y2 * y2 * y2 / 7);
    return (e * 0.6931472f + ln) * 0.4342945f;
}

// one band's peaking filter for a gain in dB
static inline void eq_peak(struct eq_bq *q, double f, double rate, double db)
{
    double a = eq_pow10(db / 40), w = 2 * EQ_PI * f / rate, cw = eq_cos(w), al = eq_sin(w) / (2 * 1.41);
    double a0 = 1 + al / a;
    q->b0 = (1 + al * a) / a0;
    q->b1 = -2 * cw / a0;
    q->b2 = (1 - al * a) / a0;
    q->a1 = -2 * cw / a0;
    q->a2 = (1 - al / a) / a0;
}
// one band's band-pass for the meters (0 dB at its centre)
static inline void eq_bandpass(struct eq_bq *q, double f, double rate)
{
    double w = 2 * EQ_PI * f / rate, cw = eq_cos(w), al = eq_sin(w) / (2 * 2.0);
    double a0 = 1 + al;
    q->b0 = al / a0;
    q->b1 = 0;
    q->b2 = -al / a0;
    q->a1 = -2 * cw / a0;
    q->a2 = (1 - al) / a0;
}
static inline void eq_init(struct eq *e, uint32_t rate)
{
    for (int i = 0; i < EQ_BANDS; i++) {
        e->gain[i] = 0;
        e->flat[i] = 1;
        e->z1[i][0] = e->z1[i][1] = e->z2[i][0] = e->z2[i][1] = 0;
        e->y1[i] = e->y2[i] = 0;
        e->env[i] = 0;
        // a band above the output's Nyquist frequency is left out
        if (eq_freq[i] < rate * 0.45) {
            eq_bandpass(&e->an[i], eq_freq[i], rate);
        } else {
            e->an[i].b0 = e->an[i].b1 = e->an[i].b2 = e->an[i].a1 = e->an[i].a2 = 0;
        }
    }
    e->x1 = e->x2 = 0;
    e->on = 0;
    e->meters = 0;
    e->rate = rate;
    e->pre = 0;
    e->pre_lin = 1;
    e->fall = 1.0f - 6.0f / rate;               // a peak falls by about 1/e in a sixth of a second
}
// new settings: gains and the preamp in tenths of a dB, each limited to -12..+12 dB
static inline void eq_set(struct eq *e, int on, const int8_t *gain, int pre)
{
    for (int i = 0; i < EQ_BANDS; i++) {
        int g = gain[i];
        if (g > 120) {
            g = 120;
        }
        if (g < -120) {
            g = -120;
        }
        if (g != e->gain[i] || e->flat[i] != (g == 0)) {
            e->gain[i] = g;
            e->flat[i] = g == 0 || eq_freq[i] >= e->rate * 0.45;
            if (!e->flat[i]) {
                eq_peak(&e->bq[i], eq_freq[i], e->rate, g / 10.0);
            }
        }
    }
    if (pre > 120) {
        pre = 120;
    }
    if (pre < -120) {
        pre = -120;
    }
    e->pre = pre;
    e->pre_lin = eq_pow10(pre / 200.0);
    if (on && !e->on) {
        for (int i = 0; i < EQ_BANDS; i++) {
            e->z1[i][0] = e->z1[i][1] = e->z2[i][0] = e->z2[i][1] = 0;
        }
    }
    e->on = on;
}
// one frame, in place
static inline void eq_frame(struct eq *e, int32_t *l, int32_t *r)
{
    if (e->on) {
        double v[2] = { *l * e->pre_lin, *r * e->pre_lin };
        for (int i = 0; i < EQ_BANDS; i++) {
            if (e->flat[i]) {
                continue;
            }
            const struct eq_bq *q = &e->bq[i];
            for (int c = 0; c < 2; c++) {          // transposed direct form II
                double x = v[c], y = q->b0 * x + e->z1[i][c];
                e->z1[i][c] = q->b1 * x - q->a1 * y + e->z2[i][c];
                e->z2[i][c] = q->b2 * x - q->a2 * y;
                v[c] = y;
            }
        }
        *l = (int32_t)(v[0] < -2e9 ? -2e9 : v[0] > 2e9 ? 2e9 : v[0]);
        *r = (int32_t)(v[1] < -2e9 ? -2e9 : v[1] > 2e9 ? 2e9 : v[1]);
    }
    if (e->meters) {
        double x = (*l + *r) * 0.5;
        for (int i = 0; i < EQ_BANDS; i++) {
            const struct eq_bq *q = &e->an[i];
            double y = q->b0 * x + q->b2 * e->x2 - q->a1 * e->y1[i] - q->a2 * e->y2[i];
            e->y2[i] = e->y1[i];
            e->y1[i] = y;
            float a = (float)(y < 0 ? -y : y);
            e->env[i] = a > e->env[i] ? a : e->env[i] * e->fall;
        }
        e->x2 = e->x1;
        e->x1 = x;
    }
}
// a band's level for the meters, 0 (-60 dB of full scale or less) to 255 (full scale)
static inline uint8_t eq_level(const struct eq *e, int i)
{
    float v = e->env[i] / 32768.0f;
    if (v < 0.001f) {
        return 0;
    }
    float db = 20 * eq_log10(v);
    if (db >= 0) {
        return 255;
    }
    return (uint8_t)((db + 60) * 255 / 60);
}
#endif
