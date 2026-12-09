; The per-voxel loops of chunk loading and exposure (chunks.c: loadChunk, computeExposure).
;
;   uint8_t copyVoxels(int8_t (*rec)[5], const world_voxel_t *v, uint8_t n, int8_t *yrange)
;   void occMark(const int8_t (*rec)[5], uint8_t n, uint8_t ybase)
;   void occNeighbour(const int8_t (*rec)[5], uint8_t n, uint8_t axis, uint8_t edge, int24_t at,
;                     uint8_t ybase, uint8_t ylen)
;   void occExpose(int8_t (*rec)[5], uint8_t n, uint8_t ybase)
;   uint8_t findRecord(const int8_t (*rec)[5], uint8_t n, uint8_t x, int8_t Y, uint8_t z)
;
; copyVoxels turns n file records {x + 8 z, y, material, faces} (world.h) into records {x, Y = y + 1,
; z, material, faces}, and stores the least and greatest Y in yrange[0] and [1] (127 and -128 for
; n = 0). Returns CHUNK_LAMPS (bit 0) if a voxel (not a run) is a lamp (MAT_LAMP) and CHUNK_FURNACE
; (bit 3) if one is a furnace (MAT_FURNACE), CHUNK_TNT (bit 4) for TNT (MAT_TNT): light.c then needs no scan.
;
; The occupancy grid (chunks.c, OCC) holds one byte per cell of a chunk and a border of one around
; it, 0 or 1: OCC_ROW bytes per row of x, OCC_LAYER per layer of z rows. occ_layer[L] is the
; address of cell (0, L, 0), so cell (x, L, z) is occ_layer[L] + OCC_ROW z + x, and its six
; neighbours are at +-1, +-OCC_ROW and +-OCC_LAYER: all (ix + d) displacements. A record is in
; layer L = Y - ybase, where ybase = the chunk least Y - 1.
;
; occMark sets the cell of each of the n records to 1, but a lamp: drawn as a torch, it covers nothing.
; occNeighbour marks the records of a neighbouring chunk that touch this one: those whose
; coordinate axis (0: x, 2: z) is edge, and whose layer is 1 .. ylen (the chunk own layers), at
; occ_layer[L] + at + their other coordinate (at = -1 or CHUNK_SIZE on the x axis; on the z axis
; that times OCC_ROW). Lamps are skipped there too.
; occExpose stores in each voxel record [4] the FACE_* bits of the neighbouring cells that are 0
; (and leaves runs, FACE_RUN_REC, as they are).
; All do nothing for n = 0.
;
; lampLight (light.c) stores in the light bits of each voxel (not run) record the level for its
; least Manhattan distance d to the lamps ({x, Y, z} relative to the chunk): (9 - d) / 2, at most
; LIGHT_MAX (so 3 up to d = 3), none from d = 8. A lamp block gets LIGHT_MAX. It returns nonzero if any voxel is lit.
;
; In C these were about 500 (copy) and 1.5k (mark and expose) cycles per voxel, and 80 per
; neighbour record: sign extensions, 16-bit lookups, spills, library calls.
;
; ABI: arguments at sp+3, sp+6 ...; IX preserved; AF BC DE HL IY clobbered.
; No apostrophes in comments: this file goes through the C preprocessor.

#include "engine.h"

#if MAT_COUNT != 16 || MAT_LIGHT != 64 || LIGHT_MAX != 3 || LAMP_REACH != 7
#error "lampLight builds the light bits by shifting"
#endif
#if OCC_ROW != 10 || OCC_LAYER != 100
#error "occExpose reads the neighbours as (ix + d): OCC_LAYER must stay under 128"
#endif
#if FACE_RUN_REC != 0x80
#error "occExpose tests bit 7"
#endif
#if FACE_XP != 1 || FACE_XN != 2 || FACE_ZP != 4 || FACE_ZN != 8 || FACE_TOP != 16 || FACE_BOT != 32
#error "occExpose builds the FACE_* bits by shifting"
#endif

	.assume	ADL = 1

; hl = occ_layer[a]. clobbers de
	.macro	LAYER
	ld	l, a
	ld	h, 3
	mlt	hl			; 3 L (mlt clears the upper byte)
	ld	de, _occ_layer
	add	hl, de
	ld	hl, (hl)
	.endm

; hl = address of the cell of the record at iy (clobbers a, de). ybase is patched into the sub
	.macro	CELL yb
	ld	a, (iy + 1)
