# AuroraPPC: a startup disk

The Gossamer machine of `02-gossamer.md` looked for a startup disk and had none. This is the record of
4 December 2026: the ATA disks and the DBDMA engine that were built, what the ROM (79D68D63) was seen to
do with a disk, why Mac OS does not start from one yet, and what is needed next. The short form:

- The IDE channels, ATA hard disks and the DBDMA engine exist and are tested. The Mac OS ROM finds the
  disk, identifies it and reads from it.
- **Mac OS 9 has not been started, and cannot be with what is in `inputs/`.** The archive
  `inputs/922DragInstall.sea.bin` is damaged: 84 % of it is the same few 4 MB stretches repeated (a
  download that went wrong). Only its first 36 MB are real, and they hold no System Folder.
- Independently of that, the Mac OS ROM starts only from a disk that carries Apple's disk driver in a
  driver partition. The ROM has the loader (`.ATALoad`) and no disk driver of its own. A folder of
  files, even a complete one, is not enough: an Apple-formatted disk image, or the driver from Apple's
  Drive Setup, is needed as well.

## 1. Where it is

| File | What |
|---|---|
| `emu68/src/ppcsys/ata.cpp` | The two IDE channels, each with up to two ATA hard disks |
| `emu68/src/ppcsys/dbdma.cpp` | The DBDMA channels; the two that serve the IDE cells run programs |
| `emu68/include/emu68/ppc/gossamer.hpp` | `Ata`, `Dbdma`, the three disk callbacks of `GossamerHost`, two timers, two interrupt numbers |
| `heathrow.cpp`, `gossamer.cpp` | The cells' dispatch, the reset and the timer calls (the idle DBDMA and IDE stand-ins are gone) |
| `tools/ppchost/run_gossamer.cpp` | `-hd`, `-hd2`, `-hdwrite`, `-snapshot`, `-hdlog`, `-lowmem` |
| `tools/ppchost/test_disk.cpp` | The channels and the DMA engine driven without a guest: 65 checks (`make -C tools/ppchost test-disk`) |
| `tools/ppc/mkdisk.py` | Checks a download, builds an HFS volume from an unpacked archive, wraps a volume in a partition map |

The host's side is three callbacks, any of which may be null (then there is no disk):

```
uint32_t (*disk_blocks)(void* opaque, int disk);      // 0: no disk; asked at reset
bool (*disk_read)(void* opaque, int disk, uint32_t block, uint32_t count, uint8_t* data);
bool (*disk_write)(void* opaque, int disk, uint32_t block, uint32_t count, const uint8_t* data);
```

Disk 0 and 1 are drive 0 and 1 of the first channel, 2 and 3 of the second. Blocks are 512 bytes. The
model asks for one block at a time (the count is in the interface for a host that can do better).

## 2. The models

**ATA.** Registers at Heathrow + 20000 and + 21000, one every 16 bytes: 0 data, 1 error/features, 2 sector
count, 3 to 5 the address, 6 device, 7 status/command, 16 alternate status/device control, 20 Heathrow's
timing register (stored). Interrupts 13 and 14. The data register carries the two bytes of a word in the
order the disk has them, so a 16-bit load and store moves a block unchanged.

Commands: IDENTIFY DEVICE (16 heads, 63 sectors, LBA, multiword DMA 0 to 2, PIO 4, multiple up to 16),
READ and WRITE SECTORS (20, 21, 30, 31), READ and WRITE MULTIPLE with SET MULTIPLE MODE, READ and WRITE DMA
(C8, C9, CA, CB), READ VERIFY, INITIALIZE DEVICE PARAMETERS (the translation is then used for addresses
without the LBA bit), SET FEATURES (the transfer mode is kept and shown in IDENTIFY, the rest accepted),
EXECUTE DEVICE DIAGNOSTIC, RECALIBRATE, SEEK, the power commands, FLUSH CACHE. Anything else is aborted
(error 04) and logged, except the packet commands, which are aborted silently: the signature already says
the device is not ATAPI. 28-bit addresses only.

Behaviour: the signature (count 1, address 1, 0, 0) after a software reset and the diagnostic; busy while
the reset bit is set; the status of a drive that is not there reads 0 when the other one is, and a
channel with no drive at all reads 7F as before; the interrupt is cleared by reading the status register
or writing a command, and is held back by the device control register's bit 1. An interrupt comes 20
microseconds of machine time after its cause, through a timer, so that a driver has returned from writing
the command before it is interrupted. A read interrupts for each block (each group with READ MULTIPLE), a
write after each. When a transfer ends the address registers hold the last block and the count is 0. A
block address past the end gives error 10 (not found).

Not done: ATAPI (so no CD-ROM), 48-bit addresses, Ultra DMA (Heathrow has none), the two drives' separate
task files (one set of registers serves both), timing of any kind beyond the interrupt delay, hard reset
through Heathrow's feature-control bits (Open Firmware toggles them; nothing is reset by that).

