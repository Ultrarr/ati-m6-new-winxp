/*
 * Test model of parts of the Radeon R100/RV100 that QEMU's ati-vga leaves
 * out: page flips and the vertical blank, a 2D engine with everything that
 * drivers use of it, the pointer with four bytes a pixel, the PLL's registers,
 * the command processor with the PCI GART, and the 3D engine.
 *
 * R100_NOCP in the environment: the command processor never starts.
 * R100_NODRAW: triangles take no time, to measure the driver alone.
 * To run ATI's own driver, with a video BIOS that has the tables it reads:
 * R100_PCIID, the device that the card says it is once its BIOS has run (hex);
 * R100_MEM, the MB of memory it says it has; R100_B1, BIOS_1_SCRATCH (hex).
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

#define REG(r) (s->r100[(r) / 4])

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

/* where the BIOS put it, or the driver */
#define FB_BASE         (REG(MC_FB_LOCATION) ? REG(MC_FB_LOCATION) << 16 : 0xd0000000u)

/* video memory at an address of the chip; NULL: not all of it is there */
static uint8_t *video(ATIVGAState *s, uint32_t addr, uint32_t len)
{
    uint32_t ofs = addr - FB_BASE;
    if (REG(MC_FB_LOCATION) && addr > (REG(MC_FB_LOCATION) | 0xffff)) {
        return NULL;
    }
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
    const uint8_t *local;
    uint32_t addr;
} ImageLevel;

