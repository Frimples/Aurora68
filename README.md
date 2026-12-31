# Aurora68

## Frimples Raspberry Pi 4B test build

**[Download CR89 for Pi 4B](https://github.com/Frimples/Aurora68/releases/download/cr89/Aurora68-CR89-Pi4.zip)** · [Setup and custom options](https://github.com/Frimples/Aurora68/blob/cr89/pi4/cr89/CONFIG.md) · [Source and build](https://github.com/Frimples/Aurora68/tree/cr89/pi4/cr89) · [Test report](https://github.com/Frimples/Aurora68/blob/cr89/pi4/cr89/TESTS.txt) · [Previous release](https://github.com/Frimples/Aurora68/releases/tag/cr86)

CR89 (`ae0a2294`) upgrades an existing Aurora68 Pi 4B card. The ZIP includes the kernel, configuration guide, test report and notices. Supply your own working ROM container, declaration ROM and Macintosh system disk. The kernel includes the BCM4345C0 Bluetooth patch.

**Back up your card first.** Unlike CR86, automatic discovery can now write to eligible classic HFS images as soon as Finder mounts them. Keep spare images off the card or outside its root. Use `mac.card=ro` for a read-only SD test without SD logging.

1. Copy `cr89.img` to the boot partition root and set `kernel=cr89.img` in the active Pi 4 section of `config.txt`. Keep your previous kernel and settings for rollback.
2. For a new FAT32 layout, remove `mac.sdsys`, `mac.sdapps` and `mac.sdwork` and use `mac.card=auto` in the single line in `cmdline.txt`. Keep the working display and audio options. Use `mac.boot=image` for a PiDisk startup disk. Keep SCSI boot settings if your disk needs its own driver.
3. Select `mac.board=se` for a Classic PiStorm in a Macintosh SE, including HDMI-only setups. Use `mac.board=solo` for a standalone Pi 4 with USB input. To check the physical SE bus, append `mac.buscheck=1` for one diagnostic boot and remove it to start Finder. No CPLD change is needed for SE-10.

The 68k SE model and Solo reached Finder in QEMU. Physical testing is pending. Read the [release notes](https://github.com/Frimples/Aurora68/releases/tag/cr89) before changing your setup.

## Upstream Aurora68

The instructions below cover upstream Aurora68. For Pi 3 or Zero 2, see the [upstream releases](https://github.com/farsonic/Aurora68/releases).

[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20me%20a%20coffee-support%20Aurora68-FFDD00?logo=buymeacoffee&logoColor=black)](https://buymeacoffee.com/farsonic)

A Raspberry Pi on a PiStorm in a compact Macintosh's 68000 socket. It runs Emu68 and boots Apple's Macintosh
IIci ROM, so the SE becomes a 68040-class Mac with up to 128 MB of memory, while its own screen, keyboard, mouse,
floppy and SCSI keep working. On top it adds a colour second screen and stereo sound over HDMI, disk images on the
SD card, WiFi, Ethernet, Bluetooth and USB keyboards and mice, USB sticks and a remote control, through a NuBus
card that exists only in software.

- **Macs:** the SE; the Plus, 512Ke, 512K and 128K with `mac.board=plus|512ke|512k|128k`.
- **Systems:** System 7.1 and System 6.0.8 tested; a tester reports System 7.6.1 running from a card image. A/UX 3.1.1 runs on a real SE with the experimental 68030 MMU
  (`mac.mmu=full`), with Bluetooth and USB input, networking over the Pi's WiFi and the HDMI screen: see
  `docs/25-aux-handover.md`. Debian m68k Linux starts directly on the SE, experimental (`mac.linux=`, 0.20): see
  `docs/27-linux.md`.
- **Hardware:** a classic PiStorm (the DIP-64 Amiga board) with a Raspberry Pi 3A+ or Zero 2 W (they fit), or a
  3B/3B+ (overhangs), and a microSD card with a FAT32 first partition.
- **You supply:** your own Macintosh IIci ROM (368CADFE, 512 KB) and Mac system software. Nothing of Apple's is
  included.
- **New, experimental: a Power Macintosh.** With `mac.cpu=ppc` the same kernel presents a Power Macintosh G3
  (Beige G3, PowerPC 750) instead, and Mac OS 9 runs on the SE: see "Power Macintosh (experimental)" below.

## Quick start

1. Unzip the latest release from the Releases page onto the card's root.
2. Copy your IIci ROM there as `MacIIci_368CADFE.rom`.
3. In the card's root (macOS or Linux, needs `curl` and `python3`), run this one line. It fetches the Pi's boot
   files and every Pi model's WiFi and Bluetooth firmware, checks them, and builds the container `aurora68.cpio`:

   ```bash
   sh get-firmware.sh --container MacIIci_368CADFE.rom --declrom aurora68-se.declrom
   ```

4. Put the card in the Pi, the PiStorm in the 68000 socket (pin 1 at the notch end), plug in an HDMI monitor if
   you have one, and switch on. `cmdline.txt` as shipped is ready for an SE:

   ```
   enable_cache debug mac.board=se bt.pair=1 mac.console=hdmi
   ```

The Mac starts from its own SCSI disk (or a BlueSCSI), a floppy, or a disk image (`.img`, `.hda`, `.dsk`) in the
card's root. The Aurora68 programs come on `Aurora68-Apps.img`, which the Mac mounts as the disk "Aurora68" beside
your startup disk; the drivers need no installing.
`READ-ME-FIRST.txt` in the zip says what the first start should look like.

## Power Macintosh (experimental)

With `mac.cpu=ppc` in `cmdline.txt` the kernel is no longer a 68040 running the IIci ROM. It is a Power Macintosh
G3 desktop ("Beige G3", Gossamer) with a PowerPC 750, a PowerPC-to-ARM translator, and the machine's chips
(Grackle, Heathrow, Cuda and ADB, the IDE disk, the ATAPI CD-ROM, MESH SCSI). It starts Apple's own Beige G3 ROM,
Open Firmware and Mac OS 9 (9.2.1 and 9.2.2 tested). Without `mac.cpu=ppc` the kernel is Aurora68's, unchanged.

- **In an SE** (`mac.board=se mac.cpu=ppc`, checked on the owner's SE with a Raspberry Pi 3B, December 2026): Mac
  OS 9.2 to the Finder from a disk image on the SD card; the SE's own screen as a true 512 x 342 one-bit monitor,
  and an HDMI monitor at its native size (2560 x 1440 tested) as a second monitor of the same desktop; the SE's
  ADB keyboard and mouse and USB keyboards and mice; the SE's SCSI bus (a BlueSCSI's disks), with the 4 MB of the
  SE's own memory left alone.
- **On a Pi alone** (`mac.board=solo mac.cpu=ppc`): HDMI, USB keyboard and mouse, the SD card's disk images and a
  CD image, WiFi and Ethernet for the remote control.
- **You supply** your own Beige G3 ROM (`PowerMacG3_79D68D63.rom` or 78F57389, 4 MB) and a Mac OS 9 disk image
  or install CD image. Nothing of Apple's is included.
- **Not yet:** the SE's floppy and sound under Mac OS 9; it is slower than a real G3, and work on the translator's
  speed goes on (`docs/ppc/08-speed.md`).

`release/ppc/READ-ME-FIRST.txt` says how to make a card; `docs/ppc/` is the record (01 the architecture, 05 the
kernel on a Pi, 06 the SE, 07 Mac OS 9, 08 the translator's speed, 09 the display card).

## More

- `docs/guide.md`: the full guide. Every `cmdline.txt` option, `config.txt` and HDMI sizes, disks and SCSI images,
  the other Macs, the remote control, Setup and Recovery, larger startup disks, the hardware table.
- `RELEASE-NOTES.md`: what is new, and what has been checked on real hardware.
- `docs/00-overview.md`: the story of the project, with links to the working documents.
- `CLAUDE.md`: building everything from source and running the QEMU/MAME testbed.

## Licences

The Emu68 fork is MPL-2.0, the Alice68 modules in `emu68/src/alice/` are GPL-2.0-only, and the Macintosh side,
tools and documents are MPL-2.0. The PowerPC core and its translator (`emu68/src/ppcsys/`) are MPL-2.0. Third-party code compiled into the kernel (minimp3, dr_flac, stb_vorbis) and the
radio stations Aurora68 Play lists are credited in `docs/guide.md`, "Licences". Apple ROMs, system software and
Broadcom's firmware are not distributed.
