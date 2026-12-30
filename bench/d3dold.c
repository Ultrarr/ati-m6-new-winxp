/* D3DOLD.EXE - does Direct3D of DirectX 3 and 5 draw through the display
 * driver? The same scenes, drawn with execute buffers (IDirect3DDevice,
 * DirectX 3) and with DrawPrimitive (IDirect3DDevice2, DirectX 5), by the
 * driver's device and by the runtime's software device, and compared as in
 * D3DTEST. Also says what the driver's device looks like to such programs.
 *
 *   D3DOLD [/V]
 *     /V also prints the first pixels that differ
 *
 * Results go to C:\D3DOLD.LOG and to port E9 (the emulators' debug port).
 * SPDX-License-Identifier: MIT */
#define COBJMACROS
#define INITGUID
#define DIRECTDRAW_VERSION 0x0500
#define DIRECT3D_VERSION 0x0500
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdarg.h>

#define W 256
#define H 128

static HANDLE log_file;
static IDirectDraw *dd1;
static IDirectDraw2 *dd;
static IDirect3D *d3d1;
static IDirect3D2 *d3d;
static int verbose;

static void say(const char *fmt, ...)
{
    char b[512];
    DWORD n;
    va_list ap;
    va_start(ap, fmt);
    wvsprintfA(b, fmt, ap);
    va_end(ap);
    lstrcatA(b, "\r\n");
    if (log_file != INVALID_HANDLE_VALUE)
        WriteFile(log_file, b, (DWORD)lstrlenA(b), &n, NULL);
    for (const char *p = b; *p; p++)
        if (*p != '\r' && GetVersion() & 0x80000000)      /* Windows XP keeps programs from ports */
            __asm__ volatile("outb %0, $0xe9" : : "a"(*p));
}

#define TRY(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { say("D3DOLD: %s = %lx", #x, hr_); return hr_; } } while (0)

/* ----------------------------------------------------------- surfaces */

enum { T565, T1555, TKEYED, TMIPS, NTEX };
/* one device of one interface, with its own surfaces */
struct dev {
    const char *name;
    int buffers;                /* it is an IDirect3DDevice */
    IDirect3DDevice *d1;
    IDirect3DDevice2 *d2;
    IDirect3DViewport *v1;
    IDirect3DViewport2 *v2;
    IDirectDrawSurface *rt, *zb, *tex[NTEX];
    D3DTEXTUREHANDLE h[NTEX];
};

static DDPIXELFORMAT format(DWORD bits, DWORD r, DWORD g, DWORD b, DWORD a)
{
    DDPIXELFORMAT f;
    ZeroMemory(&f, sizeof f);
    f.dwSize = sizeof f;
    f.dwFlags = DDPF_RGB | (a ? DDPF_ALPHAPIXELS : 0) | (bits == 8 ? DDPF_PALETTEINDEXED8 : 0);
    f.dwRGBBitCount = bits;
    f.dwRBitMask = r;
    f.dwGBitMask = g;
    f.dwBBitMask = b;
    f.dwRGBAlphaBitMask = a;
    return f;
}

static HRESULT surface(DWORD caps, DWORD w, DWORD h, const DDPIXELFORMAT *f, DWORD levels, IDirectDrawSurface **out)
{
    DDSURFACEDESC d;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.dwWidth = w;
    d.dwHeight = h;
    d.ddsCaps.dwCaps = caps;
    if (f) {
        d.dwFlags |= DDSD_PIXELFORMAT;
        d.ddpfPixelFormat = *f;
    } else {
        d.dwFlags |= DDSD_ZBUFFERBITDEPTH;
        d.dwZBufferBitDepth = 16;
    }
    if (levels > 1) {
        d.dwFlags |= DDSD_MIPMAPCOUNT;
        d.dwMipMapCount = levels;
        d.ddsCaps.dwCaps |= DDSCAPS_COMPLEX | DDSCAPS_MIPMAP;
    }
    return IDirectDraw2_CreateSurface(dd, &d, out, NULL);
}

