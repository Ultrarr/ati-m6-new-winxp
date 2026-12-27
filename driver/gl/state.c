/* ATIM6GL.DLL: states, matrices, queries.
 * SPDX-License-Identifier: MIT */
#include <stddef.h>
#include "gl.h"

/* ------------------------------------------------------------- numbers */

float fpow(float a, float b)
{
    __asm__("fyl2x; fld %%st; frndint; fsubr %%st, %%st(1); fxch; f2xm1; fld1; faddp; fscale; fstp %%st(1)"
            : "=t"(a) : "0"(a), "u"(b) : "st(1)", "st(7)", "st(6)");
    return a;
}
float fexp_minus(float x) { return x > 60 ? 0 : fpow(2.718281828f, -x); }
void fsincos(double a, double *s, double *c)
{
    __asm__("fsincos" : "=t"(*c), "=u"(*s) : "0"(a));
}

/* ------------------------------------------------------------ enables */

enum {                                  /* bits of glPushAttrib */
    B_CUR = GL_CURRENT_BIT, B_COL = GL_COLOR_BUFFER_BIT, B_EN = GL_ENABLE_BIT, B_LI = GL_LIGHTING_BIT, B_PO = GL_POLYGON_BIT,
    B_LN = GL_LINE_BIT, B_TR = GL_TRANSFORM_BIT, B_TX = GL_TEXTURE_BIT, B_EV = GL_EVAL_BIT
};
static const struct { WORD name; DWORD group; } enables[E_LIGHT0] = {
    { GL_ALPHA_TEST, B_COL }, { GL_AUTO_NORMAL, B_EV }, { GL_BLEND, B_COL }, { GL_COLOR_MATERIAL, B_LI }, { GL_CULL_FACE, B_PO },
    { GL_DEPTH_TEST, GL_DEPTH_BUFFER_BIT }, { GL_DITHER, B_COL }, { GL_FOG, GL_FOG_BIT }, { GL_LIGHTING, B_LI },
    { GL_LINE_SMOOTH, B_LN }, { GL_LINE_STIPPLE, B_LN }, { GL_INDEX_LOGIC_OP, B_COL }, { GL_COLOR_LOGIC_OP, B_COL },
    { GL_NORMALIZE, B_TR }, { GL_RESCALE_NORMAL, B_TR }, { GL_POINT_SMOOTH, GL_POINT_BIT }, { GL_POLYGON_OFFSET_FILL, B_PO },
    { GL_POLYGON_OFFSET_LINE, B_PO }, { GL_POLYGON_OFFSET_POINT, B_PO }, { GL_POLYGON_SMOOTH, B_PO }, { GL_POLYGON_STIPPLE, B_PO },
    { GL_SCISSOR_TEST, GL_SCISSOR_BIT }, { GL_STENCIL_TEST, GL_STENCIL_BUFFER_BIT }, { GL_SHARED_TEXTURE_PALETTE_EXT, B_TX },
};

static int enable_number(GLenum cap)
{
    int unit = E_TEXTURE_1D + gc->s.tex.active * E_UNIT;
    switch (cap) {
    case GL_TEXTURE_1D: return unit;
    case GL_TEXTURE_2D: return unit + 1;
    case GL_TEXTURE_CUBE_MAP_ARB: return chip.can & CAN_CUBE ? unit + 2 : -1;
    case GL_TEXTURE_GEN_S: case GL_TEXTURE_GEN_T: case GL_TEXTURE_GEN_R: case GL_TEXTURE_GEN_Q:
        return unit + E_GEN_S - E_TEXTURE_1D + (int)(cap - GL_TEXTURE_GEN_S);
    }
    if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + LIGHTS)
        return E_LIGHT0 + (int)(cap - GL_LIGHT0);
    if (cap >= GL_CLIP_PLANE0 && cap < GL_CLIP_PLANE0 + CLIPS)
        return E_CLIP0 + (int)(cap - GL_CLIP_PLANE0);
    if (cap >= GL_MAP1_COLOR_4 && cap <= GL_MAP1_VERTEX_4)
        return E_MAP1 + (int)(cap - GL_MAP1_COLOR_4);
    if (cap >= GL_MAP2_COLOR_4 && cap <= GL_MAP2_VERTEX_4)
        return E_MAP2 + (int)(cap - GL_MAP2_COLOR_4);
    for (int i = 0; i < E_LIGHT0; i++)
        if (enables[i].name == cap)
            return i;
    return -1;
}

static DWORD enable_group(int e)
{
    return e < E_LIGHT0 ? enables[e].group : e < E_CLIP0 ? B_LI : e < E_MAP1 ? B_TR : e < E_TEXTURE_1D ? B_EV : B_TX;
}

static void turn(GLenum cap, BYTE on)
{
    int e;
    OUT_OF_PRIM();
    e = enable_number(cap);
    if (e < 0)
        FAIL(GL_INVALID_ENUM);
    if (gc->s.on[e] == on)
        return;
    gc->s.on[e] = on;
    gc->dirty |= D_STATE | D_PIPE | (e == E_SCISSOR_TEST ? D_VIEW : 0) | (enable_group(e) == B_LI ? D_LIGHT : 0) |
                 (e >= E_CLIP0 && e < E_MAP1 ? D_MATRIX : 0);
    if ((e == E_COLOR_MATERIAL && on) || e == E_NORMALIZE || e == E_RESCALE_NORMAL)
        gc->dirty |= D_LIGHT;
}
API(void, Enable)(GLenum cap) { turn(cap, 1); }
API(void, Disable)(GLenum cap) { turn(cap, 0); }
API(GLboolean, IsEnabled)(GLenum cap)
{
    int e;
    ARRAY *a;
    OUT_OF_PRIM(0);
    switch (cap) {
    case GL_VERTEX_ARRAY: a = &gc->vertex; break;
    case GL_NORMAL_ARRAY: a = &gc->normals; break;
    case GL_COLOR_ARRAY: a = &gc->colors; break;
    case GL_INDEX_ARRAY: a = &gc->indices; break;
    case GL_TEXTURE_COORD_ARRAY: a = &gc->coords[gc->client]; break;
    case GL_EDGE_FLAG_ARRAY: a = &gc->edges; break;
    default:
        e = enable_number(cap);
        if (e < 0)
            error(GL_INVALID_ENUM);
        return e >= 0 && gc->s.on[e];
    }
    return (GLboolean)a->on;
}

/* ------------------------------------------------------ simple states */

static BOOL is_compare(GLenum f) { return f >= GL_NEVER && f <= GL_ALWAYS; }
static float clamp1(float f) { return f < 0 ? 0 : f > 1 ? 1 : f; }
#define CHANGED(d) gc->dirty |= (d)

API(void, AlphaFunc)(GLenum f, GLclampf ref)
{
    OUT_OF_PRIM();
    if (!is_compare(f))
        FAIL(GL_INVALID_ENUM);
    gc->s.buf.alpha_func = f;
    gc->s.buf.alpha_ref = clamp1(ref);
    CHANGED(D_STATE);
}

