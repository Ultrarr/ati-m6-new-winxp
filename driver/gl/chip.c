/* ATIM6GL.DLL: the way to the chip. States and triangles become the commands
 * of DrawPrimitives2, which ATIM6DD.DLL takes from Direct3D as well; it is
 * called without Direct3D in between, thousands of triangles and all changes
 * of states between them at a time.
 *
 * Surfaces come from DirectDraw. So does the copy of a finished picture to
 * the window, with DirectDraw's clipper.
 * SPDX-License-Identifier: MIT */
#include <initguid.h>
#include "gl.h"
#include <ddraw.h>
#include <ddrawi.h>
#include <d3dhal.h>
#include "../m6glhal.h"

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

struct CHIP chip;

static const M6GLHAL *hal;
static IDirectDraw7 *dd;
static IDirectDrawSurface7 *primary;
static IDirectDrawClipper *clipper;
static WIN *windows;
static WIN *target;                     /* whose context the commands are for */
static BOOL lost;                       /* the surfaces are gone: a mode was set */
static int bpp;
static DWORD moment;                    /* counts flushes: when a texture was used */
static TEX *oldest, *newest;

#define CMD_SIZE 65536
static BYTE *commands, *cmd;
static D3DHAL_DP2COMMAND *open_list;    /* triangles that more can join */
static D3DHAL_DP2COMMAND *open_states;
static BYTE *states_end;

/* what the driver has been told, for `target` */
#define NO_VALUE 0xDEADBEEF
static DWORD held_rs[256], held_ts[UNITS][32];
static struct { DWORD x, y, w, h; } held_view;

/* ---------------------------------------------------------- commands */

static void close_list(void)
{
    if (chip.index) {
        DWORD n = (DWORD)(chip.index - (WORD *)((BYTE *)(open_list + 1) + 2)) / 3;
        open_list->wPrimitiveCount = (WORD)n;
        cmd = n ? (BYTE *)chip.index : (BYTE *)open_list;
        chip.index = NULL;
        states_end = NULL;
    }
}

static void *command(BYTE op, DWORD count, DWORD bytes)
{
    D3DHAL_DP2COMMAND *c;
    close_list();
    if (cmd + sizeof *c + bytes > chip.end)
        chip_flush();
    c = (D3DHAL_DP2COMMAND *)cmd;
    c->bCommand = op;
    c->bReserved = 0;
    c->wPrimitiveCount = (WORD)count;
    cmd += sizeof *c + bytes;
    states_end = NULL;
    return c + 1;
}

WORD *chip_triangles(int n)
{
    if (n > 4096)
        n = 4096;
    if (chip.index && ((BYTE *)(chip.index + 3 * n) > chip.end ||
                       chip.index - (WORD *)(open_list + 1) > 60000))
        close_list();
    if (!chip.index) {
        WORD *w;
        if (cmd + 6 * n + 1024 > chip.end)
            chip_flush();
        w = command(D3DDP2OP_INDEXEDTRIANGLELIST2, 0, 2);
        w[0] = 0;                       /* the first vertex */
        open_list = (D3DHAL_DP2COMMAND *)w - 1;
        chip.index = w + 1;
    }
    return chip.index;
}

WORD *chip_lines(int n)
{
    WORD *w;
    w = command(D3DDP2OP_INDEXEDLINELIST2, (DWORD)n, 2 + 4 * (DWORD)n);
    w[0] = 0;
    return w + 1;
}

static void rs(DWORD state, DWORD value)
{
    DWORD *p;
    if (held_rs[state] == value)
        return;
    held_rs[state] = value;
    if (states_end == cmd && !chip.index && open_states->bCommand == D3DDP2OP_RENDERSTATE && cmd + 8 <= chip.end) {
        open_states->wPrimitiveCount++;
        p = (DWORD *)cmd;
        cmd += 8;
    } else {
        p = command(D3DDP2OP_RENDERSTATE, 1, 8);
        open_states = (D3DHAL_DP2COMMAND *)p - 1;
    }
    p[0] = state;
    p[1] = value;
    states_end = cmd;
}

static void ts(int stage, DWORD state, DWORD value)
{
    D3DHAL_DP2TEXTURESTAGESTATE *p;
    if (held_ts[stage][state] == value)
        return;
    held_ts[stage][state] = value;
    if (states_end == cmd && !chip.index && open_states->bCommand == D3DDP2OP_TEXTURESTAGESTATE && cmd + 8 <= chip.end) {
        open_states->wPrimitiveCount++;
        p = (D3DHAL_DP2TEXTURESTAGESTATE *)cmd;
        cmd += 8;
    } else {
        p = command(D3DDP2OP_TEXTURESTAGESTATE, 1, 8);
        open_states = (D3DHAL_DP2COMMAND *)p - 1;
    }
    p->wStage = (WORD)stage;
    p->TSState = (WORD)state;
    p->dwValue = value;
    states_end = cmd;
}

static DWORD vertex_type;

/* what the third number is for: it divides the others, or is one of a direction */
static void set_transforms(void)
{
    for (int i = 0; i < chip.stages; i++)
        ts(i, D3DTSS_TEXTURETRANSFORMFLAGS, chip.cubes >> i & 1 ? D3DTTFF_COUNT3 : chip.dims == 3 ? D3DTTFF_COUNT3 | D3DTTFF_PROJECTED : 0);
}

/* to the driver with everything so far */
void chip_flush(void)
{
    static DDRAWI_DDRAWSURFACE_LCL lcl;
    static DDRAWI_DDRAWSURFACE_GBL gbl;
    D3DHAL_DRAWPRIMITIVES2DATA d;

    close_list();
    states_end = NULL;
    chip.nv = 0;
    moment++;
    if (cmd == commands)
        return;
    if (target && target->back && !lost) {
        gbl.fpVidMem = (FLATPTR)commands;
        lcl.lpGbl = &gbl;
        for (;;) {
            ZeroMemory(&d, sizeof d);
            d.dwhContext = target->context;
            d.dwFlags = D3DHALDP2_USERMEMVERTICES;
            d.dwVertexType = vertex_type;
            d.lpDDCommands = &lcl;
            d.dwCommandLength = (DWORD)(cmd - commands);
            d.lpVertices = chip.vb;
            d.dwVertexLength = VB_SIZE;
            d.dwVertexSize = (DWORD)chip.stride;
            ENTER();
            hal->DrawPrimitives2(&d);
            LEAVE();
            if (d.ddrval != DDERR_WASSTILLDRAWING)
                break;
        }
        if (d.ddrval == DDERR_SURFACELOST)
            lost = TRUE;
    }
    cmd = commands;
}

/* A flush: all vertices of one are alike. */
void chip_layout(int sets, int dims)
{
    if (sets == chip.sets && dims == chip.dims)
        return;
    if (chip.nv)
        chip_flush();
    chip.sets = sets;
    chip.dims = dims;
    chip.stride = 24 + 4 * sets * dims;
    vertex_type = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | (DWORD)sets << D3DFVF_TEXCOUNT_SHIFT;
    if (dims == 3)
        for (int i = 0; i < sets; i++)
            vertex_type |= D3DFVF_TEXCOORDSIZE3(i);
    set_transforms();
}

