;; BitBlt as GDI calls it. What programs do most is done here at once: the
;; same fill or raster operation as before, or a copy from the screen or a
;; bitmap in the video memory.
;; accel.c does everything else, and says in fast_* what the engine's
;; registers are ready for. Also _SendRegs and _Runs for accel.c.
;; SPDX-License-Identifier: MIT
.386

DE_FLAGS	equ 1Ch			; DIBENGINE.deFlags
BUSY		equ 10h
VRAM		equ 8000h
TYPE_DIBENG	equ 5250h
DE_WIDTH	equ 2			; and the height behind it
DE_RESERVED	equ 2Ch
DEVBMP_MAGIC	equ 424D364Dh
DEVBMP_PLACE	equ 30h			; m6drv.h
BRUSH_BITS	equ 78
M6_BUSY		equ 38h			; M6INFO
M6_OWNER	equ 3Ch
M6_RING		equ 40h
M6_RING_AT	equ 44h
M6_RING_SEL	equ 24h
OWNER_GDI	equ 2
R_CP_RB_WPTR	equ 714h
R_SRC_Y_X	equ 1434h
R_DST_Y_X	equ 1438h
R_DP_GUI_MASTER_CNTL equ 146Ch
R_DP_BRUSH_FRGD_CLR equ 147Ch
R_DP_CNTL	equ 16C0h

_DATA	segment public use16 'DATA'
extrn	_lpDriverPDevice : dword
extrn	_m6 : dword
extrn	_wEnabled : word
extrn	_bSoftCursor : word
extrn	_bLost : word
extrn	_fifo : word			; free entries, at least
extrn	_ring_free : dword
extrn	_now_cntl : dword, _now_fg : dword, _now_px : dword
extrn	_now_to : dword, _now_from : dword, _screen_place : dword
extrn	_now_dir : word
extrn	_fast_regs : dword		; the registers, far
extrn	_fast_limit : dword		; the screen: width, height, each + 8000h
extrn	_fast_kind : word		; the last operation: 0 no brush, 1 plain, 2 a pattern, -1 not for here
extrn	_fast_rop : word
extrn	_fast_brush : dword		; its first dword
extrn	_fast_mask : dword		; of a colour
extrn	_fast_px : word			; dwords of a pattern
extrn	_fast_cntl : dword
extrn	_copy_cntl : dword		; for SRCCOPY to the screen
from_limit	dd 0
_DATA	ends
DGROUP	group	_DATA

_TEXT	segment	public use16 'CODE'
assume	cs:_TEXT, ds:DGROUP, es:nothing

extrn	BITBLTC : far

;; BOOL WINAPI BitBlt(dst, dx, dy, src, sx, sy, w, h, rop, brush, mode)
BRUSH	equ dword ptr [bp + 0Ah]
ROP	equ word ptr [bp + 10h]
W_H	equ dword ptr [bp + 12h]	; h, then w
SX_SY	equ dword ptr [bp + 16h]
SRC	equ dword ptr [bp + 1Ah]
DX_DY	equ dword ptr [bp + 1Eh]
DST	equ dword ptr [bp + 22h]

public	BITBLT
BITBLT	proc far
	push	bp
	mov	bp, sp
	push	ds
	mov	ax, DGROUP
	mov	ds, ax
	mov	eax, DST
	cmp	eax, _lpDriverPDevice
	jne	no
	mov	ax, _bLost
	or	ax, _bSoftCursor
	jnz	no
	cmp	_wEnabled, ax
	je	no
	les	bx, _lpDriverPDevice
	test	byte ptr es:[bx + DE_FLAGS], BUSY
	jnz	no
	les	bx, _m6
	cmp	dword ptr es:[bx + M6_OWNER], OWNER_GDI
	jne	no
	mov	eax, _screen_place
	cmp	eax, _now_to
	jne	no
	;; x and y at once: on the screen, and not empty
	mov	eax, DX_DY
	mov	edx, W_H
	lea	ecx, [edx - 10001h]
	or	ecx, eax
	or	ecx, edx
	lea	ebx, [eax + edx]
	or	ecx, ebx
	test	ecx, 80008000h
	jnz	no
	mov	ecx, _fast_limit
	sub	ecx, ebx
	not	ecx
	test	ecx, 80008000h
	jnz	no
	rol	eax, 16			; y in the upper half
	rol	edx, 16
	mov	cx, ROP
	cmp	cx, 0CCh
	je	copy
	cmp	cx, _fast_rop
	jne	no
	mov	ecx, _fast_cntl
	cmp	ecx, _now_cntl
	jne	no
	cmp	_now_dir, 3
	jne	no
	cmp	_fast_kind, 1
	jb	ready			; without a brush
	ja	pattern
	cmp	word ptr BRUSH + 2, 0
	je	no
	les	bx, BRUSH
	mov	ecx, es:[bx]
	cmp	ecx, _fast_brush
	jne	no
	mov	ecx, es:[bx + BRUSH_BITS]
	and	ecx, _fast_mask
	cmp	ecx, _now_fg
	je	ready
	les	bx, _m6
	cmp	dword ptr es:[bx + M6_RING], 0
	jne	no
	sub	_fifo, 3
	jb	full
	mov	_now_fg, ecx
	mov	dword ptr es:[bx + M6_BUSY], 1
	les	bx, _fast_regs
	mov	es:[bx + R_DP_BRUSH_FRGD_CLR], ecx
	jmp	short start

