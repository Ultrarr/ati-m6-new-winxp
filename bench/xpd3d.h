/* XPD3D.EXE is D3DTEST with this file in the place of DirectDraw and
 * Direct3D: a small runtime of its own, which gives the scenes to the driver
 * for Windows XP the way Windows does, through the way in that only
 * its test build has (driver/xp/ddtest.c). The runtimes of ReactOS
 * 0.4.15 call no driver.
 *
 * After each call GDI draws something on the screen, as it can on a desktop:
 * the driver's two users must not disturb one another.
 *
 * It knows only what D3DTEST uses: vertices that are transformed already, and
 * triangles are not clipped. Textures have a copy in system memory, and
 * are loaded with the command for that when they are drawn with for the first
 * time.
 * SPDX-License-Identifier: MIT */
#include <ddrawi.h>
#include <d3dhal.h>
#include "ddtest.h"

struct xlevel { struct xsurface *of; int n; };
struct xsurface {
    struct xlevel level[DDT_LEVELS];
    int refs, first, levels;            /* first: the driver's number; the handle is 1 more */
    DWORD caps, caps2, w, h, pitch[DDT_LEVELS], at[DDT_LEVELS];
    DDPIXELFORMAT f;
    BYTE *memory;                       /* of a copy in system memory */
    struct xsurface *card;              /* its other half in video memory */
    BOOL changed, keyed;
    DWORD key;
    struct xsurface *zb;
};
#define OF(p) (((struct xlevel *)(p))->of)

static HDC xdc;
static BYTE *xvideo;                    /* the video memory in this program */
static BYTE xused[DDT_SURFACES3D];
static DWORD xcontext, xstates[256];
static BYTE xcommands[32768], *xend = xcommands;
#define XVERTICES 2000
static BYTE xvertices[XVERTICES * 64];
static DWORD xcount, xfvf, xsize;
static struct xsurface *xtarget;
static int xcalls;
static D3DVIEWPORT7 xview;

static HRESULT xask(DDT3D *t)
{
    DWORD from = GetTickCount();
    do {
        t->handled = 0xDEAD;
        if (ExtEscape(xdc, DDT_ESCAPE3D, sizeof *t, (LPCSTR)t, sizeof *t, (LPSTR)t) <= 0 || t->handled == 0xDEAD)
            return DDERR_NODRIVERSUPPORT;
    } while (t->result == DDERR_WASSTILLDRAWING && GetTickCount() - from < 5000);
    return t->result;
}

/* ------------------------------------------------------------ commands */

static HRESULT xflush(void)
{
    DDT3D t = { .op = DDT3D_DRAW, .a = xcontext, .bytes = (DWORD)(xend - xcommands), .vertices = (DWORD)xvertices, .count = xcount,
                .fvf = xfvf, .width = xsize, .states = (DWORD)xstates };
    HRESULT hr = xend == xcommands ? DD_OK : xask(&t);
    xend = xcommands;
    xcount = 0;
    if (++xcalls % 4 == 0) {
        PatBlt(xdc, 8, 8, 32, 32, xcalls % 8 ? BLACKNESS : WHITENESS);
        GdiFlush();
    }
    return hr;
}

static void *xcommand(BYTE what, DWORD n, DWORD bytes)
{
    D3DHAL_DP2COMMAND *c;
    if (xend + sizeof *c + bytes > xcommands + sizeof xcommands)
        xflush();
    c = (D3DHAL_DP2COMMAND *)xend;
    c->bCommand = what;
    c->bReserved = 0;
    c->wPrimitiveCount = (WORD)n;
    xend += sizeof *c + bytes;
    return c + 1;
}

/* ------------------------------------------------------------ surfaces */

static DWORD xrow(const DDPIXELFORMAT *f, DWORD w)      /* bytes; of compressed ones, of four rows */
{
    if (!(f->dwFlags & DDPF_FOURCC))
        return w * f->dwRGBBitCount / 8;
    return f->dwFourCC == MAKEFOURCC('Y', 'U', 'Y', '2') || f->dwFourCC == MAKEFOURCC('U', 'Y', 'V', 'Y') ? w * 2 :
           (w + 3) / 4 * (f->dwFourCC == MAKEFOURCC('D', 'X', 'T', '1') ? 8 : 16);
}
static BOOL xblocks(const DDPIXELFORMAT *f) { return (f->dwFourCC & 0xFFFFFF) == MAKEFOURCC('D', 'X', 'T', 0) && f->dwFlags & DDPF_FOURCC; }
static DWORD xside(DWORD n, int level) { return n >> level ? n >> level : 1; }

