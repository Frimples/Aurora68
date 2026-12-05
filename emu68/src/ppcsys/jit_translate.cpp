/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The translator's code generator: one block of PowerPC instructions to AArch64. docs/ppc/08-speed.md
// section 5 is the design; in short:
//  - x19 holds the Cpu, x20 the instruction count at the block's entry, x21 and x22 the read and write TLBs;
//  - guest registers (r0-r31, LR, CTR, CR, XER) are cached in host registers within a block and written
//    back before every exit and every call that can look at them;
//  - loads and stores look the software TLB up inline and call mmuReadSlow/mmuWriteSlow on a miss;
//  - an instruction without a translation of its own is a call to the interpreter (jitFallback);
//  - before any call that can raise an exception or observe time, cpu->pc and cpu->insn_count are stored
//    exactly, and after it the block leaves if cpu->stop_at has been reached.

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "emu68/ppc/cpu.hpp"
#include "emu68/ppc/jit.hpp"
#include "emu68/ppc/jit_emit.hpp"
#include "emu68/ppc/jit_internal.hpp"
#include "emu68/ppc/memory.hpp"

namespace Emu68::PPC {

namespace {

// Host registers with a fixed role (all callee-saved, so they survive calls into C)
constexpr uint32_t X_CPU = 19;
constexpr uint32_t X_BASE = 20;         // cpu->insn_count when the block was entered
constexpr uint32_t X_TLB_READ = 21;
constexpr uint32_t X_TLB_WRITE = 22;
constexpr uint32_t X_KEEP = 28;         // one value an instruction keeps across a call (an update form's address)

// Host registers that cache guest registers: the callee-saved ones first, then caller-saved ones, which
// are reloaded after a call. x0-x8, x16 and x17 are scratch within one instruction; x18 is the platform's.
constexpr uint32_t CACHE_REGS[] = {23, 24, 25, 26, 27, 9, 10, 11, 12, 13, 14, 15};
constexpr int CACHE_COUNT = sizeof(CACHE_REGS) / sizeof(CACHE_REGS[0]);

// Guest registers the cache knows: r0-r31, then these
constexpr int SLOT_LR = 32;
constexpr int SLOT_CTR = 33;
constexpr int SLOT_CR = 34;
constexpr int SLOT_XER = 35;
constexpr int SLOT_COUNT = 36;

constexpr uint32_t OFF_GPR = offsetof(Cpu, gpr);
constexpr uint32_t OFF_PC = offsetof(Cpu, pc);
constexpr uint32_t OFF_LR = offsetof(Cpu, lr);
constexpr uint32_t OFF_CTR = offsetof(Cpu, ctr);
constexpr uint32_t OFF_CR = offsetof(Cpu, cr);
constexpr uint32_t OFF_XER = offsetof(Cpu, xer);
constexpr uint32_t OFF_RESERVE_ADDRESS = offsetof(Cpu, reserve_address);
constexpr uint32_t OFF_RESERVE_VALID = offsetof(Cpu, reserve_valid);
static_assert(OFF_RESERVE_VALID < 65536 && OFF_RESERVE_ADDRESS < 16380, "the reservation must be in reach (movz, ldr)");
constexpr uint32_t OFF_MSR = offsetof(Cpu, msr);
constexpr uint32_t OFF_INSN_COUNT = offsetof(Cpu, insn_count);
constexpr uint32_t OFF_STOP_AT = offsetof(Cpu, stop_at);
constexpr uint32_t OFF_TLB_READ = offsetof(Cpu, tlb_read);
constexpr uint32_t OFF_TLB_WRITE = offsetof(Cpu, tlb_write);
constexpr uint32_t OFF_TLB_EXEC = offsetof(Cpu, tlb_exec);
constexpr uint32_t OFF_FPR = offsetof(Cpu, fpr_bits);
constexpr uint32_t OFF_SPR = offsetof(Cpu, spr);
constexpr uint32_t OFF_PVR = offsetof(Cpu, pvr);
constexpr uint32_t OFF_TB_RATE = offsetof(Cpu, tb_rate);
constexpr uint32_t OFF_TB_OFFSET = offsetof(Cpu, tb_offset);
static_assert(OFF_SPR + 4 * 1023 < 16380 && OFF_TB_OFFSET < 32760, "fields must be in reach of a scaled offset");
static_assert(offsetof(JitBlock, pc) == 0 && offsetof(JitBlock, physical) == 4 && offsetof(JitBlock, mode) == 8 &&
              offsetof(JitBlock, mode_mask) == 12 &&
              offsetof(JitBlock, code) == 16, "the lookup stub reads JitBlock at these offsets");
static_assert(OFF_TLB_WRITE < 32760 && OFF_STOP_AT < 32760, "fields must be in reach of a scaled 12-bit offset");
static_assert(OFF_MSR < 16380 && OFF_XER < 16380, "fields must be in reach of a scaled 12-bit offset");

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
constexpr bool HOST_BIG_ENDIAN = true;
#else
constexpr bool HOST_BIG_ENDIAN = false;
#endif

static inline uint32_t FIELD_D(uint32_t op) { return (op >> 21) & 31; }
static inline uint32_t FIELD_A(uint32_t op) { return (op >> 16) & 31; }
static inline uint32_t FIELD_B(uint32_t op) { return (op >> 11) & 31; }
static inline uint32_t FIELD_XO(uint32_t op) { return (op >> 1) & 0x3FF; }
static inline uint32_t FIELD_SIMM(uint32_t op) { return (uint32_t)(int32_t)(int16_t)op; }
static inline uint32_t FIELD_UIMM(uint32_t op) { return op & 0xFFFF; }
static inline uint32_t FIELD_SPR(uint32_t op) { return ((op >> 16) & 0x1F) | ((op >> 6) & 0x3E0); }
static inline bool FIELD_RC(uint32_t op) { return (op & 1) != 0; }
static inline bool FIELD_OE(uint32_t op) { return (op & 0x400) != 0; }

static inline uint32_t ROTATE_MASK(uint32_t begin, uint32_t end)
{
    const uint32_t from_begin = 0xFFFFFFFFu >> begin;
    const uint32_t to_end = 0xFFFFFFFFu << (31 - end);
    return begin <= end ? (from_begin & to_end) : (from_begin | to_end);
}

// The shared slow paths' index for an access of 1, 2 or 4 bytes
static inline uint32_t SIZE_INDEX(uint32_t size)
{
    return size == 1 ? 0 : size == 2 ? 1 : 2;
}

static inline uint32_t SLOT_OFFSET(int slot)
{
    switch (slot) {
        case SLOT_LR:
            return OFF_LR;
        case SLOT_CTR:
            return OFF_CTR;
        case SLOT_CR:
            return OFF_CR;
        case SLOT_XER:
            return OFF_XER;
        default:
            return OFF_GPR + 4 * (uint32_t)slot;
    }
}

// True for an instruction after which the block must end and go back to the dispatcher: it changes the
// MSR, the address translation, or it is a branch (branches are translated, the others are fallbacks)
bool endsBlock(uint32_t op)
{
    switch (op >> 26) {
        case 16:        // bc
        case 17:        // sc
        case 18:        // b
            return true;
        case 19:
            switch (FIELD_XO(op)) {
                case 16:        // bclr
                case 528:       // bcctr
                case 50:        // rfi
                    return true;
                default:
                    return false;
            }
        case 31:
            switch (FIELD_XO(op)) {
                case 146:       // mtmsr
                case 210:       // mtsr
                case 242:       // mtsrin
                case 306:       // tlbie
                case 370:       // tlbia
                    return true;
                case 467: {     // mtspr: of a BAT or SDR1 only
                    const uint32_t spr = FIELD_SPR(op);
                    return spr == SPR_SDR1 || (spr >= SPR_IBAT0U && spr <= SPR_DBAT3L);
                }
                default:
                    return false;
            }
        case 0:
        case 1:
        case 2:
        case 4:
        case 5:
        case 6:
        case 9:
        case 22:
        case 30:
        case 56:
        case 57:
        case 58:
        case 60:
        case 61:
        case 62:
            return true;        // not an instruction: the interpreter raises the program exception
        default:
            return false;
    }
}

// The instructions that end a block by changing the MSR (the TLB tables the block's code uses with it)
bool changesMsr(uint32_t op)
{
    const uint32_t primary = op >> 26;
    return primary == 17 || (primary == 19 && FIELD_XO(op) == 50) || (primary == 31 && FIELD_XO(op) == 146);
}

// The PC in w16 (already stored in cpu->pc, the count in x20 and cpu->insn_count) to its block, through the
// execute TLB and the jump cache as the dispatcher would find it, and into it; to the dispatcher on a miss.
// The misses reach `leave` through one unconditional branch (b.cond and cbz reach only a megabyte).
void emitLookup(Emitter& e, const JitState* jit)
{
    if (jit->options.check) {
        e.b(jit->leave);        // the lockstep check compares one block at a time
        return;
    }
    uint32_t* misses[5];
    e.ldrX(0, X_CPU, OFF_TLB_EXEC);
    e.ubfx(1, 16, 12, TLB_BITS);
    e.addX(0, 0, 1, 4);
    e.ldpW(2, 3, 0, 0);
    e.andImm(4, 16, 0xFFFFF000);
    e.cmp(2, 4);
    misses[0] = e.bCondForward(COND_NE);
    e.andImm(5, 16, 0xFFF);
    e.orr(3, 3, 5);
    e.movImm64(6, (uint64_t)(uintptr_t)jit->jump_cache);
    e.ubfx(7, 16, 2, JIT_JUMP_CACHE_BITS);
    e.ldrXIdxScaled(6, 6, 7);
    misses[1] = e.cbzXForward(6);
    e.ldpW(8, 9, 6, 0);
    e.cmp(8, 16);
    misses[2] = e.bCondForward(COND_NE);
    e.cmp(9, 3);
    misses[3] = e.bCondForward(COND_NE);
    e.ldpW(8, 10, 6, 8);            // the block's mode and mode_mask
    e.ldrW(9, X_CPU, OFF_MSR);
    e.andReg(9, 9, 10);
    e.cmp(8, 9);
    misses[4] = e.bCondForward(COND_NE);
    e.ldrX(8, 6, 16);
    e.br(8);
    for (int i = 0; i < 5; i++) {
        e.land(misses[i]);
    }
    e.b(jit->leave);
}

struct Translator {
    JitState* jit;
    Cpu* cpu;
    Emitter e;
    JitBlock* block;
    uint32_t pc;            // the instruction being translated
    uint32_t index;         // its position in the block
    uint32_t length;
    bool supervisor;        // the block runs with MSR[PR] clear
    bool native;            // translate instructions natively (false: every one through the interpreter)

