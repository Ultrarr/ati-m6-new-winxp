/*****************************************************************************

Copyright (c) 2023 Jaroslav Hensl <emulator@emulace.cz>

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

/* The 16-bit half of DirectDraw: describes the card to DDRAW and passes on
 * the callbacks of ATIM6DD.DLL (hal/atim6dd.c). */

#include "winhack.h"
#include <gdidefs.h>
#include <dibeng.h>
#include "minidrv.h"
#include "ddrawi.h"
#include <string.h>
#include "m6drv.h"

/* In the memory of the VxD, so that DDRAW can read it at any time */
typedef struct {
    DDHALINFO_t                 info;
    VIDMEM_t                    heap[2];
    DDHAL_DDCALLBACKS_t         dd;
    DDHAL_DDSURFACECALLBACKS_t  surf;
    DDHAL_DDPALETTECALLBACKS_t  pal;
    DDHAL_DDEXEBUFCALLBACKS_t   exe;
    DDHALMODEINFO_t             modes[M6_MODES];
    DWORD                       fourcc[9];
} HALDATA;

static const DD32BITDRIVERDATA_t dll = { "atim6dd.dll", "DriverInit", 0 };
static LPDDHAL_SETINFO SetInfo = NULL;

#define HAL ((HALDATA FAR *)((BYTE FAR *)m6 + M6_HAL_OFS))

DWORD __loadds __far __fastcall DestroyDriver( LPDDHAL_DESTROYDRIVERDATA d )
{
    d->ddRVal = DD_OK;
    SetInfo = NULL;
    return( DDHAL_DRIVER_HANDLED );
}

#pragma code_seg( _INIT )

static void SetRop( DWORD FAR *rops, BYTE rop )
{
    rops[rop / 32] |= 1ul << (rop % 32);
}

