<!-- SPDX-License-Identifier: MPL-2.0 -->
# 27. Debian m68k Linux on Aurora68

*28 November 2026.* The owner wants a modern Debian m68k on the SE, built on his MacBook with one script and copied
to the SD card. A/UX 3.1.1 had shown the week before that the emulated 68030 MMU (`mac.mmu=full`, docs/23 sections 11
and 12) and the board layer's IIci chips (VIA, RBV, SCC, NCR 5380, ADB through the VIA, docs/25) carry a Unix that
drives the hardware itself. Linux/m68k has a Macintosh port that knows the IIci. This is the record of the two
pieces made that day: the kernel starting Linux directly, without Mac OS and without Penguin (`mac.linux=`), and the
build script (`tools/linux/`). Where something is our reading and not an observation it says *inference*.

## 1. What Linux wants from a Macintosh booter

Read in Linux 6.18.65 (`arch/m68k/kernel/head.S`, `arch/m68k/mac/config.c`, `arch/m68k/include/uapi/asm/bootinfo.h`
and `bootinfo-mac.h`, `arch/m68k/kernel/setup_mm.c`), the source tree the build uses:

- **Where.** The kernel is linked at 0 (`PAGE_OFFSET` 0 on a Motorola MMU); the ELF's first segment starts at 0 with
  the ELF header in the page below `_stext` ($1000), the entry is `_start` ($2000), one page above it. head.S runs
  position-independent with the MMU off, takes the physical address of `_stext` as the kernel's start, and maps
  `PAGE_OFFSET` to it: loading the segments at their addresses with the memory chunk at 0 is what Penguin does.
- **The bootinfo** is a list of records (`tag`, `size`, data) **right after `_end`** (head.S's `get_bi_record` starts
  at `lea %pc@(_end)`), ended by a zero tag; head.S puts its first page tables in the page after the list. The bss
  is the booter's to clear. The machine-independent records: `BI_MACHTYPE` (3, Macintosh), `BI_CPUTYPE`,
  `BI_FPUTYPE`, `BI_MMUTYPE` (2 each: 68030, 68882, 68030), `BI_MEMCHUNK` (address, size), `BI_RAMDISK`,
  `BI_COMMAND_LINE`. The Macintosh ones Linux reads (`mac_parse_bootinfo`): model (the Gestalt ID, 11 for the IIci),
  the screen's physical address, depth, row bytes and dimensions (`height << 16 | width`), its logical address, the
  SCC's base, boot time and GMT bias (printed only: Linux reads the clock chip itself), memory size, CPU id (used
  only when the model is missing) and the ROM's base. The kernel says which version it speaks at `_stext` (a branch,
  `BIV^Z`, then machine and version pairs): Macintosh 2.0.
