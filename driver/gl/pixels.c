/* ATIM6GL.DLL: pictures without textures. glDrawPixels and glBitmap draw
 * them as textures of the driver's own; only glReadPixels and glCopyPixels
 * make the CPU look at the frame buffer.
 * SPDX-License-Identifier: MIT */
#include "gl.h"

/* ---------------------------------------------------------- settings */

API(void, PixelStorei)(GLenum name, GLint v)
{
    OUT_OF_PRIM();
    if (name != GL_UNPACK_SWAP_BYTES && name != GL_UNPACK_LSB_FIRST && name != GL_PACK_SWAP_BYTES && name != GL_PACK_LSB_FIRST && v < 0)
        FAIL(GL_INVALID_VALUE);
    switch (name) {
    case GL_UNPACK_SWAP_BYTES: gc->unpack.swap = v != 0; break;
    case GL_UNPACK_LSB_FIRST: gc->unpack.lsb = v != 0; break;
    case GL_UNPACK_ROW_LENGTH: gc->unpack.row = v; break;
    case GL_UNPACK_SKIP_ROWS: gc->unpack.skip_rows = v; break;
    case GL_UNPACK_SKIP_PIXELS: gc->unpack.skip_pixels = v; break;
    case GL_PACK_SWAP_BYTES: gc->pack.swap = v != 0; break;
    case GL_PACK_LSB_FIRST: gc->pack.lsb = v != 0; break;
    case GL_PACK_ROW_LENGTH: gc->pack.row = v; break;
    case GL_PACK_SKIP_ROWS: gc->pack.skip_rows = v; break;
    case GL_PACK_SKIP_PIXELS: gc->pack.skip_pixels = v; break;
    case GL_UNPACK_ALIGNMENT: case GL_PACK_ALIGNMENT:
        if (v != 1 && v != 2 && v != 4 && v != 8)
            FAIL(GL_INVALID_VALUE);
        *(name == GL_PACK_ALIGNMENT ? &gc->pack.align : &gc->unpack.align) = v;
        break;
    default: error(GL_INVALID_ENUM);
    }
}
API(void, PixelStoref)(GLenum name, GLfloat v) { gl_PixelStorei(name, iround(v)); }

API(void, PixelTransferf)(GLenum name, GLfloat v)
{
    STATE *s = &gc->s;
    OUT_OF_PRIM();
    switch (name) {
    case GL_MAP_COLOR: s->pixel.map_color = v != 0; break;
    case GL_MAP_STENCIL: s->pixel.map_stencil = v != 0; break;
    case GL_INDEX_SHIFT: s->pixel.ishift = iround(v); break;
    case GL_INDEX_OFFSET: s->pixel.ioffset = iround(v); break;
    case GL_RED_SCALE: s->pixel.scale[0] = v; break;
    case GL_GREEN_SCALE: s->pixel.scale[1] = v; break;
    case GL_BLUE_SCALE: s->pixel.scale[2] = v; break;
    case GL_ALPHA_SCALE: s->pixel.scale[3] = v; break;
    case GL_RED_BIAS: s->pixel.bias[0] = v; break;
    case GL_GREEN_BIAS: s->pixel.bias[1] = v; break;
    case GL_BLUE_BIAS: s->pixel.bias[2] = v; break;
    case GL_ALPHA_BIAS: s->pixel.bias[3] = v; break;
    case GL_DEPTH_SCALE: s->pixel.zscale = v; break;
    case GL_DEPTH_BIAS: s->pixel.zbias = v; break;
    default: error(GL_INVALID_ENUM);
    }
}
API(void, PixelTransferi)(GLenum name, GLint v) { gl_PixelTransferf(name, (float)v); }
API(void, PixelZoom)(GLfloat x, GLfloat y)
{
    OUT_OF_PRIM();
    gc->s.pixel.zoom[0] = x;
    gc->s.pixel.zoom[1] = y;
}

