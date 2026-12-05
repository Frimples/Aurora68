# AuroraPPC: Mac OS 9.2.1 from its install CD

The record of 4 December 2026 (night): how the start of Mac OS 9.2.1 from Apple's install CD, which stopped
at the "Mac OS 9.2 / Starting Up..." window with one extension icon drawn, was taken to the Finder and into
the installer. `03-disk.md` is where this starts (the CD-ROM drive and the ROM's loader), `04-display.md` has
the display the pictures come from. Everything here was seen in the native harness (`tools/ppchost`,
`build/ppchost/run_gossamer`); nothing in this document has run on a Pi.

![The Finder of Mac OS 9.2.1, started from the install CD](../img/ppc-macos9-finder.png)

## 1. Where it stopped

```
build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom -ram 256 -n 3000000000 -nvram nv.bin \
  -cd "<the install CD's image>" -shot shot.ppm -shot-every 1000000000 -progress 1000000000
```

With a new NVRAM and parameter RAM the CD started, drew its desktop pattern, the "Starting Up..." window and
the first extension's icon at the bottom left (`../img/ppc-macos9-starting-up.png` is that moment), and then
read nothing more from the disc: 39696 blocks (39388 without a display) from about 3 000 000 000
instructions to 60 000 000 000. The PowerPC PC stayed in the ROM's 68k emulator (68060000 to 680b4000), the
decrementer and the 60.15 Hz interrupt kept arriving, `Ticks` kept counting, and `-io` showed no access to
anything unmodelled. The same happened without a display attached, which took the ATI Rage off the list of
suspects before anything was read.

## 2. What the guest was doing: LocalTalk, waiting for a silent line

**Finding the 68k code.** The ROM's 68k emulator keeps the 68k's state in PowerPC registers. Which ones was
worked out from samples: r1 is A7, r8 to r15 are D0 to D7, r16 to r22 are A0 to A6, and r24 is the 68k PC
(it runs a word or two ahead of the instruction being executed, because the emulator fetches ahead; when the
ROM's own 68k code runs it points into FFC00000 and up, which is why it once looked like "PowerPC code").
With `-regs -progress 3000000` over the stalled stretch, r24 had three values in 334 of 336 samples: 00B50D7E,
00B50D80, 00B50D82. `-dump b4f000 4000` and `m68k-elf-objdump -b binary -m m68k:68040` gave the loop:

```
b50d72: moveml %d1-%d4/%a0-%a3,%sp@-
b50d76: bsrs   0xb50d98            ; st a2@(934); bsr 0xb50e04 (send); clr a2@(934); rts
b50d78: moveml %sp@+,%d1-%d4/%a0-%a3
b50d7c: tstb   %a2@(934)           ; <- here for ever
b50d80: bnes   0xb50d7c
b50d82: cmpiw  #-32767,%a1@
b50d86: dbeq   %d4,0xb50d72
```

A2 is `ExpandMem`'s field at 112 (the LocalTalk driver's variables), A0 and A1 inside the routines are the
low-memory globals `SCCRd` (1D8) and `SCCWr` (1DC), and the code around it writes WR6 (the SDLC address) with
the node number it is trying: this is the LocalTalk link access protocol in the AppleTalk extension,
sending its enquiry frames to claim a node address on the printer port. A new parameter RAM has AppleTalk
active on that port, which is what a real Beige G3 with nothing plugged in does too. (The icon at the
bottom left of the stalled screen is AppleTalk's.)

**What it waits for.** The send routine at B50E04 keeps its caller's return address in A2@(924) and looks at
the line before it sends:

```
b50e44: btst #4,%a0@               ; RR0 bit 4: Sync/Hunt
b50e48: beqs 0xb50e8c              ; clear: somebody is sending -> defer
...
b50e98: tstb %a0@                  ; RR0 bit 7: Break/Abort
b50e9a: bmiw 0xb50fc2              ; set: the same
```

In SDLC mode the receiver hunts for a flag when the line is silent, and RR0's Sync/Hunt bit says so; a
receiver that is not hunting has seen a flag, so a frame is on the wire. The deferral path (B50FE6) enables
the Break/Abort interrupt in WR15, sets a counter of two periods in A2@(935) and returns to the caller with
A2@(934) still set; the abort interrupt (B51010) or the timer task (B510AA) tries again later, and only a
send that goes through returns through A2@(924) to the instruction that clears A2@(934). Our ESCC answered
RR0 with transmit-empty, underrun, DCD and CTS and never Sync/Hunt: to the driver the line was busy every
time it looked, for ever. The transmit path itself (B511D2 to B512F0) only polls RR0's transmit-empty and
underrun bits, which the model already gave.

**The change** (`emu68/src/ppcsys/escc.cpp`). A channel whose WR4 selects a synchronous mode (stop bits
field 00) is a LocalTalk port with nothing connected: its RR0 has Sync/Hunt set and Break/Abort clear, never
a received character, and what is written to its data register goes nowhere instead of to the host's serial
callback (frames are not console text). Asynchronous channels are as before: Open Firmware's console on
`ttya` (WR4 = 4C or 44) was run again and prints. Still not modelled: SCC interrupts, baud rates, receiving
in any synchronous mode, the LocalTalk registers, DMA (`02-gossamer.md`, "ESCC").

**Verified by running.** With the change the driver sends its enquiries into the void, takes its address,
and the start goes on at once: extensions load, the disc is read to 58 000 blocks, and the Finder draws the
desktop at about 1 830 000 000 instructions.

## 3. The "crash" that was the idle task

The first run with the change ended with the harness's verdict "the same exception keeps recurring: the
guest has crashed": a program exception (a trap instruction) at 001D5140 with translation off and registers
full of text ("idletask", then names). A list of the last exceptions before the stop (the harness now prints
it whenever the CPU stops) showed a period of about 18 000 instructions:

```
0c00 at 001d5130 (msr 00009042)      system call
0700 at 001d5140 (trap, msr 00009042)
0900 at 001ca1d4 (msr 00049042)      decrementer, with MSR[POW] set
0900 at 001d5144
0c00 at 0023b744 ... 0800 at 00231b24 ... 0c00 at 0023b06c
```

That is no crash. Mac OS 9.2.1 replaces the ROM's nanokernel with its own (the multiprocessing one, in RAM
at 001Cxxxx to 001Dxxxx), and its idle task asks the kernel to sleep with a trap instruction at one fixed
address; the kernel sets MSR[POW] at 001CA1D4 and the next interrupt wakes it. The core already implements
POW (the instruction count jumps to the next event, `serviceEvents` in `cpu.cpp`), so nothing in the machine
was wrong. The harness's rule was: it now takes sixteen program exceptions at one address **with no other
exception between them** for a crash. (The kernel side has no such rule; `psmac_ppc.cpp` logs machine checks
only.)

Two other things in the log that are not faults: the program exceptions at FF809D28 with "illegal
instruction" are the opcode 00000000 that the ROM's code uses on purpose to call the nanokernel, and the
packet commands AD (READ DVD STRUCTURE) and A4 (REPORT KEY) that the CD/DVD driver tries are refused with
CHECK CONDITION, sense key 5, additional sense 20 (invalid command operation code), which is what a CD-ROM
drive answers (read in `atapi.cpp`, not compared with a drive).

**The bomb, and the hard disk that seemed to cure it.** Two observations made the same night by others
were checked against this, with a copy of the harness built with the old ESCC behaviour (outside the
repository):

- Left long enough, the stalled start changes the watch at the top left into a small bomb (seen in the
  harness between 8 000 000 000 and 10 000 000 000 instructions, and on a Pi 3B). It is not a system error
  that could be read: over the whole of a run of 60 000 000 000 instructions `DSErrCode` (the word at 0AF0)
  stays at -1, its value throughout a healthy start as well (it becomes 0 in the Finder), and the 68k PC is
  still in the three instructions at the wait loop above (00BFE64E to 00BFE652 in that run) in 30 samples of
  31. What draws the bomb was not looked for; it does not appear with the change (60 000 000 000
  instructions without a hard disk: the Finder throughout, `DSErrCode` 0, the screen unchanged after
  5 000 000 000).
- "With a blank 2000 MB disk on the first IDE channel the CD starts, without one it does not" was the
  ESCC change arriving in the shared tree between the two runs, not the disk. With the old behaviour and
  the blank disk the start stops in the same loop (50 128 blocks read, the same registers); with the change
  it reaches the Finder with the disk (63 720 blocks at 3 500 000 000) and without it. The ATA model's
  answers for an absent drive were therefore left as they are.

## 4. How far it gets

| Instructions (default speed, with a display) | What |
|---|---|
| 357 000 000 | The CD/DVD driver asks READ DVD STRUCTURE and is refused |
| 866 000 000 | The ATI extension maps the Rage's registers a second time |
| about 1 000 000 000 to 1 700 000 000 | "Mac OS 9.2 / Starting Up...", the extensions' icons |
| 1 738 000 000 | The display goes to thousands of colours (CRTC_GEN_CNTL 03000300) |
| 1 830 000 000 | The Finder; the kernel's idle task starts napping |
| by 2 750 000 000 | Menu bar, the CD's icon, the CD's window with "Mac OS Install", the Trash |

`../img/ppc-macos9-finder.png` is the screen at 2 750 000 000 (with `-mouse-at 2500000000 176 135`, which is
why the arrow is in the window): File, Edit, View, Window, Special, Help, the clock, the Finder as the
application, the window "Mac OS 9.2.1" (9 items, 80.8 MB available), the disc's icon and the Trash.

**The installer.** The harness got `-click-at N` (press and release the ADB mouse's button at instruction N;
two of them 15 000 000 apart are a double click). With

```
... -n 8000000000 -fixed-clock -mouse-at 2500000000 132 101 -click-at 2900000000 -click-at 2915000000
```

the arrow lands on "Mac OS Install" (Mac OS scales the mouse's movement: 132, 101 counts moved it about 176,
135 pixels), the double click opens it, and the current application becomes "Mac OS Install":

![The installer's Welcome window](../img/ppc-macos9-installer.png)

That picture ("Install Mac OS 9.2.1", Welcome, the four steps, Go Back and Continue) is the furthest point
reached. Nothing was installed: the next step wants a destination disk (`-hd` with an image, `-hdwrite` to
keep what is written), and nobody has tried it.

**Other speeds.** The Pi runs 8 to 30 instructions for each microsecond of machine time; the harness's
default is 67. With `-ips 26` the Finder's desktop is complete before 2 000 000 000 instructions (77 s of
machine time), with `-ips 9` also before 2 000 000 000 (222 s of machine time; the menu bar's clock, started
at 12:00 by `-fixed-clock`, says 12:22 after 12 000 000 000). At all three speeds the Finder idles in the
kernel's nap; sampled every 5 000 000 instructions after the desktop was up, the CPU was asleep in 89 % of
the samples at the default speed, 81 % at 26 and about 60 % at 9: at the slow end the periodic work (the
tick, the timers, the 68k emulator under them) takes a large part of the machine.

## 5. The harness's new options

- `-fixed-clock`: the clock chip starts at 12:00 on 9 September 2026 in every run. With it, and with the
  NVRAM file **and its `.pram` companion** removed, two runs with the same options are the same run to the
  instruction (1 831 950 432 twice, when that was where it stopped). Without it the time of day moves heap
  addresses about. A parameter RAM left by an earlier run also changes the run; the start works with one.
- `-click-at N`: above.
- The last 48 exceptions are printed when the CPU stops.

## 6. Open

1. Installing: a destination disk, the installer's steps driven by the mouse, then starting from the disk.
   Mac OS 9.2.2 is an update on top of 9.2.1. (Done since: the installed disk starts, section 7.)
2. The ESCC has no interrupts. Anything that waits for one (a serial driver sending or receiving
   asynchronously with interrupts, LocalTalk receiving) will wait as LocalTalk did. AppleTalk over LocalTalk
   now believes it is alone on a network; AppleTalk over the BMAC Ethernet is a stub that has not been
   exercised.
3. On a Pi: nothing in the kernel had to change for this (the change is in the shared core, `escc.cpp`). The
   kernel paces machine time by the instruction count, and a napping guest advances the count without
   executing, so a start that idles should cost the Pi little; this has not been run there.
4. The sound chip, the floppy and the other stubs were not asked for anything that stopped this start.

## 7. Starting from the installed hard disk: a bus error that was an early DMA interrupt

4 December 2026 (late). Mac OS 9.2.1 had been installed by Apple's installer, running in this machine from the
CD, onto a 2000 MB image formatted by Drive Setup. Started from that disk alone, it stopped on the "Welcome to
Mac OS" screen with "Sorry, a system error occurred. bus error", before any extension's icon:

![The bus error](../img/ppc-macos9-hd-bus-error.png)

```
build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom -ram 256 -n 1300000000 -nvram nv.bin \
  -hd <copy of the installed disk> -fixed-clock -shot s.ppm
```

The same with 128 and 512 MB. `DSErrCode` (word at 0AF0) became 1 (bus error) between 928 000 000 and 930 000 000
instructions.

**The fault that was not served.** With `-log-vector 300` the last data storage exception before the dialog was
a store by native code at 3F9490FC to 101402BC (DSISR 42000000, no translation); Mac OS 9's kernel took it,
emulated the store with user rights at 0019DFBC and faulted again, and handed it to the 68k world, where the
68k emulator read the address once more (6806E264) and faulted. `MemTop` was 10100000: virtual memory was on,
with the default of the physical memory plus 1 MB, and logical pages past the physical memory are filled by
the virtual memory code on demand. To find the code at 3F9490FC the harness got `-vdump` (memory at effective
addresses, through the guest's page table and BATs); its instruction words were found in the disk image inside
a PEF container whose imports (InitZone, BlockZero, VM_HoldSystemHeap, ExtendSystemZone,
GetPageableSystemZone, ...) make it the native Memory Manager. It was splitting a free block of a heap zone at
10100000 to 109FFFE0, a pageable system zone above `MemTop`; two pages of that zone had already been faulted in
the same way at 781 000 000, and served.

**Why this one was refused.** The harness got `-trace-reg N` (a register beside each traced instruction; 24 is
the 68k PC in the emulator). The 68k emulator delivers a page fault as a bus error whose vector leads to a
stub at 7C60: an emulator call (FE07) that tries the access and returns with a flag, then `rte` or the bus
error proper. Behind FE07 the virtual memory's page fault code (68k, at 25D4E8 in that run) enters a critical
section at 260FCA, which counts its depth in two words at 72 and 74 of the virtual memory globals (the
pointer in 0B78; 15AE00 in that run) and marks the VBL queue busy (bit 14 of 0160). The page fault code
serves a fault only when it is the outermost entry (depth 1); nested, it returns "not served", and the bus
error follows. With `-peek 15AE48` every 1 000 000 instructions the depth went back to 0 between faults until
about 866 000 000, and from there it only grew: 4, 6, 10, 12 ... 29 by 927 000 000. Something entered the
section without leaving it.

**Who did not leave.** Entries and exits go through one routine at 262476 (selector 0 enter, 1 leave), called
through mixed-mode routine descriptors from native code. Counted over 840 000 000 to 880 000 000, its enters
outnumbered its leaves by 12, and every surplus fell in one place: a disk read whose completion processing
found a page fault waiting (the bus error stub run on the way out of the interrupt) and went on to a second
READ DMA from inside the first one's completion (by the look of the 68k code, virtual memory reading the page;
not confirmed). A normal
read showed enter/leave pairs that came back to zero; these left two behind each time.

**The machine's part.** Every READ DMA had the same shape: the drive's data were all moved by the DBDMA channel
inside the guest's store to the command register (nothing in the model takes time), so the channel's
INPUT_LAST descriptor, whose interrupt bits are set, raised the IDE DMA interrupt (Heathrow source 2) at once,
and the interrupt was taken on the very next instruction, at FFEE4858, before the ROM's ATA Manager had
returned from starting the command; the drive's own interrupt (source 13) came 20 microseconds later, as
`ata.cpp` schedules it. On a Beige G3 neither can come before the data have crossed the cable: a 125 KB read
in multiword DMA mode 2 takes about 8 ms, and the channel finishes its last descriptor just before the drive
raises INTRQ. With the drive's delay made 200 or 2000 microseconds the bus error went away, but at 200 the
depth still grew later (stuck at 2 from 940 000 000, the start stalled at "Starting Up..."): the drive's delay
was not the point. Holding the DMA channel's interrupt back until the drive's was: the depth then comes back
to 0 after every fault through the whole start (5 000 000 instruction samples to 3 000 000 000: 0, 1, 2 or 3,
never more), and the start goes through. How exactly the ATA Manager's early interrupt makes the virtual
memory code leave its section twice too few was not followed further; the guest code is consistent with an
interrupt handler that assumes the command it ends has been fully started.

**The change** (`dbdma.cpp`, `ata.cpp`, `gossamer.hpp`). An IDE channel's interrupt from a descriptor is held
(`interrupt_held`) while the drive's own interrupt is still on its way (`ataInterruptPending`: the drive's
timer is running), and raised when it comes (`dbdmaDeviceDone` from `ataTimerFired`, just before the drive's)
or when the host reads the drive's status before that (from `clearInterrupt`: for the host the command is
over then). The SCSI channel and the data transfer itself are as before; the data still arrive at once.
`test_disk` checks the new order (the DMA interrupt absent right after the command, present with the drive's).

**Verified by running.** From the installed disk alone (`-fixed-clock`, 256 MB): "Welcome to Mac OS", the
extensions, `DSErrCode` 0 at 3 250 000 000, and by 4 000 000 000 the Finder's desktop of Macintosh HD; at
6 000 000 000 the Mac OS Setup Assistant (which a new installation starts by itself) is open on it:

![The desktop of the installed disk](../img/ppc-macos9-hd-desktop.png)

The menu bar says "Mac OS Setup Assistant", its Introduction window is open, Macintosh HD is the startup disk at
the top right with Browse the Internet, Mail, QuickTime Player, Register with Apple, Sherlock 2 and the Trash
below it, and the Control Strip is at the bottom left (106 909 blocks read, 1821 written and kept in memory).
The same with `-ram 128`, `-ram 512`, `-ips 26` and without `-fixed-clock` (`DSErrCode` 0 by 3 500 000 000 or
4 000 000 000 in each). The CD alone still reaches its Finder (58 504 blocks, as before), and the CD with a blank
2000 MB disk too (63 720 blocks); the CD with the installed disk now starts from the disk, which is what a
Beige G3 does with a System Folder on it. test_disk 195 of 195, test_mesh 192 with none failed, test_cpu
integer 5620 with none failed and floating point 22 known differences.

## 8. The next stall: the ATI drawing engine

With the change, the Setup Assistant quit (Command-Q, then Return in its alert, through `-control`) leaves the
Finder as the current application (`-lowmem`), the machine idling in the kernel's nap, and the Finder answering
clicks (the disk's icon is selected and deselected), but the screen is not repainted: the windows' places
stay black and the menu bar keeps the assistant's menus. The alert before it had been drawn as an empty frame
with an icon, no text and no buttons.

![After the assistant quit](../img/ppc-macos9-hd-after-assistant.png)

That is the drawing engine of `04-display.md` (Open, item 2): the installed system loads ATI's QuickDraw
acceleration, and at 3 455 880 536 the log says once `rage: engine operation not drawn: DP_SRC 00000200
DP_PIX_WIDTH 00020202 DP_MIX 00070007`, a foreground from host data (`DP_SRC` bits 8 to 10 = 2), which the model
does not have; after it, unmodelled register reads at 424 and 450 and a write at 454. The CD's system does not
load the extension, which is why its Finder was drawn completely. Next: the engine's host data path (and
whatever else the extension asks for: monochrome expansion, patterns), or a System Folder without the ATI
acceleration extension to see the rest of the start meanwhile.

**Also seen, not followed.** A few short marks at the left edge of the screen (x 0 to 5) from the desktop on;
holding Shift through `-control keydown 38` does not give "Extensions Off" (the ADB keyboard model reports a key
going down, and Mac OS samples the modifiers in register 2 / the KeyMap, which may not show a held key; not
checked).

**Followed up** the same night in `04-display.md` section 8: the engine now draws what the ATI extensions ask of
it (host data, the tiled desktop picture, patterns, the block-write fills), the desktop behaves (windows,
menus, alerts, SimpleText), and the marks at the left edge were the extension's loads of the block-write colour
registers drawn as rectangles.

## 9. The harness's options from this night

- `-vdump ADDR LENGTH`: like `-dump`, at an effective address, translated as a load with the final MSR and data
  translation on; `--------` for a word with no translation.
- `-trace-reg N`: with `-trace`, general register N beside each instruction (`-trace-reg 24` follows the 68k PC).
