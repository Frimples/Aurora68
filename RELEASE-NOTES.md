# Aurora68 release notes

## 0.22 — Mac OS 9.2.2, a smooth pointer on big HDMI screens, the SE's ADB mouse at a Mac's pace (8 December 2026)

A Power Macintosh release: everything below is for `mac.cpu=ppc` except the last three items, which are for the
68k machine. Only `kernel8.img` changes (the display card's driver is inside it); keep your `config.txt`,
`cmdline.txt` and disk images.

- **Mac OS 9.2.2 starts.** The "Mac OS 9.2.2 Unsupported G4s" CD installs and starts on the Power Macintosh, on a
  Pi alone and in the SE (tester's and owner's Pi 3B, 7 December 2026). 9.2.2's start waited for the serial
  ports' DMA channels to write their status back, which ours never did; they now behave as idle real channels
  (docs/ppc/03-disk.md section 13). Kernel.
- **A smooth picture and pointer on HDMI, even at 2560 x 1440.** A whole 2560 x 1440 picture takes the Pi about a
  fifth of a second, so the pointer, typing and menus moved four or five times a second. The display card now
  tells the Pi which parts of its memory Mac OS wrote, and the Pi redraws just those rows up to 60 times a second,
  ahead of the whole picture, which still follows to keep everything right (docs/ppc/09-display-card.md
  section 5). Confirmed with a USB mouse on the owner's Pi 3 in an SE. Kernel.
- **The SE's ADB mouse at a Mac's pace.** With `mac.board=se mac.cpu=ppc` the SE's own ADB mouse is asked every
  11 ms, as a Macintosh's ADB Manager does. Before, one empty answer (a mouse moved slowly has none in many polls)
  dropped polling to every 50 ms and alternated with the keyboard's address even with no keyboard, so a slow or
  pausing mouse was read ten times a second and fast moves lost distance. Confirmed on the owner's SE
  (docs/ppc/06-se.md section 13). Kernel.
- **The display card has a hardware pointer** (version 2 of its registers; docs/ppc/09-display-card.md section 4),
  and its driver offers it to Mac OS. Mac OS 9 has not taken it up yet, so it still draws its own pointer, which
  the item above makes smooth; the driver logs its pointer calls ("card: the driver says 71...") so a log can say
  why. Kernel.
- **The translator measured on a real Pi.** With `mac.jit=on` a Pi 3B in an SE runs Mac OS 9.2.2 at the full 67
  million instructions a second, asleep half the time (docs/ppc/08-speed.md section 17). It stays off by default
  while it is tuned. Kernel.
- **Better logs when Mac OS 9 stops.** No more stall reports while Mac OS 9 sits in its idle task; when the
  processor really loops, the heartbeat prints its registers, the code around the PC and LR, and what the loads
  near the PC read. Kernel.

For the 68k machine (the IIci ROM):

- **MacQuake68k runs again.** A very long translated block could make one of its exit branches jump backwards into
  itself; blocks now end before that can happen, and a branch out of reach is logged (docs/08 item 183). Kernel.
- **`mac.framecheck=on|off`.** The checks around every C call from translated code, added for a Linux freeze, are
  on with `mac.linux` or `mac.mmu=full` and off otherwise, which gives Mac OS its speed back (docs/08 item 184).
  Kernel.
- **The SE's screen no longer freezes in colour** with HDMI as the log (`mac.console=hdmi`) or `mac.hdmi=mirror`:
  the one-screen card offers one bit only on the SE board (docs/08 item 179). Also a translator fix: the N flag of
  a `move.b`/`move.w #imm` fused with `ext`/`extb` was clear for negative values. Kernel.

Downloads: `Aurora68-0.22.zip` (the 68k Macintosh: kernel, boot files, declaration ROMs, Mac programs and the
Aurora68 Apps disk) and `AuroraPPC-0.22.zip` (the same kernel with the Power Macintosh's `config.txt`,
`cmdline.txt`, read-me and an empty `aurorappc-nvram.bin`). You add your own ROM and system software.

## 0.21 — a Power Macintosh: Mac OS 9 on the SE (experimental), a modern pointer, mouse and keyboard control panels (5 December 2026)

- **A Power Macintosh: Mac OS 9 on the SE (experimental, `mac.cpu=ppc`).** The kernel can now present a Power
  Macintosh G3 desktop (Beige G3, PowerPC 750) instead of the 68040 with the IIci ROM, and start Apple's own Beige
  G3 ROM, Open Firmware and Mac OS 9 (README, "Power Macintosh (experimental)"; `docs/ppc/`). Without
  `mac.cpu=ppc` nothing changes. What it is:
  - *A PowerPC 750 of our own* (`emu68/src/ppcsys/`): the whole 32-bit instruction set with floating point, the MMU
    (BATs, segments, hashed page table), exceptions, decrementer and time base; 5620 of 5620 integer and 2032 of
    2054 floating-point instruction tests. A translator turns PowerPC blocks into AArch64 code, with a lockstep
    check against the interpreter (`mac.jit=on`, `mac.jitmb=` for its code memory; docs/ppc/08).
  - *The Beige G3's chips:* Grackle, Heathrow and its interrupts, the VIA and Cuda with ADB, NVRAM and the clock,
    the IDE disk and an ATAPI CD-ROM drive (disk and CD images on the SD card), MESH SCSI, the serial ports, the
    on-board ATI video.
  - *A display card of our own* (docs/ppc/09): a PCI card with its own Mac OS native driver and Open Firmware ROM,
    built in this repository (`mac/display_card/`, `tools/mac/elf2pef.py`, `tools/mac/mkcardrom.py`). In an SE
    there are two: the SE's screen as a true 512 x 342 one-bit monitor, which Mac OS draws in black and white as
    the original Macintosh did, and the HDMI monitor at its own size, read from its EDID or `aurora68-display.txt`
    (2560 x 1440 tested), as a second monitor of the same desktop. `mac.display2=off` leaves HDMI out,
    `mac.display=ati` brings back the ATI. Its 60 Hz interrupt moves the pointer.
  - *In the SE* (`mac.board=se mac.cpu=ppc`): the SE's screen, its ADB keyboard and mouse (polled every 11 ms
    while the mouse moves), USB keyboards and mice, and the SE's SCSI bus through its 5380 (a BlueSCSI is found
    and can be started from; `mac.sescsi=off|real`).
  - *On a Pi alone* (`mac.board=solo mac.cpu=ppc`): HDMI at the monitor's size with the Mac's screen in its
    proportions, USB input, the SD card's images, WiFi or Ethernet for the remote control.
  - *Checked on hardware:* the owner's SE with a Raspberry Pi 3B, Mac OS 9.2 to the Finder from the SD card, both
    screens and the pointer (5 December 2026). Not yet: the SE's floppy and sound under Mac OS 9; a real G3's speed.
  You supply the Beige G3 ROM (79D68D63 or 78F57389, 4 MB) and Mac OS 9; `release/ppc/READ-ME-FIRST.txt` says how
  to make the card; the release has its own zip for it, `AuroraPPC-0.21.zip` (the same kernel, the Power
  Macintosh's `config.txt` and `cmdline.txt`, an empty `aurorappc-nvram.bin` for its settings). Kernel, Mac driver
  and tools.
- **The kernel's clock follows the SoC's system timer** once the PowerPC machine starts (`psmac_counter()`,
  docs/ppc/05 section 15): resets of the ARM counter seen on some Pis no longer stop it. The 68k machine reads the
  ARM counter as before, through the same function; it has not been retried on hardware since. Kernel.

- **A modern pointer for USB and Bluetooth mice** (docs/09 "The pointer"). Slow movements are finer and fast ones go
  further, along a smooth curve; fractions of a pixel are kept; a click holds the pointer still within a few pixels, so
  clicks and double-clicks stay where they were aimed and drags still land exactly. `mac.pointer=classic` for the old
  one count, one pixel; `mac.pointerspeed=`, `mac.pointeraccel=`, `mac.pointerdrag=` to adjust. Kernel.
- **Aurora68 Mouse, a control panel for the pointer.** Modern or Classic, sliders for speed, acceleration and steady
  clicks, and the pointer's curve drawn live as you change them. Changes apply at once and are kept on the SD card
  (`aurora68-pointer.txt`), so they hold from the next start even with extensions off. In Extensions (to install);
  System 7 puts it into Control Panels. Mac programs and kernel.
- **Aurora68 Keyboard, a control panel for the Pi's keyboards.** A key tester (a keyboard drawn with each key lit while
  held), a key map (any key can become another key or a combination such as Command-Shift-3, a Mac key a PC keyboard
  lacks such as Power or Help, or a volume key; Option and Command can be swapped), and a page of the Mac's special keys
  and the PC keys that give them. Kept on the SD card (`aurora68-keyboard.txt`). Mac programs and kernel.
- **Media keys.** A Bluetooth keyboard's volume keys, mute and knob change the Mac's volume; play/pause, next,
  previous and stop control Aurora68 Play; any of them can be mapped in Aurora68 Keyboard. Kernel.
- **The scroll wheel scrolls.** Each notch of a Bluetooth mouse's wheel becomes three presses of the up or down arrow
  key (or Page Up / Page Down, or nothing: Aurora68 Mouse, `mac.wheel=`); a tilt wheel gives left and right. Kernel.
- **Aurora68 Play 1.9.** The Library's song lists in columns (#, Song, Artist, Album, Time); the arrow keys move the
  Library's selection again; the volume slider is the Mac's own volume (the Sound control panel's and the keyboard's
  volume keys); a keyboard's Play/Pause, Next, Previous and Stop keys work without any mapping; and Controls >
  Equaliser... (Command-E): ten bands and a preamp done on the Pi, with the curve, live level meters and 22 presets,
  kept with Play's settings; album covers in full colour on a screen of thousands or millions of colours (the
  Library's list too), which needs the music server from this release. Mac programs, kernel (the equaliser needs this
  kernel8.img) and the music server.
- **Aurora68 Sound in the Sound control panel.** "Aurora68 Sound Card" is listed in Sound Out next to Built-in, so it
  can be chosen again after choosing Built-in. Mac programs.
- **Media and volume keys change the Mac's volume** (the Sound control panel's level, so the panel, Play and the keys
  agree) instead of the Pi's own output level. Aurora68 Keyboard shows that level and lights the left or right
  Shift, Control, Option and Command key of a keyboard on the Pi. Kernel and Mac programs.
- **Bluetooth keyboards connect during the WiFi's start-up** (docs/08 item 172b). While the WiFi joins and gets its
  address, Bluetooth now keeps listening at 4.7 % of the radio instead of stopping for 10 s each time, so a keyboard
  switched on with the SE connects in under a second rather than after 10 to 20 s. Kernel.

## 0.20 — the SE's floppy works, Debian Linux on the SE (experimental) (30 November 2026)