pattern:
	cmp	_fast_kind, 2
	jne	no
	cmp	word ptr BRUSH + 2, 0
	je	no
	les	bx, BRUSH
	mov	ecx, es:[bx]
	cmp	ecx, _fast_brush
	jne	no
	push	si
	push	di
	mov	si, offset DGROUP:_now_px
	lea	di, [bx + BRUSH_BITS]
	mov	cx, _fast_px
	cld
	repe cmpsd
	pop	di
	pop	si
	jne	no

ready:
	les	bx, _m6
	cmp	dword ptr es:[bx + M6_RING], 0
	jne	ring
	sub	_fifo, 2
	jb	full
	mov	dword ptr es:[bx + M6_BUSY], 1
	les	bx, _fast_regs
start:
	mov	es:[bx + R_DST_Y_X], eax
	mov	es:[bx + R_DST_Y_X + 4], edx
done:
	mov	ax, 1
	pop	ds
	pop	bp
	retf	32

full:
	mov	_fifo, 0
no:
	pop	ds
	pop	bp
	jmp	BITBLTC

	;; the same into the command processor's ring
ring:
	cmp	_ring_free, 4
	jb	no
	mov	ecx, es:[bx + M6_RING_AT]
	add	ecx, 3
	cmp	ecx, es:[bx + M6_RING]
	jae	no
	sub	_ring_free, 3
	mov	dword ptr es:[bx + M6_BUSY], 1
	mov	es:[bx + M6_RING_AT], ecx
	push	es:[bx + M6_RING_SEL]
	pop	es
	mov	dword ptr es:[ecx * 4 - 12], 10000h or (R_DST_Y_X / 4)
	mov	es:[ecx * 4 - 8], eax
	mov	es:[ecx * 4 - 4], edx
	les	bx, _fast_regs
	mov	es:[bx + R_CP_RB_WPTR], ecx
	jmp	done

copy:
	mov	ecx, _copy_cntl
	cmp	ecx, _now_cntl
	jne	no
	mov	ecx, SRC
	cmp	ecx, DST
	jne	bitmap
	mov	ecx, _fast_limit
	mov	from_limit, ecx
	mov	ecx, _screen_place
from:
	cmp	ecx, _now_from
	jne	no
	;; is the source all there? w and h are right already
	mov	ecx, SX_SY
	mov	ebx, ecx
	add	ebx, W_H
	or	ecx, ebx
	test	ecx, 80008000h
	jnz	no
	mov	ecx, from_limit
	sub	ecx, ebx
	not	ecx
	test	ecx, 80008000h
	jnz	no
	mov	ecx, SX_SY
	rol	ecx, 16
	;; overlapping: from the end that is not overwritten first
	mov	bx, 3
	cmp	eax, ecx
	jbe	forward
	push	eax
	mov	eax, SRC
	cmp	eax, DST
	pop	eax
	jne	forward
	xor	bx, bx
	lea	eax, [eax + edx - 10001h]
	lea	ecx, [ecx + edx - 10001h]
forward:
	cmp	bx, _now_dir
	jne	no
	les	bx, _m6
	cmp	dword ptr es:[bx + M6_RING], 0
	jne	copy_ring
	sub	_fifo, 3
	jb	full
	mov	dword ptr es:[bx + M6_BUSY], 1
	les	bx, _fast_regs
	mov	es:[bx + R_SRC_Y_X], ecx
	jmp	start

	;; one of bitmaps.c in the video memory
bitmap:
	cmp	word ptr SRC + 2, 0
	je	no
	les	bx, SRC
	cmp	word ptr es:[bx], TYPE_DIBENG
	jne	no
	cmp	dword ptr es:[bx + DE_RESERVED], DEVBMP_MAGIC
	jne	no
	test	word ptr es:[bx + DE_FLAGS], VRAM
	jz	no
	mov	ecx, es:[bx + DE_WIDTH]
	rol	ecx, 16
	add	ecx, 80008000h
	mov	from_limit, ecx
	mov	ecx, es:[bx + DEVBMP_PLACE]
	jmp	from