/* NV_blend_square: both take all colours */
static BOOL is_factor(GLenum f, BOOL source)
{
    return f == GL_ZERO || f == GL_ONE || (f >= GL_SRC_COLOR && f <= GL_ONE_MINUS_DST_COLOR) || (f == GL_SRC_ALPHA_SATURATE && source);
}
API(void, BlendFunc)(GLenum s, GLenum d)
{
    OUT_OF_PRIM();
    if (!is_factor(s, TRUE) || !is_factor(d, FALSE))
        FAIL(GL_INVALID_ENUM);
    if (gc->s.buf.src == s && gc->s.buf.dst == d)
        return;
    gc->s.buf.src = s;
    gc->s.buf.dst = d;
    CHANGED(D_STATE);
}
API(void, LogicOp)(GLenum op)
{
    OUT_OF_PRIM();
    if (op < GL_CLEAR || op > GL_SET)
        FAIL(GL_INVALID_ENUM);
    gc->s.buf.logic = op;
    CHANGED(D_STATE);
}
API(void, ColorMask)(GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    BYTE *m;
    OUT_OF_PRIM();
    m = gc->s.buf.mask;
    m[0] = r != 0; m[1] = g != 0; m[2] = b != 0; m[3] = a != 0;
    CHANGED(D_STATE);
}
API(void, IndexMask)(GLuint m) { OUT_OF_PRIM(); gc->s.buf.index_mask = m; }
API(void, ClearIndex)(GLfloat c) { OUT_OF_PRIM(); gc->s.buf.clear_index = c; }
API(void, ClearColor)(GLclampf r, GLclampf g, GLclampf b, GLclampf a)
{
    float *c;
    OUT_OF_PRIM();
    c = gc->s.buf.clear;
    c[0] = clamp1(r); c[1] = clamp1(g); c[2] = clamp1(b); c[3] = clamp1(a);
}
API(void, ClearDepth)(GLclampd d) { OUT_OF_PRIM(); gc->s.depth.clear = clamp1((float)d); }
API(void, ClearAccum)(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    float *c;
    OUT_OF_PRIM();
    c = gc->s.accum.clear;
    c[0] = r; c[1] = g; c[2] = b; c[3] = a;
}
API(void, ClearStencil)(GLint s) { OUT_OF_PRIM(); gc->s.stencil.clear = s; }
API(void, Accum)(GLenum op, GLfloat v) { OUT_OF_PRIM(); error(GL_INVALID_OPERATION); }  /* no format has one */
API(void, Clear)(GLbitfield mask)
{
    OUT_OF_PRIM();
    if (mask & ~(DWORD)(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_ACCUM_BUFFER_BIT | GL_STENCIL_BUFFER_BIT))
        FAIL(GL_INVALID_VALUE);
    if (gc->render == GL_RENDER)
        chip_clear(mask);
}
API(void, DepthFunc)(GLenum f)
{
    OUT_OF_PRIM();
    if (!is_compare(f))
        FAIL(GL_INVALID_ENUM);
    if (gc->s.depth.func == f)
        return;
    gc->s.depth.func = f;
    CHANGED(D_STATE);
}
API(void, DepthMask)(GLboolean on)
{
    OUT_OF_PRIM();
    if (gc->s.depth.mask == (on != 0))
        return;
    gc->s.depth.mask = on != 0;
    CHANGED(D_STATE);
}
API(void, StencilFunc)(GLenum f, GLint ref, GLuint mask)
{
    OUT_OF_PRIM();
    if (!is_compare(f))
        FAIL(GL_INVALID_ENUM);
    gc->s.stencil.func = f; gc->s.stencil.ref = ref; gc->s.stencil.vmask = mask;
    CHANGED(D_STATE);
}
API(void, StencilMask)(GLuint m) { OUT_OF_PRIM(); gc->s.stencil.wmask = m; CHANGED(D_STATE); }
static BOOL is_stencil_op(GLenum o)
{
    return o == GL_ZERO || o == GL_KEEP || o == GL_REPLACE || o == GL_INCR || o == GL_DECR || o == GL_INVERT || o == GL_INCR_WRAP || o == GL_DECR_WRAP;
}
API(void, StencilOp)(GLenum f, GLenum zf, GLenum zp)
{
    OUT_OF_PRIM();
    if (!is_stencil_op(f) || !is_stencil_op(zf) || !is_stencil_op(zp))
        FAIL(GL_INVALID_ENUM);
    gc->s.stencil.fail = f; gc->s.stencil.zfail = zf; gc->s.stencil.zpass = zp;
    CHANGED(D_STATE);
}
API(void, CullFace)(GLenum f)
{
    OUT_OF_PRIM();
    if (f != GL_FRONT && f != GL_BACK && f != GL_FRONT_AND_BACK)
        FAIL(GL_INVALID_ENUM);
    if (gc->s.polygon.cull == f)
        return;
    gc->s.polygon.cull = f;
    CHANGED(D_STATE | D_PIPE);
}
API(void, FrontFace)(GLenum f)
{
    OUT_OF_PRIM();
    if (f != GL_CW && f != GL_CCW)
        FAIL(GL_INVALID_ENUM);
    gc->s.polygon.face = f;
    CHANGED(D_STATE);
}
API(void, PolygonMode)(GLenum face, GLenum mode)
{
    OUT_OF_PRIM();
    if ((face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) || mode < GL_POINT || mode > GL_FILL)
        FAIL(GL_INVALID_ENUM);
    if (face != GL_BACK)
        gc->s.polygon.front = mode;
    if (face != GL_FRONT)
        gc->s.polygon.back = mode;
    CHANGED(D_PIPE);
}
API(void, PolygonOffset)(GLfloat f, GLfloat u)
{
    OUT_OF_PRIM();
    gc->s.polygon.factor = f;
    gc->s.polygon.units = u;
    CHANGED(D_PIPE);
}
API(void, PolygonStipple)(const GLubyte *m) { OUT_OF_PRIM(); CopyMemory(gc->s.stipple.bits, m, 128); }
API(void, GetPolygonStipple)(GLubyte *m) { OUT_OF_PRIM(); CopyMemory(m, gc->s.stipple.bits, 128); }
API(void, LineStipple)(GLint f, GLushort p)
{
    OUT_OF_PRIM();
    gc->s.line.factor = f < 1 ? 1 : f > 256 ? 256 : f;
    gc->s.line.pattern = p;
}
API(void, LineWidth)(GLfloat w)
{
    OUT_OF_PRIM();
    if (w <= 0)
        FAIL(GL_INVALID_VALUE);
    gc->s.line.width = w;
}
API(void, PointSize)(GLfloat s)
{
    OUT_OF_PRIM();
    if (s <= 0)
        FAIL(GL_INVALID_VALUE);
    gc->s.point.size = s;
}
API(void, PointParameterfvEXT)(GLenum name, const GLfloat *v)
{
    OUT_OF_PRIM();
    switch (name) {
    case GL_POINT_SIZE_MIN_EXT: gc->s.point.min = v[0]; break;
    case GL_POINT_SIZE_MAX_EXT: gc->s.point.max = v[0]; break;
    case GL_POINT_FADE_THRESHOLD_SIZE_EXT: gc->s.point.fade = v[0]; break;
    case GL_DISTANCE_ATTENUATION_EXT: CopyMemory(gc->s.point.att, v, 12); break;
    default: FAIL(GL_INVALID_ENUM);
    }
    CHANGED(D_PIPE);
}
API(void, PointParameterfEXT)(GLenum name, GLfloat v)
{
    if (name == GL_DISTANCE_ATTENUATION_EXT)
        FAIL(GL_INVALID_ENUM);
    gl_PointParameterfvEXT(name, &v);
}
API(void, ShadeModel)(GLenum m)
{
    OUT_OF_PRIM();
    if (m != GL_FLAT && m != GL_SMOOTH)
        FAIL(GL_INVALID_ENUM);
    gc->s.light.shade = m;
}
API(void, Hint)(GLenum target, GLenum mode)
{
    OUT_OF_PRIM();
    if (mode < GL_DONT_CARE || mode > GL_NICEST)
        FAIL(GL_INVALID_ENUM);
    switch (target) {
    case GL_PERSPECTIVE_CORRECTION_HINT: gc->s.hint.perspective = mode; break;
    case GL_POINT_SMOOTH_HINT: gc->s.hint.point = mode; break;
    case GL_LINE_SMOOTH_HINT: gc->s.hint.line = mode; break;
    case GL_POLYGON_SMOOTH_HINT: gc->s.hint.polygon = mode; break;
    case GL_FOG_HINT: gc->s.hint.fog = mode; break;
    case GL_CLIP_VOLUME_CLIPPING_HINT_EXT: break;
    default: error(GL_INVALID_ENUM);
    }
}
static BOOL is_buffer(GLenum b)
{
    return (b >= GL_FRONT_LEFT && b <= GL_FRONT_AND_BACK);
}
API(void, DrawBuffer)(GLenum b)
{
    OUT_OF_PRIM();
    if (b != GL_NONE && !is_buffer(b))
        FAIL(GL_INVALID_ENUM);
    gc->s.buf.draw = b;                 /* the front one is shown by glFlush */
}
API(void, ReadBuffer)(GLenum b)
{
    OUT_OF_PRIM();
    if (!is_buffer(b))
        FAIL(GL_INVALID_ENUM);
    gc->s.pixel.read = b;
}

API(void, Fogfv)(GLenum name, const GLfloat *v)
{
    OUT_OF_PRIM();
    switch (name) {
    case GL_FOG_MODE:
        if ((GLenum)v[0] != GL_LINEAR && (GLenum)v[0] != GL_EXP && (GLenum)v[0] != GL_EXP2)
            FAIL(GL_INVALID_ENUM);
        gc->s.fog.mode = (GLenum)v[0];
        break;
    case GL_FOG_DENSITY:
        if (v[0] < 0)
            FAIL(GL_INVALID_VALUE);
        gc->s.fog.density = v[0];
        break;
    case GL_FOG_START: gc->s.fog.start = v[0]; break;
    case GL_FOG_END: gc->s.fog.end = v[0]; break;
    case GL_FOG_INDEX: gc->s.fog.index = v[0]; break;
    case GL_FOG_COLOR:
        for (int i = 0; i < 4; i++)
            gc->s.fog.color[i] = clamp1(v[i]);
        break;
    default:
        FAIL(GL_INVALID_ENUM);
    }
    CHANGED(D_STATE | D_PIPE);
}
API(void, Fogf)(GLenum name, GLfloat v)
{
    float f[4] = { v, 0, 0, 0 };
    if (name == GL_FOG_COLOR)
        FAIL(GL_INVALID_ENUM);
    gl_Fogfv(name, f);
}
API(void, Fogi)(GLenum name, GLint v) { gl_Fogf(name, (float)v); }
static float int_unit(GLint i) { return (float)((2.0 * i + 1.0) * (1.0 / 4294967295.0)); }
static void int_params(float *f, const GLint *v, BOOL color, int n)
{
    for (int i = 0; i < 4; i++)
        f[i] = i >= n ? 0 : color ? int_unit(v[i]) : (float)v[i];
}
API(void, Fogiv)(GLenum name, const GLint *v)
{
    float f[4];
    int_params(f, v, name == GL_FOG_COLOR, name == GL_FOG_COLOR ? 4 : 1);
    gl_Fogfv(name, f);
}