- **The SE's own floppy drive: format, read and write** (docs/08 items 153 to 167). Before this release a floppy put
  into the SE spun and nothing more, and an Initialize ended with "Initialization failed". On the owner's SE (800K
  drive, System 7.1) a disk now formats Two-Sided, verifies, mounts, and takes a file written to it and read back
  (30 November 2026). What it took:
  - *The internal drive on either connector.* The SE has two internal floppy connectors and the kernel selected one;
    it now asks the drive on each before the Mac starts and uses the one that answers (`mac.sedrive=auto`, the
    default; `0` the upper, `1` the lower). The owner's drive was on the other one.
  - *Every byte written in time.* An 800K disk takes a byte every 16 microseconds and one late byte spoils the sector
    or the whole track. Inside a sector the kernel now does nothing but the Mac's bus cycles: no log, no screen
    rows, no heartbeat; VIA1 port A (which the ROM's floppy loops read before each byte) is answered from the
    kernel's copy; the IWM's data bytes are posted; the HDMI picture is not converted while the floppy is in use
    (it stands still and moves again in the pauses).
  - *The ROM's floppy driver translated before the Mac starts* (`mac.iwmprewarm=`). The JIT translates code the
    first time it runs, tens of microseconds each time, and in the middle of a sector that was enough. The IIci ROM
    holds more than one floppy driver; the whole of the one the SE runs (2,697 blocks) is translated at start.
  - *An unreadable disk asks to be initialized again.* Aurora68's own programs pass a disk event to the system
    (DIBadMount), so the "This disk is unreadable" dialog appears while one of them is in front.
  - *The log follows each sector the Mac reads* (`[PSMAC:IWM]` lines): how many were whole, how many lost a byte
    (the kernel's timing) and how many came back with wrong values with every byte in time (the disk).
  Over the owner's runs 6.7 million bytes were written and none was late. The disks at hand were old high-density
  disks, which an 800K drive writes only marginally: one in four formatted, and on that one about one sector read in
  forty is retried, all of them sectors that came back damaged with every byte in time (the disk's surface). Another
  tester reads and writes 800K disks with a Floppy Emu. Not yet tried: real 800K disks, an external drive, a 400K drive, the Plus and 512K boards. Kernel and
  Mac programs.
- **400K (One-Sided) disks with QuickTime 2.5.1 installed: the Finder cannot write to them** (docs/08 item 168).
  A disk formatted One-Sided on the SE is an MFS disk; with the QuickTime 2.5.1 extension loaded, the Finder's
  Close of the disk's Desktop file asks the floppy for a sector at an impossible position, the file stays open,
  copies end with error -2 or -3 and Erase Disk says there are open files. With QuickTime out of the Extensions
  folder the same disk writes, erases and copies (twice on the owner's SE); 800K disks and reading are not
  affected, and so far nothing points at the floppy or the kernel (every sector is read and written whole). Until
  the cause is found: take QuickTime out to write 400K disks. `mac.fstrace=on` records the File Manager's calls
  on a floppy in the log, for a report.
- **An invalid read no longer stops the Mac for good** (docs/08 item 169). A program that followed a pointer read
  from an address with nothing behind it froze the whole SE, pointer included (seen on the owner's SE while the
  400K trouble was chased). The answer of such a read is now a 68k address, and following it is one more harmless
  read. Kernel.
- **Debian m68k Linux on the SE, experimental** (docs/27; the branch `linux`, merged on 30 November 2026). With
  `mac.linux=vmlinux` the kernel starts an m68k Linux kernel directly, without Mac OS, on the emulated 68030 MMU
  (`mac.mmu=full`), and presents the machine to it as a Macintosh IIci. `linux/build-debian-image.sh` in this
  release builds the kernel (Linux 7.3.6) and a Debian unstable disk image on a Mac with OrbStack or Docker Desktop.
  On the owner's SE: Debian to its login prompt; the SE's keyboard and the Pi's USB and Bluetooth keyboards at the
  console; DHCP, IPv6, SSH and apt over the Pi's WiFi; the disk image as a fast virtio disk (9.7 MB/s read, 2.4 MB/s
  written, against 1.7 and 0.95 through the SCSI chip); the console on the HDMI screen in colour
  (`mac.linuxscreen=hdmi`); a random seed from the Pi's hardware generator, so Linux's start does not wait for
  entropy. **Known:** Linux froze twice on the owner's SE after hours of use; this release catches that freeze
  where it was seen, recovers when it safely can and records it in the log, but the cause is not found and the
  catch is not yet tried on the SE (docs/27 sections 11 and 13). Only one screen at a time; `reboot` starts Mac OS.
  Without `mac.linux=` nothing behaves differently. Kernel and release (`linux/`).
- **Films and music videos no longer leave pictures on other windows either** (docs/08 item 171, docs/16 "Drawn over
  another window"). The video decoder card drew each picture with the window's region as it was when
  the picture began, as the Apple II and PC cards did; it now looks at the region between bands of a picture, gives the
  picture up and draws it again when the region changed, and asks Aurora68 Play 1.8.2 and Aurora68 Video 1.2 to have
  the Mac repaint what it still drew over another window (also in the background). Kernel, Aurora68 Play and Aurora68
  Video; an older Play or Video with the new kernel draws as before.
- **A program's changed code is always run** (docs/08 item 170). The JIT checks a translated block of the Mac's
  code against the code itself after the Mac clears its instruction cache, but the check left out the branch that
  closes a loop: a loop whose end had changed kept its old translation. That is the likeliest reason Octavo once drew
  Times 11 with wrong letters on its first launch after being copied in. `mac.jitcheck=1` checks every block on every
  entry (slower) and logs code that changed without a cache flush. Kernel.
- **MacMAME 0.28 quits again.** Quitting it hung the Mac with the sound card as the output device: Aurora68 Sound
  closed the device when a second instance closed, and stopped answering the sound manager while a source was still
  open. It now counts its instances and keeps answering (docs/08 item 152). Checked on the owner's SE. Mac programs.
- **`aurora68.py push` takes Macintosh archives** (docs/13): BinHex (`.hqx`) is decoded on the computer and sent as
  MacBinary, StuffIt and Compact Pro archives are unpacked with `unar` and their folders sent, a file's resource
  fork and Finder info go with it on macOS (also from AppleDouble `._` files), and dates are the Mac's local time.
- **A Shut Down is not a crash.** System 7's Shut Down (SysError 42 on a machine without soft power) was recorded as a
  crash; it is now logged as a shut down and the log is saved to the card.
- **System 7.6.1** starts from a card image (a tester's report, README).

## 0.19 — A/UX 3.1.1 on the SE (experimental), the Pi 3A+, pairings that move with the card (28 November 2026)

- **A/UX 3.1.1 on a real Macintosh SE, experimental** (docs/23 to docs/26; the branches `mmu-experimental`, `aux-net`
  and `aux-hdmi`, merged on 28 November 2026). With `mac.mmu=full` the kernel gives the Mac a complete 68030 MMU
  (every table shape, PTEST, PLOAD, PFLUSH, PMOVE, MOVES, the 68030's bus error frames), on which A/UX 3.1.1 starts
  from a disk image served as a SCSI disk (`scsi.disk=AUX.dsk:0 mac.boot=scsi mac.ram=64`) and System 7.1's Virtual
  Memory runs. Under A/UX, on the owner's SE with a Pi 3B:
  - *Keyboards and mice:* the Pi's Bluetooth and USB devices appear as two ADB devices beside the SE's own
    (`mac.adb=auto`, the default; `mac.adbspeed=` for the pointer). Bluetooth checked on the SE; USB not yet reported.
  - *Networking over the Pi's WiFi:* `mac.auxnet=on` adds a NuBus Ethernet card of the kind A/UX's own `ae6` driver
    drives (slot $D). After `newconfig` and the addresses in `/etc/NETADDRS`, A/UX pings, reaches the internet and
    takes telnet sessions. No DHCP: A/UX 3.1.1 has none (docs/24).
  - *The HDMI monitor as a second screen:* the HDMI card sits in slot $A with its own interrupt and its frames at
    slot $A's addresses; 2560 x 1440 in millions once A/UX's Macintosh environment runs in 32-bit mode
    (`/mac/bin/mac32`), black and white in its 24-bit default (docs/26). Needs this release's `aurora68-se.declrom`.
  Without `mac.mmu=full` nothing behaves differently from 0.18. Known limits: docs/23 section 12.8 and docs/25.
- **The Raspberry Pi 3A+ on real hardware** (27 and 28 November 2026; before, in QEMU only). Three things kept the
  first one from working. Its firmware loads the 3B+'s device tree (`bcm2710-rpi-3-b-plus.dtb`: `get-firmware.sh`
  fetches it). Its WiFi and Bluetooth firmware (the 43455 set) was only looked for in the container, and a container
  made for a 3B has none: the kernel now also reads the files of the board's own chip from the card's
  `wifi-firmware/` folder or its root (`[CARD] N WiFi/Bluetooth firmware files read from the card`). Its Bluetooth
  chip's flow-control lines are wired to the Pi, unlike the 3B's, and were left idle, so the chip never answered:
  the kernel tries three set-ups of them in turn and keeps the one that answers. On the owner's 3A+ with 0.19, A/UX
  runs with the WiFi and a Bluetooth keyboard and mouse (28 November 2026). Kernel only.
- **Bluetooth pairings that move with the card.** A paired keyboard looks for the Bluetooth address it was paired
  with, and every Pi's chip has its own. The address is now recorded in `pairings.txt` the first time a paired
  device connects (`bt.local=`), and any Pi the card is put into gives its chip that address at start (Broadcom's
  own command for it). Checked on the owner's SE: pairings made on the 3B worked on the 3A+ with 0.19. Kernel only.
- **The WiFi's state in a saved log.** While the WiFi is not connected its `[WIFI]` line comes again every minute,
  with the Pi's board code, so a log saved later still says why; under A/UX the `MOVES` trace no longer fills the log.
- **A word or long read that runs from one VIA register into the next** (28 November 2026, docs/23 section 24).
  On the SE, Plus and solo boards the kernel answered such an access with the first register's byte
  for every byte; a 68030 makes one byte cycle per byte, each at its own register. A/UX's kernel times its delay
  loops that way (`MOVE.W $11FF(A1)`: timer 2's low byte at $11FF, its high byte at $1200), got the low byte twice,
  and stored a TimeDBRA of 75 to 92 on most starts of the owner's SE; AppleTalk in A/UX's Macintosh environment
  divides by TimeDBRA / 100, so those starts ended in "divide by zero". Such accesses are now served a byte at a
  time (`[PSMAC:SE] a 2-byte read at 50f011ff runs across VIA registers 8 and 9` in the log). Mac OS itself was not
  seen to make one. Three earlier tries at this bomb (a floor under TimeDBRA, a raise in the Mac's memory, a timer
  read every eighth turn of a delay loop) were built on a wrong reading of the cause and are taken out again.
  Checked on the owner's SE: TimeDBRA 8,598 under A/UX, three starts in a row without
  the bomb; and in the testbed (A/UX in MAME's SE, System 7.1 on the solo board). Kernel only.

## 0.18 — the Aurora68 programs on a disk of their own, the remote control found by ARP, WiFi beside Bluetooth (27 November 2026)

- **The Aurora68 programs on a disk of their own, mounted beside yours** (27 November 2026). The release's HFS image
  of the programs is now `Aurora68-Apps.img` in the card's root (4 MB, the volume "Aurora68"; it was
  `Mac/Aurora68-Utilities.img`, which nothing mounted). The kernel takes disk images named `Aurora68*` after the
  user's own, so it is never SCSI ID 0 on the solo board or ahead of a System disk; it counts as one of the four
  images, and a `mac.image=` list must name it. Tested on the solo board in QEMU from an SD card image with
  `Aurora68-Apps.img` copied before `sys710pi.image`: the System disk was SCSI ID 0, System 7.1 reached the Finder
  and the disk "Aurora68" was on the desktop beside it (`docs/img/apps-disk-beside-startup.png`). Kernel and release.
- **The remote control on the WiFi, found by ARP, with or without TCP/IP on the Mac** (docs/08 item 149, docs/13
  "Addresses", 25 November 2026; the owner's MacBook could not resolve the Mac's address on a mesh WiFi, and under
  A/UX's Mac OS the kernel had no address at all). In the shared mode (the WiFi's default) the kernel answers ARP for
  the Mac's address itself, keeps the Mac's last WiFi address in `macip.txt` on the card and answers on it from the
  start (after two ARP probes, given up if another device has it), announces it with a gratuitous ARP, and answers a
  ping the Mac has not answered within half a second. The heartbeat's `[REMOTE]` line now says how many ARP requests
  arrived, how many were for the Mac's address and who answered them (before, it counted 0 in this mode whatever
  happened). Kernel only.
- **A/UX Startup runs with Aurora68 Machine installed** (docs/08 item 150, 25 November 2026; it said "No SCSI disk
  port", IN-8, because the extension answered "Macintosh SE"). A/UX Startup (by its name, or its creator `SASH` for a
  renamed copy) gets the ROM's own answers from Gestalt `'mach'` (11) and SysEnvirons (9); every other program still
  hears Macintosh SE. Aurora68 Machine only.

- **WiFi with Bluetooth on, in an office with several access points on one network** (docs/08 item 147, 25 November
  2026; the owner's SE was thrown off every few seconds, and stayed connected with `bt=off`). Bluetooth: two LE
  keyboards and mice had asked for a 7.5 ms connection interval and got it, which on the Pi 3B's shared antenna left
  the WiFi too little time; now, while the WiFi is in use, a request under 15 ms (22.5 ms with two LE devices) is
  refused and a link under it is moved up to it (`bt.lefloor=`, 0 for the old way). WiFi: an aborted scan is noticed
  and scanned again; the strongest access point of the network is chosen, one that disconnected us or could not be
  joined is passed over for a minute or so, and after a lost link the next is joined at once; the firmware's own
  roaming is followed (`roamed to ...`) and turned off for the session when its attempts drop the link
  (`wifi.roam=auto|on|off`, `wifi.minrssi=`). Kernel only.

## 0.17 — larger disks, Apple II disks from the Mac, the floppy's figures (25 November 2026)

Since 0.16, in short: disk images larger than the Pi's memory, served from the SD card, and `hfsgrow.py` to move a
startup disk to a larger image (confirmed on the owner's SE: a 1 GB copy of the 95 MB startup disk, all 475 files
compared, starts the Mac, served from the card with no errors); Apple II disks from any Mac volume; Bluetooth set up as
Raspberry Pi OS does it (confirmed: the keyboard and the mouse connect with the WiFi up, and come back by themselves
after being switched off); no more Apple II or PC pictures left on other windows; SD card and USB stick disk icons;
and the floppy: a guard on the IWM's read timing and its figures in the log, not yet tried on a real drive. Copy the
new `*.declrom` files to the card (PiDisk's icons) and install the new Aurora68 Disk if you use it.

- **Apple II disks from the Mac** (docs/20 "Disks from the Mac", docs/08 item 143, 24 November 2026; the owner keeps
  folders of Apple II images on the Mac and the NAS, and the Apple II card offered only the SD card's root). Aurora68
  Apple II 1.2 puts images from any Mac volume (the startup disk, a SCSI disk, an AppleShare volume, a floppy) into the
  Apple's drives: Disks > Insert Disk... (Standard File, the image files only), the Disks menu's six units (empty:
  insert into it; full: eject), images dropped on the program's icon (drive 1, drive 2, then the HDs), and an "Apple II
  Disks" folder beside the program, listed as submenus. Floppies and 800K disks are read into the card's memory and
  what the Apple writes goes back into the Mac's file 2 s after its last change (at once at eject, power off, reset and
  quit); hard disk images up to 32 MB and more are read on demand, the Apple waiting for each piece, the Mac never
  waiting for the Apple. Quitting writes everything back first; a program that dies takes its disks out of the Apple.
  The SD card's images work as before. Kernel (with the Apple II card) and Aurora68 Apple II; Aurora65 has a block card
  that can wait for its host.

- **Disk images larger than the Pi's memory, and a larger startup disk with everything on it** (docs/08 item 142, 24
  November 2026; the owner's 95 MB startup disk was full). A disk image on the card larger than 256 MB, or one that does
  not fit in the memory the Pi has left, is no longer refused: it is served from the card as the Mac asks, through a
  16 MB cache with read-ahead, and what the Mac writes goes back into the file 2 seconds after its last write (10 at
  most), at once when the Mac restarts or says it may be switched off, never changing the file's size or the card's
  FAT. Up to 4 GB (FAT32's limit; System 7.1's HFS stops at 2 GB). Images of 256 MB or less that fit are read into memory
  as before, so nothing is slower for them. `mac.imagemode=ram|card|auto` and `mac.imagecache=MB` choose.
  `tools/mac/hfsgrow.py` (Python 3 only) makes a larger copy of an HFS image: boot blocks, every file with both forks,
  types, creators, Finder flags, dates, the blessed System Folder, the volume's name; a partition map and its driver are
  kept. docs/guide.md "A larger startup disk" has the steps. Also fixed: while an image was still being read into memory, the
  PC or Apple II card reading its own disk at the same moment could put two commands on the SD card at once. Kernel only.

- **Bluetooth as Raspberry Pi OS runs it, and what a pairing could break** (docs/08 item 141, docs/21, 25 November
  2026; the owner's SE: pairing the LE keyboard again stopped the WiFi, then the machine seemed locked). LE links are
  asked for at 30-50 ms as Linux does (they were 7.5-15 ms). A device's request for other parameters is checked as Linux
  checks it, and floored at 15 ms where its range allows. A pairing's connection attempt and the LE side of Look for
  Devices take a quarter of the radio, not half. The host survives bytes lost on the Pi 3B's UART, which has no flow
  control: a command with no answer is given up after 2 s, the ACL buffers of a link that went come back, a header that
  makes no sense is dropped, and the UART is drained during the card's writes and between the service loop's parts.
  Before, any of these could leave Bluetooth dead with the Mac in the pairing dialog. The pairing dialog closes when
  Bluetooth is not ready, and after two minutes in any case. The heartbeat has `[BT]   UART:` and `[BT]   LE link`
  lines. Kernel and Aurora68 Menu Extras.

- **The Apple II and PC windows no longer leave pictures on other windows** (docs/08 item 144, docs/20 "Drawn over
  another window", 24 November 2026; the owner's SE: a Finder window dragged over a busy Apple II window kept a strip
  of the Apple's screen). The card looks at the window's visible region again while it draws and gives up a picture
  when the region changed; what it still drew over another window is repainted by the Mac (PaintBehind, from
  Aurora68 Apple II 1.3 and Aurora68 PC 1.3, also in the background). The video decoder card is not changed yet.
- **Disk icons:** a card image (and the Mac Exchange folder) shows as an SD card on the desktop, a USB stick as a USB
  stick; Get Info's where says "SD card" or "USB drive" (PiDisk in the declaration ROMs, 24 November 2026).
- **Compact Macs on real hardware:** testers run a Plus and a 512Ke. On the 512Ke the serial ports work. A hum from
  the Plus's speaker came from its PicoPSU-style supply's -12 V rail, not from Aurora68 (docs/18, section 7).
- **The floppy on the compact boards** (docs/08 item 146, 25 November 2026). A read of the IWM that finds a byte is
  kept at least 2 us (`mac.iwmgap=`) from the next access, so a fast 68k cannot read the same byte twice; while the
  floppy is in use the heartbeat prints a `[PSMAC:IWM]` line (reads, their spacing, the guard's waits, stalls and the
  job behind each, the Sony driver's failed reads and last error), and the screen's rows and other errands wait while
  the floppy is busy. On the Plus, 512Ke, 512K and 128K the IWM's mode is translated for their 7.8 MHz clock (the IIci
  ROM writes the SE's), without which no floppy could be read there; on the 128K and 512K the 400K drive's speed is set
  for each zone from the 64K ROM's own table (a ROM patch on Seek, `mac.floppyspeed=`). Tried only in MAME, where the
  drive's bytes decode but no read completed through the testbed's slow bridge; the owner's SE is next. Kernel only;
  `Aurora68 IO Test` (in mac/build) is the test.

## 0.16 — Bluetooth and WiFi together on the Pi 3B (24 November 2026)

Since 0.15, in short: Bluetooth no longer crowds the Pi 3B's WiFi off the air (confirmed on the owner's SE: WiFi gets
its address with Bluetooth on), `bt.scan=`, and `eth=off` documented for a Pi whose wired port is not used. A USB
keyboard draws its power through the 68000 socket: if Aurora68 Status shows under-voltage, use the SE's own keyboard
or a powered USB hub.

- **Bluetooth leaves the WiFi its time** (docs/08 item 140, 24 November 2026; the owner's Pi 3B: "WiFi is connected
  but gets no IP address", and an address again with `bt=off`). On a Pi 3B the WiFi and Bluetooth share one antenna.
  0.15 kept a fast page scan on for good and, while a paired LE device was away, an LE scan for half the radio's time,
  so with a mouse that never came back Bluetooth held about two thirds of it. Now the scans are fast only for a minute
  after the start, a Connect or pairing, or a link that went down (a third of the radio at most, and the page scan only
  while a Classic device is away), then slow (about 3 %), and after five more minutes with nothing heard the LE scan
  only 10 s in every five minutes (Connect in Aurora68 Bluetooth looks at once). When the WiFi joins and whenever the
  Mac asks for its address over it (DHCP), Bluetooth stops scanning for 10 s. `bt.scan=auto|fast|slow|off` chooses;
  the heartbeat's `[BT]   radio:` line says what runs, and the WiFi's start logs the NVRAM's Bluetooth coexistence
  mode. Kernel only.
- **Which network card the Mac sees first** (docs/08 item 140): on a Pi 3B the wired port is slot 9's first card
  (`.ENET` unit 0) whether or not a cable is in, as it has been since 0.12; programs that take the first card (MacTCP,
  Aurora68 Network, a Riptide interface line without `card=wifi`) then use the dead port. `eth=off` takes it out, and
  the WiFi becomes the only card. Riptide without an interface line, or with RiptidePrefs' own lines, opens both.

## 0.15 — a clock in the menu bar, no more stuck keys, Bluetooth before the Mac starts (24 November 2026)

Since 0.14, in short (the entries below and docs/08 items 135-139 have the detail):

- **Aurora68 Menu Extras**: a clock beside the Wi-Fi and Bluetooth icons, digital or analog, with macOS's options,
  and the icons kept clear of a program's menus on the SE's 512-pixel menu bar. It replaces Aurora68 Wi-Fi &
  Bluetooth and moves the old extension aside by itself.
- **No more "key held down"**: releasing a modifier on a Bluetooth or USB keyboard left it down for the Mac, so clicks
  became Shift- or Command-clicks. Each keyboard and mouse now keeps its own state, and one that goes away releases
  what it held. The fix is in the declaration ROMs' input driver: replace the `*.declrom` files on the card.
- **Bluetooth in Setup and Recovery**: pair, connect and forget keyboards and mice from the recovery page or
  `aurora68.py recovery bt`, drive the recovery menu with a Bluetooth keyboard or mouse; keys held from power-on
  (Shift for extensions off) now reach the Mac; Bluetooth is ready about three seconds sooner; on the Pi 3B a
  paired LE mouse beside a connected LE keyboard is looked for by the Pi's own scan.
- **Not in this release's kernel**: the Aurora68 PC Card and the new Aurora68 Apple II Card (below) are built only
  with `-DPSMAC_PC=ON` / `-DPSMAC_A2=ON` and their emulation libraries, which are not published yet; their programs
  are in the release and show "(no card)" with this kernel. The PC card's fixes from its first runs on a real SE are
  in (below).

Since 0.14:

- **The PC card on a real SE** (docs/08 item 138, docs/19-pc-card.md, 24 November 2026). Its first runs on the owner's
  SE found four faults, all fixed: after Aurora68 PC quit, the card went on drawing through the closed window's freed
  region (the PC's screen over the Finder); with the SE's screen as main and HDMI beside it a window that straddled
  the two was drawn on the SE alone; the PC's slices on the HDMI audio core made the sound crackle (it now gives
  audio a turn at least every millisecond); and a disk the PC could not open said nothing (now a box over the
  window and a log line say why; `cmdline.txt` saved with Windows line endings no longer spoils the last option).
  Aurora68 PC 1.2 tells the card when its window goes, also when it is ended any other way; the Apple II card has
  the same fixes.
- **No more "key held down" after a Bluetooth or USB keyboard** (docs/08 item 139, 24 November 2026; the owner's SE
  after Aurora68 PC: every Finder click selected several icons). Shift, Command, Option or Control let go on a Pi
  keyboard stayed down in the Mac's KeyMap until the next key or click from the Pi, so the SE's own mouse's clicks were
  Shift- or Command-clicks; Aurora68 PC's capture key, Control-Option-Command-P, left three of them down at once.
  `.PiInput` now updates KeyMap the moment a modifier changes, takes out only what it put in (the SE keyboard's Shift
  is no longer taken away by a click from a Bluetooth mouse), posts one mouseDown and one mouseUp however the buttons
  change in between, and keeps the right button's Command from the press to the release. In the kernel each keyboard
  and mouse has its own state (a USB mouse's report no longer lets go of a Bluetooth mouse's button), a device that
  disconnects with a button or key down lets go of it (Classic Bluetooth mice did not), and the startup keys' KeyMap
  bits are handed over cleanly when `.PiInput` opens. New: `mac.rightbutton=cmd|ctrl|none`, and `mac.inputtrace=N`
  (Setup and Recovery's Diagnostics tab) with an `[INPUT]` heartbeat line. **Needs the new declaration ROM**
  (`aurora68-se.declrom` / `aurora68-512x342.declrom`) as well as the new kernel.
- **Bluetooth: a paired LE mouse beside a connected LE keyboard on the Pi 3B** (docs/08 item 139). On the 3B's
  Bluetooth 4.1 chip the host's own scan now looks for every paired LE device that is away (it was only for those with
  a private address; the others were left to the chip's accept list, which never connected the owner's mouse while the
  keyboard was connected), and starts afresh every 30 s. The heartbeat names each connected device and says, for each
  paired one that is not connected, what is being done for it, when it was last heard advertising and the last error.
  Names come back from `pairings.txt`.
- **Bluetooth keyboards and mice in Setup and Recovery, and startup keys from them** (docs/guide.md "Setup and Recovery",
  docs/08 item 136, 23 November 2026). Setup and Recovery shows Bluetooth's state, the devices connected and a
  keyboard's passkey on the screens, and pairs, connects and forgets from a new Bluetooth tab on the page, from the
  keyboard menu or with `aurora68.py recovery bt`; pairings go into `pairings.txt` for the next start. A paired
  keyboard works the recovery menu as a USB keyboard does; a mouse moves through it. In every start the keys held on
  the Pi's keyboards reach the Mac before its own input driver opens, so **Shift held from power-on gives
  "Extensions off"** with a Bluetooth or USB keyboard (tried in the testbed). Bluetooth is ready about three seconds
  sooner (the chip's firmware is sent at 921600 baud, `bt.fwbaud=`), a waking keyboard is answered sooner (a faster
  page scan), and an LE mouse with a private address reconnects on the Pi 3B, whose Bluetooth 4.1 chip cannot resolve
  such addresses itself (the open issue "Bluetooth mouse stopped reconnecting on the Pi 3B"; to be confirmed on the
  Pi). Only a simulated Bluetooth host could be tried here: real pairing and reconnect times are for the owner's Pi.

- **The Aurora68 Apple II Card: an Apple II in a window on the Mac's desktop** (docs/20-apple-ii-card.md, docs/08 item
  137, 23 November 2026; not in the release kernel yet). A NuBus card in slot $E that exists only in the Pi: an 8-bit Apple
  II (Aurora65: the II, II+, IIe, enhanced IIe and IIc) runs on a Pi core, and the new program **Aurora68 Apple II** shows it
  in an ordinary window, 1:1 on the SE's screen (280 x 192 for 40 columns and hires, each Apple pixel one Mac pixel; 80
  columns at 480 x 192) or scaled, in colour on HDMI. Keys typed in the window go to the Apple (Command is Open-Apple,
  Option Solid-Apple, Control-Command-Delete is Control-Reset); the Apple II menu powers it on and off, resets it and
  chooses the model; the Disks menu puts 5.25" and block images from the card into its drives, and **what the Apple writes
  is saved into the image on the SD card** (as the PC card does). It needs a kernel built with `-DPSMAC_A2=ON` (Aurora65's
  library linked in), `a2=on` and **a dump of your own Apple's ROM** on the card (`apple2e-enhanced.rom` ...: Aurora68 has
  no Apple ROM, and says so if none is there). With the PC card in the same kernel the two share their Pi core, **the
  front window's machine first** (`guest.floor=1` by default leaves one turn in eight to the other; `guest.floor=0` gives it
  only what is left: the owner's choice). Aurora68 PC 1.1 says when its window is in front. The normal kernel is unchanged.
  Tested with the card's own code on the host (Aurora65's test ROM and disks, every pixel of a hires picture checked, a
  block written by the Apple found in its file) and in the testbed's QEMU; the owner's Pi and ROMs are the real test.
- **A clock in the menu bar, and the menu bar's extras out of the way of the program's menus** (docs/09 "Aurora68 Menu
  Extras", docs/08 item 135, 23 November 2026). The extension that drew the Wi-Fi and Bluetooth icons is now
  **Aurora68 Menu Extras** and has a clock beside them, as macOS has: the time ("Mon 5:47 PM"), or a small clock face;
  a press on it shows the full date and the options of macOS's Clock (View as Digital or Analog, Show the Date, Show
  the Day of the Week, Show AM/PM, Use a 24-Hour Clock, Show Seconds, Flash the Time Separators) and Date & Time…,
  which opens the Date & Time control panel (General Controls on a System 7.1 without it). The region's formats and
  names come from the Mac's international resources; the choices are kept in "Aurora68 Menu Extras Prefs" in the
  Preferences folder. With Riptide as the TCP/IP and its NTP on, the menu also says when the clock was last checked.
  The clock, Wi-Fi and Bluetooth are now placed from the Help menu leftwards only where the program's own menus leave
  room: on the SE's 512 pixels a program with a long menu bar (Aurora68 Play) no longer runs under them, presses on its
  last menus reach it, and when there is no room Bluetooth goes first, then Wi-Fi, then the clock's day and date.
  Install it in place of **Aurora68 Wi-Fi & Bluetooth**; if the old one is still there, Menu Extras moves it into
  "Extensions (Disabled)" by itself at the next start.

## 0.14 — Setup with a phone, music videos, gauges, every program on the SE's screen (24 November 2026)

Since 0.13, in short (the entries below and docs/08 items 96-134 have the detail):

- **Setup and Recovery** grew up: an access point started from the programmer's interrupt button for setting up
  with only a phone, every option as a form, a Diagnostics tab with a report bundle, the HDMI monitor's modes.
- **Aurora68 Play 1.8.1**: the Library, radio and music videos at parity with the macOS Play, the server found by
  itself, windows that resize, IPv6 first, videos in the background and buffered, and no more lock-ups in a
  network call. **Aurora68 Video** and the **Video Decoder** extension: MPEG-1 films on the video card, in
  MoviePlayer and every QuickTime program.
- **Aurora68 Status 2.0**: the Pi's temperature, clock, throttling and core loads as gauges on the Mac.
- **Every Aurora68 program fits the SE's own 512 x 342 screen**, and windows remembered from a large HDMI screen
  are brought back onto the screen they open on.
- **The pointer crosses to the other screen anywhere along the side**, a quiet splash on HDMI instead of the log,
  the USB keyboard that needed re-plugging, pushes from a Mac a hundred times faster.
- **The Macintosh Plus, 512Ke, 512K and 128K** boards, `mac.fpu=none`, the bus check.
- **Not in this release's kernel:** the Aurora68 PC Card (below) is built only with `-DPSMAC_PC=ON` and is still
  being fixed on the real SE; the Aurora68 PC program is in the release but shows "(no card)" with this kernel.
- **Riptide for the Mac** (the MacTCP replacement on Riptide's `mac-port` branch) is a separate download with this
  release: a call made while its driver was busy is no longer lost (the cause of Play's freezes), NTP can set the
  Mac's clock, RiptidePrefs saves with Save / Apply / Cancel and restarts the network without restarting the Mac,
  and every program's name lookups go through Riptide's own resolver (EDNS, DNS over TCP, the negative cache), with
  Happy Eyeballs for IPv6 programs; QoS bands and VLANs work on the Mac.
- **Octavo** (Quill for the classic Mac, Quill's `mac-port` branch) is a separate download too: it opens documents
  from any folder and disk, draws text in the Mac's own fonts as MacWrite does, and fits the SE's screen.

Since 0.13 (docs/08 items 96 and 103):

- **Every Aurora68 program on the SE's own screen** (docs/08 item 134, docs/09 "Every program on the SE's own
  screen", 23 November 2026). Aurora68 Bluetooth ran below the SE's 342 lines, Aurora68 Screens past its right
  edge, and Aurora68 Colour opened off the only screen altogether; now every window, dialog and About box fits
  512 x 342 with the menu bar. A window whose place was kept from the 2560-wide HDMI screen (Slots, Status, Display,
  Play's player and Library) is moved and cut to fit the screen it opens on, and Video and PC size their windows by
  their own screen rather than the whole desktop. Checked in the testbed at 512 x 342 with the SE's screen as the
  only one; two screens at once are the owner's to try.
- **`aurora68.py` is quick from a Mac again** (23 November 2026). Each 80 KB font of a push took 20 s from a
  MacBook while the Mac's agent reported 49 ms: macOS looked up `aurora68-pi.local` for IPv4 and IPv6 at every
  connection and waited for the unanswered IPv6 question each time. The name is now looked up once per run.
- **The Aurora68 PC Card: a PC in a window on the Mac's desktop** (docs/19-pc-card.md, docs/08 item 132, 23 November
  2026; not in the release kernel yet). A NuBus card in slot $D that exists only in the Pi: a PC (Aurora86: Bochs, a
  Pentium II, with Libreboot's firmware) runs on a Pi core, and the new program **Aurora68 PC** shows it in an ordinary
  window that moves, resizes and overlaps like any other; the card draws the PC's screen into the Mac's own screen
  where the window shows, black on white on the SE (80 x 25 text in a 6 x 12 font, 480 x 300, so it fits the SE's
  screen with the menu bar), in the PC's colours on HDMI. A click in the window or Control-Option-Command-P gives the PC
  the keyboard and mouse; the PC menu powers it on and off, resets it and sends Control-Alt-Delete. It needs a kernel
  built with `-DPSMAC_PC=ON` (Aurora86's library linked in), `pc=on`, and Aurora86's firmware files on the card
  (`aurora86.rom`, `aurora86-vga.bin`; `pc.disk0=` a disk image). The normal kernel is unchanged. Tested with the card's
  own code on the host (Libreboot's banner, FreeDOS 1.4 to its prompt and `ver` typed through the card) and in the
  testbed's QEMU; the owner's Pi is the real test.
  Polished the same day (docs/08 item 133): **what the PC writes is now saved into its disk image on the SD card**, in
  place (2 s after the PC's last write, 10 s at most, all of it at PC > Power Off and Reset; `pc.disk0ro=on` keeps the
  image as it is); **CDs** (`.iso` images in the card's root) go in and out of the PC's CD-ROM drive from the **Disks**
  menu while DOS runs (floppies cannot: Libreboot's firmware has no floppy drive); the text no longer touches the
  window's frame (its first letters looked cut off); the box around the Mac's pointer is drawn again as soon as the
  pointer leaves it, here and on the video decoder card; disk images the PC uses are no longer offered to the Mac. For a
  PC that rests at the DOS prompt instead of keeping its Pi core busy, FreeDOS's `FDAPM APMDOS` (docs/19-pc-card.md
  "Idle at the DOS prompt").
- **Aurora68 Status 2.0: the Pi's temperature, clock and speed as gauges on the Mac** (docs/08 item 129, docs/09
  "Aurora68 Status 2.0", 23 November 2026). A Pi that overheats during a long video has its clock capped by the
  firmware, and the 68k slows to a fraction of its speed; until now only the kernel's log said so. Aurora68 Status
  (Aurora68:System) is now a window of dials in the classic Mac's style: the SoC temperature with the 60 and 80 °C
  marks, the ARM clock against its nominal one, the 68k's MIPS; lights for under-voltage, frequency capping,
  throttling and the soft temperature limit, now and since boot; strip charts of the temperature, clock and MIPS
  over the last minutes, so the heating and the capping show as they happen; each ARM core's load and what it
  runs, the Pi's memory, the network's speed, the video and sound cards. A compact view (⌘2, or the zoom box)
  keeps the temperature, clock, MIPS and one light in a small window; size, place and view are remembered. Fits
  the SE's screen in black and white, in colour on HDMI. The kernel now reads the temperature and the clock from
  the firmware once a second (`mac.sensors=off` stops it), and `aurora68.py state` shows the same numbers in a
  `pi` object. Replace kernel8.img and Aurora68 Status. Tried in the testbed, whose Pi has no thermometer: the
  temperature, the measured clock and the throttling are first seen on a real Pi.

- **The pointer goes to the other screen anywhere along the side** (docs/08 item 131, docs/10 "The edge jump", 23
  November 2026). With the SE's own screen beside the HDMI one, the pointer used to cross only where the two
  screens touch in Monitors' arrangement (for a 512 by 342 screen beside a 1440-line one, the top quarter of the
  edge); elsewhere the edge was a wall. Now pushing the pointer against a side of a screen where another screen
  lies takes it onto that screen at the same proportion along the edge (HDMI's left edge two thirds of the way down
  is the SE screen's right edge two thirds of the way down), and the same way back, for every mouse: the SE's own,
  USB and Bluetooth ones and the remote control's. `mac.edgejump=off` (Setup and Recovery's Options, Display) keeps
  the old behaviour. It lives in the input driver, which comes with the declaration ROM: take the new
  `aurora68-se-WxH.declrom` (in the container or on the card) as well as the kernel. Tested in MAME's SE with a 1024 by 768 HDMI screen
  under System 7.1; the owner's SE with its own mouse is the real test.

- **Aurora68 Play 1.8.1: no more lock-ups in a network call; videos sized for the HDMI screen** (docs/08 item 127,
  docs/09 "Aurora68 Play 1.8.1", 23 November 2026). The owner's SE froze twice after minutes of video, the pointer
  moving and nothing else: Play waited for ever in a synchronous call (its library connection's TCPAbort) that Riptide
  had lost. Play now makes every call to the network driver asynchronously and waits a
  few seconds at most, the stream kept going meanwhile; a call that does not come back is logged and left to the
  driver with its block and buffers, and Play carries on. A video's intake now rests once the card holds 20 seconds
  and goes on below 10, instead of pulling the whole 8 MB at the network's full speed (the burst before both freezes).
  With the video window on the HDMI screen the stream fits the window, up to 960 x 540, and is asked again at a larger
  size when the window grows; Controls > Video Quality chooses Automatic or 320, 480, 640 or 960 wide (the SE's screen
  keeps 320). Riptide's half (a call made while its driver was taking another was lost) is fixed on Riptide's branch
  `play-hang`; update both. The kernel's heartbeat now names the driver and call a Mac stuck in a synchronous
  Device Manager call waits for.

- **The USB keyboard that had to be re-plugged after power-on** (docs/08 item 130, 23 November 2026). On the owner's
  Pi 3B the keyboard was found but sent nothing (one failed poll, then only "no data") until it was unplugged and
  plugged in again. The kernel now reads the USB controller's answer to each poll in the order Linux does (an error
  or a completed report is no longer taken for "no data" when both are flagged), tells the keyboard what Linux and
  other hosts tell it after it is found (report only on change, LEDs off), sets the keyboard's data toggle again
  after a failed poll, and, if the keyboard has still sent nothing 20 seconds after it was set up, starts the bus
  again once, as a re-plug would. Every failed USB transfer now gets a log line naming what the controller said, and
  `usb.trace=1` (Setup and Recovery, Options, Debug) logs them in full, for the owner's next log if the keyboard
  still needs a re-plug. Not testable without the Pi: QEMU has no hub translator; there the keyboard and mouse work
  as before. The USB flash drive that never answered is paused; only its log lines say more now.
- **A quiet splash on the HDMI monitor instead of the log** (docs/08 item 128, 23 November 2026). Until the Mac's
  picture comes up, HDMI shows the Aurora68 logo, the name and the kernel's version on a dark screen, with one line
  near the bottom that follows the start ("Loading the disk image ...", "Starting the Macintosh...", "Waiting for
  the Wi-Fi...") and an amber line for what must be seen (no ROM or declaration ROM in the container, under-voltage,
  the WiFi not joining, a system error). The log is drawn there only when asked: `mac.console=boot` until the Mac's
  screen (as before), `mac.console=hdmi` for the whole run, or F12 on a USB keyboard while the splash is up. The
  serial line, Aurora68 Log, `aurora68.py log` and Setup and Recovery's Log tab are unchanged; the keyboard menu
  and the Options tab offer the three values. Note for testers: the shipped `cmdline.txt` still has
  `mac.console=hdmi` (the log on HDMI for the whole run, one screen on the SE); take it out to see the splash.

- **Music videos buffer much more: no more stutter when the network slows for a moment** (docs/08 item 125, docs/16
  "Buffering", 23 November 2026). The video decoder card now empties its 512 KB ring at once into a buffer of its
  own in the Pi's memory, 8 MB by default (one to two minutes of a music video at the classic Play's rates), so the
  Mac and the music server keep sending at the network's full rate while the film plays. A stream starts once 3
  seconds of it are held (measured from the stream's own clock, so it holds at any rate) instead of after 64 KB,
  and when the network does run it dry the picture and the sound pause together and the card buffers 2 seconds
  before going on, instead of stuttering at every few packets. `mac.vbuffer=MB` and `mac.vprefill=START,REBUFFER`
  set the amounts (Setup and Recovery's Options, Video card); 0 gives the card as it was. Programs may show
  "Buffering N%" from the card's block (docs/video-decoder-api.md); Aurora68 Video and Aurora68 Play work unchanged.
  Tested on the host against a simulated network with bursts and outages and in the testbed's QEMU; the owner's SE
  over WiFi is the real test.

- **Setup and Recovery: every option, and a Diagnostics tab with a report bundle** (docs/08 item 122, 23 November
  2026). The Options tab now offers every option of README's table a user or a tester may set (about seventy for a
  compact Mac), each with a line of plain English and its values, grouped (Machine, Display, Sound, Storage,
  Network, Video card, Debug) and shown only where the chosen board uses it; the kernel checks each value against
  the same table. The new **Diagnostics** tab runs the **bus check** without editing cmdline.txt (SE, Plus, 512Ke,
  512K, 128K: the report grows on the page as the tests run, and shows on the Mac's own screen and HDMI as with
  `mac.buscheck=1`), a **card read test** (speed and read errors) and a fresh read of the **CPLD's usercode**;
  **arms a one-shot debug start** (debug options such as full logging to the card, the sound test, traces, the bus
  check before the Mac starts, used by the next start only: `debug-once.txt`, renamed `debug-once.old` as that start
  begins, shown on the Overview with Cancel); lists the **reports** on the card with their verdicts; and downloads
  one **report bundle** (`aurora68-report.txt`: the machine's summary, the reports, both logs) with every password,
  token and the PIN "(hidden)", for a tester to send. In a recovery start `mac.buscheck=1` no longer holds the board:
  the tab runs it. Tried on the testbed's solo board and MAME's SE and Plus (the bus check forced over the bridge);
  the bus check over a real PiStorm, the JTAG read again and a real card's speed are for the first test on hardware.
- **Pushing files from a Mac is a hundred times faster, and push and pull show their progress** (docs/08 item 123,
  docs/13 "Files and applications", 23 November 2026). An upload from a Mac stopped for five seconds at every 24 KB:
  the kernel offered exactly one chunk of window, and macOS's TCP holds back the last 1,216 bytes of such a window
  until its persist timer fires (222 KB in 71 s on the SE). The kernel now takes 64 KB and hands each chunk to the
  Mac as soon as it is in; in the testbed the same file went from 45 s to 0.4 s (to the card's disk) and 2.3 s (to
  the emulated SCSI disk). `aurora68.py push` and `pull` (and `recovery put`/`get`) show a live line on a terminal,
  `push raw3m  1.6 MB of 2.9 MB  56%  written on the Mac  155.0 KB/s  0:08 left`, a line every
  five seconds in a log, nothing with `-q`; a push shows the bytes the Mac has written, from the kernel's new
  `GET /files/progress`. The new client works with older kernels (it shows the bytes sent, then waits), older
  clients with the new kernel, and the new kernel with the older agent. Update the kernel; the agent (version 2)
  only adds timings to the log line.

- **Setup and Recovery as an access point: setting up with only a phone** (docs/08 item 118, 23 November 2026).
  On the recovery screen, the programmer's interrupt button held for two seconds makes the Pi's WiFi a network of
  its own, "Aurora68-XXXX", with a password made at each start and shown on the SE's screen and on HDMI with the
  address (`http://192.168.4.1/`) and the PIN. A phone that joins gets an address from the Pi and usually offers
  the page as a sign-in page by itself (every name it looks up leads to the Pi); the page is the usual one, and its
  WiFi tab saves the home network and restarts to join it. Never the default and never kept: Restart on the page or
  the programmer's reset button leave it. Also in the keyboard menu, and `recovery.ap=on` for the bench
  (`recovery.apsec=`, `recovery.apchannel=`). WPA2 when the WiFi firmware can be the authenticator, otherwise an
  open network guarded by the PIN, as the screen says; a step the chip refuses is named on the screen and the Pi
  carries on with the cable or the saved WiFi. Tried against the testbed's simulated radio and a simulated phone
  only: the first try on a real Pi will tell how its firmware takes it (the log names every step's answer).
- **Aurora68 Play 1.8: windows that resize, the artist in the titles, IPv6 first, videos in the background**
  (docs/08 item 124, docs/09 "Aurora68 Play 1.8", 23 November 2026). The video window has a size box (in a strip under
  the picture, with the time): drag it and the picture takes the video's own shape at that size, which the next video
  keeps; the zoom box toggles Fill Screen and that size. The player and Library windows (resizable already) remember
  their places for each arrangement of screens, so a window used on HDMI comes back there. The video window's title is
  "Artist — Title", Now Playing and the Library's strip name the artist, and an artist named "_" is shown as none
  ("Unknown artist" in the Videos list). **Connect By: IPv6 First** now holds for a remembered server too: its IPv6
  and IPv4 addresses are kept, tried in that order (five seconds each while another remains) and the one that answers
  is used for the session; IPv4 Only is new; the log names the addresses and why one was left. **The video keeps
  playing when another program is in front or a window covers part of it**: the card reads the window's visible region
  itself and draws only where the window shows, and draws nothing while any program's menu is down (kernel and Play
  together, the card's block version 3; with an older kernel the Play keeps 1.7's rule). Aurora68 Video 1.1 does the
  same. Now Playing shows the card's "Buffering N%, S s". A lock-up reported while scrolling the Videos list with a
  video playing was not reproduced; weak points of the stream's receive chain were made safe and the Play logs a long
  pause of its event loop with the stream's state. In the testbed Riptide dropped its IPv6 address after a few minutes
  (docs/08 item 124 has a guess at why); the Play then carried on over IPv4 by itself.
- **Aurora68 Play 1.7: the classic Play at parity with the macOS one, and the server found by itself** (docs/08 item
  120, docs/09 "Aurora68 Play: classic and macOS", which has the table of every macOS feature and the classic Play's
  answer). At the first start, and whenever the server it knew does not answer, the Play asks the network (the probe
  the macOS Play sends) and connects to the server that answers; with several it takes the one chosen before (by
  name) or lets you choose in **Library > Servers** (with Search Again and Connect to Server...). Songs with a music
  video have a film mark, and **Library > Play Video** (Command-M) plays it; **Controls > Play Videos Instead of
  Songs** plays each song's video in its place (with the video decoder card); **Library > Videos** lists every video
  by artist, an artist's view starts with its videos, artists and albums with videos have the film mark; **Play
  Next**, **Add to Queue**, **Up Next** (the queue), **Repeat One**; the video window's zoom box and **Normal Size,
  Double Size, Fill Screen** (Command-1, 2, 3). Previous and Next moved to the Controls menu, Connect to Server... into
  Library > Servers. Asks for 640 KB. Works with an older music server (no film marks then), and the older Play with
  the new server.
- **Music videos linked to songs; Aurora68 Play 1.4 for macOS** (docs/08 item 115, 23 November 2026). The music
  server now knows which song a video is of: the same artist and the same title once "(Official Video)", "[HD]",
  "(Lyric Video)", "feat. ..." and the like are left aside ("Live", "Remix", "Radio Edit" kept), from the files'
  names (tools/music-server/README.md, "Videos linked to songs"). An album lists the videos of its songs even when
  they sit in the artist's folder. In the macOS Play 1.4 a song with a video has a film button and Play Video;
  **Play Videos Instead of Songs** (Settings, Controls menu) plays each song's video in its place; an artist's page
  starts with its videos as a row of posters (See All for all of them); **Videos** in the sidebar lists every video
  by artist, filtered by the search field; artists and albums with videos have a film mark. The web panel marks
  songs with a video and opens it from there. The classic Play's protocol is unchanged.
- **Albums in track order** (the same item). An album whose files are named by title alone ("Aerodynamic.flac", the
  number only in the tags) was listed in title order in both Plays: the server's sort by track number never ran (it
  looked at the list while sorting it, which Python shows as empty). Albums are now in disc and track order, across
  pages too.
- **QuickTime movies decoded by the Pi: the Aurora68 Video Decoder** (docs/08 item 110, docs/16). The video card in
  slot $C is now a video decoder card of the period's kind: "Aurora68 Video Decoder" in Aurora68 Slots, its driver
  `.A68Video` in its own declaration ROM (opened at start-up), and the "Aurora68 Video Decoder" extension, whose
  QuickTime decompressors hand Cinepak, Apple Video, Animation and Graphics pictures to the card, which decodes and
  draws them at the screen's depth (the SE's one bit included). Every QuickTime program uses it; QuickTime's own
  decompressors take over when it is off (`mac.vdecode=off`) or the card is absent. Needs QuickTime 2.0 or later
  (the owner's 2.5.1). Measured in the testbed only: at one bit QuickTime's own decompressors are as fast; Cinepak at
  256 colours is 1.7 times faster through the card. Programs can use the card without QuickTime through the
  driver: `docs/video-decoder-api.md`. Not yet tried on the SE.
- **Aurora68 Play 1.6: music videos shown on the SE** (docs/08 item 114, docs/09 "Music videos on the video decoder
  card"). With the video decoder card (it is in every start unless `mac.video=off`), a music video from the music
  server's library plays in a window of its own instead of only its sound: the server sends it as MPEG-1 at a size
  for the screen (320 x 240 at most on the SE's screen, larger on a large HDMI screen), the card draws it, dithered
  on the SE's screen, in colour on HDMI. Pause, Stop, Previous, Next, the volume and seeking on the progress line work
  as for songs; the queue goes on after a video. The SE now tells the music server it shows video, so a video sent
  to it from the web panel or the macOS Play is shown. Needs a music server of 22 November 2026 or later (`mpeg1` among its capabilities); with an older one a video plays its sound, as before.
  Tested in the testbed; on the SE the network's speed decides whether a video keeps time (see the item).
- **Aurora68 Video: MPEG-1 films on the card** (docs/08 item 112). A new program in the Aurora68 folder: File >
  Open... or double-click an MPEG-1 film (.mpg, MP2 sound) and the card plays it in the window, the SE's screen
  included; pause, seek with the position bar, double size, volume, and the switch for QuickTime decoding on the
  card. Nothing but the Mac and the Pi.
- **MPEG-1 films in MoviePlayer and every QuickTime program** (docs/08 item 113, docs/16 "MPEG-1 in QuickTime").
  The Aurora68 Video Decoder extension now opens MPEG-1 files (.mpg with MP2 sound, types MPEG and MPG) as
  QuickTime movies: in MoviePlayer File > Open..., the film, "Convert" (which opens it where it is: nothing is
  copied). The card decodes the pictures, B-pictures included, and decodes the sound once into a file in the
  Preferences folder ("Aurora68 Video Sounds", 10 MB a minute of film); the slider, Play All Frames and Save As
  work as for any movie. Without the card the film opens with a line saying it needs it. Tested in the testbed
  only; not yet on the SE.

- **The Macintosh Plus, 512Ke, 512K and 128K.** `mac.board=plus`, `512ke`, `512k` or `128k` in `cmdline.txt`.
  The Plus's overlay, its non-ADB keyboard and mouse (presented to the IIci ROM as ADB devices), SCSI on the
  Plus by pseudo-DMA, no SCSI on the others (their System from a disk image on the card), and the 128K's and
  512K's 20-byte clock chip with the rest of parameter RAM in `pram.bin`. All four reach System 7.1's Finder in
  the testbed; **none has been tried on a real machine.** The 68000 on these boards is usually soldered in.
  Setting up: docs/guide.md "The Plus, 512Ke, 512K and 128K", READ-ME-FIRST the same.
- **A first start from blank parameter RAM** (any board, the SE included) now starts from the card's image: the
  IIci ROM writes its default startup disk while it checks parameter RAM, and the kernel no longer takes that
  for the Mac's choice.
- **A slow card or host file** no longer ends in "PiDisk: prime error -036": the disk service tells PiDisk it
  is still working while it waits.
- **`mac.fpu=none`**: no FPU for the Mac, as on a real SE or Plus (issue #28). Programs take their own non-FPU
  code, and SANE stays exact. Default unchanged (an FPU present).
- The last "PiStorm-SE" names (declaration ROM card names, banners, file headers) are now Aurora68.
- **The bus check: `mac.buscheck=1`** on the SE, Plus, 512Ke, 512K and 128K (docs/08 item 108). Instead of
  starting the Mac the kernel measures the bus between the Pi and the logic board (RAM data and address lines,
  byte and word accesses, the board's ROM, the VIA's and the SCC's registers and the SCC's spacing, timing,
  retries, vertical blanking against the video's reads, reads back to back against spaced) and shows one page
  of numbers with a verdict in plain words on the Mac's own screen and on HDMI, in the log and in
  `buscheck.txt` on the card, so that every tester's machine can be compared. `mac.buscheck=loop` repeats it.
  How to run it and what to photograph: READ-ME-FIRST, "If your Mac misbehaves: the bus check".
- **The CPLD's firmware in the log**: its JTAG usercode is read as the PiStorm's protocol comes up and named
  (`[PSMAC:GPIO] CPLD JTAG: ...`; `mac.jtag=off` to skip). docs/18 explains why it matters on the Plus-era boards.
- **Aurora68 Play: one code base for both Plays** (22 November 2026, docs/08 item 107). Everything that is not
  interface is one portable C core, `play/core`, compiled by the classic Play (for the 68000) and by the macOS
  Play (as its Swift package's C target): the music server's protocol, the catalogue, the queue, addresses and
  discovery, the devices, ICY, the stations. Both speak the server's `/mac/` text (the macOS Play with
  `enc=utf8&full=1`). **Update the music server** (`docker compose pull music`, then `up -d`): the new macOS
  Play needs its new `/mac/` records and says so with an older one; the classic Play works with either.
  - **Aurora68 Play 1.4 (classic):** Library > Repeat (the queue round again, gaplessly; kept in the
    preferences); Previous on the first song starts it again; a stream lost and made again on the second song
    of a gapless run resumes at the right place; an address typed without a port means the server's own, 8000
    (it was 8423). Copy `Mac/Aurora68/Aurora68 Play/Aurora68-Play.bin` over the old one. 184 bytes smaller.
  - **Aurora68 Play for macOS 1.2:** a radio station that is a `.pls` or `.m3u` playlist plays; a server without
    radio stations still offers the built-in ones; after a probe the address the answer came from is tried
    first; songs added after the queue has ended are the ones that play. `Package.swift` is now at the
    repository's top (`swift test` there; `make-app.sh` as before).
- **Music videos in Aurora68 Play** (22 November 2026, docs/08 item 109). The music server finds the music videos
  beside the albums (MP4, M4V, MOV, MKV, WebM, AVI, MPEG, TS), attaches each to its album or artist, and sends each
  the cheapest way a Mac plays it: the file as it is (MP4 or QuickTime of H.264 or HEVC), else remuxed into MP4 with
  the picture copied, else transcoded (H.264 and AAC; `VIDEO_TRANSCODE=off` refuses, `VIDEO_TRANSCODES` limits);
  posters, the sound alone as MP3, and HLS for AVFoundation. **Update the server image** (`docker compose pull`, then
  `up -d`), and give it a cache folder (`MUSIC_CACHE`, a volume the server's user can write; tools/music-server/
  README.md, "Music videos"). Its web panel lists and plays videos and has the Setup and Recovery page's look.
  - **Aurora68 Play for macOS 1.3:** videos after an album's songs and an artist's albums, played in a Video
    window (AVKit, full screen), in the queue with the songs, and on other players (the SE gets the sound).
  - **Aurora68 Play 1.5 (classic):** videos in the Library marked "Video:", playing their sound like a track; an
    artist with videos alone opens on them. The picture on the SE waits for the video card's program (docs/16).
- **Aurora68 Setup and Recovery** (docs/08 item 106, docs/guide.md "Setup and Recovery"): when the Mac does not reach the Finder three
  starts in a row, when the programmer's interrupt switch (or Esc on a USB keyboard) is held at power-on, when
  `recovery.txt` is on the card (`aurora68.py restart recovery`) or with `mac.recovery=1`, the Pi starts without
  the Mac and serves its SD card: a page for a phone or laptop (the PIN shown on the Mac's screen; files, uploads
  of any size, the WiFi settings with a scan and a test join, the options, cmdline.txt and config.txt, the last
  log, the restarts) and `aurora68.py recovery`. A new kernel8.img is checked before it replaces the old one, which
  is kept as kernel8.old for "Roll back". With no network, a USB keyboard on the Pi sets the WiFi and a few options
  from a menu on the screen. Tested in the testbeds only; it cannot help a kernel that stops before it reads the
  card (keep a microSD extension cable in mind for that).
- **Setup and Recovery's Display tab** (docs/08 item 111, docs/guide.md "Setup and Recovery"): the HDMI monitor's EDID as
  tiles (maker, model, a shortened serial number, size, the panel's own resolution, HDMI or DVI and its sound), the
  mode in force, the kernel's suggestion with its reason and **Use the suggestion**, and every mode judged against
  the Pi 3's pixel clock (usable; too fast with a reduced-blanking alternative; too fast; the wrong shape), with
  **Automatic** (the firmware's choice) and the rotation. It writes `aurora68-display.txt` as Aurora68 Display does
  (`.bak` kept), puts `include aurora68-display.txt` at the end of config.txt when it is missing (config.bak kept),
  and moves a `mac.screen=` in cmdline.txt along; "Restart normally" applies it. With no EDID the standard modes
  are offered. `aurora68.py recovery display` and `display use WxH[@Hz]|auto`. A recovery start no longer lets a
  new mode's 300-second "keep it?" clock run out and restart the Pi under the recovery page; the question waits for
  the next normal start. Tested in QEMU with the made-up sample monitor; the firmware's side (the monitor showing the
  mode after the restart) needs a real Pi and monitor.

## 0.13 — BlueSCSI disks, exact floating point, Aurora68 Play's Library (22 November 2026)

Since 0.12, in short (docs/08 items 98-101 have the detail):

- **BlueSCSI and other SCSI disks on the SE's own bus are found again.** The ROM patch had cut the SCSI
  Manager's selection timeout to 10 ms for the Pi alone; on the real SE a target answering a little later was
  missed at every ID (thousands of selections, no data). The kernel now puts Apple's 250 ms back on the SE's
  bus (`mac.sescsiwait=MS` for another value). Verified on the owner's SE with a BlueSCSI.
- **"This is not a Macintosh disk" with Iomega's icon** came from the Iomega Driver extension in disk images
  that descend from the project's first test image (made from a Zip disk); it takes over every SCSI disk it
  finds. Move `Iomega Driver` out of `System Folder:Extensions` (start with Shift held, then drag it out).
  Images made from now on have neither it nor Iomega's partition driver; `tools/mac/swap_driver.py` gives
  an existing image Apple's SCSI driver from one of your own disks (docs/08 item 100).
- **Exact floating point (SANE).** Photoshop sat under the stopwatch for minutes: Emu68's FPU computes in
  64-bit doubles and the IIci ROM's SANE uses the FPU, so a refinement loop that expects 80-bit extended
  precision never converged. The kernel now reads the software SANE (PACK 4 and PACK 5) from the SE's own ROM
  chips and the **Aurora68 Machine** extension installs it: `(1 + 2^-60) - 1` is `2^-60`, as on a real Mac,
  and Photoshop opens. **Install the new Aurora68 Machine extension** (it is in `Mac/`). SANE-heavy work is
  about 5-6 times slower than the FPU version on the SE; `mac.sane=rom` keeps the old one. On a Pi without
  an SE, `mac.serom=FILE` names an SE ROM file to take it from. Programs that use the FPU directly still get
  64-bit doubles (exact FPU emulation is issue #27).
- **Aurora68 Play 1.2: the Library.** Artists, albums with covers, tracks and a gapless queue from the
  Aurora68 music server (`tools/music-server`, a Docker image for a NAS: a folder of music as radio stations
  and a library, FLAC/M4A converted on the fly, a web control panel and a shared Live channel), with Connect
  By IPv6 First / IPv4 First. A native macOS version is in `macos/Aurora68Play` (built by GitHub).
- **The video card** (slot $C): MPEG-1 decoded on a spare core into the Mac's own screens, the SE's
  dithered or HDMI in colour, with its sound; the Mac program to feed it is still to come (issue #24).
- **Diagnostics**: when a program stays busy in its own code the log shows the instructions around its PC
  (`code at ...`), and every heartbeat shows the JIT's instructions and translations per 5 s. That is how
  MacWrite 5's hang was read: it is not 32-bit clean (it walks the heap the 24-bit way); run it with 32-bit
  addressing off and `mac.ram=8`, or see issue #29.

Not yet verified on the hardware: the video card, the floppy drive and the serial ports (issues #9, #10).

## 0.12 — the Agent, FAT/exFAT sticks, safer bus and disks (22 November 2026)

0.11 was a test kernel only. Since 0.10, in short (the entries below have the detail):

- **USB sticks and an SD-card folder in FAT32 or exFAT** (what modern Macs and PCs write) appear on the
  Mac's desktop as locked disks, with Mac files' resource forks, type and creator taken from the `._` files
  macOS writes; HFS disk images on such a stick mount as disks of their own, writable. Writing to a
  FAT/exFAT stick's own files is not done yet (issue #20). "Disks and disk images: what works" in the README
  says which disks the Mac can use.
- **The Aurora68 Agent**: files and programs on the Mac from another computer (`aurora68.py ls`, `pull`,
  `push`, `mkdir`, `rm`, `mv`, `open`, `apps`, `quit`, and the MCP server). A push that stops arriving ends
  after 20 s with an error, and `push --force` replaces a file only once the new one is complete (docs/08
  item 95).
- **Fixes from an outside code review** (docs/08 item 92): an unfinished cycle on the SE's bus is a bus error,
  not good data, and the timeout is longer than the SE's own; a failed SD-card read reaches the Mac as an I/O
  error and is retried; a USB stick that fails to flush is not ejected; PFLUSH is honoured; the programmer's
  interrupt switch gives an NMI.
- **Aurora68 Play**: forty stations in submenus, IPv6 through Riptide's `.IPP6`, and a fallback to IPv4 when a
  station's IPv6 does not answer (with Riptide 7b3c3b1 or later).
- **The remote control**: the Mac's windows listed and photographed (`--front` brings one forward), and on
  WiFi it shares the Mac's address on port 8068.
- **The SE's internal floppy drive**: the kernel now selects it (the IIci ROM left the SE's drive-select
  line floating, so the internal drive was most likely never seen on a real SE), and the speaker and screen
  updates no longer hold up the floppy driver's cycles (docs/08 item 93). Aurora68 IO Test (`make -C mac
  iotest`) checks the floppy and the modem port on the real SE; docs/12 has the steps.

Not yet verified on the hardware: the FAT/exFAT views, the floppy drive and the serial ports (issues #9 and
#10; MAME's SE could read floppy sectors but not mount the disk, nor pass serial data at the right speed),
the interrupt switch, USB eject after a failed flush.

### In detail

- **The SE's internal floppy drive is selected.** The IIci ROM's floppy driver leaves VIA port A bit 4
  undriven, and on the SE that bit chooses between the two internal drives: left floating it chose the
  second one, which hardly any SE has, so the internal floppy was never seen (in the testbed: no disk,
  whatever was inserted). The kernel now drives that bit low on the SE. External drives are unaffected.
- **The speaker no longer holds up the Mac's bus cycles.** While the SE's speaker buffer (185 bytes a
  half) or a screen row (32 words) is being written, a cycle the Mac asks for now goes out between two of
  those writes instead of after all of them: the floppy driver polls the IWM every 16 us, and the old
  order could keep it waiting a third of a millisecond. `mac.buswait=1` prints, every five seconds, how
  long the Mac's cycles waited and how many of the kernel's own went out in front of them, with sound
  playing and without (docs/08 item 93).
- **Aurora68 IO Test** (a test program, not in the release's folders: `make -C mac iotest`): writes and
  reads back a file on a floppy named Floppy, ejects it, checks it again after reinsertion, and sends and
  receives 4096 bytes on the modem port, all reported in the kernel's log.
- **Aurora68 Play: IPv6 through Riptide's .IPP6.** With a Riptide that has the new `.IPP6` interface
  (Riptide's `mac-port` branch from f592402: install its "Riptide" extension too), Aurora68 Play looks
  stations up with Riptide's own resolver, tries their IPv6 addresses first and then the IPv4 ones, and
  connects to IPv6 stations directly instead of through Riptide's stand-in addresses; the window's "IPv6" or
  "IPv4" is the address it is connected to. Addresses in brackets work in Open URL… and the stations file
  (`http://[2001:db8::1]:8000/stream`). With Apple's MacTCP or an older Riptide it works as before (MacTCP's
  `.IPP` and the DNR); the log says `via .IPP6` or `via .IPP` for each station.
- **Aurora68 Play: forty stations, in submenus.** The Radio menu now has **SomaFM ▸** (the twelve channels),
  **Listener-supported ▸** (Radio Paradise Main, Mellow, Rock and Global, KEXP Seattle, WFMU Freeform, WWOZ New
  Orleans, Radio Swiss Jazz, Classic and Pop) and **By country ▸** with a submenu for each of the
  Netherlands (NPO Radio 2, 3FM, Klassiek: the ones with IPv6), Switzerland, Austria (Ö1), the United Kingdom
  (Classic FM, BBC World Service), France (Radio Nova), Germany (90s90s Pop), Greece (ERT Kosmos), New Zealand
  (RNZ Concert) and the United States (KEXP, WFMU, WWOZ, 181.fm The Beatles and Classic Hits); all plain-http
  MP3 streams that answered on 21 November 2026. In "Aurora68 Play Stations" a line `[Group]` starts a
  submenu and `[Group/Sub]` one inside it; a file without such lines gives the flat menu as before. **Your
  own file is not replaced:** choose **Radio > Add Default Stations** to add the new stations it lacks at
  its end (nothing else in it changes; SomaFM's channels and NPO Radio 2, which the old list had, are not
  added twice), or throw the file away to get the new list whole at the next start.
- **Files and programs on the Mac from another computer: the Aurora68 Agent.** A new extension, **Aurora68
  Agent** (System Folder:Extensions on System 7, the System Folder on System 6), lets the remote control
  reach the Mac's disks and programs: `aurora68.py ls ":System Folder"` lists a folder (type, creator, both
  forks' sizes, dates; `ls` alone the disks), `pull PATH` copies a file to your computer (`--macbinary` for
  both forks, the type and creator as one MacBinary file, `--text` turns the Mac's text into UTF-8), `push
  FILE PATH` copies one to the Mac (a MacBinary file keeps its forks and type; others get a type from their
  extension: .txt TEXT/ttxt, .mp3 MPG3 for Aurora68 Play...; nothing is overwritten without `--force`, no
  folder made without `--mkdir`), `mkdir`, `rm` (a file or an empty folder, never more), `mv` (on one disk),
  `open` (an application, or a document with its application: an MP3 starts Aurora68 Play with it), `apps`
  and `quit` (a 'quit' Apple event; System 7). Files of any size go through the Pi's card a chunk at a time,
  about 150 KB/s in the testbed; the Mac keeps working, music keeps playing. The MCP server has `list_files`,
  `read_file`, `write_file`, `open` and `list_apps` for an agent. The HTTP endpoints (`/files/...`, `/apps`)
  need the token like the rest. Install the extension and restart, and replace kernel8.img, aurora68.py and
  aurora68-mcp.py. Under System 6, documents and `quit` are not available.
- **A window brought to the front before its picture.** `aurora68.py screenshot --window "Untitled" --front
  out.png` (`front=1`; the MCP tool's `front`; the page's "bring to front" box) brings the window forward
  first, so windows in front no longer cover it: its application is made the front one by the agent, or a
  click on its title bar does it, and the picture is taken once the window has been drawn; `--restore` puts
  back what was in front. Nothing is clicked while a dialog is in front.
- **The tools find the remote on port 8068 by themselves.** When `AURORA68_URL` has no port and port 80 does
  not answer within two seconds, `aurora68.py` and `aurora68-mcp.py` try 8068 (the port of the remote on
  the WiFi when it shares the Mac's address) and say which answered.
- **The remote control lists the Mac's windows and photographs one.** `GET /windows` gives every window
  front to back, with its title, kind (document, dialog, desk accessory ...), the screens it is on and,
  under System 7, the application it belongs to; `GET /screenshot?window=ID` (or `?title=part of the
  title`) is a PNG of just that window, with frame and title bar or (`content=1`) without, taken from
  whichever screens it is on, even across the SE's screen and the HDMI screen, and `scale=2` doubles the
  pixels of the small one-bit SE screen. `?screen=0|1` and `?rect=l,t,r,b` take a whole screen or any part
  of the desktop. The kernel reads the windows from the Mac's memory, so nothing needs installing on the
  Mac. The remote's web page has a Windows panel with a Grab button for each window; `aurora68.py windows`
  and `aurora68.py screenshot --window "Untitled" out.png`, and the MCP server's `list_windows` tool and
  `window` argument, do the same from a terminal or an agent. Replace kernel8.img and the two tools.
- **The programs are "Aurora68 Xxxx", in folders, with icons of their own.** PiPlay is now **Aurora68
  Play**, and so on: Aurora68 Display, Slots, Log, Status, Network (PiNet), Wi-Fi (PiWiFi), Bluetooth
  (PiBlue), Ping, Colour (PiColor), Screens and Depth; the extensions are **Aurora68 Disk** (PiDisk),
  **Aurora68 Machine** (PiMach), **Aurora68 Screen Setup** (PiScrn), **Aurora68 Sound** (Sound PiStorm) and
  **Aurora68 Wi-Fi & Bluetooth**. The release's `Mac` folder and its disk image hold them in the folder
  **Aurora68**: Aurora68 Play (with a Music folder), Display, Network, System, and Extensions (to install)
  with a Read Me. Every program has an icon of one family (an aurora over a tile; puzzle pieces for the
  extensions; documents for Aurora68 Play's MP3, AIFF and WAV files and the preferences), in black and white
  for the SE's screen and in colour (docs/img/aurora68-icons.png). Window titles, About boxes and menus say
  the new names; the log's lines say `[MAC] A68 Play: ...`, `[MAC] A68 Sound: ...`, `[MAC] A68 Screen Setup:
  ...` and so on (the drivers' `[MAC] PiDisk: ...` and the kernel's tags stay). Creator codes and file types
  are unchanged; preferences carry over ("PiPlay Prefs" is read when there is no "Aurora68 Play Prefs"), and
  the radio's "PiPlay Stations" becomes "Aurora68 Play Stations" at the first start. **Take the old
  extensions out** when you put the new ones in (PiDisk, PiMach, PiScrn, Sound PiStorm, Wi-Fi & Bluetooth):
  both copies would run. Aurora68 Depth still reads the depth from its name ("Aurora68 Depth 16",
  "Aurora68 Depth HDMI 32"; "PiDepth 16" too). Aurora68 Sound now sorts before Apple's Sound Manager
  extension, so it waits for it by itself. `tools/mac/aurora68-layout.py install IMAGE` puts the whole set
  onto a Mac disk image with hfsutils. If the Finder shows blank icons, rebuild the desktop (hold
  Command-Option while the Finder starts). In the entries below, the programs have the names they had then.
- **Aurora68 Play: IPv4 or IPv6.** The radio's line of counts ends with the IP version the stream uses,
  "0 reconnects, 0 underruns — IPv6" when Riptide carries it over IPv6 (its stand-in addresses,
  198.18.0.0/15) and "— IPv4" otherwise; the log's "connected to" line says the same. Riptide's `mactcp ipv6
  prefer` makes stations with both kinds of address use IPv6; NPO Radio 2 (Dutch public radio, which has
  IPv6) is in the built-in list to try it.
- **PiPlay: internet radio.** PiPlay 1.1 has a **Radio** menu with twelve SomaFM channels (Groove Salad,
  Drone Zone, Secret Agent, Lush, Space Station Soma and more; SomaFM is listener-supported radio,
  https://somafm.com/) and **Open URL…** (Command-U) for any Shoutcast or Icecast MP3 stream over plain
  `http://`, or a .pls/.m3u playlist. The Mac fetches the stream through MacTCP's interface (Riptide or
  Apple's MacTCP), the Pi decodes it. The window shows the station, "Now playing" with the title the
  station sends, the bit rate, a buffer meter and counts of reconnects and underruns; it buffers about
  three seconds before it starts, keeps playing while a menu is held or another program is in front, and
  reconnects by itself (after 1, 2, 4 … up to 30 s) when the connection drops. Your own stations go into
  the text file "PiPlay Stations" in the Preferences folder (edit it with TeachText: `Name = http://...`
  a line). Copy the new PiPlay (Mac/PiPlay.bin) onto the Mac; kernel8.img is unchanged. Tested in the
  testbed against a test station of our own (no Internet there); not yet with SomaFM itself over WiFi.
- **PiPlay: MP3 files on the Mac.** The new application **PiPlay** plays MP3 files, and AIFF and WAV files
  that are not compressed, through the sound card on HDMI or the Pi's headphone socket (the SE's own
  speaker only with `mac.sestream=on`, which is not yet safe: see docs/08 item 82): the Mac reads the file and the Pi decodes it, as some sound cards of the time did with a DSP.
  File > Open… shows every file, and PiPlay finds what a file is from its content, so MP3s copied from a PC
  with no Mac type play too. It shows the title and the artist from the MP3's tag, the time played and the
  length; Play/Pause, Stop and a volume slider (the Sound control panel's volume applies on top); beeps
  still sound over the music. It keeps playing while a menu is held or another program is in front (the
  Pi holds up to 2 MB of the file ahead, about a minute and a half of a 192 kbit/s MP3). The decoder is
  minimp3 (public domain). Replace kernel8.img and copy PiPlay (Mac/PiPlay.bin) onto the Mac; Sound
  PiStorm is not needed for it, but beeps then come from the sound chip. `tools/mksounds.py` makes test
  sounds and three short pieces of public-domain music. Tested in the testbed (QEMU and MAME's SE); not yet on hardware.
- **PiDisplay: the HDMI resolution and rotation chosen on the Mac.** A new program shows what the HDMI
  monitor says about itself (name, maker, model, serial number, date, size, shape, its sound and its
  connection) and every resolution it lists, each marked usable by a Pi 3, too fast (with a slower
  alternative when one fits: 2560 by 1440 at 30 Hz on a 1440p monitor) or the wrong shape for the panel,
  with a suggestion and its reason. **Restart to Apply** writes the choice into `aurora68-display.txt` on
  the card (the previous one kept as `aurora68-display.bak`; config.txt itself is never written) and
  restarts the Pi and the Mac; PiScrn then asks **Keep this resolution?** on the SE's own screen, and if
  nobody answers within 15 seconds the previous resolution comes back. The picture can be turned 90, 180
  or 270 degrees for a monitor on its side (a Mac restart only). config.txt needs one line at its end,
  `include aurora68-display.txt` (the release's config.txt has it, and the release's empty
  `aurora68-display.txt` goes beside it). The log lists the monitor's modes (`[PSMAC:EDID]`). Tested in
  the testbeds with a made-up monitor; not yet with a real monitor's EDID. Replace kernel8.img and PiScrn.
- **PiSlots: which NuBus cards the Mac has.** A new program in the Mac folder lists every card the
  Slot Manager knows about, in plain words: the Pi's card in slot 9 (its disk, network, WiFi, input and
  screen functions), the SE's HDMI screen in slot $A, the logic board's own entries, and real cards on a
  IIci or SE/30. For each card its name, maker, revision and part number; for each function what it is,
  its driver, whether that driver is open, and for a screen its size and depth. File > Save As... keeps
  the list as a TeachText document, Edit > Copy copies it; the window resizes, zooms and comes back where
  it was left. It also writes a summary into the Pi's log. System 6.0.8 and 7; nothing to install.
- **IPv6 over the WiFi again.** On the SE the WiFi chip now comes up after Riptide has opened its
  interfaces, and the Mac's request for multicast (which IPv6 needs: the router's advertisements and its
  neighbour solicitations) arrived before the chip was up and was dropped. The Mac then had no global IPv6
  address and reached no IPv6 host beyond the local network. The request is now kept and applied when the
  chip comes up (the log says "receive filter as the Mac asked before the chip was up"). Confirmed on the
  real SE: IPv6 to Internet hosts from the browser works. The wired port was never affected. Replace
  kernel8.img.
- **WiFi on the SE no longer stops the Mac.** With WiFi words in cmdline.txt the SE never started: the
  WiFi's start, on the same Pi core as the Mac's disks and mailbox, was switched away by another core and
  that core's loop stopped for good. The WiFi now waits only on its own core and never holds the Pi's
  firmware mailbox while it waits; a WiFi chip that does not answer gives up with "the WiFi chip does not
  answer (SDIO): WiFi off, the Mac carries on". If the Pi's service loop stops for two seconds, the log
  says where (`WATCH: core 3's service loop has made no turn for 2 s: it is in ...`). `wifi.country=` takes
  your own country's two letters; the placeholder `XX` is ignored. Replace kernel8.img.
- **The right declaration ROM from a card full of old ones.** A card root holding an older release's
  declaration ROMs made the SE take an old WiFi-only file whose PiDisk had no boot record, and the Mac
  showed the question mark instead of starting from the disk image. The kernel now looks into the file:
  one without PiDisk's boot record is taken only if nothing else will do (and the log says so loudly), the
  full card beats a WiFi-only one of the same size, and one line lists the other files and why each was
  passed over. Keep only `aurora68-se.declrom` and `aurora68-512x342.declrom` in the card's root.
- **The early look at the card is bounded.** The look for declaration ROMs before the Mac starts stops
  after a second, and a card that does not answer then is started again from scratch later, with the
  container's declaration ROM used meanwhile.

- **The HDMI screen follows config.txt.** The declaration ROM no longer fixes the screen's size: the kernel
  rewrites it at start-up for the size the firmware's HDMI mode set (or `mac.screen=`), any size from 512 by
  342 to 4096 by 2560 (1366 by 768 and 2048 by 1152 tested), with every depth that fits. One file,
  `aurora68-se.declrom`, serves the SE's two screens at every size: build the container once, take
  `mac.screen=` out of cmdline.txt and choose the monitor's mode in config.txt alone. The sized files are
  still there and still preferred for their own size.
- **Declaration ROMs from the card.** `*.declrom` files in the card's root (beside kernel8.img) are taken in
  preference to the container's, so an updated Mac-side driver is a file copied to the card. The log says
  which file was taken and from where. A release's card that holds every declaration ROM keeps working
  (one without a screen is never taken while another is there), but an old file left on the card now beats
  a new one in the container: replace them together. `mac.cardrom=off` ignores the card's.
- **A 2560 by 1440 HDMI screen.** The HDMI screen (beside the SE's own, or alone on the other boards) can
  now be 2560 by 1440, in every depth up to millions of colours: `aurora68-se-2560x1440.declrom` (or
  `aurora68-2560x1440.declrom`) in the container, `mac.screen=2560x1440` in cmdline.txt, and in config.txt
  `hdmi_group=2`, `hdmi_mode=87`, `hdmi_cvt=2560 1440 30 3 0 0 1`, `max_framebuffer_width=2560`,
  `max_framebuffer_height=1440`. The monitor runs at 30 Hz: a Pi 3 cannot send 2560 by 1440 at 60 Hz
  (that needs a 241 MHz pixel clock). The Pi keeps 15 MiB for the screen's pixels at this size (9 MiB up
  to 1920 by 1200, as before), and the picture is redrawn at most as often as half of one Pi core allows;
  the log's heartbeat says how often that is. **PiDepth HDMI 16** (PiDepth renamed) sets the HDMI screen's
  depth without the Monitors control panel. Tested in the testbeds only. Replace kernel8.img and rebuild
  the container.
- **USB flash drives on the Mac's desktop.** Plug a USB stick into the Pi and it appears on the Mac's
  desktop a few seconds later, while the Mac runs; drag it to the Trash (or Command-E) and the log says
  when it is safe to unplug. A stick pulled out without ejecting leaves the Mac asking for the disk, as a
  floppy would, and carries on when it is plugged back in. System 7 reads HFS sticks (formatted on an
  old Mac, or a disk image written to the stick); FAT, exFAT and HFS Plus sticks are not offered, so the
  Finder never offers to erase a PC's stick, and the log says what the stick holds. `mac.usbdisk=all`
  offers every stick (to initialize one on the Mac), `mac.usbdisk=off` none. Tested in QEMU only.
  Replace kernel8.img and rebuild the container with the new declaration ROM.
- **The Mac's sound in stereo on the HDMI monitor.** The startup chime, alert sounds and everything the
  Sound Manager plays come out of the HDMI monitor's loudspeakers (and, on the SE, out of its own speaker as
  before). The Pi mixes them on a core of its own and sends them to the HDMI transmitter; `mac.audio=jack`
  uses a Pi 3's headphone socket instead, `mac.audio=off` neither. config.txt needs `hdmi_drive=2` (the
  new release config.txt has it): in the firmware's DVI mode there is no sound. Replace kernel8.img and
  config.txt.
- **A sound card for the Mac: 16-bit stereo at 44.1 kHz.** The new extension **Sound PiStorm** makes the
  Sound Manager (3.0 or later: the Sound Manager extension on System 7.1) play into a sound card on slot 9
  instead of the IIci's 8-bit sound chip; the Pi plays it on HDMI or the jack, and on the SE's speaker as
  well. Copy it into the System Folder. With an older Sound Manager it says so in the log and the sound
  stays on the chip, which reaches HDMI too. `mac.audiotest=card` plays a test tone on each side at start.
- **Two screens on the SE, ready for the hardware.** The HDMI screen is drawn into the frame buffer the
  Pi's firmware made at power-on when it has the screen's size (the one known to be on the monitor; 65,536
  colours on the monitor, whatever depth the Mac uses); `mac.vcdepth=32` asks for a 32-bit one. Every
  request to the firmware now goes the way Circle and Linux send it, and the log reads the frame buffer
  back (`VideoCore read back: ...`). docs/09 has the steps for two screens and sound on the real SE.
  Rebuild the container with `aurora68-se-WxH.declrom` for two screens.
- **Sound from the SE's own speaker.** What the Mac plays now comes out of the SE: the IIci ROM's
  startup chime (back at its full length, about a second), System 7's alert sounds and everything else
  the Sound Manager plays. The SE has no sound chip; the kernel writes the samples into the SE's own
  sound buffer, 370 a frame, in time with the SE's vertical blanking, sets the SE's volume from the
  Sound control panel, and switches the speaker off between sounds so it does not hum.
  `mac.sesound=off` leaves the speaker alone as before. Replace kernel8.img.
- **Parameter RAM and the clock kept on the card (SE board).** When the SE's clock chip does not
  answer (a leaked battery is the usual reason), the kernel answers in its place; what the Mac sets
  there (AppleTalk, the startup disk, Monitors, the sound volume, the time) used to be lost at
  power-off. It is now kept in `pram.bin` in the card's root, the file the solo board already uses,
  and read back at the next start. The clock goes on from the last save (the Pi has no clock of its
  own); set it in the Date & Time control panel and it is saved too. A clock chip that answers is
  used as it is. Replace kernel8.img.
- **Fixed: an SE with nothing on its SCSI bus waited for ever at the question-mark disk.** With no
  internal disk and nothing on the external port (the BlueSCSI taken off), the bus has no terminator,
  its lines float, and the Mac's SCSI Manager waited for ever for the bus to become free, so a disk image
  on the card never started the Mac. The kernel now looks at the bus before the Mac starts and, when it
  floats, answers the SCSI chip as an empty bus: the scan ends at once and the image starts the Mac. The
  log says which (`[PSMAC:SE] SCSI: ...`); `mac.sescsi=real` uses the chip all the same,
  `mac.sescsi=empty` never. With the BlueSCSI attached nothing changes, and `mac.boot=image` starts from
  the image with the BlueSCSI beside it. Replace kernel8.img.
- **A disk image on the card as the SE's startup disk.** With no SCSI disk holding a System (or none
  at all), the SE now starts from a disk image on the card (`mac.image=NAME`), which until now only
  mounted beside a startup disk. The declaration ROM's PiDisk entry has a boot record, the code the
  IIci ROM runs to start from a NuBus card, and the kernel points the Mac's default startup device at
  it for as long as the start needs. `mac.boot=auto` (the default) tries the SCSI disk the parameter
  RAM names first (ID 0 unless Startup Disk chose another), then the image; `mac.boot=image` the image
  first; `mac.boot=scsi` leaves it to the parameter RAM. Works on the solo board too. The image must
  be a startup disk (a System Folder with its boot blocks; a partitioned `.hda` is fine). Replace
  kernel8.img and rebuild the container with the new declaration ROM.
- **Address lines tested at every start (SE board).** The kernel writes and reads the SE's memory
  with each address line alone and each pair of lines before the Mac starts, and names a stuck,
  missing or bridged line with the 68000 socket's pins: the stripes over the top hundred rows of the
  user's SE were A14 and A15 bridged by solder at the PiStorm's address latch.
- **Fixed: "Parity has been disabled ..." at startup on the SE.** One bit of the VIA, the floppy drive
  select on an SE, could make the IIci ROM take the SE for an IIci with parity. Also: after every
  RESET (each Restart) the SE's RAM is put back at address 0, and the trap-table debugging watch,
  which put forty lines on the HDMI log at every start and a trap on every low-memory write, is off
  unless `mac.watchtraps=1`.
- **Two screens on the SE: its own and HDMI.** On `mac.board=se` the Pi's HDMI output can now be a
  second screen beside the SE's 512 x 342, any size up to 1920 x 1200 and any depth up to millions of
  colours (with 32-bit addressing), the SE's screen the main one: move windows across, set the HDMI
  screen's depth in Monitors. The Mac sees two video cards, slot 9 (the SE's screen) and slot $A
  (HDMI), from one declaration ROM file per HDMI size, `aurora68-se-1024x768.declrom` and so on. Put
  it in the container, set the HDMI mode in config.txt, take `mac.console=hdmi` out of cmdline.txt
  and add `mac.screen=WxH`, and copy the new extension **PiScrn** onto the System Folder: at the
  first start it arranges the two screens and restarts the Mac once (READ-ME-FIRST.txt, docs/12).
  `mac.hdmi=mirror` gives back the SE's picture on HDMI, `mac.hdmi=log` (or `mac.console=hdmi`, as
  in the release's cmdline.txt) the log, at the HDMI size now. Also: USB and Bluetooth mice and the
  remote control reach a second screen (they stopped at the first one's edge, on every board);
  PiColor opens on the second screen wherever it is; with `mac.console=hdmi` the SE's own screen
  no longer freezes; the remote control photographs either screen (`?display=1`). Replace
  kernel8.img, the declaration ROM, PiColor; add PiScrn.
- **The log says when the Pi's power is short.** In the SE the Pi is powered through the 68000
  socket, and a tired analog board or a Pi 3B's appetite can pull it below the firmware's
  threshold (about 4.63 V). The kernel now asks the Pi's firmware every two seconds and logs each
  change: `power: under-voltage now`, `ARM frequency capped`, `throttled`, `soft temperature
  limit`, and `power: normal again` with what has happened since boot. The first under-voltage is
  also a `[BOOT]` line, and the remote control's `/state` has the bits under `power`. On by
  default; `mac.power=off` stops it. Replace kernel8.img.
- **A Pi that fits the SE: the 3A+ and the Zero 2 W.** The classic PiStorm board is laid out for a
  3A+; a 3A+ or a Zero 2 W fits it, a 3B or 3B+ overhangs it, the original Zero W cannot run this.
  READ-ME-FIRST's new "Which Raspberry Pi" table says what each board has. Fixed for them:
  - a 3A+ was taken for a 3B+ (its firmware passes the 3B+'s device tree), kept the wired card and
    looked for an Ethernet chip it does not have; the kernel now reads the board's revision code
    and logs "[PSMAC] board: ...". The wired card is left out on both, so the WiFi is the Mac's
    network card; `eth=usb` takes a USB Ethernet adapter instead;
  - a 512 MB Pi gave the Mac 72 MB, and 8 MB with a 96 MB disk image in the container: it now gets
    128 MB either way, with room for a disk image on the card of up to about 99 MB (the log says
    how much, and says so in a MEMORY line when something does not fit);
  - the one-card container (every board's firmware, as get-firmware.sh prints it) brought no WiFi
    firmware to a 3A+, 3B+ or Pi 4: the kernel kept only the first eight files;
  - the Zero 2 W's later chip, the BCM43436s, gets its own firmware (get-firmware.sh fetches it);
  - a low-speed USB keyboard or mouse plugged straight into the one port (no hub) is now spoken
    to at low speed (not testable in QEMU), and a hub pulled out of that port is noticed;
  - on the SE board the CPLD's start ran twice at once from two cores; once now. The 200 MHz
    CPLD clock is checked against the Pi's PLL and logged ("CPLD clock on GPIO 4: ...").
  Tested in QEMU's 3A+ model (512 MB, USB keyboard and mouse behind a hub); the Zero 2 W by reading
  only. Replace kernel8.img, config.txt (a `[pi02]` section) and get-firmware.sh, and run
  get-firmware.sh again for the two new Zero 2 W files.
- **Booting 15 seconds faster on a Pi 3 with Bluetooth.** The kernel waited at every character of
  its log for a serial port that does not send (the Pi 3's PL011 belongs to Bluetooth), and that
  was most of the time the firmware's rainbow screen stayed up: the 68k started at 19 s. It now
  stops waiting after the first try; expect the 68k about half a second after the kernel starts.
- **PiLog saves the log as text, and the kernel keeps it on the card.** Instead of photographing
  the window: File > Save Log (Command-S) writes the lines shown, with the parts and the filter, to
  a TeachText document named "PiLog <date> <time>" (Option for the whole log; TeachText opens up
  to 32 KB, so read a whole log on another computer, copied there through Lagoon). Save to Card
  (the button, or File > Save Log to SD Card) writes the whole log to aurora68.log in the SD card's
  root, overwritten each time, to read on another computer; the kernel also does it by itself
  right after a crash record, so the log of a crash survives switching off. Passwords never show:
  wifi.psk and any option named psk, pass, key or secret, the password in mac.wifisim and the key
  in bt.dev become *** in PiLog, in saved files and in aurora68.log, and in the kernel's own lines
  that repeat cmdline.txt (on the serial line and the HDMI screen). Replace kernel8.img and PiLog.
- **Fixed: the Pi stopping for good with two disk images on the card** (`mac.image=A,B`, both
  files on the card): the log ended with "the Mac waits for block 0 from the card". One image was
  never affected. A block the Mac waits for still comes before anything else is loaded.
- **An option given twice in cmdline.txt is reported**: the log names the option, the value used
  (the first) and the ones ignored. Passwords are not shown.
- **Fixed: "Error type 41" (the Finder could not be loaded) booting from a disk image on the card.**
  When the Pi was busy elsewhere (joining the WiFi) the Mac could be given blocks of the image that
  had not yet come in from the card. Every read now waits for its blocks, and the Mac's own core
  reads them from the card itself when the rest of the Pi is busy. An image inside the container
  was never affected.
- **More than one disk on the Pi alone (`mac.board=solo`).** A second disk image, in the container or
  as a file on the card beside the first, never appeared on the desktop: as a SCSI disk it needed
  its own driver to mount it, and the Iomega driver on most images mounts only the startup disk.
  The first image is now SCSI ID 0, the startup disk, and every further one a PiDisk volume, which
  mounts itself a few seconds after the Finder starts; an Apple-partitioned image is served as its
  HFS partition. Several images on the card work too (every image file in the card's root, or
  `mac.image=A.hda,B.img`). `mac.disks=scsi` brings back the old way. **Fixed:** the first write to
  a PiDisk volume held in memory (an image in the container or on the card) stopped the Pi's service
  core, and with it the disk, the network and the screen's VBL. Replace the declaration ROMs: PiDisk
  now waits long enough for a block still coming in from the card.
- **A crash record in the log.** When the Mac bombs ("Sorry, a system error occurred"), the Pi's
  log now holds what the processor was doing: the program, where in memory it was, its registers,
  the instructions and the stack. After pressing Restart, open PiLog and filter for `CRASH`, or
  copy those lines from the serial log, and send them with a report.
- **Fixed: the Finder's "bad F-Line instruction" a few minutes after opening a window**, seen with
  Lagoon installed on the Pi alone (`mac.board=solo`). It was the interrupt fault fixed for
  Speedometer: with the fix, the same test runs clean.
- **PiLog: Clear, a text filter and Follow.** A second row of controls under the part check boxes.
  *Filter:* shows only the lines that contain the text, in any case, together with the check boxes;
  several words must all be there and `-word` hides the lines with it. Typing anywhere in the window
  goes to the field, Esc or its small close box empties it, and the count beside it says how many
  lines show ("5 of 688 lines"). *Clear* (Edit > Clear Log, Command-K) empties the window but
  not the kernel's log, which the serial copy and other readers still have; Edit > Show Earlier
  Lines brings the earlier lines back. *Follow* (View > Follow New Lines, Command-T) keeps the view at
  the newest line; scrolling up unchecks it and scrolling back to the bottom, or End, checks it
  again. Copy keeps working, Paste goes into the filter, and the window still fits the SE's screen.
- **Parameter RAM kept on the card (the Pi alone, `mac.board=solo`).** AppleTalk active in the
  Chooser, the Network control panel's connection (Lagoon EtherTalk), Monitors' depth, the startup
  disk and the sound used to go back to the defaults at every power-on. The kernel now keeps them
  in `pram.bin` on the SD card, as a real Mac keeps them in a chip with a battery: written a
  second after the Mac changes them, once the Finder is up, and read before the Mac's first look at
  the next power-on; the clock goes on from where the last save left it. `mac.appletalk=1` and
  `mac.xpram=` still apply on top; `mac.card=ro` or `off` stop the writing; delete `pram.bin` for
  the defaults.
- **Both network cards on every board that has two: the Pi 3's wired port is driven.** The Pi 3B's
  RJ45 socket is a LAN9514 on the Pi's own USB bus and the 3B+'s a LAN7800 behind two USB hubs;
  the kernel now drives both (beside the USB keyboard and mouse, on the same bus), as the wired
  card of the slot-9 card, so the Mac has its wired card ($81) and its WiFi ($83) side by side
  on a Pi 3B, a 3B+ and a Pi 4. Only a board with no wired port (3A+, Zero 2 W) or `eth=off`
  loses the wired card. Riptide uses both, en0 and en1, with DHCP on each and the default route
  through the wired one while its link is up, moving to the WiFi when the cable is pulled; MacTCP
  uses the first card, the wired one; the Network control panel shows one Lagoon EtherTalk icon
  per card. **Not yet tested on a real Pi 3B or 3B+**: the USB network driver was proved in the
  emulator against QEMU's USB network device, not against the LAN9514 or LAN7800 themselves. The
  log lines to send: `[ETH] LAN9514 found at USB address 2`, `[ETH] link up, ...`, and the
  `[ETH]   LAN9514: running ...` line every 15 seconds. If the chip is not found, the Mac's wired
  card refuses to open and the WiFi carries on; `eth=off` hides the card as before.
- **Two drivers, one interrupt.** With both network cards open the wired driver used to take the
  WiFi's interrupts, and the WiFi's frames waited a quarter of a second for its timer: replace
  every declaration ROM along with `kernel8.img`.
- **One SD card for a Pi 3 and a Pi 4.** `get-firmware.sh` (new in the zip) fetches the Pi's boot
  files for every board and every board's WiFi and Bluetooth firmware, checks each against its
  SHA-256, and prints the `make-container.py` line; the kernel takes the WiFi firmware by the
  chip's id and the Bluetooth firmware by the board, so one container serves a 3B, a 3B+ and a 4.
  Bluetooth pairings do not move between boards; the card writer is the Pi 3's only (on a Pi 4
  nothing is written back).
- **Where a ping's time goes.** Every ICMP echo through either card is timed in the kernel log
  (`[NET] echo wifi seq N: took->out ..., out->back ..., back->mac ...`), and the heartbeat says
  which part of the service loop took longest. The big screen's picture is now converted a band at
  a time, a millisecond or so per turn of the loop, instead of 20 ms in one go at 1920 by 1200,
  which held up the WiFi, the disk and the network board's interrupt (the 80 ms pings to the
  router on the user's Pi 3B at 1920 by 1200). The WiFi's power saving is now checked after every
  join and switched off if the firmware took it up (`[WIFI] power save: PM ...` in the log): with it
  on, the access point holds each reply until the next beacon. With Riptide's own fix (a waiting
  program is woken at once, not at the next tick) the wired port's 20 ms should drop to a few.

- **Booting faster.** From power-on to the Mac's first instruction, and from there to the Finder,
  is now much shorter (docs/08 item 50 has the timeline):
  - A disk image can sit on the card as a file of its own beside `aurora68.cpio` (`MyMac.hda`, or
    `mac.image=NAME`) instead of inside it. The Pi firmware reads the whole container before the
    kernel even starts, five to ten seconds for 100 MB on a Pi 3; the kernel now reads the image
    in the background while the Mac boots, the blocks the Mac asks for first, and writes the Mac's
    changes back into the same file. On the bench it is the startup disk, in the SE the PiDisk
    volume. An image inside the container still works and wins if there is one.
  - The IIci ROM patch skips the memory test (the Pi's memory is not a SIMM), cuts the startup
    chime nobody hears to nothing, and waits 10 ms instead of 250 at every empty SCSI ID (twice
    per boot, six IDs). Make the container again, or let the kernel patch a stock ROM.
  - The kernel's log no longer waits for the 115200 baud serial line (`mac.synclog=1` brings the
    old behaviour back), the USB start runs on its own core, and the ROM's first RESET no longer
    remakes the HDMI frame buffer or holds the SE's reset line for 40 ms.
  - `kernel8.img` ships gzip-compressed (1 MB instead of 5) and `config.txt` has `boot_delay=0`.
  - Every step is timed in the log, `[BOOT] t=N.NNNs what`, counted from power-on; the first line is
    the firmware's part. Please send those lines from a real Pi 3B.
  - PiDisk's volume appears a few seconds after the Finder instead of a minute after power-on.
- **Fixed: no screen when the declaration ROM's size did not match `mac.screen`.** A container whose
  only declaration ROM was for another size (aurora68-1920x1200.declrom with mac.screen=1920x1080)
  left slot 9 empty: no Pi screen, no PiDisk, no input, the log on HDMI for ever. The kernel now
  takes the plain declaration ROM, else the sized one, and gives the screen that ROM's size, saying
  so in the log; a container with no declaration ROM at all is reported at every heartbeat.
- **Fixed: Speedometer, and anything busy with interrupts, freezing or bombing on the Pi alone**
  (`mac.board=solo`). Run ALL Tests ended in "bad F-Line instruction" or a freeze with the pointer
  still moving. An interrupt the Mac had already answered stayed raised for up to a millisecond,
  and System 7 took it again and again, each time deeper into the stack, until the stack ran over
  the program's memory. The kernel now lowers the interrupt the moment the Mac answers it, as the
  real chip does. Run ALL Tests finishes, with every extension of the test image loaded.
- **Speedometer's zeros are its own clock.** Speedometer times each test in sixtieths of a second.
  On the Pi many tests, the FPU ones above all, finish within one sixtieth, and Speedometer shows
  0.000 for them, or 2147483.65 where it divides by that time: read those as "faster than
  Speedometer can measure". More iterations do not help, since it divides the time by them in
  whole sixtieths. The FPU itself runs every 68882 instruction natively.
- **The WiFi messages say where the firmware goes**: in the container, with make-container.py (they
  said a WIFI folder on the SD card, which is the Amiga's way). A container with no WiFi firmware
  is said once at boot, with the three file names a Pi 3B needs, and PiLog no longer shows the
  WiFi's state line every five seconds, only when it changes.
- **1920 by 1200 in millions of colours.** The Pi's screen can now be a 1920 by 1200 monitor at
  32 bits: `hdmi_group=2` and `hdmi_mode=69` in config.txt, `mac.screen=1920x1200` in
  cmdline.txt, and the new `aurora68-1920x1200.declrom` in the container. Every screen size the
  kernel accepts, up to 1920 by 1200, now offers millions of colours (1080p only just did).
  Replace every declaration ROM along with `kernel8.img`: the frame buffer for thousands and
  millions of colours has moved, and an old declaration ROM with the new kernel (or the other way
  round) shows a grey screen in those modes.
- **Fixed: the network not working at bigger screen sizes on a Pi 3.** The declaration ROMs for
  the larger screens list the wired Ethernet card first, which a Pi 3 does not drive, and MacTCP
  and Riptide take the first card they find: the Mac sent its packets into a dead card. The kernel
  now leaves the wired card out of whatever declaration ROM it serves when the Pi has no working
  wired Ethernet (no GENET, which only the Pi 4 has, or `eth=off`), so the WiFi is the Mac's card
  at every size. The log says "the wired Ethernet card ($81) left out". Lagoon EtherTalk set to the
  wired card falls back to the first card it finds, now the WiFi.
- **WiFi-only declaration ROMs for every size**, `aurora68-wifi-WxH.declrom` (like
  `aurora68-wifi.declrom` at 640 by 480), for anyone who wants the file to say it. Put only one
  declaration ROM of a size in the container: the kernel takes whichever comes last.
- **PiDepth** is in the kit: renamed "PiDepth 32" and put in Startup Items, the Mac starts in
  millions of colours on a board whose parameter RAM forgets the Monitors setting.

## 0.10 — The Bluetooth menu, PC keyboards (18 November 2026)

- **The Bluetooth menu.** A Bluetooth icon beside the WiFi one in the menu bar. Its menu shows the
  keyboards and mice the Pi knows, searches for new ones and pairs them (showing the passkey to
  type when a keyboard asks for one), and forgets a device from its submenu after asking. The two
  menus are now one extension, `Wi-Fi & Bluetooth`: remove the old `WiFi Menu` from the Extensions
  folder when you add it.
- **The WiFi menu hangs from the menu bar** with no gap, and its password dialog follows Apple's
  1992 Human Interface Guidelines (OK outlined, a note icon, bullets for the password). The check
  box says "Remember this network".
- **PC keyboards: `mac.altcmd=1`** in cmdline.txt swaps Alt and the Windows key, so the key beside
  the space bar is Command, as on a Mac keyboard.
- **The Mac answers on the network by name** (Riptide: mDNS is on). `ping macintosh.local` from
  another computer reaches it; the name is the one in the Sharing Setup control panel.
- **The FPU is found.** Programs saw no FPU (Speedometer: "No FPU"); they now see a 68882 beside
  the 68030, and floating-point programs can use it.

## 0.9 — The WiFi menu, AppleTalk (18 November 2026)

- **The WiFi menu.** A WiFi icon at the right of the menu bar, as on today's Macs: it shows the
  signal, and its menu lists the networks around, joins one (asking for its password), switches
  the WiFi off and on. "Remember this network" saves the network in cmdline.txt on the card, so the
  Pi joins it at every power-on. It is the `WiFi Menu` extension in the kit's disk image: drop it
  on the System Folder and restart.
- **AppleTalk on the Pi alone.** Switching AppleTalk on in the Chooser no longer stops the next
  start at "Welcome to Macintosh", and the Network control panel opens. `mac.appletalk=1` in
  cmdline.txt starts with AppleTalk on.

## 0.8 — Restart, sound, and the CPU (18 November 2026)

- **Restart from the Special menu works.** It ended in a Sad Mac (0000000F 00000033) when the
  mouse or keyboard was used during the restart.
- **Programs that play sound no longer freeze the Mac** (the end of Speedometer's tests,
  Lemmings): the stand-in sound chip now fills and empties at the real chip's rate.
- **The Mac reports a 68030** (it said 68020): About This Macintosh, Gestalt and Speedometer.
- **USB keyboards and mice plugged in at power-on** are found without unplugging them: the Pi
  tries again for half a minute.
- **Microsoft Word** starts (4.0 stopped with "bad F-Line instruction"; 5.1 showed the spinning
  watch): the emulator now handles programs that patch their own instructions.
- **Lemmings** plays, with its music.

## 0.7 — USB keyboards and mice (18 November 2026)

- **USB keyboards and mice on the Pi 3.** Plug a USB keyboard and mouse into the Pi's USB ports and
  they work on the Mac, as Bluetooth ones do: the cursor, the buttons (right is Command-click,
  middle Option-click), typing, Command-key shortcuts. The Pi takes the first keyboard and the
  first mouse it finds and leaves every other USB device alone. Unplugging and plugging back in
  works (within two seconds). The kernel log shows `[USB] start rc=0: 1 keyboard, 1 mouse`.
  Tested in the emulator; on a real Pi 3, if the devices do not appear, try `usb=pio` in
  cmdline.txt and send the `[USB]` lines from the log. `usb=off` turns USB off.

## 0.6 — PiLog, and the modifier keys (18 November 2026)

- **PiLog**, the Pi's log on the Mac: a window that moves, resizes, zooms and scrolls, follows
  new lines, and filters by part (Kernel, Mac, WiFi, Bluetooth, Network, Card; Option-click a box
  for that part alone, All for everything). Text can be selected and copied. It starts at boot from
  the image's Startup Items (drag it out of `System Folder:Startup Items` to stop that) and sleeps
  between looks at the log. The kernel keeps the last 64 KB of its log in the card window from
  boot, so PiLog shows the boot too.
- **Modifier keys from USB and Bluetooth keyboards.** `.PiInput` set the wrong KeyMap bits, so
  Command, Shift, Option and Control never reached the Mac's events: Command-key shortcuts and
  Shift-click did nothing, and programs reading the keyboard with GetKeys (games) saw the
  wrong keys. Fixed; this is in the declaration ROM (`aurora68-wifi.declrom`).
- For developers: `mac/c`, a kit for writing Mac programs in C with the Debian m68k cross
  compiler (`mac/c/README.md`); `mac.inputclick=` for scripted clicks in the testbed.

## 0.5 — Bluetooth mice and keyboards on the Pi 3 (17 November 2026, 23:00)

- **Bluetooth on the Pi 3 family.** The Alice68 Bluetooth host (Classic and LE keyboards and mice,
  from the Pi 4 work) now runs on a Pi 3B, 3B+, 3A+, Zero W and Zero 2 W: BT_ON by board type
  (the firmware's GPIO expander, or GPIO 45/42 on the Zeros), the BCM2837's pull registers,
  BCM43430A1.hcd for the 3B's chip. A Pi 3 has one PL011 and Bluetooth needs it, so the kernel
  moves its log to the mini UART on the same header pins when Bluetooth starts; config.txt no
  longer carries dtoverlay=disable-bt.
- **Pairing without a pointer.** `bt.pair=1` pairs with the first keyboard or mouse a scan finds
  in pairing mode (`bt.pair=NAME` for one by name), and the log prints the `bt.dev=` word that
  makes the pairing permanent. The shipped cmdline.txt has it on.
- **The card writer** (psmac_card.c): the kernel drives the Pi 3's SD card through the sdhost
  controller (the Arasan stays the WiFi's) and keeps two things across a power cycle:
  Bluetooth pairings in `pairings.txt` (created by the kernel), and the disk image's changes,
  written back into `aurora68.cpio` at the image's own offset a second after the Mac stops
  writing. The container is written only after its size and first sector match the copy in
  memory; cmdline.txt and config.txt are never touched. `mac.card=ro` / `mac.card=off`.
  Tested in QEMU (a FAT32 card image: the written-back container parses, its changes lie only
  inside the image, fsck.vfat finds nothing, and the next boot reaches the Finder from it);
  not yet on the Pi.
- Also: a container larger than 8 MB is kept below the kernel's block at the top of RAM (the
  firmware's followkernel placement corrupted a 100 MB one); config.txt loads it at a fixed
  address. Bluetooth on the 3B/3B+/3A+ without CTS/RTS flow control (their chips have none).
- The Pi 3B's Bluetooth path ran on the hardware: an LE mouse paired, reconnected and drove
  the Mac's input (18 November).

## 0.4 — a Pi that boots System 7 on its own (17 November 2026, 12:30)

- **The solo board** (`mac.board=solo`): no Macintosh behind the Pi at all. The kernel answers the
  VIA with the clock/PRAM chip and the ADB transceiver behind it, the SCC, the IWM and an NCR
  5380 with a SCSI disk for each disk image in the container, next to the RBV, ASC and VDAC it
  already answered on the SE board. Put a System 7 disk image (`*.img`, `*.hda`, `*.image`) into
  the container with make-container.py, set `mac.board=solo` in cmdline.txt, and the Mac boots
  from it to the Finder on the HDMI screen. The image lives in RAM: what the Mac writes lasts
  until the power goes (a 1 GB Pi takes images up to a couple of hundred megabytes). No keyboard
  or mouse yet: the ADB bus is empty until the Pi has input devices to put on it. AppleTalk is
  off in the kernel's PRAM (LocalTalk would wait for SCC interrupts the model does not raise).
- On the other boards a disk image in the container becomes a PiDisk volume (RAM-backed).
- The testbed grew `tools/run-solo.sh`: QEMU alone, no MAME, screenshots through the monitor.

## 0.3.1 — the first hardware fixes (17 November 2026, 10:00)

The kernel from the first morning on a real Pi 3B v1.2, standalone with an HDMI monitor. The
WiFi joins a WPA2 network on the 3B; the rest of 0.3 is unchanged. Only `kernel8.img` differs.

- **Black screen after the rainbow** (0.3): the VideoCore's memory map overlapped the peripheral
  window the kernel keeps at 0x3F000000 on a Pi 3 with gpu_mem=64; clipped.
- **Black screen a minute into the boot**: the VideoCore mailbox had no lock between the
  display (CPU0, the 68k's RESET) and the WiFi (CPU1), and Emu68's receive loop matched replies
  by channel only; one lock, replies matched by buffer address.
- **The Pi 3B's WiFi chip did not answer**: the firmware boots from the SD card through the
  same Arasan host the WiFi uses, and the card slot was still routed to it; the slot's pins are
  detached first on a Pi 3. The host's pin pulls go through the BCM2837's registers now (the
  BCM2711's do not exist there). WL_ON is selected by board type: the expander line on the 3B,
  3B+, 3A+, 4 and CM4, GPIO 41 on the Zero W and Zero 2 W.
- The heartbeat carries a `[WIFI]` line; the kernel's log draws each glyph completely (the
  HDMI console smeared on the hardware); the GPIO transport's reset wait is bounded to two
  seconds.
- Known: the 68k ROM loops in decoder detection with "TRANSPORT DEAD" until a PiStorm board
  and an SE are behind the Pi, as expected.

## 0.3 — the first build for the hardware (17 November 2026, 05:30)

For a classic PiStorm (EPM240, stock firmware) in a Macintosh SE's 68000 socket with a Pi 3B,
3B+, 3A+ or Zero 2 W. **Untested on hardware**: this is the build that tests it. Everything in
it ran in the testbed, where MAME's Macintosh SE stands in for the logic board.

- **The classic PiStorm's GPIO protocol** as the transport (`mac.bridge=gpio`, the default
  outside the testbed): the CPLD driven with Emu68's own bus-cycle sequences, every wait
  bounded, so a Pi with no SE behind it still reaches its HDMI screen and its log.
- **The Macintosh SE board layer** (`mac.board=se`, in the shipped `cmdline.txt`): the IIci ROM's
  VIA, SCC, 5380 and IWM reached where the SE has them; the RBV, ASC and VDAC answered by the
  kernel; the SE's screen fed from the Pi card's frame buffer. In the testbed it boots System
  7.1 from the SE's SCSI disk to the Finder on the SE's own 512 by 342 screen, with PiDisk
  mounted beside it (`docs/img/system71-finder-on-macse.png`).
- **A Pi 3B's WiFi chip** (BCM43438) has its own path in the WiFi module now, next to the
  3B+/3A+/4's BCM43455; the firmware files for each are in the read-me, with the download
  commands.
- **The container builder patches a stock IIci ROM** (0.1 and 0.2 packed it as given and left
  System 7.1 to an occasional zero divide at boot), with a precomputed byte delta
  (`patches/iici-368CADFE.delta.json`), so plain Python is enough; the first attempt wanted the
  m68k assembler, which a Mac does not have. `rompatch.py` and `patches/iici.json` remain the
  delta's source. The kernel applies the same delta in memory when the container holds a stock
  ROM, so nothing on the card has to be patched by hand at all.
- `config.txt` carries `dtoverlay=disable-bt` so the kernel's log is on the header's GPIO 14/15;
  Bluetooth stays off in this build (`bt=off`).
- **The kernel's log on the HDMI screen** (`mac.console=hdmi`, in the shipped `cmdline.txt`): the
  same text as the serial line, drawn with Emu68's font into the VideoCore buffer, so a bench
  without a serial cable still has a log. Without the option the log shows until the Macintosh's
  video driver turns the second screen on.

### Known limits of 0.3
- Nothing has met a real CPLD or a real SE yet; the SE's timing may differ from MAME's.
- On the SE board: keyboard and mouse through the SE's own ADB are wired but untried (the
  testbed had no ADB input); the floppy (IWM) and sound are untried; the SE's speaker is silent
  (the ASC is a stand-in). Keyboards and mice through the Pi's USB need a driver the Pi 3
  does not have yet (DWC2).
- The Pi's HDMI shows the same 512 by 342 picture as the SE's screen; two different screens
  on that board come later.
- Bluetooth and the serial log share the Pi 3's one PL011; the log won this build.

## 0.2 — colour, bigger screens, more memory (17 November 2026)

Still a testbed build (see 0.1 below for what that means); the same SD card layout. What changed:

- **Thousands and millions of colours** on the Pi's screen: the second display offers six modes
  (black and white, 4, 16, 256, thousands, millions) in the Monitors control panel. The direct
  modes and all larger screens live in 8 MB of Pi memory mapped into the slot, so the Macintosh
  pays nothing for them; the Pi's VideoCore scans out 32 bits.
- **Screen sizes**: the second screen can be 800 by 600, 1024 by 768, 1280 by 720, 1280 by 1024
  or 1920 by 1080 as well as 640 by 480. Set `hdmi_mode` in `config.txt`, add
  `mac.screen=WxH` to `cmdline.txt` and build the container with the declaration ROM of that
  size (`aurora68-1024x768.declrom` and the others are in the zip). The `'scrn'` resource's
  rectangle must be the screen's size (docs/10).
- **Up to 128 MB of Macintosh memory**, the most the IIci ROM sizes on its own (two banks of
  64), and the default is now "what the Pi can spare, up to 128": a 512 MB Pi Zero 2 W and an
  8 GB Pi 4 both give the Macintosh 128 MB, a smaller board gives what is left after the
  kernel's 192 MB. `cmdline.txt` no longer pins `mac.ram=`. Memory sizes that fill bank A and
  part of bank B (72, 80, 96 MB) work too.
- **Two boot-time faults fixed** on the way: the JIT re-verifies code loaded into the second
  megabyte of RAM in 32-bit mode (it used to treat that megabyte as ROM, which it is only in
  24-bit mode), and self-looping `dbf` delay loops take real time again, which is what System
  7.1's speed probe divides by (the intermittent zero divide at boot that 0.1 listed).
- New options: `mac.screen=`, `mac.vcswap=` (red/blue order if a board's firmware disagrees),
  `mac.dbfslow=` (reads per turn of a delay loop; 1 by default, 0 for none).
- **Hardware target named**: a classic PiStorm (EPM240, DIP-64) with a Raspberry Pi 3 in a
  socketed Macintosh SE; `docs/12-hardware-bringup.md` is the plan. The kernel now also looks
  for the Pi 3B's WiFi and Bluetooth firmware files (BCM43438: `brcmfmac43430-sdio.*`,
  `BCM43430A1.hcd`), but the WiFi module's chip layer still knows only the BCM43455 of the
  3A+/3B+/4; the 43438's Cortex-M3 path is on the list before the first WiFi on a 3B.

Macintosh-side files are unchanged except the declaration ROMs; replace `kernel8.img`, rebuild
`aurora68.cpio` with the new `aurora68.declrom` (or the size you want) and keep your
`config.txt` and `cmdline.txt` (drop `mac.ram=64` from it to get the new default).

## 0.1 — the testbed build, packaged (17 November 2026)

Download: `Aurora68-0.1.zip` from the [v0.1 release](https://github.com/farsonic/Aurora68/releases).
Unzip it and copy everything in it to the root of the SD card's FAT partition, next to the
Raspberry Pi firmware; `READ-ME-FIRST.txt` in the zip walks through it, including the one step
that cannot be done for you: making `aurora68.cpio` from your own Macintosh IIci ROM with
`make-container.py`.

**Read this first.** 0.1 is the state of the project at the end of its second day, packaged so
that the SD card layout, the container format and the Macintosh-side files are fixed before the
hardware work. Everything below was verified in the testbed (Emu68 under QEMU, the Macintosh
IIci motherboard under MAME with a bridged CPU). **It does not yet run on a real PiStorm**: the
kernel's transport to the motherboard is the testbed's bridge; the PiStorm GPIO transport is
the next piece of work. On hardware, this build starts the Pi, shows its boot splash on HDMI and
waits for a motherboard. 0.2 will be a drop-in `kernel8.img`.

### What works (in the testbed)
- **System 6.0.8 and System 7.1 boot** on the Macintosh IIci ROM with the Pi as a NuBus card in
  slot 9; the Slot Manager loads the Pi's drivers from the declaration ROM at boot.
- **PiDisk**: a disk image on the Pi mounts on the desktop.
- **Ethernet** (`.ENET` driver): ARP round trips; **MacTCP 2.0.6 pings** through it
  (`tools/mac/mactcpcfg.py` configures MacTCP without the control panel).
- **WiFi**: the same driver as a second network card; PiWiFi scans, joins with a name and
  password, disconnects, switches the radio; MacTCP pings over it. (In the testbed against a
  simulated radio; the chip is driven by the Alice68 module on hardware.)
- **Keyboard and mouse** through the Pi (`.PiInput`): USB and Bluetooth devices become Mac
  events, with the card's slot interrupt.
- **Macintosh SE by name**: PiMach makes Gestalt and SysEnvirons answer "Macintosh SE"; About
  This Macintosh shows it with the compact-Mac picture.
- **A second screen** on the Pi's HDMI: 640 by 480, 1 to 8 bits (256 colours), the Finder's
  desktop spanning both screens, Color QuickDraw drawing on it (PiColor). System 7 activates
  a second screen only with a `'scrn'` resource in the System file; `tools/mac/mkscrn.py` and
  `rsrcadd.py` make and install one, with the values PiScreens prints (docs/10).
- **32-bit addressing** and up to 64 MB of Macintosh memory (`mac.ram=`).
- Status (PiStatus), Bluetooth (PiBlue) and the test programs.

### Known limits
- No PiStorm GPIO transport yet (above). No SD-card disk images for PiDisk on hardware yet
  (the testbed serves host files); no real WiFi chip in the testbed; 128 MB of Macintosh
  memory bombs during the boot (64 works); the second screen has one resolution and no gamma;
  Open Transport, Fetch and friends are untested; a System 7.1 intermittent zero-divide at
  boot (a speed probe) is still being chased.
- The Macintosh-side programs are plain text windows with single-letter commands; the
  Alice68-style settings program is planned (docs/11).

### Installing on the Macintosh
The drivers need no installation: they are in the declaration ROM. From `Mac/`, put `PiMach`
and `PiDisk` in the System Folder (System 6) or in Extensions (System 7) if you want them, and
the applications anywhere. `Aurora68-Utilities.img` is an HFS image with all of them.

### Versions
Emu68 1.1 line (upstream commit 61a61f7) with the psmac variant; Alice68 modules of
16 November 2026; MAME 0.264 for the testbed; QEMU 8.2.2. Built with GCC 13.3 (aarch64),
binutils 2.42 (m68k), cmake 3.28, Python 3.13, hfsutils 3.2.6. `CLAUDE.md` in the repository
has the full build.
