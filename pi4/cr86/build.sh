#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
# Reproduce the base kernel build date in the bus check.
export SOURCE_DATE_EPOCH=1797197685
here=$(cd "$(dirname "$0")" && pwd)
python3 "$here/prepare.py" "$1" "$2"
cd "$2"
cmake -S kernel/emu68 -B build -G 'Unix Makefiles' \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/kernel/emu68/toolchains/aarch64-linux-gnu-13.cmake" \
  -DTARGET=raspi64 -DVARIANT=psmac -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build -j 6
# PiNet reports the CR86 overlay date, separately from the base build.
export SOURCE_DATE_EPOCH=1798416000
python3 cr86/compile.py