\yb:	sub	a, 0			; - ybase (patched)
	LAYER
	ld	e, (iy + 2)
	ld	d, OCC_ROW
	mlt	de			; OCC_ROW z, upper byte clear
	add	hl, de
	ld	e, (iy + 0)
	ld	d, 0
	add	hl, de
	.endm


	.section	.text._copyVoxels,"ax",@progbits
	.global	_copyVoxels
	.type	_copyVoxels,@function
_copyVoxels:
	ld	iy, 0
	add	iy, sp
	ld	de, (iy + 3)		; rec
	ld	b, (iy + 9)
	ld	iy, (iy + 6)		; v
	ld	c, 0xff			; least Y, biased by 0x80 (unsigned order)
	ld	h, 0			; greatest
	ld	l, h			; a lamp seen
	inc	b
	dec	b
	jr	z, .Lcopied
.Lcopy:
	ld	a, (iy + 0)		; x
	and	a, 7
	ld	(de), a
	inc	de
	ld	a, (iy + 1)		; Y = y + 1 (y <= WORLD_Y_MAX: no overflow)
	inc	a
	ld	(de), a
	inc	de
	xor	a, 0x80
	cp	a, c
	jr	nc, 1f
	ld	c, a
1:	cp	a, h
	jr	c, 2f
	ld	h, a
2:	ld	a, (iy + 0)		; z (xz < 64: worldOpen checked)
	rrca
	rrca
	rrca
	and	a, 7
	ld	(de), a
	inc	de
	ld	a, (iy + 2)		; material (the block only in the file, length too in a run)
	ld	(de), a
	inc	de
	cp	a, MAT_LAMP
	jr	z, .Lcopy_lamp
	cp	a, MAT_FURNACE
	jr	z, .Lcopy_furnace
	or	a, a			; MAT_TNT
	jr	z, .Lcopy_tnt
.Lcopy_faces:
	ld	a, (iy + 3)		; exposed faces
	ld	(de), a
	inc	de
	lea	iy, iy + 4
	djnz	.Lcopy
.Lcopied:
	ld	iy, 0
	add	iy, sp
	ld	iy, (iy + 12)		; yrange
	ld	a, c
	xor	a, 0x80
	ld	(iy + 0), a
	ld	a, h
	xor	a, 0x80
	ld	(iy + 1), a
	ld	a, l
	ret
.Lcopy_lamp:				; a lamp, unless a run of one cell
	bit	7, (iy + 3)		; FACE_RUN_REC
	jr	nz, .Lcopy_faces
	set	0, l			; CHUNK_LAMPS
	jr	.Lcopy_faces
.Lcopy_furnace:				; a furnace, unless a run of one cell
	bit	7, (iy + 3)
	jr	nz, .Lcopy_faces
	set	3, l			; CHUNK_FURNACE
	jr	.Lcopy_faces
.Lcopy_tnt:				; TNT, unless a run of one cell
	bit	7, (iy + 3)
	jr	nz, .Lcopy_faces
	set	4, l			; CHUNK_TNT
	jr	.Lcopy_faces


	.section	.text._occMark,"ax",@progbits
	.global	_occMark
	.type	_occMark,@function
_occMark:
	ld	iy, 0
	add	iy, sp
	ld	a, (iy + 9)
	ld	(.Lmyb + 1), a		; self-modifying: the program runs from RAM
	ld	b, (iy + 6)
	ld	iy, (iy + 3)
	inc	b
	dec	b
	ret	z
.Lmark:
	ld	a, (iy + 3)		; a torch (the lamp block) covers nothing (scene.c)
	and	a, MAT_COUNT - 1
	cp	a, MAT_LAMP
	jr	z, .Lmark_skip
	CELL	.Lmyb
	ld	(hl), 1
.Lmark_skip:
	lea	iy, iy + 5
	djnz	.Lmark
	ret


	.section	.text._occNeighbour,"ax",@progbits
	.global	_occNeighbour
	.type	_occNeighbour,@function
