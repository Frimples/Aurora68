/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// Address translation of the full-system PowerPC core: block address translation, segment registers
// and the hashed page table as the 32-bit PowerPC architecture defines them (the 603/604/750 form,
// with separate instruction and data BATs), behind a software TLB. docs/ppc/01-architecture.md.

#include "emu68/ppc/memory.hpp"

namespace Emu68::PPC {

namespace {

constexpr uint32_t PTE_VALID = 0x80000000;
constexpr uint32_t PTE_HASH2 = 0x00000040;
constexpr uint32_t PTE_REFERENCED = 0x00000100;
constexpr uint32_t PTE_CHANGED = 0x00000080;

constexpr uint32_t SR_DIRECT_STORE = 0x80000000;
constexpr uint32_t SR_KEY_SUPERVISOR = 0x40000000;
constexpr uint32_t SR_KEY_USER = 0x20000000;
constexpr uint32_t SR_NO_EXECUTE = 0x10000000;

[[noreturn]] void storageFault(Cpu* cpu, uint32_t address, AccessKind kind, uint32_t reason)
{
    if (kind == ACCESS_EXECUTE) {
        cpuException(cpu, VEC_ISI, reason);
    }
    cpu->spr[SPR_DAR] = address;
    cpu->spr[SPR_DSISR] = reason | (kind == ACCESS_WRITE ? DSISR_STORE : 0);
    cpuException(cpu, VEC_DSI, 0);
}

// Access allowed by a page's or block's PP bits under the given key
bool protectionAllows(uint32_t pp, bool key, AccessKind kind)
{
    if (key) {
        if (pp == 0) {
            return false;
        }
        return kind != ACCESS_WRITE || pp == 2;
    }
    return kind != ACCESS_WRITE || pp != 3;
}

enum TranslateResult {
    TRANSLATE_OK,
    TRANSLATE_NOT_FOUND,
    TRANSLATE_PROTECTION,
    TRANSLATE_NO_EXECUTE,
};

TranslateResult translate(Cpu* cpu, uint32_t address, AccessKind kind, bool update, uint32_t* physical)
{
    const bool enabled = kind == ACCESS_EXECUTE ? (cpu->msr & MSR_IR) != 0 : (cpu->msr & MSR_DR) != 0;
    if (!enabled) {
        *physical = address;
        return TRANSLATE_OK;
    }

    const bool user = (cpu->msr & MSR_PR) != 0;

    // Block address translation
    const uint32_t* bat = &cpu->spr[kind == ACCESS_EXECUTE ? SPR_IBAT0U : SPR_DBAT0U];
    for (int i = 0; i < 4; i++) {
        const uint32_t upper = bat[i * 2];
        const uint32_t lower = bat[i * 2 + 1];
        if ((upper & (user ? 1 : 2)) == 0) {
            continue;
        }
        const uint32_t block_mask = ~(((upper & 0x1FFC) << 15) | 0x1FFFF);
        if ((address & block_mask) != (upper & block_mask)) {
            continue;
        }
        const uint32_t pp = lower & 3;
        if (pp == 0 || (kind == ACCESS_WRITE && pp != 2)) {
            return TRANSLATE_PROTECTION;
        }
        *physical = (lower & block_mask) | (address & ~block_mask);
        return TRANSLATE_OK;
    }

    // Segment and hashed page table
    const uint32_t segment = cpu->sr[address >> 28];
    if (segment & SR_DIRECT_STORE) {
        return TRANSLATE_NOT_FOUND;
    }
    if (kind == ACCESS_EXECUTE && (segment & SR_NO_EXECUTE)) {
        return TRANSLATE_NO_EXECUTE;
    }
    const bool key = (segment & (user ? SR_KEY_USER : SR_KEY_SUPERVISOR)) != 0;
    const uint32_t vsid = segment & 0x00FFFFFF;
    const uint32_t page_index = (address >> 12) & 0xFFFF;
    const uint32_t sdr1 = cpu->spr[SPR_SDR1];
    const uint32_t hash_mask = ((sdr1 & 0x1FF) << 10) | 0x3FF;
    uint32_t hash = (vsid & 0x7FFFF) ^ page_index;
    uint32_t match = PTE_VALID | (vsid << 7) | (page_index >> 10);

    for (int pass = 0; pass < 2; pass++) {
        const uint32_t group_address = (sdr1 & 0xFFFF0000) | ((hash & hash_mask) << 6);
        uint8_t* group = mmuHostPointer(cpu, group_address, true);
        if (group == nullptr) {
            return TRANSLATE_NOT_FOUND;
        }
        for (int i = 0; i < 8; i++) {
            uint32_t word0;
            uint32_t word1;
            memcpy(&word0, group + i * 8, 4);
            if (BE32(word0) != match) {
                continue;
            }
            memcpy(&word1, group + i * 8 + 4, 4);
            word1 = BE32(word1);
            if (!protectionAllows(word1 & 3, key, kind)) {
                return TRANSLATE_PROTECTION;
            }
            if (update) {
                const uint32_t wanted = word1 | PTE_REFERENCED | (kind == ACCESS_WRITE ? PTE_CHANGED : 0);
                if (wanted != word1) {
                    const uint32_t raw = BE32(wanted);
                    memcpy(group + i * 8 + 4, &raw, 4);
                }
            }
            *physical = (word1 & 0xFFFFF000) | (address & 0xFFF);
            return TRANSLATE_OK;
        }
        hash = ~hash;
        match |= PTE_HASH2;
    }
    return TRANSLATE_NOT_FOUND;
}

uint32_t translateOrFault(Cpu* cpu, uint32_t address, AccessKind kind)
{
    uint32_t physical = 0;
    switch (translate(cpu, address, kind, true, &physical)) {
        case TRANSLATE_OK:
            break;
        case TRANSLATE_NOT_FOUND:
            storageFault(cpu, address, kind, DSISR_NOT_FOUND);
        case TRANSLATE_PROTECTION:
            storageFault(cpu, address, kind, DSISR_PROTECTION);
        case TRANSLATE_NO_EXECUTE:
            storageFault(cpu, address, kind, ISI_NO_EXECUTE);
    }
    return physical;
}

const MemoryRegion* findRegion(const Cpu* cpu, uint32_t physical_address)
{
    for (int i = 0; i < cpu->region_count; i++) {
        const MemoryRegion* region = &cpu->regions[i];
        if (physical_address - region->base < region->size) {
            return region;
        }
    }
    return nullptr;
}

void fillEntry(Cpu* cpu, TlbEntry* table, uint32_t address, uint32_t physical, const uint8_t* host_page)
{
    TlbEntry* entry = TLB_ENTRY(table, address);
    // Every valid entry is in the list since the last flush, so only one that was invalid is added
    if (entry->tag == TLB_INVALID && cpu->tlb_filled_count <= TLB_FILL_LOG) {
        if (cpu->tlb_filled_count < TLB_FILL_LOG) {
            cpu->tlb_filled[cpu->tlb_filled_count] = entry;
        }
        cpu->tlb_filled_count++;
    }
    entry->tag = address & 0xFFFFF000;
    entry->physical_page = physical & 0xFFFFF000;
    entry->addend = (uintptr_t)host_page - (address & 0xFFFFF000);
}

uint32_t loadHost(const uint8_t* host, int size)
{
    uint32_t value = 0;
    for (int i = 0; i < size; i++) {
        value = (value << 8) | host[i];
    }
    return value;
}

void storeHost(uint8_t* host, int size, uint32_t value)
{
    for (int i = size - 1; i >= 0; i--) {
        host[i] = (uint8_t)value;
        value >>= 8;
    }
}

// Every TLB entry invalid, the saved banks kept (they are only cleared by what makes them wrong)
void flushTables(Cpu* cpu)
{
    if (cpu->tlb_filled_count > TLB_FILL_LOG) {
        for (int mode = 0; mode < TLB_MODES; mode++) {
            for (int i = 0; i < TLB_SIZE; i++) {
                cpu->tlb_read_all[mode][i].tag = TLB_INVALID;
                cpu->tlb_write_all[mode][i].tag = TLB_INVALID;
                cpu->tlb_exec_all[mode][i].tag = TLB_INVALID;
            }
        }
    } else {
        for (int i = 0; i < cpu->tlb_filled_count; i++) {
            cpu->tlb_filled[i]->tag = TLB_INVALID;
        }
    }
    cpu->tlb_filled_count = 0;
}

void clearBanks(Cpu* cpu)
{
    for (int segment = 0; segment < 16; segment++) {
        cpu->tlb_banks[segment][0].count = 0;
        cpu->tlb_banks[segment][1].count = 0;
    }
}

}  // namespace

uint8_t* mmuHostPointer(Cpu* cpu, uint32_t physical_address, bool for_write)
{
    const MemoryRegion* region = findRegion(cpu, physical_address);
    if (region == nullptr || (for_write && !region->writable)) {
        return nullptr;
    }
    return region->host + (physical_address - region->base);
}

bool mmuProbe(Cpu* cpu, uint32_t effective_address, AccessKind kind, uint32_t* physical_address)
{
    return translate(cpu, effective_address, kind, false, physical_address) == TRANSLATE_OK;
}

void mmuSelectTables(Cpu* cpu)
{
    const int user = (cpu->msr & MSR_PR) ? 1 : 0;
    const int data_mode = ((cpu->msr & MSR_DR) ? 2 : 0) | user;
    const int exec_mode = ((cpu->msr & MSR_IR) ? 2 : 0) | user;
    cpu->tlb_read = cpu->tlb_read_all[data_mode];
    cpu->tlb_write = cpu->tlb_write_all[data_mode];
    cpu->tlb_exec = cpu->tlb_exec_all[exec_mode];
}

// Mac OS 9's nanokernel reloads segment registers and BATs at every task switch, thousands of times a second,
// so a flush clears only the entries filled since the last one (docs/ppc/08-speed.md section 3)
void mmuFlush(Cpu* cpu)
{
    clearBanks(cpu);
    flushTables(cpu);
}


// The entries of one segment (the top four bits of the address), after an mtsr or mtsrin
void mmuFlushSegment(Cpu* cpu, uint32_t segment)
{
    if (cpu->tlb_filled_count > TLB_FILL_LOG) {
        flushTables(cpu);
        return;
    }
    int kept = 0;
    for (int i = 0; i < cpu->tlb_filled_count; i++) {
        TlbEntry* entry = cpu->tlb_filled[i];
        if (entry->tag != TLB_INVALID && (entry->tag >> 28) == segment) {
            entry->tag = TLB_INVALID;
        } else if (entry->tag != TLB_INVALID) {
            cpu->tlb_filled[kept++] = entry;
        }
    }
    cpu->tlb_filled_count = kept;
}

void mmuSwitchSegment(Cpu* cpu, uint32_t segment, uint32_t old_value)
{
    const uint32_t new_value = cpu->sr[segment];
    TlbBank* banks = cpu->tlb_banks[segment];
    // The bank for the old value: the one that already has it, else the one used longest ago
    int save = banks[0].count != 0 && banks[0].sr == old_value ? 0
               : banks[1].count != 0 && banks[1].sr == old_value ? 1
                                                                  : cpu->tlb_bank_next[segment];
    if (banks[save].count != 0 && banks[save].sr == new_value) {
        save ^= 1;      // never over the entries about to come back
    }
    cpu->tlb_bank_next[segment] = (uint8_t)(save ^ 1);
    TlbBank* saved = &banks[save];
    saved->sr = old_value;
    saved->count = 0;
    if (cpu->tlb_filled_count > TLB_FILL_LOG) {
        flushTables(cpu);       // too many filled to list: nothing to put aside
    } else {
        int kept = 0;
        for (int i = 0; i < cpu->tlb_filled_count; i++) {
            TlbEntry* entry = cpu->tlb_filled[i];
            if (entry->tag == TLB_INVALID) {
                continue;
            }
            if ((entry->tag >> 28) != segment) {
                cpu->tlb_filled[kept++] = entry;
                continue;
            }
            if (saved->count < TLB_BANK_ENTRIES) {
                saved->slot[saved->count] = entry;
                saved->entry[saved->count] = *entry;
                saved->count++;
            }
            entry->tag = TLB_INVALID;
        }
        cpu->tlb_filled_count = kept;
    }
    const TlbBank* back = &banks[save ^ 1];
    if (back->count == 0 || back->sr != new_value) {
        return;
    }
    for (uint32_t i = 0; i < back->count; i++) {
        TlbEntry* slot = back->slot[i];
        if (slot->tag != TLB_INVALID || cpu->tlb_filled_count >= TLB_FILL_LOG) {
            continue;       // something newer has the slot, or the list is full (it would not be cleared)
        }
        *slot = back->entry[i];
        cpu->tlb_filled[cpu->tlb_filled_count++] = slot;
    }
}

void mmuFlushRange(Cpu* cpu, uint32_t effective_address, uint32_t size)
{
    const uint64_t start = effective_address;
    const uint64_t end = start + size;
    const auto inside = [&](const TlbEntry* entry) {
        const uint64_t page = entry->tag & 0xFFFFF000u;
        return entry->tag != TLB_INVALID && page >= start && page < end;
    };
    if (cpu->tlb_filled_count > TLB_FILL_LOG) {
        flushTables(cpu);
    } else {
        int kept = 0;
        for (int i = 0; i < cpu->tlb_filled_count; i++) {
            TlbEntry* entry = cpu->tlb_filled[i];
            if (inside(entry)) {
                entry->tag = TLB_INVALID;
            } else if (entry->tag != TLB_INVALID) {
                cpu->tlb_filled[kept++] = entry;
            }
        }
        cpu->tlb_filled_count = kept;
    }
    for (uint64_t segment = start >> 28; segment <= ((end - 1) >> 28) && segment < 16; segment++) {
        for (int b = 0; b < 2; b++) {
            TlbBank* bank = &cpu->tlb_banks[segment][b];
            uint32_t kept = 0;
            for (uint32_t i = 0; i < bank->count; i++) {
                if (!inside(&bank->entry[i])) {
                    bank->slot[kept] = bank->slot[i];
                    bank->entry[kept] = bank->entry[i];
                    kept++;
                }
            }
            bank->count = kept;
        }
    }
}

void mmuFlushPage(Cpu* cpu, uint32_t effective_address)
{
    clearBanks(cpu);
    const uint32_t index = (effective_address >> 12) & (TLB_SIZE - 1);
    for (int mode = 0; mode < TLB_MODES; mode++) {
        cpu->tlb_read_all[mode][index].tag = TLB_INVALID;
        cpu->tlb_write_all[mode][index].tag = TLB_INVALID;
        cpu->tlb_exec_all[mode][index].tag = TLB_INVALID;
    }
}

uint32_t mmuReadSlow(Cpu* cpu, uint32_t address, int size)
{
    if ((address & 0xFFF) + size > 0x1000) {
        uint32_t value = 0;
        for (int i = 0; i < size; i++) {
            value = (value << 8) | read8(cpu, address + i);
        }
        return value;
    }
    const uint32_t physical = translateOrFault(cpu, address, ACCESS_READ);
    const MemoryRegion* region = findRegion(cpu, physical);
    if (region == nullptr) {
        return cpu->bus.read(cpu->bus.opaque, physical, size);
    }
    const uint8_t* host = region->host + (physical - region->base);
    fillEntry(cpu, cpu->tlb_read, address, physical, host - (physical & 0xFFF));
    return loadHost(host, size);
}

void mmuWriteSlow(Cpu* cpu, uint32_t address, int size, uint32_t value)
{
    if ((address & 0xFFF) + size > 0x1000) {
        // Fault on the second page before anything is stored in the first
        translateOrFault(cpu, address, ACCESS_WRITE);
        translateOrFault(cpu, address + size - 1, ACCESS_WRITE);
        for (int i = 0; i < size; i++) {
            write8(cpu, address + i, value >> ((size - 1 - i) * 8));
        }
        return;
    }
    // A page the translator watches keeps its TLB entry, marked so that the fast path misses; its translation
    // is used as a hit's would be, so the page table sees what it would without the translator
    const TlbEntry* watched = TLB_ENTRY(cpu->tlb_write, address);
    const bool watched_hit = size != 0 && watched->tag == ((address & 0xFFFFF000) | TLB_WATCHED);
    const uint32_t physical = watched_hit ? watched->physical_page | (address & 0xFFF)
                                          : translateOrFault(cpu, address, ACCESS_WRITE);
    if (size == 0) {
        return;
    }
    const MemoryRegion* region = findRegion(cpu, physical);
    if (region == nullptr) {
        cpu->bus.write(cpu->bus.opaque, physical, size, value);
        return;
    }
    if (!region->writable) {
        return;     // a store to ROM changes nothing
    }
    uint8_t* host = region->host + (physical - region->base);
    fillEntry(cpu, cpu->tlb_write, address, physical, host - (physical & 0xFFF));
    if (cpu->jit_watch_stores && JIT_SLOW_WRITE(cpu, physical)) {
        // A page the translator holds code of: no fast path, and it hears of the write (docs/ppc/08-speed.md)
        TLB_ENTRY(cpu->tlb_write, address)->tag |= TLB_WATCHED;
        cpu->jit_page_written(cpu, physical, size);
    }
    storeHost(host, size, value);
}

void mmuDmaWritten(Cpu* cpu, uint32_t physical_address, uint32_t size)
{
    if (cpu->jit_page_written == nullptr || size == 0) {
        return;
    }
    const uint64_t last = ((uint64_t)physical_address + size - 1) >> 12;
    for (uint64_t page = physical_address >> 12; page <= last && page <= 0xFFFFF; page++) {
        if (JIT_SLOW_WRITE(cpu, (uint32_t)(page << 12))) {
            cpu->jit_page_written(cpu, (uint32_t)(page << 12), 0x1000);
        }
    }
}

// The execute TLB entry for `address`, made as a fetch would make it (the R bit set); false when the fetch would
// fault or the code is not in host memory, which the interpreter then takes (docs/ppc/08-speed.md section 14)
bool mmuFillExecute(Cpu* cpu, uint32_t address)
{
    uint32_t physical = 0;
    if (translate(cpu, address, ACCESS_EXECUTE, true, &physical) != TRANSLATE_OK) {
        return false;
    }
    const MemoryRegion* region = findRegion(cpu, physical);
    if (region == nullptr) {
        return false;
    }
    const uint8_t* host = region->host + (physical - region->base);
    fillEntry(cpu, cpu->tlb_exec, address, physical, host - (physical & 0xFFF));
    return true;
}

uint32_t mmuFetchSlow(Cpu* cpu, uint32_t address)
{
    const uint32_t physical = translateOrFault(cpu, address, ACCESS_EXECUTE);
    const MemoryRegion* region = findRegion(cpu, physical);
    if (region == nullptr) {
        return cpu->bus.read(cpu->bus.opaque, physical, 4);
    }
    const uint8_t* host = region->host + (physical - region->base);
    fillEntry(cpu, cpu->tlb_exec, address, physical, host - (physical & 0xFFF));
    return loadHost(host, 4);
}

uint32_t physicalRead(Cpu* cpu, uint32_t address, int size)
{
    const MemoryRegion* region = findRegion(cpu, address);
    if (region == nullptr || address + size - region->base > region->size) {
        return cpu->bus.read(cpu->bus.opaque, address, size);
    }
    return loadHost(region->host + (address - region->base), size);
}

void physicalWrite(Cpu* cpu, uint32_t address, int size, uint32_t value)
{
    const MemoryRegion* region = findRegion(cpu, address);
    if (region == nullptr || address + size - region->base > region->size) {
        cpu->bus.write(cpu->bus.opaque, address, size, value);
        return;
    }
    if (region->writable) {
        if (JIT_SLOW_WRITE(cpu, address)) {
            cpu->jit_page_written(cpu, address, size);      // a device's write over translated code
        }
        storeHost(region->host + (address - region->base), size, value);
    }
}

}  // namespace Emu68::PPC