/* ---------------------------------------------------------- surfaces */

#define OWN_HANDLES 0x10000             /* far from DirectDraw's */
static BYTE handles[16384];             /* our own, where it gives none */
static int next_handle = 1;             /* those before it are taken */

/* The driver knows surfaces by numbers. DDRAW of Windows 98 tells it about
 * each new one; where nobody has, it is done here. */
static DWORD introduce(IDirectDrawSurface7 *s)
{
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

/* zbits: 0, or of a depth buffer 16 or 24 */
static IDirectDrawSurface7 *plain_surface(int w, int h, DWORD caps, int zbits)
{
    DDSURFACEDESC2 d;
    IDirectDrawSurface7 *s = NULL;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.dwWidth = (DWORD)w;
    d.dwHeight = (DWORD)h;
    d.ddsCaps.dwCaps = caps | DDSCAPS_VIDEOMEMORY;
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
    return SUCCEEDED(IDirectDraw7_CreateSurface(dd, &d, &s, NULL)) ? s : NULL;
}

/* the texture not used for the longest time, unless the commands that wait need it */
static BOOL evict(void)
{
    if (!oldest)
        return FALSE;
    chip_flush();
    chip_wait();
    chip_drop(oldest);
    return TRUE;
}

static void leave_queue(TEX *t)
{
    if (t->older) t->older->newer = t->newer; else if (oldest == t) oldest = t->newer;
    if (t->newer) t->newer->older = t->older; else if (newest == t) newest = t->older;
    t->older = t->newer = NULL;
}
static void join_queue(TEX *t)
{
    t->older = newest;
    t->newer = NULL;
    if (newest) newest->newer = t; else oldest = t;
    newest = t;
}

/* all of the texture has to go to the video memory */
static void all_rows(TEX *t)
{
    for (int side = 0; side < (t->sides ? 6 : 1); side++)
        for (int i = 0; i < LEVELS; i++) {
            LEVEL *l = level_of(t, side, i);
            l->dirty = l->data != NULL;
            l->y0 = 0;
            l->y1 = l->h;
        }
}

void chip_drop(TEX *t)
{
    if (!t->nsurface)
        return;
    chip_flush();                       /* what waits may need it */
    for (int i = t->nsurface; i--;) {
        forget_surface(t->surface[i]);
        IDirectDrawSurface7_Release(t->surface[i]);
        t->surface[i] = NULL;
    }
    leave_queue(t);
    for (int i = 0; i < UNITS; i++)
        if (held_ts[i][D3DTSS_TEXTUREMAP] == t->handle)
            held_ts[i][D3DTSS_TEXTUREMAP] = NO_VALUE;
    t->nsurface = 0;
    t->handle = 0;
    all_rows(t);
}

static void describe_format(DDPIXELFORMAT *p, int format)
{
    static const struct { DWORD flags, bits, a, r, g, b; } f[] = {
        { 0, 0, 0, 0, 0, 0 }, { DDPF_RGB, 16, 0, 0xF800, 0x7E0, 0x1F }, { DDPF_RGB, 16, 0x8000, 0x7C00, 0x3E0, 0x1F },
        { DDPF_RGB, 16, 0xF000, 0xF00, 0xF0, 0xF }, { DDPF_RGB, 32, 0xFF000000, 0xFF0000, 0xFF00, 0xFF },
        { DDPF_RGB, 32, 0xFF000000, 0xFF0000, 0xFF00, 0xFF },   /* the chip has no palettes */
        { DDPF_LUMINANCE, 8, 0, 0xFF, 0, 0 }, { DDPF_ALPHA, 8, 0, 0, 0, 0 }, { DDPF_LUMINANCE, 16, 0xFF00, 0xFF, 0, 0 } };
    ZeroMemory(p, sizeof *p);
    p->dwSize = sizeof *p;
    if (F_BLOCKS(format)) {
        p->dwFlags = DDPF_FOURCC;
        p->dwFourCC = format == F_DXT1 ? MAKEFOURCC('D', 'X', 'T', '1') : format == F_DXT3 ? MAKEFOURCC('D', 'X', 'T', '3') : MAKEFOURCC('D', 'X', 'T', '5');
        return;
    }
    p->dwFlags = f[format].flags | (f[format].a ? DDPF_ALPHAPIXELS : 0);
    p->dwRGBBitCount = f[format].bits;  /* DDPF_ALPHA has its depth in the same place */
    p->dwRBitMask = f[format].r;
    p->dwGBitMask = f[format].g;
    p->dwBBitMask = f[format].b;
    p->dwRGBAlphaBitMask = f[format].a;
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

/* which textures DirectDraw knows: that depends on the system */
static void what_can_be(void)
{
    static const struct { BYTE format, can; } k[] = {
        { F_L8, CAN_L8 }, { F_A8, CAN_A8 }, { F_A8L8, CAN_A8L8 }, { F_DXT1, CAN_DXT }, { F_565, CAN_CUBE } };
    chip.can = 0;
    for (int i = 0; i < COUNT(k); i++) {
        DDSURFACEDESC2 d;
        IDirectDrawSurface7 *s = NULL, *face = NULL;
        DDSCAPS2 c = { .dwCaps = DDSCAPS_TEXTURE, .dwCaps2 = DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_NEGATIVEZ };
        describe_texture(&d, k[i].format, 8, 8, 1, k[i].can == CAN_CUBE);
        if (FAILED(IDirectDraw7_CreateSurface(dd, &d, &s, NULL)))
            continue;
        if (k[i].can != CAN_CUBE)
            chip.can |= k[i].can;
        else if (SUCCEEDED(IDirectDrawSurface7_GetAttachedSurface(s, &c, &face)) && face) {
            chip.can |= k[i].can;
            IDirectDrawSurface7_Release(face);
        }
        IDirectDrawSurface7_Release(s);
    }
}

static BOOL create_texture(TEX *t, int levels)
{
    DDSURFACEDESC2 d;
    IDirectDrawSurface7 *s = NULL;
    const BOOL cube = t->target == 2;

    describe_texture(&d, t->format, t->level[0].w, t->level[0].h, levels, cube);
    for (;;) {
        HRESULT hr = IDirectDraw7_CreateSurface(dd, &d, &s, NULL);
        if (SUCCEEDED(hr))
            break;
        if (hr != DDERR_OUTOFVIDEOMEMORY || !evict()) {
            lacks(hr == DDERR_OUTOFVIDEOMEMORY ? "a texture: no video memory" : "a texture: DirectDraw refuses it");
            return FALSE;
        }
    }
    t->surface[0] = s;
    t->nsurface = 1;
    while (cube && t->nsurface < 6) {
        DDSCAPS2 c = { .dwCaps = DDSCAPS_TEXTURE, .dwCaps2 = DDSCAPS2_CUBEMAP | (DDSCAPS2_CUBEMAP_POSITIVEX << t->nsurface) };
        if (FAILED(IDirectDrawSurface7_GetAttachedSurface(s, &c, &t->surface[t->nsurface])))
            break;
        t->nsurface++;
    }
    while (t->nsurface < levels) {
        DDSCAPS2 c = { .dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP };
        if (FAILED(IDirectDrawSurface7_GetAttachedSurface(s, &c, &t->surface[t->nsurface])))
            break;
        s = t->surface[t->nsurface++];
    }
    t->handle = introduce(t->surface[0]);
    join_queue(t);
    all_rows(t);
    return TRUE;
}

static void to_argb(DWORD *to, const BYTE *rgba)
{
    for (int i = 0; i < 256; i++, rgba += 4)
        to[i] = (DWORD)rgba[3] << 24 | (DWORD)rgba[0] << 16 | (DWORD)rgba[1] << 8 | rgba[2];
}

/* the rows that changed */
void chip_upload(TEX *t)
{
    static DWORD argb_shared[256], argb_own[256], shared_id;
    chip_flush();                       /* what waits is to be drawn with the old ones */
    if (t->format == F_P8 && !gc->s.on[E_SHARED_PALETTE])
        to_argb(argb_own, t->pal[0]);
    else if (t->format == F_P8 && shared_id != gc->pal_id) {
        shared_id = gc->pal_id;
        to_argb(argb_shared, gc->pal[0]);
    }
    for (int i = 0; i < t->nsurface; i++) {
        LEVEL *l = t->target == 2 ? level_of(t, i, 0) : &t->level[i];
        DDSURFACEDESC2 d;
        DWORD row = (DWORD)(l->w * F_BYTES(t->format));
        if (!l->dirty || !l->data)
            continue;
        d.dwSize = sizeof d;
        if (FAILED(IDirectDrawSurface7_Lock(t->surface[i], NULL, &d, DDLOCK_WAIT | DDLOCK_WRITEONLY, NULL))) {
            lost = TRUE;
            return;
        }
        if (F_BLOCKS(t->format))        /* they lie close together, whatever the pitch says */
            CopyMemory(d.lpSurface, l->data, picture_bytes(t->format, l->w, l->h));
        else if (t->format == F_P8) {
            const DWORD *pal = gc->s.on[E_SHARED_PALETTE] ? argb_shared : argb_own;
            for (int y = l->y0; y < l->y1; y++) {
                const BYTE *from = l->data + (DWORD)y * row;
                DWORD *to = (DWORD *)((BYTE *)d.lpSurface + y * d.lPitch);
                for (int x = 0; x < l->w; x++)
                    to[x] = pal[from[x]];
            }
        } else for (int y = l->y0; y < l->y1; y++) {
            const DWORD *from = (const DWORD *)(l->data + (DWORD)y * row);
            DWORD *to = (DWORD *)((BYTE *)d.lpSurface + y * d.lPitch);
            if (row < 4)
                CopyMemory(to, from, row);
            else
                for (DWORD n = row / 4; n; n--)
                    *to++ = *from++;
        }
        IDirectDrawSurface7_Unlock(t->surface[i], NULL);
        l->dirty = 0;
    }
}

static DWORD surface_of(TEX *t)
{
    BOOL mips = t->min != GL_NEAREST && t->min != GL_LINEAR;
    int levels = 1;
    if (mips && t->target != 2)         /* the chip's cube maps have no levels */
        while (levels < LEVELS && t->level[levels].data && (t->level[levels - 1].w > 1 || t->level[levels - 1].h > 1))
            levels++;
    if (t->format == F_P8) {
        DWORD id = gc->s.on[E_SHARED_PALETTE] ? gc->pal_id : t->pal_id;
        if (t->pal_shown != id) {
            t->pal_shown = id;
            all_rows(t);
        }
    }
    if (t->nsurface && t->nsurface < levels)
        chip_drop(t);
    if (!t->nsurface && !create_texture(t, levels))
        return 0;
    for (int i = 0; i < t->nsurface; i++)
        if ((t->target == 2 ? level_of(t, i, 0) : &t->level[i])->dirty) {
            chip_upload(t);
            break;
        }
    if (t->used != moment) {
        t->used = moment;
        leave_queue(t);
        join_queue(t);
    }
    return t->handle;
}

/* ----------------------------------------------------------- windows */

int chip_bpp(void)
{
    HDC dc = GetDC(NULL);
    int n = GetDeviceCaps(dc, BITSPIXEL) * GetDeviceCaps(dc, PLANES);
    ReleaseDC(NULL, dc);
    return n;
}

BOOL chip_start(void)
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
    if (!commands) {
        commands = get(CMD_SIZE);
        chip.vb = (BYTE *)(((DWORD)get(VB_SIZE * VB_STRIDE + 32) + 31) & ~31u);
    }
    cmd = commands;
    chip.end = commands + CMD_SIZE - 64;        /* so that there is room for what has to follow */
    chip.nv = 0;
    chip.sets = -1;
    chip_layout(0, 2);
    moment = 1;
    bpp = chip_bpp();
    if (!commands)
        return FALSE;
    what_can_be();
    return TRUE;
}

static void nothing_held(void)
{
    for (int i = 0; i < 256; i++)
        held_rs[i] = NO_VALUE;
    for (int i = 0; i < 32; i++)
        for (int k = 0; k < UNITS; k++)
            held_ts[k][i] = NO_VALUE;
    held_view.w = 0;
    chip.offset = TRUE;
}

static void release_window(WIN *w)
{
    if (target == w) {
        chip_flush();
        target = NULL;
    }
    if (w->context) {
        D3DHAL_CONTEXTDESTROYDATA d = { .dwhContext = w->context };
        ENTER();
        hal->ContextDestroy(&d);
        LEAVE();
        w->context = 0;
    }
    if (w->back)
        IDirectDrawSurface7_Release(w->back);
    if (w->z)
        IDirectDrawSurface7_Release(w->z);
    w->back = w->z = NULL;
}

static BOOL surfaces_for(WIN *w)
{
    D3DHAL_CONTEXTCREATEDATA d;
    int tall = (w->w + 7) & ~7;

    chip_flush();
    for (;;) {
        w->back = plain_surface(tall, w->h, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE, 0);
        if (w->back && (!w->zbits || (w->z = plain_surface(tall, w->h, DDSCAPS_ZBUFFER, w->zbits))))
            break;
        if (w->back)
            IDirectDrawSurface7_Release(w->back);
        w->back = NULL;
        if (!evict())
            return FALSE;
    }
    ZeroMemory(&d, sizeof d);
    d.lpDDLcl = ((LPDDRAWI_DIRECTDRAW_INT)dd)->lpLcl;
    d.lpDDSLcl = ((LPDDRAWI_DDRAWSURFACE_INT)w->back)->lpLcl;
    d.lpDDSZLcl = w->z ? ((LPDDRAWI_DDRAWSURFACE_INT)w->z)->lpLcl : NULL;
    d.dwPID = GetCurrentProcessId();
    ENTER();
    hal->ContextCreate(&d);
    LEAVE();
    if (d.ddrval != DD_OK) {
        lacks("this window: the driver takes no context");
        release_window(w);
        return FALSE;
    }
    w->context = d.dwhContext;
    if (target == w)
        target = NULL;
    return TRUE;
}

/* after another program or a change of the mode took the video memory */
static void restore(void)
{
    lost = FALSE;
    cmd = commands;
    chip.index = NULL;
    states_end = NULL;
    chip.nv = 0;
    moment++;
    chip_wait();
    while (oldest)
        chip_drop(oldest);
    for (WIN *w = windows; w; w = w->link)
        release_window(w);
    target = NULL;
    if (primary && FAILED(IDirectDrawSurface7_Restore(primary)))
        IDirectDraw7_RestoreAllSurfaces(dd);
    bpp = chip_bpp();
}

/* as the window's pixel format has them */
static int zbits_of(HWND wnd)
{
    PIXELFORMATDESCRIPTOR p;
    HDC dc = GetDC(wnd);
    int n = GetPixelFormat(dc);
    if (!n || !DrvDescribePixelFormat(dc, n, sizeof p, &p))
        p.cDepthBits = 16;
    ReleaseDC(wnd, dc);
    return p.cDepthBits;
}

WIN *chip_window(HWND wnd)
{
    WIN *w;
    RECT r;

    for (w = windows; w && w->wnd != wnd; w = w->link)
        ;
    if (!w) {
        for (WIN **p = &windows; *p;) { /* windows that are no more */
            WIN *o = *p;
            if (!IsWindow(o->wnd) && !(gc && gc->win == o)) {
                *p = o->link;
                release_window(o);
                drop(o);
            } else
                p = &o->link;
        }
        if (!(w = get(sizeof *w)))
            return NULL;
        w->wnd = wnd;
        w->zbits = zbits_of(wnd);
        w->link = windows;
        windows = w;
    }
    if (lost || (primary && IDirectDrawSurface7_IsLost(primary) != DD_OK))
        restore();
    if (GetClientRect(wnd, &r) && r.right > 0 && r.bottom > 0 && (r.right != w->w || r.bottom != w->h || !w->back)) {
        if (r.right > 2048)
            r.right = 2048;
        if (r.bottom > 2048)
            r.bottom = 2048;
        release_window(w);
        w->w = r.right;
        w->h = r.bottom;
        w->bpp = bpp;
        surfaces_for(w);
        if (gc)
            gc->dirty |= D_ALL;
    }
    return w;
}

void chip_window_gone(WIN *w)
{
    for (WIN **p = &windows; *p; p = &(*p)->link)
        if (*p == w) {
            *p = w->link;
            break;
        }
    release_window(w);
    drop(w);
}

void chip_target(void)
{
    if (!gc->win)
        return;
    if (lost || !gc->win->back)
        chip_window(gc->win->wnd);
    if (target != gc->win) {
        chip_flush();
        target = gc->win;
        nothing_held();
        gc->dirty |= D_ALL;
    }
}

void chip_wait(void)
{
    ENTER();
    hal->Wait();
    LEAVE();
}

/* wglSwapIntervalEXT(n): a frame stays for n refreshes. One that comes
 * later than that is shown at once: waiting for the next blank would only
 * make a slow game slower still. */
static void wait_turn(WIN *w)
{
    static LONGLONG refresh;            /* the length of one in the mode that "mode" is for */
    static DWORD mode;
    DWORD m = MAKELONG(GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    LONGLONG now;
    if (mode != m) {
        LONGLONG from;
        mode = m;
        IDirectDraw7_WaitForVerticalBlank(dd, DDWAITVB_BLOCKBEGIN, NULL);
        QueryPerformanceCounter((LARGE_INTEGER *)&from);
        IDirectDraw7_WaitForVerticalBlank(dd, DDWAITVB_BLOCKBEGIN, NULL);
        QueryPerformanceCounter((LARGE_INTEGER *)&now);
        refresh = now - from;
        w->shown = now;
        return;
    }
    QueryPerformanceCounter((LARGE_INTEGER *)&now);
    if (now - w->shown < refresh * w->interval)
        do {
            IDirectDraw7_WaitForVerticalBlank(dd, DDWAITVB_BLOCKBEGIN, NULL);
            QueryPerformanceCounter((LARGE_INTEGER *)&now);
        } while (now - w->shown < refresh * w->interval - refresh / 2);
    w->shown = now;
}

BOOL chip_swap(WIN *w)
{
    RECT to, from = { 0, 0, w->w, w->h };
    POINT p = { 0, 0 };
    HRESULT hr = DD_OK;

    chip_flush();
    if (!w->back || lost) {
        chip_window(w->wnd);
        return TRUE;
    }
    ClientToScreen(w->wnd, &p);
    SetRect(&to, p.x, p.y, p.x + w->w, p.y + w->h);
    IDirectDrawClipper_SetHWnd(clipper, 0, w->wnd);
    if (w->interval > 0)
        wait_turn(w);
    if (IsWindowVisible(w->wnd) && !IsIconic(w->wnd))
        hr = IDirectDrawSurface7_Blt(primary, &to, w->back, &from, DDBLT_WAIT, NULL);
    if (hr == DDERR_SURFACELOST)
        lost = TRUE;
    chip_window(w->wnd);                /* it may have another size now */
    return TRUE;
}

/* ------------------------------------------------------------ states */

static DWORD compare(GLenum f) { return f - GL_NEVER + D3DCMP_NEVER; }

static DWORD factor(GLenum f, BOOL source)
{
    switch (f) {
    case GL_ZERO: return D3DBLEND_ZERO;
    case GL_ONE: return D3DBLEND_ONE;
    case GL_SRC_COLOR: return D3DBLEND_SRCCOLOR;
    case GL_ONE_MINUS_SRC_COLOR: return D3DBLEND_INVSRCCOLOR;
    case GL_SRC_ALPHA: return D3DBLEND_SRCALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return D3DBLEND_INVSRCALPHA;
    /* the buffer has no alpha: it reads as 1 */
    case GL_DST_ALPHA: return D3DBLEND_ONE;
    case GL_ONE_MINUS_DST_ALPHA: return D3DBLEND_ZERO;
    case GL_DST_COLOR: return D3DBLEND_DESTCOLOR;
    case GL_ONE_MINUS_DST_COLOR: return D3DBLEND_INVDESTCOLOR;
    case GL_SRC_ALPHA_SATURATE: return D3DBLEND_ZERO;   /* min(As, 1 - 1) */
    }
    return source ? D3DBLEND_ONE : D3DBLEND_ZERO;
}

/* The arithmetic of a texture unit, as the chip's registers have it: three
 * arguments, each the colour (even) or the alpha (odd) of something. */
enum { FROM_ZERO = 0, FROM_CURRENT = 2, FROM_DIFFUSE = 4, FROM_FACTOR = 8, FROM_TEXTURE = 10 };
#define FROM_ALPHA      1
#define FROM_INVERTED   0x100
#define FROM_ONE        (FROM_ZERO | FROM_INVERTED)
#define TB_ADD          (0u << 18)      /* A * B + C */
#define TB_SUBTRACT     (1u << 18)      /* A * B - C */
#define TB_ADDSIGNED    (2u << 18)      /* A * B + C - 1/2 */
#define TB_BLEND        (3u << 18)      /* A * (1 - C) + B * C */
#define TB_DOT3         (4u << 18)
#define TB_SCALE(n)     ((DWORD)(n) << 21)      /* 1: twice, 2: four times */
#define TB_CLAMP        (1u << 23)
#define TB_OWN_ALPHA    (1u << 12)      /* of alpha: it does not get the colour's TB_DOT3 */

static DWORD unit(DWORD how, DWORD a, DWORD b, DWORD c, BOOL alpha)
{
    DWORD r = how | TB_CLAMP | (a & FROM_INVERTED ? 1u << 15 : 0) | (b & FROM_INVERTED ? 1u << 16 : 0) |
              (c & FROM_INVERTED ? 1u << 17 : 0);
    if (alpha)                          /* there it goes without the odd ones */
        return r | (a & 31) >> 1 | (b & 31) >> 1 << 4 | (c & 31) >> 1 << 8;
    return r | (a & 31) | (b & 31) << 5 | (c & 31) << 10;
}

static void operation(int stage, DWORD color, DWORD alpha, DWORD constant)
{
    ts(stage, D3DTSS_COLOROP, OP_REGISTER);
    ts(stage, D3DTSS_COLORARG1, color);
    ts(stage, D3DTSS_COLORARG2, constant);
    ts(stage, D3DTSS_ALPHAOP, OP_REGISTER);
    ts(stage, D3DTSS_ALPHAARG1, alpha);
    ts(stage, D3DTSS_TEXCOORDINDEX, (DWORD)stage);
}
static void stages_end(int stage)
{
    if (stage < UNITS)
        ts(stage, D3DTSS_COLOROP, D3DTOP_DISABLE);
}

/* one of GL_COMBINE's arguments */
static DWORD argument(const UNIT *u, TEX *const *t, int stage, int which, int k)
{
    const GLenum source = u->combine[which].source[k], part = u->combine[which].part[k];
    const DWORD how = (part & 1 ? FROM_INVERTED : 0) | (part & 2 && !which ? FROM_ALPHA : 0);
    int from = stage;
    switch (source) {
    case GL_ZERO: return FROM_ZERO | (how & FROM_INVERTED);
    case GL_ONE: return FROM_ONE ^ (how & FROM_INVERTED);
    case GL_CONSTANT_EXT: return FROM_FACTOR | how;
    case GL_PRIMARY_COLOR_EXT: return FROM_DIFFUSE | how;
    case GL_PREVIOUS_EXT: return (stage ? FROM_CURRENT : FROM_DIFFUSE) | how;
    case GL_TEXTURE: break;
    default:                            /* another unit's texture; what is not there reads as white */
        for (from = 0; from < chip.stages && chip.unit[from] != (int)(source - GL_TEXTURE0_ARB); from++)
            ;
        if (from == chip.stages)
            return FROM_ONE ^ (how & FROM_INVERTED);
    }
    if (t[from]->base == GL_ALPHA && !which && !(part & 2))     /* it has no colours */
        return FROM_ZERO | (how & FROM_INVERTED);
    return (FROM_TEXTURE + 2 * (DWORD)from) | how;
}

static DWORD combined(const UNIT *u, TEX *const *t, int stage, int which)
{
    const DWORD a = argument(u, t, stage, which, 0), b = argument(u, t, stage, which, 1), c = argument(u, t, stage, which, 2);
    const DWORD scale = TB_SCALE(u->combine[which].scale);
    switch (u->combine[which].op) {
    case GL_REPLACE: return unit(TB_ADD | scale, a, FROM_ONE, FROM_ZERO, which);
    case GL_ADD: return unit(TB_ADD | scale, a, FROM_ONE, b, which);
    case GL_ADD_SIGNED_EXT: return unit(TB_ADDSIGNED | scale, a, FROM_ONE, b, which);
    case GL_SUBTRACT: return unit(TB_SUBTRACT | scale, a, FROM_ONE, b, which);
    case GL_INTERPOLATE_EXT: return unit(TB_BLEND | scale, b, a, c, which);
    case GL_MODULATE_ADD_ATI: return unit(TB_ADD | scale, a, c, b, which);
    case GL_MODULATE_SIGNED_ADD_ATI: return unit(TB_ADDSIGNED | scale, a, c, b, which);
    case GL_MODULATE_SUBTRACT_ATI: return unit(TB_SUBTRACT | scale, a, c, b, which);
    case GL_DOT3_RGB_ARB: case GL_DOT3_RGBA_ARB:
        if (u->combine[which].scale)
            lacks("a scale for GL_DOT3");
        /* fall through */
    case GL_DOT3_RGB_EXT: case GL_DOT3_RGBA_EXT:
        return unit(TB_DOT3 | TB_SCALE(2), a, b, FROM_ZERO, which);     /* the chip's own is a quarter of OpenGL's */
    }
    return unit(TB_ADD | scale, a, b, FROM_ZERO, which);
}

/* what a unit does with its texture; its colour and its alpha */
static void environment(const UNIT *u, TEX *const *t, int stage)
{
    const GLenum base = t[stage]->base;
    const DWORD f = stage ? FROM_CURRENT : FROM_DIFFUSE, x = FROM_TEXTURE + 2 * (DWORD)stage, c = FROM_FACTOR;
    const DWORD pass = unit(TB_ADD, FROM_ZERO, FROM_ZERO, f, FALSE), pass_alpha = unit(TB_ADD, FROM_ZERO, FROM_ZERO, f, TRUE);
    const BOOL has_alpha = base == GL_RGBA || base == GL_ALPHA || base == GL_LUMINANCE_ALPHA || base == GL_INTENSITY;
    DWORD color = base == GL_ALPHA ? pass : unit(TB_ADD, f, x, FROM_ZERO, FALSE);
    DWORD alpha = has_alpha ? unit(TB_ADD, f, x, FROM_ZERO, TRUE) : pass_alpha;

    switch (u->mode) {
    case GL_REPLACE:
        color = base == GL_ALPHA ? pass : unit(TB_ADD, FROM_ZERO, FROM_ZERO, x, FALSE);
        alpha = has_alpha ? unit(TB_ADD, FROM_ZERO, FROM_ZERO, x, TRUE) : pass_alpha;
        break;
    case GL_DECAL:
        color = has_alpha ? unit(TB_BLEND, f, x, x | FROM_ALPHA, FALSE) : unit(TB_ADD, FROM_ZERO, FROM_ZERO, x, FALSE);
        alpha = pass_alpha;
        break;
    case GL_BLEND:
        if (base != GL_ALPHA)
            color = unit(TB_BLEND, f, c, x, FALSE);
        if (base == GL_INTENSITY)
            alpha = unit(TB_BLEND, f, c, x, TRUE);
        break;
    case GL_ADD:
        if (base != GL_ALPHA)
            color = unit(TB_ADD, f, FROM_ONE, x, FALSE);
        if (base == GL_INTENSITY)
            alpha = unit(TB_ADD, f, FROM_ONE, x, TRUE);
        break;
    case GL_COMBINE_EXT: {
        const GLenum op = u->combine[0].op;
        color = combined(u, t, stage, 0);
        alpha = combined(u, t, stage, 1);
        if (op != GL_DOT3_RGBA_ARB && op != GL_DOT3_RGBA_EXT)
            alpha |= TB_OWN_ALPHA;
        break;
    }
    }
    operation(stage, color, alpha, pack_argb(u->color[0], u->color[1], u->color[2], u->color[3]));
}

static DWORD wrap(GLenum w)
{
    return w == GL_REPEAT ? D3DTADDRESS_WRAP : w == GL_MIRRORED_REPEAT ? D3DTADDRESS_MIRROR :
           w == GL_CLAMP_TO_BORDER ? D3DTADDRESS_BORDER : D3DTADDRESS_CLAMP;
}

/* the texture itself */
static void show(int stage, const TEX *t, float bias)
{
    static const BYTE min[4] = { D3DTFN_POINT, D3DTFN_LINEAR, D3DTFN_POINT, D3DTFN_LINEAR };
    const DWORD filter = min[t->min & 3];       /* the last bit of all six names */
    union { float f; DWORD d; } b = { bias };
    ts(stage, D3DTSS_TEXTUREMAP, t->handle);
    ts(stage, D3DTSS_ADDRESSU, wrap(t->wrap_s));
    ts(stage, D3DTSS_ADDRESSV, t->target ? wrap(t->wrap_t) : D3DTADDRESS_CLAMP);
    if (t->wrap_s == GL_CLAMP_TO_BORDER || t->wrap_t == GL_CLAMP_TO_BORDER)
        ts(stage, D3DTSS_BORDERCOLOR, pack_argb(t->border[0], t->border[1], t->border[2], t->border[3]));
    ts(stage, D3DTSS_MAGFILTER, t->mag == GL_NEAREST ? D3DTFG_POINT : D3DTFG_LINEAR);
    if (t->aniso > 1 && filter == D3DTFN_LINEAR) {
        ts(stage, D3DTSS_MINFILTER, D3DTFN_ANISOTROPIC);
        ts(stage, D3DTSS_MAXANISOTROPY, (DWORD)t->aniso);
    } else
        ts(stage, D3DTSS_MINFILTER, filter);
    ts(stage, D3DTSS_MIPFILTER, t->min < GL_NEAREST_MIPMAP_NEAREST ? D3DTFP_NONE : t->min < GL_NEAREST_MIPMAP_LINEAR ? D3DTFP_POINT : D3DTFP_LINEAR);
    ts(stage, D3DTSS_MIPMAPLODBIAS, b.d);
}

static GLenum shown_base[UNITS];        /* what the stages were set for, */
static BOOL shown;                      /* if chip_rebind() can go by it */

/* the texture that a unit draws with, or NULL */
static TEX *texture_of(int unit)
{
    const BYTE *on = gc->s.on + E_TEXTURE_1D + unit * E_UNIT;
    TEX *t = NULL;
    for (int i = TEX_KINDS; !t && i--;)
        if (on[i])
            t = gc->s.tex.unit[unit].bound[i];
    return t && look_at(t) ? t : NULL;
}

/* all of them in the video memory at once, as far as it goes */
static BOOL all_there(TEX *const *t, int n)
{
    for (int i = 0; i < n; i++)
        if (!t[i]->nsurface)            /* a later one pushed it out */
            return FALSE;
    return TRUE;
}

BOOL chip_rebind(void)
{
    TEX *t[UNITS];
    if (!shown || !chip.stages || target != gc->win || !gc->win || !gc->win->back || lost)
        return FALSE;
    for (int i = 0; i < chip.stages; i++) {
        TEX *x = texture_of(chip.unit[i]);
        if (!x || x->base != shown_base[i] || (x->target == 2) != (chip.cubes >> i & 1) || !surface_of(x))
            return FALSE;
        t[i] = x;
    }
    if (!all_there(t, chip.stages))
        return FALSE;
    for (int i = 0; i < chip.stages; i++)
        show(i, t[i], gc->s.tex.unit[chip.unit[i]].bias);
    return TRUE;
}

static void environments(void)
{
    TEX *t[UNITS];
    int n = 0;

    shown = TRUE;
    for (int i = 0; i < UNITS; i++) {
        const BYTE *on = gc->s.on + E_TEXTURE_1D + i * E_UNIT;
        TEX *x = texture_of(i);
        if (!x && (on[0] | on[1] | on[2]))
            shown = FALSE;              /* glBindTexture may bring a complete one */
        if (!x || !surface_of(x))
            continue;
        t[n] = x;
        chip.unit[n++] = i;
    }
    while (!all_there(t, n)) {          /* too much for the video memory: the first ones go without */
        shown = FALSE;
        for (int i = 0; i < n; i++)
            if (!t[i]->nsurface) {
                for (n--; i < n; i++) {
                    t[i] = t[i + 1];
                    chip.unit[i] = chip.unit[i + 1];
                }
            }
    }
    chip.stages = n;
    chip.cubes = 0;
    for (int i = n; i < UNITS; i++)
        chip.unit[i] = -1;
    if (!n)
        operation(0, unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_DIFFUSE, FALSE), unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_DIFFUSE, TRUE), 0);
    for (int i = 0; i < n; i++) {
        const UNIT *u = &gc->s.tex.unit[chip.unit[i]];
        chip.cubes |= (t[i]->target == 2) << i;
        shown_base[i] = t[i]->base;
        environment(u, t, i);
        show(i, t[i], u->bias);
    }
    if (!n)
        ts(0, D3DTSS_TEXTUREMAP, 0);
    stages_end(n ? n : 1);
    set_transforms();
}

