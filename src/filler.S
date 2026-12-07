; fillerRowAt: one logical row of a filler frame (filler.c turnFrame): its source rows from the
; pair inputs in filler_row (filler.h filler_row_t: the offsets below), then remapped column by
; column by a row program of utils/gen_filler.py (filler_tables.h: its docstring is the format)
; into the even LCD row, moving 2 source rows at the columns the vertical scale says, then copied to
; the odd row.
;
;   void fillerRowAt(uint8_t *dst, uint8_t y, int8_t sign)
;
; Row y shows source rows y + 2 sign J, J running j0 .. j1 along the row, clamped to lo .. hi (the
; rows it may read: filler_lim, filler.c): it starts at J = clamp(j0), and steps clamp(j0) .. clamp(j1) - 1 each move
; 2 rows at column inv[bits 8-15 of t] (inv 256-aligned; columns never decrease and lie above L),
; t = t0 + (J - j0) step. The program writes exactly 160 bytes, has at least one op and no len of
; 0 (gen_filler.py checks): ldir with bc = 0 would copy 16 MB. dst and the frame differ. Uses AF'
; (the count of ops) and BC' DE' HL' (inv, step, t): the game runs with interrupts disabled.
;
; ABI: arguments at sp+3, sp+6, sp+9; IX preserved; AF BC DE HL IY clobbered.
; No apostrophes in comments: this file goes through the C preprocessor.

	.assume	ADL = 1

#define R_DST	3	/* the destination row */
#define R_SRC	6	/* the source row: moves with the steps */
#define R_PROG	9
#define R_INV	12
#define R_T	15	/* the threshold of the next step, in 1/256, biased */
#define R_STEP	18
#define R_N	21	/* steps left */
#define R_X	22	/* the column of the last step */
#define R_REST	23	/* the rest of a split op; J at the start, before */
#define R_DELTA	24	/* the source row change of a step */
#define R_J0	27	/* j0 + 128 */
#define R_J1	30	/* j1 + 128 */
#define R_T0	33
#define R_FRAME	36	/* the source frame */

; the next step: a = its column minus the last one (z if 0), t advanced. Changes b
.macro NEXT
	exx
	ld	c, h			; bits 8-15 of t
	ld	a, (bc)			; the column
	add	hl, de
	exx
	ld	b, a
	sub	a, (iy + R_X)
	ld	(iy + R_X), b
.endm

; a clamped to d .. e (unsigned bytes, d <= e)
.macro CLAMP
	cp	a, d
	jr	nc, 1f
	ld	a, d
1:	cp	a, e
	jr	c, 2f
	ld	a, e
2:
.endm

	.section	.text._fillerRowAt,"ax",@progbits
	.global	_fillerRowAt
_fillerRowAt:
	ld	iy, 0
	add	iy, sp
	push	ix
	ld	hl, (iy + 3)
	ld	c, (iy + 6)		; y
	ld	b, (iy + 9)		; sign
	ld	iy, _filler_row
	ld	(iy + R_DST), hl

	; lo = -(rows above / 2), hi = rows below / 2, in J for the sign, + 128
	ld	l, c
	ld	h, 2
	mlt	hl
	ld	de, _filler_lim	; {rows above / 2, rows below / 2} that may be read
	add	hl, de
	ld	d, (hl)
	inc	hl
	ld	e, (hl)
	bit	7, b
	jr	z, .Lsign_up
	ld	a, d
	ld	d, e
	ld	e, a
.Lsign_up:
	ld	a, 128
	sub	a, d
	ld	d, a			; lo
	ld	a, 128
	add	a, e
	ld	e, a			; hi
	ld	a, (iy + R_J0)
	CLAMP
	ld	(iy + R_REST), a	; J at the start
	ld	h, a
	ld	a, (iy + R_J1)
	CLAMP
	sub	a, h
	ld	(iy + R_N), a

	; t of the first step: t0 advanced by the steps clamped off
	ld	a, h
	sub	a, (iy + R_J0)
	ld	hl, (iy + R_T0)
	jr	z, .Lt_done
	jr	c, .Lt_done			; j0 above hi: no steps
	ld	de, (iy + R_STEP)
