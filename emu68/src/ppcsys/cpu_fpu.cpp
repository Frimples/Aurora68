/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// Floating point of the full-system PowerPC core. Arithmetic is done by the host's floating-point
// unit; the PowerPC's own rules (which NaN an operation returns, the FPSCR's exception, result-class
// and rounding bits, results in single precision without double rounding) are added around it.
// docs/ppc/01-architecture.md, "Floating point".

#include "emu68/ppc/cpu.hpp"

#include <stdint.h>
#include <string.h>

#include "emu68/ppc/memory.hpp"

#if !defined(__aarch64__)
#include <fenv.h>
#include <math.h>
#endif

namespace Emu68::PPC {

namespace {

constexpr uint32_t FPSCR_FX = 0x80000000;
constexpr uint32_t FPSCR_FEX = 0x40000000;
constexpr uint32_t FPSCR_VX = 0x20000000;
constexpr uint32_t FPSCR_OX = 0x10000000;
constexpr uint32_t FPSCR_UX = 0x08000000;
constexpr uint32_t FPSCR_ZX = 0x04000000;
constexpr uint32_t FPSCR_XX = 0x02000000;
constexpr uint32_t FPSCR_VXSNAN = 0x01000000;
constexpr uint32_t FPSCR_VXISI = 0x00800000;
constexpr uint32_t FPSCR_VXIDI = 0x00400000;
constexpr uint32_t FPSCR_VXZDZ = 0x00200000;
constexpr uint32_t FPSCR_VXIMZ = 0x00100000;
constexpr uint32_t FPSCR_VXVC = 0x00080000;
constexpr uint32_t FPSCR_FR = 0x00040000;
constexpr uint32_t FPSCR_FI = 0x00020000;
constexpr uint32_t FPSCR_FPRF = 0x0001F000;
constexpr uint32_t FPSCR_FPCC = 0x0000F000;
constexpr uint32_t FPSCR_VXSOFT = 0x00000400;
constexpr uint32_t FPSCR_VXSQRT = 0x00000200;
constexpr uint32_t FPSCR_VXCVI = 0x00000100;
constexpr uint32_t FPSCR_VE = 0x00000080;
constexpr uint32_t FPSCR_ZE = 0x00000010;
constexpr uint32_t FPSCR_ALL_VX = FPSCR_VXSNAN | FPSCR_VXISI | FPSCR_VXIDI | FPSCR_VXZDZ | FPSCR_VXIMZ |
                                  FPSCR_VXVC | FPSCR_VXSOFT | FPSCR_VXSQRT | FPSCR_VXCVI;
constexpr uint32_t FPSCR_EXCEPTIONS = FPSCR_OX | FPSCR_UX | FPSCR_ZX | FPSCR_XX | FPSCR_ALL_VX;

constexpr uint64_t SIGN_BIT = 0x8000000000000000ull;
constexpr uint64_t EXPONENT_MASK = 0x7FF0000000000000ull;
constexpr uint64_t FRACTION_MASK = 0x000FFFFFFFFFFFFFull;
constexpr uint64_t QUIET_BIT = 0x0008000000000000ull;
constexpr uint64_t DEFAULT_NAN = 0x7FF8000000000000ull;

// The host's exception flags, in the layout of AArch64's FPSR
constexpr uint32_t HOST_OVERFLOW = 4;
constexpr uint32_t HOST_UNDERFLOW = 8;
constexpr uint32_t HOST_INEXACT = 16;

// Rounding modes in the PowerPC's numbering (FPSCR[RN])
constexpr uint32_t ROUND_NEAREST = 0;
constexpr uint32_t ROUND_ZERO = 1;

enum ArithKind {
    ARITH_ADD,
    ARITH_SUB,
    ARITH_MUL,
    ARITH_DIV,
    ARITH_MADD,     // a * c + b
    ARITH_MSUB,     // a * c - b
    ARITH_SQRT,     // of b
};

#if defined(__aarch64__)

static inline void HOST_SET_ROUNDING(uint32_t mode)
{
    static const uint64_t FPCR_OF_MODE[4] = { 0u << 22, 3u << 22, 1u << 22, 2u << 22 };
    __asm__ volatile("msr fpcr, %0" : : "r"(FPCR_OF_MODE[mode & 3]));
}

static inline void HOST_CLEAR_FLAGS()
{
    __asm__ volatile("msr fpsr, xzr");
}

static inline uint32_t HOST_FLAGS()
{
    uint64_t value;
    __asm__ volatile("mrs %0, fpsr" : "=r"(value));
    return (uint32_t)value & 0x1F;
}

__attribute__((noinline)) double hostCompute(ArithKind kind, double a, double b, double c)
{
    double result;
    switch (kind) {
        case ARITH_ADD:
            __asm__ volatile("fadd %d0, %d1, %d2" : "=w"(result) : "w"(a), "w"(b));
            break;
        case ARITH_SUB:
            __asm__ volatile("fsub %d0, %d1, %d2" : "=w"(result) : "w"(a), "w"(b));
            break;
        case ARITH_MUL:
            __asm__ volatile("fmul %d0, %d1, %d2" : "=w"(result) : "w"(a), "w"(b));
            break;
        case ARITH_DIV:
            __asm__ volatile("fdiv %d0, %d1, %d2" : "=w"(result) : "w"(a), "w"(b));
            break;
        case ARITH_MADD:
            __asm__ volatile("fmadd %d0, %d1, %d2, %d3" : "=w"(result) : "w"(a), "w"(c), "w"(b));
            break;
        case ARITH_MSUB:
            __asm__ volatile("fnmsub %d0, %d1, %d2, %d3" : "=w"(result) : "w"(a), "w"(c), "w"(b));
            break;
        default:
            __asm__ volatile("fsqrt %d0, %d1" : "=w"(result) : "w"(b));
            break;
    }
    return result;
}

__attribute__((noinline)) float hostToSingle(double value)
{
    float result;
    __asm__ volatile("fcvt %s0, %d1" : "=w"(result) : "w"(value));
    return result;
}

__attribute__((noinline)) double hostRoundToInteger(double value)
{
    double result;
    __asm__ volatile("frintx %d0, %d1" : "=w"(result) : "w"(value));
    return result;
}

#else

// Any other development machine: the C library's floating-point environment
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif

static inline void HOST_SET_ROUNDING(uint32_t mode)
{
    static const int MODE[4] = { FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD };
    fesetround(MODE[mode & 3]);
}

static inline void HOST_CLEAR_FLAGS()
{
    feclearexcept(FE_ALL_EXCEPT);
}

static inline uint32_t HOST_FLAGS()
{
    const int raised = fetestexcept(FE_ALL_EXCEPT);
    return ((raised & FE_INVALID) ? 1 : 0) | ((raised & FE_DIVBYZERO) ? 2 : 0) |
           ((raised & FE_OVERFLOW) ? HOST_OVERFLOW : 0) | ((raised & FE_UNDERFLOW) ? HOST_UNDERFLOW : 0) |
           ((raised & FE_INEXACT) ? HOST_INEXACT : 0);
}

__attribute__((noinline)) double hostCompute(ArithKind kind, double a, double b, double c)
{
    volatile double x = a;
    volatile double y = b;
    volatile double z = c;
    switch (kind) {
        case ARITH_ADD:
            return x + y;
        case ARITH_SUB:
            return x - y;
        case ARITH_MUL:
            return x * y;
        case ARITH_DIV:
            return x / y;
        case ARITH_MADD:
            return fma(x, z, y);
        case ARITH_MSUB:
            return fma(x, z, -y);
        default:
            return sqrt(y);
    }
}

__attribute__((noinline)) float hostToSingle(double value)
{
    volatile double x = value;
    return (float)x;
}

__attribute__((noinline)) double hostRoundToInteger(double value)
{
    volatile double x = value;
    return rint(x);
}

#endif

static inline uint64_t BITS_OF(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, 8);
    return bits;
}

static inline double DOUBLE_OF(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, 8);
    return value;
}

