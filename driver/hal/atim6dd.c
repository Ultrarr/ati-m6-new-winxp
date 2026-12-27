/* ATIM6DD.DLL - the 32-bit half of the Mobility Radeon's DirectDraw driver:
 * surfaces in video memory, fills, copies and copies with a source colour
 * key by the drawing engine, page flips. Direct3D is in atim6d3d.c.
 *
 * DDRAW loads it above 2 GB with shared sections, so one copy serves all
 * processes. It imports only from KERNEL32. The calls come with the Win16 lock
 * held.
 *
 * Registers from the headers of the MIT-licensed DRM and X.org drivers.
 * SPDX-License-Identifier: MIT */
#include "m6hal.h"

/* missing in MinGW's ddrawi.h */
typedef struct {
    LPDDRAWI_DIRECTDRAW_GBL lpDD;
    LPDDRAWI_DDRAWSURFACE_LCL lpDDSurface;
    DWORD dwFlags;
    HRESULT ddRVal;
    void *cb;
} STATUSDATA;                   /* GetBltStatus and GetFlipStatus */
typedef struct {
    LPDDRAWI_DIRECTDRAW_GBL lpDD;
    DWORD dwFlags, bIsInVB, hEvent;
    HRESULT ddRVal;
    void *cb;
} VBLANKDATA;
typedef struct {
    LPDDRAWI_DIRECTDRAW_GBL lpDD;
    DWORD dwToGDI, dwReserved;
    HRESULT ddRVal;
    void *cb;
} TOGDIDATA;
#define DDWAITVB_I_TESTVB 0x80000006

M6INFO *m6;
volatile DWORD *regs;
static HINSTANCE self;

/* Pitch and offset register of a surface in video memory, and in *x the
 * pixels before it: the engine's offsets are in KB. 0: the engine cannot
 * draw there. */
DWORD place(DWORD lin, DWORD pitch, DWORD bytes, int *x)
{
    DWORD off = lin - m6->fb_lin, rest = off & 1023;
    if (off >= m6->vram || rest % bytes || !pitch || pitch % M6_PITCH || pitch > 1023 * M6_PITCH)
        return 0;
    *x = (int)(rest / bytes);
    return pitch / M6_PITCH << 22 | (card + off) >> 10;
}

#define ROP3(r) ((r) & 0xFF0000)        /* without the bits that only GDI knows */
static const DWORD datatype[5] = { 0, 2u << 8, 4u << 8, 0, 6u << 8 };   /* by bytes per pixel */

void fill(DWORD place, DWORD bytes, DWORD color, int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    need(6);
    put(R_DP_GUI_MASTER_CNTL, GMC_PITCH_OFFSETS | GMC_WR_MSK_DIS | datatype[bytes] | GMC_BRUSH_SOLID | GMC_SRC_COLOR |
                              GMC_CLR_CMP_DIS | ROP3(PATCOPY));
    put(R_DP_BRUSH_FRGD_CLR, color);
    put(R_DP_CNTL, 3);
    put(R_DST_PITCH_OFFSET, place);
    put(R_DST_Y_X, (DWORD)y << 16 | (DWORD)x);
    put(R_DST_HEIGHT_WIDTH, (DWORD)h << 16 | (DWORD)w); /* starts it */
}

/* -------------------------------------------------------------- flips */

/* The screen and the overlay flip apart from each other. */
enum { SCREEN, OVERLAY };
static DWORD flip_from[2];      /* the page a flip takes off the screen */
static int flip_pending;        /* bits: its vertical blank has not come yet */

static BOOL flip_waits(int which)
{
    if (flip_pending & 1 << which &&
        (which == SCREEN ? !(rd(R_CRTC_OFFSET) & CRTC_FLIP_WAITS) : overlay_settled()))
        flip_pending &= ~(1 << which);
    return flip_pending & 1 << which;
}

/* the page is the one a flip has not taken off the screen yet */
BOOL still_shown(DWORD lin)
{
    if (__builtin_expect(!flip_pending, 1))
        return FALSE;
    return (lin == flip_from[SCREEN] && flip_waits(SCREEN)) || (lin == flip_from[OVERLAY] && flip_waits(OVERLAY));
}

/* The chip takes the offset at the next vertical blank. As the kernel
 * driver of Linux does it: with the lock until the chip has noticed. */