- **The state.** Supervisor mode, interrupts masked, the MMU off. head.S sets its own stack, the VBR, the caches
  and the 68030's tables (TT1 over the NuBus space $F8000000-$FFFFFFFF, the 4 MiB around the screen at
  $F0000000, the ROM and the I/O block one to one). Linux's `via_init` turns off and sets up both VIAs' interrupts and
  timers and port B's clock chip lines, `macii_init` port B's ADB lines and the shift register, the SCC driver its
  chip. The one thing it takes as the ROM leaves it is **VIA1 port A's data direction**, which on the SE selects the
  screen buffer and the sound buffer (docs/08 item 93): the kernel writes DDRA $2F and port A $08 before the
  68k starts (`$6F` reached the SE's wire under the IIci ROM, the board layer adding PA6, *inference* for the rest).

## 2. `mac.linux=` (`emu68/src/psmac/psmac_linux.c`)

Options: `mac.linux=NAME` (the ELF, `vmlinux`, in the card's root; a name with a `/` is a host file in the testbed,
through semihosting), `mac.linuxargs=...` (Linux's command line, quotes around spaces; default
`root=/dev/sda rw console=tty0`), `mac.linuxinitrd=NAME` (an initramfs, put at the top of memory and named in
`BI_RAMDISK`), `mac.linuxscreen=se|hdmi` and `mac.linuxdepth=1|8|16|32` (section 12), `mac.scclog=on|off` (below), `mac.linuxdisk=NAME|off` (the disk image
Linux gets as its virtio disk, `/dev/vda`: by default the first `scsi.disk=` image; section 10). `mac.mmu=full` is required, and the SE or solo
board: otherwise one `[LINUX]` line says why and the IIci ROM starts as usual.

1. In `psmac_setup_memory`, while core 0 still has the card (before the mailbox and core 3): the file is read into the
   upper half of the Mac's RAM and checked (32-bit, big-endian, `EM_68K`), the initramfs into the top quarter.
2. At the end of `psmac_setup_memory`, once the screens exist: the `PT_LOAD` segments are moved to their addresses
   and their bss cleared, `_end` is taken from the symbol table (the highest segment end for a stripped file), the
   version table is checked, a screen is switched on (below), the bootinfo is written at `_end`, and the reset
   vectors at 0, which the generic start-up reads, become Linux's: SP `_stext`, PC the entry.
3. In `M68K_StartEmu`, as the 68k is released: VIA1 port A as above, and on the SE board the Pi's keyboards and mice
   as ADB devices at once (`psmac_adb_linux`), so that Linux's first scan of the bus finds them beside the SE's own.
   The boot timeline says `68k released: Linux's first instruction ($00002000)`.

**The screen.** No Mac OS driver opens the slot 9 card, so `psmac_display_linux` does what the driver would: the
display block's depth and row bytes, the colour table, `PSMB_DISP_ENABLED`. The SE's screen is one bit, 512 by 342 at
$F9980000 (Linux's MONO01 is the Mac's order: 1 is black); an HDMI screen with an eight-bit mode gets eight bits and
the Linux console's sixteen colours in the table. Linux's `macfb` finds the address inside slot 9's space, calls the
card "Generic NuBus" and writes no palette (the logo's colours are the grey ramp's). On the SE board the board
layer copies the frame to the SE's own screen as for Mac OS (`psmac_se_mark`).

**The serial ports in the log.** What the 68k writes to the SCC's data registers goes into the kernel's log a line at
a time, `[SCC A] ...` and `[SCC B] ...` (`psmac_linux_scc`, on the solo board's SCC model and on the SE board's way to
the real chip). head.S's early console prints to both channels, the serial console to channel A, so the testbed reads
Linux's messages without a screen, and on the SE `aurora68.log` shows what a cable on the modem port would.

**The boot counter** (docs/08 item 106) is not counted for a Linux start: no Finder would put it back to 0, and the
fourth start would have been a recovery start.

## 3. The first runs, on the solo board

The kernel: Linux 6.18.65 (the newest longterm release that day), `mac_defconfig` with every module turned off and
`tools/linux/aurora68.config` over it, cross-built here with Ubuntu's `m68k-linux-gnu-gcc` 13.3: a 7 MB ELF, 6 MB
loaded. Two things about the build were found first:

- **6.18.65 does not build for m68k as released**: `include/vdso/math64.h` uses `OPTIMIZER_HIDE_VAR` without including
  `<linux/compiler.h>`, which other architectures get through their own headers ("implicit declaration of function
  'OPTIMIZER_HIDE_VAR'" in `init/calibrate.c` and `arch/m68k/mac/via.c`). `tools/linux/patches/0001-...` adds the
  include; the build script applies every patch there.
- **Modules off makes every `=m` a `=y`.** The first build (merge of the fragment with `CONFIG_MODULES=n` only) was a
  16 MB kernel with mac_defconfig's test modules built in (`CONFIG_TEST_DHRY` and thirty more). The `=m` lines are
  now turned off before the fragment is merged: 507 options, a 6 MB kernel.

Run by run (`tools/run-solo.sh`, QEMU, `mac.mmu=full`, 64 MiB, the testbed's kernel image; logs in the scratch area):

1. **The kernel ran at the first try** (`mac.linuxargs="console=ttyS0 earlyprintk debug"`, a blank disk): head.S's
   letters `ABCFGHIJK` on both SCC channels, `Linux version 6.18.65-aurora68`, `Saving 178 bytes of bootinfo`,
   `Detected Macintosh model: 11`, the bootinfo's screen and SCC echoed back, `Apple Macintosh IIci`, 58468K of 65536K
   available, the VIA1 clocksource, `macfb: framebuffer at 0xf9980000 ... mode is 640x480x8`, the SCC's two ports as
   ttyS0 and ttyS1, `adb: Mac II ADB Driver`, `scsi host0: Macintosh NCR5380 SCSI`, the disk as sda, and the panic
   that a missing root gives ("VFS: Unable to mount root fs"), about ten seconds after the 68k's release. The screen
   showed the penguin.
2. **User space** from an initramfs (`mac.linuxinitrd=`, a static m68k program of ours as `/init`): `/proc/cpuinfo`
   says `CPU: 68030`, `MMU: 68030`, `FPU: 68882`; the timer interrupt at 100 Hz (934 in 9 s); the ext4 disk mounted
   read-only. One SCSI message on the way: `PDMA fixup: !REQ timeout`, then `switching to slow handshake`.
3. **Root on the virtual SCSI disk** (`root=/dev/sda rw`): mounted, `/sbin/init` started, and then nothing for the
   rest of the run: every sector came through the polled path, a register access per byte, each an abort (3 M
   instructions in 5 s). **The cause** was the 5380 model, not Linux. With `FLAG_DMA_FIXUP` Linux's NCR5380 driver
   moves one byte fewer than asked through the pseudo-DMA window, waits for DRQ, waits for REQ to go *false*, reads
   the last byte from the input data register and leaves DMA mode: on the chip, a REQ in a matching input phase is
   answered with ACK at once in DMA mode, the target drops REQ, and leaving DMA mode drops ACK. The model kept REQ
   up. Now, while Linux is started only (`psmac_scsidev.c`, `dma_latched`), REQ reads 0 in that state and leaving DMA
   mode after the input register was read completes the byte. Only then, because Mac OS and A/UX were never seen to
   look at REQ there, and A/UX's disk on the owner's SE is one of these virtual devices, which cannot be tried
   against here. After the change no `PDMA` line, and the program on the disk ran as init and printed to ttyS0.
4. **A shell and the network card** (`mac.auxnet=on mac.net=...`, `tools/pinet.py ... peer` as the other end, and
   Debian's own `busybox-static` m68k package on the disk). Two faults first:
   - `*** ILLEGAL INSTRUCTION ***` in `setup_frame`, init killed: `4e7b 8802`, `MOVEC A0,CAAR`. The 68030's cache
     address register, which Linux writes with CACR's clear-entry bit around a signal frame (`push_cache`), was not
     in the translator's MOVEC (a 68040 has none). Under PSMAC it is now accepted: the write keeps nothing (the
     clear-entry bit already bumps the code cache's epoch, `check_cacr`), the read gives 0 (`M68k_LINE4.c`).
   - `mac8390 slot.D: Don't know how to access card memory`: the A/UX network card's buffer did not answer. Linux's
     `mac8390` takes the card's base as `slot_addr | slot << 20` ("this is how the Apple driver does it", $FDD00000)
     and the buffer at MinorBaseOS from there, $FDDD0000; the heartbeat's busiest emulated pages showed the probe
     there, while the card answered only at $FD0D0000, where A/UX's `ae6` looks. A real card decodes fewer address
     lines (*inference*: both drivers work on Apple's card); ours now decodes A0-A19 for its buffer and chip, the ROM
     page aside (`psmac_etalk.c`, `etalk_decode`).

   Then: `mac8390 slot.D: Aurora68 Ethernet for A/UX (type apple)`, `32 KB shared memory at 0xfddd0000, 32-bit
   access`; busybox's `udhcpc` got 192.168.68.2 from the peer, IPv6 configured itself from the peer's router
   advertisement, and `ping -c 3 192.168.68.1`: 3 of 3 answered (99, 18, 17 ms). Interrupt 60, "8390 Ethernet", in
   `/proc/interrupts` beside the SCC (4), ADB (10), the VIA timer (14) and the 5380 (19).

## 4. The MAME SE full stack

`tools/aux/runse.sh` with `DECLROM=mac/build/psmac-se.declrom`, `mac.mmu=full mac.ram=64`, the busybox disk as
`scsi.disk=...:0` on the SE's 5380 (a virtual device beside MAME's SCSI bus), 600 s. Linux started at the same
address, `screen: 512x342 at 1 bit, 64 bytes a row, at $f9980000 (the SE's screen)`; `macfb: mode is 512x342x1`;
MAME's own ADB keyboard and mouse found (`Detected ADB keyboard, type ANSI`, `input: ADB mouse`), `scsi 0:0:0:0:
Direct-Access AURORA68 Virtual Disk`, root mounted, init and busybox's shell about a minute after the release (four
heartbeats to init). MAME's screen of the SE shows the penguin and the kernel's messages in the 6x11 font (snapshot
62 of that run). That run was made before the ADB devices were added at the release (section 2): its log shows them
appearing only when Linux's first user process gave the modes separate views (the A/UX hand-over), after Linux's bus
scan.

**The network card on the MAME SE, with the ADB devices at the release** (the final kernel, `tools/aux/run-aux-net.sh`
with `mac.auxnet=on` and `tools/pinet.py` as the peer, 420 s): `[PSMAC:ADB] a virtual ADB keyboard ... Linux is
started`, and Linux found two keyboards and two mice (`input0`-`input3`: MAME's and the Pi's, each given its own
address by Linux's scan); `mac8390 slot.D: Aurora68 Ethernet for A/UX (type apple)`, `udhcpc: lease of 192.168.68.2
obtained from 192.168.68.1`, and 3 of 3 pings answered (334, 23, 68 ms over the bridge).

**Regression** (the final kernel): `make -C mac check` passes, with `diag_test.sh` (7689 checks), `adb_test.sh` (86),
`aux/etalk_test.sh` (44539, the A/UX network card's chip model after the address decoding change) and the 5380
model's host test (solo, se, empty; the Linux-only REQ change is off there, as for Mac OS); System 7.1 on the solo
board without `mac.linux=` reaches the Finder at 21.9 s.

## 5. The build script (`tools/linux/`)

`build-debian-image.sh [OUTPUT]` runs on the Mac with nothing but a Docker-compatible engine: OrbStack's `docker`
(the owner's) or Docker Desktop, Apple Silicon or Intel. It checks that `docker info` answers ("Start OrbStack (or
Docker Desktop) first" otherwise), asks for root's password twice (or takes `ROOT_PASSWORD`), builds the image from
`tools/linux/Dockerfile` (Debian 13 with `gcc-m68k-linux-gnu`, `debootstrap`, `debian-ports-archive-keyring`,
`qemu-user-static`, `e2fsprogs`; the package names were checked in Debian 13's arm64 and amd64 indexes) and runs
`build-in-container.sh` in a privileged container, the password on its standard input:

1. the kernel: the pinned tarball from cdn.kernel.org, checked against its SHA-256, the patches, the configuration as
   in section 3, a check that the options the machine needs are `=y`, `make vmlinux`;
2. qemu-m68k through binfmt_misc with the fix-binary flag (an existing registration without it is replaced);
3. `debootstrap --foreign --arch=m68k --variant=minbase` from `https://deb.debian.org/debian-ports`, `unstable`, with
   sysvinit-core, openssh-server, ifupdown, dhcpcd-base, ca-certificates, nano, iproute2, netbase, procps, less; then
   the second stage in the chroot;
   [after Linux test 2 on the SE: udhcpc instead of dhcpcd-base, and iputils-ping; section 8]
4. `configure-rootfs.sh`: host name, fstab (the root by UUID), getty on tty1 and ttyS0 (the other consoles off),
   eth0 by DHCP, apt's source, root's password as a SHA-512 hash (`openssl passwd -6`, never in clear on disk or in a
   log), `PermitRootLogin yes` unless `AUTHORIZED_KEYS` gave keys;
5. `debian.img`: a sparse file of `IMAGE_SIZE` (2G by default, at most 4095M, the FAT32 limit of the card), ext4 on the
   whole disk made with `mkfs.ext4 -d` from the tree, no loop device.

Its `README.txt` names the files and the `cmdline.txt` line. A Debian machine of OrbStack's (`orb create debian`)
can run the same `build-in-container.sh` as root (the script's header says how); the Docker way is the one meant.

**Two dependency findings while writing it, from Debian Ports' index of the day:** isc-dhcp-client is gone from
unstable (dhcpcd-base is there, and ifupdown uses it); ifupdown, dhcpcd-base and openssh-server depend on
`systemd | systemd-standalone-sysusers | systemd-sysusers`, and debootstrap takes the first alternative: a first stage
run here put systemd in its list, beside systemd-standalone-sysusers, which conflicts with it. The script takes
systemd and its private library out of debootstrap's lists between the two stages (`debootstrap --print-debs` without
those three packages lists no systemd at all).

**What was run here and what was not.** This machine has no Docker engine and no binfmt_misc, so the script was not
run end to end. Run here: `build-in-container.sh` itself, with its folders pointed into the scratch area and Ubuntu's
GCC 13 instead of the container's 14, through step 1 (the tarball's SHA-256 "OK", the configuration checked, a
7,143,084-byte vmlinux with the same configuration as the hand-made one) until step 2 stopped it as it should ("qemu-m68k
is not statically linked": this machine's is dynamic); the host script's checks (no engine: its message; the size rules,
for bash 3.2's sake written without Python); and debootstrap's first stage with the step's options (Debian's debootstrap
1.0.145 and the Ports keyring, unpacked in the scratch area), whose list showed the systemd problem below. The second stage could
not run in a chroot here; section 6 is how it was tried instead.

## 6. Debian's second stage, on the emulated SE itself

Without binfmt_misc on the host, the m68k programs of the second stage can run on the machine they are for: the first
stage's tree (with debian-ports-archive-keyring added and systemd taken out of its lists as the script does) as a 2 GB
ext4 image, booted on the solo board (128 MiB) with `init=` a script that runs `debootstrap --second-stage`, then
`configure-rootfs.sh` with `ROOT=/`. Two tries, both stopped before the end:

- The first (the kernel with a log line at every context switch, below) stopped after about five minutes: no level-1
  interrupt taken any more (`interrupts taken: level 1 0` from one heartbeat on, the VIA's timer flag and enable both
  set), no disk command after 33,758 sectors read, the sampled PC nearly always in `mac_read_clk` (the VIA clocksource)
  called from `ktime_get`, with the interrupt mask at 7. The seqcount Linux's `ktime_get` waits on was even (the saved
  D2 on the stack), so `ktime_get` itself returned; something called it over and over with interrupts masked, and with
  the mask up the VIA clocksource cannot advance past its tick. Who, was not found: the second try, with the same Linux
  and the context-switch line limited, ran 22 minutes without it (to debootstrap's "Installing core packages", 50,670
  sectors read and 44,264 written) and was stopped there on the owner's word: the image is to be built on the Mac,
  where this stage runs under qemu-user far faster. *Not settled:* whether the first stop was the log flood's timing
  or a fault that the second run did not meet.
- **The line at every context switch.** Linux's 68030-only context switch is `PMOVEFD` to CRP followed by
  `PFLUSH #0,#4` (`switch_mm_0230`, `CPU_M68030_ONLY`), and the MMU said "PFLUSH applies deferred CRP change" every
  time: thousands of lines a minute, each through the UART. It is said the first eight times and every 4096th now.
- **Where the time goes** (the second try's counters after 21 minutes): 25.9 million emulated accesses, 11.4 million
  of them writes to the 5380's pseudo-DMA window (one abort each, every long of every sector); 69,091 address-space
  switches at about a millisecond each, nearly all of it revalidating what the process had mapped (770 million pages
  kept by the PFLUSH revalidation, 71.6 s); 10.5 million MOVES; and the code cache's checksums after each switch,
  because Linux's switch also clears the 68030's caches through CACR (`FLUSH_I_AND_D`), which bumps the code cache's
  epoch. The 68k averaged 3 to 5 MIPS. Each is a place to win speed back; none was changed.

## 7. The owner's SE, test 1: Debian to its login prompt, and three faults (28 November 2026)

The owner built `debian.img` on the MacBook with `tools/linux/build-debian-image.sh` under OrbStack (the whole
script, debootstrap's second stage included) and started it on the SE with test 1 and `scsi.disk=debian.img:0`
(the SE has no internal disk), `mac.auxnet=on` and the WiFi, no cable: Debian came up to "Debian GNU/Linux forky/sid
aurora68 tty1" and its login prompt. Three faults, from a photograph and the saved `aurora68.log` (its last 64 KiB,
in which Linux's own boot lines had already scrolled out):

**1. The keyboards.** The SE's own ADB keyboard typed "roottttttttt"; USB and Bluetooth keyboards nothing. The ADB
line at the end: `delivered 12 keys ... dropped 115 ... 0 service requests, 0 autopolls ... never taken 19 ... 75
commands`. Read against Linux's driver (`drivers/macintosh/via-macii.c`): Linux sends Talk register 0 to one device
and leaves the rest to the transceiver's autopoll in the idle state; an autopoll answer is a shift register interrupt
*with the line low*, its first byte the autopolled command, and a line high there is a time-out, after which Linux stays
idle. The IIci ROM looks at neither (it throws the byte away and goes to state 1: `$4080A5FC`), and MAME's transceiver
model, which the multiplexer was written against, keeps the line high and gives a byte of nothing. So every event the
kernel raised for a virtual device was, for Linux, a time-out: it was never taken, the virtual device's keys stayed in
its queue until it overflowed, and for each such event the real transceiver was held idle with its interrupt off until
the event was taken back, two seconds later (19 times in the log). The real keyboard's key-ups waited behind those
holds, and Linux repeated the keys (it repeats a key held 250 ms). Changed in `psmac_adb.c`:
- an event of ours in the idle state has the line low and the autopolled command in the shift register, as the
  transceiver Linux was written against gives it (and as the owner's real keyboard's own events evidently came:
  Linux took them);
- a device the host has talked to is announced after a tenth of a second of the host's silence, not half a second;
- on the real SE (the GPIO transport, not MAME's model, which holds the line low for a whole time-out) a real
  device's service request at the second byte of a virtual answer is passed on, so the host goes round to it.

A host model of Linux's driver was added to `tools/adb_test.c` (the interrupt handler's three states, the bus scan
with "move if no collision", the poll that only follows service requests), with a transceiver whose idle event is
low with the command first. With the old `psmac_adb.c` it shows the owner's fault: the four keys of "root" typed on the
virtual keyboard never arrive, and 6 of 12 key transitions of a real keyboard beside a moving virtual mouse are lost.
With the new one: all four keys down and up, every release within 200 ms of its press, no event left untaken, all
twelve real transitions (97 checks, 0 failed; the ROM's and A/UX's scenes unchanged).

In the MAME SE the same could not be shown: there Linux types nothing from MAME's own keyboard either (its model's idle
events are time-outs to Linux), its line low for whole time-outs makes Linux go round the four devices about twenty
times a second (6,566 commands in a run, where the owner's SE made 75 in a whole session), and between those commands
no event of the kernel's is raised. A test option was added for such runs, `mac.inputtype=SECONDS,WORD` (WORD and
Return typed on the Pi's keyboard through the USB report path).

**2. The network.** Under A/UX the card's address cell holds the WiFi chip's address by the time A/UX reads it,
minutes after power-on. Linux's `mac8390` reads it once, at its probe, seconds after the start, before the WiFi's
firmware has given its address: the cell held the wired port's (eth=on, no cable), Linux sent with it, and an access
point lets through only the station's own address. Now, as the 68k is released into Linux, the kernel does A/UX's
hand-over at once (the network board's units left to the A/UX card, slot 9's input ring off; `psmac_card_handoff`),
and when a WiFi is to be joined (`wifi.ssid=`, or `mac.wifisim=` in the testbed) waits up to 20 s for its address,
unless the wired port has its link, and puts it into the cell before Linux starts (`psmac_etalk_settle`; the log says
`[LINUX] network card: address ..., the network board's WiFi (N ms)`). In the testbed, the solo board with the simulated
radio (`mac.wifisim=`, `mac.wifinet=` and `tools/pinet.py` as the far end), `remote=on remote.wifi=shared`: `mac8390
slot.D: MAC 02:50:53:57:49:46` (the radio's), `the driver started the chip ... frames through the WiFi`, `udhcpc: lease
of 192.168.68.2`, 3 of 3 pings answered, 17 frames sent and 11 received through the card. Whether the owner's access
point gives Linux an address beside the kernel's own in the shared mode is for the SE to show. The A/UX hand-over's
later call, at Linux's first user process, resets the card's chip once more, before any interface is up; and the
display's part of it (A/UX's screen modes) is skipped under Linux.

**3. Linux's console on the card.** Everything Linux sends to the SCC's channel A (the serial console) is kept in the
kernel, the first 64 KiB for good and the last 64 KiB in a ring, and written to `linuxcon.log` in the card's root by the
card's writer whenever it has grown, at most every ten seconds (with a line saying how much was left out between the
two parts if it ever is). Tried with an SD card image in the testbed (`CARD=`): `[CARD] linuxcon.log created`, then
the whole console from head.S's `ABCFGHIJK` to busybox's prompt (8,109 bytes).

## 8. The owner's SE, test 2: the SE's keyboard types, the card works; DHCP and the Pi's keyboard did not (28 November 2026)

With test 2 (the owner's own `vmlinux` and `debian.img`) the SE's own ADB keyboard typed properly and root logged in,
and the card carried frames (`mac8390 slot.D: ... MAC` the WiFi's address; `[AUXNET] 9 sent (0 lost), 180 received`).
Two faults were left.

**DHCP: "Bad system call".** `dhcpcd-10.5.2 starting`, `Bad system call`, `ifup: failed to bring up eth0`: dhcpcd's
privilege separation installs a seccomp filter, and on m68k a system call it lets through on other architectures is
not on its list, so the kernel kills it with SIGSYS. The image now has udhcpc (Debian's package of busybox's client,
`/usr/sbin/udhcpc` and `/etc/udhcpc/default.script`, which writes `/etc/resolv.conf`) instead of dhcpcd-base; ifupdown's
`inet dhcp` runs it (`udhcpc -n -p /run/udhcpc.eth0.pid -i eth0`, read from the m68k ifupdown binary of the day), and the
same busybox client got its lease in every testbed run above. `iputils-ping` is added. `CONFIG_SECCOMP` stays in the
kernel: with dhcpcd gone nothing in the image is known to trip over it, and taking it away would make every program that
asks for a filter take its error path instead, which is not better tested. The owner rebuilds `debian.img`; the build's
cache volume keeps only downloads, so the new package list is used as it is (debootstrap fetches what it lacks).

**The Pi's keyboard only with the SE's keyboard.** USB keys appeared in a burst when a key of the SE's own keyboard
was pressed (`12 service requests, 41 autopolls ... 391 events of their own ... 128 commands`). The cause, as the host
model shows it: Linux's driver meets a time-out of the transceiver's autopoll in the idle state (an interrupt with the
line high), reads the shift register and stays idle. The multiplexer took that read for the start of a real byte's
transfer (`real_busy`) and raised no event of its own until the 68k's next command, which only the real keyboard's next
key brought. Now a real byte read in the idle state counts as over once the 68k has stayed idle for 20 ms (a byte still
waiting is caught by the look at the real chip's flag that precedes every event). The host model's transceiver can
show those time-outs now; with them and the old file, "root" typed on the Pi's keyboard after the real keyboard's last
key never arrives (`busy 1`), with the new one all eight transitions do (105 checks, 0 failed). In the MAME SE, whose
transceiver model shows such time-outs too, the Pi's keyboard now types under Linux: the word "virtual" and Return from
`mac.inputtype=` all reached the shell (16 keys delivered, 15 autopolls, 1 service request), where test 2's kernel had
delivered none. MAME's own keyboard is still no measure there: its model drops a report when a command comes first, and
Linux's twenty commands a second there lost the release of its "a" (repeated by Linux) and its "b" and "c".
Linux's address resolution, from that run's trace: the real keyboard and mouse were moved to 15 and 14 by "move if no
collision", the virtual ones (collided) stayed at 2 and 3 and answer there (`talk 2f ... the virtual device answers
62 02`), as the owner's log has them.

**Linux 7.3.6.** The owner asked for the newest stable release while the image is rebuilt anyway: 7.3.6 (kernel.org,
23 November 2026), pinned by its SHA-256 (`8183d475...`), with `KERNEL_VERSION=6.18.65` one setting away (both pinned in
`build-in-container.sh`). 7.3.6 still has the `vdso/math64.h` fault (the same error without the patch), so the patch
stays; the script now applies a patch only where it fits and says so where it is already in the tree. The configuration
carried forward with `olddefconfig` keeps every option the script checks; the differences are new defaults (IPv6 tunnel
and FOU options, `IO_URING_BPF`) and the CLUT224 logo gone from the list. Built here with the script's step 1 (7,452,360
bytes; 7.3.6's text is 4.5 MB against 4.3 MB): on the solo board with the simulated WiFi it boots to busybox from the
virtual disk, `mac8390` with the WiFi's address, `udhcpc: lease of 192.168.68.2`, 3 of 3 pings; on the MAME SE the same
over the wired path, and the typing above.

## 9. The owner's SE, test 3: Linux 7.3.6 and the network by itself (28 November 2026)

With test 3's `kernel8.img`, its `vmlinux` (7.3.6) and a `debian.img` rebuilt by the owner with the script (udhcpc
in place of dhcpcd), the SE started Linux 7.3.6 (`uname -a`: `7.3.6-aurora68`) and brought the network up with no
help: at the login eth0 already had its address from the owner's router (udhcpc's lease, `valid_lft forever` as
busybox's client sets it), and IPv6 had configured itself from the router's advertisements. Checked over SSH from the
owner's Mac: pings to the router (about 5 ms), to an IPv6-only host (about 21 ms) and to `deb.debian.org` over IPv6
(about 9 ms), no losses; DNS through udhcpc's `/etc/resolv.conf`; `apt update` over HTTPS from debian-ports.

`/proc/cpuinfo` reads `CPU: 68030`, `FPU: 68882`, `BogoMips: 449.74`, `Clocking: 1798.9MHz`. The last two are not
the Pi's speed: Linux counts turns of its delay loop at boot and for a 68030 multiplies them by 8 to give a clock, and
Emu68 turns that loop into a few ARM instructions (a real 25 MHz 68030 counts about 6 BogoMips). They set only how
long `udelay()` spins, which stays correct because it spins in the same loop.

Not yet reported: the Pi's USB and Bluetooth keyboards at the console without the SE's keyboard (section 8's change).

## 10. The virtio disk: Linux's disk without the 5380 (`emu68/src/psmac/psmac_vblk.c`, 28 November 2026)

**The baseline.** On the owner's SE with test 3 (Linux 7.3.6, root on `/dev/sda`, the image through the 5380):
`dd if=/dev/sda of=/dev/null bs=64k count=256 iflag=direct` read 16 MiB in 9.93 s (1.7 MB/s); `dd if=/dev/zero
of=/root/ddtest bs=64k count=256 conv=fsync` wrote 16 MiB in 17.6 s (952 kB/s). The same day the Pi's USB keyboard
typed at the console with no key of the SE's pressed (section 8's change, confirmed; the Bluetooth keyboard not yet
reported). Section 6 had shown where a SCSI disk's time goes: every long of every sector is a write or read of the
pseudo-DMA window, one abort of the 68k's each, 128 for a sector.

**The device.** Linux has a disk driver that needs no chip: `virtio_blk` over `virtio_mmio`, whose device the command
line can name (`virtio_mmio.device=SIZE@BASE:IRQ`, `CONFIG_VIRTIO_MMIO_CMDLINE_DEVICES`; upstream code, no patch).
The driver puts a request's buffers in a ring in its own memory and writes one register; `psmac_vblk.c` then copies
the whole request between the image and the 68k's memory through the SCSI disk's own path (`psmac_scsidev_disk_rw`:
the card's cache, an image in memory, or a host file in the testbed) and raises the slot's interrupt. A 128 KiB request
costs a handful of traps instead of 32,768.
- Registers at $FB000000, 512 bytes, the virtio-mmio layout of virtio 1.x (version 2). Linux's `readl` and `writel`
  are little-endian on m68k (`in_le32`, `out_le32`): a register's bytes lie in address order, lowest first, which the
  file builds per byte, so byte, word and long reads of the configuration space all come out right.
- One queue of 256 entries, the split ring, little-endian (`VIRTIO_F_VERSION_1`); `SEG_MAX` 126 and `INDIRECT_DESC`
  so that a request of up to 504 KiB takes one ring entry; `RO` for an image that may not be written. Requests IN,
  OUT, FLUSH (nothing to do: the card's cache writes back on its own, as after the SCSI disk's SYNCHRONIZE CACHE) and
  GET_ID; anything else UNSUPP. The work is done at the write of QueueNotify, on the 68k's core: one 68k, waiting.
- The interrupt: slot $B's bit in the RBV's slot registers (`own_slot_irq`, beside the A/UX network card's and the HDMI
  card's), Linux's `IRQ_NUBUS_B`, 58. Slot $B is free on every board Linux starts on (9 the Pi's card, $A HDMI, $C the
  video card, $D the network or PC card, $E the Apple II card) and a IIci has no such slot; Linux's NuBus scan reads
  the slot's top bytes, which stay as they were: no card.
- Only with `mac.linux=`. The image is `mac.linuxdisk=NAME`, by default the first `scsi.disk=` image; `mac.linuxdisk=off`
  leaves the SCSI disk as before. While the device is offered (`psmac_linux.c`, `linux_disk_args`) its
  `virtio_mmio.device=512@0xfb000000:58` goes on Linux's command line, `root=/dev/sdX` becomes `root=/dev/vda` (any
  letter: the virtio disk is the only one), and the image is not answered as a SCSI target (`psmac_scsidev_hide`): one
  ext4 file system behind two writable disks would be one mount or fsck away from harm. The owner's `cmdline.txt` of
  test 3 works unchanged. The image's fstab names the root by UUID, so it does not care either.
- The kernel: `CONFIG_VIRTIO_MMIO`, `CONFIG_VIRTIO_MMIO_CMDLINE_DEVICES` and `CONFIG_VIRTIO_BLK` in
  `tools/linux/aurora68.config` (and in the build script's checks); the SCSI driver stays for `mac.linuxdisk=off`.
  40 KB more kernel.

**A fault of the MMU's on the way.** The first run said `virtio-mmio: Wrong magic value 0xffffffff!`. The register
read had never reached the board layer: `ioremap()` gave Linux $D00C0000, mapped to $FB000000 by an early-termination
descriptor, and the walk said so (`valid pa fb000000`), but the abort handler's logical-to-physical step
(`psmac_mmu_l2p`) returned the logical address because `translate_on` was 0. `views_update` leaves it there while it
refuses a configuration, and Linux's kernel runs until its first process with TC enabled, SRE and the SRP, and CRP
still 0, which it refuses as "not a valid configuration" (two lines in every Linux log). Every emulated access through
the tables went to the logical address in that window; everything Linux had touched so far was mapped one to one (its
I/O through TT1 and `mmu_map_eq`), so nothing showed. With `mac.mmu=full` the step now follows the 68030's TC (enabled:
the walk, through the soft TLB; off: the identity). Under A/UX, whose configuration is accepted, nothing changes.

**In the testbed** (solo board, QEMU, 64 MiB, the busybox disk of section 3 as `scsi.disk=...:1` with a blank disk at
ID 0, `mac.linuxargs="root=/dev/sdb ..."` as the owner's would be): `root=/dev/sdb becomes root=/dev/vda`,
`virtio_blk virtio0: [vda] 131072 512-byte logical blocks`, ext4 mounted from vda, `/proc/interrupts` 163 on 58
(virtio0) and none on 19 (the 5380). Reads of the block device with the page cache dropped and a 16 MiB write with
fsync (busybox's `dd` has no `iflag=direct`; times from `/proc/uptime`):

| 16 MiB, QEMU guest seconds | virtio `/dev/vda` | SCSI `/dev/sdb` (`mac.linuxdisk=off`) |
|---|---|---|
| read, first try | 5.84 s | 52.00 s |
| read, second try | 5.82 s | 51.81 s |
| write, `conv=fsync` | 12.97 s | 64.43 s |

QEMU's times are the 68k's own work more than the disk's (the JIT at 4 to 5 MIPS under TCG copies every byte from the
page cache to `dd`), so they say less about the Pi than the ratio does: about 9 times for reads and 5 for writes here.
One thing the trace (`mac.vblktrace=N`, the first N requests in the log) showed: the buffered read of the block device
moved 55 MB from the image for 16 MiB asked, in requests that grew to 3 MB; the SCSI disk read what was asked. The
cause (`block/blk-settings.c`, `blk_apply_bdi_limits`): `virtio_blk` marks its disk rotational, and a rotational disk
with no optimal I/O size gets its largest request as that size (4 MiB, `BLK_DEF_MAX_SECTORS_CAP`, as the device set no
limit) and twice it as readahead: `read_ahead_kb` 8192. The device now offers `VIRTIO_BLK_F_TOPOLOGY` with an
`opt_io_size` of 128 KiB (and `min_io_size` 4 KiB), which makes the window 256 KiB; requests stay as large as Linux
makes them, which costs nothing here. Measured again with a reader of our own for `O_DIRECT` (busybox's `dd` has no
`iflag=direct`) and the device's sector count from `/sys/block/vda/stat`:

| 16 MiB from `/dev/vda`, QEMU | before (`read_ahead_kb` 8192) | after (256, `optimal_io_size` 131072) |
|---|---|---|
| buffered, caches dropped | 5.87 s, 64,528 sectors from the device | 5.46 s, 33,552 sectors |
| `O_DIRECT`, 64 KiB reads | 1.26 s (13.4 MB/s), 33,800 sectors | 1.09 s (15.4 MB/s), 33,800 sectors |

(the 55 MB above came from the heartbeat's counters, taken a few seconds apart around the `dd`; here the kernel's own
count around each read. 33,800 for 32,768 asked includes the script's own reads.) Afterwards on the host `e2fsck -fn` found the
file system clean and a 2,000-line file written under Linux had the same MD5 sum on both sides. The native SCSI tests
(`tools/scsidev_test.c`) check the new image calls (find, read, write, refusal past the end) and that a hidden image's
ID goes unanswered (370 checks on the SE run). Mac OS on the solo board, without `mac.linux=`: the Finder at 25.1 s as before, no `[VBLK]` line.

**A/UX after the MMU change** (the MAME SE full stack, `runse.sh 960 ... mac.mmu=full`, a fresh copy of the A/UX disk,
the same run as the divide-by-zero check of docs/23 section 24): A/UX's Finder, the Mac environment's `Finder is
running` at 122.7 s (130.8 s before), the last screen the same as before the change, and the fault counters alike: 4,751
bus errors delivered against 4,751, no double bus fault, no configuration refused.

**The image's locale.** Over SSH from the owner's Mac, perl (apt's scripts) warned "Setting locale failed" at every
package: macOS's ssh sends the client's `LANG` (an `en_AU.UTF-8` one), which Debian's sshd accepts (`AcceptEnv LANG
LC_*`) and the image does not have. `configure-rootfs.sh` now sets `/etc/default/locale` to `LANG=C.UTF-8` (built into
libc: no locales package, no `locale-gen` on a 68030) and comments the `AcceptEnv` line out. On an existing image the
same by hand: `echo LANG=C.UTF-8 > /etc/default/locale`, `#` before `AcceptEnv` in `/etc/ssh/sshd_config`,
`/etc/init.d/ssh restart`.

**On the owner's SE, test 4** (29 November 2026; `kernel8.img` of 4e24d89, before the read-ahead change, which
does not touch `O_DIRECT` reads), the same two commands as the baseline:

| 16 MiB | test 3, `/dev/sda` through the 5380 | test 4, `/dev/vda` |
|---|---|---|
| `dd if=/dev/sdX of=/dev/null bs=64k count=256 iflag=direct` | 9.93 s, 1.7 MB/s | 1.73 s, 9.7 MB/s |
| `dd if=/dev/zero of=/root/ddtest bs=64k count=256 conv=fsync` | 17.6 s, 952 kB/s | 7.11 s, 2.4 MB/s |

Writes gain less because they never waited for the card: the image's changes go to the card's cache and are written
back by the service core after a second of quiet (or five seconds after the first change, `psmac_card.c`), so what
the write test measures now is mostly Linux's own work on the emulated 68030 (ext4's journal and allocation, the
copies). The same holds for `fsync`: it returns before the card has the data, so after heavy writing the SE wants
some seconds after `poweroff` before it is switched off, as under Mac OS.

## 11. The freeze on the owner's SE, and what the log keeps now (29 November 2026)

**What happened.** Test 4b's `kernel8.img` with test 4's `vmlinux`: after the buffered `dd` and an SSH session the SE
was left at a shell, nobody at it, and found frozen: nothing on its screen, no oops, the SSH session closed by the
remote end and pings unanswered. `linuxcon.log` ends at the login prompt, so Linux printed nothing (an oops reaches
the file: the card's writer runs as long as the service core does). `aurora68.log`, saved every 30 s, held nine
identical heartbeats and nothing older: the 68k ran no instruction and translated no block in 5 s; a level-2
interrupt waited (the RBV's IFR $77 with IER $0A and SIER $14: a slot interrupt) and none was taken; no bus cycle
since the last (a read of VIA1's IFR); the MMU's counters stood still; the service core, Bluetooth and the card's
writer ran on. The registers in those lines are the context's last saved copy (the translated code keeps them in ARM
registers), so their PC ($00643E60, inside a kernel stack page) and SR ($0000) say little.

**What it was not.** A 68k in STOP that nobody woke: core 0's timer event stream (docs/23 section 20) makes the
translated WFE look at the interrupt word at least every 0.85 ms, and that word was not zero. Core 0 was elsewhere:
halted by a double bus fault (`psmac_mmu_halt`), stopped in Emu68's handler for an exception it cannot handle (a
register dump, then WFE for ever), or looping in a handler. The first two say so once; with a heartbeat of about 7 KB
every 5 s the 64 KiB ring keeps under a minute, so the line had long gone when the file was saved.

**What the log keeps now** (test 5's `kernel8.img`):

- *A second ring without the heartbeat* (`psmac_bus.c`, `ev_ring`): every line but the heartbeat's reports, from the
  start of the run or its last 64 KiB. `aurora68.log` is now that ring (its last 60 KiB) followed by the old ring's
  last 56 KiB with the latest heartbeats; the two parts are headed `=== everything but the heartbeat's reports ...` and
  `=== the log's last 56 KiB ...`.
- *What stopped core 0, for good* (`psmac_fatal`, `struct psmac_core0` in `psmac.h`): the double bus fault's lines,
  the halt itself and the exception Emu68 does not handle (`SYSHandler`) keep their text, and every heartbeat after
  repeats it (`*** STOPPED N s ago, the 68k runs no more: ...`); `aurora68.log` starts with `=== core 0 STOPPED: ...`.
- *Where core 0 is* when the 68k ran nothing for 5 s: in the data abort handler (an emulated access: the fault address
  and the ARM PC) or in the translator (the 68k PC), and for how long; or `in none of the places marked` (translated
  code, or a loop of its own). Two stores at the entry and one at the exit, no call.
- *A 68k running with its mask at 7* that took no interrupt in 5 s while a level waits: the PC trail (1024 samples),
  once a run of such beats (`the 68k runs with its interrupt mask at 7 ...`).
- `mac.fataltest=N` (testbed): a made-up record at the Nth heartbeat, to see the report. Tried with an SD card image
  (`CARD=`, `mac.logsave=10`): the STOPPED line at each heartbeat after the 12th, and `aurora68.log` (104 KB) with the
  record at its top, 595 lines of the run from the kernel's first line without one heartbeat line, then the tail.

**An idle stall in the testbed, not the owner's.** The solo board under QEMU with test 4's `vmlinux`, the virtio disk,
the simulated WiFi in the shared mode and `tools/pinet.py` sending mDNS queries, ARP requests and pings, Linux left
idle at a busybox shell (a line a minute, or `usleep`/`sleep` in a loop): in two runs of five (at 250 s and at 105 s
of uptime; none in runs of 38 and 30 minutes) the 68k went on running, 6 to 8 MIPS, with SR $2700 and no interrupt
taken from then on. The PC trail: `__hrtimer_run_queues` running the fair server's deadline timer again and again
(`dl_task_timer`, with `dl_server_timer` inlined: `update_rq_clock`, `update_curr_idle`, `hrtimer_forward`,
`enqueue_hrtimer`, `rb_erase`, and `ktime_get` reading VIA1's timer through `mac_read_clk`), in the timer tick with
interrupts off. The loop leaves only when the timer's expiry passes the `basenow` the tick read at its start; with
interrupts off VIA1's clocksource cannot pass its tick (its count of whole periods, `clk_total`, moves only in the
timer interrupt), so a timer forwarded from a `now` that has fallen back, or not moved, stays at or below `basenow`.
Linux's debug lines for the values (a patch of `__hrtimer_run_queues` and `dl_server_timer` that printed them after
3,000 turns in one tick) did not come in two runs of 30 minutes with it, so the exact values are not known. The same
JIT checked with a 64-bit arithmetic test (comparisons, subtraction, shifts, division of ktime-like and random
values: 200,000 rounds, checksums equal to the same binary under `qemu-m68k`) shows no fault there. This stall keeps
the 68k running, with bus cycles to the VIA on the SE; the owner's showed none, so it is another fault, or a later
state of one. Fair-server runtime 0 (`/sys/kernel/debug/sched/fair_server/cpu0/runtime`) would take that timer
away; not tried.

## 12. HDMI as Linux's screen (29 November 2026)

`mac.linuxscreen=hdmi` had been in `psmac_linux.c` since the first day and never tried on the SE board. Three things
were missing.

- *The second screen.* The owner's `cmdline.txt` has `mac.console=hdmi`, which is `mac.hdmi=log`: one screen, the log
  on HDMI, slot $A empty, so Linux would have fallen back to the SE's screen. With `mac.linux=` and
  `mac.linuxscreen=hdmi` the kernel now takes the second screen whatever `mac.hdmi=` or `mac.console=` say (one line,
  `HDMI becomes Linux's screen (mac.hdmi=log set aside)`), and the log stays on HDMI until Linux's screen replaces it.
- *Colour.* Linux's `macfb` names a NuBus video card's palette routine by its board's `dr_hw` (Apple's Macintosh
  Display Card, Toby, Jet); for anything else it says "Generic NuBus" and has none, so at eight bits only the console's
  sixteen colours, which `psmac_display_linux` puts in the table before Linux starts, were right, and the logo came out
  grey. At 16 and 32 bits `macfb` draws true colour (its 16-bit layout, 1:5:5:5 with red at bit 10, is the Mac's own)
  and needs no palette. Linux now gets 16 bits on a colour screen; `mac.linuxdepth=8|16|32` chooses another depth the
  screen has (a depth it lacks falls back to 16, 8, 32, 1 in that order). No kernel patch.
- *Size.* The HDMI screen is the size of the monitor's mode, 2560 x 1440 on the owner's Dell: 320 x 90 letters of the
  8 x 16 font, too small to read, and 7.4 MB of frame for Linux to redraw. With Linux on HDMI and no `mac.screen=`, a
  mode 1920 or more wide now gives Linux a screen half its size (1280 x 720 there, 160 x 45 letters), which the firmware
  scales back up to the monitor, as it does `mac.hdmi=mirror`'s 512 x 342; `mac.screen=WxH` keeps any other size.

**Measured** (an init of ours on the busybox disk: 200 lines of 88 characters echoed to `tty1`, then the same 200
lines to `/dev/null`; times from `/proc/uptime`; QEMU is far slower than a Pi, so compare the rows, not the numbers):

| Solo board, QEMU's VideoCore at 2560 x 1440 | 200 lines to `tty1` | to `/dev/null` |
|---|---|---|
| 1280 x 720, 8 bits (`mac.linuxdepth=8`) | 4.69 s | 1.09 s |
| 1280 x 720, 16 bits (the new default) | 5.39 s, 5.26 s | 1.12 s, 1.14 s |
| 2560 x 1440, 16 bits (`mac.screen=2560x1440`) | 9.32 s | 1.11 s |

On the solo board the frame is at $90000000, outside slot 9's standard space, so `macfb` takes it for the IIci's own
video ("RBV frame buffer device"); on the SE board it is in slot $A's space and `macfb` says "Generic NuBus".

**The MAME SE full stack** (`tools/aux/runse.sh` with `psmac-se.declrom`, the same disk as the virtio disk, QEMU's
VideoCore at 2560 x 1440, `mac.console=hdmi mac.linuxscreen=hdmi`): `screen: 1280x720 for Linux, half the firmware's
HDMI mode`, `two screens: the SE's 512x342 ... HDMI 1280x720`, `[LINUX] screen: 1280x720 at 16 bits, 2560 bytes a
row, at $fa000000 (the HDMI screen)`, `macfb: mode is 1280x720x16`, `fb0: Generic NuBus frame buffer device`; the
VideoCore's picture showed the eight colours, their bold forms and backgrounds as the VGA palette has them, and the
Tux logo in its colours on the solo board's run. 200 lines took 11.9 s there (2.1 s to `/dev/null`).

Without `mac.linux=` nothing changes (both new paths ask for it): System 7.1 on the solo board reached the Finder at
28.8 s with this kernel.

## 13. The second freeze: a block's call frame lost after its C helper (29 November 2026)

**What happened.** Test 6's `kernel8.img` (test 4's `vmlinux`, Linux on HDMI): the owner used the Bluetooth keyboard,
then the SE's own ADB keyboard, and the SE froze. Test 5's log caught it this time: `aurora68.log` started with
`=== core 0 STOPPED: [JIT:SYS] Exception with vector 0200 ... ELR=0xffffff80002b4648 ... ESR=0x96000044,
FAR=0xefc3e4d88001d278`, and `Unhandled page fault: opcode 781f8fbe` with Emu68's register dump. The ARM instruction
is `strh w30, [x29, #-8]!` in `M68K_Exception` (`M68k_ExceptionEntry.c`): the first word of an exception's frame
pushed onto A7, and A7 (x29) held `0xefc3e4d8_8001d280`, a 32-bit value with another 32-bit value in its upper half.

**What the registers say.** The kernel was rebuilt from 9e3531f in a separate worktree; the code around the fault
is byte for byte the owner's. x19 to x29 (the 68k's D0-D7 and A5-A7) all held two 32-bit fields of `struct M68KState`
each: x20 = D0:D1, x21 = D2:D3 ... x27 = A6:A7, x28 = MSP:ISP, x29 = USP:PC; x18 (the PC) and x19 the two words in
front of it; x5 to x17 words of the JIT loop's, `MainLoop`'s and `M68K_StartEmu`'s frames (`MainLoop`'s return
address into `M68K_StartEmu`, `M68K_StartEmu`'s own, the context pointer). That is the reload a block makes after its
call into C (`ldp x2, x3, [sp, #16]` ... `ldp x28, x29, [sp, #224]`, `ldr x30, [sp, #240]`, `ldp x0, x1, [sp], #256`)
run with sp at `JITLoopWithCRC32`'s own level, 0x7fd80, instead of 256 bytes below it: `__m68k` is a local of
`M68K_StartEmu` just above the loops' frames, so the slots the reload reads lie on it. What followed fits the exact
FPU's call (`EMIT_FPU_exact`): its exception path passed the reloaded `sr` and `ret` registers (0x7fe20, 0x7fe84,
the context pointer and a pointer beside it) to `M68K_Exception` as the SR and the format word; with the S bit set
in that "SR" there was no stack switch, and the frame went to the reloaded A7. The first freeze (section 11) shows the
same thing earlier on: its saved context held `MainLoop`'s frame (the return address into `M68K_StartEmu` at D4:D5,
the context pointer at A2:A3), so frames had been built on `__m68k`.

