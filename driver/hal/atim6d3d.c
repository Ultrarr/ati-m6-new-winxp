/* ATIM6DD.DLL and, on Windows XP, ATIM6XP.DLL: Direct3D, a DirectX 7 style
 * driver (DrawPrimitives2 and surface handles) for the 3D engine of the R100
 * family. On Windows XP all this runs in the kernel; xp/ddraw.c stands between
 * the system and what floats or reads the program's memory here.
 *
 * The runtime transforms and clips. A call of DrawPrimitives2 brings a list
 * of commands: states are only noted, the registers that differ are written
 * before the next triangle, and the vertices are copied into packets as they
 * are: the chip takes Direct3D's own layout, and does the culling and the
 * triangle setup.
 *
 * Registers from the headers of the MIT-licensed DRM, Mesa and X.org
 * drivers.
 * SPDX-License-Identifier: MIT */
#include <initguid.h>
#include "m6hal.h"
#include "m6glhal.h"

/* missing in MinGW's headers */
#ifndef ATIM6XP
struct _DDHAL_CREATESURFACEEXDATA {
    DWORD dwFlags;
    LPDDRAWI_DIRECTDRAW_LCL lpDDLcl;
    LPDDRAWI_DDRAWSURFACE_LCL lpDDSLcl;
    HRESULT ddRVal;
};
struct _DDHAL_DESTROYDDLOCALDATA {
    DWORD dwFlags;
    LPDDRAWI_DIRECTDRAW_LCL pDDLcl;
    HRESULT ddRVal;
};
#endif
struct _D3DHAL_VALIDATETEXTURESTAGESTATEDATA {
    ULONG_PTR dwhContext;
    DWORD dwFlags;
    ULONG_PTR dwReserved;
    DWORD dwNumPasses;
    HRESULT ddrval;
};
#define MISC2_CREATESURFACEEX   2
#define MISC2_GETDRIVERSTATE    4
#define MISC2_DESTROYDDLOCAL    8
#define CB3_VALIDATE            4
#define CB3_DRAWPRIMITIVES2     8
#define CONTEXT_BAD             0x200
#define COMMAND_UNPARSED        MAKE_DDHRESULT(3000)
typedef HRESULT (CALLBACK *PARSE_UNKNOWN)(void *command, void **next);

/* DirectX 8's part of the driver interface. GetDriverInfo asks for it with
 * the GUID of the stereo modes and dwMagic where their height would be. */
typedef struct { DWORD dwReserved, dwMagic, dwType, dwExpectedSize; } INFO2;
#define INFO2_MAGIC             0xFFFFFFFF
#define INFO2_CAPS8             1
#define INFO2_FORMAT_COUNT      2
#define INFO2_FORMAT            3
#define OUR_DDPF_D3DFORMAT      0x00200000      /* dwFourCC is a D3DFORMAT; dwRBitMask what it can be used for */
#define FOR_TEXTURES            0x001
#define FOR_CUBES               0x004
#define FOR_TARGETS             0x018   /* with a screen of another format, or the same */
#define FOR_DEPTH               0x0C0   /* with a target of any size of pixels */
#define FOR_SCREENS             0xC00   /* and accelerated there */
#define MAX_POINT               256
#define POINT_SIZE              154     /* D3DRS_POINTSIZE and its neighbours; floats but the third */
#define POINT_LEAST             155
#define POINT_SPRITES           156
#define POINT_MOST              166
typedef struct {
    DWORD DeviceType, AdapterOrdinal, Caps, Caps2, Caps3, PresentationIntervals, CursorCaps, DevCaps, PrimitiveMiscCaps,
          RasterCaps, ZCmpCaps, SrcBlendCaps, DestBlendCaps, AlphaCmpCaps, ShadeCaps, TextureCaps, TextureFilterCaps,
          CubeTextureFilterCaps, VolumeTextureFilterCaps, TextureAddressCaps, VolumeTextureAddressCaps, LineCaps,
          MaxTextureWidth, MaxTextureHeight, MaxVolumeExtent, MaxTextureRepeat, MaxTextureAspectRatio, MaxAnisotropy;
    float MaxVertexW, GuardBandLeft, GuardBandTop, GuardBandRight, GuardBandBottom, ExtentsAdjust;
    DWORD StencilCaps, FVFCaps, TextureOpCaps, MaxTextureBlendStages, MaxSimultaneousTextures, VertexProcessingCaps,
          MaxActiveLights, MaxUserClipPlanes, MaxVertexBlendMatrices, MaxVertexBlendMatrixIndex;
    float MaxPointSize;
    DWORD MaxPrimitiveCount, MaxVertexIndex, MaxStreams, MaxStreamStride, VertexShaderVersion, MaxVertexShaderConst,
          PixelShaderVersion;
    float MaxPixelShaderValue;
} CAPS8;
enum { D3DDP2OP_DELETEVERTEXSHADER = 46, D3DDP2OP_SETVERTEXSHADER, D3DDP2OP_SETSTREAMSOURCE = 49, D3DDP2OP_SETSTREAMSOURCEUM,
       D3DDP2OP_SETINDICES, D3DDP2OP_DRAWPRIMITIVE, D3DDP2OP_DRAWINDEXEDPRIMITIVE, D3DDP2OP_DELETEPIXELSHADER = 55,
       D3DDP2OP_SETPIXELSHADER, D3DDP2OP_CLIPPEDTRIANGLEFAN = 58, D3DDP2OP_DRAWPRIMITIVE2, D3DDP2OP_DRAWINDEXEDPRIMITIVE2 };
typedef struct { DWORD stream, buffer, stride; } STREAM8;
typedef struct { DWORD stream, stride; } STREAM8_UM;
typedef struct { DWORD buffer, stride; } INDICES8;
typedef struct { DWORD type, first, count; } DRAW8;                     /* D3DDP2OP_DRAWPRIMITIVE, or 2: first in bytes */
typedef struct { DWORD type; int base; DWORD least, vertices, first, count; } INDEXED8;     /* the same */
typedef struct { DWORD first, edges, count; } CLIPPED8;                 /* first in bytes */
#define OP_MULTIPLYADD          25      /* the third argument + the first * the second */
#define OP_LERP                 26      /* the first, as far as the third says, else the second */
#define COLORARG0               26
#define ALPHAARG0               27

/* PP_CNTL */
#define PP_SCISSOR      (1u << 1)
#define PP_TEX(n)       (1u << (4 + (n)))
#define PP_BLEND(n)     (1u << (12 + (n)))
#define PP_SPECULAR     (1u << 21)
#define PP_FOG          (1u << 22)
#define PP_ALPHA_TEST   (1u << 23)
#define PP_BUMP(n)      (1u << 26 | (DWORD)(n) << 27)   /* unit 2 shifts the coordinates of this one */
#define PP_BUMP_BITS    (7u << 26)
#define FOG_FROM_VERTEX (3u << 25)      /* PP_FOG_COLOR: the specular colour's alpha */
#define KEY_UNEQUAL     (2u << 16)      /* PP_MISC: texels of the key's colour are not drawn */
/* PP_TXFILTER */
#define TF_MAG_LINEAR   (1u << 0)
#define TF_MIN(f)       ((DWORD)(f) << 1)   /* 1 linear, 2 with levels, +1 between them, +4 linear in them */
#define TF_BIAS(b)      ((DWORD)(b) << 8)
#define TF_ANISO(n)     ((DWORD)(n) << 5)   /* 1 << n texels in a row at most */
#define TF_LEVELS(n)    ((DWORD)(n) << 16)
#define TF_YUV          (1u << 20)
#define TF_CLAMP_S(m)   ((DWORD)(m) << 23)
#define TF_CLAMP_T(m)   ((DWORD)(m) << 27)
/* PP_TXFORMAT */
#define TX_ALPHA        (1u << 6)
#define TX_ODD_SIZE     (1u << 7)       /* the size is in PP_TEX_SIZE */
#define TX_ROUTE(n)     ((DWORD)(n) << 24)  /* which of the vertex's coordinates */
#define TX_KEY          (1u << 29)
#define TX_CUBE         (1u << 30)      /* the vertex's three coordinates are a direction */
#define TX_PERSPECTIVE  (1u << 31)
/* the units' arithmetic: PP_TXCBLEND, PP_TXABLEND. Three arguments, each
 * the colour (even) or the alpha (odd) of something */
enum { FROM_ZERO = 0, FROM_CURRENT = 2, FROM_DIFFUSE = 4, FROM_SPECULAR = 6, FROM_FACTOR = 8, FROM_TEXTURE = 10 };
#define FROM_ALPHA      1
#define FROM_INVERTED   0x100
#define FROM_ONE        (FROM_ZERO | FROM_INVERTED)
#define TB_ADD          (0u << 18)      /* A * B + C */
#define TB_SUBTRACT     (1u << 18)      /* A * B - C */
#define TB_ADDSIGNED    (2u << 18)      /* A * B + C - 1/2 */
#define TB_BLEND        (3u << 18)      /* A * (1 - C) + B * C */
#define TB_DOT3         (4u << 18)
#define TB_SCALE(n)     ((DWORD)(n) << 21)  /* 1: twice, 2: four times */
#define TB_CLAMP        (1u << 23)
#define SE_ZBIAS        (7u << 16)      /* of points, lines and triangles */
#define SE_ZBIAS_TRIANGLES (4u << 16)
/* RB3D_CNTL */
#define RB_BLEND        (1u << 0)
#define RB_PLANE_MASK   (1u << 1)
#define RB_DITHER       (1u << 2)
#define RB_ROUND        (1u << 3)
#define RB_STENCIL      (1u << 7)
#define RB_Z            (1u << 8)
#define RB_FORMAT(f)    ((DWORD)(f) << 10)
#define RB_ZBLOCK16     (1u << 15)
/* RB3D_ZSTENCILCNTL */
#define ZS_Z24          2u
#define ZS_W16          7u              /* instead W, as floating point numbers */
#define ZS_W24          9u
#define DIVIDE_W        (1u << 12)      /* SE_COORD_FMT: by SE_W_SCALE */
#define ZS_Z_TEST(f)    ((DWORD)(f) << 4)
#define ZS_S_TEST(f)    ((DWORD)(f) << 12)
#define ZS_FAIL(o)      ((DWORD)(o) << 16)
#define ZS_PASS(o)      ((DWORD)(o) << 20)
#define ZS_ZFAIL(o)     ((DWORD)(o) << 24)
#define ZS_Z_WRITE      (1u << 30)
/* SE_CNTL */
#define SE_CCW_SOLID    (3u << 1)       /* the front is what runs clockwise */
#define SE_CW_SOLID     (3u << 3)
#define SE_FLAT_FIRST   (0u << 6)       /* flat shading takes the first vertex's colours */
#define SE_COLORS(m)    ((m) << 8 | (m) << 10 | (m) << 12)  /* 1 flat, 2 Gouraud: diffuse, alpha, specular */
#define SE_FOG_GOURAUD  (2u << 14)
#define SE_ROUND        (1u << 28 | 1u << 30)   /* to 1/8 of a pixel; the centres are Direct3D's */
#define SE_CENTRES_GL   (1u << 27)      /* they are between the whole numbers */
/* SE_VTX_FMT, in the order of the vertex: X Y Z W, colours, coordinates */
#define VF_XYZW         0x80000001u
#define VF_COLOR        0x00000008u
#define VF_SPECULAR     0x00000040u
static const DWORD VF_ST[3] = { 0x080, 0x100, 0x400 }, VF_Q[3] = { 0x4000, 0x200, 0x800 };
/* SE_VF_CNTL */
enum { POINT_LIST = 1, LINES, LINE_STRIP, TRIANGLES, FAN, STRIP };
#define VC_INDEXED      0x190u          /* indices follow, the vertices are in the arrays */
#define VC_INLINE       0x1B0u          /* the vertices follow; as the R100 has them; B G R A in memory */

#define LEVELS 12                       /* 2048 to 1 */
#define UNITS 3

#ifndef ATIM6XP         /* there they are in xp/disp.c */
void *memset(void *d, int c, size_t n)
{
    BYTE *p = d;
    __asm__ volatile("rep stosb" : "+D"(p), "+c"(n) : "a"(c) : "memory");
    return d;
}
void *memcpy(void *d, const void *s, size_t n)
{
    void *p = d;
    DWORD w = n / 4;
    __asm__ volatile("rep movsl" : "+D"(p), "+S"(s), "+c"(w) : : "memory");
    w = n & 3;
    __asm__ volatile("rep movsb" : "+D"(p), "+S"(s), "+c"(w) : : "memory");
    return d;
}
#endif

/* ------------------------------------------------------------ formats */

/* bits of a texel; the compressed ones have blocks of 4 x 4 */
typedef struct { DWORD bits, a, r, g, b, chip, fourcc, d3d8; } FORMAT;
#define GREY    128             /* one number for all three colours; not for the chip */
#define CHIP_I8 32              /* the chip's 0, which stands for no texture here */
#define CHIP_YUY2 10              /* YUY2 and UYVY: two texels share their colour */
#define CHIP_UYVY 11
#define DUDV    18              /* no colours: how far to shift the next stage's coordinates */
static const FORMAT texture_formats[] = {
    { 16, 0,          0xF800,   0x07E0, 0x001F, 4, 0, 23 },
    { 16, 0,          0x7C00,   0x03E0, 0x001F, 3, 0, 24 },
    { 16, 0x8000,     0x7C00,   0x03E0, 0x001F, 3, 0, 25 },
    { 16, 0xF000,     0x0F00,   0x00F0, 0x000F, 5, 0, 26 },
    { 32, 0xFF000000, 0xFF0000, 0xFF00, 0x00FF, 6, 0, 21 },
    { 32, 0,          0xFF0000, 0xFF00, 0x00FF, 6, 0, 22 },
    { 8,  0,          0xE0,     0x1C,   0x03,   2, 0, 27 },
    { 4, 1, 0, 0, 0, 12, MAKEFOURCC('D', 'X', 'T', '1'), 0 },
    { 8, 1, 0, 0, 0, 14, MAKEFOURCC('D', 'X', 'T', '2'), 0 },
    { 8, 1, 0, 0, 0, 14, MAKEFOURCC('D', 'X', 'T', '3'), 0 },
    { 8, 1, 0, 0, 0, 15, MAKEFOURCC('D', 'X', 'T', '4'), 0 },
    { 8, 1, 0, 0, 0, 15, MAKEFOURCC('D', 'X', 'T', '5'), 0 },
    { 16, 0, 0, 0, 0, CHIP_YUY2, MAKEFOURCC('Y', 'U', 'Y', '2'), 0 },
    { 16, 0, 0, 0, 0, CHIP_UYVY, MAKEFOURCC('U', 'Y', 'V', 'Y'), 0 },
    { 16, 0,          0xFF,     0xFF00, 0, DUDV, 0, 60 },
    /* These only DirectX 8 is told of: DDRAW of Windows 98 creates such
     * textures, but does not copy to them from system memory. */
    { 8,  0,          0xFF, 0, 0, CHIP_I8 | GREY, 0, 50 },
    { 8,  0xFF,       0,    0, 0, CHIP_I8 | GREY, 0, 28 },
    { 16, 0xFF00,     0xFF, 0, 0, 1 | GREY, 0, 51 },
};
#define NFORMATS (sizeof texture_formats / sizeof *texture_formats)
#define NOLD (NFORMATS - 3)             /* those of the older interfaces */

static BOOL in_blocks(const FORMAT *f) { return f->fourcc && f->bits < 16; }

/* the depth formats, by D3DFORMAT: D16, D24S8, D24X8 */
static const struct { DWORD d3d8, bits, mask, stencil; } depth_formats[] = {
    { 80, 16, 0xFFFF, 0 }, { 75, 32, 0xFFFFFF, 0xFF000000 }, { 77, 32, 0xFFFFFF, 0 },
};
#define NDEPTHS (sizeof depth_formats / sizeof *depth_formats)

static void describe_format(DDPIXELFORMAT *p, const FORMAT *f)
{
    memset(p, 0, sizeof *p);
    p->dwSize = sizeof *p;
    if (f->fourcc) {
        p->dwFlags = DDPF_FOURCC;
        p->dwFourCC = f->fourcc;
        return;
    }
    p->dwRGBBitCount = f->bits;
    if (f->chip & GREY && !f->r) {
        p->dwFlags = DDPF_ALPHA;        /* its depth is where the others have their bits */
        return;
    }
    p->dwFlags = (f->chip & GREY ? DDPF_LUMINANCE : f->chip == DUDV ? DDPF_BUMPDUDV : DDPF_RGB) | (f->a ? DDPF_ALPHAPIXELS : 0);
    p->dwRBitMask = f->r;
    p->dwGBitMask = f->g;
    p->dwBBitMask = f->b;
    p->dwRGBAlphaBitMask = f->a;
}

static void describe_depth(DDPIXELFORMAT *p, int n)
{
    memset(p, 0, sizeof *p);
    p->dwSize = sizeof *p;
    p->dwFlags = DDPF_ZBUFFER | (depth_formats[n].stencil ? DDPF_STENCILBUFFER : 0);
    p->dwZBufferBitDepth = depth_formats[n].bits;
    p->dwZBitMask = depth_formats[n].mask;
    p->dwStencilBitDepth = depth_formats[n].stencil ? 8 : 0;
    p->dwStencilBitMask = depth_formats[n].stencil;
}

/* DirectX 8 may name a format by its number: as the older ones describe it. */
static const DDPIXELFORMAT *plain(const DDPIXELFORMAT *p)
{
    static DDPIXELFORMAT old[NFORMATS + NDEPTHS];
    if (!(p->dwFlags & OUR_DDPF_D3DFORMAT))
        return p;
    for (DWORD i = 0; i < NFORMATS + NDEPTHS; i++) {
        const DWORD number = i >= NFORMATS ? depth_formats[i - NFORMATS].d3d8 :
                             texture_formats[i].fourcc ? texture_formats[i].fourcc : texture_formats[i].d3d8;
        if (number != p->dwFourCC)
            continue;
        if (!old[i].dwSize && i < NFORMATS)
            describe_format(&old[i], &texture_formats[i]);
        else if (!old[i].dwSize)
            describe_depth(&old[i], (int)(i - NFORMATS));
        return &old[i];
    }
    return p;
}

static const FORMAT *find_format(const DDPIXELFORMAT *p)
{
    if (p->dwFlags & DDPF_FOURCC) {
        for (DWORD i = 0; i < NFORMATS; i++)
            if (texture_formats[i].fourcc && texture_formats[i].fourcc == p->dwFourCC)
                return &texture_formats[i];
        return NULL;
    }
    if (p->dwFlags & (DDPF_PALETTEINDEXED8 | DDPF_ZBUFFER))
        return NULL;
    if (p->dwFlags & DDPF_ALPHA)
        return p->dwAlphaBitDepth == 8 ? &texture_formats[NOLD + 1] : NULL;
    if (!(p->dwFlags & (DDPF_RGB | DDPF_LUMINANCE | DDPF_BUMPDUDV)))
        return NULL;
    for (DWORD i = 0; i < NFORMATS; i++) {
        const FORMAT *f = &texture_formats[i];
        if (!(p->dwFlags & DDPF_LUMINANCE) != !(f->chip & GREY) || !(p->dwFlags & DDPF_BUMPDUDV) != (f->chip != DUDV))
            continue;
        if (f->bits == p->dwRGBBitCount && f->r == p->dwRBitMask && f->g == p->dwGBitMask && f->b == p->dwBBitMask &&
            f->a == (p->dwFlags & DDPF_ALPHAPIXELS ? p->dwRGBAlphaBitMask : 0))
            return f;
    }
    return NULL;
}

static DDPIXELFORMAT desktop;

const DDPIXELFORMAT *format_of(LPDDRAWI_DDRAWSURFACE_LCL s)
{
    if (HAS_FORMAT(s))
        return plain(&s->lpGbl->ddpfSurface);
    if (desktop.dwRGBBitCount != m6->bpp) {
        desktop.dwSize = sizeof desktop;
        desktop.dwFlags = DDPF_RGB | (m6->bpp == 8 ? DDPF_PALETTEINDEXED8 : 0);
        desktop.dwRGBBitCount = m6->bpp;
        desktop.dwRBitMask = m6->bpp == 16 ? 0xF800 : 0xFF0000;
        desktop.dwGBitMask = m6->bpp == 16 ? 0x07E0 : 0x00FF00;
        desktop.dwBBitMask = m6->bpp == 16 ? 0x001F : 0x0000FF;
    }
    return &desktop;
}

/* Where the CPU finds a surface: Windows XP gives the place in the video
 * memory, or an address when it is not there. */
static BYTE *pixels_of(LPDDRAWI_DDRAWSURFACE_LCL l)
{
#ifdef ATIM6XP
    if (!(l->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY))
        return (BYTE *)m6->fb_lin + l->lpGbl->fpVidMem;
#endif
    return (BYTE *)l->lpGbl->fpVidMem;
}

