; groundQuads: one parallelogram on the ground (scene.c: a diamond of lamp light, or a rectangle of
; shadow), clipped, projected and written as quads for fill.S.
;
;   uint8_t groundQuads(int24_t cx, int24_t cz, int24_t ux, int24_t uz, int24_t vx, int24_t vz,
;                       projected_box_t *out, uint8_t mat)
;
; In camera space (1/SUB units, not x3) it has its centre c at (cx, cz) and the corners c + u,
; c + v, c - u, c - v: the clockwise order of a top face (a diamond: +z, +x, -z, -x in the world).
; u and v are at most 960 per coordinate. It is clipped (Sutherland-Hodgman) by the planes
; its corners are outside of, plane k inside when f >= 0:
;   0: z - ground_zn    1: ground_zf - z    2: 16 z + x    3: 16 z - x
; Which planes its corners are outside of comes from the centre and a radius per plane (the
; corners are the centre plus offsets in +- pairs), r the largest of |ux| |uz| |vx| |vz|: r for
; planes 0 and 1 and 17 r for 2 and 3 are bounds, which at worst clips a diamond that needs none
; (the same points come out) or clips one wholly outside to nothing. A diamond wholly outside one
; plane is dropped. A crossing point is a + trunc((b - a) t / 128) per coordinate, a the inside
; end, t = floor(128 fa / (fa - fb)) (0 .. 127, by 7 steps of division): within the edge x and z
; range and inside the plane. The points all lie in the parallelogram, so an
; edge spans at most 1920 per coordinate and |fa - fb| at most 17 times that (no overflow below).
; Then each point is projected through the log tables (x = CENTRE_X +- 64 |x| / z,
; y = cam_horizon + 64 h / z, ground_lh = logTable of h): |x| <= 16 z and z <= ground_zf keep every
; index in range. z is under 0F00h (the far plane); |x| (up to 65535) is halved while 0F00h or
; more. The polygon is written to out[] as a fan of quads 0, j, j + 1, j + 2 (the last repeated for a triangle): top faces of GEN
; boxes, corners 2, 3, 1, 0 in that order (only their top y is read). Returns the number (0 .. 3).
; No vertex fix-up: y only grows as z falls, and z rises and falls once around the polygon
; (clipping keeps that), so each side runs down from the top vertex as fill.S needs.
;
; ABI: arguments at sp+3 ...; IX preserved (the frame pointer here); AF BC DE HL IY clobbered.
; No apostrophes in comments: this file goes through the C preprocessor.

#include "engine.h"

#define POLY_MAX	8		/* a quad clipped by 4 planes */
#define VSZ		6		/* a point: x, z (then screen x, y) */

#if LOG_TABLE_LEN < 0x0F00 || TABLE_LOG_STEPS != 128 || GRID_RANGE * SUB >= 0x0F00
#error "ground.S: logTable halving"
#endif

	.assume	ADL = 1

; plane k with centre value hl and radius de: every corner outside (hl + de < 0): dropped; some
; (hl - de < 0): bit k of c
.macro	TEST k
	or	a, a
	adc	hl, de
	jp	m, .Lnone
	or	a, a
	sbc	hl, de
	or	a, a
	sbc	hl, de
	jp	p, .Ltest\@
	set	\k, c
.Ltest\@:
.endm

; .Lclip: f (hl) of point iy into (ix), its sign ORed into c, to the next point
.macro	FSTORE
	ld	(ix + 0), hl
	ld	a, (ix + 2)
	or	a, c
	ld	c, a
	lea	iy, iy + VSZ
	lea	ix, ix + 3
.endm

; hl = (hl T) >> 8, hl < 2^16, c = T: by bytes. Clobbers a, de
.macro	MULT
	ld	d, l
	ld	e, c
	mlt	de
	ld	l, c
	mlt	hl
	ld	a, d
	add	a, l
	ld	l, a
	jr	nc, .Lmult\@
	inc	h
.Lmult\@:
.endm

