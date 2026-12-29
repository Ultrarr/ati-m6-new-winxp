/* ATIM6XP.DLL, OpenGL: the way in for ATIM6OGL.DLL, through DrvEscape. It
 * gives surfaces and contexts to programs, as DXG.SYS does for Direct3D, and
 * keeps them apart: whatever numbers and addresses a program sends, it gets
 * at its own surfaces only. The drawing is hal/atim6d3d.c's.
 *
 * win32k holds the lock of the screen during an escape, as during DirectDraw's
 * calls. When a program ends, win32k frees its DRIVEROBJ, and we what it had.
 * SPDX-License-Identifier: MIT */
#include "m6hal.h"
#include "m6glhal.h"
#include "m6glesc.h"

const M6GLHAL *WINAPI OpenGLCalls(DWORD version);       /* hal/atim6d3d.c */

HANDLE APIENTRY EngCreateDriverObj(PVOID object, BOOL (APIENTRY *gone)(void *driverobj), HDEV hdev);
typedef struct { PVOID object; PVOID gone; HDEV hdev; DHPDEV dhpdev; } DRIVEROBJECT;

#define FACES 6
typedef struct {
    DD_SURFACE_LOCAL lcl;
    DD_SURFACE_GLOBAL gbl;
    DD_SURFACE_MORE more;
} ONE;                                  /* a surface: the largest level, or a face */
typedef struct {
    DWORD epoch;                        /* in another one what it held is gone */
    PDEV *p;                            /* whose heap has the memory; NULL: that heap is no more */
    DD_ATTACHLIST faces[FACES - 1];
    ONE one[];                          /* 6 of a cube map */
} OBJECT;

#define PAGE 256
typedef struct PROGRAM {
    struct PROGRAM *link;
    DWORD pid;
    FLATPTR memory;                     /* the video memory in its address space */
    DD_DIRECTDRAW_GLOBAL dd;
    DD_DIRECTDRAW_LOCAL local;
    DWORD least;                        /* no free number below this one */
    OBJECT **pages[M6GL_SURFACES / PAGE];
} PROGRAM;
static PROGRAM *programs;
static DWORD live;                      /* surfaces of all */
static DWORD epoch = 1;

/* Another mode: nothing of the video memory is left, and the screen may lie where surfaces were. */
void gl_lost(void)
{
    epoch++;
    for (PROGRAM *g = programs; g; g = g->link)
        gl_contexts_gone(&g->local);
}

/* ----------------------------------------------------------- programs */

static OBJECT **slot(PROGRAM *g, DWORD n)
{
    n--;                                /* 0 is no surface */
    return n < M6GL_SURFACES && g->pages[n / PAGE] ? &g->pages[n / PAGE][n % PAGE] : NULL;
}
static ONE *surface(PROGRAM *g, DWORD n)
{
    OBJECT **o = slot(g, n);
    return o && *o && (*o)->epoch == epoch ? (*o)->one : NULL;
}

static void drop(PROGRAM *g, DWORD n)
{
    OBJECT **o = slot(g, n);
    if (!o || !*o)
        return;
    {
        PDEV none = { .heap = NULL }, *p = (*o)->p ? (*o)->p : &none;
        DD_DIRECTDRAW_GLOBAL dd = { .dhpdev = (void *)p };
        DD_DESTROYSURFACEDATA d = { .lpDD = &dd, .lpDDSurface = &(*o)->one[0].lcl };
        if (DestroySurface(&d) == NOTHANDLED && p->heap)
            VidMemFree(p->heap->lpHeap, (*o)->one[0].gbl.fpHeapOffset);
    }
    EngFreeMem(*o);
    *o = NULL;
    live--;
    if (n < g->least)
        g->least = n;
}

/* DXG.SYS takes the heap of P away */
void gl_heap_gone(PDEV *p)
{
    gl_lost();
    for (PROGRAM *g = programs; g; g = g->link)
        for (DWORD n = 1; n <= M6GL_SURFACES; n++) {
            OBJECT **o = slot(g, n);
            if (!o)
                n += PAGE - 1;
            else if (*o && (*o)->p == p)
                (*o)->p = NULL;
        }
}

static void drop_program(PROGRAM *g)
{
    for (PROGRAM **p = &programs; *p; p = &(*p)->link)
        if (*p == g) {
            *p = g->link;
            break;
        }
    engine_wait();
    for (DWORD n = 0; n < M6GL_SURFACES / PAGE; n++)
        if (g->pages[n]) {
            for (DWORD i = 0; i < PAGE; i++)
                drop(g, n * PAGE + i + 1);
            EngFreeMem(g->pages[n]);
        }
    gl_program_gone(&g->local);
    EngFreeMem(g);
}

