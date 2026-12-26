/* Memory shared by the three parts of the driver: ATIM6.VXD allocates and
 * maps it, ATIM6.DRV (16-bit) and ATIM6DD.DLL (32-bit) use it.
 * SPDX-License-Identifier: MIT */
#ifndef M6INFO_H
#define M6INFO_H

#define M6_VERSION   1
#define M6_MODES     48         /* the most modes taken from the BIOS */
#define M6_HAL_OFS   4096       /* the DirectDraw part (drv/dddrv.c) starts here */
#define M6_PAGES     4          /* 4 KiB pages allocated in all */
#define M6_REGS      0x4000     /* bytes of registers that are mapped */
#define M6_PITCH     64         /* the engine's pitches are multiples of this, bytes */

#pragma pack(push, 1)
typedef struct {
    WORD vbe;                   /* VBE mode number */
    WORD w, h, bpp;
    WORD pitch;                 /* bytes */
    WORD set_pitch;             /* the BIOS has another pitch by itself */
} M6MODE;

/* 32-bit callbacks, linear addresses; ATIM6DD.DLL's DriverInit writes them */
typedef struct {
    DWORD hInstance;
    DWORD CanCreateSurface, CreateSurface, DestroySurface;
    DWORD Lock, Unlock, Blt, GetBltStatus, Flip, GetFlipStatus;
    DWORD WaitForVerticalBlank, FlipToGDISurface, SetExclusiveMode;
    DWORD GetDriverInfo;
} M6CB32;

typedef struct {
    DWORD version;
    DWORD chip;                 /* PCI device number */
    DWORD fb_phys;
    DWORD fb_lin;               /* the frame buffer aperture */
    DWORD regs_lin;
    DWORD vram;                 /* bytes that may be used */
    DWORD fb_sel, regs_sel;     /* selectors of both, made by the 16-bit half */
    DWORD width, height, bpp, pitch;    /* the desktop; width 0: not set */
    volatile DWORD busy;        /* the 32-bit half gave the engine work */
    volatile DWORD reinit;      /* a mode was set: the engine's registers are lost */
    DWORD nmodes;
    M6MODE modes[M6_MODES];
    M6CB32 cb;
} M6INFO;
#pragma pack(pop)

/* Registers, offsets from regs_lin. Names and values as in the MIT-licensed
 * drivers of DRM and X.org. */
#define R_CRTC_STATUS        0x005C
#define   CRTC_VBLANK        0x00000001ul
#define R_CONFIG_MEMSIZE     0x00F8
#define R_MC_FB_LOCATION     0x0148     /* the frame buffer's place in the chip's address space / 64 KB */
#define R_CRTC_OFFSET        0x0224
#define   CRTC_FLIP_WAITS    0x40000000ul   /* the new offset is not on the screen yet */
#define   CRTC_OFFSET_LOCK   0x80000000ul
#define R_CRTC_OFFSET_CNTL   0x0228
#define R_SURFACE_CNTL       0x0B00
#define   SURF_TRANSL_DIS    0x00000100ul
#define R_RBBM_STATUS        0x0E40
#define   RBBM_FIFO_FREE     0x0000007Ful
#define   RBBM_ACTIVE        0x80000000ul
#define R_SRC_PITCH_OFFSET   0x1428
#define R_DST_PITCH_OFFSET   0x142C
#define R_SRC_Y_X            0x1434
#define R_DST_Y_X            0x1438
#define R_DST_HEIGHT_WIDTH   0x143C     /* starts the blit */
#define R_DP_GUI_MASTER_CNTL 0x146C
#define   GMC_PITCH_OFFSETS  0x00000003ul   /* both surfaces have registers of their own */
#define   GMC_BRUSH_SOLID    0x000000D0ul
#define   GMC_BRUSH_NONE     0x000000F0ul
#define   GMC_SRC_COLOR      0x00003000ul
#define   GMC_SRC_MEMORY     0x02000000ul
#define   GMC_CLR_CMP_DIS    0x10000000ul
#define   GMC_WR_MSK_DIS     0x40000000ul
#define R_DP_BRUSH_FRGD_CLR  0x147C
#define R_CLR_CMP_CNTL       0x15C0
#define   CLR_CMP_SRC_KEY    0x01000004ul   /* source pixels equal to the colour are not drawn */
#define R_CLR_CMP_CLR_SRC    0x15C4
#define R_CLR_CMP_MASK       0x15CC
#define R_DP_CNTL            0x16C0         /* 1: left to right, 2: top to bottom */
#define R_DP_WRITE_MASK      0x16CC
#define R_DEFAULT_SC_BOTTOM_RIGHT 0x16E8
#define R_SC_TOP_LEFT        0x16EC
#define R_SC_BOTTOM_RIGHT    0x16F0
#define R_DSTCACHE_CTLSTAT   0x1714
#define   DC_FLUSH_ALL       0x0000000Ful
#define   DC_BUSY            0x80000000ul
#define R_WAIT_UNTIL         0x1720
#define   WAIT_2D_IDLECLEAN  0x00010000ul
#define   WAIT_DMA_GUI_IDLE  0x00000200ul
#define R_RB3D_CNTL          0x1C3C
#define R_RB3D_DSTCACHE_CTLSTAT 0x325C

#endif
