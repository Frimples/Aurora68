/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The Gossamer machine: what is where in the physical address space, the timed events of the chip
// models, and the board's identification register. The chips are in their own files.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

#include "emu68/ppc/memory.hpp"

namespace Emu68::PPC {

namespace {

constexpr uint32_t PVR_750 = 0x00080200;
constexpr uint32_t HID1_PLL_3_5 = 0xE0000000;       // the PLL configuration pins: bus clock times 3.5
constexpr uint32_t DEFAULT_INSTRUCTIONS_PER_MICROSECOND = 67;

// The board register at FF000004, 16 bits. Bit 15: SWIM3 floppy controller; bit 14 clear: burst ROM;
// bits 13-8: the PCI slots' presence pins, pulled up (empty); bits 7-5: processor module identifier
// (1: cache at half the processor's clock); bit 4: not an all-in-one; bits 3-1: bus speed code
// (6: 66.82 MHz); bit 0: no Bose module.
constexpr uint16_t BOARD_REGISTER_DESKTOP = 0x8000 | 0x3F00 | (1 << 5) | 0x0010 | (6 << 1) | 0x0001;

uint32_t busRead(void* opaque, uint32_t address, int size)
{
    Gossamer* machine = (Gossamer*)opaque;
    const uint32_t heathrow_base = machine->heathrow.base;
    if (heathrow_base != 0 && address - heathrow_base < HEATHROW_SIZE) {
        return heathrowRead(machine, address - heathrow_base, size);
    }
    if (address >= PCI_IO_BASE && address < BOARD_REGISTER_BASE) {
        return grackleRead(machine, address, size);
    }
    uint32_t display_value = 0;
    if (rageRead(machine, address, size, &display_value) || cardRead(machine, address, size, &display_value)) {
        return display_value;
    }
    if (address >= BOARD_REGISTER_BASE && address < BOARD_REGISTER_BASE + 0x1000) {
        uint32_t value = 0;
        for (int i = 0; i < size; i++) {
            const uint32_t offset = (address + i) & 0xFFF;
            const uint32_t byte = offset == 4 ? machine->board_register >> 8
                                              : (offset == 5 ? machine->board_register & 0xFF : 0);
            value = (value << 8) | byte;
        }
        return value;
    }
    unknownAccess(machine, address, size, 0, false);
    // Nothing answers: a master abort on the PCI bus reads as ones, and so does I/O space
    if (address >= PCI_MEMORY_BASE) {
        return 0xFFFFFFFFu >> ((4 - size) * 8);
    }
    return 0;
}

void busWrite(void* opaque, uint32_t address, int size, uint32_t value)
{
    Gossamer* machine = (Gossamer*)opaque;
    const uint32_t heathrow_base = machine->heathrow.base;
    if (heathrow_base != 0 && address - heathrow_base < HEATHROW_SIZE) {
        heathrowWrite(machine, address - heathrow_base, size, value);
        return;
    }
    if (address >= PCI_IO_BASE && address < BOARD_REGISTER_BASE) {
        grackleWrite(machine, address, size, value);
        return;
    }
    if (rageWrite(machine, address, size, value) || cardWrite(machine, address, size, value)) {
        return;
    }
    if (address >= BOARD_REGISTER_BASE && address < BOARD_REGISTER_BASE + 0x1000) {
        return;     // read-only
    }
    unknownAccess(machine, address, size, value, true);
}

void timerFired(Gossamer* machine, TimerId id)
{
    switch (id) {
        case TIMER_VIA_T1:
        case TIMER_VIA_T2:
        case TIMER_VIA_SHIFT:
            viaTimerFired(machine, id);
            break;
        case TIMER_CUDA_TREQ:
        case TIMER_CUDA_POLL:
            cudaTimerFired(machine, id);
            break;
        case TIMER_MESH:
            meshTimerFired(machine);
            break;
        case TIMER_ATA_0:
        case TIMER_ATA_1:
            ataTimerFired(machine, id - TIMER_ATA_0);
            break;
        case TIMER_RAGE_VBL:
            rageTimerFired(machine);
            break;
        case TIMER_CARD_VBL:
            cardTimerFired(machine);
            break;
        default:
            break;
    }
}

// The core has reached its event time: run what is due and say when the next one is
uint64_t busEvent(void* opaque, uint64_t now)
{
    Gossamer* machine = (Gossamer*)opaque;
    bool fired = true;
    while (fired) {
        fired = false;
        for (int id = 0; id < TIMER_COUNT; id++) {
            if (machine->timers[id] <= now) {
                machine->timers[id] = TIMER_IDLE;
                timerFired(machine, (TimerId)id);
                fired = true;
            }
        }
    }
    uint64_t next = TIMER_IDLE;
    for (int id = 0; id < TIMER_COUNT; id++) {
        if (machine->timers[id] < next) {
            next = machine->timers[id];
        }
    }
    return next;
}

void appendHex(char* line, size_t* length, uint32_t value)
{
    static const char DIGITS[] = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4) {
        line[(*length)++] = DIGITS[(value >> shift) & 15];
    }
}

}  // namespace

