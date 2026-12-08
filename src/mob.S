; mobEvents: where the mobs of one chunk go among its sorted records (scene.c, projectChunkMobs).
;
;   uint8_t mobEvents(const int8_t (*rec)[5], uint8_t n, uint8_t w)
;
; For every visible mob (mob_vis) in window position w (mob_f F_W), both halves (feet cell, the
; cell above) get a key and a position: the first of the n records keyed more than it, keyed exactly
; as sortRecords (sort.S) keys them with the tables keyInit (scene.c) chose: key_tab, key_bx/by/bz,
; key_run (3: plain, gridDist; 1 or 2: the run tables, where a mob above or below the chunk records
; gets gridDist minus key_ly as its y term). A key below 0 goes first, 255 or more last. The halves
; are insertion sorted by position, then key, into mob_ev_pos, mob_ev_id (mob index * 2 + upper)
; and mob_ev_key (3 bytes). Returns how many. n 0: every position 0, keys 0.
; ABI: arguments at sp+3 .. sp+9; IX preserved; AF BC DE HL IY clobbered.

#include "engine.h"

#define K_REC	0
#define K_N	3
#define K_K	4
#define K_BX	5
#define K_BY	6
#define K_BZ	7
#define K_RUN	8
#define FR_W	10
#define FR_RX	11
#define FR_RZ	12
#define FR_RY	13
#define FR_TYPE	14
#define MOB_CHICKEN	2
#define FR_SIZE	16

	.assume	ADL = 1
	.section	.text._mobEvents,"ax",@progbits
	.global	_mobEvents
	.type	_mobEvents,@function
_mobEvents:
	push	ix
	ld	ix, 0
	add	ix, sp
	ld	hl, (ix + 6)
	ld	(.Lkb + K_REC), hl
	ld	a, (ix + 9)
	ld	(.Lkb + K_N), a
	ld	a, (ix + 12)
	ld	(.Lwc), a
	ld	a, (_key_bx)
	ld	(.Lkb + K_BX), a
	ld	a, (_key_by)
	ld	(.Lkb + K_BY), a
	ld	a, (_key_bz)
	ld	(.Lkb + K_BZ), a
	ld	a, (_key_run)
	ld	(.Lkb + K_RUN), a
	ld	ix, .Lkb
	xor	a, a
	ld	(.Lne), a
	ld	a, (_mob_count)
	or	a, a
	jr	z, .Lev_done
	ld	b, a
	ld	c, 0
	ld	iy, _mob_f
	ld	hl, _mob_vis
.Lev_mob:
	push	bc
	push	hl
	ld	a, (hl)
	or	a, a
	jr	z, .Lev_next
	ld	a, (.Lwc)
	cp	a, (iy + FR_W)
	jr	nz, .Lev_next
	ld	a, c
	add	a, a
	ld	(.Lid), a
	ld	a, (iy + FR_RY)
	ld	(.Ly), a
	call	.Lhalf			; the feet cell
	ld	a, (iy + FR_TYPE)
	cp	a, MOB_CHICKEN
	jr	z, .Lev_next		; one cell tall: nothing in the cell above
	ld	hl, .Lid
	inc	(hl)
	ld	hl, .Ly
	dec	(hl)
	call	.Lhalf			; the cell above
.Lev_next:
	pop	hl
	pop	bc
	inc	hl
	lea	iy, iy + FR_SIZE
	inc	c
	djnz	.Lev_mob
.Lev_done:
	ld	a, (.Lne)
	pop	ix
	ret

; one half: (.Ly) its record Y, (.Lid) its id, iy its frame. Key into hl, position into a, inserted
.Lhalf:
	ld	a, (ix + K_N)
	or	a, a
	jr	nz, 1f
	ld	hl, 0
	jp	.Linsert		; an empty chunk: a = 0
1:	ld	de, (_key_tab)		; 256-aligned: e indexes it
	ld	a, (.Ly)
	ld	b, a
	ld	a, (ix + K_RUN)
	cp	a, 3
	jr	nz, .Lh_runs
	; plain: tab[x + bx] + tab[Y + by] + tab[z + bz], bytes (as sortRecords)
	ld	a, (ix + K_BX)
	add	a, (iy + FR_RX)
	ld	e, a
	ld	a, (de)
	ld	c, a
	ld	a, (ix + K_BY)
	add	a, b
	ld	e, a
	ld	a, (de)
	add	a, c
	ld	c, a
	ld	a, (ix + K_BZ)
	add	a, (iy + FR_RZ)
	ld	e, a
	ld	a, (de)
	add	a, c
	ld	hl, 0
	ld	l, a
	jr	.Lh_search
