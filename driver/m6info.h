/* Memory shared by the three parts of the driver: ATIM6.VXD allocates and
 * maps it, ATIM6.DRV (16-bit) and ATIM6DD.DLL (32-bit) use it.
 * SPDX-License-Identifier: MIT */
#ifndef M6INFO_H
#define M6INFO_H

#define M6_VERSION   6
#define M6_MODES     48         /* the most modes taken from the BIOS */
#define M6_HAL_OFS   4096       /* the DirectDraw part (drv/dddrv.c) starts here */
#define M6_PAGES     4          /* 4 KiB pages allocated in all */
#define M6_REGS      0x4000     /* bytes of registers that are mapped */
#define M6_PITCH     64         /* the engine's pitches are multiples of this, bytes */
#define OV_WIDTH     2048       /* the largest picture for the overlay */
#define OV_HEIGHT    1152
#define M6_AGP_SIZE  (16ul << 20)  /* reserved by DirectDraw, committed on demand */
#define M6_BM_PAGES  64         /* pages of the command ring, a power of 2 */
#define M6_VB_PAGES  64         /* and as many at most for vertices that an indexed mesh shares */

/* M6INFO.owner */
#define OWNER_NONE   0
#define OWNER_HAL    1          /* ATIM6DD.DLL */
#define OWNER_GDI    2          /* ATIM6.DRV */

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
    DWORD UpdateOverlay, SetOverlayPosition, SetColorKey;
    DWORD d3d_global, d3d_callbacks;    /* Direct3D's structures; 0: none */
} M6CB32;

typedef struct {
    DWORD version;
    DWORD chip;                 /* PCI device number */
    DWORD fb_phys;
    DWORD fb_lin;               /* the frame buffer aperture */
    DWORD regs_lin;
    DWORD vram;                 /* bytes that may be used */
    DWORD fb_sel, regs_sel;     /* selectors of both, made by the 16-bit half */
    DWORD cur_sel;              /* and of the pointer's image, behind the vram bytes */
    DWORD ring_sel;             /* and of the ring */
    DWORD width, height, bpp, pitch;    /* the desktop; width 0: not set */
    volatile DWORD busy;        /* the engine has got work */
    volatile DWORD owner;       /* who gave it the last */
    volatile DWORD ring;        /* dwords of the ring, if the command processor runs */
    volatile DWORD ring_at;     /* the next one to write */
    volatile DWORD reinit;      /* a mode was set: the engine's registers are lost */
    DWORD bm_lin, bm_phys, bm_pages;    /* one block: a page for the chip's page table, then the ring; 0: none */
    DWORD vb_pages;             /* behind the ring in the same block, a power of 2 or 0 */
    DWORD pci_pt;               /* physical address of the extended AIC table, or zero */
    DWORD agp;                  /* AGP capabilities on adapter and host bridge */
    DWORD tex_lin, tex_gpu, tex_bytes;  /* extra texture heap, in CPU and chip address spaces */
    DWORD nmodes;
    M6MODE modes[M6_MODES];
    M6CB32 cb;
} M6INFO;
#pragma pack(pop)

/* Registers, offsets from regs_lin. Names and values as in the MIT-licensed
 * drivers of DRM and X.org. */
