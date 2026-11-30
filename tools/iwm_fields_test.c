// SPDX-License-Identifier: MPL-2.0
// iwm_fields_test.c - the field decoder of psmac_board_se.c (docs/08 item 167) on the host: address and data fields
// made here, whole, with a nibble lost, with a nibble that is no code, with a wrong checksum, with a late nibble.
// Built and run by tools/iwm_write_test.sh.
#include <stdint.h>
#include <stdio.h>
uint64_t psmac_fault_pc = 0x4086e2c2;
#include "iwm_fd_block.h"
static uint32_t kept;
static void iwm_rg_keep(uint64_t t, uint32_t gap_ns, uint32_t pc, uint32_t where)
{
    (void)t; (void)gap_ns; (void)pc; (void)where;
    kept++;
}
static uint64_t now = 1000;
static int fails, checks;
static void nib(uint32_t v, uint32_t iv_ns)
{
    now += iv_ns;
    iwm_fd_nibble(v, now, iv_ns);
}
static void addr(int track, int sector, int side, int fmt, int ck_xor, int drop, int badcode)
{
    uint8_t f[5] = { (uint8_t)track, (uint8_t)sector, (uint8_t)side, (uint8_t)fmt,
                     (uint8_t)((track ^ sector ^ side ^ fmt ^ ck_xor) & 63) };
    nib(0xff, 20000); nib(0xd5, 16000); nib(0xaa, 16000); nib(0x96, 16000);
    for (int j = 0; j < 5; j++) {
        if (j == drop) continue;
        nib(j == badcode ? 0x81 : iwm_gcr62[f[j]], 16000);
    }
    nib(0xde, 16000); nib(0xaa, 16000); nib(0xff, 16000);
}
static void data(int drop, int badcode, int late)
{
    nib(0xd5, 16000); nib(0xaa, 16000); nib(0xad, 16000);
    for (int j = 0; j < IWM_FD_DATA; j++) {
        if (j == drop) continue;
        nib(j == badcode ? 0x80 : iwm_gcr62[(j * 7) & 63], j == late ? 34000 : 16000);
    }
    nib(0xde, 16000); nib(0xaa, 16000); nib(0xff, 16000);
}
#define CHECK(what, got, want) do { checks++; if ((got) != (want)) { fails++; \
    printf("FAIL %s: %u, expected %u\n", what, (unsigned)(got), (unsigned)(want)); } } while (0)
int main(void)
{
    for (int s = 0; s < 12; s++) { addr(5, s, 0x20, 0x22, 0, -1, -1); data(-1, -1, -1); }
    CHECK("address marks", iwm_fd.a_marks, 12); CHECK("good address fields", iwm_fd.a_ok, 12);
    CHECK("data marks", iwm_fd.d_marks, 12); CHECK("whole data fields", iwm_fd.d_ok, 12);
    addr(5, 1, 0, 0x22, 3, -1, -1);  CHECK("bad checksum", iwm_fd.a_ck, 1);
    addr(5, 1, 0, 0x22, 0, 2, -1);   CHECK("address end marks out of place", iwm_fd.a_end, 1);
    addr(5, 1, 0, 0x22, 0, -1, 1);   CHECK("address no code", iwm_fd.a_inv, 1);
    CHECK("bad address fields kept", iwm_fd.bad_n, 3);
    data(300, -1, -1);               CHECK("data ended early", iwm_fd.d_early, 1);
    CHECK("early position", iwm_fd.early_pos[0], IWM_FD_DATA - 1);
    data(-1, 400, -1);               CHECK("data with a nibble that is no code", iwm_fd.d_inv, 1);
    CHECK("such nibbles", iwm_fd.d_inv_n, 1);
    data(-1, -1, 500);               CHECK("data with a late nibble", iwm_fd.d_long, 1);
    CHECK("late nibbles kept", kept, 1); CHECK("whole data fields after", iwm_fd.d_ok, 13);
    nib(0xd5, 16000); nib(0xaa, 16000); nib(0xad, 16000); nib(0x96, 16000); nib(0x96, 500000);
    CHECK("data field left", iwm_fd.d_left, 1);
    addr(7, 3, 0, 0x22, 0, -1, -1);  CHECK("good address fields at the end", iwm_fd.a_ok, 13);
    printf("iwm field decoder: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