static HRESULT xmake(DWORD caps, DWORD caps2, DWORD w, DWORD h, const DDPIXELFORMAT *f, int levels, struct xsurface **out)
{
    static int next = 1;                /* number 0 is the commands' buffer */
    struct xsurface *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *s);
    DDT3D t = { .op = DDT3D_CREATE, .levels = (DWORD)levels, .caps = caps, .caps2 = caps2, .width = w, .height = h, .format = *f };
    DWORD bytes = 0;
    HRESULT hr;
    int n = 0;

    for (int tries = 0; n < levels; tries++) {
        if (tries > 2 * DDT_SURFACES3D)
            return DDERR_OUTOFMEMORY;
        if (next + levels > DDT_SURFACES3D)
            next = 1;
        for (n = 0; n < levels && !xused[next + n]; n++)
            ;
        if (n < levels)
            next += n + 1;
    }
    s->first = next;
    next += levels;
    s->refs = 1;
    s->levels = levels;
    s->caps = caps;
    s->caps2 = caps2;
    s->w = w;
    s->h = h;
    s->f = *f;
    for (n = 0; n < levels; n++) {
        const DWORD row = xrow(f, xside(w, n)), rows = xblocks(f) ? (xside(h, n) + 3) / 4 : xside(h, n);
        s->level[n].of = s;
        s->level[n].n = n;
        s->pitch[n] = xblocks(f) ? row * rows : (row + 7) & ~7u;
        s->at[n] = bytes;
        bytes += xblocks(f) ? row * rows : s->pitch[n] * rows;
    }
    if (caps & DDSCAPS_SYSTEMMEMORY) {
        s->memory = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
        t.memory = (DWORD)s->memory;
        memcpy(t.pitch, s->pitch, sizeof t.pitch);
    }
    t.a = (DWORD)s->first;
    hr = xask(&t);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, s);
        return hr;
    }
    if (!s->memory) {
        memcpy(s->at, t.out, sizeof s->at);
        memcpy(s->pitch, t.pitch, sizeof s->pitch);
    }
    memset(xused + s->first, 1, (size_t)levels);
    *out = s;
    return DD_OK;
}

static void xdestroy(struct xsurface *s)
{
    DDT3D t = { .op = DDT3D_DESTROY, .a = (DWORD)s->first, .levels = (DWORD)s->levels };
    if (s->card)
        xdestroy(s->card);
    xask(&t);
    memset(xused + s->first, 0, (size_t)s->levels);
    if (s->memory)
        HeapFree(GetProcessHeap(), 0, s->memory);
    HeapFree(GetProcessHeap(), 0, s);
}

