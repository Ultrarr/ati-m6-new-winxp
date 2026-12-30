/* ATIM6MP.SYS - the video miniport of the Mobility Radeon (M6) driver for
 * Windows XP, what ATIM6.VXD is on Windows 98.
 *
 * Plug and Play finds the card. This part maps its registers, gets memory
 * for the command ring, reads the video BIOS's list of modes and sets them
 * with VBE. Everything that draws is in the display driver, which gets an
 * M6INFO from here.
 *
 * The modes, the pitch that the engine needs and the order of the calls are
 * those of drv/modes.c. Registers from the MIT-licensed DRM and X.org drivers.
 * SPDX-License-Identifier: MIT */
#include <ntdef.h>
#include <miniport.h>
#include <ntddvdeo.h>
#include <devioctl.h>
#include <winerror.h>
#include <video.h>

typedef USHORT WORD;
typedef ULONG DWORD;
#include "m6info.h"
#include "atim6xp.h"

#define MAX_VRAM    0x4000000ul         /* more is not mapped */
#define PATIENCE    2000000             /* reads of a register: a second or more */

typedef struct {
    M6INFO info;
    volatile ULONG *regs;
    PHYSICAL_ADDRESS fb;
    ULONG fb_bytes;
    ULONG mode;                         /* the current one's number + 1; 0: none */
    BOOLEAN dark;                       /* the monitor sleeps */
    ULONG ext_cntl, lvds;               /* what the registers were before */
} CARD;

#define R(c, r) ((c)->regs[(r) / 4])

#define TEXT_AND_LENGTH(s)  (PVOID)(s), sizeof(s)

/* ------------------------------------------------------- the video BIOS */

typedef struct {
    VIDEO_PORT_INT10_INTERFACE i;
    USHORT seg, off;                    /* 4 KB below 1 MB */
    INT10_BIOS_ARGUMENTS r;
} BIOS;

/* MinGW's header has these two without their calling convention, which would
 * leave the stack 4 bytes off */
typedef VOID (NTAPI *HOLD)(PVOID);

static BOOLEAN bios_open(CARD *c, BIOS *b)
{
    ULONG size = 0x1000;

    VideoPortZeroMemory(b, sizeof *b);
    b->i.Size = sizeof b->i;
    b->i.Version = VIDEO_PORT_INT10_INTERFACE_VERSION_1;
    if (VideoPortQueryServices(c, VideoPortServicesInt10, (PINTERFACE)&b->i) != NO_ERROR)
        return FALSE;
    ((HOLD)b->i.InterfaceReference)(b->i.Context);
    if (b->i.Int10AllocateBuffer(b->i.Context, &b->seg, &b->off, &size) != NO_ERROR) {
        ((HOLD)b->i.InterfaceDereference)(b->i.Context);
        return FALSE;
    }
    return TRUE;
}

static void bios_close(BIOS *b)
{
    b->i.Int10FreeBuffer(b->i.Context, b->seg, b->off);
    ((HOLD)b->i.InterfaceDereference)(b->i.Context);
}

/* a VBE call with ES:DI = the buffer */
static BOOLEAN vbe(BIOS *b, ULONG ax, ULONG cx)
{
    VideoPortZeroMemory(&b->r, sizeof b->r);
    b->r.Eax = ax;
    b->r.Ecx = cx;
    b->r.Edi = b->off;
    b->r.SegEs = b->seg;
    return b->i.Int10CallBios(b->i.Context, &b->r) == NO_ERROR && (b->r.Eax & 0xFFFF) == 0x004F;
}

static USHORT word(const UCHAR *p) { return (USHORT)(p[0] | p[1] << 8); }

/* The packed-pixel modes with a linear frame buffer at 8, 16 (565) and
 * 32 bpp that the engine can draw in, into info.modes. */
