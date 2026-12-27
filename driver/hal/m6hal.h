/* What the parts of ATIM6DD.DLL share: atim6dd.c (DirectDraw), atim6cp.c
 * (the way to the engine) and atim6d3d.c (Direct3D).
 * SPDX-License-Identifier: MIT */
#ifndef M6HAL_H
#define M6HAL_H

#include <windows.h>
#include <ddraw.h>
#include <ddrawi.h>
#include "m6info.h"

#define HANDLED     DDHAL_DRIVER_HANDLED
#define NOTHANDLED  DDHAL_DRIVER_NOTHANDLED

extern M6INFO *m6;
extern volatile DWORD *regs;

static inline DWORD rd(DWORD r) { return regs[r / 4]; }
static inline void wr(DWORD r, DWORD v) { regs[r / 4] = v; }

/* atim6cp.c: the engine's work is written to out as packets */
extern DWORD *out, *out_end;
extern DWORD card;              /* where the frame buffer is for the engine */
void make_room(int dwords);
void submit(void);              /* at the end of each call: the chip may have it */
BOOL has_room(void);
BOOL engine_busy(void);
void engine_wait(void);
void engine_init(void);
void take_engine(void);         /* before the first packet of a call */

#define PACKET0(r, n)   ((DWORD)((n) - 1) << 16 | (DWORD)(r) / 4)       /* n values from register r on */
#define PACKET3(op, n)  (3u << 30 | (DWORD)((n) - 1) << 16 | (DWORD)(op) << 8)
#define DRAW_IMMD       0x29    /* vertex format, SE_VF_CNTL, vertices */

static inline void room_for(int dwords)
{
    if (__builtin_expect(out + dwords > out_end, 0))
        make_room(dwords);
}
/* before at most n registers */
static inline void need(int n) { room_for(2 * n); }
static inline void put(DWORD r, DWORD v)
{
    out[0] = PACKET0(r, 1);
    out[1] = v;
    out += 2;
}

/* atim6dd.c */
BOOL still_shown(DWORD lin);
DWORD place(DWORD lin, DWORD pitch, DWORD bytes, int *x);
void fill(DWORD place, DWORD bytes, DWORD color, int x, int y, int w, int h);

/* atim6d3d.c */
extern int in_3d;               /* the last work was for the 3D engine */
void leave_3d(void);
void registers_lost(void);
void texels_change(void);       /* somebody else writes to a texture */
const DDPIXELFORMAT *format_of(LPDDRAWI_DDRAWSURFACE_LCL s);
DWORD bytes_of(LPDDRAWI_DDRAWSURFACE_LCL s);    /* per pixel, also of a depth buffer */
BOOL depth_fill(LPDDRAWI_DDRAWSURFACE_LCL z, const RECTL *r, DWORD value);
void blocks_for_lock(LPDDRAWI_DDRAWSURFACE_LCL l, BOOL locked);   /* compressed textures */
BOOL copy_blocks(LPDDRAWI_DDRAWSURFACE_LCL to, const RECTL *d, LPDDRAWI_DDRAWSURFACE_LCL from, const RECTL *s);
BOOL d3d_can_create(LPDDSURFACEDESC s);
DWORD WINAPI CreateSurface(LPDDHAL_CREATESURFACEDATA d);
DWORD WINAPI DestroySurface(LPDDHAL_DESTROYSURFACEDATA d);
void d3d_init(M6CB32 *cb);

/* atim6ov.c */
typedef struct {                 /* missing in MinGW's ddrawi.h */
    LPDDRAWI_DIRECTDRAW_GBL lpDD;
    LPDDRAWI_DDRAWSURFACE_LCL lpDDSrcSurface, lpDDDestSurface;
    LONG lXPos, lYPos;
    HRESULT ddRVal;
    void *cb;
} OVERLAYPOSDATA;
typedef struct {
    LPDDRAWI_DIRECTDRAW_GBL lpDD;
    LPDDRAWI_DDRAWSURFACE_LCL lpDDSurface;
    DWORD dwFlags;
    DDCOLORKEY ckNew;
    HRESULT ddRVal;
    void *cb;
} COLORKEYDATA;
DWORD yuv_format(const DDPIXELFORMAT *p);   /* the chip's number, or 0 */
BOOL yuv_can_create(LPDDSURFACEDESC s);
void yuv_place(LPDDHAL_CREATESURFACEDATA d, LPVIDMEM heap);
void overlay_hide(LPDDRAWI_DDRAWSURFACE_LCL l); /* if it is this one, or lies over this one */
void overlay_lost(void);
void overlay_flip(DWORD lin);
BOOL overlay_settled(void);
DWORD WINAPI UpdateOverlay(LPDDHAL_UPDATEOVERLAYDATA d);
DWORD WINAPI SetOverlayPosition(OVERLAYPOSDATA *d);
DWORD WINAPI SetColorKey(COLORKEYDATA *d);
/* the numbers of the overlay's formats */
#define PLANAR      10          /* Y, then U and V of half the size */
#define PACKED_YUY2 11
#define PACKED_UYVY 12

/* DDRAW's heap manager (dmemmgr.h) */
typedef struct { DWORD start, pitch, reserved[2]; } ALIGNMENT;
DECLSPEC_IMPORT FLATPTR WINAPI HeapVidMemAllocAligned(LPVIDMEM heap, DWORD w, DWORD h, ALIGNMENT *a, LPLONG pitch);
DECLSPEC_IMPORT void WINAPI VidMemFree(LPVMEMHEAP heap, FLATPTR p);

#endif