/* the chip's number for a format it can draw to, or 0 */
static DWORD target_format(const DDPIXELFORMAT *p)
{
    const FORMAT *f = find_format(p);
    return !f || f->chip == 2 || f->chip == DUDV || f->chip & GREY || f->fourcc ? 0 : f->chip == 5 ? 15 : f->chip;
}

/* Depth buffers have 16 bits, or 24 and perhaps 8 of stencil on top. */
static BOOL depth_format(const DDPIXELFORMAT *p)
{
    if (!(p->dwFlags & DDPF_ZBUFFER))
        return FALSE;
    if (p->dwFlags & DDPF_STENCILBUFFER)
        return p->dwZBufferBitDepth == 32 && p->dwStencilBitDepth == 8 &&
               (p->dwZBitMask == 0xFFFFFF || p->dwZBitMask == 0xFFFFFF00);
    return p->dwZBufferBitDepth == 16 || p->dwZBufferBitDepth == 32;
}

static const FORMAT *compressed(LPDDRAWI_DDRAWSURFACE_LCL s)
{
    const DDPIXELFORMAT *p = format_of(s);
    const FORMAT *f = p->dwFlags & DDPF_FOURCC ? find_format(p) : NULL;
    return f && in_blocks(f) ? f : NULL;
}

DWORD bytes_of(LPDDRAWI_DDRAWSURFACE_LCL s)
{
    const DDPIXELFORMAT *p = format_of(s);
    if (p->dwFlags & DDPF_FOURCC) {     /* these do not say how many bits they have */
        const FORMAT *f = find_format(p);
        return f && !in_blocks(f) ? f->bits / 8 : 0;
    }
    return (s->ddsCaps.dwCaps & DDSCAPS_ZBUFFER ? p->dwZBufferBitDepth : p->dwRGBBitCount) / 8;
}

BOOL d3d_can_create(LPDDSURFACEDESC s)
{
    const DDPIXELFORMAT *p = plain(&s->ddpfPixelFormat);
    if (s->ddsCaps.dwCaps & DDSCAPS_ZBUFFER) {
        if (s->dwFlags & DDSD_PIXELFORMAT)
            return depth_format(p);
        return !(s->dwFlags & DDSD_ZBUFFERBITDEPTH) || s->dwZBufferBitDepth == 16 || s->dwZBufferBitDepth == 32;
    }
    if (!(s->dwFlags & DDSD_PIXELFORMAT))
        return m6->bpp != 8;
    if (s->ddsCaps.dwCaps & DDSCAPS_TEXTURE && !find_format(p))
        return FALSE;
    return !(s->ddsCaps.dwCaps & DDSCAPS_3DDEVICE) || target_format(p);
}

/* ----------------------------------------------------------- surfaces */

/* What a handle stands for. Handles are small numbers that each DirectDraw
 * object of each process counts for itself; they are kept in pages. */
typedef struct {
    LPDDRAWI_DDRAWSURFACE_LCL lcl;
    BYTE chip;                  /* the texture format; 0: no texture for the chip */
    BYTE alpha;                 /* the format has alpha */
    BYTE black;                 /* and nothing else */
    BYTE lw, lh;                /* log2 of width and height */
    BYTE odd;                   /* they are not both powers of 2 */
    BYTE levels;                /* that the chip can use */
    BYTE cube;                  /* it has faces: only their largest levels are used */
    BYTE face;                  /* of a cube map: its number + 1 */
    BYTE format;                /* in texture_formats, + 1 */
    BYTE host;                  /* texture in the extra heap */
    DWORD ofs;                  /* relative to the selected heap's mapping */
    /* What DirectX 8 needs of surfaces in system memory: on Windows 98 their
     * LCLs are gone when CreateSurfaceEx returns. On Windows XP they may be
     * with any interface: lcl is NULL. */
    const BYTE *at;
    LONG pitch;
    WORD w, h;
    DWORD below;                /* the handle of the next smaller level */
    DWORD cube_of;              /* of a face: the handle of the cube map */
} SURF;
#define PAGES 128
static struct { LPDDRAWI_DIRECTDRAW_LCL dd; DWORD pid, first, used; } pages[PAGES];
static SURF surfs[PAGES][256];
static BYTE page_at[64];        /* where the page of these handles was last */
static DWORD tick;

static SURF *find_surf(LPDDRAWI_DIRECTDRAW_LCL dd, DWORD pid, DWORD handle)
{
    DWORD first = handle & ~255u;
    BYTE *at = &page_at[handle >> 8 & 63];
    int i = *at;
    if (pages[i].first != first || pages[i].dd != dd || pages[i].pid != pid) {
        for (i = 0; pages[i].first != first || pages[i].dd != dd || pages[i].pid != pid;)
            if (++i == PAGES)
                return NULL;
        *at = (BYTE)i;
    }
    pages[i].used = ++tick;
    return &surfs[i][handle & 255];
}

/* a new page; when all are taken, the one not used for the longest time */
static SURF *add_surf(LPDDRAWI_DIRECTDRAW_LCL dd, DWORD pid, DWORD handle)
{
    int n = 0;
    SURF *s = find_surf(dd, pid, handle);
    if (s)
        return s;
    for (int i = 1; i < PAGES; i++)
        if (pages[i].used < pages[n].used)
            n = i;
    memset(surfs[n], 0, sizeof surfs[n]);
    pages[n].dd = dd;
    pages[n].pid = pid;
    pages[n].first = handle & ~255u;
    pages[n].used = ++tick;
    return &surfs[n][handle & 255];
}

static LPDDRAWI_DDRAWSURFACE_LCL next_level(LPDDRAWI_DDRAWSURFACE_LCL s)
{
    for (LPATTACHLIST a = s->lpAttachList; a; a = a->lpLink) {
        LPDDRAWI_DDRAWSURFACE_LCL n = a->lpAttached;
        if (n && n->ddsCaps.dwCaps & DDSCAPS_TEXTURE &&
            (n->lpGbl->wWidth < s->lpGbl->wWidth || n->lpGbl->wHeight < s->lpGbl->wHeight))
            return n;
    }
    return NULL;
}

#define FACES 6
static DWORD caps2_of(LPDDRAWI_DDRAWSURFACE_LCL s) { return s->lpSurfMore ? s->lpSurfMore->ddsCapsEx.dwCaps2 : 0; }

/* Face n of a cube map, in Direct3D's order: +X, -X, +Y, -Y, +Z, -Z. The
 * others are attached to the one that the program got. */
static LPDDRAWI_DDRAWSURFACE_LCL face_of(LPDDRAWI_DDRAWSURFACE_LCL s, int n)
{
    const DWORD bit = DDSCAPS2_CUBEMAP_POSITIVEX << n;
    for (LPATTACHLIST a = s->lpAttachList; a; a = a->lpLink)
        if (a->lpAttached && a->lpAttached->lpGbl->wWidth == s->lpGbl->wWidth &&
            (caps2_of(a->lpAttached) & DDSCAPS2_CUBEMAP_ALLFACES) == bit)
            return a->lpAttached;
    return caps2_of(s) & bit ? s : NULL;
}

static int log2_of(DWORD n)
{
    int l = 0;
    while (n >>= 1)
        l++;
    return l;
}

/* DirectDraw gives us the CPU mapping and the aperture address. PCI
 * boards use the fixed mapping made by the VxD and map_ring instead. */
#ifndef ATIM6XP
struct _DDHAL_UPDATENONLOCALHEAPDATA {
    LPDDRAWI_DIRECTDRAW_GBL lpDD;
    DWORD dwHeap;
    FLATPTR fpGARTLin, fpGARTDev;
    DWORD reserved;
    HRESULT ddRVal;
    LPDDHAL_UPDATENONLOCALHEAP UpdateNonLocalHeap;
};

static DWORD WINAPI update_heap(LPDDHAL_UPDATENONLOCALHEAPDATA d)
{
    DWORD gpu = d->fpGARTDev, lin = d->fpGARTLin;
    d->ddRVal = DDERR_INVALIDPARAMS;
    if (!m6->agp || d->dwHeap != 1 || !lin || !gpu || (gpu & 0xFFFF) || (lin & 4095) ||
        gpu - 1 > ~0u - M6_AGP_SIZE || lin - 1 > ~0u - M6_AGP_SIZE ||
        (gpu <= (rd(R_MC_FB_LOCATION) | 0xFFFF) && gpu + M6_AGP_SIZE - 1 >= (rd(R_MC_FB_LOCATION) << 16)))
        return HANDLED;
    engine_wait();
    m6->tex_lin = lin;
    m6->tex_gpu = gpu;
    m6->tex_bytes = M6_AGP_SIZE;
    m6->reinit = 1;
    d->ddRVal = DD_OK;
    return HANDLED;
}
#endif

static BOOL host_texture(DWORD lin)
{
    return lin - m6->tex_lin < m6->tex_bytes;
}

/* Bytes of a row of texels or blocks as programs have it in compressed
 * textures, then as the chip expects it, and how many there are. */
static DWORD tight_row(DWORD w, const FORMAT *f) { return in_blocks(f) ? (w + 3) / 4 * f->bits * 2 : w * f->bits / 8; }
static DWORD row_of(DWORD w, const FORMAT *f) { return (tight_row(w, f) + 31) & ~31u; }
static DWORD rows_of(DWORD h, const FORMAT *f) { return in_blocks(f) ? (h + 3) / 4 : h; }

static DWORD handle_of(LPDDRAWI_DDRAWSURFACE_LCL l) { return l && l->lpSurfMore ? l->lpSurfMore->dwSurfaceHandle : 0; }

/* The chip gets the address of the largest level alone: the others must
 * follow one behind the other, their rows filled up to 32 bytes. */
