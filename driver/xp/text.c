/* ATIM6XP.DLL, text: the CPU only puts the glyphs of a string together, one
 * bit for each pixel, and the engine draws them. GDI draws smoothed glyphs.
 * SPDX-License-Identifier: MIT */
#include "xpdrv.h"

#define BYTES   8000                    /* fits in one packet of draw.c */

static BYTE strip[BYTES];               /* GDI calls DrvTextOut under one lock */
static RECTL area;                      /* what strip covers */
static LONG row;                        /* its bytes, whole dwords */

/* the glyph into the strip; its left upper pixel is at x,y */
static void add_glyph(const GLYPHBITS *g, LONG x, LONG y)
{
    LONG from = max(y, area.top), to = min(y + g->sizlBitmap.cy, area.bottom), bytes = (g->sizlBitmap.cx + 7) >> 3;
    const BYTE *s = g->aj + (from - y) * bytes;
    LONG at = x - area.left, first = at >> 3;       /* it may begin before the strip */
    int shift = at & 7;
    BYTE *t = strip + (from - area.top) * row + first;

    for (; from < to; from++, s += bytes, t += row)
        for (LONG i = 0; i < bytes; i++) {
            LONG k = first + i;
            if (k >= 0 && k < row)
                t[i] |= s[i] >> shift;
            if (shift && k + 1 >= 0 && k + 1 < row)
                t[i + 1] |= (BYTE)(s[i] << (8 - shift));
        }
}

/* All glyphs that touch the strip. Those of a font with one width come
 * without places. */
static void add_glyphs(STROBJ *so)
{
    GLYPHPOS *g;
    ULONG n, done = 0;
    BOOL more = FALSE;
    POINTL at = { 0, 0 };

    if (!so->pgp)
        STROBJ_vEnumStart(so);
    do {
        if (so->pgp) {
            g = so->pgp;
            n = so->cGlyphs;
        } else {
            more = STROBJ_bEnum(so, &n, &g);
            if (more == (BOOL)DDI_ERROR)
                return;
        }
        for (; n; n--, g++, done++) {
            const GLYPHBITS *b = g->pgdf ? g->pgdf->pgb : NULL;
            if (so->ulCharInc) {
                if (!done)
                    at = g->ptl;
                else
                    at.x += (LONG)so->ulCharInc;
            } else
                at = g->ptl;
            if (b)
                add_glyph(b, at.x + b->ptlOrigin.x, at.y + b->ptlOrigin.y);
        }
    } while (!so->pgp && more);
}

BOOL APIENTRY DrvTextOut(SURFOBJ *pso, STROBJ *so, FONTOBJ *fo, CLIPOBJ *co, RECTL *extra, RECTL *opaque,
                         BRUSHOBJ *fore, BRUSHOBJ *back, POINTL *origin, MIX mix)
{
    PDEV *p = screen(pso);
    RECTL all;
    LONG lines;

    if (!p || (mix & 0xFF) != R2_COPYPEN || fore->iSolidColor == 0xFFFFFFFF ||
        fo->flFontType & (FO_GRAY16 | FO_CLEARTYPE_X | FO_CLEARTYPE_Y) || (opaque && back->iSolidColor == 0xFFFFFFFF))
        return EngTextOut(for_cpu(pso), so, fo, co, extra, opaque, fore, back, origin, mix);

    if (opaque)
        fill_solid(p, co, opaque, back->iSolidColor);

    all = so->rclBkGround;
    if (co && co->iDComplexity != DC_TRIVIAL) {
        all.left = max(all.left, co->rclBounds.left);
        all.top = max(all.top, co->rclBounds.top);
        all.right = min(all.right, co->rclBounds.right);
        all.bottom = min(all.bottom, co->rclBounds.bottom);
    }
    all.left = max(all.left, 0) & ~7;
    all.top = max(all.top, 0);
    all.right = min(all.right, (LONG)p->mode.VisScreenWidth);
    all.bottom = min(all.bottom, (LONG)p->mode.VisScreenHeight);
    if (all.left < all.right && all.top < all.bottom) {
        /* as many strips one below the other as the text is high */
        row = (all.right - all.left + 31) / 32 * 4;
        lines = BYTES / row;
        for (; all.top < all.bottom; all.top += lines) {
            MASK m = { strip, row, all };
            m.at.bottom = min(all.top + lines, all.bottom);
            area = m.at;
            memset(strip, 0, (size_t)(row * (area.bottom - area.top)));
            add_glyphs(so);
            draw_mask(p, co, &m, fore->iSolidColor);
        }
    }

    /* underlines and the like */
    if (extra)
        for (; extra->left < extra->right; extra++)
            fill_solid(p, co, extra, fore->iSolidColor);
    return TRUE;
}
