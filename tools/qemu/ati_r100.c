/*
 * Test model of parts of the Radeon R100/RV100 that QEMU's ati-vga leaves
 * out: page flips and the vertical blank, the 2D engine's source colour key,
 * brushes of 8 x 8 bits, all raster operations, pixels that the CPU sends,
 * the pointer with four bytes a pixel,
 * the command processor with the PCI GART, and the 3D engine.
 *
 * R100_NOCP in the environment: the command processor never starts.
 * R100_NODRAW: triangles take no time, to measure the driver alone.
 *
 * Written for the driver tests of ati-m6-new-winxp from the register names
 * and use in the MIT-licensed DRM, X.org and Mesa drivers. It is not checked
 * against a real chip: a driver that works here has only been shown to say
 * what its author means.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <math.h>
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/pci/pci_device.h"
#include "ati_int.h"
#include "ui/console.h"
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

/* Blits with a brush of 8 x 8 bits or a raster operation that ati_2d.c does
 * not have. The pattern starts at the destination's corner; the leftmost
 * pixel is bit 0 with GMC_BYTE_LSB_TO_MSB, else bit 7. */
bool ati_r100_2d(ATIVGAState *s, int bpp, uint8_t *dst, unsigned dst_x,
                 unsigned dst_y, int dst_stride)
{
    uint32_t cntl = s->r100[0x146c / 4], brush = cntl >> 4 & 15;
    unsigned rop = s->regs.dp_mix >> 16 & 0xff;
    unsigned x, y, by = bpp / 8, w = s->regs.dst_width, h = s->regs.dst_height;
    bool l2r = s->regs.dp_cntl & 1, t2b = s->regs.dp_cntl & 2;
    bool reads = (rop >> 2 ^ rop) & 0x33, paints = (rop >> 4 ^ rop) & 0x0f;
    unsigned src_x = l2r ? s->regs.src_x : s->regs.src_x + 1 - w;
    unsigned src_y = t2b ? s->regs.src_y : s->regs.src_y + 1 - h;
    const uint8_t *src = s->vga.vram_ptr + s->regs.src_offset;
    uint32_t origin = s->r100[0x1474 / 4];

    if (s->dev_id != PCI_DEVICE_ID_ATI_RADEON_QY || rop == 0xcc ||
        (rop == 0xf0 && brush == 13)) {
        return false;
    }
    if ((paints && brush != 13 && brush != 0) || (reads && (cntl >> 24 & 7) != 2) ||
        !(cntl & GMC_DST_CLR_CMP_FCN_CLEAR) || (cntl & 3) != 3) {
        qemu_log_mask(LOG_UNIMP, "r100: 2D blit %08x\n", cntl);
        return true;
    }
    if (reads && (src_x > 0x3fff || src_y > 0x3fff ||
                  (uint64_t)s->regs.src_offset + (src_y + h - 1) * s->regs.src_pitch +
                  (src_x + w) * by > s->vga.vram_size)) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: source outside vram\n");
        return true;
    }
    for (y = 0; y < h; y++) {
        unsigned r = t2b ? y : h - 1 - y;
        for (x = 0; x < w; x++) {
            unsigned c = l2r ? x : w - 1 - x, i, px, py;
            uint8_t *d = dst + (dst_y + r) * dst_stride + (dst_x + c) * by;
            uint32_t D = by == 1 ? *d : by == 2 ? lduw_le_p(d) : ldl_le_p(d);
            uint32_t S = 0, P = s->regs.dp_brush_frgd_clr, v = 0;

            if (reads) {
                const uint8_t *p = src + (src_y + r) * s->regs.src_pitch + (src_x + c) * by;
                S = by == 1 ? *p : by == 2 ? lduw_le_p(p) : ldl_le_p(p);
            }
            if (brush == 0) {
                px = (dst_x + c + origin) & 7;
                py = (dst_y + r + (origin >> 8)) & 7;
                i = s->r100[(0x1480 + (py & 4)) / 4] >> (py & 3) * 8 & 0xff;
                if (!(i >> (cntl & 1 << 14 ? px : 7 - px) & 1)) {
                    P = s->regs.dp_brush_bkgd_clr;
                }
            }
            for (i = 0; i < 8; i++) {
                if (rop >> i & 1) {
                    v |= (i & 4 ? P : ~P) & (i & 2 ? S : ~S) & (i & 1 ? D : ~D);
                }
            }
            memcpy(d, &(uint32_t){ cpu_to_le32(v) }, by);
        }
    }
    return true;
}

/* ------------------------------------------ 2D: pixels from the CPU */

#define REG(r) (s->r100[(r) / 4])

/* a pixel of the brush */
static uint32_t brush_at(ATIVGAState *s, uint32_t cntl, unsigned x, unsigned y)
{
    uint8_t row;

    if ((cntl >> 4 & 15) != 0) {
        return s->regs.dp_brush_frgd_clr;
    }
    row = REG(0x1480 + (y & 4)) >> (y & 3) * 8;
    return row >> (cntl & 1 << 14 ? x & 7 : 7 - (x & 7)) & 1 ?
           s->regs.dp_brush_frgd_clr : s->regs.dp_brush_bkgd_clr;
}

static void host_pixel(ATIVGAState *s, uint32_t S)
{
    uint32_t cntl = REG(0x146c), tl = REG(0x16ec), br = REG(0x16f0);
    int by = (cntl >> 8 & 15) == 2 ? 1 : (cntl >> 8 & 15) == 4 ? 2 : 4;
    int x = s->regs.dst_x + s->host_x, y = s->regs.dst_y + s->host_y, i;
    uint8_t *d = s->vga.vram_ptr + s->regs.dst_offset +
                 (uint64_t)y * s->regs.dst_pitch + x * by;
    uint8_t rop = cntl >> 16;
    uint32_t D, P, v = 0;

    if (++s->host_x == s->regs.dst_width) {
        s->host_x = 0;
        s->host_y++;
    }
    /* the clip's right and lower edge are outside */
    if (cntl & 8 && (x < (tl & 0x3fff) || y < (tl >> 16 & 0x3fff) ||
                     x >= (br & 0x3fff) || y >= (br >> 16 & 0x3fff))) {
        return;
    }
    if (d + by > s->vga.vram_ptr + s->vga.vram_size) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: host data outside vram\n");
        return;
    }
    D = by == 1 ? *d : by == 2 ? lduw_le_p(d) : ldl_le_p(d);
    P = brush_at(s, cntl, x, y);
    for (i = 0; i < 8; i++) {
        if (rop >> i & 1) {
            v |= (i & 4 ? P : ~P) & (i & 2 ? S : ~S) & (i & 1 ? D : ~D);
        }
    }
    memcpy(d, &(uint32_t){ cpu_to_le32(v) }, by);
}

static void host_begin(ATIVGAState *s, uint32_t height_width)
{
    uint32_t cntl = REG(0x146c), brush = cntl >> 4 & 15;

    s->regs.dst_width = height_width & 0x3fff;
    s->regs.dst_height = height_width >> 16 & 0x3fff;
    s->host_x = s->host_y = 0;
    s->host_on = s->regs.dst_width && s->regs.dst_height;
    if ((cntl & 3) != 3 || (s->regs.dp_cntl & 3) != 3 ||
        (brush != 0 && brush != 13 && brush != 15) || REG(0x1474)) {
        qemu_log_mask(LOG_UNIMP, "r100: host blit %08x\n", cntl);
        s->host_on = false;
    }
}

/* Each row begins with a new dword; what is left of the last one is lost. */
static void host_data(ATIVGAState *s, uint32_t data)
{
    uint32_t cntl = REG(0x146c), row = s->host_y;
    int i, n, bits;

    if (!s->host_on) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: host data without a blit\n");
        return;
    }
    switch (cntl >> 12 & 3) {
    case 0:
    case 1:
        for (i = 0; i < 32 && s->host_y == row; i++) {
            /* bytes from the low one on, their bits as bit 14 says */
            int bit = cntl & 1 << 14 ? i : i ^ 7;
            if (data >> bit & 1) {
                host_pixel(s, REG(0x15d8));
            } else if (cntl >> 12 & 1) {
                uint32_t tl = REG(0x16ec);
                REG(0x16ec) = 0x3fff3fff;       /* clear: nothing is drawn */
                REG(0x146c) |= 8;
                host_pixel(s, 0);
                REG(0x16ec) = tl;
                REG(0x146c) = cntl;
            } else {
                host_pixel(s, REG(0x15dc));
            }
        }
        break;
    case 3:
        bits = (cntl >> 8 & 15) == 2 ? 8 : (cntl >> 8 & 15) == 4 ? 16 : 32;
        n = 32 / bits;
        for (i = 0; i < n && s->host_y == row; i++) {
            host_pixel(s, bits == 32 ? data : data >> i * bits & ((1u << bits) - 1));
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "r100: host blit %08x\n", cntl);
    }
    if (s->host_y >= s->regs.dst_height) {
        s->host_on = false;
        memory_region_set_dirty(&s->vga.vram, 0, s->vga.vram_size);
    }
}

