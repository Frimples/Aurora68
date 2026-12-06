| SPDX-License-Identifier: MPL-2.0
| tools/jitrom/jitfar.s - a stand-in ROM for the solo board: a conditional exit whose code the translator puts more
| than 8191 ARM instructions after its branch, the case that stopped MacQuake68k 1.0.2 on 0.21 (docs/08 item 183).
| GNU as MIT syntax, 68040, linked at $40800000 (JITSRC=tools/jitrom/jitfar.s tools/jitrom.sh builds and boots it).
|
| A BEQ whose condition is in the 68k SR (after a MOVE to CCR, not in the host's flags) becomes a TBZ on the SR
| register, whose reach is 8191 instructions. The translator moves the exit's code to the block's end; 150 exact-FPU
| instructions (about 75 ARM instructions each) put that end beyond the reach. Each case logs d0: -2 when the branch
| was taken, 150 when the FPU instructions ran.
	.text
	.globl	_start
_start:
	.long	0x00080000		| SSP
	.long	reset			| PC

	.equ	MBOX,	0xF9001000
	.equ	X,	0x00010000	| where the test code goes

	.macro	logv text
	lea	9f(%pc),%a1
	bsr	do_logv
	bra.s	8f
9:	.ascii	"\text"
	.byte	0
	.even
8:
	.endm

	.macro	put from, to
	lea	\from(%pc),%a0
	lea	\to(%pc),%a1
	bsr	copy
	move.l	#0x0808,%d0
	movec	%d0,%cacr
	.endm

reset:
	move.w	#0x2700,%sr
	lea	0x00080000,%sp
1:	cmp.l	#0x50534D42,MBOX-0x1000	| wait for the mailbox ('PSMB')
	bne.s	1b
	move.l	#20000000,%d3
2:	subq.l	#1,%d3
	bne.s	2b
	lea	fault(%pc),%a0
	move.l	%a0,0x2c		| F-line
	move.l	%a0,0x10		| illegal instruction
	move.l	%a0,0x0c		| address error
	move.l	%a0,0x08		| bus error
	moveq	#0,%d0
	logv	"JITFAR: start"

	put	c1, c1_end
	moveq	#4,%d7			| Z set: the branch is taken
	jsr	X
	logv	"JITFAR: 1 the far exit taken (expect FFFFFFFE)"

	put	c1, c1_end
	moveq	#0,%d7			| Z clear: the FPU instructions run
	jsr	X
	logv	"JITFAR: 2 the far exit not taken (expect 00000096)"

	moveq	#4,%d7			| the same block again, now from the cache
	jsr	X
	logv	"JITFAR: 3 taken again, the block from the cache (expect FFFFFFFE)"

	logv	"JITFAR: done"
99:	bra.s	99b

copy:	move.l	#X,%a2
1:	move.w	(%a0)+,(%a2)+
	cmp.l	%a1,%a0
	bcs.s	1b
	rts

| any exception: log the PC, return 0xEEEEEEEE from the routine
fault:	move.l	2(%sp),%d0
	logv	"JITFAR:   exception taken at PC"
	move.l	#0xeeeeeeee,%d0
	lea	0x00080000,%sp
	move.l	retaddr,-(%sp)
	rts

| ---- the case, copied to X ----
c1:	move.l	(%sp),retaddr
	fmove.l	#0,%fp0
	fmove.l	#1,%fp1
	move.w	%d7,%ccr
	beq.w	9f
	.rept	150
	fadd.x	%fp1,%fp0
	.endr
	fmove.l	%fp0,%d0
	rts
9:	moveq	#-2,%d0
	rts
c1_end:


do_logv:
	movem.l	%d0-%d2/%a0-%a2,-(%sp)
	lea	-160(%sp),%sp
	move.l	%sp,%a2
1:	move.b	(%a1)+,(%a2)+
	bne.s	1b
	move.b	#' ',-1(%a2)
	moveq	#7,%d2
2:	rol.l	#4,%d0
	move.b	%d0,%d1
	and.b	#15,%d1
	add.b	#'0',%d1
	cmp.b	#'9',%d1
	bls.s	3f
	addq.b	#7,%d1
3:	move.b	%d1,(%a2)+
	dbf	%d2,2b
	clr.b	(%a2)
	move.l	%sp,%a1
	lea	MBOX,%a0
	moveq	#0,%d1
4:	tst.b	(%a1,%d1.w)
	beq.s	5f
	addq.w	#1,%d1
	bra.s	4b
5:	move.l	%d1,%d2
10:	move.w	#2,8(%a0)
	move.l	%a1,28(%a0)
	move.l	%d2,32(%a0)
	move.l	(%a0),%d0
	addq.l	#1,%d0
	move.l	%d0,(%a0)
	move.l	#50000000,%d1
6:	cmp.l	4(%a0),%d0
	beq.s	7f
	subq.l	#1,%d1
	bne.s	6b
	bra.s	10b
7:	lea	160(%sp),%sp
	movem.l	(%sp)+,%d0-%d2/%a0-%a2
	rts

	.equ	retaddr, 0x00020000	| the jsr's return address, saved by each case

	.org	0x80000-4
	.long	0
