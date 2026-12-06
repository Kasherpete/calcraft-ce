; void spanRun(const uint8_t *entry, uint8_t *dst, unsigned reps)
; reps times: hl = dst, then a jump to entry; the code there ends in ret (as the span writer does)
	.assume	adl = 1
	.section	.text,"ax",@progbits
	.global	_spanRun
_spanRun:
	push	ix
	ld	iy, 0
	add	iy, sp
	ld	ix, (iy + 6)
	ld	bc, (iy + 12)
	ld	iy, (iy + 9)
.Lloop:
	ld	hl, .Lback
	push	hl
	lea	hl, iy + 0
	jp	(ix)
.Lback:
	dec	bc
	ld	a, b
	or	a, c
	jr	nz, .Lloop
	pop	ix
	ret
