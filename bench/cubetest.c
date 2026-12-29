/* CUBETEST.EXE - cube maps and projected textures through DirectX 7.
 * win98rw has neither cube maps nor vertices with three coordinates in a
 * set, so this is a test for Windows 98 SE. Every texel of a texture has
 * a colour of its own; the program works out which one each pixel should
 * show and compares. A pixel next to the right texel is right; a scene
 * fails when more than 3% of the pixels do.
 *
 *   CUBETEST [/V]     /V also prints the first pixels that are wrong
 *
 * Results go to C:\CUBETEST.LOG and to port E9 (the emulators' debug port).
 * SPDX-License-Identifier: MIT */
#define COBJMACROS
#define INITGUID
#define DIRECTDRAW_VERSION 0x0700
#define DIRECT3D_VERSION 0x0700
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdarg.h>

#define S 128                   /* the target, in tiles of 32 pixels */
#define TILE 32
#define N 32                    /* the textures */
#define FACES 6

struct vtx { float x, y, z, rhw; DWORD c; float t[8]; };
static const float axis[FACES][3][3] = {        /* the middle of each face, then where u and v grow */
    { { 1, 0, 0 }, { 0, 0, -1 }, { 0, -1, 0 } }, { { -1, 0, 0 }, { 0, 0, 1 }, { 0, -1, 0 } },
    { { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },   { { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, -1 } },
    { { 0, 0, 1 }, { 1, 0, 0 }, { 0, -1, 0 } },  { { 0, 0, -1 }, { -1, 0, 0 }, { 0, -1, 0 } },
};

static HANDLE log_file;
static int verbose;
static IDirectDraw7 *dd;
static IDirect3D7 *d3d;
static IDirect3DDevice7 *dev;
static IDirectDrawSurface7 *target, *cube, *cube_levels, *flat, *white, *source;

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

#define TRY(call) do { HRESULT hr_ = (call); if (FAILED(hr_)) { say("CUBETEST: %s: error %lx", #call, hr_); return hr_; } } while (0)

static float mag(float v) { return v < 0 ? -v : v; }
static int whole(float v) { int i = (int)v; return i > v ? i - 1 : i; }

/* red and green say which texel, blue the face (6: the flat texture) */
static WORD color_of(int face, int x, int y) { return (WORD)(x << 11 | y << 6 | face * 4); }

static HRESULT surface(DWORD caps, DWORD caps2, DWORD size, IDirectDrawSurface7 **out)
{
    DDSURFACEDESC2 d;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.dwWidth = d.dwHeight = size;
    d.ddsCaps.dwCaps = caps;
    d.ddsCaps.dwCaps2 = caps2;
    d.ddpfPixelFormat.dwSize = sizeof d.ddpfPixelFormat;
    d.ddpfPixelFormat.dwFlags = DDPF_RGB;
    d.ddpfPixelFormat.dwRGBBitCount = 16;
    d.ddpfPixelFormat.dwRBitMask = 0xF800;
    d.ddpfPixelFormat.dwGBitMask = 0x07E0;
    d.ddpfPixelFormat.dwBBitMask = 0x001F;
    return IDirectDraw7_CreateSurface(dd, &d, out, NULL);
}

static HRESULT paint(IDirectDrawSurface7 *s, int face, BOOL blank)
{
    DDSURFACEDESC2 d;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    TRY(IDirectDrawSurface7_Lock(s, NULL, &d, DDLOCK_WAIT, NULL));
    for (int y = 0; y < (int)d.dwHeight; y++)
        for (int x = 0; x < (int)d.dwWidth; x++)
            ((WORD *)((BYTE *)d.lpSurface + y * d.lPitch))[x] = blank ? 0xFFFF : color_of(face, x, y);
    return IDirectDrawSurface7_Unlock(s, NULL);
}

static HRESULT face_of(IDirectDrawSurface7 *s, int face, IDirectDrawSurface7 **out)
{
    DDSCAPS2 c = { DDSCAPS_TEXTURE, DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_POSITIVEX << face, 0, { 0 } };
    *out = s;
    if (!face) {                /* the program gets this one */
        IDirectDrawSurface7_AddRef(s);
        return DD_OK;
    }
    return IDirectDrawSurface7_GetAttachedSurface(s, &c, out);
}

static HRESULT make_cube(DWORD caps, BOOL blank, IDirectDrawSurface7 **out)
{
    TRY(surface(DDSCAPS_TEXTURE | DDSCAPS_COMPLEX | caps, DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES, N, out));
    for (int i = 0; i < FACES; i++) {
        IDirectDrawSurface7 *f;
        TRY(face_of(*out, i, &f));
        TRY(paint(f, i, blank));
        IDirectDrawSurface7_Release(f);
    }
    return DD_OK;
}

static void rs(DWORD s, DWORD v) { IDirect3DDevice7_SetRenderState(dev, (D3DRENDERSTATETYPE)s, v); }
static void ts(DWORD n, DWORD s, DWORD v) { IDirect3DDevice7_SetTextureStageState(dev, n, (D3DTEXTURESTAGESTATETYPE)s, v); }

/* what a scene draws: tiles of two triangles, with three numbers at each corner */
struct corner { float t[3], rhw; };
static struct corner now[S / TILE][S / TILE][4];
static int kind;                /* what the numbers are: 0 a direction, else the texture's u, v and their divisor */

static void corners(float skew)
{
    for (int i = 0; i < (S / TILE) * (S / TILE); i++)
        for (int k = 0; k < 4; k++) {
            struct corner *c = &now[i / (S / TILE)][i % (S / TILE)][k];
            const float u = k & 1 ? 1.0f : -1.0f, v = k & 2 ? 1.0f : -1.0f;
            const float far_out = i < FACES ? .98f : 2.5f;      /* the later tiles reach into other faces */
            for (int j = 0; j < 3; j++)
                c->t[j] = axis[i % FACES][0][j] + far_out * (u * axis[i % FACES][1][j] + v * axis[i % FACES][2][j]);
            if (kind) {
                const float q = 1 + (k & 1) * .5f * (float)(i % 3);
                c->t[0] = (.02f + (k & 1 ? .95f : 0)) * q;
                c->t[1] = (.02f + (k & 2 ? .95f : 0)) * q;
                c->t[2] = q;
            }
            c->rhw = k & 1 ? 1 : 1 / (1 + skew);
        }
}

/* one draw call a tile; dims and set: how many numbers, in which set */
static HRESULT tiles(int set, int dims)
{
    const DWORD fvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | (set ? D3DFVF_TEX2 : D3DFVF_TEX1) |
                      (dims == 3 ? D3DFVF_TEXCOORDSIZE3(set) : D3DFVF_TEXCOORDSIZE4(set));
    const int size = 5 + dims + 2 * set;
    for (int i = 0; i < (S / TILE) * (S / TILE); i++) {
        float v[4 * 16];
        for (int k = 0; k < 4; k++) {
            const struct corner *c = &now[i / (S / TILE)][i % (S / TILE)][k];
            float *o = v + k * size, *t = o + 5;
            o[0] = (float)(i % (S / TILE) * TILE + (k & 1 ? TILE : 0)) - .5f;
            o[1] = (float)(i / (S / TILE) * TILE + (k & 2 ? TILE : 0)) - .5f;
            o[2] = .5f;
            o[3] = c->rhw;
            *(DWORD *)&o[4] = 0xFFFFFFFF;
            if (set) {
                *t++ = (float)(k & 1);
                *t++ = (float)(k >> 1);
            }
            t[0] = c->t[0];
            t[1] = c->t[1];
            t[2] = dims == 4 ? 9 : c->t[2];             /* of four numbers the last divides */
            t[dims - 1] = c->t[2];
        }
        TRY(IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLESTRIP, fvf, v, 4, 0));
    }
    return D3D_OK;
}