static void read_modes(CARD *c)
{
    static const UCHAR vbe2[4] = { 'V', 'B', 'E', '2' };
    M6INFO *m6 = &c->info;
    USHORT list[128];
    UCHAR buf[256];
    ULONG n = 0, i, k;
    BIOS b;

    if (!bios_open(c, &b))
        return;
    b.i.Int10WriteMemory(b.i.Context, b.seg, b.off, (PVOID)vbe2, sizeof vbe2);
    if (vbe(&b, 0x4F00, 0) && b.i.Int10ReadMemory(b.i.Context, b.seg, b.off, buf, 64) == NO_ERROR) {
        /* the list is in the buffer or in the BIOS, and ends with FFFF */
        for (i = 0; i < 127; i++)
            if (b.i.Int10ReadMemory(b.i.Context, word(buf + 16), (USHORT)(word(buf + 14) + 2 * i), &list[i], 2) !=
                NO_ERROR || list[i] == 0xFFFF)
                break;
        list[i] = 0xFFFF;
        for (i = 0; list[i] != 0xFFFF && n < M6_MODES; i++) {
            M6MODE *m = &m6->modes[n];
            USHORT pitch;

            if (!vbe(&b, 0x4F01, list[i]) || b.i.Int10ReadMemory(b.i.Context, b.seg, b.off, buf, 64) != NO_ERROR ||
                (word(buf) & 0x99) != 0x99)     /* supported, colour, graphics, linear */
                continue;
            m->vbe = list[i];
            m->w = word(buf + 18);
            m->h = word(buf + 20);
            m->bpp = buf[25];
            pitch = (word(buf + 16) + M6_PITCH - 1) & ~(M6_PITCH - 1);
            m->set_pitch = pitch != word(buf + 16);
            m->pitch = pitch;
            if ((ULONG)m->pitch * m->h > m6->vram)
                continue;
            if (m->bpp == 8 ? buf[27] != 4 : m->bpp == 16 ? buf[33] != 6 : m->bpp != 32)
                continue;                       /* green: 5 is 555 */
            for (k = 0; k < n; k++)             /* one number is enough for each */
                if (m6->modes[k].w == m->w && m6->modes[k].h == m->h && m6->modes[k].bpp == m->bpp)
                    break;
            if (k == n)
                n++;
        }
    }
    bios_close(&b);
    m6->nmodes = n;
}

/* Lets the engine finish and stops the command processor: the BIOS is about
 * to change what it stands on. The display driver starts it again. */
static void stop_engine(CARD *c)
{
    M6INFO *m6 = &c->info;
    ULONG n;

    for (n = 0; n < PATIENCE && ((m6->ring && R(c, R_CP_RB_RPTR) != m6->ring_at) ||
                                 R(c, R_RBBM_STATUS) & RBBM_ACTIVE); n++)
        ;
    R(c, R_CP_CSQ_CNTL) = 0;
    m6->ring = 0;
    m6->busy = 0;
    m6->owner = OWNER_NONE;
    m6->reinit = 1;
}

static VP_STATUS set_mode(CARD *c, ULONG number)
{
    M6INFO *m6 = &c->info;
    VIDEO_X86_BIOS_ARGUMENTS r;
    M6MODE *m;

    if (number >= m6->nmodes)
        return ERROR_INVALID_PARAMETER;
    m = &m6->modes[number];
    stop_engine(c);
    c->mode = 0;
    /* C000h: with the linear frame buffer, and without clearing it. The
     * display driver does that, and QEMU's BIOS calls a service for it that
     * does not work in virtual 8086 mode. */
    VideoPortZeroMemory(&r, sizeof r);
    r.Eax = 0x4F02;
    r.Ebx = m->vbe | 0xC000;
    if (VideoPortInt10(c, &r) != NO_ERROR || (r.Eax & 0xFFFF) != 0x004F)
        return ERROR_INVALID_PARAMETER;
    if (m->set_pitch) {
        VideoPortZeroMemory(&r, sizeof r);
        r.Eax = 0x4F06;
        r.Ebx = 2;
        r.Ecx = m->pitch;
        if (VideoPortInt10(c, &r) != NO_ERROR || (r.Eax & 0xFFFF) != 0x004F || (r.Ebx & 0xFFFF) != m->pitch)
            return ERROR_INVALID_PARAMETER;
    }
    R(c, R_OV0_SCALE_CNTL) = 0;
    m6->width = m->w;
    m6->height = m->h;
    m6->bpp = m->bpp;
    m6->pitch = m->pitch;
    c->mode = number + 1;
    return NO_ERROR;
}

