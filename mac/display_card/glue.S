/* SPDX-License-Identifier: MPL-2.0
 *
 * glue.S: between Mac OS's calling conventions and the display driver's C (docs/ppc/09-display-card.md).
 *
 * The C is compiled by powerpc-linux-gnu-gcc for the System V ABI in small-data mode (-msdata=sysv with every
 * object small): it reaches all its data through r13 and holds no absolute address in its code, which PEF could
 * not relocate. Mac OS calls the driver through a transition vector (code address, data address) and puts the
 * data address in r2 (RTOC): the entry sets r13 from it, keeping Mac OS's own r13. Calls the other way go
 * through the imported transition vectors in the data section, in a frame of Mac OS's size (24 bytes of
 * linkage and 32 of parameters, which a Mac OS function may write into), with r2 set to the callee's.
 * link.ld puts the small data first in the data section, so its base (_SDA_BASE_) is the section's start plus
 * 8000h.
 */

    .section .text
/* An entry Mac OS calls through a transition vector: r13 from r2, then the C body */
    .macro entry name body
    .globl \name
\name:
    mflr    0
    stw     0, 8(1)                 /* Mac OS's linkage: the return address at 8 of the caller's frame */
    stwu    1, -32(1)
    stw     13, 16(1)
    addis   13, 2, 1                /* r13 = the data section + 8000h */
    addi    13, 13, -32768
    bl      \body
    lwz     13, 16(1)
    addi    1, 1, 32
    lwz     0, 8(1)
    mtlr    0
    blr
    .endm

    entry DoDriverIOEntry DoDriverIOBody
    entry TimerEntry timerBody
    entry IrqEntry irqBody

/* callVector2(vector, a, b, c): the Mac OS function whose transition vector is the first argument */
    .globl callVector2
callVector2:
    mr      12, 3
    mr      3, 4
    mr      4, 5
    mr      5, 6
    b       callTVector

/* A Mac OS function by its transition vector, whose address is in r12; the arguments in r3 to r10 as they came */
callTVector:
    mflr    0
    stw     0, 4(1)                 /* System V's linkage: the return address at 4 of the caller's frame */
    stwu    1, -64(1)
    lwz     0, 0(12)
    lwz     2, 4(12)
    mtctr   0
    bctrl
    addi    1, 1, 64
    lwz     0, 4(1)
    mtlr    0
    blr

    .macro import name
    .globl \name
\name:
    lwz     12, imp_\name@sdarel(13)
    b       callTVector
    .endm

    import IOCommandIsComplete
    import RegistryPropertyGetSize
    import RegistryPropertyGet
    import GetInterruptFunctions
    import InstallInterruptFunctions
    import UpTime
    import DurationToAbsolute
    import SetInterruptTimer
    import VSLNewInterruptService
    import VSLDoInterruptService
    import VSLPrepareCursorForHardwareCursor

/* The data section: the transition vector Mac OS calls, and the slots elf2pef.py fills with the imports */
    .section .sdata
    .align 2
    .globl DoDriverIO
DoDriverIO:
    .long   DoDriverIOEntry
    .long   __data_start
    .globl IrqHandler
IrqHandler:
    .long   IrqEntry
    .long   __data_start
    .globl TimerHandler
TimerHandler:
    .long   TimerEntry
    .long   __data_start
    .globl imp_IOCommandIsComplete
imp_IOCommandIsComplete:
    .long   0
    .globl imp_RegistryPropertyGetSize
imp_RegistryPropertyGetSize:
    .long   0
    .globl imp_RegistryPropertyGet
imp_RegistryPropertyGet:
    .long   0
    .irp n, GetInterruptFunctions, InstallInterruptFunctions, UpTime, DurationToAbsolute, SetInterruptTimer, VSLNewInterruptService, VSLDoInterruptService, \
        VSLPrepareCursorForHardwareCursor
    .globl imp_\n
imp_\n:
    .long   0
    .endr

    .section .note.GNU-stack,"",@progbits