    // The register cache: which host register holds which guest register
    int8_t host_of[SLOT_COUNT];
    int8_t slot_of[32];
    uint64_t dirty;         // a bit for each slot whose host register is newer than memory
    uint32_t age[32];
    uint32_t clock;
    uint32_t pinned;        // host registers the current instruction is using

    void initCache()
    {
        memset(host_of, -1, sizeof(host_of));
        memset(slot_of, -1, sizeof(slot_of));
        memset(age, 0, sizeof(age));
        dirty = 0;
        clock = 0;
        pinned = 0;
        literal_count = 0;
        cold_count = 0;
    }

    // The host register for a guest register, loaded from memory if `load`
    uint32_t mapSlot(int slot, bool load)
    {
        int host = host_of[slot];
        if (host < 0) {
            int best = -1;
            for (int i = 0; i < CACHE_COUNT; i++) {
                const uint32_t candidate = CACHE_REGS[i];
                if (pinned & (1u << candidate)) {
                    continue;
                }
                if (slot_of[candidate] < 0) {
                    best = (int)candidate;
                    break;
                }
                if (best < 0 || age[candidate] < age[best]) {
                    best = (int)candidate;
                }
            }
            host = best;
            const int old = slot_of[host];
            if (old >= 0) {
                if (dirty & (1ull << old)) {
                    e.strW((uint32_t)host, X_CPU, SLOT_OFFSET(old));
                    dirty &= ~(1ull << old);
                }
                host_of[old] = -1;
            }
            host_of[slot] = (int8_t)host;
            slot_of[host] = (int8_t)slot;
            if (load) {
                e.ldrW((uint32_t)host, X_CPU, SLOT_OFFSET(slot));
            }
        }
        age[host] = ++clock;
        pinned |= 1u << host;
        return (uint32_t)host;
    }

    uint32_t readReg(int slot) { return mapSlot(slot, true); }

    // A host register to put the guest register's new value in; it counts as changed from here on
    uint32_t writeReg(int slot)
    {
        const uint32_t host = mapSlot(slot, false);
        dirty |= 1ull << slot;
        return host;
    }

    // A register both read and written (CR, XER, CTR)
    uint32_t modifyReg(int slot)
    {
        const uint32_t host = mapSlot(slot, true);
        dirty |= 1ull << slot;
        return host;
    }

    // Stores every changed guest register; the cache still holds them (they count as changed still, so
    // this can be used on a side path without disturbing the main path's bookkeeping)
    void writebackAll()
    {
        for (int slot = 0; slot < SLOT_COUNT; slot++) {
            if ((dirty & (1ull << slot)) && host_of[slot] >= 0) {
                e.strW((uint32_t)host_of[slot], X_CPU, SLOT_OFFSET(slot));
            }
        }
    }

    // After the interpreter ran an instruction on a side path: every cached register from memory again
    // (all changed ones were written back before the call, so memory is the truth)
    void reloadAllMapped()
    {
        for (int i = 0; i < CACHE_COUNT; i++) {
            const uint32_t host = CACHE_REGS[i];
            if (slot_of[host] >= 0) {
                e.ldrW(host, X_CPU, SLOT_OFFSET(slot_of[host]));
            }
        }
    }

    // The slow side of an inline fast path: the interpreter runs the whole instruction
    void slowViaInterpreter(uint32_t op)
    {
        writebackAll();
        e.movImm32(1, op);
        slowArguments();
        e.bl(jit->slow_fallback);
        reloadAllMapped();
        leaveIfStopped(false);
    }

    // After a call that may have changed any guest register (the interpreter): forget them all. Only after
    // writebackAll.
    void dropAll()
    {
        memset(host_of, -1, sizeof(host_of));
        memset(slot_of, -1, sizeof(slot_of));
        dirty = 0;
    }

    // What the shared slow paths take (jit->slow_*): this instruction's index in its block in x17; they find
    // the PC from where they were called (jitSlowEnter)
    void slowArguments()
    {
        e.movz(17, slowArgument(), 0);
    }

    // The instruction's place in the block and its word in the page, as jitSlowEnter takes them (a block that
    // follows a b is not contiguous, so the PC is not the entry's plus four times the place)
    uint32_t slowArgument() const { return index | (((pc & 0xFFF) >> 2) << 6); }

    // After a shared slow path, whose flags say whether stop_at has been reached: then the block leaves,
    // for the next instruction (`next`: a read or a write, after which cpu->pc and the count still name this
    // one) or for where the interpreter left the PC and the count (a fallback)
    void leaveIfStopped(bool next)
    {
        uint32_t* go_on = e.bCondForward(COND_LO);
        writebackAll();
        e.b(next ? jit->exit_next : jit->leave);
        e.land(go_on);
    }

    // After a call that may have moved stop_at (a device, a write over code, an interrupt): leave when it
    // is reached, as the interpreter's loop would after this instruction
    void exitCheck()
    {
        e.ldrX(16, X_CPU, OFF_STOP_AT);
        e.addImmX(17, X_BASE, index + 1);
        e.cmpX(17, 16);
        uint32_t* go_on = e.bCondForward(COND_LO);
        writebackAll();
        e.movImm32(16, pc + 4);
        e.b(jit->exit_at);
        e.land(go_on);
    }

    // The 64-bit constants the block loads with ldr (literal), placed after its code by finishLiterals
    struct Literal {
        uint64_t value;
        uint32_t* sites[JIT_MAX_BLOCK + 4];
        uint32_t count;
    };
    Literal literals[4];
    uint32_t literal_count;

    void loadLiteral(uint32_t rt, uint64_t value)
    {
        uint32_t i = 0;
        while (i < literal_count && literals[i].value != value) {
            i++;
        }
        if (i == literal_count) {
            if (literal_count == sizeof(literals) / sizeof(literals[0])) {
                e.movImm64(rt, value);
                return;
            }
            literals[i].value = value;
            literals[i].count = 0;
            literal_count++;
        }
        Literal* literal = &literals[i];
        if (literal->count == sizeof(literal->sites) / sizeof(literal->sites[0])) {
            e.movImm64(rt, value);
            return;
        }
        literal->sites[literal->count++] = e.ldrXLiteralForward(rt);
    }

    void finishLiterals()
    {
        if (literal_count == 0) {
            return;
        }
        if (((uintptr_t)e.here() & 7) != 0) {
            e.nop();
        }
        for (uint32_t i = 0; i < literal_count; i++) {
            for (uint32_t j = 0; j < literals[i].count; j++) {
                e.land(literals[i].sites[j]);
            }
            e.data64(literals[i].value);
        }
    }

    // Leaving the block for `target` after `count` instructions. Within the same page the exit can later be
    // linked straight to the target's block (jit.cpp linkExit).
    void exitTo(uint32_t target, uint32_t count)
    {
        writebackAll();
        e.addImmX(X_BASE, X_BASE, count);
        uint32_t* guard_miss[2] = {nullptr, nullptr};
        if ((target >> 12) != (block->pc >> 12)) {
            // Another page: the link (once made) is taken only while the execute TLB maps the target's page to
            // the physical page it had when the link was made; linkExit writes that page into the movz/movk
            const uint32_t entry = ((target >> 12) & (TLB_SIZE - 1)) * (uint32_t)sizeof(TlbEntry);
            e.ldrX(0, X_CPU, OFF_TLB_EXEC);
            e.ldrW(2, 0, entry);
            e.ldrW(3, 0, entry + 4);
            e.movImm32(4, target & 0xFFFFF000);
            e.cmp(2, 4);
            guard_miss[0] = e.bCondForward(COND_NE);
            e.movz(4, TLB_INVALID, 0);      // never a page: no link yet
            e.movk(4, 0, 16);
            e.cmp(3, 4);
            guard_miss[1] = e.bCondForward(COND_NE);
        }
        uint32_t* site = e.bForward();
        e.land(site);
        e.land(guard_miss[0]);
        e.land(guard_miss[1]);
        e.movImm32(16, target);
        e.adr(0, site);
        // The block's address with bit 0 set says the exit has the guard (linkExit)
        loadLiteral(1, (uint64_t)(uintptr_t)block | (guard_miss[0] != nullptr ? 1 : 0));
        e.b(jit->exit_link);
    }

    // Leaving for a target held in host register `target` (already a multiple of four) through the shared
    // lookup. Inline it was 25 instructions at every blr and bctr, a quarter of all the code; on the Pi's
    // 32 KB instruction cache the smaller code wins over a host branch of its own (docs/ppc/08-speed.md
    // section 7)
    void exitIndirect(uint32_t target, uint32_t count)
    {
        writebackAll();
        e.addImmX(X_BASE, X_BASE, count);
        e.strX(X_BASE, X_CPU, OFF_INSN_COUNT);
        e.mov(16, target);
        e.strW(16, X_CPU, OFF_PC);
        e.b(jit->lookup);
    }