**DBDMA.** Sixteen channels of 256 bytes at Heathrow + 8000. Channels B and C belong to the IDE cells and
raise interrupts 2 and 3 (`AAPL,interrupts` of Open Firmware's ide node: 0D, 02); the other channels keep
their registers and read a status of 0, which is what they did before. ChannelControl with its mask half,
ChannelStatus (RUN, PAUSE, FLUSH, WAKE, DEAD, ACTIVE, the branch flag), CommandPtr (not writable while
active), the three select registers. Commands: INPUT_MORE/LAST, OUTPUT_MORE/LAST, STORE_QUAD and LOAD_QUAD
(system memory key only), NOP, STOP; the interrupt, branch and wait fields with their conditions; residual
count and status written back to the descriptor. Descriptors are read and written as little-endian bytes
of physical memory. A transfer happens as soon as the program and the drive are both ready, whichever
comes second: starting the channel and writing the READ DMA command may be done in either order. If the
program wants more than the drive has, the channel stays in that command (ACTIVE), and FLUSH puts the
count so far into the descriptor. Clearing RUN clears everything.

Not done: the data-2 and address-high registers do nothing; a wait condition is looked at again only when
the channel is next touched; KEY values other than the stream are not told apart.

## 3. What was seen

**The Mac OS ROM with a disk** (`run_gossamer ROM -hd IMAGE -hdlog -lowmem`), instruction counts from
reset:

| Instruction | What |
|---|---|
| 180 100 000 | Device select, then the signature registers are read: a drive is there |
| 180 545 000 | Heathrow's timing register is set |
| 183 461 000 | IDENTIFY DEVICE; the driver waits for the interrupt, then reads 256 words |
| 183 481 000 | INITIALIZE DEVICE PARAMETERS: 16 heads, 63 sectors |
| 183 497 000 | READ SECTORS, cylinder 0 head 0 sector 1: block 0 |

What follows depends on block 0:

| Disk | What the ROM read | Then |
|---|---|---|
| A bare HFS volume (no partition map) | Block 0, once | Nothing more. The search for a startup disk goes on; the drive queue stays empty |
| Driver descriptor map with no driver, a partition map, an HFS partition | Block 0, once | The same |
| The same with one driver in the map (16 blocks of noise, type 0701, an `Apple_Driver_ATA` partition) | Block 0, the 16 driver blocks (one READ SECTORS command for 16, an interrupt a block), then map entries 1 to 3 | No further disk access. The loaded "driver" was noise; the emulator's traps per instruction halve from there on, which fits its running that noise. Not examined further |

So the ROM's `.ATALoad` does what the SCSI loader does: it takes the driver named in block 0 from the disk
and runs it. With no driver named it never looks at the partition map and never mounts anything. The ROM
was searched for a disk driver of its own (`.ATADisk` or similar): there is only `.ATALoad`. **A disk
without Apple's driver partition does not start this machine.**

All of the ROM's own reads are PIO, a block per command. Nothing in the ROM used DMA or wrote; those
paths are covered by `test_disk` only.

**Open Firmware and the disk.** Open Firmware 2.0f1 probes an IDE channel only when `boot-device` starts
with `ide` (its `probe-bus` compares the first three characters). Otherwise the channel gets a `disk` node
with a name and nothing else, and `boot ide0:N` ends in the division by zero that `02-gossamer.md`
recorded. With `-of boot-device=ide0:2`:

- The first channel's signature is read and the node `/ide@20000/disk@0` gets its FCode (`ata-disk`, with
  `read-blocks`, `block-size` and the rest).
- The second channel, which has no drive, is polled for the signature for the full 30 seconds of Open
  Firmware's timeout (about 2 000 000 000 instructions) before the prompt appears.
- `dir ide0/disk@0:3,\` then says "can't OPEN the DIR device" and `boot` "can't OPEN", **without one
  access to the IDE registers**. The disk node's `open` starts with an IDENTIFY through the parent's
  `ata-command`; why that fails before reaching the hardware is not known. This path is not needed for
  Mac OS (Open Firmware starts Mac OS from `/AAPL,ROM`, and the Mac OS ROM does its own disk access); it
  would matter for a loader started by Open Firmware (Linux, or a boot loader of our own).

Open Firmware's packages include `mac-parts`, `mac-files`, `iso-9660-files`, `fat-files` and
`xcoff-loader`. It can load an XCOFF program from a disk; it has nothing that starts Mac OS from a System
Folder. There is no `tbxi` path on this machine: that belongs to the New World ROMs.

## 4. The archive

`inputs/922DragInstall.sea.bin` (496 704 128 bytes, SHA-1 66d8fd2593043b787f970cbab96d58116569716c) is
MacBinary around MacBinary around a StuffIt 5 self-extracting archive (`unar` 1.10.7 names the format;
compression "Arsenic"). The archive's directory says: one folder "Fresh 9.2.2 Drag Install" with three
items, 729 576 082 bytes unpacked; the first item is "Applications (Mac OS 9)" (497 MB unpacked), and the
next item's header should be at offset 387 389 208 of the archive.

`lsar` lists 291 entries and stops with a parsing error; `unar` unpacks them and fails the last one's
checksum. The reason is the file, not the tool:

```
$ python3 tools/ppc/mkdisk.py check inputs/922DragInstall.sea.bin
inputs/922DragInstall.sea.bin: 496704128 bytes, 419016704 of them (84%) repeat earlier blocks
  0x400000 bytes at 0x22ca000 are those at 0x1eca000
  0x400000 bytes at 0x26ca000 are those at 0x1eca000
  ...
```

From about 36 MB on, the file is the same 4 MB stretches over and over (104 such runs). No entry header
(A5A5A5A5) occurs anywhere after the 291st, and the places the directory points at hold other data. What
is intact is the start of "Applications (Mac OS 9)": Acrobat Reader 5.0, Apple DVD Player and part of
Apple Extras (60 folders, 180 files). There is no System Folder in it, no Finder, no Mac OS ROM file and
no Drive Setup. The file's only recorded origin is "https://archive.org/". **It has to be fetched again**;
`mkdisk.py check` on the new copy should report 0 %.

What the archive is, when whole: a folder tree to copy onto a disk, not a disk image. So the volume has
to be built, and that part is ready and was run on the intact fragment:

```
mkdir x && unar -k visible -o x inputs/922DragInstall.sea.bin        # the outer MacBinary layers
mkdir tree && unar -k visible -o tree "x/922DragInstall.sea"         # files, and FILE.rsrc (AppleDouble)
lsar -j "x/922DragInstall.sea" > listing.json                        # types, creators, flags, dates
python3 tools/ppc/mkdisk.py volume volume.hfs 1500 "Macintosh HD" tree listing.json \
        --top "Fresh 9.2.2 Drag Install"
