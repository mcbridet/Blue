| Blue Audio: a Sound Manager 3 output component ('sdev', 'awgc').
| Assemble with GNU binutils for m68k-elf, with no relocations:
|   m68k-elf-as -m68020 -o sound7.o tools/sound7.s
|   m68k-elf-objcopy -O binary sound7.o sound7.bin
|   xxd -i < sound7.bin > src/sound7.inc
| The Component Manager passes a ComponentParameters pointer at 12(a6),
| storage at 8(a6), and space for a long result at 16(a6). All instances
| share the output device, its mixer and one Time Manager task.
	.text
	.equ INFO,    0x81094800
	.equ GLOBALS, 0x81094804
	.equ PCM,     0x81094808
	.equ ID,      0x8109480c
	.equ SOURCE,  0x81094810
	.equ MIX,     0x81094814
	.equ BUFFER,  0x81094818
	.equ RESUME,  0x8109481c
	.equ MIXER,24                 | after TMTask
	.equ STREAM,28
	.equ OPENS,32
	.equ ARMED,34
entry:
	link %a6,#0
	movem.l %d3/%a3-%a4,-(%sp)
	movea.l 12(%a6),%a3
	move.l ID,%d0
	cmpi.l #0x426c7537,%d0       | 'Blu7' only in System 7 mode
	bne bad
	movea.l GLOBALS,%a4
	move.w 2(%a3),%d3
	cmpi.w #-1,%d3
	beq open
	cmpi.w #-2,%d3
	beq close
	cmpi.w #-3,%d3
	beq can
	cmpi.w #-4,%d3
	beq version
	cmpi.w #-5,%d3
	beq ok
	move.l %a4,%d0
	beq bad
	cmpi.w #1,%d3
	beq init
	cmpi.w #3,%d3
	beq getsource
	cmpi.w #0x103,%d3
	beq getinfo
	cmpi.w #0x104,%d3
	beq info
delegate:
	tst.l MIXER(%a4)
	beq fallback
	subq.l #4,%sp
	move.l %a3,-(%sp)
	move.l MIXER(%a4),-(%sp)
	moveq #36,%d0                 | DelegateComponentCall
	.word 0xa82a
	move.l (%sp)+,%d0
	bra exit
open:
	move.l %a4,%d0
	bne already
	moveq #36,%d0
	.word 0xa71e                  | NewPtrSysClear
	move.l %a0,GLOBALS
	movea.l %a0,%a4
	move.l %a4,%d0
	beq nomem
already:
	addq.w #1,OPENS(%a4)
	bra ok
close:
	move.l %a4,%d0
	beq ok
	subq.w #1,OPENS(%a4)
	bne ok
	tst.w ARMED(%a4)
	beq noclock
	movea.l %a4,%a0
	.word 0xa059                  | RmvTime
noclock:
	tst.l MIXER(%a4)
	beq dispose
	subq.l #2,%sp
	move.l MIXER(%a4),-(%sp)
	move.l #0x02180018,%d0        | CloseMixerSoundComponent
	.word 0xa800
	addq.l #2,%sp
dispose:
	clr.l GLOBALS
	movea.l %a4,%a0
	.word 0xa01f                  | DisposePtr
	bra ok
can:
	move.w 4(%a3),%d0
	addq.w #5,%d0
	cmpi.w #4,%d0
	bls yes
	cmpi.w #6,%d0
	beq yes
	cmpi.w #8,%d0
	beq yes
	subi.w #0x106,%d0
	cmpi.w #7,%d0
	bhi ok
yes:
	moveq #1,%d0
	bra exit
version:
	move.l #0x30003,%d0
	bra exit
init:
	tst.w ARMED(%a4)
	bne ok
	subq.l #2,%sp
	pea fmt(%pc)
	clr.l -(%sp)
	pea MIXER(%a4)
	move.l #0x06140018,%d0        | OpenMixerSoundComponent
	.word 0xa800
	move.w (%sp)+,%d0
	beq clock
	clr.l MIXER(%a4)             | no 'mixr' on the 7.1.2 installation
