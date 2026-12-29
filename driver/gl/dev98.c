/* ATIM6GL.DLL on Windows 98: surfaces come from DirectDraw. So does the copy of
 * a finished picture to the window, with DirectDraw's clipper. The rest is
 * ATIM6DD.DLL's, called without Direct3D in between.
 * SPDX-License-Identifier: MIT */
#include <initguid.h>
#include "dev.h"

struct _DDHAL_CREATESURFACEEXDATA {     /* missing in MinGW's headers */
    DWORD dwFlags;
    LPDDRAWI_DIRECTDRAW_LCL lpDDLcl;
    LPDDRAWI_DDRAWSURFACE_LCL lpDDSLcl;
    HRESULT ddRVal;
};

/* The driver's calls come with the Win16 lock held, as DDRAW makes them. The
 * three functions have no names, only numbers. */
DECLSPEC_IMPORT void WINAPI GetpWin16Lock(void **lock);
DECLSPEC_IMPORT void WINAPI _EnterSysLevel(void *lock);
DECLSPEC_IMPORT void WINAPI _LeaveSysLevel(void *lock);
static void *win16_lock;
#define ENTER() _EnterSysLevel(win16_lock)
#define LEAVE() _LeaveSysLevel(win16_lock)

static const M6GLHAL *hal;
static IDirectDraw7 *dd;
static IDirectDrawSurface7 *primary;
static IDirectDrawClipper *clipper;
#define DD7(s) ((IDirectDrawSurface7 *)(s))

#define OWN_HANDLES 0x10000             /* far from DirectDraw's */
static BYTE handles[16384];             /* our own, where it gives none */
static int next_handle = 1;             /* those before it are taken */

/* The driver knows surfaces by numbers. DDRAW of Windows 98 tells it about
 * each new one; where nobody has, it is done here. */
DWORD dev_handle(SURF *surface)
{
    IDirectDrawSurface7 *s = DD7(surface);
    LPDDRAWI_DDRAWSURFACE_LCL l = ((LPDDRAWI_DDRAWSURFACE_INT)s)->lpLcl;
    struct _DDHAL_CREATESURFACEEXDATA d = { 0, ((LPDDRAWI_DIRECTDRAW_INT)dd)->lpLcl, l, DD_OK };

    if (!l->lpSurfMore->dwSurfaceHandle) {
        int i = next_handle;
        while (i < COUNT(handles) - 1 && handles[i])
            i++;
        handles[i] = 1;
        next_handle = i;
        l->lpSurfMore->dwSurfaceHandle = OWN_HANDLES + (DWORD)i;
        ENTER();
        hal->CreateSurfaceEx((void *)&d);
        LEAVE();
    }
    return l->lpSurfMore->dwSurfaceHandle;
}

static void forget_surface(IDirectDrawSurface7 *s)
{
    LPDDRAWI_DDRAWSURFACE_LCL l = ((LPDDRAWI_DDRAWSURFACE_INT)s)->lpLcl;
    DWORD h = l->lpSurfMore->dwSurfaceHandle;
    if (h - OWN_HANDLES < COUNT(handles)) {
        h -= OWN_HANDLES;
        handles[h] = 0;
        if ((int)h < next_handle)
            next_handle = (int)h;
        l->lpSurfMore->dwSurfaceHandle = 0;
    }
}

SURF *dev_plain(int w, int h, int zbits)
{
    DDSURFACEDESC2 d;
    IDirectDrawSurface7 *s = NULL;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.dwWidth = (DWORD)w;
    d.dwHeight = (DWORD)h;
    d.ddsCaps.dwCaps = (zbits ? DDSCAPS_ZBUFFER : DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE) | DDSCAPS_VIDEOMEMORY;
    if (zbits) {
        d.dwFlags |= DDSD_PIXELFORMAT;
        d.ddpfPixelFormat.dwSize = sizeof d.ddpfPixelFormat;
        d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER | (zbits == 24 ? DDPF_STENCILBUFFER : 0);
        d.ddpfPixelFormat.dwZBufferBitDepth = zbits == 24 ? 32 : 16;
        d.ddpfPixelFormat.dwZBitMask = zbits == 24 ? 0xFFFFFF : 0xFFFF;
        if (zbits == 24) {
            d.ddpfPixelFormat.dwStencilBitDepth = 8;
            d.ddpfPixelFormat.dwStencilBitMask = 0xFF000000;
        }
    }
    return SUCCEEDED(IDirectDraw7_CreateSurface(dd, &d, &s, NULL)) ? (SURF *)s : NULL;
}

