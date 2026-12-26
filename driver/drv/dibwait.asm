;; The DIB engine's functions that may read or write a bitmap in video memory
;; without a BeginAccess for it: they wait for the drawing engine first.
;; The rest are in vmdisp9x's dibthunk.asm.
;; Also _MoveFar32, _MoveFarBytes and _FillRing, for bitmaps.c and accel.c.
;; SPDX-License-Identifier: MIT
.386

_DATA	segment public use16 'DATA'
extrn	_wPalettized : word
_DATA	ends
DGROUP	group	_DATA

_TEXT	segment	public use16 'CODE'
assume	cs:_TEXT, ds:nothing, es:nothing

extrn	WaitEngine_ : far

WAITING	macro
	push	ds
	mov	ax, DGROUP
	mov	ds, ax
	call	far ptr WaitEngine_
	pop	ds
	endm

FWD	macro	name
extrn	DIB_&name : far
public	name
name:
	WAITING
	jmp	DIB_&name
	endm

FWD	Pixel
FWD	Strblt
FWD	ScanLR
FWD	FastBorder
FWD	DibToDevice
FWD	StretchBlt
FWD	StretchDIBits

extrn	DIB_DibBltExt : far
public	DibBlt
DibBlt:
	WAITING
	mov	ax, DGROUP
	mov	es, ax
	assume	es:DGROUP
	pop	ecx
	push	_wPalettized
	push	ecx
	jmp	DIB_DibBltExt
	assume	es:nothing

;; void MoveFar32(WORD dsel, DWORD dofs, WORD ssel, DWORD sofs, DWORD count)
public	_MoveFar32
_MoveFar32 proc near
	push	bp
	mov	bp, sp
	push	ds
	push	es
	push	esi
	push	edi
	mov	es, [bp + 4]
	mov	edi, [bp + 6]
	mov	ds, [bp + 10]
	mov	esi, [bp + 12]
	mov	ecx, [bp + 16]
	cld
	db	67h
	rep movsd
	pop	edi
	pop	esi
	pop	es
	pop	ds
	pop	bp
	ret
_MoveFar32 endp

;; void FillRing(WORD sel, DWORD ofs, DWORD count, DWORD v)
public	_FillRing
_FillRing proc near
	push	bp
	mov	bp, sp
	push	es
	push	edi
	mov	es, [bp + 4]
	mov	edi, [bp + 6]
	mov	ecx, [bp + 10]
	mov	eax, [bp + 14]
	cld
	db	67h
	rep stosd
	pop	edi
	pop	es
	pop	bp
	ret
_FillRing endp

;; void MoveFarBytes(WORD dsel, DWORD dofs, WORD ssel, DWORD sofs, DWORD bytes)
public	_MoveFarBytes
_MoveFarBytes proc near
	push	bp
	mov	bp, sp
	push	ds
	push	es
	push	esi
	push	edi
	mov	es, [bp + 4]
	mov	edi, [bp + 6]
	mov	ds, [bp + 10]
	mov	esi, [bp + 12]
	mov	ecx, [bp + 16]
	shr	ecx, 2
	cld
	db	67h
	rep movsd
	mov	ecx, [bp + 16]
	and	ecx, 3
	db	67h
	rep movsb
	pop	edi
	pop	esi
	pop	es
	pop	ds
	pop	bp
	ret
_MoveFarBytes endp

_TEXT	ends
end
