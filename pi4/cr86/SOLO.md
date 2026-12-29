# CR86 test on a Raspberry Pi 4B with HDMI only

This test is for a standalone Pi 4B that reaches a flashing floppy on CR85. Use a USB keyboard and mouse. You can leave the CRT, PiStorm and CPLD out of the test.

## Prepare a spare card

1. Make a backup of your working card and test on a copy. Save the original `config.txt`, `cmdline.txt`, declaration ROM and any previous log off the test card. Leave the previous kernel available for rollback.
2. Extract [Aurora68-Pi4-CR86.zip](https://github.com/Frimples/Aurora68/releases/download/cr86/Aurora68-Pi4-CR86.zip) on your computer. From the top level of the ZIP, copy **cr86.img** and **aurora68.declrom** to the top level of the FAT boot partition. Use the single-screen declaration ROM supplied here.
3. Keep your working `aurora68.cpio`, Macintosh IIci ROM, Pi firmware, HDMI resolution and bootable System image. No container rebuild is needed if CR85 already reached the floppy icon. Leave just one candidate boot disk at the top level for this test. Use a copy of the same disk that boots on the Pi 3, including any Apple partition map. Keep the filename and extension.
4. Select `kernel=cr86.img` in the active Pi 4 section of `config.txt`. Check for later overrides. On a shared card you can keep the old kernel for other boards under `[all]` and put the new line under `[pi4]`. Keep `arm_64bit=1` and your existing `initramfs` line. The tested setup uses `initramfs aurora68.cpio 0x10000000`.
5. For the first run use this single line in `cmdline.txt`. If `cmdline=` selects a different file, edit that file on your copy.

```text
enable_cache debug mac.board=solo mac.console=boot mac.hdmi=mirror mac.logsave=10
```

6. Safely eject the card and boot the Pi 4. Look for Finder on HDMI and confirm USB input works. Automatically discovered disks open read-only. The kernel can still save its log to the FAT partition.

## If you still see the flashing floppy

Let it run for at least 30 seconds. After powering down, **save aurora68.log before starting another boot**. Record the Pi model, RAM size, image name and size. Share only redacted diagnostic lines. Logs, command files and screen photos can contain network credentials and Bluetooth keys.

* `[SD85] CR86 4355bbdb` identifies the embedded kernel. The optional external build reports `bca49f98`. SD85 is the existing SD subsystem label.
* `[SD86]` shows the image and route. `PiDisk Apple_HFS` lists the starting block and length. `LK=1` indicates a Mac boot signature. `PiDisk flat` indicates a bare volume.
* `whole disk (driver descriptor)` means CR86 preserved the on-disk driver path. Check for `SCSI: first read` or `PiDisk: first block read` and `the Finder is running`.

If the first run selected a driver but could not boot, append ` mac.boot=image` to the same line and try again. This asks PiDisk to select a valid classic HFS volume directly. Leave out `mac.disks=scsi` and `mac.boot=scsi` for this test. Save the second log separately. If the log shows zero disks or a rejected map, report that before changing the image. Keep your original intact.

## Bluetooth input

After Finder starts, see [Bluetooth setup](https://github.com/Frimples/Aurora68/blob/cr86/pi4/cr86/BLUETOOTH.md) or open `Bluetooth/BLUETOOTH.md` in the ZIP. Keep wired input available.

## Roll back

Restore the saved settings and declaration ROM, or remove the added declaration ROM if there was none. Select your previous kernel. For normal use remove `mac.logsave=10` to return to a single startup snapshot.

[Source, SE settings and test limits](https://github.com/Frimples/Aurora68/tree/cr86/pi4/cr86)