    // The interpreter runs the instruction (it stores pc and the count itself)
    void fallback(uint32_t op)
    {
        writebackAll();
        dropAll();
        e.movImm32(1, op);
        slowArguments();
        e.bl(jit->slow_fallback);
        if (changesMsr(op)) {
            // rfi, sc, mtmsr: on through the lookup with the TLB tables of the new MSR, unless stop_at is reached
            // (they were three quarters of the dispatcher's passes: docs/ppc/08-speed.md section 14)
            uint32_t* go_on = e.bCondForward(COND_LO);
            e.b(jit->leave);
            e.land(go_on);
            e.ldrX(X_TLB_READ, X_CPU, OFF_TLB_READ);
            e.ldrX(X_TLB_WRITE, X_CPU, OFF_TLB_WRITE);
            e.ldrX(X_BASE, X_CPU, OFF_INSN_COUNT);
            e.ldrW(16, X_CPU, OFF_PC);
            e.b(jit->lookup);
        } else if (endsBlock(op)) {
            // The interpreter has stored the PC and the count: go on through the lookup
            e.ldrX(X_BASE, X_CPU, OFF_INSN_COUNT);
            e.ldrW(16, X_CPU, OFF_PC);
            e.b(jit->lookup);
        } else {
            leaveIfStopped(false);
        }
    }

    // Condition register field `field` from the host flags of a comparison, with XER[SO]
    void crFieldFromFlags(uint32_t field, bool is_signed)
    {
        const uint32_t xer = readReg(SLOT_XER);
        const uint32_t cr = modifyReg(SLOT_CR);
        e.movz(4, 2, 0);
        e.movz(5, 4, 0);
        e.csel(4, 5, 4, is_signed ? COND_GT : COND_HI);
        e.movz(5, 8, 0);
        e.csel(4, 5, 4, is_signed ? COND_LT : COND_LO);
        e.orr(4, 4, xer, SHIFT_LSR, 31);
        e.bfi(cr, 4, 28 - 4 * field, 4);
    }

    void recordCr0(uint32_t result)
    {
        e.cmpImm(result, 0);
        crFieldFromFlags(0, true);
    }

    // XER[CA] from the host carry flag
    void carryToXer()
    {
        e.cset(4, COND_HS);
        const uint32_t xer = modifyReg(SLOT_XER);
        e.bfi(xer, 4, 29, 1);
    }

    // The host carry flag from XER[CA]
    void xerToCarry()
    {
        const uint32_t xer = readReg(SLOT_XER);
        e.ubfx(4, xer, 29, 1);
        e.cmpImm(4, 1);
    }

    // rd = rn + a 32-bit constant
    void addConstant(uint32_t rd, uint32_t rn, uint32_t value)
    {
        if (value == 0) {
            if (rd != rn) {
                e.mov(rd, rn);
            }
        } else if (value < 4096) {
            e.addImm(rd, rn, value);
        } else if ((uint32_t)-value < 4096) {
            e.subImm(rd, rn, (uint32_t)-value);
        } else if ((value & 0xFFF) == 0 && value < (4096u << 12)) {
            e.emit(0x11400000 | ((value >> 12) << 10) | (rn << 5) | rd);        // add rd, rn, #imm, lsl #12
        } else {
            e.movImm32(5, value);
            e.add(rd, rn, 5);
        }
    }

    // The effective address of a D-form access into w1
    void addressD(uint32_t op, bool update)
    {
        const uint32_t ra = FIELD_A(op);
        if (ra == 0 && !update) {
            e.movImm32(1, FIELD_SIMM(op));
        } else {
            addConstant(1, readReg((int)ra), FIELD_SIMM(op));
        }
    }

    void addressX(uint32_t op, bool update)
    {
        const uint32_t ra = FIELD_A(op);
        const uint32_t rb = readReg((int)FIELD_B(op));
        if (ra == 0 && !update) {
            e.mov(1, rb);
        } else {
            e.add(1, readReg((int)ra), rb);
        }
    }

    // The inline TLB lookup for an access of `size` bytes at w1: leaves the entry's addend in x2, or
    // branches to the returned site when the access is not on a mapped page of host memory
    uint32_t* tlbLookup(uint32_t table, uint32_t size)
    {
        e.ubfx(2, 1, 12, TLB_BITS);
        e.addX(2, table, 2, 4);
        e.ldrW(3, 2, 0);
        if (size == 1) {
            e.andImm(4, 1, 0xFFFFF000);
        } else {
            // The entry is chosen by the first byte's page and its tag is the last byte's: equal only when
            // both are the same page (an entry's tag always has the entry's own index)
            e.addImm(4, 1, size - 1);
            e.andImm(4, 4, 0xFFFFF000);
        }
        e.cmp(4, 3);
        uint32_t* miss = e.bCondForward(COND_NE);
        e.ldrX(2, 2, 8);
        return miss;
    }

    // A load's or a store's slow side, emitted after the block's code (finishColdPaths) so that the fast side
    // runs straight on without a taken branch; it comes back to `resume`, or leaves
    struct ColdAccess {
        uint32_t* miss;             // the fast side's b.ne
        uint32_t* resume;           // where the fast side goes on
        uint64_t before;            // guest registers to store before the call (changed ones)
        uint64_t after;             // and on leaving after it
        int8_t host_of[SLOT_COUNT]; // the cache as it was
        bool store;
        bool reverse;
        bool sign;
        uint8_t size;
        uint16_t argument;          // slowArgument() of the instruction
        uint8_t value;              // the register stored, or loaded into
        int8_t update;              // the host register given the address (an update form), or -1
    };
    ColdAccess cold[JIT_MAX_BLOCK * 2];
    uint32_t cold_count;

    ColdAccess* coldAccess(uint32_t* miss)
    {
        if (cold_count == sizeof(cold) / sizeof(cold[0])) {
            e.overflow = true;      // not reached: one access an instruction (lmw/stmw are fallbacks here)
            return &cold[0];
        }
        ColdAccess* access = &cold[cold_count++];
        access->miss = miss;
        access->before = dirty;
        memcpy(access->host_of, host_of, sizeof(host_of));
        access->argument = (uint16_t)slowArgument();
        access->update = -1;
        return access;
    }

    void storeSlots(uint64_t slots, const int8_t* mapping)
    {
        for (int slot = 0; slot < SLOT_COUNT; slot++) {
            if ((slots & (1ull << slot)) && mapping[slot] >= 0) {
                e.strW((uint32_t)mapping[slot], X_CPU, SLOT_OFFSET(slot));
            }
        }
    }

    void finishColdPaths()
    {
        for (uint32_t i = 0; i < cold_count; i++) {
            const ColdAccess* access = &cold[i];
            e.land(access->miss);
            storeSlots(access->before, access->host_of);
            if (access->store) {
                if (access->reverse && access->size == 2) {
                    e.rev16(3, access->value);
                    e.uxth(3, 3);
                } else if (access->reverse) {
                    e.rev(3, access->value);
                } else {
                    e.mov(3, access->value);
                }
            }
            e.movz(17, access->argument, 0);
            e.bl((access->store ? jit->slow_write : jit->slow_read)[SIZE_INDEX(access->size)]);
            if (!access->store) {
                if (access->reverse) {
                    if (access->size == 2) {
                        e.rev16(0, 0);
                    } else {
                        e.rev(0, 0);
                    }
                }
                if (access->sign) {
                    e.sxth(access->value, 0);
                } else {
                    e.mov(access->value, 0);
                }
            }
            if (access->update >= 0) {
                e.mov((uint32_t)access->update, X_KEEP);
            }
            e.bCond(COND_LO, access->resume);
            storeSlots(access->after, access->host_of);
            e.b(jit->exit_next);
        }
    }

    // A load of `size` bytes from the address in w1 into guest register rd; `update` puts the address in
    // ra, `sign` extends a halfword, `reverse` is lhbrx/lwbrx
    void load(uint32_t size, int rd, int update_ra, bool sign, bool reverse)
    {
        if (update_ra >= 0) {
            e.mov(X_KEEP, 1);
        }
        const uint32_t dest = mapSlot(rd, false);
        const uint32_t update = update_ra >= 0 ? mapSlot(update_ra, false) : 0;
        uint32_t* miss = tlbLookup(X_TLB_READ, size);
        if (size == 1) {
            e.ldrbIdx(dest, 2, 1);
        } else if (size == 2) {
            e.ldrhIdx(dest, 2, 1);
            if (HOST_BIG_ENDIAN == reverse) {
                e.rev16(dest, dest);
            }
            if (sign) {
                e.sxth(dest, dest);
            }
        } else {
            e.ldrWIdx(dest, 2, 1);
            if (HOST_BIG_ENDIAN == reverse) {
                e.rev(dest, dest);
            }
        }
        if (update_ra >= 0) {
            e.mov(update, X_KEEP);
        }
        ColdAccess* access = coldAccess(miss);
        access->store = false;
        access->reverse = reverse;
        access->sign = sign;
        access->size = (uint8_t)size;
        access->value = (uint8_t)dest;
        access->update = update_ra >= 0 ? (int8_t)update : -1;
        dirty |= 1ull << rd;
        if (update_ra >= 0) {
            dirty |= 1ull << update_ra;
        }
        access->after = dirty;
        access->resume = e.here();
    }