static DWORD stencil_op(GLenum op)
{
    switch (op) {
    case GL_ZERO: return D3DSTENCILOP_ZERO;
    case GL_REPLACE: return D3DSTENCILOP_REPLACE;
    case GL_INCR: return D3DSTENCILOP_INCRSAT;
    case GL_DECR: return D3DSTENCILOP_DECRSAT;
    case GL_INVERT: return D3DSTENCILOP_INVERT;
    case GL_INCR_WRAP: return D3DSTENCILOP_INCR;
    case GL_DECR_WRAP: return D3DSTENCILOP_DECR;
    }
    return D3DSTENCILOP_KEEP;
}

/* The chip moves depths itself. A unit is one step of the depth buffer. */
void chip_offset(float factor, float units)
{
    union { float f; DWORD d; } f = { factor }, u = { units * (gc->win && gc->win->zbits == 24 ? 1.0f / 16777215 : 1.0f / 65535) };
    rs(SLOPE_SCALE_BIAS, f.d);
    rs(DEPTH_BIAS, u.d);
    chip.offset = factor != 0 || units != 0;
}

void chip_flat(BOOL flat)
{
    chip.flat = flat;
    rs(D3DRENDERSTATE_SHADEMODE, flat ? D3DSHADE_FLAT : D3DSHADE_GOURAUD);
}

