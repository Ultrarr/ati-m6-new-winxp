/* The way into ATIM6XP.DLL's DirectDraw part for bench/xpdd.c, on systems
 * whose own DirectDraw does not call the driver: ReactOS 0.4.15. It does what
 * DXG.SYS does around the calls. It believes all that the program says, so it
 * is only in the test build (build/test/atim6xp.dll).
 * SPDX-License-Identifier: MIT */
#include "m6hal.h"
#include "ddtest.h"

static DD_SURFACE_LOCAL lcl[DDT_SURFACES];
static DD_SURFACE_GLOBAL gbl[DDT_SURFACES];
static DD_SURFACE_MORE more[DDT_SURFACES];
static DD_DIRECTDRAW_GLOBAL dd;
static DD_HALINFO hal;
static VIDEOMEMORY heap;
static FLATPTR next;                    /* free from here on; nothing is given back */

static void start(PDEV *p, DDT *t)
{
    DD_CALLBACKS cb;
    DD_SURFACECALLBACKS surface;
    DD_PALETTECALLBACKS palette;
    DD_NTCALLBACKS nt;
    DD_GETDRIVERINFODATA i = { .dhpdev = p, .dwSize = sizeof i, .dwExpectedSize = sizeof nt, .lpvData = &nt,
        .guidInfo = { 0x6FE9ECDE, 0xDF89, 0x11D1, { 0x9D, 0xB0, 0x00, 0x60, 0x08, 0x27, 0x71, 0xBA } } };
    DWORD heaps = 0, codes = 0, fourcc[16], bad = 0;

    memset(lcl, 0, sizeof lcl);
    memset(gbl, 0, sizeof gbl);
    if (!DrvGetDirectDrawInfo((DHPDEV)p, &hal, &heaps, NULL, &codes, NULL) || heaps > 1 || codes > 16 ||
        !DrvGetDirectDrawInfo((DHPDEV)p, &hal, &heaps, &heap, &codes, fourcc))
        bad |= 1;
    if (!DrvEnableDirectDraw((DHPDEV)p, &cb, &surface, &palette) || cb.dwSize != sizeof cb || surface.dwSize != sizeof surface)
        bad |= 2;
    if (hal.dwSize != sizeof hal || !hal.GetDriverInfo || hal.GetDriverInfo(&i) != HANDLED || i.ddRVal != DD_OK ||
        nt.dwSize != sizeof nt || !nt.FlipToGDISurface)
        bad |= 4;
    dd.dhpdev = p;
    next = heap.fpStart;
    lcl[0].lpGbl = &gbl[0];
    lcl[0].lpSurfMore = &more[0];
    lcl[0].ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP;
    gbl[0].fpVidMem = hal.vmiData.fpPrimary;
    gbl[0].lPitch = hal.vmiData.lDisplayPitch;
    gbl[0].wWidth = hal.vmiData.dwDisplayWidth;
    gbl[0].wHeight = hal.vmiData.dwDisplayHeight;
    gbl[0].ddpfSurface = hal.vmiData.ddpfDisplay;
    t->out[0] = heaps;
    t->out[1] = heap.fpStart;
    t->out[2] = heap.fpEnd;
    t->out[3] = codes;
    t->out[4] = hal.ddCaps.dwCaps;
    t->out[5] = bad;
    t->handled = HANDLED;
    t->result = DD_OK;
}

static void create(DDT *t)
{
    DD_SURFACE_LOCAL *l = &lcl[t->a];
    DD_SURFACE_GLOBAL *g = &gbl[t->a];
    DDSURFACEDESC s = { .dwSize = sizeof s, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT };
    DD_CANCREATESURFACEDATA can = { .lpDD = &dd, .lpDDSurfaceDesc = &s, .bIsDifferentPixelFormat = t->color || t->key };
    DD_CREATESURFACEDATA d = { .lpDD = &dd, .lpDDSurfaceDesc = &s, .lplpSList = &l, .dwSCnt = 1 };
    DWORD bytes;

    s.dwWidth = (DWORD)t->from.right;
    s.dwHeight = (DWORD)t->from.bottom;
    s.ddsCaps.dwCaps = t->b;
    s.ddpfPixelFormat = hal.vmiData.ddpfDisplay;
    if (t->color) {
        s.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
        s.ddpfPixelFormat.dwFourCC = t->color;
        s.ddpfPixelFormat.dwRGBBitCount = 0;
    } else if (t->key)
        s.ddpfPixelFormat.dwRGBBitCount = t->key;
    t->handled = dd_callbacks.CanCreateSurface(&can);
    t->result = can.ddRVal;
    if (t->handled != HANDLED || t->result != DD_OK)
        return;
    memset(l, 0, sizeof *l);
    memset(g, 0, sizeof *g);
    l->lpGbl = g;
    l->lpSurfMore = &more[t->a];
    l->ddsCaps.dwCaps = t->b;
    g->wWidth = s.dwWidth;
    g->wHeight = s.dwHeight;
    g->ddpfSurface = s.ddpfPixelFormat;
    t->handled = dd_callbacks.CreateSurface(&d);
    t->result = d.ddRVal;
    if (g->fpVidMem == DDHAL_PLEASEALLOC_BLOCKSIZE)
        bytes = g->dwBlockSizeX * g->dwBlockSizeY;
    else {
        g->lPitch = (LONG)((g->wWidth * g->ddpfSurface.dwRGBBitCount / 8 + hal.vmiData.dwOffscreenAlign - 1) &
                           ~(hal.vmiData.dwOffscreenAlign - 1));
        bytes = (DWORD)g->lPitch * g->wHeight;
    }
    if (next + bytes - 1 > heap.fpEnd) {
        t->result = DDERR_OUTOFVIDEOMEMORY;
        return;
    }
    g->fpVidMem = next;
    next = (next + bytes + 15) & ~15ul;
    t->out[0] = g->fpVidMem;
    t->out[1] = (DWORD)g->lPitch;
}