static void describe_texture(DDSURFACEDESC2 *d, int format, int w, int h, int levels, BOOL cube)
{
    ZeroMemory(d, sizeof *d);
    d->dwSize = sizeof *d;
    d->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d->dwWidth = (DWORD)w;
    d->dwHeight = (DWORD)h;
    d->ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY;
    if (levels > 1) {
        d->dwFlags |= DDSD_MIPMAPCOUNT;
        d->dwMipMapCount = (DWORD)levels;
        d->ddsCaps.dwCaps |= DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
    }
    if (cube) {
        d->ddsCaps.dwCaps |= DDSCAPS_COMPLEX;
        d->ddsCaps.dwCaps2 = DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES;
    }
    describe_format(&d->ddpfPixelFormat, format);
}

int dev_texture(SURF **to, int format, int w, int h, int levels, BOOL cube)
{
    DDSURFACEDESC2 d;
    IDirectDrawSurface7 *s = NULL, *next;
    HRESULT hr;
    int n = 1;

    describe_texture(&d, format, w, h, levels, cube);
    hr = IDirectDraw7_CreateSurface(dd, &d, &s, NULL);
    if (FAILED(hr))
        return hr == DDERR_OUTOFVIDEOMEMORY ? -1 : 0;
    to[0] = (SURF *)s;
    for (; cube && n < 6; to[n++] = (SURF *)next) {
        DDSCAPS2 c = { .dwCaps = DDSCAPS_TEXTURE, .dwCaps2 = DDSCAPS2_CUBEMAP | (DDSCAPS2_CUBEMAP_POSITIVEX << n) };
        if (FAILED(IDirectDrawSurface7_GetAttachedSurface(s, &c, &next)) || !next)
            break;
    }
    for (; n < levels; to[n++] = (SURF *)next, s = next) {
        DDSCAPS2 c = { .dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP };
        if (FAILED(IDirectDrawSurface7_GetAttachedSurface(s, &c, &next)))
            break;
    }
    return n;
}

void dev_free(SURF *s)
{
    forget_surface(DD7(s));
    IDirectDrawSurface7_Release(DD7(s));
}

BYTE *dev_lock(SURF *s, int *pitch, BOOL texture, DWORD block_row)
{
    DDSURFACEDESC2 d;
    d.dwSize = sizeof d;
    if (FAILED(IDirectDrawSurface7_Lock(DD7(s), NULL, &d, texture ? DDLOCK_WAIT | DDLOCK_WRITEONLY : DDLOCK_WAIT, NULL)))
        return NULL;
    *pitch = block_row ? (int)block_row : d.lPitch;     /* blocks lie close together, whatever the pitch says */
    return d.lpSurface;
}
void dev_unlock(SURF *s) { IDirectDrawSurface7_Unlock(DD7(s), NULL); }

/* --------------------------------------------------------- the driver */

