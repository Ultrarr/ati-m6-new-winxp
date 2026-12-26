/* What the modules of ATIM6.DRV share, beside vmdisp9x's minidrv.h.
 * SPDX-License-Identifier: MIT */
#ifndef M6DRV_H
#define M6DRV_H
#include "m6info.h"

extern M6INFO FAR *m6;                  /* shared with the VxD and ATIM6DD.DLL */
extern DWORD m6_linear;                 /* its linear address */

BOOL ConnectVxD(void);                  /* modes.c */
BOOL ReadModes(void);
extern BOOL bSoftCursor;                /* pointer.c: the DIB engine draws it */
void ShowPointer(void);
void HidePointer(void);
/* a register, in one access: the compiler splits a DWORD into two */
extern void Write32( BYTE FAR *reg, DWORD v );
#pragma aux Write32 =   \
    ".386"              \
    "shl    ecx, 16"    \
    "mov    cx, ax"     \
    "mov    es:[bx], ecx" \
    parm [es bx] [cx ax] modify exact [cx];

extern DWORD Read32( BYTE FAR *reg );
#pragma aux Read32 =    \
    ".386"              \
    "mov    eax, es:[bx]" \
    "mov    edx, eax"   \
    "shr    edx, 16"    \
    parm [es bx] value [dx ax];
#define Regs() ((BYTE FAR *)MAKELP( (WORD)m6->regs_sel, (WORD)m6->regs_lin & 0xFFF ))

/* dibwait.asm: dwords, with 32-bit offsets in any selectors */
extern void __cdecl MoveFar32( WORD dsel, DWORD dofs, WORD ssel, DWORD sofs, DWORD count );
extern void __cdecl FillRing( WORD sel, DWORD ofs, DWORD count, DWORD v );

DWORD Place( DWORD at, WORD pitch );    /* accel.c */
void EngineReset( void );

/* bitmaps.c: a bitmap whose pixels may be in the video memory (VRAM in deFlags) */
#define DEVBMP_MAGIC 0x424D364Dul       /* deDriverReserved */
typedef struct {
    DIBENGINE   d;
    DWORD       place;                  /* for DST_PITCH_OFFSET and SRC_PITCH_OFFSET */
} DEVBMP;
#define IsDevBmp( p ) (((LPDIBENGINE)(p))->deType == TYPE_DIBENG && ((LPDIBENGINE)(p))->deDriverReserved == DEVBMP_MAGIC)
void FAR EvictBitmaps(void);
BOOL DDActive(void);                    /* dddrv.c: a program uses DirectDraw */
BOOL WINAPI __loadds BitBlt( LPDIBENGINE lpDst, int dx, int dy, LPDIBENGINE lpSrc, int sx, int sy,
                             WORD w, WORD h, DWORD dwRop, BYTE FAR *lpBrush, LPDRAWMODE lpMode );

void FAR WaitEngine(void);              /* dibcall.c: until the engine is idle */
VOID WINAPI __loadds BeginAccess(LPPDEVICE dev, WORD left, WORD top, WORD right, WORD bottom, WORD flags);
VOID WINAPI __loadds EndAccess(LPPDEVICE dev, WORD flags);
#endif