static HRESULT x_CreateSurface(IDirectDraw7 *p, DDSURFACEDESC2 *d, IDirectDrawSurface7 **out, IUnknown *no)
{
    DWORD caps = d->ddsCaps.dwCaps;
    struct xsurface *s;
    HRESULT hr;
    if (d->ddsCaps.dwCaps2 & DDSCAPS2_TEXTUREMANAGE)
        caps |= DDSCAPS_SYSTEMMEMORY;
    else if (!(caps & DDSCAPS_SYSTEMMEMORY))
        caps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
    hr = xmake(caps, d->ddsCaps.dwCaps2, d->dwWidth, d->dwHeight, &d->ddpfPixelFormat,
               d->dwFlags & DDSD_MIPMAPCOUNT ? (int)d->dwMipMapCount : 1, &s);
    if (SUCCEEDED(hr))
        *out = (IDirectDrawSurface7 *)&s->level[0];
    return hr;
}
static void x_AddRef(IDirectDrawSurface7 *p) { OF(p)->refs++; }
static void x_Release(IDirectDrawSurface7 *p)
{
    if (!--OF(p)->refs) {
        xflush();
        xdestroy(OF(p));
    }
}
static HRESULT x_GetAttachedSurface(IDirectDrawSurface7 *p, DDSCAPS2 *caps, IDirectDrawSurface7 **out)
{
    struct xlevel *l = (struct xlevel *)p;
    if (l->n + 1 >= l->of->levels)
        return DDERR_NOTFOUND;
    l->of->refs++;
    *out = (IDirectDrawSurface7 *)(l + 1);
    return DD_OK;
}
static HRESULT x_GetCaps(IDirectDrawSurface7 *p, DDSCAPS2 *c)
{
    c->dwCaps = OF(p)->caps;
    return DD_OK;
}
static HRESULT x_AddAttachedSurface(IDirectDrawSurface7 *p, IDirectDrawSurface7 *z)
{
    OF(p)->zb = OF(z);
    return DD_OK;
}
static HRESULT x_Lock(IDirectDrawSurface7 *p, RECT *r, DDSURFACEDESC2 *d, DWORD flags, HANDLE no)
{
    struct xlevel *l = (struct xlevel *)p;
    struct xsurface *s = l->of;
    DDT3D t = { .op = DDT3D_LOCK, .a = (DWORD)(s->first + l->n), .flags = flags };
    HRESULT hr = xflush();
    if (SUCCEEDED(hr) && !s->memory)
        hr = xask(&t);
    d->dwWidth = xside(s->w, l->n);
    d->dwHeight = xside(s->h, l->n);
    d->lPitch = (LONG)s->pitch[l->n];
    d->lpSurface = (s->memory ? s->memory : xvideo) + s->at[l->n];
    s->changed = TRUE;
    return hr;
}
static HRESULT x_Unlock(IDirectDrawSurface7 *p, RECT *r)
{
    struct xlevel *l = (struct xlevel *)p;
    DDT3D t = { .op = DDT3D_UNLOCK, .a = (DWORD)(l->of->first + l->n) };
    return l->of->memory ? DD_OK : xask(&t);
}
static HRESULT x_Blt(IDirectDrawSurface7 *p, RECT *to, void *from, RECT *r, DWORD flags, DDBLTFX *fx)
{
    DDT3D t = { .op = DDT3D_FILL, .a = (DWORD)OF(p)->first, .flags = flags, .r = { to->left, to->top, to->right, to->bottom },
                .color = fx->dwFillColor };
    xflush();
    return xask(&t);
}
static HRESULT x_SetColorKey(IDirectDrawSurface7 *p, DWORD flags, DDCOLORKEY *k)
{
    OF(p)->keyed = TRUE;
    OF(p)->key = k->dwColorSpaceLowValue;
    return DD_OK;
}

/* -------------------------------------------------------------- device */

static HRESULT x_EnumZBufferFormats(void *p, const GUID *id, HRESULT (CALLBACK *f)(DDPIXELFORMAT *, void *), void *to)
{
    DDPIXELFORMAT z = { sizeof z, DDPF_ZBUFFER | DDPF_STENCILBUFFER, 0, { 32 }, { 8 }, { 0xFFFFFF }, { 0xFF000000 }, { 0 } };
    f(&z, to);
    return DD_OK;
}

static HRESULT x_CreateDevice(void *p, const GUID *id, IDirectDrawSurface7 *rt, IDirect3DDevice7 **out)
{
    struct xsurface *s = OF(rt);
    DDT3D t = { .op = DDT3D_OPEN, .a = (DWORD)s->first, .b = s->zb ? (DWORD)s->zb->first : 0, .flags = 3 };
    HRESULT hr = xask(&t);
    xcontext = t.out[0];
    xtarget = s;
    *out = (IDirect3DDevice7 *)&xcontext;
    return hr;
}

static HRESULT x_SetViewport(void *p, const D3DVIEWPORT7 *v)
{
    D3DHAL_DP2VIEWPORTINFO *i = xcommand(D3DDP2OP_VIEWPORTINFO, 1, sizeof *i);
    xview = *v;
    i->dwX = v->dwX;
    i->dwY = v->dwY;
    i->dwWidth = v->dwWidth;
    i->dwHeight = v->dwHeight;
    return D3D_OK;
}