BOOL dev_start(void)
{
    M6GLHAL_GET start;
    DDSURFACEDESC2 d;
    HMODULE m;

    if (hal)
        return TRUE;
    if (!win16_lock)
        GetpWin16Lock(&win16_lock);
    if (!dd) {
        if (FAILED(DirectDrawCreateEx(NULL, (void **)&dd, &IID_IDirectDraw7, NULL)))
            return FALSE;
        IDirectDraw7_SetCooperativeLevel(dd, NULL, DDSCL_NORMAL | DDSCL_FPUPRESERVE);
    }
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    if (!primary && FAILED(IDirectDraw7_CreateSurface(dd, &d, &primary, NULL)))
        return FALSE;
    if (!clipper) {
        IDirectDraw7_CreateClipper(dd, 0, &clipper, NULL);
        if (clipper)
            IDirectDrawSurface7_SetClipper(primary, clipper);
    }
    m = LoadLibraryA("ATIM6DD.DLL");
    start = m ? (M6GLHAL_GET)GetProcAddress(m, "OpenGLCalls") : NULL;
    if (!start || !(hal = start(M6GLHAL_VERSION)))
        return FALSE;
    return TRUE;
}

void dev_end(void)
{
    if (clipper)
        IDirectDrawClipper_Release(clipper);
    if (primary)
        IDirectDrawSurface7_Release(primary);
    if (dd)
        IDirectDraw7_Release(dd);
    clipper = NULL;
    primary = NULL;
    dd = NULL;
    hal = NULL;
}

BOOL dev_lost(void) { return primary && IDirectDrawSurface7_IsLost(primary) != DD_OK; }
void dev_restore(void)
{
    if (primary && FAILED(IDirectDrawSurface7_Restore(primary)))
        IDirectDraw7_RestoreAllSurfaces(dd);
}

DWORD dev_context(SURF *back, SURF *z)
{
    D3DHAL_CONTEXTCREATEDATA d;
    ZeroMemory(&d, sizeof d);
    d.lpDDLcl = ((LPDDRAWI_DIRECTDRAW_INT)dd)->lpLcl;
    d.lpDDSLcl = ((LPDDRAWI_DDRAWSURFACE_INT)back)->lpLcl;
    d.lpDDSZLcl = z ? ((LPDDRAWI_DDRAWSURFACE_INT)z)->lpLcl : NULL;
    d.dwPID = GetCurrentProcessId();
    ENTER();
    hal->ContextCreate(&d);
    LEAVE();
    return d.ddrval == DD_OK ? d.dwhContext : 0;
}
void dev_context_free(DWORD context)
{
    D3DHAL_CONTEXTDESTROYDATA d = { .dwhContext = context };
    ENTER();
    hal->ContextDestroy(&d);
    LEAVE();
}

HRESULT dev_draw(DWORD context, DWORD fvf, const BYTE *commands, DWORD bytes, const BYTE *vertices, DWORD stride)
{
    static DDRAWI_DDRAWSURFACE_LCL lcl;
    static DDRAWI_DDRAWSURFACE_GBL gbl;
    D3DHAL_DRAWPRIMITIVES2DATA d;

    gbl.fpVidMem = (FLATPTR)commands;
    lcl.lpGbl = &gbl;
    ZeroMemory(&d, sizeof d);
    d.dwhContext = context;
    d.dwFlags = D3DHALDP2_USERMEMVERTICES;
    d.dwVertexType = fvf;
    d.lpDDCommands = &lcl;
    d.dwCommandLength = bytes;
    d.lpVertices = (void *)vertices;
    d.dwVertexLength = VB_SIZE;
    d.dwVertexSize = stride;
    ENTER();
    hal->DrawPrimitives2(&d);
    LEAVE();
    return d.ddrval;
}

void dev_wait(void)
{
    ENTER();
    hal->Wait();
    LEAVE();
}
void dev_vblank(void) { IDirectDraw7_WaitForVerticalBlank(dd, DDWAITVB_BLOCKBEGIN, NULL); }

HRESULT dev_show(WIN *w)
{
    RECT to, from = { 0, 0, w->w, w->h };
    POINT p = { 0, 0 };

    ClientToScreen(w->wnd, &p);
    SetRect(&to, p.x, p.y, p.x + w->w, p.y + w->h);
    IDirectDrawClipper_SetHWnd(clipper, 0, w->wnd);
    return IDirectDrawSurface7_Blt(primary, &to, DD7(w->back), &from, DDBLT_WAIT, NULL);
}