/* ------------------------------------------------------------- lights */

static void to_eye(float *o, const float *v, const float *m)
{
    for (int i = 0; i < 4; i++)
        o[i] = m[i] * v[0] + m[i + 4] * v[1] + m[i + 8] * v[2] + m[i + 12] * v[3];
}

API(void, Lightfv)(GLenum light, GLenum name, const GLfloat *v)
{
    LIGHT *l;
    const float *m;
    OUT_OF_PRIM();
    if (light < GL_LIGHT0 || light >= GL_LIGHT0 + LIGHTS)
        FAIL(GL_INVALID_ENUM);
    l = &gc->s.light.light[light - GL_LIGHT0];
    m = gc->mv[gc->nmv].m;
    switch (name) {
    case GL_AMBIENT: CopyMemory(l->ambient, v, 16); break;
    case GL_DIFFUSE: CopyMemory(l->diffuse, v, 16); break;
    case GL_SPECULAR: CopyMemory(l->specular, v, 16); break;
    case GL_POSITION: to_eye(l->position, v, m); break;
    case GL_SPOT_DIRECTION:
        for (int i = 0; i < 3; i++)
            l->direction[i] = m[i] * v[0] + m[i + 4] * v[1] + m[i + 8] * v[2];
        break;
    case GL_SPOT_EXPONENT:
        if (v[0] < 0 || v[0] > 128) FAIL(GL_INVALID_VALUE);
        l->exponent = v[0];
        break;
    case GL_SPOT_CUTOFF:
        if (v[0] != 180 && (v[0] < 0 || v[0] > 90)) FAIL(GL_INVALID_VALUE);
        l->cutoff = v[0];
        break;
    case GL_CONSTANT_ATTENUATION: case GL_LINEAR_ATTENUATION: case GL_QUADRATIC_ATTENUATION:
        if (v[0] < 0) FAIL(GL_INVALID_VALUE);
        (&l->constant)[name - GL_CONSTANT_ATTENUATION] = v[0];
        break;
    default: FAIL(GL_INVALID_ENUM);
    }
    CHANGED(D_LIGHT | D_PIPE);
}
API(void, Lightf)(GLenum light, GLenum name, GLfloat v)
{
    if (name < GL_SPOT_EXPONENT)
        FAIL(GL_INVALID_ENUM);
    gl_Lightfv(light, name, &v);
}
API(void, Lighti)(GLenum light, GLenum name, GLint v) { gl_Lightf(light, name, (float)v); }
API(void, Lightiv)(GLenum light, GLenum name, const GLint *v)
{
    float f[4];
    int_params(f, v, name <= GL_SPECULAR, name <= GL_POSITION ? 4 : name == GL_SPOT_DIRECTION ? 3 : 1);
    gl_Lightfv(light, name, f);
}
API(void, LightModelfv)(GLenum name, const GLfloat *v)
{
    OUT_OF_PRIM();
    switch (name) {
    case GL_LIGHT_MODEL_AMBIENT: CopyMemory(gc->s.light.ambient, v, 16); break;
    case GL_LIGHT_MODEL_LOCAL_VIEWER: gc->s.light.local = v[0] != 0; break;
    case GL_LIGHT_MODEL_TWO_SIDE: gc->s.light.two = v[0] != 0; break;
    case GL_LIGHT_MODEL_COLOR_CONTROL: gc->s.light.control = (GLenum)v[0]; break;
    default: FAIL(GL_INVALID_ENUM);
    }
    CHANGED(D_LIGHT | D_PIPE | D_STATE);
}
API(void, LightModelf)(GLenum name, GLfloat v)
{
    if (name == GL_LIGHT_MODEL_AMBIENT)
        FAIL(GL_INVALID_ENUM);
    gl_LightModelfv(name, &v);
}
API(void, LightModeli)(GLenum name, GLint v) { gl_LightModelf(name, (float)v); }
API(void, LightModeliv)(GLenum name, const GLint *v)
{
    float f[4];
    int_params(f, v, name == GL_LIGHT_MODEL_AMBIENT, name == GL_LIGHT_MODEL_AMBIENT ? 4 : 1);
    gl_LightModelfv(name, f);
}
API(void, Materialfv)(GLenum face, GLenum name, const GLfloat *v)
{
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK)
        FAIL(GL_INVALID_ENUM);
    if (gc->prim != OUTSIDE)            /* allowed there: what came before keeps the old one */
        lacks("glMaterial between glBegin and glEnd");
    for (int i = 0; i < 2; i++) {
        MATERIAL *m = &gc->s.light.mat[i];
        if (face == (i ? GL_FRONT : GL_BACK))
            continue;
        switch (name) {
        case GL_AMBIENT: CopyMemory(m->ambient, v, 16); break;
        case GL_DIFFUSE: CopyMemory(m->diffuse, v, 16); break;
        case GL_AMBIENT_AND_DIFFUSE: CopyMemory(m->ambient, v, 16); CopyMemory(m->diffuse, v, 16); break;
        case GL_SPECULAR: CopyMemory(m->specular, v, 16); break;
        case GL_EMISSION: CopyMemory(m->emission, v, 16); break;
        case GL_SHININESS:
            if (v[0] < 0 || v[0] > 128) FAIL(GL_INVALID_VALUE);
            m->shininess = v[0];
            break;
        case GL_COLOR_INDEXES: break;
        default: FAIL(GL_INVALID_ENUM);
        }
    }
    CHANGED(D_LIGHT);
}
API(void, Materialf)(GLenum face, GLenum name, GLfloat v)
{
    if (name != GL_SHININESS)
        FAIL(GL_INVALID_ENUM);
    gl_Materialfv(face, name, &v);
}
API(void, Materiali)(GLenum face, GLenum name, GLint v) { gl_Materialf(face, name, (float)v); }
API(void, Materialiv)(GLenum face, GLenum name, const GLint *v)
{
    float f[4];
    int_params(f, v, name != GL_SHININESS && name != GL_COLOR_INDEXES, name == GL_SHININESS ? 1 : name == GL_COLOR_INDEXES ? 3 : 4);
    gl_Materialfv(face, name, f);
}
API(void, ColorMaterial)(GLenum face, GLenum mode)
{
    OUT_OF_PRIM();
    if ((face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) ||
        (mode != GL_AMBIENT && mode != GL_DIFFUSE && mode != GL_SPECULAR && mode != GL_EMISSION && mode != GL_AMBIENT_AND_DIFFUSE))
        FAIL(GL_INVALID_ENUM);
    gc->s.light.cm_face = face;
    gc->s.light.cm_mode = mode;
    CHANGED(D_LIGHT | D_PIPE);
}

/* ----------------------------------------------------------- matrices */

static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

static MATRIX *top(void)
{
    switch (gc->s.xform.matrix) {
    case GL_MODELVIEW: return &gc->mv[gc->nmv];
    case GL_PROJECTION: return &gc->p[gc->np];
    }
    return &gc->t[gc->s.tex.active][gc->nt[gc->s.tex.active]];
}

void matrices_changed(void)
{
    if (gc->s.xform.matrix == GL_TEXTURE) {
        int u = gc->s.tex.active;
        BYTE used = 0;
        const float *m = gc->t[u][gc->nt[u]].m;
        for (int i = 0; i < 16; i++)
            used |= (BYTE)(m[i] != identity[i]);
        if (m[3] != 0 || m[7] != 0 || m[11] != 0 || m[15] != 1)
            used |= 2;
        gc->t_used[u] = used;
        gc->dirty |= D_PIPE;
    } else
        gc->dirty |= D_MATRIX;
}

