/* The way into ATIM6XP.DLL's DirectDraw and Direct3D parts for bench/xpdd.c
 * and bench/xpd3d.h, on systems whose own DirectDraw does not call the driver: ReactOS 0.4.15. It does what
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
    if (t->color || t->key)
        s.dwFlags |= DDSD_PIXELFORMAT;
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

/* ---------------------------------------------------- the video memory */

/* What HeapVidMemAllocAligned() does: ReactOS's needs its DXG.SYS. The blocks
 * by their addresses; the first is where the heap begins. */
#define BLOCKS 4000
static struct { DWORD at, end; } blocks[BLOCKS];
static int nblocks;

FLATPTR WINAPI test_alloc(LPVIDMEM h, DWORD w, DWORD rows, ALIGNMENT *a, LPLONG pitch)
{
    DWORD from = h->fpStart;
    int i;

    if (nblocks == BLOCKS)
        return 0;
    for (i = 0; ; i++) {
        const DWORD at = (from + a->start - 1) / a->start * a->start, end = i < nblocks ? blocks[i].at : h->fpEnd + 1;
        if (at + w * rows <= end) {
            for (int k = nblocks++; k > i; k--)
                blocks[k] = blocks[k - 1];
            blocks[i].at = at;
            blocks[i].end = at + w * rows;
            return at;
        }
        if (i == nblocks)
            return 0;
        from = blocks[i].end;
    }
}

void WINAPI test_free(LPVMEMHEAP h, FLATPTR p)
{
    int i = 0;
    while (i < nblocks && blocks[i].at != p)
        i++;
    if (i == nblocks)
        return;
    for (nblocks--; i < nblocks; i++)
        blocks[i] = blocks[i + 1];
}

/* ------------------------------------------------------------ Direct3D */

typedef struct {
    DD_SURFACE_LOCAL lcl;
    DD_SURFACE_GLOBAL gbl;
    DD_SURFACE_MORE more;
    DD_ATTACHLIST next;
} SURFACE3D;
static SURFACE3D *surfaces;
static DD_DIRECTDRAW_LOCAL local;
static const D3DHAL_CALLBACKS *context_calls;
static D3DHAL_CALLBACKS3 draw_calls;
static DDHAL_DDMISCELLANEOUS2CALLBACKS surface_calls;

/* what the system asks for with a GUID; its first number is enough here */
static BOOL question(PDEV *p, DWORD first, DWORD second, DWORD third, DWORD fourth, void *to, DWORD bytes)
{
    DD_GETDRIVERINFODATA i = { .dhpdev = p, .dwSize = sizeof i, .dwExpectedSize = bytes, .lpvData = to };
    DWORD *g = (DWORD *)&i.guidInfo;
    g[0] = first, g[1] = second, g[2] = third, g[3] = fourth;
    return hal.GetDriverInfo(&i) == HANDLED && i.ddRVal == DD_OK && i.dwActualSize == bytes;
}
#define STEREO 0xF828169C, 0x11D2A8E8, 0xA000F2A1, 0xF6EA83C9

static void start3d(PDEV *p, DDT3D *t)
{
    const D3DHAL_GLOBALDRIVERDATA *g = hal.lpD3DGlobalDriverData;
    D3DHAL_D3DEXTENDEDCAPS c;
    struct { DWORD n; DDPIXELFORMAT f[3]; } z;
    DWORD caps[53] = { 0, 0xFFFFFFFF, 1, sizeof caps }, formats[6] = { 0, 0xFFFFFFFF, 2, sizeof formats }, atomic[2];
    DWORD bad = 0;

    if (!surfaces)
        surfaces = EngAllocMem(FL_ZERO_MEMORY, DDT_SURFACES3D * sizeof *surfaces, TAG);
    context_calls = hal.lpD3DHALCallbacks;
    if (!surfaces || !g || !context_calls || g->dwSize != sizeof *g || context_calls->dwSize != sizeof *context_calls ||
        !(hal.ddCaps.dwCaps & DDCAPS_3D))
        bad |= 1;
    if (!question(p, 0xDDF41230, 0x11D0EC0A, 0xAA00B6A9, 0x3E99C000, &draw_calls, sizeof draw_calls) || !draw_calls.DrawPrimitives2)
        bad |= 2;
    if (!question(p, 0x406B2F00, 0x11D13E5A, 0xAA0040B6, 0x6AF9A100, &surface_calls, sizeof surface_calls) || !surface_calls.CreateSurfaceEx)
        bad |= 4;
    if (!question(p, 0x7DE41F80, 0x11D09D93, 0xA000AB89, 0x294105C9, &c, sizeof c))
        bad |= 8;
    if (!question(p, 0x93869880, 0x11D136CF, 0xAA001B9B, 0xAEB8BB00, &z, sizeof z) || z.n != 3)
        bad |= 16;
    if (!question(p, STEREO, caps, sizeof caps))
        bad |= 32;
    if (!question(p, STEREO, formats, sizeof formats))
        bad |= 64;
    if (!question(p, 0xFAD16A23, 0x11D27B66, 0xC000D783, 0x8CE57C4F, atomic, sizeof atomic) || !(atomic[1] & 1))
        bad |= 128;
    local.lpGbl = &dd;
    nblocks = 0;
    if (surfaces)
        memset(surfaces, 0, DDT_SURFACES3D * sizeof *surfaces);
    t->out[0] = g ? g->dwNumTextureFormats : 0;
    t->out[1] = c.dwTextureOpCaps;
    t->out[2] = caps[36];
    t->out[3] = formats[4];
    t->out[4] = bad;
    t->handled = HANDLED;
    t->result = bad ? DDERR_GENERIC : DD_OK;
}

