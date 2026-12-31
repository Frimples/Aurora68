# Aurora68 CR89 • Pi 4B test kernel

CR89 builds on CR88. The new disk and physical diagnostics target the Pi 4 Model B running the 68k configuration. These settings describe this fork. Other Aurora68 builds may interpret them differently. No new CPLD flash is required for the SE-10 setup.

## Moving an existing CR87 HDMI-only setup to a different card

1. Keep the old card intact. Work with a copy of the system and application images. Finder may write metadata as soon as it mounts a disk. Use a clean FAT32 boot volume with two FAT copies. Keep the matching Pi firmware, device tree, ROM container, declaration ROM and drivers from the working setup. The kernel alone cannot boot a Macintosh.
2. Copy the files to the root of the new volume. Copy `cr89.img` there. In `config.txt` change the active kernel line to `kernel=cr89.img`. Retain the matching initramfs line. The supplied CR87 HDMI-only setup used `initramfs se37.cpi 0x0c000000`, `arm_64bit=1`, `hdmi_group=2`, `hdmi_mode=16`, and a 1024 by 768 framebuffer. Each of these goes on its own line. Do not change another container's load address to match this example.
3. Keep `cmdline.txt` on one line. Remove `mac.sdsys=...`, `mac.sdapps=...` and `mac.sdwork=...` together and replace `mac.card=direct` with `mac.card=auto`. Avoid duplicate options. The following example is for the single-display container on an SE. It also enables periodic logging.

```text
enable_cache debug mac.board=se mac.ram=64 mac.card=auto mac.audio=hdmi mac.vchiqport=0 mac.sesound=off mac.fpu=exact mac.console=boot mac.boot=image mac.screen=1024x768 mac.hdmi=mirror mac.semirror=on mac.hidework=1 bt.scan=auto mac.logsave=10
```

For standalone Pi 4 Solo, use the same disk settings with `mac.board=solo` and omit `mac.semirror=on`. For dual displays retain the working two-display container and display options. HDMI-only SE still uses physical SE services. The container and declaration ROM determine the available screens.

4. Look in `aurora68.log` for the selected board, slot 9 present, the disk names and their access modes. `RW` means the kernel granted writes. `verified=1` confirms a first sector write and matching readback. Neither establishes that a whole file survived a reboot. Test with a disposable copy and verify it after normal Macintosh shutdown and restart. Do not remove a mounted card.
5. For rollback, restore the previous kernel and its original settings on the original layout. A copied file can occupy different sectors even when its name, size and contents are unchanged. Never transplant old sector numbers to a freshly formatted card.

## Disk settings and limits

- `mac.card=auto` is the recommended Pi 4B discovery path. Omission, `on` and unpinned `direct` also use discovery in this 68k path. `mac.direct` is not a setting. `mac.card=ro` locks discovered SD images and disables writes of the SD log. `mac.card=off` skips SD use. These switches do not write-protect other storage buses.
- `mac.image=SYSTEM71.DSK,A68APPS.DSK` selects files explicitly in order. Use simple names without spaces. `mac.image=off` suppresses that scan. Otherwise the scan prefers a bootable SYSTEM71.DSK, then other candidates, up to four root images. `mac.hidework=1` skips SEWORK.DSK in discovery. Store backup images outside the root so they cannot become writable drives.
- `mac.boot=image` selects the PiDisk route, including a suitable Apple_HFS partition inside an Apple partition map. `mac.boot=scsi` or `mac.disks=scsi` selects the SCSI route. Leave those switches out to retain normal driver-based routing. A whole partitioned SCSI image does not get automatic whole-disk write permission.
- The verified path checks file attributes, sector alignment, extents and both FAT chains, detects shared clusters with other root entries, and checks classic HFS headers, bounds and volume locks. Fragmented images can qualify. An Apple partition must be valid, allocated, readable, writable and separate from other partitions. Only its selected sector range may be written. A failed validation leaves the disk locked or unavailable. This is not a filesystem repair tool or a recursive audit of every directory.
- `mac.card=direct` with `mac.sdsys`, `mac.sdapps` and `mac.sdwork` retains the older fixed-layout option. The values are starting SD sectors. The old `mac.card=work` path is also retained. Stale or mixed sector settings will not silently grant automatic access. `mac.sdcache=off` disables the legacy three-drive cache. Automatic discovery uses checked writes and immediate readback.
- `mac.cpu=ppc mac.board=solo` retains CR88's separate PowerPC path, including `mac.hd` for selecting the disk. These physical SE checks are for 68k SE mode.

