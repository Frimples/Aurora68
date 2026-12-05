/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The full-system PowerPC core: a 32-bit PowerPC with the whole operating environment architecture
// (MSR, exceptions, BATs, segment registers, the hashed page table, decrementer and time base), as a
// Macintosh ROM's nanokernel needs it. It is an interpreter in portable C++ without a run-time
// library, so the same code runs in the kernel and as a program on the development machine. The
// user-mode JIT in src/PPC_*.cpp is separate; docs/ppc/01-architecture.md says how the two relate.

#pragma once

#include <stdint.h>
#include <stddef.h>

#if !defined(__aarch64__)
#include <setjmp.h>
#endif

namespace Emu68::PPC {

// Machine state register
constexpr uint32_t MSR_POW = 0x00040000;
constexpr uint32_t MSR_ILE = 0x00010000;
constexpr uint32_t MSR_EE = 0x00008000;
constexpr uint32_t MSR_PR = 0x00004000;
constexpr uint32_t MSR_FP = 0x00002000;
constexpr uint32_t MSR_ME = 0x00001000;
constexpr uint32_t MSR_FE0 = 0x00000800;
constexpr uint32_t MSR_SE = 0x00000400;
constexpr uint32_t MSR_BE = 0x00000200;
constexpr uint32_t MSR_FE1 = 0x00000100;
constexpr uint32_t MSR_IP = 0x00000040;
constexpr uint32_t MSR_IR = 0x00000020;
constexpr uint32_t MSR_DR = 0x00000010;
constexpr uint32_t MSR_RI = 0x00000002;
constexpr uint32_t MSR_LE = 0x00000001;

// Fixed-point exception register
constexpr uint32_t XER_SO = 0x80000000;
constexpr uint32_t XER_OV = 0x40000000;
constexpr uint32_t XER_CA = 0x20000000;

// Exception vectors
constexpr uint32_t VEC_RESET = 0x0100;
constexpr uint32_t VEC_MACHINE_CHECK = 0x0200;
constexpr uint32_t VEC_DSI = 0x0300;
constexpr uint32_t VEC_ISI = 0x0400;
constexpr uint32_t VEC_EXTERNAL = 0x0500;
constexpr uint32_t VEC_ALIGNMENT = 0x0600;
constexpr uint32_t VEC_PROGRAM = 0x0700;
constexpr uint32_t VEC_FP_UNAVAILABLE = 0x0800;
constexpr uint32_t VEC_DECREMENTER = 0x0900;
constexpr uint32_t VEC_SYSCALL = 0x0C00;
constexpr uint32_t VEC_TRACE = 0x0D00;

// SRR1 bits of a program exception
constexpr uint32_t PROG_FP_ENABLED = 0x00100000;
constexpr uint32_t PROG_ILLEGAL = 0x00080000;
constexpr uint32_t PROG_PRIVILEGED = 0x00040000;
constexpr uint32_t PROG_TRAP = 0x00020000;

// DSISR bits of a data storage interrupt (the same bits in SRR1 for an instruction storage interrupt)
constexpr uint32_t DSISR_NOT_FOUND = 0x40000000;
constexpr uint32_t DSISR_PROTECTION = 0x08000000;
constexpr uint32_t DSISR_STORE = 0x02000000;
constexpr uint32_t ISI_NO_EXECUTE = 0x10000000;

// Special purpose registers that have behaviour of their own; the others are plain storage
enum Spr : uint32_t {
    SPR_XER = 1,
    SPR_LR = 8,
    SPR_CTR = 9,
    SPR_DSISR = 18,
    SPR_DAR = 19,
    SPR_DEC = 22,
    SPR_SDR1 = 25,
    SPR_SRR0 = 26,
    SPR_SRR1 = 27,
    SPR_TBL_READ = 268,
    SPR_TBU_READ = 269,
    SPR_SPRG0 = 272,
    SPR_EAR = 282,
    SPR_TBL_WRITE = 284,
    SPR_TBU_WRITE = 285,
    SPR_PVR = 287,
    SPR_IBAT0U = 528,
    SPR_DBAT0U = 536,
    SPR_DBAT3L = 543,
    SPR_HID0 = 1008,
    SPR_HID1 = 1009,
    SPR_L2CR = 1017,
};

enum AccessKind {
    ACCESS_READ = 0,
    ACCESS_WRITE = 1,
    ACCESS_EXECUTE = 2,
};

// One stretch of guest physical memory backed by host memory (RAM or ROM)
struct MemoryRegion {
    uint32_t base;
    uint32_t size;
    uint8_t* host;
    bool writable;
};

// Everything that is not a MemoryRegion: the machine's devices. Values are what a big-endian load or
// store of that size carries.
struct Bus {
    void* opaque;
    uint32_t (*read)(void* opaque, uint32_t address, int size);
    void (*write)(void* opaque, uint32_t address, int size, uint32_t value);
    // Called when the core has run up to `event_at`; returns the next instruction count to stop at
    uint64_t (*event)(void* opaque, uint64_t now);
};

// One entry of the software TLB. `tag` is the effective page address, or TLB_INVALID. For a page of
// host memory, `addend` plus the effective address is the host address.
struct TlbEntry {
    uint32_t tag;
    uint32_t physical_page;
    uintptr_t addend;
};

constexpr int TLB_BANK_ENTRIES = 96;  // entries one segment keeps for a value it had (docs/ppc/08-speed.md section 13)

struct TlbBank {
    uint32_t sr;                      // the segment register's value the entries were made under
    uint32_t count;                   // 0: empty
    TlbEntry* slot[TLB_BANK_ENTRIES];
    TlbEntry entry[TLB_BANK_ENTRIES];
};

constexpr uint32_t TLB_INVALID = 1;
constexpr uint32_t TLB_WATCHED = 2;   // a write entry the fast path must miss (the translator's code pages, mmu.cpp)
constexpr int TLB_BITS = 10;
constexpr int TLB_SIZE = 1 << TLB_BITS;
constexpr int TLB_MODES = 4;          // translation on/off and supervisor/user
constexpr int MAX_REGIONS = 8;
constexpr int TLB_FILL_LOG = 512;     // TLB entries remembered between flushes (mmu.cpp, docs/ppc/08-speed.md)
constexpr int TB_RATE_BITS = 16;
constexpr uint32_t TB_RATE_ONE = 1u << TB_RATE_BITS;

struct Cpu {
    // User instruction set architecture
    uint32_t gpr[32];
    union {
        double fpr[32];
        uint64_t fpr_bits[32];
    };
    uint32_t pc;                      // the instruction being executed
    uint32_t next_pc;
    uint32_t lr;
    uint32_t ctr;
    uint32_t cr;
    uint32_t xer;
    uint32_t fpscr;

