/* D3BENCH.EXE - speed of a display driver's Direct3D HAL through the
 * interfaces of DirectX 6 (IDirect3D3), 7 (IDirect3D7) and 8 (IDirect3D8).
 * The same scenes, 640x480x16 full screen, vertices already in screen
 * coordinates: the time goes to the runtime, the driver and the card, not
 * to transformation. Each scene draws frames for about two seconds and
 * waits for the card before the clock is read. The CRC is that of the
 * scene's picture, to see that a faster driver still draws the same.
 *
 *   D3BENCH [/6] [/7] [/8] [/M ms] [/F frames] [/S scene] [/E]
 *
 * Default: all three interfaces, 2000 ms for each scene. /F ends a scene
 * after that many frames too. /E is for an emulator, which draws pixels in
 * software: no scenes that measure the card's fill rate. /S 1 to 10 picks one
 * scene, in the order of the log.
 *
 * Results go to C:\D3BENCH.LOG and to port E9 (the emulators' debug port).
 */
#define COBJMACROS
#define INITGUID
#define DIRECTDRAW_VERSION 0x0700
#define DIRECT3D_VERSION 0x0700
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdarg.h>

#define W 640
#define H 480
#define NTEX 8
#define TEXSIZE 64

struct vtx { float x, y, z, rhw; DWORD c, s; float u, v; };
#define FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1)
/* a mesh as 3DMark99's bump mapping draws it: 17 x 17 vertices with indices */
struct vtx2 { struct vtx v; float u2, v2; };
#define FVF2 (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2)
#define SIDE 16
#define NVERTS ((SIDE + 1) * (SIDE + 1))
#define NINDICES (SIDE * SIDE * 6)

/* what a scene needs from an interface */
struct api {
    const char *name;
    HRESULT (*open)(HWND w);
    void (*close)(void);
    HRESULT (*clear)(void);
    HRESULT (*begin)(void);
    HRESULT (*end)(void);
    HRESULT (*draw)(const struct vtx *v, DWORD triangles);    /* a list */
    HRESULT (*mesh)(const struct vtx2 *v, WORD *indices);     /* NVERTS, NINDICES */
    HRESULT (*texture)(int n);                                /* -1: none */
    HRESULT (*mode)(int z, int blend);
    HRESULT (*fill)(int n, DWORD seed);                       /* new contents */
    HRESULT (*read)(DWORD *crc);                              /* waits for the card; crc may be NULL */
    HRESULT (*show)(void);
};

/* ------------------------------------------------------------------- log */

static HANDLE log_file;

static void say(const char *fmt, ...)
{
    char b[512];
    DWORD n;
    va_list ap;
    va_start(ap, fmt);
    wvsprintfA(b, fmt, ap);
    va_end(ap);
    lstrcatA(b, "\r\n");
    if (log_file != INVALID_HANDLE_VALUE) {
        WriteFile(log_file, b, lstrlenA(b), &n, NULL);
        FlushFileBuffers(log_file);
    }
    for (const char *p = b; *p; p++)
        if (*p != '\r' && GetVersion() & 0x80000000)      /* Windows XP keeps programs from ports */
            __asm__ volatile("outb %0, $0xe9" : : "a"(*p));
}

static DWORD crc_table[256];

static DWORD crc16bpp(const BYTE *p, LONG pitch)
{
    DWORD c = ~0u;
    if (!crc_table[1])
        for (DWORD i = 0; i < 256; i++) {
            DWORD k = i;
            for (int j = 0; j < 8; j++)
                k = k & 1 ? k >> 1 ^ 0xEDB88320 : k >> 1;
            crc_table[i] = k;
        }
    for (int y = 0; y < H; y++, p += pitch)
        for (int x = 0; x < W * 2; x++)
            c = crc_table[(c ^ p[x]) & 255] ^ c >> 8;
    return ~c;
}