python3 tools/ppc/mkdisk.py disk inputs/macos922.img volume.hfs --driver DRIVER[:TYPE[:DDTYPE]]
```

`volume` formats with `hformat`, makes each folder with `hmkdir`, wraps each file's two forks in a
MacBinary II file and copies it with `hcopy -m`, blesses the first folder named "System Folder" with
`hattrib -b`, and writes the first 1024 bytes of the System file's `boot` resource 1 to the volume's boot
blocks. `disk` writes block 0 with the drivers' descriptors, a 63-block partition map, the driver
partitions (processor "68000", the rotate-and-add checksum, signature `ptDR`) and the `Apple_HFS`
partition. Run on the fragment: 60 folders and 180 files copied with their types, creators and dates,
none missing; "no System Folder: nothing blessed", as it must say. HFS (not HFS+) is what hfsutils makes;
Mac OS 9 starts from it, and 729 MB fits.

Not verified, because no whole archive and no driver were at hand: the blessing and the boot blocks on a
real System Folder; whether the ROM accepts the driver partition's fields as `disk` writes them beyond
reading the driver (it did read all of it and then the map); names that are not plain ASCII; the
"inited" Finder flag is cleared on every file so that the Finder places the icons itself.

## 5. The harness

| Option | What |
|---|---|
| `-hd IMAGE` | Disk 0: drive 0 of the first IDE channel |
| `-hd2 IMAGE` | Disk 2: drive 0 of the second channel (not a second drive on the first: whether this ROM's ATA code handles drive 1 is not known) |
| `-hdwrite` | Write to the image files. Without it the guest's writes are kept in memory and dropped at the end; `-snapshot` says that explicitly |
| `-hdlog`, `-hdlog-count N` | A line for every block access with the instruction count and the PC (the first 4000, or N) |
| `-lowmem` | With each progress line and at the end: Ticks, the boot drive, the system version, the system error, the current application's name, the drive queue with each drive's driver name, the mounted volumes |

Writes kept in memory is the default. The reason is what Mac OS is known to do, not something seen here:
it writes to a volume when it mounts it and all the time afterwards, and a run that is cut off by its
instruction budget would leave the image as a machine that lost power does. The ROM by itself wrote
nothing in any run. The run ends with each disk's count of blocks read and written.

There is no `-cd`: an ATAPI CD-ROM was to be built only if it were the shortest way to an installer, and
there is no installer image either. See section 6, where it comes back.

`-lowmem` reads the globals at their Mac OS addresses in physical memory. Before a System runs, most of
them are not set (the application name is noise, the system version 0); the drive queue is the useful
part at this stage: a line per drive once a driver has installed one.

## 6. Open, in the order it stands in the way

1. **A Mac OS that is whole.** Fetch the archive again, or better, get media that Apple formatted: a
   Mac OS 9 installation CD image, or a hard disk image made by Drive Setup. Either carries the driver
   partitions, which settles the next point as well.
2. **Apple's ATA driver.** With only a folder of files, the driver has to come from somewhere: Drive
   Setup (in a whole 9.2.2 installation, under Utilities) holds the driver images it writes to disks, and
   they would have to be found in it and given to `mkdisk.py disk --driver`; the partition types, the
   descriptor types and whatever else Apple's formatter writes (an `Apple_Patches` partition among them)
   need checking against a real disk's map (`mkdisk.py show`). Writing a driver of our own for `.ATALoad` to
   load is the alternative; how `.ATALoad` calls a driver was not looked into.
3. **An ATAPI CD-ROM**, if the media turns out to be a CD image: the packet command protocol on the same
   channel model, PACKET and IDENTIFY PACKET DEVICE, the handful of SCSI commands the CD driver sends, a
   2048-byte block device behind the same host callbacks. A Mac OS CD carries `Apple_Driver_ATAPI` and
   starts this machine directly.
4. **DMA and writing under a real driver.** The ROM uses neither. Apple's driver will, and the first
   faults of the DBDMA model will show then: most likely in what the driver expects of ChannelStatus
   after the ATA interrupt, and in the Heathrow interrupt model's two-edge mode, where the falling edge
   of the IDE interrupt (the status read) is an event of its own.
5. **Open Firmware's disk node** fails to open without touching the hardware (section 3). Only in the
   way if something is to be loaded by Open Firmware from disk.
6. **The 30 seconds** Open Firmware waits on an empty second channel when it does probe: real hardware may
   behave the same; not known.

## 7. Tests

4 December 2026: `make -C tools/ppchost` builds without warnings; `build/ppchost/test_disk`: 65 of 65;
`build/ppchost/test_cpu <vectors>`: integer 5620 of 5620, floating point 22 failed of 2054, as before;
the kernel check of `02-gossamer.md` section 7 passes with `ata.o` and `dbdma.o` among sixteen objects,
undefined symbols `memcmp`, `memcpy` and `memset`. Without `-hd` the machine behaves as before (the IDE
registers read 7F, the ROM's periodic look at both channels goes on).

## 8. The CD-ROM drive (4 December 2026, later the same day)

Sections 1 to 7 stand as they were written; where this and the following sections correct them, they say
so. The owner will bring either a Mac OS 9 CD image or a whole copy of the drag-install archive, so both
ways were made ready: an ATAPI CD-ROM drive, and the tools for Apple's driver partitions (sections 10 and
11). `docs/ppc/media.md` is the owner's page.

| File | What |
|---|---|
| `emu68/src/ppcsys/atapi.cpp` | The packet protocol and the CD-ROM's commands |
| `emu68/src/ppcsys/ata.cpp` | Calls it for a drive that is a CD-ROM; the signature now depends on the selected drive |
| `emu68/include/emu68/ppc/gossamer.hpp` | `DiskKind`, `GossamerHost::disk_kind`, `gossamerDiskChanged`, `gossamerLogDiskCommands` |
| `tools/ppchost/run_gossamer.cpp` | `-cd IMAGE`, `-cd none`; `-hdlog` now logs every command as well |
| `tools/ppchost/test_disk.cpp` | 130 more checks: 195 in all |

**The host's side.** One more callback, at the end of `GossamerHost` and null-safe (null: no CD-ROM drive
anywhere), and two calls:

```
DiskKind (*disk_kind)(void* opaque, int disk);            // DISK_HARD or DISK_CDROM; asked at reset
void gossamerDiskChanged(Gossamer* machine, int disk);    // the disc was taken out or put in
void gossamerLogDiskCommands(Gossamer* machine, bool enabled);
```

A CD-ROM drive is there whether or not it holds a disc. `disk_blocks` gives the image's size in 512-byte
blocks as before (a sector is four of them; a remainder is ignored) or 0 for the empty drive, `disk_read`
is asked for one 512-byte block at a time, and `disk_write` is never called for it. The Beige G3 has its
CD-ROM drive as device 0 of the second channel (DingusPPC's Gossamer says the same: hard disk "Ide0:0",
CD-ROM "Ide1:0"), which is disk 2. After `gossamerDiskChanged` the model asks `disk_blocks` again and tells
the guest at its next command.

**The protocol** (ATA/ATAPI-4, SFF-8020i). After a reset, the diagnostic command and DEVICE RESET (08) the
drive shows the packet signature (count 1, address 1, 14, EB) with a status of 00, not ready, until its
first command. Since one set of registers serves both drives of a channel, the signature follows the
device register until the host writes a register or a command. IDENTIFY DEVICE (EC) is aborted with the
signature in the registers; IDENTIFY PACKET DEVICE (A1) gives 512 bytes (word 0 is 85C0: a packet device,
CD-ROM, removable, 12-byte packets, data request within 50 microseconds and without an interrupt; LBA,
DMA, IORDY, multiword DMA 0 to 2, PIO 4). PACKET (A0): the byte count registers hold the most the host
takes at a time, the features register's bit 0 asks for DMA. The drive asks for the 12 bytes (status 58,
interrupt reason 1, no interrupt). Then, for data towards the host, each stretch is announced with its
length in the byte count registers, reason 2, status 58 and an interrupt, and the end with reason 3,
status 50 and an interrupt; a limit of 0 or FFFF is taken as FFFE, an odd limit is rounded down unless
everything fits, and the last word of an odd length is filled with a zero. Data from the host (MODE
SELECT) goes the same way with reason 0 and is taken and not looked at. With DMA the data goes through
the channel's DBDMA program instead (`ataDmaTransfer`), in either order of starting, and the command
ends when the drive has no more. An error ends a command with status 51, the sense key in the upper half
of the error register, and reason 3. SET FEATURES, CHECK POWER MODE, the two IMMEDIATE power commands and
SLEEP are accepted; any other ATA command is aborted and logged.

**The disc** is a data image of 2048-byte sectors: one session, one track of mode 1 data from sector 0,
the lead-out after the last sector.

| Command | What it answers |
|---|---|
| TEST UNIT READY, REZERO UNIT, SYNCHRONIZE CACHE, SET CD SPEED, SEEK, VERIFY | Good status (with a disc, where one is needed) |
| REQUEST SENSE | 18 bytes; the sense of the last failed command, once |
| INQUIRY | 36 bytes: CD-ROM, removable, ATAPI's response format, "AURORA", "CD-ROM", "1.0" |
| START STOP UNIT | Accepted. An eject is refused while the door is locked (5/53/02) and otherwise logged: only the host can take the disc out |
| PREVENT ALLOW MEDIUM REMOVAL | Kept, and shown in the capabilities page |
| READ CAPACITY | The last sector and 2048 |
| READ(10), READ(12) | The sectors. Past the end: 5/21/00 |
| READ CD, READ CD MSF | Any of sync, header, user data and check bytes, for "any" or "mode 1" sectors (5/64/00 for other kinds); the check bytes are zeros; sub-channel data and error flags are refused (5/24/00) |
| READ HEADER | Mode 1 and the address |
| READ TOC | Format 0 (the track and the lead-out, from track 1 or AA), 1 (session information), 2 (the full table: points A0, A1, A2 and track 1), as numbers or as minutes, seconds and frames; the format is taken from byte 2 or, as SFF-8020i has it, from the top of byte 9 |
| READ SUB-CHANNEL | Audio status 15 (nothing playing); format 1: track 1, index 1, the sector last read; formats 2 and 3: not on the disc |
| MODE SENSE(6) and (10) | Pages 01 (error recovery), 0D (CD-ROM parameters), 0E (audio control), 2A (capabilities: mode 2 forms 1 and 2, multi-session, a locking, ejecting tray, 24 times speed, no audio), 3F (all); current, changeable (zeros) and default values; saved values are refused (5/39/00), another page 5/24/00 |
| MODE SELECT(6) and (10) | The parameters are taken and dropped |
| MECHANISM STATUS | No changer, the door closed, the sector last read |
| GET EVENT STATUS NOTIFICATION | Polled only; the media class reports "new disc" or "disc removed" once after a change, and whether a disc is in |
| GET CONFIGURATION | The profile list (CD-ROM, current with a disc in) and the core feature |
| PLAY AUDIO (three forms) | 5/64/00: there is no audio track. PAUSE/RESUME and STOP are accepted |
| Anything else | 5/20/00, and one line in the machine's log the first time each code is seen |

A change of disc: the next command (other than INQUIRY, REQUEST SENSE, GET EVENT STATUS NOTIFICATION and
GET CONFIGURATION) fails with 6/28/00, and REQUEST SENSE alone reports the same; after that, commands that
need a disc fail with 2/3A/00 while the drive is empty. There is no unit attention after a reset: the ROM
would cope (it retries on 6/29 and 6/28, section 9), but there is nothing to report.

**Image formats.** `-cd` takes the bare data: an `.iso`, a `.cdr` (Apple's "CD/DVD master") or a `.toast`
of a data disc, which are the same thing under three names. Two other things a file with such a name can
be are not handled:

- A raw image of 2352-byte sectors (some `.bin`/`.img`/`.toast` files): it starts with the sync pattern
  00 FF FF FF FF FF FF FF FF FF FF 00 and its size is a multiple of 2352. The harness says so and stops.
  Supporting it means reading 2048 bytes at offset 16 of each 2352 for mode 1 (24 for mode 2 form 1, as
  byte 15 of the sector says): a division and an offset in the host's read callback, nothing in the model.
- A `.toast` with a header of its own, or of a disc with several tracks or sessions. Not seen and not
  described anywhere precise; the model's one-track table of contents would need the real one. `mkdisk.py
  show IMAGE` tells quickly whether a file is a plain image of an Apple CD: block 0 starts with 4552 and
  a partition map follows.

Not done: audio tracks and playing, mode 2 discs, several sessions, real check bytes for READ CD,
overlapped commands, the interrupt-for-packet variant (word 0 says the drive does not use it), Ultra DMA.

## 9. What the ROM and Open Firmware do with it (4 December 2026)

**The ROM's loader, read.** The ROM's `.ATALoad` driver (a 68k `DRVR` of about 5 KB in the ROM's resource
list) was disassembled and read; what follows is from its code, and each step that a disk image can
provoke was then seen to happen (below). It corrects section 3 in one point: the map entries are read
before the driver, to find the driver's entry, and again after it.

For a hard disk (the ATA Manager's device type 1 or 3):

1. Block 0 is read. `sbSig` must be 4552 ("ER"), otherwise error -9326; `sbDrvrCount` must not be 0,
   otherwise -9325. `sbBlkSize` is kept for step 4.
2. The descriptors are gone through in order; the first with `ddType` 0701 is taken. Nothing else is
   looked for at this stage: not FFFF, 0001 or F8FF.
3. The partition map is read from block 1, an entry a block, each of which must start with 504D ("PM");
   `pmMapBlkCnt` of the first says how many. The entry wanted is the one whose `pmParType` begins with
   the 16 characters "Apple_Driver_ATA" and whose `pmPyPartStart` equals the descriptor's `ddBlock`.
4. The low byte of `ddSize` times `sbBlkSize` bytes are read from `ddBlock` into a new block of the
   system heap: at most 255 blocks.
5. The checksum: over the first `pmBootSize` bytes, with a 16-bit counter (so `pmBootSize` modulo 65536),
   add each byte to a 16-bit sum and rotate the sum left by one; a result of 0 becomes FFFF. It must
   equal `pmBootCksum` (all 32 bits of the field against the 16-bit sum). If it does not, the next
   descriptor is tried.
6. The map is gone through again, and for each entry whose type begins "Apple_HFS" the driver is called
   at its ninth byte (offset 8) with D0 = 'BOOT', D5 = 80000000 for the first channel and 80010000 for the
   second, A0 pointing at that map entry. A result of -1 means "not this one, go on"; 0 ends the search.

`pmBootAddr`, `pmBootEntry`, `pmProcessor`, `pmPartStatus` and the signature in `pmPad` are not looked at by
the ROM. (Apple's own drivers and Drive Setup do look at them: Technote 1189.) There is no Apple_Patches
handling in the ROM: that is the patch driver's work, see section 10.

For a CD-ROM drive (device type 2), the same with these differences: IDENTIFY PACKET DEVICE must say
"packet device, CD-ROM, removable" (otherwise -1872); TEST UNIT READY is repeated up to ten times, and
REQUEST SENSE decides: 3A (no disc) gives up, 04/01 (becoming ready) waits a second; block 0 is read with
READ CD (BE, user data only, one sector, byte count limit 2048), with retries on 6/29, 6/28 and 2/04/01;
everything is counted in 2048-byte blocks; the map's entries are a 2048-byte block apart (entry n is at
byte 2048 n); the type wanted is all 18 characters of "Apple_Driver_ATAPI"; and the whole 16 bits of
`ddSize` are used. This is the second of the two maps an Apple CD carries (the first, with entries 512
bytes apart, is for after the driver has been loaded).

If no driver comes off the disk, `.ATALoad` asks the ATA Manager for a driver registered in memory and
calls that, the same way. So a disk without a driver is served once any Apple ATA driver has been loaded
from another disk, a CD for instance, but it cannot be the first.

**The ROM with a CD, seen** (`run_gossamer ROM -cd IMAGE -hdlog`; `mkdisk.py stub` and `disk --cd` make the
image: a driver descriptor map naming one driver of type 0701, a map with entries 2048 bytes apart, an
`Apple_Driver_ATAPI` partition holding a 20-byte driver that stores D5 and A0 in ApplScratch and returns
-1, and an `Apple_HFS` partition):

| Instruction | What |
|---|---|
| 183 422 000 | IDENTIFY PACKET DEVICE on the second channel (no IDENTIFY DEVICE first: the signature was enough) |
| 183 451 000 | PACKET: TEST UNIT READY |
| 183 467 000 | PACKET, byte count limit 0800: READ CD, sector 0, one sector, user data |
| 183 501 000, 183 535 000 | READ CD sector 1, then 2: the map's first and second entries |
| 183 579 000 | READ CD sector 64, one sector: the driver, as block 0 names it |
| 183 614 000 to 183 720 000 | READ CD sectors 1 to 4: the map again (one entry more than it has) |
| afterwards | Nothing more. Location 0A78 holds 80010000 and 0A7C a pointer: the stub was called, for the HFS entry, and returned -1 |

The same image with the map's entries 512 bytes apart only: sector 0, sector 1 (not "PM"), nothing more.
With a 16-sector driver: one READ CD for 16 sectors, 2048 bytes for each interrupt. With `-cd none`:
IDENTIFY PACKET DEVICE, TEST UNIT READY (2/3A/00), REQUEST SENSE for 18 bytes, nothing more. The hard disk
with the same stub (`mkdisk.py disk` without `--cd`): block 0, map entries 1 and 2, block 64, entries 1 to
4, and 0A78 holds 80000000. All of it is PIO; the ROM never used DMA, never sent INQUIRY, READ CAPACITY,
READ(10), READ TOC or a MODE command. Those belong to Apple's driver, which has not run here yet.

**What it expects next** is a real driver. On an Apple CD the first driver of type 0701 is the ATAPI
"patch driver" (signature `ptDR`), which applies the patches of the `Apple_Patches` partition and loads
the driver proper (type F8FF, signature `ATPI`); that one will send the commands of section 8's table,
most likely with DMA. The first unmodelled command will be in the machine's log by its code.

**Open Firmware.** Section 3 said that Open Firmware's `ata-disk` node would not open and that nothing
reached the IDE registers. The reasons were found, and they are Open Firmware 2.0f1's own:

1. The `ide` node's `open` is `use-ata-interface`, then `" mac-io" " ata-enable" execute-device-method`.
   After that call the child node is never opened: `open-dev` on any child of the node fails (a new,
   empty child made at the prompt as well), while the node by itself opens. With `open` replaced by one
   that leaves the call out, children open.
2. The `ata-disk` and `atapi-disk` packages call the parent's method `set-device-id`. The node has no
   such word; its word for it is `set-drive-select`.
3. `atapi-disk` also calls the parent's `reset-atapi-bus`, which does not exist either (`reset-ata-bus`
   does).

Apple's own patch for this machine does exactly these three things: the NVRAMRC that Apple's System Disk
(Multibooter) installs on a Beige G3, as posted to NetBSD's port-macppc list in March 1999 from a real
machine, redefines `open` for `ide0` and `ide1` without the call, and adds `set-device-ID` and
`reset-atapi-bus` as other names for the node's words. Real machines without the patch are reported to
fail in the same way ("can't OPEN"). So nothing was wrong with the model, and nothing was changed for it.
Typed at the prompt (with `-of boot-device=ide0:0`, so that Open Firmware probes the channels at all):

```
dev ide0 : open use-ata-interface true ;
: set-device-id set-drive-select ;
: reset-atapi-bus reset-ata-bus ;
dev ide1 : open use-ata-interface true ;
: set-device-id set-drive-select ;
: reset-atapi-bus reset-ata-bus ;
device-end
```

With these, seen:

- The second channel's node gets a child `disk`, compatible `atapi-disk` (Open Firmware has no `cdrom`
  name here). Opening it sends TEST UNIT READY, IDENTIFY PACKET DEVICE, SET FEATURES (PIO mode), then
  READ(12) for ten sectors from 0, all PIO with a limit of 2048 bytes.
- `dir ide1/disk:\` on an ISO 9660 image lists its files, and `load ide1/disk:,\HELLO.TXT;1` brings a
  file's contents to `load-base` (the argument is "partition,path"; without the comma the package opens
  the directory itself; the names are as they stand in the directory, version suffix included).
- The hard disk: IDENTIFY DEVICE, SET FEATURES, INITIALIZE DEVICE PARAMETERS, then READ SECTORS for ten
  blocks. `load ide0/disk:hello` loads a file from a bare HFS volume (no partition map) with 512-byte
  allocation blocks. On a volume with 1024-byte allocation blocks the package read the wrong block for
  the catalogue (as if the blocks were 512 bytes) and failed; whether it can do no better was not
  looked into.
- A unit address in the path (`disk@0`) leaves a number on the stack and breaks `dir`: the node says one
  address cell and its `decode-unit` gives two. Leave the address out.
- A disk with a partition map goes to the `mac-parts` package, which has `load` only: it loads the boot
  code a partition's map entry names (`pmBootSize` and its neighbours) and cannot list or load files. A
  bare HFS volume on a CD is not recognised (the label is looked for in 2048-byte block 2).
- The 30 seconds on an empty channel are Open Firmware's `identify-bus`: it waits for the signature for
  7530 milliseconds. A real machine with nothing on a channel waits as long.

None of this is on Mac OS's way: Open Firmware starts the Mac OS ROM from `/AAPL,ROM`, and the ROM does
its own disk access. It matters for a loader started by Open Firmware.

## 10. Apple's driver partitions: what is established (4 December 2026)

Sources: Apple's Technote 1189, "The Monster Disk Driver Technote" (the driver descriptor map's types,
the signatures, chaining, the patch partition, the checksum); Inside Macintosh: Devices (the Block0 and
Partition records); listings of real disks by `pdisk` in NetBSD/macppc's partitioning page (a hard disk
formatted by Drive Setup) and in pdisk's own notes on bootable CDs; and the ROM itself (section 9).

**Block 0**: `sbSig` 4552 at 0, `sbBlkSize` (16 bits) at 2, `sbBlkCount` (32) at 4, `sbDevType` and
`sbDevId` (16 each) at 8 and 10, `sbData` (32) at 12, `sbDrvrCount` (16) at 16, then eight bytes a driver
from 18: `ddBlock` (32), `ddSize` (16, in blocks), `ddType` (16).

| ddType | Technote 1189's name | What |
|---|---|---|
| 0001 | kDriverTypeMacSCSI | The first SCSI driver |
| 0701 | kDriverTypeMacATA | The first ATA (or ATAPI) driver: the only type this ROM's `.ATALoad` looks for |
| FFFF | kDriverTypeMacSCSIChained | The SCSI drivers after the first in a chain |
| F8FF | kDriverTypeMacATAChained | The ATA drivers after the first: loaded by the driver before them, not by the ROM |

**Signatures** (the first four bytes of `pmPad`, at byte 136 of the entry): `ptDR` a patch driver, `wiki`
Apple's ATA disk driver, `ATPI` its ATAPI CD-ROM driver, `CDvr` the SCSI CD-ROM driver, 00010600 the SCSI
disk driver, `DSU1` on the HFS partitions Drive Setup makes. A chaining driver finds the next one by its
signature; the ROM does not look.

**What Drive Setup writes on an ATA disk** (Drive Setup 1.8.1 or later, from the NetBSD page's listing of
a real disk): the map, 63 blocks at 1; two `Apple_Driver43` partitions of 56 blocks (SCSI: patch driver,
type 0001, then the driver, type FFFF); two `Apple_Driver_ATA` partitions of 56 blocks at 176 and 232
(the patch driver, descriptor size 21, type 0701; then the driver, size 34, type F8FF); `Apple_FWDriver`
(512 blocks) and `Apple_Driver_IOKit` (512 blocks), neither named in block 0; `Apple_Patches`, named
"Patch Partition", 512 blocks; then `Apple_HFS`. All driver partitions are named "Macintosh". Earlier
versions leave out the FireWire and IOKit partitions. Technote 1189's figures give the driver entries
`pmProcessor` "68000" and `pmPartStatus` 0000077F for the patch driver and 0000037F for the driver, and
C000007F for the HFS partition; the values on a real Drive Setup disk were not found in any source.

**Which of them a Beige G3 needs.** By the ROM's code: one descriptor of type 0701 pointing at an
`Apple_Driver_ATA` partition with a right checksum, and an `Apple_HFS` partition. The SCSI, FireWire and
IOKit partitions are not touched by this ROM's ATA path. Whether Mac OS 9 then starts with Apple's ATA
driver alone as the 0701 driver, without the patch driver and the patch partition, could not be tried:
Technote 1189 describes disks formatted that way before chaining existed, and says the patches a hard
disk may need are for the MESH SCSI chip and for partitions of 2 GB and more, neither of which applies to
an ATA disk with a volume under 2 GB.

**The patch partition** is read by the patch driver, not the ROM: its first block is a list (`numPatchBlocks`,
`numPatches`, then descriptors with a signature, version, flags, offset in blocks, size, a checksum made
with the driver checksum algorithm, and names). Technote 1189 has the structures.

**Where the drivers are in Drive Setup.** Technote 1189 says: "Resources of type 'ptDR' hold patch
drivers, resources of type 'pDES' hold patch descriptors, and resources of type 'ptch' hold patch code."
It gives no resource numbers, and **no source was found for the resource type or number of the ATA disk
driver itself** (nor of the SCSI and ATAPI drivers). The one public project that uses "the Drive Setup
2.1 ATA driver" does not say where it took it from. So `mkdisk.py drivers` does not pretend to know: it
writes every resource that is not an ordinary application resource to a file, lists them with sizes,
names and tell-tale strings, and proposes the ones that look like an ATA disk driver.

**The tools** (`tools/ppc/mkdisk.py`):

| Command | What |
|---|---|
| `lift IMAGE --out DIR` | Copies every `Apple_Driver*`, `Apple_Patches` and `Apple_FWDriver` partition of an Apple-formatted hard disk image, with its map entry's fields and its descriptor, into DIR. This is the sure way when any Apple-formatted disk image is at hand |
| `disk OUT VOLUME --drivers DIR` | A new disk of any size around a new volume, with those partitions and descriptors in their old order, the entries' fields unchanged, the block numbers new |
| `drivers DRIVE_SETUP --out DIR` | The resources out of Drive Setup (as `unar` unpacks it, with `Drive Setup.rsrc` beside it; MacBinary and a bare fork are read too) |
| `disk OUT VOLUME --driver FILE[:TYPE[:DDTYPE[:SIGNATURE]]]` | One driver given as a file: the entry gets processor "68000", the checksum over the file as the ROM computes it, signature `wiki` for `Apple_Driver_ATA` |
| `disk ... --cd` | The same laid out for 2048-byte blocks (for watching the ROM's CD loader; not an Apple CD: it has no second map) |
| `stub OUT` | The 20-byte driver of section 9 |
| `show IMAGE` | Block 0 in full, both maps where a CD has two, each driver's signature, and its checksum recomputed and compared |

`disk` now writes the checksum over `pmBootSize` modulo 65536 bytes, as the ROM counts, warns about a
driver of more than 255 blocks, and says so when no descriptor has type 0701.

Verified by running: `stub`, `disk`, `show` and `lift` followed by `disk --drivers` round-trip (the lifted
partition comes back with the same fields and a checksum that matches); the ROM reads exactly the blocks
such an image names and calls the driver (section 9); `drivers` on a resource fork made for the test, in
unar's AppleDouble form, finds and writes the resources.

**Not verifiable until a real Drive Setup or a real Apple disk image is at hand:** which resource is the
ATA driver, and whether it is stored as the bytes that go on the disk or needs unpacking first; whether
that driver starts Mac OS 9 as the only driver on the disk; what `lift` and `disk --drivers` produce from a
real disk (the structure is tested, Apple's drivers' own expectations of the layout are not: a patch
driver that looked for its partner at a fixed distance, for instance, would be upset by nothing here,
since the partitions keep their sizes and order, but that is an inference); and the HFS partition's
entry, which `disk` writes with status 40000033 and no `DSU1` signature.

## 11. The harness and the tests (4 December 2026)

| Option | What |
|---|---|
| `-cd IMAGE` | A CD-ROM drive as disk 2 (device 0 of the second channel) with IMAGE as its disc; opened for reading only. A raw 2352-byte image is refused with the reason |
| `-cd none` | The drive without a disc |
| `-hdlog` | Now also a line for every ATA command (channel and command; device, features and count; address) and for every packet (its twelve bytes), through the machine's log |

`-hd2` and `-cd` both mean disk 2: the later one on the command line wins.

`build/ppchost/test_disk`: 195 of 195. The CD-ROM part resets the same machine with a drive on the second
channel and checks: the signature after reset, DEVICE RESET and software reset, and for each drive
selected; IDENTIFY DEVICE refused, IDENTIFY PACKET DEVICE; the packet's data request without an interrupt;
a command without data; data in one stretch, cut by the host's limit, cut by the allocation length;
interrupts held back by the device control register; READ CAPACITY; READ(10) a sector to an interrupt and
all at once, READ(12), a read of nothing and one past the end with its sense data; the table of contents
in every format; the head's position; MODE SENSE with one page, all pages, the 6-byte form, a missing
page, saved values; MODE SELECT's data towards the drive; READ CD raw and cooked, READ CD MSF, READ
HEADER; MECHANISM STATUS, GET CONFIGURATION; the door lock and the eject; an unmodelled command logged
once; reads and INQUIRY through the DBDMA channel in both orders of starting, and an error under DMA;
taking the disc out and putting another in, with the unit attention, "no disc" and the event reports.

4 December 2026: `make -C tools/ppchost` clean and without warnings; `test_disk` 195 of 195; `test_cpu`:
integer 5620 of 5620, floating point 22 failed of 2054, as before; the kernel check passes with
`atapi.o` among seventeen objects, undefined symbols `memcmp`, `memcpy` and `memset`. Without `-hd` and
`-cd` the machine behaves as before (the flashing question mark with `-vram 2`).

## 12. Open, as of this evening

1. **Media.** Still the first thing; `docs/ppc/media.md` says what to bring and what to do with it.
2. **Apple's ATAPI driver against this drive.** It will be loaded from the first Apple CD and has never
   run here. Its commands are modelled from the documents, not from having seen it; the INQUIRY strings
   are our own, and Apple's later "Apple CD/DVD Driver" extension is said to accept only drives it knows
   (the driver on the CD is the one that matters for starting up). DMA under a real driver: section 6,
   point 4, unchanged.
3. **The kernel's side** (`emu68/src/psmac/psmac_ppc.cpp`, not touched here): set `host.disk_kind`, give
   a CD image as disk 2, and call `gossamerDiskChanged(machine, 2)` when the image is changed.
4. **The driver in Drive Setup** (section 10).
5. **Raw and multi-track images** (section 8).

## 13. The serial ports' DMA channels, and Mac OS 9.2.2 (7 December 2026)

A tester's "Mac OS 9.2.2 Unsupported G4s" CD image stopped at about a quarter of the "Starting Up" bar on the Pi
(the retail 9.2.1 CD starts on the same Pi). The heartbeat's `stalled:` lines (`05-kernel.md` section 17) showed
the loop: the processor kept calling a routine at 00990860 that is `li r0,0; sync; stwbrx r4,r3,r0; eieio; blr`,
a store to a DBDMA channel's control register, with r3 = F3008700, channel 7 (the receive channel of the serial
port B), and r4 = 20002000, which sets FLUSH. Disk reads had stopped at 23 324 blocks. A driver that flushes a
receive channel over and over and goes on only when something changes is waiting for what a FLUSH does on
Heathrow: the input command in hand has its residual count and status written back into its descriptor, whether
or not any byte has come.

Our channels 4 to 7 had no device behind them. Their registers were kept, but a status read showed nothing of
what the driver had set (RUN read back as 0), a program never became active, and a FLUSH wrote nothing back,
because only a command that had moved bytes was written back. So the driver's flush never "finished".

Now (`emu68/src/ppcsys/dbdma.cpp`) the four serial channels behave as Heathrow's do with nothing on the ports:

- They count as having a device, so RUN, ACTIVE and the rest read back, and their programs run.
- Output commands complete at once: what is sent goes nowhere (residual 0, status written back, the interrupt
  if the descriptor asks for one, at Heathrow's numbers 4 to 7).
- Input commands wait: nothing arrives, the channel stays ACTIVE and nothing is written back.
- A FLUSH writes the waiting input command's count (the residual, all of it unused) and the channel's status
  back into its descriptor, as when some bytes had come.

`tools/ppchost/test_disk.cpp` `testIdleChannel` checks this: FLUSH and WAKE clear themselves, RUN is kept, an
INPUT_MORE on channel 7 stays active with nothing written back until a FLUSH writes residual 16 and RUN|ACTIVE,
and an OUTPUT_LAST of 8 bytes and a STOP on channel 6 complete and stop. Before the change two of its checks
failed.

Not established: the disc is not here, so whether 9.2.2 now gets past this point is for the tester's next start
to say, and the stall report now dumps the caller's loop and the routine at CTR (`05-kernel.md` section 17) in
case it waits for something else. The 9.2.1 start, which now runs programs on these channels where before they
sat idle, has to be tried again too (on the Pi and in the native application).
