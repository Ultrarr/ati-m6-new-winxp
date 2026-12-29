/* ATIM6XP.DLL, DirectDraw: what DXG.SYS asks about the card and its video
 * memory. The work itself is in hal/atim6dd.c and hal/atim6ov.c, which
 * Windows 98 has too; drv/dddrv.c describes the card there.
 *
 * Addresses of surfaces are offsets into the video memory here. DXG.SYS
 * holds the lock of the screen during these calls, so GDI and DirectDraw never
 * use the engine at the same time.
 * SPDX-License-Identifier: MIT */
#include "m6hal.h"

DWORD milliseconds(void)
{
    static LONGLONG each;               /* counts of a millisecond */
    LONGLONG t;

    if (!each) {
        EngQueryPerformanceFrequency(&each);
        each = each >= 1000 ? each / 1000 : 1;
    }
    EngQueryPerformanceCounter(&t);
    return (DWORD)(t / each);
}

/* ------------------------------------------------------------ surfaces */

static DDPIXELFORMAT display;

const DDPIXELFORMAT *format_of(LPDDRAWI_DDRAWSURFACE_LCL s)
{
    const DDPIXELFORMAT *f = &s->lpGbl->ddpfSurface;
    return f->dwFlags ? f : &display;
}

DWORD bytes_of(LPDDRAWI_DDRAWSURFACE_LCL s)
{
    const DDPIXELFORMAT *f = format_of(s);
    if (f->dwFlags & DDPF_FOURCC)
        return yuv_format(f) && yuv_format(f) != PLANAR ? 2 : 0;
    return f->dwRGBBitCount / 8;
}

/* DXG.SYS does not know how much memory these take. */
DWORD WINAPI CreateSurface(LPDDHAL_CREATESURFACEDATA d)
{
    for (DWORD i = 0; i < d->dwSCnt; i++) {
        LPDDRAWI_DDRAWSURFACE_GBL g = d->lplpSList[i]->lpGbl;
        const DWORD format = yuv_format(format_of(d->lplpSList[i]));

        if (!format)
            continue;
        g->lPitch = (LONG)((g->wWidth * (format == PLANAR ? 1 : 2) + M6_PITCH - 1) & ~(M6_PITCH - 1ul));
        g->dwBlockSizeX = (DWORD)g->lPitch;
        g->dwBlockSizeY = format == PLANAR ? g->wHeight * 3 / 2 : g->wHeight;
        g->fpVidMem = DDHAL_PLEASEALLOC_BLOCKSIZE;
        d->lpDDSurfaceDesc->lPitch = g->lPitch;
        d->lpDDSurfaceDesc->dwFlags |= DDSD_PITCH;
    }
    d->ddRVal = DD_OK;
    return NOTHANDLED;                  /* DXG.SYS takes them from the heap */
}

DWORD WINAPI DestroySurface(LPDDHAL_DESTROYSURFACEDATA d)
{
    overlay_hide(d->lpDDSurface);
    d->ddRVal = DD_OK;
    return NOTHANDLED;
}

/* No Direct3D yet: its half of atim6dd.c's work. */
void leave_3d(void) { in_3d = 0; }
void texels_change(void) { }
BOOL depth_fill(LPDDRAWI_DDRAWSURFACE_LCL z, const RECTL *r, DWORD value) { return FALSE; }
void blocks_for_lock(LPDDRAWI_DDRAWSURFACE_LCL l, BOOL locked) { }
BOOL copy_blocks(LPDDRAWI_DDRAWSURFACE_LCL to, const RECTL *d, LPDDRAWI_DDRAWSURFACE_LCL from, const RECTL *s) { return FALSE; }
BOOL d3d_can_create(LPDDSURFACEDESC s) { return FALSE; }

/* draw.c keeps in mind what it has put into the engine's registers */
static DWORD WINAPI blt(LPDDHAL_BLTDATA d)
{
    DWORD r = Blt(d);
    registers_lost();
    return r;
}

/* -------------------------------------------- the memory for a program */

