/* The mouse pointer. A black and white one of up to 64 x 64 pixels is shown
 * by the chip, over the picture and without drawing in it. The DIB engine
 * draws the others, and all in modes that show each line twice.
 *
 * "HwCursor=0" in [display] of SYSTEM.INI leaves all to the DIB engine.
 *
 * Registers from the headers of the MIT-licensed DRM and X.org drivers.
 * SPDX-License-Identifier: MIT */

#include "winhack.h"
#include <gdidefs.h>
#include <dibeng.h>
#include <string.h>

#include "minidrv.h"
#include "cursor.h"
#include "m6drv.h"

#define SIZE        64
#define ROW         16                  /* bytes: 64 bits of the AND mask, 64 of the XOR mask */

BOOL bSoftCursor = FALSE;               /* the DIB engine draws the pointer */

static BOOL bHardCursor = FALSE;        /* the chip shows image[] */
static WORD wAllowed = 0xFFFF;          /* SYSTEM.INI; FFFF: not read yet */
static int  posX, posY, hotX, hotY;
static BYTE image[SIZE * ROW];

#pragma code_seg( _TEXT )

static void Switch( BOOL bOn )
{
    BYTE FAR *cntl = Regs() + R_CRTC_GEN_CNTL;
    DWORD   v = Read32( cntl ) & ~(CRTC_CUR_EN | CRTC_CUR_MODE);

    Write32( cntl, bOn ? v | CRTC_CUR_EN : v );
}

/* Beyond the left or upper edge the image starts further inside. */
static void Show( void )
{
    BYTE FAR *regs = Regs();
    int     x = posX - hotX, y = posY - hotY, cutX = 0, cutY = 0;

    if( x < 0 ) {
        cutX = x < -(SIZE - 1) ? SIZE - 1 : -x;
        x = 0;
    }
    if( y < 0 ) {
        cutY = y < -(SIZE - 1) ? SIZE - 1 : -y;
        y = 0;
    }
    Write32( regs + R_CUR_HORZ_VERT_OFF, CUR_LOCK | (DWORD)cutX << 16 | (WORD)cutY );
    Write32( regs + R_CUR_HORZ_VERT_POSN, CUR_LOCK | (DWORD)x << 16 | (WORD)y );
    Write32( regs + R_CUR_OFFSET, m6->vram + cutY * ROW );
}

/* Also after a mode set, which may lose the image and the registers */
void ShowPointer( void )
{
    BYTE FAR *regs = Regs();

    if( !bHardCursor )
        return;
    if( Read32( regs + R_CRTC_GEN_CNTL ) & CRTC_DBL_SCAN ) {
        Switch( FALSE );
        return;
    }
    WaitEngine();
    _fmemcpy( MAKELP( (WORD)m6->cur_sel, 0 ), image, sizeof( image ) );
    Write32( regs + R_CUR_CLR0, 0 );
    Write32( regs + R_CUR_CLR1, 0xFFFFFFul );
    Show();
    Switch( TRUE );
}

void HidePointer( void )
{
    Switch( FALSE );
}

/* The image in the chip's form; FALSE: not one for it */
static BOOL TakeShape( CURSORSHAPE FAR *p )
{
    BYTE FAR *and, FAR *xor;
    BYTE    *to = image, a, x;
    int     i, k;

    if( wAllowed == 0xFFFF )
        wAllowed = GetPrivateProfileInt( "display", "HwCursor", 1, "system.ini" ) != 0;
    if( !wAllowed || !m6->cur_sel || p->Planes * p->BitsPixel != 1 || p->cx > SIZE || p->cy > SIZE ||
        p->cx <= 0 || p->cy <= 0 || p->cbWidth < (p->cx + 7) / 8 || Read32( Regs() + R_CRTC_GEN_CNTL ) & CRTC_DBL_SCAN )
        return( FALSE );
    and = (BYTE FAR *)(p + 1);
    xor = and + p->cbWidth * p->cy;
    for( i = 0; i < SIZE; i++ ) {
        for( k = 0; k < SIZE / 8; k++ ) {
            a = 0xFF;                   /* outside: the screen */
            x = 0;
            if( i < p->cy && k * 8 < p->cx ) {
                a = and[k];
                x = xor[k];
                if( p->cx - k * 8 < 8 ) {
                    a |= 0xFF >> (p->cx - k * 8);
                    x &= ~(0xFF >> (p->cx - k * 8));
                }
            }
            to[k] = a;
            to[k + SIZE / 8] = x;
        }
        to += ROW;
        if( i < p->cy ) {
            and += p->cbWidth;
            xor += p->cbWidth;
        }
    }
    hotX = p->xHotSpot;
    hotY = p->yHotSpot;
    return( TRUE );
}

WORD WINAPI __loadds SetCursor_driver( CURSORSHAPE __far *lpCursor )
{
    BOOL    bHard;

    if( !wEnabled )
        return( 0 );
    bHardCursor = FALSE;                /* MoveCursor comes with interrupts */
    bHard = lpCursor && TakeShape( lpCursor );
    if( bSoftCursor && (bHard || !lpCursor) )
        DIB_SetCursorExt( NULL, lpDriverPDevice );
    bSoftCursor = lpCursor && !bHard;
    bHardCursor = bHard;
    if( bHard )
        ShowPointer();
    else
        Switch( FALSE );
    if( bSoftCursor ) {
        DIB_SetCursorExt( lpCursor, lpDriverPDevice );
        DIB_MoveCursorExt( posX, posY, lpDriverPDevice );
    }
    return( 1 );
}

void WINAPI __loadds MoveCursor( int absX, int absY )
{
    posX = absX;
    posY = absY;
    if( !wEnabled )
        return;
    if( bHardCursor )
        Show();
    else if( bSoftCursor )
        DIB_MoveCursorExt( absX, absY, lpDriverPDevice );
}

/* Exported as DISPLAY.104 */
void WINAPI __loadds CheckCursor( void )
{
    if( wEnabled && bSoftCursor )
        DIB_CheckCursorExt( lpDriverPDevice );
}
