/* ATIM6DD.DLL - the 32-bit half of the Mobility Radeon's DirectDraw driver:
 * surfaces in video memory, fills, copies and copies with a source colour
 * key by the drawing engine, page flips.
 *
 * DDRAW loads it above 2 GB with shared sections, so one copy serves all
 * processes. It imports only from KERNEL32. The calls come with the Win16 lock
 * held.
 *
 * Registers from the headers of the MIT-licensed DRM and X.org drivers.
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <ddraw.h>
#include <ddrawi.h>
#include "m6info.h"

#define HANDLED     DDHAL_DRIVER_HANDLED
#define NOTHANDLED  DDHAL_DRIVER_NOTHANDLED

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

static M6INFO *m6;
static volatile DWORD *regs;
static HINSTANCE self;

static int room;                /* free entries of the engine's FIFO, at least */
static DWORD card;              /* where the frame buffer is for the engine */

/* ------------------------------------------------------------- engine */

static inline DWORD rd(DWORD r) { return regs[r / 4]; }
static inline void wr(DWORD r, DWORD v) { regs[r / 4] = v; }

static BOOL has_room(int n)
{
    if (room < n)
        room = (int)(rd(R_RBBM_STATUS) & RBBM_FIFO_FREE);
    return room >= n;
}

/* before at most n writes to the engine */
static inline void need(int n)
{
    long i;
    if (room < n)
        for (i = 0; i < 2000000 && !has_room(n); i++)
            ;
    room -= n;
}

/* what the engine has drawn may still be in its cache */
static void flush(void)
{
    long n;
    wr(R_RB3D_DSTCACHE_CTLSTAT, DC_FLUSH_ALL);
    for (n = 0; n < 2000000 && rd(R_RB3D_DSTCACHE_CTLSTAT) & DC_BUSY; n++)
        ;
    m6->busy = 0;
}

static BOOL engine_busy(void)
{
    if (!m6->busy)
        return FALSE;
    if (rd(R_RBBM_STATUS) & RBBM_ACTIVE)
        return TRUE;
    flush();
    return FALSE;
}

static void engine_wait(void)
{
    long n;
    for (n = 0; n < 2000000 && engine_busy(); n++)
        ;
    m6->busy = 0;
}

/* The registers that no blit here changes. After a mode set, which the
 * video BIOS does, they can hold anything. */
static void engine_init(void)
{
    m6->reinit = 0;
    room = 0;
    card = (rd(R_MC_FB_LOCATION) & 0xFFFF) << 16;
    wr(R_SURFACE_CNTL, SURF_TRANSL_DIS);
    need(8);
    wr(R_RB3D_CNTL, 0);
    wr(R_DP_WRITE_MASK, 0xFFFFFFFF);
    wr(R_DEFAULT_SC_BOTTOM_RIGHT, 0x1FFF1FFF);
    wr(R_SC_TOP_LEFT, 0);
    wr(R_SC_BOTTOM_RIGHT, 0x1FFF1FFF);
    wr(R_CLR_CMP_CNTL, 0);
    wr(R_CLR_CMP_MASK, 0xFFFFFFFF);
}

/* Pitch and offset register of a surface in video memory, and in *x the
 * pixels before it: the engine's offsets are in KB. 0: the engine cannot
 * draw there. */
static DWORD place(DWORD lin, DWORD pitch, DWORD bytes, int *x)
{
    DWORD off = lin - m6->fb_lin, rest = off & 1023;
    if (off >= m6->vram || rest % bytes || !pitch || pitch % M6_PITCH || pitch > 1023 * M6_PITCH)
        return 0;
    *x = (int)(rest / bytes);
    return pitch / M6_PITCH << 22 | (card + off) >> 10;
}

/* -------------------------------------------------------------- flips */

static DWORD flip_from;         /* the page a flip takes off the screen */
static int flip_pending;        /* its vertical blank has not come yet */

static BOOL flip_waits(void)
{
    if (flip_pending && !(rd(R_CRTC_OFFSET) & CRTC_FLIP_WAITS))
        flip_pending = 0;
    return flip_pending;
}

/* the page is the one a flip has not taken off the screen yet */
static BOOL still_shown(DWORD lin)
{
    return flip_waits() && lin == flip_from;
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

    /* the page must be drawn and the last flip done; DDRAW calls again */
    if (flip_waits() || engine_busy()) {
        d->ddRVal = DDERR_WASSTILLDRAWING;
        return HANDLED;
    }
    show(to);
    flip_from = d->lpSurfCurr->lpGbl->fpVidMem;
    flip_pending = 1;
    d->ddRVal = DD_OK;
    return HANDLED;
}

