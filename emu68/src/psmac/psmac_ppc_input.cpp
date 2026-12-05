/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The Pi's keyboards and mice as the Power Macintosh's ADB keyboard and mouse. Aurora68 turns every
// USB and Bluetooth report into key and pointer events (alice_psmac.c) and hands them to its virtual
// ADB devices (psmac_adb.c); with mac.cpu=ppc that hand-over ends here instead. The events arrive on
// a service core and the machine may only be touched on the core that runs it, so they wait in a ring
// that the run loop empties between two runs. The key codes and the rules (Caps Lock locks, the right
// button is a Command-click) are psmac_adb.c's. docs/ppc/05-kernel.md, section 4.

#include <stdint.h>

#include "support.h"

#include "psmac_ppc.hpp"

namespace Emu68::PPC {

namespace {

// alice_psmac.h's event types
constexpr uint32_t EVENT_KEY = 1;           // a: HID usage (0: modifiers), b: 1 down, 0 up, 2 repeat, c: modifiers
constexpr uint32_t EVENT_MOUSE = 2;         // a, b: movement, c: buttons or -1 for unchanged
constexpr uint32_t EVENT_MOUSE_ABSOLUTE = 4; // a, b: a point of the screen, c: buttons or -1 (the remote control's)
constexpr uint32_t EVENT_MAC_KEY = 5;       // a: Macintosh virtual key code, b: down, c: modifiers

constexpr uint32_t RING_SLOTS = 256;

struct InputEvent {
    uint32_t type;
    int32_t a;
    int32_t b;
    int32_t c;
};

InputEvent ring[RING_SLOTS];
volatile uint32_t ring_head;                // written by the producer
volatile uint32_t ring_tail;                // written by the consumer
volatile uint8_t producer_busy;             // core 1 lets keys go at an enumeration while core 3 may be posting
InputCounters counters;

// ADB key codes
constexpr uint8_t KEY_COMMAND = 0x37;
constexpr uint8_t KEY_SHIFT = 0x38;
constexpr uint8_t KEY_CAPS_LOCK = 0x39;
constexpr uint8_t KEY_OPTION = 0x3A;
constexpr uint8_t KEY_CONTROL = 0x36;
constexpr uint8_t KEY_RIGHT_SHIFT = 0x7B;
constexpr uint8_t KEY_RIGHT_OPTION = 0x7C;
constexpr uint8_t KEY_RIGHT_CONTROL = 0x7D;
constexpr uint8_t KEY_POWER = 0x7F;
constexpr uint8_t NO_KEY = 0xFF;

constexpr uint32_t HID_POWER = 0x66;

// USB HID keyboard usages to ADB key codes
constexpr uint8_t HID_TO_ADB[0x68] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03, 0x05, 0x04, 0x22, 0x26, 0x28, 0x25,     // A-L
    0x2E, 0x2D, 0x1F, 0x23, 0x0C, 0x0F, 0x01, 0x11, 0x20, 0x09, 0x0D, 0x07, 0x10, 0x06, 0x12, 0x13,     // M-Z, 1, 2
    0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C, 0x19, 0x1D, 0x24, 0x35, 0x33, 0x30, 0x31, 0x1B, 0x18, 0x21,     // 3-0, Return
    0x1E, 0x2A, 0x2A, 0x29, 0x27, 0x32, 0x2B, 0x2F, 0x2C, 0x39, 0x7A, 0x78, 0x63, 0x76, 0x60, 0x61,     // ] ... F1-F6
    0x62, 0x64, 0x65, 0x6D, 0x67, 0x6F, 0x69, 0x6B, 0x71, 0x72, 0x73, 0x74, 0x75, 0x77, 0x79, 0x3C,     // F7-F15, Help
    0x3B, 0x3D, 0x3E, 0x47, 0x4B, 0x43, 0x4E, 0x45, 0x4C, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,     // arrows, pad
    0x5B, 0x5C, 0x52, 0x41, 0x32, 0x6E, 0x7F, 0x51,                                                     // pad, power, =
};

// The modifier keys as one bit each, in the order of MODIFIER_KEYS
constexpr uint32_t MOD_CONTROL = 1;
constexpr uint32_t MOD_SHIFT = 2;
constexpr uint32_t MOD_OPTION = 4;
constexpr uint32_t MOD_COMMAND = 8;
constexpr uint32_t MOD_RIGHT_CONTROL = 16;
constexpr uint32_t MOD_RIGHT_SHIFT = 32;
constexpr uint32_t MOD_RIGHT_OPTION = 64;
constexpr uint8_t MODIFIER_KEYS[7] = {KEY_CONTROL,       KEY_SHIFT,       KEY_OPTION,      KEY_COMMAND,
                                      KEY_RIGHT_CONTROL, KEY_RIGHT_SHIFT, KEY_RIGHT_OPTION};

// The state of the two devices as the Pi's side has it
uint8_t hid_modifiers;                      // the keyboards' modifier byte
uint32_t modifiers_down;                    // the modifier keys the ADB keyboard has been told are down
uint32_t button_modifiers;                  // the modifiers a second or third mouse button adds
bool caps_lock;
uint32_t buttons;                           // the mice's buttons, bit 0 the first
bool board_button;                          // the button of the mouse on the SE's own ADB bus (psmac_ppc_se.cpp)
bool button_down;                           // what the ADB mouse has been told
uint32_t right_button_modifier = MOD_COMMAND;
bool options_read;

// The remote control's pointer (docs/ppc/05-kernel.md section 13). An ADB mouse only moves, and the
// Macintosh scales what it reports, so a point of the screen is reached by looking: Mac OS keeps the
// pointer's place in low memory (Mouse, $830: v then h), the walk reads it after every step and steps
// again until it is the point asked for. Where that place does not answer the steps (no Mac OS yet), the
// pointer is sent far enough up and left to be in its corner and walked from there by count, which is
// only as right as the Macintosh's scaling is 1.
constexpr uint32_t LOW_MEMORY_MOUSE = 0x830;
constexpr int32_t WALK_STEP = 4;            // counts a report when near, or without a place to read
constexpr int32_t WALK_STRIDE = 16;         // counts a report while far
constexpr int32_t WALK_NEAR = 48;           // pixels
constexpr int32_t HOME_MARGIN = 64;
constexpr int32_t HOME_WITHOUT_MODE = 2048;
constexpr uint32_t SETTLE_SLICES = 30;      // how long the Macintosh is given to move its pointer after a report
constexpr uint32_t DEAF_STEPS = 8;          // steps in a row that moved nothing: low memory is not Mac OS's
constexpr uint32_t WALK_SLICES = 7000;      // a walk is given up after this long
constexpr uint32_t POINTER_KNOWN_SECONDS = 3;   // by count: a click follows its move, a drag's steps each other
bool by_count;                              // low memory did not answer: the walk counts its own steps
bool pointer_known;                         // by count: the walk left the pointer at pointer_x, pointer_y a moment ago
int32_t pointer_x;
int32_t pointer_y;
int32_t target_x;
int32_t target_y;
int32_t seen_x;                             // the place read before the last step
int32_t seen_y;
uint32_t settle_slices;
uint32_t deaf_steps;
uint32_t walk_slices;
uint64_t pointer_time;
volatile bool walk_pending;
bool walk_buttons_pending;                  // the buttons of the event that asked for the walk, due at its end
uint32_t walk_buttons;
const uint8_t* guest_ram;
uint32_t guest_ram_size;

AdbDevice* findDevice(Gossamer* machine, AdbKind kind)
{
    for (int i = 0; i < machine->adb.device_count; i++) {
        if (machine->adb.devices[i].kind == kind) {
            return &machine->adb.devices[i];
        }
    }
    return nullptr;
}

void keyEvent(Gossamer* machine, uint8_t code, bool down)
{
    gossamerKeyEvent(machine, code, down);
    counters.keys++;
}

// The modifier keys as they should be down now: the keyboards' own, and the mouse buttons'. A keyboard
// with handler 3 has key codes of its own for the right-hand keys; with handler 2 they are the left ones.
void syncModifiers(Gossamer* machine)
{
    const AdbDevice* keyboard = findDevice(machine, ADB_KEYBOARD);
    const bool extended = keyboard != nullptr && keyboard->handler == 3;
    uint32_t want = button_modifiers;
    if (hid_modifiers & 0x01) {
        want |= MOD_CONTROL;
    }
    if (hid_modifiers & 0x02) {
        want |= MOD_SHIFT;
    }
    if (hid_modifiers & 0x04) {
        want |= MOD_OPTION;
    }
    if (hid_modifiers & 0x88) {
        want |= MOD_COMMAND;
    }
    if (hid_modifiers & 0x10) {
        want |= extended ? MOD_RIGHT_CONTROL : MOD_CONTROL;
    }
    if (hid_modifiers & 0x20) {
        want |= extended ? MOD_RIGHT_SHIFT : MOD_SHIFT;
    }
    if (hid_modifiers & 0x40) {
        want |= extended ? MOD_RIGHT_OPTION : MOD_OPTION;
    }
    for (int i = 0; i < 7; i++) {
        if ((want ^ modifiers_down) & (1u << i)) {
            keyEvent(machine, MODIFIER_KEYS[i], (want & (1u << i)) != 0);
        }
    }
    modifiers_down = want;
}

void key(Gossamer* machine, uint8_t code, bool down, uint8_t modifiers)
{
    if (code == KEY_CAPS_LOCK) {
        // It locks on an ADB keyboard: down when it engages, up when it lets go
        if (down) {
            caps_lock = !caps_lock;
            keyEvent(machine, KEY_CAPS_LOCK, caps_lock);
        }
        return;
    }
    if (code == KEY_POWER) {
        // The power key sends its code in both bytes of the keyboard's register (7F7F down, FFFF up)
        keyEvent(machine, KEY_POWER, down);
        keyEvent(machine, KEY_POWER, down);
        return;
    }
    if (down) {
        hid_modifiers = modifiers;
        syncModifiers(machine);
        keyEvent(machine, code, true);
    } else {
        keyEvent(machine, code, false);
        hid_modifiers = modifiers;
        syncModifiers(machine);
    }
}

// A Macintosh virtual key code (the remote control's) as the ADB keyboard sends it
uint8_t virtualToAdb(uint32_t code)
{
    switch (code) {
    case 0x7B:
        return 0x3B;
    case 0x7C:
        return 0x3C;
    case 0x7D:
        return 0x3D;
    case 0x7E:
        return 0x3E;
    case 0x37:
    case 0x38:
    case 0x3A:
    case 0x3B:
    case 0x3C:
    case 0x3D:
    case 0x3E:
        return NO_KEY;      // modifiers come from the modifier byte
    default:
        return code < 0x80 ? (uint8_t)code : NO_KEY;
    }
}

// A mouse with more buttons than one: the right button is a Command-click (mac.rightbutton=ctrl: Control,
// none: plain), the middle one an Option-click. The modifier goes down on the keyboard first and the
// button follows once the Macintosh has taken it; it comes up after the button.
void settleButtons(Gossamer* machine)
{
    const bool want = buttons != 0 || board_button;
    if (want && !button_down) {
        const uint32_t add = ((buttons & 2) ? right_button_modifier : 0) | ((buttons & 4) ? MOD_OPTION : 0);
        if (add != button_modifiers) {
            button_modifiers = add;
            syncModifiers(machine);
        }
        const AdbDevice* keyboard = findDevice(machine, ADB_KEYBOARD);
        if (add == 0 || keyboard == nullptr || keyboard->key_count == 0) {
            button_down = true;
            counters.button_changes++;
            gossamerMouseEvent(machine, 0, 0, true);
        }
    } else if (!want && button_down) {
        button_down = false;
        counters.button_changes++;
        gossamerMouseEvent(machine, 0, 0, false);
    } else if (!want && button_modifiers != 0) {
        const AdbDevice* mouse = findDevice(machine, ADB_MOUSE);
        if (mouse == nullptr || !mouse->changed) {
            button_modifiers = 0;
            syncModifiers(machine);
        }
    }
}

// Where Mac OS has the pointer; false when low memory holds no point of this screen
bool readPointer(const Gossamer* machine, int32_t* x, int32_t* y)
{
    DisplayMode mode;
    if (guest_ram == nullptr || guest_ram_size < LOW_MEMORY_MOUSE + 4 || !gossamerDisplayMode(machine, &mode)) {
        return false;
    }
    const uint8_t* mouse = guest_ram + LOW_MEMORY_MOUSE;
    *y = (int16_t)((uint16_t)mouse[0] << 8 | mouse[1]);
    *x = (int16_t)((uint16_t)mouse[2] << 8 | mouse[3]);
    return *x >= 0 && *y >= 0 && (uint32_t)*x < mode.width && (uint32_t)*y < mode.height;
}

void walkEnd()
{
    walk_pending = false;
    pointer_time = COUNTER();
    if (walk_buttons_pending) {
        walk_buttons_pending = false;
        buttons = walk_buttons;
    }
}

void moveBy(Gossamer* machine, int32_t x, int32_t y)
{
    counters.mouse_events++;
    counters.mouse_x += x;
    counters.mouse_y += y;
    gossamerMouseEvent(machine, x, y, button_down);
}

int32_t stepTowards(int32_t distance, int32_t most)
{
    return distance > most ? most : distance < -most ? -most : distance;
}

// The walk by count begins: the pointer into its corner, whatever it was
void walkFromCorner(Gossamer* machine)
{
    DisplayMode mode;
    const bool has_mode = gossamerDisplayMode(machine, &mode);
    moveBy(machine, -(has_mode ? (int32_t)mode.width + HOME_MARGIN : HOME_WITHOUT_MODE),
           -(has_mode ? (int32_t)mode.height + HOME_MARGIN : HOME_WITHOUT_MODE));
    pointer_x = 0;
    pointer_y = 0;
    pointer_known = true;
}

// The pointer's next step towards the remote control's point, once the Macintosh has taken the last one
void walkStep(Gossamer* machine)
{
    const AdbDevice* mouse = findDevice(machine, ADB_MOUSE);
    if (mouse == nullptr || ++walk_slices > WALK_SLICES) {
        walkEnd();
        return;
    }
    if (mouse->delta_x != 0 || mouse->delta_y != 0) {
        return;
    }
    if (by_count) {
        const int32_t step_x = stepTowards(target_x - pointer_x, WALK_STEP);
        const int32_t step_y = stepTowards(target_y - pointer_y, WALK_STEP);
        if (step_x == 0 && step_y == 0) {
            walkEnd();
            return;
        }
        pointer_x += step_x;
        pointer_y += step_y;
        moveBy(machine, step_x, step_y);
        return;
    }
    int32_t x = 0;
    int32_t y = 0;
    const bool readable = readPointer(machine, &x, &y);
    if (readable && x == seen_x && y == seen_y && ++settle_slices < SETTLE_SLICES) {
        return;             // the Macintosh has the report and has not moved its pointer yet
    }
    if (readable && x == target_x && y == target_y) {
        walkEnd();
        return;
    }
    if (!readable || (x == seen_x && y == seen_y && ++deaf_steps >= DEAF_STEPS)) {
        by_count = true;
        walkFromCorner(machine);
        return;
    }
    if (x != seen_x || y != seen_y) {
        deaf_steps = 0;
    }
    seen_x = x;
    seen_y = y;
    settle_slices = 0;
    const int32_t far_x = target_x - x;
    const int32_t far_y = target_y - y;
    moveBy(machine, stepTowards(far_x, far_x > WALK_NEAR || far_x < -WALK_NEAR ? WALK_STRIDE : WALK_STEP),
           stepTowards(far_y, far_y > WALK_NEAR || far_y < -WALK_NEAR ? WALK_STRIDE : WALK_STEP));
}

void pointerTo(Gossamer* machine, int32_t x, int32_t y, int32_t new_buttons)
{
    DisplayMode mode;
    if (gossamerDisplayMode(machine, &mode)) {
        x = x >= (int32_t)mode.width ? (int32_t)mode.width - 1 : x;
        y = y >= (int32_t)mode.height ? (int32_t)mode.height - 1 : y;
    }
    target_x = x < 0 ? 0 : x;
    target_y = y < 0 ? 0 : y;
    if (new_buttons != -1) {
        walk_buttons = (uint32_t)new_buttons & 7;
        walk_buttons_pending = true;
    }
    if (!walk_pending) {
        // Each walk asks low memory again: Mac OS may have started since the last one
        const bool counted = by_count && pointer_known &&
                             COUNTER() - pointer_time < COUNTER_FREQUENCY() * POINTER_KNOWN_SECONDS;
        by_count = counted;
        pointer_known = counted;
        seen_x = -1;
        seen_y = -1;
        settle_slices = 0;
        deaf_steps = 0;
        walk_slices = 0;
    }
    walk_pending = true;
}

// A mouse moved the pointer by hand: where the walk by count left it is no longer where it is
void pointerMovedByHand()
{
    pointer_known = false;
    if (walk_pending && by_count) {
        target_x = pointer_x;
        target_y = pointer_y;
    }
}

void readOptions()
{
    options_read = true;
    const char* option = psmac_option("mac.rightbutton");
    if (option != nullptr) {
        if ((option[0] | 32) == 'c' && (option[1] | 32) == 't') {
            right_button_modifier = MOD_CONTROL;
        } else if ((option[0] | 32) == 'n' || (option[0] | 32) == 'o' || option[0] == '0') {
            right_button_modifier = 0;
        }
    }
}

void deliver(Gossamer* machine, const InputEvent* event)
{
    switch (event->type) {
    case EVENT_KEY:
        if (event->b == 2) {
            break;          // the Pi side's key repeat: the Macintosh repeats ADB keys itself
        }
        if (event->a == 0) {
            hid_modifiers = (uint8_t)event->c;
            syncModifiers(machine);
        } else if ((uint32_t)event->a < sizeof(HID_TO_ADB) && HID_TO_ADB[event->a] != NO_KEY) {
            key(machine, HID_TO_ADB[event->a], event->b != 0, (uint8_t)event->c);
        }
        break;
    case EVENT_MAC_KEY:
        if (virtualToAdb((uint32_t)event->a) != NO_KEY) {
            key(machine, virtualToAdb((uint32_t)event->a), event->b != 0, (uint8_t)event->c);
        } else {
            hid_modifiers = (uint8_t)event->c;
            syncModifiers(machine);
        }
        break;
    case EVENT_MOUSE:
        if (event->c != -1) {
            buttons = (uint32_t)event->c & 7;
        }
        if (event->a != 0 || event->b != 0) {
            pointerMovedByHand();
            counters.mouse_events++;
            counters.mouse_x += event->a;
            counters.mouse_y += event->b;
            gossamerMouseEvent(machine, event->a, event->b, button_down);
        }
        settleButtons(machine);
        break;
    case EVENT_MOUSE_ABSOLUTE:
        pointerTo(machine, event->a, event->b, event->c);
        break;
    case EVENT_ADB_KEY:
        // A key of the keyboard on the SE's own ADB bus: its code is the Macintosh's already, modifiers and
        // Caps Lock included
        keyEvent(machine, (uint8_t)event->a, event->b != 0);
        if (event->a == KEY_POWER) {
            keyEvent(machine, KEY_POWER, event->b != 0);
        }
        break;
    case EVENT_ADB_MOUSE:
        board_button = event->c != 0;
        if (event->a != 0 || event->b != 0) {
            pointerMovedByHand();
            counters.mouse_events++;
            counters.mouse_x += event->a;
            counters.mouse_y += event->b;
            gossamerMouseEvent(machine, event->a, event->b, button_down);
        }
        settleButtons(machine);
        break;
    default:
        break;              // the scroll wheel: an ADB mouse has none
    }
}

}  // namespace

