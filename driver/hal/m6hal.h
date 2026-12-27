/* What the parts of ATIM6DD.DLL share: atim6dd.c (DirectDraw), atim6cp.c
 * (the way to the engine) and atim6d3d.c (Direct3D).
 * SPDX-License-Identifier: MIT */
#ifndef M6HAL_H
#define M6HAL_H

#include <windows.h>
#include <ddraw.h>
#include <ddrawi.h>
#include "m6eng.h"

#define HANDLED     DDHAL_DRIVER_HANDLED
#define NOTHANDLED  DDHAL_DRIVER_NOTHANDLED

/* atim6dd.c */
BOOL still_shown(DWORD lin);
DWORD place(DWORD lin, DWORD pitch, DWORD bytes, int *x);
void fill(DWORD place, DWORD bytes, DWORD color, int x, int y, int w, int h);

/* atim6d3d.c */
void leave_3d(void);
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
