/* ATIM6GL.DLL: texture objects. A picture is turned into one of the chip's
 * formats when the program gives it and kept so in the computer's memory;
 * chip.c copies it to the video memory when it is drawn with.
 * SPDX-License-Identifier: MIT */
#include <mmintrin.h>
#include "gl.h"

/* ----------------------------------------------------- pixel formats */

int components(GLenum f)
{
    switch (f) {
    case GL_COLOR_INDEX: case GL_STENCIL_INDEX: case GL_DEPTH_COMPONENT: case GL_RED: case GL_GREEN: case GL_BLUE: case GL_ALPHA:
    case GL_LUMINANCE: case GL_INTENSITY: return 1;
    case GL_LUMINANCE_ALPHA: return 2;
    case GL_RGB: case GL_BGR_EXT: return 3;
    case GL_RGBA: case GL_BGRA_EXT: case GL_ABGR_EXT: return 4;
    }
    return 0;
}

/* bytes of a pixel of a packed type, else 0 */
static int packed(GLenum t)
{
    switch (t) {
    case GL_UNSIGNED_BYTE_3_3_2_EXT: case 0x8362: return 1;
    case GL_UNSIGNED_SHORT_4_4_4_4_EXT: case GL_UNSIGNED_SHORT_5_5_5_1_EXT:
    case 0x8363: case 0x8364: case 0x8365: case 0x8366: return 2;       /* 565, 565 rev, 4444 rev, 1555 rev */
    case GL_UNSIGNED_INT_8_8_8_8_EXT: case GL_UNSIGNED_INT_10_10_10_2_EXT: case 0x8367: case 0x8368: return 4;
    }
    return 0;
}
static int type_size(GLenum t)
{
    switch (t) {
    case GL_UNSIGNED_BYTE: case GL_BYTE: return 1;
    case GL_UNSIGNED_SHORT: case GL_SHORT: return 2;
    case GL_UNSIGNED_INT: case GL_INT: case GL_FLOAT: return 4;
    }
    return 0;
}

/* where the pixels of a picture lie. GL_BITMAP: pixel is 0, row in bytes */
BOOL picture_layout(const STORE *st, int w, GLenum format, GLenum type, DWORD *pixel, DWORD *row, DWORD *skip)
{
    int n = components(format), size = type_size(type), pk = packed(type), across = st->row > 0 ? st->row : w;
    DWORD a = (DWORD)st->align;
    if (type == GL_BITMAP) {
        *pixel = 0;
        *row = (((DWORD)across + 7) / 8 + a - 1) & ~(a - 1);
        *skip = (DWORD)st->skip_rows * *row;
        return format == GL_COLOR_INDEX || format == GL_STENCIL_INDEX;
    }
    if (!n || (!size && !pk))
        return FALSE;
    *pixel = (DWORD)(pk ? pk : n * size);
    *row = ((DWORD)across * *pixel + a - 1) & ~(a - 1);
    *skip = (DWORD)st->skip_rows * *row + (DWORD)st->skip_pixels * *pixel;
    return TRUE;
}

DWORD packed_size(int w, int h, GLenum format, GLenum type)
{
    STORE st = { .align = 1 };
    DWORD pixel, row, skip;
    return w > 0 && h > 0 && picture_layout(&st, w, format, type, &pixel, &row, &skip) ? row * (DWORD)h : 0;
}

static float number(const BYTE *p, GLenum type, int k, BOOL swap, BOOL whole)
{
    BYTE b[4];
    int size = type_size(type);
    p += k * size;
    if (swap && size > 1) {
        for (int i = 0; i < size; i++)
            b[i] = p[size - 1 - i];
        p = b;
    }
    switch (type) {
    case GL_UNSIGNED_BYTE: return whole ? *p : to_unit(*p);
    case GL_BYTE: return whole ? *(const signed char *)p : (2.0f * *(const signed char *)p + 1) / 255;
    case GL_UNSIGNED_SHORT: return whole ? *(const WORD *)p : (float)*(const WORD *)p / 65535;
    case GL_SHORT: return whole ? *(const short *)p : (2.0f * *(const short *)p + 1) / 65535;
    case GL_UNSIGNED_INT: return whole ? (float)*(const DWORD *)p : (float)((double)*(const DWORD *)p / 4294967295.0);
    case GL_INT: return whole ? (float)*(const int *)p : (float)((2.0 * *(const int *)p + 1) / 4294967295.0);
    case GL_FLOAT: return *(const float *)p;
    }
    return 0;
}

static void unpacked(float *c, const BYTE *p, GLenum type, BOOL swap)
{
    static const struct { WORD type; BYTE n[4]; BOOL reversed; } t[] = {
        { GL_UNSIGNED_BYTE_3_3_2_EXT, { 3, 3, 2, 0 }, 0 }, { 0x8362, { 3, 3, 2, 0 }, 1 }, { 0x8363, { 5, 6, 5, 0 }, 0 },
        { 0x8364, { 5, 6, 5, 0 }, 1 }, { GL_UNSIGNED_SHORT_4_4_4_4_EXT, { 4, 4, 4, 4 }, 0 }, { 0x8365, { 4, 4, 4, 4 }, 1 },
        { GL_UNSIGNED_SHORT_5_5_5_1_EXT, { 5, 5, 5, 1 }, 0 }, { 0x8366, { 5, 5, 5, 1 }, 1 }, { GL_UNSIGNED_INT_8_8_8_8_EXT, { 8, 8, 8, 8 }, 0 },
        { 0x8367, { 8, 8, 8, 8 }, 1 }, { GL_UNSIGNED_INT_10_10_10_2_EXT, { 10, 10, 10, 2 }, 0 }, { 0x8368, { 10, 10, 10, 2 }, 1 } };
    int size = packed(type), at;
    DWORD v = 0;
    for (int i = 0; i < size; i++)
        v |= (DWORD)p[swap ? size - 1 - i : i] << 8 * i;
    for (int i = 0; i < COUNT(t); i++)
        if (t[i].type == type) {
            at = t[i].reversed ? 0 : 8 * size;
            for (int k = 0; k < 4; k++) {
                int n = t[i].n[k];
                if (!n)
                    continue;
                if (!t[i].reversed)
                    at -= n;
                c[k] = (float)(v >> at & ((1u << n) - 1)) / (float)((1u << n) - 1);
                if (t[i].reversed)
                    at += n;
            }
        }
}

static BOOL plain_transfer(void)
{
    const STATE *s = &gc->s;
    for (int i = 0; i < 4; i++)
        if (s->pixel.scale[i] != 1 || s->pixel.bias[i] != 0)
            return FALSE;
    return !s->pixel.map_color;
}

/* One row to RGBA; first: the bit in the first byte, for GL_BITMAP. */
static void unpack_row(BYTE *to, const BYTE *p, int w, GLenum format, GLenum type, int first, DWORD pixel)
{
    BOOL plain = plain_transfer();
    if (plain && type == GL_UNSIGNED_BYTE && format != GL_COLOR_INDEX) {
        switch (format) {
        case GL_RGBA: CopyMemory(to, p, (DWORD)w * 4); return;
        case GL_RGB:
            for (; w--; to += 4, p += 3) to[0] = p[0], to[1] = p[1], to[2] = p[2], to[3] = 255;
            return;
        case GL_BGRA_EXT:
            for (; w--; to += 4, p += 4) to[0] = p[2], to[1] = p[1], to[2] = p[0], to[3] = p[3];
            return;
        case GL_BGR_EXT:
            for (; w--; to += 4, p += 3) to[0] = p[2], to[1] = p[1], to[2] = p[0], to[3] = 255;
            return;
        case GL_LUMINANCE: case GL_INTENSITY:
            for (; w--; to += 4, p++) to[0] = to[1] = to[2] = *p, to[3] = format == GL_INTENSITY ? *p : 255;
            return;
        case GL_LUMINANCE_ALPHA:
            for (; w--; to += 4, p += 2) to[0] = to[1] = to[2] = p[0], to[3] = p[1];
            return;
        case GL_ALPHA:
            for (; w--; to += 4, p++) to[0] = to[1] = to[2] = 0, to[3] = *p;
            return;
        }
    }
    for (int i = 0; i < w; i++, to += 4, p += pixel) {
        float c[4] = { 0, 0, 0, 1 };
        BOOL swap = gc->unpack.swap;
        const STATE *s = &gc->s;
        if (format == GL_COLOR_INDEX) {
            int x;
            if (type == GL_BITMAP) {
                int bit = first + i;
                x = p[bit >> 3] >> (gc->unpack.lsb ? bit & 7 : 7 - (bit & 7)) & 1;
            } else
                x = iround(number(p, type, 0, swap, TRUE));
            x = (s->pixel.ishift >= 0 ? x << s->pixel.ishift : x >> -s->pixel.ishift) + s->pixel.ioffset;
            for (int k = 0; k < 4; k++)
                c[k] = gc->map[GL_PIXEL_MAP_I_TO_R - GL_PIXEL_MAP_I_TO_I + (DWORD)k]
                              [x & (gc->nmap[GL_PIXEL_MAP_I_TO_R - GL_PIXEL_MAP_I_TO_I + (DWORD)k] - 1)];
        } else {
            if (packed(type))
                unpacked(c, p, type, swap);
            else
                for (int k = 0; k < components(format); k++)
                    c[k] = number(p, type, k, swap, FALSE);
            switch (format) {
            case GL_BGRA_EXT: case GL_BGR_EXT: { float t = c[0]; c[0] = c[2]; c[2] = t; break; }
            case GL_ABGR_EXT: { float t = c[0], u = c[1]; c[0] = c[3]; c[1] = c[2]; c[2] = u; c[3] = t; break; }
            case GL_LUMINANCE: c[1] = c[2] = c[0]; break;
            case GL_INTENSITY: c[1] = c[2] = c[3] = c[0]; break;
            case GL_LUMINANCE_ALPHA: c[3] = c[1]; c[1] = c[2] = c[0]; break;
            case GL_ALPHA: c[3] = c[0]; c[0] = 0; break;
            case GL_GREEN: c[1] = c[0]; c[0] = 0; break;
            case GL_BLUE: c[2] = c[0]; c[0] = 0; break;
            }
            if (!plain)
                for (int k = 0; k < 4; k++) {
                    c[k] = c[k] * s->pixel.scale[k] + s->pixel.bias[k];
                    if (s->pixel.map_color) {
                        int m = GL_PIXEL_MAP_R_TO_R - GL_PIXEL_MAP_I_TO_I + k;
                        float x = c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k];
                        c[k] = gc->map[m][iround(x * (float)(gc->nmap[m] - 1))];
                    }
                }
        }
        for (int k = 0; k < 4; k++)
            to[k] = (BYTE)unit_byte(c[k]);
    }
}

