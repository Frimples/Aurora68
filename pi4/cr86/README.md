# Aurora68 CR86 for Raspberry Pi 4B

[Binary ZIP](https://github.com/Frimples/Aurora68/releases/download/cr86/Aurora68-Pi4-CR86.zip) | [HDMI-only Solo setup](https://github.com/Frimples/Aurora68/blob/cr86/pi4/cr86/SOLO.md) | [All assets](https://github.com/Frimples/Aurora68/releases/tag/cr86) | [CR85](https://github.com/Frimples/Aurora68/releases/tag/cr85)

Experimental upgrade for existing Aurora68 cards, based on [v0.23](https://github.com/farsonic/Aurora68/commit/a54e8b095a4f37b9d12f4ef853ca81b4cef63078). QEMU tested. Physical confirmation is pending. Supply your own Macintosh IIci ROM and system software. The only supplied disk image is the Bluetooth tools volume.

## Which kernel to use

Use **cr86.img** from the top of the ZIP (build `4355bbdb`). This is the SE test build and supports HDMI-only Solo too. It contains the BCM4345C0 Bluetooth firmware. You can boot it without downloading a controller patch or running an installer. Copy only the files needed for your mode. The optional `external/cr86.img` (build `bca49f98`) relies on separately provided firmware. Both have the same filename.

Use wired input for the first boot. See [Bluetooth setup](https://github.com/Frimples/Aurora68/blob/cr86/pi4/cr86/BLUETOOTH.md) or `Bluetooth/BLUETOOTH.md` in the ZIP for the keyboard and mouse test. The folder includes a BT Tools disk, a MacBinary copy of the app and an optional settings helper. Pairing and reconnection still need testing on the Pi 4B.

The embedded [controller firmware](https://github.com/RPi-Distro/bluez-firmware/blob/adb4d55c8f193ff16ece74dd72fd6e8801632103/debian/firmware/broadcom/BCM4345C0.hcd) is supplied for use with Cypress integrated circuit products under the [Cypress agreement](https://github.com/RPi-Distro/bluez-firmware/blob/adb4d55c8f193ff16ece74dd72fd6e8801632103/debian/copyright#L119-L257). See `LICENSES/CYPRESS.txt` in the ZIP.

## What changed

CR85 could find a driverless Apple-partitioned System disk on a Pi 4B and still show a flashing floppy. It exposed the whole first image as SCSI ID 0. CR86 can present the classic HFS volume directly to the slot 9 PiDisk driver.

* Automatic discovery checks the root of a FAT16 or FAT32 boot partition for up to four images. Use at least 1 MiB and an extension of `.img`, `.dsk`, `.hda`, `.hfv` or `.image`.
* For an Apple partition map with 512-byte blocks, CR86 checks up to 256 entries, validates the HFS header and volume boundaries, and prefers the first classic HFS partition with Mac boot blocks. Each mapped image exposes one volume through PiDisk. A boot signature alone cannot guarantee a working System Folder.
* Images advertising a disk driver keep the legacy whole-disk route by default. For a known HFS System image, `mac.boot=image` overrides the driver preference. Explicit `mac.boot=scsi` or `mac.disks=scsi` keeps SCSI selection. `mac.image=SYSTEM71.HDA` selects a file by name if several exist. Substitute your actual filename.
* Flat HFS support and direct/work mappings are unchanged. New automatic volumes stay locked. Existing direct mappings retain verified writes. Do not copy another card's sector numbers.

A writable boot volume gets an initial `aurora68.log`. Set `mac.logsave=10` for ten-second updates or `mac.logsave=0` to disable automatic saves. `mac.card=ro` prevents log writes and `mac.card=off` disables the card. Losing access before the card service starts can prevent a log.

## Existing Macintosh SE with Classic PiStorm and SE-10

Power down and back up the card. Keep your previous kernel, configuration, container, declaration ROMs, disk mappings and SE-10 firmware. Copy only the new kernel file to the root. Change the active Pi 4 kernel line to `kernel=cr86.img`. Keep your existing SE command line, even if it includes `mac.board=solo`. CR86 also recognizes `mac.board=se` on Pi 4B using the same CR guest chipset and SE hardware path. The Solo guide's single-screen settings are for a standalone Pi. To roll back, power down and restore the previous kernel selection.

### SE clock and bus check

The Pi 4B SE transport checks for a 648 MHz PLLC source and programs GPCLK0 with divider 5, targeting 129.6 MHz. CR86 keeps that timing. This is a configured rate. The legacy bus check skips the CR live path, including when `mac.board=se` selects it. It cannot measure this clock. If you see a 230 MHz report, check the selected kernel and share only the redacted build header and clock line.

## Verification

The CR85 failure was reproduced in QEMU with a driverless partitioned System 7.1 disk. CR86 reached Finder in HDMI-only Solo and two-screen SE tests with flat and partitioned media. The multi-partition case selected the startup volume after a data partition. Direct mode verified System and Applications writes. Three SCSI controls read block 0 at ID 0. A complete startup via a working on-disk SCSI driver remains untested.

Pi 3B reached Finder with explicit image boot. Pi 3B and Zero 2 W startup checks matched CR85. Zero 2 W used the Pi 3A+ model with a Zero 2 W device tree. No physical Pi 4B test has been performed for this release. QEMU cannot validate the board clock or physical I/O timing.

To run the 28 partition reader checks from the repository root, use `cc -std=c11 -Wall -Wextra -Werror -Ipi4/cr86/src pi4/cr86/tests/testmap.c -o /tmp/cr86-testmap && /tmp/cr86-testmap`.

## Build from source

The example builds the external variant. Use Linux with Git, patch, Python 3, CMake, GNU Make, xxd, gzip, AArch64 Linux GNU GCC/G++ 13, PowerPC Linux GNU GCC and matching binutils on PATH. The build creates a new output directory outside the checkout. The intermediate Emu68 binary lacks the CR86 overlay.

```sh
git clone --branch cr86 --recurse-submodules https://github.com/Frimples/Aurora68.git
cd Aurora68
bash pi4/cr86/build.sh --external ../out-cr86
sha256sum ../out-cr86/cr86/cr86.img
```

To reproduce the default embedded build, replace `--external` with the path to [BCM4345C0.hcd](https://github.com/RPi-Distro/bluez-firmware/blob/adb4d55c8f193ff16ece74dd72fd6e8801632103/debian/firmware/broadcom/BCM4345C0.hcd) and choose a fresh output directory. The build pins the original dates and base version. Other compilers may produce different hashes. The Solo declaration ROM is `mac/build/psmac.declrom` from this source tree. Rebuild it with `make -C mac build/psmac.declrom` using m68k-linux-gnu binutils.

This release retains upstream notices, including [Emu68's license](https://github.com/Frimples/Aurora68/blob/cr86/emu68/LICENSE) and [GPL-2.0](https://github.com/Frimples/Aurora68/blob/cr86/pi4/cr86/GPL-2.txt). Thanks to the Aurora68, Emu68 and PiStorm contributors.
