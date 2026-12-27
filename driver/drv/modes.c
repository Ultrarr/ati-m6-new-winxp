/*****************************************************************************

Copyright (c) 2022  Michal Necasek
              2023  Philip Kelley
              2023-2024 Jaroslav Hensl

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

*****************************************************************************/

/* Finding the mini-VDD, reading the BIOS's list of modes and setting them.
 * The registration with the VDD and the order of its calls are from
 * vmdisp9x; the modes themselves are set with VBE. */

#include "winhack.h"
#include <gdidefs.h>
#include <dibeng.h>
#include <valmode.h>
#include <minivdd.h>
#include <string.h>

#include "minidrv.h"
#include "dpmi.h"
#include "m6drv.h"

WORD wScreenX       = 0;
WORD wScreenY       = 0;
WORD BitBltDevProc  = 0;
WORD wPDeviceFlags  = 0;

M6INFO FAR *m6      = NULL;
DWORD m6_linear     = 0;

static DWORD reg_eax, reg_esi;

/* On Entry:
 * EAX   = Function code (VDD_DRIVER_REGISTER)
 * EBX   = This VM's handle
 * ECX   = Size of all visible scanlines in bytes
 * EDX   = Zero to tell VDD to try virtualizing
 * ES:DI = Pointer to function called when switching
 *         back from fullscreen.
 *
 * On Return:
 * EAX   = Amount of video memory used by VDD in bytes,
 *         or function code if VDD call failed.
 */
extern DWORD CallVDDRegister( WORD Function, WORD wPitch, WORD wHeight, void _far *fRHR );
#pragma aux CallVDDRegister =       \
    ".386"                          \
    "movzx  eax, ax"                \
    "movzx  edx, dx"                \
    "mul    edx"                    \
    "mov    ecx, eax"               \
    "movzx  eax, bx"                \
    "movzx  ebx, OurVMHandle"       \
    "movzx  edi, di"                \
    "xor    edx, edx"               \
    "call   dword ptr VDDEntryPoint"\
    "mov    edx, eax"               \
    "shr    edx, 16"                \
    parm [bx] [ax] [dx] [es di] modify [cx];

/* VBE function 4F02h: set mode bx. Works from the VDD's callback too: the
 * code is in locked memory and no buffer is passed. */
extern WORD VBESetMode( WORD wMode );
#pragma aux VBESetMode =            \
    "mov    ax, 4F02h"              \
    "int    10h"                    \
    parm [bx] value [ax] modify [cx dx si di es];

/* VBE function 4F06h, BL = 2: set the bytes of a line; the BIOS says in BX
 * what it took. 0: failed. */
extern WORD VBESetPitch( WORD wBytes );
#pragma aux VBESetPitch =           \
    "mov    ax, 4F06h"              \
    "mov    bx, 2"                  \
    "int    10h"                    \
    "sub    ax, 004Fh"              \
    "cmp    ax, 1"                  \
    "sbb    ax, ax"                 \
    "and    ax, bx"                 \
    parm [cx] value [ax] modify [bx cx dx si di es];

/* DPMI function 0300h: a real mode interrupt with these registers */
typedef struct {
    DWORD edi, esi, ebp, zero, ebx, edx, ecx, eax;
    WORD  flags, es, ds, fs, gs, ip, cs, sp, ss;
} RMREGS;
extern WORD DPMIRealInt( WORD wInt, RMREGS FAR *lpRegs );
#pragma aux DPMIRealInt =           \
    ".386"                          \
    "movzx  edi, di"                \
    "xor    cx, cx"                 \
    "mov    ax, 0300h"              \
    "int    31h"                    \
    "sbb    ax, ax"                 \
    parm [bx] [es di] value [ax] modify [cx];

/* 32-bit fill of a flat selector */
extern void FillFar32( WORD wSel, DWORD dwBytes );
#pragma aux FillFar32 =             \
    ".386"                          \
    "push   edi"                    \
    "shl    ecx, 16"                \
    "mov    cx, bx"                 \
    "shr    ecx, 2"                 \
    "xor    edi, edi"               \
    "xor    eax, eax"               \
    "cld"                           \
    "db     67h"                    \
    "rep    stosd"                  \
    "pop    edi"                    \
    parm [es] [cx bx] modify [ax cx];

#pragma code_seg( _INIT )

/* An LDT data selector for memory in the shared arena, 0: none left */
static WORD MakeSelector( DWORD dwLinear, DWORD dwSize )
{
    WORD    wSel = DPMI_AllocLDTDesc( 1 );

    if( wSel ) {
        DPMI_SetSegBase( wSel, dwLinear );
        DPMI_SetSegLimit( wSel, dwSize - 1 );
    }
    return( wSel );
}

