# AuroraPPC: what to bring so that Mac OS 9 can start

This page is for the owner of the machine. AuroraPPC's Power Macintosh G3 starts its ROM, shows a
picture and looks for a startup disk; it has not started Mac OS yet, because there is no whole copy of
Mac OS here to start (the archive in `inputs/` is a damaged download). Two kinds of media will do. Both
ways are prepared as far as they can be without the media, and `docs/ppc/03-disk.md` is the record of
that. The steps below say honestly where the tried part ends.

Nothing from Apple is in this repository and nothing from Apple may be put there: images, archives and
whatever is made from them belong in `inputs/`, which git ignores.

## What to bring

**Best: a Mac OS 9 installation CD as an image file** (`.iso`, `.cdr` or `.toast`). An Apple CD carries
its own disk drivers and starts a Beige G3 from the built-in CD-ROM drive, which AuroraPPC now has.

| Disc | For this machine? |
|---|---|
| Retail Mac OS 9.0, 9.0.4, 9.1 or 9.2.1 | Yes. Apple's compatibility table (article 25114) lists the Power Macintosh G3 under every version from 8.0 to 9.2.2 without a footnote |
| Mac OS 9.2.2 | There was no retail disc of it that could be confirmed. Apple released 9.2.2 as an update that needs 9.2.1 (December 2001), and on the discs that came with later Macs. So: install 9.2.1, then run the "Mac OS 9.2.2 Update" |
| "Mac OS 9.2.2 Unsupported G4s" images that circulate | A disc compiled by others, not Apple's. A tester's starts on the Pi since the serial DMA channels were mended (`03-disk.md` section 13, 7 December 2026) |
| A restore or install disc that came with another Mac (an eMac, an iMac G4, a later Power Mac G4) | Not the one to bring. Such discs are made for their machine; whether one would start or install on a Beige G3 could not be confirmed either way |
| "Mac OS 9.2.2 Universal" images that circulate | Said by those who host them to suit a beige G3; whether Apple made such a disc or someone compiled it could not be confirmed. Worth a try if nothing else is at hand |

Memory: Apple asks for 32 MB for Mac OS 9.1; give the machine 128 MB (`-ram 128`).

**Also good: a whole copy of the drag-install archive** that is in `inputs/` now ("922DragInstall", a
folder with Mac OS 9.2.2 already installed, to be copied to a disk). It has no disk driver of its own, so
the driver has to come out of the Drive Setup program inside it, or from any hard disk image that a Mac
formatted. That is the second procedure below.