static void view_command(int x0, int y0, int x1, int y1)
{
    D3DHAL_DP2VIEWPORTINFO *v;
    if (held_view.w && held_view.x == (DWORD)x0 && held_view.y == (DWORD)y0 && held_view.w == (DWORD)(x1 - x0) &&
        held_view.h == (DWORD)(y1 - y0))
        return;
    v = command(D3DDP2OP_VIEWPORTINFO, 1, sizeof *v);
    v->dwX = held_view.x = (DWORD)x0;
    v->dwY = held_view.y = (DWORD)y0;
    v->dwWidth = held_view.w = (DWORD)(x1 - x0);
    v->dwHeight = held_view.h = (DWORD)(y1 - y0);
}

/* The chip clips to the window and the scissor: vertices are in pixels
 * already, so that the driver's viewport is free for this. */
static BOOL clip_to(void)
{
    const STATE *s = &gc->s;
    int x0 = 0, y0 = 0, x1 = gc->win->w, y1 = gc->win->h;
    if (s->on[E_SCISSOR_TEST]) {
        int l = s->scissor.x, r = l + s->scissor.w, b = y1 - s->scissor.y, t = b - s->scissor.h;
        x0 = l > 0 ? l : 0;
        x1 = r < x1 ? r : x1;
        y0 = t > 0 ? t : 0;
        y1 = b < y1 ? b : y1;
    }
    if (x0 >= x1 || y0 >= y1)
        return FALSE;
    view_command(x0, y0, x1, y1);
    return TRUE;
}