copy_ring:
	cmp	_ring_free, 5
	jb	no
	push	eax
	mov	eax, es:[bx + M6_RING_AT]
	add	eax, 4
	cmp	eax, es:[bx + M6_RING]
	jae	copy_no
	sub	_ring_free, 4
	mov	dword ptr es:[bx + M6_BUSY], 1
	mov	es:[bx + M6_RING_AT], eax
	push	es:[bx + M6_RING_SEL]
	pop	es
	mov	dword ptr es:[eax * 4 - 16], 20000h or (R_SRC_Y_X / 4)
	mov	es:[eax * 4 - 12], ecx
	pop	dword ptr es:[eax * 4 - 8]
	mov	es:[eax * 4 - 4], edx
	les	bx, _fast_regs
	mov	es:[bx + R_CP_RB_WPTR], eax
	jmp	done
copy_no:
	pop	eax
	jmp	no
BITBLT	endp

;; void SendRegs(void near *from, void near *end): packets of type 0 into the
;; registers; there is room for all
public	_SendRegs
_SendRegs proc near
	push	bp
	mov	bp, sp
	push	es
	push	esi
	push	edi
	mov	si, [bp + 4]
	mov	cx, [bp + 6]
	les	bx, _fast_regs
	cld
next:
	lodsd
	mov	di, ax
	shr	eax, 16
	and	di, 1FFFh
	shl	di, 2
	add	di, bx
value:
	mov	edx, [si]
	add	si, 4
	mov	es:[di], edx
	add	di, 4
	dec	ax
	jns	value
	cmp	si, cx
	jb	next
	pop	edi
	pop	esi
	pop	es
	pop	bp
	ret
_SendRegs endp

;; WORD Runs(RUNS near *r, WORD far *to, WORD step, WORD n)
;; The next runs of pixels of a slanted line, each a box: DST_Y_X and
;; DST_HEIGHT_WIDTH at to, which goes on by step bytes; with a step they are
;; packets, their first dword before to. n at most; returns how
;; many it has made. r is as in accel.c.
RUN_AT	equ dword ptr [si]		; y and x
RUN_LEFT	equ dword ptr [si + 4]		; pixels
RUN_REST	equ dword ptr [si + 8]
RUN_MINUS	equ dword ptr [si + 12]
RUN_PLUS	equ dword ptr [si + 16]
RUN_LONG	equ dword ptr [si + 20]		; pixels of the shorter runs
RUN_BOX	equ dword ptr [si + 24]		; their height and width
RUN_UNIT	equ dword ptr [si + 28]		; one pixel more
RUN_BACK	equ dword ptr [si + 32]		; -1: the line goes left or up, along its runs
RUN_NEXT	equ dword ptr [si + 36]		; from the end of a run to the next
public	_Runs
_Runs	proc near
	push	bp
	mov	bp, sp
	push	es
	push	esi
	push	edi
	mov	si, [bp + 4]
	les	di, [bp + 6]
	mov	cx, [bp + 12]
	push	ebp
	mov	bp, [bp + 10]
	push	cx
	mov	ebx, RUN_AT
	mov	eax, RUN_REST
	cmp	RUN_LEFT, 0
	je	runs_end
next_run:
	mov	edx, RUN_BOX
	push	ecx
	mov	ecx, RUN_LONG
	sub	eax, RUN_MINUS
	jnc	short_one
	add	eax, RUN_PLUS
	add	edx, RUN_UNIT
	inc	ecx
short_one:
	sub	RUN_LEFT, ecx
	pop	ecx
	jbe	last_run
put_run:
	cmp	RUN_BACK, 0
	jne	backward
	test	bp, bp
	jz	forth
	mov	dword ptr es:[di - 4], 10000h or (R_DST_Y_X / 4)
forth:
	mov	es:[di], ebx
	mov	es:[di + 4], edx
	add	ebx, edx
	add	ebx, RUN_NEXT
	add	di, bp
	dec	cx
	jnz	next_run
	jmp	short runs_end
backward:
	sub	ebx, edx
	test	bp, bp
	jz	back_put
	mov	dword ptr es:[di - 4], 10000h or (R_DST_Y_X / 4)
back_put:
	mov	es:[di], ebx
	mov	es:[di + 4], edx
	add	ebx, RUN_NEXT
	add	di, bp
	dec	cx
	jnz	next_run
	jmp	short runs_end
last_run:
	push	ecx			; it is shorter by what is too much
	mov	ecx, RUN_LEFT
	imul	ecx, RUN_UNIT
	add	edx, ecx
	pop	ecx
	mov	RUN_LEFT, 0
	cmp	RUN_BACK, 0
	je	last_put
	sub	ebx, edx
last_put:
	test	bp, bp
	jz	last_at
	mov	dword ptr es:[di - 4], 10000h or (R_DST_Y_X / 4)
last_at:
	mov	es:[di], ebx
	mov	es:[di + 4], edx
	dec	cx
runs_end:
	mov	RUN_AT, ebx
	mov	RUN_REST, eax
	pop	ax
	sub	ax, cx
	pop	ebp
	pop	edi
	pop	esi
	pop	es
	pop	bp
	ret
_Runs	endp

_TEXT	ends
end