void inputDrain(Gossamer* machine)
{
    if (!options_read) {
        readOptions();
    }
    uint32_t tail = ring_tail;
    const uint32_t head = __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE);
    while (tail != head) {
        deliver(machine, &ring[tail % RING_SLOTS]);
        tail++;
    }
    __atomic_store_n(&ring_tail, tail, __ATOMIC_RELEASE);
    if (walk_pending) {
        walkStep(machine);
    }
    settleButtons(machine);
}

void inputGuestRam(const uint8_t* ram, uint32_t size)
{
    guest_ram = ram;
    guest_ram_size = size;
}

bool inputPointer(const Gossamer* machine, int32_t* x, int32_t* y)
{
    return readPointer(machine, x, y);
}

uint32_t inputBacklog(const Gossamer* machine)
{
    uint32_t waiting = __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE) - __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE);
    if (walk_pending) {
        waiting++;
    }
    for (int i = 0; i < machine->adb.device_count; i++) {
        const AdbDevice* device = &machine->adb.devices[i];
        if (device->kind == ADB_MOUSE && (device->delta_x != 0 || device->delta_y != 0)) {
            waiting++;
        }
    }
    return waiting;
}

const InputCounters* inputCounters()
{
    return &counters;
}

}  // namespace Emu68::PPC

// From alice_psmac.c through psmac_adb.c, on the service core (and core 1 at a USB enumeration): one event
void psmac_ppc_input(uint32_t type, int32_t a, int32_t b, int32_t c)
{
    using namespace Emu68::PPC;

    while (__atomic_test_and_set(&producer_busy, __ATOMIC_ACQUIRE)) {
        __asm__ volatile("yield");
    }
    const uint32_t head = ring_head;
    if (head - __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE) >= RING_SLOTS) {
        counters.dropped++;
    } else {
        InputEvent* event = &ring[head % RING_SLOTS];
        event->type = type;
        event->a = a;
        event->b = b;
        event->c = c;
        __atomic_store_n(&ring_head, head + 1, __ATOMIC_RELEASE);
    }
    __atomic_clear(&producer_busy, __ATOMIC_RELEASE);
}