**A hard disk image that a Mac formatted** (with Drive Setup, or by an emulator's Mac OS 9) with Mac OS 9
on it would be the shortest way of all: it needs no procedure, only `-hd IMAGE`.

## Is the download whole?

1. For an archive (`.sea`, `.sit`, `.bin`):
   ```
   python3 tools/ppc/mkdisk.py check inputs/FILE
   ```
   It must say that 0 % of the file repeats earlier blocks. The damaged copy says 84 %.
2. For a CD or disk image:
   ```
   python3 tools/ppc/mkdisk.py show inputs/FILE
   ```
   An Apple CD shows `block 0: signature 4552`, some drivers, and a partition map with
   `Apple_Driver_ATAPI` and `Apple_HFS` lines; each driver line ends in `checksum ... ok`. A CD image of
   a few megabytes, or one whose map is missing, is not it. (`check` may be run on an image too; a few
   per cent mean nothing there, since a disc may hold a file twice.)
3. If `run_gossamer` says the image "is a raw image (2352-byte sectors)", it has to be converted to
   2048-byte sectors first; say so and it will be added to the harness (`03-disk.md`, section 8).

## Procedure 1: start from the CD and install onto an empty hard disk

Tried so far: the ROM finds the CD-ROM drive, reads the disc's driver map and partition map, loads the
driver the disc names and calls it (with a stand-in disc). Not tried, for want of a disc: everything
from Apple's driver on.

1. Put the image in `inputs/`, for example `inputs/macos9.iso`, and check it (above).
2. Make an empty hard disk image of 2 GB:
   ```
   dd if=/dev/zero of=inputs/macos9.img bs=1m count=2000
   ```
3. Build the programs:
   ```
   make -C tools/ppchost
   ```
4. Start the machine with both, and look at the screen it has reached:
   ```
   build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom -ram 128 -adb \
       -cd inputs/macos9.iso -hd inputs/macos9.img -hdwrite \
       -hdlog -lowmem -n 3000000000 -shot inputs/screen.ppm
   ```
   `-hdlog` shows every command the CD's driver sends; a line "atapi: packet command ... is not
   modelled" names what has to be added before it goes on. `-lowmem` shows the drive queue: a line for
   the CD once its driver is in.
5. When Mac OS has started from the CD: open "Drive Setup" on the CD (in Utilities), select the hard
   disk, and initialise it. That writes Apple's drivers to `inputs/macos9.img`.
6. Run "Mac OS Install" from the CD onto the new disk, then restart without `-cd`.
7. For 9.2.2, run the "Mac OS 9.2.2 Update" on the installed 9.2.1.

Steps 5 to 7 need a mouse and a keyboard at the Mac's screen. The harness on the development machine can
only type and move the mouse by command (`-keys`, `-mouse-at`) and take screenshots; these steps are
meant for the kernel on the SE, where the image names are given in `cmdline.txt`. The kernel's side of
the CD-ROM drive is three small additions that are listed in `03-disk.md`, section 12.

Keep a copy of `inputs/macos9.img` once Drive Setup has initialised it: its driver partitions are what
procedure 2 needs, for this disk and any later one.

## Procedure 2: build the disk from the drag-install folder

Tried so far: the volume is built from the intact part of the archive with every file's type, creator
and dates; the disk around it is laid out as the ROM wants it, and the ROM reads the driver such a disk
names and calls it (with a stand-in driver). Not tried, for want of the files: blessing a real System
Folder, and Apple's driver itself.

1. Unpack the archive (two steps: the wrapping, then the files with their resource forks):
   ```
   mkdir x tree
   unar -k visible -o x inputs/922DragInstall.sea.bin
   unar -k visible -o tree x/922DragInstall.sea
   lsar -j x/922DragInstall.sea > listing.json
   ```
2. Build the volume (1500 MB here; it must stay under 2 GB):
   ```
   python3 tools/ppc/mkdisk.py volume volume.hfs 1500 "Macintosh HD" tree listing.json \
       --top "Fresh 9.2.2 Drag Install"
   ```
   It must end with "blessed ... System Folder, boot blocks from its System file".
3. Get the disk driver. Either of:
   - From a disk image a Mac formatted (the sure way):
     ```
     python3 tools/ppc/mkdisk.py lift inputs/FORMATTED.img --out drivers
     python3 tools/ppc/mkdisk.py disk inputs/macos922.img volume.hfs --drivers drivers
     ```
   - From Drive Setup in the unpacked tree:
     ```
     find tree -name "Drive Setup"
     python3 tools/ppc/mkdisk.py drivers "tree/.../Drive Setup" --out drivesetup
     ```
     This writes Drive Setup's driver resources to files and lists them. Which of them is the ATA disk
     driver is not documented anywhere that could be found, so the tool proposes candidates and prints
     the command to try the first:
     ```
     python3 tools/ppc/mkdisk.py disk inputs/macos922.img volume.hfs \
         --driver drivesetup/CANDIDATE.bin:Apple_Driver_ATA:0x0701:wiki
     ```
     Send the list (`drivesetup/resources.txt`) along if it does not start: it settles the question.
4. Look at the result, then start it:
   ```
   python3 tools/ppc/mkdisk.py show inputs/macos922.img
   build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom -ram 128 -adb \
       -hd inputs/macos922.img -hdlog -lowmem -n 3000000000 -shot inputs/screen.ppm
   ```
   `show` must print a driver of type 0x0701 and "checksum ... ok" on its line. Without `-hdwrite` the
   image file is not changed, whatever Mac OS writes: use it once the disk starts and should keep what
   is done on it.

## What could not be confirmed

- That no retail Mac OS 9.2.2 disc exists, and what the "Universal" 9.2.2 images are.
- That another Mac's restore disc refuses a Beige G3.
- The memory Mac OS 9.2.1 and 9.2.2 ask for (the 32 MB figure is Apple's for 9.1).
- Everything after "the driver is called" in both procedures: no Apple driver has run here yet.
