/* The part of ATIM6XP.DLL that puts glyphs together (driver/xp/text.c), in a
 * program: ReactOS, which the tests run on, never calls DrvTextOut. Strings
 * of made-up glyphs are compared with a slow way to draw them.
 * SPDX-License-Identifier: MIT */
#include "../driver/xp/text.c"
#include <stdlib.h>

#define WIDE    640
#define HIGH    300

static BYTE got[HIGH][WIDE], want[HIGH][WIDE];
static PDEV pdev;
static int outside;                     /* draw_mask was asked for pixels that are not on the screen */
static GLYPHPOS *all_glyphs;
static ULONG count, given;

PDEV *screen(SURFOBJ *pso) { return &pdev; }
SURFOBJ *for_cpu(SURFOBJ *pso) { return pso; }

static void set(LONG x, LONG y, BYTE color)
{
    if (x < 0 || y < 0 || x >= WIDE || y >= HIGH)
        outside++;
    else
        got[y][x] = color;
}

BOOL fill_solid(PDEV *p, CLIPOBJ *co, const RECTL *r, DWORD color)
{
    for (LONG y = r->top; y < r->bottom; y++)
        for (LONG x = r->left; x < r->right; x++)
            set(x, y, (BYTE)color);
    return TRUE;
}

void draw_mask(PDEV *p, CLIPOBJ *co, const MASK *m, DWORD color)
{
    for (LONG y = m->at.top; y < m->at.bottom; y++)
        for (LONG x = m->at.left; x < m->at.right; x++) {
            LONG i = x - m->at.left;
            if (co && co->iDComplexity == DC_RECT && (x < co->rclBounds.left || x >= co->rclBounds.right ||
                                                      y < co->rclBounds.top || y >= co->rclBounds.bottom))
                continue;
            if (m->bits[(y - m->at.top) * m->row + i / 8] >> (7 - i % 8) & 1)
                set(x, y, (BYTE)color);
        }
}

/* what WIN32K.SYS has */
BOOL APIENTRY EngTextOut(SURFOBJ *a, STROBJ *b, FONTOBJ *c, CLIPOBJ *d, RECTL *e, RECTL *f, BRUSHOBJ *g, BRUSHOBJ *h,
                         POINTL *i, MIX j)
{
    return FALSE;
}
VOID APIENTRY STROBJ_vEnumStart(STROBJ *so) { given = 0; }
/* in pieces of 5 */
BOOL APIENTRY STROBJ_bEnum(STROBJ *so, ULONG *n, GLYPHPOS **g)
{
    *g = all_glyphs + given;
    *n = min(count - given, 5);
    given += *n;
    return given < count;
}

/* the number of strings that came out wrong */
int test_text(int (*rnd)(int), int strings)
{
    static BYTE store[32][sizeof(GLYPHBITS) + 1024];
    int bad = 0;

    pdev.mode.VisScreenWidth = WIDE;
    pdev.mode.VisScreenHeight = HIGH;
    for (int s = 0; s < strings; s++) {
        GLYPHPOS g[32] = { { 0 } };
        GLYPHDEF def[32];
        STROBJ so = { 0 };
        FONTOBJ fo = { 0 };
        CLIPOBJ co = { 0 };
        BRUSHOBJ fore = { .iSolidColor = 1 }, back = { .iSolidColor = 2 };
        int clipped = rnd(2), high = 1 + rnd(rnd(4) ? 20 : 80), wide = 1 + rnd(rnd(4) ? 14 : 80), x = rnd(WIDE + 100) - 100;
        RECTL c = { rnd(WIDE), rnd(HIGH), WIDE, HIGH };

        c.right = c.left + 1 + rnd(WIDE - c.left);
        c.bottom = c.top + 1 + rnd(HIGH - c.top);
        if (!clipped)
            c = (RECTL){ 0, 0, WIDE, HIGH };
        co.rclBounds = c;
        co.iDComplexity = clipped ? DC_RECT : DC_TRIVIAL;
        so.cGlyphs = count = 1 + (ULONG)rnd(32);
        so.ulCharInc = rnd(3) ? 0 : (ULONG)wide + 1;
        so.rclBkGround = (RECTL){ x, rnd(HIGH + 60) - 60, 0, 0 };
        so.rclBkGround.right = x + (wide + 1) * (LONG)count;
        so.rclBkGround.bottom = so.rclBkGround.top + high;
        so.pgp = rnd(2) ? g : NULL;
        all_glyphs = g;
        memset(got, 0, sizeof got);
        memset(want, 0, sizeof want);
        outside = 0;
        for (ULONG i = 0; i < count; i++) {
            GLYPHBITS *b = (GLYPHBITS *)store[i];
            int w = 1 + rnd(wide), h = 1 + rnd(high), dx = rnd(wide - w + 1), dy = rnd(high - h + 1), row = (w + 7) / 8;
            b->sizlBitmap.cx = w;
            b->sizlBitmap.cy = h;
            b->ptlOrigin.x = dx;
            b->ptlOrigin.y = dy - high;
            for (int k = 0; k < row * h; k++)
                b->aj[k] = (BYTE)(rnd(256) & (k % row == row - 1 ? 0xFF00 >> ((w + 7) % 8 + 1) : 0xFF));
            def[i].pgb = b;
            g[i].pgdf = &def[i];
            g[i].ptl.x = x + (wide + 1) * (int)i;
            g[i].ptl.y = so.rclBkGround.top + high;
            for (int v = 0; v < h; v++)
                for (int u = 0; u < w; u++) {
                    int px = g[i].ptl.x + dx + u, py = so.rclBkGround.top + dy + v;
                    if (b->aj[v * row + u / 8] >> (7 - u % 8) & 1 && px >= c.left && px < c.right && py >= c.top && py < c.bottom)
                        want[py][px] = 1;
                }
            if (so.ulCharInc && i)          /* these come without places */
                g[i].ptl.x = g[i].ptl.y = -12345;
        }
        if (!DrvTextOut(NULL, &so, &fo, &co, NULL, NULL, &fore, &back, NULL, R2_COPYPEN << 8 | R2_COPYPEN) || outside ||
            memcmp(got, want, sizeof got))
            bad++;
    }
    return bad;
}