static void text_mode(CARD *c)
{
    VIDEO_X86_BIOS_ARGUMENTS r;

    stop_engine(c);
    R(c, R_OV0_SCALE_CNTL) = 0;
    R(c, R_CRTC_GEN_CNTL) &= ~CRTC_CUR_EN;
    VideoPortZeroMemory(&r, sizeof r);
    r.Eax = 0x0003;
    VideoPortInt10(c, &r);
    c->mode = 0;
}

static void describe(CARD *c, ULONG number, VIDEO_MODE_INFORMATION *v)
{
    const M6MODE *m = &c->info.modes[number];

    VideoPortZeroMemory(v, sizeof *v);
    v->Length = sizeof *v;
    v->ModeIndex = number;
    v->VisScreenWidth = m->w;
    v->VisScreenHeight = m->h;
    v->ScreenStride = m->pitch;
    v->NumberOfPlanes = 1;
    v->BitsPerPlane = m->bpp;
    v->Frequency = 60;                  /* VBE does not tell; panels have this one */
    v->XMillimeter = 320;
    v->YMillimeter = 240;
    v->AttributeFlags = VIDEO_MODE_COLOR | VIDEO_MODE_GRAPHICS;
    v->VideoMemoryBitmapWidth = m->w;
    v->VideoMemoryBitmapHeight = m->h;
    if (m->bpp == 8) {
        v->AttributeFlags |= VIDEO_MODE_PALETTE_DRIVEN | VIDEO_MODE_MANAGED_PALETTE;
        v->NumberRedBits = v->NumberGreenBits = v->NumberBlueBits = 8;
    } else if (m->bpp == 16) {
        v->NumberRedBits = v->NumberBlueBits = 5;
        v->NumberGreenBits = 6;
        v->RedMask = 0xF800;
        v->GreenMask = 0x07E0;
        v->BlueMask = 0x001F;
    } else {
        v->NumberRedBits = v->NumberGreenBits = v->NumberBlueBits = 8;
        v->RedMask = 0xFF0000;
        v->GreenMask = 0x00FF00;
        v->BlueMask = 0x0000FF;
    }
}

/* -------------------------------------------------------------- the card */

/* one block for the chip's bus master: its page table and the ring; without
 * it the driver works, but slower */
static void init_bm(CARD *c)
{
    VP_DEVICE_DESCRIPTION d;
    PVP_DMA_ADAPTER dma;
    PHYSICAL_ADDRESS at;
    USHORT command;
    PVOID p;
    ULONG n;

    VideoPortZeroMemory(&d, sizeof d);
    d.ScatterGather = TRUE;
    d.Dma32BitAddresses = TRUE;
    d.MaximumLength = (M6_BM_PAGES + M6_VB_PAGES + 1) * 4096;
    dma = VideoPortGetDmaAdapter(c, &d);
    if (!dma)
        return;
    for (n = M6_BM_PAGES; n >= 16; n /= 2) {
        p = VideoPortAllocateCommonBuffer(c, dma, (2 * n + 1) * 4096, &at, TRUE, NULL);
        if (!p)
            continue;
        if (at.HighPart || at.LowPart & 0xFFF || (ULONG_PTR)p & 0xFFF)
            return;
        c->info.bm_lin = (ULONG)(ULONG_PTR)p;
        c->info.bm_phys = at.LowPart;
        c->info.bm_pages = n + 1;
        c->info.vb_pages = n;
        VideoPortGetBusData(c, PCIConfiguration, 0, &command, 4, 2);
        command |= 4;
        VideoPortSetBusData(c, PCIConfiguration, 0, &command, 4, 2);
        return;
    }
}