static DWORD WINAPI GetFlipStatus(STATUSDATA *d)
{
    BOOL wait = flip_waits();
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
        flip_pending = 0;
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
    const DWORD no = DDSCAPS_OVERLAY | DDSCAPS_ALPHA | DDSCAPS_ZBUFFER | DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE;

    d->ddRVal = DD_OK;
    if (s->ddsCaps.dwCaps & no ||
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
    d->ddRVal = DD_OK;
    return NOTHANDLED;              /* DDRAW computes the address */
}

#define BLT_REGS 12             /* the most that one blit writes */

static DWORD WINAPI GetBltStatus(STATUSDATA *d)
{
    BOOL wait;
    if (d->dwFlags == DDGBS_CANBLT)
        wait = still_shown(d->lpDDSurface->lpGbl->fpVidMem) || !has_room(BLT_REGS);
    else
        wait = engine_busy();
    d->ddRVal = wait ? DDERR_WASSTILLDRAWING : DD_OK;
    return HANDLED;
}

static DWORD WINAPI Blt(LPDDHAL_BLTDATA d)
{
    LPDDRAWI_DDRAWSURFACE_GBL dst = d->lpDDDestSurface->lpGbl, src;
    const DWORD known = DDBLT_COLORFILL | DDBLT_ROP | DDBLT_KEYSRCOVERRIDE |
                        DDBLT_ASYNC | DDBLT_WAIT | DDBLT_DONOTWAIT;
    const BOOL fills = (d->dwFlags & DDBLT_COLORFILL) != 0, key = (d->dwFlags & DDBLT_KEYSRCOVERRIDE) != 0;
    DWORD bytes = m6->bpp / 8;      /* CanCreateSurface lets no other surface in */
    int w = d->rDest.right - d->rDest.left, h = d->rDest.bottom - d->rDest.top;
    DWORD dop, sop = 0, cntl;
    int dx, dy = d->rDest.top, sx = 0, sy = 0, dir = 3;

    if (d->dwFlags & ~known || !(d->dwFlags & (DDBLT_COLORFILL | DDBLT_ROP)))
        return NOTHANDLED;
    if (m6->reinit)
        engine_init();
    dop = place(dst->fpVidMem, dst->lPitch, bytes, &dx);
    if (!dop)
        return NOTHANDLED;
    dx += d->rDest.left;
    if (!fills) {
        if (d->bltFX.dwROP != SRCCOPY || !d->lpDDSrcSurface)
            return NOTHANDLED;
        src = d->lpDDSrcSurface->lpGbl;
        sop = place(src->fpVidMem, src->lPitch, bytes, &sx);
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
    if (still_shown(dst->fpVidMem) || (!(d->dwFlags & DDBLT_WAIT) && !has_room(BLT_REGS))) {
        d->ddRVal = DDERR_WASSTILLDRAWING;
        return HANDLED;
    }

    cntl = GMC_PITCH_OFFSETS | GMC_WR_MSK_DIS | (bytes == 1 ? 2 : bytes == 2 ? 4 : 6) << 8;
    need(BLT_REGS);
    m6->busy = 1;
    if (fills) {
        wr(R_DP_GUI_MASTER_CNTL, cntl | GMC_BRUSH_SOLID | GMC_SRC_COLOR | GMC_CLR_CMP_DIS | PATCOPY);
        wr(R_DP_BRUSH_FRGD_CLR, d->bltFX.dwFillColor);
    } else {
        cntl |= GMC_BRUSH_NONE | GMC_SRC_COLOR | GMC_SRC_MEMORY | SRCCOPY;
        wr(R_DP_GUI_MASTER_CNTL, key ? cntl : cntl | GMC_CLR_CMP_DIS);
        if (key) {
            wr(R_CLR_CMP_CLR_SRC, d->bltFX.ddckSrcColorkey.dwColorSpaceLowValue);
            wr(R_CLR_CMP_CNTL, CLR_CMP_SRC_KEY);
        }
        /* the source may be what the engine has just drawn */
        wr(R_DSTCACHE_CTLSTAT, DC_FLUSH_ALL);
        wr(R_WAIT_UNTIL, WAIT_2D_IDLECLEAN | WAIT_DMA_GUI_IDLE);
        wr(R_SRC_PITCH_OFFSET, sop);
        if (!dir) {
            dx += w - 1; sx += w - 1;
            dy += h - 1; sy += h - 1;
        }
        wr(R_SRC_Y_X, (DWORD)sy << 16 | (DWORD)sx);
    }
    wr(R_DP_CNTL, dir);
    wr(R_DST_PITCH_OFFSET, dop);
    wr(R_DST_Y_X, (DWORD)dy << 16 | (DWORD)dx);
    wr(R_DST_HEIGHT_WIDTH, (DWORD)h << 16 | (DWORD)w);  /* starts it */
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
    room = 0;
    info->reinit = 1;
    info->cb.hInstance            = (DWORD)self;
    info->cb.CanCreateSurface     = (DWORD)CanCreateSurface;
    info->cb.Lock                 = (DWORD)Lock;
    info->cb.Blt                  = (DWORD)Blt;
    info->cb.GetBltStatus         = (DWORD)GetBltStatus;
    info->cb.Flip                 = (DWORD)Flip;
    info->cb.GetFlipStatus        = (DWORD)GetFlipStatus;
    info->cb.WaitForVerticalBlank = (DWORD)WaitForVerticalBlank;
    info->cb.FlipToGDISurface     = (DWORD)FlipToGDISurface;
    return 1;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID reserved)
{
    self = inst;
    return TRUE;
}