.Lh_runs:
	; the y term: the table inside ymin .. ymax (signed bytes: compared with the sign flipped)
	ld	a, (_key_ymin)
	xor	a, 0x80
	ld	c, a
	ld	a, b
	xor	a, 0x80
	cp	a, c
	jr	c, .Lh_out		; Y < ymin
	ld	c, a
	ld	a, (_key_ymax)
	xor	a, 0x80
	cp	a, c
	jr	c, .Lh_out		; ymax < Y
	ld	a, (ix + K_BY)
	add	a, b
	ld	e, a
	ld	a, (de)
	ld	hl, 0
	ld	l, a
	jr	.Lh_xz
.Lh_out:
	ld	a, (_cam_bias_y)	; gridDist[Y + cam_bias_y] - key_ly: may be below 0
	add	a, b
	ld	hl, _gridDist		; 256-aligned (sort.S)
	ld	l, a
	ld	a, (hl)
	ld	hl, 0
	ld	l, a
	ld	a, (_key_ly)
	ld	bc, 0
	ld	c, a
	or	a, a
	sbc	hl, bc
.Lh_xz:
	ld	de, (_key_tab)
	ld	bc, 0
	ld	a, (iy + FR_RX)		; the run tables: x at 0, z at CHUNK_SIZE (8)
	ld	e, a
	ld	a, (de)
	ld	c, a
	add	hl, bc
	ld	a, (iy + FR_RZ)
	add	a, 8
	ld	e, a
	ld	a, (de)
	ld	c, a
	add	hl, bc
.Lh_search:
	; below 0: first; 255 or more: last; else the binary search
	push	hl
	add	hl, hl
	pop	hl
	jr	nc, 2f
	xor	a, a
	jr	.Linsert
2:	ld	de, 255
	or	a, a
	sbc	hl, de
	add	hl, de
	jr	c, 3f
	ld	a, (ix + K_N)
	jr	.Linsert
3:	ld	(ix + K_K), l
	push	hl
	push	iy
	; the position from the last frame, if the records around it still bracket k (they are
	; sorted, so then it is the first keyed more than k); else the search
	ld	a, (.Lid)
	ld	hl, _mob_last_pos
	ld	de, 0
	ld	e, a
	add	hl, de
	push	hl
	ld	b, (hl)
	ld	a, (ix + K_N)
	cp	a, b
	jr	c, .Lp_miss		; past the records (another chunk last frame)
	ld	a, b
	or	a, a
	jr	z, 4f			; 0: nothing before it
	dec	a
	push	bc
	call	.Lkeyat
	pop	bc
	ld	c, a
	ld	a, (ix + K_K)
	cp	a, c
	jr	c, .Lp_miss		; the record before it is keyed more than k
4:	ld	a, (ix + K_N)
	cp	a, b
	jr	z, .Lp_hit		; n: nothing at it
	ld	a, b
	push	bc
	call	.Lkeyat
	pop	bc
	ld	c, a
	ld	a, (ix + K_K)
	cp	a, c
	jr	nc, .Lp_miss		; the record at it is keyed at most k
.Lp_hit:
	ld	hl, (_mob_pos_hit)
	inc	hl
	ld	(_mob_pos_hit), hl
	ld	a, b
	pop	hl
	jr	5f
.Lp_miss:
	ld	hl, (_mob_pos_miss)
	inc	hl
	ld	(_mob_pos_miss), hl
	call	.Lsearch
	pop	hl
	ld	(hl), a			; remembered for the next frame
5:	pop	iy
	pop	hl
	; fall through
; insert {a, (.Lid), hl} into the sorted events
.Linsert:
	ld	(.Lpos), a
	ld	(.Lkey), hl
	ld	a, (.Lne)
	ld	c, a
	inc	a
	ld	(.Lne), a
.Lins_loop:
	ld	a, c
	or	a, a
	jr	z, .Lins_put
	ld	de, 0
	ld	e, c
	ld	hl, _mob_ev_pos - 1
	add	hl, de
	ld	a, (.Lpos)
	cp	a, (hl)
	jr	c, .Lshift		; pos < pos[j - 1]
	jr	nz, .Lins_put
	ld	a, c			; same position: by key
	dec	a
	ld	h, a
	ld	l, 3
	mlt	hl
	ld	de, _mob_ev_key
	add	hl, de
	ld	hl, (hl)
	ld	de, (.Lkey)
	or	a, a
	sbc	hl, de
	jr	z, .Lins_put
	jp	m, .Lins_put		; key[j - 1] < key