; the point at hl into corner d of the box at iy (v[d] its x, v[4 + d] its y); hl to the next point
.macro	CORNER d
	ld	de, (hl)
	ld	(iy + PB_V + 3 * \d), de
	inc	hl
	inc	hl
	inc	hl
	ld	de, (hl)
	ld	(iy + PB_V + 12 + 3 * \d), de
	inc	hl
	inc	hl
	inc	hl
.endm


	.section	.text._groundEntry,"ax",@progbits
	.global	_groundQuads
	.type	_groundQuads,@function
_groundQuads:			; the body runs from flash (flashcode.c)
	ld	hl, (_ground_entry)
	jp	(hl)

	.section	.text._groundQuads,"ax",@progbits
	.global	_groundBody, _groundBodyEnd
_groundBody:
	push	ix
	ld	ix, 0
	add	ix, sp			; cx +6, cz +9, ux +12, uz +15, vx +18, vz +21, out +24, mat +27

	; ---- the corners into .Lva ----
	ld	iy, .Lva
	ld	hl, (ix + 6)
	ld	de, (ix + 12)
	add	hl, de
	ld	(iy + 0), hl
	ld	hl, (ix + 9)
	ld	de, (ix + 15)
	add	hl, de
	ld	(iy + 3), hl
	ld	hl, (ix + 6)
	ld	de, (ix + 18)
	add	hl, de
	ld	(iy + 6), hl
	ld	hl, (ix + 9)
	ld	de, (ix + 21)
	add	hl, de
	ld	(iy + 9), hl
	ld	hl, (ix + 6)
	ld	de, (ix + 12)
	or	a, a
	sbc	hl, de
	ld	(iy + 12), hl
	ld	hl, (ix + 9)
	ld	de, (ix + 15)
	or	a, a
	sbc	hl, de
	ld	(iy + 15), hl
	ld	hl, (ix + 6)
	ld	de, (ix + 18)
	or	a, a
	sbc	hl, de
	ld	(iy + 18), hl
	ld	hl, (ix + 9)
	ld	de, (ix + 21)
	or	a, a
	sbc	hl, de
	ld	(iy + 21), hl

	; ---- the planes some corner is outside of (bit k) into c; none inside one: dropped ----
	ld	hl, (ix + 12)
	call	.Labs
	ex	de, hl
	ld	hl, (ix + 15)
	call	.Lmax
	ld	hl, (ix + 18)
	call	.Lmax
	ld	hl, (ix + 21)
	call	.Lmax
	ld	(.Lra), de		; the largest of |ux| |uz| |vx| |vz|
	ld	c, 0
	ld	hl, (ix + 9)
	ld	de, (_ground_zn)
	or	a, a
	sbc	hl, de
	ld	de, (.Lra)
	TEST	0			; cz - zn
	ld	hl, (_ground_zf)
	ld	de, (ix + 9)
	or	a, a
	sbc	hl, de
	ld	de, (.Lra)
	TEST	1			; zf - cz
	ld	hl, (.Lra)
	push	hl
	pop	de
	add	hl, hl
	add	hl, hl
	add	hl, hl
	add	hl, hl
	add	hl, de
	ld	(.Lrr), hl		; 17 times that
	ld	hl, (ix + 9)
	add	hl, hl
	add	hl, hl
	add	hl, hl
	add	hl, hl
	ld	(.Ltmp), hl		; 16 cz
	ld	de, (ix + 6)
	add	hl, de
	ld	de, (.Lrr)
	TEST	2			; 16 cz + cx
	ld	hl, (.Ltmp)
	ld	de, (ix + 6)
	or	a, a
	sbc	hl, de
	ld	de, (.Lrr)
	TEST	3			; 16 cz - cx
	ld	hl, (ix + 24)
	ld	(.Lbox), hl
	ld	a, (ix + 27)
	ld	(.Lmat), a		; IX free from here (pop ix restores it)
	ld	hl, .Lva
	ld	(.Lsrc), hl
	ld	a, 4
	ld	(.Ln), a
	ld	a, c
	or	a, a
	jr	z, .Lproject
	ld	(.Lany), a

	; ---- clipped by those planes, .Lsrc <-> .Ldst ----
	ld	hl, .Lvb
	ld	(.Ldst), hl
	xor	a, a
	ld	(.Lk), a
