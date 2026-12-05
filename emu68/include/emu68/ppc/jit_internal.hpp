/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// What the translator's run time (jit.cpp) and its code generator (jit_translate.cpp) share.
// docs/ppc/08-speed.md section 5 describes the design these structures implement.

#pragma once

#include <stdint.h>
#include <stddef.h>

#include "emu68/ppc/cpu.hpp"
#include "emu68/ppc/jit.hpp"

namespace Emu68::PPC {

struct JitLink;

// One translated block: straight-line PowerPC code inside one 4 KB page, entered at its first instruction
struct JitBlock {
    uint32_t pc;                // effective address of the first instruction
    uint32_t physical;          // its physical address
    uint32_t mode;              // those MSR bits as they were when it was translated
    uint32_t mode_mask;         // the MSR bits the translation depends on (JIT_MODE_BITS)
    uint32_t* code;             // the entry point
    uint32_t length;            // instructions it runs from the entry to its end (a followed b counts)
    uint16_t span_start;        // the bytes of its page its instructions lie in, [span_start, span_end): with
    uint16_t span_end;          // the b instructions it follows they need not follow on from the entry
    bool needs_fp;              // it has native floating point: entered with MSR[FP] clear, the interpreter runs
    JitBlock* hash_next;        // the next block in the same lookup bucket
    JitBlock* page_next;        // the next block in the same page bucket
    JitLink* incoming;          // the exits of other blocks patched to jump here
    bool valid;                 // false once its code has been written over
};

// An exit of one block patched to jump straight into another; undone when the target is thrown away
struct JitLink {
    uint32_t* site;
    JitLink* next;
};

// The MSR bits a translation depends on: privileged instructions are translated for supervisor state only.
// MSR[FP] is not one: Mac OS switches it with every task, and keyed on it a fifth of the blocks were
// translated twice (docs/ppc/08-speed.md section 12). A block with floating point checks it once instead.
constexpr uint32_t JIT_MODE_BITS = MSR_PR;

static inline bool JIT_MODE_MATCHES(const JitBlock* block, uint32_t msr)
{
    return (msr & block->mode_mask) == block->mode;
}

// What a block's exit returns through the trampoline: the branch to patch so that the exit goes straight
// to the next block, and the block it is in (both null for an exit that is not to be linked)
struct JitExit {
    uint32_t* site;
    JitBlock* source;
};

using JitEnter = JitExit (*)(Cpu* cpu, const uint32_t* code);

constexpr int JIT_HASH_BITS = 14;
constexpr uint32_t JIT_HASH_SIZE = 1u << JIT_HASH_BITS;
constexpr int JIT_PAGE_HASH_BITS = 12;
constexpr uint32_t JIT_PAGE_HASH_SIZE = 1u << JIT_PAGE_HASH_BITS;
constexpr uint32_t JIT_JUMP_CACHE_BITS = 18;     // 32k entries missed half the time (08-speed.md section 12)
constexpr uint32_t JIT_JUMP_CACHE_SIZE = 1u << JIT_JUMP_CACHE_BITS;
constexpr uint32_t JIT_BITMAP_BYTES = (1u << 20) / 8;    // a bit for each 4 KB page of the 4 GB physical space
// Within a watched page, which 128-byte pieces hold translated code (a bit each), for the pages of the first
// 256 MB; a write that misses them throws nothing away (section 5.5). Above, a page counts as all code.
constexpr uint32_t JIT_CHUNK_SHIFT = 7;
constexpr uint32_t JIT_CHUNK_PAGES = 1u << 16;
// Room kept free for one block's code: JIT_MAX_BLOCK instructions at the worst case of each
constexpr size_t JIT_BLOCK_RESERVE_WORDS = JIT_MAX_BLOCK * 160 + 64;

// The lockstep check's record of one run of a block (jit.cpp, docs/ppc/08-speed.md section 5.8)
constexpr int JIT_CHECK_WRITES = 4096;
constexpr int JIT_CHECK_DEVICE = 512;

struct JitWrite {
    uint32_t physical;
    uint32_t size;
    uint8_t old_bytes[4];
    uint8_t new_bytes[4];
};

struct JitDeviceAccess {
    uint32_t address;
    int size;
    uint32_t value;
    bool write;
};

// The part of Cpu that a run of a block can change and that the check compares (everything before
// `regions`; the TLB is a cache and is not compared)
struct JitCheck {
    uint8_t before[sizeof(Cpu)];        // only the first offsetof(Cpu, regions) bytes are used
    uint8_t after[sizeof(Cpu)];
    JitWrite writes[JIT_CHECK_WRITES];
    int write_count;
    int jit_write_count;
    JitDeviceAccess device[JIT_CHECK_DEVICE];
    int device_count;
    int device_replayed;
    bool replaying;
    bool in_device;                     // inside a device access of the translation's run
    bool overflow;
    const char* divergence;
    Bus bus;                            // the machine's bus, while the check's wrapper is in place
    uint64_t saved_unwind[48];
    uint64_t jit_insn_count;
};

struct JitState {
    JitHost host;
    JitOptions options;
    Cpu* cpu;