static BOOL APIENTRY gone(void *driverobj)
{
    for (PROGRAM *g = programs; g; g = g->link)
        if (g == ((DRIVEROBJECT *)driverobj)->object) {
            drop_program(g);
            break;
        }
    return TRUE;
}

static PROGRAM *program(PDEV *p, BOOL start)
{
    const DWORD pid = GetCurrentProcessId();
    PROGRAM *g = programs;

    while (g && g->pid != pid)
        g = g->link;
    if (!g && start && (g = EngAllocMem(FL_ZERO_MEMORY, sizeof *g, TAG))) {
        if (!EngCreateDriverObj(g, gone, p->hdev)) {
            EngFreeMem(g);
            return NULL;
        }
        g->pid = pid;
        g->least = 1;
        g->local.lpGbl = &g->dd;
        g->link = programs;
        programs = g;
    }
    if (g)
        g->dd.dhpdev = (void *)p;
    return g;
}

/* ----------------------------------------------------------- surfaces */

static DWORD free_number(PROGRAM *g)
{
    for (DWORD n = g->least; n <= M6GL_SURFACES; n++) {
        OBJECT ***page = &g->pages[(n - 1) / PAGE];
        if (!*page && !(*page = EngAllocMem(FL_ZERO_MEMORY, PAGE * sizeof **page, TAG)))
            return 0;
        if (!(*page)[(n - 1) % PAGE]) {
            g->least = n;
            return n;
        }
    }
    return 0;
}

/* The levels of a texture lie one behind the other. Only the driver's
 * CreateSurface and CreateSurfaceEx look at those below the first: they are
 * here for the time of these calls. */
