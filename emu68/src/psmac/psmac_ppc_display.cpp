/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The Power Macintosh's screen on the Pi's HDMI output. The machine's display (src/ppcsys/ati_rage.cpp, or the
// display card of our own, display_card.cpp) gives the mode the guest has set and each row as 00RRGGBB
// pixels; a service core copies them into the VideoCore's frame buffer, made the HDMI mode's shape with the
// guest's picture in its middle (psmac_vc_setup, as Aurora68's second display makes its own), rows for a part of a
// millisecond a turn so that the USB polls beside it keep their time. A frame is converted only when the machine
// says its picture changed, and a row is written and flushed only when it differs from what the buffer holds.
// With a display card of our own the machine also says which pages of its frame buffer were written: those rows
// (and the rows of the card's pointer) go first, up to 60 times a second, between the whole pictures, which at
// 2560x1440 take a fifth of a second (docs/ppc/09-display-card.md section 5). Until the guest sets a mode HDMI
// shows the kernel's splash (or its log). docs/ppc/05-kernel.md, section 8.

#include <stdint.h>

#include "support.h"

#include "psmac_ppc.hpp"

namespace Emu68::PPC {

namespace {

constexpr uint32_t MAX_WIDTH = 2560;              // the display card's largest: the Dell UP2716D's own size
constexpr uint32_t MAX_HEIGHT = 1600;
constexpr uint32_t TURN_MICROSECONDS = 300;      // rows converted in one turn of the service loop, at least one
constexpr uint32_t FRAMES_PER_SECOND = 30;
constexpr uint32_t TICKS_PER_SECOND = 60;       // how often the run loop asks the machine whether the picture changed
constexpr uint32_t PART_PASSES_PER_SECOND = 60; // the rows written and the card's pointer's, between whole pictures
constexpr uint32_t PAGE_COUNT = 4096;           // a display card's 16 MB of frame buffer in 4 KB pages
constexpr uint32_t PAGE_WORDS = PAGE_COUNT / 32;
constexpr uint32_t ROW_WORDS = MAX_HEIGHT / 32;

volatile uint32_t picture_sequence;             // advanced by the core that runs the machine
volatile uint32_t se_sequence;                  // with two display cards: the first's picture, the SE's screen
uint32_t written_pages[PAGE_WORDS];             // pages written: the machine core sets bits, this one takes them
uint64_t next_tick;
uint32_t se_done;                               // the service core's: the SE's picture it last made
uint32_t se_next_row;
bool se_in_hand;
DisplayMode se_mode;
uint32_t se_pixels[MAX_WIDTH];
uint32_t se_pointer_seen;                       // the machine core's: the first card's pointer changes it has passed on

// The service core's own
uint8_t* frame;                                 // the VideoCore's buffer through the kernel's alias
uint32_t frame_pitch;
uint32_t frame_width;
uint32_t frame_height;
uint32_t frame_depth;                           // 32, or 16 where the firmware gives no more (QEMU)
bool frame_swap;                                // red is the first byte of a pixel
DisplayMode shown_mode;
uint32_t converted_sequence;
uint32_t frame_sequence;                        // the sequence the frame in hand began with
uint32_t next_row;
uint32_t end_row;                               // the rows in hand end before this one
bool frame_in_hand;
uint32_t pointer_seen;                          // the cards' pointer changes the shown rows include
bool part_in_hand;                              // a part pass: the rows marked in part_rows, from part_row on
uint32_t part_rows[ROW_WORDS];
uint32_t part_row;
uint64_t next_part;
uint32_t part_passes;
uint32_t part_rows_converted;
uint32_t pointer_moves;
uint64_t busy_ticks;                            // counter ticks spent converting since the last report
uint64_t next_frame;
uint32_t pixels[MAX_WIDTH];
uint32_t frames;
uint32_t rows_written;
bool said_too_large;
uint32_t panel_width;                           // the HDMI mode (displaySetPanel); 0: not known
uint32_t panel_height;
uint32_t frame_x;                               // where the guest's picture is in the buffer
uint32_t frame_y;
bool hdmi_off;                                  // mac.hdmi=log or mac.console=hdmi: HDMI keeps the kernel's log
bool hdmi_asked;
bool any_frame;                                 // a frame has been converted since the start

// The remote control's screenshot (psmac_remote.c), taken on the service core a band of rows at a time
constexpr int SHOT_NONE = 0;
constexpr int SHOT_MACINTOSH = 1;               // the guest's picture, read as the picture on HDMI is
constexpr int SHOT_VIDEOCORE = 2;               // the VideoCore's buffer: the splash or the log before any picture
struct Shot {
    int source;
    DisplayMode mode;
    const uint8_t* base;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    bool swap;
};
Shot shot;
uint32_t shot_pixels[MAX_WIDTH];

bool sameMode(const DisplayMode* a, const DisplayMode* b)
{
    return a->width == b->width && a->height == b->height && a->depth == b->depth && a->row_bytes == b->row_bytes &&
           a->offset == b->offset && a->green_bits == b->green_bits && a->blanked == b->blanked;
}

// Every change to the display cards' pointers so far (DisplayCard::cursor_moves), read from the machine's core
uint32_t pointerCount(const Gossamer* machine)
{
    uint32_t count = 0;
    for (int i = 0; i < CARD_COUNT; i++) {
        count += __atomic_load_n(&machine->cards[i].cursor_moves, __ATOMIC_RELAXED);
    }
    return count;
}

// The rows a card's pointer covers in `mode`, [*first, *end): none when it is not shown
void pointerRows(const DisplayMode* mode, uint32_t* first, uint32_t* end)
{
    *first = 0;
    *end = 0;
    const int32_t top = mode->cursor_y < 0 ? 0 : mode->cursor_y;
    const int32_t bottom = mode->cursor_y + (int32_t)mode->cursor_height;
    if (!mode->card_cursor || bottom <= top || top >= (int32_t)mode->height) {
        return;
    }
    *first = (uint32_t)top;
    *end = bottom > (int32_t)mode->height ? mode->height : (uint32_t)bottom;
}

// A VideoCore buffer for the guest's picture; the firmware scales the whole buffer to the HDMI mode. It is
// made the mode's shape, the picture in its middle and black around it, so that a 4:3 picture keeps its shape
// on a 16:9 monitor instead of being stretched (mac.hdmiscale=stretch: the guest's size, as before;
// docs/ppc/05-kernel.md section 16)
bool makeFrame(uint32_t width, uint32_t height)
{
    uint32_t buffer_width = width;
    uint32_t buffer_height = height;
    const char* scale = psmac_option("mac.hdmiscale");
    const bool stretch = scale != nullptr && scale[0] == 's';
    if (!stretch && panel_width != 0 && panel_height != 0) {
        if ((uint64_t)panel_width * height > (uint64_t)width * panel_height) {
            buffer_width = (uint32_t)(((uint64_t)height * panel_width / panel_height + 1) & ~1ull);
        } else {
            buffer_height = (uint32_t)(((uint64_t)width * panel_height / panel_width + 1) & ~1ull);
        }
    }
    void* base = nullptr;
    uint32_t pitch = 0;
    uint32_t depth = psmac_vc_setup(buffer_width, buffer_height, 32, &base, &pitch);
    if (depth != 32 || pitch < buffer_width * 4) {
        depth = psmac_vc_setup(buffer_width, buffer_height, 16, &base, &pitch);
        depth = 16;
    }
    if (base == nullptr || pitch < buffer_width * (depth / 8)) {
        kprintf("[PPC] display: the VideoCore gave no frame buffer of %ux%u\n", buffer_width, buffer_height);
        return false;
    }
    frame_x = (buffer_width - width) / 2;
    frame_y = (buffer_height - height) / 2;
    frame = (uint8_t*)(KERNEL_ALIAS + ((uintptr_t)base & 0x3fffffffull));
    frame_pitch = pitch;
    frame_width = width;
    frame_height = height;
    frame_depth = depth;
    frame_swap = psmac_vc_pixel_order == 1;
    const char* swap = psmac_option("mac.vcswap");
    if (swap != nullptr && (swap[0] == '0' || swap[0] == '1')) {
        frame_swap = swap[0] == '1';
    }
    memset(frame, 0, (size_t)pitch * buffer_height);
    arm_flush_cache((uintptr_t)frame, pitch * buffer_height);
    psmac_display_recovery();       // the splash and the log leave the buffer to the picture (psmac_display.c)
    kprintf("[PPC] display: the Macintosh's screen is on HDMI, %ux%u in a VideoCore buffer of %ux%u (the mode "
            "%ux%u%s), %u bits, pitch %u, at %p\n", width, height, buffer_width, buffer_height, panel_width,
            panel_height, stretch ? ", stretched" : "", depth, pitch, base);
    return true;
}

// One row of the guest's picture into the buffer; true when the buffer's row changed
bool convertRow(const Gossamer* machine, const DisplayMode* mode, uint32_t y)
{
    gossamerDisplayRow(machine, mode, y, pixels);
    if (machine->cards[1].vram == nullptr) {
        seScreenRow(mode, y, pixels);   // the SE's own screen takes the same pixels (psmac_ppc_se_screen.cpp)
    }
    if (frame == nullptr) {
        return false;
    }
    uint8_t* row = frame + (size_t)(y + frame_y) * frame_pitch + (size_t)frame_x * (frame_depth / 8);
    bool changed = false;
    if (frame_depth == 32) {
        uint32_t* out = (uint32_t*)row;
        for (uint32_t x = 0; x < mode->width; x++) {
            const uint32_t rgb = pixels[x];
            const uint32_t swapped = (rgb & 0xFF00) | ((rgb >> 16) & 0xFF) | ((rgb & 0xFF) << 16);
            const uint32_t value = LE32(frame_swap ? swapped : rgb);
            if (out[x] != value) {
                out[x] = value;
                changed = true;
            }
        }
    } else {
        uint16_t* out = (uint16_t*)row;
        for (uint32_t x = 0; x < mode->width; x++) {
            const uint32_t rgb = pixels[x];
            const uint32_t rgb565 = ((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F);
            const uint16_t value = LE16((uint16_t)rgb565);
            if (out[x] != value) {
                out[x] = value;
                changed = true;
            }
        }
    }
    if (changed) {
        // The VideoCore reads memory, not this core's cache
        arm_flush_cache((uintptr_t)row, mode->width * (frame_depth / 8));
    }
    return changed;
}

}  // namespace

void displaySetPanel(uint32_t width, uint32_t height)
{
    panel_width = width;
    panel_height = height;
}

void displayTick(Gossamer* machine)
{
    const uint64_t now = COUNTER();
    if (now < next_tick) {
        return;
    }
    next_tick = now + COUNTER_FREQUENCY() / TICKS_PER_SECOND;
    seScreenTick(machine);
    if (machine->cards[1].vram != nullptr) {
        // The SE's card: its picture, or its pointer moved (the SE's whole picture is made again, it is small)
        const bool changed = gossamerCardChanged(machine, 0);
        if (changed || machine->cards[0].cursor_moves != se_pointer_seen) {
            se_pointer_seen = machine->cards[0].cursor_moves;
            __atomic_store_n(&se_sequence, se_sequence + 1, __ATOMIC_RELEASE);
        }
    }
    uint32_t pages[PAGE_WORDS] = {};
    bool whole = false;
    if (gossamerDisplayDirty(machine, pages, PAGE_COUNT, &whole)) {
        for (uint32_t i = 0; i < PAGE_WORDS; i++) {
            if (pages[i] != 0) {
                __atomic_fetch_or(&written_pages[i], pages[i], __ATOMIC_RELEASE);
            }
        }
        __atomic_store_n(&picture_sequence, picture_sequence + 1, __ATOMIC_RELEASE);
    }
}

namespace {

// With two display cards the SE's screen is the first's, HDMI the second's (docs/ppc/09-display-card.md): the
// first card's picture made for the SE, 64 rows a turn so that the USB polls on this core keep their time
void seCardService(const Gossamer* machine)
{
    constexpr uint32_t SE_ROWS_A_TURN = 64;
    if (!se_in_hand) {
        const uint32_t sequence = __atomic_load_n(&se_sequence, __ATOMIC_ACQUIRE);
        if (sequence == se_done || !gossamerCardMode(machine, 0, &se_mode) || se_mode.width > MAX_WIDTH) {
            return;
        }
        se_done = sequence;
        se_next_row = 0;
        se_in_hand = true;
    }
    for (uint32_t rows = 0; rows < SE_ROWS_A_TURN && se_next_row < se_mode.height; rows++, se_next_row++) {
        gossamerCardRow(machine, 0, &se_mode, se_next_row, se_pixels);
        seScreenRow(&se_mode, se_next_row, se_pixels);
    }
    if (se_next_row >= se_mode.height) {
        se_in_hand = false;
        seScreenFrame(machine, &se_mode);
    }
}

// Rows [first, end) of the picture marked for the part pass, as far as it has rows
void markRows(uint32_t first, uint32_t end)
{
    end = end > shown_mode.height ? shown_mode.height : end;
    for (uint32_t y = first; y < end; y++) {
        part_rows[y >> 5] |= 1u << (y & 31);
    }
}

// The rows of frame buffer page `page` in the picture shown
void markPage(uint32_t page)
{
    const uint64_t start = (uint64_t)page << 12;
    const uint64_t end = start + 4096;
    if (shown_mode.row_bytes == 0 || end <= shown_mode.offset) {
        return;
    }
    const uint64_t first = start <= shown_mode.offset ? 0 : (start - shown_mode.offset) / shown_mode.row_bytes;
    const uint64_t last = (end - 1 - shown_mode.offset) / shown_mode.row_bytes;
    if (first < shown_mode.height) {
        markRows((uint32_t)first, (uint32_t)(last + 1 > shown_mode.height ? shown_mode.height : last + 1));
    }
}

// The rows the guest wrote to and the rows the card's pointer left and is on now, converted before the rest of
// a whole picture (docs/ppc/09-display-card.md section 5). False when there is nothing to do.
bool startPartPass(const Gossamer* machine, uint64_t now)
{
    if (!any_frame || now < next_part) {
        return false;
    }
    next_part = now + COUNTER_FREQUENCY() / PART_PASSES_PER_SECOND;
    DisplayMode mode;
    if (!gossamerDisplayMode(machine, &mode) || !sameMode(&mode, &shown_mode)) {
        return false;               // a new mode, which a whole picture follows
    }
    memset(part_rows, 0, sizeof(part_rows));
    const uint32_t count = pointerCount(machine);
    if (count != pointer_seen) {
        pointer_seen = count;
        uint32_t first = 0;
        uint32_t end = 0;
        pointerRows(&shown_mode, &first, &end);
        markRows(first, end);
        pointerRows(&mode, &first, &end);
        markRows(first, end);
        pointer_moves++;
    }
    shown_mode = mode;              // the same mode, the pointer where it is now (a whole picture in hand too)
    for (uint32_t i = 0; i < PAGE_WORDS; i++) {
        if (__atomic_load_n(&written_pages[i], __ATOMIC_RELAXED) == 0) {
            continue;
        }
        uint32_t bits = __atomic_exchange_n(&written_pages[i], 0, __ATOMIC_ACQUIRE);
        while (bits != 0) {
            const uint32_t bit = (uint32_t)__builtin_ctz(bits);
            bits &= bits - 1;
            markPage(i * 32 + bit);
        }
    }
    for (uint32_t i = 0; i < ROW_WORDS; i++) {
        if (part_rows[i] != 0) {
            part_row = i * 32;
            part_in_hand = true;
            part_passes++;
            return true;
        }
    }
    return false;
}

// Rows of the part pass until `until`; false once it is done
bool partRows(const Gossamer* machine, uint64_t until)
{
    while (part_row < shown_mode.height) {
        const uint32_t word = part_rows[part_row >> 5] >> (part_row & 31);
        if (word == 0) {
            part_row = (part_row | 31) + 1;
            continue;
        }
        part_row += (uint32_t)__builtin_ctz(word);
        if (part_row >= shown_mode.height) {
            break;
        }
        if (convertRow(machine, &shown_mode, part_row)) {
            rows_written++;
        }
        part_rows_converted++;
        part_row++;
        bt_pi_uart_pump();
        if (COUNTER() >= until) {
            return part_row < shown_mode.height;
        }
    }
    return false;
}

}  // namespace

void displayService(const Gossamer* machine)
{
    if (machine->rage.vram == nullptr && machine->cards[0].vram == nullptr) {
        return;             // no display: neither the ATI nor a card of our own
    }
    if (machine->cards[1].vram != nullptr) {
        seCardService(machine);
    }
    const uint64_t now = COUNTER();
    const uint64_t until = now + COUNTER_FREQUENCY() * TURN_MICROSECONDS / 1000000;
    if (part_in_hand || startPartPass(machine, now)) {
        part_in_hand = partRows(machine, until);
        if (!part_in_hand && machine->cards[1].vram == nullptr) {
            seScreenFrame(machine, &shown_mode);     // with two cards the SE's screen has its own (seCardService)
        }
        busy_ticks += COUNTER() - now;
        return;
    }
    if (!frame_in_hand) {
        const uint32_t sequence = __atomic_load_n(&picture_sequence, __ATOMIC_ACQUIRE);
        const bool picture_due = now >= next_frame && !(any_frame && sequence == converted_sequence);
        if (!picture_due) {
            return;
        }
        next_frame = now + COUNTER_FREQUENCY() / FRAMES_PER_SECOND;
        pointer_seen = pointerCount(machine);       // before the mode: a later move is a pass of its own
        DisplayMode mode;
        if (!gossamerDisplayMode(machine, &mode)) {
            converted_sequence = sequence;
            return;                 // no mode yet (or none that can be shown): HDMI keeps what it has
        }
        if (mode.width > MAX_WIDTH || mode.height > MAX_HEIGHT || mode.width < 64 || mode.height < 64) {
            if (!said_too_large) {
                said_too_large = true;
                kprintf("[PPC] display: the guest's mode %ux%u is outside what HDMI is given (up to %ux%u)\n",
                        mode.width, mode.height, MAX_WIDTH, MAX_HEIGHT);
            }
            converted_sequence = sequence;
            return;
        }
        if (!hdmi_asked) {
            // As Aurora68's SE board has it: with mac.hdmi=log or mac.console=hdmi the log stays on HDMI and
            // the picture is on the SE's screen alone
            hdmi_asked = true;
            hdmi_off = seScreenActive() && (optionIs("mac.hdmi", "log") || optionIs("mac.console", "hdmi"));
            if (hdmi_off) {
                kprintf("[PPC] display: HDMI keeps the kernel's log (mac.hdmi=log or mac.console=hdmi); the "
                        "picture is on the SE's screen\n");
            }
        }
        if (!hdmi_off && (frame == nullptr || mode.width != frame_width || mode.height != frame_height)) {
            if (!makeFrame(mode.width, mode.height)) {
                if (!seScreenActive()) {
                    converted_sequence = sequence;
                    return;
                }
                hdmi_off = true;        // the SE's screen still gets the picture
            }
        }
        if (!sameMode(&mode, &shown_mode)) {
            kprintf("[PPC] display: %ux%u, %u bits a pixel%s\n", mode.width, mode.height, mode.depth,
                    mode.blanked ? ", blanked" : "");
        }
        shown_mode = mode;
        frame_sequence = sequence;
        next_row = 0;
        end_row = mode.height;
        frame_in_hand = true;
    }
    while (next_row < end_row) {
        if (convertRow(machine, &shown_mode, next_row)) {
            rows_written++;
        }
        next_row++;
        bt_pi_uart_pump();
        if (COUNTER() >= until) {
            break;
        }
    }
    busy_ticks += COUNTER() - now;
    if (next_row >= end_row) {
        frame_in_hand = false;
        if (machine->cards[1].vram == nullptr) {
            seScreenFrame(machine, &shown_mode);     // with two cards the SE's screen has its own (seCardService)
        }
        any_frame = true;
        converted_sequence = frame_sequence;
        frames++;
    }
}

// What a screenshot would be now, into `taken`: the guest's picture once it has set a mode, else (or
// with want_hdmi) what the VideoCore's buffer holds
int takeShot(Shot* taken, bool want_hdmi)
{
    taken->source = SHOT_NONE;
    const Gossamer* machine = runningMachine();
    if (!want_hdmi && machine != nullptr && (machine->rage.vram != nullptr || machine->cards[0].vram != nullptr) &&
        gossamerDisplayMode(machine, &taken->mode) && taken->mode.width >= 64 && taken->mode.height >= 64 &&
        taken->mode.width <= MAX_WIDTH && taken->mode.height <= MAX_HEIGHT) {
        taken->source = SHOT_MACINTOSH;
        taken->width = taken->mode.width;
        taken->height = taken->mode.height;
        taken->depth = taken->mode.depth;
        return taken->source;
    }
    if (frame != nullptr) {
        taken->base = frame + (size_t)frame_y * frame_pitch + (size_t)frame_x * (frame_depth / 8);
        taken->pitch = frame_pitch;
        taken->width = frame_width;
        taken->height = frame_height;
        taken->depth = frame_depth;
        taken->swap = frame_swap;
        taken->source = SHOT_VIDEOCORE;
        return taken->source;
    }
    uint8_t* console = nullptr;
    int depth = 0;
    int swap = 0;
    if (psmac_display_vc(&console, &taken->pitch, &taken->width, &taken->height, &depth, &swap) == 0 &&
        taken->width != 0 && taken->height != 0) {
        taken->base = console;
        taken->depth = (uint32_t)depth;
        taken->swap = swap != 0;
        taken->source = SHOT_VIDEOCORE;
    }
    return taken->source;
}

void displayReport()
{
    if (frame == nullptr && frames == 0) {
        kprintf("[PPC]   display: the guest has set no mode yet; HDMI shows the kernel's splash or log\n");
    } else {
        kprintf("[PPC]   display: %ux%u, %u bits, %u frames converted, %u part passes (%u rows), %u pointer moves, "
                "%u rows written, %u ms converting\n", shown_mode.width, shown_mode.height, shown_mode.depth,
                frames, part_passes, part_rows_converted, pointer_moves, rows_written,
                (uint32_t)(busy_ticks * 1000 / COUNTER_FREQUENCY()));
    }
    frames = 0;
    part_passes = 0;
    part_rows_converted = 0;
    pointer_moves = 0;
    rows_written = 0;
    busy_ticks = 0;
}

}  // namespace Emu68::PPC

// A screenshot begins: 1 the Macintosh's picture, 2 the VideoCore's buffer, 0 nothing to show. With `keep`
// the parameters are held for psmac_ppc_shot_row until the next one; without, this only looks.
int psmac_ppc_shot(uint32_t* width, uint32_t* height, uint32_t* depth, int want_hdmi, int keep)
{
    using namespace Emu68::PPC;

    Shot probe;
    Shot* taken = keep ? &shot : &probe;
    if (takeShot(taken, want_hdmi != 0) == SHOT_NONE) {
        return SHOT_NONE;
    }
    *width = taken->width;
    *height = taken->height;
    *depth = taken->depth;
    return taken->source;
}

// Row y of the screenshot begun last as R, G, B bytes, at most max_width pixels of it
void psmac_ppc_shot_row(uint32_t y, uint8_t* rgb, uint32_t max_width)
{
    using namespace Emu68::PPC;

    const uint32_t count = shot.width < max_width ? shot.width : max_width;
    const Gossamer* machine = runningMachine();
    if (shot.source == SHOT_MACINTOSH && machine != nullptr && y < shot.height) {
        gossamerDisplayRow(machine, &shot.mode, y, shot_pixels);
        for (uint32_t x = 0; x < count; x++) {
            const uint32_t pixel = shot_pixels[x];
            rgb[3 * x] = (uint8_t)(pixel >> 16);
            rgb[3 * x + 1] = (uint8_t)(pixel >> 8);
            rgb[3 * x + 2] = (uint8_t)pixel;
        }
        return;
    }
    if (shot.source != SHOT_VIDEOCORE || y >= shot.height) {
        memset(rgb, 0, (size_t)count * 3);
        return;
    }
    // Little-endian XRGB (or with red and blue swapped), or RGB565
    const uint8_t* row = shot.base + (size_t)y * shot.pitch;
    for (uint32_t x = 0; x < count; x++) {
        if (shot.depth == 32) {
            const uint8_t* pixel = row + 4 * x;
            rgb[3 * x] = shot.swap ? pixel[0] : pixel[2];
            rgb[3 * x + 1] = pixel[1];
            rgb[3 * x + 2] = shot.swap ? pixel[2] : pixel[0];
        } else {
            const uint32_t value = (uint32_t)row[2 * x] | (uint32_t)row[2 * x + 1] << 8;
            const uint32_t red = value >> 11;
            const uint32_t green = (value >> 5) & 63;
            const uint32_t blue = value & 31;
            rgb[3 * x] = (uint8_t)(red << 3 | red >> 2);
            rgb[3 * x + 1] = (uint8_t)(green << 2 | green >> 4);
            rgb[3 * x + 2] = (uint8_t)(blue << 3 | blue >> 2);
        }
    }
}
