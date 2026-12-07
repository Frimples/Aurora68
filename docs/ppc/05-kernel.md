# AuroraPPC: the Power Macintosh in the kernel, on a Pi alone

The record of 4 December 2026 (afternoon): how `mac.cpu=ppc mac.board=solo` became a machine with a screen,
a keyboard, a mouse, a disk and settings that last, on a Raspberry Pi 3B or 3A+ with nothing attached but an
HDMI monitor, USB input and an SD card. `01-architecture.md` section 5 is where this starts: the hook ran the
Gossamer machine on the boot core with the kernel's console as its serial port and nothing else. What was
decided, why, what each test showed, and what is open. Nothing here has run on a real Raspberry Pi; section
11 says what that leaves unknown.

## 1. Where it is

| File | What |
|---|---|
| `emu68/src/psmac/psmac_ppc.cpp` | The start (`psmac_ppc_boot`), the ROM or container, the memory, the speed measurement, the run loop and its pacing, the three service cores' entry points, the heartbeat |
| `psmac_ppc_input.cpp` | The ring between the input core and the PowerPC's core; USB/Bluetooth key and pointer events as ADB key codes and mouse movements |
| `psmac_ppc_storage.cpp` | The settings file (NVRAM, parameter RAM, clock), the disks' block callbacks, Open Firmware's variables (`mac.of=`), the time of day |
| `psmac_ppc_display.cpp` | The guest's picture into the VideoCore frame buffer |
| `psmac_ppc.hpp` | What the four share, and the kernel functions they call |
| `psmac_ppc_se.cpp`, `psmac_ppc_se_screen.cpp`, `psmac_ppc_scsi.cpp` | In a Macintosh SE (`mac.board=se`): its keyboard, mouse, screen and SCSI bus. `06-se.md` |
| `tools/get-firmware.sh` | Aurora68's script, with a PowerPC mode (section 10) |
| `tools/ppc/mkrelease.sh`, `release/ppc/` | The release zip for a card: the sibling of `tools/mkrelease.sh` and `release/` |

## 2. The cores: what was decided

Aurora68 gives core 0 to the 68k JIT, core 1 to the sound output and the USB controller's start and
enumerations, core 2 to the bus and the serial log, core 3 to everything else (the mailbox, the card, the
network, Bluetooth, the USB polls, the display). All four are started by `boot()` before the Macintosh is set
up; cores 1 and 3 then wait for `alice_ready`, which `psmac_alice_init()` sets from `psmac_setup_memory()`
once the slot-9 mailbox window exists, and core 2 runs `psmac_service_core()` at once.

Two ways were open: run `psmac_setup_memory()` with stand-ins (a window nobody reads, an `__m68k_state` that
never moves, the 68030 MMU shim over memory no 68k uses) so that Aurora68's own loops start, or start only
the pieces a Power Macintosh needs. The second was taken. The loops call into the mailbox, the declaration
ROM's display blocks, the image loader (which reads disk images whole into memory, the opposite of what a
2 GB image on a 3A+ needs), PiDisk, the remote control and the recovery pages on every turn, and each of
those would have needed its own proof that it is harmless without a 68k. The pieces that are needed (the USB
host, the SD card with its FAT code and cache, Bluetooth, the VideoCore buffer, the splash) turned out to
need none of that: only `alice_net_attach()` wants 128 KB of memory for Bluetooth's state, which the
PowerPC's carve-out gives it.

| Core | With `mac.cpu=ppc` | Hook |
|---|---|---|
| 0 | `psmac_ppc_boot()`: the machine, then `run()` for ever | `start.c` (there since the morning) |
| 1 | `psmac_ppc_core1()`: `psmac_usb_start()`, then `psmac_usb_core1()` as in Aurora68 (the sound output and video decoder it feeds were never started and return at once) | first lines of `psmac_alice_core1()` |
| 2 | Aurora68's service core up to the serial log's ring, then `con_drain()` and `psmac_ppc_core2()` (the heartbeat) for ever: no 68k heartbeat, no solo-board chips | `psmac_service_core()` after `con_start_async()` |
| 3 | `psmac_ppc_core3()`: `psmac_card_poll()`, `bt_pi_poll()`, `psmac_usb_poll()`, the picture | first lines of `psmac_alice_core()` |

Cores 1 and 3 wait for `services_ready`, set when the machine is ready to run (since the evening of
4 December core 3 starts earlier with `remote=on`, and the network board is no longer in the PowerPC's
carve-out: section 13). Everything is behind
`psmac_ppc_active()` (true when the boot arguments have `mac.cpu=p...`).

Every change to Aurora68's files:

| File | Change | Why |
|---|---|---|
| `src/aarch64/start.c` | In `make_emu68_node()`: with `mac.cpu=ppc` the 68k JIT pool is 2 MiB instead of 64 | 62 MiB more for the Macintosh; the JIT never runs. 2 and not 0 because `boot()` maps the pool and makes a heap of it |
| `src/psmac/psmac_bus.c` | The core 2 loop above | |
| `src/alice/alice_psmac.c` | The two dispatches above | |
| `src/psmac/psmac_adb.c` | `psmac_adb_takes_input()` is true and `psmac_adb_input()` forwards to `psmac_ppc_input()` | The input path below |
| `src/psmac/psmac_card.c` | `psmac_card_ppc_file()` (a root file served in place, by name or the first disk image); `card_start()` stops after the pairings with `mac.cpu=ppc` (no container check, no image loaded into memory, no exchange folder) | Sections 6 and 7 |
| `src/psmac/psmac_usbdisk.c` | USB flash drives are left alone with `mac.cpu=ppc` | They are PiDisk volumes, registered with the mailbox |
| `CMakeLists.txt` | The three new source files | |
| `tools/get-firmware.sh` | The PowerPC mode | Section 10 |

Without `mac.cpu=ppc`: tested with `tools/jitrom.sh` (the stand-in 68k ROM on the solo board, section 9): the
JIT pool is 64 MiB, system memory 766 MiB as before the change, the mailbox, the declaration ROM and the
service loop come up and the test passes. The IIci ROM is not on this machine, so the Apple ROM itself was
not booted.

## 3. Memory

