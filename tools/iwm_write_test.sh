#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# iwm_write_test.sh [BUILD_DIR] - the IWM write counters of psmac_board_se.c (docs/08 item 153) on the host: the
# block from "#define IWM_W_HIST" to iwm_access is cut out of the kernel's source and compiled with a model of the
# chip and of the ROM's write loop (tools/iwm_write_test.c). Run by `make -C mac check`.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/mac/build}
mkdir -p "$B"
sed -n '/^#define IWM_W_HIST/,/^static uint32_t iwm_access(/p' "$ROOT/emu68/src/psmac/psmac_board_se.c" \
    | sed '$d' | grep -v '^static uint32_t ticks_ns(uint64_t t);$' > "$B/iwm_w_block.h"
cc -std=c99 -O1 -Wall -Wextra -Werror -Wno-unused-function -I "$B" -o "$B/iwm_write_test" "$ROOT/tools/iwm_write_test.c"
"$B/iwm_write_test"
# the field decoder (docs/08 item 167): from its code table to the "#define IWM_W_HIST" behind it
sed -n '/^static const uint8_t iwm_gcr62\[64\]/,/^#define IWM_W_HIST/p' "$ROOT/emu68/src/psmac/psmac_board_se.c" \
    | sed '$d' > "$B/iwm_fd_block.h"
cc -std=c99 -O1 -Wall -Wextra -Werror -Wno-unused-function -I "$B" -o "$B/iwm_fields_test" "$ROOT/tools/iwm_fields_test.c"
"$B/iwm_fields_test"