/* the packet: the same registers at once, then the pixels */
static void host_packet(ATIVGAState *s, const uint32_t *d, uint32_t n)
{
    static const uint16_t to[8] = { 0x146c, 0x142c, 0x16ec, 0x16f0,
                                    0x15d8, 0x15dc, 0x1438, 0x143c };
    uint32_t i;

    if (n < 9 || d[8] != n - 9) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: host packet of %u\n", n);
        return;
    }
    for (i = 0; i < 8; i++) {
        ati_r100_mmio(s, to[i], d[i]);
    }
    for (i = 9; i < n; i++) {
        host_data(s, d[i]);
    }
    if (s->host_on) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: host packet is short\n");
        s->host_on = false;
    }
}

/* --------------------------------------------------- the coloured pointer */

/* a line of the screen, 32 bits a pixel; the pointer's colours are already
 * multiplied by its alpha. FALSE: it is a black and white one. */
bool ati_r100_cursor(ATIVGAState *s, uint32_t *line, int y)
{
    int x0 = s->regs.cur_hv_pos >> 16 & 0x3fff, y0 = s->regs.cur_hv_pos & 0xffff;
    int cut_x = s->regs.cur_hv_offs >> 16 & 63, cut_y = s->regs.cur_hv_offs & 63;
    int w = ((s->regs.crtc_h_total_disp >> 16) + 1) * 8, i, k;
    /* CUR_OFFSET is already past the lines above the screen */
    uint32_t at = (s->regs.cur_offset & 0x07fffff0) + (y - y0) * 256;

    if (s->dev_id != PCI_DEVICE_ID_ATI_RADEON_QY ||
        (s->regs.crtc_gen_cntl >> 20 & 7) != 2) {
        return false;
    }
    if (y < y0 || y >= y0 + 64 - cut_y || at + 256 > s->vga.vram_size) {
        return true;
    }
    for (i = cut_x; i < 64 && x0 + i - cut_x < w; i++) {
        uint32_t p = ldl_le_p(s->vga.vram_ptr + at + i * 4), a = 255 - (p >> 24);
        uint32_t *d = &line[x0 + i - cut_x], v = 0;
        for (k = 0; k < 24; k += 8) {
            v |= MIN((p >> k & 255) + ((*d >> k & 255) * a + 127) / 255, 255) << k;
        }
        *d = v | 0xff000000;
    }
    return true;
}

/* ------------------------------------------------------- the chip's memory */

#define MC_FB_LOCATION  0x0148
#define AIC_CNTL        0x01d0
#define AIC_PT_BASE     0x01d8
#define AIC_LO_ADDR     0x01dc
#define AIC_HI_ADDR     0x01e0
#define BUS_CNTL        0x0030

#define FB_BASE         0xd0000000u     /* where the BIOS put it */

/* video memory at an address of the chip; NULL: not all of it is there */
static uint8_t *video(ATIVGAState *s, uint32_t addr, uint32_t len)
{
    uint32_t ofs = addr - FB_BASE;
    return ofs < s->vga.vram_size && len <= s->vga.vram_size - ofs
           ? s->vga.vram_ptr + ofs : NULL;
}

static uint32_t mc_read(ATIVGAState *s, uint32_t addr)
{
    uint32_t v = 0;
    uint8_t *p = video(s, addr, 4);

    if (p) {
        return ldl_le_p(p);
    }
    if (REG(BUS_CNTL) & BIT(6)) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: bus master is off\n");
        return 0;
    }
    if (REG(AIC_CNTL) & 1 && addr >= REG(AIC_LO_ADDR) &&
        addr <= REG(AIC_HI_ADDR)) {
        pci_dma_read(&s->dev, REG(AIC_PT_BASE) +
                     ((addr - REG(AIC_LO_ADDR)) >> 12) * 4, &v, 4);
        addr = (le32_to_cpu(v) & ~0xfffu) | (addr & 0xfff);
    }
    pci_dma_read(&s->dev, addr, &v, 4);
    return le32_to_cpu(v);
}

static double as_float(uint32_t v)
{
    float f;
    memcpy(&f, &v, 4);
    return f;
}

/* ----------------------------------------------------------- 3D: state */

#define PP_MISC         0x1c14
#define PP_FOG_COLOR    0x1c18
#define RB3D_BLENDCNTL  0x1c20
#define RB3D_DEPTHOFFSET 0x1c24
#define RB3D_DEPTHPITCH 0x1c28
#define RB3D_ZSTENCILCNTL 0x1c2c
#define PP_CNTL         0x1c38
#define RB3D_CNTL       0x1c3c
#define RB3D_COLOROFFSET 0x1c40
#define RE_WIDTH_HEIGHT 0x1c44
#define RB3D_COLORPITCH 0x1c48
#define SE_CNTL         0x1c4c
#define SE_COORD_FMT    0x1c50
#define PP_TX(n, r)     (0x1c54 + (n) * 0x18 + (r) * 4)
enum { TXFILTER, TXFORMAT, TXOFFSET, TXCBLEND, TXABLEND, TFACTOR };
#define PP_BORDER_COLOR(n) (0x1d40 + (n) * 4)
#define PP_TEX_SIZE(n) (0x1d04 + (n) * 8)      /* then the pitch */
#define PP_TEX_PITCH(n) (PP_TEX_SIZE(n) + 4)
#define PP_CUBIC_FACES(n) (0x1d24 + (n) * 4)
#define SE_W_SCALE      0x1dbc  /* in no header; see bump() for the source */
#define PP_ROT_MATRIX_0 0x1d58
#define PP_ROT_MATRIX_1 0x1d5c
#define PP_CUBIC_OFFSET(n) ((n) ? 0x1dec + (n) * 0x14 : 0x1dd0)
#define SE_ZBIAS_FACTOR 0x1db0
#define SE_ZBIAS_CONSTANT 0x1db4
#define SE_LINE_WIDTH   0x1db8
#define RB3D_STENCILREFMASK 0x1d7c
#define RB3D_ROPCNTL    0x1d80
#define RB3D_PLANEMASK  0x1d84
#define SE_CNTL_STATUS  0x2140
#define SE_VTX_FMT      0x2080
#define SE_VF_CNTL      0x2084
#define SE_PORT_DATA0   0x2000
#define RE_TOP_LEFT     0x26c0

typedef struct {
    double x, y, z, w;          /* w: 1/w */
    double c[4], f[4];          /* diffuse and specular, B G R A, 0..255 */
    double st[3][3];            /* the third: a divisor, or of a direction */
} Vertex;

typedef struct {
    int w, h, bpp, format, levels;
    const uint8_t *level[12];
    int pitch[12];
    const uint8_t *face[6];     /* of a cube map */
} Texture;

typedef struct {
    ATIVGAState *s;
    uint8_t *color, *depth;
    int cpitch, zpitch, cbytes, zbytes, cformat;
    uint32_t climit, zlimit;
    int x0, y0, x1, y1;
    Texture tex[3];
} Target;

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int log2i(int n)
{
    int l = 0;
    while (n >>= 1) {
        l++;
    }
    return l;
}

static bool is_dxt(const Texture *t)
{
    return t->format >= 12 && t->format < 16;
}

/* a chain of levels, each row padded to 32 bytes */
static bool get_texture(ATIVGAState *s, int n, Texture *t)
{
    static const uint8_t bits[32] = { 8, 16, 8, 16, 16, 16, 32, 32, 8,
                                      0, 16, 16, 4, 0, 8, 8, 0, 0, 16 };
    uint32_t f = REG(PP_TX(n, TXFORMAT)), ofs = REG(PP_TX(n, TXOFFSET));
    int i, rows;

    t->format = f & 31;
    t->w = 1 << (f >> 8 & 15);
    t->h = 1 << (f >> 12 & 15);
    t->bpp = bits[t->format];
    if (!t->bpp || t->w > 2048 || t->h > 2048) {
        qemu_log_mask(LOG_UNIMP, "r100: texture format %08x\n", f);
        return false;
    }
    if ((t->format == 10 || t->format == 11) &&
        (n || !(REG(PP_TX(n, TXFILTER)) & BIT(20)))) {
        qemu_log_mask(LOG_UNIMP, "r100: YUV texture in unit %d, filter %08x\n",
                      n, REG(PP_TX(n, TXFILTER)));
        return false;
    }
    if (ofs & 31) {
        qemu_log_mask(LOG_UNIMP, "r100: texture offset %08x\n", ofs);
    }
    ofs &= ~31u;
    t->levels = (REG(PP_TX(n, TXFILTER)) >> 16 & 15) + 1;
    if (t->levels > log2i(MAX(t->w, t->h)) + 1) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: %d levels at %dx%d\n",
                      t->levels, t->w, t->h);
        t->levels = 1;
    }
    if (f & BIT(7)) {                   /* not powers of two */
        uint32_t size = REG(PP_TEX_SIZE(n)), filter = REG(PP_TX(n, TXFILTER));
        t->w = (size & 0x7ff) + 1;
        t->h = (size >> 16 & 0x7ff) + 1;
        t->pitch[0] = REG(PP_TEX_PITCH(n)) + 32;
        t->level[0] = video(s, ofs, t->pitch[0] * t->h);
        if (is_dxt(t) || t->levels > 1 || (filter >> 23 & 7) != 2 ||
            (filter >> 27 & 7) != 2 || f & BIT(30) || t->pitch[0] & 31 ||
            t->pitch[0] < t->w * t->bpp / 8 || !t->level[0]) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "r100: texture of %dx%d, pitch %d, format %08x, "
                          "filter %08x\n", t->w, t->h, t->pitch[0], f, filter);
            return false;
        }
        memset(t->face, 0, sizeof(t->face));
        return true;
    }
    for (i = 0; i < t->levels; i++) {
        int w = MAX(t->w >> i, 1), h = MAX(t->h >> i, 1);
        bool dxt = is_dxt(t);
        t->pitch[i] = dxt ? (w + 3) / 4 * (t->bpp == 4 ? 8 : 16)
                          : w * t->bpp / 8;
        t->pitch[i] = (t->pitch[i] + 31) & ~31;
        rows = dxt ? (h + 3) / 4 : h;
        t->level[i] = video(s, ofs, t->pitch[i] * rows);
        if (!t->level[i]) {
            qemu_log_mask(LOG_GUEST_ERROR, "r100: texture at %08x\n", ofs);
            return false;
        }
        ofs += t->pitch[i] * rows;
    }
    memset(t->face, 0, sizeof(t->face));
    if (f & BIT(30)) {                  /* +X -X +Y -Y +Z, and -Z in TXOFFSET */
        uint32_t size = f >> 8 & 15;
        rows = is_dxt(t) ? (t->h + 3) / 4 : t->h;
        if (t->w != t->h || t->levels > 1 || (f >> 16 & 255) != size * 0x11 ||
            REG(PP_CUBIC_FACES(n)) != size * 0x11111111u ||
            REG(PP_TX(n, TXFILTER)) >> 1 & 14 || REG(PP_MISC) & BIT(24)) {
            qemu_log_mask(LOG_GUEST_ERROR, "r100: cube map %08x %08x %08x\n",
                          f, REG(PP_CUBIC_FACES(n)), REG(PP_TX(n, TXFILTER)));
            return false;
        }
        t->face[5] = t->level[0];
        for (i = 0; i < 5; i++) {
            ofs = REG(PP_CUBIC_OFFSET(n) + 4 * i);
            t->face[i] = ofs & 31 ? NULL : video(s, ofs, t->pitch[0] * rows);
            if (!t->face[i]) {
                qemu_log_mask(LOG_GUEST_ERROR, "r100: face at %08x\n", ofs);
                return false;
            }
        }
    }
    return true;
}

