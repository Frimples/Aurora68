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

## 4. A pointer drawn by the card (7 December 2026)

**Why.** The owner's Pi 3 in the SE, with the translator, ran Mac OS 9.2.2 at the full rate (`08-speed.md`
section 17), yet the pointer on HDMI moved in jerks. The card had no hardware cursor, so Mac OS drew the pointer
into the frame buffer itself: every move changed rows, and every change made the Pi convert the whole picture
again. At 2560 x 1440 that is about 225 turns of the service loop, under 5 pictures a second.

**The card.** Version 2 of the registers adds a pointer of up to 32 x 32 pixels, a byte each: values 0 to 253
index the pointer's own 254 colours, 254 inverts the picture under it, 255 leaves it alone.

| Register | What |
|---|---|
| `0x60`, `0x64` | X and Y of the image's top left corner, signed (it may be partly off the picture) |
| `0x68` | visible |
| `0x6C` | width in bits 0-15, height in 16-31 |
| `0x70`, `0x74` | colour index, then 00RRGGBB words, the index moving on by one |
| `0x400` to `0x7FF` | the image, 32 rows of 32 bytes, four pixels to a word, the leftmost in the high byte |

Writing them sets no "picture changed" flag; `DisplayCard::cursor_moves` counts them instead. `gossamerCardMode`
copies the place into the `DisplayMode` (`card_cursor`, `cursor_x` ...), and `gossamerCardRow` draws the pointer
over each row where that mode says it is. So a host that takes the mode at the start of a picture draws the whole
picture with one place for the pointer, and every host (the Pi's HDMI, the SE's screen, the native application,
screenshots) shows it without knowing about it.

**The driver** (`mac/display_card/driver.c`), from Apple's *Designing PCI Cards and Drivers for Power Macintosh
Computers* (SetHardwareCursor and DrawHardwareCursor, control 22 and 23; SupportsHardwareCursor and
GetHardwareCursorDrawState, status 22 and 23; VSLPrepareCursorForHardwareCursor):

- It says it supports a hardware cursor when the card's version is 2 or more.
- SetHardwareCursor hands Mac OS's cursor to `VSLPrepareCursorForHardwareCursor` with a descriptor of 32 x 32,
  8 bits, 254 colours whose pixel values are their indexes, and the transparent and inverting encodings 255 and
  254. The image comes back in rows of `cursorWidth` bytes (Apple: "row bytes will equal cursorWidth times the
  pixel depth"); the driver copies them into the card's 32-byte rows and the colour table into the card's colours.
  A cursor it cannot take (too big, too many colours) makes it answer `controlErr`, and Mac OS draws that one itself.
  The place and visibility stay as they were.
- DrawHardwareCursor sets the place and visibility. Apple: "The client will have already accounted for the
  cursor's hot spot, so the csCursorX and csCursorY values are the x and y coordinates of the upper left corner of
  the cursor image", signed. It answers `controlErr` when the last SetHardwareCursor failed.
- After a mode change the pointer is hidden and the set state kept, as Apple asks.
- `VSLPrepareCursorForHardwareCursor` is a new import from VideoServicesLib (`glue.S`, `build.sh`). The loop that
  fills the colour encodings takes the table's address through a register: as a loop pointer gcc made it absolute,
  which PEF cannot relocate.

**The Pi** (`psmac_ppc_display.cpp`). When the picture has not changed but `cursor_moves` has, the service core
converts only the rows the pointer left and the rows it is on now, at most 60 times a second: 64 rows at most
instead of the whole picture. A change to the picture still converts the whole picture, at most 30 times a
second, with the pointer drawn where it was at the start. The heartbeat's display line counts both
("frames converted", "pointer moves"). With two cards the SE's card's pointer makes the SE's small picture
again. The SE's `pan` window follows the card's pointer as it followed the ATI's.

**Tested** (7 December 2026): `tools/ppchost/test_rage.cpp` `testCardCursor` (15 checks): a pointer with a colour,
an inverting and a clear pixel drawn where the mode says, clipped at the left and right edges, hidden when not
visible, the register writes not marking the picture changed. The driver builds and the card ROM is made again
with the same compiler that reproduces the committed one byte for byte. Not tried yet: Mac OS calling the driver
(no G3 ROM here); that is for the native application and the Pi. If Mac OS does not take the hardware cursor, it
draws the pointer itself as before.

## 5. Only the rows written, and the pointer's calls in the log (7 December 2026)

**Why.** The owner's next log with section 4's kernel: still jerky, "0 pointer moves" in every display line, and
18 to 26 whole pictures converted in each five-second heartbeat at 2560 x 1440 (8 and 16 bits): four or five
pictures a second. Mac OS had not taken the card's pointer, so it drew its own into the frame buffer, and every
change, the pointer's included, waited for the next whole picture.

**Pages written.** The machine already finds out that the guest wrote to the frame buffer through its write TLB
(a write entry for a page exists only after a write, and is taken out when looked at). `gossamerCardDirty` (and
`gossamerDisplayDirty` for the shown card) now also marks which 4 KB pages had such an entry, and says *whole*
when a register changed the picture (a mode, the palette) or a page is past what the caller keeps. The Pi's
machine core gathers them at 60 Hz into `written_pages`; the service core turns pages into rows (`mode.offset`,
`row_bytes`) and converts those rows, with the card pointer's old and new rows, in a *part pass*, at most 60 times
a second and before the rest of any whole picture in hand. A pointer drawn by Mac OS touches some 16 rows where
it was and 16 where it is: two or three turns instead of 225. Typing, menus and small redraws gain the same way.

A TLB entry put out by another page before the 60 Hz look takes its page's write with it, so whole pictures go
on as before (after any change, at most 30 a second, in whatever time the part passes leave) and put right any
row a part pass missed within a fifth of a second. With the ATI there are no pages; nothing changes there.

**Turns by time.** A turn of the service loop now converts rows for 300 microseconds (at least one row) instead
of 16384 pixels, and takes the Bluetooth UART's bytes after each row. The display line gives "part passes (rows)"
and "ms converting" a heartbeat, so a log shows where the service core's time went.

**The driver's word.** To learn why Mac OS did not take the card's pointer, the driver writes its pointer calls
to the card's log register (`0x54`, "card: the driver says"), the first four of each kind: `71` SupportsHardware
Cursor asked (low bit: yes), `72` VSLPrepareCursorForHardwareCursor's result (`72PWWHH`: P prepared, the width
and height it gave), `73` SetHardwareCursor's answer, `74` DrawHardwareCursor (`74S000V`: set, visible), `75` and
`76` a Control or Status code the driver does not know, `77` GetHardwareCursorDrawState.

**Tested** (7 December 2026): `tools/ppchost/test_rage.cpp` `testCardPages` (7 checks): the card's pages in two
TLB modes marked and taken out, another page left alone, nothing the second time, *whole* for a page past the
caller's and for a register's change. **Confirmed** on the owner's Pi 3 (8 December 2026, kernel `cff9aa8`, 2560 x
1440): the USB mouse "works really well now". Why Mac OS does not take the card's pointer is still open: the
driver's `71`-`77` lines in a log will say.
