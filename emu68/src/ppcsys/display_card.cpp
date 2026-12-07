/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The display cards of our own (two, in slots 14 and 13): each a PCI card of the G3 whose frame buffer is host memory (BAR 0), whose
// registers (BAR 1) say which modes it has and take the mode the driver sets, and whose expansion ROM carries
// the FCode that gives Open Firmware its node and Mac OS its driver. Nothing is drawn here: the host reads the
// frame buffer row by row, as it reads the ATI's. docs/ppc/09-display-card.md.

#include "emu68/ppc/gossamer.hpp"
#include "emu68/ppc/memory.hpp"

#include <stdint.h>
#include <string.h>

namespace Emu68::PPC {

void resetCard(Gossamer* machine, DisplayCard* card);

namespace {

constexpr uint32_t VENDOR_DEVICE = 0xA68DA68Du;     // vendor A68D, device A68D: not a real card's
constexpr uint32_t CLASS_DISPLAY = 0x03000000u;     // a VGA-compatible display controller, revision 0
constexpr uint32_t FRAME_SIZE = 16u << 20;          // BAR 0: 16 MB, enough for 2560 x 1440 in 32 bits
constexpr uint32_t REGISTER_SIZE = 4096;            // BAR 1
constexpr uint32_t ROM_WINDOW = 64u << 10;          // the expansion ROM's window

// The registers, 32 bits each, at these offsets in BAR 1 (the driver is ours, so they are in the processor's
// order: no PCI byte swapping)
constexpr uint32_t REG_MAGIC = 0x00;                // reads 'A68D'
constexpr uint32_t REG_VERSION = 0x04;
constexpr uint32_t REG_MODE_COUNT = 0x08;
constexpr uint32_t REG_MODE_SELECT = 0x0C;          // which mode the next three describe
constexpr uint32_t REG_MODE_WIDTH = 0x10;
constexpr uint32_t REG_MODE_HEIGHT = 0x14;
constexpr uint32_t REG_MODE_DEPTHS = 0x18;          // CARD_DEPTH_* bits
constexpr uint32_t REG_VRAM_SIZE = 0x1C;
constexpr uint32_t REG_WIDTH = 0x20;                // the mode to set, then REG_COMMIT
constexpr uint32_t REG_HEIGHT = 0x24;
constexpr uint32_t REG_DEPTH = 0x28;
constexpr uint32_t REG_ROW_BYTES = 0x2C;            // read: what the mode set uses
constexpr uint32_t REG_COMMIT = 0x30;               // write 1: the mode above is set; 0: the card shows nothing
constexpr uint32_t REG_BLANK = 0x34;
constexpr uint32_t REG_OFFSET = 0x38;               // where in the frame buffer the picture starts
constexpr uint32_t REG_PALETTE_INDEX = 0x40;
constexpr uint32_t REG_PALETTE_DATA = 0x44;         // 00RRGGBB; the index moves on by one
constexpr uint32_t REG_VBL_ENABLE = 0x50;
constexpr int CARD_IRQ_SLOT_B1 = 24;                // Heathrow's lines of the PCI slots: B1's seen enabled by Mac OS
constexpr int CARD_IRQ_SLOT_A1 = 23;
constexpr uint32_t VBL_MICROSECONDS = 16667;        // 60 vertical blanks a second
constexpr uint32_t REG_VBL_STATUS = 0x54;           // read: 1 when a vertical blank is waiting; write: acknowledged
constexpr uint32_t MAGIC = 0x41363844u;             // 'A68D'
constexpr uint32_t VERSION = 2;                     // 2: the pointer below
// The pointer (docs/ppc/09-display-card.md section 4). Writing them changes no row of the picture
constexpr uint32_t REG_CURSOR_X = 0x60;             // the image's top left corner, signed
constexpr uint32_t REG_CURSOR_Y = 0x64;
constexpr uint32_t REG_CURSOR_VISIBLE = 0x68;
constexpr uint32_t REG_CURSOR_SIZE = 0x6C;          // width in bits 0-15, height in 16-31, each at most 32
constexpr uint32_t REG_CURSOR_COLOR_INDEX = 0x70;
constexpr uint32_t REG_CURSOR_COLOR_DATA = 0x74;    // 00RRGGBB; the index moves on by one
constexpr uint32_t REG_CURSOR_IMAGE = 0x400;        // 32 rows of 32 bytes, a byte a pixel, four to a word

uint32_t barValue(const DisplayCard* card, int bar)
{
    const uint8_t* config = card->pci_config + 0x10 + bar * 4;
    return config[0] | (config[1] << 8) | (config[2] << 16) | ((uint32_t)config[3] << 24);
}

uint32_t romValue(const DisplayCard* card)
{
    const uint8_t* config = card->pci_config + 0x30;
    return config[0] | (config[1] << 8) | (config[2] << 16) | ((uint32_t)config[3] << 24);
}

void setConfig32(uint8_t* config, uint32_t reg, uint32_t value)
{
    for (int i = 0; i < 4; i++) {
        config[reg + i] = (uint8_t)(value >> (i * 8));
    }
}

// The frame buffer, the registers and the ROM where the BARs now say, with memory decoding on
void placeCard(Gossamer* machine, DisplayCard* card)
{
    // The card decodes a BAR as soon as it holds an address, whatever the command register says: Open
    // Firmware assigns them and leaves decoding off, and Mac OS's driver for it is ours (docs 09, section 2)
    const bool memory_on = true;
    const uint32_t frame = barValue(card, 0) & ~0xFu;
    const uint32_t registers = barValue(card, 1) & ~0xFu;
    const uint32_t rom = romValue(card);
    card->frame_base = memory_on && frame >= PCI_MEMORY_BASE && frame <= PCI_IO_BASE - FRAME_SIZE ? frame : 0;
    card->register_base = memory_on && registers >= PCI_MEMORY_BASE ? registers : 0;
    card->rom_base = memory_on && (rom & 1) && (rom & ~0x7FFu) >= PCI_MEMORY_BASE ? (rom & ~0x7FFu) : 0;
    Cpu* cpu = &machine->cpu;
    cpu->regions[card->region].base = card->frame_base;
    cpu->regions[card->region].size = card->frame_base != 0 ? card->vram_size : 0;
    mmuFlush(cpu);
    machineLog(machine, "card %: frame buffer at %, registers at %, ROM at %", (uint32_t)(card - machine->cards),
               card->frame_base, card->register_base);
}

uint32_t depthBit(uint32_t depth)
{
    return depth == 1 ? CARD_DEPTH_1 : depth == 8 ? CARD_DEPTH_8 : depth == 16 ? CARD_DEPTH_16
           : depth == 32 ? CARD_DEPTH_32 : 0;
}

// The mode in REG_WIDTH ... set, if the card has it at that depth and it fits
void commitMode(Gossamer* machine, DisplayCard* card, uint32_t value)
{
    card->on = false;
    if (value == 0) {
        return;
    }
    const uint32_t row_bytes = (card->width * card->depth / 8 + 31) & ~31u;
    for (uint32_t i = 0; i < card->mode_count; i++) {
        const CardMode* mode = &card->modes[i];
        if (mode->width == card->width && mode->height == card->height && (mode->depths & depthBit(card->depth)) &&
            card->offset + row_bytes * card->height <= card->vram_size) {
            card->row_bytes = row_bytes;
            card->on = true;
            machineLog(machine, "card: mode % x % in % bits", card->width, card->height, card->depth);
            return;
        }
    }
    machineLog(machine, "card: no mode % x % in % bits", card->width, card->height, card->depth);
}

uint32_t registerRead(const DisplayCard* card, uint32_t offset)
{
    const CardMode* mode = card->selected < card->mode_count ? &card->modes[card->selected] : nullptr;
    switch (offset) {
        case REG_MAGIC:
            return MAGIC;
        case REG_VERSION:
            return VERSION;
        case REG_MODE_COUNT:
            return card->mode_count;
        case REG_MODE_SELECT:
            return card->selected;
        case REG_MODE_WIDTH:
            return mode != nullptr ? mode->width : 0;
        case REG_MODE_HEIGHT:
            return mode != nullptr ? mode->height : 0;
        case REG_MODE_DEPTHS:
            return mode != nullptr ? mode->depths : 0;
        case REG_VRAM_SIZE:
            return card->vram_size;
        case REG_WIDTH:
            return card->width;
        case REG_HEIGHT:
            return card->height;
        case REG_DEPTH:
            return card->depth;
        case REG_ROW_BYTES:
            return card->row_bytes;
        case REG_COMMIT:
            return card->on ? 1 : 0;
        case REG_BLANK:
            return card->blanked ? 1 : 0;
        case REG_OFFSET:
            return card->offset;
        case REG_PALETTE_INDEX:
            return card->palette_index;
        case REG_VBL_ENABLE:
            return card->vbl_enabled ? 1 : 0;
        case REG_VBL_STATUS:
            return card->vbl_pending ? 1 : 0;
        case REG_CURSOR_X:
            return (uint32_t)card->cursor_x;
        case REG_CURSOR_Y:
            return (uint32_t)card->cursor_y;
        case REG_CURSOR_VISIBLE:
            return card->cursor_visible ? 1 : 0;
        case REG_CURSOR_SIZE:
            return card->cursor_width | (card->cursor_height << 16);
        default:
            return 0;
    }
}

// A pointer register: true if `offset` is one
bool cursorWrite(DisplayCard* card, uint32_t offset, uint32_t value)
{
    if (offset >= REG_CURSOR_IMAGE && offset < REG_CURSOR_IMAGE + CARD_CURSOR_SIZE * CARD_CURSOR_SIZE) {
        uint8_t* pixels = &card->cursor_image[offset - REG_CURSOR_IMAGE];
        for (int i = 0; i < 4; i++) {
            pixels[i] = (uint8_t)(value >> (24 - i * 8));       // the leftmost pixel in the high byte
        }
    } else if (offset == REG_CURSOR_X) {
        card->cursor_x = (int32_t)value;
    } else if (offset == REG_CURSOR_Y) {
        card->cursor_y = (int32_t)value;
    } else if (offset == REG_CURSOR_VISIBLE) {
        card->cursor_visible = value != 0;
    } else if (offset == REG_CURSOR_SIZE) {
        const uint32_t width = value & 0xFFFF;
        const uint32_t height = value >> 16;
        card->cursor_width = width < CARD_CURSOR_SIZE ? width : CARD_CURSOR_SIZE;
        card->cursor_height = height < CARD_CURSOR_SIZE ? height : CARD_CURSOR_SIZE;
    } else if (offset == REG_CURSOR_COLOR_INDEX) {
        card->cursor_color_index = value & 0xFF;
    } else if (offset == REG_CURSOR_COLOR_DATA) {
        card->cursor_colors[card->cursor_color_index] = value & 0xFFFFFF;
        card->cursor_color_index = (card->cursor_color_index + 1) & 0xFF;
    } else {
        return false;
    }
    card->cursor_moves++;
    return true;
}

void registerWrite(Gossamer* machine, DisplayCard* card, uint32_t offset, uint32_t value)
{
    if (cursorWrite(card, offset, value)) {
        return;
    }
    card->changed = true;
    switch (offset) {
        case REG_MODE_SELECT:
            card->selected = value;
            break;
        case REG_WIDTH:
            card->width = value;
            break;
        case REG_HEIGHT:
            card->height = value;
            break;
        case REG_DEPTH:
            card->depth = value;
            break;
        case REG_COMMIT:
            commitMode(machine, card, value);
            break;
        case REG_BLANK:
            card->blanked = value != 0;
            break;
        case REG_OFFSET:
            card->offset = value;
            break;
        case REG_PALETTE_INDEX:
            card->palette_index = value & 0xFF;
            break;
        case REG_PALETTE_DATA: {
            uint8_t* entry = &card->palette[card->palette_index * 3];
            entry[0] = (uint8_t)(value >> 16);
            entry[1] = (uint8_t)(value >> 8);
            entry[2] = (uint8_t)value;
            card->palette_index = (card->palette_index + 1) & 0xFF;
            break;
        }
        case REG_VBL_ENABLE:
            card->vbl_enabled = value != 0;
            if (card->vbl_enabled) {
                timerSet(machine, TIMER_CARD_VBL, microseconds(machine, VBL_MICROSECONDS));
            } else {
                card->vbl_pending = false;
                heathrowSetIrq(machine, card->irq, false);
            }
            break;
        case REG_VBL_STATUS:
            if (value >= 2) {
                machineLog(machine, "card: the driver says %, Heathrow's mask %", value,
                           (uint32_t)machine->heathrow.irq_mask);   // its start-up steps (driver.c)
                break;
            }
            if (card->vbl_pending) {
                card->vbl_ticks++;
            }
            card->vbl_pending = false;
            heathrowSetIrq(machine, card->irq, false);
            break;
        default:
            break;
    }
}

}  // namespace

bool gossamerAttachCard(Gossamer* machine, int index, uint8_t* vram, uint32_t vram_size, const uint8_t* rom,
                        uint32_t rom_size)
{
    if (index < 0 || index >= CARD_COUNT) {
        return false;
    }
    DisplayCard* card = &machine->cards[index];
    Cpu* cpu = &machine->cpu;
    if (vram == nullptr || vram_size == 0 || vram_size > FRAME_SIZE || rom_size > ROM_WINDOW ||
        cpu->region_count == MAX_REGIONS) {
        return false;
    }
    memset(card, 0, sizeof(*card));
    card->irq = index == 0 ? CARD_IRQ_SLOT_B1 : CARD_IRQ_SLOT_A1;
    card->vram = vram;
    card->vram_size = vram_size;
    card->rom = rom;
    card->rom_size = rom_size;
    card->region = cpu->region_count;
    cpuAddRegion(cpu, 0, 0, vram, true);        // placeCard() gives it its address
    resetCard(machine, card);
    return true;
}

void gossamerCardAddMode(Gossamer* machine, int index, uint32_t width, uint32_t height, uint32_t depths)
{
    DisplayCard* card = &machine->cards[index];
    if (card->mode_count < CARD_MAX_MODES) {
        card->modes[card->mode_count++] = {(uint16_t)width, (uint16_t)height, depths};
    }
}

void resetCard(Gossamer* machine, DisplayCard* card)
{
    if (card->vram == nullptr) {
        return;
    }
    memset(card->pci_config, 0, sizeof(card->pci_config));
    setConfig32(card->pci_config, 0x00, VENDOR_DEVICE);
    setConfig32(card->pci_config, 0x08, CLASS_DISPLAY);
    card->pci_config[0x3D] = 1;                 // interrupt pin A
    card->on = false;
    card->blanked = false;
    card->vbl_enabled = false;
    card->vbl_pending = false;
    card->cursor_visible = false;
    card->cursor_width = 0;
    card->cursor_height = 0;
    card->cursor_moves++;
    placeCard(machine, card);
}

// A vertical blank: each card whose interrupt is on raises its line until the driver acknowledges it
void cardTimerFired(Gossamer* machine)
{
    bool any = false;
    for (int i = 0; i < CARD_COUNT; i++) {
        DisplayCard* card = &machine->cards[i];
        if (card->vram != nullptr && card->vbl_enabled) {
            card->vbl_pending = true;
            heathrowSetIrq(machine, card->irq, true);
            any = true;
        }
    }
    if (any) {
        timerSet(machine, TIMER_CARD_VBL, microseconds(machine, VBL_MICROSECONDS));
    }
}

void cardReset(Gossamer* machine)
{
    for (int i = 0; i < CARD_COUNT; i++) {
        resetCard(machine, &machine->cards[i]);
    }
}

bool cardConfigRead(Gossamer* machine, int index, uint32_t reg_number, uint8_t* value)
{
    const DisplayCard* card = &machine->cards[index];
    if (card->vram == nullptr) {
        return false;
    }
    *value = card->pci_config[reg_number];
    return true;
}

void cardConfigWrite(Gossamer* machine, int index, uint32_t reg_number, uint8_t value)
{
    DisplayCard* card = &machine->cards[index];
    if (card->vram == nullptr) {
        return;
    }
    uint8_t* config = card->pci_config;
    if (reg_number == 0x04 || reg_number == 0x0C || reg_number == 0x0D || reg_number == 0x3C) {
        config[reg_number] = value;
    } else if (reg_number >= 0x10 && reg_number < 0x18) {
        // The low bits of each range read as zero, which is how its size is found
        config[reg_number] = value;
        config[0x10] = 0;                   // BAR 0: 16 MB, so bits 0 to 23 read as zero
        config[0x11] = 0;
        config[0x12] = 0;
        config[0x14] = 0;                   // BAR 1: 4 KB, bits 0 to 11
        config[0x15] &= 0xF0;
    } else if (reg_number >= 0x30 && reg_number < 0x34) {
        config[reg_number] = value;
        config[0x31] &= (uint8_t)~((ROM_WINDOW - 1) >> 8) & 0xF8;
        config[0x32] &= (uint8_t)~((ROM_WINDOW - 1) >> 16);
        config[0x30] &= 0x01;               // the enable bit; the rest of the low bytes read as zero
    } else {
        return;
    }
    placeCard(machine, card);
}

bool cardRead(Gossamer* machine, uint32_t address, int size, uint32_t* value)
{
    for (int i = 0; i < CARD_COUNT; i++) {
        const DisplayCard* card = &machine->cards[i];
        if (card->vram == nullptr) {
            continue;
        }
        if (card->register_base != 0 && address - card->register_base < REGISTER_SIZE) {
            *value = registerRead(card, (address - card->register_base) & ~3u);
            return true;
        }
        if (card->rom_base != 0 && address - card->rom_base < ROM_WINDOW) {
            const uint32_t offset = address - card->rom_base;
            uint32_t result = 0;
            for (int b = 0; b < size; b++) {
                result = (result << 8) | (offset + b < card->rom_size ? card->rom[offset + b] : 0xFF);
            }
            *value = result;
            return true;
        }
    }
    return false;
}

bool cardWrite(Gossamer* machine, uint32_t address, int size, uint32_t value)
{
    (void)size;
    for (int i = 0; i < CARD_COUNT; i++) {
        DisplayCard* card = &machine->cards[i];
        if (card->vram == nullptr) {
            continue;
        }
        if (card->register_base != 0 && address - card->register_base < REGISTER_SIZE) {
            registerWrite(machine, card, (address - card->register_base) & ~3u, value);
            return true;
        }
        if (card->rom_base != 0 && address - card->rom_base < ROM_WINDOW) {
            return true;    // a write to the ROM changes nothing
        }
    }
    return false;
}

// True when the picture may have changed: a register said so, or the guest wrote to the frame buffer, which
// is seen as the ATI's is (ati_rage.cpp gossamerDisplayChanged): a write TLB entry for one of its pages exists
// only after a write, and is taken out again here so that the next one is noticed
bool gossamerCardChanged(Gossamer* machine, int index)
{
    bool whole = false;
    return gossamerCardDirty(machine, index, nullptr, 0, &whole);
}

// The same, and each page written is marked in `pages` (a bit a 4 KB page from the frame buffer's start, page
// 0 in the low bit of the first word, `page_count` pages); *whole when a register changed the picture, or a
// page written is beyond `pages`: then the whole picture is to be made again. An entry put out of the TLB by
// another page before this call takes its page's write with it, so a host that redraws only the pages marked
// still redraws the whole picture now and then.
bool gossamerCardDirty(Gossamer* machine, int index, uint32_t* pages, uint32_t page_count, bool* whole)
{
    DisplayCard* card = &machine->cards[index];
    Cpu* cpu = &machine->cpu;
    bool changed = card->changed;
    card->changed = false;
    *whole = changed;
    if (card->frame_base == 0) {
        return changed;
    }
    for (int mode = 0; mode < TLB_MODES; mode++) {
        TlbEntry* table = cpu->tlb_write_all[mode];
        for (int i = 0; i < TLB_SIZE; i++) {
            const uint32_t offset = table[i].physical_page - card->frame_base;
            if (table[i].tag == TLB_INVALID || offset >= card->vram_size) {
                continue;
            }
            table[i].tag = TLB_INVALID;
            changed = true;
            const uint32_t page = offset >> 12;
            if (page < page_count) {
                pages[page >> 5] |= 1u << (page & 31);
            } else {
                *whole = true;
            }
        }
    }
    return changed;
}

namespace {

// The pointer over row `y` of the picture, where `mode` says it is
void drawCursor(const DisplayCard* card, const DisplayMode* mode, uint32_t y, uint32_t* pixels)
{
    const int32_t line = (int32_t)y - mode->cursor_y;
    if (!mode->card_cursor || line < 0 || line >= (int32_t)mode->cursor_height) {
        return;
    }
    const uint8_t* image = &card->cursor_image[(uint32_t)line * CARD_CURSOR_SIZE];
    for (uint32_t i = 0; i < mode->cursor_width; i++) {
        const int32_t x = mode->cursor_x + (int32_t)i;
        if (x < 0 || x >= (int32_t)mode->width || image[i] == CARD_CURSOR_CLEAR) {
            continue;
        }
        pixels[x] = image[i] == CARD_CURSOR_INVERT ? pixels[x] ^ 0xFFFFFFu : card->cursor_colors[image[i]];
    }
}

}  // namespace

bool gossamerCardMode(const Gossamer* machine, int index, DisplayMode* mode)
{
    const DisplayCard* card = &machine->cards[index];
    if (card->vram == nullptr || !card->on) {
        return false;
    }
    memset(mode, 0, sizeof(*mode));
    mode->width = card->width;
    mode->height = card->height;
    mode->depth = card->depth;
    mode->green_bits = card->depth == 16 ? 5 : 8;
    mode->row_bytes = card->row_bytes;
    mode->offset = card->offset;
    mode->frame_microseconds = 16667;
    mode->blanked = card->blanked;
    // The pointer as it is now: a host draws a whole picture, or the rows of a move, with one place for it
    mode->card_cursor = card->cursor_visible && card->cursor_width != 0 && card->cursor_height != 0;
    mode->cursor_x = card->cursor_x;
    mode->cursor_y = card->cursor_y;
    mode->cursor_width = card->cursor_width;
    mode->cursor_height = card->cursor_height;
    return true;
}

void gossamerCardRow(const Gossamer* machine, int index, const DisplayMode* mode, uint32_t y, uint32_t* pixels)
{
    const DisplayCard* card = &machine->cards[index];
    const uint8_t* row = card->vram + mode->offset + (size_t)y * mode->row_bytes;
    if (mode->blanked) {
        memset(pixels, 0, mode->width * 4);
        return;
    }
    switch (mode->depth) {
        case 1:
            // QuickDraw's one bit: a set bit is black
            for (uint32_t x = 0; x < mode->width; x++) {
                pixels[x] = (row[x >> 3] & (0x80 >> (x & 7))) ? 0x000000u : 0xFFFFFFu;
            }
            break;
        case 8:
            for (uint32_t x = 0; x < mode->width; x++) {
                const uint8_t* entry = &card->palette[row[x] * 3];
                pixels[x] = ((uint32_t)entry[0] << 16) | ((uint32_t)entry[1] << 8) | entry[2];
            }
            break;
        case 16:
            for (uint32_t x = 0; x < mode->width; x++) {
                const uint32_t v = ((uint32_t)row[x * 2] << 8) | row[x * 2 + 1];     // x RRRRR GGGGG BBBBB
                const uint32_t r = (v >> 10) & 31;
                const uint32_t g = (v >> 5) & 31;
                const uint32_t b = v & 31;
                pixels[x] = ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
            }
            break;
        default:
            for (uint32_t x = 0; x < mode->width; x++) {
                const uint8_t* p = row + x * 4;                                       // x R G B
                pixels[x] = ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
            }
            break;
    }
    drawCursor(card, mode, y, pixels);
}

}  // namespace Emu68::PPC
