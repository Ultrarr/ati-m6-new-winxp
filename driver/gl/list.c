/* ATIM6GL.DLL: display lists, and the tables of all functions. A list is the
 * calls one behind the other: which function, its arguments, and what they
 * point to.
 * SPDX-License-Identifier: MIT */
#include "gl.h"

enum { RAW = -1, OWN = -2, NOW = -3 };
static const struct { short kind; BYTE args; } info[] = {       /* args: in DWORDs */
#define GL(name, bytes, kind) { kind, (bytes) / 4 },
#include "table.h"
#include "ext.h"
#undef GL
};
enum {
#define GL(name, bytes, kind) I_##name,
#include "table.h"
#include "ext.h"
#undef GL
    EVERY
};

const PROC exec_table[] = {
#define GL(name, bytes, kind) (PROC)gl_##name,
#include "table.h"
#include "ext.h"
#undef GL
};
const PROC *now_table = exec_table;

/* ---------------------------------------------------------- the list */

typedef struct LIST {
    GLuint name;
    struct LIST *link;
    DWORD *code;
    DWORD used, room;                   /* DWORDs */
} LIST;
/* A call: its number and flags, its DWORDs, its arguments; what the last one
 * points to if DATA. */
#define DATA    0x10000
#define PICTURE 0x20000                 /* the data is packed; bits of glPixelStore: */
#define LSB     0x40000
#define SWAP    0x80000

static LIST *making;
static int depth;

static LIST *find(GLuint name)
{
    LIST *l = gc->lists->list[name & 255];
    while (l && l->name != name)
        l = l->link;
    return l;
}
static void free_list(LIST *l)
{
    drop(l->code);
    drop(l);
}
void free_lists(LISTS *l)
{
    for (int i = 0; i < 256; i++)
        while (l->list[i]) {
            LIST *x = l->list[i];
            l->list[i] = x->link;
            free_list(x);
        }
}

/* room for a call; NULL: no memory */
static DWORD *add(int i, DWORD flags, const DWORD *args, DWORD data)
{
    DWORD n = info[i].args, all = 2 + n + (data + 3) / 4, *p;
    if (making->used + all > making->room) {
        DWORD room = making->room * 2 > making->used + all ? making->room * 2 : making->used + all + 256;
        if (!(p = regrow(making->code, room * 4))) {
            error(GL_OUT_OF_MEMORY);
            return NULL;
        }
        making->code = p;
        making->room = room;
    }
    p = making->code + making->used;
    making->used += all;
    p[0] = (DWORD)i | flags;
    p[1] = all;
    CopyMemory(p + 2, args, n * 4);
    return p + 2 + n;
}

/* a function of n DWORDs on the stack, which it takes away */
static inline void call(PROC f, const DWORD *args, DWORD n)
{
    int a, c, d;
    __asm__ volatile(
        "movl %%esp, %%esi\n"
        "1: decl %%ecx\n"
        "js 2f\n"
        "pushl (%%edx,%%ecx,4)\n"
        "jmp 1b\n"
        "2: call *%%eax\n"
        "movl %%esi, %%esp"
        : "=a"(a), "=c"(c), "=d"(d) : "0"(f), "1"(n), "2"(args) : "esi", "memory", "cc");
}

static void finish(int i, const void *args)
{
    if (gc->list_mode == GL_COMPILE_AND_EXECUTE)
        call(exec_table[i], args, info[i].args);
}
static void keep(int i, DWORD flags, const void *args, const void *data, DWORD bytes)
{
    DWORD *p = add(i, flags | DATA, args, bytes);
    if (p)
        CopyMemory(p, data, bytes);
    finish(i, args);
}

/* what the stubs below call */
static void WINAPI __attribute__((used)) save(int i, const DWORD *args) __asm__("_save_call");
static void WINAPI save(int i, const DWORD *args)
{
    if (info[i].kind == RAW) {
        add(i, 0, args, 0);
        finish(i, args);
    } else
        keep(i, 0, args, (const void *)args[info[i].args - 1], (DWORD)info[i].kind);
}

