/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// Heathrow, the I/O controller: a PCI device whose one base address register places 512 KB of
// registers (little-endian, like everything on PCI). Modelled here are its identification and
// feature-control registers and the interrupt controller; the VIA, the serial controller and the
// NVRAM and the SCSI cell are in their own files; the remaining cells are idle stand-ins here.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

namespace Emu68::PPC {

namespace {

// Registers of the controller itself (offsets below 0x1000)
constexpr uint32_t REG_EVENTS_2 = 0x10;
constexpr uint32_t REG_MASK_2 = 0x14;
constexpr uint32_t REG_CLEAR_2 = 0x18;
constexpr uint32_t REG_LEVELS_2 = 0x1C;
constexpr uint32_t REG_EVENTS_1 = 0x20;
constexpr uint32_t REG_MASK_1 = 0x24;
constexpr uint32_t REG_CLEAR_1 = 0x28;
constexpr uint32_t REG_LEVELS_1 = 0x2C;
constexpr uint32_t REG_ID = 0x34;
constexpr uint32_t REG_FEATURE_CONTROL = 0x38;
constexpr uint32_t REG_AUX_CONTROL = 0x3C;

// Bit 31 of the first mask register: 0 is native mode (an event on a rising edge), 1 is the mode the
// 68k-style interrupt code uses (an event on either edge). In that mode bit 31 of the first clear
// register clears every event.
constexpr uint32_t MODE_BIT = 0x80000000;
constexpr uint32_t DMA_SOURCES = 0x000007FF;

// The identification register: flat panel, monitor, media bay and processor identifiers as the
// desktop board straps them (processor identifier F0: normal start, not the factory test)
constexpr uint32_t ID_DESKTOP = 0x701070F0;

// The cells, by bits 12 and up of the offset
constexpr uint32_t CELL_CONTROL = 0x00;
constexpr uint32_t CELL_DBDMA = 0x08;
constexpr uint32_t CELL_MESH = 0x10;
constexpr uint32_t CELL_BMAC = 0x11;
constexpr uint32_t CELL_ESCC_COMPATIBLE = 0x12;
constexpr uint32_t CELL_ESCC = 0x13;
constexpr uint32_t CELL_SOUND = 0x14;
constexpr uint32_t CELL_SWIM3 = 0x15;
constexpr uint32_t CELL_VIA = 0x16;
constexpr uint32_t CELL_VIA_END = 0x17;
constexpr uint32_t CELL_IDE_0 = 0x20;
constexpr uint32_t CELL_IDE_1 = 0x21;
constexpr uint32_t CELL_NVRAM = 0x60;

// Sound: the codec control register takes a command with a busy bit that the codec clears when it has
// the command; the status register says a codec is there (Screamer, revision 3)
constexpr uint32_t SOUND_REG_CONTROL = 0x00;
constexpr uint32_t SOUND_REG_CODEC_CONTROL = 0x10;
constexpr uint32_t SOUND_REG_CODEC_STATUS = 0x20;
constexpr uint32_t CODEC_BUSY = 0x01000000;
constexpr uint32_t CODEC_STATUS_IDLE = 0x00314000;

// The compatible ESCC addressing interleaves the channels; this gives the register in the usual order
// (B command, B data, A command, A data, then the enhancement registers)
constexpr uint8_t ESCC_COMPATIBLE_ORDER[6] = {0, 2, 1, 3, 4, 5};

void updateInterrupt(Gossamer* machine)
{
    const Heathrow* heathrow = &machine->heathrow;
    const uint64_t active = heathrow->irq_events & heathrow->irq_mask & ~(uint64_t)MODE_BIT;
    cpuSetExternalInterrupt(&machine->cpu, active != 0);
}

uint32_t controlRegister(const Heathrow* heathrow, uint32_t reg)
{
    switch (reg) {
        case REG_EVENTS_2:
            return (uint32_t)((heathrow->irq_events & heathrow->irq_mask) >> 32);
        case REG_MASK_2:
            return (uint32_t)(heathrow->irq_mask >> 32);
        case REG_LEVELS_2:
            return (uint32_t)(heathrow->irq_levels >> 32);
        case REG_EVENTS_1:
            return (uint32_t)(heathrow->irq_events & heathrow->irq_mask) & ~MODE_BIT;
        case REG_MASK_1:
            return (uint32_t)heathrow->irq_mask;
        case REG_LEVELS_1:
            return (uint32_t)heathrow->irq_levels;
        case REG_ID:
            return heathrow->id;
        case REG_FEATURE_CONTROL:
            return heathrow->feature_control;
        case REG_AUX_CONTROL:
            return heathrow->aux_control;
        default:
            return 0;       // the clear registers are write-only
    }
}

uint32_t controlRead(Gossamer* machine, uint32_t offset, int size)
{
    const uint32_t reg = offset & 0xFFC;
    if (reg < REG_EVENTS_2 || reg > REG_AUX_CONTROL) {
        unknownAccess(machine, machine->heathrow.base + offset, size, 0, false);
    }
    return LE_REGISTER_READ(controlRegister(&machine->heathrow, reg), offset & 3, size);
}

void controlWrite(Gossamer* machine, uint32_t offset, int size, uint32_t bus_value)
{
    Heathrow* heathrow = &machine->heathrow;
    const uint32_t reg = offset & 0xFFC;
    // For the registers that are plain storage, bytes not written keep their value; for the clear
    // registers they are zero
    const uint32_t merged = LE_REGISTER_WRITE(controlRegister(heathrow, reg), offset & 3, size, bus_value);
    const uint32_t written = LE_REGISTER_WRITE(0, offset & 3, size, bus_value);
    switch (reg) {
        case REG_MASK_2:
            heathrow->irq_mask = (heathrow->irq_mask & 0xFFFFFFFFu) | ((uint64_t)merged << 32);
            break;
        case REG_MASK_1:
            heathrow->irq_mask = (heathrow->irq_mask & ~(uint64_t)0xFFFFFFFFu) | merged;
            break;
        case REG_CLEAR_2:
            heathrow->irq_events &= ~((uint64_t)written << 32);
            break;
        case REG_CLEAR_1:
            if ((heathrow->irq_mask & MODE_BIT) && (written & MODE_BIT)) {
                heathrow->irq_events = 0;
            } else {
                heathrow->irq_events &= ~(uint64_t)(written & ~MODE_BIT);
                if (heathrow->irq_mask & MODE_BIT) {
                    // In the 68k-style mode, clearing a DMA source whose line is still up is its
                    // falling edge, and so an event of its own
                    heathrow->irq_events |= heathrow->irq_levels & written & DMA_SOURCES;
                }
                heathrow->irq_levels &= ~(uint64_t)(written & DMA_SOURCES);
            }
            break;
        case REG_FEATURE_CONTROL:
            heathrow->feature_control = merged;
            break;
        case REG_AUX_CONTROL:
            heathrow->aux_control = merged;
            break;
        case REG_LEVELS_1:
        case REG_LEVELS_2:
        case REG_EVENTS_1:
        case REG_EVENTS_2:
        case REG_ID:
            break;      // read-only
        default:
            unknownAccess(machine, heathrow->base + offset, size, bus_value, true);
            break;
    }
    updateInterrupt(machine);
}

uint32_t soundRead(Gossamer* machine, uint32_t offset, int size)
{
    const Heathrow* heathrow = &machine->heathrow;
    uint32_t value = 0;
    switch (offset & 0xFC) {
        case SOUND_REG_CONTROL:
            value = heathrow->sound_control;
            break;
        case SOUND_REG_CODEC_CONTROL:
            value = heathrow->codec_control;
            break;
        case SOUND_REG_CODEC_STATUS:
            value = CODEC_STATUS_IDLE;
            break;
        default:
            break;
    }
    // These are kept as the bus carries them, so a read gives back the bytes that were written
    uint32_t result = 0;
    for (int i = 0; i < size; i++) {
        result = (result << 8) | ((value >> ((3 - ((offset + i) & 3)) * 8)) & 0xFF);
    }
    return result;
}

void soundWrite(Gossamer* machine, uint32_t offset, int size, uint32_t value)
{
    Heathrow* heathrow = &machine->heathrow;
    if (size != 4) {
        return;
    }
    switch (offset & 0xFC) {
        case SOUND_REG_CONTROL:
            heathrow->sound_control = value;
            break;
        case SOUND_REG_CODEC_CONTROL:
            heathrow->codec_control = value & ~CODEC_BUSY;      // taken at once
            break;
        default:
            break;
    }
}

// A device with one-byte registers answers a wider access with its byte first
uint32_t byteFirst(uint8_t byte, int size)
{
    return (uint32_t)byte << ((size - 1) * 8);
}

uint8_t firstByte(uint32_t value, int size)
{
    return (uint8_t)(value >> ((size - 1) * 8));
}

}  // namespace

void heathrowReset(Gossamer* machine)
{
    Heathrow* heathrow = &machine->heathrow;
    memset(heathrow, 0, sizeof(*heathrow));
    heathrow->id = ID_DESKTOP;
    uint8_t* config = heathrow->pci_config;
    config[0x00] = 0x6B;        // Apple
    config[0x01] = 0x10;
    config[0x02] = 0x10;        // Heathrow
    config[0x03] = 0x00;
    config[0x08] = 0x01;        // revision
    config[0x0B] = 0xFF;        // class: none of the defined ones
    config[0x0C] = 8;           // cache line size
    cpuSetExternalInterrupt(&machine->cpu, false);
}

uint8_t heathrowConfigRead(Gossamer* machine, uint32_t reg)
{
    return machine->heathrow.pci_config[reg];
}

void heathrowConfigWrite(Gossamer* machine, uint32_t reg, uint8_t value)
{
    Heathrow* heathrow = &machine->heathrow;
    uint8_t* config = heathrow->pci_config;
    if (reg == 0x04 || reg == 0x05 || reg == 0x0C || reg == 0x0D || reg == 0x3C) {
        config[reg] = value;
    } else if (reg >= 0x10 && reg < 0x14) {
        // BAR0: a 512 KB memory range, so the low 19 bits read as zero
        config[reg] = value;
        config[0x10] = 0;
        config[0x11] = 0;
        config[0x12] &= 0xF8;
        const uint32_t base = ((uint32_t)config[0x12] << 16) | ((uint32_t)config[0x13] << 24);
        // FFF80000 is the all-ones probe for the size, not an assignment
        const uint32_t new_base = base == 0xFFF80000 ? 0 : base;
        if (new_base != heathrow->base) {
            heathrow->base = new_base;
            if (reg == 0x13) {
                machineLog(machine, "heathrow: registers at %", new_base);
            }
        }
    }
}

void heathrowSetIrq(Gossamer* machine, int irq, bool level)
{
    Heathrow* heathrow = &machine->heathrow;
    const uint64_t bit = (uint64_t)1 << irq;
    const bool was = (heathrow->irq_levels & bit) != 0;
    if (level == was) {
        return;
    }
    if (level) {
        heathrow->irq_levels |= bit;
    } else {
        heathrow->irq_levels &= ~bit;
    }
    if (level || (heathrow->irq_mask & MODE_BIT)) {
        heathrow->irq_events |= bit;
    }
    updateInterrupt(machine);
}

uint32_t heathrowRead(Gossamer* machine, uint32_t offset, int size)
{
    const uint32_t cell = offset >> 12;
    switch (cell) {
        case CELL_CONTROL:
            return controlRead(machine, offset, size);
        case CELL_DBDMA:
            return dbdmaRead(machine, offset & 0xFFF, size);
        case CELL_MESH:
            return byteFirst(meshRead(machine, (offset >> 4) & 0xF), size);
        case CELL_BMAC:
        case CELL_SWIM3:
            return 0;
        case CELL_ESCC_COMPATIBLE:
            if ((offset & 0xFF) < 0x0C) {
                return byteFirst(esccRead(machine, ESCC_COMPATIBLE_ORDER[(offset >> 1) & 7]), size);
            }
            return byteFirst(esccRead(machine, (offset >> 4) & 0xF), size);
        case CELL_ESCC:
            return byteFirst(esccRead(machine, (offset >> 4) & 0xF), size);
        case CELL_SOUND:
            return soundRead(machine, offset, size);
        case CELL_VIA:
        case CELL_VIA_END:
            return byteFirst(viaRead(machine, (offset >> 9) & 0xF), size);
        case CELL_IDE_0:
        case CELL_IDE_1:
            return ataRead(machine, cell - CELL_IDE_0, offset & 0xFFF, size);
        default:
            if (cell >= CELL_NVRAM) {
                return byteFirst(nvramRead(machine, (offset >> 4) & (NVRAM_SIZE - 1)), size);
            }
            unknownAccess(machine, machine->heathrow.base + offset, size, 0, false);
            return 0;
    }
}

void heathrowWrite(Gossamer* machine, uint32_t offset, int size, uint32_t value)
{
    const uint32_t cell = offset >> 12;
    switch (cell) {
        case CELL_CONTROL:
            controlWrite(machine, offset, size, value);
            break;
        case CELL_DBDMA:
            dbdmaWrite(machine, offset & 0xFFF, size, value);
            break;
        case CELL_MESH:
            meshWrite(machine, (offset >> 4) & 0xF, firstByte(value, size));
            break;
        case CELL_BMAC:
        case CELL_SWIM3:
            break;
        case CELL_ESCC_COMPATIBLE:
            if ((offset & 0xFF) < 0x0C) {
                esccWrite(machine, ESCC_COMPATIBLE_ORDER[(offset >> 1) & 7], firstByte(value, size));
            } else {
                esccWrite(machine, (offset >> 4) & 0xF, firstByte(value, size));
            }
            break;
        case CELL_ESCC:
            esccWrite(machine, (offset >> 4) & 0xF, firstByte(value, size));
            break;
        case CELL_SOUND:
            soundWrite(machine, offset, size, value);
            break;
        case CELL_VIA:
        case CELL_VIA_END:
            viaWrite(machine, (offset >> 9) & 0xF, firstByte(value, size));
            break;
        case CELL_IDE_0:
        case CELL_IDE_1:
            ataWrite(machine, cell - CELL_IDE_0, offset & 0xFFF, size, value);
            break;
        default:
            if (cell >= CELL_NVRAM) {
                nvramWrite(machine, (offset >> 4) & (NVRAM_SIZE - 1), firstByte(value, size));
            } else {
                unknownAccess(machine, machine->heathrow.base + offset, size, value, true);
            }
            break;
    }
}

}  // namespace Emu68::PPC