typedef struct {
    ATIVGAState *device;
    bool cube;
    int w, h, bpp, format, levels;
    ImageLevel level[12];
    int pitch[12];
    ImageLevel face[6];     /* of a cube map */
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

/* Local textures can be accessed directly. For host textures translate
 * each fetch, not just the first page of the image. The two windows are
 * distinct: AIC walks the Radeon table, AGP goes to the host bridge. */
static bool image_level(ATIVGAState *s, ImageLevel *im, uint32_t addr,
                        uint32_t pitch, int rows)
{
    uint32_t agp = REG(0x014c), end;  /* MC_AGP_LOCATION */

    if (!pitch || pitch > 8192 || !rows || pitch * rows - 1 > UINT32_MAX - addr) {
        return false;
    }
    im->addr = addr;
    im->local = video(s, addr, pitch * rows);
    if (im->local) {
        return true;
    }
    end = addr + pitch * rows - 1;
    return !(REG(BUS_CNTL) & BIT(6)) &&
           (((REG(AIC_CNTL) & 1) && addr >= REG(AIC_LO_ADDR) &&
             end <= REG(AIC_HI_ADDR)) ||
            (agp && agp != 0xffffffc0 && addr >= (agp << 16) &&
             end <= (agp | 0xffff)));
}

/* All formats have aligned fetches of at most 16 bytes. They cannot
 * straddle a 4 KiB page, including a DXT block or a packed YUV pair. */
static const uint8_t *texture_bytes(ATIVGAState *s, const ImageLevel *im,
                                    uint32_t off, uint32_t size, uint8_t *buf)
{
    uint32_t a, page = 0;

    if (im->local) {
        return im->local + off;
    }
    a = im->addr + off;
    if ((REG(AIC_CNTL) & 1) && a >= REG(AIC_LO_ADDR) && a <= REG(AIC_HI_ADDR)) {
        pci_dma_read(&s->dev, REG(AIC_PT_BASE) +
                     ((a - REG(AIC_LO_ADDR)) >> 12) * 4, &page, 4);
        a = (le32_to_cpu(page) & ~0xfffu) | (a & 0xfff);
    } else {
        a = REG(0x0170) + (a - (REG(0x014c) << 16));
    }
    pci_dma_read(&s->dev, a, buf, size);
    return buf;
}

/* a chain of levels, each row padded to 32 bytes */
static bool get_texture(ATIVGAState *s, int n, Texture *t)
{
    static const uint8_t bits[32] = { 8, 16, 8, 16, 16, 16, 32, 32, 8,
                                      0, 16, 16, 4, 0, 8, 8, 0, 0, 16 };
    uint32_t f = REG(PP_TX(n, TXFORMAT)), ofs = REG(PP_TX(n, TXOFFSET));
    int i, rows;

    t->device = s;
    t->cube = false;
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
    if (ofs & 19) {                     /* tiles look linear to all here */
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
        if (is_dxt(t) || t->levels > 1 || (filter >> 23 & 7) != 2 ||
            (filter >> 27 & 7) != 2 || f & BIT(30) || t->pitch[0] & 31 ||
            t->pitch[0] < t->w * t->bpp / 8 ||
            !image_level(s, &t->level[0], ofs, t->pitch[0], t->h)) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "r100: texture of %dx%d, pitch %d, format %08x, "
                          "filter %08x\n", t->w, t->h, t->pitch[0], f, filter);
            return false;
        }
        return true;
    }
    for (i = 0; i < t->levels; i++) {
        int w = MAX(t->w >> i, 1), h = MAX(t->h >> i, 1);
        bool dxt = is_dxt(t);
        t->pitch[i] = dxt ? (w + 3) / 4 * (t->bpp == 4 ? 8 : 16)
                          : w * t->bpp / 8;
        t->pitch[i] = (t->pitch[i] + 31) & ~31;
        rows = dxt ? (h + 3) / 4 : h;
        if (!image_level(s, &t->level[i], ofs, t->pitch[i], rows)) {
            qemu_log_mask(LOG_GUEST_ERROR, "r100: texture at %08x\n", ofs);
            return false;
        }
        ofs += t->pitch[i] * rows;
    }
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
        t->cube = true;
        t->face[5] = t->level[0];
        for (i = 0; i < 5; i++) {
            ofs = REG(PP_CUBIC_OFFSET(n) + 4 * i);
            if (ofs & 31 || !image_level(s, &t->face[i], ofs, t->pitch[0], rows)) {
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
    uint8_t buf[16] = { 0 };
    const uint8_t *p;
    uint32_t v;
    int i;

    if (is_dxt(t)) {                    /* DXT1, DXT2/3, DXT4/5 */
        int size = t->bpp == 4 ? 8 : 16, k;
        uint32_t c0, c1;
        double e[4][4];
        p = texture_bytes(t->device, &t->level[l],
                          y / 4 * t->pitch[l] + x / 4 * size, size, buf);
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
    bool yuv = t->format == 10 || t->format == 11;
    p = texture_bytes(t->device, &t->level[l], y * t->pitch[l] +
                      (yuv ? (x & ~1) * 2 : x * t->bpp / 8),
                      yuv ? 4 : t->bpp / 8, buf);
    if (yuv && (x & 1)) {
        p += 2;
    }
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
        const uint8_t *q = p - (x & 1) * 2;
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
    static const uint8_t d3d[16] = { 0, 32, 33, 34, 35, 38, 39, 40, 41, 36, 37, 42 };

    if (f < 16) {                       /* Direct3D's own numbers */
        f = d3d[f];
    }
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
        t->tex[2].format != 18 || t->tex[n].cube) {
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
            if (u->cube) {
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
    if (REG(RB3D_COLOROFFSET) & 15 || REG(RB3D_COLORPITCH) & ~0x31ff8 ||
        REG(RB3D_DEPTHOFFSET) & 15 || REG(RB3D_DEPTHPITCH) & ~0x31ff8) {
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
        t->x0 = t->y0 = 0;              /* the caller's clip is the only one */
    }
    t->cpitch = (REG(RB3D_COLORPITCH) & 0x1ff8) * t->cbytes;
    t->x1 = MIN(t->x1, (REG(RB3D_COLORPITCH) & 0x1ff8));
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
        t->zpitch = (REG(RB3D_DEPTHPITCH) & 0x1ff8) * t->zbytes;
        t->depth = video(s, REG(RB3D_DEPTHOFFSET), h * t->zpitch);
        t->x1 = MIN(t->x1, (REG(RB3D_DEPTHPITCH) & 0x1ff8));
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
                if (t->tex[n].cube) {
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

/* ---------------------------------------- the whole 2D engine at once */

/* what DP_GUI_MASTER_CNTL and the coordinate registers say */
typedef struct {
    int sx, sy, dx, dy, w, h;
    int hx, hy;                 /* where the CPU's pixels go on */
    bool host;
    uint32_t src, spitch, dst, dpitch;      /* bytes */
} Eng;
static Eng e2;

static void gui_cntl(ATIVGAState *s, uint32_t v)
{
    REG(0x146c) = v;
    REG(0x16c4) = (REG(0x16c4) & ~0x40030f0fu) | (v >> 8 & 15) | (v >> 4 & 15) << 8 |
                  (v >> 12 & 3) << 16 | (v >> 14 & 1) << 30;
    REG(0x16c8) = (v & 0xff0000) | (v >> 24 & 7) << 8;
    if (!(v & 8)) {
        REG(0x16ec) = 0;
        REG(0x16f0) = REG(0x16e8);
    }
    if (v & BIT(28)) {
        REG(0x15c0) = 0;
    }
    if (v & BIT(30)) {
        REG(0x16cc) = ~0u;
    }
    if (!(v & 1)) {
        REG(0x1428) = REG(0x16e0);
        e2.src = REG(0x1428) << 10;
        e2.spitch = (REG(0x1428) >> 22 & 0xff) * 64;
    }
    if (!(v & 2)) {
        REG(0x142c) = REG(0x16e0);
        e2.dst = REG(0x142c) << 10;
        e2.dpitch = (REG(0x142c) >> 22 & 0xff) * 64;
    }
}

static int e2_by(uint32_t type)
{
    switch (type) {
    case 2: case 7: case 9: return 1;
    case 3: case 4: case 11: case 12: case 15: return 2;
    case 6: case 14: return 4;
    }
    return 0;
}

static uint32_t e2_get(ATIVGAState *s, uint32_t a, int by)
{
    uint8_t *p = video(s, a, by);
    if (p) {
        return by == 1 ? *p : by == 2 ? lduw_le_p(p) : ldl_le_p(p);
    }
    a = mc_read(s, a & ~3u) >> (a & 3) * 8;
    return by == 4 ? a : a & ((1u << by * 8) - 1);
}

/* the brush at a pixel; false: the pixel stays */
static bool e2_brush(ATIVGAState *s, int x, int y, int by, uint32_t *P)
{
    uint32_t type = REG(0x16c4) >> 8 & 15, lsb = REG(0x16c4) >> 30 & 1, bit, i;
    int px = x + (REG(0x1474) & 31), py = y + (REG(0x1474) >> 8 & 31);

    switch (type) {
    case 0:
    case 1:
        i = REG(0x1480 + (py & 4)) >> (py & 3) * 8;
        bit = i >> (lsb ? px & 7 : 7 - (px & 7)) & 1;
        break;
    case 4:
    case 5:
        i = REG(0x1480);
        bit = i >> (py & 7) & 1;
        break;
    case 6:
    case 7:
    case 8:
    case 9:
        i = REG(0x1480 + (type < 8 ? 0 : (py & 31) * 4));
        px &= 31;
        bit = i >> (lsb ? px : px ^ 7) & 1;
        break;
    case 10:
        i = ((py & 7) * 8 + (px & 7)) * by;
        *P = REG(0x1480 + (i & ~3)) >> (i & 3) * 8;
        return true;
    case 13:
    case 14:
        *P = REG(0x147c);
        return true;
    case 15:
        *P = 0;
        return true;
    default:
        qemu_log_mask(LOG_UNIMP, "r100: brush %u\n", type);
        return false;
    }
    *P = bit ? REG(0x147c) : REG(0x1478);
    return bit || !(type & 1);
}

static void e2_put(ATIVGAState *s, int x, int y, uint32_t S, bool stay)
{
    uint32_t tl = REG(0x16ec), br = REG(0x16f0), v = 0, D, P;
    int by = e2_by(REG(0x16c4) & 15), i;
    uint32_t a = e2.dst + y * e2.dpitch + x * by;
    uint32_t cmp = REG(0x15c0), all = by == 4 ? ~0u : (1u << by * 8) - 1, m, wm;
    uint8_t rop = REG(0x16c8) >> 16, *d;

    if (stay || x < (int)(tl & 0x3fff) || y < (int)(tl >> 16 & 0x3fff) ||
        x >= (int)(br & 0x3fff) || y >= (int)(br >> 16 & 0x3fff)) {
        return;
    }
    if (!e2_brush(s, x, y, by, &P)) {
        return;
    }
    d = video(s, a, by);
    if (!d) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: 2D outside vram, %08x\n", a);
        return;
    }
    D = by == 1 ? *d : by == 2 ? lduw_le_p(d) : ldl_le_p(d);
    if (cmp & 0x707) {
        m = REG(0x15cc) & all;
        for (i = 0; i < 2; i++) {
            uint32_t f = cmp >> i * 8 & 7;
            uint32_t c = i ? D : S, k = REG(i ? 0x15c8 : 0x15c4);
            if (f == 1 || (f == 4 && ((c ^ k) & m) == 0) || (f == 5 && ((c ^ k) & m))) {
                return;
            }
        }
    }
    for (i = 0; i < 8; i++) {
        if (rop >> i & 1) {
            v |= (i & 4 ? P : ~P) & (i & 2 ? S : ~S) & (i & 1 ? D : ~D);
        }
    }
    wm = REG(0x16cc);
    v = (v & wm) | (D & ~wm);
    memcpy(d, &(uint32_t){ cpu_to_le32(v) }, by);
}

static void e2_blit(ATIVGAState *s)
{
    uint32_t dt = REG(0x16c4), mix = REG(0x16c8), po = REG(0x1428), S = 0;
    int by = e2_by(dt & 15), x, y;
    bool l2r = REG(0x16c0) & 1, t2b = REG(0x16c0) & 2, stay = false;
    uint8_t rop = mix >> 16;
    uint32_t pitch = e2.spitch, from = e2.src;

    if (!by) {
        qemu_log_mask(LOG_UNIMP, "r100: 2D of type %08x\n", dt);
        return;
    }
    if ((mix >> 8 & 7) == 3 || (mix >> 8 & 7) == 4) {
        e2.hx = e2.hy = 0;
        e2.host = e2.w && e2.h;
        return;
    }
    for (y = 0; y < e2.h; y++) {
        int r = t2b ? y : -y;
        for (x = 0; x < e2.w; x++) {
            int c = l2r ? x : -x;
            if ((rop >> 2 ^ rop) & 0x33) {
                if ((dt >> 16 & 3) == 3) {
                    S = e2_get(s, from + (e2.sy + r) * pitch + (e2.sx + c) * by, by);
                } else {
                    int k = e2.sx + c;
                    S = e2_get(s, from + (e2.sy + r) * pitch + (k >> 3), 1);
                    S = S >> (dt & BIT(30) ? k & 7 : 7 - (k & 7)) & 1;
                    stay = !S && (dt >> 16 & 1);
                    S = S ? REG(0x15d8) : REG(0x15dc);
                }
            }
            e2_put(s, e2.dx + c, e2.dy + r, S, stay);
        }
    }
    memory_region_set_dirty(&s->vga.vram, 0, s->vga.vram_size);
}

static void e2_step(ATIVGAState *s, uint32_t S, bool stay)
{
    e2_put(s, e2.dx + e2.hx, e2.dy + e2.hy, S, stay);
    if (++e2.hx == e2.w) {
        e2.hx = 0;
        e2.hy++;
    }
}

static void e2_host(ATIVGAState *s, uint32_t data)
{
    uint32_t dt = REG(0x16c4);
    int row = e2.hy, i, by = e2_by(dt & 15);

    if (!e2.host) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: host data without a blit\n");
        return;
    }
    if ((dt >> 16 & 3) == 3) {
        for (i = 0; i < 4 / by && e2.hy == row; i++) {
            e2_step(s, by == 4 ? data : data >> i * by * 8, false);
        }
    } else {
        bool packed = (REG(0x16c8) >> 8 & 7) == 4;      /* rows begin at bytes */
        for (i = 0; i < 32 && (e2.hy == row || packed) && e2.hy < e2.h; i++) {
            bool bit = data >> (dt & BIT(30) ? i : i ^ 7) & 1;
            e2_step(s, REG(bit ? 0x15d8 : 0x15dc), !bit && (dt >> 16 & 1));
            if (packed && !e2.hx) {
                i |= 7;
            }
        }
    }
    if (e2.hy >= e2.h) {
        e2.host = false;
        memory_region_set_dirty(&s->vga.vram, 0, s->vga.vram_size);
    }
}

/* the registers of the 2D engine; false: another one */
static bool e2_write(ATIVGAState *s, hwaddr a, uint32_t v)
{
    int lo = v & 0x3fff, hi = v >> 16 & 0x3fff;
#define SGN(q) ((int)((q) << 18) >> 18)
    REG(a) = v;
    switch (a) {
    case 0x146c: gui_cntl(s, v); return true;
    case 0x1428: e2.src = v << 10; e2.spitch = (v >> 22 & 0xff) * 64; return true;
    case 0x142c: e2.dst = v << 10; e2.dpitch = (v >> 22 & 0xff) * 64; return true;
    case 0x1404: e2.dst = v; return true;
    case 0x1408: e2.dpitch = v & 0x3fff; return true;
    case 0x15ac: e2.src = v; return true;
    case 0x15b0: e2.spitch = v & 0x3fff; return true;
    case 0x1414: e2.sx = SGN(lo); return true;
    case 0x1418: e2.sy = SGN(lo); return true;
    case 0x141c: e2.dx = SGN(lo); return true;
    case 0x1420: e2.dy = SGN(lo); return true;
    case 0x1434: e2.sx = SGN(lo); e2.sy = SGN(hi); return true;
    case 0x1590: e2.sx = SGN(hi); e2.sy = SGN(lo); return true;
    case 0x1438: e2.dx = SGN(lo); e2.dy = SGN(hi); return true;
    case 0x1594: e2.dx = SGN(hi); e2.dy = SGN(lo); return true;
    case 0x143c: e2.w = lo; e2.h = hi; e2_blit(s); return true;
    case 0x1598: e2.w = hi; e2.h = lo; e2_blit(s); return true;
    case 0x1588: e2.dx = SGN(lo); e2.w = hi; e2_blit(s); return true;
    case 0x158c: e2.w = lo; return true;
    case 0x15a0: e2.dy = SGN(lo); e2.h = hi; e2_blit(s); return true;
    case 0x16d0: REG(0x16c0) = (REG(0x16c0) & ~3u) | v >> 31 | (v >> 15 & 1) << 1; return true;
    case 0x1640: REG(0x16ec) = (REG(0x16ec) & 0x3fff0000) | lo; return true;
    case 0x1648: REG(0x16ec) = (REG(0x16ec) & 0x3fff) | lo << 16; return true;
    case 0x1644: REG(0x16f0) = (REG(0x16f0) & 0x3fff0000) | lo; return true;
    case 0x164c: REG(0x16f0) = (REG(0x16f0) & 0x3fff) | lo << 16; return true;
    case 0x17c0 ... 0x17e0: e2_host(s, v); return true;
    case 0x1474: case 0x1478: case 0x147c:
    case 0x1480 ... 0x157c: case 0x15c0 ... 0x15cc: case 0x15d8: case 0x15dc:
    case 0x16c0 ... 0x16cc: case 0x16e0: case 0x16e8: case 0x16ec: case 0x16f0:
        return true;
    }
    return false;
}

/* a packet that draws: registers, the brush, then rectangles */
static bool e2_packet(ATIVGAState *s, uint32_t op, uint32_t *d, uint32_t n)
{
    static const uint8_t brush[16] = { 4, 3, 0, 0, 3, 2, 3, 2, 34, 33, 0, 0, 0, 1, 1, 0 };
    uint32_t c = d[0], b = c >> 4 & 15, i = 1, k;
#define TAKE(r) do { if (i < n) { e2_write(s, r, d[i++]); } } while (0)
    int by = e2_by(c >> 8 & 15);

    e2_write(s, 0x146c, c);
    if (c & 1) {
        TAKE(0x1428);
    }
    if (c & 2) {
        TAKE(0x142c);
    }
    if (c & 4) {
        TAKE(0x16f4);
    }
    if (c & 8) {
        TAKE(0x16ec);
        TAKE(0x16f0);
    }
    if (b == 10) {
        for (k = 0; k < 16 * by; k++) {
            TAKE(0x1480 + k * 4);
        }
    } else if (brush[b]) {
        k = brush[b];
        if (!(b & 1)) {
            TAKE(0x1478);
            k--;
        }
        TAKE(0x147c);
        for (k--; k; k--) {
            TAKE(0x1480 + (brush[b] - (b & 1 ? 1 : 2) - k) * 4);
        }
    }
    REG(0x16c0) |= 3;
    switch (op) {
    case 0x91:                          /* PAINT: y before x, height before width */
        while (i + 1 < n) {
            TAKE(0x1438);
            TAKE(0x143c);
        }
        break;
    case 0x9a:                          /* PAINT_MULTI: the other way round */
        while (i + 1 < n) {
            TAKE(0x1594);
            TAKE(0x1598);
        }
        break;
    case 0x92:                          /* BITBLT, BITBLT_MULTI */
    case 0x9b:
        while (i + 2 < n) {
            TAKE(0x1590);
            TAKE(0x1594);
            TAKE(0x1598);
        }
        break;
    case 0x9c:                          /* TRANS_BITBLT */
        TAKE(0x15c0);
        TAKE(0x15c4);
        TAKE(0x15c8);
        while (i + 2 < n) {
            TAKE(0x1590);
            TAKE(0x1594);
            TAKE(0x1598);
        }
        break;
    case 0x94:                          /* HOSTDATA_BLT */
        TAKE(0x15d8);
        TAKE(0x15dc);
        TAKE(0x1438);
        TAKE(0x143c);
        i++;
        while (i < n) {
            if (!e2.host) {
                break;
            }
            TAKE(0x17c0);
        }
        e2.host = false;
        break;
    default:
        return false;
    }
    if (i != n) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: packet %02x cntl %08x: %u of %u\n", op, c, i, n);
    }
    return true;
}

/* ------------------------------------------------- the command processor */

#define CP_RB_BASE      0x0700
#define CP_RB_CNTL      0x0704
#define CP_RB_RPTR      0x0710
#define CP_RB_WPTR      0x0714
#define CP_RB_RPTR_WR   0x071c
#define CP_CSQ_CNTL     0x0740
#define CP_ME_RAM_DATAL 0x07e0

#define CP_IB_BASE      0x0738
#define CP_IB_BUFSZ     0x073c

/* 3D_LOAD_VBPNTR: up to 12 arrays, their dwords and strides */
static struct { uint32_t n, addr[12]; uint8_t size[12], stride[12]; } vb;

static void load_arrays(const uint32_t *d, uint32_t n)
{
    uint32_t i, k;

    vb.n = MIN(d[0] & 0x1f, 12);
    for (i = 0, k = 1; i < vb.n && k + 1 < n; i++) {
        uint32_t c = d[k];
        vb.size[i] = c >> (i & 1) * 16;
        vb.stride[i] = c >> ((i & 1) * 16 + 8);
        vb.addr[i] = d[k + 1 + (i & 1)];
        k += i & 1 ? 3 : 0;
    }
}

/* vertices from the arrays, in turn or with 16 bit indices */
static void draw_arrays(ATIVGAState *s, uint32_t fmt, uint32_t cntl,
                        const uint32_t *idx, uint32_t nidx)
{
    uint32_t n = cntl >> 16, i, a, k, size = 0;
    g_autofree uint32_t *b = NULL;
    uint32_t *p;

    for (a = 0; a < vb.n; a++) {
        size += vb.size[a];
    }
    if (size != vertex_dwords(fmt) || (idx && nidx < (n + 1) / 2)) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: arrays of %u dwords for fmt %08x, %u indices in %u\n",
                      size, fmt, n, nidx);
        return;
    }
    if (getenv("R100_NODRAW")) {
        return;
    }
    p = b = g_new(uint32_t, n * size + 1);
    for (i = 0; i < n; i++) {
        uint32_t v = idx ? idx[i / 2] >> (i & 1) * 16 & 0xffff : i;
        for (a = 0; a < vb.n; a++) {
            for (k = 0; k < vb.size[a]; k++) {
                *p++ = mc_read(s, vb.addr[a] + (v * vb.stride[a] + k) * 4);
            }
        }
    }
    draw(s, fmt, (cntl & ~0xb0u) | 0x30, b, n * size);
}

