; particleRects: the BOX_RECTs of a particle burst (scene.c, particleDraw).
;
;   uint8_t particleRects(projected_box_t *out, const particle_t *p, uint8_t n)
;
; Every particle lies at the depth of the burst anchor, so its screen offset is its offset (the
; 1/SUB part of its x and y, bytes 1 .. 2: int16) times pr_s (pixels per 256 1/SUB units) / 256:
; two mlt, no projection. Rect [sx - half, sx - half + w) x [sy - w, sy), sx = pr_sx + x offset,
; sy = pr_sy + y offset, clipped to the viewport (fill.S .Lrect assumes a column in it) and dropped
; if empty. Face pr_face, or the particle face byte when 0; material pr_mat. Returns how many.
; ABI: arguments at sp+3 .. sp+9; IX preserved; AF BC DE HL IY clobbered.

#include "engine.h"

#define P_X	0
#define P_Y	3
#define P_VX	6
#define P_VY	7
#define P_FACE	8
#define PART_SIDE	12288
#define P_SIZE	16

#if VIEW_X0 != 0
#error "particleRects clips columns at 0"
#endif

	.assume	ADL = 1
	.section	.text._particleRects,"ax",@progbits
	.global	_particleRects
	.type	_particleRects,@function
_particleRects:
	ld	iy, 0
	add	iy, sp
	ld	a, (iy + 9)
	ld	(.Ln), a
	ld	hl, (iy + 6)
	ld	(.Lp), hl
	ld	iy, (iy + 3)
	xor	a, a
	ld	(.Lk), a
.Lloop:
	ld	hl, (.Lp)
	inc	hl			; x, bytes 1 .. 2
	call	.Lscale
	ld	de, (_pr_sx)
	add	hl, de
	ld	de, (_pr_half)
	or	a, a
	sbc	hl, de
	ld	(.Lrl), hl		; l = sx - half
	ld	de, (_pr_w)
	add	hl, de
	ld	(.Lrr), hl		; r = l + w
	ld	hl, (.Lp)
	ld	de, P_Y + 1
	add	hl, de
	call	.Lscale
	ld	de, (_pr_sy)
	add	hl, de
	ld	(.Lrb), hl		; b = sy
	ld	de, (_pr_w)
	or	a, a
	sbc	hl, de
	ld	(.Lrt), hl		; t = b - w
	ld	hl, (.Lp)
	ld	de, P_FACE
	add	hl, de
	ld	a, (_pr_face)
	or	a, a
	jr	nz, 1f
	ld	a, (hl)
1:	ld	(.Lface), a
	call	.Lclip
	ld	hl, (.Lp)
	ld	de, P_SIZE
	add	hl, de
	ld	(.Lp), hl
	ld	hl, .Ln
	dec	(hl)
	jr	nz, .Lloop
	ld	a, (.Lk)
	ret

; hl = the int16 at (hl) times pr_s / 256, signed (rounded towards 0)
.Lscale:
	ld	e, (hl)
	inc	hl
	ld	d, (hl)
	ld	a, d
	or	a, a
	push	af			; its sign
	jp	p, 1f
	xor	a, a
	sub	a, e
	ld	e, a
	ld	a, 0
	sbc	a, d
	ld	d, a			; de = |v|
1:	ld	a, (_pr_s)
	ld	b, e
	ld	c, a
	mlt	bc			; b = (lo s) >> 8
	ld	e, a
	mlt	de			; de = hi s (upper byte cleared)
	or	a, a
	sbc	hl, hl
	ld	l, b
	add	hl, de
	pop	af
	ret	p
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de
	ret

; the rect .Lrl .Lrr .Lrt .Lrb clipped, written at iy and counted if anything is left
.Lclip:
	ld	hl, (.Lrt)
	call	.Lmax0
	ld	(.Lrt), hl
	ex	de, hl
	ld	hl, (.Lrb)
	ld	bc, VIEW_H
	call	.Lmin
	or	a, a
	sbc	hl, de
	ret	z
	ret	m			; t >= b
	add	hl, de
	ld	(.Lrb), hl
	ld	hl, (.Lrl)
	call	.Lmax0
	ex	de, hl
	ld	hl, (.Lrr)
	ld	bc, VIEW_X1
	call	.Lmin
	or	a, a
	sbc	hl, de
	ret	z
	ret	m			; l >= r
	add	hl, de
	ld	(iy + PB_V), de
	ld	(iy + PB_V + 3), hl
	ld	hl, (.Lrt)
	ld	(iy + PB_V + 6), hl
	ld	hl, (.Lrb)
	ld	(iy + PB_V + 9), hl
	ld	(iy + PB_KIND), BOX_RECT
	ld	a, (.Lface)
	ld	(iy + PB_FACES), a
	ld	a, (_pr_mat)
	ld	(iy + PB_MAT), a
	lea	iy, iy + PB_SIZE
	ld	hl, .Lk
	inc	(hl)
	ret

