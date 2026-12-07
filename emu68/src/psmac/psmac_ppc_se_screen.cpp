/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The Power Macintosh's picture on the Macintosh SE's own screen: 512 by 342 pixels of one bit. The
// display part (psmac_ppc_display.cpp) hands over every row of a frame as 00RRGGBB pixels with the
// hardware cursor drawn in; here each pixel becomes black or white (pure colours exactly, mid-tones by
// an ordered dither) and the frame is brought to the SE's size in one of three ways, mac.sescreen=:
//   pan    (the default) a window of 512 by 342 on the picture that follows the pointer, or, while the
//          guest shows no pointer, the lowest rows that changed (Open Firmware's prompt)
//   crop   the top left 512 by 342
//   scale  the whole picture squeezed onto the screen (grey levels averaged, then made black and white)
// The result goes to Aurora68's row feeder (psmac_se_mark, psmac_board_se.c), which sends the rows that
// changed into the SE's video RAM from the bus core. docs/ppc/06-se.md, section 3.

#include <stdint.h>

#include "support.h"

#include "psmac_ppc.hpp"

extern "C" {
void psmac_se_mark(const uint8_t* frame, uint32_t width, uint32_t height, uint32_t rowbytes, uint32_t depth);
}

namespace Emu68::PPC {

namespace {

constexpr uint32_t SE_WIDTH = 512;
constexpr uint32_t SE_HEIGHT = 342;
constexpr uint32_t SE_ROW_BYTES = SE_WIDTH / 8;
constexpr uint32_t MAX_WIDTH = 2560;            // psmac_ppc_display.cpp's limits
constexpr uint32_t MAX_HEIGHT = 1600;
constexpr uint32_t MAX_ROW_BYTES = MAX_WIDTH / 8;

// Luminance at or above WHITE_LEVEL is white, at or below BLACK_LEVEL black; between them the dither
// decides. The Platinum appearance's lightest grey (DD) is white, so that menus and window titles are
// clean; its next (CC) and everything darker down to 28 gets a pattern.
constexpr uint32_t WHITE_LEVEL = 216;
constexpr uint32_t BLACK_LEVEL = 40;
// Without the dither: darker than MONO_GREY_LOW black, lighter than MONO_GREY_HIGH white, between a checkerboard
constexpr uint32_t MONO_GREY_LOW = 110;
constexpr uint32_t MONO_GREY_HIGH = 200;
constexpr uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

constexpr uint32_t POINTER_MARGIN = 24;         // pan: the pointer is kept this far inside the window
constexpr uint32_t POINTER_SIZE = 16;
constexpr uint32_t TEXT_MARGIN = 8;             // pan without a pointer: this much beyond the changed rows

enum ScreenMode {
    SCREEN_OFF,
    SCREEN_PAN,
    SCREEN_CROP,
    SCREEN_SCALE,
};

// The monitors' sense codes (docs/ppc/04-display.md): the 13 inch RGB display for Open Firmware, the 12 inch
// RGB display for Mac OS
constexpr uint8_t FIRMWARE_SENSE = 6;
constexpr uint8_t FIRMWARE_EXTENDED_SENSE = 0x2B;
constexpr uint8_t SYSTEM_SENSE = 2;
constexpr uint8_t SYSTEM_EXTENDED_SENSE = 0x21;

ScreenMode screen_mode = SCREEN_OFF;
uint8_t firmware_sense = FIRMWARE_SENSE;
uint8_t firmware_extended_sense = FIRMWARE_EXTENDED_SENSE;
bool fixed_monitor;                             // mac.monitor=: no change after Open Firmware
bool monitor_switched;
uint8_t thresholds[4][4];                       // a pixel darker than its place's threshold is black

// The whole picture in one bit a pixel at the guest's size (1 is black, as in the SE's video RAM), kept
// from frame to frame so that the rows that changed are known
uint8_t mono[MAX_HEIGHT][MAX_ROW_BYTES];
uint8_t se_frame[SE_HEIGHT * SE_ROW_BYTES];
uint32_t scale_sums[SE_HEIGHT][SE_WIDTH];       // scale: luminance times weight, 256 a full pixel
uint16_t scale_line[SE_WIDTH];

// What changed in the frame in hand, among rows that are not one flat colour
bool frame_changed;
uint32_t changed_top;
uint32_t changed_bottom;
uint32_t changed_left;
uint32_t changed_right;

uint32_t view_x;
uint32_t view_y;
uint32_t mode_width;
uint32_t mode_height;
uint32_t frames;
uint32_t view_moves;
bool said_mode;

uint32_t luminance(uint32_t rgb)
{
    return (((rgb >> 16) & 0xFF) * 77 + ((rgb >> 8) & 0xFF) * 150 + (rgb & 0xFF) * 29) >> 8;
}

bool isBlack(uint32_t level, uint32_t x, uint32_t y)
{
    if (level >= WHITE_LEVEL) {
        return false;
    }
    if (level <= BLACK_LEVEL) {
        return true;
    }
    return level < thresholds[y & 3][x & 3];
}

// pan and crop: the row in one bit at the guest's size
void monoRow(uint32_t width, uint32_t y, const uint32_t* pixels)
{
    uint8_t row[MAX_ROW_BYTES];
    const uint32_t row_bytes = (width + 7) / 8;
    uint32_t first = row_bytes;
    uint32_t last = 0;
    bool flat = true;
    for (uint32_t i = 0; i < row_bytes; i++) {
        uint32_t bits = 0;
        for (uint32_t bit = 0; bit < 8; bit++) {
            const uint32_t x = i * 8 + bit;
            // The last byte of a width that is no multiple of 8 is filled with black, as beyond the edge
            const bool black = x >= width || isBlack(luminance(pixels[x]), x, y);
            bits = (bits << 1) | (black ? 1 : 0);
        }
        row[i] = (uint8_t)bits;
        if (row[i] != row[0] || (row[0] != 0 && row[0] != 0xFF)) {
            flat = false;
        }
        if (row[i] != mono[y][i]) {
            if (first == row_bytes) {
                first = i;
            }
            last = i;
        }
    }
    if (first == row_bytes) {
        return;
    }
    memcpy(mono[y], row, row_bytes);
    if (flat) {
        return;
    }
    if (!frame_changed) {
        frame_changed = true;
        changed_top = y;
        changed_left = first * 8;
        changed_right = last * 8 + 7;
    }
    changed_bottom = y;
    if (first * 8 < changed_left) {
        changed_left = first * 8;
    }
    if (last * 8 + 7 > changed_right) {
        changed_right = last * 8 + 7;
    }
}

// scale: the row's grey levels brought to the SE's width, then shared out among the SE rows it covers.
// An axis on which the picture is no larger than the SE's screen is not scaled but centred.
void scaleRow(uint32_t width, uint32_t height, uint32_t y, const uint32_t* pixels)
{
    if (width > SE_WIDTH) {
        uint32_t sums[SE_WIDTH];
        memset(sums, 0, sizeof(sums));
        for (uint32_t x = 0; x < width; x++) {
            const uint32_t level = luminance(pixels[x]);
            const uint32_t start = (uint32_t)((uint64_t)x * SE_WIDTH * 256 / width);
            const uint32_t end = (uint32_t)((uint64_t)(x + 1) * SE_WIDTH * 256 / width);
            const uint32_t a = start >> 8;
            const uint32_t b = (end - 1) >> 8;
            if (a == b) {
                sums[a] += level * (end - start);
            } else {
                sums[a] += level * ((a + 1) * 256 - start);
                sums[b] += level * (end - b * 256);
            }
        }
        for (uint32_t x = 0; x < SE_WIDTH; x++) {
            scale_line[x] = (uint16_t)(sums[x] >> 8);
        }
    } else {
        const uint32_t left = (SE_WIDTH - width) / 2;
        memset(scale_line, 0, sizeof(scale_line));
        for (uint32_t x = 0; x < width; x++) {
            scale_line[left + x] = (uint16_t)luminance(pixels[x]);
        }
    }
    uint32_t a = y;
    uint32_t b = y;
    uint32_t weight_a = 256;
    uint32_t weight_b = 0;
    if (height > SE_HEIGHT) {
        const uint32_t start = (uint32_t)((uint64_t)y * SE_HEIGHT * 256 / height);
        const uint32_t end = (uint32_t)((uint64_t)(y + 1) * SE_HEIGHT * 256 / height);
        a = start >> 8;
        b = (end - 1) >> 8;
        weight_a = a == b ? end - start : (a + 1) * 256 - start;
        weight_b = a == b ? 0 : end - b * 256;
    } else {
        a += (SE_HEIGHT - height) / 2;
        b = a;
    }
    if (a >= SE_HEIGHT || b >= SE_HEIGHT) {
        return;
    }
    for (uint32_t x = 0; x < SE_WIDTH; x++) {
        scale_sums[a][x] += scale_line[x] * weight_a;
    }
    if (weight_b != 0) {
        for (uint32_t x = 0; x < SE_WIDTH; x++) {
            scale_sums[b][x] += scale_line[x] * weight_b;
        }
    }
}

void scaleFrame()
{
    for (uint32_t y = 0; y < SE_HEIGHT; y++) {
        uint8_t* out = se_frame + y * SE_ROW_BYTES;
        for (uint32_t i = 0; i < SE_ROW_BYTES; i++) {
            uint32_t bits = 0;
            for (uint32_t bit = 0; bit < 8; bit++) {
                const uint32_t x = i * 8 + bit;
                bits = (bits << 1) | (isBlack(scale_sums[y][x] >> 8, x, y) ? 1 : 0);
            }
            out[i] = (uint8_t)bits;
        }
    }
    memset(scale_sums, 0, sizeof(scale_sums));
}

// Moves a window's origin on one axis so that [low, high] is inside it, the low end winning when the
// range is longer than the window
uint32_t follow(uint32_t origin, uint32_t window, uint32_t extent, uint32_t low, uint32_t high)
{
    if (extent <= window) {
        return 0;
    }
    if (high >= origin + window) {
        origin = high + 1 - window;
    }
    if (low < origin) {
        origin = low;
    }
    return origin > extent - window ? extent - window : origin;
}

// pan: where the window goes for this frame
void chooseView(const Gossamer* machine, const DisplayMode* mode)
{
    const uint32_t old_x = view_x;
    const uint32_t old_y = view_y;
    if (screen_mode == SCREEN_CROP) {
        view_x = 0;
        view_y = 0;
    } else if (mode->card_cursor) {
        // The display card's pointer, where the mode says it is (docs/ppc/09-display-card.md section 4)
        const uint32_t x = mode->cursor_x > 0 ? (uint32_t)mode->cursor_x : 0;
        const uint32_t y = mode->cursor_y > 0 ? (uint32_t)mode->cursor_y : 0;
        view_x = follow(view_x, SE_WIDTH, mode->width, x > POINTER_MARGIN ? x - POINTER_MARGIN : 0,
                        x + mode->cursor_width + POINTER_MARGIN);
        view_y = follow(view_y, SE_HEIGHT, mode->height, y > POINTER_MARGIN ? y - POINTER_MARGIN : 0,
                        y + mode->cursor_height + POINTER_MARGIN);
    } else if (mode->cursor_visible) {
        // The chip's cursor position register: horizontal in bits 0-10, vertical in bits 16-26
        const uint32_t position = machine->rage.regs[0x06C >> 2];
        const uint32_t x = position & 0x7FF;
        const uint32_t y = (position >> 16) & 0x7FF;
        view_x = follow(view_x, SE_WIDTH, mode->width, x > POINTER_MARGIN ? x - POINTER_MARGIN : 0,
                        x + POINTER_SIZE + POINTER_MARGIN);
        view_y = follow(view_y, SE_HEIGHT, mode->height, y > POINTER_MARGIN ? y - POINTER_MARGIN : 0,
                        y + POINTER_SIZE + POINTER_MARGIN);
    } else if (frame_changed) {
        view_x = follow(view_x, SE_WIDTH, mode->width, changed_left > TEXT_MARGIN ? changed_left - TEXT_MARGIN : 0,
                        changed_right + TEXT_MARGIN);
        view_y = follow(view_y, SE_HEIGHT, mode->height, changed_top > TEXT_MARGIN ? changed_top - TEXT_MARGIN : 0,
                        changed_bottom + TEXT_MARGIN);
    } else {
        view_x = follow(view_x, SE_WIDTH, mode->width, view_x, view_x);
        view_y = follow(view_y, SE_HEIGHT, mode->height, view_y, view_y);
    }
    if (view_x != old_x || view_y != old_y) {
        view_moves++;
    }
}

// Eight pixels of a row of the one-bit picture starting at pixel `x`, black beyond its edges
uint32_t monoBits(const uint8_t* row, uint32_t width, int32_t x)
{
    if (x <= -8 || x >= (int32_t)width) {
        return 0xFF;
    }
    const uint32_t row_bytes = (width + 7) / 8;
    if (x < 0) {
        return ((0xFF00u | row[0]) >> (uint32_t)(x + 8)) & 0xFF;
    }
    const uint32_t byte = (uint32_t)x >> 3;
    const uint32_t shift = (uint32_t)x & 7;
    const uint32_t next = byte + 1 < row_bytes ? row[byte + 1] : 0xFF;
    return (((uint32_t)row[byte] << 8 | next) >> (8 - shift)) & 0xFF;
}

void windowFrame(const DisplayMode* mode)
{
    // A picture smaller than the SE's screen on an axis sits in its middle
    const int32_t left = mode->width >= SE_WIDTH ? (int32_t)view_x : -(int32_t)((SE_WIDTH - mode->width) / 2);
    const int32_t top = mode->height >= SE_HEIGHT ? (int32_t)view_y : -(int32_t)((SE_HEIGHT - mode->height) / 2);
    for (uint32_t y = 0; y < SE_HEIGHT; y++) {
        uint8_t* out = se_frame + y * SE_ROW_BYTES;
        const int32_t source_y = top + (int32_t)y;
        if (source_y < 0 || source_y >= (int32_t)mode->height) {
            memset(out, 0xFF, SE_ROW_BYTES);
            continue;
        }
        const uint8_t* row = mono[source_y];
        if (left >= 0 && (left & 7) == 0 && (uint32_t)left + SE_WIDTH <= mode->width) {
            memcpy(out, row + (left >> 3), SE_ROW_BYTES);
            continue;
        }
        for (uint32_t i = 0; i < SE_ROW_BYTES; i++) {
            out[i] = (uint8_t)monoBits(row, mode->width, left + (int32_t)(i * 8));
        }
    }
}

}  // namespace

bool seScreenActive()
{
    return screen_mode != SCREEN_OFF;
}

// At the start, before the machine runs: mac.sescreen=, and the monitor the Macintosh is told it has.
// Apple's 12 inch RGB display makes Mac OS choose 512 by 384, the SE's width.
void seScreenInit(Gossamer* machine)
{
    // The board is asked of the options: the bus core, which sets psmac_board_se, may not have read them yet
    if (!optionIs("mac.board", "se") || (machine->rage.vram == nullptr && machine->cards[0].vram == nullptr)) {
        return;
    }
    const char* option = psmac_option("mac.sescreen");
    const char* name = "pan";
    screen_mode = SCREEN_PAN;
    if (option != nullptr && option[0] == 'c') {
        screen_mode = SCREEN_CROP;
        name = "crop";
    } else if (option != nullptr && option[0] == 's') {
        screen_mode = SCREEN_SCALE;
        name = "scale";
    } else if (option != nullptr && option[0] == 'o') {
        screen_mode = SCREEN_OFF;
        kprintf("[PPC:SE] screen: mac.sescreen=off, the SE's screen is left alone and the monitor is the usual one\n");
        return;
    }
    // mac.sedither=pattern: the greys as an ordered dither, as before; otherwise each pixel black or white by
    // itself against one level, the original Macintosh's look (with the classic appearance's black
    // highlight: docs/ppc/06-se.md section 13)
    const char* dither = psmac_option("mac.sedither");
    const bool pattern = dither != nullptr && dither[0] == 'p';
    for (uint32_t y = 0; y < 4; y++) {
        for (uint32_t x = 0; x < 4; x++) {
            // Without the dither: three bands. Mid greys (disabled text and menu items, smoothed type's edges)
            // become a 50 % checkerboard, the original Macintosh's grey, instead of vanishing into white
            const uint32_t dithered = BLACK_LEVEL + (BAYER[y][x] * 2 + 1) * (WHITE_LEVEL - BLACK_LEVEL) / 32;
            const uint32_t banded = ((x + y) & 1) ? MONO_GREY_HIGH : MONO_GREY_LOW;
            thresholds[y][x] = (uint8_t)(pattern ? dithered : banded);
        }
    }
    memset(mono, 0xFF, sizeof(mono));
    const char* monitor = psmac_option("mac.monitor");
    if (monitor != nullptr) {
        // mac.monitor=SENSE,EXTENDED in hexadecimal: one monitor for Open Firmware and Mac OS alike
        uint32_t values[2] = {0, 0};
        int index = 0;
        for (const char* p = monitor; *p != 0 && *p != ' ' && index < 2; p++) {
            const uint32_t c = (uint32_t)(*p | 32);
            if (*p == ',') {
                index++;
            } else if (*p >= '0' && *p <= '9') {
                values[index] = values[index] * 16 + (uint32_t)(*p - '0');
            } else if (c >= 'a' && c <= 'f') {
                values[index] = values[index] * 16 + c - 'a' + 10;
            }
        }
        fixed_monitor = true;
        firmware_sense = (uint8_t)values[0];
        firmware_extended_sense = (uint8_t)values[1];
    }
    kprintf("[PPC:SE] screen: the Macintosh's picture goes to the SE's screen in one bit, mac.sescreen=%s (pan, crop, "
            "scale or off); the monitor it is told of: %s\n", name,
            fixed_monitor ? "as mac.monitor says"
                          : "a 13 inch RGB display while Open Firmware starts (640 by 480), then the 12 inch RGB "
                            "display, of which Mac OS takes 512 by 384");
}

// At every start of the machine, before its first instruction: the monitor Open Firmware is to find
void seScreenStart(Gossamer* machine)
{
    if (screen_mode == SCREEN_OFF) {
        return;
    }
    gossamerSetMonitor(machine, firmware_sense, firmware_extended_sense);
    monitor_switched = fixed_monitor;
}

// On the core that runs the machine, between runs. Open Firmware reads the monitor's sense lines before it
// sets its mode and never again; once its picture is up the monitor becomes the 12 inch RGB display, which
// the Mac OS ROM's driver finds when it starts. (With that display from the start Open Firmware says "Mode
// not supported" and takes the serial port as its console: docs/ppc/06-se.md, section 3.)
void seScreenTick(Gossamer* machine)
{
    if (screen_mode == SCREEN_OFF || monitor_switched) {
        return;
    }
    DisplayMode mode;
    if (gossamerDisplayMode(machine, &mode) && !mode.blanked) {
        monitor_switched = true;
        gossamerSetMonitor(machine, SYSTEM_SENSE, SYSTEM_EXTENDED_SENSE);
    }
}

// On the display's service core: one row of the frame in hand, as gossamerDisplayRow gave it
void seScreenRow(const DisplayMode* mode, uint32_t y, const uint32_t* pixels)
{
    if (screen_mode == SCREEN_OFF || mode->width > MAX_WIDTH || y >= MAX_HEIGHT) {
        return;
    }
    if (screen_mode == SCREEN_SCALE) {
        scaleRow(mode->width, mode->height, y, pixels);
    } else {
        monoRow(mode->width, y, pixels);
    }
}

// The frame is complete: the SE's 512 by 342 are made from it and given to the row feeder
void seScreenFrame(const Gossamer* machine, const DisplayMode* mode)
{
    if (screen_mode == SCREEN_OFF || mode->width > MAX_WIDTH || mode->height > MAX_HEIGHT) {
        return;
    }
    if (mode->width != mode_width || mode->height != mode_height || !said_mode) {
        said_mode = true;
        mode_width = mode->width;
        mode_height = mode->height;
        view_x = 0;
        view_y = 0;
        kprintf("[PPC:SE] screen: %ux%u in %u bits becomes 512x342 in one bit: %s\n", mode->width, mode->height,
                mode->depth,
                mode->width <= SE_WIDTH && mode->height <= SE_HEIGHT ? "it fits, in the middle of the screen"
                : screen_mode == SCREEN_SCALE ? "squeezed (mac.sescreen=scale)"
                : screen_mode == SCREEN_CROP ? "its top left corner (mac.sescreen=crop)"
                : "a window that follows the pointer (mac.sescreen=pan)");
    }
    if (screen_mode == SCREEN_SCALE) {
        scaleFrame();
    } else {
        chooseView(machine, mode);
        windowFrame(mode);
    }
    frame_changed = false;
    frames++;
    psmac_se_mark(se_frame, SE_WIDTH, SE_HEIGHT, SE_ROW_BYTES, 1);
}

void seScreenReport()
{
    if (screen_mode == SCREEN_OFF) {
        return;
    }
    kprintf("[PPC:SE]   screen: %u frames reduced for the SE, the window at %u, %u of %ux%u (moved %u times)\n", frames,
            view_x, view_y, mode_width, mode_height, view_moves);
    frames = 0;
}

}  // namespace Emu68::PPC