So the part of a block after its C call ran without the part before it, at the JIT loop's level. How it was reached
is not known yet. Read and ruled out: the loops (`JITLoop`, `JITLoopWithCRC32`) call only a unit's
`mt_ARMEntryPoint`, which only the translator and `SYSValidateUnit` (the soft flush's tag, not used here) set; a block's
`ret` follows the reload of x30; every 256-byte call sequence (`EMIT_FPU_exact`, `EMIT_PMMU_full`, `EMIT_MOVES_full`,
the fetch fault, `check_cacr`, `psmac_emit_mmu_call`) pushes before it calls; the bus error's return into the loop
(`psmac_mmu_fault`) requires x30 to follow the loop's `blr x12`; the exact FPU's guard (`__builtin_setjmp` in
`psmac_fpu_exec`, `psmac_helper_fault_landing`) restores psmac_fpu_exec's own stack pointer and returns through its
normal epilogue; the exception vectors save and restore what they push. The testbed has not shown it: Linux on the
solo board under QEMU with the virtio disk, the simulated WiFi and two workloads (disk, `ls -R`, pings and forks for
28 rounds; FPU-heavy `awk` in parallel with forks for 22 rounds and then 2 more runs) gave no stack difference.

**What test 8 does about it.**

- *The frame is marked and checked* (`psmac_emit_frame_mark`, `psmac_emit_frame_check` in `psmac_mmufault.c`, used by
  `EMIT_FPU_exact`, `EMIT_PMMU_full`, `EMIT_MOVES_full` and the fetch fault): the block writes a mark into the frame's
  unused last slot (sp + 248) before the call and compares it right after the call, before anything is loaded back.
  A missing mark is a `BRK #0x6868`. `psmac_frame_lost` (from `SYSHandler`) logs it with the unit (its 68k address, its
  entry, its code) and how the code was reached: through the loop's `blr x12` (then the unit's entry led into the
  middle of its code) or the helper's return (then the helper came back with the stack 256 bytes up). If the stack
  pointer is the loop's and x30 the loop's return address, nothing of the 68k's state has been touched yet: the unit is
  orphaned (its 68k address set to $FFFFFFFF, so the address is translated afresh) and the loop resumes as if the block
  had ended at its start. Anything else is a `psmac_fatal` record and core 0 stops, before the registers come from the
  wrong place. Six instructions per FPU, PMMU or MOVES instruction, beside a call into C.
