# AuroraPPC: a display card of our own

The record of the display card that exists only in software, begun 5 December 2026. Why: the Beige G3's ATI
Rage and Apple's driver for it offer 640 x 480 to 1600 x 1200 in 8, 16 and 32 bits, 4:3 and 5:4 only. In a
Macintosh SE that means a 512 x 384 picture panned over a screen of 342 lines and 256 greys reduced to one bit
(`06-se.md` sections 3 and 13); on the owner's Dell UP2716D (2560 x 1440) it means a 4:3 picture scaled onto a
16:9 panel (`05-kernel.md` section 16). No extension can add a mode or a depth to a driver that has none: the
modes and depths are the card driver's. So the machine gets a second graphics card whose driver is ours.

## 1. The plan

| Part | What | Where |
|---|---|---|
| The card | A PCI device in one of the G3's slots: a frame buffer in Pi memory (BAR 0), a page of registers (BAR 1: the mode, the colour table, the vertical blank's interrupt), an expansion ROM (FCode). Little to emulate: the kernel reads the frame buffer as it reads the ATI's | `src/ppcsys/display_card.cpp` |
| Its ROM | FCode that Open Firmware runs when it probes the slot: the node's name, `device_type` "display", its `reg`, and the Mac OS driver as the property `driver,AAPL,MacOS,PowerPC`, which is how the Expansion Bus Manager finds a card's native driver | built by `tools/mac/fcode.py` from `mac/display_card/rom.fc` |
| The driver | A native display driver (`ndrv`, PEF): the Display Manager's control and status calls (the modes and depths it has, set mode, set entries of the colour table, gamma, blanking, the vertical blank's interrupt, the hardware cursor later). C, compiled by `powerpc-linux-gnu-gcc`, made a PEF container by `tools/mac/elf2pef.py` | `mac/display_card/` |
| The modes | 512 x 342 in 1 bit (the SE's screen, its own size), the HDMI monitor's native mode and its halves (from the EDID), and the usual 640 x 480 to 1280 x 1024; 1, 8, 16 and 32 bits | the kernel tells the card; the driver lists what the card has |
| The kernel | The SE's screen takes a 512 x 342, 1-bit frame as it is (no reduction, no panning); HDMI takes any mode at its own size | `psmac_ppc_display.cpp`, `psmac_ppc_se_screen.cpp` |

Licences: the Apple documents (Designing PCI Cards and Drivers for Power Macintosh Computers, Mac OS Runtime
Architectures for PEF, Inside Macintosh: Devices) and IEEE 1275 for FCode are the sources. The QEMU Mac drivers
(QemuMacDrivers, GPL) are not read for this. The tools are ours.

**Two screens.** Mac OS 9 takes several display cards and makes each a monitor of one desktop (the Monitors
control panel arranges them, the menu bar goes where the owner puts it). In an SE: the card drives the SE's
screen (512 x 342, 1 bit, the main screen) and the ATI keeps HDMI as the second monitor; later a second card
of our own replaces the ATI on HDMI with the monitor's native modes (the owner's wish, 5 December 2026). The
kernel sends each card's picture to its own screen.

## 2. Record

**5 December 2026: the card and its ROM.** `display_card.cpp`: vendor and device A68D (no real card's),
class 03 (display), slot 14 (device 14 of the bus; Open Firmware calls it B1), BAR 0 16 MB, BAR 1 4 KB, a 64 KB
ROM window; its registers in the processor's order (the driver is ours). `run_gossamer -card` puts it in;
`-card-rom FILE` gives it a ROM. Without a ROM Open Firmware enables the ROM window, finds no image and gives the
card no addresses. `tools/mac/mkcardrom.py` writes the ROM: the PCI ROM header (55 AA, the FCode's offset at 2,
the data structure's at 18h), "PCIR" (the card's vendor, device and class, code type 1, the last image) and the
FCode (start1, format 08, checksum, length; then `device-name`, `device-type`, `reg` with the configuration
space, BAR 0, BAR 1 and the ROM, each built with `my-space`, `encode-phys` and `encode-int`, and the driver as
`driver,AAPL,MacOS,PowerPC` when one is given, in 255-byte strings joined with `encode+`). Open Firmware reads
the header byte by byte, copies the image in words, runs it, and at its prompt (`-of auto-boot?=false`, the
console on the serial port without `-vram`): `/pci/AuroraPPC,display @E` with `name`, `device_type` display,
our `reg`, `AAPL,slot-name` B1, `AAPL,interrupts` 18 (24), and `assigned-addresses`: BAR 0 at 82000000, BAR 1 at
81800000, the ROM at 81810000. Memory decoding is left for Mac OS to turn on. Next: the driver (`ndrv`, PEF).

## 3. Two cards, and the cursor (5 December 2026)

**Two cards.** The machine holds two of the cards (`DisplayCard cards[2]`): the first in slot 14 (Open Firmware's
B1), the second in slot 13 (A1). Every function of `display_card.cpp` takes the card's index; Grackle routes
configuration cycles of either device to its card. In an SE (`mac.board=se`) the kernel attaches both: the first
offers only 512 x 342 in one bit and is the SE's own screen (`seCardService` in `psmac_ppc_display.cpp` makes the
SE's picture from it, 64 rows a turn), the second offers the HDMI monitor's mode first (the Dell UP2716D's
2560 x 1440 from `aurora68-display.txt`), its half, then the usual sizes, and goes to HDMI. `mac.display2=off`
(or `mac.hdmi=log`, `mac.console=hdmi`) leaves the second out. Mac OS makes them one desktop of two monitors;
the harness's `-card2` adds the second card, and `-shot` writes `NAME.card.ppm` and `NAME.card2.ppm`.

**The first real SE run: no pointer.** The SE reached the Finder on both screens, but neither the USB nor the
ADB mouse moved the pointer. The harness showed the same (`-mouse-at` with `-vram 0`): the ADB packets reached
Mac OS (Cuda autopolls with data), yet MTemp ($828), RawMouse and Mouse never changed, where under the ATI they
did. What was ruled out, in order: the cursor's pinning rectangle (CrsrPin was 0,0,342,512); the depth (the card
in colour behaved the same); the slot (the Name Registry gives the card `AAPL,slot-name` "B1"); the cursor's
state bytes ($8CC: visible, not busy, coupled).

**What it was.** Mac OS moves the cursor in the main screen's VBL tasks, which a native driver runs with
`VSLDoInterruptService`. The driver had no VBL at all at first; it now creates the service
(`VSLNewInterruptService`) and takes over the card's interrupt (the `driver-ist` member: 10 for slot B1, 9 for
A1; Mac OS's enabler then sets Heathrow's lines 24 and 23), and the card raises its line 60 times a second
(`TIMER_CARD_VBL`) until the handler acknowledges it at `REG_VBL_STATUS`. A Driver Services timer
(`SetInterruptTimer`) remains as the fallback when there is no interrupt. Even so the pointer stayed: about a
second into the start Mac OS sends `cscSetInterrupt` with `csMode` $FF (off) and never turns it back on, and the
driver had obeyed it. The driver now keeps calling the VBL service whatever `cscSetInterrupt` says; with that the
pointer follows the mouse (MTemp went from 15,15 to 215,361 in the harness), with one card and with two.
