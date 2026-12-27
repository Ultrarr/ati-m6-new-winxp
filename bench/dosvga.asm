; DOSVGA.COM: run it in a DOS window. It calls the card's BIOS as programs do
; (INT 10h, text modes: for others Windows 98 gives the program the whole
; screen) and looks whether the desktop's mode stays in the card's
; CRTC_GEN_CNTL. Says PASS or FAIL, also to port E9h.
;
; DOSVGA /F: sets a graphics mode with INT 10h, for which the system gives the
; program the whole screen, and text again; now the card must follow. After it
; the desktop has to come back: run DOSVGA once more.
;
;   wasm -q dosvga.asm; wlink format dos com file dosvga.obj name DOSVGA.COM
        .386
_TEXT   segment use16 para public 'CODE'
        assume  cs:_TEXT, ds:_TEXT, es:_TEXT, ss:_TEXT
        org     100h
start:
        ; the first ATI card on buses 0 to 3 that is a display controller
        mov     ebx, 80000000h
next:   mov     eax, ebx
        call    pci
        cmp     ax, 1002h
        jne     no
        shr     eax, 16
        mov     chip, ax
        mov     al, 8
        call    pcireg
        shr     eax, 24
        cmp     al, 3
        je      found
no:     add     ebx, 100h
        cmp     ebx, 80040000h
        jb      next
        mov     si, offset nocard
        jmp     fail

found:  mov     al, 14h             ; BAR 1: the ports
        call    pcireg
        mov     dx, ax
        and     dx, 0FF00h
        mov     al, 1Ch             ; CRTC_GEN_CNTL of a Rage
        mov     bx, chip
        cmp     bh, 47h
        je      rage
        cmp     bx, 4C59h           ; of a Radeon: LY, LZ, QY, QZ
        jae     radeon
        cmp     bh, 4Ch
        je      rage
radeon: mov     al, 50h
rage:   mov     dl, al
        mov     port, dx

        call    look
        mov     before, eax
        mov     si, offset was
        call    say
        mov     eax, before
        call    hex

        cmp     byte ptr ds:[80h], 0
        jne     full

        mov     di, offset modes
again:  mov     ax, [di]
        mov     bx, [di+2]
        push    di
        xor     cx, cx
        mov     es, cx
        pushf                       ; not INT: some systems answer that
        call    dword ptr es:[40h]  ; themselves in a window
        push    cs
        pop     es
        push    cs
        pop     ds
        pop     di
        call    look
        cmp     eax, before
        jne     lost
        add     di, 4
        cmp     di, offset endmode
        jb      again
        mov     ax, 3
        int     10h
        mov     si, offset pass
        call    say
        mov     ax, 4C00h
        int     21h

full:   mov     ax, 4F02h
        mov     bx, 111h
        int     10h
        call    wait1
        call    look
        push    eax
        mov     ax, 3
        int     10h
        call    wait1
        mov     si, offset now
        call    say
        pop     eax
        push    eax
        call    hex
        mov     si, offset now
        call    say
        call    look
        push    eax
        call    hex
        pop     eax
        pop     ecx
        mov     si, offset bad2
        cmp     eax, before         ; Windows 98 is back in the window
        je      back
        test    eax, 01000000h      ; or text: not the extended mode
        jnz     fail
back:   test    ecx, 01000000h
        jz      fail
        mov     si, offset pass
        call    say
        mov     ax, 4C00h
        int     21h

wait1:  mov     ah, 0               ; one second
        int     1Ah
        mov     bx, dx
w1:     mov     ah, 0
        int     1Ah
        sub     dx, bx
        cmp     dx, 18
        jb      w1
        ret

lost:   push    eax
        mov     ax, 3
        int     10h
        mov     si, offset now
        call    say
        pop     eax
        call    hex
        mov     si, offset bad
fail:   call    say
        mov     ax, 4C01h
        int     21h

pcireg: xor     ah, ah
        movzx   eax, ax
        or      eax, ebx
pci:    mov     dx, 0CF8h
        out     dx, eax
        mov     dl, 0FCh
        in      eax, dx
        ret

; the mode's bits: extended mode on, pixel width
look:   mov     dx, port
        in      eax, dx
        and     eax, 03000700h
        ret

hex:    mov     cx, 8
        mov     ebx, eax
h1:     rol     ebx, 4
        mov     al, bl
        and     al, 15
        cmp     al, 10
        sbb     al, 69h
        das
        call    put
        loop    h1
        mov     al, 13
        call    put
        mov     al, 10
put:    out     0E9h, al
        mov     dl, al
        mov     ah, 2
        int     21h
        ret

say:    lodsb
        or      al, al
        jz      said
        call    put
        jmp     say
said:   ret

modes   dw      3, 0
        dw      83h, 0
        dw      3, 0
endmode label   word
was     db      'DOSVGA: CRTC_GEN_CNTL ', 0
now     db      'DOSVGA: now ', 0
pass    db      'DOSVGA: PASS', 13, 10, 0
bad     db      'DOSVGA: FAIL, the desktop lost its mode', 13, 10, 0
bad2    db      'DOSVGA: FAIL, the card does not follow the full screen', 13, 10, 0
nocard  db      'DOSVGA: FAIL, no ATI card', 13, 10, 0
chip    dw      0
port    dw      0
before  dd      0
_TEXT   ends
        end     start
