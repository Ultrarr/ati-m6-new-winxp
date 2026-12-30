/* ATIM6GL.DLL: from glBegin and vertex arrays to triangles in pixels.
 *
 * A primitive goes through in pieces of at most MAX_IV vertices: positions
 * to clip space, the bits of what each is outside of, pixels, colours and
 * texture coordinates into the driver's vertex buffer, then triangles as
 * numbers of vertices. Only triangles that cross the near or far plane, or
 * reach so far out that the chip cannot clip them, are cut here.
 * SPDX-License-Identifier: MIT */
#include "gl.h"

static IV *iv;                          /* the vertices of glBegin, MAX_IV and 4 more */
static float clip[MAX_IV + 4][4];       /* the piece's vertices in clip space */
static WORD codes[MAX_IV + 4];
static float (*eyes)[4];                /* in eye space, when needed */
static DWORD (*backs)[2];               /* colours of the other side */

/* codes: outside of the volume by.. */
#define C_LEFT 1
#define C_RIGHT 2
#define C_BOTTOM 4
#define C_TOP 8
#define C_NEAR 16
#define C_FAR 32
#define C_GUARD 64                      /* farther out than the chip clips */
#define C_PLANE 128                     /* and the next five */
#define C_PLANES (63 * C_PLANE)
#define C_CUT (C_NEAR | C_FAR | C_GUARD | C_PLANES)
#define C_REJECT (C_LEFT | C_RIGHT | C_BOTTOM | C_TOP | C_NEAR | C_FAR | C_PLANES)

/* what vertices need besides a position, a colour and texture coordinates;
 * set by choose() */
#define P_LIGHT   1
#define P_FOG     2
#define P_COORDS  4                     /* generated or multiplied by a matrix */
#define P_PLANES  8
#define P_BACK    16                    /* two colours */
#define P_FACES   32                    /* each triangle on its own: offsets, glPolygonMode, both sides */
#define P_Q       64                    /* texture coordinates may come out with a q */
static DWORD pipe;
static BOOL affine;                     /* an input w of 1 stays 1 */
static BOOL diagonal;                   /* scale and translate only */
static GLenum fill[2];                  /* by side */
static BOOL offsets;                    /* glPolygonOffset has something to do */

static inline HV *hv(int i) { return (HV *)(chip.vb + i * chip.stride); }

void vertex_init(void)
{
    if (!iv)
        iv = get((MAX_IV + 4) * sizeof *iv);
    gc->next = iv;
    gc->last = iv + MAX_IV;
}

/* ------------------------------------------------------------- lights */

typedef struct {
    float base[3];                      /* what no light changes */
    float alpha;
    struct {
        float ambient[3], diffuse[3], specular[3];      /* times the material's */
        float direction[3], half[3];    /* of light far away, for a viewer far away */
    } l[LIGHTS];
    float power[258];                   /* the highlight, by its cosine */
} SIDE;
static SIDE side[2];
static const LIGHT *lit[LIGHTS];
static int nlit;
static BOOL far_light[LIGHTS];
static float power_of[2];
static float normals[9];                /* object to eye, for normals */
static BOOL normalize;
static BOOL cm_known[2];                /* the material has the colour cm_last already */
static float rescale;

static void normal_matrix(void)
{
    const float *m = gc->mv[gc->nmv].m;
    float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g, det = a * A + b * B + c * C;
    float s = det != 0 ? 1 / det : 1;
    /* the inverse, transposed; by columns */
    normals[0] = A * s;                 normals[3] = B * s;             normals[6] = C * s;
    normals[1] = (c * h - b * i) * s;   normals[4] = (a * i - c * g) * s; normals[7] = (b * g - a * h) * s;
    normals[2] = (b * f - c * e) * s;   normals[5] = (c * d - a * f) * s; normals[8] = (a * e - b * d) * s;
}

static void unit_length(float *v)
{
    float l = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    if (l > 0 && (l < 0.99999f || l > 1.00001f)) {
        l = 1 / fsqrt(l);
        v[0] *= l; v[1] *= l; v[2] *= l;
    }
}

static void material_light(SIDE *s, const MATERIAL *m)
{
    const float *scene = gc->s.light.ambient;
    for (int k = 0; k < 3; k++)
        s->base[k] = m->emission[k] + m->ambient[k] * scene[k];
    s->alpha = m->diffuse[3];
    for (int i = 0; i < nlit; i++)
        for (int k = 0; k < 3; k++) {
            s->l[i].ambient[k] = m->ambient[k] * lit[i]->ambient[k];
            s->l[i].diffuse[k] = m->diffuse[k] * lit[i]->diffuse[k];
            s->l[i].specular[k] = m->specular[k] * lit[i]->specular[k];
        }
}

static void prepare_lights(void)
{
    const float *m = gc->mv[gc->nmv].m;
    nlit = 0;
    for (int i = 0; i < LIGHTS; i++)
        if (gc->s.on[E_LIGHT0 + i])
            lit[nlit++] = &gc->s.light.light[i];
    normal_matrix();
    cm_known[0] = cm_known[1] = FALSE;
    normalize = gc->s.on[E_NORMALIZE];
    rescale = 1;
    if (gc->s.on[E_RESCALE_NORMAL] && !normalize)
        rescale = fsqrt(m[2] * m[2] + m[6] * m[6] + m[10] * m[10]);
    for (int n = 0; n < 2; n++) {
        SIDE *s = &side[n];
        float shine = gc->s.light.mat[n].shininess;
        material_light(s, &gc->s.light.mat[n]);
        for (int i = 0; i < nlit; i++) {
            const LIGHT *l = lit[i];
            far_light[i] = l->position[3] == 0 && !gc->s.light.local && l->cutoff == 180;
            CopyMemory(s->l[i].direction, l->position, 12);
            unit_length(s->l[i].direction);
            CopyMemory(s->l[i].half, s->l[i].direction, 12);
            s->l[i].half[2] += 1;
            unit_length(s->l[i].half);
        }
        if (power_of[n] != shine + 1) {
            power_of[n] = shine + 1;
            s->power[0] = shine == 0;
            for (int i = 1; i <= 256; i++)
                s->power[i] = shine == 0 ? 1 : fpow((float)i * (1.0f / 256), shine);
            s->power[257] = s->power[256];
        }
    }
}

/* the vertex's colour as a part of the material */
static DWORD cm_last[2];
static void color_material(DWORD argb, int n)
{
    MATERIAL *m = &gc->s.light.mat[n];
    GLenum mode = gc->s.light.cm_mode, face = gc->s.light.cm_face;
    float c[4] = { to_unit((BYTE)(argb >> 16)), to_unit((BYTE)(argb >> 8)), to_unit((BYTE)argb), to_unit((BYTE)(argb >> 24)) };
    if (face == (n ? GL_FRONT : GL_BACK))
        return;
    if (cm_known[n] && cm_last[n] == argb)
        return;
    cm_last[n] = argb;
    cm_known[n] = TRUE;
    if (mode == GL_AMBIENT || mode == GL_AMBIENT_AND_DIFFUSE)
        CopyMemory(m->ambient, c, 16);
    if (mode == GL_DIFFUSE || mode == GL_AMBIENT_AND_DIFFUSE)
        CopyMemory(m->diffuse, c, 16);
    if (mode == GL_SPECULAR)
        CopyMemory(m->specular, c, 16);
    if (mode == GL_EMISSION)
        CopyMemory(m->emission, c, 16);
    material_light(&side[n], m);
}

static void light(const float *eye, const float *n, int which, DWORD *color, DWORD *specular)
{
    const SIDE *s = &side[which];
    float r = s->base[0], g = s->base[1], b = s->base[2], sr = 0, sg = 0, sb = 0;
    float nx = n[0], ny = n[1], nz = n[2];

    if (which)
        nx = -nx, ny = -ny, nz = -nz;
    for (int i = 0; i < nlit; i++) {
        const LIGHT *l = lit[i];
        float d, h, part = 1;
        if (LIKELY(far_light[i])) {
            const float *dir = s->l[i].direction, *half = s->l[i].half;
            d = nx * dir[0] + ny * dir[1] + nz * dir[2];
            h = nx * half[0] + ny * half[1] + nz * half[2];
        } else {
            float v[3], to[3], len;
            float ew = eye[3] != 0 && eye[3] != 1 ? 1 / eye[3] : 1;
            if (l->position[3] != 0) {
                float w = l->position[3] != 1 ? 1 / l->position[3] : 1;
                for (int k = 0; k < 3; k++)
                    v[k] = l->position[k] * w - eye[k] * ew;
                len = fsqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                part = 1 / (l->constant + len * (l->linear + len * l->quadratic));
                if (len > 0)
                    len = 1 / len;
                v[0] *= len; v[1] *= len; v[2] *= len;
            } else
                CopyMemory(v, s->l[i].direction, 12);
            if (l->cutoff != 180) {
                float a[3] = { l->direction[0], l->direction[1], l->direction[2] }, c;
                double sn, cs;
                unit_length(a);
                c = -(v[0] * a[0] + v[1] * a[1] + v[2] * a[2]);
                fsincos(l->cutoff * (3.14159265 / 180), &sn, &cs);
                if (c < (float)cs)
                    continue;
                if (l->exponent != 0)
                    part *= c > 0 ? fpow(c, l->exponent) : 0;
            }
            to[0] = v[0]; to[1] = v[1]; to[2] = v[2];
            if (gc->s.light.local) {
                float e[3] = { -eye[0] * ew, -eye[1] * ew, -eye[2] * ew };
                unit_length(e);
                for (int k = 0; k < 3; k++)
                    to[k] += e[k];
            } else
                to[2] += 1;
            unit_length(to);
            d = nx * v[0] + ny * v[1] + nz * v[2];
            h = nx * to[0] + ny * to[1] + nz * to[2];
        }
        r += part * s->l[i].ambient[0];
        g += part * s->l[i].ambient[1];
        b += part * s->l[i].ambient[2];
        if (d > 0) {
            float f = d * part;
            r += f * s->l[i].diffuse[0];
            g += f * s->l[i].diffuse[1];
            b += f * s->l[i].diffuse[2];
            if (h > 0) {
                float x = h * 256;
                int k = ifloor(x);
                if (k > 256)
                    k = 256, x = 256;
                f = part * (s->power[k] + (s->power[k + 1] - s->power[k]) * (x - (float)k));
                sr += f * s->l[i].specular[0];
                sg += f * s->l[i].specular[1];
                sb += f * s->l[i].specular[2];
            }
        }
    }
    if (gc->s.light.control == GL_SEPARATE_SPECULAR_COLOR) {
        *specular = pack_argb(sr, sg, sb, 1);
        sr = sg = sb = 0;
    } else
        *specular = 0xFF000000;
    *color = pack_argb(r + sr, g + sg, b + sb, s->alpha);
}

void light_vertex(const float *eye, const float *n, DWORD argb, BOOL back, DWORD *color, DWORD *specular)
{
    if (gc->s.on[E_COLOR_MATERIAL])
        color_material(argb, back);
    light(eye, n, back, color, specular);
}

/* ------------------------------------------- what vertices go through */

static float fog_table[257];            /* e to the -x for x = i / 32 */