void chip_states(void)
{
    const STATE *s = &gc->s;
    const BYTE *on = s->on;
    BOOL blend, clips, stencil;
    DWORD sf = D3DBLEND_ONE, df = D3DBLEND_ZERO;
    DWORD masks = (DWORD)(s->buf.mask[0] | s->buf.mask[1] << 1 | s->buf.mask[2] << 2);

    chip_target();
    if (!gc->win || !gc->win->back) {
        chip.draws = FALSE;
        return;
    }
    clips = clip_to();
    environments();

    blend = on[E_BLEND];
    if (blend) {
        sf = factor(s->buf.src, TRUE);
        df = factor(s->buf.dst, FALSE);
    }
    if (on[E_COLOR_LOGIC_OP] && s->buf.logic != GL_COPY) {
        if (s->buf.logic == GL_NOOP)
            masks = 0;
        else
            lacks("logical operations");
    }
    if (!masks)
        blend = FALSE;
    rs(COLOR_WRITES, masks == 7 ? 15 : masks);
    stencil = on[E_STENCIL_TEST] && gc->win->zbits == 24;
    chip.draws = clips && (masks || stencil || (on[E_DEPTH_TEST] && s->depth.mask));

    rs(D3DRENDERSTATE_ALPHABLENDENABLE, (DWORD)blend);
    if (blend) {
        rs(D3DRENDERSTATE_SRCBLEND, sf);
        rs(D3DRENDERSTATE_DESTBLEND, df);
    }
    rs(D3DRENDERSTATE_ALPHATESTENABLE, on[E_ALPHA_TEST]);
    if (on[E_ALPHA_TEST]) {
        rs(D3DRENDERSTATE_ALPHAFUNC, compare(s->buf.alpha_func));
        rs(D3DRENDERSTATE_ALPHAREF, unit_byte(s->buf.alpha_ref));
    }
    rs(D3DRENDERSTATE_ZENABLE, on[E_DEPTH_TEST]);
    if (on[E_DEPTH_TEST]) {
        rs(D3DRENDERSTATE_ZFUNC, compare(s->depth.func));
        rs(D3DRENDERSTATE_ZWRITEENABLE, s->depth.mask);
    }
    rs(D3DRENDERSTATE_STENCILENABLE, (DWORD)stencil);
    if (stencil) {
        rs(D3DRENDERSTATE_STENCILFUNC, compare(s->stencil.func));
        rs(D3DRENDERSTATE_STENCILREF, (DWORD)(s->stencil.ref < 0 ? 0 : s->stencil.ref > 255 ? 255 : s->stencil.ref));
        rs(D3DRENDERSTATE_STENCILMASK, s->stencil.vmask & 255);
        rs(D3DRENDERSTATE_STENCILWRITEMASK, s->stencil.wmask & 255);
        rs(D3DRENDERSTATE_STENCILFAIL, stencil_op(s->stencil.fail));
        rs(D3DRENDERSTATE_STENCILZFAIL, stencil_op(s->stencil.zfail));
        rs(D3DRENDERSTATE_STENCILPASS, stencil_op(s->stencil.zpass));
    }
    {
        DWORD cull = D3DCULL_NONE;
        if (on[E_CULL_FACE] && s->polygon.cull != GL_FRONT_AND_BACK)
            /* Direct3D names what goes away, as seen with y down */
            cull = (s->polygon.cull == GL_BACK) == (s->polygon.face == GL_CCW) ? D3DCULL_CW : D3DCULL_CCW;
        rs(D3DRENDERSTATE_CULLMODE, cull);
        chip.cull = cull == D3DCULL_CW ? 1 : cull == D3DCULL_CCW ? 2 : 0;
    }
    rs(D3DRENDERSTATE_DITHERENABLE, on[E_DITHER]);
    rs(D3DRENDERSTATE_FOGENABLE, on[E_FOG]);
    if (on[E_FOG])
        rs(D3DRENDERSTATE_FOGCOLOR, pack_argb(s->fog.color[0], s->fog.color[1], s->fog.color[2], 1));
    chip.specular = (on[E_LIGHTING] && s->light.control == GL_SEPARATE_SPECULAR_COLOR);
    rs(D3DRENDERSTATE_SPECULARENABLE, (DWORD)chip.specular);
    rs(D3DRENDERSTATE_TEXTUREPERSPECTIVE, 1);
    rs(D3DRENDERSTATE_FILLMODE, D3DFILL_SOLID);
    rs(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE);
    rs(D3DRENDERSTATE_COLORKEYENABLE, 0);
    rs(D3DRENDERSTATE_SHADEMODE, chip.flat ? D3DSHADE_FLAT : D3DSHADE_GOURAUD);
    if (on[E_LINE_STIPPLE] || on[E_POLYGON_STIPPLE])
        lacks("stippled lines and polygons");
}

