/* ATIM6XP.DLL, the pointer: the chip shows it over the picture. Black and
 * white ones as on Windows 98 (drv/pointer.c); coloured ones, with alpha or
 * without it, as pixels of four bytes, as the drivers of X.org and Linux do.
 * GDI draws those that are larger than 64 x 64 or invert the screen in only
 * some of their pixels.
 *
 * Registers from the headers of the MIT-licensed DRM and X.org drivers.
 * SPDX-License-Identifier: MIT */
#include "xpdrv.h"
#include "atim6xp.h"

#define SIZE    64

static BOOL shown, argb;
static LONG hotX, hotY;
static union { BYTE mono[SIZE][16]; DWORD argb[SIZE][SIZE]; } image;

static void set_enabled(BOOL on)
{
    DWORD v = rd(R_CRTC_GEN_CNTL) & ~(CRTC_CUR_EN | CRTC_CUR_MODE);
    wr(R_CRTC_GEN_CNTL, on ? v | CRTC_CUR_EN | (argb ? CUR_ARGB : 0) : v);
    shown = on;
}

/* Beyond the left or upper edge the image starts further inside. */
static void move(LONG x, LONG y)
{
    LONG cutX = 0, cutY = 0;

    x -= hotX;
    y -= hotY;
    if (x < 0) {
        cutX = min(-x, SIZE - 1);
        x = 0;
    }
    if (y < 0) {
        cutY = min(-y, SIZE - 1);
        y = 0;
    }
    wr(R_CUR_HORZ_VERT_OFF, CUR_LOCK | (DWORD)cutX << 16 | (DWORD)cutY);
    wr(R_CUR_HORZ_VERT_POSN, CUR_LOCK | (DWORD)x << 16 | (DWORD)y);
    wr(R_CUR_OFFSET, m6->vram + (DWORD)cutY * (argb ? SIZE * 4 : 16));
}

static void load(PDEV *p)
{
    memcpy(p->fb + m6->vram, &image, argb ? sizeof image.argb : sizeof image.mono);
    wr(R_CUR_CLR0, 0);
    wr(R_CUR_CLR1, 0xFFFFFF);
}

void pointer_hide(void)
{
    if (m6)
        set_enabled(FALSE);
}

/* GDI moves it to its place again */
void pointer_restore(PDEV *p)
{
    load(p);
    set_enabled(FALSE);
}

static BYTE bits_of(const SURFOBJ *m, LONG y, LONG k)
{
    return ((const BYTE *)m->pvScan0)[y * m->lDelta + k];
}

/* the AND mask above the XOR mask */
static void take_mono(const SURFOBJ *m, LONG w, LONG h)
{
    for (LONG y = 0; y < SIZE; y++)
        for (LONG k = 0; k < SIZE / 8; k++) {
            BYTE a = 0xFF, x = 0;       /* outside: the screen */
            if (y < h && k * 8 < w) {
                a = bits_of(m, y, k);
                x = bits_of(m, y + h, k);
                if (w - k * 8 < 8) {
                    a |= (BYTE)(0xFF >> (w - k * 8));
                    x &= (BYTE)~(0xFF >> (w - k * 8));
                }
            }
            image.mono[y][k] = a;
            image.mono[y][k + SIZE / 8] = x;
        }
}

static DWORD wide(const PDEV *p, const BYTE *line, LONG x)
{
    DWORD v;
    if (p->format == BMF_32BPP)
        return ((const DWORD *)line)[x] & 0xFFFFFF;
    if (p->format == BMF_8BPP)
        return p->colors[line[x]];
    v = ((const WORD *)line)[x];
    return (v >> 11 << 3 | v >> 13) << 16 | ((v >> 5 & 63) << 2 | (v >> 9 & 3)) << 8 | ((v & 31) << 3 | (v >> 2 & 7));
}

/* FALSE: not one for the chip */
static BOOL take_color(PDEV *p, const SURFOBJ *m, SURFOBJ *c, XLATEOBJ *xlo, LONG w, LONG h, BOOL alpha)
{
    HSURF temp;
    SURFOBJ *pso;
    SIZEL size = { w, h };
    RECTL r = { 0, 0, w, h };
    POINTL at = { 0, 0 };
    BOOL ok = TRUE;

    memset(&image, 0, sizeof image);
    if (alpha) {
        if (c->iType != STYPE_BITMAP || c->iBitmapFormat != BMF_32BPP)
            return FALSE;
        /* GDI has multiplied the colours by the alpha, as the chip wants them */
        for (LONG y = 0; y < h; y++)
            memcpy(image.argb[y], (const BYTE *)c->pvScan0 + y * c->lDelta, (size_t)w * 4);
        return TRUE;
    }
    if (!m)
        return FALSE;
    temp = (HSURF)EngCreateBitmap(size, 0, p->format, BMF_TOPDOWN, NULL);
    if (!temp)
        return FALSE;
    pso = EngLockSurface(temp);
    ok = pso && EngCopyBits(pso, for_cpu(c), NULL, xlo, &r, &at);
    for (LONG y = 0; ok && y < h; y++)
        for (LONG x = 0; x < w; x++) {
            DWORD v = wide(p, (const BYTE *)pso->pvScan0 + y * pso->lDelta, x);
            if (!(bits_of(m, y, x >> 3) >> (7 - (x & 7)) & 1))
                image.argb[y][x] = 0xFF000000 | v;
            else if (v) {               /* inverts */
                ok = FALSE;
                break;
            }
        }
    if (pso)
        EngUnlockSurface(pso);
    EngDeleteSurface(temp);
    return ok;
}

ULONG APIENTRY DrvSetPointerShape(SURFOBJ *pso, SURFOBJ *mask, SURFOBJ *color, XLATEOBJ *xlo, LONG hot_x, LONG hot_y,
                                  LONG x, LONG y, RECTL *area, FLONG fl)
{
    PDEV *p = screen(pso);
    LONG w, h;

    if (!p)
        return SPS_ERROR;
    set_enabled(FALSE);
    if (!mask && !color)
        return SPS_ACCEPT_NOEXCLUDE;
    w = color ? color->sizlBitmap.cx : mask->sizlBitmap.cx;
    h = color ? color->sizlBitmap.cy : mask->sizlBitmap.cy / 2;
    if (!(fl & SPS_CHANGE) || w > SIZE || h > SIZE || rd(R_CRTC_GEN_CNTL) & CRTC_DBL_SCAN)
        return SPS_DECLINE;
    if (color && !take_color(p, mask, color, xlo, w, h, (fl & SPS_ALPHA) != 0))
        return SPS_DECLINE;
    if (!color)
        take_mono(mask, w, h);
    argb = color != NULL;
    hotX = hot_x;
    hotY = hot_y;
    load(p);
    if (x != -1) {
        move(x, y);
        set_enabled(TRUE);
    }
    return SPS_ACCEPT_NOEXCLUDE;
}

/* x is -1: away with it */
VOID APIENTRY DrvMovePointer(SURFOBJ *pso, LONG x, LONG y, RECTL *area)
{
    if (x == -1) {
        if (shown)
            set_enabled(FALSE);
        return;
    }
    move(x, y);
    if (!shown)
        set_enabled(TRUE);
}