static void multiply(float *o, const float *a, const float *b)      /* o = a * b, o may be a */
{
    for (int i = 0; i < 4; i++) {
        float a0 = a[i], a1 = a[i + 4], a2 = a[i + 8], a3 = a[i + 12];
        o[i] = a0 * b[0] + a1 * b[1] + a2 * b[2] + a3 * b[3];
        o[i + 4] = a0 * b[4] + a1 * b[5] + a2 * b[6] + a3 * b[7];
        o[i + 8] = a0 * b[8] + a1 * b[9] + a2 * b[10] + a3 * b[11];
        o[i + 12] = a0 * b[12] + a1 * b[13] + a2 * b[14] + a3 * b[15];
    }
}

BOOL invert(float *to, const float *m)
{
    float a[4][8];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            a[r][c] = m[c * 4 + r];
            a[r][c + 4] = r == c;
        }
    for (int c = 0; c < 4; c++) {
        int best = c;
        float inv;
        for (int r = c + 1; r < 4; r++)
            if (fabs1(a[r][c]) > fabs1(a[best][c]))
                best = r;
        if (a[best][c] == 0)
            return FALSE;
        for (int k = 0; best != c && k < 8; k++) {
            float t = a[c][k];
            a[c][k] = a[best][k];
            a[best][k] = t;
        }
        inv = 1.0f / a[c][c];
        for (int k = 0; k < 8; k++)
            a[c][k] *= inv;
        for (int r = 0; r < 4; r++)
            if (r != c && a[r][c] != 0) {
                float f = a[r][c];
                for (int k = 0; k < 8; k++)
                    a[r][k] -= f * a[c][k];
            }
    }
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            to[c * 4 + r] = a[r][c + 4];
    return TRUE;
}

void update_matrices(void)
{
    const STATE *s = &gc->s;
    if (gc->dirty & D_VIEW) {
        float h = gc->win ? (float)gc->win->h : 0;
        gc->sx = (float)s->view.w * 0.5f;
        gc->ox = (float)s->view.x + gc->sx;
        gc->sy = (float)s->view.h * -0.5f;
        gc->oy = h - (float)s->view.y + gc->sy;
        gc->sz = (s->view.f - s->view.n) * 0.5f;
        gc->oz = (s->view.f + s->view.n) * 0.5f;
        /* The chip clips triangles to the scissor itself up to 2048 pixels
         * outside: how far from the middle that is for the vertices. */
        gc->gx = gc->sx > 0 ? (2000.0f - fabs1(gc->ox)) / gc->sx : 1;
        gc->gy = gc->sy < 0 ? (2000.0f - fabs1(gc->oy)) / -gc->sy : 1;
        if (gc->gx < 1)
            gc->gx = 1;
        if (gc->gy < 1)
            gc->gy = 1;
    }
    if (gc->dirty & D_MATRIX) {
        const float *mv = gc->mv[gc->nmv].m, *p = gc->p[gc->np].m;
        BOOL planes = FALSE;
        multiply(gc->mvp.m, p, mv);
        for (int i = 0; i < CLIPS; i++)
            planes |= s->on[E_CLIP0 + i];
        if (planes) {
            float q[16];
            if (!invert(q, p))
                CopyMemory(q, identity, 64);
            for (int i = 0; i < CLIPS; i++)
                for (int k = 0; k < 4; k++) {
                    const float *e = s->xform.plane[i];
                    gc->plane[i][k] = e[0] * q[k * 4] + e[1] * q[k * 4 + 1] + e[2] * q[k * 4 + 2] + e[3] * q[k * 4 + 3];
                }
        }
        gc->dirty |= D_LIGHT | D_PIPE;
    }
    gc->dirty &= ~(DWORD)(D_VIEW | D_MATRIX);
}

API(void, MatrixMode)(GLenum m)
{
    OUT_OF_PRIM();
    if (m != GL_MODELVIEW && m != GL_PROJECTION && m != GL_TEXTURE)
        FAIL(GL_INVALID_ENUM);
    gc->s.xform.matrix = m;
}
API(void, LoadMatrixf)(const GLfloat *m) { OUT_OF_PRIM(); CopyMemory(top(), m, 64); matrices_changed(); }
API(void, LoadIdentity)(void) { gl_LoadMatrixf(identity); }
API(void, LoadMatrixd)(const GLdouble *m)
{
    float f[16];
    for (int i = 0; i < 16; i++)
        f[i] = (float)m[i];
    gl_LoadMatrixf(f);
}
API(void, MultMatrixf)(const GLfloat *m)
{
    float *t;
    OUT_OF_PRIM();
    t = top()->m;
    multiply(t, t, m);
    matrices_changed();
}
API(void, MultMatrixd)(const GLdouble *m)
{
    float f[16];
    for (int i = 0; i < 16; i++)
        f[i] = (float)m[i];
    gl_MultMatrixf(f);
}
API(void, PushMatrix)(void)
{
    int *n, depth, u;
    MATRIX *m;
    OUT_OF_PRIM();
    m = top();
    u = gc->s.tex.active;
    n = gc->s.xform.matrix == GL_MODELVIEW ? &gc->nmv : gc->s.xform.matrix == GL_PROJECTION ? &gc->np : &gc->nt[u];
    depth = gc->s.xform.matrix == GL_MODELVIEW ? MV_DEPTH : gc->s.xform.matrix == GL_PROJECTION ? P_DEPTH : T_DEPTH;
    if (*n + 1 >= depth)
        FAIL(GL_STACK_OVERFLOW);
    m[1] = m[0];
    ++*n;
}
API(void, PopMatrix)(void)
{
    int *n;
    OUT_OF_PRIM();
    n = gc->s.xform.matrix == GL_MODELVIEW ? &gc->nmv : gc->s.xform.matrix == GL_PROJECTION ? &gc->np : &gc->nt[gc->s.tex.active];
    if (!*n)
        FAIL(GL_STACK_UNDERFLOW);
    --*n;
    matrices_changed();
}
API(void, Translatef)(GLfloat x, GLfloat y, GLfloat z)
{
    float *m;
    OUT_OF_PRIM();
    m = top()->m;
    for (int i = 0; i < 4; i++)
        m[i + 12] += m[i] * x + m[i + 4] * y + m[i + 8] * z;
    matrices_changed();
}
API(void, Translated)(GLdouble x, GLdouble y, GLdouble z) { gl_Translatef((float)x, (float)y, (float)z); }
API(void, Scalef)(GLfloat x, GLfloat y, GLfloat z)
{
    float *m;
    OUT_OF_PRIM();
    m = top()->m;
    for (int i = 0; i < 4; i++) {
        m[i] *= x;
        m[i + 4] *= y;
        m[i + 8] *= z;
    }
    matrices_changed();
}
API(void, Scaled)(GLdouble x, GLdouble y, GLdouble z) { gl_Scalef((float)x, (float)y, (float)z); }
API(void, Rotatef)(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
    float r[16] = { 0 }, l = x * x + y * y + z * z, s, c, d;
    double ds, dc;
    OUT_OF_PRIM();
    if (l == 0)
        return;
    if (l != 1) {
        l = 1 / fsqrt(l);
        x *= l; y *= l; z *= l;
    }
    fsincos(angle * (3.14159265358979 / 180), &ds, &dc);
    if (angle == 90 || angle == -270) ds = 1, dc = 0;
    else if (angle == -90 || angle == 270) ds = -1, dc = 0;
    else if (angle == 180 || angle == -180) ds = 0, dc = -1;
    s = (float)ds; c = (float)dc; d = 1 - c;
    r[0] = x * x * d + c;     r[4] = x * y * d - z * s; r[8] = x * z * d + y * s;
    r[1] = y * x * d + z * s; r[5] = y * y * d + c;     r[9] = y * z * d - x * s;
    r[2] = x * z * d - y * s; r[6] = y * z * d + x * s; r[10] = z * z * d + c;
    r[15] = 1;
    gl_MultMatrixf(r);
}
API(void, Rotated)(GLdouble a, GLdouble x, GLdouble y, GLdouble z) { gl_Rotatef((float)a, (float)x, (float)y, (float)z); }
API(void, Frustum)(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    float m[16] = { 0 };
    OUT_OF_PRIM();
    if (n <= 0 || f <= 0 || l == r || b == t || n == f)
        FAIL(GL_INVALID_VALUE);
    m[0] = (float)(2 * n / (r - l));
    m[5] = (float)(2 * n / (t - b));
    m[8] = (float)((r + l) / (r - l));
    m[9] = (float)((t + b) / (t - b));
    m[10] = (float)(-(f + n) / (f - n));
    m[11] = -1;
    m[14] = (float)(-2 * f * n / (f - n));
    gl_MultMatrixf(m);
}
API(void, Ortho)(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    float m[16] = { 0 };
    OUT_OF_PRIM();
    if (l == r || b == t || n == f)
        FAIL(GL_INVALID_VALUE);
    m[0] = (float)(2 / (r - l));
    m[5] = (float)(2 / (t - b));
    m[10] = (float)(-2 / (f - n));
    m[12] = (float)(-(r + l) / (r - l));
    m[13] = (float)(-(t + b) / (t - b));
    m[14] = (float)(-(f + n) / (f - n));
    m[15] = 1;
    gl_MultMatrixf(m);
}
API(void, Viewport)(GLint x, GLint y, GLsizei w, GLsizei h)
{
    OUT_OF_PRIM();
    if (w < 0 || h < 0)
        FAIL(GL_INVALID_VALUE);
    if (gc->win) {                      /* programs call this when the window has another size */
        gc->win = chip_window(gc->win->wnd);
        CHANGED(D_STATE);
    }
    gc->s.view.x = x;
    gc->s.view.y = y;
    gc->s.view.w = w > 2048 ? 2048 : w;
    gc->s.view.h = h > 2048 ? 2048 : h;
    CHANGED(D_VIEW);
}
API(void, DepthRange)(GLclampd n, GLclampd f)
{
    OUT_OF_PRIM();
    gc->s.view.n = clamp1((float)n);
    gc->s.view.f = clamp1((float)f);
    CHANGED(D_VIEW);
}
API(void, Scissor)(GLint x, GLint y, GLsizei w, GLsizei h)
{
    OUT_OF_PRIM();
    if (w < 0 || h < 0)
        FAIL(GL_INVALID_VALUE);
    gc->s.scissor.x = x; gc->s.scissor.y = y; gc->s.scissor.w = w; gc->s.scissor.h = h;
    CHANGED(D_STATE);
}
API(void, ClipPlane)(GLenum p, const GLdouble *e)
{
    float q[16];
    OUT_OF_PRIM();
    if (p < GL_CLIP_PLANE0 || p >= GL_CLIP_PLANE0 + CLIPS)
        FAIL(GL_INVALID_ENUM);
    if (!invert(q, gc->mv[gc->nmv].m))
        CopyMemory(q, identity, 64);
    for (int k = 0; k < 4; k++)
        gc->s.xform.plane[p - GL_CLIP_PLANE0][k] =
            (float)(e[0] * q[k * 4] + e[1] * q[k * 4 + 1] + e[2] * q[k * 4 + 2] + e[3] * q[k * 4 + 3]);
    CHANGED(D_MATRIX);
}
API(void, GetClipPlane)(GLenum p, GLdouble *e)
{
    OUT_OF_PRIM();
    if (p < GL_CLIP_PLANE0 || p >= GL_CLIP_PLANE0 + CLIPS)
        FAIL(GL_INVALID_ENUM);
    for (int k = 0; k < 4; k++)
        e[k] = gc->s.xform.plane[p - GL_CLIP_PLANE0][k];
}