/* A picture as a texture: nothing of the program's textures, lights and
 * fog, the rest of its states stays. */
void chip_quad_states(TEX *t, BOOL blend_alpha)
{
    static const TEX *last;
    static BOOL last_alpha;
    if ((gc->dirty & (D_STATE | D_QUADS)) == D_QUADS && t == last && blend_alpha == last_alpha && t->nsurface && !t->level[0].dirty &&
        target == gc->win && !lost)
        return;                         /* letter after letter */
    chip_states();                      /* target, scissor, depth, blending */
    gc->dirty |= D_STATE;
    if (!chip.draws)
        return;
    gc->dirty = (gc->dirty & ~(DWORD)D_STATE) | D_QUADS;
    last = t;
    last_alpha = blend_alpha;
    if (!surface_of(t)) {
        chip.draws = FALSE;
        gc->dirty |= D_STATE;
        return;
    }
    chip.unit[0] = 0;
    for (int i = 1; i < UNITS; i++)
        chip.unit[i] = -1;
    chip.stages = 1;
    chip.cubes = 0;
    if (!chip.sets || !chip.nv)
        chip_layout(1, chip.nv ? chip.dims : 2);
    set_transforms();
    chip_flat(FALSE);
    if (chip.offset)
        chip_offset(0, 0);
    if (blend_alpha)
        operation(0, unit(TB_ADD, FROM_TEXTURE, FROM_DIFFUSE, FROM_ZERO, FALSE), unit(TB_ADD, FROM_TEXTURE, FROM_DIFFUSE, FROM_ZERO, TRUE), 0);
    else
        operation(0, unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_TEXTURE, FALSE), unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_TEXTURE, TRUE), 0);
    show(0, t, 0);
    rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    rs(D3DRENDERSTATE_FOGENABLE, 0);
    rs(D3DRENDERSTATE_SPECULARENABLE, 0);
    if (blend_alpha && !gc->s.on[E_ALPHA_TEST]) {       /* only where the bitmap has ones */
        rs(D3DRENDERSTATE_ALPHATESTENABLE, 1);
        rs(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
        rs(D3DRENDERSTATE_ALPHAREF, 0);
    }
}

