/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The on-board video of the Power Macintosh G3 desktop: an ATI 3D Rage II+ (mach64 GT family), PCI
// device 18 on Grackle's bus, as far as the ROM's Open Firmware package and the Mac OS ROM's driver use
// it. Three base address registers: a 16 MB aperture (video RAM at 0 for little-endian hosts and again
// at 8 MB for big-endian ones, the registers in the last 2 KB below 8 MB), 256 bytes of I/O space with
// the first register block, and a 4 KB register aperture. The registers are little-endian.
//
// The video RAM is the host's buffer and is entered into the core as memory, so drawing costs nothing;
// it holds the bytes in the order the Macintosh writes them (a 16 or 32 bit pixel is big-endian), and
// the drawing engine and the cursor here follow that. docs/ppc/04-display.md has the record.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

#include "emu68/ppc/memory.hpp"

namespace Emu68::PPC {

namespace {

// PCI
constexpr uint32_t APERTURE_SIZE = 0x01000000;
constexpr uint32_t IO_SIZE = 0x100;
constexpr uint32_t REGISTER_APERTURE_SIZE = 0x1000;
constexpr uint32_t BIG_ENDIAN_OFFSET = 0x00800000;      // the second copy of the video RAM
constexpr uint32_t APERTURE_BLOCK_1 = 0x007FF800;       // register blocks inside the 16 MB aperture
constexpr uint32_t APERTURE_BLOCK_0 = 0x007FFC00;
constexpr uint32_t VRAM_APERTURE_LIMIT = 0x007FF000;
constexpr uint8_t COMMAND_IO = 0x01;
constexpr uint8_t COMMAND_MEMORY = 0x02;
constexpr uint16_t DEVICE_ID_GT = 0x4754;               // 3D Rage II+ ("GT")
constexpr uint8_t ASIC_GT_B = 0x9A;                     // the chip's revision, as the drivers read it

// Registers, as byte offsets: block 0 is 000-3FF, block 1 is 400-7FF
constexpr uint32_t CRTC_H_TOTAL_DISP = 0x000;
constexpr uint32_t CRTC_H_SYNC_STRT_WID = 0x004;
constexpr uint32_t CRTC_V_TOTAL_DISP = 0x008;
constexpr uint32_t CRTC_V_SYNC_STRT_WID = 0x00C;
constexpr uint32_t CRTC_VLINE_CRNT_VLINE = 0x010;
constexpr uint32_t CRTC_OFF_PITCH = 0x014;
constexpr uint32_t CRTC_INT_CNTL = 0x018;
constexpr uint32_t CRTC_GEN_CNTL = 0x01C;
constexpr uint32_t DSP_CONFIG = 0x020;
constexpr uint32_t DSP_ON_OFF = 0x024;
constexpr uint32_t TIMER_CONFIG = 0x028;
constexpr uint32_t MEM_BUF_CNTL = 0x02C;
constexpr uint32_t MEM_ADDR_CONFIG = 0x034;
constexpr uint32_t OVR_CLR = 0x040;
constexpr uint32_t OVR_WID_TOP_BOTTOM = 0x048;
constexpr uint32_t CUR_CLR0 = 0x060;
constexpr uint32_t CUR_CLR1 = 0x064;
constexpr uint32_t CUR_OFFSET = 0x068;
constexpr uint32_t CUR_HORZ_VERT_POSN = 0x06C;
constexpr uint32_t CUR_HORZ_VERT_OFF = 0x070;
constexpr uint32_t GP_IO = 0x078;
constexpr uint32_t HW_DEBUG = 0x07C;
constexpr uint32_t SCRATCH_REG0 = 0x080;
constexpr uint32_t SCRATCH_REG3 = 0x08C;
constexpr uint32_t CLOCK_CNTL = 0x090;
constexpr uint32_t BUS_CNTL = 0x0A0;
constexpr uint32_t EXT_MEM_CNTL = 0x0AC;
constexpr uint32_t MEM_CNTL = 0x0B0;
constexpr uint32_t DAC_REGS = 0x0C0;
constexpr uint32_t DAC_CNTL = 0x0C4;
constexpr uint32_t GEN_TEST_CNTL = 0x0D0;
constexpr uint32_t CUSTOM_MACRO_CNTL = 0x0D4;
constexpr uint32_t CONFIG_CNTL = 0x0DC;
constexpr uint32_t CONFIG_CHIP_ID = 0x0E0;
constexpr uint32_t CONFIG_STAT0 = 0x0E4;
constexpr uint32_t DST_OFF_PITCH = 0x100;
constexpr uint32_t DST_X = 0x104;
constexpr uint32_t DST_Y = 0x108;
constexpr uint32_t DST_Y_X = 0x10C;
constexpr uint32_t DST_WIDTH = 0x110;
constexpr uint32_t DST_HEIGHT = 0x114;
constexpr uint32_t DST_HEIGHT_WIDTH = 0x118;
constexpr uint32_t DST_X_WIDTH = 0x11C;
constexpr uint32_t DST_BRES_LNTH = 0x120;
constexpr uint32_t DST_BRES_ERR = 0x124;
constexpr uint32_t DST_BRES_INC = 0x128;
constexpr uint32_t DST_BRES_DEC = 0x12C;
constexpr uint32_t DST_CNTL = 0x130;
constexpr uint32_t DST_Y_X_ALIAS = 0x134;
constexpr uint32_t DST_BRES_LNTH_ALIAS = 0x144;
constexpr uint32_t SRC_OFF_PITCH = 0x180;
constexpr uint32_t SRC_X = 0x184;
constexpr uint32_t SRC_Y = 0x188;
constexpr uint32_t SRC_Y_X = 0x18C;
constexpr uint32_t SRC_WIDTH1 = 0x190;
constexpr uint32_t SRC_HEIGHT1 = 0x194;
constexpr uint32_t SRC_HEIGHT1_WIDTH1 = 0x198;
constexpr uint32_t SRC_X_START = 0x19C;
constexpr uint32_t SRC_Y_START = 0x1A0;
constexpr uint32_t SRC_Y_X_START = 0x1A4;
constexpr uint32_t SRC_WIDTH2 = 0x1A8;
constexpr uint32_t SRC_HEIGHT2 = 0x1AC;
constexpr uint32_t SRC_HEIGHT2_WIDTH2 = 0x1B0;
constexpr uint32_t SRC_CNTL = 0x1B4;
constexpr uint32_t HOST_DATA_FIRST = 0x200;
constexpr uint32_t HOST_DATA_LAST = 0x23C;
constexpr uint32_t HOST_CNTL = 0x240;
constexpr uint32_t PAT_REG0 = 0x280;
constexpr uint32_t PAT_REG1 = 0x284;
constexpr uint32_t PAT_CNTL = 0x288;
constexpr uint32_t SC_LEFT = 0x2A0;
constexpr uint32_t SC_RIGHT = 0x2A4;
constexpr uint32_t SC_LEFT_RIGHT = 0x2A8;
constexpr uint32_t SC_TOP = 0x2AC;
constexpr uint32_t SC_BOTTOM = 0x2B0;
constexpr uint32_t SC_TOP_BOTTOM = 0x2B4;
constexpr uint32_t DP_BKGD_CLR = 0x2C0;
constexpr uint32_t DP_FRGD_CLR = 0x2C4;
constexpr uint32_t DP_WRITE_MASK = 0x2C8;
constexpr uint32_t DP_PIX_WIDTH = 0x2D0;
constexpr uint32_t DP_MIX = 0x2D4;
constexpr uint32_t DP_SRC = 0x2D8;
constexpr uint32_t DST_X_Y = 0x2E8;
constexpr uint32_t DST_WIDTH_HEIGHT = 0x2EC;
constexpr uint32_t CLR_CMP_CLR = 0x300;
constexpr uint32_t CLR_CMP_MASK = 0x304;
constexpr uint32_t CLR_CMP_CNTL = 0x308;
constexpr uint32_t FIFO_STAT = 0x310;
constexpr uint32_t GUI_TRAJ_CNTL = 0x330;
constexpr uint32_t GUI_STAT = 0x338;
// Block 1: the multimedia peripheral port and the TV output control, which the Mac OS driver probes for
// a TV encoder; nothing is on the port
constexpr uint32_t OVERLAY_FIRST = 0x400;              // the video overlay, the scaler and the capture unit
constexpr uint32_t OVERLAY_LAST = 0x4BC;                // (the ATI extensions set some of them up; no video here)
constexpr uint32_t MPP_CONFIG = 0x4C0;
constexpr uint32_t MPP_DATA = 0x4CC;
constexpr uint32_t TVO_CNTL = 0x500;

// GUI_STAT: the free entries of the command queue, bits 16 to 23
constexpr uint32_t GUI_FIFO_FREE = 16u << 16;

// CRTC_INT_CNTL
constexpr uint32_t INT_VBLANK = 0x01;                   // the level: 1 during vertical blanking
constexpr uint32_t INT_VBLANK_ENABLE = 0x02;
constexpr uint32_t INT_VBLANK_EVENT = 0x04;             // written as 1 to acknowledge
constexpr uint32_t INT_VLINE_ENABLE = 0x08;
constexpr uint32_t INT_VLINE_EVENT = 0x10;
constexpr uint32_t INT_READ_ONLY = 0x61;
constexpr uint32_t INT_EVENTS = 0x05000414;             // every acknowledge bit of the register

// CRTC_GEN_CNTL
constexpr uint32_t CRTC_DISPLAY_DISABLE = 0x00000040;
constexpr uint32_t CRTC_EXTENDED = 0x01000000;
constexpr uint32_t CRTC_ENABLE = 0x02000000;

constexpr uint32_t GEN_CURSOR_ENABLE = 0x80;
constexpr uint32_t DAC_8BIT = 0x100;
constexpr uint32_t CLOCK_STROBE = 0x40;
constexpr uint32_t PLL_WRITE_ENABLE = 0x200;
constexpr int PLL_REFERENCE_DIVIDER = 2;
constexpr int PLL_POST_DIVIDER = 6;
constexpr int PLL_FEEDBACK_DIVIDER = 7;                 // four of them, one per clock
constexpr uint64_t REFERENCE_HZ = 14318180;
constexpr int PLL_EXTENDED = 11;                        // bits 4-7: the alternate post dividers, one bit per clock
constexpr uint8_t POST_DIVIDERS[8] = {1, 2, 4, 8, 3, 5, 6, 12};

// GP_IO: the three monitor sense lines are general I/O pins 8, 12 and 13, with direction bits 16 up
constexpr int SENSE_PINS[3] = {8, 12, 13};
// The monitor unless the host says otherwise: an Apple multiple scan 17 inch display (640x480, 832x624,
// 1024x768), sense 6, extended sense 0B
constexpr uint8_t DEFAULT_SENSE = 6;
constexpr uint8_t DEFAULT_EXTENDED_SENSE = 0x0B;

// Bits per pixel by the pixel width code of CRTC_GEN_CNTL and DP_PIX_WIDTH
constexpr uint8_t PIXEL_BITS[8] = {1, 4, 8, 16, 16, 24, 32, 0};
constexpr uint32_t PIXEL_WIDTH_555 = 3;

constexpr uint32_t DEFAULT_FRAME_MICROSECONDS = 16667;
constexpr uint32_t DEFAULT_BLANK_MICROSECONDS = 1400;

constexpr int CURSOR_SIZE = 64;

uint32_t field(uint32_t value, int position, int width)
{
    return (value >> position) & ((1u << width) - 1);
}

uint32_t* reg(AtiRage* rage, uint32_t offset)
{
    return &rage->regs[(offset & 0x7FF) >> 2];
}

uint32_t regValue(const AtiRage* rage, uint32_t offset)
{
    return rage->regs[(offset & 0x7FF) >> 2];
}

// ---- The monitor ----

// The levels of the three sense lines, given which of them the chip drives and to what. A line the
// monitor does not hold low is pulled up; pulling one line low shows, on the other two, two bits of the
// extended code (line 2 low: bits 5 and 4 on lines 1 and 0; line 1: bits 3 and 2 on lines 2 and 0;
// line 0: bits 1 and 0 on lines 2 and 1).
uint32_t senseLines(const AtiRage* rage, uint32_t driven, uint32_t levels)
{
    const uint32_t extended = rage->monitor_extended_sense;
    uint32_t lines = rage->monitor_sense;
    if ((driven & 4) && !(levels & 4)) {
        lines &= 4 | ((extended >> 4) & 3);
    }
    if ((driven & 2) && !(levels & 2)) {
        lines &= 2 | ((extended >> 1) & 4) | ((extended >> 2) & 1);
    }
    if ((driven & 1) && !(levels & 1)) {
        lines &= 1 | ((extended << 1) & 6);
    }
    return (lines & ~driven) | (levels & driven);
}

uint32_t generalIoRead(const AtiRage* rage)
{
    const uint32_t value = regValue(rage, GP_IO);
    uint32_t driven = 0;
    uint32_t levels = 0;
    for (int line = 0; line < 3; line++) {
        driven |= ((value >> (SENSE_PINS[line] + 16)) & 1) << line;
        levels |= ((value >> SENSE_PINS[line]) & 1) << line;
    }
    const uint32_t lines = senseLines(rage, driven, levels);
    // Pins that are inputs and have nothing on them read high
    uint32_t result = (value & 0xFFFF0000) | (value & (value >> 16) & 0xFFFF) | (~(value >> 16) & 0x3FFF);
    for (int line = 0; line < 3; line++) {
        result = (result & ~(1u << SENSE_PINS[line])) | (((lines >> line) & 1) << SENSE_PINS[line]);
    }
    return result;
}

// ---- Timing and the vertical blanking interrupt ----

uint32_t verticalTotal(const AtiRage* rage)
{
    return field(regValue(rage, CRTC_V_TOTAL_DISP), 0, 11) + 1;
}

uint32_t verticalDisplayed(const AtiRage* rage)
{
    return field(regValue(rage, CRTC_V_TOTAL_DISP), 16, 11) + 1;
}

bool crtcRunning(const AtiRage* rage)
{
    const uint32_t control = regValue(rage, CRTC_GEN_CNTL);
    return (control & CRTC_ENABLE) && (control & CRTC_EXTENDED) && verticalTotal(rage) > verticalDisplayed(rage);
}

// The frame's length and the part of it that is vertical blanking, from the CRTC and the clock
// synthesiser when they describe a plausible display and as 60 Hz otherwise
void frameTimes(AtiRage* rage)
{
    rage->frame_microseconds = DEFAULT_FRAME_MICROSECONDS;
    rage->blank_microseconds = DEFAULT_BLANK_MICROSECONDS;
    if (!crtcRunning(rage)) {
        return;
    }
    const uint32_t clock = regValue(rage, CLOCK_CNTL) & 3;
    const uint64_t feedback = rage->pll[PLL_FEEDBACK_DIVIDER + clock];
    const uint32_t post = ((rage->pll[PLL_EXTENDED] >> (clock + 2)) & 4) |
                          ((rage->pll[PLL_POST_DIVIDER] >> (clock * 2)) & 3);
    const uint64_t divider = (uint64_t)rage->pll[PLL_REFERENCE_DIVIDER] * POST_DIVIDERS[post];
    const uint64_t horizontal_total = (field(regValue(rage, CRTC_H_TOTAL_DISP), 0, 9) + 1) * 8;
    const uint64_t vertical_total = verticalTotal(rage);
    if (feedback == 0 || divider == 0) {
        return;
    }
    const uint64_t pixel_hz = 2 * REFERENCE_HZ * feedback / divider;
    const uint64_t frame = pixel_hz != 0 ? horizontal_total * vertical_total * 1000000 / pixel_hz : 0;
    if (frame < 8000 || frame > 42000) {
        return;     // not between 24 and 125 Hz
    }
    rage->frame_microseconds = (uint32_t)frame;
    rage->blank_microseconds = (uint32_t)(frame * (vertical_total - verticalDisplayed(rage)) / vertical_total);
    if (rage->blank_microseconds == 0) {
        rage->blank_microseconds = 1;
    }
}

void updateInterrupt(Gossamer* machine)
{
    AtiRage* rage = &machine->rage;
    const uint32_t control = regValue(rage, CRTC_INT_CNTL);
    const bool level = ((control & INT_VBLANK_ENABLE) && (control & INT_VBLANK_EVENT)) ||
                       ((control & INT_VLINE_ENABLE) && (control & INT_VLINE_EVENT));
    if (level != rage->irq) {
        rage->irq = level;
        heathrowSetIrq(machine, IRQ_RAGE, level);
    }
}

// The line the beam is on: 0 is the first displayed line, blanking is the last lines of the frame
uint32_t currentLine(const Gossamer* machine)
{
    const AtiRage* rage = &machine->rage;
    const uint32_t total = verticalTotal(rage);
    const uint32_t displayed = verticalDisplayed(rage) < total ? verticalDisplayed(rage) : total - 1;
    const uint64_t elapsed = machine->cpu.insn_count - rage->phase_started;
    if (rage->in_blank) {
        const uint64_t length = microseconds(machine, rage->blank_microseconds);
        const uint64_t line = displayed + elapsed * (total - displayed) / (length != 0 ? length : 1);
        return (uint32_t)(line < total ? line : total - 1);
    }
    const uint64_t length = microseconds(machine, rage->frame_microseconds - rage->blank_microseconds);
    const uint64_t line = elapsed * displayed / (length != 0 ? length : 1);
    return (uint32_t)(line < displayed ? line : displayed - 1);
}

// ---- The palette ----

void dacWrite(AtiRage* rage, int which, uint8_t value)
{
    switch (which) {
        case 0:
            rage->dac_write_index = value;
            rage->dac_component = 0;
            break;
        case 1:
            // Six bits a component unless the DAC has been switched to eight
            rage->dac_latch[rage->dac_component] =
                (regValue(rage, DAC_CNTL) & DAC_8BIT) ? value : (uint8_t)((value << 2) | ((value >> 4) & 3));
            if (++rage->dac_component == 3) {
                rage->dac_component = 0;
                memcpy(rage->palette[rage->dac_write_index], rage->dac_latch, 3);
                rage->dac_write_index++;
                rage->changed = true;
            }
            break;
        case 2:
            rage->dac_mask = value;
            break;
        default:
            rage->dac_read_index = value;
            rage->dac_component = 0;
            break;
    }
}

uint8_t dacRead(AtiRage* rage, int which)
{
    switch (which) {
        case 0:
            return rage->dac_write_index;
        case 1: {
            uint8_t value = rage->palette[rage->dac_read_index][rage->dac_component];
            if (!(regValue(rage, DAC_CNTL) & DAC_8BIT)) {
                value >>= 2;
            }
            if (++rage->dac_component == 3) {
                rage->dac_component = 0;
                rage->dac_read_index++;
            }
            return value;
        }
        case 2:
            return rage->dac_mask;
        default:
            return rage->dac_read_index;
    }
}

// ---- The drawing engine ----
//
// An operation is a rectangle (or a line) drawn a pixel at a time. For each pixel a monochrome bit chooses the
// foreground or the background: each has a source (a colour register, the host's data, the source rectangle or
// the pattern) and a mix with the destination. The colour compare can then leave the pixel alone, the write
// mask chooses the bits written, and nothing is drawn outside the scissors. docs/ppc/04-display.md section 8.

// DP_SRC: the colour sources of the foreground and the background, and the source of the monochrome bit
constexpr uint32_t SOURCE_BACKGROUND = 0;
constexpr uint32_t SOURCE_FOREGROUND = 1;
constexpr uint32_t SOURCE_HOST = 2;
constexpr uint32_t SOURCE_BLIT = 3;
constexpr uint32_t SOURCE_PATTERN = 4;
constexpr uint32_t MONO_ALWAYS = 0;
constexpr uint32_t MONO_PATTERN = 1;
constexpr uint32_t MONO_HOST = 2;
constexpr uint32_t MONO_BLIT = 3;

// DST_CNTL
constexpr uint32_t DST_X_LEFT_TO_RIGHT = 0x01;
constexpr uint32_t DST_Y_TOP_TO_BOTTOM = 0x02;
constexpr uint32_t DST_Y_MAJOR = 0x04;
constexpr uint32_t DST_LAST_PEL = 0x20;
constexpr uint32_t DST_24_BIT = 0x80;
// SRC_CNTL
constexpr uint32_t SRC_PATTERN_ENABLE = 0x01;           // the source repeats across: SRC_WIDTH1, then SRC_WIDTH2
constexpr uint32_t SRC_PATTERN_ROTATE = 0x02;           // and down: SRC_HEIGHT1, then SRC_HEIGHT2
constexpr uint32_t SRC_LINEAR = 0x04;
// The GT's block write: an operation with this bit loads the memory's colour registers (the extension does it with a
// 4 by 1 rectangle at 0, 0 before each fast fill) and draws nothing; the fill that follows (bits 6 and 14) is an
// ordinary fill here
constexpr uint32_t SRC_COLOUR_REGISTER_WRITE = 0x2000;
// PAT_CNTL
constexpr uint32_t PAT_MONO = 0x01;
constexpr uint32_t PAT_COLOUR_4X2 = 0x02;
constexpr uint32_t PAT_COLOUR_8X1 = 0x04;
// HOST_CNTL
constexpr uint32_t HOST_BYTE_ALIGN = 0x01;
// DP_PIX_WIDTH
constexpr uint32_t BYTE_ORDER_LSB_FIRST = 0x01000000;   // the leftmost pixel of a byte in its least significant bit
// CLR_CMP_CNTL: the functions; the pixel is left alone when the comparison is true
constexpr uint32_t COMPARE_FALSE = 0;
constexpr uint32_t COMPARE_TRUE = 1;
constexpr uint32_t COMPARE_NOT_EQUAL = 4;
constexpr uint32_t COMPARE_EQUAL = 5;
constexpr uint32_t COMPARE_SOURCE = 0x01000000;         // compare the source pixel, not the destination

struct Surface {
    uint8_t* base;
    uint32_t size;                    // bytes from base to the end of the video RAM
    uint32_t pitch;                   // pixels
    uint32_t bits;                    // per pixel: 1, 8, 16 or 32
};

// The registers of one operation, read once when it starts and again for each piece of host data
struct Engine {
    Surface destination;
    Surface source;
    uint32_t pixel_mask;              // the bits of a destination pixel
    uint32_t foreground_source;
    uint32_t background_source;
    uint32_t mono_source;
    uint32_t foreground_mix;
    uint32_t background_mix;
    uint32_t foreground_colour;
    uint32_t background_colour;
    uint32_t write_mask;
    int left;
    int right;
    int top;
    int bottom;
    uint32_t compare_function;
    uint32_t compare_colour;
    uint32_t compare_mask;
    bool compare_source;
    uint32_t pattern_control;
    uint8_t pattern[8];               // PAT_REG0 then PAT_REG1, each from its least significant byte
    uint32_t source_control;
    // A repeating source (a tile): the first SRC_WIDTH1 pixels from SRC_X, then SRC_WIDTH2 pixels from
    // SRC_X_START again and again; the same downwards with the heights
    int source_width1;
    int source_width2;
    int source_height1;
    int source_height2;
    int source_x_start;
    int source_y_start;
    uint32_t host_bits;               // per pixel of host data
    bool lsb_first;
};

bool surface(AtiRage* rage, uint32_t off_pitch, uint32_t bits, Surface* result)
{
    const uint32_t offset = field(off_pitch, 0, 20) * 8;
    if (offset >= rage->vram_size) {
        return false;
    }
    result->base = rage->vram + offset;
    result->size = rage->vram_size - offset;
    result->pitch = field(off_pitch, 22, 10) * 8;
    result->bits = bits;
    return true;
}

// A pixel of 8, 16 or 32 bits is stored as the Macintosh writes it, most significant byte first; a 1-bit
// surface (a monochrome source) has its leftmost pixel in the most significant bit of a byte
uint32_t pixelRead(const Surface* where, int x, int y)
{
    const int64_t index = (int64_t)y * where->pitch + x;
    if (where->bits == 1) {
        if (index < 0 || (uint64_t)index / 8 >= where->size) {
            return 0;
        }
        return (where->base[index / 8] >> (7 - (index & 7))) & 1;
    }
    const uint32_t bytes = where->bits / 8;
    const int64_t at = index * bytes;
    if (at < 0 || (uint64_t)at + bytes > where->size) {
        return 0;
    }
    uint32_t value = 0;
    for (uint32_t i = 0; i < bytes; i++) {
        value = (value << 8) | where->base[at + i];
    }
    return value;
}

void pixelWrite(const Surface* where, int x, int y, uint32_t value)
{
    const uint32_t bytes = where->bits / 8;
    const int64_t at = ((int64_t)y * where->pitch + x) * bytes;
    if (at < 0 || (uint64_t)at + bytes > where->size) {
        return;
    }
    for (uint32_t i = 0; i < bytes; i++) {
        where->base[at + i] = (uint8_t)(value >> ((bytes - 1 - i) * 8));
    }
}

// The sixteen logical mixes of DP_MIX; the arithmetic ones (16 and up) are not used by Mac OS's drivers as far as
// seen, and draw the source
uint32_t mix(uint32_t function, uint32_t source, uint32_t destination)
{
    switch (function) {
        case 0: return ~destination;
        case 1: return 0;
        case 2: return 0xFFFFFFFF;
        case 3: return destination;
        case 4: return ~source;
        case 5: return destination ^ source;
        case 6: return ~(destination ^ source);
        case 7: return source;
        case 8: return ~destination | ~source;
        case 9: return destination | ~source;
        case 10: return ~destination | source;
        case 11: return destination | source;
        case 12: return destination & source;
        case 13: return ~destination & source;
        case 14: return destination & ~source;
        case 15: return ~destination & ~source;
        default: return source;
    }
}

void engineReport(Gossamer* machine, const char* text, uint32_t a, uint32_t b, uint32_t c)
{
    AtiRage* rage = &machine->rage;
    if (!rage->engine_reported || rage->engine_trace) {
        rage->engine_reported = true;
        machineLog(machine, text, a, b, c);
    }
}

// The engine's registers for the next operation; false (and reported) for what is not modelled
bool engineSetUp(Gossamer* machine, Engine* engine)
{
    AtiRage* rage = &machine->rage;
    memset(engine, 0, sizeof(*engine));         // an unused source stays empty: its pixels read as 0
    const uint32_t pixel_width = regValue(rage, DP_PIX_WIDTH);
    const uint32_t select = regValue(rage, DP_SRC);
    const uint32_t mixes = regValue(rage, DP_MIX);
    const uint32_t destination_bits = PIXEL_BITS[field(pixel_width, 0, 3)];
    const uint32_t source_bits = PIXEL_BITS[field(pixel_width, 8, 3)];
    const uint32_t host_bits = PIXEL_BITS[field(pixel_width, 16, 3)];
    engine->foreground_source = field(select, 8, 3);
    engine->background_source = field(select, 0, 3);
    engine->mono_source = field(select, 16, 2);
    engine->foreground_mix = field(mixes, 16, 5);
    engine->background_mix = field(mixes, 0, 5);
    const bool uses_blit = engine->mono_source == MONO_BLIT || engine->foreground_source == SOURCE_BLIT ||
                           (engine->background_source == SOURCE_BLIT && engine->mono_source != MONO_ALWAYS);
    const bool depth_ok = destination_bits == 8 || destination_bits == 16 || destination_bits == 32;
    const bool source_ok = !uses_blit || (engine->mono_source == MONO_BLIT ? source_bits == 1 || source_bits ==
                           destination_bits : source_bits == destination_bits);
    const bool sources_ok = engine->foreground_source <= SOURCE_PATTERN && engine->background_source <= SOURCE_PATTERN;
    if (!depth_ok || !source_ok || !sources_ok || (regValue(rage, DST_CNTL) & DST_24_BIT) ||
        !surface(rage, regValue(rage, DST_OFF_PITCH), destination_bits, &engine->destination) ||
        (!surface(rage, regValue(rage, SRC_OFF_PITCH), source_bits, &engine->source) && uses_blit)) {
        engineReport(machine, "rage: engine operation not drawn: DP_SRC % DP_PIX_WIDTH % DST_CNTL %", select,
                     pixel_width, regValue(rage, DST_CNTL));
        return false;
    }
    if (engine->foreground_mix > 15 || engine->background_mix > 15) {
        engineReport(machine, "rage: arithmetic mix drawn as a copy: DP_MIX %", mixes, 0, 0);
    }
    engine->pixel_mask = destination_bits == 32 ? 0xFFFFFFFF : (1u << destination_bits) - 1;
    engine->foreground_colour = regValue(rage, DP_FRGD_CLR) & engine->pixel_mask;
    engine->background_colour = regValue(rage, DP_BKGD_CLR) & engine->pixel_mask;
    engine->write_mask = regValue(rage, DP_WRITE_MASK);
    engine->left = (int)field(regValue(rage, SC_LEFT), 0, 14);
    engine->right = (int)field(regValue(rage, SC_RIGHT), 0, 14);
    engine->top = (int)field(regValue(rage, SC_TOP), 0, 15);
    engine->bottom = (int)field(regValue(rage, SC_BOTTOM), 0, 15);
    const uint32_t compare = regValue(rage, CLR_CMP_CNTL);
    engine->compare_function = field(compare, 0, 3);
    engine->compare_source = (compare & COMPARE_SOURCE) != 0;
    engine->compare_colour = regValue(rage, CLR_CMP_CLR);
    engine->compare_mask = regValue(rage, CLR_CMP_MASK);
    engine->pattern_control = regValue(rage, PAT_CNTL);
    for (int i = 0; i < 4; i++) {
        engine->pattern[i] = (uint8_t)(regValue(rage, PAT_REG0) >> (i * 8));
        engine->pattern[i + 4] = (uint8_t)(regValue(rage, PAT_REG1) >> (i * 8));
    }
    engine->source_control = regValue(rage, SRC_CNTL);
    engine->source_width1 = (int)field(regValue(rage, SRC_WIDTH1), 0, 14);
    engine->source_width2 = (int)field(regValue(rage, SRC_WIDTH2), 0, 14);
    engine->source_height1 = (int)field(regValue(rage, SRC_HEIGHT1), 0, 15);
    engine->source_height2 = (int)field(regValue(rage, SRC_HEIGHT2), 0, 15);
    engine->source_x_start = (int)field(regValue(rage, SRC_X_START), 0, 14);
    engine->source_y_start = (int)field(regValue(rage, SRC_Y_START), 0, 15);
    // Colour from the host in the host's width; the extension leaves that field 0 (1 bit, which cannot be a
    // colour) when it restores the screen behind a menu, and the pixels are then of the source's width, which is
    // how the chips before the GT, without the field, take them
    engine->host_bits = engine->mono_source == MONO_HOST ? 1 : (host_bits == 1 ? source_bits : host_bits);
    engine->lsb_first = (pixel_width & BYTE_ORDER_LSB_FIRST) != 0;
    if (engine->host_bits == 0 || engine->host_bits == 24) {
        engineReport(machine, "rage: host data of this width not drawn: DP_PIX_WIDTH %", pixel_width, 0, 0);
        return false;
    }
    return true;
}

bool usesHost(const Engine* engine)
{
    return engine->mono_source == MONO_HOST || engine->foreground_source == SOURCE_HOST ||
           (engine->background_source == SOURCE_HOST && engine->mono_source != MONO_ALWAYS);
}

// The 8x8 monochrome pattern's bit at x, y, the pattern lying on the destination's own grid
bool patternBit(const Engine* engine, int x, int y)
{
    if (!(engine->pattern_control & PAT_MONO)) {
        return true;
    }
    const uint32_t row = engine->pattern[y & 7];
    const int bit = engine->lsb_first ? (x & 7) : 7 - (x & 7);
    return ((row >> bit) & 1) != 0;
}

// The colour pattern: eight 8-bit pixels in PAT_REG0 and PAT_REG1, as four by two or eight by one
uint32_t patternColour(const Engine* engine, int x, int y)
{
    if (engine->pattern_control & PAT_COLOUR_8X1) {
        return engine->pattern[x & 7];
    }
    if (engine->pattern_control & PAT_COLOUR_4X2) {
        return engine->pattern[(y & 1) * 4 + (x & 3)];
    }
    return patternBit(engine, x, y) ? engine->foreground_colour : engine->background_colour;
}

// Where the source is `count` pixels along one axis of a repeating source: `first` pixels from `position`, then
// `second` pixels from `start` over and over, in the direction `step`
int repeated(int position, int count, int first, int start, int second, int step)
{
    if (count < first || second <= 0) {
        return position + count * step;
    }
    return start + ((count - first) % second) * step;
}

// The source rectangle's position for the pixel `column`, `row` of the operation
void sourcePosition(const Engine* engine, int x0, int y0, int step_x, int step_y, uint32_t column, uint32_t row,
                    uint32_t width, int* x, int* y)
{
    if (engine->source_control & SRC_LINEAR) {
        // One long run of pixels, row after row
        *x = x0 + (int)(row * width + column);
        *y = y0;
        return;
    }
    *x = x0 + (int)column * step_x;
    *y = y0 + (int)row * step_y;
    if (engine->source_control & SRC_PATTERN_ENABLE) {
        *x = repeated(x0, (int)column, engine->source_width1, engine->source_x_start, engine->source_width2, step_x);
    }
    if (engine->source_control & SRC_PATTERN_ROTATE) {
        *y = repeated(y0, (int)row, engine->source_height1, engine->source_y_start, engine->source_height2, step_y);
    }
}

// One pixel of an operation: `mono` chooses the foreground or the background; `host` is the host's pixel and
// `blit` the source rectangle's, for the sources that take them
void enginePixel(const Engine* engine, int x, int y, bool mono, uint32_t host, uint32_t blit)
{
    if (x < engine->left || x > engine->right || y < engine->top || y > engine->bottom) {
        return;
    }
    const uint32_t select = mono ? engine->foreground_source : engine->background_source;
    const uint32_t function = mono ? engine->foreground_mix : engine->background_mix;
    if (function == 3) {
        return;     // the destination as it is: a transparent background
    }
    uint32_t source = 0;
    switch (select) {
        case SOURCE_BACKGROUND:
            source = engine->background_colour;
            break;
        case SOURCE_FOREGROUND:
            source = engine->foreground_colour;
            break;
        case SOURCE_HOST:
            source = host;
            break;
        case SOURCE_BLIT:
            source = blit;
            break;
        default:
            source = patternColour(engine, x, y);
            break;
    }
    const uint32_t old = pixelRead(&engine->destination, x, y);
    if (engine->compare_function != COMPARE_FALSE) {
        const uint32_t compared = (engine->compare_source ? source : old) & engine->compare_mask;
        const bool equal = compared == (engine->compare_colour & engine->compare_mask);
        if (engine->compare_function == COMPARE_TRUE || (engine->compare_function == COMPARE_NOT_EQUAL && !equal) ||
            (engine->compare_function == COMPARE_EQUAL && equal)) {
            return;
        }
    }
    const uint32_t result = mix(function, source, old);
    pixelWrite(&engine->destination, x, y,
               ((result & engine->write_mask) | (old & ~engine->write_mask)) & engine->pixel_mask);
}

// The monochrome bit of a pixel whose bit does not come from the host
bool monoBit(const Engine* engine, int x, int y, int source_x, int source_y)
{
    switch (engine->mono_source) {
        case MONO_PATTERN:
            return patternBit(engine, x, y);
        case MONO_BLIT:
            if (engine->source.bits == 1) {
                return pixelRead(&engine->source, source_x, source_y) != 0;
            }
            return (pixelRead(&engine->source, source_x, source_y) & 1) != 0;
        default:
            return true;
    }
}

void engineTrace(Gossamer* machine, const char* what, uint32_t width, uint32_t height)
{
    AtiRage* rage = &machine->rage;
    if (!rage->engine_trace) {
        return;
    }
    machineLog(machine, what, width, height, regValue(rage, DST_Y) | (regValue(rage, DST_X) << 16));
    machineLog(machine, "rage:   DP_SRC % DP_MIX % DP_PIX_WIDTH %", regValue(rage, DP_SRC), regValue(rage, DP_MIX),
               regValue(rage, DP_PIX_WIDTH));
    machineLog(machine, "rage:   DST_CNTL % SRC_CNTL % PAT_CNTL %", regValue(rage, DST_CNTL),
               regValue(rage, SRC_CNTL), regValue(rage, PAT_CNTL));
    machineLog(machine, "rage:   FRGD % BKGD % SRC_Y_X %", regValue(rage, DP_FRGD_CLR), regValue(rage, DP_BKGD_CLR),
               regValue(rage, SRC_Y) | (regValue(rage, SRC_X) << 16));
    machineLog(machine, "rage:   DST_OFF_PITCH % SRC_OFF_PITCH % CLR_CMP_CNTL %", regValue(rage, DST_OFF_PITCH),
               regValue(rage, SRC_OFF_PITCH), regValue(rage, CLR_CMP_CNTL));
    machineLog(machine, "rage:   SC_LEFT_RIGHT % SC_TOP_BOTTOM % WRITE_MASK %",
               regValue(rage, SC_LEFT) | (regValue(rage, SC_RIGHT) << 16),
               regValue(rage, SC_TOP) | (regValue(rage, SC_BOTTOM) << 16), regValue(rage, DP_WRITE_MASK));
}

// A rectangle of `width` by `height` from DST_X, DST_Y in the directions DST_CNTL gives (the first pixel is the
// corner the operation starts from). With a host source nothing is drawn yet: the pixels come with the data.
void engineRectangle(Gossamer* machine, uint32_t width, uint32_t height)
{
    AtiRage* rage = &machine->rage;
    engineTrace(machine, "rage: rectangle % x % at %", width, height);
    if (rage->host_active) {
        engineReport(machine, "rage: operation started with host data still owed (% of % rows)", rage->host_row,
                     rage->host_height, 0);
        rage->host_active = false;
    }
    Engine engine;
    if (width == 0 || height == 0 || (regValue(rage, SRC_CNTL) & SRC_COLOUR_REGISTER_WRITE) ||
        !engineSetUp(machine, &engine)) {
        return;
    }
    const uint32_t control = regValue(rage, DST_CNTL);
    const int step_x = (control & DST_X_LEFT_TO_RIGHT) ? 1 : -1;
    const int step_y = (control & DST_Y_TOP_TO_BOTTOM) ? 1 : -1;
    const int x0 = (int)field(regValue(rage, DST_X), 0, 14);
    const int y0 = (int)field(regValue(rage, DST_Y), 0, 15);
    if (usesHost(&engine)) {
        rage->host_active = true;
        rage->host_width = width;
        rage->host_height = height;
        rage->host_column = 0;
        rage->host_row = 0;
        rage->host_x = x0;
        rage->host_y = y0;
        rage->host_step_x = step_x;
        rage->host_step_y = step_y;
        rage->host_bits = 0;
        rage->host_bit_count = 0;
        return;
    }
    const int source_x0 = (int)field(regValue(rage, SRC_X), 0, 14);
    const int source_y0 = (int)field(regValue(rage, SRC_Y), 0, 15);
    const bool reads_source = engine.mono_source == MONO_BLIT || engine.foreground_source == SOURCE_BLIT ||
                              engine.background_source == SOURCE_BLIT;
    for (uint32_t row = 0; row < height; row++) {
        const int y = y0 + (int)row * step_y;
        for (uint32_t column = 0; column < width; column++) {
            const int x = x0 + (int)column * step_x;
            int source_x = 0;
            int source_y = 0;
            uint32_t blit = 0;
            if (reads_source) {
                sourcePosition(&engine, source_x0, source_y0, step_x, step_y, column, row, width, &source_x,
                               &source_y);
                blit = pixelRead(&engine.source, source_x, source_y);
            }
            enginePixel(&engine, x, y, monoBit(&engine, x, y, source_x, source_y), 0, blit);
        }
    }
    // The engine leaves DST_Y (and SRC_Y) after the rectangle, for the next one below or above it
    *reg(rage, DST_Y) = (uint32_t)(y0 + (int)height * step_y) & 0x7FFF;
    if (reads_source && !(engine.source_control & (SRC_LINEAR | SRC_PATTERN_ENABLE | SRC_PATTERN_ROTATE))) {
        *reg(rage, SRC_Y) = (uint32_t)(source_y0 + (int)height * step_y) & 0x7FFF;
    }
    rage->changed = true;
}

// Bytes of host data for the operation in progress, in the order of their addresses: a stream of pixels of
// `host_bits` each, the leftmost pixel of a byte in its most significant bits (unless DP_PIX_WIDTH says least),
// a pixel of 16 or 32 bits most significant byte first, as the Macintosh keeps them in memory. Rows follow each
// other without a gap, or from the next byte with HOST_BYTE_ALIGN; what is left at the end is dropped.
void engineHostData(Gossamer* machine, const uint8_t* bytes, int count)
{
    AtiRage* rage = &machine->rage;
    if (!rage->host_active) {
        return;     // the driver writes the data sixteen registers at a time, and pads the last group
    }
    Engine engine;
    if (!engineSetUp(machine, &engine)) {
        rage->host_active = false;
        return;
    }
    const bool align = (regValue(rage, HOST_CNTL) & HOST_BYTE_ALIGN) != 0;
    const uint32_t bits = engine.host_bits;
    const uint32_t pixel_mask = bits == 32 ? 0xFFFFFFFF : (1u << bits) - 1;
    const int source_x0 = (int)field(regValue(rage, SRC_X), 0, 14);
    const int source_y0 = (int)field(regValue(rage, SRC_Y), 0, 15);
    const bool reads_source = engine.foreground_source == SOURCE_BLIT || engine.background_source == SOURCE_BLIT;
    for (int i = 0; i < count && rage->host_active; i++) {
        uint32_t byte = bytes[i];
        if (engine.lsb_first && bits == 1) {
            // Reverse the byte, so that its leftmost pixel is its most significant bit
            byte = ((byte & 0xF0) >> 4) | ((byte & 0x0F) << 4);
            byte = ((byte & 0xCC) >> 2) | ((byte & 0x33) << 2);
            byte = ((byte & 0xAA) >> 1) | ((byte & 0x55) << 1);
        } else if (engine.lsb_first && bits == 4) {
            byte = ((byte & 0xF0) >> 4) | ((byte & 0x0F) << 4);
        }
        rage->host_bits = (rage->host_bits << 8) | byte;
        rage->host_bit_count += 8;
        while (rage->host_active && rage->host_bit_count >= bits) {
            rage->host_bit_count -= bits;
            const uint32_t pixel = (uint32_t)(rage->host_bits >> rage->host_bit_count) & pixel_mask;
            const int x = rage->host_x + (int)rage->host_column * rage->host_step_x;
            const int y = rage->host_y + (int)rage->host_row * rage->host_step_y;
            int source_x = 0;
            int source_y = 0;
            uint32_t blit = 0;
            if (reads_source) {
                sourcePosition(&engine, source_x0, source_y0, rage->host_step_x, rage->host_step_y, rage->host_column,
                               rage->host_row, rage->host_width, &source_x, &source_y);
                blit = pixelRead(&engine.source, source_x, source_y);
            }
            const bool mono = engine.mono_source == MONO_HOST ? pixel != 0 : monoBit(&engine, x, y, source_x, source_y);
            enginePixel(&engine, x, y, mono, pixel & engine.pixel_mask, blit);
            if (++rage->host_column < rage->host_width) {
                continue;
            }
            rage->host_column = 0;
            if (align) {
                rage->host_bit_count -= rage->host_bit_count % 8;
            }
            if (++rage->host_row == rage->host_height) {
                rage->host_active = false;
                rage->host_bit_count = 0;
                *reg(rage, DST_Y) = (uint32_t)(rage->host_y + (int)rage->host_height * rage->host_step_y) & 0x7FFF;
                if (rage->engine_trace) {
                    machineLog(machine, "rage: host data complete", 0, 0, 0);
                }
            }
        }
    }
    rage->changed = true;
}

// A line of DST_BRES_LNTH pixels from DST_X, DST_Y by Bresenham's method: the error term steps by DST_BRES_INC
// while it is negative and by DST_BRES_DEC (with a step on the minor axis) otherwise
void engineLine(Gossamer* machine, uint32_t length)
{
    AtiRage* rage = &machine->rage;
    engineTrace(machine, "rage: line of % (%) from %", length, regValue(rage, DST_BRES_ERR));
    Engine engine;
    if (!engineSetUp(machine, &engine) || usesHost(&engine)) {
        return;
    }
    const uint32_t control = regValue(rage, DST_CNTL);
    const int step_x = (control & DST_X_LEFT_TO_RIGHT) ? 1 : -1;
    const int step_y = (control & DST_Y_TOP_TO_BOTTOM) ? 1 : -1;
    const bool y_major = (control & DST_Y_MAJOR) != 0;
    // The error terms are 18-bit signed numbers
    int32_t error = (int32_t)(regValue(rage, DST_BRES_ERR) << 14) >> 14;
    const int32_t increment = (int32_t)(regValue(rage, DST_BRES_INC) << 14) >> 14;
    const int32_t decrement = (int32_t)(regValue(rage, DST_BRES_DEC) << 14) >> 14;
    int x = (int)field(regValue(rage, DST_X), 0, 14);
    int y = (int)field(regValue(rage, DST_Y), 0, 15);
    const uint32_t count = (control & DST_LAST_PEL) || length == 0 ? length : length - 1;
    for (uint32_t i = 0; i < count; i++) {
        enginePixel(&engine, x, y, monoBit(&engine, x, y, x, y), 0, 0);
        if (error >= 0) {
            error += decrement;
            if (y_major) {
                x += step_x;
            } else {
                y += step_y;
            }
        } else {
            error += increment;
        }
        if (y_major) {
            y += step_y;
        } else {
            x += step_x;
        }
    }
    *reg(rage, DST_X) = (uint32_t)x & 0x3FFF;
    *reg(rage, DST_Y) = (uint32_t)y & 0x7FFF;
    *reg(rage, DST_BRES_ERR) = (uint32_t)error & 0x3FFFF;
    rage->changed = true;
}

// ---- Registers ----

// Registers that are kept and read back, and whose content nothing here acts on
bool plainStorage(uint32_t offset)
{
    return offset == CRTC_H_SYNC_STRT_WID || offset == CRTC_V_SYNC_STRT_WID || offset == DSP_CONFIG ||
           offset == DSP_ON_OFF || offset == TIMER_CONFIG || offset == MEM_BUF_CNTL || offset == MEM_ADDR_CONFIG ||
           (offset >= OVR_CLR && offset <= OVR_WID_TOP_BOTTOM) || offset == HW_DEBUG ||
           (offset >= SCRATCH_REG0 && offset <= SCRATCH_REG3) || offset == BUS_CNTL || offset == EXT_MEM_CNTL ||
           offset == MEM_CNTL || offset == DAC_CNTL || offset == CUSTOM_MACRO_CNTL || offset == CONFIG_CNTL ||
           offset == CONFIG_STAT0 || (offset >= DST_OFF_PITCH && offset <= GUI_STAT) ||
           (offset >= OVERLAY_FIRST && offset <= OVERLAY_LAST) || (offset >= MPP_CONFIG && offset <= MPP_DATA) ||
           offset == TVO_CNTL;
}

bool modelled(uint32_t offset)
{
    return offset <= CRTC_GEN_CNTL || (offset >= CUR_CLR0 && offset <= CUR_HORZ_VERT_OFF) || offset == GP_IO ||
           offset == CLOCK_CNTL || offset == DAC_REGS || offset == GEN_TEST_CNTL || offset == CONFIG_CHIP_ID ||
           plainStorage(offset);
}

// Each register the guest touches that is not in the lists above is reported once for reads and once
// for writes; it still reads back what was written
void reportUnmodelled(Gossamer* machine, uint32_t offset, uint32_t value, bool is_write)
{
    AtiRage* rage = &machine->rage;
    if (modelled(offset)) {
        return;
    }
    uint32_t* seen = is_write ? rage->seen_writes : rage->seen_reads;
    const uint32_t index = offset >> 2;
    if (seen[index >> 5] & (1u << (index & 31))) {
        return;
    }
    seen[index >> 5] |= 1u << (index & 31);
    if (is_write) {
        machineLog(machine, "rage: write to unmodelled register % = %", offset, value);
    } else {
        machineLog(machine, "rage: read of unmodelled register %", offset);
    }
}

// A read of the bytes `mask` selects of the register at `offset` (a multiple of 4)
uint32_t registerRead(Gossamer* machine, uint32_t offset, uint32_t mask)
{
    AtiRage* rage = &machine->rage;
    const uint32_t value = regValue(rage, offset);
    reportUnmodelled(machine, offset, 0, false);
    if (rage->engine_trace && offset >= DST_OFF_PITCH && offset != FIFO_STAT && offset != GUI_STAT) {
        machineLog(machine, "rage: read % = %", offset, value);
    }
    switch (offset) {
        case CRTC_VLINE_CRNT_VLINE:
            return (value & 0x7FF) | (currentLine(machine) << 16);
        case GP_IO:
            return generalIoRead(rage);
        case CLOCK_CNTL:
            return (value & 0xFF00FFFF) | ((uint32_t)rage->pll[field(value, 10, 6)] << 16);
        case DAC_REGS: {
            uint32_t result = 0;
            for (int i = 0; i < 4; i++) {
                if (mask & (0xFFu << (i * 8))) {
                    result |= (uint32_t)dacRead(rage, i) << (i * 8);
                }
            }
            return result;
        }
        case FIFO_STAT:
            return 0;       // the command queue is always empty
        case GUI_STAT:
            // The engine idle, and all sixteen entries of the command queue free: the extension takes that count
            // as how many registers it may write before it looks again (0 made it write host data without end)
            return GUI_FIFO_FREE;
        default:
            return value;
    }
}

// A write of the bytes `mask` selects; the other bytes of `value` are zero
void registerWrite(Gossamer* machine, uint32_t offset, uint32_t mask, uint32_t value)
{
    AtiRage* rage = &machine->rage;
    uint32_t* stored = reg(rage, offset);
    const uint32_t old = *stored;
    const uint32_t merged = (old & ~mask) | (value & mask);
    reportUnmodelled(machine, offset, value, true);
    if (offset >= HOST_DATA_FIRST && offset <= HOST_DATA_LAST) {
        // Any of the sixteen registers takes the next piece of data; the bytes in the order of their addresses
        uint8_t bytes[4];
        int count = 0;
        for (int i = 0; i < 4; i++) {
            if (mask & (0xFFu << (i * 8))) {
                bytes[count++] = (uint8_t)(value >> (i * 8));
            }
        }
        *stored = merged;
        engineHostData(machine, bytes, count);
        return;
    }
    if (rage->engine_trace && offset >= DST_OFF_PITCH && offset != FIFO_STAT && offset != GUI_STAT) {
        machineLog(machine, "rage: write % = % (bytes %)", offset, merged, mask);
    }
    switch (offset) {
        case CRTC_H_TOTAL_DISP:
        case CRTC_V_TOTAL_DISP:
        case CRTC_OFF_PITCH:
        case CRTC_GEN_CNTL:
            *stored = merged;
            if (merged != old) {
                rage->changed = true;
                frameTimes(rage);
                if (offset == CRTC_GEN_CNTL && ((merged ^ old) & (CRTC_ENABLE | CRTC_DISPLAY_DISABLE | 0x700))) {
                    machineLog(machine, "rage: CRTC_GEN_CNTL %, H_TOTAL_DISP %, V_TOTAL_DISP %", merged,
                               regValue(rage, CRTC_H_TOTAL_DISP), regValue(rage, CRTC_V_TOTAL_DISP));
                }
            }
            break;
        case CRTC_VLINE_CRNT_VLINE:
            *stored = merged & 0x7FF;
            break;
        case CRTC_INT_CNTL: {
            // An event bit is cleared by writing 1 to it and kept otherwise
            const uint32_t keep = INT_READ_ONLY | INT_EVENTS;
            *stored = (merged & ~keep) | (old & keep & ~(value & mask & INT_EVENTS));
            updateInterrupt(machine);
            break;
        }
        case CUR_CLR0:
        case CUR_CLR1:
        case CUR_OFFSET:
        case CUR_HORZ_VERT_POSN:
        case CUR_HORZ_VERT_OFF:
        case GEN_TEST_CNTL:
            *stored = merged;
            rage->changed = rage->changed || merged != old;
            break;
        case CLOCK_CNTL:
            *stored = merged & ~CLOCK_STROBE;
            if ((mask & 0x00FF0000) && (merged & PLL_WRITE_ENABLE)) {
                rage->pll[field(merged, 10, 6)] = (uint8_t)(merged >> 16);
                frameTimes(rage);
            }
            break;
        case DAC_REGS:
            for (int i = 0; i < 4; i++) {
                if (mask & (0xFFu << (i * 8))) {
                    dacWrite(rage, i, (uint8_t)(value >> (i * 8)));
                }
            }
            break;
        case CONFIG_CHIP_ID:
        case FIFO_STAT:
        case GUI_STAT:
            break;      // read-only
        // The engine's registers that are two others written together, and those that start it
        case DST_Y_X:
            *stored = merged;
            *reg(rage, DST_Y) = field(merged, 0, 15);
            *reg(rage, DST_X) = field(merged, 16, 14);
            break;
        case SRC_Y_X:
            *stored = merged;
            *reg(rage, SRC_Y) = field(merged, 0, 15);
            *reg(rage, SRC_X) = field(merged, 16, 14);
            break;
        case SC_LEFT_RIGHT:
            *stored = merged;
            *reg(rage, SC_LEFT) = field(merged, 0, 14);
            *reg(rage, SC_RIGHT) = field(merged, 16, 14);
            break;
        case SC_TOP_BOTTOM:
            *stored = merged;
            *reg(rage, SC_TOP) = field(merged, 0, 15);
            *reg(rage, SC_BOTTOM) = field(merged, 16, 15);
            break;
        case DST_Y_X_ALIAS:
            *stored = merged;
            *reg(rage, DST_Y) = field(merged, 0, 15);
            *reg(rage, DST_X) = field(merged, 16, 14);
            break;
        case DST_X_Y:
            *stored = merged;
            *reg(rage, DST_X) = field(merged, 0, 14);
            *reg(rage, DST_Y) = field(merged, 16, 15);
            break;
        case SRC_HEIGHT1_WIDTH1:
            *stored = merged;
            *reg(rage, SRC_HEIGHT1) = field(merged, 0, 15);
            *reg(rage, SRC_WIDTH1) = field(merged, 16, 14);
            break;
        case SRC_Y_X_START:
            *stored = merged;
            *reg(rage, SRC_Y_START) = field(merged, 0, 15);
            *reg(rage, SRC_X_START) = field(merged, 16, 14);
            break;
        case SRC_HEIGHT2_WIDTH2:
            *stored = merged;
            *reg(rage, SRC_HEIGHT2) = field(merged, 0, 15);
            *reg(rage, SRC_WIDTH2) = field(merged, 16, 14);
            break;
        case GUI_TRAJ_CNTL:
            *stored = merged;
            *reg(rage, DST_CNTL) = field(merged, 0, 16);
            *reg(rage, SRC_CNTL) = field(merged, 16, 8);
            *reg(rage, PAT_CNTL) = field(merged, 24, 3);
            *reg(rage, HOST_CNTL) = field(merged, 28, 2);
            break;
        case DST_WIDTH:
            *stored = merged & 0x3FFF;
            if (!(merged & 0x80000000)) {
                engineRectangle(machine, merged & 0x3FFF, field(regValue(rage, DST_HEIGHT), 0, 15));
            }
            break;
        case DST_HEIGHT_WIDTH:
            *stored = merged;
            *reg(rage, DST_HEIGHT) = field(merged, 0, 15);
            *reg(rage, DST_WIDTH) = field(merged, 16, 14);
            engineRectangle(machine, field(merged, 16, 14), field(merged, 0, 15));
            break;
        case DST_WIDTH_HEIGHT:
            *stored = merged;
            *reg(rage, DST_WIDTH) = field(merged, 0, 14);
            *reg(rage, DST_HEIGHT) = field(merged, 16, 15);
            engineRectangle(machine, field(merged, 0, 14), field(merged, 16, 15));
            break;
        case DST_X_WIDTH:
            *stored = merged;
            *reg(rage, DST_X) = field(merged, 0, 14);
            *reg(rage, DST_WIDTH) = field(merged, 16, 14);
            engineRectangle(machine, field(merged, 16, 14), field(regValue(rage, DST_HEIGHT), 0, 15));
            break;
        case DST_BRES_LNTH:
        case DST_BRES_LNTH_ALIAS:
            *stored = merged;
            engineLine(machine, field(merged, 0, 15));
            break;
        default:
            *stored = merged;
            break;
    }
}

// The register at `offset` of the 2 KB of both blocks, seen through a bus access of `size` bytes.
// Accesses are taken a register at a time, so that one that spans two registers reaches both.
uint32_t blockRead(Gossamer* machine, uint32_t offset, int size)
{
    uint32_t result = 0;
    int i = 0;
    while (i < size) {
        const uint32_t first = (offset + i) & 0x7FF;
        int count = 4 - (first & 3);
        count = count < size - i ? count : size - i;
        const uint32_t mask = (count == 4 ? 0xFFFFFFFF : ((1u << (count * 8)) - 1)) << ((first & 3) * 8);
        const uint32_t value = registerRead(machine, first & ~3u, mask);
        for (int j = 0; j < count; j++) {
            result = (result << 8) | ((value >> (((first + j) & 3) * 8)) & 0xFF);
        }
        i += count;
    }
    return result;
}

void blockWrite(Gossamer* machine, uint32_t offset, int size, uint32_t bus_value)
{
    int i = 0;
    while (i < size) {
        const uint32_t first = (offset + i) & 0x7FF;
        int count = 4 - (first & 3);
        count = count < size - i ? count : size - i;
        uint32_t mask = 0;
        uint32_t value = 0;
        for (int j = 0; j < count; j++) {
            const uint32_t shift = ((first + j) & 3) * 8;
            mask |= 0xFFu << shift;
            value |= ((bus_value >> ((size - 1 - i - j) * 8)) & 0xFF) << shift;
        }
        registerWrite(machine, first & ~3u, mask, value);
        i += count;
    }
}

// ---- PCI ----

uint32_t barValue(const AtiRage* rage, int bar)
{
    const uint8_t* config = rage->pci_config + 0x10 + bar * 4;
    return config[0] | (config[1] << 8) | (config[2] << 16) | ((uint32_t)config[3] << 24);
}

// Where the base address registers and the command register put the three ranges. The video RAM is
// entered into the core as two stretches of memory, which exist only while the aperture is enabled and
// inside PCI memory space (the all-ones probe for the size is not).
void placeApertures(Gossamer* machine)
{
    AtiRage* rage = &machine->rage;
    Cpu* cpu = &machine->cpu;
    const uint8_t command = rage->pci_config[0x04];
    const uint32_t memory = barValue(rage, 0) & ~0xFu;
    const uint32_t io = barValue(rage, 1) & ~3u;
    const uint32_t registers = barValue(rage, 2) & ~0xFu;
    const bool memory_on = (command & COMMAND_MEMORY) != 0;
    const uint32_t aperture = memory_on && memory >= PCI_MEMORY_BASE && memory <= PCI_IO_BASE - APERTURE_SIZE
                                  ? memory : 0;
    const uint32_t io_base = (command & COMMAND_IO) && io <= GRACKLE_CONFIG_ADDRESS - PCI_IO_BASE - IO_SIZE
                                 ? io : IO_UNASSIGNED;
    const uint32_t register_base = memory_on && registers >= PCI_MEMORY_BASE &&
                                   registers <= PCI_IO_BASE - REGISTER_APERTURE_SIZE ? registers : 0;
    if (aperture == rage->aperture_base && io_base == rage->io_base && register_base == rage->register_base) {
        return;
    }
    rage->io_base = io_base;
    rage->register_base = register_base;
    machineLog(machine, "rage: aperture at %, registers at %, I/O at %", aperture, register_base, io_base);
    if (aperture == rage->aperture_base) {
        return;
    }
    rage->aperture_base = aperture;
    uint32_t mapped = rage->vram_size < VRAM_APERTURE_LIMIT ? rage->vram_size : VRAM_APERTURE_LIMIT;
    mapped = aperture != 0 ? mapped : 0;
    cpu->regions[rage->region_little].base = aperture;
    cpu->regions[rage->region_little].size = mapped;
    cpu->regions[rage->region_big].base = aperture + BIG_ENDIAN_OFFSET;
    cpu->regions[rage->region_big].size = mapped;
    mmuFlush(cpu);
}

// Video RAM reached through the bus: only an access the core could not take as memory
bool vramOffset(const AtiRage* rage, uint32_t offset, int size, uint32_t* at)
{
    const uint32_t inside = offset & (BIG_ENDIAN_OFFSET - 1);
    if (inside + size > rage->vram_size || inside + size > VRAM_APERTURE_LIMIT) {
        return false;
    }
    *at = inside;
    return true;
}

}  // namespace

bool gossamerAttachDisplay(Gossamer* machine, uint8_t* vram, uint32_t vram_size)
{
    AtiRage* rage = &machine->rage;
    Cpu* cpu = &machine->cpu;
    const bool size_ok = vram_size == 0x100000 || vram_size == 0x200000 || vram_size == 0x400000 ||
                         vram_size == 0x800000;
    if (vram == nullptr || !size_ok || rage->vram != nullptr || cpu->region_count + 2 > MAX_REGIONS) {
        return false;
    }
    rage->vram = vram;
    rage->vram_size = vram_size;
    rage->monitor_sense = DEFAULT_SENSE;
    rage->monitor_extended_sense = DEFAULT_EXTENDED_SENSE;
    // Two empty stretches of memory for the video RAM; placeApertures() gives them their addresses
    rage->region_little = cpu->region_count;
    cpuAddRegion(cpu, 0, 0, vram, true);
    rage->region_big = cpu->region_count;
    cpuAddRegion(cpu, 0, 0, vram, true);
    rageReset(machine);
    return true;
}

void rageReset(Gossamer* machine)
{
    AtiRage* rage = &machine->rage;
    if (rage->vram == nullptr) {
        return;
    }
    uint8_t* const vram = rage->vram;
    const uint32_t vram_size = rage->vram_size;
    const int region_little = rage->region_little;
    const int region_big = rage->region_big;
    const uint64_t frames = rage->frame_count;
    const uint8_t sense = rage->monitor_sense;
    const uint8_t extended_sense = rage->monitor_extended_sense;
    const bool engine_trace = rage->engine_trace;
    memset(rage, 0, sizeof(*rage));
    rage->engine_trace = engine_trace;
    rage->monitor_sense = sense;
    rage->monitor_extended_sense = extended_sense;
    rage->vram = vram;
    rage->vram_size = vram_size;
    rage->region_little = region_little;
    rage->region_big = region_big;
    rage->frame_count = frames;
    rage->aperture_base = 0xFFFFFFFF;       // so that placeApertures() takes the stretches of memory out
    rage->io_base = IO_UNASSIGNED;
    rage->dac_mask = 0xFF;
    rage->changed = true;

    uint8_t* config = rage->pci_config;
    config[0x00] = 0x02;                    // ATI
    config[0x01] = 0x10;
    config[0x02] = (uint8_t)DEVICE_ID_GT;
    config[0x03] = (uint8_t)(DEVICE_ID_GT >> 8);
    config[0x06] = 0x80;                    // status: fast back-to-back, medium DEVSEL
    config[0x07] = 0x02;
    config[0x08] = ASIC_GT_B;
    config[0x0B] = 0x03;                    // class: display, VGA compatible
    config[0x14] = 0x01;                    // the second range is I/O
    config[0x2C] = 0x02;                    // subsystem: ATI
    config[0x2D] = 0x10;
    config[0x2E] = 0x87;
    config[0x2F] = 0x69;
    config[0x3D] = 0x01;                    // INTA
    config[0x3E] = 0x08;                    // minimum grant
    config[0x40] = 0x08;

    *reg(rage, CONFIG_CHIP_ID) = ((uint32_t)ASIC_GT_B << 24) | DEVICE_ID_GT;
    // The memory size field as this revision of the chip counts: 1 MB is 1, 2 MB is 3, 4 MB is 7, 8 MB
    // is 11 (the guests seen so far find the size by writing to the video RAM, and write this field)
    *reg(rage, MEM_CNTL) = vram_size == 0x800000 ? 11 : (vram_size == 0x400000 ? 7 : (vram_size >> 19) - 1);
    *reg(rage, CRTC_GEN_CNTL) = CRTC_DISPLAY_DISABLE;
    frameTimes(rage);
    placeApertures(machine);
    rage->phase_started = machine->cpu.insn_count;
    timerSet(machine, TIMER_RAGE_VBL, microseconds(machine, rage->frame_microseconds - rage->blank_microseconds));
}

// The two halves of a frame: at the end of the displayed lines blanking begins, with its interrupt;
// at the end of blanking the next frame
void rageTimerFired(Gossamer* machine)
{
    AtiRage* rage = &machine->rage;
    if (rage->vram == nullptr) {
        return;
    }
    rage->phase_started = machine->cpu.insn_count;
    if (rage->in_blank) {
        rage->in_blank = false;
        *reg(rage, CRTC_INT_CNTL) &= ~INT_VBLANK;
        timerSet(machine, TIMER_RAGE_VBL,
                 microseconds(machine, rage->frame_microseconds - rage->blank_microseconds));
        return;
    }
    rage->in_blank = true;
    rage->frame_count++;
    *reg(rage, CRTC_INT_CNTL) |= INT_VBLANK | INT_VBLANK_EVENT | INT_VLINE_EVENT;
    updateInterrupt(machine);
    timerSet(machine, TIMER_RAGE_VBL, microseconds(machine, rage->blank_microseconds));
    if (machine->host.display_frame != nullptr) {
        machine->host.display_frame(machine->host.opaque);
    }
}

bool rageConfigRead(Gossamer* machine, uint32_t reg_number, uint8_t* value)
{
    if (machine->rage.vram == nullptr) {
        return false;
    }
    *value = machine->rage.pci_config[reg_number];
    return true;
}

void rageConfigWrite(Gossamer* machine, uint32_t reg_number, uint8_t value)
{
    AtiRage* rage = &machine->rage;
    if (rage->vram == nullptr) {
        return;
    }
    uint8_t* config = rage->pci_config;
    if (reg_number == 0x04 || reg_number == 0x0C || reg_number == 0x0D || reg_number == 0x3C || reg_number == 0x40) {
        config[reg_number] = value;
    } else if (reg_number >= 0x10 && reg_number < 0x1C) {
        // The low bits of each range read as zero, which is how its size is found: 16 MB of memory,
        // 256 bytes of I/O, 4 KB of memory
        config[reg_number] = value;
        config[0x10] = 0;
        config[0x11] = 0;
        config[0x12] = 0;
        config[0x14] = 0x01;
        config[0x18] = 0;
        config[0x19] &= 0xF0;
    } else {
        return;
    }
    placeApertures(machine);
}

bool rageIoRead(Gossamer* machine, uint32_t io_address, int size, uint32_t* value)
{
    const AtiRage* rage = &machine->rage;
    if (rage->vram == nullptr || rage->io_base == IO_UNASSIGNED || io_address - rage->io_base >= IO_SIZE) {
        return false;
    }
    *value = blockRead(machine, io_address - rage->io_base, size);
    return true;
}

bool rageIoWrite(Gossamer* machine, uint32_t io_address, int size, uint32_t value)
{
    const AtiRage* rage = &machine->rage;
    if (rage->vram == nullptr || rage->io_base == IO_UNASSIGNED || io_address - rage->io_base >= IO_SIZE) {
        return false;
    }
    blockWrite(machine, io_address - rage->io_base, size, value);
    return true;
}

bool rageRead(Gossamer* machine, uint32_t address, int size, uint32_t* value)
{
    AtiRage* rage = &machine->rage;
    if (rage->vram == nullptr) {
        return false;
    }
    if (rage->register_base != 0 && address - rage->register_base < REGISTER_APERTURE_SIZE) {
        // Block 1 first, then block 0, and the same again in the upper half
        *value = blockRead(machine, (address - rage->register_base + 0x400) & 0x7FF, size);
        return true;
    }
    if (rage->aperture_base == 0 || address - rage->aperture_base >= APERTURE_SIZE) {
        return false;
    }
    const uint32_t offset = address - rage->aperture_base;
    uint32_t at = 0;
    *value = 0;
    if (vramOffset(rage, offset, size, &at)) {
        for (int i = 0; i < size; i++) {
            *value = (*value << 8) | rage->vram[at + i];
        }
    } else if ((offset & (BIG_ENDIAN_OFFSET - 1)) >= APERTURE_BLOCK_1) {
        *value = blockRead(machine, (offset - APERTURE_BLOCK_0) & 0x7FF, size);
    } else {
        *value = 0xFFFFFFFFu >> ((4 - size) * 8);
        unknownAccess(machine, address, size, 0, false);
    }
    return true;
}

bool rageWrite(Gossamer* machine, uint32_t address, int size, uint32_t value)
{
    AtiRage* rage = &machine->rage;
    if (rage->vram == nullptr) {
        return false;
    }
    if (rage->register_base != 0 && address - rage->register_base < REGISTER_APERTURE_SIZE) {
        blockWrite(machine, (address - rage->register_base + 0x400) & 0x7FF, size, value);
        return true;
    }
    if (rage->aperture_base == 0 || address - rage->aperture_base >= APERTURE_SIZE) {
        return false;
    }
    const uint32_t offset = address - rage->aperture_base;
    uint32_t at = 0;
    if (vramOffset(rage, offset, size, &at)) {
        for (int i = 0; i < size; i++) {
            rage->vram[at + i] = (uint8_t)(value >> ((size - 1 - i) * 8));
        }
        rage->changed = true;
    } else if ((offset & (BIG_ENDIAN_OFFSET - 1)) >= APERTURE_BLOCK_1) {
        blockWrite(machine, (offset - APERTURE_BLOCK_0) & 0x7FF, size, value);
    } else {
        unknownAccess(machine, address, size, value, true);
    }
    return true;
}

// ---- For the host ----

void gossamerSetMonitor(Gossamer* machine, uint8_t sense, uint8_t extended_sense)
{
    machine->rage.monitor_sense = sense & 7;
    machine->rage.monitor_extended_sense = extended_sense & 0x3F;
}

// The picture these functions give (the host's HDMI): the second display card of our own while it shows a
// mode, else the first, else the ATI's (display_card.cpp, docs/ppc/09-display-card.md); -1 for the ATI's
static inline int shownCard(const Gossamer* machine)
{
    for (int i = CARD_COUNT - 1; i >= 0; i--) {
        if (machine->cards[i].vram != nullptr && machine->cards[i].on) {
            return i;
        }
    }
    return -1;
}

bool gossamerDisplayMode(const Gossamer* machine, DisplayMode* mode)
{
    const int card = shownCard(machine);
    if (card >= 0) {
        return gossamerCardMode(machine, card, mode);
    }
    const AtiRage* rage = &machine->rage;
    memset(mode, 0, sizeof(*mode));
    if (rage->vram == nullptr) {
        return false;
    }
    const uint32_t control = regValue(rage, CRTC_GEN_CNTL);
    const uint32_t pixel_width = field(control, 8, 3);
    const uint32_t off_pitch = regValue(rage, CRTC_OFF_PITCH);
    mode->width = (field(regValue(rage, CRTC_H_TOTAL_DISP), 16, 8) + 1) * 8;
    mode->height = verticalDisplayed(rage);
    mode->depth = PIXEL_BITS[pixel_width];
    mode->green_bits = pixel_width == PIXEL_WIDTH_555 ? 5 : 6;
    mode->row_bytes = field(off_pitch, 22, 10) * mode->depth;
    mode->offset = field(off_pitch, 0, 20) * 8;
    mode->blanked = (control & CRTC_DISPLAY_DISABLE) != 0;
    mode->cursor_visible = (regValue(rage, GEN_TEST_CNTL) & GEN_CURSOR_ENABLE) != 0;
    mode->frame_microseconds = rage->frame_microseconds;
    const uint64_t end = (uint64_t)mode->offset + (uint64_t)mode->row_bytes * mode->height;
    return crtcRunning(rage) && mode->depth != 0 && mode->row_bytes * 8 >= mode->width * mode->depth &&
           end <= rage->vram_size;
}

const uint8_t* gossamerDisplayPalette(const Gossamer* machine)
{
    return &machine->rage.palette[0][0];
}

// True when the picture may have changed since the last call. Registers, the palette and the engine
// say so themselves; the guest's own drawing is seen in the core's translation cache, where a page is
// entered for writing only by a write: such entries for the video RAM are taken out again here, so the
// next write to the page is noticed too.
bool gossamerDisplayChanged(Gossamer* machine)
{
    const int card = shownCard(machine);
    if (card >= 0) {
        return gossamerCardChanged(machine, card);
    }
    for (int i = 0; i < CARD_COUNT; i++) {
        if (machine->cards[i].changed) {
            machine->cards[i].changed = false;
            return true;        // a card set its first mode
        }
    }
    AtiRage* rage = &machine->rage;
    Cpu* cpu = &machine->cpu;
    if (rage->vram == nullptr) {
        return false;
    }
    bool changed = rage->changed;
    rage->changed = false;
    if (rage->aperture_base == 0) {
        return changed;
    }
    for (int mode = 0; mode < TLB_MODES; mode++) {
        TlbEntry* table = cpu->tlb_write_all[mode];
        for (int i = 0; i < TLB_SIZE; i++) {
            if (table[i].tag != TLB_INVALID && table[i].physical_page - rage->aperture_base < APERTURE_SIZE) {
                table[i].tag = TLB_INVALID;
                changed = true;
            }
        }
    }
    return changed;
}

bool gossamerDisplayDirty(Gossamer* machine, uint32_t* pages, uint32_t page_count, bool* whole)
{
    const int card = shownCard(machine);
    if (card >= 0) {
        return gossamerCardDirty(machine, card, pages, page_count, whole);
    }
    *whole = true;
    return gossamerDisplayChanged(machine);
}

// One row of the picture as 00RRGGBB pixels, `mode->width` of them, with the palette applied and the
// hardware cursor drawn in
void gossamerDisplayRow(const Gossamer* machine, const DisplayMode* mode, uint32_t y, uint32_t* pixels)
{
    const int card = shownCard(machine);
    if (card >= 0) {
        gossamerCardRow(machine, card, mode, y, pixels);
        return;
    }
    const AtiRage* rage = &machine->rage;
    const uint8_t* row = rage->vram + mode->offset + (size_t)y * mode->row_bytes;
    const uint64_t row_end = (uint64_t)mode->offset + ((uint64_t)y + 1) * mode->row_bytes;
    if (mode->blanked || y >= mode->height || row_end > rage->vram_size) {
        memset(pixels, 0, mode->width * sizeof(uint32_t));
        return;
    }
    for (uint32_t x = 0; x < mode->width; x++) {
        uint32_t value = 0;
        if (mode->depth <= 8) {
            // The leftmost pixel is in the most significant bits of its byte
            const uint32_t shift = 8 - mode->depth - ((x * mode->depth) & 7);
            const uint32_t index = (row[(x * mode->depth) >> 3] >> shift) & ((1u << mode->depth) - 1);
            const uint8_t* entry = rage->palette[index & rage->dac_mask];
            value = ((uint32_t)entry[0] << 16) | ((uint32_t)entry[1] << 8) | entry[2];
        } else if (mode->depth == 16) {
            const uint32_t raw = ((uint32_t)row[x * 2] << 8) | row[x * 2 + 1];
            const uint32_t blue = raw & 31;
            if (mode->green_bits == 5) {
                const uint32_t green = (raw >> 5) & 31;
                const uint32_t red = (raw >> 10) & 31;
                value = (((red << 3) | (red >> 2)) << 16) | (((green << 3) | (green >> 2)) << 8) | (blue << 3) |
                        (blue >> 2);
            } else {
                const uint32_t green = (raw >> 5) & 63;
                const uint32_t red = raw >> 11;
                value = (((red << 3) | (red >> 2)) << 16) | (((green << 2) | (green >> 4)) << 8) | (blue << 3) |
                        (blue >> 2);
            }
        } else if (mode->depth == 24) {
            value = ((uint32_t)row[x * 3] << 16) | ((uint32_t)row[x * 3 + 1] << 8) | row[x * 3 + 2];
        } else {
            value = ((uint32_t)row[x * 4 + 1] << 16) | ((uint32_t)row[x * 4 + 2] << 8) | row[x * 4 + 3];
        }
        pixels[x] = value;
    }

    // The cursor: 64 pixels wide, two bits a pixel, sixteen bytes a row, the leftmost pixel in the
    // least significant bits; the rows the vertical offset skips are not in the data
    if (!(regValue(rage, GEN_TEST_CNTL) & GEN_CURSOR_ENABLE)) {
        return;
    }
    const uint32_t position = regValue(rage, CUR_HORZ_VERT_POSN);
    const uint32_t hot = regValue(rage, CUR_HORZ_VERT_OFF);
    const uint32_t cursor_y = field(position, 16, 11);
    const uint32_t rows = CURSOR_SIZE - field(hot, 16, 6);
    const uint32_t data = field(regValue(rage, CUR_OFFSET), 0, 20) * 8 + (y - cursor_y) * 16;
    if (y < cursor_y || y - cursor_y >= rows || data + 16 > rage->vram_size) {
        return;
    }
    const int left = (int)field(position, 0, 11) - (int)field(hot, 0, 6);
    for (int i = 0; i < CURSOR_SIZE; i++) {
        const int x = left + i;
        if (x < 0 || (uint32_t)x >= mode->width) {
            continue;
        }
        const uint32_t code = (rage->vram[data + (i >> 2)] >> ((i & 3) * 2)) & 3;
        if (code == 0) {
            pixels[x] = regValue(rage, CUR_CLR0) >> 8;
        } else if (code == 1) {
            pixels[x] = regValue(rage, CUR_CLR1) >> 8;
        } else if (code == 3) {
            pixels[x] ^= 0xFFFFFF;
        }
    }
}

}  // namespace Emu68::PPC
