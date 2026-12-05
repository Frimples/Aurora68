/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The translator of the full-system PowerPC core: PowerPC blocks translated to AArch64 and run in place of
// the interpreter's loop, with the interpreter as the fallback for every instruction it does not translate.
// docs/ppc/08-speed.md section 5 is its design and record. It runs on an AArch64 host only (the kernel,
// big-endian, and the native harness on an arm64 Mac, little-endian); elsewhere jitAttach says no.

#pragma once

#include <stdint.h>
#include <stddef.h>

#include "emu68/ppc/cpu.hpp"

namespace Emu68::PPC {

// What the embedder gives the translator: memory for code (readable, writable and executable, at least
// 256 KB), memory for its tables (jitDataBytes() of the code's size), and the functions that make written code runnable
struct JitHost {
    uint32_t* code;
    size_t code_bytes;
    void* data;
    size_t data_bytes;
    void (*write_begin)();                          // before code is written (macOS: write protection off)
    void (*write_end)();                            // after (macOS: on again)
    void (*flush_code)(void* start, size_t bytes);  // the data cache cleaned and the instruction cache invalidated
    void (*log)(const char* format, ...);
};

struct JitOptions {
    // Lockstep: every block is run by the translation and again by the interpreter on the state as it was,
    // and the two results are compared (docs/ppc/08-speed.md section 5.8). Many times slower.
    bool check;
    uint32_t max_block;                             // instructions in a block at most (1 to JIT_MAX_BLOCK)
    bool interpret_only;                            // translate every instruction as a call to the interpreter
    bool trace;                                     // a log line for every block translated and every flush
    bool watch_stores;                              // stores to pages with code invalidate it, not only icbi
};

constexpr uint32_t JIT_MAX_BLOCK = 64;
// Tables: about 3.5 MB fixed (2 MB of it the jump cache), the rest the blocks' descriptions and the links into
// them (80 bytes a block).
// Mac OS 9's blocks average about 260 bytes of code (docs/ppc/08-speed.md section 7), so a third of the code
// memory's size gives the table room for more blocks than the code memory holds.
constexpr size_t JIT_DATA_FIXED_BYTES = 4u << 20;

static inline size_t jitDataBytes(size_t code_bytes)
{
    return JIT_DATA_FIXED_BYTES + code_bytes / 3;
}

struct JitStats {
    uint64_t blocks_translated;
    uint64_t instructions_translated;
    uint64_t fallback_instructions;                 // executed through the interpreter from a block
    uint64_t single_steps;                          // executed by the interpreter outside any block
    uint64_t block_entries;                         // from the dispatcher (chained entries are not counted)
    uint64_t dispatch_unlinked;                     // of those, after an exit not linked yet
    uint64_t dispatch_tlb_miss;                     // dispatcher passes that found no execute TLB entry
    uint64_t dispatch_cache_miss;                   // dispatcher passes that missed the jump cache
    uint64_t links;
    uint64_t pages_invalidated;
    uint64_t flushes;
    uint64_t checked_blocks;
    uint64_t code_bytes_used;
};

bool jitAttach(Cpu* cpu, const JitHost* host, const JitOptions* options);
void jitDetach(Cpu* cpu);
// Throws away every translation
void jitFlush(Cpu* cpu);
void jitGetStats(const Cpu* cpu, JitStats* stats);
// Logs the pages whose translated code was written over most since the last call, and starts counting again
void jitReportWrites(Cpu* cpu);
// A histogram of the instructions the interpreter executes for the translator (fallbacks and single steps),
// for choosing what to translate next: see JIT_OPCODE_KIND; null to stop counting
void jitCountOpcodes(Cpu* cpu, uint64_t* counts);
constexpr int JIT_OPCODE_KINDS = 64 + 2048 + 1024;

// The histogram's index of an opcode: the primary opcode (0-63), or for groups 19, 31 and 63 their extended
// opcode after 64, 64 + 1024 and 64 + 2048
static inline uint32_t JIT_OPCODE_KIND(uint32_t opcode)
{
    const uint32_t primary = opcode >> 26;
    const uint32_t xo = (opcode >> 1) & 0x3FF;
    if (primary == 19) {
        return 64 + xo;
    }
    if (primary == 31) {
        return 64 + 1024 + xo;
    }
    if (primary == 63) {
        return 64 + 2048 + xo;
    }
    return primary;
}

}  // namespace Emu68::PPC