static void show(DWORD lin)
{
    DWORD off = lin - m6->fb_lin;
    int n;
    wr(R_CRTC_OFFSET, off | CRTC_OFFSET_LOCK);
    for (n = 0; n < 100 && !(rd(R_CRTC_OFFSET) & CRTC_FLIP_WAITS); n++)
        ;
    wr(R_CRTC_OFFSET, off);
}

static DWORD WINAPI Flip(LPDDHAL_FLIPDATA d)
{
    DWORD to = d->lpSurfTarg->lpGbl->fpVidMem;
    int which = d->lpSurfCurr->ddsCaps.dwCaps & DDSCAPS_OVERLAY ? OVERLAY : SCREEN;

    /* the page must be drawn and the last flip done; DDRAW calls again */
    if (flip_waits(which) || engine_busy()) {
        d->ddRVal = DDERR_WASSTILLDRAWING;
        return HANDLED;
    }
    if (which == OVERLAY)
        overlay_flip(to);
    else
        show(to);
    flip_from[which] = d->lpSurfCurr->lpGbl->fpVidMem;
    flip_pending |= 1 << which;
    d->ddRVal = DD_OK;
    return HANDLED;
}

static DWORD WINAPI GetFlipStatus(STATUSDATA *d)
{
    BOOL wait = flip_waits(d->lpDDSurface && d->lpDDSurface->ddsCaps.dwCaps & DDSCAPS_OVERLAY ? OVERLAY : SCREEN);
    if (d->dwFlags == DDGFS_CANFLIP)
        wait = wait || engine_busy();
    d->ddRVal = wait ? DDERR_WASSTILLDRAWING : DD_OK;
    return HANDLED;
}

static DWORD WINAPI FlipToGDISurface(TOGDIDATA *d)
{
    if (d->dwToGDI) {
        engine_wait();
        show(m6->fb_lin);
        flip_pending &= ~(1 << SCREEN);
    }
    d->ddRVal = DD_OK;
    return NOTHANDLED;
}

/* waits until the beam is (1) or is not (0) in the vertical blank; not for
 * ever, the screen may be off */
static void wait_blank(DWORD in)
{
    DWORD t = GetTickCount();
    while ((rd(R_CRTC_STATUS) & CRTC_VBLANK) != in && GetTickCount() - t < 50)
        ;
}

static DWORD WINAPI WaitForVerticalBlank(VBLANKDATA *d)
{
    d->ddRVal = DD_OK;
    switch (d->dwFlags) {
    case DDWAITVB_I_TESTVB:
        d->bIsInVB = rd(R_CRTC_STATUS) & CRTC_VBLANK;
        return HANDLED;
    case DDWAITVB_BLOCKBEGIN:       /* past a blank already begun */
        wait_blank(0);
        wait_blank(1);
        return HANDLED;
    case DDWAITVB_BLOCKEND:
        wait_blank(1);
        wait_blank(0);
        return HANDLED;
    }
    return NOTHANDLED;
}

/* ----------------------------------------------------------- surfaces */

static DWORD WINAPI CanCreateSurface(LPDDHAL_CANCREATESURFACEDATA d)
{
    LPDDSURFACEDESC s = d->lpDDSurfaceDesc;

    d->ddRVal = DD_OK;
    if (s->ddsCaps.dwCaps & (DDSCAPS_ZBUFFER | DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE)) {
        if (!d3d_can_create(s))
            d->ddRVal = DDERR_INVALIDPIXELFORMAT;
    } else if (d->bIsDifferentPixelFormat && s->ddpfPixelFormat.dwFlags & DDPF_FOURCC) {
        if (!yuv_can_create(s))
            d->ddRVal = DDERR_INVALIDPIXELFORMAT;
    } else if (s->ddsCaps.dwCaps & (DDSCAPS_OVERLAY | DDSCAPS_ALPHA) ||
        (d->bIsDifferentPixelFormat && (!(s->ddpfPixelFormat.dwFlags & DDPF_RGB) ||
                                        s->ddpfPixelFormat.dwRGBBitCount != m6->bpp)))
        d->ddRVal = DDERR_INVALIDPIXELFORMAT;
    return HANDLED;
}