/* What the driver's clear cannot do, some of the colours or bits of the
 * stencil alone, is a rectangle. */
static void clear_by_drawing(DWORD flags)
{
    const STATE *s = &gc->s;
    const float x = (float)held_view.x, y = (float)held_view.y;
    chip_states();                      /* no more of them than the next lines leave */
    gc->dirty |= D_STATE | D_QUADS;
    chip.unit[0] = -1;
    chip.stages = 0;
    chip_flat(FALSE);
    if (chip.offset)
        chip_offset(0, 0);
    operation(0, unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_DIFFUSE, FALSE), unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_DIFFUSE, TRUE), 0);
    ts(0, D3DTSS_TEXTUREMAP, 0);
    stages_end(1);
    rs(COLOR_WRITES, flags & D3DCLEAR_TARGET ? held_rs[COLOR_WRITES] : 0);
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, 0);
    rs(D3DRENDERSTATE_ALPHATESTENABLE, 0);
    rs(D3DRENDERSTATE_FOGENABLE, 0);
    rs(D3DRENDERSTATE_SPECULARENABLE, 0);
    rs(D3DRENDERSTATE_DITHERENABLE, 0);
    rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    rs(D3DRENDERSTATE_ZENABLE, (flags & D3DCLEAR_ZBUFFER) != 0);
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
    rs(D3DRENDERSTATE_ZWRITEENABLE, (flags & D3DCLEAR_ZBUFFER) != 0);
    rs(D3DRENDERSTATE_STENCILENABLE, (flags & D3DCLEAR_STENCIL) != 0);
    if (flags & D3DCLEAR_STENCIL) {
        rs(D3DRENDERSTATE_STENCILFUNC, D3DCMP_ALWAYS);
        rs(D3DRENDERSTATE_STENCILREF, (DWORD)s->stencil.clear & 255);
        rs(D3DRENDERSTATE_STENCILMASK, 255);
        rs(D3DRENDERSTATE_STENCILWRITEMASK, s->stencil.wmask & 255);
        rs(D3DRENDERSTATE_STENCILFAIL, D3DSTENCILOP_REPLACE);
        rs(D3DRENDERSTATE_STENCILZFAIL, D3DSTENCILOP_REPLACE);
        rs(D3DRENDERSTATE_STENCILPASS, D3DSTENCILOP_REPLACE);
    }
    chip.draws = TRUE;
    window_quad(x, y, x + (float)held_view.w, y + (float)held_view.h, s->depth.clear,
                pack_argb(s->buf.clear[0], s->buf.clear[1], s->buf.clear[2], s->buf.clear[3]), 0, 0, 0, 0);
}