- *The loop checks the entry it calls* (`JITLoopWithCRC32`, `psmac_bad_entry`): a unit whose `mt_ARMEntryPoint` is not
  the start of its code is said, counted and put right before it runs.
- *Core 0's stack pointer is watched* (`struct psmac_spwatch` in `psmac.h`): set at each entry of the JIT loops,
  compared after every block and in the abort paths that send the CPU back into the loop (a bus error delivered from a
  block, a unit validated again); a difference is said at once (the first eight) and summed up in every heartbeat.
- The heartbeat says `blocks' call frames missing after a C helper: N (M recovered); units with a wrong entry: K`
  whenever one of them is not zero.
- `mac.frametest=N` (testbed, `psmac_fpu.c`): at the Nth call of the exact FPU the return address into the block is
  kept and the loop enters that block there once, without its frame. On the solo board with the FPU workload:
  `a block's call frame is missing after its C helper (#1) ... reached through the JIT loop's blr x12 ... unit ... for
  68k 0000a4f4`, recovered; Linux went on through 6 more rounds of the workload with no other line.

Checked: System 7.1 on the solo board reaches the Finder (29.6 s); Linux with the workloads above shows no mark
missing and no stack difference (9 rounds of the FPU workload with the final kernel); A/UX and the MAME SE were not
run with these changes. That last run met Linux's own `WARNING: kernel/time/hrtimer.c:1098 at hrtimer_forward` from
`dl_task_timer` in the timer tick (an enqueued timer forwarded), the fair server's timer again (section 11's idle
stall); Linux went on.