static void choose(void)
{
    const STATE *s = &gc->s;
    const float *m = gc->mvp.m;
    const BYTE *on = s->on;

    if (gc->dirty & (D_MATRIX | D_VIEW)) {
        if (!gc->win)
            gc->dirty |= D_VIEW;
        update_matrices();
    }
    affine = m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1;
    diagonal = affine && m[1] == 0 && m[2] == 0 && m[4] == 0 && m[6] == 0 && m[8] == 0 && m[9] == 0;
    pipe = 0;
    if (on[E_LIGHTING]) {
        pipe |= P_LIGHT;
        if (gc->dirty & D_LIGHT)
            prepare_lights();
        if (s->light.two)
            pipe |= P_BACK | P_FACES;
    }
    if (on[E_FOG]) {
        pipe |= P_FOG;
        if (fog_table[0] == 0)
            for (int i = 0; i <= 256; i++)
                fog_table[i] = i == 256 ? 0 : fexp_minus((float)i * (1.0f / 32));
    }
    for (int i = 0; i < CLIPS; i++)
        if (on[E_CLIP0 + i])
            pipe |= P_PLANES;
    for (int i = 0; i < chip.stages; i++) {
        const int u = chip.unit[i];
        const BYTE *g = on + E_GEN_S + u * E_UNIT;
        if (g[0] | g[1] | g[2] | g[3] | gc->t_used[u])
            pipe |= P_COORDS;
        if (g[3] || gc->t_used[u] & 2)
            pipe |= P_Q;
    }
    fill[0] = s->polygon.front;
    fill[1] = s->polygon.back;
    offsets = (on[E_POLYGON_OFFSET_FILL] || on[E_POLYGON_OFFSET_LINE] || on[E_POLYGON_OFFSET_POINT]) &&
              (s->polygon.factor != 0 || s->polygon.units != 0);
    if (fill[0] != GL_FILL || fill[1] != GL_FILL || (on[E_CULL_FACE] && s->polygon.cull == GL_FRONT_AND_BACK))
        pipe |= P_FACES;
    gc->dirty &= ~(DWORD)(D_PIPE | D_LIGHT);
}

/* before the vertices of a primitive; FALSE: nothing is drawn */
static BOOL ready(BOOL varies)
{
    BOOL flat;
    if (gc->render == GL_RENDER) {
        if ((gc->dirty & D_DRAW) == D_BIND && chip_rebind())
            gc->dirty &= ~(DWORD)D_BIND;
        else if (RARELY(gc->dirty & D_DRAW)) {
            chip_states();
            if (!gc->win)
                return FALSE;
            gc->dirty &= ~(DWORD)D_DRAW;
            gc->dirty |= D_PIPE;
        }
    } else {
        chip.stages = 0;                /* no texture coordinates are computed */
        chip.unit[0] = -1;
        gc->dirty |= D_STATE;
    }
    if (RARELY(gc->dirty & (D_PIPE | D_LIGHT | D_MATRIX | D_VIEW)))
        choose();
    if (gc->render != GL_RENDER)
        return TRUE;
    if (!chip.draws)
        return FALSE;
    if (chip.nv > VB_FLUSH)
        chip_flush();
    /* one colour looks the same both ways, and smooth is quicker */
    flat = gc->s.light.shade == GL_FLAT && (varies || pipe & P_LIGHT);
    if (flat != chip.flat)
        chip_flat(flat);
    return TRUE;
}

/* the size of vertices and the offset of depths, for one primitive */
static void layout(GLenum mode, int has_rq)
{
    const int dims = chip.cubes || (chip.stages && (pipe & P_Q || has_rq & 2)) ? 3 : 2;
    if (!chip.nv)
        chip_layout(chip.stages, dims);
    else if (chip.stages > chip.sets || dims > chip.dims)      /* too large does no harm */
        chip_layout(chip.stages > chip.sets ? chip.stages : chip.sets, dims > chip.dims ? dims : chip.dims);
    if (RARELY(offsets | chip.offset)) {
        const BYTE *on = gc->s.on;
        const BOOL yes = offsets && mode >= GL_TRIANGLES &&
                         on[fill[0] == GL_FILL ? E_POLYGON_OFFSET_FILL : fill[0] == GL_LINE ? E_POLYGON_OFFSET_LINE : E_POLYGON_OFFSET_POINT];
        chip_offset(yes ? gc->s.polygon.factor : 0, yes ? gc->s.polygon.units : 0);
    }
}

/* a float moved without the FPU */
typedef DWORD __attribute__((may_alias)) MOVED;

/* ---------------------------------------------------------- positions */

typedef union __attribute__((may_alias)) { float f; DWORD d; LONG i; } BITS;
#define SIGN_OF(f) (((BITS){ (f) }).d >> 31)

static inline __attribute__((always_inline)) int code_of(const float *c)
{
    float w = c[3];
    const BITS *b = (const BITS *)c;
    int code;
    /* most are inside; positive floats compare as numbers do */
    if (LIKELY(b[3].i > 0 && (LONG)(b[0].d & 0x7FFFFFFF) <= b[3].i && (LONG)(b[1].d & 0x7FFFFFFF) <= b[3].i &&
               (LONG)(b[2].d & 0x7FFFFFFF) <= b[3].i))
        return 0;
    if (b[3].i > 0) {
        const LONG most = b[3].i, x = b[0].i, y = b[1].i, z = b[2].i;
        code = 0;
        if ((x & 0x7FFFFFFF) > most)
            code = x < 0 ? C_LEFT : C_RIGHT;
        if ((y & 0x7FFFFFFF) > most)
            code |= y < 0 ? C_BOTTOM : C_TOP;
        if ((z & 0x7FFFFFFF) > most)
            code |= z < 0 ? C_NEAR : C_FAR;
    } else
        code = (int)(SIGN_OF(w + c[0]) * C_LEFT | SIGN_OF(w - c[0]) * C_RIGHT | SIGN_OF(w + c[1]) * C_BOTTOM |
                     SIGN_OF(w - c[1]) * C_TOP | SIGN_OF(w + c[2]) * C_NEAR | SIGN_OF(w - c[2]) * C_FAR);
    if (code & 15) {
        float x = w * gc->gx, y = w * gc->gy;
        if (SIGN_OF(x + c[0]) | SIGN_OF(x - c[0]) | SIGN_OF(y + c[1]) | SIGN_OF(y - c[1]))
            code |= C_GUARD;
    }
    return code;
}

static inline void place(HV *h, const float *c)
{
    float w = c[3];
    if (w != 1.0f)
        w = 1.0f / w;
    h->rhw = w;
    h->x = c[0] * w * gc->sx + gc->ox;
    h->y = c[1] * w * gc->sy + gc->oy;
    h->z = c[2] * w * gc->sz + gc->oz;
}

/* all positions of a piece; the bits that some have in the low half of the
 * answer, those that all have in the high one */
static inline __attribute__((always_inline)) DWORD positions_of(const ATTR *a, int n, HV *to, const int size, const BOOL affine)
{
    const float *m = gc->mvp.m;
    const BYTE *p = a->p;
    const int stride = a->stride, step = chip.stride;
    const float sx = gc->sx, sy = gc->sy, sz = gc->sz, ox = gc->ox, oy = gc->oy, oz = gc->oz;
    DWORD some = 0, all = 0xFFFF;

    for (int i = 0; i < n; i++, p += stride, to = (HV *)((BYTE *)to + step)) {
        const float *v = (const float *)p;
        float *c = clip[i], x = v[0], y = v[1];
        int code;
        if (size == 3 && affine && diagonal) {
            /* Orthographic text and HUD quads. Keep the clip coordinates
             * for the same clipping and viewport path as other vertices. */
            c[0] = m[0] * x + m[12];
            c[1] = m[5] * y + m[13];
            c[2] = m[10] * v[2] + m[14];
            c[3] = 1;
        } else if (LIKELY(size == 3)) {
            float z = v[2];
            c[0] = m[0] * x + m[4] * y + m[8] * z + m[12];
            c[1] = m[1] * x + m[5] * y + m[9] * z + m[13];
            c[2] = m[2] * x + m[6] * y + m[10] * z + m[14];
            c[3] = affine ? 1 : m[3] * x + m[7] * y + m[11] * z + m[15];
        } else if (size == 2) {
            c[0] = m[0] * x + m[4] * y + m[12];
            c[1] = m[1] * x + m[5] * y + m[13];
            c[2] = m[2] * x + m[6] * y + m[14];
            c[3] = affine ? 1 : m[3] * x + m[7] * y + m[15];
        } else {
            float z = v[2], w = v[3];
            c[0] = m[0] * x + m[4] * y + m[8] * z + m[12] * w;
            c[1] = m[1] * x + m[5] * y + m[9] * z + m[13] * w;
            c[2] = m[2] * x + m[6] * y + m[10] * z + m[14] * w;
            c[3] = m[3] * x + m[7] * y + m[11] * z + m[15] * w;
        }
        code = code_of(c);
        codes[i] = (WORD)code;
        some |= (DWORD)code;
        all &= (DWORD)code;
        if (LIKELY(!(code & (C_NEAR | C_FAR)))) {
            float w = c[3];
            if (!affine)
                w = 1.0f / w;
            to->rhw = w;
            if (affine) {
                to->x = c[0] * sx + ox;
                to->y = c[1] * sy + oy;
                to->z = c[2] * sz + oz;
            } else {
                to->x = c[0] * w * sx + ox;
                to->y = c[1] * w * sy + oy;
                to->z = c[2] * w * sz + oz;
            }
        }
    }
    return some | all << 16;
}

static inline __attribute__((always_inline)) DWORD positions(const ATTR *a, int n, HV *to)
{
    if (a->size == 3)
        return affine ? positions_of(a, n, to, 3, TRUE) : positions_of(a, n, to, 3, FALSE);
    /* With glVertex4 the input w can differ from 1 even for an affine matrix. */
    return positions_of(a, n, to, a->size, a->size != 4 && affine);
}

static void eye_positions(const ATTR *a, int n)
{
    const float *m = gc->mv[gc->nmv].m;
    const BYTE *p = a->p;
    if (!eyes)
        eyes = get((MAX_IV + 4) * sizeof *eyes);
    for (int i = 0; i < n; i++, p += a->stride) {
        const float *v = (const float *)p;
        float z = a->size > 2 ? v[2] : 0, w = a->size > 3 ? v[3] : 1;
        for (int k = 0; k < 4; k++)
            eyes[i][k] = m[k] * v[0] + m[k + 4] * v[1] + m[k + 8] * z + m[k + 12] * w;
    }
}

static void eye_normal(float *o, const float *n)
{
    for (int k = 0; k < 3; k++)
        o[k] = (normals[k] * n[0] + normals[k + 3] * n[1] + normals[k + 6] * n[2]) * rescale;
    if (normalize)
        unit_length(o);
}

/* the part of the colour that the fog leaves, 0 to 255 */
static DWORD fog_at(float z)
{
    float f;
    z = fabs1(z);
    if (gc->s.fog.mode == GL_LINEAR) {
        float e = gc->s.fog.end, d = e - gc->s.fog.start;
        f = d != 0 ? (e - z) / d : z < e;
    } else {
        float x = z * gc->s.fog.density;
        int i;
        if (gc->s.fog.mode == GL_EXP2)
            x *= x;
        x *= 32;
        if (x >= 256)
            return 0;
        i = ifloor(x);
        f = fog_table[i] + (fog_table[i + 1] - fog_table[i]) * (x - (float)i);
    }
    return unit_byte(f);
}

/* the coordinates of a set as the program gave them */
static inline void given_coords(const BATCH *b, int stage, int i, float *t)
{
    const ATTR *a = &b->st[stage], *q = &b->rq[stage];
    const float *p = (const float *)(a->p + i * a->stride);
    t[0] = p[0];
    t[1] = a->size > 1 ? p[1] : 0;
    if (q->p) {
        p = (const float *)(q->p + i * q->stride);
        t[2] = p[0];
        t[3] = p[1];
    } else {
        t[2] = a->size > 2 ? p[2] : 0;
        t[3] = a->size > 3 ? p[3] : 1;
    }
}

