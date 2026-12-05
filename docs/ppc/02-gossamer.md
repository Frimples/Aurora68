# AuroraPPC: the Gossamer machine

The machine around the PowerPC core of `01-architecture.md`: the Power Macintosh G3 desktop's chips, as
far as the ROM needs them to start, find its memory, run Open Firmware and hand over to the Mac OS ROM,
which then looks for a startup disk. This is the record of what was built on 4 December 2026, what the ROM
(79D68D63, Open Firmware 2.0f1) was seen to do with it, and what is open.

Sources for the hardware: DingusPPC's Gossamer machine (GPL-3.0; read as documentation of register
layouts, protocols and constants, nothing copied), the data sheets' register definitions, and the ROM's
own behaviour in the harness. No ROM contents are kept in this repository.

The disks (the IDE channels, ATA, DBDMA) came afterwards and are in `03-disk.md`, which replaces what this file says of them.

## 1. Where it is

| File | What |
|---|---|
| `emu68/include/emu68/ppc/gossamer.hpp` | The `Gossamer` struct (the `Cpu` and every chip's state), the host interface `GossamerHost`, the functions |
| `emu68/src/ppcsys/gossamer.cpp` | The physical address map, the timed events, the board register, set-up, reset and run |
| `grackle.cpp` | MPC106: configuration mechanism, its own registers, the PCI bus's configuration and I/O space |
| `heathrow.cpp` | Heathrow: PCI header and BAR0, identification, feature control, the interrupt controller, and the idle cells (DBDMA, sound, SWIM3, BMAC, IDE) |
| `via_cuda.cpp` | The VIA cell and the Cuda: handshake, packets, pseudo commands, clock, PRAM, I2C master |
| `adb.cpp` | The ADB bus, a keyboard and a mouse, and the host's functions to add them and post events |
| `i2c_devices.cpp` | DIMM SPD EEPROMs, the clock generator, the personality card's EEPROM |
| `nvram.cpp` | The 8 KB NVRAM |
| `escc.cpp` | The serial controller, as a polled console |
| `mesh.cpp` | The SCSI cell with an empty bus |
| `tools/ppchost/run_gossamer.cpp` | The harness (section 7) |

The rules are the core's: no run-time library (the object files need `memset` and `memcmp` and nothing
else), nothing allocated, no formatted output, all state in the one struct the host provides, and every
contact with the outside through `GossamerHost`: a log line, a serial character out and in, storage load
and save (NVRAM, and the Cuda's PRAM), the time of day, a power request, and a report of an access that no
device claimed. Any of the callbacks may be absent.

```
GossamerHost host = { ... };
gossamerInit(&machine, &host, ram, ram_size, rom);     // false if the RAM cannot be made of DIMMs
gossamerAddKeyboard(&machine); gossamerAddMouse(&machine);
for (;;) { gossamerRun(&machine, slice); ... gossamerKeyEvent(&machine, code, down); ... }
```

`gossamerRun` saves changed storage through the host when it returns. The ADB event functions are to be
called between runs, on the thread that runs the machine.

### Time

The core counts instructions and so does the machine. `Gossamer::instructions_per_microsecond` (67) is the
one conversion: with the core's time base at one tick every 4 instructions it makes the time base 16.75 MHz,
which is a quarter of the 66.82 MHz bus clock the board register announces. Open Firmware's device tree
agrees with it: `bus-frequency` 66 820 000, `timebase-frequency` 16 705 000, `clock-frequency`
233 870 000. The VIA's 783 360 Hz clock, the Cuda's delays and the one-second tick are all derived from the
same constant, and the Mac OS ROM's `Ticks` then advances 60.2 times a machine second and its `Time` once
a second (both read from guest memory by the harness).

Six timers (`TimerId`) are kept as instruction counts and served through the core's `Bus::event`: VIA
timer 1 and 2, the VIA shift-register interrupt that ends a Cuda byte, the Cuda's delayed TREQ, the Cuda's
poll (ADB autopoll and the one-second packets), and the end of a SCSI selection.

## 2. The memory map as implemented

| Address | What | Notes |
|---|---|---|
| 00000000 - RAM size | RAM | The host's buffer, one stretch |
| 80000000 - FDFFFFFF | PCI memory space | Heathrow wherever BAR0 puts it (the ROM writes F3000000 at instruction 269); anything else reads as ones |
| FE000000 - FEBFFFFF | PCI I/O space | No device: reads as ones, writes dropped |
| FEC00000 - FEDFFFFF | CONFIG_ADDR | Bytes in bus order; little-endian on the bus |
| FEE00000 - FEFFFFFF | CONFIG_DATA | Byte n of the selected register is at offset n & 3 |
| FF000000 - FF000FFF | The board register | 16 bits at FF000004: BF3D |
| FFC00000 - FFFFFFFF | ROM | The host's buffer |

Inside Heathrow (offsets from its base):

| Offset | Cell | State |
|---|---|---|
| 00010 - 0003F | Interrupt controller, identification (34), feature control (38), auxiliary control (3C) | Modelled |
| 08000 - 08FFF | DBDMA channels, 256 bytes each | Registers stored; no channel runs; status reads 0 |
| 10000 | MESH (SCSI), a register every 16 bytes | Empty bus (section 3) |
| 11000 | BMAC (Ethernet) | Reads 0, writes dropped |
| 12000 | ESCC, compatible addressing | Modelled as a console |
| 13000 | ESCC, a register every 16 bytes: B command, B data, A command, A data | The same |
| 14000 | Sound | Control registers stored; the codec status reads as an idle Screamer |
| 15000 | SWIM3 (floppy) | Reads 0, writes dropped |
| 16000 - 17FFF | VIA, register = offset >> 9 | Modelled, with the Cuda |
| 20000, 21000 | IDE channels, a register every 16 bytes | No drive: registers read 7F (bus high, bit 7 pulled down); the timing register at 200 is stored |
| 60000 - 7FFFF | NVRAM, a byte every 16 bytes | Modelled |

An access nothing claims is reported to the host and reads as ones in PCI space and as zero below it.

## 3. The chips: what each model does and does not do

**Grackle (MPC106).** The indirect configuration mechanism with the byte order right for 1, 2 and 4 byte
accesses (configuration space is kept as little-endian bytes and every access is done a byte at a time, so
there is one rule and no cases). Its own 256 bytes of configuration space: the identification (Motorola
0002, revision 4.0, host bridge), and the processor-interface, memory-control and memory start, end and
enable registers as plain storage with their reset values. When the ROM sets MEMGO the banks it has
programmed are logged. Device 16 is Heathrow; every other device, function and bus reads as no device.
Not done: nothing acts on the memory registers (RAM is where the host put it; the ROM lays the DIMMs out
from 0 upward without gaps, which is what the host's one buffer is), no error registers, no little-endian
mode, no PCI interrupt routing because there are no slots yet.

**Heathrow.** PCI header (Apple 0010, revision 1) with a 512 KB BAR0; the register block moves when BAR0 is
written, and the all-ones sizing probe does not count as an address. The memory-enable bit of the command
register is not looked at. Identification register 701070F0 (the processor identifier F0 is the normal
start; E0 would be the factory test). Feature control and auxiliary control are stored and do nothing.
The interrupt controller has 64 sources in two banks: levels, events, mask and clear. In native mode an
event is a rising edge; with the mode bit (bit 31 of the first mask) set, which is how the Mac OS ROM runs
it, an event is either edge and bit 31 of the first clear register clears everything. The CPU's external
interrupt is the level `events & mask != 0`. Sources in use: 12 MESH, 18 VIA; 13 and 14 (IDE), 15 and 16
(SCC) are named and not raised by anything yet.

**VIA.** Ports and direction registers, timer 1 (one-shot and free-running, latches, the counter readable
while it runs), timer 2 (one-shot), the shift register as a byte the Cuda fills or takes, the interrupt
flag and enable registers with bit 7 as the summary. Port B's bit 3 is TREQ from the Cuda; bits 4 and 5
are BYTEACK and TIP when the direction register drives them, and float high otherwise. Not done: the
shift register's own clocking modes, port A's inputs, the CA and CB lines, timer 2 pulse counting.

**Cuda.** High-level: a transaction is the sequence of TIP and BYTEACK changes, one byte per change, the
shift-register interrupt 61, 71 or 88 microseconds after each (end of transaction, byte received, byte
sent), TREQ 13 microseconds after a command for its response. Packets: ADB (type 0), pseudo (type 1),
error responses (type 2), tick (type 3). Pseudo commands that do something: warm start, autopoll on and
off, read and write memory (the PRAM at 100-1FF and the firmware version at F00 up), get and set real
time, read and write PRAM, power down and restart (the core is stopped and the host told), file server
flag, set and get autopoll rate, set and get device bitmap (stored only), one-second mode (1: the time
every second; 2: a short packet, with the time every fourth second; 3: a tick packet likewise), power
messages flag, I2C read/write and I2C combined format. Accepted and ignored: set power-up time, monostable
reset, send DFAC, battery swap sense, set IPL, toggle wake-up, timer tickle, output to PB0. Anything else
gets a bad-command error and a log line. The clock is the host's time of day at reset plus elapsed machine
time. The host is asked for local time, because a Macintosh's clock is local.
Not done: a collision between a host command and a packet the Cuda offers at the same moment; the
ADB service-request flag in a response; the Cuda as a real microcontroller.

**ADB.** Commands and replies as wholes. SendReset, Flush, Listen and Talk; register 3 with a random
address field, the handler, the service-request enable bit; Listen register 3 with handler 00 (new
address and enable) and FE (move unless a collision was detected); a second device at one address detects
the collision when the first answers. Keyboard: handler 2 (accepts 3), a queue of 32 key transitions two
to a Talk register 0, register 2 with the modifier keys and the LEDs. Mouse: handler 1 (accepts 2; the
extended protocol, handler 4, is refused; the Mac OS ROM sends the mouse two more Listen register 3
commands after address resolution, which were not decoded), register 0 with 7-bit movement and one
button. Autopoll: every `autopoll_rate` milliseconds (11) a device with data and service requests enabled
has its Talk register 0 sent to the host as an unasked packet.

**I2C devices.** One SPD EEPROM per DIMM at 57, 56, 55 (7-bit addresses; the first slot is the highest),
with the six bytes that give the type and geometry (SDRAM, 12 rows, 6 to 10 columns, 1 or 2 banks: 8 to
256 MB). The RAM size given to `gossamerInit` is split into at most three DIMMs, largest first; 8 MB to
768 MB in steps that can be made that way. The clock generator at 28 (eight registers, an identification
byte on read). The personality card's EEPROM at 53 ("Whisper"). An EEPROM's first written byte sets its
address pointer and reads advance it, as the parts do. The ROM also addresses 45 (nine writes) and the
Mac OS ROM a handful of other addresses where this board has nothing; those get the I2C error response.
Not done: the rest of an SPD (timing bytes, checksum), which this ROM does not ask for.

**NVRAM.** 8192 bytes, loaded from the host at set-up, written back after a run that changed them.

**ESCC.** Per channel: the register pointer, write registers that read back, RR0 with transmit-empty,
CTS and DCD always set and receive-available from the host, RR1 all-sent, the data register to and from
the host's serial callbacks. Channel reset and hardware reset through WR9. A channel put into a synchronous
mode (WR4's stop bits 00: LocalTalk) is a silent line: RR0 has Sync/Hunt set and no abort, nothing is
received, and what is sent goes nowhere; without it Mac OS 9's AppleTalk waits for ever for the line to be
free (`07-macos9.md` section 2). Not done: interrupts, baud rates, receiving in synchronous modes, the
LocalTalk registers, DMA. Open Firmware's `ttya` is polled and needs none of them; Mac OS's serial driver
will.

**MESH.** An empty SCSI bus: arbitration is won at once, a selection ends after 1 ms of machine time (the
chip's real 250 ms is not kept, since nothing can answer) with the selection-timeout exception and both
interrupt bits, bus-free and the reselection commands complete, a command for an information phase gets
a phase-mismatch exception, reset-MESH resets. Writing ones to the interrupt register clears them and the
exception and error registers with them. Not done: targets, the FIFO, the bus status lines other than
reading back what the host drives, a reset interrupt when the host asserts RST. This model exists because
without it the Mac OS ROM's SCSI Manager waits for ever for the completion of its first bus scan
(section 5).

## 4. What the ROM was seen to do

`build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom`, 64 MB, empty NVRAM, instruction counts
from reset:

| Instruction | What |
|---|---|
| 191 - 269 | Grackle is configured; Heathrow's BAR0 is written: registers at F3000000 |
| 286, 327 | The board register is read (BF3D); Heathrow's interrupt mask is written (the mode bit) and its events cleared |
| 65 895 on | The VIA and the Cuda: I2C combined reads of the three DIMM addresses and the personality card |
| 258 969 | The sound codec's status |
| 1 165 928 | Memory controller started: bank 0 from 00000000 to 03FFFFFF. (96 MB: banks 0 and 2, contiguous; 256 MB: two banks of 128 MB; 768 MB: six) |
| between 1 000 000 and 3 000 000 | Out of the FFF0xxxx start-up code; Open Firmware runs translated at FF80xxxx, its memory at 00400000 |
| 12 640 000 | Open Firmware finds the NVRAM empty, clears all of it and writes its defaults (not when the NVRAM is valid) |
| 16 800 000 on | Open Firmware probes: it takes a DSI for each device region it has not mapped yet (the board register, Grackle, Heathrow) and maps it; device tree built |
| about 51 000 000 | External interrupts enabled |
| before 56 000 000 | With a serial console (below): the banner and the `ok` prompt |
| about 61 000 000 | `auto-boot?` true, `boot-device` /AAPL,ROM: Open Firmware starts the Mac OS ROM; the nanokernel, then the 68k emulator |
| 126 700 000 | SCSI bus reset |
| 153 000 000 on | ADB: SendReset, Talk register 3 to all sixteen addresses, then the address-resolution dance on the keyboard and mouse fifty times over, Flush, autopoll on |
| 201 300 000 | First SCSI scan: targets 6 down to 0, each a selection timeout |
| from then on | Every 8 000 000 instructions (120 ms): a SCSI scan and a look at both IDE channels. `Ticks` and `Time` advance. This is the search for a startup disk, and it goes on for as long as it is run (6 000 000 000 instructions tried) |

Open Firmware wrote its default configuration into the empty NVRAM (`input-device` kbd, `output-device`
screen, `boot-device` /AAPL,ROM, `auto-boot?` true), and the Mac OS ROM its parameter RAM at 1300. The
Cuda's PRAM commands were not used.

**The serial console.** With `auto-boot?` false Open Firmware stops at its prompt, and because there is no
display it falls back to the serial port by itself: `-of 'auto-boot?=false'` is enough, `output-device`
and `input-device` need not be changed. (Setting them to `ttya` also works, and `input-device` kbd with
`output-device` ttya takes its input from the ADB keyboard.) Seen at the console:

- The banner "Open Firmware, 2.0f1" and the prompt.
- `dev / ls`: the whole tree: cpus (PowerPC,750 with its l2-cache), memory, AAPL,ROM, the packages,
  pci (grackle) with mac-io (heathrow) and under it mesh, bmac, escc with ch-a and ch-b, davbus with sound,
  swim3, nvram, the two ide nodes, via-cuda with adb (keyboard, mouse), pram, rtc and power-mgt; and perch
  (Whisper). No PCI device other than mac-io, as intended.
- `/memory` `reg` is the RAM size given, for 8, 32, 64, 96, 128, 256, 384 and 768 MB.
- The rtc node's `get-time` gives the host's local date and time.
- Lines typed on the ADB keyboard (the harness's `-keys`) are read and executed.
- `reset-all` restarts through the Cuda and comes back to the prompt; `shut-down` powers down.
- `boot` starts the Mac OS ROM as the automatic boot does.
- `boot fd:1`: "BAD DISK can't OPEN: fd:1". `boot enet:0`: "can't OPEN: enet:0".

## 5. What blocked progress and how it was resolved

The ROM passed its start-up tests, sized memory and reached Open Firmware and the Mac OS ROM on the first
run of the first complete build; the core needed no change. What had to be found afterwards:

1. **The Mac OS ROM stopped scanning.** With MESH as a cell that reads zero, the 68k code sat in a loop
   with no timeout, waiting for a flag that the completion routine of its first SCSI bus scan sets
   (found by sampling the 68k program counter, which the emulator keeps in r24, and reading the routine).
   The empty-bus model of MESH resolved it: the scan completes and the periodic search starts.
2. **Typing ahead at Open Firmware loses lines.** A command that is still running reads and drops serial
   input. The harness types a line only after a prompt.
3. **The exception count looks alarming and is not.** About 300 000 program exceptions for every
   1 000 000 000 instructions in the Mac OS ROM are the emulator's and nanokernel's own traps.

## 6. Open

In the order they stand in the way:

1. **A display.** The `screen` alias points at /pci/ATY,mach64_3DU and nothing is there; the Mac OS ROM
   runs headless. Decision pending in `01-architecture.md`, section 5.
   (Done the same day: `04-display.md`.)
2. **A disk.** The IDE channels answer "no drive". Needed: the ATA register model, the DBDMA engine for
   the IDE channel, interrupts 13 and 14, and block read and write callbacks in `GossamerHost`. Open
   Firmware does not read the IDE registers at all at start-up (it only resets the channels), and
   `boot ide0:0` without a drive ends in "DEFAULT CATCH!, code=FFFFFFF6" (a Forth division by zero)
   without touching them; what the real machine prints there is not known.
3. **Open Firmware's SCSI disk node on an empty bus.** `boot scsi/sd@0:0` arbitrates, selects, sees the
   timeout three times as it should, and then the failure path returns through one stack frame too many
   and Open Firmware executes data ("DEFAULT CATCH!, code=FFF00700"); `" scsi/sd@0" open-dev` leaves the
   stack one short the same way. Whether Open Firmware 2.0f1 does this on a real machine with no disk, or
   something in the model or the core leads it there, is not settled. The default boot path does not go
   this way, and the Mac OS ROM's SCSI Manager handles the same timeouts correctly.
4. **ADB beyond the keyboard under Open Firmware.** The mouse's data, the modifier register and the
   service-request path have not been exercised by a guest that shows the result; the extended mouse
   protocol (handler 4) is refused.
5. **The serial controller for Mac OS** (interrupts, DMA), **SWIM3, BMAC, sound**: idle cells, enough not
   to hang the ROM, nothing more.
6. **The kernel.** The sources compile freestanding for big-endian AArch64 with no undefined symbols but
   `memset` and `memcmp`; they are not yet in the kernel's build, and nothing paces machine time against
   real time.

## 7. Tests and tools

`make -C tools/ppchost` builds `build/ppchost/run_gossamer` beside the core's `test_cpu` and `run_rom`.
After this work `make -C tools/ppchost test VECTORS=<dir>` gives what it gave before: integer 5620 of 5620,
floating point 2032 of 2054 (the same 22).

```
run_gossamer ROM [-ram MiB] [-n INSTRUCTIONS] [-nvram FILE] [-of NAME=VALUE]... [-type TEXT] [-keys TEXT] ...
```

| Option | What |
|---|---|
| `-ram`, `-n` | RAM size in MB (64), instruction budget (1 000 000 000) |
| `-nvram FILE` | The NVRAM in FILE and the Cuda's PRAM in FILE.pram, loaded and saved |
| `-of NAME=VALUE` | Sets an Open Firmware configuration variable in the NVRAM before starting, as `setenv` would. The NVRAM must already hold Open Firmware's defaults: start once without it |
| `-type TEXT` | Lines for the serial port, each typed at a prompt (`\r` is return) |
| `-keys TEXT` | The same on the ADB keyboard; `-adb` attaches keyboard and mouse without typing |
| `-stdin` | Standard input is the serial port |
| `-x`, `-io` | Log every exception; log every access no device claimed, once an address |
| `-progress N`, `-regs`, `-peek ADDR` | A line every N instructions with the count, PC and MSR; with the registers; with a word of memory |
| `-stats` | At the end: exceptions by vector, device accesses by 4 KB page |
| `-watch ADDR`, `-watch-from N`, `-watch-count N` | Log the accesses to one page of device space |
| `-trace`, `-trace-from N` | Every instruction |
| `-dump ADDR LENGTH` | Memory at the end |
| `-ips N` | Instructions per microsecond |
| `-stop-on-loop` | Stop when the PC stays within 512 bytes for 200 000 000 instructions (it is always reported) |

Serial output goes to standard output as it comes; the machine's messages are prefixed `[machine]`, the
harness's `[host]`. The run ends with why it ended (budget used up, the CPU stopped and its reason, the
guest switched off, the same program exception recurring: a crashed guest) and the registers. A guest
restart resets the machine and goes on.

To see Open Firmware:

```
build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom -nvram nv.bin -n 100000000
build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom -nvram nv.bin -of 'auto-boot?=false' \
    -type 'dev / ls\r'
```

The kernel check, which every file under `emu68/src/ppcsys` must pass, is the freestanding big-endian
AArch64 compile with `-Wall -Wextra -Werror` followed by `nm -u`; 4 December 2026: thirteen objects,
undefined symbols `memset` and `memcmp` only.
