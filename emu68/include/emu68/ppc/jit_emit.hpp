/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// AArch64 instruction encoders for the PowerPC translator (docs/ppc/08-speed.md section 5). The encodings are
// the ones Emu68's own include/A64.h uses for the 68k translator; that header cannot be used here because it
// needs the 68k translator's globals and register allocator, and this one must also build in the native
// harness. Instruction words are always little-endian in memory, whatever the data order of the host.

#pragma once

#include <stdint.h>
#include <stddef.h>

namespace Emu68::PPC {

// Condition codes
enum A64Cond : uint32_t {
    COND_EQ = 0,
    COND_NE = 1,
    COND_HS = 2,
    COND_LO = 3,
    COND_MI = 4,
    COND_PL = 5,
    COND_VS = 6,
    COND_VC = 7,
    COND_HI = 8,
    COND_LS = 9,
    COND_GE = 10,
    COND_LT = 11,
    COND_GT = 12,
    COND_LE = 13,
    COND_AL = 14,
};

static inline uint32_t INVERT_COND(uint32_t cond)
{
    return cond ^ 1;
}

constexpr uint32_t REG_ZR = 31;       // the zero register or SP, by instruction
constexpr uint32_t REG_SP = 31;

// Shift kinds of the shifted-register forms
enum A64Shift : uint32_t {
    SHIFT_LSL = 0,
    SHIFT_LSR = 1,
    SHIFT_ASR = 2,
    SHIFT_ROR = 3,
};

// Encodes a 32-bit logical immediate (a rotated run of ones repeated in 2, 4 ... 32-bit elements) as the
// N:immr:imms field; false when the value has no such form
static inline bool ENCODE_LOGICAL_IMM32(uint32_t value, uint32_t* field)
{
    if (value == 0 || value == 0xFFFFFFFFu) {
        return false;
    }
    uint32_t size = 32;
    while (size > 2) {
        const uint32_t half = size / 2;
        const uint32_t mask = (1u << half) - 1;
        if ((value & mask) != ((value >> half) & mask)) {
            break;
        }
        size = half;
    }
    const uint32_t mask = size == 32 ? 0xFFFFFFFFu : (1u << size) - 1;
    const uint32_t element = value & mask;
    const uint32_t ones = (uint32_t)__builtin_popcount(element);
    const uint32_t run = ones == 32 ? 0xFFFFFFFFu : (1u << ones) - 1;
    for (uint32_t rotate = 0; rotate < size; rotate++) {
        const uint32_t rotated = rotate == 0 ? element : (((element >> rotate) | (element << (size - rotate))) & mask);
        if (rotated == run) {
            const uint32_t immr = (size - rotate) % size;
            const uint32_t imms = (((~(size - 1)) << 1) & 0x3F) | (ones - 1);
            *field = (immr << 16) | (imms << 10);
            return true;
        }
    }
    return false;
}

// A buffer being filled with instructions. `overflow` is set, and nothing more is written, when it runs out.
struct Emitter {
    uint32_t* start;
    uint32_t* ptr;
    uint32_t* end;
    bool overflow;

    void emit(uint32_t insn)
    {
        if (ptr >= end) {
            overflow = true;
            return;
        }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        *ptr++ = __builtin_bswap32(insn);
#else
        *ptr++ = insn;
#endif
    }

    // A 64-bit constant for ldr (literal), in the host's data order (8-byte aligned by the caller)
    void data64(uint64_t value)
    {
        if (ptr + 2 > end) {
            overflow = true;
            return;
        }
        __builtin_memcpy(ptr, &value, 8);
        ptr += 2;
    }

    uint32_t* here() const { return ptr; }

    // Rewrites the branch at `site` (one of b, b.cond, cbz, cbnz) to reach `target`
    static void patch(uint32_t* site, const uint32_t* target)
    {
        uint32_t insn = READ(site);
        const int64_t offset = (target - site);
        if ((insn & 0x7C000000) == 0x14000000) {
            insn = (insn & 0xFC000000) | ((uint32_t)offset & 0x03FFFFFF);
        } else {
            insn = (insn & 0xFF00001F) | (((uint32_t)offset & 0x7FFFF) << 5);
        }
        WRITE(site, insn);
    }