static inline bool IS_NAN(uint64_t bits)
{
    return (bits & ~SIGN_BIT) > EXPONENT_MASK;
}

static inline bool IS_SNAN(uint64_t bits)
{
    return IS_NAN(bits) && !(bits & QUIET_BIT);
}

static inline bool IS_INFINITY(uint64_t bits)
{
    return (bits & ~SIGN_BIT) == EXPONENT_MASK;
}

static inline bool IS_ZERO(uint64_t bits)
{
    return (bits & ~SIGN_BIT) == 0;
}

// The value a load of a single-precision number puts in a register: exact, and no exception
uint64_t singleToDouble(uint32_t single)
{
    const uint64_t sign = (uint64_t)(single >> 31) << 63;
    uint32_t exponent = (single >> 23) & 0xFF;
    uint64_t fraction = single & 0x007FFFFF;
    if (exponent == 0) {
        if (fraction == 0) {
            return sign;
        }
        int shift = __builtin_clzll(fraction) - 40;     // bring the leading one to bit 23
        fraction = (fraction << shift) & 0x007FFFFF;
        return sign | ((uint64_t)(1023 - 126 - shift) << 52) | (fraction << 29);
    }
    if (exponent == 255) {
        return sign | EXPONENT_MASK | (fraction << 29);
    }
    return sign | ((uint64_t)(exponent - 127 + 1023) << 52) | (fraction << 29);
}

