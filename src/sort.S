; sortRecords: the painter sort of one chunk (chunks.c, sortChunk).
;
;   void sortRecords(int8_t (*rec)[5], int8_t (*scratch)[5], uint8_t *keys, uint8_t n,
;                    const uint8_t *tab, uint8_t bx, uint8_t by, uint8_t bz)
;
; Sorts the n records {X, Y, Z, material, exposed faces} NEAR TO FAR by the key
; tab[X + bx] + tab[Y + by] + tab[Z + bz] with 8-bit adds (tab 256-aligned). sortChunk (chunks.c)
; passes gridDist and the grid index biases: the Manhattan distance in cells (chunks.c explains
; why the low byte of the grid index is exact).
; A stable counting sort in three passes over rec, then scratch is copied back over rec. keys must
; hold n bytes. n must be 1 .. 255.
;
; Measured per sort: 74k cycles for a 153-record scene (the earlier version with 3-byte start
; pointers: 78k; with 4-byte records it took 5.3k for 7 records and 59k for 120, the same sort in
; C 7.9k and 127k, the old qsort 41k-48k and 1.1M-1.8M). About 480 cycles per record; 43k on
; average for the chunks of the test world.
;
; Speed tricks:
; - gridDist, the counts and the start indices each begin on a 256-byte boundary, so setting the
;   low byte of a register pair (ld e, a / ld l, a) indexes them with no add.
; - The biases are in .Lbias (the body may run from flash, which cannot be written),
;   read through hl while the key is made.
; - The start of each key in scratch is kept as a record index (a byte), so the starts of all 256
;   possible keys fit one page; placing a record multiplies it by REC_SIZE with mlt.
; - The prefix pass visits the keys from 0 until it has counted all n records, and for an empty key
;   only tests the count. It clears each used count as it reads it, so they are all zero again
;   for the next sort without a separate clear.
;
; ABI: arguments at sp+3 .. sp+18; IX preserved; AF BC DE HL IY clobbered.
; No apostrophes in comments: this file goes through the C preprocessor.

#include "engine.h"

#define REC_SIZE	5				/* bytes per scene record */
/* Keys are bytes: chunks.h asserts that no key of a loaded chunk exceeds 255 */

; argument offsets from sp after push ix
#define A_REC		6
#define A_SCRATCH	9
#define A_KEYS		12
#define A_N		15
#define A_TAB		18

	.assume	ADL = 1

; sortRecords is a stub in RAM that jumps through sort_entry to the body: it in RAM, or its copy in
; flash (flashcode.c: opcode fetches cost 2 cycles there, 4 from RAM). So the body must not change
; itself, and its absolute jumps within itself are rebased from obj/relocs.h
	.section	.text._sortEntry,"ax",@progbits
	.global	_sortRecords
	.type	_sortRecords,@function
_sortRecords:
	ld	hl, (_sort_entry)
	jp	(hl)

	.section	.text._sortRecords,"ax",@progbits
	.global	_sortBody, _sortBodyEnd
_sortBody:
	ld	iy, 0
	add	iy, sp
	ld	a, (iy + 18)		; the biases, for pass 1
	ld	(.Lbias), a
	ld	a, (iy + 21)
	ld	(.Lbias + 1), a
	ld	a, (iy + 24)
	ld	(.Lbias + 2), a
	push	ix

	; ---- pass 1: each key into keys[], and how many records have it ----
	; iy = record, ix = keys[i], de = tab (e = index), hl = the biases, then the counts
	; (l = key), b = left
	ld	b, (iy + A_N - 3)
	ld	ix, (iy + A_KEYS - 3)
	ld	de, (iy + A_TAB - 3)
	ld	iy, (iy + A_REC - 3)
.Lkey:
	ld	hl, .Lbias
	ld	a, (iy + 0)
	add	a, (hl)			; + bx
	ld	e, a
	ld	a, (de)
	ld	c, a
	inc	hl
	ld	a, (iy + 1)
	add	a, (hl)			; + by
	ld	e, a
	ld	a, (de)
	add	a, c
	ld	c, a
	inc	hl
	ld	a, (iy + 2)
	add	a, (hl)			; + bz
	ld	e, a
	ld	a, (de)
	add	a, c			; the key
.Lkeyed:
	ld	(ix + 0), a
	inc	ix
	ld	hl, .Lcount
	ld	l, a
	inc	(hl)
	lea	iy, iy + REC_SIZE
	djnz	.Lkey
	ld	hl, .Lcount
	jr	.Lprefix_start

	; ---- pass 2: the index in scratch where each key starts, nearest key first ----
	; Visits the keys from 0 until all n records are counted, and an empty key costs just the
	; test: its start is never read.
	; hl = counts (l = key), de = starts (e = key), c = next free record index
.Lprefix_start:
	ld	iy, 0
	add	iy, sp
	ld	de, .Lstart
	ld	c, 0
	ld	l, c
.Lprefix:
	ld	a, (hl)
	or	a, a
	jr	nz, .Lused
.Lnext:
	inc	l
	jr	.Lprefix

.Lused:
	ld	(hl), 0			; clear the count for the next sort
	ld	e, l
	ex	de, hl
	ld	(hl), c			; where this key starts
	ex	de, hl
	add	a, c
	ld	c, a			; and the next one (n <= 255: no carry)
	cp	a, (iy + A_N)
	jr	nz, .Lnext		; until every record has a place

	; ---- pass 3: copy each record to the next free place for its key ----
	; iy = record, ix = keys[i], hl = starts (l = key), de = scratch
.Lplace_start:
	ld	b, (iy + A_N)
	ld	ix, (iy + A_KEYS)
	ld	de, (iy + A_SCRATCH)
	ld	iy, (iy + A_REC)
	ld	hl, .Lstart
.Lplace:
	ld	l, (ix + 0)
	inc	ix
	ld	a, (hl)
	inc	(hl)
	push	hl
	ld	h, a
	ld	l, REC_SIZE
	mlt	hl
	add	hl, de			; scratch + REC_SIZE index
	ld	a, (iy + 0)
	ld	(hl), a
	inc	hl
	ld	a, (iy + 1)
	ld	(hl), a
	inc	hl
	ld	a, (iy + 2)
	ld	(hl), a
	inc	hl
	ld	a, (iy + 3)
	ld	(hl), a
	inc	hl
	ld	a, (iy + 4)
	ld	(hl), a
	pop	hl
	lea	iy, iy + REC_SIZE
	djnz	.Lplace

	; ---- copy scratch back over the records ----
	ld	iy, 0
	add	iy, sp
	ld	h, (iy + A_N)
	ld	l, REC_SIZE
	mlt	hl
	push	hl
	pop	bc			; REC_SIZE n bytes
	ld	de, (iy + A_REC)
	ld	hl, (iy + A_SCRATCH)
	ldir

	pop	ix
	ret
_sortBodyEnd:


	.section	.bss._sortRecords,"aw",@nobits
	.balign	256
	.global	_gridDist
_gridDist:	.zero	256		; filled by initGridDist() in chunks.c
.Lcount:	.zero	256		; records per key. Zero between sorts
.Lstart:	.zero	256		; next free record index in scratch per key
.Lbias:		.zero	3		; pass 1: bx, by, bz


