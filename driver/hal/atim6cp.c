/* ATIM6DD.DLL and, on Windows XP, ATIM6XP.DLL: the way to the engine. What it is to do is written as
 * packets, a header and the values of registers or vertices, into a ring in
 * the PC's memory. The chip's command processor fetches them as a bus master
 * while the CPU goes on; submit() tells it how far they go.
 *
 * The chip sees the ring through its own page table (the "PCI GART"), in a
 * range of its address space next to the video memory.
 *
 * GDI's calls in the 16-bit half write into the same ring, behind what is
 * here, and never at the same time (drv/accel.c).
 *
 * Without memory for the ring, or when a first packet does not arrive,
 * submit() takes the packets apart and writes the registers itself.
 *
 * After the MIT-licensed DRM driver of Linux 2.6.28 (radeon_cp.c), which is
 * also where the microcode comes from.
 * SPDX-License-Identifier: MIT */
#include "m6eng.h"
#include "m6ucode.h"

DWORD *out, *out_end;
DWORD card;

static int ring;                        /* 0: by the CPU */
static DWORD *base, size;               /* the ring, and its dwords */
static DWORD *sent;                     /* up to here submitted */
static DWORD by_hand[4096];             /* instead of the ring */
static int resets;                      /* since DriverInit */

/* Memory for vertices, a ring of its own in PARTS. Leaving a part writes a
 * number behind the work that reads from it; the part is free again when the
 * chip has come to the number. */
#define PARTS       4
static DWORD *vb;                       /* NULL: none */
static DWORD vb_chip, vb_part, vb_at, vb_end;   /* dwords, but the first */
static DWORD number, left[PARTS];

#define PATIENCE    2000000             /* reads of a register: a second or more */
#define GART_SIZE   0x400000            /* what one page of the table covers */

/* A locked access empties the write buffers, also those for write combining. */
#define write_out() __asm__ volatile("lock; addl $0, (%%esp)" : : : "memory", "cc")

static BOOL wait_fifo(DWORD n)
{
    for (long i = 0; i < PATIENCE; i++)
        if ((rd(R_RBBM_STATUS) & RBBM_FIFO_FREE) >= n)
            return TRUE;
    return FALSE;
}

static BOOL wait_idle(void)
{
    for (long i = 0; i < PATIENCE; i++)
        if (!(rd(R_RBBM_STATUS) & RBBM_ACTIVE))
            return TRUE;
    return FALSE;
}

static void delay(void)
{
    for (int i = 0; i < 100; i++)
        rd(R_RBBM_STATUS);
}

/* ------------------------------------------------- the command processor */

static void load_microcode(void)
{
    wr(R_CP_ME_RAM_ADDR, 0);
    for (int i = 0; i < 256; i++) {
        wr(R_CP_ME_RAM_DATAH, cp_microcode[i][1]);
        wr(R_CP_ME_RAM_DATAL, cp_microcode[i][0]);
    }
}

/* the chip's page table and the range of addresses that go through it */
static DWORD map_ring(void)
{
    DWORD *table = (DWORD *)m6->bm_lin, pages = m6->bm_pages - 1 + m6->vb_pages, end, at;
    for (DWORD i = 0; i < 1024; i++)
        table[i] = m6->bm_phys + 4096 * (1 + (i < pages ? i : 0));
    DWORD span = GART_SIZE + (m6->pci_pt ? m6->tex_bytes : 0);
    end = rd(R_MC_FB_LOCATION) | 0xFFFF;
    at = (end + GART_SIZE) & ~(GART_SIZE - 1);
    if (at < end || at + span < at)
        at = (card - span) & ~(GART_SIZE - 1);
    if (m6->agp && m6->tex_bytes && at <= m6->tex_gpu + m6->tex_bytes - 1 &&
        at + span - 1 >= m6->tex_gpu)
        at = card >= span ? (card - span) & ~(GART_SIZE - 1) : m6->tex_gpu + m6->tex_bytes;
    if (m6->pci_pt)
        m6->tex_gpu = at + GART_SIZE;
    write_out();
    wr(R_AIC_CNTL, rd(R_AIC_CNTL) & ~1u);
    wr(R_AIC_PT_BASE, m6->pci_pt ? m6->pci_pt : m6->bm_phys);
    wr(R_AIC_LO_ADDR, at);
    wr(R_AIC_HI_ADDR, at + span - 1);
    wr(R_AIC_CNTL, rd(R_AIC_CNTL) | 1);
    return at;
}

