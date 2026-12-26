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
#include "m6drv.h"

#pragma code_seg( _TEXT )

/* Whoever gives the engine work says so in m6->busy. */
void FAR WaitEngine( void )
{
    BYTE FAR *regs;
    DWORD   path;
    long    n;

    if( !m6->busy )
        return;
    regs = Regs();
    for( n = 0; n < 2000000l; n++ )
        if( (!m6->ring || Read32( regs + R_CP_RB_RPTR ) == m6->ring_at) && !(Read32( regs + R_RBBM_STATUS ) & RBBM_ACTIVE) )
            break;
    /* what is drawn may still be in the chip's cache, and what was there
     * before in the buffer for the CPU's reads */
    path = Read32( regs + R_HOST_PATH_CNTL );
    Write32( regs + R_RB3D_DSTCACHE_CTLSTAT, DC_FLUSH_ALL );
    for( n = 0; n < 2000000l && Read32( regs + R_RB3D_DSTCACHE_CTLSTAT ) & DC_BUSY; n++ )
        ;
    Write32( regs + R_HOST_PATH_CNTL, path | HDP_INVALIDATE );
    Write32( regs + R_HOST_PATH_CNTL, path );
    m6->busy = 0;
}

VOID WINAPI __loadds BeginAccess( LPPDEVICE dev, WORD left, WORD top, WORD right, WORD bottom, WORD flags )
{
    WaitEngine();
    if( dev == lpDriverPDevice )        /* no pointer to take off a bitmap */
        DIB_BeginAccess( dev, left, top, right, bottom, flags );
}

VOID WINAPI __loadds EndAccess( LPPDEVICE dev, WORD flags )
{
    if( dev == lpDriverPDevice )
        DIB_EndAccess( dev, flags );
}

DWORD WINAPI __loadds ExtTextOut( LPDIBENGINE lpDestDev, WORD wDestXOrg, WORD wDestYOrg, LPRECT lpClipRect,
                                  LPSTR lpString, int wCount, LPFONTINFO lpFontInfo, LPDRAWMODE lpDrawMode,
                                  LPTEXTXFORM lpTextXForm, LPSHORT lpCharWidths, LPRECT lpOpaqueRect, WORD wOptions )
{
    WaitEngine();                       /* for a bitmap in video memory */
    return( DIB_ExtTextOut( lpDestDev, wDestXOrg, wDestYOrg, lpClipRect, lpString, wCount, lpFontInfo,
                            lpDrawMode, lpTextXForm, lpCharWidths, lpOpaqueRect, wOptions ) );
}
