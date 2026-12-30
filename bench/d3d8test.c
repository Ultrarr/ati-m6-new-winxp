/* D3D8TEST.EXE - does Direct3D 8 draw what it should through the driver?
 * What D3DTEST cannot reach: vertex and index buffers, clipping by the
 * runtime, the colour write mask, operations with three arguments. Each
 * scene draws one colour; its pixels must have it, within the depth of the
 * screen. A scene whose capability the driver does not declare is left out.
 *
 *   D3D8TEST [/16 | /32]        one depth alone
 *
 * Results go to C:\D3D8TEST.LOG and to port E9 (the emulators' debug port).
 * SPDX-License-Identifier: MIT */
#define COBJMACROS
#include <windows.h>
#include <d3d8.h>
#include <stdarg.h>

#define W 640
#define H 480
#define CLEARED 0x204060

struct vtx { float x, y, z, rhw; DWORD c; float u, v; };
#define FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)
struct pos { float x, y, z; DWORD c; float u, v; };
#define FVF_POS (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1)

static HANDLE log_file;
static IDirect3D8 *d3d;
static IDirect3DDevice8 *dev;
static D3DCAPS8 caps;
static IDirect3DTexture8 *plain, *levels, *target;
static const DWORD plain_colour[1] = { 0xC08040 };
static const DWORD level_colour[7] = { 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0xFFFFFF };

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

/* a line before the call too: a crash inside the runtime leaves no other trace */
#define TRY(x) do { HRESULT hr_; say("D3D8TEST: %s", #x); hr_ = (x); if (FAILED(hr_)) { say("D3D8TEST: %s = %lx", #x, hr_); return hr_; } } while (0)

static void rs(DWORD s, DWORD v) { IDirect3DDevice8_SetRenderState(dev, (D3DRENDERSTATETYPE)s, v); }
static void ts(DWORD s, DWORD v) { IDirect3DDevice8_SetTextureStageState(dev, 0, (D3DTEXTURESTAGESTATETYPE)s, v); }
static void tex(IDirect3DTexture8 *t) { IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8 *)t); }

static DWORD bits(float f) { union { float f; DWORD d; } x = { f }; return x.d; }

static void square(struct vtx *v, float x, float y, float w, float h, DWORD c)
{
    for (int i = 0; i < 4; i++) {
        const float s = (float)(i & 1), t = (float)(i >> 1);
        v[i] = (struct vtx){ x + s * w - .5f, y + t * h - .5f, .5f, 1, c, s, t };
    }
}

static HRESULT quad(float x, float y, float w, float h, DWORD c)
{
    struct vtx v[4];
    square(v, x, y, w, h, c);
    return IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof *v);
}

static HRESULT whole(DWORD c) { return quad(0, 0, 128, 128, c); }

/* a texture of one colour a level */
static HRESULT fill(IDirect3DTexture8 *t, const DWORD *c)
{
    for (DWORD l = 0; l < IDirect3DTexture8_GetLevelCount(t); l++) {
        D3DLOCKED_RECT r;
        D3DSURFACE_DESC d;
        TRY(IDirect3DTexture8_GetLevelDesc(t, l, &d));
        TRY(IDirect3DTexture8_LockRect(t, l, &r, NULL, 0));
        for (DWORD y = 0; y < d.Height; y++)
            for (DWORD x = 0; x < d.Width; x++)
                ((WORD *)((BYTE *)r.pBits + y * (DWORD)r.Pitch))[x] =
                    (WORD)((c[l] >> 8 & 0xF800) | (c[l] >> 5 & 0x07E0) | (c[l] >> 3 & 0x001F));
        TRY(IDirect3DTexture8_UnlockRect(t, l));
    }
    return S_OK;
}

/* ------------------------------------------------------------- scenes */

static HRESULT s_colour(void) { return whole(0xFF804020); }
static HRESULT s_texture(void) { tex(plain); return whole(0xFFFFFFFF); }