// What a store of a register as a single-precision number writes: no rounding and no exception
uint32_t doubleToSingle(uint64_t bits)
{
    const uint32_t exponent = (uint32_t)(bits >> 52) & 0x7FF;
    const uint32_t sign = (uint32_t)(bits >> 32) & 0x80000000;
    if (exponent > 896 || (bits & ~SIGN_BIT) == 0) {
        return ((uint32_t)(bits >> 32) & 0xC0000000) | ((uint32_t)(bits >> 29) & 0x3FFFFFFF);
    }
    if (exponent >= 874) {
        const uint64_t mantissa = (bits & FRACTION_MASK) | 0x0010000000000000ull;
        return sign | (uint32_t)(mantissa >> (926 - exponent));
    }
    return sign;
}

uint32_t classOf(uint64_t bits)
{
    const bool negative = (bits & SIGN_BIT) != 0;
    if (IS_NAN(bits)) {
        return 0x11000;
    }
    if (IS_INFINITY(bits)) {
        return negative ? 0x09000 : 0x05000;
    }
    if (IS_ZERO(bits)) {
        return negative ? 0x12000 : 0x02000;
    }
    if ((bits & EXPONENT_MASK) == 0) {
        return negative ? 0x18000 : 0x14000;
    }
    return negative ? 0x08000 : 0x04000;
}

// Brings FPSCR's two summary bits in line with the rest
void updateSummary(Cpu* cpu)
{
    uint32_t fpscr = cpu->fpscr & ~(FPSCR_VX | FPSCR_FEX);
    if (fpscr & FPSCR_ALL_VX) {
        fpscr |= FPSCR_VX;
    }
    // The enable bits are in the same order as the exception bits VX, OX, UX, ZX, XX
    if ((fpscr >> 22) & fpscr & 0xF8) {
        fpscr |= FPSCR_FEX;
    }
    cpu->fpscr = fpscr;
}

// Sets exception bits; FX records any that was not set before
void raise(Cpu* cpu, uint32_t bits)
{
    if (bits & ~cpu->fpscr) {
        cpu->fpscr |= FPSCR_FX;
    }
    cpu->fpscr |= bits;
    updateSummary(cpu);
}

void finish(Cpu* cpu, uint32_t op)
{
    if (op & 1) {
        cpu->cr = (cpu->cr & 0xF0FFFFFF) | ((cpu->fpscr >> 4) & 0x0F000000);
    }
    if ((cpu->fpscr & FPSCR_FEX) && (cpu->msr & (MSR_FE0 | MSR_FE1))) {
        cpuProgramException(cpu, PROG_FP_ENABLED);
    }
}

// An invalid operation: true when the result must not be written (the exception is enabled)
bool invalid(Cpu* cpu, uint32_t bits)
{
    cpu->fpscr &= ~(FPSCR_FR | FPSCR_FI);
    raise(cpu, bits);
    return (cpu->fpscr & FPSCR_VE) != 0;
}

void writeResult(Cpu* cpu, uint32_t op, uint64_t bits, bool single = false)
{
    cpu->fpr_bits[(op >> 21) & 31] = bits;
    uint32_t result_class = classOf(bits);
    // A single-precision denormal is a normal number in the register's double format
    if (single && (result_class == 0x04000 || result_class == 0x08000) && ((bits >> 52) & 0x7FF) < 897) {
        result_class |= 0x10000;
    }
    cpu->fpscr = (cpu->fpscr & ~FPSCR_FPRF) | result_class;
}