_occNeighbour:
	ld	iy, 0
	add	iy, sp
	ld	a, (iy + 12)		; edge
	ld	(.Lnxe + 1), a		; self-modifying: the program runs from RAM
	ld	(.Lnze + 1), a
	ld	a, (iy + 18)		; ybase, biased by 0x80 so that Y < ybase borrows
	xor	a, 0x80
	ld	(.Lnxb + 1), a
	ld	(.Lnzb + 1), a
	ld	a, (iy + 21)		; ylen
	ld	(.Lnxl + 1), a
	ld	(.Lnzl + 1), a
	ld	hl, (iy + 15)		; at
	ld	(.Lnxa + 1), hl
	ld	(.Lnza + 1), hl
	ld	a, (iy + 9)		; axis
	ld	b, (iy + 6)
	ld	iy, (iy + 3)
	inc	b
	dec	b
	ret	z
	or	a, a
	jr	nz, .Lnz

	; x axis: the cell is occ_layer[L] + at + OCC_ROW z
.Lnx:
	ld	a, (iy + 3)		; a torch covers nothing
	and	a, MAT_COUNT - 1
	cp	a, MAT_LAMP
	jr	z, 1f
	ld	a, (iy + 0)
.Lnxe:	cp	a, 0			; edge (patched)
	jr	nz, 1f
	ld	a, (iy + 1)
	xor	a, 0x80
.Lnxb:	sub	a, 0			; L = Y - ybase (patched), unsigned: borrow if Y < ybase
	jr	c, 1f
	dec	a
.Lnxl:	cp	a, 0			; L - 1 < ylen (patched)
	jr	nc, 1f
	inc	a
	LAYER
	ld	e, (iy + 2)
	ld	d, OCC_ROW
	mlt	de
	add	hl, de
.Lnxa:	ld	de, 0			; at (patched)
	add	hl, de
	ld	(hl), 1
1:	lea	iy, iy + 5
	djnz	.Lnx
	ret

	; z axis: the cell is occ_layer[L] + at + x
.Lnz:
	ld	a, (iy + 3)		; a torch covers nothing
	and	a, MAT_COUNT - 1
	cp	a, MAT_LAMP
	jr	z, 1f
	ld	a, (iy + 2)
.Lnze:	cp	a, 0
	jr	nz, 1f
	ld	a, (iy + 1)
	xor	a, 0x80
.Lnzb:	sub	a, 0
	jr	c, 1f
	dec	a
.Lnzl:	cp	a, 0
	jr	nc, 1f
	inc	a
	LAYER
	ld	e, (iy + 0)
	ld	d, 1
	mlt	de			; x, upper byte clear
	add	hl, de
.Lnza:	ld	de, 0
	add	hl, de
	ld	(hl), 1
1:	lea	iy, iy + 5
	djnz	.Lnz
	ret


	.section	.text._occExpose,"ax",@progbits
	.global	_occExpose
	.type	_occExpose,@function
_occExpose:
	ld	iy, 0
	add	iy, sp
	ld	a, (iy + 9)
	ld	(.Leyb + 1), a
	ld	b, (iy + 6)
	ld	iy, (iy + 3)
	inc	b
	dec	b
	ret	z
	push	ix
.Lexpose:
	bit	7, (iy + 4)		; FACE_RUN_REC: a run
	jr	nz, .Lexpose_next
	CELL	.Leyb
	push	hl
	pop	ix
	; the occupied neighbours as FACE_* bits, highest first, then the others are the exposed faces
	ld	a, (ix + OCC_LAYER)	; Y + 1, below: FACE_BOT
	add	a, a
	or	a, (ix - OCC_LAYER)	; Y - 1, above (y grows downward): FACE_TOP
	add	a, a
	or	a, (ix - OCC_ROW)	; FACE_ZN
	add	a, a
	or	a, (ix + OCC_ROW)	; FACE_ZP
	add	a, a
	or	a, (ix - 1)		; FACE_XN
	add	a, a
	or	a, (ix + 1)		; FACE_XP
	cpl
	and	a, FACE_XP | FACE_XN | FACE_ZP | FACE_ZN | FACE_TOP | FACE_BOT
	ld	(iy + 4), a
.Lexpose_next:
	lea	iy, iy + 5
	djnz	.Lexpose
	pop	ix
	ret

; uint8_t lampLight(int8_t (*rec)[5], uint8_t n, const int8_t (*lamp)[3], uint8_t lamps)
; ixl: the least distance, ixh: the light bits seen. The record cell is patched into the loop over
; the lamps. Distances through gridDist (sort.S, 256 aligned): |d| at d + GRID_RANGE
; findRecord (edit.c: the crosshair ray, every frame it moves, and the edits): the index of the
; voxel record {x, Y, z} among rec[0 .. n), runs (FACE_RUN_REC) skipped, or 0FFh. Y first: it
; rejects most. About 45 cycles per record that does not match (clang: about 130)
	.section	.text._findRecord,"ax",@progbits
	.global	_findRecord
	.type	_findRecord,@function