static HRESULT x_SetRenderTarget(void *p, IDirectDrawSurface7 *rt, DWORD flags)
{
    struct xsurface *s = OF(rt);
    D3DHAL_DP2SETRENDERTARGET *i = xcommand(D3DDP2OP_SETRENDERTARGET, 1, sizeof *i);
    i->hRenderTarget = (DWORD)s->first + 1;
    i->hZBuffer = s->zb ? (DWORD)s->zb->first + 1 : 0;
    xtarget = s;
    return D3D_OK;
}

static HRESULT x_Clear(void *p, DWORD n, const D3DRECT *r, DWORD what, DWORD color, float z, DWORD stencil)
{
    D3DHAL_DP2CLEAR *c = xcommand(D3DDP2OP_CLEAR, n ? n : 1, 16 + (n ? n : 1) * sizeof(RECT));
    const RECT all = { (LONG)xview.dwX, (LONG)xview.dwY, (LONG)(xview.dwX + xview.dwWidth), (LONG)(xview.dwY + xview.dwHeight) };
    c->dwFlags = what;
    c->dwFillColor = color;
    c->dvFillDepth = z;
    c->dwFillStencil = stencil;
    if (n)
        memcpy(c->Rects, r, n * sizeof *r);
    else
        c->Rects[0] = all;
    return D3D_OK;
}

static HRESULT x_SetRenderState(void *p, DWORD s, DWORD v)
{
    DWORD *i = xcommand(D3DDP2OP_RENDERSTATE, 1, 8);
    i[0] = s;
    i[1] = v;
    return D3D_OK;
}

static HRESULT x_SetTextureStageState(void *p, DWORD n, DWORD s, DWORD v)
{
    D3DHAL_DP2TEXTURESTAGESTATE *i = xcommand(D3DDP2OP_TEXTURESTAGESTATE, 1, sizeof *i);
    i->wStage = (WORD)n;
    i->TSState = (WORD)s;
    i->dwValue = v;
    return D3D_OK;
}

static HRESULT x_SetTexture(void *p, DWORD stage, IDirectDrawSurface7 *texture)
{
    struct xsurface *s = texture ? OF(texture) : NULL;
    if (s && s->memory) {
        if (!s->card) {
            HRESULT hr = xmake((s->caps & ~(DWORD)DDSCAPS_SYSTEMMEMORY) | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM, s->caps2, s->w, s->h,
                               &s->f, s->levels, &s->card);
            if (FAILED(hr))
                return hr;
            if (s->keyed) {
                DDT3D t = { .op = DDT3D_KEY, .a = (DWORD)s->card->first, .color = s->key };
                xask(&t);
            }
        }
        if (s->changed) {
            D3DHAL_DP2TEXBLT *b = xcommand(D3DDP2OP_TEXBLT, 1, sizeof *b);
            memset(b, 0, sizeof *b);
            b->dwDDDestSurface = (DWORD)s->card->first + 1;
            b->dwDDSrcSurface = (DWORD)s->first + 1;
            b->rSrc.right = (LONG)s->w;
            b->rSrc.bottom = (LONG)s->h;
            s->changed = FALSE;
        }
        s = s->card;
    }
    return x_SetTextureStageState(p, stage, D3DTSS_TEXTUREMAP, s ? (DWORD)s->first + 1 : 0);
}

static HRESULT x_SetTransform(void *p, DWORD which, const D3DMATRIX *m)
{
    D3DHAL_DP2WINFO *i = xcommand(D3DDP2OP_WINFO, 1, sizeof *i);
    i->dwWNear = m->_44 - m->_43 / m->_33 * m->_34;
    i->dwWFar = (m->_44 - m->_43) / (m->_33 - m->_34) * m->_34 + m->_44;
    return D3D_OK;
}

static DWORD xvertex(DWORD fvf)          /* bytes; coordinates come in pairs */
{
    return 16 + (fvf & D3DFVF_DIFFUSE ? 4 : 0) + (fvf & D3DFVF_SPECULAR ? 4 : 0) + (fvf >> 8 & 15) * 8;
}