BYTE *unpack_picture(int w, int h, GLenum format, GLenum type, const void *data)
{
    DWORD pixel, row, skip;
    BYTE *out;
    if (!picture_layout(&gc->unpack, w, format, type, &pixel, &row, &skip)) {
        error(GL_INVALID_ENUM);
        return NULL;
    }
    if (!(out = get((DWORD)w * (DWORD)h * 4 + 4))) {
        error(GL_OUT_OF_MEMORY);
        return NULL;
    }
    if (data)
        for (int y = 0; y < h; y++)
            unpack_row(out + (DWORD)(y * w) * 4, (const BYTE *)data + skip + (DWORD)y * row, w, format, type,
                       type == GL_BITMAP ? gc->unpack.skip_pixels : 0, pixel);
    return out;
}

/* a row for glReadPixels and glGetTexImage */
void pack_row(BYTE *to, const BYTE *rgba, int n, GLenum format, GLenum type)
{
    static const BYTE order[][4] = { { 0, 1, 2, 3 }, { 2, 1, 0, 3 }, { 3, 2, 1, 0 } };
    const BYTE *o = order[format == GL_BGRA_EXT || format == GL_BGR_EXT ? 1 : format == GL_ABGR_EXT ? 2 : 0];
    int count = components(format), size = type_size(type);
    if (type == GL_UNSIGNED_BYTE && format == GL_RGBA) {
        CopyMemory(to, rgba, (DWORD)n * 4);
        return;
    }
    for (int i = 0; i < n; i++, rgba += 4) {
        BYTE c[4];
        switch (format) {
        case GL_LUMINANCE: case GL_LUMINANCE_ALPHA: {
            int l = rgba[0] + rgba[1] + rgba[2];
            c[0] = (BYTE)(l > 255 ? 255 : l);
            c[1] = rgba[3];
            break;
        }
        case GL_RED: c[0] = rgba[0]; break;
        case GL_GREEN: c[0] = rgba[1]; break;
        case GL_BLUE: c[0] = rgba[2]; break;
        case GL_ALPHA: c[0] = rgba[3]; break;
        default:
            for (int k = 0; k < 4; k++)
                c[k] = rgba[o[k]];
        }
        switch (type) {
        case 0x8363: *(WORD *)to = (WORD)(c[0] >> 3 << 11 | c[1] >> 2 << 5 | c[2] >> 3); to += 2; continue;
        case 0x8367: *(DWORD *)to = (DWORD)(c[0] | c[1] << 8 | c[2] << 16) | (DWORD)c[3] << 24; to += 4; continue;
        case GL_UNSIGNED_SHORT_4_4_4_4_EXT: *(WORD *)to = (WORD)(c[0] >> 4 << 12 | c[1] >> 4 << 8 | c[2] >> 4 << 4 | c[3] >> 4); to += 2; continue;
        case GL_UNSIGNED_SHORT_5_5_5_1_EXT: *(WORD *)to = (WORD)(c[0] >> 3 << 11 | c[1] >> 3 << 6 | c[2] >> 3 << 1 | c[3] >> 7); to += 2; continue;
        }
        for (int k = 0; k < count; k++, to += size)
            switch (type) {
            case GL_UNSIGNED_BYTE: *to = c[k]; break;
            case GL_BYTE: *to = c[k] >> 1; break;
            case GL_UNSIGNED_SHORT: *(WORD *)to = (WORD)(c[k] * 257); break;
            case GL_SHORT: *(WORD *)to = (WORD)(c[k] * 257 >> 1); break;
            case GL_UNSIGNED_INT: *(DWORD *)to = c[k] * 0x1010101u; break;
            case GL_INT: *(DWORD *)to = c[k] * 0x1010101u >> 1; break;
            case GL_FLOAT: *(float *)to = to_unit(c[k]); break;
            }
    }
}

/* ---------------------------------------------------- the chip's formats */

/* ---- pixels of four bytes into the chip's formats by MMX, which all
 * processors of the laptops with this chip have; four at a time */

static BOOL has_mmx(void)
{
    static signed char yes = -1;
    if (yes < 0) {
        DWORD a = 1, b, c, d;           /* every one that runs this has CPUID */
        __asm__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
        yes = (signed char)(d >> 23 & 1);
    }
    return yes;
}

/* Red and blue are multiplied to their places before the shift. b_first: BGRA.
 * Returns how many are done. */
__attribute__((target("mmx"))) static int by_mmx(int format, BYTE *to, const BYTE *from, int n, BOOL b_first, BOOL opaque)
{
    const __m64 *s = (const __m64 *)from;
    __m64 *d = (__m64 *)to, keep, times, green, alpha, solid;
    int left, shift, high;

    if (n < 8 || !has_mmx())
        return 0;
    if (format == F_8888) {
        const __m64 rb = _mm_set1_pi32(0x00FF00FF), ag = _mm_set1_pi32((int)0xFF00FF00);
        solid = _mm_set1_pi32(opaque ? (int)0xFF000000 : 0);
        for (left = n / 2; left; left--) {
            __m64 v = *s++, x = _mm_and_si64(v, rb);
            if (!b_first)
                v = _mm_or_si64(_mm_and_si64(v, ag), _mm_or_si64(_mm_slli_pi32(x, 16), _mm_srli_pi32(x, 16)));
            *d++ = _mm_or_si64(v, solid);
        }
        _mm_empty();
        return n & ~1;
    }
    switch (format) {
    case F_565:  shift = 5; high = 0x2000; keep = _mm_set1_pi32(0x00F800F8); green = _mm_set1_pi32(0xFC00); break;
    case F_1555: shift = 6; high = 0x2000; keep = _mm_set1_pi32(0x00F800F8); green = _mm_set1_pi32(0xF800); break;
    case F_4444: shift = 8; high = 0x1000; keep = _mm_set1_pi32(0x00F000F0); green = _mm_set1_pi32(0xF000); break;
    default: return 0;
    }
    {
        const int low = format == F_565 ? 4 : format == F_1555 ? 8 : 16;
        times = _mm_set1_pi32(b_first ? high << 16 | low : low << 16 | high);
    }
    alpha = _mm_set1_pi32(format == F_565 || opaque ? 0 : format == F_1555 ? (int)0x80000000 : (int)0xF0000000);
    solid = _mm_set1_pi32(format == F_565 || !opaque ? 0 : format == F_1555 ? 0x8000 : 0xF000);
#define PAIR(v) \
    _mm_or_si64(_mm_srli_pi32(_mm_or_si64(_mm_madd_pi16(_mm_and_si64(v, keep), times), _mm_and_si64(v, green)), shift), \
                _mm_or_si64(_mm_srli_pi32(_mm_and_si64(v, alpha), 16), solid))
#define COLOURS(v) \
    _mm_srli_pi32(_mm_or_si64(_mm_madd_pi16(_mm_and_si64(v, keep), times), _mm_and_si64(v, green)), shift)
/* to two words with the sign, which the packing leaves as they are */
#define SIGNED(v) _mm_srai_pi32(_mm_slli_pi32(v, 16), 16)
    left = n / 4;
    if (format == F_565)
        for (; left; left--, s += 2) {
            __m64 v = s[0], w = s[1];
            v = COLOURS(v);
            w = COLOURS(w);
            *d++ = _mm_packs_pi32(SIGNED(v), SIGNED(w));
        }
    else
        for (; left; left--, s += 2) {
            __m64 v = s[0], w = s[1];
            v = PAIR(v);
            w = PAIR(w);
            *d++ = _mm_packs_pi32(SIGNED(v), SIGNED(w));
        }
#undef PAIR
#undef COLOURS
#undef SIGNED
    _mm_empty();
    return n & ~3;
}

void to_format(int format, BYTE *to, const BYTE *c, int n)
{
    const int done = by_mmx(format, to, c, n, FALSE, FALSE);
    to += done * F_BYTES(format);
    c += done * 4;
    n -= done;
    WORD *w = (WORD *)to;
    DWORD *d = (DWORD *)to;
    switch (format) {
    case F_565:
        for (; n--; c += 4) *w++ = (WORD)(c[0] >> 3 << 11 | c[1] >> 2 << 5 | c[2] >> 3);
        break;
    case F_1555:
        for (; n--; c += 4) *w++ = (WORD)(c[3] >> 7 << 15 | c[0] >> 3 << 10 | c[1] >> 3 << 5 | c[2] >> 3);
        break;
    case F_4444:
        for (; n--; c += 4) *w++ = (WORD)(c[3] >> 4 << 12 | c[0] >> 4 << 8 | c[1] >> 4 << 4 | c[2] >> 4);
        break;
    case F_8888:
        for (; n--; c += 4) *d++ = (DWORD)c[3] << 24 | (DWORD)c[0] << 16 | (DWORD)c[1] << 8 | c[2];
        break;
    case F_L8:
        for (; n--; c += 4) *to++ = c[0];
        break;
    case F_A8:
        for (; n--; c += 4) *to++ = c[3];
        break;
    case F_A8L8:
        for (; n--; c += 4) *w++ = (WORD)(c[3] << 8 | c[0]);
        break;
    }
}