.Lshift:
	ld	de, 0
	ld	e, c
	ld	hl, _mob_ev_pos - 1
	add	hl, de
	ld	a, (hl)
	inc	hl
	ld	(hl), a
	ld	hl, _mob_ev_id - 1
	add	hl, de
	ld	a, (hl)
	inc	hl
	ld	(hl), a
	ld	a, c
	dec	a
	ld	h, a
	ld	l, 3
	mlt	hl
	ld	de, _mob_ev_key
	add	hl, de
	ld	de, (hl)
	inc	hl
	inc	hl
	inc	hl
	ld	(hl), de
	dec	c
	jr	.Lins_loop
.Lins_put:
	ld	de, 0
	ld	e, c
	ld	hl, _mob_ev_pos
	add	hl, de
	ld	a, (.Lpos)
	ld	(hl), a
	ld	hl, _mob_ev_id
	add	hl, de
	ld	a, (.Lid)
	ld	(hl), a
	ld	h, c
	ld	l, 3
	mlt	hl
	ld	de, _mob_ev_key
	add	hl, de
	ld	de, (.Lkey)
	ld	(hl), de
	ret

; a = the key of record a (< n), as the search keys it. Clobbers c, de, hl, iy
.Lkeyat:
	ld	h, a
	ld	l, 5
	mlt	hl
	ld	de, (ix + K_REC)
	add	hl, de
	push	hl
	pop	iy
	ld	de, (_key_tab)
	ld	a, (iy + 4)
	or	a, a
	jp	m, .Lka_run
	ld	a, (iy + 0)
	add	a, (ix + K_BX)
	ld	e, a
	ld	a, (de)
	ld	c, a
	ld	a, (iy + 1)
	add	a, (ix + K_BY)
	ld	e, a
	ld	a, (de)
	add	a, c
	ld	c, a
	ld	a, (iy + 2)
	add	a, (ix + K_BZ)
	ld	e, a
	ld	a, (de)
	add	a, c
	ret
.Lka_run:
	ld	a, (ix + K_RUN)
	dec	a
	jr	nz, 1f
	ld	a, (iy + 0)
	add	a, (ix + K_BX)
	jr	2f
1:	ld	a, (iy + 2)
	add	a, (ix + K_BZ)
2:	ld	e, a
	ld	a, (de)
	ret

; the first of the n records keyed more than k, binary search (ix -> .Lkb). Returns it in a.
; Clobbers bc, de, hl, iy
.Lsearch:
	ld	de, (_key_tab)
	ld	b, 0			; lo
	ld	c, (ix + K_N)		; hi
.Lloop:
	ld	a, b
	cp	a, c
	jr	nc, .Ldone		; lo >= hi
	ld	a, c			; mid = lo + (hi - lo) / 2
	sub	a, b
	srl	a
	add	a, b
	ld	h, a			; rec + 5 mid
	ld	l, 5
	mlt	hl
	push	bc
	ld	bc, (ix + K_REC)
	add	hl, bc
	pop	bc
	push	hl
	pop	iy
	ld	a, (iy + 4)
	or	a, a
	jp	m, .Lrun		; FACE_RUN_REC
	ld	a, (iy + 0)
	add	a, (ix + K_BX)
	ld	e, a
	ld	a, (de)
	ld	l, a
	ld	a, (iy + 1)
	add	a, (ix + K_BY)
	ld	e, a
	ld	a, (de)
	add	a, l
	ld	l, a
	ld	a, (iy + 2)
	add	a, (ix + K_BZ)
	ld	e, a
	ld	a, (de)
	add	a, l
.Lkeyed:
	ld	l, a			; the key
	ld	a, c			; mid again, into h
	sub	a, b
	srl	a
	add	a, b
	ld	h, a
	ld	a, (ix + K_K)
	cp	a, l			; carry: k < key
	jr	c, .Lhi
	ld	b, h			; lo = mid + 1
	inc	b
	jr	.Lloop
.Lhi:
	ld	c, h			; hi = mid
	jr	.Lloop
.Lrun:
	ld	a, (ix + K_RUN)
	dec	a
	jr	nz, .Lrunz
	ld	a, (iy + 0)
	add	a, (ix + K_BX)
	jr	.Lrunadd
.Lrunz:
	ld	a, (iy + 2)
	add	a, (ix + K_BZ)