static HRESULT create(PROGRAM *g, M6GLCALL *t)
{
    static ONE levels[M6GL_LEVELS];
    static DD_ATTACHLIST links[M6GL_LEVELS];
    static const DWORD caps[] = { DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE, DDSCAPS_ZBUFFER, DDSCAPS_TEXTURE, DDSCAPS_TEXTURE };
    const BOOL cube = t->kind == GLK_CUBE, picture = t->kind >= GLK_TEXTURE;
    const DWORD faces = cube ? FACES : 1, count = cube ? FACES : t->levels;
    DDSURFACEDESC s = { .dwSize = sizeof s, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT,
                        .dwWidth = t->width, .dwHeight = t->height };
    DD_CANCREATESURFACEDATA can = { .lpDD = &g->dd, .lpDDSurfaceDesc = &s, .bIsDifferentPixelFormat = TRUE };
    PDD_SURFACE_LOCAL list[M6GL_LEVELS];
    DD_CREATESURFACEDATA d = { .lpDD = &g->dd, .lpDDSurfaceDesc = &s, .lplpSList = list, .dwSCnt = count };
    DD_CREATESURFACEEXDATA ex = { .lpDDLcl = &g->local };
    VIDEOMEMORY *heap = HEAP(&g->dd);
    DWORD n;
    OBJECT *o;

    if (t->kind > GLK_CUBE || !t->width || !t->height || t->width > 2048 || t->height > 2048 || !t->levels ||
        t->levels > M6GL_LEVELS || (!picture && t->levels != 1) || (cube && (t->levels != 1 || t->width != t->height)))
        return DDERR_INVALIDPARAMS;
    s.ddsCaps.dwCaps = caps[t->kind];
    if (t->kind == GLK_TARGET)
        s.ddpfPixelFormat = *format_of(&(DD_SURFACE_LOCAL){ .lpGbl = &(DD_SURFACE_GLOBAL){ .fpVidMem = 0 } });  /* the desktop's */
    else
        s.ddpfPixelFormat = t->format;
    if (CanCreateSurface(&can) != HANDLED || can.ddRVal != DD_OK)
        return DDERR_INVALIDPIXELFORMAT;
    if (!heap || !(n = free_number(g)))
        return DDERR_OUTOFVIDEOMEMORY;
    if (!(o = EngAllocMem(FL_ZERO_MEMORY, sizeof *o + faces * sizeof(ONE), TAG)))
        return DDERR_OUTOFMEMORY;
    o->epoch = epoch;
    o->p = (PDEV *)g->dd.dhpdev;
    memset(levels, 0, sizeof levels);
    memset(links, 0, sizeof links);
    for (DWORD i = 0; i < count; i++) {
        ONE *q = i < faces ? &o->one[i] : &levels[i];
        list[i] = &q->lcl;
        q->lcl.lpGbl = &q->gbl;
        q->lcl.lpSurfMore = &q->more;
        q->lcl.ddsCaps.dwCaps = s.ddsCaps.dwCaps;
        q->gbl.ddpfSurface = s.ddpfPixelFormat;
        q->gbl.wWidth = cube || !(t->width >> i) ? cube ? t->width : 1 : t->width >> i;
        q->gbl.wHeight = cube || !(t->height >> i) ? cube ? t->height : 1 : t->height >> i;
        if (cube) {
            q->more.ddsCapsEx.dwCaps2 = DDSCAPS2_CUBEMAP | (DDSCAPS2_CUBEMAP_POSITIVEX << i);
            if (i) {
                o->faces[i - 1].lpAttached = &q->lcl;
                o->faces[i - 1].lpLink = o->one[0].lcl.lpAttachList;
                o->one[0].lcl.lpAttachList = &o->faces[i - 1];
            }
        } else if (i) {
            links[i].lpAttached = &q->lcl;
            list[i - 1]->lpAttachList = &links[i];
        }
    }
    o->one[0].more.dwSurfaceHandle = n;
    if (CreateSurface(&d) == NOTHANDLED) {      /* the target: it can lie anywhere */
        DD_SURFACE_GLOBAL *l = &o->one[0].gbl;
        ALIGNMENT a = { M6_PITCH, M6_PITCH, { 0, 0 } };
        LONG unused;
        l->lPitch = (LONG)((l->wWidth * s.ddpfPixelFormat.dwRGBBitCount / 8 + M6_PITCH - 1) & ~(M6_PITCH - 1ul));
        l->fpVidMem = l->fpHeapOffset = HeapVidMemAllocAligned(heap, (DWORD)l->lPitch * l->wHeight, 1, &a, &unused);
        d.ddRVal = l->fpVidMem ? DD_OK : DDERR_OUTOFVIDEOMEMORY;
    }
    if (d.ddRVal != DD_OK) {
        EngFreeMem(o);
        return d.ddRVal;
    }
    *slot(g, n) = o;
    g->least = n + 1;
    live++;
    ex.lpDDSLcl = &o->one[0].lcl;
    OpenGLCalls(M6GLHAL_VERSION)->CreateSurfaceEx(&ex);
    for (DWORD i = 0; i < count; i++) {
        t->offset[i] = list[i]->lpGbl->fpVidMem;
        t->pitch[i] = picture ? texture_row(list[i]) : (DWORD)list[i]->lpGbl->lPitch;
    }
    if (!cube)
        o->one[0].lcl.lpAttachList = NULL;
    t->surface = n;
    return DD_OK;
}

/* ------------------------------------------------------------ windows */

/* win32k keeps their visible parts up to date */
#define WINDOWS 256
static struct { DWORD window; WNDOBJ *pwo; } windows[WINDOWS];

static VOID APIENTRY window_changed(WNDOBJ *pwo, FLONG what)
{
    if (pwo && what & WOC_DELETE)
        for (int i = 0; i < WINDOWS; i++)
            if (windows[i].pwo == pwo)
                windows[i].pwo = NULL;
}

static WNDOBJ *window_of(DWORD window)
{
    for (int i = 0; i < WINDOWS; i++)
        if (windows[i].pwo && windows[i].window == window)
            return windows[i].pwo;
    return NULL;
}

static ULONG new_window(SURFOBJ *pso, DWORD window)
{
    WNDOBJ *pwo = window_of(window);
    int i = 0;

    if (pwo && pwo->psoOwner == pso)
        return 1;
    while (i < WINDOWS && windows[i].pwo && windows[i].pwo != pwo)
        i++;
    if (i == WINDOWS)
        return 0;
    pwo = EngCreateWnd(pso, (HWND)window, window_changed, WO_RGN_CLIENT, 0);
    if (!pwo || pwo == (WNDOBJ *)-1)
        return 0;
    windows[i].window = window;
    windows[i].pwo = pwo;
    return 1;
}