    // A store of `size` bytes of guest register rs to the address in w1
    void store(uint32_t size, int rs, int update_ra, bool reverse)
    {
        const uint32_t value = readReg(rs);
        if (update_ra >= 0) {
            e.mov(X_KEEP, 1);
        }
        const uint32_t update = update_ra >= 0 ? mapSlot(update_ra, false) : 0;
        uint32_t* miss = tlbLookup(X_TLB_WRITE, size);
        uint32_t data = value;
        if (size == 2 && HOST_BIG_ENDIAN == reverse) {
            e.rev16(5, value);
            data = 5;
        } else if (size == 4 && HOST_BIG_ENDIAN == reverse) {
            e.rev(5, value);
            data = 5;
        }
        if (size == 1) {
            e.strbIdx(data, 2, 1);
        } else if (size == 2) {
            e.strhIdx(data, 2, 1);
        } else {
            e.strWIdx(data, 2, 1);
        }
        if (update_ra >= 0) {
            e.mov(update, X_KEEP);
        }
        ColdAccess* access = coldAccess(miss);
        access->store = true;
        access->reverse = reverse;
        access->sign = false;
        access->size = (uint8_t)size;
        access->value = (uint8_t)value;
        access->update = update_ra >= 0 ? (int8_t)update : -1;
        if (update_ra >= 0) {
            dirty |= 1ull << update_ra;
        }
        access->after = dirty;
        access->resume = e.here();
    }

    // b, bc, bclr and bcctr at the end of a block; with `side`, a bc inside one (isSideExit): the taken way
    // leaves through a linkable exit, the other goes on with the next instruction (docs/ppc/08-speed.md 16)
    void branch(uint32_t op, bool side = false)
    {
        const uint32_t primary = op >> 26;
        const bool link = (op & 1) != 0;
        const uint32_t next = pc + 4;
        if (primary == 18) {
            const uint32_t displacement = (uint32_t)(((int32_t)(op << 6)) >> 6) & ~3u;
            const uint32_t target = (op & 2) ? displacement : pc + displacement;
            if (link) {
                const uint32_t lr = writeReg(SLOT_LR);
                e.movImm32(lr, next);
            }
            exitTo(target, index + 1);
            return;
        }
        const uint32_t xo = FIELD_XO(op);
        const uint32_t bo = FIELD_D(op);
        const uint32_t bi = FIELD_A(op);
        // An indirect target is read before LR changes
        bool indirect = false;
        if (primary == 19) {
            indirect = true;
            const uint32_t source = readReg(xo == 16 ? SLOT_LR : SLOT_CTR);
            e.andImm(6, source, 0xFFFFFFFC);
        }
        const bool use_ctr = !(bo & 4) && !(primary == 19 && xo == 528);
        const bool use_cr = !(bo & 16);
        uint32_t ctr = 0;
        uint32_t cr = 0;
        if (use_ctr) {
            ctr = modifyReg(SLOT_CTR);
            e.subImm(ctr, ctr, 1);
        }
        if (use_cr) {
            cr = readReg(SLOT_CR);
        }
        if (link) {
            const uint32_t lr = writeReg(SLOT_LR);
            e.movImm32(lr, next);
        }
        // Every register is mapped before the first conditional jump, so both exits see the same cache.
        // A failed condition jumps to the not-taken exit.
        uint32_t* fails[2] = {nullptr, nullptr};
        if (use_ctr) {
            fails[0] = (bo & 2) ? e.cbnzForward(ctr) : e.cbzForward(ctr);
        }
        if (use_cr) {
            fails[1] = ((bo >> 3) & 1) ? e.tbzForward(cr, 31 - bi) : e.tbnzForward(cr, 31 - bi);
        }
        if (indirect) {
            exitIndirect(6, index + 1);
        } else {
            const uint32_t displacement = (uint32_t)(int32_t)(int16_t)(op & 0xFFFC);
            exitTo((op & 2) ? displacement : pc + displacement, index + 1);
        }
        if (fails[0] != nullptr || fails[1] != nullptr) {
            e.land(fails[0]);
            e.land(fails[1]);
            if (!side) {
                exitTo(next, index + 1);
            }
        }
    }

    bool translateArithmeticImmediate(uint32_t op)
    {
        const int rd = (int)FIELD_D(op);
        const int ra = (int)FIELD_A(op);
        switch (op >> 26) {
            case 7: {       // mulli
                const uint32_t a = readReg(ra);
                e.movImm32(5, FIELD_SIMM(op));
                e.mul(writeReg(rd), a, 5);
                return true;
            }
            case 8: {       // subfic
                const uint32_t a = readReg(ra);
                e.movImm32(5, FIELD_SIMM(op));
                e.subs(writeReg(rd), 5, a);
                carryToXer();
                return true;
            }
            case 10: {      // cmpli
                const uint32_t a = readReg(ra);
                const uint32_t value = FIELD_UIMM(op);
                if (value < 4096) {
                    e.cmpImm(a, value);
                } else {
                    e.movImm32(5, value);
                    e.cmp(a, 5);
                }
                crFieldFromFlags((op >> 23) & 7, false);
                return true;
            }
            case 11: {      // cmpi
                const uint32_t a = readReg(ra);
                const uint32_t value = FIELD_SIMM(op);
                if (value < 4096) {
                    e.cmpImm(a, value);
                } else if ((uint32_t)-value < 4096) {
                    e.cmnImm(a, (uint32_t)-value);
                } else {
                    e.movImm32(5, value);
                    e.cmp(a, 5);
                }
                crFieldFromFlags((op >> 23) & 7, true);
                return true;
            }
            case 12:        // addic
            case 13: {      // addic.
                const uint32_t a = readReg(ra);
                e.movImm32(5, FIELD_SIMM(op));
                const uint32_t d = writeReg(rd);
                e.adds(d, a, 5);
                carryToXer();
                if ((op >> 26) == 13) {
                    recordCr0(d);
                }
                return true;
            }
            case 14:        // addi
            case 15: {      // addis
                const uint32_t value = (op >> 26) == 14 ? FIELD_SIMM(op) : FIELD_UIMM(op) << 16;
                if (ra == 0) {
                    e.movImm32(writeReg(rd), value);
                } else {
                    const uint32_t a = readReg(ra);
                    addConstant(writeReg(rd), a, value);
                }
                return true;
            }
            default:
                return false;
        }
    }

    // ori, oris, xori, xoris, andi., andis.
    bool translateLogicalImmediate(uint32_t op)
    {
        const int rs = (int)FIELD_D(op);
        const int ra = (int)FIELD_A(op);
        const uint32_t primary = op >> 26;
        const uint32_t value = (primary & 1) ? FIELD_UIMM(op) << 16 : FIELD_UIMM(op);
        const uint32_t s = readReg(rs);
        const uint32_t a = writeReg(ra);
        if (value == 0) {
            if (primary >= 28) {
                e.mov(a, REG_ZR);
            } else if (a != s) {
                e.mov(a, s);
            }
        } else {
            bool done = false;
            if (primary <= 25) {
                done = e.orrImm(a, s, value);
            } else if (primary <= 27) {
                done = e.eorImm(a, s, value);
            } else {
                done = e.andImm(a, s, value);
            }
            if (!done) {
                e.movImm32(5, value);
                if (primary <= 25) {
                    e.orr(a, s, 5);
                } else if (primary <= 27) {
                    e.eor(a, s, 5);
                } else {
                    e.andReg(a, s, 5);
                }
            }
        }
        if (primary >= 28) {
            recordCr0(a);
        }
        return true;
    }

    // rlwimi, rlwinm, rlwnm
    bool translateRotate(uint32_t op)
    {
        const int rs = (int)FIELD_D(op);
        const int ra = (int)FIELD_A(op);
        const uint32_t sh = FIELD_B(op);
        const uint32_t mask = ROTATE_MASK((op >> 6) & 31, (op >> 1) & 31);
        const uint32_t primary = op >> 26;
        const uint32_t s = readReg(rs);
        if (primary == 23) {
            const uint32_t b = readReg((int)FIELD_B(op));
            e.neg(5, b);
            e.rorv(5, s, 5);
        } else if (sh != 0) {
            e.rorImm(5, s, 32 - sh);
        } else {
            e.mov(5, s);
        }
        if (primary == 20) {
            const uint32_t a = modifyReg(ra);
            if (mask == 0xFFFFFFFFu) {
                e.mov(a, 5);
            } else {
                e.andImm(5, 5, mask);
                e.andImm(a, a, ~mask);
                e.orr(a, a, 5);
            }
            if (FIELD_RC(op)) {
                recordCr0(a);
            }
            return true;
        }
        const uint32_t a = writeReg(ra);
        if (mask == 0xFFFFFFFFu) {
            e.mov(a, 5);
        } else {
            e.andImm(a, 5, mask);
        }
        if (FIELD_RC(op)) {
            recordCr0(a);
        }
        return true;
    }

    bool translateGroup19(uint32_t op)
    {
        const uint32_t xo = FIELD_XO(op);
        switch (xo) {
            case 0: {       // mcrf
                const uint32_t cr = modifyReg(SLOT_CR);
                e.ubfx(5, cr, 28 - 4 * ((op >> 18) & 7), 4);
                e.bfi(cr, 5, 28 - 4 * ((op >> 23) & 7), 4);
                return true;
            }
            case 150:       // isync: nothing to wait for
                return true;
            case 33:
            case 129:
            case 193:
            case 225:
            case 257:
            case 289:
            case 417:
            case 449: {     // condition register logic
                const uint32_t cr = modifyReg(SLOT_CR);
                e.ubfx(5, cr, 31 - FIELD_A(op), 1);
                e.ubfx(6, cr, 31 - FIELD_B(op), 1);
                switch (xo) {
                    case 33:
                        e.orr(5, 5, 6);
                        e.mvn(5, 5);
                        break;
                    case 129:
                        e.bic(5, 5, 6);
                        break;
                    case 193:
                        e.eor(5, 5, 6);
                        break;
                    case 225:
                        e.andReg(5, 5, 6);
                        e.mvn(5, 5);
                        break;
                    case 257:
                        e.andReg(5, 5, 6);
                        break;
                    case 289:
                        e.eon(5, 5, 6);
                        break;
                    case 417:
                        e.orn(5, 5, 6);
                        break;
                    default:
                        e.orr(5, 5, 6);
                        break;
                }
                e.bfi(cr, 5, 31 - FIELD_D(op), 1);
                return true;
            }
            default:
                return false;
        }
    }

