/* D3DTEST.EXE - does the display driver's Direct3D HAL draw what it should?
 * Each scene is drawn by the HAL and by the runtime's software device, and
 * the two pictures are compared. A pixel fails when a colour channel is off
 * by more than the scene allows (the chip works with fewer bits); a scene
 * fails when more than 2% of the pixels do (edges may differ by a pixel;
 * in "perspective" 5%: both devices approximate it).
 *
 *   D3DTEST [/V] [/D] [/T] [/A | /M | /N | /P]
 *     /V also prints the first pixels that differ
 *     /D a depth buffer of 24 bits and 8 of stencil, and scenes that need it
 *     /T a render target of 32 bits
 *     /P fills local memory before creating PCI GART textures
 *     /A puts the textures into AGP memory, /M and /N only every other one
 *
 * Results go to C:\D3DTEST.LOG and to port E9 (the emulators' debug port).
 * SPDX-License-Identifier: MIT */
#define COBJMACROS
#define INITGUID
#define DIRECTDRAW_VERSION 0x0700
#define DIRECT3D_VERSION 0x0700
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdarg.h>
#ifdef XPD3D
#include "xpd3d.h"              /* the same scenes for the driver of Windows XP */
#endif

#define W 256
#define H 128

struct vtx { float x, y, z, rhw; DWORD c, s; float u, v, u2, v2; };
#define FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2)

static HANDLE log_file;
static IDirectDraw7 *dd;
static IDirect3D7 *d3d;
static int verbose, deep, true_color;

/* one of the two devices, with its own surfaces */
enum { T565, T1555, T4444, T8888, TLIGHT, TMIPS, TKEYED, TSMALL, TSTRIPES, TWIDE, TDXT1, TDXT3, TDXT5, TYUY2, TUYVY, TODD, NTEX };
static struct dev {
    IDirect3DDevice7 *d;
    IDirectDrawSurface7 *rt, *zb, *tex[NTEX], *drawn;
} hw;
#ifndef XPD3D
static struct dev sw;
#endif
static IDirect3DDevice7 *dev;
static struct dev *on;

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
#ifdef XPD3D
    OutputDebugStringA(b);
#else
    for (const char *p = b; *p; p++)
        if (*p != '\r' && GetVersion() & 0x80000000)      /* Windows XP keeps programs from ports */
            __asm__ volatile("outb %0, $0xe9" : : "a"(*p));
#endif
}

#define TRY(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { say("D3DTEST: %s = %lx", #x, hr_); return hr_; } } while (0)

/* ----------------------------------------------------------- surfaces */

static const DDPIXELFORMAT formats[] = {
    { sizeof(DDPIXELFORMAT), DDPF_RGB, 0, { 16 }, { 0xF800 }, { 0x07E0 }, { 0x001F }, { 0 } },
    { sizeof(DDPIXELFORMAT), DDPF_RGB | DDPF_ALPHAPIXELS, 0, { 16 }, { 0x7C00 }, { 0x03E0 }, { 0x001F }, { 0x8000 } },
    { sizeof(DDPIXELFORMAT), DDPF_RGB | DDPF_ALPHAPIXELS, 0, { 16 }, { 0x0F00 }, { 0x00F0 }, { 0x000F }, { 0xF000 } },
    { sizeof(DDPIXELFORMAT), DDPF_RGB | DDPF_ALPHAPIXELS, 0, { 32 }, { 0xFF0000 }, { 0xFF00 }, { 0xFF }, { 0xFF000000 } },
};
static const DDPIXELFORMAT depth = { sizeof(DDPIXELFORMAT), DDPF_ZBUFFER, 0, { 16 }, { 0 }, { 0xFFFF }, { 0 }, { 0 } };

static HRESULT surface(DWORD caps, DWORD caps2, DWORD w, DWORD h, const DDPIXELFORMAT *f, DWORD levels, IDirectDrawSurface7 **out)
{
    DDSURFACEDESC2 d;
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.dwWidth = w;
    d.dwHeight = h;
    d.ddsCaps.dwCaps = caps;
    d.ddsCaps.dwCaps2 = caps2;
    d.ddpfPixelFormat = *f;
    if (levels > 1) {
        d.dwFlags |= DDSD_MIPMAPCOUNT;
        d.dwMipMapCount = levels;
        d.ddsCaps.dwCaps |= DDSCAPS_COMPLEX | DDSCAPS_MIPMAP;
    }
    return IDirectDraw7_CreateSurface(dd, &d, out, NULL);
}

static DWORD field(DWORD v8, DWORD mask)
{
    int low = __builtin_ctz(mask), n = __builtin_popcount(mask);
    return (v8 >> (8 - n)) << low & mask;
}

/* blocks of 8 texels in different colours, a quarter of them see-through */
static DWORD texel(int kind, int level, DWORD x, DWORD y)
{
    DWORD bx = x << level >> 3, by = y << level >> 3, k = bx * 5 + by * 3;
    if (kind == TLIGHT) {                       /* a light map: grey, darker to the right */
        DWORD g = 255 - bx * 32;
        return ((bx ^ by) & 1 ? 0x80000000 : 0xFF000000) | g << 16 | g << 8 | g;
    }
    if (kind == TSTRIPES) {                     /* two texels wide: grey in the smaller levels */
        DWORD g = level > 1 ? 0x80 : x << level & 2 ? 0xF0 : 0x10;
        return 0xFF000000 | g << 16 | g << 8 | g;
    }
    if (kind == TWIDE)                          /* the level is how much smaller the texture is */
        return 0xFF000000 | (x << level >> 3 & 0xF8) << 16 | (x << level >> 6 & 1) * 0xF000 | (y & 8 ? 0xC0 : 0);
    if (kind == TSMALL)
        return x ^ y ? 0xFFF08040 : 0xFF40C0F0;
    if (kind == TKEYED && k % 3 == 0)
        return 0xFF00FF00;
    return ((k & 3) == 0 ? 0 : (k & 3) == 1 ? 0x80000000 : 0xFF000000) | (k * 47 & 0xF0) << 16 | (k * 89 & 0xF0) << 8 | (k * 151 & 0xF0);
}

static char agp;                /* /A: textures in AGP memory, /M and /N: every other one */

/* The driver may keep a texture that is asked for in AGP memory in its own
 * memory while there is room: this takes the room away. */
static int fill_up(IDirectDrawSurface7 **s, int most)
{
    int n = 0;
    for (DWORD size = 1024; size >= 8; size /= 2)
        while (n < most && SUCCEEDED(surface(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM, 0, size,
                                             size, &formats[T565], 1, &s[n])))
            n++;
    return n;
}

/* A block of the compressed textures, and what it stands for: the software
 * device gets that. Some of DXT1's are the ones with see-through texels. */
static void block(int kind, int level, DWORD bx, DWORD by, BYTE *out)
{
    DWORD n = (bx * 7 + by * 13 + (DWORD)level * 5) * 0x9E3779B1u;
    WORD c0 = (WORD)(n >> 16 | 0x8000), c1 = (WORD)(n & 0x7FFF);
    if (kind == TDXT5)
        for (int i = 0; i < 8; i++)
            out[i] = (BYTE)(i ? i > 1 ? 0x1B * i : bx & 1 ? 0x20 : 0xF0 : 0x80);
    else if (kind == TDXT3)
        for (int i = 0; i < 8; i++)
            out[i] = (BYTE)(0x1F * i + bx);
    if (kind != TDXT1)
        out += 8;
    else if ((bx ^ by) & 1) {
        WORD t = c0;
        c0 = c1;
        c1 = t;
    }
    out[0] = (BYTE)c0; out[1] = (BYTE)(c0 >> 8);
    out[2] = (BYTE)c1; out[3] = (BYTE)(c1 >> 8);
    for (int i = 0; i < 4; i++)
        out[4 + i] = (BYTE)(0xE4 >> (i * 2) | 0xE4 << (8 - i * 2));
}

static DWORD block_texel(int kind, int level, DWORD x, DWORD y)
{
    BYTE b[16], *p = b;
    DWORD k = (y & 3) * 4 + (x & 3), a = 255, c[2], i, r = 0;
    block(kind, level, x / 4, y / 4, b);
    if (kind == TDXT3)
        a = (b[k / 2] >> (k & 1) * 4 & 15) * 17;
    else if (kind == TDXT5) {
        DWORD bit = 16 + 3 * k, n = ((DWORD)b[bit / 8] | (bit / 8 < 7 ? (DWORD)b[bit / 8 + 1] << 8 : 0)) >> (bit & 7) & 7;
        a = n < 2 ? b[n] : b[0] > b[1] ? ((8 - n) * b[0] + (n - 1) * b[1]) / 7 :
            n == 6 ? 0 : n == 7 ? 255 : ((6 - n) * b[0] + (n - 1) * b[1]) / 5;
    }
    if (kind != TDXT1)
        p += 8;
    c[0] = p[0] | (DWORD)p[1] << 8;
    c[1] = p[2] | (DWORD)p[3] << 8;
    i = p[4 + k / 4] >> (k & 3) * 2 & 3;
    if (kind == TDXT1 && c[0] <= c[1] && i == 3)
        return 0;
    for (int f = 0; f < 3; f++) {
        static const BYTE low[3] = { 11, 5, 0 }, most[3] = { 31, 63, 31 };
        DWORD u = (c[0] >> low[f] & most[f]) * 255 / most[f], v = (c[1] >> low[f] & most[f]) * 255 / most[f];
        DWORD w = i == 0 ? u : i == 1 ? v : kind == TDXT1 && c[0] <= c[1] ? (u + v) / 2 : i == 2 ? (2 * u + v) / 3 : (u + 2 * v) / 3;
        r = r << 8 | w;
    }
    return a << 24 | r;
}

