/* winddi.h includes this file of Microsoft's DDK, which MinGW does not have.
 * Only the names that winddi.h needs: the driver has no DirectDraw yet.
 * SPDX-License-Identifier: MIT */
#ifndef DDRAWINT_H
#define DDRAWINT_H
typedef ULONG_PTR FLATPTR;
typedef struct _DD_CALLBACKS DD_CALLBACKS;
typedef struct _DD_SURFACECALLBACKS DD_SURFACECALLBACKS;
typedef struct _DD_PALETTECALLBACKS DD_PALETTECALLBACKS;
typedef struct _DD_HALINFO DD_HALINFO;
typedef struct _DD_DIRECTDRAW_GLOBAL DD_DIRECTDRAW_GLOBAL;
typedef struct _DD_SURFACE_LOCAL DD_SURFACE_LOCAL, *PDD_SURFACE_LOCAL;
typedef struct _VIDEOMEMORY VIDEOMEMORY, *LPVIDEOMEMORY;
typedef struct _VMEMHEAP VMEMHEAP, *LPVMEMHEAP;
typedef struct _SURFACEALIGNMENT SURFACEALIGNMENT, *LPSURFACEALIGNMENT;
#endif