static VP_STATUS NTAPI take_default(PVOID ext, PVOID context, PWSTR name, PVOID data, ULONG bytes)
{
    return NO_ERROR;                    /* the value is there */
}

/* The first time on a laptop: the desktop begins in the panel's own
 * resolution. What the user chooses later is kept elsewhere and wins. */
static void suggest_panel(CARD *c)
{
    ULONG w = ((R(c, R_FP_HORZ_STRETCH) >> 16 & 0x1FF) + 1) * 8;
    ULONG h = (R(c, R_FP_VERT_STRETCH) >> 12 & 0xFFF) + 1, bpp = c->info.vram < 0xC00000 ? 16 : 32, one = 1;

    if (!(R(c, R_LVDS_GEN_CNTL) & LVDS_ON) || w < 640 || h < 400)
        return;
    if (VideoPortGetRegistryParameters(c, L"PanelSuggested", FALSE, take_default, NULL) == NO_ERROR)
        return;
    VideoPortSetRegistryParameters(c, L"DefaultSettings.XResolution", &w, sizeof w);
    VideoPortSetRegistryParameters(c, L"DefaultSettings.YResolution", &h, sizeof h);
    VideoPortSetRegistryParameters(c, L"DefaultSettings.BitsPerPel", &bpp, sizeof bpp);
    VideoPortSetRegistryParameters(c, L"PanelSuggested", &one, sizeof one);
}

static VP_STATUS NTAPI find_adapter(PVOID ext, PVOID context, PWSTR args, PVIDEO_PORT_CONFIG_INFO config, PUCHAR again)
{
    CARD *c = ext;
    VIDEO_ACCESS_RANGE range[16], *fb = NULL, *regs = NULL;     /* the card's and those of the VGA */
    ULONG slot = 0, bytes, bar[3] = { 0 }, i;
    VP_STATUS s;
    USHORT id = 0;

    *again = FALSE;
    if (config->Length < sizeof(VIDEO_PORT_CONFIG_INFO))
        return ERROR_INVALID_PARAMETER;
    VideoPortZeroMemory(range, sizeof range);
    s = VideoPortGetAccessRanges(c, 0, NULL, 16, range, NULL, NULL, &slot);
    if (s != NO_ERROR)
        return s;
    /* base addresses: 0 video memory, 1 ports, 2 registers */
    VideoPortGetBusData(c, PCIConfiguration, 0, bar, 16, sizeof bar);
    for (i = 0; i < 16; i++) {
        if (!range[i].RangeLength || range[i].RangeInIoSpace)
            continue;
        if (range[i].RangeStart.LowPart == (bar[0] & ~15ul))
            fb = &range[i];
        if (range[i].RangeStart.LowPart == (bar[2] & ~15ul))
            regs = &range[i];
    }
    if (!fb || !regs || regs->RangeLength < M6_REGS)
        return ERROR_DEV_NOT_EXIST;
    c->regs = VideoPortGetDeviceBase(c, regs->RangeStart, M6_REGS, 0);
    if (!c->regs)
        return ERROR_INVALID_PARAMETER;
    VideoPortGetBusData(c, PCIConfiguration, 0, &id, 2, 2);

    c->fb = fb->RangeStart;
    bytes = R(c, R_CONFIG_MEMSIZE) & 0x1FF00000ul;
    if (!bytes)
        bytes = 0x800000ul;             /* the least an M6 has */
    if (bytes > fb->RangeLength)
        bytes = fb->RangeLength;
    if (bytes > MAX_VRAM)
        bytes = MAX_VRAM;
    c->fb_bytes = bytes;
    c->info.version = M6_VERSION;
    c->info.chip = id;
    c->info.fb_phys = c->fb.LowPart;
    c->info.regs_lin = (ULONG)(ULONG_PTR)c->regs;
    c->info.vram = bytes - POINTER_BYTES;
    init_bm(c);
    suggest_panel(c);

    config->NumEmulatorAccessEntries = 0;
    config->EmulatorAccessEntries = NULL;
    config->EmulatorAccessEntriesContext = 0;
    config->HardwareStateSize = 0;
    config->VdmPhysicalVideoMemoryAddress.QuadPart = 0;
    config->VdmPhysicalVideoMemoryLength = 0;

    /* what the display's properties show */
    VideoPortSetRegistryParameters(c, L"HardwareInformation.MemorySize", &bytes, sizeof bytes);
    VideoPortSetRegistryParameters(c, L"HardwareInformation.ChipType", TEXT_AND_LENGTH(L"Radeon RV100 (M6)"));
    VideoPortSetRegistryParameters(c, L"HardwareInformation.DacType", TEXT_AND_LENGTH(L"Internal DAC"));
    VideoPortSetRegistryParameters(c, L"HardwareInformation.AdapterString", TEXT_AND_LENGTH(L"ATI Mobility Radeon (atim6xp)"));
    return NO_ERROR;
}