static HRESULT vertex_buffer(IDirect3DVertexBuffer8 **b, D3DPOOL pool)
{
    struct vtx *v;
    TRY(IDirect3DDevice8_CreateVertexBuffer(dev, 12 * sizeof *v, D3DUSAGE_WRITEONLY, FVF, pool, b));
    TRY(IDirect3DVertexBuffer8_Lock(*b, 0, 0, (BYTE **)&v, 0));
    square(v, 0, 0, 128, 128, 0xFFFF0000);
    square(v + 4, 0, 0, 128, 128, 0xFF0000FF);
    square(v + 8, 0, 0, 128, 128, 0xFF20C040);
    TRY(IDirect3DVertexBuffer8_Unlock(*b));
    return IDirect3DDevice8_SetStreamSource(dev, 0, *b, sizeof *v);
}

static HRESULT from_buffer(D3DPOOL pool)
{
    IDirect3DVertexBuffer8 *b = NULL;
    HRESULT hr = vertex_buffer(&b, pool);
    if (SUCCEEDED(hr))
        hr = IDirect3DDevice8_DrawPrimitive(dev, D3DPT_TRIANGLESTRIP, 8, 2);
    IDirect3DDevice8_SetStreamSource(dev, 0, NULL, 0);
    if (b)
        IDirect3DVertexBuffer8_Release(b);
    return hr;
}
static HRESULT s_buffer(void) { return from_buffer(D3DPOOL_DEFAULT); }
static HRESULT s_managed_buffer(void) { return from_buffer(D3DPOOL_MANAGED); }

/* the third square, times over */
static HRESULT indices(DWORD times)
{
    static const WORD x[] = { 0, 1, 2, 2, 1, 3 };
    IDirect3DVertexBuffer8 *b = NULL;
    IDirect3DIndexBuffer8 *ib = NULL;
    BYTE *p;
    HRESULT hr = vertex_buffer(&b, D3DPOOL_DEFAULT);
    if (SUCCEEDED(hr))
        hr = IDirect3DDevice8_CreateIndexBuffer(dev, 3 * sizeof(WORD) + times * sizeof x, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib);
    if (SUCCEEDED(hr))
        hr = IDirect3DIndexBuffer8_Lock(ib, 0, 0, &p, 0);
    if (SUCCEEDED(hr)) {
        CopyMemory(p, x, 3 * sizeof(WORD));
        for (DWORD i = 0; i < times; i++)
            CopyMemory(p + 3 * sizeof(WORD) + i * sizeof x, x, sizeof x);
        IDirect3DIndexBuffer8_Unlock(ib);
        IDirect3DDevice8_SetIndices(dev, ib, 8);        /* the third square */
        hr = IDirect3DDevice8_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 4, 3, 2 * times);
    }
    IDirect3DDevice8_SetIndices(dev, NULL, 0);
    IDirect3DDevice8_SetStreamSource(dev, 0, NULL, 0);
    if (ib)
        IDirect3DIndexBuffer8_Release(ib);
    if (b)
        IDirect3DVertexBuffer8_Release(b);
    return hr;
}
static HRESULT s_indices(void) { return indices(1); }
static HRESULT s_many_indices(void) { return indices(8); }

static HRESULT s_indices_up(void)
{
    static const WORD x[] = { 0, 1, 2, 2, 1, 3 };
    struct vtx v[4];
    square(v, 0, 0, 128, 128, 0xFF20C040);
    return IDirect3DDevice8_DrawIndexedPrimitiveUP(dev, D3DPT_TRIANGLELIST, 0, 4, 2, x, D3DFMT_INDEX16, v, sizeof *v);
}

static HRESULT s_clipped(void) { return quad(-300, -200, 1400, 1100, 0xFF20C040); }

/* The runtime transforms; the near plane cuts the floor. */
static HRESULT s_transformed(void)
{
    const D3DMATRIX one = { .m = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } } };
    const D3DMATRIX view = { .m = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1.01f, 1 }, { 0, 0, -.05f, 0 } } };
    static const struct pos v[4] = { { -9, 9, 1, 0xFF20C040, 0, 0 }, { 9, 9, 1, 0xFF20C040, 1, 0 },
                                     { -9, -9, -.5f, 0xFF20C040, 0, 1 }, { 9, -9, -.5f, 0xFF20C040, 1, 1 } };
    IDirect3DDevice8_SetTransform(dev, D3DTS_WORLD, &one);
    IDirect3DDevice8_SetTransform(dev, D3DTS_VIEW, &one);
    IDirect3DDevice8_SetTransform(dev, D3DTS_PROJECTION, &view);
    IDirect3DDevice8_SetVertexShader(dev, FVF_POS);
    return IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof *v);
}

