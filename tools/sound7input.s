| Time Manager replacement for the two ASC hardware routines in the
| installed System 7 input driver. See sound7.c. Assemble with GNU binutils:
|   m68k-elf-as -m68020 -o sound7input.o tools/sound7input.s
|   m68k-elf-objcopy -O binary sound7input.o sound7input.bin
|   xxd -i < sound7input.bin > src/sound7input.inc
	.text
	.equ STATE,0x81094820
start:
	tst.l STATE
	bne.s running
	movem.l %d0-%d2/%a0-%a3,-(%sp)
	move.l %a2,STATE             | driver's private storage
	lea task(%pc),%a0
	lea tick(%pc),%a1
	move.l %a1,6(%a0)
	.word 0xa058                 | InsTime
	bsr.s prime
	movem.l (%sp)+,%d0-%d2/%a0-%a3
running:
	rts
	.org 48
tick:
	movem.l %d0-%d2/%a0-%a3,-(%sp)
	.word 0x6100,0               | bsr.w input interrupt; displacement at 54
	tst.l STATE                  | the interrupt can finish the recording
	beq.s done
	bsr.s prime
done:
	movem.l (%sp)+,%d0-%d2/%a0-%a3
	rts
prime:
	lea task(%pc),%a0
	movea.l STATE,%a1
	move.l #-23007,%d0           | 512 samples at 22254.55 Hz in microseconds
	cmpi.l #0x2b7745d1,28(%a1)
	bne.s go
	add.l %d0,%d0                | 11127.27 Hz
go:
	.word 0xa05a                 | PrimeTime
	rts
task:
	.space 24
	.org 136
stop:
	movem.l %d0-%d2/%a0-%a3,-(%sp)
	lea task(%pc),%a0
	.word 0xa059                 | RmvTime
	clr.l STATE
	movem.l (%sp)+,%d0-%d2/%a0-%a3
	rts
