/* What the modules of ATIM6.DRV share, beside vmdisp9x's minidrv.h.
 * SPDX-License-Identifier: MIT */
#ifndef M6DRV_H
#define M6DRV_H
#include "m6info.h"

extern M6INFO FAR *m6;                  /* shared with the VxD and ATIM6DD.DLL */
extern DWORD m6_linear;                 /* its linear address */

BOOL ConnectVxD(void);                  /* modes.c */
BOOL ReadModes(void);
void FAR WaitEngine(void);              /* dibcall.c: until the engine is idle */
VOID WINAPI __loadds BeginAccess(LPPDEVICE dev, WORD left, WORD top, WORD right, WORD bottom, WORD flags);
VOID WINAPI __loadds EndAccess(LPPDEVICE dev, WORD flags);
#endif
