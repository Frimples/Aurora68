# AuroraPPC: architecture and bring-up record

AuroraPPC is Aurora68 with a PowerPC underneath: the same Raspberry Pi on a PiStorm in a Macintosh SE's
68000 socket, the same kernel (the Emu68 fork), the same Pi-side services (SD card, WiFi, Bluetooth, USB,
HDMI), but the machine the kernel presents is a Power Macintosh, so that Mac OS versions that need a PowerPC
start, up to Mac OS 9.2.2. This document is the plan and the record of the bring-up. It is written as the
Aurora68 documents are: what was decided, on what evidence, with dates.

## 1. Decisions (4 December 2026)

| Question | Decision | Why |
|---|---|---|
| Which Macintosh | The Power Macintosh G3 desktop ("Beige G3", Gossamer), ROM 79D68D63 (rev A, Open Firmware 2.0f1) or 78F57389 (rev C, Open Firmware 2.4) | The only desktop ROM that runs Mac OS 9.2.2 unmodified. The Power Macintosh 6100 ROM (9FEB69B3) stops at 9.1 and nobody has shown 9.2.2 on a NuBus Power Macintosh; the PCI Power Macintoshes need a patched System Folder |
| Which CPU | A PowerPC 750 (PVR 00080200) | What the Beige G3's ROM and Mac OS 9.2.2 expect; no 601 or POWER instructions to implement |
| How the CPU is emulated | A full-system interpreter in portable C++ first (`emu68/src/ppcsys/`); Emu68's PowerPC JIT later, as the fast path | Section 2 |
| What stays of Emu68 | The kernel: start-up, the AArch64 MMU, the cores, the PiStorm protocol, and everything of Aurora68's that is not the 68k CPU or the IIci | A Power Macintosh runs 68k code with Apple's own emulator in its ROM; the kernel's 68k JIT has nothing to do |
| First board | The solo board (the kernel as the whole machine, under QEMU or on a bare Pi), then the SE | As Aurora68 did it |
| Repository | A continuation of Aurora68's history (`aurora68/main` at e8d85b3) | So that the Pi-side code comes across whole and can keep taking Aurora68's fixes |

The owner's requirements, as given: the SE's ADB keyboard and mouse, its internal screen, HDMI from the Pi
and SCSI must work; Bluetooth, WiFi and USB keyboards and mice are taken from Aurora68; the solo board
comes first; the PowerPC code follows Emu68's coding guide (`emu68/CODING_STYLE.md`); the README follows
Aurora68's.

## 2. Why not Emu68's PowerPC JIT as it is

Emu68 has a PowerPC translator (`emu68/src/PPC_*.cpp`). It was audited on 4 December 2026 and is a
user-mode engine, written to run WarpOS-style programs beside the 68k on an Amiga:

- No address translation at all: no BATs, segment registers, SDR1 or page table walk, and `mtmsr` forces
  MSR[IR] and MSR[DR] to 0. A guest address is the host address.
- Exceptions: only program (0x700), system call, external and decrementer. No DSI, ISI, alignment or
  floating-point-unavailable; vectors are hardwired to 0xFFF0xxxx, in its own built-in ROM.
- An instruction it does not know stops the core (`while(1)`) instead of raising a program exception;
  missing are the string instructions, every floating-point record form, `mcrfs`, `fres`, `frsqrte`, the
  overflow forms of multiply and divide, and all segment and TLB instructions.
- The translation cache is keyed by address only, not by the MSR's translation and privilege bits.
- In the psmac build it never runs: its core (core 3) is the service core.

A Macintosh ROM's nanokernel turns translation on and takes storage exceptions within its first few
thousand instructions, so every one of these gaps is on the boot path. The plan is therefore:

1. A complete PowerPC in an interpreter, which is easy to get right and to test, and which runs on the
   development machine as an ordinary program.
2. The machine around it, tested the same way, until the ROM starts Mac OS.
3. The JIT, brought in block by block against the interpreter as the reference, for speed.

## 3. The core (`emu68/src/ppcsys/`, `emu68/include/emu68/ppc/`)