// Rounds a double to single precision in the current mode: the result as a double, the host's flags
// and whether the fraction was rounded away from zero
double roundToSingle(Cpu* cpu, double value, uint32_t* flags, bool* rounded_up)
{
    HOST_SET_ROUNDING(ROUND_ZERO);
    const float toward_zero = hostToSingle(value);
    HOST_SET_ROUNDING(cpu->fpscr & 3);
    const float rounded = hostToSingle(value);
    *flags |= HOST_FLAGS();
    HOST_SET_ROUNDING(ROUND_NEAREST);
    *rounded_up = memcmp(&rounded, &toward_zero, 4) != 0;
    uint32_t single;
    memcpy(&single, &rounded, 4);
    return DOUBLE_OF(singleToDouble(single));
}

// The arithmetic instructions: fadd, fsub, fmul, fdiv, fsqrt, the four multiply-adds, and their
// single-precision forms
void arithmetic(Cpu* cpu, uint32_t op, ArithKind kind, bool single, bool negate)
{
    const uint64_t a = cpu->fpr_bits[(op >> 16) & 31];
    const uint64_t b = cpu->fpr_bits[(op >> 11) & 31];
    const uint64_t c = cpu->fpr_bits[(op >> 6) & 31];
    const bool uses_a = kind != ARITH_SQRT;
    const bool uses_c = kind == ARITH_MADD || kind == ARITH_MSUB;
    const bool uses_b = kind != ARITH_MUL;
    // fmul's second operand is in the C field
    const uint64_t second = kind == ARITH_MUL ? c : b;

    // NaN operands: the result is the first NaN in the order A, B, C, made quiet
    const bool nan_a = uses_a && IS_NAN(a);
    const bool nan_b = (uses_b || kind == ARITH_MUL) && IS_NAN(second);
    const bool nan_c = uses_c && IS_NAN(c);
    if (nan_a || nan_b || nan_c) {
        const bool signalling = (nan_a && IS_SNAN(a)) || (nan_b && IS_SNAN(second)) || (nan_c && IS_SNAN(c));
        if (signalling && invalid(cpu, FPSCR_VXSNAN)) {
            finish(cpu, op);
            return;
        }
        cpu->fpscr &= ~(FPSCR_FR | FPSCR_FI);
        writeResult(cpu, op, (nan_a ? a : (nan_b ? second : c)) | QUIET_BIT);
        finish(cpu, op);
        return;
    }

    // Invalid operations on numbers
    uint32_t invalid_bits = 0;
    switch (kind) {
        case ARITH_ADD:
            if (IS_INFINITY(a) && IS_INFINITY(b) && ((a ^ b) & SIGN_BIT)) {
                invalid_bits = FPSCR_VXISI;
            }
            break;
        case ARITH_SUB:
            if (IS_INFINITY(a) && IS_INFINITY(b) && !((a ^ b) & SIGN_BIT)) {
                invalid_bits = FPSCR_VXISI;
            }
            break;
        case ARITH_MUL:
            if ((IS_INFINITY(a) && IS_ZERO(c)) || (IS_ZERO(a) && IS_INFINITY(c))) {
                invalid_bits = FPSCR_VXIMZ;
            }
            break;
        case ARITH_DIV:
            if (IS_INFINITY(a) && IS_INFINITY(b)) {
                invalid_bits = FPSCR_VXIDI;
            } else if (IS_ZERO(a) && IS_ZERO(b)) {
                invalid_bits = FPSCR_VXZDZ;
            }
            break;
        case ARITH_MADD:
        case ARITH_MSUB:
            if ((IS_INFINITY(a) && IS_ZERO(c)) || (IS_ZERO(a) && IS_INFINITY(c))) {
                invalid_bits = FPSCR_VXIMZ;
            } else if ((IS_INFINITY(a) || IS_INFINITY(c)) && IS_INFINITY(b)) {
                const uint64_t product_sign = (a ^ c) & SIGN_BIT;
                const uint64_t addend_sign = (kind == ARITH_MSUB ? ~b : b) & SIGN_BIT;
                if (product_sign != addend_sign) {
                    invalid_bits = FPSCR_VXISI;
                }
            }
            break;
        case ARITH_SQRT:
            if ((b & SIGN_BIT) && !IS_ZERO(b)) {
                invalid_bits = FPSCR_VXSQRT;
            }
            break;
    }
    if (invalid_bits) {
        if (!invalid(cpu, invalid_bits)) {
            writeResult(cpu, op, DEFAULT_NAN);
        }
        finish(cpu, op);
        return;
    }
    if (kind == ARITH_DIV && IS_ZERO(b) && !IS_INFINITY(a)) {
        cpu->fpscr &= ~(FPSCR_FR | FPSCR_FI);
        raise(cpu, FPSCR_ZX);
        if (cpu->fpscr & FPSCR_ZE) {
            finish(cpu, op);
            return;
        }
        writeResult(cpu, op, ((a ^ b) & SIGN_BIT) | EXPONENT_MASK);
        finish(cpu, op);
        return;
    }

    // The operation itself: first rounded toward zero, which tells whether it is exact
    const double x = DOUBLE_OF(a);
    const double y = DOUBLE_OF(b);
    const double z = DOUBLE_OF(c);
    const double first = kind == ARITH_MUL ? x : x;
    const double other = kind == ARITH_MUL ? z : y;
    const uint32_t mode = cpu->fpscr & 3;
    HOST_SET_ROUNDING(ROUND_ZERO);
    HOST_CLEAR_FLAGS();
    const double toward_zero = hostCompute(kind, first, other, z);
    uint32_t flags = HOST_FLAGS();
    double result = toward_zero;
    bool rounded_up = false;

    if (single) {
        // A sticky last bit makes the second rounding, to single precision, the only one that counts
        uint64_t sticky = BITS_OF(toward_zero);
        if (flags & HOST_INEXACT) {
            sticky |= 1;
        } else if (IS_ZERO(sticky) && mode != ROUND_ZERO) {
            HOST_SET_ROUNDING(mode);
            sticky = BITS_OF(hostCompute(kind, first, other, z));
        }
        result = roundToSingle(cpu, DOUBLE_OF(sticky), &flags, &rounded_up);
    } else if (((flags & HOST_INEXACT) || IS_ZERO(BITS_OF(toward_zero))) && mode != ROUND_ZERO) {
        // Also for an exact zero: its sign depends on the rounding mode
        HOST_SET_ROUNDING(mode);
        result = hostCompute(kind, first, other, z);
        flags |= HOST_FLAGS();
        rounded_up = (flags & HOST_INEXACT) && BITS_OF(result) != BITS_OF(toward_zero);
    }
    HOST_SET_ROUNDING(ROUND_NEAREST);

    uint64_t bits = BITS_OF(result);
    if (negate) {
        bits ^= SIGN_BIT;
    }
    uint32_t raised = 0;
    if (flags & HOST_OVERFLOW) {
        raised |= FPSCR_OX | FPSCR_XX;
        flags |= HOST_INEXACT;
        rounded_up = false;
    }
    if (flags & HOST_UNDERFLOW) {
        raised |= FPSCR_UX;
    }
    if (flags & HOST_INEXACT) {
        raised |= FPSCR_XX;
    }
    cpu->fpscr &= ~(FPSCR_FR | FPSCR_FI);
    if (flags & HOST_INEXACT) {
        cpu->fpscr |= FPSCR_FI;
    }
    if (rounded_up) {
        cpu->fpscr |= FPSCR_FR;
    }
    writeResult(cpu, op, bits, single);
    if (raised) {
        raise(cpu, raised);
    }
    finish(cpu, op);
}

