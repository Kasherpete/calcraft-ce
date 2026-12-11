; projectRecords: cull and project the scene.
;
;   uint8_t projectRecords(const int8_t (*rec)[5], uint8_t n, projected_box_t *out, uint8_t room,
;                          int24_t bias_x, int24_t bias_z, uint8_t y_in)
;
; For each record {X, Y, Z, material, exposed faces} of one chunk, in order: the faces facing the
; camera (face_x/y/z, by grid index) that are also exposed; none, and the box is skipped. Otherwise
; the voxel is culled in camera space, its corners projected and the result classified (BOX_*,
; engine.h). Kept boxes go to out[] in record order, with their faces and material, until room of
; them are kept. Returns how many. Reads the per-frame camera state that setupCamera() in camera.c
; writes (layout in engine.h).
;
; X and Z are chunk local: the grid index of a record is X + bias_x (Z + bias_z, and Y + cam_bias_y),
; where projectScene (scene.c) passes bias_x = cam_bias_x + the x of the first cell of the
; chunk + 1. The voxel spans the cell whose grid index that is (engine.h). When every X and Z of
; the chunk has an index inside the tables (all but the outer chunks of the window), the indices
; are the bytes the face test adds up, with no range check (.Lgxz); the same for Y when y_in is
; not 0 (the caller knows the chunk's Y range).
;
; Level of detail: a box whose nearest corner is at least cam_lod_rect deep becomes BOX_RECT, the
; rectangle of its x and y extent projected at its centre depth (4 projections instead of 12). It
; keeps only the visible side (x or z) that points at the camera position most (.Llod_side).
;
; Render distance and fog are circles around the camera's cell (radTab, engine.h), not depths, so
; turning changes neither: a box outside the render distance circle is skipped, one outside the fog
; circle gets material + MAT_FOGGED (the fogged colours, colours.c). One lookup each, after the face
; test. The depth test below still bounds the tables (every box inside the circle passes it).
;
; Why assembly: clang turns every multiply, right shift and even AND into a library call. And the
; CE is memory bound: roughly 2 cycles per byte touched, opcode bytes included. So this code
; avoids calls and 3-byte absolute addresses where it can, and keeps every camera value x3 so it
; is directly a byte offset into an int24 table (no index multiplies).
;
; Registers: IX points at .Lvars, the block below that holds the locals and the per-frame camera
; scalars (VAR(V_x) addresses them, 3 bytes per access against 4 or 5 for an absolute address).
; IY points at the record, then at its rotation table entries, and once a box survives culling at
; its slot in out[].
;
; Projection is lookups only: FOCAL_LENGTH * a / z = expTable[logTable[|a|] - logTable[z] - EXP_TABLE_MIN].
; logTable entries are x3, so with bc = logTable[z] - EXP_BASE, the entry for |a| minus bc is the
; address of the expTable entry. gen_tables.py proves every index stays inside the tables for boxes
; that pass the culling below: change them together. The level of detail projects corner values
; (or values between them) at a depth between the nearest and the farthest corner, which the same
; proof covers.
;
; Near plane: a box is kept when its FARTHEST corner is in [NEAR_PLANE, far plane), so a wall the
; camera is pressed against (the body is narrower than the near plane is deep) does not vanish.
; Its part nearer than NEAR_PLANE is clipped (.Lgen_clip): each corner behind it is moved along an
; edge of the box to a corner in front, to depth NEAR_PLANE, preferring the edge of a visible side,
; so the sides are cut exactly where the near plane cuts them. That is exact for the sides unless a
; corner between two visible sides is behind (then one of the two loses a sliver at the screen
; edge); a top or bottom face may lose a corner triangle. The proof still holds: every point
; projected lies in the box footprint at a depth >= NEAR_PLANE (gen_tables.py).
;
; Signed compares use the sign of the sbc/adc result: every value here is far below 2^22, so the
; subtraction cannot overflow.
;
; ABI: arguments at sp+3, sp+6, sp+9; result in A; IX preserved; AF BC DE HL IY clobbered.
; No apostrophes in comments: this file goes through the C preprocessor.

#include "engine.h"

#if TABLE_CULL_X_NUM != 5 || TABLE_CULL_X_DEN != 4
#error "the horizontal culling below compares 4 x with 5 z"
#endif
#define EXP_BASE	_expTable - 3 * EXP_TABLE_MIN
#define OUT(k)		iy + PB_V + 3 * k
#define VAR(o)		ix + o

; byte offsets into .Lvars (checked against its labels at the end of the file)
#define V_YT	0
#define V_X00	3
#define V_Z00	6
#define V_CX	9
#define V_CZ	12
#define V_LT	15
#define V_LB	18
#define V_ST	21
#define V_SB	22
#define V_CMASK	23
#define V_CAM_COS3	24
#define V_CAM_SIN3	27
#define V_CAM_KXMIN3	30
#define V_CAM_KXMAX3	33
#define V_CAM_KZMIN3	36
#define V_CAM_KZMAX3	39
#define V_CAM_ZLO	42
#define V_CAM_ZSPAN	45
#define V_CAM_CXL	48
#define V_CAM_CXR	51
#define V_CAM_CYL	54
#define V_REC	57
#define V_OUT	60
#define V_LEFT	63
#define V_KEPT	64
#define V_FACES	65
#define V_CAM_KXMID3	66
#define V_CAM_KZMID3	69
#define V_CAM_LODRECT	72
#define V_FOGM	75
#define V_ROOM	78
#define V_BIASX	79
#define V_BIASY	82
#define V_BIASZ	85
#define V_GXZ	88
#define V_GY	89
#define V_CY	90
#define V_SIZE	93

	.assume	ADL = 1

; ---- macros ----

; in: hl = camera value v (x3). out: hl = logTable entry for |v|, a = 1 if v <= 0 else 0
; (v = 0 projects to the centre either way). clobbers de
	.macro	LOG_ABS
	xor	a, a			; a = 0, carry clear
	ex	de, hl
	sbc	hl, hl
	sbc	hl, de			; hl = -v
	jp	p, 1f			; v <= 0: -v is |v|
	ex	de, hl			; v > 0
	jr	2f
1:	inc	a
2:	ld	de, _logTable
	add	hl, de
	ld	hl, (hl)
	.endm

; in: hl = depth z (x3, inside the culling range). out: bc = logTable[z] - EXP_BASE. clobbers de, hl
	.macro	LOG_Z
	ld	de, _logTable
	add	hl, de
	ld	hl, (hl)
	ld	de, EXP_BASE
	or	a, a
	sbc	hl, de
	push	hl
	pop	bc
	.endm

; in: hl = logTable entry for |v|, a = sign from LOG_ABS, bc from LOG_Z.
; out: hl = centre +- FOCAL_LENGTH * |v| / z. bc and a preserved, de clobbered
	.macro	PROJECT centre
	or	a, a			; clear carry
	sbc	hl, bc			; address of the expTable entry
	ld	hl, (hl)
	bit	0, a
	jr	nz, 1f
	ld	de, \centre
	add	hl, de
	jr	2f
1:	ex	de, hl
	ld	hl, \centre
	or	a, a
	sbc	hl, de
2:
	.endm

; in: hl = depth z (x3), anywhere from behind the camera up to the far plane. A corner nearer than
; NEAR_PLANE is projected at NEAR_PLANE instead (its x and y kept), so a box straddling the near
; plane stretches over the screen instead of vanishing. out: bc = logTable[z] - EXP_BASE.
; clobbers de, hl
	.macro	LOG_ZC
	ld	de, 3 * NEAR_PLANE
	or	a, a
	sbc	hl, de
	jp	p, 1f
	ld	hl, 0			; z < near: z - near is replaced by 0
1:	add	hl, de			; max(z, near)
	LOG_Z
	.endm

; project a stored log/sign pair and store it
	.macro	PROJECT_TO lv, sv, centre, slot
	ld	hl, (VAR(\lv))
	ld	a, (VAR(\sv))
	PROJECT	\centre
	ld	(OUT(\slot)), hl
	.endm

	; ---- the y logs are shared by every corner ----
	.macro	YLOGS
	ld	hl, (VAR(V_YT))
	LOG_ABS
	ld	(VAR(V_LT)), hl
	ld	(VAR(V_ST)), a
	ld	hl, (VAR(V_YT))
	ld	de, 3 * SUB
	add	hl, de			; box bottom
	LOG_ABS
	ld	(VAR(V_LB)), hl
	ld	(VAR(V_SB)), a
	.endm

; vertical edge at camera (.Lcx, .Lcz): x, top y, bottom y into slots sx, st, sb
	.macro	CORNER sx, st, sb
	ld	hl, (VAR(V_CZ))
	LOG_ZC
	ld	hl, (VAR(V_CX))
	LOG_ABS
	PROJECT	CENTRE_X
	ld	(OUT(\sx)), hl
	PROJECT_TO V_LT, V_ST, (VAR(V_CY)), \st
	PROJECT_TO V_LB, V_SB, (VAR(V_CY)), \sb
	.endm

; CORNER if bit sx of VAR(V_CMASK) is set (the general path), else x 0 into slot sx
	.macro	GCORNER sx, st, sb
	bit	\sx, (VAR(V_CMASK))
	jp	z, .Lgc_skip\sx
	CORNER	\sx, \st, \sb
	jp	.Lgc_done\sx
.Lgc_skip\sx:
	or	a, a
	sbc	hl, hl
	ld	(OUT(\sx)), hl
.Lgc_done\sx:
	.endm

; grid line (record byte at iy + off) - 1 -> table index 3 n in hl, n checked against
; [0, 2 * GRID_RANGE) so n + 1 is in the table too. n = X + bias in 16 bits: X is a byte and the
; camera cell and the chunk origin (so the bias) are int16, so n is far from wrapping 16 bits and
; its low 16 bits are in range exactly when n is. The bias is read from VAR(bias). clobbers a, de
	.macro	GRID_INDEX off, bias
	ld	a, (iy + \off)
	ld	l, a
	rla
	sbc	a, a
	ld	h, a			; X, sign-extended to 16 bits
	ld	de, (VAR(\bias))	; + the bias
	add	hl, de
	ld	a, h
	or	a, a
	jp	nz, .Lskip
	ld	a, l
	cp	a, 2 * GRID_RANGE
	jp	nc, .Lskip
	ld	h, 3
	mlt	hl			; 3 n (mlt clears the upper byte)
	.endm


; projectRecords is a small stub in RAM that jumps through project_entry: the body below, or its copy
; in flash (flashcode.c: opcode fetches cost 2 cycles there, against 4 from RAM), relocated by the
; table of obj/project_relocs.h. So the body must not change itself and may only keep addresses of
; itself in its absolute jp / call / ld hl, label: every one is in that table (gen_relocs.py)
	.section	.text._projectEntry,"ax",@progbits
	.global	_projectRecords
	.type	_projectRecords,@function
_projectRecords:
	ld	hl, (_project_entry)
	jp	(hl)

	.section	.text._projectRecords,"ax",@progbits
	.global	_projectBody, _projectBodyEnd
_projectBody:
	push	ix
	ld	iy, 0
	add	iy, sp			; iy + 6 rec, 9 n, 12 out, 15 room, 18 bias_x, 21 bias_z
	ld	ix, .Lvars
	ld	hl, (iy + 6)
	ld	(VAR(V_REC)), hl
	ld	hl, (iy + 12)
	ld	(VAR(V_OUT)), hl
	xor	a, a
	ld	(VAR(V_KEPT)), a
	ld	a, (iy + 9)
	ld	(VAR(V_LEFT)), a
	or	a, a
	jp	z, .Lend
	ld	a, (iy + 15)
	or	a, a
	jp	z, .Lend
	ld	(VAR(V_ROOM)), a
	; the biases (the face test and the level of detail side add their low bytes, the grid index
	; its 16 bits), in variables: the body may live in flash
	ld	hl, (iy + 18)
	ld	(VAR(V_BIASX)), hl
	ld	hl, (iy + 21)
	ld	(VAR(V_BIASZ)), hl
	ld	hl, (_cam_bias_y)
	ld	(VAR(V_BIASY)), hl
	; every X (Z) of the chunk, 0 .. 7, has a grid index in 0 .. 2 GRID_RANGE - 1
	; when 0 <= bias <= 2 GRID_RANGE - 8: then x and z take the bytes of the face test
	ld	c, 0			; 0: no range check
	ld	de, 8 - 2 * GRID_RANGE - 1	; CHUNK_SIZE 8 (scene.c checks)
	ld	hl, (iy + 18)
	add	hl, de
	jr	c, 1f			; bias_x outside (negative: huge)
	ld	hl, (iy + 21)
	add	hl, de
	jr	nc, 2f
1:	ld	c, 1			; the range checked path
2:	ld	(VAR(V_GXZ)), c
	ld	a, (iy + 24)		; y_in
	or	a, a
	ld	a, 1			; the checked path when the caller does not know the y range
	jr	z, 3f
	xor	a, a
3:	ld	(VAR(V_GY)), a

.Lrec:
	ld	iy, (VAR(V_REC))
	ld	a, (iy + 4)
	or	a, a
	jp	z, .Lnext		; enclosed by neighbours: no face can show
	; ---- the faces towards the camera, by the low byte of the grid index (camera.c), that
	; are also exposed. None: nothing of this box can show. First: it needs no rotation, and
	; it rejects records the culling below would cost more on ----
	ld	hl, _face_x
	ld	a, (iy + 0)
	add	a, (VAR(V_BIASX))
	ld	l, a
	ld	e, a			; (the x grid index, for the circles)
	ld	c, (hl)
	inc	h			; face_y (the next page: cameraInit checks there is no wrap)
	ld	a, (iy + 1)
	add	a, (VAR(V_BIASY))
	ld	l, a
	ld	a, (hl)
	or	a, c
	ld	c, a
	inc	h			; face_z
	ld	a, (iy + 2)
	add	a, (VAR(V_BIASZ))
	ld	l, a
	ld	d, a			; (the z grid index)
	ld	a, (hl)
	or	a, c
	and	a, (iy + 4)		; exposed (bits 6, 7 never face)
	jp	z, .Lnext
	ld	(VAR(V_FACES)), a
	ld	(VAR(V_LT)), de		; the grid indices, for the circles (V_LT: free until YLOGS)

	; ---- the rotated x and z grid lines of the box. The chunk inside the tables: d and e (patched:
	; ld bc, nn, harmless), else the checked path (jp) ----
	bit	0, (VAR(V_GXZ))
	jp	nz, .Lgxz_check
	ld	h, 6			; 6 n: {ZS, ZC} pairs (mlt clears the upper byte)
	ld	l, d
	mlt	hl
	ld	bc, _rotZ_
	add	hl, bc
	ld	(VAR(V_CX)), hl
	ld	h, 6
	ld	l, e
	mlt	hl
	ld	de, _rotX_
	add	hl, de
.Lgxz_done:

	; ---- cull in camera space (engine.h lists the tests), cheapest rejections first ----
	; depth of corner (X-1, Z-1): z00 = XS + ZC
	ld	iy, (VAR(V_CX))
	ld	de, (iy + 3)		; ZC
	ld	bc, (iy + 0)		; ZS
	push	hl
	pop	iy			; {XC, XS}
	ld	hl, (iy + 3)		; XS
	add	hl, de
	ld	(VAR(V_Z00)), hl
	ld	de, (VAR(V_CAM_ZLO))
	or	a, a
	sbc	hl, de
	ld	de, (VAR(V_CAM_ZSPAN))
	or	a, a
	sbc	hl, de			; unsigned: carry if every corner is in depth range
	jp	nc, .Lskip
	ld	hl, (iy + 0)		; XC
	or	a, a
	sbc	hl, bc
	push	hl
	pop	bc			; x00 = XC - ZS
	ld	iy, (VAR(V_Z00))

	; the view is |x| <= 1.25 z (CULL_X_NUM / CULL_X_DEN), so compare 4 x with 5 z
	ld	(VAR(V_X00)), bc
	lea	hl, iy + 0
	add	hl, hl
	add	hl, hl
	lea	de, iy + 0
	add	hl, de
	ex	de, hl			; de = 5 z00
	push	bc
	pop	hl
	add	hl, hl
	add	hl, hl
	push	hl
	pop	bc			; bc = 4 x00

	ld	hl, (VAR(V_CAM_CXR))
	add	hl, de
	or	a, a
	sbc	hl, bc			; cxr + 5 z00 - 4 x00
	jp	m, .Lskip

	push	bc
	pop	hl
	add	hl, de
	ld	de, (VAR(V_CAM_CXL))
	or	a, a
	sbc	hl, de			; 4 x00 + 5 z00 - cxl
	jp	m, .Lskip

	; camera y of the box top. The chunk inside the tables: no check (patched as .Lgxz)
	ld	iy, (VAR(V_REC))
	bit	0, (VAR(V_GY))
	jp	nz, .Lgy_check
	ld	a, (iy + 1)
	add	a, (VAR(V_BIASY))
	ld	l, a
	ld	h, 3
	mlt	hl
.Lgy_done:
	ld	de, _camY_
	add	hl, de
	ld	de, (hl)
	ld	(VAR(V_YT)), de
	ld	de, 6 * GRID_RANGE + 3	; cyT_, then cyB_: y scaled for the shear (camera.c)
	add	hl, de
	ld	bc, (hl)		; yt for the top of the view
	add	hl, de
	ld	de, (hl)		; yt for the bottom
	push	bc
	ld	bc, (VAR(V_Z00))
	ld	hl, (VAR(V_CAM_KZMAX3))
	add	hl, bc
	or	a, a
	sbc	hl, de			; kzmax + z00 - yt
	pop	de
	jp	m, .Lskip
	ex	de, hl
	add	hl, bc
	ld	de, (VAR(V_CAM_CYL))
	or	a, a
	sbc	hl, de			; yt + z00 - cyl
	jp	m, .Lskip

	; ---- the render distance and fog circles (engine.h, radTab), by the cells from the
	; camera's: the same at every yaw. The grid indices passed GRID_INDEX: below 2 GRID_RANGE ----
	ld	de, (VAR(V_LT))
	ld	hl, _gridDist
	ld	l, d
	ld	a, (hl)			; |dz|
	ld	hl, _radTab		; 256-aligned: + RAD_CULL
	ld	l, e
	cp	a, (hl)
	jp	nc, .Lnext		; beyond the render distance
	set	6, l			; + RAD_FOG
	cp	a, (hl)			; carry: nearer than the fog
	sbc	a, a
	cpl
	and	a, MAT_FOGGED
	ld	(VAR(V_FOGM)), a

	; the box is kept: iy = its slot in out[]
	ld	iy, (VAR(V_OUT))

	; ---- level of detail, by the depth of the nearest corner (z00 + kzmin3). A ground panel
	; (y cell 0: record Y = 1, a flat patch drawn over the ground plane) never gets it: as a
	; rectangle its whole y extent would show, so it would look thick ----
	ld	hl, (VAR(V_Z00))
	ld	de, (VAR(V_CAM_LODRECT))
	or	a, a
	sbc	hl, de
	jp	m, .Lfull
	ld	hl, (VAR(V_REC))
	inc	hl
	ld	a, (hl)
	dec	a
	jp	z, .Lfull		; ground panel: a full box at any distance
	call	.Llod_side		; a rectangle: keep only the side it shows most
	jp	.Lrect

.Ldone:
	; kept: a = BOX_*, then its faces and material
	ld	(iy + PB_KIND), a
	ld	a, (VAR(V_FACES))
	ld	(iy + PB_FACES), a
	ld	hl, (VAR(V_REC))
	inc	hl
	inc	hl
	inc	hl
	ld	a, (hl)
	add	a, (VAR(V_FOGM))	; fogged: + MAT_FOGGED
	ld	(iy + PB_MAT), a
	lea	iy, iy + PB_SIZE
	ld	(VAR(V_OUT)), iy
	inc	(VAR(V_KEPT))
	dec	(VAR(V_ROOM))
	jp	z, .Lout_kept		; out[] is full
.Lskip:
.Lnext:
	ld	hl, (VAR(V_REC))
	ld	de, 5
	add	hl, de
	ld	(VAR(V_REC)), hl
	dec	(VAR(V_LEFT))
	jp	nz, .Lrec
.Lend:
	ld	a, (VAR(V_LEFT))
	ld	(_project_left), a
	ld	a, (VAR(V_KEPT))
	pop	ix
	ret
.Lout_kept:				; full after keeping this record: it is done
	dec	(VAR(V_LEFT))
	ld	a, 1
	ld	(_project_full), a
	jr	.Lend

	; the grid indices with the range check, for chunks at the edge of the tables (.Lgxz, .Lgy)
.Lgxz_check:
	GRID_INDEX 2, V_BIASZ
	add	hl, hl			; 6 n: {ZS, ZC} pairs
	ld	de, _rotZ_
	add	hl, de
	ld	(VAR(V_CX)), hl		; (scratch until the general path)
	GRID_INDEX 0, V_BIASX
	add	hl, hl			; {XC, XS} pairs
	ld	de, _rotX_
	add	hl, de
	jp	.Lgxz_done
.Lgy_check:
	GRID_INDEX 1, V_BIASY
	jp	.Lgy_done

	; ==== level of detail: the rectangle of the x and y extent, at the centre depth. Each side
	; projected straight into out[] (no logs kept: each is used once). Neighbouring boxes at
	; the same depth project the same grid lines, so their rectangles meet exactly. A unit is at
	; least 2.5 pixels within the far plane, so r > l and b > t ====
.Lrect:
	ld	hl, (VAR(V_Z00))
	ld	de, (VAR(V_CAM_KZMID3))
	add	hl, de
	LOG_Z				; bc
	ld	hl, (VAR(V_X00))
	ld	de, (VAR(V_CAM_KXMIN3))
	add	hl, de
	LOG_ABS
	PROJECT	CENTRE_X
	ld	(OUT(0)), hl		; l
	ld	hl, (VAR(V_X00))
	ld	de, (VAR(V_CAM_KXMAX3))
	add	hl, de
	LOG_ABS
	PROJECT	CENTRE_X
	ld	(OUT(1)), hl		; r
	ld	hl, (VAR(V_YT))
	LOG_ABS
	PROJECT	(VAR(V_CY))
	ld	(OUT(2)), hl		; t
	ld	hl, (VAR(V_YT))
	ld	de, 3 * SUB
	add	hl, de
	LOG_ABS
	PROJECT	(VAR(V_CY))
	ld	(OUT(3)), hl		; b
	ld	a, BOX_RECT
	jp	.Ldone

	; ==== level of detail colour: of the visible x and z sides, keep only the one that points
	; at the camera position most (the axis with the larger distance in cells, z on a tie), so
	; the colour depends on where the camera is, not where it looks. lod_slot (scene.c) then
	; picks that side. gridDist is exact for a kept box (its grid index is in 0 .. 2 GRID_RANGE)
.Llod_side:
	ld	hl, (VAR(V_REC))
	ld	de, _gridDist		; 256-aligned: e is the index
	ld	a, (hl)
	add	a, (VAR(V_BIASX))
	ld	e, a
	ld	a, (de)
	ld	c, a			; |dx|
	inc	hl
	inc	hl
	ld	a, (hl)
	add	a, (VAR(V_BIASZ))
	ld	e, a
	ld	a, (de)			; |dz|
	cp	a, c
	ld	a, (VAR(V_FACES))
	ld	c, a
	jr	c, 1f
	and	a, FACE_ZP | FACE_ZN	; z dominates: drop the x sides if a z side shows
	ret	z
	ld	a, c
	and	a, ~(FACE_XP | FACE_XN) & 0xff
	ld	(VAR(V_FACES)), a
	ret
1:	and	a, FACE_XP | FACE_XN	; x dominates: drop the z sides if an x side shows
	ret	z
	ld	a, c
	and	a, ~(FACE_ZP | FACE_ZN) & 0xff
	ld	(VAR(V_FACES)), a
	ret

	; ==== any other yaw: project the 4 vertical edges ====
.Lfull:
	YLOGS

	ld	hl, (VAR(V_Z00))	; nearest corner behind the near plane: clip
	ld	de, (VAR(V_CAM_KZMIN3))
	add	hl, de
	ld	de, 3 * NEAR_PLANE
	or	a, a
	sbc	hl, de
	jp	m, .Lgen_clip
	; the corners its faces use: a top or bottom all 4, sides only their own (2 or 3 of them).
	; A corner left out gets x 0 (so fill.S sees no x outside 0 .. 255), and no face reads it
	ld	a, (VAR(V_FACES))
	ld	c, 15
	cp	a, FACE_TOP
	jr	nc, .Lgc_all
	ld	hl, .Lcorner_mask
	ld	de, 0
	ld	e, a
	add	hl, de
	ld	c, (hl)
.Lgc_all:
	ld	(VAR(V_CMASK)), c		; (the corners GCORNER projects)
	ld	hl, (VAR(V_X00))
	ld	(VAR(V_CX)), hl
	ld	hl, (VAR(V_Z00))
	ld	(VAR(V_CZ)), hl
	GCORNER	0, 4, 8

	ld	hl, (VAR(V_X00))		; corner 1: + (c, s)
	ld	de, (VAR(V_CAM_COS3))
	add	hl, de
	ld	(VAR(V_CX)), hl
	ld	hl, (VAR(V_Z00))
	ld	de, (VAR(V_CAM_SIN3))
	add	hl, de
	ld	(VAR(V_CZ)), hl
	GCORNER	1, 5, 9

	ld	hl, (VAR(V_X00))		; corner 2: + (-s, c)
	ld	de, (VAR(V_CAM_SIN3))
	or	a, a
	sbc	hl, de
	ld	(VAR(V_CX)), hl
	ld	hl, (VAR(V_Z00))
	ld	de, (VAR(V_CAM_COS3))
	add	hl, de
	ld	(VAR(V_CZ)), hl
	GCORNER	2, 6, 10

	ld	hl, (VAR(V_CX))		; corner 3: corner 2 + (c, s)
	ld	de, (VAR(V_CAM_COS3))
	add	hl, de
	ld	(VAR(V_CX)), hl
	ld	hl, (VAR(V_CZ))
	ld	de, (VAR(V_CAM_SIN3))
	add	hl, de
	ld	(VAR(V_CZ)), hl
	GCORNER	3, 7, 11

	ld	a, BOX_GEN
	jp	.Ldone
; the corners (bits 0 .. 3) the sides FACE_XP .. FACE_ZN use (engine.h): by the side bits
.Lcorner_mask:
	.set	i, 0
	.rept	16
	.byte	(0x0a * (i & FACE_XP)) | (0x05 * ((i & FACE_XN) >> 1)) | (0x0c * ((i & FACE_ZP) >> 2)) | (0x03 * ((i & FACE_ZN) >> 3))
	.set	i, i + 1
	.endr

	; ==== any other yaw, with corners behind the near plane (see Near plane above) ====
	; The 4 corners {x, z} into .Lcorn, each moved to the near plane if behind it into .Lclp
	; (24 bytes on: (iy + 24)), then projected like the general path. Rare: a few boxes a frame
	; at most, beside or in front of a camera close to them
.Lgen_clip:
	ld	hl, (VAR(V_X00))
	ld	(.Lcorn + 0), hl	; corner 0
	ld	de, (VAR(V_CAM_COS3))
	add	hl, de
	ld	(.Lcorn + 6), hl	; corner 1: + (c, s)
	ld	hl, (VAR(V_Z00))
	ld	(.Lcorn + 3), hl
	ld	de, (VAR(V_CAM_SIN3))
	add	hl, de
	ld	(.Lcorn + 9), hl
	ld	hl, (VAR(V_X00))	; corner 2: + (-s, c)
	ld	de, (VAR(V_CAM_SIN3))
	or	a, a
	sbc	hl, de
	ld	(.Lcorn + 12), hl
	ld	de, (VAR(V_CAM_COS3))	; corner 3: corner 2 + (c, s)
	add	hl, de
	ld	(.Lcorn + 18), hl
	ld	hl, (VAR(V_Z00))
	ld	de, (VAR(V_CAM_COS3))
	add	hl, de
	ld	(.Lcorn + 15), hl
	ld	de, (VAR(V_CAM_SIN3))
	add	hl, de
	ld	(.Lcorn + 21), hl

	; corner k: its neighbour along its z side is k ^ 1, along its x side k ^ 2 (engine.h)
	.macro	CLIP_CORNER k, zface, xface
	ld	iy, .Lcorn + 6 * \k
	ld	hl, .Lcorn + 6 * (\k ^ 1)
	ld	de, .Lcorn + 6 * (\k ^ 2)
	ld	c, \zface
	ld	b, \xface
	call	.Lclip_one
	.endm
	CLIP_CORNER 0, FACE_ZN, FACE_XN
	CLIP_CORNER 1, FACE_ZN, FACE_XP
	CLIP_CORNER 2, FACE_ZP, FACE_XN
	CLIP_CORNER 3, FACE_ZP, FACE_XP

	ld	iy, (VAR(V_OUT))
	ld	hl, .Lclp
	ld	(.Lclip_p), hl
	ld	a, 4
	ld	(.Lclip_n), a
.Lclip_proj:				; corner k into OUT(k), OUT(4 + k), OUT(8 + k): iy moves 3 a corner
	ld	hl, (.Lclip_p)
	ld	de, (hl)
	ld	(VAR(V_CX)), de
	inc	hl
	inc	hl
	inc	hl
	ld	de, (hl)
	ld	(VAR(V_CZ)), de
	inc	hl
	inc	hl
	inc	hl
	ld	(.Lclip_p), hl
	CORNER	0, 4, 8
	lea	iy, iy + 3
	ld	hl, .Lclip_n
	dec	(hl)
	jp	nz, .Lclip_proj
	lea	iy, iy - 12
	ld	a, BOX_GEN
	jp	.Ldone

; One corner: iy -> {x, z} of corner k, its result goes to iy + 24. hl -> its neighbour along its
; z side, de -> along its x side, c and b = the FACE_* bits of those sides. A corner in front of the
; near plane is copied. One behind it is moved to depth NEAR_PLANE along the edge to a neighbour in
; front: the z one if both are in front and its side is visible or the x side is not, and the
; opposite corner (hl + de - iy, which is then in front: the farthest corner is) if neither is.
.Lclip_one:
	ld	(.Lnb_z), hl
	ld	(.Lnb_x), de
	add	hl, de
	lea	de, iy + 0
	or	a, a
	sbc	hl, de
	ld	(.Lnb_d), hl
	ld	hl, (iy + 0)
	ld	(iy + 24), hl
	ld	hl, (iy + 3)
	ld	(iy + 27), hl
	ld	de, 3 * NEAR_PLANE
	or	a, a
	sbc	hl, de
	ret	p			; in front: as it is
	ld	hl, (.Lnb_z)
	call	.Lclip_front
	jp	m, .Lclip_zb
	ld	hl, (.Lnb_x)		; the z neighbour is in front
	call	.Lclip_front
	ld	hl, (.Lnb_z)
	jp	m, .Lclip_to		; only it
	ld	a, (VAR(V_FACES))	; both: the z side unless only the x side is visible
	and	a, c
	jr	nz, .Lclip_to
	ld	a, (VAR(V_FACES))
	and	a, b
	jr	z, .Lclip_to
	ld	hl, (.Lnb_x)
	jr	.Lclip_to
.Lclip_zb:
	ld	hl, (.Lnb_x)
	call	.Lclip_front
	ld	hl, (.Lnb_x)
	jp	p, .Lclip_to
	ld	hl, (.Lnb_d)
.Lclip_to:
	call	.Lclip_x
	ld	(iy + 24), hl
	ld	hl, 3 * NEAR_PLANE
	ld	(iy + 27), hl
	ret
	; hl -> corner A in front, iy -> D behind: hl = x = xD + sign(dx) |dx| a / b of the point at
	; z = NEAR_PLANE, with dx = xA - xD, a = NEAR_PLANE - zD, b = zA - zD (0 < a < b <= SUB: one
	; edge). |dx| a / b = expTable[log |dx| + log a - log b - log FOCAL_LENGTH], logs x3 as usual
.Lclip_x:
	push	hl
	inc	hl
	inc	hl
	inc	hl
	ld	hl, (hl)		; zA
	ld	de, (iy + 3)
	or	a, a
	sbc	hl, de			; b
	ld	de, _logTable
	add	hl, de
	ld	hl, (hl)
	ld	(.Lclip_lb), hl
	ld	hl, 3 * NEAR_PLANE
	ld	de, (iy + 3)
	or	a, a
	sbc	hl, de			; a
	ld	de, _logTable
	add	hl, de
	ld	hl, (hl)
	ld	de, (.Lclip_lb)
	or	a, a
	sbc	hl, de
	ld	(.Lclip_lb), hl		; log a - log b
	pop	hl
	ld	hl, (hl)		; xA
	ld	de, (iy + 0)
	or	a, a
	sbc	hl, de			; dx
	LOG_ABS				; a = 1: dx <= 0
	ld	de, (.Lclip_lb)
	add	hl, de
	ld	de, 3 * (TABLE_FOCAL_LOG2 * TABLE_LOG_STEPS + EXP_TABLE_MIN)
	or	a, a
	sbc	hl, de			; offset into expTable
	jp	p, 1f
	ld	hl, 0			; below the table: rounds to 0
	jr	2f
1:	ld	de, _expTable
	add	hl, de
	ld	hl, (hl)		; |dx| a / b
2:	push	hl
	pop	de
	add	hl, hl
	add	hl, de			; x3
	bit	0, a
	jr	z, 3f
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de			; dx <= 0: minus
3:	ld	de, (iy + 0)
	add	hl, de
	ret

; sign flag: negative if the corner at hl is behind the near plane. Clobbers de, hl
.Lclip_front:
	inc	hl
	inc	hl
	inc	hl
	ld	hl, (hl)
	ld	de, 3 * NEAR_PLANE
	or	a, a
	sbc	hl, de
	ret


_projectBodyEnd:

	.section	.bss._projectRecords,"aw",@nobits
; Everything here is addressed through ix (VAR), so the block must stay under 128 bytes.
; The _cam_ values are written by setupCamera() in camera.c (declared in engine.h).
.Lvars:
.Lyt:	.zero	3			; camera y of the box top (x3)
.Lx00:	.zero	3			; camera space of corner (X-1, Z-1) (x3)
.Lz00:	.zero	3
.Lcx:	.zero	3			; current corner (general path)
.Lcz:	.zero	3
.Llt:	.zero	3			; log entries of |top|, |bottom|, |xmin|, |xmax|
.Llb:	.zero	3
.Lst:	.zero	1			; and their signs
.Lsb:	.zero	1
.Lcmask:	.zero	1
	.global	_cam_cos3, _cam_sin3
	.global	_cam_kxmin3, _cam_kxmax3, _cam_kzmin3, _cam_kzmax3
	.global	_cam_zlo, _cam_zspan, _cam_cxl, _cam_cxr, _cam_cyl
_cam_cos3:	.zero	3
_cam_sin3:	.zero	3
_cam_kxmin3:	.zero	3
_cam_kxmax3:	.zero	3
_cam_kzmin3:	.zero	3
_cam_kzmax3:	.zero	3
_cam_zlo:	.zero	3
_cam_zspan:	.zero	3
_cam_cxl:	.zero	3
_cam_cxr:	.zero	3
_cam_cyl:	.zero	3
.Lrecp:		.zero	3			; the next record
.Loutp:		.zero	3			; the next slot in out[]
.Lleft:		.zero	1			; records left
.Lkept:		.zero	1
.Lfaces:	.zero	1			; FACE_* of the current box
	.global	_cam_kxmid3, _cam_kzmid3, _cam_lod_rect
_cam_kxmid3:	.zero	3
_cam_kzmid3:	.zero	3
_cam_lod_rect:	.zero	3
.Lfogm:		.zero	3			; 0, or MAT_FOGGED: the box is fogged (one byte used)
.Lroom:		.zero	1			; slots out[] still has room for
.Lbiasx:	.zero	3			; the biases of the chunk (x3 table indices are made from them)
.Lbiasy:	.zero	3
.Lbiasz:	.zero	3
.Lgxzf:		.zero	1			; 1: the x and z grid indices need the range check
.Lgyf:		.zero	1			; 1: so does y
	.global	_cam_horizon
_cam_horizon:	.zero	3			; the horizon row, CENTRE_Y + cam_shear (camera.c)
.Lvars_end:
	.if	_cam_horizon - .Lvars != V_CY
	.error	"V_CY does not match .Lvars"
	.endif
	.if	.Lvars_end - .Lvars != V_SIZE || V_SIZE > 128
	.error	".Lvars does not match V_SIZE, or is too large for (ix + d)"
	.endif
	.if	.Lyt - .Lvars != V_YT
	.error	"V_YT does not match .Lvars"
	.endif
	.if	.Lx00 - .Lvars != V_X00
	.error	"V_X00 does not match .Lvars"
	.endif
	.if	.Lz00 - .Lvars != V_Z00
	.error	"V_Z00 does not match .Lvars"
	.endif
	.if	.Lcx - .Lvars != V_CX
	.error	"V_CX does not match .Lvars"
	.endif
	.if	.Lcz - .Lvars != V_CZ
	.error	"V_CZ does not match .Lvars"
	.endif
	.if	.Llt - .Lvars != V_LT
	.error	"V_LT does not match .Lvars"
	.endif
	.if	.Llb - .Lvars != V_LB
	.error	"V_LB does not match .Lvars"
	.endif
	.if	.Lst - .Lvars != V_ST
	.error	"V_ST does not match .Lvars"
	.endif
	.if	.Lsb - .Lvars != V_SB
	.error	"V_SB does not match .Lvars"
	.endif
	.if	.Lcmask - .Lvars != V_CMASK
	.error	"V_CMASK does not match .Lvars"
	.endif
	.if	_cam_cos3 - .Lvars != V_CAM_COS3
	.error	"V_CAM_COS3 does not match .Lvars"
	.endif
	.if	_cam_sin3 - .Lvars != V_CAM_SIN3
	.error	"V_CAM_SIN3 does not match .Lvars"
	.endif
	.if	_cam_kxmin3 - .Lvars != V_CAM_KXMIN3
	.error	"V_CAM_KXMIN3 does not match .Lvars"
	.endif
	.if	_cam_kxmax3 - .Lvars != V_CAM_KXMAX3
	.error	"V_CAM_KXMAX3 does not match .Lvars"
	.endif
	.if	_cam_kzmin3 - .Lvars != V_CAM_KZMIN3
	.error	"V_CAM_KZMIN3 does not match .Lvars"
	.endif
	.if	_cam_kzmax3 - .Lvars != V_CAM_KZMAX3
	.error	"V_CAM_KZMAX3 does not match .Lvars"
	.endif
	.if	_cam_zlo - .Lvars != V_CAM_ZLO
	.error	"V_CAM_ZLO does not match .Lvars"
	.endif
	.if	_cam_zspan - .Lvars != V_CAM_ZSPAN
	.error	"V_CAM_ZSPAN does not match .Lvars"
	.endif
	.if	_cam_cxl - .Lvars != V_CAM_CXL
	.error	"V_CAM_CXL does not match .Lvars"
	.endif
	.if	_cam_cxr - .Lvars != V_CAM_CXR
	.error	"V_CAM_CXR does not match .Lvars"
	.endif
	.if	_cam_cyl - .Lvars != V_CAM_CYL
	.error	"V_CAM_CYL does not match .Lvars"
	.endif
	.if	.Lrecp - .Lvars != V_REC || .Loutp - .Lvars != V_OUT || .Lleft - .Lvars != V_LEFT
	.error	"V_REC, V_OUT or V_LEFT does not match .Lvars"
	.endif
	.if	.Lkept - .Lvars != V_KEPT || .Lfaces - .Lvars != V_FACES
	.error	"V_KEPT or V_FACES does not match .Lvars"
	.endif
	.if	_cam_kxmid3 - .Lvars != V_CAM_KXMID3 || _cam_kzmid3 - .Lvars != V_CAM_KZMID3
	.error	"V_CAM_KXMID3 or V_CAM_KZMID3 does not match .Lvars"
	.endif
	.if	_cam_lod_rect - .Lvars != V_CAM_LODRECT || .Lfogm - .Lvars != V_FOGM
	.error	"V_CAM_LODRECT or V_FOGM does not match .Lvars"
	.endif
	.if	.Lroom - .Lvars != V_ROOM
	.error	"V_ROOM does not match .Lvars"
	.endif
	.if	.Lbiasx - .Lvars != V_BIASX || .Lbiasy - .Lvars != V_BIASY || .Lbiasz - .Lvars != V_BIASZ
	.error	"V_BIASX, V_BIASY or V_BIASZ does not match .Lvars"
	.endif
	.if	.Lgxzf - .Lvars != V_GXZ || .Lgyf - .Lvars != V_GY
	.error	"V_GXZ or V_GY does not match .Lvars"
	.endif

; near-plane clipping (.Lgen_clip): the corners {x, z}, then the clipped ones (24 bytes on)
.Lcorn:		.zero	24
.Lclp:		.zero	24
.Lnb_z:		.zero	3			; .Lclip_one: the neighbours of the corner
.Lnb_x:		.zero	3
.Lnb_d:		.zero	3
.Lclip_lb:	.zero	3
.Lclip_p:	.zero	3			; .Lgen_clip: the next clipped corner, corners left
.Lclip_n:	.zero	1

; the out[] state (engine.h)
	.global	_project_full
_project_full:	.zero	1			; out[] is full (engine.h)
	.global	_project_left
_project_left:	.zero	1			; records not done (engine.h)
; Faces of a box towards the camera by the grid index of each axis (camera.c, cameraInit):
; three consecutive pages, so inc h steps from one to the next. Only 256-aligned (1024, so that h
; never wraps, cost up to 1 KB of padding): cameraInit checks the link put them in one 64 KB bank
	.balign	256
	.global	_face_x, _face_y, _face_z
_face_x:	.zero	256
_face_y:	.zero	256
_face_z:	.zero	256
	.global	_radTab
_radTab:	.zero	128		; the circles (engine.h), 256-aligned after face_z

	.extern	_cam_bias_y
	.extern	_lod_rect_dist
	.extern	_gridDist
	.extern	_rotX_
	.extern	_rotZ_
	.extern	_camY_
	.extern	_logTable
	.extern	_expTable
