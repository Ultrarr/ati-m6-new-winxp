/* ATIM6XP.DLL - the display driver of the Mobility Radeon (M6) for Windows
 * XP, in the kernel under WIN32K.SYS: modes, the screen's surface, colours.
 * draw.c and text.c draw, pointer.c has the pointer, and hal/atim6cp.c,
 * which Windows 98 has too, talks to the engine.
 * SPDX-License-Identifier: MIT */
#include "xpdrv.h"
#include "atim6xp.h"
#include "m6hal.h"

M6INFO *m6;
volatile DWORD *regs;

/* GCC calls these by itself */
void *memcpy(void *to, const void *from, size_t n)
{
    void *t = to;
    size_t d = n / 4;
    n &= 3;
    __asm__ volatile("rep movsl; movl %3, %%ecx; rep movsb" : "+D"(t), "+S"(from), "+c"(d) : "r"(n) : "memory");
    return to;
}
void *memset(void *to, int v, size_t n)
{
    void *t = to;
    __asm__ volatile("rep stosb" : "+D"(t), "+c"(n) : "a"(v) : "memory");
    return to;
}

BOOL ask(HANDLE miniport, DWORD code, void *in, DWORD in_bytes, void *to, DWORD to_bytes)
{
    DWORD done;
    return !EngDeviceIoControl(miniport, code, in, in_bytes, to, to_bytes, &done);
}

/* ---------------------------------------------------------------- modes */

/* all modes, for EngFreeMem */
static VIDEO_MODE_INFORMATION *modes_of(HANDLE miniport, ULONG *count)
{
    VIDEO_NUM_MODES n;
    VIDEO_MODE_INFORMATION *v;

    if (!ask(miniport, IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES, NULL, 0, &n, sizeof n) || !n.NumModes ||
        n.ModeInformationLength != sizeof *v)
        return NULL;
    v = EngAllocMem(FL_ZERO_MEMORY, n.NumModes * sizeof *v, TAG);
    if (v && !ask(miniport, IOCTL_VIDEO_QUERY_AVAIL_MODES, NULL, 0, v, n.NumModes * sizeof *v)) {
        EngFreeMem(v);
        return NULL;
    }
    *count = n.NumModes;
    return v;
}

ULONG APIENTRY DrvGetModes(HANDLE miniport, ULONG bytes, DEVMODEW *d)
{
    static const WCHAR name[] = L"atim6xp";
    ULONG n, i;
    VIDEO_MODE_INFORMATION *v = modes_of(miniport, &n);

    if (!v)
        return 0;
    if (d) {
        if (n > bytes / sizeof *d)
            n = bytes / sizeof *d;
        memset(d, 0, n * sizeof *d);
        for (i = 0; i < n; i++, d++) {
            memcpy(d->dmDeviceName, name, sizeof name);
            d->dmSpecVersion = d->dmDriverVersion = DM_SPECVERSION;
            d->dmSize = sizeof *d;
            d->dmBitsPerPel = v[i].BitsPerPlane;
            d->dmPelsWidth = v[i].VisScreenWidth;
            d->dmPelsHeight = v[i].VisScreenHeight;
            d->dmDisplayFrequency = v[i].Frequency;
            d->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_DISPLAYFLAGS;
        }
    }
    EngFreeMem(v);
    return n * sizeof(DEVMODEW);
}

/* the mode asked for; what is 0 may be anything */
static BOOL find_mode(PDEV *p, const DEVMODEW *d)
{
    ULONG n, i;
    VIDEO_MODE_INFORMATION *v = modes_of(p->miniport, &n);

    if (!v)
        return FALSE;
    for (i = 0; i < n; i++)
        if ((!d->dmPelsWidth || d->dmPelsWidth == v[i].VisScreenWidth) &&
            (!d->dmPelsHeight || d->dmPelsHeight == v[i].VisScreenHeight) &&
            (!d->dmBitsPerPel || d->dmBitsPerPel == v[i].BitsPerPlane) &&
            (d->dmDisplayFrequency <= 1 || d->dmDisplayFrequency == v[i].Frequency))
            break;
    if (i < n)
        p->mode = v[i];
    EngFreeMem(v);
    return i < n;
}

/* --------------------------------------------------------------- colours */