static void paint(WORD *p, LONG pitch, DWORD seed)
{
    for (int y = 0; y < TEXSIZE; y++, p = (WORD *)((BYTE *)p + pitch))
        for (int x = 0; x < TEXSIZE; x++)
            p[x] = (WORD)((x ^ y) * 0x0841 + seed * 0x1863);
}

/* -------------------------------------------------------- DirectX 6 and 7 */

static HMODULE ddraw;
static IDirectDraw7 *dd7;
static IDirectDraw4 *dd4;
static IDirect3D7 *d3d7;
static IDirect3D3 *d3d3;
static IDirect3DDevice7 *dev7;
static IDirect3DDevice3 *dev3;
static IDirect3DViewport3 *view3;
static IDirectDrawSurface7 *front, *back, *zbuf, *tex7[NTEX];
static IDirect3DTexture2 *tex6[NTEX];

#define TRY(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { say("D3BENCH: %s = %lx", #x, hr_); return hr_; } } while (0)
#define FREE(I, p) do { if (p) { I##_Release(p); p = NULL; } } while (0)

static HRESULT surface(DWORD caps, DWORD caps2, DWORD w, DWORD h, DWORD bits, DWORD zmask, DWORD backs, IDirectDrawSurface7 **out)
{
    DDSURFACEDESC2 d;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = caps;
    d.ddsCaps.dwCaps2 = caps2;
    if (w) {
        d.dwFlags |= DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.dwWidth = w;
        d.dwHeight = h;
        d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        if (zmask) {
            d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
            d.ddpfPixelFormat.dwZBufferBitDepth = bits;
            d.ddpfPixelFormat.dwZBitMask = zmask;
        } else {
            d.ddpfPixelFormat.dwFlags = DDPF_RGB;
            d.ddpfPixelFormat.dwRGBBitCount = bits;
            d.ddpfPixelFormat.dwRBitMask = 0xF800;
            d.ddpfPixelFormat.dwGBitMask = 0x07E0;
            d.ddpfPixelFormat.dwBBitMask = 0x001F;
        }
    }
    if (backs) {
        d.dwFlags |= DDSD_BACKBUFFERCOUNT;
        d.dwBackBufferCount = backs;
    }
    if (dd4) {
        IDirectDrawSurface4 *s;
        HRESULT hr = IDirectDraw4_CreateSurface(dd4, &d, &s, NULL);
        if (SUCCEEDED(hr)) {
            hr = IDirectDrawSurface4_QueryInterface(s, &IID_IDirectDrawSurface7, (void **)out);
            IDirectDrawSurface4_Release(s);
        }
        return hr;
    }
    return IDirectDraw7_CreateSurface(dd7, &d, out, NULL);
}

static HRESULT fill7(int n, DWORD seed)
{
    DDSURFACEDESC2 d;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    HRESULT hr = IDirectDrawSurface7_Lock(tex7[n], NULL, &d, DDLOCK_WAIT | DDLOCK_WRITEONLY, NULL);
    if (FAILED(hr))
        return hr;
    paint(d.lpSurface, d.lPitch, seed);
    return IDirectDrawSurface7_Unlock(tex7[n], NULL);
}

/* On Windows 98 an object of DirectDrawCreateEx knows no Direct3D but that of
 * DirectX 7, and one of DirectDrawCreate all the others. */
static HRESULT create6(void)
{
    HRESULT (WINAPI *create)(GUID *, IDirectDraw **, IUnknown *) = (void *)GetProcAddress(ddraw, "DirectDrawCreate");
    IDirectDraw *dd;
    if (!create)
        return E_NOTIMPL;
    TRY(create(NULL, &dd, NULL));
    HRESULT hr = IDirectDraw_QueryInterface(dd, &IID_IDirectDraw4, (void **)&dd4);
    if (SUCCEEDED(hr))
        hr = IDirectDraw_QueryInterface(dd, &IID_IDirectDraw7, (void **)&dd7);
    IDirectDraw_Release(dd);
    return hr;
}

