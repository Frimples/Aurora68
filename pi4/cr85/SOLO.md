# Aurora68 CR85 on a Raspberry Pi 4B with HDMI only

Use this guide for a standalone Pi 4B with an HDMI monitor and USB keyboard and mouse. No Macintosh logic board, PiStorm, CRT or CPLD flash is required. This is an experimental upgrade for an existing Aurora68 installation. Start with a backup copy of the working card.

## Before starting

Use **Aurora68-Pi4-CR85.zip** from the [CR85 release](https://github.com/Frimples/Aurora68/releases/tag/cr85). Extract it on your computer. The two files to copy are `cr85.img` and `aurora68.declrom`. No assembly step is needed. The declaration ROM contains Aurora68's display, disk and input drivers. You still need your own Macintosh IIci ROM, Mac system software, bootable disk image, Pi boot files and existing `aurora68.cpio` container.

## Boot the Pi 4

1. Shut down and power off before removing the card. Save the original `config.txt`, `cmdline.txt` and any existing `aurora68.declrom` on your computer. Keep the previous kernel on the card.
2. Copy `cr85.img` and the supplied single-screen `aurora68.declrom` to the root of the FAT boot partition. Keep your container and boot files. If your System disk is a separate file, put it in the root too. For the first test, use one known-good flat HFS System disk and avoid extra boot disks. Leave any other ROM variants backed up off the test card if selection is ambiguous.
3. In `config.txt`, change the active kernel line to `kernel=cr85.img`. Keep `arm_64bit=1`, the existing `initramfs` line and your working HDMI settings. The test setup uses `initramfs aurora68.cpio 0x10000000`. A shared card can retain its earlier kernel under `[all]` and use `kernel=cr85.img` in the existing `[pi4]` section if no later kernel setting overrides it.
4. Use the following **single line** in `cmdline.txt` for a minimal Solo test. If `config.txt` selects another file with `cmdline=`, back up and edit that file instead.

```text
enable_cache debug mac.board=solo mac.console=boot mac.hdmi=mirror mac.logsave=10
```

5. Safely eject the card. Connect the monitor and USB input devices, then start the Pi. Expect boot messages followed by the Mac desktop on HDMI. In this build, `mirror` uses one virtual display. Solo skips `mac.buscheck=1` because there is no physical Mac bus to check.

## What to report

Confirm whether Finder appears, the System disk is visible, and both USB devices respond. Automatically discovered SD disk images are **read-only**. The kernel can still write its own diagnostic log to the FAT volume.

If startup stalls, photograph the screen and allow at least 30 seconds for a log. After powering down, check the card root for `aurora68.log`. Look for `[SD85]`, `slot9=present`, the selected ROM, disk names and the first PiDisk block read. A missing declaration ROM points to the driver file or its selection. A disk count of zero calls for checking the System image. Very early failures may leave no log.

Share the Pi model, RAM size, last screen and relevant log lines. Review logs for private information before posting. Remove `mac.logsave=10` for a single boot snapshot or use `mac.logsave=0` to disable automatic saves.

## Rollback

Power down, restore the original configuration and declaration ROM, and select the previous kernel. If the card had no single-screen declaration ROM, remove the added copy. Keep the original disk images and container unchanged.

[Source, build options and test limits](https://github.com/Frimples/Aurora68/tree/cr85/pi4/cr85)