/* The face that a direction hits, and where: Direct3D's table (OpenGL's is
 * the same). */
static void to_face(Texture *t, double *st)
{
    double x = st[0], y = st[1], z = st[2];
    double ax = fabs(x), ay = fabs(y), az = fabs(z), m, u, v;
    int face;

    if (ax >= ay && ax >= az) {
        face = x < 0;
        m = ax;
        u = x < 0 ? z : -z;
        v = -y;
    } else if (ay >= az) {
        face = 2 + (y < 0);
        m = ay;
        u = x;
        v = y < 0 ? -z : z;
    } else {
        face = 4 + (z < 0);
        m = az;
        u = z < 0 ? -x : x;
        v = -y;
    }
    t->level[0] = t->face[face];
    st[0] = m ? (u / m + 1) / 2 : 0;
    st[1] = m ? (v / m + 1) / 2 : 0;
}

static double wide(uint32_t v, int bits)
{
    return v * 255.0 / ((1 << bits) - 1);
}

static void unpack565(uint32_t v, double *c)
{
    c[0] = wide(v & 31, 5);
    c[1] = wide(v >> 5 & 63, 6);
    c[2] = wide(v >> 11 & 31, 5);
    c[3] = 255;
}

/* one texel as B G R A; raw: its bits */
static void texel(const Texture *t, int l, int x, int y, double *c,
                  uint32_t *raw)
{
    const uint8_t *p = t->level[l];
    uint32_t v;
    int i;

    if (is_dxt(t)) {                    /* DXT1, DXT2/3, DXT4/5 */
        int size = t->bpp == 4 ? 8 : 16, k;
        uint32_t c0, c1;
        double e[4][4];
        p += y / 4 * t->pitch[l] + x / 4 * size;
        k = (y & 3) * 4 + (x & 3);
        const uint8_t *q = p + size - 8;
        c0 = lduw_le_p(q);
        c1 = lduw_le_p(q + 2);
        unpack565(c0, e[0]);
        unpack565(c1, e[1]);
        for (i = 0; i < 3; i++) {
            bool four = size == 16 || c0 > c1;
            e[2][i] = four ? (2 * e[0][i] + e[1][i]) / 3
                           : (e[0][i] + e[1][i]) / 2;
            e[3][i] = four ? (e[0][i] + 2 * e[1][i]) / 3 : 0;
        }
        e[2][3] = 255;
        e[3][3] = size == 16 || c0 > c1 ? 255 : 0;
        i = ldl_le_p(q + 4) >> 2 * k & 3;
        memcpy(c, e[i], sizeof(e[i]));
        if (t->format == 14) {
            c[3] = (ldq_le_p(p) >> 4 * k & 15) * 17;
        } else if (t->format == 15) {
            int a0 = p[0], a1 = p[1], n = ldq_le_p(p) >> (16 + 3 * k) & 7;
            c[3] = n == 0 ? a0 : n == 1 ? a1
                 : a0 > a1 ? ((8 - n) * a0 + (n - 1) * a1) / 7.0
                 : n == 6 ? 0 : n == 7 ? 255
                 : ((6 - n) * a0 + (n - 1) * a1) / 5.0;
        }
        *raw = 0;
        return;
    }
    p += y * t->pitch[l] + x * t->bpp / 8;
    v = t->bpp == 8 ? *p : t->bpp == 16 ? lduw_le_p(p) : ldl_le_p(p);
    *raw = v;
    c[3] = 255;
    switch (t->format) {
    case 0: case 8:                     /* I8, Y8 */
        c[0] = c[1] = c[2] = v;
        c[3] = t->format ? 255 : v;
        break;
    case 1:
        c[0] = c[1] = c[2] = v & 255;
        c[3] = v >> 8;
        break;
    case 2:
        c[0] = wide(v & 3, 2);
        c[1] = wide(v >> 2 & 7, 3);
        c[2] = wide(v >> 5, 3);
        break;
    case 3:
        c[0] = wide(v & 31, 5);
        c[1] = wide(v >> 5 & 31, 5);
        c[2] = wide(v >> 10 & 31, 5);
        c[3] = v >> 15 ? 255 : 0;
        break;
    case 4:
        unpack565(v, c);
        break;
    case 5:
        for (i = 0; i < 4; i++) {
            c[i] = (v >> 4 * i & 15) * 17;
        }
        break;
    case 10: case 11: {                 /* Y U Y V, U Y V Y: video's colours */
        const uint8_t *q = t->level[l] + y * t->pitch[l] + (x & ~1) * 2;
        double luma = 1.164 * (q[(x & 1) * 2 + (t->format == 11)] - 16);
        double u = q[t->format == 10] - 128, w = q[2 + (t->format == 10)] - 128;
        c[0] = MIN(MAX(luma + 2.018 * u, 0), 255);
        c[1] = MIN(MAX(luma - 0.391 * u - 0.813 * w, 0), 255);
        c[2] = MIN(MAX(luma + 1.596 * w, 0), 255);
        break;
    }
    case 18:                            /* DUDV88: the shifts, not a colour */
        c[0] = (int8_t)v / 128.0;
        c[1] = (int8_t)(v >> 8) / 128.0;
        c[2] = 0;
        break;
    default:
        for (i = 0; i < 4; i++) {
            c[i] = v >> 8 * i & 255;
        }
        break;
    }
}

/* -1: the border */
static int address(int i, int n, int mode)
{
    if (mode & 1) {                     /* mirrored */
        int m = i & (2 * n - 1);
        if (mode == 1) {
            return m < n ? m : 2 * n - 1 - m;
        }
        i = i < 0 ? -1 - i : i;
    }
    switch (mode >> 1) {
    case 0:
        return i & (n - 1);
    case 2:
        return i < 0 || i >= n ? -1 : i;
    default:
        return i < 0 ? 0 : i >= n ? n - 1 : i;
    }
}

/* *dead: the texel's colour is the key */
static void sample_level(ATIVGAState *s, const Texture *t, int n, int l,
                         bool linear, double u, double v, double *out)
{
    uint32_t filter = REG(PP_TX(n, TXFILTER)), raw;
    int w = MAX(t->w >> l, 1), h = MAX(t->h >> l, 1), i, j, k;
    double c[4], x = u * w, y = v * h, fx, fy;

    if (!linear) {
        i = address(floor(x), w, filter >> 23 & 7);
        j = address(floor(y), h, filter >> 27 & 7);
        if (i < 0 || j < 0) {
            for (k = 0; k < 4; k++) {
                out[k] = REG(PP_BORDER_COLOR(n)) >> 8 * k & 255;
            }
        } else {
            texel(t, l, i, j, out, &raw);
        }
        return;
    }
    x -= 0.5;
    y -= 0.5;
    fx = x - floor(x);
    fy = y - floor(y);
    memset(out, 0, 4 * sizeof(double));
    for (k = 0; k < 4; k++) {
        double part = (k & 1 ? fx : 1 - fx) * (k & 2 ? fy : 1 - fy);
        int m;
        i = address((int)floor(x) + (k & 1), w, filter >> 23 & 7);
        j = address((int)floor(y) + (k >> 1), h, filter >> 27 & 7);
        if (i < 0 || j < 0) {
            for (m = 0; m < 4; m++) {
                c[m] = REG(PP_BORDER_COLOR(n)) >> 8 * m & 255;
            }
        } else {
            texel(t, l, i, j, c, &raw);
        }
        for (m = 0; m < 4; m++) {
            out[m] += part * c[m];
        }
    }
}