/* 3D_CLEAR_ZMASK: tiles of 16 x 16 pixels get RB3D_DEPTHCLEARVALUE */
static void clear_zmask(ATIVGAState *s, uint32_t first, uint32_t count)
{
    uint32_t z = REG(0x3230), i, n = REG(RB3D_ZSTENCILCNTL) & 15;
    uint32_t by = n == 0 || n == 7 ? 2 : 4, size = count * 256 * by;
    uint8_t *p = video(s, REG(RB3D_DEPTHOFFSET) + first * 256 * by, size);

    if (!p || getenv("R100_NODRAW")) {
        return;
    }
    for (i = 0; i < size; i += by) {
        memcpy(p + i, &z, by);
    }
}

/* one packet, n dwords after its header */
static void cp_packet(ATIVGAState *s, uint32_t h, uint32_t *d, uint32_t n)
{
    uint32_t i, op = h >> 8 & 0xff;

    if (h >> 30 == 0) {
        for (i = 0; i < n; i++) {
            uint32_t r = (h & 0x1fff) * 4 + (h & BIT(15) ? 0 : i * 4);
            ati_r100_mmio(s, r, d[i]);
        }
    } else if (h >> 30 == 1) {
        ati_r100_mmio(s, (h & 0x7ff) * 4, d[0]);
        ati_r100_mmio(s, (h >> 11 & 0x7ff) * 4, d[1]);
    } else if (op == 0x29 && n >= 2) {
        draw(s, d[0], d[1], d + 2, n - 2);
    } else if (op == 0x2f && n >= 3) {
        load_arrays(d, n);
    } else if (op == 0x2f) {
        return;                         /* arrays off */
    } else if (op == 0x28 && n >= 2) {
        draw_arrays(s, d[0], d[1], NULL, 0);
    } else if (op == 0x2a && n >= 2) {
        draw_arrays(s, d[0], d[1], d + 2, n - 2);
    } else if (op == 0x32 && n >= 2) {
        clear_zmask(s, d[0], d[1]);
    } else if (op >= 0x90 && e2_packet(s, op, d, n)) {
        return;
    } else if (op != 0x10 && op != 0x26) {
        qemu_log_mask(LOG_GUEST_ERROR, "r100: packet %08x\n", h);
    }
}