/* ------------------------------------------------------ glPushAttrib */

#define G(member) offsetof(STATE, member), sizeof ((STATE *)0)->member
static const struct { DWORD bit, at, size; } groups[] = {
    { GL_CURRENT_BIT, G(cur) }, { GL_COLOR_BUFFER_BIT, G(buf) }, { GL_DEPTH_BUFFER_BIT, G(depth) }, { GL_FOG_BIT, G(fog) },
    { GL_HINT_BIT, G(hint) }, { GL_LIGHTING_BIT, G(light) }, { GL_LINE_BIT, G(line) }, { GL_LIST_BIT, G(list) },
    { GL_PIXEL_MODE_BIT, G(pixel) }, { GL_POINT_BIT, G(point) }, { GL_POLYGON_BIT, G(polygon) },
    { GL_POLYGON_STIPPLE_BIT, G(stipple) }, { GL_SCISSOR_BIT, G(scissor) }, { GL_STENCIL_BUFFER_BIT, G(stencil) },
    { GL_TEXTURE_BIT, G(tex) }, { GL_TRANSFORM_BIT, G(xform) }, { GL_VIEWPORT_BIT, G(view) }, { GL_ACCUM_BUFFER_BIT, G(accum) },
    { GL_EVAL_BIT, G(eval) },
};

void current_out(void)
{
    if (!gc->color_exact) {
        for (int i = 0; i < 3; i++)
            gc->color[i] = to_unit((BYTE)(gc->argb >> (16 - 8 * i)));
        gc->color[3] = to_unit((BYTE)(gc->argb >> 24));
        gc->color_exact = 1;
    }
    CopyMemory(gc->s.cur.color, gc->color, 16);
    CopyMemory(gc->s.cur.normal, gc->normal, 12);
    CopyMemory(gc->s.cur.st, gc->st, sizeof gc->st);
    gc->s.cur.edge = (BYTE)gc->edge;
}
void current_in(void)
{
    const float *c = gc->s.cur.color;
    CopyMemory(gc->color, c, 16);
    gc->color_exact = 1;
    gc->argb = pack_argb(c[0], c[1], c[2], c[3]);
    CopyMemory(gc->normal, gc->s.cur.normal, 12);
    CopyMemory(gc->st, gc->s.cur.st, sizeof gc->st);
    gc->edge = gc->s.cur.edge;
}

void copy_groups(STATE *to, const STATE *from, DWORD mask)
{
    for (int i = 0; i < COUNT(groups); i++)
        if (mask & groups[i].bit)
            CopyMemory((BYTE *)to + groups[i].at, (const BYTE *)from + groups[i].at, groups[i].size);
    for (int e = 0; e < E_COUNT; e++)
        if (mask & (GL_ENABLE_BIT | enable_group(e)))
            to->on[e] = from->on[e];
}

API(void, PushAttrib)(GLbitfield mask)
{
    STATE *to;
    OUT_OF_PRIM();
    if (gc->nstack == ATTRIBS)
        FAIL(GL_STACK_OVERFLOW);
    current_out();
    gc->stack[gc->nstack].mask = mask;
    to = &gc->stack[gc->nstack++].s;
    for (int i = 0; i < COUNT(groups); i++)
        if (mask & groups[i].bit)
            CopyMemory((BYTE *)to + groups[i].at, (BYTE *)&gc->s + groups[i].at, groups[i].size);
    CopyMemory(to->on, gc->s.on, sizeof to->on);
}
API(void, PopAttrib)(void)
{
    const STATE *from;
    DWORD mask;
    OUT_OF_PRIM();
    if (!gc->nstack)
        FAIL(GL_STACK_UNDERFLOW);
    from = &gc->stack[--gc->nstack].s;
    mask = gc->stack[gc->nstack].mask;
    copy_groups(&gc->s, from, mask);
    if (mask & GL_CURRENT_BIT)
        current_in();
    gc->dirty = D_ALL;
}

/* --------------------------------------------------------- start values */