/* Video's colours: Y, U and V; two texels have the same U and V. */
static void video_texel(int level, DWORD x, DWORD y, BYTE *out)
{
    const DWORD n = ((x / 2 << level >> 2) * 7 + (y << level >> 3) * 13 + (DWORD)level * 5) * 0x9E3779B1u;
    out[0] = (BYTE)(16 + (n >> 24) * 200 / 256 + (x & 1) * 15);
    out[1] = (BYTE)(64 + (n >> 16 & 127));
    out[2] = (BYTE)(64 + (n >> 8 & 127));
}

static DWORD video_color(int level, DWORD x, DWORD y)
{
    BYTE t[3];
    int l, u, v, c[3];
    video_texel(level, x, y, t);
    l = (t[0] - 16) * 298;
    u = t[1] - 128;
    v = t[2] - 128;
    c[0] = l + 409 * v;
    c[1] = l - 100 * u - 208 * v;
    c[2] = l + 517 * u;
    for (int i = 0; i < 3; i++)
        c[i] = c[i] < 0 ? 0 : c[i] > 0xFF00 ? 255 : c[i] >> 8;
    return 0xFF000000 | (DWORD)c[0] << 16 | (DWORD)c[1] << 8 | (DWORD)c[2];
}

/* The software device has the texture in a corner of a larger one. */
#define ODD_W 100
#define ODD_H 44

static HRESULT make_texture(int kind, DWORD caps, DWORD caps2, IDirectDrawSurface7 **out)
{
    static const DDPIXELFORMAT dxt[] = {
        { sizeof(DDPIXELFORMAT), DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '1'), { 0 }, { 0 }, { 0 }, { 0 }, { 0 } },
        { sizeof(DDPIXELFORMAT), DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '3'), { 0 }, { 0 }, { 0 }, { 0 }, { 0 } },
        { sizeof(DDPIXELFORMAT), DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '5'), { 0 }, { 0 }, { 0 }, { 0 }, { 0 } },
        { sizeof(DDPIXELFORMAT), DDPF_FOURCC, MAKEFOURCC('Y', 'U', 'Y', '2'), { 0 }, { 0 }, { 0 }, { 0 }, { 0 } },
        { sizeof(DDPIXELFORMAT), DDPF_FOURCC, MAKEFOURCC('U', 'Y', 'V', 'Y'), { 0 }, { 0 }, { 0 }, { 0 }, { 0 } },
    };
    const BOOL yuv = kind == TYUY2 || kind == TUYVY, blocks = kind >= TDXT1 && kind != TODD, packed = blocks && !(caps & DDSCAPS_SYSTEMMEMORY);
    const DDPIXELFORMAT *f = packed ? &dxt[kind - TDXT1] : blocks ? &formats[T8888] : &formats[kind == TODD ? T8888 : kind < 4 ? kind : kind == TLIGHT ? T4444 : T565];
    IDirectDrawSurface7 *s, *next;
    const DWORD h = kind == TODD && !(caps & DDSCAPS_SYSTEMMEMORY) ? ODD_H : kind == TSMALL ? 2 : kind == TWIDE ? 16 : 64;
    const DWORD w = kind == TODD ? caps & DDSCAPS_SYSTEMMEMORY ? 128 : ODD_W : kind == TWIDE ? caps & DDSCAPS_SYSTEMMEMORY ? 1024 : 2048 : h;
    const BOOL mips = kind == TMIPS || kind == TSTRIPES || blocks;
    static IDirectDrawSurface7 *room[128];
    HRESULT hr;
    int n;
    if (!(caps & DDSCAPS_SYSTEMMEMORY) && (agp == 'a' || (agp == 'm' && kind & 1) || (agp == 'n' && !(kind & 1)))) {
        caps = DDSCAPS_VIDEOMEMORY | DDSCAPS_NONLOCALVIDMEM;
        caps2 = 0;
    }
    if (packed && kind >= TDXT5) {              /* one that the program writes itself */
        caps = DDSCAPS_VIDEOMEMORY;
        caps2 = 0;
    }
    if (agp == 'p' && !(caps & DDSCAPS_SYSTEMMEMORY)) {
        caps = DDSCAPS_VIDEOMEMORY;
        caps2 = 0;
    }
    n = caps & DDSCAPS_NONLOCALVIDMEM ? fill_up(room, sizeof room / sizeof *room) : 0;
    hr = surface(DDSCAPS_TEXTURE | caps, caps2, w, h, f, mips ? 7 : 1, out);
    for (int i = 0; i < n; i++)
        IDirectDrawSurface7_Release(room[i]);
    TRY(hr);
    s = *out;
    if (caps & DDSCAPS_NONLOCALVIDMEM) {
        DDSCAPS2 where;
        TRY(IDirectDrawSurface7_GetCaps(s, &where));
        if (!(where.dwCaps & DDSCAPS_NONLOCALVIDMEM))
            return DDERR_NONONLOCALVIDMEM;
    }
    IDirectDrawSurface7_AddRef(s);
    for (int level = 0; s; level++) {
        DDSURFACEDESC2 d;
        DDSCAPS2 mip = { DDSCAPS_TEXTURE | DDSCAPS_MIPMAP, 0, 0, { 0 } };
        ZeroMemory(&d, sizeof d);
        d.dwSize = sizeof d;
        TRY(IDirectDrawSurface7_Lock(s, NULL, &d, DDLOCK_WAIT, NULL));
        if (packed && !yuv) {
            const DWORD bw = (d.dwWidth + 3) / 4, bh = (d.dwHeight + 3) / 4, size = kind == TDXT1 ? 8 : 16;
            for (DWORD i = 0; i < bw * bh; i++)
                block(kind, level, i % bw, i / bw, (BYTE *)d.lpSurface + i * size);
        }
        for (DWORD y = 0; y < d.dwHeight && packed && yuv; y++)
            for (DWORD x = 0; x < d.dwWidth; x++) {
                BYTE yuv1[3], *p = (BYTE *)d.lpSurface + (LONG)y * d.lPitch + x * 2;
                video_texel(level, x, y, yuv1);
                p[kind == TUYVY] = yuv1[0];
                p[kind != TUYVY] = yuv1[1 + (x & 1)];
            }
        for (DWORD y = 0; y < d.dwHeight && !packed; y++)
            for (DWORD x = 0; x < d.dwWidth; x++) {
                DWORD c = yuv ? video_color(level, x, y) : kind == TODD ? texel(kind, 0, x < ODD_W ? x : ODD_W - 1, y < ODD_H ? y : ODD_H - 1) : blocks ? block_texel(kind, level, x, y) : texel(kind, kind == TWIDE ? w == 1024 : level, x, y);
                DWORD v = field(c >> 16 & 255, f->dwRBitMask) | field(c >> 8 & 255, f->dwGBitMask) | field(c & 255, f->dwBBitMask);
                BYTE *p = (BYTE *)d.lpSurface + (LONG)y * d.lPitch;
                if (f->dwRGBAlphaBitMask)
                    v |= field(c >> 24, f->dwRGBAlphaBitMask);
                if (f->dwRGBBitCount == 16)
                    ((WORD *)p)[x] = (WORD)v;
                else
                    ((DWORD *)p)[x] = v;
            }
        IDirectDrawSurface7_Unlock(s, NULL);
        if (!mips || FAILED(IDirectDrawSurface7_GetAttachedSurface(s, &mip, &next)))
            next = NULL;
        IDirectDrawSurface7_Release(s);
        s = next;
    }
    if (kind == TKEYED) {
        DDCOLORKEY k = { 0x07E0 & field(0xFF, 0x7E0), 0x07E0 };
        TRY(IDirectDrawSurface7_SetColorKey(*out, DDCKEY_SRCBLT, &k));
    }
    return S_OK;
}

static HRESULT CALLBACK with_stencil(DDPIXELFORMAT *f, void *to)
{
    if (!(f->dwFlags & DDPF_STENCILBUFFER) || f->dwStencilBitDepth != 8)
        return D3DENUMRET_OK;
    *(DDPIXELFORMAT *)to = *f;
    return D3DENUMRET_CANCEL;
}

static HRESULT open_dev(struct dev *v, const GUID *id, DWORD memory)
{
    DDPIXELFORMAT z = depth;
    if (deep)
        TRY(IDirect3D7_EnumZBufferFormats(d3d, id, with_stencil, &z));
    TRY(surface(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | memory, 0, W, H, &formats[true_color ? T8888 : T565], 1, &v->rt));
    TRY(surface(DDSCAPS_ZBUFFER | memory, 0, W, H, &z, 1, &v->zb));
    TRY(IDirectDrawSurface7_AddAttachedSurface(v->rt, v->zb));
    TRY(IDirect3D7_CreateDevice(d3d, id, v->rt, &v->d));
    IDirectDrawSurface7 *room[128];
    int count = 0;
    if (agp == 'p' && memory == DDSCAPS_VIDEOMEMORY) {
        IDirectDrawSurface7 *probe;
        count = fill_up(room, sizeof room / sizeof *room);
        if (!count || SUCCEEDED(surface(DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM, 0,
                                        64, 64, &formats[T565], 1, &probe)))
            return E_FAIL;
    }
    for (int i = 0; i < NTEX; i++)
        TRY(make_texture(i, memory == DDSCAPS_SYSTEMMEMORY ? memory : 0,
                         memory == DDSCAPS_SYSTEMMEMORY ? 0 : DDSCAPS2_TEXTUREMANAGE, &v->tex[i]));
    for (int i = 0; i < count; i++)
        IDirectDrawSurface7_Release(room[i]);
    if (count)
        say("D3DTEST: textures allocated with local memory full");
    if (memory == DDSCAPS_VIDEOMEMORY)
        TRY(surface(DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | memory, 0, 128, 64, &formats[T4444], 1, &v->drawn));
    D3DVIEWPORT7 vp = { 0, 0, W, H, 0, 1 };
    return IDirect3DDevice7_SetViewport(v->d, &vp);
}

