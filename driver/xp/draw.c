/* ATIM6XP.DLL, drawing by the engine: fills and two-coloured brushes, copies
 * inside the video memory, pixels from the PC's memory, in the screen's
 * format or with one bit each, all with any raster operation; lines one
 * pixel wide. Everything else GDI draws with the CPU, once the engine is
 * done.
 *
 * What drv/accel.c is on Windows 98. The engine gets its work through
 * hal/atim6cp.c. Registers from the MIT-licensed DRM and X.org drivers.
 * SPDX-License-Identifier: MIT */
#include "xpdrv.h"

/* A brush, and how it looks at the pixel 0,0 */
typedef struct {
    DWORD kind;                         /* for DP_GUI_MASTER_CNTL */
    DWORD fg, bg, bits[2];              /* fg where a bit is set; bit 0 is on the left */
} PAINT;
/* what DrvRealizeBrush leaves */
typedef struct { DWORD fg, bg; BYTE bits[8]; } REALIZED;

/* ------------------------------------------- the registers of the engine */

static BOOL known;                      /* now holds what is in them */
static struct { DWORD to, from, cntl, fg, bg, bits[2], way; } now;

void gdi_registers_lost(void) { known = FALSE; }

#define DOWN_RIGHT  3                   /* DP_CNTL */

static void take(void)
{
    take_engine();
    if (in_3d)
        leave_3d();
    if (known)
        return;
    known = TRUE;
    memset(&now, 0, sizeof now);        /* no possible pitch and no possible DP_GUI_MASTER_CNTL */
    now.way = DOWN_RIGHT;
    need(6);
    put(R_BRUSH_Y_X, 0);
    put(R_DP_CNTL, DOWN_RIGHT);
    put(R_DP_BRUSH_FRGD_CLR, 0);
    put(R_DP_BRUSH_BKGD_CLR, 0);
    put(R_BRUSH_DATA0, 0);
    put(R_BRUSH_DATA0 + 4, 0);
}

static void change(DWORD *old, DWORD reg, DWORD v)
{
    if (*old != v)
        put(reg, *old = v);
}

/* DST_PITCH_OFFSET of the screen */
static DWORD place_of(const PDEV *p) { return (p->mode.ScreenStride / M6_PITCH) << 22 | card >> 10; }

static DWORD cntl_of(const PDEV *p, BYTE rop, const PAINT *b, DWORD source)
{
    return GMC_PITCH_OFFSETS | GMC_CLR_CMP_DIS | GMC_WR_MSK_DIS | source | (b ? b->kind : GMC_BRUSH_NONE) |
           (DWORD)rop << 16 | (p->format == BMF_8BPP ? 2 << 8 : p->format == BMF_16BPP ? 4 << 8 : 6 << 8);
}

static void set_paint(const PAINT *b)
{
    if (!b)
        return;
    change(&now.fg, R_DP_BRUSH_FRGD_CLR, b->fg);
    if (b->kind == GMC_BRUSH_SOLID)
        return;
    change(&now.bg, R_DP_BRUSH_BKGD_CLR, b->bg);
    change(&now.bits[0], R_BRUSH_DATA0, b->bits[0]);
    change(&now.bits[1], R_BRUSH_DATA0 + 4, b->bits[1]);
}

/* The next rectangles are with these; 20 dwords at most. */
static void prepare(const PDEV *p, DWORD cntl, const PAINT *b, DWORD way)
{
    need(10);
    change(&now.to, R_DST_PITCH_OFFSET, place_of(p));
    change(&now.cntl, R_DP_GUI_MASTER_CNTL, cntl);
    change(&now.way, R_DP_CNTL, way);
    set_paint(b);
}

static void box(LONG x, LONG y, LONG w, LONG h)
{
    room_for(3);
    out[0] = PACKET0(R_DST_Y_X, 2);
    out[1] = (DWORD)y << 16 | (DWORD)x;
    out[2] = (DWORD)h << 16 | (DWORD)w;
    out += 3;
}

/* ------------------------------------------------------------ surfaces */

PDEV *screen(SURFOBJ *pso)
{
    PDEV *p = pso ? (PDEV *)pso->dhpdev : NULL;
    return p && p->surface && pso->hsurf == p->surface && p->fb ? p : NULL;
}