.Lrunadd:
	ld	e, a
	ld	a, (de)
	jr	.Lkeyed
.Ldone:
	ld	a, b
	ret

	.extern	_key_tab
	.extern	_key_bx
	.extern	_key_by
	.extern	_key_bz
	.extern	_key_run
	.extern	_key_ly
	.extern	_key_ymin
	.extern	_key_ymax
	.extern	_mob_f
	.extern	_mob_vis
	.extern	_mob_count
	.extern	_gridDist
	.extern	_cam_bias_y

	.section	.bss._mobEvents,"aw",@nobits
	.global	_mob_ev_pos, _mob_ev_id, _mob_ev_key, _mob_last_pos, _mob_pos_hit, _mob_pos_miss
_mob_last_pos:	.ds	16		; by event id: the position found last time
_mob_pos_hit:	.ds	3
_mob_pos_miss:	.ds	3
_mob_ev_pos:	.ds	16		; 2 MOB_MAX
_mob_ev_id:	.ds	16
_mob_ev_key:	.ds	48
.Lkb:	.ds	9
.Lwc:	.ds	1
.Lne:	.ds	1
.Lid:	.ds	1
.Ly:	.ds	1
.Lpos:	.ds	1
.Lkey:	.ds	3

; ---------------------------------------------------------------------------------------------
; mobProject: one mob for this frame (scene.c, mobSetup)
;
;   uint8_t mobProject(const mob_t *m, mob_frame_t *f)
;
; m: x, z, y in 1/256 world units (24 bits each; y the feet, down positive). 1: visible, f filled
; (screen x of its centre, u = the projected 1/4 unit, screen y of its feet, fog addend, window
; position, chunk-local x and z, the record Y of its feet cell). 0: outside the window, the render
; circle, the depth range or the view. Per frame inputs: mc_* (set by mobSetup), cam_sin/cos,
; cam_far, cam_horizon, radTab.
; The rotation: (d c - e s) >> 8 with |d| < 32768 (cells from the eye, 1/256) and |c|, |s| <= 128, so
; two mlt per product. The projections as torchProject: logTable/expTable, the exp index clamped,
; so any value is safe.


#define M_X	0
#define M_Z	3
#define M_Y	6
#define M_T	9
#define F_SX	0
#define F_U	3
#define F_SY	6
#define F_MAT	9
#define F_W	10
#define F_RX	11
#define F_RZ	12
#define F_RY	13
#define F_TYPE	14
#define WIN_CELLS	56		/* WINDOW * CHUNK_SIZE (chunks.h) */
#define Z_SKIN	11
#define Z_SHIRT	12
#define Z_PANTS	1

#if VIEW_X0 != 0
#error "mobRects clamps l at 0 by its sign"
#endif

	.section	.text._mobProject,"ax",@progbits
	.global	_mobProject
	.type	_mobProject,@function
_mobProject:
	push	ix
	ld	ix, 0
	add	ix, sp
	ld	iy, (ix + 6)		; m
	; ---- the window position and the chunk-local cell ----
	ld	a, (_mc_wx0)
	ld	b, a
	ld	a, (iy + M_X + 1)	; cell x
	ld	c, a
	sub	a, b
	cp	a, WIN_CELLS
	jp	nc, .Lfail
	ld	d, a			; window-local x
	ld	a, (_mc_wz0)
	ld	b, a
	ld	a, (iy + M_Z + 1)	; cell z
	ld	e, a
	sub	a, b
	cp	a, WIN_CELLS
	jp	nc, .Lfail
	rrca
	rrca
	rrca
	and	a, 0x1f
	ld	h, a
	ld	l, 7			; WINDOW
	mlt	hl
	ld	a, d
	rrca
	rrca
	rrca
	and	a, 0x1f
	add	a, l
	ld	(.Lw), a
	ld	a, c
	and	a, 7
	ld	(.Lrx), a
	ld	a, e
	and	a, 7
	ld	(.Lrz), a
	; ---- the render circle and the fog (radTab, engine.h) ----
	ld	a, (_mc_ccx)
	ld	b, a
	ld	a, c
	sub	a, b
	add	a, GRID_RANGE		; the grid index of its column
	cp	a, 2 * GRID_RANGE + 1
	jp	nc, .Lfail
	ld	hl, _radTab + RAD_CULL
	ld	bc, 0
	ld	c, a
	add	hl, bc
	ld	a, (_mc_ccz)
	ld	b, a
	ld	a, e
	sub	a, b
	jp	p, 1f
	neg
