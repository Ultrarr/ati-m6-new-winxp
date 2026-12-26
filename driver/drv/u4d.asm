; __U4M and __U4D: Open Watcom's helpers for long arithmetic, done at once by
; a 386. __U4M: DX:AX = DX:AX * CX:BX.
; __U4D: DX:AX / CX:BX, quotient in DX:AX, remainder in CX:BX.
.386p
_TEXT segment word public use16 'CODE'
    assume cs:_TEXT
    public __U4D
    public __U4M
__U4M proc near
    shl   edx, 16
    mov   dx, ax
    shl   ecx, 16
    mov   cx, bx
    imul  edx, ecx
    mov   eax, edx
    shr   edx, 16
    ret
__U4M endp
__U4D proc near
    push  esi
    shl   edx, 16
    mov   dx, ax
    mov   eax, edx
    shl   ecx, 16
    mov   cx, bx
    mov   esi, ecx
    xor   edx, edx
    div   esi
    mov   bx, dx
    shr   edx, 16
    mov   cx, dx
    mov   edx, eax
    shr   edx, 16
    pop   esi
    ret
__U4D endp
_TEXT ends
end