void roundToSinglePrecision(Cpu* cpu, uint32_t op)      // frsp
{
    const uint64_t b = cpu->fpr_bits[(op >> 11) & 31];
    if (IS_NAN(b)) {
        if (IS_SNAN(b) && invalid(cpu, FPSCR_VXSNAN)) {
            finish(cpu, op);
            return;
        }
        cpu->fpscr &= ~(FPSCR_FR | FPSCR_FI);
        writeResult(cpu, op, (b | QUIET_BIT) & 0xFFFFFFFFE0000000ull);
        finish(cpu, op);
        return;
    }
    uint32_t flags = 0;
    bool rounded_up = false;
    HOST_CLEAR_FLAGS();
    const double result = roundToSingle(cpu, DOUBLE_OF(b), &flags, &rounded_up);
    cpu->fpscr &= ~(FPSCR_FR | FPSCR_FI);
    uint32_t raised = 0;
    if (flags & HOST_OVERFLOW) {
        raised |= FPSCR_OX | FPSCR_XX;
        flags |= HOST_INEXACT;
    }
    if (flags & HOST_UNDERFLOW) {
        raised |= FPSCR_UX;
    }
    if (flags & HOST_INEXACT) {
        raised |= FPSCR_XX;
        cpu->fpscr |= FPSCR_FI;
    }
    if (rounded_up) {
        cpu->fpscr |= FPSCR_FR;
    }
    writeResult(cpu, op, BITS_OF(result), true);
    if (raised) {
        raise(cpu, raised);
    }
    finish(cpu, op);
}