SURFOBJ *for_cpu(SURFOBJ *pso)
{
    PDEV *p = screen(pso);
    if (!p)
        return pso;
    engine_wait();
    return p->pso_plain;
}

VOID APIENTRY DrvSynchronize(DHPDEV dhpdev, RECTL *r)
{
    if (m6)
        engine_wait();
}

/* ------------------------------------------------------------- clipping */

/* The rectangles of a clip region inside another one */
typedef struct {
    CLIPOBJ *co;                        /* NULL: there is only one */
    RECTL in;
    struct { ULONG c; RECTL r[20]; } some;
    ULONG i;
    BOOL more;
} PARTS;

static void parts_begin(PARTS *q, const PDEV *p, CLIPOBJ *co, const RECTL *r, ULONG order)
{
    q->in.left = max(r->left, 0);
    q->in.top = max(r->top, 0);
    q->in.right = min(r->right, (LONG)p->mode.VisScreenWidth);
    q->in.bottom = min(r->bottom, (LONG)p->mode.VisScreenHeight);
    q->co = NULL;
    q->i = 0;
    q->some.c = 1;
    q->more = FALSE;
    if (co && co->iDComplexity == DC_COMPLEX) {
        q->co = co;
        q->some.c = 0;
        q->more = TRUE;
        CLIPOBJ_cEnumStart(co, FALSE, CT_RECTANGLES, order, 0);
    } else
        q->some.r[0] = co && co->iDComplexity == DC_RECT ? co->rclBounds : q->in;
}

static BOOL parts_next(PARTS *q, RECTL *r)
{
    for (;;) {
        while (q->i < q->some.c) {
            const RECTL *s = &q->some.r[q->i++];
            r->left = max(s->left, q->in.left);
            r->top = max(s->top, q->in.top);
            r->right = min(s->right, q->in.right);
            r->bottom = min(s->bottom, q->in.bottom);
            if (r->left < r->right && r->top < r->bottom)
                return TRUE;
        }
        if (!q->more)
            return FALSE;
        q->i = 0;
        q->more = CLIPOBJ_bEnum(q->co, sizeof q->some, (ULONG *)&q->some);
    }
}

/* -------------------------------------------------------------- brushes */

static DWORD pixel(const BYTE *line, ULONG format, int x)
{
    switch (format) {
    case BMF_1BPP:  return line[x >> 3] >> (7 - (x & 7)) & 1;
    case BMF_4BPP:  return line[x >> 1] >> (x & 1 ? 0 : 4) & 15;
    case BMF_8BPP:  return line[x];
    case BMF_16BPP: return ((const WORD *)line)[x];
    case BMF_24BPP: return line[x * 3] | line[x * 3 + 1] << 8 | (DWORD)line[x * 3 + 2] << 16;
    default:        return ((const DWORD *)line)[x];
    }
}

/* 8 x 8 pixels of at most two colours; the CPU draws with the others */
BOOL APIENTRY DrvRealizeBrush(BRUSHOBJ *bo, SURFOBJ *target, SURFOBJ *pattern, SURFOBJ *mask, XLATEOBJ *xlo, ULONG hatch)
{
    REALIZED b = { 0 }, *to;
    DWORD first = 0, second = 0, v;
    BOOL two = FALSE;

    if (!screen(target) || !pattern || pattern->iType != STYPE_BITMAP || pattern->sizlBitmap.cx != 8 ||
        pattern->sizlBitmap.cy != 8 || pattern->iBitmapFormat < BMF_1BPP || pattern->iBitmapFormat > BMF_32BPP)
        return FALSE;
    for (int y = 0; y < 8; y++) {
        const BYTE *line = (const BYTE *)pattern->pvScan0 + y * pattern->lDelta;
        for (int x = 0; x < 8; x++) {
            v = pixel(line, pattern->iBitmapFormat, x);
            if (!(x | y))
                first = v;
            else if (v != first) {
                if (!two) {
                    second = v;
                    two = TRUE;
                } else if (v != second)
                    return FALSE;
                b.bits[y] |= (BYTE)(1 << x);
            }
        }
    }
    b.bg = xlo ? XLATEOBJ_iXlate(xlo, first) : first;
    b.fg = two ? xlo ? XLATEOBJ_iXlate(xlo, second) : second : b.bg;
    to = BRUSHOBJ_pvAllocRbrush(bo, sizeof b);
    if (!to)
        return FALSE;
    *to = b;
    return TRUE;
}

