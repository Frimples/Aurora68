# Emu68 "psmac" port: status (2026-11-16, end of first session)

## What exists
Fork: `emu68/` (branch `psmac`, MPL-2.0), build dir `psmac-build/`, image `psmac-build/Emu68.img`
(to be renamed `kernel8.img` for SD cards; the `initramfs` next to it is the Mac ROM or, for
hardware, the cpio container from `tools/mkcontainer.py` with the ROM, declaration ROM and
firmware, docs/07). Build:
```
cmake -S emu68 -B psmac-build -DCMAKE_TOOLCHAIN_FILE=emu68/toolchains/aarch64-linux-gnu-13.cmake \
      -DTARGET=raspi64 -DVARIANT=psmac -DCMAKE_BUILD_TYPE=Release
cmake --build psmac-build -j3 && gunzip -kf psmac-build/Emu68.img.gz
```
Host prerequisites that had to be added: `gcc-aarch64-linux-gnu`, `gcc-powerpc-linux-gnu` (Emu68's
PPC ROM sub-build), `device-tree-compiler`, `xxd`, `qemu-system-arm`, and a stub
`/usr/aarch64-linux-gnu/include/gnu/stubs-lp64_be.h` (Emu68 is big-endian AArch64; the Linux
cross toolchain has no BE multilib headers; only headers are needed, the link is -nostdlib).

Full-stack testbed: `tools/run-fullstack.sh SECONDS` starts MAME `maciici_ps` (the IIci motherboard
with the bridge CPU, `reference/mame/mamepsmac`, see docs/06) on a FIFO pair and QEMU `raspi3b`
running the psmac image with the IIci ROM as initrd (`tools/run-psmac-qemu.sh`). Logs land in
`$LOGDIR` (default /tmp/psmac-logs), MAME screenshots in `mame/snapFS/maciici_ps/`.
A QEMU monitor is on `/tmp/qemu-mon.sock` (`tools/qemu-mon.py "info registers"`), symbols via
`aarch64-linux-gnu-nm -n psmac-build/Emu68.elf`.

## Architecture as implemented (`emu68/src/psmac/`)
- `psmac_bus.c`: Mac RAM (`mac.ram=MB`, default 8) and the 512 KiB ROM are carved from Pi RAM;
  RAM is mapped at 68k address 0 (plus its bank A aliases up to 64 MiB), ROM at 0x40800000 and
  0x40000000. Everything else the JIT touches faults into Emu68's abort handler, which calls
  `psmac_bus_read/write`: physical frame-buffer pages (0 to 0x50000) are write-through
  (local copy + posted write to the motherboard), all other non-local addresses go to the bridge.
  Transport: the Pi mini-UART (QEMU `-serial` #1) or, default in the testbed, **semihosting over
  two FIFOs** (`mac.bridge=semihost`, QEMU `-semihosting-config enable=on,target=native`): 11 µs
  round trip versus ~1 ms through the UART model. The service core (Pi core 2, Emu68's
  housekeeping core) owns the transport; core 0 hands it requests through a shared slot; it also
  polls the interrupt level at 1 kHz and prints a heartbeat every 5 s with per-device counters,
  68k PC/SR, registers and stack top.
- `psmac_mmu.c`: 68030 MMU shadowing. PMOVE to TC/CRP/SRP/TT0/TT1/MMUSR is trapped (F-line
  emitter in `M68k_LINEF.c` calls `psmac_pmove`); PFLUSH/PLOAD/PTEST are skipped **including
  their EA extension words**. On TC/CRP load the 68030 tables are walked once (short/long
  descriptors, early termination, limits, IS aliases) into a 4 KiB-page logical→physical table,
  the previous ARM mapping is removed and a new one applied (runs coalesced; ROM/WP/frame-buffer
  pages read-only). The abort handler translates logical faults with the same table.
- Options come from `/chosen` bootargs (this Emu68 branch does not parse the cmdline: its
  `parse_cmdline` is `#if 0`).
- Pi peripherals (0xF2000000..) are mapped EL1-only in this fork; Emu68's own EL0 helpers that
  fault there are served by the abort handler (origin decided by ELR in Emu68 text vs JIT code);
  Mac accesses to that window are forwarded to the bridge like any slot space.
  [27 November 2026: translated code runs at EL1, so the 68k does reach that window (now at
  0x3F000000); with `mac.mmu=full` the window is no longer in the 68k's address spaces at all,
  docs/23 section 21.]
- MAME side changes made this session: immediate replies (the one-slice deferral cost ~1 ms per
  access), wall-clock credit consumed on every iteration (otherwise emulated time froze under
  load: SCC transmits and VIA timers never fired), FIFO transport mode (`PSMAC_BRIDGE_FIFO=req:rep`).

## Where the boot gets to (updated, second session)
**System 6 boots to the Finder** on Emu68's JIT with MAME as motherboard, from
`images/chd/hd20.chd` over MAME's NCR 5380 (`mame/snapFS/maciici_ps/0031.png`: menu bar,
"BlueSCSI Mac Plus" volume, Trash). The whole ROM boot runs unmodified: decoder detection,
VIA1/RBV/VDAC/ASC init, boot chime, RAM test, both MMU table sets, PRAM, SCSI boot, happy Mac,
"Welcome to Macintosh", System file patches, Finder. About 4 minutes of wall time in the
QEMU+MAME testbed (the JIT runs under TCG; a Pi 4 is far faster). `HD=images/chd/sys710p.chd
tools/run-fullstack.sh 400` selects another image.

### Found and fixed this session
8. **CRP-then-TC ordering.** SwapMMUMode does `ploadr 8(a0); pmove (a0),crp; pmove 8(a0),tc; pflusha`
   with the record in RAM near the top of memory. Rebuilding the ARM map at the CRP load made the
   record unreachable, the TC read returned the bridge's 0xBAD0BAD0 pattern, and the walker then
   dereferenced garbage (Emu68 fatal exception, core 0 in `SYSHandler` wfe loop). The 68030 keeps
   the old translation in its ATC until the TC load; the shim now defers a CRP change until the next
   TC load or PFLUSH. TC values are sanity-checked (PS/IS/TI must sum to 32) and table reads are
   bounds-checked (`rd32p` had a wrap-around in its range check).
9. **Switch cost.** The ROM/OS calls SwapMMUMode thousands of times (≈5000 in a 4 minute boot).
   Tearing down and rebuilding the ARM mapping each time cost ~1 s per switch (24-bit map: 2816
   runs). Now each (TC, CRP) pair owns a cached ARM subtree (user L1 entries 0..3), new helpers
   `mmu_low4g_get/set/clone` in `mmu.c` swap it in; a switch is a table walk (hash of the 68030
   tables, to catch in-place edits) plus four L1 descriptor writes: 0 ms for the 24-bit set, ~10 ms
   for the 32-bit set in QEMU (the 32-bit walk fills 1M l2p entries; on the Pi this is ~1 ms).
   PFLUSH re-walks and remaps only if the hash changed, and the PFLUSHA that follows every switch is
   skipped (within 5 ms of the switch).
10. The Pi's local interrupt controller is mapped at VA 0x40000000, inside the Mac ROM-mirror
   range; Mac runs are now clipped around both Pi windows (0x3F000000 and 0x40000000..0x40200000).
11. `mac.ram` is clamped to **1024 MiB** (RAM space below the ROM at 0x40000000); bank-A aliasing
   applies only below 64 MiB. The IIci ROM sizes two 64 MiB banks, so >128 MiB needs the
   memory-sizing patch (docs/06).

12. **Stale instruction fetches (the post-Welcome runaway).** Emu68 fetches code for translation
   through its software 68k cache model for addresses below 16 MiB; only 68040 CINV/CPUSH or a
   CACR IE toggle invalidate it. The Mac ROM/OS flushes the 68030 caches with CACR CI/CD, so the
   System 6 'ptch' installer (code just loaded from disk at 0x13414) was translated from stale
   lines, returned a bogus patch table and `_SetTrapAddress` overwrote the OS trap table with
   code words; the next `_Read` jumped to 0x0A43341B. Found with the trap-table write watch
   (`[PSMAC:WATCH]`), the PC trail, a RAM dump compared against the disk image (`tools`-less
   scripts in the scratchpad) and a reference boot on MAME's own 68030 (`mame/trapwatch.lua`).
   Fix: `cache.c` bypasses the model under PSMAC (`CACHE_BYPASS`).
13. **MAME bridge and SCSI pseudo-DMA.** The earlier "reply immediately" optimisation let Emu68
   read the 5380 FIFO before the scheduler had applied the HALT hold that fills it. Replies for
   the SCSI register/pseudo-DMA windows are now held until the next slice (`access_needs_sync`),
   everything else still answers at once. Bus errors reported by the bridge are counted
   (`berr` in the heartbeat) but not yet delivered as 68k exceptions.

14. **Timing calibration from the Pi, and a disk that was not a disk.** With the JIT fast, the
   saturation patch (fix for the 7.1 zero divide) left TimeSCSIDB = 0xFFFF, and every SCSI wait
   loop in the ROM multiplies its millisecond argument by that word: a selection timeout became
   minutes. The ROM now takes the four results from a table the kernel writes into the slot-9
   window (+0x80, `psmb.h` PSMB_OFF_CALIB): TimeDBRA saturated at 0x7FFF (the ROM's own tests
   divide by it), the three bus loops at the bridge's measured latency (`psmac_bus.c` benchmark
   → `psmac_mbox_set_calib`), with saturation as the fallback when no window answers. The stub
   lives in the ROM's 7 KB of zero padding at 0x629E0 and is reached by `bra.l` from the first
   stub (`rom/patches/iici.json`; the ROM's loop table at 0x86E is `{offset.w, lowmem.w}` pairs
   and A4 points at the low-memory word when the stub runs). The heartbeat now prints the four
   globals as the ROM left them.
   The boot still showed the flashing "?" disk, and the new SCSI register trace
   (`mac.scsitrace=N`, folded polls, PC per access) showed why in one screen: arbitration,
   selection and the READ(6) command all worked, and the data phase returned `MComprHD` — the
   CHD file's own header. The testbed MAME could not open the CHD that `chdman createhd`
   had written with its default codecs and fell back to treating it as a raw image. Images for
   the testbed are created with `-c none` (docs/04 said so; docs/09 now says so too).

15. **The virtual slot-9 interrupt, and the storm it caused first.** With the input driver
   draining a ring from a VBL task, the latency of polling became visible, and the card got the
   interrupt a real one has (docs/07 "Interrupts"): the RBV's slot interrupt registers are
   snooped and merged in `psmac_bus.c`, the service core raises the line, the drivers queue
   handlers with `SIntInstall`. The first version raised the line whenever a board had something
   new; the IIci ROM enables every slot's interrupt early in the boot, the network board had set
   its irq flag at start, no driver was open to clear it, and the level-2 handler ran for ever
   (the heartbeat showed ipl 2 and the boot-chime loop). The line is now raised only for boards
   whose Mac driver has attached (the Ethernet driver's version in the board header, the input
   ring's `attached` word). The drivers' first `SIntInstall` came back -344: it had been issued as
   `_SlotManager` selector $0B, which in this ROM is SGetSRsrc. The ROM's dispatch table
   (61 word offsets at 0x6D98, copied to the pointer at low memory $DB8) and the routine at
   0x6E56 (slot in D0.w checked against 14, element inserted by priority with interrupts off)
   settled it: `_SIntInstall` is an OS trap of its own, $A075 (`_SIntRemove` $A076), with the
   element in A0 and the slot in D0.w, as Inside Macintosh V says.
   Found on the way: `mac/enet.s` had been written against an older Alice68 header and
   addressed the command box and rings 36 bytes off; `make -C mac check` now compiles the
   offsets from the header (`tools/mac/an_offsets.c`) and compares them with the source.

16. **PiNet crashed after "PiDisk 0:" on System 7.1.** Not the JIT: `divul #10,%d2:%d0` in the
   decimal printer assembles, in GNU as, to the 64-bit-dividend form (extension word bit 10),
   with D2 never cleared; the divide overflowed, left D0 as it was, and the digit loop wrote
   backwards through the application until it ran into its own code (the kernel's "Undefined
   Line0" and an illegal-instruction trail inside the application's data). The 32-bit form is
   GNU as calls the 32-bit form `divull` (extension word $0002) and encodes `divul`, whatever
   the operand punctuation, as the 64-bit dividend ($0402): the three applications now use
   `divull #10,%d2:%d0`.

17. **System 6, with everything on (16 Nov, evening).** The declaration-ROM drivers load, the
   PiDisk volume mounts, the slot-9 interrupt handler installs and fires for the first input
   event, the cursor follows the Pi's "mouse" and the click opens the Apple menu. The first key
   then bombed with "illegal instruction": `_KeyTranslate` is a Pascal function and the caller
   must push room for its LONGINT result before the three parameters; without it the stack was
   four bytes short on return and `key_char` returned to address 0. Fixed in `mac/piinput.s`.
   PiNet is now launched at boot under System 6 through the boot blocks' startup-application
   name (`tools/mac/bootblock.py --startup PiNet`: bbHelloName, not bbShellName, which was the
   earlier mistake). Two more register-convention mistakes fell out of the same evening:
   `_PostEvent` takes the event code in A0 and the message in D0 (the driver had them the other
   way round, so the Pi's cursor moved but no click or key ever reached a program), and PiNet's
   SpBlock had spCategory at 48 and spTBMask at 55 where Slots.h puts them at 40 and 48, so
   SGetTypeSRsrc answered -344 "no more sResources" (also: SGetTypeSRsrc is selector $0C, and
   $2B, used before, is SUpdateSRT). With those fixed, PiNet found the card (slot 9, sRsrcID
   129), opened `.ENET` through OpenSlot (refNum -52) and the Ethernet driver took its first
   slot interrupt; the EGetInfo control call then returned to address 0, because the driver's
   Control exit left EGetInfo's buffer pointers in A0 and A1 where `iodone` expects the
   parameter block and the DCE (the same mistake PiDisk had made a day earlier). Fixed. The
   next boot sat in a level-2 storm inside the Ethernet driver's Open: the driver announced
   itself to the kernel (which then raises the line for the board's irq flag) before its
   SIntInstall, and the flag was already set. Both drivers now announce themselves as the last
   thing in Open, after the handler is in place, and the Ethernet driver clears the flag first.
   With the log points in the driver the next run read like a script: EAttachPH 0, ERead -94,
   EWrite 0. The protocol lookup restored D1 from the stack as its last instruction, and that
   move set Z from D1 rather than from the search, so "found" and "not found" were decided by
   the protocol number: EAttachPH wrote its entry past the table (over the interrupt queue
   element) and ERead could not find it. The lookup now ends with the result in D0 and Z.
   Then EWrite went out (the host peer answered the ARP) and the 68k never came back from the
   call: the heartbeat's PC was the ROM's slot interrupt dispatcher (0x40806EAA: acknowledge
   IFR, read SIFR and SIER, dispatch). Two handlers share slot 9, the ROM stops at the first
   that returns nonzero, and the Ethernet handler always said "ours", so from the moment it was
   open the input driver's handler never ran, its ring never drained, and the line stayed up.
   A handler now claims the interrupt only when its own board flagged it. That was true but
   not the whole story: with the queue state logged at every completion, EWrite's exit showed
   "qhead 00000000 flags 0000", a DCE that was not one: EWrite had used A4, the register the
   dispatcher keeps the DCE in, for the board pointer, so IODone was handed the board and the
   Device Manager's synchronous wait never ended. The handler now walks its gather list through
   D7 and leaves A4 alone. EWrite then completed, the host peer answered the ARP, and the ROM
   bombed with "unserviceable slot interrupt": that is its verdict when every handler on the
   slot answers 0, and a driver's VBL poll can consume the board's flag between the line going
   up and the handlers running. A real card's driver knows its card raised the line; here the
   input driver installs a second handler at priority 0, called last, that always claims the
   interrupt (`slot_catchall`). With that, **System 6 runs the whole stack end to end**
   (`docs/img/system6-pinet-arp.png`): PiNet launched at boot, the mailbox header, the 20 MiB
   Pi disk, the card found by the Slot Manager (slot 9, sRsrcID 129), `.ENET` opened through
   OpenSlot (refNum -52), the Ethernet address 02:50:53:4D:41:43, an ARP request out through
   the Pi to the host peer and its reply back through ERead, 60 bytes from 02:00:00:00:68:01,
   received by the driver's slot interrupt handler.
   System 7.1 then boots the same stack to the Finder with the Pi disk mounted and the cursor
   and clicks from the Pi's input ring working, but its Finder no longer launched the Startup
   Items (PiNet, PiStatus). The one 7.1 boot where they did launch was the one where the PiDisk
   extension had done nothing; in between it had been taught to MountVol the ROM driver's drives
   at INIT time. The extension is back to doing nothing when the ROM driver is present: the
   driver's own disk-inserted events mount the volume under 7.1 as well. With that, **System
   7.1 runs the stack end to end too** (`docs/img/system71-pinet-arp.png`): PiNet from Startup
   Items, the card, `.ENET` (refNum -53), the ARP round trip. One difference from System 6 is
   visible in the log: the reply was taken by the driver's VBL poll before the slot interrupt
   got its turn (the catch-all claimed the interrupt), which is the race the catch-all exists
   for; the VBL fallback's first-phase period is the thing to lengthen when the interrupt is
   to be the usual path.

18. **MacTCP (16 November, night).** The user supplied MacTCP 2.0.6. Its configuration resource
   was decoded from its own code (`tools/mac/mactcpcfg.py`, docs/09) and the control panel set
   to the Ethernet link layer, first card, 192.168.68.2. MacTCP opened `.ENET`, attached its IP
   and ARP handlers and sent ARP requests for ever: the peer answered every one, MacTCP saw
   none. Its handler glue (in the 'iplp' 129 code resource) saves the driver's A0-A2 and D1 at
   entry and restores them before each ReadPacket/ReadRest call, which it makes from C with its
   own A6, so those registers are the driver's read state by convention, exactly as Inside
   Macintosh: Networking says ("A0, A1 reserved for the driver"); this driver had kept its
   position through A6 and read garbage. ReadPacket and ReadRest now carry the position in A0
   and the bytes left in D1 and nothing else. With that, **MacTCP works end to end on System
   7.1** (`docs/img/system71-mactcp-ping.png`): PiPing's first echo times out while ARP resolves,
   as on any Mac, the next two come back in 0 and 1 ticks through the host peer.

### Debug aids added
- `mac.dbg=LO,HI` bootarg: translator prints the blocks it creates in that 68k range.
- `[PSMAC:PC]` report when the translator is asked for code at an odd or unmapped address.
- `[PSMAC:WATCH]`: the low-memory page is mapped read-only; writes of implausible values into
  the OS trap table are reported with the 68k PC, A7 and stack.
- Service core samples the JIT's 68k PC and keeps the last 1024 distinct values; the trail is
  printed when bus traffic stops for a heartbeat or on the first unexpected 68k exception
  (`[PSMAC:EXC]` from `M68k_ExceptionEntry.c`).
- `dump_l2p` prints the walked logical→physical runs of every new map set.

### Note on the CPU model
Emu68 presents a **68040** (ISA, FPU, caches) to the Mac. The IIci ROM programs a 68030 MMU; the
PMOVE/PFLUSH/PLOAD/PTEST shim is the "030 MMU personality" of that 040 so the unmodified ROM's
table code works. Software only learns the CPU type from the ROM's box table (CPUFlag), so the
Gestalt processor type stays 68030 until the ROM patch set flips it; 040-only instructions
(MOVE16, CINV/CPUSH, 040 FPU) already execute natively in the JIT.

## Root causes found and fixed along the way (keep for the hardware bring-up)
1. Only writes reached the bridge: the read hook was in the inactive copy of `SYSReadValFromAddr`.
2. ~1 ms per access: MAME deferred replies by a scheduler slice; QEMU's mini-UART delivers one byte
   per main-loop iteration and one syscall per byte. Fixed by immediate replies + semihosting FIFOs.
3. Emulated time froze under load (bridge consumed credit only when idle).
4. The ROM entered its serial test monitor: illegal instruction after `PLOADR` because the MMU
   instruction skip ignored EA extension words.
5. Frame-buffer/low-memory confusion: the IIci reserves 0x50000 (not 0x80000) for video.
6. RAM sizing broke when bank A aliases were answered by MAME's mirrored RAM instead of ours.
7. Console deadlocks: the Mac probing 0xF2xxxxxx (slot 2) hit the Pi UART mapped there;
   then EL0 prints from JIT context deadlocked on the print lock when EL0 lost peripheral access.

**System 7.1 boots to the Finder as well** (`sys710p.chd`, `mame/snapFS/maciici_ps/0077.png`) once
the ROM carries the calibration-saturation patch (`ROM=rom/patched/MacIIci_psmac.rom`): with the
unpatched ROM the JIT leaves TimeDBRA ($D00) = 0 and System 7.1's speed probe (code at 0x9C178:
`move.w $D00,d1 ; mulu #4000,d1 ; divu d5,d1`) dies with a zero divide and the bomb dialog.
System 6 does not touch TimeDBRA that way and boots with either ROM.

19. **A Macintosh SE by name (16 November, late).** The user asked whether the ROM could be
   patched to identify as a Macintosh SE. The IIci ROM's identity lives in two places: the box
   table its Start Manager consults for the hardware it drives (video, sound, the VIA layout,
   the memory map), and the Gestalt Manager's answer to `'mach'`, which is what programs and
   About This Macintosh show. The first must stay "IIci": it is the reason the ROM runs on the SE
   at all (docs/00). The second is a documented, replaceable selector: `mac/pimach.s` is a
   66-byte INIT that installs a function returning gestaltMacSE (5) with `_ReplaceGestalt`,
   so the Finder says "Macintosh SE", with the compact Mac's picture, which the Finder also
   chooses by machine type (`docs/img/system71-about-se.png`), and the ROM goes on thinking
   it is a IIci. The processor still reads 68030, which is what the kernel presents. For two
   hours the About box refused to open with the extension installed, with 5 and with 11 as
   the answer alike, and the extension was suspected; the cause was the input driver's double
   drain (item 23), which turned the script's click on the Apple menu into two.
20. **The WiFi, tested without a WiFi chip (16 November, late).** The user asked whether the WiFi
   could be tested in this environment. The chip cannot be: QEMU's Pi has no SDIO function and
   Broadcom's firmware would have nothing to run on. Everything above it can, because the Mac
   only ever sees unit 0 of the network board. The service core now has a simulated radio
   (`mac.wifisim=`, docs/09): it scans, joins with a name and password check, carries frames
   through a second host file pair, and never starts the real driver. With it, PiWiFi's scan and
   join dialogue runs from a scripted keyboard (`mac.inputwifi=`), and MacTCP, told to use the
   WiFi card by building the declaration ROM without the Ethernet sResource, pings the host peer
   through `.Network_WiFi_PiStorm`, the same driver as the Ethernet's assembled for unit 0.

21. **The stall that was a race with the MMU (16 November, late).** Three runs in twenty-five
   had frozen with the kernel log cut mid-line, the Mac's screen blank and MAME's bridge
   waiting for requests that never came (fs83, fs108, fs110). Always just after the ROM's first
   MMU table switch, always inside a line the bus core was printing. The cause is in two
   designs meeting: upstream Emu68 maps the Pi's peripherals inside the first 4 GiB so a 68k
   driver can reach them, and the Macintosh MMU shim (psmac_mmu.c) installs a whole new first
   4 GiB each time the ROM switches translation tables, break-before-make: four level-1
   entries cleared, a TLB flush, four new ones written. For those microseconds nothing below
   4 GiB exists on any core. Core 0 is the one doing it and touches nothing there meanwhile;
   core 2 was writing its heartbeat to the PL011 at 0x3F201000, and core 3 reads the firmware
   mailbox at 0x3F00B880 for the status page. A core that falls into the gap takes a data
   abort; the exception handler's first act is to print, the console lock is held by the
   very print that was interrupted, and the machine stops: no console, no bus requests, no
   heartbeat. Intermittent because the gap is short and the switch rare. On hardware the bus
   core would hammer the GPIO block through the same window a hundred thousand times a
   second, so this would have been the first thing to go wrong at the first MMU switch there.
   The fix is a second mapping of the peripherals high in the kernel half of the address
   space (`PSMAC_PERIPH_HI` in psmac.h, mapped beside the low one in start_rpi64.c), which an
   MMU switch never touches; the bus core's console and UART, the Alice modules' mailbox,
   SDIO, Bluetooth UART and GENET registers now go through it, and the low window stays for
   the 68k's sake only.

22. **The keyboard typed random letters (16 November, late).** The first program to take typed
   input, PiWiFi, ignored every key. A trace in `.PiInput` (the first eight key events go to
   the Pi's log with PostEvent's answer) showed the keys arriving, posted, and carrying the
   wrong characters: S came out as control-B, J as N. The driver translated through
   `_KeyTranslate` with the pointer it found at $1B40, which MPW's SysEqu.a names `KCHRPtr`; a
   dump of that memory from the kernel (`mac.peek=`, added for this) showed 68k code, not a
   keyboard layout: under 7.1 on this ROM the long holds the address of a patch. With the
   `'KCHR'` 0 resource fetched at Open instead, the trap answered zero for everything, and so
   did a hand-written lookup of the documented table. The driver's log line for the resource
   gave it away: the KCHR was "at E009ACD4". The slot driver opens during the boot, in 24-bit
   mode, where a master pointer carries the handle's flag bits in its top byte; the pointer is
   used much later, in 32-bit mode, where E009ACD4 is nowhere. `_StripAddress` on the
   dereferenced pointer, the call Apple made for exactly this, and S is S again. The driver
   now reads the KCHR itself (the modifier byte picks a table, the virtual code the character,
   as Inside Macintosh: Text documents the resource); dead keys and the layout chosen in the
   Keyboard control panel are still to come. The trace stays in the driver; it is the first
   thing to read when a keyboard misbehaves on hardware.

23. **Every PiWiFi command "failed" after its timeout (16 November, late).** The first scan
   through the simulated radio filled the list, and the window said "Last command failed:
   -1" twenty seconds later. The command routine in PiWiFi (and PiBlue, the same code) kept
   the sequence number it was waiting for in D2 and called `_SystemTask` in the loop; Toolbox
   traps preserve only D3-D7 and A2-A6, and that one did not keep D2. The number lives in D4
   now and the board pointer in A2. The line reader had the same flaw (its length in D2 across
   GetNextEvent and DrawChar: Return then looked like a cancel), and so had the input driver's
   VBL task, which kept draining the ring after the slot interrupt took over and posted a key
   twice when the interrupt came in mid-drain. A lesson Inside Macintosh states in its first
   volume, relearned the slow way. The scripted session also typed ahead while the list was
   being redrawn through the bridge, and the system event queue, twenty events deep under
   System 7, would have dropped the rest; the script waits for the redraw now.

24. **Memory sizes (17 November, small hours).** The user asked for more than the testbed's 8 MiB
   and for Pis of every size. The testbed now runs with 16 MiB (`PSMAC_RAM`, default 16 in
   `tools/run-psmac-qemu.sh`), and without `mac.ram=` the kernel takes what the Pi can spare,
   up to `PSMAC_RAM_DEFAULT_MB`, keeping 192 MiB for itself. 64 MiB boots System 7.1 to the
   Finder (fs133). 128 MiB does not: the boot bombs after the extensions with the 68k fetching
   code from an odd address around 74 MiB (fs131, "translating at bad PC 046a003f"), which is
   bank B territory in the IIci's memory map (bank A is the first 64 MiB at 0, bank B the next
   at 0x04000000). The ROM sizes the two banks and builds its MMU tables for them; something
   in how the kernel presents the second bank is wrong, and until that is found the default
   stays at 64 MiB and `mac.ram=128` is a known crash. The RAM-size probe is the next thing to
   read in docs/03's boot flow.
25. **The second display, first light (17 November).** docs/10's design, built: a display block
   in the slot window (psmb.h), the frame buffer in the window's top 512 KiB so that 24-bit
   System 6 can reach it too, a video sResource with four modes (1, 2, 4, 8 bits at 640 by
   480) copied field for field from the IIci ROM's own `Display_Video_Apple_RBV1`, a video
   DRVR (`mac/pivideo.s`) answering Apple's Control and Status calls, and the service core
   converting the Mac's indexed pixels through the colour table into the VideoCore frame
   buffer that the boot splash set up, sixty ticks a second with the slot interrupt as the
   card's VBL (`emu68/src/psmac/psmac_display.c`). QEMU emulates that frame buffer, and
   `tools/vcshot.py` photographs it through the monitor socket: the testbed can show the Pi's
   screen as well as the SE's. The first boot opened the driver from the declaration ROM, as
   the Start Manager does for every video card, and the driver found no display block: it had
   addressed the card at $F9058000, and in 24-bit mode, which is how the ROM boots, the slot's
   megabyte is $900000-$9FFFFF (the slot number in bits 20-23), so $F9058000 was plain RAM.
   The driver asks MMU32Bit now, as the disk and input drivers do. With that the ROM ran its
   full screen set-up on the card and the VBL interrupt fires sixty times a second, but the
   device it created is not activated (PiScreens, docs/10), so QuickDraw does not paint it yet;
   that is where the work stops tonight. Along the way: the ROM wants a video card's frame
   buffer in the 32-bit form of its 24-bit megabyte ($F9980000), the kernel aliases the window
   there; and this 7.1 runs in 24-bit mode, which is its own 8 MiB ceiling (item 24).

26. **32-bit addressing, and what activates a second screen (17 November, small hours).** The
   user asked for both. The 24-bit finding of item 25 had a PRAM cause: the IIci ROM reads
   extended PRAM byte $8A at start-up (0x4080CC60: one byte with _ReadXPRam, then bits 0 and 2
   tested) and a fresh PRAM has both clear. Setting them (`tools/pram32.py` writes MAME's saved
   PRAM) boots System 7.1 in 32-bit mode: PiScreens reads MMU32Bit 1 and the video driver's
   trace says "mode 32" for every call. The screen question needed the ROM's own loader for
   the 'scrn' resource, which Apple never documented beyond its name; it is at 0x40827BA0 in
   this ROM, called from InitGraf's start-up pass, and reads as follows. GetResource('scrn', 0)
   from the System file; if none, nothing (the screens stay as the Start Manager left them:
   side by side, only the startup screen active). Otherwise a count word and one record per
   video sResource in sNextTypeSRsrc order, each compared against the hardware: spDrvrHW,
   spSlot, the driver's dCtlDevBase, and the rectangle's height and width against the device's
   own; one mismatch or a wrong count, and the resource is ignored. A matching record sets the
   mode (InitGDevice), gdFlags through a mask (screenActive is bit 15, mainScreen bit 11), the
   colour and gamma tables by resource id, the rectangle, and sends any listed Control calls to
   the driver. `tools/mac/mkscrn.py` builds the resource from those values and
   `tools/mac/rsrcadd.py` puts it into the System file; the values themselves come from
   PiScreens, which now lists the video sResources with exactly the fields the loader compares.
   With those in place the second screen is active and the Finder's desktop spans both
   monitors (docs/10, "It works"): the SE's one-bit screen on the left, the Pi's 256-colour
   screen on the right, an icon dragged across the edge showing on both.

27. **Direct colour, larger screens, and the road past 64 MiB (17 November, 02:00-03:00).** The
   user asked for the three in order: thousands and millions of colours, the HDMI mode's
   resolution, and the 128 MiB fault, with the memory policy right for Pis of every size.
   - *Direct colour and sizes* are in docs/10 ("Direct colour and other sizes"): display block
     v2 with per-mode frame buffer tables, the 8 MiB big region at $F9100000, `mac.screen=`,
     a declaration ROM per size. The first 32-bit picture was dark red stripes: QEMU had granted
     32 bits, then the ROM's RESET instruction took the JIT into Emu68's `do_reset`, which
     remakes the VideoCore buffer at 16 bits for the Amiga splash. PSMAC now reinstates its own
     buffer there (`psmac_display_reinit`). The byte order of a 32-bit pixel is asked of the
     firmware (tag 0x40006; QEMU says "RGB" and reads the first byte as red) and `mac.vcswap=`
     overrides it; PiColor's reds are red in QEMU with the answer honoured (fs158). The second
     32-bit picture was a plain grey: PiScreens (fs159) showed the device active at 32 bits but
     based at $F9980000, the window, while the Pi converted the big region. The ROM's
     InitGDevice never asks the driver where a mode's pixels are; it adds the mode's
     vpBaseOffset from the sResource to dCtlDevBase. mkdeclrom.py now writes the offset by the
     kernel's own placement rule (0 for an indexed mode that fits the window's 512 KiB,
     -$880000 to the big region for the rest), and the driver's tables agree.
   - *The JIT and the ROM's second home.* The block verifier exempted $800000-$8FFFFF from
     re-checking because the ROM appears there in 24-bit mode. In 32-bit mode with more than
     8 MiB that megabyte is RAM: code the Memory Manager loaded over an old block was never
     re-verified. The exemption now asks the MMU shim whether the block's logical address
     translates into the ROM (`psmac_mmu_l2p`), whatever the mode.
   - *The 128 MiB boot and the speed probe.* With the above, the 128 MiB boot (fs157) no longer
     dies at an odd PC in bank B; it dies two minutes in with a zero divide (vector offset $14,
     format 2, PC $9D1DE in the system heap, D5 = 0), and the code is System 7.1's speed probe
     again, found by its bytes in the System file: `_InsTime; _PrimeTime; four times (move.w
     TimeDBRA,d0; dbra d0,*); _RmvTime`, the smallest elapsed time over a few passes, less the
     same measurement without the loops, then `move.w TimeDBRA,d1; mulu #4000,d1; divu d5,d1`.
     The JIT runs a self-looping dbf in four ARM instructions per turn, so the four loops take
     microseconds and the Time Manager, reading the VIA through the bridge with its jitter,
     measures the same for both passes often enough: zero. `M68k_LINE5.c` now gives every
     self-looping dbf one device read per turn under PSMAC (the system timer's counter through
     the peripherals' high alias), about what a 68000 spent per turn, so the ROM's and the
     System's timed loops take real time; `mac.dbfslow=N` sets the reads per turn, 0 for none.
     The exception logger also prints the instruction words around a faulting PC now. With
     the slowed loops the 128 MiB boot ran its five minutes to the Finder's extensions and
     beyond without a fault (fs161).
   - *A bank that is not full.* 72 MiB (fs162) never left the ROM's memory test: the shim
     aliased RAM across bank A's 64 MiB window only, so a part-filled bank B had nothing past
     its end where the ROM looks for the wrap. `norm_phys`, the identity map and the page filler
     now alias bank B across its own window too. The default without `mac.ram=` is 128 MiB
     (`PSMAC_RAM_DEFAULT_MB`), still bounded by what the Pi has after the kernel's 192 MiB, so a
     512 MiB board and an 8 GiB board both give the Macintosh 128 MiB. More than that needs the
     ROM's memory sizing patched (docs/06, item 3), which is the next memory step. Verified
     alone on the testbed (two runs at once share the bridge socket and corrupt each other,
     which had muddied fs161-fs163): 128 MiB boots System 7.1 to the Finder with the stack at
     $07F7FF32 and no exception in 400 s (fs166), 72 MiB the same with the stack at $04786F5E
     (fs167); `docs/img/system71-about-128mb.png` is About This Macintosh on the 128 MiB boot
     (fs171): a Macintosh SE with 131,072K of memory.

28. **The IIci ROM meets a Macintosh SE (17 November, 04:00-).** With the hardware known
   (docs/12) the board layer was written the same night, and a Macintosh SE to test it against:
   MAME's `macse` with the bridge CPU on a 16-bit, 24-bit bus (`macse_ps`, docs/06). What the
   first boots found, in order:
   - The IIci ROM's first cycles translate as expected: VIA interrupt-enable tests at $EFFDFE,
     the decoder probes answered locally, the boot chime's wavetable going into the kernel's
     ASC while its timing loop reads the SE's VIA. The chime took 140 s against the SE where
     the IIci took 50: every VIA read is a bridge round trip and the SE machine's are slower.
   - Then the ROM sat for ever at $40842F6A reading SCC channel A's RR0 (fs172). Not the SCC's
     fault: the loop is guarded by bit 17 of D7, the ROM's hardware flags, which were $20011
     here and $40003 on the IIci. The flags come from the machine's identity, and the Mac II
     family reads that from VIA1 port A: bits 6, 2, 1, 0 are a box code, $C7 on a IIci. An
     SE's port A reads $81. The board layer now answers ORA reads with the IIci's identity bits
     and the SE's own bits 7, 5, 4, 3 (`via_read_fix`); port B's bit 6, an input tied high on
     the IIci and the video beam on the SE, is read as high too.
   - With the identity right the first 400 bus cycles match the IIci's to the byte, yet the
     boot still ended in the ROM's error reporter (fs174: the "ERROR:" strings at $408442C6,
     the SCC set up as a terminal, bit 17 of D7 set at $40842EA0 by that set-up and nothing
     else). The registers at the time pointed at the ASC, whose 2 KB of wave RAM the kernel's
     stand-in did not keep: writes went nowhere, reads came back zero, and the test that writes
     and reads it failed. The stand-in now has the RAM (fs175), which did no harm and did not
     help: the trail into the error reporter (`mac.pcwatch=`, a new option that dumps the PC
     ring the first time the sampled PC enters a page) showed the chime itself was the way in.
     The order is ROM checksum (test 1, $40844690), the startup chime, then the RAM test
     ($408446BC); the chime had been read as the death chime because it took 140 s against the
     SE where the IIci took 50. The RAM test failed at once because the board-layer change had
     dropped not only the mirror of the first 320 KiB to the motherboard but the local write
     with it: every store below $50000 vanished. Local write kept, mirror dropped (fs178).
   - **fs178, 04:29: the first picture on a Macintosh SE's screen drawn by the IIci ROM**
     (`docs/img/macse-first-picture-sadmac-0f-33.png`). The ROM passed its tests, scanned the
     SCSI bus through the translated 5380, found the slot-9 card, opened the video driver, took
     its first VBL through the slot interrupt, and the service core wrote the card's frame into
     the SE's screen buffer, 342 rows: a Sad Mac, codes $0000000F $00000033, system error 51,
     an unserviceable slot interrupt. The dispatcher found the slot-9 line asserted and no
     handler that owned it. The cause was a stale line: core 3 samples the card's interrupt
     sources and the bus layer kept its last sample; the ROM's dispatcher re-reads the slot
     flags right after a handler returns, saw the line still up, dispatched again, and the
     handler found nothing pending. On the IIci the input driver's catch-all handler (D0 = 1
     for anything left) had always been installed first, because there the card was the
     second screen and its driver opened late; on the SE the card is the main screen and its
     driver opens before any other. The line is evaluated on demand now (`psmac_slot_line_now`).
   - **fs180, 04:36: the IIci ROM boots on the Macintosh SE's board** and draws its desktop
     pattern, its cursor and the blinking disk on the SE's own screen
     (`docs/img/macse-iici-rom-asks-for-a-disk.png`): everything up to "find me a startup
     disk" runs through the translation. The SCSI scan found nothing because MAME's SE decodes
     5380 writes on the upper byte of the word while the SE writes the chip at odd addresses,
     which a 68000 serves by putting the byte on both halves of the bus; the bridge's byte
     writes now do the same (fs181). With that the 5380 answers its register test, arbitrates,
     selects the disk at ID 6 and gets a command across (fs183's trace, with polls folded: the
     ROM's READ of block 0, the data phase entered, status and message read, and the whole
     thing retried for ever). The retries were the pseudo-DMA: the SE's DACK window at $5FF200
     mirrors the registers, and the data comes from the input data register inside it,
     $5FF260, not from $5FF200 itself, which is the current-data register with DACK and reads
     whatever sits on the bus. The translation now reads $5FF260 a byte at a time (fs184).
   - **fs184, 05:04: System 7.1's Finder on the Macintosh SE's screen**
     (`docs/img/system71-finder-on-macse.png`): the IIci ROM read the boot blocks from the SE's
     own 5380, loaded the System from the SCSI disk, opened PiDisk and PiInput from the slot-9
     declaration ROM, ran PiMach and the other extensions, mounted PiDisk beside the SCSI
     volume, and the Finder drew its desktop on a 512 by 342 screen the Pi's card feeds into the
     SE's video RAM, 1,666 rows in all. Boot took three and a half minutes against the bridge
     with 16 MB. No exception, no bus error. What this proves: the whole translation, VIA, SCC,
     5380 with pseudo-DMA, RBV, ASC, VDAC stand-ins, the slot interrupt, the frame copy, works
     on the SE's logic board as MAME models it. What it does not yet: keyboard and mouse on
     that board (the SE's ADB through its VIA is wired but untried: the testbed's input has
     been the Pi's input ring), the IWM, sound, and anything about the real CPLD.
*(17 November, 03:30: the hardware is now known, a classic PiStorm with a Pi 3 in a socketed SE,
WiFi first; docs/12 orders the bring-up and supersedes the hardware items below.)*
1. MacTCP under System 6 (the same files; untested there), then a real client (Fetch, NCSA
   Telnet) against a TAP-bridged peer (`tools/pinet.py ... tap`), and the WiFi unit on hardware
   (the simulated radio proves the Mac side; the chip, the firmware and the SDIO path remain).
2. Hardware: the PiStorm GPIO transport in place of the semihosting bridge (`ps_protocol.c` is
   already behind the `ps_read/ps_write` API), the initramfs container on the SD card with the
   ROM, the declaration ROM and the firmware, and the first boot on a Macintosh SE.
3. The Pi 4 drivers for real: GENET and the VL805 xHCI (the DMA pool below 1 GiB), WiFi and
   Bluetooth firmware from the container, and the choice of board (docs/00) that decides which
   of them matter.
4. The second display (docs/10): frame buffer at the slot's super space, a video sResource, the
   HVS on the Pi.
5. Housekeeping: deliver bridge bus errors as 68030 access faults for the SCSI Manager's
   timeout path; drop the debug-only read-only mapping of the low-memory page; take the
   calibration patch and the rest of `rom/patches/iici.json` to the real Pi's timings.

29. **First silicon (17 November, 05:45).** The user put 0.3 on a Pi 3B v1.2 with an HDMI
   monitor and nothing else: the firmware's rainbow square, then nothing, and no error pattern
   on the ACT LED, so the firmware had handed over and the kernel died before Emu68's splash.
   The splash is the first mailbox call after `platform_post_init` identity-maps the
   VideoCore's memory as write-through normal memory, and on a Pi 3 with gpu_mem=64 that memory
   is reported as 0x3C000000-0x3FFFFFFF: right over the peripheral window this build keeps at
   0x3F000000, through which `support_rpi.c` drives the mailbox. A device behind a cacheable
   mapping polls its own stale status for ever; QEMU does not model memory attributes and never
   noticed. The mapping is clipped at the window now (the ARM cannot see SDRAM there anyway).
   Two things made the night's first hardware report possible without a serial cable: the
   kernel's log drawn on the HDMI screen (`mac.console=hdmi`, psmac_display.c) and the rainbow
   square left visible (no `disable_splash`), so a firmware that gave up and a kernel that did
   look different.

30. **The WiFi chip did not answer on SDIO (17 November, 08:00).** On the same Pi 3B the
   kernel's own log read "SD host: spec 2", then "no SDIO card (CMD5)" and "the WiFi chip does
   not answer on SDIO". First guess, wrong: that the 3B has WL_REG_ON on SoC GPIO 41 like the
   Zeros. Its device tree says otherwise: the 3B has the VideoCore GPIO expander (BT_ON line 0,
   WL_ON line 1, like the 3B+), and its GPIO 41 is PWM1_OUT, the audio. Only the Zero W and
   Zero 2 W drive WL_ON from GPIO 41; `wl_on()` now picks by board type (revision code bits 4-11)
   and logs which. What was wrong on the 3B is the SD host's pin pulls: `sdh_pins()` wrote the
   BCM2711 pull registers (0xec), which do not exist on a BCM2837, so GPIO 37-39 (DAT1-3) kept
   their reset pull-down. DAT3 is the card's SPI select during CMD0: a GO_IDLE with DAT3 low
   puts an SDIO card into SPI mode, after which the SD-mode CMD5 gets no answer. The pulls now
   go through GPPUD/GPPUDCLK1 on the older SoCs (CLK none, CMD and DAT up). The 32.768 kHz sleep
   clock (GPCLK2 on GPIO 43, WIFI_CLK) is start.elf's job on every board; the kernel logs its
   state and only programs it on a Zero when it is not running.

31. **Black screen on the first try of the fix (17 November, 08:15).** The console stopped in the
   middle of a heartbeat line and the screen went black for good, kernel still running. The
   VideoCore mailbox has one reply FIFO for every caller: `support_rpi.c` (CPU0 and CPU2, via
   FBReq) and the WiFi module on CPU1 (`mbox_tag_`). Emu68's receive loop matched only the
   channel. The 68k's RESET at the top of the ROM remakes the VideoCore buffer
   (`psmac_display_reinit`) at the same moment the WiFi start asks the firmware for the board
   revision: CPU0 took the WiFi's reply, read FBReq before the firmware had filled it (base
   64, pitch 0, so the old buffer was kept and cleared) and the firmware, answering the real
   request a moment later, moved the scan-out to a fresh buffer nobody drew into. One spinlock
   (`vc_mbox_lock`) is now held from send to receive by both users, and both match the reply by
   its buffer address as well as the channel. The heartbeat's WiFi line also read the board
   before it existed (`U(0)` from a null base): now "no board yet".

32. **Still no answer to CMD5 with the pulls right (17 November, 08:45).** The second 3B run
   confirmed the rest of the path: board type 08, WL_ON through the expander, the sleep clock
   running (CM_GP2CTL 0x291, CM_GP2DIV 0x249f00: the oscillator divided by 585.9375, 32.768 kHz),
   the Arasan host at 200 MHz, spec 3, and no reply to CMD5. What the Pi 4 never had to think
   about: on a Pi 3 the firmware boots from the SD card through this same Arasan host, routed to
   the card slot on GPIO 48-53 (ALT3, "SD1"); Linux moves the card to the sdhost controller
   (ALT0) before it gives the Arasan to the WiFi. Left as the firmware leaves it, selecting ALT3
   on GPIO 34-39 as well puts the card and the WiFi chip on the same host at once. `sdh_pins()`
   now returns GPIO 48-53 to inputs on the older SoCs first (the kernel does not read the card
   after boot: everything comes from the initramfs), and the CMD5 failure line carries the
   host's status, interrupt and control words for the next photo.

33. **The 3B's WiFi chip answers (17 November, 09:15).** With the card slot detached from the
   Arasan (its six pins had been on ALT3, "functions were 3ffff"), the same boot went: SDIO card
   with 2 functions, OCR a0ffff00, 4-bit bus at 25 MHz, chip a9a6 rev 1, "Cortex-M3 + SOCRAM,
   RAM 512 KB at 0, 7 cores, PMU rev 24", firmware and NVRAM loaded in 94 ms, firmware running
   after 97 ms, the chip's MAC address and the firmware banner (wl0 7.45.98, July 2021). That is
   the CM3/SOCRAM chip path of item 24 running on real silicon for the first time, and the whole
   Alice68 WiFi module running on a Pi 3 for the first time. Nothing on the Mac side uses it yet;
   joining a network is `wifi.ssid= wifi.psk= wifi.country=` in cmdline.txt.

34. **Joined a network (17 November, 09:40).** With `wifi.ssid= wifi.psk= wifi.country=AU` in
   cmdline.txt the 3B scanned (8 networks), found the office network at -50 dBm on channel 1
   (WPA2-PSK), derived the key from the password in 29 ms, authenticated and associated with
   status 0, finished the WPA handshake and reported "connected". The radio side of the Pi 3
   WiFi is complete; what remains for the Macintosh is a driver for the slot 9 network board
   (the Amiga side has one, the Mac side has none yet).

35. **The solo board: System 7 on a Pi with nothing behind it (17 November, 10:30-12:30).** With
   the WiFi up and the PiStorm board still in the post, the user asked for a disk image on the
   card that boots and brings up the second screen. That means the kernel has to be the logic
   board: `mac.board=solo` (psmac_board_solo.c, 700 lines) models the four chips the SE layer
   forwards to the real SE, in the IIci's address map the ROM uses: a 6522 (ports, both timers at
   783.36 kHz, the shift register; the 60.15 Hz vertical blank on CA1 and the clock chip's
   one-second tick on CA2), the clock/PRAM chip on port B bits 0-2 after MAME's macrtc.cpp (256
   bytes of PRAM seeded from the testbed IIci's rtc file, `psmac_pram_default.h`), the ADB
   transceiver state machine after macadb.cpp with no devices (every Talk ends the way an empty
   bus does), a Z8530 register file, an IWM whose sense lines say "no drive", and an NCR 5380 as
   the initiator sees it with a direct-access SCSI target per disk image (INQUIRY, READ/WRITE 6
   and 10, READ CAPACITY, MODE SENSE pages 1/3/4/8 and Apple's $30, REQUEST SENSE). The RBV, ASC
   and VDAC stay the SE layer's. Disk images (`*.img`, `*.hda`, `*.image`, `*.hfv`) come from the
   container, in the copy start.c makes on the heap, and are written there, so changes last until
   the power goes; the testbed takes host files (`mac.scsi0=` through semihosting without the
   bridge, `mac.semihost=1`). `tools/run-solo.sh` runs it under QEMU alone, no MAME, with
   screenshots through the QEMU monitor. Three things stood between the first boot and the Finder:
   - The first run reached "Welcome to Macintosh" in 90 s and then took a second per disk block.
     The ROM's SCSI Manager enables the RBV's flag bit 3 (the 5380's interrupt) and waits for the
     level-2 interrupt at the end of every transfer, falling back to a timeout. The chip's IRQ
     (set on a phase change during pseudo-DMA, on bus reset and on loss of BSY with monitor-BSY
     on) now drives that flag, level-sensitive.
   - With that fixed, the boot stopped in an extension at the same place every time, spinning on a
     flag that an interrupt would clear: the LAP Manager opening LocalTalk on SCC channel B (the
     solo report's SCC dump showed channel B in SDLC mode with NRZI and transmit interrupts
     enabled: 6,703 register writes). The testbed's PRAM had AppleTalk active on the printer port
     (SPConfig $01); the solo default has both ports async ($22, Basilisk II's default) and
     AppleTalk off. A real SCC model with interrupts would lift this; nothing on the bench needs it.
   - The plain System 7.1 image (`sys710.chd`) is not bootable at all (the ROM reads 152 blocks
     and shows the blinking question mark); `sys710pi.image` is. Not a solo problem.
   System 7.1 then boots from the image to the Finder on the second screen in about 100 s under
   QEMU, with PiDisk, PiMach and the PiPing startup item running (`docs/img/solo-finder.png`).
   No keyboard or mouse yet: the ADB bus is empty until the Pi has input devices to put on it.

36. **System 7 on the Pi 3B alone, pinging the router over the WiFi (17 November, 21:00 local).**
   The first hardware boot of the solo board ended in the blinking question mark: the Pi firmware
   puts a `followkernel` initramfs right behind the kernel, where a 1 MB container never reached
   anything but a 101 MB one lay across the kernel's early tables, and the image came out
   corrupted. `initramfs aurora68.cpio 0x10000000` in config.txt (now the release default) fixed
   it, and the boot then matched the QEMU log command for command. Two more things for the
   network: MacTCP's Ethernet link layer takes the first network card the Slot Manager lists, and
   the standard declaration ROM lists the wired one first, which a Pi 3 does not have, so
   `aurora68-wifi.declrom` (psmac_wifi_video: screen, PiDisk, input, WiFi, no wired card) is the
   one for the bench; and PiPing's peer address is now a Makefile parameter (`make PEER=`),
   with `tools/mac/mactcpcfg.py` setting the image's MacTCP to the user's subnet. Result: the
   Finder on the HDMI monitor, PiPing with "My address: 192.168.0.77" and three replies from the
   router in 16-32 ticks (`docs/img/solo-pi3b-piping.webp`, the user's photo). A Macintosh IIci
   ROM, System 7.1 and MacTCP running on a Raspberry Pi 3B with no Macintosh in sight. Still
   missing on the bench: a mouse and keyboard; the Mac-side input driver and the Pi's Bluetooth
   HID path exist from the Pi 4 work, so the next step is Bluetooth on the Pi 3's PL011.

37. **Bluetooth for the bench (17 November, 22:30).** The Alice68 Bluetooth host (bthost.c,
   btle.c: Classic and LE HID, written for the Pi 4) gets its Pi 3 specifics in bt_pi.c: BT_ON
   by board type (expander line 0 on the 3B/3B+/3A+/4/CM4, SoC GPIO 45 on the Zero W, 42 on the
   Zero 2 W), pulls through GPPUD on the BCM2837, and the one-PL011 problem: the kernel's log is
   on the PL011 and the Bluetooth half of the WiFi chip hangs off the same UART (GPIO 30-33), so
   `psmac_console_miniuart()` moves the log to the mini UART on GPIO 14/15 the moment the module
   takes the PL011. Pairing needed a pointer (PiBlue is a Mac application); `bt.pair=1` scans
   and pairs with the first keyboard or mouse in pairing mode, repeating every 20 s until one is
   connected, prints the passkey for a keyboard, and prints every paired device as the `bt.dev=`
   word for cmdline.txt. Built and smoke-tested under QEMU (no chip there: the module fails
   cleanly and the Mac still boots); the first real test waits for the Pi on the desk.
   First real test on the 3B: "the chip does not answer (command 0c03)". The 3B's Bluetooth UART
   has TX and RX only: its device tree's uart0_pins is GPIO 32/33, and Raspberry Pi OS's btuart
   runs it "noflow" at 921600 (the 3B+ and 3A+ are the same; the Pi 4 and the two Zeros wire
   CTS/RTS on GPIO 30/31). With CTS flow control on and nothing driving CTS, the PL011 held the
   first HCI_Reset in its FIFO for ever. Flow control is now chosen by board type, and only
   GPIO 32/33 are switched to the UART where 30/31 are not wired.
   Then an LE mouse (report ID 3 mouse plus keyboard reports, 297-byte Report Map, no boot
   characteristics) paired with `bt.pair=1`, reconnected from its `bt.dev=` word, and delivered
   its reports: the heartbeat counted 52 notifications and the Mac's input ring took 50 of them
   (18 November, 08:28). The interim "no keyboard or mouse reports found" and "reports 0" were
   a first connection before the Report Map handling settled and a mouse not yet moved; the
   heartbeat's LE line (stage, characteristics, map head, ATT error, frames since up) is what
   told them apart and stays. Still open: the pairing has to be copied from the screen into
   cmdline.txt by hand until the kernel can write the card.

38. **The card writer (18 November).** The bench needed two things kept across a power cycle:
   Bluetooth pairings (until now copied by hand from the screen into cmdline.txt) and what the
   Mac wrote to its disk image. psmac_card.c drives the boot card through the BCM2835's sdhost
   controller on GPIO 48-53 (ALT0), the split Linux uses on a Pi 3 (the Arasan is the WiFi's on
   34-39; sdio.c now only takes 48-53 off the Arasan when they are still ALT3, and every GPFSEL
   read-modify-write from the WiFi, Bluetooth, console and card code goes under one lock,
   `psmac_gpfsel_lock`, since they run on different cores). Register layout and reset sequence
   after Linux's bcm2835-sdhost; SD init per the Simplified Specification; single-block PIO
   reads and writes, the write's programming time polled across passes of core 3's loop so the
   Bluetooth UART beside it never waits. A FAT16/FAT32 layer that never moves or grows anything
   but its own file: `pairings.txt` (created in one cluster of the root directory, rewritten in
   place; bt_pi.c reads it after cmdline.txt's words and hands every change of the paired list
   back), and in-place sector writes into `aurora68.cpio`. cpio aligns file data to 4 bytes, so
   the image's blocks straddle card sectors: whole sectors are written from the container in
   memory, whose bytes around the image are the unchanged cpio headers. The container is only
   written after its size and first sector match the loaded copy. Tested under QEMU, whose GPIO
   model moves the SD card to the sdhost when 48-53 go to ALT0 (`tools/run-solo.sh` with
   `CARD=`): 99 KB written back after a System 7.1 boot, the extracted container parses with all
   changes inside the image, fsck.vfat is clean, the next boot from it reaches the Finder, and
   Bluetooth loads the pairing from the card.

39. **PiLog, C on the Mac, and the modifier keys (18 November).** The bench wanted the kernel's
   log on the Mac's own screen once it has booted. The kernel now copies every log character
   into a 64 KiB ring in the card window at 0x60000 (`psmb.h`, struct psmb_log; `psmac_bus.c`
   keeps what came before the window existed and copies it in when the window is made).
   `mac/pilog.c` shows it in a window that moves, resizes, zooms and scrolls. It follows new
   lines at the bottom, sleeps in WaitNextEvent between looks at the ring's head, and filters
   by part (Kernel, Mac, WiFi, Bluetooth, Network, Card; Option-click for one part alone). The
   image starts it from Startup Items. PiLog is the first Mac program in C: `mac/c` is a kit that
   turns m68k-linux-gnu-gcc output into an application without Apple headers. It has Toolbox
   glue generated from a one-line-per-call table, a self-relocating startup, and an ELF-to-CODE
   packager (`mac/c/README.md`). The first build hung at NewWindow: GCC's m68k ABI takes a
   pointer result from A0, and the glue left it only in D0. Testing the filter's Option-click
   with a new testbed script (`mac.inputclick=SECONDS,X,Y[,o]`) found a bug in `.PiInput`
   that predates PiLog. It kept KeyMap as if it were little-endian longwords (byte (k >> 3) ^ 3).
   The ROM's `_PostEvent` (IIci ROM 0xB406) builds an event's modifiers from the word at
   KeyMap+6 rotated left by one, i.e. code k at byte k >> 3, bit k & 7. So Command, Shift,
   Option and Control from a USB or Bluetooth keyboard never reached an event, and GetKeys saw
   every key in the wrong place. Fixed in both places, and the Option-click then worked.

40. **USB keyboards and mice on the Pi 3 (18 November).** The Pi 3's USB is a Synopsys DWC2
   controller (0x3F980000) with the LAN9514 hub behind its one port, not the Pi 4's xHCI, so
   Alice68's USB board did not apply. Alice68 has a second, smaller USB host for exactly this:
   `frf_usb/native`. It brings the DWC2 up as a host, resets the root port, enumerates the root
   device and follows a hub port by port. A full- or low-speed device behind a high-speed hub
   gets split transactions. The host takes the first HID boot keyboard and the first boot mouse
   and polls their interrupt endpoints. Nothing else on the bus is touched, so keyboard and mouse
   stay apart from any later USB stack, as in Alice68. Its three files are copied verbatim into
   `src/alice/usb/`. `src/psmac/psmac_usb.c` is the Pi 3 glue:
   - the controller's power (the firmware's SET_POWER_STATE, device 3, retried while the WiFi
     holds the mailbox);
   - its registers, byte-swapped for the big-endian kernel;
   - a transport;
   - a place in core 3's loop: enumeration at start, one poll a millisecond, and a look at the
     hub's ports every two seconds. A plugged or unplugged device starts a fresh enumeration,
     with every key released first.

   Reports go where the Bluetooth host's go: `frf_native_usb_keyboard_boot_report` and
   `aga_virtual_mouse_update`, into the input ring `.PiInput` reads.

   Alice68's transport moves data through the channel FIFOs. QEMU's DWC2 model has no FIFO mode
   (it is DMA only), so the glue adds a DMA transport behind the same one-packet interface:
   - the bounce buffer goes through the VideoCore's 0xC0000000 alias, with the cache cleaned and
     invalidated around it;
   - the same start-split, complete-split and NYET steps;
   - the same return codes.

   It is the default. `usb=pio` selects Alice68's own transport, compiled unchanged under other
   names (CMakeLists.txt renames its three functions); `usb=off` leaves the controller alone.

   Two testbed findings:
   - QEMU's model reports no high-speed PHY in GHWCFG2 (the BCM2837 reports UTMI+), which Alice68's
     init refuses. The glue reads the field as the chip's value.
   - QEMU's usb-hub is full speed, so no translator is behind it. The glue sends split
     transactions only when the root port runs at high speed, as the Pi's LAN9514 does.

   With `-device usb-kbd -device usb-mouse` (QEMU_EXTRA in `tools/run-solo.sh`), the log says
   `[USB] start rc=0: 1 keyboard, 1 mouse (hub ports 8 ...)`. The monitor's `mouse_move 20 12`,
   sent eight times, moved the Mac's cursor by exactly (160, 96), and the monitor's keys quit
   PiPing, made a new folder (Command-N) and typed its name. Not yet tested on hardware: the
   split path behind the real LAN9514, and the FIFO transport.

41. **Restart, the CPU type, and sound (18 November, afternoon).** Four reports from the user's
   Pi 3:
   - *Restart from the Finder gave a Sad Mac, 0000000F 00000033* (system error 51, an
     unserviceable slot interrupt: the code first seen on the SE board, item 30's fs178). The
     68k's RESET reached Emu68's `do_reset` and the motherboard's reset line, but not the
     virtual card. `.PiInput`'s ring stayed "attached", the Ethernet driver's version stayed in
     the board header and the video driver's VBL stayed on. The first mouse movement during
     the restart raised the slot line before any driver of the new session had a handler in.
     `ps_send_reset` now calls `psmac_card_reset` (`alice_psmac.c`), which turns those three
     off and resets the network board's session, as a NuBus card's /RESET would. In QEMU, Restart
     chosen with the mouse moving continuously comes back to the Finder.
   - *Speedometer said 68020.* The IIci ROM tells a 68030 from a 68020 by writing $2809 to CACR
     and looking for the write-allocate bit (13) in what comes back (ROM 0x408007C8). A 68040's
     CACR has no such bit, so CPUFlag ($12F) said 2, and Gestalt and every program agreed.
     The PSMAC build's `check_cacr` keeps the 68030's bits readable (WA, DBE, FD, ED, IBE, FI,
     EI; the clear strobes read 0), the ROM records a 68030 and takes its 68030 paths, which
     are the ones it was written for and the ones the MMU shim already speaks. Speedometer:
     "MC68030, MC68030 MMU". The FPU it reports as absent: next.
   - *Speedometer froze at the end of its tests, Lemmings froze.* The heartbeat showed the 68k
     at interrupt level 2 in the Sound Manager's ASC feeder, which writes both FIFOs until the
     status register ($50F14804) says full. That runs from the main screen's VBL task, and the
     main screen here is our card's. The ASC stand-in (`psmac_board_se.c`) always said "half
     empty, never full", so every tick wrote the whole request, three trapped accesses per byte:
     seconds per sixtieth of a second. The FIFOs now fill with each write and drain at the chip's
     22257 samples per second, half empty below 512, full at 1024. Run ALL Tests finishes ("The
     tests are done!", `docs/img/speedometer-all-tests.png`; in QEMU, Performance Rating 198,
     65217 Dhrystones/s), Speedometer quits to the Finder.
   - *The USB keyboard needed a replug at power-on.* The replug working is the first sign
     that the split transactions behind the real LAN9514 work. The enumeration at boot caught a
     device that was not ready, and a device that fails enumeration makes no port change.
     `psmac_usb.c` now tries again (four times, six seconds apart) while a keyboard or mouse is
     missing, and enumerates again when a device's polls have all failed for two seconds.
   - *Lemmings* reaches its title screen with its music and plays its first level
     (`docs/img/lemmings-playing.png`): the freeze was the ASC.

42. **Word and self-modifying code (18 November).** The user's Word 5.1 showed the spinning
   watch for ever. The image here has Word 4.0, which stopped at once with "bad F-Line
   instruction". The kernel log had one illegal instruction first ("Undefined Line0 000e",
   vector 4 at $00EAE12E) and then F-line traps at a nonsense PC. Word's trap glue is
   self-modifying: `lea (pc,$1E),a1; move.w (a0)+,(a1)` writes a trap word into an instruction
   28 bytes ahead, which then runs in the same straight run of code. Emu68 had translated the
   run as one block while the slot still held its $0000 placeholder, so it decoded
   `0000 45EE` as an ORI with an immediate operand and then `000E`. On a 68030 it works because
   the trap dispatcher's cache flush leaves the slot uncached. The translator (PSMAC build)
   now ends a block before any address that a LEA or PEA (d16,PC) points at up to 256 bytes
   ahead, so a patched instruction is translated when execution reaches it. Word 4.0 opens a
   document and takes typing (`docs/img/word4-typing.png`). Word 5.1 is the same family; to be
   checked by the user. The main keyboard's '.' types a period in Word here. The numeric
   keypad's '.' is Word's own menu key.

43. **AppleTalk on the Pi alone, and cmdline.txt from the Mac (18 November).** The user's
   Network control panel froze the Pi. With AppleTalk switched on in the Chooser, the testbed
   stopped at "Welcome to Macintosh" instead, in LocalTalk's transmit coroutine
   (`tst.b 1546(a2); bne` until a flag the transmitter's interrupt clears). The solo board's
   SCC was a register file with no transmitter: nothing ever underran, nothing ever
   interrupted. It now has one that sends nowhere at once:
   - each data write empties the buffer and, with transmit interrupts on, sets Tx IP;
   - 50 us later the transmitter underruns and the EOM latch rises (external/status IP with
     WR15 bit 6);
   - WR0's reset commands clear them; RR3 shows them, and RR2 read through channel B gives the
     vector modified by the highest;
   - the line goes to level 4 while WR9's MIE is set;
   - in SDLC mode RR0 says "hunt" (no frame arriving).

   With nobody answering its address claims, LocalTalk takes a node and carries on. The boot
   reaches the Finder with AppleTalk active, and the Network control panel opens and lists
   LocalTalk Built-in (`docs/img/network-cp-localtalk.png`). `mac.appletalk=1` presets
   AppleTalk on in PRAM, which the solo board seeds from defaults at every power-on.

   For the WiFi menu (item 44): `PSMB_INFO_SETOPT` hands the kernel an edit list for
   cmdline.txt in Alice68's form ("-NAME", "+NAME=VALUE"). The card writer applies it:
   - only the named options change, and every other word of the line is kept;
   - quoted values stay one word;
   - the result is written only if it fits the file's first cluster, then read back.

   `PSMB_INFO_OPTSTATE` reports pending, saved or failed. The edit list is not logged, since it
   carries the WiFi password.

44. **The WiFi menu (18 November).** The user asked for a WiFi menu at the right of the menu bar,
   like today's Macs: discover and join networks, and keep the choice in cmdline.txt.
   `mac/wifimenu` is an INIT in C (the mac/c kit; `tools/mac/elf2init.py` packs it, and its entry
   copies itself into the system heap and relocates there).
   - _DrawMenuBar is patched to draw a 16 x 12 fan left of the Help menu: solid arcs for the
     signal, faint ones beyond it, hollow when off.
   - Between events (jGNEFilter) it looks at unit 0 every second and redraws when the picture
     changes.
   - A press on the icon pops up a menu: the state, Turn Wi-Fi On/Off, the scanned networks
     (signal dots, "(open)", a tick on the one in use), Look for Networks, Disconnect, and Forget
     the Network Saved on the Pi.
   - A secured network asks for its password in a dialog with "Remember this network", ticked by
     default. The join goes through unit 0's command box as PiWiFi's does. Once the unit reports
     CONNECTED, `PSMB_INFO_SETOPT` writes `wifi.ssid=` / `wifi.psk=` into cmdline.txt (item 43).

   The first version patched _MenuSelect and answered the press there without calling the real
   MenuSelect. The Process Manager, whose own MenuSelect patch sits above an INIT's, then worked
   on menu state nobody had set up. It wrote 32 bytes over low memory (exception vectors $48-$60,
   and the OS trap table at $76A-$789, the _PPC trap among them), and the Finder died later with
   "bad F-Line instruction" when the Edition Manager's idle filter called _PPC. Diffing low
   memory around one press, then probing the trap entry after each step of the handler, showed
   the damage came after the handler returned. The press is now taken from the event stream
   instead: the filter turns it into a null event and returns false, and the Menu Manager never
   sees it.

   Tested in QEMU with `mac.wifisim=` and an SD card image (`CARD=`): the scan list, the password
   dialog, the join, a solid icon once connected, and cmdline.txt on the card, one line, the old
   options kept and `wifi.ssid="Aurora68" wifi.psk="pistorm68"` added
   (`docs/img/wifi-menu.png`, `docs/img/wifi-menu-password.png`).

   Two corrections, as the user asked that Mac programs follow the Human Interface Guidelines
   (1992):
   - The menu stood a full item below the menu bar. PopUpMenuSelect's MDEF found the frame of a
     menu whose first item was at MBarHeight + 1 touching the bar, and moved it down by an item.
     At MBarHeight + 2 it hangs from the bar.
   - The password dialog now has the default button's heavy rounded outline (a user item). A
     ModalDialog filter makes Return and Enter Join, Escape and Command-period Cancel, with the
     button flashing. The filter shows a bullet for each key typed and keeps the password itself.

45. **mDNS on the Mac, and PC keyboards (18 November).** The user's `ping macse.local` got no
   answer. Riptide's mDNS responder starts off, and the Amiga glue turns it on, but the Mac
   driver never did. Riptide now turns it on unless riptide.conf says `mdns off` (riptide
   a6ca4e4), and without a `hostname` line it takes the Macintosh Name from Sharing Setup
   ('STR ' -16413), "macintosh" when that is empty. `tools/pinet.py` learned `PINET_MDNS=NAME`:
   an mDNS query every ten seconds from the Mac's own subnet. With the Riptide image it logs
   `mDNS answer from 192.168.0.77: macintosh.local A 192.168.0.77`. For `macse.local`, put
   `hostname macse` in riptide.conf or name the Mac in Sharing Setup.
   PC keyboards: Apple's mapping stays the default (Windows = Command, Alt = Option);
   `mac.altcmd=1` swaps them by position.
46. **"No FPU" (18 November).** Speedometer said "No FPU", and so did Gestalt for every program.
   The FPU was found at start-up: HWCfgFlags ($B22) read $FC00 in the testbed, bit 12 (hwCbFPU)
   set. What failed is Gestalt's 'fpu ' (IIci ROM 0x40816600): it does an FSAVE and reads the
   frame's first word, $1F18 or $3F18 a 68881, $1F38 or $3F38 a 68882, anything else
   gestaltUnknownErr (-5550). Emu68 writes the 68040's idle frame, $41000000. With the CPU
   presented as a 68030 since item 41, a 68882 is what the ROM expects beside it, so the PSMAC
   build's FSAVE now writes a 68882 idle frame: $1F380000 and 56 bytes (`M68k_LINEF.c`; -(An)
   gets all 60 bytes, as every FSAVE in the ROM and System uses it, other modes the format long).
   FRESTORE (An)+ steps over a frame by its size byte (upstream knew only the 68881's $18).
   Speedometer's System Information: "FPU: MC68882" (`docs/img/speedometer-fpu-68882.png`).

47. **AppleTalk over Ethernet, and an AppleShare server on the wire (18 November).** The user
   wanted AppleTalk over Ethernet only, and asked whether Lagoon (the user's network-share
   program, which has a Mac port) could bring its own EtherTalk, since System 7.1 has none.
   Lagoon now does (its `src/mac/ethertalk`, an 'adev'/'atlk' pair called "Lagoon EtherTalk"),
   and the testbed was taught to talk back:
   - `mac.xpram=ADDR:HEX[,ADDR:HEX]` on the solo board presets extended PRAM. The AppleTalk
     connection is the long at $E0 (the Network control panel and the LAP Manager read and
     write it there): `mac.xpram=e0:098100a8` means slot 9, sResource $81 (the Ethernet unit),
     connection 168 (Lagoon's), so AppleTalk starts on it at boot without a trip through the
     control panel.
   - `tools/pinet.py` names AppleTalk Phase 2 frames (802.3 with 802.2 SNAP): AARP requests,
     responses and probes with their addresses, DDP headers, NBP lookups with their tuples,
     ZIP, RTMP. With `PINET_ATALK=NAME` it is a node as well, number 104 on whatever network the
     Mac uses: it answers AARP for that address, NBP lookups for NAME:AFPServer, ASP GetStatus
     (a server information block: AFP 2.1, guest access only), and sends the Mac an AppleTalk
     Echo request every ten seconds.

   What the runs showed, in order. The first boot with the connection in PRAM loaded Lagoon's
   'atlk' and opened `.ENET`, but .MPP wrote short-header datagrams to node $FF only: it had
   taken the link for a non-extended one, because the 'atlk' compared the whole of D0 when .MPP
   sets only its low word. With that fixed, the log showed nine AARP probes for 65375.1 (a node
   in the startup range), ZIP GetNetInfo with nobody answering, and NBP confirmations of the
   Mac's own name. Choosing LocalTalk in the Network control panel and then Lagoon again went
   through AClose, AShutDown, AInstall, AOpen and new probes.

   Datagrams going up took three more steps. At first .MPP discarded every one at once. A dump
   of the LAP Manager's resident code showed why: its LRdDispatch is a jump through 1052(A2)
   into .MPP, and on an extended network that routine compares the destination in the Read
   Header Area before reading anything, so it wants the whole 13-byte DDP header there, not
   LocalTalk's five bytes. With the header in place the Chooser's NBP replies reached their
   socket but listed nothing, and the Echo replies went to 65496.0:0. .MPP's echo responder keeps
   its place in D2 across ReadRest, and the 'atlk's ReadRest had used D2 as a counter. After that
   the Echo replies came back unicast to the peer's Ethernet address, and the Chooser's
   AppleShare panel listed "Lagoon Test". Choosing it sent ASP GetStatus, and the AppleShare
   client showed its login dialog ("Connect ... as: Guest"). The LAP Manager's 802.2 dispatcher
   leaves the frame's header behind A3 with the source address at -16(A3), which the 'atlk'
   now uses to learn its neighbours' addresses. Logging in is next: the peer does not answer
   ASP OpenSession yet.

48. **Speedometer locked up again: a stale interrupt level on the solo board (18-19 November).**
   The user's Pi 3B on the bench (solo board) "locked up again" in Speedometer, then the FPU tests
   "seem to have locked up the system although mouse still moves", and later "came back". (The card
   first held release 0.7, from before item 41's fixes; the later reports are from 0.10.)
   What the testbed showed, with the 0.10 kernel and the image item 41 was proved on:
   - Run ALL Tests ended in the colour benchmarks with "Sorry, a system error occurred. Finder: bad
     F-Line instruction". The log had an illegal instruction ($000D) at $01FD91C2, then a jump to
     $81000040. Before the crash the colour tests had slowed to two and three times their usual
     times.
   - A second run, the colour benchmarks alone, finished, and the Mac then froze with the pointer
     still moving. The heartbeat had the 68k in a loop at $6062E (a word-break routine, the byte
     loop `move.b (a2)+,d0; jsr $40822850; dbeq d1`) with A2 = $66625C18, a pointer nobody
     would make.

   The words at $01FD91C2 were not code but stack, the same 44 bytes over and over: a level-1
   interrupt frame (SR $2000, PC $000245E4, vector $64), the handler's MOVEM of D0-D3/A0-A3, and a
   return address into the handler ($40809B84). After the freeze a dump of the whole 32 MB (QEMU's
   `pmemsave`) found 1,595 such frames in a row below Speedometer's stack, 70 KB of them, reaching
   down into its heap: that was A2.

   The ROM's level-1 and level-2 handler ($40809B60), on its way back to level 0 with a deferred
   task queued, calls the Deferred Task Manager through $6E4. System 7.1 patches that vector: the
   patch (here at $245DA) calls the ROM's dispatcher and then does `andi #$F8FF,sr; rts`, so the
   interrupt mask is cleared two instructions before the handler's own MOVEM and RTE. On a 68030 an
   interrupt taken there is a new one, and rare. Here it was the old one. The solo board's VIA, SCC,
   SCSI chip and RBV are modelled in the kernel, and the level the JIT sees (INTF.IPL) was worked out
   again only by the service core's poll, once a millisecond. After the handler had cleared the VIA's
   flag the level stayed up for up to a millisecond; the ANDI let it in again; the nested handler
   found nothing to do, called the Deferred Task Manager again (busy, so it returned at once),
   cleared the mask again, and so on, 44 bytes deeper each time, until the poll caught up or the
   stack ran out.

   The fix (`psmac_board_solo.c`): every access to a modelled chip sets the level the chips now drive
   before it returns, as a real VIA drops its interrupt output the moment its flag is cleared. The
   RBV's accesses (`psmac_board_se.c`) do the same. The access and the service core's poll both do it
   under the board's lock, so neither can store a level the other has just made stale. The IIci and
   SE boards were not affected: there each bus cycle's reply carries the motherboard's level.

   Afterwards, in the solo testbed:
   - Run ALL Tests finishes ("The tests are done!") on item 41's image
     (`docs/img/speedometer-all-tests-fpu.png`) and on the full test image with every extension,
     the network attached and the WiFi module on (`docs/img/speedometer-all-tests-full-image.png`).
     Speedometer then quits to the desktop.
   - A dump of memory after Run ALL Tests on the full image holds no nested frames at all.

   The FPU tests, and the zeros. Speedometer's FPU tests use the 68882 directly (FADD, FMUL, FSIN,
   FCOS, FATAN, FETOX, FLOGN, FSQRT, FMOVEM), and every one of them runs on Emu68's native path: no
   "not implemented" lines in any run. The three FPU tests take a few seconds in QEMU
   (`docs/img/speedometer-fpu-tests.png`), and 100 iterations of each about 20 seconds, most of it
   Speedometer drawing between iterations. Speedometer times each iteration with Ticks ($16A,
   sixtieths of a second), as all its tests: the tick count before, the test, the tick count after,
   the differences added up and divided by the iterations in whole ticks. `mac.peek=16a,4`
   showed Ticks advancing at 60 a second all through the tests. In QEMU the FPU Fast Fourier takes
   one tick or none (0.017 or 0.000 s) and the FPU Whetstone one or two. A test that finishes
   within one tick measures as no time at all: Speedometer then shows 0.000, or, where it divides
   by that time, 2147483.647 (2^31/1000), the figure the user saw for the FPU Fast Fourier. On the Pi,
   faster than QEMU, more tests fall under one tick. The figures are Speedometer's resolution, not a
   timer that stopped; the 68030 Macs Speedometer was written for took seconds over the same work.
   More iterations do not help: with 100 of each, the Fast Fourier still read 0.000 and the
   Whetstone 2147483.647, because the sum of whole ticks is divided by the iterations in whole
   ticks.

   The processor, checked while Speedometer was up: CPUFlag ($12F) is 3 (68030); MMUType ($CB1) is
   4, which the ROM's numbering makes Gestalt's 'mmu ' 3, a 68030 MMU (Speedometer's own glue for
   older Systems subtracts one the same way); HWCfgFlags ($B22) $FC00 has the FPU bit. Speedometer:
   "MC68030, MC68882, MC68030 MMU". The user's "020" came from 0.7.

49. **Both network cards on one slot-9 card: the Pi 3's wired port, Riptide on two interfaces
   (19 November).** The baseline first, confirmed by the user on the real Pi 3B (solo board, a
   test build of e5ff17d): 1920 by 1200 works, and the WiFi works on the Mac with the wired card
   ($81) hidden. The user then asked for both: "get both wifi and ethernet going and have these
   both active as usable interfaces", on a Pi 3B, a 3B+ and a Pi 4 from one SD card.

   *The Pi 3's wired port.* A Pi 3B's RJ45 socket is a LAN9514: a USB hub (the one the HID host
   already enumerates, address 1) whose port 1 is an Ethernet function with the LAN9512's register
   set (USB 0424:ec00). A 3B+ has a LAN7515: a hub, a second hub on its port 1, and the LAN7800
   (0424:7800) on that one's port 1. `src/psmac/psmac_usbnet.c` (new, MPL-2.0, written from the
   Microchip datasheets; Linux's smsc95xx and lan78xx were read for register names and nothing
   copied) drives both, plus a USB CDC-ECM device, which is what QEMU's `usb-net` is:
   - It shares the DWC2 with the keyboard and mouse. Channel 0 stays psmac_usb.c's; the chips'
     registers (vendor requests $A0/$A1) go through the same `frf_dwc2_pio_packet` from the same
     core-3 loop. Bulk data uses channels 1 (in) and 2 (out) by DMA, started on one turn of the
     loop and looked at on a later one, so nothing waits on the bus. The chips are set to answer an
     empty bulk-in with a zero-length packet (HW_CFG/USB_CFG0 BIR clear), one frame per transfer
     (MEF and burst cap off); the receive buffer is 16 KB and the parser takes several frames per
     transfer anyway (`usbnet_frame.c`, portable, 53 native checks in `make -C mac check`:
     framing of both chips, the multicast hash bits checked against an independent CRC, the PHY
     decoding, the filter).
   - Every wait (lite reset, the PHY's reset, autonegotiation) is a state with a deadline; the
     link is polled every 500 ms with BMSR read in two halves on consecutive turns, so a turn does
     one control transfer for it. When the frames for the Mac's 16 receive slots back up, the chip
     is simply not read until a slot is free (its FIFO holds the rest), as GENET's ring does.
   - A fresh HID enumeration resets the root port and the chip with it: psmac_usb.c now calls
     `psmac_usbnet_bus_reset` first and moves a bus generation on afterwards; the chip is found
     and set up again, and the Mac sees the link go down and up.
   - The multicast filter: the board protocol carries only "promiscuous" and "all multicast"
     (the Mac drivers ask for all multicast when any group is registered), so the hash tables are
     all ones or empty; the hash code exists for when the protocol learns the list.
   - MAC address: the Pi's own, from the firmware (GET_BOARD_MAC_ADDRESS), else the device tree.
   The board decides, from the device tree before the 68k starts (`psmac_board_wired`: ethernet0's
   compatible, else the model): GENET (Pi 4, 400, CM4) stays alice_net.c's, the LAN9514 and LAN7800
   are this file's, the 3A+ and Zero 2 W have none, and only there (or with `eth=off`) is $81 left
   out of the declaration ROM; e5ff17d's hiding is the exception now. A chip that is then not found
   makes unit 1 report kind 0, so the Mac's wired driver fails its Open as with `eth=off`. The 3B+'s
   inner hub is enumerated by this file (address 20), since Alice68's HID host goes one hub deep;
   keyboards on that inner hub's other ports remain unseen, as before.

   *Two drivers, one interrupt flag.* Both network drivers share slot 9's interrupt and the
   network board's single irq flag. Each driver's slot handler cleared the flag and answered "mine"
   if it had been set, so with both open the wired driver took the WiFi's interrupts and the WiFi's
   frames waited for its VBL task, a quarter of a second. mac/enet.s now claims only for frames it
   took from its own ring, or when the other unit's ring is empty (a command or a state change);
   with frames waiting for the other driver it puts the flag back and answers 0. It also answers
   csLinkStatus (230, its own Control call: link, speed, 'A68L') for Riptide's failover.
   `tools/mac/check_offsets.py` now skips the WiFi branch of enet.s, whose unit-0 offsets had made
   `make -C mac check` fail since the WiFi driver was added.

   *Riptide on two interfaces* (Riptide's `mac-port` branch, its docs/MAC.md "Several cards"):
   every catNetwork/typeEtherNet sResource is listed (SGetTypeSRsrc with fAll, SReadDrvrName for its
   name) and opened with OpenSlot on its slot and id: two refnums, two protocol tables (one handler
   entry point per card in drvr.S), two rings. riptide.conf names cards by kind, id or place:
   `interface en0 device=.ENET card=ethernet`, `interface en1 device=.ENET slot=9 id=0x83`. DHCP's
   routes take the interface's metric (wired 10, WiFi 20); the core keeps the same default route
   through two interfaces; a link reported down stops an interface being used.

   *What the testbed showed.* Run 1, QEMU with a `usb-hub`, a `usb-kbd` and `usb-net` (slirp
   behind it) and the simulated WiFi on a second pinet peer (`PINET_NET=69`): "[ETH] CDC-ECM found
   at USB address 3 (0525:a4a2), bulk endpoints in 2 out 2, 64-byte packets", the keyboard polled
   beside it, and on the Mac "en0: 52:54:00:12:34:56 on .Network_EtherNet_PiStorm slot 9 id $81
   (refnum -53, metric 10)", "en1: 02:50:53:57:49:46 on .Network_WiFi_PiStorm slot 9 id $83
   (refnum -54, metric 20)", DHCP bound on both (10.0.2.15 through the USB bulk path from slirp,
   192.168.69.2 from the WiFi's peer), pings out of each, two default routes with metrics 10 and 20
   (`docs/img/system71-riptide-two-cards-usbnet.png`). The HID host's retries (no mouse) reset the
   bus twice; the first try of this run stopped QEMU itself: its DWC2 model keeps retrying a NAKed
   bulk-in after the channel is disabled and asserts when the address has gone with the reset, so
   the bus-reset hook now gives the channel one last SETUP that ends at once. After that the chip
   was found again each time. Run 2, the file bridge as the wired port and the simulated WiFi, both
   peers answering pings to anywhere (`PINET_INTERNET=1`), the wired cable pulled at 160 s and put
   back at 200 s (`mac.netdown=160,200`, new): a ping to 10.9.9.9 running throughout went out of en0,
   then from the next second out of en1 ("en0: link down (the next route takes over)", "MacTCP's
   address is now en1's"), then back out of en0 when the link returned, DHCP confirming the lease;
   of the 309 echoes 124 went wired, 40 over the WiFi and 144 wired again; one was lost, the one
   sent in the second the cable came out (`docs/img/system71-riptide-failback-wired.png`). An
   earlier run with a 100-second outage ended in a system error a moment after the link came back;
   the shorter run did not repeat it, and the cause is not known yet.

   *The WiFi's 80 ms pings.* The user's Pi 3B at 1920 by 1200 pinged its router over the WiFi in
   70 to 86 ms (IPv4 and IPv6), where a home network answers in a few. The testbed's file bridge
   answers within a tick, so the Mac's side is not it. Every echo through either unit is now timed
   in the kernel (`psmac_netprobe.c`): "[NET] echo wifi seq N: took->out .. us, out->back .. us,
   back->mac .. us", and every heartbeat says which part of the service loop's turn took longest
   ("[PSMAC]   service loop: N turns/5 s, longest: mailbox, card, network, USB, display"). The likely
   culprit is the loop itself: the WiFi thread runs once per turn and yields during every SDIO wait
   longer than 200 microseconds and while it wakes a sleeping chip (2.5 ms), and at 1920 by 1200 in
   millions of colours one turn converted the whole picture, 9 MB read, written and flushed, some
   20 ms, on every other 60 Hz tick. The picture is now converted a band of 128 K pixels per turn (a
   millisecond or so on a Pi 3), still at most 30 frames a second. In QEMU the probe showed the
   kernel's part of an echo at 0.5 to 12 ms (TCG timing) on both paths. The real numbers can only
   come from the Pi: the [NET] echo lines and the service-loop line.

   *One card for every board.* The kernel takes the WiFi firmware by the chip's id (and, new, the
   Zero 2 W's own 43436 files by the board) and the Bluetooth firmware by the board (BCM43430A1 on a
   3B, BCM43430B0 on a Zero 2 W, BCM4345C5 on a 400 or CM4, else BCM4345C0), so one container serves
   all of them; `tools/get-firmware.sh` (shipped in the release) fetches the Pi's boot files and
   every board's WiFi and Bluetooth firmware at pinned commits, checks each SHA-256, and prints the
   make-container.py line. The card writer stays Pi 3 only (a Pi 4 writes nothing back, by design
   until EMMC2 is supported), and Bluetooth pairings do not move between boards.

   *Not verified:* the LAN9514 and LAN7800 themselves, on a real Pi 3B and 3B+ (QEMU has neither:
   its raspi3b has no LAN9514, and it has no Pi 4 machine, so the GENET-plus-WiFi Pi 4 was reviewed
   and built, not run); the lan78xx path has not met hardware or an emulation at all. The log lines
   to look for on the Pi: "[ETH] wired port: LAN9514 (smsc95xx) on the USB bus; MAC ...", "[ETH]
   LAN9514 found at USB address 2 (0424:ec00), chip id ec00 rev ...", "[ETH] link up, 100 Mbit/s full
   duplex" (or "no link: is the cable in?"), and every 15 s "[ETH]   LAN9514: running, link 100 full,
   rx N frames ... tx N ...".

   *First results on the Pi, and the fixed delays (19 November, evening).* The user's Pi 3B (test
   set 3, 1df6f2a, solo board, 1920 by 1200 in millions of colours): **the LAN9514 wired port
   works**, the first real proof of `psmac_usbnet.c`. A ping took about 20 ms over the wire and
   still about 80 over the WiFi, to the router and to hosts on the Internet alike: the delay is all
   inside the Pi and the Mac. In the testbed, with the host peer made instant (pinet slept 10 ms per
   loop, which had been most of a testbed ping; it now polls every half millisecond while frames
   flow), the kernel's part of an echo (the Mac's frame taken from the ring, sent, the reply back,
   taken by the Mac) was 0.4 to 2.4 ms on both paths, under QEMU's emulated cores. The Riptide
   Terminal's ping showed the rest: with the Riptide of the afternoon the Mac's side of each echo
   was either about 5 ms or about 16 ms (5.1, 6.0, 7.0, 15.7, 16.5, 16.2, 22.4 ...), the second
   group one tick. A program waiting in Riptide (ping in recv) sits in WaitNextEvent with a sleep of
   one tick; the reply set its sleeper's flag but nothing woke the process, so it ran at the next
   tick. Riptide now calls WakeUpProcess for a waiting program's process when it wakes the sleeper
   (allowed at interrupt time), and the Mac's side became 4.0 to 8.2 ms for most echoes (outliers
   to 19 ms remain, other processes' turns), the floor being QEMU's slow emulation of the 68k; on
   the Pi it should be well under a millisecond. That accounts for most of the wired 20 ms. For the
   WiFi's extra 60 ms the likeliest cause is the radio's power saving: the kernel sets PM 0 before
   joining, but the firmware may take up its own on associating (Linux sets it again after every
   connect), and with PM_FAST the radio dozes between beacons once idle, the access point holding
   each reply until the next beacon. The kernel now reads PM back after the join, sets it to 0 if
   it is not, and logs `[WIFI] power save: PM N after joining ...`. Neither change is proved on the
   Pi yet; the `[NET] echo` lines (out->back is the chip, the air and the router; took->out and
   back->mac the kernel) and the service-loop line will say. The card loader of 1df6f2a reads four
   sectors per turn of the loop (about 170 us); the service-loop line's "card" figure is its share.

50. **Booting fast: the Pi as the SE's processor (19 November).** The user: "when this is dropped
   into a Mac SE with this acting as the CPU it needs to boot super fast to be ready for the Mac."
   From the moment the SE is switched on nothing happens on it until the Pi's firmware has read its
   files, the kernel has set up and the 68k is released, and then the IIci ROM does its own start.
   Nobody had timed any of it.

   *The clock.* `psmac_boot.c` prints one `[BOOT] t=N.NNNs what` line per phase. Each mark reads the
   ARM's generic timer (one instruction, any core); the first time the peripherals are mapped the
   generic timer is tied to the BCM2837's 1 MHz system timer, which the SoC's reset starts and the
   firmware never resets, so on real hardware t counts from power-on and the first line, "kernel
   entry", is the firmware's whole part (boot ROM, bootcode.bin, start.elf, config.txt, the device
   tree, kernel8.img and the initramfs read from the card). Under QEMU the system timer starts with
   QEMU and that line says nothing. The 68k's phases come from the PC the service core already
   samples for its heartbeat: the ROM checksum ($40844690) and the RAM test ($408446BC) as spans
   (first and last sample inside the routine), and from the Mac side the first log line (a
   declaration ROM driver's Open), the first INIT's line and the Finder (CurApName, $910, read ten
   times a second). The first SCSI selection and pseudo-DMA read on the SE board, the solo board's
   first READ and PiDisk's first block are marked where they happen. The JIT does no extra work.

   *Before* (solo board under QEMU, the user's set-up: a 101 MB container with the ROM, the
   declaration ROM and a 96 MB System 7.1 image, 128 MB for the Mac): kernel entry 0.003 s; the
   kernel's copy of the initramfs done 0.84 s; cores started 1.07 s; 68k released 1.19 s; ROM
   checksum 1.22 s; RAM test 8.38-10.54 s; first SCSI read 59.2 s; first INIT 101.9 s; Finder 104.3 s.
   The heartbeats between showed where the rest went:
   - 1.2 s to 8.4 s, PC $40807116: the startup chime, a wavetable loop of 30000 steps of 14 VIA reads
     each, timed by the reads themselves. Every VIA read is a trapped access to the kernel's VIA,
     17 us under QEMU, about 1 us on a Pi 3 and 2 to 3 us through the SE's real VIA. Nothing plays
     the ASC on an SE or a bare Pi: seven seconds of silence in QEMU, half a second to a second on
     hardware.
   - 8.4 s to 10.5 s, the RAM test: moving inversions over 128 MB. It tests the Pi's memory.
   - 14 s to 59 s and again to 100 s, PC $4080786A: the SCSI Manager's selection loop, waiting for
     BSY from six empty SCSI IDs. Its timeout is 250 ms ($62 of its globals, set at $40809554)
     times TimeSCSIDB bus accesses, twice per boot (the Start Manager's scan and the System's).
     About three seconds on hardware with one disk.
   - Three heartbeats at PC $40807A5A: the half second the SCSI Manager waits after resetting the
     bus, counted in TimeDBRA turns of a self-looping dbf. The kernel had given TimeDBRA as 0x7FFF
     (item 14), but since item 27 every such turn reads the system timer once, so the half second
     was 16 million reads: 23 s under QEMU, 1.5 to 3 s on a Pi 3.
   And before the kernel at all, on the hardware: the firmware reads the whole container from the
   card, at 10 to 20 MB/s on a Pi 3 (the firmware's SD speed is documented nowhere; the range is
   that of the card in 4-bit mode at 25 to 50 MHz), five to ten seconds for 101 MB; kernel8.img is
   5.3 MB more. The kernel then copied the 99 MB to the top of RAM (0.84 s under QEMU, about a
   tenth of a second on a Pi 3). And it printed 7 KB of log before the 68k started, at 115200 baud:
   0.6 s on hardware, spent waiting on the UART's FIFO.

   *What changed:*
   - **Disk images on the card** (`psmac_card.c`). An image can be a file of its own in the card's
     root (`MyMac.hda`, any `*.hda`, `*.img`, `*.image`, `*.hfv`, `*.dsk` over a megabyte, not
     `kernel*.img` or macOS's `._` files, or `mac.image=NAME`). Core 3 finds it at the card's first
     look, takes the memory from the kernel's free list (block 0, which psmac_setup_memory carved
     the Mac's RAM from), registers it as the solo board's next SCSI disk or a PiDisk volume, and
     reads it in 16 KB chunks, four sectors per pass of core 3's loop (CMD18, stopped by CMD12:
     about 170 us at 25 MHz, inside the 32-byte FIFO of the Bluetooth UART beside it). A chunk the
     Mac needs first is read first (`psmac_card_need`): from core 0 (the solo board's SCSI) core 3 is
     asked and the access waits, as the Mac would on a disk; from core 3 (PiDisk) it is read there
     and then. Writes need their chunk in memory first, so the loader never overwrites them, and go
     back into the same file through its own extents. The solo board's first SCSI selection waits
     for the card's first look when it has no disk yet. An image in the container still wins.
     The container is then the ROM, the declaration ROM and the WiFi/Bluetooth firmware, about
     1 MB: the firmware's five to ten seconds become a few hundredths.
   - **The ROM patch** (`rom/patches/iici.json`, so also the kernel's in-memory delta and
     make-container.py's): StartTest's call of the RAM test becomes a branch to its return point
     (sizing is a separate routine, $408431C0, and runs as before; the warm-start path of every
     Restart never ran the test; no later test reads what it leaves); the chime's outer count is 1
     instead of 30000; the selection timeout is 10 ms instead of 250 (a SCSI target must answer
     its selection within 200 us, the standard's selection abort time).
   - **TimeDBRA measured** (`psmac_mbox.c`): 4096 reads of the system timer at start give the dbf
     turns per millisecond, so the ROM's TimeDBRA delays last what they say.
   - **The log off the critical path** (`psmac_bus.c`): once the service core's loop runs, kprintf
     puts characters into a 16 KB ring that the loop sends whenever the UART has room; a full ring is
     sent from by the writer, and before the loop (or with `mac.synclog=1`) every character goes out
     at once as before, so a kernel that dies early still says where. A lock keeps the sender and
     Bluetooth's move of the log to the mini UART apart. The service core's heartbeat no longer
     stops the bus for a sixth of a second every five.
   - **The USB start on core 1** (`psmac_usb.c`, `alice_psmac.c`): the controller's power, reset and
     first enumeration, about a second on hardware, held core 3's mailbox, card and display services
     before their loop began. Core 1 had nothing to do.
   - **The ROM's first RESET** no longer asks the firmware for the VideoCore buffer psmac_display_init
     made a moment before and clears 9 MB again (`psmac_display.c`), and on the SE board the RESET
     instruction holds the motherboard's reset line 1 ms and waits 1 ms, not 30 and 10
     (`psmac_gpio.c`; a 68000 holds it 16 us; the power-on pulse keeps its timing).
   - **PiDisk's volume** is announced 5 s after the driver's Open and every 2 s until mounted, not
     first after 60 s (`mac/pidisk.s`), and logs only its first post.
   - **The firmware's part:** `boot_delay=0` in config.txt (some firmware waits a second by
     default; upstream Emu68's PiStorm config.txt says the same), and kernel8.img ships
     gzip-compressed, 1 MB instead of 5.3, which the firmware inflates itself (the config.txt
     documentation: a 64-bit kernel may be a gzip archive, recognised by its first bytes; upstream
     Emu68 ships Emu68-pistorm.gz so to every Pi 3 PiStorm). `disable_splash=1` and, in the SE,
     `gpu_mem=16` with start_cd.elf (the cut-down firmware, a third of the size) are offered as
     options: the first hides the rainbow square that tells a dead card from a dead board (the
     reason the template keeps it), the second does not leave room for the large HDMI screens.
     None of the firmware settings was measured on hardware.

   Not changed, on purpose: Lagoon EtherTalk's ten AARP probes at a fifth of a second (two seconds
   at INIT time when AppleTalk is on Ethernet) are AppleTalk's own rule for claiming an address;
   Riptide's INIT does not wait for DHCP. The kernel's copy of a large container stays: with the
   image on the card there is nothing large to copy. The SCSI bus reset's half second is the
   ROM's and the SE's disks may need it.

   *After*, the same timeline (QEMU, so the absolute times are QEMU's; TCG makes every trapped
   access 10 to 20 times dearer than on a Pi 3):

   | Phase | QEMU before | QEMU after, image in the container (1) | QEMU after, image on the card (2) | Pi 3B before (estimate) | Pi 3B after (estimate) |
   |---|---|---|---|---|---|
   | power-on to kernel entry (firmware) | not modelled | not modelled | not modelled | 7-14 s | 1.6-2.7 s |
   | kernel entry to 68k released | 1.19 s | 1.34 s | 0.36 s | 0.8-1 s | 0.2-0.3 s |
   | 68k released to the first read of the boot disk | 58 s | 23.6 s | 7.0 s | 5-8 s | 0.6-1 s |
   | the Finder (t) | 104.3 s | 48.4 s | 36.8 s | | about 15 s sooner than before |
   | SE board (MAME), first block from the SE's disk | 109.5 s | 35.1 s | | | |
   | SE board (MAME), the Finder | not reached in 300 s | 246.5 s | | | |

   (1) without the measured TimeDBRA: the SCSI Manager's half second after the bus reset still took
   about 20 s of QEMU's time there. (2) the final kernel, TimeDBRA measured (435 turns per ms
   under QEMU, from 0x7FFF); the same run without it took 30.9 s to the first read and 59.3 s to the
   Finder. The Pi 3B column is arithmetic, not measurement. Firmware: bootcode.bin and start.elf about
   1.5 to 2.5 s (a published Pi 3 measurement has 1.25 s to start.elf), plus a second where the
   firmware's boot_delay default is 1, plus kernel8.img (5.3 MB, 0.3-0.5 s at 10-20 MB/s; 1 MB
   gzipped and inflated by the firmware, about 0.1-0.2 s) plus the container (101 MB, 5-10 s; 0.5
   to 1 MB, a few hundredths). Kernel: the 99 MB copy (0.1 s), the log before the service core
   runs (7 KB at 115200 baud, 0.6 s, of which 2.3 KB still goes out synchronously, before core 2
   starts), the VideoCore mailbox. ROM: the chime (420,000 VIA reads, 0.4-1 s), the RAM test of
   128 MB (0.3-0.5 s), two scans of six empty SCSI IDs at 250 ms (3 s), the bus reset's half second
   at 0x7FFF reads per ms (1.5-3 s). With the image on the card the boot disk's blocks come from
   the card while the Mac asks for them, at the card's speed rather than RAM's; QEMU's SD model is
   far slower than a card (0.5 MB/s), and the card's speed on a real Pi 3 is what the user's [BOOT]
   lines will show. The target of under three seconds from power-on to the 68k's first instruction looks
   reachable with the container at a megabyte; that is for the user's Pi to confirm, with the
   first line's t.

   To do on the hardware: the [BOOT] lines from a Pi 3B with the small container and the image on
   the card; whether `gpu_mem=16` with start_cd.elf keeps the SE's HDMI picture; the card loader's
   speed at 25 MHz (50 MHz high speed is a later step if it is the bottleneck).

51. **Parameter RAM kept on the card (19 November).** The user set AppleTalk active in the
   Chooser and chose Lagoon EtherTalk in the Network control panel on the bench (solo board); a
   power-off would have lost both. A real Mac keeps its parameter RAM in a chip with a battery; the
   solo board's clock chip (`psmac_board_solo.c`) started from `psmac_pram_default.h` at every
   power-on. Now the card writer keeps it in `pram.bin` in the card's root, the way it keeps
   `pairings.txt` (`psmac_card.c`): 256 bytes of parameter RAM and then the clock, four bytes of the
   Mac's seconds since 1904, in one cluster created the first time it is written.
   - *Reading.* The card's first look on core 3 reads it. The chip's first command (the ROM's first
     PRAM access, a few milliseconds after the 68k starts now that the RAM test and the chime are
     gone) waits for that look, at most three seconds, then takes the 256 bytes over the defaults,
     the clock if it is later than the default's 17 November, and applies `mac.appletalk=` and
     `mac.xpram=` on top, as before.
   - *Writing.* Every write the chip takes that changes a byte counts as a change. Core 3 hands the
     256 bytes and the clock to the card a second after the last change, and only once the boot is
     over (the Finder seen in CurApName, or three minutes): the ROM and the System write parameter
     RAM while they start, and a power cut in a half-written file should not be the price of a
     boot. `mac.card=ro` and `off` stop the writing (`ro` still reads it).
   - *The clock* goes on from the last save, which is better than 17 November every time but still
     stands still while the Pi is off.

   Solo testbed with the card image (QEMU, `CARD=`): the first boot logs "pram.bin: not on the card
   yet" and "parameter RAM: the defaults", then after the Finder "pram.bin: parameter RAM saved": the
   Mac had changed $01 and $59 and written slot 9's parameter RAM at $46-$48 ('PS', $80). The next
   boot from the same card logs "pram.bin: read" and "parameter RAM from pram.bin on the card (260
   bytes)" before the ROM's first PRAM read.

52. **More than one disk on the Pi alone (19 November).** The user put a second image beside the
   System 7.1 image in the container (RiptideFix.img: 2 MB, Apple-partitioned, the full image's
   Iomega driver, a 4096-block HFS partition) and it never appeared on the desktop. The image is
   sound (hfsutils mounts it; its driver descriptor, map and driver match the full image's byte
   for byte). The new heartbeat line (every disk's counters and the selections per SCSI ID) and a
   command trace showed what happened to it as SCSI ID 1. The ROM selects it, reads its driver
   descriptor and loads the Iomega driver from its driver partition. The driver asks INQUIRY, START
   UNIT, TEST UNIT READY, READ CAPACITY, MODE SENSE and Iomega's vendor command $06 ("non-sense",
   page 2, 22 bytes; the target answered CHECK CONDITION), reads the partition map (blocks 0-4),
   and stops. Nothing ever reads the HFS volume, and the drive is never polled again. For ID 0
   the ROM mounts the startup volume itself, so the same driver looked fine there.
   - The solo target now answers $06 as a Zip drive does: zeros, which the driver reads as "no
     protection" (it takes the protection mode from byte 21 of the 22-byte page and a flag from
     byte 62 of the 63-byte one; found in the driver's code at offsets $BC82 and $AEDE of its
     partition). That changed nothing for ID 1: the driver still never mounts a second drive.
     The answer stays (harmless, and right for the driver), but extra disks no longer depend on it.
   - **The solo board's first disk image is SCSI ID 0, every further one a PiDisk volume**
     (`psmac_board_solo.c`, `psmac_mbox.c`). PiDisk is the slot-9 card's own driver, in the
     declaration ROM: it announces each volume until the File Manager reads it, so it mounts on
     any System with any image. An Apple-partitioned image is served as its first Apple_HFS
     partition (a bare HFS image as it is), on every board. `mac.disks=scsi` keeps every image a
     SCSI disk, as before, for images whose own driver mounts them.
   - **Several images on the card** (`psmac_card.c`): every disk image file in the card's root, in
     directory order (the order they were copied there), up to four, or the names in
     `mac.image=A.hda,B.img`.
   - **A bug that came with it:** PiDisk's write path for an image held in memory had the copy's
     source and destination swapped, so the first write to such a volume stopped core 3 with a store
     to address 0 (and with it the mailbox, the card and the display's VBL). The Finder writes its
     desktop database to a new volume at once, which is how the testbed found it. On the SE board a
     PiDisk volume from the container would have done the same at the first write.

   - **PiDisk waits longer for a block** (`mac/pidisk.s`: 100,000,000 turns instead of 2,000,000,
     well under a second at JIT speed). With both images on the card the volume's first block was
     still coming in from the card when the Finder asked for it; the driver gave up after 2-5 ms,
     tried twice more and said "This disk is unreadable". The loader now also reads the smallest
     image first (the startup disk's blocks still come first, as the Mac asks for them), so a small
     second disk is in memory before the Finder looks.

   Solo testbed with sys710pi-aurora-full.image and RiptideFix.img, both in the container and both as
   files on the card (with the declaration ROM rebuilt for the new PiDisk): "its Apple_HFS
   partition: blocks 491-4586", the Finder at 22 s (container) and 36 s (card, QEMU's slow SD
   model), and "Riptide Fix" on the desktop beside the startup disk in both
   (`docs/img/solo-second-disk-from-card.png`); the Finder's desktop database written to it goes
   back into RiptideFix.img on the card.

53. **A crash record for every bomb; Lagoon's "bad F-Line" was the stale interrupt level (19
   November).** The user's Internet Explorer 4.01, left idle for an hour on the bench (solo board,
   kernel bc44052, Riptide over the WiFi), came back to "Sorry, a system error occurred. 'Internet
   Explorer 4.01' bad F-Line instruction", the error seen before in long sessions (items 42 and 44,
   and Lagoon's docs). The dialog shows a number; the evidence is gone at Restart.

   The crash record (`psmac_crash.c`). Emu68 raises every exception translated code takes in
   `M68K_Exception` (`M68k_ExceptionEntry.c`); that is where it is taken, so the JIT's normal path
   is untouched.
   - *Unexpected exceptions* (bus and address errors, illegal instructions, zero divide, CHK,
     TRAPV, privilege, trace, F-line, coprocessor, format and FPU errors, uninitialised and
     spurious interrupts; not interrupts, TRAP #n or A-line). The registers, the 24 instruction
     words around the PC and the 16 longs at A7 are copied at once. The service core prints a
     block: what and where, the application (CurApName, $910) and its A5, the region the PC is in
     (ROM, the system heap, the application's heap, stack or A5 world, a card's space, other RAM),
     the registers, the code, the stack, and the last 32 PCs it sampled. At most eight blocks per
     power-on, then one-line notes.
   - *_SysError* ($A9C9), picked out of the A-line traps by its trap word (one 16-bit read per
     Toolbox call), for the errors the System or a program raises itself. "Welcome to Macintosh"
     (40) and the alerts from 20000 up are _SysError calls too and are left out. The ROM's own
     exception handlers do not go through the trap: a test program that runs an F-line opcode
     ($FE00, coprocessor 7) brought up "bad F-Line instruction" with no _SysError seen. So the
     exception's block is the record that matters.
   - The recorder is ordinary C. The exception entry is compiled to leave the 68k's registers
     (fixed ARM registers) alone, and C code may change x0-x18, so the call saves those around
     it. The one-line log it replaces called `kprintf` straight from the entry, which could
     change A0-A4 of the program that faulted. That is also why its "words at PC-16" came out as
     garbage.
   - The kernel's log outlives the Mac's restart, and PiLog shows its last 64 KB.

   Tested with that program, CrashTest, in Startup Items on the full test image:

   ```
   [CRASH] F-line (vector 02c) at PC 01f5a606 in "CrashTest", A5 01f9cdf4 (crash record 1 of at most 8)
   [CRASH] the PC is in the application's heap
   [CRASH]   D0-7 ffffffff 11111111 22222222 33333333 00000000 00000000 00000000 00000000
   [CRASH]   A0-7 0006bb44 01f58fa8 00004444 00000000 00000000 01f9cdf4 000001e4 01f9adf0
   [CRASH]   code at PC-16: 243c 2222 2222 263c 3333 3333 45f8 4444 |fe00 4e75 0000 ...
   ```

   The registers the program set (D1-D3, A2) and its two last instructions are there.

   Lagoon's "bad F-Line" in the Finder. On the 0.11 test kernel (e5ff17d, before item 48's fix)
   eight of nine solo-board runs with Lagoon installed ended in the Finder with "bad F-Line
   instruction" within one to three minutes of opening a window. The Lagoon worker's logs show the
   same signature as item 48's Speedometer crash: an illegal or CHK instruction at a PC near the
   top of the 16 MB RAM ($FD652A, $FD7698, $FD859E, $FDDB8E: the Finder's stack, not code), then a
   jump to $81000040. Rerun with their script and images on kernels with item 48's fix (42f15f2,
   and origin/main with the crash record), the disk window opened and watched for three to four
   minutes (four the last time), all three runs were clean, with no exception logged at all:
   - the full Lagoon image;
   - Lagoon EtherTalk alone;
   - the full Lagoon image again.

   It was the stale interrupt level, item 48. Whether the user's idle IE crash is the same is not
   known: their kernel already had the fix. The next one will leave a record.

   Code read from the solo board's disk. While looking for other ways to run stale code, one turned
   up. The translator re-checks RAM blocks (a CRC of their bytes) on their next entry after
   `psmac_icache_epoch` moves. That happens:
   - when the Mac clears the 68030 instruction cache (CACR CI/CEI: System 7.1's BlockMove does it,
     BlockMoveData does not; _HWPriv's FlushInstructionCache does it);
   - after a PiDisk block read;
   - after a SCSI read that goes over the wire to the motherboard.

   The solo board's 5380 is modelled in the kernel and never goes over the wire, so a code resource
   read from the boot disk into memory where other code had run relied on the System clearing the
   cache in between. The end of each data-in transfer now moves the epoch (`psmac_board_solo.c`).
   No crash was traced to this; it closes a gap the other boards never had.

54. **"Error type 41" from a disk image on the card (20 November).** The user's Pi 3B (solo board,
   1df6f2a, a 1 MB container, the 100 MB test image as a file on the card with `mac.image=`) stopped
   with "Sorry, a system error occurred. 'Finder' Error type 41" (the Finder could not be loaded).
   Restart then reached the desktop, and the next power-on did too: intermittent, and fine once the
   image was all in memory. So blocks were served before they were loaded.
   Every read of a memory image already asked for its whole range first (`psmac_card_need`, called
   by the solo board's SCSI READ and WRITE before the data phase, and by PiDisk's block service), and
   the pseudo-DMA and blind transfers only move what that range holds. The hole was in the asking.
   Core 0 (the 68k's own core, which runs the solo board's SCSI target) only posted the chunk it
   needed to core 3 and waited, and after ten seconds it gave up and served whatever was in memory,
   zeros. Core 3 runs the card between other work, and on the user's Pi the WiFi's turn (joining
   the network the cmdline names) could keep it away for that long; the testbed has no WiFi chip and
   never saw it.
   - *Reproduced* in the solo testbed with two test options: `mac.cardstall=S` keeps core 3 away from
     the card for S seconds once the image has started coming in, as the WiFi did, and
     `mac.cardslow=N` adds N microseconds per sector read, a slow card. With the old code and
     `mac.cardstall=20` the log said "block 64 not read from the card in 10 s" and the Mac crashed
     at once (an F-line trap in the system heap, in code that was zeros).
   - *Fixed* (`psmac_card.c`): the card has one owner at a time, a lock that core 3 holds for each
     pass of its card work and for PiDisk's blocks. Core 0 asks core 3 first and gives it two
     milliseconds; after that it reads the chunk itself whenever the lock is free (`chunk_load_direct`,
     the chunk in one command per extent run, after finishing any sector being programmed). It never
     gives up while the card answers; after a second it says so once ("the Mac waits for block N").
     Core 3's loader leaves a chunk alone if core 0 has read it meanwhile, so a block the Mac wrote
     after core 0 read it is not overwritten from the card; writes still need their chunk in memory
     first, as before.
   - *Proved* in the testbed, the test image with Octavo and Speedometer in Startup Items, booted from
     the card: with `mac.cardstall=20` the Finder at 29 s, Octavo drawing its first page and
     Speedometer starting; with `mac.cardslow=300` the same with the image only three-quarters read
     when the applications ran; with `mac.cardslow=1000` and `mac.cardstall=15`, and then
     `mac.cardslow=2000` on the same card (a second power-on), the Finder and Octavo again with the
     image 40 and 29 per cent read. No crash in any of the five boots, and the image on the card
     still mounts with hfsutils afterwards.
   - *Writes during loading:* the card writer's flush had waited until the whole image was in, so on
     a real card the Mac's changes could sit in memory for minutes. Core 3 now alternates a pass of
     flushing with a pass of loading; with `mac.cardslow=1000` the log read "144 KB written, 0 KB
     waiting, 40% read from the card".

   The workaround meanwhile, the image back inside the container, is safe with 1df6f2a: an image in
   the container is all in memory before the 68k starts and a card image is then not taken.

55. **The log as text: PiLog's Save Log, aurora68.log on the card (20 November).** The user reported
   problems by photographing PiLog's window, and wanted the log handed over as text. Two ways now:
   - *PiLog, File > Save Log* (mac/pilog.c): Standard File (SFPutFile, a new line in
     `mac/c/traps.txt`) and the File Manager's register calls (PBCreate, PBGetFInfo/PBSetFInfo,
     PBOpen, PBWrite, PBSetEOF, PBClose, PBFlushVol: eight small stubs in `mac/c/crt0.s`, the
     parameter block in `toolbox.h`) write a TEXT file of TeachText's. The text is the ring read
     again through the window's filter, from Clear's mark, under a first line naming the filter and
     the parts; Option takes the whole ring. TeachText refuses files over 32 KB: a whole ring
     (64 KB) is for a modern machine, reached through Lagoon's share.
   - *Save to Card*: a new INFO command, `PSMB_INFO_SAVELOG` (6), with `PSMB_INFO_LOGSTATE` (7) for
     the progress, asks the card writer for `aurora68.log` in the card's root. `psmac_log_copy`
     (psmac_bus.c) copies the ring oldest first; the card writer makes the file once, the size the
     ring needs (65 KB: 33 clusters of 2 KB on the testbed's FAT16 card), taking each new cluster
     (marked end of chain) before the chain points to it, so a power cut leaves at worst a lost
     cluster; afterwards it only rewrites the file in place. One sector per pass of core 3, as
     everything there. The first try wrote four sectors a pass: PiLog's question about the
     progress, which core 3 also answers, timed out under QEMU and PiLog said "Not saved" while the
     kernel said written. One sector a pass, and PiLog counting an unanswered question as "still
     busy" for a minute, mended it.
   - *After a crash*: psmac_crash.c asks for the same save after each `[CRASH]` record, so the
     record and what led to it are on the card before anyone switches off.
   - *Secrets*: the kernel echoes its bootargs in the "[PSMAC] options:" line, which can carry
     `wifi.psk`. PiLog (every line it reads) and the kernel (the snapshot for the card) replace the
     values of options named psk, pass, passwd, password, passphrase, key or secret (also as the end
     of a name after `_` or `-`), the password of `mac.wifisim=SSID:PASSWORD` and the key of
     `bt.dev=ADDRESS:KEY:FLAGS` with `***`; "monkey=7" and "keyboard=9" are left alone. Both
     scanners were checked on the host against the same lines.
   Testbed (solo board, QEMU, `CARD=` a 64 MB FAT16 card image): Save Log with the filter "slot"
   gave a 3.8 KB file of 37 lines, Option-Save the whole ring (64 KB, about 600 lines, in order), both
   TEXT/ttxt; Save to Card made aurora68.log (65,558 bytes), `mtype` reads it back, `fsck.vfat -n`
   is clean, and a second save rewrote it in place (`docs/img/system71-pilog-save.png`,
   `docs/img/system71-pilog-card.png`). The save after a crash record was not provoked in the
   testbed.

56. **Two disk images on the card: core 3 stopped for good (20 November).** The user's Pi 3B with
   447febf and `mac.image=aurora-test3.image,riptide-update.img`, both files on the card: the log
   ended with "[CARD] aurora-test3.image: the Mac waits for block 0 from the card" and nothing came
   after it. With only the first image named the same kernel booted. The cmdline also held a
   second `mac.image=` word, and the first one had silently won.
   - *Cause:* a self-deadlock on core 3. 447febf gave the card one owner, `card_lock`, which core 3
     holds for each pass of its card work. A second image is registered during that pass, and
     registering a PiDisk volume reads its partition map (`hfs_partition`), which asks for the
     image's first blocks through `psmac_card_need`; on core 3 that took `card_lock` again and spun
     on it forever. The Mac's own core then waited for core 3's chunk, and core 0's own reads wait
     for the lock: "waits for block 0". One image is never registered as a PiDisk volume, so it
     never got there.
   - *Fixed* (`psmac_card.c`): core 3 marks that it holds the lock for its pass, and the demand path
     on core 3 takes the lock only if it does not hold it already; either way it finishes the chunk
     in hand and then loads the one asked for before going on, so a block the Mac or PiDisk waits
     for still comes before any further background loading. PiDisk's block service runs between
     passes, so the demand path also finishes a sector the card writer has in programming before it
     reads (`flush_finish`, shared with core 0's direct reads).
   - *An option given twice* now says so (`psmac_boot.c`, from `psmac_read_options`): "[PSMAC]
     cmdline.txt gives mac.image= more than once: the first is used, mac.image=A,B; mac.image=C is
     ignored". It covers our options (mac., wifi, bt, net., usb, eth); for a name with psk, pass or
     key in it the values are not shown.
   - *Proved* in the solo testbed with a card holding the container, the 96 MB test image and two
     2 MB HFS images (`mac.image=t3.image,RiptideFix.img,Spare.img`). 447febf's card code with two
     images: the log stops after "disk image RiptideFix.img found", the same hang. The fix, six
     boots: plain with a second `mac.image=` word (the warning in the log, the Finder at 38.0 s),
     `mac.cardslow=300` (the Finder at 42.3 s, the large image 55 per cent read) and four with
     `mac.cardstall=20` (the Finder at 30.2, 42.4, 42.8 and 56.9 s); in each the Mac wrote to both
     small volumes (28 KB each in the card writer's count) and nothing bombed. Of two earlier boots
     of the fix with `mac.cardstall=20`, before `flush_finish`, one froze just after the Finder
     started: every core stopped logging, the heartbeat included, and the screen kept the grey
     desktop. It did not come back in the five boots since; QEMU's card model finishes every write
     at once, so `flush_finish` cannot be what cured it there, and the cause is not known. Watch for
     a log that simply stops.

57. **The WiFi password in the kernel's own log lines (20 November).** Item 55 hides secrets in
   PiLog and in aurora68.log, but the kernel's `[PSMAC] options:` line still printed the whole
   cmdline, `wifi.psk="..."` included, on the serial line and the HDMI screen, which users
   photograph. Every kernel line that repeats cmdline.txt now goes through the same rule
   (`psmac_redact`, a wrapper of the card log's `log_redact` in `psmac_card.c`): the options line,
   the duplicate-option warning (item 56) and the device-tree dump (`dt_dump_node`, behind PSMAC,
   which printed `/chosen/bootargs` in text and in hex). The rule gains "passkey" as a name.
   Testbed, `wifi.psk=hunter2 wifi.psk=other bt.passkey=1234 mac.wifisim=Net:secretpw` on the
   cmdline: "(bootargs: ... wifi.psk=*** wifi.psk=*** bt.passkey=*** mac.wifisim=Net:***)" and
   "cmdline.txt gives wifi.psk= more than once: the first is used, wifi.psk=***; wifi.psk=*** is
   ignored".

58. **Fifteen seconds of rainbow: the kernel waited for a serial port that does not send (20
   November).** The user's Pi 3B (447febf, one image on the card, a 1 MB container) showed the
   firmware's rainbow screen for about ten seconds, and its timeline had the 68k released at
   18.96 s: kernel entry 2.77 s (the firmware's part, fine), MMU and peripherals 3.48 s, "kernel
   moved to the top of RAM" 10.43 s (7.0 s), "cores 1-3 started" 18.40 s (8.0 s), then the ARM
   clock, the splash and the container in half a second. Neither step does anything slow: moving
   the kernel is a 64 MB copy with the caches on (KERNEL_SYS_PAGES, 32 blocks of 2 MB), and waking a core is a `sev` and a lock the core
   clears at once. What they have in common is the log. Between "MMU" and "kernel moved" the
   kernel prints about 960 characters, between "kernel moved" and "cores started" about 820, and
   7.3 and 9.8 ms per character is what `con_send`'s bounded wait costs when the UART never takes
   a byte: 100,000 reads of the PL011's flag register. On a Pi 3 with Bluetooth on the PL011 (the
   release's config.txt has no disable-bt overlay) the firmware leaves the PL011 switched off, so
   its FIFO stays full and every character waited the whole bound, until the service core's ring
   (item 50) took the log over just before the splash. Item 50's figure (half a second for 6 KB
   at 115200 baud) assumed a port that sends.
   - *Fixed* (`psmac_bus.c`): one full wait marks the UART stuck, and from then on a character goes
     to it only if it has room at that moment; the first character it takes again clears the mark.
     The service core says so once: "the serial port is not sending ...: the log is on the screen
     and in PiLog". The screen, PiLog and aurora68.log get every character either way. The mini
     UART's path is the same code.
   - *Measured* in QEMU, whose PL011 always sends, with a test option: `mac.deaduart=1` makes the
     port look full to the kernel (it still prints, so the log can be read) and `mac.deaduart=2`
     also waits at every character as the kernel used to. QEMU's register read is slower than the
     Pi's (22 ms per character), and the same two phases grew as on the user's Pi: with
     `mac.deaduart=2` MMU at 2.38 s, "kernel moved" at 25.26 s, "cores 1-3 started" at 49.58 s;
     with `mac.deaduart=1` the same phases at 0.04, 0.33 and 0.34 s and the 68k released at
     0.41 s, as with a working port (0.40 s).
   - *Expected on the Pi 3B:* the 68k about half a second after kernel entry, near 3.5 s from
     power-on instead of 19, and the Finder about 15 s earlier. The rest is the firmware (2.8 s,
     most of it reading the card) and the Mac's own start (2 s to the first SCSI read, 5 s more to
     the Finder on the user's Pi). Raising the ARM clock earlier is not worth doing now: what runs
     before it is the kernel's own setup, a few milliseconds without the waits.
   - Nothing else waits early: the kernel's `[BOOT]` marks between kernel entry and the 68k cover
     every step, and in QEMU with `mac.deaduart=1` they add up to 0.4 s.

59. **A remote control in the kernel: the Mac's screen, mouse, keyboard, log and reset over HTTP
   (20 November).** The user: an agent should be able to see and drive the Mac directly, so that
   problems can be reported and reproduced without photographs. The kernel already owns the frame
   buffer, the input ring, the log and the 68k, so the remote is a kernel service and needs nothing
   on the Mac (docs/13 is the design and the manual).
   - *Stage 1, the capabilities* (`psmac_remote.c`): a PNG of the main screen read from the Mac's own
     frame buffer at its depth through its colour table (`psmac_display_shot*` in psmac_display.c;
     the VideoCore buffer before the video driver opens), encoded by our own streaming deflate (fixed
     Huffman codes, matches one and two pixels back and one and two rows up), a band of 8 KB of rows
     per turn of the service loop, each band its own IDAT chunk; input through `.PiInput`'s ring with
     two new event types (an absolute mouse position, a Mac virtual key code: `mac/piinput.s`),
     paced by a queue in the kernel; the log ring with a byte cursor and secrets hidden, plus the
     `[BOOT] t=` and `[CRASH]` lines kept apart, since the 64 KB ring loses them within minutes; a
     JSON state (CurApName, Ticks, DSErrCode at $AF0, the crash records of item 53 since the last
     RESET, both network units, the disks); restart (the 68k sent to the ROM's reset entry
     $4080002A from `ProcessIRQ`, through the unused `INTF.RESET` byte of the interrupt word, so it
     works when the Mac is hung), NMI (`INTF.ARM_err`, level 7) and a watchdog reboot of the Pi.
     `mac.remotefile=BASE` serves it all through semihosting, which is how it was first tried.
   - *Stage 2, the transport* (`psmac_ip.c`): ARP answers, ICMP echo, DHCP with a client identifier
     and host name, mDNS for `aurora68-pi.local`, a listening TCP (four connections, 32 KB send
     buffers, go-back-N). Every driver shows the stack each received frame before the Mac's ring
     (one call; "the kernel's, the Mac's, or nobody's") and sends its frames when the Mac's ring is
     empty: the file bridge and the simulated radio (`alice_psmac.c`), the LAN9514/LAN7800/CDC-ECM
     (`psmac_usbnet.c`), the WiFi and GENET (`alice_net.c`, `#ifdef PSMAC`). Wired, the kernel has
     its own MAC address (the LAN7800's second perfect-filter slot; the LAN9514 and GENET
     promiscuous with software filtering while the remote is on); on the WiFi it shares the Mac's
     and gets its own IP address by its DHCP client identifier, or, if the router gives it the Mac's
     address or none, shares that too and takes TCP port 8068 alone. `remote=on` and a token of at
     least 8 characters are both needed, every request but the page needs the token, and sources
     outside RFC 1918 and link-local are refused unless `remote.any=1`.
   - *Stage 3*: `tools/aurora68-mcp.py` (MCP over stdio: screenshot, click, move, drag, type, key,
     log, state, restart) and `tools/aurora68.py` (the command line). `tools/pinet.py` learnt to give
     the kernel 192.168.N.3 by its host name and to relay a host port to the kernel's port 80
     (`PINET_KERNEL=PORT`), beside the Mac's own traffic.

   What the testbed showed (solo board, the full test image, `mac.net=` through pinet):
   - The kernel bound 192.168.68.3 by DHCP on the file bridge with its own address
     02:50:53:4d:41:c3 and announced itself by mDNS; the Mac's Riptide bound 192.168.68.2 beside it,
     answered pinet's IPv6 pings and its own mDNS name throughout.
   - A screenshot over HTTP matched `tools/vcshot.py`'s picture of the same moment pixel for pixel
     (640 by 480, 0 of 307,200 pixels differ, twice, on two kernels). A Finder screen is 10 to 30 KB.
   - Clicks and typing drove the Finder: a double-click opened the disk, a double-click its Apps
     folder, typing "Octavo" selected the folder and Command-O opened it
     (`docs/img/remote-finder-typed-cmd-o.png`), a double-click started Octavo, and a sentence typed
     into its document arrived whole (`docs/img/remote-octavo-typed.png`). The first try kept 12 of
     the 64 letters: Octavo under QEMU redraws for a second after each key and the Mac's event queue
     holds 20; the queue now waits while `.PiInput`'s ring or the Event Manager's queue ($14A) holds
     events (two seconds at most, since the system error dialog and the debugger take none).
   - CrashTest (item 53) opened from the Finder by typing its name and Command-O: the state said
     `"state": "system error"`, `ds_err_code` 10, "bad F-line instruction", the exception F-line at
     $00F5C412 (`docs/img/remote-system-error-crashtest.png`); `/log?tags=CRASH` returned the record.
     `POST /restart` from that dialog brought the Mac back to the Finder (the ROM's RESET reset the
     card as Restart does); `?how=nmi` brought up the System's ">" debugger prompt
     (`docs/img/remote-nmi-debugger.png`), and typing "G" and Return through the remote left it again;
     `?how=pi` rebooted the whole Pi in QEMU, which booted the Mac again.
   - The MCP server, run by a script as an MCP host would (initialize, tools/list, tools/call), returned
     the screenshot as an image and its double-click on the disk brought the disk's window to the front
     (`docs/img/remote-mcp-click.png`).
   - On the simulated WiFi with the wired bridge up as well (`remote.link=wifi`): the kernel used the
     Mac's MAC address 02:50:53:57:49:46 and pinet's DHCP gave it 192.168.69.3 by its host name while
     the Mac kept 192.168.69.2 and 192.168.68.2; the HTTP API answered through the WiFi peer. With
     `remote.wifi=shared` the kernel followed the Mac's address ("the Mac's WiFi address is now
     192.168.69.2") and answered on 192.168.69.2:8068, the Mac's IPv6 echoes going on beside it. One
     run of that setting (of two) had Riptide's WiFi interface take no frames at all and fall back to
     a link-local address, with Riptide's start-up lines missing from the log; the kernel's hook was
     checked natively to hand those frames to the Mac, and the second run bound normally. Not
     understood yet.
   - Cost. The 68k's own core runs none of this (only the interrupt word's check, which upstream
     makes on every block anyway). Speedometer 3.23's CPU test, three runs each, driven the same way
     (through the semihosting channel): remote off 27.5, 34.6, 35.3; remote on and idle 36.0, 32.0,
     33.9 (`docs/img/remote-speedometer.png`): no drop beyond QEMU's spread. Run while another program
     fetched screenshots without pause the figures fell to 23 and 18, but that was the host: four
     vCPU threads on a four-core host beside the clients and pinet. Core 3: the first version did the
     remote's rounds every turn, a fifth of the core's time under QEMU with nobody connected; it now
     returns at once when idle and looks at the clock every 32nd turn. A screenshot is encoded in
     bands of 8 KB of rows: 0.15 ms each natively on the host's x86 (1920 by 1200 in 31 ms in all),
     2 to 12 ms under QEMU depending on the host's load; on a Pi 3 a band should be under a
     millisecond and a 1920 by 1200 desktop a quarter of a second, with the Mac running throughout.

   Not verified on hardware: everything above ran in QEMU; the LAN9514's promiscuous mode, the
   LAN7800's second filter slot and GENET's promiscuous mode for the kernel's address, the WiFi
   path through the Broadcom firmware (frames to the shared MAC address steered by IP address, and
   whether the user's router keeps the two DHCP leases apart), the watchdog reboot on a real Pi,
   mDNS from a MacBook, and the encoder's speed on a Cortex-A53.

60. **A Pi that fits the SE: the 3A+ and the Zero 2 W (20 November).** The user's Pi 3B does not fit
   the classic PiStorm inside the SE: the board is laid out for the 3A+'s footprint. The user asked
   about a Pi Zero W; the original (2017, ARMv6) cannot run a 64-bit kernel, so the candidates are
   the **3A+** (BCM2837B0 at 1.4 GHz, 512 MB, BCM43455, one USB-A port on the SoC's DWC2, full HDMI,
   no Ethernet) and the **Zero 2 W** (RP3A0, a BCM2837 at 1.0 GHz, 512 MB, BCM43436, one micro-USB
   OTG port, mini-HDMI). Every board-dependent path was gone through for both before anything is
   bought or moved, and the 3A+ was booted in QEMU 8.2's `raspi3ap` (512 MB, revision 9020e0).
   What was wrong:
   - *The 3A+ was taken for a 3B+.* The Pi firmware has no device tree for the 3A+ (there is no
     `bcm2710-rpi-3-a-plus.dtb` in raspberrypi/firmware, at the pinned commit or on master; the
     mainline kernel's `bcm2837-rpi-3-a-plus` is not what the firmware loads) and passes it
     `bcm2710-rpi-3-b-plus.dtb`: compatible `raspberrypi,3-model-b-plus`, an `ethernet0` alias naming
     the LAN7800. `psmac_board_wired` read only the tree, so a 3A+ kept the wired card ($81) and
     looked for a LAN7800; MacTCP would have bound the dead card. The first `raspi3ap` run with that
     tree (the kernel of `dc3937c`) said exactly that: "the wired Ethernet card ($81) and the WiFi ($83)
     both on slot 9; wired port: LAN7800", "no LAN7800 found behind the 3B+'s hubs". The board now
     comes from the revision code, bits 4-11 (`psmac_board_type`, psmac_usbnet.c: the firmware's
     `/system/linux,revision`, else the mailbox's GET_BOARD_REVISION, asked once on core 0 before the
     services start), with the device tree as the fallback; one log line says it: "[PSMAC] board:
     Raspberry Pi 3 Model A+ (revision 9020e0, type 0e); wired port: none (WiFi only); 254 MiB of RAM
     free for the Mac and its disks", and "$81 left out". The Bluetooth firmware's choice uses the
     same table (it was right by accident: the 3B+'s tree means BCM4345C0 too).
   - *Unit 1 on a board without a wired port* was left to alice_net.c's GENET code, which called it
     an Ethernet port and, with `eth=on`, would have started a GENET this SoC does not have.
     psmac_usbnet.c now answers it as "no unit" there, as with `eth=off`. `eth=usb` (new) keeps $81
     on a 3A+ or Zero 2 W and takes a USB Ethernet adapter (LAN9500, LAN7800 or CDC-ECM) instead;
     Alice68's HID enumeration stops once it has a keyboard and a mouse, so an adapter on a later hub
     port was never reset or addressed, and `address_port` now does that. In QEMU, a `usb-net` on hub
     port 3 behind a keyboard and a mouse: "CDC-ECM found at USB address 4 (0525:a4a2)", "link up".
   - *Memory.* Without `mac.ram=` the kernel kept 192 MiB of its free block back, though its own pools
     (the JIT's 64 MiB, the 64 MiB of kernel pages, the VideoCore's) are already outside that block.
     On a 512 MB Pi (448 MiB for the ARM with gpu_mem=64) the block is 254 MiB, so the Mac got 72 MiB;
     with the user's 96 MB System 7.1 image in the container the block is 156 MiB and the Mac got
     **8 MiB** (the first `raspi3ap` run: "no mac.ram=: 8 MiB of the Pi's 156 MiB free go to the
     Mac"). What else comes out of the block later is a disk image on the card (psmac_card.c), so
     that is what is kept back now: 112 MiB (a 96 MB image and the loader's 16 MiB of slack) when the
     container has no image, 16 MiB when it has one. Both cases now give the Mac 128 MiB: "memory:
     Mac 128 MiB, 17 MiB left for the kernel" with the image inside, "Mac 128 MiB, 115 MiB left: a disk
     image on the card can be up to 99 MB" with it on the card, and the 96 MB image on the card loaded
     beside the Mac's 128 (QEMU: Finder at 39 s, the image read in the background). A 1 GB Pi is
     unchanged (128 MiB, 611 MB for card images). When the Mac gets less than 128, or an image does
     not fit, the log says so in a line starting MEMORY, with the figures and what to change.
   - *The kernel's firmware table had eight slots* (AN_FW_MAX, the board protocol's), and the
     one-card container get-firmware.sh prints held thirteen files, the 43455 set last: on a 3A+,
     3B+ or Pi 4 that container would have brought no WiFi firmware, silently. The kernel's own table
     now holds 24 (the 68k's offer still reads eight), and a file that does not fit is logged. In
     QEMU all fifteen files of the new list are taken.
   - *The Zero 2 W's two chips.* Zero 2 Ws carry a BCM43436 or, later, a 43436s; both answer as chip
     43430. Raspberry Pi's firmware package sends the name Linux gives revision 1
     (`brcmfmac43430-sdio.raspberrypi,model-zero-2-w.bin` and `.txt`) to `brcmfmac43436s-sdio`, with
     no CLM blob of its own (so the 43430's), and any other revision is `brcmfmac43436-sdio`. The
     kernel loaded the 43436 files on either; it now picks by the revision the same way and logs
     which. get-firmware.sh fetches the two 43436s files (pinned, SHA-256 checked) and the 3A+'s note.
   - *Low-speed keyboards and mice on the root port.* On a 3B everything sits behind the LAN9514,
     whose route tells the channel a device is low speed. On a 3A+ or Zero 2 W a keyboard can be on
     the root port itself; Alice68's enumeration never marks that one low speed, so the channel
     spoke full speed to it. psmac_usb.c sets HCCHAR's LSpdDev for every packet without a hub route
     when the root port is at low speed (a low-speed device cannot be a hub). A hub pulled out of the
     one port was not noticed (only its ports were watched); the root port's connection is now
     looked at too. QEMU cannot show either: its DWC2 has one port and QEMU puts a full-speed hub on
     it by itself as soon as a device is added, and its keyboard and mouse are full speed.
   - *The GPIO transport.* The Pi 3 timings are strobes counted in GPIO register writes, whose length
     is the peripheral bus's: the core clock, 400 MHz by default on the 3B, 3A+ and Zero 2 W alike,
     whatever the ARM's clock (1.2, 1.4, 1.0 GHz). So one set serves all three, as in upstream Emu68.
     The choice of set was by the generic timer's frequency (19.2 MHz on a Pi 3); QEMU's raspi3 says
     62.5 MHz, so the testbed got the Pi 4 set. It now follows the board type. GPCLK0's 200 MHz is
     PLLC_PER divided by 6, which assumes the firmware's 1200 MHz; the kernel now reads PLLC back
     (NDIV, fraction, PDIV, prescaler, PER divider, as Linux's clk-bcm2835) and logs it: "CPLD clock
     on GPIO 4: PLLC_PER 1200 MHz / 6 = 200 MHz" under QEMU, whose clock manager starts with the
     firmware's values. The divider of 6 is kept whenever it gives 200 MHz within a tenth; only a
     PLLC elsewhere (a core_freq= in config.txt) gets the nearest divider. And on the SE board the
     service core and the board layer's first access on core 0 both ran the CPLD's start, side by
     side (the log had it twice); the second now waits for the first.
   - *Bluetooth's flow control.* bt_pi.c said the 3B+ and 3A+ have no CTS/RTS to the chip. They do,
     on GPIO 30/31 (mainline's 3A+ tree says `uart-has-rtscts`; Raspberry Pi's tree routes them only
     for the mini UART), but Raspberry Pi's own set-up runs those boards without them ("noflow" at
     921600), and so does the kernel, at 115200: only the comment changed. The Zero 2 W's tree routes
     all four (uart0_pins 30-33) and the kernel uses them there, as before.
   - Checked and right as they were: WL_ON (the expander on the 3A+; GPIO 41 on the Zero 2 W) and BT_ON
     (expander line 0; GPIO 42), the sleep clock on GPIO 43, the SD card on the sdhost (GPIO 48-53)
     and the WiFi on the Arasan (GPIO 34-39) on both, the VideoCore frame buffer and HDMI (mini-HDMI
     is HDMI), the card writer, the BCM43455 firmware (`brcmfmac43455-sdio.txt` serves the 3A+,
     3B+ and 4: their board-specific names are links to it).
   - config.txt: the Zero 2 W is not a `[pi3]` to the firmware; a `[pi02]` section says so.

   *The QEMU runs* (`MACHINE=raspi3ap MEM=512M DTB=bcm2710-rpi-3-b-plus.dtb tools/run-solo.sh`, new
   options; `QEMU_MON` gives a run its own monitor socket): the solo board with a hub, a keyboard and a
   mouse; a key typed into PiPing's window closed it and the mouse opened the Apple menu
   (`docs/img/solo-pi3aplus-usb-apple-menu.png`); the Finder at 21.7 s with the image in the
   container, 37-39 s with it on the card. The SE board on `raspi3ap` (no MAME): "Pi 3 timings", the
   PLLC line, one start of the CPLD. A `raspi3b` run still says "Raspberry Pi 3 Model B (revision
   a02082, type 08); wired port: LAN9514" with $81 kept.

   *Not verified:* anything on a real 3A+ or Zero 2 W. The Zero 2 W only by reading (QEMU's `raspi0`
   is the ARMv6 Zero; there is no Zero 2 W model) and the board-table logic (revision type 0x12:
   no wired port, BCM43430B0, WL_ON on GPIO 41). The 43436s revision rule comes from Raspberry Pi's
   firmware links, not from a chip; which Bluetooth firmware the 43436s wants is not known (the kernel
   offers BCM43430B0, then A1). A low-speed keyboard on the root port, a hub pulled out, a
   LAN9500/LAN7800 USB adapter, and GPCLK0 measured on the pin are for the hardware. The log lines
   to send: "[PSMAC] board: ...", "[PSMAC] memory: ...", "[PSMAC:GPIO] CPLD clock ...", "[WIFI] chip
   ... rev ...", "[USB] start rc=...".

61. **The Pi's power state in the log (20 November).** In the SE the Pi takes its 5 V through the
   68000 socket from a thirty-year-old analog board, and a Pi 3B draws 0.5 to 0.8 A. The firmware's
   GET_THROTTLED tag (0x00030046) says when the supply sagged; alice_status.c read it for the
   Amiga's status page, but only with `status.sensors=mbox`. `psmac_power.c` now reads it every two
   seconds on the service core, on every board, and logs each change (`[PSMAC] power: under-voltage
   now; ARM frequency capped (0x30003)`, `power: normal again; ... occurred since boot`); the first
   under-voltage is also a `[BOOT]` line, the remote's `/state` has the bits as `power`, the status
   page gets them too. One mailbox call per reading, under the shared mailbox lock, never while the
   WiFi coroutine holds it (it yields inside its own calls on the same core), and without retries:
   `alice_mbox_once` in alice_net.c. QEMU 8.2's mailbox answers the buffer but not this tag (its
   response bit set, length 0): the kernel says "the firmware does not report it" once and stops.
   `mac.power=off` stops the watch. docs/12, "Power through the socket".

62. **Two screens on the SE board (20 November).** The user's bring-up starts now, and they asked
   for the SE's own screen plus HDMI as a second screen at any size and depth. docs/10, "Two screens
   on the SE", is the record; in short:
   - *Design*: two virtual cards in one declaration ROM file (`psmac-se-WxH.declrom`): slot 9 as
     before with its video sResource now the SE's 512 by 342 one-bit screen, and slot $A, a
     declaration ROM only, with the HDMI screen (`.Display_Video_PiHDMI`, pivideo.s with `SCREEN2`),
     its driver reaching the slot-9 window and taking slot 9's interrupt, its modes pointing into
     slot 9's space. The first version had both video sResources on one card; it worked, but Monitors
     takes a screen's depths from the first video sResource of its slot and offered only one bit for
     the HDMI screen. The kernel serves slot $A's ROM from the window's top 16 KiB, on the SE board
     with `mac.hdmi=screen` (the default) only; `mirror` and `log` keep one screen.
   - *PiScrn*, a new INIT, writes the 'scrn' resource the ROM needs to activate a second screen
     (docs/08 item 26) when there is none or it no longer fits, and restarts once.
   - *Found on the way*: the display block's "enabled" flag outlived the 68k's RESET, so after a
     restart the HDMI driver's first tick came before its interrupt handler and the Mac lived in its
     level-2 interrupt from then on (the flag is cleared at RESET; the driver turns VBLs on after
     installing the handler); `.PiInput` clipped every mouse movement to CrsrPin, the current
     screen, so no USB or Bluetooth mouse and no remote click ever reached a second screen (now the
     rectangle around every active screen); with `mac.console=hdmi` on the SE board the SE's own
     screen never changed, since its rows were sent only at the end of an HDMI conversion.
   - *Tested* in MAME's `macse_ps` with System 7.1: the Finder on the SE's screen and a second desktop
     on HDMI at 1024 by 768 and 1920 by 1200 in millions, PiColor on it, windows dragged across by the
     remote control, Monitors with two monitors and the HDMI screen's six depths (256 chosen there
     took effect at once), PiScrn's write-and-restart three times (new, HDMI size changed, slot
     changed); `mac.hdmi=mirror` with the old 512x342 ROM and `mac.console=hdmi` with the new file
     as regressions, and the solo board at 1920 by 1200. Not on hardware.

63. **The first boot on a real SE: a parameter RAM byte, not the memory size (20 November).** The
   user's first boot of the SE board on the Macintosh SE itself (classic PiStorm, Pi 3B, kernel of
   `5ff7f89`, cmdline `enable_cache mac.board=se mac.console=hdmi bt=off wifi=off`, so the default
   128 MiB) died in the IIci ROM within a second of its first instruction; the SE's screen was never
   written. The saved `aurora68.log` had the ROM's checksum test, the first SCSI selection, then
   "translating at bad PC 00000011" and two crash records. The PC trail ended in the ROM's MMU table
   builder (`link a4,#-8280` at 0x4080476C, called twice from InitMMU at 0x408042FE): a first pass
   writing descriptors into the 8,280-byte frame on its stack, the pass at 0x408049E4 turning them
   into tables at the top of RAM, then `moveml; unlk a4; rts` at 0x408047AC returning to $00000011
   with A4 = $00000011 and the stack above it $00000011 five times and $00000022 ten: the first pass
   had written past its frame, over the saved A4 and the return address. A5 = $007FFFF8 (InitMMU's
   own frame, the stack the ROM caps at 8 MB) and A6 = $07FFFFE4 (its globals at the top of 128 MiB)
   were the ROM's normal layout for that size, not a mis-sized bank.
   - *What the frame's size depends on.* The builder's input is the RAM chunk list, the decoder's
     template and the flags byte InitMMU keeps at A6-25, which is extended PRAM byte $8A as read at
     0x408043D4: bit 0 32-bit addressing (with it clear the 24-bit table is built as well), bit 4,
     only honoured with bit 0, a layout with RAM at logical $38000000 (0x408043EE adds $37FF0000 to
     the logical top of RAM). On the SE board the PRAM is the SE's own clock chip (343-0042-B, 256
     bytes) through the VIA; `pram.bin` on the card ("[CARD] pram.bin: read") is the solo board's and
     is not used there. Nothing on an SE has kept $8A meaningful for a IIci ROM, while every testbed
     run had either the solo board's default ($05) or MAME's PRAM set by hand (`tools/pram32.py`,
     $05).
   - *The MAME SE, with the PRAM aside* (`mame/nvramFS/macse_ps/rtc` copied away and restored after
     each run), 128 MiB, the stock ROM as on the card: $8A = $00 (24-bit) boots to the Finder in
     145 s, so neither 128 MiB nor 24-bit mode is the trigger. $8A = $15 (bits 0, 2 and 4) crashes at
     PC $00000011 with every data and address register, the stack and the PC trail exactly as on the
     hardware. At 8 MiB the same byte gives the mapping the user's second hardware boot
     (`mac.ram=8`, kernel se3) photographed, "switch #3: TC=80f05480 CRP=7fff0003:007ffce0" with
     "log 38000000-387effff -> phys 00010000": the SE's chip holds $8A with bits 0 and 4 set.
   - *The fix*, in the board layer (psmac_board_se.c): it follows the clock chip's serial protocol on
     port B (enable, clock, data; the command byte, the extended command's address byte, the
     direction) and, while byte $8A comes out of the chip, hands the ROM a mended bit 0 of port B:
     bit 4 cleared always, bits 0 and 2 set when the Mac has more than 8 MiB, the rest as the chip
     has them. Every reader sees the same byte (InitMMU, the Start Manager at 0x4080CC60,
     _ReadXPRam); writes go to the chip unchanged, and System 7.1 writes back the mode it started in,
     so after one boot the chip itself holds $05. One log line says what was changed and why: "[PSMAC:SE]
     parameter RAM $8A: the SE's clock chip says $15, the ROM is given $05: bit 4 cleared (...)";
     `mac.pram8a=keep` leaves the byte alone. The first version logged the chip as saying $14: the
     ROM's read-modify-write of the enable bit after the last data bit reads port B with the data line
     driven again, and that read was counted as the chip's bit 0; reads while DDRB bit 0 is an output
     are left alone now.
   - *Where 8 MiB stopped on the hardware.* With `mac.ram=8` the ROM got past InitMMU into the
     $38000000 layout and stalled: no video, the main code at 0x4080EFDE waiting for an I/O, the RBV
     stand-in with IFR $08 and IER $08, and every bus cycle a read of $5FF070, the 5380's
     reset-interrupt register. IFR bit 3 is the 5380's interrupt. The board layer kept whatever the
     ROM's power-on test wrote there (MAME's RBV sets IFR bits written with bit 7), so it read 1 from
     then on, and every time the SCSI Manager enabled it (IER bit 3, the store at 0x4080A08A) level 2
     came at once, for no interrupt, until it was disabled again. The MAME SE has always run with
     that (IFR $08 or $0A in every report line of a good boot, IER switching between $02, $0A, $12
     and $1A) and got past at its pace; on the hardware it is the likeliest reason for that stall,
     though the MAME SE could not show the stall itself, even in the $38000000 layout. On an SE the
     5380's interrupt is kept off the bus (VIA port B bit 6), so bit 3 now reads 0 there; the solo
     board still computes it from its 5380. Boot times in MAME did not change (Finder at 145 s with
     128 MiB), so nothing was waiting on that interrupt.
   - *Heartbeats*: on the SE board the wire carries the SE's addresses, which the heartbeat classed
     by the IIci's map, so every cycle on the hardware was "other". They are classed by the SE's map
     now ("via 1942 scc 0 scsi 46887 ... swim 16").
   - *Verified* in MAME's `macse_ps` with the stock ROM and System 7.1 from the SE's SCSI disk:
     128 MiB with $8A = $15 (the hardware's case) to the Finder in 145 s; 8 MiB with $15 to the
     Finder in 138 s with RAM at logical 0 ("log 00000000-007fffff -> phys 00000000"); 128 MiB with
     $00 to the Finder in 137 s, 32-bit. The solo board unchanged (`tools/run-solo.sh`, 128 MiB,
     Finder at 20 s). Not yet on the hardware. `mac.ram=8` on the old kernel avoids the crash, as the
     user's second boot showed, but not the stall after it.

64. **The second boot on the SE: a clock chip that does not answer (20 November).** The kernel of
   `c6d203f` on the same SE (Pi 3B, 128 MiB, `enable_cache mac.board=se mac.console=hdmi bt=off
   wifi=off mac.image=off`, no SCSI disk attached and no floppy in the drive) got past the MMU tables
   ("switch #3: TC=80f06b00 ... log 00000000-07ffffff -> phys 00000000", so item 63's mending did its
   job) and then sat at PC 0x4080EFDE for as long as it ran: never a video, about 2,130 VIA accesses
   every five seconds, no SCSI, SWIM or SCC access after the first five, the display block's flags 0
   and "rows sent 0". The log line of item 63 said "the SE's clock chip says $ff, the ROM is given
   $ef" three times.
   - *What the ROM waits for.* 0x4080EFDE is the File Manager's synchronous wait on ioResult
     (`movew a0@(16),d0; bgts`) after a call queued on FSQHdr ($360). The stack names the call: the
     trap dispatcher's return 0x40809A0A, the parameter block $040008AA, the name pointer 0x40801184
     (the string ".Sony") and the return address 0x4080113A, just after the `_Open` at 0x40801138. So
     the Start Manager had opened `.Sony` and the open never completed, and it had not opened slot
     9's video driver first (no "[MAC] PiVideo: open", which every MAME SE boot logs at this point).
   - *What the chip says.* $FF from byte $8A at all three reads, and the second and third came after
     the ROM's InitUtil (0x4080C5CC), which finds the signature 'NuMc' at $0C-$0F missing, writes it,
     clears the extended bytes and writes its defaults (0x4080C676, 0x4080C68A). A chip that
     answered would have said $00 at those reads, as the MAME SE does. This one neither answers nor
     keeps what it is told: the data line stays high (proven only as far as $8A; the other bytes were
     not logged).
   - *The MAME SE in that state.* MAME's PRAM copied aside first (`mame/nvramFS/macse_ps/rtc`,
     restored after every run), no disk, 128 MiB, the hardware's cmdline. All 256 bytes $FF with
     MAME's chip working: the ROM resets them and shows the question-mark disk on the SE's screen
     (so garbage alone is not the trigger). A chip that never drives the line (`mac.rtcsim=dead`, a
     testbed option that ORs 1 into port B bit 0 whenever DDRB bit 0 is an input): PC 0x4080EFDE,
     A0 = $040008AA, the same eight stack words, VIA traffic at IER and T2, RBV IER $08, "local
     reads 117 writes 31", all as on the hardware. Then, with the kernel answering every byte from
     the defaults below, the same bytes put back to $FF by halves: $80-$FF hangs, $00-$7F does not,
     and so on down to one byte, extended $AE. The ROM reads it at 0x4081AB44 (`_ReadXPRam`, one
     byte), compares it with a limit from its ROM resource table with a signed compare (0x4081AB66),
     so $FF, that is -1, passes, and goes on to choose its ROM resources with it; from the look of
     the code that set is what decides whether the video and `.Sony` come up as they should. Why
     exactly `.Sony`'s open never ends was not followed further.
   - *The fix* (psmac_board_se.c). Before the 68k's first instruction the board layer asks the chip
     itself, with the ROM's own sequence on port B (0x4080B1E4-B26A): the signature bytes $0C-$0F and
     the four bytes of the clock, eight reads and no write. Core 0 waits for it (at most a second)
     before it lets the 68k go, since the ROM's first RESET would reset the VIA under it. If all
     eight read $FF the chip is taken as absent and the board layer answers in its place, on the
     data bit of every port B read while a byte is coming out: parameter RAM from the solo board's
     validated defaults (`psmac_pram_default.h`, $8A mended as in item 63), the clock from 20
     November 2026 running with the Pi's timer, and whatever the ROM or the System writes kept for
     the rest of the session (a Restart included). The writes still go to the chip; the kernel never
     writes it. A chip that answers but holds no signature is left to the ROM, which resets it as any
     Mac does after a flat battery. One line says which: "[PSMAC:SE] clock chip: answers; parameter
     RAM valid (signature 4e 75 4d 63), clock e725c080", or "clock chip: reads $FF for the signature
     and the clock: it does not answer ... The board layer answers in its place ...", and the report
     line every five seconds adds "clock chip: answering|not answering, N bytes read (M of them $FF
     from the chip), K written". `mac.sepram=chip` turns the stand-in off; `mac.pram8a=keep` still
     only concerns $8A. Following the protocol is no longer limited to $8A: the file now tracks every
     read and write command (traditional and extended), the write-protect register, and the clock's
     bytes.
   - *Verified* in MAME's `macse_ps`: the dead chip with no disk reaches the question-mark disk on
     the SE's screen (the probe's line, video at 1 bit, "629 bytes read (629 of them $FF from the
     chip)"); MAME's own valid PRAM with System 7.1 on the SE's SCSI disk reaches the Finder and
     PiPing ("clock chip: answers; parameter RAM valid"), PRAM afterwards unchanged except slot $A's
     record, which the Slot Manager clears when that card is absent. The solo board unchanged
     (`tools/run-solo.sh`, 128 MiB, Finder at 27.8 s). *Inferred, not proven:* that the real chip
     reads $FF for every byte and not only for $8A; the probe's line on the next hardware boot says
     so either way. A chip that reads $FF while the SE is powered is more than a flat battery (the
     343-0042 runs from the logic board's 5 V when the Mac is on): a leaked battery's corrosion
     around the chip or the VIA, or a dead chip, are the usual reasons on an SE.

65. **A black HDMI screen with the log on it (20 November).** With `mac.console=hdmi` the kernel of
   `5ff7f89` (se3) showed its log on HDMI; `c6d203f` showed nothing. Its log says why it might:
   the firmware's boot buffer was "Framebuffer @ 3ea7a000" (1024 x 768, 16 bits, the HDMI mode of
   config.txt); the two-screen code of item 62 then asked, for the log, for a 32-bit buffer at the
   HDMI size, which is the same 1024 x 768, and got "VideoCore 1024x768 x32 pitch 4096 at
   0x3e8fa000", a new buffer whose top half overlaps the old one; se3 had asked for 512 x 342 there
   and got a buffer at 0x3eb4a000, which was on the screen. The console draws into whatever buffer
   the kernel last got (`vcfb`), so the log went into the new one; QEMU's VideoCore model scans out
   either. Why the firmware did not show it is not known (the solo board, without `mac.screen=`,
   also asks for a 32-bit buffer at the HDMI mode's size, and its picture has been on HDMI since item
   29, so "the same size" is probably not the whole story; a mailbox call from the WiFi module failed
   in that very moment, "[WIFI] mailbox tag 10002: error -4 (code 0)", which recalls item 31).
   What is known is that the boot buffer is on the screen on every Pi: the splash and the first lines
   of the log are drawn into it. So on the SE board with the log on HDMI and no second screen
   (`mac.hdmi=log`, which `mac.console=hdmi` means) the kernel now keeps the firmware's buffer as it
   is, 16 bits, and asks for nothing; a Restart's RESET leaves it alone as well. The line reads
   "VideoCore 1024x768 x16 pitch 2048 at ...3ea7a000: the firmware's own buffer, kept; the log stays
   there (mac.hdmi=log)". `mac.hdmi=mirror`, the two screens and the solo board remake the buffer as
   before. QEMU: the VideoCore photograph (`tools/vcshot.py`) shows the log at 16 bits, heartbeats
   and the clock chip's report line included. Not seen on hardware yet; if the two-screen mode
   (`mac.hdmi=screen`) shows a black HDMI screen at the HDMI mode's own size, this is where to look.

66. **USB retries held core 3 for 360 ms (20 November).** Both SE boots had "USB 360621 us" as the
   service loop's longest part, every five to ten seconds, with "[USB] retry rc=-45: 0 keyboards, 0
   mice (hub ports 5, devices seen 1, last port error -28)" and the LAN9514's network chip found
   again after each: no keyboard or mouse was plugged in, so item 40's retry (four enumerations,
   six seconds apart) ran in full, each one a root port reset, five hub ports powered, reset and
   waited for, on core 3, while the mailbox, the card and the network waited. Two changes in
   psmac_usb.c. Every enumeration after the start now runs on core 1, which did the first one and
   then idled: core 3 releases the keys, stops the network chip's bulk channels, takes `usb_on`
   down (so neither its polls nor psmac_usbnet.c touch the controller) and hands over the reason;
   core 1 enumerates and puts `usb_on` back. And a retry is made only when the enumeration saw a
   device on a hub port (or on the root port of a Pi without a hub) that did not come out as the
   keyboard or the mouse, not counting the board's own network chip on the 3B's and 3B+'s hub port
   1: with nothing plugged in there is nothing to find, and each enumeration resets the network chip
   too. QEMU, solo board with a hub and a keyboard: one enumeration, no retries (before: four); a
   mouse added later through the monitor (`device_add usb-mouse`) found by core 1 ("hub port 2:
   connected", "plug or unplug rc=0: 1 keyboard, 1 mouse") and polled from then on.

67. **A disk image as the SE's only disk is not a startup disk (20 November).** The user wants the
   card's disk images (`mac.image=`, PiDisk volumes on the SE board) and, later, a BlueSCSI on the SE's
   own 5380. The MAME SE with no SCSI disk, the stand-in parameter RAM of item 64 and System 7.1 as a
   PiDisk volume (`mac.disk0=`, the testbed's way of giving it a card image) stayed at the
   question-mark disk: "1 block device(s)", but `.PiDisk` was never opened. On the solo board too it
   opens only after the System has started from the SCSI disk (the first "[MAC] PiDisk: open" comes
   after 1,093 blocks read from SCSI ID 0), so a PiDisk volume has only ever mounted beside a startup
   disk. The IIci ROM starts from a NuBus card only one way: `_GetDefaultStartup` (0x40801434) names
   a slot and an sResource, and the Start Manager runs that sResource's boot record (ID 6) through
   the Slot Manager's sExec (0x40801540 with state 0, 0x4080222A with state 1) and boots from the
   driver it returns. PiDisk's sResource has no boot record. What it would take: a boot record in
   the declaration ROM that loads and opens `.PiDisk` (tools/mac/mkdeclrom.py, mac/), and the default
   startup device ($78-$7B) pointing at slot 9 and that sResource, which the stand-in parameter RAM
   can supply when the chip does not answer and the Startup Disk control panel otherwise. Until then
   the SE starts from a SCSI disk or a floppy and the card's images mount beside it.
   - *What the ROM does with a card* (read in the disassembly the same evening). The search starts at
     0x40801430: `_GetDefaultStartup`, and when the record names a slot (its second word positive)
     0x408014F0 asks the Slot Manager for the sResource (`sFindsRsrcPtr`), fills an SEBlock (slot,
     sResource, seDevice and sePartition from parameter RAM, seBootState 0) and runs its boot record
     with `sExec`. sExec (0x40805C3A) copies the block into the heap, checks revision 2 and a CPU id of
     at most 2, calls the code at offset field + offset with A0 = the SEBlock and every register saved,
     and disposes of the copy. A zero seStatus makes seRefNum the driver whose drives the first pass of
     the drive queue tries, a floppy included (the filter at 0x408016F0); the passes after it take any
     drive (0x40801590), in the queue's order. All this before the SCSI drivers are loaded
     (0x40801560). Later, once the System file is open, the ROM opens the slot drivers that are to be
     opened at start (0x40802240): for an sResource with a boot record it runs the record once more,
     seBootState 1 (0x4080222A), and leaves the driver to it. The ROM's own way of opening a slot
     driver is OpenSlot with ioFlags fMulti and an SEBlock (0x40800CA0).
   - *The boot record* (`mac/pidisk_boot.s`, sRsrcBootRec 6 in PiDisk's sResource,
     `mkdeclrom.py --boot`): both times it opens `.PiDisk` exactly that way; the driver's Open adds a
     drive for every image as before. At state 0 it asks the kernel which disk is to go first (a new
     BLOCK command, `PSMB_BLK_BOOT`) and returns that driver's reference number: PiDisk's own, or a SCSI
     disk's. A drive the first pass does not take stays in the queue, ahead of the SCSI drives the ROM
     loads next, so the image comes before the other SCSI disks.
   - *The default startup device*: from each RESET until the boot record has asked, the board layers
     show the Mac $78-$7B as 00 00 09 80 (slot 9, sResource $80) whenever an image is published, and
     report what the parameter RAM really holds (psmac_mbox.c, `psmac_startup_*`; the SE's clock chip,
     its stand-in and the solo board's chip). The first version only changed what reads returned, and
     the solo board's log showed the ROM writing the four bytes back: its parameter RAM test
     (0x40841DA2) reads all 256 bytes, writes a pattern and reads it back, and restores what it read.
     That test failed at $78 (the read-back was the override, not the pattern) and stored the slot-9
     record in the real parameter RAM, so the next start took it for the user's choice. Now the Mac's
     writes there go into the view until the boot record asks, and no further; on the SE's working
     chip, whose writes the board layer can rewrite but not hold back, the chip is sent its own byte
     back, bit for bit (`xp_wire_orb`). After the boot record has asked, the four bytes are the
     parameter RAM's own again, so the Startup Disk control panel sees and sets the real choice.
   - *Which disk first*, `mac.boot=`: `auto` (the default) the SCSI disk the parameter RAM names (ID 0
     when it names none or another card), then the card's image, then the other SCSI disks; `image` the
     card's image first; `scsi` the parameter RAM as it is (the kernel shows nothing). A floppy with a
     System is taken first in every case. The log says it in three lines: "startup disk: parameter RAM
     $78-$7B ff ff ff df, shown to the Mac as 00 00 09 80 ...", "startup disk: the SCSI disk the
     parameter RAM names first, then the card's image (mac.boot=auto): SCSI ID 0, refNum -33" and
     "[MAC] PiDisk boot: ...".
   - *The testbed's images*: `mac.disk0=` served the whole host file, and the System 7.1 image used for
     the card (an Iomega-formatted `.hda`) has an Apple partition map, so block 0 was the driver
     descriptor and the Start Manager found no boot blocks there (it read, ejected and read again,
     a "prime" and a "control" in the log every few seconds, at the question-mark disk). The card's
     images have always been served as their HFS partition (item 52); host files are now too.
   - *Verified* (`[BOOT]` times from the kernel's log). MAME's `macse_ps`, 128 MiB, no SCSI disk, the
     System 7.1 image as `mac.disk0=`, `mac.boot` left at auto: with `mac.rtcsim=dead`, "PiDisk: first
     block read (device 0, block 0)" at 19.3 s and the Finder at 31.1 s, PiPing from the image's
     Startup Items on the SE's screen; a Restart through the remote control's testbed channel
     (`tools/aurora68.py --semihost BASE restart`) started from the image again, the parameter RAM
     still saying ff ff ff df. With MAME's working chip and its own parameter RAM: the Finder at
     36.1 s, and the chip's $78-$7B unchanged afterwards (the ROM's test wrote them, the chip was sent
     its own bytes). With the working chip, the System 7.1 disk on the SE's SCSI ID 0 and the image as
     well: the SCSI disk first (its first pseudo-DMA block at 17.8 s, the image's first block at
     30.7 s, once the System was up), the Finder at 47.3 s, $78-$7B again unchanged. The solo board
     (`tools/run-solo.sh`, 128 MiB): the image alone (no SCSI disk) to the Finder in 17.0 and 19.0 s,
     from the PiDisk volume; the SCSI disk alone in 21.3 and 21.4 s (no image published, so nothing is
     shown to the Mac); the SCSI disk with the image beside it in 26.2 and 23.1 s from SCSI ID 0, the
     image mounted beside it ("Mac Volume" twice, the second with PiDisk's icon). Not yet on the
     hardware.

68. **The SE's top hundred rows: two address lines joined (20 November).** The SE board's second and
   third boots on the real SE (se5, se6 kernels) showed the grey desktop and the question-mark disk,
   and later the happy Mac and the Finder from a BlueSCSI, with the top hundred or so rows of the SE's
   screen as eight vertical bands of structured noise that never changed: the Finder's menu bar never
   appeared there, whatever the Mac drew, and the same bands stood across screens and reboots. The
   rows below were right.
   - *Reading the photographs.* The bands ended at row 100, and row 100 starts at $3FA700 + 100 x 64 =
     $3FC000. Rows 0-99 ($3FA700-$3FBFFF) have A14 = 0 and A15 = 1; every row from 100 down has
     A14 = A15 = 1, and so does every address of the SE's chips the kernel uses (VIA $EFE1FE, SCC
     $9FFFF8 and $BFFFF9, SCSI $5FF000-$5FF260, IWM $DFE1FF). A fault that only let A14 and A15
     agree would break those rows and nothing else; old memory showing through (the SE's DRAM as it
     powered up) fitted bands that never changed. Nothing in the kernel's path treats those addresses
     apart: every write sends the data, the low address word and the high byte afresh (psmac_gpio.c,
     the cycles word for word as upstream's ps_classic_protocol.c), the dirty bitmap's words hold 32
     rows (96 and 128 are its edges, not 100), and the overlay does not depend on A14. The CPLD
     latches A8-A15 into U2 (LTCH_A_8) with the same strobe as A0-A7.
   - *The cause*, found by the user: a sliver of solder joining U2's pins 22 (A14) and 23 (A15) on the
     hand-built PiStorm (Rev B layout, 74LVC16373A latches). With it removed the SE's screen is clean
     over its full height.
   - *What the kernel does about such a thing now* (psmac_board_se.c, `se_ram_lines`), before the 68k
     starts and before the first screen row: each address line A1-A21 is written as 0 and as 1 (a word
     at the screen's base and one at the base with that line flipped, both read back), and each pair
     of lines is taken through its four combinations, each written a word of its own and read back. A
     line stuck or not connected makes the first two addresses the same memory; two lines joined so
     that a 0 (or a 1) on either wins make three of the four one memory, which no stuck line does. A
     line that simply follows another cannot be told from a stuck one from the Pi's side (both leave
     the memory in two halves); its message says so. One line names the fault and the socket pins (68000 DIP-64: A1-A20 on
     pins 29-48, A21-A23 on 50-52), or says "address lines A1-A21 good". A read-back of the screen
     would not have seen it, since reads go astray as the writes do. `mac.selinefault=N` (stuck high)
     and `mac.selinefault=N,M` (N joined to M) put such faults on the testbed's wire to the SE's RAM.
     The first sends of rows 0 and 100 are read back once and logged as well.
   - *Two more things from the same investigation.* After every RESET instruction (the ROM's first act,
     and every Restart) the board layer reads $400000 once more: the RESET pulses the SE's reset line,
     which on an SE brings back the ROM overlay at 0, and until now only the start had cleared it (the
     comment above psmac_se_start said otherwise). The screen showed all the same, so the overlay does
     not seem to hide the kernel's writes to the screen buffer, but RAM is where it should be now. And
     the trap-table watch (item 12: low-memory page $50000 mapped read-only so that writes into the
     OS trap table could be reported) is off by default, `mac.watchtraps=1`
     to turn it on: on the SE's HDMI log the ROM's own trap table set-up (PC 0x4080C9DC) printed forty
     reports and their stacks at every start, and every write to that page, which holds all of page 0's
     low-memory globals (Ticks among them), was a data abort and a store by hand. With the watch off the
     page is mapped writable and costs nothing.
   - *Verified* in MAME's `macse_ps`: `mac.selinefault=14` gave "address line A14 does not reach the SE
     ... $3fa700 and $3fe700 are the same memory" and the SE's screen with its top 100 rows unwritten
     (white in MAME, whose RAM starts cleared) and the rest right, as on the hardware;
     `mac.selinefault=14&15` (the two joined, a 0 winning) gave "address lines A14 and A15 are joined:
     of $3f2700, $3fa700, $3f6700 and $3fe700 ... three are the same memory"; `mac.selinefault=14,15`
     (A14 following A15, the kind the user's bridge probably was) gave the A14 line of the stuck case,
     whose message names a short as one of the possibilities: from the Pi's side a line that follows
     another and a stuck line leave the memory in the same two halves. Without a fault: "address lines A1-A21 good", rows 0 and 100 read back as
     written, no `[PSMAC:WATCH]` lines (43 in the se6 kernel's run with the SCSI disk).

69. **"Parity has been disabled" on the SE (20 November).** With the se6 kernel booting System 7.1 from
   the BlueSCSI, the user's SE showed at startup "Parity has been disabled because the parity circuitry
   is not functioning. You may continue without parity checking." [Shut Down] [Continue]; the first
   BlueSCSI boot had not.
   - *Who says it.* The System's INIT 10 (compressed, 'dcmp' 2; decompressed for reading: 118 bytes)
     asks Gestalt 'prty'. Bit 0 clear: nothing. Bit 0 set and bit 1 (enabled) clear: the alert
     (ALRT/DITL -16392). Both set: it reads parameter RAM $F9-$FB and shows the alert, clearing $F9,
     when $F9 bit 0 is set and $FB is $8E, the start-up test's record of a failed parity test. Gestalt
     'prty' comes from the IIci's System patch (PTCH 1660): 0 unless UnivROMFlags ($DD4) bit 0 says the
     machine has parity; then bit 0, and bit 1 if VIA1 port B bit 6 reads 0.
   - *Why on the SE.* UnivROMFlags is the ROM's product table entry's (0x408032C4). The IIci's decoder
     has two entries, the IIci (0x408036C0, flags 0) and the IIci with parity (0x40803700, flags 1),
     told apart by VIA1 port A bit 4, read while the ROM has made it an input (0x4080321A). The board
     layer gave the ROM the IIci's identity bits 6, 2, 1 and 0 and the SE's own bits 7, 5, 4 and 3
     (item 28); on an SE bit 4 is the floppy drive select, an output, and as an input it
     reads whatever the pin is left at. When it read 1 the ROM took the SE for an IIci with parity, and
     port B bit 6, which the board layer reads as 1 (an input tied high on the IIci, the SCSI interrupt
     enable on the SE), said "not enabled": the alert at every start from then on. That it read 1
     only after a Restart is a guess, not confirmed; the stand-in parameter RAM was
     not the cause.
   - *The fix* (psmac_board_se.c): the board layer follows DDRA, and while bit 4 is an input the ROM
     reads 0 there (its DDRA shadow is cleared at each RESET, as the VIA's is). The Pi's memory has no
     parity, so the SE is always the plain IIci now. The stand-in parameter RAM's defaults
     (psmac_pram_default.h, shared with the solo board) also lose the testbed IIci's record of a failed
     start-up test ($F0-$F3 00 01 00 02, $F9 01, $FA-$FB 00 8E), which INIT 10 would act on on a Mac it
     took for one with parity. No mending of $F9 on the real chip is needed: with the plain IIci's
     entry, Gestalt 'prty' is 0 and INIT 10 looks no further. `mac.sepa4=1` (testbed) reads bit 4 as 1,
     as the user's SE did.
   - *Verified* in MAME's `macse_ps` (128 MiB, `mac.rtcsim=dead`, System 7.1 from the card's image):
     `mac.sepa4=1` reproduces the alert as the user photographed it, [Shut Down] [Continue], over the
     desktop at the start; without it the Finder and Startup Items come up with no alert, and again
     after a Restart through the remote control's testbed channel.

70. **An SE with nothing on its SCSI bus (20 November).** The se7 kernel on the user's SE, with no internal
   disk and the BlueSCSI taken off, `mac.boot=image` and a System 7.1 image on the card: the address lines
   good, the image found, "startup disk: parameter RAM $78-$7B a5 a5 a5 a5, shown to the Mac as 00 00 09
   80", and then the question-mark disk for good. No "[MAC] PiDisk boot" line. From about five seconds on
   the heartbeats showed the 68k at PC $408076D8, some 640,000 accesses a second to the 5380, the last at
   $5FF010.
   - *Where it sits.* $408076BE-$40807712 is the SCSI Manager's arbitration. It sets the mode register to
     ARBITRATE (`moveb #1,a3@(32)`) and waits for the ICR's "arbitration in progress" bit (`btst
     #6,a3@(16)`, the read at $5FF010), for TimeSCSIDB x 256 reads ($1F4 on the SE: 128,000 reads, a fifth
     of a second); on that timeout it returns 3. But once the bit is up it checks "lost arbitration" (ICR
     bit 5, $408076F4) and a higher ID on the data lines ($408076FC), and either sends it back to the start
     ($408076C2) with no timeout at all. The 5380 sets AIP when it has seen BSY and SEL false for a bus
     settle delay, and LA when SEL is asserted while it arbitrates.
   - *Why.* With the BlueSCSI attached SCSI had always worked: the BlueSCSI terminates the bus. With
     nothing on it the SE's bus has no terminator, the lines float, and a floating SCSI line reads as
     asserted (the bus is active low). Whether the real chip goes round the timeout or the retry without one
     is not known from the log; the PC samples fit either, and the retry would explain "for ever". MAME's
     SCSI bus is always clean, so the testbed had never shown it.
   - *Reproduced* in MAME's `macse_ps` with `mac.sefloat=1`, a testbed option that makes the real 5380's
     registers read as on a floating bus. With BSY and SEL alone read asserted (and AIP never set), the
     ROM timed out its arbitrations and the image still started (the Finder at 37 s): not the hardware's
     hang. With every line asserted and the ICR reading AIP and LA together, the bus seen free a moment
     and lost the next, the hang is the hardware's: the boot record ran ("PiDisk boot: the card's image is
     the startup disk"), and then the 68k sat in the retry at $408076F0-$408076F4, 45,000-56,000 5380
     accesses every five seconds (the bridge's pace), and the image's first block was never read
     (`mac.sescsi=real`, so the chip is used as it is). The hardware never logged the boot record; in the
     testbed the ROM reaches it before the first long scan, on the SE it evidently did not, which the
     different order and speed of the two may explain. Not followed further.
   - *The fix* (psmac_board_se.c, `scsi_probe`). Before the 68k starts, after the address-line test, the
     board layer clears our own 5380's ICR and mode register (it drives nothing then) and reads the
     Current SCSI Bus Status (register 4) and the Bus and Status register (5) eight times, 250 us apart.
     We are the only initiator and nobody has been selected, so a terminated bus, with devices or without,
     reads BSY and SEL false; if every read has one of them asserted the bus is taken as floating, and the
     5380's registers are answered by the kernel as an empty, terminated bus answers them (the solo board's
     5380 with no target): arbitration wins at once, every selection times out (the ROM's 10 ms, item
     50), the pseudo-DMA windows read $FF. One line says which:

         [PSMAC:SE] SCSI: the SE's SCSI bus is terminated and free (bus status $00, bus and status $08): the SE's 5380 is used
         [PSMAC:SE] SCSI: the SE's SCSI bus has nothing on it, or no terminator: BSY and SEL read asserted with nobody arbitrating (bus status $fe, bus and status $08). The board layer answers the 5380 as an empty bus: no SCSI disks this session (mac.sescsi=real to use the chip all the same)

     and with the empty bus every report line adds "SCSI: the empty bus answered here, N selections (none
     answered)". `mac.sescsi=auto` (the default) lets the probe decide, `real` always uses the SE's chip,
     `empty` always the empty bus. The probe runs again after each RESET in auto mode (a dozen bus cycles,
     logged only when the answer changes): the RESET resets the 5380 too. A disk plugged in while the SE is
     on is not supported in any case.
   - *Verified* in `macse_ps` (128 MiB, `mac.rtcsim=dead`, the System 7.1 image as `mac.disk0=`,
     `mac.boot=image`): the floating bus with the probe deciding gave the second line above, the boot
     record, the image's first block at 17.6 s and the Finder at 30.6 s, 15 selections answered "nobody"
     by the end; a terminated bus with the System 7.1 disk on SCSI ID 0 (no `mac.sefloat`) gave the first
     line, the SCSI disk's driver read at 17.9-19.5 s, the image's first block at 29-31 s and the Finder at
     42 s, with the image as the startup disk: the ROM's boot driver ($B34, set at $408015DC) $FFCE, the
     slot driver's -50, where SCSI ID 0's is -33. So `mac.boot=image` with a BlueSCSI attached starts from
     the image, the BlueSCSI mounting beside it. Not yet on the hardware; the line to look for is the
     `SCSI:` one, which names the bus status the probe read.

71. **Sound through the SE's own speaker (20 November).** Until now the ASC was answered in the kernel
   (docs/12) and its samples thrown away; the FIFO was only paced at 22257 Hz so the Sound Manager did not
   freeze (18 November). The user asked for the SE's speaker.
   - *The SE's sound hardware* (MAME's mac128.cpp, `mac_hblank`, `snd_push`, `mac_via_out_a_se`,
     `mac_via_out_b_se`; Guide to the Macintosh Family Hardware for port A bit 3). No sound chip: in every
     horizontal blanking interval the BBU reads one word of a 370-word buffer, the 342 visible lines and
     the 28 of vertical blanking, and the high byte sets the width of a pulse (an LS161 pair counting
     from it), so 370 samples a frame, 60.15 frames a second, 22,255 a second; the low byte is the 400K
     drive's speed PWM. The main buffer starts $300 below the top of RAM ($3FFD00 with 4 MB, $27FD00 with
     2.5, $1FFD00 with 2, $FFD00 with 1: MAME computes it from the RAM size, as it does the screen at
     $5900 below the top), the alternate one $5F00 below, chosen by VIA port A bit 3 = 0 (MAME's macse
     does not model the alternate sound buffer; its Plus does). VIA port A bits 0-2 are the volume (three
     resistors into the amplifier's feedback, so volume 0 is quiet but not silent), port B bit 7 low
     enables the sound; high forces the pulse output to a constant level. `mac.seram=2.5` is now accepted
     (it took whole megabytes only, though its comment named 2.5).
   - *What the IIci side plays.* The startup chime is the ASC's wavetable mode ($801 = 2): $40807040 fills
     the four 512-byte tables with a stepped wave ($40, $FF, $01, $C0 in runs of 64: two periods a table),
     sets $806 to $40 (version 0) and starts the four voices one by one every 300 steps with increments
     $018000, $020000, $018179 and $030000 (9.15 fixed point over a 256-entry period: 260.8, 347.8, 261.8
     and 521.6 Hz, C4, F4, a detuned C4 and C5), then for 30000 steps smooths the tables a little each step
     (the timbre darkens), 14 reads of the VIA apart. The project's ROM patch had cut the steps to 2
     (item 50: nothing played the ASC). System 7's sounds go through the Sound Manager in FIFO mode
     ($801 = 1), both channels, the volume in $806 bits 5-7 from the Sound control panel.
   - *The design* (psmac_board_se.c, "the SE's speaker"). asc_write keeps each channel's FIFO bytes in a
     ring of its own (4096 bytes, core 0 the producer), taking only what the modelled FIFO accepts, so the
     Sound Manager's pacing is exactly as before. The service core plays them: the SE's buffer is written
     in halves of 185 words, byte writes to the high bytes; whenever the SE's play position crosses into
     one half, the other half gets the next 185 samples, the two channels' mean (FIFO mode) or the four
     voices synthesised at the SE's rate as MAME's asc.cpp does (wavetable mode), the last sample held when
     there is none. The play position comes from the SE's vertical blanking: while sound plays the service
     core reads the VIA's IFR every millisecond (no side effects) and takes each CA1 edge, placing word
     342 there (MAME's first line of vertical blanking) and measuring the frame from consecutive edges.
     While the Mac has CA1 disabled (the chime plays before interrupts are on) the service core clears
     the flag itself to see the next edge. At most two halves are written per edge, so the samples go out
     at the SE's own rate whatever the estimate says; past two frames without an edge it runs free. The
     volume is $806's bits 5-7 on PA0-2, PA3 selects the main buffer, PB7 goes low once both halves hold
     fresh samples and high a quarter second after the last one (so no hum between sounds; volume 0 keeps
     it high). Those four bits are driven on the wire only: the service core rewrites every VIA write of
     the Mac's as it executes it (`psmac_se_wire_write`, called from the slot loop in psmac_bus.c) and
     writes the registers itself when they must change, port A through its no-handshake register 15 so
     the VBL flag is never cleared by it; the ROM reads back its own values. On the SE board the kernel
     now gives the chime its 30000 steps back in memory (`psmac_se_rom_fixup`, after the ROM delta, with
     the checksum word adjusted so test 1 passes): about a second on the SE's VIA, 69 s in the testbed.
     `mac.sesound=off` keeps everything as it was: bytes thrown away, the four bits the ROM's, the short
     chime. The report line every five seconds adds `sound: N starts, M samples played, H halves written
     (L late, K held for the next VBL), U underruns, D dropped | speaker on/off, volume v, ASC mode m |
     VBL E edges (C cleared here), frame F us, a half written in W us at most`.
   - *The testbed's transport.* Each bridge request through semihosting is a trap of its own, and a half
     is 185 posted writes: in the first runs a half took longer to write than to play (30% of halves
     "late", sidebands in the beep's spectrum). Posted writes through semihosting are now gathered, up to
     64, into one trap, flushed before any request that wants an answer and whenever the service loop runs
     out of work (psmac_bus.c, `psmac_bridge_flush`); MAME reads the same requests in the same order. The
     GPIO path is untouched: a byte write there is a microsecond or two, a half some 0.3 ms.
   - *Verified* in MAME's `macse_ps` with `-wavwrite` (128 MiB, `mac.rtcsim=dead`, System 7.1 from the
     card's image), the recordings analysed by FFT (Hann window, the strongest peaks). The chime: one start
     in wavetable mode, 1,537,165 samples played over 69 s of the Pi's timer, 3996 VBL edges all seen and
     cleared by the service core (frame measured 16.3 ms), 0 underruns, 0 dropped; in the recording 53 s
     above the threshold (the tail below it as the timbre darkens), peaks at 260.5, 347.5 and 522.5 Hz
     with 695.5 Hz (2 x 347.8), 782.5 (3 x 260.8), 1565, 2086 and 2608 Hz: the chord the table predicts,
     C4, F4 and C5, recognisably the Mac II family's chime. System 7's beep (SysBeep: the Finder's modal
     Find dialog, Cmd-F through the remote control's testbed channel, then a click outside it, twice): two
     more starts in FIFO mode at volume 3, each about 7,500 samples (a third of a second), a tone at
     438-440 Hz with its odd harmonics at 1320 and 2198 Hz, a square wave at A4 (Simple Beep).
     After the first two runs two changes. The service loop called the SE's service only when no request
     of the Mac's was waiting, and the chime polls the VIA without a pause, so the speaker is now also
     looked at after every request (`psmac_se_sound`; a check of the time and the rings when nothing is
     due), which matters as much on the GPIO; and the semihosting batching above. With both (run a5): the
     chime 39 s above the threshold in the recording, peaks 260.5, 349.0 and 521.5 Hz with 695.5, 1042,
     1563.5, 2086 and 2608 Hz; the two beeps 440 Hz with 1320, 2205, 3080 and 3960 Hz (3, 5, 7 and 9
     times 440), the Finder at 71 s instead of 96. Still, in the testbed 42% of the halves were noticed
     late and a half took up to 12 ms to write (MAME drains the FIFO at its own pace), so the recordings
     carry clicks and ±20 Hz sidebands where halves tore; that is the testbed's speed, not the design,
     but the hardware's figures (the report line's "late", "held" and "a half written in ... us") are
     what will tell. `mac.sesound=off` (a6): the old short chime, no sound line, the Finder at 28.6 s;
     the solo board unchanged (Finder at 24.2 s).
     Not verified: anything on the real SE (its speaker, the PWM's polarity and level, the volume steps,
     whether word 342 is where its VBL falls; a wrong guess there costs a quarter frame of margin, not
     sound), sounds other than the chime and the beep, wavetable mode beyond the chime, and the alternate
     buffer (never used: PA3 is held at the main one).

72. **Parameter RAM and clock on the card for the SE's stand-in (20 November).** Item 64's stand-in for a
   clock chip that does not answer kept what the Mac wrote "until the Pi is switched off": AppleTalk, the
   startup disk, Monitors' choices, the volume and the time were lost at every power-off, which the user's
   SE (whose chip reads $FF) now does every evening.
   - *The file.* The solo board's `pram.bin` (item 51) in the card's root: the 256 bytes, then the clock as
     the Mac's seconds since 1904, big-endian, 260 bytes in one cluster. One format for both boards, so a
     card moved between a bench Pi and the SE keeps one set of settings.
   - *Reading* (psmac_board_se.c, `xp_card_load`): before the stand-in serves its first byte, on core 0,
     waiting at most three seconds for the card's first look on core 3, as the solo board does. The clock
     is taken from the file if it is later than the default of 20 November 2026.
   - *Writing* (`psmac_se_pram_take`, called from the card loop in psmac_card.c beside the solo board's):
     a second after the Mac's last change, once the boot is over (the Finder seen, or three minutes), at
     most every ten seconds; and every ten minutes while the Mac runs, so the clock the next start resumes
     from is never older than that. Bytes that are back where they were saved are not a change (the ROM's
     parameter RAM test writes every byte at each start and restores it), a write to the clock is. A copy
     taken while the Mac was writing is left for the next pass (a generation count). `mac.card=ro` reads
     only.
   - *The clock.* The Pi has no clock of its own and the kernel's network stack no time service (no NTP:
     none was added for this), so the clock goes on from the last save: it stands still while the Pi is
     off, and the Date & Time control panel (or the Alarm Clock) sets it, which is saved like any change.
     The four bytes are the "offset" the design asked for: with no time source a saved value and an offset
     against the Pi's timer are the same thing.
   - *The mending rules, applied to what is loaded as to the defaults.* $8A: the file holds what the Mac
     wrote; every read is mended as before (bit 4 cleared, bits 0 and 2 set with more than 8 MiB), so a
     file can never bring back the $38000000 layout. $78-$7B: the Mac's view of the default startup device
     (item 67) is never stored, so the file holds the real choice; the view is laid over it at each start
     as before. The start-up test's failure record ($F0-$F3, $F9 bit 0 with $FB = $8E, item 69) is replaced
     on loading by the defaults' bytes: the ROM writes it again at each start on the SE board (the first
     save held $F0-$F3 00 01 00 02, $F9 01, $FA-$FB 00 8E), and a file from a solo kernel before item 69
     may hold it too. Harmless with the plain IIci's identity (Gestalt 'prty' is 0 and INIT 10 looks no
     further), but not carried from one start to the next. A chip that answers is never replaced by the
     file, the file is not written for it, and the kernel never writes the chip either way.
   - *Lines.* `[PSMAC:SE] stand-in parameter RAM from pram.bin on the card (260 bytes; signature 4e 75 4d
     63; a parity test record replaced by the defaults), clock e7253e5f, from the last save`, or `... the
     defaults (no pram.bin on the card, or no card) ...`, and `[CARD] pram.bin: parameter RAM saved`. The
     clock chip's probe line now says where the stand-in's values come from, and with a chip that answers
     "pram.bin on the card is not used".
   - *Verified* in `macse_ps` with a 64 MB FAT16 card image in QEMU (`CARD=` for run-psmac-qemu.sh, new):
     a first start with an empty card read "pram.bin: not on the card yet" and the defaults, reached the
     Finder at 96 s (the chime's 69 s included) and wrote pram.bin after it (the Mac had changed $46-$48 to
     slot 9's 'PS', $80, and written the test record), clock e7253e5f; QEMU and MAME stopped, a second start
     from the same card (a kernel restart, as at power-on) read it before the ROM's first parameter RAM
     access ("from pram.bin on the card (260 bytes ...; a parity test record replaced by the defaults),
     clock e7253e5f, from the last save") and did not write it again, nothing having changed.
     Two more starts from the same card (a4, a5, and a6 with `mac.sesound=off`) read it the same way and
     left it alone.
     Not verified: the real SE with its card, the ten-minute clock save (no run was that long), a clock
     set from Date & Time, and the solo board with the shared code (its path is unchanged).

73. **The HDMI screen of the SE board, made ready for the hardware (20 November).** The two screens of
   item 62 had run only on QEMU's model of the VideoCore, and item 65 had left one fact unexplained: on
   the user's SE a 32-bit buffer asked for at the HDMI mode's own size stayed black while the firmware's
   boot buffer was on the monitor. The two-screen path was gone through for what QEMU cannot show, against
   the two references:
   - *Upstream Emu68* (`init_display`, support_rpi.c) sends physical size, virtual size, depth 16,
     "allocate buffer" (alignment 64) and "get pitch" in one property message, handing the firmware the
     request's physical address. *Circle* (`CBcmFrameBuffer::Initialize`) sends physical size, virtual
     size, depth, virtual offset (0, 0), "allocate buffer" and "get pitch", hands over the request through
     the VideoCore's uncached alias (`BUS_ADDRESS`: 0xC0000000 on a Pi 2 and 3, as Linux's firmware driver
     does), and writes its 32-bit pixels with an alpha byte of $FF.
   - *What changed.* (1) Every property message, the kernel's and the WiFi module's, now goes through the
     uncached alias (`mbox_send`, alice_net.c's `mbox_tag_`). A bare physical address is the VideoCore's
     L1- and L2-cached view: the firmware may read a stale copy of the request or leave its answer in its
     own cache for a while; item 65's "[WIFI] mailbox tag 10002: error -4 (code 0)", an answer whose code
     word was still 0, looks exactly like that. QEMU models neither cache, and its GPU bus has the same
     aliases, so the testbed cannot tell. The USB DMA (psmac_usb.c, psmac_usbnet.c) already used that alias.
     (2) `psmac_vc_setup` follows Circle's order, adds the virtual offset and, for 32 bits, "set alpha mode:
     ignored" (tag 0x48007; the kernel's pixels carry 0 in that byte, and whether the firmware ignores it
     is otherwise `framebuffer_ignore_alpha` in config.txt; the solo board's 32-bit pictures on the user's
     3B, item 49, say this firmware does, but the tag makes it certain). (3) After any set-up a message that
     only reads (`psmac_vc_query`: physical and virtual size, depth, pitch, offset, pixel order) puts the
     firmware's own view into the log: `[PSMAC:DISP] VideoCore read back: physical 1024x768, virtual
     1024x768, depth 16, pitch 2048, offset 0,0, pixel order RGB: as asked`, or `NOT what was asked`.
     (4) The HDMI screen of the two screens now uses the firmware's boot buffer whenever it already has the
     screen's size, which is the usual case (`mac.screen=` equal to the `hdmi_mode`): it is the buffer the
     splash and the first lines of the log prove on the monitor, and item 65 kept it for the log for the same
     reason. It is 16 bits a pixel, so the conversion writes RGB565 (its path existed for QEMU's 16-bit-only
     answer): the Mac draws in millions, the monitor shows 65,536 colours. `mac.vcdepth=32` asks for a
     32-bit buffer by the new sequence instead, and a `mac.screen=` of another size gets a new buffer either
     way. A Restart's RESET leaves the kept buffer alone, as for the log.
   - *Testbed.* QEMU (solo board, 640 by 480): the read-back says "as asked" for the remade 32-bit buffer;
     every mailbox call (board revision, clocks, power, the WiFi's) answered through the alias. MAME's SE
     with `psmac-se-640x480.declrom` and `mac.screen=640x480`: "two screens ... VideoCore 640x480 x16 pitch
     1280 ...: the firmware's own buffer, kept", read back depth 16.
   - *Not verified on hardware:* whether the black 32-bit buffer of item 65 was the cached mailbox, the
     alpha byte, or something else; the kept 16-bit buffer should not depend on the answer.

74. **The Mac's sound in stereo on HDMI, and a sound card (20 November).** The user asked for the HDMI
   monitor's loudspeakers: the Mac's sound in stereo, the SE's speaker playing as well, from a virtual
   NuBus sound card, the mixing on core 1. Core 1, after the USB start of item 40, only waited in `wfe` for
   the enumerations of item 66; core 0 is the 68k, core 2 the bus, core 3 the services.
   - *Stage A: the ASC on HDMI* (`psmac_audio.c`, new). The ASC is answered in psmac_board_se.c on both
     boards; every FIFO byte it accepts (`asc_write`) is now also copied into a ring per channel for core 1
     (A left, B right, 16 KiB each), beside the SE speaker's rings of item 71. In wavetable mode (the
     chime) core 1 synthesises the four voices from the chip's registers itself, as MAME's asc.cpp and the
     speaker do. A polyphase filter turns the 22,257 Hz into the output's 48,000 (or 44,100, `mac.audiorate=`):
     a windowed sinc, Blackman-Harris, cut off at 0.45 of the input rate, 32 taps by 128 phases in Q15,
     written by `tools/mkfir.py` into `psmac_audio_fir.h` (the kernel keeps no floating point: the JIT owns
     the FP registers). The Mac's FIFO is paced by the Pi's timer (`asc_drain`) and the output by its own
     clock, so the ASC's ratio follows the rings' level, at most a quarter per cent either way, aiming at the
     level the sound started with; a sound starts once the first burst is in. The volume is the ASC's
     ($806 bits 5-7). The chime gets its 30000 steps back on any board whose sound the Pi plays
     (`psmac_se_rom_fixup`).
   - *Stage B: the sound card.* A block and a 32 KiB ring in slot 9's window (psmb.h `struct psmb_sound`,
     $11000 and $12000, reachable in 24-bit mode too): 16-bit big-endian stereo at 44.1 kHz, the Mac
     writing `head`, the Pi `tail`, its volume, state and counters beside them. On the Mac it is **Sound
     PiStorm** (`mac/pisound.s`, an INIT of 2.6 KB in GNU as): a Sound Manager 3 output device component,
     type 'sdev', subtype 'pist', registered at startup when the kernel says something plays the card,
     and named in the Sound Manager's 'odev' preference so that every sound goes there. The shape of an
     'sdev' was read from Sound Manager 3.0's own "Built-in" device in the testbed image (the disassembly
     of its 'sift' resource, for the calls and their order, nothing copied): the dispatcher, the Apple Mixer
     opened in InitOutputDevice with `OpenMixerSoundComponent` (_SoundDispatch $06140018) for the device's
     format (here 'twos', two channels, 16 bits, 44100.0), every source call passed on with
     `DelegateComponentCall`, GetInfo answering 'chan', 'chav', 'srat', 'srav', 'ssiz', 'ssav', 'hvol'
     itself and the mixer the rest, the output device chosen by the preference 'odev' "Output Device"
     (`SetSoundPreference`, $06340018: the Sound Manager's version, the ComponentDescription, the name).
     A Time Manager task every 10 ms takes the mixer's samples with `SoundComponentGetSourceData` and keeps
     the ring 2,816 frames (64 ms) ahead of the Pi; when the mixer has nothing the task stops and the Pi
     plays out what is queued. The extension runs after the Sound Manager's (its name sorts after "Sound
     Manager") and says in the Pi's log what it did; with a Sound Manager before 3.0 (System 7.1 without the
     extension) it says so and leaves the ASC in charge, and when the kernel plays no card (`mac.audio=off`,
     `mac.sndcard=off`, a DVI monitor) it points the preference back at the built-in device.
   - *Output.* `mac.audio=hdmi` (the default): IEC 958 subframes into the HDMI block's MAI FIFO, by a DMA
     channel looping over six blocks of 384 frames (two IEC 958 blocks, 8 ms each), channel from the
     firmware's mask (GET_DMA_CHANNELS), DREQ 17. Set-up after Circle's HDMISoundBaseDevice and Linux's
     vc4_hdmi (read, not copied): the MAI's divider from the HSM clock (CM_HSMDIV over PLLD), N = 128 fs /
     1000 and CTS from the pixel clock (PLLH over 10) for the sink's clock recovery, the MAI format,
     thresholds, channel map and configuration, the audio packet configuration, the audio InfoFrame in
     packet RAM 4, the PHY's random generator on, the MAI enabled. It needs HDMI mode, not DVI: when the
     packet RAM's enable bit is off the log says so and recommends `hdmi_drive=2`, now in the release's
     config.txt. `mac.audio=jack`: the 3B's, 3B+'s and 3A+'s headphone socket, PWM0 and PWM1 on GPIO 40
     (right) and 41 (left), ALT0, the PWM clock at 250 MHz from PLLD, one range per sample, DREQ 5, after
     Circle's PWMSoundBaseDevice; refused on a Zero 2 W, whose GPIO 41 is its WiFi's power. Core 1 fills
     every block behind the one the channel is on. In the testbed (`mac.audiodump=PATH`) the output goes
     to a host file through semihosting, timed by the Pi's timer: QEMU has no HDMI audio, and its DMA model
     ignores DREQ, so a looping channel would never end there.
   - *Core 1.* `psmac_audio_start` runs before the USB start, so the chime, which comes inside the USB
     start's second, is heard; the USB code's waits on core 1 feed the output (`delay_us`), and between
     enumerations core 1 sleeps in `wfe` woken by core 3's `sev` and by the generic timer's event stream
     (bit 13 of the counter, every 0.85 ms on a Pi 3), so it does not spin. Before an enumeration the ring is
     filled with silence, so the DMA plays nothing stale while core 1 is away.
   - *The SE's speaker plays the card too:* core 1 hands the speaker a mono feed at the ASC's rate (two
     frames averaged), which `snd_next` mixes with the ASC's bytes.
   - *Verified in the testbed* (`tools/audiocheck.py`, new: Hann-windowed spectra, standard library only):
     solo board, QEMU, `mac.audiodump=` and `mac.audiotest=3`: 625 blocks of 384 frames every five seconds
     (48,000 Hz); the kernel's test tone 440 Hz left and 660 Hz right with the channels apart by 86.5 and
     87.2 dB; the chime (wavetable, 294,000 samples at 22,257 Hz under QEMU's slow VIA) with peaks at 261.3,
     347.8 and 524.0 Hz and 695.5, 1043, 1565, 2086.5 Hz, item 71's chord. Sound PiStorm under Sound
     Manager 3.0 in the System 7.1 image: "[MAC] PiSound: Sound Manager 3.0; the sound card ... registered
     and chosen as the output device"; `mac.audiotest=card` gave 441 Hz on the left with 1323, 2205, 3087
     Hz and 882 Hz on the right with 2646, 4410 Hz (square waves, odd harmonics), apart by 85.6 and 96.1 dB;
     two System beeps (the Find dialog, a click outside it, through the remote's testbed channel) came
     through the card, 27,648 frames, 440 Hz with 1320, 2200, 3080 Hz, the volume set by the Sound Manager
     ('hvol' $006E006E), nothing through the ASC. With `mac.sndcard=off` the extension pointed the
     preference back at the built-in device and the beeps went through the ASC to the output. MAME's SE
     (`macse_ps`, 32 MiB, `psmac-se-640x480.declrom`, `mac.screen=640x480`, the same System with PiScrn,
     Sound PiStorm and PiColor): the chime from the SE's speaker and the output together, PiScrn's
     arrangement and restart, the Finder at 427 s with the HDMI screen in millions converted into the
     firmware's kept 16-bit buffer (QEMU's VideoCore photograph shows the desktop pattern there), Sound
     PiStorm registered, and two beeps through the card (33,630 frames, no underruns, 440 Hz with its odd
     harmonics) that the SE's speaker played too (its report line: a third start, "speaker on").
     The first SE run found one mistake: the speaker's feed from the card was fed silence whenever the
     card's ring was empty, which kept the SE's speaker "on" and the service core writing its buffer
     halves for ever, and slowed the whole boot; only frames really taken from the ring feed it now.
     A run with `mac.audio=jack` under QEMU stopped core 1 at the first write to the PWM block, which
     QEMU's raspi3b does not have: with semihosting (the testbed) the kernel now refuses both hardware
     outputs and says so.
   - *Seen on the way, not changed:* on the solo board under QEMU, Sound Manager 3.0's built-in device
     goes on writing the ASC's FIFO after a beep, for as long as the run lasts (the beep's tone, smeared,
     with gaps), with or without Sound PiStorm; through the card the same beeps end after a third of a
     second. The MAME SE of item 71 played them a third of a second long through the ASC. The ASC model's
     FIFO status or the missing ASC interrupt under QEMU's slower 68k is the likely place; to be looked at.
   - *Not verified:* everything on hardware: the HDMI audio registers, N/CTS and the InfoFrame on a real
     monitor, the DMA channel, the PWM jack, the PLL readings; the latency (about 50 ms of output ring plus
     64 ms of card ring) as heard; a long sound's drift control on real clocks.

75. **USB flash drives as disks on the Mac (20 November, evening).** The user's plan for USB on the Mac
   is to keep USB on the Pi and show the Mac each device as something it already understands, through
   the slot-9 card. Keyboards and mice already go that way (item 40). Flash drives were next: a stick
   plugged into the Pi 3B appears on the Mac's desktop while the Mac runs, ejects from the Finder, and a
   stick pulled out does not crash the Mac.
   - *What was there.* PiDisk (`psmac_mbox.c`, `mac/pidisk.s`) publishes up to four units in the window's
     device table, numbered in the order the images were found. The Mac learnt of them only at the
     driver's Open: one drive each, marked "fixed disk in place" (disk-in-place 8), with disk-inserted
     events posted until any drive was read. Its eject did nothing, and nothing could be added later. On
     the USB side, Alice68's enumeration (item 40) gives the hub address 1 and the device on port N
     address 1 + N; a device that is neither a keyboard, a mouse nor a hub it addresses and reads, then
     leaves unconfigured (its error -28); it stops once it has a keyboard and a mouse, leaving later
     ports unreset. A full- or low-speed device behind the LAN9514 gets split transactions, one packet of
     at most 64 bytes at a time on channel 0 (start split, complete split, again on NYET up to eight
     times: `dma_packet` in psmac_usb.c). The wired Ethernet's bulk path (item 49) speaks to high-speed
     devices only.
   - *Where the work runs.* Core 1, which already runs every enumeration (item 66) and the sound feed
     (item 74), runs everything a stick needs (`psmac_usbdisk.c`, new): its work never overlaps an
     enumeration, and core 3 (the mailbox, the card, the network) never waits for a slow stick. Core 1
     claims the sticks after each enumeration, before core 3 is let back onto the bus. It resets the hub
     ports the enumeration did not reach, reads every device's descriptors, and configures each device
     whose interface is class 8, subclass 6, protocol $50 (SCSI over bulk-only transport). Other
     mass-storage devices (CBI floppies, ATAPI) are logged and left alone. Its bulk transfers go on
     channels 3 and 4 and its control requests on channel 5, all by DMA through bounce buffers, as
     psmac_usbnet.c does on 1 and 2. psmac_usbnet.c's probe now leaves the sticks' addresses alone, so
     two control transfers never meet on one endpoint 0. Every wait feeds the sound output.
   - *Speeds.* A high-speed stick goes 64 KB per transfer (512-byte packets). A full-speed stick behind a
     full-speed hub goes 32 KB per transfer (the channel takes 1023 packets of 64 bytes). A full-speed
     stick behind the LAN9514 goes through the hub's translator, one packet at a time on channel 3 or 4,
     with the same steps as `dma_packet`, 8 KB per job.
   - *The protocol.* Each command is a CBW, data and a CSW. The recovery follows the class
     specification:
     - a stalled data stage is cleared and the CSW still read;
     - a stalled CSW is cleared and read once more, and a truncated one is read again;
     - a CSW that is not one, a phase error, a CBW that would not go or a transfer that timed out ends
       in a reset recovery (Bulk-Only Mass Storage Reset, then CLEAR_FEATURE(ENDPOINT_HALT) on both bulk
       endpoints);
     - a GET_MAX_LUN that stalls means one LUN, and a CSW sent in place of the data is taken as the CSW.

     These behaviours were read in Neptune's massstorage class (github.com/rondoval/neptune-usb-stack,
     AROS Public License), as a reference only: none of its code is used. The bring-up runs INQUIRY
     (anything but a disk is refused), then TEST UNIT READY with REQUEST SENSE: a unit attention is
     retried, "becoming ready" waited for, and "medium not present" (a card reader with no card)
     looked at again every two seconds. Then READ CAPACITY(10), and (16) when (10) says 0xFFFFFFFF.
     Sectors other than 512 bytes are refused with a line in the log. MODE SENSE(6) reads the
     write-protect bit; a stick that refuses it is taken as writable, and a write it then refuses with
     DATA PROTECT makes the unit read-only. Last, the first 64 blocks are read.
   - *What the Mac is offered.* System 7 reads HFS, and the Finder offers to initialize any disk it cannot
     read: a FAT stick from the user's PC would be one click from being erased. So only HFS goes to the
     Mac:
     - a bare HFS volume ('BD' in block 2), whole;
     - an Apple partition map's first Apple_HFS partition, as for the card's images;
     - an MBR partition of type $AF, or a GPT partition of Apple's HFS type, whose block 2 holds 'BD'.

     FAT, exFAT, NTFS, HFS Plus, Linux and blank sticks stay on the Pi. The log names the partition
     table and the first partition's type, and says why the stick was not offered. `mac.usbdisk=all`
     offers them anyway, as the whole stick capped at 2 GB, HFS's limit on System 7: for PC Exchange,
     or to initialize a stick on the Mac. `mac.usbdisk=off` leaves sticks alone.
   - *The Mac's side.* A stick is a PiDisk unit with a new flag, `PSMB_BD_REMOVABLE`. `psmb_blkdev`'s
     spare word is now `media`, a count that moves for each disk put into the unit. A unit without a
     disk loses `PSMB_BD_PRESENT`. A stick keeps its unit for the session, so a stick pulled out and put
     back is a disk put back into its drive. The driver keeps a VBL task (every two seconds, after the
     boot-time posting) that does what the Sony driver does for a floppy:
     - a unit with a disk whose drive is not yet in the queue, or whose `media` moved, gets its drive
       (`_AddDrive` from the VBL task: it only links the element into the queue) and disk-inserted
       events until the File Manager reads it, half a minute at most;
     - a unit that lost its disk leaves its drive empty (disk-in-place 0), and Prime answers offLinErr;
     - a stick's drive says "ejectable disk in place" (1), so the Finder ejects it, and Control's eject
       sends `PSMB_BLK_EJECT`.

     Prime now maps the Pi's statuses: no disk gives offLinErr, write-protected gives wPrErr. The
     posting is per drive now, where before any read stopped it for all.
   - *The data path.* Core 3 hands core 1 one job at a time (a read or write of at most 64 KB, or an eject)
     and copies the Mac's data in and out of the job's buffer itself; the command stays unanswered
     meanwhile. A stick can take longer than any card image: a slow write, or a bus being enumerated
     again when a keyboard is plugged in. So the command block's spare word is now `progress`, which
     core 3 moves while a command is pending; the driver's spin (item 52's 100,000,000 turns) starts
     again for as long as it moves. Core 3 bounds a command at a minute. A command the Mac stopped
     waiting for, or one cut off by a 68k RESET, is finished on core 1 and dropped without touching the
     Mac's memory. USB units do not count as the card's images for the startup disk (item 67).
   - *Plug, unplug and bus resets.* Plugging or pulling a stick changes a hub port, and psmac_usb.c
     enumerates again (item 66). That enumeration resets every device, so the same stick (same
     vendor, product and serial number) is checked again rather than offered again. With the same
     capacity it carries on, unnoticed by the Mac. psmac_usb.c's look at the ports now notes every
     port that changed (it used to stop at the first), so a stick taken out and put back between two
     looks is a new disk. A stick no enumeration finds is gone: an ejected one quietly, a mounted one
     with a line saying so. A stick that answers no command three times asks for one fresh
     enumeration. Sticks found no longer count as "a device that is not the keyboard" in item 66's
     retries. Writes: nothing is cached on the Pi, so the Mac's write returns after the stick's CSW.
     SYNCHRONIZE CACHE goes to the stick half a second after the last write, and before an eject; a
     stick that refuses it is not asked again.
   - *Two testbed findings.*
     - QEMU 8.2.2 hung for good on a second `device_add` while the guest's cores ran. Its main loop
       waited in `qmp_device_add`'s RCU drain for a vCPU that never left translated code (gdb's
       backtrace). With the vCPUs stopped around the monitor commands (`stop`, `drive_add`,
       `device_add`, `cont`) it did not happen again in the six plugs that followed.
     - The File Manager's "Please insert the disk" is `_SysError` 30 (dsReinsert), which the crash
       recorder of item 53 printed as a crash record. It is now one `[PSMAC:DISK]` line.
   - *Verified* in the solo testbed (QEMU, System 7.1, `-device usb-hub` with a keyboard and a mouse,
     sticks added through the monitor once the Finder was up):
     - A 32 MB bare HFS stick plugged in was on the desktop at the next screenshot, twenty seconds later
       (`docs/img/system71-usb-stick.png`). A 405,264-byte file dragged from it to the startup disk,
       and the Finder's Duplicate of it on the stick, both read back with hfsutils identical to the
       original (md5).
     - Put Away flushed and ejected it: "[USB] disk 0 ... ejected by the Mac (1605 blocks read, 814
       written): safe to unplug", and its icon left the desktop. The `device_del` afterwards was
       quiet.
     - Pulled while mounted with its window open: the drive went empty, and the Finder's copy from it
       stopped with "error of type -65" (no crash). Plugged back in, the same volume came back and the
       copy went through. Pulled again, Put Away removed it without a complaint.
     - An Apple-partitioned stick mounted its Apple_HFS partition, and kept working across a keyboard
       plugged in meanwhile ("answers again after the bus was reset; the Mac's disk carries on").
       Ejected with Command-E it stayed on the desktop offline. Opening a folder on it then asked
       "Please insert the disk: APM Stick" (`docs/img/system71-usb-stick-insert-again.png`), and
       plugging it back in answered the dialog and opened the folder.
     - A FAT16 stick was logged and not offered. With `mac.usbdisk=all` it was offered, the Finder
       asked to initialize it (`docs/img/system71-usb-stick-initialize.png`), and Initialize made an
       HFS volume hfsutils mounts.
     - A stick alone on the root port, at high speed (512-byte packets, 64 KB jobs): the same copy and
       duplicate test, identical.
     - `mac.usbdisk=off`: the stick left alone.

     MAME's `macse_ps` (128 MiB, `mac.rtcsim=dead`, no SCSI disk, System 7.1 as `mac.disk0=`) still
     started from the PiDisk image with the new driver (the Finder at 89 s, 90 s without USB devices:
     the same) and mounted a stick beside it. MAME's parameter RAM was a copy; the testbed's own was
     not touched.
   - *Not verified:* everything on hardware: a real stick behind the LAN9514, the split path for
     full-speed sticks (QEMU has no high-speed hub), card readers, the write-protect switch, sticks
     larger than 2 TB, the real controller's NAK handling on long bulk transfers, and whether a stick's
     own cache survives a pull after SYNCHRONIZE CACHE.

76. **Speedometer 3.23's "bad F-Line instruction" on the SE, and the level-2 interrupt that outlived
   its source (20 November, night).** The user's SE with the se9 kernel (5799de9), the two-screen
   declaration ROM for 1024 by 768, `mac.image=sys710pi.image mac.boot=image`, the full test image
   from the card and the sound card with Sound PiStorm, ran Speedometer 3.23 from the Utilities folder
   and got "Sorry, a system error occurred. 'Speedometer 3.23' bad F-Line instruction", its System
   Information window behind the alert. The same SE had run Speedometer 4 from the user's own BlueSCSI
   System (7.1.2) on an earlier kernel with one screen (docs/12, rating 90.2). No crash record came
   with the report.
   - *Speedometer's own instructions first.* CODE 1 to 8 of Speedometer 3.23 were disassembled. Its
     FPU code is FADD, FSUB, FMUL, FDIV, FNEG, FSIN, FCOS, FATAN, FETOX, FLOGN, FSQRT, FMOVE and
     FMOVEM in ordinary addressing modes, and its Gestalt glue for older Systems does `fnop; fsave
     -(sp)` and compares the frame's first word with $1F18, $3F18, $1F38 and $3F38, as the ROM's
     'fpu ' does (item 46). There is no PMOVE, PFLUSH, PTEST, MOVE16, FMOVECR or coprocessor
     save/restore; the two words objdump calls PRESTORE and FRESTORE in CODE 4 are entries of a jump
     table. It is item 48's set, all on Emu68's native path. Not an instruction the JIT lacks.
   - *The testbed, as the user had it.* MAME's `macse_ps` with 128 MiB, first the se9 kernel and its
     own declaration ROM, then main (262c344) with `psmac-se-1024x768.declrom`; a copy of the user's
     image on a 256 MB FAT32 card image (`CARD=` for run-psmac-qemu.sh) with `mac.image=` and
     `mac.boot=image`, Speedometer 3.23 added to Startup Items; `mac.audiodump=/dev/null`, because
     without an output the kernel plays no card and Sound PiStorm leaves the ASC in charge ("the Pi
     plays no sound card"), which was not the user's case; MAME's parameter RAM a private copy.
     The first start made PiScrn's arrangement and restarted, the second reached the Finder at 225 s.
     Speedometer was driven through the remote's testbed channel (`mac.remotefile=`): its splash, the
     shareware notice, the four pages of System Information (68030, 68882, 68030 MMU, 131072K; 32-bit
     QuickDraw 2.30 at 1 bit on 512 by 342; System 7.1.6; 32-bit addressing), Run ALL Tests (Command-A,
     the startup disk for the disk test): "The tests are done!", no exception logged, no crash record,
     and a dump of the Mac's 128 MiB afterwards held no nested interrupt frames. Run ALL Tests did the
     same twice more on main (with the counters below). The crash did not reproduce.
   - *What the testbed did show.* Item 48's runaway needs a level the JIT still sees after its source
     has gone, so the kernel now counts the interrupts the 68k takes (ExecutionLoop.c's ProcessIRQ, a
     few counters and no calls; one heartbeat line, `[PSMAC]   interrupts taken: level 1 N, 2 N, 4 N,
     other N; taken again at once N; nested N bytes deep`). "Taken again at once" is the same level
     at the same PC with the same stack: an RTE that went straight back into the handler. "Nested" is
     the same level at the same PC with the stack lower by the same stride each time: item 48's
     frames. On main, at the Finder with Speedometer up, level 2 was taken 2,200 to 6,200 times in five
     seconds, 87 to 95 per cent of them again at once; during Run ALL Tests up to 27,107 in five
     seconds, 26,844 of them again at once. The card's VBL interrupt is 60 a second, 300 in five
     seconds. On the solo board, with the same kernel and image, level 2 was 296 to 300 in five
     seconds.
   - *The cause.* On the SE board the IIci's level 2, the RBV, is the kernel's own
     (psmac_board_se.c): its slot flag follows the card's interrupt line, which the screens' VBLs, the
     network board and the input ring raise and the Mac's slot handlers clear by writing the slot-9
     window, Pi memory, without a bus cycle. The level the JIT tests (INTF.IPL) was stored only by the
     cycles on the wire (the SE's VIA and SCC) and by the service core's poll: 20 times a millisecond
     on the GPIO, once a millisecond in the testbed. The ROM's slot dispatcher ($40806EAA) reads the
     RBV again after each slot handler, and on the solo board that read stores the level since item
     48. On the SE board it did not: item 48's fix added the RBV's refresh for the solo board only
     (`if (psmac_board_solo)`), and its text says the SE board was not affected because each bus
     cycle's reply carries the motherboard's level, which is true of the VIA and the SCC and not of the
     RBV, the kernel's on that board. So after every VBL the level-2 handler's RTE went back into the
     handler, which found nothing, until the next wire cycle or poll; and when the handler returns
     with a deferred task queued and the Deferred Task Manager busy, System 7.1's patch at $6E4 (`andi
     #$F8FF,sr; rts` before the handler's own RTE) takes the stale level inside the handler, a level
     and 44 bytes of stack deeper each time, until the poll: item 48's runaway, which ended in "bad
     F-Line instruction" in Speedometer and in the Finder (items 48 and 53). The test image queues
     deferred tasks from Riptide's stack (its Time Manager task queues the next run while one is still
     going) and from Lagoon EtherTalk. The testbed's quiet network never lined one up with a VBL in
     these runs ("nested 0" throughout), but on the Pi each nested entry costs a fraction of what it
     costs under QEMU, and 50 microseconds of them can run a few tens of kilobytes down an
     application's stack into its heap. The two screens double the VBL interrupts; the earlier
     Speedometer 4 run had one screen and a System without Riptide or Lagoon.
   - *The fix* (`psmac_board_se.c`, `psmac_bus.c`): on the SE board every RBV access stores the level
     as the poll does, the SE's last level from the wire combined with the RBV's, and the wire's
     stores go through the same function (`psmac_se_set_level`) under one lock, so that neither
     stores a level the other has just made stale. The solo board is unchanged.
   - *Afterwards*, the same SE testbed and image: level 2 never more than 319 in five seconds at the
     Finder and through Run ALL Tests (300 while both screens run), again at once 6 to 50 in five
     seconds (level 1 entries in wait loops, mostly, as on the solo board's 3 to 62), nested 0; "The
     tests are done!"; the Finder at 205 s as before.
   - *Not known:* whether the user's crash was this. Their kernel had the hole, their image the
     deferred tasks and their declaration ROM two screens, but there is no crash record. What would
     settle it, from `aurora68.log` on the card (written after every crash record): the `[CRASH]` block
     (the vector, the PC and its region, the stack, the last PCs; item 48's signature is an F-line or
     illegal instruction at a PC in a stack, then a jump into the ROM's error code), and from the new
     kernel the `interrupts taken` lines while Speedometer runs. One thing the testbed cannot show:
     on the GPIO the VIA's level comes back with the cycle that clears its flag, read a moment after the
     write; if the CPLD or the SE's interrupt lines are slower than that read, level 1 could stand
     stale the same way. Level-1 "taken again at once" or "nested" on the hardware would show it.

77. **2560 by 1440, any HDMI size, and declaration ROMs from the card (20-21 November).** The user's new
   monitor is a Dell UP2716D, 2560 by 1440; their SE had run two screens on hardware at 1024 by 768 and
   1920 by 1200 (item 73, the se9 kernel). docs/10, "2560 by 1440" and "Any size", is the long form.
   - *The monitor.* 60 Hz at that size needs about 241 MHz of pixel clock, beyond a Pi 3's HDMI; 30 Hz
     with CVT reduced blanking is about 121 MHz: `hdmi_group=2`, `hdmi_mode=87`, `hdmi_cvt=2560 1440 30 3 0
     0 1`, `max_framebuffer_width=2560`, `max_framebuffer_height=1440`. Whether the monitor accepts it was
     being checked by the user while this was built.
   - *What stopped at 1920 by 1200.* `mac.screen=` (512..1920 by 342..1200); the big region behind
     $90000000, 9 MiB, where 2560 x 4 x 1440 needs 14.1 MiB; the declaration ROM size lists; the remote's
     PNG width (2048). The super slot space has 256 MiB, so the region's address range was never the limit,
     only the Pi RAM behind it: it now grows with the screen (9 MiB up to 1920 by 1200 as before, then the
     32-bit frame rounded up to a MiB, 15 MiB here, 32 MiB at most), so millions fit and nothing was capped
     at thousands. QuickDraw's rowBytes limit ($3FFE) holds 2560 at 32 bits (10,240). The firmware's 16-bit
     buffer is 7.4 MB (4.6 at 1920 by 1200) inside `gpu_mem=64`; a 32-bit one (`mac.vcdepth=32`) adds
     14.7 MB, and `gpu_mem=128` is the first thing to try if its read-back says `NOT what was asked`.
   - *The copy.* Scaled from item 49's 20 ms for a 1920 by 1200 frame in millions, a 2560 by 1440 one is
     some 22 ms of core 3 into the 16-bit buffer and 33 ms into a 32-bit one: at 30 a second, most of the
     core that also runs the disk, the network and the remote. The conversion now measures its bands and
     starts the next frame no sooner than the last one's busy time after it ended (half the core at most);
     frames under 1/60 s are unaffected. The 32- and 16-bit loops into the common buffer depths lost their
     per-pixel branches. The heartbeat's display line gained `VideoCore N frames in 5 s, longest U us in B
     bands`, the number a Pi 3 has to supply.
   - *Any size* (the user's next request, the same evening: a card that follows config.txt). The kernel
     rewrites the video sResource of the HDMI card ($80, slot $A) or of a one-screen card ($84, slot 9) in
     Pi RAM before the Slot Manager reads it: each mode's VPBlock gets the screen's bounds, its rowBytes
     and the vpBaseOffset of its place by the display block's own rule (one function, two users), a depth
     that fits nowhere leaves the list, and the CRC is made again. With no `mac.screen=` the size is the
     firmware's. Checked on the host first: a harness compiling the kernel's `declrom_resize` turned a 1024
     by 768 file into slot $A ROMs byte for byte equal to mkdeclrom.py's own for 640x480, 1366x768, 1920x1200,
     2048x1152 and 2560x1440, and at 4096 by 2160 left out millions (16,384-byte rows) with a valid CRC.
     Rows are padded to a long (1366 at one bit: 172 bytes, not 171); every older size is a multiple of 32
     wide and no existing file changed. The 1-, 2- and 4-bit conversion stopped writing up to seven pixels
     past a row that ends inside a byte. `psmac-se.declrom` (`aurora68-se.declrom`) is the one file a
     container needs; exact-size files are still preferred.
   - *Declaration ROMs from the card's root*, taken before the container's on a tie. The ROM must be in
     place before the 68k's first instruction, and the card has been core 3's alone (psmac_card.c): the one look
     is made on core 0 before psmac_alice_init starts core 3, and card_start takes over the mounted card.
     Only after a container boot, since a bare-ROM testbed run would wait 1.5 s for a card; `mac.cardrom=off`
     ignores the card. A release's card root holds every declaration ROM of the release, among them the
     screenless `aurora68-wifionly.declrom`, which the old rule ("the first unsized file") could have taken
     for a size no file names, leaving the Mac without a screen: a chosen file is now looked into, and one
     without a video sResource goes last.
   - *PiDepth HDMI N* sets the second screen's depth (plain PiDepth sets the main screen's, the SE's one bit).
   - *Tested* (MAME `macse_ps`, System 7.1, QEMU's VideoCore started at the HDMI size with
     `-global bcm2835-fb.xres/yres`, no `mac.screen=`): 2560 by 1440 from the card's `aurora68-se.declrom`
     over the container's 1024 by 768 file, PiScrn's restart, the Finder and PiColor in millions, all six
     depths through PiDepth HDMI; 1366 by 768 at all six depths (rowBytes 172 ... 5464); 2048 by 1152 in
     millions; 1024 by 768 from its own file without a card, unchanged; the solo board at 2560 by 1440 from
     the 640 by 480 file, all six depths into a 32-bit VideoCore buffer; a card with `aurora68-wifionly`
     listed first, where `aurora68-wifi` was taken. QEMU's screendump shears a 1366-wide 16-bit buffer (its
     display's stride is not the 2732 its mailbox reports); the buffer itself, read by the remote, is right.
   - *Not verified on hardware:* the 30 Hz mode on the UP2716D, the firmware's 2560 by 1440 buffer within
     `gpu_mem=64`, the conversion's cost on a Pi 3, the early card look on the real sdhost controller (the
     same code card_start always ran, run sooner, on core 0).

78. **Speedometer 3.23 again: a pointer disposed of twice, and a Memory Manager that looked for it below
   16 MB (21 November).** The user's SE with the se11 kernel (ba004d5) ran Speedometer 3.23 for a long
   time and got a crash record: an F-line exception at PC $FFFFFFFF in "Speedometer 3.23", D1 $07FDA01F,
   D3 $55555555, A0 $00FD7A4E, A3 $4080DB50, A4 $55555599, A6 $00555555, the last PCs in the ROM between
   $4080D3A0 and $4080DC5C. The interrupt watch of item 76 was normal (level 2 about 330 in five seconds,
   nested 0): not that runaway.
   - *The reading, checked against the ROM.* D1.W $A01F is _DisposPtr. Its ROM entry ($4080D3A0) pushes
     $44, its offset in the zone's table of routines, and jumps through $1EE4 to the dispatcher for calls
     that take a pointer ($4080DC2E; handles have a twin at $4080DC6E through $1EEC). The IIci ROM has one
     Memory Manager for both block layouts, 24-bit (8-byte headers, routines at $1E00) and 32-bit (12-byte
     headers, $1F00); low memory $1EFC holds its flags, read from parameter RAM byte $8A at start
     ($4080CC64): bit 2 the mode the Mac starts in, bit 0 the layout used now. The dispatcher checks the
     block in the current layout ($4080DB9C: the tag byte, 0 for a free block, -111; the zone the header
     names; and that zone's first block's back pointer, zone+60 or +56, which must be the zone, -113),
     and when that fails it flips bit 0 and checks again in the other layout, with the pointer masked to
     24 bits and a bus error handler at vector 8 ($4080DB50, which makes a faulting read return 0). If a
     check passes it jumps through the zone's table: the long at zone+32 (0 for $1E00) plus the offset.
     Speedometer's pointer $07FD7A4E was free (tag 0): -111, then the retry at $00FD7A4E. With 128 MB
     that is RAM, and it held $55 bytes, as did the "zone" at $00555555 the header named. The tag $55 says
     nonrelocatable, the zone's back pointer $55555555 masked is $555555, the zone itself: every test
     passed, the table pointer was $55555555, A4 = $44 + $55555555, and the long there, in the IIci's
     I/O space where the SE board answers nothing, read $FFFFFFFF. A pointer disposed of twice, by
     Speedometer or something on its behalf; its other addresses on the stack ($07EF382C, $07EDB028) are
     in its own heap.
   - *Any uniform fill from $40 to $7F does it*, because each value the checks read is the fill masked to
     24 bits, which points at more of the same fill. Zeros do not (tag 0: free). Nor does what the ROM's
     cold-start RAM test leaves on a real IIci (the three-byte pattern $6D $B6 $DB): its tag can be $6D,
     but the back pointer then has to land on the right phase of the pattern 56 bytes on. Where the $55
     came from was not found. Not from the ROM: item 50 skips the RAM test, and nothing else in it writes
     $55555555. Not from the kernel: it writes nothing into the Mac's RAM before the 68k starts but the
     reset vectors. Not in the testbed: QEMU's memory starts as zeros. On the Pi it is whatever the
     DRAM held when the kernel handed it to the Mac (power-on contents or the firmware's), or what an
     earlier session left: the Mac's restart does not clear it.
   - *A real IIci.* With 16 MB or less a pointer's high byte is zero in 32-bit mode, so the retry looks at
     the same address in the other layout and fails as the first check did: DisposPtr returns an error
     and nothing happens. Only with more than 16 MB does the mask send the retry somewhere else, and an
     IIci with 32 MB or more has the same hole, closed in practice by what its memory holds.
   - *Reproduced* with a test program, DisposeTest (`mac/disptest.s`, `make -C mac DisposeTest`, in
     Startup Items): it disposes of a pointer, disposes of it again (-111), then fills the pointer's
     24-bit image, -16 to +64, and $00555555 -16 to +96 with $55 (interrupts off, the bytes saved) and
     disposes of it a third time. The first version allocated its save area after freeing the pointer,
     got the same block back and disposed of a live one; it now allocates everything first. On the
     unpatched kernel (ba004d5) both testbeds stopped exactly where the user's SE did: PC $FFFFFFFF,
     D1 $07F8A01F, D3 $55555555, A0 the masked pointer ($00F487FC on the MAME SE with 128 MB,
     $00F4D164 on the solo board), A3 $4080DB50, A4 $55555599, A6 $00555555; the long at $55555599 reads
     $FFFFFFFF on both boards. (With interrupts off no exception record came; the 68k sat at $FFFFFFFF.)
   - *What the 24-bit retry is for.* It lets one ROM serve both layouts: a block of the other kind is
     found by trying the other way. Whether System 7.1 ever keeps a 24-bit zone while the 68k is in 32-bit
     mode was not settled, and the fix does not depend on it:
     a 24-bit zone lies below 16 MB, and in 32-bit mode the 68k uses an address as it is, so a pointer
     or a handle whose high byte is not zero cannot be in one.
   - *The fix*, a ROM patch the kernel applies at load (`rom/patches/iici.json`, docs/06 §2b): the two
     retries ($4080DC5C, $4080DCCE) jump to stubs in the zero padding at 0x62A40 and 0x62A80, which retry
     as the ROM did except when MMU32Bit ($CB2) is set, the failed check was the 32-bit one and the
     pointer (or handle) is above $00FFFFFF: then the 32-bit check's error is returned (-111 for a freed
     block). 24-bit mode, addresses below 16 MB and every call whose first check passes take the ROM's
     own path. Checksum 36AC1C28. Each item has its `expect`. A container made by make-container.py holds
     the ROM it patched then (369A5A97 and earlier); the kernel now brings such an image up to date too,
     since the delta is a superset of every earlier set (checked for 368FAA5C, 369A8139 and 369A5A97: the
     result is byte for byte the current image), and copies anything else back as it came (docs/06).
   - *Afterwards.* DisposeTest on the patched kernel: the ordinary calls 0, the second DisposPtr -111, the
     third, with the $55 fill, -111 and MemErr -111, and a bad handle above 16 MB with its image filled
     the same way -111, on the MAME SE (128 MB, two screens) and on the solo board (128 MB); both went on
     to the Finder. A 24-bit boot (the MAME SE with 8 MB and parameter RAM $8A bits 0 and 2 clear,
     MMU32Bit 0): the second DisposPtr -111 through the stub's 24-bit path, the Finder. (The solo board
     with mac.ram=8 still started in 32-bit mode, its parameter RAM's $8A being $05.) Speedometer 3.23's
     Run ALL Tests on the MAME SE with 128 MB and both screens: "The tests are done!", no exception.
     Rebased on item 77's kernel, the same SE: DisposeTest as above, then the user's own Speedometer
     4.02 (the one that ran on their SE from its BlueSCSI disk), Run ALL Tests: "The tests are done!".
   - *A card that was never mounted.* That rebased run first found no disk image: "[CARD] SDSC card,
     FAT16 at sector 0, 0-byte clusters". Item 77's early look for declaration ROMs runs only when the
     Pi booted from a container, and card_poll_locked marked it done (early_done = 2) before calling
     card_start, which then took the early look's results, two zeros, for a card nobody had initialised.
     On hardware the look always runs, so only the testbed (a bare ROM as initrd, `CARD=`) met it. The
     mark is now set after card_start (`psmac_card.c`); the run above is with that.
   - *PiDisk's log.* The user's 64 KB log had 1,790 lines, 1,300 of them "PiDisk: prime": Prime logged
     every read and write, through an INFO command each, and pushed everything else out. Prime, Control
     and Status now log only the first six requests after Open, and Prime's errors the first sixteen times
     ("PiDisk: prime error -NNN"). A boot to the Finder and Run ALL Tests now leave five such lines where
     they left about 1,200. The other drivers were already quiet: .ENET stops after 60 lines, PiInput's key
     trace and PiVideo's control trace after 48, the others log at open or once; WiFiMenu's per-call
     log is compiled only with WM_DEBUG.
   - *Not verified on hardware:* the patched ROM on the user's SE; Speedometer 3.23's own double dispose
     (whether the testbed's runs reached it is not known: on the patched ROM it leaves no trace, and
     the testbed's memory holds zeros where the user's held $55); the source of the $55 fill.

79. **WiFi stopped the SE's service core, and an old declaration ROM on the card (21 November).** The
   user's SE (classic PiStorm, Pi 3B, kernel d9ff341, `mac.console=hdmi`, the early card look on, two
   declaration ROMs and the System 7.1 image on the card) with `wifi.ssid= wifi.psk= wifi.country=XX`
   in cmdline.txt never started: the SE's screen kept its power-on stripes, and the HDMI log repeated
   `[WIFI] starting: starting the WiFi chip (chip 0 rev 0, SD 0 MHz)`, 226 card reads (the early look and
   the FAT), `sys710pi.image: ... 0% read from the card`, no mailbox commands, the 68k in the IIci ROM's
   SCSI selection loop at $4080773E, and `service loop: 0 turns/5 s` with every part at 0 us (one earlier
   heartbeat: card 63,706 us, network 471,020 us). Core 3 had stopped for good. With `wifi=off` instead
   the Mac reached the question mark (below). WiFi had never run on the SE board before; on the user's
   bench Pi 3B (solo board) it had, in releases before the USB start moved to core 1 (item 50, 19
   November).
   - *The cause.* The WiFi is a coroutine on core 3 (alice_net.c): core 3's loop switches into it in
     `alice_net_poll`, and it switches back from its long waits (`an_yield`, through `wifi_udelay` and
     `wifi_relax`). Whether to switch was decided by `in_wifi`, one global for the whole Pi. The mailbox
     call `mbox_tag_` yields while it waits for the firmware, and it is not only the WiFi's: core 1's USB
     start asks the firmware to power the USB controller through it (`alice_mbox`, SET_POWER_STATE with
     its wait flag, psmac_usb.c), and core 0's early card look reads the board revision through it. When
     core 1 waited there while core 3 was inside the coroutine (`in_wifi` 1), core 1 "yielded": it cleared
     `in_wifi`, saved itself into the coroutine's context and loaded core 3's main context, and from then on
     ran core 3's loop on core 3's stack, while core 3 stayed in the coroutine with `in_wifi` 0, where
     every yield returned at once and every wait became a spin. What happened next depends on the order of
     the switches; in the bad orders two cores run on one stack, or a core loads a context while the other
     is still writing it, and core 3 never comes back. The timing explains why it struck now: with the
     early look (item 77) card_start takes the mounted card on core 3's first turn (63 ms) instead of
     initialising it (some hundreds of ms), so the WiFi's start, whose first 170 ms are the radio's power
     sequence of yields and its mailbox calls, coincides with core 1's USB power request.
     A second fault of the same call: it yielded with the Pi's mailbox lock (`vc_mbox_lock`, support_rpi.c)
     held. Every other user of that lock waits for it without yielding (the card's clock rate, the HDMI
     screen's frame buffer calls, core 1's sound): on another core they spun until core 3's loop came back
     to the coroutine, and on core 3 itself one of them would have waited for ever.
   - *Not the cause.* The country: `XX` would only have reached the firmware after the chip had started.
     The pins: the WiFi's GPIO 34-39 (GPFSEL3), 43 and the expander's WL_ON do not overlap the PiStorm's
     GPIO 0-27 (GPFSEL0-2, whole-register writes on the bus core); the SD card's 48-53 are left on the
     sdhost when the early look put them there. The early look left no lock taken (it runs before core 3).
   - *The fix* (alice_net.c, `#ifdef PSMAC`). The coroutine belongs to the core that switched into it
     (`wifi_core`, from MPIDR): `an_yield` and `wifi_udelay` switch only there (`an_on_coroutine`), so core
     1 and core 0 simply wait in the mailbox call, bounded by its limits. The mailbox call never yields with
     the lock held: the coroutine takes the lock with `spinlock_try_acquire` and yields between tries (at
     most a second), then waits for the answer without yielding for at most 100 ms (the firmware answers in
     well under a millisecond), reads the answer before releasing the lock (the buffer is shared by every
     core that calls it), and is not asked three more times after a timeout; other callers keep their 2 s.
     `mbox_busy` (the -9 that `alice_mbox` returns) now means "someone holds the mailbox". psmac_card.c's
     card clock no longer uses support_rpi.c's unbounded `get_clock_rate`: the core clock is asked once
     through `alice_mbox_once`, kept, and 400 MHz is assumed without an answer (a slower card clock, never
     a faster one). A WiFi chip that does not answer says so in plain words, `the WiFi chip does not answer
     (SDIO): WiFi off, the Mac carries on` (or `WiFi chip not recognised: ...`), and nothing tries again on
     its own; PiWiFi's Join or a restart does. `wifi.country=` must be two letters A-Z; `XX` is reported as
     the instructions' placeholder and the firmware keeps its default.
   - *The watch* (alice_psmac.c, called from the bus core, which kept going here). Core 3's loop marks each
     part of its turn (`mailbox`, `card`, `network: the WiFi's turn`, `network: the Ethernet`, `USB`,
     `display`, ...); when it has made no turn for 2 s the bus core prints `[PSMAC] WATCH: core 3's service
     loop has made no turn for N s: it is in "network: the WiFi's turn" (the WiFi: "pins and power")`, again
     every 10 s, and `core 3's service loop turns again, after N ms` when it does. The heartbeat's service
     line gains `the WiFi's longest turn U us, at "..."` when one of the WiFi's turns between two yields took
     20 ms or more, the part of "network" that is the WiFi's.
   - *The early look* (psmac_card.c) is bounded too: the root's walk stops after a second, and a card that
     does not answer or has no FAT partition is left as if untouched (early_done 0, state 0), so card_start
     starts it afresh with its own reset on core 3 and the container's declaration ROM serves meanwhile.
     789e265's fix (the early look's results taken only when there was one) is kept; it also explains the
     user's `mac.cardrom=off` boot of d9ff341, which reached the question mark: with no early look the card
     was never initialised on hardware either.
   - *The question mark with `wifi=off`.* The user's card root held an older release's declaration ROMs
     beside the two new ones: aurora68.declrom, -WxH, -wifi, -wifionly, -wifi-WxH (9,016 bytes, an old
     build), -se-WxH, -se and aurora68-512x342.declrom. On the SE board aurora68-512x342 and
     aurora68-wifi-512x342 rank the same (one-screen, the SE's size), and a tie went to the last one listed:
     the old WiFi-only file, whose PiDisk entry has no boot record (262c344 added it), so the Slot Manager
     had nothing to start from the image and the Mac showed "?" though the kernel had the image ready.
     declrom_choose now looks into the file it is about to take, as it already did for a screen: one without
     PiDisk's sRsrcBootRec (entry 6 of sResource $80) goes behind every file that has one and is taken only
     if nothing else will do, with a `***` line saying the Mac cannot start from a disk image; at the same
     rank the full card beats a file with "-wifi" in its name (it serves Pis without a wired port too, item
     49's rule drops its wired card there), then the card's root beats the container, then the last listed;
     and one line lists every other file and why it was passed over (`chosen over: aurora68-wifi-512x342.declrom
     (its PiDisk has no boot record (an older file): no startup disk from an image), aurora68-se.declrom (the
     two-screen card), ...`).
   - *Test options.* `mac.vcslow=US` makes alice_net.c's mailbox call take the answer no sooner than US
     microseconds after the request, as a real VideoCore's comes (QEMU's comes at once, so no caller ever
     waited in that loop in the testbed, and the race could not happen there). `mac.cardfail=early|all`: the
     card does not answer (1.5 s, as a missing one), for the early look only or for every start.
   - *Reproduced, then fixed* (QEMU, solo board, a container with the 3B's WiFi firmware so that the start
     runs, no WiFi chip: QEMU's Arasan host has nothing on it). The old kernel with `mac.vcslow=500` alone
     booted (the USB start's one request came before the WiFi's start); with `mac.vcslow=500
     mac.mboxstress=15` as well it stopped as the user's SE did, the same lines: `[WIFI] sleep clock: ...`
     as the last WiFi line (the expander's WL_ON request, the first mailbox call of the start), `starting:
     starting the WiFi chip (chip 0 rev 0, SD 0 MHz)`, `service loop: 0 turns/5 s, longest: mailbox 0 us,
     card 0 us, network 0 us, ...` from then on, and the stress's own closing line never printed (core 1
     was lost too). The new kernel with the same words: `the WiFi chip does not answer (SDIO): WiFi off, the
     Mac carries on`, the Finder, 9,400 calls from core 1 with 4 that found the mailbox busy and none
     failed, `wifi.country=XX is the instructions' placeholder`. `wifi=off`: the Finder as before. The
     simulated radio (`mac.wifisim=TestNet:... wifi.ssid=TestNet`): joined at boot, "connected".
     MAME `macse_ps` with the user's words (`mac.console=hdmi mac.image=sys710pi.image mac.boot=image
     mac.logsave=10`, WiFi words with `XX`), a container with the IIci ROM, aurora68-512x342.declrom and the
     WiFi firmware, and a card (`CARD=`) holding the image, aurora68.declrom, aurora68-se.declrom,
     aurora68-512x342.declrom, aurora68-wifionly.declrom and an aurora68-wifi-512x342.declrom built without
     PiDisk's boot record, in that order: aurora68-512x342.declrom from the card taken, `chosen over: the
     container's aurora68-512x342.declrom (the card's root wins a tie), ..., aurora68-wifi-512x342.declrom (a
     WiFi-only card ...)`, the WiFi given up, `PiDisk boot: the card's image is the startup disk`; with the
     HDMI screen as a second screen (no `mac.console=hdmi`) and `mac.vcslow=500 mac.mboxstress=15`,
     aurora68-se.declrom, the image as the startup disk and the Finder at 190 s (the testbed's FAT32 card has
     512-byte clusters, and the image came in slowly). A card with only aurora68.declrom and the old file:
     `aurora68.declrom ... taken`, the old one passed over for its missing boot record; with only the old
     file: taken, and the `***` line. The watch printed `WATCH: core 3's service loop has made no turn for 2
     s: it is in "card"` and `turns again, after 4252 ms` in those runs: card_start's first look at a 96 MB
     image in 512-byte clusters (the FAT chain walked on core 3), which the user's card, with 32 KB
     clusters, did in 63 ms. `mac.cardfail=early` with the card: the early look failed after 1.5 s, the
     container's declaration ROM served, card_start initialised and mounted the card on core 3 and found
     the image, the Finder; `mac.cardfail=all`: no card, the Finder.
   - *Not verified on hardware:* the WiFi start on the SE (the chip's power through the expander, the Arasan
     host beside the PiStorm), the firmware's real answer times in the mailbox call (the 100 ms limit), and
     the watch on the HDMI console. The race itself was shown only with the stress option; on the user's Pi
     the USB start's single power request, which waits for the controller's power, is enough by the timing
     above.
   - *On the real SE, the same afternoon (kernel 34283e9, "se12"):* with the WiFi words back in
     cmdline.txt the Mac started, the WiFi joined the owner's network, and the owner found the Mac's network
     "way better" for latency than before. The SE was running both screens (the HDMI one at 2560 by 1440)
     with the image on the card as its startup disk.

80. **IPv6 beyond the link lost on the SE's WiFi: the receive filter asked for too early (21 November).**
   With se12 the owner reported that IPv6 from the browser to hosts on the Internet no longer worked,
   where on 19 November Internet Explorer had reached an IPv6-only site over the bench Pi's WiFi
   (riptide docs/MAC.md). Reading the WiFi's command handler (`alice_net.c`, AN_CMD_FILTER): the Mac's
   `.ENET` driver asks for all multicast as soon as a multicast address is registered (`mac/enet.s`
   set_filter), and Riptide registers IPv6's all-nodes and solicited-node groups when it opens its
   interfaces. The handler applied that to the chip only if the chip was already up, and otherwise
   answered and forgot it, leaving the Broadcom firmware at its default of no multicast. On the bench the
   chip was up before Riptide opened; on the SE, since item 79, the WiFi comes up later than the Mac's
   extensions. Without multicast no router advertisement arrives (no global address, no default route)
   and the router's neighbour solicitations for the Mac's address go unanswered. The wired port was never
   affected: the LAN9514 path passes all multicast. The wish is now kept and applied when the chip
   comes up (`wifi_filter_apply`, logged "receive filter as the Mac asked before the chip was up").
   Built, not testable in QEMU (no chip; the simulated WiFi keeps its own filter). To check on the SE:
   in the Riptide Command Terminal, `ifconfig en1` should show a global IPv6 address beside the link-local
   one, and `ping6` to an outside IPv6 address should answer.
   - *Confirmed on the real SE the same afternoon* (kernel a99cd0f, "se13", over the WiFi): the owner
     reported "That fixed it": IPv6 from the browser to hosts on the Internet works again, as it did on the
     bench Pi on 19 November.

81. **PiDisplay: the HDMI monitor's EDID, its resolution and rotation chosen on the Mac (21 November).**
   With the UP2716D on the SE (item 77) the user asked for a Mac program to choose the HDMI resolution and
   rotation, read the monitor's details and see which resolutions suit it; the design (EDID through the
   mailbox, a file of the kernel's own that config.txt includes, a Pi restart with a keep-or-revert
   question, rotation in the copy) was agreed first. docs/10, "PiDisplay", is the long form.
   - *The EDID.* The firmware's property tag 0x00030020 hands out the EDID block by block
     (`psmac_vc_edid_block`). `psmac_edid.c` (pure C; `tools/edid_test.c` runs it on the host in `make -C mac
     check`) parses the base block, the CEA-861 extension (VICs, short audio descriptors, speaker
     allocation, the HDMI vendor block) and judges every mode against a Pi 3's pixel clock: 162 MHz
     (Raspberry Pi's documentation names 1920x1200 at 60 Hz reduced, 154 MHz, as the top mode before the
     Pi 4; the firmware lists 1600x1200 at 60 Hz, 162 MHz; `mac.hdmiclock=` moves it). Too fast offers CVT
     reduced blanking at the mode's refresh, 50 or 30 Hz; VESA's own CVT figures check the integer formulas
     (173.00, 241.50, 154.00 MHz). QEMU has no monitor, so `mac.edidtest=sample` gives a made-up 27-inch
     2560x1440 HDMI monitor with sound (built in code, not copied from any real EDID), `=FILE` any EDID.
   - *The file.* config.txt is never written. One line at its end, `include aurora68-display.txt`; the
     kernel writes that file (the old one as `.bak`) through the card writer, with VFAT long-name entries
     when it is new (`lfn_create`, psmac_card.c), and reads config.txt and the file on core 0 before the
     68k starts, so it knows the mode in force, whether the include is there or overridden, the rotation
     and whether a new mode waits to be confirmed.
   - *The restart.* `PSMB_INFO_DISPRESTART`, then the Shutdown Manager's restart; at the 68k's RESET the
     kernel saves the log to aurora68.log, waits for the card to be idle (the disk image's changes too) and
     pulls the watchdog as upstream's housekeeper does. After it PiScrn, now staying in the system heap when
     there is something to ask, puts up "Keep this resolution?" on the SE's screen from a GetNextEvent
     filter, counting down 15 seconds; Revert or silence puts the .bak back and restarts again. The kernel
     reverts by itself 25 s after the question appeared without an answer, or `mac.displaywait=` (300) s
     after its start if nothing asked.
   - *Rotation* is the kernel's: the copy into the VideoCore buffer turns the picture (tiles of 32 columns
     for 90 and 270), the Mac's screen is H by W, and at a Mac restart the HDMI card's declaration ROM is
     rewritten from the loaded file for the turned size before the Slot Manager reads it again.
   - *PiDisplay* (mac/pidisplay/), the 1992 guidelines throughout: a document window that grows, zooms to
     its screen and scrolls, one column or two; Monitor, Current, Resolutions, Rotation, Sound and
     Connection; Revert and Restart to Apply; Apple, File, Edit and Display menus with Balloon Help;
     Copy and Save Report As; the window's place in a preferences file, put back on a screen that exists.
   - *Tested* (MAME `macse_ps`, System 7.1, a FAT16 card image, `mac.edidtest=sample mac.hdmisim=1`): the
     sample's 17 modes judged and logged; PiDisplay on the SE's screen and zoomed to two columns on HDMI;
     2560x1440 at 30 Hz applied through a Pi restart, the question left to count down (reverted, the Pi
     restarted, 1920x1080 back), then applied again and kept; rotation 90 and 270 with a Mac restart each,
     and 2560x1440 turned 270 (the Mac's screen 1440x2560). Under QEMU the turned copy took 36-100 ms a
     frame against 17-24 unturned, 47-56 ms for 1080x1920 turned 90 once its bands were made twice as tall, and 380-520 ms for the same in the
     next run (QEMU's figures for a turned copy jump about; docs/10). The testbed's remote file channel loses its answers after QEMU's Pi
     restarts (docs/10).
   - *Not verified on hardware:* the EDID tag on the Pi 3's firmware, the UP2716D's EDID, the firmware with
     a missing included file, the watchdog restart with the SE on the bus, the turned copy on a Pi 3.

82. **PiPlay: MP3 files decoded on the card (21 November).** With the Mac's sound in stereo on the SE's
   HDMI monitor (item 74, heard through a Dell monitor's headphone socket), the user asked for MP3s. System
   7.1 on a 68k has no MP3 player, the test image has no sound-file player at all, and third-party Mac
   software is not to be fetched; a 68000-class Mac could not decode MP3 in real time in any case. Some
   sound cards of the period carried a DSP for such work; this one has core 1 of a Cortex-A53.
   - *The decoder.* minimp3 (github.com/lieff/minimp3, CC0, commit 1428237, `minimp3.h` only, unmodified,
     with its licence and a README naming the commit and checksum in `src/psmac/third_party/minimp3/`),
     compiled once in `psmac_mp3.c` with the kernel's own flags. It needs `memcpy`, `memset`, `memmove`
     and `memcmp`, which the kernel has; Ubuntu's compiler defines `_FORTIFY_SOURCE`, which pulled in
     `__memcpy_chk`, so the file undefines it. Its scratch is 17.8 KB of stack (`-fstack-usage`), within
     core 1's 64 KiB. It works in single precision: the kernel keeps floating point off core 0, where the
     JIT owns the vector registers, but core 1 runs no JIT and the global `-ffixed-v19`... reservations
     hold in this file too. Big-endian: the bit reader takes bytes, and a host harness run under
     `qemu-aarch64_be` (freestanding, raw system calls) decoded the test MP3s to within one LSB of the same
     source built for x86-64, with the scalar code and with NEON alike. The scalar code is used
     (`MINIMP3_NO_SIMD`): the NEON intrinsics were written for little-endian lanes, and the scalar decoder
     decodes 104 s of 192 kbit/s stereo in 0.14 s on the x86 host, which leaves a Cortex-A53 at 1.2 GHz
     (an estimate, some ten times slower per core) at one or two per cent of a core.
   - *The stream channel* (psmb.h struct psmb_stream, $11100, beside the card's block; a 44 KiB byte ring
     at $71000, the free space between the log's ring and slot $A's declaration ROM, so 24-bit systems
     reach it at $971000). The Mac writes the file's bytes as they are; core 1 copies them at once into
     2 MiB of its own (87 s of 192 kbit/s MP3, 12 s of CD-quality PCM), so the Mac fills that far ahead and
     a held menu, a dialog or another program in front costs nothing; then one slice of work per poll of
     core 1's loop: one MPEG frame decoded, or up to 1,152 PCM frames converted, and only while fewer than
     8,192 decoded frames wait. A slice is the longest core 1 is away from the output's DMA blocks and the
     USB work it shares the core with. The decoded frames go through a resampler of their own (the card's
     windowed-sinc filter, the ratio from the stream's rate) and are mixed with the ASC and the card's
     Sound Manager ring, so beeps sound over the music; the SE's speaker is now fed at the output's rate
     from what the card plays (before, from the card's frames at 44.1 kHz), and from the stream only with
     `mac.sestream=on` (below). The head the
     Mac writes is used only once it has stood for 50 µs: the 68k's stores come from the JIT on core 0
     with no barrier between the bytes and the head. The Xing/Info frame LAME and ffmpeg put first gives
     the length; its LAME tag's encoder delay and padding are dropped (delay + 529 samples, as minimp3's
     own player does), so a file starts at its first sample; without one, the length comes from the bit
     rate. Commands START, PAUSE, RESUME and STOP fade over 256 frames, so pausing does not click; a 68k
     RESET stops the stream (`psmac_card_reset`). Playback starts with two MPEG frames decoded and half a
     second of PCM or 48 KB of MPEG in hand, and starts again on those terms after an underrun rather
     than stuttering. mac.audio=off: the block says nothing plays and PiPlay says so.
   - *PiPlay* (`mac/piplay/`, C with PiLog's kit in `mac/c`, its own glue for the File Manager's HFS
     calls and the Folder Manager). It recognises a file by its content (an ID3v2 tag or an MPEG frame
     header confirmed by the next; "FORM"/"AIFF" or "AIFC" with 'NONE', 'twos' or 'sowt'; "RIFF"/"WAVE"
     with PCM or format $55), shows the title and artist of the ID3 tag (Latin-1, UTF-16 and UTF-8 into
     Mac Roman), and follows the Guidelines of 1992 as the user asked: a resizable, zoomable window whose
     contents follow its size, its place and size kept in "PiPlay Prefs" (Preferences folder or System
     Folder) and put back on the main screen when the screen it was on is gone, standard Apple, File,
     Edit and Controls menus with their keys, an About box and alerts of its own, centred, with the
     default button outlined, suspend and resume, canBackground; a bundle and an icon, so that a file
     dropped on it or opened with it from the Finder arrives as the application's files.
   - *Mistakes found in the testbed, in order.* (1) The hand-written Folder Manager and Apple Event glue
     did not keep D2, which a Pascal trap may change and GCC keeps live (a loop counter): the first
     PiPlay hung in its handler-installation loop; the glue now saves D2 as mktraps.py's does. (2)
     TextWidth's trap word was taken as $A88D, which is CharWidth; $A886 is right (the status at the
     right of the progress line was drawn off the window's edge). (3) A resize left the old grow box and
     label behind: the update now erases its region first. (4) The SIZE flag for "high-level-event aware"
     was set as $0002; it is bit 6, $0040. With it right, the Finder launched PiPlay with a document in
     Startup Items and PiPlay stopped at once with "bad F-Line instruction", before it logged anything
     after its start; without a document it ran. Rather than chase it, the Apple events went: the
     Finder hands an application that is not high-level-event aware its files the System 6 way
     (AppParmHandle), and PiPlay takes them so on both systems: a document with creator 'PIPY' in
     Startup Items then opened and played. (5) The first CD-quality AIFF had a fifth of its time in
     gaps: the Mac fed one 16 KB piece per pass of its event loop, each pass giving the Finder its turn;
     it now reads 32 KB pieces for up to two ticks a pass, and the Pi starts with half a second in hand.
   - *Verified in the testbed* (solo board under QEMU with System 7.1, `mac.audiodump=` and
     `tools/audiocheck.py`; PiPlay driven through `mac.remotefile=` with Standard File and the keyboard):
     the LR check as MP3, AIFF, WAV and AIFF-C 'sowt': 440.0 Hz left alone, 660.0 Hz right alone, 880.0 Hz
     on both, 2.05 s each with 0.45 s between, the other side silent; the sweep (MP3, and 8-bit mono WAV at
     22,050 Hz): 10.05 s of glide, then 1000.0 Hz for 3.05 s, 310, 978 and 3095 Hz in 50 ms windows where
     the glide should be at 312, 986 and 3112 Hz; the minuet (104 s MP3) to the end with no underrun, a
     4.8 s pause (silent 0.3 s after the key) and two System beeps through Sound PiStorm over the music
     (440, 1320, 2200 Hz), nothing clipped; Ode to Joy (MPEG-1 at 32 kHz) and The Entertainer (MPEG-2 at
     22.05 kHz) with their lengths 1:50 and 1:43 from their Info frames; LR check, WAV and sowt with no
     underrun after (5), the 18 MB AIFF still with 9 s of gaps in 104 (the testbed's disk image comes
     through semihosting at about 160 KB/s, CD-quality PCM needs 176); grow, zoom, Close and Open again,
     the About box, `mac.audio=off` (PiPlay says the Pi plays no sound), the document from the Finder.
     The decoder under QEMU's emulation took 30 to 76 per mille of core 1 and at most 11 to 28 ms a
     slice; the same code decodes 104 s in 0.14 s on the x86 host. A host model of the whole channel
     (`psmac_audio.c` and `psmac_mp3.c` built big-endian with a fake Mac, under `qemu-aarch64_be`) played
     every test file to its exact length before the first testbed run. MAME's SE (`macse_ps`, 32 MiB,
     the 512 by 342 declaration ROM, System 7.1 as `mac.disk0=`): the LR check right, PiPlay's window put
     back on the SE's one-bit screen from a place remembered on the 640 by 480 one.
   - *Open: a beep during music on the SE board.* In MAME's SE a System beep while the minuet played
     left the Mac hung inside the beep: the beep's square wave went round in the card's ring for as long
     as the run lasted, PiPlay took no more keys, and the heartbeats showed the 68k in the ROM with its
     interrupt mask at 7. The same beep with no stream playing ended after 0.37 s, and with the stream
     playing but `mac.sesound=off` it ended too and PiPlay went on. The difference is the SE's speaker,
     which the stream kept switched on and fed (psmac_board_se.c's speaker polls the VIA's CA1 flag and
     writes the speaker's VIA bits while it plays). Until that is understood the stream does not feed the
     SE's speaker unless `mac.sestream=on`; the music plays on HDMI or the jack. With that default the
     beep during music ended after 0.38 s in MAME's SE (16,928 card frames), and PiPlay stopped and quit.
   - *Ready for a radio stream* (the next step: an MP3 stream over MacTCP with its ICY metadata stripped
     on the Mac): the channel takes an open-ended stream (`data_bytes` 0, no `eof`), the decoder resumes
     at the next frame header after a gap or damage and counts gaps as underruns, STOP then START needs no
     reset of the Pi, and `title` (128 bytes, with `title_seq`) carries "now playing"; PiPlay already puts
     the ID3 title or the file's name there and the kernel logs it.
   - *Not verified:* everything on hardware: the decoder's load on a Cortex-A53 (the heartbeat's
     `stream:` line says it), the Mac's disk speed for PCM on a real SE's SCSI, HDMI and jack output of
     the stream; the SE-speaker hang above on real hardware.
   - *On the real SE the same afternoon* (kernel c4438d6, "se15", the test image of that day): PiPlay
     played "Ode to Joy" from the image's Music folder, its ID3 title and "MP3, 32 kHz stereo, 160 kbit/s"
     in the window, the progress line running (0:28 of 1:50), the window on the SE's own one-bit screen.
     Heard through the HDMI monitor's headphone socket: "sounds clean".

83. **PiPlay: internet radio over MacTCP (21 November).** With MP3 files playing on the card (item 82) and the
   user's SE on WiFi through Riptide, the user asked for SomaFM, listener-supported radio from San
   Francisco (https://somafm.com/), and for any plain-HTTP MP3 stream. The card already took an open-ended
   stream; what was missing was the Mac's side: TCP, HTTP and the stations' metadata. docs/09, "Internet
   radio in PiPlay", is the long form and has the user's steps.
   - *What SomaFM serves today* (21 November, from this machine's network, which passes plain HTTP through
     a proxy): its channel list (somafm.com/channels.json) and playlists (somafm.com/<channel>.pls) now
     name `https://ice6.somafm.com/<channel>-128-mp3` and three other ice servers; `http://ice2.somafm.com/
     groovesalad-128-mp3` on port 80 still answers 200 with `server: Icecast 2.4.0-kh22-Soma1.7`,
     `content-type: audio/mpeg`, `icy-br: 128`, `icy-metaint: 45000` and the long `icy-name` ("Groove Salad:
     a nicely chilled plate of ambient beats and grooves. [SomaFM]"), all header names in lower case, and a
     burst of some 380 KB (about 24 s) at the start. Asked with HTTP/1.1 the body came in chunks; asked with
     HTTP/1.0 this network's proxy answered "426 Upgrade Required" to SomaFM and to example.com alike, so
     what SomaFM itself does with HTTP/1.0 could not be seen from here (Icecast answers HTTP/1.0 clients,
     which Winamp-era players are). PiPlay therefore asks with HTTP/1.0, undoes chunks if they come
     anyway, and on a 426 asks again with HTTP/1.1. Thirty seconds of the stream captured that way went
     through the parser on the host: 740,625 bytes of audio out of 740,753 of body, one title, and the audio
     a chain of 1,772 MPEG frames with no break (nothing of SomaFM's is kept or distributed).
   - *The Mac's side* (`mac/piplay/radio.c`, `icy.c`, `net.s`; PiPlay 1.1, CODE 66 KB, SIZE 256 KB). MacTCP's
     interface only: `.IPP` opened by name; TCPCreate with a 32 KB buffer, TCPActiveOpen (30 s), TCPSend
     with a WDS, TCPRcv of 8 KB at a time, TCPAbort and TCPRelease; the parameter blocks are the MacTCP
     Programmer's Guide's (rcvBuffLen at +40, wdsPtr at +38 ...). The resolver is found as Apple's DNR glue
     finds it and called the glue's way (C convention, selector first: OPENRESOLVER, STRTOADDR with a
     Pascal result procedure, CLOSERESOLVER at Quit); the stub keeps D2, which MPW C may change and GCC
     does not expect to. The receive's completion routine runs at interrupt time and does the work there:
     the parser (`icy.c`, no allocation, no traps), the audio into the ring, the next TCPRcv; a receive that
     completes before PBControl returns is taken by the outer call's loop, not by recursion, and the loop's
     last look is made with interrupts masked. So the stream goes on with a menu held: in the testbed a
     menu held for 15 s left the tone without a break. The card is started paused and resumed at three
     seconds in hand (the Pi alone starts at 48 KB, three seconds only at 128 kbit/s); Pause keeps the
     connection, and the station goes on into the Pi's 2 MiB. A dropped connection or ten silent seconds
     (TCPRcv's command timeout) bring a reconnection after 1, 2, 4 ... 30 s; a connection that has brought
     64 KB resets the wait. Counts of reconnects (connections lost and made again) and underruns (times
     the card's `underruns` began to rise) are in the window and the log.
   - *The station list* is a TeachText file, "PiPlay Stations" ('TEXT', 'ttxt') in the Preferences folder,
     written at the first start from the built-in twelve SomaFM channels (`http://ice2.somafm.com/<channel>-
     128-mp3`) and read again whenever its modification date changes (PiPlay coming to the front, a click in
     the menu bar). The Radio menu's items are set with SetItem, so a "/" or ";" in a name is not taken as a
     menu command.
   - *The testbed's station* (`tools/radiotest.py`, standard library): an MP3 played as a live stream
     with one clock, Icecast's 64 KB burst, metadata every 16,000 bytes, a new title every 20 s, ICY and
     HTTP answers, redirections, a playlist, AAC refused, and a control port to drop or stall the
     listeners. Its stream, `tools/mksounds.py --radio`, is a steady 1 kHz left and 1.5 kHz right tone at 128
     kbit/s, and `tools/audiocheck.py --breaks` finds what broke it. The first version of that check looked
     for a jump in each sample's residual against the sine and found nothing at a junction where the
     host test knew 158 frames had been repeated: MPEG audio's overlapping windows blend the two sides
     over a millisecond or more, and a blend of two sines of one frequency is still a sine. It now
     measures phase and amplitude every 10 ms (a whole number of periods of both tones) and keeps the
     residual for damage.
   - *Verified in the testbed* (solo board under QEMU, System 7.1, the kernel of item 82 unchanged, PiPlay
     driven through the remote's semihosting channel, `tools/audiocheck.py --breaks 1000,1500` on
     `mac.audiodump=`). With Riptide and Riptide DNR: the resolver found in "Riptide DNR", `radio.testbed`
     looked up, a 302 followed, titles in the window (em dash and accent in Mac Roman) and in the kernel's
     log; 33 s through 33 metadata blocks with no phase step, dip or damaged sample; the server's drop
     answered by a reconnection in 2 s with no underrun and a 40 ms dip at the junction (the cut frame and
     the first new one without its bit reservoir), the tone unbroken after it; a menu held 15 s without a
     break; a 16 s stall: underrun counted, the receive's ten-second timeout, a reconnection, 5.1 s of
     silence; Pause and Resume; ICY 200 OK from a dotted address; a .pls naming https first; seven failures
     in their own words; the station list edited in SimpleText while PiPlay ran and read again at the
     resume event. With Apple's MacTCP 2.0.6 (the user's image as it is): the list written at the first
     start, a dotted station played and reconnected after a drop with the same 40 ms junction; a named
     host found MacTCP's own `'dnrp'` in its control panel, whose StrToAddr answered noNameServer (-23044:
     none configured), now said in those words. All in docs/09.
   - *Seen on the way:* (1) the first driver of the test picked the menu next to Radio (a stray dark column
     at the screen's edge counted as a title) - a test mistake. (2) With no Sound PiStorm in the image, each
     error's beep through the ASC kept the Mac inside the beep for one to four minutes (the solo board's
     ASC beep of item 74), and a Return meant for the error window then reached PiPlay's window and played
     the failing station again; with Sound PiStorm the beeps end at once. (3) After the stall the card
     played 1.04 s of the old connection after the silence: the decoder waits for its 16 KB window before it
     decodes, so an underrun can begin with a second undecoded; nothing is lost.
   - *Not verified:* SomaFM itself (no Internet in the testbed; its server's headers and 30 s of its
     stream were checked from this machine through the host-side parser only), a real DNS lookup through
     Riptide on the SE's WiFi, Apple's MacTCP with a name server, System 6.0.8, the 68k's load on a real SE
     while the completion routine parses at interrupt time, stations other than SomaFM. To send back from
     the SE: every `[MAC] PiPlay: radio:` line from the station's name on, the `[AUDIO] stream:` lines and a
     `[PSMAC]   stream:` heartbeat.
   - *On the real SE the same evening* (PiPlay 1.1 from 58f26bf on the kernel c4438d6, the test image of
     that day, Riptide over the WiFi): the owner reported "Streaming radio works": a SomaFM station
     through the Radio menu, fetched by the Mac over MacTCP, decoded on the Pi and heard on HDMI.
84. **The programs renamed "Aurora68 Xxxx", put into folders and given icons (21 November).** The owner
   asked: "rename all the apps to Aurora68 XXXXX so, PiPlay is Aurora68 Play etc. Put them all into
   relevant folders. Give them new custom icons." docs/09, "The programs and their folders", is the long
   form (the table of old and new names, the folders, the log tags, the icons).
   - *Names.* PiPlay, PiDisplay, PiSlots, PiLog, PiStatus became Aurora68 Play, Display, Slots, Log,
     Status; PiNet, PiWiFi, PiBlue, PiPing, PiColor, PiScreens and PiDepth became Aurora68 Network, Wi-Fi,
     Bluetooth, Ping, Colour (the project's spelling everywhere else), Screens and Depth; the extensions
     PiDisk, PiMach, PiScrn, Sound PiStorm and "Wi-Fi & Bluetooth" became Aurora68 Disk, Machine, Screen
     Setup, Sound and Aurora68 Wi-Fi & Bluetooth (the old name with the prefix: the menus are both). The
     Finder names, window titles (the assembly programs' titles were "PiWiFi - the Pi's WiFi" and the like;
     now the name alone, and PiStatus's length byte, 23 for 25 characters, which cut its title short, is
     gone with it: the lengths are counted now), About boxes, the Apple menu's About items, Aurora68
     Display's Balloon Help, alerts, the Stations file's comments and the HTTP User-Agent
     (`Aurora68-Play/1.1 (Macintosh)`) say the new names; the kernel's messages that name a program too
     (`Aurora68 Display chose ...`, `is Aurora68 Screen Setup installed?`, the simulated radio's "S / J in
     Aurora68 Wi-Fi"). Kept: creator codes and file types, the drivers' names, the declaration ROM's
     sResource names, the mailbox, the sources' file names, the drivers' own log lines and the kernel's
     tags. The build products are `mac/build/Aurora68-Play.bin` and so on (no spaces, for make and the
     shell; the MacBinary header carries the Finder name). The programs' log lines are `[MAC] A68 Play:`,
     `[MAC] A68 Sound:` and so on, short because the kernel keeps 127 characters of a line.
   - *Preferences.* The three programs with a preferences file read the old one when the new is missing
     ("PiPlay Prefs" for "Aurora68 Play Prefs"...) and write the new one; the radio's "PiPlay Stations", which
     users edit, is renamed (_HRename) to "Aurora68 Play Stations" at the first start, so that there is one
     list. Aurora68 Depth skips the "68" of its own name before it takes the last number ("Aurora68 Depth HDMI
     32"); the old way of reading the last number would have given 16 for "Aurora68 Depth 16" too, but 68
     for "Aurora68 Depth", which only fell back to 8 by luck.
   - *Order of the extensions.* System 7 runs extensions in the order of their names. "Sound PiStorm" was
     named to sort after Apple's "Sound Manager" (item 74); "Aurora68 Sound" sorts before it. Rather than a
     name outside the scheme, the extension now waits: finding a Sound Manager older than 3.0 it copies its
     whole code into the system heap and hooks the GetNextEvent filter (jGNEFilter), which runs the copy's
     start once the Sound Manager says 3.0, after every extension; then it registers the device as before.
     The first build of this crashed the Finder with an illegal instruction in the system heap, its PC in
     the middle of a message string (the kernel's crash record printed the bytes): `lea init_start(%pc)` and
     `bsr init_start` named the global symbol, which GNU as leaves to a linker as a relocation, and
     `objcopy -O binary` of the object put 0 in its place, so the copy began 398 bytes into the code and the
     filter's address pointed into text. A local label at the same place fixed it; `objdump -r` of every
     assembly program now shows no relocations.
   - *Folders.* `tools/mac/aurora68-layout.py` (standard library and hfsutils, each call with a HOME of its
     own, as hfsutils keeps its current volume in `$HOME/.hcwd`): `stage` for the release's `Mac/` folder,
     `disk` for Aurora68-Utilities.img, `install` for a startup disk (extensions into System Folder:
     Extensions, the folder "Aurora68" with Aurora68 Play and its Music folder, Display, Network, System;
     the old extensions taken out, the old programs too with `--remove-old`, sound files typed MPG3/AIFF/WAVE
     with the creator PIPY by `--music`, the desktop database deleted by `--rebuild-desktop`). hfsutils'
     `hls` answers 0 for a file that is not there, so the helper reads its output instead.
     `tools/mkrelease.sh`, `make -C mac install` and `dev/tools/mkfullimage.sh` use it.
   - *Icons.* `tools/mac/mkicons.py` draws every icon from nothing, one-bit first: a rounded tile, a night
     sky with an aurora across its top, a glyph below; puzzle pieces for the extensions; pages for Aurora68
     Play's MP3, AIFF and WAV documents and the preferences. ICN#, ics#, icl4, icl8, ics4, ics8 each, in
     the system palettes; a bundle (signature, BNDL, FREFs) in every program; `docs/img/aurora68-icons.png`
     is the sheet. The three extensions that share the creator 'PSMC' carry a common icon in their bundle
     and their own as a custom icon (ID -16455, hasCustomIcon), since the desktop database keeps one icon
     per creator and type. The old PiPlay icon (`mac/piplay/mkrsrc.py`, a loudspeaker and a note) is gone.
   - *IPv4 or IPv6* (the owner's addition the same hour, done here because it touches Aurora68 Play's
     radio): the counts line ends with "— IPv6" when MacTCP's remote address is one of Riptide's stand-ins
     (198.18.0.0/15, RFC 6535), "— IPv4" otherwise, and the log's "connected to" line says so; the middle
     dot first tried showed as a box, Geneva 9 having none. NPO Radio 2 (dual stack) joined the built-in
     list for `mactcp ipv6 prefer`.
   - *Tested* (the solo board under QEMU and MAME's SE once, System 7.1, a copy of the owner's test image
     with the set installed by `aurora68-layout.py install --remove-old --rebuild-desktop --music`, a
     "PiPlay Prefs", "PiSlots Prefs" and "PiPlay Stations" of the old kind put into its Preferences folder
     first, the kernel of this change, driven through the remote control's semihosting channel). The Finder
     rebuilt its desktop and showed every icon: in colour on the solo board's screen, where a copy of the
     program named "Aurora68 Depth 16" in Startup Items had set thousands of colours by its name
     (`docs/img/system71-aurora68-folders.png`), and at one bit on the SE's screen
     (`docs/img/se-aurora68-folders.png`); the MP3 files in the Music folder with their document icon. A
     double-click on "Minuet in G.mp3" started Aurora68 Play with it (`a file from the Finder`, `playing
     "Minuet in G.mp3"`), its window where "PiPlay Prefs" had put it and the volume from it (`the preferences
     of PiPlay, its old name, read`), the Radio menu holding the old list's three stations (`radio: "PiPlay
     Stations" renamed "Aurora68 Play Stations"`, `read: 3 stations`); on quitting, "Aurora68 Play Prefs" was
     written. On the SE the window's place from the 640 by 480 screen was found on no screen and the window
     put on the main one. Aurora68 Slots came up where "PiSlots Prefs" said. Every program started from its
     folder with its name in its window's title (Display, Screens, Network, Wi-Fi, Bluetooth, Ping, Slots,
     Status, Log), About Aurora68 Play and About Aurora68 Slots said the new names (the About box of Aurora68
     Play was then made taller: "and NPO Radio 2" had pushed its last line out; a last run showed it whole,
     and the radio's line ending "0 underruns — IPv6"), and the log said `[MAC] A68
     Machine: Gestalt mach now 5`, `[MAC] A68 Disk: ...`, `[MAC] A68 Network: started`, `[MAC] A68 Ping: ...`,
     `[MAC] A68 Slots: slot 9 "PiStorm-SE"; ...`, `[MAC] A68 Display: ...`. Aurora68 Sound waited and then
     registered: `A68 Sound: no Sound Manager 3.0 yet; waiting ...`, then `A68 Sound: Sound Manager 3.0; the
     sound card ... registered and chosen as the output device` once the Finder took events (on the SE, with
     no sound output in that testbed, the second run said so instead). The radio over IPv6: a station at
     `http://v6only.testbed/stream` (pinet's IPv6-only name, relayed to `tools/radiotest.py`) through Riptide
     gave `radio: connected to 198.18.0.1:80 (IPv6 through Riptide's stand-in)` and "IPv6" in the window
     (`docs/img/system71-aurora68-play-ipv6.png`);
     `http://radio.testbed:8000/stream` gave `connected to 192.168.68.1:8000 (IPv4)`.
   - *Not verified:* the icons on a real SE and on real HDMI; System 6.0.8 (no custom icons there: the three
     'PSMC' extensions show the common one); the extensions' new order with the owner's other extensions;
     NPO Radio 2 itself (no Internet in the testbed).
85. **The remote control lists the Mac's windows and photographs one (21 November).** The owner shows
   results by photographing the Mac's screens; they asked for the Mac's windows as a list and a
   screenshot of the window they choose. docs/13, "Windows", is the long form.
   - *Read by the kernel* (`emu68/src/psmac/psmac_windows.c`). The Window Manager's WindowRecords are in
     the Mac's RAM, which the kernel reads directly, so no Mac software is involved. The first version
     walked WindowList ($9D6) and on the solo board under System 7.1 found one window, the Calculator's,
     with the Finder's and PiLog's windows on the screen: under System 7 WindowList is only the
     current application's layer. A RAM dump through the remote's file channel (16 MB in 1.5 s, by a
     debugging request made for the day and left out of the commit) showed the layers: a layer is a
     WindowRecord whose `windowPic` field is its first window and whose `dataHandle` is its parent,
     with one window definition for all of them; $A90 holds the current layer; the root holds one
     layer that holds the applications' layers front to back; a layer's `refCon` is the Process
     Manager's record of its application (type and creator at 4, the layer at $70, a handle at $54 to
     the application's saved low memory with its CurApName at $38 and the layer again at $58). None of
     this is documented, so each step is checked (the parent chain ends at a root within six levels, a
     layer's parent link is the layer it is listed in, both back links agree before a name is taken)
     and anything that does not hold together falls back to WindowList. Two things the first reading
     got wrong: `hilited` is $FF, not 1, under System 7.1 (the record check rejected it), and MemTop
     ($108) is no bound for pointers, since the Process Manager leaves it at 2.8 MB on a 16 MB Mac (the
     whole list came back empty); the bound is now the RAM the kernel gave the Mac, 8 MB in 24-bit mode.
   - *Safety.* Pointers even and inside RAM before they are followed, handles masked in 24-bit mode
     ($CB2), purged handles skipped, regions checked, every loop bounded, the list read until two
     readings agree (up to five). On the host the same file ran against the dump with 20,000 random
     corruptions (pointers bent into loops, bytes set to $FF) under AddressSanitizer: no hang, no read
     outside the dump.
   - *The picture* (`psmac_remote.c`, `psmac_display.c`). The streaming PNG encoder now also composes a
     rectangle of the desktop from the screens' own frame buffers, each at its depth and colour table,
     grey where no screen is, clipped to the screens, with `scale` 2 to 4 doubling pixels. Each screen
     keeps its own screenshot parameters now, and the state endpoint looks at a screen without starting
     a picture (until today a /state during a picture of the HDMI screen switched that picture to the
     first screen's frame buffer half way).
   - *Endpoints and tools.* `GET /windows`; `GET /screenshot?window=ID|title=TEXT|screen=N|rect=l,t,r,b`
     with `content=1` and `scale=`; the page's Windows panel; `aurora68.py windows` and `screenshot
     --window/--rect/--content`; the MCP server's `list_windows` and the screenshot tool's `window`.
   - *Tested* in QEMU (the solo board, System 7.1 in 32-bit and in 24-bit mode, System 6.0.8 with the
     Finder alone and with MultiFinder) and MAME's SE with two screens (the HDMI screen in thousands and
     in millions), through the file channel and over HTTP, with the MCP server and the page in headless
     Chrome; docs/13 "What was tested" has the list. Under System 6's MultiFinder only the front
     application's windows are seen: there are no layers, and WindowList is swapped with the rest of an
     application's low memory. The encoder needed two more match distances for doubled pixels (the SE's
     grey desktop at scale 2: 780 KB before, 30 KB after). On the real SE the same evening `aurora68.py
     windows` from a laptop over WiFi listed Aurora68 Log and five Finder windows with their applications
     (the remote on the Mac's address, port 8068: item 86).

86. **The remote control on a real WiFi network: the kernel's own address unreachable (21 November).** The
   owner turned the remote on over WiFi. The kernel took an address of its own as designed (the Mac's MAC
   address, a second IPv4 address by its DHCP client identifier, announced by mDNS: the laptop resolved
   `aurora68-pi.local` to it), but nothing reached it: pings timed out, HTTP failed at once, and the
   laptop's ARP entry for that address stayed "incomplete" while the Mac's address beside it resolved to
   the shared MAC. The access point never delivered the ARP request for a second address on that
   station (many allow one IP address per wireless station, with proxy ARP or address binding from DHCP);
   the testbed's simulated radio has no such rule, which is why it passed there (item 61 stage 2). With
   `remote.wifi=shared` the kernel takes TCP port 8068 on the Mac's own address, and the remote answered at
   once. That is now the WiFi's default; `remote.wifi=own` asks for the second address on networks known
   to allow it. The wired port is unchanged (the kernel's own MAC address and IP). The heartbeat has a
   `[REMOTE]` line, printed when anything changed: the address and mode, frames in, frames queued and
   sent, ARP requests, pings, SYNs and resets, so the step where a connection stops shows in Aurora68 Log
   after the start-up lines have scrolled out of the 64 KB log.

87. **Aurora68 Play: forty stations, in submenus (21 November).** The owner asked for more stations in the
   Radio menu, grouped into submenus, with a list of plain-http MP3 streams that had answered from a test
   server that day (HTTP 200 or 206, `audio/mpeg`) and a list of stations not to add (Australia's ABC, FIP,
   Deutschlandfunk, RAI, Jazz24, Radio Caroline, Linn: no answer over plain http, or refused). docs/09,
   "Groups of stations: the Radio menu's submenus", is the long form.
   - *The file.* "Aurora68 Play Stations" keeps its form and gains headings: `[Group]` starts a submenu,
     `[Group/Sub]` one inside it (one level; the rest of the line is the inner name), `[]` goes back to the
     Radio menu itself, and stations above the first heading stand there. A file without headings, which
     every user had, makes the flat menu it made before; a heading seen again adds to its group (letters of
     either case alike); a group with no station is not shown. The parsing moved out of `radio.c` into
     `mac/piplay/stations.c`, portable C like `icy.c`, so that `make -C mac check` runs it on the host
     (`tools/stations_test.c`: the built-in list, a flat file of the first kind, odd headings, the limits,
     Add Default Stations three ways; 3,934 checks). Limits now 128 stations (was 32) and 48 groups; the file
     is read up to 32 KB.
   - *The built-in list*, written at the first start only: SomaFM ▸ (the twelve), Listener-supported ▸ (Radio
     Paradise Main, Mellow, Rock, Global; KEXP; WFMU; WWOZ; Radio Swiss Jazz, Classic, Pop) and By country ▸
     with nine submenus (Netherlands: NPO Radio 2, 3FM, Klassiek; Switzerland; Austria: Ö1; United Kingdom:
     Classic FM, BBC World Service; France: Radio Nova; Germany: 90s90s Pop; Greece: ERT Kosmos; New Zealand:
     RNZ Concert; United States: KEXP, WFMU, WWOZ, 181.fm The Beatles and Classic Hits): forty stations, the
     Radio Swiss three and KEXP, WFMU, WWOZ in two groups each. Ö is stored as Mac Roman $85, as TeachText
     and the Menu Manager read it. Looked up the same day through a public resolver, only NPO's
     `icecast.omroep.nl` has AAAA records (eight); none of the other hosts, nor the `livestreaming-node-N.srg-ssr.ch`
     servers that Radio Swiss's two redirections end on, has any.
   - *The menus* are the Menu Manager's hierarchical menus (Inside Macintosh V): a NewMenu per group with ID
     140 + its number, `InsertMenu(menu, -1)`, and on the parent item the command character $1B (SetItemCmd)
     and the submenu's ID as its mark (SetItemMark); application submenus must have IDs 1 to 235. Rebuilt,
     after DeleteMenu and DisposeMenu of the old submenus, whenever the file's modification date changes, as
     before. The playing station is checked in every menu where its address stands. Below the stations: Open
     URL… ⌘U as before, and the new **Add Default Stations**.
   - *Add Default Stations* never rewrites the user's file: it appends, after a note, each built-in station
     the file lacks in the same group (or at the top level, so the old flat SomaFM list is not repeated in a
     SomaFM submenu), under its heading and the heading's notes, then reads the file again and says how many
     it added; a second time it says the menu has them all. A file it cannot open for writing is reported
     and left alone. The optional Radio > Stations File… (opening the file in TeachText) was left out: it
     needs the Apple Event Manager, the Alias Manager and a desktop-database search for the editor, and
     Apple events were taken out of this program after item 82's "bad F-Line instruction".
   - *Tested* (the solo board under QEMU, System 7.1, copies of the owner's test image of the day with the
     new Aurora68 Play in its folder and in Startup Items, the kernel of item 84, driven through the remote
     control's semihosting channel; the stations of the testbed group are `tools/radiotest.py` reached
     through pinet as in item 83). The runs:
     (1) No list in the Preferences folder: `written from the built-in list`, `read: 40 stations in 12 groups`;
     the Radio menu showed SomaFM ▸, Listener-supported ▸, By country ▸, a line, Open URL… ⌘U and Add Default
     Stations, and By country ▸ Netherlands ▸ NPO Radio 2, NPO 3FM, NPO Klassiek opened as three levels
     (`docs/img/system71-aurora68-play-by-country.png`); By country ▸ Austria showed "Ö1" with its two dots
     (`docs/img/system71-aurora68-play-oe1.png`; the file written holds $85 there). Choosing NPO Radio 2 in the
     third level started it (`radio: NPO Radio 2, http://icecast.omroep.nl/radio2-bb-mp3`, the resolver opened,
     `looking up icecast.omroep.nl`) and, with no Internet in the testbed, ended in "The name could not be
     found: is the network up?". Add Default Stations: "Your Radio menu has every station of Aurora68 Play's
     own list already." The About box's new last line fits.
     (2) A list of the new kind put in first: `My Station` at the top, `[Testbed]` with the test station,
     `[Testbed/Over IPv6]` with `http://v6only.testbed/stream`, `[SomaFM]` with Groove Salad. Testbed ▸ Test
     tone connected, buffered 5.0 s and played, and was checked in its submenu; Add Default Stations added 39
     (SomaFM's other eleven under a second `[SomaFM]`, which joined the first: one SomaFM submenu, Groove Salad
     first, no channel twice), `read: 43 stations in 14 groups`, the menu then My Station, Testbed ▸, SomaFM ▸,
     Listener-supported ▸, By country ▸; a second Add Default Stations added nothing; My Station (Shoutcast's
     ICY answer) played from the top level. The file taken off the image afterwards: the user's lines
     untouched, then the note and the groups; the only addresses in it twice are the five the built-in list
     has in two groups. In that run, and in a fourth made for it, the drive script's choice inside Over IPv6 ▸
     missed (it measured where the second menu ends on rows the third one shared); item 88's runs, with the
     script mended, opened that third level and played its stations.
     (3) A flat list of the first kind (the old built-in thirteen, a test station first): the flat menu as
     before, the test station played and was checked (the dump: 1000 Hz left, 1500 Hz right); Add Default
     Stations added 27 (Listener-supported and By country; not SomaFM, not NPO Radio 2 again), `read: 41
     stations in 11 groups`, the old stations above the new submenus
     (`docs/img/system71-aurora68-play-added-defaults.png`: Netherlands ▸ NPO 3FM, NPO Klassiek); the file's
     first 1,477 bytes, the user's, byte for byte as before; a second time nothing added.

88. **Aurora68 Play over Riptide's .IPP6 (21 November).** The same afternoon Riptide gained `.IPP6` (its branch
   `mac-port`, commit f592402; its `docs/IPP6.md`): MacTCP's programming model with 20-byte addresses that
   hold IPv6 (IPv4 as `::ffff:a.b.c.d`) and a resolver in the driver, written with Aurora68 Play's
   interrupt-time receive chain in mind. The owner asked for Aurora68 Play to use it, with `.IPP` and the DNR
   kept, untouched, for every Mac without it. docs/09, "Riptide's .IPP6", is the long form.
   - *What changed in `radio.c`.* Gestalt `'ipp6'` (version 1 or later; `_Gestalt` from System 6.0.4 on, glue
     in `net.s`) and then OpenDriver `.IPP6`; else `.IPP` as before. A name goes to `ip6Resolve`
     (asynchronous, port filled in, IPv6 first: with RFC 6724's default the testbed's `fd68::` would come after
     IPv4), withdrawn with `ip6ResolveCancel` if the station is stopped while it runs; a bracketed IPv6
     address or a dotted one in the URL to `ip6StrToAddr`. TCPActiveOpen takes each address in turn at offset
     36 (the TCP6iopb's remoteAddr; its blocks are 130 bytes, so the three static blocks grew from 128 to 132)
     and goes on to the next when an open fails. TCPCreate, TCPSend, TCPRcv and its completion chain,
     TCPAbort and TCPRelease are unchanged, the same bytes for both drivers. The window's IPv4/IPv6 comes from
     the address the open answered with (IPv4-mapped: IPv4); on `.IPP` it is still Riptide's 198.18.0.0/15
     stand-ins that mean IPv6. Over `.IPP` an IPv6 URL is refused in plain words. Every station's start logs
     `radio: via .IPP6 ...` or `radio: via .IPP ...`. Riptide's header is copied into `mac/piplay/IPP6.h`, as
     its licence note allows (radio.c defines `__MACTCP__` first, since it names MacTCP's calls itself). CODE
     grew from 75.7 to 80.2 KB.
   - *Tested* (the solo board under QEMU, System 7.1, copies of the day's test image with this Aurora68 Play,
     a station list with `[Testbed]` and `[Testbed/Over IPv6]`, `tools/radiotest.py` behind pinet as in item
     83). With Riptide built from f592402 in the Extensions folder: `Riptide's .IPP6 is there, interface version
     1`; `http://radio.testbed:8000/stream` (IPv4 only) looked up by `ip6Resolve`, `connected to
     192.168.68.1:8000 (IPv4)`, played; `http://v6only.testbed/stream` (IPv6 only): `v6only.testbed is
     [fd68::80]`, `connected to [fd68::80]:80 (IPv6)`, played, "— IPv6" in the window;
     `http://peer.testbed:8000/stream` (both): `peer.testbed is [fd68::1], 192.168.68.1`, `no connection to
     [fd68::1]:8000, error -23015: trying the next address` (pinet relays its port 8000 over IPv4 only), then
     `connected to 192.168.68.1:8000 (IPv4)`, played; `http://[fd68::80]/stream`: no lookup, `connected to
     [fd68::80]:80 (IPv6)`, played (`docs/img/system71-aurora68-play-ipp6.png`). In each the dump held the
     test tone, 1000 Hz left and 1500 Hz right. With the image's older Riptide (no `.IPP6`): `via .IPP`, the
     IPv4 station played, v6only.testbed played through Riptide's stand-in (`connected to 198.18.0.1:80 (IPv6
     through Riptide's stand-in)`), peer.testbed over IPv4, and the bracketed address was refused (a first
     wording ran past the error window's three lines and was shortened). The three-level menu Radio >
     Testbed > Over IPv6 opened and chose its items (`docs/img/system71-aurora68-play-nested.png`; the drive
     script had to learn that a submenu of the first item opens 6 pixels lower, clear of the menu bar).
   - *Not verified:* `.IPP6` on the real SE and with a real station (no Internet in the testbed: NPO's servers
     are the built-in list's only ones with IPv6), an IPv6 address that does not answer (ipDestDeadErr after
     about 3 s, then the next address: the code path is the one the refused fd68::1 took), System 6.0.8.

89. **Files and programs on the Mac from the MacBook: the Aurora68 Agent (21 November).** The owner asked for "a
   command line on the client for jobs like this. Screen shots. Push files etc". docs/13, "Files and
   applications", is the long form; the window job's `front=1` is in docs/13's "Windows".
   - *Design.* Files need the Mac's File Manager (the kernel cannot write a mounted volume behind its cache, nor
     reach a SCSI disk), so an INIT on the Mac, `mac/piagent` (C, the `mac/c` kit, 22 KB), takes requests from a
     new block in the card window (`psmb.h`: request block at $5A000, a 24 KiB buffer at $52000, the free space
     after the input ring and after the HDMI display block) and does them from the GetNextEvent filter, which
     is application time on System 6 and 7. A request is a full path and an operation; files are opened and
     closed within it, since the filter runs in other programs' processes. The kernel side, `psmac_files.c`,
     serves `/files/list`, `/info`, `/data` (GET and PUT, MacBinary II or raw), `/mkdir`, `/delete`, `/rename`,
     `/apps`, `/apps/open`, `/apps/quit`, streaming chunk by chunk with deadlines; `aurora68.py` gained `ls`,
     `info`, `pull`, `push`, `mkdir`, `rm`, `mv`, `open`, `apps`, `quit`, the MCP server `list_files`,
     `read_file`, `write_file`, `open`, `list_apps`. An icon in the family: a terminal with a prompt and an
     arrow each way, on the extensions' puzzle piece.
   - *Found on the way* (QEMU's solo board, System 7.1, through HTTP and pinet):
     - The first boot hung right after the agent's log line, the PC at odd addresses. The stack held the text
       "startup volume ": the start-up message was built in a 48-byte buffer and is 70 characters. 100 bytes.
     - Then the Finder crashed within a minute (an RTS into the agent's data) and `apps` crashed the program it
       ran in (a CHK in its stack): GetFrontProcess's glue. Apple's interface pushes one more long, -1, after
       its argument (`moveq #-1,D0; move.l D0,-(SP)` before the selector); without it the Process Manager popped
       four bytes that were never pushed. The VBL task's WakeUpProcess, blamed first and taken out for a run,
       came back once the glue was right: without it each request waited for the front program's next null
       event, 120 to 200 ms (a megabyte took nine seconds instead of six).
     - A folder of 120 files listed one twice: the kernel began LIST at index 0 and the agent read 0 as 1.
     - Rename answered bdNamErr (-37): a bare new name in ioMisc is taken relative to the default volume; the
       full new path works. A folder made shortly before the Mac crashed was gone after the restart: the File
       Manager had kept the catalog change in its cache; mkdir, delete and rename now flush the volume.
     - An upload whose last piece was 324 bytes stalled until the 30 s idle timeout: the kernel's TCP sent a
       window update only once two segments' worth had come free. It now updates as soon as a window below one
       segment grows (`psmac_ip.c`). The receive window had been a fixed 8 KiB with everything accepted; it is
       now the file job's room (up to 24 KiB), so a large upload waits in the sender's socket.
     - LaunchApplication from inside the filter came back into the filter with the request still under way:
       the launch request was carried out twice (the second time finding the program it had just launched),
       and with a guard against that the filter spun until the kernel's deadline. The launch is now made after
       the request is answered, like System 6's Launch, which never comes back. A launch started while the
       previous one's process was still starting failed with "the application 'unknown' has unexpectedly quit,
       error 25": the FSSpec it pointed to was overwritten by the next request; each launch has its own now,
       and its Apple event is kept until the next launch.
     - Documents. The desktop database knew none of the disk's applications (PBDTGetAPPL -5012), and after
       each such look the Finder fell into a loop of alerts "an unexpected error ... of type -192"; the agent
       now searches the catalog (PBCatSearch) for an 'APPL' of the creator instead. The System 7.1 Finder
       takes no Apple events (AESend to it: noPortErr, -903), so it cannot be asked to open a document as a
       double-click would. Aurora68 Play takes none either (destPortErr, -906): a document reaches it as the
       Finder information of a launch with an 'odoc' event as launch parameters, which the Process Manager
       translates; a document for a running Play is refused with a clear reason.
     - System 6.0.8 did not run the agent at all: its system heap does not grow by itself, and an INIT that
       needs more than it has is skipped silently. A 'sysz' resource of 64 KB (`elf2init.py --sysz`) fixed it.
       System 6.0.8 reports SysVersion $0607, which the agent's log line and `/state` show as it is.
     - A MacBinary round trip is byte for byte the same but for bytes 16-127 of the resource fork, which the
       Mac rewrites with the file's name, type, creator and a date when the fork is written: that part of a
       resource fork is reserved for the system.
   - *Tested* (QEMU, the solo board, HTTP from the host through pinet and the semihosting channel): System 7.1
     (16 MB, 32-bit): a 1 MB MacBinary file (BINA/A68T, a 5 KB resource fork) pushed and pulled back,
     identical but for the reserved bytes above, its data fork byte for byte, type and creator kept, about
     140-165 KB/s each way; a text file with `--text` both ways; a second push refused (409) and replaced with
     `--force`; a folder of 120 files listed (unique names, 0.6 s); mkdir with and without `-p`, rm of a full
     folder refused, rm of a file and of empty folders, mv within a folder, to another folder, into a folder
     and with a new name; `open` of SimpleText and TeachText (launched; "running already" the second time),
     `apps`, `quit` of both, quit of the Finder refused; `open` of an MP3 started Aurora68 Play with it, and a
     1 MB upload while it played (0 underruns, the remote's screenshots during the transfer); the agent's own
     new build pushed into Extensions with `--force` and the Mac restarted through the remote, several times;
     without the agent, 503 after three seconds for `ls` and for an upload; the MCP server's five new tools.
     `front=1`: SimpleText's window under TeachText's (the agent, `front agent`, then TeachText back with
     `restore`), a Finder window under another (`front click`, the other back on top with `restore`), Aurora68
     Log's window under the Finder's (agent), refused with a Standard File dialog in front. System 6.0.8 (8 MB,
     24-bit, the Finder alone): the same file jobs (the MacBinary round trip, text, overwrite, mkdir, mv, rm),
     `apps` (the Finder), `open` of an application in place of the Finder, a document and `quit` refused (501).
   - *Not verified:* real hardware and its speed; System 7.5 and later; MultiFinder under System 6; a volume
     other than the startup disk; files over 16 MB.

90. **The test11 check: the Finder bombed while rebuilding its desktop, and a quit that could not be sent
   (21 November).** The check of the test11 image before it went to the owner found three faults.
   - *The Finder and "application died".* Programs the agent opened (SimpleText, Aurora68 Play) brought the
     Finder down when they quit, "bad F-Line instruction" (a jump to `$F8408026`), but only while the Finder
     was rebuilding its desktop file, which it does on the first start of a new image (the image is built
     with `--rebuild-desktop`); after the rebuild the same steps were fine, and Play started from Startup
     Items quit cleanly at any time. The cause is the launcher: LaunchApplication makes the program it is
     called in the new process's launcher, and the agent calls it in the GetNextEvent filter of the program
     in front, nearly always the Finder. A launcher whose SIZE resource asks for it (the 7.1 Finder's flags
     are `$7BE0`, acceptAppDiedEvents among them) is told of its child's death by an `'aevt' 'obit'`
     high-level event; with that flag cleared on a copy of the Finder, the crash went away. The 7.1 Finder
     takes the event in its own event loop (it has no `'obit'` handler in its Apple event table:
     AEGetEventHandler -1717), so the agent's filter takes it first (`take_obit`): an `'obit'` arriving at a
     launcher after one of the agent's own launches from it has died is accepted (AcceptHighLevelEvent) and
     replaced by a null event, with GetNextEvent's answer false. The filter sees it while the Finder is in
     front, as it is during the rebuild; a Finder in the background does not come through the filter (woken
     with WakeUpProcess, it still never did), so a launched program quit while another is in front during the
     rebuild is still a risk. Asking the Finder to open things itself was tried and dropped: it ignores
     `'aevt' 'odoc'`, and its "open selection" Finder event (`'FNDR' 'sope'`) sent from its own filter crashed
     it during the rebuild too.
   - *A quit that could not be sent.* An Apple event goes out from the program the filter runs in, and one
     that is not high-level-event aware has no port: with Aurora68 Log in front the agent's `quit` answered
     noPortErr (-903), "does not take Apple events", where the same quit from the Finder's filter worked.
     (The 7.1 Finder's -903 recorded in item 89 was probably the same thing.) A QUIT or OPEN request now waits
     until the filter runs in an aware program, and makes one the front program first: for QUIT the program
     to be quit, otherwise the Finder; after five seconds it is carried out where it is (`can_send_events`).
   - *`front=1` behind a message box.* Aurora68 Play's message boxes are windows without a title bar (kind 8),
     not Dialog Manager windows, so the remote clicked behind one. A front window without a title bar now
     counts as a dialog (409). The 504 for an agent whose heartbeat has stopped now says the Mac takes no
     interrupts: here it was the testbed's ASC (item 74's beep that never ends) holding interrupt level 2
     after Play's SysBeep, which the real SE does not have.
   - *Verified in the testbed (System 7.1, the test11 image):* during the desktop rebuild, SimpleText opened
     and quit with Command-Q, and Aurora68 Play quitting after its no-sound box, with the Finder up after both;
     after the rebuild, a quit sent with Aurora68 Log in front, a document opened, `front=1` with restore,
     409 with Play's box in front, the 1 MB round trip.
   - *Not verified:* real hardware; System 6 with MultiFinder.

91. **QuickTime 2.5.1 on the test image, and Sound Manager 3.2 (21 November).** The owner asked for
   QuickTime installed on the disk image, from their own copy of the QuickTime 2.5.1 installer (Apple
   software: it goes on the owner's image only and is never committed).
   - *Installed by Apple's own Installer in the testbed:* the test11 image booted on the solo board, the
     Installer opened through the Aurora68 Agent (`aurora68.py open`) and driven with remote clicks: Easy
     Install onto the startup disk, which quit the other programs, read both "Install Disk" folders and
     installed QuickTime™, QuickTime™ Musical Instruments, Sound Manager 3.2 (in place of System 7.1's 3.0)
     and MoviePlayer (in a QuickTime™ Folder). After the Installer's restart the Mac was shut down from the
     Finder, and that disk became the base the test images are built on.
   - *Found on the way:* the image script made folders from UTF-8 names, so "QuickTime™ Install Disk 1"
     arrived as "QuickTime‚Ñ¢ ..." and the Installer could not have found its archives; the folders were
     renamed with `aurora68.py mv` on the running Mac, and the script now converts folder names to Mac Roman.
   - *Verified in the testbed:* the Mac starts with QuickTime and MoviePlayer opens (its personalisation box
     was cancelled and left for the owner). With `mac.audiodump=`, Aurora68 Sound finds Sound Manager 3.2
     (it waits for the Sound Manager extension, which loads after it) and registers the card as the output
     device; the startup chime, two Finder beeps of half a second each and an MP3 in Aurora68 Play were in
     the recording. No movie was played: there is none on the disk.
   - *Not verified:* real hardware; movies.

92. **An outside code review: six findings checked and fixed (21 November).** Someone sent the owner a
   review of commit 865ebc6 (bus transport, storage, memory mapping, the latest agent change), each
   finding reproduced by its author on a host with the original C function and mocked hardware. Each
   was checked against the code here first; all six were real.
   - *A failed bus cycle reported as success* (`psmac_bus.c`, `psmac_gpio.c`). A cycle the CPLD did not
     finish within 100 ms came back with `$FF..` data and status 0, and any 16 of them over a whole run
     gave the link up. The SE's own bus-error timeout is 265 ms (the BBU, Guide to the Macintosh Family
     Hardware p. 126), and the SCSI chip's pseudo-DMA holds /DTACK until a slow drive has its byte, so a
     cycle the SE would have finished could be cut short and read as `$FF`. The timeout is now 300 ms;
     an unfinished cycle is status 1, counted and logged as a bus error; the link is given up only after
     16 in a row. *Still open:* the 68k is not given a bus error exception for it; it reads `$FF..`.
   - *Failed SD reads handed to the Mac as data* (`psmac_card.c`). After three failed reads the loaders
     marked a 16 KB chunk loaded with zeros in it, and PiDisk or the solo board's SCSI disk served them as
     good blocks. A chunk the card does not give is now also marked failed: a read or write that touches
     it gets an I/O error (PiDisk `PSMB_E_IO`, SCSI CHECK CONDITION, medium error 3/11 or 3/0C), and the
     next access tries the card again unless the Mac has written into the chunk since (`chunk_retry`).
     Write-back of that image stays off, as before. `mac.cardfail=B` (testbed) fails the first read
     covering block B. *Verified:* with `mac.cardfail=1000` the loader logged the failure and System 7.1
     started normally (the Mac never read those blocks); with `mac.cardfail=0` the loader's read of
     blocks 0-31 failed, the ROM's first SCSI read of block 0 retried them, "read from the card on a
     second try", and the Mac started from the image.
   - *USB eject after a failed flush* (`psmac_usbdisk.c`). `sync_cache` only logged a failure: the eject
     went on, said "safe to unplug", and the background flush forgot the writes. It now returns the
     result: a failed flush leaves the stick dirty (tried again half a second later) and refuses the
     eject with an I/O error and "NOT safe to unplug". *Not verified:* no USB stick under QEMU.
   - *A PFLUSH ignored* (`psmac_mmu.c`, `M68k_LINEF.c`). Every PFLUSH within 5 ms of a table switch was
     skipped, meant for the PFLUSHA SwapMMUMode issues straight after its PMOVE to TC (item 9). A
     descriptor changed and flushed in that time kept its old page. The JIT now tells the shim whether
     a PFLUSH is the very next instruction after a PMOVE (An),TC or d16(An),TC (bit 16 of the shim's
     argument), and only that one, within a millisecond of the switch's end, is skipped; every other
     PFLUSH re-walks the tables. *Verified:* System 7.1 on the solo board started and ran Speedometer
     and Octavo with the new kernel.
   - *The programmer's interrupt switch ignored* (`psmac_board_se.c`). On the SE the switch pulls /IPL2
     alone, raw level 4 (table 3-2); the level mapper kept only bits 0 and 1. Level 7 on a 68000 is taken
     on its edge, so the switch is not mapped to a level: a press (bit 2 seen without a break for 10 ms)
     asks once for the NMI the remote's `nmi` already uses (`INTF.ARM_err`), which brings up the debugger
     prompt (item 59). *Not verified:* needs the real switch.
   - *The agent taking another program's death notice* (`mac/piagent/agent.c`, item 90's `take_obit`).
     It accepted the first `'obit'` once any watched child of that launcher had died, without looking at
     whose death it was. It now reads the event's process serial number: the agent's own launch, the
     event ends there; another child's, the event is posted back to the same program unchanged
     (PostHighLevelEvent), and the watch stays for the agent's own event.
   - The review's other points went to the floppy and serial work (item 93): the IWM's timing against
     the speaker refill's 185 byte writes, and evidence that floppy and serial work at all.

93. **The SE's floppy, its modem port and the IWM's waits behind the speaker (21-22 November).** An outside
   review of the SE board (item 92 took its other findings) asked for evidence that the 800K floppy (the
   SE's IWM) and the serial ports (its SCC) work through the board layer, and named a risk: "Its
   bus-owning core can also perform 185 consecutive speaker-buffer byte writes without checking for a new
   CPU request inside that loop. That creates a plausible delay between IWM polls. Capture worst-case poll
   gaps with sound on and off." The owner cannot try either on the SE yet. Everything below is MAME's
   `macse_ps` (System 7.1 from the card's image as `mac.disk0=`, `mac.boot=image`, 32 MiB,
   `mac.rtcsim=dead`, `psmac-512x342.declrom`).
   - *A test program:* **Aurora68 IO Test** (`mac/iotest/`, `make -C mac iotest`; not in the release). Put
     in Startup Items it waits for a volume named Floppy, reads HOSTFILE (put there on the host), writes
     MACFILE (64 KiB of a fixed pattern), flushes, reads it back byte for byte, unmounts, ejects, waits for
     the disk to come back and compares again; then opens .AOut/.AIn at the speed in its own name (9600 when
     there is none), sends "A68SER <speed> BEGIN", 4096 bytes of a pattern and "A68SER END", and reads 4096
     bytes of a second pattern for up to a minute. Every step is a `[MAC] IO Test:` line with byte counts,
     CRC-32s, result codes and the driver's error flags; if the disk does not mount it reads blocks 0 and 2
     from the .Sony driver itself and logs the result code. "Sound" in its name plays a 50 s tone through
     the Sound Manager (again every 40 s while it waits), so the speaker's buffer is refilled while the IWM
     works. `tools/iotest_host.py` is the far end of the serial line in the testbed.
   - *The floppy drive was never selected* (psmac_board_se.c, `via_data`). With an 819,200-byte HFS image
     in MAME's internal drive the Mac never saw a disk: 157 IWM accesses at boot, then 20 every five
     seconds (the Sony driver's look for a disk), the desktop without a floppy. A tap on MAME's bus
     (Lua, `install_read_tap`/`install_write_tap` on $DFE000-$DFFFFF and the VIA's port A) showed why: the
     ROM's floppy driver, as it starts, writes DDRA with bit 4 clear (`$6F` on the wire), and on the SE port
     A bit 4 is vDriveSel, the choice between the two *internal* drives. A pin the 6522 does not drive is
     left to the TTL input it feeds, which floats high; MAME's 6522 presents it as 1, and `devsel_se_w`
     then connects no drive at all: every sense read came back 1, "no drive". On the IIci bit 4 is the
     overlay, an input after the boot (item 69 reads it for the parity question), so the ROM has no reason
     to drive it. The user's SE read that bit as 1 on one start (item 69), so the same is expected there.
     The board layer now drives bit 4 as an output at 0 on the wire, as it already drove bit 6 (the screen
     buffer); what the ROM reads back is unchanged (item 69's rule for an input bit 4 still applies). The
     second internal drive of a two-drive SE is not reachable (the IIci ROM knows of one internal drive
     and an external one, chosen by the IWM's SELECT line).
   - *After the fix* the drive answers: the sense lines (disk in place, ready after two index pulses),
     the motor, steps, and the IWM's data register, 12,000-16,000 IWM accesses every five seconds while the
     Mac reads. The Start Manager reads the disk at boot and ejects it (not a startup disk), and the Finder
     tries to mount it. It ends in "This disk is unreadable: Do you want to initialize it?".
   - *Why the testbed cannot read a floppy as it is.* MAME's emulated time is pinned to the wall clock
     (docs/06), the disk turns in emulated time, and a bridged cycle costs 45-450 us of wall clock under
     QEMU's semihosting: the tap's timestamps show the ROM's read loop sampling the data register every
     60-200 us, while a GCR byte lasts 16 us. The driver sees one byte in five or ten. The bridge now has a
     time divisor (`PSMAC_BRIDGE_TDIV`, the state register `TDIV`; reference/mame-psmac.patch, docs/06), and
     `mame/floppy.lua` slows emulated time by 64 while the IWM moves data. With it the reads are whole:
     address fields `D5 AA 96 96 9A 96 D9 D6 DE AA` (track 0, sector 2, side 0, format $22: two sides,
     2:1 interleave; checksum $20, the four exclusive-ored), data fields of `96`s (zeros) ending in `DE
     AA`, sync `FF`s, at the IWM's 16 us a byte. The mount still failed. The IO Test's own reads from the .Sony driver
     (the disk put in at 115 s, after the Finder had started the program; divisor 64): block 0 came back
     whole (result 0, 512 bytes, the zeros of a disk that is not a startup disk) in 134 ticks; block 2
     came back with -72, badDCksum, the data field's checksum wrong, with the buffer already holding the
     master directory block's signature `BD` and creation date (`4244E727`). So the bytes arrive and
     decode, and now and then one is lost: under QEMU a bridged cycle is held back 5-15 ms now and then by
     QEMU's own scheduling of its virtual cores (the bus-wait figures below), still 80-230 us of emulated
     time at 1/64, ten GCR bytes or more. A divisor that covered those would stretch a boot to hours. In
     the testbed the floppy is shown through the board layer as far as sectors read from the disk, not as
     a mounted volume.
   - *Not shown in the testbed:* a file written and read back on the floppy, eject and reinsert, and a boot
     from a floppy (no System 6.0.8 floppy among this machine's test assets). The IWM's write path was never
     reached, so MACFILE never existed for `hcopy` on the host (MAME writes the image back on an eject,
     `call_unload`, which the test relied on).
   - *Serial.* MAME's SE (and IIci) machines wire SCC channel A, the Mac's modem port (.AIn/.AOut), to
     the slot named `printer`, channel B to `modem`: `-printer null_modem -bitb socket.127.0.0.1:PORT` is
     the modem port. With nothing attached to channel A the IO Test's write at 9600 completed: 4096 bytes
     and the two lines, CRC-32 a4574272, in 454 ticks (7.6 s; the line itself needs 4.3 s). With MAME's null
     modem there (which asserts CTS, DCD and DSR) the write never completed at 9600 or 57600 (at 9600 the
     Mac took no level-4, SCC, interrupt in the whole run), and what reached the host was not the data: at
     the null modem's 57600 the bytes were `00` and `E0` (each one bit of a slower line, as a receiver at
     the wrong speed sees it); at 9600 a descending run `FE FD FC ...` of 255 bytes, the same in the
     `modem` slot as in `printer`, so not the test's. With MAME's RS-232 loopback in the slot instead (transmit back to receive) the write completed far too fast for the line: the 4132 bytes
     in 144 ticks at 9600 (2.4 s; the line needs 4.3 s) and in 4 ticks at 57600 (it needs 0.72 s), and the
     Mac got back 2064 of them at 9600 and 6 at 57600, with no error flag from the driver (the 2064 match no
     simple part of what was sent: not the first half, not every other byte). So in this testbed the SCC
     moves bytes in both directions, but at a speed that is not the one asked for, and the far end cannot
     decode them. A guess, not checked: MAME's `macse_ps` gives the SCC no TRxC clock (`configure_channels(
     C3_7M, 0, C3_7M, 0)`, as mac128.cpp's SE) where its `maciici` gives 3.6864 MHz on all four clock pins,
     and the IIci ROM's serial driver may take a different clock source from the SE ROM's. Serial is not
     shown working, in either direction, at either speed; the SE itself is the place to find out.
   - *The poll gaps.* `mac.buswait=1` (psmac_bus.c, `bw_report`): core 0 notes when it posts each request
     and how many cycles the wire had seen; the service core, as it takes the request, files the wait and
     the number of its own cycles that went out in between, by whether the SE's speaker is playing
     (`psmac_se_speaker_busy`), for every request and for the IWM's alone, and the heartbeat prints each
     five seconds' half, 99 % and 99.9 % (half-octave steps) and the longest since the start. Under QEMU
     the microseconds are mostly QEMU's own scheduling of its four virtual cores (waits of 5-15 ms with
     *no* cycle of the service core's in front of them); the cycle count is the figure that carries to the
     GPIO, where one byte write is a microsecond or two (item 71).
     The old refill (the same kernel with `psmac_serve_waiting` returning at once; System 7.1 with the
     chime, then the IO Test's tone; 400 s): with the speaker playing, up to **188** of the service core's
     own cycles went out in front of a request of the Mac's (185 of a half, the VBL poll, the VIA's speaker
     bits), up to **174** in front of an IWM access (134 of them came while it played); with the speaker quiet up to **160** (113 in front of
     an IWM access): the SE's screen rows, four of 32 words a call, have the same shape. On the GPIO that is
     some 0.2-0.4 ms, a dozen to two dozen GCR bytes: enough to lose a sector being read, and for a write,
     where the IWM must have its next byte within 16 us, an underrun. With `mac.sesound=off` and
     the old kernel (300 s): at most **128** in front of a request (four rows of 32 words), at most 1 in front
     of any of 107,668 IWM accesses, whose bursts happened not to meet a screen update in that run; in the
     sound run above one did, 113 cycles of rows in front of an IWM access.
   - *The fix* (psmac_bus.c `psmac_serve_waiting`, psmac_board_se.c). The request hand-off of the service
     loop is now a function of its own (`serve_request`), and the speaker's 185 byte writes and the screen
     rows' 32 word writes call `psmac_serve_waiting` after each one: a request that has come is carried out
     there and then, between two of the errand's cycles. The 68000's bus has no notion of who asked, and
     the two never touch the same addresses (the speaker and screen buffers are the kernel's part of the
     SE's RAM). serve_request does not call back into the speaker, so the errands cannot nest. On the
     GPIO a half with the Mac polling flat out now takes up to twice as long (one cycle of the Mac's per
     byte), well inside the quarter frame (4 ms) it has. The same run with the new kernel (400 s): with
     the speaker playing at most **4** of its own cycles in front of a request in all but two windows (22
     and 11 once each, during the startup chime), at most **1** in front of any of 335 IWM accesses; with
     the speaker quiet at most 1 in front of an IWM access (97,249 of them) and 33 once in front of any
     request, the one-time read-back of screen rows 0 and 100 (item 68), which stays as it was. The
     speaker's report line, old against new: halves noticed late 21 % against 12 %; underruns (the FIFO
     empty inside a sound) 0.37 against 1.2 million, with 2.8 against 4.0 million samples played. The
     underruns are the testbed's FIFO pacing over the bridge (item 71: they were there before, and the
     two runs played different amounts); they need the hardware's figures to be judged. A half now takes
     up to 14.7 ms there (4.2 ms before): each cycle of the Mac's let
     in is a semihosting round trip under QEMU; on the GPIO the 185 cycles at most let in add a third of a
     millisecond to the 0.3 ms a half takes. The kernel as merged with items 94-97, once more (240 s, the chime and
     the tone): the Finder at 95.8 s, at most 4 cycles in front of any of 422,376 requests with the
     speaker playing, at most 1 in front of an IWM access.
   - *Not verified:* anything on the real SE: the floppy through the PiStorm's GPIO (now that the drive is
     selected), the IWM's timing there with and without sound, writes, serial at any speed.

94. **No IPv6 station would play on the SE (21 November).** The owner: "can't connect to any IPv6 radio in
   Aurora68 Play". The only stations with IPv6 are NPO's, at icecast.omroep.nl. The streams still answer
   plain HTTP; the name is a CNAME to icecast.npocloud.nl, which has eight or more AAAA records beside its
   A records.
   - *Cause:* Riptide's `ip6Resolve` put every IPv6 address before every IPv4 one and cut the list to the
     caller's array, and Aurora68 Play asks for eight. So the answer held eight IPv6 addresses and no
     IPv4: on a network whose IPv6 does not reach NPO's servers, Play tried the eight, each until it gave
     up, and never fell back to IPv4. Item 88's test name had one address of each family and could not
     show it. Why IPv6 does not reach NPO from the owner's network is a separate question (the Mac's
     log will say which error each address gave).
   - *Fix:* Riptide 7b3c3b1 alternates the families when an answer does not fit (RFC 8305, section 4),
     so the second address is an IPv4 one; Aurora68 Play gives each address but the last 8 seconds to
     connect (15 before), so a dead IPv6 path costs 8 seconds. pinet answers a new name of NPO's shape,
     `many.testbed` (a CNAME, nine IPv6 addresses that answer nothing, the peer's IPv4 address).
   - *Verified in the testbed* (System 7.1, the QuickTime image with this Riptide and Play, a station
     list with `Many (like NPO) = http://many.testbed:8000/stream`, radiotest.py behind pinet): "many.testbed
     is [fd68::901], 192.168.68.1, [fd68::902] ...", "no connection to [fd68::901]:8000 ... trying the next
     address", "connected to 192.168.68.1:8000 (IPv4)", HTTP 200 and the stream playing.
   - *Not verified:* NPO from the owner's network.

95. **A push over the owner's WiFi that stalled and held the agent (21 November).** The owner pushed the
   fixed Riptide (537 KB, MacBinary) into System Folder:Extensions with `--force` over WiFi. The client
   hung; stopped and run again, it was told "another file job kept the agent busy", and every later
   attempt was refused. The log showed `[FILES] push` and then no end to it, about 15,000 frames each way
   in half a minute, 18 dropped, and the SYN count climbing with the client's retries.
   - *Three faults:*
     - **No timeout:** nothing ended an upload whose body stopped arriving (the agent's requests had
       deadlines, the wait for the network did not), so the stalled job held the one job slot until the
       Pi restarted.
     - **Unsafe overwrite:** `force=1` emptied the existing file at the start and wrote into it, so the
       Riptide extension on the owner's Mac was left part-written.
     - **Overlapping retransmissions dropped:** the kernel's TCP took only segments starting exactly at
       rcv.nxt, so a retransmission overlapping bytes already taken was dropped rather than trimmed.
   - *Fixed:*
     - `psmac_files.c`: an upload with nothing new for 20 s ends with 408 "the upload stopped arriving".
     - `force=1` writes a new file beside the old one ("name.part", cleaned up like any new file if the
       upload breaks); only once its information is set is the old file deleted and the new one renamed
       into place. If the old file cannot be deleted (in use), the new one stays beside it and the answer
       says so.
     - `psmac_ip.c` trims an overlapping segment to its new bytes.
     - pinet has `PINET_LOSS=P`, losing P per cent of TCP segments each way.
   - *Tested in the testbed:*
     - With 3% loss, the old kernel and the new one both pushed Riptide whole (13 and 18 s), the new one
       through Riptide.part, delete and rename.
     - The loss alone did not reproduce the owner's stall; what the owner's WiFi does that the testbed
       does not is still unknown. If it happens again, a packet capture on the client (`tcpdump` of port
       8068) will show it.
     - An upload that sent half its body with `force=1` and went silent: after 22 s the client had
       `408 Request Timeout`, "the upload stopped arriving: 268992 of 537984 bytes in, nothing more for
       20 s; the partial file was deleted". Riptide in Extensions was unchanged (537,566 bytes of
       resources before and after), no Riptide.part was left, and the next jobs ran at once.

96. **The Macintosh Plus, 128K, 512K and 512Ke; a first start from blank parameter RAM; a slow card; the
   SCSI ID the testbeds use (22 November).** The owner asked for the Plus as a board beside the SE, and
   then the original Macintosh. Neither owner nor project has one: everything here is the MAME
   testbed's, and the owner's testers will try the hardware.
   - *The testbed machines* (`reference/mame-psmac.patch`, `src/mame/apple/macplus_ps.cpp`):
     `macplus_ps` (the Plus's logic board, its 5380 with pseudo-DMA, the M0110A keyboard with `-kbd usp`,
     which wants `mame/roms/mackbd_m0110a.zip`), `mac512ke_ps` (the Plus without the 5380, 512K) and
     `mac512k_ps` (the 128K/512K board: the 20-byte clock chip, 400K drives, `-ramsize 128K` for the
     128K). None of them needs a ROM dump, the bridged CPU never running the board's own ROM; `macse_ps`
     now fills its ROM region the same way (it had asked for `macse.rom`, which this build machine never
     had, and would not start). `tools/run-fullstack.sh` takes `HD=none` for a machine without SCSI and
     `MAME_EXTRA=` for more options (a half-done edit had left `HD=` ignored for a few hours).
   - *The kernel* (`mac.board=plus`, `128k`, `512k`, `512ke`; `psmac_board_plus.c` beside
     `psmac_board_se.c`, whose SE layer they share): the overlay through VIA PA4, DDRB bits 3-6 left as
     inputs, a software ADB transceiver in place of the SE's ADB chip with the Plus's own keyboard and
     mouse (and USB and Bluetooth input) as ADB devices, SCSI pseudo-DMA by polling DRQ, the board's own
     RAM size for the screen and sound buffers. On the 128K and 512K, whose chip has no extended parameter
     RAM, the clock-chip stand-in answers for all of it from `pram.bin` on the card. Aurora68 Machine sets
     Gestalt: About This Macintosh reads "Macintosh Plus", "Macintosh 512Ke", and plain "Macintosh" on the
     128K and 512K (System 7.1's name for type 1; the owner chose to leave it so). All four reached the
     Finder under System 7.1: the 128K/512K/512Ke at 128 MiB from the card's image (they have no SCSI),
     the Plus at 32 MiB from its SCSI disk; 8 MiB in 24-bit mode crashes QuickTime on every board with the test
     image, so 32 MiB or more for tests.
   - *A first start from blank parameter RAM.* The first 512Ke boot stopped at the question-mark disk
     without opening PiDisk. A trace of $78-$7B showed why: the IIci ROM, finding no valid parameter RAM
     (a Plus's or a blank chip's), writes zeros to the four bytes, then ff ff ff df (SCSI ID 0, its
     default startup device), and reads them back; the view of item 67 kept every write the Mac made, so
     the Mac read the SCSI default and the card's boot record never ran. The view now gives a written byte
     back only to a read of that byte that comes next, with no other access to $78-$7B between (the ROM's
     parameter RAM test, 0x40841DA2, writes one byte and reads it at once); every other read is given
     slot 9. Verified from an all-zero `rtc` file: the card's image to the Finder, "Macintosh 512Ke".
     A real Plus or SE meets this at its first start with Aurora68.
   - *A slow card.* The first run after a power cut (the host's page cache cold) ended in "PiDisk: prime
     error -036" and the question-mark disk: one semihosting read of the image took 0.7 s, longer than
     PiDisk's spin on the done word, and only USB commands moved the progress word the driver then waits
     on. The BLOCK service now moves it before each step that may wait (a semihosting chunk, each card
     chunk `psmac_card_need` loads). Verified with `mac.cardslow=10000` and a 256 MB FAT16 card image
     (`CARD=`): the Finder, with mailbox calls of up to 3.7 s; the same kernel without the bump, prime
     error -036.
   - *The SCSI ID.* MAME puts these Macs' disk at SCSI ID 6. With the card's image published and the
     parameter RAM naming no disk, `mac.boot=auto` asks for ID 0 first; the Start Manager waits for it
     (0x40801460, about 15 s), then takes the first startup disk in the drive queue, the card's, whose
     drive is queued before the SCSI drivers load. So on the SE and the Plus a disk at ID 6 lost to the
     image; moved to ID 0 (`MAME_EXTRA='-scsibus:6 cdrom -scsibus:0 harddisk -hard ...'`) the SE started
     from SCSI and mounted the image after it. This is the order item 67 wrote down; whether a disk at
     another ID should come before the card is the owner's to decide.
   - *The first real Plus (22 November, a tester of the owner's).* System 7.0.1 started from a disk image on
     the card (the Plus's SCSI bus empty, answered by the kernel), keyboard and mouse working; but the pointer
     was jerky and moved on its own. The heartbeat over 114 s: 227,534 polls, 1,180 X1 edges and 49,584 Y1
     edges, 435 a second, so a Y line that chatters or reads that are not the line. The decoder counted a
     step at each X1 or Y1 edge read in RR0 and read X2/Y2 from port B after it, only when X1 or Y1 had moved:
     two edges between polls were no edge, and a port B line that changed between the two reads turned the
     step round. Rewritten as a quadrature decoder: both RR0s and port B read back to back at each poll
     (8,000 a second by default, `mac.plusmouse=`), each axis's two-bit state followed through every
     transition (two a step, the Plus's resolution), a level taken only when two polls in a row agree
     (`mac.plusdebounce=0` for none), a poll with both bits of an axis changed counted and ignored. A host
     simulation (a quadrature mouse with jittered polls): exact up to 3,000 transitions a second; at rest no
     movement with 5 or 20% of reads corrupted; moving with 5% corrupted, 98% of the distance (90% without
     the debounce). The old decoder in the same simulation was 205 steps out after 3,500 a second there and
     back. The heartbeat now counts each line's changes (X1, X2, Y1, Y2), jumps and one-poll glitches, which
     says on the next log whether the Y line itself is noisy. On the tester's machine (a 512Ke, run as
     mac.board=plus, which works because its 512 KB repeats through the Plus's address range): "miles
     better". Its next log: X1 4,782 and X2 4,768 changes, Y1 107,004 and Y2 5,566, and 211,218 one-poll
     glitches filtered: the Y1 line itself is noisy (the mouse's vertical encoder or its wire), and the
     decoder now cancels it.
   - *Still a little sluggish, and a faint whine (the same tester).* The compact Mac's screen was compared
     and sent at 30 frames a second, the HDMI conversion's rate, so the pointer on the glass moved at half
     the display's: now 60 (psmac_display.c; the SE testbed: 300 frames compared in 5 s, was 150). The
     speaker's buffer was left between sounds holding the last sound's 370 samples (or the board's RAM at
     power-on), played 60 times a second behind a switch that may not silence it all: it is now filled
     with one level when a sound ends and before the first ("buffer silenced" in the heartbeat; twice in
     the SE testbed, at the start and after the chime).
   - *Stray words on the 512Ke's screen, and the whine again.* With the screen at 60 frames a second the
     tester saw short dotted marks in the desktop pattern, single words, gone when the pointer passed over
     them: the Pi's copy right, the board's memory not. While no row is waiting, one row a tick is now read
     back and any word that differs written again (the screen every 5.7 s); the first twelve are logged
     with the word sent and the word found, to tell an address line from a data line. The whine stayed
     with the buffer silenced, so it is not the buffer: the mouse's polls, bus reads at a fixed 8 kHz,
     are now spread from half to one and a half periods (mac.plusjitter=0 for fixed), and mac.plusmouse=0
     tells whether they are the source. The same log: Y1 2,300 changes in 5 s with the mouse nearly still,
     Y2 none: the tester's mouse's Y1 line chatters by itself.
   - *The bus explained, in part (docs/18, the same evening).* The research found that the PiStorm's current
     CPLD firmware takes read data about one 68000 clock early (since an Amiga speed-up of June 2021), which
     the SE's BBU hides by delaying /DTACK and the Plus-era PALs do not; that the Z8530 wants 2.2 us between
     accesses on these boards, which only the later glue chips enforce; and that the tester's board is very
     likely a reproduction 512Ke with modern PLDs. So the earlier reading of "Y1 chatters by itself" was
     probably wrong: the kernel read channel A's RR0 and then channel B's one bus cycle apart, and Y1 was
     the one read second. Two kernel changes follow its recommendations K1 and K3: every SCC access on the
     128K/512K/512Ke/Plus waits until 3 us after the last (psmac_gpio.c, the Mac's and the kernel's alike);
     and on those boards the screen check reads nothing back, it rewrites one row a tick from the Pi's copy
     ("rows rewritten blind"; mac.screencheck=on for the read-back, off for neither). Neither can be seen
     in the testbed (MAME's SCC and RAM have no such timing); the tester's next log will say.
   - *The VIAs (22 November, from the owner).* Both pre-SE machines in the field have original Rockwell R6522
     VIAs, NMOS with TTL input levels, which take the PiStorm's 3.3 V as high: docs/18's concern about a WDC
     W65C22S (inputs at 0.8 VDD) does not apply to them. That leaves the CPLD's early read sampling against
     the boards' PAL (or reproduction GAL) /DTACK timing, and the SCC's recovery time, as the leads.

97. **FAT32 and exFAT on the Mac: disk images on sticks, and an HFS view of a stick or a card folder (21
   November, issue #20).** The owner wants sticks formatted by Windows, Linux or a modern Mac, and a folder
   on the SD card, usable on the SE as ordinary disks with nothing installed on the Mac. No file system is
   native to both: macOS 10.15 and later have no HFS, System 6 and 7 read only HFS (FAT needs PC Exchange
   from Mac OS 8). So the Pi translates. Until now (item 75) a non-HFS stick was refused with a log line.
   - *One reader* (`psmac_fatfs.c`): FAT12/16/32 and exFAT through the caller's sector function, no
     allocation; the volume on a bare stick, in an MBR partition, or in a GPT's Microsoft basic data
     partition (a stick from Disk Utility has a 200 MB EFI system partition, FAT32 itself, in front: it is
     passed over); VFAT long names, exFAT entry sets with their checksum and UTF-16 names, FAT chains and
     exFAT's NoFatChain runs, ValidDataLength. Directory reads are resumable so callers can bound a step.
     Found while testing: mkfs.vfat makes "FAT32" volumes with fewer than 65,525 clusters (a 256 MB card
     with 4 KB clusters), which Microsoft's cluster-count rule calls FAT16; as Linux does, a boot sector with
     no 16-bit FAT size and no fixed root is taken as FAT32. The card's own small FAT writer (pairings,
     logs, cmdline.txt, its disk images) stays as it was; the new reader serves the exchange folder and sticks.
   - *Stage 1, disk images on FAT/exFAT sticks* (`psmac_usbdisk.c`). A stick is now a list of volumes; the
     published slots and core 1's job slot are numbered by volume (four, PiDisk's units). Every disk image in
     a FAT/exFAT stick's root (`.image .dsk .hda .img .hfv`) that holds HFS, bare or as an Apple partition
     map's Apple_HFS partition, is a writable volume read and written in place in the file's clusters (at most
     256 pieces): writing inside a file changes no FAT, directory or size. An image that is not HFS (a Pi OS
     `.img`) is skipped with a line. Ejecting one volume leaves the others; "safe to unplug" when none is left.
   - *Stage 2, the HFS view* (`psmac_hfsview.c`): a genuine HFS volume made in memory from a folder (the
     card's "Mac Exchange", `mac.exchange=`) or a whole stick (`mac.usbview=off` to skip): boot blocks, MDB,
     volume bitmap, an extents B-tree that is only its header (every fork is one extent), a catalog B-tree;
     512-byte nodes as Inside Macintosh: Files describes them. Only metadata is in memory: the allocation
     blocks are laid out fork after fork and a read of one becomes a read of the clusters holding those bytes.
     AppleDouble `._name` files (entry 9 Finder info, entry 2 resource fork, read in place at its offset in
     the `._` file) give files their type, creator, flags and resource fork; the `._` files and dot files
     (.DS_Store, .Trashes, .Spotlight-V100) are not shown, FAT-hidden files are invisible. Names: UTF-16 to Mac
     Roman with decomposed accents composed first (macOS writes NFD), `?` for what Mac Roman lacks, `:` as `-`,
     names over 31 characters keep a short extension behind an ellipsis, clashes in one folder (in the File
     Manager's order: case folded, accents kept) get " #2", " #3" in directory order, so the same medium
     always gives the same names. DOS dates (local time, as the Mac's clock) to Mac time. The allocation block
     is the smallest multiple of 512 that fits everything in 65,535 blocks; over 2 GB (System 7.1's limit) the
     largest files are left out and the log says how many. At most 32,000 entries. The volume is locked
     (drAtrb bit 15, and the unit not writable), so the Finder refuses writes. Leaf nodes of the catalog are
     put together again at each read, so its bulk never sits in memory. The making is split into steps of at
     most 48 sectors (core 3 for the card, every other card pass; core 1 for sticks, between the Mac's jobs).
     The view is at least 800 KB (hfsutils refuses smaller volumes; the rest is free blocks).
   - *What hfsutils showed while it was written:* a map node's record must end at $1FA, 492 bytes, not 494
     ("malformed b*-tree map node"), which a 10,000-file catalog needs (more than 2048 nodes).
   - *What the testbed showed:* the first stick's view "gave read errors" without any transfer failing: the
     reader's counters were never zeroed, and the kernel's heap is not zeros as the host's fresh memory is.
     The host tests now fill every allocation with $A5, and reproduce it with the old reader.
   - *Memory per volume* (the log's "KB of memory"): about 130 bytes per file or folder, 8 per fragment, 4 per
     catalog record, 512 per index node, 8 KB of scratch: 342 KB for the card folder of 1,522 files and 27
     folders; 2.6 MB for 10,000 files. While it is made, the UTF-16 names too (freed after). 8 MB of the
     kernel's heap are always left to the rest; a volume that would need more fails with a line.
   - *Verified on the host* (`make -C mac check`: `tools/fatfs_test.sh`, `tools/hfsview_test.sh`): a test tree
     (Mac files with hand-made AppleDouble files laid out as macOS writes them, long, accented, CJK and emoji
     names, clashes, 20 folders deep, an empty file, a fragmented file, hidden and system names) as FAT16 and
     FAT32 (mkfs.vfat, mcopy) and exFAT (the new `tools/mkexfat.py`, fsck.exfat clean; bare, MBR, GPT after an
     EFI partition, NFD names, 4/32/64 KB clusters): the reader finds all 325 files with their bytes; the view,
     read with hfsutils (private HOME), has exactly the expected names, every file's data fork, and both forks,
     type and creator of the Mac files (`hcopy -m`); 10,000 files in one exFAT folder (2,770 catalog nodes,
     depth 5, a map node); three 900 MB files (sparse) of which the largest is left out and the rest read back
     with 29,184-byte blocks; a folder as the volume. No step reads more than 48 sectors.
   - *Verified in the solo testbed* (QEMU, System 7.1, the card with "Mac Exchange" holding SimpleText (from
     the test image, split into data and `._` file) and Aurora68 Slots (mac/build, split the same way) beside
     the test tree with 1,500 files in one folder; an exFAT stick in a GPT after an EFI partition with an HFS
     floppy image, Aurora68 Slots with its `._` file, 10,000 files in one folder), through the Aurora68 Agent,
     that is, the Mac's own File Manager: "Mac Exchange" made in 382 ms (224 reads), mounted, locked
     ("403: the volume is locked" for a push); its names as on the host ("Quarterly report for th… #2.doc",
     "?? #2.txt", "Grüße aus Köln.txt", "Ω and π.txt"); a file 20 folders down; SimpleText pulled back as
     MacBinary with both forks and APPL/ttxt identical to the original; a fragmented 300,000-byte file
     identical; SimpleText and Aurora68 Slots launched from the card's folder and running
     (`docs/img/system71-exchange-slots.png`). The floppy image on the exFAT stick mounted writable, a file
     pushed into it, and on the host the image inside the stick holds it ("written on the Mac").
     The stick's own file view failed in that run (the counters above). With the fix, the next run: "[USB]
     disk 0: ready as the HFS volume "USB STICK": 10002 files ... 2582 KB of memory; made in 241 ms (238
     reads)", a PiDisk unit of its own beside the floppy image; through the Agent the stick's root (Aurora68
     Slots APPL/PISL, Grüße.txt, Many with 10000 entries, f10000.txt there), Grüße.txt's text, and Aurora68
     Slots pulled back with its resource fork and type identical to mac/build's. The Finder built a desktop
     database for the locked stick in memory ("Rebuilding the desktop file" for about a minute with 10,000
     files, then quiet). In the Finder: "Mac Exchange" opens with the lock in the window's corner and "zero
     K available", the icons placed by the Finder (`docs/img/system71-exchange-window.png`); its
     International folder shows the converted names (`docs/img/system71-exchange-names.png`). Put Away of
     USB STICK: "ejected by the Mac; 1 more of its volumes are on the Mac: not yet safe to unplug"; of Stick
     Floppy: "ejected by the Mac (2085 blocks read, 2 written): safe to unplug", both icons gone.
   - *Not verified:* real hardware (a stick formatted on a modern Mac, the SE); System 6.0.8 (the view is
     plain HFS, which System 6 reads, but no run was made); the Finder's handling of a view of many thousand
     files in its windows at the SE's speed. Stage 3 (writes back to FAT/exFAT) is not done; its plan is in
     issue #20.
98. **The video card: MPEG-1 decoded on core 1, drawn into the Mac's own screens (22 November, issue #23).**
   The owner asked for YouTube on the Mac, "elegant", through a card that exists only in the Pi and that
   Alice68 could share; then, the same evening, that it play on the SE's own screen as well as on HDMI ("yes,
   it is going to look crap, but good proof of concept"), and that nothing in it lean on the remote control,
   which is for debugging. docs/16 is the design: a helper on the owner's network converts any video to an
   MPEG program stream (MPEG-1 video, MP2 sound, issue #22, done); the Mac's program fetches it over the Mac's
   own TCP/IP and copies the bytes into the card (issue #24, not yet written); the card only decodes.
   - *The decoder:* pl_mpeg (phoboslab, MIT, one header, vendored unmodified in `third_party/pl_mpeg`, compiled
     once in `psmac_plmpeg.c` with `PLM_NO_STDIO` and the TLSF heap). It reads its bit stream a byte at a
     time, so the big-endian kernel needs nothing special; it keeps times as doubles and its MP2 synthesis in
     floats, which core 1 may use (no JIT there, as for minimp3, item 82). It needs the next picture's start
     code before it decodes a picture, so a stream that runs dry mid-picture costs nothing but a wait.
   - *The core* (`psmac_video.c`, `psmac_video.h`, nothing NuBus in either): a 4 KiB block and a 512 KiB byte
     ring, the Mac writing head and the card tail, as the sound card's stream channel does (and with its rule
     that a new head is used only once it has stood for 50 us). Commands start, pause, resume and stop; a seek
     is stop, the new stream's bytes, start. The geometry (screen, rectangle, visible) is read under a
     sequence number. One slice per call from core 1's loop beside the mixer (`psmac_usb.c`): a picture
     decoded, a block of sound, or a picture drawn. The clock is the sound when the stream has some and the Pi
     an output: the stream time of the first sample given to the mixer plus the frames the mixer has played
     from the card's queue (`psmac_audio.c`, source 5, its own resampler, a pause stops taking from it). With
     no sound, or no output (QEMU has no HDMI audio), the Pi's timer, held while paused or dry. A picture is
     drawn even when late unless it is more than two frames late and the last was drawn under 80 ms ago:
     without B-frames every picture is the next one's reference, so only drawing can be skipped.
   - *Drawing* goes into the screen's own frame buffer, at its depth, scaled to the rectangle (nearest pixel):
     1 bit by an 8 x 8 Bayer threshold on the luminance; 2, 4 and 8 bits through a 32,768-entry table of the
     nearest entry of the screen's colour table with an ordered dither added (made again when the Mac changes
     the table: 67 ms for 256 colours under user-mode QEMU); 16 and 32 bits direct. The screens' own paths
     then carry it: the SE's changed rows over the wire (item 68), the HDMI screen to the VideoCore at 30 Hz.
     So the Mac's screenshots show the video too, and a window over it is the Mac's business (its program
     says "not visible"); the Aurora68 Log window, repainting as the log scrolled, overwrote the picture in
     the first runs, which is what it should do.
   - *The card* (`psmac_videocard.c`): slot $C, not the $B of docs/16's first draft. The IIci's built-in video
     answers in slot $B's space (its frame buffer is at $FBB08000, docs/10), so the ROM's tables do not map
     that space one to one; $C, $D and $E are the IIci's real NuBus slots, empty in the SE and in MAME. 1 MiB
     of Pi RAM after the big frame buffer is the window, mapped at $FC000000 and at $FCC00000 (where 24-bit
     mode reaches the slot); 16 KiB after it is the declaration ROM at the slot's top: 188 bytes, board
     "Aurora68 Video" (BoardId 'AV') and one sResource {$7050, 3, 1, 'AV'} "Aurora68_Video" with no driver,
     MinorBaseOS 0, MinorLength 1 MiB, compiled into the kernel from `tools/mac/mkvideodeclrom.py` (`make -C
     mac video-declrom`), so the card is there whichever declaration ROM slot 9 gets. Aurora68 Slots, in the
     solo board's start-up items, listed `slot 9 "PiStorm-SE", slot $C "Aurora68 Video"; empty: $A $B $D $E`.
     `mac.video=off` leaves slot $C empty and carves nothing.
   - *Testing before the Mac's program:* `mac.videotest=PATH,LEFT,TOP,WIDTH,HEIGHT,SCREEN[,DELAY[,PAUSE_AT[,SEEK_AT]]]`
     feeds a host file through semihosting into the ring as the program will (32 KiB at a time while there is
     room, eof at the end), with a two-second pause and a seek back to the start on demand. The test movies
     are ffmpeg's `testsrc` and a 440 Hz tone converted with the helper's own `ffmpeg_args` (320 x 240, 512 x
     342, 640 x 480; 25 frames a second, MP2 128 kbit/s). Before any QEMU run the core was built for Linux
     with stand-ins for the kernel (a fake screen at each depth, a mixer that plays in real time) and run
     under qemu-aarch64: 250 of 250 pictures shown in 9.98 s; with the sound clock and a 3 s pause, 13.00 s.
   - *Testbed, solo board* (QEMU, the Mac's 640 x 480 screen at 1 bit): 320 x 240 at 160,120, 250 decoded, 250
     shown, none dropped, never dry; decoding 1.1-1.5 ms a picture (at most 4.6), drawing 0.9-1.1 ms, 5-10 % of
     core 1; the pause (two seconds at 4 s) and the seek (stop at 6 s, the file again, start) both went
     through (stream 2 played to its end). 640 x 480 over the whole screen: decoding 7.5 ms (at most 13.3),
     drawing 4.3 ms, 30 % of core 1, 150 of 150 shown. Picture: `solo-board-1bit.png` (scratch, not
     committed: a screenshot of the Mac, from Apple's software).
   - *Testbed, SE board* (MAME's SE through the bridge, System 7.1 from the card image, the Finder at 100 s):
     320 x 240 at 96,51 of the SE's own screen at 220 s: 250 of 250 shown, decoding 1.1 ms, drawing 0.8 ms, 8 %
     of core 1; MAME's own screenshots show the dithered pattern and its counter moving on the SE's screen.
     The audio dump (`mac.audiodump=`) holds the 440 Hz tone from 220 to 224 s, nothing during the pause, and
     again from 226 to 232 s: ten seconds of sound in step with the pictures. The SE's screen rows went at
     about 1,600 a second over the testbed's bridge (6 to 7 pictures of 240 rows a second, so MAME shows two
     pictures torn into one now and then); the GPIO's ten milliseconds a screen (item 68) is ample for 15. The
     whole SE screen (512 x 342): 150 of 150 shown, decoding 3.8 ms, drawing 2.9 ms; about 1,450 rows a second
     reached MAME. With the HDMI screen (psmac-se.declrom, slot $A at 640 x 480, the Mac in millions): 250 of
     250 shown on screen 1 in colour, decoding 1.4 ms, drawing 5.7-6.8 ms (the colour conversion is the cost),
     22 % of core 1; the VideoCore screenshot shows the colour bars and the moving counter inside the
     desktop's pattern. Core 3's service loop turned 213,000-229,000 times in five seconds before, during and
     after the play: the card's work stays on core 1.
   - *Not verified on hardware:* the Pi 3's own decode time (QEMU's TCG is no measure of an A53: these numbers
     say only that the work fits and how it divides); the HDMI sound of a video (the testbed's output is the
     dump); the SE's speaker, which plays the video's sound only with `mac.sestream=on`, as it plays PiPlay's
     stream (item 82's beep hang is not understood yet); colour depths 2, 4 and 8 on a real screen (tested on
     the Linux build only, with made-up colour tables). Not done: the Mac's program (issue #24), a clipping
     region finer than "visible", and a scaler better than nearest pixel (the helper sends the size asked for,
     so it is rarely used).

99. **Aurora68 Play's Library: the music server's artists, albums and covers, and a queue (22 November).** The
   owner put about 120 albums (M4A, "Artist - Album" folders, a cover.jpg in each) behind the music server
   on a NAS and asked for Aurora68 Play to become "more like a Spotify type app": artists, album art, play
   any track, while the radio stays as it was.
   - *The division of work.* The server (`tools/music-server`) does what a 68k should not: it reads tags and
     lengths (ffprobe, per album when it is first listed, kept), converts M4A to MP3, and makes each cover a
     bitmap of the size and depth asked for: Atkinson's dithering for one bit, the System's 'clut' 8 for
     eight (Floyd-Steinberg onto the 6x6x6 cube and the grey ramp). Its answers to the Mac are text a C loop
     splits (`/mac/...`: Mac Roman, Return-ended records, tab-separated fields, pages of 200), not JSON;
     `mac/piplay/libparse.c` reads them and `tools/libparse_test.c` checks it on the host (15 checks, one of
     which found the Mac side reading a cover's row length from the wrong field before it ever ran).
   - *The Mac.* A second HTTP client (`fetch.c`) for lists and covers, one request at a time, every step from
     the event loop, beside the radio's connection; the window, the views, the queue and Now Playing in
     `library.c`. A track is a radio stream with an end (`radio_play_track`): when its connection closes,
     radio.c asks for the next track's address and connects again without stopping the card, so an album
     plays without gaps; where the next track begins is the card's position plus what it holds at that
     moment, and the display moves on when `pos_ms` gets there. A connection lost in a track is made again
     from the second its audio stopped (`/t/ID?start=S`). 512 KB partition (was 256), colour windows where
     Color QuickDraw is so that an 8-bit cover keeps its colours.
   - *Finding the server.* A UDP probe to port 8070. In the testbed Riptide's MacTCP interface refused both
     the limited broadcast and the network's broadcast (error -23033: its UDP streams are not marked for
     broadcast, unlike Apple's MacTCP, which sends them), so the probe also goes to the multicast group
     239.255.68.70, which the server joins; that one went through. (A Riptide change, SO_BROADCAST on
     MacTCP UDP streams, would let the broadcast through too; not made here.) The answer carries the
     server's IPv4 and IPv6 addresses; Play takes the family **Connect By** names and keeps the other: with
     the server reporting an unreachable `fd68::99`, the open failed (-23033) and Play went on to the IPv4
     address by itself. For IPv4 it uses the address the answer came from (the server's own idea of its
     address can be a container's).
   - *IPv6 first or IPv4 first* (the owner's requirement): one preference for the radio and the library,
     in the Library and Radio menus (Connect By), kept in the preferences file (now version 2, which also
     keeps the server, Shuffle and the Library window; a version 1 file is still read). Radio passes it to
     .IPP6's lookup as the order (Riptide alternates the families in a long answer, so the other family comes
     next on a failure); the library's client does the same and tries a name's next address when one does
     not connect.
   - *The owner's IPv6 Live report* (Open URL with `http://[a global IPv6 address]:8423/live` showed as the
     name only the address's first group with its bracket,
     "Stopped", no sound). In the testbed the same URL shape (`http://[fd68::1]:8423/live`) connected to
     the right address and port over IPv6 and the name showed whole, also with the owner's exact address;
     the bracketed name has been handled since 21 November (stations.c and Open URL alike), and the released
     0.12 Play has that code, so the cut name was not reproduced. The connection in the testbed failed only
     because pinet relayed PINET_FORWARD's ports over IPv4 alone (now over IPv6 too), after which the
     library's tracks streamed over IPv6. A failed connection now says, in its alert, the address and port
     tried and the stack's number in words ("could not connect to [2001:db8::20]:8423 (Riptide error -23065:
     this Macintosh has no address of that family to send from)"), which is what the owner's case needs to
     tell a Mac without a global IPv6 address from a server that refused.
   - *Testbed* (solo board, 512x342, Riptide, the server on the host through pinet's new `PINET_UDP` relay
     and `PINET_FORWARD` over IPv6): found by the probe; artists, an artist's albums with covers, an album's
     tracks under its cover; an album played track to track with the display moving on at each boundary,
     the queue ending ("the last track has played"); Find; the Connect By submenu; quit and start again with
     the server, the preference and the window remembered; Live over IPv4. Screenshots in the scratchpad of
     that session. The music server's test checks the `/mac/` interface (75 checks in all).
   - *Not verified:* the real SE and its WiFi; a colour screen (the 8-bit covers' palette indices are
     checked on the server, not seen drawn); Apple's MacTCP (the testbed image has Riptide); System 6; a
     library of the owner's size on the Mac (its pages are 200 rows, the owner's 79 artists one page).

172. **The SE's 2.5 MB: `mac.seram=` read as a whole number (20 November; merged 30 November).** The board layer writes
   the SE's screen into the SE's own RAM at `psmac_se_fb_base()`, the top of that RAM less $5900.
   Its size came from `mac.seram=N`, parsed digit by digit into whole MB with 1 to 4 accepted, so
   `2.5` stopped at the dot and was taken as 2: the rows would have gone to $1FA700, inside the
   SE's 2 MB row, while the BBU scanned $27A700. The comment beside it already named 2.5.
   - *The memory map, checked.* The Guide to the Macintosh Family Hardware (2nd ed., chapter 5,
     Table 5-1) gives the SE's highest RAM address as $0FFFFF, $1FFFFF, $27FFFF and $3FFFFF for 1,
     2, 2.5 and 4 MB, MemTop one above. For 2.5 MB it requires the 1 Mbit SIMMs in row 1 on boards
     with the RAM SIZE resistors (both resistors out) and in row 2 on boards with the jumper (the
     jumper left off), and says the BBU uses the resistors or jumper to pick the row for each
     address range: with RAM contiguous, the 2 MB row is $000000-$1FFFFF and the 256 Kbit pair
     $200000-$27FFFF. For the screen the Guide gives only ScrnBase. Apple's Macintosh Plus
     technical information has the table: main screen $FA700, $1FA700, $27A700, $3FA700, alternate
     $8000 lower, main sound $27FD00 at 2.5 MB, i.e. top - $5900 and top - $300 on every size. The
     SE's BBU replaced the Plus's PALs, so top - $5900 is kept for 2.5 MB: $7A700 into the 512 KB
     row, the same offset as on a 1 MB SE. Which address the BBU's video counter puts out (top of
     real RAM, or $3FA700 aliased into the small row) is not documented there, so that it scans
     $27A700 at 2.5 MB is an inference, not a reading of the hardware. MAME's macse with 2560K
     (`m_ram_size - MAC_MAIN_SCREEN_BUF_OFFSET`) agrees.
   - *The change.* Written on a side branch (numbered item 64 there) that parsed the option as a decimal and
     said "not understood" for anything else. By the time it was merged, `main` had already fixed the same
     thing on its own (`se_ram_kb` in KB; `mac.seram=1`, `2`, `2.5` or `4`, anything else ignored with 4 MB kept;
     the board line gives the size in KB), so main's code was kept and only this record, the table in docs/12
     and the testbed's `MAME_RAM=` came over: `tools/run-fullstack.sh` passes `MAME_RAM=` (e.g. 2560K) on to MAME
     as `-ramsize`.
   - *Not verified*: no boot of the MAME SE with
     2560K and none on hardware; the environment that made the change had no MAME build and none
     of the ROMs or System images. The test is `MACHINE=macse_ps MAME_RAM=2560K
     tools/run-fullstack.sh ... mac.board=se mac.seram=2.5`, the Finder on the SE's screen.

## Mailbox and Mac-side software (later the same day)
- The Pi is a **NuBus card in slot $9**: 1 MiB shared window at 0xF9000000 (0x900000 in 24-bit mode)
  and a 64 KiB declaration ROM at 0xF9FF0000, served from Pi RAM (`emu68/src/psmac/psmb.h`,
  `psmac_mbox.c`; design in docs/07, Mac side in docs/09).
- Verified in the testbed: the IIci ROM's Slot Manager accepts the declaration ROM built by
  `tools/mac/mkdeclrom.py`, the Start Manager loads `.PiDisk` from it at boot, the driver's Open
  reads the window and adds a drive queue entry, and **the PiDisk volume mounts on the System 6
  desktop with its own icon** (`docs/img/system6-pidisk-mounted.png`): the driver reposts a
  disk-inserted event from a VBL task until the File Manager reads the volume (events posted before
  the Finder runs are flushed), the Event Manager mounts it, 16 block reads through the mailbox.
  Bugs found on the way: the drive-queue flag bytes (byte 1 is the disk-in-place byte), `_AddDrive`
  takes drive<<16|refNum in D0, Status/Control must leave A1 (the DCE) intact for IODone, and the
  log macro's local labels collided with the caller's.
- An extension-file loader (`PiDisk.bin`) exists too but System 7.1 did not run it in the testbed
  (cause not found; the declaration ROM path is the one that matters and works).
- `.ENET`-interface Ethernet driver (`mac/enet.s`) and a test application (`mac/pinet.s`) are
  written and assemble; the end-to-end test with `tools/pinet.py` is next.
- `.PiInput` (`mac/piinput.s`): keyboards and mice on the Pi become Mac events through the input
  ring (docs/09); key repeat and a scripted testbed session (`mac.inputtest=`) on the service core.
- Testbed timing: the bridge's idle wait is now 200 us (was 1 ms); with 1 ms steps System 7.1's
  speed probe occasionally measured zero and bombed with a zero divide.
- Alice68 (the user's Pi 4 Amiga kernel, `reference/Alice68`, GPL-2.0-only) carries the hardware
  drivers to port: GENET, WiFi over SDIO, Bluetooth HCI, VL805 xHCI. The port plan (service code on
  core 3, boards carved inside the slot window, firmware from the initramfs container, interrupts
  as a virtual slot-9 interrupt) is recorded in docs/07.

100. **"This is not a Macintosh disk" on the BlueSCSI: Iomega's driver, twice over (22 November).** The
   owner's SE could not use its BlueSCSI disks: the Mac offered to initialize them ("This is not a Macintosh
   disk: Do you want to initialize it?"), with Iomega's Zip disk as the alert's icon.
   - *The icon was the clue:* a driver shows its own icon only for drives it has taken. Two Iomega drivers
     came down from the first test image, which was made from a Zip disk. One is in the partition map
     (Iomega_DiskInfo, Iomega's Zip 4.2 driver patched by `tools/iomega_patch.py` to take any disk,
     Iomega_backup): it drives the Pi's own disk path (`psmac_board_solo.c` answers Iomega's vendor command
     $06 as a Zip drive does) but cannot drive a BlueSCSI. The other is the **Iomega Driver extension**
     (INIT, 1995) in the image's `System Folder:Extensions`: it loads at every startup, scans the SCSI bus
     and takes drives over, so any System with it in place claimed the BlueSCSI's disks whatever their own
     driver was.
   - *The owner's BlueSCSI card was clean:* its three disks all carry Apple_Driver43
     (`tools/mac/swap_driver.py --show`). The extension came from the card image the SE started from.
   - *In the testbed* (`macse_ps`, the SE's 5380 as MAME emulates it, the current kernel), the System 7.1
     volume behind Apple_Driver43 on SCSI ID 0 started to the Finder: the kernel's SCSI path is not at
     fault, and MAME's disk was the startup disk already driven by Apple's driver.
   - *Fixed:* `tools/mac/swap_driver.py` moves an image's volume behind a donor disk's Apple_Driver43 (the
     owner's own disk: Apple's driver is not in the repository); the Iomega Driver extension is moved to
     `Extensions (Disabled)` in the base images, so images made from now on have neither. On an existing
     card image: start with Shift held (Extensions Off), then drag `Iomega Driver` out of the Extensions
     folder. The kernel keeps its answer to command $06 for older images on the Pi's own disk path.

101. **Photoshop never finished starting: the IIci ROM's SANE rounds extended to double (22 November).** On the
   owner's SE, Photoshop showed its splash screen and went no further. The kernel's heartbeat ran at a steady
   72 MIPS with nothing new to translate, the PC moving between Photoshop's code and $40870ACC, and the loop
   counters in D4, D5 and D7 stood still for minutes.
   - *What the loop was:* $40870ACC is in the IIci ROM's PACK 4 (FP68K, the SANE arithmetic package). The
     heartbeat's "code at" bytes decoded to a refinement step, then `_FP68K` FOSUB in extended precision (the
     new value minus the old), then a comparison of the difference with a tolerance. The loop waits for an
     extended-precision result to settle.
   - *Why it never settles:* the IIci's SANE is the version for a 68881/68882. It does its arithmetic with FPU
     instructions on extended operands. Emu68's FPU keeps the 96-bit extended format as a 64-bit double
     (`Load96bit` in `M68k_LINEF.c`): 53 bits of mantissa where SANE promises 64. A loop whose test was written
     for 64 bits can wait for ever on 53. The testbed shows the loss in one line: (1 + 2^-60) - 1 is 0 with the
     IIci's SANE, and 2^-60 on any real Macintosh.
   - *The fix: the SE ROM's SANE.* The SE's own ROM carries the other SANE: PACK 4 (FP68K, 4,544 bytes) and
     PACK 5 (Elems68K, 4,198 bytes) for a 68000 with no FPU. They do extended arithmetic exactly with integer
     instructions. They are Apple's, so nothing of them is in the repository. The kernel reads them from the
     SE's ROM chips over the wire at $400000 on the SE board, or from an SE ROM image named by `mac.serom=PATH`
     in the testbeds and on a Pi alone (`emu68/src/psmac/psmac_sane.c`). It finds them through the ROM's
     resource map, the way `tools/romres.py` does, and checks each package's 'PACK' header and number. The
     mailbox's INFO service hands them out (`PSMB_INFO_SANE`, 13, in `psmb.h`).
   - *On the Mac:* A68 Machine (`mac/pimach.s`) asks for both packages at startup. It copies each into a locked
     system-heap handle and stores the handle in AppPacks ($0AC8 for PACK 4, $0ACC for PACK 5), where the ROM's
     package dispatcher ($40826206 for `_Pack4`) looks. That alone was not enough: in the testbed the `_FP68K`
     and `_Elems68K` traps pointed straight into the ROM's packages, not through the dispatcher. So A68 Machine
     also moves any trap that points into the old package (within 16 KB of it) to the new one, and leaves a
     trap alone if something else has patched it. `mac.sane=rom` leaves the IIci ROM's SANE in place.
   - *Tested in the solo testbed* (System 7.1, 64 MB, `mac.serom=` the SE ROM image). A68 Machine measures
     SANE before and after and logs it:
     ```
     [MAC] A68 Machine: SANE, the IIci ROM's: (1 + 2^-60) - 1 = 0 (64-bit), square root of 2 settled in 6 steps, 349905 additions a second
     [PSMAC] SANE: from .../MacSE_B2E362A8.rom (checksum b2e362a8): PACK 4 (FP68K) 4544 bytes, PACK 5 (Elems68K) 4198 bytes, for A68 Machine to install
     [MAC] A68 Machine: SANE PACK 4 from the SE ROM installed: 4544 bytes at 0007D7E0 (the ROM's was at 40870AC0), trap at 0007D7E0
     [MAC] A68 Machine: SANE PACK 5 from the SE ROM installed: 4198 bytes at 00080968 (the ROM's was at 40871BE0), trap at 00080968
     [MAC] A68 Machine: SANE, the SE ROM's: (1 + 2^-60) - 1 = 2^-60 (exact), square root of 2 settled in 6 steps, 11709 additions a second
     [BOOT] t=47.505s Mac: the Finder is running (CurApName)
     ```
     The Newton iteration for the square root of 2 (x = (x + 2/x) / 2 until FOCMP finds no change) settled in
     6 steps both times. That is why the trouble is rare: most loops settle at 53 bits too, and only one whose
     test needs the last bits waits for ever. With `mac.sane=rom` the kernel logs "SANE: the IIci ROM's
     (mac.sane=rom)", A68 Machine "the IIci ROM's kept (Pi status -7)", and the Finder came up at 54.9 s.
   - *FP-heavy programs still work.* Through the remote control (`mac.remotefile=`), with the SE ROM's SANE
     installed: Excel 2.2 computed =SQRT(2), =SQRT(2)*SQRT(2)-2 (4.4409E-16, the double answer Excel keeps),
     =(1+2^-50)-1 (8.8818E-16), =EXP(1), =SIN(1), =100/7 and =LN(10) correctly, and Speedometer 3.23's Benchmark
     Mix ran to "The tests are done!" with no crash in the log.
   - *The price is speed.* Software SANE does the arithmetic in integer instructions, and in the testbed it
     is 20 to 60 times slower per addition than the FPU version: 11,709 and 26,685 additions a second against
     349,905 to 742,350 in four runs (QEMU's timing varies from run to run). Speedometer 3.23's Benchmark Mix,
     whose floating-point tests call SANE, shows the same in programs (ratings against a Mac Classic):

     | Test | IIci ROM's SANE (`mac.sane=rom`) | SE ROM's SANE |
     |---|---|---|
     | KWhetstones | 1,666.7 a second (228.3) | 61.9 a second (8.5) |
     | Fast Fourier | 0.950 s (206.0) | 25.650 s (7.6) |
     | F.P. Matrix | 0.650 s (166.3) | 14.333 s (7.5) |
     | Dhrystones, Towers, Sieve ... | integer, not affected | integer, not affected |

     Exact SANE leaves a SANE-bound program at about eight times a Classic; the FPU version runs it about 200
     times a Classic but rounds every extended result to a double. The trade is the owner's to choose:
     `mac.sane=rom` brings the fast version back. Speedometer's own FPU tests use FPU instructions directly and
     are not affected either way.
   - *The limit:* this fixes programs that call SANE (`_FP68K`, `_Elems68K`). Programs compiled for the FPU
     (code built for a 68881 with THINK C or MPW, or a program's "FPU version") execute FPU instructions
     directly. They still get 64-bit doubles from Emu68's FPU, because extended precision would need a change in
     the JIT's FPU itself.
   - *Not checked yet, needs the owner's SE:* the wire read of the real SE ROM (about 9 KB in some 5,000 bus
     reads at the Mac's first request), and Photoshop itself, which is not on the test image.
   - *On the owner's SE (22 November 2026, evening):* the kernel read both packages from the SE's own ROM
     chips over the wire ("from the SE's own ROM (checksum b2e362a8): PACK 4 (FP68K) 4544 bytes, PACK 5
     (Elems68K) 4198 bytes"), A68 Machine installed them, and its test changed from "(1 + 2^-60) - 1 = 0
     (64-bit), 895293 additions a second" to "= 2^-60 (exact), 159717 additions a second" (5.6 times
     slower on the hardware, not the testbed's 25). **Photoshop, which had sat under the stopwatch for
     minutes, opened.**

102. **Aurora68 Play on a modern Mac: other players, stations, new albums, seeking, an icon (22 November).** The
     owner's list, after a day with the macOS Aurora68 Play: "Photorealistic Icon for MacOS (modern); Needs to
     detect when new albums are added without restart; Pressing Live shows nothing... should there not be a list
     of stations; Perhaps other devices running Aurora Player need to broadcast they are online for redirection;
     I can't jump to a position in the song on the MacOS version (works on classic Mac)". (Their last item, FLAC
     and the like on the classic Play, is the classic Play's own work, against the same server interface.)
   - *Players as devices (the music server).* Every Aurora68 Play now announces itself every 20 seconds
     (`POST /api/devices/announce`; the classic Play `GET /mac/announce`), posts what it plays, and fetches
     commands by a long poll: the server holds `GET /api/devices/ID/commands?wait=20` until a command comes or
     20 seconds pass, so no player needs an open port (a Mac with its firewall on, MacTCP on the SE). A player
     not heard from for 60 seconds is offline. `GET /api/devices` lists them, the Live channel first as the
     device `live`; `POST /api/devices/ID/command` sends one "play this": the server turns `s:`, `f:`, `t:` or
     `r:N` into the tracks themselves (path for `/file/`, id for `/t/`, title, artist, album, length) or a radio
     station's address, so a player plays what it gets without asking again. The classic Play has the same in
     text (`/mac/state`, `/mac/devices`, `/mac/commands`). The interface is `tools/music-server/README.md`,
     "Devices"; both Plays were written against one shared design, so neither waits on the other.
   - *Stations.* `GET /api/radio` (and `/mac/radio`) hands every player the classic Play's built-in radio list
     (`mac/piplay/stations.c`), checked by the test against the C source so the two cannot drift apart, plus a
     stations file of the owner's own in the music folder. The macOS Play's Live page (now "Live and Radio")
     starts with stations: everything shuffled (on This Mac the server's own `/radio/?shuffle=1` stream), each
     artist shuffled, and the radio stations grouped as the classic Play's Radio menu, each playable on This
     Mac, on Live (the library only: Live plays no radio) or on another player.
   - *New albums.* The library scan already ran again when a request came 30 seconds after the last; nothing
     told the app. The scan now keeps a signature of the folders and files, and a scan that finds a change adds
     one to the library's generation (`/api/info`, the announce answer, `/mac/info`'s sixth field). The app
     watches it and fetches the catalogue again when it changes; the navigation keeps artists and albums by
     value and the views look them up again by id, so an open artist shows its new album where it is. A scan
     that finds nothing new no longer logs the library summary every 30 seconds.
   - *Seeking.* The position bar was a SwiftUI `Slider` that seeked in `onEditingChanged(false)`. On macOS a
     click on a slider's bar moves its value without that call coming, so the click left the knob "held" at the
     place clicked (the app showed the new time) and never seeked; only a drag that ended on the knob did. The bar
     is now a scrubber of the app's own (a `DragGesture` with no minimum distance: a click is a drag of length
     zero, and both end in a seek). The seek itself is exact (zero tolerance: AVFoundation otherwise picks a
     convenient point, seconds away in a long MP3), waits for an item that is not ready yet instead of being
     lost, and holds the clock until it finishes. The server now names `/file/`'s Content-Type itself for `.m4a`,
     `.flac` and the rest: a NAS's slim Linux image may have no `/etc/mime.types`, and AVFoundation decides by
     it whether it can play a file. The Range answers were already what AVFoundation asks for (206 with
     Content-Range for `bytes=0-1`, HEAD, Accept-Ranges).
   - *The icon.* `macos/Aurora68Play/make-icon.py` paints it with numpy and Pillow, nothing taken from anyone
     else's artwork: Apple's icon grid (an 824-pixel superellipse on 1024, a soft shadow), the aurora (curtains
     bright at their wavy lower edge, green turning violet above, with rays), stars, dark hills, and a black
     vinyl record in front (3.2-pixel grooves, four gaps between songs, the two glossy wedges tinted by the
     aurora, a specular, a rim, a soft shadow, an aurora-green label). Every size is made from the 1024-pixel
     picture; the record and its label still read at 16 pixels. The macOS workflow installs numpy and Pillow in a
     virtual environment and keeps a preview (artifact Aurora68-Play-icon).
   - *Tested:* the server test (now 127 checks, all passing) adds the devices on a server of its own with a
     one-second rescan and a three-second time to go offline (`MUSIC_RESCAN`, `MUSIC_DEVICE_TTL`): announce,
     state and the list in JSON and in text, commands fetched at once and during a wait, radio by index, `live`,
     refusals, offline and back; the radio list against stations.c; the generation with a new album. The macOS
     app's core tests add the devices' JSON, commands as player actions, the radio groups, the kept id, the
     generation watch, and the scrubber's arithmetic; GitHub's macOS runner builds and tests it.
   - *Not verified here (no Mac with a screen, no SE on this network):* the app on a real Mac (a click on the
     position bar; Play on another Mac and on the SE; a radio station on This Mac; a new album appearing; the
     icon in the Dock and Finder), and the classic Play's side of the devices.

103. **`mac.fpu=none`: a Mac with no FPU, as the SE is (22 November, issue #28).** Emu68 executes FPU
   instructions, and keeps the 68881's 96-bit extended format as a 64-bit double. Item 101 replaced the IIci
   ROM's FPU SANE with the SE ROM's software SANE, but a program built for the FPU (a 68881 build from THINK C
   or MPW, an application's "FPU version") still finds an FPU and runs its own FPU code at double precision.
   A real SE has no FPU: such programs take their software paths there. `mac.fpu=none` gives the Mac the same.
   - *The JIT already had it.* Upstream Emu68 has a `disable-fpu` property (`globals.fpu_disable`, read from
     the device tree in `aarch64/start.c`). With it, `EMIT_lineF` (`M68k_LINEF.c`) sends every coprocessor-1
     instruction (`(opcode & 0x0e00) == 0x0200`, FSAVE and FRESTORE included) to the line-F exception, vector
     11, as a 68000 or a 68LC040 would. The other F-line forms are not affected: the MMU shim's PMOVE/PFLUSH
     forms are coprocessor 0, MOVE16 and the cache instructions coprocessor 3 and 2. The new option only sets
     that flag (`psmac_read_options` in `psmac_bus.c`; `mac.fpu=on` sets it back).
   - *The first run did not reach the Finder.* With the flag set, the kernel's heartbeat showed HWCfgFlags
     ($0B22) still at $FC00, its bit 12 (hwCbFPU) set. System 7.1 then executed an FPU instruction at $0001C128
     during startup, and the Mac did not reach the Finder in 190 seconds. The IIci ROM's power-on FPU test
     ($408456FC, `fmove.l d0,fp0` at $40845704) trapped as expected, but that test only decides pass or fail.
   - *Where HWCfgFlags comes from.* The IIci ROM does not probe for the FPU to set HWCfgFlags. At $40800612 it
     loads UnivInfoPtr ($0DD8) and copies two words from the ProductInfo record it points to:
     `move.w 16(a0),$B22`. `mac.peek=dd8,4` showed UnivInfoPtr at $408036C0, so the flags come from ROM offset
     $36D0, where the word is $DC00 (bit 13 is set later during startup, hence $FC00 at run time). Gestalt's `'fpu '`
     function ($40816600) tests bit 12 first (`btst #4,$B22`) and answers 0 when it is clear; only when it is
     set does it run FSAVE and read the frame's first word ($1F18/$3F18 a 68881, $1F38/$3F38 a 68882).
   - *The fix: clear hwCbFPU in the ROM's record.* `psmac_fpu_rom_fixup` (`psmac_board_se.c`) runs at ROM load
     beside the SE's chime and SCSI fixups. With `mac.fpu=none` it checks the record's first 18 bytes against
     the IIci's, changes $DC00 to $CC00, and subtracts $1000 from the checksum word at offset 0 so that the
     ROM's start-up checksum test still passes. If the bytes do not match, it changes nothing and logs a
     warning. Only this one record is changed: the ROM's other ProductInfo records are for other models.
   - *Expected traps are not crashes.* The crash recorder treated vector 11 as a crash. With `mac.fpu=none`,
     `M68k_ExceptionEntry.c` now counts a coprocessor-1 opcode at the faulting PC instead of recording it, and
     the heartbeat reports the count and the last PC ("FPU (none): N FPU instructions took the line-F
     exception so far"). Other line-F opcodes are still recorded.
   - *SANE.* The IIci ROM's SANE is FPU code. With no FPU, `psmac_sane.c` ignores `mac.sane=rom` and says so,
     and warns if no SE ROM is at hand: then the first SANE call ends in system error 90 ("no FPU"). The second
     run showed one more problem: A68 Machine measures the IIci ROM's SANE before it installs the SE ROM's
     (item 101), and that first FOADD at $40870AD4 (`fmove.l fpsr,d5` in PACK 4) ended in system error 90.
     `mac/pimach.s` now skips that measurement when hwCbFPU is clear. It also logs Gestalt's answer:
     "A68 Machine: Gestalt fpu N".
   - *Tested.* Solo testbed, System 7.1, 64 MB, `mac.serom=` the SE ROM image, `mac.fpu=none`, two runs:
     ```
     [PSMAC] FPU: none (mac.fpu=none): FPU instructions take the line-F exception, as on a 68000 Mac; Gestalt reports no FPU
     [PSMAC] FPU: the ROM's ProductInfo HWCfgFlags $DC00 -> $CC00 (hwCbFPU clear: no FPU for Gestalt; checksum word now 36ac8157)
     [PSMAC]   the Mac's HWCfgFlags $ec00: no FPU found at start-up (mac.fpu=none)
     [PSMAC]   FPU (none): 1 FPU instructions took the line-F exception so far, the last at PC 40845704
     [MAC] A68 Machine: Gestalt fpu 0
     [MAC] A68 Machine: SANE, the SE ROM's: (1 + 2^-60) - 1 = 2^-60 (exact), square root of 2 settled in 6 steps, 25554 additions a second
     [BOOT] t=48.821s Mac: the Finder is running (CurApName)
     ```
     The only FPU instruction executed during startup was the ROM's own power-on test. There were no crash
     records. On the MAME SE board (`macse_ps`, 16 MB, the same disk as a CHD, no `mac.serom=`), the kernel read
     PACK 4 and 5 from the SE's own ROM over the wire. SANE gave 2^-60, again with one trap, and the Finder was
     running at 529 s (the SE board runs at the real machine's bus speed). With the FPU left on (no
     `mac.fpu=`), nothing changed: "FPU: present", HWCfgFlags $FC00, "Gestalt fpu 2", the IIci ROM's SANE 0
     (64-bit) and then the SE ROM's 2^-60, the Finder at 56 to 59 s, no crash records.
   - *Not yet tried:* Speedometer's FPU line and an FPU-only program (which should say it needs an FPU) with
     `mac.fpu=none`, and the owner's SE. The default stays `on` until issue #27's exact FPU decides the SE
     board's default.

104. **The exact FPU: `mac.fpu=exact`, a 68882 in extended precision, now the default (22 November, issue
   #27).** Item 101 found the IIci ROM's SANE rounding extended results to double, because Emu68 keeps the
   68881's 80-bit registers as 64-bit doubles; item 103 offered no FPU at all. This item gives the Mac an FPU
   that computes as the real one does. The design is docs/17: Berkeley SoftFloat 3e (vendored, BSD-3, with
   a 68881 specialization) does the arithmetic in C, the 68881's rules (FPCR precisions and rounding, FPSR
   flags, exceptions, FSAVE frames, packed decimal) sit on top in `psmac/psmac_fpu.c`, and the JIT
   (`EMIT_FPU_exact` in `M68k_LINEF.c`) translates every coprocessor-1 instruction into a call to it.
   - *Who moves the PC.* The first version advanced the 68k's PC in the JIT after the call
     (`EMIT_AdvancePC`), as Emu68's own FPU code does. But the call's exception path leaves the block through a
     local exit, and the JIT's pending PC offset is flushed into the exit it meets first: there it was the
     exception path's, and the normal path lost it. Now the C side sets x18 itself, to the next instruction
     (its length is `psmac_fpu_length`'s, the same function the translator uses), a branch's target, or the
     PC an exception stacks, and the JIT emits no advance after the call. `tools/fpu_test.c` checks the PC
     the C side leaves after every instruction that goes on in the block.
   - *Vectors.* The C side returned vector numbers; `M68K_Exception` takes the vector's offset (vector times 4,
     `VECTOR_LINE_F` is $02C). It returns offsets now, (format << 12) | offset.
   - *SANE.* On the exact FPU the IIci ROM's SANE gives the exact answer, so `psmac_sane.c` keeps it by
     default and logs "SANE: the IIci ROM's, on the exact FPU"; `mac.sane=se` still installs the SE ROM's
     packages. With `mac.fpu=double` the SE ROM's SANE is installed as before; with `mac.fpu=none` it always is.
   - *Merging item 103.* `mac.fpu=` now takes `exact` (the default; `on` means the same), `double` and `none`.
     The banner "FPU: present (... 64-bit doubles)" from item 103 was no longer true and is gone:
     `psmac_bus.c` announces `none`, `psmac_fpu_init` announces `exact` or `double`. The crash recorder no
     longer records the FPU's exceptions (vectors 48 to 54): they are taken only when a program has enabled
     them in the FPCR with a handler of its own (the test INIT's OPERR check was the first crash record).
   - *The test INIT on a Mac without an FPU.* "Aurora68 FPU Test" loads before A68 Machine, and with
     `mac.fpu=none` its first FPU instruction ended in system error 90 at startup. It now tests HWCfgFlags'
     hwCbFPU (`btst #4,$B22`, as Gestalt does) and logs "no FPU" instead.
   - *Tested.* Host: `tools/fpu_test.sh`, 20,273 checks, 0 failed (docs/17 "Testing" has the parts). Solo
     testbed, System 7.1, 64 MB, `mac.serom=` the SE ROM image, the merged kernel:
     ```
     (no mac.fpu)  [PSMAC] FPU: exact, a 68882 in extended precision (mac.fpu=exact)
                   [MAC] FPU test: 24 passed, 0 failed
                   [MAC] A68 Machine: SANE, the IIci ROM's: (1 + 2^-60) - 1 = 2^-60 (exact), ... 247902 additions a sec
                   [PSMAC] SANE: the IIci ROM's, on the exact FPU (mac.sane=se for the SE ROM's)
                   [BOOT] t=42.621s Mac: the Finder is running (CurApName)          no crash records
     mac.fpu=none  [MAC] FPU test: no FPU (HWCfgFlags hwCbFPU clear), nothing tested
                   [MAC] A68 Machine: SANE, the SE ROM's: (1 + 2^-60) - 1 = 2^-60 (exact), ... 22323 additions a second
                   [BOOT] t=44.048s Mac: the Finder is running (CurApName)          no crash records
     mac.fpu=double (the speed-only INIT) the IIci ROM's SANE 0 (64-bit), then the SE ROM's 2^-60,
                   the Finder at 43 s, no crash records
     ```
     `mac.fpu=exact mac.sane=se` installed the SE ROM's packages (2^-60) and reached the Finder. Speedometer
     3.23 (before the merge, the same FPU code) reported an MC68882 and ran its FPU Benchmarks to the end:
     3529 KWhetstones, matrix multiply 0.650 s, FFT 0.283 s, average 8.48 against a Mac II. Speeds against
     `double` are in docs/17: in QEMU the exact FPU is about 20 to 70 times slower per instruction, and the
     IIci ROM's SANE on it still several times faster than the SE ROM's software SANE.
   - *Not yet tried:* the MAME SE board and the owner's SE (a real Pi's speed for the exact FPU); Photoshop
     and other FPU builds of programs on the exact FPU; the full test INIT with `mac.fpu=double`, which ends in
     an F-line crash at $81000040 (Emu68's own FPU, not changed here: the speed-only INIT exists for that).
105. **The classic Aurora68 Play 1.3: FLAC, Ogg Vorbis and Apple Lossless, seeking, new albums, a device (22 November).**
     The owner's last item of item 102's list: "Legacy version needs to support FLAC etc not just MP3", with the
     classic Play's share of the rest (new albums without a restart, players that know of each other).
   - *Decoding on the card.* The stream channel's block is version 2 (`psmb.h`): formats 3 to 5 (FLAC, Ogg Vorbis,
     ALAC) and `start_ms`, the file's time at the first byte the Mac sends. Core 1 decodes them beside minimp3, behind
     one interface free of kernel calls (`psmac_codec.h`): dr_flac 0.13.4 and stb_vorbis 1.25, both vendored
     unmodified (public domain or MIT-0/MIT; licences and READMEs under `third_party/`), and Apple Lossless by a
     decoder written here (`psmac_alac.c`). The plan was Apple's own decoder; it is Apache-2.0, which the FSF holds
     incompatible with GPL version 2, and the kernel also holds the GPL-2.0-only Alice68 modules, so it could not be
     passed on in one binary. dr_flac pulls its bytes through a callback that cannot wait, so a frame is decoded only
     when the Pi's buffer holds more than a frame can take; stb_vorbis is fed through its pushdata interface from a
     window that grows until the three headers fit (a cover picture in the comments can be large) and allocates from
     one buffer, so no malloc and no alloca on core 1's stack; its setup's sin, cos, exp, log, pow and floor are the
     kernel's musl ones. AAC is refused: the free decoders are GPL/LGPL and large, and the music server converts.
   - *The Mac's half* (`mac/piplay/media.c`, portable C like libparse.c): a file is known by its contents, so files
     arriving from modern machines as `????` play; it sends FLAC's STREAMINFO alone and then the frames, Ogg's first
     pages up to the first audio page, and for .m4a the decoder's 24-byte configuration and each packet with its length,
     taken from the MP4 sample tables (often at the file's end) with the File Manager. Tags from Vorbis comments and the
     MP4 `ilst`, UTF-8 into Mac Roman. Seeking by a click on the progress line: FLAC's SEEKTABLE or a guess in proportion,
     the next Ogg page, the ALAC packet, MP3 and PCM in proportion; the card finds the real place itself (a FLAC frame's
     number, an Ogg page's granule position) and counts on from there.
   - *Library and devices* (`mac/piplay/devices.c`, portable C). Announce every 20 seconds (`/mac/announce`, an id kept in
     the preferences, now version 3), state on a change, commands by a 15-second long poll (MacTCP's receive gives up at
     20), all on the Library's one connection: the long poll gives way to the user's lists before any byte of its answer
     has come. Commands are carried out by library.c and the player (play, add, next, pause, resume, skip, previous,
     seek, volume, stop, radio); `X-Aurora: 1` on every request. The generation from the announce answer and `/mac/info`
     refreshes the list in view and keeps its selected row. Not done: a "Play On" submenu (the server names music by
     folder paths, which the classic Play's track ids do not give).
   - *Tested on the host:* `make -C mac check` adds tools/codec_test.sh (ffmpeg-made tones and noise: FLAC 16 and 24 bit,
     mono and stereo, a fast-encoded one, ALAC 16 and 24 bit and mono, Ogg Vorbis stereo and mono, decoded by media.c
     and the card's decoders in random-sized pieces): FLAC and ALAC identical to ffmpeg's decoding sample for sample,
     Vorbis within one LSB, the same after a seek to a third with the card's position right; tags (an e acute in UTF-8);
     AAC and Opus refused. tools/devices_test.c: 33 checks of the URLs, the answers and the state machine, and, given
     a server, the same code against it (announce, state, three commands with tracks, volume and a station, all
     received from the server of branch play-devices). Under ASan and UBSan: clean but for a signed shift in
     stb_vorbis's own CRC code, left as it is.
   - *Tested in the testbed* (solo board, System 7.1 with Riptide, the music server on the host through pinet): FLAC,
     Ogg (of type `????`, through File > Open), 24-bit ALAC and MP3 played to the end with no underrun, 6 to 37 per
     mille of core 1 under QEMU; a seek to 0:20 of a 40 s FLAC, the card starting at 20.062 s; the server listing the
     Play as a classic device and following its state; play `f:` (three tracks without a gap), pause, resume, skip,
     seek 12 s, volume 50 and stop from the server; a new album copied in, listed at the next announce with the
     selection kept (docs/09, "FLAC, Ogg Vorbis and Apple Lossless...", and `docs/img/system71-play13-*.png`). Two
     things on the way: pinet's ring files left from an aborted run made the second run's network silent (pinet
     started reading at the old offset); remove `BASE.rx`/`BASE.tx` before a new run. And the remote control's
     semihosting files must exist before the boot (the kernel opens them once).
   - *Not verified:* the owner's SE (core 1's load on a real Pi 3, a BlueSCSI disk's speed for lossless files at
     some 100 KB/s), files from the owner's own library (24-bit FLAC at 96 kHz, iTunes ALAC with the sample tables at
     the end, long Vorbis comments), and commands sent from the macOS Play or the panel to a real SE.

106. **Aurora68 Recovery: the Pi's SD card over the network when the Mac will not start (22 November).** In the SE,
     the Plus and the 512K the Pi sits in the 68000 socket under the logic board, and its microSD card cannot be
     reached without opening the case. A kernel8.img that does not start the Mac, a typing mistake in cmdline.txt or
     a disk image the Mac cannot boot from meant exactly that. The owner approved a design in which the kernel is its
     own way back: a start in which the 68k is never released, no Mac code runs, and the Pi serves its card over the
     network, says on the Mac's own screen and on HDMI where to find it, and takes a keyboard for what it needs to get
     onto a network. The same evening the owner added the WiFi settings and the common options as forms, a way in
     when the WiFi settings are wrong or absent, and a keyboard menu on the recovery screen.
   - *Getting in* (`emu68/src/psmac/psmac_recovery.c`, core 0 before the 68k would start; docs/guide.md "Recovery"):
     the boot counter (`boot.txt` in the card's root: starts in a row that did not reach the Finder, incremented
     before the 68k starts, back to 00 when CurApName says Finder; at `mac.bootcount=` (3) the next start is a
     recovery start); the programmer's interrupt switch held as the 68k would be released (the raw level's bit 2 on
     the wire, held 50 ms: SE, Plus, 512K); Esc held for a second on a USB keyboard in the kernel's first twenty
     seconds (the keyboard is not up before the 68k starts, so the kernel writes `recovery.txt` and restarts the Pi);
     `recovery.txt` in the root (taken away on entry; its line is shown as the reason), which the remote control's
     `POST /restart?how=recovery` (`aurora68.py restart recovery`) and the recovery page's own "restart into
     recovery" write; and `mac.recovery=1` in cmdline.txt, which "restart normally" takes out again. The counter is
     made once with one cluster and a text of fixed length, so later starts write one data sector and never a
     directory sector or the FAT: a power cut during that write can spoil the number (read as 0) and nothing else. A
     start the Pi was switched off in before the Finder counts as a failed one: there is no telling it from a start
     that hung and was switched off, and three in a row cost one press of "restart normally". A restart from the
     Finder never counts, since the counter counts the Pi's starts and the Finder was reached before it.
     `mac.bootcount=off` for a Mac that starts something other than the Finder.
   - *In recovery* the 68k is never released (core 0 waits for good); the card's disk images are not loaded, nothing
     of the Mac's is written, and `aurora68.log` stays as the last start left it, for the page to show. The network is
     `psmac_ip.c`'s, started by the recovery whether or not `remote=on` (the remote itself stays off: there is no Mac
     to drive): the wired port or a USB Ethernet adapter by DHCP, and when no DHCP server answers within about
     twelve seconds an address from 169.254/16 made from the MAC address (DHCP goes on asking every 15 s), so a laptop
     on a direct cable finds `http://aurora68.local/` by mDNS; on the WiFi (`wifi.ssid/psk/country`) an IPv4 address
     of its own with the radio's MAC address, nothing being shared with a Mac. The screen (HDMI through the VideoCore
     buffer, the console kept off it; on the SE, Plus and 512K boards the compact Mac's 512 by 342 one-bit screen
     through `psmac_se_mark`, the same row sender the Mac's own picture uses): "Aurora68 Recovery", the reason, the
     address and the `.local` name, a four-digit PIN in large digits, the wired and WiFi states, the card, the upload
     in progress or the last action, the rollback note, and the keyboard menu.
   - *Security.* Every request but the page needs the PIN (`X-Aurora-Pin`; a new one from the BCM2835's random
     generator at every recovery start); after ten wrong ones a new PIN and a minute of 429s, the screen showing
     "----" meanwhile. Requests from outside the local network are refused by the remote control's own rule
     (`psmac_remote_private_source`). The PIN is drawn on the screens only; the log says "PIN shown on screen", and
     `mac.recoverypin=` (the testbed's fixed PIN: scripts cannot read a screen) is hidden in the log like a password.
     The WiFi password and the remote's token never leave the card: cmdline.txt and cmdline.bak are served with them
     as `***`, the forms show "set" or "not set", and a line saved with `***` keeps the stored value.
   - *The card's root as a file manager sees it* (`psmac_card.c`, its last part). Until now the kernel only rewrote
     files of its own in place. Recovery lists, reads, writes (any size: a cluster at a time, CMD25 multi-sector
     writes with a fall-back to single sectors on the first failure), renames and deletes, with long names read and
     written, and is written so that a power cut at any moment leaves a card the firmware boots: a new file's entry is
     written empty first, then its data and its chain (each cluster marked the end before the one in front is joined
     to it), and only then its first cluster and size; a file's content is replaced by changing its own short
     entry's first cluster and size, one sector write, so `kernel8.img` is never absent for an instant. Where the two
     entries of a swap lie in different sectors there is a moment when both start with the same cluster; the next
     recovery start finds such a temporary name (`kernel8.new`, `aurora68.up`, `aurora68.tmp`, `kernel8.old` sharing
     kernel8.img's chain) and removes its entry without freeing the clusters, and no delete ever frees a chain another
     name starts with. An unfinished upload's temporary is deleted. The cost of the window is at worst a chain of lost
     clusters, never a broken file.
   - *Kernels.* An uploaded `kernel8.img` goes to `kernel8.new`, is read back from the card and checked: gzip header,
     deflate stream, CRC32 and length by libdeflate (already in the kernel), nothing after the stream, then the ARM64
     image header's `ARM\x64` at offset 56 and the texts `[BOOT] Build ID` (every Emu68) and `[PSMAC]` (every Aurora68).
     Only then: the old `kernel8.old` deleted, `kernel8.new` renamed `kernel8.old` in place (one write), and
     `kernel8.img` and `kernel8.old` swapped (one or two writes). Rollback is the same swap, after checking
     `kernel8.old` the same way (`force=1` skips the check); when the counter brought recovery and `kernel8.old`
     exists, the page puts "Roll back the kernel" first. Every other upload is read back and compared by CRC32, and
     the client compares the CRC32 the kernel answers with its own.
   - *The page* (`GET /`, 11 KB of HTML and JavaScript, for a phone as much as a laptop) and the API under `/r/`:
     state, files (get, rename, delete, upload with progress), WiFi (a scan of the visible networks, a test join that
     reports success and the address got, and only then a save of `wifi.ssid/psk/country`; a failed test joins the
     old settings again; `XX` refused, the placeholder the kernel ignores), the common options as a form with a line
     from README's table each (the resulting line shown before it is saved), cmdline.txt and config.txt as text (one
     line for cmdline.txt; `.bak` kept for both), the last start's `aurora68.log` and this start's log, and the
     restarts. Options are edited as words (`psmac_cmdline.c`, plain C99 tested on the host by
     `tools/cmdline_test.sh`, 29 checks, run by `make -C mac check`): only the word asked about changes, every other
     byte of the line stays (spacing, order, options nobody here knows), a quoted value stays one word, a value with
     a space is quoted, duplicates after the first go. `aurora68.py recovery --pin N ls|put|get|rm|mv|cmdline|config|
     opt|wifi|log|rollback|reboot|state` is the command line for the same API.
   - *The keyboard menu.* A USB keyboard on the Pi (and the Plus's and 512K's own keyboards, which this kernel reads
     itself and whose ADB codes are mapped to the menu) opens a menu on the recovery screen with Return: a scan list
     to choose a network from, the password (stars on the screen), the country, `mac.fpu`, `mac.boot` and
     `mac.console`, Save (only what changed, with cmdline.bak), restart normally, restart into recovery. The SE's own
     ADB keyboard is read by the Mac's ROM, which does not run in recovery: on the SE it takes a USB keyboard.
   - *Tested* (QEMU solo board unless said; a 128 MB FAT32 card image with an MBR and 1 KB clusters, `CARD=` with
     `mac.cardearly=1`; pinet on the wired port and a second pinet behind `mac.wifisim=`):
     `mac.recovery=1`: the page, 401 without the PIN, ten wrong PINs giving a new PIN and a minute of 429s with
     "----" on the screen. A 6,000,000-byte random file uploaded in 25 s (about 235 KB/s under QEMU; CMD25 never failed)
     and downloaded in 12 s, SHA-256 the same; renamed to a long name with spaces, deleted; deleting kernel8.img refused.
     Kernels: a gzip with one byte changed refused (CRC/deflate), 2 MB of random bytes refused (no `ARM\x64`), the
     kernel with its `[PSMAC]` texts changed refused, the good one installed in 6.9 s with the previous one as
     kernel8.old (MD5s compared), rolled back and forward. cmdline.txt: two lines refused, one line written with the
     line before in cmdline.bak, the password shown and downloaded as `***` and kept on a save; options previewed,
     `mac.board=amiga` refused, saved with the unknown words kept. recovery.txt put on the card by hand: "asked for:
     put there by hand", the file gone afterwards; "restart into recovery" from the page: the next start "asked for
     from the recovery page". The counter: three starts from a blank disk image (the floppy with the question mark)
     wrote 01, 02, 03; the fourth was recovery, "the last 3 starts did not reach the Finder", with the rollback offered;
     "restart normally" from it, System 7.1's Finder at t=43.7 s, boot.txt 00 (the first try showed the Finder hook
     compared with the number read, not the number written, and left 01: fixed). Esc held 1.5 s on QEMU's USB keyboard
     after the USB start: recovery.txt, a watchdog restart, then recovery "Esc held on a USB keyboard during the start".
     The WiFi: a scan of the simulated radio's four networks on the page and in the menu, a test with a wrong password
     failing ("the password was not accepted") and the old settings joined again, the right one joining, a save with
     XX refused and with GB written; recovery on the WiFi alone (no wired port): DHCP from the WiFi's pinet, the page
     in headless Chrome at phone width through it. The keyboard menu on QEMU's USB keyboard: the scan list, "Free
     Hotspot" chosen, an empty password (an open network), DE, `mac.fpu` double, Save: `wifi.ssid="Free Hotspot"`,
     `wifi.psk` taken out, `wifi.country=DE`, `mac.fpu=double`, the rest of the line as it was. The link-local address
     was seen once by accident: after a watchdog restart pinet stopped answering DHCP (its ring files and a reset kernel
     disagree, a testbed matter), and the kernel took 169.254.19.143 after twelve seconds; it was not reached over HTTP.
     MAME's SE (`macse_ps`, `mac.board=se`, `mac.switchsim=1`, MAME having no programmer's switch to press): recovery
     "the programmer's interrupt switch was held at power-on", the page on the SE's own screen (MAME's snapshot) and the
     state over HTTP saying `switch`, the counter put back to 00. After all of it `fsck.fat -n` found the card clean.
   - *Not done:* the access point. With no WiFi settings or wrong ones, recovery was to start a network
     "Aurora68-Recovery" of its own. Alice68's WiFi code drives the FullMAC firmware as a station only (`WLC_SET_INFRA
     1`, `WLC_SET_AP 0` in `alice_net.c`); the firmware of the 43430 and 43455 does run an access point (Linux's brcmfmac
     uses it: `WLC_SET_AP 1`, the `bss` iovar, WPA2-PSK with the firmware as authenticator), but it needs a second
     bring-up path in that code, a DHCP server in `psmac_ip.c` and frames for several stations, and the testbed's
     simulated radio has no access point at all, so nothing of it could be tried here. The wired port, USB Ethernet with
     its link-local fall-back and the keyboard menu cover the same need meanwhile; the access point is left for a
     change of its own, to be tried on a real Pi. Nor was a Mac-side "restart into recovery" program written (the
     remote and the page do it). (The access point came on 23 November, reached with the interrupt button: item 118.)
   - *Not verified:* real hardware: the real interrupt switch, a real SD card's CMD25 writes and their speed, real
     WiFi joins and scans, a USB Ethernet adapter's link-local case, the Plus's and 512K's keyboards in the menu (the
     testbed has no M0110A keyboard ROM, `mackbd_m0110a.zip`), the SE's video and speaker with the 68k never started
     (the screen buffer is shown by the SE's video as soon as RAM is at 0, as in every start; whether the speaker hums
     from an uninitialised sound buffer is for the owner to listen for). And the limit the design names: a kernel that
     dies before it has read the card cannot rescue itself, and as far as we know a Pi 3's firmware has no fallback
     kernel of its own; a microSD extension cable led out of the case is the physical way back.
   - *Renamed (22 November 2026, the owner: "Let's call it setup and recovery, as this can do config").* The
     page, the Mac's screen, the log and the documents now say "Aurora68 Setup and Recovery"; the page became
     tabbed the same evening (tools/recovery/page.html). The working names stay: mac.recovery=1, recovery.txt,
     boot.txt and `aurora68.py recovery`, so no card's settings change.

107. **Aurora68 Play: one code base for the classic and the macOS Play (22 November).** The owner asked for "a common
     code base between the two". The classic Play (`mac/piplay`, C for the 68000) and the macOS one
     (`macos/Aurora68Play`, SwiftUI) had been written the same day against one design of the server's interface, but
     each had its own copy of every rule: the classic Play's `icy.c`, `stations.c`, `devices.c`, `libparse.c` and
     what `library.c`, `radio.c` and `fetch.c` knew; the macOS Play's Address, TrackName, PlayQueue, Devices and
     Models in Swift, reading the server's JSON.
   - *The layout.* A new top-level `play/core` (README there) holds everything that is not interface, in C that both
     compilers take: `text.c`, `names.c`, `address.c`, `proto.c` (the server's protocol: every request's path and
     every answer taken apart), `catalog.c` (a page of a list as the Library window's rows), `queue.c`, and
     `devices.c`, `icy.c`, `stations.c` moved from `mac/piplay` with their history. `media.c` stays with the classic
     Play: only it reads music files itself. A SwiftPM target must lie inside its package's folder and the classic
     Makefile reaches the core from `mac/`, so `Package.swift` moved to the repository's top with targets that name
     their folders (`PlayCore` is `play/core`, its `include/` the module's headers, `PlayCore.h` the umbrella);
     `make-app.sh` builds with `--package-path ../..`, the workflow runs `swift test` at the top and now also for
     pushes touching `play/` or `Package.swift` (it had no branch filter, so the branch `play-core` ran it).
   - *One wire format.* The text API, because a 68000 reads it with a loop and a modern Mac as easily. What the macOS
     app showed that `/mac/` did not carry: an album's folder (its cover is `/art?dir=`, and `f:FOLDER` plays it on
     Live or a player), a track's path (the app plays the original file through `/file/`), the devices' whole state,
     the path and album of a command's tracks, the Live channel, a way to send a command. The server gained
     `full=1` (those records), `enc=utf8` (UTF-8 both ways; a name with a character Mac Roman lacks would otherwise
     arrive as "?"), `/mac/now` and `/mac/command` (to a player, or to `live` with its queue's own actions). Without
     the two parameters every answer is byte for byte what it was, so the classic Play's requests did not change.
     Paths and folders are exempt from the 120-character cut of `/mac/` fields (a folder of 160 characters arrives
     whole: tested). The JSON stays for the web panel.
   - *What the C keeps to.* No header and no C library call (the kit has five functions); no allocation, no shared
     state; answers split in place (so the core decides no field lengths, and the macOS app's long UTF-8 paths cost a
     68000 nothing); 32-bit masking where arithmetic wraps; no floating point (positions in thousandths). Two
     things found on the way: `dv_make_id` and the shuffle's generator, written for a 32-bit `long`, would have made
     other ids and orders on a 64-bit Mac (masked now; checked by running the core's units as a 68020 program
     under qemu-m68k, big-endian, beside the host); and a C function and a struct of the same name (`a68_head`) are
     legal C but collide when Swift imports them, so the reader became `a68_read_head`.
   - *The classic Play on the core* (1.4): the Library keeps its window, views, covers and network timing; its
     pages, queue, commands, addresses and the probe's answer are the core's. Gains: Library > Repeat (the macOS
     queue's rule; the gapless stream goes round to the first song), Previous on the first song restarting it,
     and a fix: the second and later songs of a gapless run, when their connection was lost and made again,
     resumed from a start offset left over from the song before (it was reset only when the card caught up).
     An address typed without a port now means 8000, the server's default (it was 8423, the owner's port). Size:
     at `-O2` the Play came out 5 KB larger (the request builders' helpers were inlined into each); with the core at
     `-Os`, a section per function and `--gc-sections`, CODE 1 is 168588 bytes against 168772 before (5772
     relocations against 5511), with Repeat added.
   - *The macOS Play on the core* (1.2): Aurora68Core became thin wrappers (`Core.swift` lends the core an answer in
     memory that stays put and turns its fields into Strings). Gains: a station whose address is a `.pls` or `.m3u`
     plays its first stream (the classic Play's `icy_playlist_url`); a server without radio stations offers the
     built-in list (the classic Play's own, read by `stations_parse`); after the probe the address the answer came
     from is tried first; songs added to a queue that has played to its end are the ones that play (it restarted
     the old queue). The library filter still folds case and accents with Foundation, the one rule left in Swift.
     The zipped app is 2,282,365 bytes against 2,304,093.
   - *Tested:* see docs/09, "The shared core": the host tests in `make -C mac check` (136 unit checks, 24 on the real
     server's answers, the 136 again as a 68020 program; icy, stations and devices as before), the server's test (141
     checks), XCTest on GitHub's runner (19 tests; runs 45070804702 and 45071242421), and the classic Play in the
     testbed: file, Library, gapless queue, Repeat round the end, Next round the end, every device command (pause by
     `/mac/command`), a station by Open URL, a new album refreshing the list, discovery with the sender first, the
     preference kept.
   - *Not verified:* the macOS app on a real Mac against a live server (the owner: the library, Play on Live and on
     the SE, a radio station, a playlist station, a new album appearing); the classic Play on the SE; Find and covers
     (the testbed library has none).
108. **The bus check: `mac.buscheck=1`, one page of numbers on the compact Mac's own screen (22 November).** The
   tester's 512Ke of item 96, on a socketed PiStorm, drew its screen right but for rare single wrong words, while
   everything it read looked wrong: the screen check found words that differed in 6,011 of 6,605 rows (29 of 32 on
   average), the mouse's Y1 line changed forty times as often as Y2, the keyboard and the button gave tens of
   thousands of phantom events. A read sampled too early fits; so does a bad joint in the new socket, a data line,
   the RAM, or the chips, and one log could not tell them apart, nor say whether a software retry would cure it. So
   that every tester's machine gives the same comparable numbers in one photograph, the kernel can now stop before
   the 68k starts and measure the bus itself.
   - *What runs* (`psmac_buscheck.c`, the kernel's half; `psmac_buscheck_core.c` and `.h`, the tests and their
     reading in portable C). `mac.buscheck=1` on `mac.board=se`, `plus`, `512ke`, `512k` or `128k` over the
     PiStorm's GPIO: the service core runs it in `psmac_se_start`, after the protocol is up and the overlay is
     cleared and instead of the address-line test of item 68, and core 0 never releases the 68k
     (`psmac_se_wait_ready` decides it from the options alone, so it holds even if the service core is late).
     `loop` runs it again and again until power-off; `force` (or `force,loop`) runs it over the testbed's bridge,
     which it otherwise refuses ("its cycles are MAME's"), as it refuses the solo board (no logic board). For the
     recovery mode of item 106, `psmac_buscheck_run(report, arg)` is the whole check for any caller that owns the
     transport with the 68k stopped; `report` gets each line of the page (with a callback the HDMI page is left to
     the caller). The tests, all in board RAM below the top 64 KB (only the screen and sound buffers there are the
     hardware's; the Mac's memory is the Pi's), on the VIA's port bits that are outputs on every board, and on the
     SCC's baud-rate constant and interrupt vector, which do nothing while nothing runs:
     1. *RAM data lines*: walking ones and zeros, `$0000 $FFFF $AAAA $5555`, four random patterns, at 256
        addresses; the same word everywhere written to all and read back, a random word read back at once (so that
        an address fault cannot change what is read). Each word read three times and as two bytes. Per data bit,
        the reads that expected 0 and 1 and how many read the other; for every pair of bits the same split by the
        other bit, which tells a line that follows another or two joined from a stuck one; whether the second read
        of a wrong word repeats it (systematic), is right (transient) or is another wrong word; what the wrong
        words were: the address's low half or the address-high register (the Pi's last words on the lines: a read
        taken before the board drove them), the word before, `$FFFF`, `$0000`, or the marks written into every
        word of the screen (`$C3A5`) and the sound buffer (`$96E1`) while the tests run (the video's or the sound's
        fetch still on the RAM's bus); byte writes and word writes judged by a majority of five and of fifteen
        reads; one word read 1,000 times.
     2. *RAM address lines*: item 68's pairwise test over the whole RAM, run first. Each of the four words is
        found by seven reads, each counted only if it is one of the four test words or the cleared `$0000` give or
        take one bit (`$9999 $AAAA $BBBB $CCCC`: four bits apart at least, so a stuck data line does not hide them,
        and a random error or an early read is no vote). Each pair's result is matched against models (either line
        stuck at 0 or 1, one following the other, the two joined with a 0 or a 1 winning) with the fault on reads,
        on writes, or on both; the lines are named from the votes, a line that "repeats" from one up to the top is
        RAM smaller than assumed ("the board has 512 KB, not the 4096 KB assumed"), and the data tests' addresses
        are then chosen around what was found.
     3. *The chips*: DDRA, DDRB, T1's latches, ACR, PCR and IER written and read back 10,000 times each (500 in the
        testbed), wrong bits by position; the IFR read twice in a row; port B's and port A's output bits against
        what was written and their input bits' changes (PB6 is H4 on the Plus-era boards and moves); the phase read
        at `$F00000` (D0, docs/18 section 2) on those boards, a read only; SCC RR0 of both channels 512 times with
        the pointer used up first; WR12/WR13 of channel B read back as RR12/RR13; WR2 read back as channel A's RR2,
        3 us apart and back to back; RR0 of A then B and B then A at 0, 0.5, 1, 2, 3 and 5 us between the two
        reads, counting the second read's changes. Every other SCC access is 3 us from the last (the kernel's own
        rule on the Plus-era boards since the same evening, item 96, `psmac_gpio.c`), whose wait the check turns
        off for the deliberately closer reads (`psmac_gpio_scc_unspaced`).
     4. *Timing*: each access's duration by kind (RAM word and byte reads and writes, VIA, SCC): min, median (of
        255 kept as an even sample) and max, and the transport's timeouts.
     5. *Retries*: 2,048 random words, each read once, then in pairs until two agree (four pairs at most), then
        three times by majority: what each would leave wrong.
     6. *Video*: CA1's rising and falling edges timed to find which begins the blank; then sixteen frames of reads
        in the blank and the same number a third of the way into the picture, and every other frame reads through
        the whole frame counted by eighths. Edges that make no compact Mac's frame (5 to 100 ms, a blank under a
        quarter of it) skip the test: the VIA's reads are then in doubt themselves.
     7. *Spacing*: 1,024 reads back to back, 5 us and 50 us apart.
     8. *The board's ROM* at `$400000`: 512 words read four times each, and the whole ROM (64, 128 or 256 KB by
        board) summed against the checksum in its first long. It answers at once with no video interleave, so
        clean ROM reads beside bad RAM reads put the fault in the RAM's cycles, and bad ROM reads too in where the
        PiStorm samples (docs/18 M6).
   - *The verdicts* (thresholds beside their constants in `psmac_buscheck_core.c`): no errors CLEAN; up to 10
     wrong in a million, and at least two allowed, STRAY; more FAIL. A data bit wrong in 95% of the reads that
     expected the other level and right in 95% of the rest, with 64 reads of each behind it, is stuck ("D11 always
     reads 0: a stuck data line (socket pin 58, the Pi's GPIO 19)"); the pair counts name a line that follows
     another or two joined the same way; 90% of the bit errors on three lines or fewer, not stuck, is "an
     intermittent line (a socket joint, a contact), not timing". Otherwise errors over the bits are a read
     problem: "mostly at random" when under 25% of the wrong words are repeated by the next read ("a timing problem,
     not a broken line"), "the same way each time" over 75%, "partly at random" between; a quarter of them being
     the Pi's last words adds "the data was read before the board drove it", a quarter being the screen's mark "the
     video's fetch". Errors three times as frequent while the video reads the RAM as in the blank: contention;
     reads 50 us apart three times better: "a cycle started too soon after the last"; SCC second reads that change
     at least ten times back to back and a third as often by some spacing: the SCC's recovery time (H2). A retry
     helps when the better of two-agree and three-voting leaves a tenth of one read's errors and at most 0.1%;
     "helps but does not cure" at a third. A named data line explains everything else, and the page says so instead
     of listing its consequences. Address findings while one word in a hundred reads wrong are marked uncertain; a
     tenth of the pairs without a clear answer makes the address test UNSURE. A line that reads and writes wrong
     is "stuck, not connected, or following another line": from the Pi's side, as item 68 found, the three leave
     the memory in the same two halves.
   - *The page.* 64 characters by 42 lines in Emu68's Topaz 8 by 8, drawn by the Pi into the board's main screen
     buffer (`psmac_se_fb_base`, VIA PA6 set for the main buffer, the speaker's PB7 off) and drawn again every ten
     seconds; on HDMI the same lines in the console's cells, after which the console holds (`psmac_console_page`)
     while the log goes on to the serial line, PiLog's ring and the card; the screen's lines and the details (per
     bit, per register, the pairs, the SCC table, the frame's eighths, mean durations) to the log as `[BUSCHECK]`
     and to `buscheck.txt` in the card's root (at most 4 KB, one cluster; a smaller cluster cuts the details: the
     card writer's small files grew from 1.5 to 4 KB for it). The first lines carry the kernel's git hash and build
     time, the board and RAM size and where the size came from, the link (Pi 3 or 4 timings, the CPLD's clock from
     PLLC), and the CPLD's usercode.
   - *The CPLD's usercode* (docs/18 K2). Which PiStorm firmware a tester has decides when a read is sampled (the
     stock image of today, `00185866`, about 128 ns before a 68000 would; the pre-2021 original, `0018736F`, in S7),
     and nothing said which. Emu68's `cpld.c` reads it through libxsvf, not linked in psmac; `psmac_gpio.c` now
     loads IDCODE (0x006) and USERCODE (0x007) by hand on GPIO 24-27 as the protocol comes up, leaves the TAP in
     Test-Logic-Reset and GPFSEL2 as it was, and logs `[PSMAC:GPIO] CPLD JTAG: IDCODE ..., usercode ...: name`
     with Emu68's table of names (`mac.jtag=off` leaves the pins alone). Never run on a CPLD yet.
   - *mac.busfault=* (testbed only, ignored over the GPIO): faults on the wire's reads alone, in `psmac_wire_read`:
     `dN`, `dNh` (data line N reads 0 or 1), `aN` (address line N reads as 0, RAM only), `aN,M` (N follows M),
     `rand:P` (P reads in a thousand with random bits flipped), joined with `+`. `mac.selinefault=` (item 68) stays
     the fault on reads and writes.
   - *Host test* (`tools/buscheck_test.c`, in `make -C mac check`): the core against a simulated board (RAM, ROM
     with its checksum, a VIA keeping its registers with CA1 in a 60 Hz blank, an SCC with its pointer) under
     twenty-one conditions; each summary must say the right thing and not the wrong one, and no line of the page may
     be cut at the right margin: clean at 128 KB, 512 KB and 4 MB; D11 stuck at 0, D3 at 1; A14 following A15 on
     reads and on both; A9 stuck on reads; a 512K board taken for 4 MB; random errors at 50% and 2% (a retry
     helps); early sampling; errors only while the video reads; only back to back; an intermittent D6; the chips
     alone; RAM bad and ROM clean; RAM and ROM both bad; wrong words that are the video's; RAM, ROM and chips all
     noisy at once; an SCC that needs 2 us.
   - *In the testbed* (MAME's `macse_ps`, `macplus_ps`, `mac512ke_ps` with `mac.buscheck=force`; screenshots by
     MAME's snapshots and of HDMI through QEMU's monitor):
     - *Clean*: the SE at 4 MB (A1-A21, 210 pairs), 13 to 14 s and some 260,000 bus cycles over the bridge, whose
       median cycle is 44 us; the Plus at 4 MB, 10 s, the phase read D0 0, PB6 (H4) changing; the 512Ke at 512 KB
       (A1-A18, 153 pairs), 10 to 11 s. All three: "All clean: 54272 reads of RAM, the VIA and the SCC, no errors.
       The bus is good." MAME's VBL came out at a 16.45 ms frame and a 1,227 us blank begun by CA1's rising edge (28
       lines of 370: the real figure). The ROM sums never match their checksum in the testbed, whose bridged machines
       carry no ROM image (an INFO line). `buscheck.txt`: 4,095 bytes written and read back on a 64 MB FAT16 card
       image with 4 KB clusters; with 2 KB clusters the card writer refused it ("-10: longer than a cluster"), which is
       why the text is now cut to the card's cluster at a line's end. `mac.buscheck=force,loop` on the 512Ke: seven
       runs in 110 s, the page renewed each time. Without `force`: "not run, this is the testbed's bridge, not a
       PiStorm: its cycles are MAME's (mac.buscheck=force runs it anyway); booting as usual".
     - *With faults*: `mac.busfault=d11` gave "D11 always reads 0: a stuck data line (socket pin 58, the Pi's GPIO
       19). Everything else that read wrong follows from that line." (before that last sentence existed the page went
       on to list the retries, the chips and the word writes that the line had spoiled); `d3h` on the 512Ke "D3 always
       reads 1"; `a14,15` "A14 follows A15 when reading: a short between them or at the latch (socket pins 42, 43)";
       `a9` "A9 is stuck at 0 when reading (socket pin 37)"; `mac.selinefault=14,15` (reads and writes) "A14 does not
       reach the RAM as both 0 and 1, reading and writing: stuck, not connected, or following another line"; `rand:20`
       "Reads of RAM fail on 16 of 16 bits, 1.9% of words, mostly at random (a second read repeats the wrong word 0%
       of the time): a timing problem, not a broken line. A retry would help: one read 2.4% wrong, two that agree 0,
       three voting 0.1%", the ROM's reads failing too (40 of 2048) and the chips' (the fault is on every read);
       `rand:300` on the 512Ke, the nearest to the tester's numbers, 30.1% of words, "a retry would help but not cure
       it" (31.3%, 3.5%, 15.1%), the address lines all decided in spite of it; `rand:500` 49.9%, the address test
       UNSURE with 51 of 210 pairs undecided.
     - *Learnt on the way*: random errors on the VIA's reads make CA1's flag seem to come and go (a "frame" of
       0.3 ms), hence the plausibility check before the video test; and with a line wrong on reads and writes alike
       both "stuck at 0" and "stuck at 1" fit every pair, so the page no longer names a level for it. The first
       version of the address test elected garbage words by majority; it now counts only reads that are one of the
       test words, which also keeps a read taken early (the address on the lines) from voting.
   - *Not verified:* everything on hardware: the page on a real compact Mac's screen, the JTAG read on a real CPLD,
     the timings over the GPIO (the testbed's bridge takes some 44 us a cycle, a PiStorm about one), the VBL edges
     and the SCC spacing on real chips, `buscheck.txt` on a real card. The tester's 512Ke is the first machine it
     is for: READ-ME-FIRST's "If your Mac misbehaves: the bus check" says what to do and what to photograph.
109. **Music videos in the music server and both Aurora68 Plays (22 November).** The owner's library on the NAS also
     holds music videos, in the same folders as the albums, and they asked for them in the server and in both Plays.
   - *The server* (`tools/music-server`, docs/guide.md "Music videos"). The scan finds `.mp4 .m4v .mov .mkv .webm .avi .mpg
     .mpeg .ts` files beside the songs, kept apart from the folders' songs (a folder of videos alone is no station,
     and the stations file did not change). The catalogue attaches each to its album when it sits in an album's
     folder or in a `Videos` folder inside one, to its artist in an artist's folder (one whose albums are folders
     inside it), else by its folder's or its own name; its title is its file's name tidied as a track's is, by the
     Python mirror of `play/core/names.c` the tracks already used (now one function, `tidy_title`). ffprobe says
     each video's length, size and codecs once, kept in the new cache folder (`MUSIC_CACHE`, `videos.json` by path,
     time and size): the NAS is slow, a rescan every 30 seconds must cost nothing, and a restart probes nothing it has
     seen (files without a picture are kept there too, or they would be probed at every scan: the test caught that).
     The copy rule applies with the videos' own order of kinds and without a track number. Videos count in the
     generation and `/api/info`.
   - *Three ways to send one*, chosen per file: the file as it is when AVFoundation plays it from a file (MP4, M4V,
     QuickTime; H.264 at 8 bits 4:2:0 or HEVC tagged `hvc1`; AAC, ALAC or MP3); else remuxed into fragmented MP4 with
     the picture copied (an MKV or TS of H.264; AC-3, DTS or Opus sound converted to AAC on the way, since sound is
     cheap and the picture is not; HEVC retagged `hvc1`, which QuickTime insists on); else transcoded to H.264 and AAC
     (VP9, AV1, MPEG-2, 10-bit H.264), at most `VIDEO_TRANSCODES` at once (1) and refused with `VIDEO_TRANSCODE=off`,
     the reason logged and answered in words. AVFoundation will not play a progressive file whose server cannot answer
     a byte range (error -11850), and a stream made as it is sent has no length, so the remuxed and transcoded are
     also HLS: `/video/ID/index.m3u8`, four-second fragmented-MP4 segments written to the cache as ffmpeg makes them,
     the playlist served with `EXT-X-START` at 0 (a growing "event" playlist otherwise starts near its end), a
     finished one kept for next time, one nobody fetches from for a minute stopped. Posters (`/vthumb/ID`, a frame a
     tenth of the way in), the sound alone (`/vaudio/ID`, an MP3 stream with an end exactly as `/t/ID`, converted once
     and kept; `/t/` takes a video's id too), and, at the coordinator's request for the video card's driver being
     written beside this, `/vmpeg/ID?w=&h=&start=`: an MPEG program stream with the video helper's own ffmpeg
     arguments and size rules (MPEG-1 fitted and padded black, 25 frames a second, no B-frames, MP2 at 44.1 kHz
     stereo, 128 kbit/s, at most 1280 x 720, even sizes), counted as a transcode, `mpeg1` in the capabilities. No
     Play uses it yet.
   - *The interface.* JSON: `/api/videos`, videos in `/api/tracks`, `/api/catalog`, `/api/list`, `/api/info`. The
     players' text gained a third parameter, `videos=1`: `V` records after an album's or an artist's tracks (id,
     title, artist, seconds, album, width, height; with `full=1` path, album title, folder, how it is sent),
     `/mac/videos`, a fifth field for artists (and artists with videos alone), `V` hits, `/mac/info`'s count and
     capabilities, the devices' 18th field (shows video), `V` lines in commands. Without it every `/mac/` answer is byte
     for byte what it was: the test compares fifteen of them, both encodings, with a server started with `VIDEOS=off`.
     Devices say whether they show video (`video=1` on the announce); `v:ID` plays a video anywhere (to one without a
     screen the answer adds `audio_only`, and Live queues its sound).
   - *The panel* lists a folder's videos with posters and plays them in the page (the file, HLS in Safari, the
     fragmented MP4 elsewhere) or on the chosen player. The coordinator then passed on the owner's request for the
     project's web pages to look like the Macintosh of the 1980s, as the Setup and Recovery page already did
     (`tools/recovery/page.html`): the panel took that page's CSS (the desktop pattern, pinstriped title bars with
     close boxes, hard shadows, the default button's ring, alert-box messages, Chicago and Monaco with fallbacks, the
     six-colour stripe and a colour for each window) and the Aurora68 logo (`docs/img/aurora68-logo.svg`) inline and
     as the favicon, its requests and functions unchanged. Rendered with Playwright's headless Chromium at 390 and
     1100 pixels wide (the library, an album with its video, the video's window): on a phone the windows stack, Now
     Playing first, its cover at half the width.
   - *The core* (`play/core`): `a68_client.videos`, `a68_video` and `a68_next_video`, `a68_next_item` (a track or a
     video; `a68_next_track` passes over `V`), `V` hits and command lines, the info's count and capabilities, the
     artist's count, the device's flag, `dv.video` for the announce, rows of kind `V` (not counted in an album's
     length), `A68_V_ARTIST` (an artist with videos alone), and the paths `/mac/videos`, `/vaudio/ID`, `/vthumb/ID`,
     `/video/ID` (the file for one sent as it is, else HLS), `v:ID`.
   - *The macOS Play 1.3*: a video is a `Track` with `video` set, so the queue, the commands and the player take it as
     they take songs; the `AVQueuePlayer` plays its item from the core's address, and a Video window (AVKit's
     `AVPlayerView` over the same player: its controls, full screen) opens when one starts. Videos follow an album's
     songs and an artist's albums as posters; Now Playing says video and shows the poster; Live and other players get
     `v:ID`. It announces that it shows video.
   - *The classic Play 1.5* asks with `videos=1`: a video is a row marked "Video:", without a number, after the
     album's tracks; playing it plays `/vaudio/ID` as a track plays `/t/ID`; an album's Play stays its songs; an artist
     with videos and no album opens on them; a video sent from elsewhere comes as a `V` line and plays the same way.
     It announces no video. The picture on the SE is the next step: the kernel's video card (docs/16, issue #24's
     Aurora68 Video program) will take `/vmpeg/ID` once its program exists.
   - *Tested.* The server test: 203 checks, all passing (62 new: four ffmpeg-made videos of a few seconds at 160 x 120 and a .mp4 without a picture in a temporary folder; the scan, the copy, the facts and their cache, Range, the remux checked by ffprobe and by its H.264 bytes being the original's, its HLS, the transcode, refusals with transcoding off and beyond the limit, no ffmpeg left, posters, soundtracks through the classic Play's parser, `/vmpeg/` at three sizes with no B-frames, the JSON, the text both ways, the byte-for-byte comparison, devices). The core: `tools/play_core_test.c` 158 unit checks (22 new) and 34 on the real server's answers (10 new: `tools/play_core_fixtures.py` adds two videos to its library; the core tidies their file names as the server does), the 158 again as a 68020 program under qemu-m68k; `devices_test` 33 as before. XCTest on GitHub's macOS runner: 21 tests (2 new, `VideoTests`; the older paths now end in `&videos=1`), runs 45084364767 and 45085274385, and the app built. The
     music-server workflow now runs its test and an image build on every branch that touches it (publishing from main
     only) and checks the Alpine image's ffmpeg has ffprobe, x264, AAC, MPEG-1, MP2 and LAME: runs 45084364758 and 45085274273, both green (ffprobe 8.1.3 in the image). The classic
     Play in the testbed: not run in this session. The emulator lock was held by another session from 23:39 to 01:09, and when it came free the build machine's disk was full (1.7 MB left; the scratch copy of the test image had to be deleted) and another QEMU was already running, so no run was started. The classic Play 1.5 builds cleanly (CODE 1 170152 bytes), and its new paths go through the core that the host and 68020 tests check against the real server's answers. The session is ready to run: a copy of b-play.image with the new Play installed, the server on a library with an MP4, an MKV and a WebM video, and a script that opens an album with a video, plays the video's sound, opens an artist that has only videos, and sends a video to the SE from the server. (Run on 23 November 2026, item 114: all four passed.)
   - *Not verified:* the macOS app on a real Mac (the Video window, full screen, HLS of a remux and of a transcode in
     AVFoundation, a video in the queue followed by a song, Now Playing's poster), the panel's video in Safari and on
     a phone, the owner's own videos (their containers and codecs, a NAS's speed at remuxing and transcoding), the
     Alpine image on the NAS, and the classic Play on the SE.

110. **The video decoder card: a driver in its ROM, QuickTime's decompressors on the Pi (22-23 November, issues #13
     and #24/#25).** Item 98's card took an MPEG stream from a program that had yet to be written (issue #24, Aurora68
     Video, with a helper computer doing YouTube). That evening the owner turned the work round: "This video card should
     leverage the Pi hardware and have no external dependencies. Think of it as an in-box video processing card that
     integrates into QuickTime and is also available to other programs through traditional means on classic Macs";
     "it's essentially another NuBus card"; "we will tackle YouTube later"; and its name, "video decoder card". Nothing
     of issue #24's network program had been written when the new order came, so nothing of it is kept; the helper
     (issue #22) stays as it is, an optional extra. docs/16 has the design as built ("The in-box card") and the study
     of the modern formats; `docs/video-decoder-api.md` the programming interface.
   - *A NuBus card of the period.* The card's declaration ROM (slot $C, `tools/mac/mkvideodeclrom.py`, compiled into
     the kernel) now names the board "Aurora68 Video Decoder" (vendor "Aurora68 project", revision 2, part
     "A68-VDEC") and carries its driver, ".A68Video" (`mac/a68video.s`, 68k assembly like the slot-9 drivers), in the
     functional sResource's driver directory; with no sRsrcFlags the Slot Manager opens it at start-up, before the
     first extension (`[MAC] A68Video: the Aurora68 Video Decoder card's driver is open ...`). The sResource's type
     {$7050, 3, 1, 'AV'} is unchanged; its name is "Aurora68_Video_Decoder". Control 100 to 114 and Status 100 to 103
     are the card's interface for any program (numbered from 100: Control 1 is the Device Manager's killCode).
   - *The frame decoder* (`psmac_vframes.c`): eight request slots in the card's window from $1100; a session per
     movie (open with the format, size, depth and the ImageDescription; decode; draw again; close), sixteen at once.
     The decoders are portable C without kernel calls (`psmac_vcodec.h`): Cinepak, Apple Video ("Road Pizza"),
     Animation (1 to 32 bits) and Graphics, each written from the format's public description (Tim Ferguson's
     Cinepak notes, the MultimediaWiki pages); FFmpeg's code was not looked at. `tools/vcodec_test.sh`, now part of
     `make -C mac check`, has FFmpeg encode nine small movies (Cinepak two ways, Apple Video two, Animation at 16, 24
     and 32 bits, Graphics two), extracts their samples (`tools/movsamples.py`) and compares the card's decoding with
     FFmpeg's: all nine identical byte for byte. The first Graphics comparison differed from the second picture on;
     the format's colour caches are filled from their first entry again in each picture, which the description
     leaves unsaid.
   - *Drawing into any pixel map:* the request names a 68k address, row bytes, depth, place, size and clip; the
     kernel reaches RAM page by page through the MMU shim's table and the screens by the addresses their GDevices use
     (`psmac_mac_span`, `psmac_mac_copy`, `psmac_mbox.c`). 32 and 16 bits as they are; 8, 4 and 2 through the map's
     own colour table (a 32,768-entry nearest-colour table per seed), an indexed picture with the same table index
     for index, others with an 8 x 8 ordered dither; 1 bit by a Bayer threshold. Each session keeps its whole last
     picture, and a picture drawn where the last one was redraws only the rectangle it changed (QuickTime's own
     decompressors draw only the blocks a picture brings): 298 of 300 Cinepak pictures and 299 of 300 Apple Video
     ones were drawn so in the testbed.
   - *QuickTime* (`mac/vdec`, the "Aurora68 Video Decoder" extension, type 'thng', `tools/mac/elf2thng.py`): four
     'imdc' components, manufacturer 'A68v', registered by QuickTime from the Extensions folder and chosen before its
     own. Each declines registration where ".A68Video" does not open, and opens QuickTime's own decompressor of its
     type beside itself to hand it whatever it does not do: everything when frame decoding is off (`mac.vdecode=off`
     or the driver's Control 101), a destination depth or picture the card refuses, a picture loaded in pieces, any
     selector it does not implement. The code is one resource that fixes itself up wherever the Component Manager
     loads it (`mac/vdec/entry.s`).
   - *Three faults on the way*, each found from the kernel's records: the GetComponentInfo glue used selector 6
     (GetComponentListModSeed) for 5 and left the stack five arguments deep: "bad F-Line instruction" at $100 while
     QuickTime registered the components (`[CRASH]` showed the jump to low memory from the component's code);
     StripAddress's answer came back only in D0, where GCC reads a pointer from A0, so the ImageDescription was read
     from a stale address and its type was 0; the driver used A1, in which the Device Manager hands over the DCE and
     IODone wants it back: System error 14 at MoviePlayer's first picture.
   - *Testbed, solo board* (System 7.1, QuickTime 2.5.1, MoviePlayer 2.5 driven through the remote control's
     semihosting channel; FFmpeg's movies, 320 x 240, 60 frames a second, Movie > Play All Frames). The component
     measures the time each picture spends in BandDecompress (Microseconds) whoever decodes it; the card's own times
     are its log's. At 1 bit: Cinepak through the card 1,028 us a picture (the Pi: about 200 us to decode, 150 to
     draw) against QuickTime's own 339 us; Apple Video 1,169 against 672; QuickTime's Animation 343 and Graphics
     745. At 8 bits (Aurora68 Depth 8): Cinepak through the card 1,296 us against QuickTime's own 2,207, and 42.8
     against 41.5 pictures a second; Apple Video 1,766 against 354; QuickTime's Animation 313. Pictures:
     `solo-cinepak-8bit.png`, `solo-rpza-1bit.png` in the scratchpad (screenshots of the Mac, not committed).
   - *What the numbers say.* On this machine the 68k is not a 68000: Emu68 translates QuickTime's own decompressors
     into ARM code, and at one bit, and for the simple formats, they are as fast as the card's whole round trip. In
     the testbed most of that trip is not decoding: of about 1 ms the Pi spends 0.35 ms; the rest is the 68k's call
     through the Device Manager and waiting on four QEMU threads that share four host cores (core 1 now keeps looking
     for a quarter of a second after each request instead of sleeping until an interrupt, which QEMU's wfe does; it
     made no measurable difference here and should on a Pi, whose timer events wake a sleeping core within 0.43 ms).
     Cinepak into a colour screen, the format and the case where QuickTime's own code works hardest, is where the
     card wins already, by 1.7 times. Not done: asynchronous decompression (codecCanAsync, the 68k going on while the
     Pi decodes, which would hide the round trip entirely), and a choice per format of whether to use the card.
   - *Testbed, SE board* (MAME's SE through the bridge, the SE's own 512 x 342 screen, System 7.1 from the card's
     image): MoviePlayer opened the Cinepak and Apple Video movies and the card drew their first pictures, dithered,
     into the SE's screen (`se-cinepak-1bit.png`); playing advanced three pictures in a minute while the 68k turned
     in a loop of the System's reading the VIA; with `mac.vdecode=off` QuickTime's own Cinepak did the same (the first picture, then the same loop, `se-cinepak-1bit-quicktime-own.png`), so the stall is the SE testbed's (QuickTime's clock over MAME's VIA, not followed further), not the card's.
   - *Not verified:* the real SE and HDMI on hardware; 16 and 32 bits (only 1 and 8 were run); a window partly off
     the screen or covered (QuickTime then gives the card its offscreen buffer, untested); the Animation and Graphics
     formats in MoviePlayer through the card at 8 bits (the runs' automation lost those windows).

111. **Setup and Recovery's Display tab: the HDMI monitor's mode chosen without the Mac (22 November).** Aurora68
   Display (docs/10) needs a Mac that starts. The recovery page now has a seventh tab, Display (its colour swatch all
   six colours: the colour screen's tab), that does the same from a phone, and `aurora68.py recovery display`.
   - *The EDID in a recovery start.* Already read: psmac_recovery_phase1 runs in psmac_setup_memory, but
     psmac_mbox_init and with it psmac_display_init and psmac_hdmi_init (the EDID, core 0) still run before core 0
     parks, and the console is kept off the recovery page from phase 1 on. The testbed log of a recovery start lists
     the sample's 17 modes as any start does. One thing did disturb recovery: psmac_hdmi_poll's 300-second "keep the
     new mode?" clock ran on core 3 in recovery too, and would have put the .bak back and restarted the Pi under the
     page; it now waits for the next normal start (with `mac.displaywait=30` the mark stayed pending past 60 s).
   - *A bug found on the way:* psmac_hdmi.c read config.txt into 4 KB, the release's own config.txt is 5.3 KB, and
     psmac_card_read_file refuses a file longer than the buffer, so on a release card Aurora68 Display said
     "config.txt was not read" and missed the include line. Now 16 KB. Before the fix the testbed's start said
     "config.txt not found"; after it, "in force: 1920x1080 at 60 Hz, aurora68-display.txt: hdmi_group=1 hdmi_mode=16".
   - *API.* `GET /r/display` (PIN as always): the monitor (name, maker, product code, the serial number cut to its
     last four characters, size in mm and inches with the diagonal, the panel's size and shape, HDMI or DVI and its
     sound, EDID version), the mode in force from the firmware's buffer and what set it, the preferred mode, the
     suggestion and its reason, every mode with its verdict (usable, alternative, too_fast, interlaced, mac_size),
     refresh, clock, alternative and the `WxH@Hz` that chooses it, aurora68-display.txt as it is and what it sets
     from the next start, config.txt's include state and cmdline.txt's mac.screen. `POST /r/display` with
     `mode=WxH[@Hz]|auto`, `rotation=`, `include=1`, `confirm=0|1`, `screen=keep`: the file by psmac_edid.c's
     writer, the old one as aurora68-display.bak, each read back and compared; a mode with no include line in
     config.txt is refused (409) unless include=1, which puts the line at the end (config.bak kept); a mac.screen=
     follows the new size (taken out for Automatic), by docs/10 "Any size"'s rule that it is needed only to differ.
   - *psmac_edid.c* gained edid_mode_choosable (Aurora68 Display's rule), edid_find_mode, edid_display_auto
     (`hdmi_group=0`, the firmware's documented auto-detect, with `#aurora68 confirm=auto`), edid_config_include and
     edid_standard_modes (no EDID: every 60 Hz DMT mode and 2560x1440, judged by the clock alone); tools/edid_test.c
     checks all of them (make -C mac check: passed).
   - *Tested* (QEMU solo board, `mac.recovery=1 mac.edidtest=sample mac.hdmisim=1`, a 128 MB FAT32 card image with
     the release's config.txt less its include line and `mac.screen=640x480` in cmdline.txt, pinet on the wired
     port): GET 401 without the PIN, 200 with 5 KB of JSON; a mode without the include line 409, 2560x1440@60 422,
     rotation 45 422; "Use the suggestion" in headless Chromium: 2560x1440 at 30 Hz written with `hdmi_cvt=2560 1440
     30 3 0 0 1`, the include line added (config.bak 5,250 bytes), mac.screen=2560x1440 (cmdline.bak); then from
     aurora68.py `use auto --rotate 90` (mac.screen taken out), `rotate 0`, `use 1920x1080@60` (`hdmi_group=1
     hdmi_mode=16`), `include` (present). fsck.fat found the card clean. A new start from that card: mac.hdmisim made
     the 1920x1080 buffer the firmware would, and the tab said so. A 64 MB FAT32 image was first taken for FAT16 by
     the kernel (fewer than 65,525 clusters: the FAT specification's rule), which is right and only a testbed matter.
     After "restart normally" QEMU's Pi restarted by the watchdog, but pinet did not answer DHCP again (item 106's
     known testbed matter); the second start was therefore a fresh run.
   - *Not verified:* the firmware's side. Whether a Pi 3's firmware takes `hdmi_group=0` and the written modes, and a
     real monitor's EDID, need a Pi and a monitor. The recovery screen on a large HDMI mode fills only its top-left
     640 by 640 pixels (80 columns of 8 x 16 cells, as before this change).

112. **Aurora68 Video: MPEG-1 films from the Mac's disks on the video decoder card (23 November, issues #24 and #25).**
     After item 110 the owner's order was MPEG-1 from local files next, the network browsing later. Aurora68 Video
     (`mac/a68player`) is the card's player: an MPEG-1 program stream read from disk straight into the card's ring
     (PBRead into the ring's own address, so no copying on the 68k), the stream started, paused, resumed, stopped and
     placed through the driver ".A68Video" (item 110), its picture drawn by the card into the window's place on its
     screen, "hidden" while the window is behind, dragged or under a menu. The kernel gained one thing: the last
     picture drawn again when the place changes while the stream is paused or dry (`psmac_video.c`), so a paused film
     follows its window and an uncovered one comes back without the program painting anything.
   - *Seeking* is stop, the first 2 KB pack, the file from the nearest pack boundary, start: without the first pack
     (its system header and the video's sequence header, written once by the encoders) the card answered "no MPEG-1
     video found at the start of the stream". The length is the first pack's mux_rate when believable, else an
     estimate from the decoder's progress; FFmpeg's mux_rate for a test pattern's film said 55 MB a second.
   - *Tested on the solo board* (System 7.1, a 12-second FFmpeg film, 320 x 240 at 25 frames with MP2): Standard File
     and the Finder (the bundle's 'MPEG' and 'MPG ' documents) opened it; 300 of 300 pictures shown, never dry; pause,
     a drag and the redraw at the new place; a seek to the middle (150 pictures to the end); the Card menu's switch for
     QuickTime decoding. Under QEMU 0.8-1.0 ms to decode a picture, 0.7-0.8 to draw it, 1.3-4.7 per cent of core 1.
   - *QuickTime's own MPEG-1* (MoviePlayer opening a .mpg, issue #25's first wish): designed in docs/16 ("MPEG-1 from
     the Mac's own disks": an 'eat ' import that indexes the stream into two tracks, a fifth 'imdc' around pl_mpeg's
     video decoder, an MP2 'sdec'), not built: QuickTime 2.5 has no separate decoding and display order for
     B-pictures, and the sound decompressor is a second piece as large as the import. The Finder hands MPEG files to
     Aurora68 Video meanwhile.
   - *Not verified:* the film's sound (the testbed has no sound output; on the SE it goes to HDMI or the jack, or the
     speaker with `mac.sestream=on`), the SE board and HDMI with Aurora68 Video, a film larger than the window's
     screen, System 6.

113. **MPEG-1 films in MoviePlayer: the Aurora68 Video Decoder's movie import (23 November, issue #25).** Issue #25's
     first wish, an MPEG-1 file played in MoviePlayer through the card, which item 112 left designed and not built.
     Built in the extension of item 110: a movie import ('eat ', for the file types 'MPEG' and 'MPG ',
     `mac/vdec/import.c`) that makes a QuickTime movie of the file without copying it, a fifth decompressor ('mpg1')
     around a new kind of session of the card's frame decoder (pl_mpeg's video decoder one picture at a time,
     `psmac_plmpeg.c`), and the MP2 sound decoded by the card once, at import, into PCM (a sound session, op 5).
     The indexer that reads the file (`mac/vdec/mpgindex.c`) is portable C that the 68k and the host test share.
     docs/16 "MPEG-1 in QuickTime" is the description; what follows is how it went.
   - *Opening.* The import is marked canMovieImportInPlace. From the Finder, MoviePlayer 2.5 refused a film it was
     handed ("Couldn't open the file because the file is not a movie file") without calling the import. Through
     File > Open... the films were listed with a "Convert" button; Convert called the import twice (Standard File's
     preview, then the opening), and both times the import said paramErr: it had refused calls without
     movieImportCreateTrack, and QuickTime's in-place import sets no flag at all. Refusing only
     movieImportMustUseTrack, Convert opened the film in place, in a window with its name, nothing saved.
   - *Playing.* The first press of Play left the movie on its first two pictures, QuickTime asking for samples 1
     and 2 again and again (192 PreDecompress calls in a minute); the sound track was one chunk of 1.4 MB. With the
     PCM in half-second blocks, four bytes apart, so that each is a chunk of its own, the movie played at once. The
     window then went white at the end: the sound track was 26 ms longer than the pictures (MP2's last frame); it is
     now cut to their length.
   - *Jumps.* A click in the middle of the controller showed a picture whose digit looked like an 8: the test
     pattern's 0 and 4 laid over each other. The card's new log (`mac.vframelog=1`, a line a picture) showed why:
     QuickTime 2.5 handed the decompressor sample 104, a P and a B, and nothing before it, so the B was decoded
     against the references of picture 22. QuickTime does not decode from the preceding sync sample when it
     jumps, nor when it drops frames while playing; it passes the sample's own number as frameNumber (1, 2, 3...).
     So the import puts its index into the ImageDescription (an atom 'mpgx': the film's FSSpec and size, every
     picture's start and type), and the decompressor, given a sample that is neither the next one nor a sync
     sample, reads the samples from the sync sample before it from the film (the B-pictures alone left out) and has
     the card decode them undrawn first. The same click then showed picture 103, which matched FFmpeg's in 99.7 per
     cent of the pixels, better than its neighbours. Without an index (more than 32,768 pictures, or a saved
     reference movie whose film moved) jumps show what the card makes of the sample alone.
   - *B-pictures.* The samples are in display order; the first B after a reference carries the reference's bytes
     in front of its own, and the reference's own sample comes when it is shown, which the card recognises by a
     hash of its bytes and shows without decoding (lower case in the frame log: "p"). The design's other way, a
     decoder holding a picture back, would have shown everything a frame late.
   - *Without the card.* `mac.vdecode=off` and `mac.video=off` both tested: the film opens, its video track disabled,
     a text track (QuickTime's handle data handler) saying what is missing, white on black.
   - *Tested* (solo board, System 7.1, QuickTime 2.5.1, MoviePlayer 2.5 at one bit; FFmpeg films of eight seconds,
     320 x 240, 25 frames a second without and with B-pictures, 29.97 with B-pictures, MP2 at 128 kbit/s): all
     pictures through the card with Play All Frames (200, 200, 240), frames 5 (a B), 21, 103 and 199 compared with
     FFmpeg's decoding dithered as the card dithers (99.7 per cent of the pixels; each its own frame best); in real
     time QuickTime fell back to key frames (the testbed's 68k runs at about 20 MIPS) and the sound reached the
     card (`mac.audiodump=`: the 440 Hz tone, with the testbed's underruns). The import took 2 to 2.6 s for 440 KB
     under QEMU, 9 to 12 s with the sound decoded and written. Host test `tools/mpg1_test.sh` in `make -C mac
     check`: four films, every picture against FFmpeg (52 dB or better), seeks, jumps with the catch-up, redraws,
     the sound (59 dB with a constant gain allowed: pl_mpeg's synthesis is 0.2 to 0.7 dB quieter than FFmpeg's).
   - *Elsewhere:* `tools/mac/mktraps.py` learned selector-dispatched traps (`AAAA/0188`), for the Movie Toolbox,
     Alias, Folder and FSSpec calls of `mac/vdec/traps.txt`; their numbers come from QuickTime 2.5's interfaces
     (Universal Interfaces 2.1.4, read, not copied). `tools/mac/aurora68-layout.py install --films` puts films into
     Aurora68 Video's "Films" folder, typed 'MPEG'; `aurora68.py push` types .mpg files the same way.
   - *Not verified:* speed and the sound on the SE (the testbed's 68k is about a twentieth of a Pi's, and it has no
     sound output), colour screens and HDMI, MPEG-1 from encoders other than FFmpeg, long films, System 6.

114. **The classic Aurora68 Play 1.6: music videos on the video decoder card; the owed test of 1.5 (23 November).**
     Item 109 left the classic Play playing a video's sound and the test of that in the testbed undone; item 112 made
     the card's MPEG-1 stream channel a program's to use, and docs/16 ("Follow-up") said how Play could use it.
   - *1.5 in the testbed first* (the solo board, System 7.1 with Riptide, the music server on the host through pinet
     on a library of ffmpeg-made test media with an MP4, a MOV, an MKV and a WebM video; the scripts item 109 left).
     An album listed "1 Opening" and "Video: Opening (Official Video)"; Return on the video played
     `/vaudio/b29434fe` to its end ("the track's stream is in, 48901 bytes"); the artist Delta, with videos alone,
     opened on "Video: Webm Clip", which played its sound the same way; `play v:7dadadb6` from the server's devices
     interface was answered `audio_only` and the SE played that video's sound, then stopped on the server's stop.
     All four as designed; nothing to fix.
   - *1.6.* With the card there (`mac/piplay/vcard.c` opens ".A68Video" by name, as Aurora68 Video does, and checks
     the block) and a server that offers `mpeg1`, a video plays as itself: `/vmpeg/ID?w=&h=&rate=&start=` (built by
     the core: `a68_path_vmpeg`; the size of the video's own shape for the screen the player window is on,
     `a68_vmpeg_size`; the rate, `a68_vmpeg_rate`) over the radio's connection, the receive chain writing the
     answer's body into the card's ring at interrupt time. A video window (docs/09 "Music videos on the video decoder
     card") the size of the picture; the card told its place and whether it may draw (a window of the Play's over
     it, a menu down, a window dragged or sized, a dialog up, another program in front, the window hidden); seeking
     by a new request with `start=S`; the queue moving on when the card says "ended", never gaplessly into or out of
     a video; the announce's `video=1`. icy.c learnt `video/mpeg` (ICY_K_VIDEO), a catalogue row a video's size.
     Without the card, or with a server older than `/vmpeg/`, everything is 1.5's.
   - *Two faults on the way.* The first start of 1.6 in the testbed ended in "bad F-line instruction" at $72652073:
     the bytes "re s" of "videos are shown", a log line longer than its 100-byte buffer, over the return address
     (the remote control's state said so with the exception's PC). And a corner of a picture stayed on the desktop
     where the video window had been closed: HideWindow paints the uncovered desktop at once, with no update event,
     and the card drew one more picture before it was told to stop; the Play now tells the card before it hides,
     disposes or resizes the window.
   - *The network's rate, the card's numbers* (QEMU under four host cores, pinet's ring files; each stream's numbers
     are logged by the Play when it ends: `A68 Play: video: ...`). At the server's own rate (2,500 kbit/s of video
     asked at 320 x 240): a 40-second 480 x 270 film as 320 x 180 (6,392 KB, 1.28 Mbit/s for that test pattern) came
     in at 508 kbit/s on average and took 102 s; a 20-second Mandelbrot film at 320 x 240 (5,730 KB, 2.3 Mbit/s) at
     452-459 kbit/s, 102-103 s; the card held under 8 KB for most of the time it played (9.6 of 10.1 s of a sample),
     and still showed every picture (1000 of 1000, 500 of 500, none not drawn) and counted no time dry: with sound,
     the sound is the card's clock, and a stream that comes too slowly stretches the sound and the pictures together
     instead of running dry. A 64 KB TCP buffer and 16 KB receives (instead of 32 and 8) carried no more (455-555
     kbit/s), so the limit is the testbed's network, not the Play's receive chain; they went back. Hence the
     server's new `rate=` (150 to 2,500 kbit/s of video; without it the helper's arguments as before) and the Play's
     400 kbit/s at 320 x 240. With it the 40-second film, asked at 320 x 180 and 300 kbit/s (450 kbit/s with its
     sound), kept time: 28.8 s of it in about 31 s, and after a seek its last ten seconds in 11.2 s with under 8 KB in
     hand for 0.35 s of them (437 kbit/s), 250 of 250 pictures shown; played through in a later run, in 43 s (419-429
     kbit/s, 1000 of 1000 pictures); the busier Mandelbrot film at 320 x 240 and 400 kbit/s (570 kbit/s with its
     sound) still came a little slowly (7.1 s of it in 10 s). On a 1024 x 768 screen the same film came at 512
     x 288 and 768 kbit/s, more than the testbed carries again (406-458 kbit/s; 19.4 s of film in 40.5 s). Under QEMU the card decoded a 320 x 180 picture in 1.6-2.2 ms and a 320 x 240
     one in 4.4-6.4 ms, drew it in 0.5-2.2 ms at one bit, 17-77 per mille of core 1; 512 x 384 at 256 colours, 2.6-2.8
     ms to decode and 6.2-6.6 to draw, 112-114 per mille.
   - *Tested in the testbed* (screenshots in the scratchpad, `pv/log2/`, `pv/log5/`, `pv/log6/` and `pv/log7/`, not committed): a video
     row played in its window below the player window, dithered to one bit (`p2-playing.png`); pause by a click in
     the picture (the card paused at 12.5 s with 189 KB waiting) and resume; the Library brought over it, the picture
     not drawn over the Library (`p2-covered.png`), and back when uncovered; dragged by 50 x 40 pixels, the card's
     rectangle following (`p2-moved.png`); a menu held down (`p2-menu.png`); paused while covered and the last
     picture drawn again when uncovered (`p2-paused-front.png`); the end of the 40-second video and the album's
     second video after it; `play v:ID` from the server's devices interface (the SE's record with its 18th field 1,
     version 1.6, no `audio_only`) and an added song after it, which played when the video had ended; a seek from
     the server (`start=5`), the next request taken by the server's one encoder without a 503; a click at three
     quarters of the player window's progress line (`start=30`, `p5-seek.png`, Now Playing saying "Video 2 of 2 -
     MPEG-1 320x240" once the album's second video had followed); the window resized for a video of another shape;
     the screen at 1024 x 768 (`mac.screen=` and QEMU's VideoCore at that size), the picture 512 x 288 at one bit
     (`p6-playing.png`) and, after Aurora68 Depth 8, 512 x 384 in 256 colours (`p6-colour.png`); the close box (the
     picture hidden, the sound on; the next video opens the window again) and Controls > Show Video; after the fix above, the window closed three times while playing,
     nothing of the picture left on the desktop or the Library (`p7-closed1.png` to `p7-closed3.png`), and Stop
     taking the window away (`p7-stopped.png`).
     `make -C mac check`: play_core_test 205 checks on the host and 171 as a 68020 program, icy_test 94; the server's
     test 204 checks; GitHub's runner: XCTest 21 tests and the server's test (runs 45101492555 and 45101492625).
   - *Not verified:* the SE. On the SE board in MAME, item 110 found QuickTime's clock stalled over MAME's VIA; the
     card's stream channel has its own clock, but it was not tried there (one emulator at a time, and the lock was
     shared with the QuickTime MPEG-1 work). On the owner's SE: the network's rate over the Pi's Ethernet or WiFi
     (the log's "network ... kbit/s" and "under 8 KB in hand for ... ms of ... ms played" at the end of each video),
     whether 400 kbit/s keeps time and looks acceptable dithered on the 9-inch screen, the sound through HDMI or the
     jack, HDMI in colour with the window on that screen (larger pictures there: 512 x 384 below 1280 wide, 640 x
     480 above), and a long video's memory (the card's ring is 512 KB; the Play holds nothing of the video itself).
     In the testbed neither a connection lost in the middle of a video (the Play stops the card and asks again from
     the picture shown) nor a 503 from a busy encoder (asked again after a second) happened, so those two paths have
     not run; nor has the SE board's second screen (the window on HDMI beside the SE's own).

115. **Music videos linked to songs; albums in track order; Aurora68 Play 1.4 for macOS (23 November).** The owner
     tried the macOS Play 1.3 against the music server on the NAS and asked: "we need this in the artist page or
     something to make it easy to see videos - or even link them to a song to alternate". Looking at it they also
     found the album "Discovery" (Daft Punk) listed by title (Aerodynamic 2, Crescendolls 5, Digital Love 3, Face to
     Face 13...) with the right numbers beside the titles, and another album the same way (9, 25, 17, 5...).
   - *The order.* Those albums came from a downloader that names files by title alone ("Aerodynamic.flac"; the number
     only in the tags). The macOS Play shows the tracks in the order the server sends them, so the server was at fault.
     `/mac/tracks` sorted a page's rows with `rows.sort(key=lambda r: (r[1] or 999, ...) if any(x[1] for x in rows)
     else 0)`: the key looks at `rows` while `rows` is being sorted, and CPython empties a list for the length of its
     sort (any look inside it sees nothing), so `any(...)` was always false, every key 0, and the stable sort left the
     files' order, by name. With names that begin "01." the files' order is the tracks', which is why it never showed
     before. Two smaller faults beside it: the sort came after the paging (an album of more than one page would have
     been in order page by page), and disc numbers were not read. `/api/tracks` sorted correctly (its key did not look
     at the list) but by number alone. Now `Catalogue.ordered` puts each album's tracks in disc and track order (the
     disc and track tags, read with the album's first listing as before, else the numbers in the names; an album none
     of whose tracks has a number keeps its files' order) before any paging, for `/mac/tracks` in every form (the
     classic Play's too) and `/api/tracks`.
   - *Links.* A video is a song's when the two have the same artist (the video's own, from where it sits, or the one in
     front of its title; compared by the first name, so "Daft Punk, Julian Casablancas" is Daft Punk) and the same
     title from the files' names, NFKC, casefolded, punctuation as spaces, with the tags in brackets or after " - "
     left out when they only say what kind of file it is (official/music/lyric video, visualizer, audio, HD, 4K,
     1080p, remastered and a year, explicit, M/V, featured artists) and kept when they name a version (Live, Remix,
     Radio Edit, Acoustic Version). Three tries, the first that finds anything wins: whole against whole, the video's
     plain title against a song's whole, plain against plain; so a Live video goes to the Live song, else to the studio
     one, and "One More Time (Official Video)" to "One More Time (Radio Edit)" only when there is no plain "One More
     Time". A video may be of several songs (an album and its deluxe edition) and is linked to all; a song keeps one,
     its best. Names only, never tags: the links come with the catalogue at each scan (`video_links`, kept while the
     folder's signature is the same), cost no ffprobe, and do not change with what has been probed. Exposed: in
     `/api/tracks` (`"video"` on a song, `"tracks"` on each video, also in `/api/videos`), as a tenth field of a
     song's `T` record and an eighth of an album's record in `/mac/` with `full=1&videos=1` only (the macOS Play sends
     both; the classic Play neither, so its records are byte for byte what they were, which the server's test checks
     against a server with `VIDEOS=off`), in `/api/list` (`"file_videos"`, for the panel), and in the lists: an
     album's videos are its own and its songs' (from the artist's folder too), in its songs' order, each once; an
     artist's those attached to it and its songs'.
   - *The core.* `a68_track.video` (the tenth field, "" when empty or absent) and `a68_album.videos` (the eighth, 0);
     an older server's records read as none.
   - *The macOS Play 1.4.* Songs with a video have a film button (the video plays, the album's videos after it, as a
     poster's click does) and Play Video in their menu; a double click still plays the song. "Play Videos Instead of
     Songs" (Settings and the Controls menu, `@AppStorage`) replaces each song by its video, one for one, in whatever is
     played here or sent to another Mac (an album or artist played whole is then sent as its tracks rather than
     `f:FOLDER`); Live keeps the songs, since the SE hears it. The bar says "Music video". An artist's page starts with
     its videos as a row of posters that scrolls sideways, with See All for the grid; artists and album tiles with
     videos have a film mark; Videos in the sidebar lists every video by artist (`/mac/videos`), filtered by the search
     field. The web panel marks songs with a video (a film frame that opens it as the poster does).
   - *Tests.* The server's test builds its own library (`links_check`): six FLACs of *Discovery* named by title with
     their numbers in the tags, read in pages of four in both forms and as JSON; two discs in one folder; an official
     video and a Live video in the artist's folder, an "(Official Music Video) [HD]" and a "(Visualizer)" in its
     Videos folder, a deluxe edition and a live album, another artist's video of the same title; the keys of a dozen
     titles; 218 checks (0 failed), here and on GitHub's runner (run 45121946040). `make -C mac check`: play_core_test 212 checks on
     the host and 175 as a 68020 program (the new fields present, empty and absent, and the real server's answers:
     "Closing Time (Video)" is Closing Time's). GitHub's runner: XCTest 24 tests (21 before) and the app built, run 45121946107.
   - *Not verified:* the app's screens. Swift is compiled and tested only by the workflow, so the new pages, the film
     buttons, the row of posters, the toggle in the Controls menu and in Settings have been compiled, not seen; nor
     have the links been tried on the owner's library (which names its videos however its sources do: a name the
     rules above do not foresee stays unlinked, and is still listed with its artist and album as before).

116. **Aurora68 Video on the real SE: "no MPEG-1 video found at the start of the stream" (23 November).** The owner's
   first try on the SE with the test14 image: Aurora68 Video opened *Colour Bars SE.mpg* and at once said "no MPEG-1
   video found at the start of the stream", with nothing drawn. The film on the image was byte for byte the one made
   with FFmpeg, and pl_mpeg on the host found its headers in the first 4 KB, so the card never got the bytes.
   - *Cause.* Aurora68 Video reads a film straight into the card's ring (a PBRead whose buffer is the ring's address,
     item 112). On the SE the System disk is the card's image, served by the PiDisk driver, whose reads the mailbox
     copies on the Pi side through `mac_page()` (psmac_mbox.c). That function served Mac RAM, the slot-9 window and the
     screens, not the video card's window at $FC000000 (or its 24-bit form $FCC00000): every read into the ring failed
     with a bad address, the program took the error for the end of the file and sent end of stream (Control 114) with
     no byte delivered, and the card's probe saw a finished stream without headers. The solo testbed of items 112-114
     had played films because its disk is the emulated SCSI drive (`mac.scsi0=`), whose bytes the 68k moves itself.
   - *Fix.* `psmac_mmu_video_phys()` (psmac_mmu.c) gives the card window's Pi address for either form, and `mac_page()`
     serves it, so disk (and USB stick) reads may land in the ring.
   - *Test.* The solo board with the test14 image on SCSI and a 4 MB PiDisk volume (`mac.disk0=`) holding the film,
     opened in Aurora68 Video through the Agent: with the previous kernel the same message as on the SE; with the
     fix, "stream 1: MPEG-1 512x342 at 25.00 frames a second" and "played to the end, 9.9 s: 250 pictures decoded,
     250 shown, 0 not drawn, 0 times dry".

117. **The owner's music videos: "Albums/videos", catalogue numbers (23 November).** The owner's downloader keeps every
   video in one folder beside the artist folders, `Albums/videos/The Warning - Bite My Tongue [555225235].mp4`, some
   twice under two numbers. The macOS Play 1.4 listed them under one artist and linked none to its song. Copied on the
   host (the same layout, tones and FFmpeg's test picture): the folder `Albums/videos` is no album's and no artist's, so
   the rule of item 109 made its name's folder ("Albums") the artist of every video; and the number stayed in the title
   ("Bite My Tongue [555225235]"), which matched no song and made two downloads of one video two videos.
   - *Fix* (aurora68_music_server.py): `video_stem()` leaves out a catalogue number at the end of a video's name (five or
     more digits in brackets, or an 11-character id with a digit, '_' or '-': "(Live)", "[HD]", "(2019)" and
     "(Instrumental)" stay); in a folder that is no album's or artist's the file's own "Artist - " comes before the
     folder's name; copies of a video are compared without the number.
   - *Test:* `downloads_check` in test_server.py (the owner's layout with an unfinished `tmp...` folder): the artist from
     the name, the number gone, one of the two downloads kept, each linked to its song; 219 checks, 0 failed.
118. **Setup and Recovery as an access point: set up with nothing but a phone (23 November).** The owner: "for the
   early startup option, is there a way we can trigger the Pi going into an AP mode so we can connect to it for initial
   setup or later rescue. Have it broadcast its own SSID which we can connect to with instructions on the screen", and
   "This would not be the default but would need to use the programmer's buttons." Item 106 had left the access point
   out: Alice68's WiFi code drives the firmware as a station only, the IP stack had no DHCP server, and the testbed's
   simulated radio had no access point to try anything against.
   - *The gesture.* On the recovery screen, **the interrupt button held for two seconds**, after it has been seen let
     go for a second. Recovery already reads the button: phase 2 looks at the wire's level (bit 2) as the 68k would
     be released, and the service loop's poll keeps that level fresh while no Mac runs, so the recovery screen can
     read it too (`switch_poll`, psmac_recovery.c). The alternatives were weighed: "the button pressed twice to
     enter" would have to be timed at power-on, before any screen is up to say what is happening; a single press on
     the recovery screen is one glitch on /IPL2 away from happening by itself. Two seconds held is far longer than a
     glitch (milliseconds) or the press that gives a running Mac its NMI, it means nothing else on this screen, the
     screen counts it down ("Keep holding the interrupt button: the access point starts in 1 s"), and because the
     button must first be let go, a finger still on it from switching on (the switch's own way into recovery) does
     not start it. The recovery screen says it on the boards that have the button: "Hold the interrupt button 2 s: a
     WiFi network of the Pi's own for a phone". The same is in the keyboard menu (an eleventh item, "Start an access
     point"), and `recovery.ap=on` in cmdline.txt makes a recovery start that goes straight to it, for the bench.
     Nothing starts it otherwise: not the boot counter, not a missing WiFi setting. The kernel's log line for the
     button says "pressed (Setup and Recovery: no Mac runs ...)" in recovery instead of "an NMI for the Mac".
   - *The firmware's part* (`alice_net.c`, under `#ifdef PSMAC`; `src/alice/wifi/fmac_ap.c` and `.h`, new, Aurora68's
     own and GPL-2.0-only like the code around it). A command for unit 0, `AN_CMD_AP` (13) with `struct an_ap` (name,
     passphrase, country, channel, flags), added to alice_net.h without moving an offset (`make -C mac check`). The
     firmware's SoftAP is set up in the order of Linux brcmfmac's `brcmf_cfg80211_start_ap` for one interface with
     the firmware as authenticator, read from cfg80211.c and written here from that reading, built as a list of steps
     (`fm_ap_steps`) that the driver sends, the testbed's radio checks and the host test reads: the event mask with an
     access point's events (a station associated, left); `sup_wpa` 0, `mpc` 0 (minimum power consumption would switch
     the radio off with no association of its own), `apsta` 0; `WLC_DOWN`; the country; `WLC_SET_BCNPRD` 100,
     `WLC_SET_DTIMPRD` 2; `WLC_SET_INFRA` 1; `WLC_SET_AP` 1; `chanspec` (0x1006 for channel 6 in the 802.11ac encoding,
     0x2b06 in the older 802.11n one, chosen by `WLC_GET_VERSION` as Linux does); `WLC_UP`; for WPA2
     `WLC_SET_WSEC_PMK` with the 32-byte key (PBKDF2 of the passphrase and the SSID, `key_len` 32, `flags` 0, as
     `brcmf_set_pmk`), `auth` 0, `wsec` AES, `wpa_auth` WPA2_AUTH_PSK, `mfp` 0; for an open network `wsec` 0 and
     `wpa_auth` 0; `WLC_SET_SSID` with join parameters that hold only the SSID; `closednet` 0. Two fall-backs Linux does
     not need but a firmware nobody here has seen might: `WLC_SET_CHANNEL` with the plain number when `chanspec` is
     refused, and the key as a passphrase (`flags` 1) when the binary key is. Every step is logged (`[WIFI] access
     point: WLC_SET_AP 1 ok (the access point role)`; the key's bytes never). Refusals of the event mask, `sup_wpa`, `mpc`, `apsta`,
     the country, the beacon and DTIM periods, `auth`, `mfp` and `closednet` are logged and passed over, as Linux
     passes over most of them; the first refusal of any other step stops the sequence and becomes the unit's message,
     which the recovery screen shows: "the WiFi chip refused AP mode: WLC_SET_AP error -23" (an answer that never came
     reads "no answer from the chip"). After `WLC_SET_SSID` the driver waits up to three seconds for `E_LINK` or
     `E_SET_SSID`'s status and logs which came, or that neither did; the first sixty events of an access point are
     logged in full (type, status, reason, flags; no addresses: they are the guests'), so the first try on a real chip
     shows what it sends. Then the unit is "connected" with the access point's own name, channel and security and the
     link up, and associations and departures change its message ("1 device joined"). `JOIN` and `DISCONNECT` end the
     access point (down, `WLC_SET_AP` 0, infrastructure, up); a chip that is lost and started again (the driver's five
     retries) starts the access point again.
   - *WPA2 or open.* With WPA2 the 4-way handshake runs in the firmware (Linux offers its access point offload,
     `NL80211_EXT_FEATURE_4WAY_HANDSHAKE_AP_PSK`, only with `BRCMF_FEAT_FWAUTH`, which it reads as `idauth` in the
     firmware's `cap` list). The driver reads the same list, already logged at every start ("firmware features: ..."):
     with `idauth`, WPA2-PSK with AES; without it, an open network, said on the screen ("no password: this WiFi
     firmware cannot do WPA2 as an access point; the PIN guards the page") and in the log, and every request but the
     page still needs the PIN. Doing the handshake in the kernel instead (an authenticator of its own: the PTK, the
     MIC, AES key wrap for the group key, the keys installed with `wsec_key`) was considered and left for a change of
     its own, if a real Pi 3's firmware turns out to lack `idauth`. `recovery.apsec=open` asks for an open network,
     `recovery.apsec=wpa2` for WPA2 even without `idauth` (an experiment: phones would associate and wait for a
     handshake that never comes). The password is ten characters from the 31 that cannot be misread on a one-bit
     screen (no 0/o, 1/l/i), taken from SHA-1 of sixteen words of the BCM2835's random generator and the counters it
     is mixed with (about 50 bits, for a network that lives for one start, beside the PIN); it is drawn on the
     screens only, never logged, never served by the page or the state.
   - *The network* (`psmac_ip.c`; `psmac_apnet.c` and `.h`, new, portable C). `psmac_ip_ap` gives the WiFi the fixed
     address 192.168.4.1/24, uses the WiFi alone (the page is served on the access point; a cable in the wired port
     is left alone meanwhile), runs no DHCP client, and serves the guests: a DHCP server with sixteen leases,
     192.168.4.10 to .25, ten minutes, keyed by the hardware address (a phone that comes back gets its address
     again), the Pi as router and DNS server, a NAK at once for a request of another network's address (a phone last
     on a home network asks for that first), RELEASE, DECLINE and INFORM; and a DNS answerer that gives every name's A
     record as 192.168.4.1 for ten seconds and answers AAAA and the rest with no records, from the address the query
     was sent to (a phone set to its own DNS server sends it here through the "router"). Phones check a new network
     by fetching a known page (`generate_204`, `hotspot-detect.html`); with every name leading to the Pi that fetch
     reaches the recovery page's server, which answers any GET outside `/r/` with a 302 to `http://192.168.4.1/`, the
     captive portal that phones then offer as "Sign in to network". Replies still go back to the Ethernet address the
     request came from, so nothing changed for ARP. The heartbeat's `[REMOTE]` lines gain the access point's counts.
     When the access point does not start, `psmac_ip_ap_off` puts the links back and the saved WiFi (cmdline.txt's,
     or this start's options) is joined again, so a refusal costs nothing but the attempt.
   - *The screens.* A page of its own for the access point, written for 64 columns and 21 rows: "On a phone or
     laptop, join the WiFi network", the name in large letters, "with the password (WPA2)", the password in large
     letters, "then open http://192.168.4.1/ and give the PIN", the PIN, the devices with an address, the last action,
     "To leave: Restart on the page, or press the reset button." The name is `Aurora68-` and the radio's MAC address'
     last two bytes in hex (the testbed's simulated radio, a locally administered address, gives `Aurora68-4946`).
     While it starts: "Starting the access point ...", how it was asked for and the PIN; when it failed, the normal
     recovery page with "The access point did not start: <the chip's refusal>". The screen's lines were cut at 80
     characters before the 64-column wrap of item 106 ever saw them, which cut the end off a long refusal; they now
     hold two screen lines' worth.
   - *The page* (tools/recovery/page.html, psmac_recovery_page.h made by mkpage.py). The state has an `ap` block
     (state, name, security, channel, address, the guests with a lease, how it was asked for, the error; never the
     password); the Overview shows it as a card; the WiFi tab, while the access point runs, hides "Test join now" (a
     test join would end the network the phone is on; the API answers it with 409) and offers **Save and restart to
     join this network**, which saves the settings and restarts normally. "Restart normally" takes `recovery.ap` out
     of cmdline.txt as it does `mac.recovery=1`.
   - *Leaving.* Restart on the page, or the programmer's **reset button**: on the SE the PiStorm sees the 68000's
     reset line (`psmac_gpio_reset_asserted`), which until now nothing used in a running start; in a recovery start a
     press (the line low for a tenth of a second, armed once it has been free for three seconds, long after the
     Mac's own power-on reset) restarts the Pi by the watchdog. The access point is never kept: nothing of it is
     written to the card, and the next start is as cmdline.txt says.
   - *A bug found on the way.* Timestamps kept as `t | 1`, so that 0 could mean "none", are one more than `t` when `t`
     is even, and `now - x` in the same millisecond is then 4294967295: the first gesture test armed the button at
     once and took the power-on hold of the testbed's switch for the gesture, the very case the arming is there to
     refuse. They are `t ? t : 1` now, and so is item 106's Esc watch, which had the same flaw: an Esc whose poll came
     in the millisecond it was pressed would have counted as held for a second.
   - *Tested on the host* (`tools/apnet_test.sh`, run by `make -C mac check`: 66 checks): DHCP DISCOVER, OFFER (to the
     client's own hardware address, or broadcast when it asks), REQUEST and ACK, the same address for a client that
     comes back, a second client, a REQUEST naming another server (no answer, the offer freed), another network's
     address and another client's (NAK, broadcast), INIT-REBOOT into a free address after the Pi restarted, renewal
     to the client's own address, RELEASE, INFORM, sixteen leases and no seventeenth, an unused offer free again after
     a minute, malformed messages ignored; DNS A (one record, id kept, authoritative, TTL 10), AAAA (none), ANY,
     answers, two questions, a compressed name and a cut query refused; the WPA key against IEEE 802.11i's test vector
     ("password", "IEEE"); the WPA2 and the open sequences step by step against Linux's order with the values that
     matter (WLC_SET_AP 1, chanspec 0x1006 or 0x2b06, wsec AES, wpa_auth 0x80, the PMK's 132 bytes, WLC_SET_SSID's 52
     with a zero BSSID); a refused WLC_SET_AP stopping with "WLC_SET_AP error -23", a refused chanspec falling back to
     WLC_SET_CHANNEL, a refused binary key to the passphrase, a refused mpc passed over; `idauth` as a whole word only.
   - *Tested in the testbed* (QEMU solo board, a 128 MB FAT32 card image, the simulated radio extended for
     `AN_CMD_AP`: it runs the very step list against a model of the firmware, the role and infrastructure only while
     down, the key only while up as an access point, the SSID last and with the key when WPA2 is asked for, answering
     with Broadcom's error numbers; `tools/pinet.py` with `PINET_APCLIENT=1` as a phone that joined: DHCP client, DNS
     queries, then the page through `PINET_KERNEL`). `mac.recovery=1 mac.switchsim=ap` (the testbed's switch: held at
     power-on, let go, held again 12 s later) with the radio joined to its network: the screen's hint, "Keep holding
     the interrupt button: the access point starts in 1 s" at the hold, the access point two seconds later, all
     nineteen steps accepted, up 1.5 s later; the phone was offered and given 192.168.4.10 with router and DNS
     192.168.4.1 and a 600 s lease; `connectivitycheck.gstatic.com` and `aurora68.local` answered 192.168.4.1,
     `captive.apple.com` AAAA no records; the page over the access point byte for byte tools/recovery/page.html
     (39,849 bytes); `/generate_204` and `/hotspot-detect.html` 302 to `http://192.168.4.1/`; 401 without the PIN; a
     test join 409; a scan in access point mode listed the four networks and the access point stayed up; a save wrote
     `wifi.ssid` and `wifi.psk` beside the line's other words with cmdline.bak; "restart normally" restarted the Pi by
     the watchdog. `recovery.ap=on mac.wifisimap=noidauth`: an open network, said on both screens. `recovery.ap=on
     mac.wifisimap=refuse:WLC_SET_AP`: "the WiFi chip refused AP mode: WLC_SET_AP error -23" on the screens, the links
     back, the radio joined its network again and DHCP gave the kernel its usual address there. The keyboard menu on
     QEMU's USB keyboard (Return, Up to the last item, Return) started it; `mac.resetsim=40`, the testbed's reset
     button, restarted the Pi ("the reset button: the Pi restarts (the access point is not kept)"). The page's script
     was run under Node against a stub of the page and the state recorded in the first run: the Overview's card, the
     WiFi tab's buttons in and out of access point mode, save then restart in that order. Headless Chrome would not
     start in this environment (no GPU, no D-Bus), so the page itself was not photographed. Screenshots, from the
     testbed: `docs/img/recovery-ap-se.png` (the compact Mac's screen, photographed through `/r/screen.pbm` with the
     testbed's `mac.recoveryscreen=1`), `recovery-ap-hdmi.png`, `recovery-ap-hold-hdmi.png` (the countdown),
     `recovery-ap-open-se.png`, `recovery-ap-refused-se.png`.
   - *Not verified until the owner tries a real Pi.* Everything the firmware does: whether the Pi 3B's BCM43430
     firmware takes this sequence (each step's answer is in the log), which of `E_LINK` and `E_SET_SSID` it sends,
     whether its `cap` list has `idauth`, and so whether the network is WPA2 or open; whether a phone joins it and
     finishes WPA2's handshake; the channel's encoding (`WLC_GET_VERSION`'s value is logged); a real phone's sign-in
     page (Android, iOS) and its DNS behaviour; the interrupt button's level on the recovery screen with the SE's real
     wire (the service loop's poll is what keeps it fresh; the testbed's switch is simulated); the reset button's line
     reaching the Pi in a recovery start (if it does not, power off and on: the access point is not kept either way).
     If the screen says "the WiFi chip refused AP mode: <step> error <n>", that line and the `[WIFI] access point:`
     lines of the log are what is needed to fix it.

119. **The access point on the owner's Pi: "Done" after the PIN (23 November).** The first try on real hardware worked:
   the Pi 3B's chip took the access point's sequence (open, as its firmware lacks `idauth`), a Mac joined
   `Aurora68-...`, macOS opened the page in its "Join Network" sheet, and the PIN was accepted. But the sheet kept
   its **Cancel** button, and Cancel leaves the network. A Mac, an iPhone or an Android phone calls a network signed
   in when its own check page (`hotspot-detect.html`, `generate_204`, `connecttest.txt` ...) answers as on the internet,
   and every check was still redirected to the page.
   - *Fix.* A device that has given the right PIN (any `/r/` request with it, in AP mode) is remembered by its address
     (16 at most, forgotten at restart); its checks then get the answers they expect (Apple's "Success" page, an empty
     204, Microsoft's and Firefox's and NetworkManager's texts), others' are still sent to the page. The page reloads
     itself once after the first state answer in AP mode (sessionStorage keeps the PIN), which makes the sheet check
     again: its button becomes **Done**, the device stays joined and the home page (Overview) shows.
   - *Not verified here:* the emulator was busy with another run; the owner's Mac is the test.
   - *The owner's second try:* Done came, but pressing it showed the home page in the sheet for a moment, and the setup
     belongs in the browser. Now the checks' redirect goes to `/?signin=1`, which the page takes for the sign-in sheet: it
     asks for the PIN, signs the device in, goes to `/?signin=2` (the sheet checks again: Done) and shows only a short
     "Connected" card ("press Done, then open http://192.168.4.1/ in your browser"), never the setup tabs. A browser opened
     at `http://192.168.4.1/` gets the whole page as before.
   - *Third try:* the owner wanted Done to open the page in the browser without the PIN again. Done is the system's
     button and runs no page code, and the sheet's and the browser's storage are separate. So the Connected card's main
     button opens `http://192.168.4.1/#pin=NNNN` in a new window (the sheet hands such links to the browser on a Mac),
     which the page reads into its own storage and drops from the address; then Done closes the sheet. Typing the
     address by hand still asks for the PIN: trusting a device by its address alone would open the setup to anyone on
     an open access point who borrows that address.

120. **The classic Aurora68 Play 1.7: parity with the macOS Play 1.5, and the music server found by itself (23
   November).** The owner: "lets get the classic mac version up to parity. Also have it automatically discover server
   hosts". docs/09 "Aurora68 Play: classic and macOS" has the table: every feature of the macOS Play 1.5's README, and
   for each whether the classic Play had it, has it now or leaves it out, and why.
   - *What it had.* More than its menus suggested: the library, covers, Find and typing to select, a gapless queue,
     Shuffle and Repeat, seeking, Listen Live, the radio, new albums without a restart, a device that others send to and
     that shows videos (1.6), Connect By, and the server's own order of an album's tracks (it never sorted them, so
     item 115's fix reached it unchanged).
   - *Finding the server.* `discover_start` and `discover_poll` (fetch.c) existed, but the probe ran only when the
     Library window was shown with no server remembered, and stopped at the first answer. Now it runs at the start when
     no server is remembered (the window shown or not), and when the remembered one does not answer (after the other
     addresses its last answer named); the address stays in the preferences meanwhile. Every answer within a second of
     the first is kept, each server (the address it answered from and its port) once; the one chosen before is taken
     by its name (kept in the preferences' new tail, so a new address does not matter), or the only one; with several
     and none chosen, the Library window names them and Library > Servers lists them. The old `discover_stop` waited
     for an outstanding two-second read with the event loop held (up to four seconds); the read now times out after a
     second and the stream is released only when no read is out.
   - *Links, in Mac Roman.* The links of item 115 come only with `full=1&videos=1`. The core reads every record by its
     fields, and `full=1` changes nothing else of the classic Play's reading but the length of the records (paths and
     folders), so the classic Play now asks an artist's albums and an album's tracks with both, still in Mac Roman: a
     row keeps the song's video (`a68_row.video`, new) and the album's count (`a68_row.videos`, now set for albums too).
     An older server answers `full=1` with its longer records without the fields, read as no links; a server older than
     `full=1` passes over the parameter. A list that no longer fits the 48 KB answer buffer with the paths (a box set
     of some 200 songs) is asked again without them (`fetch.too_long`). The other requests (artists, a search, the
     device's) are as before. Two views of videos alone joined the core: `A68_V_VIDEOS` (`/mac/videos`, every video, the
     server's order by artist) and `A68_V_ARTVIDEOS` (an artist's).
   - *Play Videos Instead of Songs* replaces a song by its video when the queue is made (`row_item`, `to_video`), from
     the list's own `V` rows (an album lists its songs' videos, item 115) or, for a queue fetched for an artist or for
     Play Next and Add to Queue, from the `V` records of that answer; one for one, so the place chosen is the place
     played. Only with the card and a server that makes MPEG-1: otherwise the songs play.
   - *The video window's sizes.* The card scales a picture to the rectangle it is given (nearest pixel), so a larger
     window costs the network nothing: Normal Size, Double Size, Fill Screen (Command-1, 2, 3) and the zoom box
     (window kind 12, no grow box) toggling Normal and Fill Screen, the size kept for the next video.
   - *The menus on the SE's screen.* The Library menu would have had 22 lines (352 pixels of 342): Previous and Next
     went to the Controls menu, Connect to Server... into the new Servers submenu; it has 19 (304 pixels).
   - *The preferences' tail.* An older Play reads `sizeof` its record and checks the count it got, so the record could
     not grow; the tail (the server's name, Play Videos Instead of Songs, the window's size, marked `PL17`) follows the
     1.3 record in the same version-3 file: 1.6 reads the file as before, and 1.7 reads a 1.6 file without a tail.
   - *Left out, with reasons in the table:* "Play on" another player (the SE is the one others send to), posters (a
     picture fetched over MacTCP for each, little to see at 32 pixels and one bit), filtering at each keystroke, Live's
     queue and listeners, Control Center and media keys.
   - *Tests.* `make -C mac check`: play_core_test 221 checks on the host (9 new: a song's video in its row present, empty
     and absent, an album's count, every video and an artist's as rows and their requests, and on the real server's
     answers in Mac Roman with `full=1&videos=1`: "Closing Time" names its video, which is among the album's rows) and 179
     as a 68020 program (175 before); the server's test unchanged and green (219); GitHub's runner: the macOS Play built and its XCTest
     green with the changed core (run 45128624449), the server's workflow too (45128624433). In the testbed (the solo
     board, System 7.1 with Riptide, a copy of the test14 image, the k46 kernel; two servers on the host, "Test Library"
     and "Second Server", their TCP ports forwarded by pinet and the probe relayed to both: `PINET_UDP` now takes several
     destinations, `8070=127.0.0.1:18570+127.0.0.1:18571`): the four discovery cases of docs/09 (no preferences with one
     server and with two, Search Again with two, a remembered server stopped), the links, Play Video, Play Videos Instead
     of Songs, Videos, Up Next, Play Next, Add to Queue, Repeat One, the three sizes and the zoom box on 640 x 480 and on
     512 x 342 (`mac.screen=512x342` with `psmac-512x342.declrom`; the 512 x 342 declaration ROM alone left the solo
     board's screen at 640 x 480), and the server from before item 115. Riptide refused both broadcasts (error -23033) and
     the multicast probe was answered, as in item 107. Screenshots: `docs/img/system71-play17-two-servers.png`,
     `system71-512x342-play17-film-marks.png`, `-servers.png`, `-fill-screen.png`; the rest stay in the scratchpad.
   - *Found in the testbed and fixed:* a song put in with Play Next or Add to Queue after the last song's stream had come
     whole was never played (radio.c asks for the next stream only while one is coming; at the queue's end lib_poll moved
     on only into a video): what follows now starts as a stream of its own. The Library window took a place kept from a
     640 x 480 screen on the 512 x 342 one by its left end alone (1.2's rule; the player window's checks both ends): it
     now checks both ends and the height. The card drew the video over Standard File's dialog (1.6): File > Open... holds
     the picture now (not tried).
   - *Seen once, not explained:* in the first session the Mac stopped 4 seconds into the second video of a queue, with no
     interrupt taken any more, the 68k in the ROM's level-2 handler ($40806EAA) and in system-heap code at $9AC98 (the
     network's interrupt path), and the kernel logging "slot-9 interrupt not serviced in 500 ms: network board flag
     cleared". The Play's code had not changed there; after a restart nine more video streams, five of them following a
     video, ran without it. Worth watching for on the SE.
   - *Not verified:* the SE (and MAME's SE board); Apple's MacTCP, which sends the broadcasts; servers on two machines; the
     fallback without the links for a very long album; the Standard File hold.

121. **Videos whose folder names nobody (23 November).** On the SE, the classic Play 1.7's Videos list showed a group with
   no artist: The Warning's and Daft Punk's videos under "_", as the macOS Play had shown earlier ("_ — Bite My
   Tongue"). A downloader writes "_" where it has no artist or album, as a folder (`Albums/_/Kerosene.mp4`) or in front
   of a name (`_ - Kerosene.mp4`), and the server took that for the artist.
   - *Fix* (aurora68_music_server.py): `no_name()` (no letter or digit, or "Unknown Artist") marks such a folder or
     "Artist - " as nobody's. Such a video's artist is then the file's own artist tag (ffprobe now reads the format's
     artist and title tags with the rest; the cache's older entries are probed once more), else the one artist who has a
     song of that title, else the library's name; "_ - " is taken off the title.
   - *Test:* `downloads_check` with `Albums/_/A Tagged Clip.mp4` (artist tag) and `Albums/_/Bloodsport (Live) [...].mp4`
     (The Warning's, by the song): 219 checks, 0 failed.

122. **Setup and Recovery: every option, a Diagnostics tab, one-shot debug starts and a report bundle (23 November).**
   The owner: "do we have all the debug options in there for Mac, Mac Plus etc. Can we trigger a debug run directly in
   there for this and other platforms? With a report in the Web GUI?" The Options tab knew sixteen options: a list in
   the page's script, a second list of allowed values in psmac_recovery.c, and a third (the page's OB map) of the boards
   that use seven of them. The kernel reads more than a hundred (`psmac_option`, `find_token` and `psmac_bootarg_val`
   across src/psmac and src/alice), and the bus check of item 108 could only be had by editing cmdline.txt.
   - *One table* (`psmac_diag.c` and `.h`, new, portable C99): every option a user or a tester sets, 86 of them, each
     with its group (Machine, Display, Sound, Storage, Network, Video card, Debug), the boards that use it (se, plus,
     512ke, 512k, 128k, solo, and the testbed's IIci when no mac.board is given), its values and a line of plain
     English. Values are alternatives of words or small patterns (`#` digits, `%` hex digits, `*` any text, the rest
     literal: `#x#` a screen size, `%,#|%` mac.peek's address and length, `#|#,*` mac.setrace's count and chip), so the
     validator (`pdg_value_ok`) accepts exactly what the page shows, and its refusal names them ("mac.fpu: fast is not
     one of exact|on|double|none"). The page no longer carries a list: `GET /r/options` sends the table (`defs`,
     `groups`) with the line's values and the options set that the board does not use, and the page draws the groups
     from it, a menu where an option takes words, a field with an example where it takes a number or a name, a write-only
     field for the secrets; choosing the board hides the options it does not use, as the OB map did, now for all of
     them. Per board on the Options tab (the WiFi tab's three left out): the SE 71 (Machine 11, Display 8, Sound 6,
     Storage 10, Network 18, Video card 2, Debug 16), the Plus 76 (15, 8, 6, 8, 18, 2, 19), the 512Ke, 512K and 128K 73
     each (14, 8, 6, 7, 18, 2, 18), the solo board 59 (11, 5, 4, 8, 18, 2, 11), the IIci 58. The SE has its SCSI options
     and the speaker's, the Plus family its mouse, keyboard and ADB options, all five the bus check, the JTAG switch and
     the screen check; the solo board has its own traces and neither. The testbed's options (mac.remotefile, mac.wifisim,
     mac.switchsim, mac.hdmisim, mac.resetsim, mac.recoverypin, mac.recoveryscreen, mac.edidtest, mac.cardearly,
     mac.busfault and the rest: README's table marks each "testbed only", and the rows the table lacked were added) are
     not offered; an edit that names one is written as it is, like any word the page does not know.
   - *Run now* (the Diagnostics tab, between Options and Display; its swatch the bus check's black-and-white page).
     The **bus check** (item 108) runs on the service core, which owns the transport: core 3 asks
     (`psmac_buscheck_request`), the service core's loop runs `psmac_buscheck_run` at its next turn, and each test's
     name (a new `stage` callback in `struct bc_bus`, called by `bc_run` before each of its seven tests) and then each
     line of the report go into a list core 3 reads with acquire, so `GET /r/diag?from=N` gives the page the lines after
     N as they come. The check draws its page on the compact Mac's screen as before; recovery stops drawing there from
     the check's start, then marks the same page (`psmac_buscheck_render`, the check's drawing into a caller's buffer)
     through `psmac_se_mark`, so the row sender and the check agree, and puts the lines on HDMI with
     `psmac_console_page` and a last line with the PIN. The report holds both screens, drawn again every ten seconds,
     until "Give the screens back to Setup and Recovery" (`POST /r/diag/screen`) or any key. Recovery writes
     `buscheck.txt` itself (`psmac_card_rec_put`, the whole text): in a recovery start the card writer's queue of small
     files is never served, and `psmac_card_put_file` would have left `psmac_card_idle` false, holding every restart for
     ten seconds. Where it does not run, the check's own refusal is the answer (422) and the row says it: the solo board
     "has no Macintosh logic board behind the Pi", the bridge "is the testbed's bridge, not a PiStorm", with a "Run over
     the bridge (testbed)" button (`force=1`) that only the bridge ever shows. In a recovery start `mac.buscheck=1` no
     longer holds the board at the start (`psmac_buscheck_boot` says the tab runs it), and `psmac_buscheck_will_hold`
     is false in recovery. The RAM size probe is the check's own address test ("the board has 512 KB, not the 4096 KB
     assumed"). The **card read test** runs here on core 3, a 32 KB read per turn of the largest file on the card (16 MB
     at most), timing only the reads: speed, the first and the slowest read, read errors and a verdict (GOOD from 4 MB/s,
     SLOW from 1 MB/s with the time a 20 MB disk image takes to load, VERY SLOW below, FAIL on a read error), written to
     `cardcheck.txt`. The **CPLD's usercode** is shown as read at the start (item 108's JTAG read) and read again on the
     service core (`psmac_gpio_jtag`, the same routine, between its turns), only over the PiStorm's GPIO and not with
     `mac.jtag=off`. The EDID stays on the Display tab, linked from the list.
   - *Run on the next start: a one-shot debug start.* The tab ticks debug options (those marked `PDG_F_ONCE`, for the
     board: mac.logsave, mac.synclog, mac.audiotest, mac.screencheck, mac.console, mac.buscheck, mac.vframelog, the
     SCSI, chip, ADB, keyboard and bus traces, mac.buswait, mac.peek, mac.pcwatch, mac.pctrail, mac.watchtraps; ten on
     the solo board, fifteen on the SE, seventeen on the Plus) and writes them as one line to `debug-once.txt` in the
     card's root (`POST /r/diag/once`, checked by `pdg_once_check`: key=value words of those options only). At the next
     start `psmac_recovery_once_early`, the first thing `psmac_setup_memory` does, before `psmac_read_options` and any
     other reader of the boot arguments, mounts the card (`psmac_card_early`, the container's or `mac.cardearly`'s rule),
     reads the file, renames it `debug-once.old` at once (`psmac_card_once_take`, core 0, the recovery's own rename under
     the card's lock) and merges its words into the device tree's `bootargs` (`pdg_once_merge`: a key already there is
     replaced in place, a new one goes at the end, so every `psmac_option` and `find_token` sees it; words that do not
     check are left out and named). So it happens once whatever that start does: a start that hangs is followed by a
     normal one, which the boot counter counts as before. A start that is going to be a recovery start (mac.recovery=1,
     recovery.ap, recovery.txt, the counter at its limit) leaves the file armed; one that becomes recovery only at the
     programmer's switch (phase 2, after the arguments were read) has it renamed back by `card_first_look`. A card that
     cannot be written (`mac.card=ro`) does not use it, since it could not be taken away. The Overview shows an armed one
     with its words, **Restart normally to run it** and **Cancel it** (`?cancel=1` deletes the file); the recovery screen
     says so in a line; the tab also shows what this start used and the last one (`debug-once.old`).
   - *Reports.* `GET /r/reports` lists `buscheck.txt`, `cardcheck.txt`, `aurora68.log`, `debug-once.old` and any other
     `.log` in the root with its size and a verdict line taken from it: the bus check's SUMMARY bar's word and the
     summary's first sentence, the card test's Verdict line, a log's first line and its count of `[CRASH]` lines. View
     shows it in the page, Get downloads it. The Pi has no clock and the kernel writes a fixed date, so the time is shown
     only for files a computer wrote (`rec_ent` gained the entry's write date and time); "this start" marks a report
     the tab wrote now. The list is made in two steps, the root's walk first and the reads after it: the first version
     read each report from inside the walk's callback, which holds the card's lock, and core 3 hung on its own lock
     (the testbed's first run: the service loop's watch said "no turn for 42 s: it is in recovery").
   - *The report bundle* (`GET /r/bundle`, `aurora68-report.txt`): the machine (board and model, the kernel's git hash
     and build time, the CPLD's usercode or why there is none, the bus, the Mac's memory and the logic board's own, the
     card, why this is a recovery start and the boot counter, the network, the one-shot debug start armed and last used,
     the boot arguments in effect, cmdline.txt, and the options set there that the board does not use), this start's bus
     check and card test, `buscheck.txt`, `cardcheck.txt`, the last start's `aurora68.log` and this start's log, made in a
     256 KB buffer and then scrubbed (`pdg_scrub`) into a second: the value of every key whose last dotted part is psk,
     pass, password, passphrase, key, secret, token or pin (`mac.recoverypin`), the password part of `mac.wifisim` and
     the key part of `bt.dev`, become "(hidden)", and so does every literal occurrence of the secrets this start knows
     (the WiFi password and the remote's token from the boot arguments and cmdline.txt, the simulated radio's password,
     the access point's password), wherever a log repeats one. The PIN, four digits, is hidden where a key names it and
     nowhere else, since four digits occur in any log.
   - *Host test* (`tools/diag_test.c` and `diag_test.sh`, in `make -C mac check`: 4,344 checks): every option's every
     word accepted in either case and its example accepted, nonsense refused, a group, boards and text, no key twice,
     thirty-two testbed options absent; the patterns (sizes, hex, mac.setrace, remote.ip, remote.mac, a name with a
     space but no quote, the channel 1 to 13); the boards each option must and must not show on; the one-shot words
     (allowed; a non-debug option, a bare word, a bad value, two lines, nothing, a secret refused); the merge (replaced
     in place with the spacing kept, new ones at the end, a bad word skipped and named, the last of a key winning, too
     small an output refused, into empty arguments); the scrub (each kind of secret in its place, literal copies,
     quoted values, the PIN only after its key, the rest untouched, the buffer's end). `mkpage.py --check` now fails
     the check when psmac_recovery_page.h is not what page.html makes.
   - *Tested in the testbed.* QEMU's solo board (a 128 MB FAT32 card image with 1 KB clusters, `CARD=` and
     `mac.cardearly=1`, pinet on the wired port, `mac.recovery=1`, `mac.recoverypin=` for the scripts; the card's
     cmdline.txt and the kernel's own arguments carrying a made-up `wifi.psk=PASSWORD` and `remote.token=YOURTOKEN`, and
     an `aurora68.log` on the card with two `[CRASH]` lines and the password written into a line of its own): the page
     over HTTP byte for byte page.html; `GET /r/options` with 86 definitions in seven groups; `mac.fpu=fast`,
     `mac.board=amiga`, `mac.screen=1024`, `mac.buscheck=2`, `recovery.apchannel=14`, `mac.peek=zz` refused (422, each
     naming its values) and `mac.fpu=none`, `mac.screen=1024x768`, `mac.buscheck=force,loop`, `mac.peek=910,32`,
     `mac.setrace=200,VIA`, `mac.seram=2.5` and a remote.ip taken; for each of se, plus, 512ke, 512k, 128k and solo a
     dry run with `mac.plustrace`, `mac.sescsi` and `mac.solotrace` in the line gave the board back and named the ones
     it does not use (the SE: plustrace and solotrace; the Plus family: sescsi and solotrace; solo: sescsi and plustrace);
     a save with `mac.screencheck=on mac.logsave=10` kept every other word (`wifi.psk` and `remote.token` shown as `***`).
     The Diagnostics tab on the solo board: the bus check refused (422) with "the solo board has no Macintosh logic board
     behind the Pi: there is no bus to check", the JTAG read with "there is no CPLD to read"; the card test read
     kernel8.img's 1,550 KB at 314 to 421 KB/s in three runs (VERY SLOW, as QEMU's emulated controller and a file on the
     host make it; the note says so) and wrote `cardcheck.txt`; one-shot words refused (`mac.fpu=none`, `mac.logsave=soon`,
     a bare `mac.synclog`, `wifi.psk=x`) and `mac.logsave=5 mac.synclog=1 mac.solotrace=20 mac.audiotest=2` armed, the
     state saying so and the recovery screen with its line; the reports with their verdicts ("saved after a crash record;
     2 [CRASH] lines", the card test's); the bundle (18 KB, `Content-Disposition: attachment`) with no `PASSWORD`, no
     `YOURTOKEN` and the PIN's key hidden: the boot arguments' and cmdline.txt's secrets and the log's literal copy all
     "(hidden)". "Restart normally" then restarted the Pi by the watchdog into recovery again (QEMU keeps its
     `mac.recovery=1`), and that start said "debug-once.txt is on the card: kept for the next normal start". The next run
     without `mac.recovery` (the same card): "a one-shot debug start (debug-once.txt, now debug-once.old): 4 options
     added to the boot arguments", then "the log goes into aurora68.log every 5 s (mac.logsave=5)" from the card writer,
     which read the merged arguments. The run after it, a recovery start again: no `[DEBUG]` line, nothing armed, the last
     one listed from debug-once.old, the boot arguments in the bundle without `mac.logsave=5`, and among the reports the
     58 KB `aurora68.log` the one-shot start had saved ("saved on its own (mac.logsave); no crash record"), whole in the
     71 KB bundle with no secret. `fsck.fat -n` found the card clean afterwards. MAME's SE (`macse_ps`, `mac.board=se`,
     the same card, `mac.recovery=1`): the bus check refused without force ("this is the testbed's bridge, not a PiStorm")
     and the JTAG read too; with `force=1` the page's polls showed "Test 1 of 7" to "Test 7 of 7" over 19 s and then the
     49 lines of the report, CLEAN ("All clean: 54272 reads of RAM, the VIA and the SCC, no errors. The bus is good"),
     265,095 bus cycles over the bridge; the SE's own screen (MAME's snapshot) showed the bus check's page while the
     report held it, `buscheck.txt` (4,095 bytes) was written and listed with its verdict, the bundle had it and no
     secret, and "Give the screens back" brought the recovery screen with the line "Bus check: CLEAN All clean ...".
     MAME's Plus (`macplus_ps`, `mac.board=plus`, no SCSI disk): the same, "Macintosh Plus RAM 4096 KB", 201,304 bus
     cycles in 12.4 s, CLEAN, `buscheck.txt` written and in the bundle; the first test's line now fits the 64 columns (on
     the SE run it was cut, "... (and how much": the stage's words were shortened).
     The page's script under Node against a stub with the answers recorded in these runs: the Overview's armed card, the
     Options tab's groups, the board filter for every board (the counts above, the bus check on the five compact boards
     only, the Plus family's traces, the SE's SCSI, the solo board's trace), the Diagnostics list, the report area, the
     one-shot list for the board, the reports, and "Arm and restart normally" posting the words and then the restart.
     Headless Chrome did start this time (with D-Bus errors it survives), against a small stub server with the SE run's
     answers: `docs/img/recovery-options-page.png` and `docs/img/recovery-diag-page.png` (the address changed to the
     documents' 192.168.1.20); `docs/img/recovery-diag-buscheck-se.png` is the SE's screen with the report (MAME).
   - *Not verified until a real compact Mac:* the bus check over a real PiStorm's GPIO from the tab (the same
     `psmac_buscheck_run` as `mac.buscheck=1`, now on the service core between its turns of the recovery start, which on
     the SE also polls the interrupt button: the poll is paused for the check's seconds); the JTAG read again on a real
     CPLD (the same routine as at the start, but with the protocol long up); a real card's read speed (the thresholds
     are a guess at what makes a disk image load slowly); the one-shot merge on a Pi that boots from a container (the
     card's first look is the same one the declaration ROMs use, so it should be there); the compact Mac's screen
     showing the report on real hardware (as `mac.buscheck=1`'s page, written the same way).

123. **Pushes five seconds a chunk from a Mac; progress on the command line (23 November).** The owner, on the SE over
   WiFi: `push --force Aurora68-Play.bin "Mac Volume:Aurora68:Aurora68 Play:Aurora68 Play"` answered `222208 bytes
   (MacBinary: APPL/PIPY, data 0, resources 222001) in 71.11 s, 3.1 KB/s`, and "we need more feedback on progress
   when pushing or downloading files. its also super slow". The testbed had measured 140 KB/s (item 94).
   - *Measured first.* The kernel's job line already gave the agent's share: in the testbed the same push was 14
     requests and 0.4 s of the Mac's time on a card volume. The difference had to be the network, and the one thing
     the testbed's sender did not do as the owner's does was TCP: pinet's bridge to the kernel filled every window to
     the byte. pinet got a second sender that behaves as macOS's (BSD's): full 1460-byte segments only, a remainder
     shorter than a segment and than half the largest window seen kept back (the sender's silly-window avoidance, RFC
     1122 4.2.3.4), and the persist timer, at least five seconds (BSD's TCPTV_PERSMIN), before it goes anyway
     (`PINET_KERNEL_BSD=PORT`: a second listener beside `PINET_KERNEL`, so one boot measures both). With it the
     owner's file took 45.6 s to the SCSI disk and 45.2 s to the card volume (4.8 KB/s), a 300 KB file timed out
     after 60 s, and pinet logged the persist timer nine times for the file, eight of them "with a window of 1216".
   - *The cause.* The upload's buffer in psmac_files.c was one chunk, 24 KiB, the window it advertised at most that,
     and a chunk went to the Mac only once whole. 24,576 bytes are 16 segments of 1460 and 1,216 bytes: the sender
     sent the 16, held the 1,216 for five seconds, and the kernel waited for exactly those bytes. Ten chunks, nine
     waits: 45 s, and over the owner's WiFi with its round trips and the timer's backoff, 71 s. Downloads never had
     it (the kernel sends, and sends whatever the window allows).
   - *Fixed* (`psmac_files.c`, `psmac_ip.c`): the upload's buffer is 64 KiB, the receive window up to 65,535 bytes
     (the most without window scaling), and a chunk is posted to the agent as soon as 24 KiB are in, so the window
     never closes on bytes the job is waiting for; whatever is in hand is written anyway after 150 ms without new
     bytes (a safety net: a write needs no particular length). The receive queue holds 64 frames instead of 16, for
     a window's 45 segments sent back to back.
   - *Numbers* (QEMU solo board, System 7.1, the agent in Extensions; push and pull of the owner's 222,208-byte
     MacBinary file; "card" a 20 MB HFS image as `mac.disk0=`, "SCSI" the startup disk behind the emulated SCSI;
     seconds end to end at the client, including its `info` before a push):

     | | before | after |
     |---|---|---|
     | push, BSD sender, card | 45.23 s (4.8 KB/s) | 0.40 s (541 KB/s) |
     | push, BSD sender, SCSI | 45.61 s (4.8 KB/s) | 2.33 s (93 KB/s) |
     | push 300 KB raw, BSD sender, card / SCSI | timed out at 60 s | 0.45 s / 2.47 s |
     | push, plain sender, card / SCSI | 0.41 s / 4.50 s | 0.31 s / 1.73 s |
     | pull, card / SCSI (either sender) | 0.10-0.18 s / 1.25-5.09 s | 0.17 s / 1.36-1.39 s |
     | 3,000,000 bytes, BSD sender, card: push / pull | (not tried) | 2.53 s / 1.34 s (1.1-2.1 MB/s) |
     | 2.5 MB MacBinary with both forks, BSD sender: card push / pull; SCSI push / pull | (not tried) | 2.32 s / 1.31 s; 18.2 s / 17.6 s |

     The two-fork file came back identical but for the header's dates (the test file had none, the Mac set them)
     and its CRC, and bytes 16-127 of the resource fork (item 94).

     Through the semihosting channel nothing changed (it never had the window): 1.9 s to SCSI, 0.35-0.5 s to the card.
     What is left is the Mac's: the job line now splits it, e.g. `push PiVol:raw300: done, 307200 bytes in 457 ms,
     656 KB/s (17 requests to the agent: 162 ms waiting for the Mac to come round, 292 ms of its work; 0 ms waiting
     for the network)`; on the SCSI disk each 24 KiB write is about 110 ms of the agent's work under QEMU, on the card
     about 17 ms. Recovery uploads (the same TCP) were tried before and after with both senders: 1 MB in 4.3-5.9 s
     before, 5.0 s after, never stalled (the card writer drains its ring steadily).
   - *Where the time goes, from now on.* The agent writes the request's number into a new field, `taken_seq`, when it
     begins one (agent version 2; `chained` counts requests served back to back in one GetNextEvent); the kernel
     times each request from posting to that and from that to the answer, and a transfer's waits for the network
     (an upload with less than a chunk in hand, a download whose answer buffer is full). `mac.filestrace=1` logs
     every chunk. Unchanged layout of the block: the two fields were padding.
   - *Progress.* `GET /files/progress` answers on its own connection while a job holds the agent: the job, its phase,
     the fork, the forks' bytes written or read on the Mac of their total, what the Pi has received or sent, and the
     times; between jobs the last one. aurora68.py's `push` polls it every 0.4 s and shows a line on stderr, redrawn
     on a terminal (`push raw3m  1.6 MB of 2.9 MB  56%  written on the Mac  155.0 KB/s  0:08 left  (the Pi has 1.7
     MB)`), a line every five seconds elsewhere, nothing with `-q`; `pull` counts the bytes as they come (each read on
     the Mac already; the fork from the MacBinary header's lengths); `recovery put` polls `/r/state`'s written bytes
     and `get` streams. The remote's web page has no file transfers; Setup and Recovery's page had its progress bar.
   - *Compatibility, tried:* the new client with the old kernel (404 from `/files/progress`: the bytes sent, then
     "waiting for the Mac" with the time; the old kernel's stall still there with the BSD sender, as expected); the new
     kernel with the old agent (version 1: everything works, the wait for the Mac counted as its work); the old client
     with the new kernel (the bench above ran both). The mouse moved during a 3 MB push to the SCSI disk (two `move`s
     answered in 70 ms, the pointer where it was sent in both screenshots, Aurora68 Log scrolling meanwhile).
   - *Not verified:* the owner's SE and WiFi. The testbed's BSD sender reproduces the five-second stall, which explains
     45 of the 71 seconds by itself; the WiFi's round trips and losses will now show as "waiting for the network" in
     the job line, and `mac.filestrace=1` would show them chunk by chunk.
124. **The classic Aurora68 Play 1.8: windows that resize, the artist in the titles, IPv6 first, videos in the background
   (23 November).** The owner, from the real SE running Play 1.7 with a 2560 x 1440 HDMI screen in colour and a music
   video playing through the card: "Resizable windows"; "Add the artist name into the window also"; "I need to be able
   to connect to server and have it prefer its IPv6 address then its IPv4" (Now Playing had said "IPv4" after
   discovery); "Video in the window stops playing if it isn't focused. This should work in the background. Audio keeps
   working though"; "it also locked up when I was moving through the list of videos using the scroll bar". docs/09
   "Aurora68 Play 1.8" says what each does now.
   - *The video window's size box.* 1.7's window was a zoomNoGrow (kind 12). A size box inside the picture would be
     drawn over by the card at every picture, so the window became a zoomDocProc (8) with a strip of 15 pixels below the
     picture: the size box at its right, the time at its left (library.c hands it the text once a second), a line along
     its top. `vc_grow` holds the card (`vc_hold`) while GrowWindow drags its outline, then takes the side dragged further
     (each side's change against its length), makes the other follow the video's shape, 160 pixels wide at least and
     Fill Screen at most, and snaps the window to it; the card is told the new place with the usual Control 112. The
     width is a fourth size, `VC_CUSTOM`, used for the next video and kept in the preferences (an older Play reads that
     zoom as Normal). The zoom box now toggles Fill Screen and the size the window had (Inside Macintosh's "user state"),
     and the place before Fill Screen comes back with it. On the way: a new window opened at Double Size (1.7) or at the
     size box's size went to the screen's top left corner, because its size was worked out from its contRgn, which is
     empty until the window is shown; the content's rectangle now comes from the port.
   - *The other windows.* The player window (1.1) and the Library window (1.2) had a size box and a zoom box already,
     their smallest sizes (340 x 106, 360 x 200) inside the SE's screen, their contents laid out from their size. What
     was missing was their places by screen: the preferences kept one place each, and a window used on the HDMI screen
     came back on the SE's own screen when the HDMI screen was off (1.7's on-screen check), and then stayed there. The
     preferences' second tail (marked PL18, after 1.7's PL17, so that 1.7 still reads the file) keeps both windows'
     rectangles for the four latest arrangements of screens (the desktop's bounding box), the one for the arrangement at
     the start taken, still checked as before.
   - *The titles.* "Artist — Title" for the video window; Now Playing's second line the artist and the album, either
     alone; the Library's strip "Artist — 0:46 of 3:49". `named()` in library.c: a name with no letter or digit (Mac
     Roman's accented letters count) is shown as nothing there, and as "Unknown artist" at the head of a group in
     Library > Videos and in an artist's row; the server replaces "_" where it can since item 121, and the Play no
     longer shows the underscore when one gets through (the owner's photo: "Kerosene" over "_", and "— — 0:46 of 3:49").
   - *IPv6 first.* Why "IPv4": the probe's answer names the server's IPv4 and IPv6 addresses and 1.7 tried them in
     Connect By's order (IPv6 first by default), but only when the probe ran; after that the preferences kept the address
     that had answered, and a remembered server is not probed. A server first reached at its IPv4 address (typed in
     Connect to Server..., found while its answer named no IPv6 address, or after an IPv6 address that did not answer
     then) stayed at IPv4 for good, and the log never said which addresses the answer named. 1.8 keeps the addresses by
     family (`srv_v6`, `srv_v4[2]`: the one the answer came from and the one it names) in the preferences' new tail;
     tries them in Connect By's order at every start; gives a connection five seconds while another address remains
     (`fetch.quick`; Riptide answers an IPv6 address with no neighbour with ipDestDeadErr, -23033, sooner); moves any
     request whose connection could not be made (a list, a queue, a cover; and a stream, through radio.c's new
     `other_host`) to the next address and asks again; and keeps the one that answered for the session. A server
     reached over IPv4 with IPv6 wanted and its IPv6 address unknown, or a remembered IPv6 address that did not answer
     (the server may have another now), gets one quiet probe a session, and the Play moves to the IPv6 address its
     answer names if that is not the one that failed and if it answers. Connect By gained IPv4 Only (a name's IPv6 addresses passed over, an
     IPv6 address typed refused with words); changing Connect By moves to the family named first. The log names the
     addresses the probe's answer gives ("it names IPv4 192.168.68.1, IPv6 fd68::1"), the order tried, each that fails,
     and the one kept ("the server answers at fd68::1 (IPv6): that address is used from now on (IPv6 First)").
   - *Riptide dropping its IPv6 address (seen in the testbed, worth looking for on the SE).* In both long testbed
     sessions Riptide lost its fd68:: address four or five minutes after the start: its mDNS responder announced the
     name again with the link-local address alone, no router solicitation followed, and connections to fd68::1 failed
     with -23033 from then on (the Play moved to IPv4 by itself). There was no link change and pinet's router
     advertisement gives the prefix a day. Riptide's lifetimes (src/core/ip6.c, `rt_ip6_seconds`) count seconds by
     adding `now - last` of a millisecond clock (`rt_now_ms`, from `_Microseconds` on the Mac) as an unsigned number,
     so one step backwards of that clock would add some 49 days at once and expire every address with a lifetime; that
     is a guess at the cause, not a finding, and it belongs to Riptide. If it happens on the owner's network too, it
     would also explain an "IPv4" in Now Playing with IPv6 configured; the Play's log now shows when the IPv6 address
     stops answering.
   - *Videos in the background: the card reads the window's region.* The rule since 1.6 was "visible" only with Play in
     front and no window over any corner of the picture (the card draws rectangles; Aurora68 Video's rule was stricter:
     only while its window was the front one). The card's block (version 3; main's buffering of item 125 made it 2) now
     takes, in the Mac's half's padding, `clip_tag`, `vis_rgn` and `vis_flags` (psmac_video.h; docs/video-decoder-api.md):
     the program writes its window's visRgn handle and a tag naming the geom_seq of the Control 112 it is about to make,
     and the card, at every picture (`vis_parts` in psmac_video.c), reads the handle's master pointer and the region,
     turns its inversion lines into rectangles (bands of the same columns merged downwards, at most 16) cut to the
     picture and the screen, and draws only those. The Window Manager keeps the region current for every window
     whatever program is in front, so the card follows a Finder window put over the video while Play gets no time. A
     stale tag (another program's Control 112) means the whole rectangle as before, so the QuickTime import and older
     programs are unchanged; a region that does not read as one (a block moving in the heap as it is read) loses that
     picture only. The card reads the Mac's RAM directly (`psmac_video_rd32`: inside the RAM, aligned): a first version
     went through the 68k's MMU tables as the crash record does, and the kernel stopped during a start-up while a
     debugging line read a handle from them. Play and Aurora68 Video check the block's version and keep 1.7's rule with
     an older kernel. The region parser was also checked on the host against hand-made regions (an L shape, a hole, a
     rectangle, empty, garbage).
   - *Menus.* Menus are drawn outside every window's region, and a program in the background gets no time while another
     tracks its menu, so the card itself draws nothing while a menu is down, whichever program's: the menu bar
     definition's saved-bits handle at MBSaveLoc ($B5C), whose first word is the offset of the last menu's record, 0
     when none is drawn ($1C with the Finder's Apple menu held, in the testbed). The first try looked at TheMenu ($A26),
     which stayed 0 while the menu was held: the Menu Manager sets it for the title left highlighted after a choice, not
     while tracking. Play still holds the card while its own menu is down, its windows are dragged or sized and its
     dialogs are up. The kernel's heartbeat line says "region parts N, M under a menu, K unread". The SIZE resource
     already had canBackground (elf2app.py's 0x5880) and the Play polls the card's place on every pass of its event
     loop; what had stopped the picture in the background was only the `fg` in the visibility.
   - *Buffering.* With item 125's buffer in the Pi (block version 2 and later), Now Playing says "Buffering 45%, 1.3 s"
     from the card's `buffer_pct` and `buffer_ms` while the card buffers.
   - *The lock-up while scrolling: not reproduced.* With a 90-second video playing and its window partly under the
     Library window, the Videos list's down arrow held 12 seconds, the up arrow 12, 24 clicks in the page areas, three
     drags of the thumb and the arrow held 8 more: nothing locked up and the picture went on. Read on the way and made
     safe: while an arrow is held the Control Manager keeps the event loop from running, and a stream that had stopped for
     room in the card's ring stayed stopped (less likely since item 125's buffer empties the ring; the scroll bar's
     action procedure now starts it again, `radio_keep`); the event loop's "a receive completed without its completion
     routine" check called the completion routine with its test of `in_done` and the setting of it two steps apart, so
     the real completion arriving between them would run the receive loop twice at once (the same bytes twice into the
     ring, two receives on one parameter block), and a late real completion read the next receive's "in progress" as an
     error and ended the chain with a receive outstanding: the test and set are now made with interrupts off and a call
     for a receive still in progress does nothing (counted and logged); the scroll bar is no longer highlighted again at
     every step while tracked. A pass of the event loop that took three seconds or more is logged with the stream's
     state ("the event loop was away 12.2 s; video stream, a receive out, 512 KB free in the ring, last bytes 0 s ago,
     receives 20"), so a lock-up on the SE leaves what went before it in the log; with the kernel's heartbeat (the 68k's
     PC, the slot-9 line) that should tell where it stopped.
   - *Tests* (the solo board, System 7.1 with Riptide, the music server on the host through pinet over IPv4 and IPv6, a
     generated library of 46 videos by ten artists with one in `Albums/_/_/` whose artist is "_", `MUSIC_COPIES=show` so
     that the short test clips were not taken for copies of one another): the IPv6 and fallback cases, the size box at
     640 x 480 and 512 x 342, the background, a Finder window and the Library window over the picture, the Finder's menu
     held over it, the titles, the places restored after a session on the other screen size, the scrolling above; docs/09
     has the details and `docs/img/system71-play18-*.png`, `system71-512x342-play18-size-box.png` the screenshots.
     `make -C mac check` green.
   - *Not verified:* the SE and its HDMI screen (the region read on the SE board's screens, the menu check with the SE
     board's ROM, colour depths); MAME's SE board; Apple's MacTCP (IPv4 only, unchanged); the lock-up itself; a real
     network's IPv6 (unique local and global addresses, a router's advertisements).

125. **Music videos: a buffer in the Pi behind the video card's ring, buffering by time, rebuffering (23 November).** The
     owner, after the first music videos on the real SE over WiFi (the classic Play 1.7 streaming the music server's
     `/vmpeg` through the card, the picture on HDMI): "might need a bit more buffering also". The videos stuttered and
     stopped whenever the network slowed for a moment.
   - *Why it stuttered.* The card's ring is 512 KiB: 3.5 s at 512 x 342, about 3 s at the rates Play asks for HDMI
     (768 kbit/s of video and 128 of sound), so a network pause longer than that ran the card dry, and while the ring
     was full the Mac stopped reading, so what the network could have carried in the meantime was never asked for. A
     stream started after 64 KiB, under half a second at those rates. And with sound the sound is the clock: the
     mixer played each packet's worth as it came and stopped again, the pictures with it, so a starved stream
     stuttered frame by frame (and the card's "times dry" stayed 0, item 114's "stretches").
   - *The design* (docs/16 "Buffering", `psmac_video.c`; the window, the ring and the commands are unchanged, so Play
     1.6/1.7, Aurora68 Video and the QuickTime components needed nothing). A buffer in the Pi's memory behind the ring,
     8 MB by default (`mac.vbuffer=MB`, 0 to 32; 0 is the card as it was), taken from the kernel's heap at the first
     stream with 8 MB of the heap always left to the rest (halved until that holds, down to 1 MB) and kept. The card's
     core (core 1, `psmac_video_poll` between the sound's turns) moves the ring's bytes into it every slice, up to 256
     KB at a time, under the same 50 us rule for `head` and the same barriers as load_cb used, and advances `tail`;
     load_cb now reads the buffer. So the ring is nearly always empty and the Mac's TCP keeps the network's rate until
     8 MB are held (two minutes at the Play's 320 x 240 rate, over a minute at its HDMI rate). STOP empties both (a seek
     is STOP and a new stream). A stream starts when it holds `mac.vprefill=`'s first number of seconds (3), all of
     itself, or a full buffer; seconds are bytes over the stream's rate, which the card measures from the pack headers'
     SCR as the bytes go by (a jump of more than two seconds, a seek's, left out). When the decoder starves while the
     stream is not all in (no picture, or the sound under 100 ms in the mixer), the clock stops (the mixer paused with
     what it holds, or the timer held) and the card buffers to the second number (2 s) before going on: one pause,
     counted in `underruns`, its time in `rebuffer_ms`. The block is version 2: six new fields in its spare words at
     $68 (`buffer_ms`, `buffer_pct`, `buffer_size`, `rebuffer_ms`, `byte_rate`, `buffer_target_ms`;
     docs/video-decoder-api.md "Buffering"), `buffered` now counts the Pi's buffer too (Aurora68 Video's length
     estimate subtracts the ring from it, so it still works), and the message while buffering is "buffering N%".
     Each stream logs when it starts ("starts after 0.6 s with 3.1 s held (586 KB at 1581 kbit/s)"), each rebuffer
     (the first ten), and at its end the high-water mark, the rebuffers and their time, and the measured rate.
     Setup and Recovery's Options offer both settings (group Video card), README's table has them.
   - *Found by the host test:* a rate from the closed SCR steps alone read low at the start of an FFmpeg stream (its
     first pack is a few KB followed by half a second of SCR, `-muxdelay 0.5`, then 250 KB in one step): 360 kbit/s of
     a 1,370 kbit/s film, and the stream started with less than a second held. The bytes after the last pack now count
     with the time up to it, so the estimate can only be high (it starts at 1,581 kbit/s and settles at 1,350), and a
     start waits longer, never shorter; before any step the card assumes 2.6 Mbit/s, the server's most. And a first
     version counted the drain as the slice's work, so the decoder never ran while bytes were coming in.
   - *Tested on the host* (`tools/vbuf_test.sh`, in `make -C mac check`; `psmac_video.c` itself built with
     `PSMAC_VIDEO_HOST` against a simulated clock, network and mixer; a 20-second FFmpeg film made at test time with the
     server's arguments at 1,200 kbit/s of video, so that the ring holds 3 s). Every scenario decodes and shows all 500
     pictures, the same ones (one hash of what was drawn), with no gap in the sound, starting with at least 3 s held:
     steady at twice the film's rate (no rebuffer); bursts of 1.5 s at six times its rate with 4.5 s of nothing between
     (no rebuffer); 1.25 times its rate with 6 s of nothing from 8 s, through a 1 MB buffer so that it wraps (one
     rebuffer, 3.3-3.4 s); the same without sound, the timer the clock (one, 3.1 s); a 3-second pause with the network
     going on; a STOP at 5 s (ring and buffer empty, idle) and the film again from its start. The card as it was, the
     same harness on the previous `psmac_video.c` (scratch, not committed): the sound ran out 3 times (1.2 s in all) in
     the bursts and 4 times (4.4 s) in the outage, each started after its first 64 KB; the new code with
     `mac.vbuffer=0 mac.vprefill=0` stopped 1,216 and 4,394 times, frame by frame. Paused for 8 s in the middle of a
     rebuffer, a stream rebuffered once and went on when resumed (scratch variant).

126. **The owner's SE confirms Play 1.8, the card's buffering and Riptide's clock fix (23 November).** On the real SE
   (PiStorm, WiFi, HDMI colour), with the kernel of items 124-125, Play 1.8, Aurora68 Video 1.1 and the Riptide with
   the IPv6 seconds clock guarded against steps back: "Streaming video is working with IPv6, resizing windows, plays in
   background, seems to buffer okay". So the video window's size box, drawing through the window's visible region with
   another program in front (item 124), the Pi-side buffer and the start and rebuffer rules (item 125) and IPv6 First
   with a lasting IPv6 address (item 124 and the Riptide change) all hold on hardware. Still open from the same
   sessions: the lock-ups after minutes of video and while scrolling the Videos list (no log yet; Play 1.8 logs any
   event-loop pass of 3 s or more).
   - *The pointer over the picture (same day).* The owner, after a long video on HDMI: "mouse has vanished and screen
     is a bit corrupted" (the Mac still running). The card drew every picture straight over the Mac's pointer, which
     the Mac draws into the frame buffer itself and saves what it covers; the pointer vanished over the picture and,
     moving on, left old pieces of picture behind. psmac_video.c now leaves a box 24 pixels each side of the Mouse
     point ($830) alone when it is on the picture's screen (found through the device list $8A8: the GDevice whose
     PixMap is that screen's, its gdRect's corner); the box is drawn again once the pointer has left it. Not yet seen
     on the SE (the emulator was busy); the owner's next run is the test.

127. **The owner's two lock-ups in a video: a TCPAbort Riptide never saw; Aurora68 Play 1.8.1 (23 November).** Twice on
   the real SE (Play 1.8, Riptide over WiFi, a video through the card on the HDMI screen, Octavo open), after minutes of
   video the Mac froze: the pointer moved, windows could not be moved or brought forward, the keyboard did nothing. The
   heartbeats, 17 and 13 in a row, all said the same: PC 4080bb8c, SR 2010, the JIT at 169 MIPS, interrupts of levels 1
   and 2 still taken, Aurora68 Play in front. In the IIci ROM 4080bb8c is `movew %a0@(16),%d0; bgts 4080bb8c`, the
   Device Manager's wait for a synchronous call's ioResult to stop being positive. Before each, Riptide had logged
   "tcp: memory pressure, 256 KB in socket buffers" (the second time seven times, as a new video's stream, the second
   of a queue, began), and the video sat at "buffering, 1 KB waiting".
   - *Which call, from the registers.* A0 was 07f1aa3c the first time and 07ed68c4 the second, beside Play's globals.
     Play's image is linked at 0 with its globals in it, so a static at offset X sits at the load address plus X; of
     Play's parameter blocks (`nm mac/build/piplay.elf`; the committed binary differs from a rebuild only in its
     header) one gives a load address that explains the other registers too, both times: fetch.c's `pb_end`
     (0x2c29c), with A4 at 0xf08 (`memset`) and A3 at 0xc2b2 (`net_ipp`), the registers fetch.c's `teardown()` keeps
     them in, A2 (saved by the trap dispatcher) at 0x1024 (`mac_PBControl`), and the stack's other block `pb_end +
     0x84`, `pb_rcv` (A1 after memset). So the Library connection's `teardown()`, TCPAbort or TCPRelease; the D1 the
     dispatcher saved (0x100, then 0) rules out the TCPRelease, before which D1 holds Ticks: the TCPAbort. That
     teardown ends every list, cover, state report and command poll of the Library, several a second while a video
     plays with the device on.
   - *Reproduced in the testbed* (solo board, System 7.1, Riptide of mac-port fed1a6d, Play 1.8, the music server on
     the host, a queue of two 4-minute videos). With the card's buffer at its 8 MB the testbed's intake (about 150
     KB/s through pinet, the film 50 KB/s) never filled it in four minutes and nothing locked up; Riptide logged
     "memory pressure, 171 KB" 27 times as on the SE. With `mac.vbuffer=1` (1 MB, so that the card's ring fills and
     the receive chain stops for room, as the SE's did once its 8 MB were full: "8756 KB waiting (46.0 s, 100%)" in
     the owner's log) the freeze came twice in two tries, after 112 and 57 s of video: "library: The music server
     stopped answering." and then PC 4080bb8c beat after beat with D3-D7 00000008 00000961 00000001 00000003
     00000000 and a stack of the same shape as the owner's. main's new heartbeat line did not show at first: it read
     the PC's two words with `mac_rd32`, which reads RAM only, and the loop is in the ROM; with `psmac_mac_rd32`
     (fixed here) it said `the Mac waits for a driver: .IPP6 (ioRefNum -56) csCode 39, trap a004, ioResult 1,
     ioCompletion 00000000`: TCPAbort, synchronous, on .IPP6.
   - *Why Riptide never completed it.* Riptide's TCPAbort cannot wait: it is answered in the stack's next round. So the
     stack never had it. Riptide's .IPP and .IPP6 are concurrent drivers (its drvr.S): a call that must wait is put on
     the stack's own list and taken off the Device Manager's queue (`_Dequeue`), and drvrActive is cleared. The IIci
     ROM's Device Manager (4080b5f6) puts every call on the driver's queue and, if drvrActive was clear, sets it and
     calls the driver for the queue's *head*; while it is set a call is only queued, and IODone, when the driver
     finishes one, takes the next off the head. drvrActive is set with interrupts on, and the stack's deferred task
     runs at the end of any interrupt that comes while a program is at level 0, which a program in `_Control` is; that
     task calls the completion routine of Play's receive chain, which makes the next TCPRcv. So a call can come while
     the driver is taking another. Two faults then lost it. Riptide linked the call it was taking into its own list
     through its qLink, which was still the Device Manager's link to the call behind, so that call was cut off the
     queue, and the `_Dequeue` that followed left the queue empty; and the path never looked at the queue again, as
     IODone would have. The call behind was never handed to the driver nor completed: a TCPRcv of the chain (the
     video stood still at "1 KB waiting") or of the Library (40 s later "stopped answering", which brought the
     teardown), or, the next time, the teardown's TCPAbort itself, for which Play then waited for ever. Made by hand in
     Riptide's IPP6 test program (drvrActive set with interrupts off, an ip6GetInfo, queued only, drvrActive cleared,
     a second ip6GetInfo, which the Device Manager hands the driver as the head, the first): with fed1a6d the second
     never completed (`DBG after q2: head 00000000 tail 00000000 ... res2 1`, a scratch variant printing the DCE's
     queue). The burst at the network's full rate (4.7 MB/s on the owner's WiFi since item 125's buffer) made it
     likely: the deferred task ran at every frame, so the window between the Device Manager's `bset` and the driver's
     `_Dequeue` was hit far more often. "Memory pressure" is the burst's mark (socket buffers full of a stream read
     faster than the card plays it), not a cause: nothing in Riptide waits on socket memory (tcp_mem.c only stops
     buffers growing and, above mem_high, drops segments for the sender to send again).
   - *Riptide's fix*, on its branch `play-hang` from mac-port: the Control entries (ipp.c, ipp6.c) take a call that
     waits off the Device Manager's queue themselves (`ipp_dm_dequeue`, interrupts off) before its qLink is used, and
     the path for a call that waits (drvr.S) looks at the queue with interrupts off: a call there is taken as IODone
     takes it, the driver staying active, through the entry its ioTrap names. The IPP6 test has the case ("a call
     queued while the driver was busy completes", "... and so does the call behind it"): 95 passed and 2 failed
     with the fix, 94 and 3 without (the two others fail in this testbed either way: a scope name and riptide.conf
     host lines it does not have); Riptide's host suite 42 passed, 0 failed, 18 skipped.
   - *Tested after the fixes* (the same testbed): Play 1.8 with the fixed Riptide and the 1 MB buffer played the first
     video to its end (240 s, the ring full throughout) and a minute of the second (it had frozen in both tries before). Play 1.8.1 with the fixed Riptide and the card's 8 MB, the
     Library's traffic and the scratch program that makes the old driver lose the next call: the first video to its
     end and the second begun, no call left, the intake resting at 20 s held and going on at 10 ("rest 1" ... "rest 3"), the first video's
     whole stream 15,730 KB in 241 s (533 kbit/s, its own rate) where Play 1.8 had pulled 7.4 MB in the first 50 s.
     Play 1.8.1 with the old Riptide and the scratch program: no freeze; its first version's receive chain stood still
     on a lost receive, so a receive that has not come back 30 s past its own timeout (and an open or a send after 30
     or 45 s) now ends the connection, which is made again from where it was (seen: the receive's block and buffer left
     to the driver, the video again from 182 s; the five-second wait of a lost synchronous call did not come up, the
     lost calls were receives); that watchdog's first version fired on
     every rest (the time of the last byte, from before the rest) and then on a receive made at interrupt time after
     the event loop had read Ticks (unsigned, so "later" was "long ago"): it now counts from the receive's own start,
     against Ticks read then, signed. The HDMI sizing is tested on the host only (the solo board has no slot $A
     screen); on the SE's screen the stream is today's 320 x 240.
   - *Play 1.8.1* (docs/09 "Aurora68 Play 1.8.1"): no synchronous call to a network driver at all. Each is made
     asynchronously and waited for five seconds at most, the receive chain kept going meanwhile (`net_call`); one not
     back is logged and its block, and the buffers the driver may still write into, left to the driver and replaced
     (`net_leave`), given back once the driver is done with them, a stream left so released then. An open, a send or a
     receive that never comes back (past the driver's own timeouts) ends the connection instead of standing still
     for ever. The video's intake rests while the card holds more than 20 seconds and goes on below 10. And, the owner's
     wish of the same day, a stream sized for the video window when it is on the HDMI screen, up to 960 x 540, with
     Controls > Video Quality.


128. **A splash on HDMI instead of the log (23 November).** The owner: "we need a subtle splash screen on the HDMI
   monitor that has the Aurora logo and version and not show the logs unless specifically called for (it's just noise
   now)". Since 17 November the HDMI console drew the kernel's log from power-on until the Mac's video driver took
   the screen (Emu68's logo first), the bench's only window into a Pi with no serial cable.
   - *What HDMI shows now* (`psmac_splash.c`, new, portable C; `psmac_display.c`, "the splash"): a background of
     #0E0F12, the Aurora68 logo a little above the middle at a fifth of the screen's height (96 to 256 pixels), the name
     in Emu68's Topaz at twice the size of the rest, the kernel's version string (`Emu68 1.1.0-beta.2 (date)
     git:hash`, the log's first line, so a photograph names its build), a quiet status line a tenth of the height
     from the bottom and an amber alert line above it. Status: "Starting...", "Loading the disk image NAME...",
     "Starting the Macintosh..." (68k released), "The Macintosh is testing its ROM/memory..." (psmac_boot.c's
     spans), "Starting from the disk image on the SD card..." / "from the SCSI disk..." / "from the disk..." (the
     first PiDisk, SE pseudo-DMA or solo SCSI read), "The Macintosh is starting up..." (its first log line), "Loading
     the extensions..." (the first INIT), "The Macintosh is running" (the Finder), "Waiting for the Wi-Fi..." and
     "Connected to the Wi-Fi network" (alice_net.c's states through `frf_post_wifi`), "Restarting the Macintosh..."
     (a 68k RESET after the display was on). Alerts: no Macintosh ROM, no declaration ROM, a declaration ROM without
     PiDisk's boot record, under-voltage, the WiFi failing to join (cleared when it connects), a System error (the
     `_SysError` record of psmac_crash.c, not "Welcome" or the disk-switch dialog). Setup and Recovery's reason to start
     is on its own screens, which still take HDMI from the splash as they took it from the log.
   - *When:* `display_logo` (start_rpi64.c) draws it into the firmware's 16-bit buffer instead of Emu68's logo,
     `psmac_display_init` again after remaking the buffer, then the service core alone (`psmac_display_poll`, 60 times a
     second it checks whether a line changed: only the two lines' rows are redrawn) until the Mac's display flag is
     set. A setter called before the service loop runs draws its line itself. A Restart clears the flag
     (`psmac_display_bus_reset`), so the splash comes back until the driver opens; with no declaration ROM it stays.
   - *The log when asked:* `mac.console=boot` is the old default (Emu68's logo, then the log until the Mac's screen),
     `mac.console=hdmi` (and `mac.hdmi=log`) the log for the whole run, `mac.console=splash` or nothing the splash. The
     mode is read from the boot arguments in `display_logo` (`psmac_splash_boot`) and again by `psmac_read_options`
     (`psmac_console_mode`), since a one-shot debug start can add `mac.console=` in between; going from the splash to
     the log clears the screen. F12 on a USB keyboard (`psmac_splash_key`, before the key reaches the Mac) changes
     between the splash and the log while HDMI is not the Mac's. The serial line, the log ring, the remote's `/log` and
     the card's aurora68.log are unchanged. The options table (`psmac_diag.c`) has `splash|boot|hdmi`; Setup and
     Recovery's keyboard menu takes its values from the table (it offered "off" and "hdmi"), the default written as no
     word.
   - *The logo* (`tools/mklogo.py`, new): the SVG drawn in pure Python rather than the sizes PNG decoded (that one is
     drawn on a checkerboard with no alpha): the purple square clipped to the rounded rectangle, the six circles blurred
     as SVG 1.1 says a renderer may (three box blurs of d = floor(s * 3 * sqrt(2 pi) / 4 + 0.5), the even-d rule
     included) in linear light, the white band blurred inside its filter region, the stripes covered exactly along x,
     the gradient mask, the black outline; blended over the background into 192 x 192 R,G,B bytes,
     `psmac_splash_logo.h` (387 KB of text, 110,592 bytes in the kernel). `--check` (in `make -C mac check`, with one
     unit of tolerance for another libm's rounding) remakes it and compares, and fails if the SVG's numbers moved; the
     kernel scales it with an area average (smaller) or bilinear (larger) in 16.16 fixed point, so the service core
     never touches the FPU.
   - *Tested.* Host: `tools/splash_test.sh` (in `make -C mac check`) draws the splash at 640x480 to 2560x1440, 480x640,
     512x342 and 64x64 into 16- and 32-bit buffers with a guard band: corners the background, the logo in the middle,
     nothing written past a row or the buffer, the 16-bit picture the 32-bit one rounded, a line redraw that touches only
     the bottom rows and an empty alert that clears its line (86 checks). QEMU, solo board, kernel 3783aca plus this
     change: the default at 640 x 480 (`docs/img/hdmi-splash-640x480.png`, the ROM's checksum test) until PiVideo
     opened 14 s in, then the Mac's picture as before; 1920 x 1080 without a declaration ROM (`docs/img/hdmi-splash.png`:
     the amber line, the splash for the whole run); `mac.console=boot` (the log, then the Mac's picture);
     `mac.console=hdmi` (the log after 30 s); F12 through QEMU's USB keyboard (the log, and back to the splash); a
     recovery start (`mac.recovery=1`: Setup and Recovery's screen over it, unchanged) and its keyboard menu cycling
     `mac.console` splash, boot, hdmi, splash. Not tried: the SE board in MAME (its kept 16-bit buffer and the
     512 x 342 mirror case are in the host test), a real HDMI monitor, a PiDisplay rotation (the splash is drawn
     upright; the monitor may be on its side).
   - *For testers:* the release's `cmdline.txt` still carries `mac.console=hdmi` (the log for the whole run, one screen
     on the SE); take it out, or write `mac.console=boot`, to see the splash or the old start.

129. **Aurora68 Status 2.0: the Pi's heat and speed as gauges on the Mac (23 November).** The owner's Pi 3B was being
   frequency-capped during long videos (overheating): the 68k fell from 169 to 31 MIPS, which only the heartbeat's
   `JIT: ... MIPS` line showed. He asked: "might be good to get this on the Mac Screen, CPU util, temp etc. Gauges in
   a specific app window". Items 127 and 128 were taken by other work of the same day.
   - *The page.* Alice68's status page (`alice_status.h`, slot-$9 window + 0x50000) had the temperature, the ARM
     clock, the throttled word and the cores, filled for the Amiga's cores: on the Macintosh core 1's figure was
     really core 3's (alice_status.c runs on the core that runs alice_net_poll, core 3 here), the names were the
     Amiga's, and on a Pi 3 the temperature was never measured (Alice68 reads the BCM2711's AVS register, which a
     BCM2837 does not have). The header's own rule for new fields is the end of the structure with `size` telling,
     the version changing only if a meaning does; so the page grew from 0x1a0 to 0x200, version 1 still: the nominal
     and measured ARM clock, the firmware's temperature limit, the 68k's instructions in the last second, the
     kernel's heap, a summary of the video card and of the sound card and its stream (docs/09 lists them). The
     Amiga's build fills them with 0xFFFFFFFF. `alice_psmac_status.c` is the Macintosh half: the cores' roles and
     names, their loads (core 1 from the ticks it spends in `wfe`, counted in psmac_usb.c's loop; core 2 from the
     ticks of the bus loop's turns that served a 68k cycle, one counter read a turn in psmac_bus.c; core 3 Alice68's
     own figure moved to its place; core 0 never idles, so its speed instead), the 68k's rate from INSN_COUNT, the
     heap from tlsf, the cards from their blocks (the video card's through a new `psmac_videocard_block()`), and the
     firmware's GET_TEMPERATURE, GET_MAX_TEMPERATURE, GET_CLOCK_RATE, GET_CLOCK_RATE_MEASURED and GET_MAX_CLOCK_RATE
     (ARM) once a second through `alice_mbox_once`: one call each under the mailbox's lock, never while the WiFi
     holds it, a tag the firmware does not answer asked once and logged. The reading happens before `seq` goes odd,
     so a slow answer never leaves a reader waiting. `mac.sensors=off` stops the calls; `mac.sensorsim=on`
     (testbed) makes the sensors up (a Pi 3B heating to 84 °C and capped from 1200 to 600 MHz above 80), with a flag
     on the page.
   - *The window* (docs/09 "Aurora68 Status 2.0"; `mac/pistatus/status.c`, `model.c`, in C with the `mac/c` kit; the
     assembly `mac/pistatus.s` is gone): dials for the temperature (60 and 80 °C marked), the ARM clock (the nominal
     one marked) and the MIPS; four lights for the throttled word, now and since boot; strip charts of the three
     over the last five minutes (a point every two seconds, more minutes when the window is larger); the cores' loads
     with what they run; the Pi's memory, the network's rates, the cards. A compact view (232 x 50) by ⌘2 or the zoom
     box. Colour in a colour window on a screen of four bits or more, patterns on one bit; only what changed is drawn
     again, the charts scrolled a pixel with ScrollRect where the window is unobscured. The normal view is 488 x 292:
     the SE's screen under its menu bar.
   - *The remote control.* `/state` has a `pi` object with the same numbers (docs/13).
   - *QEMU's firmware*, found on the way: QEMU 8.2's raspi3b answers GET_TEMPERATURE with 25.0 °C (limit 99) that
     never moves, and the clock rates (700 MHz, the maximum the same), but not GET_CLOCK_RATE_MEASURED or
     GET_THROTTLED. So the testbed shows a temperature that means nothing; the window cannot tell it from a real one.
     Under QEMU, `wfe` returns at once, so core 1 reads about 87% busy; on a Pi it sleeps until the next event.
   - *Tested* on the host (`tools/pistatus_test.c`, 98 checks, also as a 68020 program under qemu-m68k,
     `tools/pistatus_m68k.sh`; both in `make -C mac check`) and in the testbed at 640 x 480 in one and eight bits and
     at 512 x 342 in one bit, with the simulated sensors, QEMU's, and none (docs/09 has the list and the screenshots).
     One thing looked wrong and was not: a downscaled screenshot seemed to show the MIPS needle on the wrong side at a
     negative angle; the full-size pixels showed it right, and the 68020 test now checks the needle's arithmetic there.
   - *Not verified:* a real Pi's sensors (the temperature moving, the measured clock, the throttled bits): the
     owner's SE during a long video is the test, with the heartbeat's MIPS line beside the window's.

130. **The USB keyboard that sent nothing until it was re-plugged; the host channel's bits in the log (23
   November).** The owner's Pi 3B (the SE's PiStorm, the LAN9514 hub) has long needed the USB keyboard unplugged and
   plugged in again after power-on (item 41 put it down to a device not ready at the boot's enumeration and added
   retries). This time the heartbeat said more: `kb 1 (ok 0 nak 598565 err 1)` for long stretches, so the keyboard
   *was* found and configured and polled about a hundred times a second, one poll had failed, and every poll since
   had been answered NAK; after a re-plug, `kb 1 (ok 49 ...)`. Nothing in the log said what the failed poll was.
   - *Reading the code against known-good hosts.* The polls are Alice68's (`frf_usb_native_hid.c`, interrupt IN
     through the hub's transaction translator: start split, complete split, again on NYET), over the glue's DMA
     transport (`psmac_usb.c`, `dma_packet`). Read for comparison, none of their code used: Linux's dwc2 host
     (`drivers/usb/dwc2/hcd_intr.c`) and Circle (`lib/usb/dwhcidevice.cpp`, `dwhciframeschedper.cpp`,
     `usbhiddevice.cpp`, `usbkeyboard.cpp`). Three differences:
     - *The order the halt bits were read in.* `dma_packet` took STALL, then NAK, then the errors, and XFERCOMPL
       last. Linux takes XFERCOMPL first, whatever else is set beside it, then STALL, then the transaction, babble,
       frame-overrun and toggle errors, NYET and NAK last ("Must handle xacterr before nak or ack. Could get a
       xacterr at the same time as either of these"). With NAK first, a halt that carried a NAK bit beside an error
       was a NAK: no fault counted, nothing done, polled again; and one beside a completed report dropped the report
       with the host's data toggle left where it was while the keyboard's had moved on. That is a path that ends in
       "one failure, then only NAKs", though whether the owner's controller sets the bits that way only its log can
       say.
     - *What happens after a failed poll.* Nothing did: Alice68 keeps the toggle, polls on, and a device whose polls
       all fail for two seconds is enumerated again (item 41), but a stream of NAKs is never "failing". A failure in
       the middle of a split transaction is exactly where the two toggles can part: the translator may have taken the
       keyboard's report and acknowledged it, so the keyboard moved to the next toggle, while the host saw the
       failure. Standard toggles mend themselves after one lost report; a keyboard or a translator that does not is
       the one the owner has.
     - *The keyboard's set-up.* Alice68 sends SET_CONFIGURATION and SET_PROTOCOL(boot). Linux's usbhid also sends
       SET_IDLE(0) to a boot keyboard; Circle sets the LEDs ("setting the LED status forces some keyboard adapters to
       work").
     Also checked, and the same as the hosts above: the toggle starts at DATA0 after SET_CONFIGURATION (the
     endpoint record is zeroed at every enumeration), the interrupt endpoint's interval is the descriptor's, the
     channel's ODDFRM is set for the next (micro)frame, NAK is not counted as a failure. The split timing (a complete
     split 125 us after the start split, up to eight more on NYET) is looser than Circle's (the start split never in
     microframe 6, the complete split two microframes on, at most three) but it is the timing that works after a
     re-plug, so it was left alone.
   - *What changed* (all in the glue, `psmac_usb.c`, and a new portable `usb_hcint.c`; Alice68's files are untouched):
     - `dma_packet` reads the bits in Linux's order (`uhc_classify`). The FIFO transport (`usb=pio`) is Alice68's and
       keeps its own order.
     - After every enumeration the keyboard gets SET_IDLE(0) and SET_REPORT with its LEDs off, by its own route (an
       8-byte endpoint 0, which every device takes; a refusal is logged and harmless). A new line says where the
       keyboard is and what it took: `[USB] keyboard at address 3, interface 0, endpoint 1 IN, every 10 ms, full speed
       through the hub's translator: SET_IDLE taken, LEDs taken`.
     - The keyboard's watch (`usb_hcint.c`, `ukw_*`): after a failed poll of a kind that can leave the toggles apart
       (a STALL, a transaction, babble or toggle error, NYET to the last complete split, a timeout; not a frame
       overrun, which never reached the bus), CLEAR_FEATURE(ENDPOINT_HALT) goes to the keyboard's interrupt endpoint,
       which sets its toggle to DATA0 halted or not (USB 2.0, 9.4.5), and the host's goes to DATA0 with it; at most
       once a second. The mouse gets the same. And a keyboard that has sent no report at all in 20 seconds since its
       set-up, after at least one failed poll, has the bus enumerated once more, which is what the re-plug did: once,
       until a real plug or unplug (an untouched keyboard that never failed is left alone, however long it sends
       nothing).
     - The log. Every failed transfer (a NAK is not a failure) gets one line naming the channel's bits, the first
       eight after each enumeration: `[USB] the keyboard's poll failed: transaction error (rc -6), HCINT CHHLTD
       XACTERR; address 3 endpoint 1 IN, full speed through the hub's translator (hub 1 port 2), DATA0`. The
       thirty-second heartbeat adds, when there were any, the keyboard's failed polls by kind, the last one's bits and
       the toggle resets: `[USB]   keyboard's failed polls: transaction error 1, the last HCINT CHHLTD XACTERR;
       toggle set again 1 time (0 refused); no report since its set-up`. With `usb.trace=1` every failed transfer is
       logged in full: the bits after the start split and after each complete split, HCTSIZ (bytes and packets left,
       the PID), HCCHAR, HCSPLT and the frame number, and the keyboard's first twenty NAKed polls after a set-up and one
       in ten thousand after that, so the owner's log shows what a NAK really carried. `usb.trace=2` also resets the
       keyboard's toggle every ten seconds, to try that path where nothing fails (the testbed). Setup and Recovery
       lists the option under Debug.
   - *Tested.* `tools/usb_hcint_test.c` (in `make -C mac check`, 62 checks): the bit order (a NAK beside XFERCOMPL is
     a completed transfer, beside XACTERR an error; STALL before the errors), the names, which outcomes ask for a
     toggle reset, and the watch (the owner's case: one failure, a reset at once, a second one not before a second
     has passed, one enumeration at 20 s and no second; none for a keyboard that never failed or has sent a report;
     a plug allows one more; the millisecond counter's wrap). QEMU (the solo board, System 7.1): with QEMU's hub, `usb-kbd`, `usb-mouse` and an
     HFS `usb-storage` stick, and `usb.trace=2`: `[USB] keyboard at address 2, interface 0, endpoint 1 IN, every 10
     ms, full speed: SET_IDLE taken, LEDs taken`; the sampled NAKs read `HCINT CHHLTD NAK`; the toggle reset every ten
     seconds went out each time and QEMU's HID model refused it (it STALLs CLEAR_FEATURE(ENDPOINT_HALT), which it does
     not implement; a real keyboard must take it), the host's toggle went to DATA0 all the same, and the keys typed
     after twenty of those resets reached the Finder (Command-N made a new folder; 16 reports), the monitor's
     `mouse_move 20 12` eight times moved the pointer by exactly (160, 96) as in item 40, and the stick mounted as
     USBSTICK on the desktop. With the keyboard alone and no option: only the set-up line and the heartbeats, no
     failed transfer, 18 reports, the typed name in the Finder. What QEMU cannot show: a failed poll (its DWC2 model
     never fails one), so the resync after a real failure and the rescue enumeration ran only in the host test.
   - *Only the owner's Pi can say* whether this cures it: QEMU's DWC2 model has no transaction translator, no
     split transactions and no data toggles to lose. What to look for after a power-on with the keyboard plugged in:
     the `[USB] keyboard at address ...` line (SET_IDLE and the LEDs taken or refused); any `[USB] the keyboard's
     poll failed: ...` line, which names the bits; then either `its data toggle set again` and reports (`ok` growing
     in the heartbeat when keys are pressed), or 20 seconds later `the keyboard has sent no report in 20 s since its
     set-up ... enumerating again`, and whether the keyboard works after that. If it still does not, a start with
     `usb.trace=1` (Setup and Recovery, Diagnostics, for one start) logs the failing poll's every split and the bits
     the NAKs carry.
   - *USB flash drives (paused by the owner the same day).* The owner's SanDisk "3.2 Gen1" (0781:55b1, 128 GB, high
     speed behind the LAN9514) enumerates and is configured, but its first command block (the 31-byte bulk OUT for
     INQUIRY) fails every time, also after the bulk-only reset recovery. The work on it is paused; only the log was
     changed, so that the next try says why: the reset recovery's line now carries the bits and registers of the
     command's failed transfer (`[USB] disk 0: the command block did not go (the transfer's HCINT CHHLTD XACTERR,
     HCTSIZ ..., HCCHAR ...): reset recovery ...`; "no transfer failed" when the stick answered but not with a CSW),
     and `usb.trace=1` logs every failed transfer of a stick. A separate commit, which can be left out. Findings from reading `psmac_usbdisk.c`'s
     `xfer` against Linux and Circle, for when the work resumes (not changed):
     - A halted channel without XFERCOMPL is a failure at once, except STALL: no retry. Linux and Circle retry a bulk
       transaction error up to three times, and Linux resets the error count when the halt also shows NYET, NAK or
       ACK after a PING ("XactErr with NYET/NAK/ACK", the OUT NAK enhancement of DWC2 cores from 2.71a; the BCM2837's
       is 2.80a). A high-speed stick that answers its first OUT with NAK or NYET and then PING is the likeliest
       difference from the control transfers, which work (a SETUP is never NAKed).
     - A retry has to restart from what was taken: bytes and packets left from HCTSIZ, the toggle from HCTSIZ's PID,
       and for a high-speed OUT the DOPNG bit (HCTSIZ bit 31) so that the channel PINGs first.
     - Checked and not the cause by reading: the CBW buffer is 64-byte aligned and cleaned before the transfer; the
       endpoint numbers and the 512-byte packet size come from the descriptor (the CLEAR_FEATUREs on them are
       taken); the toggles are DATA0 after SET_CONFIGURATION and after each CLEAR_FEATURE; a high-speed device behind
       the high-speed hub gets no split; the non-periodic TX FIFO (256 words) holds a 512-byte packet.
     - Also to do then: the 128 GB exFAT stick's view (item 97 stage 2), which the owner wants for moving files
       between the Mac and other machines, and what the Mac is told about a stick that carries no disk image.

131. **The edge jump: the pointer to the other screen anywhere along the side (23 November).** The owner, with the SE's
   own screen at (-512,0)-(0,342) beside the 2560 by 1440 HDMI screen: "When I move the mouse to the small screen I need
   to precisely match its position in Monitors. Can we just have it so moving to the side where the screen is moves the
   mouse regardless." The ROM crosses between screens only where they touch, here the top 342 of HDMI's 1440 rows.
   - *Where to do it.* Every source of movement ends in the ROM's cursor task (IIci ROM $4082DF94, through JCrsrTask,
     $8EE, called by the vertical-blank handler of the cursor's screen at $4080A33E): the ADB mouse handler only adds
     to MTemp and sets CrsrNew = CrsrCouple ($4080AB26), .PiInput sets MTemp and RawMouse for USB, Bluetooth and the
     remote. The task moves RawMouse by the accelerated difference, pins it to CrsrPin, and on a point past an edge
     searches the device list for a screen holding it ($4082E14A; found: CrsrDevice, CrsrPin ($4082E510) and the
     cursor's depth change and it moves there). A VBL task of our own could not see the push: by the time it ran the
     cursor task had usually pinned MTemp back to the edge, and the order of the two is the hardware's. So .PiInput,
     which is on every board under System 6 and 7 from the declaration ROM, puts a cursor task in front of the ROM's:
     before it, MTemp past an edge and on no screen, with a screen on that side, becomes the proportional point on that
     screen (MTemp, RawMouse, CrsrNew = CrsrCouple, then the ROM's task makes the move); after it, a crossing the ROM
     made where the screens touch is moved along the edge to the same proportion, so both ways and every height map
     alike. Remote absolute moves (flagged by .PiInput) and points far from the edge are left alone; a 4-pixel inset
     and a 10-tick dead time after a wall jump keep the pointer from bouncing back. The hook goes in from the VBL task
     and is put back in front should something take the vector without calling it (a reentrancy guard keeps a chain
     that calls ours from looping). `mac.edgejump=off` sets bit 0 of the input ring's new `options` word (the
     long at offset 28 that was padding; alice_psmac.h `ALICE_IN_OPT_NOEDGE`), which the hook reads each time;
     psmac_diag.c lists the option under Display. docs/10 "The edge jump" has the whole of it.
   - *Tested* in MAME's SE (System 7.1, HDMI 1024 by 768 to the right of the SE's screen) with a new scripted mouse,
     `mac.inputedge=SECONDS`: across the touching part at y 100 to HDMI's y 225, against HDMI's left edge at y 725
     onto the SE's screen at (507,323), and back to y 725, before the Finder and with it; the remote's absolute moves
     near the edge landed where they were put; `mac.edgejump=off` kept the wall. Not yet seen: the SE's own ADB mouse
     (MAME's SE gave no mouse input here), the owner's 2560 by 1440 arrangement, System 6, and the feel of the inset
     and dead time on hardware. The owner needs the new declaration ROM (its .PiInput) as well as the kernel; with the
     new declaration ROM and an older kernel the jump is simply on.

132. **The Aurora68 PC Card: a PC in a window on the Mac's desktop (23 November).** The owner: "Aurora86 needs to run in a
   window on the Mac desktop." Aurora86 (a project beside this one: Bochs 3.1 with Libreboot's QEMU x86 firmware, built as
   `libaurora86.a` with this kernel's own flags, whose only outside names are six `a86_host_*` functions) had planned the
   card (its `docs/DESIGN.md`, "P3: the window"); this is the card as built. docs/19-pc-card.md has the whole of it.
   - *The pieces.* `psmac_pc.c`/`.h` (the card: slot $D's window and declaration ROM with the driver `.A68PC`, the block
     'A68P', the PC's memory, files, start, slices, drawing, input), `mac/a68pc.s` (`.A68PC`), `mac/a68pc/pc.c` (the program
     **Aurora68 PC**), `tools/mkpcfont.py` (misc-fixed's 6 x 13 and 6 x 12, public domain, in code page 437),
     `tools/mac/mkpcdeclrom.py`. Only with `-DPSMAC_PC=ON -DAURORA86_DIR=...`; every hook in a shared file
     (`psmac_bus.c`, `psmac_mmu.c`, `psmac_usb.c`, `psmac_card.c`, `psmb.h`, `psmac_diag.c`) is inside `#ifdef PSMAC_PC`.
     Checked: the kernel from the commit before the card and from the card's tree with the option off, both built outside git
     with the same `SOURCE_DATE_EPOCH` (the version string and `__DATE__`/`__TIME__` otherwise differ, and with them, through
     the linker's merged strings, thousands of words), are the same `Emu68.img`, byte for byte.
   - *Shared with the video card.* The window's visRgn as rectangles, the box around the pointer and the menu-down test moved
     out of `psmac_video.c` and `psmac_videocard.c` into `psmac_wclip.c` (a commit of its own, nothing changed in what they
     do; `tools/vbuf_test.sh` passes as before). The PC card adds one thing of its own: no pointer box while the pointer
     is hidden (CrsrVis, $8CC, 0), found in the first QEMU run, where the hidden pointer's box left a black square in the
     middle of the window while the PC had the mouse.
   - *Memory.* The PC needs some 95 MiB besides its RAM and the 12 MiB firmware; the kernel's heap is about 52 MB. So the
     card's memory (window, ROM page, `pc.ram` + 104 MiB as a TLSF pool of its own: 120 MiB with 16 MB of PC RAM) is carved by
     `psmac_setup_memory` beside the frame buffers and the video card's window. In QEMU: "the PC is built in 220 ms: 16 MB of
     RAM, 104 MiB of its memory in use". Bochs's 30 C++ constructors run with the kernel's own (`start.c`'s `__init_start`
     list) and take their few bytes from the kernel's heap.
   - *Which core.* The design said core 2 on the solo board and the IIci testbed; the IIci testbed's core 2 carries every
     I/O cycle over MAME's bridge, so the PC runs on core 2 on the solo board only (slices of about 2 ms between the service
     loop's turns: the heartbeat and the VIA's time), and on core 1 elsewhere (slices of about 1 ms beside the sound output).
   - *The SE's text is 6 x 12.* 80 x 25 in 6 x 13 is 325 lines; the SE's 342 less the menu bar and a document window's title
     and frame leave 301. Below 366 lines the card uses 6 x 12 (480 x 300); 6 x 13 above.
   - *The host test.* `tools/pccard_test.sh` (in `make -C mac check`, skipped without `AURORA86_DIR`) builds `psmac_pc.c`
     itself on the host with Aurora86's x86-64 library and a page of stand-ins for the kernel, draws into a pretend 512 x 342
     one-bit screen and an 8-bit one, and types into the ring as the program does: Libreboot's banner, FreeDOS 1.4 to its
     installer, "No - Return to DOS", `ver` typed and answered (pictures: `docs/img/pc-card-host-*.png`).
   - *QEMU, the solo board with System 7.1* (`pc=on`, the firmware, VGA BIOS and FreeDOS image as host files through
     semihosting, Aurora68 PC in Startup Items, QEMU's USB keyboard and mouse driven through its monitor): the PC started
     with the kernel, Libreboot's banner and FreeDOS's installer within seconds of the Mac's start (QEMU's clock), the
     driver opened by the Slot Manager ("A68PC: the Aurora68 PC Card's driver is open"), the program's window showing the
     installer at 640 x 480 and at 512 x 342 (one bit, 6 x 13 and 6 x 12), a click capturing ("Aurora68 PC: keyboard and mouse
     to the PC"), Return, Down, Return out of the installer and `ver` typed at `C:\>` and answered, Control-Option-Command-P
     giving them back, the window dragged by its title and redrawn at its new place, the program's About box over the window
     left intact while the PC's cursor blinked behind it, the window redrawn when it went, made smaller with its grow box
     and zoomed back to the PC's natural size (`docs/img/pc-card-qemu-*.png`). Moving QEMU's USB mouse through
     `tools/qemu-mon.py` took 2.5 s a command (it waits for the monitor to fall silent), too slow to hit a 15-pixel box with
     hundreds of small moves before the run ended: a monitor client that sends without waiting did it in seconds.
   - *Speed.* The PC's clock is paced (`clock: sync=both`, `ips=40000000`), so it never runs faster than real time; in QEMU it
     ran at the pace while the firmware and the installer waited (20 MIPS by the Pi's clock with `ips` at 20 M, the core
     mostly idle: "19.9 MIPS, 44 per mille of the core busy, 926 idle"), and 1-2 MIPS with the core busy at FreeDOS's prompt,
     whose keyboard polling (port I/O and interrupts, no HLT) is Bochs's most expensive kind of work; QEMU's translator says
     nothing of a Cortex-A53 (Aurora86's STATUS item 16: about 9-32 MIPS estimated). The card's drawing took 50-250 us a
     picture in QEMU.
   - *Not yet:* the IIci testbed with MAME, the SE board, real hardware; the SD card path (`psmac_card_pc_open/_read`) is
     written but only the semihosting path was run; graphics modes were not exercised (FreeDOS stays in text); attaching
     disks from the program, writing the overlay back, USB keyboards straight to the PC, the keyboard LEDs, HDMI full screen.

133. **The PC card polished: its disks written back, CDs from the Disks menu, the text's first column, the pointer's box, FDAPM
   (23 November).** The first slice of the card (item 132) was tested only in QEMU; before the owner tries it on the SE, five
   things from its first pictures and its "not yet" list. docs/19-pc-card.md has the whole of each.
   - *"D-ROM not configured".* The 640 x 480 picture of the captured PC read "D-ROM not configured" and "one processing startup
     files". The pixels said otherwise: the C was there, its left stroke one pixel from the window's frame line, which it
     joined (misc-fixed's glyphs, and the VGA's, use their cell's first column; the right column is the blank one). No
     offset was wrong; the text had no margin. Now two pixels of paper each side (`TEXT_INSET`, in the colours of the row's
     first and last cells, so the installer's grey title bar runs to the frame), the natural width 484 for 80 columns
     (Aurora68 PC's first window too), and the dirty cells marked through `mark_cells`, which knows the inset. Before the
     PC's first picture the window is the PC's background as its text will be drawn (white on one bit), not black.
   - *The pointer's box.* The box the card leaves alone around the Mac's pointer went back into its one dirty rectangle at
     every picture: drawn once the pointer had moved, but the rectangle then spanned the pointer and the cursor's blinking
     cell (much of the window, 30 times a second). Now the part left out is kept with the box it was left for and drawn at
     once when the box moves or goes, and again 100 ms later (the Mac puts back its saved copy at the VBL after the Mouse
     global changes). The testbed then showed the other half: with text scrolling under the resting pointer at 512 x 342,
     moving the pointer away left two letters blank just right of the box ("CD.ERROR %  RORLEVEL%"). The Mac saves and puts
     back what is under its pointer in whole longs of the frame buffer, 32 pixels at one bit, so what it puts back reaches
     up to 31 pixels beyond the 16-pixel pointer, past a box of 24 each side. `psmac_wclip_cursor_box` now rounds the box
     out to 32 / depth pixels across (64 or 96 wide at one bit, 48 to 54 at 8 bits); the video decoder card shares it, and draws a
     paused, ended or starved film's last picture into the box the same way once the pointer leaves (`pointer_moved`;
     `tools/vbuf_test.sh` passes).
   - *Writing back.* What the PC writes (the overlay, by sector) now goes back into the image file in place: into the file's
     own clusters, listed at its open (`psmac_card_pc_write`, a cluster's sectors per command through `sd_write_run`, under
     the card's lock as the reads are), never growing it or touching a directory entry or FAT sector; through semihosting
     ("r+b") in the testbed. 2 s after the PC's last write to that disk, 10 s after the oldest unsaved sector at most, all of
     it at PC > Power Off and Reset and when an image leaves its drive; 4 ms a turn at most on the PC's core; a failed
     write stops it for that disk and says so. `pc.disk0ro=on` keeps the file as it is. The block's `disk_dirty` counts
     what is not yet written. Found on the way: a `freedos.img` in the card's root was also taken as one of the Mac's disk
     images (every `.img` is), loaded into the Mac's memory and offered to the Finder; images the PC's options name are no
     longer the Mac's (`pc_owns` in `psmac_card.c`).
   - *Disks.* Two hard disks (`pc.disk0=`, `pc.disk1=`), a CD-ROM drive on the second IDE channel (`pc.cd=`), and the
     Disks menu: the options' images and the card root's `.iso` (and `.vhd`, `.hdd`, floppy) files, Look on the Card Again,
     a CD put in or taken out while DOS runs through Aurora86's new `a86_pc_media()` (Bochs's runtime media change).
     FreeDOS 1.4's start finds the empty drive (UDVD2, SHSUCDX: "CD-ROM configured as D:") and reads a CD put in later.
     `tools/mkiso.py` makes the test's CDs (no ISO tool on the machine). Floppies do not work and are refused with the
     reason: SeaBIOS under coreboot registers only the floppy drives coreboot's CBFS lists (`etc/floppy0`, SeaBIOS's
     `hw/floppy.c`; CMOS drive types only in its QEMU builds), Libreboot's QEMU image lists none, and DOS reads floppies
     through the BIOS ("unknown command given to driver" with a drive configured in Bochs and an image in it).
   - *Idle at the prompt.* FreeDOS polls the keyboard at `C:\>` without halting: 999 per mille of the core busy. Its own
     `FDAPM APMDOS` makes DOS halt while it waits, which Bochs's pacing turns into rest: on the host 8 busy and 990 idle; in
     QEMU 993 busy before, 93 busy and 894 idle after. FreeDOS 1.4's `FDAUTO.BAT` has the line as `rem FDAPM APMDOS`; the
     owner removes the `rem` from inside the PC (`edit fdauto.bat`), which the card now saves. Bochs has no cheap way to
     see a polling loop from outside, so nothing in the card does it.
   - *Tested.* On the host (`tools/pccard_test.sh`, in `make -C mac check` with `AURORA86_DIR`): a scratch copy of FreeDOS
     1.4; a file made at `C:\>` read back by a second process (a restarted kernel), and not kept with `pc.disk0ro=on`; two
     CDs put in and taken out in turn and read at D:. In QEMU (solo board, System 7.1, the files on a 64 MiB SD card image
     through `run-solo.sh`'s `CARD=`, not semihosting: the firmware read from the card in about 25 s of QEMU's time): at
     640 x 480 a file written at `C:\>` ("freedos.img: 4 sectors written back to the card (16 ms)"), read after PC > Reset,
     the CD put in from the Disks menu; at 512 x 342 after the kernel was started again with the same card image, the file
     read back and the CD read at D:; `mtype` on the host found the file inside the card image's `freedos.img`. Pictures:
     `docs/img/pc-card-qemu-*-2.png`.

134. **Every program on the SE's own screen: 512 by 342, one bit (23 November).** The owner uses the SE's built-in
   screen as well as the 2560 by 1440 HDMI screen, and the SE's can be the main or the only one (no HDMI attached):
   every Aurora68 program must be usable there. docs/09 "Every program on the SE's own screen" has the table of
   programs and windows, before and after, with the pictures (`docs/img/se512-*.png`).
   - *The runs.* The solo board in QEMU at 512 x 342 (`mac.screen=512x342`, `psmac-512x342.declrom`), one bit, System
     7.1, the programs installed by `aurora68-layout.py`; each program opened through the Agent (`aurora68.py open`),
     its windows read from `/windows` (their structure rectangles, global), its About box from the Apple menu, its
     dialogs by their keys, a picture of the screen each time. Once with main's programs, once with the changed ones.
     Kept places: a 1024 x 768 run of the changed image, each window dragged to (300, 42) and grown to the screen's
     corner, the programs quit (their preferences written), the preferences copied into the other image, then both at
     512 x 342. Play needs a sound output to stay open: `mac.audiodump=/dev/null`.
   - *Found.* Bluetooth's window 320 high at 40, its bottom at 362; Screens 600 wide; Colour put at (660, 40), off the
     only screen, and waiting for a click nobody could make; with the HDMI screen main it went on the SE's screen at
     600 x 400. Play's About text ran under its OK button (228 pixels given). Video's About and "not an MPEG-1 film"
     lines past its window's edge, and without the card a 420-pixel line in a 320-pixel window. Places kept from a
     larger screen were taken back when 40 pixels of the title bar showed: Slots and Display at (42, 300)-(758, 1018),
     Status's compact view to 535, their grow and zoom boxes out of reach. Video's film window and the PC window sized
     by the desktop's bounding box, which with the HDMI screen beside the SE's is 3072 x 1440. Wrong Pascal-string
     length bytes in the assembly programs: Wi-Fi's scan heading cut at "Secu", Ping's "installed?" without its "?",
     Colour's last word one letter short, Network's "Pi: fw = " a byte too long. Network, Ping, Wi-Fi, Log, Status,
     Display (its alerts and "Keep this resolution?"), Play's player, Library and Open URL, Video's window and the PC's
     already fitted.
   - *Changed.* `mac/c/screens.h` (new, header only: the screens, the one a window is mostly on, its room below the
     menu bar and a title bar, `scr_fit`); Slots, Status, Display, Play and its Library fit a kept place to its screen;
     Video and the PC size by their own screen and move to lie on it; Log and Play zoom on their own screen; Play's
     message boxes measure their text (`text_lines`, TextBox's word wrap) and widen where 340 pixels would be too tall;
     Video's status line ends at the window's edge with an ellipsis, shorter About and error lines, the no-card text on
     three lines; Bluetooth 472 x 296, its lists stopped above the status line, as Wi-Fi's; Screens 496 wide, two lines a
     screen; Colour on a second screen only where it has room (640 x 460), else on the main screen as large as fits,
     the picture scaled, and a line in one bit saying the colours show as black or white (on the way: its 16-grey row
     had fallen through into the new placement code, found in the first picture with the grey row missing). The Wi-Fi
     and Bluetooth menus' icons, which at 512 pixels sit where a long menu bar ends, are the menu-bar clock's branch's.
   - *Rebuilt:* Bluetooth, Colour, Display, Log, Network, PC, Ping (with the release's PEER setting), Play,
     Screens, Slots, Status, Video, Wi-Fi. `make -C mac check` passes.
   - *Not verified:* two screens at once (the solo board has one): the HDMI screen main with a window moved to the SE's,
     Colour's choice of screen, the zoom boxes on the second screen, are read from the code, not run; the SE board in
     MAME; Play's dialogs that need a server or a station; Video with a film; RiptidePrefs, Lagoon and Octavo were not
     installed in the image and not looked at.

135. **A clock in the menu bar, and the extras placed by the program's menus (23 November).** The owner: "a clock
   extension next to wifi that shows time and lets me adjust how it is shown, similar to what macOS has". docs/09
   "Aurora68 Menu Extras" has the whole of it.
   - *One extension.* The clock went into the WiFi and Bluetooth menus' INIT (`mac/wifimenu/clock.c`), not beside it:
     two INITs patching `_DrawMenuBar` to draw at the same place would fight. Renamed **Aurora68 Menu Extras**
     (`Aurora68-MenuExtras.bin`, creator `PSWM` kept). It sorts before "Aurora68 Wi-Fi & Bluetooth", so at start it
     moves any other `PSWM` INIT in Extensions or the System Folder into "Extensions (Disabled)" before the Start
     Manager reaches it; `aurora68-layout.py install` also takes the old name out.
   - *The clock.* The time in the system font, or a 15-pixel analog face; the options of macOS's Clock (the date, the
     day of the week, AM/PM, the 24-hour clock, seconds, flashing separators); the region's formats from 'itl0'
     (timeCycle, hrLeadingZ, timeSep, mornStr/eveStr, dateOrder) and names from 'itl1' (cut to abbrLen); the menu's
     first line from IUDateString's long date. Drawn in srcCopy text mode (each glyph's box painted, nothing erased
     first: no flicker), once a minute or once a second, never while a menu is down (MBSaveLoc's lastMBSave, as in
     item 124). Choices in "Aurora68 Menu Extras Prefs" (Preferences folder, 8 bytes). Date & Time... sends the
     Finder `'FNDR' 'sope'` from the Finder's own GetNextEvent after bringing it to the front: System 7.1's Finder
     ignores `'aevt' 'odoc'` (item 90), and a program that takes no Apple events cannot send one.
   - *Riptide's NTP.* Riptide's `.IPP` copies its status table to a caller in one private Control call (RTMAC_PORT,
     RTCMD_TABLES "42": `struct rt_ctl_status`'s ntp_state and ntp_ago_s), so the menu shows "Last NTP sync: 5
     minutes ago" when the `.IPP` in the unit table is open and answers RTMAC_PING. Nothing in Riptide was changed.
   - *Placement.* The extras stood at fixed distances from the bar's right end; at 512 pixels a program's last menus
     ran under them and the filter took their presses. `bar.c` now reads the menu list at every `_DrawMenuBar`: the
     system menus' left edge (negative IDs) on the right, the program's last title's right edge (its left, its width,
     the gap the menu bar leaves after a title, measured between the program's titles) on the left; the clock, Wi-Fi
     and Bluetooth go right to left from the system menus, seven pixels either side, and drop out in the order
     Bluetooth, Wi-Fi, the clock's long form (the time alone stays), the clock. What is not drawn takes no press.
   - *Two bugs of the drawing found on the way.* After a PopUpMenuSelect the Menu Manager left the Window Manager
     port's clipping narrowed: the clock's highlight was never taken off and nothing it drew afterwards showed. The
     extras now open WMgrPort's clipping over the bar while they draw (`wm_begin`, `wm_end`) and put the old one back.
     And TextFace's Style is passed in a word's low byte, not as a BOOLEAN in the high byte: the first clock came out
     outlined and italic from whatever byte was there. A debug log line ran past an 80-byte buffer on the stack at the
     first start ("bad F-line instruction" at PC $6C656429, "led)" from "Extensions (Disabled)").
   - *Tested* in QEMU (solo board, System 7.1, the remote's testbed channel): at 640 x 480 every clock style, the menu,
     Date & Time opened in the Finder, its Time Formats' 24 hours followed at the next start, choices kept across
     restarts, the clock still while a menu was held down; at 512 x 342 the Finder and Aurora68 Play with the extras
     dropping out one by one, a press two pixels left of the clock reaching the Finder's Special menu, the Wi-Fi and
     Bluetooth menus from their new places; the old extension moved aside. Pictures: `docs/img/menu-extras-*.png`.
     *Not verified:* the NTP line (no Riptide in the test image), System 7.5, other regions' resources, the SE itself.

136. **Bluetooth keyboards and mice in Setup and Recovery, and as early as possible in every start (23 November).** The
   owner: "Can we add Bluetooth connectivity into the early startup also for mouse and keyboards." Early startup is
   Setup and Recovery (items 106, 118, 122): until now a USB keyboard and the page were its only ways in.
   - *What was there already.* The Bluetooth host (src/alice/bt: bt_pi.c, bthost.c, btle.c) runs in core 3's service
     loop in every start, recovery included: nothing in recovery stopped it. The chip's firmware comes from the
     container before core 3 starts, its power line (BT_ON, the firmware's GPIO expander) is apart from the WiFi's
     (WL_ON), and the mailbox they share is already retried while the other holds it, so there is no order between the
     two radios to keep; the access point's `WLC_DOWN`/`WLC_UP` touch only the WiFi half. And a Bluetooth keyboard's
     reports already went where a USB keyboard's go (frf_native_usb_keyboard_boot_report, in_key, psmac_recovery_key):
     into the keyboard menu. What was missing: any sign of Bluetooth on the screens or the page, a way to pair with no
     Mac running (pairing lived in the Mac's Bluetooth menu and `bt.pair=`), and the card: in recovery psmac_card.c's
     own writes stop (the card is the recovery's file layer's), so a pairing made there would never have reached
     `pairings.txt`, and the pending write kept psmac_card_idle false, so every restart from the page waited its full
     ten seconds.
   - *In recovery* (psmac_recovery.c, "Bluetooth"). The network board's Bluetooth block (alice_net.h struct an_bt) is
     what the Mac's Bluetooth menu reads and commands; with no Mac this file is its client, through the same four
     commands (scan, pair, connect, forget; cmd_seq and cmd_done). The screens have a line (ready, the devices
     connected by name and kind, or looking, or pairing) and, while a keyboard pairs, its passkey in large digits (on
     the access point's screen too). The page has a **Bluetooth** tab: the state, Look for devices, the found devices
     with Pair, the paired ones with Connect and Forget, the passkey in a box; Overview has a Bluetooth line. The API:
     `GET /r/bt`, `POST /r/bt/scan`, `POST /r/bt/pair|connect|forget?addr=AA:BB:CC:DD:EE:FF` (409 while Bluetooth is
     off, starting or busy with the command before; 404 for a device that is not paired). `aurora68.py recovery bt
     [show|scan|pair ADDR|connect ADDR|forget ADDR]` waits for the scan, prints the passkey while a keyboard pairs and
     the result. The keyboard menu has a twelfth item, "Bluetooth keyboards and mice": Look for devices, each device
     found (Return pairs), each paired one (Return connects, Backspace twice forgets). A pairing goes to `pairings.txt`
     through the recovery's file layer (`psmac_card_pairings_take`, then `psmac_card_rec_put`: a temporary, read back,
     and the swap), between uploads and card tests, in the format bt_pi.c writes, so the next start reconnects it. The
     report bundle has a Bluetooth part: the state, each paired device's name, kind, LE or not, connected or not, the
     last two bytes of its address; no keys (pairings.txt is not in the bundle; the log's `bt.dev=` words are scrubbed
     as before).
   - *A mouse.* No pointer is drawn (the screens are text, and the SE's 512 x 342 one-bit one has 21 rows): a mouse
     moves through the menu instead, `psmac_recovery_mouse` in front of the input ring: about half a centimetre up or
     down (120 counts) or a notch of the wheel is Up or Down, the button Return, the right button Esc. With it alone the
     menu's restarts, the access point, the Bluetooth list (pairing a keyboard) and the bus check's "any key" work; a
     WiFi password needs a keyboard.
   - *Early in a normal start: what decides when a key reaches the Mac.* Three things, in order.
     1. *.PiInput dropped every key held before it opened, and opens too late anyway.* The driver starts from an
        empty ring (piinput.s, "start from now: drop what happened before boot"), and a keyboard reports only changes:
        a Shift held from power-on for "Extensions off", or the Option or Command keys of the other startup
        combinations, had been reported before the driver existed and was never seen, from a Bluetooth or a USB
        keyboard alike. Now when the ring's attached word comes on (in_attach_poll, alice_psmac.c) the modifiers and
        every key held are put in again as if pressed then. That alone was not enough (the test below): the System
        decides "Extensions off" before .PiInput opens. What it reads is KeyMap, sixteen bytes of the Mac's low memory
        at $174 (code k at byte k >> 3, bit k & 7, item 39), and the Mac's RAM is the Pi's: so from the Mac's first
        driver Open (its low memory set up, the RAM test long over) until .PiInput opens, the kernel keeps the keys
        held on the Pi's keyboards set in KeyMap every hundredth of a second (in_keymap_poll: the modifiers by the HID
        byte, with `mac.altcmd=`, the keys by the ADB code table the recovery menu uses), and takes its own bits out
        again when they are let go, the ROM's own ADB keyboard's left alone. Only in the Mac's first start after
        power-on: a restart from the Finder runs the ROM's tests again over that memory.
     2. *The firmware's download.* bthost sent the .hcd at 115200 baud: the 3B's BCM43430A1.hcd is about 37 KB,
        some 3.3 s of every start before any device could connect. Linux sends it at the line's working speed
        (hci_bcm; Raspberry Pi OS's hciattach at 921600 "noflow" on the 3B): the vendor's Update UART Baud Rate
        (0xFC18), answered at the old speed, the PL011 following, the records at the new speed (each answered by a
        seven-byte Command Complete, so no flow control is needed), and back to 115200 with the chip after
        Launch_RAM. bthost now does the same at 921600 (`bt.fwbaud=`; 115200 or 0 the old way): about 0.45 s. A chip
        that refuses the speed gets the download at 115200; one that fails during it is powered off and tried once
        more at 115200 before the chip's own firmware is the last resort, as before.
     3. *The page scan.* A paired Classic keyboard that wakes calls the Pi; the controller looked for such calls
        11.25 ms in every 1.28 s, the default. Now every 160 ms and interlaced (Linux's "fast connectable"), so the
        call is answered in a tenth of a second rather than up to a second and a half.
     By the code, on the Pi: Bluetooth's part starts when core 3's loop begins (the card's pairings are read in its
     first pass); BT_ON low, then high, 270 ms; the chip's reset and ROM questions, some 0.2 s; the firmware, 3.3 s at
     115200 and now about 0.45 s; Launch_RAM's 250 ms and the reset's 100 ms; the set-up, sixteen commands. So the host
     is ready about 1.3 s after core 3 starts instead of about 4.2 s, a paired keyboard that is awake (a key pressed)
     is connected some 0.1 to 0.5 s after it calls, and an LE mouse as soon as it advertises. The Mac's first driver
     opens seconds later still (after the ROM's tests and the boot blocks), which is when KeyMap starts to be kept.
     The log says when: `[BOOT] t=...` lines (from power-on, psmac_boot.c) for "Bluetooth: the chip is powered, its
     start-up begins", "Bluetooth: ready, N paired", "Bluetooth: NAME connected (keyboard|mouse[, LE])", "Bluetooth:
     the first key from a Bluetooth keyboard", "the first report from a Bluetooth mouse" and ".PiInput opened:
     keyboards and mice reach the Mac; N key(s) and modifiers MM held, given to it again"; and `[BT] firmware: N
     records sent in M ms at B baud`.
   - *The open issue "Bluetooth mouse stopped reconnecting on the Pi 3B".* Without the Pi there is no log of it, so
     this is the cause the code shows, and it fits "the 3B": a bonded LE device that gave its IRK at pairing
     advertises afterwards with a resolvable private address, a new one every few minutes. btle.c put its identity
     address in the controller's accept list and its IRK in the resolving list and waited for the controller to
     connect it. Resolving lists (LL Privacy) are Bluetooth 4.2; the 3B's BCM43438 is a 4.1 controller and answers
     those commands "unknown command" (status 1), which btle.c logged and otherwise ignored, and its accept list then
     waits for an address the mouse never uses again. A mouse that reconnected while it still had the address it
     paired with stops doing so once it changes it, or after it sleeps. Now a refusal of the resolving list's
     commands marks the controller (`no_resolv`), and while such a device is away the host runs a passive LE scan of
     its own (a 30 ms window every 60 ms, as Linux's background scan), resolves each connectable advertisement's address with every
     IRK (ah, Core Vol 3 Part H 2.2.2, with an AES-128 of its own in btle.c, a few microseconds, so a directed
     advertisement's 1.28 s are not lost to the controller's LE Encrypt queue) and connects the device at the address
     it used; the link is then recognised as the bonded device's (its identity address) and encrypted with its stored
     key, where before a link from an unknown address was dropped as "not paired". A 3B+ or Pi 4 (4.2 and later) keeps
     the accept list. Other reconnect paths looked at: Classic devices call the Pi themselves (page scan, faster now);
     link keys are kept and offered as before; a device that has forgotten the Pi fails authentication and must be
     paired again (the log says so).
   - *Tested* on the host: `tools/bt_test.c` (run by `make -C mac check`, 29 checks) runs bthost.c and btle.c against a
     scripted controller: AES-128 against FIPS-197 C.1, ah against the specification's D.7 example (IRK ec0234a3...,
     prand 708194, hash 0dfbaa, the same as openssl's AES), a wrong hash and a static address not taken; a 4.1
     controller: the missing resolving list noticed, the passive scan on, an address that does not resolve left alone,
     ADV_DIRECT_IND from the private address answered with LE Create Connection to it, the link taken as the bonded
     mouse's and encrypted with its Rand, EDIV and LTK, the scan again after a supervision timeout, a connection not
     answered in 4 s cancelled; a 4.2 controller: the accept list as before; the firmware: Update UART Baud Rate
     921600 before the minidriver, the line at 921600 and back to 115200 after Launch_RAM, a refusal keeping 115200;
     page scan 160 ms / 11.25 ms, interlaced, set before scanning is switched on.
     In QEMU (the solo board, a FAT16 card image, `mac.btsim=1`, the simulated Bluetooth host, extended for this: it
     keeps its pairings in pairings.txt and reads them back, and `mac.btsimkeys=S:TOKENS` types and moves where
     bt_pi.c's HID reports go): a recovery start (recovery.txt on the card) with the simulated mouse paired: `GET /r/bt`
     and `aurora68.py recovery bt show` listed it; `bt scan` waited and listed the keyboard, the mouse and the
     headphones; `POST /r/bt/pair` for the keyboard put passkey 123456 into `/r/bt` and onto both screens in large
     digits (`docs/img/recovery-bt-passkey-se.png`, the compact Mac's screen as `/r/screen.pbm` photographs it), then
     "paired and connected" and "pairings.txt written, 2 devices"; the file read back with its `bt.dev=` lines (the
     page serves pairings.txt with the keys as `***`, as cmdline.txt's password); pairing the headphones refused by the
     host; 404 to connect a device not paired, 400 to a bad address, 401 without the PIN. Then the simulated keyboard
     (now connected; `mac.btsimkeys=` waits for it) opened the keyboard menu, went down to "Bluetooth keyboards and
     mice", opened it and started a scan ("Bluetooth: look for devices" from the menu), Esc twice; then the simulated
     mouse alone: a click opened the menu, eleven moves down reached the Bluetooth item, a click opened it, a click
     scanned, the right button twice closed it (the screens photographed between: the menu's selection follows the
     mouse). `bt forget` of the mouse from the command line, and pairings.txt with one device. The bundle's Bluetooth
     part (names, kinds, "..:22:11", no keys; a search of the whole bundle for the simulated key's bytes found none).
     "Restart normally": the watchdog restart, a normal start, "[CARD] pairings.txt: 156 bytes", the simulated host
     "Magic Keyboard paired (pairings.txt): it reconnects in a second" and `[BOOT] t=41.494s Bluetooth (simulated): a
     paired device connected`, one second after its host was up (t=40.494 s; QEMU's t counts from QEMU's start, and
     this second start began at 40.076 s). The Bluetooth tab in headless Chrome at phone width, with the testbed's
     answers (`docs/img/recovery-bt-page.png`).
     *Shift held from power-on* (the second start's card, `mac.btsimkeys=0:shift`: the simulated keyboard reconnected
     from pairings.txt at t=1.4 s and held Shift). First without the KeyMap part: the replay worked (".PiInput opened
     ... modifiers 02 held, given to it again" at t=27.0 s) but System 7.1 had already decided: "Welcome to Macintosh"
     without "Extensions off", PiDisk INIT ran at t=28.5 s. .PiInput opens only some 1.5 s before the first INIT, after
     the System has looked. Hence the KeyMap part (in_keymap_poll, alice_psmac.c): from the Mac's first driver Open
     (t=13.9 s here, "keys held on the Pi's keyboards put into the Mac's KeyMap") until .PiInput opened (t=29.4 s), and
     then: **"Welcome to Macintosh. Extensions off."** (`docs/img/bt-shift-extensions-off.png`), no INIT's log line at
     all, the Finder at t=31.0 s without its Startup Items. The testbed's timings: the Mac's first driver Open about
     13.5 s after kernel entry, .PiInput about 27-29 s, the Finder about 31 s (QEMU on four host cores; the Pi is faster).
     `make -C mac check` passes.
   - *Not verified here (the owner's Pi):* a real chip taking 921600 for its firmware (Linux does exactly this on the
     3B, and a failure falls back by itself); real pairing and its passkey; the scan of a real 4.1 controller and a
     real mouse's private address (the log's "the controller has no resolving list" and "advertises as ... (resolved
     with its IRK): connecting" lines are the ones to look for); the reconnect times on the SE. What to send: the
     `[BOOT] t=` lines above and the `[BT]` lines of a start with the keyboard and mouse switched on before the Pi.
     Command-Option-P-R is the ROM's own check, made early and on its ADB keyboard; whether the IIci ROM also sees it
     in KeyMap, where the kernel and .PiInput put the Pi's keys, was not tried (the testbed showed Shift). On the solo
     and SE boards the parameter RAM is `pram.bin` on the card (item 51), and deleting it on Setup and
     Recovery's Files tab is the sure way to the same result. The Option key's combinations are read from KeyMap as
     Shift is, so they should work the same way; not tried either.

137. **The Aurora68 Apple II Card: an Apple II in a window, and the guest scheduler (23 November).** The owner's answers
   for Aurora65 (the Apple II project beside this one): the 8-bit machines first, 1:1 on the SE's screen, the front
   window's machine first when the PC and the Apple share a core, ROM dumps of the owner's own machines. docs/20-apple-ii-card.md
   has the whole card; Aurora65's docs/STATUS.md item 19 the Apple's side.
   - *The card* (`psmac_a2.c`, only with `-DPSMAC_A2=ON -DAURORA65_DIR=...`, `a2=on`): slot $E (free in every branch),
     its window at `$FE000000`/`$FEE00000`, a declaration ROM carrying `.A68A2` (`mac/a68apple.s`: `.A68PC`'s code, the
     block laid out as the PC card's), a 16 MiB pool of the Pi's RAM after the PC card's. The ROM from the card by
     model, identified by the chips' CRC-32s of Aurora65's `romcheck.py`, its SHA-256 logged, refused in words when
     missing. Disk images through `a65_io` with the PC card's sector overlay and write-back schedule (2 s, 10 s, at once
     at power off, reset, eject, a change of model); `psmac_card_pc_write` now writes an image's short last sector whole.
     The picture: 280 x 192 at 1:1 on one bit (hires as a monochrome monitor shows it, lores dithered), 80 columns from
     the cells at 6 x 8, scaled as a choice, 560 x 384 or a whole multiple on deeper screens. The speaker into
     `psmac_audio.c` as a sixth source.
   - *The guest scheduler* (`psmac_guest.c`): the two call sites of `psmac_pc_poll` call `psmac_guest_poll(core)`; the PC
     card split into service, ready and slice with nothing else changed (`tools/pccard_test.sh` passes as before); the
     front window's guest first, the background floor `guest.floor=` (1 by default, 0 the owner's words taken strictly:
     not chosen yet). Aurora68 PC 1.1 sets its block's new `front` word.
   - *The program* Aurora68 Apple II (`mac/a68apple/apple.c`): menus Apple II (power, reset, restart cold, pause, the five
     models), Disks, View, Keyboard; keys to the Apple while its window is in front, Command Open-Apple, Option
     Solid-Apple, Control-Command-Delete the Apple's Control-Reset (Shift: cold), capture for Command-keys and the mouse
     as the joystick.
   - *Found on the way.* (1) AppendMenu takes "(" anywhere in an item's words as "disabled": "Actual Size (1:1)" and
     "Capture Keyboard and Joystick (Control-Option-Command-A)" came up dimmed in the testbed, and so had Aurora68 PC's
     "Large Text (8 x 16)" and "Capture Keyboard and Mouse (Control-Option-Command-P)" since item 132 (its Keyboard item
     could never be chosen; the key combination worked). Such items get their words through SetItem now, in both
     programs. (2) Aurora65's test ROM had its `stop` entry two bytes off ($F815, documented $F813), so a test disk's
     last `jmp $F813` went back to scanning the slots: fixed there.
   - *Tested.* `tools/guest_test.c` (the rule, turn by turn, `guest.floor` 0, 1 and 4) and `tools/a2card_test.sh` (the
     card's own file with Aurora65's host library: boot and typing at 512 x 342, every pixel of a hires picture at 1:1,
     80 columns, 32-bit colour at x 2, the II+, a block written back into its file, the Disks commands, a change of
     model, no ROM refused; with Aurora86's too, both cards through the scheduler), both in `make -C mac check`. In QEMU
     (solo board, System 7.1, Aurora68 Apple II and Aurora68 PC in Startup Items, the files through semihosting): at 640 x
     480 both cards running on core 2, the Apple's window brought to the front over the PC's and back (the `[GUEST]` line
     following: "Apple II on core 2 (front)", then "PC on core 2 (front)"), each card clipped to its own window's visible
     region, `hello A2` typed into the Apple, the Disks menu ejecting test.dsk and putting hires.dsk into drive 1,
     Restart Cold from the menu and the hires picture at 1:1; at 512 x 342 the Disks menu putting `test.hdv` into HD1,
     Shift-Control-Command-Delete restarting cold, the Apple's boot block writing its block and the card writing it back
     into the host's file 2 s later ("A65W" found there), the pointer's box redrawn when it moved, View > Scaled with the
     window grown; a second 512 x 342 run with both programs: hires at 1:1 behind the fixed View menu, White on Black,
     Aurora68 PC's Keyboard item enabled. The Apple kept its own speed (1000 per mille) beside the PC once both had started. Pictures:
     `docs/img/a2-card-*.png`. The normal kernel: built from main and from this branch with the same `SOURCE_DATE_EPOCH`
     in the same place, the same `Emu68.img` byte for byte.
   - *Not verified:* the SE board, the IIci testbed, real hardware, the SD card path, the owner's Apple ROMs, the speaker
     heard (its samples are counted on the host only), the Disk II writing (our test disks only read), the IIgs.

138. **The PC card on the owner's SE: drawing after its program quit, the two screens, the mouse, the sound, the missing
   disk; the Apple II card's window the same way (23 November).** The first PC kernel on the owner's real SE (`pc=on
   pc.disk0=freedos.img`, the SE's own 512 x 342 screen main at 0,0, the 2560 x 1440 HDMI screen to its right) showed five
   things. docs/19-pc-card.md "The owner's SE" has each in full; docs/20 "When the program goes" the Apple II card's.
   - *The PC's screen on the desktop, over and under the Finder's windows, after Aurora68 PC had quit.* Cause, read in the
     code: the program's main loop ended with `capture(0)` and told the card nothing; the card went on drawing at the last
     place through `vis_rgn`, the handle of a window whose heap had gone, freed memory read as a region, and the heartbeat
     counted pictures. Now both sides. The program (Aurora68 PC 1.2) says `prog = A68P_PROG_LIVE`, adds 1 to `alive` at every
     turn of its event loop and its boxes' loops, and before it quits says `A68P_PROG_GONE`, takes the region back and sends
     `A68P_C_NOWINDOW` (the driver waits for the card's answer); a patch on `ExitToShell` says GONE on any other way out and
     puts the trap back. The card draws only while `alive` moves (a second standing still: nothing), only with a region
     once a program says LIVE, only through a region `psmac_wclip_rgn_ok` reads as live (master pointer, the block's tag
     and relative handle and size, the zone's `bkLim`, `rgnSize`, the box inside the window, the last $7FFF), and lets go
     of every key and button. The video decoder card refuses dead regions too (its programs stop the film when they quit
     normally; a crash left it a handle into freed memory, drawn through whenever the pointer moved over a paused film).
   - *The two screens.* The mapping was right in both arrangements (`tools/pcplace_test.c`, new, no Aurora86 needed: the
     program's own lines, now `mac/a68pc/place.h`, against a pretend Mac memory, the SE's screen main with HDMI to its
     right, raised, HDMI main with the SE's either side, 32-bit and 24-bit, 61 checks). Changed: the window's screen is
     the one holding most of it (it was the one under the content's top left: a window mostly on HDMI whose left edge lay on
     the SE was drawn on the SE alone, a strip of the first letters of its lines at the SE's right edge, which may be the
     strip the owner saw), and the pointer's box masks master pointers in 24-bit mode (the test failed four checks with
     the old code: no box at all in 24-bit mode).
   - *The mouse selecting icons.* No path from the card or the program into the Mac's input was found (the card's input
     goes only to the PC; `.PiInput` reads only the service core's USB and Bluetooth ring; the program writes only MTemp,
     RawMouse and CrsrNew while captured, and capture ends on quit, deactivate, suspend, a menu, a drag, any click outside
     the content). Not reproduced. Fixed what was found: the card let go of the PC's keys but not its mouse buttons; now
     both, on `A68P_IN_RELEASE`, on the window going and on the loop stopping. The PC's text drawn at 30 pictures a second
     over the Finder's icons on a one-bit screen would itself look like icons selected as the pointer moves.
   - *HDMI noise after the chime.* On the SE board the PC runs on core 1 with the HDMI sound's DMA ring (48 ms); core 2 is
     the SE's bus loop (a slice there would hold every 68k bus cycle), core 3 the service loop. So the PC (and the Apple II
     card: both are guests of `psmac_guest.c`, merged the same day) stays on core 1 and the sound goes first:
     `psmac_guest_yield` before each guest's service and after its slice, and inside the PC's long work at most once a
     millisecond (in `a86_host_ns`, which Bochs calls several times a millisecond; between disk pieces, write-back runs, 16
     rows of drawing; the firmware 8 KiB at a time); silence in the ring (`psmac_audio_pause`) before the two steps that
     cannot yield (the disks' cluster lists, the build). The heartbeat's audio line now has "core 1's longest wait N ms, M
     over 32 ms". In QEMU (`pc.core=1` on the solo board, `mac.audiodump=/dev/null`): while the PC runs, 3 to 29 ms (no
     measurement of the kernel before this change: the line is new);
     while the firmware loads from QEMU's SD card, which reads about 300 KB/s, 36 to 88 ms (a 64 KiB read in one piece had
     made 200 to 360 ms); a real card reads 8 KiB in well under a millisecond.
   - *"No bootable device".* The lookup was not the cause as far as can be read and run: `psmac_card_pc_open` matches a
     root file's long or 8.3 name in any case, and in QEMU a FAT32 card image with `freedos.img` in its root (put there
     by mtools, which writes it as an 8.3 entry with the lower-case flags, as Setup and Recovery's `put` leaves it after
     renaming `aurora68.up` in place) was found ("freedos.img: 32768 KB, a hard disk") and booted FreeDOS's installer.
     Setup and Recovery's own upload could not be run in this testbed run (its network found no USB Ethernet in QEMU).
     Now the reason is said: the disks block's `note`, which Aurora68 PC shows in a box over its window once, a heartbeat
     line `[PC]   disks: ...`, and the log; a missing file is listed with the root's image files. Found on the way: option
     values ended only at a space, so a `cmdline.txt` with Windows line ends would hand over `freedos.img\r` as the last
     word; `psmac_option` and `pc_owns` now end a value at any white space or control character.
   - *The Apple II card* (merged from main during this work) had the same weakness where Aurora68 Apple II is ended
     without quitting normally; the same cure on both sides (Aurora68 Apple II 1.1, `A68A_C_NOWINDOW`, `prog`/`alive`,
     `nodraw`, live regions only, `place.h`).
   - *Tested.* `make -C mac check` with and without `AURORA86_DIR`. `tools/pccard_test.sh` (with Aurora86): the program's
     protocol with a region in a pretend Mac memory: the loop stopping, the heap going, the region's block freed, the
     program quitting: 0 pixels drawn on either screen in the 1.5 s after each; a program again: drawn in the window only;
     two screens (the SE's 512 x 342 one-bit screen 0 and a 1024 x 768 8-bit screen 1): the window on HDMI drawn there in
     its place only (72,496 pixels inside, none outside or on the SE's screen), and on the SE's screen the other way round.
     The same runs against main's `psmac_pc.c`: the stopped loop's window went on being drawn (41 pixels in 1.5 s).
     `tools/a2card_test.sh` (with Aurora65, and the two guests with Aurora86): the same five steps for the Apple, passing.
     QEMU, the solo board, System 7.1, the PC kernel, `pc.core=1`, the files on a 128 MB FAT32 card image, Aurora68 PC in
     Startup Items, the remote control through semihosting: FreeDOS's installer in the window; Command-Q: the desktop
     clean where the window was ("Aurora68 PC's window is gone (it quits): nothing drawn"), picture
     `docs/img/pc-card-qemu-quit.png`; opened again from the Agent: "a window again: drawn"; Force Quit: during its dialog
     the loop stood still and nothing was drawn ("has not turned for 1000 ms"), and after Force Quit "says its window is
     gone" (the ExitToShell patch), the desktop clean. Started again with `pc.disk0=nosuch.img pc.cd=freedos.img`: the box
     over the window at the program's start, "No hard disk: pc.disk0=nosuch.img is neither a host file (the testbed) nor in
     the SD card's root (image files there: freedos.img). No CD: pc.cd=freedos.img is not a CD image (.iso).", the PC's
     picture drawn around it (`docs/img/pc-card-qemu-disk-note.png`).
   - *Not verified:* the SE board and real hardware (the owner's SE is next), the HDMI sound heard (QEMU has no DMA ring:
     only the waits are measured), Setup and Recovery's own upload in QEMU, a crash that the system survives (Force Quit
     was), 24-bit mode and System 6 in QEMU (the host test covers the 24-bit block headers and the pointer's box), the
     Apple II program in QEMU (its host test only), the video decoder card's region check in QEMU.

139. **"It's like I have some key held down": modifier keys left in KeyMap, the input's sources kept apart, and a
   Bluetooth LE mouse beside an LE keyboard (24 November 2026).** The owner's SE (System 7.1), after Aurora68 PC and
   perhaps without it: the Finder behaved as if the mouse button were held or every click had Command held, moving and
   clicking left several icons selected. On the Pi: a Bluetooth LE keyboard that is also a pointer (paired as keyboard
   and mouse, kind 7; its Report Map begins `05 01 09 06 a1 01 85 01`, the heartbeat said "map 247 mouse kbd report"),
   a separate LE mouse (kind 6, a static random address, no IRK) that never came back after a start, and the SE's own
   mouse. Item 138 had found no path from the PC card into the Mac's input; this round looked at the input itself.
   - *The cause found: modifier keys let go on a Pi keyboard stayed down in KeyMap.* A keyboard report that changes only
     the modifier byte reaches `.PiInput` as a key event with usage 0. The driver took the modifiers into its own word
     (G_MODS) and did nothing else; KeyMap ($174), where the ROM's `_PostEvent` reads every event's modifiers (item 39),
     was written only when the driver next posted an event of its own. Shift held for a capital and let go after the
     letter, the way everyone types, left Shift in KeyMap; Command-Q left Command. Every later event the Pi did not post,
     the SE's own mouse's clicks above all (the ROM's ADB driver), then carried Shift or Command: Shift-clicks in the
     Finder, several icons selected, until a key or a click came from the Pi again. And Aurora68 PC's capture key,
     Control-Option-Command-P on the Bluetooth keyboard, left all three down at once, which is why it showed after the
     PC. Reproduced in the testbed (the solo board, System 7.1, the new kernel's `mac.inputmods=70` script through the
     real report path, `mac.inputtrace=40`) with main's declaration ROM: the heartbeat after the three modifiers had been
     let go read `Mac MBState 80 (up), KeyMap Command+Option+Control`, after Shift-H `KeyMap Shift`. With this round's
     `.PiInput`, `KeyMap none` both times, every step traced (`#5 BT0 44:55 key 00 (modifiers alone) mods 0c -> nothing
     posted ... KeyMap Command+Option, of them .PiInput's Command+Option`, and so on down to none).
   - *What else was wrong in the same place.* (1) `.PiInput` wrote all five modifier bits of KeyMap from its own idea at
     every event it posted, so a click with a Bluetooth mouse took away the Shift the SE's own keyboard was holding. Now
     it sets a bit only when it is clear and remembers the bits it set (G_KMOWN), and clears only those: the SE
     keyboard's bits are the ROM's. (2) Every change of the button bits posted an event: left held and right pressed
     was a second mouseDown without a mouseUp, with Command; the right let go a third. Now one mouseDown when the first
     button goes down and one mouseUp when the last comes up; the right button's Command (G_BTNMODS) stays in KeyMap from
     the press to the release, also across keys typed meanwhile. (3) Caps Lock's KeyMap bit followed its toggle only at
     the next posted event; now at once. (4) A mouse event's modifiers lacked Caps Lock.
   - *The kernel: one state per source.* The ring carries one keyboard state and one set of buttons, and every USB and
     Bluetooth device wrote them directly: a USB mouse's report with its button up let go of a Bluetooth mouse's held
     one, two keyboards' modifier bytes overwrote each other, and a device that went away holding something left it. Now
     `alice_psmac.c` keeps each source's last keyboard report and buttons (USB, the testbed's scripts, the four Bluetooth
     links by index, the remote control) and puts their union into the ring (`alice_inmerge.h`, plain C so that the host
     can test it); `psmac_input_gone` lets go of one source's alone: a Bluetooth link's Disconnection Complete (the LE
     path had it for buttons; a Classic boot mouse that went with its button down left it down until this day), the
     chip restarted, a USB enumeration (it released the keyboard, not the mouse). A keyboard's ErrorRollOver report
     (every key 0x01) keeps the keys as they were. bthost.c says which link a report is from (`cur_conn`), bt_pi.c tells
     the kernel. The Bluetooth report parsing was read for a keyboard byte landing in the buttons: a report-mode
     notification goes by its Report Reference id to the keyboard (only ids the Report Map's Keyboard collection
     declares) or to the mouse parser, which takes only the pointer's id, so a keyboard or consumer report is never a
     mouse report; a fourth or fifth button is masked off (`b & 7`). Tested with a combination keyboard's map of the
     owner's shape (`tools/bt_report_test.c`), not found to be a cause.
   - *The startup keys (item 136).* The kernel keeps the keys held on the Pi's keyboards in KeyMap from the Mac's first
     driver Open until `.PiInput` opens. It never wrote a released key (each 10 ms it clears what is no longer held), but
     it stopped without taking its bits out: a Shift held from power-on and let go after `.PiInput` had opened stayed in
     KeyMap, now for good, since `.PiInput` (rightly) leaves bits it did not set. Now the kernel takes its bits out when
     it stops and `.PiInput` is given the keys again as before, setting them as its own. It stops on the ring's attached
     word or, new, the feedback block's magic, which `.PiInput` writes at Open even when its slot interrupt could not be
     installed (then attached never comes); and after two minutes of a talking Mac without `.PiInput` in any case.
   - *Aurora68 PC.* Its capture path was read again: `warp` sets CrsrNew from CrsrCouple and touches nothing else,
     HideCursor and ShowCursor pair up in `capture()`, a click goes to the PC only while captured and its mouseUp too;
     nothing there writes KeyMap or MBState. The PC was the occasion (Control-Option-Command-P, much typing with Shift),
     not the cause. A right-button click in its captured window is a Command-click and gives the mouse back to the Mac,
     as documented; `mac.rightbutton=` changes that.
   - *Right button = Command-click stays the default* (what Apple's multi-button drivers of the day did); new
     `mac.rightbutton=ctrl` (a Control-click, System 7.5's contextual menus) and `none` (a plain click), the input ring's
     options bits 1 and 2.
   - *The trace.* `mac.inputtrace=N` (Setup and Recovery's Diagnostics tab arms it for one start): the first N events,
     one line each once `.PiInput` has taken them: `[INPUT] #12 BT0 44:55 mouse 0,0 buttons 1 (all 1) -> mouseDown,
     MBState 00, modifiers 0000 (none); KeyMap none, of them .PiInput's none`. The source is `USB`, `BT0`..`BT3` with the
     link's address's last two bytes, `test` or `remote`; "all" is the union the Mac got. What `.PiInput` did comes from a
     feedback block it now writes after the ring (alice_psmac.h `struct alice_input_fb`, offset 1056 of the input page):
     per slot the event it posted, MBState and the modifiers word, KeyMap's modifier word after it and the bits it owns;
     its G_MODS, G_BUTTONS, owned bits and the buttons' modifiers. The heartbeat's `[INPUT]` line has every source's
     buttons and held modifiers and keys, `.PiInput`'s state and the Mac's own MBState ($172) and KeyMap modifier keys
     ($17A, read from the Mac's memory, which is the Pi's); it comes at every heartbeat while the trace runs and by itself
     whenever anything is held anywhere, so a photograph of the stuck state says where it sits.
   - *Problem 2: the LE mouse that never came back.* The heartbeat had only `[BT]   running ready: keyboard connected |
     paired 2 found 0 | connected: ` (an empty name: a device brought back from `pairings.txt` had none). Reading
     btle.c's `le_poll`: on the 3B's 4.1 controller (no resolving list, item 136) the host's own passive scan ran only
     while a device *with an IRK* was away. With the keyboard (IRK) connected and only the mouse (static address, no
     IRK) away, the scan stopped and an LE Create Connection to the controller's accept list was left out instead,
     with no timeout; the BCM43438, already central of one LE link, never answered it, and no line in the log said
     anything about the mouse. The own scan, which matches static and identity addresses as well as private ones, now
     serves every paired LE device that is away on such a controller (as Linux's background scan does); the accept list
     stays for controllers with the resolving list. The scan filters duplicates, so it is started afresh every 30 s
     while a device is away (one advertisement that came at a bad moment would otherwise be the only one heard). Other
     suspects read: the accept list is cancelled before it is rewritten; ADV_DIRECT_IND is connectable and taken;
     `le_init_until`'s backoffs (300 ms to 5 s) all expire (`due` is wrap-safe); a refused or failed connection is now
     logged with its words (`LE connection failed (62: connection failed to be established)`).
   - *The Bluetooth heartbeat.* Connected devices by name (now also read back from `pairings.txt`'s comment lines, or
     taken from an advertisement), else kind and the address's last two bytes. And one line per paired device that is
     not connected: `[BT]   away: "BT Mouse" mouse LE ..44:55, static random address, no IRK: LE: the host's own scan
     listens for it | heard 12 s ago, ADV_IND from a random address ..44:55, 37 times | connects asked 3 | last:
     connection failed (62: connection failed to be established) 25 s ago`. What it can say it is doing: the accept list
     armed, the host's scan listening, connecting to the address it advertised, a direct connection, waiting N ms before
     the next attempt, idle because of a pairing or a scan; Classic devices: waiting for it to call.
   - *Tested.* `make -C mac check`, with three new tests. `tools/piinput_m68k.sh` (new): `.PiInput`'s own drain code
     assembled from `mac/piinput.s` with its low memory moved into the test's and `_PostEvent` a routine that notes
     what was posted, run on a 68020 under qemu-m68k, 30 checks: Shift and Control-Option-Command-P let go after their
     key leave nothing in KeyMap (5 of the checks fail with this round's modifier change taken out), the SE keyboard's
     Shift survives a Pi click and a Pi Shift pressed and let go, Caps Lock, one mouseDown and one mouseUp for left plus
     right, the right button's Command held across a key and gone with the release, `mac.rightbutton=ctrl` and `none`,
     the middle button's Option, a movement without buttons, the feedback block. `tools/bt_report_test.c` (new, 16
     checks): a combination keyboard's Report Map of the owner's shape (keyboard report 1, a five-button pointer with
     12-bit X and Y, wheel and AC Pan as report 2, consumer keys as report 3) through the host's own parsers and
     `le_notify`: keys only from report 1, nothing from report 3, the pointer's buttons, movement and wheel from report 2,
     the link's index with each; a link going down with buttons and keys held lets go of both, an LE link and a Classic
     boot mouse. `tools/inmerge_test.c` (new, 12 checks): one source's button up does not let go of another's, a source
     gone lets go of its own, two keyboards' modifiers and keys, ErrorRollOver. `tools/bt_test.c` (45 checks, 16 new):
     the owner's pair on the 4.1 controller: the keyboard comes back by its private address, the mouse alone away keeps
     the host's scan and no accept-list connection is made (7 checks fail with the old rule), the scan restarted after
     30 s, the mouse's ADV_IND heard and connected at its static address, a failed try noted as its last error, the
     second try encrypted with the mouse's own key, the scan stopped once nothing is away; the heartbeat's words. In
     QEMU (solo board, System 7.1): `mac.inputmods=70 mac.inputtrace=40` with this round's and with main's declaration
     ROM, as above. The kernel was built with the PC and Apple II cards (`-DPSMAC_PC=ON -DPSMAC_A2=ON`).
   - *Not verified:* the owner's SE and Pi: the real Bluetooth keyboard and mouse, whether the BCM43438 connects the
     mouse from the host's scan, the SE's own ADB keyboard and mouse together with `.PiInput` (the ROM's ADB driver is
     not in the solo board). A quick check for the owner: pressing and letting go Shift, Command, Option and Control on
     the SE's own keyboard clears a stuck KeyMap bit with the old driver (the ROM's driver sets and clears them), on the
     Bluetooth keyboard it does not (only a letter key or a click from it does); with the new driver neither is needed.

140. **"WiFi is connected but gets no address": Bluetooth's share of the Pi 3B's radio, and which network card is the
   first (24 November 2026).** The owner's SE with the trial-4 kernel (main at 7db1aab with the PC and Apple II cards):
   Riptide said the WiFi was connected but got no IP address, and Aurora68 Network showed `Ethernet card: slot 9 sRsrcID
   129, .ENET open refNum -57, Ethernet address ...`, the address of the Pi's wired LAN9514 (no cable, link down), not the WiFi's.
   The question: is the WiFi working, and did enabling Bluetooth break it? Then: with `eth=off bt=off` after a power
   cycle Riptide got its address over WiFi again, and with `eth=off` and Bluetooth on it did not: Bluetooth it is.
   - *Suspect 1, the radio's time.* The Pi 3B's BCM43438 has one antenna for WiFi and Bluetooth. The WiFi firmware
     divides the time with the Bluetooth core as the NVRAM says: RPi-Distro's `brcmfmac43430-sdio.txt` (the one
     `get-firmware.sh` fetches) ends with "Improved Bluetooth coexistence parameters from Cypress", `btc_mode=1`,
     `btc_params8=0x4e20`, `btc_params1=0x7530`; the kernel passes the NVRAM as it is (`fm_nvram` drops only comments)
     and, like Linux's brcmfmac, sends no coexistence settings of its own (brcmfmac's `btcoex.c` writes `btc_params`
     only around DHCP when Android's wpa_supplicant asks for it with BTCOEXMODE, for SCO audio; mainline never does by
     itself). The WiFi start now logs `Bluetooth coexistence: btc_mode N` so that the owner's log shows it. Neither
     the firmware download at 921600 baud nor the UART touches the WiFi side: the PL011's divisor is its own (the
     48 MHz UART clock), GPFSEL3 is changed read-modify-write for GPIO 30-33 only under `psmac_gpfsel_lock` (the SDIO
     lines are GPIO 34-39, ALT3, and are left), the pulls are clocked into GPIO 30 and 33 only. What Bluetooth asked of
     the radio, though, had grown: since item 136 (23 November) page scan "fast connectable", 11.25 ms every 160 ms
     interlaced (two windows: 14 %) for ever; since item 139 (7db1aab) the host's own passive LE scan, 30 ms every
     60 ms (50 %, Linux's background scan), for every paired LE device that is away, restarted every 30 s, for ever
     when a device never comes back (the owner's LE mouse). Together about two thirds of the antenna's time on
     Bluetooth whenever the mouse was away; with time-division coexistence the WiFi then misses much of what the access
     point sends once and does not repeat (a broadcast DHCP offer is not retried at the 802.11 level; association,
     unicast and retried, still works). Not measurable in the testbed (QEMU has neither radio), so the change is
     reasoned from the Core specification's and Linux's defaults and keeps every duty cycle bounded:
     | tier | page scan | LE scan (the host's own, or the accept list's connection) | share |
     |---|---|---|---|
     | fast: 60 s after the start, a Connect or pairing, a link going down | 11.25 ms / 160 ms interlaced | 30 ms / 160 ms | 33 % |
     | slow: after that | 11.25 ms / 1.28 s, standard (the default) | 30 ms / 1.28 s | 3.2 % |
     | idle: five minutes more without a paired device heard advertising | as slow | none, but a 10 s sweep at 30 ms / 160 ms in every 5 minutes | 1.5 % (20 % during a sweep) |
     | off (`bt.scan=off`) | none | none (a Connect looks for 60 s) | 0 |
     | quiet, over any tier: the WiFi joined, or a DHCP request went out over it | none | none | 0 for 10 s |
     The fast LE scan is 30 ms every 160 ms rather than Linux's every 60 ms: a device that wants to reconnect
     advertises every 20 to 30 ms (HOGP's recommendation for its first 30 s), so any 30 ms window hears it and the
     interval is the delay, 160 ms, as the fast page scan's. A device that is never heard (the owner's mouse) costs
     the LE scan nothing after six minutes but the sweeps; once one hears it, it is connected at once and the slow tier
     comes back; Connect in Aurora68 Bluetooth (or a pairing) gives a fast minute at any time, with any `bt.scan=`.
     *The WiFi's moments* (Linux's brcmfmac has the same idea in `btcoex.c`, which gives the WiFi priority while DHCP
     runs): when the WiFi's link comes up, and whenever the Mac (or the kernel's own stack) sends a DHCP request (UDP to
     port 67) over the WiFi, `alice_net.c` calls `bt_pi_wifi_busy` and the host stops its page scan, its LE scan and
     its start-up calls for 10 s (`bt_hush`); a second request within 5 s of the quiet's end is not quieted again, so
     Bluetooth scans at least a third of the time even when DHCP never succeeds. Connected links go on. A link going down brings the fast minute back at most once
     every three minutes, so a device whose link comes and goes keeps Bluetooth under 15 % on average; an advertisement
     from a paired device that does not connect keeps the slow tier from going idle but never makes it fast. The page
     scan runs only while a paired Classic device is away or a pairing goes on, as Linux's (no disconnected entry in its
     accept list, no page scan): the owner's two LE devices need none, and it was on for ever. A scan for new devices
     (Aurora68 Bluetooth's Scan) stays the user's, at full time for its 12 s. `bt.scan=auto|fast|slow|off` (Setup and
     Recovery lists it): `fast` is 0.15's behaviour less the 50 % LE scan, `slow` never fast, `off` nothing in the
     background. The log says each change (`[BT] radio (bt.scan=auto): slow scans: page scan 11.25 ms per 1.28 s, LE
     scan 30 ms per 1.28 s`; `[BT] radio: no scans for 10 s (the Mac's DHCP over the WiFi)`), the heartbeat has a
     line `[BT]   radio: bt.scan=auto, fast for 42 s more | page scan off | LE scan 30 ms per 160 ms | duty 18.7 %`
     (in the idle tier "(the next LE sweep in 212 s)", during a quiet "quiet for the WiFi's DHCP 7 s more (DHCP quiets
     3)"), and an away device's line says what is done for it (fast or slow page scan, the sweeps, the quiet).
     Not done: writing `btc_params` to the WiFi firmware. The NVRAM's coexistence is what Linux runs with too, and
     brcmfmac's DHCP boost (registers 66, 41 and 68 for SCO audio) is a synchronous firmware call the transmit path
     cannot wait for; the quiet above removes Bluetooth's own share instead. The BT start-up itself was read for
     timing: the firmware download, the resets and the set-up are a non-blocking state machine in CPU1's loop (the
     WiFi's poll runs between its steps), the UART changes only its own divisor, and it uses no radio time; the only
     radio use at the start is the fast minute and, for paired Classic devices, one page of each (now held off during
     a quiet).
     Accept-list connections (controllers with the resolving list, Bluetooth 4.2 and later) use the tier's LE parameters too
     (they were 60/30 for as long as a device was away); a direct connection to one device keeps 60/30 for its few
     seconds.
   - *Suspect 2, the wired card first.* Not a change: the declaration ROMs on main list `$80` PiDisk, `$81`
     `Network_EtherNet_PiStorm` (type 4/1/1/'PS'), `$82` PiInput, `$83` `Network_WiFi_PiStorm` (4/1/1/'PT'), `$84` the
     video, in that order, in `psmac-se.declrom` (aurora68-se.declrom), `psmac-512x342.declrom`
     (aurora68-512x342.declrom) and `psmac-se-2560x1440.declrom` alike, and so did 0.13's and 0.14's (read back with a
     small parser of the format block and directory; 7db1aab rebuilt them for `.PiInput` only, and
     `tools/mac/mkdeclrom.py` has changed since 0.13 only in names). Since item 49 (19 November, before 0.12) the kernel
     keeps `$81` on every Pi with a wired port, the 3B's LAN9514 included, and takes it out only on a 3A+ or Zero 2 W or
     with `eth=off` (`wired_ethernet_works`, `declrom_drop`), because the Slot Manager reads the ROM once, at the first
     boot, before the USB bus or a cable is known. So on a 3B with or without a cable `.ENET` unit 0, the first
     catNetwork/typeEtherNet sResource SGetTypeSRsrc returns, is the wired port. Aurora68 Network (`mac/pinet.s`) takes
     exactly that first one and shows its address, so its line said nothing about the WiFi. Riptide (src/mac/net_mac.c,
     main_mac.c): without an interface line it opens every card, en0 the wired and en1 the WiFi, DHCP on each, metrics
     10 and 20, and follows the wired link's state (csLinkStatus 230): there the WiFi gets its address whatever the
     wired port does. RiptidePrefs' first run writes `interface en0 device=.ENET unit=0 card=ethernet` and `interface
     en1 device=.ENET unit=1 card=wifi`, the same. But an interface line that names no card (or only `unit=0`) opens
     the first card, the dead wired port, and nothing else; Riptide's `select_card` does not look at the link. With
     `eth=off` the WiFi is the only card and unit 0, which is the plain remedy (README's options say so now). Proposed
     to Riptide, not changed here: a line naming no card should prefer a card whose driver reports its link up (or, at
     least, log that the card it opened has no link while another has).
   - *Tested.* `make -C mac check`. `tools/bt_test.c` 80 checks (35 new): with only LE devices paired no page scan is
     switched on; with a Classic keyboard away the first minute has the 160 ms interlaced page scan and the LE scan at
     30 ms per 160 ms (327 per mille in `bt_radio_now`), the next 1.28 s standard and 30 ms per 1.28 s (under 4 %), a
     device heard keeps it slow, five minutes later idle: over 700 s the LE scan runs some 20 s, in sweeps at 30 ms per
     160 ms, otherwise only the 1.28 s page scan (under 1 %); the keyboard connected turns the page scan off, its link
     going down brings the fast minute back and switches it on, a second loss within three minutes does not; a Connect
     does; a DHCP quiet stops the page scan and the LE scan for 10 s and the heartbeat's words say why, a second one
     5 s after it is refused, a later one taken; `bt.scan=off` sends no page scan or LE scan until a Connect and stops
     again a minute later; `bt.scan=fast` is fast after ten minutes. The kernel built with the PC and Apple II cards and
     booted in QEMU (solo board, System 7.1, `bt=off wifi=off` as always there: the Finder at 29 s; QEMU has no radio,
     so the tiers and the quiet are the host test's).
   - *Not verified:* the owner's SE with this kernel: that the WiFi gets its address with Bluetooth on (the log's
     `[BT] radio: no scans for 10 s (the Mac's DHCP over the WiFi)` should come right before it), what the heartbeat's
     `[BT]   radio:` line says once the mouse has been away for six minutes, and the reconnection times of the real
     keyboard and mouse in the slow tier. If DHCP still fails, `bt.scan=off` takes every scan away (the connected
     keyboard's link stays), which separates the scans from the links; the LE keyboard's connection interval (7.5 to
     15 ms asked for in `le_create`) is the next thing to relax.
   - *Confirmed on the owner's SE* (24 November 2026, the same day): with this kernel, `bt=off` taken out and `eth=off`
     kept, Riptide got its address over the WiFi with Bluetooth on, and the Bluetooth keyboard worked ("ok, bluetooth
     and wifi working"). The owner also found that unplugging the USB keyboard ended the under-voltage warnings: the
     Pi feeds its USB ports from the 5 V it takes through the 68000 socket, so a USB keyboard (more so one with lights)
     is a load the SE's supply feels; the SE's own keyboard and mouse, on the SE's ADB, are not.

141. **Bluetooth as Raspberry Pi OS runs it, and the lock-up while pairing a keyboard (24-25 November 2026).** The owner's
   SE with 0.16: WiFi and Bluetooth had worked together (item 140). Then the owner paired the LE keyboard again from the
   Mac's Bluetooth menu, the WiFi stopped, and the whole machine locked up (no pointer, no network). The owner's devices:
   an LE keyboard with an IRK that also reports a pointer, and an LE mouse with a static random address. The owner asked
   for research into how Raspberry Pi OS does it. That is `docs/21-bluetooth-on-the-pi3.md`, with sources: Raspberry
   Pi's `rpi-6.6.y` kernel (`hci_bcm.c`, `btbcm.c`, `hci_core.c`, `hci_sync.c`, `l2cap_core.c`, brcmfmac's `btcoex.c`
   and `cfg80211.c`), the 3B's device tree, `pi-bluetooth`'s `btuart` and `bthelper`, the NVRAM file, BlueZ's
   `main.conf`, and the issues raspberrypi/linux#1444 and #3727, raspberrypi/firmware#1150 and RPi-Distro/firmware-nonfree#33.
   - *What matched already:* the PL011 on GPIO 32/33 with no flow control (the 3B has no CTS/RTS: "we were short of
     pins", #1150), the firmware at 921600 (hci_bcm sets the operating speed before the download), no Set Sleep Mode
     (0xfc27: Linux sends it only with a host-wake GPIO, and the Pi has none), no Bluetooth-side coexistence command,
     the NVRAM's `btc_mode=1` coexistence as the only one, page scan defaults, a host-side background scan when a
     device has an IRK and the controller has no LL privacy.
   - *Where ours took more of the radio, or differed riskily:* LE links were asked for at 7.5-15 ms (Linux 30-50 ms).
     A device's Connection Parameter Update Request was taken unchecked. A direct connection (every pairing) scanned
     30 ms in 60, and the LE side of a scan for new devices the same. There was no command timeout: Linux takes the
     credit back after 2 s, "command tx timeout". A link that went kept its ACL buffers from the pool for good, and
     Number Of Completed Packets for an unknown handle were counted. An H4 header after a lost byte was believed.
   - *The WiFi stopping:* raspberrypi/linux#1444, "Bluetooth LE connection attempt disables Wifi on RPi3" (2016, open),
     is the same thing on Raspberry Pi OS: an LE connection attempt's scan leaves the WiFi almost nothing, and Cypress's
     advice there was shorter windows. A pairing here was a 12 s scan, a connection attempt at 50 % for up to 15 s and
     then a link at 7.5 ms.
   - *The lock-up, looked for* (docs/21 section 5). (1) The UART: on the 3B nothing holds the chip back, the PL011
     keeps 16 bytes (1.4 ms at 115200), and core 3 polled it once per turn. Turns are longer than that (the testbed's
     heartbeat: parts of 2-12 ms, some of 100 ms), and a pairing writes `pairings.txt` with up to three synchronous card
     writes, each waiting up to a second, while the keyboard's GATT discovery talks. After a lost byte the host could
     believe a false header, lose a Command Complete and with it every later command, or lose its ACL buffers. The
     result is a dead Bluetooth host and a Mac waiting in the pairing dialog. (2) Locks and loops: every Bluetooth loop
     ends on its input or a timer; `aes_busy` is never waited on; `con_lock` covers bounded writes; Bluetooth takes
     `vc_mbox_lock` only for BT_ON and never across a yield (item 79). Nothing found stops core 3 for good. One real
     fault: a late LE Rand answer could be taken for the next link's LE Encrypt. (3) The Mac: the pairing dialog
     (`ModalDialog` in Menu Extras' jGNEFilter, re-entry guarded) closed only on the Pi's word. With the keyboard that
     is also the pointer in pairing mode and no other mouse, nothing could press Cancel. Together with the WiFi off the
     air, that looks like a locked machine. (4) Power: the heaviest moment for the Pi's 5 V. The owner saw under-voltage
     with a USB keyboard (item 140).
   - *Changed* (kernel: `bthost.c`, `btle.c`, `bthost.h`, `bt_pi.c`, `alice_psmac.c`, `alice_net.c`, `psmac_card.c`;
     Mac: `mac/wifimenu/btmenu.c`, `Aurora68-MenuExtras.bin`):
     - LE connections are asked for at 30-50 ms, latency 0 (Linux's `le_conn_min/max_interval`). The supervision
       timeout stays 5 s (Linux 420 ms), so a link the WiFi starves for a moment is kept.
     - A Connection Parameter Update Request is checked as Linux's `hci_check_conn_params` and refused (result 1) when
       invalid. When accepted, its lower end is raised to 15 ms where the device's own range reaches it, since the
       controller picks within min..max. A device that asks for 7.5 ms and nothing longer still gets 7.5 ms.
     - The interval a link really runs with comes from LE Connection Complete and LE Connection Update Complete. The
       heartbeat has `[BT]   LE link ..44:55: interval 15.0 ms, latency 0, timeout 5000 ms | updates asked 1, refused 0`.
     - A direct connection and the LE side of a scan for new devices scan 30 ms every 120 ms (25 %, was 50 %; Linux
       60/60).
     - A command with no answer for 2 s gives its credit back and the queue goes on, as Linux does
       (`commands unanswered` in the heartbeat).
     - ACL packets in flight are handed back when their link goes, and its queued frames are dropped. Number Of
       Completed Packets for an unknown handle is skipped, and the pool never exceeds the controller's count (Linux's
       `hci_conn_del` and `hci_num_comp_pkts_evt`).
     - The H4 receiver checks each header (an event code the controller sends; the fixed lengths of Command Status,
       Disconnection Complete, Connection Complete, Number Of Completed Packets; an ACL packet's flags, handle and
       length). A header that fails is dropped and its bytes searched again for a start. A UART error drops the packet
       in hand (`bt_rx_break`).
     - The UART is drained into a 4096-entry ring by `bt_pi_uart_pump` from between the parts of core 3's turn, at
       every yield of the WiFi, inside the card's waits (`udelay`, the command busy wait, `fsm_wait`, the write's
       programming wait) and in `bt_pi_poll`. Each entry keeps the PL011's error bits. The pump costs one register read
       when nothing waits; a try-lock keeps it to one core at a time, and the ring has one reader.
     - The heartbeat has a `[BT]   UART:` line: bytes in, errors and overruns, ring full, packets cut, headers
       dropped, commands unanswered, ACL and LE buffers free, what is queued.
     - SMP's crypto answers must be for the command that is out (`aes_op`).
     - At ready the log says when the controller's address is the BCM43430A1's unconfigured placeholder (Raspberry Pi OS
       writes one from the serial number; we leave it, so that existing pairings stay valid) and what GPIO 43 is set to
       (ALT0/GPCLK2 in Raspberry Pi OS's device tree).
     - The Mac's pairing dialog also closes when the Pi's Bluetooth is not ready and after two minutes.
   - *Not changed, on purpose:* the operating speed stays 115200, not Raspberry Pi OS's 921600: a polled FIFO lasts
     174 µs at 921600. The LE Remote Connection Parameter Request event stays masked. The controller then rejects the LL
     procedure and the device uses L2CAP signalling, which the host handles. WiFi power save stays off unless the Mac
     asks (Linux has it on); the owner's WiFi works this way. The BD address is not rewritten.
   - *Tested.* `make -C mac check`. `tools/bt_test.c` now includes `bthost.c` so that it reaches the host's queue: 106
     checks (26 new). They cover: Linux's validity rule (valid, min > max, under 7.5 ms, over 4 s, a timeout under two
     intervals, a latency the timeout cannot cover) and the 15 ms floor; LE Create Connection at 30-50 ms, latency 0,
     5 s; the link's interval from LE Connection Complete; an ATT request in flight taking an LE buffer; a 7.5-15 ms
     request accepted with the same identifier and 15-15 ms asked of the controller; an invalid request refused with
     result 1 and nothing asked; LE Connection Update Complete; event code 0x99 dropped and the event behind it read; a
     Command Status of the wrong length dropped and the LE event inside its bytes found; a cut packet dropped at the
     break and the next taken; an ACL header with broadcast flags dropped; a waiting frame dropped and three in flight
     handed back when the link goes; completed packets of the gone link not counted twice; the pool never above the
     controller's count; a lost Command Complete holding the next command, and after 2 s the queue going on; a stray
     LE Rand answer left alone; a pairing's connection at 30 ms per 120 ms with 30-50 ms asked, and the heartbeat's
     radio line knowing it; a scan's LE side at 30 per 120 ms. The new checks use fields the old host did not have, so
     they were not run against it. The kernel was built with the PC and Apple II cards (`-DPSMAC_PC=ON -DPSMAC_A2=ON`)
     and booted in QEMU on the solo board: System 7.1 to the Finder with `bt=off wifi=off`. With Bluetooth on it reached
     "the chip does not answer (command 0c03)" as QEMU always does (no chip), with the heartbeat's new `[BT]   UART:`
     line, and the Mac went on.
   - *Not verified (the owner's Pi):* the real chip and keyboard. What to send after pairing the keyboard again: the
     `[BT]   UART:` line (overruns and headers dropped show how lossy the line is; commands unanswered above 0 means the
     host recovered from what used to stop it), the `[BT]   LE link` line (the interval the keyboard ended at), the
     `[BT] ... asks for connection interval` and `connection interval now` lines, the `[PSMAC] power:` lines, whether the
     WiFi survives the pairing, and whether the machine stays up. If the WiFi still drops during a pairing, `bt.scan=`
     does not reach it (a pairing is the user's); pairing with `wifi=off`, or over Ethernet, separates the two. The
     GPIO 43 and BD address lines say whether the firmware set the chip up as Raspberry Pi OS expects.
   - *On the owner's SE (25 November 2026), with the 0.17 kernel.* The LE keyboard and mouse connected with the WiFi
     up and a ping running, and both came back by themselves after being switched off and on. The log and the ping's
     figures are still to come.

142. **Disk images served from the SD card as the Mac asks, and a larger startup disk (24 November 2026).** The owner:
   "Let's make a larger image." Their startup disk, `sys710pi.image` ("Mac Volume", 95 MB, the card's root, served by
   PiDisk on the SE), had 224 KB free. A card image was read into the Pi's memory whole (item 54), so its size was
   bounded by what the Pi had left after the Mac's 128 MB, the 2560 by 1440 frame buffer and the PC and Apple II cards;
   the README said "about 96 MB with mac.ram=128".
   - *Served from the card* (`psmac_card.c`, "disk images served from the card"). An image is now read into memory
     only when `mac.imagemode=auto` (the default) finds it 256 MB or less with the cache's 16 MB to spare, or with
     `mac.imagemode=ram` whenever it fits; anything else, and every image with `mac.imagemode=card`, is served from the
     card as the Mac asks, as the PC card's disks are (item 133): the file's clusters listed once as extents (found by
     halves when there are many: a large file copied onto a card that was once full is in thousands of pieces), a cache
     of 32 KB slots in the Pi's memory (`mac.imagecache=16` MB, from the same pool the images in memory come from; each
     slot knows which of its 64 sectors it holds and which the Mac changed, so a write never reads first), the least
     recently used slot given up first. A read that continues where the last ended is followed by read-ahead, up to 8
     slots (256 KB) past it, one slot per pass of core 3's card turn. The owner's current image (96 MB) stays in memory,
     so nothing changes for it.
   - *The service core's latency.* PiDisk's READ and WRITE on such an image go on in the background as a USB stick's
     (item 75): each turn of core 3's loop serves what the cache holds and does at most one card operation, one slot
     read or written back (64 sectors, one command where the clusters follow one another: 2.6 ms at 25 MHz on a Pi 3),
     moving the command's progress word so the driver waits on (no Mac-side change: `mac/pidisk.s` already waits while
     that word moves). The card lock is held for that operation only, so the PC or Apple II card's own disk reads (from
     their core, under the same lock), `pairings.txt` and `aurora68.log` keep their turns. The Bluetooth UART pump
     (item 141) runs between the sectors of every multi-sector read and write (`sd_read_multi`, `sd_write_multi`) and
     in the multi-sector write's programming wait: a 64-sector run is longer than the PL011's 16 bytes at 921600 baud.
     The solo board's SCSI disk (core 0) waits for each operation as a disk would, taking the lock for each.
   - *Writing back*, as the PC card's disks (item 133): 2 s after the Mac's last write, 10 s after the oldest unwritten
     one at most, and at once when the 68k executes RESET (a restart) or the Mac calls the "you may now switch off"
     and restart alerts (`_SysError` 20000/20001, seen by `psmac_crash.c`); also for the images in memory, which until
     now waited for their second of quiet then too. A slot per pass, the waiting slot first in file order, so a copy's
     sectors go out as runs. At most half the cache may wait: a write beyond that waits for a slot to be written first,
     so a long copy runs at the card's speed and at most 8 MB are only in memory. Writes go into the file's own clusters
     in place: no size change, no directory entry or FAT sector written. A read the card fails is an I/O error (tried
     again at the next read); a failed write stops the image's writes (an I/O error from then on, what waited kept in
     the cache). With `mac.card=ro` the image is locked. `psmac_card_idle` (the Pi's restarts after a new HDMI mode,
     Setup and Recovery) waits for the cache too. The heartbeat's `[CARD]   cache:` line: slots in use, KB waiting, hits,
     misses, read-ahead, and the card's read speed for the slots.
   - *Found on the way:* `rec_lock` (the recovery's file functions, which the PC and Apple II cards' file access uses
     from their own core) set `card_lock_core3`, the flag by which core 3's PiDisk takes the lock as its own while an
     image in memory is still loading (`psmac_card_need`). From the PC's core that flag let core 3 go on to the card
     beside the PC's read: two commands on the card at once, possible on the owner's Pi during the first minute after
     a start with the PC card reading its disk. It now says only what it means (`card_lock_core3 = on_core3()`).
   - *A larger disk with everything on it: `tools/mac/hfsgrow.py`* (Python 3, standard library; no hfsutils, which the
     owner's Mac does not have; the repository had no HFS reader in Python, `hfsput.py` calls hfsutils). It reads the
     old volume (the master directory block, the extents overflow B-tree, the catalog B-tree's leaf chain, each fork by
     its extents and overflow extents) and builds a new one from nothing: the boot blocks as they were; the catalog's
     records in their order (the File Manager's own sort, so nothing is sorted), each file's forks given one contiguous
     extent, packed into new 512-byte nodes with index levels and map nodes, the catalog four times what the records
     need and at least 1/256 of the volume; an empty extents file; the volume's name, dates, attributes, next ID and
     Finder information (the blessed folder is an ID, and every ID is kept). The allocation block is the smallest
     multiple of 512 that keeps the volume under 65,535 blocks (8 KB at 500 MB, 16 KB at 1 GB). An Apple-partitioned
     image (the release images carry the Iomega driver: block 0's 'ER', six partitions, HFS at block 491, then
     `Iomega_backup` and `Iomega_DiskInfo`) keeps its map: partitions before the HFS one copied, the HFS partition grown
     (`pmPartBlkCnt`, `pmDataCnt`), the ones after it moved to the new end, `sbBlkCount` set; `--bare` writes the volume
     alone. Sparse where zero. It checks itself (`--verify`: every record but the allocation fields, both forks' SHA-256,
     the boot blocks, the volume's counts and Finder information). One mistake on the way: a map node's record is the
     node less 20 bytes (492, not 494), which hfsutils refused ("malformed b*-tree map node") on the first 500 MB image.
     Not taken: the Mac-side route (an empty file initialized and filled in the Finder) needs boot blocks the Finder may
     not write and an hour of copying on an SE; README describes it as the fallback.
   - *Tested (host).* A copy of the testbed's System 7.1 image (`sys710pi.image`, 96 MB, Iomega partition map, 279
     files, 56 folders, the Aurora68 Agent added) grown to 500 MB, 1 GB and 300 MB `--bare`: `--verify` all the same,
     and independently `hls -laR` identical and `hcopy -m` (MacBinary: both forks, type, creator, dates) identical for
     every file hfsutils could name (259; the 7 with non-ASCII names failed alike on both images, a quirk of the
     script), `hvol` 1,038,254,080 bytes free at 1 GB. A fragmented volume (hfsutils filled an 8 MB disk with 100 KB
     files, deleted every other one, then wrote 1.5 MB: four overflow extent records) grown to 64 MB: the file read
     back identical through hfsutils.
   - *Measured in the testbed* (QEMU's solo board, System 7.1 from the card image's SCSI disk, the 96 MB image with the
     Agent on a 4 GB FAT32 card image with 32 KB clusters, `CARD=`, `mac.ram=16`; times through the remote control's
     testbed channel, `mac.remotefile=`). RAM mode was timed once the whole image was in memory, as the owner's Pi has it
     a few seconds after the start:
     | | `mac.imagemode=ram` | `mac.imagemode=card` |
     |---|---|---|
     | the Finder running (`[BOOT] t=`) | 69.8 s (the loader still reading) | 64.9 s (5.4 MB read from the card by then) |
     | the image in memory | 373.6 s, 96 MB at 269 KB/s | (never: 6.9 MB read in the whole session) |
     | open MS Excel 4.0 (a 746 KB resource fork), until the Agent lists it | 5.6 s | 6.3 s |
     | open SimpleText | 5.6 s | 5.7 s |
     | pull Disinfectant, MacBinary 355 KB | 3.5 s | 4.1 s |
     | pull Radical Castle, 356 KB | 3.3 s | 3.4 s |
     | push 2,000,000 bytes | 16.4 s | 30.2 s |
     | pull them back (identical) | 16.2 s | 17.8 s |
     What these say about a Pi 3 needs QEMU's numbers beside them. QEMU's SD card reads at 270-300 KB/s and writes at
     about 380 KB/s; a Pi 3's sdhost at 25 MHz in 4-bit mode moves 10 to 12 MB/s, 30 to 40 times more. Every launch
     and copy above includes the testbed channel's own cost (pushes and pulls at about 120 KB/s, and a few seconds of
     polling the Agent's program list), which dominates both columns. Card mode costs its reads: each slot not yet in
     the cache is about 110 ms under QEMU (about 3 ms on a Pi 3), so MS Excel's launch read 0.7 s more. The push is
     slower in card mode because the write-back ran during it (the 10 s rule), at about 85 ms a slot under QEMU on
     core 3, each holding up the testbed channel; on a Pi 3 a slot is written in 3 to 10 ms. RAM mode's own cost under
     QEMU is its loader, which held core 3's card turn for up to 22 ms a pass for six minutes (the service loop made
     750 turns in 5 s, against 150,000 to 200,000 in card mode once the Finder was up). With the owner's 96 MB image
     nothing changes: `auto` keeps it in memory.
   - *Tested, the large images* (the same testbed): the copy grown to 1 GB as `G1G.IMG` (the SCSI disk, the startup
     disk) and a 500 MB bare HFS volume "Data" (grown from a 20 MB `hformat` disk with two programs and a text file) as
     `D500.IMG`, a PiDisk volume (the SE's path), both left to `auto`: "served from the card as the Mac asks (larger
     than 256 MB)". The Finder at t=85 s; the Agent's `ls`: Mac Volume 990.1 MB free of 1018.7 MB, Data 497.4 of 497.5;
     the disk's Finder window "28.6 MB in disk, 990.1 MB available". The Finder duplicated the Apps folder (11 items,
     about 8 MB) while the Agent pushed 2,000,000 bytes onto each volume and made a folder on Data: afterwards 36.4 MB in
     disk, 982.2 MB available; the card image read on the host held both files byte for byte (SHA-256), the copied
     folder, consistent bitmap, counts and valences, the catalog's index and leaf chain agreeing.
   - *The restart that did not come back, and its cause.* Then the remote control's restart: the ROM loaded the disk's
     driver, read the catalog, and fell back to the question-mark disk; a cold start from the card did the same. The
     controls: a restart of the original image served from the card, of the original image through semihosting, and a
     cold start of an untouched 1 GB image marked as not unmounted cleanly all started. A SCSI trace
     (`mac.solotrace=`) showed the start reading the boot blocks, the MDB, both B-tree headers, the bitmap, then every
     catalog leaf in chain order, then node 1 of the extents overflow file, then starting over: the File Manager's check
     of a volume that was not unmounted cleanly, which walks the catalog and every file's extents. During the copy the
     Mac had put the pushed file in five pieces, and its fourth and fifth in the extents overflow file, whose tree had
     been empty. My extents file was 2048 nodes, exactly what the header node's map record describes, with no map
     node. With a record made by hand in an untouched 1 GB image (a fork split into four, the fourth in the overflow
     tree, the volume marked unclean) the 2048-node volume did not start and the same volume with a 1024-node extents
     file did. Apple's own images had 1530 nodes. hfsgrow now makes the extents file at most 1024 nodes (enough: every
     fork starts in one piece) and never a B-tree of exactly 2048 nodes; the catalog keeps its map nodes from 2048 up
     (8192 nodes at 1 GB), which the Mac's own B-tree code changed and the same check walked without complaint.
   - *The same session again with the fixed tool* (a fresh 1 GB image, the same card layout): the Finder's duplicate of
     Apps while the Agent pushed 2,000,000 bytes onto each volume; the pushed file came out in twelve pieces with four
     records in the extents overflow file. The remote restart came back to the Finder (SCSI ID 0's selections went from
     2732 to 3737, the other IDs from 3 to 6: one more start), the files and the copied folder there; then QEMU was
     stopped (a power cut after the write-back) and started cold from the same card image: the Finder at t=61 s, both
     2,000,000-byte files pulled back identical. On the host: the bitmap and every file's extents agree (2623 blocks),
     the catalog's index and leaf chain agree (564 records in 144 leaves), and the 122 files of "Apps copy" match
     "Apps" byte for byte except one or two bytes in each of nine resource forks, at offsets 61 to 79: the resource
     fork's header area reserved for the system, where the Finder keeps the file's name, type, flags, position and its
     folder's ID, which it set to the new folder's (MacDraw: $002F, Apps, became $01A7, Apps copy).
   - *Kernel builds* (24 November 2026, from main at 27e8ebf with this item): without the cards, and with
     `-DPSMAC_PC=ON -DPSMAC_A2=ON`. `make -C mac check` passes.
   - *To do on the owner's SE:* grow `sys710pi.image` (docs/guide.md "A larger startup disk"), start from it, and send the
     `[CARD] disk image ...: served from the card` line, a heartbeat's `[CARD]   cache:` line after copying a large file
     in the Finder (its KB/s is the card's real speed for the slots), and the service loop's longest card turn in the
     same heartbeat (`[PSMAC]   service loop: ... card N us`; expected a few milliseconds). Then a Shut Down, a few
     seconds, the power off, and a start: what was copied is there.
   - *On the owner's SE (25 November 2026).* hfsgrow.py made a 1 GB copy of the 95 MB startup disk (608 forks, 93 MB;
     475 files and 89 folders compared, "all the same"; the partition map kept, 16 KB allocation blocks, 919 MB free).
     The SE started from it, served from the card: 40,569 card reads and 0 errors to the Finder, the Mac reading 2.2 MB,
     the cache 1,007 hits to 70 misses, the card at 10.7 MB/s. A large Finder copy is still to be logged.

143. **Apple II disks from the Mac (24 November 2026).** The owner keeps folders of Apple II disk images on the Mac and
   the NAS and wanted them in the Apple II window "on the Mac side"; the Apple II card (item 137) offered only the images
   in the SD card's root. docs/20 "Disks from the Mac" is the long form.
   - *What was built.* Aurora68 Apple II 1.2 (`mac/a68apple/disks.c`, `glue.s`) opens the Mac's own files by volume,
     folder ID and name (HOpen: any depth, never a path) and serves them to the card: Disks > Insert Disk... (SFPGetFile,
     a file filter by extension or file type, a dialog filter that keeps serving), the six units in the Disks menu
     (empty: insert into it; full: eject), files dropped on its icon or opened with it (it is high-level-event aware now,
     SIZE `0x58C0`, and its bundle has a `'****'` FREF: AppParmHandle at launch on System 6, Open Documents on System 7),
     and the "Apple II Disks" folder beside it (found from CurApRefNum's FCB, as Octavo finds its Fonts folder) as
     hierarchical submenus, with Show Apple II Disks Folder. The card's half (`psmac_a2.c`, `psmac_a2.h` "disks from the
     Mac"): media slots described by the program, a ring of 16 requests of 32 KB in the window ($A000, the data at
     $10000) answered in seq order from every loop the program runs; floppies and 800K images read whole into the pool
     and written back on the SD card's schedule; hard disks read on demand in 16 KB pieces into a 2 MiB cache on the
     image's block grid, the Apple waiting in its block card's firmware while a piece is fetched. That needed the one
     API addition in Aurora65 (local commit "The block card waits for its host"): `A65_IO_PENDING`, the result register
     reading $FF and the firmware polling it, each poll asking the host again; a disk taken out meanwhile answers $28.
     A session number keeps a new run of the program from answering an old run's requests; a program that dies (its
     ExitToShell patch, magic cleared, or a minute standing still with a request out as long) has its disks taken out of
     the Apple: "disk removed".
   - *Found in QEMU (each fixed and run again).* (1) The testbed's `mac.remotefile=` files must exist before the kernel
     starts ("cannot open its files"): created empty first. (2) A menu held down for more than 20 s (screenshots taken
     between the moves through the submenus) dropped the HD just inserted: the card had counted the program's loop
     standing still from before the menu, and the insert's first request came right after it. Now a request itself must
     have been out for a minute (`A68A_MAC_DEAD_MS`, 60 s) with the loop as still, and a program dropped that way is
     taken back once its loop moves; the program also beats right after MenuSelect. (3) Show Apple II Disks Folder did
     nothing: System 7.1's Finder takes no 'aevt' 'odoc' (item 90; Aurora68 Menu Extras met it). It sends 'FNDR' 'sope'
     now (the folder's parent as the direct object, the folder as the selection, aliases from NewAlias), then brings the
     Finder to the front. (4) The first try at that crashed the program ("bad F-line instruction", PC $FFFFFFA2): the
     Process Manager's `_OSDispatch` takes its selector pushed on the stack, not in D0 as Pack8 and `_AliasDispatch` do,
     so GetNextProcess, GetProcessInformation and SetFrontProcess are hand-written in `glue.s` (as `mac/wifimenu/entry.s`
     has them), not generated by mktraps.py.
   - *Tested.* On the host (`tools/a2card_test.sh`, a pretend program answering the ring every 16 ms from host files):
     Aurora65's 5.25" test disk read whole and booted; its 800K .2mg written by its boot block and the block found in the
     file after the eject; a 32 MB .2mg read on demand, written, written back at the program's quit; an 8 MB .hdv read
     2048 blocks in a row by `tools/a2card_hdread.s` (our own boot block: 64 pieces, about 2 s with the cold start) and 96
     blocks written and found in the file; a locked file never written; the program gone: the disk out of the Apple.
     Aurora65's harness: a host that makes every read wait, and one that never answers. In QEMU (the solo board, System
     7.1, the kernel with both cards; screenshots `docs/img/a2-mac-*.png`): at 512 x 342, the program launched by opening
     a document of its creator through the agent (the Finder's way to launch with a document) and the image booted from
     drive 1; Insert Disk... through two folders up and two down to an 800K .2mg, into HD1, Restart Cold, "WRITE+READ OK",
     ejected from the Disks menu, and the block found in the Mac's file pulled back through the agent; Disks > Apple II
     Disks > Hard Disks > Read.hdv (8 MB, on demand) into HD1, "HD READ 2048 OK", "HD WRITE 96 OK"; a document opened
     while the program ran (Open Documents) replacing drive 1's disk; Quit writing everything back, and the 96 blocks
     found in the Mac's file. At 640 x 480: Apple II Disks > Games > Hello.dsk booted, Show Apple II Disks Folder opening
     the folder's window in the Finder, Disks > Drive 2: Insert Disk... into drive 2, Quit. `make -C mac check` passes
     with and without `AURORA65_DIR`/`AURORA86_DIR`.
   - *Not verified:* the owner's SE and SD card path, a real AppleShare volume (Lagoon) or floppy, Finder drag and drop
     itself (the agent's `open` sends the same event; the bundle's `'****'` reference is what lets the Finder accept a
     drop, and a Finder that knew the program before may need its desktop rebuilt to learn it), System 6.

144. **The Apple's screen left inside a Finder window: drawing with a region the Mac had changed (24 November 2026).** The
   owner's SE, on its 2560 x 1440 HDMI screen: the Apple II window open and busy at the BASIC prompt, the Finder in
   front, a Finder window ("Utilities") dragged so that it covered part of the Apple's window; afterwards a rectangle of
   the Apple's screen, four rows of its text, stood inside the Finder's window on its white content and stayed there.
   docs/20 "Drawn over another window" is the long form, docs/19 the PC card's part.
   - *Cause, read in the code.* Each card's `draw()` read the window's visRgn once a picture (`psmac_wclip_parts`) and
     drew every rectangle of it afterwards. A picture on the HDMI screen is 1120 x 768 pixels at 32 bits, and the card's
     core is given to the HDMI sound and to the other guest between turns; meanwhile the Mac, on core 0, moves the other
     window and gives the Apple's its smaller region, and the picture goes on with the region it read. Nothing on the
     Mac then has a reason to draw that part of the Finder's window again. The PC card has the same pattern, with the
     sound's turn every 16 rows inside its pictures; the video decoder card (`psmac_video.c`) too, not changed yet.
   - *Seen in QEMU only with help.* The solo board, System 7.1, the 1024 x 768 screen, Aurora65's test ROM and a boot
     sector of our own printing for ever (`tools/a2card_print.s`): with the region read once a picture (`a2.guard=off`)
     and 100 ms between the reading and the drawing (`a2.racedelay=100`, a testbed option made for this), a click
     bringing the Finder's window in front of the Apple's left the Apple's rows inside it, to stay. Drags never raced:
     QEMU's Mac takes over a second for a drag, no other program runs meanwhile, and the card stops drawing once
     Aurora68 Apple II's loop has stood still a second (item 138's `alive`); the owner's quick drag on the SE ended
     inside that second. `a2.alivems=10000` (testbed only) stands for the quick drag.
   - *The cure, in two layers* (`psmac_wclip.c`, "the overdraw guard", used by both cards). The region's fingerprint
     (master pointer, `rgnSize`, a checksum of its bytes) is read with its rectangles and again before every band of
     16,384 pixels and at the picture's end: when it differs the picture is given up and drawn again whole with the new
     region. Every band is noted before it is drawn; when the region or the window's place is seen to have changed (at
     any turn of the core's loop), what was drawn in the last 200 ms, or by a picture that saw the change, less the
     region the window has now, is posted as a repair request (`psmac_repair.h`, at `A68A_OFF_REPAIR` / `A68P_OFF_REPAIR`,
     done word `repair_done` at $DC of the Mac's half). Aurora68 Apple II 1.3 and Aurora68 PC 1.3 carry it out at every
     beat of every loop, in the background too (`mac/a68pc/repair.h`): the rectangles made global through their screen's
     `gdRect`, less the window's own visRgn, inside GrayRgn, then PaintBehind from the root layer's first child (System 7
     keeps each program's windows in a layer, as docs/13 "Windows" found), or WindowList on System 6.
   - *Tested.* Host: `tools/a2card_test.sh` runs `cover-32`, `cover-8`, `cover-old-32` and `tools/pccard_test.sh` runs
     `cover-32`, `cover-old-32`: the region rewritten in place to an L in the middle of a picture with a pretend Finder
     window painted there, before a band's look (given up, nothing drawn over) and just after (the band drawn over, one
     repair request for exactly that part, painted again by the pretend program, nothing left); with the guard off the
     covered part stays the Apple's (96,095 of 96,320 pixels) or the PC's (130,320). QEMU with the cure, 1024 x 768
     (`a2.racedelay=100 a2.alivems=10000`): drags of the Finder's window over the Apple's, clicks bringing each to the
     front, the Finder's window over the Apple's top left, the Apple's window grown and zoomed back over the desktop: 31
     pictures given up, 19 repair requests, all carried out, no leftover in any screenshot; so PaintBehind from the
     layers' root repaints another program's windows and the desktop under System 7.1 with Aurora68 Apple II in the
     background. At 512 x 342 with the looks between bands left out (`a2.guard=repair`, the second layer alone): 6
     repair requests, all carried out, no leftover. And with no testbed option, as the owner runs it, at 512 x 342: 19
     repair requests, 18 of them for pictures that looked unchanged throughout but ended within 200 ms of a change (the
     price: the newly covered part of the other window drawn once more), all carried out, no leftover; some asked for
     the whole window (its region read empty for a moment, apparently while the Process Manager brought a layer to the
     front), and the program's DiffRgn with its own region made them right.
     `make -C mac check` with `AURORA65_DIR` and `AURORA86_DIR`.
   - *Not verified:* the owner's SE and a 32-bit screen in QEMU, System 6, the PC card in QEMU (host tests only), the
     video decoder card (not changed).
145. **Card P in KiCad: a first draft of the slot card (24 November 2026).** The owner asked for "a card with KiCad
   output": docs/22's Card P, a Raspberry Pi on a card in the SE's processor direct slot, designed in KiCad. It is in
   `hardware/pds-card/` (its README is the long form), made on a machine without KiCad: every file is generated by
   Python from one description (`tools/design.py`), read back and checked by `tools/validate.py`. Not reviewed, KiCad's
   ERC and DRC not run, not built.
   - *Decisions along the way, from the owner during the work.* The target became the **Pi 3A+** (65 x 56 mm), the
     3B and 3B+ to keep their footprint clear, the Zero 2 W to fit. Then the guiding rule: **as simple and as close to
     the PiStorm Rev B as possible, cheap to make**, 2 layers, common parts, one side of SMD. The first draft's 74LVC244,
     74LVC16244 and 74LVC07 buffers gave way to the Rev B's own two CBTD3384 bus switches, the CPLD's pins to the
     PiStorm's numbers for every signal the PiStorm has (read from its `pistorm.qsf`; the Pi header's nets from its
     Altium schematic, which also showed the board makes its 3.3 V with an LM1117 and leaves the Pi's 3.3 V alone), and
     the logic was trimmed for an **EPM240**: yosys, installed for an hour and removed, maps it to 154 LUTs and 122
     flip-flops, so it should fit the 240 LEs, without much room; the EPM570 takes the same footprint as on the PiStorm.
   - *Found in Apple's drawings.* Figure 17-2's side view is drawn from the side of the machine (the card in it is the
     110 mm body to scale with the logic board's depth, the rear housing at its right-hand end), so the height limit
     falls from **15.58 mm at the card's front edge to 4.61 mm at its rear**, across the card, not along it as docs/22
     had assumed: the tall parts went to the front edge. The plug's position follows from Figure 17-1's 200.66 and
     14.61 mm, which Figure 17-5 repeats from the logic board's side; row A is the outside row, pin 1 at the front.
     The Rev B BOM lists SN74LVC16374 flip-flops where its archive name says 16373: the new read timing needs the
     transparent '16373.
   - *The Pi.* A Pi on a header cannot be the right way up and plug into the card; on a 6.0 mm socket,
     components-down, its back is at 9.9 mm, 0.08 mm under the limit at its rear edge, its SoC facing the card across
     8.5 mm. Turned over about its long axis, not its short one: the other way the HDMI and audio sockets stood out past
     the card's front edge (the validator's check 9d came from that). The 3B and 3B+ cannot fit: their 16 mm USB
     stacks point at the card. The owner's 0.42 mm allowance for that stack assumed the Pi's board at card level,
     which no mounting under Apple's slope offers here; their area is a keep-out for bench use on a riser.
   - *The CPLD* (`rtl/aurora68_pds.v`, MIT, from the PiStorm's `pistorm.v`): /BR from power-up with no clock
     needed, /BGACK taken at the first idle moment and held across resets, with /BR re-asserted and /AS watched after
     each reset, so it is safe whichever way docs/22's open question 1 is answered; 6800 cycles on the board's E; /AS
     only on C8M rising edges; read data latched at the 68000's point and PI_TXN_IN_PROGRESS dropped after; /BERR
     reported; stock mode from a jumper (combinational, works with no Pi) or the kernel; fan PWM and tachometer;
     status bits where the classic CPLD returns zeros, settings in status writes with bit 15 set (`PROTOCOL.md`). The
     kernel's transport is unchanged. Icarus Verilog, from conda-forge into scratch: 154 checks against a behavioural
     SE pass, and two deliberately broken copies (the classic early sample, /AS in S3) fail as they should. Found by
     the testbench and fixed: PI_TXN_IN_PROGRESS cleared at S0's end could swallow the Pi's next transaction (a lost
     byte write); the stock switch's combinational release while the state machine still thought it owned the bus let
     the card and the 68000 drive together when the switch opened again.
   - *Routing.* Freerouting 2.2.4 (from Maven Central; its jars need Java 25, so a Temurin 25 runtime went into
     scratch) through a Specctra DSN written by `tools/route.py`: 122 of 138 nets complete, 20 connections open in 16
     nets, listed in the README; it claimed 4 unrouted, and the import's own check counts what the copper joins. A
     starting point for a person, not a finished layout.
   - *Not verified:* anything on hardware; KiCad's ERC and DRC; a Quartus fit; a real SE's chassis height, its J13 with a
     meter, and a 68000 coming out of reset with /BGACK held; the Pi socket part (open-bottom, 6.0 mm) and the stack's
     real tolerances against the 0.08 mm margin.
   - *Placement rework (25 November 2026).* The owner, from `img/board.png`: the Pi's header was some 95 mm from the
     CPLD, every GPIO and the 200 MHz GPCLK0 crossing most of a 2-layer board, where on the PiStorm the Pi sits over
     the CPLD. The EPM240 moved under the Pi, beside its header, into the one pocket the keep-outs under the Pi's own
     parts leave for a TQFP-100 (the USB keep-out narrowed to the drawing's u = 53.1 to make room); GPCLK0 got a 22 ohm
     resistor at the Pi's pin (R12, the rework's only schematic change) and is routed by hand before the router runs,
     26.8 mm, with a check that fails past 30 mm; the other Pi-to-CPLD lines are 4.5-43 mm routed, 20 of 23 under 34.
     What it costs is now in the README: the PI_D bus and the latch strobes, which carry the Pi's fast transfers and
     not 68000-speed signals as first assumed, run 20-26 cm to the latches by the plug, and the switch side up to 18 cm
     onto the SE's own lines. Then, from the 3D viewer, the owner wanted every header out of where a 3B's USB and RJ45
     stand: the keep-out now covers the 3B's board, its ports with their 2.8 mm overhang and 40 mm of plug room,
     x 76.3-141.8, and the fan, USB, stock and jumper headers went to the rear middle, pins pointing away from the Pi.
     3D models went into the board (KiCad's where they exist, a box model of the 3A+ components-down and of the plug
     made by `tools/vrml.py`). Freerouting, with a via keep-out over the 3B's ports, left 2 of 139 nets open (SE_E,
     LTCH_D_WR_U); it rejected a bottom-layer cost setting, so 41 % of the track is on the bottom.
   - *The Pi beside the plug, a fan, the Performer's arbitration, four layers (pds-card-3, 25 November 2026).* The
     Pi 3A+ moved beside J1, turned over about its short axis so that a 3B's ports and their 40 mm plug room reach away
     from the plug (the 3B keep-out moved to x 68.9-134.4); the CPLD, the latch U2 and both CBTD switches went under it,
     between its header and J1, and U3-U5 behind the header. The price: with the slope met at the Pi's rear edge (0.01
     mm margin), its audio jack, HDMI and micro-USB sockets stand 1.6, 0.5 and 0.2 mm past Apple's outline at the front
     (warning 9e; the alternative was the Pi's back 0.15 mm over the slope). The owner's 30 mm blower followed, on a
     JST-SH header wired as the Raspberry Pi 5's FAN connector (checked against Raspberry Pi's documentation: 1 +5 V,
     2 PWM, 3 GND, 4 tachometer), PWM straight from the CPLD, the MOSFET, flyback diode and full-speed jumper gone; it
     lies left of the Pi on three M2 screws, in a notch of the 3B zone (off for a 3B on the bench), outlet towards the
     Pi. The SoC turns out to sit behind the Pi's USB socket from the only open side, so the air reaches it along its
     rear face, not across it, and the USB pigtail needs a right-angle plug. Then docs/22 section 10's reading of the
     MicroMac Performer: the card holds /BR for as long as it owns the bus (with /BGACK after /BG as insurance), stock
     mode is the Interrupt switch held through a reset (in a small C8M clock domain, so it works with no Pi; the stock
     jumper went), /PMCYC is dropped. The cycle machine stays on the Pi's 200 MHz clock, which gives the same S2 /AS
     and S7 latch point the Performer gets from C16M without a second clock domain on the Pi's side. Icarus Verilog:
     1608 checks pass, four broken copies fail; yosys 145 LUTs, 117 flip-flops. Routing on two layers stopped at about
     50 open connections; the owner chose four (JLC04161H-7628: signals, ground, 3.3 V, signals), with the planes'
     fan-out and GPCLK0 placed before the router and ground stitching after: 110 of 135 nets
     complete, 40 connections open (mostly the data latches' slot side and the Pi's bus to them), no clearance under
     0.15 mm by the validator's own check, which also found and fixed the hand-routed GPCLK0 clipping R1's pad. Not yet: KiCad's DRC, a
     person's routing of the rest.

146. **The floppy on the compact boards: a guard on the IWM's read window, the floppy's own figures on the wire,
   and the 400K drive's speed (25 November 2026).** docs/02's floppy part ("What it means for Aurora68") named three
   things a fast processor on the SE's bus puts at risk and two kernel jobs for them; the owner said yes to both.
   - *The read guard* (psmac_board_se.c, `iwm_access`). In the IWM's asynchronous mode a read that finds a byte
     (bit 7 set) clears the data register 14 of the chip's clocks later, about 1.8 us (MAME's iwm.cpp,
     `m_async_update`); a second read before then returns the same nibble. The IIci ROM's RdData has a few
     instructions between two reads ($4086E2C2-$4086E2D0): only the wire separates them. Now, after a read of the
     data register that returned bit 7 set, the Mac's next IWM access (any register) waits until `mac.iwmgap=`
     ns after that read came back, 2000 by default, 0 for none. The wait is on core 0, the 68k's, before it
     posts the request; the service core that carries the wire is not held and goes on with its errands, and
     the gap is measured from the reply, so on the wire it is at least as long. The board layer follows the
     IWM's eight state lines as the Mac's accesses set them (register n sets line n / 2 to n & 1), so it knows
     a data-register read (Q6 and Q7 low) and the motor (ENABLE). The IWM's accesses of every compact board go
     through the one function: `se`, `plus`, `512ke`, `512k`, `128k`.
   - *The figures* (`[PSMAC:IWM]` at each heartbeat in which the IWM was used): accesses, data-register reads and
     how many returned a byte; the spacing between data-register reads (reply to reply, those under 100 us
     apart: the driver's loops, not its pauses), overall and after a byte, the spacing the guard is about; a
     read's time from posted to answered (min, average, max); the guard's waits, total and longest. A second
     line: the Sony driver's own count of failed reads and writes (SonyVars+250, raised at $4086D36C before each
     retry), its last error (DskErr, $142, which the IIci driver writes only when a call fails), the seeks the
     ROM's stub counted and the 400K speed's writes. A third, from psmac_bus.c: the requests to the IWM that
     waited more than 10 us for the service core, of how many, how many in the middle of a sector (a byte read
     within 100 us before), and under which errand: each errand names itself as it starts (`psmac_errand`) and
     the last 16 changes are kept with their times, so the one that was running when the request was posted is
     found (the service loop, the heartbeat, the speaker's halves, its VIA lines and VBL poll, screen rows, the
     screen check, the Plus's keyboard and mouse, the interrupt poll, the 400K speed, the PC and Apple II cards).
     `slot.posted_at` is now taken for every request, not only with `mac.buswait=1`.
   - *Errands while the floppy is in use* (an IWM access within the last 5 ms). The screen's rows and their check
     wait (they have no deadline; rows stay marked), as does the heartbeat, by one period at most (its reports
     hold the wire for tens of microseconds), and a new exchange with the Plus's keyboard (an exchange holds the
     wire 300 us and more; its hold loop now lets the Mac's requests in between its reads). The Plus's mouse is
     polled as before, its three reads with the Mac's requests between them: a poll put off is a quadrature edge
     lost. The speaker's halves are written as before, one byte at a time between the Mac's cycles: putting them
     off for the floppy would underrun, since the driver polls the IWM without a pause for a whole revolution
     while it reads (about 150 ms, eighteen halves), and an IWM access waits at most one of the speaker's byte
     writes, a microsecond or two on the GPIO, against the 16 us a GCR byte lasts; the guard's own 2 us are
     exactly when the service core is free for those bytes. `mac.iwmsound=N` writes a half only when no IWM
     access came in the last N us, for the case where the stall line names the speaker (the half is then
     repeated: a crackle while the floppy reads; counted as "put off").
   - *The 400K drive's speed, read in the 64K ROM* (rom/original, supplied this morning; docs/02's floppy part
     corrected). The single-sided drive turns at the speed of a pulse-width signal the Mac makes from the low byte
     of each sound-buffer word. The 64K ROM's driver sets it at every seek: the wrapper at $401C86 calls a routine
     at $401BBE that takes the zone (track / 16), a speed 0-399 from the drive's table, and writes 370 low bytes,
     each a state of a 6-bit shift register (s >> 1 | ((s ^ s >> 1) & 1) << 5 steps it; each step shortens the
     pulse by one), two neighbouring states mixed in tens, so that the average pulse is (speed + 11) / 10 steps.
     The table is measured: MakeSpdTbl ($401E82) sets the trial speeds 128 and 256, FigTrkSpd ($401F18) times
     15 tachometer pulses (a quarter turn) against VIA timer 2 four times at each, and the zones are interpolated
     toward ten target words at $401E68, the same in the 128K, 512K, Plus and SE ROMs; as rpm (15 pulses at 60 a
     turn, the timer at 783.36 kHz) they are the windows 385.6-401.4, 420.8-437.9, 462.9-481.8, 514.3-535.3 and
     578.5-602.2 for tracks 0-15 ... 64-79, Apple's 394, 429, 472, 525 and 590 rpm within +-2 %. ReSeek
     ($40195C) measures again after four minutes. The SE's and the Plus's SetSpeed count 0-440 from another state
     (the same pulses, eleven apart).
   - *The table here.* The middle of each window through the drive's speed line as MAME's mac128 and macplus models
     have it (342.5 rpm at 9.4 % duty, 702.5 at 91 %, the duty (10 x pulse - 11) / 419), which is also what
     Apple's own interpolation gives on that line (88 for zone 0 from its 128 and 256): speeds 88, 122, 163, 212
     and 275, which that line turns back into 393.7, 429.5, 472.7, 524.2 and 590.6 rpm. Not Apple's measurement:
     the tachometer is a sense line read through the IWM, whose lines the IIci ROM's driver owns; timing a
     quarter turn would mean moving them between the driver's accesses and putting them back, a second driver
     inside the first, and the testbed's line is fixed, so it could not be tried there. `mac.floppyspeed=+N` or
     `-N` moves every zone by N (about 1.05 rpm a unit), as Apple's per-drive correction did (the word at +$16 of
     the drive's record, added to every zone).
   - *The ROM patch* (rom/patches/iici.json "flop:", docs/06 section 2c). The IIci driver kept the SE's seek
     wrapper ($4086D4B0: `bclr #11,d6; move.l JSeek,-(sp); rts`, called before every sector's I/O from ReSeek
     at $4086D144, and at $4086CC98, $4086CCA8 and $4086EA68) and dropped its call of SetSpeed; Seek itself is
     $4086D4BA (vector $236), and patching the wrapper rather than Seek keeps a System patch of JSeek in the path.
     The wrapper jumps to a 112-byte stub in the zero padding at 0x62AC0: the wrapper's `bclr`; the window
     ($900000 in 24-bit mode, $F9000000 with MMU32Bit set); if it says 'PSMB' and `struct psmb_floppy` (window
     +$90, psmb.h) says 'SP', the track goes there and a seek is counted, and for a seek into another zone the
     kernel's wait per zone (`mac.floppywait=`, 1500: 150 ms) times the zones moved, at most SonyVars+56 (400
     ms), goes into SonyVars+20, which Seek still waits out for a 400K drive ($4086D512) and which SetSpeed used
     to fill (32 x the change of speed, 150-400 ms). The kernel writes 'SP' only on `mac.board=128k` and `512k`,
     or with `mac.floppyspeed=on`: elsewhere the stub does the wrapper's two instructions and one read of the
     window. Checksum 36AC1C28 -> 36BA4653; the delta (psmac_rom_delta.h) also brings an image patched with the
     previous set up to date (checked).
   - *The kernel* (`spd_service`, `spd_write`): the service core looks at the stub's seek count on every turn and,
     when the track's zone differs from the one written, writes the 370 low bytes (byte writes to the odd
     addresses of the main sound buffer, the Mac's requests between them; with `mac.sesound=off`, where the ROM's
     PA3 may pick the alternate buffer, that one too); zone 0 is written before the 68k starts. Each write is
     logged with the track, zone, speed, the two states and their mix, and the rpm on the drive's line.
   - *An external 400K drive on the SE, Plus or 512Ke.* Their internal drives are 800K drives that set their own
     speed (MAME applies the line to the 400K drive alone), but an M0130 on the external port takes it from the
     same low bytes. `mac.floppyspeed=on` turns the same code on there; it costs the 370 writes per change of zone
     and nothing for an 800K drive, whose Seek ignores SonyVars+20.
   - *The IWM's mode on the 128K, 512K, 512Ke and Plus* (found by the testbed's first runs; `iwm_access`). The IWM
     counts bit cells in its own clock, and its mode register says how: bit 3 fast (2 us cells at the rated clock)
     or slow (4 us, the Apple II's 5.25" drives), bit 4 a clock of 8 or 7 MHz. The SE clocks its IWM at 15.6672 MHz,
     and the SE ROM ($4352A4) and the IIci ROM ($4086D676) write $17, slow at "8 MHz", which at twice the rated clock
     is 2 us cells; the 128K, 512K, 512Ke and Plus clock theirs at 7.8336 MHz, and the 64K and Plus ROMs write $1F,
     fast ($401DC2, $418898). MAME clocks the two machines' IWMs the same way (macse_ps at C7M x 2, macplus_ps at
     C7M). With the IIci ROM's $17 the IWM of those four boards looks for 4 us cells in a 2 us stream, and no floppy
     can be read at any speed: on these boards nothing had tried one yet. Now on them a write of the mode register
     (Q6 and Q7 high, the motor line low) goes to the chip with bit 3 set when bit 4 is set and bit 3 clear, and a
     status read that shows the translated mode gives the ROM its own back, which it compares with $17 before every
     I/O ($4086D670). Logged once; `mac.iwmmode=keep` leaves the mode alone.
   - *In the testbed* (mac512k_ps, System 7.1 from the card's image, 32 MiB, `mac.sesound=off mac.audio=off`
     for a short chime, a 409,600-byte HFS floppy made with a copy of tools/mac/hfsgrow.py, since hfsutils will
     not make a volume under 800K; MAME's floppy device `:fdc:0:35sd` and mame/floppy.lua's time divisor 64,
     with a tap that turns the low bytes into rpm by MAME's own formula and counts the bytes the Mac read):
     the bytes the driver read from the disk at the Start Manager's look for a startup disk, the
     driver's figures, and the rpm. MAME's machine clears its RAM at start, so without the kernel's bytes the drive
     turns at 301.0 rpm (low bytes 0); the kernel's zone 0 gave 393.7 rpm and the eject's seek to track 79 zone 4,
     590.6 rpm, both read back in MAME as written. The first runs read nothing either way, and that found the IWM's
     mode (above): with the speed right and the ROM's mode, 13,598 bytes read, 81 % of them $FF, not one $D5 or $AA,
     no address mark. Then, the same image and options, with the mode put right:

     | | bytes read | not disk bytes | $D5 | $AA | $FF | address marks | data marks |
     |---|---|---|---|---|---|---|---|
     | speed set (393.7 rpm) | 24,834 | 70 (0.3 %) | 75 | 110 | 2,891 (12 %) | 4 | 2 |
     | `mac.floppyspeed=off` (301 rpm) | 27,655 | 12,466 (45 %) | 0 | 27 | 3,038 | 0 | 0 |
     | speed set, divisor 1024 | 15,624 | 20 | 43 | 80 | 1,624 | 15 | 10 |

     So MAME does model the dependency: at the wrong speed half of what the IWM frames is not a disk byte and no
     mark comes. In none of the runs did a read succeed: each time the driver counted 18 failed reads and the
     Start Manager ejected the disk (DskErr -67, no address mark, or -69, a bad address field), as on the SE's 800K
     drive in item 93. The bytes that reach the Mac have holes: of the 15 address fields after a mark in the last
     run, one came whole (track 0, sector 8, side 0, format $02, its checksum right) and the others had lost bytes
     (`96 FF FF AA AD`: the track, then the next data mark). The bridged reads took 0.5-2 ms of wall clock on
     average and up to 15-20 ms (a machine shared with another job that held two of the four cores), 8-30 us of
     emulated time at a divisor of 64, around and above the 16 us a byte lasts. The guard never waited at 2000 ns (no two
     reads came that close); with `mac.iwmgap=3000000`, a gap the testbed's reads do come inside, it waited 527 to 574 times in each five seconds of
     reading, 1.1 s in all (the longest 12 ms: the gap plus QEMU's own pauses of the 68k's core), and the bytes
     came as before (25,967 read, 41 not disk bytes, $D5 86 times).
     The stall line names the Plus's keyboard and mouse most often in this testbed (its poll is three bridged
     reads, 8,000 times a second) and the longest stalls, 1.5-36 ms, are QEMU's scheduling; on the GPIO those
     reads are a few microseconds. A file written and read back from the Finder, the remote control's file tools
     and checksums on the host were not reached: the disk never mounted, here as in item 93.
   - *What to look for on the SE* (any compact board, while a floppy is read or written): the `[PSMAC:IWM]` line's
     "after a nibble" minimum (with `mac.iwmgap=0` it is the wire's own spacing: under 1800 ns means the guard is
     needed, and with the default it should read 2000 or a little more), the read's average and maximum on the
     wire, the guard's waits (at most one for each byte read, some 60,000 a second while the drive delivers; none
     at all if the wire's reads are already 2 us apart), and the stall line: any stall in the middle of a sector is a byte
     at risk, and the errand it names is the one to look at; "0 of N" is the goal. The second line's failed reads
     should stay at 0 for a good disk. On a 128K or 512K, the speed line at each change of zone, and failed reads
     that stay at 0 on tracks 64-79 as on 0-15; `mac.floppyspeed=+5` or `-5` if they do not.
   - *Not verified:* anything on hardware. The guard and the figures are for the owner's SE: what the GPIO's
     reads of the IWM cost, whether two of them come inside 1.8 us, and the stalls in front of IWM accesses.
     Whether Apple's speeds on the drive's datasheet line suit real 400K drives (Apple measured each one) is for
     a 512K or 128K, if a tester has one; a file read and written on a floppy, which the testbed cannot do
     (item 93).

147. **Thrown off the WiFi every few seconds: two LE links at 7.5 ms on the shared antenna, and one SSID on five
   access points (25 November 2026).** The owner: since a restart this morning the SE keeps losing the WiFi in the
   office, whose network (the owner's office SSID) is served by about five access points; "we need to connect to the
   strongest, but when booting that might change its BSSID". It had worked in the morning with the same Bluetooth
   devices. Later the same day: "with bt=off wifi came back up". The saved log (499 lines) showed one cycle about five
   times: a scan that found one or two networks in all (an office with five access points and neighbours), the SSID at
   -68 dBm on channel 1, a join that went through (authentication, association, link up, WPA handshake, connected,
   PM 0), and 1 to 15 s later `join failed (status 1)`, `disconnected by the network (event 11, reason 8)`, `link down
   (reason 2)`, a retry. Once an access point at -43 dBm on channel 1 answered the join with status 3; once the kernel
   joined one at -78 dBm on channel 11 (-81 once connected). Bluetooth's own scans were off (duty 0.0 %); its two LE
   links, the keyboard's and the mouse's, ran at 7.5 ms intervals with latencies of 30 and 60, "updates asked 1,
   refused 0" on each.
   - *What the log says that it did not say in words.* Event 11 is E_DISASSOC, not E_DISASSOC_IND (12): the
     firmware reporting that *our* side left the access point, with 802.11 reason 8, "leaving the BSS", the reason a
     station gives as it goes; an access point that throws a station off sends DISASSOC_IND or DEAUTH_IND (6). Before
     it, every time, an E_SET_SSID with status 1 (failed), though the kernel had started no join (no "joining" line):
     the firmware's own attempt to join or move, failing, and the firmware then leaving the access point it was on.
     Until today both kinds were logged as "disconnected by the network". The firmware's own moves themselves (E_ROAM,
     the start events) were not in the event mask, nor E_REASSOC, which the code handled.
   - *Bluetooth, the likelier cause.* After the restart both LE devices sent an L2CAP Connection Parameter Update
     Request for 7.5 ms and nothing longer. `bt_le_min_floor` (item 141) raised only a range that reached 15 ms, so
     7.5-7.5 was asked of the controller as it was. Latency 30 or 60 lets the *peripheral* skip events; the central
     transmits at every one of them, two links each every 7.5 ms, on the antenna the BCM43438 shares with the WiFi
     (btc_mode 1, time sharing). In the morning the links presumably ran at the 30 to 50 ms the host asks for when it
     connects (item 141), and the WiFi held. The update came by L2CAP and not by the link layer's Connection Parameters
     Request procedure because the host's LE event mask (0x1f) leaves out the Remote Connection Parameter Request
     event: the controller then refuses that procedure itself, and the device falls back to L2CAP (the Core
     specification, Vol 4 Part E 7.7.65.6 and Vol 6 Part B 5.1.7; an inference from the mask, not seen on the air).
     Now (bthost.h, btle.c): while the WiFi is in use (scanning, joining, connected or about to try again: alice_net.c
     tells bt_pi.c at each state change, `bt_pi_wifi_use`), a request whose longest interval is under the floor is
     answered with result 1, rejected, and the link keeps what it has. The floor is `bt.lefloor=` (15 ms by default),
     half as long again with two or more LE links up (22.5 ms). Refusing rather than accepting and then asking the
     controller for the floor: the Core specification (Vol 3 Part A 4.20) lets the central refuse and leaves the
     link unchanged, and Linux's `l2cap_conn_param_update_req` refuses every request outside its bounds the same way
     (a maximum above the connection's `le_conn_max_interval`), so HID devices meet refusals every day; a device told
     yes and then given something else asks again or takes it for an error. A device may ask again (each is refused,
     the first three logged, then every tenth) or disconnect: one that goes within 10 s of a refusal is counted
     against its pairing, and after three such departures it is given what it asks for (a keyboard that works beats one
     that keeps leaving; the log says so). A link already under the floor while the WiFi is in use (made before the
     WiFi started, or given its way) is asked up to it with LE Connection Update, min = max = the floor, its latency
     cut where the supervision timeout could no longer cover it, three seconds after it came up and at most twice.
     With the WiFi off every valid request is taken as before; `bt.lefloor=0` is the old behaviour throughout. New
     lines: `asks for connection interval 7.5-7.5 ms: refused, the WiFi is in use (floor 15 ms); it stays at 50 ms (1
     so far)`, `connection interval 7.5 ms is under the floor while the WiFi is in use: asking for 15 ms, latency 30
     (try 1 of 2)`, `connection interval now 15 ms (12 x1.25 ms), latency 30, timeout 3000 ms (floor 15 ms while the
     WiFi is in use)`, `went 2 s after its interval was refused (1 of 3: then it is given what it asks for)`, and on
     the heartbeat's `LE link` lines ` | floor 15 ms (the WiFi in use)`, with `under it refused N` and `UNDER IT` when
     they apply. tools/bt_test.c tests all of it against its scripted controller (its run: 125 checks in all, 0
     failed); the testbed has no
     Bluetooth controller. Generic: right for Alice68 as well.
   - *The scans.* The escan's parameters are Linux's (active, all channels, the firmware's dwell: 40 ms per channel
     active and unassociated, 120 ms passive, as `brcmf_dongle_scantime`); nothing there explains one network in an
     office. What could: the escan's final event was taken as the end whatever its status, and the status was not
     logged, so an aborted scan (status 4, ABORT, or 9, a new scan in its place) looked like a finished one with
     whatever had arrived. Who would abort it is not established without the chip; the suspects are the firmware's
     own attempts to get back to the network after a loss (its roaming is on by default) and the Bluetooth links'
     share of the antenna, which cuts every channel's 40 ms into pieces. Now the end says what it was: `scan: 8
     networks, 5 of them "SSID" (complete, 560 ms)` or `(aborted (status 4), 200 ms)` or `(no end in 10 s, ...)`.
     A scan that did not end cleanly, or a join's scan that heard fewer than three BSSIDs of the SSID, is followed by
     one more pass, merged into the table, with an 80 ms active dwell per channel. Before the scan that follows a
     lost link the kernel now sends WLC_DISASSOC, which stops the firmware's own attempts. A full table (36 BSSIDs)
     used to keep the first 36 heard; now one of the SSID wanted, or a stronger network, takes the weakest other's
     place. The first join scan logs every access point of the SSID (`  AP ..cc:dd:ee: channel 1, -68 dBm, WPA2`:
     the last three octets only), later ones one line (`  5 APs: ..cc:dd:ee ch1 -68, ..ff:00:11 ch6 -72*, ...`, the
     star for one passed over for now).
   - *The choice* (wifi/fmac.c `fm_pick_*`, host-independent, tools/wifi_pick_test.c). The strongest BSSID of the
     SSID. One that disconnected us is skipped for 90 s while another within 10 dB of the strongest is heard; one
     that could not be joined (the -43 dBm one's status 3) for 60 s while any other above `wifi.minrssi` is heard: a
     BSSID that cannot be joined is no use however strong, and with the 10 dB rule alone the testbed showed the
     kernel choosing it again and again. After three failed joins in a row with a BSSID named, the join is by name
     only and the firmware chooses; its outcome starts the count again. Nothing under `wifi.minrssi=` (-80 dBm) is
     chosen while a better one was heard in the last minute: the scan is done again, twice, then by name only. The
     log says why: `choosing ..cc:dd:ee: channel 6, -60 dBm (..ff:00:11 at -43 dBm could not be joined: skipped 57 s
     more)`, `... (the strongest of 5)`, `... though it disconnected us: no other within 10 dB`, `3 joins with an
     access point named failed in a row: by name only, the firmware chooses`. A join's E_SET_SSID failure while
     connected is the firmware's (`the firmware's own join attempt failed while connected (status 1: failed,
     ..cc:dd:ee): not counted as ours`) and counts for nothing; ours while joining count. Disconnections now say whose
     side: `disassociated by our side, from ..cc:dd:ee (event 11, reason 8: leaving the BSS)`, `disassociated by the
     access point ..cc:dd:ee (event 12, ...)`, and the loss `lost ..cc:dd:ee after 5 s (our side left it, just after a
     join or roam attempt of the firmware's own): skipped for 90 s where another is within 10 dB`.
   - *Roaming.* Linux's brcmfmac leaves roaming to the firmware unless `roamoff=1`: `brcmf_dongle_roam` sets
     `roam_off` 0, WLC_SET_ROAM_TRIGGER -75 dBm and WLC_SET_ROAM_DELTA 20 dB for all bands, and handles E_ROAM
     (`brcmf_notify_roaming_status`: on success the new BSSID is read and the link stays). The kernel now does the
     same, except `bcn_timeout`, left as the firmware has it and logged (Linux sets a shorter one with roaming on, a
     few beacons, which with Bluetooth taking the antenna would give up on an access point sooner). E_ROAM, E_REASSOC, beacon loss (31), E_ROAM_PREP (32),
     JOIN_START, ROAM_START and ASSOC_START (36-38) are in the event mask; the start events are logged only while
     connected, when they are the firmware's own. On E_ROAM the link stays up, the BSSID, channel and RSSI are read
     (`roamed to ..cc:dd:ee: channel 1, -67 dBm (from ..ff:00:11); the link stays up`); a BSSID that changes in the
     5-second figures without an E_ROAM is reported the same way. Whether "join failed (status 1)" on the SE was a
     roam attempt cannot be told from that log, which had none of these events; the next one will. Because it came
     just before every loss, `wifi.roam=auto` (the default) turns the firmware's roaming off for the session (roam_off
     1, set before the next join, when not associated) once two losses within ten minutes each came within 5 s of a
     join or roam attempt of the firmware's own: `firmware roaming off for this session: twice in 17 s its own attempt
     came just before the link was lost (wifi.roam=on keeps it)`. `wifi.roam=on` keeps it on, `off` never has it.
   - *802.11v/k.* The bringup logs what the firmware lists (`wnm`, `bsstrans`, `rm` in its `cap` string) and the
     `wnm` iovar's value, and changes nothing: `802.11v/k: the firmware lists wnm bsstrans rm; wnm 0x0 (left as it
     is); bcn_timeout 8` (the testbed's simulated values). Upstream brcmfmac sets no `wnm` either. If the APs steer with
     BSS Transition Management requests, a firmware that answers them itself would do it through its own roaming; with
     roaming off nothing answers them, and a steering AP eventually disassociates the station, which then shows as
     event 12 and is handled as a kick. Whether 7.45.241 for the 43430 lists or enables wnm, and whether enabling it
     is safe with the firmware's supplicant, needs the real chip's log line.
   - *Reconnecting.* After a lost connection the next try is at once (300 ms, no backoff): three quick tries after a
     link that lasted 30 s or more, one after a shorter one (so an access point that drops us every few seconds does
     not make the kernel hammer the network without pause; the backoff is cleared once a link has lasted 30 s).
     `trying again at once (2 more quick tries)`.
   - *The testbed.* QEMU has no WiFi chip, and `mac.wifisim=` replaces the whole driver, so none of the above ran
     there. `mac.wifisimfw=1` (alice_psmac.c) keeps the real driver and puts a small FullMAC firmware under it: it
     answers the commands and iovars and sends the events, escan results as bss_info records with an RSN element so
     that fm_escan_parse reads them. Its world: five BSSIDs of `wifi.ssid=` (-43 dBm on channel 1 refusing every join
     with status 3, -60 on 6, -64 on 11, -68 on 1, -78 on 11) and three neighbours; the first scan aborted after two
     results; then one script per connection: the firmware's own join failing and its leaving (the SE's pattern), a
     roam followed 6 s later by the new access point disassociating us, the first pattern again, then quiet. The run
     (solo board, 150 s, `mac.wifisimfw=1 wifi.ssid=Office`): the aborted scan noticed and scanned again (8 networks, 5
     of them, second pass); the -43 dBm one chosen, refused, passed over; the -60 dBm one joined; dropped after the
     firmware's attempt, the -64 dBm one joined at once; the roam followed (`roamed to ..00:00:a1 ... the link stays
     up`); kicked by that access point (event 12), the -64 one again; dropped a second time after a firmware attempt,
     and roaming turned off for the session (`roaming: off in the firmware (roam_off 1; turned off for this session by
     wifi.roam=auto)` before the next join); the -78 dBm one joined, the only one not passed over, and kept. With the
     10 dB rule alone the first run joined the -43 dBm one three times in a row before the firmware was given the
     choice; hence the rule for one that cannot be joined.
   - *What to look for in the SE's log.* `[BT] ...: asks for connection interval 7.5-7.5 ms: refused, the WiFi is in
     use (floor 15 ms)` once the WiFi is up, the heartbeat's `[BT]   LE link` lines at 15 ms or more (`floor 22.5 ms
     (the WiFi in use)` with two devices), and the WiFi staying connected with Bluetooth on; then the `scan:` lines'
     ends (complete or aborted), the `  AP` lines (are all five there?), `choosing`, and whether the firmware's own
     `starts a roam of its own`, `roamed to`, `the firmware's own join attempt failed` and `disassociated by our side
     / by the access point` lines come before a loss.
   - *Not verified:* anything on the chip. Whether the BCM43438's controller and the owner's keyboard and mouse take
     the refusal quietly; whether 15 ms (22.5 with two) is enough for the WiFi or the floor must be higher; what
     aborted the scans; whether 7.45.241 sends E_ROAM, ROAM_START and the rest for its own moves and whether its
     roam_off, roam trigger and delta are taken while up; what it does with BSS Transition requests.

148. **Virtual SCSI devices: a CD-ROM drive and hard disks on the Mac's own SCSI bus, for A/UX (25 November 2026).**
   The owner will install A/UX 3.x tomorrow, from CD images (.iso, .cdr, .toast). A/UX's kernel drives the NCR 5380
   itself and cannot use PiDisk (a Mac OS driver over the mailbox), so its installation CD and the disk it installs onto
   must be SCSI devices. The owner asked for "ISO support": devices served from image files on the SD card and answered
   by the kernel on the Mac's SCSI bus, on the solo board and on the SE family, where every other SCSI connection goes
   to the real chip. (The MMU A/UX also needs is the separate `mmu-experimental` work.)
   - *One 5380, shared* (`emu68/src/psmac/psmac_scsidev.c`, new, with `psmac_scsidev.h`). The solo board's 5380 and
     its direct-access target (item 35) moved there unchanged in their bus behaviour (the registers, the REQ/ACK
     handshake, the pseudo-DMA windows, DRQ in the bus and status register, the interrupt on a phase change during
     DMA, on a bus reset and on a lost BSY), with targets of two kinds behind it: hard disks (type 0; the solo
     board's card images are now such targets) and CD-ROM drives (type 5, removable). The SE board's "empty bus"
     (item 70: no terminator, `mac.sescsi=empty`, the 128K and 512K) was a 5380 with no target answered in
     `psmac_board_se.c`; it is this 5380 now, with whatever virtual devices there are on it. Each target keeps its own
     sense data, its logical block size, PREVENT MEDIUM REMOVAL and a UNIT ATTENTION; IDENTIFY's LUN (A/UX selects
     with ATN), ABORT and BUS DEVICE RESET in the message out phase are understood; a LUN other than 0 is not there.
   - *The diversion on a real bus* (`psmac_scsidev_bus_write`, called by `psmac_board_se.c` for every write of the
     Mac's to the 5380). The Mac's writes are shadowed (data, initiator command, mode, target command) while they go
     to the real chip. The IIci ROM selects as the 5380's data sheet says: arbitration won, SEL and BSY asserted, the
     IDs on the data lines, then BSY released (MAME's `ncr5380.cpp` takes the selection at that write too). When that
     write selects an ID a virtual device owns, it is kept off the real bus: the real chip's initiator command and mode
     registers are cleared (SEL, BSY, the data lines released: the bus free, so no real device ever saw a selection,
     BSY having been asserted until then), and from then on the registers, the pseudo-DMA windows and the RBV's SCSI
     interrupt flag are answered by the model. After the target's COMMAND COMPLETE the bus is free; the Mac's accesses
     stay with the model until it starts something the real bus must see: an arbitration (mode register bit 0), a
     reset, or a selection of a real ID without arbitration. The real chip is then given the registers the Mac last
     wrote (data, target command, initiator command without ACK, BSY or RST, mode without arbitration) and everything
     goes to it again, the write that started it included. So the real bus has only whole connections with real
     targets, and every arbitration of the Mac's happens on it. A reset the Mac puts on the real bus resets the
     virtual targets too (their block size, PREVENT).
   - *The IDs.* A virtual device must not share an ID with a real one. The first selection of each virtual ID in a
     session is let through to the real bus as the Mac made it; if BSY comes back within 20 ms and 2,000 reads (the
     testbed's MAME bus advances only as it is read), a real device has the ID: the virtual device is turned off for
     the session (`[SCSI] WARNING: a real device on the SCSI bus answers ID 6 ...`, also in amber on the HDMI splash)
     and the connection is the real device's. Otherwise the real bus is let go and the model answers, as for every
     later selection. `scsi.probe=off` skips the check. ID 7 is the Mac's. On the solo board the card's disk images are
     IDs 0, 1, ... by their order and a virtual device's ID is taken from them (that image becomes a PiDisk volume).
   - *The CD-ROM drive.* INQUIRY says `SONY    CD-ROM CDU-8003A1.9a`, the AppleCD 300 with Apple's firmware, which
     Apple's CD-ROM driver and A/UX accept (`scsi.cdvendor=`, `scsi.cdproduct=`, `scsi.cdrev=`; `_` for a space).
     Like Apple's drives it starts in 512-byte logical blocks and returns to them at every reset, so the ROM can read a
     CD's block 0 and its driver partition, and MODE SELECT's block descriptor switches it to 2048 and back (any other
     size: ILLEGAL REQUEST, invalid field in the parameter list); `scsi.cdblock=2048` starts at 2048. Commands: TEST
     UNIT READY, REQUEST SENSE, INQUIRY (and its page 0), READ CAPACITY, READ(6), (10) and (12), MODE SENSE(6) and (10)
     (pages 1, 2, $0D, $0E and Apple's $30; current, changeable and default values), MODE SELECT(6) and (10), READ TOC
     (formats 0 and 1, LBA and MSF; one data track and the lead-out), READ HEADER, READ SUB-CHANNEL, START STOP UNIT
     (eject, and load the same CD again), PREVENT ALLOW MEDIUM REMOVAL, SEEK, REZERO, VERIFY, RESERVE, RELEASE, SEND
     DIAGNOSTIC, and Apple's own $C0 (eject), $C1 (READ TOC, BCD addresses), $C2, $CC (audio status) and the audio
     controls, as MAME's Apple CD-ROM (`src/devices/bus/nscsi/cd.cpp`, from Apple's CDSC driver) answers them. The
     audio play commands answer ILLEGAL MODE FOR THIS TRACK; anything else CHECK CONDITION, ILLEGAL REQUEST, and the
     command is logged once (`[SCSI] ID 3 (CD-ROM): command $xx ... not supported`). With no CD: NOT READY, MEDIUM NOT
     PRESENT; after a new one: UNIT ATTENTION, medium changed, once.
   - *The hard disk*: READ and WRITE (6) and (10), WRITE AND VERIFY, VERIFY (with BytChk the data is taken), READ
     CAPACITY, MODE SENSE pages 1, 2, 3, 4 (16 heads, 32 sectors), 8, $0A and $30, MODE SELECT (512-byte blocks only),
     FORMAT UNIT (logged, no work; a defect list taken and dropped), REASSIGN BLOCKS, READ DEFECT DATA (an empty
     list), SYNCHRONIZE CACHE, SEEK, REZERO, START STOP, RESERVE, RELEASE, SEND and RECEIVE DIAGNOSTIC, READ and WRITE
     BUFFER, and Iomega's $06 (item 52). INQUIRY `AURORA68 Virtual Disk 1.0` (`scsi.hdvendor=`, `scsi.hdproduct=`).
     Apple's page $30, which HD SC Setup looks for, is now `$B0 $16 "APPLE COMPUTER, INC   "`, as MAME's hard disk
     (which runs Apple's own setup programs) answers it; the solo board's disks had answered "APPLE COMPUTER, INC."
     with a full stop under page code $30 since item 35.
   - *The images.* `scsi.cd=NAME[:ID]` (ID 3 by default; `empty` for a drive with no CD; more drives with more of
     them) and `scsi.disk=NAME:ID` (any number, or several with commas) name files in the card's root
     (`psmac_card.c`, `scsi_scan`): each is served from the card as the Mac asks through the cache of item 142, never
     read whole (an A/UX CD is 600 MB and more), the disks' writes written back into the file in place as for the
     other card images; they are not offered as PiDisk volumes as well (`scsi_owns`), and `imgs[]` has room for eight.
     A name with a `/` is a host file through semihosting (the testbed). A missing disk file means no disk at that ID;
     a missing CD file, a drive with no CD. `psmac_option_nth` (`psmac_bus.c`) reads an option given more than once.
   - *Changing the CD* while the Mac runs: `POST /scsi/cd?name=FILE[&id=N][&force=1]` and `?eject=1`, `GET /scsi`
     (docs/13); `tools/aurora68.py cd NAME | --eject [--force]`, `aurora68.py scsi`. The drive is NOT READY at once;
     core 3's next card pass finds the file and puts it in the old CD's place in `imgs[]` (its extents replaced, the
     cache's slots of it emptied: a session can change CDs any number of times), and the next command gets UNIT
     ATTENTION. While the Mac holds the CD (PREVENT MEDIUM REMOVAL) the request is refused with 409 unless `force=1`,
     a real drive's paperclip hole. Not done: Aurora68 Disk's menu for it (next).
   - *Starting from the CD*: `mac.boot=cd` (`psmac_mbox.c`). The startup-device view of item 67 shows the Mac
     `ff ff ff dc` (SCSI ID 3's driver; `df` less the CD's ID) from each start until the Finder runs, so the Start
     Manager loads the SCSI drivers and tries the CD's first; no boot record runs at state 0, and PiDisk still opens at
     state 1, so the card's images mount. The window comes down once the Finder runs, so the Startup Disk control
     panel sees and sets the real parameter RAM; at the next RESET it is up again (an installer that restarts the Mac
     starts from the CD again: the option is taken out when the installation is done).
   - *Found on the way: the Iomega driver and a CD.* The testbed's System 7.1 carries the Iomega Driver extension,
     patched to take any disk (item 52), as the release's images do. It found the HFS test CD (a removable drive with a
     partition map), mounted it as a writable volume, and retried the write of its master directory block for ever
     after ILLEGAL REQUEST: the Mac went no further than the Finder's start. A real CD-ROM answers a write with ILLEGAL
     REQUEST too, but a driver that does not know CDs takes that for a passing error. So the CD is write-protected
     wherever such a driver looks: DATA PROTECT for a write (the File Manager's "locked disk"), the write-protect bit in
     MODE SENSE, and Iomega's $06 answered as a write-protected Zip disk. With that the HFS CD mounts on the desktop,
     locked, through the Iomega driver, without Apple's CD-ROM driver. The same driver offers to initialize the ISO
     9660 CD and a blank disk ("This is not a Macintosh disk"); Eject answers it.
   - *Tests, native* (`tools/scsidev_test.c`, in `make -C mac check`; three runs over the same file: `solo`, `se`,
     `empty`; 274, 319 and 164 checks). The harness drives the 5380 as the SCSI Manager does (arbitration, selection
     with and without ATN, REQ/ACK by register and by pseudo-DMA) against a CD image and disks in memory, on the card
     (a stub of `psmac_card_img_io`) and in host files: every CD command above at 512 and at 2048, the block size
     refused at 2352, READ TOC in LBA, MSF and Apple's BCD, eject held by PREVENT, a CD changed (UNIT ATTENTION, then
     the new CD's blocks), a bus reset (512 again), LUN 1 absent, IDENTIFY; the disk's pages, a 200-block write read
     back, FORMAT UNIT with a defect list, VERIFY with data, a 700-byte MODE SELECT, reads past the end. The `se` run
     has a fake real 5380 with real targets at IDs 6 and 4 behind the kernel: the real disk at 6 answers between
     virtual connections, ID 3's selection reaches the real bus once (the check) and never again over 200 commands,
     every arbitration goes to the real chip, and the virtual disk asked for at ID 4 is turned off because the real
     device answers. The `empty` run never touches the real chip.
   - *Tests, the solo board in QEMU* (System 7.1 from the testbed image at ID 0; virtual devices as host files, then
     on a 64 MB FAT32 card image, `CARD=`; Aurora68 SCSI Test, `mac/scsitest`, in Startup Items: a 68k program that
     talks to every ID through the SCSI Manager, `_SCSIDispatch`, polled and blind, three passes 45 s apart). An ISO
     9660 CD at ID 3, an HFS CD with an Apple partition map at ID 5 (both made with `tools/mac/mkcd.py`) and a 40 MB
     blank disk at ID 4: INQUIRY `SONY CD-ROM CDU-8003A 1.9a`, READ CAPACITY 676 blocks of 512, then 169 of 2048 after
     MODE SELECT; the first 32 KB read at 512 (polled) and at 2048 (blind) with the same CRC-32, which is the files'
     own (011ffca6, 8594bb1f); the ISO's volume descriptor in frame 16 ("CD001", AURORA68_TEST, 169 sectors); READ TOC's
     lead-out at 169; back to 512. The disk: page $30, 64 blocks written blind at block 1000 and read back polled,
     the same CRC-32, and the image file holds the pattern. The HFS CD mounted on the desktop ("A68 Test CD",
     `docs/img/scsi-cd-desktop-solo.png`). From the card: the CD changed by name through the remote control between two
     passes (`--force`: the Iomega driver held it), the next pass got UNIT ATTENTION (key 6, ASC $28) and the new CD's
     CRC; ejected, NOT READY (key 2, ASC $3A); the disk's writes went back into `aux8.hda` on the card image ("2 slots
     written back"), which the host read back with the pattern in place.
   - *Starting from a virtual CD* (solo, a blank disk at ID 0, `mac.boot=cd`). A System 7.0.1 disk image with an
     Apple partition map and a driver, padded to 2048-byte sectors (`mkcd.py pad`), at ID 3: the ROM read the CD's
     block 0, loaded the driver from its driver partition at 512-byte blocks and read the System, which stopped with
     "This startup disk was created with Minimal software and will not work on this Macintosh model" (an install for
     another model). The testbed's System 7.1 image as the CD (read only, straight from `images/`, its SHA-256 the same
     afterwards): the Finder at t=34.7 s, 2,290 sectors read, none written (`docs/img/scsi-cd-boot-solo.png`).
   - *The SE board in the MAME full stack* (`MACHINE=macse_ps`, System 7.1 on MAME's SCSI disk at ID 6, a copy of the
     test image with the SCSI Test; the virtual ISO CD at 3, the HFS CD at 5, a 40 MB disk at 4, and a virtual disk
     asked for at 6 on purpose). The log: `a real device on the SCSI bus answers ID 6: the virtual disk ... is turned
     off`, then IDs 5, 4 and 3 "no real device answers it ... answers here"; the SE started from MAME's disk at ID 6
     (the Finder at t=291 s, as usual for the MAME SE). The SCSI Test, in all three passes: IDs 3, 4 and 5 as on the
     solo board, the same CRCs, the disk's pattern in the file afterwards, and ID 6 `SEAGATE ST225N`, 196,608 blocks:
     the real disk answering through the real chip between the virtual connections. The HFS CD mounted beside the
     real disk (`docs/img/scsi-cd-desktop-se.png`). Ejected through the remote control, ID 3 was NOT READY in the next
     passes. (The CD change by host path failed there because the remote control's 96-byte buffer cut the URL-encoded
     path; it is 400 bytes now, and the change worked on the solo board from the card.)
   - *Tools*: `tools/mac/mkblank.py NAME SIZE` (a blank disk image, sparse on the host: A/UX's installer partitions
     it), `tools/mac/mkcd.py iso|hfs|pad` (test CDs made from nothing: an ISO 9660 writer, an Apple-partitioned HFS CD
     through hfsutils, a disk image padded to whole CD sectors).
   - *What A/UX will need that could not be tried without A/UX* (the owner's first session tomorrow): (1) A/UX's own
     CD driver accepting the drive: it has the AppleCD 300's names and Apple's vendor commands; any command it sends
     that is not answered is logged once, with its bytes. (2) A/UX's block size: its kernel may read the CD's A/UX
     partitions at 512 or switch to 2048 with MODE SELECT; both work, and the log says each switch. (3) A/UX's HD SC
     Setup and installer on the blank disk: page $30, FORMAT UNIT (instant), the partition map and driver written like
     any data; if it refuses the disk, `scsi.hdvendor=`/`scsi.hdproduct=` can give it the names of a drive Apple sold
     (e.g. `scsi.hdvendor=QUANTUM scsi.hdproduct=FIREBALL1`). (4) Interrupts: A/UX may wait for the 5380's interrupt
     (the RBV's flag, raised for a virtual device's connection on a phase change during DMA, a bus reset or a lost
     BSY, as on the solo board) or poll; the DRQ line is not wired to the RBV, as in MAME's IIci, where A/UX runs.
     (5) Disconnection: a virtual target never disconnects; a real device that disconnects and reselects while the Mac's
     accesses are still with the model (after a virtual connection, before the next arbitration) is seen only at
     that arbitration. (6) Writes: what A/UX writes reaches the card 2 s after its last write and 10 s after the oldest
     at most; A/UX's shutdown does not go through the Mac's "you may now switch off", so wait 15 s after it before
     switching off. (7) A/UX itself on Aurora68: the MMU (the other branch) and a 68040 the A/UX version accepts.
   - *Kernel builds* (25 November 2026, the branch `scsi-devices` from main at 5bba1fd): the plain psmac kernel and the
     owner's full one (`-DPSMAC_PC=ON -DPSMAC_A2=ON` with Aurora86 and Aurora65). `make -C mac check` passes.

149. **The remote control's shared WiFi address: ARP answered by the kernel, the Mac's address kept on the card
   (25 November 2026).** The owner tested A/UX on the real SE today, with the remote on over the WiFi in the default
   shared mode (`remote.wifi=shared`: the kernel uses the Mac's MAC and IP address and takes TCP port 8068, item 86).
   Two things went wrong:
   - *A MacBook on the same SSID* (a mesh of five access points, no client isolation) *could not resolve the Mac's
     address*: `arp -n` showed "(incomplete)", ping and the remote failed, while the Mac's own traffic out (a radio
     stream, pings to other hosts) worked. With a static entry on the MacBook (`arp -s IP MAC`) ping (answered by
     Riptide) and `curl http://IP:8068/` (the kernel) both worked at once, so unicast both ways was fine and only ARP
     resolution failed. Whether the broadcast request reached the Mac and Riptide's answer was lost, or the request
     never arrived, could not be told: in the shared mode `classify()` left ARP to the Mac (it returned 0), so the
     heartbeat's `ARP asks 0 answered 0` was true whatever happened, and misleading.
   - *Under a system without Riptide* (A/UX's own Mac OS) nobody answered ARP at all, and the kernel did not even know
     the address: it took it from the Mac's own frames (`I.mac_ip[0]`), so the remote was unreachable even with a
     static ARP entry.
   What changed (`emu68/src/psmac/psmac_ip.c`, `psmac_card.c`):
   - *ARP.* In the shared mode a request for the shared address is now also the kernel's: it answers with the shared
     MAC address, the same answer the Mac's stack gives (two identical answers do no harm), and the request still goes
     to the Mac. Another device's ARP from that address is seen too (a conflict, below).
   - *The address from the card.* `macip.txt` in the card's root keeps the Mac's last WiFi address (one line, a comment
     line before it; made in one cluster like `pram.bin`, written only when the address the Mac sends from changes,
     never with `mac.card=ro`). At the next start, in the shared mode with nothing heard from the Mac yet, the kernel
     sends two ARP probes for it a second apart (RFC 5227's probe: sender address 0, so no cache learns anything) and,
     if no other device answers, takes it: a gratuitous ARP and an mDNS answer announce it, and ARP, port 8068 and
     pings are answered on it. A device that answers a probe, probes for the same address, or later sends from it
     before the Mac has, has it: the kernel gives it up (`another device (MAC) has the Mac's last WiFi address ...`)
     and waits for the Mac's own. As soon as the Mac sends from an address, that one is used (and written to the card
     if it is new). A link that comes up again probes the card's address again (it may be another network). The point
     of the probes: a DHCP lease may have moved on while the Mac was off, and a gratuitous ARP for another device's
     address would take its traffic.
   - *Ping.* An echo request to the shared address waits half a second for the Mac's own reply, which the kernel sees
     going out (`psmac_ip_mac_tx` matches the identifier and sequence number); if none goes out, the kernel answers.
     With Riptide there are no duplicate replies; with no stack, or with the Mac hung (when the remote matters most),
     ping still answers, 500 ms late, which also shows who answered. The alternatives were worse: answering at once
     gives every ping a duplicate under Riptide, and answering "when the Mac has been quiet for a while" fails both
     ways (an idle Riptide is quiet for minutes; a hung Mac's last frame may be recent). One request waits at a time.
   - *The heartbeat's line* in the shared mode: `broadcasts N, ARP requests N, for the Mac's address N: answered by the
     kernel N, by the Mac N | pings N: the Mac answered N, the kernel N`. "ARP requests" counts every request the WiFi
     delivered (other devices' too); "for the Mac's address" the ones a laptop sends when it looks for the Mac; "by the
     Mac" the stack's ARP answers seen going out. The first request for the address is logged on its own
     (`the first ARP request for the Mac's address A arrived (from B): the kernel answers it`). Broadcast and ARP
     counts alone reprint the line at most once a minute, so a busy network does not bury the log. On the wired port
     the line says `ARP requests N, for this address N, answered N`.
   - *Tested natively* (`tools/ip_test.sh`, in `make -C mac check`; `tools/ip_test.c` builds `psmac_ip.c` on the host
     with `-DPSMAC_IP_HOST` and drives it through the drivers' calls with a clock of its own): the shared mode with the
     Mac's stack (the address followed, announced, ARP answered from the shared MAC, a ping the Mac answers left to it,
     one it does not answered after 500 ms, SYN-ACK on 8068 and not on 80, the heartbeat's counts); the card's address
     with a silent Mac (two probes, nothing answered meanwhile, then the announcement, ARP, 8068 and ping; the same
     address from the Mac not written again, a new one written and followed); a writable card with no file yet (the
     first address written once); a probe answered by another device (not used); the address claimed later by
     another device's gratuitous ARP (given up, then the Mac's own taken); the wired port unchanged.
   - *Tested in the solo-board testbed* (QEMU, the simulated WiFi with `mac.wifisim=` joined at boot, System 7.1 with
     Riptide set to DHCP on the WiFi card, a 32 MB FAT16 card image as `CARD=`). `tools/pinet.py` has a new
     `PINET_ARPASK=1`: the peer behaves as the MacBook, asking for the Mac's address by broadcast ARP every five seconds,
     logging each answer, pinging the address once it has one, and (with `PINET_KERNEL=18069 PINET_KERNEL_TO=8068
     PINET_KERNEL_IP=192.168.69.2`) taking the kernel's MAC only from an ARP answer, so `curl` reaches the remote only
     when ARP resolution works. Four runs, one card image throughout:
     (1) and (2), Riptide on the Mac: its DHCP got 192.168.69.2, the kernel followed it (`the Mac's WiFi address is
     now 192.168.69.2`) and answered ARP beside Riptide; the heartbeat at the end of (2) said `ARP requests 14, for the
     Mac's address 7: answered by the kernel 7, by the Mac 7 | pings 34: the Mac answered 34, the kernel 0`, and the
     peer counted 34 echo replies in 3 to 26 ms, none a duplicate; the remote answered `/state` 16 times and
     `/screen.png` through the MAC address ARP had given. Run (1) found that a card with no `macip.txt` yet was taken
     for no card at all (the card's "no file" and "no card" were one state), so nothing was written; with that fixed
     (`psmac_card_writable`, and the native case for it), run (2) wrote it: `[CARD] macip.txt: 192.168.69.2 saved`, and
     the file on the image reads the comment line and `192.168.69.2`. (3) Riptide moved to the System Folder's top
     level, where System 7 still loads it: at the start `the card remembers the Mac's last WiFi address`, two probes,
     `the Mac's WiFi address is now 192.168.69.2 (the card's, the Mac not heard from yet)`, the first ARP requests and
     five pings answered by the kernel (501 to 509 ms); once Riptide had its lease its own replies came back in 3 to 22
     ms and the kernel answered no more (`the Mac answered 26, the kernel 5`). (4) Riptide out of the System Folder, no
     TCP/IP on the Mac at all: the same start, ARP answered by the kernel alone (`by the Mac 0`), 29 pings answered by
     the kernel at 501 to 509 ms, and the remote's `/state` answered 20 times from 25 seconds after the Pi's start,
     before the Finder was up, and `/screen.png` at the end.
   - *What to look for on the real SE*: the heartbeat's `[REMOTE]` line while the MacBook runs `ping` to the Mac's
     address with its ARP entry deleted (`sudo arp -d IP`). `for the Mac's address 0` while the MacBook asks: the
     requests never reach the Pi (the mesh or the access point drops or does not forward them, e.g. an AP of the mesh
     other than the Mac's); a count that grows, `answered by the kernel` growing with it, yet "(incomplete)" on the
     MacBook: the answers are lost on the way back; `by the Mac 0` with Riptide running: Riptide does not answer.
     Then the same under A/UX's Mac OS: `the card remembers the Mac's last WiFi address` at the start, then `the Mac's
     WiFi address is now A (the card's, the Mac not heard from yet)`, and the remote at `http://A:8068/`.

150. **A/UX Startup and Aurora68 Machine: the real machine type for the programs that need it (25 November 2026).**
   On the owner's System 7.1, A/UX Startup (creator `SASH`) said "No SCSI disk port" (IN-8) and stopped until Aurora68
   Machine was taken out of the Extensions folder (docs/23 section 14, on the `mmu-experimental` branch): its machine
   check asks Gestalt `'mach'` and refuses types 1 to 5, 10, 17 and 19, the compact Macs among them, and the extension
   answers 5, the SE. A/UX drives the hardware itself, so the program is right to want the truth. Aurora68 Machine
   (`mac/pimach.s`) now keeps the ROM's own `'mach'` function (`_ReplaceGestalt` returns it) and passes the call to it,
   with the caller's arguments untouched, when the current application is one that must know the real machine; its
   SysEnvirons tail patch leaves the ROM's `envMacIIci` (9) for the same programs. Which program is asking: Gestalt has
   no caller argument, but a selector function runs in the caller's context, so it is the current application, tested
   two ways, both memory reads only (Gestalt may be called from anywhere, and a selector function must not move
   memory or call traps that are not safe at interrupt time):
   - its name in CurApName ($910), which the Segment Loader sets at the launch and the Process Manager (MultiFinder under
     System 6) swaps with the rest of an application's low memory: a prefix of one of the names in `real_names`
     ("A/UX Startup", so its later versions match too);
   - its creator, for a copy that was renamed: an application's file holds its signature resource (type = creator,
     ID 0, the Finder's bundle convention; A/UX Startup has `SASH` resources). The resource map of the current
     application's file (CurApRefNum, $900) is found in the chain from TopMapHndl ($A50) (at most 32 maps, the master
     pointer's flags masked in 24-bit mode, a purged map skipped) and its type list searched for the creators in
     `real_creators` (`SASH`). Asking the Process Manager for the process's signature would be exact, but it is a trap,
     not for interrupt time, and not there under System 6.
   Both tests run only on a Gestalt `'mach'` or SysEnvirons call, which a program makes a few times at most, and cost a
   few dozen instructions. Another program that needs the real type is one line in either list.
   - *Test program* (`mac/machtest.s`, `make -C mac machtest`, not part of `all`): logs `Mach Test (NAME): Gestalt mach N,
     SysEnvirons machineType M` through the INFO service and quits, built as "A/UX Startup" (creator `SASH`), "Renamed
     Startup" (creator `SASH` with its signature resource: `mkapp.py --owner`, new) and "Mach Test" (creator `PIMT`).
   - *Tested in the solo-board testbed* (System 7.1, the three in Startup Items, the new Aurora68 Machine in Extensions):
     `[MAC] Mach Test (A/UX Startup): Gestalt mach 11, SysEnvirons machineType 9`, `[MAC] Mach Test (Renamed Startup):
     Gestalt mach 11, SysEnvirons machineType 9`, `[MAC] Mach Test (Mach Test): Gestalt mach 5, SysEnvirons machineType
     3`; the extension's own start-up line still `A68 Machine: Gestalt mach now 5`; the same in all four runs of item 149.
     About This Macintosh (opened by `mac.inputabout=`, photographed through the remote over the shared WiFi) says
     Macintosh SE, System Software 7.1.
   - *On the real SE*: A/UX Startup started from System 7.1 should now pass the machine check and go on to its next one
     (under System 7.1 that is "Standalone program space is too small", IN-2, docs/23: started from A/UX's own small
     Mac OS it is not met). About This Macintosh still says Macintosh SE.
151. **USB and Bluetooth keyboards and mice as ADB devices on the SE's own bus, for A/UX (27 November 2026).** A/UX
   3.1.1 reaches its Finder on the owner's SE (docs/23 section 22) and nothing can be typed or pointed at with the Pi's
   keyboards and mice: they reach the Mac through `.PiInput`, a Mac OS driver (docs/09), and A/UX's kernel reads
   keyboard and mouse from ADB with its own driver. On the SE board ADB is the SE's own: the IIci ROM's ADB Manager
   and A/UX drive the SE's transceiver through the SE's VIA, which this board layer passes through (docs/12). So the
   kernel now puts two devices of its own on that bus, a keyboard and a mouse fed from what would have gone into
   `.PiInput`'s ring, beside the SE's real ones and with no driver on the guest's side (`emu68/src/psmac/psmac_adb.c`,
   new; hooks in the VIA path, the interrupt level, the service loop and the RESET of `psmac_board_se.c`, and in
   `ring_put` and `psmac_card_handoff` of `alice_psmac.c`).
   - *The transceiver's protocol, read from the IIci ROM* ($4080A5AA to $4080A74E, the ADB Manager's VIA half; the
     shift register interrupt's handler at $4080A700 tests port B bit 3 and resumes a coroutine). Port B bits 4-5 are
     the state: 0 a command, 1 and 2 the data bytes ("even" and "odd"), 3 idle; bit 3 is the transceiver's line, low
     when asserted; every byte in either direction ends with a shift register interrupt, which the transceiver clocks.
     A command: ACR to shift out, the byte into the shift register, state 0, the interrupt. If the line is low at that
     interrupt the transceiver had a byte of its own and did not send the command; the ROM reads the transceiver's
     data instead ($4080A614). A Talk's data: state 1, interrupt (line low: nobody answered), the byte read, state 2,
     interrupt (line low: some other device asks for service), the byte read, state 1, interrupt, and so on until the
     line is low (the end; at least three interrupts, also when nobody answered). A Listen's bytes go out the same
     way, each written before the state changes. The ROM never returns to idle after data: the next command follows
     from state 1 or 2. Its polling is one command, Talk register 0 of the poll address, and then state 3 at once
     ($4080A5F6): in the idle state the transceiver repeats that Talk by itself (the autopoll) and, when the device
     answers or another asks for service, clocks one byte in; the ROM throws that byte away, goes to state 1 and
     reads as above; after a service request it moves the poll address to the next device in its table and sends the
     next Talk. Address resolution at start ($4080A8F8): SendReset, Talk register 3 to all sixteen addresses, then
     fifty rounds in which every device found is moved to the highest free address (Listen register 3 with handler
     $FE, "move if you saw no collision") and back, with a Talk register 3 at the old address in between to find a
     second device there.
   - *What stands for the SE's transceiver in the testbed.* MAME's own SE runs the transceiver's PIC from its ROM
     (`adbmodem.cpp`); the bridged SE (`macse_ps`, reference/mame-psmac.patch) has no such ROM in its set and uses
     MAME's model of the transceiver instead (`macadb.cpp` with `set_mcu_mode(false)`, the IIci machine's), with a
     keyboard at 2 and a mouse at 3 inside it. That model answers every state change with eight clocks and the line
     low when it has nothing, signals a service request with a single clock a frame, and drops a report it had ready
     when a command arrives first. So the testbed shows the logic of what follows and nothing of a real
     transceiver's timing.
   - *The multiplexer.* Every command the 68k sends goes to the real bus. What is added:
     1. A Talk to an address where a virtual device is, is watched: at the first data byte the real chip's flag and
        line say whether a real device answered (the 68k's own reads of the IFR and of port B are used; if it reads
        the shift register first, one read of port B is made for it). A real answer passes through untouched, and
        for register 3 the virtual device at that address has "collided", as a real device that lost the bus would
        have: it ignores the next Listen register 3 with handler $FE, the real device moves away, and the next Talk
        register 3 finds the virtual one alone.
     2. Nobody answered: the virtual device does, if it has something to say. The real transceiver goes on clocking
        its bytes as for an empty address, since the ROM takes three interrupts for a Talk nobody answers, so every
        interrupt of that transaction is the real chip's; only what the 68k reads is changed: the two bytes from the
        shift register and the line in port B (high for the two bytes, low at the third interrupt; at the second, low
        only if the other virtual device has data. What the real transceiver's line says at the second byte is not
        passed on: MAME's model keeps it low for the whole of a time-out, which would mark every virtual answer
        with a service request, and a real device that asked for service goes on asking).
     3. The 68k idle and a virtual device with data: the kernel does what the transceiver would. Its own shift
        register flag (IFR bit 2 as the 68k reads it, level 1 in `psmac_se_ipl`) is raised; when the 68k leaves the
        idle state for state 1, it gets the device's two bytes if its last command was that device's Talk register 0
        (the autopoll's answer), else a time-out with a service request, after which the host asks around until it
        reaches the device. These interrupts are the kernel's own, 300 us after each state change, and for the whole
        event the real transceiver is left where it is, idle: the state lines the wire sees stay at 3, the shift
        register is answered here, the ROM's flag-clearing writes do not reach the real flag, and the real chip's
        shift register interrupt is off (IER written $04, the 68k reads back its own value). A byte the real
        transceiver clocks in meanwhile sets the real flag and waits. The event ends with the 68k's next command
        (the byte it wrote into the shift register meanwhile is written to the real one first, then IER $84, then the
        state lines) or its return to idle; a real byte that waited is then met as the ROM meets it when a command
        and the transceiver's byte cross (the line low at the command's interrupt), or interrupts at once.
        Before raising its flag the service core turns the real interrupt off and reads the real IFR: a real byte
        already there goes first. An event is announced only after the 68k has been idle for 2 ms (the real
        transceiver's own Talk on the bus is over), never while the floppy is in use, not before the host has
        talked to the device's address, and not for a device the host asks by itself (a Talk register 0 with its
        data states within the last half second: A/UX, below, which is answered under 2 and never needs an event).
        An event the 68k does not look at within half a second (interrupts off, a host with no handler for it) is
        taken back and tried again two seconds later.
     4. A host that sorts out no collisions (A/UX 3.1.1, docs/23 section 23: it talks to addresses 2 and 3 and to no
        other, and moves nothing) leaves a virtual device at the address of a real one for good. That works: the
        real device's answer goes first, the virtual one answers the Talks the real one leaves unanswered, and the
        host sees one keyboard at 2 and one mouse at 3 that are each two. A device counts as the host's from the
        first Talk to its address, whoever answered it.
     Why two ways of answering. An earlier plan answered idle events by substitution too, letting the 68k's state
     changes reach the real transceiver; but then the real transceiver sees states 1, 2, 1 with no command and no
     autopoll answer of its own, which a host never does, and what the PIC does then nobody here knows. As built it
     never sees anything the IIci ROM alone would not show it: commands, the data states after them, and idle.
     The other way round, answering whole Talks here without the real bus, would be simpler still and was not done:
     a real device may be at any address at any time, and the real ones must win.
   - *The two devices.* The keyboard: default address 2, handler 2 (the Apple Extended Keyboard, whose KMAP the ROM
     and A/UX have; handler 3 is accepted, and then the right-hand Shift, Option and Control have their own codes),
     register 0 two key transitions (or one and $FF), register 2 the modifier bits and the LEDs the host set. USB HID
     usages become ADB key codes with `.PiInput`'s table (ADB's own codes for the arrows, $3B-$3E, and Control, $36;
     the power key left out); the modifier byte of each report becomes transitions of the modifier keys; Caps Lock,
     which a USB keyboard presses and releases each time, is the locking key an ADB keyboard has: down at one press,
     up at the next; the Pi side's key repeat (made for `.PiInput`) is dropped, an ADB host repeats keys itself. The mouse:
     default address 3, handler 1 (100 counts an inch; 2 is accepted, 4, the extended protocol, refused), register 0
     the button and seven bits each of dy and dx, larger movements over as many reports as they need. The right
     button is a Command-click (`mac.rightbutton=ctrl`: Control, `none`: plain) and the middle one an Option-click as
     in `.PiInput` (item 139): the modifier key goes down on the virtual keyboard, the button follows when the host has read
     the key, and the key comes up after the button. Both answer register 3 with a random address nibble, obey
     Listen register 3 (handler $00: address and the service request enable; $FE; a handler they have), SendReset and
     Flush. `mac.adbspeed=N` scales the mouse's counts (percent, 50 by default): the host adds its own acceleration to an ADB
     mouse's counts, which `.PiInput`'s pointer never had. The remote control's keys are typed; its pointer (absolute
     points) has no way through an ADB mouse and is dropped with one line in the log.
   - *When they exist: `mac.adb=auto|virtual|off`.* `auto`, the default: from A/UX's switch of tables (the hand-over
     of docs/23 section 16, which also takes the ring from `.PiInput`) to the 68k's next RESET. Until then nothing of
     this file runs: the VIA path tests one flag, and Mac OS with `.PiInput` is as it was. `virtual`: from the start,
     under any system, and the ring's events go to the devices and not to `.PiInput` (a test, and for a system
     without the card's drivers). `off`: never. The SE board only; the Plus's and the solo board's transceivers are
     models of their own.
   - *Not shared with the Plus board.* `psmac_board_plus.c` has a keyboard and a mouse behind a transceiver model
     too (item 96), and the first thought was one device file for both. They are kept apart: the Plus's are fed
     from the M0110's bytes and the quadrature lines with their own quirks (the keypad's shifted arrows), have no
     collisions, no handler 3 and no second button, and the Plus has no testbed run in this round to show that a
     shared file breaks nothing. The device code here is that file's, grown; folding the Plus onto it is a later tidy-up.
   - *The log.* `[PSMAC:ADB]` lines: one when the devices appear and one when they go; one when the host first talks
     to each ("the host talks to the virtual keyboard at address 2, handler 2", with "an address a real device
     answers at too: they share it" where that is so); in the heartbeat, with the SE board's
     lines, where they are now, keys and mouse reports delivered, events dropped (and dropped before the host found
     the devices), service requests, autopolls, the host's own Talks answered, Talks real devices answered and
     collisions, events of the real devices' own, and what only a real SE can say: events lost to a new command,
     events never taken, events put off because the real transceiver had a byte, commands the transceiver
     pre-empted, real service requests seen beside a virtual answer, and the longest time the 68k took to take an
     event and to finish one. `mac.adbtrace=N` logs the first N steps (each command, each watched Talk and who answered,
     each Listen to a virtual device, each event taken, each event of the real transceiver's).
   - *The scripts.* `mac.inputadb=SECONDS` (testbed) plays the Pi's side: the mouse into the corner and, one count
     every 120 ms, onto the Apple menu, a click, the button held with the menu open, down to the first item and let
     go, then Command-W, a T, and a right-button click. `mac.inputadb=N,menus` starts it N seconds after this: the host
     has talked to both devices, the SE's screen has been without menu titles for 50 s and then with them for 30 s
     (A/UX's Finder, however slow the testbed's host is that day: this night it ran at 0.6 of its usual speed). `mame/se_input.lua` (`MAME_SCRIPT=`,
     `SE_INPUT_START=frame`, `SE_INPUT_WAIT=N` for the Nth appearance of menu titles) plays the SE's own side with
     MAME's ADB mouse and keyboard (ports `:macadb:MOUSE0` the button, `MOUSE1` and `MOUSE2` the counters,
     `KEY0`-`KEY5`): onto File, the button held, an M typed.
   - *On the host* (`tools/adb_test.sh`, in `make -C mac check`; `tools/adb_test.c`): `psmac_adb.c` between a model of
     the SE's VIA and transceiver with a real keyboard and mouse behind it and a model of the ROM's ADB Manager as
     read above (commands, the data states, the poll and idle, resolution, the transceiver's byte in place of a
     command), each scene with a transceiver that keeps its line low after a time-out (MAME's) and with one that
     lowers it for a service request only. 86 checks: four devices at four addresses after resolution; Shift-A as
     Shift down, A down, A up, Shift up; 200 counts over several reports; the right button as Command down, button
     down, button up, Command up; Caps Lock; a real and a virtual mouse moving at once, every report of both
     arriving once; a real report clocked in in the middle of a virtual event, sixty times, delivered afterwards
     every time; an event a deaf host never takes, taken back with the real interrupt enable restored and offered
     again; a driver that reads the shift register before the line; `mac.adbspeed=50`; RESET in the middle; and a
     host that asks addresses 2 and 3 in turn and sorts out nothing, as A/UX does, with real devices at 2 and 3 and
     without: the virtual keyboard's keys and the virtual mouse's counts in its own Talks, the real devices' reports
     each once, no event raised in between. In every scene the transceiver model counts the data states entered
     from idle with no event of its own: none.
   - *System 7.1 on the MAME SE, `mac.adb=virtual`* (runs 70 to 72; `mac.adbtrace=1500 mac.inputadb=560`). The ROM's
     resolution, from the trace: `talk 2f (address 2 register 3): a real device answers, the virtual one there has
     collided`, the same at 3, `listen to 2 register 3: 0f fe`, then `talk 2f ... nobody on the real bus; the virtual
     device answers 62 02` (the keyboard, alone at 2 now), the mouse likewise at 3,
     then the fifty rounds to address 13 and back. So the virtual devices end at 2 and 3 and MAME's at 15 and 14,
     four entries in the ROM's table, and the System's keyboard and mouse drivers serve all four. The script: the
     pointer walks to the menu bar; the click quits the test image's startup program ("Click or press a key to
     quit"); the Apple menu opens under the held button and the drag to its first item opens About This Macintosh
     (`docs/img/adb-virtual-about-se71.png`: Macintosh SE, System Software 7.1); Command-W closes it; T selects the
     Trash. The counters at the end: 8 keys and 130 mouse reports delivered, none dropped, 6 service requests, 137
     autopolls, no event lost or left; MAME's own mouse, moved by the Lua script, sent 97 events through the same
     path and moved the pointer. Two things the runs taught. The host scales an ADB mouse's counts: in run 71
     sixteen counts sent while the Mac was busy starting a program arrived in one tick and moved the pointer 96
     pixels, so the script now sends a count every 120 ms. And MAME's mouse ports are 8-bit counters its
     transceiver model reads only when the host polls that mouse: three counts a frame for 250 frames wrapped the
     counter between polls and the pointer went astray, and a key held for eight frames was gone before the
     model's service request (one clock a frame, eight to an interrupt) had been seen; `se_input.lua` now moves one
     count a frame and holds a key for a second.
   - *A/UX, and the real SE*: docs/23 section 23. A/UX's side talks to addresses 2 and 3 only and sorts out no
     collisions (item 4 of the multiplexer above came from that trace); on the owner's SE, with the kernel of
     commit `be999f5`, a Bluetooth keyboard and mouse work under A/UX. The mouse was "a bit fast": the default is
     now half its counts (`mac.adbspeed=50`).
   - *No regression* (the final kernel, default options; the testbed's host ran at about 0.6 of its usual speed
     this night, 19,500 bus cycles in five seconds of the ROM's chime against 33,000, so times are compared with
     this night's). System 7.1 on the MAME SE (run 74): `.PiInput` opened at 317 s, the Finder at 404 s (418 to 428
     s in this night's runs with `mac.adb=virtual`; 268 s on the faster host), not one `[PSMAC:ADB]` line, the
     input ring attached. System 7.1 on the solo board: the Finder at 37.0 s, with `mac.mmu=full` at 43.0 s (23.8
     and 27.0 s on the faster host: the same ratio), `.PiInput` attached. mmutest on the solo board with
     `mac.mmu=full`: 157 passed, 0 failed, 127 bus errors taken. `make -C mac check` with `tools/adb_test.sh` and
     `tools/diag_test.sh` (7,437 checks, `mac.adb`, `mac.adbspeed` and `mac.adbtrace` in the options table).
   - *Not verified.* The real transceiver's part beyond that one session: what its line does at each byte, a real
     device's byte arriving in the middle of a virtual event (the host test's model of it is the ROM's reading, not
     the chip's), two real and two virtual devices under the ROM's resolution on real hardware (`mac.adb=virtual`
     under Mac OS), a USB keyboard and mouse through this path, and A/UX's Finder driven end to end in the emulator.
     The counters line names what only the real SE can produce: commands the transceiver pre-empted, events lost to
     a new command or never taken, events put off for the real transceiver.

152. **MacMAME's quit: a sound device that stopped asking (29 November 2026).** The owner's SE (System 7.1, the
     sound card as the output device) hung when MacMAME 0.28 quit: the pointer moved, nothing else. The log had the
     68k at full speed at one PC, `link a6,#0; move.b #1,stop; tst.b running; bne` at the end of a routine whose
     MacsBug name ends "...ackStart", and the card's frame counter frozen. MacMAME's resource fork (CODE 1, names
     kept) says what it is: AsgardESS_DoubleBackStop sets a stop flag and waits for AsgardESS's doubleBackProc to
     answer it (the proc marks the buffer the last, `dbFlags |= dbLastBuffer`, and clears the running flag); the
     double buffer is started by AsgardESS_DoubleBackStart (SndNewChannel, then SndPlayDoubleBuffer) from
     osd_init_sound when a game is chosen. Sound Manager 3.0 refills a double buffer, and calls its
     doubleBackProc, only while the output device asks the mixer for samples (SoundComponentGetSourceData).
     Aurora68 Sound (`mac/pisound.s`) stopped its Time Manager task at the first empty answer and waited for
     StartSource or PlaySourceBuffer to start it again; a double buffer sends neither while it plays, so one empty
     answer while MacMAME's buffer was playing stopped its doubleBackProc for good, and the quit waited for ever.
   - *In the testbed* (solo board, MacMAME on a scratch image, empty folders in its Roms folder so that the game
     list has entries; Play gives "Unable to open ROM", which still starts and stops the sound): MacMAME played
     and quit cleanly, since QEMU's timing gave no empty answer. `mac.sndgap=N` (new, testbed) makes the component
     take one empty answer at the Nth heartbeat with the card playing: with it the old component stopped (the
     card's frames frozen, the Mac's state idle) and MacMAME's quit hung at exactly the owner's PC pattern
     (`13fc 0001 ... 4a39 ... 66f0`, SR $2010).
   - *The fix* (`mac/pisound.s`): the component counts the mixer's sources (AddSource less RemoveSource); an empty
     answer with a source still there sets the card's state to idle (so the Pi counts no underruns) but keeps the
     task asking every 10 ms; with no source left it stops as before, and Close clears the count. With
     `mac.sndgap=2` the card's frames went on after the gap and MacMAME quit to the Finder.
   - *What the log shows now* (`psmac_audio.c`): the audio line adds the component's own counters, "(Mac: playing,
     3 opens, 1 starts, 4383 feeds)", and a "sound component:" line lists its last 12 calls by selector (`101`
     AddSource, `105` StartSource, `106` StopSource, `108` PlaySourceBuffer, `fff`/`ffe` Open and Close, a `!`
     after one that failed) with the last GetInfo and SetInfo selectors (psmb.h, struct psmb_sound: `calls`,
     `ring`, `get_sel`, `set_sel`, and the Pi's `gap`).
   - *On the SE, the first fix did not do it* (the same hang, `mame2.log`). The new log lines showed why: "(Mac: idle,
     6 opens, 2 starts, 14 feeds)" and the calls "ffe fff 103 ffe fff 1 101 108 fff 103 ffe 101!": a channel opened
     the device and played (Open, InitOutputDevice, AddSource, PlaySourceBuffer), then a second instance was opened
     for a moment (Open, GetInfo 'hvol', Close: the volume asked while the first plays), and the AddSource after it
     failed. Aurora68 Sound keeps one device for every instance (one card, one mixer, one task), and its Close took
     that device down whichever instance closed: the task removed, the source count cleared, the mixer closed. The
     live channel lost its device, the next AddSource found no mixer (badComponentSelector), MacMAME's double
     buffer was never asked for again, and the quit waited as before.
   - *Second fix*: instances are counted (Open adds one, Close takes one) and only the last Close takes the device
     down; InitOutputDevice on an instance opened while the device is up keeps the mixer it has instead of opening
     another over it. Shown in the testbed with a test program, Aurora68 Sound Probe (`mac/sndprobe`, `make
     sndprobe`, not in the release): a channel plays, GetDefaultOutputVolume, a second instance opened and closed
     (OpenDefaultComponent 'sdev' 'pist', CloseComponent), a second channel made and played, both disposed, each
     result in the Pi's log as "[MAC] Sound Probe: ...". With the first fix's component the Mac stopped inside the
     second instance's Close (the device torn down under the playing channel); with the second it went through to
     the end, every result 0.
   - Not yet seen on the SE itself; why the mixer answered empty in the first place no longer matters to the quit.

153. **The floppy's writes on the PiStorm: the IIci ROM's write loop, the wire's latency, and what the heartbeat now
   says while the IWM writes (29 November 2026).** A note from the PiStorm community, passed on by the owner, put the
   budget plainly: an 800K drive's bit cell is 2 us, a GCR byte 16 us, the IWM holds one byte besides its shift
   register, and its write loop (the SE ROM's at $4369C0) polls bit 7 of the handshake register and writes the next
   byte when it is set, never looking at bit 6, which is the chip's own report of an underrun. So the work of one
   byte on the PiStorm, polls included, must stay under about 15 us, or a sector is written wrong and nothing on the
   Mac notices; an overrun (a byte written while the buffer is full) can only come from a skipped poll or a status
   that the forwarding made stale.
   - *The IIci ROM's write loop,* which is what runs here, is the same loop: $40870274 to $40870346, sync byte $AA
     to $400(a0), a0 the IWM's base plus $1A00 (Q6 high: with Q7 high, the data register in write mode), polls of
     (a3), a3 the base plus $1800 (Q6 low: with Q7 high, the handshake register), `bpl` on bit 7, eight data
     writes to a turn. Among them one SCC write and one SCC read (a6 and a5, SCCWr and SCCRd plus 2: the driver
     looks after the serial port while it writes), and now and then a read of the IWM's base; the interrupt mask is
     at 7 for the sector. Between sectors a delay of 17 read-modify-writes of VIA1's $1E00 ($4086FDDC). So a byte
     costs at least two bus cycles (one poll, one write) and a turn of eight 18; the closest two data writes come
     with three cycles between them (an SCC write and a poll).
   - *The wire's latency.* Each of those is an access the JIT's core 0 cannot make itself: a data abort, the
     board layer (`iwm_access`), the request handed to the service core's slot, the cycle on the GPIO (about one
     microsecond on a PiStorm), the reply; core 0 waits for every one, writes included, so a write can never
     overtake the poll before it and no handshake can be stale. The long steps the heartbeat's "service loop" line
     lists (network up to a millisecond, the card's writeback, the display, USB) are core 3's, not the wire's: they
     delay no bus cycle. What the wire's service core does besides the Mac's requests: the interrupt poll (one
     cycle every 50 us), the SE speaker's halves (185 byte writes, with the Mac's request served between any two),
     the screen's rows and ADB (both put off while the floppy is in use, item 146), the serial log (16 characters
     a turn), and the heartbeat, which waited while the floppy was in use, but by one period at most: in a copy
     longer than ten seconds it ran in the middle of the IWM's work and held the wire for its whole report. That was
     the one hazard of more than a microsecond or two. The read guard (`mac.iwmgap`, item 146) holds an access only
     after a read of the data register (Q6 and Q7 low) that returned a byte: the write loop's polls read the
     handshake register (Q7 high) and are never held.
   - *The change.* The heartbeat now never starts while the IWM is writing (a data write in write mode within the
     last 2 ms; a write lasts a sector, or a track when formatting, so it is put off by milliseconds), and the
     interrupt poll is skipped then (every request of the Mac's brings the level back anyway, and the mask is at 7).
     Core 0 counts the write mode (`psmac_board_se.c`, `iwm_w_*`; Q7, Q6 and the motor line as the accesses set
     them): bytes; runs of writes (a gap over 500 us starts a new one: a sector, or a track's worth); polls of the
     handshake register, those that found the buffer full, and those that showed the underrun bit (bit 6 clear) in a
     run; bytes written after waiting for the chip (the driver was ahead: slack); data writes with no poll since the
     last one, and after a poll that said full (both should stay 0: the forwarding's own proof); the work of each
     byte (the time since the last data write less the time spent polling a full buffer) in steps (under 8 us,
     8-12, 12-14.8, 14.8-20, 20-32, over 32), the longest, its gap, and the longest wait for the service core
     inside it with what that core was doing. The heartbeat prints them as `[PSMAC:IWM]   writing: ...` after the
     IWM's line when bytes were written. The stalls line (item 146) counts a request in the middle of a sector being
     written as it does one in a sector being read.
   - *Tested.* The counters on the host (`tools/iwm_write_test.sh`, run by `make -C mac check`: the block cut from
     the kernel's source and driven by a model of the chip, a byte out every 16 us, one held, the underrun bit
     cleared when the shifter finishes with the buffer empty; 15 checks): a driver with 4 us of work a byte waits
     for the chip before nearly every byte, no late byte, no underrun, no run marked bad; a hold-up of 40 us every
     100 bytes gives late bytes, the underrun bit in the polls after them, one bad run, and the hold-up as the
     longest work; an unpolled write and a write after a poll that said full are each counted; the wait behind the
     service core inside the longest byte is reported with its errand. The MAME SE (`macse_ps`, System 7.1 from the
     card's image, Aurora68 IO Test in Startup Items, an 800K HFS floppy named Floppy in MAME's drive,
     `mame/floppy.lua` with a time divisor of 128): the Finder at 217 s; the floppy read as in item 93's runs, its
     bytes partly lost to QEMU's scheduling (54 of the driver's reads failed, -72, the last error), so the disk did
     not mount and the IO Test never wrote: MAME's tap counted 0 bytes written. The write path is therefore shown on
     the host only. `make -C mac check` passes (adb_test 86, etalk_test 44,539, the new 15).
   - *Only the SE can show:* whether the work of a byte stays under 15 us on the GPIO (the testbed's bridged cycle
     is 30 to 1,100 us, so its figures say nothing about the Pi's), whether the chip ever reports an underrun, and
     whether a file written to a floppy reads back whole. The owner's test: Initialize a floppy, copy a few hundred
     KB to it, eject, copy it back, compare, and send the `[PSMAC:IWM]   writing:` lines.

154. **The SE's internal floppy on the other connector: the drive is asked which one (30 November 2026).** The
   owner put a physical 800K drive on the SE's lower internal floppy connector and a disk in it: the drive's hub
   turned as the disk went in and the Mac never saw it. The log (`fi.log`) showed only the Sony driver's look for a
   disk, 20 IWM accesses every five seconds with the motor off, 153 at boot, no failed read and DskErr -1 throughout.
   A tester's SE: its internal connector (J8, "the main floppy port") dead under Aurora68 while an external Floppy
   Emu worked.
   - *Why.* The SE has two internal floppy connectors and VIA1 port A bit 4 (vDriveSel) chooses between them while
     the IWM enables its internal drive (ENABLE1); the external connector is the IWM's ENABLE2. The IIci ROM knows of
     one internal drive and never drives the bit, so the board layer drives it (item 93), and drove it at 0, the
     level at which MAME's `macse` connects its internal drive (`devsel_se_w`: `m_drive_select` 0 and devsel 1 is
     `m_floppy[0]`; at 1 MAME connects nothing, so it does not model the second connector at all). On the owner's SE
     0 talks to the empty connector: so there **0 is the upper connector and 1 the lower**, where a single-floppy SE
     has its drive. The owner then moved the drive's cable to the upper connector, and the same kernel (bit 4 at 0)
     reached it at once (`fi2.log`: the motor on, 140,179 IWM accesses in five seconds, 53,106 nibbles), which
     settles the polarity: **vDriveSel 0 = upper internal connector, 1 = lower**. (That run's reads then failed: 36
     retries and DskErr -67, noNybErr, no disk on the desktop. A separate question, open: the disk (800K or 1.4 MB),
     the SE's model (an SE FDHD has a SWIM, not an IWM) and the read path's timing are to be looked at.) Which logic-board reference (J8, J9) is which connector was not found in the sources at hand; the
     tester's "J8, the main floppy port" fits the lower one.
   - *What the board layer does now* (`se_drive_probe`, before the 68k's first instruction, after the clock chip's
     probe): for each level of bit 4 it selects the drive's register 7 (CA2-CA0 = 111, SEL = PA5 = 0: /DRVIN, low
     when a drive is attached; an empty connector leaves the IWM's SENSE input pulled high), register 6 (110, SEL =
     0: SIDES, high for the double-sided drives every SE has inside, so that a line left floating cannot pass for a
     drive by reading low) and register 8 (CA2-CA0 = 000, SEL = 1: /CSTIN, low with a disk in place), enables the internal drive (ENABLE1 and motor-on, which enables
     the drive without starting its motor; LSTRB stays low, so no command reaches it) and reads the IWM's status
     register five times (bit 7, the sense line; the majority counts). The level whose drive answers is driven from
     then on whenever the ROM writes port A (`via_data`); with drives on both, the one with a disk, else the lower; with none,
     0 as before. One line in the log: `[PSMAC:SE] floppy: internal drive on the lower connector (vDriveSel 1), the
     only drive | level 0: no drive, level 1: a drive with a disk`. `mac.sedrive=0` or `=1` forces a level (`auto`,
     the default, asks). The ROM's own view of bit 4 is untouched: while it has the bit as an input it still reads 0
     (item 69), and the probe puts port A back to inputs before the 68k starts. The external drive is not involved
     (ENABLE2 is never selected by the probe).
   - *Checked:* the kernel builds; in MAME's SE (drive at level 0) the probe should find the drive at 0 and nothing at
     1, and the boot goes on as before (see the run below). A drive on the other connector cannot be shown in MAME,
     which has none there; the owner's SE is the test: the line should say the lower connector, and a disk put in
     should mount.

155. **The floppy that says nothing, the floppy's late bytes, and a Shut Down taken for a crash (30 November
   2026).** Three findings from the owner's and a tester's SEs, one kernel (floppy test 4).
   - *No "This disk is unreadable" dialog.* The owner's plain SE (800K drive, the IIci ROM's .Sony through the
     real IWM) was given a high-density disk formatted 1.44 MB MFM, which an 800K drive cannot read: the driver
     tried 36 times and gave DskErr -67 (noAdrMkErr), then nothing: no icon, no dialog, the disk left in; Cmd-Shift-1
     then ejected it. Reproduced in the MAME SE (`macse_ps`, System 7.1 from the CHD, a 720K PC image made with
     `mkfs.fat -C ... 720` in MAME's 800K drive, put in at 320 s by `mame/floppy.lua`, its time divisor 64): the same
     36, later 54, failed reads and -67, and with the testbed's own PiPing in front (Startup Items), no dialog. The
     same run with the Finder in front (`mac.inputadb=290` types a key, PiPing quits) shows "This disk is unreadable:
     Do you want to initialize it?" with Eject, One-Sided and Two-Sided once the driver gives up. So nothing is
     lost in the driver or the board layer: the disk-inserted event, its failed mount in the high word of the
     message, goes to the program in front, and answering it with DIBadMount (Pack2) is that program's job; one that
     ignores it leaves the disk with no word on the screen, on a real SE too. Aurora68's own programs ignored it.
     Every C program now hands its disk events to `disk_event()` (`mac/c/toolbox.h`, `DIBadMount` in
     `mac/c/traps.txt`): Aurora68 Log, Play, Display, Status, Slots, Video, Apple II and PC. With one of them in front
     the dialog now comes as it does from the Finder (built and checked statically; the testbed's disk has the old
     programs, so the run above is the Finder's dialog). The dialog's Two-Sided initializes the disk as 800K, which
     is how the owner's HD disks become disks their SE can use.
   - *The floppy's late bytes.* A tester's SE with floppy write test 2 wrote to a Floppy Emu on the external port:
     `writes since the start: 14340 bytes in 19 runs (7 with a late byte or an underrun), 3430 polls found an
     underrun, 20 unpolled, 0 after a poll that said full | the work of a byte: 14.8-20 us 21, 20-32 1, over 32 11;
     the longest 75.0 us ..., its longest wait for the service core 0.2 us`. The eleven bytes over 32 us were all in
     the first report with writes, the first sectors after start-up, and the wait behind the service core was
     nothing: the time went on core 0 itself. What core 0 does the first time the 68k reaches a block is translate
     it, tens of microseconds on the Pi; the write loop has a dozen blocks (every `tst.b (a3); bpl` poll starts one),
     so the first sectors pay for all of them inside the sector, where a byte is due every 16 us. ROM blocks are
     never re-checked by CRC after a cache flush (M68K_VerifyUnit's quick path), so once translated they stay.
     Now the kernel translates the IIci ROM's track writer ($4086E810-$4086E8F8, Initialize), the delay between
     sectors ($4086FDDC) and the sector writer ($408701B8-$408703EE) at every instruction before the 68k starts
     (`psmac_se_iwm_prewarm`, after checking the ROM's bytes there; 335 blocks, `mac.iwmprewarm=off` leaves it).
     The MAME SE starts as before with it (the Finder at 230 s) and no bad-PC report.
   - *What the counters say now.* The "underrun" polls were mostly the end of each write: the driver polls until the
     chip has run dry to know its last byte has gone, so that is now counted apart ("at a run's end, as a write
     ends"), and only a dry chip followed by more bytes of the same run is an underrun. The "unpolled" writes were
     one per run: the sync byte the driver writes before its first poll; counted apart too. A late byte is put down to
     a JIT translation or a re-check of translated code when core 0 made one inside it (`JIT_CACHE_MISS`, a counter
     in the re-check), else to neither: the next log says whether anything is left once the code is translated
     ahead. `tools/iwm_write_test.c` has the two new cases (19 checks).
   - *A Shut Down taken for a crash.* The tester's logs all said "saved after a crash record", the record being
     `System error 42 () called at PC 0001fe18 in "Finder"`, `moveq #42,d0; clr.l $0A8C; _SysError`: dsShutDownAlert,
     "You may now switch off your Macintosh" on a Mac without soft power, the end of an ordinary Shut Down. The crash
     recorder (`psmac_crash.c`) now takes system error 42 as an event: `[MAC] Shut Down: the Mac may now be switched
     off`, the disk images' writes flushed, and the log saved to the card under "saved at the Mac's Shut Down".

156. **Initialize fails with an underrun: the floppy's writes no longer wait for the wire (30 November 2026).**
   With floppy test 4 a tester's SE showed the unreadable-disk dialog, and Initialize (Two-Sided) ended in
   "Initialization failed!", DskErr -74 (wrUnderrun: the IWM ran out of bytes while writing a track). The log:
   `writing: 62646 bytes in 6 runs ... the work of a byte: under 8 us 48683, 8-12 4858, 12-14.8 3623, 14.8-20 5469,
   20-32 7, over 32 0; the longest 21.4 us`, and since the start 13993 late bytes, none with a JIT translation or a
   re-check in it: item 155's translation ahead of time had done its part, and what was left was the work itself.
   - *Where a byte's time goes.* Every access of the 68k's to the SE's chips is a data abort on core 0 (about
     1.6 us there, in and out) and a round trip to the wire through the service core (about 1.9 us more), so about
     3.5 us an access. The IIci ROM's track writer (`$4086E810-$4086E8F8`, the loop Initialize uses) does, per byte,
     a poll of the IWM's handshake register (`tst.b (a4)`) and the data write (`move.b d4,(a3)`), and every other
     byte two reads of the SCC's control registers (`tst.b (a5)`, `move.b (a6),-(sp)`: RR0 of channels A and B, no
     side effects). A byte without the SCC is two accesses, about 7 us (the "under 8" bytes); a byte with it four,
     14 us and more: the 14.8-20 us bytes are those, about one in eleven of all, and with the 68k's own code between
     them each such byte came close to its 16 us; a few of them in a row and the chip ran dry.
   - *What changed.* (1) While the IWM is in write mode (Q6, Q7 and the motor), a byte for its data register goes to
     the service core and core 0 goes back to the 68k at once (`psmac_wire_write_nowait`, `PSMAC_FLAG_NOWAIT` in
     `psmac_bus.c`): the service core frees the slot when the cycle has gone out, and core 0's next request waits for
     the slot, so the order on the bus is kept and only the waiting is gone. (2) While the IWM writes, a read of an
     SCC control register is answered from the last value read, at most a millisecond old, and a fresh read goes out
     without being waited for at most every 200 us (`psmac_wire_read_nowait`: the service core puts the byte where
     core 0 asked); after a write to the SCC the next control read is from the wire and not kept (a register pointer
     may have been set). A byte with the SCC is then a poll (3.5 us), the data (1.6) and two reads (1.6 each), about
     8.3 us; a byte without it about 5. `mac.iwmnowait=off` waits for every access as before. Core 0 driving the GPIO
     itself and a JIT fast path for the loop were the next steps on the list and were not needed for the target.
   - *What the log says now.* Below the "writing" line, the work of a written byte by kind, averaged over the bytes
     written and over the late ones: `a written byte (N): per byte IWM polls x (t us), IWM data x (t us), SCC x
     (t us), VIA x, other x; outside them t us of t (the 68k's code, the fault's way in and out) | SCC reads from
     the last value: yes`, so the next log says where any late byte's time went.
   - *In the testbed.* The write path itself cannot be reached there (items 93 and 153: QEMU's scheduling loses
     GCR bytes, no floppy mounts, and Initialize needs a click on Two-Sided that MAME's own ADB keyboard and mouse did
     not deliver: `mame/floppy.lua` with a Return pressed when the dialog stood left it standing, Eject being the
     default). What it showed: the MAME SE starts with the new kernel as before (System 7.1, the Finder, the
     unreadable-disk dialog for the 720K PC disk, an 800K HFS disk read with the same -65/-69/-72 losses as before);
     one "bridge stall" line in a 1,000 s run, as in the old kernel's runs. And a self-test built for one run only
     (not kept) put the real slot code under load from core 0 before the 68k started: 3000 rounds of a nowait write
     of the SCC's WR0, a nowait read of RR0 and a waited read of RR0 behind them, 0 mismatches between the two reads
     (so the nowait byte had landed, in order, before the next request went out), core 0 back from a nowait write in
     5.3 us against a round trip of about 200 us under QEMU. `tools/iwm_write_test.c` still passes (19). Whether a
     byte's work now stays well under 16 us on the GPIO only the SE can say: the next log's "a written byte" lines.

157. **Port A in every Sony loop, answered here; the read side measured (30 November 2026).** Floppy test 5 on the
   owner's SE: Initialize (Two-Sided) failed again, but the posting worked: `a written byte (166536): per byte IWM
   polls 4.4 (8.8 us), IWM data 0.9 (0.3 us), SCC 0.0 (0.0 us), VIA 0.9 (4.3 us), other 0.0; outside them 2.6 us of
   16.3`, and for the 9409 late bytes `IWM polls 1.0 (4.7 us), IWM data 0.9 (0.3 us), VIA 0.9 (9.1 us); outside them
   1.5 us of 15.8`; underruns in the middle of a run 4310 (14344 with test 4), the last DskErr -69 (badCksmErr, an
   address field read back wrong). Item 156 had read the track writer's per-byte reads as two SCC control reads; the
   log said there were none, and one VIA access a byte instead. The owner also wants ordinary reading and writing
   right, so every Sony loop of the IIci ROM was read for what it touches between two bytes.
   - *What the loops touch.* (a) The track writer ($4086E86C-$4086E8DC): for every byte `tst.b (a4); bpl` (the IWM's
     handshake), `move.b d4,(a3)` (its data), then `tst.b (a5); bmi.s +2; move.b (a6),-(sp)`, with a5 = VIA ($1D4) +
     $1E00 and a6 = SCCRd ($1D8) + 6 (set up at $4086E146): VIA1 register 15, port A without handshake, whose bit 7 is
     vSCCWrReq, the SCC's W/REQ (0 = a received character waits; the same pin on the SE's VIA), and the SCC's
     channel A data, read only when a character waits, so that none is lost while interrupts are masked. (b) The
     read loop ($4086FFCE-): `move.b (a2),(a2); move.b (a3),d1; dbmi d6` before every data-register read, a2 = VIA +
     $1E00 (set at $4086FFA2): a read and a write-back of port A as a pacing delay. (c) The delay routine $4086FDDC:
     `movea.l $1D4,a2; adda.w #$1E00,a2; moveq #16,d0; move.b (a2),(a2); dbf d0`, 17 reads and write-backs of port A,
     about 45-55 us on a IIci's E clock (the SE ROM's own is a `dbra` of 16, about 23 us); it is called by the sector
     reader at $40870116 between the address field and the search for the data mark, by the sector writer at
     $40870262 between the address field and the data field, and between sectors at $4087034C and $40870360.
     (d) The sector reader (set up at $4086FF84) and writer ($408701BE): a5 = SCCRd + 2, a6 = SCCWr + 2, and every
     few bytes `move.b #3,(a6)` then `tst.b (a5)`: register pointer 3 of channel A, then RR3 (interrupts pending).
     Port A sits on the SE's E-clock-synchronised VIA: through the PiStorm a read was 2.3-9 us and a write-back
     another round trip, so the delay routine came out at 17 x (read + write + two faults), 130-250 us, three to five
     times a IIci's, eating the gap between the address field and the data mark or field; and the read loop's
     every poll of the data register carried a port A read and write, up to a nibble's 16 us.
   - *What changed.* While the floppy is in use (`psmac_se_floppy_busy()`: an IWM access within 5 ms; not with
     `mac.iwmnowait=off` or `mac.sevia15=wire`, not on the Plus, not with the virtual ADB devices on):
     a read of VIA1 register 15 is answered from the last raw value the wire gave for it, through the same fix-ups as
     a real read (`via_read_fix`; register 15 has no ADB or clock-chip step); with none under 2 ms old, or after a
     write of register 1, 15 or 3 went to the wire, it goes to the wire and waits. The value is fetched again without
     being waited for (`psmac_wire_read_nowait`) at most once a millisecond, where a byte's time is to spare: after a
     handshake poll that found the IWM's buffer full while writing, after a data-register read with no nibble yet
     while reading (a fallback in the read itself after 1.5 ms). A write of register 15 whose pins would be the ones
     already driven (the bits that reach the wire, after the board layer's own: the drive select, the speaker's
     volume) is not sent; a changed one (PA5, the head select) goes out as before and drops the read copy. Register 1
     (with handshake: it clears CA1 and CA2) and every other register stay on the wire. Each local port A access lasts
     one E period at least (1.2766 us from its start, a wait on the counter when the fault was quicker), so the
     delay routine comes out near the IIci's length instead of four times it or far too short. The SCC's pointer-3
     write and RR3 read are taken as one: the write of 3 to a control register is held, the read that follows is
     answered from the last RR3 (under 5 ms old), and the pair goes to the wire again without being waited for at
     most once a millisecond; a held 3 goes out before any other write to that register, and with no recent RR3 the
     pair goes out and is waited for. Item 156's RR0 cache while writing now refreshes once a millisecond too.
   - *What is left per byte.* Writing (the track writer): the handshake poll (about 4.7 us with the fault's way in
     and out when the byte is due), the posted data write (0.3), the local port A read (1.3, its E period) and the
     68k's own code (1.5-2.6): about 8 us, against 15.8 for test 5's late bytes. Reading: a poll of the data register
     (about 3.5 us) and the port A read and write-back (1.3 each), about 6-7 us a turn of the loop, under a nibble's
     16 us. The delay routine: 34 local accesses at 1.3 us plus the loop, about 50-60 us. The service core between two
     requests while the floppy is in use: the interrupt poll is skipped while writing, the screen's rows and their
     check wait (`psmac_se_floppy_busy`), the sound's lines touch the wire only when a sound plays or the ROM changed
     them; test 5's log says `stalls over 10 us in front of an IWM access: 0 of 666488`. Core 3 (the mailbox, the
     network, the remote control's server) never takes the wire or its slot.
   - *The log.* The per-byte breakdown has a sixth kind, `answered here`. New lines: `reads since the start: N
     nibbles, the gaps between data-register reads in a sector: under 8 us, 8-12, 12-14.8, 14.8-20, over 20 (N over
     14.8 us: a nibble may have gone by) | DskErr values seen (changes of the word, looked at once a millisecond)`;
     `a nibble read (N): per byte IWM polls ..., VIA ..., answered here ...`; and `answered here while the floppy is
     in use: VIA port A reads N, its writes not sent N, SCC RR3 after a pointer 3 N, SCC control reads while writing
     N | the ROM's delay routine ($4086FDDC, ...): N times, the first x us, min-max, average (a IIci's about 45-55
     us)`, the delay measured from the first to the last of 34 port A accesses in a row with no other I/O between.
   - *"Host is down" after the failed format.* The owner's MacBook could not reach the remote control right after
     test 5's format. The log at Shut Down: `in 137, out 6 ... ARP requests 2, for the Mac's address 2: answered by
     the kernel 2 ... SYNs 0`. Every ARP request that reached the Pi was answered and no TCP connection attempt
     reached it, so the MacBook's frames did not arrive over the WiFi then; nothing of tests 5 and 6 runs outside
     core 0 and the service core.
158. **The floppy's port A copy is not fetched inside a sector (30 November 2026).** The owner's SE with item 157's
   kernel (floppy test 6), Initialize Two-Sided on a high-density disk: of the track's 10,513 bytes 10,482 took
   under 8 us of work (item 156's kernel: 9 % over 14.8 us), 22 took 8-12, 6 took 12-14.8 and two took more,
   18.2 us at most; the IWM's underrun flag then showed in 9,830 polls (the rest of the track: the chip stops
   writing at the first byte that comes late) and the driver ended with -74. The two late bytes' own figures: a
   poll of 4.8 us, the data byte's posted write 4.8 us, a VIA access of the wire in one of them: the two that met
   item 157's once-a-millisecond fetch of port A, a slow cycle of an E-clock chip queued in front of the next
   poll. So inside a sector or a track (a byte written or a nibble read in the last 100 us,
   `psmac_se_iwm_stream`) the copies (port A, RR3 after a pointer 3, RR0) are used whatever their age and
   nothing is fetched; between sectors they are fetched as before. The price: a character arriving on the SE's
   serial port while a sector is written (12 ms) or a track formatted (0.2 s) is seen only afterwards, and the
   SCC's own three-byte buffer holds what came meanwhile. Built and the host test run (19 checks); not run in the
   MAME SE. Floppy test 7.
159. **A write of port A no longer sends the next read to the wire (30 November 2026).** The owner's SE with item
   158's kernel (floppy test 7): 73,591 bytes in six runs of a format, 73,462 under 8 us of work, four runs clean,
   two ended by an underrun (-74). The three late bytes' own figures: a VIA access of the wire in each (6.0 us),
   a poll of 5.5 us, 5.5 us outside the accesses (the loop's first turns), 19.1 us in all: a run's first bytes,
   whose port A read went to the wire because the driver had just written port A (the head select, PA5, before
   each side's track), which item 157 took for "the copy is out of date". Now a pin the ROM drives is read from
   its latch (PA5 when DDRA has it as an output) and only a write of DDRA puts the copy out of date, so the
   track's first reads of port A are answered here like the rest. Built, the host test run (19 checks); not run
   in the MAME SE. Floppy test 8.
160. **Inside a sector the service core serves the floppy and nothing else (30 November 2026).** The owner's SE
   with item 159's kernel (floppy test 8): 147,182 bytes in 13 runs of a format, 146,953 under 8 us, no VIA
   access of the wire in any byte, 11 runs clean and two ended by an underrun. The two late bytes: one poll of
   the IWM of 8.4 us (2 as a rule) and the byte's posted write 3.5 us behind it (0.3 as a rule), 14.9 us in all:
   the service core not taking a request for some microseconds, twice running. Between requests a turn of its
   loop passes on up to 16 characters of the log (`con_drain`: the HDMI console and the log's ring once
   Bluetooth has the PL011), looks at the heartbeat, the 68k's PC, the crash record, the screen's rows and the
   speaker; a line logged by another core during a track (the WiFi's roam attempts, Bluetooth's interval
   requests) is several such turns in a row. Which errand it was is inferred, not measured. Now, while a byte was
   written or a nibble read in the last 100 us (`psmac_se_iwm_stream`), a turn serves a waiting request and does
   nothing else; everything waits for the gap between sectors (a sector lasts 12 ms, a format's track 0.2 s).
   The log counts those turns. Built, the host test run; not run in the MAME SE. Floppy test 9.
161. **A late byte's own timeline (30 November 2026).** The owner's SE with item 160's kernel (floppy test 9):
   168,208 bytes in 15 runs, 13 clean, the service core's part gone (its longest wait 0.1 us, 27.7 million turns
   for the floppy alone). The two late bytes (15.3 us on average): one poll of 6.0 us, and 6.4 us outside the
   accesses where a byte has 3.0: time lost on core 0, between or around its accesses, and the totals cannot say
   where. Core 0 takes no ARM interrupt (only the timer's event stream), nothing was translated or re-checked.
   Not explained. So core 0 now keeps its last 32 accesses while the floppy is in use (start, end, kind), and the
   first three late bytes keep theirs: the report prints each access as start>end in microseconds before the
   late byte's write. Floppy test 10.
162. **The late bytes' timelines: slow bus cycles in stretches; the HDMI picture waits for the floppy (30 November
   2026).** The owner's SE with item 161's kernel (floppy test 10): 231,286 bytes in 21 runs, 18 clean, three late
   bytes of 15.0 us, and their timelines. Two are alike: for the 110 us before the late byte every poll of the
   IWM took 4 to 5.7 us (2.1 on average over all writes), one 8.7, and the last one 11.8 and 11.9 us, start to
   end on core 0, with the service core's wait at 0.0 us: the bus cycle itself, or the two cores' way to each
   other, was slow for a stretch, and once very slow. The third is a run's first byte (the data write before it
   2.8 us, its poll 5.1). What makes a cycle slow is not known. What is known to load the Pi's memory in stretches
   of that length: the HDMI picture, 2560 by 1440 in millions on the owner's SE, converted on core 3 in 29 bands
   of half a millisecond, 14 to 19 ms a frame (the tester's 640 by 480 screen: 1.2 ms in 3 bands). A guess, to be
   tried: `psmac_display_poll` now converts no band while the floppy is in use (an IWM access in the last 5 ms),
   never while the IWM writes, and while it reads only for 25 ms once a second; the report counts the waits.
   Floppy test 11. The owner can also try `mac.console=hdmi` (no second screen) with any kernel.
163. **A format runs through; the first sector writes meet the translator (30 November 2026).** The owner's SE with
   item 162's kernel (floppy test 11): 1,443,081 bytes in 172 runs, the 160 tracks of an 800K disk and 12 sector
   writes; no byte late inside a track (the HDMI picture waited 145 times), the two "late" bytes of the tracks
   their first, where the figure counts from the start of a waited write and the chip saw them 9 us apart. Then
   "Initialization failed" all the same: 13 late bytes with a translation in them, 20 to 62 us, in the sector
   writes, whose timeline shows 183 us between the last read of the address field and the first access of the
   write and 27 us before the second byte; the driver's last error -71, no data mark, when it read back. Item
   155 translated the sector writer ahead ($408701B8-$408703EE) and the delay routine, not the code that reads
   the address field and calls the writer ($4086FDF2-$4086FF7E), which a session that has only read and
   formatted has never run on its write side. The range is now one, $4086FDDC-$408703EE. Whether that is all of
   it is not known (the System may run code of its own between the two), so `M68K_GetTranslationUnit` now tells
   the board layer of every block translated while the floppy is in use, and the report lists the first forty
   addresses. Built, host test run; not run in the MAME SE. Floppy test 12.
164. **Without the HDMI screen the writes have room to spare; the read loop polls faster (30 November 2026).** The
   owner's SE, item 162's kernel with `mac.console=hdmi` (no second screen, no frame converted): 435,858 bytes in
   41 runs, none late, no underrun, the longest byte's work 5.8 us of 16 (15.0 with the 2560 by 1440 screen
   and its conversion held back only while the floppy is in use). So the slow stretches of item 162 are the
   HDMI conversion's. That format ended early all the same, on the read side: the driver's errors -67 nine times
   (no address mark), -69 four times (address checksum), -82 four times (sector 0 not found after a track was
   written), 81 retries. Not explained: the written tracks themselves had no late byte. Two candidates. The
   disks are high-density ones in an 800K drive, whose write current is too weak for that coating: a real SE can
   fail to verify such a format too. And the read loop: each of its turns is a read and a write-back of port A
   and a read of the IWM, and item 157 made each port A access last an E period (1.28 us), which the delay
   routine needs and the read loop does not: 2.6 us of every turn for nothing. Now only the third and later
   register-15 accesses in a row are held to the E period (the delay routine's 34), so a turn of the read loop is
   about 3 us shorter. Floppy test 13.
165. **A format's writes are clean; its reads are not yet (30 November 2026).** The owner's SE with item 163's kernel
   (floppy test 12, the 2560 by 1440 screen on): 1,562,155 bytes in 172 runs (the 160 tracks and twelve written
   again), none late, no underrun, nothing translated in a byte, the longest byte's work 14.5 us. The format
   still failed, in the reads between: -67 five times, -69 seven, -72 twice, -71 once, 130 retries. The gaps
   between reads of the data register inside a sector: 361 of 14.8 to 20 us in 248,645 nibbles, against 50 in
   179,946 with `mac.console=hdmi` (item 164): the 25 ms a second that item 162 left the HDMI conversion while
   the floppy reads. That allowance is gone: no frame while the floppy is in use. (The first forty "blocks
   translated while the floppy was in use" of item 163 were the ROM's start-up tests, which touch the IWM: the
   list now counts only blocks translated inside a sector or a track.) Neither the SCC's RR3 pair nor the delay
   routine was seen once in this run or the one before, so the reads of a format's verify go through code that
   uses neither: which, is not yet known. Floppy test 14 (with item 164's faster read loop).
166. **The driver the SE runs is a different one: all of it translated ahead (30 November 2026).** Floppy test 14
   on the owner's SE: the 160 tracks of a format written with no late byte (1,434,477 bytes), and the format
   itself ended without error (its per-track check sets DskErr to -83 for a moment and clears it: seen 80 times,
   once a cylinder, not a failure). What failed came after: the first sector read, -71 (no data mark within 48
   nibbles of the address field), and then the first sector write, -74, with ten bytes of 20 to 62 us in its 717,
   each with a JIT translation in it, and 181 us without one bus access between the address field and the first
   byte. Both are a routine's first use. The translation ahead of items 155 and 163 covered the wrong code: the
   IIci ROM holds more than one floppy driver, and the routines analysed there ($4086FDDC-$408703EE: the delay
   routine with its seventeen port A accesses, the SCC RR3 polls) belong to one the SE never runs, which is why
   their counters stayed at 0 in every log. The SE's IWM routines are these: the address field's reader at
   $4086E18C (errors -66, -67, -69, -70), the sector reader at $4086E27C (-71, -72), the sector writer at
   $4086E4E0 (-74 from the handshake register's underrun bit after the last byte), the track writer at
   $4086E81E; their loops poll the IWM, read VIA port A (PA7, the SCC's request line) and read the SCC's data
   when it asks. The translation ahead now takes every instruction of that driver, $4086C3F8-$4086EE26 without
   its tables (eighteen ranges, 2,697 blocks, about 2.2 MB of the 64 MB cache, found by following the branches
   from the driver's entry points and the addresses the logs named), and no longer the unused one. The report
   names the latest blocks translated inside a sector as well as the first. Floppy test 15.
167. **The first complete format; the reads decoded field by field (30 November 2026).** Floppy test 15 on the
   owner's SE, two high-density disks (the only kind at hand). The first stopped at the fourth cylinder: the
   format's own check of a track just written could not read its address fields (-67 twice, -69 three times,
   then -82), though its 94,113 bytes were written with none late and no block of the driver was translated
   late. The second formatted, verified and mounted: 160 tracks and 1,639 sector writes, 2,697,300 bytes, none
   late, the longest byte's work 7.2 us; 4,096,667 nibbles read; 144 sector reads or writes failed and were
   retried (-72 three times among the values seen), the Finder said "Re-verifying" and went on. So what is left
   is in the reads, about one sector in forty, and the log cannot say which of two things it is: a nibble the
   Mac did not fetch in time (ours) or a nibble that came back wrong (a high-density disk in an 800K drive is
   known to be marginal). The gaps between polls that the report counts do not tell either: most of the 2,601
   over 20 us are the pause between one sector's end and the next one's address field, which loses nothing.
   So the kernel now follows what the reads return (`iwm_fd_nibble`): the marks D5 AA 96 and D5 AA AD, an
   address field's five nibbles, checksum and end marks, a data field's 704 nibbles and end marks, each
   nibble's time after the one before. The report says how many fields were whole, how many had their end
   marks out of place or early (nibbles lost), how many had a value that is no 6-and-2 code or a bad checksum
   with every nibble in time (the disk), prints the latest bad address fields nibble by nibble, and keeps core
   0's accesses before the first and the latest nibbles that came over 26 us after the one before, with the
   68k block's address. Floppy test 16.
   Its first log, from a disk whose format stopped after 23 tracks (-67 three times, then -82): 90 address
   fields seen and 90 good (no end mark out of place, no value that is no code, no bad checksum, no nibble over
   26 us after the one before); of 22,486 nibbles inside fields one came over 26 us after the one before, the
   rest within 12 to 22; 250,296 bytes written, none late. So where the track answers, the Mac reads it whole,
   and the failure is a stretch of a track just written where no address mark comes back in 1,500 nibbles:
   that points at the disk (old high-density disks), not at the timing. Not yet shown: whether the retried
   reads on the one disk that formats (about one sector in forty in its verify) are the disk too; an Erase
   Disk of that disk with this kernel reads all 1,600 sectors and will say.
   That Erase Disk (the same kernel, the disk that formats): 2,606,055 bytes written in 1,794 runs, none
   late; 6,530 address fields, all good; 3,589 data fields, 3,480 whole with every nibble a code. The other 109
   (the driver counted 108 retries, -72) are the same thing each time: a burst of values that are no code
   (1,278 in all, about twelve a field) and the end marks four to seven nibbles early (after 697 to 700
   instead of 704), with no nibble over 26 us after the one before in them. A read that this kernel served
   late would lose one nibble and show as one gap of about 32 us with every value still a code; a field that
   comes back shorter, with values that are no code and every nibble in time, is the signal off the disk: the
   IWM frames a nibble from its first 1 bit, so a weak stretch of the track gives stretched and wrong
   nibbles. The fifteen nibbles over 26 us all sit at nibble 702 of such a field, in the driver's error path
   ($4086D418, $4086D444), after it has given the field up. So the reads are whole wherever the disk is, the
   retries are the disk's own bad places (which the Finder verifies again and sets aside), and of four old
   high-density disks one formats. The work of items 153 to 167 goes into main with this. Left over, not
   needed for the floppy to work: the report still prints the counters of the driver the SE never runs (the
   delay routine, the SCC's RR3 pair) and a gap count between polls that this item shows to be mostly the
   pause between sectors.
168. **A 400K disk on a Floppy Emu: format and read, no write (30 November 2026).** A tester with release 0.20: on
   real 800K disks both reading and writing worked; with a 400K image on a Floppy Emu, Initialize and reading
   worked and copying a file onto it ended in the Finder's "an error of type -3". Their log: 812,500 bytes written
   in 121 runs, none late; 1,358 address fields and 1,072 data fields read, all whole; the driver's last error
   -50 (paramErr), seven retries. Not the timing, then. -50 is not a disk's error and the floppy driver never
   returns -3. Of the five places the IWM driver sets -50, the read/write call's is at $4086CF86: the request's
   block (dCtlPosition / 512) against 800 blocks, or 1,600 when the drive's record says two-sided (+$12), so the
   driver was asked for a block it takes to be past the disk's end; the others are Control and Status calls. Which
   it was is not in the log, so the kernel now keeps the driver's state when DskErr turns to an error from -2 to
   -63 (and once at the first -65, which shows the records are read right): the drive, the request's offset and
   block, and both drive records (track, write-protect, disk in place, installed, two-sided, MFM; SonyVars at $134,
   the records at +$4A and +$8C by the driver's table at $4086D3D0). Branch `floppy-400k`.
   The owner's SE with a disk erased One-Sided showed the same (the Finder's -3, then -2), and the kernel's list
   of the driver's requests (the DCE's queue head, followed between sectors) shows what the driver refused: after
   writes of blocks 4, 2 and 3 and a read and write of block 4, a read of 512 bytes at byte 2,953,835,008
   ($B00FF200). The driver is right to answer -50. The low word is right too: a One-Sided disk is formatted MFS
   (391 allocation blocks of 1 KB from block 16: "1K in disk, 390K available"), and $F200 is allocation block 54
   plus 512; the high word, $B00F, is rubbish. So the file system asked for it, with a long whose upper half
   was never set. Not the floppy: in the testbed an MFS volume made by hand (the solo board, System 7.1, the
   image as the card's disk) took a 4 KB file through the File Manager and gave it back the same, so MFS writes
   work on this CPU. And not new: users of real Macs report the Finder's "-2" and "-3" when copying files to
   400K MFS disks under System 7.5.3 and 7.5.5, with the space taken all the same (68kmla.org, seen in search
   results only: the site refuses automated reading). A 400K disk formatted HFS (Option held while clicking
   One-Sided) is the way round; whether that works on the SE is the owner's next test. The head-select idea of
   the day (the kernel's copy of port A against the chip's) is not needed to explain any of this and was not
   tested.
   The owner's SE then settled it from the other side: a 462-byte file pushed onto the One-Sided floppy through
   the Aurora68 Agent (the File Manager, no Finder) and pulled back came back the same; 17,208 bytes written,
   none late, 377 address fields and 158 data fields whole. So the drive, the driver and MFS writes work, and
   what fails is the Finder's copy onto an MFS volume. Holding Option or Shift at One-Sided made no difference
   the owner could see, and the Finder then refused to erase that disk ("open files"), on a fresh start. In the
   testbed an untouched MFS volume erases without a word, and the Finder has one file open on it from the mount
   on (file number 1, the resource fork: its Desktop file), so the refusal belongs to that disk's state after
   the failed copies, not to MFS volumes as such. To see which file it is, the remote control's `state` now
   lists the File Manager's open files (`open_files`: the FCB buffer at $34E read from the kernel, nothing
   run on the Mac).
   The owner's `state` with the One-Sided floppy in, on a fresh start, before and after the refused erase: file
   number 1 of the floppy (the Finder's Desktop file) open twice, its resource fork once for writing and once
   read-only; the testbed's MFS volume has the first only. Who makes the second is not known (none of
   Aurora68's programs asks the Desktop Manager: the Agent stopped in its first version). And the testbed does
   not show the failed copy either: on an MFS volume served as the card's disk the Finder copied a 57-byte text
   file and a 4 KB application by drag, and the Agent wrote 100,000 bytes that came back the same. So what fails
   on the SE needs something the testbed's volume lacks: the floppy drive itself (the Finder treats a disk that
   can be ejected differently), the file both people tried ("Write Sample"), or an extension on that Mac. Next,
   on the owner's SE: the same copy with extensions off, and with another file.
   To see it rather than guess, the kernel now follows the File Manager's calls on a floppy
   (`psmac_crash.c`, `fst_record`: M68K_Exception hands over the A-line traps Open, OpenRF, Close, Read, Write,
   Create, Delete, Rename, Get/SetFileInfo, Allocate, Get/SetEOF, SetFPos, FlushVol, Mount, Unmount, Eject and
   HFSDispatch; those on a volume in drive 1 or 2, or on a file of one, are kept with their parameter block's
   fields, the program in front, and the result read from the block at the first trap after the call). The
   heartbeat prints each once as `[MAC:FS]` lines. It is off unless `mac.fstrace=on` (on main since 0.20); `mac.fstrace=all` takes every
   volume but the startup one (the testbed, which has no floppy: there it shows the Finder open the MFS
   volume's Desktop file read-only, close it, and open it again for writing).
   The first trace that recorded anything (the first build looked for a floppy's volume by the wrong field of
   the VCB: the drive number is at +72) changed the picture. On the owner's SE, as the One-Sided floppy mounts,
   the Finder opens the Desktop file's resource fork (reference 1694), writes a new, empty resource map (16
   bytes at 0, 30 at 256), closes it, and opens it again for writing: -49, "already open for writing", with
   1694 as the open path. It then opens it read-only (1788). From there everything follows: the Finder's SetEOF
   on its read-only Desktop file answers -61 at every copy (and the copy is given up after the new file's
   SetEOF, before any byte of it is written, and the file deleted), and Unmount fails for the open file, which
   is the Finder's "open files" at Erase Disk. So the Close leaves the file open, at every mount (the map is
   written again each time: it never reaches the disk's directory). The testbed does not: the same calls on a
   fresh MFS volume served as the card's disk end with the file closed and the second open granted, with 16, 64
   and 128 MiB (the owner's SE has 128, and the Finder's code there is above 16 MiB: not that). Two things said
   earlier in this item do not hold: the driver's -50 is also what its Status call 6 (the format list) answers
   a caller that gives it no room, so it need not be a refused read or write, and the "read at byte
   2,953,835,008" came from the once-a-millisecond look at the driver's queue, which can catch a block being
   filled in. What makes the Close fail on the floppy is the open question; the trace now also keeps the calls
   made to the floppy's driver itself (Read, Write, Control and Status to reference -5, with csCode and
   result) and says of each Close whether the file's control block was seen free afterwards.
   With that (floppy tests 7 and 8 on the owner's SE): inside the Finder's Close of the Desktop file the file
   system makes one read of the floppy at byte 3,019,901,952 ($B4000C00), which the driver answers with -50, and
   the Close leaves the file open. So the request at an impossible position is real after all (taken back two
   paragraphs up), and the -50 belongs to it. The registers and the block at that call: the file system's own
   parameter block ($3A4), ioBuffer $0000001C, ioPosOffset $B4000C00 (the same value on a start with another
   TimeDBRA, so not a count of a timing loop, as was guessed for a day), A1 $1C, D3 $55550004 (the directory
   block of the file's entry, 4, in its low word), return addresses in RAM ($0006E982, $0002B184). A buffer at
   $1C and a block number of $005A0006 are a cache buffer's fields read through a wrong pointer. The testbed's
   System 7.1 has other code at the matching place ($8BC behind its own driver read), so what made the call on
   the SE is not in a clean System 7.1 with Aurora68's extensions as the testbed has them, or sits elsewhere
   there. Not found yet. Next on the SE: the same mount with extensions off.
   **It is QuickTime.** With extensions off the copy and the erase work, and the trace shows the Close closing
   and no read at an impossible position. Taking extensions out by halves went wrong once (below, item 169's
   first paragraph), so the culprit was looked for in the trace instead: with extensions on, code at $0026F156
   reads the floppy's block 0 from the driver as the disk mounts, which neither the testbed nor the
   extensions-off start does, and the bad call's return address lies beside a table of some hundred pointers
   into that same code. Reading every mounted volume's boot block is QuickTime 2.x's AutoPlay. The owner then
   took QuickTime 2.5.1 out of the Extensions folder: a file copied onto the One-Sided disk. So on this
   machine the Finder cannot write to an MFS (400K, One-Sided) floppy while QuickTime 2.5.1 is loaded; reading
   it, and writing it through the File Manager from a program in the system heap (the Agent), work with it
   loaded. Whether a real Macintosh with QuickTime 2.x does the same is not shown here (users of System 7.5.3
   and 7.5.5, which carry QuickTime 2.x, report the Finder's -2 and -3 on 400K disks), nor whether turning
   QuickTime's AutoPlay off is enough. 800K and other HFS disks are not affected. The floppy drive, its driver
   and the kernel's floppy code were never at fault in this item.
169. **Two ways the Mac stopped during that search, both ours (30 November 2026).** (a) With the file "Lagoon
   EtherTalk" out of the Extensions folder the Mac hung at the Finder's start, the menu bar empty, also with
   extensions off: the 68k at one address in the system heap ($00054A54) at full speed, interrupts and the
   pointer alive, no SCC access. AppleTalk is set to that connection file; without it the start does not get
   past whatever replaces it on this machine. Not looked into further; the file was put back with hfsutils on
   the card's image. A missing connection file must not hang the Mac: open. (b) A start with the One-Sided
   floppy in the drive ended with the 68k stopped for good: `Unhandled page fault ... read from
   0xbad0bad0bad0bad0`, 68k PC $07FC2736 (the Finder). An invalid address read by the 68k is answered with
   $BAD0BAD0 (the bus's hole), but the answer was 64 bits wide whatever the size of the read, and the abort
   handler puts all of it into the register; the Finder then followed that register as a pointer, an address
   above 4 GiB that `psmac_bus_read` declines, and a declined fault stops the core. Now a read of four bytes or
   fewer is answered with 32 bits, and an address whose upper half is $BAD0BAD0 is taken by its lower half, in
   reads and writes: following such a pointer is one more read of nothing, as on the bus. Checked in the
   testbed (the solo board to the Finder, the MFS volume mounted); the case itself needs a program that follows
   a bad pointer.

170. **Stale code after a new program was copied in: the loop's closing branch outside the JIT's check (23 November).**
   Octavo (Quill's `mac-port`, `mac/qm_qdtext.c`, which since the same day draws its text with QuickDraw in the Mac's own
   fonts) once drew Times 11, which System 7.1 draws from the TrueType outline, with the wrong letters ("tex1" for
   "text") on the first launch after a new `Octavo.bin` had been copied in; a relaunch fixed it. QuickDraw's Times 11
   widths also differed between launches. Suspects: a translation of the old program's code (or of the TrueType scaler's)
   that outlived the new code's arrival, or the heap.
   - *What could be run.* This session's machine had neither the IIci ROM nor a System 7.1 image (they live on the
     owner's MacBook, `~/aurora68-work`, and no folder of it was shared with the session), so the Octavo case itself
     was not run. What could be tested without them is the mechanism. Emu68 under PSMAC checks a translated RAM block
     again (the CRC of `mt_M68kLow..mt_M68kHigh`) on its first entry after `psmac_icache_epoch` moves: when the Mac
     clears its instruction cache through CACR (item 12), after a PiDisk or USB disk read, after a SCSI read (item 53).
     `tools/jitrom/jitrom.s` is a stand-in ROM for the solo board (the kernel starts it as it starts the IIci's; the
     declaration ROM brings up the mailbox it logs through): it writes small routines at $10000, runs them, changes them as
     a loader would, clears the cache with CACR CI|CD as Mac OS does on a 68030 and runs them again.
     `tools/jitrom.sh` builds, boots and checks it.
   - *Found.* Of the five cases, the three that change only the branch closing a loop ran the old loop after the flush:
     `bne.s` made `bls.s` (5 for 6), `dbf d1` made `dbf d2` (4 for 8), a `bcs.w`'s displacement (9 for 10). The range
     the CRC covers grew only by where the translator went after each instruction (`ctx.tc_M68kCodePtr`). A backward
     branch is followed as taken (`EMU68_DEF_BRANCH_AUTO`, M68k_LINE6.c, and DBcc in M68k_LINE5.c), so "after" the loop's
     closing branch is the loop's start, and the branch's own words were never in the range. The routine replaced
     whole with a flush (case 4) was right before and after.
   - *Fixed* (`M68k_Translator.c`, PSMAC): after each instruction the range also reaches the end of the instructions
     just translated (`M68K_GetINSNLength` over `insn_consumed`). `tools/jitrom.sh`: "3 wrong" with the previous kernel,
     "passed" with this one.
   - *Case 5, by design, and a way to look for it:* code replaced with no cache flush at all still runs the old
     translation, as it would from a 68040's 4 KiB cache, but a 68030's cache holds 256 bytes, so on the IIci the new
     code nearly always runs. Whether System 7.1 has a path that loads code into memory where other code ran without
     clearing the cache (and without a disk read moving the epoch: a file's blocks served from the File Manager's cache
     just after the file was written, for instance) is what the Octavo case would show. **`mac.jitcheck=1`** checks
     every RAM block on every entry (slower: the ROM is still exempt) and logs `[PSMAC:JIT] code at ADDR changed
     without a cache flush (block LOW-HIGH, N insns); translated again [count]` (the first 64, then every 1024th): such
     code then runs as the 68030 would run it, and the log says where it was.
   - *For the Octavo case,* `make -C mac FontWidth` (`mac/fontwidth.s`, a test, not in `all`): Times 11 and, as the
     control, Times 12 (a bitmap size): the font number and RealFont, every character's CharWidth (32-126, one hex
     digit each), TextWidth of "text" and "Hamburgefonstiv", and "text Times" drawn into an offscreen bitmap with its
     checksum and its first sixteen rows as `#` and `.` in the log. The steps, with the owner's ROM and test image: boot
     System 7.1 with `mac.jitcheck=1`; launch Octavo and draw Times 11; copy a different `Octavo.bin` over it (as it was
     done); launch it again; run FontWidth after each launch; compare. A `[PSMAC:JIT]` line at the first launch after the
     copy names the code that went stale; the same with the default kernel tells whether the closing-branch fix alone
     was the whole story. Not done here: whether this hole was the cause of Octavo's letters is not known.

171. **The video decoder card's pictures and another window: the Apple II card's guard copied (25 November 2026).**
   Item 144 left one card with the pattern it cured: the video decoder card (`psmac_video.c`) read the window's visRgn
   once a picture (`vis_parts`) and drew every rectangle of it afterwards (`draw_around`), on core 1 between the sound's
   turns, while the Mac on core 0 may move another window over the film. Not reported on the owner's SE; read in the
   code. docs/16 "Drawn over another window" is the long form.
   - *The two layers, as item 144 has them.* `draw_clip` reads the rectangles with the region's fingerprint and draws them
     in bands of 16,384 pixels, the fingerprint looked at before each and at the picture's end; a changed region gives
     the picture up, and the last picture is drawn again whole with the new region at the next turn (also a paused
     film's, which `geometry()` draws when its window moves, and the pointer's old box). Every band is noted; at every
     turn what was drawn in the last 200 ms outside the region as it is now is posted as a repair request at
     `A68V_OFF_REPAIR` ($800 of the card's window, free between the block's end at $180 and the frame decoder's header
     at $1000), the program's `repair_done` at $DC as on the other cards; the block is version 4. Aurora68 Play 1.8.2
     and Aurora68 Video 1.2 carry requests out at every turn with `mac/a68pc/repair.h` as it is: they are built with the
     same C kit as Aurora68 PC and Apple II, and `place.h`'s screen numbering is this card's (slot $A the HDMI screen).
     Their Toolbox lists gained the ten region traps; `place.h`'s `pl_place_of`, unused by these two, is marked so.
   - *What this card needed beyond item 144.* The region is larger than the picture (the strip below it is in the
     window's visRgn, and the card knows only the picture's rectangle), so the guard's "inside its window" check is given
     a size of 16,384 (`VIS_ANY`); with the picture's size every region would have been refused and the watch asked
     again for ever. And a moved window keeps its region in its own coordinates, so the watch also runs as soon as
     `geometry()` reads a new place, and before a picture that finds the place changed: what was drawn at the old place
     just before a move is repaired rather than forgotten (the Apple II card's notes start again quietly then).
   - *Levers* (testbed only): `video.guard=off` (as before this day), `video.guard=repair` (the repairs alone),
     `video.racedelay=MS`.
   - *Tested* on the host only: `tools/vbuf_test.sh` gained `cover1`, `cover2`, `cover-repair`, `cover-paused` and
     `cover-old`, the region rewritten in place to an L and a pretend Finder window painted at a picture's second band.
     Before the band's look the picture is given up (nothing on the Finder's window); just after it the band lands there
     (8,160 pixels), one request for exactly that, painted by the pretend program, nothing left; with the repairs alone
     23,840 pixels drawn over and repaired; a paused film's redraw given up and drawn again at once, the L holding exactly
     the paused picture; with `video.guard=off` all 25,600 covered pixels keep the film. Every scenario plays the whole
     film. `make -C mac check` passes; the kernel builds without warnings of its own.
   - *Not verified:* QEMU (the run docs/16 describes needs the IIci ROM and a System 7.1 image, which were not at hand),
     the owner's SE, System 6. QuickTime's frame decoder path (`psmac_vframes.c`) is not changed: it draws while the
     68k waits for its request, inside the clip rectangle QuickTime gives, so the Mac changes no window meanwhile.

172b. *(numbered after item 172, the SE's 2.5 MB)* **Bluetooth keyboards at start-up: listening through the WiFi's
   quiet, and a modern pointer (30 November 2026).** The owner: Bluetooth "is taking 10-20 seconds" to connect, and
   must not interrupt the WiFi. The log of a start (two LE keyboards, both static random addresses): the firmware sent
   at 115200 baud in 2.9 s (the 921600 download had fallen back, the reason before the log's 56 KiB), then `[BT] radio:
   no scans for 10 s (the Mac's DHCP over the WiFi)`, and the keyboard connected only at `[BT] radio: the scans again`.
   Item 140's quiet (`bt_hush`) stops every scan for 10 s when the WiFi joins and again when a DHCP request goes out,
   so a keyboard switched on with the SE waited out both. The quiet existed because two thirds of the radio had gone
   to Bluetooth's scans (a broadcast DHCP offer is not retried); its cure was to take Bluetooth's share to nothing. Now
   the quiet keeps the page scan off but leaves the LE scan running at 30 ms every 640 ms (4.7 % of the radio, against
   33 % in the fast tier and 67 % before item 140): a device that wants to reconnect advertises every 20 to 30 ms, so a
   30 ms window hears it and is connected within about 0.64 s. `bt_test.c` checks the quiet's parameters, the page scan
   off, and the fast scans after it (126 checks). Not yet on the SE: the WiFi's DHCP with this 4.7 %, and the time
   from power-on to a connected keyboard. Left as it is: the firmware's speed (the 921600 download falls back once
   when the chip refuses; a log from the start would say why). The same day, the modern pointer (docs/09 "The
   pointer"; `alice_pointer.h`, `tools/pointer_test.c`, 16 checks), default on, `mac.pointer=classic` for the old way.

173. **Aurora68 Play 1.9, the equaliser, and the card in Sound Out (1 December 2026).** The owner's list after a day
   with a Bluetooth keyboard on the SE: columns in the Library, "a modern and comprehensive graphic equaliser", the
   slider to match the system's sound, the media keys without a mapping, the arrow keys in the Library, and Aurora68
   Sound missing from the Sound control panel. Found and done (docs/09 "Aurora68 Play 1.9", "The equaliser", "In the
   Sound control panel", "The keyboard"): (a) the arrow keys moved the selection but drew it in the wrong window:
   `lib_key` never set the port, `lib_click` did; (b) the slider is now the Sound control panel's level, both ways, and
   the kernel's volume keys change that level rather than the Pi's own; (c) Play/Pause, Next, Previous and Stop are
   counted by the kernel (`media_seq`) and Play reads them; (d) the equaliser: ten peaking biquads and a preamp on core
   1, settings and meters through the stream block (version 3; `PSMB_STR_V_CODECS` keeps Play's FLAC check at 2), a
   window of eleven sliders, the curve, live meters and 22 presets; (e) Aurora68 Sound registered its component without
   an icon, and the panel's Sound Out lists only devices with one. Measured in the testbed: with Bass Booster (preamp
   -2.5 dB) the test track's 380 Hz tone came out 1.07 dB lower in the audio dump, the figure `psmac_eq.h` gives on the
   PC to the hundredth; the meters follow the track's spectrum; two presses of Down move the Library's selection two
   rows; Volume Up takes the Mac's level from 3 to 4 and the stream's volume from $6D to $92. A run in which the meters
   stayed empty was not explained (the next run, with log lines added, showed them at once); the heartbeat now prints
   the equaliser's state and levels (`[PSMAC]   equaliser: ...`) so that a recurrence says where it stops. The testbed's
   own trouble on the way: `tools/pinet.py` reads `net.tx` from the size it finds when it starts, so a peer started
   before QEMU truncated the old file read the new frames from the wrong offset and nothing answered (the bench script
   now empties both files first). Not yet tried with a keyboard: the media keys and the volume keys (QEMU has no
   Bluetooth), and nothing yet on the SE.


179. **The SE's screen froze with HDMI as the log: the SE's card offered colour (5 December 2026).** A tester's SE on
   0.21, with the release's `cmdline.txt` (`mac.console=hdmi`): the desktop stopped on the SE's screen while the
   kernel's log went on on HDMI; with HDMI on as a screen of its own and the main one, it worked. With HDMI as the log
   (or `mac.hdmi=mirror`), the SE board's Mac has one screen, the one-screen card in slot 9 at 512 x 342
   (`declrom_choose`), and `declrom_resize` and `screen_init` gave that card all six depths, 1 to 32 bits. The SE shows
   only one bit: `psmac_se_mark` copies a 1-bit frame to the SE's memory and returns without a word at any other depth.
   So once Mac OS took a deeper mode for the card (a depth kept in parameter RAM from another setup, the Monitors
   control panel, a program that asks for colours), the SE's screen kept its last picture while the Mac went on. The
   code is the same in 0.20; the tester's card met it in 0.21. Now that card is one bit only on the SE board, in the
   declaration ROM's mode list and the display block alike (the `one_bit_only` both already had, for the two-screen
   file's SE screen): Mac OS sees a black-and-white screen, as on a real SE, and a deeper mode kept in parameter RAM
   is no longer in the list, and the ROM falls back to the first. Confirmed by the tester (5 December 2026): with
   the test kernel the SE's screen works with HDMI as the log, no external screen needed. The two-screen setup (`mac.hdmi=screen` with
   `aurora68-se.declrom`) is unchanged: its slot 9 screen was already one bit, and HDMI keeps every depth. MAME's SE
   (`mac.board=se mac.console=hdmi`, the 512 x 342 declaration ROM): `slot $9's screen kept at 512x342, 1 depth`.

183. **MacQuake68k on 0.21: a conditional exit's branch out of reach after the call frame's mark (6 December 2026).**
   Items 180-182 (on the branch `fpu-pc`, with their diagnostic kernels) followed a tester's report that MacQuake68k
   1.0.2 ran on 0.19 and stopped on 0.21: an F-line at 06fc1d86, which holds a MOVEA, and in a test kernel a freeze
   with the 68k's registers reloaded from the JIT loop's frame. The registers were the same, word for word, in every
   run. Bisect kernels: 0.21 with `mac.iwmprewarm=off` stopped the same way; 0.21 without commit 484cec7 (the call
   frame's mark and check) ran Quake to the end and shut down cleanly.
   - The cause is not in the mark itself. A conditional exit's code is moved to the end of its block (the exit
     list in `M68K_Translate`). When the condition is in the 68k SR rather than the host's flags, the branch is a
     TBZ or TBNZ on the SR register, which reaches 8191 instructions. The fixup kept the low 14 bits of the distance
     without checking it (`& 0x3fff`), so a longer one became a backward branch into the middle of the block.
   - Quake's block 06fc1c7e-06fc207c is 8610 ARM instructions long, nearly all of them exact-FPU calls. The mark
     and the check add 9 instructions to each call, and that took the distance from the block's early exits to
     their code past 8191. 0.19's shorter calls stayed inside it. A branch that lands in a call's save and restore
     sequence explains each symptom: registers reloaded from the wrong place, the PC behind, the SR 1e80.
   - `tools/jitrom/jitfar.s` (`JITSRC=tools/jitrom/jitfar.s tools/jitrom.sh`) builds such a block: a BEQ after a MOVE
     to CCR, then 150 exact-FPU instructions. On the 0.21 kernel, the taken branch jumped below the code arena and
     core 0 stopped (`ELR ffffffeffffffb84`, the 68k PC at the BEQ).
   - The fix (`M68k_Translator.c`, under `PSMAC`): a block ends before its code plus its exits' code passes 7168
     instructions (`PSMAC_BLOCK_REACH`: 8191, less room for the instruction that crosses the line and the
     epilogue). Every exit fixup checks its reach and logs `[PSMAC:JIT] a block exit's branch is N instructions from
     its code` instead of encoding a wrong branch in silence. Upstream Emu68 has the same fixups, but its calls are
     shorter, so it is less likely to meet the limit.
   - Tested: `jitfar.s` gives -2 taken, 150 not taken, and -2 from the cache; `jitrom.s` passes; System 7.1 reaches
     the Finder on the solo board in 26.6 s with no reach report. To be confirmed: Quake on the tester's SE.

184. **The call frame's guard is switchable, off for Mac OS (6 December 2026).** The tester's SE ran MacQuake68k to
   the end with item 183's kernel, but more slowly than before. That kernel still had everything commit 484cec7 added
   for Linux's second freeze (docs/27 section 13): a mark before each block's call into C (the exact FPU, PMMU, MOVES,
   fetch faults) and a check after it (9 instructions per call), and in the JIT loop a stack pointer check, an entry
   check and the `mac.frametest` hook on every return from a block. Item 183's out-of-reach branch is the likely
   cause of that freeze too: its picture was the same.
   - `psmac_frame_guard` (psmac.h) now decides all of these. `mac.framecheck=on|off` sets it; without the option it
     is on with `mac.linux` or `mac.mmu=full`, where the freeze was seen, and off otherwise. It is fixed before
     anything is translated. Off, the loop pays one test per block and the calls have no mark. The boot log says
     `[PSMAC] call frame guard on|off`.
   - Measured in QEMU on the solo board (a stand-in ROM, three rounds each, twice): 10 million indirect jumps
     1.4-1.9 s with either setting, 6 million exact-FPU operations 2.2-2.6 s with either. Under QEMU the guard's cost
     is within the noise (perhaps 5% on the jumps), so it may not be what the tester saw; the tester's SE decides
     (Quake's timedemo with each setting and on 0.19).
   - Tested: `tools/jitrom.sh` (with and without `mac.jitcheck=1`), `jitfar.s` with the guard off and on, and
     `mac.framecheck=on mac.frametest=100`: the block entered after its call was caught and recovered (1 of 1).
