/*
 * Test model of parts of the Radeon R100/RV100 that QEMU's ati-vga leaves
 * out: page flips and the vertical blank, the 2D engine's source colour key.
 *
 * Written for the driver tests of ati-m6-new-winxp from the register names
 * and use in the MIT-licensed DRM, X.org and Mesa drivers. It is not checked
 * against a real chip: a driver that works here has only been shown to say
 * what its author means.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "ati_int.h"
#include "ati_regs.h"

#define FRAME_NS (NANOSECONDS_PER_SECOND / 60)
#define BLANK_NS (FRAME_NS / 20)

#define CRTC_STATUS     0x005c
#define OFFSET_LOCK     BIT(31)
#define OFFSET_WAITS    BIT(30)

/* ----------------------------------------------- flips, vertical blank */

/* the frame that is shown now, and how far it is; blanks are at the end */
static int64_t frame_now(int64_t *in)
{
    int64_t t = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    *in = t % FRAME_NS;
    return t / FRAME_NS + (*in >= FRAME_NS - BLANK_NS);
}

static void set_start(ATIVGAState *s, uint32_t offs)
{
    uint32_t pitch = s->vga.vbe_line_offset;
    int bypp = DIV_ROUND_UP(s->vga.vbe_regs[VBE_DISPI_INDEX_BPP], 8);

    if (!(s->vga.vbe_regs[VBE_DISPI_INDEX_ENABLE] & VBE_DISPI_ENABLED) ||
        !pitch || !bypp || offs >= s->vga.vram_size) {
        return;
    }
    s->vga.vbe_regs[VBE_DISPI_INDEX_X_OFFSET] = offs % pitch / bypp;
    s->vga.vbe_regs[VBE_DISPI_INDEX_Y_OFFSET] = offs / pitch;
    s->vga.vbe_start_addr = offs / 4;
}

/* a waiting offset goes on the screen in the blank */
static void flip_done(ATIVGAState *s)
{
    int64_t in, frame = frame_now(&in);
    if (s->flip_waits && !(s->regs.crtc_offset & OFFSET_LOCK) &&
        frame > s->flip_frame) {
        s->flip_waits = false;
        set_start(s, s->regs.crtc_offset & 0x07ffffff);
    }
}

static void flip_timer(void *opaque)
{
    ATIVGAState *s = opaque;
    int64_t in;

    flip_done(s);
    if (s->flip_waits) {
        frame_now(&in);
        timer_mod(&s->flip_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (in < FRAME_NS - BLANK_NS ? FRAME_NS - BLANK_NS - in
                                            : 2 * FRAME_NS - BLANK_NS - in));
    }
}

/* ------------------------------------------------- the 2D colour key */

/* true: the blit is done here */
bool ati_r100_blt(ATIVGAState *s, int bpp, uint8_t *dst, unsigned dst_x,
                  unsigned dst_y, int dst_stride, const uint8_t *src,
                  unsigned src_x, unsigned src_y, int src_stride)
{
    uint32_t cntl = s->r100[CLR_CMP_CNTL / 4], key, mask;
    unsigned x, y, by = bpp / 8, w = s->regs.dst_width, h = s->regs.dst_height;
    bool l2r = s->regs.dp_cntl & 1, t2b = s->regs.dp_cntl & 2;

    if (s->dev_id != PCI_DEVICE_ID_ATI_RADEON_QY ||
        s->regs.dp_gui_master_cntl & GMC_DST_CLR_CMP_FCN_CLEAR ||
        !(cntl & 7)) {
        return false;
    }
    if (cntl != (4 | 1 << 24)) {
        qemu_log_mask(LOG_UNIMP, "r100: CLR_CMP_CNTL %08x\n", cntl);
        return false;
    }
    mask = s->r100[CLR_CMP_MASK / 4];
    key = s->r100[CLR_CMP_CLR_SRC / 4] & mask;
    if (by < 4) {
        mask &= (1u << bpp) - 1;
        key &= mask;
    }
    for (y = 0; y < h; y++) {
        unsigned r = t2b ? y : h - 1 - y;
        for (x = 0; x < w; x++) {
            unsigned c = l2r ? x : w - 1 - x;
            const uint8_t *p = src + (src_y + r) * src_stride + (src_x + c) * by;
            uint32_t v = by == 1 ? *p : by == 2 ? lduw_le_p(p) : ldl_le_p(p);
            if ((v & mask) != key) {
                memcpy(dst + (dst_y + r) * dst_stride + (dst_x + c) * by, p, by);
            }
        }
    }
    return true;
}

/* ---------------------------------------------------------- registers */

/* true: handled here alone */
bool ati_r100_read(ATIVGAState *s, hwaddr addr, uint64_t *val)
{
    int64_t in;

    switch (addr) {
    case CRTC_STATUS:
        frame_now(&in);
        *val = in >= FRAME_NS - BLANK_NS;
        return true;
    case CRTC_OFFSET:
        flip_done(s);
        *val = (s->regs.crtc_offset & ~OFFSET_WAITS) |
               (s->flip_waits ? OFFSET_WAITS : 0);
        return true;
    case CLR_CMP_CNTL ... CLR_CMP_MASK:
        *val = s->r100[addr / 4];
        return true;
    }
    return false;
}

bool ati_r100_write(ATIVGAState *s, hwaddr addr, uint32_t data)
{
    int64_t in;

    s->r100[addr / 4] = data;
    if (addr == CRTC_OFFSET &&
        s->vga.vbe_regs[VBE_DISPI_INDEX_ENABLE] & VBE_DISPI_ENABLED) {
        if (!s->flip_waits) {
            s->flip_waits = true;
            s->flip_frame = frame_now(&in);
        }
        s->regs.crtc_offset = data & 0x87ffffff;
        flip_timer(s);
        return true;
    }
    return addr >= CLR_CMP_CNTL && addr <= CLR_CMP_MASK;
}

void ati_r100_init(ATIVGAState *s)
{
    timer_init_ns(&s->flip_timer, QEMU_CLOCK_VIRTUAL, flip_timer, s);
}

void ati_r100_reset(ATIVGAState *s)
{
    timer_del(&s->flip_timer);
    s->flip_waits = false;
    memset(s->r100, 0, sizeof(s->r100));
}