    static uint32_t READ(const uint32_t* site)
    {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        return __builtin_bswap32(*site);
#else
        return *site;
#endif
    }

    static void WRITE(uint32_t* site, uint32_t insn)
    {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        *site = __builtin_bswap32(insn);
#else
        *site = insn;
#endif
    }

    // Moves and constants
    void movz(uint32_t rd, uint32_t imm16, uint32_t shift, bool x = false)
    {
        emit((x ? 0xD2800000 : 0x52800000) | ((shift / 16) << 21) | ((imm16 & 0xFFFF) << 5) | rd);
    }
    void movk(uint32_t rd, uint32_t imm16, uint32_t shift, bool x = false)
    {
        emit((x ? 0xF2800000 : 0x72800000) | ((shift / 16) << 21) | ((imm16 & 0xFFFF) << 5) | rd);
    }
    void movn(uint32_t rd, uint32_t imm16, uint32_t shift)
    {
        emit(0x12800000 | ((shift / 16) << 21) | ((imm16 & 0xFFFF) << 5) | rd);
    }
    void movImm32(uint32_t rd, uint32_t value)
    {
        uint32_t field;
        if ((value & 0xFFFF0000) == 0) {
            movz(rd, value, 0);
        } else if ((value & 0xFFFF) == 0) {
            movz(rd, value >> 16, 16);
        } else if ((value | 0xFFFF) == 0xFFFFFFFFu) {
            movn(rd, ~value & 0xFFFF, 0);
        } else if ((value | 0xFFFF0000) == 0xFFFFFFFFu) {
            movn(rd, (~value >> 16) & 0xFFFF, 16);
        } else if (ENCODE_LOGICAL_IMM32(value, &field)) {
            emit(0x32000000 | field | (REG_ZR << 5) | rd);      // orr rd, wzr, #value
        } else {
            movz(rd, value & 0xFFFF, 0);
            movk(rd, value >> 16, 16);
        }
    }
    void movImm64(uint32_t rd, uint64_t value)
    {
        bool first = true;
        for (uint32_t shift = 0; shift < 64; shift += 16) {
            const uint32_t part = (uint32_t)(value >> shift) & 0xFFFF;
            if (part == 0) {
                continue;
            }
            if (first) {
                movz(rd, part, shift, true);
                first = false;
            } else {
                movk(rd, part, shift, true);
            }
        }
        if (first) {
            movz(rd, 0, 0, true);
        }
    }
    void mov(uint32_t rd, uint32_t rm) { emit(0x2A000000 | (rm << 16) | (REG_ZR << 5) | rd); }
    void movX(uint32_t rd, uint32_t rm) { emit(0xAA000000 | (rm << 16) | (REG_ZR << 5) | rd); }