void chip_clear(GLbitfield mask)
{
    const STATE *s = &gc->s;
    D3DHAL_DP2CLEAR *c;
    DWORD flags = 0;
    BOOL draw = FALSE;

    chip_target();
    if (!gc->win || !gc->win->back || !clip_to())
        return;
    if (mask & GL_COLOR_BUFFER_BIT && s->buf.draw != GL_NONE) {
        const int n = s->buf.mask[0] + s->buf.mask[1] + s->buf.mask[2];
        flags |= n ? D3DCLEAR_TARGET : 0;
        draw = n % 3 != 0;
    }
    if (mask & GL_DEPTH_BUFFER_BIT && s->depth.mask && gc->win->zbits)
        flags |= D3DCLEAR_ZBUFFER;
    if (mask & GL_STENCIL_BUFFER_BIT && s->stencil.wmask & 255 && gc->win->zbits == 24) {
        flags |= D3DCLEAR_STENCIL;
        draw |= (s->stencil.wmask & 255) != 255;
    }
    if (!flags)
        return;
    if (draw) {
        clear_by_drawing(flags);
        return;
    }
    c = command(D3DDP2OP_CLEAR, 1, 16 + sizeof(RECT));
    c->dwFlags = flags;
    c->dwFillColor = pack_argb(s->buf.clear[0], s->buf.clear[1], s->buf.clear[2], s->buf.clear[3]);
    c->dvFillDepth = s->depth.clear;
    c->dwFillStencil = (DWORD)s->stencil.clear & 255;
    SetRect(&c->Rects[0], (int)held_view.x, (int)held_view.y, (int)(held_view.x + held_view.w), (int)(held_view.y + held_view.h));
}

/* the CPU's look at the picture or the depths */
BYTE *chip_lock(BOOL depth, int *pitch)
{
    DDSURFACEDESC2 d;
    IDirectDrawSurface7 *s;
    chip_target();
    chip_flush();
    if (!gc->win || !(s = depth ? gc->win->z : gc->win->back))
        return NULL;
    d.dwSize = sizeof d;
    if (FAILED(IDirectDrawSurface7_Lock(s, NULL, &d, DDLOCK_WAIT, NULL)))
        return NULL;
    *pitch = d.lPitch;
    return d.lpSurface;
}
void chip_unlock(BOOL depth)
{
    IDirectDrawSurface7_Unlock(depth ? gc->win->z : gc->win->back, NULL);
}

void chip_end(void)
{
    while (windows)
        chip_window_gone(windows);
    while (oldest)
        chip_drop(oldest);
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
