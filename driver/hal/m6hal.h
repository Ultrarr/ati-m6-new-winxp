/* What the parts of ATIM6DD.DLL share: atim6dd.c (DirectDraw), atim6ov.c
 * (video), atim6cp.c (the way to the engine) and atim6d3d.c (Direct3D).
 * ATIM6XP.DLL has the first three too. Windows XP hands its drivers other
 * structures, but the members that are used here have the same names.
 * SPDX-License-Identifier: MIT */
#ifndef M6HAL_H
#define M6HAL_H

#ifdef ATIM6XP
#include "xpdrv.h"
typedef PDD_SURFACE_LOCAL LPDDRAWI_DDRAWSURFACE_LCL;
typedef PDD_SURFACE_GLOBAL LPDDRAWI_DDRAWSURFACE_GBL;
typedef PDD_CANCREATESURFACEDATA LPDDHAL_CANCREATESURFACEDATA;
typedef PDD_CREATESURFACEDATA LPDDHAL_CREATESURFACEDATA;
typedef PDD_DESTROYSURFACEDATA LPDDHAL_DESTROYSURFACEDATA;
typedef PDD_LOCKDATA LPDDHAL_LOCKDATA;
typedef PDD_UNLOCKDATA LPDDHAL_UNLOCKDATA;
typedef PDD_BLTDATA LPDDHAL_BLTDATA;
typedef PDD_FLIPDATA LPDDHAL_FLIPDATA;
typedef PDD_UPDATEOVERLAYDATA LPDDHAL_UPDATEOVERLAYDATA;
#define VIDMEM_BASE 0ul                 /* fpVidMem of the first byte of video memory */
DWORD milliseconds(void);               /* xp/ddraw.c */
#else
#include <windows.h>
#include <ddraw.h>
#include <ddrawi.h>
#include "m6eng.h"
#define VIDMEM_BASE (m6->fb_lin)
#define milliseconds GetTickCount
#endif

#define HANDLED     DDHAL_DRIVER_HANDLED
#define NOTHANDLED  DDHAL_DRIVER_NOTHANDLED

/* missing in MinGW's ddrawi.h */
#ifndef ATIM6XP
typedef struct {
    LPDDRAWI_DIRECTDRAW_GBL lpDD;
    LPDDRAWI_DDRAWSURFACE_LCL lpDDSurface;
    DWORD dwFlags;
    HRESULT ddRVal;
    void *cb;
} STATUSDATA;                   /* GetBltStatus and GetFlipStatus */
typedef struct {
    LPDDRAWI_DIRECTDRAW_GBL lpDD;
    DWORD dwFlags, bIsInVB, hEvent;
    HRESULT ddRVal;
    void *cb;
} VBLANKDATA;
typedef struct {
    LPDDRAWI_DIRECTDRAW_GBL lpDD;
    DWORD dwToGDI, dwReserved;
    HRESULT ddRVal;
    void *cb;
} TOGDIDATA;
typedef struct {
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
#define DDWAITVB_I_TESTVB 0x80000006
#else
typedef DD_GETBLTSTATUSDATA STATUSDATA;
typedef DD_WAITFORVERTICALBLANKDATA VBLANKDATA;
typedef DD_FLIPTOGDISURFACEDATA TOGDIDATA;
typedef DD_SETOVERLAYPOSITIONDATA OVERLAYPOSDATA;
typedef DD_SETCOLORKEYDATA COLORKEYDATA;
#endif

/* atim6dd.c */
DWORD WINAPI CanCreateSurface(LPDDHAL_CANCREATESURFACEDATA d);
DWORD WINAPI Lock(LPDDHAL_LOCKDATA d);
DWORD WINAPI Unlock(LPDDHAL_UNLOCKDATA d);
DWORD WINAPI Blt(LPDDHAL_BLTDATA d);
DWORD WINAPI GetBltStatus(STATUSDATA *d);
DWORD WINAPI Flip(LPDDHAL_FLIPDATA d);
DWORD WINAPI GetFlipStatus(STATUSDATA *d);
DWORD WINAPI WaitForVerticalBlank(VBLANKDATA *d);
DWORD WINAPI FlipToGDISurface(TOGDIDATA *d);
void flips_lost(void);                  /* a mode was set */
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
#ifndef ATIM6XP
void d3d_init(M6CB32 *cb);
#endif

/* atim6ov.c */
DWORD yuv_format(const DDPIXELFORMAT *p);   /* the chip's number, or 0 */
BOOL yuv_can_create(LPDDSURFACEDESC s);
#ifndef ATIM6XP
void yuv_place(LPDDHAL_CREATESURFACEDATA d, LPVIDMEM heap);
#endif
void overlay_hide(LPDDRAWI_DDRAWSURFACE_LCL l); /* if it is this one, or lies over this one */
void overlay_lost(void);
void overlay_flip(LPDDRAWI_DDRAWSURFACE_LCL to);
BOOL overlay_settled(void);
DWORD WINAPI UpdateOverlay(LPDDHAL_UPDATEOVERLAYDATA d);
DWORD WINAPI SetOverlayPosition(OVERLAYPOSDATA *d);
DWORD WINAPI SetColorKey(COLORKEYDATA *d);
/* the numbers of the overlay's formats */
#define PLANAR      10          /* Y, then U and V of half the size */
#define PACKED_YUY2 11
#define PACKED_UYVY 12

#ifndef ATIM6XP
/* DDRAW's heap manager (dmemmgr.h) */
typedef struct { DWORD start, pitch, reserved[2]; } ALIGNMENT;
DECLSPEC_IMPORT FLATPTR WINAPI HeapVidMemAllocAligned(LPVIDMEM heap, DWORD w, DWORD h, ALIGNMENT *a, LPLONG pitch);
DECLSPEC_IMPORT void WINAPI VidMemFree(LPVMEMHEAP heap, FLATPTR p);
#endif

#endif
