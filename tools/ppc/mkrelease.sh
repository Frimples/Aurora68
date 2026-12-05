#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
#
# Build the AuroraPPC release zip: tools/ppc/mkrelease.sh VERSION   -> dist/AuroraPPC-VERSION.zip
#
# The sibling of tools/mkrelease.sh (Aurora68's), for the Power Macintosh on a Pi alone (mac.cpu=ppc
# mac.board=solo), and as close to it as the machine allows: the same kernel8.img (one kernel is both
# machines; cmdline.txt chooses), config.txt and cmdline.txt from release/ppc/, Aurora68's own
# get-firmware.sh and make-container.py, a READ-ME-FIRST.txt, and an empty aurorappc-nvram.bin for the
# Macintosh's settings. No declaration ROMs and no Macintosh-side programs: a Power Macintosh has no
# slot for Aurora68's card. Nothing of Apple's and nothing of Broadcom's: the user adds the ROM, and
# get-firmware.sh fetches the Pi's files onto the card. docs/ppc/05-kernel.md, section 10.
#   env: BUILD (the kernel's build tree, default build/psmac; built there if it is not)
set -e
cd "$(dirname "$0")/../.."
V=${1:?version, e.g. 0.1}
BUILD=${BUILD:-build/psmac}
OUT=dist/AuroraPPC-$V; rm -rf "$OUT" "$OUT.zip"; mkdir -p "$OUT/LICENSES"

echo "== kernel"
if [ ! -f "$BUILD/Emu68.img.gz" ]; then
  cmake -S "$PWD/emu68" -B "$PWD/$BUILD" -DCMAKE_TOOLCHAIN_FILE="$PWD/emu68/toolchains/aarch64-linux-gnu-13.cmake" \
        -DTARGET=raspi64 -DVARIANT=psmac -DCMAKE_BUILD_TYPE=Release > /dev/null
  cmake --build "$BUILD" -j4 > /dev/null
fi
# gzip-compressed, as Aurora68's: the Pi firmware inflates a 64-bit kernel itself
cp "$BUILD/Emu68.img.gz" "$OUT/kernel8.img"

echo "== boot files, tools, licences"
cp release/ppc/config.txt release/ppc/cmdline.txt release/ppc/READ-ME-FIRST.txt "$OUT/"
cp tools/mkcontainer.py "$OUT/make-container.py"
cp tools/get-firmware.sh "$OUT/get-firmware.sh"
# the Macintosh's NVRAM, parameter RAM and clock: the kernel writes into this file in place and never
# makes or grows a file itself (psmac_ppc_storage.cpp)
head -c 16384 /dev/zero > "$OUT/aurorappc-nvram.bin"
cp emu68/LICENSE "$OUT/LICENSES/Emu68-Aurora68-AuroraPPC-MPL-2.0.txt"
echo "The Alice68 service modules (emu68/src/alice) are GPL-2.0-only; see https://www.gnu.org/licenses/old-licenses/gpl-2.0.html" \
  > "$OUT/LICENSES/Alice68-modules-GPL-2.0.txt"
if command -v sha256sum > /dev/null 2>&1; then SHA=sha256sum; else SHA="shasum -a 256"; fi
(cd "$OUT" && $SHA kernel8.img *.txt *.py *.sh > SHA256SUMS)
(cd dist && zip -qr "AuroraPPC-$V.zip" "AuroraPPC-$V")
ls -la "dist/AuroraPPC-$V.zip"; unzip -l "dist/AuroraPPC-$V.zip" | tail -1