static BOOLEAN NTAPI initialize(PVOID ext)
{
    CARD *c = ext;

    if (!c->info.nmodes)
        read_modes(c);
    VideoPortDebugPrint(Error, "atim6mp: chip %x, %u KB, %u modes, ring of %u pages\n", c->info.chip,
                        c->fb_bytes >> 10, c->info.nmodes, c->info.bm_pages);
    return c->info.nmodes != 0;
}

/* ---------------------------------------------------- the display driver */

/* the video memory for the display driver, combining its writes; less of it
 * if the system is short of addresses */
static VP_STATUS map_memory(CARD *c, PVOID wanted, VIDEO_MEMORY_INFORMATION *v)
{
    ULONG least = c->info.pitch * c->info.height, space;
    PVOID at;

    for (;;) {
        ULONG bytes = c->fb_bytes;
        at = wanted;
        space = VIDEO_MEMORY_SPACE_P6CACHE;
        if (VideoPortMapMemory(c, c->fb, &bytes, &space, &at) == NO_ERROR)
            break;
        if (c->fb_bytes / 2 < least + POINTER_BYTES || c->fb_bytes <= 0x400000)
            return ERROR_NOT_ENOUGH_MEMORY;
        c->fb_bytes /= 2;
        c->info.vram = c->fb_bytes - POINTER_BYTES;
    }
    v->VideoRamBase = v->FrameBufferBase = at;
    v->VideoRamLength = c->fb_bytes;
    v->FrameBufferLength = least;
    return NO_ERROR;
}