static void start_vertices(void)
{
    vb = m6->vb_pages ? (DWORD *)(m6->bm_lin + m6->bm_pages * 4096) : NULL;
    vb_part = m6->vb_pages * 1024 / PARTS;
    vb_at = 0;
    vb_end = vb_part;
    number = 0;
    for (int i = 0; i < PARTS; i++)
        left[i] = 0;
    wr(R_SCRATCH_REG1, 0);
}

static BOOL start_ring(void)
{
    DWORD cntl = RB_NO_UPDATE | 1 << 18 | 9 << 8, pages = m6->bm_pages - 1, n;

    base = (DWORD *)(m6->bm_lin + 4096);
    size = pages * 1024;
    for (n = size / 2; n >>= 1; )
        cntl++;                                 /* log2 of the quadwords */
    if (!wait_idle())
        return FALSE;
    wr(R_CP_CSQ_CNTL, 0);
    load_microcode();
    vb_chip = map_ring();
    wr(R_CP_RB_BASE, vb_chip);
    vb_chip += pages * 4096;
    wr(R_CP_RB_CNTL, cntl | RB_RPTR_WRITE);
    wr(R_CP_RB_RPTR_WR, 0);
    wr(R_CP_RB_WPTR, 0);
    wr(R_CP_RB_WPTR_DELAY, 0);
    wr(R_CP_RB_CNTL, cntl);
    delay();
    wr(R_SCRATCH_UMSK, 0);
    wr(R_BUS_CNTL, rd(R_BUS_CNTL) & ~BUS_MASTER_DIS);
    wr(R_ISYNC_CNTL, ISYNC_ENGINES);
    wr(R_CP_CSQ_CNTL, CSQ_BUS_MASTER);

    ring = 1;
    out = sent = base;
    out_end = base + size - 1;
    wr(R_SCRATCH_REG0, 0);
    put(R_SCRATCH_REG0, 0x4D36);
    submit();
    for (n = 0; n < PATIENCE; n++)
        if (rd(R_SCRATCH_REG0) == 0x4D36) {
            start_vertices();
            return TRUE;
        }
    return FALSE;
}

static void reset_blocks(void)
{
    DWORD index = rd(R_CLOCK_CNTL_INDEX), r = rd(R_RBBM_SOFT_RESET) & ~RESET_ENGINE, clocks;

    wr(R_CP_CSQ_CNTL, 0);
    wr(R_CLOCK_CNTL_INDEX, PLL_MCLK_CNTL);
    clocks = rd(R_CLOCK_CNTL_DATA);
    wr(R_CLOCK_CNTL_INDEX, PLL_MCLK_CNTL | PLL_WRITE);
    wr(R_CLOCK_CNTL_DATA, clocks | MCLK_FORCE_ON);
    wr(R_RBBM_SOFT_RESET, r | RESET_ENGINE);
    rd(R_RBBM_SOFT_RESET);
    wr(R_RBBM_SOFT_RESET, r);
    rd(R_RBBM_SOFT_RESET);
    wr(R_CLOCK_CNTL_DATA, clocks);
    wr(R_CLOCK_CNTL_INDEX, index);
}

/* ---------------------------------------------------------------- engine */

/* After a mode set, which the video BIOS does, the registers can hold
 * anything, and the command processor may be off. */