1:	cp	a, GRID_RANGE + 1
	jp	nc, .Lfail
	cp	a, (hl)
	jp	nc, .Lfail		; |dz| >= radTab[RAD_CULL + gi]
	ld	bc, RAD_FOG - RAD_CULL
	add	hl, bc
	cp	a, (hl)
	ld	a, 0
	jr	c, 2f
	ld	a, MAT_FOGGED
2:	ld	(.Lfog), a
	; ---- the feet cell ----
	ld	hl, (iy + M_Y)
	dec	hl
	ld	(.Lt), hl
	ld	a, (.Lt + 1)
	inc	a
	ld	(.Lry), a
	ld	a, (iy + M_T)
	ld	(.Lmty), a
	; ---- camera space, 1/128 units ----
	ld	hl, (iy + M_X)
	ld	de, (_mc_ex)
	or	a, a
	sbc	hl, de
	ld	(.Ldx), hl
	ld	hl, (iy + M_Z)
	ld	de, (_mc_ez)
	or	a, a
	sbc	hl, de
	ld	(.Ldz), hl
	ld	hl, (iy + M_Y)
	ld	de, (_mc_ey)
	or	a, a
	sbc	hl, de
	ld	(.Ldy), hl
	ld	hl, (.Ldx)
	ld	de, (_cam_cos)
	call	.Lsmul
	ld	(.Lp), hl
	ld	hl, (.Ldz)
	ld	de, (_cam_sin)
	call	.Lsmul
	ex	de, hl
	ld	hl, (.Lp)
	or	a, a
	sbc	hl, de
	call	.Lhi16
	ld	(.Lbx), hl		; (dx c - dz s) >> 8
	ld	hl, (.Ldx)
	ld	de, (_cam_sin)
	call	.Lsmul
	ld	(.Lp), hl
	ld	hl, (.Ldz)
	ld	de, (_cam_cos)
	call	.Lsmul
	ld	de, (.Lp)
	add	hl, de
	call	.Lhi16			; bz = (dx s + dz c) >> 8
	ld	de, NEAR_PLANE
	or	a, a
	sbc	hl, de
	jp	m, .Lfail
	add	hl, de
	ld	de, (_cam_far)
	or	a, a
	sbc	hl, de
	jp	p, .Lfail
	add	hl, de
	call	.Llog			; under the far plane: inside logTable
	ld	(.Llz), hl
	; ---- u, then the centre column, culled by the arms width ----
	ld	hl, (_mc_lu)		; logTable[512]: 4 units = 16 u (u = 1/4 unit), so u has 4 fractional bits
	ld	de, (.Llz)
	call	.Lexp
	ld	(.Lu16), hl
	add	hl, hl
	add	hl, hl
	add	hl, hl
	add	hl, hl
	call	.Lr8
	ld	(.Lu), hl		; u in whole pixels, for the culling below
	ld	hl, (.Lbx)
	ld	de, (.Llz)
	call	.Lproj
	ld	de, CENTRE_X
	add	hl, de
	ld	(.Lsx), hl
	ld	de, (.Lu)
	add	hl, de
	add	hl, de
	ld	de, VIEW_X0
	or	a, a
	sbc	hl, de
	jp	m, .Lfail		; sx + 2u < VIEW_X0
	ld	hl, (.Lsx)
	ld	de, (.Lu)
	or	a, a
	sbc	hl, de
	or	a, a
	sbc	hl, de
	ld	de, VIEW_X1
	or	a, a
	sbc	hl, de
	jp	p, .Lfail		; sx - 2u >= VIEW_X1
	; ---- the feet row: y in 1/256 against z in 1/128, one octave less ----
	ld	hl, (.Llz)
	ld	de, 3 * TABLE_LOG_STEPS
	add	hl, de
	ex	de, hl
	ld	hl, (.Ldy)
	call	.Lproj
	ld	de, (_cam_horizon)
	add	hl, de
	; ---- out ----
	ld	iy, (ix + 9)
	ld	(iy + F_SY), hl
	ld	hl, (.Lsx)
	ld	(iy + F_SX), hl
	ld	hl, (.Lu16)
	ld	(iy + F_U), hl		; 16 u
	ld	a, (.Lfog)
	ld	(iy + F_MAT), a
	ld	a, (.Lw)
	ld	(iy + F_W), a
	ld	a, (.Lrx)
	ld	(iy + F_RX), a
	ld	a, (.Lrz)
	ld	(iy + F_RZ), a
	ld	a, (.Lry)
	ld	(iy + F_RY), a
	ld	a, (.Lmty)
	ld	(iy + F_TYPE), a
	ld	a, 1
	pop	ix
	ret