/* FALSE: not a brush for the engine */
static BOOL paint_of(BRUSHOBJ *bo, const POINTL *origin, PAINT *b)
{
    const REALIZED *r;
    LONG dx, dy;

    if (!bo)
        return FALSE;
    if (bo->iSolidColor != 0xFFFFFFFF) {
        b->kind = GMC_BRUSH_SOLID;
        b->fg = bo->iSolidColor;
        return TRUE;
    }
    r = bo->pvRbrush ? bo->pvRbrush : BRUSHOBJ_pvGetRbrush(bo);
    if (!r)
        return FALSE;
    b->kind = GMC_BRUSH_8X8_MONO | GMC_LEFT_IS_BIT0;
    b->fg = r->fg;
    b->bg = r->bg;
    dx = origin ? origin->x & 7 : 0;
    dy = origin ? origin->y & 7 : 0;
    for (int y = 0; y < 8; y++) {
        BYTE v = r->bits[(y - dy) & 7];
        ((BYTE *)b->bits)[y] = (BYTE)(v << dx | v >> (8 - dx));
    }
    return TRUE;
}

/* ------------------------------------------------- pixels from the CPU */

#define HEADER      10                  /* dwords of HOSTDATA_BLT before the pixels */
#define MOST        2000                /* dwords of pixels in one packet */

/* n bytes and zeros up to a whole dword; never reads behind the bytes */
static void put_row(const BYTE *s, DWORD n)
{
    DWORD *t = out;
    for (; n >= 4; n -= 4, s += 4)
        *t++ = *(const DWORD *)s;
    if (n) {
        DWORD v = s[0];
        if (n > 1)
            v |= (DWORD)s[1] << 8;
        if (n > 2)
            v |= (DWORD)s[2] << 16;
        *t++ = v;
    }
    out = t;
}

/* the same for bits that begin inside a byte, the high one first */
static void put_shifted_row(const BYTE *s, int shift, DWORD bits)
{
    DWORD n = (bits + 7) / 8, have = (bits + (DWORD)shift + 7) / 8;
    BYTE *t = (BYTE *)out;
    out += (n + 3) / 4;
    out[-1] = 0;
    for (DWORD i = 0; i < n; i++)
        t[i] = (BYTE)(s[i] << shift | (i + 1 < have ? s[i + 1] >> (8 - shift) : 0));
}

/* the same blit by the registers, n rows of dwords each */
static void host_by_registers(const RECTL *clip, LONG x, LONG y, LONG wide, LONG n, DWORD dwords, DWORD cntl, DWORD one,
                              DWORD zero, const DWORD *v)
{
    DWORD left = (DWORD)n * dwords;

    room_for(14 + (LONG)(left + left / 8 + 2));
    put(R_DP_GUI_MASTER_CNTL, cntl | GMC_DST_CLIPPING);
    put(R_SC_TOP_LEFT, (DWORD)y << 16 | (DWORD)clip->left);
    put(R_SC_BOTTOM_RIGHT, (DWORD)(y + n) << 16 | (DWORD)clip->right);
    put(R_DP_SRC_FRGD_CLR, one);
    put(R_DP_SRC_BKGD_CLR, zero);
    box(x, y, wide, n);
    while (left > 1) {
        const DWORD now = left - 1 < 8 ? left - 1 : 8;
        *out++ = PACKET0(R_HOST_DATA0, now);
        for (DWORD i = 0; i < now; i++)
            *out++ = *v++;
        left -= now;
    }
    put(R_HOST_DATA_LAST, *v);
}

/* Fills r with the pixels from sx,sy on. cntl has the kind of source, for
 * one with a bit for each pixel these are the colours of 1 and 0. The rows
 * are whole dwords, the clip cuts off what is too much. */