static void make_coords(int stage, const BATCH *b, int n, int base)
{
    const int u = chip.unit[stage], dims = chip.dims;
    const UNIT *unit = &gc->s.tex.unit[u];
    const BYTE *gen = gc->s.on + E_GEN_S + u * E_UNIT;
    const float *m = gc->t[u][gc->nt[u]].m;
    const BOOL cube = chip.cubes >> stage & 1;
    /* what the generated ones need of each vertex: 1 the reflection, 2 the normal, 4 the place in a sphere map */
    int need = 0;
    for (int k = 0; k < 4; k++)
        if (gen[k])
            need |= unit->gen[k].mode == GL_SPHERE_MAP ? 4 : unit->gen[k].mode == GL_REFLECTION_MAP ? 1 : unit->gen[k].mode == GL_NORMAL_MAP ? 2 : 0;

    for (int i = 0; i < n; i++) {
        const float *pos = (const float *)(b->pos.p + i * b->pos.stride);
        float t[4], *to = hv(base + i)->st + dims * stage;
        float nr[3], ref[3], sphere[2];
        given_coords(b, stage, i, t);
        if (need) {
            eye_normal(nr, (const float *)(b->nrm.p + i * b->nrm.stride));
            if (need & 5) {
                float v[3] = { eyes[i][0], eyes[i][1], eyes[i][2] }, d;
                unit_length(v);
                d = 2 * (nr[0] * v[0] + nr[1] * v[1] + nr[2] * v[2]);
                for (int c = 0; c < 3; c++)
                    ref[c] = v[c] - nr[c] * d;
            }
            if (need & 4) {
                float l = ref[0] * ref[0] + ref[1] * ref[1] + (ref[2] + 1) * (ref[2] + 1);
                l = l > 0 ? 0.5f / fsqrt(l) : 0;
                sphere[0] = ref[0] * l + 0.5f;
                sphere[1] = ref[1] * l + 0.5f;
            }
        }
        for (int k = 0; k < 4; k++) {
            const float *p;
            if (!gen[k])
                continue;
            switch (unit->gen[k].mode) {
            case GL_OBJECT_LINEAR:
                p = unit->gen[k].object;
                t[k] = p[0] * pos[0] + p[1] * pos[1] + (b->pos.size > 2 ? p[2] * pos[2] : 0) + (b->pos.size > 3 ? p[3] * pos[3] : p[3]);
                break;
            case GL_EYE_LINEAR:
                p = unit->gen[k].eye;
                t[k] = p[0] * eyes[i][0] + p[1] * eyes[i][1] + p[2] * eyes[i][2] + p[3] * eyes[i][3];
                break;
            case GL_SPHERE_MAP: if (k < 2) t[k] = sphere[k]; break;
            case GL_REFLECTION_MAP: if (k < 3) t[k] = ref[k]; break;
            case GL_NORMAL_MAP: if (k < 3) t[k] = nr[k]; break;
            }
        }
        if (gc->t_used[u]) {
            float a = t[0], c = t[1], d = t[2], q = t[3];
            for (int k = 0; k < 4; k++)
                t[k] = m[k] * a + m[k + 4] * c + m[k + 8] * d + m[k + 12] * q;
        }
        to[0] = t[0];
        to[1] = t[1];
        if (dims == 3)
            to[2] = cube ? t[2] : t[3];
    }
}

/* colours and coordinates into the vertices */
static void attributes(const BATCH *b, int n, int base)
{
    const int step = chip.stride;
    BYTE *to = chip.vb + base * step;
    const BYTE *c = b->col;

    if (pipe & P_LIGHT) {
        BOOL cm = gc->s.on[E_COLOR_MATERIAL];
        const BYTE *np = b->nrm.p;
        const float *last = NULL;
        float nr[3] = { 0, 0, 1 };
        if (pipe & P_BACK && !backs)
            backs = get((MAX_IV + 4) * sizeof *backs);
        for (int i = 0; i < n; i++, to += step, np += b->nrm.stride) {
            HV *h = (HV *)to;
            const float *raw = (const float *)np;
            DWORD argb = b->argb;
            if (c) {
                argb = *(const DWORD *)c;
                c += b->cstride;
                if (b->rgba)
                    argb = (argb & 0xFF00FF00) | (argb >> 16 & 255) | (argb & 255) << 16;
            }
            if (!last || raw[0] != last[0] || raw[1] != last[1] || raw[2] != last[2])
                eye_normal(nr, raw);
            last = raw;
            if (cm)
                color_material(argb, 0);
            light(eyes ? eyes[i] : NULL, nr, 0, &h->color, &h->specular);
            if (pipe & P_BACK) {
                if (cm)
                    color_material(argb, 1);
                light(eyes[i], nr, 1, &backs[i][0], &backs[i][1]);
            }
        }
    } else if (!c) {
        DWORD argb = b->argb;
        for (int i = 0; i < n; i++, to += step) {
            ((HV *)to)->color = argb;
            ((HV *)to)->specular = 0xFF000000;
        }
    } else if (b->rgba) {
        for (int i = 0; i < n; i++, to += step, c += b->cstride) {
            DWORD v = *(const DWORD *)c;
            ((HV *)to)->color = (v & 0xFF00FF00) | (v >> 16 & 255) | (v & 255) << 16;
            ((HV *)to)->specular = 0xFF000000;
        }
    } else
        for (int i = 0; i < n; i++, to += step, c += b->cstride) {
            ((HV *)to)->color = *(const DWORD *)c;
            ((HV *)to)->specular = 0xFF000000;
        }
    if (pipe & P_FOG)
        for (int i = 0; i < n; i++) {
            HV *h = hv(base + i);
            DWORD f = fog_at(eyes[i][2]) << 24;
            h->specular = (h->specular & 0xFFFFFF) | f;
            if (pipe & P_BACK)
                backs[i][1] = (backs[i][1] & 0xFFFFFF) | f;
        }

    for (int k = 0; k < chip.stages; k++) {
        const BYTE *p = b->st[k].p;
        const int stride = b->st[k].stride;
        if (pipe & P_COORDS || chip.dims == 3 || b->st[k].size < 2) {
            make_coords(k, b, n, base);
            continue;
        }
        to = (BYTE *)(hv(base)->st + 2 * k);
        for (int i = 0; i < n; i++, to += step, p += stride) {
            DWORD s = ((const DWORD *)p)[0], t = ((const DWORD *)p)[1];
            ((DWORD *)to)[0] = s;
            ((DWORD *)to)[1] = t;
        }
    }
}

/* ------------------------------------- triangles that need more work */

/* a corner of a polygon that is being cut */
typedef struct {
    float c[4];                         /* clip space */
    float color[4], spec[4];            /* specular's alpha is the fog */
    float st[UNITS * 3];                /* as in the vertex: chip.sets * chip.dims */
} CORNER;

static int cur_base;                    /* where the piece's vertices are */
static int cur_top;                     /* the first free one behind them */

static void to_floats(float *f, DWORD c)
{
    for (int i = 0; i < 4; i++)
        f[i] = (float)(c >> 8 * i & 255);
}
static DWORD from_floats(const float *f)
{
    DWORD c = 0;
    for (int i = 0; i < 4; i++) {
        int v = iround(f[i]);
        c |= (DWORD)(v < 0 ? 0 : v > 255 ? 255 : v) << 8 * i;
    }
    return c;
}

static void corner_of(CORNER *k, int i, BOOL back, int colour_from)
{
    const HV *h = hv(cur_base + i), *hc = hv(cur_base + colour_from);
    DWORD f = pipe & P_FOG ? h->specular : 0xFF000000;
    CopyMemory(k->c, clip[i], 16);
    to_floats(k->color, back ? backs[colour_from][0] : hc->color);
    to_floats(k->spec, ((back ? backs[colour_from][1] : hc->specular) & 0xFFFFFF) | (f & 0xFF000000));
    for (int n = 0, all = chip.sets * chip.dims; n < UNITS * 3; n++)
        k->st[n] = n < all ? h->st[n] : 0;
}

static void between(CORNER *o, const CORNER *a, const CORNER *b, float t)
{
    const float *x = a->c, *y = b->c;
    float *z = o->c;
    for (int i = 0; i < (int)(sizeof *o / 4); i++)
        z[i] = x[i] + (y[i] - x[i]) * t;
}

/* cuts by all planes in bits; the corners left. The two buffers swap. */
static int cut(CORNER **poly, CORNER **spare, int n, DWORD bits)
{
    /* the sides of the window are the chip's work */
    for (int plane = 4; plane < 10 + CLIPS && n > 2; plane++) {
        DWORD bit = plane < 6 ? 1u << plane : plane < 10 ? (DWORD)C_GUARD : (DWORD)C_PLANE << (plane - 10);
        float d[24];
        int out = 0, m = 0;
        CORNER *p = *poly, *o = *spare;
        if (!(bits & bit))
            continue;
        for (int i = 0; i < n; i++) {
            const float *c = p[i].c;
            switch (plane) {
            case 4: d[i] = c[3] + c[2]; break;
            case 5: d[i] = c[3] - c[2]; break;
            case 6: d[i] = c[3] * gc->gx + c[0]; break;
            case 7: d[i] = c[3] * gc->gx - c[0]; break;
            case 8: d[i] = c[3] * gc->gy + c[1]; break;
            case 9: d[i] = c[3] * gc->gy - c[1]; break;
            default: {
                const float *e = gc->plane[plane - 10];
                d[i] = e[0] * c[0] + e[1] * c[1] + e[2] * c[2] + e[3] * c[3];
            }
            }
            out += d[i] < 0;
        }
        if (!out)
            continue;
        if (out == n)
            return 0;
        for (int i = 0; i < n; i++) {
            int k = i + 1 < n ? i + 1 : 0;
            if (d[i] >= 0)
                o[m++] = p[i];
            if ((d[i] >= 0) != (d[k] >= 0)) {
                /* from the inside out, so that neighbours get the same */
                if (d[i] >= 0)
                    between(&o[m++], &p[i], &p[k], d[i] / (d[i] - d[k]));
                else
                    between(&o[m++], &p[k], &p[i], d[k] / (d[k] - d[i]));
            }
        }
        n = m;
        *poly = o;
        *spare = p;
    }
    return n;
}

static int new_vertex(void)
{
    if (cur_top >= VB_SIZE) {
        chip_flush();                   /* the piece's own stay where they are */
        cur_top = cur_base + MAX_IV + 4 < VB_SIZE - 64 ? cur_base + MAX_IV + 4 : VB_SIZE - 64;
    }
    chip.nv = cur_top + 1;
    return cur_top++;
}
/* so many are to be behind each other without a flush between them */
static void room_for(int n)
{
    if (cur_top + n > VB_SIZE) {
        chip_flush();
        cur_top = cur_base + MAX_IV + 4 < VB_SIZE - 64 ? cur_base + MAX_IV + 4 : VB_SIZE - 64;
        chip.nv = cur_top;
    }
}

static int emit_corner(const CORNER *k)
{
    int i = new_vertex();
    HV *h = hv(i);
    place(h, k->c);
    h->color = from_floats(k->color);
    h->specular = from_floats(k->spec);
    for (int n = chip.sets * chip.dims; n--;)
        h->st[n] = k->st[n];
    return i;
}

static void put_triangle(int a, int b, int c)
{
    WORD *x = chip_triangles(1);
    x[0] = (WORD)a;
    x[1] = (WORD)b;
    x[2] = (WORD)c;
    chip.index = x + 3;
    if (chip.nv < cur_top)
        chip.nv = cur_top;
}

/* a line or a point as a rectangle, w and h to each side; the vertices are
 * of the vertex buffer */
static void put_quad(const HV *a, const HV *b, float dx, float dy)
{
    int n, turned;
    BYTE ab[2][VB_STRIDE];
    CopyMemory(ab[0], a, (DWORD)chip.stride);
    CopyMemory(ab[1], b, (DWORD)chip.stride);
    room_for(4);
    n = cur_top;
    for (int i = 0; i < 4; i++) {
        HV *h = hv(new_vertex());
        CopyMemory(h, ab[i == 1 || i == 2], (DWORD)chip.stride);
        h->x += i < 2 ? -dx : dx;
        h->y += i < 2 ? -dy : dy;
    }
    /* The states cull triangles by their direction: take the other one. */
    turned = ((b->x - a->x + 2 * dx) * dy > (b->y - a->y + 2 * dy) * dx) == (chip.cull == 1) ? 2 : 0;
    put_triangle(n, n + 1 + turned, n + 2);
    put_triangle(n, n + 2, n + 3 - turned);
}

