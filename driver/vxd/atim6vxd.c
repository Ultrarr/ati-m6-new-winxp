/* ATIM6.VXD - the mini-VDD of the Mobility Radeon (M6) driver.
 *
 * It finds the card on the PCI bus, maps its frame buffer and registers,
 * and hands both to the display driver through the memory of m6info.h.
 * Modes are set by the display driver with the video BIOS.
 *
 * Services are called through reference/vmdisp9x's vxd_lib.c (MIT).
 * SPDX-License-Identifier: MIT */
#include "winhack.h"
#include "vmm.h"
#include "vxd.h"
#include "vxd_lib.h"
#include "vxd_vdd.h"
#define IO_IN8
#define IO_OUT8
#define IO_IN16
#define IO_OUT16
#define IO_IN32
#define IO_OUT32
#include "io32.h"
#include "m6info.h"
#include "code32.h"

void VXD_control(void);

/* must be first in the segment */
DDB VXD_DDB = {
    NULL, DDK_VERSION, 0 /* no device ID */, 4, 0, NULL, "ATIM6VXD",
    VDD_Init_Order, (DWORD)VXD_control, 0, 0, NULL, NULL, NULL, NULL, 0,
    NULL, 'Prev', sizeof(DDB), 'Rsv1', 'Rsv2', 'Rsv3',
};

/* registers as PUSHAD leaves them */
typedef struct { DWORD edi, esi, ebp, esp, ebx, edx, ecx, eax; } REGS;

/* index and data in the block of ports: MM_INDEX and MM_DATA (every register),
 * CLOCK_CNTL_INDEX (bit 7: write) and CLOCK_CNTL_DATA */
typedef struct { BYTE index, index_len, data, data_len, no_write; } PORTPAIR;
static const PORTPAIR pairs[] = { { 0x00, 4, 0x04, 4, 0 }, { 0x08, 1, 0x0C, 4, 0x80 }, { 0 } };
#include "dosports.h"

/* M6: Mobility Radeon LY and LZ; RV100 (Radeon 7000), the same chip for the
 * desktop, which QEMU has */
static const WORD ids[] = { 0x4C59, 0x4C5A, 0x5159, 0x515A, 0 };

#define MAX_VRAM 0x4000000ul    /* more is not mapped */

static M6INFO *info;
static DWORD *table;
static DWORD table_len;
static DWORD io_bar;            /* PCI base address 1: the block of ports */

static DWORD pci(DWORD dev, DWORD reg)
{
    outpd(0xCF8, 0x80000000ul | dev << 8 | reg);
    return inpd(0xCFC);
}

static void pci_write(DWORD dev, DWORD reg, DWORD v)
{
    outpd(0xCF8, 0x80000000ul | dev << 8 | reg);
    outpd(0xCFC, v);
}

static DWORD reg(DWORD r) { return *(volatile DWORD *)(info->regs_lin + r); }

/* bus, device and function of the card, -1: none */
static DWORD find_card(void)
{
    DWORD d, id;
    int i;
    for (d = 0; d < 0x2000; d++) {
        id = pci(d, 0);
        if ((id & 0xFFFF) != 0x1002 || pci(d, 8) >> 24 != 3)
            continue;
        for (i = 0; ids[i]; i++)
            if (ids[i] == id >> 16)
                return d;
    }
    return 0xFFFFFFFFul;
}

/* one physical block for the chip's bus master; without it the driver works,
 * but slower */
static void init_bm(DWORD dev)
{
    DWORD n, phys = 0, lin;
    for (n = M6_BM_PAGES; n >= 16; n /= 2) {
        lin = _PageAllocate(2 * n + 1, PG_SYS, 0, 0, 0, 0xFFFFF, &phys, PAGEFIXED | PAGECONTIG | PAGEUSEALIGN);
        if (!lin)
            continue;
        info->bm_lin = lin;
        info->bm_phys = phys;
        info->bm_pages = n + 1;
        info->vb_pages = n;
        /* the upper half are status bits that a 1 clears */
        pci_write(dev, 4, (pci(dev, 4) & 0xFFFF) | 4);
        return;
    }
}

/* The mini-VDD loads before the chipset miniport negotiates a rate.
 * Only UpdateNonLocalHeap, later, supplies a usable mapping. */
static BOOL agp_capable(DWORD dev)
{
    DWORD cap, i;
    if (!(pci(dev, 4) & 0x100000ul))
        return FALSE;
    cap = pci(dev, 0x34) & 0xFC;
    for (i = 0; i < 48 && cap >= 0x40 && cap <= 0xF4; i++) {
        DWORD id = pci(dev, cap);
        if ((id & 255) == 2)
            return TRUE;
        cap = (id >> 8) & 0xFC;
    }
    return FALSE;
}

/* On PCI, reserve a texture-only heap on small boards. No chipset GART:
 * keep every page fixed for the lifetime of the mini-VDD. Only the page
 * table has to be contiguous. Its first page is for the ring and vertices. */