void convertToInteger(Cpu* cpu, uint32_t op, bool truncate)     // fctiw, fctiwz
{
    const uint64_t b = cpu->fpr_bits[(op >> 11) & 31];
    const double value = DOUBLE_OF(b);
    cpu->fpscr &= ~(FPSCR_FR | FPSCR_FI);
    int32_t result;
    if (IS_NAN(b) || value >= 2147483648.0 || value < -2147483649.0) {
        const uint32_t bits = FPSCR_VXCVI | (IS_SNAN(b) ? FPSCR_VXSNAN : 0);
        if (invalid(cpu, bits)) {
            finish(cpu, op);
            return;
        }
        result = (IS_NAN(b) || (b & SIGN_BIT)) ? INT32_MIN : INT32_MAX;
    } else {
        HOST_SET_ROUNDING(ROUND_ZERO);
        const double toward_zero = hostRoundToInteger(value);
        HOST_SET_ROUNDING(truncate ? ROUND_ZERO : (cpu->fpscr & 3));
        HOST_CLEAR_FLAGS();
        const double rounded = hostRoundToInteger(value);
        const uint32_t flags = HOST_FLAGS();
        HOST_SET_ROUNDING(ROUND_NEAREST);
        if (rounded >= 2147483648.0 || rounded < -2147483648.0) {
            if (invalid(cpu, FPSCR_VXCVI)) {
                finish(cpu, op);
                return;
            }
            result = rounded < 0 ? INT32_MIN : INT32_MAX;
        } else {
            result = (int32_t)rounded;
            if (flags & HOST_INEXACT) {
                cpu->fpscr |= FPSCR_FI;
                if (rounded != toward_zero) {
                    cpu->fpscr |= FPSCR_FR;
                }
                raise(cpu, FPSCR_XX);
            }
        }
    }
    cpu->fpr_bits[(op >> 21) & 31] = 0xFFF8000000000000ull | (uint32_t)result;
    finish(cpu, op);
}

void compare(Cpu* cpu, uint32_t op, bool ordered)
{
    const uint64_t a = cpu->fpr_bits[(op >> 16) & 31];
    const uint64_t b = cpu->fpr_bits[(op >> 11) & 31];
    uint32_t result;
    if (IS_NAN(a) || IS_NAN(b)) {
        result = 1;
        if (IS_SNAN(a) || IS_SNAN(b)) {
            raise(cpu, FPSCR_VXSNAN | ((ordered && !(cpu->fpscr & FPSCR_VE)) ? FPSCR_VXVC : 0));
        } else if (ordered) {
            raise(cpu, FPSCR_VXVC);
        }
    } else {
        const double x = DOUBLE_OF(a);
        const double y = DOUBLE_OF(b);
        result = x < y ? 8 : (x > y ? 4 : 2);
    }
    cpu->fpscr = (cpu->fpscr & ~FPSCR_FPCC) | (result << 12);
    const uint32_t shift = (7 - ((op >> 23) & 7)) * 4;
    cpu->cr = (cpu->cr & ~(0xFu << shift)) | (result << shift);
    finish(cpu, op & ~1u);
}

