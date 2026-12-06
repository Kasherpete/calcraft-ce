; unsigned probe(const uint8_t *base, unsigned step, unsigned n, unsigned reps)
; reps times: n calls of a ret at base, base + step, base + 2 step ... (the code there is 0xC9)
	.assume	adl = 1
	.section	.text,"ax",@progbits
	.global	_probe
_probe:
	push	ix
	ld	iy, 0
	add	iy, sp
	ld	ix, (iy + 15)
.Lrep:
	ld	hl, (iy + 6)
	ld	bc, (iy + 12)
.Lcall:
	push	bc
	push	hl
	ld	de, .Lback
	push	de
	jp	(hl)
.Lback:
	pop	hl
	pop	bc
	ld	de, (iy + 9)
	add	hl, de
	dec	bc
	ld	a, b
	or	a, c
	jr	nz, .Lcall
	dec	ix
	lea	hl, ix + 0
	ld	de, 0
	or	a, a
	sbc	hl, de
	jr	nz, .Lrep
	pop	ix
	ret