.Lfail:
	xor	a, a
	pop	ix
	ret

; hl = hl * de, signed: |hl| < 32768, |de| <= 128. Clobbers af, bc, de
.Lsmul:
	ld	a, d
	xor	a, h			; bit 7: the sign of the product
	push	af
	ld	a, e
	bit	7, d
	jr	z, 1f
	neg				; |de| (-128 gives 128)
1:	ld	b, a
	bit	7, h
	jr	z, 2f
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de			; |hl|
2:	ld	c, l
	ld	l, b
	mlt	hl			; high byte * k
	ld	(.Lm + 1), hl		; .Lm + 0 stays 0: (high * k) << 8
	ld	hl, (.Lm)
	ld	d, c
	ld	e, b
	mlt	de			; low byte * k
	add	hl, de
	pop	af
	ret	p
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de
	ret

; hl = hl >> 8, arithmetic (|hl| < 2^23). Clobbers af
.Lhi16:
	ld	(.Lt), hl
	ld	a, (.Lt + 2)
	rla
	sbc	a, a
	ld	(.Lt + 3), a
	ld	hl, (.Lt + 1)
	ret

; hl = 64 a / z, signed: hl = a (|a| < 65536), de = log z. Clobbers af, bc, de
.Lproj:
	push	de
	push	hl
	add	hl, hl
	pop	hl
	jr	nc, 1f
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de			; |a|
	call	.Llog
	pop	de
	call	.Lexp
	ex	de, hl
	or	a, a
	sbc	hl, hl
	sbc	hl, de
	ret
1:	call	.Llog
	pop	de
	jr	.Lexp

; hl = expTable[log a - log z - EXP_TABLE_MIN] (x3), the index clamped to the table: hl = log a,
; de = log z. Clobbers af, de
.Lexp:
	or	a, a
	sbc	hl, de
	ld	de, -3 * EXP_TABLE_MIN
	add	hl, de
	push	hl
	add	hl, hl
	pop	hl
	jr	nc, 1f
	ld	hl, 0			; below the table
	jr	3f
1:	ld	de, 3 * (EXP_TABLE_LEN - 1) + 1
	or	a, a
	sbc	hl, de
	jr	nc, 2f
	add	hl, de
	jr	3f
2:	ld	hl, 3 * (EXP_TABLE_LEN - 1)
3:	ld	de, _expTable
	add	hl, de
	ld	hl, (hl)
	ret

; hl = (hl + 128) >> 8: an 8.8 value rounded, 0 <= hl < 2^23. Clobbers de
.Lr8:
	ld	de, 0x80
	add	hl, de
	ld	(.Lacc), hl
	ld	hl, (.Lacc + 1)		; .Lacc + 3 is never written: always 0
	ret

; hl = logTable of hl (0 .. 65535; past 0F00h by halving, as ground.S). Clobbers af, bc, de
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

; ---------------------------------------------------------------------------------------------
; mobRects: the rectangles of one half of a mob, nearest first, into out (BOX_RECT, clipped to
; the viewport as torchRect; empty ones left out). Returns how many.
;
;   uint8_t mobRects(const mob_frame_t *f, uint8_t upper, projected_box_t *out)
;
; Heights from the feet in u (1/4 unit), a band is uh = u / 2 tall. A face band is drawn before the
; rectangle it lies on (front to back: the first one covers).
; Zombie, upper: eyes (6.5-7), arms 5-6 (twice as wide), head 6-8, torso 4-6. Lower: torso 3-4, legs.
; Creeper, upper: eyes (5-5.5), mouth (4.5-5, half as wide), head 4-6. Lower: body and legs 0-4.
; Chicken, lower only: wattle, head 2-3 (half as wide), body 1-2, legs 0-1.
; mc_* tables: .Lyr + 3 k = the row k u above the feet (k 0 .. 8)

#define Z_BRICKS	8
#define Z_SNOW	7
#define Z_PLANKS	9
#define F_BODY	15
#define Z_COAL	0

.macro RECT yt, yb, w, mat
	ld	hl, (\yt)
	ld	de, (\yb)
	ld	bc, (\w)
	ld	a, \mat
	call	.Lrect
.endm