The machine takes at most three DIMMs of 8 to 256 MiB, powers of two (`i2cPlanDimms`): any multiple of 8 that
is a sum of three or fewer such sizes, 768 at most. Without `mac.ram=` the kernel takes the largest such size
that fits in what is free once these are kept back: the ROM (4), the video RAM (4, `mac.vram=`), the machine's
state and Bluetooth's block (together under 4), 24 MiB for the kernel (the 16 that `psmac_card.c` keeps free
behind what it takes, and 8), and the card's 16 MiB cache for the disk image unless the card has taken it
already. `mac.ram=N` overrides; a size that is not composable or does not fit is refused in words and the
default taken. One line says the arithmetic.

| Pi (QEMU model, the firmware's memory with `gpu_mem=64`) | Free for the Macintosh | The Macintosh gets |
|---|---|---|
| 3B, 1 GB (`raspi3b`: 960 MiB) | 828 MiB (766 before the JIT pool was given up); 812 with the card's cache taken | 768 MiB (256 + 256 + 256) |
| 3A+, 512 MB (`raspi3ap`: 448 MiB) | 316 MiB; 300 with the card's cache taken | 264 MiB (256 + 8) |

```
[PPC] memory: 812 MiB free on this Pi - 12 (ROM, 4 MiB of video RAM, the machine's state) - 24 kept for the
      kernel and the disk's cache = 776; the Macintosh gets 768 MiB (modules of 256, 256 and 256)
[PPC] memory: 300 MiB free on this Pi - 12 (...) - 24 kept ... = 264; the Macintosh gets 264 MiB (modules of 256, 8 and 0)
[PPC] mac.ram=300 cannot be made of at most three memory modules of 8, 16, 32, 64, 128 or 256 MiB (768 at most): ...
```

`gpu_mem=64` is the recommendation, Aurora68's value: a 3B reaches the machine's maximum with it. A real
firmware gives the ARM about 948 MiB of a 1 GB Pi with that setting, 12 less than QEMU's model, which still
leaves 768. On a 3A+ `gpu_mem=32` would give 32 MiB more (288 = 256 + 32); whether the firmware's frame
buffer is content with 32 has not been tried, so the release keeps 64.

## 4. Keyboard and mouse

Aurora68 turns every USB and Bluetooth report into events (`alice_psmac.c`: a key with its HID usage and the
modifier byte, a movement with the buttons of all mice together) and, where the Macintosh has an ADB bus of
its own, hands them to `psmac_adb.c`'s virtual devices instead of the card's input ring. The PowerPC path
takes them at that same point, so everything before it is Aurora68's unchanged: both keyboards' keys merged,
`mac.altcmd=1`, keys let go when a device leaves, Bluetooth and USB alike. The modern pointer's acceleration
is left out, as for the virtual ADB mouse (Mac OS has its own).

The events are posted on core 3 (core 1 lets keys go at an enumeration) and the machine's ADB functions must
be called on the core that runs it, between runs. So `psmac_ppc_input()` puts them into a ring of 256 (the
consumer takes without a lock; the producers keep each other out with a flag) and the run loop empties it
after every slice of one millisecond of machine time.

The mapping is `psmac_adb.c`'s table and rules: every key of the table, the arrows with ADB's own codes, the
function keys, the keypad; modifiers as keys from the modifier byte (the right-hand ones with their own codes
when the Macintosh has set the keyboard's handler to 3); Caps Lock locks (down when it engages, up when it
lets go); the Pi side's key repeat is dropped, since the Macintosh repeats ADB keys itself; a mouse's right
button is a Command-click (`mac.rightbutton=ctrl|none`) and the middle one an Option-click, the modifier
going down before the button and up after it. One addition: the HID Power key (usage 66) is the ADB power
key (7F in both bytes). The scroll wheel has no ADB equivalent and is dropped; the remote control's absolute
pointer was dropped too until section 13 gave it a way.

## 5. Pacing and the clock

The core counts time in instructions, and `instructions_per_microsecond` is the machine's one conversion
(67 on a real G3/233). What was chosen:

1. **Measured once, before the Macintosh starts.** The ROM's first instructions run for 300 ms (8 million
   instructions at most, well before Open Firmware first writes the NVRAM), nothing is saved meanwhile, the
   RAM is cleared again and the machine reset. The machine's rate is 85 % of what was measured, an integer,
   67 at most; `mac.ips=N` sets it instead.
2. **Kept to real time by sleeping.** After every slice (1000 times the rate: a millisecond of machine time)
   the run loop compares machine time with the ARM counter and waits in `wfe` (this core's timer event stream
   wakes it every 100 to 200 microseconds) until real time has caught up. VIA timers, the decrementer, the
   Cuda's delays and its one-second tick are then exact in real time for as long as the interpreter keeps up.
3. **Lag is given up, not run after.** When machine time is more than 50 ms behind (code the interpreter runs
   slower than the ROM's start), the difference is dropped and counted; the Macintosh's clock loses it. The
   heartbeat says how much of the time the core slept and the milliseconds lost in all.

Why not adapt while running: the rate is baked into running VIA counters and into the Cuda's clock (elapsed
instructions divided by the rate), so changing it under a running guest makes both jump.

Side effects, said plainly. The time base advances once every 1, 2 or 4 instructions (`tb_shift`), so it can
only be the rate, its half or its quarter; the kernel takes the one nearest the 16.705 MHz that Open Firmware
announces in the device tree whatever the speed. Under QEMU: 10 instructions a microsecond, a 10 MHz time
base. Software that measures the time base against the VIA sees a slower machine, correctly; software that
believes the device tree runs its time-base intervals at 10/16.7 of real time. And the Macintosh is slower
than the interpreter could make it by the 15 % kept in hand. Wanted from the core, to make the time base
right at any speed: a time base that advances by a fraction per instruction (section 12).

Seen under QEMU (Apple Silicon host): 11.9 to 12.4 million instructions a second measured, the rate 10 (once
11 with a tenth in hand, which then never slept and lost 450 ms in 30 s: hence 85 %); heartbeats of exactly
10 000 thousand instructions a second, 7 to 16 % asleep, 58 to 900 ms lost during the Mac OS ROM's start and
none afterwards.