**Later (6 December 2026).** MacQuake68k on 0.21 showed the same picture (the 68k's registers reloaded from the JIT
loop's frame), and its cause was found: a conditional exit's TBZ/TBNZ out of reach in a very long block, landing
inside a C call's save and restore sequence (docs/08 item 183). That explains "how the code after the call was
reached" here too, though it is not proven for this freeze. The mark and check and the loop's checks are now the
call frame's guard (`mac.framecheck=on|off`), on by default with `mac.linux` and `mac.mmu=full`, off for Mac OS
(docs/08 item 184).

## 14. Open

- The second stage's speed: the disk's is section 10's virtio disk now; the address-space switches (about a
  millisecond each, section 6) remain. The stop of section 6's first try.
- `[PSMAC:MMU] fault at ... not delivered as a bus error: not translated code` lines while user programs run: the code
  cache's checksum (`CalcCRC32`, after Linux's cache clears bump the epoch) reading a block's page that Linux has
  since unmapped. The block then fails its check and is dropped, which is what should happen; the lines are noise,
  but a check that reads through the walk instead of faulting would be cheaper.
- `mac8390 slot.9: MAC address resource not found`, twice: slot 9's card has two network sResources for Mac OS's
  `.ENET` drivers (the wired port's, drHw 'PS', and the WiFi's, 'PT'), both `catNetwork, typeEtherNet, drSwApple`,
  which `mac8390_ident` takes for Apple 8390 cards. For those the driver reads the MAC address resource ($80) first,
  finds none, and gives the function up before touching the card (`mac8390_rsrc_init` returns false), so slot 9 gets no
  interface and eth0 is slot $D's card (section 3, run 4: `ip link` lists lo and eth0 only). Harmless; changing slot
  9's sResource types would touch what Mac OS's drivers and programs look for, so it was left.