BOOL DDCreateDriverObject( int bReset )
{
    HALDATA FAR *h = HAL;
    M6CB32 FAR  *cb = &m6->cb;
    DWORD       used;
    WORD        i;

    if( !SetInfo || !m6->width )
        return( FALSE );

    _fmemset( h, 0, sizeof( *h ) );
    h->info.dwSize               = sizeof( h->info );
    h->info.lpDDCallbacks        = &h->dd;
    h->info.lpDDSurfaceCallbacks = &h->surf;
    h->info.lpDDPaletteCallbacks = &h->pal;
    h->info.lpDDExeBufCallbacks  = &h->exe;
    h->info.hInstance            = cb->hInstance;
    h->info.lpPDevice            = lpDriverPDevice;
    h->info.dwFlags              = DDHALINFO_ISPRIMARYDISPLAY | DDHALINFO_MODEXILLEGAL;

    h->info.dwModeIndex = 0xFFFFFFFFul;
    for( i = 0; i < (WORD)m6->nmodes; i++ ) {
        M6MODE FAR          *m = &m6->modes[i];
        DDHALMODEINFO_t FAR *d = &h->modes[i];

        d->dwWidth  = m->w;
        d->dwHeight = m->h;
        d->lPitch   = m->pitch;
        d->dwBPP    = m->bpp;
        if( m->bpp == 8 )
            d->wFlags = DDMODEINFO_PALETTIZED;
        else {
            d->dwRBitMask = m->bpp == 16 ? 0xF800ul : 0xFF0000ul;
            d->dwGBitMask = m->bpp == 16 ? 0x07E0ul : 0x00FF00ul;
            d->dwBBitMask = m->bpp == 16 ? 0x001Ful : 0x0000FFul;
        }
        if( m->w == (WORD)m6->width && m->h == (WORD)m6->height && m->bpp == (WORD)m6->bpp ) {
            LPDDPIXELFORMAT f = &h->info.vmiData.ddpfDisplay;

            h->info.dwModeIndex = i;
            f->dwSize        = sizeof( *f );
            f->dwFlags       = DDPF_RGB | (m->bpp == 8 ? DDPF_PALETTEINDEXED8 : 0);
            f->dwRGBBitCount = m->bpp;
            f->dwRBitMask    = d->dwRBitMask;
            f->dwGBitMask    = d->dwGBitMask;
            f->dwBBitMask    = d->dwBBitMask;
        }
    }
    h->info.dwNumModes = m6->nmodes;
    h->info.lpModeInfo = h->modes;

    /* the screen and a heap in all the memory behind it */
    used = (m6->pitch * m6->height + 4095) & ~4095ul;
    h->info.vmiData.fpPrimary       = m6->fb_lin;
    h->info.vmiData.dwDisplayWidth  = m6->width;
    h->info.vmiData.dwDisplayHeight = m6->height;
    h->info.vmiData.lDisplayPitch   = m6->pitch;
    h->info.vmiData.dwOffscreenAlign = M6_PITCH;
    h->info.vmiData.dwOverlayAlign   = M6_PITCH;
    h->info.vmiData.dwTextureAlign   = M6_PITCH;
    h->info.vmiData.dwZBufferAlign   = M6_PITCH;
    h->info.vmiData.dwNumHeaps      = 1;
    h->info.vmiData.pvmList         = h->heap;
    h->heap[0].dwFlags = VIDMEM_ISLINEAR;
    h->heap[0].fpStart = m6->fb_lin + used;
    h->heap[0].fpEnd   = m6->fb_lin + m6->vram - 1;

    h->info.ddCaps.dwSize         = sizeof( h->info.ddCaps );
    h->info.ddCaps.dwCaps         = DDCAPS_GDI | DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_COLORKEY;
    h->info.ddCaps.dwCKeyCaps     = DDCKEYCAPS_SRCBLT;
    h->info.ddCaps.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP;
    SetRop( h->info.ddCaps.dwRops, 0xCC );          /* SRCCOPY */
    if( cb->UpdateOverlay ) {
        /* YUY2 UYVY YV12 IYUV, for textures DXT1 to DXT5 */
        static const DWORD fourcc[9] = { 0x32595559ul, 0x59565955ul, 0x32315659ul, 0x56555949ul, 0x31545844ul,
                                         0x32545844ul, 0x33545844ul, 0x34545844ul, 0x35545844ul };

        h->info.ddCaps.dwCaps    |= DDCAPS_OVERLAY | DDCAPS_OVERLAYFOURCC | DDCAPS_OVERLAYSTRETCH;
        h->info.ddCaps.dwCKeyCaps |= DDCKEYCAPS_DESTOVERLAY | DDCKEYCAPS_DESTOVERLAYONEACTIVE;
        h->info.ddCaps.dwFXCaps  |= DDFXCAPS_OVERLAYSHRINKX | DDFXCAPS_OVERLAYSHRINKXN | DDFXCAPS_OVERLAYSHRINKY |
                                    DDFXCAPS_OVERLAYSHRINKYN | DDFXCAPS_OVERLAYSTRETCHX | DDFXCAPS_OVERLAYSTRETCHXN |
                                    DDFXCAPS_OVERLAYSTRETCHY | DDFXCAPS_OVERLAYSTRETCHYN;
        h->info.ddCaps.ddsCaps.dwCaps      |= DDSCAPS_OVERLAY;
        h->info.ddCaps.dwMaxVisibleOverlays = 1;
        h->info.ddCaps.dwMinOverlayStretch  = 250;      /* thousandths */
        h->info.ddCaps.dwMaxOverlayStretch  = 16000;
        h->info.ddCaps.dwNumFourCCCodes     = cb->d3d_global ? 9 : 4;
        _fmemcpy( h->fourcc, fourcc, sizeof( fourcc ) );
        h->info.lpdwFourCC = h->fourcc;
    }
    if( cb->d3d_global ) {
        if( m6->agp || m6->pci_pt ) {
            VIDMEM_t FAR *v = &h->heap[1];

            h->info.vmiData.dwNumHeaps = 2;
            v->dwFlags = VIDMEM_ISLINEAR;
            v->ddsCaps.dwCaps = v->ddsCapsAlt.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_FRONTBUFFER |
                DDSCAPS_PRIMARYSURFACE | DDSCAPS_OFFSCREENPLAIN | DDSCAPS_OVERLAY | DDSCAPS_ZBUFFER |
                DDSCAPS_3DDEVICE | DDSCAPS_FLIP;
            if( m6->agp ) {
                v->dwFlags |= VIDMEM_ISNONLOCAL;
                v->fpStart = 0;
                v->fpEnd = M6_AGP_SIZE - 1;
                h->info.ddCaps.dwCaps2 |= DDCAPS2_NONLOCALVIDMEM;
                h->info.ddCaps.ddsCaps.dwCaps |= DDSCAPS_NONLOCALVIDMEM;
            } else {
                /* Without a chipset miniport DDRAW drops ISNONLOCAL heaps.
                 * The VxD has already backed this linear heap with RAM. */
                v->fpStart = m6->tex_lin;
                v->fpEnd = m6->tex_lin + m6->tex_bytes - 1;
            }
        }
        h->info.ddCaps.dwCaps         |= DDCAPS_3D | DDCAPS_BLTDEPTHFILL;
        h->info.ddCaps.dwCaps2        |= 0x1000;              /* wider than the screen */
        h->info.ddCaps.dwZBufferBitDepths = DDBD_16 | DDBD_32;
        h->info.ddCaps.ddsCaps.dwCaps |= DDSCAPS_3DDEVICE | DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER | DDSCAPS_MIPMAP;
        *(DWORD FAR *)&h->info.lpD3DGlobalDriverData = cb->d3d_global;
        *(DWORD FAR *)&h->info.lpD3DHALCallbacks     = cb->d3d_callbacks;
    }

    if( cb->GetDriverInfo ) {
        *(DWORD FAR *)&h->info.GetDriverInfo = cb->GetDriverInfo;
        h->info.dwFlags |= DDHALINFO_GETDRIVERINFOSET | 0x00000008ul;   /* GETDRIVERINFO2: also DirectX 8's questions */
    }

    h->dd.dwSize   = sizeof( h->dd );
    h->surf.dwSize = sizeof( h->surf );
    h->pal.dwSize  = sizeof( h->pal );
    h->exe.dwSize  = sizeof( h->exe );
    h->dd.DestroyDriver = (LPDDHAL_DESTROYDRIVER)DestroyDriver;

#define CB32( set, flag, name ) if( cb->name ) { \
        *(DWORD FAR *)&h->set.name = cb->name; h->set.dwFlags |= flag; }
    CB32( dd,   DDHAL_CB32_CANCREATESURFACE,     CanCreateSurface )
    CB32( dd,   DDHAL_CB32_CREATESURFACE,        CreateSurface )
    CB32( dd,   DDHAL_CB32_WAITFORVERTICALBLANK, WaitForVerticalBlank )
    CB32( dd,   DDHAL_CB32_FLIPTOGDISURFACE,     FlipToGDISurface )
    CB32( dd,   DDHAL_CB32_SETEXCLUSIVEMODE,     SetExclusiveMode )
    CB32( surf, DDHAL_SURFCB32_DESTROYSURFACE,   DestroySurface )
    CB32( surf, DDHAL_SURFCB32_LOCK,             Lock )
    CB32( surf, DDHAL_SURFCB32_UNLOCK,           Unlock )
    CB32( surf, DDHAL_SURFCB32_BLT,              Blt )
    CB32( surf, DDHAL_SURFCB32_GETBLTSTATUS,     GetBltStatus )
    CB32( surf, DDHAL_SURFCB32_FLIP,             Flip )
    CB32( surf, DDHAL_SURFCB32_GETFLIPSTATUS,    GetFlipStatus )
    CB32( surf, DDHAL_SURFCB32_SETCOLORKEY,      SetColorKey )
    CB32( surf, DDHAL_SURFCB32_UPDATEOVERLAY,    UpdateOverlay )
    CB32( surf, DDHAL_SURFCB32_SETOVERLAYPOSITION, SetOverlayPosition )
#undef CB32

    return( SetInfo( &h->info, bReset ) );
}

BOOL DDActive( void )
{
    return( SetInfo != NULL );
}

BOOL DDGet32BitDriverName( DD32BITDRIVERDATA_t FAR *d )
{
    _fmemcpy( d, &dll, sizeof( dll ) );
    d->dwContext = m6_linear;
    return( TRUE );
}

BOOL DDNewCallbackFns( DCICMD_t FAR *cmd )
{
    EvictBitmaps();                     /* DirectDraw gets all the video memory */
    SetInfo = ((LPDDHALDDRAWFNS)cmd->dwParam1)->lpSetInfo;
    return( TRUE );
}

void DDGetVersion( DDVERSIONDATA_t FAR *v )
{
    _fmemset( v, 0, sizeof( *v ) );
    v->dwHALVersion = DD_RUNTIME_VERSION;
}

DWORD DDHinstance( void )
{
    return( m6->cb.hInstance );
}