static HRESULT small(DWORD filter)      /* 16 pixels of 64 texels: level 2 */
{
    tex(levels);
    ts(D3DTSS_MIPFILTER, filter);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            TRY(quad((float)x * 16, (float)y * 16, 16, 16, 0xFFFFFFFF));
    return S_OK;
}
static HRESULT s_no_levels(void) { return small(D3DTEXF_NONE); }
static HRESULT s_levels(void) { return small(D3DTEXF_POINT); }
static HRESULT s_levels_blended(void) { return small(D3DTEXF_LINEAR); }

static HRESULT s_only_red(void) { rs(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED); return whole(0xFFFFFFFF); }
static HRESULT s_not_red(void) { rs(D3DRS_COLORWRITEENABLE, 14); return whole(0xFFFFFFFF); }
static HRESULT s_no_colours(void) { rs(D3DRS_COLORWRITEENABLE, 0); return whole(0xFFFFFFFF); }

static HRESULT three(DWORD op)
{
    tex(plain);                                         /* C08040 */
    rs(D3DRS_TEXTUREFACTOR, 0xFF404080);
    ts(D3DTSS_COLOROP, op);
    ts(D3DTSS_COLORARG0, D3DTA_TFACTOR);
    ts(D3DTSS_COLORARG1, D3DTA_TEXTURE);
    ts(D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    return whole(0xFF8080FF);
}
static HRESULT s_multiply_add(void) { return three(D3DTOP_MULTIPLYADD); }
static HRESULT s_lerp(void) { return three(D3DTOP_LERP); }

static HRESULT s_drawn_to(void)
{
    IDirect3DSurface8 *was, *z, *s;
    HRESULT hr;
    TRY(IDirect3DDevice8_GetRenderTarget(dev, &was));
    TRY(IDirect3DDevice8_GetDepthStencilSurface(dev, &z));
    TRY(IDirect3DTexture8_GetSurfaceLevel(target, 0, &s));
    hr = IDirect3DDevice8_SetRenderTarget(dev, s, NULL);
    if (FAILED(hr)) {                   /* win98rw's Direct3D 8 does so before it asks the driver */
        say("D3D8TEST: -- the runtime refuses the texture as a target, %lx", hr);
        hr = S_FALSE;
    } else {
        IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xFF0000, 1, 0);
        rs(D3DRS_ZENABLE, FALSE);
        quad(0, 0, 64, 64, 0xFF20C040);
        hr = IDirect3DDevice8_SetRenderTarget(dev, was, z);
        if (FAILED(hr))
            say("D3D8TEST: the screen is no target any more, %lx", hr);
    }
    IDirect3DSurface8_Release(s);
    IDirect3DSurface8_Release(z);
    IDirect3DSurface8_Release(was);
    if (hr != S_OK)
        return hr;
    tex(target);
    return whole(0xFFFFFFFF);
}