void machineLog(Gossamer* machine, const char* text, uint32_t a, uint32_t b, uint32_t c)
{
    if (machine->host.log == nullptr) {
        return;
    }
    char line[200];
    size_t length = 0;
    const uint32_t values[3] = {a, b, c};
    int next_value = 0;
    for (const char* p = text; *p != 0 && length < sizeof(line) - 10; p++) {
        if (*p == '%' && next_value < 3) {
            appendHex(line, &length, values[next_value++]);
        } else {
            line[length++] = *p;
        }
    }
    line[length] = 0;
    machine->host.log(machine->host.opaque, line);
}

void unknownAccess(Gossamer* machine, uint32_t address, int size, uint32_t value, bool is_write)
{
    if (machine->host.unknown_access != nullptr) {
        machine->host.unknown_access(machine->host.opaque, address, size, value, is_write);
    }
}

uint64_t microseconds(const Gossamer* machine, uint64_t count)
{
    return count * machine->instructions_per_microsecond;
}

void timerSet(Gossamer* machine, TimerId id, uint64_t delay_instructions)
{
    Cpu* cpu = &machine->cpu;
    const uint64_t at = cpu->insn_count + (delay_instructions != 0 ? delay_instructions : 1);
    machine->timers[id] = at;
    if (at < cpu->event_at) {
        cpu->event_at = at;
        cpu->stop_at = 0;       // the run loop works out again how far it may go
    }
}

void timerCancel(Gossamer* machine, TimerId id)
{
    machine->timers[id] = TIMER_IDLE;
}

bool timerActive(const Gossamer* machine, TimerId id)
{
    return machine->timers[id] != TIMER_IDLE;
}

bool gossamerInit(Gossamer* machine, const GossamerHost* host, uint8_t* ram, uint32_t ram_size, uint8_t* rom)
{
    uint32_t dimms[3];
    if (!i2cPlanDimms(ram_size, dimms)) {
        return false;
    }
    // The caller's memory is not clean on a real machine, and a device's state holds pointers to functions
    memset(machine, 0, sizeof(*machine));
    cpuInit(&machine->cpu, PVR_750);
    machine->host = *host;
    machine->ram_size = ram_size;
    machine->board_register = BOARD_REGISTER_DESKTOP;
    machine->instructions_per_microsecond = DEFAULT_INSTRUCTIONS_PER_MICROSECOND;
    machine->power_request = POWER_NONE;
    memset(&machine->adb, 0, sizeof(machine->adb));
    memset(&machine->rage, 0, sizeof(machine->rage));    // no display until one is attached
    memset(machine->cards, 0, sizeof(machine->cards));
    machine->adb.random = 0x2F6E2B1;

    Cpu* cpu = &machine->cpu;
    cpu->spr[SPR_HID1] = HID1_PLL_3_5;
    cpu->bus.opaque = machine;
    cpu->bus.read = busRead;
    cpu->bus.write = busWrite;
    cpu->bus.event = busEvent;
    cpuAddRegion(cpu, 0, ram_size, ram, true);
    cpuAddRegion(cpu, ROM_BASE, ROM_SIZE, rom, false);

    // Storage that outlives a reset
    memset(&machine->nvram, 0, sizeof(machine->nvram));
    memset(&machine->cuda, 0, sizeof(machine->cuda));
    if (host->storage_load != nullptr) {
        if (!host->storage_load(host->opaque, STORAGE_NVRAM, machine->nvram.data, NVRAM_SIZE)) {
            memset(machine->nvram.data, 0, NVRAM_SIZE);
        }
        if (!host->storage_load(host->opaque, STORAGE_PRAM, machine->cuda.pram, sizeof(machine->cuda.pram))) {
            memset(machine->cuda.pram, 0, sizeof(machine->cuda.pram));
        }
    }
    gossamerReset(machine);
    return true;
}