    // add, subf and their carrying forms, without OE (the overflow forms go to the interpreter)
    // XER from the host flags of the arithmetic just done: CA from the carry, OV and the sticky SO from the
    // overflow, as the instruction asks
    void xerFromFlags(bool carry, bool overflow)
    {
        if (carry) {
            e.cset(4, COND_HS);
        }
        if (overflow) {
            e.cset(5, COND_VS);
        }
        if (carry || overflow) {
            const uint32_t xer = modifyReg(SLOT_XER);
            if (carry) {
                e.bfi(xer, 4, 29, 1);
            }
            if (overflow) {
                setOverflowFrom(xer, 5);
            }
        }
    }

    // OV from bit 0 of `flag`, and SO when it is set
    void setOverflowFrom(uint32_t xer, uint32_t flag)
    {
        e.bfi(xer, flag, 30, 1);
        e.orr(xer, xer, flag, SHIFT_LSL, 31);
    }

    // add, subf, neg and the carrying and extended forms, with their overflow (OE) forms. The host's flags
    // after adds/subs/adcs/sbcs are the PowerPC's carry and overflow: subtraction is rB + ~rA + 1 on both.
    bool translateAddSubtract(uint32_t op, uint32_t xo)
    {
        const bool overflow = FIELD_OE(op);
        const int rd = (int)FIELD_D(op);
        const int ra = (int)FIELD_A(op);
        const int rb = (int)FIELD_B(op);
        const uint32_t a = readReg(ra);
        bool carry = false;
        switch (xo) {
            case 266:       // add
            case 10: {      // addc
                const uint32_t b = readReg(rb);
                carry = xo == 10;
                if (carry || overflow) {
                    e.adds(6, a, b);
                } else {
                    e.add(6, a, b);
                }
                break;
            }
            case 40:        // subf
            case 8: {       // subfc
                const uint32_t b = readReg(rb);
                carry = xo == 8;
                if (carry || overflow) {
                    e.subs(6, b, a);
                } else {
                    e.sub(6, b, a);
                }
                break;
            }
            case 104:       // neg
                if (overflow) {
                    e.subs(6, REG_ZR, a);
                } else {
                    e.neg(6, a);
                }
                break;
            case 138:       // adde
            case 136:       // subfe
            case 202:       // addze
            case 200:       // subfze
            case 234:       // addme
            case 232: {     // subfme
                uint32_t b = REG_ZR;
                if (xo == 138 || xo == 136) {
                    b = readReg(rb);
                } else if (xo == 234 || xo == 232) {
                    e.movn(7, 0, 0);
                    b = 7;
                }
                carry = true;
                xerToCarry();
                if (xo == 138 || xo == 202 || xo == 234) {
                    e.adcs(6, a, b);
                } else {
                    e.sbcs(6, b, a);
                }
                break;
            }
            default:
                return false;
        }
        xerFromFlags(carry, overflow);
        const uint32_t d = writeReg(rd);
        e.mov(d, 6);
        if (FIELD_RC(op)) {
            recordCr0(d);
        }
        return true;
    }

    bool translateMultiplyDivide(uint32_t op, uint32_t xo)
    {
        const bool overflow = FIELD_OE(op) && (xo == 235 || xo == 491 || xo == 459);
        const int rd = (int)FIELD_D(op);
        const uint32_t a = readReg((int)FIELD_A(op));
        const uint32_t b = readReg((int)FIELD_B(op));
        switch (xo) {
            case 235:       // mullw: overflow when the 64-bit product is not its low word sign-extended
                if (overflow) {
                    e.smull(6, a, b);
                    e.cmpXSxtw(6, 6);
                    e.cset(5, COND_NE);
                } else {
                    e.mul(6, a, b);
                }
                break;
            case 75:        // mulhw
                e.smull(6, a, b);
                e.lsrImmX(6, 6, 32);
                break;
            case 11:        // mulhwu
                e.umull(6, a, b);
                e.lsrImmX(6, 6, 32);
                break;
            case 491:       // divw: the 750's results for the undefined cases, as the interpreter gives them
                e.sdiv(6, a, b);
                e.asrImm(7, a, 31);
                e.addImm(5, b, 1);
                e.eorImm(8, a, 0x80000000);
                e.orr(5, 5, 8);
                e.cmpImm(5, 0);
                e.cset(5, COND_EQ);         // 0x80000000 / -1
                e.cmpImm(b, 0);
                e.cset(8, COND_EQ);         // a zero divisor
                e.orr(5, 5, 8);
                e.cmpImm(5, 0);
                e.csel(6, 7, 6, COND_NE);
                break;
            case 459:       // divwu: zero for a zero divisor, as udiv gives
                e.udiv(6, a, b);
                if (overflow) {
                    e.cmpImm(b, 0);
                    e.cset(5, COND_EQ);
                }
                break;
            default:
                return false;
        }
        if (overflow) {
            setOverflowFrom(modifyReg(SLOT_XER), 5);
        }
        const uint32_t d = writeReg(rd);
        e.mov(d, 6);
        if (FIELD_RC(op)) {
            recordCr0(d);
        }
        return true;
    }

    // and, or, xor and the rest; sign extensions, cntlzw and the shifts
    bool translateLogical(uint32_t op, uint32_t xo)
    {
        const int rs = (int)FIELD_D(op);
        const int ra = (int)FIELD_A(op);
        const int rb = (int)FIELD_B(op);
        const uint32_t s = readReg(rs);
        uint32_t b = 0;
        const bool unary = xo == 954 || xo == 922 || xo == 26 || xo == 824;
        if (!unary) {
            b = readReg(rb);
        }
        switch (xo) {
            case 28:
                e.andReg(6, s, b);
                break;
            case 60:
                e.bic(6, s, b);
                break;
            case 444:
                e.orr(6, s, b);
                break;
            case 412:
                e.orn(6, s, b);
                break;
            case 316:
                e.eor(6, s, b);
                break;
            case 476:
                e.andReg(6, s, b);
                e.mvn(6, 6);
                break;
            case 124:
                e.orr(6, s, b);
                e.mvn(6, 6);
                break;
            case 284:
                e.eon(6, s, b);
                break;
            case 954:
                e.sxtb(6, s);
                break;
            case 922:
                e.sxth(6, s);
                break;
            case 26:
                e.clz(6, s);
                break;
            case 24:        // slw: a 64-bit shift of the zero-extended value gives zero for counts 32-63
                e.andImm(5, b, 63);
                e.lslvX(6, s, 5);
                break;
            case 536:       // srw
                e.andImm(5, b, 63);
                e.lsrvX(6, s, 5);
                break;
            case 824: {     // srawi
                const uint32_t count = rb;
                if (count == 0) {
                    e.mov(6, s);
                    e.mov(4, REG_ZR);
                } else {
                    e.asrImm(6, s, count);
                    e.lslImm(5, s, 32 - count);       // the bits shifted out
                    e.cmpImm(5, 0);
                    e.cset(5, COND_NE);
                    e.lsrImm(4, s, 31);
                    e.andReg(4, 4, 5);
                }
                const uint32_t xer = modifyReg(SLOT_XER);
                e.bfi(xer, 4, 29, 1);
                break;
            }
            case 792: {     // sraw
                e.andImm(5, b, 63);
                e.movz(7, 1, 0, true);
                e.lslvX(7, 7, 5);
                e.emit(0xD1000400 | (7 << 5) | 7);   // sub x7, x7, #1: the bits a shift by the count loses
                e.emit(0x6A000000 | (s << 16) | (7 << 5) | REG_ZR);     // tst w7, ws
                e.cset(4, COND_NE);
                e.lsrImm(8, s, 31);
                e.andReg(4, 4, 8);
                e.movz(8, 31, 0);
                e.cmpImm(5, 31);
                e.csel(5, 5, 8, COND_LS);
                e.asrv(6, s, 5);
                const uint32_t xer = modifyReg(SLOT_XER);
                e.bfi(xer, 4, 29, 1);
                break;
            }
            default:
                return false;
        }
        const uint32_t a = writeReg(ra);
        e.mov(a, 6);
        if (FIELD_RC(op)) {
            recordCr0(a);
        }
        return true;
    }

    // Floating point is translated natively. The block's first floating-point instruction checks MSR[FP] once
    // (it cannot change within a block): clear, the block leaves at that instruction, and the dispatcher has
    // the interpreter run it, which raises the FP-unavailable exception (jit.cpp jitRun)
    bool floatingPoint()
    {
        if (!block->needs_fp) {
            block->needs_fp = true;
            e.ldrW(16, X_CPU, OFF_MSR);
            uint32_t* enabled = e.tbnzForward(16, 13);      // MSR[FP], 0x2000
            writebackAll();
            e.addImmX(17, X_BASE, index);
            e.movImm32(16, pc);
            e.b(jit->exit_at);
            e.land(enabled);
        }
        return true;
    }