// A reciprocal or reciprocal square root estimate: this core gives the correctly rounded value
void estimate(Cpu* cpu, uint32_t op, bool square_root)
{
    const uint64_t b = cpu->fpr_bits[(op >> 11) & 31];
    if (IS_NAN(b)) {
        if (IS_SNAN(b) && invalid(cpu, FPSCR_VXSNAN)) {
            finish(cpu, op);
            return;
        }
        writeResult(cpu, op, b | QUIET_BIT);
        finish(cpu, op);
        return;
    }
    if (IS_ZERO(b)) {
        raise(cpu, FPSCR_ZX);
        if (!(cpu->fpscr & FPSCR_ZE)) {
            writeResult(cpu, op, (b & SIGN_BIT) | EXPONENT_MASK);
        }
        finish(cpu, op);
        return;
    }
    if (square_root && (b & SIGN_BIT)) {
        if (!invalid(cpu, FPSCR_VXSQRT)) {
            writeResult(cpu, op, DEFAULT_NAN);
        }
        finish(cpu, op);
        return;
    }
    double value = DOUBLE_OF(b);
    if (square_root) {
        value = hostCompute(ARITH_SQRT, 0, value, 0);
    }
    double result = hostCompute(ARITH_DIV, 1.0, value, 0);
    if (!square_root) {
        uint32_t flags = 0;
        bool rounded_up = false;
        result = roundToSingle(cpu, result, &flags, &rounded_up);
    }
    writeResult(cpu, op, BITS_OF(result));
    finish(cpu, op);
}

void moveToFpscr(Cpu* cpu, uint32_t mask, uint32_t value)
{
    mask &= ~(FPSCR_FEX | FPSCR_VX);
    cpu->fpscr = (cpu->fpscr & ~mask) | (value & mask);
    updateSummary(cpu);
}

bool executeLoadStore(Cpu* cpu, uint32_t op, uint32_t kind, bool update, bool indexed)
{
    const uint32_t reg = (op >> 21) & 31;
    const uint32_t ra = (op >> 16) & 31;
    const uint32_t offset = indexed ? cpu->gpr[(op >> 11) & 31] : (uint32_t)(int32_t)(int16_t)op;
    const uint32_t address = ((ra || update) ? cpu->gpr[ra] : 0) + offset;
    switch (kind) {
        case 0:     // load single
            cpu->fpr_bits[reg] = singleToDouble(read32(cpu, address));
            break;
        case 1:     // load double
            cpu->fpr_bits[reg] = read64(cpu, address);
            break;
        case 2:     // store single
            write32(cpu, address, doubleToSingle(cpu->fpr_bits[reg]));
            break;
        case 3:     // store double
            write64(cpu, address, cpu->fpr_bits[reg]);
            break;
        default:    // stfiwx
            write32(cpu, address, (uint32_t)cpu->fpr_bits[reg]);
            break;
    }
    if (update) {
        cpu->gpr[ra] = address;
    }
    return true;
}

}  // namespace