static HRESULT paint(IDirectDrawSurface *s, int kind)
{
    IDirectDrawSurface *next;
    IDirectDrawSurface_AddRef(s);
    for (int level = 0; s; level++) {
        DDSURFACEDESC d;
        DDSCAPS mip = { DDSCAPS_TEXTURE | DDSCAPS_MIPMAP };
        ZeroMemory(&d, sizeof d);
        d.dwSize = sizeof d;
        TRY(IDirectDrawSurface_Lock(s, NULL, &d, DDLOCK_WAIT, NULL));
        for (DWORD y = 0; y < d.dwHeight; y++)
            for (DWORD x = 0; x < d.dwWidth; x++) {
                BYTE *p = (BYTE *)d.lpSurface + (LONG)y * d.lPitch;
                DWORD k = (x << level >> 3) * 5 + (y << level >> 3) * 3 + (DWORD)level * 7;
                if (kind == T1555)
                    ((WORD *)p)[x] = (WORD)((k % 3 ? 0x8000 : 0) | (k * 1493 & 0x7FFF));
                else
                    ((WORD *)p)[x] = (WORD)(kind == TKEYED && k % 3 == 0 ? 0x07E0 : k * 2719);
            }
        IDirectDrawSurface_Unlock(s, NULL);
        if (kind != TMIPS || FAILED(IDirectDrawSurface_GetAttachedSurface(s, &mip, &next)))
            next = NULL;
        IDirectDrawSurface_Release(s);
        s = next;
    }
    return S_OK;
}

/* as such programs do it: painted in system memory, then loaded */
static HRESULT make_texture(struct dev *v, int kind, DWORD memory)
{
    DDPIXELFORMAT f = kind == T1555 ? format(16, 0x7C00, 0x3E0, 0x1F, 0x8000) :
                      format(16, 0xF800, 0x7E0, 0x1F, 0);
    DWORD levels = kind == TMIPS ? 7 : 1;
    IDirectDrawSurface *from;
    IDirect3DTexture *a, *b;
    TRY(surface(DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 64, 64, &f, levels, &from));
    TRY(paint(from, kind));
    TRY(surface(DDSCAPS_TEXTURE | memory | (memory == DDSCAPS_SYSTEMMEMORY ? 0 : DDSCAPS_ALLOCONLOAD), 64, 64, &f, levels,
                &v->tex[kind]));
    TRY(IDirectDrawSurface_QueryInterface(from, &IID_IDirect3DTexture, (void **)&a));
    TRY(IDirectDrawSurface_QueryInterface(v->tex[kind], &IID_IDirect3DTexture, (void **)&b));
    TRY(IDirect3DTexture_Load(b, a));
    if (kind == TKEYED) {
        DDCOLORKEY k = { 0x07E0, 0x07E0 };
        TRY(IDirectDrawSurface_SetColorKey(v->tex[kind], DDCKEY_SRCBLT, &k));
    }
    if (v->buffers)
        TRY(IDirect3DTexture_GetHandle(b, v->d1, &v->h[kind]));
    else {
        IDirect3DTexture2 *t;
        TRY(IDirectDrawSurface_QueryInterface(v->tex[kind], &IID_IDirect3DTexture2, (void **)&t));
        TRY(IDirect3DTexture2_GetHandle(t, v->d2, &v->h[kind]));
        IDirect3DTexture2_Release(t);
    }
    IDirect3DTexture_Release(a);
    IDirect3DTexture_Release(b);
    IDirectDrawSurface_Release(from);
    return S_OK;
}

static HRESULT open_dev(struct dev *v, const GUID *id, DWORD memory)
{
    D3DVIEWPORT vp;
    DDPIXELFORMAT f = format(16, 0xF800, 0x7E0, 0x1F, 0);
    TRY(surface(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | memory, W, H, &f, 1, &v->rt));
    TRY(surface(DDSCAPS_ZBUFFER | memory, W, H, NULL, 1, &v->zb));
    TRY(IDirectDrawSurface_AddAttachedSurface(v->rt, v->zb));
    ZeroMemory(&vp, sizeof vp);
    vp.dwSize = sizeof vp;
    vp.dwWidth = W;
    vp.dwHeight = H;
    vp.dvScaleX = W / 2;
    vp.dvScaleY = H / 2;
    vp.dvMaxX = vp.dvMaxY = vp.dvMaxZ = 1;
    if (v->buffers) {
        TRY(IDirectDrawSurface_QueryInterface(v->rt, id, (void **)&v->d1));
        TRY(IDirect3D_CreateViewport(d3d1, &v->v1, NULL));
        TRY(IDirect3DDevice_AddViewport(v->d1, v->v1));
        TRY(IDirect3DViewport_SetViewport(v->v1, &vp));
    } else {
        TRY(IDirect3D2_CreateDevice(d3d, id, v->rt, &v->d2));
        TRY(IDirect3D2_CreateViewport(d3d, &v->v2, NULL));
        TRY(IDirect3DDevice2_AddViewport(v->d2, v->v2));
        TRY(IDirect3DViewport2_SetViewport(v->v2, &vp));
        TRY(IDirect3DDevice2_SetCurrentViewport(v->d2, v->v2));
    }
    for (int i = 0; i < NTEX; i++)
        if (FAILED(make_texture(v, i, memory)))
            say("D3DOLD: %s: no texture %d", v->name, i);
    return S_OK;
}

