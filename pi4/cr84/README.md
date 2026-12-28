# Aurora68 for Raspberry Pi 4 | CR84

Experimental kernel upgrade for an existing Macintosh SE with a Classic PiStorm, SE-10 CPLD firmware and Raspberry Pi 4B. Based on [Aurora68 v0.23](https://github.com/farsonic/Aurora68/commit/a54e8b095a4f37b9d12f4ef853ca81b4cef63078). Build ID `4579d615`. **Emulator tested. Physical SE validation is pending.**

[Download the CR84 release kit](https://github.com/Frimples/Aurora68/releases/tag/cr84) | [Browse the source](https://github.com/Frimples/Aurora68/tree/cr84/pi4/cr84)

## What changed

On a 400 KB floppy copy, CR83 wrote one of six fields, then failed to find a pending sector header. It reported error 9 at track 1, side 0, sector 6. This address marks the first pending block. The trace recorded no checksum error or write underrun.

CR84 varies how long the Pi 4 looks for a pending header on each pass through a batch of 400 or 800 KB GCR writes. This helps the driver avoid repeatedly missing the same sectors as the disk rotates. It keeps the write gate closed for late headers and preserves full tag and data readback, media checks and the existing overall timeout. The SE-10 interface and Pi 3 and Zero 2 paths are unchanged.

## Assemble the image

Download **Aurora68-Pi4-CR84.zip** from the release assets. Unzip it into a new directory and open a terminal there. The kit leaves out Broadcom firmware. With Python 3 installed, run one of these commands to provide the [pinned BCM4345C0.hcd](https://github.com/RPi-Distro/bluez-firmware/blob/6851250bf9d51ff50e3c5b2cf2111e2419d4335b/broadcom/BCM4345C0.hcd).

```sh
python3 assemble.py --fetch
# Or use an existing local file offline
python3 assemble.py --hcd /path/to/BCM4345C0.hcd
```

On Windows, use `py -3` in place of `python3`. The script checks the firmware and final image hashes before creating `cr84.img`. It refuses to overwrite an existing file. Only `cr84.img` is bootable. The ZIP contains no Apple ROM, guest software, disk image or machine settings.

Expected SHA-256 for `cr84.img` (7,589,920 bytes)

```text
323136a1e7e921340fc831326affdee3972438a20d557bd1c81c92a9629111eb
```

## Upgrade and rollback

1. Back up the card and test media. Shut down the Mac and power it off before moving the Pi boot card.
2. Keep your known-good kernel and a backup of `config.txt`. Copy `cr84.img` to the boot partition root. Set the active Pi 4 kernel line in `config.txt` to `kernel=cr84.img`. Keep the existing command line, RAM container and other settings. Leave the CPLD on SE-10.
3. For the 400 KB test use a fresh expendable copy of the BMOW image. Preserve any image from a failed write for inspection. On the System 7.1 test system keep SE MFS Bridge and QuickTime installed. Copy Crash Timer, eject, remount and verify the file opens.
4. To roll back, power down and restore the saved `config.txt` pointing to your previous kernel. Switching kernels does not repair a partially written disk.

## Evidence and limits

The timing model matched the captured delay totals. Those delays alone did not trigger the failure. With an additional modeled 2.35 ms interval of unreadable headers after head reselection, CR83 failed with one write and zero verified sectors. CR84 verified all six. The actual interval on the SE is unknown.

CR84 passed 1,440 timing cases and 600 randomized cases. A separate QEMU Finder copy with QuickTime and SE MFS Bridge active verified 32 of 32 application sectors with zero underruns or write errors. The ejected image retained the original resource fork and had no orphaned blocks. These tests do not measure physical throughput or prove the hardware cause.

## Build from source

Use Linux with Git, patch, Python 3, CMake, GNU Make, xxd, gzip, AArch64 Linux GNU GCC/G++ 13, PowerPC Linux GNU GCC and the corresponding binutils. Put the toolchains on PATH. Supply the same HCD file as above. Use a new output directory outside the checkout.

```sh
git clone --branch cr84 --recurse-submodules https://github.com/Frimples/Aurora68.git
cd Aurora68
bash pi4/cr84/build.sh /path/to/BCM4345C0.hcd ../out-cr84
sha256sum ../out-cr84/cr84/cr84.img
```

The script applies `platform.patch` to a private copy of the base tree, generates the firmware header, builds the platform, then compiles the Pi 4 overlay and checks the linked GPIO routines. Use the final `cr84/cr84.img` in the output directory. The intermediate Emu68 image lacks the overlay. Base version strings and compilation dates are pinned to the original build for reproducibility. Other compiler versions may give a different hash.

The [source tree](https://github.com/Frimples/Aurora68/tree/cr84) retains the upstream license notices, including the [Emu68 license](https://github.com/Frimples/Aurora68/blob/cr84/emu68/LICENSE). Thanks to the Aurora68, Emu68 and PiStorm contributors.