static void put_line(const HV *a, const HV *b)
{
    float w = b->x - a->x, h = b->y - a->y, half = gc->s.line.width * 0.5f;
    if (half < 0.5f)
        half = 0.5f;
    if (fabs1(w) >= fabs1(h))
        put_quad(a, b, 0, half);
    else
        put_quad(a, b, half, 0);
}
/* a is of the vertex buffer */
static void put_point(const HV *a, float size)
{
    const float half = size * 0.5f, x0 = a->x - half, x1 = a->x + half, y0 = a->y - half, y1 = a->y + half;
    const int dwords = chip.stride / 4, turned = chip.cull == 1 ? 2 : 0;
    DWORD own[VB_STRIDE / 4], *to;
    WORD *x;
    int n;

    if (RARELY(cur_top + 4 > VB_SIZE)) {        /* what a is may go */
        CopyMemory(own, a, (DWORD)chip.stride);
        a = (const HV *)own;
        room_for(4);
    }
    n = cur_top;
    to = (DWORD *)hv(n);
    for (int i = 0; i < 4; i++, to += dwords) {
        HV *h = (HV *)to;
        for (int k = 2; k < dwords; k++)
            to[k] = ((const MOVED *)a)[k];
        h->x = i == 1 || i == 2 ? x1 : x0;
        h->y = i < 2 ? y0 : y1;
    }
    chip.nv = cur_top = n + 4;
    x = chip_triangles(2);
    x[0] = x[3] = (WORD)n;
    x[1] = (WORD)(n + 1 + turned);
    x[2] = x[4] = (WORD)(n + 2);
    x[5] = (WORD)(n + 3 - turned);
    chip.index = x + 6;
    if (chip.nv < cur_top)
        chip.nv = cur_top;
}

/* --------------------------------------- selection and feedback */

static void hit(const float *c)
{
    float z = c[3] != 0 ? c[2] / c[3] * gc->sz + gc->oz : 0;
    if (!gc->hit) {
        gc->hit = TRUE;
        gc->hitmin = gc->hitmax = z;
    }
    if (z < gc->hitmin) gc->hitmin = z;
    if (z > gc->hitmax) gc->hitmax = z;
}
static void feed(float f)
{
    if (gc->fbused < gc->fbsize)
        gc->fb[gc->fbused] = f;
    gc->fbused++;
}
static void feed_corner(const CORNER *k)
{
    HV h;
    place(&h, k->c);
    feed(h.x);
    feed((gc->win ? (float)gc->win->h : 0) - h.y);
    if (gc->fbtype != GL_2D)
        feed(h.z);
    if (gc->fbtype == GL_4D_COLOR_TEXTURE)
        feed(k->c[3]);
    if (gc->fbtype != GL_2D && gc->fbtype != GL_3D) {
        feed(k->color[2] / 255); feed(k->color[1] / 255); feed(k->color[0] / 255); feed(k->color[3] / 255);
    }
    if (gc->fbtype == GL_3D_COLOR_TEXTURE || gc->fbtype == GL_4D_COLOR_TEXTURE) {
        feed(k->st[0]); feed(k->st[1]); feed(0); feed(1);
    }
}
static void report(const CORNER *k, int n, GLenum token)
{
    if (gc->render == GL_SELECT) {
        for (int i = 0; i < n; i++)
            hit(k[i].c);
        return;
    }
    feed((float)token);
    if (token == GL_POLYGON_TOKEN)
        feed((float)n);
    for (int i = 0; i < n; i++)
        feed_corner(&k[i]);
}

/* in these modes the volume cuts here as well */
static int cut_all(CORNER **p, CORNER **o, int n)
{
    float gx = gc->gx, gy = gc->gy;
    gc->gx = gc->gy = 1;
    n = cut(p, o, n, 0xFFFF & ~((pipe & P_PLANES) ? 0u : (DWORD)C_PLANES));
    gc->gx = gx;
    gc->gy = gy;
    return n;
}

/* -------------------------------------------------- triangle by triangle */

static CORNER room[2][24];

/* by the triangle's direction, also with corners behind the eye */
static BOOL seen_from_behind(const float *A, const float *B, const float *C)
{
    float area = A[0] * (B[1] * C[3] - C[1] * B[3]) - B[0] * (A[1] * C[3] - C[1] * A[3]) + C[0] * (A[1] * B[3] - B[1] * A[3]);
    return ((gc->sx * gc->sy < 0) == (area > 0)) != (gc->s.polygon.face == GL_CCW);
}

/* for selection and feedback: a polygon in the program's order */
static void whole_polygon(const int *v, int n, int colour_from)
{
    CORNER *p = room[0], *o = room[1];
    GLenum f = gc->s.polygon.cull;
    BOOL back = seen_from_behind(clip[v[0]], clip[v[1]], clip[v[2]]);
    if (gc->s.on[E_CULL_FACE] && (f == GL_FRONT_AND_BACK || (f == GL_BACK) == back))
        return;
    for (int i = 0; i < n; i++)
        corner_of(&p[i], v[i], back && pipe & P_BACK, gc->s.light.shade == GL_FLAT ? colour_from : v[i]);
    n = cut_all(&p, &o, n);
    if (n > 2)
        report(p, n, GL_POLYGON_TOKEN);
}

/* a, b, c: the piece's vertices; the first gives the colour of flat ones.
 * edges: bits, which sides are of the program's polygon */
static void slow_triangle(int a, int b, int c, int edges)
{
    int code = codes[a] | codes[b] | codes[c], n = 3, face = 0, first;
    BOOL flat = gc->s.light.shade == GL_FLAT;
    CORNER *p = room[0], *o = room[1];

    if (codes[a] & codes[b] & codes[c] & C_REJECT)
        return;
    if (!(pipe & P_FACES)) {
        if (!(code & C_CUT)) {
            put_triangle(cur_base + a, cur_base + b, cur_base + c);
            return;
        }
        corner_of(&p[0], a, FALSE, a);
        corner_of(&p[1], b, FALSE, flat ? a : b);
        corner_of(&p[2], c, FALSE, flat ? a : c);
        n = cut(&p, &o, n, (DWORD)code);
    } else {
        const float *A = clip[a], *B = clip[b], *C = clip[c];
        BOOL back = seen_from_behind(A, B, C);
        GLenum f = gc->s.polygon.cull;
        face = back;
        if (gc->s.on[E_CULL_FACE] && (f == GL_FRONT_AND_BACK || (f == GL_BACK) == back))
            return;
        corner_of(&p[0], a, back && pipe & P_BACK, a);
        corner_of(&p[1], b, back && pipe & P_BACK, flat ? a : b);
        corner_of(&p[2], c, back && pipe & P_BACK, flat ? a : c);
        if (fill[face] != GL_FILL) {
            if (fill[face] == GL_LINE && code & C_CUT) {        /* each side as a line of its own */
                n = cut(&p, &o, n, (DWORD)code);
                edges = n == 3 ? edges : -1;
            }
            if (n < 3)
                return;
            room_for(n);
            first = cur_top;
            for (int i = 0; i < n; i++)
                emit_corner(&p[i]);
            for (int i = 0; i < n; i++)
                if (edges >> i & 1) {
                    if (fill[face] == GL_LINE)
                        put_line(hv(first + i), hv(first + (i + 1 < n ? i + 1 : 0)));
                    else if (!(code & C_CUT))
                        put_point(hv(first + i), gc->s.point.size);
                }
            return;
        }
        if (code & C_CUT)
            n = cut(&p, &o, n, (DWORD)code);
    }
    if (n < 3)
        return;
    room_for(n);
    first = cur_top;
    for (int i = 0; i < n; i++)
        emit_corner(&p[i]);
    for (int i = 1; i + 1 < n; i++)
        put_triangle(first, first + i, first + i + 1);
}

#define X(i) (x ? (int)x[i] : (i))
/* a whole one with corners that have to go: cheaper than its triangles. The
 * first corner gives the colour of flat ones. */
static void slow_polygon(const WORD *x, int n)
{
    CORNER *p = room[0], *o = room[1];
    int code = 0, all = ~0, first;
    for (int i = 0; i < n; i++) {
        code |= codes[X(i)];
        all &= codes[X(i)];
    }
    if (all & C_REJECT)
        return;
    for (int i = 0; i < n; i++)
        corner_of(&p[i], X(i), FALSE, X(gc->s.light.shade == GL_FLAT ? 0 : i));
    n = cut(&p, &o, n, (DWORD)code);
    if (n < 3)
        return;
    room_for(n);
    first = cur_top;
    for (int i = 0; i < n; i++)
        emit_corner(&p[i]);
    for (int i = 1; i + 1 < n; i++)
        put_triangle(first, first + i, first + i + 1);
}

static void slow_line(int a, int b)
{
    CORNER *p = room[0], *o = room[1];
    BOOL flat = gc->s.light.shade == GL_FLAT;
    int n = 2, code = codes[a] | codes[b];
    if (codes[a] & codes[b] & C_REJECT)
        return;
    corner_of(&p[0], a, FALSE, flat ? b : a);
    corner_of(&p[1], b, FALSE, b);
    if (code & C_CUT || gc->render != GL_RENDER) {      /* as a polygon that goes there and back */
        p[2] = p[1];
        n = gc->render != GL_RENDER ? cut_all(&p, &o, 3) : cut(&p, &o, 3, (DWORD)code);
        if (n < 2)
            return;
        /* the two ends that are farthest apart */
        for (int i = 1; i < n; i++)
            for (int k = 0; k < 4; k++)
                if (p[i].c[k] != p[0].c[k]) {
                    p[1] = p[i];
                    i = n;
                    break;
                }
    }
    if (gc->render != GL_RENDER) {
        report(p, 2, GL_LINE_TOKEN);
        return;
    }
    room_for(2);
    n = cur_top;
    emit_corner(&p[0]);
    emit_corner(&p[1]);
    put_line(hv(n), hv(n + 1));
}

static float point_size(int i)
{
    const float *a = gc->s.point.att;
    float size = gc->s.point.size;
    if ((a[1] != 0 || a[2] != 0 || a[0] != 1) && eyes) {
        float d = fsqrt(eyes[i][0] * eyes[i][0] + eyes[i][1] * eyes[i][1] + eyes[i][2] * eyes[i][2]);
        float q = a[0] + d * (a[1] + d * a[2]);
        size = q > 0 ? size * fsqrt(1 / q) : size;
        if (size < gc->s.point.min) size = gc->s.point.min;
        if (size > gc->s.point.max) size = gc->s.point.max;
    }
    if (size < 1)
        size = 1;
    return size;
}

static void one_point(int i)
{
    if (codes[i] & C_REJECT)
        return;
    if (gc->render != GL_RENDER) {
        CORNER k;
        corner_of(&k, i, FALSE, i);
        report(&k, 1, GL_POINT_TOKEN);
        return;
    }
    put_point(hv(cur_base + i), point_size(i));
}

/* --------------------------------------------------------- primitives */

/* x: numbers of vertices of the piece, or NULL: 0, 1, 2.. */

/* glEdgeFlag of the vertices, where the program gives it */
static const BYTE *flags;
static int flag_stride;
#define EDGE(i) (flags ? flags[X(i) * flag_stride] != 0 : 1)

