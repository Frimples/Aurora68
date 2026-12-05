/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The translator's run time: the dispatcher that replaces the interpreter's loop, the table of blocks,
// throwing code away when its page is written, linking blocks to each other, and the lockstep check.
// The code generator is jit_translate.cpp. docs/ppc/08-speed.md section 5 is the design.

#include "emu68/ppc/jit.hpp"

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "emu68/ppc/jit_emit.hpp"
#include "emu68/ppc/jit_internal.hpp"
#include "emu68/ppc/memory.hpp"

namespace Emu68::PPC {

namespace {

static inline JitState* JIT_OF(const Cpu* cpu)
{
    return (JitState*)cpu->jit;
}

static inline uint32_t BLOCK_HASH(uint32_t pc)
{
    return ((pc >> 2) ^ (pc >> 14)) & (JIT_HASH_SIZE - 1);
}

static inline uint32_t PAGE_HASH(uint32_t physical)
{
    return ((physical >> 12) ^ (physical >> 24)) & (JIT_PAGE_HASH_SIZE - 1);
}

static inline bool PAGE_BIT(const uint8_t* bits, uint32_t physical)
{
    return ((bits[physical >> 15] >> ((physical >> 12) & 7)) & 1) != 0;
}

void flushAll(JitState* jit)
{
    jit->code_ptr = jit->code_base;
    jit->block_count = 0;
    jit->link_count = 0;
    memset(jit->hash, 0, sizeof(jit->hash));
    memset(jit->page_hash, 0, sizeof(jit->page_hash));
    memset(jit->jump_cache, 0, sizeof(jit->jump_cache));
    memset(jit->code_pages, 0, sizeof(jit->code_pages));
    memset(jit->chunk_masks, 0, sizeof(jit->chunk_masks));
    memset(jit->site_cache, 0, sizeof(jit->site_cache));
    jit->stats.flushes++;
}

// The 128-byte pieces of a page that `bytes` bytes from `physical` cover (all inside one page)
static inline uint32_t CHUNK_BITS(uint32_t physical, uint32_t bytes)
{
    const uint32_t first = (physical & 0xFFF) >> JIT_CHUNK_SHIFT;
    const uint32_t last = ((physical & 0xFFF) + bytes - 1) >> JIT_CHUNK_SHIFT;
    const uint32_t upto = last >= 31 ? 0xFFFFFFFFu : (2u << last) - 1;
    return upto & ~((1u << first) - 1);
}

static inline uint32_t BLOCK_CHUNKS(const JitBlock* block)
{
    return CHUNK_BITS((block->physical & 0xFFFFF000) | block->span_start, block->span_end - block->span_start);
}

void removeFromHash(JitState* jit, JitBlock* block)
{
    JitBlock** link = &jit->hash[BLOCK_HASH(block->pc)];
    while (*link != nullptr) {
        if (*link == block) {
            *link = block->hash_next;
            return;
        }
        link = &(*link)->hash_next;
    }
}

// A block whose code has been written over: out of every table, and the exits linked to it go back to
// leaving through the dispatcher (their branch is to the instruction after it again)
void killBlock(JitState* jit, JitBlock* block)
{
    block->valid = false;
    removeFromHash(jit, block);
    JitBlock** cached = &jit->jump_cache[(block->pc >> 2) & (JIT_JUMP_CACHE_SIZE - 1)];
    if (*cached == block) {
        *cached = nullptr;
    }
    for (JitLink* link = block->incoming; link != nullptr; link = link->next) {
        Emitter::WRITE(link->site, 0x14000001);
        jit->host.flush_code(link->site, 4);
    }
    block->incoming = nullptr;
}

// A write of the bytes from `from` up to `to` (offsets in a watched page): the blocks whose instructions it
// touches are thrown away. The pieces only say where to look; a write beside a block's last instruction
// (Open Firmware keeps a variable's cell right after the `bl` that uses it) throws nothing away.
void invalidateRange(JitState* jit, Cpu* cpu, uint32_t page, uint32_t from, uint32_t to)
{
    uint32_t remaining = 0;
    bool killed = false;
    JitBlock** link = &jit->page_hash[PAGE_HASH(page << 12)];
    while (*link != nullptr) {
        JitBlock* block = *link;
        if ((block->physical >> 12) != page) {
            link = &block->page_next;
        } else if (block->span_start < to && block->span_end > from) {
            if (!killed && jit->host.write_begin != nullptr) {
                jit->host.write_begin();        // the links into it are patched back
            }
            killBlock(jit, block);
            killed = true;
            *link = block->page_next;
        } else {
            remaining |= BLOCK_CHUNKS(block);
            link = &block->page_next;
        }
    }
    if (killed && jit->host.write_end != nullptr) {
        jit->host.write_end();
    }
    if (page < JIT_CHUNK_PAGES) {
        jit->chunk_masks[page] = remaining;
    }
    if (remaining == 0) {
        jit->code_pages[page >> 3] &= (uint8_t)~(1u << (page & 7));
    }
    if (killed) {
        jit->stats.pages_invalidated++;
        auto* slot = &jit->writes[page & 63];
        if (slot->page != page) {
            slot->page = page;
            slot->count = 0;
        }
        slot->count++;
        slot->pc = cpu->pc;
        slot->from = (uint16_t)from;
        slot->to = (uint16_t)to;
        if (jit->options.trace) {
            jit->host.log("[jit] written: page %05x bytes %03x-%03x by the instruction at %08x\n", page, from, to,
                          cpu->pc);
        }
        cpu->stop_at = 0;   // the running block may be among them: it leaves at its next check (section 5.5)
    }
}

// A store to RAM through the slow path, a device's DMA, or (in the lockstep check) any store
[[maybe_unused]] void pageWritten(Cpu* cpu, uint32_t physical, uint32_t size)
{
    JitState* jit = JIT_OF(cpu);
    JitCheck* check = &jit->check;
    // Only the processor's stores are recorded: a device's (DMA started by a store to its register) happens
    // once, in the translation's run, and is neither undone nor replayed
    if (jit->options.check && check->bus.read != nullptr && !check->in_device && size <= 4) {
        if (check->write_count == JIT_CHECK_WRITES) {
            check->overflow = true;
        } else {
            JitWrite* write = &check->writes[check->write_count++];
            const uint8_t* host = mmuHostPointer(cpu, physical, true);
            write->physical = physical;
            write->size = size;
            for (uint32_t i = 0; i < size; i++) {
                write->old_bytes[i] = host != nullptr ? host[i] : 0;
            }
        }
    }
    const uint64_t end = (uint64_t)physical + (size != 0 ? size : 1);
    for (uint64_t page = physical >> 12; (page << 12) < end && page <= 0xFFFFF; page++) {
        const uint32_t page_address = (uint32_t)(page << 12);
        if (!PAGE_BIT(jit->code_pages, page_address)) {
            continue;
        }
        const uint64_t from = physical > page_address ? physical : page_address;
        const uint64_t to = end < page_address + 0x1000ull ? end : page_address + 0x1000ull;
        const uint32_t chunks = CHUNK_BITS((uint32_t)from, (uint32_t)(to - from));
        const uint32_t held = page < JIT_CHUNK_PAGES ? jit->chunk_masks[page] : 0xFFFFFFFFu;
        if ((held & chunks) != 0) {
            invalidateRange(jit, cpu, (uint32_t)page, (uint32_t)(from - page_address), (uint32_t)(to - page_address));
        }
    }
}

// A block's code is now watched: its page's write TLB entries are marked (mmu.cpp keeps using their
// translation; reads and fetches are untouched) and its pieces of the page are noted
void watchCode(JitState* jit, Cpu* cpu, const JitBlock* block)
{
    const uint32_t physical = block->physical;
    if (mmuHostPointer(cpu, physical, true) == nullptr) {
        return;     // ROM, which no store changes
    }
    const uint32_t page = physical >> 12;
    if (page < JIT_CHUNK_PAGES) {
        jit->chunk_masks[page] |= BLOCK_CHUNKS(block);
    }
    if (PAGE_BIT(jit->code_pages, physical)) {
        return;
    }
    jit->code_pages[page >> 3] |= (uint8_t)(1u << (page & 7));
    if (!cpu->jit_watch_stores) {
        return;     // the guest's icbi tells of changed code
    }
    for (int mode = 0; mode < TLB_MODES; mode++) {
        TlbEntry* table = cpu->tlb_write_all[mode];
        for (int i = 0; i < TLB_SIZE; i++) {
            if (table[i].tag != TLB_INVALID && table[i].physical_page == (physical & 0xFFFFF000)) {
                table[i].tag |= TLB_WATCHED;
            }
        }
    }
}

JitBlock* findBlock(JitState* jit, uint32_t pc, uint32_t physical, uint32_t msr)
{
    for (JitBlock* block = jit->hash[BLOCK_HASH(pc)]; block != nullptr; block = block->hash_next) {
        if (block->pc == pc && block->physical == physical && JIT_MODE_MATCHES(block, msr)) {
            return block;
        }
    }
    return nullptr;
}

JitBlock* translateBlock(JitState* jit, Cpu* cpu, uint32_t pc, uint32_t physical, const uint8_t* host_code)
{
    if (jit->code_ptr + JIT_BLOCK_RESERVE_WORDS > jit->code_end || jit->block_count == jit->block_capacity) {
        if (jit->options.trace) {
            jit->host.log("[jit] flush: %s full (%u blocks, %u links)\n",
                          jit->block_count == jit->block_capacity ? "the block table" : "the code memory",
                          jit->block_count, jit->link_count);
        }
        flushAll(jit);
    }
    if (jit->host.write_begin != nullptr) {
        jit->host.write_begin();
    }
    uint32_t* start = jit->code_ptr;
    JitBlock* block = jitTranslate(jit, cpu, pc, physical, host_code);
    if (jit->host.write_end != nullptr) {
        jit->host.write_end();
    }
    if (block == nullptr) {
        return nullptr;
    }
    jit->host.flush_code(start, (size_t)(jit->code_ptr - start) * 4);
    watchCode(jit, cpu, block);
    const uint32_t bucket = BLOCK_HASH(pc);
    block->hash_next = jit->hash[bucket];
    jit->hash[bucket] = block;
    const uint32_t page_bucket = PAGE_HASH(physical);
    block->page_next = jit->page_hash[page_bucket];
    jit->page_hash[page_bucket] = block;
    jit->stats.blocks_translated++;
    jit->stats.instructions_translated += block->length;
    if (jit->options.trace) {
        jit->host.log("[jit] block %08x physical %08x mode %x, %u instructions, %u bytes of code at +%x\n", pc,
                      physical, block->mode, block->length, (uint32_t)(jit->code_ptr - start) * 4,
                      (uint32_t)(start - jit->host.code) * 4);
    }
    return block;
}

// Points a block's exit straight at the block it leads to, in the same mode. Within one page the two share
// their translation; an exit to another page carries a guard (bit 0 of the source's address says so) that
// compares the execute TLB's physical page for the target with the one written into it here.
void linkExit(JitState* jit, const JitExit* exit, JitBlock* target)
{
    const bool guarded = ((uintptr_t)exit->source & 1) != 0;
    const JitBlock* source = (const JitBlock*)((uintptr_t)exit->source & ~(uintptr_t)1);
    // Linked already, and back only because its guard missed (the execute TLB entry was gone after a segment
    // switch, and the dispatcher has just made it again): nothing to do
    const uint32_t insn = Emitter::READ(exit->site);
    if ((insn & 0xFC000000) == 0x14000000) {
        const int32_t words = (int32_t)(insn << 6) >> 6;
        if (exit->site + words == target->code) {
            return;
        }
    }
    if (jit->link_count == jit->link_capacity) {
        jit->flush_pending = true;      // an exit that cannot be linked would come back here every time
        return;
    }
    // The target must be right in every mode the source runs in: it may not depend on a bit the source ignores
    if (!source->valid || (target->mode_mask & ~source->mode_mask) != 0 ||
        (source->mode & target->mode_mask) != target->mode) {
        return;
    }
    const bool same_page =
        (source->physical >> 12) == (target->physical >> 12) && (source->pc >> 12) == (target->pc >> 12);
    if (!guarded && !same_page) {
        return;
    }
    JitLink* link = &jit->links[jit->link_count++];
    link->site = exit->site;
    link->next = target->incoming;
    target->incoming = link;
    if (jit->host.write_begin != nullptr) {
        jit->host.write_begin();
    }
    uint32_t* site = exit->site;
    if (guarded) {
        // The movz/movk four and three words before the site: the target's physical page
        const uint32_t page = target->physical & 0xFFFFF000;
        Emitter::WRITE(site - 4, (Emitter::READ(site - 4) & 0xFFE0001F) | ((page & 0xFFFF) << 5));
        Emitter::WRITE(site - 3, (Emitter::READ(site - 3) & 0xFFE0001F) | ((page >> 16) << 5));
    }
    Emitter::patch(site, target->code);
    if (jit->host.write_end != nullptr) {
        jit->host.write_end();
    }
    jit->host.flush_code(guarded ? site - 4 : site, guarded ? 20 : 4);
    jit->stats.links++;
}

void countOpcode(JitState* jit, uint32_t opcode)
{
    if (jit->opcode_counts != nullptr) {
        jit->opcode_counts[JIT_OPCODE_KIND(opcode)]++;
    }
}

// One instruction by the interpreter, outside any block
void interpretOne(JitState* jit, Cpu* cpu)
{
    const uint32_t opcode = fetch32(cpu, cpu->pc);
    jit->stats.single_steps++;
    countOpcode(jit, opcode);
    cpuExecuteOne(cpu, opcode);
}

// The lockstep check's bus: the translation's run reaches the devices and is recorded; the interpreter's
// run is given the same answers and its writes are compared instead of made
uint32_t checkBusRead(void* opaque, uint32_t address, int size)
{
    JitState* jit = (JitState*)opaque;
    JitCheck* check = &jit->check;
    if (check->replaying) {
        if (check->device_replayed >= check->device_count) {
            check->divergence = "the interpreter read a device the translation did not";
            return 0;
        }
        const JitDeviceAccess* access = &check->device[check->device_replayed++];
        if (access->write || access->address != address || access->size != size) {
            check->divergence = "device read differs";
        }
        return access->value;
    }
    check->in_device = true;
    const uint32_t value = check->bus.read(check->bus.opaque, address, size);
    check->in_device = false;
    if (check->device_count == JIT_CHECK_DEVICE) {
        check->overflow = true;
    } else {
        check->device[check->device_count++] = {address, size, value, false};
    }
    return value;
}

void checkBusWrite(void* opaque, uint32_t address, int size, uint32_t value)
{
    JitState* jit = (JitState*)opaque;
    JitCheck* check = &jit->check;
    if (check->replaying) {
        if (check->device_replayed >= check->device_count) {
            check->divergence = "the interpreter wrote a device the translation did not";
            return;
        }
        const JitDeviceAccess* access = &check->device[check->device_replayed++];
        if (!access->write || access->address != address || access->size != size || access->value != value) {
            check->divergence = "device write differs";
        }
        return;
    }
    check->in_device = true;
    check->bus.write(check->bus.opaque, address, size, value);
    check->in_device = false;
    if (check->device_count == JIT_CHECK_DEVICE) {
        check->overflow = true;
    } else {
        check->device[check->device_count++] = {address, size, value, true};
    }
}

uint64_t checkBusEvent(void* opaque, uint64_t now)
{
    JitState* jit = (JitState*)opaque;
    return jit->check.bus.event(jit->check.bus.opaque, now);
}

// Runs code that may leave through a PowerPC exception, catching the unwind here instead of in cpuRun.
// Nothing local is kept across the unwind: the state is all in `jit`.
void runCaught(JitState* jit, Cpu* cpu, const JitBlock* block)
{
    if (UNWIND_SAVE(cpu->unwind_buffer) == 0) {
        if (block != nullptr) {
            jit->enter(cpu, block->code);
        } else {
            while (cpu->insn_count < jit->check.jit_insn_count && !cpu->stopped) {
                cpuExecuteOne(cpu, fetch32(cpu, cpu->pc));
            }
        }
    }
}

bool translationChanged(const Cpu* a, const Cpu* b)
{
    return memcmp(a->sr, b->sr, sizeof(a->sr)) != 0 || a->spr[SPR_SDR1] != b->spr[SPR_SDR1] ||
           memcmp(&a->spr[SPR_IBAT0U], &b->spr[SPR_IBAT0U], 16 * sizeof(uint32_t)) != 0;
}

const char* compareState(const Cpu* jit_cpu, const Cpu* reference, char* detail)
{
    static const char* const NAMES[] = {"gpr", "fpr", "pc", "lr", "ctr", "cr", "xer", "fpscr", "msr", "sr", "spr",
                                        "reservation", "instruction count", "decrementer", "time base", "stopped"};
    for (int i = 0; i < 32; i++) {
        if (jit_cpu->gpr[i] != reference->gpr[i]) {
            detail[0] = (char)i;
            return NAMES[0];
        }
        if (jit_cpu->fpr_bits[i] != reference->fpr_bits[i]) {
            detail[0] = (char)i;
            return NAMES[1];
        }
    }
    detail[0] = 0;
    if (jit_cpu->pc != reference->pc) {
        return NAMES[2];
    }
    if (jit_cpu->lr != reference->lr) {
        return NAMES[3];
    }
    if (jit_cpu->ctr != reference->ctr) {
        return NAMES[4];
    }
    if (jit_cpu->cr != reference->cr) {
        return NAMES[5];
    }
    if (jit_cpu->xer != reference->xer) {
        return NAMES[6];
    }
    if (jit_cpu->fpscr != reference->fpscr) {
        return NAMES[7];
    }
    if (jit_cpu->msr != reference->msr) {
        return NAMES[8];
    }
    if (memcmp(jit_cpu->sr, reference->sr, sizeof(jit_cpu->sr)) != 0) {
        return NAMES[9];
    }
    for (int i = 0; i < 1024; i++) {
        if (jit_cpu->spr[i] != reference->spr[i]) {
            detail[0] = (char)(i & 0x7F);
            return NAMES[10];
        }
    }
    if (jit_cpu->reserve_valid != reference->reserve_valid ||
        (jit_cpu->reserve_valid && jit_cpu->reserve_address != reference->reserve_address)) {
        return NAMES[11];
    }
    if (jit_cpu->insn_count != reference->insn_count) {
        return NAMES[12];
    }
    if (jit_cpu->dec_zero_at != reference->dec_zero_at || jit_cpu->dec_pending != reference->dec_pending) {
        return NAMES[13];
    }
    if (jit_cpu->tb_offset != reference->tb_offset || jit_cpu->tb_rate != reference->tb_rate) {
        return NAMES[14];
    }
    if (jit_cpu->stopped != reference->stopped) {
        return NAMES[15];
    }
    return nullptr;
}

void reportDivergence(JitState* jit, Cpu* cpu, const JitBlock* block, const char* what, uint32_t detail)
{
    void (*log)(const char*, ...) = jit->host.log;
    const Cpu* before = (const Cpu*)jit->check.before;
    const Cpu* after = (const Cpu*)jit->check.after;
    if (log != nullptr) {
        log("[jit] check: divergence in the block at %08x (physical %08x, %u instructions, msr %08x) after "
            "instruction %llu: %s %u\n", block->pc, block->physical, block->length, before->msr,
            (unsigned long long)before->insn_count, what, detail);
        log("[jit]   translation: pc=%08x lr=%08x ctr=%08x cr=%08x xer=%08x count=%llu\n", after->pc, after->lr,
            after->ctr, after->cr, after->xer, (unsigned long long)after->insn_count);
        log("[jit]   interpreter: pc=%08x lr=%08x ctr=%08x cr=%08x xer=%08x count=%llu\n", cpu->pc, cpu->lr,
            cpu->ctr, cpu->cr, cpu->xer, (unsigned long long)cpu->insn_count);
        for (int i = 0; i < 32; i++) {
            if (after->gpr[i] != cpu->gpr[i] || before->gpr[i] != cpu->gpr[i]) {
                log("[jit]   r%d: before %08x, translation %08x, interpreter %08x\n", i, before->gpr[i],
                    after->gpr[i], cpu->gpr[i]);
            }
        }
        const uint8_t* host = mmuHostPointer(cpu, block->physical, false);
        for (uint32_t i = 0; host != nullptr && i < block->length; i++) {
            uint32_t opcode;
            memcpy(&opcode, host + i * 4, 4);
            log("[jit]   %08x: %08x\n", block->pc + i * 4, BE32(opcode));
        }
    }
    cpuStop(cpu, "the translator's lockstep check found a divergence");
}

// Runs the block with the translation, then the same instructions with the interpreter from the same state,
// and compares registers, time and memory writes (docs/ppc/08-speed.md section 5.8). The machine goes on
// from the translation's result, which is the interpreter's when they agree.
void checkBlock(JitState* jit, Cpu* cpu, const JitBlock* block)
{
    JitCheck* check = &jit->check;
    const size_t architected = offsetof(Cpu, regions);
    memcpy(check->before, cpu, architected);
    check->write_count = 0;
    check->device_count = 0;
    check->device_replayed = 0;
    check->replaying = false;
    check->overflow = false;
    check->divergence = nullptr;
    check->bus = cpu->bus;
    cpu->bus.opaque = jit;
    cpu->bus.read = checkBusRead;
    cpu->bus.write = checkBusWrite;
    cpu->bus.event = check->bus.event != nullptr ? checkBusEvent : nullptr;
    memcpy(check->saved_unwind, cpu->unwind_buffer, sizeof(check->saved_unwind));

    runCaught(jit, cpu, block);

    memcpy(check->after, cpu, architected);
    check->jit_insn_count = cpu->insn_count;
    check->jit_write_count = check->write_count;
    // What each written place holds at the end, then the old bytes back, the last write undone first
    for (int i = 0; i < check->write_count; i++) {
        JitWrite* write = &check->writes[i];
        const uint8_t* host = mmuHostPointer(cpu, write->physical, false);
        if (host != nullptr) {
            memcpy(write->new_bytes, host, write->size);
        }
    }
    for (int i = check->write_count - 1; i >= 0; i--) {
        JitWrite* write = &check->writes[i];
        uint8_t* host = mmuHostPointer(cpu, write->physical, true);
        if (host != nullptr) {
            memcpy(host, write->old_bytes, write->size);
        }
    }

    const Cpu* after = (const Cpu*)check->after;
    memcpy(cpu, check->before, architected);
    mmuSelectTables(cpu);
    if (translationChanged(cpu, after)) {
        mmuFlush(cpu);
    }
    check->replaying = true;
    void (*trace_exception)(Cpu*, uint32_t, uint32_t, uint32_t) = cpu->trace_exception;
    cpu->trace_exception = nullptr;
    runCaught(jit, cpu, nullptr);
    cpu->trace_exception = trace_exception;

    char detail = 0;
    const char* what = compareState(after, cpu, &detail);
    if (what == nullptr && check->divergence != nullptr) {
        what = check->divergence;
    }
    if (what == nullptr && !check->overflow) {
        const int jit_writes = check->jit_write_count;
        const int interpreter_writes = check->write_count - jit_writes;
        if (jit_writes != interpreter_writes) {
            what = "number of memory writes";
        }
        for (int i = 0; what == nullptr && i < jit_writes; i++) {
            const JitWrite* mine = &check->writes[i];
            const JitWrite* theirs = &check->writes[jit_writes + i];
            const uint8_t* host = mmuHostPointer(cpu, mine->physical, false);
            if (mine->physical != theirs->physical || mine->size != theirs->size) {
                what = "memory write address";
            } else if (host != nullptr && memcmp(host, mine->new_bytes, mine->size) != 0) {
                what = "memory written";
            }
        }
    }
    if (what != nullptr) {
        reportDivergence(jit, cpu, block, what, (uint8_t)detail);
    } else {
        memcpy(cpu, check->after, architected);
        mmuSelectTables(cpu);
    }
    cpu->bus = check->bus;
    check->bus.read = nullptr;
    memcpy(cpu->unwind_buffer, check->saved_unwind, sizeof(check->saved_unwind));
    jit->stats.checked_blocks++;
}

// Runs the guest until stop_at, in place of cpuRun's inner loop
[[maybe_unused]] void jitRun(Cpu* cpu)
{
    JitState* jit = JIT_OF(cpu);
    if (cpu->trace_insn != nullptr) {
        // Tracing sees every instruction: the interpreter's loop does that
        while (cpu->insn_count < cpu->stop_at) {
            const uint32_t opcode = fetch32(cpu, cpu->pc);
            cpu->trace_insn(cpu, opcode);
            cpuExecuteOne(cpu, opcode);
        }
        return;
    }
    JitExit last = {nullptr, nullptr};
    while (cpu->insn_count < cpu->stop_at) {
        if (jit->flush_pending) {
            jit->flush_pending = false;
            flushAll(jit);
            last.site = nullptr;
        }
        const uint32_t pc = cpu->pc;
        const TlbEntry* entry = TLB_ENTRY(cpu->tlb_exec, pc);
        if (entry->tag != (pc & 0xFFFFF000)) {
            jit->stats.dispatch_tlb_miss++;
            if (!mmuFillExecute(cpu, pc)) {
                interpretOne(jit, cpu);     // raises the ISI, or runs code from a device
                last.site = nullptr;
                continue;
            }
        }
        const uint32_t physical = entry->physical_page | (pc & 0xFFF);
        const uint32_t msr = cpu->msr;
        JitBlock** cached = &jit->jump_cache[(pc >> 2) & (JIT_JUMP_CACHE_SIZE - 1)];
        JitBlock* block = *cached;
        if (block == nullptr || block->pc != pc || block->physical != physical || !JIT_MODE_MATCHES(block, msr) ||
            !block->valid) {
            jit->stats.dispatch_cache_miss++;
            block = findBlock(jit, pc, physical, msr);
            if (block == nullptr) {
                const uint64_t flushes = jit->stats.flushes;
                block = translateBlock(jit, cpu, pc, physical, (const uint8_t*)(entry->addend + pc));
                if (jit->stats.flushes != flushes) {
                    last.site = nullptr;        // the block that exited is gone
                }
                if (block == nullptr) {
                    interpretOne(jit, cpu);
                    last.site = nullptr;
                    continue;
                }
            }
            *cached = block;
        }
        if (cpu->insn_count + block->length > cpu->stop_at || (block->needs_fp && (msr & MSR_FP) == 0)) {
            // The block would run past the next event (step up to it), or its floating point would raise the
            // FP-unavailable exception (the interpreter does that)
            interpretOne(jit, cpu);
            last.site = nullptr;
            continue;
        }
        if (jit->options.check) {
            checkBlock(jit, cpu, block);
            continue;
        }
        if (last.site != nullptr) {
            jit->stats.dispatch_unlinked++;
            linkExit(jit, &last, block);
        }
        jit->stats.block_entries++;
        last = jit->enter(cpu, block->code);
    }
}

}  // namespace

// The blocks lie in code memory in the order of the block table, so the one holding `site` is found by halving;
// a call site's answer is kept, since slow paths run often (TLB misses after Mac OS changes a segment register)
void jitSlowEnter(Cpu* cpu, const uint32_t* site, uint32_t index, uint64_t base)
{
    // `index` is the call site's packed argument: the instruction's place in the block in its low six bits,
    // its word in the block's page above (jit_translate.cpp slowArguments)
    JitState* jit = JIT_OF(cpu);
    const uint32_t word = index >> 6;
    index &= 63;
    auto* cached = &jit->site_cache[((uintptr_t)site >> 2) & 1023];
    if (cached->site == site) {
        cpu->pc = (cached->pc & 0xFFFFF000) | (word << 2);
        cpu->insn_count = base + index;
        return;
    }
    uint32_t low = 0;
    uint32_t high = jit->block_count;
    while (high - low > 1) {
        const uint32_t middle = (low + high) / 2;
        if (jit->blocks[middle].code <= site) {
            low = middle;
        } else {
            high = middle;
        }
    }
    cached->site = site;
    cached->pc = jit->blocks[low].pc;
    cpu->pc = (jit->blocks[low].pc & 0xFFFFF000) | (word << 2);
    cpu->insn_count = base + index;
}

// Called from translated code for an instruction it does not translate itself
void jitFallback(Cpu* cpu, uint32_t opcode)
{
    JitState* jit = JIT_OF(cpu);
    jit->stats.fallback_instructions++;
    countOpcode(jit, opcode);
    cpuExecuteOne(cpu, opcode);
}

bool jitAttach(Cpu* cpu, const JitHost* host, const JitOptions* options)
{
#if !defined(__aarch64__)
    (void)cpu;
    (void)host;
    (void)options;
    return false;
#else
    static_assert(sizeof(TlbEntry) == 16, "translated code indexes the TLB in 16-byte entries");
    const size_t state_bytes = (sizeof(JitState) + 63) & ~(size_t)63;
    const size_t per_block = sizeof(JitBlock) + sizeof(JitLink);
    if (host->data == nullptr || host->data_bytes < state_bytes + 1024 * per_block || host->code == nullptr ||
        host->code_bytes < 256 * 1024 || host->flush_code == nullptr) {
        return false;
    }
    JitState* jit = (JitState*)host->data;
    memset(jit, 0, sizeof(*jit));
    jit->host = *host;
    jit->options = *options;
    if (jit->options.max_block == 0 || jit->options.max_block > JIT_MAX_BLOCK) {
        jit->options.max_block = JIT_MAX_BLOCK;
    }
    jit->cpu = cpu;
    jit->blocks = (JitBlock*)((uint8_t*)host->data + state_bytes);
    jit->block_capacity = (uint32_t)((host->data_bytes - state_bytes) / per_block);
    jit->links = (JitLink*)(jit->blocks + jit->block_capacity);
    jit->link_capacity = jit->block_capacity;
    memset(jit->all_pages, 0xFF, sizeof(jit->all_pages));

    jit->code_ptr = host->code;
    jit->code_end = host->code + host->code_bytes / 4;
    if (host->write_begin != nullptr) {
        host->write_begin();
    }
    jitEmitTrampolines(jit);
    if (host->write_end != nullptr) {
        host->write_end();
    }
    host->flush_code(host->code, (size_t)(jit->code_ptr - host->code) * 4);
    jit->code_base = jit->code_ptr;
    flushAll(jit);
    jit->stats.flushes = 0;

    cpu->jit = jit;
    cpu->jit_slow_writes = options->check ? jit->all_pages : jit->code_pages;
    cpu->jit_watch_stores = options->check || options->watch_stores;
    cpu->jit_page_written = pageWritten;
    cpu->jit_run = jitRun;
    mmuFlush(cpu);      // no write entry may predate the watch on code pages
    return true;
#endif
}

void jitDetach(Cpu* cpu)
{
    cpu->jit_run = nullptr;
    cpu->jit_page_written = nullptr;
    cpu->jit_slow_writes = nullptr;
    cpu->jit_watch_stores = false;
    cpu->jit = nullptr;
}

void jitFlush(Cpu* cpu)
{
    if (cpu->jit != nullptr) {
        flushAll(JIT_OF(cpu));
    }
}

void jitReportWrites(Cpu* cpu)
{
    JitState* jit = JIT_OF(cpu);
    if (jit == nullptr) {
        return;
    }
    for (int shown = 0; shown < 6; shown++) {
        int best = -1;
        for (int i = 0; i < 64; i++) {
            if (jit->writes[i].count != 0 && (best < 0 || jit->writes[i].count > jit->writes[best].count)) {
                best = i;
            }
        }
        if (best < 0) {
            break;
        }
        jit->host.log("[PPC]   code written over: page %05x000 %u times, last bytes %03x-%03x by the "
                      "instruction at %08x\n", jit->writes[best].page, jit->writes[best].count,
                      jit->writes[best].from, jit->writes[best].to,
                      jit->writes[best].pc);
        jit->writes[best].count = 0;
    }
    memset(jit->writes, 0, sizeof(jit->writes));
}

void jitGetStats(const Cpu* cpu, JitStats* stats)
{
    const JitState* jit = JIT_OF(cpu);
    if (jit == nullptr) {
        memset(stats, 0, sizeof(*stats));
        return;
    }
    *stats = jit->stats;
    stats->code_bytes_used = (uint64_t)(jit->code_ptr - jit->code_base) * 4;
}

void jitCountOpcodes(Cpu* cpu, uint64_t* counts)
{
    if (cpu->jit != nullptr) {
        JIT_OF(cpu)->opcode_counts = counts;
    }
}

}  // namespace Emu68::PPC