The time of day, asked by the Cuda at every reset, in this order: `mac.clock=SECONDS` (since 1904); the host's
clock through semihosting in the testbed (plus `mac.tz=MINUTES`, since a Macintosh keeps local time); the
clock as the settings file last saw it (saved with every change and every ten minutes); 4 December 2026,
noon. Aurora68 has no real clock either (its stand-in starts from a fixed day or `pram.bin`'s), and no
network time: a Pi alone starts where it stopped.

## 6. Settings that last

`aurorappc-nvram.bin` in the card's root: the NVRAM's 8 KB, then one block with the Cuda's 256 bytes of
parameter RAM, a mark, which of the two were ever saved, and the clock. Aurora68 keeps `pram.bin` by creating
a one-cluster file and writing its first sector; 8.7 KB does not fit a cluster of every card, and growing a
file means writing the FAT. So this file is handled as Aurora68 handles disk images: it must exist (the
release zip has one, 16 KB of zeros), and the kernel writes into its own clusters in place, through the same
cache, never changing a directory entry or the FAT. The machine's save callback copies into a buffer; a
second after the last change the run loop hands the 17 blocks to the card's cache, and core 3 writes them
back two seconds later. Without the file, without a card, or with `mac.nvram=off`, the settings live in
memory and the log says so. In the testbed `mac.nvram=PATH` with `mac.semihost=1` is a host file.

`mac.of=NAME=VALUE` (several allowed) sets Open Firmware configuration variables as `setenv` would
(`tools/ppchost/run_gossamer`'s `-of`). With an empty NVRAM there is nothing to edit yet: the kernel lets
Open Firmware write its defaults, sets the variables, and starts the machine again, by itself.

## 7. Disks

`GossamerHost`'s `disk_blocks`, `disk_read`, `disk_write` and `disk_kind` are served for four disks. Disk 0
(the first IDE channel's drive 0) is the hard disk: `mac.hd=NAME`, else the first file in the card's root
that Aurora68 would take as a disk image (`.img`, `.hda`, `.image`, `.hfv`, `.dsk`, 1 MB or more, not
`kernel*.img`); `mac.hd=off` for none. Disk 2 is the CD-ROM drive (section 7a). Disks 1 and 3 are empty.

The blocks come from the card directly: `psmac_card_ppc_file()` hands the file to the mechanism Aurora68
built for its virtual SCSI devices' images (the file's extents, however fragmented; a 16 MiB cache of 32 KB
slots with read-ahead; writes kept in the cache and written back into the file's own clusters after two
quiet seconds, ten at most), and the callbacks call `psmac_card_img_io()` on the PowerPC's core, as the solo
board's SCSI disk does on the 68k's. Nothing is loaded into memory: the size limit is FAT32's 4 GB.
The card is mounted on core 0 before the services start (`psmac_card_early()`), because the machine asks for
the disks' sizes at reset. In the testbed `mac.semihost=1 mac.hd=PATH` reads and writes a host file instead,
and QEMU's `-drive file=card.img,if=sd,format=raw` is a real card to the kernel.
`mac.hdlog=N` logs the first N block accesses.

## 7a. The CD-ROM drive (4 December 2026, evening)

The machine's ATAPI CD-ROM drive (`03-disk.md` sections 8 to 12) is disk 2, device 0 of the second IDE
channel. The kernel had `mac.cd=NAME` wired to it, never tried, and found no image by itself. Now:

- **The disc is found as the hard disk is.** Without `mac.cd=` the first file in the card's root whose name
  ends in `.iso`, `.toast` or `.cdr` (1 MB or more, not a `._` file) is the disc; `.img`, `.hda`, `.image`,
  `.hfv` and `.dsk` stay the hard disk's. `mac.cd=NAME` names one; `mac.cd=off` takes the drive away. In
  `psmac_card.c` the root's walk has one more kind of match (`is_cd_name()`, pass 3), asked for with the name
  `*cd` through the same `psmac_card_ppc_file()`; the file is then served block by block from the card as
  the hard disk's is, read only. Plain images of 2048-byte sectors only, as the drive has it.
- **The drive is there without a disc**, as `GossamerHost::disk_kind` wants it: `diskKind()` says CD-ROM for
  disk 2 unless `mac.cd=off`, and `diskBlocks()` 0 while no image was found. A disc is not changed while the
  machine runs (`gossamerDiskChanged()` has no caller in the kernel yet).
- **One line each**, so that the log says which file is which drive:
  `[PPC] hard disk (IDE 0, drive 0): NAME on the card, N MB ...` and
  `[PPC] CD-ROM drive (IDE 1, drive 0): TestCD.iso on the card, 2 MB, served from the card block by block,
  read only (found by itself)`, or the line saying no CD image was found and the drive is empty.
- `mac.hdlog=N` now also turns on the machine's own log of every command a drive is given
  (`gossamerLogDiskCommands`), beside the first N block accesses.

Tested under QEMU on the solo board: a FAT32 card image holding `aurorappc-nvram.bin` and `TestCD.iso` (made
with `tools/ppc/mkdisk.py stub` and `disk --cd`, as `03-disk.md` section 9 describes: a 2 MB HFS volume behind
a map with entries 2048 bytes apart and an `Apple_Driver_ATAPI` stub), no hard disk image, `mac.hdlog=200`.
The log, as the Mac OS ROM starts:

```
[PPC] CD-ROM drive (IDE 1, drive 0): TestCD.iso on the card, 2 MB, served from the card block by block, read only (found by itself)
[PPC] ata: channel and command 000001a1, ...          IDENTIFY PACKET DEVICE on the second channel
[PPC] atapi: packet 00000000 00000000 00000000        TEST UNIT READY
[PPC] atapi: packet be000000 00000000 01100000        READ CD, sector 0, one sector
[PPC] disk 2: read block 0 (1) ... block 3 (1)        its four 512-byte blocks, from the card
[PPC] atapi: packet be000000 00010000 01100000        sector 1, then 2: the partition map
[PPC] atapi: packet be000000 00400000 01100000        sector 64: the driver block 0 names
[PPC] disk 2: read block 256 (1) ...
```

the same commands in the same order as the native run of `03-disk.md` section 9. Not tested: a real Apple CD
image (none here), an image fragmented on the card, a disc changed while the Macintosh runs.

## 8. The picture

The machine's display (`04-display.md`) gives the guest's mode and each row as 00RRGGBB with the palette and
the hardware cursor applied. The run loop asks the machine sixty times a second whether the picture changed
and advances a sequence number; core 3 converts a frame when the number moved, thirty times a second at
most, 16 384 pixels a turn so that the USB polls beside it keep their millisecond, and writes and flushes
only rows that differ from what the buffer holds. Core 3 reads the machine's display state while core 0 runs
the guest: registers and video RAM are plain memory, the mode is copied once per frame and every row is
checked against the video RAM's size, so the worst case is a torn frame that the next one repairs.

The VideoCore buffer is made at the guest's size with Aurora68's `psmac_vc_setup()` (32 bits, 16 where the
firmware gives no more) whenever the guest's mode changes, so the firmware scales it to the HDMI mode;
`release/ppc/config.txt` sets 1024 x 768, which shows Open Firmware one to one and Mac OS's 832 x 624 at the
same shape. Until the guest sets a mode HDMI shows Aurora68's splash with the line "Starting the Power
Macintosh G3..." (still under Aurora68's name and logo), and F12 draws the kernel's log over it; when the
picture takes the buffer the splash and the log leave it (`psmac_display_recovery()`) and F12 goes to the
Macintosh.

## 9. Tests (all in the container `aurorappc-dev`, QEMU 8.2.2, `-M raspi3b -smp 4 -m 1G` unless said)

| Test | Result |
|---|---|
| Kernel build, warnings as errors | Builds |
| `mac.cpu=ppc`, a bare ROM, no card | Splash, Open Firmware at 640 x 480 then 1024 x 768, the Mac OS ROM at 832 x 624; heartbeats at 10 000 thousand instructions a second. The missing card costs 1.5 s at the start (`mac.card=off` avoids it) |
| QEMU's USB keyboard and mouse behind its hub, `mac.of=auto-boot?=false`, an empty NVRAM | "Open Firmware: auto-boot? set to false", the restart, the prompt on the screen; `3 4 + .` and `dev /cpus ls` typed with QEMU's `sendkey`: "7 ok" and the node list on the frame buffer (`docs/img/ppc-kernel-usb-open-firmware.png`); 44 key transitions for 22 key presses |
| The same, default start, `mouse_move` | 8 movements, sums 320 and 240 at `gossamerMouseEvent`; the arrow moved from the top left corner to the middle (`docs/img/ppc-kernel-desktop-usb-mouse.png`, the grey desktop with the disk icon); left and right clicks: 4 button changes and 2 key transitions (Command down and up) |
| A FAT32 card image with `aurorappc-nvram.bin` and a 200 MB partitioned image | "the card is mounted" in 47 ms, both files found, the settings written to the card; `disk 0: read block 0, 1, 2, 64 ... 79` in the log; the second start says "settings: ... (read)" |
| `mac.semihost=1 mac.hd=PATH mac.nvram=PATH mac.display=off`, typing on QEMU's serial port | Open Firmware on the serial console, `3 4 + .` gives "7 ok", `boot` reads the same blocks from the host file; the second run reads the settings file |
| `-M raspi3ap -m 512M`, with and without the card | 264 MiB both ways (section 3); `mac.ram=300` and `mac.ram=1000` refused in words |
| A container (`tools/mkcontainer.py`: the ROM and firmware files) | "container: ROM ...", the other files preloaded as firmware; a container without a 4 MB ROM stops with a line on the log and the splash |
| Bluetooth left on (no `bt=off`), no chip in QEMU | "[BT] waiting for its firmware", the service loop goes on |
| The release procedure (section 10) end to end | The zip unpacked, the ROM copied, `sh get-firmware.sh --container PowerMacG3_79D68D63.rom`: 26 files fetched and checked, `aurora68.cpio` of 6.3 MB; QEMU started from that container, the zip's kernel and `cmdline.txt` and a card image of the folder: the desktop, the disk image's blocks read |
| Without `mac.cpu=ppc`: `tools/jitrom.sh` | Passed; the 68k path's memory and JIT pool as before |
| `make -C tools/ppchost`, `test_cpu` | Integer 5620 tested, 0 failed; floating point 2054 tested, 22 failed (the known ones) |

Not tested: a startable Mac OS disk (none on this machine); writes to the disk from a guest; a real
Bluetooth device; the CD-ROM image; a guest restart or shut-down through the Cuda in the kernel.

## 10. A card: how the install differs from Aurora68's

The procedure is Aurora68's Quick start with the same tools: `tools/ppc/mkrelease.sh VERSION` makes
`dist/AuroraPPC-VERSION.zip` as `tools/mkrelease.sh` makes Aurora68's, and the user's steps are the same
four (`release/ppc/READ-ME-FIRST.txt`). No separate card script was written.

| Step | Aurora68 | AuroraPPC | Why it differs |
|---|---|---|---|
| 1. Unzip onto a FAT32 card | the zip | the same; the zip is smaller (no declaration ROMs, no `Mac/`, no `Aurora68-Apps.img`) and has one more file, `aurorappc-nvram.bin` | A Power Macintosh has no slot for the card; the settings file must exist (section 6) |
| 2. Copy your ROM | `MacIIci_368CADFE.rom` | `PowerMacG3_79D68D63.rom` (any 4 MB `*.rom`; 78F57389 too) | |
| 3. One line | `sh get-firmware.sh --container MacIIci_368CADFE.rom` | `sh get-firmware.sh --container PowerMacG3_79D68D63.rom` | The same script: a 4 MB ROM makes it leave the declaration ROM out of `aurora68.cpio` and fetch `overlays/disable-bt.dtbo` as well |
| 4. Disk image | `*.img`/`*.hda`... in the card's root, found by itself, read into memory or served from the card | the same names, found by itself, always served from the card | |
| `kernel8.img` | | the same kernel | `cmdline.txt` chooses the machine |
| `cmdline.txt` | `enable_cache debug mac.board=se bt.pair=1 mac.console=hdmi` | `enable_cache debug mac.board=solo mac.cpu=ppc bt=off wifi=off` | The Pi alone; Bluetooth and WiFi off for the first starts |
| `config.txt` | | Aurora68's, with `dtoverlay=disable-bt`, `hdmi_mode=16` instead of 4, and without the `include aurora68-display.txt` line | The serial log and Open Firmware's serial input on the PL011 while Bluetooth is off (Aurora68's READ-ME names the same overlay for its manual set-up); the guest's modes are 1024 x 768 and 832 x 624; no PiDisplay |
| Container name | `aurora68.cpio` | `aurora68.cpio` | Kept, so that `config.txt`'s line and the script are the same |

Every choice has a default: memory, the disk image, the speed, the display.

## 11. What is not known until it runs on a Pi

Nothing was run on hardware. What differs from QEMU's `raspi3b` for the code touched, by Aurora68's own
record (`docs/08`, `docs/12`, `docs/21` and the comments in the files):

- **The interpreter's speed.** QEMU's 12 million instructions a second say nothing about a Cortex-A53. The
  measurement and the heartbeat will say; if a Pi 3 is much below 10, the ROM's own timeouts may behave
  differently from what was seen.
- **The counter and `wfe`.** The Pi's counter runs at 19.2 MHz (QEMU: 62.5), and QEMU treats `wfe` as a
  yield, so the sleeping path with the timer event stream has only been run as a busy loop. Aurora68 uses
  the same event stream on cores 0 and 1.
- **USB.** QEMU's DWC2 model has no FIFO mode, reports no high-speed PHY (`psmac_usb.c` corrects the
  register), and its hub is full speed: the Pi 3B's LAN9514 is a high-speed hub and low- and full-speed
  devices go through split transactions, a path QEMU never takes. Aurora68's record has keyboards that sent
  nothing until re-plugged (docs/08 item 130, with its remedies in the code). A 3A+ has one port and no hub.
  None of this code was changed; it now runs beside a different core 0.
- **The SD card.** The sdhost driver was written against real cards; QEMU's is an SDSC card with 512-byte
  clusters as `mkfs.vfat -s 1` makes them. A real card is SDHC with 4 to 32 KB clusters. The early mount on
  core 0 is Aurora68's, used there only when a container was loaded.
- **The VideoCore.** The kernel asks the firmware for a new frame buffer at each change of the guest's mode
  (three in a start). Aurora68's record has one case where a real firmware gave a buffer it did not show
  (docs/08 items 65 and 73), which is why its SE board keeps the boot buffer; this path remakes it, as
  Aurora68's solo board does once. The pixel order (`mac.vcswap=`), the scaling to the HDMI mode and the
  cache flushes are untested on hardware here. QEMU gave 32 bits; the 16-bit conversion has not run.
- **The firmware's memory.** About 948 MiB on a 1 GB Pi with `gpu_mem=64`, not QEMU's 960.
- **The serial port.** The log and Open Firmware's serial input are on the PL011, which is on GPIO 14/15
  only with `dtoverlay=disable-bt` (Aurora68's READ-ME says so; not verified here). With Bluetooth on, the
  log moves to the mini UART and there is no serial input.
- **Bluetooth** runs the same code as in Aurora68, called from a different loop, never with a chip.
- **The cores' start** and the firmware mailbox's lock are Aurora68's and unchanged.

## 12. Open, in order

1. A first start on a Pi 3B and a 3A+ (`release/ppc/READ-ME-FIRST.txt` says what to report).
2. A startable Mac OS disk image, and with it writes, the Finder, and a second look at the pacing.
3. The time base: wanted from the core, `void cpuSetTimeBaseRate(Cpu* cpu, uint32_t numerator, uint32_t
   denominator)` (ticks per instruction as a fraction, instead of `tb_shift`), so that the time base is
   16.705 MHz of real time at any interpreter speed; and `void gossamerSetSpeed(Gossamer* machine, uint32_t
   instructions_per_microsecond)` that rebases the running timers and the Cuda's clock, so that the rate can
   follow the interpreter while the guest runs.
4. A real Mac OS CD image in the CD-ROM drive (section 7a: found by itself now, tested with a synthetic
   disc), and a disc changed while the Macintosh runs.
5. The splash under AuroraPPC's own name; status lines for Open Firmware and the disk.
6. The settings file made by the kernel when it is missing (needs a FAT writer for more than one cluster).
7. Sound, the network (BMAC on Aurora68's WiFi and Ethernet), the serial ports for Mac OS: not started.
8. The log line `[CARD] SCSI device's image ...` for the PowerPC's two files is Aurora68's wording for the
   mechanism they use.

## 13. The network and the remote control (4 December 2026, evening)

The owner's Pi sat at the splash "Starting the Power Macintosh G3..." with no serial cable on it, so the
kernel's log had to come over WiFi. Aurora68 has all of that (`docs/13-remote-control.md`): the WiFi driver
that joins from `wifi.ssid=`, `wifi.psk=` and `wifi.country=`, the wired ports, a small IPv4 stack with DHCP and
mDNS, and an HTTP server with the log, the state, a screenshot, keys, clicks and a restart. With `mac.cpu=ppc`
none of it ran, because Aurora68's core 3 loop, which serves it, is replaced (section 2). The requirement was
to reuse it, not to write another.

**What was reused, unchanged.** `alice_net.c` (the WiFi's coroutine, the firmware files from the container, the
join, roaming), `psmac_usbnet.c` (the Pi 3B's wired port), `alice_psmac.c`'s testbed Ethernet and simulated
radio, `psmac_ip.c` (ARP, ICMP, DHCP, mDNS, TCP), `psmac_remote.c`'s HTTP layer, token, log with its secrets
hidden, PNG encoder and input queue, `alice_status.c` (the Pi's temperature and clock in `/state`),
`psmac_power.c` (under-voltage), and `tools/aurora68.py` as the client.

**The card window nobody maps.** Those services keep their state in Aurora68's slot-9 window: the network board
at +$20000, the status page at +$50000, the log's ring at +$60000 (`psmb.h`, `alice_psmac.h`). A Power
Macintosh has no such card, so `psmac_ppc_boot()` carves 2 MiB first thing (`makeCardWindow()`), clears 1 MiB
of it and attaches the three at their usual offsets (`psmac_log_attach`, `alice_net_attach`,
`alice_status_attach`); `psmac_remote_init()` gets the same pointer. The network board was in the machine's
carve-out before (128 KB, for Bluetooth's state) and moved here. The memory line counts the window on both
sides, so it reads as before: 828 - 12 - 40 = 776 on a 3B without a card, 316 and 264 on a 3A+ (checked).
In truth the kernel's margin is 2 MiB smaller than it was, since the old "12" was 10 in use.

**Which core runs what.** Core 3, as in Aurora68, one loop:

| Part of the turn | When |
|---|---|
| `psmac_card_poll()` | once the machine runs |
| `alice_net_poll()` (status page, `bt_pi_poll()`, the wired port, the WiFi's turn), `psmac_power_poll()` | with `remote=on`; without it only `bt_pi_poll()`, as before |
| `psmac_usb_poll()`, `displayService()` | once the machine runs |
| `psmac_remote_poll()` (the IP stack, HTTP, the input queue; one test when off) | always |

Without `remote=on` nothing new runs: no WiFi, no wired chip, no power watch. That is the shipped default
(`bt=off wifi=off`, no `remote=`), so a card as released behaves as it did. The WiFi's turns are Aurora68's own
and can last milliseconds; QEMU's USB poll counts beside a running join were the same as without (380 against
361 polls in the first heartbeat).

**Early, and whatever becomes of the Macintosh.** With `remote=on` core 3 does not wait for `services_ready`
but for `network_ready`, set as soon as `storageOpen()` has looked at the card (Aurora68's order: the card's
early mount on core 0, then core 3), that is before the memory is shared out, the speed measured or the first
PowerPC instruction run. `park()` sets it too, so a missing ROM or too little memory leaves the log reachable.
If the card's start itself has not come back after 10 s, core 2 sets it and says so. The container's firmware
files are handed over (`findRom`) before any of this. Core 2's heartbeat prints Aurora68's `[WIFI]` and
`[REMOTE]` lines (when they change) also while the Macintosh has not started, and puts the address on the
splash: "Starting the Power Macintosh G3... remote control at http://A.B.C.D/".

**The address.** Aurora68 shares the Mac's WiFi address and takes port 8068, because the Mac's own TCP/IP has
the station's one address. Here no Macintosh network card exists, so the kernel takes the address itself by
DHCP, ports 80 and 8068, on the WiFi or the wired port (wired first, `remote.link=` chooses):
`psmac_ip_init_recovery()`, the mode Setup and Recovery uses for the same reason, which also takes a
link-local address where no DHCP answers. No option beyond `wifi.*`, `remote=on` and `remote.token=` is
needed. The mDNS name is `aurorappc-pi.local` (`remote.name=`). Aurora68's log lines still call the WiFi's
address "the Mac's" in this mode; it is the radio's own.

**What `psmac_remote.c` does differently with `mac.cpu=ppc`** (one flag, `ppc`, set at init; every 68k path is
as it was):

| Request | With `mac.cpu=ppc` |
|---|---|
| `GET /log`, the page at `/`, the token, the source rule | unchanged |
| `GET /state` | `"cpu": "ppc"`; the `mac` object comes from `psmac_ppc_state_json()`: state (`starting`, `running`, `stopped`, `switched off`, or `cannot start` with `why`), memory, instruction count, rate, PC, LR, MSR, time lost, input and disk counts, and `pointer` (Mac OS's own word, below). `remote`, `power`, `pi`, `network` as in Aurora68; `disks`, `open_files` empty, `agent` null |
| `GET /screen.png` | the Macintosh's picture from `gossamerDisplayMode`/`gossamerDisplayRow` (palette and hardware cursor applied), as HDMI gets it; before the guest sets a mode, the VideoCore buffer (the splash or the log), and `state.screen.source` says `console`; `src=hdmi` the VideoCore buffer as converted |
| `POST /input` keys and text | Aurora68's queue, into the PowerPC's input ring through `psmac_adb_input()` as USB keys go (Mac virtual key codes, modifiers); 503 while the machine does not run |
| `POST /input` moves, clicks, drags | below |
| `POST /restart` | the whole Pi (watchdog), whatever `how` says except `nmi` and `recovery`, which are refused: the card's cache is flushed first and the reset waits for it, 10 s at most |
| `/windows`, `/screenshot`, `/files/...`, `/apps` | 501 with a sentence: they read the 68k Macintosh's memory or need the Aurora68 Agent |

**The pointer.** An ADB mouse only moves, and the Macintosh scales what it reports. The first version sent the
pointer into its corner and then walked x and y counts in steps of 4 a report: asked for 300, 200 and 600, 450
on the ROM's grey desktop, the arrow came to 235, 158 and 480, 365, about 0.8 of the way. So the walk now
looks: Mac OS keeps the pointer's place in low memory (Mouse, $830; the kernel only reads it), and after each
report the walk reads it and steps again (16 counts while more than 48 pixels away, 4 or fewer when near)
until it is the point asked for; the click's button waits for the walk's end, and so do the remote's next
event and a `wait=1` answer. Asked for 300, 200, then 600, 450, then a drag ending at 200, 150, the arrow's
tip was at exactly those points in the screenshots, and `state.mac.pointer` said the same. Where low memory
does not answer eight steps in a row (no Mac OS: Open Firmware), the walk falls back to the corner and the
count. A walk is given up after 7 s.

**Tested** (the container, QEMU `raspi3b`; the token and the passwords were placeholders):

| Test | Result |
|---|---|
| `mac.semihost=1 mac.net=BASE remote=on remote.token=T`, `PINET_KERNEL=18068 tools/pinet.py BASE peer`, `tools/aurora68.py --url http://127.0.0.1:18068 --token T ...` | `[REMOTE] address 192.168.68.3/... on the wired port (DHCP ...): http://192.168.68.3/ or http://aurorappc-pi.local/` 0.1 s after core 3 began, before the machine's first instruction; `state`, `log` (with `--tags`), `screenshot` at 1024 x 768 and 832 x 624 (21 KB and 15 KB, longest band 0.9 ms); pinet's mDNS query answered |
| The same with `mac.of=auto-boot?=false mac.ips=10`, `type "3 4 + ."`, `key return` | "0 > 3 4 + . 7 ok" in the screenshot, 18 key transitions |
| `move`, `click`, `drag` on the grey desktop | above |
| A device tree as the initramfs (no ROM) | `state`: `cannot start` with the reason; `log` has the lines; `screenshot` is the splash (640 x 480, source `console`); `key` 503; `restart` answered and QEMU started again |
| `mac.wifisim=SSID:PASSWORD mac.wifinet=BASE wifi.ssid= wifi.psk= wifi.country=GB`, pinet on that pair | joined by itself, `address 192.168.68.3 on the WiFi`, `state` and a screenshot over it; the options line in the log has `***` for the password and the token |
| `mac.wifisimfw=1` (Aurora68's real driver above a simulated firmware, docs/08 item 147) with `mac.remotefile=BASE` | the WiFi's coroutine on core 3: firmware start, two scans, five access points, the strongest refused, the next joined, the scripted roams and losses; `state` and a screenshot through the semihosting channel meanwhile; the desktop reached |
| Without `mac.card=off` (no card in QEMU) | the card's 1.5 s, then the network, then the machine |
| The plain run (`wifi=off`, no `remote=`) | 768 MiB, "1 keyboard, 1 mouse", 1024 x 768 then 832 x 624: as before; `-M raspi3ap -m 512M`: 264 MiB |
| `tools/jitrom.sh` (the 68k path) | passed; system memory 766 MiB |

**Found on the way, not part of this work:** with the machine's rate at 8 instructions a microsecond (measured
so on a busy host, or `mac.ips=8`) and `mac.of=auto-boot?=false`, the Macintosh never sets a display mode after
its restart with the new settings (PC in low memory, `MSR 00003070`); the kernel as it was before this section
does the same. At 10 it reaches the prompt. Not looked into.

**Not run on hardware, none of it.** What QEMU never exercised: the SDIO bus and the chip's start
(`alice/wifi/sdio.c`, `chip.c`), the firmware download and the real FullMAC firmware's events
(`alice/wifi/fmac.c`), a WPA2 join against an access point, the frames' path through the chip
(`alice_net.c`'s receive and transmit around `psmac_ip_rx` and `psmac_ip_tx_take`), the LAN9514 as the
remote's link (`psmac_usbnet.c`), `GET_THROTTLED` and the temperature from a real firmware. All of it is
Aurora68's code and runs there on real Pis, but there beside the 68k JIT and after `psmac_setup_memory()`;
here it runs beside the interpreter, from a different loop, with the firmware's mailbox shared with
`psmac_vc_setup()` on the same core. The firmware files must be in the container (`get-firmware.sh
--container` puts them there). The walk's reading of low memory was seen with the ROM's own desktop only, not
under a started Mac OS (no startable disk here), where virtual memory could put low memory elsewhere.

**Options to add to `cmdline.txt`** (and take `wifi=off` out):
`wifi.ssid=NAME wifi.psk=PASSWORD wifi.country=XX remote=on remote.token=AT-LEAST-8-CHARACTERS`.
Then `python3 tools/aurora68.py --url http://aurorappc-pi.local --token TOKEN log` (or the address from the
router's list of clients, where the Pi is `aurorappc-pi`, or from the splash).

## 14. The translator: `mac.jit` (4 December 2026, night)

`mac.jit=on` runs the PowerPC through the translator (`src/ppcsys/jit*.cpp`; its design and measurements are
`08-speed.md` sections 4 and 5); `mac.jit=check` runs it in lockstep with the interpreter (each block twice,
compared; slow, for finding a translation that is wrong); without the option, or `mac.jit=off`, the
interpreter runs alone, as before. **The default is off until the owner has tried it on a real Pi.**

What the kernel does for it, all in `psmac_ppc.cpp`:

| What | Why |
|---|---|
| `jitReserve()`: 64 MiB of code (`mac.jitmb=` 1 to 96; 16 until 5 December, `08-speed.md` section 7) and `jitDataBytes()` of tables (2 MiB and a third of the code's size) carved from the pool before `chooseRam()` | taken before the Macintosh's memory is shared out, so the memory line counts it; the Macintosh gets less (on a Pi 3B with 1 GB, 768 MiB of three 256 MiB modules no longer fits and 640 does; on a 3A+ `mac.jitmb=16` leaves the Macintosh more) |
| The code part mapped at `0xffffffe400000000` with `MMU_ACCESS \| MMU_ISHARE \| MMU_ATTR_CACHED` | executable, like Emu68's own JIT pools at `0xffffffe0` and `0xffffffe2` (`start.c`); below the peripherals at `0xffffffe8` |
| `arm_flush_dcache_for_jit` then `arm_flush_icache_for_jit` after code is written or patched | Emu68's pair for its 68k translator |
| `jitAttach()` after the machine and its display are set up, before the speed is measured; `jitFlush()` after the measurement's RAM is cleared | the RAM's translations would be stale |
| Machine time 67 instructions a microsecond with the translator (`mac.ips=` overrides) | the measurement covers Open Firmware compiling its dictionary, which measures translation, not speed (`08` section 4) |
| A heartbeat line: blocks, code in use, flushes, code pages written, instructions through the interpreter, dispatches | to watch it on a Pi |

The big-endian data and little-endian instruction words: the code generator stores instruction words byte
swapped on this host (`Emitter::emit`), and emits no byte swap for guest loads and stores (the guest is
big-endian like the kernel's data). The harness on the Mac (little-endian) exercises the other way; both are
the same source.

QEMU 8.2.2 (`raspi3b`, `-smp 4 -m 1G`, `mac.board=solo mac.card=off`, no disk): `mac.jit=on` reaches the
832x624 grey desktop with the question-mark disk, as `mac.jit=off` does. Free-running (machine time 67, which
neither reaches): the interpreter 9 to 10.5 million instructions a second, the translator 37 to 62 million
once Open Firmware runs. Not run on hardware.

## 15. The Pi's counter starting again (5 December 2026)

The first hard-disk start on the Pi 3B with `mac.jit=on` (the Mac OS 9.2.1 disk made in the harness) ran at
30 million instructions a second, twice the interpreter, and then all but stopped about 20 s after power-on:
the grey 832x624 screen, the instruction count moving a few million a minute, no heartbeat after the second,
the remote control answering normally. The state page's `uptime_s` (the ARM counter, `CNTVCT_EL0`, read on
core 3) went 25, 26, 1, 2, 3 ... at one-second polls: the counter started again about every 28 s
(2^29 ticks of 19.2 MHz). Both waits that take the counter as monotonic stopped with it: core 2's heartbeat
(`now < next` with `next` past the point where the counter turns over) and core 0's pacing (`while (now <
target) wfe`, a sleep until the counter came round again). The firmware also reported under-voltage since boot
and the ARM measured at 600 MHz.

What was ruled out: no source in the kernel writes the ARM local block's prescaler (`0x40000008`) or its
timer load registers (`0x4000001c`/`0x40000020`); the local block is identity-mapped at `0x40000000`, so a stray
host store could reach it, but QEMU's model logs every access it does not implement (`-d unimp`) and over
4.7 thousand million instructions of the same disk with the translator (Finder reached) nothing after boot
touched it. The translator's code pool is ordinary RAM taken by `carve()`.

What the kernel does now:
- Pacing: a target more than `MAX_AHEAD_MICROSECONDS` (100 ms) ahead of the counter is a jump, not the
  machine being ahead (a run slice puts it at most 1 ms ahead); the origin moves to now and `clock_jumps`
  counts it. The sleep also ends if the counter goes backwards while waiting.
- The heartbeat: a next beat more than one period away is due now.
- A heartbeat line `clock:` (`clockReport`), printed at the first beat and whenever the counter and the SoC's
  1 MHz system timer disagree by more than 100 ms or a jump was counted: both clocks raw, what each says has
  passed, the jumps, and the local block's control and prescaler. The next start on the Pi says which clock is
  wrong and whether the prescaler changed.

The second start with these changes (same card, same Pi, same supply): the Mac goes on through the jumps and
reaches the Mac OS 9.2.1 desktop from the hard disk with the translator, the first time on hardware. The
`clock:` lines show the counter itself read as 0 or 1 at a beat (it had been set back to zero, not wrapped),
then counting again at its proper 19.2 MHz (5000 ms by the counter against 4999 by the system timer); the
system timer never jumps; control `00000000` (the crystal, by ones) and prescaler `80000000` (19.2 MHz) are as
the firmware leaves them. 47 jumps in the first three minutes, the first about 15 s after power-on, before the
translator had flushed or rewritten anything, so not tied to its activity.

Against the earlier interpreter starts on the same Pi, which never stalled: those reported `throttled 0x0` and
the ARM measured at 1200 MHz; both translator starts reported under-voltage from boot (`0x50005`) and the ARM
measured at 600 MHz. The working explanation, not proven: the supply sags under the load of four busy cores,
and the firmware's handling of it sets the ARM local timer back. Next: the same card on a proper 5 V 2.5 A
supply; if the counter still jumps with `throttled 0x0`, the cause is in the kernel after all.

Later the same day, with a better cable (no under-voltage after the start, the ARM at 1200 MHz, though the
firmware still flags a dip at power-on, `0x50000`), the resets went on: 149 in six minutes with the
translator. Two tests on the Pi 3B, one change each:
- `mac.sensors=off mac.power=off` (no firmware mailbox calls from the status page or the power watch):
  still resetting, 67 in about four minutes. Not the firmware calls.
- `mac.jit=off` (the interpreter, 13 million a second): 2 resets in the first 80 seconds, none after in the
  next minute. So not the translator's code alone, but far more often with it (one every few seconds): the
  load it puts on the Pi goes with them. The counter reads exactly 0 just after a reset; at no reset did the
  system timer jump.
- QEMU with the CD image attached as well (the Pi's set-up; earlier QEMU runs had none) and `-d unimp`: nothing
  writes the local block in 2.5 thousand million instructions.

The cause is still not known (a supply that dips under load remains the likeliest). The kernel no longer
depends on it: `psmac_counter()` (`psmac_boot.c`) is the clock every wait, timeout and pacing loop of the
Power Macintosh's services uses (USB, the network, the remote control, the card, Bluetooth, the display,
the status page, the heartbeat, the PowerPC's pacing: their own `now()` helpers call it). Until
`psmac_counter_use_timer()`, called as the Power Macintosh starts, it is the generic counter as before; from
then on the SoC's 1 MHz system timer scaled to the generic counter's rate, so that every caller goes on using
CNTFRQ. The 68k paths (the PiStorm bus, `psmac_bus.c`, the boot marks) still read the generic counter. The
heartbeat's `clock:` line still reads the generic counter itself, to show whether it keeps starting again.
The mouse that stopped after eleven movements on the Pi (USB polls wait on the clock) should be this.

## 17. A start that stops in a loop: the heartbeat's `stalled:` lines (7 December 2026)

A tester's Pi 3A+ in an SE (`mac.board=se`, the one-card display, the interpreter) started a "Mac OS 9.2.2
Unsupported G4s" CD image to about a quarter of the "Starting Up" bar and stopped there. The log showed 23 324
blocks read and then none, no picture changing, the processor running at full speed with PC 00990868 and LR
0098EAC8 at two heartbeats in a row (code loaded into RAM, user mode, interrupts on), no "no device at" line, and
nothing else wrong. A PC and an LR say that it loops; they do not say what it waits for, and the disc and the ROM
are not here to run in the harness. (The retail 9.2.1 CD, `07-macos9.md`, reaches the Finder; this disc was never
tried.)

So the heartbeat now says more when the processor is within 64 bytes of the same PC with the same LR as five
seconds before, the instruction count has moved, and the machine was asleep less than half the time (Mac OS 9's
idle task waits at one address with MSR[POW], and is not reported): CTR, CR, XER, SRR0 and SRR1, the 32 general
registers, the 16 words of code around the PC and 4 around the LR, and for each D-form load in that code (lwz,
lbz, lhz, lha and their update forms) the address it reads, its physical address and the word there, or that it
is a device or not mapped. It is said at once and then once a minute while the loop lasts. The guest's memory is
read through `mmuProbe` (the translation as the processor would make it, without setting reference or change
bits) from core 2 while core 0 runs on: a snapshot. Tried in QEMU on a stand-in ROM whose reset code loops over
two loads from RAM and one from Heathrow's address: the report named the three loads, the RAM words and "a
device, not memory".

The tester's next log showed that 4 words at the LR were too few: the loop was the caller's, just before the LR,
and the routine it called through CTR was not shown at all. The report now prints 32 words around
the LR (24 before it and 8 from it) and 16 at the CTR, eight to a line, with dashes for a word that cannot be read. What that
log showed, a serial driver flushing a DBDMA channel and waiting, is in `03-disk.md` section 13.