| File | What |
|---|---|
| `cpu.hpp`, `cpu.cpp` | State, the run loop, exceptions, integer, branch, load/store and system instructions, the SPRs |
| `memory.hpp`, `mmu.cpp` | The software TLB's fast path; BATs, segment registers, the hashed page table with R and C updates, DSI and ISI |
| `cpu_fpu.cpp` | Floating point on the host's FPU, with the PowerPC's NaN rules, FPSCR and single-precision rounding |
| `unwind.cpp` | Leaving an instruction for its exception handler (a setjmp of the core's own on AArch64) |
| `jit.cpp`, `jit_translate.cpp`, `jit*.hpp` | The translator to AArch64, with the interpreter as its fallback and its reference (`08-speed.md` sections 4-6) |

Properties that matter to whoever changes it:

- **No run-time library.** It needs `memcpy`, `memset` and `memcmp` and nothing else, so it links into the
  kernel as it is. The same files build natively (`tools/ppchost/`).
- **Time is counted in instructions.** The time base advances once every `1 << tb_shift` instructions and
  the decrementer with it; the machine's timed events are instruction counts too. A run is therefore
  repeatable. Pacing against real time is the kernel's job, later.
- **Synchronous exceptions unwind** from wherever they are raised to `cpuRun()`; all state is in `Cpu`.
- **The software TLB** has separate tables for reads, writes and instruction fetches, for each of
  translation on/off and supervisor/user, so an MSR change switches tables instead of flushing. A page is
  entered for writing only by a write, which is also when the page table's C bit is set.
- **Devices** are everything that is not a `MemoryRegion`; they see physical addresses and big-endian
  values through `Bus`.

Not implemented: little-endian mode (the core stops), the alignment exception, branch trace, `eciwx` and
`ecowx`, enabled overflow/underflow results (the exception bits are set, the result is the untrapped one),
the POWER instructions and the 601's registers.

### Tests

`make -C tools/ppchost test VECTORS=<dir>` runs DingusPPC's instruction vectors (its `cpu/ppc/test`
directory; GPL-3.0, used as data and not kept here). 4 December 2026: integer 5620 of 5620; floating point
2032 of 2054. The 22 differences are `fadds`, `fsubs` and `fmuls` given operands that are not
single-precision numbers (DBL_MAX, 0.35), where the vectors expect the operands rounded first and this core
rounds the exact result once.

## 4. First light (4 December 2026)

`build/ppchost/run_rom rom/original/PowerMacG3_79D68D63.rom` runs the Beige G3's ROM from the reset vector
with RAM, the ROM and nothing else, and logs every access to a device that is not there. The first
accesses, in order, are the ones the machine's documentation predicts:

| Instruction | Address | What |
|---|---|---|
| 191 | FEC00000 / FEE00000 | Grackle (MPC106) configuration address and data |
| 286 | FF000004 | the board's machine identification register |
| 325 | F3000024, F3000028, F3000038 | Heathrow: interrupt mask and clear, feature control |
| 65 889 | F3016000 - F3017E00 | Heathrow's VIA (Cuda), register = offset >> 9 |
| 346 037 | F3014020 | the sound chip |
| 346 072 | F3000034 | Heathrow's identification register |
| 766 480 | F3060000 - F3067FFF | the NVRAM, one byte every 16 |

## 5. In the kernel (4 December 2026)

`emu68/src/psmac/psmac_ppc.cpp` is the core's place in the kernel. The psmac variant compiles everything in
`emu68/src/ppcsys/` and this file; with `mac.cpu=ppc` in the boot arguments `psmac_ppc_boot()` (called from
`boot()` in `src/aarch64/start.c`, before the 68k Macintosh is set up) takes the Macintosh's memory out of
the kernel's pool as the 68k side does, copies the initramfs in as the ROM (a bare 4 MB ROM for now, not yet
a container), and runs the core on the boot core, with a progress line every 20 million instructions.
Without `mac.cpu=ppc` nothing changes: the kernel is Aurora68's.

Tested under QEMU (`raspi3b`, the container `aurorappc-dev`):

```
qemu-system-aarch64 -M raspi3b -smp 4 -m 1G -display none -kernel build/psmac/Emu68.img \
    -dtb firmware/bcm2710-rpi-3-b.dtb -initrd rom/original/PowerMacG3_79D68D63.rom \
    -append "enable_cache debug mac.board=solo mac.cpu=ppc mac.ram=64 bt=off wifi=off" \
    -serial stdio -serial null -semihosting-config enable=on,target=native
```