/* textures of eight bits a channel, or fewer channels */
static HRESULT eight(D3DFORMAT f, DWORD value)
{
    IDirect3DTexture8 *t;
    D3DLOCKED_RECT r;
    HRESULT hr;
    TRY(IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, f, D3DPOOL_MANAGED, &t));
    TRY(IDirect3DTexture8_LockRect(t, 0, &r, NULL, 0));
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            if (f == D3DFMT_A8L8)
                ((WORD *)((BYTE *)r.pBits + y * r.Pitch))[x] = (WORD)value;
            else
                ((BYTE *)r.pBits + y * r.Pitch)[x] = (BYTE)value;
    TRY(IDirect3DTexture8_UnlockRect(t, 0));
    tex(t);
    ts(D3DTSS_COLOROP, D3DTOP_ADD);
    ts(D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    rs(D3DRS_ALPHABLENDENABLE, TRUE);
    rs(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    rs(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    hr = whole(0xFF402000);
    tex(NULL);
    IDirect3DTexture8_Release(t);
    return hr;
}
/* Bump mapping: a texture shifts where the next stage reads its own, which
 * is red but for one green square of a quarter by a quarter. All coordinates
 * are the same, so one number of the matrix each, or two, must hit it. */
static const float *matrix;     /* 00 01 10 11 */
static int du, dv, bump_at;

static HRESULT bumped(void)
{
    IDirect3DTexture8 *shifts, *map;
    D3DLOCKED_RECT r;
    struct { float x, y, z, rhw; DWORD c; float u, v; } p[4];
    HRESULT hr;
    TRY(IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_V8U8, D3DPOOL_MANAGED, &shifts));
    TRY(IDirect3DTexture8_LockRect(shifts, 0, &r, NULL, 0));
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            ((WORD *)((BYTE *)r.pBits + y * r.Pitch))[x] = (WORD)((du & 255) | (dv & 255) << 8);
    TRY(IDirect3DTexture8_UnlockRect(shifts, 0));
    TRY(IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_R5G6B5, D3DPOOL_MANAGED, &map));
    TRY(IDirect3DTexture8_LockRect(map, 0, &r, NULL, 0));
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            ((WORD *)((BYTE *)r.pBits + y * r.Pitch))[x] = x / 16 == 3 && y / 16 == 1 ? 0x07E0 : 0xF800;
    TRY(IDirect3DTexture8_UnlockRect(map, 0));
    if (bump_at)                        /* a stage before it, whose colour must get through */
        tex(plain);
    IDirect3DDevice8_SetTexture(dev, (DWORD)bump_at, (IDirect3DBaseTexture8 *)shifts);
    IDirect3DDevice8_SetTexture(dev, (DWORD)bump_at + 1, (IDirect3DBaseTexture8 *)map);
    for (int s = bump_at; s < bump_at + 2; s++) {
        const D3DTEXTURESTAGESTATETYPE t[] = { D3DTSS_BUMPENVMAT00, D3DTSS_BUMPENVMAT01, D3DTSS_BUMPENVMAT10, D3DTSS_BUMPENVMAT11 };
        IDirect3DDevice8_SetTextureStageState(dev, (DWORD)s, D3DTSS_COLOROP, s == bump_at ? D3DTOP_BUMPENVMAP : D3DTOP_ADD);
        IDirect3DDevice8_SetTextureStageState(dev, (DWORD)s, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        IDirect3DDevice8_SetTextureStageState(dev, (DWORD)s, D3DTSS_COLORARG2, D3DTA_CURRENT);
        IDirect3DDevice8_SetTextureStageState(dev, (DWORD)s, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        IDirect3DDevice8_SetTextureStageState(dev, (DWORD)s, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
        IDirect3DDevice8_SetTextureStageState(dev, (DWORD)s, D3DTSS_TEXCOORDINDEX, 0);
        for (int i = 0; i < 4; i++)
            IDirect3DDevice8_SetTextureStageState(dev, (DWORD)s, t[i], bits(matrix[i]));
    }
    IDirect3DDevice8_SetTextureStageState(dev, (DWORD)bump_at + 2, D3DTSS_COLOROP, D3DTOP_DISABLE);
    square((struct vtx *)p, 0, 0, 128, 128, bump_at ? 0xFFFFFFFF : 0xFF000040);
    for (int i = 0; i < 4; i++)
        p[i].u = p[i].v = .375f;        /* a red square, two to the left of the green one */
    hr = IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, p, sizeof *p);
    for (int s = 0; s < 3; s++)
        IDirect3DDevice8_SetTexture(dev, (DWORD)s, NULL);
    IDirect3DDevice8_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DTexture8_Release(shifts);
    IDirect3DTexture8_Release(map);
    return hr;
}
static HRESULT bump(int at, int u, int v, float m00, float m01, float m10, float m11)
{
    const float m[4] = { m00, m01, m10, m11 };
    matrix = m;
    du = u;
    dv = v;
    bump_at = at;
    return bumped();
}
static HRESULT s_bump_none(void) { return bump(0, 0, 0, 1, 1, 1, 1); }
static HRESULT s_bump_u(void) { return bump(0, 64, 0, 1, 0, 0, 0); }
static HRESULT s_bump_u_of_v(void) { return bump(0, 0, -64, 0, 0, -1, 0); }
static HRESULT s_bump_both(void) { return bump(0, 64, -128, .25f, -.5f, -.375f, -.25f); }  /* u + 1/2, v + 0 */
static HRESULT s_bump_small(void) { return bump(0, 2, 0, 32, 0, 0, 0); }
static HRESULT s_bump_v(void) { return bump(0, 64, 64, 1, .5f, 0, 0); }                     /* v + 1/4: below */
static HRESULT s_bump_second(void) { return bump(1, 64, 0, 1, 0, 0, 0); }

static HRESULT s_l8(void) { return eight(D3DFMT_L8, 0x60); }
static HRESULT s_a8(void) { return eight(D3DFMT_A8, 0x80); }
static HRESULT s_a8l8(void) { return eight(D3DFMT_A8L8, 0x8060); }

/* 64 points that lie side by side */
static HRESULT many(DWORD cull)
{
    struct vtx v[64];
    for (int i = 0; i < 64; i++)
        v[i] = (struct vtx){ (float)(i % 8 * 16 + 8) - .5f, (float)(i / 8 * 16 + 8) - .5f, .5f, 1, 0xFF20C040, 0, 0 };
    rs(D3DRS_CULLMODE, cull);
    rs(D3DRS_POINTSIZE, bits(16));
    return IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_POINTLIST, 64, v, sizeof *v);
}
static HRESULT s_points(void) { return many(D3DCULL_CCW); }
static HRESULT s_points_cw(void) { return many(D3DCULL_CW); }

/* The vertex gives the size, and no coordinates: only the lower right quarter
 * of the sprite is in the square, and only there the texture is green. */
static HRESULT s_sprite(void)
{
    static const struct { float x, y, z, rhw, size; DWORD c; } v = { .5f, .5f, .5f, 1, 256, 0xFFFFFFFF };
    D3DLOCKED_RECT r;
    HRESULT hr;
    TRY(IDirect3DTexture8_LockRect(plain, 0, &r, NULL, 0));
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            ((WORD *)((BYTE *)r.pBits + y * r.Pitch))[x] = x >= 32 && y >= 32 ? 0x07E0 : 0xF800;
    TRY(IDirect3DTexture8_UnlockRect(plain, 0));
    tex(plain);
    rs(D3DRS_POINTSIZE, bits(4));
    rs(D3DRS_POINTSPRITEENABLE, TRUE);
    TRY(IDirect3DDevice8_SetVertexShader(dev, D3DFVF_XYZRHW | D3DFVF_PSIZE | D3DFVF_DIFFUSE));
    hr = IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_POINTLIST, 1, &v, sizeof v);
    tex(NULL);
    fill(plain, plain_colour);
    return hr;
}