static HRESULT open67(HWND w, BOOL old)
{
    HRESULT (WINAPI *create)(GUID *, void **, REFIID, IUnknown *);
    DDSCAPS2 caps;
    ddraw = LoadLibraryA("DDRAW.DLL");
    create = (void *)GetProcAddress(ddraw, "DirectDrawCreateEx");
    if (!old && !create)
        return E_NOTIMPL;
    TRY(old ? create6() : create(NULL, (void **)&dd7, &IID_IDirectDraw7, NULL));
    TRY(IDirectDraw7_SetCooperativeLevel(dd7, w, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_FPUSETUP));
    TRY(IDirectDraw7_SetDisplayMode(dd7, W, H, 16, 0, 0));
    TRY(surface(DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE, 0, 0, 0, 0, 0, 1, &front));
    ZeroMemory(&caps, sizeof caps);
    caps.dwCaps = DDSCAPS_BACKBUFFER;
    TRY(IDirectDrawSurface7_GetAttachedSurface(front, &caps, &back));
    TRY(surface(DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY, 0, W, H, 16, 0xFFFF, 0, &zbuf));
    TRY(IDirectDrawSurface7_AddAttachedSurface(back, zbuf));
    for (int i = 0; i < NTEX; i++) {
        TRY(surface(DDSCAPS_TEXTURE, DDSCAPS2_TEXTUREMANAGE, TEXSIZE, TEXSIZE, 16, 0, 0, &tex7[i]));
        TRY(fill7(i, i));
    }
    return S_OK;
}

static HRESULT open7(HWND w)
{
    TRY(open67(w, FALSE));
    TRY(IDirectDraw7_QueryInterface(dd7, &IID_IDirect3D7, (void **)&d3d7));
    TRY(IDirect3D7_CreateDevice(d3d7, &IID_IDirect3DHALDevice, back, &dev7));
    D3DVIEWPORT7 vp = { 0, 0, W, H, 0, 1 };
    TRY(IDirect3DDevice7_SetViewport(dev7, &vp));
    return S_OK;
}

static HRESULT open6(HWND w)
{
    IDirectDrawSurface4 *b4;
    TRY(open67(w, TRUE));
    TRY(IDirectDraw4_QueryInterface(dd4, &IID_IDirect3D3, (void **)&d3d3));
    TRY(IDirectDrawSurface7_QueryInterface(back, &IID_IDirectDrawSurface4, (void **)&b4));
    HRESULT hr = IDirect3D3_CreateDevice(d3d3, &IID_IDirect3DHALDevice, b4, &dev3, NULL);
    IDirectDrawSurface4_Release(b4);
    TRY(hr);
    TRY(IDirect3D3_CreateViewport(d3d3, &view3, NULL));
    TRY(IDirect3DDevice3_AddViewport(dev3, view3));
    D3DVIEWPORT2 vp = { sizeof vp, 0, 0, W, H, -1, 1, 2, 2, 0, 1 };
    TRY(IDirect3DViewport3_SetViewport2(view3, &vp));
    TRY(IDirect3DDevice3_SetCurrentViewport(dev3, view3));
    for (int i = 0; i < NTEX; i++)
        TRY(IDirectDrawSurface7_QueryInterface(tex7[i], &IID_IDirect3DTexture2, (void **)&tex6[i]));
    return S_OK;
}

static void close67(void)
{
    if (dev7)
        IDirect3DDevice7_SetTexture(dev7, 0, NULL);
    if (dev3)
        IDirect3DDevice3_SetTexture(dev3, 0, NULL);
    for (int i = 0; i < NTEX; i++) {
        FREE(IDirect3DTexture2, tex6[i]);
        FREE(IDirectDrawSurface7, tex7[i]);
    }
    if (dev3 && view3)
        IDirect3DDevice3_DeleteViewport(dev3, view3);
    FREE(IDirect3DViewport3, view3);
    FREE(IDirect3DDevice3, dev3);
    FREE(IDirect3DDevice7, dev7);
    FREE(IDirect3D3, d3d3);
    FREE(IDirect3D7, d3d7);
    FREE(IDirectDrawSurface7, zbuf);
    FREE(IDirectDrawSurface7, back);
    FREE(IDirectDrawSurface7, front);
    FREE(IDirectDraw4, dd4);
    if (dd7) {
        IDirectDraw7_RestoreDisplayMode(dd7);
        IDirectDraw7_SetCooperativeLevel(dd7, NULL, DDSCL_NORMAL);
    }
    FREE(IDirectDraw7, dd7);
}