- Linux's palette writes go nowhere ("Generic NuBus" has no palette routine): at eight bits (`mac.linuxdepth=8`) the
  logo is grey and programs that set colours get none; the default is 16 bits now (section 12). HDMI on the owner's
  SE is not tried yet, nor the firmware's scaling of the half-size screen on the Dell.
- Both screens at once (the SE's and HDMI): Linux's `macfb` drives one; a second needs another frame buffer driver.
- Restart: Linux's `reboot` jumps into the IIci ROM, which starts Mac OS; `mac.linux=` takes effect at the next start
  of the Pi.
- On the real SE: Debian to its login prompt (section 7), the SE's keyboard (section 8), Linux 7.3.6 with DHCP, IPv6,
  SSH and apt over the Pi's WiFi in the shared mode (section 9), the USB and Bluetooth keyboards at the console, the
  virtio disk at 9.7 MB/s read and 2.4 MB/s written (section 10), Linux on HDMI (section 12, test 6).
- The owner's freezes (sections 11 and 13): a block's code after its C call ran without its frame, at the JIT loop's
  level; how it got there is not known. Test 8 catches it at that point, recovers when it safely can, and says how
  the code was reached. The testbed's idle stall in the fair server's timer (section 11) is not understood either.
- `views_update` refuses Linux's early MMU configuration (CRP 0 with SRE): harmless since the abort path follows TC
  (section 10), but a real 68030 accepts it, and the views are not rebuilt until the first process loads CRP.
- Typing under Linux in the MAME SE: MAME's transceiver model is not the one Linux's driver expects (section 7).
- The root device's name depends on the SCSI IDs: Linux names disks in ID order, so with the SE's own disk at ID 0 the
  Debian disk is `sdb`. A partition table and `root=PARTUUID=` would not care; the owner asked for ext4 on the whole
  disk.