static BOOLEAN NTAPI start_io(PVOID ext, PVIDEO_REQUEST_PACKET q)
{
    CARD *c = ext;
    VP_STATUS s = NO_ERROR;
    ULONG i, done = 0;

#define TAKES(type)   if (q->InputBufferLength < sizeof(type)) { s = ERROR_INSUFFICIENT_BUFFER; break; }
#define GIVES(bytes)  if (q->OutputBufferLength < (bytes)) { s = ERROR_INSUFFICIENT_BUFFER; break; }

    switch (q->IoControlCode) {
    case IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES: {
        VIDEO_NUM_MODES *v = q->OutputBuffer;
        GIVES(sizeof *v)
        v->NumModes = c->info.nmodes;
        v->ModeInformationLength = sizeof(VIDEO_MODE_INFORMATION);
        done = sizeof *v;
        break;
    }
    case IOCTL_VIDEO_QUERY_AVAIL_MODES: {
        VIDEO_MODE_INFORMATION *v = q->OutputBuffer;
        GIVES(c->info.nmodes * sizeof *v)
        for (i = 0; i < c->info.nmodes; i++)
            describe(c, i, &v[i]);
        done = i * sizeof *v;
        break;
    }
    case IOCTL_VIDEO_QUERY_CURRENT_MODE: {
        VIDEO_MODE_INFORMATION *v = q->OutputBuffer;
        GIVES(sizeof *v)
        if (!c->mode) {
            s = ERROR_INVALID_FUNCTION;
            break;
        }
        describe(c, c->mode - 1, v);
        done = sizeof *v;
        break;
    }
    case IOCTL_VIDEO_SET_CURRENT_MODE:
        TAKES(VIDEO_MODE)
        s = set_mode(c, ((VIDEO_MODE *)q->InputBuffer)->RequestedMode & ~(VIDEO_MODE_NO_ZERO_MEMORY | VIDEO_MODE_MAP_MEM_LINEAR));
        break;
    case IOCTL_VIDEO_RESET_DEVICE:
        text_mode(c);
        break;
    case IOCTL_VIDEO_MAP_VIDEO_MEMORY: {
        PVOID wanted;
        TAKES(VIDEO_MEMORY)
        GIVES(sizeof(VIDEO_MEMORY_INFORMATION))
        wanted = ((VIDEO_MEMORY *)q->InputBuffer)->RequestedVirtualAddress;     /* the same buffer */
        s = map_memory(c, wanted, q->OutputBuffer);
        done = s == NO_ERROR ? sizeof(VIDEO_MEMORY_INFORMATION) : 0;
        break;
    }
    case IOCTL_VIDEO_UNMAP_VIDEO_MEMORY:
        TAKES(VIDEO_MEMORY)
        s = VideoPortUnmapMemory(c, ((VIDEO_MEMORY *)q->InputBuffer)->RequestedVirtualAddress, 0);
        break;
    case IOCTL_VIDEO_SHARE_VIDEO_MEMORY: {      /* for a program with DirectDraw */
        VIDEO_SHARE_MEMORY v;
        VIDEO_SHARE_MEMORY_INFORMATION *r = q->OutputBuffer;
        ULONG space = VIDEO_MEMORY_SPACE_USER_MODE | VIDEO_MEMORY_SPACE_P6CACHE, bytes;
        PHYSICAL_ADDRESS at = c->fb;
        PVOID p;
        TAKES(VIDEO_SHARE_MEMORY)
        GIVES(sizeof *r)
        v = *(VIDEO_SHARE_MEMORY *)q->InputBuffer;      /* the same buffer */
        if (v.ViewOffset > c->fb_bytes || v.ViewSize > c->fb_bytes - v.ViewOffset) {
            s = ERROR_INVALID_PARAMETER;
            break;
        }
        p = v.ProcessHandle;                    /* this is where the call takes it */
        at.LowPart += v.ViewOffset;
        bytes = v.ViewSize;
        s = VideoPortMapMemory(c, at, &bytes, &space, &p);
        if (s != NO_ERROR)
            break;
        r->SharedViewOffset = v.ViewOffset;
        r->SharedViewSize = bytes;
        r->VirtualAddress = p;
        done = sizeof *r;
        break;
    }
    case IOCTL_VIDEO_UNSHARE_VIDEO_MEMORY: {
        VIDEO_SHARE_MEMORY *v = q->InputBuffer;
        TAKES(VIDEO_SHARE_MEMORY)
        s = VideoPortUnmapMemory(c, v->RequestedVirtualAddress, v->ProcessHandle);
        break;
    }
    case IOCTL_VIDEO_ATIM6_INFO:
        GIVES(sizeof(M6INFO *))
        *(M6INFO **)q->OutputBuffer = &c->info;
        done = sizeof(M6INFO *);
        break;
    default:
        s = ERROR_INVALID_FUNCTION;
    }
    q->StatusBlock->Status = s;
    q->StatusBlock->Information = done;
    return TRUE;
}

/* A stop screen comes: the rest, a text mode, does the HAL. */
static BOOLEAN NTAPI reset_hw(PVOID ext, ULONG columns, ULONG rows)
{
    CARD *c = ext;

    if (c->regs) {
        R(c, R_CP_CSQ_CNTL) = 0;
        R(c, R_CRTC_GEN_CNTL) &= ~CRTC_CUR_EN;
        R(c, R_OV0_SCALE_CNTL) = 0;
    }
    return FALSE;
}

/* --------------------------------------------- Plug and Play and power */