static HRESULT read7(DWORD *crc)
{
    DDSURFACEDESC2 d;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    HRESULT hr = IDirectDrawSurface7_Lock(back, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
    if (FAILED(hr))
        return hr;
    if (crc)
        *crc = crc16bpp(d.lpSurface, d.lPitch);
    return IDirectDrawSurface7_Unlock(back, NULL);
}

static HRESULT show7(void) { return IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT); }

static HRESULT clear7(void) { return IDirect3DDevice7_Clear(dev7, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x204060, 1, 0); }
static HRESULT begin7(void) { return IDirect3DDevice7_BeginScene(dev7); }
static HRESULT end7(void) { return IDirect3DDevice7_EndScene(dev7); }
static HRESULT draw7(const struct vtx *v, DWORD n) { return IDirect3DDevice7_DrawPrimitive(dev7, D3DPT_TRIANGLELIST, FVF, (void *)v, n * 3, 0); }
static HRESULT mesh7(const struct vtx2 *v, WORD *x) { return IDirect3DDevice7_DrawIndexedPrimitive(dev7, D3DPT_TRIANGLELIST, FVF2, (void *)v, NVERTS, x, NINDICES, 0); }
static HRESULT texture7(int n) { return IDirect3DDevice7_SetTexture(dev7, 0, n < 0 ? NULL : tex7[n]); }

static HRESULT clear6(void)
{
    D3DRECT r = { { 0 }, { 0 }, { W }, { H } };
    return IDirect3DViewport3_Clear2(view3, 1, &r, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x204060, 1, 0);
}
static HRESULT begin6(void) { return IDirect3DDevice3_BeginScene(dev3); }
static HRESULT end6(void) { return IDirect3DDevice3_EndScene(dev3); }
static HRESULT draw6(const struct vtx *v, DWORD n) { return IDirect3DDevice3_DrawPrimitive(dev3, D3DPT_TRIANGLELIST, FVF, (void *)v, n * 3, 0); }
static HRESULT mesh6(const struct vtx2 *v, WORD *x) { return IDirect3DDevice3_DrawIndexedPrimitive(dev3, D3DPT_TRIANGLELIST, FVF2, (void *)v, NVERTS, x, NINDICES, 0); }
static HRESULT texture6(int n) { return IDirect3DDevice3_SetTexture(dev3, 0, n < 0 ? NULL : tex6[n]); }

/* the states are the same numbers in all three */
#define MODE(RS, TSS) \
    RS(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE); RS(D3DRENDERSTATE_LIGHTING, FALSE); \
    RS(D3DRENDERSTATE_ZENABLE, z); RS(D3DRENDERSTATE_ZWRITEENABLE, z); RS(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL); \
    RS(D3DRENDERSTATE_ALPHABLENDENABLE, blend); RS(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA); \
    RS(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA); \
    TSS(D3DTSS_COLOROP, D3DTOP_MODULATE); TSS(D3DTSS_COLORARG1, D3DTA_TEXTURE); TSS(D3DTSS_COLORARG2, D3DTA_DIFFUSE); \
    TSS(D3DTSS_ALPHAOP, D3DTOP_SELECTARG2); TSS(D3DTSS_ALPHAARG2, D3DTA_DIFFUSE); \
    TSS(D3DTSS_MAGFILTER, 2 /* linear */); TSS(D3DTSS_MINFILTER, 2)

