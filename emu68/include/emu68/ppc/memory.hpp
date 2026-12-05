/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// Guest memory access for the full-system PowerPC core. The fast path is one software TLB lookup that
// gives a host address; everything else (a TLB miss, a device, an access across a page boundary, a
// fault) goes through the slow functions in mmu.cpp, which raise the PowerPC exception themselves.

#pragma once

#include <stdint.h>
#include <string.h>

#include "emu68/ppc/cpu.hpp"

namespace Emu68::PPC {

// Address translation (mmu.cpp)
void mmuFlush(Cpu* cpu);
void mmuFlushPage(Cpu* cpu, uint32_t effective_address);
void mmuFlushSegment(Cpu* cpu, uint32_t segment);
// After an mtsr or mtsrin changed segment `segment` from `old_value`: its entries are put aside under that
// value, and those kept for the new value, if any, come back
void mmuSwitchSegment(Cpu* cpu, uint32_t segment, uint32_t old_value);
// The entries for effective addresses in [address, address + size), in the tables and the saved banks
void mmuFlushRange(Cpu* cpu, uint32_t effective_address, uint32_t size);
bool mmuFillExecute(Cpu* cpu, uint32_t address);
void mmuSelectTables(Cpu* cpu);
// Translates without side effects on the guest; false when the address is not mapped
bool mmuProbe(Cpu* cpu, uint32_t effective_address, AccessKind kind, uint32_t* physical_address);
uint8_t* mmuHostPointer(Cpu* cpu, uint32_t physical_address, bool for_write);

uint32_t mmuReadSlow(Cpu* cpu, uint32_t address, int size);
// A size of 0 only checks that the address can be written, and raises the exception if not
void mmuWriteSlow(Cpu* cpu, uint32_t address, int size, uint32_t value);
uint32_t mmuFetchSlow(Cpu* cpu, uint32_t address);

// Physical memory, for devices and tools: no translation and no exceptions
uint32_t physicalRead(Cpu* cpu, uint32_t address, int size);
void physicalWrite(Cpu* cpu, uint32_t address, int size, uint32_t value);
// A device that copied into guest memory itself (DMA) says so, for the translator (docs/ppc/08-speed.md)
void mmuDmaWritten(Cpu* cpu, uint32_t physical_address, uint32_t size);

// True when the translator wants to hear of writes to this physical page (cpu.hpp, jit.cpp)
static inline bool JIT_SLOW_WRITE(const Cpu* cpu, uint32_t physical_address)
{
    const uint8_t* bits = cpu->jit_slow_writes;
    return bits != nullptr && ((bits[physical_address >> 15] >> ((physical_address >> 12) & 7)) & 1) != 0;
}

static inline TlbEntry* TLB_ENTRY(TlbEntry* table, uint32_t address)
{
    return &table[(address >> 12) & (TLB_SIZE - 1)];
}

// True when an access of `size` bytes at `address` is inside the page `entry` maps
static inline bool TLB_HIT(const TlbEntry* entry, uint32_t address, uint32_t size)
{
    return entry->tag == ((address + size - 1) & 0xFFFFF000) && entry->tag == (address & 0xFFFFF000);
}

static inline uint32_t read8(Cpu* cpu, uint32_t address)
{
    const TlbEntry* entry = TLB_ENTRY(cpu->tlb_read, address);
    if (__builtin_expect(TLB_HIT(entry, address, 1), 1)) {
        return *(const uint8_t*)(entry->addend + address);
    }
    return mmuReadSlow(cpu, address, 1);
}

static inline uint32_t read16(Cpu* cpu, uint32_t address)
{
    const TlbEntry* entry = TLB_ENTRY(cpu->tlb_read, address);
    if (__builtin_expect(TLB_HIT(entry, address, 2), 1)) {
        uint16_t value;
        memcpy(&value, (const void*)(entry->addend + address), 2);
        return BE16(value);
    }
    return mmuReadSlow(cpu, address, 2);
}

static inline uint32_t read32(Cpu* cpu, uint32_t address)
{
    const TlbEntry* entry = TLB_ENTRY(cpu->tlb_read, address);
    if (__builtin_expect(TLB_HIT(entry, address, 4), 1)) {
        uint32_t value;
        memcpy(&value, (const void*)(entry->addend + address), 4);
        return BE32(value);
    }
    return mmuReadSlow(cpu, address, 4);
}

static inline void write8(Cpu* cpu, uint32_t address, uint32_t value)
{
    const TlbEntry* entry = TLB_ENTRY(cpu->tlb_write, address);
    if (__builtin_expect(TLB_HIT(entry, address, 1), 1)) {
        *(uint8_t*)(entry->addend + address) = (uint8_t)value;
        return;
    }
    mmuWriteSlow(cpu, address, 1, value);
}

static inline void write16(Cpu* cpu, uint32_t address, uint32_t value)
{
    const TlbEntry* entry = TLB_ENTRY(cpu->tlb_write, address);
    if (__builtin_expect(TLB_HIT(entry, address, 2), 1)) {
        uint16_t raw = BE16((uint16_t)value);
        memcpy((void*)(entry->addend + address), &raw, 2);
        return;
    }
    mmuWriteSlow(cpu, address, 2, value);
}

static inline void write32(Cpu* cpu, uint32_t address, uint32_t value)
{
    const TlbEntry* entry = TLB_ENTRY(cpu->tlb_write, address);
    if (__builtin_expect(TLB_HIT(entry, address, 4), 1)) {
        uint32_t raw = BE32(value);
        memcpy((void*)(entry->addend + address), &raw, 4);
        return;
    }
    mmuWriteSlow(cpu, address, 4, value);
}

static inline uint64_t read64(Cpu* cpu, uint32_t address)
{
    uint64_t high = read32(cpu, address);
    return (high << 32) | read32(cpu, address + 4);
}

static inline void write64(Cpu* cpu, uint32_t address, uint64_t value)
{
    // Both halves must be writable before either is written, so that a fault leaves memory unchanged
    if ((address & 0xFFF) > 0xFF8) {
        mmuWriteSlow(cpu, address + 7, 0, 0);
    }
    write32(cpu, address, (uint32_t)(value >> 32));
    write32(cpu, address + 4, (uint32_t)value);
}

static inline uint32_t fetch32(Cpu* cpu, uint32_t address)
{
    const TlbEntry* entry = TLB_ENTRY(cpu->tlb_exec, address);
    if (__builtin_expect(entry->tag == (address & 0xFFFFF000), 1)) {
        uint32_t value;
        memcpy(&value, (const void*)(entry->addend + address), 4);
        return BE32(value);
    }
    return mmuFetchSlow(cpu, address);
}

}  // namespace Emu68::PPC