static HRESULT s_depth(void)            /* the second lies behind */
{
    struct vtx v[4];
    TRY(whole(0xFF20C040));
    square(v, 0, 0, 128, 128, 0xFFFF0000);
    for (int i = 0; i < 4; i++)
        v[i].z = .75f;
    return IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof *v);
}

enum { ANY, MASKS, MULTIPLYADD, LERP, SIZES, L8, A8, A8L8, BUMP };
static const struct { const char *name; HRESULT (*draw)(void); DWORD want; int needs; } scenes[] = {
    { "colour", s_colour, 0x804020, ANY }, { "texture", s_texture, 0xC08040, ANY }, { "buffer", s_buffer, 0x20C040, ANY },
    { "managed_buffer", s_managed_buffer, 0x20C040, ANY }, { "indices", s_indices, 0x20C040, ANY },
    { "many_indices", s_many_indices, 0x20C040, ANY },
    { "indices_up", s_indices_up, 0x20C040, ANY }, { "clipped", s_clipped, 0x20C040, ANY },
    { "transformed", s_transformed, 0x20C040, ANY }, { "depth", s_depth, 0x20C040, ANY },
    { "no_levels", s_no_levels, 0xFF0000, ANY }, { "levels", s_levels, 0x0000FF, ANY },
    { "levels_blended", s_levels_blended, 0x0000FF, ANY }, { "drawn_to", s_drawn_to, 0x20C040, ANY },
    { "only_red", s_only_red, 0xFF4060, MASKS }, { "not_red", s_not_red, 0x20FFFF, MASKS },
    { "no_colours", s_no_colours, CLEARED, MASKS },
    { "multiply_add", s_multiply_add, 0xA080C0, MULTIPLYADD },  /* the factor + the texture * the vertex */
    { "lerp", s_lerp, 0x9080A0, LERP },                         /* the factor * the texture + (1 - it) * the vertex */
    { "points", s_points, 0x20C040, SIZES }, { "points_cw", s_points_cw, 0x20C040, SIZES },
    { "sprite", s_sprite, 0x00FF00, SIZES },
    { "l8", s_l8, 0xA08060, L8 }, { "a8", s_a8, 0x303030, A8 }, { "a8l8", s_a8l8, 0x606060, A8L8 },
    { "bump_none", s_bump_none, 0xFF0040, BUMP }, { "bump_u", s_bump_u, 0x00FF40, BUMP },
    { "bump_u_of_v", s_bump_u_of_v, 0x00FF40, BUMP }, { "bump_both", s_bump_both, 0x00FF40, BUMP },
    { "bump_small", s_bump_small, 0x00FF40, BUMP }, { "bump_v", s_bump_v, 0xFF0040, BUMP },
    { "bump_second", s_bump_second, 0xC0FF40, BUMP },
};