static HRESULT s_cube(void) { corners(0); IDirect3DDevice7_SetTexture(dev, 0, cube); return tiles(0, 3); }
static HRESULT s_cube_perspective(void) { corners(2); IDirect3DDevice7_SetTexture(dev, 0, cube); return tiles(0, 3); }
static HRESULT s_cube_with_levels(void) { corners(0); IDirect3DDevice7_SetTexture(dev, 0, cube_levels); return tiles(0, 3); }
static HRESULT s_cube_second(void)
{
    corners(2);
    IDirect3DDevice7_SetTexture(dev, 0, white);
    IDirect3DDevice7_SetTexture(dev, 1, cube);
    ts(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
    ts(1, D3DTSS_TEXCOORDINDEX, 1);
    return tiles(1, 3);
}
static HRESULT s_cube_shared(void)      /* both stages use the same numbers */
{
    corners(0);
    IDirect3DDevice7_SetTexture(dev, 0, cube);
    IDirect3DDevice7_SetTexture(dev, 1, white);
    ts(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
    ts(1, D3DTSS_TEXCOORDINDEX, 0);
    return tiles(0, 3);
}
static HRESULT s_cube_loaded(void)      /* from system memory by the device */
{
    IDirectDrawSurface7 *c;
    TRY(make_cube(DDSCAPS_VIDEOMEMORY, TRUE, &c));
    TRY(IDirect3DDevice7_Load(dev, c, NULL, source, NULL, DDSCAPS2_CUBEMAP_ALLFACES));
    corners(0);
    IDirect3DDevice7_SetTexture(dev, 0, c);
    return tiles(0, 3);
}
static HRESULT s_cube_drawn(void)       /* one face filled by the 3D engine: a target, then a texture */
{
    IDirectDrawSurface7 *f;
    D3DVIEWPORT7 small = { 0, 0, N, N, 0, 1 }, all = { 0, 0, S, S, 0, 1 };
    HRESULT hr;
    corners(0);
    TRY(face_of(cube_levels, 3, &f));
    TRY(paint(f, 0, TRUE));
    TRY(IDirect3DDevice7_SetRenderTarget(dev, f, 0));
    TRY(IDirect3DDevice7_SetViewport(dev, &small));
    IDirect3DDevice7_SetTexture(dev, 0, flat);          /* its texels, with the blue of this face */
    rs(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFFFF00);
    ts(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    ts(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
    ts(1, D3DTSS_COLOROP, D3DTOP_ADD);
    ts(1, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    {
        struct { float x, y, z, w; DWORD c; float u, v; } v[4];
        for (int k = 0; k < 4; k++) {
            v[k].x = (k & 1 ? N : 0) - .5f;
            v[k].y = (k & 2 ? N : 0) - .5f;
            v[k].z = .5f;
            v[k].w = 1;
            v[k].c = 0xFF000000 | 3 * 4 * 255 / 31;
            v[k].u = (float)(k & 1);
            v[k].v = (float)(k >> 1);
        }
        hr = IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, v, 4, 0);
    }
    TRY(hr);
    IDirect3DDevice7_SetTexture(dev, 0, NULL);
    TRY(IDirect3DDevice7_SetRenderTarget(dev, target, 0));
    TRY(IDirect3DDevice7_SetViewport(dev, &all));
    IDirectDrawSurface7_Release(f);
    ts(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    ts(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice7_SetTexture(dev, 0, cube_levels);
    return tiles(0, 3);
}
static HRESULT projected(int dims)
{
    kind = 1;
    corners(1);
    IDirect3DDevice7_SetTexture(dev, 0, flat);
    ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, (DWORD)dims | D3DTTFF_PROJECTED);
    return tiles(0, dims);
}
static HRESULT s_projected(void) { return projected(3); }
static HRESULT s_projected_of_four(void) { return projected(4); }
static HRESULT s_generated(void)        /* the runtime makes the direction from the normal */
{
    D3DMATRIX m;
    ZeroMemory(&m, sizeof m);
    m._11 = m._22 = m._33 = m._44 = 1;
    corners(0);
    IDirect3DDevice7_SetTransform(dev, D3DTRANSFORMSTATE_WORLD, &m);
    IDirect3DDevice7_SetTransform(dev, D3DTRANSFORMSTATE_VIEW, &m);
    IDirect3DDevice7_SetTransform(dev, D3DTRANSFORMSTATE_TEXTURE0, &m);
    m._11 = 2.0f / S;
    m._22 = -2.0f / S;
    m._41 = -1 - 1.0f / S;
    m._42 = 1 + 1.0f / S;
    IDirect3DDevice7_SetTransform(dev, D3DTRANSFORMSTATE_PROJECTION, &m);
    IDirect3DDevice7_SetTexture(dev, 0, cube);
    ts(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACENORMAL);
    ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT3);
    for (int i = 0; i < (S / TILE) * (S / TILE); i++) {
        struct { float x, y, z, n[3]; } v[4];
        for (int k = 0; k < 4; k++) {
            v[k].x = (float)(i % (S / TILE) * TILE + (k & 1 ? TILE : 0));
            v[k].y = (float)(i / (S / TILE) * TILE + (k & 2 ? TILE : 0));
            v[k].z = .5f;
            CopyMemory(v[k].n, now[i / (S / TILE)][i % (S / TILE)][k].t, sizeof v[k].n);
        }
        TRY(IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL, v, 4, 0));
    }
    return D3D_OK;
}

static const struct { const char *name; HRESULT (*draw)(void); } scenes[] = {
#define SCENE(f) { #f, f }
    SCENE(s_cube), SCENE(s_cube_perspective), SCENE(s_cube_with_levels), SCENE(s_cube_second), SCENE(s_cube_shared),
    SCENE(s_cube_loaded), SCENE(s_cube_drawn), SCENE(s_projected), SCENE(s_projected_of_four), SCENE(s_generated),
};

/* the texel that belongs into the middle of a pixel */
static WORD expected(int px, int py)
{
    const struct corner *c = now[py / TILE][px / TILE];
    const float x = (float)(px % TILE) + .5f, y = (float)(py % TILE) + .5f;
    /* two triangles: 0 1 2 and 1 3 2 */
    const int far_one = x + y > TILE;
    const float a = far_one ? (TILE - x) / TILE : x / TILE, b = far_one ? (TILE - y) / TILE : y / TILE;
    const struct corner *o = &c[far_one ? 3 : 0], *p = &c[far_one ? 2 : 1], *q = &c[far_one ? 1 : 2];
    float t[3], m, u, v;
    int face = 6;
    for (int j = 0; j < 3; j++)
        t[j] = o->t[j] * o->rhw * (1 - a - b) + p->t[j] * p->rhw * a + q->t[j] * q->rhw * b;
    if (kind) {
        u = t[0] / t[2];
        v = t[1] / t[2];
    } else {
        const float x1 = mag(t[0]), y1 = mag(t[1]), z1 = mag(t[2]);
        face = x1 >= y1 && x1 >= z1 ? 0 : y1 >= z1 ? 2 : 4;
        m = mag(t[face / 2]);
        face += t[face / 2] < 0;
        u = v = 0;
        for (int j = 0; j < 3; j++) {
            u += t[j] * axis[face][1][j];
            v += t[j] * axis[face][2][j];
        }
        u = (u / m + 1) / 2;
        v = (v / m + 1) / 2;
    }
    return color_of(face, whole(u * N) & (N - 1), whole(v * N) & (N - 1));
}

static BOOL near_enough(WORD a, WORD b)
{
    int x = (a >> 11) - (b >> 11), y = (a >> 6 & 31) - (b >> 6 & 31), f = (a & 31) - (b & 31);
    return x * x <= 1 && y * y <= 1 && f * f <= 1;
}

static HRESULT run(void)
{
    static WORD copy[S * S];
    D3DDEVICEDESC7 caps;
    DDCAPS chip;
    D3DVIEWPORT7 vp = { 0, 0, S, S, 0, 1 };
    int failed = 0;
    TRY(surface(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 0, S, &target));
    TRY(IDirect3D7_CreateDevice(d3d, &IID_IDirect3DHALDevice, target, &dev));
    TRY(IDirect3DDevice7_GetCaps(dev, &caps));
    say("CUBETEST: texture caps %lx, vertex caps %lx, dev caps %lx", caps.dpcTriCaps.dwTextureCaps, caps.dwFVFCaps, caps.dwDevCaps);
    ZeroMemory(&chip, sizeof chip);
    chip.dwSize = sizeof chip;
    TRY(IDirectDraw7_GetCaps(dd, &chip, NULL));
    say("CUBETEST: surface caps %lx, %lx", chip.ddsCaps.dwCaps, chip.ddsCaps.dwCaps2);
    if (!(caps.dpcTriCaps.dwTextureCaps & D3DPTEXTURECAPS_CUBEMAP))
        say("CUBETEST: the driver offers no cube maps");
    TRY(surface(DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY, 0, N, &flat));
    TRY(paint(flat, 6, FALSE));
    TRY(surface(DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY, 0, N, &white));
    TRY(paint(white, 0, TRUE));
    TRY(make_cube(DDSCAPS_VIDEOMEMORY, FALSE, &cube));
    TRY(make_cube(DDSCAPS_VIDEOMEMORY | DDSCAPS_MIPMAP | DDSCAPS_3DDEVICE, FALSE, &cube_levels));
    TRY(make_cube(DDSCAPS_SYSTEMMEMORY, FALSE, &source));
    TRY(IDirect3DDevice7_SetViewport(dev, &vp));
    for (int s = 0; s < (int)(sizeof scenes / sizeof *scenes); s++) {
        DDSURFACEDESC2 d;
        HRESULT hr;
        int bad = 0, shown = 0;
        rs(D3DRENDERSTATE_LIGHTING, FALSE);
        rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        rs(D3DRENDERSTATE_ZENABLE, FALSE);
        rs(D3DRENDERSTATE_CLIPPING, FALSE);     /* the outer edges lie half a pixel outside */
        for (DWORD n = 0; n < 3; n++) {
            IDirect3DDevice7_SetTexture(dev, n, NULL);
            ts(n, D3DTSS_COLOROP, n ? D3DTOP_DISABLE : D3DTOP_SELECTARG1);
            ts(n, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            ts(n, D3DTSS_COLORARG2, D3DTA_CURRENT);
            ts(n, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
            ts(n, D3DTSS_TEXCOORDINDEX, n);
            ts(n, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        }
        kind = 0;
        TRY(IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0x0000FF, 1, 0));
        TRY(IDirect3DDevice7_BeginScene(dev));
        hr = scenes[s].draw();
        IDirect3DDevice7_EndScene(dev);
        if (FAILED(hr)) {
            failed++;
            say("CUBETEST: FAIL %s: error %lx", scenes[s].name + 2, hr);
            continue;
        }
        ZeroMemory(&d, sizeof d);
        d.dwSize = sizeof d;
        TRY(IDirectDrawSurface7_Lock(target, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL));
        for (int y = 0; y < S; y++)
            CopyMemory(copy + y * S, (BYTE *)d.lpSurface + y * d.lPitch, S * 2);
        TRY(IDirectDrawSurface7_Unlock(target, NULL));
        for (int y = 0; y < S; y++)
            for (int x = 0; x < S; x++) {
                const WORD should = expected(x, y);
                if (near_enough(copy[y * S + x], should))
                    continue;
                if (verbose && shown++ < 6)
                    say("CUBETEST:   %d,%d: %04x, should be %04x", x, y, copy[y * S + x], should);
                bad++;
            }
        failed += bad > S * S * 3 / 100;
        say("CUBETEST: %s %s: %d pixels off", bad > S * S * 3 / 100 ? "FAIL" : "ok", scenes[s].name + 2, bad);
    }
    say("CUBETEST: %s, %d of %d scenes failed", failed ? "FAIL" : "PASS", failed, (int)(sizeof scenes / sizeof *scenes));
    return S_OK;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA c;
    HRESULT (WINAPI *create)(GUID *, void **, REFIID, IUnknown *);
    HRESULT hr;
    HWND w;
    for (; *cmd; cmd++)
        if (cmd[0] == '/' && (cmd[1] | 32) == 'v')
            verbose = 1;
    log_file = CreateFileA("C:\\CUBETEST.LOG", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    ZeroMemory(&c, sizeof c);
    c.lpfnWndProc = DefWindowProcA;
    c.hInstance = inst;
    c.lpszClassName = "CUBETEST";
    RegisterClassA(&c);
    w = CreateWindowExA(WS_EX_TOPMOST, "CUBETEST", "CUBETEST", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, NULL, NULL, inst, NULL);
    create = (void *)GetProcAddress(LoadLibraryA("DDRAW.DLL"), "DirectDrawCreateEx");
    hr = create ? create(NULL, (void **)&dd, &IID_IDirectDraw7, NULL) : E_NOTIMPL;
    if (SUCCEEDED(hr))
        hr = IDirectDraw7_SetCooperativeLevel(dd, w, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_FPUSETUP);
    if (SUCCEEDED(hr))
        hr = IDirectDraw7_SetDisplayMode(dd, 640, 480, 16, 0, 0);
    if (SUCCEEDED(hr))
        hr = IDirectDraw7_QueryInterface(dd, &IID_IDirect3D7, (void **)&d3d);
    if (SUCCEEDED(hr))
        hr = run();
    if (FAILED(hr))
        say("CUBETEST: FAIL, error %lx", hr);
    if (dd) {
        IDirectDraw7_RestoreDisplayMode(dd);
        IDirectDraw7_SetCooperativeLevel(dd, NULL, DDSCL_NORMAL);
    }
    return FAILED(hr);
}