BOOL new_state(GC *c)
{
    STATE *s = &c->s;
    static const float ambient[4] = { 0.2f, 0.2f, 0.2f, 1 }, diffuse[4] = { 0.8f, 0.8f, 0.8f, 1 };

    if (!(c->stack = get(ATTRIBS * sizeof *c->stack)))
        return FALSE;
    c->prim = OUTSIDE;
    c->argb = 0xFFFFFFFF;
    for (int i = 0; i < 4; i++)
        c->color[i] = 1;
    c->color_exact = 1;
    c->normal[2] = 1;
    c->edge = 1;
    for (int u = 0; u < UNITS; u++) {
        c->st[u][3] = 1;
        CopyMemory(&c->t[u][0], identity, 64);
        for (int i = 0; i < TEX_KINDS; i++)
            s->tex.unit[u].bound[i] = c->none[i];
        s->tex.unit[u].mode = GL_MODULATE;
        for (int i = 0; i < 2; i++) {
            static const GLenum source[3] = { GL_TEXTURE, GL_PREVIOUS_EXT, GL_CONSTANT_EXT };
            s->tex.unit[u].combine[i].op = GL_MODULATE;
            for (int k = 0; k < 3; k++) {
                s->tex.unit[u].combine[i].source[k] = source[k];
                s->tex.unit[u].combine[i].part[k] = i || k == 2 ? GL_SRC_ALPHA : GL_SRC_COLOR;
            }
        }
        for (int i = 0; i < 4; i++) {
            s->tex.unit[u].gen[i].mode = GL_EYE_LINEAR;
            if (i < 2)
                s->tex.unit[u].gen[i].object[i] = s->tex.unit[u].gen[i].eye[i] = 1;
        }
    }
    CopyMemory(&c->mv[0], identity, 64);
    CopyMemory(&c->p[0], identity, 64);
    s->cur.raster[3] = s->cur.raster_st[3] = 1;
    s->cur.raster_valid = TRUE;
    for (int i = 0; i < 4; i++)
        s->cur.raster_color[i] = 1;
    s->buf.alpha_func = GL_ALWAYS;
    s->buf.src = GL_ONE;
    s->buf.dst = GL_ZERO;
    s->buf.logic = GL_COPY;
    s->buf.draw = s->pixel.read = GL_BACK;
    for (int i = 0; i < 4; i++)
        s->buf.mask[i] = 1;
    s->buf.index_mask = 0xFFFFFFFF;
    s->depth.func = GL_LESS;
    s->depth.mask = 1;
    s->depth.clear = 1;
    s->fog.density = s->fog.end = 1;
    s->fog.mode = GL_EXP;
    s->hint.perspective = s->hint.point = s->hint.line = s->hint.polygon = s->hint.fog = GL_DONT_CARE;
    for (int i = 0; i < 2; i++) {
        MATERIAL *m = &s->light.mat[i];
        CopyMemory(m->ambient, ambient, 16);
        CopyMemory(m->diffuse, diffuse, 16);
        m->specular[3] = m->emission[3] = 1;
    }
    for (int i = 0; i < LIGHTS; i++) {
        LIGHT *l = &s->light.light[i];
        l->ambient[3] = l->diffuse[3] = l->specular[3] = 1;
        if (!i)
            for (int k = 0; k < 3; k++)
                l->diffuse[k] = l->specular[k] = 1;
        l->position[2] = 1;
        l->direction[2] = -1;
        l->cutoff = 180;
        l->constant = 1;
    }
    CopyMemory(s->light.ambient, ambient, 16);
    s->light.control = GL_SINGLE_COLOR;
    s->light.shade = GL_SMOOTH;
    s->light.cm_face = GL_FRONT_AND_BACK;
    s->light.cm_mode = GL_AMBIENT_AND_DIFFUSE;
    s->line.width = 1;
    s->line.factor = 1;
    s->line.pattern = 0xFFFF;
    s->pixel.zoom[0] = s->pixel.zoom[1] = s->pixel.zscale = 1;
    for (int i = 0; i < 4; i++)
        s->pixel.scale[i] = 1;
    s->point.size = 1;
    s->point.max = 64;
    s->point.att[0] = 1;
    s->polygon.front = s->polygon.back = GL_FILL;
    s->polygon.cull = GL_BACK;
    s->polygon.face = GL_CCW;
    FillMemory(s->stipple.bits, 128, 0xFF);
    s->stencil.func = GL_ALWAYS;
    s->stencil.fail = s->stencil.zfail = s->stencil.zpass = GL_KEEP;
    s->stencil.vmask = s->stencil.wmask = 0xFFFFFFFF;
    s->xform.matrix = GL_MODELVIEW;
    s->view.f = 1;
    s->eval.d1[1] = s->eval.d2[1] = s->eval.d2[3] = 1;
    s->eval.n1 = s->eval.n2[0] = s->eval.n2[1] = 1;
    s->on[E_DITHER] = 1;
    c->pack.align = c->unpack.align = 4;
    for (int i = 0; i < 10; i++)
        c->nmap[i] = 1;
    c->render = GL_RENDER;
    c->fbtype = GL_2D;
    for (ARRAY *a = &c->vertex; a <= &c->edges; a++) {
        a->size = 4;
        a->type = GL_FLOAT;
    }
    c->normals.size = 3;
    c->dirty = D_ALL;
    return TRUE;
}

/* --------------------------------------------------------------- glGet */

/* The numbers of a state: n of them in f. color: as integers they are
 * stretched over the whole range. */