static HRESULT defaults(void)
{
    static const DWORD r[][2] = {
        { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, TRUE }, { D3DRS_ZWRITEENABLE, TRUE },
        { D3DRS_ZFUNC, D3DCMP_LESSEQUAL }, { D3DRS_COLORWRITEENABLE, 15 }, { D3DRS_DITHERENABLE, FALSE },
        { D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_POINTSIZE, 0x3F800000 },
        { D3DRS_POINTSIZE_MAX, 0x43800000 },
    };
    static const DWORD s[][2] = {
        { D3DTSS_COLOROP, D3DTOP_MODULATE }, { D3DTSS_COLORARG1, D3DTA_TEXTURE }, { D3DTSS_COLORARG2, D3DTA_DIFFUSE },
        { D3DTSS_ALPHAOP, D3DTOP_SELECTARG1 }, { D3DTSS_ALPHAARG1, D3DTA_DIFFUSE },
        { D3DTSS_MAGFILTER, D3DTEXF_POINT }, { D3DTSS_MINFILTER, D3DTEXF_POINT }, { D3DTSS_MIPFILTER, D3DTEXF_NONE },
    };
    for (unsigned i = 0; i < sizeof r / sizeof *r; i++)
        rs(r[i][0], r[i][1]);
    for (unsigned i = 0; i < sizeof s / sizeof *s; i++)
        ts(s[i][0], s[i][1]);
    tex(NULL);
    return IDirect3DDevice8_SetVertexShader(dev, FVF);
}

/* pixels of the square's inside that are off by more than the format's step */
static HRESULT compare(D3DFORMAT f, DWORD want, int *bad, DWORD *got)
{
    IDirect3DSurface8 *s;
    D3DLOCKED_RECT r;
    *bad = 0;
    TRY(IDirect3DDevice8_GetBackBuffer(dev, 0, D3DBACKBUFFER_TYPE_MONO, &s));
    TRY(IDirect3DSurface8_LockRect(s, &r, NULL, D3DLOCK_READONLY));
    for (int y = 2; y < 126; y++)
        for (int x = 2; x < 126; x++) {
            const BYTE *p = (const BYTE *)r.pBits + y * r.Pitch;
            DWORD c = f == D3DFMT_R5G6B5 ? ((const WORD *)p)[x] : ((const DWORD *)p)[x] & 0xFFFFFF;
            BOOL off = FALSE;
            if (f == D3DFMT_R5G6B5)
                c = (c >> 11) * 255 / 31 << 16 | (c >> 5 & 63) * 255 / 63 << 8 | (c & 31) * 255 / 31;
            for (int k = 0; k < 24; k += 8) {
                const int d = (int)(c >> k & 255) - (int)(want >> k & 255);
                if (d > 12 || d < -12)
                    off = TRUE;
            }
            if (off && !(*bad)++)
                *got = c;
        }
    IDirect3DSurface8_UnlockRect(s);
    IDirect3DSurface8_Release(s);
    return S_OK;
}

