/* Device bitmaps (RC_DEVBITS): what a program makes with
 * CreateCompatibleBitmap lies in the video memory behind the screen, where
 * the chip can copy from and draw on it.
 *
 * GDI asks RealizeObject for the size of such an object, allocates it and
 * has it filled in. Behind the DIBENGINE there is also room for the pixels:
 * they go there when the video memory is needed (DirectDraw) or lost (a mode
 * set, a DOS program on the full screen), and stay there. Such a bitmap is
 * one in memory like any other, and the DIB engine draws it.
 * SPDX-License-Identifier: MIT */

#include "winhack.h"
#include <gdidefs.h>
#include <dibeng.h>

#include <string.h>
#include "minidrv.h"
#include "m6drv.h"

#define OBJ_PBITMAP     5
#define REFUSED         0ul             /* Windows 98's GDI hangs the desktop on any other answer */
#define SLOTS           96
#define ALIGN           1024ul          /* of a bitmap in video memory */
#define HOME            64              /* where the pixels go in the object */
#define LEAST           512             /* pixels: smaller ones are quicker in memory */

typedef struct {
    DWORD           at, size;           /* in video memory */
    DEVBMP FAR      *b;
} SLOT;

static SLOT slots[SLOTS];               /* by address */
static WORD used;

#pragma code_seg( _TEXT )

/* Finds room; the slot to insert before, with room at found, or SLOTS */
static DWORD found;

static WORD Find( DWORD size )
{
    DWORD   from = (m6->pitch * m6->height + 4095) & ~4095ul;
    WORD    i;

    if( used == SLOTS )
        return( SLOTS );
    for( i = 0; i < used; i++ ) {
        if( slots[i].at - from >= size )
            break;
        from = slots[i].at + slots[i].size;
    }
    if( i == used && (from > m6->vram || m6->vram - from < size) )
        return( SLOTS );
    found = from;
    return( i );
}

static void Release( DEVBMP FAR *b )
{
    WORD    i;

    for( i = 0; i < used && slots[i].b != b; i++ )
        ;
    if( i == used )
        return;
    for( used--; i < used; i++ )
        slots[i] = slots[i + 1];
}

/* All the pixels move to where they are safe. */
void FAR EvictBitmaps( void )
{
    DEVBMP FAR *b;

    if( !used )
        return;
    WaitEngine();
    while( used ) {
        used--;
        b = slots[used].b;
        MoveFar32( (WORD)((DWORD)b >> 16), (DWORD)(WORD)b + HOME, b->d.deBitsSelector, b->d.deBitsOffset,
                   slots[used].size / 4 );
        b->d.deBitsOffset   = (DWORD)(WORD)b + HOME;
        b->d.deBitsSelector = (WORD)((DWORD)b >> 16);
        b->d.deFlags       &= ~(VRAM | OFFSCREEN);
        b->d.deBeginAccess  = NULL;
        b->d.deEndAccess    = NULL;
    }
}

typedef DWORD (WINAPI *REALIZE)( LPPDEVICE, WORD, LPVOID, LPVOID, LPTEXTXFORM, LPPDEVICE );

DWORD WINAPI __loadds RealizeObject( LPPDEVICE lpDev, WORD style, LPVOID in, LPVOID out, LPTEXTXFORM xform )
{
    DEVBMP FAR  *b;
    BITMAP FAR  *bm = in;
    DWORD       size, bytes;
    WORD        pitch, i, k;

    /* Windows 98 gives the object to delete in out, with in NULL; win98rw in in */
    b = in ? in : out;
    if( style == (WORD)-OBJ_PBITMAP && b && IsDevBmp( b ) ) {
        Release( b );
        b->d.deDriverReserved = 0;
        return( 1 );
    }
    if( style == OBJ_PBITMAP && bm && !bm->bmType && !bm->bmBits &&
        bm->bmPlanes == 1 && bm->bmBitsPixel == (BYTE)wBpp ) {
        if( !wEnabled || !wBpp || DDActive() || bm->bmWidth > 2048 || bm->bmHeight > 2048 ||
            (DWORD)(WORD)bm->bmWidth * (WORD)bm->bmHeight < LEAST )
            return( REFUSED );
        pitch = (WORD)bm->bmWidth * (wBpp / 8) + M6_PITCH - 1 & ~(M6_PITCH - 1);
        size = ((DWORD)pitch * (WORD)bm->bmHeight + ALIGN - 1) & ~(ALIGN - 1);
        i = Find( size );
        if( i == SLOTS )
            return( REFUSED );
        bytes = HOME + size;
        if( !out )
            return( bytes );

        b = out;
        _fmemset( b, 0, sizeof( *b ) );
        b->d.deType         = TYPE_DIBENG;
        b->d.deWidth        = bm->bmWidth;
        b->d.deHeight       = bm->bmHeight;
        b->d.deWidthBytes   = pitch;
        b->d.deDeltaScan    = pitch;
        b->d.dePlanes       = 1;
        b->d.deBitsPixel    = (BYTE)wBpp;
        b->d.deBitsOffset   = found;
        b->d.deBitsSelector = (WORD)m6->fb_sel;
        b->d.deFlags        = VRAM | OFFSCREEN | (lpDriverPDevice->deFlags & (FIVE6FIVE | PALETTIZED));
        b->d.deVersion      = VER_DIBENG;
        b->d.deBitmapInfo   = lpDriverPDevice->deBitmapInfo;
        b->d.deBeginAccess  = BeginAccess;
        b->d.deEndAccess    = EndAccess;
        b->d.deDriverReserved = DEVBMP_MAGIC;
        b->place            = Place( found, pitch );
        for( k = used++; k > i; k-- )
            slots[k] = slots[k - 1];
        slots[i].at   = found;
        slots[i].size = size;
        slots[i].b    = b;
        BitBlt( &b->d, 0, 0, NULL, 0, 0, bm->bmWidth, bm->bmHeight, 0x42ul, NULL, NULL );   /* BLACKNESS */
        WaitEngine();                   /* GDI does not know that there was anything to wait for */
        return( bytes );
    }
    return( ((REALIZE)DIB_RealizeObjectExt)( lpDev, style, in, out, xform, lpDriverPDevice ) );
}
