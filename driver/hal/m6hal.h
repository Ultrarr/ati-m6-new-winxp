/* What the parts of ATIM6DD.DLL share: atim6dd.c (DirectDraw), atim6ov.c
 * (video), atim6cp.c (the way to the engine) and atim6d3d.c (Direct3D).
 * ATIM6XP.DLL has all of them too. Windows XP hands its drivers other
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
typedef PDD_DIRECTDRAW_GLOBAL LPDDRAWI_DIRECTDRAW_GBL;
typedef PDD_DIRECTDRAW_LOCAL LPDDRAWI_DIRECTDRAW_LCL;
typedef PDD_ATTACHLIST LPATTACHLIST;
typedef PDD_GETDRIVERINFODATA LPDDHAL_GETDRIVERINFODATA;
typedef PDD_CREATESURFACEEXDATA LPDDHAL_CREATESURFACEEXDATA;
typedef PDD_GETDRIVERSTATEDATA LPDDHAL_GETDRIVERSTATEDATA;
typedef PDD_DESTROYDDLOCALDATA LPDDHAL_DESTROYDDLOCALDATA;
typedef DD_MISCELLANEOUS2CALLBACKS DDHAL_DDMISCELLANEOUS2CALLBACKS;
typedef PVIDEOMEMORY LPVIDMEM;
#include <d3dhal.h>                     /* its structures get the types above */
#define VIDMEM_BASE 0ul                 /* fpVidMem of the first byte of video memory */
#define HAS_FORMAT(s) ((s)->lpGbl->ddpfSurface.dwFlags != 0)
#define SYSTEM_LCL_STAYS FALSE
#define GetCurrentProcessId() ((DWORD)(ULONG_PTR)EngGetCurrentProcessId())
#define OF_PROCESS(a, b) ((void)(b), TRUE)         /* another one's mode change can take the surfaces away */
/* The system does not look at these addresses. Indices reach 16 MB far. */
#define MAY_BE_USERS(p) ((DWORD)(p) < 0x7EFF0000)
#define HEAP(dd) (((PDEV *)(dd)->dhpdev)->heap)
DWORD milliseconds(void);               /* xp/ddraw.c */
#else
#include <windows.h>
#include <ddraw.h>
#include <ddrawi.h>
#include <d3dhal.h>
#include "m6eng.h"
#define VIDMEM_BASE (m6->fb_lin)
#define HAS_FORMAT(s) ((s)->dwFlags & DDRAWISURF_HASPIXELFORMAT)
#define SYSTEM_LCL_STAYS TRUE
#define OF_PROCESS(a, b) ((a) == (b))
#define MAY_BE_USERS(p) TRUE
#define HEAP(dd) (&(dd)->vmiData.pvmList[0])
#define fpu_begin() TRUE
#define fpu_end()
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
DWORD WINAPI GetDriverInfo(LPDDHAL_GETDRIVERINFODATA d);
void answer(LPDDHAL_GETDRIVERINFODATA d, const void *data, DWORD size);
const D3DHAL_GLOBALDRIVERDATA *d3d_global(const D3DHAL_CALLBACKS **functions);
#ifndef ATIM6XP
void d3d_init(M6CB32 *cb);
#else
/* xp/ddraw.c. A driver in the kernel must leave the FPU as it was. */
BOOL fpu_begin(void);
void fpu_end(void);
/* f(d), or FAULT when it touches memory that is not there */
#define FAULT 0xFFFFFFFF
DWORD guarded(DWORD (*f)(LPD3DHAL_DRAWPRIMITIVES2DATA), LPD3DHAL_DRAWPRIMITIVES2DATA d);
/* atim6d3d.c for xp/gl.c */
BOOL gl_context(DWORD id, LPDDRAWI_DIRECTDRAW_LCL dd);          /* there is one, and it is this program's */
DWORD texture_row(LPDDRAWI_DDRAWSURFACE_LCL l);                 /* bytes, as the chip reads them */
void gl_contexts_gone(LPDDRAWI_DIRECTDRAW_LCL dd);
void gl_program_gone(LPDDRAWI_DIRECTDRAW_LCL dd);
#endif

/* atim6ov.c */
DWORD yuv_format(const DDPIXELFORMAT *p);   /* the chip's number, or 0 */
BOOL yuv_can_create(LPDDSURFACEDESC s);
DWORD yuv_place(LPDDHAL_CREATESURFACEDATA d, LPVIDMEM heap);     /* what CreateSurface returns */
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

/* DDRAW's or the kernel's heap manager (dmemmgr.h) */
typedef struct { DWORD start, pitch, reserved[2]; } ALIGNMENT;
#ifdef ATIM6_TEST                       /* ReactOS has none: xp/ddtest.c */
#define HeapVidMemAllocAligned test_alloc
#define VidMemFree test_free
#define DECLSPEC_HEAP
#else
#define DECLSPEC_HEAP DECLSPEC_IMPORT
#endif
DECLSPEC_HEAP FLATPTR WINAPI HeapVidMemAllocAligned(LPVIDMEM heap, DWORD w, DWORD h, ALIGNMENT *a, LPLONG pitch);
DECLSPEC_HEAP void WINAPI VidMemFree(LPVMEMHEAP heap, FLATPTR p);

#endif