; a band: hl = the top of its parent, de = the offset down, bc = half width, a = material
.macro BAND top, off, w, mat
	ld	hl, (\top)
	ld	de, (\off)
	ld	bc, (\w)
	ld	a, \mat
	call	.Lband
.endm

	.section	.text._mobRects,"ax",@progbits
	.global	_mobRects
	.type	_mobRects,@function
_mobRects:
	push	ix
	ld	ix, 0
	add	ix, sp
	ld	iy, (ix + 6)
	ld	hl, (iy + F_SX)
	ld	(.Lsx), hl
	ld	a, (iy + F_MAT)
	ld	(.Lfog), a
	ld	a, (iy + F_TYPE)
	ld	(.Lrty), a
	ld	a, (iy + F_BODY)
	ld	(.Lbody), a
	; F_U is 16 u: every size is rounded from it (in 8.8, by reading bytes), so it changes a
	; pixel at a time
	ld	hl, (iy + F_U)
	add	hl, hl
	add	hl, hl
	add	hl, hl			; 128 u
	push	hl
	call	.Lr8
	ld	(.Luh), hl		; u / 2
	pop	hl
	add	hl, hl			; 256 u
	ld	(.Lu256), hl
	push	hl
	call	.Lr8
	ld	(.Lu), hl
	pop	hl
	add	hl, hl
	call	.Lr8
	ld	(.Lu2), hl
	ld	hl, (iy + F_SY)
	ld	(.Lsy), hl
	ld	iy, .Lyr
	ld	hl, 0x80		; 256 k u + 1/2
	ld	b, 9
.Lyloop:
	ld	(.Lacc), hl
	push	hl
	ld	hl, (.Lacc + 1)		; k u rounded (.Lacc + 3 is always 0)
	ex	de, hl
	ld	hl, (.Lsy)
	or	a, a
	sbc	hl, de
	ld	(iy + 0), hl		; the row k u above the feet
	lea	iy, iy + 3
	pop	hl
	ld	de, (.Lu256)
	add	hl, de
	djnz	.Lyloop
	ld	iy, (ix + 12)
	xor	a, a
	ld	(.Lk), a
	ld	a, (ix + 9)		; upper
	ld	c, a
	ld	a, (.Lrty)
	or	a, a
	jp	z, .Lzombie
	dec	a
	jp	z, .Lcreeper
	; chicken
	ld	a, c
	or	a, a
	jp	nz, .Lrects_done
	BAND	.Lyr + 9, .Luh, .Luh, Z_BRICKS
	RECT	.Lyr + 9, .Lyr + 6, .Luh, Z_SNOW	; head
	RECT	.Lyr + 6, .Lyr + 3, .Lu, Z_SNOW	; body
	RECT	.Lyr + 3, .Lyr, .Luh, Z_PLANKS	; legs
	jp	.Lrects_done
.Lcreeper:
	ld	a, c
	or	a, a
	jp	z, .Lcreeper_lower
	BAND	.Lyr + 18, .Luh, .Lu, Z_COAL	; eyes
	BAND	.Lyr + 18, .Lu, .Luh, Z_COAL	; mouth
	RECT	.Lyr + 18, .Lyr + 12, .Lu, (.Lbody)	; head
	jp	.Lrects_done
.Lcreeper_lower:
	RECT	.Lyr + 12, .Lyr, .Lu, (.Lbody)
	jp	.Lrects_done
.Lzombie:
	ld	a, c
	or	a, a
	jp	z, .Llower
	BAND	.Lyr + 24, .Lu, .Lu, Z_PANTS	; eyes
	RECT	.Lyr + 18, .Lyr + 15, .Lu2, Z_SKIN	; arms
	RECT	.Lyr + 24, .Lyr + 18, .Lu, Z_SKIN	; head
	RECT	.Lyr + 18, .Lyr + 12, .Lu, Z_SHIRT	; torso, upper part
	jp	.Lrects_done
.Llower:
	RECT	.Lyr + 12, .Lyr + 9, .Lu, Z_SHIRT	; torso, lower part
	RECT	.Lyr + 9, .Lyr, .Lu, Z_PANTS	; legs
.Lrects_done:
	ld	a, (.Lk)
	pop	ix
	ret

.Lband:
	add	hl, de			; t
	push	hl
	ld	de, (.Luh)
	add	hl, de			; b = t + uh
	ex	de, hl
	pop	hl
	jp	.Lrect

