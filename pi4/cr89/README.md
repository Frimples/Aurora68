# Aurora68 CR89 for Raspberry Pi 4B

[Download test kernel](https://github.com/Frimples/Aurora68/releases/download/cr89/Aurora68-CR89-Pi4.zip) · [Configuration and migration](CONFIG.md) · [Test results](TESTS.txt) · [Previous release](https://github.com/Frimples/Aurora68/releases/tag/cr86)

This is the Pi 4B overlay for [Aurora68 v0.23](https://github.com/farsonic/Aurora68/commit/a54e8b095a4f37b9d12f4ef853ca81b4cef63078). The release kernel is `cr89.img`, ID `ae0a2294`. It contains the BCM4345C0 Bluetooth patch. The ZIP is an upgrade for a working card and supplies no Macintosh ROM, system software or user disk images.

## First boot

Save a backup of your card. Copy `cr89.img` to its root. Select `kernel=cr89.img` in the active Pi 4 section of `config.txt` and retain your container and declaration ROM. Keep the previous kernel available.

**Automatic discovery can write to eligible SD images.** On a card prepared by copying files, remove `mac.sdsys`, `mac.sdapps` and `mac.sdwork`. Those are sector positions from a specific layout. Set `mac.card=auto` once. Back up disks before mounting or use `mac.card=ro` for read-only SD testing without SD log writes. With `mac.boot=image`, PiDisk can use a flat HFS image or a valid Apple_HFS partition. For SCSI boot keep the existing SCSI settings.

For an HDMI-only Macintosh SE with the CR87 single-display container, see the [one-line example](CONFIG.md). To run a physical check before Finder, add `mac.buscheck=1`, save the result and remove that option for normal startup. Use `mac.board=se` to service physical ADB. Compare `[ADB89]` lines after using the ADB mouse and keyboard. These counters are independent of USB input.

For a standalone Pi 4B with a working single-screen container, USB keyboard and mouse, use one line like this in `cmdline.txt`.

```text
enable_cache debug mac.board=solo mac.card=auto mac.boot=image mac.console=boot mac.hdmi=mirror mac.logsave=10
```

Standalone Solo skips physical checks. The 68k SD discovery changes do not replace the separate PowerPC Solo path. CR89 has been tested in emulation. Actual timing and input on individual boards still need verification. Review the [test coverage and limitations](TESTS.txt) before testing. Share only redacted excerpts from logs.

## Source and build

Use Linux with Git, patch, Python 3, CMake, GNU Make, xxd, gzip, AArch64 Linux GNU GCC/G++ 13, PowerPC Linux GNU GCC and matching binutils. The build prepares a new directory outside the checkout. Supply the matching [BCM4345C0.hcd](https://github.com/RPi-Distro/bluez-firmware/blob/adb4d55c8f193ff16ece74dd72fd6e8801632103/debian/firmware/broadcom/BCM4345C0.hcd) separately. The preparation script validates its SHA-256. Use the final overlay image for the Pi.

```sh
git clone --branch cr89 --recurse-submodules https://github.com/Frimples/Aurora68.git
cd Aurora68
bash pi4/cr89/build.sh /path/to/BCM4345C0.hcd ../out-cr89
sha256sum ../out-cr89/cr89/cr89.img
```

Published kernel SHA-256: `e0e90ae3a5020a1c76e7856cc6c529aad97cbae6364f9411c8efb58242394f55`. Different toolchains may produce different hashes. Pass `--external` instead of the patch file to build with separately supplied controller firmware. The published ZIP includes only the embedded variant.

Run the 28 host partition tests from the repository root.

```sh
cc -std=c11 -Wall -Wextra -Werror -Ipi4/cr89/src pi4/cr89/tests/testmap.c -o /tmp/cr89-testmap
/tmp/cr89-testmap
```

The optional `cr89ctl.py` helper uses the existing authenticated management interface on an already configured private network. See `python3 pi4/cr89/cr89ctl.py --help`. No network setup is required for on-card diagnostic logs.

Thanks to the upstream Aurora68, Emu68 and PiStorm contributors. See [Emu68's license](../../emu68/LICENSE), [GPL-2.0](GPL-2.txt) and the distribution notices in the release ZIP.