    // The time base at this instruction into host register `dest` (its upper word if `upper`): the
    // interpreter's cpuTimeBase, ((count * tb_rate) >> 16) + tb_offset with a 128-bit product
    void timeBase(uint32_t dest, bool upper)
    {
        e.addImmX(4, X_BASE, index);
        e.ldrW(5, X_CPU, OFF_TB_RATE);
        e.mulX(6, 4, 5);
        e.umulh(7, 4, 5);
        e.extrX(6, 7, 6, TB_RATE_BITS);
        e.ldrX(7, X_CPU, OFF_TB_OFFSET);
        e.addX(6, 6, 7);
        if (upper) {
            e.lsrImmX(6, 6, 32);
        }
        e.mov(dest, 6);
    }

    // mfspr: the registers cpuReadSpr reads as plain storage, the cached ones and the time base. Others
    // (DEC above all, which depends on time in another way) go to the interpreter. Keep in step with
    // cpuReadSpr (cpu.cpp).
    bool translateMoveFromSpr(uint32_t op)
    {
        const uint32_t spr = FIELD_SPR(op);
        const int rd = (int)FIELD_D(op);
        if ((spr & 0x10) && !supervisor) {
            return false;       // the interpreter raises the privileged-instruction exception
        }
        switch (spr) {
            case SPR_XER:
            case SPR_LR:
            case SPR_CTR: {
                const uint32_t source = readReg(spr == SPR_XER ? SLOT_XER : (spr == SPR_LR ? SLOT_LR : SLOT_CTR));
                e.mov(writeReg(rd), source);
                return true;
            }
            case SPR_TBL_READ:
            case SPR_TBU_READ:
            case SPR_TBL_WRITE:
            case SPR_TBU_WRITE:
                timeBase(writeReg(rd), spr == SPR_TBU_READ || spr == SPR_TBU_WRITE);
                return true;
            case SPR_PVR:
                e.ldrW(writeReg(rd), X_CPU, OFF_PVR);
                return true;
            case SPR_DSISR:
            case SPR_DAR:
            case SPR_SDR1:
            case SPR_SRR0:
            case SPR_SRR1:
            case SPR_SPRG0:
            case SPR_SPRG0 + 1:
            case SPR_SPRG0 + 2:
            case SPR_SPRG0 + 3:
            case SPR_HID0:
            case SPR_HID1:
                e.ldrW(writeReg(rd), X_CPU, OFF_SPR + 4 * spr);
                return true;
            default:
                if (spr >= SPR_IBAT0U && spr <= SPR_DBAT3L) {
                    e.ldrW(writeReg(rd), X_CPU, OFF_SPR + 4 * spr);
                    return true;
                }
                return false;
        }
    }

    // mtspr: the cached registers and those cpuWriteSpr stores without side effects. Keep in step with
    // cpuWriteSpr (cpu.cpp).
    bool translateMoveToSpr(uint32_t op)
    {
        const uint32_t spr = FIELD_SPR(op);
        const int rs = (int)FIELD_D(op);
        if ((spr & 0x10) && !supervisor) {
            return false;
        }
        switch (spr) {
            case SPR_XER:
            case SPR_LR:
            case SPR_CTR: {
                const uint32_t s = readReg(rs);
                const uint32_t dest = writeReg(spr == SPR_XER ? SLOT_XER : (spr == SPR_LR ? SLOT_LR : SLOT_CTR));
                if (spr == SPR_XER) {
                    e.andImm(dest, s, 0xE000007F);
                } else {
                    e.mov(dest, s);
                }
                return true;
            }
            case SPR_DSISR:
            case SPR_DAR:
            case SPR_SRR0:
            case SPR_SRR1:
            case SPR_SPRG0:
            case SPR_SPRG0 + 1:
            case SPR_SPRG0 + 2:
            case SPR_SPRG0 + 3:
                e.strW(readReg(rs), X_CPU, OFF_SPR + 4 * spr);
                return true;
            default:
                return false;
        }
    }