#define RS7(s, v) IDirect3DDevice7_SetRenderState(dev7, s, v)
#define TS7(s, v) IDirect3DDevice7_SetTextureStageState(dev7, 0, s, v)
static HRESULT mode7(int z, int blend) { MODE(RS7, TS7); return S_OK; }
#define RS6(s, v) do { if (s != D3DRENDERSTATE_LIGHTING) IDirect3DDevice3_SetRenderState(dev3, s, v); } while (0)
#define TS6(s, v) IDirect3DDevice3_SetTextureStageState(dev3, 0, s, v)
static HRESULT mode6(int z, int blend) { MODE(RS6, TS6); return S_OK; }

const struct api dx6 = { "dx6", open6, close67, clear6, begin6, end6, draw6, mesh6, texture6, mode6, fill7, read7, show7 };
const struct api dx7 = { "dx7", open7, close67, clear7, begin7, end7, draw7, mesh7, texture7, mode7, fill7, read7, show7 };

/* ------------------------------------------------------------- DirectX 8: */
/* d3d8.h and d3d.h do not go into one file; see d3bench8.c */

HRESULT open8(HWND w);
void close8(void);
HRESULT clear8(void), begin8(void), end8(void), show8(void);
HRESULT draw8(const struct vtx *v, DWORD n), mesh8(const struct vtx2 *v, WORD *indices), texture8(int n), mode8(int z, int blend);
HRESULT lock8(int tex, void **p, LONG *pitch), unlock8(int tex);      /* tex -1: the back buffer */

static HRESULT fill8(int n, DWORD seed)
{
    void *p;
    LONG pitch;
    HRESULT hr = lock8(n, &p, &pitch);
    if (FAILED(hr))
        return hr;
    paint(p, pitch, seed);
    return unlock8(n);
}

static HRESULT read8(DWORD *crc)
{
    void *p;
    LONG pitch;
    HRESULT hr = lock8(-1, &p, &pitch);
    if (FAILED(hr))
        return hr;
    if (crc)
        *crc = crc16bpp(p, pitch);
    return unlock8(-1);
}

static HRESULT open8f(HWND w)
{
    HRESULT hr = open8(w);
    for (int i = 0; i < NTEX && SUCCEEDED(hr); i++)
        hr = fill8(i, i);
    return hr;
}

const struct api dx8 = { "dx8", open8f, close8, clear8, begin8, end8, draw8, mesh8, texture8, mode8, fill8, read8, show8 };

/* ---------------------------------------------------------------- scenes */

#define SMALL 1800
static struct vtx quads[10][6], small[SMALL][3];
#define MESHES 4
static struct vtx2 net[NVERTS];
static WORD net_x[2][NINDICES];

static void put(struct vtx *v, float x, float y, float z, DWORD c, float u, float t)
{
    v->x = x; v->y = y; v->z = z; v->rhw = 1;
    v->c = c; v->s = 0;
    v->u = u; v->v = t;
}

static void rect(struct vtx *v, float x, float y, float w, float h, float z, DWORD c, float u)
{
    put(v, x, y, z, c, 0, 0);
    put(v + 1, x + w, y, z, c ^ 0xFF00, u, 0);
    put(v + 2, x, y + h, z, c ^ 0xFF, 0, u);
    v[3] = v[2];
    v[4] = v[1];
    put(v + 5, x + w, y + h, z, c, u, u);
}