/* How a unit's coordinates change around a pixel. For anisotropic filters
 * a row of probes lies along the longer side of the pixel's print. */
typedef struct { double lod, du, dv; int probes; } Print;

static void sample_print(ATIVGAState *s, const Texture *t, int n, double u,
                         double v, double lod, double *out)
{
    uint32_t filter = REG(PP_TX(n, TXFILTER));
    int min = filter >> 1 & 15, bias = (int8_t)(filter >> 8), l;
    double c[4], part;

    if (min >= 8) {                     /* anisotropic, else as these */
        static const uint8_t like[4] = { 0, 1, 6, 7 };
        min = like[min & 3];
    }

    lod += bias < 0 ? bias / 128.0 : bias / 32.0;
    if (lod <= 0) {
        sample_level(s, t, n, 0, filter & 1, u, v, out);
        return;
    }
    if (min < 2) {
        sample_level(s, t, n, 0, min & 1, u, v, out);
        return;
    }
    lod = MIN(lod, t->levels - 1);
    if (min & 1) {                      /* between two levels */
        l = floor(lod);
        part = lod - l;
        sample_level(s, t, n, l, min & 4, u, v, out);
        if (part > 0) {
            sample_level(s, t, n, l + 1, min & 4, u, v, c);
            for (l = 0; l < 4; l++) {
                out[l] += part * (c[l] - out[l]);
            }
        }
    } else {
        sample_level(s, t, n, (int)floor(lod + 0.5), min & 4, u, v, out);
    }
}

static void sample(ATIVGAState *s, const Texture *t, int n, double u, double v,
                   const Print *p, double *out)
{
    double c[4], at;
    int i, k;

    if (p->probes < 2) {
        sample_print(s, t, n, u, v, p->lod, out);
        return;
    }
    memset(out, 0, 4 * sizeof(double));
    for (k = 0; k < p->probes; k++) {
        at = (k + 0.5) / p->probes - 0.5;
        sample_print(s, t, n, u + at * p->du, v + at * p->dv, p->lod, c);
        for (i = 0; i < 4; i++) {
            out[i] += c[i] / p->probes;
        }
    }
}

/* ---------------------------------------------------------- 3D: a pixel */

static bool compare(int f, uint32_t a, uint32_t b)
{
    switch (f) {        /* never < <= == >= > != always */
    case 0: return false;
    case 1: return a < b;
    case 2: return a <= b;
    case 3: return a == b;
    case 4: return a >= b;
    case 5: return a > b;
    case 6: return a != b;
    }
    return true;
}

static uint32_t stencil_op(int op, uint32_t v, uint32_t ref)
{
    switch (op) {
    case 1: return 0;
    case 2: return ref;
    case 3: return v < 255 ? v + 1 : 255;
    case 4: return v ? v - 1 : 0;
    case 5: return ~v & 255;
    case 6: return (v + 1) & 255;
    case 7: return (v - 1) & 255;
    }
    return v;
}

/* the texture units' arithmetic, for one unit */
static void combine(ATIVGAState *s, int n, double *cur, const double *diffuse,
                    const double *specular, double tex[3][4])
{
    uint32_t cb = REG(PP_TX(n, TXCBLEND)), ab = REG(PP_TX(n, TXABLEND));
    uint32_t tf = REG(PP_TX(n, TFACTOR));
    double from[18][4], a[3][4], r[4], dot = 0;
    int i, j, k;

    memset(from, 0, sizeof(from));
    for (i = 0; i < 4; i++) {
        from[1][i] = cur[i];
        from[2][i] = diffuse[i];
        from[3][i] = specular[i];
        from[4][i] = tf >> 8 * i & 255;
        for (j = 0; j < 3; j++) {
            from[5 + j][i] = tex[j][i];
        }
    }
    for (k = 0; k < 3; k++) {
        int arg = cb >> 5 * k & 31;
        for (i = 0; i < 3; i++) {
            a[k][i] = from[arg >> 1][arg & 1 ? 3 : i];
            if (cb >> (15 + k) & 1) {
                a[k][i] = 255 - a[k][i];
            }
        }
        a[k][3] = from[ab >> 4 * k & 15][3];
        if (ab >> (15 + k) & 1) {
            a[k][3] = 255 - a[k][3];
        }
    }
    for (i = 0; i < 4; i++) {
        uint32_t ctl = i < 3 ? cb : ab;
        double x = a[0][i], y = a[1][i], z = a[2][i];
        switch (ctl >> 18 & 7) {
        case 0: x = x * y / 255 + z; break;
        case 1: x = x * y / 255 - z; break;
        case 2: x = x * y / 255 + z - 127.5; break;
        case 3: x = x + (y - x) * z / 255; break;
        case 4:
            if (i == 0) {
                for (k = 0; k < 3; k++) {
                    dot += (a[0][k] - 127.5) * (a[1][k] - 127.5) / 255;
                }
            }
            x = i < 3 ? dot : x * y / 255 + z;
            break;
        default:
            qemu_log_mask(LOG_UNIMP, "r100: blend %08x\n", ctl);
        }
        x *= 1 << (ctl >> 21 & 3);
        r[i] = ctl & BIT(23) ? clampd(x, 0, 255) : x;
    }
    if ((cb >> 18 & 7) == 4 && !(ab & BIT(12))) {
        r[3] = r[0];
    }
    memcpy(cur, r, sizeof(r));
}

static double factor(int f, int i, const double *src, const double *dst)
{
    switch (f) {
    case 32: return 0;
    case 33: return 1;
    case 34: return src[i] / 255;
    case 35: return 1 - src[i] / 255;
    case 36: return dst[i] / 255;
    case 37: return 1 - dst[i] / 255;
    case 38: return src[3] / 255;
    case 39: return 1 - src[3] / 255;
    case 40: return dst[3] / 255;
    case 41: return 1 - dst[3] / 255;
    case 42: return i == 3 ? 1 : MIN(src[3], 255 - dst[3]) / 255;
    }
    qemu_log_mask(LOG_UNIMP, "r100: blend factor %d\n", f);
    return 1;
}

static const uint8_t bayer[4][4] = {
    { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 },
};

static uint32_t narrow(double v, int bits, bool dither, int x, int y)
{
    int most = (1 << bits) - 1;
    v = clampd(v, 0, 255) * most / 255;
    return MIN((int)(v + (dither ? (bayer[y & 3][x & 3] + 0.5) / 16 : 0.5)),
               most);
}

/* two of the matrix's numbers: a sign, ten bits and an exponent in common */
static void rotation(uint32_t v, double *a, double *b)
{
    double unit = ldexp(1.0 / 512, (int32_t)v >> 27);
    *a = (v >> 16 & 0x3ff) * (v & BIT(26) ? -unit : unit);
    *b = (v & 0x3ff) * (v & BIT(10) ? -unit : unit);
}

/* Unit 2 moves the coordinates of another. The encoding is what ATI's
 * Windows driver writes; no manual describes it. */
static bool bump(Target *t, double st[3][3], const Print *print)
{
    ATIVGAState *s = t->s;
    uint32_t pp = REG(PP_CNTL);
    int n = pp >> 27 & 3;
    double d[4], m[4];

    if (n > 1 || !(pp & BIT(6)) || !(pp >> (4 + n) & 1) ||
        t->tex[2].format != 18 || t->tex[n].face[0]) {
        qemu_log_mask(LOG_UNIMP, "r100: bump mapping, PP_CNTL %08x\n", pp);
        return false;
    }
    sample(s, &t->tex[2], 2, st[2][0], st[2][1], &print[2], d);
    rotation(REG(PP_ROT_MATRIX_0), &m[0], &m[1]);
    rotation(REG(PP_ROT_MATRIX_1), &m[2], &m[3]);
    st[n][0] += m[0] * d[0] + m[1] * d[1];
    st[n][1] += m[2] * d[0] + m[3] * d[1];
    return true;
}

/* The depth formats that hold W: floating point, without a sign, so that
 * they compare as numbers. 16 bits: 4 of exponent, up to 512; 24 bits: the
 * upper ones of a float. From how ATI's Windows driver fills them. */
static uint32_t float_w(double w, bool deep)
{
    union { float f; uint32_t u; } v = { .f = MAX(w, 0) };
    int e = (int)(v.u >> 23) - 127;

    if (deep) {
        return v.u >> 8;
    }
    if (e > 8) {
        return 0xffff;
    }
    if (e > -7) {
        return (e + 7) << 12 | (v.u >> 11 & 0xfff);
    }
    return e < -30 ? 0 : ((v.u & 0x7fffff) | 0x800000) >> (5 - e);
}

