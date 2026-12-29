/* ATIM6XP.DLL, DirectDraw: what DXG.SYS asks about the card and its video
 * memory, and what a driver in the kernel has to take care of. The work
 * itself is in hal/atim6dd.c, hal/atim6ov.c and hal/atim6d3d.c, which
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

/* ---------------------------------------------- floats in the kernel */

static void *fpu;                       /* what the program had in the FPU */
static ULONG fpu_bytes;

static BOOL fpu_room(void)
{
    if (!fpu) {
        fpu_bytes = EngSaveFloatingPointState(NULL, 0);
        if (fpu_bytes && fpu_bytes <= 4096)
            fpu = EngAllocMem(FL_ZERO_MEMORY | FL_NONPAGED_MEMORY, fpu_bytes, TAG);
    }
    return fpu != NULL;
}

BOOL fpu_begin(void)
{
    if (!fpu)
        return FALSE;
    memset(fpu, 0, fpu_bytes);
    if (!EngSaveFloatingPointState(fpu, fpu_bytes))
        return FALSE;
    __asm__ volatile("fninit");         /* no exceptions, whatever the program has set */
    return TRUE;
}

void fpu_end(void)
{
    EngRestoreFloatingPointState(fpu);
}

/* ------------------------------------------------ the program's memory */

/* Vertices, commands and textures lie in the program's memory, which can go
 * away at any time, so that the kernel must be ready for a fault. This is what
 * other compilers do for __try and __except: an entry in the list at fs:[0]
 * for the time of the call. When a fault gets to it, it drops the stack of
 * all that ran since and goes on behind the call. */
__asm__(".text\n"
        ".globl _guarded\n"
        "_guarded:\n"
        "    pushl %ebp\n"
        "    movl %esp, %ebp\n"
        "    pushl %ebx\n"
        "    pushl %esi\n"
        "    pushl %edi\n"
        "    pushl $on_fault\n"
        "    pushl %fs:0\n"
        "    movl %esp, %fs:0\n"
        "    pushl 12(%ebp)\n"
        "    call *8(%ebp)\n"
        "    addl $4, %esp\n"
        "2:  popl %fs:0\n"
        "    addl $4, %esp\n"
        "    popl %edi\n"
        "    popl %esi\n"
        "    popl %ebx\n"
        "    popl %ebp\n"
        "    ret\n"
        "on_fault:\n"                  /* (the exception, our entry, the CPU's state, ...) */
        "    movl 4(%esp), %eax\n"
        "    testl $6, 4(%eax)\n"      /* somebody else drops the stack */
        "    movl $1, %eax\n"
        "    jnz 1f\n"
        "    movl 8(%esp), %esp\n"
        "    cld\n"
        "    movl $-1, %eax\n"         /* FAULT */
        "    jmp 2b\n"
        "1:  ret\n");

/* ------------------------------------------------------------ surfaces */

/* DXG.SYS does not know how much memory these take. */
DWORD yuv_place(LPDDHAL_CREATESURFACEDATA d, VIDEOMEMORY *heap)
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
    return NOTHANDLED;                  /* DXG.SYS takes them from the heap */
}

/* draw.c keeps in mind what it has put into the engine's registers */
static DWORD WINAPI blt(LPDDHAL_BLTDATA d)
{
    DWORD r = Blt(d);
    gdi_registers_lost();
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

static BOOL same(const GUID *a, const GUID *b)
{
    const DWORD *x = (const DWORD *)a, *y = (const DWORD *)b;
    return x[0] == y[0] && x[1] == y[1] && x[2] == y[2] && x[3] == y[3];
}

static DWORD WINAPI driver_info(PDD_GETDRIVERINFODATA d)
{
    static const GUID nt = { 0x6FE9ECDE, 0xDF89, 0x11D1, { 0x9D, 0xB0, 0x00, 0x60, 0x08, 0x27, 0x71, 0xBA } };
    static const GUID private = { 0xFAD16A23, 0x7B66, 0x11D2, { 0x83, 0xD7, 0x00, 0xC0, 0x4F, 0x7C, 0xE5, 0x8C } };

    if (same(&d->guidInfo, &nt)) {
        DD_NTCALLBACKS cb = { .dwSize = sizeof cb, .dwFlags = DDHAL_NTCB32_SETEXCLUSIVEMODE | DDHAL_NTCB32_FLIPTOGDISURFACE,
                              .SetExclusiveMode = set_exclusive, .FlipToGDISurface = FlipToGDISurface };
        answer(d, &cb, sizeof cb);
    } else if (same(&d->guidInfo, &private)) {
        /* CreateSurface gets all levels of a texture in one call: see there */
        DD_NTPRIVATEDRIVERCAPS c = { sizeof c, DDHAL_PRIVATECAP_ATOMICSURFACECREATION };
        answer(d, &c, sizeof c);
    } else if (fpu)
        return GetDriverInfo(d);
    else
        d->ddRVal = DDERR_CURRENTLYNOTAVAIL;
    return HANDLED;
}

/* Called twice: for the counts, then with room for the heap and the codes. */
BOOL APIENTRY DrvGetDirectDrawInfo(DHPDEV dhpdev, DD_HALINFO *h, DWORD *heaps, VIDEOMEMORY *heap, DWORD *codes, DWORD *fourcc)
{
    static const DWORD formats[9] = { MAKEFOURCC('Y', 'U', 'Y', '2'), MAKEFOURCC('U', 'Y', 'V', 'Y'),
                                      MAKEFOURCC('Y', 'V', '1', '2'), MAKEFOURCC('I', 'Y', 'U', 'V'),
                                      /* only for textures */
                                      MAKEFOURCC('D', 'X', 'T', '1'), MAKEFOURCC('D', 'X', 'T', '2'),
                                      MAKEFOURCC('D', 'X', 'T', '3'), MAKEFOURCC('D', 'X', 'T', '4'),
                                      MAKEFOURCC('D', 'X', 'T', '5') };
    const D3DHAL_CALLBACKS *functions;
    const D3DHAL_GLOBALDRIVERDATA *global = d3d_global(&functions);
    const DWORD count = fpu_room() ? 9 : 4;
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
    h->ddCaps.dwNumFourCCCodes = count;
    h->ddCaps.dwVidMemTotal = h->ddCaps.dwVidMemFree = room ? m6->vram - used : 0;

    if (fpu) {
        h->ddCaps.dwCaps |= DDCAPS_3D | DDCAPS_BLTDEPTHFILL;
        h->ddCaps.dwCaps2 |= DDCAPS2_WIDESURFACES;
        h->ddCaps.dwZBufferBitDepths = DDBD_16 | DDBD_32;
        h->ddCaps.ddsCaps.dwCaps |= DDSCAPS_3DDEVICE | DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER | DDSCAPS_MIPMAP;
        h->lpD3DGlobalDriverData = (void *)global;
        h->lpD3DHALCallbacks = (void *)functions;
        h->dwFlags |= DDHALINFO_GETDRIVERINFO2;         /* DirectX 8's questions too */
    }

    *heaps = room;                                      /* all the memory behind the screen */
    if (heap && room) {
        memset(heap, 0, sizeof *heap);
        heap->dwFlags = VIDMEM_ISLINEAR;
        heap->fpStart = used;
        heap->fpEnd = m6->vram - 1;
        p->heap = heap;                 /* the system goes on to use the list at this address */
    }
    *codes = count;
    if (fourcc)
        memcpy(fourcc, formats, count * sizeof *formats);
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
    gl_heap_gone((PDEV *)dhpdev);
    ((PDEV *)dhpdev)->heap = NULL;
}