static BOOL has(D3DFORMAT f)
{
    return SUCCEEDED(IDirect3D8_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_R5G6B5, 0, D3DRTYPE_TEXTURE, f));
}

static HRESULT run(HWND w, D3DFORMAT f, int *failed, int *ran)
{
    const int bits = f == D3DFMT_R5G6B5 ? 16 : 32;
    D3DPRESENT_PARAMETERS pp;
    ZeroMemory(&pp, sizeof pp);
    pp.BackBufferWidth = W;
    pp.BackBufferHeight = H;
    pp.BackBufferFormat = f;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_FLIP;
    pp.hDeviceWindow = w;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = bits == 16 ? D3DFMT_D16 : D3DFMT_D24S8;
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    TRY(IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev));
    TRY(IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_R5G6B5, D3DPOOL_MANAGED, &plain));
    TRY(IDirect3DDevice8_CreateTexture(dev, 64, 64, 7, 0, D3DFMT_R5G6B5, D3DPOOL_MANAGED, &levels));
    TRY(IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, D3DUSAGE_RENDERTARGET, f, D3DPOOL_DEFAULT, &target));
    TRY(fill(plain, plain_colour));
    TRY(fill(levels, level_colour));
    for (unsigned i = 0; i < sizeof scenes / sizeof *scenes; i++) {
        const int needs = scenes[i].needs;
        DWORD got = 0;
        int bad = 0;
        HRESULT hr;
        if ((needs == MASKS && !(caps.PrimitiveMiscCaps & D3DPMISCCAPS_COLORWRITEENABLE)) ||
            (needs == MULTIPLYADD && !(caps.TextureOpCaps & D3DTEXOPCAPS_MULTIPLYADD)) ||
            (needs == LERP && !(caps.TextureOpCaps & D3DTEXOPCAPS_LERP)) ||
            (needs == SIZES && !(caps.MaxPointSize >= 256)) || (needs == L8 && !has(D3DFMT_L8)) ||
            (needs == A8 && !has(D3DFMT_A8)) || (needs == A8L8 && !has(D3DFMT_A8L8)) ||
            (needs == BUMP && !(caps.TextureOpCaps & D3DTEXOPCAPS_BUMPENVMAP && has(D3DFMT_V8U8)))) {
            say("D3D8TEST: -- %d %s: not declared", bits, scenes[i].name);
            continue;
        }
        ++*ran;
        IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, CLEARED, 1, 0);
        defaults();
        IDirect3DDevice8_BeginScene(dev);
        hr = scenes[i].draw();
        IDirect3DDevice8_EndScene(dev);
        if (hr == S_FALSE) {
            --*ran;
            continue;
        }
        if (SUCCEEDED(hr))
            hr = compare(f, scenes[i].want, &bad, &got);
        if (FAILED(hr) || bad) {
            ++*failed;
            say("D3D8TEST: FAIL %d %s: %lx, %d pixels off, %06lx for %06lx", bits, scenes[i].name, hr, bad, got, scenes[i].want);
        } else
            say("D3D8TEST: ok %d %s", bits, scenes[i].name);
        IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
    }
    tex(NULL);
    IDirect3DTexture8_Release(plain);
    IDirect3DTexture8_Release(levels);
    IDirect3DTexture8_Release(target);
    IDirect3DDevice8_Release(dev);
    return S_OK;
}