/* ------------------------------------------------------------- scenes */

struct state { DWORD s, v; };
#define TEX(k) { D3DRENDERSTATE_TEXTUREHANDLE, k }
#define ALPHA { D3DRENDERSTATE_ALPHABLENDENABLE, 1 }, { D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA }, \
              { D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA }
static const struct { const char *name; int tex, off; struct state s[6]; } scenes[] = {
    { "shaded", -1, 14, { { 0, 0 } } },
    { "modulate", T565, 18, { { D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE } } },
    { "decal", T565, 18, { { D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_DECAL } } },
    { "decal_alpha", T1555, 18, { { D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_DECALALPHA } } },
    { "modulate_alpha", T1555, 22, { { D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATEALPHA }, ALPHA } },
    { "blend", -1, 18, { ALPHA } },
    { "keyed", TKEYED, 18, { { D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE }, { D3DRENDERSTATE_COLORKEYENABLE, 1 } } },
    { "linear", T565, 22, { { D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE }, { D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_LINEAR },
                            { D3DRENDERSTATE_TEXTUREMIN, D3DFILTER_LINEAR } } },
    { "mips", TMIPS, 18, { { D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_DECAL }, { D3DRENDERSTATE_TEXTUREMIN, D3DFILTER_MIPNEAREST } } },
    { "clamp", T565, 18, { { D3DRENDERSTATE_TEXTUREADDRESS, D3DTADDRESS_CLAMP } } },
    { "fog", -1, 18, { { D3DRENDERSTATE_FOGENABLE, 1 }, { D3DRENDERSTATE_FOGCOLOR, 0x80A0C0 } } },
    { "specular", T565, 22, { { D3DRENDERSTATE_SPECULARENABLE, 1 } } },
    { "flat", -1, 14, { { D3DRENDERSTATE_SHADEMODE, D3DSHADE_FLAT } } },
};
static const struct state defaults[] = {
    { D3DRENDERSTATE_TEXTUREHANDLE, 0 }, { D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE }, { D3DRENDERSTATE_CULLMODE, D3DCULL_NONE },
    { D3DRENDERSTATE_ZENABLE, 1 }, { D3DRENDERSTATE_ZWRITEENABLE, 1 }, { D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL },
    { D3DRENDERSTATE_ALPHABLENDENABLE, 0 }, { D3DRENDERSTATE_COLORKEYENABLE, 0 }, { D3DRENDERSTATE_FOGENABLE, 0 },
    { D3DRENDERSTATE_SPECULARENABLE, 0 }, { D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRENDERSTATE_DITHERENABLE, 0 },
    { D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_NEAREST }, { D3DRENDERSTATE_TEXTUREMIN, D3DFILTER_NEAREST },
    { D3DRENDERSTATE_TEXTUREADDRESS, D3DTADDRESS_WRAP }, { D3DRENDERSTATE_TEXTUREPERSPECTIVE, 1 }, { D3DRENDERSTATE_FILLMODE, D3DFILL_SOLID },
};
#define NDEF (sizeof defaults / sizeof *defaults)

/* a rectangle over all, one of half the size nearer, one behind both */
static const struct { float x, y, w, h, z; DWORD c0, c1; } quads[] = {
    { 0, 0, W, H, .5f, 0xFFFF4020, 0x8020C0FF }, { 40, 30, 64, 64, .25f, 0xFFFFFFFF, 0xC0FFFF40 }, { 100, 50, 150, 70, .75f, 0xFF00FF00, 0xFF00FF00 },
    { 120, 8, 32, 32, .2f, 0xFFFFFFFF, 0xFFFFFFFF },
};
#define NV (4 * sizeof quads / sizeof *quads)