.Lt_adv:
	add	hl, de
	dec	a
	jr	nz, .Lt_adv
.Lt_done:
	ld	(iy + R_T), hl

	; the source row y + 2 sign J (inside the frame: J is clamped)
	ld	a, (iy + R_REST)
	sub	a, 128
	add	a, a
	bit	7, b
	jr	z, .Lrow_up
	neg
.Lrow_up:	add	a, c
	ld	l, a
	ld	h, 3
	mlt	hl
	ld	de, _filler_row_off
	add	hl, de
	ld	hl, (hl)
	ld	de, (iy + R_FRAME)
	add	hl, de
	ld	(iy + R_SRC), hl
	ld	hl, 640
	bit	7, b
	jr	z, .Ldelta_up
	ld	hl, -640
.Ldelta_up:	ld	(iy + R_DELTA), hl

	; the row
	ld	de, (iy + R_DST)
	ld	hl, (iy + R_SRC)
	ld	ix, (iy + R_PROG)
	exx
	ld	bc, (iy + R_INV)	; c is the index
	ld	de, (iy + R_STEP)
	ld	hl, (iy + R_T)
	exx
	ld	bc, 0
	ld	c, (ix + 0)		; L: source column 0, repeated
	ld	a, c
	ld	(iy + R_X), a		; the steps are counted from column L
	or	a, a
	jr	z, .Lops
	ld	a, (hl)
	call	.Lfill			; leaves bc = 0
.Lops:
	ld	a, (ix + 1)		; n ops, kept in A'
	ex	af, af'
	lea	ix, ix + 3
	ld	a, (iy + R_N)
	or	a, a
	ld	a, 255			; columns to the next step: none
	jr	z, .Lop
	NEXT
	ld	b, 0
.Lop:					; bc = 0 here
	ld	hl, (iy + R_SRC)
	ld	c, (ix + 0)		; s
	add	hl, bc
	ld	c, (ix + 1)		; len
	lea	ix, ix + 2
.Lcopy:
	sub	a, c
	jr	c, .Lsplit		; a step inside this op
	ldir				; leaves bc = 0
	ex	af, af'
	dec	a
	jr	z, .Ldone
	ex	af, af'
	jr	.Lop
.Lsplit:
	add	a, c			; the columns before the step (0 .. len - 1)
	ld	b, a
	ld	a, c
	sub	a, b
	ld	(iy + R_REST), a	; the rest, after it
	ld	c, b
	ld	b, 0
	ld	a, c
	or	a, a
	jr	z, .Lstep
	ldir
.Lstep:
	push	de
	ld	de, (iy + R_DELTA)	; the next source row
	add	hl, de
	push	hl
	ld	hl, (iy + R_SRC)
	add	hl, de
	ld	(iy + R_SRC), hl
	pop	hl
	pop	de
	ld	a, 255
	dec	(iy + R_N)
	jr	z, .Lrest
	NEXT
	jr	z, .Lstep		; another step at the same column
.Lrest:
	ld	bc, 0
	ld	c, (iy + R_REST)
	jr	.Lcopy
.Ldone:
	ld	ix, (iy + R_PROG)
	ld	c, (ix + 2)		; R: the last byte, repeated (bc = 0)
	ld	a, c
	or	a, a
	jr	z, .Lodd
	dec	de
	ld	a, (de)
	inc	de
	call	.Lfill
.Lodd:
	ld	hl, (iy + R_DST)	; the even row to the odd one: de = row + 160
	ld	bc, 160
	ldir
	pop	ix
	ret

; a written bc times (1 .. 255) at de on; leaves bc = 0; hl clobbered
.Lfill:
	ld	(de), a
	inc	de
	dec	c
	ret	z
	push	de
	pop	hl
	dec	hl			; ldir one byte behind: repeats it
	ldir
	ret

	.extern	_filler_row
	.extern	_filler_lim
	.extern	_filler_row_off