/* the 20 colours of Windows, 10 at each end; a gray ramp between them */
static HPALETTE make_palette(PDEV *p)
{
    static const DWORD fixed[20] = {
        0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0, 0xC0DCC0, 0xA6CAF0,
        0xFFFBF0, 0xA0A0A4, 0x808080, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF };
    ULONG bgr[256], i;

    if (p->mode.BitsPerPlane != 8)
        return EngCreatePalette(PAL_BITFIELDS, 0, NULL, p->mode.RedMask, p->mode.GreenMask, p->mode.BlueMask);
    for (i = 0; i < 256; i++) {
        DWORD c = i < 10 ? fixed[i] : i > 245 ? fixed[i - 236] : i * 0x010101;
        p->colors[i] = c;
        bgr[i] = c >> 16 | (c & 0xFF00) | (c & 0xFF) << 16;
    }
    return EngCreatePalette(PAL_INDEXED, 256, bgr, 0, 0, 0);
}

static void load_colors(PDEV *p, ULONG first, ULONG count)
{
    wr(R_PALETTE_INDEX, first);
    for (; count; count--)
        wr(R_PALETTE_DATA, p->colors[first++]);
}

BOOL APIENTRY DrvSetPalette(DHPDEV dhpdev, PALOBJ *palo, FLONG fl, ULONG start, ULONG count)
{
    PDEV *p = (PDEV *)dhpdev;
    ULONG i;

    if (p->mode.BitsPerPlane != 8 || start > 255 || count > 256 - start)
        return FALSE;
    /* red, green, blue, 0 in memory */
    if (PALOBJ_cGetColors(palo, start, count, p->colors + start) != count)
        return FALSE;
    for (i = start; i < start + count; i++) {
        DWORD c = p->colors[i];
        p->colors[i] = (c & 0xFF) << 16 | (c & 0xFF00) | (c >> 16 & 0xFF);
    }
    load_colors(p, start, count);
    return TRUE;
}

ULONG APIENTRY DrvDitherColor(DHPDEV dhpdev, ULONG mode, ULONG rgb, ULONG *to)
{
    return EngDitherColor(((PDEV *)dhpdev)->hdev, mode, rgb, to);
}

/* --------------------------------------------------------------- devices */

static void describe(PDEV *p, GDIINFO *g, DEVINFO *d)
{
    static const LOGFONTW system = { 16, 7, 0, 0, 700, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, VARIABLE_PITCH | FF_DONTCARE, L"System" };
    static const LOGFONTW variable = { 12, 9, 0, 0, 400, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_STROKE_PRECIS, PROOF_QUALITY, VARIABLE_PITCH | FF_DONTCARE, L"MS Sans Serif" };
    static const LOGFONTW fixed = { 12, 9, 0, 0, 400, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_STROKE_PRECIS, PROOF_QUALITY, FIXED_PITCH | FF_DONTCARE, L"Courier" };
    ULONG bpp = p->mode.BitsPerPlane;

    g->ulVersion = 0x5001;
    g->ulTechnology = DT_RASDISPLAY;
    g->ulHorzSize = p->mode.XMillimeter;
    g->ulVertSize = p->mode.YMillimeter;
    g->ulHorzRes = g->ulPanningHorzRes = p->mode.VisScreenWidth;
    g->ulVertRes = g->ulPanningVertRes = p->mode.VisScreenHeight;
    g->cBitsPixel = bpp;
    g->cPlanes = 1;
    g->ulNumColors = bpp == 8 ? 20 : (ULONG)-1;
    g->ulNumPalReg = bpp == 8 ? 256 : 0;
    g->ulVRefresh = p->mode.Frequency;
    g->ulBltAlignment = 1;              /* the engine draws from any pixel on */
    g->ulLogPixelsX = g->ulLogPixelsY = 96;
    g->flTextCaps = TC_RA_ABLE;
    g->ulDACRed = p->mode.NumberRedBits;
    g->ulDACGreen = p->mode.NumberGreenBits;
    g->ulDACBlue = p->mode.NumberBlueBits;
    g->ulAspectX = g->ulAspectY = 36;
    g->ulAspectXY = 51;
    g->xStyleStep = g->yStyleStep = 1;
    g->denStyleStep = 3;
    g->szlPhysSize.cx = g->szlPhysSize.cy = 0;

    /* of an ordinary monitor, for halftones */
    g->ciDevice.Red.x = 6700;
    g->ciDevice.Red.y = 3300;
    g->ciDevice.Green.x = 2100;
    g->ciDevice.Green.y = 7100;
    g->ciDevice.Blue.x = 1400;
    g->ciDevice.Blue.y = 800;
    g->ciDevice.AlignmentWhite.x = 3127;
    g->ciDevice.AlignmentWhite.y = 3290;
    g->ciDevice.RedGamma = g->ciDevice.GreenGamma = g->ciDevice.BlueGamma = 20000;
    g->ulPrimaryOrder = PRIMARY_ORDER_CBA;
    g->ulHTPatternSize = HT_PATSIZE_4x4_M;
    g->ulHTOutputFormat = bpp == 8 ? HT_FORMAT_8BPP : bpp == 16 ? HT_FORMAT_16BPP : HT_FORMAT_32BPP;
    g->flHTFlags = HT_FLAG_ADDITIVE_PRIMS;

    p->format = bpp == 8 ? BMF_8BPP : bpp == 16 ? BMF_16BPP : BMF_32BPP;
    d->flGraphicsCaps = GCAPS_OPAQUERECT | GCAPS_ASYNCMOVE | GCAPS_GRAY16 |
                        (bpp == 8 ? GCAPS_PALMANAGED | GCAPS_COLOR_DITHER : 0);
    d->flGraphicsCaps2 = GCAPS2_ALPHACURSOR;
    d->lfDefaultFont = system;
    d->lfAnsiVarFont = variable;
    d->lfAnsiFixFont = fixed;
    d->iDitherFormat = p->format;
    d->cxDither = d->cyDither = 8;
    d->hpalDefault = p->palette;
}