static void build(void)
{
    for (int i = 0; i < 10; i++)
        rect(quads[i], 0, 0, W, H, 0.9f - i * 0.05f, 0x80FF8040 + i * 0x0911, 8);
    /* 900 squares of 10x10 in 36 columns: two triangles of 50 pixels each */
    for (int i = 0; i < SMALL / 2; i++)
        rect(small[i * 2], (float)(i % 36) * 17 + 2, (float)(i / 36) * 19 + 2, 10, 10, 0.5f, 0x80C0C0C0 + i * 0x51, 1);
    for (int i = 0; i < NVERTS; i++) {
        int x = i % (SIDE + 1), y = i / (SIDE + 1);
        put(&net[i].v, 100 + x * 20.0f + y * 3.0f, 60 + y * 18.0f - x * 2.0f, 0.5f, 0x80C0C0C0 + i * 0x51, x / 4.0f, y / 4.0f);
        net[i].u2 = net[i].v.u + 0.01f;
        net[i].v2 = net[i].v.v;
    }
    for (int i = 0; i < SIDE * SIDE; i++) {
        WORD at = (WORD)(i / SIDE * (SIDE + 1) + i % SIDE), *x = net_x[0] + i * 6;
        x[0] = at;                      /* each triangle brings one new vertex */
        x[1] = x[3] = (WORD)(at + SIDE + 1);
        x[2] = x[5] = (WORD)(at + 1);
        x[4] = (WORD)(at + SIDE + 2);
        x = net_x[1] + i * 6;           /* two and one by turns */
        x[0] = x[3] = at;
        x[1] = (WORD)(at + 1);
        x[2] = x[4] = (WORD)(at + SIDE + 2);
        x[5] = (WORD)(at + SIDE + 1);
    }
}

static HRESULT fill_scene(const struct api *a, int tex, int z, int blend)
{
    a->mode(z, blend);
    a->texture(tex);
    for (int i = 0; i < 10; i++)
        TRY(a->draw(quads[i], 2));
    return S_OK;
}

static HRESULT s_fill(const struct api *a) { return fill_scene(a, -1, 0, 0); }
static HRESULT s_filltex(const struct api *a) { return fill_scene(a, 0, 0, 0); }
static HRESULT s_fillall(const struct api *a) { return fill_scene(a, 0, 1, 1); }

static HRESULT small_scene(const struct api *a, int tex, int z, int batch)
{
    a->mode(z, 0);
    a->texture(tex);
    for (int i = 0; i < SMALL; i += batch)
        TRY(a->draw(small[i], batch));
    return S_OK;
}

static HRESULT s_tri(const struct api *a) { return small_scene(a, -1, 0, 100); }
static HRESULT s_tritex(const struct api *a) { return small_scene(a, 0, 1, 100); }
static HRESULT s_draws(const struct api *a) { return small_scene(a, 0, 1, 2); }

static HRESULT s_switch(const struct api *a)          /* another texture for every square */
{
    a->mode(1, 0);
    for (int i = 0; i < SMALL; i += 2) {
        a->texture(i / 2 % NTEX);
        TRY(a->draw(small[i], 2));
    }
    return S_OK;
}

static HRESULT s_states(const struct api *a)          /* every second square blended */
{
    a->texture(0);
    for (int i = 0; i < SMALL; i += 2) {
        a->mode(1, i / 2 & 1);
        TRY(a->draw(small[i], 2));
    }
    return S_OK;
}

static HRESULT s_mesh(const struct api *a)            /* triangles that share their vertices, two sets of coordinates */
{
    a->texture(0);
    for (int i = 0; i < MESHES; i++) {
        a->mode(1, i & 1);
        TRY(a->mesh(net, net_x[i / 2]));
    }
    return S_OK;
}

static DWORD seed;

static HRESULT s_upload(const struct api *a)          /* new contents for all textures, each drawn once */
{
    a->mode(0, 0);
    for (int i = 0; i < NTEX; i++) {
        TRY(a->fill(i, seed & 7));
        a->texture(i);
        TRY(a->draw(small[i * 2], 2));
    }
    seed++;
    return S_OK;
}

/* work: what one frame does, in the unit printed */
static const struct scene { const char *name; HRESULT (*draw)(const struct api *a); DWORD work; const char *unit; } scenes[] = {
    { "fill", s_fill, 10 * W * H / 1000, "Kpixel/s" },
    { "fill_tex", s_filltex, 10 * W * H / 1000, "Kpixel/s" },
    { "fill_tex_z_blend", s_fillall, 10 * W * H / 1000, "Kpixel/s" },
    { "tri", s_tri, SMALL, "triangles/s" },
    { "tri_tex_z", s_tritex, SMALL, "triangles/s" },
    { "small_draws", s_draws, SMALL / 2, "draws/s" },
    { "texture_switch", s_switch, SMALL / 2, "draws/s" },
    { "state_switch", s_states, SMALL / 2, "draws/s" },
    { "mesh", s_mesh, MESHES * NINDICES / 3, "triangles/s" },
    { "texture_upload", s_upload, NTEX * TEXSIZE * TEXSIZE * 2 / 1024, "KB/s" },
};

