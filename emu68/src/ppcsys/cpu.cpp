/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The full-system PowerPC core: the run loop, exceptions, the integer, branch, load/store and system
// instructions. Floating point is in cpu_fpu.cpp and address translation in mmu.cpp.
// docs/ppc/01-architecture.md has the design and what is not implemented.

#include "emu68/ppc/cpu.hpp"

#include <stdint.h>
#include <string.h>

#include "emu68/ppc/memory.hpp"

namespace Emu68::PPC {

namespace {

// MSR bits an exception saves in SRR1 and rfi restores
constexpr uint32_t MSR_SAVED_MASK = 0x87C0FFFF;
constexpr uint32_t MSR_RFI_MASK = 0x87C0FF73;

static inline uint32_t FIELD_D(uint32_t op) { return (op >> 21) & 31; }
static inline uint32_t FIELD_A(uint32_t op) { return (op >> 16) & 31; }
static inline uint32_t FIELD_B(uint32_t op) { return (op >> 11) & 31; }
static inline uint32_t FIELD_SH(uint32_t op) { return (op >> 11) & 31; }
static inline uint32_t FIELD_MB(uint32_t op) { return (op >> 6) & 31; }
static inline uint32_t FIELD_ME(uint32_t op) { return (op >> 1) & 31; }
static inline uint32_t FIELD_UIMM(uint32_t op) { return op & 0xFFFF; }
static inline uint32_t FIELD_SIMM(uint32_t op) { return (uint32_t)(int32_t)(int16_t)op; }
static inline uint32_t FIELD_SPR(uint32_t op) { return ((op >> 16) & 0x1F) | ((op >> 6) & 0x3E0); }
static inline bool FIELD_RC(uint32_t op) { return (op & 1) != 0; }
static inline bool FIELD_OE(uint32_t op) { return (op & 0x400) != 0; }

static inline uint32_t ROTL32(uint32_t value, uint32_t count)
{
    return count ? (value << count) | (value >> (32 - count)) : value;
}

// The mask of rlwinm and its relatives: ones from bit `begin` to bit `end` in PowerPC bit numbering
static inline uint32_t ROTATE_MASK(uint32_t begin, uint32_t end)
{
    const uint32_t from_begin = 0xFFFFFFFFu >> begin;
    const uint32_t to_end = 0xFFFFFFFFu << (31 - end);
    return begin <= end ? (from_begin & to_end) : (from_begin | to_end);
}

static inline void setCrField(Cpu* cpu, uint32_t field, uint32_t value)
{
    const uint32_t shift = (7 - field) * 4;
    cpu->cr = (cpu->cr & ~(0xFu << shift)) | (value << shift);
}

static inline void setCr0(Cpu* cpu, uint32_t result)
{
    uint32_t value = (int32_t)result < 0 ? 8 : (result != 0 ? 4 : 2);
    value |= cpu->xer >> 31;
    cpu->cr = (cpu->cr & 0x0FFFFFFF) | (value << 28);
}

static inline void compareSigned(Cpu* cpu, uint32_t field, int32_t a, int32_t b)
{
    setCrField(cpu, field, (a < b ? 8 : (a > b ? 4 : 2)) | (cpu->xer >> 31));
}

static inline void compareUnsigned(Cpu* cpu, uint32_t field, uint32_t a, uint32_t b)
{
    setCrField(cpu, field, (a < b ? 8 : (a > b ? 4 : 2)) | (cpu->xer >> 31));
}

static inline void setOverflow(Cpu* cpu, bool overflow)
{
    if (overflow) {
        cpu->xer |= XER_OV | XER_SO;
    } else {
        cpu->xer &= ~XER_OV;
    }
}

static inline uint32_t carryIn(const Cpu* cpu)
{
    return (cpu->xer & XER_CA) ? 1 : 0;
}

// rD = a + b + carry, with the carry, overflow and record forms the opcode asks for
static inline void addInto(Cpu* cpu, uint32_t op, uint32_t a, uint32_t b, uint32_t carry, bool set_carry)
{
    const uint64_t wide = (uint64_t)a + b + carry;
    const uint32_t result = (uint32_t)wide;
    if (set_carry) {
        cpu->xer = (cpu->xer & ~XER_CA) | ((wide >> 32) ? XER_CA : 0);
    }
    if (FIELD_OE(op)) {
        setOverflow(cpu, ((~(a ^ b) & (a ^ result)) >> 31) != 0);
    }
    cpu->gpr[FIELD_D(op)] = result;
    if (FIELD_RC(op)) {
        setCr0(cpu, result);
    }
}

static inline void logicalResult(Cpu* cpu, uint32_t op, uint32_t result)
{
    cpu->gpr[FIELD_A(op)] = result;
    if (FIELD_RC(op)) {
        setCr0(cpu, result);
    }
}

static inline void requireSupervisor(Cpu* cpu)
{
    if (cpu->msr & MSR_PR) {
        cpuProgramException(cpu, PROG_PRIVILEGED);
    }
}

static inline uint32_t addressD(const Cpu* cpu, uint32_t op)
{
    const uint32_t ra = FIELD_A(op);
    return (ra ? cpu->gpr[ra] : 0) + FIELD_SIMM(op);
}

static inline uint32_t addressX(const Cpu* cpu, uint32_t op)
{
    const uint32_t ra = FIELD_A(op);
    return (ra ? cpu->gpr[ra] : 0) + cpu->gpr[FIELD_B(op)];
}

static inline uint32_t addressDU(const Cpu* cpu, uint32_t op)
{
    return cpu->gpr[FIELD_A(op)] + FIELD_SIMM(op);
}

static inline uint32_t addressXU(const Cpu* cpu, uint32_t op)
{
    return cpu->gpr[FIELD_A(op)] + cpu->gpr[FIELD_B(op)];
}

void enterException(Cpu* cpu, uint32_t vector, uint32_t srr0, uint32_t srr1_bits)
{
    if (cpu->trace_exception) {
        cpu->trace_exception(cpu, vector, srr0, srr1_bits);
    }
    if (vector == VEC_MACHINE_CHECK && !(cpu->msr & MSR_ME)) {
        cpuStop(cpu, "machine check with MSR[ME] clear (checkstop)");
        return;
    }
    cpu->spr[SPR_SRR0] = srr0;
    cpu->spr[SPR_SRR1] = (cpu->msr & MSR_SAVED_MASK) | srr1_bits;
    uint32_t msr = cpu->msr & (MSR_ILE | MSR_ME | MSR_IP);
    if (msr & MSR_ILE) {
        msr |= MSR_LE;
    }
    cpuSetMsr(cpu, msr);
    cpu->pc = ((msr & MSR_IP) ? 0xFFF00000 : 0) | vector;
}

bool conditionHolds(Cpu* cpu, uint32_t op)
{
    const uint32_t bo = FIELD_D(op);
    const uint32_t bi = FIELD_A(op);
    if (!(bo & 4)) {
        cpu->ctr--;
        if ((cpu->ctr != 0) == ((bo & 2) != 0)) {
            return false;
        }
    }
    if (!(bo & 16)) {
        if (((cpu->cr >> (31 - bi)) & 1) != ((bo >> 3) & 1)) {
            return false;
        }
    }
    return true;
}

void trapIf(Cpu* cpu, uint32_t to, uint32_t a, uint32_t b)
{
    const bool trap = ((to & 16) && (int32_t)a < (int32_t)b) || ((to & 8) && (int32_t)a > (int32_t)b) ||
                      ((to & 4) && a == b) || ((to & 2) && a < b) || ((to & 1) && a > b);
    if (trap) {
        cpuProgramException(cpu, PROG_TRAP);
    }
}

void conditionRegisterOp(Cpu* cpu, uint32_t op, uint32_t kind)
{
    const uint32_t a = (cpu->cr >> (31 - FIELD_A(op))) & 1;
    const uint32_t b = (cpu->cr >> (31 - FIELD_B(op))) & 1;
    uint32_t result = 0;
    switch (kind) {
        case 33:
            result = ~(a | b);
            break;
        case 129:
            result = a & ~b;
            break;
        case 193:
            result = a ^ b;
            break;
        case 225:
            result = ~(a & b);
            break;
        case 257:
            result = a & b;
            break;
        case 289:
            result = ~(a ^ b);
            break;
        case 417:
            result = a | ~b;
            break;
        default:
            result = a | b;
            break;
    }
    const uint32_t bit = 0x80000000u >> FIELD_D(op);
    cpu->cr = (cpu->cr & ~bit) | ((result & 1) ? bit : 0);
}

void loadString(Cpu* cpu, uint32_t address, uint32_t reg, uint32_t count)
{
    uint32_t shift = 24;
    uint32_t value = 0;
    while (count > 0) {
        value |= read8(cpu, address) << shift;
        address++;
        count--;
        if (shift == 0 || count == 0) {
            cpu->gpr[reg] = value;
            reg = (reg + 1) & 31;
            value = 0;
            shift = 24;
        } else {
            shift -= 8;
        }
    }
}

void storeString(Cpu* cpu, uint32_t address, uint32_t reg, uint32_t count)
{
    uint32_t shift = 24;
    while (count > 0) {
        write8(cpu, address, cpu->gpr[reg] >> shift);
        address++;
        count--;
        if (shift == 0) {
            reg = (reg + 1) & 31;
            shift = 24;
        } else {
            shift -= 8;
        }
    }
}

bool isFloatingPointX(uint32_t xo)
{
    switch (xo) {
        case 535:
        case 567:
        case 599:
        case 631:
        case 663:
        case 695:
        case 727:
        case 759:
        case 983:
            return true;
        default:
            return false;
    }
}

void executeGroup19(Cpu* cpu, uint32_t op)
{
    const uint32_t xo = (op >> 1) & 0x3FF;
    switch (xo) {
        case 0: {       // mcrf
            const uint32_t value = (cpu->cr >> ((7 - ((op >> 18) & 7)) * 4)) & 15;
            setCrField(cpu, (op >> 23) & 7, value);
            break;
        }
        case 16: {      // bclr
            const uint32_t target = cpu->lr & ~3u;
            if (conditionHolds(cpu, op)) {
                cpu->next_pc = target;
            }
            if (op & 1) {
                cpu->lr = cpu->pc + 4;
            }
            break;
        }
        case 528: {     // bcctr
            const uint32_t bo = FIELD_D(op);
            const uint32_t bi = FIELD_A(op);
            if ((bo & 16) || ((cpu->cr >> (31 - bi)) & 1) == ((bo >> 3) & 1)) {
                cpu->next_pc = cpu->ctr & ~3u;
            }
            if (op & 1) {
                cpu->lr = cpu->pc + 4;
            }
            break;
        }
        case 50:        // rfi
            requireSupervisor(cpu);
            cpu->next_pc = cpu->spr[SPR_SRR0] & ~3u;
            cpuSetMsr(cpu, ((cpu->spr[SPR_SRR1] & MSR_RFI_MASK) | (cpu->msr & ~MSR_RFI_MASK)) & ~MSR_POW);
            break;
        case 150:       // isync
            break;
        case 33:
        case 129:
        case 193:
        case 225:
        case 257:
        case 289:
        case 417:
        case 449:
            conditionRegisterOp(cpu, op, xo);
            break;
        default:
            cpuProgramException(cpu, PROG_ILLEGAL);
    }
}

void executeGroup31(Cpu* cpu, uint32_t op)
{
    const uint32_t xo = (op >> 1) & 0x3FF;
    const uint32_t rd = FIELD_D(op);
    const uint32_t ra = FIELD_A(op);
    const uint32_t rb = FIELD_B(op);
    uint32_t* const gpr = cpu->gpr;

    switch (xo) {
        // Compare and trap
        case 0:
            compareSigned(cpu, (op >> 23) & 7, (int32_t)gpr[ra], (int32_t)gpr[rb]);
            break;
        case 32:
            compareUnsigned(cpu, (op >> 23) & 7, gpr[ra], gpr[rb]);
            break;
        case 4:
            trapIf(cpu, rd, gpr[ra], gpr[rb]);
            break;

        // Add and subtract; the second number of each pair is the overflow-enabled form
        case 266:
        case 778:
            addInto(cpu, op, gpr[ra], gpr[rb], 0, false);
            break;
        case 10:
        case 522:
            addInto(cpu, op, gpr[ra], gpr[rb], 0, true);
            break;
        case 138:
        case 650:
            addInto(cpu, op, gpr[ra], gpr[rb], carryIn(cpu), true);
            break;
        case 234:
        case 746:
            addInto(cpu, op, gpr[ra], 0xFFFFFFFF, carryIn(cpu), true);
            break;
        case 202:
        case 714:
            addInto(cpu, op, gpr[ra], 0, carryIn(cpu), true);
            break;
        case 40:
        case 552:
            addInto(cpu, op, ~gpr[ra], gpr[rb], 1, false);
            break;
        case 8:
        case 520:
            addInto(cpu, op, ~gpr[ra], gpr[rb], 1, true);
            break;
        case 136:
        case 648:
            addInto(cpu, op, ~gpr[ra], gpr[rb], carryIn(cpu), true);
            break;
        case 232:
        case 744:
            addInto(cpu, op, ~gpr[ra], 0xFFFFFFFF, carryIn(cpu), true);
            break;
        case 200:
        case 712:
            addInto(cpu, op, ~gpr[ra], 0, carryIn(cpu), true);
            break;
        case 104:
        case 616:
            addInto(cpu, op, ~gpr[ra], 0, 1, false);
            break;

        // Multiply and divide
        case 235:
        case 747: {
            const int64_t product = (int64_t)(int32_t)gpr[ra] * (int32_t)gpr[rb];
            if (FIELD_OE(op)) {
                setOverflow(cpu, product != (int64_t)(int32_t)product);
            }
            gpr[rd] = (uint32_t)product;
            if (FIELD_RC(op)) {
                setCr0(cpu, gpr[rd]);
            }
            break;
        }
        case 75:
            gpr[rd] = (uint32_t)(((int64_t)(int32_t)gpr[ra] * (int32_t)gpr[rb]) >> 32);
            if (FIELD_RC(op)) {
                setCr0(cpu, gpr[rd]);
            }
            break;
        case 11:
            gpr[rd] = (uint32_t)(((uint64_t)gpr[ra] * gpr[rb]) >> 32);
            if (FIELD_RC(op)) {
                setCr0(cpu, gpr[rd]);
            }
            break;
        case 491:
        case 1003: {
            const int32_t dividend = (int32_t)gpr[ra];
            const int32_t divisor = (int32_t)gpr[rb];
            const bool invalid = divisor == 0 || (dividend == INT32_MIN && divisor == -1);
            if (invalid) {
                // The architecture leaves the quotient undefined; this is what the 750 gives
                gpr[rd] = dividend < 0 ? 0xFFFFFFFF : 0;
            } else {
                gpr[rd] = (uint32_t)(dividend / divisor);
            }
            if (FIELD_OE(op)) {
                setOverflow(cpu, invalid);
            }
            if (FIELD_RC(op)) {
                setCr0(cpu, gpr[rd]);
            }
            break;
        }
        case 459:
        case 971: {
            const bool invalid = gpr[rb] == 0;
            gpr[rd] = invalid ? 0 : gpr[ra] / gpr[rb];
            if (FIELD_OE(op)) {
                setOverflow(cpu, invalid);
            }
            if (FIELD_RC(op)) {
                setCr0(cpu, gpr[rd]);
            }
            break;
        }

        // Logical
        case 28:
            logicalResult(cpu, op, gpr[rd] & gpr[rb]);
            break;
        case 60:
            logicalResult(cpu, op, gpr[rd] & ~gpr[rb]);
            break;
        case 444:
            logicalResult(cpu, op, gpr[rd] | gpr[rb]);
            break;
        case 412:
            logicalResult(cpu, op, gpr[rd] | ~gpr[rb]);
            break;
        case 316:
            logicalResult(cpu, op, gpr[rd] ^ gpr[rb]);
            break;
        case 476:
            logicalResult(cpu, op, ~(gpr[rd] & gpr[rb]));
            break;
        case 124:
            logicalResult(cpu, op, ~(gpr[rd] | gpr[rb]));
            break;
        case 284:
            logicalResult(cpu, op, ~(gpr[rd] ^ gpr[rb]));
            break;
        case 954:
            logicalResult(cpu, op, (uint32_t)(int32_t)(int8_t)gpr[rd]);
            break;
        case 922:
            logicalResult(cpu, op, (uint32_t)(int32_t)(int16_t)gpr[rd]);
            break;
        case 26:
            logicalResult(cpu, op, gpr[rd] ? (uint32_t)__builtin_clz(gpr[rd]) : 32);
            break;

        // Shifts
        case 24: {
            const uint32_t count = gpr[rb] & 63;
            logicalResult(cpu, op, count > 31 ? 0 : gpr[rd] << count);
            break;
        }
        case 536: {
            const uint32_t count = gpr[rb] & 63;
            logicalResult(cpu, op, count > 31 ? 0 : gpr[rd] >> count);
            break;
        }
        case 792:
        case 824: {
            const uint32_t count = xo == 824 ? rb : (gpr[rb] & 63);
            const int32_t value = (int32_t)gpr[rd];
            uint32_t result;
            bool carry;
            if (count > 31) {
                result = value < 0 ? 0xFFFFFFFF : 0;
                carry = value < 0;
            } else {
                result = (uint32_t)(value >> count);
                carry = value < 0 && (gpr[rd] & ((1u << count) - 1)) != 0;
            }
            cpu->xer = (cpu->xer & ~XER_CA) | (carry ? XER_CA : 0);
            logicalResult(cpu, op, result);
            break;
        }

        // Condition register and XER
        case 19:
            gpr[rd] = cpu->cr;
            break;
        case 144: {
            uint32_t mask = 0;
            for (int i = 0; i < 8; i++) {
                if (op & (0x00080000u >> i)) {
                    mask |= 0xF0000000u >> (i * 4);
                }
            }
            cpu->cr = (cpu->cr & ~mask) | (gpr[rd] & mask);
            break;
        }
        case 512:
            setCrField(cpu, (op >> 23) & 7, cpu->xer >> 28);
            cpu->xer &= 0x0FFFFFFF;
            break;

        // Loads
        case 23:
            gpr[rd] = read32(cpu, addressX(cpu, op));
            break;
        case 55: {
            const uint32_t address = addressXU(cpu, op);
            gpr[rd] = read32(cpu, address);
            gpr[ra] = address;
            break;
        }
        case 87:
            gpr[rd] = read8(cpu, addressX(cpu, op));
            break;
        case 119: {
            const uint32_t address = addressXU(cpu, op);
            gpr[rd] = read8(cpu, address);
            gpr[ra] = address;
            break;
        }
        case 279:
            gpr[rd] = read16(cpu, addressX(cpu, op));
            break;
        case 311: {
            const uint32_t address = addressXU(cpu, op);
            gpr[rd] = read16(cpu, address);
            gpr[ra] = address;
            break;
        }
        case 343:
            gpr[rd] = (uint32_t)(int32_t)(int16_t)read16(cpu, addressX(cpu, op));
            break;
        case 375: {
            const uint32_t address = addressXU(cpu, op);
            gpr[rd] = (uint32_t)(int32_t)(int16_t)read16(cpu, address);
            gpr[ra] = address;
            break;
        }
        case 534:
            gpr[rd] = __builtin_bswap32(read32(cpu, addressX(cpu, op)));
            break;
        case 790:
            gpr[rd] = __builtin_bswap16((uint16_t)read16(cpu, addressX(cpu, op)));
            break;
        case 20: {      // lwarx
            const uint32_t address = addressX(cpu, op);
            gpr[rd] = read32(cpu, address);
            cpu->reserve_address = address;
            cpu->reserve_valid = true;
            break;
        }
        case 597:       // lswi
            loadString(cpu, ra ? gpr[ra] : 0, rd, rb ? rb : 32);
            break;
        case 533:       // lswx
            loadString(cpu, addressX(cpu, op), rd, cpu->xer & 0x7F);
            break;

        // Stores
        case 151:
            write32(cpu, addressX(cpu, op), gpr[rd]);
            break;
        case 183: {
            const uint32_t address = addressXU(cpu, op);
            write32(cpu, address, gpr[rd]);
            gpr[ra] = address;
            break;
        }
        case 215:
            write8(cpu, addressX(cpu, op), gpr[rd]);
            break;
        case 247: {
            const uint32_t address = addressXU(cpu, op);
            write8(cpu, address, gpr[rd]);
            gpr[ra] = address;
            break;
        }
        case 407:
            write16(cpu, addressX(cpu, op), gpr[rd]);
            break;
        case 439: {
            const uint32_t address = addressXU(cpu, op);
            write16(cpu, address, gpr[rd]);
            gpr[ra] = address;
            break;
        }
        case 662:
            write32(cpu, addressX(cpu, op), __builtin_bswap32(gpr[rd]));
            break;
        case 918:
            write16(cpu, addressX(cpu, op), __builtin_bswap16((uint16_t)gpr[rd]));
            break;
        case 150: {     // stwcx.
            const uint32_t address = addressX(cpu, op);
            uint32_t result = cpu->xer >> 31;
            if (cpu->reserve_valid && cpu->reserve_address == address) {
                write32(cpu, address, gpr[rd]);
                result |= 2;
            }
            cpu->reserve_valid = false;
            setCrField(cpu, 0, result);
            break;
        }
        case 725:       // stswi
            storeString(cpu, ra ? gpr[ra] : 0, rd, rb ? rb : 32);
            break;
        case 661:       // stswx
            storeString(cpu, addressX(cpu, op), rd, cpu->xer & 0x7F);
            break;

        case 982: {     // icbi: the translator's code for the block goes (docs/ppc/08-speed.md section 10)
            uint32_t physical = 0;
            const uint32_t address = addressX(cpu, op) & ~31u;
            if (cpu->jit_page_written != nullptr && !cpu->jit_watch_stores &&
                (mmuProbe(cpu, address, ACCESS_READ, &physical) || mmuProbe(cpu, address, ACCESS_EXECUTE, &physical))) {
                cpu->jit_page_written(cpu, physical, 32);
            }
            break;
        }
        // Cache control: there is no cache to manage
        case 54:        // dcbst
        case 86:        // dcbf
        case 246:       // dcbtst
        case 278:       // dcbt
        case 758:       // dcba
        case 598:       // sync
        case 854:       // eieio
            break;
        case 470:       // dcbi
            requireSupervisor(cpu);
            break;
        case 1014: {    // dcbz: a cache block is 32 bytes on every CPU this core presents
            const uint32_t address = addressX(cpu, op) & ~31u;
            mmuWriteSlow(cpu, address, 0, 0);
            // A 750 only establishes the block in its data cache: nothing reaches the bus until the block is
            // written back, by which time the program has filled it. For memory the zeros are what a later read
            // sees; for a device they are not sent (ATI's driver does dcbz, eight stores, dcbst on HOST_DATA0:
            // docs/ppc/04-display.md section 8)
            uint32_t physical = 0;
            if (mmuProbe(cpu, address, ACCESS_WRITE, &physical) && mmuHostPointer(cpu, physical, true) == nullptr) {
                break;
            }
            for (uint32_t i = 0; i < 32; i += 4) {
                write32(cpu, address + i, 0);
            }
            break;
        }

        // Special purpose, machine state and segment registers
        case 339: {     // mfspr
            const uint32_t number = FIELD_SPR(op);
            if (number & 0x10) {
                requireSupervisor(cpu);
            }
            gpr[rd] = cpuReadSpr(cpu, number);
            break;
        }
        case 467: {     // mtspr
            const uint32_t number = FIELD_SPR(op);
            if (number & 0x10) {
                requireSupervisor(cpu);
            }
            cpuWriteSpr(cpu, number, gpr[rd]);
            break;
        }
        case 371: {     // mftb
            const uint32_t number = FIELD_SPR(op);
            if (number == SPR_TBL_READ) {
                gpr[rd] = (uint32_t)cpuTimeBase(cpu);
            } else if (number == SPR_TBU_READ) {
                gpr[rd] = (uint32_t)(cpuTimeBase(cpu) >> 32);
            } else {
                cpuProgramException(cpu, PROG_ILLEGAL);
            }
            break;
        }
        case 83:        // mfmsr
            requireSupervisor(cpu);
            gpr[rd] = cpu->msr;
            break;
        case 146:       // mtmsr
            requireSupervisor(cpu);
            cpuSetMsr(cpu, gpr[rd]);
            break;
        case 210:       // mtsr
            requireSupervisor(cpu);
            if (cpu->sr[ra & 15] != gpr[rd]) {
                const uint32_t old_value = cpu->sr[ra & 15];
                cpu->sr[ra & 15] = gpr[rd];
                mmuSwitchSegment(cpu, ra & 15, old_value);
            }
            break;
        case 242:       // mtsrin
            requireSupervisor(cpu);
            if (cpu->sr[gpr[rb] >> 28] != gpr[rd]) {
                const uint32_t old_value = cpu->sr[gpr[rb] >> 28];
                cpu->sr[gpr[rb] >> 28] = gpr[rd];
                mmuSwitchSegment(cpu, gpr[rb] >> 28, old_value);
            }
            break;
        case 595:       // mfsr
            requireSupervisor(cpu);
            gpr[rd] = cpu->sr[ra & 15];
            break;
        case 659:       // mfsrin
            requireSupervisor(cpu);
            gpr[rd] = cpu->sr[gpr[rb] >> 28];
            break;
        case 306:       // tlbie
            requireSupervisor(cpu);
            mmuFlushPage(cpu, gpr[rb]);
            break;
        case 370:       // tlbia
            requireSupervisor(cpu);
            mmuFlush(cpu);
            break;
        case 566:       // tlbsync
            requireSupervisor(cpu);
            break;

        default:
            if (isFloatingPointX(xo) && fpuExecute(cpu, op)) {
                break;
            }
            cpuProgramException(cpu, PROG_ILLEGAL);
    }
}

void execute(Cpu* cpu, uint32_t op)
{
    const uint32_t rd = FIELD_D(op);
    const uint32_t ra = FIELD_A(op);
    uint32_t* const gpr = cpu->gpr;

    switch (op >> 26) {
        case 3:         // twi
            trapIf(cpu, rd, gpr[ra], FIELD_SIMM(op));
            break;
        case 7:         // mulli
            gpr[rd] = (uint32_t)((int32_t)gpr[ra] * (int32_t)FIELD_SIMM(op));
            break;
        case 8: {       // subfic
            const uint64_t wide = (uint64_t)(~gpr[ra]) + FIELD_SIMM(op) + 1;
            cpu->xer = (cpu->xer & ~XER_CA) | ((wide >> 32) ? XER_CA : 0);
            gpr[rd] = (uint32_t)wide;
            break;
        }
        case 10:        // cmpli
            compareUnsigned(cpu, (op >> 23) & 7, gpr[ra], FIELD_UIMM(op));
            break;
        case 11:        // cmpi
            compareSigned(cpu, (op >> 23) & 7, (int32_t)gpr[ra], (int32_t)FIELD_SIMM(op));
            break;
        case 12:        // addic
        case 13: {      // addic.
            const uint64_t wide = (uint64_t)gpr[ra] + FIELD_SIMM(op);
            cpu->xer = (cpu->xer & ~XER_CA) | ((wide >> 32) ? XER_CA : 0);
            gpr[rd] = (uint32_t)wide;
            if ((op >> 26) == 13) {
                setCr0(cpu, gpr[rd]);
            }
            break;
        }
        case 14:        // addi
            gpr[rd] = (ra ? gpr[ra] : 0) + FIELD_SIMM(op);
            break;
        case 15:        // addis
            gpr[rd] = (ra ? gpr[ra] : 0) + (FIELD_UIMM(op) << 16);
            break;
        case 16: {      // bc
            const uint32_t displacement = (uint32_t)(int32_t)(int16_t)(op & 0xFFFC);
            if (conditionHolds(cpu, op)) {
                cpu->next_pc = (op & 2) ? displacement : cpu->pc + displacement;
            }
            if (op & 1) {
                cpu->lr = cpu->pc + 4;
            }
            break;
        }
        case 17:        // sc
            if (op & 2) {
                cpu->pc += 4;       // the exception returns to the next instruction
                cpuException(cpu, VEC_SYSCALL, 0);
            }
            cpuProgramException(cpu, PROG_ILLEGAL);
        case 18: {      // b
            const uint32_t displacement = (uint32_t)(((int32_t)(op << 6)) >> 6) & ~3u;
            cpu->next_pc = (op & 2) ? displacement : cpu->pc + displacement;
            if (op & 1) {
                cpu->lr = cpu->pc + 4;
            }
            break;
        }
        case 19:
            executeGroup19(cpu, op);
            break;
        case 20: {      // rlwimi
            const uint32_t mask = ROTATE_MASK(FIELD_MB(op), FIELD_ME(op));
            logicalResult(cpu, op, (ROTL32(gpr[rd], FIELD_SH(op)) & mask) | (gpr[ra] & ~mask));
            break;
        }
        case 21:        // rlwinm
            logicalResult(cpu, op, ROTL32(gpr[rd], FIELD_SH(op)) & ROTATE_MASK(FIELD_MB(op), FIELD_ME(op)));
            break;
        case 23:        // rlwnm
            logicalResult(cpu, op,
                          ROTL32(gpr[rd], gpr[FIELD_B(op)] & 31) & ROTATE_MASK(FIELD_MB(op), FIELD_ME(op)));
            break;
        case 24:        // ori
            gpr[ra] = gpr[rd] | FIELD_UIMM(op);
            break;
        case 25:        // oris
            gpr[ra] = gpr[rd] | (FIELD_UIMM(op) << 16);
            break;
        case 26:        // xori
            gpr[ra] = gpr[rd] ^ FIELD_UIMM(op);
            break;
        case 27:        // xoris
            gpr[ra] = gpr[rd] ^ (FIELD_UIMM(op) << 16);
            break;
        case 28:        // andi.
            gpr[ra] = gpr[rd] & FIELD_UIMM(op);
            setCr0(cpu, gpr[ra]);
            break;
        case 29:        // andis.
            gpr[ra] = gpr[rd] & (FIELD_UIMM(op) << 16);
            setCr0(cpu, gpr[ra]);
            break;
        case 31:
            executeGroup31(cpu, op);
            break;
        case 32:        // lwz
            gpr[rd] = read32(cpu, addressD(cpu, op));
            break;
        case 33: {      // lwzu
            const uint32_t address = addressDU(cpu, op);
            gpr[rd] = read32(cpu, address);
            gpr[ra] = address;
            break;
        }
        case 34:        // lbz
            gpr[rd] = read8(cpu, addressD(cpu, op));
            break;
        case 35: {      // lbzu
            const uint32_t address = addressDU(cpu, op);
            gpr[rd] = read8(cpu, address);
            gpr[ra] = address;
            break;
        }
        case 36:        // stw
            write32(cpu, addressD(cpu, op), gpr[rd]);
            break;
        case 37: {      // stwu
            const uint32_t address = addressDU(cpu, op);
            write32(cpu, address, gpr[rd]);
            gpr[ra] = address;
            break;
        }
        case 38:        // stb
            write8(cpu, addressD(cpu, op), gpr[rd]);
            break;
        case 39: {      // stbu
            const uint32_t address = addressDU(cpu, op);
            write8(cpu, address, gpr[rd]);
            gpr[ra] = address;
            break;
        }
        case 40:        // lhz
            gpr[rd] = read16(cpu, addressD(cpu, op));
            break;
        case 41: {      // lhzu
            const uint32_t address = addressDU(cpu, op);
            gpr[rd] = read16(cpu, address);
            gpr[ra] = address;
            break;
        }
        case 42:        // lha
            gpr[rd] = (uint32_t)(int32_t)(int16_t)read16(cpu, addressD(cpu, op));
            break;
        case 43: {      // lhau
            const uint32_t address = addressDU(cpu, op);
            gpr[rd] = (uint32_t)(int32_t)(int16_t)read16(cpu, address);
            gpr[ra] = address;
            break;
        }
        case 44:        // sth
            write16(cpu, addressD(cpu, op), gpr[rd]);
            break;
        case 45: {      // sthu
            const uint32_t address = addressDU(cpu, op);
            write16(cpu, address, gpr[rd]);
            gpr[ra] = address;
            break;
        }
        case 46: {      // lmw
            uint32_t address = addressD(cpu, op);
            for (uint32_t reg = rd; reg < 32; reg++) {
                gpr[reg] = read32(cpu, address);
                address += 4;
            }
            break;
        }
        case 47: {      // stmw
            uint32_t address = addressD(cpu, op);
            for (uint32_t reg = rd; reg < 32; reg++) {
                write32(cpu, address, gpr[reg]);
                address += 4;
            }
            break;
        }
        case 48:
        case 49:
        case 50:
        case 51:
        case 52:
        case 53:
        case 54:
        case 55:
        case 59:
        case 63:
            if (!fpuExecute(cpu, op)) {
                cpuProgramException(cpu, PROG_ILLEGAL);
            }
            break;
        default:
            cpuProgramException(cpu, PROG_ILLEGAL);
    }
}

// The time base in ticks for a count of instructions, and the other way (rounded up, at least one)
static inline uint64_t instructionsToTicks(const Cpu* cpu, uint64_t instructions)
{
    return (uint64_t)(((unsigned __int128)instructions * cpu->tb_rate) >> TB_RATE_BITS);
}

static inline uint64_t ticksToInstructions(const Cpu* cpu, uint64_t ticks)
{
    const uint64_t instructions = ((ticks << TB_RATE_BITS) + cpu->tb_rate - 1) / cpu->tb_rate;
    return instructions != 0 ? instructions : 1;
}

// The translations a BAT's block covers (its upper word: BEPI, BL, Vs and Vp), if it is valid
void flushBatBlock(Cpu* cpu, uint32_t upper)
{
    if ((upper & 3) == 0) {
        return;
    }
    const uint32_t start = upper & 0xFFFE0000u;
    const uint32_t size = (((upper >> 2) & 0x7FF) + 1) << 17;
    mmuFlushRange(cpu, start, size);
}

// Timers and interrupts; leaves in stop_at how far the fast loop may run
void serviceEvents(Cpu* cpu)
{
    if (cpu->insn_count >= cpu->dec_zero_at) {
        cpu->dec_pending = true;
        cpu->dec_zero_at += ticksToInstructions(cpu, (uint64_t)1 << 32);
    }
    if (cpu->insn_count >= cpu->event_at) {
        cpu->event_at = cpu->bus.event != nullptr ? cpu->bus.event(cpu->bus.opaque, cpu->insn_count) : UINT64_MAX;
    }
    if (cpu->msr & MSR_EE) {
        if (cpu->external_irq) {
            enterException(cpu, VEC_EXTERNAL, cpu->pc, 0);
        } else if (cpu->dec_pending) {
            cpu->dec_pending = false;
            enterException(cpu, VEC_DECREMENTER, cpu->pc, 0);
        }
    }

    uint64_t stop = cpu->run_until;
    if (cpu->dec_zero_at < stop) {
        stop = cpu->dec_zero_at;
    }
    if (cpu->event_at < stop) {
        stop = cpu->event_at;
    }
    if (cpu->msr & MSR_POW) {
        // Asleep until the next event: time passes, nothing executes
        if (cpu->insn_count < stop) {
            cpu->insn_idle += stop - cpu->insn_count;
            cpu->insn_count = stop;
        }
    } else if ((cpu->msr & MSR_SE) && stop > cpu->insn_count + 1) {
        stop = cpu->insn_count + 1;
    }
    cpu->stop_at = stop;
}

}  // namespace

void cpuInit(Cpu* cpu, uint32_t pvr)
{
    memset(cpu, 0, sizeof(*cpu));
    cpu->pvr = pvr;
    cpu->tlb_filled_count = TLB_FILL_LOG + 1;       // the tables hold zeros, not TLB_INVALID: clear them all
    cpu->tb_rate = TB_RATE_ONE / 4;
    cpuReset(cpu);
}

void cpuAddRegion(Cpu* cpu, uint32_t base, uint32_t size, uint8_t* host, bool writable)
{
    if (cpu->region_count == MAX_REGIONS) {
        cpuStop(cpu, "too many memory regions");
        return;
    }
    MemoryRegion* region = &cpu->regions[cpu->region_count++];
    region->base = base;
    region->size = size;
    region->host = host;
    region->writable = writable;
    mmuFlush(cpu);
}

void cpuReset(Cpu* cpu)
{
    cpu->msr = MSR_IP | MSR_ME;
    cpu->pc = 0xFFF00000 | VEC_RESET;
    cpu->reserve_valid = false;
    cpu->dec_pending = false;
    cpu->external_irq = false;
    cpu->stopped = false;
    cpu->stop_reason = nullptr;
    cpu->dec_zero_at = cpu->insn_count + ticksToInstructions(cpu, (uint64_t)1 << 32);
    cpu->event_at = cpu->insn_count;
    cpu->stop_at = 0;
    for (int i = 0; i < 8; i++) {
        cpu->spr[SPR_IBAT0U + i * 2] = 0;       // IBAT0-3 and DBAT0-3: not valid
    }
    mmuFlush(cpu);
    mmuSelectTables(cpu);
}

void cpuStop(Cpu* cpu, const char* reason)
{
    cpu->stopped = true;
    cpu->stop_reason = reason;
    cpu->stop_at = 0;
}

void cpuSetExternalInterrupt(Cpu* cpu, bool level)
{
    cpu->external_irq = level;
    if (level) {
        cpu->stop_at = 0;
    }
}

void cpuSetMsr(Cpu* cpu, uint32_t value)
{
    const uint32_t changed = cpu->msr ^ value;
    cpu->msr = value;
    if (changed & (MSR_IR | MSR_DR | MSR_PR)) {
        mmuSelectTables(cpu);
    }
    if (value & MSR_LE) {
        cpuStop(cpu, "little-endian mode is not implemented");
    }
    // Tracing and sleep are looked at by serviceEvents, and so is an interrupt already waiting when EE comes on.
    // One that comes later stops the loop itself (cpuSetExternalInterrupt; the decrementer is at stop_at), so an
    // rfi back to a program does not stop the translator's blocks for nothing (docs/ppc/08-speed.md section 14)
    if ((value & (MSR_SE | MSR_POW)) || ((value & MSR_EE) && (cpu->external_irq || cpu->dec_pending))) {
        cpu->stop_at = 0;
    }
}

void cpuException(Cpu* cpu, uint32_t vector, uint32_t srr1_bits)
{
    enterException(cpu, vector, cpu->pc, srr1_bits);
    cpu->insn_count++;
    UNWIND_RESUME(cpu->unwind_buffer);
}

void cpuProgramException(Cpu* cpu, uint32_t reason)
{
    cpuException(cpu, VEC_PROGRAM, reason);
}

void cpuSetTimeBaseRate(Cpu* cpu, uint32_t ticks_per_second, uint32_t instructions_per_second)
{
    // The time base read now must not jump, and the decrementer keeps the ticks it had left
    const uint64_t time_base = cpuTimeBase(cpu);
    const uint32_t decrementer = cpuDecrementer(cpu);
    const uint64_t per_second = instructions_per_second != 0 ? instructions_per_second : 1;
    uint64_t rate = ((uint64_t)ticks_per_second << TB_RATE_BITS) / per_second;
    if (rate == 0) {
        rate = 1;
    } else if (rate > 0xFFFFFFFFu) {
        rate = 0xFFFFFFFFu;
    }
    cpu->tb_rate = (uint32_t)rate;
    cpu->tb_offset = time_base - instructionsToTicks(cpu, cpu->insn_count);
    cpu->dec_zero_at = cpu->insn_count + ticksToInstructions(cpu, (uint64_t)decrementer + 1);
    cpu->stop_at = 0;
}

uint64_t cpuTimeBase(const Cpu* cpu)
{
    return instructionsToTicks(cpu, cpu->insn_count) + cpu->tb_offset;
}

uint32_t cpuDecrementer(const Cpu* cpu)
{
    // Past zero the register keeps counting down, so the distance is signed
    const int64_t distance = (int64_t)(cpu->dec_zero_at - cpu->insn_count);
    const int64_t remaining = distance >= 0 ? (int64_t)instructionsToTicks(cpu, (uint64_t)distance)
                                            : -(int64_t)instructionsToTicks(cpu, (uint64_t)-distance) - 1;
    return (uint32_t)(remaining - 1);
}

uint32_t cpuReadSpr(Cpu* cpu, uint32_t number)
{
    switch (number) {
        case SPR_XER:
            return cpu->xer;
        case SPR_LR:
            return cpu->lr;
        case SPR_CTR:
            return cpu->ctr;
        case SPR_DEC:
            return cpuDecrementer(cpu);
        case SPR_TBL_READ:
        case SPR_TBL_WRITE:
            return (uint32_t)cpuTimeBase(cpu);
        case SPR_TBU_READ:
        case SPR_TBU_WRITE:
            return (uint32_t)(cpuTimeBase(cpu) >> 32);
        case SPR_PVR:
            return cpu->pvr;
        default:
            return cpu->spr[number];
    }
}

void cpuWriteSpr(Cpu* cpu, uint32_t number, uint32_t value)
{
    switch (number) {
        case SPR_XER:
            cpu->xer = value & 0xE000007F;
            break;
        case SPR_LR:
            cpu->lr = value;
            break;
        case SPR_CTR:
            cpu->ctr = value;
            break;
        case SPR_DEC:
            // A write that turns bit 0 on is itself a decrementer exception
            if (!(cpuDecrementer(cpu) & 0x80000000) && (value & 0x80000000)) {
                cpu->dec_pending = true;
            }
            cpu->dec_zero_at = cpu->insn_count + ticksToInstructions(cpu, (uint64_t)value + 1);
            cpu->stop_at = 0;
            break;
        case SPR_TBL_WRITE: {
            const uint64_t now = instructionsToTicks(cpu, cpu->insn_count);
            const uint64_t wanted = ((cpuTimeBase(cpu) >> 32) << 32) | value;
            cpu->tb_offset = wanted - now;
            break;
        }
        case SPR_TBU_WRITE: {
            const uint64_t now = instructionsToTicks(cpu, cpu->insn_count);
            const uint64_t wanted = ((uint64_t)value << 32) | (uint32_t)cpuTimeBase(cpu);
            cpu->tb_offset = wanted - now;
            break;
        }
        case SPR_PVR:
        case SPR_HID1:
            break;      // read-only
        case SPR_SDR1:
            cpu->spr[number] = value;
            mmuFlush(cpu);
            break;
        case SPR_HID0:
            cpu->spr[number] = value & ~0x00000C00u;    // the cache flash-invalidate bits clear themselves
            break;
        case SPR_L2CR:
            cpu->spr[number] = value & ~0x00200001u;    // global invalidate finishes at once
            break;
        default:
            // A BAT rewritten with the value it had (the nanokernel does it at every switch) changes nothing;
            // a changed one only the translations in its old and new blocks (docs/ppc/08-speed.md section 13)
            if (number >= SPR_IBAT0U && number <= SPR_DBAT3L && cpu->spr[number] != value) {
                const uint32_t upper = number & ~1u;
                flushBatBlock(cpu, cpu->spr[upper]);
                cpu->spr[number] = value;
                flushBatBlock(cpu, cpu->spr[upper]);
            }
            cpu->spr[number] = value;
            break;
    }
}

// The translator's fallback: the loop's body for one instruction (docs/ppc/08-speed.md)
void cpuExecuteOne(Cpu* cpu, uint32_t opcode)
{
    cpu->next_pc = cpu->pc + 4;
    execute(cpu, opcode);
    cpu->pc = cpu->next_pc;
    cpu->insn_count++;
}

void cpuRun(Cpu* cpu, uint64_t instructions)
{
    cpu->run_until = cpu->insn_count + instructions;
    if (UNWIND_SAVE(cpu->unwind_buffer)) {
        // A synchronous exception unwound to here; the state is already the handler's
    }
    while (!cpu->stopped && cpu->insn_count < cpu->run_until) {
        serviceEvents(cpu);
        const bool single_step = (cpu->msr & MSR_SE) != 0 && cpu->insn_count < cpu->stop_at;
        if (cpu->jit_run != nullptr) {
            cpu->jit_run(cpu);      // the translator runs to stop_at instead of the loop below (jit.cpp)
        }
        while (cpu->insn_count < cpu->stop_at) {
            const uint32_t op = fetch32(cpu, cpu->pc);
            if (cpu->trace_insn != nullptr) {
                cpu->trace_insn(cpu, op);
            }
            cpu->next_pc = cpu->pc + 4;
            execute(cpu, op);
            cpu->pc = cpu->next_pc;
            cpu->insn_count++;
        }
        if (single_step && !cpu->stopped) {
            enterException(cpu, VEC_TRACE, cpu->pc, 0);
        }
    }
}

}  // namespace Emu68::PPC