/* The CPU gets a surface when the engine has finished with it. */
static DWORD WINAPI Lock(LPDDHAL_LOCKDATA d)
{
    DWORD lin = d->lpDDSurface->lpGbl->fpVidMem;

    if (still_shown(lin) || (d->dwFlags & DDLOCK_WAIT ? (engine_wait(), 0) : engine_busy())) {
        d->ddRVal = DDERR_WASSTILLDRAWING;
        return HANDLED;
    }
    if (d->lpDDSurface->ddsCaps.dwCaps & DDSCAPS_TEXTURE) {
        texels_change();
        blocks_for_lock(d->lpDDSurface, TRUE);
    }
    d->ddRVal = DD_OK;
    return NOTHANDLED;              /* DDRAW computes the address */
}

static DWORD WINAPI Unlock(LPDDHAL_UNLOCKDATA d)
{
    if (d->lpDDSurface->ddsCaps.dwCaps & DDSCAPS_TEXTURE)
        blocks_for_lock(d->lpDDSurface, FALSE);
    d->ddRVal = DD_OK;
    return NOTHANDLED;
}

static DWORD WINAPI GetBltStatus(STATUSDATA *d)
{
    BOOL wait;
    if (d->dwFlags == DDGBS_CANBLT)
        wait = still_shown(d->lpDDSurface->lpGbl->fpVidMem) || !has_room();
    else
        wait = engine_busy();
    d->ddRVal = wait ? DDERR_WASSTILLDRAWING : DD_OK;
    return HANDLED;
}

static DWORD fourcc_of(LPDDRAWI_DDRAWSURFACE_LCL s)
{
    const DDPIXELFORMAT *p = format_of(s);
    return p->dwFlags & DDPF_FOURCC ? p->dwFourCC : 0;
}

