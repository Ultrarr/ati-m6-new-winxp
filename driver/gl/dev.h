/* ATIM6GL.DLL: what differs between the systems, behind chip.c. dev98.c calls
 * DirectDraw and ATIM6DD.DLL, devxp.c the display driver.
 * SPDX-License-Identifier: MIT */
#ifndef DEV_H
#define DEV_H
#include "gl.h"
#include <ddraw.h>
#include <ddrawi.h>
#include <d3dhal.h>
#include "../m6glhal.h"

BOOL dev_start(void);                   /* as often as one likes */
void dev_end(void);
BOOL dev_lost(void);                    /* a mode was set: the surfaces are gone */
void dev_restore(void);                 /* then, after all of them have been freed */
/* Levels, or the sides of a cube map. How many there are, 0: refused, -1: no memory. */
int dev_texture(SURF **to, int format, int w, int h, int levels, BOOL cube);
DWORD dev_handle(SURF *s);              /* what the commands call a texture: its first surface */
SURF *dev_plain(int w, int h, int zbits);       /* a target, or a depth buffer with 16 or 24 bits */
void dev_free(SURF *s);                 /* of a texture all, the first one last */
/* The chip has finished; NULL: lost. block_row: 0, or bytes of a row of blocks. */
BYTE *dev_lock(SURF *s, int *pitch, BOOL texture, DWORD block_row);
void dev_unlock(SURF *s);
DWORD dev_context(SURF *back, SURF *z); /* 0: none */
void dev_context_free(DWORD context);
/* DrawPrimitives2; DDERR_WASSTILLDRAWING: once more, DDERR_SURFACELOST */
HRESULT dev_draw(DWORD context, DWORD fvf, const BYTE *commands, DWORD bytes, const BYTE *vertices, DWORD stride);
void dev_wait(void);                    /* until the chip has finished */
void dev_vblank(void);                  /* until one begins */
HRESULT dev_show(WIN *w);               /* the back buffer to the window, as far as that is visible */
/* the format of a texture for DirectDraw */
static inline void describe_format(DDPIXELFORMAT *p, int format)
{
    static const struct { DWORD flags, bits, a, r, g, b; } f[] = {
        { 0, 0, 0, 0, 0, 0 }, { DDPF_RGB, 16, 0, 0xF800, 0x7E0, 0x1F }, { DDPF_RGB, 16, 0x8000, 0x7C00, 0x3E0, 0x1F },
        { DDPF_RGB, 16, 0xF000, 0xF00, 0xF0, 0xF }, { DDPF_RGB, 32, 0xFF000000, 0xFF0000, 0xFF00, 0xFF },
        { DDPF_RGB, 32, 0xFF000000, 0xFF0000, 0xFF00, 0xFF },   /* the chip has no palettes */
        { DDPF_LUMINANCE, 8, 0, 0xFF, 0, 0 }, { DDPF_ALPHA, 8, 0, 0, 0, 0 }, { DDPF_LUMINANCE, 16, 0xFF00, 0xFF, 0, 0 } };
    ZeroMemory(p, sizeof *p);
    p->dwSize = sizeof *p;
    if (F_BLOCKS(format)) {
        p->dwFlags = DDPF_FOURCC;
        p->dwFourCC = format == F_DXT1 ? MAKEFOURCC('D', 'X', 'T', '1') : format == F_DXT3 ? MAKEFOURCC('D', 'X', 'T', '3') : MAKEFOURCC('D', 'X', 'T', '5');
        return;
    }
    p->dwFlags = f[format].flags | (f[format].a ? DDPF_ALPHAPIXELS : 0);
    p->dwRGBBitCount = f[format].bits;  /* DDPF_ALPHA has its depth in the same place */
    p->dwRBitMask = f[format].r;
    p->dwGBitMask = f[format].g;
    p->dwBBitMask = f[format].b;
    p->dwRGBAlphaBitMask = f[format].a;
}
#endif