DHPDEV APIENTRY DrvEnablePDEV(DEVMODEW *dm, LPWSTR address, ULONG patterns, HSURF *pattern, ULONG caps_bytes,
                              ULONG *caps, ULONG info_bytes, DEVINFO *info, HDEV hdev, LPWSTR name, HANDLE miniport)
{
    PDEV *p;
    GDIINFO g;
    DEVINFO d;

    p = EngAllocMem(FL_ZERO_MEMORY, sizeof *p, TAG);
    if (!p)
        return NULL;
    p->miniport = miniport;
    if (!find_mode(p, dm) || !ask(miniport, IOCTL_VIDEO_ATIM6_INFO, NULL, 0, &p->m6, sizeof p->m6) ||
        p->m6->version != M6_VERSION)
        goto fail;
    p->palette = make_palette(p);
    if (!p->palette)
        goto fail;
    memset(&g, 0, sizeof g);
    memset(&d, 0, sizeof d);
    describe(p, &g, &d);
    memcpy(caps, &g, min(sizeof g, caps_bytes));
    memcpy(info, &d, min(sizeof d, info_bytes));
    return (DHPDEV)p;

fail:
    EngFreeMem(p);
    return NULL;
}

VOID APIENTRY DrvCompletePDEV(DHPDEV dhpdev, HDEV hdev)
{
    ((PDEV *)dhpdev)->hdev = hdev;
}

VOID APIENTRY DrvDisablePDEV(DHPDEV dhpdev)
{
    PDEV *p = (PDEV *)dhpdev;

    gl_heap_gone(p);
    EngDeletePalette(p->palette);
    EngFreeMem(p);
}

/* the mode of this PDEV, on a black screen */
static BOOL enter_mode(PDEV *p)
{
    VIDEO_MODE v = { p->mode.ModeIndex };

    m6 = p->m6;
    regs = (volatile DWORD *)m6->regs_lin;
    if (!ask(p->miniport, IOCTL_VIDEO_SET_CURRENT_MODE, &v, sizeof v, NULL, 0))
        return FALSE;
    flips_lost();
    gl_lost();
    if (p->fb)
        memset(p->fb, 0, p->mode.ScreenStride * p->mode.VisScreenHeight);
    if (p->mode.BitsPerPlane == 8)
        load_colors(p, 0, 256);
    return TRUE;
}

VOID APIENTRY DrvDisableSurface(DHPDEV dhpdev)
{
    PDEV *p = (PDEV *)dhpdev;
    VIDEO_MEMORY v = { p->fb };

    if (p->pso_plain)
        EngUnlockSurface(p->pso_plain);
    if (p->plain)
        EngDeleteSurface(p->plain);
    if (p->surface)
        EngDeleteSurface(p->surface);
    if (p->fb) {
        engine_wait();
        ask(p->miniport, IOCTL_VIDEO_UNMAP_VIDEO_MEMORY, &v, sizeof v, NULL, 0);
    }
    p->pso_plain = NULL;
    p->plain = p->surface = NULL;
    p->fb = NULL;
}

