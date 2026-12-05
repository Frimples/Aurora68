/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// Grackle, the MPC106 host bridge and memory controller, in address map B: the indirect configuration
// mechanism (CONFIG_ADDR at FEC00000, CONFIG_DATA at FEE00000), its own configuration registers and
// the PCI bus's configuration and I/O spaces. PCI is little-endian, so both registers hold their bytes
// in bus order and a configuration register's byte n is at CONFIG_DATA + (n & 3).

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

namespace Emu68::PPC {

namespace {

constexpr uint32_t CONFIG_ENABLE = 0x80000000;

constexpr int DEVICE_GRACKLE = 0;
constexpr int DEVICE_HEATHROW = 16;
constexpr int DEVICE_RAGE = 18;
constexpr int DEVICE_CARD = 14;            // PCI slots: the display cards of our own (display_card.cpp)
constexpr int DEVICE_CARD_2 = 13;

// Configuration registers of the MPC106 beyond the standard header
constexpr uint32_t REG_MEMORY_START = 0x80;         // 8 banks: low bytes, then (0x88) the extended bits
constexpr uint32_t REG_MEMORY_END = 0x90;
constexpr uint32_t REG_MEMORY_ENABLE = 0xA0;
constexpr uint32_t REG_PICR1 = 0xA8;
constexpr uint32_t REG_PICR2 = 0xAC;
constexpr uint32_t REG_MCCR1 = 0xF0;
constexpr uint32_t REG_MCCR2 = 0xF4;
constexpr uint32_t REG_MCCR4 = 0xFC;
constexpr uint32_t REG_OUTPUT_DRIVER = 0x73;
constexpr uint8_t MCCR1_MEMGO_BYTE2 = 0x08;         // MEMGO is bit 19

void setConfig32(uint8_t* config, uint32_t reg, uint32_t value)
{
    for (int i = 0; i < 4; i++) {
        config[reg + i] = (uint8_t)(value >> (i * 8));
    }
}

uint32_t configAddress(const Gossamer* machine)
{
    const uint8_t* bytes = machine->grackle.config_address;
    return bytes[0] | (bytes[1] << 8) | (bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

// The memory bank registers as the ROM left them, logged when it starts the memory controller
void logBanks(Gossamer* machine)
{
    const uint8_t* config = machine->grackle.config;
    for (int bank = 0; bank < 8; bank++) {
        if (config[REG_MEMORY_ENABLE] & (1 << bank)) {
            const uint32_t start = ((config[REG_MEMORY_START + 8 + bank] & 3u) << 28) |
                                   ((uint32_t)config[REG_MEMORY_START + bank] << 20);
            const uint32_t end = ((config[REG_MEMORY_END + 8 + bank] & 3u) << 28) |
                                 ((uint32_t)config[REG_MEMORY_END + bank] << 20) | 0xFFFFF;
            machineLog(machine, "grackle: memory bank % from % to %", bank, start, end);
        }
    }
}

uint8_t ownConfigRead(Gossamer* machine, uint32_t reg)
{
    return machine->grackle.config[reg];
}

void ownConfigWrite(Gossamer* machine, uint32_t reg, uint8_t value)
{
    uint8_t* config = machine->grackle.config;
    if (reg < 4 || (reg >= 6 && reg < 0x0C) || reg == 0x0E) {
        return;     // identification, status, class: read-only
    }
    if (reg == REG_MCCR1 + 2) {
        const bool starting = (value & MCCR1_MEMGO_BYTE2) && !(config[reg] & MCCR1_MEMGO_BYTE2);
        config[reg] = value;
        if (starting) {
            logBanks(machine);
        }
        return;
    }
    config[reg] = value;
}

// One byte of configuration space of the device CONFIG_ADDR selects; false when nothing is there
bool configTarget(const Gossamer* machine, int* device, uint32_t* reg, uint32_t data_address)
{
    const uint32_t address = configAddress(machine);
    if (!(address & CONFIG_ENABLE)) {
        return false;
    }
    const uint32_t bus = (address >> 16) & 0xFF;
    const uint32_t function = (address >> 8) & 7;
    *device = (address >> 11) & 0x1F;
    *reg = (address & 0xFC) | (data_address & 3);
    return bus == 0 && function == 0 &&
           (*device == DEVICE_GRACKLE || *device == DEVICE_HEATHROW || *device == DEVICE_RAGE ||
            *device == DEVICE_CARD || *device == DEVICE_CARD_2);
}

}  // namespace

void grackleReset(Gossamer* machine)
{
    Grackle* grackle = &machine->grackle;
    memset(grackle, 0, sizeof(*grackle));
    uint8_t* config = grackle->config;
    setConfig32(config, 0x00, 0x00021057);          // Motorola MPC106
    setConfig32(config, 0x04, 0x00800006);          // memory space and bus master on; fast back-to-back
    setConfig32(config, 0x08, 0x06000040);          // host bridge, revision 4.0
    config[0x0C] = 8;                               // cache line size
    config[REG_OUTPUT_DRIVER] = 0xCD;
    setConfig32(config, REG_PICR1, 0xFF100010);     // address map B, ROM on the processor bus
    setConfig32(config, REG_PICR2, 0x000C060C);
    setConfig32(config, REG_MCCR1, 0xFF820000);
    setConfig32(config, REG_MCCR2, 0x00000003);
    setConfig32(config, REG_MCCR4, 0x00100000);
}

uint32_t grackleRead(Gossamer* machine, uint32_t address, int size)
{
    uint32_t value = 0;
    if (address < GRACKLE_CONFIG_ADDRESS) {
        // PCI I/O space: the display's register block, when it has an address
        if (rageIoRead(machine, address - PCI_IO_BASE, size, &value)) {
            return value;
        }
        return 0xFFFFFFFFu >> ((4 - size) * 8);
    }
    for (int i = 0; i < size; i++) {
        uint32_t byte = 0xFF;
        if (address + i < GRACKLE_CONFIG_DATA) {
            byte = machine->grackle.config_address[(address + i) & 3];
        } else {
            int device = 0;
            uint32_t reg = 0;
            if (configTarget(machine, &device, &reg, address + i)) {
                if (device == DEVICE_RAGE) {
                    uint8_t display_byte = 0xFF;
                    rageConfigRead(machine, reg, &display_byte);
                    byte = display_byte;
                } else if (device == DEVICE_CARD || device == DEVICE_CARD_2) {
                    uint8_t card_byte = 0xFF;
                    cardConfigRead(machine, device == DEVICE_CARD ? 0 : 1, reg, &card_byte);
                    byte = card_byte;
                } else {
                    byte = device == DEVICE_GRACKLE ? ownConfigRead(machine, reg) : heathrowConfigRead(machine, reg);
                }
            }
        }
        value = (value << 8) | byte;
    }
    return value;
}

void grackleWrite(Gossamer* machine, uint32_t address, int size, uint32_t value)
{
    if (address < GRACKLE_CONFIG_ADDRESS) {
        rageIoWrite(machine, address - PCI_IO_BASE, size, value);
        return;
    }
    for (int i = 0; i < size; i++) {
        const uint8_t byte = (uint8_t)(value >> ((size - 1 - i) * 8));
        if (address + i < GRACKLE_CONFIG_DATA) {
            machine->grackle.config_address[(address + i) & 3] = byte;
            continue;
        }
        int device = 0;
        uint32_t reg = 0;
        if (configTarget(machine, &device, &reg, address + i)) {
            if (device == DEVICE_GRACKLE) {
                ownConfigWrite(machine, reg, byte);
            } else if (device == DEVICE_RAGE) {
                rageConfigWrite(machine, reg, byte);
            } else if (device == DEVICE_CARD || device == DEVICE_CARD_2) {
                cardConfigWrite(machine, device == DEVICE_CARD ? 0 : 1, reg, byte);
            } else {
                heathrowConfigWrite(machine, reg, byte);
            }
        }
    }
}

}  // namespace Emu68::PPC