/* For each function one that keeps a call of it, save_x, and one that goes
 * to whichever the table of the moment has, go_x. */
#define STR1(x) #x
#define STR(x) STR1(x)
#define STUB(name, bytes, n) \
    ".globl _save_" #name "\n_save_" #name ":\n leal 4(%esp), %eax\n pushl %eax\n pushl $(" STR(n) ")\n call _save_call\n ret $" #bytes "\n" \
    ".globl _go_" #name "\n_go_" #name ":\n movl _now_table, %eax\n jmp *(" STR(n) ")*4(%eax)\n"
enum { STUBS_FROM = __COUNTER__ + 1 };
__asm__(".text\n"
#define GL(name, bytes, kind) STUB(name, bytes, __COUNTER__ - 1)
#include "table.h"
#include "ext.h"
#undef GL
);
_Static_assert(STUBS_FROM == 1, "the stubs count from 0");

/* ------------------------------------------- calls with more to keep */

#define OWN_(name) static void WINAPI own_##name

static int numbers_of(GLenum name)
{
    switch (name) {
    case GL_AMBIENT: case GL_DIFFUSE: case GL_SPECULAR: case GL_POSITION: case GL_EMISSION: case GL_AMBIENT_AND_DIFFUSE:
    case GL_FOG_COLOR: case GL_TEXTURE_BORDER_COLOR: case GL_TEXTURE_ENV_COLOR: case GL_OBJECT_PLANE: case GL_EYE_PLANE:
    case GL_LIGHT_MODEL_AMBIENT: return 4;
    case GL_SPOT_DIRECTION: case GL_COLOR_INDEXES: case GL_DISTANCE_ATTENUATION_EXT: return 3;
    }
    return 1;
}
#define PARAMS2(f, type) \
    OWN_(f)(GLenum name, const type *v) { DWORD a[] = { name, (DWORD)v }; keep(I_##f, 0, a, v, (DWORD)numbers_of(name) * sizeof *v); }
#define PARAMS3(f, type) \
    OWN_(f)(GLenum x, GLenum name, const type *v) \
    { DWORD a[] = { x, name, (DWORD)v }; keep(I_##f, 0, a, v, (DWORD)numbers_of(name) * sizeof *v); }
PARAMS2(Fogfv, GLfloat) PARAMS2(Fogiv, GLint) PARAMS2(LightModelfv, GLfloat) PARAMS2(LightModeliv, GLint)
PARAMS2(PointParameterfvEXT, GLfloat)
PARAMS3(Lightfv, GLfloat) PARAMS3(Lightiv, GLint) PARAMS3(Materialfv, GLfloat) PARAMS3(Materialiv, GLint)
PARAMS3(TexParameterfv, GLfloat) PARAMS3(TexParameteriv, GLint) PARAMS3(TexEnvfv, GLfloat) PARAMS3(TexEnviv, GLint)
PARAMS3(TexGenfv, GLfloat) PARAMS3(TexGeniv, GLint) PARAMS3(TexGendv, GLdouble)

extern void WINAPI raw_Rectf(GLfloat, GLfloat, GLfloat, GLfloat) __asm__("_save_Rectf");
OWN_(Rectfv)(const GLfloat *a, const GLfloat *b) { raw_Rectf(a[0], a[1], b[0], b[1]); }
OWN_(Rectdv)(const GLdouble *a, const GLdouble *b) { raw_Rectf((float)a[0], (float)a[1], (float)b[0], (float)b[1]); }
OWN_(Rectiv)(const GLint *a, const GLint *b) { raw_Rectf((float)a[0], (float)a[1], (float)b[0], (float)b[1]); }
OWN_(Rectsv)(const GLshort *a, const GLshort *b) { raw_Rectf(a[0], a[1], b[0], b[1]); }

static int name_size(GLenum type)
{
    switch (type) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_2_BYTES: return 2;
    case GL_3_BYTES: return 3;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: case GL_4_BYTES: return 4;
    }
    return 0;
}
OWN_(CallLists)(GLsizei n, GLenum type, const GLvoid *p)
{
    DWORD a[] = { (DWORD)n, type, (DWORD)p };
    if (n < 0)
        FAIL(GL_INVALID_VALUE);
    if (!name_size(type))
        FAIL(GL_INVALID_ENUM);
    keep(I_CallLists, 0, a, p, (DWORD)(n * name_size(type)));
}
OWN_(PixelMapfv)(GLenum m, GLsizei n, const GLfloat *v) { DWORD a[] = { m, (DWORD)n, (DWORD)v }; keep(I_PixelMapfv, 0, a, v, (DWORD)n * 4); }
OWN_(PixelMapuiv)(GLenum m, GLsizei n, const GLuint *v) { DWORD a[] = { m, (DWORD)n, (DWORD)v }; keep(I_PixelMapuiv, 0, a, v, (DWORD)n * 4); }
OWN_(PixelMapusv)(GLenum m, GLsizei n, const GLushort *v) { DWORD a[] = { m, (DWORD)n, (DWORD)v }; keep(I_PixelMapusv, 0, a, v, (DWORD)n * 2); }
OWN_(PolygonStipple)(const GLubyte *m) { DWORD a[] = { (DWORD)m }; keep(I_PolygonStipple, 0, a, m, 128); }
OWN_(PrioritizeTextures)(GLsizei n, const GLuint *t, const GLclampf *p) { gl_PrioritizeTextures(n, t, p); }     /* a hint only */

static int map_size(GLenum t)
{
    static const BYTE sizes[9] = { 4, 1, 3, 1, 2, 3, 4, 3, 4 };
    t -= t >= GL_MAP2_COLOR_4 ? GL_MAP2_COLOR_4 : GL_MAP1_COLOR_4;
    return t < 9 ? sizes[t] : 0;
}
static void save_map(BOOL two, GLenum t, float u1, float u2, int us, int uo, float v1, float v2, int vs, int vo, const void *p, BOOL dbl)
{
    union { float f; DWORD d; } a = { u1 }, b = { u2 }, c = { v1 }, d = { v2 };
    int size = map_size(t);
    float *f, *to;
    if (!size)
        FAIL(GL_INVALID_ENUM);
    if (us < size || vs < size || uo < 1 || vo < 1 || uo > 30 || vo > 30)
        FAIL(GL_INVALID_VALUE);
    if (!(f = to = get((DWORD)(uo * vo * size) * 4)))
        FAIL(GL_OUT_OF_MEMORY);
    for (int i = 0; i < uo; i++)
        for (int j = 0; j < vo; j++)
            for (int k = 0; k < size; k++) {
                int at = i * us + j * vs + k;
                *to++ = dbl ? (float)((const double *)p)[at] : ((const float *)p)[at];
            }
    if (two) {
        DWORD x[] = { t, a.d, b.d, (DWORD)(vo * size), (DWORD)uo, c.d, d.d, (DWORD)size, (DWORD)vo, (DWORD)f };
        keep(I_Map2f, 0, x, f, (DWORD)(uo * vo * size) * 4);
    } else {
        DWORD x[] = { t, a.d, b.d, (DWORD)size, (DWORD)uo, (DWORD)f };
        keep(I_Map1f, 0, x, f, (DWORD)(uo * size) * 4);
    }
    drop(f);
}
OWN_(Map1f)(GLenum t, GLfloat a, GLfloat b, GLint s, GLint o, const GLfloat *p) { save_map(FALSE, t, a, b, s, o, 0, 1, 4, 1, p, FALSE); }
OWN_(Map1d)(GLenum t, GLdouble a, GLdouble b, GLint s, GLint o, const GLdouble *p)
{
    save_map(FALSE, t, (float)a, (float)b, s, o, 0, 1, 4, 1, p, TRUE);
}
OWN_(Map2f)(GLenum t, GLfloat a, GLfloat b, GLint s, GLint o, GLfloat c, GLfloat d, GLint vs, GLint vo, const GLfloat *p)
{
    save_map(TRUE, t, a, b, s, o, c, d, vs, vo, p, FALSE);
}
OWN_(Map2d)(GLenum t, GLdouble a, GLdouble b, GLint s, GLint o, GLdouble c, GLdouble d, GLint vs, GLint vo, const GLdouble *p)
{
    save_map(TRUE, t, (float)a, (float)b, s, o, (float)c, (float)d, vs, vo, p, TRUE);
}

/* ---------------------------------------------------------- pictures */

/* A picture with its rows close together: glPixelStore at the time of the
 * call counts, not that when the list is drawn. */
static void save_picture(int i, const void *args, int w, int h, GLenum format, GLenum type, const void *data)
{
    DWORD pixel, row, skip, size = packed_size(w, h, format, type), *p, tight;
    DWORD flags = PICTURE | (gc->unpack.lsb ? LSB : 0) | (gc->unpack.swap ? SWAP : 0);
    if (!data || !size) {
        add(i, flags, args, 0);
        finish(i, args);
        return;
    }
    if (!(p = add(i, flags | DATA, args, size)))
        return;
    picture_layout(&gc->unpack, w, format, type, &pixel, &row, &skip);
    p[-1] = 0;                          /* the pointer's place: see I_Bitmap in play() */
    tight = size / (DWORD)h;
    for (int y = 0; y < h; y++) {
        BYTE *to = (BYTE *)p + (DWORD)y * tight;
        const BYTE *from = (const BYTE *)data + skip + (DWORD)y * row;
        if (type == GL_BITMAP && gc->unpack.skip_pixels)
            for (int k = 0; k < w; k++) {
                int b = k + gc->unpack.skip_pixels;
                if (gc->unpack.lsb)
                    to[k >> 3] = (BYTE)((k & 7 ? to[k >> 3] : 0) | (from[b >> 3] >> (b & 7) & 1) << (k & 7));
                else
                    to[k >> 3] = (BYTE)((k & 7 ? to[k >> 3] : 0) | (from[b >> 3] >> (7 - (b & 7)) & 1) << (7 - (k & 7)));
            }
        else
            CopyMemory(to, from, tight);
    }
    finish(i, args);
}
OWN_(TexImage1D)(GLenum target, GLint level, GLint internal, GLsizei w, GLint border, GLenum format, GLenum type, const GLvoid *p)
{
    DWORD a[] = { target, (DWORD)level, (DWORD)internal, (DWORD)w, (DWORD)border, format, type, (DWORD)p };
    if (target == GL_PROXY_TEXTURE_1D)
        gl_TexImage1D(target, level, internal, w, border, format, type, p);
    else
        save_picture(I_TexImage1D, a, w, 1, format, type, p);
}
OWN_(TexImage2D)(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format, GLenum type, const GLvoid *p)
{
    DWORD a[] = { target, (DWORD)level, (DWORD)internal, (DWORD)w, (DWORD)h, (DWORD)border, format, type, (DWORD)p };
    if (target == GL_PROXY_TEXTURE_2D)
        gl_TexImage2D(target, level, internal, w, h, border, format, type, p);
    else
        save_picture(I_TexImage2D, a, w, h, format, type, p);
}
OWN_(TexSubImage1D)(GLenum target, GLint level, GLint x, GLsizei w, GLenum format, GLenum type, const GLvoid *p)
{
    DWORD a[] = { target, (DWORD)level, (DWORD)x, (DWORD)w, format, type, (DWORD)p };
    save_picture(I_TexSubImage1D, a, w, 1, format, type, p);
}
OWN_(TexSubImage2D)(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const GLvoid *p)
{
    DWORD a[] = { target, (DWORD)level, (DWORD)x, (DWORD)y, (DWORD)w, (DWORD)h, format, type, (DWORD)p };
    save_picture(I_TexSubImage2D, a, w, h, format, type, p);
}
OWN_(DrawPixels)(GLsizei w, GLsizei h, GLenum format, GLenum type, const GLvoid *p)
{
    DWORD a[] = { (DWORD)w, (DWORD)h, format, type, (DWORD)p };
    save_picture(I_DrawPixels, a, w, h, format, type, p);
}
OWN_(Bitmap)(GLsizei w, GLsizei h, GLfloat xo, GLfloat yo, GLfloat xm, GLfloat ym, const GLubyte *p)
{
    union { float f; DWORD d; } f[] = { { xo }, { yo }, { xm }, { ym } };
    DWORD a[] = { (DWORD)w, (DWORD)h, f[0].d, f[1].d, f[2].d, f[3].d, (DWORD)p };
    save_picture(I_Bitmap, a, w, h, GL_COLOR_INDEX, GL_BITMAP, p);
}
OWN_(ColorTableEXT)(GLenum target, GLenum internal, GLsizei n, GLenum format, GLenum type, const GLvoid *p)
{
    DWORD a[] = { target, internal, (DWORD)n, format, type, (DWORD)p };
    keep(I_ColorTableEXT, 0, a, p, packed_size(n, 1, format, type));
}

/* compressed ones: bytes whose number the program gives */
OWN_(CompressedTexImage2DARB)(GLenum target, GLint level, GLenum internal, GLsizei w, GLsizei h, GLint border, GLsizei n, const GLvoid *p)
{
    DWORD a[] = { target, (DWORD)level, internal, (DWORD)w, (DWORD)h, (DWORD)border, (DWORD)n, (DWORD)p };
    if (target == GL_PROXY_TEXTURE_2D || target == GL_PROXY_TEXTURE_CUBE_MAP_ARB || n < 0 || !p)
        gl_CompressedTexImage2DARB(target, level, internal, w, h, border, n, p);
    else
        keep(I_CompressedTexImage2DARB, 0, a, p, (DWORD)n);
}
OWN_(CompressedTexImage1DARB)(GLenum target, GLint level, GLenum internal, GLsizei w, GLint border, GLsizei n, const GLvoid *p)
{
    gl_CompressedTexImage1DARB(target, level, internal, w, border, n, p);       /* an error in any case */
}
OWN_(CompressedTexSubImage2DARB)(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLsizei n, const GLvoid *p)
{
    DWORD a[] = { target, (DWORD)level, (DWORD)x, (DWORD)y, (DWORD)w, (DWORD)h, format, (DWORD)n, (DWORD)p };
    if (n >= 0 && p)
        keep(I_CompressedTexSubImage2DARB, 0, a, p, (DWORD)n);
}
OWN_(CompressedTexSubImage1DARB)(GLenum target, GLint level, GLint x, GLsizei w, GLenum format, GLsizei n, const GLvoid *p)
{
    gl_CompressedTexSubImage1DARB(target, level, x, w, format, n, p);
}

/* ------------------------------------------------------------- arrays */

static void f_call(int i, const float *f) { save(i, (const DWORD *)f); }
static void save_element(int i)
{
    ELEMENT e;
    fetch(i, &e);
    if (gc->edges.on) {
        DWORD on = e.edge;
        save(I_EdgeFlag, &on);
    }
    if (gc->normals.on)
        f_call(I_Normal3f, e.normal);
    if (gc->colors.on)
        f_call(I_Color4f, e.color);
    if (gc->coords[0].on)
        f_call(I_TexCoord4f, e.st[0]);
    for (int u = 1; u < UNITS; u++)
        if (gc->coords[u].on) {
            struct { GLenum unit; float st[4]; } a = { .unit = GL_TEXTURE0_ARB + (GLenum)u };
            CopyMemory(a.st, e.st[u], 16);
            save(I_MultiTexCoord4fARB, (const DWORD *)&a);
        }
    if (gc->vertex.on)
        f_call(I_Vertex4f, e.pos);
}
OWN_(ArrayElement)(GLint i) { save_element(i); }
OWN_(DrawArrays)(GLenum mode, GLint first, GLsizei n)
{
    save(I_Begin, (const DWORD *)&mode);
    for (int i = 0; i < n; i++)
        save_element(first + i);
    save(I_End, NULL);
}
OWN_(DrawElements)(GLenum mode, GLsizei n, GLenum type, const GLvoid *p)
{
    save(I_Begin, (const DWORD *)&mode);
    for (int i = 0; i < n; i++)
        save_element(type == GL_UNSIGNED_BYTE ? ((const BYTE *)p)[i] : type == GL_UNSIGNED_SHORT ? ((const WORD *)p)[i] : ((const int *)p)[i]);
    save(I_End, NULL);
}
OWN_(DrawRangeElementsEXT)(GLenum mode, GLuint a, GLuint z, GLsizei n, GLenum type, const GLvoid *p) { own_DrawElements(mode, n, type, p); }

/* ------------------------------------------------------------- tables */

#define GL(name, bytes, kind) extern void raw_##name(void) __asm__("_save_" #name); extern void go_##name(void);
#define raw_Rectf raw_Rectf_
#include "table.h"
#include "ext.h"
#undef GL
#define K_RAW(name) (PROC)raw_##name
#define K_OWN(name) (PROC)own_##name
#define K_NOW(name) (PROC)gl_##name
#define K_1 K_RAW
#define K_2 K_RAW
#define K_3 K_RAW
#define K_4 K_RAW
#define K_6 K_RAW
#define K_8 K_RAW
#define K_12 K_RAW
#define K_16 K_RAW
#define K_24 K_RAW
#define K_32 K_RAW
#define K_64 K_RAW
#define K_128 K_RAW
const PROC save_table[] = {
#define GL(name, bytes, kind) K_##kind(name),
#include "table.h"
#include "ext.h"
#undef GL
};

PROC extension(const char *name)
{
    static const struct { const char *name; void (*f)(void); } list[] = {
#define GL(name, bytes, kind) { #name, go_##name },
#include "ext.h"
#undef GL
        { "SelectTextureSGIS", go_ActiveTextureARB }, { "SelectTextureCoordSetSGIS", go_ClientActiveTextureARB },
        { "MTexCoord1fSGIS", go_MultiTexCoord1fARB }, { "MTexCoord1fvSGIS", go_MultiTexCoord1fvARB },
        { "MTexCoord2fSGIS", go_MultiTexCoord2fARB }, { "MTexCoord2fvSGIS", go_MultiTexCoord2fvARB },
        { "MTexCoord3fSGIS", go_MultiTexCoord3fARB }, { "MTexCoord3fvSGIS", go_MultiTexCoord3fvARB },
        { "MTexCoord4fSGIS", go_MultiTexCoord4fARB }, { "MTexCoord4fvSGIS", go_MultiTexCoord4fvARB },
        { "MultiTexCoord1fSGIS", go_MultiTexCoord1fARB }, { "MultiTexCoord1fvSGIS", go_MultiTexCoord1fvARB },
        { "MultiTexCoord2fSGIS", go_MultiTexCoord2fARB }, { "MultiTexCoord2fvSGIS", go_MultiTexCoord2fvARB },
        { "MultiTexCoord3fSGIS", go_MultiTexCoord3fARB }, { "MultiTexCoord3fvSGIS", go_MultiTexCoord3fvARB },
        { "MultiTexCoord4fSGIS", go_MultiTexCoord4fARB }, { "MultiTexCoord4fvSGIS", go_MultiTexCoord4fvARB },
        { "PointParameterfARB", go_PointParameterfEXT }, { "PointParameterfvARB", go_PointParameterfvEXT },
        { "PointParameterfSGIS", go_PointParameterfEXT }, { "PointParameterfvSGIS", go_PointParameterfvEXT },
        { "DrawRangeElements", go_DrawRangeElementsEXT },
        { "CompressedTexImage3D", go_CompressedTexImage3DARB }, { "CompressedTexImage2D", go_CompressedTexImage2DARB },
        { "CompressedTexImage1D", go_CompressedTexImage1DARB }, { "CompressedTexSubImage3D", go_CompressedTexSubImage3DARB },
        { "CompressedTexSubImage2D", go_CompressedTexSubImage2DARB }, { "CompressedTexSubImage1D", go_CompressedTexSubImage1DARB },
        { "GetCompressedTexImage", go_GetCompressedTexImageARB },
        { "BindTextureEXT", go_BindTexture }, { "GenTexturesEXT", go_GenTextures }, { "DeleteTexturesEXT", go_DeleteTextures },
        { "IsTextureEXT", go_IsTexture }, { "PrioritizeTexturesEXT", go_PrioritizeTextures },
        { "AreTexturesResidentEXT", go_AreTexturesResident }, { "TexSubImage1DEXT", go_TexSubImage1D },
        { "TexSubImage2DEXT", go_TexSubImage2D }, { "CopyTexImage1DEXT", go_CopyTexImage1D }, { "CopyTexImage2DEXT", go_CopyTexImage2D },
        { "CopyTexSubImage1DEXT", go_CopyTexSubImage1D }, { "CopyTexSubImage2DEXT", go_CopyTexSubImage2D },
        { "ArrayElementEXT", go_ArrayElement }, { "DrawArraysEXT", go_DrawArrays }, { "GetPointervEXT", go_GetPointerv },
    };
    if (name[0] == 'g' && name[1] == 'l')
        for (int i = 0; i < COUNT(list); i++)
            if (!lstrcmpA(list[i].name, name + 2))
                return (PROC)list[i].f;
    return NULL;
}

/* ------------------------------------------------- the lists themselves */

static void play(GLuint name)
{
    const LIST *l = find(name);
    const DWORD *p, *end;
    if (!l || depth == 64)
        return;
    depth++;
    /* a list may not change itself: glNewList has no effect in lists */
    for (p = l->code, end = p + l->used; p < end; p += p[1]) {
        int i = (int)(p[0] & 0xFFFF);
        DWORD n = info[i].args;
        if (i == I_Bitmap && p[0] & DATA && gc->prim == OUTSIDE) {      /* a letter: the call remembers its glyph */
            if (gc->s.cur.raster_valid)
                draw_bitmap((int)p[2], (int)p[3], (const float *)(p + 4), (const BYTE *)(p + 9), (p[2] + 7) / 8, 0, (p[0] & LSB) != 0,
                            (DWORD *)(p + 8));
        } else if (p[0] & (DATA | PICTURE)) {
            DWORD a[16];
            CopyMemory(a, p + 2, n * 4);
            if (p[0] & DATA)
                a[n - 1] = (DWORD)(p + 2 + n);
            if (p[0] & PICTURE) {
                STORE had = gc->unpack;
                ZeroMemory(&gc->unpack, sizeof had);
                gc->unpack.align = 1;
                gc->unpack.lsb = (p[0] & LSB) != 0;
                gc->unpack.swap = (p[0] & SWAP) != 0;
                call(exec_table[i], a, n);
                gc->unpack = had;
            } else
                call(exec_table[i], a, n);
        } else
            call(exec_table[i], p + 2, n);
    }
    depth--;
}

API(void, CallList)(GLuint name) { play(name); }
API(void, CallLists)(GLsizei n, GLenum type, const GLvoid *q)
{
    const BYTE *b = q;
    DWORD base = gc->s.list.base;
    if (n < 0)
        FAIL(GL_INVALID_VALUE);
    if (!name_size(type))
        FAIL(GL_INVALID_ENUM);
    for (int i = 0; i < n; i++) {
        DWORD x = 0;
        switch (type) {
        case GL_BYTE: x = (DWORD)((const signed char *)q)[i]; break;
        case GL_UNSIGNED_BYTE: x = b[i]; break;
        case GL_SHORT: x = (DWORD)((const short *)q)[i]; break;
        case GL_UNSIGNED_SHORT: x = ((const WORD *)q)[i]; break;
        case GL_INT: case GL_UNSIGNED_INT: x = ((const DWORD *)q)[i]; break;
        case GL_FLOAT: x = (DWORD)(int)((const float *)q)[i]; break;
        case GL_2_BYTES: x = (DWORD)(b[2 * i] << 8 | b[2 * i + 1]); break;
        case GL_3_BYTES: x = (DWORD)(b[3 * i] << 16 | b[3 * i + 1] << 8 | b[3 * i + 2]); break;
        case GL_4_BYTES: x = (DWORD)b[4 * i] << 24 | (DWORD)(b[4 * i + 1] << 16 | b[4 * i + 2] << 8 | b[4 * i + 3]); break;
        }
        play(base + x);
    }
}
API(void, ListBase)(GLuint base) { OUT_OF_PRIM(); gc->s.list.base = base; }

API(void, NewList)(GLuint name, GLenum mode)
{
    OUT_OF_PRIM();
    if (!name)
        FAIL(GL_INVALID_VALUE);
    if (mode != GL_COMPILE && mode != GL_COMPILE_AND_EXECUTE)
        FAIL(GL_INVALID_ENUM);
    if (gc->list)
        FAIL(GL_INVALID_OPERATION);
    if (!(making = get(sizeof *making)))
        FAIL(GL_OUT_OF_MEMORY);
    making->name = name;
    gc->list = name;
    gc->list_mode = mode;
    switch_table(TRUE);
}
static void remove(GLuint name)
{
    for (LIST **p = &gc->lists->list[name & 255]; *p; p = &(*p)->link)
        if ((*p)->name == name) {
            LIST *l = *p;
            *p = l->link;
            free_list(l);
            return;
        }
}
static void insert(LIST *l)
{
    l->link = gc->lists->list[l->name & 255];
    gc->lists->list[l->name & 255] = l;
}
API(void, EndList)(void)
{
    DWORD *p;
    OUT_OF_PRIM();
    if (!gc->list)
        FAIL(GL_INVALID_OPERATION);
    if (making->used && (p = regrow(making->code, making->used * 4))) {
        making->code = p;
        making->room = making->used;
    }
    remove(gc->list);
    insert(making);
    making = NULL;
    gc->list = 0;
    gc->list_mode = 0;
    switch_table(FALSE);
}
API(void, DeleteLists)(GLuint name, GLsizei n)
{
    OUT_OF_PRIM();
    if (n < 0)
        FAIL(GL_INVALID_VALUE);
    if (n > 65536) {                    /* rather all that there are */
        for (int i = 0; i < 256; i++)
            for (LIST *l = gc->lists->list[i], *next; l; l = next) {
                next = l->link;
                if (l->name - name < (DWORD)n)
                    remove(l->name);
            }
        return;
    }
    while (n--)
        remove(name++);
}
API(GLboolean, IsList)(GLuint name)
{
    OUT_OF_PRIM(0);
    return name && find(name) != NULL;
}
API(GLuint, GenLists)(GLsizei n)
{
    GLuint from = 1;
    OUT_OF_PRIM(0);
    if (n < 0) {
        error(GL_INVALID_VALUE);
        return 0;
    }
    if (!n)
        return 0;
    for (int i = 0; i < 256; i++)       /* behind all there are */
        for (const LIST *l = gc->lists->list[i]; l; l = l->link)
            if (l->name >= from && l->name < 0x7FFFFFFF)
                from = l->name + 1;
    for (int i = 0; i < n; i++) {
        LIST *l = get(sizeof *l);
        if (!l) {
            error(GL_OUT_OF_MEMORY);
            return 0;
        }
        l->name = from + (GLuint)i;
        insert(l);
    }
    return from;
}