/* ------------------------------------------------------------- scenes */

static void rs(DWORD s, DWORD v) { IDirect3DDevice7_SetRenderState(dev, (D3DRENDERSTATETYPE)s, v); }
static void ts(DWORD n, DWORD s, DWORD v) { IDirect3DDevice7_SetTextureStageState(dev, n, (D3DTEXTURESTAGESTATETYPE)s, v); }
static void tex(DWORD n, int k) { IDirect3DDevice7_SetTexture(dev, n, k < 0 ? NULL : on->tex[k]); }
static void op(DWORD n, DWORD c, DWORD a) { ts(n, D3DTSS_COLOROP, c); ts(n, D3DTSS_ALPHAOP, a); }

static void draw(DWORD type, const struct vtx *v, DWORD n)
{
    IDirect3DDevice7_DrawPrimitive(dev, (D3DPRIMITIVETYPE)type, FVF, (void *)v, n, 0);
}

static struct vtx at(float x, float y, float z, float rhw, DWORD c, DWORD s, float u, float v)
{
    struct vtx t = { x, y, z, rhw, c, s, u, v, u, 1 - v };
    return t;
}

/* a rectangle with colours in its corners */
static void quad(float x, float y, float w, float h, float z, DWORD c0, DWORD c1, DWORD s0, DWORD s1)
{
    struct vtx v[4] = { at(x, y, z, 1, c0, s0, 0, 0), at(x + w, y, z, 1, c1, s1, 1, 0),
                        at(x, y + h, z, 1, c0, s0, 0, 1), at(x + w, y + h, z, 1, c1, s1, 1, 1) };
    draw(D3DPT_TRIANGLESTRIP, v, 4);
}
#define WHITE 0xFFFFFFFF
#define NONE  0xFF000000
static void plain(void) { quad(0, 0, W, H, .5f, WHITE, WHITE, NONE, NONE); }
static void shaded(void) { quad(0, 0, W, H, .5f, 0xFFFF4020, 0x8020C0FF, NONE, NONE); }

static void blend(DWORD s, DWORD d)
{
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    rs(D3DRENDERSTATE_SRCBLEND, s);
    rs(D3DRENDERSTATE_DESTBLEND, d);
}
static void alpha_blend(void) { blend(D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA); }
static void fog(void)
{
    rs(D3DRENDERSTATE_FOGENABLE, TRUE);
    rs(D3DRENDERSTATE_FOGCOLOR, 0x80A0C0);
}
static void foggy(void) { quad(0, 0, W, H, .5f, 0xFFFF4020, 0x8020C0FF, 0xFF000000, 0x10000000); }
/* With blending the driver fogs the vertex colours: exact as long as the
 * colour or the fog is the same all over a triangle. */
static void foggy_even(void) { quad(0, 0, W, H, .5f, 0xFF60C080, 0x8060C080, 0xFF000000, 0x10000000); }

static void s_shaded(void) { shaded(); }
/* Turning the key off must let even the green texels write depth. The
 * final rectangle then passes the equality test everywhere. */