static float *pixel_map(GLenum map, int n)
{
    int i = (int)(map - GL_PIXEL_MAP_I_TO_I);
    if (i < 0 || i > 9) {
        error(GL_INVALID_ENUM);
        return NULL;
    }
    if (n < 1 || n > 256 || (i < 6 && n & (n - 1))) {
        error(GL_INVALID_VALUE);
        return NULL;
    }
    gc->nmap[i] = n;
    return gc->map[i];
}
#define PIXEL_MAP(suffix, type, to, from) \
    API(void, PixelMap##suffix)(GLenum map, GLsizei n, const type *v) \
    { \
        float *m; \
        OUT_OF_PRIM(); \
        if ((m = pixel_map(map, n))) \
            for (int i = 0; i < n; i++) \
                m[i] = map <= GL_PIXEL_MAP_S_TO_S ? (float)v[i] : (float)(v[i] * (to)); \
    } \
    API(void, GetPixelMap##suffix)(GLenum map, type *v) \
    { \
        int k = (int)(map - GL_PIXEL_MAP_I_TO_I); \
        OUT_OF_PRIM(); \
        if (k < 0 || k > 9) \
            FAIL(GL_INVALID_ENUM); \
        for (int i = 0; i < gc->nmap[k]; i++) \
            v[i] = (type)(k < 2 ? gc->map[k][i] : gc->map[k][i] * (from)); \
    }
PIXEL_MAP(fv, GLfloat, 1.0f, 1.0f)
PIXEL_MAP(uiv, GLuint, 1.0 / 4294967295.0, 4294967040.0)
PIXEL_MAP(usv, GLushort, 1.0f / 65535, 65535.0f)

/* ------------------------------------------------------------ drawing */

#define TILE 256
static TEX *tiles[4];
static int next_tile;

static BOOL shape(TEX *t, int format)
{
    LEVEL *l = &t->level[0];
    if (t->format == format && l->data)
        return TRUE;
    chip_drop(t);
    drop(l->data);
    t->format = format;
    l->w = l->h = TILE;
    l->dirty = 1;
    l->y0 = 0;
    l->y1 = TILE;
    l->data = get((DWORD)(TILE * TILE * F_BYTES(format)) + 4);
    return l->data != NULL;
}
static TEX *own_tex(void)
{
    TEX *t = new_tex(1);
    if (t) {
        t->target = 1;
        t->min = t->mag = GL_NEAREST;
        t->wrap_s = t->wrap_t = GL_CLAMP;
        t->base = GL_RGBA;
    }
    return t;
}
static void rows_changed(LEVEL *l, int y0, int y1)
{
    if (!l->dirty)
        l->y0 = y0, l->y1 = y1;
    if (y0 < l->y0) l->y0 = y0;
    if (y1 > l->y1) l->y1 = y1;
    l->dirty = 1;
}

/* the first pixel whose middle is not before f */
static float snap(float f) { return (float)-ifloor(0.5f - f); }

static void draw_picture(int w, int h, const BYTE *rgba)
{
    const STATE *s = &gc->s;
    float zx = s->pixel.zoom[0], zy = s->pixel.zoom[1], x = s->cur.raster[0], y, z = s->cur.raster[2];
    BOOL alpha = s->on[E_BLEND] || s->on[E_ALPHA_TEST];
    int format, bytes;

    chip_target();
    if (!s->cur.raster_valid || !gc->win || gc->render != GL_RENDER)
        return;
    format = alpha ? (gc->win->bpp == 32 ? F_8888 : F_4444) : gc->win->bpp == 32 ? F_8888 : F_565;
    bytes = F_BYTES(format);
    y = s->cur.raster[1];
    if (zx == 1)
        x = snap(x);
    if (zy == 1)
        y = snap(y);
    y = (float)gc->win->h - y;
    for (int ty = 0; ty < h; ty += TILE)
        for (int tx = 0; tx < w; tx += TILE) {
            int tw = w - tx < TILE ? w - tx : TILE, th = h - ty < TILE ? h - ty : TILE;
            TEX **t = &tiles[next_tile++ & 3];
            LEVEL *l;
            if ((!*t && !(*t = own_tex())) || !shape(*t, format))
                FAIL(GL_OUT_OF_MEMORY);
            l = &(*t)->level[0];
            for (int i = 0; i < th; i++)
                to_format(format, l->data + i * TILE * bytes, rgba + ((ty + i) * w + tx) * 4, tw);
            rows_changed(l, 0, th);
            chip_quad_states(*t, FALSE);
            window_quad(x + zx * (float)tx, y - zy * (float)(ty + th), x + zx * (float)(tx + tw), y - zy * (float)ty, z, 0xFFFFFFFF,
                        0, (float)th / TILE, (float)tw / TILE, 0);
        }
}

API(void, DrawPixels)(GLsizei w, GLsizei h, GLenum format, GLenum type, const GLvoid *data)
{
    BYTE *c;
    OUT_OF_PRIM();
    if (w < 0 || h < 0)
        FAIL(GL_INVALID_VALUE);
    if (format == GL_DEPTH_COMPONENT || format == GL_STENCIL_INDEX) {
        lacks("glDrawPixels to the depths");
        return;
    }
    if (!w || !h || !(c = unpack_picture(w, h, format, type, data)))
        return;
    draw_picture(w, h, c);
    drop(c);
}

/* --------------------------------------------------------- glBitmap */

/* Bitmaps are mostly the letters of a font, drawn again and again: they
 * stay in one texture, found by what they look like. */
static TEX *atlas;
static struct { DWORD a, b; WORD w, h; BYTE x, y, used; } glyphs[1024];
static int shelf_x, shelf_y, shelf_h, nglyphs;
static DWORD atlas_age = 1;             /* one more each time the atlas starts anew */

static int glyph(int w, int h, const BYTE *p, DWORD row, int first, BOOL lsb)
{
    DWORD a = (DWORD)(w * 65599 + h), b = 5381;
    int k, bytes = (first + w + 7) / 8;
    LEVEL *l;
    for (int y = 0; y < h; y++)
        for (int i = 0; i < bytes; i++) {
            DWORD c = p[(DWORD)y * row + (DWORD)i];
            a = a * 65599 + c;
            b = (b ^ c) * 16777619;
        }
    a += (DWORD)(first * 2 + lsb);
    for (k = (int)(a >> 7 & 1023); glyphs[k].used; k = (k + 1) & 1023)
        if (glyphs[k].a == a && glyphs[k].b == b && glyphs[k].w == w && glyphs[k].h == h)
            return k;
    if (shelf_x + w > TILE) {
        shelf_x = 0;
        shelf_y += shelf_h;
        shelf_h = 0;
    }
    if (shelf_y + h > TILE || nglyphs > 900) {
        chip_flush();
        ZeroMemory(glyphs, sizeof glyphs);
        atlas_age++;
        shelf_x = shelf_y = shelf_h = nglyphs = 0;
        k = (int)(a >> 7 & 1023);
    }
    l = &atlas->level[0];
    for (int y = 0; y < h; y++) {
        WORD *to = (WORD *)l->data + (shelf_y + y) * TILE + shelf_x;
        const BYTE *from = p + (DWORD)y * row;
        for (int i = 0; i < w; i++) {
            int bit = first + i;
            to[i] = from[bit >> 3] >> (lsb ? bit & 7 : 7 - (bit & 7)) & 1 ? 0xFFFF : 0x7FFF;
        }
    }
    rows_changed(l, shelf_y, shelf_y + h);
    glyphs[k].a = a;
    glyphs[k].b = b;
    glyphs[k].w = (WORD)w;
    glyphs[k].h = (WORD)h;
    glyphs[k].x = (BYTE)shelf_x;
    glyphs[k].y = (BYTE)shelf_y;
    glyphs[k].used = 1;
    nglyphs++;
    shelf_x += w;
    if (h > shelf_h)
        shelf_h = h;
    return k;
}

/* known: where a display list keeps which glyph this is, or NULL */
void draw_bitmap(int w, int h, const float *move, const BYTE *bits, DWORD row, int first, BOOL lsb, DWORD *known)
{
    STATE *s = &gc->s;
    chip_target();
    if (w && h && bits && gc->render == GL_RENDER && gc->win) {
        static DWORD seen[4], packed;
        const DWORD *c = (const DWORD *)s->cur.raster_color;
        float x = (float)ifloor(s->cur.raster[0] - move[0]), y = (float)(gc->win->h - ifloor(s->cur.raster[1] - move[1]));
        if ((!atlas && !(atlas = own_tex())) || !shape(atlas, F_1555))
            FAIL(GL_OUT_OF_MEMORY);
        if (c[0] != seen[0] || c[1] != seen[1] || c[2] != seen[2] || c[3] != seen[3]) {
            CopyMemory(seen, c, sizeof seen);
            packed = pack_argb(s->cur.raster_color[0], s->cur.raster_color[1], s->cur.raster_color[2], s->cur.raster_color[3]);
        }
        for (int ty = 0; ty < h; ty += TILE)
            for (int tx = 0; tx < w; tx += TILE) {
                int tw = w - tx < TILE ? w - tx : TILE, th = h - ty < TILE ? h - ty : TILE, g;
                float s0, t0;
                if (known && *known >> 10 == atlas_age)
                    g = (int)(*known & 1023);
                else {
                    g = glyph(tw, th, bits + (DWORD)ty * row, row, first + tx, lsb);
                    if (known && w <= TILE && h <= TILE)
                        *known = atlas_age << 10 | (DWORD)g;
                }
                s0 = (float)glyphs[g].x * (1.0f / TILE);
                t0 = (float)glyphs[g].y * (1.0f / TILE);
                chip_quad_states(atlas, TRUE);
                window_quad(x + (float)tx, y - (float)(ty + th), x + (float)(tx + tw), y - (float)ty, s->cur.raster[2],
                            s->on[E_BLEND] || s->on[E_ALPHA_TEST] ? packed : packed | 0xFF000000,
                            s0, t0 + (float)th * (1.0f / TILE), s0 + (float)tw * (1.0f / TILE), t0);
            }
    }
    s->cur.raster[0] += move[2];
    s->cur.raster[1] += move[3];
}

API(void, Bitmap)(GLsizei w, GLsizei h, GLfloat xo, GLfloat yo, GLfloat xm, GLfloat ym, const GLubyte *bits)
{
    float move[] = { xo, yo, xm, ym };
    DWORD pixel, row, skip;
    OUT_OF_PRIM();
    if (w < 0 || h < 0)
        FAIL(GL_INVALID_VALUE);
    if (!gc->s.cur.raster_valid)
        return;
    picture_layout(&gc->unpack, w, GL_COLOR_INDEX, GL_BITMAP, &pixel, &row, &skip);
    draw_bitmap(w, h, move, bits ? bits + skip : NULL, row, gc->unpack.skip_pixels, gc->unpack.lsb, NULL);
}

/* ----------------------------------------------------------- reading */

API(void, ReadPixels)(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, GLvoid *out)
{
    DWORD pixel, row, skip;
    BOOL depth = format == GL_DEPTH_COMPONENT || format == GL_STENCIL_INDEX;
    int pitch, from, n, bytes;
    BYTE *c, *p;
    OUT_OF_PRIM();
    if (w < 0 || h < 0)
        FAIL(GL_INVALID_VALUE);
    if (!picture_layout(&gc->pack, w, format, type, &pixel, &row, &skip))
        FAIL(GL_INVALID_ENUM);
    if (format == GL_COLOR_INDEX || type == GL_BITMAP || (gc->win && depth && !gc->win->zbits) ||
        (gc->win && format == GL_STENCIL_INDEX && gc->win->zbits != 24))
        FAIL(GL_INVALID_OPERATION);
    if (!w || !h || !gc->win)
        return;
    if (!(c = get((DWORD)w * 4 + 4)))
        FAIL(GL_OUT_OF_MEMORY);
    from = x < 0 ? -x : 0;              /* what the window has of each row */
    n = (x + w > gc->win->w ? gc->win->w - x : w) - from;
    if ((p = chip_lock(depth, &pitch))) {
        const BOOL deep = depth && gc->win->zbits == 24;        /* the stencil is above the depth */
        bytes = depth ? deep ? 4 : 2 : gc->win->bpp / 8;
        for (int i = 0; i < h; i++) {
            BYTE *to = (BYTE *)out + skip + (DWORD)i * row;
            int line = gc->win->h - 1 - (y + i);
            const BYTE *src = p + line * pitch + (x + from) * bytes;
            if (line < 0 || line >= gc->win->h || n <= 0)
                continue;
            if (!depth) {
                from_format(bytes == 4 ? F_8888 : F_565, c, src, n, NULL);
                for (int k = 3; bytes == 4 && k < 4 * n; k += 4)
                    c[k] = 255;
                pack_row(to + (DWORD)from * pixel, c, n, format, type);
                continue;
            }
            for (int k = 0; k < n; k++) {
                const DWORD raw = deep ? ((const DWORD *)src)[k] : ((const WORD *)src)[k];
                const DWORD z = deep ? raw << 8 | (raw >> 16 & 255) : raw * 0x10001;    /* 32 bits of the depth */
                BYTE *q = to + (DWORD)(from + k) * pixel;
                if (format == GL_STENCIL_INDEX)
                    switch (type) {
                    case GL_FLOAT: *(float *)q = (float)(raw >> 24); continue;
                    case GL_UNSIGNED_INT: case GL_INT: *(DWORD *)q = raw >> 24; continue;
                    case GL_UNSIGNED_SHORT: case GL_SHORT: *(WORD *)q = (WORD)(raw >> 24); continue;
                    default: *q = (BYTE)(raw >> 24); continue;
                    }
                switch (type) {
                case GL_FLOAT:
                    *(float *)q = (deep ? (float)(raw & 0xFFFFFF) / 16777215 : (float)raw / 65535) * gc->s.pixel.zscale + gc->s.pixel.zbias;
                    break;
                case GL_UNSIGNED_INT: *(DWORD *)q = z; break;
                case GL_INT: *(DWORD *)q = z >> 1; break;
                case GL_UNSIGNED_SHORT: *(WORD *)q = (WORD)(z >> 16); break;
                case GL_SHORT: *(WORD *)q = (WORD)(z >> 17); break;
                case GL_UNSIGNED_BYTE: *q = (BYTE)(z >> 24); break;
                case GL_BYTE: *q = (BYTE)(z >> 25); break;
                }
            }
        }
        chip_unlock(depth);
    }
    drop(c);
}

API(void, CopyPixels)(GLint x, GLint y, GLsizei w, GLsizei h, GLenum what)
{
    STORE had = gc->pack;
    BYTE *c;
    OUT_OF_PRIM();
    if (w < 0 || h < 0)
        FAIL(GL_INVALID_VALUE);
    if (what != GL_COLOR) {
        if (what != GL_DEPTH && what != GL_STENCIL)
            FAIL(GL_INVALID_ENUM);
        lacks("glCopyPixels of depths");
        return;
    }
    if (!w || !h)
        return;
    if (!(c = get((DWORD)(w * h * 4))))
        FAIL(GL_OUT_OF_MEMORY);
    ZeroMemory(&gc->pack, sizeof gc->pack);
    gc->pack.align = 1;
    gl_ReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, c);
    gc->pack = had;
    draw_picture(w, h, c);
    drop(c);
}