static void describe(SURF *s, LPDDRAWI_DDRAWSURFACE_LCL l)
{
    const FORMAT *f = find_format(format_of(l));
    DWORD w = l->lpGbl->wWidth, h = l->lpGbl->wHeight, end;

    s->lcl = SYSTEM_LCL_STAYS || !(l->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ? l : NULL;
    s->chip = s->levels = 0;
    s->at = l->lpGbl->fpVidMem || !(l->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ? pixels_of(l) : NULL;    /* Windows XP: it is gone */
    s->pitch = l->lpGbl->lPitch;
    s->w = l->lpGbl->wWidth;
    s->h = l->lpGbl->wHeight;
    s->format = f ? (BYTE)(f - texture_formats + 1) : 0;
    s->below = handle_of(next_level(l));
    s->cube = (caps2_of(l) & DDSCAPS2_CUBEMAP) != 0;
    if (!f || !s->lcl || !(l->ddsCaps.dwCaps & DDSCAPS_TEXTURE) || !w || !h || w > 2048 || h > 2048)
        return;
    s->odd = (w & (w - 1) || h & (h - 1)) != 0;
    if (s->odd && (s->cube || in_blocks(f)))
        return;
    s->lw = (BYTE)log2_of(w);
    s->lh = (BYTE)log2_of(h);
    s->alpha = f->a != 0;
    s->black = s->alpha && !f->r && !f->fourcc;
    s->host = host_texture(l->lpGbl->fpVidMem);
    DWORD base = s->host ? m6->tex_lin : VIDMEM_BASE;
    DWORD limit = s->host ? m6->tex_bytes : m6->vram;
    s->ofs = end = l->lpGbl->fpVidMem - base;
    if (end & 31)
        return;
    for (; l && s->levels < LEVELS; l = next_level(l), w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1) {
        LPDDRAWI_DDRAWSURFACE_GBL g = l->lpGbl;
        if (g->wWidth != w || g->wHeight != h || (!in_blocks(f) && (DWORD)g->lPitch != row_of(w, f)) ||
            g->fpVidMem - base != end || end >= limit || rows_of(h, f) * row_of(w, f) > limit - end)
            break;
        end += rows_of(h, f) * row_of(w, f);
        s->levels++;
        if (s->odd)
            break;
    }
    if (s->cube && w != h)
        return;
    if (s->levels)
        s->chip = (BYTE)(f->chip & ~GREY);
}

static struct context3d *owner; /* whose states the registers hold */

/* Windows 98 calls once for a chain: what is attached has handles of its own. */
static void remember(LPDDRAWI_DIRECTDRAW_LCL dd, DWORD pid, LPDDRAWI_DDRAWSURFACE_LCL l, DWORD first, int depth)
{
    DWORD h = l->lpSurfMore->dwSurfaceHandle;
    if (h) {
        SURF *s = add_surf(dd, pid, h);
        describe(s, l);
        s->cube_of = first;
        s->face = 0;
        for (int i = 0; s->cube && i < FACES; i++)
            if ((caps2_of(l) & DDSCAPS2_CUBEMAP_ALLFACES) == (DWORD)DDSCAPS2_CUBEMAP_POSITIVEX << i)
                s->face = (BYTE)(i + 1);
    }
    if (depth < 16)
        for (LPATTACHLIST a = l->lpAttachList; a; a = a->lpLink)
            if (a->lpAttached && a->lpAttached != l)
                remember(dd, pid, a->lpAttached, first, depth + 1);
}

static DWORD WINAPI CreateSurfaceEx(LPDDHAL_CREATESURFACEEXDATA d)
{
    remember(d->lpDDLcl, GetCurrentProcessId(), d->lpDDSLcl, handle_of(d->lpDDSLcl), 0);
    owner = NULL;
    texels_change();
    d->ddRVal = DD_OK;
    return HANDLED;
}

/* The last tile of a depth buffer still occupies its full 16 rows. */
static DWORD storage_rows(DWORD h, const FORMAT *f) { return f ? rows_of(h, f) : (h + 15) & ~15u; }

/* Textures are placed here and not by DDRAW: see describe(). So are depth
 * buffers: the chip arranges their pixels in tiles, which needs whole pages
 * and a multiple of 64 pixels by 16 rows.
 *
 * dwReserved1 marks a surface as ours; the first of a chain has the block. */
DWORD WINAPI CreateSurface(LPDDHAL_CREATESURFACEDATA d)
{
    LPDDRAWI_DDRAWSURFACE_LCL l = d->lplpSList[0];
    const DWORD caps = l->ddsCaps.dwCaps;
    const BOOL depth = (caps & DDSCAPS_ZBUFFER) != 0;
    ALIGNMENT a = { depth ? 4096 : 32, depth ? 4096 : 32, { 0, 0 } };
    const FORMAT *f = depth ? NULL : find_format(format_of(l));
    DWORD bytes = bytes_of(l), all = 0;
    LPVIDMEM heap = HEAP(d->lpDD), extra = NULL;
    DWORD limit = m6->vram;
    LONG unused;
    FLATPTR p;

    d->ddRVal = DD_OK;
#ifndef ATIM6XP
    if (caps & DDSCAPS_NONLOCALVIDMEM) {
        if (!m6->agp || !m6->tex_bytes || d->lpDD->vmiData.dwNumHeaps < 2 ||
            !(caps & DDSCAPS_TEXTURE) || caps & (DDSCAPS_3DDEVICE | DDSCAPS_ZBUFFER | DDSCAPS_LOCALVIDMEM |
            DDSCAPS_SYSTEMMEMORY | DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_OVERLAY)) {
            d->ddRVal = DDERR_INVALIDCAPS;
            return HANDLED;
        }
        heap++;
        limit = m6->tex_bytes;
    } else if (m6->pci_pt && d->lpDD->vmiData.dwNumHeaps > 1 && (caps & DDSCAPS_TEXTURE) &&
               !(caps & (DDSCAPS_3DDEVICE | DDSCAPS_ZBUFFER | DDSCAPS_LOCALVIDMEM | DDSCAPS_OVERLAY)) &&
               heap[1].fpStart == m6->tex_lin) {
        extra = heap + 1;
        if (limit < m6->tex_bytes)
            limit = m6->tex_bytes;
    }
#endif
    if (!(caps & (DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY)) && yuv_format(format_of(l)))
        return yuv_place(d, heap);
    if (!(caps & (DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER)) ||
        caps & (DDSCAPS_SYSTEMMEMORY | DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP) || (depth ? !bytes : !f))
        return NOTHANDLED;
    for (DWORD i = 0; i < d->dwSCnt; i++) {
        LPDDRAWI_DDRAWSURFACE_GBL g = d->lplpSList[i]->lpGbl;
        DWORD rows = storage_rows(g->wHeight, f);
        DWORD pitch = depth ? ((g->wWidth + 63) & ~63u) * bytes : row_of(g->wWidth, f);
        /* Check before multiplying so the whole chain fits without wrapping. */
        if (!pitch || !rows || rows > (limit - all) / pitch) {
            d->ddRVal = DDERR_OUTOFVIDEOMEMORY;
            return HANDLED;
        }
        g->lPitch = (LONG)pitch;
        all += pitch * rows;
    }
    p = heap ? HeapVidMemAllocAligned(heap, all, 1, &a, &unused) : 0;
    if (!p && extra) {
        heap = extra;
        p = HeapVidMemAllocAligned(heap, all, 1, &a, &unused);
    }
    if (!p) {
        d->ddRVal = DDERR_OUTOFVIDEOMEMORY;
        return HANDLED;
    }
    for (DWORD i = 0, at = p; i < d->dwSCnt; i++) {
        LPDDRAWI_DDRAWSURFACE_GBL g = d->lplpSList[i]->lpGbl;
        g->fpVidMem = at;
#ifdef ATIM6XP
        g->lpVidMemHeap = NULL;         /* DestroySurface() frees it, nobody else */
        g->fpHeapOffset = at;
#else
        g->lpVidMemHeap = heap->lpHeap;
#endif
        g->dwReserved1 = i ? 1 : p;
        at += (DWORD)g->lPitch * storage_rows(g->wHeight, f);
        /* DirectDraw wants the size of a compressed one here */
        if (!depth && in_blocks(f))
            g->lPitch = (LONG)(tight_row(g->wWidth, f) * rows_of(g->wHeight, f));
    }
    d->lpDDSurfaceDesc->lPitch = l->lpGbl->lPitch;
    d->lpDDSurfaceDesc->dwFlags |= !depth && in_blocks(f) ? DDSD_LINEARSIZE : DDSD_PITCH;
    return HANDLED;
}

/* ----------------------------------------------------------- contexts */

#define STATES 256
#define STAGE_STATES 32
#define ALPHA_OLD 0x100         /* our own ALPHAOP: the texture's alpha if it has any, else the vertex's */
typedef struct context3d {
    DWORD id;                   /* what the runtime knows it by; 0: free */
    DWORD pid, used;
    LPDDRAWI_DIRECTDRAW_LCL dd;
    LPDDRAWI_DDRAWSURFACE_LCL rt, zb;
    int vx, vy, vw, vh;         /* the viewport */
    DWORD rs[STATES];
    DWORD tss[UNITS][STAGE_STATES];
    /* a program of DirectX 8: the vertices come from a buffer, not with the call */
    BOOL dx8;
    BOOL opengl;                /* of ATIM6GL.DLL */
    DWORD fvf, stride, vertices, indices, wide;     /* the buffers' handles, and the bytes of an index */
    BOOL user;                  /* the vertices do come with the call */
    float w_near, w_far;        /* for a depth buffer that holds W */
} CONTEXT3D;
#define CONTEXTS 32
static CONTEXT3D contexts[CONTEXTS];
static DWORD next_id;

static BOOL drawable(LPDDRAWI_DDRAWSURFACE_LCL l)
{
    return l && target_format(format_of(l)) && l->lpGbl->fpVidMem - VIDMEM_BASE < m6->vram;
}

static DWORD WINAPI ContextCreate(LPD3DHAL_CONTEXTCREATEDATA d)
{
    CONTEXT3D *c = &contexts[0];
    for (int i = 0; i < CONTEXTS; i++) {
        if (!contexts[i].id) {
            c = &contexts[i];
            break;
        }
        if (contexts[i].used < c->used)
            c = &contexts[i];
    }
    if (!drawable(d->lpDDSLcl)) {
        d->ddrval = DDERR_INVALIDPIXELFORMAT;
        return HANDLED;
    }
    if (owner == c)
        owner = NULL;
    memset(c, 0, sizeof *c);
    c->id = ++next_id * CONTEXTS + (DWORD)(c - contexts);
    c->pid = GetCurrentProcessId();
    c->used = ++tick;
    c->dd = d->lpDDLcl;
    c->rt = d->lpDDSLcl;
    c->zb = d->lpDDSZLcl;
    c->vw = c->rt->lpGbl->wWidth;
    c->vh = c->rt->lpGbl->wHeight;
    c->rs[D3DRENDERSTATE_ZENABLE] = c->zb != NULL;
    c->rs[D3DRENDERSTATE_ZWRITEENABLE] = 1;
    c->rs[D3DRENDERSTATE_ZFUNC] = D3DCMP_LESSEQUAL;
    c->rs[D3DRENDERSTATE_FILLMODE] = D3DFILL_SOLID;
    c->rs[D3DRENDERSTATE_SHADEMODE] = D3DSHADE_GOURAUD;
    c->rs[D3DRENDERSTATE_CULLMODE] = D3DCULL_CCW;
    c->rs[D3DRENDERSTATE_SRCBLEND] = D3DBLEND_ONE;
    c->rs[D3DRENDERSTATE_DESTBLEND] = D3DBLEND_ZERO;
    c->rs[D3DRENDERSTATE_ALPHAFUNC] = D3DCMP_ALWAYS;
    c->rs[D3DRENDERSTATE_TEXTUREPERSPECTIVE] = 1;
    c->rs[D3DRENDERSTATE_TEXTUREFACTOR] = 0xFFFFFFFF;
    c->rs[D3DRENDERSTATE_STENCILFAIL] = c->rs[D3DRENDERSTATE_STENCILZFAIL] = c->rs[D3DRENDERSTATE_STENCILPASS] = D3DSTENCILOP_KEEP;
    c->rs[D3DRENDERSTATE_STENCILFUNC] = D3DCMP_ALWAYS;
    c->rs[COLOR_WRITES] = 15;
    c->rs[POINT_SIZE] = 0x3F800000;
    c->w_far = 1;
    c->dx8 = d->dwhContext == 4;        /* the runtime's version comes where the handle goes */
    c->rs[D3DRENDERSTATE_STENCILMASK] = c->rs[D3DRENDERSTATE_STENCILWRITEMASK] = 0xFFFFFFFF;
    for (int s = 0; s < UNITS; s++) {
        DWORD *t = c->tss[s];
        t[D3DTSS_COLOROP] = s ? D3DTOP_DISABLE : D3DTOP_MODULATE;
        t[D3DTSS_ALPHAOP] = s ? D3DTOP_DISABLE : D3DTOP_SELECTARG1;
        t[D3DTSS_COLORARG1] = t[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
        t[D3DTSS_COLORARG2] = t[D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
        t[D3DTSS_TEXCOORDINDEX] = (DWORD)s;
        t[D3DTSS_ADDRESSU] = t[D3DTSS_ADDRESSV] = D3DTADDRESS_WRAP;
        t[D3DTSS_MAGFILTER] = D3DTFG_POINT;
        t[D3DTSS_MINFILTER] = D3DTFN_POINT;
        t[D3DTSS_MIPFILTER] = c->dx8 ? 0 : D3DTFP_NONE;
    }
    d->dwhContext = c->id;
    d->ddrval = DD_OK;
    return HANDLED;
}

static CONTEXT3D *find_context(ULONG_PTR id)
{
    CONTEXT3D *c = &contexts[id % CONTEXTS];
    return id && c->id == id ? c : NULL;
}

static void free_context(CONTEXT3D *c)
{
    c->id = 0;
    if (owner == c)
        owner = NULL;
}

static DWORD WINAPI ContextDestroy(LPD3DHAL_CONTEXTDESTROYDATA d)
{
    CONTEXT3D *c = find_context(d->dwhContext);
    if (c)
        free_context(c);
    d->ddrval = DD_OK;
    return HANDLED;
}

static DWORD WINAPI ContextDestroyAll(LPD3DHAL_CONTEXTDESTROYALLDATA d)
{
    for (int i = 0; i < CONTEXTS; i++)
        if (contexts[i].pid == d->dwPID)
            free_context(&contexts[i]);
    d->ddrval = DD_OK;
    return HANDLED;
}

/* Programs write the blocks of a compressed texture one behind the other,
 * the chip reads rows of at least 32 bytes. They differ in the smallest
 * levels only, whose few blocks are moved around a lock. */
void blocks_for_lock(LPDDRAWI_DDRAWSURFACE_LCL l, BOOL locked)
{
    LPDDRAWI_DDRAWSURFACE_GBL g = l->lpGbl;
    const FORMAT *f = compressed(l);
    DWORD tight, row, rows;
    BYTE *p = pixels_of(l);

    if (!f || !g->dwReserved1 || !!l->dwReserved1 == !!locked)
        return;
    tight = tight_row(g->wWidth, f);
    row = row_of(g->wWidth, f);
    rows = rows_of(g->wHeight, f);
    if (tight == row)
        return;
    l->dwReserved1 = locked;
    if (locked)
        for (DWORD i = 1; i < rows; i++)
            memcpy(p + i * tight, p + i * row, tight);
    else
        while (--rows)
            memcpy(p + rows * row, p + rows * tight, tight);
}

/* A copy of blocks from one compressed texture in video memory to another. */
BOOL copy_blocks(LPDDRAWI_DDRAWSURFACE_LCL to, const RECTL *d, LPDDRAWI_DDRAWSURFACE_LCL from, const RECTL *s)
{
    const FORMAT *f = compressed(to);
    const DWORD block = f ? f->bits * 2 : 0;
    const BYTE *a;
    BYTE *b;
    DWORD ra, rb;

    if (!f || compressed(from) != f || (d->left | d->top | s->left | s->top) & 3 || !to->lpGbl->dwReserved1 ||
        !from->lpGbl->dwReserved1 || d->right - d->left != s->right - s->left || d->bottom - d->top != s->bottom - s->top)
        return FALSE;
    ra = row_of(from->lpGbl->wWidth, f);
    rb = row_of(to->lpGbl->wWidth, f);
    a = pixels_of(from) + (DWORD)s->top / 4 * ra + (DWORD)s->left / 4 * block;
    b = pixels_of(to) + (DWORD)d->top / 4 * rb + (DWORD)d->left / 4 * block;
    submit();
    engine_wait();
    for (DWORD n = rows_of((DWORD)(d->bottom - d->top), f); n; n--, a += ra, b += rb)
        memcpy(b, a, tight_row((DWORD)(d->right - d->left), f));
    return TRUE;
}

DWORD WINAPI DestroySurface(LPDDHAL_DESTROYSURFACEDATA d)
{
    LPDDRAWI_DDRAWSURFACE_LCL l = d->lpDDSurface;
    const DWORD pid = GetCurrentProcessId();

    overlay_hide(l);
    for (int i = 0; i < CONTEXTS; i++) {
        CONTEXT3D *c = &contexts[i];
        if (c->id && OF_PROCESS(c->pid, pid) && (c->rt == l || c->zb == l)) {
            if (c->rt == l)
                c->rt = NULL;
            if (c->zb == l)
                c->zb = NULL;
            if (owner == c)
                owner = NULL;
        }
    }
    /* the handle may be gone already */
    if (l->ddsCaps.dwCaps & (DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER | DDSCAPS_3DDEVICE))
        for (int i = 0; i < PAGES; i++)
            if (pages[i].dd && OF_PROCESS(pages[i].pid, pid))
                for (int n = 0; n < 256; n++)
                    if (surfs[i][n].lcl == l) {
                        surfs[i][n].lcl = NULL;
                        surfs[i][n].chip = 0;
                        owner = NULL;
                    }
    d->ddRVal = DD_OK;
    if (!l->lpGbl->dwReserved1)
        return NOTHANDLED;      /* DDRAW frees the memory */
    if (l->lpGbl->dwReserved1 != 1 && HEAP(d->lpDD)) {
#ifndef ATIM6XP
        if (host_texture(l->lpGbl->fpVidMem)) {
            engine_wait();      /* DDRAW may decommit these pages immediately */
            VidMemFree(l->lpGbl->lpVidMemHeap, l->lpGbl->dwReserved1);
        } else
#endif
            VidMemFree(HEAP(d->lpDD)->lpHeap, l->lpGbl->dwReserved1);
    }
    l->lpGbl->dwReserved1 = 0;
    return HANDLED;
}

static DWORD WINAPI DestroyDDLocal(LPDDHAL_DESTROYDDLOCALDATA d)
{
    DWORD pid = GetCurrentProcessId();
    for (int i = 0; i < PAGES; i++)
        if (pages[i].dd == d->pDDLcl && pages[i].pid == pid) {
            pages[i].dd = NULL;
            pages[i].used = 0;
        }
    d->ddRVal = DD_OK;
    return HANDLED;
}

/* ---------------------------------------------------------- registers */

int in_3d;
static int texels_changed;      /* the chip may still have old ones */

/* the registers that triangles need, with what they hold */
enum { MISC, FOGCOLOR, BLENDS, ZOFFSET, ZPITCH, ZSTENCIL, PPCNTL, RBCNTL, TARGET, EXTENT, TPITCH, SETUP, COORDS, KEYCLR,
       KEYMASK, STENCILREF, PLANE_BITS, WIDTH, BYPASS, CORNER, DASHES, SLOPE, OFFSET, SHIFT_U, SHIFT_V, W_SCALE,
       UNIT, UNIT_REGS = 7, CUBE = UNIT + UNITS * UNIT_REGS, CUBE_REGS = 6, SIZES = CUBE + UNITS * CUBE_REGS,
       NREGS = SIZES + UNITS * 2 };
enum { TXFILTER, TXFORMAT, TXOFFSET, TXCBLEND, TXABLEND, TXFACTOR, TXBORDER };  /* of a unit */
static const WORD reg_of[NREGS] = {
    R_PP_MISC, R_PP_FOG_COLOR, R_RB3D_BLENDCNTL, R_RB3D_DEPTHOFFSET, R_RB3D_DEPTHPITCH, R_RB3D_ZSTENCILCNTL, R_PP_CNTL,
    R_RB3D_CNTL, R_RB3D_COLOROFFSET, R_RE_WIDTH_HEIGHT, R_RB3D_COLORPITCH, R_SE_CNTL, R_SE_COORD_FMT, R_CLR_CMP_CLR_3D,
    R_CLR_CMP_MASK_3D, R_RB3D_STENCILREFMASK, R_RB3D_PLANEMASK, R_SE_LINE_WIDTH, R_SE_CNTL_STATUS, R_RE_TOP_LEFT,
    R_RE_LINE_PATTERN, R_SE_ZBIAS_FACTOR, R_SE_ZBIAS_CONSTANT, R_PP_ROT_MATRIX(0), R_PP_ROT_MATRIX(1), R_SE_W_SCALE,
#define UNIT_AT(n) R_PP_TXFILTER(n), R_PP_TXFILTER(n) + 4, R_PP_TXFILTER(n) + 8, R_PP_TXFILTER(n) + 12, \
                   R_PP_TXFILTER(n) + 16, R_PP_TXFILTER(n) + 20, R_PP_BORDER_COLOR(n)
    UNIT_AT(0), UNIT_AT(1), UNIT_AT(2),
    /* a unit's cube map: the sizes of four faces, where five are; the sixth is the texture itself */
#define CUBE_AT(n) R_PP_CUBIC_FACES(n), R_PP_CUBIC_OFFSET(n), R_PP_CUBIC_OFFSET(n) + 4, R_PP_CUBIC_OFFSET(n) + 8, \
                   R_PP_CUBIC_OFFSET(n) + 12, R_PP_CUBIC_OFFSET(n) + 16
    CUBE_AT(0), CUBE_AT(1), CUBE_AT(2),
    R_PP_TEX_SIZE(0), R_PP_TEX_PITCH(0), R_PP_TEX_SIZE(1), R_PP_TEX_PITCH(1), R_PP_TEX_SIZE(2), R_PP_TEX_PITCH(2)
};
static DWORD held[NREGS];
static BYTE known[NREGS];       /* held[n] is what the register holds */

static inline void set(int n, DWORD v)
{
    if (held[n] == v && known[n])
        return;
    need(1);
    put(reg_of[n], v);
    held[n] = v;
    known[n] = 1;
}

void registers_lost(void)
{
    memset(known, 0, sizeof known);
#ifdef ATIM6XP
    gdi_registers_lost();
#endif
    in_3d = 0;
    owner = NULL;
}

void texels_change(void) { texels_changed = 1; }

/* What one engine has drawn must be in memory before the other, or a
 * texture unit, reads it. */
static void settle(void)
{
    need(4);
    put(R_RB3D_DSTCACHE_CTLSTAT, DC_FLUSH_ALL);
    put(R_RB3D_ZCACHE_CTLSTAT, ZC_FLUSH_ALL);
    put(R_DSTCACHE_CTLSTAT, DC_FLUSH_ALL);
    put(R_WAIT_UNTIL, WAIT_2D_IDLECLEAN | WAIT_3D_IDLECLEAN | WAIT_HOST_IDLECLEAN);
}

void leave_3d(void)
{
    settle();
    in_3d = 0;
}

static void enter_3d(void)
{
    if (!in_3d)
        settle();
    in_3d = 1;
    set(BYPASS, TCL_BYPASS);
    set(COORDS, 3);                     /* X, Y and Z are divided by W already */
    set(WIDTH, 1 << 4);
    set(DASHES, 1 << 16 | 0xFFFF);
}

/* ------------------------------------------------- states to registers */

static struct {
    DWORD format, size;         /* the chip's vertices: SE_VTX_FMT, dwords */
    BOOL whole;                 /* those of Direct3D are the same */
    BOOL table_fog;             /* the fog comes from the depth */
    int ocolor, ospecular;      /* else: where their parts are; 0: none */
    BYTE st[UNITS][3];          /* the two coordinates of each set, and what divides them or the third */
    BYTE route[UNITS];          /* the set that each texture unit takes */
    BOOL nothing;               /* no pixel can be drawn */
    BOOL flat;
    DWORD cull;                 /* 0 none, 1 clockwise, 2 the others */
} vs;

static DWORD fvf, stride;       /* of the vertices at hand */
/* What changed since the registers were set: nothing, the texture of a stage,
 * pixel tests and blending, the rest of the pipeline, or the target too. */
#define FRESH       0
#define NEW_TEXTURE(stage) (1u << (stage))
#define NEW_TEXTURES 7u
#define NEW_PIXELS  8u
#define NEW_PIPELINE 16u
#define STALE       32u
static DWORD stale;
static SURF *bound[UNITS];      /* the stages' textures; NULL: another cannot simply take its place */
static DWORD stages;            /* a bit for each stage that is on */
static DWORD at_target, at_depth;       /* where the surfaces drawn to were */

static const BYTE test_of[9] = { 7, 0, 1, 3, 2, 5, 6, 4, 7 };   /* by D3DCMP */

static DWORD test(DWORD cmp) { return test_of[cmp < 9 ? cmp : 8]; }

/* by D3DBLEND; of 12 and 13 the source's, the target's is the other */
static const BYTE factor_of[14] = { 33, 32, 33, 34, 35, 38, 39, 40, 41, 36, 37, 42, 38, 39 };

static SURF *texture(const CONTEXT3D *c, int stage)
{
    DWORD h = c->tss[stage][D3DTSS_TEXTUREMAP];
    SURF *t = h ? find_surf(c->dd, c->pid, h) : NULL;
    return t && t->chip ? t : NULL;
}

static BYTE unit_of[UNITS] = { 0, 1, 2 };   /* the stages' textures; the arithmetic stays in the unit of the stage's number */

/* where the unit takes an argument of a stage from */
static DWORD source(DWORD arg, int stage)
{
    DWORD s;
    switch (arg & D3DTA_SELECTMASK) {
    case D3DTA_CURRENT:  s = stage ? FROM_CURRENT : FROM_DIFFUSE; break;
    case D3DTA_TEXTURE:  s = FROM_TEXTURE + 2u * unit_of[stage]; break;
    case D3DTA_TFACTOR:  s = FROM_FACTOR; break;
    case D3DTA_SPECULAR: s = FROM_SPECULAR; break;
    default:             s = FROM_DIFFUSE;
    }
    if (arg & D3DTA_ALPHAREPLICATE)
        s |= FROM_ALPHA;
    if (arg & D3DTA_COMPLEMENT)
        s |= FROM_INVERTED;
    return s;
}

/* an argument of a colour, when the stage's texture has none: black */
static DWORD no_colour(DWORD s, int stage)
{
    return (s & 31) == FROM_TEXTURE + 2u * unit_of[stage] ? FROM_ZERO | (s & FROM_INVERTED) : s;
}

/* and one of an alpha when it holds shifts: opaque */
static DWORD no_alpha(DWORD s, int stage)
{
    return (s & 31 & ~FROM_ALPHA) == FROM_TEXTURE + 2u * unit_of[stage] ? FROM_ONE ^ (s & FROM_INVERTED) : s;
}

static DWORD unit(DWORD how, DWORD a, DWORD b, DWORD c, BOOL alpha)
{
    DWORD r = how | TB_CLAMP | (a & FROM_INVERTED ? 1u << 15 : 0) | (b & FROM_INVERTED ? 1u << 16 : 0) |
              (c & FROM_INVERTED ? 1u << 17 : 0);
    if (alpha)                          /* there it goes without the odd ones */
        return r | (a & 31) >> 1 | (b & 31) >> 1 << 4 | (c & 31) >> 1 << 8;
    return r | (a & 31) | (b & 31) << 5 | (c & 31) << 10;
}

/* PP_TXCBLEND or PP_TXABLEND for a stage's operation */
static DWORD operation(DWORD op, DWORD arg0, DWORD arg1, DWORD arg2, int stage, const SURF *t, BOOL alpha)
{
    const DWORD current = stage ? FROM_CURRENT : FROM_DIFFUSE;
    DWORD one = source(arg1, stage), two = source(arg2, stage);
    const DWORD third = source(arg0, stage);
    if (t && t->chip == DUDV) {
        one = no_alpha(one, stage);
        two = no_alpha(two, stage);
    }
    const BOOL black = !alpha && t && t->black;         /* the chip gives the alpha for the colours too */
    const DWORD a = black ? no_colour(one, stage) : one, b = black ? no_colour(two, stage) : two,
                c = black ? no_colour(third, stage) : third;
    DWORD by;
    const BOOL uses1 = (arg1 & D3DTA_SELECTMASK) == D3DTA_TEXTURE, uses2 = (arg2 & D3DTA_SELECTMASK) == D3DTA_TEXTURE;

    if (op == ALPHA_OLD)
        op = t && t->alpha ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE;
    /* without a texture the stage lets the colour pass */
    if (op == D3DTOP_DISABLE || op == D3DTOP_BUMPENVMAP || (!t && ((op != D3DTOP_SELECTARG2 && uses1) || (op != D3DTOP_SELECTARG1 && uses2))))
        return unit(TB_ADD, FROM_ZERO, FROM_ZERO, current, alpha);
    switch (op) {
    case D3DTOP_SELECTARG1:   return unit(TB_ADD, FROM_ZERO, FROM_ZERO, a, alpha);
    case D3DTOP_SELECTARG2:   return unit(TB_ADD, FROM_ZERO, FROM_ZERO, b, alpha);
    case D3DTOP_MODULATE2X:   return unit(TB_ADD | TB_SCALE(1), a, b, FROM_ZERO, alpha);
    case D3DTOP_MODULATE4X:   return unit(TB_ADD | TB_SCALE(2), a, b, FROM_ZERO, alpha);
    case D3DTOP_ADD:          return unit(TB_ADD, a, FROM_ONE, b, alpha);
    case D3DTOP_ADDSIGNED:    return unit(TB_ADDSIGNED, a, FROM_ONE, b, alpha);
    case D3DTOP_ADDSIGNED2X:  return unit(TB_ADDSIGNED | TB_SCALE(1), a, FROM_ONE, b, alpha);
    case D3DTOP_SUBTRACT:     return unit(TB_SUBTRACT, a, FROM_ONE, b, alpha);
    case D3DTOP_ADDSMOOTH:    return unit(TB_BLEND, b, FROM_ONE, a, alpha);
    case D3DTOP_DOTPRODUCT3:  return unit(TB_DOT3 | TB_SCALE(2), a, b, FROM_ZERO, alpha);     /* Mesa: a quarter without */
    case D3DTOP_BLENDDIFFUSEALPHA:   by = FROM_DIFFUSE; break;
    case D3DTOP_BLENDFACTORALPHA:    by = FROM_FACTOR; break;
    case D3DTOP_BLENDCURRENTALPHA:   by = current; break;
    case D3DTOP_BLENDTEXTUREALPHA:   by = FROM_TEXTURE + 2u * unit_of[stage]; break;
    case D3DTOP_BLENDTEXTUREALPHAPM:
        return unit(TB_ADD, b, (FROM_TEXTURE + 2u * unit_of[stage]) | FROM_ALPHA | FROM_INVERTED, a, alpha);
    case D3DTOP_MODULATEALPHA_ADDCOLOR:    return unit(TB_ADD, one | FROM_ALPHA, b, a, alpha);
    case D3DTOP_MODULATECOLOR_ADDALPHA:    return unit(TB_ADD, a, b, one | FROM_ALPHA, alpha);
    case D3DTOP_MODULATEINVALPHA_ADDCOLOR: return unit(TB_ADD, (one | FROM_ALPHA) ^ FROM_INVERTED, b, a, alpha);
    case D3DTOP_MODULATEINVCOLOR_ADDALPHA: return unit(TB_ADD, a ^ FROM_INVERTED, b, one | FROM_ALPHA, alpha);
    case OP_MULTIPLYADD:      return unit(TB_ADD, a, b, c, alpha);
    case OP_LERP:             return unit(TB_BLEND, b, a, c, alpha);
    default:                  return unit(TB_ADD, a, b, FROM_ZERO, alpha);
    }
    return unit(TB_BLEND, b, a, by | FROM_ALPHA, alpha);
}

/* Both operations of a stage. Most often they are those of the last time. */
static void place_operations(int n, const DWORD *s, const SURF *t)
{
    static struct { DWORD kind, args[8], color, alpha; } last[UNITS];
    const DWORD kind = 16u | (t ? 1u | (DWORD)t->alpha << 1 | (DWORD)t->black << 2 | (t->chip == DUDV ? 8u : 0) : 0) |
                       (DWORD)unit_of[n] << 8;
    DWORD *a = last[n].args;
    if (last[n].kind != kind || a[0] != s[D3DTSS_COLOROP] || a[1] != s[D3DTSS_COLORARG1] || a[2] != s[D3DTSS_COLORARG2] ||
        a[3] != s[D3DTSS_ALPHAOP] || a[4] != s[D3DTSS_ALPHAARG1] || a[5] != s[D3DTSS_ALPHAARG2] || a[6] != s[COLORARG0] ||
        a[7] != s[ALPHAARG0]) {
        last[n].kind = kind;
        a[0] = s[D3DTSS_COLOROP], a[1] = s[D3DTSS_COLORARG1], a[2] = s[D3DTSS_COLORARG2];
        a[3] = s[D3DTSS_ALPHAOP], a[4] = s[D3DTSS_ALPHAARG1], a[5] = s[D3DTSS_ALPHAARG2];
        a[6] = s[COLORARG0], a[7] = s[ALPHAARG0];
        last[n].color = a[0] == OP_REGISTER ? a[1] : operation(a[0], a[6], a[1], a[2], n, t, FALSE);
        last[n].alpha = a[3] == OP_REGISTER ? a[4] : operation(a[3], a[7], a[4], a[5], n, t, TRUE);
    }
    set(UNIT + n * UNIT_REGS + TXCBLEND, last[n].color);
    set(UNIT + n * UNIT_REGS + TXABLEND, last[n].alpha);
}

static DWORD clamping(DWORD address)
{
    static const BYTE mode[5] = { 0, 0, 1, 2, 4 };      /* by D3DTADDRESS */
    return mode[address < 5 ? address : 0];
}

static DWORD texture_at(const SURF *t)
{
    return (t->host ? m6->tex_gpu : card) + t->ofs;
}

static void place_cube(int unit, const SURF *t)
{
    set(CUBE + unit * CUBE_REGS, (DWORD)t->lw * 0x11111111u);
    for (int i = 0; i < FACES; i++) {
        LPDDRAWI_DDRAWSURFACE_LCL l = t->lcl ? face_of(t->lcl, i) : NULL;
        DWORD at = texture_at(t);  /* a program may leave some out */
        if (l) {
            DWORD p = l->lpGbl->fpVidMem;
            at = host_texture(p) ? m6->tex_gpu + (p - m6->tex_lin) : card + (p - VIDMEM_BASE);
        }
        set(i < FACES - 1 ? CUBE + unit * CUBE_REGS + 1 + i : UNIT + unit * UNIT_REGS + TXOFFSET, at);
    }
}

/* Only the first unit turns them into colours (Mesa). */
static BOOL is_yuv(const SURF *t) { return t->chip == CHIP_YUY2 || t->chip == CHIP_UYVY; }

static int placed_levels[UNITS];       /* the levels that the unit's filter was made for; 0: none of the usual ones */

/* what depends on the texture alone: its place, size and levels */
static inline __attribute__((always_inline)) void place_texture(int n, const CONTEXT3D *c, const DWORD *s, const SURF *t, DWORD rest_of_format)
{
    const BOOL lin = s[D3DTSS_MINFILTER] >= D3DTFN_LINEAR;
    const DWORD mip = s[D3DTSS_MIPFILTER] + c->dx8;     /* DirectX 8 counts from 0 */
    const DWORD most = s[D3DTSS_MAXANISOTROPY];
    const DWORD aniso = s[D3DTSS_MINFILTER] != D3DTFN_ANISOTROPIC || most < 2 || t->chip == DUDV ? 0 : most < 4 ? 1 : most < 8 ? 2 : most < 16 ? 3 : 4;
    DWORD f = s[D3DTSS_MAGFILTER] >= D3DTFG_LINEAR ? TF_MAG_LINEAR : 0;

    placed_levels[n] = t->cube || t->odd ? 0 : t->levels;
    if (t->cube) {              /* without levels, and each face ends at its edges */
        place_cube(n, t);
        n = UNIT + n * UNIT_REGS;
        set(n + TXFILTER, f | TF_MIN(lin) | TF_CLAMP_S(clamping(D3DTADDRESS_CLAMP)) | TF_CLAMP_T(clamping(D3DTADDRESS_CLAMP)));
        set(n + TXFORMAT, rest_of_format | TX_CUBE | (DWORD)t->lw * (1u << 8 | 1u << 12 | 1u << 16 | 1u << 20));
        return;
    }
    if (is_yuv(t))
        f |= TF_YUV;
    if (t->odd) {               /* one level, and it ends at its edges */
        set(SIZES + n * 2, (DWORD)(t->w - 1) | (DWORD)(t->h - 1) << 16);
        set(SIZES + n * 2 + 1, row_of(t->w, &texture_formats[t->format - 1]) - 32);
        n = UNIT + n * UNIT_REGS;
        set(n + TXFILTER, f | TF_MIN(lin) | TF_CLAMP_S(clamping(D3DTADDRESS_CLAMP)) | TF_CLAMP_T(clamping(D3DTADDRESS_CLAMP)));
        set(n + TXFORMAT, rest_of_format | TX_ODD_SIZE);
        set(n + TXOFFSET, texture_at(t));
        return;
    }
    f |= TF_CLAMP_S(clamping(s[D3DTSS_ADDRESSU])) | TF_CLAMP_T(clamping(s[D3DTSS_ADDRESSV]));
    if (mip <= D3DTFP_NONE || t->levels < 2)
        f |= TF_MIN(aniso ? 9 : lin);
    else {
        union { DWORD d; float f; } bias = { s[D3DTSS_MIPMAPLODBIAS] };
        int b = bias.f <= -1.0f ? -128 : bias.f < 0 ? (int)(bias.f * 128.0f) : bias.f >= 3.96f ? 127 : (int)(bias.f * 32.0f);
        f |= TF_MIN((aniso ? 10u : lin ? 6u : 2u) | (mip == D3DTFP_LINEAR)) | TF_LEVELS(t->levels - 1) | TF_BIAS(b & 255);
    }
    n = UNIT + n * UNIT_REGS;
    set(n + TXFILTER, f | TF_ANISO(aniso));
    set(n + TXFORMAT, rest_of_format | (DWORD)t->lw << 8 | (DWORD)t->lh << 12);
    set(n + TXOFFSET, texture_at(t));
}
#define SIZE_BITS (15u << 8 | 15u << 12 | TX_ODD_SIZE)

/* Programs change textures far more often than anything else. When the new
 * one has the same format as the old, only its place and size differ. */
static inline BOOL like(const SURF *t, const SURF *old)
{
    return old && t && t->chip == old->chip && t->alpha == old->alpha && t->black == old->black && !t->cube;
}

/* The key belongs to the surface, even when the next texture has the same
 * format and size. Only stage zero uses it. */
static DWORD texture_key(const SURF *t)
{
    if (is_yuv(t) || !t->lcl || !(t->lcl->dwFlags & DDRAWISURF_HASCKEYSRCBLT))
        return 0;
    set(KEYCLR, t->lcl->ddckCKSrcBlt.dwColorSpaceLowValue);
    set(KEYMASK, t->chip == 6 ? 0xFFFFFF : t->chip == 2 || t->chip == CHIP_I8 ? 0xFF : 0xFFFF);
    return TX_KEY;
}

/* Invalidate just the filter. Even if the next texture has the same number
 * of levels, replace_texture must now go through place_texture. */
static DWORD refilter(int stage)
{
    placed_levels[unit_of[stage]] = 0;
    return NEW_TEXTURE(stage);
}

static inline void replace_texture(int u, const CONTEXT3D *c, const DWORD *s, const SURF *t, DWORD key)
{
    const int n = UNIT + u * UNIT_REGS;
    const DWORD rest = (held[n + TXFORMAT] & ~(SIZE_BITS | TX_KEY)) | key;
    if (!t->odd && t->levels == placed_levels[u]) {
        set(n + TXFORMAT, rest | (DWORD)t->lw << 8 | (DWORD)t->lh << 12);
        set(n + TXOFFSET, texture_at(t));
    } else
        place_texture(u, c, s, t, rest);
}

static BOOL retexture(const CONTEXT3D *c, DWORD which)
{
    which &= stages;
    if (texels_changed)
        return FALSE;
    if (which & NEW_TEXTURE(0)) {
        SURF *t = texture(c, 0);
        if (!like(t, bound[0]) || unit_of[0])
            return FALSE;
        replace_texture(0, c, c->tss[0], t, c->rs[D3DRENDERSTATE_COLORKEYENABLE] ? texture_key(t) : 0);
        bound[0] = t;
    }
    for (int n = 1; which >> n; n++)
        if (which & NEW_TEXTURE(n)) {
            SURF *t = texture(c, n);
            const int u = unit_of[n];
            if (!like(t, bound[n]))
                return FALSE;
            replace_texture(u, c, c->tss[n], t, 0);
            bound[n] = t;
        }
    return TRUE;
}

/* How many of the unit's coordinates have a third number for the chip: the
 * direction into a cube map or what divides the others; 0: none. n is how
 * many numbers the vertex has. */
static int third(const SURF *t, const DWORD *stage, int n)
{
    if (t->cube)
        return n >= 3 ? 3 : 0;
    return stage[D3DTSS_TEXTURETRANSFORMFLAGS] & D3DTTFF_PROJECTED && n >= 3 ? n : 0;
}

/* How the vertices are laid out for the chip: Direct3D's have the same order,
 * with up to three pairs of coordinates; any others are put together one by
 * one. The units take their sets as the stages say, unless there are third
 * coordinates or more than three sets: then each unit has a set of its own. */
static void vertices(const CONTEXT3D *c, SURF *const *t)
{
    static const BYTE dwords[4] = { 2, 3, 4, 1 };
    static DWORD last_fvf, last_stride;         /* what vs was made for, if it depends on them alone */
    static BOOL last_fog, last_sprites;
    const DWORD *rs = c->rs;
    const BOOL fog = rs[D3DRENDERSTATE_FOGENABLE] && rs[D3DRENDERSTATE_FOGTABLEMODE] != D3DFOG_NONE;
    const int sets = (int)(fvf >> 8 & 15) < 8 ? (int)(fvf >> 8 & 15) : 8;
    const BOOL sprites = rs[POINT_SPRITES] && !sets;    /* points() gives them coordinates */
    int at = 4, set_at[8] = { 0 }, size[8], given = sets < UNITS ? sets : UNITS, used = 0;
    const BOOL pairs = !(fvf >> 16) && sets <= UNITS;   /* nearly always */
    BOOL own = FALSE;

    if (pairs) {
        for (int n = 0; n < UNITS; n++) {
            const DWORD from = c->tss[n][D3DTSS_TEXCOORDINDEX] & 0xFFFF;
            vs.route[n] = (BYTE)(from < (DWORD)sets ? from : 0);
        }
        if (last_fvf == fvf && last_stride == stride && last_fog == fog && last_sprites == sprites)
            return;
    }
    last_fvf = pairs ? fvf : 0;
    last_stride = stride;
    last_fog = fog;
    last_sprites = sprites;
    vs.format = VF_XYZW;
    vs.whole = !(fvf & D3DFVF_RESERVED1);
    if (fvf & D3DFVF_RESERVED1)
        at++;
    vs.ocolor = vs.ospecular = 0;
    if (fvf & D3DFVF_DIFFUSE) {
        vs.ocolor = at++;
        vs.format |= VF_COLOR;
    } else
        vs.whole = FALSE;
    if (fvf & D3DFVF_SPECULAR) {
        vs.ospecular = at++;
        vs.format |= VF_SPECULAR;
    }
    for (int i = 0; i < sets; i++) {
        set_at[i] = at;
        size[i] = dwords[fvf >> (16 + 2 * i) & 3];
        at += size[i];
    }
    for (int n = 0; !pairs && n < UNITS && c->tss[n][D3DTSS_COLOROP] != D3DTOP_DISABLE; n++) {
        const DWORD from = c->tss[n][D3DTSS_TEXCOORDINDEX] & 0xFFFF;
        const int i = from < (DWORD)sets ? (int)from : 0;
        used = n + 1;
        vs.route[n] = (BYTE)i;
        if (t[n] && (i >= UNITS || third(t[n], c->tss[n], size[i])))
            own = TRUE;
    }
    if (own)
        given = used;
    vs.size = 5;
    for (int n = given; n < UNITS; n++)
        vs.st[n][0] = 0;
    for (int n = 0, next = set_at[0]; n < given; n++) {
        const int i = own ? vs.route[n] : n, q = own && t[n] ? third(t[n], c->tss[n], size[i]) : 0;
        vs.st[n][0] = (BYTE)set_at[i];
        vs.st[n][1] = (BYTE)(size[i] > 1 ? set_at[i] + 1 : 0);
        vs.st[n][2] = (BYTE)(q ? set_at[i] + q - 1 : 0);
        vs.format |= VF_ST[n] | (q ? VF_Q[n] : 0);
        vs.size += q ? 3 : 2;
        if (set_at[i] != next || size[i] != (q ? 3 : 2))
            vs.whole = FALSE;
        next += q ? 3 : 2;
        if (own)
            vs.route[n] = (BYTE)n;
    }
    if (sprites) {
        vs.st[0][0] = vs.st[0][1] = 1;
        vs.st[0][2] = 0;
        vs.format |= VF_ST[0];
        vs.size += 2;
        vs.whole = FALSE;
    }
    vs.format |= VF_COLOR;
    vs.table_fog = fog;
    if (vs.table_fog) {
        vs.format |= VF_SPECULAR;
        vs.whole = FALSE;
    }
    if (vs.format & VF_SPECULAR)
        vs.size++;
    if (vs.size * 4 != stride)
        vs.whole = FALSE;
}

/* The surface that has this handle now: on Windows 98 a flip exchanges the
 * handles of two pages together with their memory, and tells nobody. */
static LPDDRAWI_DDRAWSURFACE_LCL with_handle(const CONTEXT3D *c, DWORD handle)
{
    SURF *s = find_surf(c->dd, c->pid, handle);
    LPDDRAWI_DDRAWSURFACE_LCL l = s ? s->lcl : NULL, n = l;
    for (int i = 0; n && i < 16; i++) {
        LPATTACHLIST a = n->lpAttachList;
        if (n->lpSurfMore->dwSurfaceHandle == handle)
            return n;
        while (a && !(a->lpAttached && a->lpAttached->ddsCaps.dwCaps & DDSCAPS_FLIP))
            a = a->lpLink;
        n = a ? a->lpAttached : NULL;
    }
    return l;
}

static inline DWORD bits(float f)
{
    union { float f; DWORD d; } u = { f };
    return u.d;
}

/* What W is divided by before the depth buffer takes it. With 24 bits these
 * are the upper ones of a float; numbers of 16 bits have an exponent of 4 and
 * end at 512, so they need it only for a far W. */
static float w_scale(const CONTEXT3D *c, BOOL deep)
{
    return deep ? c->w_far : c->w_far > 256 ? c->w_far / 256 : 1;
}

/* the depth that gives a depth buffer the bits that this one has when it holds W */
static float depth_for_w(const CONTEXT3D *c, float depth)
{
    const BOOL deep = bytes_of(c->zb) == 4;
    const DWORD w = bits((c->w_near + depth * (c->w_far - c->w_near)) / w_scale(c, deep));
    const int e = (int)(w >> 23) - 127;
    if (depth <= 0 || w >> 31)
        return 0;
    if (deep)                           /* the farthest: infinity */
        return (float)(depth >= 1 ? 0x7F8000 : w >> 8) / 16777215.0f;
    if (depth >= 1 || e > 8)
        return 1;
    return (float)(e > -7 ? (DWORD)(e + 7) << 12 | (w >> 11 & 0xFFF)
                          : e < -18 ? 0 : ((w & 0x7FFFFF) | 0x800000) >> (5 - e)) / 65535.0f;
}

/* the bits of a pixel, or of two, that the colours a program lets through have */
static DWORD writes(DWORD colours, const DDPIXELFORMAT *p)
{
    DWORD m;
    if ((colours & 15) == 15)
        return 0xFFFFFFFF;
    m = (colours & 1 ? p->dwRBitMask : 0) | (colours & 2 ? p->dwGBitMask : 0) | (colours & 4 ? p->dwBBitMask : 0);
    if (colours & 8)
        m |= ~(p->dwRBitMask | p->dwGBitMask | p->dwBBitMask);
    return p->dwRGBBitCount == 16 ? (m & 0xFFFF) * 0x10001 : m;
}

/* Two numbers of the bump matrix in one register: a sign and nine bits
 * each, and a common exponent of five. */
static DWORD matrix_pair(DWORD a, DWORD b)
{
    const int ea = (int)(a >> 23 & 255) - 127, eb = (int)(b >> 23 & 255) - 127;
    int e = (ea > eb ? ea : eb) + 1;
    DWORD ma, mb;
    if (e > 15)
        return 15u << 27 | (ea >= 15 ? 511u : 0) << 16 | (eb >= 15 ? 511u : 0) | (a >> 31) << 26 | (b >> 31) << 10;
    if (e < -8)
        e = -8;
    ma = 14 + e - ea < 24 ? ((a & 0x7FFFFF) | 0x800000) >> (14 + e - ea) : 0;
    mb = 14 + e - eb < 24 ? ((b & 0x7FFFFF) | 0x800000) >> (14 + e - eb) : 0;
    return (DWORD)e << 27 | (a >> 31) << 26 | ma << 16 | (b >> 31) << 10 | mb;
}

/* The stage whose texture shifts the coordinates of the next one's, or -1.
 * The chip wants it in the last unit; the others keep their order. Such a
 * texture has no other use. */
static int bump_stage(const CONTEXT3D *c, SURF **t)
{
    int bump = -1;
    for (int n = 0; n < UNITS - 1 && bump < 0; n++)
        if (c->tss[n][D3DTSS_COLOROP] == D3DTOP_BUMPENVMAP && t[n] && t[n]->chip == DUDV &&
            t[n + 1] && t[n + 1]->chip != DUDV && !t[n + 1]->cube)
            bump = n;
    for (int n = 0, next = 0; n < UNITS; n++) {
        unit_of[n] = (BYTE)(bump < 0 ? n : n == bump ? UNITS - 1 : next++);
        if (t[n] && t[n]->chip == DUDV && n != bump)
            t[n] = NULL;
    }
    return bump;
}

/* What prepare() found out for pixels(). */
static DWORD target_bits, z_kind;

/* which sides are drawn, with the other bits of the register */
static void solid(const DWORD *rs, DWORD se)
{
    vs.cull = rs[D3DRENDERSTATE_CULLMODE] == D3DCULL_CW ? 1 : rs[D3DRENDERSTATE_CULLMODE] == D3DCULL_CCW ? 2 : 0;
    set(SETUP, se | (vs.cull == 1 ? 0 : SE_CW_SOLID) | (vs.cull == 2 ? 0 : SE_CCW_SOLID));
}

/* What becomes of a finished pixel: tests of its alpha, depth and stencil,
 * blending, dithering. */
static void pixels(const CONTEXT3D *c)
{
    const DWORD *rs = c->rs;
    LPDDRAWI_DDRAWSURFACE_GBL z = c->zb ? c->zb->lpGbl : NULL;
    DWORD rb = target_bits | (rs[D3DRENDERSTATE_DITHERENABLE] ? RB_DITHER : RB_ROUND), zs = z_kind;

    if (z) {
        if (rs[D3DRENDERSTATE_ZENABLE]) {
            rb |= RB_Z;
            zs |= ZS_Z_TEST(test(rs[D3DRENDERSTATE_ZFUNC])) | (rs[D3DRENDERSTATE_ZWRITEENABLE] ? ZS_Z_WRITE : 0);
        }
        if (rs[D3DRENDERSTATE_STENCILENABLE] && format_of(c->zb)->dwFlags & DDPF_STENCILBUFFER) {
            rb |= RB_STENCIL;
            zs |= ZS_S_TEST(test(rs[D3DRENDERSTATE_STENCILFUNC])) | ZS_FAIL((rs[D3DRENDERSTATE_STENCILFAIL] - 1) & 7) |
                  ZS_PASS((rs[D3DRENDERSTATE_STENCILPASS] - 1) & 7) | ZS_ZFAIL((rs[D3DRENDERSTATE_STENCILZFAIL] - 1) & 7);
            set(STENCILREF, (rs[D3DRENDERSTATE_STENCILREF] & 255) | (rs[D3DRENDERSTATE_STENCILMASK] & 255) << 16 |
                            rs[D3DRENDERSTATE_STENCILWRITEMASK] << 24);
        }
        if (rb & (RB_Z | RB_STENCIL)) {
            set(ZOFFSET, card + (z->fpVidMem - VIDMEM_BASE));
            set(ZPITCH, (DWORD)z->lPitch / bytes_of(c->zb));
            set(ZSTENCIL, zs);
        }
    }
    set(MISC, KEY_UNEQUAL | (rs[D3DRENDERSTATE_ALPHAREF] & 255) | test(rs[D3DRENDERSTATE_ALPHAFUNC]) << 8);
    if (rs[D3DRENDERSTATE_ALPHABLENDENABLE]) {
        DWORD s = rs[D3DRENDERSTATE_SRCBLEND], d = rs[D3DRENDERSTATE_DESTBLEND];
        s = s < 14 ? s : 2;
        d = s >= 12 ? s ^ 1 : d < 12 ? d : 1;       /* 12 and 13 name both factors */
        rb |= RB_BLEND;
        set(BLENDS, (DWORD)factor_of[s] << 16 | (DWORD)factor_of[d] << 24);
    }
    set(RBCNTL, rb);
}

/* states of which only pixels() and what repixel() does depend */
static BOOL of_pixels(DWORD state)
{
    switch (state) {
    case D3DRENDERSTATE_ZFUNC:
    case D3DRENDERSTATE_ZWRITEENABLE:
    case D3DRENDERSTATE_ALPHATESTENABLE:
    case D3DRENDERSTATE_ALPHAREF:
    case D3DRENDERSTATE_ALPHAFUNC:
    case D3DRENDERSTATE_ALPHABLENDENABLE:
    case D3DRENDERSTATE_SRCBLEND:
    case D3DRENDERSTATE_DESTBLEND:
    case D3DRENDERSTATE_DITHERENABLE:
    case D3DRENDERSTATE_CULLMODE:
    case D3DRENDERSTATE_STENCILENABLE:
    case D3DRENDERSTATE_STENCILFAIL:
    case D3DRENDERSTATE_STENCILZFAIL:
    case D3DRENDERSTATE_STENCILPASS:
    case D3DRENDERSTATE_STENCILFUNC:
    case D3DRENDERSTATE_STENCILREF:
    case D3DRENDERSTATE_STENCILMASK:
    case D3DRENDERSTATE_STENCILWRITEMASK:
        return TRUE;
    }
    return FALSE;
}

/* Programs change these between two groups of triangles again and again, and
 * prepare() does five times as much. */
static void repixel(const CONTEXT3D *c)
{
    const DWORD pp = held[PPCNTL] & ~(DWORD)PP_ALPHA_TEST;
    pixels(c);
    solid(c->rs, held[SETUP] & ~(DWORD)(SE_CW_SOLID | SE_CCW_SOLID));
    set(PPCNTL, pp | (c->rs[D3DRENDERSTATE_ALPHATESTENABLE] ? PP_ALPHA_TEST : 0));
}

/* Target, viewport and depth format survive changes to the texture stages
 * and vertex setup. ZENABLE selects W buffering; COLOR_WRITES depends on
 * the target's format. A change to either still comes through here. */
static BOOL prepare_target(CONTEXT3D *c)
{
    const DWORD *rs = c->rs;
    LPDDRAWI_DDRAWSURFACE_GBL g, z = c->zb ? c->zb->lpGbl : NULL;
    const DDPIXELFORMAT *pf;
    int x0, y0, x1, y1;

    if (!drawable(c->rt))
        return FALSE;
    g = c->rt->lpGbl;
    enter_3d();
    /* what was drawn to may be a texture now */
    if (texels_changed || at_target != g->fpVidMem) {
        settle();
        for (int n = 0; n < UNITS; n++)
            known[UNIT + n * UNIT_REGS + TXOFFSET] = 0;     /* written again it empties the texture cache */
        texels_changed = 0;
    }
    owner = c;
    at_target = g->fpVidMem;
    at_depth = z ? z->fpVidMem : 0;
    pf = format_of(c->rt);
    set(TARGET, card + (g->fpVidMem - VIDMEM_BASE));
    set(TPITCH, (DWORD)g->lPitch / (pf->dwRGBBitCount / 8));
    set(PLANE_BITS, writes(rs[COLOR_WRITES], pf));
    target_bits = RB_ZBLOCK16 | RB_PLANE_MASK | RB_FORMAT(target_format(pf));

    x0 = c->vx > 0 ? c->vx : 0;
    y0 = c->vy > 0 ? c->vy : 0;
    x1 = c->vx + c->vw < (int)g->wWidth ? c->vx + c->vw : (int)g->wWidth;
    y1 = c->vy + c->vh < (int)g->wHeight ? c->vy + c->vh : (int)g->wHeight;
    vs.nothing = x0 >= x1 || y0 >= y1;
    if (!vs.nothing) {
        set(CORNER, (DWORD)y0 << 16 | (DWORD)x0);
        set(EXTENT, (DWORD)(y1 - 1) << 16 | (DWORD)(x1 - 1));   /* the last pixel, not the size */
    }

    if (z) {
        const BOOL deep = bytes_of(c->zb) == 4;
        const BOOL by_w = rs[D3DRENDERSTATE_ZENABLE] == D3DZB_USEW;
        z_kind = by_w ? deep ? ZS_W24 : ZS_W16 : deep ? ZS_Z24 : 0;
        if (by_w) {
            const float scale = w_scale(c, deep);
            set(W_SCALE, bits(scale));
            set(COORDS, 3 | (scale != 1 ? DIVIDE_W : 0));
        }
    }

    return TRUE;
}

/* brings the registers and vs up to the states; FALSE: no target */
static BOOL prepare(CONTEXT3D *c)
{
    const DWORD *rs = c->rs;
    LPDDRAWI_DDRAWSURFACE_GBL z = c->zb ? c->zb->lpGbl : NULL;
    DWORD pp = PP_SCISSOR, se;
    int bump = -1;
    BOOL shifts = unit_of[0] != 0 || unit_of[1] != 1;
    const int sets = (int)(fvf >> 8 & 15);
    SURF *tex[UNITS];

    if ((stale >= STALE || texels_changed) && !prepare_target(c))
        return FALSE;
    bound[0] = bound[1] = bound[2] = NULL;
    stages = 0;
    tex[0] = tex[1] = tex[2] = NULL;
    for (int n = 0; n < UNITS && c->tss[n][D3DTSS_COLOROP] != D3DTOP_DISABLE; n++) {
        tex[n] = sets || rs[POINT_SPRITES] ? texture(c, n) : NULL;
        shifts |= tex[n] && tex[n]->chip == DUDV;
    }
    if (shifts)
        bump = bump_stage(c, tex);
    vertices(c, tex);
    vs.flat = rs[D3DRENDERSTATE_SHADEMODE] == D3DSHADE_FLAT;
    se = SE_ROUND | (c->opengl ? SE_CENTRES_GL : 0) | SE_FLAT_FIRST | SE_FOG_GOURAUD | SE_COLORS(vs.flat ? 1u : 2u);
    if (rs[D3DRENDERSTATE_ZBIAS] && z) {
        const DWORD n = rs[D3DRENDERSTATE_ZBIAS] < 16 ? rs[D3DRENDERSTATE_ZBIAS] : 16;
        se |= SE_ZBIAS;                 /* nearer by n steps of the slope and of the buffer */
        set(SLOPE, bits(-(float)n));
        set(OFFSET, bits(-(float)n / (bytes_of(c->zb) == 4 ? 16777215.0f : 65535.0f)));
    }
    else if (z && (rs[SLOPE_SCALE_BIAS] | rs[DEPTH_BIAS]) << 1) {        /* neither is 0 or -0 */
        se |= SE_ZBIAS_TRIANGLES;
        set(SLOPE, rs[SLOPE_SCALE_BIAS]);
        set(OFFSET, rs[DEPTH_BIAS]);
    }
    solid(rs, se);

    if (rs[D3DRENDERSTATE_ALPHATESTENABLE])
        pp |= PP_ALPHA_TEST;
    if (rs[D3DRENDERSTATE_SPECULARENABLE] && vs.ospecular)
        pp |= PP_SPECULAR;
    if (rs[D3DRENDERSTATE_FOGENABLE] && (vs.ospecular || vs.table_fog)) {
        pp |= PP_FOG;
        set(FOGCOLOR, (rs[D3DRENDERSTATE_FOGCOLOR] & 0xFFFFFF) | FOG_FROM_VERTEX);
    }

    for (int n = 0; n < UNITS; n++) {
        const DWORD *s = c->tss[n];
        const int r = UNIT + n * UNIT_REGS;
        SURF *t = tex[n];
        if (s[D3DTSS_COLOROP] == D3DTOP_DISABLE) {
            if (n)
                break;
            t = NULL;
            set(r + TXCBLEND, unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_DIFFUSE, FALSE));
            set(r + TXABLEND, unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_DIFFUSE, TRUE));
        } else {
            place_operations(n, s, t);
            set(r + TXFACTOR, s[D3DTSS_COLOROP] == OP_REGISTER ? s[D3DTSS_COLORARG2] : rs[D3DRENDERSTATE_TEXTUREFACTOR]);
        }
        pp |= PP_BLEND(n);
        if (t) {
            const int u = unit_of[n];
            DWORD f = (t->chip & 31) | (t->alpha ? TX_ALPHA : 0) | TX_ROUTE(vs.route[n]) |
                      (rs[D3DRENDERSTATE_TEXTUREPERSPECTIVE] ? TX_PERSPECTIVE : 0);
            pp |= PP_TEX(u);
            if (!n && rs[D3DRENDERSTATE_COLORKEYENABLE])
                f |= texture_key(t);
            if (s[D3DTSS_ADDRESSU] == D3DTADDRESS_BORDER || s[D3DTSS_ADDRESSV] == D3DTADDRESS_BORDER)
                set(UNIT + u * UNIT_REGS + TXBORDER, s[D3DTSS_BORDERCOLOR]);
            place_texture(u, c, s, t, f);
            if (!t->cube)
                bound[n] = t;
        }
        stages |= NEW_TEXTURE(n);
        if (s[D3DTSS_COLOROP] == D3DTOP_DISABLE)
            break;
    }
    /* A cube map left in a unit that is off spoils the levels of unit 0's
     * texture (Mesa found that). */
    for (int n = 0; n < UNITS; n++)
        if (!(pp & PP_TEX(n)) && (!known[UNIT + n * UNIT_REGS + TXFORMAT] || held[UNIT + n * UNIT_REGS + TXFORMAT] & TX_CUBE))
            set(UNIT + n * UNIT_REGS + TXFORMAT, 0);

    if (bump >= 0) {
        const DWORD *s = c->tss[bump];
        pp |= PP_BUMP(unit_of[bump + 1]);
        set(SHIFT_U, matrix_pair(s[D3DTSS_BUMPENVMAT00], s[D3DTSS_BUMPENVMAT10]));
        set(SHIFT_V, matrix_pair(s[D3DTSS_BUMPENVMAT01], s[D3DTSS_BUMPENVMAT11]));
    }
    if ((held[PPCNTL] ^ pp) & PP_BUMP_BITS || !known[PPCNTL]) {     /* ATI's driver waits here too */
        need(1);
        put(R_WAIT_UNTIL, WAIT_3D_IDLE);
    }
    set(PPCNTL, pp);
    pixels(c);
    return TRUE;
}

/* ------------------------------------------------------------ vertices */

typedef struct { float x, y, z, rhw; } TLV;

#define ALWAYS static inline __attribute__((always_inline))
#define PACKET_DWORDS 2048      /* of vertices, at most */

static float e_to_minus(float x)
{
    if (x > 20)
        return 0;
    __asm__("fldl2e; fmulp; fld %%st; frndint; fsubr %%st, %%st(1); fxch; f2xm1; fld1; faddp; fscale; fstp %%st(1)"
            : "=t"(x) : "0"(-x) : "st(7)", "st(6)");
    return x;
}

/* How much of the colour the fog leaves at a depth, 0 to 255. The driver
 * gives it with the vertices, so it is right at those only: whether the chip's
 * own table works has to be tried on a laptop. */
static DWORD table_fog(float z)
{
    const DWORD *rs = owner->rs;
    union { DWORD d; float f; } start = { rs[D3DRENDERSTATE_FOGTABLESTART] }, end = { rs[D3DRENDERSTATE_FOGTABLEEND] },
                                density = { rs[D3DRENDERSTATE_FOGTABLEDENSITY] };
    float f;

    if (rs[D3DRENDERSTATE_FOGTABLEMODE] == D3DFOG_LINEAR)
        f = end.f != start.f ? (end.f - z) / (end.f - start.f) : z < end.f;
    else {
        f = density.f * z;
        f = e_to_minus(rs[D3DRENDERSTATE_FOGTABLEMODE] == D3DFOG_EXP2 ? f * f : f);
    }
    return f <= 0 ? 0 : f >= 1 ? 255 : (DWORD)(int)(f * 255);
}

/* a vertex as the chip wants it */
static DWORD *gather(DWORD *o, const BYTE *v)
{
    const DWORD *p = (const DWORD *)v;
    o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; o[3] = p[3];
    o[4] = vs.ocolor ? p[vs.ocolor] : 0xFFFFFFFF;
    o += 5;
    if (vs.table_fog)
        *o++ = (vs.ospecular ? p[vs.ospecular] & 0xFFFFFF : 0) | table_fog(((const TLV *)v)->z) << 24;
    else if (vs.ospecular)
        *o++ = p[vs.ospecular];
    for (int i = 0; i < UNITS && vs.st[i][0]; i++) {
        *o++ = p[vs.st[i][0]];
        *o++ = vs.st[i][1] ? p[vs.st[i][1]] : 0;
        if (vs.st[i][2])
            *o++ = p[vs.st[i][2]];
    }
    return o;
}

ALWAYS DWORD *copy_one(DWORD *o, const BYTE *v)
{
    if (__builtin_expect(vs.whole, 1)) {
        const DWORD *p = (const DWORD *)v;
        const DWORD n = vs.size;
        o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; o[3] = p[3]; o[4] = p[4];
        for (DWORD i = 5; i < n; i++)
            o[i] = p[i];
        return o + n;
    }
    return gather(o, v);
}

/* n vertices from v on, or those that x counts from v */
static DWORD *copy(DWORD *o, const BYTE *v, const WORD *x, DWORD n)
{
    const DWORD size = stride;
    if (x && vs.whole) {
        const DWORD dwords = vs.size;
        if (dwords == 8) {              /* the usual ones */
            for (; n; n--, x++, o += 8) {
                const DWORD *p = (const DWORD *)(v + *x * size);
                o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; o[3] = p[3];
                o[4] = p[4]; o[5] = p[5]; o[6] = p[6]; o[7] = p[7];
            }
            return o;
        }
        for (; n; n--, x++) {
            const DWORD *p = (const DWORD *)(v + *x * size);
            o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; o[3] = p[3]; o[4] = p[4];
            for (DWORD i = 5; i < dwords; i++)
                o[i] = p[i];
            o += dwords;
        }
    } else if (x) {
        for (; n; n--, x++)
            o = copy_one(o, v + *x * size);
    } else if (vs.whole) {
        /* A whole vertex is an exact number of dwords. No byte tail. */
        DWORD words = n * vs.size;
        __asm__ volatile("rep movsl" : "+D"(o), "+S"(v), "+c"(words) : : "memory");
    } else
        for (; n; n--, v += size)
            o = gather(o, v);
    return o;
}

static inline DWORD *begin(DWORD type, DWORD n)
{
    DWORD *o;
    room_for((int)(3 + n * vs.size));
    o = out;
    o[0] = PACKET3(DRAW_IMMD, 2 + n * vs.size);
    o[1] = vs.format;
    o[2] = type | VC_INLINE | n << 16;
    return o + 3;
}

/* Vertices that x takes more than once: each goes to the chip once, and the
 * indices. FALSE: there is no gain in that, or no room. */
#define INDEXED_LEAST   24
#define INDEXED_MOST    3072            /* in a packet; whole triangles, and an even number */
static DWORD said_least, said;          /* the first vertex the indices take and how many, as the caller says; 0: unknown */

/* Copies indices, eight each time, less the first vertex. Bit 15 or 31 of the
 * result: one of them was below it, or past the last; that is bit 15 of an
 * index or of it + past. */
ALWAYS DWORD eights(DWORD *o, const WORD *x, DWORD n, DWORD both, DWORD past)
{
    const DWORD *p = (const DWORD *)x;
    DWORD bad = 0, a;

#define TWO(i) a = p[i] - both; o[i] = a; bad |= a; a += past; bad |= a;
    for (; n; n--, p += 4, o += 4) {
        TWO(0) TWO(1) TWO(2) TWO(3)
    }
#undef TWO
    return bad;
}

/* The packet for n indices of vertices from least on, count of them. FALSE:
 * one is not among them, and nothing is written. */
static BOOL indices(DWORD type, const WORD *x, DWORD n, DWORD chip, DWORD least, DWORD count)
{
    const DWORD both = least << 16 | least, past = (0x8000 - count) << 16 | (0x8000 - count);
    DWORD bad, i, a, *o;

    room_for((int)(4 + 3 + (n + 1) / 2));
    o = out;
    o[0] = PACKET3(LOAD_VBPNTR, 3);
    o[1] = 1;
    o[2] = vs.size << 8 | vs.size;
    o[3] = chip;
    o[4] = PACKET3(DRAW_INDX, 2 + (n + 1) / 2);
    o[5] = vs.format;
    o[6] = type | VC_INDEXED | n << 16;
    o += 7;
    bad = least ? eights(o, x, n / 8, both, past) : eights(o, x, n / 8, 0, past);
    o += n / 8 * 4;
    x += n / 8 * 8;
    for (i = 0; i < (n & 7); i++) {
        a = (DWORD)x[i] - least;
        bad |= a | (a + (0x8000 - count));
        if (i & 1)
            *o++ |= a << 16;
        else
            o[0] = a;
    }
    if (n & 1)
        o++;
    if (bad & 0x80008000)
        return FALSE;
    out = o;
    return TRUE;
}

static BOOL shared(DWORD type, const BYTE *v, const WORD *x, DWORD n)
{
    DWORD least = said_least, most, count = said, chip, *o;

/* As many vertices as indices go this way too: they are copied at once then,
 * not one by one. */
#define NO_GAIN (count > 0x8000 || count > n)
    for (int i = 0; i < 2; i++) {
        if (i || !count || NO_GAIN) {
            least = most = x[0];
            for (DWORD i = 1; i < n; i++) {
                const DWORD k = x[i];
                if (k < least)
                    least = k;
                if (k > most)
                    most = k;
            }
            count = most - least + 1;
            if (NO_GAIN)
                return FALSE;
        }
        o = vertex_room(count * vs.size, &chip);
        if (!o)
            return FALSE;
        copy(o, v + least * stride, NULL, count);
        if (indices(type, x, n, chip, least, count))
            return TRUE;
    }
#undef NO_GAIN
    return FALSE;
}

/* n vertices as one primitive, in several packets when there are many */
static void emit(DWORD type, const BYTE *v, const WORD *x, DWORD n)
{
    DWORD most;
    DWORD again = 0;                    /* vertices that the next packet repeats */
    WORD fan[4];

    if (x && n == 6 && type == TRIANGLES && x[3] == x[0] && x[4] == x[2] && !vs.flat) {
        fan[0] = x[0];                  /* four corners, as programs draw them: a third less to copy */
        fan[1] = x[1];
        fan[2] = x[2];
        fan[3] = x[5];
        x = fan;
        n = 4;
        type = FAN;
    }
    if (x && n >= INDEXED_LEAST) {
        if (n > INDEXED_MOST)
            said = 0;                   /* each packet takes a part of them */
        while (type == TRIANGLES && n > INDEXED_MOST) {
            if (!shared(type, v, x, INDEXED_MOST))
                emit(type, v, x, INDEXED_MOST);
            x += INDEXED_MOST;
            n -= INDEXED_MOST;
        }
        if (n <= INDEXED_MOST && shared(type, v, x, n))
            return;
    }
    if (n * vs.size <= PACKET_DWORDS) { /* nearly always; and no division */
        out = copy(begin(type, n), v, x, n);
        return;
    }
    most = PACKET_DWORDS / vs.size / 6 * 6;
    if (type == STRIP)
        again = 2;
    else if (type == LINE_STRIP || type == FAN)
        again = 1;
    for (DWORD at = 0;; ) {
        const BOOL hub = type == FAN && at;     /* the fan's first vertex goes before the others */
        DWORD now = n - at < most - hub ? n - at : most - hub;
        DWORD *o = begin(type, now + hub);
        if (hub)                        /* only a split fan needs the first address */
            o = copy_one(o, x ? v + *x * stride : v);
        out = copy(o, x ? v : v + at * stride, x ? x + at : NULL, now);
        at += now;
        if (at >= n)
            return;
        at -= again;
    }
}

static float number(DWORD v) { union { DWORD d; float f; } x = { v }; return x.f; }

/* n points. Those of one pixel the chip draws; of the others it knows
 * nothing, so they are squares of two triangles, which no culling hides. */
static void points(const BYTE *v, const WORD *x, DWORD n)
{
    static const BYTE order[2][6] = { { 0, 1, 2, 1, 3, 2 }, { 0, 2, 1, 1, 2, 3 } };     /* clockwise, and not */
    const DWORD *rs = owner->rs;
    const float least = number(rs[POINT_LEAST]), most = number(rs[POINT_MOST]);
    const BOOL own_size = owner->dx8 && fvf & D3DFVF_RESERVED1, sprites = rs[POINT_SPRITES] != 0;
    const BYTE *turn = order[vs.cull == 2 ? 0 : vs.cull];

    if (!own_size && !sprites && number(rs[POINT_SIZE]) <= 1) {
        emit(POINT_LIST, v, x, n);
        return;
    }
    for (DWORD i = 0; i < n; i++) {
        const BYTE *p = v + (x ? x[i] : i) * stride;
        float size = number(own_size ? ((const DWORD *)p)[4] : rs[POINT_SIZE]);
        DWORD corner[4][5 + 1 + 3 * UNITS], *o;
        if (size < least)
            size = least;
        if (most > 0 && size > most)
            size = most;
        if (!(size > 0))
            continue;
        if (size > MAX_POINT)
            size = MAX_POINT;
        for (int k = 0; k < 4; k++) {
            DWORD *d = corner[k];
            const float right = (float)(k & 1), down = (float)(k >> 1);
            copy_one(d, p);
            d[0] = bits(((const TLV *)p)->x + (right - .5f) * size);
            d[1] = bits(((const TLV *)p)->y + (down - .5f) * size);
            d += vs.format & VF_SPECULAR ? 6 : 5;
            for (int u = 0; sprites && u < UNITS && vs.st[u][0]; u++) {
                *d++ = bits(right);
                *d++ = bits(down);
                if (vs.st[u][2])
                    *d++ = bits(1);
            }
        }
        o = begin(TRIANGLES, 6);
        for (int k = 0; k < 6; k++, o += vs.size)
            memcpy(o, corner[turn[k]], vs.size * 4);
        out = o;
    }
}

static DWORD fill_mode;

/* a triangle by itself: flat ones, whose colour comes from the first vertex,
 * and those that are not filled */
static void face(const BYTE *a, const BYTE *b, const BYTE *c)
{
    const TLV *p = (const TLV *)a, *q = (const TLV *)b, *r = (const TLV *)c;
    const BYTE *side[6] = { a, b, b, c, c, a };
    DWORD *o;

    if (fill_mode != D3DFILL_WIREFRAME && fill_mode != D3DFILL_POINT) {
        o = begin(TRIANGLES, 3);
        out = copy_one(copy_one(copy_one(o, a), b), c);
        return;
    }
    if (vs.cull) {
        float area = (p->x - r->x) * (q->y - r->y) - (p->y - r->y) * (q->x - r->x);
        if ((area > 0) == (vs.cull == 1))
            return;
    }
    if (fill_mode == D3DFILL_POINT) {
        o = begin(POINT_LIST, 3);
        out = copy_one(copy_one(copy_one(o, a), b), c);
        return;
    }
    o = begin(LINES, 6);
    for (int i = 0; i < 6; i++)
        o = copy_one(o, side[i]);
    out = o;
}

/* n triangles in Direct3D's order of their vertices */
static void surface(DWORD type, const BYTE *v, const WORD *x, DWORD n)
{
#define AT(i) (v + (x ? x[i] : (i)) * stride)
    if (vs.nothing || !n)
        return;
    if ((!vs.flat || type == TRIANGLES) && fill_mode != D3DFILL_WIREFRAME && fill_mode != D3DFILL_POINT) {
        emit(type, v, x, type == TRIANGLES ? 3 * n : n + 2);
        return;
    }
    for (DWORD i = 0; i < n; i++)
        if (type == TRIANGLES)
            face(AT(3 * i), AT(3 * i + 1), AT(3 * i + 2));
        else if (type == FAN)
            face(AT(i + 1), AT(i + 2), AT(0));
        else if (i & 1)
            face(AT(i), AT(i + 2), AT(i + 1));
        else
            face(AT(i), AT(i + 1), AT(i + 2));
#undef AT
}

/* triangles with a fourth word after each three indices */
static void quads_of_words(const BYTE *v, const WORD *x, DWORD n)
{
    WORD list[3 * 128];

    while (n) {
        const DWORD now = n < 128 ? n : 128;
        WORD *l = list;
        for (n -= now; l < list + 3 * now; l += 3, x += 4) {
            l[0] = x[0];
            l[1] = x[1];
            l[2] = x[2];
        }
        surface(TRIANGLES, v, list, now);
    }
}

static void lines(DWORD type, const BYTE *v, const WORD *x, DWORD n)
{
    if (!vs.nothing && n)
        emit(type, v, x, type == LINES ? 2 * n : n + 1);
}

/* ----------------------------------------------------------- commands */

/* Fills with the 3D engine: the only one that knows where the pixels of a
 * depth buffer are, and it can do the target at the same time. rt NULL: only
 * the depth buffer. */
static void paint(LPDDRAWI_DDRAWSURFACE_LCL rt, DWORD color, LPDDRAWI_DDRAWSURFACE_LCL zb, DWORD what, float depth,
                  DWORD stencil, const RECT *r, DWORD n)
{
    LPDDRAWI_DDRAWSURFACE_GBL g = rt ? rt->lpGbl : zb->lpGbl;
    DWORD rb = RB_PLANE_MASK | RB_ROUND | RB_ZBLOCK16;
    int w = g->wWidth, h = g->wHeight;

    enter_3d();
    owner = NULL;                       /* not the registers of any context */
    if (rt) {
        const DDPIXELFORMAT *pf = format_of(rt);
        set(TARGET, card + (g->fpVidMem - VIDMEM_BASE));
        set(TPITCH, (DWORD)g->lPitch / (pf->dwRGBBitCount / 8));
        set(PLANE_BITS, 0xFFFFFFFF);
        rb |= RB_FORMAT(target_format(pf));
    } else {                            /* some target there must be; it is not changed */
        set(TARGET, card + (g->fpVidMem - VIDMEM_BASE));
        set(TPITCH, (DWORD)g->lPitch / bytes_of(zb));
        set(PLANE_BITS, 0);
        rb |= RB_FORMAT(bytes_of(zb) == 4 ? 6 : 4);
    }
    if (zb && what & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) {
        const BOOL deep = bytes_of(zb) == 4;
        set(ZOFFSET, card + (zb->lpGbl->fpVidMem - VIDMEM_BASE));
        set(ZPITCH, (DWORD)zb->lpGbl->lPitch / (deep ? 4 : 2));
        set(ZSTENCIL, (deep ? ZS_Z24 : 0) | ZS_Z_TEST(7) | (what & D3DCLEAR_ZBUFFER ? ZS_Z_WRITE : 0) | ZS_S_TEST(7) |
                      ZS_FAIL(2) | ZS_PASS(2) | ZS_ZFAIL(2));
        set(STENCILREF, (stencil & 255) | 0xFFFF0000);
        rb |= RB_Z | (what & D3DCLEAR_STENCIL ? RB_STENCIL : 0);
    }
    set(RBCNTL, rb);
    set(PPCNTL, PP_SCISSOR | PP_BLEND(0));
    set(UNIT + TXCBLEND, unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_DIFFUSE, FALSE));
    set(UNIT + TXABLEND, unit(TB_ADD, FROM_ZERO, FROM_ZERO, FROM_DIFFUSE, TRUE));
    set(SETUP, SE_ROUND | SE_COLORS(2u) | SE_FOG_GOURAUD | SE_CW_SOLID | SE_CCW_SOLID);
    set(CORNER, 0);
    set(EXTENT, (DWORD)(h - 1) << 16 | (DWORD)(w - 1));
    for (; n; n--, r++) {
        const float x0 = (float)(r->left > 0 ? r->left : 0) - 0.5f, x1 = (float)(r->right < w ? r->right : w) - 0.5f;
        const float y0 = (float)(r->top > 0 ? r->top : 0) - 0.5f, y1 = (float)(r->bottom < h ? r->bottom : h) - 0.5f;
        DWORD *o;
        if (x0 >= x1 || y0 >= y1)
            continue;
        room_for(3 + 4 * 5);
        o = out;
        *o++ = PACKET3(DRAW_IMMD, 2 + 4 * 5);
        *o++ = VF_XYZW | VF_COLOR;
        *o++ = STRIP | VC_INLINE | 4 << 16;
        for (int i = 0; i < 4; i++) {
            *o++ = bits(i & 1 ? x1 : x0);
            *o++ = bits(i & 2 ? y1 : y0);
            *o++ = bits(depth);
            *o++ = 0x3F800000;
            *o++ = color;
        }
        out = o;
    }
}

/* DDRAW's fill of a depth buffer, how programs before DirectX 7 clear it */
BOOL depth_fill(LPDDRAWI_DDRAWSURFACE_LCL z, const RECTL *r, DWORD value)
{
    const DDPIXELFORMAT *p = format_of(z);
    const RECT rect = { r->left, r->top, r->right, r->bottom };
    if ((p->dwZBufferBitDepth != 16 && p->dwZBufferBitDepth != 32) || !fpu_begin())
        return FALSE;
    if (p->dwZBufferBitDepth == 16)
        paint(NULL, 0, z, D3DCLEAR_ZBUFFER, (float)(value & 0xFFFF) / 65535.0f, 0, &rect, 1);
    else
        paint(NULL, 0, z, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, (float)(value & 0xFFFFFF) / 16777215.0f, value >> 24, &rect, 1);
    fpu_end();
    return TRUE;
}

static void clear(CONTEXT3D *c, const D3DHAL_DP2CLEAR *p, DWORD n)
{
    const RECT whole = { c->vx, c->vy, c->vx + c->vw, c->vy + c->vh }, *r = p->Rects;
    DWORD what = p->dwFlags, color = p->dwFillColor;
    LPDDRAWI_DDRAWSURFACE_GBL g;
    const DDPIXELFORMAT *pf;
    DWORD to;
    int dx;

    if (!drawable(c->rt))
        return;
    if (!n) {
        r = &whole;
        n = 1;
    }
    if (!c->zb)
        what &= ~(DWORD)(D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
    else if (!(format_of(c->zb)->dwFlags & DDPF_STENCILBUFFER))
        what &= ~(DWORD)D3DCLEAR_STENCIL;
    if (!(what & (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)))
        return;
    g = c->rt->lpGbl;
    pf = format_of(c->rt);
    to = place(g->fpVidMem, (DWORD)g->lPitch, pf->dwRGBBitCount / 8, &dx);
    if (what & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL) || !to) {
        const BOOL by_w = what & D3DCLEAR_ZBUFFER && c->rs[D3DRENDERSTATE_ZENABLE] == D3DZB_USEW;
        paint(what & D3DCLEAR_TARGET ? c->rt : NULL, color, c->zb, what, by_w ? depth_for_w(c, p->dvFillDepth) : p->dvFillDepth,
              p->dwFillStencil, r, n);
        return;
    }
    if (pf->dwRGBBitCount == 16)
        color = pf->dwGBitMask == 0xF0 ? (color >> 16 & 0xF000) | (color >> 12 & 0xF00) | (color >> 8 & 0xF0) | (color >> 4 & 0xF)
              : pf->dwGBitMask == 0x7E0 ? (color >> 8 & 0xF800) | (color >> 5 & 0x7E0) | (color >> 3 & 0x1F)
                                        : (color >> 16 & 0x8000) | (color >> 9 & 0x7C00) | (color >> 6 & 0x3E0) | (color >> 3 & 0x1F);
    if (in_3d)
        leave_3d();
    for (; n; n--, r++) {
        int x0 = r->left > 0 ? r->left : 0, y0 = r->top > 0 ? r->top : 0;
        int x1 = r->right < (int)g->wWidth ? r->right : (int)g->wWidth, y1 = r->bottom < (int)g->wHeight ? r->bottom : (int)g->wHeight;
        fill(to, pf->dwRGBBitCount / 8, color, dx + x0, y0, x1 - x0, y1 - y0);
    }
}

/* A level that texels are read from: by its LCL, or in DirectX 8 and on
 * Windows XP by what CreateSurfaceEx saw. */
#define BY_COPY(c) (!SYSTEM_LCL_STAYS || (c)->dx8)
typedef struct {
    LPDDRAWI_DDRAWSURFACE_LCL lcl;
    const SURF *copy;
    const BYTE *at;
    LONG pitch;
    DWORD w, bytes;
    const FORMAT *f;            /* of compressed ones */
} SOURCE;

static BOOL from_surface(SOURCE *s)
{
    if (s->copy) {
        const FORMAT *f = s->copy->format ? &texture_formats[s->copy->format - 1] : NULL;
        if (!f || !s->copy->at)
            return FALSE;
        s->at = s->copy->at;
        s->pitch = s->copy->pitch;
        s->w = s->copy->w;
        s->f = in_blocks(f) ? f : NULL;
        s->bytes = in_blocks(f) ? 0 : f->bits / 8;
        return TRUE;
    }
    if (!s->lcl)
        return FALSE;
    s->at = pixels_of(s->lcl);
    s->pitch = s->lcl->lpGbl->lPitch;
    s->w = s->lcl->lpGbl->wWidth;
    s->f = compressed(s->lcl);
    s->bytes = bytes_of(s->lcl);
    return TRUE;
}

static BOOL lower(const CONTEXT3D *c, SOURCE *s)
{
    if (s->copy)
        s->copy = s->copy->below ? find_surf(c->dd, c->pid, s->copy->below) : NULL;
    else
        s->lcl = next_level(s->lcl);
    return (s->copy || s->lcl) && from_surface(s);
}

/* Replacing a texture that no longer fits alongside the others can cost
 * a full engine drain per draw. For a large, tightly packed level, put
 * the bytes in the command ring instead. The 2D engine sees them as
 * 32-bit pixels, regardless of the texture's colour format. */
static BOOL stream_level(LPDDRAWI_DDRAWSURFACE_LCL dl, const SOURCE *s, DWORD w, DWORD h)
{
    LPDDRAWI_DDRAWSURFACE_GBL g = dl->lpGbl;
    const DWORD row = w * s->bytes;
    DWORD pitch, words, rows;
    int x;

    /* At 8 MiB the ring wins under pressure. On the 16 MiB test card
     * direct writes were faster for the larger working set. */
    if (m6->vram > (8u << 20) || host_texture(g->fpVidMem))
        return FALSE;
    /* Only DirectX 7 on Windows 98 keeps the source LCL for us. */
    if (!m6->ring || !s->lcl || !(s->lcl->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
        !(dl->ddsCaps.dwCaps & DDSCAPS_VIDEOMEMORY) || w != s->w || w != g->wWidth ||
        h > s->lcl->lpGbl->wHeight || h > g->wHeight || row != (DWORD)s->pitch || row != (DWORD)g->lPitch ||
        row < M6_PITCH || row > 8192 || row * h < 4096)
        return FALSE;
    pitch = place(g->fpVidMem, row, 4, &x);
    if (!pitch || h > (m6->vram - (g->fpVidMem - VIDMEM_BASE)) / row)
        return FALSE;
    if (in_3d)
        leave_3d();
    words = row / 4;
    rows = (4096 - 10) / words;        /* leave room for the packet header even after a ring reset */
    for (DWORD y = 0; y < h; ) {
        DWORD n = h - y < rows ? h - y : rows;
        DWORD count = n * words;
        room_for(10 + count);
        out[0] = PACKET3(HOSTDATA_BLT, 9 + count);
        out[1] = (GMC_PITCH_OFFSETS & ~GMC_SRC_PITCH_OFFSET) | GMC_DST_CLIPPING | GMC_WR_MSK_DIS |
                 GMC_CLR_CMP_DIS | GMC_BRUSH_NONE | GMC_SRC_HOST | GMC_SRC_COLOR | (6u << 8) | (0xCCu << 16);
        out[2] = pitch;
        out[3] = y << 16 | (DWORD)x;
        out[4] = (y + n) << 16 | ((DWORD)x + words);
        out[5] = out[6] = 0;
        out[7] = out[3];
        out[8] = n << 16 | words;
        out[9] = count;
        memcpy(out + 10, s->at + y * row, count * 4);
        out += 10 + count;
        y += n;
    }
    return TRUE;
}

/* the rectangle of a texture, or of one face, with the levels below */
static void load_levels(const CONTEXT3D *c, LPDDRAWI_DDRAWSURFACE_LCL dl, SOURCE s, RECTL r, int x, int y)
{
    BOOL more = dl && from_surface(&s), idle = FALSE;
    while (more && s.w > dl->lpGbl->wWidth)         /* the largest levels may stay behind */
        more = lower(c, &s);
    for (; dl && more; dl = next_level(dl), more = lower(c, &s)) {
        LPDDRAWI_DDRAWSURFACE_GBL dg = dl->lpGbl;
        const FORMAT *f = compressed(dl);
        DWORD bytes = bytes_of(dl);
        int w = r.right - r.left, h = r.bottom - r.top;
        BYTE *to;
        const BYTE *from;
        if (s.f != f || (!f && s.bytes != bytes))
            break;
        if (x + w > (int)dg->wWidth)
            w = (int)dg->wWidth - x;
        if (y + h > (int)dg->wHeight)
            h = (int)dg->wHeight - y;
        BOOL queued = w > 0 && h > 0 && !f && !x && !y && !r.left && !r.top && stream_level(dl, &s, w, h);
        if (!queued && !idle) {
            submit();
            engine_wait();              /* it may still draw with the old texels */
        }
        idle = !queued;
        if (w > 0 && h > 0 && f) {          /* whole blocks, in system memory one behind the other */
            const DWORD block = f->bits * 2, tight = tight_row(s.w, f), row = row_of(dg->wWidth, f);
            const DWORD part = tight_row((DWORD)w + (x & 3), f);
            to = pixels_of(dl) + (DWORD)y / 4 * row + (DWORD)x / 4 * block;
            from = s.at + (DWORD)r.top / 4 * tight + (DWORD)r.left / 4 * block;
            for (DWORD n = rows_of((DWORD)h + (y & 3), f); n; n--, to += row, from += tight)
                memcpy(to, from, part);
        } else if (!queued && w > 0 && h > 0) {
            to = pixels_of(dl) + y * dg->lPitch + x * (int)bytes;
            from = s.at + r.top * s.pitch + r.left * (int)bytes;
            if (dg->lPitch == s.pitch && w * (int)bytes == dg->lPitch)
                memcpy(to, from, (DWORD)(h * dg->lPitch));
            else
                for (; h; h--, to += dg->lPitch, from += s.pitch)
                    memcpy(to, from, (DWORD)w * bytes);
        }
        x >>= 1;
        y >>= 1;
        r.left >>= 1;
        r.top >>= 1;
        r.right = (r.right + 1) >> 1;
        r.bottom = (r.bottom + 1) >> 1;
    }
}

/* face n of a cube map whose sides have w texels; its smaller levels have the same number */
static SURF *face_copy(const CONTEXT3D *c, DWORD cube, DWORD w, int n)
{
    for (int i = 0; i < PAGES; i++)
        if (pages[i].dd == c->dd && pages[i].pid == c->pid)
            for (int k = 0; k < 256; k++)
                if (surfs[i][k].cube_of == cube && surfs[i][k].face == n + 1 && surfs[i][k].w == w)
                    return &surfs[i][k];
    return NULL;
}

static void load_texture(CONTEXT3D *c, const D3DHAL_DP2TEXBLT *p)
{
    SURF *d = p->dwDDDestSurface ? find_surf(c->dd, c->pid, p->dwDDDestSurface) : NULL;
    SURF *s = d ? find_surf(c->dd, c->pid, p->dwDDSrcSurface) : NULL;

    if (!d || !s || !d->lcl || (!s->lcl && !BY_COPY(c)))
        return;
    texels_changed = 1;
    if (!d->cube || !(p->dwFlags & DDSCAPS2_CUBEMAP_ALLFACES)) {
        load_levels(c, d->lcl, BY_COPY(c) ? (SOURCE){ .copy = s } : (SOURCE){ .lcl = s->lcl }, p->rSrc, p->pDest.x, p->pDest.y);
        return;
    }
    for (int i = 0; i < FACES; i++)
        if (p->dwFlags & DDSCAPS2_CUBEMAP_POSITIVEX << i)
            load_levels(c, face_of(d->lcl, i), BY_COPY(c) ? (SOURCE){ .copy = face_copy(c, p->dwDDSrcSurface, s->w, i) }
                                                      : (SOURCE){ .lcl = face_of(s->lcl, i) }, p->rSrc, p->pDest.x, p->pDest.y);
}

/* The older texture states alias stage zero. Compare against the stage,
 * since a texture stage command may have changed it since the last render
 * state command. */
static DWORD render_change(CONTEXT3D *c, DWORD rs, DWORD v)
{
    DWORD *t = c->tss[0];
    switch (rs) {
    case D3DRENDERSTATE_TEXTUREHANDLE:
        if (t[D3DTSS_TEXTUREMAP] == v)
            return FRESH;
        t[D3DTSS_TEXTUREMAP] = v;
        return NEW_TEXTURE(0);
    case D3DRENDERSTATE_TEXTUREADDRESS:
        t[D3DTSS_ADDRESSU] = t[D3DTSS_ADDRESSV] = v;
        break;
    case D3DRENDERSTATE_TEXTUREADDRESSU:
        t[D3DTSS_ADDRESSU] = v;
        break;
    case D3DRENDERSTATE_TEXTUREADDRESSV:
        t[D3DTSS_ADDRESSV] = v;
        break;
    case D3DRENDERSTATE_TEXTUREMAG:
        v = v == D3DFILTER_LINEAR ? D3DTFG_LINEAR : D3DTFG_POINT;
        if (t[D3DTSS_MAGFILTER] == v)
            return FRESH;
        t[D3DTSS_MAGFILTER] = v;
        return refilter(0);
    case D3DRENDERSTATE_TEXTUREMIN: {
        static const BYTE min[7] = { 1, 1, 2, 1, 2, 1, 2 }, mip[7] = { 1, 1, 1, 2, 2, 3, 3 };
        if (v > 6)
            v = 1;
        if (t[D3DTSS_MINFILTER] == min[v] && t[D3DTSS_MIPFILTER] == mip[v])
            return FRESH;
        t[D3DTSS_MINFILTER] = min[v];
        t[D3DTSS_MIPFILTER] = mip[v];
        return refilter(0);
    }
    case D3DRENDERSTATE_TEXTUREMAPBLEND: {
        static const struct { BYTE op; WORD alpha; } blend[9] = {
            { D3DTOP_MODULATE, ALPHA_OLD }, { D3DTOP_SELECTARG1, D3DTOP_SELECTARG1 }, { D3DTOP_MODULATE, ALPHA_OLD },
            { D3DTOP_BLENDTEXTUREALPHA, D3DTOP_SELECTARG2 }, { D3DTOP_MODULATE, D3DTOP_MODULATE },
            { D3DTOP_SELECTARG1, D3DTOP_SELECTARG1 }, { D3DTOP_MODULATE, D3DTOP_MODULATE },
            { D3DTOP_SELECTARG1, D3DTOP_SELECTARG1 }, { D3DTOP_ADD, D3DTOP_SELECTARG2 },
        };
        if (v > 8)
            v = 2;
        t[D3DTSS_COLOROP] = blend[v].op;
        t[D3DTSS_ALPHAOP] = blend[v].alpha;
        t[D3DTSS_COLORARG1] = t[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
        t[D3DTSS_COLORARG2] = t[D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
        c->tss[1][D3DTSS_COLOROP] = D3DTOP_DISABLE;
        break;
    }
    default:
        if (c->rs[rs] == v)
            return FRESH;
        if (rs == D3DRENDERSTATE_COLORKEYENABLE)
            return NEW_TEXTURE(0);
        if (of_pixels(rs))
            return NEW_PIXELS;
        if (rs == D3DRENDERSTATE_ZENABLE || rs == COLOR_WRITES)
            return STALE;
    }
    return NEW_PIPELINE;
}

static PARSE_UNKNOWN parse_unknown;

#define READY() \
    if (stale && stale < NEW_PIPELINE && (!(stale & NEW_TEXTURES) || retexture(c, stale & NEW_TEXTURES))) { \
        if (stale & NEW_PIXELS) \
            repixel(c); \
        stale = FRESH; \
    } else if (stale) { \
        if (!prepare(c)) { d->ddrval = DDERR_SURFACELOST; return HANDLED; } \
        fill_mode = c->rs[D3DRENDERSTATE_FILLMODE]; \
        stale = FRESH; \
    }
#define V(i) (v + (DWORD)(i) * size)
#define SAID(i) said = d->dwVertexLength > (DWORD)(i) ? d->dwVertexLength - (i) : 0;

/* where a vertex or index buffer of DirectX 8 is now */
static const BYTE *buffer(const CONTEXT3D *c, DWORD handle)
{
    const SURF *s = handle ? find_surf(c->dd, c->pid, handle) : NULL;
    return s ? s->at : NULL;
}

/* Programs give DirectX 8 a range of vertices that can be too large, past the
 * end of the buffer: it is taken when its first one is near the beginning of
 * the indices and its last one near their end. */
static BOOL has(const WORD *x, DWORD n, DWORD least, DWORD most)
{
    const DWORD some = n < 48 ? n : 48;
    DWORD i, k;
    for (i = 0; i < some && x[i] != least; i++)
        ;
    for (k = 0; k < some && x[n - 1 - k] != most; k++)
        ;
    return i < some && k < some;
}

/* by D3DPRIMITIVETYPE */
static void primitives(DWORD type, const BYTE *v, const WORD *x, DWORD n)
{
    if (vs.nothing || !n)
        return;
    switch (type) {
    case D3DPT_POINTLIST:     points(v, x, n); break;
    case D3DPT_LINELIST:      lines(LINES, v, x, n); break;
    case D3DPT_LINESTRIP:     lines(LINE_STRIP, v, x, n); break;
    case D3DPT_TRIANGLELIST:  surface(TRIANGLES, v, x, n); break;
    case D3DPT_TRIANGLESTRIP: surface(STRIP, v, x, n); break;
    case D3DPT_TRIANGLEFAN:   surface(FAN, v, x, n); break;
    }
}

/* dwVertexSize shares its place with ddrval. After DDERR_WASSTILLDRAWING a
 * runtime that calls again with the same block has lost it (win98rw did):
 * without this the first triangles after a flip were gone. */
static DWORD vertex_size(const D3DHAL_DRAWPRIMITIVES2DATA *d)
{
    static const BYTE coords[4] = { 8, 12, 16, 4 };
    DWORD t = d->dwVertexType, size = d->dwVertexSize;

    if ((size && size < 256) || !t)
        return size;
    size = 16 + (t & D3DFVF_RESERVED1 ? 4 : 0) + (t & D3DFVF_DIFFUSE ? 4 : 0) + (t & D3DFVF_SPECULAR ? 4 : 0);
    for (DWORD i = 0; i < (t >> 8 & 15); i++)
        size += coords[t >> (16 + 2 * i) & 3];
    return size;
}

static DWORD draw(LPD3DHAL_DRAWPRIMITIVES2DATA d)
{
    CONTEXT3D *c = find_context(d->dwhContext);
    const BYTE *p = (const BYTE *)d->lpDDCommands->lpGbl->fpVidMem + d->dwCommandOffset, *start = p;
    const BYTE *end = p + d->dwCommandLength, *v, *user = NULL;
    DWORD size = vertex_size(d);
    DWORD i, n, type = d->dwVertexType;

    if (d->dwFlags & D3DHALDP2_USERMEMVERTICES) {
        v = (const BYTE *)d->lpVertices + d->dwVertexOffset;
        if (!MAY_BE_USERS(v)) {
            d->ddrval = DDERR_INVALIDPARAMS;
            return HANDLED;
        }
    } else
        v = d->lpDDVertex ? (const BYTE *)d->lpDDVertex->lpGbl->fpVidMem + d->dwVertexOffset : NULL;
    d->dwErrorOffset = 0;
    d->ddrval = DD_OK;
    if (!c) {
        d->ddrval = CONTEXT_BAD;
        return HANDLED;
    }
    if (c->rt && still_shown(c->rt->lpGbl->fpVidMem)) {
        d->ddrval = DDERR_WASSTILLDRAWING;      /* the runtime calls again */
        return HANDLED;
    }
    c->used = ++tick;
    if (c->dx8) {
        type = c->fvf;
        size = c->stride;
        user = v;
        v = c->user ? user : buffer(c, c->vertices);
    }
    take_engine();
    /* a texture's colour key can change without a command */
    if (owner != c || !in_3d || texels_changed || c->rs[D3DRENDERSTATE_COLORKEYENABLE] || fvf != type || !c->rt ||
        c->rt->lpGbl->fpVidMem != at_target || (c->zb ? c->zb->lpGbl->fpVidMem : 0) != at_depth)
        stale = STALE;
    fvf = type;
    stride = size;
    said_least = said = 0;

    while (p < end) {
        const D3DHAL_DP2COMMAND *cmd = (const D3DHAL_DP2COMMAND *)p;
        const BYTE *q = p + sizeof *cmd;
        const BYTE *w;
        n = cmd->wPrimitiveCount;

        switch (cmd->bCommand) {
        /* ---- states */
        case D3DDP2OP_RENDERSTATE:
            for (i = 0; i < n; i++, q += 8) {
                DWORD s = ((const DWORD *)q)[0], val = ((const DWORD *)q)[1];
                if (s < STATES) {
                    if (d->lpdwRStates)
                        d->lpdwRStates[s] = val;
                    stale |= render_change(c, s, val);
                    c->rs[s] = val;
                }
            }
            break;
        case D3DDP2OP_TEXTURESTAGESTATE:
            for (i = 0; i < n; i++, q += 8) {
                const D3DHAL_DP2TEXTURESTAGESTATE *s = (const D3DHAL_DP2TEXTURESTAGESTATE *)q;
                if (s->wStage < UNITS && s->TSState < STAGE_STATES) {
                    DWORD *t = c->tss[s->wStage];
                    if (t[s->TSState] == s->dwValue && s->TSState != D3DTSS_ADDRESS)
                        continue;
                    t[s->TSState] = s->dwValue;
                    if (s->TSState == D3DTSS_ADDRESS)
                        t[D3DTSS_ADDRESSU] = t[D3DTSS_ADDRESSV] = s->dwValue;
                    if (s->TSState == D3DTSS_MAGFILTER || s->TSState == D3DTSS_MINFILTER || s->TSState == D3DTSS_MIPFILTER)
                        stale |= refilter(s->wStage);
                    else
                        stale |= s->TSState == D3DTSS_TEXTUREMAP ? NEW_TEXTURE(s->wStage) : NEW_PIPELINE;
                }
            }
            break;
        case D3DDP2OP_VIEWPORTINFO: {
            const D3DHAL_DP2VIEWPORTINFO *s = (const D3DHAL_DP2VIEWPORTINFO *)q;
            for (i = 0; i < n; i++, s++) {
                c->vx = (int)s->dwX;
                c->vy = (int)s->dwY;
                c->vw = (int)s->dwWidth;
                c->vh = (int)s->dwHeight;
            }
            q = (const BYTE *)s;
            stale = STALE;
            break;
        }
        case D3DDP2OP_SETRENDERTARGET: {
            const D3DHAL_DP2SETRENDERTARGET *s = (const D3DHAL_DP2SETRENDERTARGET *)q;
            for (i = 0; i < n; i++, s++) {
                c->rt = with_handle(c, s->hRenderTarget);
                c->zb = s->hZBuffer ? with_handle(c, s->hZBuffer) : NULL;
            }
            q = (const BYTE *)s;
            stale = STALE;
            break;
        }
        case D3DDP2OP_WINFO:
            for (i = 0; i < n; i++, q += sizeof(D3DHAL_DP2WINFO)) {
                const D3DHAL_DP2WINFO *w = (const D3DHAL_DP2WINFO *)q;
                if (w->dwWFar > 0) {
                    c->w_near = w->dwWNear;
                    c->w_far = w->dwWFar;
                }
            }
            stale = STALE;
            break;
        case D3DDP2OP_ZRANGE:
        case D3DDP2OP_SETPRIORITY:
        case D3DDP2OP_SETTEXLOD:
            q += n * 8;
            break;
        case D3DDP2OP_UPDATEPALETTE:    /* the colours follow; a game's texture in system memory can have some */
            for (i = 0; i < n && q < end; i++)
                q += sizeof(D3DHAL_DP2UPDATEPALETTE) + ((const D3DHAL_DP2UPDATEPALETTE *)q)->wNumEntries * 4;
            break;
        case D3DDP2OP_SETPALETTE:
            q += n * sizeof(D3DHAL_DP2SETPALETTE);
            break;
        case D3DDP2OP_CLEAR:
            clear(c, (const D3DHAL_DP2CLEAR *)q, n);
            q += 16 + n * sizeof(RECT);
            stale = STALE;
            break;
        case D3DDP2OP_TEXBLT:
            for (i = 0; i < n; i++, q += sizeof(D3DHAL_DP2TEXBLT))
                load_texture(c, (const D3DHAL_DP2TEXBLT *)q);
            stale = STALE;
            break;

        /* ---- points and lines */
        case D3DDP2OP_POINTS:
            READY()
            for (i = 0; i < n; i++, q += 4)
                if (!vs.nothing && ((const WORD *)q)[0])
                    points(V(((const WORD *)q)[1]), NULL, ((const WORD *)q)[0]);
            break;
        case D3DDP2OP_LINELIST:
            READY()
            lines(LINES, V(*(const WORD *)q), NULL, n);
            q += 2;
            break;
        case D3DDP2OP_LINESTRIP:
            READY()
            lines(LINE_STRIP, V(*(const WORD *)q), NULL, n);
            q += 2;
            break;
        case D3DDP2OP_INDEXEDLINELIST:
            READY()
            SAID(0)
            lines(LINES, v, (const WORD *)q, n);
            q += 4 * n;
            break;
        case D3DDP2OP_INDEXEDLINELIST2:
            READY()
            SAID(*(const WORD *)q)
            lines(LINES, V(*(const WORD *)q), (const WORD *)q + 1, n);
            q += 2 + 4 * n;
            break;
        case D3DDP2OP_INDEXEDLINESTRIP:
            READY()
            SAID(*(const WORD *)q)
            lines(LINE_STRIP, V(*(const WORD *)q), (const WORD *)q + 1, n);
            q += 2 + 2 * (n + 1);
            break;
        case D3DDP2OP_LINELIST_IMM:
            READY()
            w = (const BYTE *)((DWORD)(q + 3) & ~3u);
            lines(LINES, w, NULL, n);
            q = w + 2 * n * size;
            break;

        /* ---- triangles */
        case D3DDP2OP_TRIANGLELIST:
            READY()
            surface(TRIANGLES, V(*(const WORD *)q), NULL, n);
            q += 2;
            break;
        case D3DDP2OP_TRIANGLESTRIP:
            READY()
            surface(STRIP, V(*(const WORD *)q), NULL, n);
            q += 2;
            break;
        case D3DDP2OP_TRIANGLEFAN:
            READY()
            surface(FAN, V(*(const WORD *)q), NULL, n);
            q += 2;
            break;
        case D3DDP2OP_INDEXEDTRIANGLELIST:      /* a fourth word after each three */
            READY()
            said = 0;
            quads_of_words(v, (const WORD *)q, n);
            q += 8 * n;
            break;
        case D3DDP2OP_INDEXEDTRIANGLELIST2:
            READY()
            SAID(*(const WORD *)q)
            surface(TRIANGLES, V(*(const WORD *)q), (const WORD *)q + 1, n);
            q += 2 + 6 * n;
            break;
        case D3DDP2OP_INDEXEDTRIANGLESTRIP:
            READY()
            SAID(*(const WORD *)q)
            surface(STRIP, V(*(const WORD *)q), (const WORD *)q + 1, n);
            q += 2 + 2 * (n + 2);
            break;
        case D3DDP2OP_INDEXEDTRIANGLEFAN:
            READY()
            SAID(*(const WORD *)q)
            surface(FAN, V(*(const WORD *)q), (const WORD *)q + 1, n);
            q += 2 + 2 * (n + 2);
            break;
        case D3DDP2OP_TRIANGLEFAN_IMM:
            READY()
            w = (const BYTE *)((DWORD)(q + 4 + 3) & ~3u);
            surface(FAN, w, NULL, n);
            q = w + (n + 2) * size;
            break;

        /* ---- DirectX 8: everything lies in buffers, and the counts are whole */
        case D3DDP2OP_SETVERTEXSHADER:          /* without shaders it is a vertex format */
            for (i = 0; i < n; i++, q += 4)
                fvf = c->fvf = *(const DWORD *)q;
            if (!c->dx8) {
                c->dx8 = TRUE;
                user = v;
            }
            stale = STALE;
            break;
        case D3DDP2OP_SETSTREAMSOURCE:
            for (i = 0; i < n; i++, q += sizeof(STREAM8)) {
                const STREAM8 *s = (const STREAM8 *)q;
                if (s->stream)
                    continue;
                c->vertices = s->buffer;
                c->user = FALSE;
                v = buffer(c, s->buffer);
                if (size != s->stride)
                    stale = STALE;
                size = stride = c->stride = s->stride;
            }
            break;
        case D3DDP2OP_SETSTREAMSOURCEUM:
            for (i = 0; i < n; i++, q += sizeof(STREAM8_UM)) {
                const STREAM8_UM *s = (const STREAM8_UM *)q;
                if (s->stream)
                    continue;
                c->user = TRUE;
                v = user;
                if (size != s->stride)
                    stale = STALE;
                size = stride = c->stride = s->stride;
            }
            break;
        case D3DDP2OP_SETINDICES:
            for (i = 0; i < n; i++, q += sizeof(INDICES8)) {
                c->indices = ((const INDICES8 *)q)->buffer;
                c->wide = ((const INDICES8 *)q)->stride;
            }
            break;
        case D3DDP2OP_DRAWPRIMITIVE:
        case D3DDP2OP_DRAWPRIMITIVE2: {
            const DWORD unit = cmd->bCommand == D3DDP2OP_DRAWPRIMITIVE ? size : 1;
            READY()
            for (i = 0; i < n; i++, q += sizeof(DRAW8)) {
                const DRAW8 *s = (const DRAW8 *)q;
                if (v)
                    primitives(s->type, v + s->first * unit, NULL, s->count);
            }
            break;
        }
        case D3DDP2OP_DRAWINDEXEDPRIMITIVE:
        case D3DDP2OP_DRAWINDEXEDPRIMITIVE2: {
            const BOOL whole = cmd->bCommand == D3DDP2OP_DRAWINDEXEDPRIMITIVE;
            READY()
            w = buffer(c, c->indices);
            for (i = 0; i < n; i++, q += sizeof(INDEXED8)) {
                const INDEXED8 *s = (const INDEXED8 *)q;
                if (v && w && c->wide != 4) {   /* no index is above 65535, as MaxVertexIndex says */
                    const WORD *x = (const WORD *)(w + s->first * (whole ? 2 : 1));
                    said_least = s->least;
                    said = s->vertices;
                    if (s->type != D3DPT_TRIANGLELIST || !has(x, 3 * s->count, s->least, s->least + s->vertices - 1))
                        said = 0;
                    primitives(s->type, v + s->base * (whole ? (int)size : 1), x, s->count);
                }
            }
            break;
        }
        case D3DDP2OP_CLIPPEDTRIANGLEFAN:
            READY()
            for (i = 0; i < n; i++, q += sizeof(CLIPPED8)) {
                const CLIPPED8 *s = (const CLIPPED8 *)q;
                if (v)
                    surface(FAN, v + s->first, NULL, s->count);
            }
            break;
        case D3DDP2OP_SETPIXELSHADER:           /* never any but none */
        case D3DDP2OP_DELETEVERTEXSHADER:
        case D3DDP2OP_DELETEPIXELSHADER:
            q += n * 4;
            break;

        default: {
            void *next = NULL;
            HRESULT hr = parse_unknown ? parse_unknown((void *)p, &next) : COMMAND_UNPARSED;
            if (FAILED(hr) || !next) {
                d->dwErrorOffset = (DWORD)(p - start);
                d->ddrval = FAILED(hr) ? hr : COMMAND_UNPARSED;
                return HANDLED;
            }
            q = next;
        }
        }
        p = q;
    }
    return HANDLED;
}

static DWORD WINAPI DrawPrimitives2(LPD3DHAL_DRAWPRIMITIVES2DATA d)
{
    DWORD r;
#ifdef ATIM6XP
    if (!fpu_begin()) {
        d->ddrval = DDERR_OUTOFMEMORY;
        return HANDLED;
    }
    r = guarded(draw, d);
    if (r == FAULT) {                   /* in the program's memory */
        owner = NULL;                   /* the registers are as far as it got */
        d->ddrval = DDERR_INVALIDPARAMS;
        r = HANDLED;
    }
    submit();
    fpu_end();
#else
    r = draw(d);
    submit();
#endif
    return r;
}

static DWORD WINAPI ValidateTextureStageState(LPD3DHAL_VALIDATETEXTURESTAGESTATEDATA d)
{
    CONTEXT3D *c = find_context(d->dwhContext);
    const DWORD ops = 1u << D3DTOP_DISABLE | 1u << D3DTOP_SELECTARG1 | 1u << D3DTOP_SELECTARG2 | 1u << D3DTOP_MODULATE |
                      1u << D3DTOP_MODULATE2X | 1u << D3DTOP_MODULATE4X | 1u << D3DTOP_ADD | 1u << D3DTOP_ADDSIGNED |
                      1u << D3DTOP_ADDSIGNED2X | 1u << D3DTOP_SUBTRACT | 1u << D3DTOP_ADDSMOOTH |
                      1u << D3DTOP_BLENDDIFFUSEALPHA | 1u << D3DTOP_BLENDTEXTUREALPHA | 1u << D3DTOP_BLENDFACTORALPHA |
                      1u << D3DTOP_BLENDTEXTUREALPHAPM | 1u << D3DTOP_BLENDCURRENTALPHA | 1u << D3DTOP_MODULATEALPHA_ADDCOLOR |
                      1u << D3DTOP_MODULATECOLOR_ADDALPHA | 1u << D3DTOP_MODULATEINVALPHA_ADDCOLOR |
                      1u << D3DTOP_MODULATEINVCOLOR_ADDALPHA | 1u << D3DTOP_DOTPRODUCT3 | 1u << D3DTOP_BUMPENVMAP |
                      1u << OP_MULTIPLYADD | 1u << OP_LERP;
    int bumps = 0;
    d->ddrval = DD_OK;
    d->dwNumPasses = 1;
    for (int s = 0; c && s < UNITS; s++) {
        DWORD op = c->tss[s][D3DTSS_COLOROP];
        if (op == D3DTOP_DISABLE)
            break;
        if (op > 31 || !(ops >> op & 1)) {
            d->ddrval = D3DERR_UNSUPPORTEDCOLOROPERATION;
            d->dwNumPasses = 0;
        }
        if (op == D3DTOP_BUMPENVMAP && (bumps++ || s == UNITS - 1)) {
            d->ddrval = D3DERR_TOOMANYOPERATIONS;
            d->dwNumPasses = 0;
        }
        SURF *t = texture(c, s);
        if (t && is_yuv(t) && s - bumps) {
            d->ddrval = D3DERR_WRONGTEXTUREFORMAT;
            d->dwNumPasses = 0;
        }
    }
    return HANDLED;
}

/* --------------------------------------------------------------- caps */

static DDSURFACEDESC formats[NOLD];
#define NONPOW2CONDITIONAL 0x100        /* other sizes with one level and clamped coordinates */
static D3DHAL_GLOBALDRIVERDATA global;
static D3DHAL_CALLBACKS callbacks;

static void prim_caps(D3DPRIMCAPS *p)
{
    p->dwSize = sizeof *p;
    p->dwMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW;
    p->dwRasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SUBPIXEL | D3DPRASTERCAPS_FOGVERTEX |
                      D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_MIPMAPLODBIAS | D3DPRASTERCAPS_ZBIAS | D3DPRASTERCAPS_ANISOTROPY |
                      D3DPRASTERCAPS_WBUFFER;
    p->dwZCmpCaps = p->dwAlphaCmpCaps = 0xFF;
    p->dwSrcBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_INVSRCALPHA |
                        D3DPBLENDCAPS_DESTALPHA | D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_DESTCOLOR |
                        D3DPBLENDCAPS_INVDESTCOLOR | D3DPBLENDCAPS_SRCALPHASAT | D3DPBLENDCAPS_BOTHSRCALPHA | D3DPBLENDCAPS_BOTHINVSRCALPHA;
    p->dwDestBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR | D3DPBLENDCAPS_INVSRCCOLOR |
                         D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_DESTALPHA |
                         D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_INVDESTCOLOR;
    p->dwShadeCaps = D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARFLATRGB |
                     D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAFLATBLEND | D3DPSHADECAPS_ALPHAGOURAUDBLEND |
                     D3DPSHADECAPS_FOGFLAT | D3DPSHADECAPS_FOGGOURAUD;
    p->dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_POW2 | NONPOW2CONDITIONAL | D3DPTEXTURECAPS_ALPHA |
                       D3DPTEXTURECAPS_TRANSPARENCY | D3DPTEXTURECAPS_PROJECTED | D3DPTEXTURECAPS_CUBEMAP;
    p->dwTextureFilterCaps =
        D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MIPNEAREST | D3DPTFILTERCAPS_MIPLINEAR |
        D3DPTFILTERCAPS_LINEARMIPNEAREST | D3DPTFILTERCAPS_LINEARMIPLINEAR | D3DPTFILTERCAPS_MINFPOINT |
        D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
        D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MINFANISOTROPIC;
    p->dwTextureBlendCaps = D3DPTBLENDCAPS_DECAL | D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_DECALALPHA |
                            D3DPTBLENDCAPS_MODULATEALPHA | D3DPTBLENDCAPS_COPY | D3DPTBLENDCAPS_ADD;
    p->dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP |
                              D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV;
}

#define DEVICE_CAPS (D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | \
                     D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_DRAWPRIMITIVES2 | \
                     D3DDEVCAPS_DRAWPRIMITIVES2EX | D3DDEVCAPS_HWRASTERIZATION)
#define OPERATIONS (D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_SELECTARG2 | \
                    D3DTEXOPCAPS_MODULATE | D3DTEXOPCAPS_MODULATE2X | D3DTEXOPCAPS_MODULATE4X | D3DTEXOPCAPS_ADD | \
                    D3DTEXOPCAPS_ADDSIGNED | D3DTEXOPCAPS_ADDSIGNED2X | D3DTEXOPCAPS_SUBTRACT | D3DTEXOPCAPS_ADDSMOOTH | \
                    D3DTEXOPCAPS_BLENDDIFFUSEALPHA | D3DTEXOPCAPS_BLENDTEXTUREALPHA | D3DTEXOPCAPS_BLENDFACTORALPHA | \
                    D3DTEXOPCAPS_BLENDTEXTUREALPHAPM | D3DTEXOPCAPS_BLENDCURRENTALPHA | \
                    D3DTEXOPCAPS_MODULATEALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATECOLOR_ADDALPHA | \
                    D3DTEXOPCAPS_MODULATEINVALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATEINVCOLOR_ADDALPHA | \
                    D3DTEXOPCAPS_DOTPRODUCT3 | D3DTEXOPCAPS_BUMPENVMAP)

static void caps8(CAPS8 *c)
{
    D3DPRIMCAPS p;
    prim_caps(&p);
    memset(c, 0, sizeof *c);
    c->Caps2 = 0x80000;                 /* also draws into windows */
    c->PresentationIntervals = 1;       /* each retrace; the runtime knows of others from DirectDraw's caps */
    c->DevCaps = DEVICE_CAPS | (m6->agp ? 0x1000 : 0);
    c->PrimitiveMiscCaps = p.dwMiscCaps | 0x80;         /* COLORWRITEENABLE */
    c->RasterCaps = p.dwRasterCaps & ~D3DPRASTERCAPS_SUBPIXEL;
    c->ZCmpCaps = p.dwZCmpCaps;
    c->SrcBlendCaps = p.dwSrcBlendCaps;
    c->DestBlendCaps = p.dwDestBlendCaps;
    c->AlphaCmpCaps = p.dwAlphaCmpCaps;
    c->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND |
                   D3DPSHADECAPS_FOGGOURAUD;
    c->TextureCaps = (p.dwTextureCaps & ~D3DPTEXTURECAPS_TRANSPARENCY) | 0x24000;       /* MIPMAP, CUBEMAP_POW2 */
    c->TextureFilterCaps = p.dwTextureFilterCaps & ~0x3Fu;      /* without DirectX 5's */
    c->CubeTextureFilterCaps = c->TextureFilterCaps & ~(D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR |
                                                        D3DPTFILTERCAPS_MINFANISOTROPIC);
    c->TextureAddressCaps = p.dwTextureAddressCaps;
    c->LineCaps = 0x1F;
    c->MaxTextureWidth = c->MaxTextureHeight = c->MaxTextureRepeat = c->MaxTextureAspectRatio = 2048;
    c->MaxAnisotropy = 16;
    c->MaxVertexW = 1e10f;
    c->StencilCaps = 0xFF;
    c->FVFCaps = 8 | 0x100000;          /* PSIZE */
    c->TextureOpCaps = OPERATIONS | 0x3000000;                  /* MULTIPLYADD, LERP */
    c->MaxTextureBlendStages = c->MaxSimultaneousTextures = UNITS;
    c->MaxPointSize = MAX_POINT;
    c->MaxPrimitiveCount = c->MaxVertexIndex = 0xFFFF;
    c->MaxStreams = 1;
    c->MaxStreamStride = 255;
}

/* a format as DirectX 8 is told of it */
static BOOL format8(DWORD i, DDPIXELFORMAT *p)
{
    memset(p, 0, sizeof *p);
    p->dwSize = sizeof *p;
    p->dwFlags = OUR_DDPF_D3DFORMAT;
    if (i < NFORMATS) {
        const FORMAT *f = &texture_formats[i];
        DDPIXELFORMAT old;
        describe_format(&old, f);
        p->dwFourCC = f->fourcc ? f->fourcc : f->d3d8;
        p->dwRBitMask = FOR_TEXTURES | (f->fourcc || f->chip & GREY || f->chip == DUDV ? 0 : FOR_CUBES) | (target_format(&old) ? FOR_TARGETS : 0) |
                        (p->dwFourCC == 22 || p->dwFourCC == 23 ? FOR_SCREENS : 0);
        return TRUE;
    }
    if (i >= NFORMATS + NDEPTHS)
        return FALSE;
    p->dwFourCC = depth_formats[i - NFORMATS].d3d8;
    p->dwRBitMask = FOR_DEPTH;
    return TRUE;
}

void answer(LPDDHAL_GETDRIVERINFODATA d, const void *data, DWORD size)
{
    d->dwActualSize = size;
    memcpy(d->lpvData, data, size < d->dwExpectedSize ? size : d->dwExpectedSize);
    d->ddRVal = DD_OK;
}

static BOOL is(const GUID *a, const GUID *b)
{
    const DWORD *x = (const DWORD *)a, *y = (const DWORD *)b;
    return x[0] == y[0] && x[1] == y[1] && x[2] == y[2] && x[3] == y[3];
}

/* DDRAW of Windows 98 takes no driver with D3DDEVCAPS_DRAWPRIMITIVES2EX that
 * lacks this, and then does without all of its DirectDraw. */
#ifndef ATIM6XP
struct _DDHAL_GETDRIVERSTATEDATA { DWORD dwFlags, dwhContext, *lpdwStates, dwLength; HRESULT ddRVal; };
#endif
static DWORD WINAPI GetDriverState(LPDDHAL_GETDRIVERSTATEDATA d)
{
    d->ddRVal = DDERR_UNSUPPORTED;
    return HANDLED;
}

DWORD WINAPI GetDriverInfo(LPDDHAL_GETDRIVERINFODATA d)
{
    d->ddRVal = DDERR_CURRENTLYNOTAVAIL;
#ifndef ATIM6XP
    if (m6->agp && is(&d->guidInfo, &GUID_MiscellaneousCallbacks)) {
        DDHAL_DDMISCELLANEOUSCALLBACKS c = { .dwSize = sizeof c, .dwFlags = 2, .UpdateNonLocalHeap = update_heap };
        answer(d, &c, sizeof c);
        return HANDLED;
    }
#endif
    if (is(&d->guidInfo, &GUID_D3DCallbacks3)) {
        D3DHAL_CALLBACKS3 c = { .dwSize = sizeof c, .dwFlags = CB3_VALIDATE | CB3_DRAWPRIMITIVES2,
                                .ValidateTextureStageState = ValidateTextureStageState, .DrawPrimitives2 = DrawPrimitives2 };
        answer(d, &c, sizeof c);
    } else if (is(&d->guidInfo, &GUID_Miscellaneous2Callbacks)) {
        DDHAL_DDMISCELLANEOUS2CALLBACKS c = { .dwSize = sizeof c, .dwFlags = MISC2_CREATESURFACEEX | MISC2_GETDRIVERSTATE | MISC2_DESTROYDDLOCAL,
                                              .CreateSurfaceEx = CreateSurfaceEx, .GetDriverState = GetDriverState, .DestroyDDLocal = DestroyDDLocal };
        answer(d, &c, sizeof c);
    } else if (is(&d->guidInfo, &GUID_D3DExtendedCaps)) {
        D3DHAL_D3DEXTENDEDCAPS c;
        memset(&c, 0, sizeof c);
        c.dwSize = sizeof c;
        c.dwMinTextureWidth = c.dwMinTextureHeight = 1;
        c.dwMaxTextureWidth = c.dwMaxTextureHeight = 2048;
        c.dwMaxAnisotropy = 16;
        /* No guard band: with one, win98rw's Direct3D also sends the triangles
         * that lie outside the viewport altogether. On the M1 that cost 12%
         * in 3DMark2000's Game 2. */
        c.dwFVFCaps = 8;
        c.dwTextureOpCaps = OPERATIONS;
        c.dwStencilCaps = 0xFF;         /* all of D3DSTENCILCAPS */
        c.wMaxTextureBlendStages = c.wMaxSimultaneousTextures = UNITS;
        answer(d, &c, sizeof c);
    } else if (is(&d->guidInfo, &GUID_DDMoreSurfaceCaps)) {
        /* DDMORESURFACECAPS: its size, dwCaps2 to dwCaps4 of the surfaces, then
         * what each heap cannot hold. Windows 98 creates no cube map without. */
        DWORD c[4 + 6 * 4] = { d->dwExpectedSize < sizeof c ? d->dwExpectedSize : sizeof c, DDSCAPS2_CUBEMAP };
        answer(d, c, c[0]);
    } else if (is(&d->guidInfo, &GUID_DDStereoMode) && d->dwExpectedSize >= sizeof(INFO2) &&
               ((const INFO2 *)d->lpvData)->dwMagic == INFO2_MAGIC) {
        const INFO2 q = *(const INFO2 *)d->lpvData;
        if (q.dwType == INFO2_CAPS8) {
            CAPS8 c;
            if (!fpu_begin())
                return HANDLED;
            caps8(&c);
            answer(d, &c, sizeof c);
            fpu_end();
        } else if (q.dwType == INFO2_FORMAT_COUNT) {
            struct { INFO2 q; DWORD n, reserved; } c = { q, NFORMATS + NDEPTHS, 0 };
            answer(d, &c, sizeof c);
        } else if (q.dwType == INFO2_FORMAT) {
            struct { INFO2 q; DWORD i; DDPIXELFORMAT f; } c;
            memcpy(&c, d->lpvData, d->dwExpectedSize < sizeof c ? d->dwExpectedSize : sizeof c);
            if (format8(c.i, &c.f))
                answer(d, &c, sizeof c);
        }
    } else if (is(&d->guidInfo, &GUID_ZPixelFormats)) {
        struct { DWORD n; DDPIXELFORMAT f[3]; } z;
        memset(&z, 0, sizeof z);
        z.n = 3;
        for (int i = 0; i < 3; i++) {
            z.f[i].dwSize = sizeof z.f[i];
            z.f[i].dwFlags = DDPF_ZBUFFER;
            z.f[i].dwZBufferBitDepth = i ? 32 : 16;
            z.f[i].dwZBitMask = i ? 0xFFFFFF : 0xFFFF;
        }
        z.f[2].dwFlags |= DDPF_STENCILBUFFER;
        z.f[2].dwStencilBitDepth = 8;
        z.f[2].dwStencilBitMask = 0xFF000000;
        answer(d, &z, sizeof z);
    } else if (is(&d->guidInfo, &GUID_D3DParseUnknownCommandCallback)) {
        parse_unknown = (PARSE_UNKNOWN)d->lpvData;
        d->ddRVal = DD_OK;
    }
    return HANDLED;
}

const D3DHAL_GLOBALDRIVERDATA *d3d_global(const D3DHAL_CALLBACKS **functions)
{
    for (DWORD i = 0; i < NOLD; i++) {
        const FORMAT *f = &texture_formats[i];
        DDSURFACEDESC *s = &formats[i];
        s->dwSize = sizeof *s;
        s->dwFlags = DDSD_CAPS | DDSD_PIXELFORMAT;
        s->ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        describe_format(&s->ddpfPixelFormat, f);
    }
    global.dwSize = sizeof global;
    global.hwCaps.dwSize = sizeof global.hwCaps;
    global.hwCaps.dwFlags = D3DDD_COLORMODEL | D3DDD_DEVCAPS | D3DDD_LINECAPS | D3DDD_TRICAPS | D3DDD_DEVICERENDERBITDEPTH |
                            D3DDD_DEVICEZBUFFERBITDEPTH;
    global.hwCaps.dcmColorModel = D3DCOLOR_RGB;
    /* DDRAW of Windows 98 SE hands these on to the program as they are */
    global.hwCaps.dtcTransformCaps.dwSize = sizeof(D3DTRANSFORMCAPS);
    global.hwCaps.dlcLightingCaps.dwSize = sizeof(D3DLIGHTINGCAPS);
    global.hwCaps.dwDevCaps = DEVICE_CAPS | (m6->agp ? 0x1000 : 0);
    prim_caps(&global.hwCaps.dpcLineCaps);
    prim_caps(&global.hwCaps.dpcTriCaps);
    global.hwCaps.dwDeviceRenderBitDepth = DDBD_16 | DDBD_32;
    global.hwCaps.dwDeviceZBufferBitDepth = DDBD_16 | DDBD_32;
    global.dwNumTextureFormats = NOLD;
    global.lpTextureFormats = formats;
    callbacks.dwSize = sizeof callbacks;
    callbacks.ContextCreate = ContextCreate;
    callbacks.ContextDestroy = ContextDestroy;
    callbacks.ContextDestroyAll = ContextDestroyAll;
    *functions = &callbacks;
    return &global;
}

#ifndef ATIM6XP
void d3d_init(M6CB32 *cb)
{
    const D3DHAL_CALLBACKS *functions;
    in_3d = 0;
    owner = NULL;
    texels_change();
    cb->GetDriverInfo = (DWORD)GetDriverInfo;
    cb->d3d_global = (DWORD)d3d_global(&functions);
    cb->d3d_callbacks = (DWORD)functions;
}
#endif

/* ------------------------------------------------------------- OpenGL */

static void WINAPI wait_for_chip(void) { engine_wait(); }

static DWORD WINAPI create_for_opengl(LPD3DHAL_CONTEXTCREATEDATA d)
{
    DWORD r = ContextCreate(d);
    if (d->ddrval == DD_OK)
        find_context(d->dwhContext)->opengl = TRUE;
    return r;
}

const M6GLHAL *WINAPI OpenGLCalls(DWORD version)
{
    static const M6GLHAL calls = { create_for_opengl, ContextDestroy, DrawPrimitives2, CreateSurfaceEx, wait_for_chip };
    return version == M6GLHAL_VERSION && m6 ? &calls : NULL;
}

#ifdef ATIM6XP
/* for xp/gl.c, which is what DXG.SYS is for Direct3D */
BOOL gl_context(DWORD id, LPDDRAWI_DIRECTDRAW_LCL dd)
{
    const CONTEXT3D *c = find_context(id);
    return c && c->dd == dd;
}
DWORD texture_row(LPDDRAWI_DDRAWSURFACE_LCL l) { return row_of(l->lpGbl->wWidth, find_format(format_of(l))); }
void gl_contexts_gone(LPDDRAWI_DIRECTDRAW_LCL dd)
{
    for (int i = 0; i < CONTEXTS; i++)
        if (contexts[i].id && contexts[i].dd == dd)
            free_context(&contexts[i]);
}
void gl_program_gone(LPDDRAWI_DIRECTDRAW_LCL dd)
{
    DD_DESTROYDDLOCALDATA d = { .pDDLcl = dd };
    gl_contexts_gone(dd);
    DestroyDDLocal(&d);
}
#endif