static int values(GLenum name, double *f, BOOL *color)
{
    const STATE *s = &gc->s;
    const UNIT *u = &s->tex.unit[s->tex.active];
    int e;
#define ONE(x) do { f[0] = (double)(x); return 1; } while (0)
#define FLOATS(p, n) do { for (int i_ = 0; i_ < (n); i_++) f[i_] = (p)[i_]; return n; } while (0)
#define COLOR(p) do { *color = TRUE; FLOATS(p, 4); } while (0)
    *color = FALSE;
    switch (name) {
    case GL_ACCUM_ALPHA_BITS: case GL_ACCUM_BLUE_BITS: case GL_ACCUM_GREEN_BITS: case GL_ACCUM_RED_BITS: case GL_ALPHA_BITS:
    case GL_AUX_BUFFERS: case GL_INDEX_BITS: case GL_INDEX_MODE: case GL_STEREO: ONE(0);
    case GL_STENCIL_BITS: ONE(gc->win && gc->win->zbits == 24 ? 8 : 0);
    case GL_ACCUM_CLEAR_VALUE: COLOR(s->accum.clear);
    case GL_ALPHA_TEST_FUNC: ONE(s->buf.alpha_func);
    case GL_ALPHA_TEST_REF: *color = TRUE; ONE(s->buf.alpha_ref);
    case GL_ATTRIB_STACK_DEPTH: ONE(gc->nstack);
    case GL_CLIENT_ATTRIB_STACK_DEPTH: ONE(gc->ncstack);
    case GL_BLEND_DST: ONE(s->buf.dst);
    case GL_BLEND_SRC: ONE(s->buf.src);
    case GL_RED_BITS: case GL_BLUE_BITS: ONE(gc->win && gc->win->bpp == 32 ? 8 : 5);
    case GL_GREEN_BITS: ONE(gc->win && gc->win->bpp == 32 ? 8 : 6);
    case GL_COLOR_ARRAY_SIZE: ONE(gc->colors.size);
    case GL_COLOR_ARRAY_STRIDE: ONE(gc->colors.stride);
    case GL_COLOR_ARRAY_TYPE: ONE(gc->colors.type);
    case GL_COLOR_CLEAR_VALUE: COLOR(s->buf.clear);
    case GL_COLOR_MATERIAL_FACE: ONE(s->light.cm_face);
    case GL_COLOR_MATERIAL_PARAMETER: ONE(s->light.cm_mode);
    case GL_COLOR_WRITEMASK: FLOATS(s->buf.mask, 4);
    case GL_CULL_FACE_MODE: ONE(s->polygon.cull);
    case GL_CURRENT_COLOR: current_out(); COLOR(gc->color);
    case GL_CURRENT_INDEX: ONE(s->cur.index);
    case GL_CURRENT_NORMAL: *color = TRUE; FLOATS(gc->normal, 3);
    case GL_CURRENT_RASTER_COLOR: COLOR(s->cur.raster_color);
    case GL_CURRENT_RASTER_DISTANCE: ONE(s->cur.raster_distance);
    case GL_CURRENT_RASTER_INDEX: ONE(1);
    case GL_CURRENT_RASTER_POSITION: FLOATS(s->cur.raster, 4);
    case GL_CURRENT_RASTER_POSITION_VALID: ONE(s->cur.raster_valid);
    case GL_CURRENT_RASTER_TEXTURE_COORDS: FLOATS(s->cur.raster_st, 4);
    case GL_CURRENT_TEXTURE_COORDS: FLOATS(gc->st[s->tex.active], 4);
    case GL_DEPTH_BIAS: ONE(s->pixel.zbias);
    case GL_DEPTH_BITS: ONE(gc->win ? gc->win->zbits : 16);
    case GL_DEPTH_CLEAR_VALUE: *color = TRUE; ONE(s->depth.clear);
    case GL_DEPTH_FUNC: ONE(s->depth.func);
    case GL_DEPTH_RANGE: *color = TRUE; f[0] = s->view.n; f[1] = s->view.f; return 2;
    case GL_DEPTH_SCALE: ONE(s->pixel.zscale);
    case GL_DEPTH_WRITEMASK: ONE(s->depth.mask);
    case GL_DOUBLEBUFFER: case GL_RGBA_MODE: ONE(1);
    case GL_DRAW_BUFFER: ONE(s->buf.draw);
    case GL_EDGE_FLAG: ONE(gc->edge);
    case GL_EDGE_FLAG_ARRAY_STRIDE: ONE(gc->edges.stride);
    case GL_FEEDBACK_BUFFER_SIZE: ONE(gc->fbsize);
    case GL_FEEDBACK_BUFFER_TYPE: ONE(gc->fbtype);
    case GL_FOG_COLOR: COLOR(s->fog.color);
    case GL_FOG_DENSITY: ONE(s->fog.density);
    case GL_FOG_END: ONE(s->fog.end);
    case GL_FOG_HINT: ONE(s->hint.fog);
    case GL_FOG_INDEX: ONE(s->fog.index);
    case GL_FOG_MODE: ONE(s->fog.mode);
    case GL_FOG_START: ONE(s->fog.start);
    case GL_FRONT_FACE: ONE(s->polygon.face);
    case GL_INDEX_ARRAY_STRIDE: ONE(gc->indices.stride);
    case GL_INDEX_ARRAY_TYPE: ONE(gc->indices.type);
    case GL_INDEX_CLEAR_VALUE: ONE(s->buf.clear_index);
    case GL_INDEX_OFFSET: ONE(s->pixel.ioffset);
    case GL_INDEX_SHIFT: ONE(s->pixel.ishift);
    case GL_INDEX_WRITEMASK: ONE(s->buf.index_mask);
    case GL_LIGHT_MODEL_AMBIENT: COLOR(s->light.ambient);
    case GL_LIGHT_MODEL_LOCAL_VIEWER: ONE(s->light.local);
    case GL_LIGHT_MODEL_TWO_SIDE: ONE(s->light.two);
    case GL_LIGHT_MODEL_COLOR_CONTROL: ONE(s->light.control);
    case GL_LINE_SMOOTH_HINT: ONE(s->hint.line);
    case GL_LINE_STIPPLE_PATTERN: ONE(s->line.pattern);
    case GL_LINE_STIPPLE_REPEAT: ONE(s->line.factor);
    case GL_LINE_WIDTH: ONE(s->line.width);
    case GL_LINE_WIDTH_GRANULARITY: case GL_POINT_SIZE_GRANULARITY: ONE(0.125);
    case GL_LINE_WIDTH_RANGE: case GL_POINT_SIZE_RANGE: f[0] = 1; f[1] = 64; return 2;
    case GL_LIST_BASE: ONE(s->list.base);
    case GL_LIST_INDEX: ONE(gc->list);
    case GL_LIST_MODE: ONE(gc->list_mode);
    case GL_LOGIC_OP_MODE: ONE(s->buf.logic);
    case GL_MAP_COLOR: ONE(s->pixel.map_color);
    case GL_MAP_STENCIL: ONE(s->pixel.map_stencil);
    case GL_MAP1_GRID_DOMAIN: FLOATS(s->eval.d1, 2);
    case GL_MAP1_GRID_SEGMENTS: ONE(s->eval.n1);
    case GL_MAP2_GRID_DOMAIN: FLOATS(s->eval.d2, 4);
    case GL_MAP2_GRID_SEGMENTS: f[0] = s->eval.n2[0]; f[1] = s->eval.n2[1]; return 2;
    case GL_MATRIX_MODE: ONE(s->xform.matrix);
    case GL_MAX_ATTRIB_STACK_DEPTH: case GL_MAX_CLIENT_ATTRIB_STACK_DEPTH: ONE(ATTRIBS);
    case GL_MAX_CLIP_PLANES: ONE(CLIPS);
    case GL_MAX_ELEMENTS_VERTICES: ONE(MAX_IV);
    case GL_MAX_ELEMENTS_INDICES: ONE(3 * MAX_IV);
    case GL_MAX_EVAL_ORDER: ONE(30);
    case GL_MAX_LIGHTS: ONE(LIGHTS);
    case GL_MAX_LIST_NESTING: ONE(64);
    case GL_MAX_MODELVIEW_STACK_DEPTH: ONE(MV_DEPTH);
    case GL_MAX_NAME_STACK_DEPTH: ONE(NAMES);
    case GL_MAX_PIXEL_MAP_TABLE: ONE(256);
    case GL_MAX_PROJECTION_STACK_DEPTH: ONE(P_DEPTH);
    case GL_MAX_TEXTURE_SIZE: ONE(MAX_SIZE);
    case GL_MAX_TEXTURE_STACK_DEPTH: ONE(T_DEPTH);
    case GL_MAX_TEXTURE_UNITS_ARB: case 0x835F /* SGIS */: ONE(UNITS);
    case GL_MAX_TEXTURE_LOD_BIAS_EXT: ONE(1);
    case GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT: ONE(16);
    case GL_MAX_CUBE_MAP_TEXTURE_SIZE_ARB: ONE(MAX_SIZE);
    case GL_NUM_COMPRESSED_TEXTURE_FORMATS_ARB: ONE(chip.can & CAN_DXT ? 3 : 0);
    case GL_COMPRESSED_TEXTURE_FORMATS_ARB:
        f[0] = GL_COMPRESSED_RGB_S3TC_DXT1_EXT;         /* not the one with holes, says the extension */
        f[1] = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
        f[2] = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
        return chip.can & CAN_DXT ? 3 : 0;
    case GL_ACTIVE_TEXTURE_ARB: ONE(GL_TEXTURE0_ARB + s->tex.active);
    case GL_CLIENT_ACTIVE_TEXTURE_ARB: ONE(GL_TEXTURE0_ARB + gc->client);
    case 0x835B /* SELECTED_TEXTURE_SGIS */: ONE(0x835E + s->tex.active);
    case GL_MAX_VIEWPORT_DIMS: f[0] = f[1] = 2048; return 2;
    case GL_MODELVIEW_MATRIX: FLOATS(gc->mv[gc->nmv].m, 16);
    case GL_MODELVIEW_STACK_DEPTH: ONE(gc->nmv + 1);
    case GL_NAME_STACK_DEPTH: ONE(gc->nnames);
    case GL_NORMAL_ARRAY_STRIDE: ONE(gc->normals.stride);
    case GL_NORMAL_ARRAY_TYPE: ONE(gc->normals.type);
    case GL_PACK_ALIGNMENT: ONE(gc->pack.align);
    case GL_PACK_LSB_FIRST: ONE(gc->pack.lsb);
    case GL_PACK_ROW_LENGTH: ONE(gc->pack.row);
    case GL_PACK_SKIP_PIXELS: ONE(gc->pack.skip_pixels);
    case GL_PACK_SKIP_ROWS: ONE(gc->pack.skip_rows);
    case GL_PACK_SWAP_BYTES: ONE(gc->pack.swap);
    case GL_PERSPECTIVE_CORRECTION_HINT: ONE(s->hint.perspective);
    case GL_POINT_SIZE: ONE(s->point.size);
    case GL_POINT_SMOOTH_HINT: ONE(s->hint.point);
    case GL_POINT_SIZE_MIN_EXT: ONE(s->point.min);
    case GL_POINT_SIZE_MAX_EXT: ONE(s->point.max);
    case GL_POINT_FADE_THRESHOLD_SIZE_EXT: ONE(s->point.fade);
    case GL_DISTANCE_ATTENUATION_EXT: FLOATS(s->point.att, 3);
    case GL_POLYGON_MODE: f[0] = s->polygon.front; f[1] = s->polygon.back; return 2;
    case GL_POLYGON_OFFSET_FACTOR: ONE(s->polygon.factor);
    case GL_POLYGON_OFFSET_UNITS: ONE(s->polygon.units);
    case GL_POLYGON_SMOOTH_HINT: ONE(s->hint.polygon);
    case GL_PROJECTION_MATRIX: FLOATS(gc->p[gc->np].m, 16);
    case GL_PROJECTION_STACK_DEPTH: ONE(gc->np + 1);
    case GL_READ_BUFFER: ONE(s->pixel.read);
    case GL_RED_SCALE: ONE(s->pixel.scale[0]);
    case GL_GREEN_SCALE: ONE(s->pixel.scale[1]);
    case GL_BLUE_SCALE: ONE(s->pixel.scale[2]);
    case GL_ALPHA_SCALE: ONE(s->pixel.scale[3]);
    case GL_RED_BIAS: ONE(s->pixel.bias[0]);
    case GL_GREEN_BIAS: ONE(s->pixel.bias[1]);
    case GL_BLUE_BIAS: ONE(s->pixel.bias[2]);
    case GL_ALPHA_BIAS: ONE(s->pixel.bias[3]);
    case GL_RENDER_MODE: ONE(gc->render);
    case GL_SCISSOR_BOX: FLOATS(&s->scissor.x, 4);
    case GL_SELECTION_BUFFER_SIZE: ONE(gc->selsize);
    case GL_SHADE_MODEL: ONE(s->light.shade);
    case GL_STENCIL_CLEAR_VALUE: ONE(s->stencil.clear);
    case GL_STENCIL_FAIL: ONE(s->stencil.fail);
    case GL_STENCIL_FUNC: ONE(s->stencil.func);
    case GL_STENCIL_PASS_DEPTH_FAIL: ONE(s->stencil.zfail);
    case GL_STENCIL_PASS_DEPTH_PASS: ONE(s->stencil.zpass);
    case GL_STENCIL_REF: ONE(s->stencil.ref);
    case GL_STENCIL_VALUE_MASK: ONE(s->stencil.vmask);
    case GL_STENCIL_WRITEMASK: ONE(s->stencil.wmask);
    case GL_SUBPIXEL_BITS: ONE(2);
    case GL_TEXTURE_BINDING_1D: ONE(u->bound[0]->name);
    case GL_TEXTURE_BINDING_2D: ONE(u->bound[1]->name);
    case GL_TEXTURE_BINDING_CUBE_MAP_ARB: ONE(u->bound[2]->name);
    case GL_TEXTURE_COORD_ARRAY_SIZE: ONE(gc->coords[gc->client].size);
    case GL_TEXTURE_COORD_ARRAY_STRIDE: ONE(gc->coords[gc->client].stride);
    case GL_TEXTURE_COORD_ARRAY_TYPE: ONE(gc->coords[gc->client].type);
    case GL_TEXTURE_MATRIX: FLOATS(gc->t[s->tex.active][gc->nt[s->tex.active]].m, 16);
    case GL_TEXTURE_STACK_DEPTH: ONE(gc->nt[s->tex.active] + 1);
    case GL_UNPACK_ALIGNMENT: ONE(gc->unpack.align);
    case GL_UNPACK_LSB_FIRST: ONE(gc->unpack.lsb);
    case GL_UNPACK_ROW_LENGTH: ONE(gc->unpack.row);
    case GL_UNPACK_SKIP_PIXELS: ONE(gc->unpack.skip_pixels);
    case GL_UNPACK_SKIP_ROWS: ONE(gc->unpack.skip_rows);
    case GL_UNPACK_SWAP_BYTES: ONE(gc->unpack.swap);
    case GL_VERTEX_ARRAY_SIZE: ONE(gc->vertex.size);
    case GL_VERTEX_ARRAY_STRIDE: ONE(gc->vertex.stride);
    case GL_VERTEX_ARRAY_TYPE: ONE(gc->vertex.type);
    case GL_VIEWPORT: FLOATS(&s->view.x, 4);
    case GL_ZOOM_X: ONE(s->pixel.zoom[0]);
    case GL_ZOOM_Y: ONE(s->pixel.zoom[1]);
    case GL_VERTEX_ARRAY: case GL_NORMAL_ARRAY: case GL_COLOR_ARRAY: case GL_INDEX_ARRAY: case GL_TEXTURE_COORD_ARRAY:
    case GL_EDGE_FLAG_ARRAY: ONE(gl_IsEnabled(name));
    }
    if (name >= GL_PIXEL_MAP_I_TO_I_SIZE && name <= GL_PIXEL_MAP_A_TO_A_SIZE)
        ONE(gc->nmap[name - GL_PIXEL_MAP_I_TO_I_SIZE]);
    e = enable_number(name);
    if (e >= 0)
        ONE(s->on[e]);
    error(GL_INVALID_ENUM);
    return 0;
}