    // Operating environment architecture
    uint32_t msr;
    uint32_t sr[16];
    uint32_t spr[1024];
    uint32_t pvr;
    uint32_t reserve_address;
    bool reserve_valid;

    // Time: everything is counted in executed instructions. The time base advances by
    // `tb_rate / TB_RATE_ONE` every instruction and the decrementer counts down at the same rate.
    uint64_t insn_count;
    uint64_t stop_at;                 // the run loop leaves its fast path here
    uint64_t run_until;
    uint64_t event_at;                // the machine's next timed event
    uint64_t dec_zero_at;             // instruction count at which the decrementer passes zero
    uint64_t tb_offset;
    uint32_t tb_rate;                 // time-base ticks an instruction, as a fraction of TB_RATE_ONE
    bool dec_pending;
    bool external_irq;                // the level of the external interrupt input
    bool stopped;                     // a fatal condition; see stop_reason
    const char* stop_reason;

    // Memory
    MemoryRegion regions[MAX_REGIONS];
    int region_count;
    Bus bus;
    TlbEntry* tlb_read;               // the tables for the current MSR[DR], MSR[IR] and MSR[PR]
    TlbEntry* tlb_write;
    TlbEntry* tlb_exec;
    TlbEntry tlb_read_all[TLB_MODES][TLB_SIZE];
    TlbEntry tlb_write_all[TLB_MODES][TLB_SIZE];
    TlbEntry tlb_exec_all[TLB_MODES][TLB_SIZE];
    // The entries filled since the last flush, so that a flush clears only those. A count above
    // TLB_FILL_LOG means there were too many to list, and the next flush clears every table.
    TlbEntry* tlb_filled[TLB_FILL_LOG];
    int tlb_filled_count;
    // For each segment, the entries it had under its last two values (mmuSwitchSegment): Mac OS 9 switches all
    // sixteen segment registers between two address spaces thousands of times a second, and the entries come
    // back when the value does. Cleared by everything that could make one wrong (mmuFlush, mmuFlushPage).
    TlbBank tlb_banks[16][2];
    uint8_t tlb_bank_next[16];

