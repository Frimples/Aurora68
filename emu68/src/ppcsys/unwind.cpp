/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// How a synchronous PowerPC exception leaves the instruction that raised it: a setjmp and longjmp of
// the core's own for AArch64, because the kernel has no C library and the compiler's builtins are not
// available on every AArch64 target. Other hosts use the C library's.

#include "emu68/ppc/cpu.hpp"

#if defined(__aarch64__)

// The buffer holds x19-x30, sp and d8-d15: the registers a function must preserve
__asm__(
    ".text\n"
    ".balign 4\n"
    ".globl emu68_ppc_unwind_save\n"
    "emu68_ppc_unwind_save:\n"
    "    stp x19, x20, [x0, #0]\n"
    "    stp x21, x22, [x0, #16]\n"
    "    stp x23, x24, [x0, #32]\n"
    "    stp x25, x26, [x0, #48]\n"
    "    stp x27, x28, [x0, #64]\n"
    "    stp x29, x30, [x0, #80]\n"
    "    mov x1, sp\n"
    "    str x1, [x0, #96]\n"
    "    stp d8, d9, [x0, #104]\n"
    "    stp d10, d11, [x0, #120]\n"
    "    stp d12, d13, [x0, #136]\n"
    "    stp d14, d15, [x0, #152]\n"
    "    mov w0, #0\n"
    "    ret\n"
    ".globl emu68_ppc_unwind_resume\n"
    "emu68_ppc_unwind_resume:\n"
    "    ldp x19, x20, [x0, #0]\n"
    "    ldp x21, x22, [x0, #16]\n"
    "    ldp x23, x24, [x0, #32]\n"
    "    ldp x25, x26, [x0, #48]\n"
    "    ldp x27, x28, [x0, #64]\n"
    "    ldp x29, x30, [x0, #80]\n"
    "    ldr x1, [x0, #96]\n"
    "    mov sp, x1\n"
    "    ldp d8, d9, [x0, #104]\n"
    "    ldp d10, d11, [x0, #120]\n"
    "    ldp d12, d13, [x0, #136]\n"
    "    ldp d14, d15, [x0, #152]\n"
    "    mov w0, #1\n"
    "    ret\n"
);

#else

#include <setjmp.h>

namespace Emu68::PPC {

static_assert(sizeof(jmp_buf) <= sizeof(((Cpu*)0)->unwind_buffer), "unwind_buffer is too small for jmp_buf");

}  // namespace Emu68::PPC

#endif
