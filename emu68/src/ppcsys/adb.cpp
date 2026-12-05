/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The Apple Desktop Bus as the Cuda sees it: whole commands and whole replies, no bit timing. The
// host adds a keyboard and a mouse and posts their events; the guest finds the devices with the
// usual address resolution through register 3 and collects events by autopolling.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

namespace Emu68::PPC {

namespace {

constexpr uint8_t ADDRESS_KEYBOARD = 2;
constexpr uint8_t ADDRESS_MOUSE = 3;

constexpr uint8_t HANDLER_EXTENDED_KEYBOARD = 2;
constexpr uint8_t HANDLER_MOUSE_100_CPI = 1;
// Handlers a Listen register 3 uses as commands instead of new handler numbers
constexpr uint8_t HANDLER_SET_ADDRESS = 0x00;
constexpr uint8_t HANDLER_MOVE_IF_NO_COLLISION = 0xFE;

// Register 3, first byte: exceptional event (always 1 here) and service request enable
constexpr uint8_t R3_EXCEPTIONAL_EVENT = 0x40;
constexpr uint8_t R3_SRQ_ENABLE = 0x20;

constexpr uint8_t KEY_RELEASED = 0x80;
constexpr uint8_t KEY_NONE = 0xFF;

// Keys whose state register 2 of a keyboard reports, with the bit that is 0 while the key is down
struct ModifierBit {
    uint8_t key;
    uint8_t bit;
};

constexpr ModifierBit MODIFIER_BITS[] = {
    {0x33, 14},     // delete
    {0x39, 13},     // caps lock
    {0x7F, 12},     // power
    {0x36, 11},     // control
    {0x7D, 11},     // right control
    {0x38, 10},     // shift
    {0x7B, 10},     // right shift
    {0x3A, 9},      // option
    {0x7C, 9},      // right option
    {0x37, 8},      // command
    {0x47, 7},      // keypad clear
    {0x6B, 6},      // F14, scroll lock
};

void resetDevice(AdbDevice* device)
{
    const AdbKind kind = device->kind;
    memset(device, 0, sizeof(*device));
    device->kind = kind;
    device->modifiers = 0xFFFF;
    if (kind == ADB_KEYBOARD) {
        device->address = ADDRESS_KEYBOARD;
        device->handler = HANDLER_EXTENDED_KEYBOARD;
        device->leds = 7;       // all off
    } else {
        device->address = ADDRESS_MOUSE;
        device->handler = HANDLER_MOUSE_100_CPI;
    }
    device->srq_enabled = true;
}

bool hasData(const AdbDevice* device)
{
    if (device->kind == ADB_KEYBOARD) {
        return device->key_count != 0;
    }
    return device->delta_x != 0 || device->delta_y != 0 || device->changed;
}

uint8_t nextKey(AdbDevice* device)
{
    if (device->key_count == 0) {
        return KEY_NONE;
    }
    const uint8_t key = device->keys[device->key_head];
    device->key_head = (device->key_head + 1) % ADB_KEY_QUEUE;
    device->key_count--;
    return key;
}

// A movement as the 7-bit two's complement field of a mouse's register 0
uint8_t mouseField(int32_t* delta)
{
    int32_t step = *delta;
    if (step > 63) {
        step = 63;
    } else if (step < -64) {
        step = -64;
    }
    *delta -= step;
    return (uint8_t)step & 0x7F;
}

// Talk register 0; false when the device has nothing to say, which the host sees as a timeout
bool talkRegister0(AdbBus* bus, AdbDevice* device)
{
    if (!hasData(device)) {
        return false;
    }
    if (device->kind == ADB_KEYBOARD) {
        bus->reply[0] = nextKey(device);
        bus->reply[1] = nextKey(device);
    } else {
        // Bit 7 of the first byte is the button, 0 when down; of the second, a second button (none)
        bus->reply[0] = (uint8_t)((device->buttons & 1 ? 0 : 0x80) | mouseField(&device->delta_y));
        bus->reply[1] = (uint8_t)(0x80 | mouseField(&device->delta_x));
        device->changed = false;
    }
    bus->reply_count = 2;
    return true;
}

bool talk(AdbBus* bus, AdbDevice* device, uint32_t reg)
{
    switch (reg) {
        case 0:
            return talkRegister0(bus, device);
        case 2:
            if (device->kind != ADB_KEYBOARD) {
                return false;
            }
            bus->reply[0] = (uint8_t)(device->modifiers >> 8);
            bus->reply[1] = (uint8_t)((device->modifiers & 0xF8) | device->leds);
            bus->reply_count = 2;
            return true;
        case 3:
            // The address field is a random number, so that two devices at one address differ
            bus->random = bus->random * 1103515245 + 12345;
            bus->reply[0] = (uint8_t)(((bus->random >> 16) & 0x0F) | R3_EXCEPTIONAL_EVENT |
                                      (device->srq_enabled ? R3_SRQ_ENABLE : 0));
            bus->reply[1] = device->handler;
            bus->reply_count = 2;
            return true;
        default:
            return false;
    }
}

void listen(AdbDevice* device, uint32_t reg, const uint8_t* data, int size)
{
    if (size < 2) {
        return;
    }
    if (reg == 2 && device->kind == ADB_KEYBOARD) {
        device->leds = data[1] & 7;
        return;
    }
    if (reg != 3) {
        return;
    }
    const bool collided = device->collision;
    device->collision = false;
    switch (data[1]) {
        case HANDLER_SET_ADDRESS:
            device->address = data[0] & 0x0F;
            device->srq_enabled = (data[0] & R3_SRQ_ENABLE) != 0;
            break;
        case HANDLER_MOVE_IF_NO_COLLISION:
            if (!collided) {
                device->address = data[0] & 0x0F;
            }
            break;
        default:
            // A handler number the device knows changes its behaviour; none of the alternatives are
            // modelled, so only the ones that mean the same are taken
            if (device->kind == ADB_MOUSE && (data[1] == 1 || data[1] == 2)) {
                device->handler = data[1];
            } else if (device->kind == ADB_KEYBOARD && (data[1] == 2 || data[1] == 3)) {
                device->handler = data[1];
            }
            break;
    }
}

AdbDevice* addDevice(Gossamer* machine, AdbKind kind)
{
    AdbBus* bus = &machine->adb;
    if (bus->device_count == ADB_MAX_DEVICES) {
        return nullptr;
    }
    AdbDevice* device = &bus->devices[bus->device_count++];
    device->kind = kind;
    resetDevice(device);
    return device;
}

AdbDevice* findKind(Gossamer* machine, AdbKind kind)
{
    AdbBus* bus = &machine->adb;
    for (int i = 0; i < bus->device_count; i++) {
        if (bus->devices[i].kind == kind) {
            return &bus->devices[i];
        }
    }
    return nullptr;
}

}  // namespace

void adbReset(Gossamer* machine)
{
    AdbBus* bus = &machine->adb;
    for (int i = 0; i < bus->device_count; i++) {
        resetDevice(&bus->devices[i]);
    }
    bus->reply_count = 0;
}

bool adbCommand(Gossamer* machine, const uint8_t* data, int size)
{
    AdbBus* bus = &machine->adb;
    bus->reply_count = 0;
    if (size < 1) {
        return true;
    }
    const uint8_t command = data[0];
    const uint8_t address = command >> 4;
    const uint32_t reg = command & 3;

    if ((command & 0x0F) == 0) {
        // SendReset: every device, whatever the address field says
        adbReset(machine);
        return true;
    }
    if ((command & 0x0F) == 1) {
        // Flush
        for (int i = 0; i < bus->device_count; i++) {
            AdbDevice* device = &bus->devices[i];
            if (device->address == address) {
                device->key_count = 0;
                device->delta_x = 0;
                device->delta_y = 0;
                device->changed = false;
            }
        }
        return true;
    }
    if ((command & 0x0C) == 0x08) {
        // Listen
        for (int i = 0; i < bus->device_count; i++) {
            if (bus->devices[i].address == address) {
                listen(&bus->devices[i], reg, data + 1, size - 1);
            }
        }
        return true;
    }
    if ((command & 0x0C) == 0x0C) {
        // Talk: the first device at the address answers; another one there sees a collision
        bool answered = false;
        for (int i = 0; i < bus->device_count; i++) {
            AdbDevice* device = &bus->devices[i];
            if (device->address != address) {
                continue;
            }
            if (answered) {
                device->collision = true;
            } else {
                answered = talk(bus, device, reg);
            }
        }
        return answered;
    }
    return true;    // reserved commands: nothing answers and nothing is wrong
}

uint8_t adbPoll(Gossamer* machine)
{
    AdbBus* bus = &machine->adb;
    for (int i = 0; i < bus->device_count; i++) {
        AdbDevice* device = &bus->devices[i];
        if (device->srq_enabled && hasData(device)) {
            bus->reply_count = 0;
            talkRegister0(bus, device);
            return (uint8_t)((device->address << 4) | 0x0C);
        }
    }
    return 0;
}

bool gossamerAddKeyboard(Gossamer* machine)
{
    return addDevice(machine, ADB_KEYBOARD) != nullptr;
}

bool gossamerAddMouse(Gossamer* machine)
{
    return addDevice(machine, ADB_MOUSE) != nullptr;
}

void gossamerKeyEvent(Gossamer* machine, uint8_t adb_key_code, bool down)
{
    AdbDevice* device = findKind(machine, ADB_KEYBOARD);
    if (device == nullptr || device->key_count == ADB_KEY_QUEUE) {
        return;
    }
    const uint8_t key = adb_key_code & 0x7F;
    device->keys[(device->key_head + device->key_count) % ADB_KEY_QUEUE] = (uint8_t)(key | (down ? 0 : KEY_RELEASED));
    device->key_count++;
    for (const ModifierBit& modifier : MODIFIER_BITS) {
        if (modifier.key == key) {
            if (down) {
                device->modifiers &= (uint16_t)~(1u << modifier.bit);
            } else {
                device->modifiers |= (uint16_t)(1u << modifier.bit);
            }
        }
    }
}

void gossamerMouseEvent(Gossamer* machine, int delta_x, int delta_y, bool button_down)
{
    AdbDevice* device = findKind(machine, ADB_MOUSE);
    if (device == nullptr) {
        return;
    }
    device->delta_x += delta_x;
    device->delta_y += delta_y;
    const uint8_t buttons = button_down ? 1 : 0;
    if (buttons != device->buttons) {
        device->buttons = buttons;
        device->changed = true;
    }
}

}  // namespace Emu68::PPC