void engine_init(void)
{
    for (long n = 0; n < PATIENCE && m6->ring && rd(R_CP_RB_RPTR) != m6->ring_at; n++)
        ;
    m6->reinit = 0;
    m6->ring = 0;
    ring = 0;
    vb = NULL;
    card = (rd(R_MC_FB_LOCATION) & 0xFFFF) << 16;
    wr(R_SURFACE_CNTL, SURF_TRANSL_DIS);
    if (m6->agp && m6->tex_bytes) {
        /* Keep the AGP command negotiated by the OS. The chipset and
         * Radeon use the same bus addresses in this window. */
        wr(R_AGP_BASE, m6->tex_gpu);
        wr(R_MC_AGP_LOCATION, ((m6->tex_gpu + m6->tex_bytes - 1) & 0xFFFF0000u) | (m6->tex_gpu >> 16));
    } else {
        wr(R_MC_AGP_LOCATION, 0xFFFFFFC0);
        if (!m6->agp)
            wr(R_AGP_COMMAND, 0);
    }
    if (m6->bm_pages && resets < 3 && !start_ring()) {
        resets = 3;                     /* never again */
        ring = 0;
        reset_blocks();
    }
    if (!ring) {
        base = out = sent = by_hand;
        out_end = by_hand + sizeof by_hand / sizeof *by_hand;
    }
    need(8);
    put(R_RB3D_CNTL, 0);
    put(R_DP_WRITE_MASK, 0xFFFFFFFF);
    put(R_DEFAULT_SC_BOTTOM_RIGHT, 0x1FFF1FFF);
    put(R_SC_TOP_LEFT, 0);
    put(R_SC_BOTTOM_RIGHT, 0x1FFF1FFF);
    put(R_CLR_CMP_CNTL, 0);
    put(R_CLR_CMP_MASK, 0xFFFFFFFF);
    registers_lost();
    m6->ring = ring ? size : 0;
    m6->owner = OWNER_HAL;
    submit();
}

void take_engine(void)
{
    if (m6->reinit)
        engine_init();
    else if (m6->owner != OWNER_HAL) {
        if (ring) {
            out = sent = base + m6->ring_at;
            out_end = out;              /* make_room() finds out */
        }
        in_3d = 0;                      /* the 2D engine drew the last */
        m6->owner = OWNER_HAL;
    }
}

/* It stood still for longer than any work takes: start it again, and the
 * third time without the ring. */
static void lockup(void)
{
    resets++;
    m6->ring = 0;                       /* nothing to wait for */
    reset_blocks();
    engine_init();
}

static void replay(void)
{
    const DWORD *p = sent;
    while (p < out) {
        DWORD h = *p++, n = (h >> 16 & 0x3FFF) + 1, r = (h & 0x1FFF) * 4;
        if (h >> 30 == 3 && (h >> 8 & 0xFF) == HOSTDATA_BLT) {
            static const WORD to[8] = { R_DP_GUI_MASTER_CNTL, R_DST_PITCH_OFFSET, R_SC_TOP_LEFT, R_SC_BOTTOM_RIGHT,
                                        R_DP_SRC_FRGD_CLR, R_DP_SRC_BKGD_CLR, R_DST_Y_X, R_DST_HEIGHT_WIDTH };
            if (!wait_fifo(8))
                return;
            for (int i = 0; i < 8; i++)
                wr(to[i], p[i]);
            p += 9;
            n -= 9;
            for (DWORD i = 0; i < n; i++) {
                if (!(i & 7) && !wait_fifo(8))
                    return;
                wr(i == n - 1 ? R_HOST_DATA_LAST : R_HOST_DATA0 + (i & 7) * 4, *p++);
            }
            continue;
        }
        if (h >> 30 == 3) {             /* DRAW_IMMD */
            if (!wait_fifo(2))
                return;
            wr(R_SE_VTX_FMT, p[0]);
            wr(R_SE_VF_CNTL, p[1]);
            p += 2;
            n -= 2;
            r = R_SE_PORT_DATA0;
        }
        while (n) {
            DWORD now = n < 16 ? n : 16;
            if (!wait_fifo(now))
                return;                 /* engine_wait() will notice */
            for (n -= now; now; now--) {
                wr(r, *p++);
                if (h >> 30 != 3)
                    r += 4;
            }
        }
    }
}

