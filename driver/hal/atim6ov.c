/* The video overlay: the display part of the chip shows one picture over the
 * screen, stretched and converted from YUV, everywhere or where the screen
 * has a key colour. The screen's memory is not touched.
 *
 * Registers, their values and the order in which they are written are those
 * of the MIT-licensed X.org driver for the Radeon (radeon_video.c).
 * SPDX-License-Identifier: MIT */
#include "m6hal.h"

#define R_OV0_Y_X_START         0x400
#define R_OV0_Y_X_END           0x404
#define R_OV0_EXCLUSIVE_HORZ    0x408
#define R_OV0_REG_LOAD_CNTL     0x410
#define   LOAD_LOCK             0x01        /* what is written waits until it is taken away */
#define   LOAD_LOCKED           0x08
#define   LOAD_DONE             0x10        /* the chip has taken the last ones */
#define   OV0_ON                0x417F9000ul    /* for R_OV0_SCALE_CNTL: as X.org's */
#define   OV0_ENABLE            0x40000000ul
#define   OV0_RESET             0x80000000ul
#define R_OV0_V_INC             0x424       /* 12 bits and 20 of fraction */
#define R_OV0_P1_V_ACCUM_INIT   0x428
#define R_OV0_P23_V_ACCUM_INIT  0x42C
#define R_OV0_P1_BLANK_LINES    0x430
#define R_OV0_P23_BLANK_LINES   0x434
#define R_OV0_BASE_ADDR         0x43C       /* of 4 MB */
#define R_OV0_BUF_ADRS(n)       (0x440 + (n) * 4)   /* Y U V, and again for the second field */
#define   BUF_PITCH1            1u
#define R_OV0_BUF_PITCH(n)      (0x460 + (n) * 4)   /* bytes */
#define R_OV0_AUTO_FLIP_CNTL    0x470
#define R_OV0_DEINTERLACE       0x474
#define R_OV0_H_INC             0x480       /* 12 bits of fraction, at the scaler's clock; U and V in the upper half */
#define R_OV0_STEP_BY           0x484
#define   STEP_HALVED           0x1010u     /* the lines are read with half their pixels */
#define R_OV0_P1_H_ACCUM_INIT   0x488
#define R_OV0_P23_H_ACCUM_INIT  0x48C
#define R_OV0_X_START_END(n)    (0x494 + (n) * 4)
#define R_OV0_FILTER_CNTL       0x4A0
#define R_OV0_TAP_COEF(n)       (0x4B0 + (n) * 4)
#define R_OV0_KEY_LOW           0x4EC
#define R_OV0_KEY_HIGH          0x4F0
#define R_OV0_KEY_CNTL          0x4F4
#define   KEY_ALWAYS            0x10u
#define   KEY_EQUAL             0x20u
#define R_OV0_TEST              0x4F8
#define R_OV0_LIN_TRANS(n)      (0xD20 + (n) * 4)
#define R_OV0_GAMMA(n)          (0xD40 + (n) * 4)
#define R_DISP_MERGE_CNTL       0xD60
#define   MERGE_BY_KEY          0xFFFF0000ul    /* both opaque */
#define   VERT_STRETCH_EN       0x02000000ul
#define PLL_VCLK_ECP_CNTL       0x08
#define SCALER_LINE             1536        /* pixels that its line buffer has */
#define START_X                 8           /* the overlay's column 0 lies there */

static struct {
    LPDDRAWI_DDRAWSURFACE_LCL lcl;          /* what is shown; on Windows 98 its address changes with flips */
    LPDDRAWI_DDRAWSURFACE_LCL under;
    RECT from, to;
    BOOL keyed;
    DWORD format, row;                      /* the first row */
    DWORD at;                               /* the address of what is shown */
    BOOL ready;                             /* the registers that never change are set */
} ov;

DWORD yuv_format(const DDPIXELFORMAT *p)
{
    if (!(p->dwFlags & DDPF_FOURCC))
        return 0;
    switch (p->dwFourCC) {
    case MAKEFOURCC('Y', 'U', 'Y', '2'):
        return PACKED_YUY2;
    case MAKEFOURCC('U', 'Y', 'V', 'Y'):
        return PACKED_UYVY;
    case MAKEFOURCC('Y', 'V', '1', '2'): case MAKEFOURCC('I', 'Y', 'U', 'V'):
        return PLANAR;
    }
    return 0;
}

BOOL yuv_can_create(LPDDSURFACEDESC s)
{
    DWORD format = yuv_format(&s->ddpfPixelFormat);

    if (!format || s->dwWidth > OV_WIDTH || s->dwHeight > OV_HEIGHT || s->dwWidth & 1)
        return FALSE;
    return format != PLANAR || (s->ddsCaps.dwCaps & DDSCAPS_OVERLAY && !(s->dwHeight & 1));
}