static DWORD WINAPI map_memory(PDD_MAPMEMORYDATA d)
{
    PDEV *p = (PDEV *)d->lpDD->dhpdev;
    VIDEO_SHARE_MEMORY v = { d->hProcess, 0, m6->vram, NULL };
    VIDEO_SHARE_MEMORY_INFORMATION r;

    d->ddRVal = DD_OK;
    if (d->bMap) {
        if (ask(p->miniport, IOCTL_VIDEO_SHARE_VIDEO_MEMORY, &v, sizeof v, &r, sizeof r))
            d->fpProcess = (FLATPTR)r.VirtualAddress;
        else
            d->ddRVal = DDERR_GENERIC;
    } else {
        v.RequestedVirtualAddress = (PVOID)d->fpProcess;
        if (!ask(p->miniport, IOCTL_VIDEO_UNSHARE_VIDEO_MEMORY, &v, sizeof v, NULL, 0))
            d->ddRVal = DDERR_GENERIC;
    }
    return HANDLED;
}

/* A program takes the whole screen. GDI has nothing in the heap. */
static DWORD WINAPI set_exclusive(PDD_SETEXCLUSIVEMODEDATA d)
{
    d->ddRVal = DD_OK;
    return HANDLED;
}

/* ------------------------------------------------------------- the card */

static DWORD WINAPI driver_info(PDD_GETDRIVERINFODATA d)
{
    static const GUID nt = { 0x6FE9ECDE, 0xDF89, 0x11D1, { 0x9D, 0xB0, 0x00, 0x60, 0x08, 0x27, 0x71, 0xBA } };
    DD_NTCALLBACKS cb = { .dwSize = sizeof cb, .dwFlags = DDHAL_NTCB32_SETEXCLUSIVEMODE | DDHAL_NTCB32_FLIPTOGDISURFACE,
                          .SetExclusiveMode = set_exclusive, .FlipToGDISurface = FlipToGDISurface };
    const DWORD *a = (const DWORD *)&d->guidInfo, *b = (const DWORD *)&nt;

    d->ddRVal = DDERR_CURRENTLYNOTAVAIL;
    if (a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3]) {
        d->dwActualSize = sizeof cb;
        memcpy(d->lpvData, &cb, min(sizeof cb, d->dwExpectedSize));
        d->ddRVal = DD_OK;
    }
    return HANDLED;
}

/* Called twice: for the counts, then with room for the heap and the codes. */
BOOL APIENTRY DrvGetDirectDrawInfo(DHPDEV dhpdev, DD_HALINFO *h, DWORD *heaps, VIDEOMEMORY *heap, DWORD *codes, DWORD *fourcc)
{
    static const DWORD formats[4] = { MAKEFOURCC('Y', 'U', 'Y', '2'), MAKEFOURCC('U', 'Y', 'V', 'Y'),
                                      MAKEFOURCC('Y', 'V', '1', '2'), MAKEFOURCC('I', 'Y', 'U', 'V') };
    PDEV *p = (PDEV *)dhpdev;
    const DWORD used = (p->mode.ScreenStride * p->mode.VisScreenHeight + 4095) & ~4095ul;
    const BOOL room = used + 4096 <= m6->vram;
    VIDEOMEMORYINFO *v = &h->vmiData;

    if (!p->fb)
        return FALSE;
    memset(h, 0, sizeof *h);
    h->dwSize = sizeof *h;
    h->GetDriverInfo = driver_info;
    h->dwFlags = DDHALINFO_GETDRIVERINFOSET;

    v->fpPrimary = 0;
    v->pvPrimary = p->fb;
    v->dwDisplayWidth = p->mode.VisScreenWidth;
    v->dwDisplayHeight = p->mode.VisScreenHeight;
    v->lDisplayPitch = (LONG)p->mode.ScreenStride;
    v->ddpfDisplay.dwSize = sizeof v->ddpfDisplay;
    v->ddpfDisplay.dwFlags = DDPF_RGB | (p->mode.BitsPerPlane == 8 ? DDPF_PALETTEINDEXED8 : 0);
    v->ddpfDisplay.dwRGBBitCount = p->mode.BitsPerPlane;
    v->ddpfDisplay.dwRBitMask = p->mode.RedMask;
    v->ddpfDisplay.dwGBitMask = p->mode.GreenMask;
    v->ddpfDisplay.dwBBitMask = p->mode.BlueMask;
    display = v->ddpfDisplay;
    v->dwOffscreenAlign = v->dwOverlayAlign = v->dwTextureAlign = v->dwZBufferAlign = v->dwAlphaAlign = M6_PITCH;

    h->ddCaps.dwSize = sizeof h->ddCaps;
    h->ddCaps.dwCaps = DDCAPS_GDI | DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_COLORKEY | DDCAPS_OVERLAY |
                       DDCAPS_OVERLAYFOURCC | DDCAPS_OVERLAYSTRETCH;
    h->ddCaps.dwCKeyCaps = DDCKEYCAPS_SRCBLT | DDCKEYCAPS_DESTOVERLAY | DDCKEYCAPS_DESTOVERLAYONEACTIVE;
    h->ddCaps.dwFXCaps = DDFXCAPS_OVERLAYSHRINKX | DDFXCAPS_OVERLAYSHRINKXN | DDFXCAPS_OVERLAYSHRINKY |
                         DDFXCAPS_OVERLAYSHRINKYN | DDFXCAPS_OVERLAYSTRETCHX | DDFXCAPS_OVERLAYSTRETCHXN |
                         DDFXCAPS_OVERLAYSTRETCHY | DDFXCAPS_OVERLAYSTRETCHYN;
    h->ddCaps.dwRops[0xCC / 32] = 1ul << 0xCC % 32;     /* SRCCOPY */
    h->ddCaps.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_OVERLAY;
    h->ddCaps.dwMaxVisibleOverlays = 1;
    h->ddCaps.dwMinOverlayStretch = 250;                /* thousandths */
    h->ddCaps.dwMaxOverlayStretch = 16000;
    h->ddCaps.dwNumFourCCCodes = sizeof formats / sizeof *formats;
    h->ddCaps.dwVidMemTotal = h->ddCaps.dwVidMemFree = room ? m6->vram - used : 0;

    *heaps = room;                                      /* all the memory behind the screen */
    if (heap && room) {
        memset(heap, 0, sizeof *heap);
        heap->dwFlags = VIDMEM_ISLINEAR;
        heap->fpStart = used;
        heap->fpEnd = m6->vram - 1;
    }
    *codes = sizeof formats / sizeof *formats;
    if (fourcc)
        memcpy(fourcc, formats, sizeof formats);
    return TRUE;
}