/* the indirect buffer */
static void cp_indirect(ATIVGAState *s, uint32_t dwords)
{
    uint32_t base = REG(CP_IB_BASE), i = 0, k, n, h;
    g_autofree uint32_t *d = g_new(uint32_t, 0x4000);

    while (i < dwords) {
        h = mc_read(s, base + i++ * 4);
        if (h >> 30 == 2) {
            continue;
        }
        n = h >> 30 == 1 ? 2 : (h >> 16 & 0x3fff) + 1;
        if (n > dwords - i) {
            qemu_log_mask(LOG_GUEST_ERROR, "r100: packet %08x is cut\n", h);
            return;
        }
        for (k = 0; k < n; k++) {
            d[k] = mc_read(s, base + i++ * 4);
        }
        cp_packet(s, h, d, n);
    }
}

static void cp_run(ATIVGAState *s)
{
    uint32_t mask = (2u << (REG(CP_RB_CNTL) & 63)) - 1, mode;
    uint32_t base = REG(CP_RB_BASE), wptr = REG(CP_RB_WPTR) & mask;
    g_autofree uint32_t *d = NULL;

    mode = REG(CP_CSQ_CNTL) >> 28;
    if ((mode != 2 && mode != 4 && mode != 8) || getenv("R100_NOCP")) {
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
        n = h >> 30 == 1 ? 2 : (h >> 16 & 0x3fff) + 1;
        if (n > ((wptr - s->rptr) & mask)) {
            qemu_log_mask(LOG_GUEST_ERROR, "r100: packet %08x is cut\n", h);
            s->rptr = wptr;
            return;
        }
        for (i = 0; i < n; i++) {
            d[i] = NEXT();
        }
#undef NEXT
        cp_packet(s, h, d, n);
    }
    if (!(REG(CP_RB_CNTL) & BIT(27)) && REG(0x070c)) {      /* CP_RB_RPTR_ADDR */
        uint32_t v = cpu_to_le32(s->rptr);
        pci_dma_write(&s->dev, REG(0x070c) & ~3u, &v, 4);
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

/* CLOCK_CNTL_INDEX and _DATA: the PLL's registers. The test counter runs,
 * ATI's BIOS waits for it. */
bool ati_r100_pll(ATIVGAState *s, hwaddr addr, uint64_t *val, unsigned size,
                  bool write)
{
    /* as ATI's BIOS leaves them: 27 MHz / 12, memory and engine 166 MHz */
    static uint32_t pll[64] = { [0x02] = 0x0000a300, [0x03] = 0x000c, [0x04] = 0x000300b2,
        [0x05] = 0x000300b2, [0x06] = 0x000300b2, [0x07] = 0x000300b2, [0x08] = 0x00c3,
        [0x0a] = 0x0025250c, [0x0c] = 0x0000a300, [0x0d] = 0x1, [0x0e] = 0x0000a300,
        [0x12] = 0x1, [0x2b] = 0x000c };
    static uint32_t index, count;
    const int bit = (addr & 3) * 8;
    const uint32_t mask = (size == 4 ? ~0u : (1u << size * 8) - 1) << bit;
    uint32_t *r;

    if (addr < CLOCK_CNTL_INDEX || addr >= CLOCK_CNTL_DATA + 4) {
        return false;
    }
    r = addr < CLOCK_CNTL_DATA ? &index : &pll[index & 63];
    if (write) {
        if (r == &index || index & BIT(7)) {
            *r = (*r & ~mask) | ((uint32_t)*val << bit & mask);
        }
    } else {
        uint32_t v = *r;
        if (r != &index && (index & 63) == 0x13) {
            v = (v & 0xffffff) | (++count % 255 + 1) << 24;
        }
        if (r != &index && ((index & 63) == 3 || (index & 63) == 0x2b)) {
            v &= ~BIT(15);              /* an update of the dividers is over */
        }
        *val = (v & mask) >> bit;
    }
    return true;
}

/* true: handled here alone */
bool ati_r100_read(ATIVGAState *s, hwaddr addr, uint64_t *val)
{
    int64_t in;

    if (getenv("R100_MEM") && addr == CNFG_MEMSIZE) {
        *val = atoi(getenv("R100_MEM")) << 20;
        return true;
    }
    if (getenv("R100_MEM") && addr == CONFIG_APER_SIZE) {
        *val = s->vga.vram_size;
        return true;
    }
    switch (addr) {
    case 0x0210:                        /* CRTC_VLINE_CRNT_VLINE */
        frame_now(&in);
        *val = (uint32_t)(in * 525 / FRAME_NS) << 16;
        return true;
    case 0x03fc:                        /* CRTC2_STATUS */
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
    case 0x014c:                       /* MC_AGP_LOCATION */
    case 0x0170:                       /* AGP_BASE */
    case AIC_CNTL ... AIC_HI_ADDR:
    case CP_RB_BASE ... CP_RB_CNTL:
    case CP_RB_WPTR ... CP_CSQ_CNTL:
    case 0x15e0 ... 0x15f4:             /* scratch registers */
    case 0x1c14 ... 0x1e27:
        *val = REG(addr);
        return true;
    case 0x0790:                        /* DMA_GUI_STATUS, DMA_VID_STATUS: the */
        *val = 2;                       /* queues are empty, nothing is moved */
        return true;
    case 0x07b0:
        *val = 8;
        return true;
    }
    return false;
}

bool ati_r100_write(ATIVGAState *s, hwaddr addr, uint32_t data)
{
    int64_t in;

    switch (addr) {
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
    }
    if (addr >= 0x1404 && addr < 0x1800 && e2_write(s, addr, data)) {
        return true;
    }
    REG(addr) = data;
    switch (addr) {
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
    case 0x15e0 ... 0x15f4:             /* SCRATCH_UMSK and _ADDR */
        if (REG(0x0770) >> (addr - 0x15e0) / 4 & 1) {
            uint32_t v = cpu_to_le32(data);
            pci_dma_write(&s->dev, (REG(0x0774) & ~31u) + (addr - 0x15e0), &v, 4);
        }
        return true;
    case CP_IB_BUFSZ:
        cp_indirect(s, data & 0x7fffff);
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

static QEMUTimer *pciid_t;
static void id_on(void *o)              /* once the vgabios has started */
{
    ATIVGAState *s = o;
    pci_set_word(s->dev.config + PCI_DEVICE_ID, strtoul(getenv("R100_PCIID"), NULL, 16));
}
void ati_r100_init(ATIVGAState *s)
{
    if (getenv("R100_PCIID")) {
        pciid_t = timer_new_ms(QEMU_CLOCK_VIRTUAL, id_on, s);
        timer_mod(pciid_t, 700);
    }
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
    memset(s->r100, 0, sizeof(s->r100));
    memset(s->ov0, 0, sizeof(s->ov0));
    s->ov0_waits = s->ov0_shown = false;
    s->ov0_frame = 0;
    REG(BUS_CNTL) = BIT(6);
    REG(0x0144) = 0x01e21a2a;           /* memory timing; CAS latency 3 */
    REG(0x0158) = 0x00300031;
    if (getenv("R100_B1")) {
        s->regs.bios_scratch[1] = strtoul(getenv("R100_B1"), NULL, 16);
    }
}