clock:
	lea tick(%pc),%a0
	move.l %a0,6(%a4)
	movea.l %a4,%a0
	.word 0xa058                  | InsTime
	move.w #1,ARMED(%a4)
	bsr prime
	bra ok
fallback:
	move.l %a3,SOURCE
	move.l SOURCE,%d0
	bra exit
getsource:
	movea.l 4(%a3),%a0
	move.l MIXER(%a4),(%a0)
	bra ok
getinfo:
| Sound Out disposes the handle in each SoundInfoList. Each call must
| return a fresh handle, even when there is only one supported value.
	move.l 8(%a3),%d0
	moveq #2,%d1
	cmpi.l #0x63686176,%d0        | chav
	beq list
	moveq #16,%d1
	cmpi.l #0x73736176,%d0        | ssav
	beq list
	cmpi.l #0x73726176,%d0        | srav
	bne info
	move.l #0xac440000,%d1
list:
	move.l %d1,%d3
	moveq #4,%d0
	.word 0xa122                  | NewHandle
	movea.l 4(%a3),%a1
	clr.w (%a1)
	move.l %a0,2(%a1)
	move.l %a0,%d0
	beq nomem
	move.w #1,(%a1)
	movea.l (%a0),%a0
	tst.l %d3
	bmi rate
	move.w %d3,(%a0)
	bra ok
rate:
	move.l %d3,(%a0)
	bra ok
info:
	move.l %a3,INFO
	move.l INFO,%d0
	cmpi.l #0x80008002,%d0
	beq delegate
	bra exit
bad:
	move.l #0x80008002,%d0        | badComponentSelector
	bra exit
nomem:
	moveq #-108,%d0
	bra exit
ok:
	moveq #0,%d0
exit:
	move.l %d0,16(%a6)
	movem.l (%sp)+,%d3/%a3-%a4
	unlk %a6
	rtd #8
prime:
	movea.l %a4,%a0
	move.l #-11610,%d0            | 512 frames at 44100 Hz, in microseconds
	.word 0xa05a                  | PrimeTime
	rts
tick:
	movem.l %d0-%d3/%a0-%a4,-(%sp)
	movea.l %a1,%a4
	tst.l MIXER(%a4)
	beq raw
	clr.l STREAM(%a4)
	subq.l #4,%sp
	move.l MIXER(%a4),-(%sp)
	pea STREAM(%a4)
	move.l #0x00040004,-(%sp)     | SoundComponentGetSourceData
	moveq #0,%d0
	.word 0xa82a
	tst.l (%sp)+
	bne again
	move.l STREAM(%a4),PCM
	bra again
raw:
| Blue has mixed a block. Finish each exhausted SoundParamBlock on the
| guest side. The callback can return another block in the same slot.
	move.l %a4,MIX
next:
	move.l MIX,%d3
	beq again
	move.l BUFFER,STREAM(%a4)
	movea.l STREAM(%a4),%a0
	movea.l 48(%a0),%a0            | moreRtn (e.g. Simple Beep's synthesizer)
	move.l %a0,%d0
	beq finish
	clr.w -(%sp)
	pea STREAM(%a4)
	jsr (%a0)
	tst.b (%sp)+
	bne resume
finish:
	movea.l BUFFER,%a0
	movea.l 52(%a0),%a0
	move.l %a0,%d0
	beq next
	clr.w -(%sp)
	pea STREAM(%a4)
	jsr (%a0)
	tst.b (%sp)+
	beq next
resume:
	move.l STREAM(%a4),BUFFER
	move.l %d3,RESUME
	bra next
again:
	cmpa.l GLOBALS,%a4
	bne done
	bsr prime
done:
	movem.l (%sp)+,%d0-%d3/%a0-%a4
	rts
fmt:
	.long 0,0x74776f73,0x00020010,0xac440000,512,0,0