static HRESULT frame(const struct api *a, const struct scene *s)
{
    TRY(a->clear());
    TRY(a->begin());
    TRY(s->draw(a));
    return a->end();
}

static HRESULT measure(const struct api *a, const struct scene *s, DWORD ms, DWORD most)
{
    LARGE_INTEGER f, t0, t;
    DWORD frames = 0, us, crc = 0;
    seed = 0;
    TRY(frame(a, s));
    TRY(a->read(&crc));
    a->show();
    TRY(frame(a, s));               /* textures and the other buffer are in place now */
    TRY(a->read(NULL));
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    do {
        TRY(frame(a, s));
        frames++;
        if (frames % 4 == 0)
            TRY(a->read(NULL));
        QueryPerformanceCounter(&t);
    } while ((t.QuadPart - t0.QuadPart) * 1000 < f.QuadPart * ms && frames != most);
    TRY(a->read(NULL));
    QueryPerformanceCounter(&t);
    us = (DWORD)((t.QuadPart - t0.QuadPart) * 1000000 / f.QuadPart);
    say("D3BENCH: %s %-17s %8lu %s, %lu us/frame, %lu frames, crc %08lx", a->name, s->name,
        (DWORD)((ULONGLONG)s->work * frames * 1000000 / us), s->unit, us / frames, frames, crc);
    return S_OK;
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_SETCURSOR) {
        SetCursor(NULL);
        return 1;
    }
    return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    static const struct api *const apis[] = { &dx6, &dx7, &dx8 };
    DWORD ms = 2000, most = 0, only = 0, pick = 0;
    int emulator = 0;
    for (const char *p = cmd; *p; p++)
        if (*p == '/') {
            if (p[1] >= '6' && p[1] <= '8')
                pick |= 1 << (p[1] - '6');
            if ((p[1] | 32) == 'e')
                emulator = 1;
            if ((p[1] | 32) == 'm' || (p[1] | 32) == 'f' || (p[1] | 32) == 's') {
                DWORD *to = (p[1] | 32) == 'm' ? &ms : (p[1] | 32) == 'f' ? &most : &only;
                for (*to = 0, p += 2; *p == ' ' || (*p >= '0' && *p <= '9'); p++)
                    if (*p != ' ')
                        *to = *to * 10 + *p - '0';
                p--;
            }
        }
    if (!pick)
        pick = 7;
    if (!ms)
        ms = 2000;
    log_file = CreateFileA("C:\\D3BENCH.LOG", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.lpszClassName = "D3BENCH";
    RegisterClassA(&wc);
    build();
    int bad = 0;
    for (int i = 0; i < 3; i++) {
        if (!(pick & 1 << i))
            continue;
        HWND w = CreateWindowExA(WS_EX_TOPMOST, "D3BENCH", "D3BENCH", WS_POPUP | WS_VISIBLE, 0, 0, W, H, NULL, NULL, inst, NULL);
        MSG m;
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE))
            DispatchMessageA(&m);
        HRESULT hr = apis[i]->open(w);
        if (FAILED(hr)) {
            say("D3BENCH: %s does not open: %lx", apis[i]->name, hr);
            bad++;
        } else
            for (unsigned k = 0; k < sizeof scenes / sizeof *scenes; k++)
                if (!(emulator && k < 3) && (!only || only == k + 1) && FAILED(measure(apis[i], &scenes[k], ms, most))) {
                    say("D3BENCH: %s %s failed", apis[i]->name, scenes[k].name);
                    bad++;
                }
        apis[i]->close();
        DestroyWindow(w);
    }
    say("D3BENCH: done, %d failed", bad);
    return bad;
}