; hl = max(hl, 0), signed
.Lmax0:
	push	hl
	add	hl, hl
	pop	hl
	ret	nc
	or	a, a
	sbc	hl, hl
	ret

; hl = min(hl, bc), signed (both well inside 24 bits)
.Lmin:
	or	a, a
	sbc	hl, bc
	jp	m, 1f
	push	bc
	pop	hl
	ret
1:	add	hl, bc
	ret


; particleStep: one frame of a burst (scene.c, particleUpdate).
;
;   void particleStep(particle_t *p, uint8_t n)
;
; x += vx pr_t, y += vy pr_t (signed byte times byte: mlt), x kept within PART_SIDE (48 1/SUB
; units) of the anchor: inside its cell. pr_kind 1, crumbs: vy += pr_fall (saturated at 127) and on
; reaching the floor (y >= 0) they stop there. 3, a blast: no limits at all. Else smoke: y kept at or below pr_top (y down).
	.section	.text._particleStep,"ax",@progbits
	.global	_particleStep
	.type	_particleStep,@function
_particleStep:
	ld	iy, 0
	add	iy, sp
	ld	b, (iy + 6)
	ld	iy, (iy + 3)
.Ls_loop:
	push	bc
	ld	a, (_pr_kind)
	cp	a, 3
	jr	nz, .Ls_other
	ld	a, (iy + P_VX)		; a blast: free flight, no limits
	call	.Lvt
	ld	de, (iy + P_X)
	add	hl, de
	ld	(iy + P_X), hl
	ld	a, (iy + P_VY)
	call	.Lvt
	ld	de, (iy + P_Y)
	add	hl, de
	jp	.Ls_y
.Ls_other:
	ld	a, (iy + P_VX)
	call	.Lvt
	ld	de, (iy + P_X)
	add	hl, de
	ld	de, PART_SIDE
	or	a, a
	sbc	hl, de
	jp	m, 1f
	or	a, a
	sbc	hl, hl			; past it: PART_SIDE
1:	add	hl, de
	ld	de, -PART_SIDE
	or	a, a
	sbc	hl, de
	jp	p, 2f
	or	a, a
	sbc	hl, hl			; past it: -PART_SIDE
2:	add	hl, de
	ld	(iy + P_X), hl
	ld	a, (iy + P_VY)
	call	.Lvt
	ld	de, (iy + P_Y)
	add	hl, de
	ld	a, (_pr_kind)
	dec	a
	jr	nz, .Ls_smoke
	ld	c, (iy + P_VY)
	ld	a, (_pr_fall)
	add	a, c
	jp	po, 3f
	ld	a, 127			; overflow: saturate
3:	ld	(iy + P_VY), a
	push	hl
	add	hl, hl
	pop	hl
	jr	c, .Ls_y		; above the floor
	or	a, a
	sbc	hl, hl			; on it: stays
	ld	(iy + P_VX), l
	ld	(iy + P_VY), l
	jr	.Ls_y
.Ls_smoke:
	ld	de, (_pr_top)
	or	a, a
	sbc	hl, de
	jp	p, 4f			; at or below the top
	or	a, a
	sbc	hl, hl
	ld	(iy + P_VY), l
4:	add	hl, de
.Ls_y:
	ld	(iy + P_Y), hl
	lea	iy, iy + P_SIZE
	pop	bc
	dec	b
	jp	nz, .Ls_loop
	ret

; hl = a (signed) times pr_t, 24 bits
.Lvt:
	or	a, a
	push	af
	jp	p, 1f
	neg
1:	ld	h, a
	ld	a, (_pr_t)
	ld	l, a
	mlt	hl
	pop	af
	ret	p
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de
	ret

	.section	.bss._particleRects,"aw",@nobits
.Lp:	.ds	3
.Lrl:	.ds	3
.Lrr:	.ds	3
.Lrt:	.ds	3
.Lrb:	.ds	3
.Ln:	.ds	1
.Lk:	.ds	1
.Lface:	.ds	1

	.extern	_pr_sx
	.extern	_pr_sy
	.extern	_pr_s
	.extern	_pr_w
	.extern	_pr_half
	.extern	_pr_face
	.extern	_pr_mat
	.extern	_pr_t
	.extern	_pr_fall
	.extern	_pr_kind
	.extern	_pr_top
