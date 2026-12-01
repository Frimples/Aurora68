| mac/mousecp/entry.s - Aurora68 Mouse's way in: the control panel's 'cdev' entry. MPL-2.0. 1 December 2026.
|
| The Control Panel (System 6's desk accessory, System 7's Finder) calls 'cdev' -4064 at its first byte for every
| message, as a Pascal function (Inside Macintosh V, "The Control Panel"):
|     pascal long cdev(short message, short item, short numItems, short CPanelID, EventRecord *theEvent,
|                      long cdevValue, DialogPtr CPDialog)
| and passes back, on the next call, whatever the last one returned. The C side is linked at 0 with its data in
| the image (tools/mac/elf2cdev.py, macelf.py), so at initDev this stub copies the image into a pointer, adds the
| copy's address to every field the relocation table names (as mac/wifimenu/entry.s does for the Menu Extras),
| keeps the copy's address in a small handle and returns that handle as cdevValue. Every later message finds the
| copy through it and calls c_cdev there; closeDev frees both. A failed start returns cdevMemErr (0) or cdevGenErr
| (-1), which the Control Panel reports. The stub itself runs from the resource, which the Control Panel keeps
| locked while it calls.
|
| Frame after link: 8(a6) CPDialog, 12 cdevValue, 16 theEvent, 20 CPanelID, 22 numItems, 24 item, 26 message,
| 28 the result. The C side is
|     long c_cdev(long message, long item, long numItems, void *event, void *dialog, char *base)
| (GCC: arguments on the stack, the result in D0; it keeps D2-D7/A2-A6 and never touches A5, -ffixed-a5).

	.text
	.globl	_start
	.globl	_reloc_off
_start:
	bra.s	1f
_reloc_off:
	.long	0			| filled in by elf2cdev.py: the image's size, where the table starts
1:	link	%a6,#0
	movem.l	%d2-%d7/%a2-%a4,-(%sp)
	tst.w	26(%a6)
	bne.s	5f
	| initDev: the copy, relocated
	lea	_start(%pc),%a3
	move.l	_reloc_off(%pc),%d2
	move.l	%d2,%d0
	.short	0xA11E			| _NewPtr (the current heap)
	move.l	%a0,%d0
	beq	8f
	move.l	%a0,%a2
	move.l	%a3,%a1
	move.l	%d2,%d1
2:	move.b	(%a1)+,(%a0)+
	subq.l	#1,%d1
	bne.s	2b
	lea	(%a3,%d2.l),%a4		| the table, in the resource
	move.l	(%a4)+,%d3
	move.l	%a2,%d4
	bra.s	4f
3:	move.l	(%a4)+,%d1
	add.l	%d4,(%a2,%d1.l)
4:	subq.l	#1,%d3
	bcc.s	3b
	moveq	#1,%d0
	.short	0xA198			| _HWPriv 1: FlushInstructionCache
	moveq	#4,%d0
	.short	0xA122			| _NewHandle: where the copy is, for the later messages
	move.l	%a0,%d0
	beq.s	7f
	move.l	%a0,%a4
	move.l	(%a4),%a1
	move.l	%a2,(%a1)
	move.l	%a4,%d7			| the result: our handle
	bra.s	6f
5:	| a later message: cdevValue is our handle (anything small is an error code from before)
	move.l	12(%a6),%d7
	cmp.l	#256,%d7
	bls.s	9f
	move.l	%d7,%a4
	move.l	(%a4),%a1
	move.l	(%a1),%a2
6:	move.l	%a2,-(%sp)		| base
	move.l	8(%a6),-(%sp)		| the dialog
	move.l	16(%a6),-(%sp)		| the event
	move.w	22(%a6),%d0
	ext.l	%d0
	move.l	%d0,-(%sp)		| numItems
	move.w	24(%a6),%d0
	ext.l	%d0
	move.l	%d0,-(%sp)		| item
	move.w	26(%a6),%d0
	ext.l	%d0
	move.l	%d0,-(%sp)		| message
	move.l	#c_cdev,%a0		| an offset here: the resource is not relocated
	add.l	%a2,%a0
	jsr	(%a0)
	lea	24(%sp),%sp
	move.w	26(%a6),%d1
	bne.s	10f
	tst.l	%d0			| initDev: the C side said no
	bpl.s	9f
	move.l	%a4,%a0
	.short	0xA023			| _DisposeHandle
	move.l	%a2,%a0
	.short	0xA01F			| _DisposePtr
	moveq	#-1,%d7			| cdevGenErr
	bra.s	9f
10:	cmp.w	#2,%d1			| closeDev: the copy and the handle go
	bne.s	9f
	move.l	%a4,%a0
	.short	0xA023			| _DisposeHandle
	move.l	%a2,%a0
	.short	0xA01F			| _DisposePtr
	moveq	#0,%d7
	bra.s	9f
7:	move.l	%a2,%a0			| no memory for the handle
	.short	0xA01F			| _DisposePtr
8:	moveq	#0,%d7			| cdevMemErr
9:	move.l	%d7,28(%a6)
	movem.l	(%sp)+,%d2-%d7/%a2-%a4
	unlk	%a6
	move.l	(%sp)+,%a0
	lea	20(%sp),%sp		| the Pascal function pops its 20 bytes of arguments (four words, three longs)
	jmp	(%a0)
