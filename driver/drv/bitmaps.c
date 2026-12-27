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

    /* the selector may come with another RPL than when the object was made */
    for( i = 0; i < used && ((DWORD)slots[i].b | 0x30000ul) != ((DWORD)b | 0x30000ul); i++ )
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
            goto memory;
        pitch = (WORD)bm->bmWidth * (wBpp / 8) + M6_PITCH - 1 & ~(M6_PITCH - 1);
        size = ((DWORD)pitch * (WORD)bm->bmHeight + ALIGN - 1) & ~(ALIGN - 1);
        i = Find( size );
        if( i == SLOTS )
            goto memory;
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
        /* Without MINIDRIVER a bitmap of 32 bits has no flag left once it moves
         * to memory. The DIB engine then refuses GetDIBits, and Windows 98,
         * which saves device bitmaps that way before a mode set, crashes. */
        b->d.deFlags        = VRAM | OFFSCREEN | (lpDriverPDevice->deFlags & (MINIDRIVER | FIVE6FIVE | PALETTIZED));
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

memory:                                 /* a bitmap as without RC_DEVBITS, by the DIB engine */
    return( ((REALIZE)DIB_RealizeObjectExt)( lpDev, style, in, out, xform, lpDriverPDevice ) );
}

#define DBB_SET     1
#define DBB_GET     2
typedef DWORD (WINAPI *BITS)( LPDIBENGINE, DWORD, DWORD, LPSTR );   /* the header has BOOL */
extern void __cdecl MoveFarBytes( WORD dsel, DWORD dofs, WORD ssel, DWORD sofs, DWORD bytes );

/* Get- and SetBitmapBits. The caller's lines are as wide as the bitmap, those
 * here a multiple of 8 pixels, and the DIB engine copies them as they are.
 * Windows 98 saves all device bitmaps this way before a mode set. */
DWORD WINAPI __loadds BitmapBits( LPDIBENGINE lpDev, DWORD flags, DWORD count, LPSTR bits )
{
    DWORD   line = ((DWORD)lpDev->deWidth * lpDev->deBitsPixel + 15) / 16 * 2, here, there, n, left = count;
    WORD    y, sel = (WORD)((DWORD)bits >> 16);

    WaitEngine();
    if( !IsDevBmp( lpDev ) || line == lpDev->deWidthBytes || !bits || (flags != DBB_SET && flags != DBB_GET) )
        return( ((BITS)DIB_BitmapBits)( lpDev, flags, count, bits ) );
    here = lpDev->deBitsOffset;
    there = (WORD)(DWORD)bits;
    for( y = 0; y < lpDev->deHeight && left; y++ ) {
        n = left < line ? left : line;
        if( flags == DBB_GET )
            MoveFarBytes( sel, there, lpDev->deBitsSelector, here, n );
        else
            MoveFarBytes( lpDev->deBitsSelector, here, sel, there, n );
        here += lpDev->deWidthBytes;
        there += line;
        left -= n;
    }
    return( count - left );
}