static void slow_primitive(GLenum mode, const WORD *x, int n)
{
    int i;
    if (gc->render != GL_RENDER && mode >= GL_TRIANGLES) {
        int size = mode == GL_QUADS || mode == GL_QUAD_STRIP ? 4 : 3, step = mode == GL_TRIANGLES ? 3 : mode == GL_QUADS ? 4 : mode == GL_QUAD_STRIP ? 2 : 1;
        if (mode == GL_POLYGON && n <= 12)
            size = n;
        for (i = 0; i + size <= n && size > 2; i += step) {
            int v[12];
            for (int k = 0; k < size; k++)
                v[k] = X(i + k);
            if (mode == GL_TRIANGLE_STRIP && i & 1)
                v[0] = X(i + 1), v[1] = X(i);
            if (mode == GL_TRIANGLE_FAN || (mode == GL_POLYGON && size < n))
                v[0] = X(0);
            if (mode == GL_QUAD_STRIP)
                v[2] = X(i + 3), v[3] = X(i + 2);
            whole_polygon(v, size, mode == GL_POLYGON ? X(0) : X(i + size - 1));
            if (mode == GL_POLYGON && size == n)
                break;
        }
        return;
    }
    /* the corner whose colour counts comes first, as Direct3D has it */
    switch (mode) {
    case GL_POINTS:
        for (i = 0; i < n; i++)
            one_point(X(i));
        break;
    case GL_LINES:
        for (i = 0; i + 1 < n; i += 2)
            slow_line(X(i), X(i + 1));
        break;
    case GL_LINE_LOOP:
    case GL_LINE_STRIP:
        for (i = 0; i + 1 < n; i++)
            slow_line(X(i), X(i + 1));
        if (mode == GL_LINE_LOOP && n > 1)
            slow_line(X(n - 1), X(0));
        break;
    case GL_TRIANGLES:
        for (i = 0; i + 2 < n; i += 3) {
            if (!(pipe & P_FACES)) {    /* most of a mesh is not cut */
                const int most = (n - i) / 3 < 256 ? (n - i) / 3 : 256;
                WORD *o = chip_triangles(most);
                for (int k = 0; k < most; k++, i += 3) {
                    const int a = X(i + 2), b = X(i), c = X(i + 1);
                    if (codes[a] & codes[b] & codes[c] & C_REJECT)
                        continue;
                    if ((codes[a] | codes[b] | codes[c]) & C_CUT)
                        break;
                    o[0] = (WORD)(cur_base + a);
                    o[1] = (WORD)(cur_base + b);
                    o[2] = (WORD)(cur_base + c);
                    o += 3;
                }
                chip.index = o;
                if (chip.nv < cur_top)
                    chip.nv = cur_top;
                if (i + 2 >= n)
                    break;
            }
            slow_triangle(X(i + 2), X(i), X(i + 1), EDGE(i + 2) | EDGE(i) << 1 | EDGE(i + 1) << 2);
        }
        break;
    case GL_TRIANGLE_STRIP:
        for (i = 0; i + 2 < n; i++)
            if (i & 1)
                slow_triangle(X(i + 2), X(i + 1), X(i), 7);
            else
                slow_triangle(X(i + 2), X(i), X(i + 1), 7);
        break;
    case GL_TRIANGLE_FAN:
        for (i = 1; i + 1 < n; i++)
            slow_triangle(X(i + 1), X(0), X(i), 7);
        break;
    case GL_QUADS:
        for (i = 0; i + 3 < n; i += 4) {
            if (!chip.flat) {
                slow_triangle(X(i), X(i + 1), X(i + 2), EDGE(i) | EDGE(i + 1) << 1);
                slow_triangle(X(i), X(i + 2), X(i + 3), EDGE(i + 2) << 1 | EDGE(i + 3) << 2);
                continue;
            }
            slow_triangle(X(i + 3), X(i), X(i + 1), EDGE(i + 3) | EDGE(i) << 1);
            slow_triangle(X(i + 3), X(i + 1), X(i + 2), EDGE(i + 1) << 1 | EDGE(i + 2) << 2);
        }
        break;
    case GL_QUAD_STRIP:
        for (i = 0; i + 3 < n; i += 2) {
            if (!chip.flat) {
                slow_triangle(X(i), X(i + 1), X(i + 2), 5);
                slow_triangle(X(i + 2), X(i + 1), X(i + 3), 6);
                continue;
            }
            slow_triangle(X(i + 3), X(i + 2), X(i), 3);
            slow_triangle(X(i + 3), X(i), X(i + 1), 6);
        }
        break;
    case GL_POLYGON:
        if (n > 2 && n <= 12 && !(pipe & (P_FACES | P_PLANES))) {
            slow_polygon(x, n);
            break;
        }
        for (i = 1; i + 1 < n; i++)
            slow_triangle(X(0), X(i), X(i + 1), (i == 1 ? EDGE(0) : 0) | EDGE(i) << 1 | (i + 2 == n ? EDGE(i + 1) << 2 : 0));
        break;
    }
}

/* triangles as they are, nothing to cut */
static void quick_primitive(GLenum mode, const WORD *x, int n, int base)
{
    WORD *o;
    int t;                              /* triangles */

    switch (mode) {
    case GL_TRIANGLES: t = n / 3; break;
    case GL_QUADS: t = n / 4 * 2; break;
    case GL_QUAD_STRIP: t = n < 4 ? 0 : (n - 2) / 2 * 2; break;
    default: t = n - 2;
    }
    if (t <= 0)
        return;
    for (int at = 0; at < t;) {
        int part = t - at < 2048 ? t - at : 2048, end = at + part;
        o = chip_triangles(part);
#define P(i) (WORD)(base + X(i))
#define T(a, b, c) o[0] = P(a), o[1] = P(b), o[2] = P(c), o += 3
        switch (mode) {
        case GL_TRIANGLES:
            for (int i = 3 * at; i < 3 * end; i += 3)
                T(i + 2, i, i + 1);
            break;
        case GL_TRIANGLE_STRIP:
            for (int i = at; i < end; i++)
                if (i & 1)
                    T(i + 2, i + 1, i);
                else
                    T(i + 2, i, i + 1);
            break;
        case GL_TRIANGLE_FAN:
            for (int i = at + 1; i <= end; i++)
                T(i + 1, 0, i);
            break;
        case GL_QUADS:
            /* the usual diagonal, but the last corner first for its colour */
            if (!chip.flat)
                for (int i = 2 * at; i < 2 * end; i += 4) {
                    T(i, i + 1, i + 2);
                    T(i, i + 2, i + 3);
                }
            else
              for (int i = 2 * at; i < 2 * end; i += 4) {
                T(i + 3, i, i + 1);
                T(i + 3, i + 1, i + 2);
            }
            break;
        case GL_QUAD_STRIP:
            if (!chip.flat)
                for (int i = at; i < end; i += 2) {
                    T(i, i + 1, i + 2);
                    T(i + 2, i + 1, i + 3);
                }
            else
              for (int i = at; i < end; i += 2) {
                T(i + 3, i + 2, i);
                T(i + 3, i, i + 1);
            }
            break;
        case GL_POLYGON:
            for (int i = at + 1; i <= end; i++)
                T(0, i, i + 1);
            break;
        }
#undef T
#undef P
        chip.index = o;
        at = end;
    }
}

static void quick_lines(GLenum mode, const WORD *x, int n, int base)
{
    int step = mode == GL_LINES ? 2 : 1, end = mode == GL_LINE_LOOP ? n : n - 1, count = n < 2 ? 0 : mode == GL_LINES ? n / 2 : end;
    WORD *o = count ? chip_lines(count) : NULL;
    for (int i = 0; i < end && count; i += step, o += 2) {
        o[0] = (WORD)(base + X(i + 1 < n ? i + 1 : 0));         /* the second one's colour counts */
        o[1] = (WORD)(base + X(i));
    }
}

/* a piece of a primitive: nv vertices, n of them or of the numbers x to draw */
static void draw(GLenum mode, const BATCH *b, int nv, const WORD *x, int n)
{
    DWORD c;
    BOOL thin = mode <= GL_LINE_STRIP;

    if (nv <= 0 || !ready(b->varies))
        return;
    layout(mode, b->has_rq);
    cur_base = chip.nv;
    if (cur_base + nv + 64 > VB_SIZE) {
        chip_flush();
        cur_base = 0;
    }
    c = positions(&b->pos, nv, hv(cur_base));
    if (c >> 16 & C_REJECT && gc->render == GL_RENDER && !(pipe & P_PLANES))
        return;
    if (pipe & (P_LIGHT | P_FOG | P_COORDS) || (thin && mode == GL_POINTS))
        eye_positions(&b->pos, nv);
    if (pipe & P_PLANES) {
        for (int i = 0; i < nv; i++)
            for (int k = 0; k < CLIPS; k++) {
                const float *e = gc->plane[k], *v = clip[i];
                if (gc->s.on[E_CLIP0 + k] && e[0] * v[0] + e[1] * v[1] + e[2] * v[2] + e[3] * v[3] < 0)
                    codes[i] |= (WORD)(C_PLANE << k);
            }
        c |= C_PLANES;
    }
    attributes(b, nv, cur_base);
    chip.nv = cur_top = cur_base + nv;
    if (LIKELY(!thin && !(c & C_CUT) && !(pipe & P_FACES) && gc->render == GL_RENDER)) {
        quick_primitive(mode, x, n, cur_base);
        if (!chip.nv)                   /* it went out in two halves */
            chip.nv = cur_top;
        return;
    }
    if (thin && mode != GL_POINTS && !(c & C_CUT) && gc->render == GL_RENDER && gc->s.line.width < 1.5f) {
        quick_lines(mode, x, n, cur_base);
        return;
    }
    slow_primitive(mode, x, n);
}

/* ------------------------------------------------------ glBegin, glEnd */

static void iv_batch(BATCH *b)
{
    const BYTE *p = (const BYTE *)iv;
    b->rgba = FALSE;
    b->pos = (ATTR){ p, sizeof(IV), 3 };
    b->col = (const BYTE *)&iv->argb;
    b->cstride = sizeof(IV);
    for (int k = 0; k < chip.stages; k++) {
        const int u = chip.unit[k];
        b->st[k] = (ATTR){ (const BYTE *)(u ? iv->more[u - 1] : &iv->s), sizeof(IV), 2 };
        b->rq[k] = (ATTR){ gc->has_rq ? (const BYTE *)iv->rq[u] : NULL, sizeof(IV), 2 };
    }
    b->nrm = (ATTR){ (const BYTE *)&iv->nx, sizeof(IV), 3 };
    b->has_rq = gc->has_rq;
}

static BYTE has_w;                      /* some vertex had one that is not 1 */

static void draw_iv(GLenum mode, int n)
{
    BATCH b;
    if (gc->dirty & D_DRAW && !ready(gc->varies))      /* which texture is where */
        return;
    iv_batch(&b);
    flags = (const BYTE *)&iv->edge;
    flag_stride = sizeof(IV);
    if (has_w)
        b.pos.size = 4;
    b.varies = gc->varies != 0;
    if (!b.varies && !(gc->s.on[E_LIGHTING])) {
        b.col = NULL;
        b.argb = gc->first_argb;
    }
    draw(mode, &b, n, NULL, n);
    flags = NULL;
}

API(void, Begin)(GLenum mode)
{
    if (gc->prim != OUTSIDE)
        FAIL(GL_INVALID_OPERATION);
    if (mode > GL_POLYGON)
        FAIL(GL_INVALID_ENUM);
    if (gc->dirty & D_DRAW)
        ready(FALSE);
    if (gc->dirty & (D_PIPE | D_LIGHT | D_MATRIX | D_VIEW))
        choose();
    {
        DWORD r = 0, q = 0;             /* anything but 0 and 1 */
        for (int u = 0; u < UNITS; u++) {
            const MOVED *s = (const MOVED *)gc->st[u];
            r |= s[2];
            q |= s[3] ^ 0x3F800000;
        }
        gc->has_rq = (BYTE)(!(r << 1) ? !q ? 0 : 2 : !q ? 1 : 3);
    }
    gc->more = (BYTE)((pipe & (P_LIGHT | P_COORDS) ? MORE_N : 0) | (gc->has_rq ? MORE_RQ : 0) |
                      (chip.unit[0] > 0 || chip.stages > 1 ? MORE_ST : 0));
    gc->next = iv;
    gc->varies = 0;
    gc->first_argb = gc->argb;
    has_w = 0;
    gc->loop = 0;
    gc->prim = (int)mode;
}