    // Arithmetic, 32-bit unless the name ends in X
    void addImm(uint32_t rd, uint32_t rn, uint32_t imm12) { emit(0x11000000 | (imm12 << 10) | (rn << 5) | rd); }
    void subImm(uint32_t rd, uint32_t rn, uint32_t imm12) { emit(0x51000000 | (imm12 << 10) | (rn << 5) | rd); }
    void addImmX(uint32_t rd, uint32_t rn, uint32_t imm12) { emit(0x91000000 | (imm12 << 10) | (rn << 5) | rd); }
    void subsImm(uint32_t rd, uint32_t rn, uint32_t imm12) { emit(0x71000000 | (imm12 << 10) | (rn << 5) | rd); }
    void addsImm(uint32_t rd, uint32_t rn, uint32_t imm12) { emit(0x31000000 | (imm12 << 10) | (rn << 5) | rd); }
    void cmpImm(uint32_t rn, uint32_t imm12) { subsImm(REG_ZR, rn, imm12); }
    void cmnImm(uint32_t rn, uint32_t imm12) { addsImm(REG_ZR, rn, imm12); }
    void add(uint32_t rd, uint32_t rn, uint32_t rm, uint32_t shift = SHIFT_LSL, uint32_t amount = 0)
    {
        emit(0x0B000000 | (shift << 22) | (rm << 16) | (amount << 10) | (rn << 5) | rd);
    }
    void addX(uint32_t rd, uint32_t rn, uint32_t rm, uint32_t amount = 0)
    {
        emit(0x8B000000 | (rm << 16) | (amount << 10) | (rn << 5) | rd);
    }
    void sub(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x4B000000 | (rm << 16) | (rn << 5) | rd); }
    void adds(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x2B000000 | (rm << 16) | (rn << 5) | rd); }
    void subs(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x6B000000 | (rm << 16) | (rn << 5) | rd); }
    void adc(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x1A000000 | (rm << 16) | (rn << 5) | rd); }
    void adcs(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x3A000000 | (rm << 16) | (rn << 5) | rd); }
    void sbcs(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x7A000000 | (rm << 16) | (rn << 5) | rd); }
    void cmp(uint32_t rn, uint32_t rm) { subs(REG_ZR, rn, rm); }
    void cmpX(uint32_t rn, uint32_t rm) { emit(0xEB000000 | (rm << 16) | (rn << 5) | REG_ZR); }
    void neg(uint32_t rd, uint32_t rm) { sub(rd, REG_ZR, rm); }
    void mul(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x1B007C00 | (rm << 16) | (rn << 5) | rd); }
    void smull(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x9B207C00 | (rm << 16) | (rn << 5) | rd); }
    void umull(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x9BA07C00 | (rm << 16) | (rn << 5) | rd); }
    void sdiv(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x1AC00C00 | (rm << 16) | (rn << 5) | rd); }
    void udiv(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x1AC00800 | (rm << 16) | (rn << 5) | rd); }

    // Logical, register forms
    void andReg(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x0A000000 | (rm << 16) | (rn << 5) | rd); }
    void andsReg(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x6A000000 | (rm << 16) | (rn << 5) | rd); }
    void bic(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x0A200000 | (rm << 16) | (rn << 5) | rd); }
    void orr(uint32_t rd, uint32_t rn, uint32_t rm, uint32_t shift = SHIFT_LSL, uint32_t amount = 0)
    {
        emit(0x2A000000 | (shift << 22) | (rm << 16) | (amount << 10) | (rn << 5) | rd);
    }
    void orn(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x2A200000 | (rm << 16) | (rn << 5) | rd); }
    void eor(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x4A000000 | (rm << 16) | (rn << 5) | rd); }
    void eon(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x4A200000 | (rm << 16) | (rn << 5) | rd); }
    void mvn(uint32_t rd, uint32_t rm) { orn(rd, REG_ZR, rm); }

    // Logical, immediate forms: false when the value cannot be encoded
    bool andImm(uint32_t rd, uint32_t rn, uint32_t value) { return logicalImm(0x12000000, rd, rn, value); }
    bool orrImm(uint32_t rd, uint32_t rn, uint32_t value) { return logicalImm(0x32000000, rd, rn, value); }
    bool eorImm(uint32_t rd, uint32_t rn, uint32_t value) { return logicalImm(0x52000000, rd, rn, value); }
    bool tstImm(uint32_t rn, uint32_t value) { return logicalImm(0x72000000, REG_ZR, rn, value); }
    bool logicalImm(uint32_t base, uint32_t rd, uint32_t rn, uint32_t value)
    {
        uint32_t field;
        if (!ENCODE_LOGICAL_IMM32(value, &field)) {
            return false;
        }
        emit(base | field | (rn << 5) | rd);
        return true;
    }

    // Bitfields and shifts
    void ubfm(uint32_t rd, uint32_t rn, uint32_t immr, uint32_t imms)
    {
        emit(0x53000000 | (immr << 16) | (imms << 10) | (rn << 5) | rd);
    }
    void sbfm(uint32_t rd, uint32_t rn, uint32_t immr, uint32_t imms)
    {
        emit(0x13000000 | (immr << 16) | (imms << 10) | (rn << 5) | rd);
    }
    void bfm(uint32_t rd, uint32_t rn, uint32_t immr, uint32_t imms)
    {
        emit(0x33000000 | (immr << 16) | (imms << 10) | (rn << 5) | rd);
    }
    void ubfmX(uint32_t rd, uint32_t rn, uint32_t immr, uint32_t imms)
    {
        emit(0xD3400000 | (immr << 16) | (imms << 10) | (rn << 5) | rd);
    }
    void lslImm(uint32_t rd, uint32_t rn, uint32_t shift) { ubfm(rd, rn, (32 - shift) & 31, 31 - shift); }
    void lsrImm(uint32_t rd, uint32_t rn, uint32_t shift) { ubfm(rd, rn, shift, 31); }
    void asrImm(uint32_t rd, uint32_t rn, uint32_t shift) { sbfm(rd, rn, shift, 31); }
    void lsrImmX(uint32_t rd, uint32_t rn, uint32_t shift) { ubfmX(rd, rn, shift, 63); }
    void rorImm(uint32_t rd, uint32_t rn, uint32_t shift)
    {
        emit(0x13800000 | (rn << 16) | (shift << 10) | (rn << 5) | rd);         // extr rd, rn, rn, #shift
    }
    void ubfx(uint32_t rd, uint32_t rn, uint32_t lsb, uint32_t width) { ubfm(rd, rn, lsb, lsb + width - 1); }
    void ubfxX(uint32_t rd, uint32_t rn, uint32_t lsb, uint32_t width) { ubfmX(rd, rn, lsb, lsb + width - 1); }
    void bfi(uint32_t rd, uint32_t rn, uint32_t lsb, uint32_t width) { bfm(rd, rn, (32 - lsb) & 31, width - 1); }
    void bfxil(uint32_t rd, uint32_t rn, uint32_t lsb, uint32_t width) { bfm(rd, rn, lsb, lsb + width - 1); }
    void sxtb(uint32_t rd, uint32_t rn) { sbfm(rd, rn, 0, 7); }
    void sxth(uint32_t rd, uint32_t rn) { sbfm(rd, rn, 0, 15); }
    void uxth(uint32_t rd, uint32_t rn) { ubfm(rd, rn, 0, 15); }
    void lslv(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x1AC02000 | (rm << 16) | (rn << 5) | rd); }
    void lsrv(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x1AC02400 | (rm << 16) | (rn << 5) | rd); }
    void asrv(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x1AC02800 | (rm << 16) | (rn << 5) | rd); }
    void rorv(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x1AC02C00 | (rm << 16) | (rn << 5) | rd); }
    void lslvX(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x9AC02000 | (rm << 16) | (rn << 5) | rd); }
    void lsrvX(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x9AC02400 | (rm << 16) | (rn << 5) | rd); }
    void asrvX(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x9AC02800 | (rm << 16) | (rn << 5) | rd); }
    void clz(uint32_t rd, uint32_t rn) { emit(0x5AC01000 | (rn << 5) | rd); }
    void rev(uint32_t rd, uint32_t rn) { emit(0x5AC00800 | (rn << 5) | rd); }
    void rev16(uint32_t rd, uint32_t rn) { emit(0x5AC00400 | (rn << 5) | rd); }
    void sxtw(uint32_t rd, uint32_t rn) { emit(0x93407C00 | (rn << 5) | rd); }
    void revX(uint32_t rd, uint32_t rn) { emit(0xDAC00C00 | (rn << 5) | rd); }
    void mulX(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x9B007C00 | (rm << 16) | (rn << 5) | rd); }
    void umulh(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x9BC07C00 | (rm << 16) | (rn << 5) | rd); }
    // (Xn:Xm) >> lsb
    void extrX(uint32_t rd, uint32_t rn, uint32_t rm, uint32_t lsb)
    {
        emit(0x93C00000 | (rm << 16) | (lsb << 10) | (rn << 5) | rd);
    }
    // Xd = Xn + Wm zero-extended
    void addXUxtw(uint32_t rd, uint32_t rn, uint32_t rm) { emit(0x8B204000 | (rm << 16) | (rn << 5) | rd); }
    // Compares Xn with Wm sign-extended
    void cmpXSxtw(uint32_t rn, uint32_t rm) { emit(0xEB20C000 | (rm << 16) | (rn << 5) | REG_ZR); }

    // Conditional select
    void csel(uint32_t rd, uint32_t rn, uint32_t rm, uint32_t cond)
    {
        emit(0x1A800000 | (rm << 16) | (cond << 12) | (rn << 5) | rd);
    }
    void csinc(uint32_t rd, uint32_t rn, uint32_t rm, uint32_t cond)
    {
        emit(0x1A800400 | (rm << 16) | (cond << 12) | (rn << 5) | rd);
    }
    void cset(uint32_t rd, uint32_t cond) { csinc(rd, REG_ZR, REG_ZR, INVERT_COND(cond)); }

    // Loads and stores with an unsigned offset scaled by the size
    void ldrb(uint32_t rt, uint32_t rn, uint32_t offset) { emit(0x39400000 | (offset << 10) | (rn << 5) | rt); }
    void strb(uint32_t rt, uint32_t rn, uint32_t offset) { emit(0x39000000 | (offset << 10) | (rn << 5) | rt); }
    void ldrh(uint32_t rt, uint32_t rn, uint32_t offset)
    {
        emit(0x79400000 | ((offset / 2) << 10) | (rn << 5) | rt);
    }
    void ldrW(uint32_t rt, uint32_t rn, uint32_t offset)
    {
        emit(0xB9400000 | ((offset / 4) << 10) | (rn << 5) | rt);
    }
    void strW(uint32_t rt, uint32_t rn, uint32_t offset)
    {
        emit(0xB9000000 | ((offset / 4) << 10) | (rn << 5) | rt);
    }
    void ldrX(uint32_t rt, uint32_t rn, uint32_t offset)
    {
        emit(0xF9400000 | ((offset / 8) << 10) | (rn << 5) | rt);
    }
    void strX(uint32_t rt, uint32_t rn, uint32_t offset)
    {
        emit(0xF9000000 | ((offset / 8) << 10) | (rn << 5) | rt);
    }
    // Register-offset forms: base Xn plus Wm zero-extended
    void ldrbIdx(uint32_t rt, uint32_t rn, uint32_t rm) { emit(0x38604800 | (rm << 16) | (rn << 5) | rt); }
    void ldrhIdx(uint32_t rt, uint32_t rn, uint32_t rm) { emit(0x78604800 | (rm << 16) | (rn << 5) | rt); }
    void ldrWIdx(uint32_t rt, uint32_t rn, uint32_t rm) { emit(0xB8604800 | (rm << 16) | (rn << 5) | rt); }
    void strbIdx(uint32_t rt, uint32_t rn, uint32_t rm) { emit(0x38204800 | (rm << 16) | (rn << 5) | rt); }
    void strhIdx(uint32_t rt, uint32_t rn, uint32_t rm) { emit(0x78204800 | (rm << 16) | (rn << 5) | rt); }
    void strWIdx(uint32_t rt, uint32_t rn, uint32_t rm) { emit(0xB8204800 | (rm << 16) | (rn << 5) | rt); }
    void ldrXIdx(uint32_t rt, uint32_t rn, uint32_t rm) { emit(0xF8604800 | (rm << 16) | (rn << 5) | rt); }
    void strXIdx(uint32_t rt, uint32_t rn, uint32_t rm) { emit(0xF8204800 | (rm << 16) | (rn << 5) | rt); }
    // Pairs of X registers
    void stpPre(uint32_t rt, uint32_t rt2, uint32_t rn, int32_t offset)
    {
        emit(0xA9800000 | (((uint32_t)(offset / 8) & 0x7F) << 15) | (rt2 << 10) | (rn << 5) | rt);
    }
    void ldpPost(uint32_t rt, uint32_t rt2, uint32_t rn, int32_t offset)
    {
        emit(0xA8C00000 | (((uint32_t)(offset / 8) & 0x7F) << 15) | (rt2 << 10) | (rn << 5) | rt);
    }
    void stp(uint32_t rt, uint32_t rt2, uint32_t rn, int32_t offset)
    {
        emit(0xA9000000 | (((uint32_t)(offset / 8) & 0x7F) << 15) | (rt2 << 10) | (rn << 5) | rt);
    }
    void ldp(uint32_t rt, uint32_t rt2, uint32_t rn, int32_t offset)
    {
        emit(0xA9400000 | (((uint32_t)(offset / 8) & 0x7F) << 15) | (rt2 << 10) | (rn << 5) | rt);
    }
    // A pair of W registers, and an X register from base plus index times eight
    void ldpW(uint32_t rt, uint32_t rt2, uint32_t rn, int32_t offset)
    {
        emit(0x29400000 | (((uint32_t)(offset / 4) & 0x7F) << 15) | (rt2 << 10) | (rn << 5) | rt);
    }
    void ldrXIdxScaled(uint32_t rt, uint32_t rn, uint32_t rm) { emit(0xF8607800 | (rm << 16) | (rn << 5) | rt); }

    // Branches. The forward forms return the site, to be patched when the target is known.
    void b(const uint32_t* target) { emit(0x14000000 | ((uint32_t)(target - ptr) & 0x03FFFFFF)); }
    void bCond(uint32_t cond, const uint32_t* target)
    {
        emit(0x54000000 | (((uint32_t)(target - ptr) & 0x7FFFF) << 5) | cond);
    }
    uint32_t* bForward()
    {
        uint32_t* site = ptr;
        emit(0x14000000);
        return site;
    }
    uint32_t* bCondForward(uint32_t cond)
    {
        uint32_t* site = ptr;
        emit(0x54000000 | cond);
        return site;
    }
    uint32_t* cbzForward(uint32_t rt)
    {
        uint32_t* site = ptr;
        emit(0x34000000 | rt);
        return site;
    }
    uint32_t* cbzXForward(uint32_t rt)
    {
        uint32_t* site = ptr;
        emit(0xB4000000 | rt);
        return site;
    }
    uint32_t* cbnzForward(uint32_t rt)
    {
        uint32_t* site = ptr;
        emit(0x35000000 | rt);
        return site;
    }
    // tbz/tbnz: 14-bit offsets, so only for short hops inside one instruction's code
    uint32_t* tbzForward(uint32_t rt, uint32_t bit)
    {
        uint32_t* site = ptr;
        emit(0x36000000 | ((bit & 0x1F) << 19) | rt);
        return site;
    }
    uint32_t* tbnzForward(uint32_t rt, uint32_t bit)
    {
        uint32_t* site = ptr;
        emit(0x37000000 | ((bit & 0x1F) << 19) | rt);
        return site;
    }
    // Points a forward branch at the current position
    void land(uint32_t* site)
    {
        if (site == nullptr || overflow) {
            return;
        }
        uint32_t insn = READ(site);
        const uint32_t offset = (uint32_t)(ptr - site);
        if ((insn & 0x7C000000) == 0x14000000) {
            insn |= offset & 0x03FFFFFF;
        } else if ((insn & 0x7E000000) == 0x36000000) {
            insn |= (offset & 0x3FFF) << 5;
        } else {
            insn |= (offset & 0x7FFFF) << 5;
        }
        WRITE(site, insn);
    }
    void cbzX(uint32_t rt, const uint32_t* target)
    {
        emit(0xB4000000 | (((uint32_t)(target - ptr) & 0x7FFFF) << 5) | rt);
    }
    void bl(const uint32_t* target) { emit(0x94000000 | ((uint32_t)(target - ptr) & 0x03FFFFFF)); }
    // ldr xt, <literal>: the 64-bit word at a forward position, which land() sets (same field as b.cond)
    uint32_t* ldrXLiteralForward(uint32_t rt)
    {
        uint32_t* site = ptr;
        emit(0x58000000 | rt);
        return site;
    }
    void blr(uint32_t rn) { emit(0xD63F0000 | (rn << 5)); }
    void br(uint32_t rn) { emit(0xD61F0000 | (rn << 5)); }
    void ret() { emit(0xD65F03C0); }
    void adr(uint32_t rd, const uint32_t* target)
    {
        const int64_t offset = (const uint8_t*)target - (const uint8_t*)ptr;
        emit(0x10000000 | (((uint32_t)offset & 3) << 29) | ((((uint32_t)offset >> 2) & 0x7FFFF) << 5) | rd);
    }
    void nop() { emit(0xD503201F); }
};

}  // namespace Emu68::PPC