HSURF APIENTRY DrvEnableSurface(DHPDEV dhpdev)
{
    PDEV *p = (PDEV *)dhpdev;
    VIDEO_MEMORY want = { NULL };
    VIDEO_MEMORY_INFORMATION got;
    SIZEL size = { p->mode.VisScreenWidth, p->mode.VisScreenHeight };

    if (!enter_mode(p) || !ask(p->miniport, IOCTL_VIDEO_MAP_VIDEO_MEMORY, &want, sizeof want, &got, sizeof got))
        return NULL;
    p->fb = got.FrameBufferBase;
    m6->fb_lin = (DWORD)p->fb;
    memset(p->fb, 0, p->mode.ScreenStride * p->mode.VisScreenHeight);

    p->surface = (HSURF)EngCreateBitmap(size, p->mode.ScreenStride, p->format, BMF_TOPDOWN, p->fb);
    p->plain = (HSURF)EngCreateBitmap(size, p->mode.ScreenStride, p->format, BMF_TOPDOWN, p->fb);
    if (!p->surface || !p->plain || !EngAssociateSurface(p->surface, p->hdev, HOOKS) ||
        !EngAssociateSurface(p->plain, p->hdev, 0) || !(p->pso_plain = EngLockSurface(p->plain))) {
        DrvDisableSurface(dhpdev);
        return NULL;
    }
    return p->surface;
}

/* FALSE: a program takes the whole screen, another mode comes, or the
 * machine goes to sleep. TRUE: back again. */
BOOL APIENTRY DrvAssertMode(DHPDEV dhpdev, BOOL on)
{
    PDEV *p = (PDEV *)dhpdev;

    if (on) {
        if (!enter_mode(p))
            return FALSE;
        m6->fb_lin = (DWORD)p->fb;
        pointer_restore(p);
        return TRUE;
    }
    engine_wait();
    pointer_hide();
    return ask(p->miniport, IOCTL_VIDEO_RESET_DEVICE, NULL, 0, NULL, 0);
}

VOID APIENTRY DrvDisableDriver(VOID)
{
}

static const DRVFN functions[] = {
    { INDEX_DrvEnablePDEV, (PFN)DrvEnablePDEV },
    { INDEX_DrvCompletePDEV, (PFN)DrvCompletePDEV },
    { INDEX_DrvDisablePDEV, (PFN)DrvDisablePDEV },
    { INDEX_DrvEnableSurface, (PFN)DrvEnableSurface },
    { INDEX_DrvDisableSurface, (PFN)DrvDisableSurface },
    { INDEX_DrvAssertMode, (PFN)DrvAssertMode },
    { INDEX_DrvDisableDriver, (PFN)DrvDisableDriver },
    { INDEX_DrvGetModes, (PFN)DrvGetModes },
    { INDEX_DrvSetPalette, (PFN)DrvSetPalette },
    { INDEX_DrvDitherColor, (PFN)DrvDitherColor },
    { INDEX_DrvSetPointerShape, (PFN)DrvSetPointerShape },
    { INDEX_DrvMovePointer, (PFN)DrvMovePointer },
    { INDEX_DrvBitBlt, (PFN)DrvBitBlt },
    { INDEX_DrvCopyBits, (PFN)DrvCopyBits },
    { INDEX_DrvTextOut, (PFN)DrvTextOut },
    { INDEX_DrvLineTo, (PFN)DrvLineTo },
    { INDEX_DrvStrokePath, (PFN)DrvStrokePath },
    { INDEX_DrvRealizeBrush, (PFN)DrvRealizeBrush },
    { INDEX_DrvSynchronize, (PFN)DrvSynchronize },
    { INDEX_DrvGetDirectDrawInfo, (PFN)DrvGetDirectDrawInfo },
    { INDEX_DrvEnableDirectDraw, (PFN)DrvEnableDirectDraw },
    { INDEX_DrvDisableDirectDraw, (PFN)DrvDisableDirectDraw },
    { INDEX_DrvEscape, (PFN)DrvEscape },
};

/* the entry point */
BOOL APIENTRY DrvEnableDriver(ULONG version, ULONG bytes, DRVENABLEDATA *d)
{
    if (version < DDI_DRIVER_VERSION_NT5_01 || bytes < sizeof *d)
        return FALSE;
    d->iDriverVersion = DDI_DRIVER_VERSION_NT5_01;
    d->c = sizeof functions / sizeof *functions;
    d->pdrvfn = (DRVFN *)functions;
    return TRUE;
}
