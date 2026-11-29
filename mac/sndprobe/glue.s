| SPDX-License-Identifier: MPL-2.0
| mac/sndprobe/glue.s - "Aurora68 Sound Probe": the Sound Manager calls it makes, as C-callable glue (the C
| kit's crt0.s has none of them): Pascal traps, the result space pushed first, the arguments left to right.
| D2 is kept, as GCC expects; the traps may change it. After the save the first argument is at 8(sp).
	.text
| short probe_getvol(long *level): GetDefaultOutputVolume, Sound Manager 3.0 ($203C $022C $0018 $A800). It
| opens an instance of the output device for a moment (Open, GetInfo 'hvol', Close)
	.globl	probe_getvol
probe_getvol:
	move.l	%d2,-(%sp)
	subq.l	#2,%sp
	move.l	10(%sp),-(%sp)
	move.l	#0x022C0018,%d0
	.short	0xA800
	move.w	(%sp)+,%d0
	ext.l	%d0
	move.l	(%sp)+,%d2
	rts
| short probe_newchan(void **chan): SndNewChannel(VAR chan, sampledSynth (5), initMono ($80), NIL) ($A807)
	.globl	probe_newchan
probe_newchan:
	move.l	%d2,-(%sp)
	subq.l	#2,%sp
	move.l	10(%sp),-(%sp)
	move.w	#5,-(%sp)
	move.l	#0x80,-(%sp)
	clr.l	-(%sp)
	.short	0xA807
	move.w	(%sp)+,%d0
	ext.l	%d0
	move.l	(%sp)+,%d2
	rts
| short probe_docmd(void *chan, void *cmd): SndDoCommand(chan, cmd, noWait FALSE) ($A803)
	.globl	probe_docmd
probe_docmd:
	move.l	%d2,-(%sp)
	subq.l	#2,%sp
	move.l	10(%sp),-(%sp)
	move.l	18(%sp),-(%sp)
	clr.w	-(%sp)
	.short	0xA803
	move.w	(%sp)+,%d0
	ext.l	%d0
	move.l	(%sp)+,%d2
	rts
| short probe_dispose(void *chan): SndDisposeChannel(chan, quietNow FALSE: what is queued plays out) ($A801)
	.globl	probe_dispose
probe_dispose:
	move.l	%d2,-(%sp)
	subq.l	#2,%sp
	move.l	10(%sp),-(%sp)
	clr.w	-(%sp)
	.short	0xA801
	move.w	(%sp)+,%d0
	ext.l	%d0
	move.l	(%sp)+,%d2
	rts
| the status register, for the INFO block's line (written with interrupts masked)
	.globl	probe_get_sr
probe_get_sr:
	moveq	#0,%d0
	move.w	%sr,%d0
	rts
	.globl	probe_set_sr
probe_set_sr:
	move.w	6(%sp),%sr
	rts
| long probe_openclose(long subtype): OpenDefaultComponent('sdev', subtype) ($7021 $A82A), then CloseComponent
| ($7008 $A82A): a second instance of the output device opened and closed while the first plays, as the owner's
| SE showed (Open, GetInfo 'hvol', Close in the middle of MacMAME's sound). The instance, or 0
	.globl	probe_openclose
probe_openclose:
	movem.l	%d2-%d3,-(%sp)
	move.l	12(%sp),%d1
	subq.l	#4,%sp
	move.l	#0x73646576,-(%sp)
	move.l	%d1,-(%sp)
	moveq	#0x21,%d0
	.short	0xA82A
	move.l	(%sp)+,%d3
	beq.s	1f
	subq.l	#2,%sp
	move.l	%d3,-(%sp)
	moveq	#0x08,%d0
	.short	0xA82A
	addq.l	#2,%sp
1:	move.l	%d3,%d0
	movem.l	(%sp)+,%d2-%d3
	rts