static void s_565(void)
{
    tex(0, TKEYED);
    rs(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
    plain();
    rs(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
    plain();
    tex(0, T565);
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_EQUAL);
    shaded();
}
static void s_1555(void) { tex(0, T1555); alpha_blend(); shaded(); }
static void s_4444(void) { tex(0, T4444); alpha_blend(); shaded(); }
static void s_8888(void) { tex(0, T8888); alpha_blend(); op(0, D3DTOP_MODULATE, D3DTOP_MODULATE); shaded(); }
static void s_replace(void) { tex(0, T4444); alpha_blend(); op(0, D3DTOP_SELECTARG1, D3DTOP_MODULATE); shaded(); }
static void s_replace_da(void) { tex(0, T4444); alpha_blend(); op(0, D3DTOP_SELECTARG1, D3DTOP_SELECTARG2); shaded(); }
static void s_diffuse_ta(void) { tex(0, T4444); alpha_blend(); op(0, D3DTOP_SELECTARG2, D3DTOP_SELECTARG1); shaded(); }
static void s_mod2x(void) { tex(0, T565); op(0, D3DTOP_MODULATE2X, D3DTOP_SELECTARG1); quad(0, 0, W, H, .5f, 0xFF102030, 0xFF7F7060, NONE, NONE); }
static void s_add(void) { tex(0, T565); op(0, D3DTOP_ADD, D3DTOP_SELECTARG1); shaded(); }
static void s_decal(void) { tex(0, T4444); op(0, D3DTOP_BLENDTEXTUREALPHA, D3DTOP_SELECTARG2); shaded(); }
static void s_factor(void)
{
    tex(0, T565);
    rs(D3DRENDERSTATE_TEXTUREFACTOR, 0xFF8040FF);
    ts(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
    shaded();
}
static void s_complement(void) { tex(0, T565); ts(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE | D3DTA_COMPLEMENT); shaded(); }
static void s_atest(void)
{
    tex(0, T4444);
    rs(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
    rs(D3DRENDERSTATE_ALPHAREF, 0xC0);
    rs(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
    shaded();
}
static void s_atest_modulated(void) { op(0, D3DTOP_MODULATE, D3DTOP_MODULATE); s_atest(); }
static void s_specular(void)
{
    tex(0, T565);
    rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    quad(0, 0, W, H, .5f, 0xFF808080, 0xFFC0C0C0, 0xFF000000, 0xFF80FF40);
}
static void s_fog(void) { fog(); foggy(); }
static void s_fog_texture(void) { tex(0, T565); fog(); foggy(); }
static void s_fog_blend(void) { tex(0, T4444); fog(); alpha_blend(); op(0, D3DTOP_MODULATE, D3DTOP_MODULATE); foggy_even(); }
static void s_fog_blend_replace(void) { tex(0, T4444); fog(); alpha_blend(); op(0, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1); foggy(); }
static void s_fog_specular_blend(void)
{
    tex(0, T4444);
    fog();
    alpha_blend();
    rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    quad(0, 0, W, H, .5f, 0xFF808080, 0x80808080, 0xFF204010, 0x40204010);
}
static void s_blend_one_one(void) { tex(0, T565); blend(D3DBLEND_ONE, D3DBLEND_ONE); shaded(); }
static void s_blend_lightmap(void) { tex(0, TLIGHT); op(0, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1); blend(D3DBLEND_ZERO, D3DBLEND_SRCCOLOR); shaded(); }
static void s_blend_destcolor(void) { tex(0, TLIGHT); op(0, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1); blend(D3DBLEND_DESTCOLOR, D3DBLEND_ZERO); shaded(); }
static void s_two_modulate(void) { tex(0, T565); tex(1, TLIGHT); op(1, D3DTOP_MODULATE, D3DTOP_SELECTARG2); shaded(); }
static void s_two_modulate_replace(void)
{
    tex(0, T565); tex(1, TLIGHT);
    op(0, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1); op(1, D3DTOP_MODULATE, D3DTOP_SELECTARG2);
    shaded();
}
static void s_two_own_uv(void) { ts(1, D3DTSS_TEXCOORDINDEX, 1); s_two_modulate(); }
static void s_small(void) { tex(0, TSMALL); shaded(); }     /* 2 x 2 texels */
static void s_two_small(void) { tex(0, T4444); tex(1, TSMALL); op(1, D3DTOP_MODULATE, D3DTOP_SELECTARG2); shaded(); }
static void s_two_add(void) { tex(0, T565); tex(1, TLIGHT); op(1, D3DTOP_ADD, D3DTOP_SELECTARG2); ts(1, D3DTSS_TEXCOORDINDEX, 1); shaded(); }
static void s_two_add_replace(void) { op(0, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1); s_two_add(); }
static void s_two_blend(void)
{
    tex(0, T565); tex(1, T4444);
    op(0, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1);
    op(1, D3DTOP_BLENDTEXTUREALPHA, D3DTOP_SELECTARG2);
    ts(1, D3DTSS_TEXCOORDINDEX, 1);
    plain();
}
/* Two stages that come to one texture, or to none */
static void two(DWORD c0, DWORD a0, DWORD c1, DWORD a1) { op(0, c0, a0); op(1, c1, a1); tex(0, T565); tex(1, T4444); }
static void s_second_only(void) { two(D3DTOP_SELECTARG1, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1); alpha_blend(); shaded(); }
static void s_second_modulate(void) { two(D3DTOP_SELECTARG2, D3DTOP_SELECTARG2, D3DTOP_MODULATE, D3DTOP_MODULATE); alpha_blend(); shaded(); }
static void s_second_add(void) { two(D3DTOP_SELECTARG2, D3DTOP_SELECTARG2, D3DTOP_ADD, D3DTOP_SELECTARG2); shaded(); }
static void s_second_decal(void) { two(D3DTOP_SELECTARG2, D3DTOP_SELECTARG2, D3DTOP_BLENDTEXTUREALPHA, D3DTOP_SELECTARG2); shaded(); }
static void s_second_diffuse(void)
{
    two(D3DTOP_SELECTARG1, D3DTOP_SELECTARG1, D3DTOP_MODULATE, D3DTOP_SELECTARG2);
    ts(1, D3DTSS_COLORARG1, D3DTA_CURRENT); ts(1, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    shaded();
}
static void s_second_keeps(void) { two(D3DTOP_MODULATE, D3DTOP_SELECTARG1, D3DTOP_SELECTARG2, D3DTOP_SELECTARG2); shaded(); }
static void s_second_own_uv(void) { ts(1, D3DTSS_TEXCOORDINDEX, 1); s_second_modulate(); }
static void s_add_factor(void)
{
    rs(D3DRENDERSTATE_TEXTUREFACTOR, 0xFF402010);
    ts(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
    s_add();
}
static void s_add_complement(void) { ts(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE | D3DTA_COMPLEMENT); s_add(); }
static void s_mod2x_factor(void)
{
    rs(D3DRENDERSTATE_TEXTUREFACTOR, 0xFF703010);
    ts(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
    s_mod2x();
}
/* Same format, new surface. Only the second one has a colour key. */
static void s_keyed(void)
{
    rs(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
    tex(0, T565);
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_NEVER);
    plain();
    tex(0, TKEYED);
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    plain();
}
static void s_clamp(void)
{
    struct vtx v[4] = { at(0, 0, .5f, 1, WHITE, NONE, -1, -1), at(W, 0, .5f, 1, WHITE, NONE, 2, -1),
                        at(0, H, .5f, 1, WHITE, NONE, -1, 2), at(W, H, .5f, 1, WHITE, NONE, 2, 2) };
    tex(0, T565);
    ts(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    draw(D3DPT_TRIANGLESTRIP, v, 4);
}
static void s_perspective(void)
{
    struct vtx v[4] = { at(0, 0, .5f, 1, WHITE, NONE, 0, 0), at(W, 0, .9f, .2f, WHITE, NONE, 2, 0),
                        at(0, H, .5f, 1, WHITE, NONE, 0, 1), at(W, H, .9f, .2f, WHITE, NONE, 2, 1) };
    tex(0, T565);
    draw(D3DPT_TRIANGLESTRIP, v, 4);
}
static void s_mips(void)
{
    tex(0, TMIPS);
    ts(0, D3DTSS_MIPFILTER, D3DTFP_POINT);
    for (int i = 0, x = 0, s = 128; s >= 8; x += s, s /= 2, i++)
        quad((float)x, 0, (float)s, (float)s, .5f, WHITE, WHITE, NONE, NONE);
}
static void s_mips_near(void)           /* a little smaller than each level */
{
    tex(0, TMIPS);
    ts(0, D3DTSS_MIPFILTER, D3DTFP_POINT);
    for (int i = 0, x = 0, s = 54; s >= 6; x += s, s /= 2, i++)
        quad((float)x, 0, (float)s, (float)s, .5f, WHITE, WHITE, NONE, NONE);
}
static void s_z(void)
{
    struct vtx v[4] = { at(0, 0, 0, 1, 0xFFFF0000, NONE, 0, 0), at(W, 0, 1, 1, 0xFFFF0000, NONE, 1, 0),
                        at(0, H, 0, 1, 0xFFFF0000, NONE, 0, 1), at(W, H, 1, 1, 0xFFFF0000, NONE, 1, 1) };
    quad(0, 0, W, H / 2, .25f, 0xFF00FF00, 0xFF00FF00, NONE, NONE);
    quad(0, H / 2, W, H / 2, .75f, 0xFF00FF00, 0xFF00FF00, NONE, NONE);
    draw(D3DPT_TRIANGLESTRIP, v, 4);
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_GREATER);
    rs(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
    quad(20, 20, 200, 90, .6f, 0xFF0000FF, 0xFF0000FF, NONE, NONE);
}
static void s_flat(void) { rs(D3DRENDERSTATE_SHADEMODE, D3DSHADE_FLAT); shaded(); }
static void fan_and_strip(void)
{
    struct vtx f[7] = { at(60, 64, .5f, 1, WHITE, NONE, 0, 0), at(110, 64, .5f, 1, 0xFFFF0000, NONE, 0, 0),
                        at(90, 110, .5f, 1, 0xFF00FF00, NONE, 0, 0), at(40, 116, .5f, 1, 0xFF0000FF, NONE, 0, 0),
                        at(8, 70, .5f, 1, 0xFFFFFF00, NONE, 0, 0), at(30, 12, .5f, 1, 0xFFFF00FF, NONE, 0, 0),
                        at(90, 10, .5f, 1, 0xFF00FFFF, NONE, 0, 0) };
    struct vtx s[7];
    static const DWORD c[7] = { 0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFF00, 0xFFFF00FF, 0xFF00FFFF, WHITE };
    for (int i = 0; i < 7; i++)
        s[i] = at(124 + i * 20.0f, i & 1 ? 110 : 12 + i * 5.0f, .5f, 1, c[i], NONE, 0, 0);
    draw(D3DPT_TRIANGLEFAN, f, 7);
    draw(D3DPT_TRIANGLESTRIP, s, 7);
}
static void s_fan_strip(void) { fan_and_strip(); }
static void s_fan_strip_flat(void) { rs(D3DRENDERSTATE_SHADEMODE, D3DSHADE_FLAT); fan_and_strip(); }
static void s_cull_ccw(void) { rs(D3DRENDERSTATE_CULLMODE, D3DCULL_CCW); fan_and_strip(); }
static void s_cull_cw(void) { rs(D3DRENDERSTATE_CULLMODE, D3DCULL_CW); fan_and_strip(); }
static void s_indexed(void)             /* a mesh, its triangles in changing order, then a strip */
{
    enum { NX = 8, NY = 5 };
    struct vtx v[NX * NY];
    WORD list[(NX - 1) * (NY - 2) * 6], strip[NX * 2];
    int n = 0;
    for (int y = 0; y < NY; y++)
        for (int x = 0; x < NX; x++)
            v[y * NX + x] = at(12 + x * 32.0f + y * 3, 8 + y * 26.0f + (x & 1) * 5, .1f + x * .1f, 1,
                               0xFF000000 | (DWORD)(x * 36) << 16 | (DWORD)(y * 60) << 8 | (DWORD)((x + y) * 20), NONE,
                               x / 4.0f, y / 4.0f);
    for (int y = 0; y < NY - 2; y++)
        for (int x = 0; x < NX - 1; x++) {
            int a = y * NX + x, q[6] = { a, a + 1, a + NX, a + NX, a + 1, a + NX + 1 }, turn = (x + y) % 3;
            for (int i = 0; i < 6; i++)
                list[n++] = (WORD)q[i / 3 * 3 + (i + turn) % 3];
        }
    for (int x = 0; x < NX; x++) {
        strip[x * 2] = (WORD)((NY - 2) * NX + x);
        strip[x * 2 + 1] = (WORD)((NY - 1) * NX + x);
    }
    rs(D3DRENDERSTATE_ZENABLE, TRUE);
    rs(D3DRENDERSTATE_CULLMODE, D3DCULL_CCW);
    tex(0, T565);
    /* Same mesh across the inline / shared packet boundary. The second
     * slice has a nonzero first index and need not be dword-aligned. */
    IDirect3DDevice7_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, FVF, v, NX * NY, list, 21, 0);
    IDirect3DDevice7_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, FVF, v, NX * NY, list + 21, 24, 0);
    IDirect3DDevice7_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, FVF, v, NX * NY, list + 45, (DWORD)n - 45, 0);
    IDirect3DDevice7_DrawIndexedPrimitive(dev, D3DPT_TRIANGLESTRIP, FVF, v, NX * NY, strip, NX * 2, 0);
}
static void s_large_mesh(void)          /* more triangles than go into one packet, and vertices that none takes */
{
    enum { NX = 40, NY = 30, NONE_OF = 5 };
    static struct vtx v[NONE_OF + NX * NY];
    static WORD list[(NX - 1) * (NY - 2) * 6], strip[NX * 2];
    int n = 0;
    for (int i = 0; i < NONE_OF; i++)
        v[i] = at(0, 0, 0, 1, WHITE, NONE, 0, 0);
    for (int y = 0; y < NY; y++)
        for (int x = 0; x < NX; x++)
            v[NONE_OF + y * NX + x] = at(6 + x * 6.0f + (y & 1) * 2, 4 + y * 4.0f, .2f + x * .01f, 1,
                                         0xFF000000 | (DWORD)(x * 6) << 16 | (DWORD)(y * 8) << 8 | (DWORD)((x * y) & 255), NONE,
                                         x / 8.0f, y / 8.0f);
    for (int y = 0; y < NY - 2; y++)
        for (int x = 0; x < NX - 1; x++) {
            const int a = NONE_OF + y * NX + x, q[6] = { a, a + 1, a + NX, a + NX, a + 1, a + NX + 1 };
            for (int i = 0; i < 6; i++)
                list[n++] = (WORD)q[i];
        }
    for (int x = 0; x < NX; x++) {
        strip[x * 2] = (WORD)(NONE_OF + (NY - 2) * NX + x);
        strip[x * 2 + 1] = (WORD)(NONE_OF + (NY - 1) * NX + x);
    }
    rs(D3DRENDERSTATE_ZENABLE, TRUE);
    rs(D3DRENDERSTATE_CULLMODE, D3DCULL_CCW);
    tex(0, T565);
    IDirect3DDevice7_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, FVF, v, NONE_OF + NX * NY, list, (DWORD)n, 0);
    IDirect3DDevice7_DrawIndexedPrimitive(dev, D3DPT_TRIANGLESTRIP, FVF, v, NONE_OF + NX * NY, strip, NX * 2, 0);
}
static void s_wire(void) { rs(D3DRENDERSTATE_FILLMODE, D3DFILL_WIREFRAME); fan_and_strip(); }
static void s_lines(void)
{
    struct vtx v[32];
    for (int i = 0; i < 32; i += 2) {
        v[i] = at(128, 64, .5f, 1, WHITE, NONE, 0, 0);
        v[i + 1] = at(i < 16 ? i * 16.0f + 4 : (i - 16) * 16.0f + 4, i < 16 ? 4 : 124, .5f, 1, 0xFFFF8000, NONE, 0, 0);
    }
    draw(D3DPT_LINELIST, v, 32);
}
static void s_points(void)
{
    struct vtx v[60];
    for (int i = 0; i < 60; i++)
        v[i] = at(i * 4.0f + 3, i * 2.0f + 3, .5f, 1, WHITE - (DWORD)i * 1000, NONE, 0, 0);
    draw(D3DPT_POINTLIST, v, 60);
}
static void s_viewport(void)            /* triangles that reach far out of it */
{
    D3DVIEWPORT7 small = { 40, 20, 150, 80, 0, 1 }, whole = { 0, 0, W, H, 0, 1 };
    struct vtx v[3] = { at(-900, -300, .5f, 1, 0xFFFF0000, NONE, 0, 0), at(1100, 60, .5f, 1, 0xFF00FF00, NONE, 0, 0),
                        at(60, 700, .5f, 1, 0xFF0000FF, NONE, 0, 0) };
    /* The textured quads belong behind the triangle. Changing the viewport
     * and the stage together must expand the clip; changing just the stage
     * must keep it. A missed update leaves a hole or a textured border. */
    D3DVIEWPORT7 inner = { 80, 40, 64, 32, 0, 1 };
    IDirect3DDevice7_SetViewport(dev, &inner);
    tex(0, T565);
    quad(0, 0, W, H, .75f, WHITE, WHITE, NONE, NONE);
    IDirect3DDevice7_SetViewport(dev, &small);
    tex(0, -1);
    draw(D3DPT_TRIANGLELIST, v, 3);
    tex(0, T565);
    quad(0, 0, W, H, .75f, WHITE, WHITE, NONE, NONE);
    IDirect3DDevice7_SetViewport(dev, &whole);
}
static void s_affine(void) { rs(D3DRENDERSTATE_TEXTUREPERSPECTIVE, FALSE); tex(0, T565); plain(); }
static void s_after_blit(void)          /* states must come back after the 2D engine */
{
    RECT r = { 8, 8, 100, 60 };
    DDBLTFX fx;
    ZeroMemory(&fx, sizeof fx);
    fx.dwSize = sizeof fx;
    fx.dwFillColor = 0xF81F;
    tex(0, T565);
    quad(0, 0, W, H / 2, .5f, WHITE, WHITE, NONE, NONE);
    IDirect3DDevice7_EndScene(dev);
    IDirectDrawSurface7_Blt(on->rt, &r, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    IDirect3DDevice7_BeginScene(dev);
    quad(0, H / 2, W, H / 2, .5f, WHITE, WHITE, NONE, NONE);
}

/* every operation of a texture stage, each in a tile */
static void tiles(BOOL alpha)
{
    for (int o = D3DTOP_SELECTARG1; o <= D3DTOP_DOTPRODUCT3; o++) {
        int n = o - D3DTOP_SELECTARG1;
        if (o == D3DTOP_PREMODULATE || o == D3DTOP_BUMPENVMAP || o == D3DTOP_BUMPENVMAPLUMINANCE ||
            (alpha && o >= D3DTOP_MODULATEALPHA_ADDCOLOR))
            continue;
        op(0, alpha ? D3DTOP_SELECTARG2 : (DWORD)o, alpha ? (DWORD)o : D3DTOP_SELECTARG1);
        quad((float)(n % 8 * 32), (float)(n / 8 * 32), 32, 32, .5f, 0xFFE04020, 0x4020A0F0, NONE, NONE);
    }
}
static void s_all_operations(void) { tex(0, T8888); rs(D3DRENDERSTATE_TEXTUREFACTOR, 0x60FFFFFF); tiles(FALSE); }
static void s_all_operations_4444(void) { ts(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE | D3DTA_COMPLEMENT); tex(0, T4444); tiles(FALSE); }
static void s_all_alpha_operations(void) { tex(0, T8888); rs(D3DRENDERSTATE_TEXTUREFACTOR, 0x60FFFFFF); alpha_blend(); tiles(TRUE); }
static void s_replicate(void) { tex(0, T4444); ts(0, D3DTSS_COLORARG1, D3DTA_TEXTURE | D3DTA_ALPHAREPLICATE); shaded(); }
static void s_specular_argument(void)
{
    tex(0, T565);
    rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    ts(0, D3DTSS_COLORARG2, D3DTA_SPECULAR);
    quad(0, 0, W, H, .5f, WHITE, WHITE, 0xFFC04020, 0xFF20FF80);
}
static void s_two_add_signed(void) { tex(0, T565); tex(1, TLIGHT); op(1, D3DTOP_ADDSIGNED, D3DTOP_SELECTARG2); ts(1, D3DTSS_TEXCOORDINDEX, 1); shaded(); }
/* the software device has two textures: there the third is a second pass */
static void s_three_stages(void)
{
    tex(0, T565); tex(1, TLIGHT);
    op(1, D3DTOP_MODULATE, D3DTOP_SELECTARG2);
    ts(1, D3DTSS_TEXCOORDINDEX, 1);
    if (on == &hw) {
        tex(2, T8888);
        op(2, D3DTOP_ADD, D3DTOP_SELECTARG2);
        shaded();
        return;
    }
    shaded();
    tex(0, T8888); tex(1, -1);
    op(0, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1); op(1, D3DTOP_DISABLE, D3DTOP_DISABLE);
    blend(D3DBLEND_ONE, D3DBLEND_ONE);
    shaded();
}
static void s_stage_without_texture(void)
{
    tex(0, T565);
    rs(D3DRENDERSTATE_TEXTUREFACTOR, 0xFF404040);
    op(1, D3DTOP_ADD, D3DTOP_SELECTARG2);
    ts(1, D3DTSS_COLORARG1, D3DTA_TFACTOR);
    ts(1, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
    shaded();
}
static void outside(DWORD u, DWORD v)
{
    struct vtx q[4] = { at(0, 0, .5f, 1, WHITE, NONE, -1.5f, -1.5f), at(W, 0, .5f, 1, WHITE, NONE, 2.5f, -1.5f),
                        at(0, H, .5f, 1, WHITE, NONE, -1.5f, 2.5f), at(W, H, .5f, 1, WHITE, NONE, 2.5f, 2.5f) };
    tex(0, T565);
    ts(0, D3DTSS_ADDRESSU, u);
    ts(0, D3DTSS_ADDRESSV, v);
    ts(0, D3DTSS_BORDERCOLOR, 0xFFFF00FF);
    draw(D3DPT_TRIANGLESTRIP, q, 4);
}
static void s_mirror(void) { outside(D3DTADDRESS_MIRROR, D3DTADDRESS_MIRROR); }
static void s_border(void) { outside(D3DTADDRESS_BORDER, D3DTADDRESS_BORDER); }
static void s_lod_bias(void)
{
    union { float f; DWORD d; } bias = { 1 };
    ts(0, D3DTSS_MIPMAPLODBIAS, bias.d);
    s_mips();
}
static void s_linear(void)
{
    tex(0, T565);
    plain();
    ts(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
    ts(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
    plain();                 /* same surface and levels, different filter */
}
static void s_trilinear(void)
{
    ts(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
    ts(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
    tex(0, TMIPS);
    ts(0, D3DTSS_MIPFILTER, D3DTFP_LINEAR);
    for (int i = 0, x = 0, s = 100; s >= 8; x += s, s = s * 5 / 8, i++)
        quad((float)x, 0, (float)s, (float)s, .5f, WHITE, WHITE, NONE, NONE);
}
static void s_wide(void) { tex(0, TWIDE); plain(); }
/* pressed together eight times from top to bottom: the stripes must stay.
 * The software device knows no such filter and draws the largest level. */
static void s_anisotropic(void)
{
    tex(0, TSTRIPES);
    if (on == &hw) {
        ts(0, D3DTSS_MINFILTER, D3DTFN_ANISOTROPIC);
        ts(0, D3DTSS_MAXANISOTROPY, 16);
        ts(0, D3DTSS_MIPFILTER, D3DTFP_POINT);
    }
    for (int y = 0; y < H; y += 8)
        quad(0, (float)y, 64, 8, .5f, WHITE, WHITE, NONE, NONE);
}
/* signs on a slanted wall, cut into other triangles than the wall */
static void s_zbias(void)
{
    const struct vtx wall[4] = { at(0, 0, .1f, 1, 0xFF4060A0, NONE, 0, 0), at(W, 0, .7f, 1, 0xFF4060A0, NONE, 0, 0),
                                 at(0, H, .3f, 1, 0xFF4060A0, NONE, 0, 0), at(W, H, .9f, 1, 0xFF4060A0, NONE, 0, 0) };
    draw(D3DPT_TRIANGLESTRIP, wall, 4);
    rs(D3DRENDERSTATE_ZFUNC, on == &hw ? D3DCMP_LESS : D3DCMP_ALWAYS);
    rs(D3DRENDERSTATE_ZBIAS, 2);
    for (int i = 0; i < 6; i++) {
        const float x = 10 + 40 * (float)i, y = 20 + 10 * (float)(i & 1);
#define ON_WALL(px, py) at(px, py, .1f + .6f * (px) / W + .2f * (py) / H, 1, 0xFFFFC020, NONE, 0, 0)
        const struct vtx sign[3] = { ON_WALL(x, y), ON_WALL(x + 33, y + 7), ON_WALL(x + 5, y + 71) };
        draw(D3DPT_TRIANGLELIST, sign, 3);
    }
}
/* Depth by W. The planes cross where their W are equal; by Z the last one
 * would lie before all. Then a depth in between is cleared to. */
static void by_w(float far_w)
{
    const float n = 1, q = far_w / (far_w - n);
    D3DMATRIX m;
    ZeroMemory(&m, sizeof m);
    m._11 = m._22 = m._34 = 1;
    m._33 = q;
    m._43 = -q * n;
    IDirect3DDevice7_SetTransform(dev, D3DTRANSFORMSTATE_PROJECTION, &m);
    rs(D3DRENDERSTATE_ZENABLE, D3DZB_USEW);
    for (int i = 0; i < 3; i++) {
        static const DWORD c[3] = { 0xFFC04020, 0xFF40C020, 0xFF2040C0 };
        const float l = far_w * (i ? i == 1 ? .1f : .4f : .7f), r = far_w * (i ? i == 1 ? .9f : .3f : .05f), z = .6f - .2f * (float)i;
        const struct vtx p[4] = { at(0, 0, z, 1 / l, c[i], NONE, 0, 0), at(W, 0, z, 1 / r, c[i], NONE, 0, 0),
                                  at(0, H, z, 1 / l, c[i], NONE, 0, 0), at(W, H, z, 1 / r, c[i], NONE, 0, 0) };
        draw(D3DPT_TRIANGLESTRIP, p, 4);
    }
    {
        D3DRECT lower = { { 0 }, { H / 2 }, { W }, { H } };
        const struct vtx p[4] = { at(0, H / 2, .5f, 1 / (far_w * .3f), 0xFFE0E040, NONE, 0, 0), at(W, H / 2, .5f, 1 / (far_w * .7f), 0xFFE0E040, NONE, 0, 0),
                                  at(0, H, .5f, 1 / (far_w * .3f), 0xFFE0E040, NONE, 0, 0), at(W, H, .5f, 1 / (far_w * .7f), 0xFFE0E040, NONE, 0, 0) };
        IDirect3DDevice7_Clear(dev, 1, &lower, D3DCLEAR_ZBUFFER, 0, .5f, 0);
        draw(D3DPT_TRIANGLESTRIP, p, 4);
    }
}
static void s_w_near(void) { by_w(50); }
static void s_w_far(void) { by_w(20000); }

/* a picture drawn into a texture with 4 bits of alpha, then shown */
static void s_into_4444(void)
{
    if (on == &hw) {
        D3DVIEWPORT7 small = { 0, 0, 128, 64, 0, 1 }, all = { 0, 0, W, H, 0, 1 };
        rs(D3DRENDERSTATE_ZENABLE, FALSE);
        if (FAILED(IDirect3DDevice7_SetRenderTarget(dev, on->drawn, 0)))
            return;
        IDirect3DDevice7_SetViewport(dev, &small);
        IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0x80FF8040, 1, 0);
        quad(32, 0, 64, 64, .5f, 0xFF2040FF, 0xFF2040FF, NONE, NONE);
        IDirect3DDevice7_SetRenderTarget(dev, on->rt, 0);
        IDirect3DDevice7_SetViewport(dev, &all);
        rs(D3DRENDERSTATE_ZENABLE, TRUE);
        alpha_blend();
        IDirect3DDevice7_SetTexture(dev, 0, on->drawn);
        plain();
    } else {
        alpha_blend();
        quad(0, 0, W, H, .5f, 0x88FF8844, 0x88FF8844, NONE, NONE);
        quad(64, 0, 128, H, .5f, 0xFF2244FF, 0xFF2244FF, NONE, NONE);
    }
}
/* the largest level beside squares of the smaller ones */
static void compressed(int kind)
{
    tex(0, kind);
    alpha_blend();
    op(0, D3DTOP_SELECTARG1, D3DTOP_SELECTARG1);
    quad(0, 0, 128, 128, .5f, WHITE, WHITE, NONE, NONE);
    ts(0, D3DTSS_MIPFILTER, D3DTFP_POINT);
    for (int i = 1, x = 128; i < (kind >= TYUY2 ? 6 : 7); x += 64 >> i, i++)     /* video has pairs of texels */
        for (int y = 0; y < H; y += 64 >> i)
            quad((float)x, (float)y, (float)(64 >> i), (float)(64 >> i), .5f, WHITE, WHITE, NONE, NONE);
}
static void s_dxt1(void) { compressed(TDXT1); }
static void s_dxt3(void) { compressed(TDXT3); }
static void s_dxt5(void) { compressed(TDXT5); }
static void s_yuy2(void) { compressed(TYUY2); }
static void s_uyvy(void) { compressed(TUYVY); }
/* a size that is no power of 2, also beyond its edges and filtered */
static void s_odd_size(void)
{
    const float kx = on == &hw ? 1 : ODD_W / 128.0f, ky = on == &hw ? 1 : ODD_H / 64.0f;
    tex(0, TODD);
    ts(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    ts(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    for (int i = 0; i < 2; i++) {
        const float x = i * 128.0f, a = i ? .1f : -.1f, b = i ? .8f : 1.1f;
        struct vtx v[4] = { at(x, 0, .5f, 1, WHITE, NONE, a * kx, a * ky), at(x + 128, 0, .5f, 1, WHITE, NONE, b * kx, a * ky),
                            at(x, H, .5f, 1, WHITE, NONE, a * kx, b * ky), at(x + 128, H, .5f, 1, WHITE, NONE, b * kx, b * ky) };
        ts(0, D3DTSS_MAGFILTER, i ? D3DTFG_LINEAR : D3DTFG_POINT);
        ts(0, D3DTSS_MINFILTER, i ? D3DTFN_LINEAR : D3DTFN_POINT);
        draw(D3DPT_TRIANGLESTRIP, v, 4);
    }
}
/* The driver fogs by the depth of the vertices, as the software device of
 * win98rw does; pixel by pixel it would only be the same where the depth
 * does not change. */
static void deep_fog(DWORD mode, float start, float end, float density)
{
    union { float f; DWORD d; } a = { start }, b = { end }, k = { density };
    fog();
    rs(D3DRENDERSTATE_FOGTABLEMODE, mode);
    rs(D3DRENDERSTATE_FOGTABLESTART, a.d);
    rs(D3DRENDERSTATE_FOGTABLEEND, b.d);
    rs(D3DRENDERSTATE_FOGTABLEDENSITY, k.d);
    for (int i = 0; i < 8; i++)
        quad((float)i * 32, 0, 32, H, i / 8.0f, 0xFFFF4020, 0xFF20C0FF, NONE, NONE);
}
static void s_table_linear(void) { deep_fog(D3DFOG_LINEAR, .2f, .8f, 1); }
static void s_table_exp(void) { tex(0, T565); deep_fog(D3DFOG_EXP, 0, 1, 2); }
static void s_table_exp2(void) { deep_fog(D3DFOG_EXP2, 0, 1, 2); }
static void s_table_blend(void) { alpha_blend(); deep_fog(D3DFOG_LINEAR, 0, 1, 1); }
static void s_stencil(void)             /* a mask of two overlapping tiles, then what lies in it */
{
    if (!deep)
        return;
    rs(D3DRENDERSTATE_STENCILENABLE, TRUE);
    rs(D3DRENDERSTATE_STENCILFUNC, D3DCMP_ALWAYS);
    rs(D3DRENDERSTATE_STENCILPASS, D3DSTENCILOP_INCRSAT);
    rs(D3DRENDERSTATE_STENCILZFAIL, D3DSTENCILOP_INVERT);
    quad(20, 10, 120, 80, .5f, 0xFF800000, 0xFF800000, NONE, NONE);
    quad(80, 40, 120, 80, .7f, 0xFF008000, 0xFF008000, NONE, NONE);
    rs(D3DRENDERSTATE_ZENABLE, FALSE);
    rs(D3DRENDERSTATE_STENCILPASS, D3DSTENCILOP_ZERO);
    rs(D3DRENDERSTATE_STENCILWRITEMASK, 0xF0);
    rs(D3DRENDERSTATE_STENCILFUNC, D3DCMP_EQUAL);
    rs(D3DRENDERSTATE_STENCILREF, 1);
    quad(0, 0, W, 64, .5f, WHITE, WHITE, NONE, NONE);
    rs(D3DRENDERSTATE_STENCILFUNC, D3DCMP_LESS);        /* 1 < what is there */
    quad(0, 0, W, H, .5f, 0xFFFFFF00, 0xFFFFFF00, NONE, NONE);
}

/* One or two states or textures change before each square, in an order that
 * looks like chance: what a driver forgets to send shows as a wrong square. */
static void changes(DWORD seed)
{
    static const BYTE some[] = { T565, T1555, T4444, T8888, TLIGHT, T565 };
    static const BYTE from[4] = { D3DBLEND_SRCALPHA, D3DBLEND_ONE, D3DBLEND_ZERO, D3DBLEND_DESTCOLOR },
                      to[4] = { D3DBLEND_INVSRCALPHA, D3DBLEND_ONE, D3DBLEND_SRCCOLOR, D3DBLEND_ZERO };
    static const BYTE compare[4] = { D3DCMP_LESSEQUAL, D3DCMP_ALWAYS, D3DCMP_GREATER, D3DCMP_LESS };
    tex(0, T565);
    tex(1, TLIGHT);
    ts(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    ts(1, D3DTSS_COLORARG2, D3DTA_CURRENT);
    ts(1, D3DTSS_TEXCOORDINDEX, 0);
    for (int y = 0; y + 24 <= H; y += 12)
        for (int x = 0; x + 24 <= W; x += 12) {
            for (int k = 0; k < 2; k++) {
                DWORD r;
                seed = seed * 1103515245 + 12345;
                r = seed >> 20 & 15;
                switch (seed >> 16 & 15) {
                case 0: case 1: case 2: tex(0, some[r % 6]); break;
                case 3: tex(1, r & 1 ? TLIGHT : T4444); break;
                case 4: ts(1, D3DTSS_COLOROP, r & 1 ? D3DTOP_MODULATE : D3DTOP_DISABLE); break;
                case 5: case 6: rs(D3DRENDERSTATE_ALPHABLENDENABLE, r & 1); break;
                case 7: case 8: rs(D3DRENDERSTATE_SRCBLEND, from[r & 3]); rs(D3DRENDERSTATE_DESTBLEND, to[r & 3]); break;
                case 9: rs(D3DRENDERSTATE_ZFUNC, compare[r & 3]); break;
                case 10: rs(D3DRENDERSTATE_ZWRITEENABLE, r & 1); break;
                case 11: rs(D3DRENDERSTATE_ALPHATESTENABLE, r & 1); break;
                case 12: rs(D3DRENDERSTATE_ALPHAREF, 40 + r * 8); rs(D3DRENDERSTATE_ALPHAFUNC, r & 1 ? D3DCMP_GREATER : D3DCMP_LESSEQUAL); break;
                case 13: rs(D3DRENDERSTATE_CULLMODE, r % 6 == 0 ? D3DCULL_CW : r & 1 ? D3DCULL_NONE : D3DCULL_CCW); break;
                case 14: rs(D3DRENDERSTATE_ZENABLE, r % 4 != 0); break;
                default: ts(0, D3DTSS_COLOROP, r & 1 ? D3DTOP_MODULATE : D3DTOP_SELECTARG1); break;
                }
            }
            const float z = .1f + .8f * (float)(seed >> 24 & 7) / 8, u = .08f, w = .94f;      /* no texel ends in the middle of a pixel */
            const struct vtx v[4] = { at((float)x, (float)y, z, 1, 0xE0FFC080, NONE, u, u), at((float)x + 24, (float)y, z, 1, 0xE0FFFFFF, NONE, w, u),
                                      at((float)x, (float)y + 24, z, 1, 0xE0FFC080, NONE, u, w), at((float)x + 24, (float)y + 24, z, 1, 0xE0FFFFFF, NONE, w, w) };
            draw(D3DPT_TRIANGLESTRIP, v, 4);
        }
}
/* More surfaces than the driver could once tell apart: each level of a chain
 * is one. Those that came first are drawn after the last has come. */
#define SURFACES 9600
static HRESULT many(IDirectDrawSurface7 **t, int n)
{
    for (int i = 0; i < n; i++) {
        DDSURFACEDESC2 d;
        TRY(surface(DDSCAPS_TEXTURE | (on == &hw ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY), 0, 8, 8, &formats[T565], 4, &t[i]));
        ZeroMemory(&d, sizeof d);
        d.dwSize = sizeof d;
        TRY(IDirectDrawSurface7_Lock(t[i], NULL, &d, DDLOCK_WAIT, NULL));
        for (DWORD y = 0; y < 8; y++)
            for (DWORD x = 0; x < 8; x++)
                ((WORD *)((BYTE *)d.lpSurface + (LONG)y * d.lPitch))[x] = (WORD)(i * 40503 + (int)(x / 4 + y / 4) * 0x4208);
        TRY(IDirectDrawSurface7_Unlock(t[i], NULL));
    }
    return S_OK;
}
static void s_surfaces(void)
{
    static IDirectDrawSurface7 *t[SURFACES / 4];
    ZeroMemory(t, sizeof t);
    const int n = on == &hw ? SURFACES / 4 : 512;
    many(t, n);
    for (int i = 0; i < n + 512; i++) {         /* win98rw tells the driver of a texture when it is drawn */
        const int k = i < n ? i : i - n;
        IDirect3DDevice7_SetTexture(dev, 0, t[k]);
        quad((float)(k % 32 * 8), (float)(k / 32 % 16 * 8), 8, 8, .5f, WHITE, WHITE, NONE, NONE);
    }
    tex(0, -1);
    for (int i = 0; i < SURFACES / 4; i++)
        if (t[i])
            IDirectDrawSurface7_Release(t[i]);
}
static void s_changes(void) { changes(1); }
static void s_more_changes(void) { changes(77); }

static const struct { const char *name; void (*draw)(void); int off; } scenes[] = {
#define S(f, off) { #f, f, off }
    S(s_shaded, 10), S(s_565, 16), S(s_1555, 18), S(s_4444, 22), S(s_8888, 18), S(s_replace, 22), S(s_replace_da, 18),
    S(s_diffuse_ta, 22), S(s_mod2x, 18), S(s_add, 16), S(s_decal, 22), S(s_factor, 16), S(s_complement, 16), S(s_atest, 18),
    S(s_atest_modulated, 18), S(s_specular, 18), S(s_fog, 14), S(s_fog_texture, 18), S(s_fog_blend, 24),
    S(s_fog_blend_replace, 24), S(s_fog_specular_blend, 24), S(s_blend_one_one, 18), S(s_blend_lightmap, 18),
    S(s_blend_destcolor, 18), S(s_two_modulate, 34), S(s_two_modulate_replace, 34), S(s_two_own_uv, 34), S(s_two_add, 24),
    S(s_two_add_replace, 24), S(s_two_blend, 24), S(s_keyed, 16), S(s_clamp, 16), S(s_perspective, 16), S(s_mips, 16),
    S(s_mips_near, 16),
    S(s_second_only, 22), S(s_second_modulate, 22), S(s_second_add, 22), S(s_second_decal, 22), S(s_second_diffuse, 16),
    S(s_second_keeps, 16), S(s_second_own_uv, 22), S(s_add_factor, 16), S(s_add_complement, 16), S(s_mod2x_factor, 18),
    S(s_z, 10), S(s_flat, 10), S(s_fan_strip, 14), S(s_fan_strip_flat, 10), S(s_cull_ccw, 14), S(s_cull_cw, 14),
    S(s_small, 14), S(s_two_small, 20),
    S(s_indexed, 14),
    S(s_all_operations, 20), S(s_all_operations_4444, 22), S(s_all_alpha_operations, 24), S(s_replicate, 22),
    S(s_specular_argument, 18), S(s_two_add_signed, 24), S(s_three_stages, 30), S(s_stage_without_texture, 18),
    S(s_mirror, 16), S(s_border, 16), S(s_lod_bias, 16), S(s_linear, 18), S(s_trilinear, 24), S(s_stencil, 10),
    S(s_table_linear, 18), S(s_table_exp, 18), S(s_table_exp2, 18), S(s_table_blend, 24),
    S(s_wire, 40), S(s_lines, 40), S(s_points, 14), S(s_viewport, 14), S(s_affine, 16),
    S(s_wide, 16), S(s_anisotropic, 16), S(s_zbias, 10), S(s_into_4444, 18),
    S(s_dxt1, 18), S(s_dxt3, 18), S(s_dxt5, 18), S(s_yuy2, 18), S(s_uyvy, 18), S(s_changes, 34), S(s_more_changes, 34), S(s_odd_size, 18), S(s_surfaces, 10), S(s_after_blit, 16),
    S(s_w_near, 10), S(s_w_far, 10), S(s_large_mesh, 14),
};

static void defaults(void)
{
    static const DWORD r[][2] = {
        { D3DRENDERSTATE_LIGHTING, FALSE }, { D3DRENDERSTATE_CULLMODE, D3DCULL_NONE }, { D3DRENDERSTATE_ZENABLE, TRUE },
        { D3DRENDERSTATE_ZWRITEENABLE, TRUE }, { D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL },
        { D3DRENDERSTATE_ALPHABLENDENABLE, FALSE }, { D3DRENDERSTATE_ALPHATESTENABLE, FALSE },
        { D3DRENDERSTATE_FOGENABLE, FALSE }, { D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE }, { D3DRENDERSTATE_SPECULARENABLE, FALSE }, { D3DRENDERSTATE_COLORKEYENABLE, FALSE },
        { D3DRENDERSTATE_DITHERENABLE, FALSE }, { D3DRENDERSTATE_ZBIAS, 0 }, { D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD },
        { D3DRENDERSTATE_FILLMODE, D3DFILL_SOLID }, { D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE },
        { D3DRENDERSTATE_STENCILENABLE, FALSE }, { D3DRENDERSTATE_STENCILREF, 0 }, { D3DRENDERSTATE_STENCILWRITEMASK, 0xFFFFFFFF },
        { D3DRENDERSTATE_STENCILFAIL, D3DSTENCILOP_KEEP }, { D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFFFFFF },
    };
    for (DWORD i = 0; i < sizeof r / sizeof *r; i++)
        rs(r[i][0], r[i][1]);
    for (DWORD n = 0; n < 3; n++) {
        tex(n, -1);
        op(n, n ? D3DTOP_DISABLE : D3DTOP_MODULATE, n ? D3DTOP_DISABLE : D3DTOP_SELECTARG1);
        ts(n, D3DTSS_COLORARG1, D3DTA_TEXTURE); ts(n, D3DTSS_COLORARG2, D3DTA_CURRENT);
        ts(n, D3DTSS_ALPHAARG1, D3DTA_TEXTURE); ts(n, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
        ts(n, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
        /* Windows 98 SE does not take that for these two */
        ts(n, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP); ts(n, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
        ts(n, D3DTSS_TEXCOORDINDEX, 0);
        ts(n, D3DTSS_MAGFILTER, D3DTFG_POINT); ts(n, D3DTSS_MINFILTER, D3DTFN_POINT); ts(n, D3DTSS_MIPFILTER, D3DTFP_NONE);
        ts(n, D3DTSS_MIPMAPLODBIAS, 0); ts(n, D3DTSS_MAXANISOTROPY, 1);
    }
}

static WORD picture[2][H][W];

static HRESULT render(struct dev *v, int s, WORD (*out)[W])
{
    DDSURFACEDESC2 d;
    dev = v->d;
    on = v;
    defaults();
    TRY(IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | (deep ? D3DCLEAR_STENCIL : 0), 0x406080, 1, 0));
    TRY(IDirect3DDevice7_BeginScene(dev));
    scenes[s].draw();
    TRY(IDirect3DDevice7_EndScene(dev));
    ZeroMemory(&d, sizeof d);
    d.dwSize = sizeof d;
    TRY(IDirectDrawSurface7_Lock(v->rt, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL));
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const BYTE *p = (BYTE *)d.lpSurface + y * d.lPitch;
            DWORD c = true_color ? ((const DWORD *)p)[x] : 0;
            out[y][x] = true_color ? (WORD)((c >> 8 & 0xF800) | (c >> 5 & 0x7E0) | (c >> 3 & 0x1F)) : ((const WORD *)p)[x];
        }
    return IDirectDrawSurface7_Unlock(v->rt, NULL);
}

#ifndef XPD3D
static int distance(WORD a, WORD b)
{
    int r = ((a >> 11) - (b >> 11)) * 8, g = ((a >> 5 & 63) - (b >> 5 & 63)) * 4, l = ((a & 31) - (b & 31)) * 8;
    r = r < 0 ? -r : r;
    g = g < 0 ? -g : g;
    l = l < 0 ? -l : l;
    return r > g ? r > l ? r : l : g > l ? g : l;
}
#endif

static DWORD sum(void)                  /* of the driver's picture, to compare systems and drivers */
{
    DWORD c = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            c = c * 31 + picture[0][y][x];
    return c;
}

#ifdef XPD3D
/* No device to compare with: the sums of the pictures are to be those that
 * the same scenes have on Windows 98 (ci/xptest.py). */
static HRESULT run(void)
{
    const int scenes_in_all = (int)(sizeof scenes / sizeof *scenes);
    static DWORD drawn[sizeof scenes / sizeof *scenes];
    const char *wrong;
    DWORD first;
    TRY(open_dev(&hw, &IID_IDirect3DHALDevice, DDSCAPS_VIDEOMEMORY));
    for (int s = 0; s < scenes_in_all; s++) {
        TRY(render(&hw, s, picture[0]));
        drawn[s] = sum();
        say("D3DTEST: ok %s: drawn, sum %08lx", scenes[s].name + 2, drawn[s]);
    }
    /* once more: the kernel's own messages can break a line */
    for (int s = 0; s < scenes_in_all; s++)
        say("D3DTEST: ok %s: again, sum %08lx", scenes[s].name + 2, drawn[s]);
    TRY(render(&hw, 1, picture[0]));
    first = sum();
    wrong = x_buffers();
    if (!wrong)
        wrong = x_palettes();
    if (!wrong)
        wrong = x_depth_fill();
    if (!wrong)
        wrong = x_gdi();
    if (!wrong)
        wrong = x_bad_calls();
    TRY(render(&hw, 1, picture[0]));
    if (!wrong && sum() != first)
        wrong = "the next picture is another one";
    if (wrong)
        say("D3DTEST: FAIL %s", wrong);
    say("D3DTEST: %s, %d scenes drawn", wrong ? "FAIL" : "PASS", scenes_in_all);
    return S_OK;
}
#else
/* Stream across packet and ring boundaries, then overwrite an unaligned
 * rectangle through the CPU path. Check every texel, including the border. */
static HRESULT upload_test(void)
{
    IDirectDrawSurface7 *src, *dst;
    RECT r = { 3, 5, 249, 239 };
    POINT at = { 7, 11 };
    TRY(surface(DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 0, 256, 256, &formats[T565], 1, &src));
    TRY(surface(DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY, 0, 256, 256, &formats[T565], 1, &dst));
    for (int pass = 0; pass < 3; pass++) {
        DDSURFACEDESC2 d = { .dwSize = sizeof d };
        TRY(IDirectDrawSurface7_Lock(src, NULL, &d, DDLOCK_WAIT | DDLOCK_WRITEONLY, NULL));
        for (int y = 0; y < 256; y++) {
            WORD *p = (WORD *)((BYTE *)d.lpSurface + y * d.lPitch);
            for (int x = 0; x < 256; x++)
                p[x] = (WORD)((y * 256 + x) ^ (pass * 0x5555));
        }
        TRY(IDirectDrawSurface7_Unlock(src, NULL));
        TRY(IDirect3DDevice7_Load(hw.d, dst, NULL, src, NULL, 0));
        TRY(IDirect3DDevice7_Load(hw.d, dst, &at, src, &r, 0));
        TRY(IDirectDrawSurface7_Lock(dst, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL));
        int bad = 0;
        for (int y = 0; y < 256; y++) {
            const WORD *p = (const WORD *)((BYTE *)d.lpSurface + y * d.lPitch);
            for (int x = 0; x < 256; x++) {
                int i = y * 256 + x;
                if (x >= at.x && x < at.x + r.right - r.left && y >= at.y && y < at.y + r.bottom - r.top)
                    i = (y - at.y + r.top) * 256 + x - at.x + r.left;
                bad += p[x] != (WORD)(i ^ (pass * 0x5555));
            }
        }
        TRY(IDirectDrawSurface7_Unlock(dst, NULL));
        if (bad) {
            say("D3DTEST: FAIL texture upload, pass %d: %d wrong texels", pass, bad);
            return E_FAIL;
        }
    }
    IDirectDrawSurface7_Release(dst);
    IDirectDrawSurface7_Release(src);
    say("D3DTEST: full and partial texture uploads OK");
    return S_OK;
}

static HRESULT run(void)
{
    int failed = 0;
    TRY(open_dev(&hw, &IID_IDirect3DHALDevice, DDSCAPS_VIDEOMEMORY));
    TRY(upload_test());
    TRY(open_dev(&sw, &IID_IDirect3DRGBDevice, DDSCAPS_SYSTEMMEMORY));
    for (int s = 0; s < (int)(sizeof scenes / sizeof *scenes); s++) {
        int bad = 0, most = 0, shown = 0, limit = scenes[s].draw == s_perspective ? W * H / 20 : W * H / 50;
        TRY(render(&hw, s, picture[0]));
        TRY(render(&sw, s, picture[1]));
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                int d = distance(picture[0][y][x], picture[1][y][x]);
                most = d > most ? d : most;
                if (d <= scenes[s].off)
                    continue;
                if (verbose && shown++ < 4)
                    say("D3DTEST:   %d,%d: %04x, should be %04x", x, y, picture[0][y][x], picture[1][y][x]);
                bad++;
            }
        failed += bad > limit;
        say("D3DTEST: %s %s: %d pixels off, by up to %d, sum %08lx", bad > limit ? "FAIL" : "ok", scenes[s].name + 2, bad, most, sum());
    }
    say("D3DTEST: %s, %d of %d scenes failed", failed ? "FAIL" : "PASS", failed, (int)(sizeof scenes / sizeof *scenes));
    return S_OK;
}
#endif

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA c;
    HRESULT (WINAPI *create)(GUID *, void **, REFIID, IUnknown *);
    HRESULT hr;
    HWND w;
    for (; *cmd; cmd++)
        if (cmd[0] == '/' && cmd[1]) {
            char o = (char)(cmd[1] | 32);
            if (o == 'v')
                verbose = 1;
            else if (o == 'd')
                deep = 1;
            else if (o == 't')
                true_color = 1;
            else
                agp = o;
        }
    log_file = CreateFileA("C:\\D3DTEST.LOG", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    ZeroMemory(&c, sizeof c);
    c.lpfnWndProc = DefWindowProcA;
    c.hInstance = inst;
    c.lpszClassName = "D3DTEST";
    RegisterClassA(&c);
    w = CreateWindowExA(WS_EX_TOPMOST, "D3DTEST", "D3DTEST", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, NULL, NULL, inst, NULL);
#ifdef XPD3D
    create = x_create;
#else
    create = (void *)GetProcAddress(LoadLibraryA("DDRAW.DLL"), "DirectDrawCreateEx");
#endif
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
        say("D3DTEST: FAIL, error %lx", hr);
    if (dd) {
        IDirectDraw7_RestoreDisplayMode(dd);
        (void)IDirectDraw7_SetCooperativeLevel(dd, NULL, DDSCL_NORMAL);
    }
    return FAILED(hr);
}