static void vertices(D3DTLVERTEX *v)
{
    for (unsigned i = 0; i < NV; i++, v++) {
        float s = (float)(i & 1), t = (float)(i >> 1 & 1);
        v->sx = quads[i / 4].x + s * quads[i / 4].w;
        v->sy = quads[i / 4].y + t * quads[i / 4].h;
        v->sz = quads[i / 4].z;
        v->rhw = 1;
        v->color = i & 1 ? quads[i / 4].c1 : quads[i / 4].c0;
        v->specular = i & 1 ? 0x30204010 : 0xFF000000;
        v->tu = s * 2;
        v->tv = t * 2;
    }
}

static DWORD value(const struct dev *v, const struct state *s, int tex)
{
    return s->s == D3DRENDERSTATE_TEXTUREHANDLE ? tex < 0 ? 0 : v->h[tex] : s->v;
}

static void *put_op(void *at, BYTE op, BYTE size, WORD count, const void *data)
{
    D3DINSTRUCTION *i = at;
    i->bOpcode = op;
    i->bSize = size;
    i->wCount = count;
    CopyMemory(i + 1, data, (DWORD)size * count);
    return (BYTE *)(i + 1) + (DWORD)size * count;
}

static HRESULT draw_buffer(struct dev *v, int n)
{
    IDirect3DExecuteBuffer *b;
    D3DEXECUTEBUFFERDESC d;
    D3DEXECUTEDATA e;
    D3DSTATE st[32];
    D3DTRIANGLE t[NV / 2];
    D3DPROCESSVERTICES pv;
    BYTE *p;
    WORD ns = 0;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = D3DDEB_BUFSIZE;
    d.dwBufferSize = 4096;
    TRY(IDirect3DDevice_CreateExecuteBuffer(v->d1, &d, &b, NULL));
    TRY(IDirect3DExecuteBuffer_Lock(b, &d));
    vertices(d.lpData);
    p = (BYTE *)d.lpData + NV * sizeof(D3DTLVERTEX);
    for (unsigned i = 0; i < NDEF; i++, ns++) {
        st[ns].drstRenderStateType = (D3DRENDERSTATETYPE)defaults[i].s;
        st[ns].dwArg[0] = value(v, &defaults[i], scenes[n].tex);
    }
    for (int i = 0; i < 6 && scenes[n].s[i].s; i++, ns++) {
        st[ns].drstRenderStateType = (D3DRENDERSTATETYPE)scenes[n].s[i].s;
        st[ns].dwArg[0] = scenes[n].s[i].v;
    }
    ZeroMemory(&pv, sizeof pv);
    pv.dwFlags = D3DPROCESSVERTICES_COPY;
    pv.dwCount = NV;
    p = put_op(p, D3DOP_PROCESSVERTICES, sizeof pv, 1, &pv);
    p = put_op(p, D3DOP_STATERENDER, sizeof *st, ns, st);
    if (((ULONG_PTR)p & 7) == 0)                    /* triangles begin at eight bytes */
        p = put_op(p, D3DOP_TRIANGLE, sizeof *t, 0, t);
    for (WORD i = 0; i < NV / 2; i++) {
        WORD q = (WORD)(i / 2 * 4);
        t[i].v1 = (WORD)(q + (i & 1 ? 1 : 0));
        t[i].v2 = (WORD)(q + (i & 1 ? 3 : 1));
        t[i].v3 = (WORD)(q + 2);
        t[i].wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
    }
    p = put_op(p, D3DOP_TRIANGLE, sizeof *t, NV / 2, t);
    p = put_op(p, D3DOP_EXIT, 0, 0, t);
    ZeroMemory(&e, sizeof e);
    e.dwSize = sizeof e;
    e.dwVertexCount = NV;
    e.dwInstructionOffset = NV * sizeof(D3DTLVERTEX);
    e.dwInstructionLength = (DWORD)(p - (BYTE *)d.lpData) - e.dwInstructionOffset;
    TRY(IDirect3DExecuteBuffer_Unlock(b));
    TRY(IDirect3DExecuteBuffer_SetExecuteData(b, &e));
    TRY(IDirect3DDevice_BeginScene(v->d1));
    TRY(IDirect3DDevice_Execute(v->d1, b, v->v1, D3DEXECUTE_UNCLIPPED));
    TRY(IDirect3DDevice_EndScene(v->d1));
    IDirect3DExecuteBuffer_Release(b);
    return S_OK;
}