static void host_blt(const PDEV *p, const RECTL *r, const BYTE *bits, LONG row, LONG sx, LONG sy, DWORD cntl,
                     DWORD one, DWORD zero)
{
    static DWORD rows[MOST];
    /* in the packet a brush would have to follow the clip */
    const BOOL packet = (cntl & GMC_BRUSH_NONE) == GMC_BRUSH_NONE;
    BOOL mono = (cntl & GMC_SRC_COLOR) != GMC_SRC_COLOR;
    LONG size = p->format == BMF_8BPP ? 1 : p->format == BMF_16BPP ? 2 : 4;
    LONG w = r->right - r->left, h = r->bottom - r->top, x = r->left, y = r->top, at_once, wide;
    DWORD bytes, dwords;
    int shift = 0;

    bits += sy * row + (mono ? sx >> 3 : sx * size);
    if (mono) {
        /* from the byte's first bit on, unless that is left of the screen */
        if (x >= (sx & 7)) {
            x -= sx & 7;
            w += sx & 7;
        } else
            shift = sx & 7;
        bytes = (DWORD)(w + 7) / 8;
        dwords = (bytes + 3) / 4;
        wide = (LONG)dwords * 32;
    } else {
        bytes = (DWORD)(w * size);
        dwords = (bytes + 3) / 4;
        wide = (LONG)dwords * 4 / size;
    }
    at_once = MOST / (LONG)dwords;
    for (; h > 0; h -= at_once) {
        LONG n = min(h, at_once);
        DWORD *o = NULL;
        room_for(HEADER + n * (LONG)dwords);
        if (!packet) {
            o = out;
            out = rows;
        } else {
            out[0] = PACKET3(HOSTDATA_BLT, HEADER - 1 + n * (LONG)dwords);
            out[1] = (cntl & ~GMC_SRC_PITCH_OFFSET) | GMC_DST_CLIPPING;
            out[2] = place_of(p);
            out[3] = (DWORD)y << 16 | (DWORD)r->left;
            out[4] = (DWORD)(y + n) << 16 | (DWORD)r->right;
            out[5] = one;
            out[6] = zero;
            out[7] = (DWORD)y << 16 | (DWORD)x;
            out[8] = (DWORD)n << 16 | (DWORD)wide;
            out[9] = (DWORD)n * dwords;
            out += HEADER;
        }
        for (LONG i = 0; i < n; i++, bits += row)
            if (shift)
                put_shifted_row(bits, shift, (DWORD)w);
            else
                put_row(bits, bytes);
        if (!packet) {
            out = o;
            host_by_registers(r, x, y, wide, n, dwords, cntl, one, zero, rows);
        }
        y += n;
    }
    now.cntl = 0;
    now.to = place_of(p);
    now.from = 0;                       /* the packet has set it to the default */
}

void draw_mask(PDEV *p, CLIPOBJ *co, const MASK *m, DWORD color)
{
    PARTS q;
    RECTL r;

    take();
    prepare(p, now.cntl, NULL, DOWN_RIGHT);
    parts_begin(&q, p, co, &m->at, CD_ANY);
    while (parts_next(&q, &r))
        host_blt(p, &r, m->bits, m->row, r.left - m->at.left, r.top - m->at.top,
                 cntl_of(p, 0xCC, NULL, GMC_SRC_MONO_CLEAR | GMC_SRC_HOST), color, 0);
    submit();
}

/* ---------------------------------------------------------------- blits */

BOOL fill_solid(PDEV *p, CLIPOBJ *co, const RECTL *to, DWORD color)
{
    PAINT b = { .kind = GMC_BRUSH_SOLID, .fg = color };
    PARTS q;
    RECTL r;

    take();
    prepare(p, cntl_of(p, 0xF0, &b, GMC_SRC_COLOR), &b, DOWN_RIGHT);
    parts_begin(&q, p, co, to, CD_ANY);
    while (parts_next(&q, &r))
        box(r.left, r.top, r.right - r.left, r.bottom - r.top);
    submit();
    return TRUE;
}