#define R_CLOCK_CNTL_INDEX   0x0008
#define   PLL_WRITE          0x00000080ul
#define   PLL_MCLK_CNTL      0x12
#define   MCLK_FORCE_ON      0x003F0000ul
#define R_CLOCK_CNTL_DATA    0x000C
#define R_BUS_CNTL           0x0030
#define   BUS_MASTER_DIS     0x00000040ul
#define R_CRTC_STATUS        0x005C
#define   CRTC_VBLANK        0x00000001ul
#define R_CRTC_EXT_CNTL      0x0054
#define   CRTC_BLANK         0x00000700ul   /* no picture, no syncs */
#define R_PALETTE_INDEX      0x00B0
#define R_PALETTE_DATA       0x00B4     /* red, green, blue; then the index goes on by one */
#define R_RBBM_SOFT_RESET    0x00F0
#define   RESET_ENGINE       0x0000007Ful
#define R_CRTC_GEN_CNTL      0x0050
#define   CRTC_DBL_SCAN      0x00000001ul
#define   CRTC_CUR_EN        0x00010000ul
#define   CRTC_CUR_MODE      0x00700000ul   /* 0: black, white, clear and inverting */
#define   CUR_ARGB           0x00200000ul   /* four bytes a pixel, the colours already multiplied by alpha */
#define R_CONFIG_MEMSIZE     0x00F8
#define R_HOST_PATH_CNTL     0x0130
#define   HDP_INVALIDATE     0x08000000ul   /* the CPU's reads must not come from an old buffer */
#define R_MC_FB_LOCATION     0x0148     /* the frame buffer's place in the chip's address space / 64 KB */
#define R_AGP_BASE           0x0170
#define R_MC_AGP_LOCATION    0x014C
#define R_AIC_CNTL           0x01D0     /* the page table for addresses in the PC's memory */
#define R_AIC_PT_BASE        0x01D8
#define R_AIC_LO_ADDR        0x01DC
#define R_AIC_HI_ADDR        0x01E0
#define R_CRTC_OFFSET        0x0224
#define   CRTC_FLIP_WAITS    0x40000000ul   /* the new offset is not on the screen yet */
#define   CRTC_OFFSET_LOCK   0x80000000ul
#define R_CRTC_OFFSET_CNTL   0x0228
#define R_CUR_OFFSET         0x0260
#define   CUR_LOCK           0x80000000ul   /* in the three; ends with a CUR_OFFSET without it */
#define R_CUR_HORZ_VERT_POSN 0x0264
#define R_CUR_HORZ_VERT_OFF  0x0268
#define R_CUR_CLR0           0x026C
#define R_CUR_CLR1           0x0270
#define R_FP_HORZ_STRETCH    0x028C     /* the panel's width / 8 - 1 in bits 16-24 */
#define R_FP_VERT_STRETCH    0x0290     /* its height - 1 in bits 12-23 */
#define R_LVDS_GEN_CNTL      0x02D0
#define   LVDS_ON            0x00000001ul
#define   LVDS_BLANK         0x00000002ul
#define   LVDS_BACKLIGHT     0x00080000ul
#define R_OV0_SCALE_CNTL     0x0420     /* the video overlay; 0: none */
#define R_CP_RB_BASE         0x0700     /* the command processor's ring */
#define R_CP_RB_CNTL         0x0704
#define   RB_NO_UPDATE       0x08000000ul
#define   RB_RPTR_WRITE      0x80000000ul
#define R_CP_RB_RPTR         0x0710
#define R_CP_RB_WPTR         0x0714
#define R_CP_RB_WPTR_DELAY   0x0718
#define R_CP_RB_RPTR_WR      0x071C
#define R_CP_CSQ_CNTL        0x0740
#define   CSQ_BUS_MASTER     0x20000000ul
#define R_SCRATCH_UMSK       0x0770
#define R_CP_ME_RAM_ADDR     0x07D4
#define R_CP_ME_RAM_DATAH    0x07DC
#define R_CP_ME_RAM_DATAL    0x07E0
#define R_SURFACE_CNTL       0x0B00
#define   SURF_TRANSL_DIS    0x00000100ul
#define R_RBBM_STATUS        0x0E40
#define   RBBM_FIFO_FREE     0x0000007Ful
#define   RBBM_ACTIVE        0x80000000ul
#define R_AGP_COMMAND        0x0F60
#define R_SRC_PITCH_OFFSET   0x1428
#define R_DST_PITCH_OFFSET   0x142C
#define R_SRC_Y_X            0x1434
#define R_DST_Y_X            0x1438
#define R_DST_HEIGHT_WIDTH   0x143C     /* starts the blit */
#define R_DP_GUI_MASTER_CNTL 0x146C
#define   GMC_PITCH_OFFSETS  0x00000003ul   /* both surfaces have registers of their own */
#define   GMC_SRC_PITCH_OFFSET 0x00000001ul /* in a packet its value follows */
#define   GMC_DST_CLIPPING   0x00000008ul   /* SC_* is the clip, else there is none */
#define   GMC_BRUSH_8X8_MONO 0x00000000ul
#define   GMC_LEFT_IS_BIT0   0x00004000ul   /* the order of the pixels in a byte of it */
#define   GMC_BRUSH_8X8_COLOR 0x000000A0ul
#define   GMC_BRUSH_SOLID    0x000000D0ul
#define   GMC_BRUSH_NONE     0x000000F0ul
#define   GMC_SRC_COLOR      0x00003000ul
#define   GMC_SRC_MONO       0x00000000ul
#define   GMC_SRC_MONO_CLEAR 0x00001000ul   /* where a bit is clear nothing is drawn */
#define   GMC_SRC_HOST       0x03000000ul   /* the pixels come through HOST_DATA */
#define   GMC_SRC_MEMORY     0x02000000ul
#define   GMC_CLR_CMP_DIS    0x10000000ul
#define   GMC_WR_MSK_DIS     0x40000000ul
#define R_BRUSH_Y_X          0x1474
#define R_DP_BRUSH_BKGD_CLR  0x1478
#define R_DP_BRUSH_FRGD_CLR  0x147C
#define R_BRUSH_DATA0        0x1480     /* and 1: the 8 x 8 bits; or on from here 8 x 8 pixels */
#define R_CLR_CMP_CNTL       0x15C0
#define   CLR_CMP_SRC_KEY    0x01000004ul   /* source pixels equal to the colour are not drawn */
#define R_CLR_CMP_CLR_SRC    0x15C4
#define R_CLR_CMP_MASK       0x15CC
#define R_DP_SRC_FRGD_CLR    0x15D8     /* of a monochrome source */
#define R_DP_SRC_BKGD_CLR    0x15DC
#define R_SCRATCH_REG0       0x15E0
#define R_SCRATCH_REG1       0x15E4
#define R_DP_CNTL            0x16C0         /* 1: left to right, 2: top to bottom */
#define R_DP_WRITE_MASK      0x16CC
#define R_DEFAULT_SC_BOTTOM_RIGHT 0x16E8
#define R_SC_TOP_LEFT        0x16EC
#define R_SC_BOTTOM_RIGHT    0x16F0
#define R_DSTCACHE_CTLSTAT   0x1714
#define   DC_FLUSH_ALL       0x0000000Ful
#define   DC_BUSY            0x80000000ul
#define R_HOST_DATA0         0x17C0     /* to HOST_DATA7 */
#define R_HOST_DATA_LAST     0x17E0     /* the last dword of a blit */
#define R_WAIT_UNTIL         0x1720
#define   WAIT_DMA_GUI_IDLE  0x00000200ul
#define   WAIT_3D_IDLE       0x00008000ul
#define   WAIT_2D_IDLECLEAN  0x00010000ul
#define   WAIT_3D_IDLECLEAN  0x00020000ul
#define   WAIT_HOST_IDLECLEAN 0x00040000ul
#define R_ISYNC_CNTL         0x1724
#define   ISYNC_ENGINES      0x00000033ul   /* 2D and 3D wait for each other */
#define R_CLR_CMP_CLR_3D     0x1A24
#define R_CLR_CMP_MASK_3D    0x1A28
#define R_PP_MISC            0x1C14
#define R_PP_FOG_COLOR       0x1C18
#define R_RB3D_BLENDCNTL     0x1C20
#define R_RB3D_DEPTHOFFSET   0x1C24
#define R_RB3D_DEPTHPITCH    0x1C28
#define R_RB3D_ZSTENCILCNTL  0x1C2C
#define R_PP_CNTL            0x1C38
#define R_RB3D_CNTL          0x1C3C
#define R_RB3D_COLOROFFSET   0x1C40
#define R_RE_WIDTH_HEIGHT    0x1C44
#define R_RB3D_COLORPITCH    0x1C48
#define R_SE_CNTL            0x1C4C
#define R_SE_COORD_FMT       0x1C50
#define R_PP_TXFILTER(n)     (0x1C54 + (n) * 0x18)  /* then format, offset, colour and alpha blend, factor */
#define R_RE_LINE_PATTERN    0x1CD0
#define R_PP_BORDER_COLOR(n) (0x1D40 + (n) * 4)
#define R_PP_ROT_MATRIX(n)   (0x1D58 + (n) * 4)     /* of the shifts of bump mapping: for U, for V */
#define R_PP_TEX_SIZE(n)     (0x1D04 + (n) * 8)     /* width - 1, height - 1, for sizes that are not powers of 2 */
#define R_PP_TEX_PITCH(n)    (0x1D08 + (n) * 8)     /* bytes of a row - 32 */
#define R_PP_CUBIC_FACES(n)  (0x1D24 + (n) * 4)
#define R_PP_CUBIC_OFFSET(n) ((n) ? 0x1DEC + (n) * 0x14 : 0x1DD0)   /* five faces */
#define R_RB3D_STENCILREFMASK 0x1D7C
#define R_RB3D_PLANEMASK     0x1D84
#define R_SE_ZBIAS_FACTOR    0x1DB0
#define R_SE_ZBIAS_CONSTANT  0x1DB4
#define R_SE_LINE_WIDTH      0x1DB8
#define R_SE_W_SCALE         0x1DBC                 /* in no header: what W is divided by, a float */
#define R_SE_PORT_DATA0      0x2000
#define R_SE_VTX_FMT         0x2080
#define R_SE_VF_CNTL         0x2084
#define R_SE_CNTL_STATUS     0x2140
#define   TCL_BYPASS         0x00000100ul   /* the M6 has no transform unit */
#define R_RE_TOP_LEFT        0x26C0
#define R_RB3D_ZCACHE_CTLSTAT 0x3254
#define   ZC_FLUSH_ALL       0x00000005ul
#define R_RB3D_DSTCACHE_CTLSTAT 0x325C

#endif
