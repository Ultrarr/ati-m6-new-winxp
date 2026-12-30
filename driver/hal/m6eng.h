/* The way to the engine, atim6cp.c, for all 32-bit parts: ATIM6DD.DLL on
 * Windows 98 and ATIM6XP.DLL, in the kernel of Windows XP.
 * SPDX-License-Identifier: MIT */
#ifndef M6ENG_H
#define M6ENG_H

#include <stdarg.h>
#include <windef.h>
#include "m6info.h"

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
DWORD *vertex_room(DWORD dwords, DWORD *chip);  /* for vertices that the chip fetches itself; NULL: not that way */

#define PACKET0(r, n)   ((DWORD)((n) - 1) << 16 | (DWORD)(r) / 4)       /* n values from register r on */
#define PACKET3(op, n)  (3u << 30 | (DWORD)((n) - 1) << 16 | (DWORD)(op) << 8)
#define DRAW_IMMD       0x29    /* vertex format, SE_VF_CNTL, vertices */
#define LOAD_VBPNTR     0x2F    /* arrays of vertices: how many, dwords of one and from one to the next, address */
#define DRAW_INDX       0x2A    /* vertex format, SE_VF_CNTL, two indices in a dword */
#define HOSTDATA_BLT    0x94    /* DP_GUI_MASTER_CNTL, DST_PITCH_OFFSET, the clip's corners, two colours, y and x, height and width, dwords, pixels */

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

/* what the user of atim6cp.c has */
extern int in_3d;               /* the last work was for the 3D engine */
void registers_lost(void);

#endif