void from_format(int format, BYTE *c, const BYTE *from, int n, const TEX *t)
{
    const WORD *w = (const WORD *)from;
    const DWORD *d = (const DWORD *)from;
/* rounded, as ATI's driver has them */
#define UP5(v) (BYTE)((((v) & 31) * 527 + 23) >> 6)
#define UP6(v) (BYTE)((((v) & 63) * 259 + 33) >> 6)
    for (; n--; c += 4)
        switch (format) {
        case F_565: c[0] = UP5(*w >> 11); c[1] = UP6(*w >> 5); c[2] = UP5(*w); c[3] = 255; w++; break;
        case F_1555: c[0] = UP5(*w >> 10); c[1] = UP5(*w >> 5); c[2] = UP5(*w); c[3] = *w >> 15 ? 255 : 0; w++; break;
        case F_4444: c[0] = (BYTE)((*w >> 8 & 15) * 17); c[1] = (BYTE)((*w >> 4 & 15) * 17); c[2] = (BYTE)((*w & 15) * 17);
            c[3] = (BYTE)((*w >> 12) * 17); w++; break;
        case F_8888: c[0] = (BYTE)(*d >> 16); c[1] = (BYTE)(*d >> 8); c[2] = (BYTE)*d; c[3] = (BYTE)(*d >> 24); d++; break;
        case F_L8: c[0] = c[1] = c[2] = *from++; c[3] = 255; break;
        case F_A8: c[0] = c[1] = c[2] = c[3] = *from++; break;
        case F_A8L8: c[0] = c[1] = c[2] = (BYTE)*w; c[3] = (BYTE)(*w >> 8); w++; break;
        case F_P8: CopyMemory(c, (shared_palette(t) ? gc->pal : t->pal)[*from++], 4); break;
        }
}

/* what a texture of this kind is for the environment, 0: unknown */
static GLenum base_of(GLint f)
{
    switch (f) {
    case 1: case GL_COMPRESSED_LUMINANCE_ARB: case GL_LUMINANCE: case GL_LUMINANCE4: case GL_LUMINANCE8: case GL_LUMINANCE12: case GL_LUMINANCE16: return GL_LUMINANCE;
    case 2: case GL_COMPRESSED_LUMINANCE_ALPHA_ARB: case GL_LUMINANCE_ALPHA: case GL_LUMINANCE4_ALPHA4: case GL_LUMINANCE6_ALPHA2: case GL_LUMINANCE8_ALPHA8:
    case GL_LUMINANCE12_ALPHA4: case GL_LUMINANCE12_ALPHA12: case GL_LUMINANCE16_ALPHA16: return GL_LUMINANCE_ALPHA;
    case 3: case GL_COMPRESSED_RGB_ARB: case GL_COMPRESSED_RGB_S3TC_DXT1_EXT: case GL_RGB: case GL_R3_G3_B2: case GL_RGB4: case GL_RGB5: case GL_RGB8: case GL_RGB10: case GL_RGB12: case GL_RGB16:
    case GL_COLOR_INDEX8_EXT: case GL_COLOR_INDEX4_EXT: case GL_COLOR_INDEX2_EXT: case GL_COLOR_INDEX1_EXT: return GL_RGB;
    case 4: case GL_COMPRESSED_RGBA_ARB: case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT: case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
    case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT: case GL_RGBA: case GL_RGBA2: case GL_RGBA4: case GL_RGB5_A1: case GL_RGBA8: case GL_RGB10_A2: case GL_RGBA12: case GL_RGBA16:
        return GL_RGBA;
    case GL_ALPHA: case GL_COMPRESSED_ALPHA_ARB: case GL_ALPHA4: case GL_ALPHA8: case GL_ALPHA12: case GL_ALPHA16: return GL_ALPHA;
    case GL_INTENSITY: case GL_COMPRESSED_INTENSITY_ARB: case GL_INTENSITY4: case GL_INTENSITY8: case GL_INTENSITY12: case GL_INTENSITY16: return GL_INTENSITY;
    }
    return 0;
}

/* small: one without other levels, as light maps are. Dark greys of 5 and 6
 * bits have a tint, which light spreads over whole walls. */
static int format_for(GLint internal, GLenum base, BOOL small)
{
    BOOL deep = gc->win && gc->win->bpp == 32;
    if (base == GL_LUMINANCE && chip.can & CAN_L8)
        return F_L8;
    if ((base == GL_ALPHA || base == GL_INTENSITY) && chip.can & CAN_A8)
        return F_A8;                    /* the chip gives the alpha for the colours too */
    if (base == GL_LUMINANCE_ALPHA && chip.can & CAN_A8L8)
        return F_A8L8;
    if (internal == GL_RGB5_A1)
        return F_1555;
    if (internal == GL_RGBA4 || internal == GL_RGBA2)
        return F_4444;
    if (internal == GL_RGB5 || internal == GL_RGB4 || internal == GL_R3_G3_B2)
        return F_565;
    if (internal == GL_RGB8 || internal == GL_RGBA8)
        return F_8888;                  /* a program that asks for the bits gets them */
    if (base == GL_RGB || base == GL_LUMINANCE)
        return deep || (small && (internal == GL_RGB || internal == 3 || internal == GL_LUMINANCE || internal == 1)) ? F_8888 : F_565;
    return deep ? F_8888 : F_4444;
}

/* the colour that the chip multiplies: GL_ALPHA leaves the vertex's */
static void adapt(BYTE *c, int n, GLenum base)
{
    for (; n--; c += 4)
        switch (base) {
        case GL_RGB: c[3] = 255; break;
        case GL_LUMINANCE: c[1] = c[2] = c[0]; c[3] = 255; break;
        case GL_LUMINANCE_ALPHA: c[1] = c[2] = c[0]; break;
        case GL_INTENSITY: c[1] = c[2] = c[3] = c[0]; break;
        case GL_ALPHA: c[0] = c[1] = c[2] = 255; break;
        }
}

static void touched(LEVEL *l, int y, int h)
{
    if (!l->dirty) {
        l->dirty = 1;
        l->y0 = y;
        l->y1 = y + h;
    } else {
        if (y < l->y0) l->y0 = y;
        if (y + h > l->y1) l->y1 = y + h;
    }
    gc->dirty |= D_STATE;
}

/* rows of texels into a level; from RGBA */
static void store(TEX *t, LEVEL *l, int x, int y, int w, int h, BYTE *rgba, DWORD row)
{
    int b = F_BYTES(t->format);
    for (int i = 0; i < h; i++) {
        BYTE *c = rgba + (DWORD)i * row, *to = l->data + ((y + i) * l->w + x) * b;
        adapt(c, w, t->base);
        to_format(t->format, to, c, w);
    }
    touched(l, y, h);
}

/* ---------------------------------------------------------- objects */

TEX *new_tex(GLuint name)
{
    TEX *t = get(sizeof *t);
    if (!t)
        return NULL;
    t->name = name;
    t->target = name ? -1 : 1;
    t->min = GL_NEAREST_MIPMAP_LINEAR;
    t->mag = GL_LINEAR;
    t->wrap_s = t->wrap_t = GL_REPEAT;
    t->priority = t->aniso = 1;
    t->base = GL_LUMINANCE;
    t->changed = 1;
    return t;
}
void unref_tex(TEX *t)
{
    chip_drop(t);
    for (int side = 0; side < (t->sides ? 6 : 1); side++)
        for (int i = 0; i < LEVELS; i++)
            drop(level_of(t, side, i)->data);
    drop(t->sides);
    drop(t);
}
void free_textures(LISTS *l)
{
    for (int i = 0; i < 256; i++)
        while (l->tex[i]) {
            TEX *t = l->tex[i];
            l->tex[i] = t->link;
            unref_tex(t);
        }
}
static TEX *find(GLuint name)
{
    TEX *t = gc->lists->tex[name & 255];
    while (t && t->name != name)
        t = t->link;
    return t;
}

BOOL look_at(TEX *t)
{
    if (t->changed) {
        const LEVEL *first = t->level;
        BOOL cube = t->target == 2;
        t->changed = 0;
        t->complete = first->data != NULL && (!cube || (t->sides && first->w == first->h));
        for (int side = 0; t->complete && side < (cube ? 6 : 1); side++) {
            int w = first->w, h = first->h;
            const LEVEL *l = level_of(t, side, 0);
            if (!l->data || l->w != w || l->h != h)
                t->complete = 0;
            if (t->min == GL_NEAREST || t->min == GL_LINEAR)
                continue;
            for (int i = 1; (w > 1 || h > 1) && i < LEVELS; i++) {
                w = w > 1 ? w / 2 : 1;
                h = h > 1 ? h / 2 : 1;
                if (!l[i].data || l[i].w != w || l[i].h != h)
                    t->complete = 0;
            }
        }
    }
    return t->complete;
}