static void pixel(Target *t, int x, int y, double depth, const double *diffuse,
                  const double *specular, double st[3][3],
                  const Print *print)
{
    ATIVGAState *s = t->s;
    uint32_t pp = REG(PP_CNTL), rb = REG(RB3D_CNTL), misc = REG(PP_MISC);
    uint32_t zc = REG(RB3D_ZSTENCILCNTL), refmask = REG(RB3D_STENCILREFMASK);
    double cur[4], tex[3][4], spec[4], dst[4];
    uint32_t old, v, zmax = t->zbytes == 2 ? 0xffff : 0xffffff;
    uint8_t *p = t->color + y * t->cpitch + x * t->cbytes, *zp = NULL;
    bool dither = rb & BIT(2);
    int i, n;

    memcpy(cur, diffuse, sizeof(cur));
    memcpy(spec, specular, sizeof(spec));
    memset(tex, 0, sizeof(tex));
    if (pp & BIT(26) && !bump(t, st, print)) {
        return;
    }
    for (n = 0; n < 3; n++) {
        if (pp >> (4 + n) & 1 && !(n == 2 && pp & BIT(26))) {
            Texture *u = &t->tex[n];
            if (u->face[0]) {
                to_face(u, st[n]);
            }
            if (REG(PP_TX(n, TXFORMAT)) & BIT(29)) {    /* chroma key */
                uint32_t raw;
                double c[4];
                int f = misc >> 16 & 3, l = 0, w, h;
                bool is;
                uint32_t mask = u->bpp == 32 ? 0xffffff
                              : (1u << u->bpp) - 1;
                w = u->w;
                h = u->h;
                texel(u, l,
                      MAX(address(floor(st[n][0] * w), w,
                                  REG(PP_TX(n, TXFILTER)) >> 23 & 7), 0),
                      MAX(address(floor(st[n][1] * h), h,
                                  REG(PP_TX(n, TXFILTER)) >> 27 & 7), 0),
                      c, &raw);
                /* CLR_CMP_CLR_3D and its mask */
                is = !((raw ^ REG(0x1a24)) & REG(0x1a28) & mask);
                if (f == 0 || (f == 2 && is) || (f == 3 && !is)) {
                    return;
                }
            }
            sample(s, u, n, st[n][0], st[n][1], &print[n], tex[n]);
            if (!(REG(PP_TX(n, TXFORMAT)) & BIT(6))) {
                tex[n][3] = 255;        /* ALPHA_IN_MAP is not set */
            }
        }
    }
    for (n = 0; n < 3; n++) {
        if (pp >> (12 + n) & 1) {
            combine(s, n, cur, diffuse, specular, tex);
        }
    }
    if (pp & BIT(21)) {
        for (i = 0; i < 3; i++) {
            cur[i] += spec[i];
        }
    }
    for (i = 0; i < 4; i++) {
        cur[i] = clampd(cur[i], 0, 255);
    }
    if (pp & BIT(23) && !compare(misc >> 8 & 7, cur[3] + 0.5, misc & 255)) {
        return;
    }
    if (pp & BIT(22)) {
        uint32_t fc = REG(PP_FOG_COLOR);
        if ((fc >> 25 & 3) != 3) {
            qemu_log_mask(LOG_UNIMP, "r100: PP_FOG_COLOR %08x\n", fc);
        }
        for (i = 0; i < 3; i++) {
            double to = fc >> 8 * i & 255;
            cur[i] = to + (cur[i] - to) * spec[3] / 255;
        }
    }

    if (rb & (BIT(8) | BIT(7))) {
        uint32_t zs, z, sten, ns, ref = refmask & 255, m = refmask >> 16 & 255;
        bool pass = true, zpass = true;
        zp = t->depth + y * t->zpitch + x * t->zbytes;
        zs = t->zbytes == 2 ? lduw_le_p(zp) : ldl_le_p(zp);
        z = zs & zmax;
        sten = zs >> 24;
        ns = sten;
        v = (zc & 15) > 6 ? float_w(depth, t->zbytes == 4)
                          : (uint32_t)(clampd(depth, 0, 1) * zmax + 0.5);
        if (rb & BIT(7) && t->zbytes == 4) {
            pass = compare(zc >> 12 & 7, ref & m, sten & m);
        }
        if (pass && rb & BIT(8)) {
            zpass = compare(zc >> 4 & 7, v, z);
        }
        if (rb & BIT(7) && t->zbytes == 4) {
            uint32_t wm = refmask >> 24;
            ns = stencil_op(zc >> (!pass ? 16 : zpass ? 20 : 24) & 7, sten, ref);
            ns = (ns & wm) | (sten & ~wm);
        }
        if (pass && zpass && rb & BIT(8) && zc & BIT(30)) {
            z = v;
        }
        if (t->zbytes == 2) {
            stw_le_p(zp, z);
        } else {
            stl_le_p(zp, ns << 24 | z);
        }
        if (!pass || !zpass) {
            return;
        }
    }

    old = t->cbytes == 2 ? lduw_le_p(p) : ldl_le_p(p);
    if (rb & BIT(0)) {
        uint32_t bc = REG(RB3D_BLENDCNTL);
        int fs = bc >> 16 & 63, fd = bc >> 24 & 63;
        double r[4];
        if (t->cformat == 6) {
            for (i = 0; i < 4; i++) {
                dst[i] = old >> 8 * i & 255;
            }
        } else if (t->cformat == 4) {
            unpack565(old, dst);
        } else if (t->cformat == 15) {
            for (i = 0; i < 4; i++) {
                dst[i] = (old >> 4 * i & 15) * 17;
            }
        } else {
            dst[0] = wide(old & 31, 5);
            dst[1] = wide(old >> 5 & 31, 5);
            dst[2] = wide(old >> 10 & 31, 5);
            dst[3] = old >> 15 ? 255 : 0;
        }
        for (i = 0; i < 4; i++) {
            r[i] = cur[i] * factor(fs, i, cur, dst) +
                   dst[i] * factor(fd, i, cur, dst) * (bc & BIT(13) ? -1 : 1);
        }
        memcpy(cur, r, sizeof(r));
    }
    if (t->cformat == 6) {
        v = narrow(cur[0], 8, false, 0, 0) | narrow(cur[1], 8, false, 0, 0) << 8
          | narrow(cur[2], 8, false, 0, 0) << 16
          | narrow(cur[3], 8, false, 0, 0) << 24;
    } else if (t->cformat == 4) {
        v = narrow(cur[0], 5, dither, x, y) | narrow(cur[1], 6, dither, x, y) << 5
          | narrow(cur[2], 5, dither, x, y) << 11;
    } else if (t->cformat == 15) {
        v = 0;
        for (i = 0; i < 4; i++) {
            v |= narrow(cur[i], 4, dither, x, y) << 4 * i;
        }
    } else {
        v = narrow(cur[0], 5, dither, x, y) | narrow(cur[1], 5, dither, x, y) << 5
          | narrow(cur[2], 5, dither, x, y) << 10 | (cur[3] >= 127.5) << 15;
    }
    if (rb & BIT(1)) {
        v = (v & REG(RB3D_PLANEMASK)) | (old & ~REG(RB3D_PLANEMASK));
    }
    if (t->cbytes == 2) {
        stw_le_p(p, v);
    } else {
        stl_le_p(p, v);
    }
}

/* ------------------------------------------------------ 3D: primitives */

static bool target(ATIVGAState *s, Target *t)
{
    uint32_t rb = REG(RB3D_CNTL), pp = REG(PP_CNTL), h;
    int n;

    t->s = s;
    t->cformat = rb >> 10 & 15;
    t->cbytes = t->cformat == 6 ? 4 : 2;
    if (t->cformat != 6 && t->cformat != 4 && t->cformat != 3 &&
        t->cformat != 15) {
        qemu_log_mask(LOG_UNIMP, "r100: RB3D_CNTL %08x\n", rb);
        return false;
    }
    if (REG(RB3D_COLOROFFSET) & 15 || REG(RB3D_COLORPITCH) & ~0x1ff8 ||
        REG(RB3D_DEPTHOFFSET) & 15 || REG(RB3D_DEPTHPITCH) & ~0x1ff8) {
        qemu_log_mask(LOG_UNIMP, "r100: targets %08x %08x %08x %08x\n",
                      REG(RB3D_COLOROFFSET), REG(RB3D_COLORPITCH),
                      REG(RB3D_DEPTHOFFSET), REG(RB3D_DEPTHPITCH));
        return false;
    }
    if (REG(SE_VF_CNTL) & BIT(9) || !(REG(SE_CNTL_STATUS) & BIT(8))) {
        qemu_log_mask(LOG_UNIMP, "r100: RV100 has no TCL\n");
        return false;
    }
    t->x0 = REG(RE_TOP_LEFT) & 0x7ff;
    t->y0 = REG(RE_TOP_LEFT) >> 16 & 0x7ff;
    t->x1 = (REG(RE_WIDTH_HEIGHT) & 0x7ff) + 1;
    t->y1 = (REG(RE_WIDTH_HEIGHT) >> 16 & 0x7ff) + 1;
    if (!(pp & BIT(1))) {
        qemu_log_mask(LOG_UNIMP, "r100: drawing without scissors\n");
        return false;
    }
    t->cpitch = REG(RB3D_COLORPITCH) * t->cbytes;
    t->x1 = MIN(t->x1, REG(RB3D_COLORPITCH));
    h = t->y1;
    t->color = video(s, REG(RB3D_COLOROFFSET), h * t->cpitch);
    t->depth = NULL;
    n = REG(RB3D_ZSTENCILCNTL) & 15;    /* Z of 16 and 24 bits, W of the same */
    t->zbytes = n == 0 || n == 7 ? 2 : 4;
    if (rb & (BIT(8) | BIT(7))) {
        if (n != 0 && n != 2 && n != 7 && n != 9) {
            qemu_log_mask(LOG_UNIMP, "r100: RB3D_ZSTENCILCNTL %08x\n",
                          REG(RB3D_ZSTENCILCNTL));
            return false;
        }
        t->zpitch = REG(RB3D_DEPTHPITCH) * t->zbytes;
        t->depth = video(s, REG(RB3D_DEPTHOFFSET), h * t->zpitch);
        t->x1 = MIN(t->x1, REG(RB3D_DEPTHPITCH));
        if (!t->depth) {
            qemu_log_mask(LOG_GUEST_ERROR, "r100: depth outside\n");
            return false;
        }
    }
    if (!t->color) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: target outside\n");
        return false;
    }
    for (n = 0; n < 3; n++) {
        if (pp >> (4 + n) & 1 && !get_texture(s, n, &t->tex[n])) {
            return false;
        }
    }
    return true;
}