static void create3d(DDT3D *t)
{
    const BOOL system = (t->caps & DDSCAPS_SYSTEMMEMORY) != 0;
    PDD_SURFACE_LOCAL list[DDT_LEVELS];
    DDSURFACEDESC s = { .dwSize = sizeof s, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT,
                        .dwWidth = t->width, .dwHeight = t->height, .ddsCaps = { t->caps }, .ddpfPixelFormat = t->format };
    DD_CANCREATESURFACEDATA can = { .lpDD = &dd, .lpDDSurfaceDesc = &s, .bIsDifferentPixelFormat = TRUE };
    DD_CREATESURFACEDATA d = { .lpDD = &dd, .lpDDSurfaceDesc = &s, .lplpSList = list, .dwSCnt = t->levels };
    DD_CREATESURFACEEXDATA ex = { .lpDDLcl = &local, .lpDDSLcl = &surfaces[t->a].lcl };
    DWORD at = t->memory;

    t->handled = HANDLED;
    t->result = DD_OK;
    if (!system && (dd_callbacks.CanCreateSurface(&can) != HANDLED || (t->result = can.ddRVal) != DD_OK))
        return;
    for (DWORD i = 0; i < t->levels; i++) {
        SURFACE3D *q = &surfaces[t->a + i];
        memset(q, 0, sizeof *q);
        list[i] = &q->lcl;
        q->lcl.lpGbl = &q->gbl;
        q->lcl.lpSurfMore = &q->more;
        q->lcl.ddsCaps.dwCaps = t->caps;
        q->more.dwSurfaceHandle = t->a + i + 1;
        q->more.ddsCapsEx.dwCaps2 = t->caps2;
        q->gbl.ddpfSurface = t->format;
        q->gbl.wWidth = t->width >> i ? t->width >> i : 1;
        q->gbl.wHeight = t->height >> i ? t->height >> i : 1;
        if (i + 1 < t->levels) {
            q->next.lpAttached = &surfaces[t->a + i + 1].lcl;
            q->lcl.lpAttachList = &q->next;
        }
        if (system) {
            q->gbl.fpVidMem = at;
            q->gbl.lPitch = (LONG)t->pitch[i];
            /* of compressed ones that is the size of the level */
            at += (t->format.dwFourCC & 0xFFFFFF) == MAKEFOURCC('D', 'X', 'T', 0) ? t->pitch[i] : t->pitch[i] * q->gbl.wHeight;
        }
    }
    if (!system) {
        t->handled = dd_callbacks.CreateSurface(&d);
        t->result = d.ddRVal;
        if (t->result != DD_OK)
            return;
        if (t->handled == NOTHANDLED) {         /* the target: DXG.SYS places it */
            DD_SURFACE_GLOBAL *g = &surfaces[t->a].gbl;
            ALIGNMENT a = { hal.vmiData.dwOffscreenAlign, hal.vmiData.dwOffscreenAlign, { 0, 0 } };
            g->lPitch = (LONG)((g->wWidth * t->format.dwRGBBitCount / 8 + a.pitch - 1) & ~(a.pitch - 1));
            g->fpVidMem = test_alloc(&heap, (DWORD)g->lPitch, g->wHeight, &a, NULL);
            g->fpHeapOffset = g->fpVidMem;
            if (t->levels != 1 || !g->fpVidMem) {
                t->result = DDERR_OUTOFVIDEOMEMORY;
                return;
            }
        }
    }
    surface_calls.CreateSurfaceEx(&ex);
    t->result = ex.ddRVal;
    for (DWORD i = 0; i < t->levels; i++) {
        t->out[i] = surfaces[t->a + i].gbl.fpVidMem;
        t->pitch[i] = (DWORD)surfaces[t->a + i].gbl.lPitch;
    }
}