static VP_STATUS NTAPI get_power(PVOID ext, ULONG id, PVIDEO_POWER_MANAGEMENT p)
{
    switch (p->PowerState) {
    case VideoPowerOn:
    case VideoPowerStandBy:
    case VideoPowerSuspend:
    case VideoPowerOff:
    case VideoPowerHibernate:
    case VideoPowerShutdown:
        return NO_ERROR;
    }
    return ERROR_INVALID_FUNCTION;
}

/* For the picture alone: no syncs, no backlight. The registers get back
 * what was in them. */
static void sleep_monitor(CARD *c, BOOLEAN dark)
{
    if (dark == c->dark)
        return;
    if (dark) {
        c->ext_cntl = R(c, R_CRTC_EXT_CNTL);
        c->lvds = R(c, R_LVDS_GEN_CNTL);
        R(c, R_CRTC_EXT_CNTL) = c->ext_cntl | CRTC_BLANK;
        if (c->lvds & LVDS_ON)
            R(c, R_LVDS_GEN_CNTL) = (c->lvds | LVDS_BLANK) & ~LVDS_BACKLIGHT;
    } else {
        if (c->lvds & LVDS_ON)
            R(c, R_LVDS_GEN_CNTL) = c->lvds;
        R(c, R_CRTC_EXT_CNTL) = c->ext_cntl;
    }
    c->dark = dark;
}

static VP_STATUS NTAPI set_power(PVOID ext, ULONG id, PVIDEO_POWER_MANAGEMENT p)
{
    CARD *c = ext;
    USHORT command;

    if (id != DISPLAY_ADAPTER_HW_ID) {
        sleep_monitor(c, p->PowerState != VideoPowerOn);
        return NO_ERROR;
    }
    switch (p->PowerState) {
    case VideoPowerOn:                  /* the display driver sets its mode again */
        c->dark = FALSE;
        VideoPortGetBusData(c, PCIConfiguration, 0, &command, 4, 2);
        command |= 4;
        VideoPortSetBusData(c, PCIConfiguration, 0, &command, 4, 2);
        break;
    case VideoPowerHibernate:           /* the picture stays until the end */
    case VideoPowerShutdown:
        break;
    default:
        stop_engine(c);
        break;
    }
    return NO_ERROR;
}

static VP_STATUS NTAPI get_child(PVOID ext, PVIDEO_CHILD_ENUM_INFO in, PVIDEO_CHILD_TYPE type, PUCHAR edid,
                                 PULONG id, PULONG unused)
{
    if (!in->ChildIndex)                /* only those that ACPI knows */
        return VIDEO_ENUM_INVALID_DEVICE;
    if (in->ChildIndex > 1)
        return VIDEO_ENUM_NO_MORE_DEVICES;
    *type = Monitor;
    *id = 1;
    *unused = 0;
    return VIDEO_ENUM_MORE_DEVICES;
}

/* the VGA's ports and memory, which the card has too */
static VIDEO_ACCESS_RANGE vga[] = {
    { { { 0x3B0, 0 } }, 0x0C, 1, 1, 1, 0 },
    { { { 0x3C0, 0 } }, 0x20, 1, 1, 1, 0 },
    { { { 0xA0000, 0 } }, 0x20000, 0, 1, 1, 0 },
};

ULONG NTAPI DriverEntry(PVOID context1, PVOID context2)
{
    VIDEO_HW_INITIALIZATION_DATA d;

    VideoPortZeroMemory(&d, sizeof d);
    d.HwInitDataSize = sizeof d;
    d.AdapterInterfaceType = PCIBus;
    d.HwFindAdapter = find_adapter;
    d.HwInitialize = initialize;
    d.HwStartIO = start_io;
    d.HwResetHw = reset_hw;
    d.HwDeviceExtensionSize = sizeof(CARD);
    d.HwGetPowerState = get_power;
    d.HwSetPowerState = set_power;
    d.HwGetVideoChildDescriptor = get_child;
    d.HwLegacyResourceList = vga;
    d.HwLegacyResourceCount = sizeof vga / sizeof *vga;
    return VideoPortInitialize(context1, context2, &d, NULL);
}