static void init_textures(DWORD dev)
{
    DWORD free, lockable = 0, n, phys = 0, lin, i;
    DWORD *pt;
    info->agp = agp_capable(dev) && agp_capable(0);
    if (info->agp || !info->bm_pages || info->vram > (8ul << 20))
        return;
    free = _GetFreePageCount(&lockable);
    if (free > lockable)
        free = lockable;
    for (n = 4096; n >= 1024; n /= 2) {
        /* A 4 MiB reservation on a 32 MiB machine stalls the surface stress test. */
        if (n > free / 3 || free - n < 8192)
            continue;
        pt = (DWORD *)_PageAllocate(1 + n / 1024, PG_SYS, 0, 0, 0, 0xFFFFF, &phys, PAGEFIXED | PAGECONTIG | PAGEUSEALIGN);
        if (!pt)
            continue;
        lin = _PageAllocate(n, PG_SYS, 0, 0, 0, 0, NULL, PAGEFIXED);
        if (lin && _CopyPageTable(lin >> 12, n, pt + 1024, 0)) {
            for (i = 0; i < n && (pt[1024 + i] & 1); i++)
                pt[1024 + i] &= 0xFFFFF000ul;
            if (i == n) {
                for (i = 0; i < 1024; i++)
                    pt[i] = info->bm_phys + 4096 * (1 + (i < info->bm_pages - 1 + info->vb_pages ? i : 0));
                info->pci_pt = phys;
                info->tex_lin = lin;
                info->tex_bytes = n << 12;
                return;
            }
        }
        if (lin)
            _PageFree((PVOID)lin, 0);
        _PageFree(pt, 0);
    }
}

static BOOL init_card(void)
{
    DWORD dev = find_card(), aux;
    if (dev == 0xFFFFFFFFul)
        return FALSE;
    info = (M6INFO *)_PageAllocate(M6_PAGES, PG_SYS, 0, 0, 0, 0, NULL, PAGEFIXED);
    if (!info)
        return FALSE;
    memset(info, 0, M6_PAGES * 4096ul);
    info->version = M6_VERSION;
    info->chip = pci(dev, 0) >> 16;
    info->fb_phys = pci(dev, 0x10) & 0xFFFFFFF0ul;
    if (pci(dev, 4) & 1)
        io_bar = pci(dev, 0x14);
    aux = pci(dev, 0x18) & 0xFFFFF000ul;
    if (!aux)
        return FALSE;
    info->regs_lin = _MapPhysToLinear(aux, M6_REGS, 0);
    if (info->regs_lin == 0xFFFFFFFFul)
        return FALSE;
    info->vram = reg(R_CONFIG_MEMSIZE) & 0x1FF00000ul;
    if (!info->vram)
        info->vram = 0x800000ul;    /* the least an M6 has */
    if (info->vram > MAX_VRAM)
        info->vram = MAX_VRAM;
    info->fb_lin = _MapPhysToLinear(info->fb_phys, info->vram, 0);
    if (info->fb_lin == 0xFFFFFFFFul)
        return FALSE;
    info->vram -= 4096;         /* for the pointer's image */
    init_bm(dev);
    init_textures(dev);
    return TRUE;
}

/* mini-VDD functions: each gets the VDD's registers and may change them;
 * returning 1 sets the carry flag ("handled") */
DWORD __stdcall register_display_driver(REGS *r)
{
    PCRS_32 c = (PCRS_32)r->ebp;
    c->Client_EAX = 0x364D5441ul;       /* "ATM6": the driver checks it */
    c->Client_ESI = (DWORD)info;
    return 1;
}

DWORD __stdcall get_chip_id(REGS *r)
{
    r->eax = info->chip;
    return 1;
}

DWORD __stdcall get_total_vram(REGS *r)
{
    r->ecx = info->vram;
    return 1;
}

/* The screen goes to a DOS program: let the engine finish. The new mode
 * loses the engine's registers. */
DWORD __stdcall pre_hires_to_vga(REGS *r)
{
    long n;
    mode_change_on(r);
    for (n = 0; n < 2000000l && ((info->ring && reg(R_CP_RB_RPTR) != info->ring_at) || reg(R_RBBM_STATUS) & RBBM_ACTIVE); n++)
        ;
    if (info->bm_pages)     /* the ring stands still until the next start */
        *(volatile DWORD *)(info->regs_lin + R_CP_CSQ_CNTL) = 0;
    info->busy = 0;
    info->ring = 0;
    info->owner = OWNER_NONE;
    info->reinit = 1;
    return 0;
}

#define ENTRY(f) void __declspec(naked) f##_entry(void) { \
    _asm { pushad } \
    _asm { push esp } \
    _asm { call f } \
    _asm { cmp eax, 1 } \
    _asm { cmc } \
    _asm { popad } \
    _asm { ret } }
ENTRY(register_display_driver)
ENTRY(get_chip_id)
ENTRY(get_total_vram)
ENTRY(pre_hires_to_vga)
ENTRY(mode_change_on)
ENTRY(mode_change_off)

static void get_dispatch_table(void)
{
    VxDCall(VDD, Get_Mini_Dispatch_Table);
    _asm mov [table], edi
    _asm mov [table_len], ecx
}

/* 1: go on, 0: no card of ours, do not load */
DWORD __stdcall device_init(void)
{
    if (info)
        return 1;
    if (!init_card())
        return 0;
    get_dispatch_table();
    if (table_len < NBR_MINI_VDD_FUNCTIONS_40)
        return 0;
    table[REGISTER_DISPLAY_DRIVER] = (DWORD)register_display_driver_entry;
    table[GET_CHIP_ID] = (DWORD)get_chip_id_entry;
    table[GET_TOTAL_VRAM_SIZE] = (DWORD)get_total_vram_entry;
    table[PRE_HIRES_TO_VGA] = (DWORD)pre_hires_to_vga_entry;
    table[PRE_VGA_TO_HIRES] = (DWORD)mode_change_on_entry;
    table[POST_HIRES_TO_VGA] = table[POST_VGA_TO_HIRES] = (DWORD)mode_change_off_entry;
    get_sys_vm();
    trap_block(io_bar);
    return 1;
}

void __declspec(naked) VXD_control(void)
{
    _asm {
        cmp eax, Device_Init
        je init
        cmp eax, Sys_Dynamic_Device_Init
        je init
        clc
        ret
    init:
        pushad
        call device_init
        cmp eax, 1              ; carry: failure
        popad
        ret
    }
}