static void formats(void)
{
    static const struct { const char *name; D3DFORMAT f; } all[] = {
        { "R5G6B5", D3DFMT_R5G6B5 }, { "X1R5G5B5", D3DFMT_X1R5G5B5 }, { "A1R5G5B5", D3DFMT_A1R5G5B5 },
        { "A4R4G4B4", D3DFMT_A4R4G4B4 }, { "A8R8G8B8", D3DFMT_A8R8G8B8 }, { "X8R8G8B8", D3DFMT_X8R8G8B8 },
        { "DXT1", D3DFMT_DXT1 }, { "DXT3", D3DFMT_DXT3 }, { "DXT5", D3DFMT_DXT5 }, { "L8", D3DFMT_L8 }, { "A8", D3DFMT_A8 }, { "A8L8", D3DFMT_A8L8 },
        { "V8U8", D3DFMT_V8U8 },
    };
    for (unsigned i = 0; i < sizeof all / sizeof *all; i++)
        say("D3D8TEST: %s: texture %lx, cube %lx, target %lx", all[i].name,
            IDirect3D8_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_R5G6B5, 0, D3DRTYPE_TEXTURE, all[i].f),
            IDirect3D8_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_R5G6B5, 0, D3DRTYPE_CUBETEXTURE, all[i].f),
            IDirect3D8_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_R5G6B5, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, all[i].f));
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
    const CONTEXT *c = e->ContextRecord;
    const DWORD *sp = (const DWORD *)c->Esp;
    MEMORY_BASIC_INFORMATION m;
    char name[MAX_PATH] = "?";
    if (VirtualQuery((void *)c->Eip, &m, sizeof m))
        GetModuleFileNameA((HMODULE)m.AllocationBase, name, sizeof name);
    say("D3D8TEST: FAIL, exception %lx at %lx, %s + %lx", e->ExceptionRecord->ExceptionCode, c->Eip, name,
        c->Eip - (DWORD)m.AllocationBase);
    say("D3D8TEST: eax %lx ebx %lx ecx %lx edx %lx esi %lx edi %lx ebp %lx", c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp);
    for (int i = 0; i < 32 && !IsBadReadPtr(sp + i, 16); i += 4)
        say("D3D8TEST: stack %lx %lx %lx %lx", sp[i], sp[i + 1], sp[i + 2], sp[i + 3]);
    ExitProcess(3);
    return EXCEPTION_EXECUTE_HANDLER;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    IDirect3D8 *(WINAPI *create)(UINT);
    WNDCLASSA c;
    HMODULE m;
    HWND w;
    HRESULT hr = S_OK;
    int failed = 0, ran = 0;
    SetUnhandledExceptionFilter(crashed);
    log_file = CreateFileA("C:\\D3D8TEST.LOG", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    ZeroMemory(&c, sizeof c);
    c.lpfnWndProc = DefWindowProcA;
    c.hInstance = inst;
    c.lpszClassName = "D3D8TEST";
    RegisterClassA(&c);
    w = CreateWindowExA(WS_EX_TOPMOST, "D3D8TEST", "D3D8TEST", WS_POPUP | WS_VISIBLE, 0, 0, W, H, NULL, NULL, inst, NULL);
    m = LoadLibraryA("D3D8.DLL");
    create = m ? (void *)GetProcAddress(m, "Direct3DCreate8") : NULL;
    if (!create || !(d3d = create(D3D_SDK_VERSION)) ||
        FAILED(hr = IDirect3D8_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps))) {
        say("D3D8TEST: FAIL, no Direct3D 8, %lx", hr);
        return 1;
    }
    say("D3D8TEST: streams %lu, point %d, misc %lx, operations %lx, texture %lx, dev %lx", caps.MaxStreams, (int)caps.MaxPointSize,
        caps.PrimitiveMiscCaps, caps.TextureOpCaps, caps.TextureCaps, caps.DevCaps);
    formats();
    if (lstrcmpiA(cmd, "/32"))
        hr = run(w, D3DFMT_R5G6B5, &failed, &ran);
    if (SUCCEEDED(hr) && lstrcmpiA(cmd, "/16"))
        hr = run(w, D3DFMT_X8R8G8B8, &failed, &ran);
    if (FAILED(hr))
        say("D3D8TEST: FAIL, error %lx", hr);
    else
        say("D3D8TEST: %s, %d of %d scenes failed", failed ? "FAIL" : "PASS", failed, ran);
    IDirect3D8_Release(d3d);
    return failed || FAILED(hr);
}