BOOL ConnectVxD( void )
{
    WORD    wSel;

    _asm {
        .386
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        mov     eax, VDD_REGISTER_DISPLAY_DRIVER_INFO
        movzx   ebx, OurVMHandle
        call    dword ptr VDDEntryPoint
        mov     reg_eax, eax
        mov     reg_esi, esi
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
    }
    if( reg_eax != 0x364D5441ul )       /* not our mini-VDD */
        return( FALSE );
    m6_linear = reg_esi;
    wSel = MakeSelector( m6_linear, M6_PAGES * 4096ul );
    if( !wSel )
        return( FALSE );
    m6 = (M6INFO FAR *)MAKELP( wSel, 0 );
    if( m6->version != M6_VERSION )
        return( FALSE );
    m6->fb_sel   = MakeSelector( m6->fb_lin, m6->vram );
    m6->regs_sel = MakeSelector( m6->regs_lin & ~0xFFFul, M6_REGS + 0x1000 );
    m6->cur_sel  = MakeSelector( m6->fb_lin + m6->vram, 0x1000 );
    if( m6->bm_pages )                  /* behind the page table */
        m6->ring_sel = MakeSelector( m6->bm_lin + 4096, (m6->bm_pages - 1) * 4096 );
    return( m6->fb_sel && m6->regs_sel );
}

static BOOL VBE( RMREGS FAR *r, WORD ax, WORD cx, WORD seg )
{
    _fmemset( r, 0, sizeof( *r ) );
    r->eax = ax;
    r->ecx = cx;
    r->es  = seg;                       /* ES:DI = seg:0 */
    return( !DPMIRealInt( 0x10, r ) && (WORD)r->eax == 0x004F );
}

/* The packed-pixel modes with a linear frame buffer at 8, 16 (565) and
 * 32 bpp that the engine can draw in, into m6->modes. */
BOOL ReadModes( void )
{
    static RMREGS   r;
    static WORD     list[128];
    DWORD           mem;
    BYTE FAR        *buf;
    WORD            seg, i, n, pitch;

    if( m6->nmodes )
        return( TRUE );
    mem = GlobalDosAlloc( 1024 );
    if( !mem )
        return( FALSE );
    buf = (BYTE FAR *)MAKELP( LOWORD( mem ), 0 );
    seg = HIWORD( mem );

    _fmemset( buf, 0, 512 );
    _fmemcpy( buf, "VBE2", 4 );
    n = 0;
    if( VBE( &r, 0x4F00, 0, seg ) ) {
        /* The list is in the buffer or in the BIOS: read it through a
         * selector for its segment. */
        WORD    off = *(WORD FAR *)(buf + 14), lseg = *(WORD FAR *)(buf + 16);
        WORD    sel = AllocSelector( LOWORD( mem ) );

        if( sel ) {
            SetSelectorBase( sel, (DWORD)lseg << 4 );
            SetSelectorLimit( sel, 0xFFFF );
            for( i = 0; i < 127; i++ ) {
                list[i] = ((WORD FAR *)MAKELP( sel, off ))[i];
                if( list[i] == 0xFFFF )
                    break;
            }
            list[i] = 0xFFFF;
            FreeSelector( sel );
            for( i = 0; list[i] != 0xFFFF && n < M6_MODES; i++ ) {
                M6MODE FAR *m = &m6->modes[n];

                _fmemset( buf, 0, 256 );
                if( !VBE( &r, 0x4F01, list[i], seg ) || (*(WORD FAR *)buf & 0x99) != 0x99 )
                    continue;           /* supported, colour, graphics, linear */
                m->vbe   = list[i];
                m->pitch = *(WORD FAR *)(buf + 16);
                m->w     = *(WORD FAR *)(buf + 18);
                m->h     = *(WORD FAR *)(buf + 20);
                m->bpp   = buf[25];
                pitch = (m->pitch + M6_PITCH - 1) & ~(M6_PITCH - 1);
                m->set_pitch = pitch != m->pitch;
                m->pitch = pitch;
                if( (DWORD)m->pitch * m->h > m6->vram )
                    continue;
                if( m->bpp == 8 && buf[27] != 4 )
                    continue;
                if( m->bpp == 16 && buf[33] != 6 )      /* green: 5 is 555 */
                    continue;
                if( m->bpp != 8 && m->bpp != 16 && m->bpp != 32 )
                    continue;
                n++;
            }
        }
    }
    GlobalDosFree( LOWORD( mem ) );
    m6->nmodes = n;
    return( n != 0 );
}

/* Take a mode descriptor and change it to be a valid mode if it isn't
 * already. Return zero if it needed fixing. */