.Lplanes:
	ld	hl, .Lany
	srl	(hl)
	jr	nc, .Lplane_next
	call	.Lclip
	jr	z, .Lplane_next		; every point inside after all: unchanged
	ld	a, (.Lm)
	ld	(.Ln), a
	cp	a, 3
	jp	c, .Lnone
	ld	hl, (.Lsrc)
	ld	de, (.Ldst)
	ld	(.Lsrc), de
	ld	(.Ldst), hl
.Lplane_next:
	ld	hl, .Lk
	inc	(hl)
	ld	a, (hl)
	cp	a, 4
	jr	c, .Lplanes

	; ---- projected in place: x into screen x, z into screen y ----
.Lproject:
	ld	iy, (.Lsrc)
	ld	a, (.Ln)
	ld	(.Lcnt), a
.Lproj:
	ld	hl, (iy + 3)		; z: NEAR_PLANE .. the far plane, inside logTable
	push	hl
	pop	de
	add	hl, hl
	add	hl, de
	ld	de, _logTable
	add	hl, de
	ld	hl, (hl)
	ld	(.Llz), hl
	ex	de, hl
	ld	hl, (_ground_lh)
	or	a, a
	sbc	hl, de
	ld	de, _expTable - 3 * EXP_TABLE_MIN
	add	hl, de
	ld	hl, (hl)
	ld	de, (_cam_horizon)
	add	hl, de
	ld	(iy + 3), hl
	ld	hl, (iy + 0)
	add	hl, hl			; carry: x < 0
	ld	hl, (iy + 0)
	jr	nc, 1f
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de			; -x
1:	call	.Llog
	ld	de, (.Llz)
	or	a, a
	sbc	hl, de
	ld	de, _expTable - 3 * EXP_TABLE_MIN
	add	hl, de
	ld	hl, (hl)			; 64 |x| / z
	ex	de, hl
	ld	hl, (iy + 0)
	add	hl, hl
	ld	hl, CENTRE_X
	jr	c, 2f
	add	hl, de
	jr	3f
2:	or	a, a
	sbc	hl, de
3:	ld	(iy + 0), hl
	lea	iy, iy + VSZ
	ld	hl, .Lcnt
	dec	(hl)
	jr	nz, .Lproj

	; ---- the fan: quads 0, j, j + 1, e (e = j + 2, or j + 1 for the last triangle). b = the
	; points from j on, c = quads, .Lpj = point j ----
	ld	iy, (.Lbox)		; out
	ld	hl, (.Lsrc)
	ld	de, VSZ
	add	hl, de
	ld	(.Lpj), hl
	ld	a, (.Ln)
	dec	a
	ld	b, a
	ld	c, 0
.Lfan:
	ld	a, b
	cp	a, 2
	jr	c, .Ldone
	ld	(iy + PB_KIND), BOX_GEN
	ld	(iy + PB_FACES), FACE_TOP
	ld	a, (.Lmat)
	ld	(iy + PB_MAT), a
	ld	hl, (.Lsrc)
	CORNER	2			; point 0
	ld	hl, (.Lpj)
	CORNER	3			; point j
	CORNER	1			; point j + 1
	ld	(.Lpj), hl		; point j + 2: the next j
	ld	a, b
	cp	a, 3
	jr	nc, 1f
	ld	de, -VSZ
	add	hl, de			; a triangle: j + 1 again
1:	CORNER	0
	lea	iy, iy + PB_SIZE
	inc	c
	dec	b
	dec	b
	jr	.Lfan
.Ldone:
	ld	a, c
	pop	ix
	ret
.Lnone:
	xor	a, a
	pop	ix
	ret


; ---- de = max(de, |hl|)
.Lmax:
	call	.Labs
	push	hl
	or	a, a
	sbc	hl, de
	pop	hl
	ret	c
	ex	de, hl
	ret


