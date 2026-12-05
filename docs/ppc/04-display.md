# AuroraPPC: the display

The Gossamer machine of `02-gossamer.md` had no screen: Open Firmware fell back to the serial port and the
Mac OS ROM ran headless. This is the record of giving it one on 4 December 2026: which way was taken and on
what evidence, what was built, what the ROM (79D68D63, Open Firmware 2.0f1) was seen to do with it, and
what is open.

Sources for the hardware: ATI's mach64 register definitions as they are publicly documented, DingusPPC's
`devices/video/atirage.*` and `atimach64defs.h` (GPL-3.0; read as documentation of register layouts and of
what Apple's drivers expect, nothing copied), and the ROM's own behaviour in the harness. No ROM contents
are kept in this repository; the screenshots in `docs/img/` are of the running machine.

## 1. Which way: the ROM has everything for the on-board ATI chip

`01-architecture.md` left two candidates: (A) enough of the Beige G3's on-board ATI 3D Rage II+ that the
ROM's own software drives it, or (B) a device of our own with FCode and a native driver that we would have
to write. **(A) is real for this ROM, and nothing on the Macintosh side is needed.** The evidence:

1. *In the ROM image.* The 4 MB ROM holds two `ndrv` resources in its resource list, named
   `ATY,mach64_3DU` and `ATY,RAGEIII`. They are PEF containers (`Joy!peff`): the first, about 68 KB at
   file offset 288140, describes itself as `Display_Video_ATI_mach64` for the device name
   `ATY,mach64_3DU`; the second, about 80 KB at 298BD0, as `Display_ATImach64_3DR3` for
   `ATY,mach64_3DUPro`. Both import `VideoServicesLib`, `PCILib`, `NameRegistryLib` and an `ATIUtils`
   library that is also in the ROM. Open Firmware's part of the ROM holds two built-in display packages
   with the properties `ATY,Fcode`, `ATY,Rom#`, `EDID`, `ATY,Flags`, `character-set`, `width`, `height`,
   `depth`, `linebytes`, models `ATY,GT-B` and `ATY,GT-C`. The `screen` alias is `/pci/ATY,mach64_3DU`.
2. *By running it.* The modelled chip has **no expansion ROM** (its ROM base address register reads 0), and
   with it at device 18 (hex 12) Open Firmware creates `/pci/ATY,mach64_3DU@12`, model `ATY,GT-B`,
   `ATY,Fcode` "1.49", `AAPL,interrupts` 16 (hex), opens it as its console and prints its banner on it;
   the Mac OS ROM then loads its driver, sets a mode and draws.
3. *Which identifiers.* Tried with the harness's `-rage-id`: vendor 1002 with device **4754** gives
   `ATY,mach64_3DU` (GT-B) and the first driver; **4750** gives `ATY,mach64_3DUPro` (GT-C) and the second
   driver, which also brings up the screen on this model; 4755, 4756, 4758, 5654 and 4742 get a generic
   `pci1002,6987` node and no display. The desktop's chip is 4754 and that is what the model is. The
   revision register and the chip identification register carry 9A, as DingusPPC documents for the GT-B.

Way (B) was therefore not started. (For the record of what it would have needed: FCode can be tokenised
by a script, but the `ndrv` is a PowerPC PEF binary and there is no Macintosh compiler here.)

## 2. Where it is

| File | What |
|---|---|
| `emu68/src/ppcsys/ati_rage.cpp` | The chip: PCI configuration, the three address ranges, the registers, the monitor's sense lines, frame timing and the vertical blanking interrupt, palette, hardware cursor, the drawing engine (section 8), and the host's functions |
| `emu68/include/emu68/ppc/gossamer.hpp` | `AtiRage` (in `Gossamer`), `DisplayMode`, `TIMER_RAGE_VBL`, `IRQ_RAGE`, `GossamerHost::display_frame`, the functions |
| `gossamer.cpp`, `grackle.cpp` | Small additions: the bus and the timer reach the chip; device 18's configuration space and PCI I/O space |
| `tools/ppchost/run_gossamer.cpp` | `-vram`, `-shot`, `-shot-every`, `-monitor`, `-mouse-at`, `-keys-at`, `-keys-gap`, `-rage-id`, `-trace-rage` |
| `tools/ppchost/test_rage.cpp` | The drawing engine without a guest (section 8) |

The rules are the machine's: no run-time library (`memcpy`, `memset`, `memcmp` only), nothing allocated, all
state in the struct, the video RAM is the host's buffer.

### The host's interface

```
gossamerInit(&machine, &host, ram, ram_size, rom);
gossamerAttachDisplay(&machine, vram, vram_size);          // 1, 2, 4 or 8 MB; without it: no video device
gossamerSetMonitor(&machine, sense, extended_sense);       // optional; before the guest's drivers start
...
DisplayMode mode;
if (gossamerDisplayChanged(&machine) && gossamerDisplayMode(&machine, &mode)) {
    for (y = 0; y < mode.height; y++) gossamerDisplayRow(&machine, &mode, y, pixels);   // 00RRGGBB
}
```

- `gossamerInit` is unchanged, so the kernel hook (`psmac_ppc.cpp`) builds as it was and has no display
  until it calls `gossamerAttachDisplay`.
- `DisplayMode`: width, height, depth (1, 4, 8, 16, 24 or 32 as the chip can be set; Apple's driver was
  only seen to set 8 so far), `row_bytes`, `offset` of the picture in the video RAM, `green_bits` (5 or 6
  for 16 bits), `blanked`, `cursor_visible`, `frame_microseconds`. `gossamerDisplayMode` is false while
  the guest has no mode that can be shown.
- The picture itself is `vram + mode.offset`, rows `row_bytes` apart, in the Macintosh's own pixel
  formats, and `gossamerDisplayPalette` is 256 entries of red, green, blue (8 bits each, whatever the
  DAC's width). A host can read these directly; `gossamerDisplayRow` converts one row to 00RRGGBB with
  the palette applied and the hardware cursor drawn in, and is what the harness's PPM is made of.
- `gossamerDisplayChanged` says whether the picture may have changed since the last call. Registers, the
  palette and the drawing engine set a flag; the guest's own drawing goes straight to the host's memory
  and is seen in the core's write translation cache, where a page is entered only by a write: entries
  for the video RAM are taken out again by the call, so the next write is noticed too. It costs a pass
  over 4096 entries. Seen working: at Open Firmware's idle prompt it stays false (no further
  `-shot-every` files after the prompt); under the Mac OS ROM's flashing question mark it was true at
  every sample taken (one every 1.5 s of machine time).
- The vertical blanking is a timed event of the machine (`TIMER_RAGE_VBL`): at the end of the displayed
  lines the chip's blanking bit and interrupt are raised and `GossamerHost::display_frame` is called (if
  set); `AtiRage::frame_count` counts. The period comes from the CRTC and the clock synthesiser as the
  guest programmed them (13.4 ms for the Mac OS ROM's 832x624, which is the 74.5 Hz of that mode), 60 Hz
  when they describe nothing plausible.

### What this offers for where it is going (not built)

- **HDMI.** The kernel can copy `vram + offset` to the Pi's frame buffer at each `display_frame` when
  `gossamerDisplayChanged` is true: an 8-bit mode through the palette, 16 and 32 bits by reordering
  bytes; `gossamerDisplayRow` does all of it and is fast enough to start with. The cursor is the chip's
  hardware cursor (Apple's driver uses it), so the copy must draw it in, as `gossamerDisplayRow` does.
- **The SE's 512x342 1-bit screen.** `gossamerSetMonitor(machine, 2, 0x21)` presents Apple's 12 inch RGB
  display, and the Mac OS ROM then sets **512x384** in 8 bits (seen, `docs/img/ppc-display-macos-512x384.png`):
  the SE's width exactly, 42 lines taller. The frame can then be reduced to 1 bit (threshold or
  dither through the palette) and either cropped to 342 lines following the cursor or squeezed 9:8
  vertically. Mac OS itself cannot be given 512x342 by this chip's driver; a 1-bit mode is not offered
  by it either (the chip's smallest is 4 bits). Not decided; `01-architecture.md` section 7.

## 3. The chip as modelled

**PCI.** Device 18 on bus 0: vendor 1002, device 4754, revision 9A, class 030000, subsystem 1002:6987,
interrupt pin A, no expansion ROM. Three ranges: 16 MB of memory (BAR0), 256 bytes of I/O (BAR1), 4 KB of
memory (BAR2). Inside the 16 MB aperture: the video RAM from 0 (meant for little-endian hosts), the two
register blocks in the last 2 KB below 8 MB (block 1 at 7FF800, block 0 at 7FFC00), and the video RAM
again from 8 MB (meant for big-endian hosts). The I/O range is the first 256 bytes of block 0. The ranges
exist only while the command register enables them and their addresses are inside PCI memory space
(80000000-FDFFFFFF) or I/O space, so the all-ones sizing probe maps nothing. Grackle's I/O space
(FE000000 up) now reaches the chip; the interrupt is Heathrow's source 22 (hex 16), as the device tree
says.

**Video RAM.** The host's buffer is entered into the core twice as ordinary memory (`MemoryRegion`), at
the aperture's base and 8 MB above it, so the guest's drawing has no device cost at all. One
simplification follows from it, the same DingusPPC makes: both copies hold the bytes exactly as the
guest writes them. The real chip's little-endian copy would show 16 and 32 bit pixels byte-swapped
relative to the big-endian one; Apple's software was only seen to use one aperture for pixels at a time,
in 8 bits, where there is no difference. The drawing engine and the cursor here follow the Macintosh's
order (a 16 or 32 bit pixel is big-endian in the video RAM).

**Registers.** Little-endian, 512 of 32 bits, reached through any of the three ranges with accesses of
1, 2 or 4 bytes. Modelled with behaviour: the CRTC (totals, displayed size, offset and pitch, pixel
width, enable, blank), the current line and the blanking bit (from machine time), the interrupt
register with its write-one-to-clear events, the clock synthesiser's 64 registers behind `CLOCK_CNTL`
(reference divider, feedback dividers, post dividers with the alternate ones of register 11), the DAC's
index, data and mask registers with the 6 or 8 bit width of `DAC_CNTL`, general I/O with the monitor
sense lines, the cursor registers, `GEN_TEST_CNTL`'s cursor enable, the identification register
(9A004754), the engine's status (always idle, queue always empty) and the engine registers that fill and
copy. Kept and read back without effect: sync positions and widths, `DSP_CONFIG`, `DSP_ON_OFF`,
`TIMER_CONFIG`, `MEM_BUF_CNTL`, `MEM_ADDR_CONFIG`, the overscan registers, `HW_DEBUG`, the scratch
registers, `BUS_CNTL`, `EXT_MEM_CNTL`, `MEM_CNTL`, `DAC_CNTL`'s other bits, `CUSTOM_MACRO_CNTL`,
`CONFIG_CNTL`, `CONFIG_STAT0`, the rest of the engine's registers, and in block 1 the multimedia port
(`MPP_CONFIG` to `MPP_DATA`, 4C0-4CC) and `TVO_CNTL` (500), through which the Mac OS driver looks for a
TV encoder that is not there. **Any other register is reported once for reads and once for writes**
(`rage: read of unmodelled register`, `rage: write to unmodelled register`) and still reads back what
was written.

**Memory size.** Both Open Firmware and the Mac OS driver find the size themselves, by writing sixteen
bytes just below 3 MB (Open Firmware) or just below 4 MB (the driver; both seen with 2 MB attached) and
reading them back; beyond the video RAM the model reads ones and drops writes. They then *write* `MEM_CNTL`'s size field: 1, 3, 7 and B
for 1, 2, 4 and 8 MB, which is this chip revision's encoding and what the model now resets it to.

**The monitor.** Apple's three sense lines on general I/O pins 8, 12 and 13: the plain code with no line
driven, and two bits of the extended code on the other two lines while one is driven low. Default: sense
6, extended 0B (multiple scan 17 inch). What the two guests chose for some monitors (2 MB, empty PRAM):

| Sense, extended | Monitor | Open Firmware | Mac OS ROM |
|---|---|---|---|
| 6, 0B | Multiple scan 17" (default) | 1024x768 | 832x624, 74.5 Hz |
| 6, 03 | Multiple scan 14" | 832x624 | 640x480, 66.6 Hz |
| 2, 21 | 12" RGB | 640x480 | 512x384, 60.2 Hz |
| 7, 17 | VGA | 1024x768 timing A7/325 | 640x480, 59.9 Hz |
| 0, 00 | 21" RGB | 1152x870 | 1152x870, 74.9 Hz |
| 7, 3F | nothing connected | not looked at | no mode: the CRTC is switched on for a moment and off again |

All in 8 bits. `ATY,TBSense` and `EDID` (DDC) are not modelled; neither guest needed them.

**Hardware cursor.** 64x64, two bits a pixel at `CUR_OFFSET`, two colours, transparent and complement,
with the position and the offsets. The Mac OS driver uses it (the arrow in the screenshots is it; the
harness's `-mouse-at` moves it). `gossamerDisplayRow` draws it.

**Drawing engine.** Rectangle fill from a colour register and screen-to-screen copy, written for 8, 16,
24 and 32 bits (tried in 8 only), both directions, with the scissors, the write mask and the sixteen mix functions. **No guest
has used it**: Open Firmware and the Mac OS ROM's driver draw into the video RAM themselves and only
read the engine's status (once each) and write `SRC_CNTL`. It was exercised only by hand, from Open
Firmware's Forth over the serial console (`docs/img/ppc-display-engine-test.png`: a red rectangle with a
green one in it, filled, then copied twice, once in each direction). Host data, patterns, monochrome
expansion, lines and colour compare are not modelled; an operation that needs them is not drawn and is
reported once (`rage: engine operation not drawn`). (Later the same day the installed Mac OS 9.2.1 put the
engine to work, and the rest was written: section 8.)

## 4. What the ROM was seen to do

`build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom -nvram nv.bin -vram 2 -shot s.ppm`, 64 MB,
NVRAM with Open Firmware's defaults, instruction counts from reset:

| Instruction | What |
|---|---|
| 56 340 000 | Open Firmware's probe of device 18: BAR1 gets I/O address 400 (FE000400) and the chip is initialised through I/O space: CRTC, `MEM_CNTL`, `EXT_MEM_CNTL`, the clock synthesiser (42 writes), bus control, and 72 reads and 40 writes of the general I/O register (the monitor sense). 640x480 is programmed, blanked |
| 130 700 000 | The CRTC is switched off again; at 135 800 000 I/O space is disabled |
| 143 000 000 | The console is opened on `screen`: BAR0 gets 82000000 (BAR2 is never assigned; the registers are used at 827FFC00). Memory is sized (section 3), the mode for the monitor is set (1024x768, 8 bits, pitch 1024, offset 0), the palette is loaded (54 writes to the DAC's registers), the screen is cleared to white and the banner drawn in black |
| 146 800 000 | The display is enabled. With `auto-boot?` false: the prompt, and the ADB keyboard is the input (`docs/img/ppc-display-open-firmware.png`) |
| about 148 000 000 | With `auto-boot?` true: the Mac OS ROM starts (it was at 61 000 000 without a display: Open Firmware's display set-up is the difference) |
| 255 500 000 | The Mac OS ROM's `ndrv` for `ATY,mach64_3DU` runs: identification and status registers, memory sizing, the monitor sense (48 reads, 36 writes) |
| 259 500 000 - 262 800 000 | The CRTC is off while the driver sets its mode: 832x624, 8 bits, pitch 832, picture at offset 540 of the video RAM (the cursor's data is below it, at 40), 8-bit DAC, the palette (2061 writes to the DAC's registers in the first 600 000 000 instructions), the clock synthesiser, the cursor's colours and position, the probe for a TV encoder |
| from then on | The vertical blanking interrupt is enabled (Heathrow's mask gains bit 22) and acknowledged every frame; the grey desktop pattern with rounded corners, the arrow, and in the middle the disk icon with the flashing question mark, about twice a second (`docs/img/ppc-display-macos-no-disk.png`) |

The screenshots, looked at:

- `ppc-display-open-firmware.png` (1024x768): white screen, black text at the top left: "Open Firmware,
  2.0f1", the three lines of instructions (BYE, BOOT, TTYA IO), "ok", then what `-keys` typed on the ADB
  keyboard: `3 4 + .` answered "7 ok", a `dev` with a misspelt path answered "can't find device", and
  `dev /pci ls` with the whole tree, ending in `/ATY,mach64_3DU@12`, and the prompt `0 >` with its
  cursor.
- `ppc-display-macos-no-disk.png` (832x624): the 50 % grey desktop pattern over the whole screen with
  the four rounded black corners, the black arrow cursor at the top left, and in the centre a floppy
  disk icon with a question mark in it. Successive shots alternate between the icon with and without
  the question mark.
- `ppc-display-macos-cursor.png`: the same after `-mouse-at 500000000 300 200`: the arrow is near the
  middle of the screen, just above the icon.
- `ppc-display-macos-512x384.png`: the same picture at 512x384 with `-monitor 2 21`.

## 5. What had to be found

The first complete build showed Open Firmware's banner and the Mac OS ROM's desktop on its first two
runs; the core needed no change and the other chips none. Found afterwards:

1. **The memory size field's encoding.** Read from the documentation of the older chips as 2 = 2 MB; the
   guests write 3 for 2 MB and 7 for 4 MB. Harmless, since they size the memory themselves, and
   corrected.
2. **The alternate post dividers.** The Mac OS driver's 832x624 came out at 25 Hz until register 11 of
   the clock synthesiser was taken into account (divide by 3); the documentation at hand says only the
   Rage Pro has it.
3. **Typing at Open Firmware's screen prompt.** The harness types `-keys` when it sees a prompt on the
   serial port; with the console on the screen it types by the clock instead (`-keys-at`, `-keys-gap`).

## 6. Open, in the order it stands in the way

1. **Depths other than 8 bits.** Nothing could ask for them without a System Folder (the Monitors control
   panel or a game). The 16 and 32 bit paths of `gossamerDisplayRow` and the assumption about byte order
   in the video RAM (section 3) are from the documentation only. 4 bits is converted; whether Apple's
   driver offers it is not known.
2. ~~**The drawing engine under Mac OS 9.2.2.**~~ Done for what Mac OS 9.2.1's ATI extensions were seen to
   use, at 8, 16 and 32 bits: section 8.
3. **In the kernel.** `psmac_ppc.cpp` does not attach a display yet: it needs 2 or 4 MB from the
   kernel's pool, `gossamerAttachDisplay`, and the copy to the Pi's frame buffer (section 2).
4. **The SE's screen**: the 512x384 mode exists; the reduction to 512x342 in 1 bit is to be decided
   and written.
5. **Smaller things.** DDC/EDID and `ATY,TBSense` are absent. The frame's phase is the machine's
   instruction clock, not the host's refresh. `CONFIG_STAT0` reads 0 (memory type and board straps);
   neither guest minded. BAR2 has not been used by any guest, so the 4 KB register aperture's layout
   (block 1, then block 0, repeated) is from the documentation only. The second driver (device 4750,
   `-rage-id 4750`) brings up the same screen and writes one register that is not modelled (704);
   that chip is not the desktop's and was not pursued.

## 7. Tests and tools

After this work: `make -C tools/ppchost` builds clean; the CPU vectors give what they gave (integer 5620
of 5620, floating point 2032 of 2054); the kernel check of `02-gossamer.md` section 7 passes for every
file in `emu68/src/ppcsys` including `ati_rage.cpp`, undefined symbols `memcmp`, `memcpy` and `memset`
only.

| Option | What |
|---|---|
| `-vram MiB` | Attach the display with 1, 2, 4 or 8 MB of video RAM |
| `-shot FILE.ppm` | Write the screen at the end (implies `-vram 2`); the line it prints gives the mode, where the picture is in the video RAM, whether the hardware cursor is on, the frame count and period |
| `-shot-every N` | Also every N instructions, as FILE-millions.ppm, when `gossamerDisplayChanged` says so |
| `-monitor SENSE EXT` | The monitor's sense codes, hexadecimal |
| `-keys TEXT`, `-keys-at N`, `-keys-gap N` | Type on the ADB keyboard at the screen console: from instruction N, with a pause after each return |
| `-mouse-at N DX DY` | Move the ADB mouse from instruction N on |
| `-rage-id HEX` | Another PCI device identifier, to see what the ROM accepts |
| `-trace-rage FROM TO` | Every write to the drawing engine's registers, every read of one (but the two status registers), and each operation with its registers, between instructions FROM and TO (section 8) |

The run ends with a line of the display's main registers and the clock synthesiser's first sixteen.

```
# Open Firmware on the screen, typing on the ADB keyboard
build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom -nvram nv.bin -of 'auto-boot?=false' \
    -vram 2 -n 700000000 -keys '3 4 + .\rdev /pci ls\r' -keys-at 200000000 -shot of.ppm
# The Mac OS ROM without a disk
build/ppchost/run_gossamer rom/original/PowerMacG3_79D68D63.rom -nvram nv.bin -of 'auto-boot?=true' \
    -vram 2 -n 600000000 -shot macos.ppm
sips -s format png macos.ppm --out macos.png
```

To see Open Firmware's device tree and the display node's properties as text, keep the console on the
serial port with a display attached: `-of output-device=ttya -of input-device=ttya -type 'dev
/pci/ATY,mach64_3DU .properties\r'`; `" screen" open-dev` then opens the display from there.

## 8. The drawing engine under Mac OS 9.2.1

4 December 2026 (night). Mac OS 9.2.1, installed on a hard disk image and started from it (`07-macos9.md`
section 7), loads ATI's acceleration extensions, and they draw nearly everything through the engine: after the
Setup Assistant was quit its alert had come up as an empty frame, closed windows left black rectangles and the
menu bar kept the assistant's menus (`07-macos9.md` section 8). The engine of section 3 had fills and copies only.

**How it was looked at.** The harness got `-trace-rage FROM TO`: every write to an engine register (block 0 from
`DST_OFF_PITCH` up, and block 1), every read of one except `FIFO_STAT` and `GUI_STAT`, and for each operation
its size, place and the registers that decide it (`rage: rectangle W x H at YX`, then `DP_SRC`, `DP_MIX`,
`DP_PIX_WIDTH`, `DST_CNTL`, `SRC_CNTL`, `PAT_CNTL`, the colours, `SRC_Y_X`, both offsets and pitches,
`CLR_CMP_CNTL`, the scissors and the write mask). Sessions were driven with `-control`: quit the assistant,
open Macintosh HD, pull down menus, Special > Erase Disk (the alert), the Applications folder, SimpleText with
typing, Command-W and its alert, the Control Strip's depth menu to 256 colours and to millions.

**What the extension used**, counted over three such sessions (thousands, 256 colours and millions; the counts
are of operations, by their registers):

| Operation | `DP_SRC` | `DP_MIX` | Other | Seen |
|---|---|---|---|---|
| Solid fill, foreground colour | 00000100 | 00070007 | | thousands of times, every depth |
| Solid fill from the background colour (the foreground's source is `DP_BKGD_CLR`) | 00000001 | 00070007 | | hundreds |
| Fast fill (block write) | 00000100 or 00000001 | 00070007 | `SRC_CNTL` 4040, after a 4x1 rectangle at 0, 0 with `SRC_CNTL` 2000 | hundreds |
| Inversion (selection, highlighting) | 00000100 | 00000003 (foreground NOT destination) | `DP_WRITE_MASK` 7FFF7FFF at 16 bits, 00FFFFFF at 32 | hundreds |
| Inversion through the 8x8 monochrome pattern (dotted outlines) | 00010100 | 00030000 | `PAT_CNTL` 1, `PAT_REG0/1` | a hundred or two |
| Colour image from the host (icons, the clock, a window's contents from an offscreen world, the screen behind a menu put back) | 00000200 | 00070007 | `HOST_CNTL` 2 | tens to a hundred |
| Monochrome expansion from the host, transparent background (the triangle of a hierarchical menu item) | 00020100 | 00070003 | `DP_PIX_WIDTH` host field 0 | a few |
| The desktop picture, tiled from video RAM | 00000300 | 00070007 | `SRC_CNTL` 3, `SRC_Y_X_START`, `SRC_HEIGHT1_WIDTH1`, `SRC_HEIGHT2_WIDTH2` | hundreds (16 and 8 bits) |
| Screen to screen copy (a window dragged) | 00000300 | 00070007 | | once per move |

Always left to right and top to bottom (`DST_CNTL` 3); never a line (`DST_BRES_*`), the colour compare (only
written as 0), a colour pattern, a monochrome source in video RAM, an arithmetic mix or 24 bits. Text is drawn
by the CPU into the frame buffer, not by the engine. The extension waits on `FIFO_STAT` before nearly every group
of writes and on `GUI_STAT` before host data; in block 1 it reads 424 and 450 and writes 454 (the overlay
scaler's control, the capture unit's configuration and its trigger: kept, no video here).

**What was written** (`ati_rage.cpp`, "The drawing engine"). One operation is a rectangle drawn a pixel at a time:
the monochrome bit (always 1, the 8x8 pattern, the host's data, or the source in video RAM) chooses the
foreground or the background, each with its source (`DP_FRGD_CLR`, `DP_BKGD_CLR`, the host's pixel, the source
rectangle's pixel, the colour pattern) and its mix (the sixteen logical ones; a mix of 3 leaves the destination,
which is the transparent background); then the colour compare may keep the destination (when it is true:
false, true, not equal, equal; on the destination or the source), the write mask chooses the bits, and the
scissors clip. Sources: straight, linear, or repeating across (`SRC_WIDTH1` from `SRC_X`, then `SRC_WIDTH2` from
`SRC_X_START`, `SRC_CNTL` bit 0) and down (the heights, bit 1). Operations started by writes to
`DST_HEIGHT_WIDTH`, `DST_X_WIDTH`, `DST_WIDTH` (unless its bit 31) and `DST_WIDTH_HEIGHT` (2EC); the aliases
`DST_Y_X` at 134 and `DST_X_Y` at 2E8; lines by Bresenham's method from `DST_BRES_LNTH` (and its alias at 144).
An operation with a host source draws nothing when it starts: the pixels come with the data written to any of
`HOST_DATA0` to 15, kept between writes in `AtiRage` (`host_*`), and what is written after the last pixel is
dropped. At 8, 16 and 32 bits; 4 and 24 bits are reported and not drawn.

**What had to be found**, in the order it was:

1. *The host's byte order.* The extension sets `HOST_CNTL` bit 1 (the host's data big-endian) and stores the
   pixels as they are in the Macintosh's memory. Taken as bytes in the order of their addresses, a 16 or 32 bit
   pixel most significant byte first, the leftmost pixel of a byte in its most significant bit (unless
   `DP_PIX_WIDTH` bit 24 says the least), the icons came out right; the first trace showed rows of 0x56B5,
   0x6F7B (greys 21,21,21 and 27,27,27 in 5-5-5) as the left edge of a scroll arrow. Rows follow each other
   without a gap (`HOST_CNTL` bit 0 starts each at a byte); the extension pads the last group of sixteen
   registers, so data after the operation's last pixel is normal. **With this the alert had its text and
   buttons and the menu bar was redrawn.**
2. *The desktop picture* is a 128 by 128 tile in video RAM beyond the screen, drawn with `SRC_CNTL` 3: first
   `SRC_WIDTH1` = 128 - `SRC_X` pixels, then 128 from `SRC_X_START` (0), and the same downwards. Taken without
   the second part the areas of closed windows stayed black; with it they are repainted with the picture.
3. *The screen behind a menu* is put back as a colour image from the host with the host's pixel width in
   `DP_PIX_WIDTH` left 0 (1 bit, which a colour cannot be): taken as the source's width, as the chips before the
   GT, without the field, take it. Before this the menu bar went black when a menu closed.
4. *The Finder quit when its File or View menu was pulled down* ("The application Finder has unexpectedly
   quit"). Both have an item with a submenu; the triangle is a monochrome expansion from the host, after which
   the trace showed thirty million words written to `HOST_DATA`: PowerPC code (7C0802A6 is `mflr r0`) and
   whatever else lay after the 22 bytes of the triangle, until the extension faulted. Its routine reads
   `GUI_STAT` and takes bits 16 to 23 as the number of free entries in the command queue (the same routine with
   another loop waits until there are as many as it needs); 0 made a count go round. `GUI_STAT` now reads 16
   free entries and the engine idle. The menus open, and the triangles are drawn.
5. *Short white marks at the left edge of the screen* (x 0 to 3, seen since the first desktop, `07-macos9.md`
   section 8): before every fast fill the extension draws a 4 by 1 rectangle at 0, Y with `SRC_CNTL` bit 13. On
   the GT that loads the memory's colour registers for the block write and puts nothing on the screen; the
   model now skips such an operation (the fill after it, `SRC_CNTL` 4040, is an ordinary fill here).
6. *A Finder window's contents 16 pixels to the right*, with a white strip and a black line at the left
   (compared with the same window drawn without the extension, `-rage-id 4750`, under which it does not
   accelerate). The data were the window's whole picture, but 16 pixels late. `-trace` showed why: the
   extension sends host data a cache block at a time, `dcbz` on `HOST_DATA0` (the aperture's page is mapped
   cacheable), eight words stored into the block with `stmw`, `dcbst` to push it to the chip, `sync`. On a 750
   the `dcbz` only establishes the block in the cache; the core has no cache and writes the 32 zero bytes
   through, eight words of black ahead of the image. A write to `HOST_DATA` made by a `dcbz` (the instruction at
   the core's PC) is now ignored. The proper place is the core's `dcbz`, which should not write to device
   memory a 750 would only have cached; `cpu.cpp` was not touched here (another engineer's work is in it).
   Later the same night the filter was taken out of the Rage model and the core's `dcbz` changed instead: it
   checks the store as before, and when the block is not memory (a device, found by `mmuHostPointer`) it sends
   nothing, since on a 750 those zeros would only have been in the cache.

**How it was checked.**

- `tools/ppchost/test_rage.cpp` (`make -C tools/ppchost test-rage`), new: the test plays the driver through the
  aperture's registers into a 64 by 64 surface and compares pixels: the status registers, fills at 8, 16 and 32
  bits, `DP_SRC` 1, the scissors' inclusive edges, all sixteen mixes, the write mask, copies over themselves to
  the right (drawn from the right), downwards (from the bottom) and up and left, the repeating tile, colour host
  data at 16 bits with padding and at 32 bits clipped on the left, monochrome host data packed and byte-aligned
  with a transparent background and least significant bit first, the monochrome and the 8x1 colour pattern,
  the colour compare, a line, and the `dcbz` (a real `dcbz` executed by the core in real mode on `HOST_DATA0`, then the data:
  checked to fail with the core's old `dcbz`). 42 of 42.
- The installed disk (`build/install/MacHD-installed.img`, a copy; `-ram 256 -fixed-clock`, 16 bits, 832x624),
  one `-control` session to 50 000 000 000 instructions, no `not drawn` report in the log:

![After the assistant quit](../img/ppc-macos9-hd-quit.png)

  At 10 521 000 000, after Command-Q and Return in the assistant's alert: the Finder is the application (its
  menus File, Edit, View, Window, Special, Help; the Application menu says Finder), the desktop picture of
  Finder faces is whole where the assistant's window was, the icons on the right, the Control Strip, no marks at
  the left edge.

![Macintosh HD](../img/ppc-macos9-hd-finder-window.png)

  At 14 598 000 000, after a double-click on Macintosh HD: its window, "4 items, 1.44 GB available", System
  Folder, Applications (Mac OS 9), Documents and Late Breaking News, placed as the unaccelerated window places
  them; the disk's icon on the desktop drawn as open.

![The File menu](../img/ppc-macos9-hd-file-menu.png)

  At 16 158 000 000, the File menu pulled down over the window: New Folder, Open, Print, Move To Trash, Close
  Window, Get Info and Label with their triangles, Duplicate, Make Alias, Add To Favorites, Put Away, Encrypt,
  Find, Search Internet, Show Original, Page Setup, Print Window, the unavailable ones grey, the separators.
  Released outside it, the window is repainted under where it was.

![An alert](../img/ppc-macos9-hd-dialog.png)

  At 23 994 000 000, Special > Erase Disk on the startup disk: the stop icon, "The disk "Macintosh HD" could not
  be erased, because it is the startup disk, which contains the active system software." and the OK button
  with its default ring; behind it the window inactive.

![SimpleText](../img/ppc-macos9-hd-simpletext.png)

  At 47 625 000 000, SimpleText opened from the Applications folder (typing "Simple", Command-O), two lines typed
  ("Hello from AuroraPPC. The quick brown fox jumps over the lazy dog." and "0123456789 []"; the harness's
  keyboard has no parentheses), then Command-W: "Save changes to the document "untitled" before closing?" with
  Don't Save, Cancel and Save. Return then gave the Save dialog (folder pop-up, the file list with icons,
  Eject, Desktop, New, Cancel, Save, the name field) in an earlier run of the same session.

![Millions of colours](../img/ppc-macos9-hd-millions.png)

  The File menu again after the Control Strip's depth menu set millions of colours (32 bits; the same session at
  256 colours gives the same menu and window).

- Also: Command-W on the Finder window repaints the desktop where it was; a window dragged by its title bar is
  drawn at its new place and the desktop repainted at the old one. The regressions: `test_disk` 195 of 195,
  `test_mesh` 192 with none failed, `test_cpu` integer 5620 with none failed and floating point 22 (the known
  ones), the ROM alone to the grey desktop with the question-mark disk, the CD alone to its Finder (58 504 blocks).

**Open.**

1. At 256 colours chosen while running, the desktop is a plain colour: the tile the system puts in video RAM is
   one colour (0x80) for the 128 bytes of each row, so the engine copies what it is given; why the system makes
   it so was not followed (started in 256 colours without the extension the picture is there).
2. Implemented from the documentation and checked only by `test_rage`, never seen used: lines (the error term
   rule and `DST_LAST_PEL`), the colour compare's sense, the colour patterns, a monochrome source in video
   RAM, the bit order of the 8x8 pattern (checkerboards look the same either way), `DST_WIDTH_HEIGHT`. The
   arithmetic mixes (16 and up) draw the source, reported once.
3. `GUI_STAT` never says busy, and every operation is finished inside the write that starts it; reads of the
   screen through the engine do not exist on this chip.
4. ~~The `dcbz` filter belongs in the core (finding 6).~~ Done the same night: the core's `dcbz` sends nothing
   to a device.