static DWORD WINAPI Blt(LPDDHAL_BLTDATA d)
{
    LPDDRAWI_DDRAWSURFACE_GBL dst = d->lpDDDestSurface->lpGbl, src;
    const DWORD known = DDBLT_COLORFILL | DDBLT_DEPTHFILL | DDBLT_ROP | DDBLT_KEYSRCOVERRIDE |
                        DDBLT_ASYNC | DDBLT_WAIT | DDBLT_DONOTWAIT;
    const BOOL depth = (d->dwFlags & DDBLT_DEPTHFILL) != 0, fills = (d->dwFlags & DDBLT_COLORFILL) != 0;
    const BOOL key = (d->dwFlags & DDBLT_KEYSRCOVERRIDE) != 0;
    DWORD bytes = bytes_of(d->lpDDDestSurface);
    int w = d->rDest.right - d->rDest.left, h = d->rDest.bottom - d->rDest.top;
    DWORD dop, sop = 0, cntl;
    int dx, dy = d->rDest.top, sx = 0, sy = 0, dir = 3;

    /* also when DDRAW has to do it */
    if (d->lpDDDestSurface->ddsCaps.dwCaps & DDSCAPS_TEXTURE)
        texels_change();
    if (!bytes && d->dwFlags & DDBLT_ROP && !(d->dwFlags & ~known) && d->bltFX.dwROP == SRCCOPY && d->lpDDSrcSurface &&
        copy_blocks(d->lpDDDestSurface, &d->rDest, d->lpDDSrcSurface, &d->rSrc)) {
        d->ddRVal = DD_OK;
        return HANDLED;
    }
    if (d->dwFlags & ~known || !(d->dwFlags & (DDBLT_COLORFILL | DDBLT_DEPTHFILL | DDBLT_ROP)) ||
        (bytes != 1 && bytes != 2 && bytes != 4))
        return NOTHANDLED;
    take_engine();
    dop = place(dst->fpVidMem, (DWORD)dst->lPitch, bytes, &dx);
    if (!dop)
        return NOTHANDLED;
    dx += d->rDest.left;
    if (!fills && !depth) {
        /* the pixels of a depth buffer are not where the 2D engine looks */
        if (d->bltFX.dwROP != SRCCOPY || !d->lpDDSrcSurface || bytes_of(d->lpDDSrcSurface) != bytes ||
            fourcc_of(d->lpDDSrcSurface) != fourcc_of(d->lpDDDestSurface) ||
            (d->lpDDSrcSurface->ddsCaps.dwCaps | d->lpDDDestSurface->ddsCaps.dwCaps) & DDSCAPS_ZBUFFER)
            return NOTHANDLED;
        src = d->lpDDSrcSurface->lpGbl;
        sop = place(src->fpVidMem, (DWORD)src->lPitch, bytes, &sx);
        if (!sop || d->rSrc.right - d->rSrc.left != w || d->rSrc.bottom - d->rSrc.top != h)
            return NOTHANDLED;
        sx += d->rSrc.left;
        sy = d->rSrc.top;
        /* overlapping: from the end that is not overwritten first */
        if (dst->fpVidMem == src->fpVidMem && (dy > sy || (dy == sy && dx > sx)))
            dir = 0;
    }
    d->ddRVal = DD_OK;
    if (w <= 0 || h <= 0)
        return HANDLED;
    if (still_shown(dst->fpVidMem) || (!(d->dwFlags & DDBLT_WAIT) && !has_room())) {
        d->ddRVal = DDERR_WASSTILLDRAWING;
        return HANDLED;
    }

    if (depth) {
        if (!depth_fill(d->lpDDDestSurface, &d->rDest, d->bltFX.dwFillDepth))
            return NOTHANDLED;
        submit();
        return HANDLED;
    }
    if (in_3d)
        leave_3d();
    if (fills) {
        fill(dop, bytes, d->bltFX.dwFillColor, dx, dy, w, h);
        submit();
        return HANDLED;
    }
    cntl = GMC_PITCH_OFFSETS | GMC_WR_MSK_DIS | datatype[bytes] | GMC_BRUSH_NONE | GMC_SRC_COLOR | GMC_SRC_MEMORY | ROP3(SRCCOPY);
    need(11);
    put(R_DP_GUI_MASTER_CNTL, key ? cntl : cntl | GMC_CLR_CMP_DIS);
    if (key) {
        put(R_CLR_CMP_CLR_SRC, d->bltFX.ddckSrcColorkey.dwColorSpaceLowValue);
        put(R_CLR_CMP_CNTL, CLR_CMP_SRC_KEY);
    }
    /* the source may be what the engine has just drawn */
    put(R_DSTCACHE_CTLSTAT, DC_FLUSH_ALL);
    put(R_WAIT_UNTIL, WAIT_2D_IDLECLEAN | WAIT_DMA_GUI_IDLE);
    put(R_SRC_PITCH_OFFSET, sop);
    if (!dir) {
        dx += w - 1; sx += w - 1;
        dy += h - 1; sy += h - 1;
    }
    put(R_SRC_Y_X, (DWORD)sy << 16 | (DWORD)sx);
    put(R_DP_CNTL, dir);
    put(R_DST_PITCH_OFFSET, dop);
    put(R_DST_Y_X, (DWORD)dy << 16 | (DWORD)dx);
    put(R_DST_HEIGHT_WIDTH, (DWORD)h << 16 | (DWORD)w); /* starts it */
    submit();
    return HANDLED;
}

/* --------------------------------------------------------------- start */

__declspec(dllexport) DWORD WINAPI DriverInit(M6INFO *info)
{
    if (!info || info->version != M6_VERSION)
        return 0;
    m6 = info;
    regs = (volatile DWORD *)info->regs_lin;
    flip_pending = 0;
    overlay_lost();
    info->reinit = 1;
    info->cb.hInstance            = (DWORD)self;
    info->cb.CanCreateSurface     = (DWORD)CanCreateSurface;
    info->cb.CreateSurface        = (DWORD)CreateSurface;
    info->cb.DestroySurface       = (DWORD)DestroySurface;
    info->cb.Lock                 = (DWORD)Lock;
    info->cb.Unlock               = (DWORD)Unlock;
    info->cb.Blt                  = (DWORD)Blt;
    info->cb.GetBltStatus         = (DWORD)GetBltStatus;
    info->cb.Flip                 = (DWORD)Flip;
    info->cb.GetFlipStatus        = (DWORD)GetFlipStatus;
    info->cb.WaitForVerticalBlank = (DWORD)WaitForVerticalBlank;
    info->cb.FlipToGDISurface     = (DWORD)FlipToGDISurface;
    info->cb.UpdateOverlay        = (DWORD)UpdateOverlay;
    info->cb.SetOverlayPosition   = (DWORD)SetOverlayPosition;
    info->cb.SetColorKey          = (DWORD)SetColorKey;
    d3d_init(&info->cb);
    return 1;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID reserved)
{
    self = inst;
    return TRUE;
}