; ---- hl = |hl|. Keeps de
.Labs:
	push	hl
	add	hl, hl
	pop	hl
	ret	nc
	push	de
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de
	pop	de
	ret


; ---- the .Ln points at .Lsrc clipped by plane .Lk into .Ldst, .Lm of them. Z set (and
; nothing written) if every point is inside. Clobbers IX
.Lclip:
	ld	iy, (.Lsrc)		; f of each point into .Lfv, the OR of their signs in c
	ld	ix, .Lfv
	ld	a, (.Ln)
	ld	b, a
	ld	c, 0
	ld	a, (.Lk)
	or	a, a
	jr	z, .Lf0
	dec	a
	jr	z, .Lf1
	dec	a
	jr	z, .Lf2
.Lf3:
	ld	hl, (iy + 3)
	add	hl, hl
	add	hl, hl
	add	hl, hl
	add	hl, hl
	ld	de, (iy + 0)
	or	a, a
	sbc	hl, de			; 16 z - x
	FSTORE
	djnz	.Lf3
	jr	.Lf_done
.Lf2:
	ld	hl, (iy + 3)
	add	hl, hl
	add	hl, hl
	add	hl, hl
	add	hl, hl
	ld	de, (iy + 0)
	add	hl, de			; 16 z + x
	FSTORE
	djnz	.Lf2
	jr	.Lf_done
.Lf1:
	ld	hl, (_ground_zf)
	ld	de, (iy + 3)
	or	a, a
	sbc	hl, de			; zf - z
	FSTORE
	djnz	.Lf1
	jr	.Lf_done
.Lf0:
	ld	de, (_ground_zn)
1:	ld	hl, (iy + 3)
	or	a, a
	sbc	hl, de			; z - zn
	FSTORE
	djnz	1b
.Lf_done:
	bit	7, c
	ret	z
	; the last point (and its f) also just before the first: so point i - 1 is always at
	; iy - VSZ, its f at ix - 3
	lea	hl, iy - VSZ		; iy is past the last point
	ld	de, (.Lsrc)
	dec	de
	dec	de
	dec	de
	dec	de
	dec	de
	dec	de
	ld	bc, VSZ
	ldir
	ld	hl, (ix - 3)
	ld	(.Lfv - 3), hl
	ld	iy, (.Lsrc)
	ld	ix, .Lfv
	ld	hl, (.Ldst)
	ld	(.Lop), hl
	xor	a, a
	ld	(.Lm), a
	ld	a, (.Ln)
	ld	(.Lcnt), a
.Lsh:
	ld	hl, (ix + 0)
	add	hl, hl			; carry: i outside
	ld	hl, (ix - 3)
	jr	c, .Lsh_out
	add	hl, hl
	jr	nc, .Lsh_keep
	ld	(.Lpa), iy		; i inside, i - 1 outside: their crossing, then i
	lea	hl, iy - VSZ
	ld	(.Lpb), hl
	ld	hl, (ix + 0)
	ld	de, (ix - 3)
	call	.Lcross
.Lsh_keep:
	ld	a, (.Lm)
	cp	a, POLY_MAX
	jr	nc, .Lsh_next
	inc	a
	ld	(.Lm), a
	lea	hl, iy + 0
	ld	de, (.Lop)
	ld	bc, VSZ
	ldir
	ld	(.Lop), de
	jr	.Lsh_next
.Lsh_out:
	add	hl, hl
	jr	c, .Lsh_next		; both outside
	lea	hl, iy - VSZ		; i outside, i - 1 inside: their crossing
	ld	(.Lpa), hl
	ld	(.Lpb), iy
	ld	hl, (ix - 3)
	ld	de, (ix + 0)
	call	.Lcross
.Lsh_next:
	lea	iy, iy + VSZ
	lea	ix, ix + 3
	ld	hl, .Lcnt
	dec	(hl)
	jr	nz, .Lsh
	xor	a, a
	inc	a			; Z clear: clipped
	ret