static HRESULT show(PDEV *p, PROGRAM *g, const M6GLCALL *t)
{
    ONE *s = surface(g, t->surface);
    WNDOBJ *pwo = window_of(t->window);
    DD_SURFACE_GLOBAL gbl = { .lPitch = (LONG)p->mode.ScreenStride };
    DD_SURFACE_LOCAL lcl = { .lpGbl = &gbl, .ddsCaps = { DDSCAPS_PRIMARYSURFACE } };
    struct { ULONG n; RECTL r[16]; } e;
    RECTL most;
    HRESULT r = DD_OK;
    BOOL more;

    if (!s)
        return DDERR_SURFACELOST;
    if (!pwo || pwo->psoOwner->iType != STYPE_BITMAP)
        return DDERR_INVALIDPARAMS;
    if (still_shown(0))
        return DDERR_WASSTILLDRAWING;
    gbl.wWidth = p->mode.VisScreenWidth;
    gbl.wHeight = p->mode.VisScreenHeight;
    most.left = pwo->rclClient.left;
    most.top = pwo->rclClient.top;
    most.right = min(pwo->rclClient.right, most.left + (LONG)min(t->width, s->gbl.wWidth));
    most.bottom = min(pwo->rclClient.bottom, most.top + (LONG)min(t->height, s->gbl.wHeight));
    WNDOBJ_cEnumStart(pwo, CT_RECTANGLES, CD_ANY, 0);
    do {
        more = WNDOBJ_bEnum(pwo, sizeof e, (ULONG *)&e);
        for (ULONG i = 0; i < e.n && i < 16; i++) {
            DD_BLTDATA d = { .lpDD = &g->dd, .lpDDDestSurface = &lcl, .lpDDSrcSurface = &s->lcl, .dwFlags = DDBLT_ROP | DDBLT_WAIT,
                             .bltFX = { .dwSize = sizeof(DDBLTFX), .dwROP = SRCCOPY } };
            d.rDest.left = max(max(e.r[i].left, most.left), 0);
            d.rDest.top = max(max(e.r[i].top, most.top), 0);
            d.rDest.right = min(min(e.r[i].right, most.right), (LONG)gbl.wWidth);
            d.rDest.bottom = min(min(e.r[i].bottom, most.bottom), (LONG)gbl.wHeight);
            if (d.rDest.left >= d.rDest.right || d.rDest.top >= d.rDest.bottom)
                continue;
            d.rSrc.left = d.rDest.left - most.left;
            d.rSrc.top = d.rDest.top - most.top;
            d.rSrc.right = d.rDest.right - most.left;
            d.rSrc.bottom = d.rDest.bottom - most.top;
            if (Blt(&d) != HANDLED)
                r = DDERR_GENERIC;
        }
    } while (more && e.n);
    gdi_registers_lost();
    return r;
}

/* --------------------------------------------------------- the escape */

static HRESULT draw(PROGRAM *g, const M6GLCALL *t)
{
    DD_SURFACE_GLOBAL gbl = { .fpVidMem = t->commands };
    DD_SURFACE_LOCAL lcl = { .lpGbl = &gbl, .ddsCaps = { DDSCAPS_SYSTEMMEMORY } };
    D3DHAL_DRAWPRIMITIVES2DATA d = { .dwhContext = t->context, .dwFlags = D3DHALDP2_USERMEMVERTICES, .dwVertexType = t->fvf,
        .lpDDCommands = &lcl, .dwCommandLength = t->bytes, .lpVertices = (void *)t->vertices, .dwVertexLength = t->count };

    if (!gl_context(t->context, &g->local))
        return DDERR_SURFACELOST;
    if (!MAY_BE_USERS(t->commands) || t->bytes > 0x100000 || !MAY_BE_USERS(t->vertices))
        return DDERR_INVALIDPARAMS;
    d.dwVertexSize = t->stride;                 /* its place is ddrval's */
    OpenGLCalls(M6GLHAL_VERSION)->DrawPrimitives2(&d);
    return d.ddrval;
}

static HRESULT context(PROGRAM *g, M6GLCALL *t)
{
    ONE *rt = surface(g, t->surface), *z = t->depth ? surface(g, t->depth) : NULL;
    D3DHAL_CONTEXTCREATEDATA d = { .lpDDLcl = &g->local, .lpDDSLcl = rt ? &rt->lcl : NULL, .lpDDSZLcl = z ? &z->lcl : NULL,
                                   .dwPID = g->pid, .dwhContext = 3 };
    if (!rt || (t->depth && !z))
        return DDERR_SURFACELOST;
    if (!(rt->lcl.ddsCaps.dwCaps & DDSCAPS_3DDEVICE) || (z && (!(z->lcl.ddsCaps.dwCaps & DDSCAPS_ZBUFFER) ||
        z->gbl.wWidth < rt->gbl.wWidth || z->gbl.wHeight < rt->gbl.wHeight)))
        return DDERR_INVALIDPARAMS;
    OpenGLCalls(M6GLHAL_VERSION)->ContextCreate(&d);
    t->context = d.dwhContext;
    return d.ddrval;
}

