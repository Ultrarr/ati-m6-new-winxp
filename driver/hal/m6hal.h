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
BOOL d3d_can_create(LPDDSURFACEDESC s);
DWORD WINAPI CreateSurface(LPDDHAL_CREATESURFACEDATA d);
DWORD WINAPI DestroySurface(LPDDHAL_DESTROYSURFACEDATA d);
void d3d_init(M6CB32 *cb);

#endif