API(void, GenTextures)(GLsizei n, GLuint *names)
{
    static GLuint next = 1;
    OUT_OF_PRIM();
    if (n < 0)
        FAIL(GL_INVALID_VALUE);
    while (n--) {
        TEX *t;
        while (find(next))
            next++;
        if (!(t = new_tex(next)))
            FAIL(GL_OUT_OF_MEMORY);
        t->link = gc->lists->tex[next & 255];
        gc->lists->tex[next & 255] = t;
        *names++ = next++;
    }
}
API(void, DeleteTextures)(GLsizei n, const GLuint *names)
{
    OUT_OF_PRIM();
    if (n < 0)
        FAIL(GL_INVALID_VALUE);
    for (; n--; names++) {
        TEX *t = *names ? find(*names) : NULL;
        if (!t)
            continue;
        for (GC *c = contexts; c; c = c->link)      /* back to texture 0 */
            for (int i = -1; i < c->nstack; i++) {
                STATE *s = i < 0 ? &c->s : &c->stack[i].s;
                if (i >= 0 && !(c->stack[i].mask & GL_TEXTURE_BIT))
                    continue;
                for (int u = 0; u < UNITS; u++)
                    for (int k = 0; k < TEX_KINDS; k++)
                        if (s->tex.unit[u].bound[k] == t) {
                            s->tex.unit[u].bound[k] = c->none[k];
                            c->dirty |= D_STATE;
                        }
            }
        for (TEX **p = &gc->lists->tex[*names & 255]; *p; p = &(*p)->link)
            if (*p == t) {
                *p = t->link;
                break;
            }
        unref_tex(t);
    }
}
API(GLboolean, IsTexture)(GLuint name)
{
    TEX *t;
    OUT_OF_PRIM(0);
    t = name ? find(name) : NULL;
    return t && t->target >= 0;
}
/* which side of a cube map a target names, -1: none */
static int side_of(GLenum target)
{
    return target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB && target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z_ARB ?
           (int)(target - GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB) : -1;
}
static BOOL is_proxy(GLenum target)
{
    return target == GL_PROXY_TEXTURE_1D || target == GL_PROXY_TEXTURE_2D || target == GL_PROXY_TEXTURE_CUBE_MAP_ARB;
}
/* 0: 1D, 1: 2D, 2: a cube map or a side of one, -1: nothing of these */
static int kind_of(GLenum target)
{
    if (target == GL_TEXTURE_1D || target == GL_PROXY_TEXTURE_1D)
        return 0;
    if (target == GL_TEXTURE_2D || target == GL_PROXY_TEXTURE_2D)
        return 1;
    return chip.can & CAN_CUBE && (target == GL_TEXTURE_CUBE_MAP_ARB || target == GL_PROXY_TEXTURE_CUBE_MAP_ARB || side_of(target) >= 0) ? 2 : -1;
}

API(void, BindTexture)(GLenum target, GLuint name)
{
    int k = kind_of(target);
    TEX *t, **to;
    OUT_OF_PRIM();
    if (k < 0 || side_of(target) >= 0)
        FAIL(GL_INVALID_ENUM);
    to = &gc->s.tex.unit[gc->s.tex.active].bound[k];
    if ((*to)->name == name)
        return;
    t = name ? find(name) : gc->none[k];
    if (!t) {
        if (!(t = new_tex(name)))
            FAIL(GL_OUT_OF_MEMORY);
        t->link = gc->lists->tex[name & 255];
        gc->lists->tex[name & 255] = t;
    }
    if (t->target < 0)
        t->target = k;
    else if (t->target != k)
        FAIL(GL_INVALID_OPERATION);
    *to = t;
    if (gc->s.on[E_TEXTURE_1D + gc->s.tex.active * E_UNIT + k])
        gc->dirty |= D_BIND;
}
API(void, PrioritizeTextures)(GLsizei n, const GLuint *names, const GLclampf *p)
{
    OUT_OF_PRIM();
    for (int i = 0; i < n; i++) {
        TEX *t = names[i] ? find(names[i]) : NULL;
        if (t)
            t->priority = p[i];
    }
}
API(GLboolean, AreTexturesResident)(GLsizei n, const GLuint *names, GLboolean *r)
{
    BOOL all = TRUE;
    OUT_OF_PRIM(0);
    for (int i = 0; i < n; i++) {
        TEX *t = names[i] ? find(names[i]) : NULL;
        if (!t) {
            error(GL_INVALID_VALUE);
            return 0;
        }
        all &= t->nsurface > 0;
    }
    for (int i = 0; !all && i < n; i++)
        r[i] = find(names[i])->nsurface > 0;
    return (GLboolean)all;
}

/* ------------------------------------------------------------ images */

static LEVEL proxy[TEX_KINDS][LEVELS];

static TEX *bound(GLenum target)
{
    int k = kind_of(target);
    if (k < 0 || is_proxy(target)) {
        error(GL_INVALID_ENUM);
        return NULL;
    }
    return gc->s.tex.unit[gc->s.tex.active].bound[k];
}
/* a level of the texture or of the side that target names; NULL: error() */
static LEVEL *level_at(TEX *t, GLenum target, int level)
{
    int side = side_of(target);
    if (t->target == 2 && side < 0) {   /* the pictures are the sides' */
        error(GL_INVALID_ENUM);
        return NULL;
    }
    if (side > 0 && !t->sides && !(t->sides = get(5 * LEVELS * sizeof *t->sides))) {
        error(GL_OUT_OF_MEMORY);
        return NULL;
    }
    return level_of(t, side < 0 ? 0 : side, level);
}

static BOOL power2(int n) { return n > 0 && !(n & (n - 1)); }

/* The level, empty and of this size; NULL: error() or a question only. format:
 * the one that compressed bytes have, else 0. */
static LEVEL *new_level(GLenum target, int level, GLint internal, int w, int h, int border, int format, TEX **tex)
{
    BOOL question = is_proxy(target);
    int kind = kind_of(target);
    GLenum base = base_of(internal);
    LEVEL *l;
    TEX *t = NULL;
    int iw = w - 2 * border, ih = kind ? h - 2 * border : 1;

    *tex = NULL;
    if (!question && !(t = bound(target)))
        return NULL;
    if (level < 0 || level >= LEVELS || !base || border < 0 || border > 1 || (iw != 0 && !power2(iw)) || (ih != 0 && !power2(ih)) ||
        (!question && (iw > MAX_SIZE || ih > MAX_SIZE)) || (kind == 2 && iw != ih)) {
        error(GL_INVALID_VALUE);
        return NULL;
    }
    if (question) {
        l = &proxy[kind][level];
        ZeroMemory(l, sizeof *l);
        if (iw <= MAX_SIZE >> level && ih <= MAX_SIZE >> level) {
            l->w = iw;
            l->h = ih;
            l->border = border;
            l->internal = internal;
        }
        return NULL;
    }
    if (!(l = level_at(t, target, level)))
        return NULL;
    if (!format)
        format = internal >= GL_COLOR_INDEX1_EXT && internal <= GL_COLOR_INDEX8_EXT ? F_P8 :
                 format_for(internal, base, !level && (t->min == GL_LINEAR || t->min == GL_NEAREST) && iw <= 128 && ih <= 128);
    /* one surface has one format */
    if ((level || side_of(target) > 0) && t->level[0].data && !F_BLOCKS(format) && !F_BLOCKS(t->format) && base == t->base)
        format = t->format;
    if (t->nsurface && (format != t->format || l->w != iw || l->h != ih || !l->data))
        chip_drop(t);
    if (format != t->format)
        for (int side = 0; side < (t->sides ? 6 : 1); side++)
            for (int i = 0; i < LEVELS; i++) {
                LEVEL *o = level_of(t, side, i);
                if (o != l) {
                    drop(o->data);
                    o->data = NULL;
                }
            }
    if (l->w != iw || l->h != ih || format != t->format || !l->data) {
        drop(l->data);
        l->data = iw && ih ? get(picture_bytes(format, iw, ih) + 4) : NULL;
        if (iw && ih && !l->data) {
            error(GL_OUT_OF_MEMORY);
            return NULL;
        }
    }
    t->format = format;
    t->base = base;
    l->w = iw;
    l->h = ih;
    l->border = border;
    l->internal = internal;
    l->dirty = 1;
    l->y0 = 0;
    l->y1 = ih;
    t->changed = 1;
    gc->dirty |= D_STATE;
    *tex = t;
    return l->data ? l : NULL;
}

/* The usual pictures, bytes of RGB and RGBA, straight into the level; FALSE:
 * they need more work. */
static BOOL quick_store(TEX *t, LEVEL *l, int x, int y, int w, int h, GLenum format, GLenum type, const BYTE *p)
{
    int size = components(format), r = format == GL_BGRA_EXT || format == GL_BGR_EXT ? 2 : 0, b = 2 - r, bytes = F_BYTES(t->format);
    BOOL opaque = t->base == GL_RGB || size == 3;
    DWORD pixel, row, skip;
    if (type == GL_UNSIGNED_BYTE && ((t->format == F_L8 && format == GL_LUMINANCE) || (t->format == F_A8 && format == t->base)) &&
        plain_transfer() && picture_layout(&gc->unpack, w, format, type, &pixel, &row, &skip)) {
        for (int i = 0; i < h; i++)
            CopyMemory(l->data + (y + i) * l->w + x, p + skip + (DWORD)i * row, (DWORD)w);
        touched(l, y, h);
        return TRUE;
    }
    if (type != GL_UNSIGNED_BYTE || size < 3 || format == GL_ABGR_EXT || (t->base != GL_RGB && t->base != GL_RGBA) ||
        t->format == F_P8 || !plain_transfer() || !picture_layout(&gc->unpack, w, format, type, &pixel, &row, &skip))
        return FALSE;
    p += skip;
    for (int i = 0; i < h; i++, p += row) {
        const BYTE *c = p;
        WORD *o = (WORD *)(l->data + ((y + i) * l->w + x) * bytes);
        const int done = size == 4 ? by_mmx(t->format, (BYTE *)o, c, w, r == 2, opaque) : 0;
        DWORD *d;
        o = (WORD *)((BYTE *)o + done * bytes);
        c += done * 4;
        d = (DWORD *)o;
#define EACH(to, v) for (int k = w - done; k--; c += size) *to++ = (__typeof__(*to))(v)
        switch (t->format) {
        case F_565: EACH(o, (c[r] & 0xF8) << 8 | (c[1] & 0xFC) << 3 | c[b] >> 3); break;
        case F_1555:
            if (opaque)
                EACH(o, 0x8000 | (c[r] & 0xF8) << 7 | (c[1] & 0xF8) << 2 | c[b] >> 3);
            else
                EACH(o, (c[3] & 0x80) << 8 | (c[r] & 0xF8) << 7 | (c[1] & 0xF8) << 2 | c[b] >> 3);
            break;
        case F_4444:
            if (opaque)
                EACH(o, 0xF000 | (c[r] & 0xF0) << 4 | (c[1] & 0xF0) | c[b] >> 4);
            else
                EACH(o, (c[3] & 0xF0) << 8 | (c[r] & 0xF0) << 4 | (c[1] & 0xF0) | c[b] >> 4);
            break;
        case F_8888:
            if (opaque)
                EACH(d, 0xFF000000 | (DWORD)c[r] << 16 | (DWORD)c[1] << 8 | c[b]);
            else
                EACH(d, (DWORD)c[3] << 24 | (DWORD)c[r] << 16 | (DWORD)c[1] << 8 | c[b]);
            break;
        }
#undef EACH
    }
    touched(l, y, h);
    return TRUE;
}