#ifndef ATIM6XP                          /* there GDI does it, xp/ddraw.c */
/* DDRAW does not know how much memory these take, and win98rw's asks the
 * driver to place the pages of an overlay itself. */
DWORD yuv_place(LPDDHAL_CREATESURFACEDATA d, LPVIDMEM heap)
{
    ALIGNMENT a = { 64, 64, { 0, 0 } };

    for (DWORD i = 0; i < d->dwSCnt; i++) {
        LPDDRAWI_DDRAWSURFACE_LCL l = d->lplpSList[i];
        LPDDRAWI_DDRAWSURFACE_GBL g = l->lpGbl;
        BOOL planar = yuv_format(format_of(l)) == PLANAR;
        DWORD pitch = (g->wWidth * (planar ? 1u : 2u) + 63) & ~63u;
        FLATPTR p = heap ? HeapVidMemAllocAligned(heap, planar ? pitch * g->wHeight * 3 / 2 : pitch * g->wHeight, 1, &a, NULL) : 0;
        if (!p) {
            while (i--) {
                g = d->lplpSList[i]->lpGbl;
                VidMemFree(heap->lpHeap, g->fpVidMem);
                g->fpVidMem = g->dwReserved1 = 0;
            }
            d->ddRVal = DDERR_OUTOFVIDEOMEMORY;
            return HANDLED;
        }
        g->lPitch = (LONG)pitch;
        g->fpVidMem = g->dwReserved1 = p;
        g->lpVidMemHeap = heap->lpHeap;
        l->ddsCaps.dwCaps |= DDSCAPS_LOCALVIDMEM;
    }
    d->lpDDSurfaceDesc->lPitch = d->lplpSList[0]->lpGbl->lPitch;
    d->lpDDSurfaceDesc->dwFlags |= DDSD_PITCH;
    return HANDLED;
}
#endif

/* The scaler runs at the pixel clock or a half or quarter of it, as the BIOS
 * has set, and then steps once for 2 or 4 pixels. */
static DWORD clock_shift(void)
{
    DWORD div;

    wr(R_CLOCK_CNTL_INDEX, PLL_VCLK_ECP_CNTL);
    div = rd(R_CLOCK_CNTL_DATA) >> 8 & 3;
    return div == 3 ? 0 : div;
}

/* A laptop's panel shows a smaller mode stretched, and the scaler then steps
 * by the panel's rows: in 4096ths. */
static DWORD panel_ratio(void)
{
    DWORD v = rd(R_FP_VERT_STRETCH);
    return v & VERT_STRETCH_EN && v & 0xFFF ? v & 0xFFF : 4096;
}

/* What is written between them becomes true at one vertical blank. */
static void lock(void)
{
    wr(R_OV0_REG_LOAD_CNTL, LOAD_LOCK);
    for (int n = 0; n < 1000 && !(rd(R_OV0_REG_LOAD_CNTL) & LOAD_LOCKED); n++)
        ;
}
static void unlock(void) { wr(R_OV0_REG_LOAD_CNTL, 0); }

/* The chip has the last flip or change. Not when there is no overlay. */
BOOL overlay_settled(void)
{
    return !ov.lcl || rd(R_OV0_REG_LOAD_CNTL) & LOAD_DONE;
}

/* Windows XP does not say whether a flip exchanges the addresses of the pages
 * or their names. */
static BOOL is_shown(LPDDRAWI_DDRAWSURFACE_LCL l)
{
    return ov.lcl && l && (ov.lcl == l || ov.at == l->lpGbl->fpVidMem);
}

static void address(DWORD lin)
{
    LPDDRAWI_DDRAWSURFACE_GBL g = ov.lcl->lpGbl;
    const DWORD pitch = (DWORD)g->lPitch, base = card & ~0x3FFFFFul, at = card - base + (lin - VIDMEM_BASE), left = (DWORD)ov.from.left;
    DWORD y, u, v;

    ov.at = lin;
    if (ov.format == PLANAR) {
        const DWORD n = ov.row / 2 * (pitch / 2) + (left & ~31u) / 2;
        y = at + ov.row * pitch + (left & ~15u);
        u = at + pitch * g->wHeight + n;
        v = u + pitch / 2 * (g->wHeight / 2u);
        if (format_of(ov.lcl)->dwFourCC == MAKEFOURCC('Y', 'V', '1', '2')) {
            DWORD t = u;                    /* it has V first */
            u = v;
            v = t;
        }
        u |= BUF_PITCH1;
        v |= BUF_PITCH1;
    } else
        y = u = v = at + ov.row * pitch + (left & ~7u) * 2;
    wr(R_OV0_BASE_ADDR, base);
    for (int i = 0; i < 6; i += 3) {
        wr(R_OV0_BUF_ADRS(i), y);
        wr(R_OV0_BUF_ADRS(i + 1), u);
        wr(R_OV0_BUF_ADRS(i + 2), v);
    }
}