static void destroy3d(DDT3D *t)
{
    for (DWORD i = 0; i < t->levels; i++) {
        SURFACE3D *q = &surfaces[t->a + i];
        DD_DESTROYSURFACEDATA d = { .lpDD = &dd, .lpDDSurface = &q->lcl };
        const FLATPTR at = q->gbl.fpVidMem;
        if (q->lcl.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) {     /* a surface without memory: forget the handle */
            DD_CREATESURFACEEXDATA ex = { .lpDDLcl = &local, .lpDDSLcl = &q->lcl };
            q->gbl.fpVidMem = 0;
            q->lcl.lpAttachList = NULL;
            surface_calls.CreateSurfaceEx(&ex);
        } else if (dd_surface_callbacks.DestroySurface(&d) == NOTHANDLED)
            test_free(NULL, at);
        t->result = DD_OK;
    }
    t->handled = HANDLED;
}

static BOOL escape3d(PDEV *p, DDT3D *t)
{
    SURFACE3D *a, *b;

    if (t->op == DDT3D_START) {
        start3d(p, t);
        return TRUE;
    }
    if (!surfaces || t->levels > DDT_LEVELS || t->b >= DDT_SURFACES3D ||
        (t->op != DDT3D_DRAW && t->op != DDT3D_CLOSE && t->a + t->levels > DDT_SURFACES3D))
        return FALSE;
    a = &surfaces[t->a];
    b = &surfaces[t->b];
    switch (t->op) {
    case DDT3D_CREATE:
        create3d(t);
        break;
    case DDT3D_DESTROY:
        destroy3d(t);
        break;
    case DDT3D_LOCK:
        CALL(DD_LOCKDATA, dd_surface_callbacks.Lock, .lpDDSurface = &a->lcl, .dwFlags = t->flags)
    case DDT3D_UNLOCK:
        CALL(DD_UNLOCKDATA, dd_surface_callbacks.Unlock, .lpDDSurface = &a->lcl)
    case DDT3D_FILL:
        CALL(DD_BLTDATA, dd_surface_callbacks.Blt, .lpDDDestSurface = &a->lcl, .rDest = t->r, .dwFlags = t->flags,
             .bltFX = { .dwSize = sizeof(DDBLTFX), .dwFillColor = t->color })
    case DDT3D_KEY:
        a->lcl.dwFlags |= DDRAWISURF_HASCKEYSRCBLT;
        a->lcl.ddckCKSrcBlt.dwColorSpaceLowValue = a->lcl.ddckCKSrcBlt.dwColorSpaceHighValue = t->color;
        t->handled = HANDLED;
        t->result = DD_OK;
        break;
    case DDT3D_OPEN: {
        D3DHAL_CONTEXTCREATEDATA d = { .lpDDLcl = &local, .lpDDSLcl = &a->lcl, .lpDDSZLcl = t->b ? &b->lcl : NULL,
                                       .dwPID = (DWORD)(ULONG_PTR)EngGetCurrentProcessId(), .dwhContext = t->flags };
        t->handled = context_calls->ContextCreate(&d);
        t->result = d.ddrval;
        t->out[0] = d.dwhContext;
        break;
    }
    case DDT3D_CLOSE: {
        D3DHAL_CONTEXTDESTROYDATA d = { .dwhContext = t->a };
        t->handled = context_calls->ContextDestroy(&d);
        t->result = d.ddrval;
        break;
    }
    case DDT3D_DRAW: {
        D3DHAL_DRAWPRIMITIVES2DATA d = { .dwhContext = t->a, .dwFlags = D3DHALDP2_USERMEMVERTICES, .dwVertexType = t->fvf,
            .lpDDCommands = &b->lcl, .dwCommandLength = t->bytes, .lpVertices = (void *)t->vertices, .dwVertexLength = t->count,
            .lpdwRStates = (DWORD *)t->states };
        d.dwVertexSize = t->width;              /* its place is ddrval's */
        t->handled = draw_calls.DrawPrimitives2(&d);
        t->result = d.ddrval;
        t->out[0] = d.dwErrorOffset;
        break;
    }
    default:
        return FALSE;
    }
    return TRUE;
}

/* a heap for OpenGL, which has no DDT_START */
void test_heap(PDEV *p)
{
    DWORD heaps = 0, codes = 0, fourcc[16];
    if (!p->heap && DrvGetDirectDrawInfo((DHPDEV)p, &hal, &heaps, NULL, &codes, NULL) && heaps == 1)
        DrvGetDirectDrawInfo((DHPDEV)p, &hal, &heaps, &heap, &codes, fourcc);
}

ULONG test_escape(PDEV *p, ULONG number, ULONG in_bytes, PVOID in, ULONG to_bytes, PVOID to)
{
    DDT *t = to;
    DD_SURFACE_LOCAL *a, *b;

    if (number == DDT_ESCAPE3D && dd.dhpdev && in_bytes >= sizeof(DDT3D) && to_bytes >= sizeof(DDT3D)) {
        if (in != to)
            memcpy(to, in, sizeof(DDT3D));
        return escape3d(p, to);
    }
    if (number != DDT_ESCAPE || in_bytes < sizeof *t || to_bytes < sizeof *t)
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