The log shows the ROM's device accesses in the same order and at the same PowerPC addresses as the native
run of section 4 (Grackle at FFF0309C, the board register at FFF040E8, Heathrow at FFF03234, the VIA at
FFF032E8), which is the evidence that the big-endian freestanding build of the core behaves as the native
one.

Later the same day the hook was given the Gossamer machine of `docs/ppc/02-gossamer.md` instead of a bare
core (the kernel's console is the Macintosh's serial port; nothing is kept between starts). Under QEMU the
ROM goes through Open Firmware into the Mac OS ROM and its search for a startup disk, as natively, and the
run is the same instruction for instruction: at 1000 million instructions both are at PC 6806608C with LR
68093340. QEMU's emulated Pi runs it at about 11 million instructions a second on an Apple Silicon host,
which says nothing about a real Pi.

The other cores' services beside it, a container instead of a bare ROM, pacing against real time, USB input,
the picture on HDMI, the disk and the settings on the SD card came the same afternoon: `05-kernel.md`.
In a Macintosh SE (`mac.board=se`): the SE's ADB keyboard and mouse, its screen and its SCSI bus, driven by the
kernel itself, the same evening: `06-se.md`.

## 6. The machine: what is to be built, in order

Sources for the hardware are DingusPPC's Gossamer machine (GPL-3.0: read as documentation, nothing copied),
Apple's developer notes and the ROM's own behaviour in `run_rom`.

1. **Grackle** (MPC106): the configuration mechanism, the memory-size registers the ROM writes, the PCI bus
   with its device numbers. Board register FF000004.
2. **Heathrow**: identification, feature control, the interrupt controller (two banks of events, mask,
   clear, levels).
3. **Cuda** behind Heathrow's VIA: the VIA's timers and shift register, the packet protocol, PRAM and the
   clock, the I2C devices the ROM reads (memory SPD, the clock generator, the personality card's EEPROM),
   and ADB.
4. **NVRAM**, kept on the SD card.
5. **The serial port** (ESCC) as Open Firmware's console, for bring-up.
6. **IDE** on Heathrow, with disk images from the SD card: the startup disk.
7. **The display.** Mac OS on a PCI Macintosh takes its video driver from the device tree, so the screen
   is a PCI device with an expansion ROM (FCode for Open Firmware, plus a native driver). Two candidates:
   a device of our own with our own small driver, or enough of the ATI Rage the ROM already has drivers
   for. Not decided.
   (Decided and built, 4 December 2026: the ROM's own ATI drivers, `04-display.md`.)
8. Stubs for what must exist but need not work yet: the floppy (SWIM3), SCSI (MESH), Ethernet (BMAC),
   sound.

Then the links to the rest of the system, each of which replaces an Aurora68 mechanism that depended on the
IIci's NuBus (a PCI Macintosh has no slot for the virtual card and takes no 68k slot drivers):

| Need | Aurora68 | AuroraPPC |
|---|---|---|
| USB and Bluetooth keyboards and mice | the card's input ring and a 68k driver | ADB devices on the emulated Cuda |
| The SE's own ADB keyboard and mouse | the IIci ROM drives the SE's transceiver | the kernel drives the SE's transceiver and presents the devices on the emulated Cuda |
| Disk images | the card's block service and `.PiDisk` | the emulated IDE disk |
| The SE's SCSI bus | the IIci ROM's accesses forwarded to the 5380 | an emulated MESH whose bus is the SE's 5380, driven by the kernel |
| Ethernet and WiFi | the card's network service and a 68k `.ENET` | the emulated BMAC, whose driver Mac OS has |
| HDMI | a second virtual card | the PCI display |
| The SE's screen | a 512x342 1-bit card, copied to the SE's video RAM | the PCI display's frame, reduced to 512x342 in 1 bit and copied the same way; or a second display. Not decided |

## 7. Open questions

- Whether Mac OS 9.2.2's installer image (`inputs/`) starts from an IDE disk image as it is, or a disk has
  to be prepared from it.
- The display's form (section 6, item 7) and how the SE's 512x342 screen is best served.
- Speed. The interpreter's rate on a Pi 3 and a Pi 4 has not been measured; the JIT is the answer if it is
  not enough, and how much of Emu68's translator can be kept is not known until it is tried.
- The kernel's cores: which core runs the PowerPC, now that core 3 is the service core.
