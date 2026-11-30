#!/bin/bash
# Build the Aurora68 release zip: tools/mkrelease.sh VERSION   -> dist/Aurora68-VERSION.zip
#
# What goes in (see release/READ-ME-FIRST.txt for the user's view): the kernel from the psmac
# build, the boot files from release/, both declaration ROMs and every Macintosh binary from
# mac/build (built fresh), the container tool, an HFS image with the Macintosh files already on
# it, the release notes, the licences and a checksum list. Nothing Apple's: no ROM, no system
# software; the user adds the ROM with make-container.py.
set -e
cd "$(dirname "$0")/.."
V=${1:?version, e.g. 0.1}
OUT=dist/Aurora68-$V; rm -rf "$OUT" "$OUT.zip"; mkdir -p "$OUT/Mac" "$OUT/LICENSES"

echo "== kernel"
[ -d psmac-build ] || cmake -S emu68 -B psmac-build -DCMAKE_TOOLCHAIN_FILE=emu68/toolchains/aarch64-linux-gnu-13.cmake \
      -DTARGET=raspi64 -DVARIANT=psmac -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build psmac-build -j4 > /dev/null
gunzip -kf psmac-build/Emu68.img.gz
# kernel8.img goes on the card gzip-compressed, 1 MB instead of 5: the Pi firmware recognises a
# gzip archive by its first bytes and inflates a 64-bit kernel itself (config.txt documentation,
# arm_64bit), as upstream Emu68's own Emu68-pistorm.gz on every Pi 3 PiStorm (docs/08 item 50)
cp psmac-build/Emu68.img.gz "$OUT/kernel8.img"

echo "== Macintosh side"
make -C mac > /dev/null
cp mac/build/psmac.declrom "$OUT/aurora68.declrom"
cp mac/build/psmac_wifi.declrom "$OUT/aurora68-wifionly.declrom"
cp mac/build/psmac_wifi_video.declrom "$OUT/aurora68-wifi.declrom"       # screen + WiFi network, no wired Ethernet: the bench and Pis without Ethernet
cp mac/build/psmac-se.declrom "$OUT/aurora68-se.declrom"           # the SE's two screens at any HDMI size (the kernel rewrites it)
for f in mac/build/psmac-*x*.declrom; do cp "$f" "$OUT/aurora68-${f#mac/build/psmac-}"; done   # one per screen size (aurora68-1024x768.declrom ...),
                                                         # and each with the WiFi as the only network card (aurora68-wifi-1024x768.declrom ...)
# the programs in their folders (21 November 2026: Mac/Aurora68/Aurora68 Play, Display, Network, System,
# Extensions (to install); docs/09 "The programs and their folders"), as MacBinary files
# Lagoon (network shares on the desktop, a separate GPL-2.0-only program, github.com/farsonic/Lagoon) goes on
# too when it has been built beside this repository (LAGOON=its build/mac folder; LAGOON= leaves it out)
LAGOON=${LAGOON-../lagoon/build/mac}
if [ -n "$LAGOON" ] && [ -f "$LAGOON/Lagoon.bin" ] && [ -f "$LAGOON/LagoonEtherTalk.bin" ]; then
  LAGOON_OPT="--lagoon $LAGOON"; echo "Lagoon from $LAGOON"
else
  LAGOON_OPT=""; echo "Lagoon: not built ($LAGOON), left out"
fi
python3 tools/mac/aurora68-layout.py stage "$OUT/Mac" --build mac/build $LAGOON_OPT
# an HFS disk image (4 MB) with the same folders on it, in the card's root: the kernel mounts it beside the
# user's own startup disk as the volume "Aurora68" (it has no System, and images named Aurora68* are taken
# after the user's, psmac_card.c image_scan). Emulators and Disk Copy open it too. hfsutils keeps its
# current volume in $HOME/.hcwd, shared by every hfsutils process of the user: a HOME of our own
IMG="$OUT/Aurora68-Apps.img"
dd if=/dev/zero of="$IMG" bs=1k count=4096 status=none
HFSHOME=$(mktemp -d)
HOME=$HFSHOME hformat -l "Aurora68" "$IMG" > /dev/null
HOME=$HFSHOME hcopy -t release/READ-ME-FIRST.txt ":Read Me"
HOME=$HFSHOME humount
rm -f "$HFSHOME/.hcwd"; rmdir "$HFSHOME"
python3 tools/mac/aurora68-layout.py disk "$IMG" --build mac/build $LAGOON_OPT

echo "== boot files, notes, licences"
cp release/config.txt release/cmdline.txt release/aurora68-display.txt release/READ-ME-FIRST.txt "$OUT/"
cp tools/mkcontainer.py "$OUT/make-container.py"
cp tools/get-firmware.sh "$OUT/get-firmware.sh"      # the Pi's boot files and every board's WiFi/Bluetooth firmware, fetched and checked
mkdir -p "$OUT/patches"; cp rom/patches/iici-368CADFE.delta.json "$OUT/patches/"   # make-container.py patches a stock ROM with this (no assembler needed)
cp tools/rompatch.py "$OUT/rompatch.py"; cp rom/patches/iici.json "$OUT/patches/"     # the source of that delta, for the record
cp RELEASE-NOTES.md "$OUT/"
# Debian m68k for mac.linux= (docs/27): the scripts that build vmlinux and debian.img on a Mac with Docker; no kernel
# or disk image of ours goes in (each user builds their own, with their own root password)
mkdir -p "$OUT/linux/patches"; cp tools/linux/Dockerfile tools/linux/aurora68.config tools/linux/*.sh "$OUT/linux/"
cp tools/linux/patches/*.patch "$OUT/linux/patches/"
cp emu68/LICENSE "$OUT/LICENSES/Emu68-and-Aurora68-MPL-2.0.txt"
cp emu68/src/alice/../../COPYING "$OUT/LICENSES/Alice68-modules-GPL-2.0.txt" 2>/dev/null || \
  curl -sSf https://www.gnu.org/licenses/old-licenses/gpl-2.0.txt -o "$OUT/LICENSES/Alice68-modules-GPL-2.0.txt" 2>/dev/null || \
  echo "The Alice68 service modules (emu68/src/alice) are GPL-2.0-only; see https://www.gnu.org/licenses/old-licenses/gpl-2.0.html" > "$OUT/LICENSES/Alice68-modules-GPL-2.0.txt"
(cd "$OUT" && { sha256sum kernel8.img *.declrom *.txt *.py *.sh Aurora68-Apps.img; find Mac linux -type f -print0 | sort -z | xargs -0 sha256sum; } > SHA256SUMS)
(cd dist && zip -qr "Aurora68-$V.zip" "Aurora68-$V")
ls -la "dist/Aurora68-$V.zip"; unzip -l "dist/Aurora68-$V.zip" | tail -1