typedef struct { double a, dx, dy; } Plane;

static double at(const Plane *p, double x, double y)
{
    return p->a + p->dx * x + p->dy * y;
}

static double nearest_pixel_fraction(ATIVGAState *s, double v)
{
    double k = 16 >> (REG(SE_CNTL) >> 30);
    return (REG(SE_CNTL) >> 28 & 3 ? floor(v * k + 0.5) : floor(v * k)) / k;
}

/* from the steps of the coordinates to the right and down */
static Print footprint(ATIVGAState *s, const Texture *t, int n, double ur,
                       double vr, double ud, double vd)
{
    uint32_t filter = REG(PP_TX(n, TXFILTER));
    double right = hypot(ur * t->w, vr * t->h);
    double down = hypot(ud * t->w, vd * t->h);
    double more = MAX(right, down), less = MIN(right, down);
    Print p = { 0, right > down ? ur : ud, right > down ? vr : vd, 1 };

    if ((filter >> 1 & 15) >= 8 && more > 1) {
        int most = 1 << MIN(filter >> 5 & 7, 4);
        p.probes = clampd(ceil(more / MAX(less, 1) - 0.01), 1, most);
        more /= p.probes;
    }
    p.lod = more > 0 ? log2(more) : -99;
    return p;
}

static void triangle(Target *t, const Vertex *v0, const Vertex *v1,
                     const Vertex *v2)
{
    ATIVGAState *s = t->s;
    const Vertex *v[3] = { v0, v1, v2 }, *flat;
    uint32_t se = REG(SE_CNTL), pp = REG(PP_CNTL);
    double x[3], y[3], area, shift = se & BIT(27) ? 0.5 : 0;
    Plane z, w, c[4], f[4], st[3][3];
    int i, n, px, py, x0, x1, y0, y1;
    bool cw, front;

    for (i = 0; i < 3; i++) {
        x[i] = nearest_pixel_fraction(s, v[i]->x) - shift;
        y[i] = nearest_pixel_fraction(s, v[i]->y) - shift;
    }
    area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (area == 0 || isnan(area)) {
        return;
    }
    cw = area > 0;                      /* as seen, y goes down */
    front = cw == !(se & 1);
    if (((se >> (front ? 3 : 1)) & 3) != 3) {
        return;
    }
    i = se >> 6 & 3;
    flat = v[i == 3 ? 2 : i];

#define PLANE(p, e0, e1, e2) do { \
        double q0 = (e0), q1 = (e1), q2 = (e2); \
        (p).dx = ((q1 - q0) * (y[2] - y[0]) - (q2 - q0) * (y[1] - y[0])) / area; \
        (p).dy = ((q2 - q0) * (x[1] - x[0]) - (q1 - q0) * (x[2] - x[0])) / area; \
        (p).a = q0 - (p).dx * x[0] - (p).dy * y[0]; \
    } while (0)
#define SHADED(p, m, bits) do { \
        int how = se >> (bits) & 3; \
        const Vertex *u0 = how == 2 ? v0 : flat, *u1 = how == 2 ? v1 : flat; \
        const Vertex *u2 = how == 2 ? v2 : flat; \
        PLANE(p, how ? u0->m : 0, how ? u1->m : 0, how ? u2->m : 0); \
    } while (0)
    PLANE(z, v0->z, v1->z, v2->z);
    if (se & BIT(18)) {
        z.a += as_float(REG(SE_ZBIAS_FACTOR)) * MAX(fabs(z.dx), fabs(z.dy)) +
               as_float(REG(SE_ZBIAS_CONSTANT));
    }
    PLANE(w, v0->w, v1->w, v2->w);
    for (i = 0; i < 4; i++) {
        SHADED(c[i], c[i], i < 3 ? 8 : 10);
        SHADED(f[i], f[i], i < 3 ? 12 : 14);
    }
    for (n = 0; n < 3; n++) {
        bool persp = REG(PP_TX(n, TXFORMAT)) & BIT(31);
        for (i = 0; i < 3; i++) {
            PLANE(st[n][i], v0->st[n][i] * (persp ? v0->w : 1),
                  v1->st[n][i] * (persp ? v1->w : 1),
                  v2->st[n][i] * (persp ? v2->w : 1));
        }
    }

    x0 = MAX(t->x0, ceil(MIN(MIN(x[0], x[1]), x[2])));
    x1 = MIN(t->x1 - 1, floor(MAX(MAX(x[0], x[1]), x[2])));
    y0 = MAX(t->y0, ceil(MIN(MIN(y[0], y[1]), y[2])));
    y1 = MIN(t->y1 - 1, floor(MAX(MAX(y[0], y[1]), y[2])));
    for (py = y0; py <= y1; py++) {
        for (px = x0; px <= x1; px++) {
            double dc[4], df[4], uv[3][3] = { { 0 } };
            Print print[3] = { { 0 } };
            bool in = true;
            for (i = 0; i < 3 && in; i++) {
                int j = i == 2 ? 0 : i + 1;
                double ex = x[j] - x[i], ey = y[j] - y[i], e;
                e = ex * (py - y[i]) - ey * (px - x[i]);
                if (!cw) {
                    e = -e;
                    ex = -ex;
                    ey = -ey;
                }
                /* left edges go up, top ones to the right */
                in = e > 0 || (e == 0 && (ey < 0 || (ey == 0 && ex > 0)));
            }
            if (!in) {
                continue;
            }
            for (i = 0; i < 4; i++) {
                dc[i] = clampd(at(&c[i], px, py), 0, 255);
                df[i] = clampd(at(&f[i], px, py), 0, 255);
            }
            for (n = 0; n < 3; n++) {
                double q, qx, qy, a, b, c0, c1;
                if (!(pp >> (4 + n) & 1)) {
                    continue;
                }
                if (t->tex[n].face[0]) {
                    for (i = 0; i < 3; i++) {
                        uv[n][i] = at(&st[n][i], px, py);
                    }
                    print[n].lod = -99;
                    continue;
                }
                q = at(&st[n][2], px, py);      /* W or 1, times Q */
                qx = at(&st[n][2], px + 1, py);
                qy = at(&st[n][2], px, py + 1);
                uv[n][0] = at(&st[n][0], px, py) / q;
                uv[n][1] = at(&st[n][1], px, py) / q;
                a = at(&st[n][0], px + 1, py) / qx - uv[n][0];
                b = at(&st[n][1], px + 1, py) / qx - uv[n][1];
                c0 = at(&st[n][0], px, py + 1) / qy - uv[n][0];
                c1 = at(&st[n][1], px, py + 1) / qy - uv[n][1];
                print[n] = footprint(s, &t->tex[n], n, a, b, c0, c1);
            }
            if ((REG(RB3D_ZSTENCILCNTL) & 15) > 6) {
                double far = REG(SE_COORD_FMT) & BIT(12)
                           ? as_float(REG(SE_W_SCALE)) : 1;
                pixel(t, px, py, 1 / at(&w, px, py) / far, dc, df, uv, print);
                continue;
            }
            pixel(t, px, py, at(&z, px, py), dc, df, uv, print);
        }
    }
}

/* lines and points as thin rectangles */
static void bar(Target *t, const Vertex *a, const Vertex *b, double dx,
                double dy, uint32_t biased)
{
    ATIVGAState *s = t->s;
    uint32_t se = REG(SE_CNTL);
    Vertex c[4] = { *a, *a, *b, *b };
    int i;

    for (i = 0; i < 4; i++) {
        c[i].x += i == 1 || i == 2 ? dx : -dx;
        c[i].y += i == 1 || i == 2 ? dy : -dy;
    }
    REG(SE_CNTL) = (se & ~BIT(18)) | 0x1e | (se & biased ? BIT(18) : 0);
    triangle(t, &c[0], &c[1], &c[2]);
    triangle(t, &c[0], &c[2], &c[3]);
    REG(SE_CNTL) = se;
}

static void line(Target *t, const Vertex *a, const Vertex *b)
{
    ATIVGAState *s = t->s;
    double half = (REG(SE_LINE_WIDTH) & 0xffff) / 32.0;
    if (fabs(a->x - b->x) >= fabs(a->y - b->y)) {
        bar(t, a, b, 0, half, BIT(17));
    } else {
        bar(t, a, b, half, 0, BIT(17));
    }
}