const DD_CALLBACKS dd_callbacks = {
    .dwSize = sizeof(DD_CALLBACKS),
    .dwFlags = DDHAL_CB32_CREATESURFACE | DDHAL_CB32_CANCREATESURFACE | DDHAL_CB32_WAITFORVERTICALBLANK | DDHAL_CB32_MAPMEMORY,
    .CreateSurface = CreateSurface,
    .CanCreateSurface = CanCreateSurface,
    .WaitForVerticalBlank = WaitForVerticalBlank,
    .MapMemory = map_memory,
};
const DD_SURFACECALLBACKS dd_surface_callbacks = {
    .dwSize = sizeof(DD_SURFACECALLBACKS),
    .dwFlags = DDHAL_SURFCB32_DESTROYSURFACE | DDHAL_SURFCB32_LOCK | DDHAL_SURFCB32_UNLOCK | DDHAL_SURFCB32_BLT |
               DDHAL_SURFCB32_GETBLTSTATUS | DDHAL_SURFCB32_FLIP | DDHAL_SURFCB32_GETFLIPSTATUS | DDHAL_SURFCB32_SETCOLORKEY |
               DDHAL_SURFCB32_UPDATEOVERLAY | DDHAL_SURFCB32_SETOVERLAYPOSITION,
    .DestroySurface = DestroySurface,
    .Lock = Lock,
    .Unlock = Unlock,
    .Blt = blt,
    .GetBltStatus = GetBltStatus,
    .Flip = Flip,
    .GetFlipStatus = (PDD_SURFCB_GETFLIPSTATUS)GetFlipStatus,
    .SetColorKey = SetColorKey,
    .UpdateOverlay = UpdateOverlay,
    .SetOverlayPosition = SetOverlayPosition,
};

BOOL APIENTRY DrvEnableDirectDraw(DHPDEV dhpdev, DD_CALLBACKS *cb, DD_SURFACECALLBACKS *surface, DD_PALETTECALLBACKS *palette)
{
    *cb = dd_callbacks;
    *surface = dd_surface_callbacks;
    memset(palette, 0, sizeof *palette);        /* GDI sets the colours */
    palette->dwSize = sizeof *palette;
    return TRUE;
}

VOID APIENTRY DrvDisableDirectDraw(DHPDEV dhpdev)
{
    engine_wait();
    overlay_hide(NULL);
}
