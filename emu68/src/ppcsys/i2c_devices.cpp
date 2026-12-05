/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The devices on the Cuda's I2C bus that the ROM reads: the serial presence detect EEPROM of each
// SDRAM DIMM (which is how the ROM sizes memory), the clock generator, and the identification EEPROM
// of the personality card.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

namespace Emu68::PPC {

namespace {

// 7-bit addresses. The first DIMM slot has the highest address.
constexpr uint8_t ADDRESS_DIMM_FIRST = 0x57;
constexpr uint8_t ADDRESS_CLOCK_GENERATOR = 0x28;
constexpr uint8_t ADDRESS_PERSONALITY_CARD = 0x53;

constexpr uint32_t DIMM_MIN_MB = 8;
constexpr uint32_t DIMM_MAX_MB = 256;
constexpr int DIMM_SLOTS = 3;

constexpr uint8_t SPD_BYTES_USED = 128;
constexpr uint8_t SPD_EEPROM_SIZE_LOG2 = 8;
constexpr uint8_t SPD_TYPE_SDRAM = 4;
constexpr uint8_t SPD_ROWS = 12;

// The clock generator answers a read with this identification byte
constexpr uint8_t CLOCK_GENERATOR_ID = 0x41;
constexpr int CLOCK_GENERATOR_REGISTERS = 8;

// What the personality card's EEPROM starts with: the card is a "Whisper" (audio in and out)
constexpr uint8_t PERSONALITY_ID[16] = {0x0F, 0xAA, 0x55, 0xAA, 'W', 'h', 'i', 's', 'p', 'e', 'r', 0, 0, 0, 0, 0x02};

I2cDevice* addDevice(I2cBus* bus, I2cKind kind, uint8_t address)
{
    I2cDevice* device = &bus->devices[bus->device_count++];
    memset(device, 0, sizeof(*device));
    device->kind = kind;
    device->address = address;
    return device;
}

I2cDevice* find(Gossamer* machine, uint8_t address)
{
    I2cBus* bus = &machine->i2c;
    for (int i = 0; i < bus->device_count; i++) {
        if (bus->devices[i].address == address) {
            return &bus->devices[i];
        }
    }
    return nullptr;
}

// The geometry bytes of a DIMM: twelve row addresses, and the column addresses and module banks that
// give the capacity (each bank is 2^(rows + columns) words of 8 bytes in 4 internal banks)
void fillSpd(uint8_t* data, uint32_t megabytes)
{
    uint8_t columns = 6;
    uint8_t banks = 1;
    uint32_t size = DIMM_MIN_MB;
    while (size < megabytes && columns < 10) {
        size <<= 1;
        columns++;
    }
    if (size < megabytes) {
        banks = 2;
    }
    data[0] = SPD_BYTES_USED;
    data[1] = SPD_EEPROM_SIZE_LOG2;
    data[2] = SPD_TYPE_SDRAM;
    data[3] = SPD_ROWS;
    data[4] = columns;
    data[5] = banks;
}

}  // namespace

bool i2cPlanDimms(uint32_t ram_size, uint32_t megabytes[3])
{
    uint32_t left = ram_size >> 20;
    if (ram_size == 0 || (ram_size & 0x7FFFFF) != 0) {
        return false;
    }
    for (int slot = 0; slot < DIMM_SLOTS; slot++) {
        uint32_t dimm = DIMM_MAX_MB;
        while (dimm > left) {
            dimm >>= 1;
        }
        megabytes[slot] = dimm >= DIMM_MIN_MB ? dimm : 0;
        left -= megabytes[slot];
    }
    return left == 0;
}

void i2cReset(Gossamer* machine)
{
    I2cBus* bus = &machine->i2c;
    bus->device_count = 0;

    uint32_t megabytes[DIMM_SLOTS] = {0, 0, 0};
    i2cPlanDimms(machine->ram_size, megabytes);
    for (int slot = 0; slot < DIMM_SLOTS; slot++) {
        if (megabytes[slot] != 0) {
            I2cDevice* dimm = addDevice(bus, I2C_EEPROM, (uint8_t)(ADDRESS_DIMM_FIRST - slot));
            fillSpd(dimm->data, megabytes[slot]);
        }
    }

    I2cDevice* clock = addDevice(bus, I2C_CLOCK_GENERATOR, ADDRESS_CLOCK_GENERATOR);
    clock->data[1] = 2;
    clock->data[2] = 2;
    clock->data[3] = 0x62;      // the dot clock is the reference clock halved until it is programmed

    I2cDevice* card = addDevice(bus, I2C_EEPROM, ADDRESS_PERSONALITY_CARD);
    memset(card->data + 32, 0xFF, 223);
    memcpy(card->data, PERSONALITY_ID, sizeof(PERSONALITY_ID));
}

bool i2cStart(Gossamer* machine, uint8_t address)
{
    I2cDevice* device = find(machine, address);
    if (device == nullptr) {
        return false;
    }
    device->write_index = 0;
    return true;
}

bool i2cSetSubaddress(Gossamer* machine, uint8_t address, uint8_t subaddress)
{
    return i2cSend(machine, address, subaddress);
}

bool i2cSend(Gossamer* machine, uint8_t address, uint8_t value)
{
    I2cDevice* device = find(machine, address);
    if (device == nullptr) {
        return false;
    }
    const uint8_t index = device->write_index;
    if (device->write_index < 0xFF) {
        device->write_index++;
    }
    if (index == 0) {
        device->pointer = value;        // the first byte after the address is the register or offset
        return true;
    }
    if (device->kind == I2C_CLOCK_GENERATOR) {
        if (index > 1 || device->pointer >= CLOCK_GENERATOR_REGISTERS) {
            return index > 1;
        }
        device->data[device->pointer] = value;
    }
    return true;    // the EEPROMs are write-protected: the byte is acknowledged and dropped
}

uint8_t i2cReceive(Gossamer* machine, uint8_t address)
{
    I2cDevice* device = find(machine, address);
    if (device == nullptr) {
        return 0xFF;
    }
    if (device->kind == I2C_CLOCK_GENERATOR) {
        return CLOCK_GENERATOR_ID;
    }
    return device->data[device->pointer++];
}

}  // namespace Emu68::PPC