_findRecord:
	ld	iy, 0
	add	iy, sp
	ld	b, (iy + 6)		; n
	ld	h, b
	ld	d, (iy + 9)		; x
	ld	c, (iy + 12)		; Y
	ld	e, (iy + 15)		; z
	ld	iy, (iy + 3)
	inc	b
	jr	2f
1:	ld	a, (iy + 1)
	cp	a, c
	jr	z, 3f
4:	lea	iy, iy + 5
2:	djnz	1b
	ld	a, 0xff			; not found
	ret
3:	ld	a, (iy + 0)
	cp	a, d
	jr	nz, 4b
	ld	a, (iy + 2)
	cp	a, e
	jr	nz, 4b
	bit	7, (iy + 4)		; FACE_RUN_REC: a run, not a voxel
	jr	nz, 4b
	ld	a, h
	sub	a, b			; the index: n - the records left, this one included
	ret


	.section	.text._lampLight,"ax",@progbits
	.global	_lampLight
_lampLight:
	push	ix
	ld	iy, 0
	add	iy, sp
	ld	hl, (iy + 12)
	ld	(.Lll_lamp + 1), hl
	ld	a, (iy + 15)
	ld	(.Lll_lamps + 1), a
	ld	ix, 0
	ld	a, (iy + 9)
	or	a, a
	jp	z, .Lll_done
	ld	(.Lll_left), a
	ld	iy, (iy + 6)
	ld	de, _gridDist
.Lll_rec:
	bit	7, (iy + 4)		; a run
	jr	nz, .Lll_next
	ld	a, (iy + 3)
	and	a, MAT_COUNT - 1
	cp	a, MAT_LAMP
	ld	a, LIGHT_MAX * MAT_LIGHT	; (also a lamp left out of the list)
	jr	z, .Lll_set
	ld	a, GRID_RANGE
	sub	a, (iy + 0)
	ld	(.Lll_x + 1), a
	ld	a, GRID_RANGE
	sub	a, (iy + 1)
	ld	(.Lll_y + 1), a
	ld	a, GRID_RANGE
	sub	a, (iy + 2)
	ld	(.Lll_z + 1), a
	ld	ixl, LAMP_REACH + 1
.Lll_lamps:
	ld	a, 0			; patched: the number of lamps
	or	a, a
	jr	z, .Lll_level
	ld	b, a
.Lll_lamp:
	ld	hl, 0			; patched
.Lll_loop:
	ld	a, (hl)
	inc	hl
.Lll_x:	add	a, 0
	ld	e, a
	ld	a, (de)
	ld	c, a
	ld	a, (hl)
	inc	hl
.Lll_y:	add	a, 0
	ld	e, a
	ld	a, (de)
	add	a, c
	ld	c, a
	ld	a, (hl)
	inc	hl
.Lll_z:	add	a, 0
	ld	e, a
	ld	a, (de)
	add	a, c			; at most 12 + 127 + 12
	cp	a, ixl
	jr	nc, .Lll_farther
	ld	ixl, a
.Lll_farther:
	djnz	.Lll_loop
.Lll_level:
	ld	a, ixl
	cp	a, 2			; nearer counts as 2: level 3, not 4
	jr	nc, .Lll_clamped
	ld	a, 2
.Lll_clamped:
	neg
	add	a, LAMP_REACH + 2
	and	a, 6			; 2 (9 - d) / 2, rotated up to bits 6 and 7
	rrca
	rrca
	rrca
.Lll_set:
	ld	c, a
	or	a, ixh
	ld	ixh, a
	ld	a, (iy + 3)
	and	a, MAT_COUNT - 1
	or	a, c
	ld	(iy + 3), a
.Lll_next:
	lea	iy, iy + 5
	ld	hl, .Lll_left
	dec	(hl)
	jp	nz, .Lll_rec
.Lll_done:
	ld	a, ixh
	pop	ix
	ret

	.section	.bss._lampLight,"aw",@nobits
.Lll_left:
	.zero	1

	.extern	_gridDist
	.extern	_occ_layer
