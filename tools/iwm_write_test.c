// SPDX-License-Identifier: MPL-2.0
//
// iwm_write_test.c - the SE board's counters of the IWM in write mode (emu68/src/psmac/psmac_board_se.c, iwm_w_*,
// docs/08 item 153) on the host, against a model of the chip: a byte leaves the shift register every 16 us, the
// write buffer holds one more, and the underrun bit (handshake bit 6) clears when the shifter finishes with the
// buffer empty. The driver is the IIci ROM's write loop reduced to its bus cycles: some work, polls of the
// handshake register until bit 7, a data write. Run by `make -C mac check` through tools/iwm_write_test.sh.
#include <stdint.h>
#include <stdio.h>
static uint64_t sim_t;                      // ticks of a 19.2 MHz counter
static inline uint64_t asc_now(void) { return sim_t; }
static inline uint64_t asc_hz(void) { return 19200000; }
static uint32_t ticks_ns(uint64_t t) { return (uint32_t)(t * 1000000000ull / asc_hz()); }
volatile uint32_t psmac_iwm_req_wait_ns; volatile uint8_t psmac_iwm_req_errand;
const char *psmac_errand_name(int e) { return e == 2 ? "the speaker's halves" : "the service loop"; }
#include "iwm_w_block.h"                  // the write counters, cut from psmac_board_se.c by iwm_write_test.sh

static void us(double u) { sim_t += (uint64_t)(u * 19.2); }
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } else checks++; } while (0)
static int checks;
// a model of the IWM writing: a byte leaves the shifter every 16 us; the buffer holds one
static double chip_empty_at;   // when the buffer becomes empty (us)
static double now_us(void) { return sim_t / 19.2; }
static int buffer_full;
static int underrun;
static void chip_update(void)
{
    for (;;) {
        if (buffer_full && now_us() >= chip_empty_at) { buffer_full = 0; chip_empty_at += 16; continue; }   // into the shifter
        if (!buffer_full && now_us() >= chip_empty_at) underrun = 1;   // the shifter finished with nothing to take
        break;
    }
}
static uint32_t poll(double cost) { us(cost); chip_update(); uint32_t r = (buffer_full ? 0 : 0x80) | (underrun ? 0 : 0x40); iwm_w_poll_done(r, sim_t - (uint64_t)(cost * 19.2)); return r; }
static void datawrite(double cost) { uint64_t t0 = sim_t; us(cost); chip_update(); iwm_w_data(t0); if (!buffer_full) { if (now_us() > chip_empty_at) chip_empty_at = now_us(); buffer_full = 1; } }
// one sector: n bytes, each costing work_us of the driver's own time plus polls of poll_us; 'slow' every k-th byte
static void sector(int n, double work_us, double poll_us, int slow_every, double slow_us)
{
    chip_empty_at = now_us() + 16; buffer_full = 0; underrun = 0;   // the shifter busy with the sync byte
    for (int i = 0; i < n; i++) {
        us(work_us);
        if (slow_every && i % slow_every == slow_every - 1) us(slow_us);
        while (!(poll(poll_us) & 0x80)) ;
        datawrite(poll_us);
    }
    us(2000);                                 // the gap after a sector
}
int main(void)
{
    // 1. a fast driver: 4 us of work a byte, 1.5 us a cycle: always waiting for the chip, no underrun
    sector(700, 1.0, 1.5, 0, 0);
    CHECK(iwm_w.bytes == 700, "bytes %u", iwm_w.bytes);
    CHECK(iwm_w.underrun == 0, "underrun %u", iwm_w.underrun);
    CHECK(iwm_w.unpolled == 0 && iwm_w.ignored == 0, "unpolled %u ignored %u", iwm_w.unpolled, iwm_w.ignored);
    CHECK(iwm_w.slack > 600, "slack %u", iwm_w.slack);
    CHECK(iwm_w.late == 0, "late %u", iwm_w.late);
    CHECK(iwm_w_work_max < 8000, "work max %u", iwm_w_work_max);
    // 2. a sector with one 40 us hold-up every 100 bytes: late bytes, the chip runs dry, the run counts as bad
    uint32_t r0 = iwm_w.runs_bad;
    sector(700, 1.0, 1.5, 100, 40.0);
    CHECK(iwm_w.late >= 6, "late %u", iwm_w.late);
    CHECK(iwm_w.underrun > 0, "underrun %u", iwm_w.underrun);
    CHECK(iwm_w_work_max >= 40000, "work max %u", iwm_w_work_max);
    // the first sector's run is closed when the second starts; the second's at the third
    sector(10, 1.0, 1.5, 0, 0);
    CHECK(iwm_w.runs == 2, "runs %u", iwm_w.runs);
    CHECK(iwm_w.runs_bad - r0 == 1, "bad runs %u", iwm_w.runs_bad - r0);
    // 3. an unpolled write and one after a poll that said full
    uint32_t u0 = iwm_w.unpolled, i0 = iwm_w.ignored;
    us(5); datawrite(1); us(5); datawrite(1);
    us(1); poll(0.5); buffer_full = 1; chip_empty_at = now_us() + 10; poll(0.5); datawrite(1);
    CHECK(iwm_w.unpolled - u0 >= 1, "unpolled %u", iwm_w.unpolled - u0);
    CHECK(iwm_w.ignored - i0 == 1, "ignored %u", iwm_w.ignored - i0);
    // 4. the histogram adds up to the bytes after the first of each run
    uint32_t h = 0; for (int k = 0; k < IWM_W_HIST; k++) h += iwm_w.hist[k];
    CHECK(h > 0 && h < iwm_w.bytes, "hist %u bytes %u", h, iwm_w.bytes);
    // 5. the wait behind the service core at the longest byte is reported
    iwm_w_work_max = 0; psmac_iwm_req_errand = 2; psmac_iwm_req_wait_ns = 30000;
    sector(3, 1.0, 1.5, 2, 30.0);
    CHECK(iwm_w_wait_max == 30000 && iwm_w_wait_errand == 2, "wait %u errand %u", iwm_w_wait_max, iwm_w_wait_errand);
    printf("iwm write counters: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