/* The buffer is full: draws what is complete and keeps what the rest needs. */
void vertex_out(void)
{
    GLenum mode = (GLenum)gc->prim;
    int n = MAX_IV, keep = 0, from;
    static IV saved[4];

    switch (mode) {
    case GL_POINTS: break;
    case GL_LINES: break;               /* MAX_IV divides by 2 and 4 */
    case GL_LINE_LOOP:
        if (!gc->loop)
            iv[MAX_IV + 3] = iv[0];     /* glEnd closes it */
        gc->loop = 1;
        mode = GL_LINE_STRIP;
        keep = 1;
        break;
    case GL_LINE_STRIP: keep = 1; break;
    case GL_TRIANGLES: keep = n % 3; n -= keep; break;
    case GL_TRIANGLE_STRIP: case GL_QUAD_STRIP: keep = 2; break;        /* n is even: the direction stays */
    case GL_QUADS: break;
    default: keep = 1;                  /* and the first one */
    }
    from = MAX_IV - keep;
    CopyMemory(saved, iv + from, (DWORD)keep * sizeof *saved);
    draw_iv(mode, n);
    if (mode == GL_TRIANGLE_FAN || mode == GL_POLYGON) {
        iv[1] = saved[0];
        gc->next = iv + 2;
    } else {
        CopyMemory(iv, saved, (DWORD)keep * sizeof *saved);
        gc->next = iv + keep;
    }
}

API(void, End)(void)
{
    int n;
    GLenum mode = (GLenum)gc->prim;
    if (gc->prim == OUTSIDE)
        FAIL(GL_INVALID_OPERATION);
    n = (int)(gc->next - iv);
    if (gc->loop) {
        *gc->next = iv[MAX_IV + 3];
        n++;
        mode = GL_LINE_STRIP;
    }
    gc->prim = OUTSIDE;
    if (n)
        draw_iv(mode, n);
    gc->next = iv;
}

static inline void vertex(float x, float y, float z)
{
    IV *v = gc->next;
    if (RARELY(gc->prim == OUTSIDE))
        return;
    v->x = x;
    v->y = y;
    v->z = z;
    v->w = 1;
    v->argb = gc->argb;
    gc->varies |= gc->argb ^ gc->first_argb;
    ((MOVED *)v)[5] = ((const MOVED *)gc->st[0])[0];
    ((MOVED *)v)[6] = ((const MOVED *)gc->st[0])[1];
    v->edge = gc->edge;
    if (RARELY(gc->more)) {
        const MOVED *s = (const MOVED *)gc->st;
        MOVED *o = (MOVED *)v;
        if (gc->more & MORE_ST) {
            o[8] = s[4]; o[9] = s[5];
            o[10] = s[8]; o[11] = s[9];
        }
        if (gc->more & MORE_RQ) {
            o[12] = s[2]; o[13] = s[3];
            o[14] = s[6]; o[15] = s[7];
            o[16] = s[10]; o[17] = s[11];
        }
        if (gc->more & MORE_N) {
            const MOVED *n = (const MOVED *)gc->normal;
            o[18] = n[0]; o[19] = n[1]; o[20] = n[2];
        }
    }
    gc->next = ++v;
    if (RARELY(v == gc->last))
        vertex_out();
}
static void vertex4(float x, float y, float z, float w)
{
    if (gc->prim == OUTSIDE)
        return;
    if (w != 1)
        has_w = 1;
    gc->next->w = w;
    /* vertex() writes 1 */
    {
        IV *v = gc->next;
        IV *full = gc->last;
        gc->last = NULL;
        vertex(x, y, z);
        gc->last = full;
        v->w = w;
        if (gc->next == full)
            vertex_out();
    }
}

