; deinterlaceRows: duplicate each drawn LCD row into the LCD row below it.
;
;   void deinterlaceRows(uint8_t *row0, uint24_t width)
;
; For each of the 120 graphx rows (320 byte stride) starting at row0, copies bytes 0..width-1 to
; bytes 160..160+width-1, the LCD row below in 4bpp mode (see CLAUDE.md). width must be 1..160:
; ldir with bc = 0 would copy 16 MB. row0 plus 119 rows plus 160 + width must stay inside the frame.
;
; Used at startup (displayInit) and for any full-frame copy. Each frame, deinterlaceFrame in fill.S
; does the same per row but skips the rows drawSpans already filled on both LCD rows.
;
; ldir is the cheapest copy on the CE (about 7.7 cycles per byte in CEmu): about 149k cycles for
; the whole 160 byte width.
;
; ABI: arguments at sp+3, sp+6; IX preserved; AF BC DE HL IY clobbered.
; No apostrophes in comments: this file goes through the C preprocessor.

	.assume	ADL = 1

	.section	.text._deinterlaceRows,"ax",@progbits
	.global	_deinterlaceRows
_deinterlaceRows:
	ld	iy, 0
	add	iy, sp
	ld	hl, (iy + 3)		; hl = row start
	ld	a, 120
1:	push	hl
	ld	de, 160
	ex	de, hl
	add	hl, de
	ex	de, hl			; de = row start + 160, hl = row start
	ld	bc, (iy + 6)		; width
	ldir
	pop	hl
	ld	de, 320
	add	hl, de			; next row
	dec	a
	jr	nz, 1b
	ret


; overlayDraw: copies sprites with transparent pixels over a frame (the hearts and hunger, hud.c).
;
;   void overlayDraw(uint8_t *dst, const uint8_t *ops)
;
; ops is a list of entries, each starting skip (bytes to move dst on by), then n:
;   n 1 .. 127: n opaque bytes follow, copied (ldir)
;   n 0: one byte with a transparent pixel follows as and, or: dst = (dst AND and) OR or
;   n 128 .. 255: the end (no skip read after it matters)
; dst moves past every byte written. The builder (hotbarDraw) keeps every byte in the frame.
	.section	.text._overlayDraw,"ax",@progbits
	.global	_overlayDraw
_overlayDraw:
	ld	iy, 0
	add	iy, sp
	ld	de, (iy + 3)
	ld	hl, (iy + 6)
	ld	bc, 0			; b and the upper byte stay 0 (ldir ends with bc 0)
1:	ld	c, (hl)			; skip
	inc	hl
	ex	de, hl
	add	hl, bc
	ex	de, hl
	ld	a, (hl)			; n
	inc	hl
	or	a, a
	jr	z, 2f
	ret	m
	ld	c, a
	ldir
	jr	1b
2:	ld	a, (de)
	and	a, (hl)
	inc	hl
	or	a, (hl)
	inc	hl
	ld	(de), a
	inc	de
	jr	1b

; void glyphBits(uint8_t *dst, const uint8_t *bits, uint8_t h, uint8_t colour)
; The set bits (MSB left) of h row bytes (h at least 1) as colour bytes from dst on, rows 320 bytes
; apart: a glyph of draw.c, on the screen, scale 1. About 8 cycles a column up to the last set bit
	.section	.text._glyphBits,"ax",@progbits
	.global	_glyphBits
_glyphBits:
	ld	iy, 0
	add	iy, sp
	ld	hl, (iy + 3)
	ld	b, (iy + 9)
	ld	c, (iy + 12)
	ld	iy, (iy + 6)
	ld	de, 320
.Lg_row:
	push	hl
	ld	a, (iy)
	inc	iy
	or	a, a
	jr	z, .Lg_next
.Lg_bit:
	add	a, a			; carry: this column is set, zero: no more set
	jr	nc, .Lg_skip
	ld	(hl), c
.Lg_skip:
	inc	hl			; keeps the flags
	jr	nz, .Lg_bit
.Lg_next:
	pop	hl
	add	hl, de
	djnz	.Lg_row
	ret