    // Code memory: the trampolines first, then blocks one after another until it is full
    uint32_t* code_base;
    uint32_t* code_ptr;
    uint32_t* code_end;
    JitEnter enter;
    uint32_t* leave;                    // restores the host registers and returns {null, null}
    uint32_t* leave_link;               // the same, returning x0 and x1 as the exit's site and block
    uint32_t* lookup;                   // finds the block for the PC in w16 in the jump cache, else leaves
    // The shared slow paths (jitEmitTrampolines, docs/ppc/08-speed.md section 7): x17 the instruction's index
    // in its block; they store its PC and count (jitSlowEnter), keep x9-x15, call, and leave in the flags
    // whether the count after the instruction has reached stop_at (HS: leave the block)
    uint32_t* slow_read[3];             // for 1, 2 and 4 bytes: mmuReadSlow(w1), the value in w0
    uint32_t* slow_write[3];            // mmuWriteSlow(w1, w3)
    uint32_t* slow_fallback;            // jitFallback(w1 = the opcode)
    uint32_t* exit_next;                // leaves for the next instruction after a slow read or write
    uint32_t* exit_at;                  // leaves with the count in x17 and the PC in w16
    uint32_t* exit_link;                // leaves for the PC in w16 with x0 and x1 as the exit's site and block

    // jitSlowEnter's answers by call site: the block's first PC for a return address (cleared with the code)
    struct {
        const uint32_t* site;
        uint32_t pc;
    } site_cache[1024];

    JitBlock* blocks;
    uint32_t block_count;
    uint32_t block_capacity;
    JitBlock* hash[JIT_HASH_SIZE];
    JitBlock* page_hash[JIT_PAGE_HASH_SIZE];
    JitBlock* jump_cache[JIT_JUMP_CACHE_SIZE];

    uint8_t code_pages[JIT_BITMAP_BYTES];   // pages that hold translated code (writes to them are watched)
    uint32_t chunk_masks[JIT_CHUNK_PAGES];
    JitLink* links;                     // after the blocks in the data memory, as many as there are blocks
    uint32_t link_count;
    uint32_t link_capacity;
    bool flush_pending;                 // the link table is full: everything goes at the dispatcher's next pass
    uint8_t all_pages[JIT_BITMAP_BYTES];    // every bit set: the lockstep check watches every write

    // The pages whose code was written over most since the last report (jitReportWrites), a slot each by the
    // page's low bits: what makes the translator throw code away on a Pi (docs/ppc/08-speed.md section 9)
    struct {
        uint32_t page;
        uint32_t count;
        uint32_t pc;            // the instruction that wrote last
        uint16_t from;
        uint16_t to;
    } writes[64];

    uint64_t* opcode_counts;
    JitStats stats;
    JitCheck check;
};

// The code generator: translates the block at `pc` (physical address `physical`, its bytes at `host_code`,
// the rest of the page after it). Returns null when the code memory or the block table is full.
JitBlock* jitTranslate(JitState* jit, Cpu* cpu, uint32_t pc, uint32_t physical, const uint8_t* host_code);
// Emits the trampolines at the start of the code memory
void jitEmitTrampolines(JitState* jit);

// Functions that translated code calls
void jitFallback(Cpu* cpu, uint32_t opcode);
// A shared slow path's start: cpu->pc and the count of the instruction whose code called it from `site`
// (the return address); `index` packs its place in the block (low six bits) and its word in the page (above),
// and the block was entered at `base`
void jitSlowEnter(Cpu* cpu, const uint32_t* site, uint32_t index, uint64_t base);
void jitInstructionCacheBlockInvalidate(Cpu* cpu, uint32_t effective_address);

}  // namespace Emu68::PPC