## Checking the physical SE

For a normal start use `mac.board=se` without a bus check. For diagnostics append `mac.buscheck=1` to the same line. The short `buscheck=1` alias is also recognized on this path. A check holds the guest before Finder and leaves a report on HDMI. `mac.buscheck=loop` repeats successful checks about ten seconds apart and stops on failure. Remove the option for the next normal boot. In Solo, a request logs that the physical check was skipped and allows the guest to boot.

The check uses the existing SE service core for CPLD/link status, clock configuration, VIA setup and readback, 256 KiB SE ROM checksum and repeated reads, 512 paired RAM reads and 16 ADB Talks. It does not attach guest disks or run a destructive RAM pattern test. It does configure the VIA. This check is specific to the SE and is not a comprehensive test of every peripheral or ROM variant. Look for `[BUS89]` and the failing stage. `129.6 MHz` is the requested GPIO clock checked against registers, not a frequency measurement or a 68040 speed. SE09 and SE10 indicators report capabilities.

`mac.console=boot` displays startup output. `mac.logsave=10` requests an SD log every ten seconds on writable media. `mac.logsave=0` disables automatic saving. Check `aurora68.log`, not `buscheck.txt`. Photograph the report if the card cannot save it. Allow time for the report to be saved before powering off. Serial output depends on the UART configuration.

## ADB and status

- `[SE89]` reports the SE transport and CPLD handshake. `[SOLO89]` means no physical SE transport. `[GUEST]` describes the emulated Macintosh chipset. The guest VIA and virtual 5380 can coexist with physical SE services.
- Physical ADB follows `mac.board=se`. Adding `mac.adb=se` does not enable it. `mac.adb71=off` disables the asynchronous scheduling option, not the ADB hardware. Keep the default for normal tests.
- Capture two normal-boot `[ADB89]` lines. Between them move the **ADB** mouse and press and release Shift on the **ADB** keyboard. Leave USB devices idle. Each pair is keyboard then mouse. `polls_k_m` counts polls, `packets_k_m` valid replies, `empty_or_discard_k_m` idle/discarded responses, `guest_k_m` guest consumption and `overflow_k_m` dropped events. Check `ready`, `phase` and `fault`. Fault 8 indicates an ADB Talk failure. Save the first fault and preceding lines.
- Zero packets while idle does not prove a device is missing. Increasing polls with no valid replies during movement points toward the physical input path. Valid replies without guest consumption point toward delivery to the guest. A passing bus check alone cannot prove Finder accepted events.

## Other options in the test profile

`mac.ram=64` is guest RAM in MiB. `mac.fpu=exact` selects the existing exact FPU option. `mac.screen=1024x768` sets the guest screen. `mac.hdmi=mirror` uses the single-display profile. `mac.audio=hdmi` and `mac.vchiqport=0` select HDMI audio on port 0. `mac.sesound=off` disables the older direct SE sound path. `mac.semirror=on` mirrors the HDMI mix to the SE sound path independently. `bt.scan=auto` retains automatic Bluetooth scanning.

SD discovery is separate from physical media write permissions. Leave `mac.fdrw=1`, `mac.scsirw=id2` and `mac.usbrw=1` out unless deliberately enabling eligible floppy, SCSI ID 2 or USB writes. The SCSI selector accepts one ID from 0 to 6. `mac.scsi72=verify` selects the verification policy. `mac.storage49=off` disables managed physical storage discovery. Avoid changing these while diagnosing ADB.