/* bytes that are palette numbers already */
static void store_indices(LEVEL *l, int x, int y, int w, int h, GLenum type, const BYTE *p)
{
    DWORD pixel, row, skip;
    if (!picture_layout(&gc->unpack, w, GL_COLOR_INDEX, type, &pixel, &row, &skip) || type != GL_UNSIGNED_BYTE)
        FAIL(GL_INVALID_ENUM);
    p += skip;
    for (int i = 0; i < h; i++)
        CopyMemory(l->data + (y + i) * l->w + x, p + (DWORD)i * row, (DWORD)w);
    touched(l, y, h);
}

static void tex_image(GLenum target, int level, GLint internal, int w, int h, int border, GLenum format, GLenum type, const void *data)
{
    TEX *t;
    LEVEL *l;
    BYTE *c;
    OUT_OF_PRIM();
    l = new_level(target, level, internal, w, h, border, 0, &t);
    if (!l || !data)
        return;
    if (t->format == F_P8) {
        if (format != GL_COLOR_INDEX)
            FAIL(GL_INVALID_OPERATION);
        store_indices(l, 0, 0, l->w, l->h, type, data);
        return;
    }
    if (!border && quick_store(t, l, 0, 0, w, h, format, type, data))
        return;
    if (!(c = unpack_picture(w, h, format, type, data)))
        return;
    store(t, l, 0, 0, l->w, l->h, c + (border ? (h > 1 ? w : 0) + 1 : 0) * 4, (DWORD)w * 4);
    drop(c);
}
API(void, TexImage2D)(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format, GLenum type,
                      const GLvoid *data)
{
    if (target != GL_TEXTURE_2D && target != GL_PROXY_TEXTURE_2D && kind_of(target) != 2)
        FAIL(GL_INVALID_ENUM);
    tex_image(target, level, internal, w, h, border, format, type, data);
}
API(void, TexImage1D)(GLenum target, GLint level, GLint internal, GLsizei w, GLint border, GLenum format, GLenum type, const GLvoid *data)
{
    if (target != GL_TEXTURE_1D && target != GL_PROXY_TEXTURE_1D)
        FAIL(GL_INVALID_ENUM);
    tex_image(target, level, internal, w, 1, border, format, type, data);
}

static LEVEL *part_of(GLenum target, int level, int x, int y, int w, int h, TEX **tex)
{
    LEVEL *l;
    if (!(*tex = bound(target)))
        return NULL;
    if (level < 0 || level >= LEVELS) {
        error(GL_INVALID_VALUE);
        return NULL;
    }
    if (!(l = level_at(*tex, target, level)))
        return NULL;
    if (!l->data || x < 0 || y < 0 || w < 0 || h < 0 || x + w > l->w || y + h > l->h) {
        error(l->data ? GL_INVALID_VALUE : GL_INVALID_OPERATION);
        return NULL;
    }
    return w && h ? l : NULL;
}
static void tex_part(GLenum target, int level, int x, int y, int w, int h, GLenum format, GLenum type, const void *data)
{
    TEX *t;
    LEVEL *l;
    BYTE *c;
    OUT_OF_PRIM();
    if (!(l = part_of(target, level, x, y, w, h, &t)) || !data)
        return;
    if (F_BLOCKS(t->format))
        FAIL(GL_INVALID_OPERATION);
    if (t->format == F_P8) {
        store_indices(l, x, y, w, h, type, data);
        return;
    }
    if (quick_store(t, l, x, y, w, h, format, type, data))
        return;
    if (!(c = unpack_picture(w, h, format, type, data)))
        return;
    store(t, l, x, y, w, h, c, (DWORD)w * 4);
    drop(c);
}
API(void, TexSubImage2D)(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const GLvoid *data)
{
    tex_part(target, level, x, y, w, h, format, type, data);
}
API(void, TexSubImage1D)(GLenum target, GLint level, GLint x, GLsizei w, GLenum format, GLenum type, const GLvoid *data)
{
    tex_part(target, level, x, 0, w, 1, format, type, data);
}

/* a part of the picture on the screen as RGBA, the lowest row first */
static BYTE *read_back(int x, int y, int w, int h)
{
    BYTE *c = get((DWORD)w * (DWORD)h * 4 + 4);
    STORE had = gc->pack;
    if (!c) {
        error(GL_OUT_OF_MEMORY);
        return NULL;
    }
    ZeroMemory(&gc->pack, sizeof gc->pack);
    gc->pack.align = 1;
    gl_ReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, c);
    gc->pack = had;
    return c;
}
static void copy_image(GLenum target, int level, GLint internal, int x, int y, int w, int h, int border)
{
    TEX *t;
    LEVEL *l;
    BYTE *c;
    OUT_OF_PRIM();
    l = new_level(target, level, internal, w, h, border, 0, &t);
    if (!l || !(c = read_back(x, y, w, h)))
        return;
    store(t, l, 0, 0, l->w, l->h, c + (border ? (h > 1 ? w : 0) + 1 : 0) * 4, (DWORD)w * 4);
    drop(c);
}
API(void, CopyTexImage2D)(GLenum target, GLint level, GLenum internal, GLint x, GLint y, GLsizei w, GLsizei h, GLint border)
{
    copy_image(target, level, (GLint)internal, x, y, w, h, border);
}
API(void, CopyTexImage1D)(GLenum target, GLint level, GLenum internal, GLint x, GLint y, GLsizei w, GLint border)
{
    copy_image(target, level, (GLint)internal, x, y, w, 1, border);
}
API(void, CopyTexSubImage2D)(GLenum target, GLint level, GLint tx, GLint ty, GLint x, GLint y, GLsizei w, GLsizei h)
{
    TEX *t;
    LEVEL *l;
    BYTE *c;
    OUT_OF_PRIM();
    if (!(l = part_of(target, level, tx, ty, w, h, &t)))
        return;
    if (F_BLOCKS(t->format) || t->format == F_P8)
        FAIL(GL_INVALID_OPERATION);
    if (!(c = read_back(x, y, w, h)))
        return;
    store(t, l, tx, ty, w, h, c, (DWORD)w * 4);
    drop(c);
}
API(void, CopyTexSubImage1D)(GLenum target, GLint level, GLint tx, GLint x, GLint y, GLsizei w)
{
    gl_CopyTexSubImage2D(target, level, tx, 0, x, y, w, 1);
}

/* -------------------------------------------------------- S3TC, DXT */

/* a row of texels out of the blocks */
static void block_row(int format, BYTE *c, const LEVEL *l, int y)
{
    const int size = F_BLOCK(format);
    const BYTE *b = l->data + y / 4 * ((l->w + 3) / 4) * size;
    y &= 3;
    for (int x = 0; x < l->w; x++, c += 4) {
        const BYTE *p = b + x / 4 * size, *rgb = p + size - 8;
        const int at = 4 * y + (x & 3), code = *(const DWORD *)(rgb + 4) >> 2 * at & 3;
        const WORD first = ((const WORD *)rgb)[0], second = ((const WORD *)rgb)[1];
        BYTE ends[2][4];
        from_format(F_565, ends[0], rgb, 2, NULL);
        for (int k = 0; k < 3; k++) {
            const int v = ends[0][k], w = ends[1][k];
            c[k] = (BYTE)(code == 0 ? v : code == 1 ? w : format == F_DXT1 && first <= second ? code == 2 ? (v + w) / 2 : 0 :
                          code == 2 ? (2 * v + w) / 3 : (v + 2 * w) / 3);
        }
        c[3] = 255;
        if (format == F_DXT1)
            c[3] = first <= second && code == 3 ? 0 : 255;
        else if (format == F_DXT3)
            c[3] = (BYTE)((p[at >> 1] >> 4 * (at & 1) & 15) * 17);
        else {
            const int bit = 3 * at, word = *(const int *)(p + 2 + (bit >> 3 < 3 ? bit >> 3 : 2)) >> (bit - 8 * (bit >> 3 < 3 ? bit >> 3 : 2));
            const int n = word & 7, v = p[0], w = p[1];
            c[3] = (BYTE)(n == 0 ? v : n == 1 ? w : v > w ? ((8 - n) * v + (n - 1) * w) / 7 : n < 6 ? ((6 - n) * v + (n - 1) * w) / 5 : n == 6 ? 0 : 255);
        }
    }
}

/* the format of compressed bytes, 0: no such thing */
static int blocks_of(GLenum internal)
{
    if (!(chip.can & CAN_DXT))
        return 0;
    switch (internal) {
    case GL_COMPRESSED_RGB_S3TC_DXT1_EXT: case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT: return F_DXT1;
    case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT: return F_DXT3;
    case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT: return F_DXT5;
    }
    return 0;
}