WORD FixModeInfo( LPMODEDESC lpMode )
{
    WORD    i, bpp = 0;

    for( i = 0; i < (WORD)m6->nmodes; i++ ) {
        M6MODE FAR *m = &m6->modes[i];
        if( m->w == lpMode->xRes && m->h == lpMode->yRes && m->bpp == lpMode->bpp )
            return( 1 );
    }
    /* 640x480 at the depth asked for, or the first depth there is: not every
     * BIOS has modes with 8 bpp */
    lpMode->xRes = 640;
    lpMode->yRes = 480;
    for( i = 0; i < (WORD)m6->nmodes; i++ ) {
        M6MODE FAR *m = &m6->modes[i];
        if( m->w != 640 || m->h != 480 )
            continue;
        if( m->bpp == lpMode->bpp )
            return( 0 );
        if( !bpp )
            bpp = m->bpp;
    }
    lpMode->bpp = bpp;
    return( 0 );
}

#pragma code_seg( _TEXT )

/* Set a mode of the list. When coming back from full screen bFullSet is
 * zero: the globals still hold. */
static int SetDisplayMode( WORD wXRes, WORD wYRes, int bFullSet )
{
    M6MODE FAR *m = m6->modes;
    WORD        i;

    for( i = 0; m->w != wXRes || m->h != wYRes || m->bpp != wBpp; m++ )
        if( ++i >= (WORD)m6->nmodes )
            return( 0 );

    WaitEngine();
    /* Inform the VDD that the mode is about to change. */
    CallVDD( VDD_PRE_MODE_CHANGE );
    if( m6->ring ) {                    /* hal/ starts it again */
        Write32( Regs() + R_CP_CSQ_CNTL, 0 );
        m6->ring = 0;
    }
    if( VBESetMode( m->vbe | 0x4000 ) != 0x004F )
        return( 0 );
    if( m->set_pitch && VBESetPitch( m->pitch ) != m->pitch )
        return( 0 );
    m6->busy   = 0;
    m6->reinit = 1;
    Write32( Regs() + R_OV0_SCALE_CNTL, 0 );
    m6->width  = m->w;
    m6->height = m->h;
    m6->bpp    = m->bpp;
    m6->pitch  = m->pitch;
    EngineReset();

    if( bFullSet ) {
        wScreenX = m->w;
        wScreenY = m->h;
        BitBltDevProc = 0;
        wPDeviceFlags = MINIDRIVER | VRAM | OFFSCREEN;
        if( wBpp == 16 )
            wPDeviceFlags |= FIVE6FIVE;
    }
    ShowPointer();
    return( 1 );
}

static void ClearVisibleScreen( void )
{
    FillFar32( (WORD)m6->fb_sel, m6->pitch * m6->height );
}

#pragma code_seg( _INIT )

int PhysicalEnable( void )
{
    if( !SetDisplayMode( wScrX, wScrY, 1 ) )
        return( 0 );

    /* It is not fatal if this fails. */
    CallVDDRegister( VDD_DRIVER_REGISTER, (WORD)m6->pitch, wScreenY, RestoreDesktopMode );

    /* Let the VDD know that the mode changed. */
    CallVDD( VDD_POST_MODE_CHANGE );
    CallVDD( VDD_SAVE_DRIVER_STATE );
    ClearVisibleScreen();
    return( 1 );
}

/* Check if the requested mode can be set. Must be exported by name,
 * recommended ordinal 700.
 * NB: Can be called when the driver is not the current display driver.
 */
#pragma aux ValidateMode loadds;    /* __loadds not operational due to prototype in valmode.h */
UINT WINAPI __loadds ValidateMode( DISPVALMODE FAR *lpValMode )
{
    MODEDESC    mode;

    if( !m6 || !m6->nmodes )
        return( VALMODE_NO_WRONGDRV );
    mode.xRes = lpValMode->dvmXRes;
    mode.yRes = lpValMode->dvmYRes;
    mode.bpp  = lpValMode->dvmBpp;
    return( FixModeInfo( &mode ) ? VALMODE_YES : VALMODE_NO_NOMEM );
}

#pragma code_seg( _TEXT )

/* Called by the VDD in order to restore the video state when switching back
 * to the system VM. Function is in locked memory (_TEXT segment).
 * NB: Must reload DS, but apparently need not save/restore DS.
 */
#pragma aux RestoreDesktopMode loadds;
void __far RestoreDesktopMode( void )
{
    SetDisplayMode( wScreenX, wScreenY, 0 );
    if( wBpp == 8 )
        SetRAMDAC_far( 0, 256, lpColorTable );

    /* Clear the busy flag. Quite important. */
    lpDriverPDevice->deFlags &= ~BUSY;

    /* Poke the VDD now that everything is restored. */
    CallVDD( VDD_SAVE_DRIVER_STATE );
    ClearVisibleScreen();
}