#define V2(suffix, type) \
    API(void, Vertex2##suffix)(type x, type y) { vertex((float)x, (float)y, 0); } \
    API(void, Vertex2##suffix##v)(const type *v) { vertex((float)v[0], (float)v[1], 0); } \
    API(void, Vertex3##suffix)(type x, type y, type z) { vertex((float)x, (float)y, (float)z); } \
    API(void, Vertex3##suffix##v)(const type *v) { vertex((float)v[0], (float)v[1], (float)v[2]); } \
    API(void, Vertex4##suffix)(type x, type y, type z, type w) { vertex4((float)x, (float)y, (float)z, (float)w); } \
    API(void, Vertex4##suffix##v)(const type *v) { vertex4((float)v[0], (float)v[1], (float)v[2], (float)v[3]); }
V2(d, GLdouble) V2(f, GLfloat) V2(i, GLint) V2(s, GLshort)

/* ----------------------------------------------------- current values */

static inline void color4f(float r, float g, float b, float a)
{
    float *c = gc->color;
    const BITS *had = (const BITS *)c;
    const BITS R = { r }, G = { g }, B = { b }, A = { a };
    if (had[0].d == R.d && had[1].d == G.d && had[2].d == B.d && had[3].d == A.d && gc->color_exact)
        return;                         /* programs often repeat it */
    c[0] = r; c[1] = g; c[2] = b; c[3] = a;
    gc->color_exact = 1;
    gc->argb = pack_argb(r, g, b, a);
}
static inline void color4b(DWORD r, DWORD g, DWORD b, DWORD a)
{
    gc->argb = (a & 255) << 24 | (r & 255) << 16 | (g & 255) << 8 | (b & 255);
    gc->color_exact = 0;
}
#define COLORS(suffix, type, set, one, to) \
    API(void, Color3##suffix)(type r, type g, type b) { set(to(r), to(g), to(b), one); } \
    API(void, Color3##suffix##v)(const type *v) { set(to(v[0]), to(v[1]), to(v[2]), one); } \
    API(void, Color4##suffix)(type r, type g, type b, type a) { set(to(r), to(g), to(b), to(a)); } \
    API(void, Color4##suffix##v)(const type *v) { set(to(v[0]), to(v[1]), to(v[2]), to(v[3])); }
#define SAME(v) (v)
#define FLOAT(v) ((float)(v))
#define FROM_B(v) ((2.0f * (float)(v) + 1.0f) * (1.0f / 255))
#define FROM_S(v) ((2.0f * (float)(v) + 1.0f) * (1.0f / 65535))
#define FROM_I(v) ((float)((2.0 * (v) + 1.0) * (1.0 / 4294967295.0)))
#define FROM_UI(v) ((float)((double)(v) * (1.0 / 4294967295.0)))
#define FROM_US(v) ((float)(v) * (1.0f / 65535))
COLORS(f, GLfloat, color4f, 1.0f, SAME)
COLORS(d, GLdouble, color4f, 1.0f, FLOAT)
API(void, Color3ub)(GLubyte r, GLubyte g, GLubyte b) { color4b(r, g, b, 255); }
API(void, Color3ubv)(const GLubyte *v) { color4b(v[0], v[1], v[2], 255); }
API(void, Color4ub)(GLubyte r, GLubyte g, GLubyte b, GLubyte a) { color4b(r, g, b, a); }
API(void, Color4ubv)(const GLubyte *v)
{
    const DWORD c = *(const MOVED *)v;
    gc->argb = (c & 0xFF00FF00) | (c & 255) << 16 | (c >> 16 & 255);
    gc->color_exact = 0;
}
COLORS(b, GLbyte, color4f, 1.0f, FROM_B)
COLORS(s, GLshort, color4f, 1.0f, FROM_S)
COLORS(i, GLint, color4f, 1.0f, FROM_I)
COLORS(us, GLushort, color4f, 1.0f, FROM_US)
COLORS(ui, GLuint, color4f, 1.0f, FROM_UI)

static inline void normal(float x, float y, float z)
{
    gc->normal[0] = x;
    gc->normal[1] = y;
    gc->normal[2] = z;
}
#define NORMALS(suffix, type, to) \
    API(void, Normal3##suffix)(type x, type y, type z) { normal(to(x), to(y), to(z)); } \
    API(void, Normal3##suffix##v)(const type *v) { normal(to(v[0]), to(v[1]), to(v[2])); }
NORMALS(f, GLfloat, SAME) NORMALS(d, GLdouble, FLOAT) NORMALS(b, GLbyte, FROM_B) NORMALS(s, GLshort, FROM_S) NORMALS(i, GLint, FROM_I)

static inline void coord2(int u, float s, float t)
{
    float *c = gc->st[u];
    c[0] = s;
    c[1] = t;
    c[2] = 0;
    c[3] = 1;
}
static void coord4(int u, float s, float t, float r, float q)
{
    float *c = gc->st[u];
    c[0] = s; c[1] = t; c[2] = r; c[3] = q;
    if (q != 1 || r != 0) {
        if (gc->prim != OUTSIDE && !(gc->more & MORE_RQ)) {     /* those before had 0 and 1 */
            for (IV *v = iv; v < gc->next; v++)
                for (int k = 0; k < UNITS; k++)
                    v->rq[k][0] = 0, v->rq[k][1] = 1;
            gc->more |= MORE_RQ;
        }
        gc->has_rq |= (BYTE)((r != 0) | (q != 1) << 1);
    }
}
#define COORDS(suffix, type) \
    API(void, TexCoord1##suffix)(type s) { coord2(0, (float)s, 0); } \
    API(void, TexCoord1##suffix##v)(const type *v) { coord2(0, (float)v[0], 0); } \
    API(void, TexCoord2##suffix)(type s, type t) { coord2(0, (float)s, (float)t); } \
    API(void, TexCoord2##suffix##v)(const type *v) { coord2(0, (float)v[0], (float)v[1]); } \
    API(void, TexCoord3##suffix)(type s, type t, type r) { coord4(0, (float)s, (float)t, (float)r, 1); } \
    API(void, TexCoord3##suffix##v)(const type *v) { coord4(0, (float)v[0], (float)v[1], (float)v[2], 1); } \
    API(void, TexCoord4##suffix)(type s, type t, type r, type q) { coord4(0, (float)s, (float)t, (float)r, (float)q); } \
    API(void, TexCoord4##suffix##v)(const type *v) { coord4(0, (float)v[0], (float)v[1], (float)v[2], (float)v[3]); } \
    API(void, MultiTexCoord1##suffix##ARB)(GLenum u, type s) { if (UNIT_OK(u)) coord2(UNIT_OF(u), (float)s, 0); } \
    API(void, MultiTexCoord1##suffix##vARB)(GLenum u, const type *v) { if (UNIT_OK(u)) coord2(UNIT_OF(u), (float)v[0], 0); } \
    API(void, MultiTexCoord2##suffix##ARB)(GLenum u, type s, type t) { if (UNIT_OK(u)) coord2(UNIT_OF(u), (float)s, (float)t); } \
    API(void, MultiTexCoord2##suffix##vARB)(GLenum u, const type *v) { if (UNIT_OK(u)) coord2(UNIT_OF(u), (float)v[0], (float)v[1]); } \
    API(void, MultiTexCoord3##suffix##ARB)(GLenum u, type s, type t, type r) \
        { if (UNIT_OK(u)) coord4(UNIT_OF(u), (float)s, (float)t, (float)r, 1); } \
    API(void, MultiTexCoord3##suffix##vARB)(GLenum u, const type *v) \
        { if (UNIT_OK(u)) coord4(UNIT_OF(u), (float)v[0], (float)v[1], (float)v[2], 1); } \
    API(void, MultiTexCoord4##suffix##ARB)(GLenum u, type s, type t, type r, type q) \
        { if (UNIT_OK(u)) coord4(UNIT_OF(u), (float)s, (float)t, (float)r, (float)q); } \
    API(void, MultiTexCoord4##suffix##vARB)(GLenum u, const type *v) \
        { if (UNIT_OK(u)) coord4(UNIT_OF(u), (float)v[0], (float)v[1], (float)v[2], (float)v[3]); }
/* GL_TEXTURE0_ARB is 84C0h, GL_TEXTURE0_SGIS 835Eh */
#define UNIT_OF(u) ((int)((u) - ((u) >= GL_TEXTURE0_ARB ? GL_TEXTURE0_ARB : 0x835E)))
#define UNIT_OK(u) ((u) - GL_TEXTURE0_ARB < UNITS || (u) - 0x835E < 2)
COORDS(f, GLfloat) COORDS(d, GLdouble) COORDS(i, GLint) COORDS(s, GLshort)

API(void, EdgeFlag)(GLboolean f) { gc->edge = f; }
API(void, EdgeFlagv)(const GLboolean *f) { gc->edge = *f; }
/* No format has colours by number. */
#define INDICES(suffix, type) \
    API(void, Index##suffix)(type c) { gc->s.cur.index = (float)c; } \
    API(void, Index##suffix##v)(const type *c) { gc->s.cur.index = (float)*c; }
INDICES(d, GLdouble) INDICES(f, GLfloat) INDICES(i, GLint) INDICES(s, GLshort) INDICES(ub, GLubyte)

API(void, Rectf)(GLfloat x1, GLfloat y1, GLfloat x2, GLfloat y2)
{
    OUT_OF_PRIM();
    gl_Begin(GL_POLYGON);
    vertex(x1, y1, 0);
    vertex(x2, y1, 0);
    vertex(x2, y2, 0);
    vertex(x1, y2, 0);
    gl_End();
}
API(void, Rectfv)(const GLfloat *a, const GLfloat *b) { gl_Rectf(a[0], a[1], b[0], b[1]); }
#define RECTS(suffix, type) \
    API(void, Rect##suffix)(type a, type b, type c, type d) { gl_Rectf((float)a, (float)b, (float)c, (float)d); } \
    API(void, Rect##suffix##v)(const type *a, const type *b) { gl_Rectf((float)a[0], (float)a[1], (float)b[0], (float)b[1]); }
RECTS(d, GLdouble) RECTS(i, GLint) RECTS(s, GLshort)

/* ------------------------------------------------------------- arrays */

static int type_bytes(GLenum t)
{
    switch (t) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: return 2;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: return 4;
    case GL_DOUBLE: return 8;
    }
    return 0;
}

static void set_array(ARRAY *a, int least, int most, int size, GLenum type, int stride, const void *p)
{
    if (size < least || size > most || stride < 0)
        FAIL(GL_INVALID_VALUE);
    if (!type_bytes(type))
        FAIL(GL_INVALID_ENUM);
    a->size = size;
    a->type = type;
    a->stride = stride;
    a->p = p;
}
API(void, VertexPointer)(GLint size, GLenum type, GLsizei stride, const GLvoid *p) { set_array(&gc->vertex, 2, 4, size, type, stride, p); }
API(void, NormalPointer)(GLenum type, GLsizei stride, const GLvoid *p) { set_array(&gc->normals, 3, 3, 3, type, stride, p); }
API(void, ColorPointer)(GLint size, GLenum type, GLsizei stride, const GLvoid *p) { set_array(&gc->colors, 3, 4, size, type, stride, p); }
API(void, IndexPointer)(GLenum type, GLsizei stride, const GLvoid *p) { set_array(&gc->indices, 1, 1, 1, type, stride, p); }
API(void, TexCoordPointer)(GLint size, GLenum type, GLsizei stride, const GLvoid *p)
{
    set_array(&gc->coords[gc->client], 1, 4, size, type, stride, p);
}
API(void, EdgeFlagPointer)(GLsizei stride, const GLvoid *p) { set_array(&gc->edges, 1, 1, 1, GL_UNSIGNED_BYTE, stride, p); }

static void turn_array(GLenum which, BOOL on)
{
    OUT_OF_PRIM();
    switch (which) {
    case GL_VERTEX_ARRAY: gc->vertex.on = on; break;
    case GL_NORMAL_ARRAY: gc->normals.on = on; break;
    case GL_COLOR_ARRAY: gc->colors.on = on; break;
    case GL_INDEX_ARRAY: gc->indices.on = on; break;
    case GL_TEXTURE_COORD_ARRAY: gc->coords[gc->client].on = on; break;
    case GL_EDGE_FLAG_ARRAY: gc->edges.on = on; break;
    default: error(GL_INVALID_ENUM);
    }
}
API(void, EnableClientState)(GLenum a) { turn_array(a, TRUE); }
API(void, DisableClientState)(GLenum a) { turn_array(a, FALSE); }

API(void, InterleavedArrays)(GLenum f, GLsizei stride, const GLvoid *q)
{
    static const struct { BYTE t, c, n, v, ct, pc, pn, pv, s; } k[14] = {
        { 0, 0, 0, 2, 0, 0, 0, 0, 8 }, { 0, 0, 0, 3, 0, 0, 0, 0, 12 }, { 0, 4, 0, 2, 1, 0, 0, 4, 12 }, { 0, 4, 0, 3, 1, 0, 0, 4, 16 },
        { 0, 3, 0, 3, 0, 0, 0, 12, 24 }, { 0, 0, 1, 3, 0, 0, 0, 12, 24 }, { 0, 4, 1, 3, 0, 0, 16, 28, 40 }, { 2, 0, 0, 3, 0, 0, 0, 8, 20 },
        { 4, 0, 0, 4, 0, 0, 0, 16, 32 }, { 2, 4, 0, 3, 1, 8, 0, 12, 24 }, { 2, 3, 0, 3, 0, 8, 0, 20, 32 }, { 2, 0, 1, 3, 0, 0, 8, 20, 32 },
        { 2, 4, 1, 3, 0, 8, 24, 36, 48 }, { 4, 4, 1, 4, 0, 16, 32, 44, 60 } };
    const BYTE *p = q;
    int i = (int)(f - GL_V2F);
    OUT_OF_PRIM();
    if (i < 0 || i > 13)
        FAIL(GL_INVALID_ENUM);
    if (stride < 0)
        FAIL(GL_INVALID_VALUE);
    if (!stride)
        stride = k[i].s;
    gc->edges.on = gc->indices.on = FALSE;
    if ((gc->coords[gc->client].on = k[i].t != 0))
        gl_TexCoordPointer(k[i].t, GL_FLOAT, stride, p);
    if ((gc->colors.on = k[i].c != 0))
        gl_ColorPointer(k[i].c, k[i].ct ? GL_UNSIGNED_BYTE : GL_FLOAT, stride, p + k[i].pc);
    if ((gc->normals.on = k[i].n != 0))
        gl_NormalPointer(GL_FLOAT, stride, p + k[i].pn);
    gc->vertex.on = TRUE;
    gl_VertexPointer(k[i].v, GL_FLOAT, stride, p + k[i].pv);
}

static float element(const ARRAY *a, const BYTE *p, int k, BOOL norm)
{
    switch (a->type) {
    case GL_FLOAT: return ((const float *)p)[k];
    case GL_DOUBLE: return (float)((const double *)p)[k];
    case GL_UNSIGNED_BYTE: return norm ? to_unit(p[k]) : (float)p[k];
    case GL_BYTE: return norm ? FROM_B(((const signed char *)p)[k]) : (float)((const signed char *)p)[k];
    case GL_SHORT: return norm ? FROM_S(((const short *)p)[k]) : (float)((const short *)p)[k];
    case GL_UNSIGNED_SHORT: return norm ? FROM_US(((const WORD *)p)[k]) : (float)((const WORD *)p)[k];
    case GL_INT: return norm ? FROM_I(((const int *)p)[k]) : (float)((const int *)p)[k];
    case GL_UNSIGNED_INT: return norm ? FROM_UI(((const DWORD *)p)[k]) : (float)((const DWORD *)p)[k];
    }
    return 0;
}
static int step_of(const ARRAY *a) { return a->stride ? a->stride : a->size * type_bytes(a->type); }

void fetch(int i, ELEMENT *e)
{
    static const float ends[4] = { 0, 0, 0, 1 };
    const struct { const ARRAY *a; float *to; int n; BOOL norm; } part[] = {
        { &gc->vertex, e->pos, 4, FALSE }, { &gc->colors, e->color, 4, TRUE }, { &gc->normals, e->normal, 3, TRUE },
        { &gc->coords[0], e->st[0], 4, FALSE }, { &gc->coords[1], e->st[1], 4, FALSE },
        { &gc->coords[2], e->st[2], 4, FALSE } };
    for (int k = 0; k < COUNT(part); k++) {
        const ARRAY *a = part[k].a;
        const BYTE *p = a->p + i * step_of(a);
        if (a->on)
            for (int j = 0; j < part[k].n; j++)
                part[k].to[j] = j < a->size ? element(a, p, j, part[k].norm) : ends[j];
    }
    if (gc->edges.on)
        e->edge = gc->edges.p[i * step_of(&gc->edges)];
}

/* the current values as element i of the arrays has them, without a vertex */
static void element_values(int i)
{
    if (gc->normals.on) {
        const BYTE *p = gc->normals.p + i * step_of(&gc->normals);
        for (int k = 0; k < 3; k++)
            gc->normal[k] = element(&gc->normals, p, k, TRUE);
    }
    if (gc->colors.on) {
        const BYTE *p = gc->colors.p + i * step_of(&gc->colors);
        if (gc->colors.type == GL_UNSIGNED_BYTE)
            color4b(p[0], p[1], p[2], gc->colors.size == 4 ? p[3] : 255);
        else
            color4f(element(&gc->colors, p, 0, TRUE), element(&gc->colors, p, 1, TRUE), element(&gc->colors, p, 2, TRUE),
                    gc->colors.size == 4 ? element(&gc->colors, p, 3, TRUE) : 1);
    }
    for (int u = 0; u < UNITS; u++)
        if (gc->coords[u].on) {
            const ARRAY *a = &gc->coords[u];
            const BYTE *p = a->p + i * step_of(a);
            coord4(u, element(a, p, 0, FALSE), a->size > 1 ? element(a, p, 1, FALSE) : 0,
                   a->size > 2 ? element(a, p, 2, FALSE) : 0, a->size > 3 ? element(a, p, 3, FALSE) : 1);
        }
    if (gc->edges.on)
        gc->edge = gc->edges.p[i * step_of(&gc->edges)];
}

API(void, ArrayElement)(GLint i)
{
    element_values(i);
    if (gc->vertex.on) {
        const ARRAY *a = &gc->vertex;
        const BYTE *p = a->p + i * step_of(a);
        float x = element(a, p, 0, FALSE), y = element(a, p, 1, FALSE), z = a->size > 2 ? element(a, p, 2, FALSE) : 0;
        if (a->size > 3)
            vertex4(x, y, z, element(a, p, 3, FALSE));
        else
            vertex(x, y, z);
    }
}

/* the arrays from element `from` as they lie in memory; FALSE: some have
 * numbers of another kind */
static BOOL array_batch(BATCH *b, int from)
{
    const ARRAY *a = &gc->vertex;
    BOOL lit_ = pipe & P_LIGHT || pipe & P_COORDS;
    ZeroMemory(b, sizeof *b);
    if (a->type != GL_FLOAT)
        return FALSE;
    b->pos = (ATTR){ a->p + from * step_of(a), step_of(a), a->size };
    if (gc->colors.on) {
        a = &gc->colors;
        if (a->type != GL_UNSIGNED_BYTE || a->size != 4)
            return FALSE;
        b->col = a->p + from * step_of(a);
        b->cstride = step_of(a);
        b->rgba = b->varies = TRUE;
    } else
        b->argb = gc->argb;
    if (lit_) {
        a = &gc->normals;
        if (a->on) {
            if (a->type != GL_FLOAT)
                return FALSE;
            b->nrm = (ATTR){ a->p + from * step_of(a), step_of(a), 3 };
        } else
            b->nrm = (ATTR){ (const BYTE *)gc->normal, 0, 3 };
    }
    for (int k = 0; k < chip.stages; k++) {
        const int u = chip.unit[k];
        a = &gc->coords[u];
        if (a->on) {
            if (a->type != GL_FLOAT)
                return FALSE;
            b->st[k] = (ATTR){ a->p + from * step_of(a), step_of(a), a->size };
            b->has_rq |= a->size > 3 ? 3 : a->size > 2;
        } else {
            b->st[k] = (ATTR){ (const BYTE *)gc->st[u], 0, 4 };
            b->has_rq |= (BYTE)((gc->st[u][2] != 0) | (gc->st[u][3] != 1) << 1);
        }
    }
    return TRUE;
}

/* one element after another through glBegin's buffer */
static void by_elements(GLenum mode, int n, const DWORD *x, int first)
{
    DWORD had = gc->argb, edge = gc->edge;
    float color[4], nr[3], st[UNITS][4];
    BYTE exact = gc->color_exact;
    CopyMemory(color, gc->color, 16);
    CopyMemory(nr, gc->normal, 12);
    CopyMemory(st, gc->st, sizeof st);
    gl_Begin(mode);
    for (int i = 0; i < n; i++)
        gl_ArrayElement(x ? (GLint)x[i] : first + i);
    gl_End();
    gc->argb = had;
    gc->edge = edge;
    gc->color_exact = exact;
    CopyMemory(gc->color, color, 16);
    CopyMemory(gc->normal, nr, 12);
    CopyMemory(gc->st, st, sizeof st);
}

/* before arrays are looked at: which textures there are */
static BOOL arrays_ready(GLenum mode)
{
    if (gc->prim != OUTSIDE) {
        error(GL_INVALID_OPERATION);
        return FALSE;
    }
    if (mode > GL_POLYGON) {
        error(GL_INVALID_ENUM);
        return FALSE;
    }
    return gc->vertex.on && ready(gc->colors.on);
}

API(void, DrawArrays)(GLenum mode, GLint first, GLsizei n)
{
    BATCH b;
    if (n < 0)
        FAIL(GL_INVALID_VALUE);
    if (!arrays_ready(mode))
        return;
    if (n > MAX_IV && mode == GL_TRIANGLES) {
        for (int at = 0; at < n; at += MAX_IV / 3 * 3)
            gl_DrawArrays(mode, first + at, n - at < MAX_IV / 3 * 3 ? n - at : MAX_IV / 3 * 3);
        return;
    }
    if (n > MAX_IV || !array_batch(&b, first)) {
        by_elements(mode, n, NULL, first);
        return;
    }
    draw(mode, &b, n, NULL, n);
}

static WORD numbers[3 * MAX_IV];

API(void, DrawElements)(GLenum mode, GLsizei n, GLenum type, const GLvoid *q)
{
    DWORD low = 0xFFFFFFFF, high = 0;
    BATCH b;
    if (n < 0)
        FAIL(GL_INVALID_VALUE);
    if (type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_SHORT && type != GL_UNSIGNED_INT)
        FAIL(GL_INVALID_ENUM);
    if (!n || !arrays_ready(mode))
        return;
    if (n > COUNT(numbers) && (mode == GL_TRIANGLES || mode == GL_QUADS || mode == GL_LINES || mode == GL_POINTS)) {
        /* pieces that are multiples of 2, 3 and 4 */
        int size = type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : 4, most = COUNT(numbers) / 12 * 12;
        for (int at = 0; at < n; at += most)
            gl_DrawElements(mode, n - at < most ? n - at : most, type, (const BYTE *)q + at * size);
        return;
    }
#define EACH_INDEX(t) { \
        const t *x = q; \
        for (int i = 0; i < n; i++) { DWORD v = x[i]; if (v < low) low = v; if (v > high) high = v; } \
        if (n <= COUNT(numbers) && high - low < MAX_IV) \
            for (int i = 0; i < n; i++) numbers[i] = (WORD)(x[i] - low); \
    }
    if (type == GL_UNSIGNED_BYTE) EACH_INDEX(BYTE)
    else if (type == GL_UNSIGNED_SHORT) EACH_INDEX(WORD)
    else EACH_INDEX(DWORD)
    if (n > COUNT(numbers) || high - low >= MAX_IV || high - low > (DWORD)n * 4 + 16 || !array_batch(&b, (int)low)) {
        DWORD *x = get((DWORD)n * 4);
        if (!x)
            FAIL(GL_OUT_OF_MEMORY);
        for (int i = 0; i < n; i++)
            x[i] = type == GL_UNSIGNED_BYTE ? ((const BYTE *)q)[i] : type == GL_UNSIGNED_SHORT ? ((const WORD *)q)[i] : ((const DWORD *)q)[i];
        by_elements(mode, n, x, 0);
        drop(x);
        return;
    }
    draw(mode, &b, (int)(high - low + 1), numbers, n);
}

API(void, DrawRangeElementsEXT)(GLenum mode, GLuint a, GLuint z, GLsizei n, GLenum type, const GLvoid *q)
{
    gl_DrawElements(mode, n, type, q);
}
API(void, LockArraysEXT)(GLint first, GLsizei n) { gc->locked = first; gc->nlocked = n; }
API(void, UnlockArraysEXT)(void) { gc->nlocked = 0; }

/* ----------------------------------------------------- raster position */

void raster_pos(float x, float y, float z, float w)
{
    const float *m;
    float e[4], c[4], o[4] = { x, y, z, w }, nr[3];
    DWORD color, specular;
    STATE *s = &gc->s;
    OUT_OF_PRIM();
    if (gc->dirty & (D_PIPE | D_LIGHT | D_MATRIX | D_VIEW))
        choose();
    m = gc->mv[gc->nmv].m;
    for (int i = 0; i < 4; i++)
        e[i] = m[i] * o[0] + m[i + 4] * o[1] + m[i + 8] * o[2] + m[i + 12] * o[3];
    m = gc->p[gc->np].m;
    for (int i = 0; i < 4; i++)
        c[i] = m[i] * e[0] + m[i + 4] * e[1] + m[i + 8] * e[2] + m[i + 12] * e[3];
    s->cur.raster_valid = !(code_of(c) & (C_LEFT | C_RIGHT | C_BOTTOM | C_TOP | C_NEAR | C_FAR));
    if (!s->cur.raster_valid || c[3] == 0)
        return;
    /* window coordinates as OpenGL has them, y up */
    s->cur.raster[0] = c[0] / c[3] * gc->sx + gc->ox;
    s->cur.raster[1] = (float)s->view.y + (c[1] / c[3] + 1) * (float)s->view.h * 0.5f;
    s->cur.raster[2] = c[2] / c[3] * gc->sz + gc->oz;
    s->cur.raster[3] = c[3];
    s->cur.raster_distance = fabs1(e[2]);
    current_out();
    CopyMemory(s->cur.raster_st, gc->st[0], 16);
    CopyMemory(s->cur.raster_color, gc->color, 16);
    if (s->on[E_LIGHTING]) {
        eye_normal(nr, gc->normal);
        light_vertex(e, nr, gc->argb, FALSE, &color, &specular);
        for (int i = 0; i < 3; i++)
            s->cur.raster_color[i] = to_unit((BYTE)(color >> (16 - 8 * i)));
        s->cur.raster_color[3] = to_unit((BYTE)(color >> 24));
    }
    if (gc->render == GL_SELECT)
        hit(c);
}
#define RASTERS(suffix, type) \
    API(void, RasterPos2##suffix)(type x, type y) { raster_pos((float)x, (float)y, 0, 1); } \
    API(void, RasterPos2##suffix##v)(const type *v) { raster_pos((float)v[0], (float)v[1], 0, 1); } \
    API(void, RasterPos3##suffix)(type x, type y, type z) { raster_pos((float)x, (float)y, (float)z, 1); } \
    API(void, RasterPos3##suffix##v)(const type *v) { raster_pos((float)v[0], (float)v[1], (float)v[2], 1); } \
    API(void, RasterPos4##suffix)(type x, type y, type z, type w) { raster_pos((float)x, (float)y, (float)z, (float)w); } \
    API(void, RasterPos4##suffix##v)(const type *v) { raster_pos((float)v[0], (float)v[1], (float)v[2], (float)v[3]); }
RASTERS(d, GLdouble) RASTERS(f, GLfloat) RASTERS(i, GLint) RASTERS(s, GLshort)

/* a rectangle in pixels, y down, after chip_quad_states() */
void window_quad(float x0, float y0, float x1, float y1, float z, DWORD argb, float s0, float t0, float s1, float t1)
{
    WORD *x;
    int n;
    if (!chip.draws)
        return;
    if (chip.nv > VB_FLUSH)
        chip_flush();
    x = chip_triangles(2);
    n = chip.nv;
    for (int i = 0; i < 4; i++) {
        HV *h = hv(n + i);
        BOOL right = i == 1 || i == 2, low = i > 1;
        h->x = right ? x1 : x0;
        h->y = low ? y1 : y0;
        h->z = z;
        h->rhw = 1;
        h->color = argb;
        h->specular = 0xFF000000;
        if (chip.sets) {
            h->st[0] = right ? s1 : s0;
            h->st[1] = low ? t1 : t0;
            if (chip.dims == 3)
                h->st[2] = 1;
        }
    }
    chip.nv = n + 4;
    for (int i = 0; i < 6; i++)
        x[i] = (WORD)(n + (i < 3 ? i : i == 3 ? 0 : i - 2));
    chip.index = x + 6;
}

/* --------------------------------------------- selection and feedback */

static void end_hit(void)
{
    if (!gc->hit)
        return;
    gc->hit = FALSE;
    gc->hits++;
    if (gc->selused + 3 + gc->nnames <= gc->selsize) {
        GLuint *p = gc->sel + gc->selused;
        p[0] = (GLuint)gc->nnames;
        p[1] = (GLuint)(gc->hitmin * 4294967040.0);
        p[2] = (GLuint)(gc->hitmax * 4294967040.0);
        CopyMemory(p + 3, gc->names, (DWORD)gc->nnames * 4);
        gc->selused += 3 + gc->nnames;
    } else
        gc->selused = gc->selsize + 1;
}
API(void, InitNames)(void) { OUT_OF_PRIM(); if (gc->render == GL_SELECT) { end_hit(); gc->nnames = 0; } }
API(void, LoadName)(GLuint n)
{
    OUT_OF_PRIM();
    if (gc->render != GL_SELECT)
        return;
    if (!gc->nnames)
        FAIL(GL_INVALID_OPERATION);
    end_hit();
    gc->names[gc->nnames - 1] = n;
}
API(void, PushName)(GLuint n)
{
    OUT_OF_PRIM();
    if (gc->render != GL_SELECT)
        return;
    if (gc->nnames == NAMES)
        FAIL(GL_STACK_OVERFLOW);
    end_hit();
    gc->names[gc->nnames++] = n;
}
API(void, PopName)(void)
{
    OUT_OF_PRIM();
    if (gc->render != GL_SELECT)
        return;
    if (!gc->nnames)
        FAIL(GL_STACK_UNDERFLOW);
    end_hit();
    gc->nnames--;
}
API(void, PassThrough)(GLfloat t)
{
    OUT_OF_PRIM();
    if (gc->render == GL_FEEDBACK) {
        feed((float)GL_PASS_THROUGH_TOKEN);
        feed(t);
    }
}
API(void, FeedbackBuffer)(GLsizei n, GLenum type, GLfloat *p)
{
    OUT_OF_PRIM();
    if (gc->render == GL_FEEDBACK)
        FAIL(GL_INVALID_OPERATION);
    if (type < GL_2D || type > GL_4D_COLOR_TEXTURE)
        FAIL(GL_INVALID_ENUM);
    if (n < 0)
        FAIL(GL_INVALID_VALUE);
    gc->fb = p;
    gc->fbsize = n;
    gc->fbtype = type;
}
API(void, SelectBuffer)(GLsizei n, GLuint *p)
{
    OUT_OF_PRIM();
    if (gc->render == GL_SELECT)
        FAIL(GL_INVALID_OPERATION);
    if (n < 0)
        FAIL(GL_INVALID_VALUE);
    gc->sel = p;
    gc->selsize = n;
}
API(GLint, RenderMode)(GLenum mode)
{
    GLint r = 0;
    OUT_OF_PRIM(0);
    if (mode != GL_RENDER && mode != GL_SELECT && mode != GL_FEEDBACK) {
        error(GL_INVALID_ENUM);
        return 0;
    }
    if (gc->render == GL_SELECT) {
        end_hit();
        r = gc->selused > gc->selsize ? -1 : gc->hits;
    } else if (gc->render == GL_FEEDBACK)
        r = gc->fbused > gc->fbsize ? -1 : gc->fbused;
    if ((mode == GL_SELECT && !gc->sel) || (mode == GL_FEEDBACK && !gc->fb)) {
        error(GL_INVALID_OPERATION);
        return 0;
    }
    gc->render = mode;
    gc->selused = gc->hits = gc->fbused = gc->nnames = 0;
    gc->hit = FALSE;
    gc->dirty |= D_ALL;
    return r;
}