static HRESULT x_Draw(DWORD type, DWORD fvf, const void *v, DWORD n, const WORD *x, DWORD indices)
{
    static const BYTE plain[7] = { 0, D3DDP2OP_POINTS, D3DDP2OP_LINELIST, D3DDP2OP_LINESTRIP, D3DDP2OP_TRIANGLELIST,
                                   D3DDP2OP_TRIANGLESTRIP, D3DDP2OP_TRIANGLEFAN };
    const DWORD size = xvertex(fvf), all = x ? indices : n;
    const DWORD count = type == D3DPT_LINELIST ? all / 2 : type == D3DPT_LINESTRIP ? all - 1 : type == D3DPT_TRIANGLELIST ? all / 3 :
                        type == D3DPT_POINTLIST ? 1 : all - 2;
    WORD *w;

    if (n > XVERTICES || size > 64)
        return DDERR_INVALIDPARAMS;
    if (xcount + n > XVERTICES || (xcount && fvf != xfvf))
        xflush();
    if (x) {
        w = xcommand(type == D3DPT_TRIANGLELIST ? D3DDP2OP_INDEXEDTRIANGLELIST2 : D3DDP2OP_INDEXEDTRIANGLESTRIP, count, 2 + indices * 2);
        w[0] = (WORD)xcount;
        memcpy(w + 1, x, indices * 2);
    } else {
        w = xcommand(plain[type], count, type == D3DPT_POINTLIST ? 4 : 2);
        if (type == D3DPT_POINTLIST)
            *w++ = (WORD)n;
        *w = (WORD)xcount;
    }
    xfvf = fvf;
    xsize = size;
    memcpy(xvertices + xcount * size, v, n * size);
    xcount += n;
    return D3D_OK;
}

/* ---------------------------------------------------------------- start */

static HRESULT WINAPI x_create(GUID *no, void **out, REFIID id, IUnknown *outer)
{
    static IDirectDraw7 *one;
    static const DDPIXELFORMAT none = { sizeof none, 0, 0, { 0 }, { 0 }, { 0 }, { 0 }, { 0 } };
    DDT d = { .op = DDT_START };
    DDT3D t = { .op = DDT3D_START };
    HRESULT hr;

    xdc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    if (ExtEscape(xdc, DDT_ESCAPE, sizeof d, (LPCSTR)&d, sizeof d, (LPSTR)&d) <= 0)
        return DDERR_NODRIVERSUPPORT;
    hr = xask(&t);
    if (FAILED(hr))
        return 0x80000000 | t.out[4];
    if (t.out[0] != 15 || t.out[1] != (t.out[2] & 0xFFFFFF) || t.out[3] != 21)
        return DDERR_INVALIDCAPS;
    d.op = DDT_MAP;
    d.a = 1;
    if (ExtEscape(xdc, DDT_ESCAPE, sizeof d, (LPCSTR)&d, sizeof d, (LPSTR)&d) <= 0 || d.result != DD_OK)
        return DDERR_CANTLOCKSURFACE;
    xvideo = (BYTE *)d.out[0];
    t = (DDT3D){ .op = DDT3D_CREATE, .levels = 1, .caps = DDSCAPS_SYSTEMMEMORY | DDSCAPS_EXECUTEBUFFER, .width = sizeof xcommands,
                 .height = 1, .format = none, .memory = (DWORD)xcommands, .pitch = { sizeof xcommands } };
    *out = &one;
    return xask(&t);
}

static DWORD xpixel(LONG x, LONG y)     /* of the target */
{
    DDSURFACEDESC2 d;
    IDirectDrawSurface7 *p = (IDirectDrawSurface7 *)&xtarget->level[0];
    const DWORD bytes = xtarget->f.dwRGBBitCount / 8;
    DWORD v = 0;
    if (SUCCEEDED(x_Lock(p, NULL, &d, DDLOCK_WAIT, NULL)))
        memcpy(&v, (BYTE *)d.lpSurface + y * d.lPitch + x * (LONG)bytes, bytes);
    x_Unlock(p, NULL);
    return v;
}

/* DirectX 8 and 9 keep vertices and indices in buffers, which the driver
 * knows by their handles: a square with a hole in the middle. */