/* compared as 8 bits of each colour; in 256 colours the index thrice */
static void set_key(DWORD key)
{
    if (m6->bpp == 8)
        key = (key & 0xFF) * 0x010101;
    else if (m6->bpp == 16)
        key = (key & 0xF800) << 8 | (key & 0x07E0) << 5 | (key & 0x1F) << 3;
    wr(R_OV0_KEY_LOW, key & 0xFFFFFF);
    wr(R_OV0_KEY_HIGH, key | 0xFF000000);
}

/* the colours of television, limited range, and no gamma */
static void setup(void)
{
    static const DWORD trans[6] = { 0x12A20000, 0x198A190E, 0x12A2F9DA, 0xF2FE0442, 0x12A22046, 0x175F };
    static const WORD start[6] = { 0, 0x20, 0x40, 0x80, 0x100, 0x100 };

    wr(R_OV0_SCALE_CNTL, OV0_RESET);
    wr(R_OV0_AUTO_FLIP_CNTL, 0);
    wr(R_OV0_EXCLUSIVE_HORZ, 0);
    wr(R_OV0_FILTER_CNTL, 0);
    wr(R_OV0_TEST, 0);
    wr(R_OV0_DEINTERLACE, 0xAAAAA);
    for (int i = 0; i < 6; i++) {
        wr(R_OV0_LIN_TRANS(i), trans[i]);
        wr(R_OV0_GAMMA(i), 0x100ul << 16 | start[i]);
    }
    wr(R_DISP_MERGE_CNTL, MERGE_BY_KEY);
    ov.ready = TRUE;
}

/* X.org's filter: how sharp, by how much smaller the picture gets */
static void filter(DWORD step)
{
    static const DWORD taps[3][5] = {
        { 0x00002000, 0x00051D0E, 0x0F091B0D, 0x0E0E180C, 0x0D13130D },     /* its size or larger */
        { 0x0E061606, 0x0E091504, 0x0E0C1501, 0x0E0F1300, 0x0F11110F },     /* three quarters */
        { 0x00091007, 0x00091007, 0x010B0F05, 0x010C0F04, 0x030D0D03 },     /* a half */
    };
    const DWORD *t = taps[step <= 0x1200 ? 0 : step <= 0x1800 ? 1 : 2];
    for (int i = 0; i < 5; i++)
        wr(R_OV0_TAP_COEF(i), t[i]);
}

static void show(void)
{
    const DWORD sw = (DWORD)(ov.from.right - ov.from.left), sh = (DWORD)(ov.from.bottom - ov.from.top);
    const DWORD dw = (DWORD)(ov.to.right - ov.to.left), dh = (DWORD)(ov.to.bottom - ov.to.top);
    const BOOL planar = ov.format == PLANAR, halved = sw > SCALER_LINE;
    const DWORD left = (DWORD)ov.from.left & (planar ? 15 : 7), leftuv = planar ? (DWORD)ov.from.left / 2 & 15 : left / 2;
    const DWORD twice = rd(R_CRTC_GEN_CNTL) & CRTC_DBL_SCAN ? 1 : 0, src = halved ? sw / 2 : sw;
    DWORD one = 1ul << (12 + clock_shift()), one_uv, step = 1, step_uv = 1, across, across_uv, t, pitch = (DWORD)ov.lcl->lpGbl->lPitch;

    if (!ov.ready)
        setup();
    ov.row = (DWORD)ov.from.top & ~(planar ? 1u : 0u);
    /* less than two pixels a step, else every second one, and so on */
    while (one * src / dw >= 2 << 12) {
        if ((one + one / 2) * src / dw < 2 << 12) {
            step_uv = step + 1;
            break;
        }
        step_uv = ++step;
        one >>= 1;
    }
    one_uv = one >> (step_uv - step);
    across = one * src / dw;
    across_uv = one_uv * src / dw;

    lock();
    wr(R_OV0_KEY_CNTL, ov.keyed ? KEY_EQUAL : KEY_ALWAYS);
    wr(R_OV0_H_INC, across | across_uv / 2 << 16);
    wr(R_OV0_STEP_BY, step | step_uv << 8 | (halved ? STEP_HALVED : 0));
    wr(R_OV0_Y_X_START, (DWORD)(ov.to.left + START_X) | (DWORD)ov.to.top << twice << 16);
    wr(R_OV0_Y_X_END, (DWORD)(ov.to.right + START_X) | (DWORD)ov.to.bottom << twice << 16);
    filter(across);
    wr(R_OV0_V_INC, (sh << 16) / (dh << twice) * panel_ratio() >> 8);
    wr(R_OV0_P1_BLANK_LINES, 0xFFF | (sh - 1) << 16);
    wr(R_OV0_P23_BLANK_LINES, 0x7FF | (planar ? (sh / 2 ? sh / 2 - 1 : 0) << 16 : 0));
    wr(R_OV0_BUF_PITCH(0), pitch);
    wr(R_OV0_BUF_PITCH(1), planar ? pitch / 2 : pitch);
    wr(R_OV0_X_START_END(0), (sw + left - 1) | left << 16);
    wr(R_OV0_X_START_END(1), (sw / 2 + leftuv - 1) | leftuv << 16);
    wr(R_OV0_X_START_END(2), (sw / 2 + leftuv - 1) | leftuv << 16);
    address(ov.lcl->lpGbl->fpVidMem);
    wr(R_OV0_P1_V_ACCUM_INIT, 0x180000 | 3);
    wr(R_OV0_P23_V_ACCUM_INIT, planar ? 0x180000 | 3 : 0);
    t = 0x28000 + (across << 3);
    wr(R_OV0_P1_H_ACCUM_INIT, (t << 4 & 0x000F8000) | (t << 12 & 0xF0000000));
    t = 0x28000 + (across_uv << 2);
    wr(R_OV0_P23_H_ACCUM_INIT, (t << 4 & 0x000F8000) | (t << 12 & 0x70000000));
    wr(R_OV0_SCALE_CNTL, OV0_ON | ov.format << 8);
    unlock();
}