void submit(void)
{
    if (out == sent)
        return;
    if (ring) {
        write_out();
        wr(R_CP_RB_WPTR, (DWORD)(out - base));
        sent = out;
        m6->ring_at = (DWORD)(out - base);
    } else {
        replay();
        out = sent;
    }
    m6->busy = 1;
}

/* for room_for(): the end of the ring is near, or work the chip has not
 * fetched */
void make_room(int dwords)
{
    submit();
    if (!ring)
        return;
    for (long i = 0; i < PATIENCE; i++) {
        DWORD head = rd(R_CP_RB_RPTR), at = (DWORD)(out - base), n = (DWORD)dwords;
        if (head > at) {
            if (at + n < head) {
                out_end = base + head - 1;
                return;
            }
        } else if (at + n < size) {
            out_end = base + size - 1;
            return;
        } else if (head == at || head > n) {
            /* on from the start */
            while (at < size)
                base[at++] = 2u << 30;
            out = base;
            submit();
        }
    }
    lockup();
}

/* What is in the vertex memory is read by packets that are written before the
 * next call. */
DWORD *vertex_room(DWORD dwords, DWORD *chip)
{
    DWORD *p;

    if (!ring || !vb || dwords > vb_part)
        return NULL;
    if (vb_at + dwords > vb_end) {
        const DWORD now = vb_end / vb_part - 1, next = (now + 1) % PARTS;
        long i;
        need(1);
        put(R_SCRATCH_REG1, ++number);
        left[now] = number;
        if ((int)(rd(R_SCRATCH_REG1) - left[next]) < 0) {
            submit();
            for (i = 0; (int)(rd(R_SCRATCH_REG1) - left[next]) < 0; i++)
                if (i > PATIENCE) {
                    lockup();
                    return NULL;
                }
        }
        vb_at = next * vb_part;
        vb_end = vb_at + vb_part;
    }
    p = vb + vb_at;
    *chip = vb_chip + vb_at * 4;
    vb_at += dwords;
    return p;
}

/* may a blit go in without a long wait? */
BOOL has_room(void)
{
    DWORD at;
    if (!ring)
        return (rd(R_RBBM_STATUS) & RBBM_FIFO_FREE) >= 16;
    at = m6->ring_at;
    return ((at - rd(R_CP_RB_RPTR)) & (size - 1)) < size / 2;
}

/* what the engine has drawn may still be in its caches */
static void flush(void)
{
    DWORD path = rd(R_HOST_PATH_CNTL);
    wr(R_RB3D_DSTCACHE_CTLSTAT, DC_FLUSH_ALL);
    wr(R_RB3D_ZCACHE_CTLSTAT, ZC_FLUSH_ALL);
    for (long n = 0; n < PATIENCE && rd(R_RB3D_DSTCACHE_CTLSTAT) & DC_BUSY; n++)
        ;
    wr(R_HOST_PATH_CNTL, path | HDP_INVALIDATE);
    wr(R_HOST_PATH_CNTL, path);
    m6->busy = 0;
}

BOOL engine_busy(void)
{
    if (!m6->busy)
        return FALSE;
    if (!m6->reinit) {
        if ((ring && rd(R_CP_RB_RPTR) != m6->ring_at) || rd(R_RBBM_STATUS) & RBBM_ACTIVE)
            return TRUE;
        flush();
    }
    m6->busy = 0;
    return FALSE;
}

void engine_wait(void)
{
    for (long n = 0; engine_busy(); n++)
        if (n > PATIENCE) {
            lockup();
            return;
        }
}