static const char *x_buffers(void)
{
    static const DDPIXELFORMAT none = { sizeof none, 0, 0, { 8 }, { 0 }, { 0 }, { 0 }, { 0 } };
    const DWORD old = xcontext, white = xtarget->f.dwRGBBitCount == 16 ? 0xFFFF : 0xFFFFFF;
    struct { float x, y, z, rhw; DWORD c; } *v;
    static const WORD list[8][3] = { { 0, 1, 4 }, { 1, 5, 4 }, { 1, 3, 5 }, { 3, 7, 5 }, { 3, 2, 7 }, { 2, 6, 7 }, { 2, 0, 6 }, { 0, 4, 6 } };
    struct xsurface *vb, *ib;
    DDT3D t = { .op = DDT3D_OPEN, .a = (DWORD)xtarget->first, .flags = 4 };
    const char *wrong = NULL;
    DWORD *p;

    xflush();
    if (FAILED(xmake(DDSCAPS_SYSTEMMEMORY | DDSCAPS_EXECUTEBUFFER, 0, 1024, 1, &none, 1, &vb)) ||
        FAILED(xmake(DDSCAPS_SYSTEMMEMORY | DDSCAPS_EXECUTEBUFFER, 0, 1024, 1, &none, 1, &ib)) || FAILED(xask(&t)))
        return "buffers cannot be made";
    xcontext = t.out[0];
    v = (void *)(vb->memory + 40);      /* two vertices that are not used */
    for (int i = 0; i < 8; i++) {
        const float r = i < 4 ? 40 : 20;
        v[i].x = 60 + (i & 1 ? r : -r);
        v[i].y = 60 + (i & 2 ? r : -r);
        v[i].z = .5f;
        v[i].rhw = 1;
        v[i].c = 0xFFFFFFFF;
    }
    memcpy(ib->memory + 6, list, sizeof list);
    x_Clear(NULL, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0);
    x_SetRenderState(NULL, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    x_SetTextureStageState(NULL, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    p = xcommand(47, 1, 4);             /* SETVERTEXSHADER */
    p[0] = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
    p = xcommand(49, 1, 12);            /* SETSTREAMSOURCE */
    p[0] = 0, p[1] = (DWORD)vb->first + 1, p[2] = 20;
    p = xcommand(51, 1, 8);             /* SETINDICES */
    p[0] = (DWORD)ib->first + 1, p[1] = 2;
    p = xcommand(53, 1, 24);            /* DRAWINDEXEDPRIMITIVE: type, base, least, vertices, first, count */
    p[0] = D3DPT_TRIANGLELIST, p[1] = 2, p[2] = 0, p[3] = 8, p[4] = 3, p[5] = 8;
    if (FAILED(xflush()))
        wrong = "drawing from buffers";
    else if ((xpixel(30, 30) & 0xFFFFFF) != white || (xpixel(90, 60) & 0xFFFFFF) != white || xpixel(60, 60) & 0xFFFFFF ||
             xpixel(110, 60) & 0xFFFFFF)
        wrong = "the picture from buffers";
    xdestroy(vb);                       /* the driver must forget where it was */
    p = xcommand(53, 1, 24);
    p[0] = D3DPT_TRIANGLELIST, p[1] = 2, p[2] = 0, p[3] = 8, p[4] = 3, p[5] = 8;
    xflush();
    xdestroy(ib);
    t.op = DDT3D_CLOSE;
    t.a = xcontext;
    xask(&t);
    xcontext = old;
    return wrong;
}

/* Palettes mean nothing to the driver, but it must find the command after
 * their colours. These, read as commands, draw lines from vertices that are
 * not there (Rock Raiders). */
static const char *x_palettes(void)
{
    struct { float x, y, z, rhw; DWORD c; } v[4] = { { 100, 0, .5f, 1, 0xFFFFFFFF }, { 200, 0, .5f, 1, 0xFFFFFFFF },
                                                     { 100, 100, .5f, 1, 0xFFFFFFFF }, { 200, 100, .5f, 1, 0xFFFFFFFF } };
    DWORD *p;
    x_Clear(NULL, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0);
    p = xcommand(D3DDP2OP_SETPALETTE, 1, sizeof(D3DHAL_DP2SETPALETTE));
    p[0] = 1, p[1] = 0, p[2] = 1;
    p = xcommand(D3DDP2OP_UPDATEPALETTE, 2, 2 * 8 + (256 + 16) * 4);
    for (int k = 0; k < 2; k++) {
        const DWORD count = k ? 16 : 256;
        *p++ = (DWORD)k + 1;
        *p++ = count << 16;
        *p++ = 0x00101110;
        for (DWORD i = 1; i < count; i++)
            *p++ = 0x00F7F7F7 - (i << 16 | i << 8 | i);
    }
    x_SetTexture(NULL, 0, NULL);
    x_SetTextureStageState(NULL, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    x_SetTextureStageState(NULL, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    x_SetRenderState(NULL, D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    x_SetRenderState(NULL, D3DRENDERSTATE_ZENABLE, FALSE);
    x_Draw(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, v, 4, NULL, 0);
    if (FAILED(xflush()))
        return "commands after a palette";
    return (xpixel(60, 50) & 0xFFFFFF) || !(xpixel(150, 50) & 0xFFFFFF) ? "the picture after a palette" : NULL;
}

/* How older programs clear a depth buffer; the driver needs floats for it. */
static const char *x_depth_fill(void)
{
    DDT3D t = { .op = DDT3D_FILL, .a = (DWORD)xtarget->zb->first, .flags = DDBLT_DEPTHFILL | DDBLT_WAIT,
                .r = { 0, 0, (LONG)xtarget->w / 2, (LONG)xtarget->h }, .color = 0x4000 };
    struct { float x, y, z, rhw; DWORD c; } v[4] = { { 0, 0, .5f, 1, 0xFFFFFFFF }, { 200, 0, .5f, 1, 0xFFFFFFFF },
                                                     { 0, 100, .5f, 1, 0xFFFFFFFF }, { 200, 100, .5f, 1, 0xFFFFFFFF } };
    x_Clear(NULL, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0);
    xflush();
    if (FAILED(xask(&t)) || t.handled != 1)
        return "the depth fill";
    x_SetRenderState(NULL, D3DRENDERSTATE_ZENABLE, TRUE);
    x_SetRenderState(NULL, D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    x_SetTexture(NULL, 0, NULL);
    x_SetTextureStageState(NULL, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    x_SetTextureStageState(NULL, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    x_SetRenderState(NULL, D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    x_Draw(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, v, 4, NULL, 0);
    return (xpixel(60, 50) & 0xFFFFFF) || !(xpixel(180, 50) & 0xFFFFFF) ? "the depth fill's depth" : NULL;
}

static const char *x_gdi(void)
{
    const BOOL white = PatBlt(xdc, 8, 8, 32, 32, WHITENESS) && GetPixel(xdc, 8, 8) == 0xFFFFFF && GetPixel(xdc, 39, 39) == 0xFFFFFF;
    x_Clear(NULL, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x123456, 1, 0);
    xflush();
    return white && PatBlt(xdc, 8, 8, 32, 32, BLACKNESS) && !GetPixel(xdc, 8, 8) && !GetPixel(xdc, 39, 39) ? NULL : "GDI's square";
}

/* What a broken or an evil program can do: the driver must refuse, and go on. */
static const char *x_bad_calls(void)
{
    static const DWORD places[] = { 0x10, 0x7FFE0000, 0x90000000, 0xFFFFF000 };
    static double keep = 3.25;
    DWORD draw[2] = { D3DDP2OP_TRIANGLELIST | 40 << 16, 0 };
    WORD was = 0x027F, now = 0;         /* 53 bits, no exceptions */
    double got = 0;

    xflush();
    for (int i = 0; i < 4; i++) {
        DDT3D t = { .op = DDT3D_DRAW, .a = xcontext, .bytes = 6, .vertices = places[i], .count = 120,
                    .fvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2, .width = 40, .states = (DWORD)xstates };
        memcpy(xcommands, draw, 6);
        if (SUCCEEDED(xask(&t)))
            return "vertices where there are none";
    }
    {   /* states for a place where nobody can write */
        DDT3D t = { .op = DDT3D_DRAW, .a = xcontext, .bytes = 12, .vertices = (DWORD)xvertices,
                    .states = (DWORD)VirtualAlloc(NULL, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READONLY) };
        DWORD state[3] = { D3DDP2OP_RENDERSTATE | 1 << 16, D3DRENDERSTATE_ZENABLE, 1 };
        memcpy(xcommands, state, 12);
        if (SUCCEEDED(xask(&t)))
            return "states without memory for them";
    }
    if (xstates[D3DRENDERSTATE_ZFUNC] != D3DCMP_LESSEQUAL)
        return "the states do not come back";
    /* the driver uses the FPU for this; its caller must not see that */
    x_Clear(NULL, 0, NULL, D3DCLEAR_ZBUFFER, 0, .5f, 0);
    __asm__ volatile("fldcw %0; fldl %1" : : "m"(was), "m"(keep) : "st");
    if (FAILED(xflush()))
        return "no clear";
    __asm__ volatile("fstpl %0; fnstcw %1" : "=m"(got), "=m"(now) : : "st");
    return got != keep || (now & 0xF3F) != (was & 0xF3F) ? "the FPU has other contents" : NULL;
}

#undef IDirectDraw7_CreateSurface
#undef IDirectDraw7_QueryInterface
#undef IDirectDraw7_RestoreDisplayMode
#undef IDirectDraw7_SetCooperativeLevel
#undef IDirectDraw7_SetDisplayMode
#undef IDirectDrawSurface7_AddAttachedSurface
#undef IDirectDrawSurface7_AddRef
#undef IDirectDrawSurface7_Blt
#undef IDirectDrawSurface7_GetAttachedSurface
#undef IDirectDrawSurface7_GetCaps
#undef IDirectDrawSurface7_Lock
#undef IDirectDrawSurface7_Release
#undef IDirectDrawSurface7_SetColorKey
#undef IDirectDrawSurface7_Unlock
#undef IDirect3D7_CreateDevice
#undef IDirect3D7_EnumZBufferFormats
#undef IDirect3DDevice7_BeginScene
#undef IDirect3DDevice7_EndScene
#undef IDirect3DDevice7_Clear
#undef IDirect3DDevice7_DrawIndexedPrimitive
#undef IDirect3DDevice7_DrawPrimitive
#undef IDirect3DDevice7_SetRenderState
#undef IDirect3DDevice7_SetRenderTarget
#undef IDirect3DDevice7_SetTexture
#undef IDirect3DDevice7_SetTextureStageState
#undef IDirect3DDevice7_SetTransform
#undef IDirect3DDevice7_SetViewport
#define IDirectDraw7_CreateSurface          x_CreateSurface
#define IDirectDraw7_QueryInterface(p, id, to) (*(to) = (p), D3D_OK)
#define IDirectDraw7_RestoreDisplayMode(p)  ((void)0)
#define IDirectDraw7_SetCooperativeLevel(p, w, f) ((void)(w), D3D_OK)
#define IDirectDraw7_SetDisplayMode(p, w, h, b, r, f) D3D_OK
#define IDirectDrawSurface7_AddAttachedSurface x_AddAttachedSurface
#define IDirectDrawSurface7_AddRef          x_AddRef
#define IDirectDrawSurface7_Blt             x_Blt
#define IDirectDrawSurface7_GetAttachedSurface x_GetAttachedSurface
#define IDirectDrawSurface7_GetCaps         x_GetCaps
#define IDirectDrawSurface7_Lock            x_Lock
#define IDirectDrawSurface7_Release         x_Release
#define IDirectDrawSurface7_SetColorKey     x_SetColorKey
#define IDirectDrawSurface7_Unlock          x_Unlock
#define IDirect3D7_CreateDevice             x_CreateDevice
#define IDirect3D7_EnumZBufferFormats       x_EnumZBufferFormats
#define IDirect3DDevice7_BeginScene(p)      D3D_OK
#define IDirect3DDevice7_EndScene(p)        xflush()
#define IDirect3DDevice7_Clear              x_Clear
#define IDirect3DDevice7_DrawIndexedPrimitive(p, type, fvf, v, n, x, m, f) x_Draw(type, fvf, v, n, x, m)
#define IDirect3DDevice7_DrawPrimitive(p, type, fvf, v, n, f) x_Draw(type, fvf, v, n, NULL, 0)
#define IDirect3DDevice7_SetRenderState     x_SetRenderState
#define IDirect3DDevice7_SetRenderTarget    x_SetRenderTarget
#define IDirect3DDevice7_SetTexture         x_SetTexture
#define IDirect3DDevice7_SetTextureStageState x_SetTextureStageState
#define IDirect3DDevice7_SetTransform       x_SetTransform
#define IDirect3DDevice7_SetViewport        x_SetViewport