constexpr uint32_t TIME_BASE_HZ = 16705000;

void gossamerReset(Gossamer* machine)
{
    for (int id = 0; id < TIMER_COUNT; id++) {
        machine->timers[id] = TIMER_IDLE;
    }
    machine->power_request = POWER_NONE;
    cpuReset(&machine->cpu);
    // The time base is the bus clock over four, 16.705 MHz, whatever the interpreter's speed is taken to be
    cpuSetTimeBaseRate(&machine->cpu, TIME_BASE_HZ, machine->instructions_per_microsecond * 1000000u);
    grackleReset(machine);
    heathrowReset(machine);
    viaReset(machine);
    cudaReset(machine);
    adbReset(machine);
    i2cReset(machine);
    esccReset(machine);
    meshReset(machine);
    dbdmaReset(machine);
    ataReset(machine);
    rageReset(machine);
    cardReset(machine);
    nvramReset(machine);
}

void gossamerSaveStorage(Gossamer* machine)
{
    const GossamerHost* host = &machine->host;
    if (host->storage_save == nullptr) {
        return;
    }
    if (machine->nvram.dirty) {
        machine->nvram.dirty = false;
        host->storage_save(host->opaque, STORAGE_NVRAM, machine->nvram.data, NVRAM_SIZE);
    }
    if (machine->cuda.pram_dirty) {
        machine->cuda.pram_dirty = false;
        host->storage_save(host->opaque, STORAGE_PRAM, machine->cuda.pram, sizeof(machine->cuda.pram));
    }
}

// A new rate of instructions to machine time while the machine runs (the kernel's pacing follows what the host
// keeps up with: docs/ppc/08-speed.md section 11). The time base and the decrementer keep their values; the
// Cuda's clock, which counts seconds of instructions since it was set, is moved on to now at the old rate first.
void gossamerSetSpeed(Gossamer* machine, uint32_t instructions_per_microsecond)
{
    if (instructions_per_microsecond == 0 || instructions_per_microsecond == machine->instructions_per_microsecond) {
        return;
    }
    Cuda* cuda = &machine->cuda;
    const uint64_t old_second = (uint64_t)machine->instructions_per_microsecond * 1000000u;
    const uint64_t elapsed = machine->cpu.insn_count - cuda->time_started;
    const uint64_t seconds = elapsed / old_second;
    const uint64_t remainder = elapsed - seconds * old_second;
    cuda->time_base += (uint32_t)seconds;
    cuda->time_started = machine->cpu.insn_count -
                         remainder * instructions_per_microsecond / machine->instructions_per_microsecond;
    machine->instructions_per_microsecond = instructions_per_microsecond;
    cpuSetTimeBaseRate(&machine->cpu, TIME_BASE_HZ, instructions_per_microsecond * 1000000u);
}

void gossamerRun(Gossamer* machine, uint64_t instructions)
{
    cpuRun(&machine->cpu, instructions);
    gossamerSaveStorage(machine);
}

}  // namespace Emu68::PPC