static int as_int(double v, BOOL color)
{
    if (color)
        return v >= 1 ? 2147483647 : v <= -1 ? (int)-2147483647 : (int)(v * 2147483647.0);
    return v > 2147483647.0 ? (int)(DWORD)(long long)v : (int)(v < 0 ? v - 0.5 : v + 0.5);
}
API(void, GetFloatv)(GLenum name, GLfloat *p)
{
    double f[16];
    BOOL c;
    OUT_OF_PRIM();
    for (int i = 0, n = values(name, f, &c); i < n; i++)
        p[i] = (float)f[i];
}
API(void, GetDoublev)(GLenum name, GLdouble *p)
{
    double f[16];
    BOOL c;
    OUT_OF_PRIM();
    for (int i = 0, n = values(name, f, &c); i < n; i++)
        p[i] = f[i];
}
API(void, GetIntegerv)(GLenum name, GLint *p)
{
    double f[16];
    BOOL c;
    OUT_OF_PRIM();
    for (int i = 0, n = values(name, f, &c); i < n; i++)
        p[i] = as_int(f[i], c);
}
API(void, GetBooleanv)(GLenum name, GLboolean *p)
{
    double f[16];
    BOOL c;
    OUT_OF_PRIM();
    for (int i = 0, n = values(name, f, &c); i < n; i++)
        p[i] = f[i] != 0;
}
API(void, GetPointerv)(GLenum name, GLvoid **p)
{
    const void *q = NULL;
    switch (name) {
    case GL_VERTEX_ARRAY_POINTER: q = gc->vertex.p; break;
    case GL_NORMAL_ARRAY_POINTER: q = gc->normals.p; break;
    case GL_COLOR_ARRAY_POINTER: q = gc->colors.p; break;
    case GL_INDEX_ARRAY_POINTER: q = gc->indices.p; break;
    case GL_TEXTURE_COORD_ARRAY_POINTER: q = gc->coords[gc->client].p; break;
    case GL_EDGE_FLAG_ARRAY_POINTER: q = gc->edges.p; break;
    case GL_FEEDBACK_BUFFER_POINTER: q = gc->fb; break;
    case GL_SELECTION_BUFFER_POINTER: q = gc->sel; break;
    default: FAIL(GL_INVALID_ENUM);
    }
    *p = (void *)q;
}

static int light_values(GLenum light, GLenum name, float *f)
{
    const LIGHT *l;
    if (light < GL_LIGHT0 || light >= GL_LIGHT0 + LIGHTS) {
        error(GL_INVALID_ENUM);
        return 0;
    }
    l = &gc->s.light.light[light - GL_LIGHT0];
    switch (name) {
    case GL_AMBIENT: FLOATS(l->ambient, 4);
    case GL_DIFFUSE: FLOATS(l->diffuse, 4);
    case GL_SPECULAR: FLOATS(l->specular, 4);
    case GL_POSITION: FLOATS(l->position, 4);
    case GL_SPOT_DIRECTION: FLOATS(l->direction, 3);
    case GL_SPOT_EXPONENT: f[0] = l->exponent; return 1;
    case GL_SPOT_CUTOFF: f[0] = l->cutoff; return 1;
    case GL_CONSTANT_ATTENUATION: f[0] = l->constant; return 1;
    case GL_LINEAR_ATTENUATION: f[0] = l->linear; return 1;
    case GL_QUADRATIC_ATTENUATION: f[0] = l->quadratic; return 1;
    }
    error(GL_INVALID_ENUM);
    return 0;
}
API(void, GetLightfv)(GLenum light, GLenum name, GLfloat *p) { OUT_OF_PRIM(); light_values(light, name, p); }
API(void, GetLightiv)(GLenum light, GLenum name, GLint *p)
{
    float f[4];
    OUT_OF_PRIM();
    for (int i = 0, n = light_values(light, name, f); i < n; i++)
        p[i] = as_int(f[i], name <= GL_SPECULAR);
}
static int material_values(GLenum face, GLenum name, float *f)
{
    const MATERIAL *m = &gc->s.light.mat[face == GL_BACK];
    if (face == GL_FRONT || face == GL_BACK)
        switch (name) {
        case GL_AMBIENT: FLOATS(m->ambient, 4);
        case GL_DIFFUSE: FLOATS(m->diffuse, 4);
        case GL_SPECULAR: FLOATS(m->specular, 4);
        case GL_EMISSION: FLOATS(m->emission, 4);
        case GL_SHININESS: f[0] = m->shininess; return 1;
        case GL_COLOR_INDEXES: f[0] = 0; f[1] = f[2] = 1; return 3;
        }
    error(GL_INVALID_ENUM);
    return 0;
}
API(void, GetMaterialfv)(GLenum face, GLenum name, GLfloat *p) { OUT_OF_PRIM(); material_values(face, name, p); }
API(void, GetMaterialiv)(GLenum face, GLenum name, GLint *p)
{
    float f[4];
    OUT_OF_PRIM();
    for (int i = 0, n = material_values(face, name, f); i < n; i++)
        p[i] = as_int(f[i], n == 4);
}
API(GLenum, GetError)(void)
{
    GLenum e = gc->error;
    gc->error = GL_NO_ERROR;
    return e;
}

/* ------------------------------------------------ glPushClientAttrib */

API(void, PushClientAttrib)(GLbitfield mask)
{
    OUT_OF_PRIM();
    if (gc->ncstack == ATTRIBS)
        FAIL(GL_STACK_OVERFLOW);
    gc->cstack[gc->ncstack].what = (BYTE)mask;
    gc->cstack[gc->ncstack].pack = gc->pack;
    gc->cstack[gc->ncstack].unpack = gc->unpack;
    gc->cstack[gc->ncstack].client = gc->client;
    CopyMemory(gc->cstack[gc->ncstack++].a, &gc->vertex, sizeof gc->cstack[0].a);
}
API(void, PopClientAttrib)(void)
{
    BYTE what;
    OUT_OF_PRIM();
    if (!gc->ncstack)
        FAIL(GL_STACK_UNDERFLOW);
    what = gc->cstack[--gc->ncstack].what;
    if (what & GL_CLIENT_PIXEL_STORE_BIT) {
        gc->pack = gc->cstack[gc->ncstack].pack;
        gc->unpack = gc->cstack[gc->ncstack].unpack;
    }
    if (what & GL_CLIENT_VERTEX_ARRAY_BIT) {
        gc->client = gc->cstack[gc->ncstack].client;
        CopyMemory(&gc->vertex, gc->cstack[gc->ncstack].a, sizeof gc->cstack[0].a);
    }
}