static HRESULT draw_primitives(struct dev *v, int n)
{
    D3DTLVERTEX t[NV];
    vertices(t);
    TRY(IDirect3DDevice2_BeginScene(v->d2));
    for (unsigned i = 0; i < NDEF; i++)
        IDirect3DDevice2_SetRenderState(v->d2, (D3DRENDERSTATETYPE)defaults[i].s, value(v, &defaults[i], scenes[n].tex));
    BOOL primed = FALSE;
    for (int i = 0; i < 6 && scenes[n].s[i].s; i++) {
        /* Start the linear and mip scenes with point sampling on the same
         * texture. The next rectangle must pick up the legacy filters. */
        if (!primed && (scenes[n].s[i].s == D3DRENDERSTATE_TEXTUREMAG || scenes[n].s[i].s == D3DRENDERSTATE_TEXTUREMIN)) {
            TRY(IDirect3DDevice2_DrawPrimitive(v->d2, D3DPT_TRIANGLESTRIP, D3DVT_TLVERTEX, t, 4, D3DDP_DONOTCLIP));
            primed = TRUE;
        }
        IDirect3DDevice2_SetRenderState(v->d2, (D3DRENDERSTATETYPE)scenes[n].s[i].s, scenes[n].s[i].v);
    }
    for (unsigned i = 0; i < NV; i += 4)
        TRY(IDirect3DDevice2_DrawPrimitive(v->d2, D3DPT_TRIANGLESTRIP, D3DVT_TLVERTEX, t + i, 4, D3DDP_DONOTCLIP));
    return IDirect3DDevice2_EndScene(v->d2);
}

static WORD picture[2][H][W];

static HRESULT render(struct dev *v, int n, WORD (*out)[W])
{
    DDSURFACEDESC d;
    DDBLTFX fx;
    ZeroMemory(&fx, sizeof fx);
    fx.dwSize = sizeof fx;
    fx.dwFillColor = 0x4310;
    TRY(IDirectDrawSurface_Blt(v->rt, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx));
    fx.dwFillDepth = 0xFFFF;
    TRY(IDirectDrawSurface_Blt(v->zb, NULL, NULL, NULL, DDBLT_DEPTHFILL | DDBLT_WAIT, &fx));
    TRY(v->buffers ? draw_buffer(v, n) : draw_primitives(v, n));
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    TRY(IDirectDrawSurface_Lock(v->rt, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL));
    for (int y = 0; y < H; y++)
        CopyMemory(out[y], (BYTE *)d.lpSurface + y * d.lPitch, W * 2);
    return IDirectDrawSurface_Unlock(v->rt, NULL);
}

static int distance(WORD a, WORD b)
{
    int r = ((a >> 11) - (b >> 11)) * 8, g = ((a >> 5 & 63) - (b >> 5 & 63)) * 4, l = ((a & 31) - (b & 31)) * 8;
    r = r < 0 ? -r : r;
    g = g < 0 ? -g : g;
    l = l < 0 ? -l : l;
    return r > g ? r > l ? r : l : g > l ? g : l;
}

static DWORD sum(void)                  /* of the driver's picture, to compare drivers */
{
    DWORD c = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            c = c * 31 + picture[0][y][x];
    return c;
}

static int compare(int buffers)
{
    static struct dev all[2][2];
    struct dev *hw = &all[buffers][0], *sw = &all[buffers][1];
    int failed = 0;
    hw->name = buffers ? "dx3" : "dx5";
    sw->name = "software";
    hw->buffers = sw->buffers = buffers;
    if (FAILED(open_dev(hw, &IID_IDirect3DHALDevice, DDSCAPS_VIDEOMEMORY)) ||
        FAILED(open_dev(sw, &IID_IDirect3DRGBDevice, DDSCAPS_SYSTEMMEMORY))) {
        say("D3DOLD: FAIL %s: no device", hw->name);
        return 1;
    }
    for (int s = 0; s < (int)(sizeof scenes / sizeof *scenes); s++) {
        int bad = 0, most = 0, shown = 0;
        if (scenes[s].tex >= 0 && !hw->h[scenes[s].tex]) {
            say("D3DOLD: FAIL %s %s: no texture", hw->name, scenes[s].name);
            failed++;
            continue;
        }
        if (FAILED(render(hw, s, picture[0])) || FAILED(render(sw, s, picture[1]))) {
            failed++;
            continue;
        }
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                int d = distance(picture[0][y][x], picture[1][y][x]);
                most = d > most ? d : most;
                if (d <= scenes[s].off)
                    continue;
                if (verbose && shown++ < 4)
                    say("D3DOLD:   %d,%d: %04x, should be %04x", x, y, picture[0][y][x], picture[1][y][x]);
                bad++;
            }
        failed += bad > W * H / 50;
        say("D3DOLD: %s %s %s: %d pixels off, by up to %d, sum %08lx", bad > W * H / 50 ? "FAIL" : "ok", hw->name, scenes[s].name,
            bad, most, sum());
    }
    return failed;
}