API(void, CompressedTexImage2DARB)(GLenum target, GLint level, GLenum internal, GLsizei w, GLsizei h, GLint border, GLsizei n, const GLvoid *data)
{
    int format = blocks_of(internal), kind = kind_of(target);
    TEX *t;
    LEVEL *l;
    OUT_OF_PRIM();
    if (!format || kind < 1)
        FAIL(GL_INVALID_ENUM);
    if (border || w < 0 || h < 0 || (DWORD)n != picture_bytes(format, w, h))
        FAIL(GL_INVALID_VALUE);
    if ((l = new_level(target, level, (GLint)internal, w, h, 0, format, &t)) && data)
        CopyMemory(l->data, data, (DWORD)n);
}
API(void, CompressedTexSubImage2DARB)(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLsizei n, const GLvoid *data)
{
    TEX *t;
    LEVEL *l;
    const BYTE *from = data;
    DWORD row, across;
    OUT_OF_PRIM();
    if (!(l = part_of(target, level, x, y, w, h, &t)) || !data)
        return;
    if (!F_BLOCKS(t->format) || format != (GLenum)l->internal || x & 3 || y & 3 || (w & 3 && x + w != l->w) || (h & 3 && y + h != l->h))
        FAIL(GL_INVALID_OPERATION);
    if ((DWORD)n != picture_bytes(t->format, w, h))
        FAIL(GL_INVALID_VALUE);
    row = picture_bytes(t->format, l->w, 4);
    across = picture_bytes(t->format, w, 4);
    for (int i = 0; i < h; i += 4, from += across)
        CopyMemory(l->data + (DWORD)(y + i) / 4 * row + (DWORD)(x / 4 * F_BLOCK(t->format)), from, across);
    touched(l, y, h);
}
API(void, GetCompressedTexImageARB)(GLenum target, GLint level, GLvoid *data)
{
    TEX *t;
    const LEVEL *l;
    OUT_OF_PRIM();
    if (!(t = bound(target)))
        return;
    if (level < 0 || level >= LEVELS)
        FAIL(GL_INVALID_VALUE);
    if (!(l = level_at(t, target, level)))
        return;
    if (!l->data || !F_BLOCKS(t->format))
        FAIL(GL_INVALID_OPERATION);
    CopyMemory(data, l->data, picture_bytes(t->format, l->w, l->h));
}
/* no format is for one dimension or three */
API(void, CompressedTexImage1DARB)(GLenum target, GLint level, GLenum internal, GLsizei w, GLint border, GLsizei n, const GLvoid *data)
{
    OUT_OF_PRIM();
    error(GL_INVALID_ENUM);
}
API(void, CompressedTexImage3DARB)(GLenum target, GLint level, GLenum internal, GLsizei w, GLsizei h, GLsizei d, GLint border, GLsizei n, const GLvoid *data)
{
    OUT_OF_PRIM();
    error(GL_INVALID_ENUM);
}
API(void, CompressedTexSubImage1DARB)(GLenum target, GLint level, GLint x, GLsizei w, GLenum format, GLsizei n, const GLvoid *data)
{
    OUT_OF_PRIM();
    error(GL_INVALID_OPERATION);
}
API(void, CompressedTexSubImage3DARB)(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum format, GLsizei n,
                                      const GLvoid *data)
{
    OUT_OF_PRIM();
    error(GL_INVALID_OPERATION);
}

API(void, GetTexImage)(GLenum target, GLint level, GLenum format, GLenum type, GLvoid *out)
{
    DWORD pixel, row, skip;
    const LEVEL *l;
    BYTE *c;
    TEX *t;
    OUT_OF_PRIM();
    if (!(t = bound(target)))
        return;
    if (level < 0 || level >= LEVELS)
        FAIL(GL_INVALID_VALUE);
    if (!(l = level_at(t, target, level)) || !l->data)
        return;
    if (!picture_layout(&gc->pack, l->w, format, type, &pixel, &row, &skip) || type == GL_BITMAP)
        FAIL(GL_INVALID_ENUM);
    if (!(c = get((DWORD)l->w * 4)))
        FAIL(GL_OUT_OF_MEMORY);
    for (int y = 0; y < l->h; y++) {
        if (F_BLOCKS(t->format))
            block_row(t->format, c, l, y);
        else
            from_format(t->format, c, l->data + y * l->w * F_BYTES(t->format), l->w, t);
        for (int x = 0; x < l->w; x++) {
            if (t->base == GL_ALPHA)
                c[4 * x] = c[4 * x + 1] = c[4 * x + 2] = 0;
            if (t->base == GL_LUMINANCE || t->base == GL_LUMINANCE_ALPHA || t->base == GL_INTENSITY)
                c[4 * x + 1] = c[4 * x + 2] = 0;
        }
        pack_row((BYTE *)out + skip + (DWORD)y * row, c, l->w, format, type);
    }
    drop(c);
}

/* -------------------------------------------------------- parameters */

API(void, TexParameterfv)(GLenum target, GLenum name, const GLfloat *v)
{
    TEX *t;
    GLenum e = (GLenum)(GLint)v[0];
    OUT_OF_PRIM();
    if (!(t = bound(target)))
        return;
    if (side_of(target) >= 0)
        FAIL(GL_INVALID_ENUM);
    switch (name) {
    case GL_TEXTURE_MIN_FILTER:
        if (e != GL_NEAREST && e != GL_LINEAR && (e < GL_NEAREST_MIPMAP_NEAREST || e > GL_LINEAR_MIPMAP_LINEAR))
            FAIL(GL_INVALID_ENUM);
        t->min = e;
        break;
    case GL_TEXTURE_MAG_FILTER:
        if (e != GL_NEAREST && e != GL_LINEAR)
            FAIL(GL_INVALID_ENUM);
        t->mag = e;
        break;
    case GL_TEXTURE_WRAP_S: case GL_TEXTURE_WRAP_T:
        if (e != GL_REPEAT && e != GL_CLAMP && e != GL_CLAMP_TO_EDGE && e != GL_CLAMP_TO_BORDER && e != GL_MIRRORED_REPEAT)
            FAIL(GL_INVALID_ENUM);
        *(name == GL_TEXTURE_WRAP_S ? &t->wrap_s : &t->wrap_t) = e;
        break;
    case GL_TEXTURE_WRAP_R:             /* only textures with depth would use it */
        if (e != GL_REPEAT && e != GL_CLAMP && e != GL_CLAMP_TO_EDGE && e != GL_CLAMP_TO_BORDER && e != GL_MIRRORED_REPEAT)
            FAIL(GL_INVALID_ENUM);
        return;
    case GL_TEXTURE_MAX_ANISOTROPY_EXT:
        if (v[0] < 1)
            FAIL(GL_INVALID_VALUE);
        t->aniso = v[0] > 16 ? 16 : v[0];
        break;
    case GL_TEXTURE_BORDER_COLOR: CopyMemory(t->border, v, 16); break;
    case GL_TEXTURE_PRIORITY: t->priority = v[0]; return;
    default: FAIL(GL_INVALID_ENUM);
    }
    t->changed = 1;
    gc->dirty |= D_STATE;
}
API(void, TexParameterf)(GLenum target, GLenum name, GLfloat v)
{
    if (name == GL_TEXTURE_BORDER_COLOR)
        FAIL(GL_INVALID_ENUM);
    gl_TexParameterfv(target, name, &v);
}
API(void, TexParameteri)(GLenum target, GLenum name, GLint v) { gl_TexParameterf(target, name, (float)v); }
static void int_colors(float *f, const GLint *v, BOOL color)
{
    if (!color)
        f[0] = (float)v[0];
    else
        for (int i = 0; i < 4; i++)
            f[i] = (float)((2.0 * v[i] + 1) / 4294967295.0);
}
API(void, TexParameteriv)(GLenum target, GLenum name, const GLint *v)
{
    float f[4];
    int_colors(f, v, name == GL_TEXTURE_BORDER_COLOR);
    gl_TexParameterfv(target, name, f);
}
static int parameter(GLenum target, GLenum name, float *f)
{
    const TEX *t = bound(target);
    if (!t)
        return 0;
    switch (name) {
    case GL_TEXTURE_MIN_FILTER: f[0] = (float)t->min; return 1;
    case GL_TEXTURE_MAG_FILTER: f[0] = (float)t->mag; return 1;
    case GL_TEXTURE_WRAP_S: f[0] = (float)t->wrap_s; return 1;
    case GL_TEXTURE_WRAP_T: f[0] = (float)t->wrap_t; return 1;
    case GL_TEXTURE_PRIORITY: f[0] = t->priority; return 1;
    case GL_TEXTURE_MAX_ANISOTROPY_EXT: f[0] = t->aniso; return 1;
    case GL_TEXTURE_RESIDENT: f[0] = t->nsurface > 0; return 1;
    case GL_TEXTURE_BORDER_COLOR: CopyMemory(f, t->border, 16); return 4;
    }
    error(GL_INVALID_ENUM);
    return 0;
}
API(void, GetTexParameterfv)(GLenum target, GLenum name, GLfloat *p) { OUT_OF_PRIM(); parameter(target, name, p); }
API(void, GetTexParameteriv)(GLenum target, GLenum name, GLint *p)
{
    float f[4];
    OUT_OF_PRIM();
    for (int i = 0, n = parameter(target, name, f); i < n; i++)
        p[i] = n == 4 ? (int)(f[i] * 2147483000.0f) : (int)f[i];
}
API(void, GetTexLevelParameterfv)(GLenum target, GLint level, GLenum name, GLfloat *p)
{
    const LEVEL *l;
    const TEX *t = NULL;
    int bits[6] = { 0 };                /* r g b a l i */
    OUT_OF_PRIM();
    if (level < 0 || level >= LEVELS)
        FAIL(GL_INVALID_VALUE);
    if (is_proxy(target) && kind_of(target) >= 0)
        l = &proxy[kind_of(target)][level];
    else if (!(t = bound(target)) || !(l = level_at((TEX *)t, target, level)))
        return;
    if (l->w) {
        GLenum base = base_of(l->internal);
        static const BYTE size[][4] = { { 0, 0, 0, 0 }, { 5, 6, 5, 0 }, { 5, 5, 5, 1 }, { 4, 4, 4, 4 }, { 8, 8, 8, 8 }, { 8, 8, 8, 8 },
                                         { 8, 8, 8, 0 }, { 8, 8, 8, 8 }, { 8, 8, 8, 8 }, { 5, 6, 5, 1 }, { 5, 6, 5, 4 }, { 5, 6, 5, 8 } };
        const BYTE *s = size[t ? t->format : format_for(l->internal, base, FALSE)];
        if (base == GL_RGB || base == GL_RGBA)
            bits[0] = s[0], bits[1] = s[1], bits[2] = s[2];
        if (base == GL_RGBA || base == GL_ALPHA || base == GL_LUMINANCE_ALPHA)
            bits[3] = s[3];
        if (base == GL_LUMINANCE || base == GL_LUMINANCE_ALPHA)
            bits[4] = s[0];
        if (base == GL_INTENSITY)
            bits[5] = s[0];
    }
    switch (name) {
    case GL_TEXTURE_WIDTH: *p = (float)(l->w ? l->w + 2 * l->border : 0); break;
    case GL_TEXTURE_HEIGHT: *p = (float)(l->h ? l->h + 2 * l->border : 0); break;
    case GL_TEXTURE_BORDER: *p = (float)l->border; break;
    case GL_TEXTURE_INTERNAL_FORMAT: *p = (float)(l->internal ? l->internal : 1); break;
    case GL_TEXTURE_RED_SIZE: case GL_TEXTURE_GREEN_SIZE: case GL_TEXTURE_BLUE_SIZE: case GL_TEXTURE_ALPHA_SIZE:
    case GL_TEXTURE_LUMINANCE_SIZE: case GL_TEXTURE_INTENSITY_SIZE: *p = (float)bits[name - GL_TEXTURE_RED_SIZE]; break;
    case GL_TEXTURE_COMPRESSED_ARB: *p = t && l->data && F_BLOCKS(t->format); break;
    case GL_TEXTURE_COMPRESSED_IMAGE_SIZE_ARB:
        if (!t || !l->data || !F_BLOCKS(t->format))
            FAIL(GL_INVALID_OPERATION);
        *p = (float)picture_bytes(t->format, l->w, l->h);
        break;
    case 0x80ED /* GL_TEXTURE_INDEX_SIZE_EXT */: *p = t && t->format == F_P8 ? 8 : 0; break;
    default: error(GL_INVALID_ENUM);
    }
}
API(void, GetTexLevelParameteriv)(GLenum target, GLint level, GLenum name, GLint *p)
{
    float f = -1;
    gl_GetTexLevelParameterfv(target, level, name, &f);
    if (f >= 0)
        *p = (int)f;
}