    // Tracing, for bring-up
    void (*trace_insn)(Cpu* cpu, uint32_t opcode);
    void (*trace_exception)(Cpu* cpu, uint32_t vector, uint32_t srr0, uint32_t srr1_bits);
    void (*log)(const char* format, ...);

    uint64_t unwind_buffer[48];       // synchronous exceptions unwind to cpuRun() through this (unwind.cpp)

    // The translator's hooks (jit.cpp, docs/ppc/08-speed.md); all null while the interpreter runs alone.
    // jit_run replaces cpuRun's inner loop. A write to a physical page whose bit is set in jit_slow_writes is
    // never given a TLB fast path, and jit_page_written is told of it before the bytes change.
    void* jit;
    void (*jit_run)(Cpu* cpu);
    const uint8_t* jit_slow_writes;
    void (*jit_page_written)(Cpu* cpu, uint32_t physical_address, uint32_t size);
    // Whether the processor's own stores to those pages are watched as well. Without, the guest's icbi says
    // which code changed, as the architecture requires of it (docs/ppc/08-speed.md section 10); a device's
    // writes are watched either way.
    bool jit_watch_stores;
    // Instructions' worth of time passed asleep (MSR[POW]: the count moved on to the next event, nothing ran),
    // so that a host can tell the rate it actually executes at (the kernel's pacing)
    uint64_t insn_idle;
};

// Set-up
void cpuInit(Cpu* cpu, uint32_t pvr);
void cpuAddRegion(Cpu* cpu, uint32_t base, uint32_t size, uint8_t* host, bool writable);
void cpuReset(Cpu* cpu);

// Execution: runs until `instructions` more have been executed or the core has stopped
void cpuRun(Cpu* cpu, uint64_t instructions);
void cpuSetExternalInterrupt(Cpu* cpu, bool level);
void cpuStop(Cpu* cpu, const char* reason);
// One instruction, already fetched from cpu->pc: the translator's fallback (docs/ppc/08-speed.md)
void cpuExecuteOne(Cpu* cpu, uint32_t opcode);

// Raises a synchronous exception from inside an instruction; does not return
[[noreturn]] void cpuException(Cpu* cpu, uint32_t vector, uint32_t srr1_bits);
[[noreturn]] void cpuProgramException(Cpu* cpu, uint32_t reason);

// Registers with side effects
void cpuSetMsr(Cpu* cpu, uint32_t value);
uint32_t cpuReadSpr(Cpu* cpu, uint32_t number);
void cpuWriteSpr(Cpu* cpu, uint32_t number, uint32_t value);
uint64_t cpuTimeBase(const Cpu* cpu);
// The time base's frequency for a machine that runs `instructions_per_second` (the default is a tick every four)
void cpuSetTimeBaseRate(Cpu* cpu, uint32_t ticks_per_second, uint32_t instructions_per_second);
uint32_t cpuDecrementer(const Cpu* cpu);

// The floating-point instructions (cpu_fpu.cpp); false for an opcode that is not one
bool fpuExecute(Cpu* cpu, uint32_t opcode);

// Leaving an instruction for its exception handler (unwind.cpp): UNWIND_SAVE returns 0 when called
// and 1 when UNWIND_RESUME comes back to it
#if defined(__aarch64__)
extern "C" int unwindSave(uint64_t* buffer) __asm__("emu68_ppc_unwind_save") __attribute__((returns_twice));
extern "C" [[noreturn]] void unwindResume(uint64_t* buffer) __asm__("emu68_ppc_unwind_resume");
#define UNWIND_SAVE(buffer) unwindSave(buffer)
#define UNWIND_RESUME(buffer) unwindResume(buffer)
#else
#define UNWIND_SAVE(buffer) setjmp(*(jmp_buf*)(buffer))
#define UNWIND_RESUME(buffer) longjmp(*(jmp_buf*)(buffer), 1)
#endif

// Host byte order
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
static inline uint16_t BE16(uint16_t value) { return value; }
static inline uint32_t BE32(uint32_t value) { return value; }
static inline uint64_t BE64(uint64_t value) { return value; }
#else
static inline uint16_t BE16(uint16_t value) { return __builtin_bswap16(value); }
static inline uint32_t BE32(uint32_t value) { return __builtin_bswap32(value); }
static inline uint64_t BE64(uint64_t value) { return __builtin_bswap64(value); }
#endif

}  // namespace Emu68::PPC