; ---- the crossing of the edge from .Lpa (inside, f = hl) to .Lpb (f = de < 0), appended at .Lop
; if there is room. Keeps ix, iy
.Lcross:
	ld	a, (.Lm)
	cp	a, POLY_MAX
	ret	nc
	inc	a
	ld	(.Lm), a
	push	hl
	or	a, a
	sbc	hl, de
	ex	de, hl			; den = fa - fb > fa >= 0, at most 32640
	pop	hl			; num = fa
	ld	bc, 7 << 8		; b = 7 steps, c = t
.Lcross_div:
	add	hl, hl			; num < den, so 2 num < 2^16
	or	a, a
	sbc	hl, de
	jr	nc, .Lcross_bit
	add	hl, de			; (carries out again)
.Lcross_bit:
	ccf				; 1: den went into it
	rl	c
	djnz	.Lcross_div
	sla	c			; T = 2 t: a lerp is then (d T) >> 8
	ld	hl, (.Lpb)		; x
	ld	de, (hl)
	ld	hl, (.Lpa)
	ld	hl, (hl)
	call	.Llerp
	ex	de, hl
	ld	hl, (.Lop)
	ld	(hl), de
	inc	hl
	inc	hl
	inc	hl
	ld	(.Lop), hl
	ld	hl, (.Lpb)		; z
	inc	hl
	inc	hl
	inc	hl
	ld	de, (hl)
	ld	hl, (.Lpa)
	inc	hl
	inc	hl
	inc	hl
	ld	hl, (hl)
	call	.Llerp
	ex	de, hl
	ld	hl, (.Lop)
	ld	(hl), de
	inc	hl
	inc	hl
	inc	hl
	ld	(.Lop), hl
	ret


; ---- hl = a + trunc((b - a) T / 256), hl = a, de = b (|b - a| < 2^16), c = T. Keeps c
.Llerp:
	push	hl
	ex	de, hl
	or	a, a
	sbc	hl, de			; b - a
	jp	m, .Llerp_neg
	MULT
	pop	de
	add	hl, de
	ret
.Llerp_neg:
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de
	MULT
	ex	de, hl
	pop	hl
	or	a, a
	sbc	hl, de
	ret


; ---- hl = logTable of hl (0 .. 65535; x3), halved while 0F00h or more (an octave is 3 x 128).
; Clobbers a, bc, de
.Llog:
	ld	de, 0
.Llog_fit:
	ld	a, h
	cp	a, 0x0F
	jr	c, .Llog_read
	srl	h
	rr	l
	ex	de, hl
	ld	bc, 3 * TABLE_LOG_STEPS
	add	hl, bc
	ex	de, hl
	jr	.Llog_fit
.Llog_read:
	push	hl
	pop	bc
	add	hl, hl
	add	hl, bc
	ld	bc, _logTable
	add	hl, bc
	ld	hl, (hl)
	add	hl, de
	ret
_groundBodyEnd:


	.section	.bss._groundQuads,"aw",@nobits
	.global	_ground_zn, _ground_zf, _ground_lh
_ground_zn:	.zero	3		; plane 0: z >= it
_ground_zf:	.zero	3		; plane 1: z <= it
_ground_lh:	.zero	3		; logTable of the eye height over the ground (x3)
	.zero	VSZ			; the last point again (.Lclip)
.Lva:	.zero	VSZ * POLY_MAX
	.zero	VSZ
.Lvb:	.zero	VSZ * POLY_MAX
	.zero	3
.Lfv:	.zero	3 * POLY_MAX
.Lsrc:	.zero	3
.Ldst:	.zero	3
.Lop:	.zero	3
.Lpa:	.zero	3
.Lpb:	.zero	3
.Llz:	.zero	3
.Lra:	.zero	3
.Lrr:	.zero	3
.Lpj:	.zero	3
.Lbox:	.zero	3
.Ltmp:	.zero	3
.Ln:	.zero	1
.Lm:	.zero	1
.Lk:	.zero	1
.Lcnt:	.zero	1
.Lany:	.zero	1
.Lmat:	.zero	1

	.extern	_logTable
	.extern	_cam_horizon
	.extern	_expTable