    // tw and twi: the condition inline; when it holds, the interpreter raises the trap
    bool trap(uint32_t op, uint32_t a, uint32_t b_or_none, uint32_t immediate = 0, bool is_immediate = false)
    {
        const uint32_t to = FIELD_D(op);
        if (to == 0) {
            return true;        // never traps
        }
        if (to == 31) {
            return false;       // always traps: the interpreter
        }
        if (is_immediate) {
            if (immediate < 4096) {
                e.cmpImm(a, immediate);
            } else if ((uint32_t)-immediate < 4096) {
                e.cmnImm(a, (uint32_t)-immediate);
            } else {
                e.movImm32(5, immediate);
                e.cmp(a, 5);
            }
        } else {
            e.cmp(a, b_or_none);
        }
        static const uint32_t CONDITIONS[5] = {COND_LT, COND_GT, COND_EQ, COND_LO, COND_HI};
        uint32_t* taken[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
        for (int i = 0; i < 5; i++) {
            if (to & (16u >> i)) {
                taken[i] = e.bCondForward(CONDITIONS[i]);
            }
        }
        uint32_t* done = e.bForward();
        for (int i = 0; i < 5; i++) {
            e.land(taken[i]);
        }
        slowViaInterpreter(op);
        e.land(done);
        return true;
    }

    // lfd, stfd and their indexed forms, in a block that runs with the FPU enabled: the 64-bit image moves
    // between memory and the FPR, through the interpreter on a TLB miss
    void floatDouble(uint32_t op, bool is_store, int fr, int update_ra)
    {
        uint32_t update = 0;
        if (update_ra >= 0) {
            update = readReg(update_ra);     // holds its value until the access is done (section 5.3)
        }
        uint32_t* miss = tlbLookup(is_store ? X_TLB_WRITE : X_TLB_READ, 8);
        if (is_store) {
            e.ldrX(5, X_CPU, OFF_FPR + 8 * (uint32_t)fr);
            if (!HOST_BIG_ENDIAN) {
                e.revX(5, 5);
            }
            e.strXIdx(5, 2, 1);
        } else {
            e.ldrXIdx(5, 2, 1);
            if (!HOST_BIG_ENDIAN) {
                e.revX(5, 5);
            }
            e.strX(5, X_CPU, OFF_FPR + 8 * (uint32_t)fr);
        }
        if (update_ra >= 0) {
            e.mov(update, 1);
        }
        uint32_t* done = e.bForward();
        e.land(miss);
        slowViaInterpreter(op);
        e.land(done);
        if (update_ra >= 0) {
            dirty |= 1ull << update_ra;
        }
    }

    // lmw and stmw: all the words on one page through one TLB lookup, else the interpreter. The guest
    // registers are in memory for it (written back and forgotten first).
    bool multiple(uint32_t op, bool is_store)
    {
        const uint32_t first = FIELD_D(op);
        const uint32_t ra = FIELD_A(op);
        const uint32_t count = 32 - first;
        writebackAll();
        dropAll();
        if (ra == 0) {
            e.movImm32(1, FIELD_SIMM(op));
        } else {
            e.ldrW(1, X_CPU, OFF_GPR + 4 * ra);
            addConstant(1, 1, FIELD_SIMM(op));
        }
        uint32_t* miss = tlbLookup(is_store ? X_TLB_WRITE : X_TLB_READ, 4 * count);
        e.addXUxtw(3, 2, 1);
        for (uint32_t i = 0; i < count; i++) {
            if (is_store) {
                e.ldrW(5, X_CPU, OFF_GPR + 4 * (first + i));
                if (!HOST_BIG_ENDIAN) {
                    e.rev(5, 5);
                }
                e.strW(5, 3, 4 * i);
            } else {
                e.ldrW(5, 3, 4 * i);
                if (!HOST_BIG_ENDIAN) {
                    e.rev(5, 5);
                }
                e.strW(5, X_CPU, OFF_GPR + 4 * (first + i));
            }
        }
        uint32_t* done = e.bForward();
        e.land(miss);
        e.movImm32(1, op);
        slowArguments();
        e.bl(jit->slow_fallback);
        leaveIfStopped(false);
        e.land(done);
        return true;
    }

    // lwarx: the load, then the reservation (its effective address, as the interpreter keeps it)
    void loadAndReserve(uint32_t op)
    {
        addressX(op, false);
        e.mov(X_KEEP, 1);
        load(4, (int)FIELD_D(op), -1, false, false);
        e.strW(X_KEEP, X_CPU, OFF_RESERVE_ADDRESS);
        e.movz(16, 1, 0);
        e.movz(17, OFF_RESERVE_VALID, 0);       // past ldrb's reach: through a register
        e.strbIdx(16, X_CPU, 17);
    }

    // stwcx.: the store if the reservation is for this address; the reservation goes either way, and CR0 says
    // whether the store was made (EQ) with XER[SO]. Every register is mapped before the first branch, so both
    // ways reach the end with the same cache.
    void storeConditional(uint32_t op)
    {
        const int rs = (int)FIELD_D(op);
        const uint32_t xer = readReg(SLOT_XER);
        const uint32_t cr = modifyReg(SLOT_CR);
        readReg(rs);
        addressX(op, false);
        e.movz(16, OFF_RESERVE_VALID, 0);
        e.ldrbIdx(16, X_CPU, 16);
        uint32_t* no_reservation = e.cbzForward(16);
        e.ldrW(17, X_CPU, OFF_RESERVE_ADDRESS);
        e.cmp(17, 1);
        uint32_t* other_address = e.bCondForward(COND_NE);
        store(4, rs, -1, false);
        e.movz(4, 2, 0);
        uint32_t* stored = e.bForward();
        e.land(no_reservation);
        e.land(other_address);
        e.movz(4, 0, 0);
        e.land(stored);
        e.movz(16, OFF_RESERVE_VALID, 0);
        e.strbIdx(REG_ZR, X_CPU, 16);
        e.orr(4, 4, xer, SHIFT_LSR, 31);
        e.bfi(cr, 4, 28, 4);
    }

    // dcbz: memory's 32-byte block zeroed in place; a device's (nothing is sent: the interpreter's reasoning in
    // cpu.cpp) and a miss go to the interpreter
    void zeroBlock(uint32_t op)
    {
        addressX(op, false);
        e.andImm(1, 1, 0xFFFFFFE0);
        uint32_t* miss = tlbLookup(X_TLB_WRITE, 32);
        e.addXUxtw(3, 2, 1);
        e.stp(REG_ZR, REG_ZR, 3, 0);
        e.stp(REG_ZR, REG_ZR, 3, 16);
        uint32_t* done = e.bForward();
        e.land(miss);
        slowViaInterpreter(op);
        e.land(done);
    }

    bool translateGroup31(uint32_t op)
    {
        const uint32_t xo = FIELD_XO(op);
        const int rd = (int)FIELD_D(op);
        const int ra = (int)FIELD_A(op);
        const int rb = (int)FIELD_B(op);
        switch (xo) {
            case 20:        // lwarx
                loadAndReserve(op);
                return true;
            case 150:       // stwcx.
                storeConditional(op);
                return true;
            case 1014:      // dcbz
                zeroBlock(op);
                return true;
            case 0:         // cmp
            case 32: {      // cmpl
                const uint32_t a = readReg(ra);
                const uint32_t b = readReg(rb);
                e.cmp(a, b);
                crFieldFromFlags((op >> 23) & 7, xo == 0);
                return true;
            }
            case 266:
            case 778:
            case 40:
            case 552:
            case 104:
            case 616:
            case 10:
            case 522:
            case 8:
            case 520:
            case 138:
            case 650:
            case 136:
            case 648:
            case 202:
            case 714:
            case 200:
            case 712:
            case 234:
            case 746:
            case 232:
            case 744:
                return translateAddSubtract(op, xo & 0x1FF);
            case 235:
            case 747:
            case 75:
            case 11:
            case 491:
            case 1003:
            case 459:
            case 971:
                return translateMultiplyDivide(op, xo & 0x1FF);
            case 28:
            case 60:
            case 444:
            case 412:
            case 316:
            case 476:
            case 124:
            case 284:
            case 954:
            case 922:
            case 26:
            case 24:
            case 536:
            case 824:
            case 792:
                return translateLogical(op, xo);
            case 19: {      // mfcr
                const uint32_t cr = readReg(SLOT_CR);
                e.mov(writeReg(rd), cr);
                return true;
            }
            case 144: {     // mtcrf
                uint32_t mask = 0;
                for (int i = 0; i < 8; i++) {
                    if (op & (0x00080000u >> i)) {
                        mask |= 0xF0000000u >> (i * 4);
                    }
                }
                const uint32_t s = readReg(rd);
                const uint32_t cr = mask == 0xFFFFFFFFu ? writeReg(SLOT_CR) : modifyReg(SLOT_CR);
                if (mask == 0xFFFFFFFFu) {
                    e.mov(cr, s);
                } else if (mask != 0) {
                    e.movImm32(6, mask);
                    e.andReg(5, s, 6);
                    e.bic(cr, cr, 6);
                    e.orr(cr, cr, 5);
                }
                return true;
            }
            case 339:       // mfspr
                return translateMoveFromSpr(op);
            case 467:       // mtspr
                return translateMoveToSpr(op);
            case 371: {     // mftb
                const uint32_t spr = FIELD_SPR(op);
                if (spr != SPR_TBL_READ && spr != SPR_TBU_READ) {
                    return false;
                }
                timeBase(writeReg(rd), spr == SPR_TBU_READ);
                return true;
            }
            case 512: {     // mcrxr
                const uint32_t xer = modifyReg(SLOT_XER);
                const uint32_t cr = modifyReg(SLOT_CR);
                e.ubfx(5, xer, 28, 4);
                e.bfi(cr, 5, 28 - 4 * ((op >> 23) & 7), 4);
                e.andImm(xer, xer, 0x0FFFFFFF);
                return true;
            }
            case 4:         // tw
                return trap(op, readReg(ra), readReg(rb));
            case 599:       // lfdx
            case 727:       // stfdx
                if (!floatingPoint()) {
                    return false;
                }
                addressX(op, false);
                floatDouble(op, xo == 727, rd, -1);
                return true;
            case 83:        // mfmsr, in supervisor state
                if (!supervisor) {
                    return false;
                }
                e.ldrW(writeReg(rd), X_CPU, OFF_MSR);
                return true;

            // Loads and stores, indexed
            case 23:
            case 55:
            case 87:
            case 119:
            case 279:
            case 311:
            case 343:
            case 375:
            case 534:
            case 790: {
                const bool update = xo == 55 || xo == 119 || xo == 311 || xo == 375;
                if (update && (ra == 0 || ra == rd)) {
                    return false;       // invalid forms: the interpreter's way
                }
                const uint32_t size = (xo == 23 || xo == 55 || xo == 534) ? 4 : ((xo == 87 || xo == 119) ? 1 : 2);
                addressX(op, update);
                load(size, rd, update ? ra : -1, xo == 343 || xo == 375, xo == 534 || xo == 790);
                return true;
            }
            case 151:
            case 183:
            case 215:
            case 247:
            case 407:
            case 439:
            case 662:
            case 918: {
                const bool update = xo == 183 || xo == 247 || xo == 439;
                if (update && ra == 0) {
                    return false;
                }
                const uint32_t size = (xo == 151 || xo == 183 || xo == 662) ? 4 : ((xo == 215 || xo == 247) ? 1 : 2);
                addressX(op, update);
                store(size, rd, update ? ra : -1, xo == 662 || xo == 918);
                return true;
            }

            // Cache control and ordering: nothing to do (icbi is the interpreter's: it throws code away)
            case 54:        // dcbst
            case 86:        // dcbf
            case 246:       // dcbtst
            case 278:       // dcbt
            case 758:       // dcba
            case 598:       // sync
            case 854:       // eieio
                return true;
            default:
                return false;
        }
    }

    // Loads and stores, D-form
    bool translateLoadStore(uint32_t op)
    {
        const uint32_t primary = op >> 26;
        const int rd = (int)FIELD_D(op);
        const int ra = (int)FIELD_A(op);
        const bool update = (primary & 1) != 0;
        if (primary >= 46) {
            return false;       // lmw, stmw
        }
        const bool is_store = primary == 36 || primary == 37 || primary == 38 || primary == 39 || primary == 44 ||
                              primary == 45;
        if (update && (ra == 0 || (!is_store && ra == rd))) {
            return false;
        }
        addressD(op, update);
        switch (primary) {
            case 32:
            case 33:
                load(4, rd, update ? ra : -1, false, false);
                return true;
            case 34:
            case 35:
                load(1, rd, update ? ra : -1, false, false);
                return true;
            case 40:
            case 41:
                load(2, rd, update ? ra : -1, false, false);
                return true;
            case 42:
            case 43:
                load(2, rd, update ? ra : -1, true, false);
                return true;
            case 36:
            case 37:
                store(4, rd, update ? ra : -1, false);
                return true;
            case 38:
            case 39:
                store(1, rd, update ? ra : -1, false);
                return true;
            default:
                store(2, rd, update ? ra : -1, false);
                return true;
        }
    }

    // One instruction natively; false leaves it to the interpreter
    bool translateNative(uint32_t op)
    {
        switch (op >> 26) {
            case 3:         // twi
                return trap(op, readReg((int)FIELD_A(op)), 0, FIELD_SIMM(op), true);
            case 46:        // lmw
            case 47:        // stmw
                return multiple(op, (op >> 26) == 47);
            case 50:        // lfd
            case 51:        // lfdu
            case 54:        // stfd
            case 55: {      // stfdu
                const bool update = ((op >> 26) & 1) != 0;
                const int ra = (int)FIELD_A(op);
                if (!floatingPoint() || (update && ra == 0)) {
                    return false;
                }
                addressD(op, update);
                floatDouble(op, (op >> 26) >= 54, (int)FIELD_D(op), update ? ra : -1);
                return true;
            }
            case 7:
            case 8:
            case 10:
            case 11:
            case 12:
            case 13:
            case 14:
            case 15:
                return translateArithmeticImmediate(op);
            case 19:
                return translateGroup19(op);
            case 20:
            case 21:
            case 23:
                return translateRotate(op);
            case 24:
            case 25:
            case 26:
            case 27:
            case 28:
            case 29:
                return translateLogicalImmediate(op);
            case 31:
                return translateGroup31(op);
            case 32:
            case 33:
            case 34:
            case 35:
            case 36:
            case 37:
            case 38:
            case 39:
            case 40:
            case 41:
            case 42:
            case 43:
            case 44:
            case 45:
                return translateLoadStore(op);
            default:
                return false;
        }
    }

    // b with neither link nor absolute address: the one branch a block follows
    static bool isFollowed(uint32_t op) { return (op >> 26) == 18 && (op & 3) == 0; }

    // A bc with a condition, neither link nor absolute address: inside a block, a side exit
    static bool isSideExit(uint32_t op) { return (op >> 26) == 16 && (op & 3) == 0 && (FIELD_D(op) & 0x14) != 0x14; }

    static bool isBranch(uint32_t op)
    {
        const uint32_t primary = op >> 26;
        return primary == 16 || primary == 18 || (primary == 19 && (FIELD_XO(op) == 16 || FIELD_XO(op) == 528));
    }
};

}  // namespace

void jitEmitTrampolines(JitState* jit)
{
    Emitter e = {jit->code_ptr, jit->code_ptr, jit->code_end, false};
    // enter(cpu, code): saves the callee-saved registers, sets up the fixed ones and jumps into the block
    jit->enter = (JitEnter)(void*)e.here();
    e.stpPre(29, 30, REG_SP, -96);
    e.addImmX(29, REG_SP, 0);
    e.stp(X_CPU, X_BASE, REG_SP, 16);
    e.stp(X_TLB_READ, X_TLB_WRITE, REG_SP, 32);
    e.stp(23, 24, REG_SP, 48);
    e.stp(25, 26, REG_SP, 64);
    e.stp(27, 28, REG_SP, 80);
    e.movX(X_CPU, 0);
    e.ldrX(X_BASE, X_CPU, OFF_INSN_COUNT);
    e.ldrX(X_TLB_READ, X_CPU, OFF_TLB_READ);
    e.ldrX(X_TLB_WRITE, X_CPU, OFF_TLB_WRITE);
    e.br(1);
    // leave: returns {null, null}; leave_link: returns x0 and x1 as they are
    jit->leave = e.here();
    e.movX(0, REG_ZR);
    e.movX(1, REG_ZR);
    jit->leave_link = e.here();
    e.ldp(X_CPU, X_BASE, REG_SP, 16);
    e.ldp(X_TLB_READ, X_TLB_WRITE, REG_SP, 32);
    e.ldp(23, 24, REG_SP, 48);
    e.ldp(25, 26, REG_SP, 64);
    e.ldp(27, 28, REG_SP, 80);
    e.ldpPost(29, 30, REG_SP, 96);
    e.ret();
    // lookup: the PC in w16 (stored in cpu->pc, the count in x20 and cpu->insn_count) to its block through
    // the execute TLB and the jump cache, as the dispatcher would find it; leaves when either misses
    jit->lookup = e.here();
    emitLookup(e, jit);

    // The shared slow paths: x17 the instruction's index in its block; jitSlowEnter stores its PC and count,
    // the cached guest registers in x9-x15 are kept across the call, and the flags say whether the count after
    // the instruction has reached stop_at (HS). Blocks reach them with bl. The address (w1) and the value (w3)
    // are kept across jitSlowEnter on the stack.
    const auto slowPath = [&](const void* function, uint32_t size, bool interpreter) {
        uint32_t* entry = e.here();
        e.stpPre(29, 30, REG_SP, -96);
        e.stp(9, 10, REG_SP, 16);
        e.stp(11, 12, REG_SP, 32);
        e.stp(13, 14, REG_SP, 48);
        e.stp(15, 17, REG_SP, 64);
        e.stp(1, 3, REG_SP, 80);
        e.movX(0, X_CPU);
        e.movX(1, 30);
        e.mov(2, 17);
        e.movX(3, X_BASE);
        e.movImm64(16, (uint64_t)(uintptr_t)jitSlowEnter);
        e.blr(16);
        e.ldp(1, 3, REG_SP, 80);
        e.movX(0, X_CPU);
        if (size != 0) {
            e.movz(2, size, 0);
        }
        e.movImm64(16, (uint64_t)(uintptr_t)function);
        e.blr(16);
        e.ldp(9, 10, REG_SP, 16);
        e.ldp(11, 12, REG_SP, 32);
        e.ldp(13, 14, REG_SP, 48);
        e.ldp(15, 17, REG_SP, 64);
        e.ldpPost(29, 30, REG_SP, 96);
        if (interpreter) {
            e.ldrX(17, X_CPU, OFF_INSN_COUNT);      // the interpreter has counted the instruction
        } else {
            e.andImm(17, 17, 63);           // the place in the block, from the packed argument
            e.addX(17, X_BASE, 17);
            e.addImmX(17, 17, 1);
        }
        e.ldrX(16, X_CPU, OFF_STOP_AT);
        e.cmpX(17, 16);
        e.ret();
        return entry;
    };
    const uint32_t sizes[3] = {1, 2, 4};
    for (int i = 0; i < 3; i++) {
        jit->slow_read[i] = slowPath((const void*)mmuReadSlow, sizes[i], false);
        jit->slow_write[i] = slowPath((const void*)mmuWriteSlow, sizes[i], false);
    }
    jit->slow_fallback = slowPath((const void*)jitFallback, 0, true);
    // exit_next: after a slow read or write, cpu->pc and the count still name the instruction
    jit->exit_next = e.here();
    e.ldrX(17, X_CPU, OFF_INSN_COUNT);
    e.addImmX(17, 17, 1);
    e.ldrW(16, X_CPU, OFF_PC);
    e.addImm(16, 16, 4);
    // exit_at: the count in x17, the PC in w16
    jit->exit_at = e.here();
    e.strX(17, X_CPU, OFF_INSN_COUNT);
    e.strW(16, X_CPU, OFF_PC);
    e.b(jit->leave);
    // exit_link: an exit not linked yet, the count in x20, the PC in w16, x0 and x1 the site and the block
    jit->exit_link = e.here();
    e.strX(X_BASE, X_CPU, OFF_INSN_COUNT);
    e.strW(16, X_CPU, OFF_PC);
    e.b(jit->leave_link);
    jit->code_ptr = e.ptr;
}

JitBlock* jitTranslate(JitState* jit, Cpu* cpu, uint32_t pc, uint32_t physical, const uint8_t* host_code)
{
    if (jit->block_count == jit->block_capacity) {
        return nullptr;
    }
    // The block's extent: up to a branch or another instruction that ends it, the end of the page, or the
    // longest block allowed. A plain b to an instruction of the same page not in the block yet is followed: the
    // block goes on at its target (docs/ppc/08-speed.md section 15).
    const uint8_t* page = host_code - (physical & 0xFFF);
    uint16_t words[JIT_MAX_BLOCK];
    uint8_t seen[128] = {};
    uint32_t at = (physical & 0xFFF) >> 2;
    uint32_t length = 0;
    while (length < jit->options.max_block) {
        words[length++] = (uint16_t)at;
        seen[at >> 3] |= (uint8_t)(1u << (at & 7));
        uint32_t raw;
        memcpy(&raw, page + at * 4, 4);
        const uint32_t op = BE32(raw);
        const uint32_t target = at + (uint32_t)(((int32_t)(op << 6)) >> 8);
        if (Translator::isFollowed(op) && target < 1024 && !(seen[target >> 3] & (1u << (target & 7))) &&
            length < jit->options.max_block) {
            at = target;
            continue;
        }
        if (Translator::isSideExit(op) && at != 1023 && length < jit->options.max_block) {
            at++;       // the taken way is an exit; the block goes on with the next instruction
            continue;
        }
        if (endsBlock(op) || at == 1023) {
            break;
        }
        at++;
    }
    uint32_t span_start = 1024;
    uint32_t span_end = 0;
    for (uint32_t i = 0; i < length; i++) {
        span_start = words[i] < span_start ? words[i] : span_start;
        span_end = words[i] + 1u > span_end ? words[i] + 1u : span_end;
    }

    JitBlock* block = &jit->blocks[jit->block_count++];
    memset(block, 0, sizeof(*block));
    block->pc = pc;
    block->physical = physical;
    block->mode_mask = JIT_MODE_BITS;
    block->length = length;
    block->span_start = (uint16_t)(span_start * 4);
    block->span_end = (uint16_t)(span_end * 4);
    block->valid = true;

    Translator t;
    t.jit = jit;
    t.cpu = cpu;
    t.e = {jit->code_ptr, jit->code_ptr, jit->code_end, false};
    t.block = block;
    t.length = length;
    t.supervisor = (cpu->msr & MSR_PR) == 0;
    t.native = !jit->options.interpret_only;
    t.initCache();
    block->code = t.e.here();

    // The entry: leave at once if the block would run past stop_at
    t.e.ldrX(16, X_CPU, OFF_STOP_AT);
    t.e.addImmX(17, X_BASE, length);
    t.e.cmpX(17, 16);
    uint32_t* too_far = t.e.bCondForward(COND_HI);

    bool ended = false;
    const uint32_t page_pc = pc & 0xFFFFF000;
    for (uint32_t i = 0; i < length; i++) {
        uint32_t raw;
        memcpy(&raw, page + words[i] * 4, 4);
        const uint32_t op = BE32(raw);
        t.pc = page_pc | (words[i] * 4u);
        t.index = i;
        t.pinned = 0;
        if (i + 1 < length && Translator::isFollowed(op)) {
            continue;       // a followed b: its target's code comes next, nothing to do but count it
        }
        if (i + 1 < length && Translator::isSideExit(op)) {
            t.branch(op, true);
        } else if (Translator::isBranch(op)) {
            t.branch(op);
            ended = true;
        } else if (!t.native || !t.translateNative(op)) {
            t.fallback(op);
            ended = endsBlock(op);
        }
        // Write-through: memory holds every guest register between instructions, so a slow path or an exit
        // has nothing to store and its code stays short (docs/ppc/08-speed.md section 7)
        if (!ended) {
            t.writebackAll();
            t.dirty = 0;
        }
    }
    if (!ended) {
        t.pinned = 0;
        t.exitTo(page_pc + (words[length - 1] + 1u) * 4u, length);     // may be the next page
    }
    t.finishColdPaths();
    t.e.land(too_far);
    t.e.movX(17, X_BASE);
    t.e.movImm32(16, pc);
    t.e.b(jit->exit_at);
    t.finishLiterals();

    if (t.e.overflow) {
        jit->block_count--;
        return nullptr;
    }
    block->mode = cpu->msr & block->mode_mask;
    jit->code_ptr = t.e.ptr;
    return block;
}

}  // namespace Emu68::PPC