/* ------------------------------------------------------- environment */

/* a parameter of GL_COMBINE: where it is kept; NULL: there is none */
static GLenum *combine_part(UNIT *u, GLenum name)
{
    switch (name) {
    case GL_COMBINE_RGB_EXT: return &u->combine[0].op;
    case GL_COMBINE_ALPHA_EXT: return &u->combine[1].op;
    case GL_SOURCE0_RGB_EXT: case GL_SOURCE1_RGB_EXT: case GL_SOURCE2_RGB_EXT: return &u->combine[0].source[name - GL_SOURCE0_RGB_EXT];
    case GL_SOURCE0_ALPHA_EXT: case GL_SOURCE1_ALPHA_EXT: case GL_SOURCE2_ALPHA_EXT:
        return &u->combine[1].source[name - GL_SOURCE0_ALPHA_EXT];
    case GL_OPERAND0_RGB_EXT: case GL_OPERAND1_RGB_EXT: case GL_OPERAND2_RGB_EXT: return &u->combine[0].part[name - GL_OPERAND0_RGB_EXT];
    case GL_OPERAND0_ALPHA_EXT: case GL_OPERAND1_ALPHA_EXT: case GL_OPERAND2_ALPHA_EXT:
        return &u->combine[1].part[name - GL_OPERAND0_ALPHA_EXT];
    }
    return NULL;
}
static BOOL combine_takes(GLenum name, GLenum e)
{
    const BOOL alpha = name == GL_COMBINE_ALPHA_EXT || (name >= GL_OPERAND0_ALPHA_EXT && name <= GL_OPERAND2_ALPHA_EXT);
    if (name >= GL_OPERAND0_RGB_EXT && name <= GL_OPERAND2_ALPHA_EXT)
        return e >= (alpha ? GL_SRC_ALPHA : GL_SRC_COLOR) && e <= GL_ONE_MINUS_SRC_ALPHA;
    if (name >= GL_SOURCE0_RGB_EXT && name <= GL_SOURCE2_ALPHA_EXT)
        return e == GL_TEXTURE || e == GL_CONSTANT_EXT || e == GL_PRIMARY_COLOR_EXT || e == GL_PREVIOUS_EXT || e == GL_ZERO || e == GL_ONE ||
               (e >= GL_TEXTURE0_ARB && e < GL_TEXTURE0_ARB + UNITS);
    switch (e) {
    case GL_REPLACE: case GL_MODULATE: case GL_ADD: case GL_ADD_SIGNED_EXT: case GL_INTERPOLATE_EXT: case GL_SUBTRACT:
    case GL_MODULATE_ADD_ATI: case GL_MODULATE_SIGNED_ADD_ATI: case GL_MODULATE_SUBTRACT_ATI: return TRUE;
    case GL_DOT3_RGB_EXT: case GL_DOT3_RGBA_EXT: case GL_DOT3_RGB_ARB: case GL_DOT3_RGBA_ARB: return !alpha;
    }
    return FALSE;
}

API(void, TexEnvfv)(GLenum target, GLenum name, const GLfloat *v)
{
    UNIT *u;
    GLenum e = (GLenum)(GLint)v[0];
    OUT_OF_PRIM();
    u = &gc->s.tex.unit[gc->s.tex.active];
    if (target == GL_TEXTURE_FILTER_CONTROL_EXT && name == GL_TEXTURE_LOD_BIAS_EXT)
        u->bias = v[0];
    else if (target != GL_TEXTURE_ENV)
        FAIL(GL_INVALID_ENUM);
    else if (name == GL_TEXTURE_ENV_COLOR)
        for (int i = 0; i < 4; i++)
            u->color[i] = v[i] < 0 ? 0 : v[i] > 1 ? 1 : v[i];
    else if (name == GL_TEXTURE_ENV_MODE) {
        if (e != GL_MODULATE && e != GL_DECAL && e != GL_BLEND && e != GL_REPLACE && e != GL_ADD &&
            e != GL_COMBINE_EXT)
            FAIL(GL_INVALID_ENUM);
        if (u->mode == e)
            return;
        u->mode = e;
    } else if (combine_part(u, name)) {
        if (!combine_takes(name, e))
            FAIL(GL_INVALID_ENUM);
        if (*combine_part(u, name) == e)
            return;
        *combine_part(u, name) = e;
    } else if (name == GL_RGB_SCALE_EXT || name == GL_ALPHA_SCALE) {
        if (v[0] != 1 && v[0] != 2 && v[0] != 4)
            FAIL(GL_INVALID_VALUE);
        u->combine[name == GL_ALPHA_SCALE].scale = (int)v[0] / 2;
    } else
        FAIL(GL_INVALID_ENUM);
    gc->dirty |= D_STATE;
}
API(void, TexEnvf)(GLenum target, GLenum name, GLfloat v)
{
    if (name == GL_TEXTURE_ENV_COLOR)
        FAIL(GL_INVALID_ENUM);
    gl_TexEnvfv(target, name, &v);
}
API(void, TexEnvi)(GLenum target, GLenum name, GLint v) { gl_TexEnvf(target, name, (float)v); }
API(void, TexEnviv)(GLenum target, GLenum name, const GLint *v)
{
    float f[4];
    int_colors(f, v, name == GL_TEXTURE_ENV_COLOR);
    gl_TexEnvfv(target, name, f);
}
API(void, GetTexEnvfv)(GLenum target, GLenum name, GLfloat *p)
{
    UNIT *u;
    OUT_OF_PRIM();
    u = &gc->s.tex.unit[gc->s.tex.active];
    if (target == GL_TEXTURE_ENV && combine_part(u, name))
        *p = (float)*combine_part(u, name);
    else if (target == GL_TEXTURE_ENV && (name == GL_RGB_SCALE_EXT || name == GL_ALPHA_SCALE))
        *p = (float)(1 << u->combine[name == GL_ALPHA_SCALE].scale);
    else if (target == GL_TEXTURE_FILTER_CONTROL_EXT && name == GL_TEXTURE_LOD_BIAS_EXT)
        *p = u->bias;
    else if (target != GL_TEXTURE_ENV || (name != GL_TEXTURE_ENV_MODE && name != GL_TEXTURE_ENV_COLOR))
        FAIL(GL_INVALID_ENUM);
    else if (name == GL_TEXTURE_ENV_MODE)
        *p = (float)u->mode;
    else
        CopyMemory(p, u->color, 16);
}
API(void, GetTexEnviv)(GLenum target, GLenum name, GLint *p)
{
    float f[4] = { 0 };
    gl_GetTexEnvfv(target, name, f);
    if (name == GL_TEXTURE_ENV_COLOR)
        for (int i = 0; i < 4; i++)
            p[i] = (int)(f[i] * 2147483000.0f);
    else
        *p = (int)f[0];
}
API(void, TexGenfv)(GLenum c, GLenum name, const GLfloat *v)
{
    UNIT *u;
    GLenum e = (GLenum)(GLint)v[0];
    int k = (int)(c - GL_S);
    OUT_OF_PRIM();
    if (c < GL_S || c > GL_Q)
        FAIL(GL_INVALID_ENUM);
    u = &gc->s.tex.unit[gc->s.tex.active];
    if (name == GL_TEXTURE_GEN_MODE) {
        if (e != GL_OBJECT_LINEAR && e != GL_EYE_LINEAR && !(e == GL_SPHERE_MAP && k < 2) &&
            !((e == GL_REFLECTION_MAP || e == GL_NORMAL_MAP) && k < 3))
            FAIL(GL_INVALID_ENUM);
        u->gen[k].mode = e;
    } else if (name == GL_OBJECT_PLANE)
        CopyMemory(u->gen[k].object, v, 16);
    else if (name == GL_EYE_PLANE) {
        float q[16];
        if (invert(q, gc->mv[gc->nmv].m))
            for (int i = 0; i < 4; i++)
                u->gen[k].eye[i] = v[0] * q[i * 4] + v[1] * q[i * 4 + 1] + v[2] * q[i * 4 + 2] + v[3] * q[i * 4 + 3];
    } else
        FAIL(GL_INVALID_ENUM);
    gc->dirty |= D_PIPE;
}
API(void, TexGenf)(GLenum c, GLenum name, GLfloat v) { float f[4] = { v }; gl_TexGenfv(c, name, f); }
API(void, TexGend)(GLenum c, GLenum name, GLdouble v) { gl_TexGenf(c, name, (float)v); }
API(void, TexGeni)(GLenum c, GLenum name, GLint v) { gl_TexGenf(c, name, (float)v); }
API(void, TexGendv)(GLenum c, GLenum name, const GLdouble *v)
{
    float f[4];
    for (int i = 0; i < 4; i++)
        f[i] = i && name == GL_TEXTURE_GEN_MODE ? 0 : (float)v[i];
    gl_TexGenfv(c, name, f);
}
API(void, TexGeniv)(GLenum c, GLenum name, const GLint *v)
{
    float f[4];
    for (int i = 0; i < 4; i++)
        f[i] = i && name == GL_TEXTURE_GEN_MODE ? 0 : (float)v[i];
    gl_TexGenfv(c, name, f);
}
API(void, GetTexGenfv)(GLenum c, GLenum name, GLfloat *p)
{
    const UNIT *u;
    OUT_OF_PRIM();
    if (c < GL_S || c > GL_Q)
        FAIL(GL_INVALID_ENUM);
    u = &gc->s.tex.unit[gc->s.tex.active];
    if (name == GL_TEXTURE_GEN_MODE)
        *p = (float)u->gen[c - GL_S].mode;
    else if (name == GL_OBJECT_PLANE || name == GL_EYE_PLANE)
        CopyMemory(p, name == GL_EYE_PLANE ? u->gen[c - GL_S].eye : u->gen[c - GL_S].object, 16);
    else
        error(GL_INVALID_ENUM);
}
API(void, GetTexGendv)(GLenum c, GLenum name, GLdouble *p)
{
    float f[4] = { 0 };
    gl_GetTexGenfv(c, name, f);
    for (int i = 0; i < (name == GL_TEXTURE_GEN_MODE ? 1 : 4); i++)
        p[i] = f[i];
}
API(void, GetTexGeniv)(GLenum c, GLenum name, GLint *p)
{
    float f[4] = { 0 };
    gl_GetTexGenfv(c, name, f);
    for (int i = 0; i < (name == GL_TEXTURE_GEN_MODE ? 1 : 4); i++)
        p[i] = (int)f[i];
}

