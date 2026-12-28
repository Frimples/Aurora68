# Aurora68 CR85 for Raspberry Pi 4B

[Binary ZIP](https://github.com/Frimples/Aurora68/releases/download/cr85/Aurora68-Pi4-CR85.zip) | [HDMI-only Solo setup](https://github.com/Frimples/Aurora68/blob/cr85/pi4/cr85/SOLO.md) | [All assets](https://github.com/Frimples/Aurora68/releases/tag/cr85) | [CR84](https://github.com/Frimples/Aurora68/releases/tag/cr84)

Experimental upgrade for existing Aurora68 cards, based on [v0.23](https://github.com/farsonic/Aurora68/commit/a54e8b095a4f37b9d12f4ef853ca81b4cef63078). QEMU tested. Physical confirmation is pending. Supply your own Macintosh IIci ROM and system software. Neither download contains Apple software or disk images.

## Choose one download

* **Aurora68-Pi4-CR85.zip** includes a bootable kernel file (build `0bd184d8`) and the single-screen Aurora68 declaration ROM. Start here for an HDMI-only Pi 4. The kernel looks for Bluetooth firmware in the existing Aurora68 setup. It does not embed a Broadcom patch. USB input is recommended for this test.
* **Aurora68-Pi4-CR85-Embedded-Kit.zip** recreates the SE test kernel (build `a6788995`) using the original pinned Bluetooth firmware supplied separately. Extract the kit and run `python3 assemble.py --fetch` or `python3 assemble.py --hcd /path/to/BCM4345C0.hcd`. Windows users can use `py -3`. Both methods check the patch and final kernel hashes. Keep the two downloads in separate folders because both use the filename `cr85.img`.

## What changed

CR84 skipped early card discovery on the Pi 4. A container without a declaration ROM could therefore leave slot 9 empty even with the right file at the root. CR85 initializes EMMC2 early and searches the FAT16 or FAT32 root. The Pi 4 selects a compatible declaration ROM for the display setup. Existing containers with pinned disks keep their ROM preference.

Automatic discovery checks up to four image slots and prioritizes boot candidates. Use a flat HFS System image of at least 1 MiB. Recognized extensions include .img, .dsk, .hda, .hfv and .image. Discovered images are read-only. Explicit direct/work mappings keep their validated write path. Invalid fixed locations stop that path without switching to automatic discovery.

A writable boot volume gets an initial `aurora68.log`. Set `mac.logsave=10` for ten-second updates or `mac.logsave=0` to disable automatic saves. `mac.card=ro` prevents log writes and `mac.card=off` disables the card. Losing access before the card service starts can prevent a log.

## Existing Macintosh SE with Classic PiStorm and SE-10

Power down and back up the card. Keep your previous kernel, configuration, container, declaration ROMs, disk mappings and SE-10 firmware. Copy only the new kernel file to the root. Change the active Pi 4 kernel line to `kernel=cr85.img`. Keep your existing SE command line, even if it includes `mac.board=solo`. CR85 also recognizes `mac.board=se` on Pi 4B using the same CR guest chipset and SE hardware path. The Solo guide's single-screen settings are for a standalone Pi. To roll back, power down and restore the previous kernel selection.

## Verification

QEMU reproduced CR84's missing-ROM warning with the drivers only on the FAT volume. CR85 reached Finder with the standalone and SE layouts. The SE direct configuration verified System and Applications writes. Automatic discovery skipped a rollback kernel and a blank file. The virtual card kept all original file hashes. A cross-linked log entry was refused without changing the media. Pi 3B and Zero 2 W startup checks retained the old path. Zero 2 W used a 512 MiB Pi 3A+ model and Zero 2 W device tree. QEMU shares the virtual SD controller with the Wi-Fi probe, so simulation suppresses that probe. Wi-Fi, Bluetooth and physical SE timing still need hardware validation.

## Build from source

Use Linux with Git, patch, Python 3, CMake, GNU Make, xxd, gzip, AArch64 Linux GNU GCC/G++ 13, PowerPC Linux GNU GCC and matching binutils on PATH. The build creates a new output directory outside the checkout. The intermediate Emu68 binary lacks the CR85 overlay.

```sh
git clone --branch cr85 --recurse-submodules https://github.com/Frimples/Aurora68.git
cd Aurora68
bash pi4/cr85/build.sh --external ../out-cr85
sha256sum ../out-cr85/cr85/cr85.img
```

To reproduce the SE build, replace `--external` with the path to [BCM4345C0.hcd](https://github.com/RPi-Distro/bluez-firmware/blob/6851250bf9d51ff50e3c5b2cf2111e2419d4335b/broadcom/BCM4345C0.hcd) and choose a fresh output directory. The build pins the original dates and base version. Other compilers may produce different hashes. The Solo declaration ROM is `mac/build/psmac.declrom` from this source tree. Rebuild it with `make -C mac build/psmac.declrom` using m68k-linux-gnu binutils.

This release retains upstream notices, including [Emu68's license](https://github.com/Frimples/Aurora68/blob/cr85/emu68/LICENSE) and [GPL-2.0](https://github.com/Frimples/Aurora68/blob/cr85/pi4/cr85/GPL-2.txt). Thanks to the Aurora68, Emu68 and PiStorm contributors.