static void point(Target *t, const Vertex *a)
{
    Vertex l = *a, r = *a;
    l.x -= 0.5;
    r.x += 0.5;
    bar(t, &l, &r, 0, 0.5, BIT(16));
}

static const uint8_t st_bit[3] = { 7, 8, 10 }, q_bit[3] = { 14, 9, 11 };

static uint32_t vertex_dwords(uint32_t fmt)
{
    uint32_t n = 2 + (fmt >> 31) + (fmt & 1) + (fmt >> 3 & 1) + (fmt >> 6 & 1);
    int k;

    for (k = 0; k < 3; k++) {
        n += 2 * (fmt >> st_bit[k] & 1) + (fmt >> q_bit[k] & 1);
    }
    return n;
}

static void draw(ATIVGAState *s, uint32_t fmt, uint32_t cntl,
                 const uint32_t *d, uint32_t dwords)
{
    uint32_t n = cntl >> 16, size, i, k, coord = REG(SE_COORD_FMT);
    const uint32_t known = 1 | BIT(3) | BIT(6) | BIT(7) | BIT(8) | BIT(9) |
                           BIT(10) | BIT(11) | BIT(14) | BIT(31);
    g_autofree Vertex *v = NULL;
    Target t;

    size = vertex_dwords(fmt);
    if (fmt & ~known || (cntl >> 4 & 3) != 3 || !(cntl & BIT(8)) ||
        n * size != dwords) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: draw fmt %08x cntl %08x, %u "
                      "dwords\n", fmt, cntl, dwords);
        return;
    }
    REG(SE_VF_CNTL) = cntl;
    if ((coord & 0x030f0003) != 3 || REG(SE_CNTL) & 0x03000000) {
        qemu_log_mask(LOG_UNIMP, "r100: SE_COORD_FMT %08x SE_CNTL %08x\n",
                      coord, REG(SE_CNTL));
        return;
    }
    if (getenv("R100_NODRAW") || !target(s, &t)) {
        return;
    }
    v = g_new0(Vertex, n + 1);
    for (i = 0; i < n; i++) {
        uint32_t color = 0xffffffff, spec = 0;
#define F() ({ float f_; memcpy(&f_, d++, 4); (double)f_; })
        v[i].x = F();
        v[i].y = F();
        v[i].z = fmt >> 31 ? F() : 0;
        v[i].w = fmt & 1 ? F() : 1;
        if (fmt & BIT(3)) {
            color = *d++;
        }
        if (fmt & BIT(6)) {
            spec = *d++;
        }
        if (cntl & BIT(6)) {            /* R G B A in memory */
            color = (color & 0xff00ff00) | (color >> 16 & 255) |
                    (color & 255) << 16;
            spec = (spec & 0xff00ff00) | (spec >> 16 & 255) |
                   (spec & 255) << 16;
        }
        for (k = 0; k < 4; k++) {
            v[i].c[k] = color >> 8 * k & 255;
            v[i].f[k] = spec >> 8 * k & 255;
        }
        for (k = 0; k < 3; k++) {
            if (fmt >> st_bit[k] & 1) {
                v[i].st[k][0] = F();
                v[i].st[k][1] = F();
            }
            v[i].st[k][2] = fmt >> q_bit[k] & 1 ? F() : 1;
        }
        for (k = 0; k < 3; k++) {       /* which set the unit takes */
            int from = REG(PP_TX(k, TXFORMAT)) >> 24 & 3;
            if (from != k && from < 3) {
                memcpy(v[n].st[k], v[i].st[from], sizeof(v[n].st[k]));
            } else {
                memcpy(v[n].st[k], v[i].st[k], sizeof(v[n].st[k]));
            }
        }
        memcpy(v[i].st, v[n].st, sizeof(v[i].st));
#undef F
    }
    switch (cntl & 15) {
    case 1:
        for (i = 0; i < n; i++) {
            point(&t, &v[i]);
        }
        break;
    case 2:
        for (i = 0; i + 1 < n; i += 2) {
            line(&t, &v[i], &v[i + 1]);
        }
        break;
    case 3:
        for (i = 0; i + 1 < n; i++) {
            line(&t, &v[i], &v[i + 1]);
        }
        break;
    case 4:
        for (i = 0; i + 2 < n; i += 3) {
            triangle(&t, &v[i], &v[i + 1], &v[i + 2]);
        }
        break;
    case 5:
        for (i = 1; i + 1 < n; i++) {
            triangle(&t, &v[0], &v[i], &v[i + 1]);
        }
        break;
    case 6:
        for (i = 0; i + 2 < n; i++) {
            if (i & 1) {                /* its first vertex stays the first */
                triangle(&t, &v[i], &v[i + 2], &v[i + 1]);
            } else {
                triangle(&t, &v[i], &v[i + 1], &v[i + 2]);
            }
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "r100: primitive %08x\n", cntl);
    }
    memory_region_set_dirty(&s->vga.vram, REG(RB3D_COLOROFFSET) - FB_BASE,
                            t.y1 * t.cpitch);
}

/* the same through registers: SE_VTX_FMT, SE_VF_CNTL, then the vertices */
static void port_data(ATIVGAState *s, uint32_t data)
{
    uint32_t fmt = REG(SE_VTX_FMT), size, all;

    size = vertex_dwords(fmt);
    all = size * (REG(SE_VF_CNTL) >> 16);
    if (all > ARRAY_SIZE(s->port) || s->nport >= ARRAY_SIZE(s->port)) {
        qemu_log_mask(LOG_UNIMP, "r100: %u dwords to the port\n", all);
        s->nport = 0;
        return;
    }
    s->port[s->nport++] = data;
    if (s->nport == all) {
        s->nport = 0;
        draw(s, fmt, REG(SE_VF_CNTL), s->port, all);
    }
}

/* ------------------------------------------------- the command processor */

#define CP_RB_BASE      0x0700
#define CP_RB_CNTL      0x0704
#define CP_RB_RPTR      0x0710
#define CP_RB_WPTR      0x0714
#define CP_RB_RPTR_WR   0x071c
#define CP_CSQ_CNTL     0x0740
#define CP_ME_RAM_DATAL 0x07e0

static void cp_run(ATIVGAState *s)
{
    uint32_t mask = (2u << (REG(CP_RB_CNTL) & 63)) - 1, mode;
    uint32_t base = REG(CP_RB_BASE), wptr = REG(CP_RB_WPTR) & mask;
    g_autofree uint32_t *d = NULL;

    mode = REG(CP_CSQ_CNTL) >> 28;
    if ((mode != 2 && mode != 4) || getenv("R100_NOCP")) {
        return;                         /* it is off */
    }
    if (s->ucode < 256 || base & 0xfff || !REG(CP_RB_CNTL)) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: CP not set up\n");
        return;
    }
    d = g_new(uint32_t, 0x4000);
    while (s->rptr != wptr) {
        uint32_t h, n, i;
#define NEXT() ({ uint32_t v_ = mc_read(s, base + s->rptr * 4); \
                  s->rptr = (s->rptr + 1) & mask; v_; })
        h = NEXT();
        if (h >> 30 == 2) {
            continue;
        }
        n = (h >> 16 & 0x3fff) + 1;
        if (n > ((wptr - s->rptr) & mask)) {
            qemu_log_mask(LOG_GUEST_ERROR, "r100: packet %08x is cut\n", h);
            s->rptr = wptr;
            return;
        }
        for (i = 0; i < n; i++) {
            d[i] = NEXT();
        }
#undef NEXT
        if (h >> 30 == 0) {
            for (i = 0; i < n; i++) {
                uint32_t r = (h & 0x1fff) * 4 + (h & BIT(15) ? 0 : i * 4);
                ati_r100_mmio(s, r, d[i]);
            }
        } else if (h >> 30 == 3 && (h >> 8 & 0xff) == 0x29 && n >= 2) {
            draw(s, d[0], d[1], d + 2, n - 2);
        } else if (h >> 30 == 3 && (h >> 8 & 0xff) == 0x94) {
            host_packet(s, d, n);
        } else if (h >> 30 != 3 || (h >> 8 & 0xff) != 0x10) {
            qemu_log_mask(LOG_GUEST_ERROR, "r100: packet %08x\n", h);
        }
    }
}

/* ------------------------------------------------- the video overlay */

#define OV0_Y_X_START   0x400
#define OV0_Y_X_END     0x404
#define OV0_REG_LOAD    0x410
#define OV0_LAST        0x4fc
/* what the chip took at the last blank without a lock */
#define TAKEN(r) (s->ov0[((r) - OV0_Y_X_START) / 4])

static void overlay_take(ATIVGAState *s)
{
    int64_t in;

    if (REG(OV0_REG_LOAD) & 1 || frame_now(&in) <= s->ov0_frame) {
        return;
    }
    memcpy(s->ov0, &REG(OV0_Y_X_START), sizeof(s->ov0));
    s->ov0_waits = false;
}

/* BT.601, limited range: as the driver's OV0_LIN_TRANS say it */
static uint32_t rgb_of(int y, int u, int v)
{
    double l = 1.164 * (y - 16);
    int r = clampd(l + 1.596 * (v - 128), 0, 255);
    int g = clampd(l - 0.392 * (u - 128) - 0.813 * (v - 128), 0, 255);
    int b = clampd(l + 2.017 * (u - 128), 0, 255);
    return r << 16 | g << 8 | b;
}