/* TRUE: drawn */
static BOOL blt(PDEV *p, SURFOBJ *from, CLIPOBJ *co, XLATEOBJ *xlo, const RECTL *to, const POINTL *at, BRUSHOBJ *bo,
                const POINTL *origin, BYTE rop)
{
    BOOL reads = (rop >> 2 ^ rop) & 0x33, paints = (rop >> 4 ^ rop) & 0x0F, same = !xlo || xlo->flXlate & XO_TRIVIAL;
    PAINT b, *paint = NULL;
    DWORD way = DOWN_RIGHT, order = CD_ANY, cntl;
    LONG dx, dy;
    PARTS q;
    RECTL r;

    if (paints) {
        if (!paint_of(bo, origin, &b))
            return FALSE;
        paint = &b;
    }
    if (!reads) {
        take();
        prepare(p, cntl_of(p, rop, paint, GMC_SRC_COLOR), paint, way);
        parts_begin(&q, p, co, to, CD_ANY);
        while (parts_next(&q, &r))
            box(r.left, r.top, r.right - r.left, r.bottom - r.top);
        submit();
        return TRUE;
    }
    if (!from || !at)
        return FALSE;
    dx = at->x - to->left;
    dy = at->y - to->top;

    if (screen(from) == p) {
        if (!same)
            return FALSE;
        /* overlapping: from the end that is not overwritten first */
        if (dy < 0)
            way &= ~2ul;
        if (dx < 0)
            way &= ~1ul;
        order = (dy < 0 ? CD_UPWARDS : 0) | (dx < 0 ? CD_LEFTWARDS : 0);
        take();
        prepare(p, cntl_of(p, rop, paint, GMC_SRC_COLOR | GMC_SRC_MEMORY), paint, way);
        need(3);
        /* the source may be what the engine has just drawn */
        put(R_DSTCACHE_CTLSTAT, DC_FLUSH_ALL);
        put(R_WAIT_UNTIL, WAIT_2D_IDLECLEAN);
        change(&now.from, R_SRC_PITCH_OFFSET, place_of(p));
        parts_begin(&q, p, co, to, order);
        while (parts_next(&q, &r)) {
            LONG w = r.right - r.left, h = r.bottom - r.top;
            LONG x = way & 1 ? r.left : r.right - 1, y = way & 2 ? r.top : r.bottom - 1;
            need(1);
            put(R_SRC_Y_X, (DWORD)(y + dy) << 16 | (DWORD)(x + dx));
            box(x, y, w, h);
        }
        submit();
        return TRUE;
    }

    if (from->iType != STYPE_BITMAP || !from->pvScan0)
        return FALSE;
    if (from->iBitmapFormat == BMF_1BPP)
        cntl = GMC_SRC_MONO;
    else if (from->iBitmapFormat == p->format && same)
        cntl = GMC_SRC_COLOR;
    else
        return FALSE;
    take();
    prepare(p, now.cntl, paint, way);
    parts_begin(&q, p, co, to, CD_ANY);
    while (parts_next(&q, &r)) {
        DWORD one = 1, zero = 0;
        if (cntl == GMC_SRC_MONO && xlo) {
            one = XLATEOBJ_iXlate(xlo, 1);
            zero = XLATEOBJ_iXlate(xlo, 0);
        }
        host_blt(p, &r, from->pvScan0, from->lDelta, r.left + dx, r.top + dy, cntl_of(p, rop, paint, cntl | GMC_SRC_HOST),
                 one, zero);
        submit();
    }
    return TRUE;
}

BOOL APIENTRY DrvBitBlt(SURFOBJ *to, SURFOBJ *from, SURFOBJ *mask, CLIPOBJ *co, XLATEOBJ *xlo, RECTL *r, POINTL *at,
                        POINTL *mask_at, BRUSHOBJ *bo, POINTL *origin, ROP4 rop4)
{
    PDEV *p = screen(to);

    if (p && (rop4 >> 8 & 0xFF) == (rop4 & 0xFF) && blt(p, from, co, xlo, r, at, bo, origin, (BYTE)rop4))
        return TRUE;
    return EngBitBlt(for_cpu(to), for_cpu(from), mask, co, xlo, r, at, mask_at, bo, origin, rop4);
}

BOOL APIENTRY DrvCopyBits(SURFOBJ *to, SURFOBJ *from, CLIPOBJ *co, XLATEOBJ *xlo, RECTL *r, POINTL *at)
{
    PDEV *p = screen(to);

    if (p && blt(p, from, co, xlo, r, at, NULL, NULL, 0xCC))
        return TRUE;
    return EngCopyBits(for_cpu(to), for_cpu(from), co, xlo, r, at);
}

/* ---------------------------------------------------------------- lines */

static RECTL clip;
static void Box(int l, int t, int r, int b)
{
    l = max(l, clip.left);
    t = max(t, clip.top);
    r = min(r, clip.right);
    b = min(b, clip.bottom);
    if (l < r && t < b)
        box(l, t, r - l, b - t);
}
#define TIES_LEFT
#include "line.h"