void overlay_hide(LPDDRAWI_DDRAWSURFACE_LCL l)
{
    if (!ov.lcl || (l && !is_shown(l) && l != ov.under))
        return;
    wr(R_OV0_SCALE_CNTL, 0);
    ov.lcl = NULL;
}

/* ATIM6.DRV hides it when the mode changes. */
void overlay_lost(void)
{
    if (!(rd(R_OV0_SCALE_CNTL) & OV0_ENABLE)) {
        ov.lcl = NULL;
        ov.ready = FALSE;
    }
}

/* a flip; the change comes with the next vertical blank */
void overlay_flip(LPDDRAWI_DDRAWSURFACE_LCL to)
{
    if (ov.lcl) {
        lock();
        address(to->lpGbl->fpVidMem);
        unlock();
#ifdef ATIM6XP
        ov.lcl = to;
#endif
    }
}

DWORD WINAPI UpdateOverlay(LPDDHAL_UPDATEOVERLAYDATA d)
{
    LPDDRAWI_DDRAWSURFACE_LCL l = d->lpDDSrcSurface;
    const RECT *from = (const RECT *)&d->rSrc, *to = (const RECT *)&d->rDest;
    DWORD format;

    d->ddRVal = DD_OK;
    if (d->dwFlags & DDOVER_HIDE) {
        if (is_shown(l))
            overlay_hide(l);
        return HANDLED;
    }
    if (!(d->dwFlags & DDOVER_SHOW) && !is_shown(l))
        return HANDLED;
    if (ov.lcl && !is_shown(l)) {
        d->ddRVal = DDERR_OUTOFCAPS;
        return HANDLED;
    }
    format = yuv_format(format_of(l));
    if (!format || from->right - from->left < 2 || from->bottom <= from->top || to->right <= to->left || to->bottom <= to->top) {
        d->ddRVal = DDERR_INVALIDPARAMS;
        return HANDLED;
    }
    ov.lcl = l;
    ov.under = d->lpDDDestSurface;
    ov.format = format;
    ov.from = *from;
    ov.to = *to;
    ov.keyed = (d->dwFlags & (DDOVER_KEYDEST | DDOVER_KEYDESTOVERRIDE)) != 0;
    if (d->dwFlags & DDOVER_KEYDESTOVERRIDE)
        set_key(d->overlayFX.dckDestColorkey.dwColorSpaceLowValue);
    else if (ov.keyed)
        set_key(ov.under->ddckCKDestOverlay.dwColorSpaceLowValue);
    show();
    return HANDLED;
}

DWORD WINAPI SetOverlayPosition(OVERLAYPOSDATA *d)
{
    d->ddRVal = DD_OK;
    if (is_shown(d->lpDDSrcSurface)) {
        ov.lcl = d->lpDDSrcSurface;
        ov.to.right += d->lXPos - ov.to.left;
        ov.to.bottom += d->lYPos - ov.to.top;
        ov.to.left = d->lXPos;
        ov.to.top = d->lYPos;
        show();
    }
    return HANDLED;
}

/* DDRAW keeps the keys itself; only the one of a shown overlay matters now. */
DWORD WINAPI SetColorKey(COLORKEYDATA *d)
{
    d->ddRVal = DD_OK;
    if (d->dwFlags & DDCKEY_DESTOVERLAY && ov.lcl && ov.under == d->lpDDSurface && ov.keyed)
        set_key(d->ckNew.dwColorSpaceLowValue);
    return HANDLED;
}
