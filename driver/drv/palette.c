/*****************************************************************************

Copyright (c) 2022  Michal Necasek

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

/* The palette at 8 bpp, through the VGA DAC ports: VBE modes leave the
 * DAC at 6 bits a component. */

#include "winhack.h"
#include <gdidefs.h>
#include <dibeng.h>

#include "minidrv.h"

extern void OutB( WORD wPort, BYTE bVal );
#pragma aux OutB = "out dx, al" parm [dx] [al];

#pragma code_seg( _TEXT )

void __far SetRAMDAC_far( UINT bStart, UINT bCount, RGBQUAD FAR *lpPal )
{
    OutB( 0x3C8, bStart );
    for( lpPal += bStart; bCount--; lpPal++ ) {
        OutB( 0x3C9, lpPal->rgbRed >> 2 );
        OutB( 0x3C9, lpPal->rgbGreen >> 2 );
        OutB( 0x3C9, lpPal->rgbBlue >> 2 );
    }
}

UINT WINAPI __loadds SetPalette( UINT wStartIndex, UINT wNumEntries, LPVOID lpPalette )
{
    /* Let the DIB engine do what it can. */
    DIB_SetPaletteExt( wStartIndex, wNumEntries, lpPalette, lpDriverPDevice );
    if( !(lpDriverPDevice->deFlags & BUSY) )
        SetRAMDAC_far( wStartIndex, wNumEntries, lpColorTable );
    return( 0 );
}