#define FAR_OFF     0x100000            /* no overflow in Line */
static BOOL near_enough(LONG a, LONG b, LONG c, LONG d)
{
    return a > -FAR_OFF && a < FAR_OFF && b > -FAR_OFF && b < FAR_OFF &&
           c > -FAR_OFF && c < FAR_OFF && d > -FAR_OFF && d < FAR_OFF;
}

/* the raster operation of a pen, R2_BLACK and on, in the form of BitBlt's */
static BYTE rop_of(MIX mix)
{
    BYTE v = (BYTE)((mix - 1) & 15);
    return (BYTE)((v & 3) * 5 | (v >> 2) * 0x50);
}

static void line(PDEV *p, CLIPOBJ *co, LONG x1, LONG y1, LONG x2, LONG y2)
{
    RECTL r = { min(x1, x2), min(y1, y2), max(x1, x2) + 1, max(y1, y2) + 1 };
    PARTS q;

    parts_begin(&q, p, co, &r, CD_ANY);
    while (parts_next(&q, &clip))
        Line(x1, y1, x2, y2);
}

BOOL APIENTRY DrvLineTo(SURFOBJ *pso, CLIPOBJ *co, BRUSHOBJ *bo, LONG x1, LONG y1, LONG x2, LONG y2, RECTL *bounds, MIX mix)
{
    PDEV *p = screen(pso);
    PAINT b;

    if (p && bo && bo->iSolidColor != 0xFFFFFFFF && near_enough(x1, y1, x2, y2)) {
        paint_of(bo, NULL, &b);
        take();
        prepare(p, cntl_of(p, rop_of(mix), &b, GMC_SRC_COLOR), &b, DOWN_RIGHT);
        line(p, co, x1, y1, x2, y2);
        submit();
        return TRUE;
    }
    return EngLineTo(for_cpu(pso), co, bo, x1, y1, x2, y2, bounds, mix);
}

/* All points at whole pixels? If draw is set, also the lines between them. */
static BOOL walk(PDEV *p, PATHOBJ *po, CLIPOBJ *co, BOOL draw)
{
    PATHDATA d;
    POINTFIX start = { 0, 0 }, last = { 0, 0 };
    BOOL more;

    PATHOBJ_vEnumStart(po);
    do {
        ULONG i = 0;
        more = PATHOBJ_bEnum(po, &d);
        if (!d.count)
            continue;
        if (d.flags & PD_BEGINSUBPATH) {
            start = last = d.pptfx[0];
            if ((start.x | start.y) & 15)
                return FALSE;
            i = 1;
        }
        for (; i < d.count; last = d.pptfx[i++]) {
            POINTFIX to = d.pptfx[i];
            if ((to.x | to.y) & 15 || !near_enough(to.x >> 4, to.y >> 4, last.x >> 4, last.y >> 4))
                return FALSE;
            if (draw)
                line(p, co, last.x >> 4, last.y >> 4, to.x >> 4, to.y >> 4);
        }
        if (d.flags & PD_CLOSEFIGURE && draw)
            line(p, co, last.x >> 4, last.y >> 4, start.x >> 4, start.y >> 4);
    } while (more);
    return TRUE;
}

BOOL APIENTRY DrvStrokePath(SURFOBJ *pso, PATHOBJ *po, CLIPOBJ *co, XFORMOBJ *xo, BRUSHOBJ *bo, POINTL *origin,
                            LINEATTRS *la, MIX mix)
{
    PDEV *p = screen(pso);
    PAINT b;

    if (p && bo && bo->iSolidColor != 0xFFFFFFFF && !(la->fl & (LA_GEOMETRIC | LA_ALTERNATE | LA_STYLED)) &&
        !la->pstyle && !(po->fl & PO_BEZIERS) && walk(p, po, co, FALSE)) {
        paint_of(bo, NULL, &b);
        take();
        prepare(p, cntl_of(p, rop_of(mix), &b, GMC_SRC_COLOR), &b, DOWN_RIGHT);
        walk(p, po, co, TRUE);
        submit();
        return TRUE;
    }
    return EngStrokePath(for_cpu(pso), po, co, xo, bo, origin, la, mix);
}