/* ---------------------------------------------------------- extensions */

API(void, ActiveTextureARB)(GLenum u)
{
    OUT_OF_PRIM();
    if (u - GL_TEXTURE0_ARB >= UNITS && u - 0x835E >= 2)
        FAIL(GL_INVALID_ENUM);
    gc->s.tex.active = (int)(u - (u >= GL_TEXTURE0_ARB ? GL_TEXTURE0_ARB : 0x835E));
}
API(void, ClientActiveTextureARB)(GLenum u)
{
    OUT_OF_PRIM();
    if (u - GL_TEXTURE0_ARB >= UNITS && u - 0x835E >= 2)
        FAIL(GL_INVALID_ENUM);
    gc->client = (int)(u - (u >= GL_TEXTURE0_ARB ? GL_TEXTURE0_ARB : 0x835E));
}
/* Half-Life gives the shared palette other colours before each texture of a
 * model, again and again the same few hundred sets. Equal colours get equal
 * numbers, so that they need not go to the chip again. */
#define SETS 512
typedef struct { DWORD id; WORD next, sum; DWORD c[256]; } SET;
static SET sets[SETS];
static WORD set_list[256];              /* by their sum: the first, + 1 */
static DWORD changes;

/* 256 colours of size (3 or 4) bytes, as the program gives them */
static const SET *set_of(const BYTE *c, DWORD size)
{
    static int next;
    DWORD sum = 0;
    SET *s;
    int i;
    for (i = 0; i < 255; i += 6)        /* colour 255 may end where the memory does */
        sum = sum * 33 + (*(const DWORD *)(c + (DWORD)i * size) & 0xFFFFFF);
    sum = (sum ^ sum >> 8 ^ sum >> 16 ^ sum >> 24) & 255;
    for (i = set_list[sum] - 1; i >= 0; i = s->next - 1) {
        const BYTE *p = c;
        const DWORD alpha = size == 3 ? 0xFF000000 : 0;
        DWORD k = 0;
        s = &sets[i];
        while (k < 255 && (*(const DWORD *)p | alpha) == s->c[k])
            k++, p += size;
        if (k == 255 && ((p[0] | (DWORD)p[1] << 8 | (DWORD)p[2] << 16 | (size == 3 ? alpha : (DWORD)p[3] << 24)) == s->c[k]))
            return s;
    }
    i = next;
    next = (next + 1) % SETS;
    s = &sets[i];
    if (s->id) {                        /* the oldest goes */
        WORD *link = &set_list[s->sum];
        while (*link != i + 1)
            link = &sets[*link - 1].next;
        *link = s->next;
    }
    for (int k = 0; k < 256; k++, c += size)
        s->c[k] = c[0] | (DWORD)c[1] << 8 | (DWORD)c[2] << 16 | (size == 3 ? 255u : c[3]) << 24;
    s->sum = (WORD)sum;
    s->next = set_list[sum];
    set_list[sum] = (WORD)(i + 1);
    s->id = ++changes;
    return s;
}

API(void, ColorTableEXT)(GLenum target, GLenum internal, GLsizei n, GLenum format, GLenum type, const GLvoid *data)
{
    TEX *t = NULL;
    BYTE *c;
    STORE had;
    OUT_OF_PRIM();
    if (target != GL_SHARED_TEXTURE_PALETTE_EXT && !(t = bound(target)))
        return;
    if (n < 1 || n > 256 || n & (n - 1))
        FAIL(GL_INVALID_VALUE);
    if (n == 256 && data && type == GL_UNSIGNED_BYTE && (format == GL_RGB || format == GL_RGBA) && plain_transfer()) {
        const SET *s = set_of(data, format == GL_RGB ? 3 : 4);
        DWORD *id = t ? &t->pal_id : &gc->pal_id;
        if (*id == s->id)
            return;
        *id = s->id;
        *(t ? &t->npal : &gc->npal) = 256;
        CopyMemory(t ? t->pal : gc->pal, s->c, 1024);
        gc->dirty |= D_STATE;
        return;
    }
    had = gc->unpack;
    ZeroMemory(&gc->unpack, sizeof had);
    gc->unpack.align = 1;
    c = unpack_picture(n, 1, format, type, data);
    gc->unpack = had;
    if (!c)
        return;
    CopyMemory(t ? t->pal : gc->pal, c, (DWORD)n * 4);
    if (t) {
        t->npal = n;
        t->pal_id = ++changes;
    } else {
        gc->npal = n;
        gc->pal_id = ++changes;
    }
    drop(c);
    gc->dirty |= D_STATE;
}

/* the palette, and in *n its size */
static const BYTE *palette_of(GLenum target, int *n)
{
    const TEX *t;
    if (target == GL_SHARED_TEXTURE_PALETTE_EXT) {
        *n = gc->npal;
        return gc->pal[0];
    }
    if (!(t = bound(target)))
        return NULL;
    *n = t->npal;
    return t->pal[0];
}
API(void, GetColorTableEXT)(GLenum target, GLenum format, GLenum type, GLvoid *data)
{
    int n;
    const BYTE *p;
    OUT_OF_PRIM();
    if ((p = palette_of(target, &n)) && data)
        pack_row(data, p, n, format, type);
}
API(void, GetColorTableParameterivEXT)(GLenum target, GLenum name, GLint *v)
{
    int n;
    OUT_OF_PRIM();
    if (!palette_of(target, &n))
        return;
    switch (name) {
    case GL_COLOR_TABLE_FORMAT_EXT: *v = GL_RGBA; break;
    case GL_COLOR_TABLE_WIDTH_EXT: *v = n; break;
    case GL_COLOR_TABLE_RED_SIZE_EXT: case GL_COLOR_TABLE_GREEN_SIZE_EXT: case GL_COLOR_TABLE_BLUE_SIZE_EXT:
    case GL_COLOR_TABLE_ALPHA_SIZE_EXT: *v = 8; break;
    case GL_COLOR_TABLE_LUMINANCE_SIZE_EXT: case GL_COLOR_TABLE_INTENSITY_SIZE_EXT: *v = 0; break;
    default: error(GL_INVALID_ENUM);
    }
}
API(void, GetColorTableParameterfvEXT)(GLenum target, GLenum name, GLfloat *v)
{
    GLint i = 0;
    gl_GetColorTableParameterivEXT(target, name, &i);
    *v = (float)i;
}