#define CALL(type, function, ...) {                                             \
        type d = { .lpDD = &dd, __VA_ARGS__ };                                  \
        t->handled = function(&d);                                              \
        t->result = d.ddRVal;                                                   \
        break;                                                                  \
    }

ULONG APIENTRY DrvEscape(SURFOBJ *pso, ULONG number, ULONG in_bytes, PVOID in, ULONG to_bytes, PVOID to)
{
    PDEV *p = screen(pso);
    DDT *t = to;
    DD_SURFACE_LOCAL *a, *b;

    if (number != DDT_ESCAPE || !p || in_bytes < sizeof *t || to_bytes < sizeof *t)
        return 0;
    if (in != to)
        memcpy(to, in, sizeof *t);
    if (t->op != DDT_REGISTER && ((t->a >= DDT_SURFACES && t->a != DDT_NONE) || (t->b >= DDT_SURFACES && t->op >= DDT_BLT && t->b != DDT_NONE)))
        return 0;
    if (t->op != DDT_START && !dd.dhpdev)
        return 0;
    a = t->a < DDT_SURFACES ? &lcl[t->a] : NULL;
    b = t->b < DDT_SURFACES ? &lcl[t->b] : NULL;
    switch (t->op) {
    case DDT_START:
        start(p, t);
        break;
    case DDT_MAP: {
        DD_MAPMEMORYDATA d = { .lpDD = &dd, .bMap = t->a != 0, .hProcess = (HANDLE)-1, .fpProcess = t->b };
        t->handled = dd_callbacks.MapMemory(&d);
        t->result = d.ddRVal;
        t->out[0] = d.fpProcess;
        break;
    }
    case DDT_CREATE:
        create(t);
        break;
    case DDT_DESTROY:
        CALL(DD_DESTROYSURFACEDATA, dd_surface_callbacks.DestroySurface, .lpDDSurface = a)
    case DDT_BLT:
        CALL(DD_BLTDATA, dd_surface_callbacks.Blt, .lpDDDestSurface = a, .lpDDSrcSurface = b, .rDest = t->to, .rSrc = t->from,
             .dwFlags = t->flags, .bltFX = { .dwSize = sizeof(DDBLTFX), .dwROP = t->rop, .dwFillColor = t->color,
                                             .ddckSrcColorkey = { t->key, t->key } })
    case DDT_LOCK:
        CALL(DD_LOCKDATA, dd_surface_callbacks.Lock, .lpDDSurface = a, .dwFlags = t->flags)
    case DDT_UNLOCK:
        CALL(DD_UNLOCKDATA, dd_surface_callbacks.Unlock, .lpDDSurface = a)
    case DDT_FLIP: {
        DD_FLIPDATA d = { .lpDD = &dd, .lpSurfCurr = a, .lpSurfTarg = b, .dwFlags = t->flags };
        t->handled = dd_surface_callbacks.Flip(&d);
        t->result = d.ddRVal;
        if (t->key && t->result == DD_OK) {
            FLATPTR v = a->lpGbl->fpVidMem;
            a->lpGbl->fpVidMem = b->lpGbl->fpVidMem;
            b->lpGbl->fpVidMem = v;
        }
        break;
    }
    case DDT_TO_GDI:
        CALL(DD_FLIPTOGDISURFACEDATA, FlipToGDISurface, .dwToGDI = 1)
    case DDT_BLT_STATUS:
        CALL(DD_GETBLTSTATUSDATA, dd_surface_callbacks.GetBltStatus, .lpDDSurface = a, .dwFlags = t->flags)
    case DDT_FLIP_STATUS:
        CALL(DD_GETFLIPSTATUSDATA, dd_surface_callbacks.GetFlipStatus, .lpDDSurface = a, .dwFlags = t->flags)
    case DDT_VBLANK: {
        DD_WAITFORVERTICALBLANKDATA d = { .lpDD = &dd, .dwFlags = t->flags };
        t->handled = dd_callbacks.WaitForVerticalBlank(&d);
        t->result = d.ddRVal;
        t->out[0] = d.bIsInVB;
        break;
    }
    case DDT_OVERLAY:
        CALL(DD_UPDATEOVERLAYDATA, dd_surface_callbacks.UpdateOverlay, .lpDDDestSurface = b, .lpDDSrcSurface = a, .rDest = t->to,
             .rSrc = t->from, .dwFlags = t->flags)
    case DDT_POSITION:
        CALL(DD_SETOVERLAYPOSITIONDATA, dd_surface_callbacks.SetOverlayPosition, .lpDDSrcSurface = a, .lpDDDestSurface = b,
             .lXPos = t->to.left, .lYPos = t->to.top)
    case DDT_KEY:
        a->ddckCKDestOverlay.dwColorSpaceLowValue = a->ddckCKDestOverlay.dwColorSpaceHighValue = t->key;
        CALL(DD_SETCOLORKEYDATA, dd_surface_callbacks.SetColorKey, .lpDDSurface = a, .dwFlags = t->flags, .ckNew = { t->key, t->key })
    case DDT_REGISTER:
        t->out[0] = t->a < M6_REGS ? rd(t->a & ~3ul) : 0;
        t->handled = HANDLED;
        break;
    default:
        return 0;
    }
    return 1;
}
