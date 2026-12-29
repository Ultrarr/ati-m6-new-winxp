/* What the parts of ATIM6XP.DLL share.
 * SPDX-License-Identifier: MIT */
#ifndef XPDRV_H
#define XPDRV_H

#include <stdarg.h>
#include <windef.h>
#include <wingdi.h>
#include <winddi.h>
#include <devioctl.h>
#include <ntddvdeo.h>
#include "m6eng.h"

#define TAG     0x6D367841ul            /* of the pool's blocks: "Ax6m" */

typedef struct {
    HANDLE miniport;
    HDEV hdev;
    M6INFO *m6;                         /* the miniport's; m6 is a copy of this pointer */
    VIDEO_MODE_INFORMATION mode;
    HPALETTE palette;
    DWORD colors[256];                  /* 8 bpp: red << 16 | green << 8 | blue */
    ULONG format;                       /* BMF_* */
    BYTE *fb;                           /* the video memory; NULL: not mapped */
    HSURF surface, plain;               /* the screen, and once more without our functions */
    SURFOBJ *pso_plain;                 /* what the CPU draws on */
    VIDEOMEMORY *heap;                  /* the rest of it: DXG.SYS's list, NULL while there is no DirectDraw */
} PDEV;

/* pointer.c */
void pointer_restore(PDEV *p);          /* after a mode set */
void pointer_hide(void);
ULONG APIENTRY DrvSetPointerShape(SURFOBJ *pso, SURFOBJ *mask, SURFOBJ *color, XLATEOBJ *xlo, LONG hot_x, LONG hot_y,
                                  LONG x, LONG y, RECTL *area, FLONG fl);
VOID APIENTRY DrvMovePointer(SURFOBJ *pso, LONG x, LONG y, RECTL *area);

/* draw.c */
#define HOOKS   (HOOK_BITBLT | HOOK_COPYBITS | HOOK_TEXTOUT | HOOK_LINETO | HOOK_STROKEPATH | HOOK_SYNCHRONIZE)
void gdi_registers_lost(void);          /* DirectDraw or Direct3D has used the 2D engine */
void leave_3d(void);                    /* hal/atim6d3d.c */
PDEV *screen(SURFOBJ *pso);             /* NULL: it is not our screen */
SURFOBJ *for_cpu(SURFOBJ *pso);         /* what Eng* gets for it */
BOOL ask(HANDLE miniport, DWORD code, void *in, DWORD in_bytes, void *to, DWORD to_bytes);   /* disp.c */
BOOL fill_solid(PDEV *p, CLIPOBJ *co, const RECTL *r, DWORD color);
typedef struct { const BYTE *bits; LONG row; RECTL at; } MASK;      /* pixels from the high bit on */
void draw_mask(PDEV *p, CLIPOBJ *co, const MASK *m, DWORD color);   /* where a bit is set */
BOOL APIENTRY DrvBitBlt(SURFOBJ *to, SURFOBJ *from, SURFOBJ *mask, CLIPOBJ *co, XLATEOBJ *xlo, RECTL *r, POINTL *at,
                        POINTL *mask_at, BRUSHOBJ *bo, POINTL *origin, ROP4 rop4);
BOOL APIENTRY DrvCopyBits(SURFOBJ *to, SURFOBJ *from, CLIPOBJ *co, XLATEOBJ *xlo, RECTL *r, POINTL *at);
BOOL APIENTRY DrvLineTo(SURFOBJ *pso, CLIPOBJ *co, BRUSHOBJ *bo, LONG x1, LONG y1, LONG x2, LONG y2, RECTL *bounds, MIX mix);
BOOL APIENTRY DrvStrokePath(SURFOBJ *pso, PATHOBJ *po, CLIPOBJ *co, XFORMOBJ *xo, BRUSHOBJ *bo, POINTL *origin,
                            LINEATTRS *la, MIX mix);
BOOL APIENTRY DrvRealizeBrush(BRUSHOBJ *bo, SURFOBJ *target, SURFOBJ *pattern, SURFOBJ *mask, XLATEOBJ *xlo, ULONG hatch);
VOID APIENTRY DrvSynchronize(DHPDEV dhpdev, RECTL *r);

/* ddraw.c */
extern const DD_CALLBACKS dd_callbacks;
extern const DD_SURFACECALLBACKS dd_surface_callbacks;
BOOL APIENTRY DrvEnableDirectDraw(DHPDEV dhpdev, DD_CALLBACKS *cb, DD_SURFACECALLBACKS *surface, DD_PALETTECALLBACKS *palette);
VOID APIENTRY DrvDisableDirectDraw(DHPDEV dhpdev);
BOOL APIENTRY DrvGetDirectDrawInfo(DHPDEV dhpdev, DD_HALINFO *h, DWORD *heaps, VIDEOMEMORY *heap, DWORD *codes, DWORD *fourcc);

/* gl.c: OpenGL */
ULONG APIENTRY DrvEscape(SURFOBJ *pso, ULONG number, ULONG in_bytes, PVOID in, ULONG to_bytes, PVOID to);
void gl_lost(void);                     /* what the video memory held is gone */
void gl_heap_gone(PDEV *p);             /* and the memory itself */

/* ddtest.c, never in the driver that people get */
ULONG test_escape(PDEV *p, ULONG number, ULONG in_bytes, PVOID in, ULONG to_bytes, PVOID to);
void test_heap(PDEV *p);

/* text.c */
BOOL APIENTRY DrvTextOut(SURFOBJ *pso, STROBJ *so, FONTOBJ *fo, CLIPOBJ *co, RECTL *extra, RECTL *opaque,
                         BRUSHOBJ *fore, BRUSHOBJ *back, POINTL *origin, MIX mix);

#endif