static HRESULT CALLBACK a_device(GUID *id, char *text, char *name, D3DDEVICEDESC *hal, D3DDEVICEDESC *hel, void *to)
{
    if (IsEqualGUID(id, &IID_IDirect3DHALDevice)) {
        *(int *)to = 1;
        say("D3DOLD: %s: size %lu flags %lx caps %lx, depths %lx %lx, buffer %lu vertices %lu", name, hal->dwSize, hal->dwFlags,
            hal->dwDevCaps, hal->dwDeviceRenderBitDepth, hal->dwDeviceZBufferBitDepth, hal->dwMaxBufferSize, hal->dwMaxVertexCount);
        say("D3DOLD: %s: texture caps %lx filters %lx blends %lx addresses %lx, sizes %lu to %lu", name, hal->dpcTriCaps.dwTextureCaps,
            hal->dpcTriCaps.dwTextureFilterCaps, hal->dpcTriCaps.dwTextureBlendCaps, hal->dpcTriCaps.dwTextureAddressCaps,
            hal->dwSize > 200 ? hal->dwMinTextureWidth : 0, hal->dwSize > 200 ? hal->dwMaxTextureWidth : 0);
    }
    return D3DENUMRET_OK;
}

static HRESULT run(HWND w)
{
    int found = 0, failed;
    HRESULT (WINAPI *create)(GUID *, IDirectDraw **, IUnknown *);
    create = (void *)GetProcAddress(LoadLibraryA("DDRAW.DLL"), "DirectDrawCreate");
    TRY(create ? create(NULL, &dd1, NULL) : E_NOTIMPL);
    TRY(IDirectDraw_QueryInterface(dd1, &IID_IDirectDraw2, (void **)&dd));
    TRY(IDirectDraw2_SetCooperativeLevel(dd, w, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN));
    TRY(IDirectDraw2_SetDisplayMode(dd, 640, 480, 16, 0, 0));
    TRY(IDirectDraw_QueryInterface(dd1, &IID_IDirect3D, (void **)&d3d1));
    TRY(IDirectDraw_QueryInterface(dd1, &IID_IDirect3D2, (void **)&d3d));
    TRY(IDirect3D_EnumDevices(d3d1, a_device, &found));
    TRY(IDirect3D2_EnumDevices(d3d, a_device, &found));
    failed = !found;
    if (!found)
        say("D3DOLD: FAIL no hardware device");
    failed += compare(0);
    failed += compare(1);
    say("D3DOLD: %s, %d of %d scenes failed", failed ? "FAIL" : "PASS", failed, 2 * (int)(sizeof scenes / sizeof *scenes));
    return S_OK;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA c;
    HRESULT hr;
    HWND w;
    for (; *cmd; cmd++)
        if (cmd[0] == '/' && (cmd[1] | 32) == 'v')
            verbose = 1;
    log_file = CreateFileA("C:\\D3DOLD.LOG", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    ZeroMemory(&c, sizeof c);
    c.lpfnWndProc = DefWindowProcA;
    c.hInstance = inst;
    c.lpszClassName = "D3DOLD";
    RegisterClassA(&c);
    w = CreateWindowExA(WS_EX_TOPMOST, "D3DOLD", "D3DOLD", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, NULL, NULL, inst, NULL);
    hr = run(w);
    if (FAILED(hr))
        say("D3DOLD: FAIL, error %lx", hr);
    if (dd) {
        IDirectDraw2_RestoreDisplayMode(dd);
        IDirectDraw2_SetCooperativeLevel(dd, NULL, DDSCL_NORMAL);
    }
    return FAILED(hr);
}