bool fpuExecute(Cpu* cpu, uint32_t op)
{
    if (!(cpu->msr & MSR_FP)) {
        cpuException(cpu, VEC_FP_UNAVAILABLE, 0);
    }

    const uint32_t primary = op >> 26;
    if (primary >= 48 && primary <= 55) {
        return executeLoadStore(cpu, op, (primary - 48) >> 1, (primary & 1) != 0, false);
    }
    if (primary == 31) {
        switch ((op >> 1) & 0x3FF) {
            case 535:
                return executeLoadStore(cpu, op, 0, false, true);
            case 567:
                return executeLoadStore(cpu, op, 0, true, true);
            case 599:
                return executeLoadStore(cpu, op, 1, false, true);
            case 631:
                return executeLoadStore(cpu, op, 1, true, true);
            case 663:
                return executeLoadStore(cpu, op, 2, false, true);
            case 695:
                return executeLoadStore(cpu, op, 2, true, true);
            case 727:
                return executeLoadStore(cpu, op, 3, false, true);
            case 759:
                return executeLoadStore(cpu, op, 3, true, true);
            case 983:
                return executeLoadStore(cpu, op, 4, false, true);
            default:
                return false;
        }
    }

    const bool single = primary == 59;
    const uint32_t rd = (op >> 21) & 31;
    const uint32_t rb = (op >> 11) & 31;

    // The arithmetic forms: a five-bit extended opcode
    switch ((op >> 1) & 0x1F) {
        case 18:
            arithmetic(cpu, op, ARITH_DIV, single, false);
            return true;
        case 20:
            arithmetic(cpu, op, ARITH_SUB, single, false);
            return true;
        case 21:
            arithmetic(cpu, op, ARITH_ADD, single, false);
            return true;
        case 22:
            arithmetic(cpu, op, ARITH_SQRT, single, false);
            return true;
        case 23:
            if (single) {
                return false;
            }
            // fsel
            {
                const uint64_t a = cpu->fpr_bits[(op >> 16) & 31];
                const bool take_c = !IS_NAN(a) && (IS_ZERO(a) || !(a & SIGN_BIT));
                cpu->fpr_bits[rd] = cpu->fpr_bits[take_c ? ((op >> 6) & 31) : rb];
                finish(cpu, op);
            }
            return true;
        case 24:
            if (!single) {
                return false;
            }
            estimate(cpu, op, false);
            return true;
        case 25:
            arithmetic(cpu, op, ARITH_MUL, single, false);
            return true;
        case 26:
            if (single) {
                return false;
            }
            estimate(cpu, op, true);
            return true;
        case 28:
            arithmetic(cpu, op, ARITH_MSUB, single, false);
            return true;
        case 29:
            arithmetic(cpu, op, ARITH_MADD, single, false);
            return true;
        case 30:
            arithmetic(cpu, op, ARITH_MSUB, single, true);
            return true;
        case 31:
            arithmetic(cpu, op, ARITH_MADD, single, true);
            return true;
        default:
            break;
    }
    if (single) {
        return false;
    }

    // The rest of group 63: a ten-bit extended opcode
    switch ((op >> 1) & 0x3FF) {
        case 0:
            compare(cpu, op, false);
            return true;
        case 32:
            compare(cpu, op, true);
            return true;
        case 12:
            roundToSinglePrecision(cpu, op);
            return true;
        case 14:
            convertToInteger(cpu, op, false);
            return true;
        case 15:
            convertToInteger(cpu, op, true);
            return true;
        case 72:    // fmr
            cpu->fpr_bits[rd] = cpu->fpr_bits[rb];
            break;
        case 40:    // fneg
            cpu->fpr_bits[rd] = cpu->fpr_bits[rb] ^ SIGN_BIT;
            break;
        case 264:   // fabs
            cpu->fpr_bits[rd] = cpu->fpr_bits[rb] & ~SIGN_BIT;
            break;
        case 136:   // fnabs
            cpu->fpr_bits[rd] = cpu->fpr_bits[rb] | SIGN_BIT;
            break;
        case 583:   // mffs
            cpu->fpr_bits[rd] = 0xFFF8000000000000ull | cpu->fpscr;
            break;
        case 711: { // mtfsf
            uint32_t mask = 0;
            for (int i = 0; i < 8; i++) {
                if (op & (0x01000000u >> i)) {
                    mask |= 0xF0000000u >> (i * 4);
                }
            }
            moveToFpscr(cpu, mask, (uint32_t)cpu->fpr_bits[rb]);
            break;
        }
        case 134: { // mtfsfi
            const uint32_t shift = (7 - ((op >> 23) & 7)) * 4;
            moveToFpscr(cpu, 0xFu << shift, ((op >> 12) & 0xF) << shift);
            break;
        }
        case 70:    // mtfsb0
            moveToFpscr(cpu, 0x80000000u >> rd, 0);
            break;
        case 38:    // mtfsb1
            if ((0x80000000u >> rd) & FPSCR_EXCEPTIONS) {
                raise(cpu, 0x80000000u >> rd);
            } else {
                moveToFpscr(cpu, 0x80000000u >> rd, 0xFFFFFFFF);
            }
            break;
        case 64: {  // mcrfs
            const uint32_t source = (op >> 18) & 7;
            const uint32_t shift = (7 - source) * 4;
            const uint32_t target = (7 - ((op >> 23) & 7)) * 4;
            cpu->cr = (cpu->cr & ~(0xFu << target)) | (((cpu->fpscr >> shift) & 0xF) << target);
            moveToFpscr(cpu, (0xFu << shift) & (FPSCR_FX | FPSCR_EXCEPTIONS), 0);
            return true;
        }
        default:
            return false;
    }
    finish(cpu, op);
    return true;
}

}  // namespace Emu68::PPC