static ULONG call(PDEV *p, M6GLCALL *t)
{
    PROGRAM *g = program(p, t->op == GLK_START);

    t->epoch = epoch;
    t->result = DD_OK;
    if (!g || t->version != M6GL_CALLS || !p->fb) {
        t->result = DDERR_GENERIC;
        return 1;
    }
    switch (t->op) {
    case GLK_START:
        if (!g->memory) {
            DD_MAPMEMORYDATA d = { .lpDD = &g->dd, .bMap = TRUE, .hProcess = (HANDLE)-1 };
            dd_callbacks.MapMemory(&d);
            if (d.ddRVal != DD_OK)
                t->result = d.ddRVal;
            else
                g->memory = d.fpProcess;
        }
        t->memory = g->memory;
        t->width = p->mode.VisScreenWidth;
        t->height = p->mode.VisScreenHeight;
        t->bpp = p->mode.BitsPerPlane;
        t->count = live;
#ifdef ATIM6_TEST       /* ReactOS has no heap for us */
        test_heap(p);
#endif
        if (!p->heap || !fpu_begin())
            t->result = DDERR_CURRENTLYNOTAVAIL;
        else
            fpu_end();
        break;
    case GLK_CREATE:
        t->result = create(g, t);
        break;
    case GLK_FREE:
        drop(g, t->surface);
        break;
    case GLK_LOCK:
        engine_wait();
        if (t->surface)
            texels_change();
        break;
    case GLK_CONTEXT:
        t->result = context(g, t);
        break;
    case GLK_CONTEXT_FREE:
        if (gl_context(t->context, &g->local)) {
            D3DHAL_CONTEXTDESTROYDATA d = { .dwhContext = t->context };
            OpenGLCalls(M6GLHAL_VERSION)->ContextDestroy(&d);
        }
        break;
    case GLK_DRAW:
        t->result = draw(g, t);
        break;
    case GLK_VBLANK: {
        DD_WAITFORVERTICALBLANKDATA d = { .lpDD = &g->dd, .dwFlags = DDWAITVB_BLOCKBEGIN };
        WaitForVerticalBlank(&d);
        break;
    }
    case GLK_SHOW:
        t->result = show(p, g, t);
        break;
    default:
        t->result = DDERR_UNSUPPORTED;
    }
    return 1;
}

/* What OPENGL32.DLL asks for: under which name the registry has the DLL. */
typedef struct { ULONG version, driver_version; WCHAR name[256]; } GL_INFO;

ULONG APIENTRY DrvEscape(SURFOBJ *pso, ULONG number, ULONG in_bytes, PVOID in, ULONG to_bytes, PVOID to)
{
    PDEV *p = screen(pso);

    if (!p)
        return 0;
    switch (number) {
    case QUERYESCSUPPORT:
        if (in_bytes < 4)
            return 0;
        number = *(const ULONG *)in;
        return (number == OPENGL_GETINFO && p->mode.BitsPerPlane != 8) || number == M6GL_ESCAPE || number == WNDOBJ_SETUP;
    case OPENGL_GETINFO: {
        static const GL_INFO info = { 2, M6GL_CALLS, L"ATIM6XP" };
        if (to_bytes < sizeof info || p->mode.BitsPerPlane == 8)
            return 0;
        memcpy(to, &info, sizeof info);
        return 1;
    }
    case WNDOBJ_SETUP: {
        const M6GLWINDOW *w = in;
        return in_bytes >= sizeof *w && w->magic == M6GL_WINDOW ? new_window(pso, w->window) : 0;
    }
    case M6GL_ESCAPE:
        if (in_bytes < sizeof(M6GLCALL) || to_bytes < sizeof(M6GLCALL))
            return 0;
        if (in != to)
            memcpy(to, in, sizeof(M6GLCALL));
        return call(p, to);
    }
#ifdef ATIM6_TEST
    return test_escape(p, number, in_bytes, in, to_bytes, to);
#else
    return 0;
#endif
}