; a BOX_RECT of [sx - w, sx + w) x [t, b) (at least 1 x 1 before clipping) at iy, of material a
; plus the fog addend: hl = t, de = b, bc = w. Advances iy and counts it if anything is left
.Lrect:
	push	bc
	ld	c, a
	ld	a, (.Lfog)
	add	a, c
	ld	(.Lmat), a
	ex	de, hl			; hl = b, de = t
	or	a, a
	sbc	hl, de
	jr	z, 1f
	jp	p, 2f
1:	ld	hl, 1			; b <= t: one row
2:	add	hl, de
	push	de
	ld	de, VIEW_H
	or	a, a
	sbc	hl, de
	jp	m, 3f
	ld	hl, 0
3:	add	hl, de
	ld	(.Lrb), hl		; b, at most VIEW_H
	pop	hl
	push	hl
	add	hl, hl
	pop	hl
	jr	nc, 4f
	ld	hl, 0
4:	ld	(.Lrt), hl		; t, at least 0
	ld	de, (.Lrb)
	or	a, a
	sbc	hl, de
	jp	p, .Lr_none		; t >= b
	pop	bc
	ld	hl, (.Lsx)
	or	a, a
	sbc	hl, bc
	push	hl
	add	hl, hl
	pop	hl
	jr	nc, 5f
	ld	hl, VIEW_X0
5:	ld	(.Lrl), hl		; l, at least VIEW_X0
	ld	hl, 0
	or	a, a
	sbc	hl, bc			; z: w = 0
	ld	hl, (.Lsx)
	jr	nz, 6f
	inc	hl			; one column
	jr	7f
6:	add	hl, bc
7:	ld	de, VIEW_X1
	or	a, a
	sbc	hl, de
	jp	m, 8f
	ld	hl, 0
8:	add	hl, de
	ld	(.Lrr), hl		; r, at most VIEW_X1
	ex	de, hl
	ld	hl, (.Lrl)
	or	a, a
	sbc	hl, de
	ret	p			; l >= r
	ld	(iy + PB_KIND), BOX_RECT
	ld	a, (.Lmat)
	ld	(iy + PB_MAT), a
	and	a, 15
	ld	a, FACE_TOP
	jr	nz, 9f
	ld	a, FACE_XP		; coal (the creeper face): its x side is solid black
9:	ld	(iy + PB_FACES), a
	ld	hl, (.Lrl)
	ld	(iy + PB_V), hl
	ld	hl, (.Lrr)
	ld	(iy + PB_V + 3), hl
	ld	hl, (.Lrt)
	ld	(iy + PB_V + 6), hl
	ld	hl, (.Lrb)
	ld	(iy + PB_V + 9), hl
	lea	iy, iy + PB_SIZE
	ld	hl, .Lk
	inc	(hl)
	ret
.Lr_none:
	pop	bc
	ret

	.extern	_logTable
	.extern	_expTable
	.extern	_radTab
	.extern	_cam_sin
	.extern	_cam_cos
	.extern	_cam_far
	.extern	_cam_horizon

	.section	.bss._mobProject,"aw",@nobits
	.global	_mc_ex, _mc_ey, _mc_ez, _mc_lu, _mc_wx0, _mc_wz0, _mc_ccx, _mc_ccz
_mc_ex:	.ds	3
_mc_ey:	.ds	3
_mc_ez:	.ds	3
_mc_lu:	.ds	3
_mc_wx0:	.ds	1
_mc_wz0:	.ds	1
_mc_ccx:	.ds	1
_mc_ccz:	.ds	1
.Lw:	.ds	1
.Lrx:	.ds	1
.Lrz:	.ds	1
.Lry:	.ds	1
.Lmty:	.ds	1
.Lrty:	.ds	1
.Lfog:	.ds	1
.Lbody:	.ds	1
.Lmat:	.ds	1
.Lk:	.ds	1
.Lt:	.ds	4
.Lm:	.ds	4			; byte 0 is never written: always 0
.Ldx:	.ds	3
.Ldy:	.ds	3
.Ldz:	.ds	3
.Lp:	.ds	3
.Lbx:	.ds	3
.Llz:	.ds	3
.Lu:	.ds	3
.Lu16:	.ds	3
.Lu256:	.ds	3
.Lacc:	.ds	4
.Lsy:	.ds	3
.Lu2:	.ds	3
.Lsx:	.ds	3
.Lyr:	.ds	27			; the rows 0 .. 8 u above the feet
.Luh:	.ds	3
.Lrl:	.ds	3
.Lrr:	.ds	3
.Lrt:	.ds	3
.Lrb:	.ds	3