/* draws it on the picture of the screen, not into the video memory */
static void overlay_draw(ATIVGAState *s)
{
    DisplaySurface *to = qemu_console_surface(s->vga.con);
    int bpp = s->vga.vbe_regs[VBE_DISPI_INDEX_BPP], x, y, i;
    int f = TAKEN(OV0_SCALE_CNTL) >> 8 & 15;
    int x0 = (TAKEN(OV0_Y_X_START) & 0xffff) - 8;
    int y0 = TAKEN(OV0_Y_X_START) >> 16;
    int x1 = MIN((TAKEN(OV0_Y_X_END) & 0xffff) - 8, surface_width(to));
    int y1 = MIN(TAKEN(OV0_Y_X_END) >> 16, surface_height(to));
    /* pixels of the source for one of the screen, ECP_DIV being 1 */
    double across = (TAKEN(0x480) & 0xffff) / 4096.0
                  * (1 << ((TAKEN(0x484) & 15) - 1))
                  * (TAKEN(0x484) & 16 ? 2 : 1);
    double down = TAKEN(0x424) / (double)(1 << 20);
    int left = TAKEN(0x494) >> 16, right = TAKEN(0x494) & 0xffff;
    int lines = (TAKEN(0x430) >> 16) + 1;
    uint32_t low = TAKEN(0x4ec) & 0xffffff, high = TAKEN(0x4f0) & 0xffffff;
    int how = TAKEN(0x4f4) >> 4 & 3;
    const uint8_t *plane[3];

    if ((f != 10 && f != 11 && f != 12) || surface_bits_per_pixel(to) != 32) {
        qemu_log_mask(LOG_UNIMP, "r100: overlay format %d\n", f);
        return;
    }
    for (i = 0; i < 3; i++) {
        uint32_t a = TAKEN(0x440 + i * 4), p = TAKEN(a & 1 ? 0x464 : 0x460);
        uint32_t rows = f == 10 && i ? lines / 2 : lines;
        plane[i] = video(s, TAKEN(0x43c) + (a & 0x07fffff0), p * rows);
        if (!plane[i] || TAKEN(0x43c) & 0x3fffff) {
            qemu_log_mask(LOG_GUEST_ERROR, "r100: overlay at %08x+%08x\n",
                          TAKEN(0x43c), a);
            return;
        }
    }
    for (y = MAX(y0, 0); y < y1; y++) {
        uint32_t *row = surface_data(to) + y * surface_stride(to);
        int sy = MIN((y - y0) * down, lines - 1);
        for (x = MAX(x0, 0); x < x1; x++) {
            uint32_t under = row[x] & 0xffffff;
            int sx = MIN(left + (int)((x - x0) * across), right);
            const uint8_t *q;
            if (bpp == 8) {
                q = s->vga.vram_ptr + s->vga.vbe_start_addr * 4 +
                    y * s->vga.vbe_line_offset + x;
                under = *q * 0x010101;
            }
            if (how == 0 || (how == 2 && (under < low || under > high)) ||
                (how == 3 && under >= low && under <= high)) {
                continue;
            }
            if (f == 10) {
                int c = sy / 2 * TAKEN(0x464) + (TAKEN(0x498) >> 16) +
                        (sx - left) / 2;
                row[x] = rgb_of(plane[0][sy * TAKEN(0x460) + sx],
                                plane[1][c], plane[2][c]);
            } else {
                q = plane[0] + sy * TAKEN(0x460) + (sx & ~1) * 2;
                row[x] = f == 11 ? rgb_of(q[(sx & 1) * 2], q[1], q[3])
                                 : rgb_of(q[(sx & 1) * 2 + 1], q[0], q[2]);
            }
        }
    }
}

static void r100_invalidate(void *opaque)
{
    ATIVGAState *s = opaque;
    s->vga.hw_ops->invalidate(&s->vga);
}

static void r100_update(void *opaque)
{
    ATIVGAState *s = opaque;
    bool on;

    overlay_take(s);
    on = TAKEN(OV0_SCALE_CNTL) & BIT(30) &&
         s->vga.vbe_regs[VBE_DISPI_INDEX_ENABLE] & VBE_DISPI_ENABLED;
    if (on || s->ov0_shown) {
        s->vga.force_shadow = true;     /* else it would be the memory */
        s->vga.hw_ops->invalidate(&s->vga);
    }
    s->vga.hw_ops->gfx_update(&s->vga);
    if (on) {
        overlay_draw(s);
        dpy_gfx_update_full(s->vga.con);
    }
    s->ov0_shown = on;
}

static void r100_text(void *opaque, console_ch_t *chardata)
{
    ATIVGAState *s = opaque;
    s->vga.hw_ops->text_update(&s->vga, chardata);
}

static const GraphicHwOps r100_ops = {
    .invalidate = r100_invalidate,
    .gfx_update = r100_update,
    .text_update = r100_text,
};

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
    case MC_FB_LOCATION:
        *val = ((FB_BASE + s->vga.vram_size - 1) & 0xffff0000) | FB_BASE >> 16;
        return true;
    case CP_RB_RPTR:
        *val = s->rptr;
        return true;
    case OV0_REG_LOAD:
        overlay_take(s);
        *val = (REG(addr) & 7) | (REG(addr) & 1 ? BIT(3) : 0) |
               (s->ov0_waits ? 0 : BIT(4));
        return true;
    case OV0_Y_X_START ... OV0_REG_LOAD - 4:
    case OV0_REG_LOAD + 4 ... OV0_LAST:
        *val = REG(addr);
        return true;
    case CLR_CMP_CNTL ... CLR_CMP_MASK:
    case BUS_CNTL:
    case AIC_CNTL ... AIC_HI_ADDR:
    case CP_RB_BASE ... CP_RB_CNTL:
    case CP_RB_WPTR ... CP_CSQ_CNTL:
    case 0x15e0 ... 0x15f4:             /* scratch registers */
    case 0x1c14 ... 0x1e27:
        *val = REG(addr);
        return true;
    }
    return false;
}

bool ati_r100_write(ATIVGAState *s, hwaddr addr, uint32_t data)
{
    int64_t in;

    switch (addr) {
    case SRC_PITCH_OFFSET:              /* QEMU's have no FB_BASE */
    case DST_PITCH_OFFSET:
        ati_r100_pass(s, addr, data - (FB_BASE >> 10));
        return true;
    case CRTC_OFFSET:
        if (!(s->vga.vbe_regs[VBE_DISPI_INDEX_ENABLE] & VBE_DISPI_ENABLED)) {
            return false;
        }
        if (!s->flip_waits) {
            s->flip_waits = true;
            s->flip_frame = frame_now(&in);
        }
        s->regs.crtc_offset = data & 0x87ffffff;
        flip_timer(s);
        return true;
    case DST_HEIGHT_WIDTH:
        if ((REG(0x146c) >> 24 & 7) == 3) {
            host_begin(s, data);
            return true;
        }
        if (REG(0x146c) & 8) {
            qemu_log_mask(LOG_UNIMP, "r100: clip for a blit\n");
        }
        break;
    }
    REG(addr) = data;
    switch (addr) {
    case 0x17c0 ... 0x17e0:             /* HOST_DATA0 to 7 and _LAST */
        host_data(s, data);
        return true;
    case SE_PORT_DATA0 ... SE_PORT_DATA0 + 0x3c:
        port_data(s, data);
        return true;
    case SE_VF_CNTL:
        s->nport = 0;
        return true;
    case CP_ME_RAM_DATAL:
        s->ucode++;
        return true;
    case CP_RB_RPTR_WR:
        if (REG(CP_RB_CNTL) >> 31) {
            s->rptr = data;
        }
        return true;
    case OV0_REG_LOAD:
        if (!(data & 1)) {
            s->ov0_waits = true;
            s->ov0_frame = frame_now(&in);
        }
        return true;
    case OV0_SCALE_CNTL:
        if (!(data & BIT(30))) {        /* off at once */
            TAKEN(addr) = data;
        }
        return true;
    case OV0_Y_X_START ... OV0_REG_LOAD - 4:
    case OV0_REG_LOAD + 4 ... OV0_SCALE_CNTL - 4:
    case OV0_SCALE_CNTL + 4 ... OV0_LAST:
        return true;
    case CP_RB_WPTR:
    case CP_CSQ_CNTL:
        cp_run(s);
        return true;
    case CLR_CMP_CNTL ... CLR_CMP_MASK:
    case BUS_CNTL:
    case 0x1c14 ... 0x1e27:
        return true;
    }
    return false;
}

void ati_r100_init(ATIVGAState *s)
{
    if (s->dev_id == PCI_DEVICE_ID_ATI_RADEON_QY) {
        graphic_console_set_hwops(s->vga.con, &r100_ops, s);
    }
    timer_init_ns(&s->flip_timer, QEMU_CLOCK_VIRTUAL, flip_timer, s);
}

void ati_r100_reset(ATIVGAState *s)
{
    timer_del(&s->flip_timer);
    s->flip_waits = false;
    s->rptr = s->ucode = s->nport = 0;
    s->host_on = false;
    memset(s->r100, 0, sizeof(s->r100));
    memset(s->ov0, 0, sizeof(s->ov0));
    s->ov0_waits = s->ov0_shown = false;
    s->ov0_frame = 0;
    REG(BUS_CNTL) = BIT(6);
}
