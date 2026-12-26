/*****************************************************************************

Copyright (c) 2022  Michal Necasek
              2023  Jaroslav Hensl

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

/* The few drawing functions that are not passed straight to the DIB engine
 * (reference/vmdisp9x/dibthunk.asm does that), and the wait for the
 * drawing engine before the DIB engine touches the screen. */

#include "winhack.h"
#include <gdidefs.h>
#include <dibeng.h>
#include <minivdd.h>

#include "minidrv.h"
#include "cursor.h"
#include "m6drv.h"

#pragma code_seg( _TEXT )

/* A register at one go: the compiler splits a DWORD into two */
extern DWORD ReadReg( WORD wSel, WORD wOfs );
#pragma aux ReadReg =               \
    ".386"                          \
    "mov    eax, es:[bx]"           \
    "mov    edx, eax"               \
    "shr    edx, 16"                \
    parm [es] [bx];
extern void WriteReg( WORD wSel, WORD wOfs, DWORD v );
#pragma aux WriteReg =              \
    ".386"                          \
    "shl    edx, 16"                \
    "mov    dx, ax"                 \
    "mov    es:[bx], edx"           \
    parm [es] [bx] [dx ax] modify [dx];

/* Only the 32-bit half starts the engine, and says so in m6->busy. */
void FAR WaitEngine( void )
{
    WORD    sel, ofs;
    long    n;

    if( !m6->busy )
        return;
    sel = (WORD)m6->regs_sel;
    ofs = (WORD)m6->regs_lin & 0xFFF;
    for( n = 0; n < 2000000l && ReadReg( sel, ofs + R_RBBM_STATUS ) & RBBM_ACTIVE; n++ )
        ;
    /* what is drawn may still be in the chip's cache */
    WriteReg( sel, ofs + R_RB3D_DSTCACHE_CTLSTAT, DC_FLUSH_ALL );
    for( n = 0; n < 2000000l && ReadReg( sel, ofs + R_RB3D_DSTCACHE_CTLSTAT ) & DC_BUSY; n++ )
        ;
    m6->busy = 0;
}

VOID WINAPI __loadds BeginAccess( LPPDEVICE dev, WORD left, WORD top, WORD right, WORD bottom, WORD flags )
{
    WaitEngine();
    DIB_BeginAccess( dev, left, top, right, bottom, flags );
}

VOID WINAPI __loadds EndAccess( LPPDEVICE dev, WORD flags )
{
    DIB_EndAccess( dev, flags );
}

void WINAPI __loadds MoveCursor( int absX, int absY )
{
    if( wEnabled )
        DIB_MoveCursorExt( absX, absY, lpDriverPDevice );
}

WORD WINAPI __loadds SetCursor_driver( CURSORSHAPE __far *lpCursor )
{
    if( !wEnabled )
        return( 0 );
    DIB_SetCursorExt( lpCursor, lpDriverPDevice );
    return( 1 );
}

/* Exported as DISPLAY.104 */
void WINAPI __loadds CheckCursor( void )
{
    if( wEnabled )
        DIB_CheckCursorExt( lpDriverPDevice );
}

DWORD WINAPI __loadds ExtTextOut( LPDIBENGINE lpDestDev, WORD wDestXOrg, WORD wDestYOrg, LPRECT lpClipRect,
                                  LPSTR lpString, int wCount, LPFONTINFO lpFontInfo, LPDRAWMODE lpDrawMode,
                                  LPTEXTXFORM lpTextXForm, LPSHORT lpCharWidths, LPRECT lpOpaqueRect, WORD wOptions )
{
    return( DIB_ExtTextOut( lpDestDev, wDestXOrg, wDestYOrg, lpClipRect, lpString, wCount, lpFontInfo,
                            lpDrawMode, lpTextXForm, lpCharWidths, lpOpaqueRect, wOptions ) );
}
