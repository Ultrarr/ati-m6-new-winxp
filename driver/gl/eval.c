/* ATIM6GL.DLL: evaluators, polynomials that give vertices.
 * SPDX-License-Identifier: MIT */
#include "gl.h"

typedef struct MAP {
    int size, order[2];
    float lo[2], hi[2];
    float p[];                          /* order[0] rows of order[1] points */
} MAP;
#define MOST 30                         /* the order at most */

/* in the order of GL_MAP1_COLOR_4.. */
enum { M_COLOR, M_INDEX, M_NORMAL, M_ST1, M_ST2, M_ST3, M_ST4, M_VERTEX3, M_VERTEX4, KINDS };
static const BYTE sizes[KINDS] = { 4, 1, 3, 1, 2, 3, 4, 3, 4 };

BOOL has_map(int dim, int i) { return gc->maps[dim][i] != NULL; }
void free_maps(GC *c)
{
    for (int d = 0; d < 2; d++)
        for (int i = 0; i < KINDS; i++) {
            drop(c->maps[d][i]);
            c->maps[d][i] = NULL;
        }
}

static void set_map(int dim, GLenum target, float u1, float u2, int us, int uo, float v1, float v2, int vs, int vo, const void *p, BOOL dbl)
{
    int k = (int)(target - (dim ? GL_MAP2_COLOR_4 : GL_MAP1_COLOR_4)), size;
    MAP *m;
    float *to;
    OUT_OF_PRIM();
    if (k < 0 || k >= KINDS)
        FAIL(GL_INVALID_ENUM);
    size = sizes[k];
    if (u1 == u2 || v1 == v2 || us < size || vs < size || uo < 1 || vo < 1 || uo > MOST || vo > MOST)
        FAIL(GL_INVALID_VALUE);
    if (!(m = get(sizeof *m + (DWORD)(uo * vo * size) * 4)))
        FAIL(GL_OUT_OF_MEMORY);
    m->size = size;
    m->order[0] = uo;
    m->order[1] = vo;
    m->lo[0] = u1; m->hi[0] = u2;
    m->lo[1] = v1; m->hi[1] = v2;
    to = m->p;
    for (int i = 0; i < uo; i++)
        for (int j = 0; j < vo; j++)
            for (int c = 0; c < size; c++) {
                int at = i * us + j * vs + c;
                *to++ = dbl ? (float)((const double *)p)[at] : ((const float *)p)[at];
            }
    drop(gc->maps[dim][k]);
    gc->maps[dim][k] = m;
}
API(void, Map1f)(GLenum t, GLfloat a, GLfloat b, GLint s, GLint o, const GLfloat *p) { set_map(0, t, a, b, s, o, 0, 1, s, 1, p, FALSE); }
API(void, Map1d)(GLenum t, GLdouble a, GLdouble b, GLint s, GLint o, const GLdouble *p)
{
    set_map(0, t, (float)a, (float)b, s, o, 0, 1, s, 1, p, TRUE);
}
API(void, Map2f)(GLenum t, GLfloat a, GLfloat b, GLint s, GLint o, GLfloat c, GLfloat d, GLint vs, GLint vo, const GLfloat *p)
{
    set_map(1, t, a, b, s, o, c, d, vs, vo, p, FALSE);
}
API(void, Map2d)(GLenum t, GLdouble a, GLdouble b, GLint s, GLint o, GLdouble c, GLdouble d, GLint vs, GLint vo, const GLdouble *p)
{
    set_map(1, t, (float)a, (float)b, s, o, (float)c, (float)d, vs, vo, p, TRUE);
}

static int map_values(GLenum target, GLenum query, int i, float *f)
{
    int dim = target >= GL_MAP2_COLOR_4, k = (int)(target - (dim ? GL_MAP2_COLOR_4 : GL_MAP1_COLOR_4)), n = 0;
    const MAP *m;
    if (k < 0 || k >= KINDS || (query != GL_COEFF && query != GL_ORDER && query != GL_DOMAIN)) {
        error(GL_INVALID_ENUM);
        return 0;
    }
    m = gc->maps[dim][k];
    if (query == GL_COEFF) {
        n = m ? m->size * m->order[0] * m->order[1] : sizes[k];
        *f = i >= n ? 0 : m ? m->p[i] : k == M_VERTEX4 || k == M_ST4 ? i == 3 : k == M_COLOR ? 1 : k == M_NORMAL ? i == 2 : k == M_INDEX;
    } else if (query == GL_ORDER) {
        n = 1 + dim;
        *f = i >= n ? 0 : m ? (float)m->order[i] : 1;
    } else {
        n = 2 + 2 * dim;
        *f = i >= n ? 0 : !m ? (float)(i & 1) : i & 1 ? m->hi[i >> 1] : m->lo[i >> 1];
    }
    return n;
}
#define GET_MAP(suffix, type) \
    API(void, GetMap##suffix)(GLenum target, GLenum query, type *v) \
    { \
        float f; \
        OUT_OF_PRIM(); \
        for (int i = 0, n = 1; i < n; i++) { \
            n = map_values(target, query, i, &f); \
            if (i < n) \
                v[i] = (type)f; \
        } \
    }
GET_MAP(fv, GLfloat) GET_MAP(dv, GLdouble) GET_MAP(iv, GLint)

/* Bernstein's polynomials of one order at x, and their derivatives */
static void weights(float *w, float *d, int order, float x)
{
    w[0] = 1;
    for (int n = 1; n < order; n++) {
        float had = 0;
        if (n == order - 1 && d)
            for (int i = 0; i <= n; i++)
                d[i] = (float)n * ((i ? w[i - 1] : 0) - (i < n ? w[i] : 0));
        for (int i = 0; i <= n; i++) {
            float now = i < n ? w[i] : 0;
            w[i] = had * x + now * (1 - x);
            had = now;
        }
    }
    if (order == 1 && d)
        d[0] = 0;
}

static void evaluate(const MAP *m, float u, float v, float *o, float *du, float *dv)
{
    float wu[MOST], wv[MOST], eu[MOST], ev[MOST];
    const float *p = m->p;
    weights(wu, du ? eu : NULL, m->order[0], (u - m->lo[0]) / (m->hi[0] - m->lo[0]));
    weights(wv, dv ? ev : NULL, m->order[1], (v - m->lo[1]) / (m->hi[1] - m->lo[1]));
    for (int c = 0; c < m->size; c++) {
        o[c] = 0;
        if (du)
            du[c] = dv[c] = 0;
    }
    for (int i = 0; i < m->order[0]; i++)
        for (int j = 0; j < m->order[1]; j++, p += m->size)
            for (int c = 0; c < m->size; c++) {
                o[c] += wu[i] * wv[j] * p[c];
                if (du) {
                    du[c] += eu[i] * wv[j] * p[c];
                    dv[c] += wu[i] * ev[j] * p[c];
                }
            }
}

/* A vertex as the maps have it. The current colour and the rest stay: what
 * is evaluated belongs to this vertex alone. */
static void point(int dim, float u, float v)
{
    DWORD argb = gc->argb;
    float normal[3], st[4], o[4], color[4], du[4], dv[4];
    BYTE exact = gc->color_exact;
    const BYTE *on = gc->s.on + (dim ? E_MAP2 : E_MAP1);
    MAP **maps = gc->maps[dim];
    int k = on[M_VERTEX4] && maps[M_VERTEX4] ? M_VERTEX4 : M_VERTEX3;

    if (!on[k] || !maps[k])
        return;
    CopyMemory(normal, gc->normal, 12);
    CopyMemory(st, gc->st[0], 16);
    CopyMemory(color, gc->color, 16);
    if (on[M_COLOR] && maps[M_COLOR]) {
        evaluate(maps[M_COLOR], u, v, o, NULL, NULL);
        gl_Color4fv(o);
    }
    for (int i = M_ST4; i >= M_ST1; i--)
        if (on[i] && maps[i]) {
            o[1] = o[2] = 0;
            o[3] = 1;
            evaluate(maps[i], u, v, o, NULL, NULL);
            gl_TexCoord4fv(o);
            break;
        }
    if (dim && gc->s.on[E_AUTO_NORMAL]) {
        const MAP *m = maps[k];
        float n[3], l;
        evaluate(m, u, v, o, du, dv);
        if (k == M_VERTEX4)
            for (int c = 0; c < 3; c++) {
                du[c] = du[c] * o[3] - du[3] * o[c];
                dv[c] = dv[c] * o[3] - dv[3] * o[c];
            }
        if (m->hi[0] < m->lo[0]) for (int c = 0; c < 3; c++) du[c] = -du[c];
        if (m->hi[1] < m->lo[1]) for (int c = 0; c < 3; c++) dv[c] = -dv[c];
        n[0] = du[1] * dv[2] - du[2] * dv[1];
        n[1] = du[2] * dv[0] - du[0] * dv[2];
        n[2] = du[0] * dv[1] - du[1] * dv[0];
        l = fsqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l > 0)
            gl_Normal3f(n[0] / l, n[1] / l, n[2] / l);
    } else {
        if (on[M_NORMAL] && maps[M_NORMAL]) {
            evaluate(maps[M_NORMAL], u, v, o, NULL, NULL);
            gl_Normal3fv(o);
        }
        evaluate(maps[k], u, v, o, NULL, NULL);
    }
    if (k == M_VERTEX4)
        gl_Vertex4fv(o);
    else
        gl_Vertex3fv(o);
    gc->argb = argb;
    gc->color_exact = exact;
    CopyMemory(gc->normal, normal, 12);
    CopyMemory(gc->st[0], st, 16);
    CopyMemory(gc->color, color, 16);
}

#define COORD(suffix, type) \
    API(void, EvalCoord1##suffix)(type u) { point(0, (float)u, 0); } \
    API(void, EvalCoord1##suffix##v)(const type *u) { point(0, (float)*u, 0); } \
    API(void, EvalCoord2##suffix)(type u, type v) { point(1, (float)u, (float)v); } \
    API(void, EvalCoord2##suffix##v)(const type *u) { point(1, (float)u[0], (float)u[1]); }
COORD(f, GLfloat) COORD(d, GLdouble)

API(void, MapGrid1f)(GLint n, GLfloat a, GLfloat b)
{
    OUT_OF_PRIM();
    if (n < 1)
        FAIL(GL_INVALID_VALUE);
    gc->s.eval.n1 = n;
    gc->s.eval.d1[0] = a;
    gc->s.eval.d1[1] = b;
}
API(void, MapGrid1d)(GLint n, GLdouble a, GLdouble b) { gl_MapGrid1f(n, (float)a, (float)b); }
API(void, MapGrid2f)(GLint n, GLfloat a, GLfloat b, GLint m, GLfloat c, GLfloat d)
{
    float *to = gc->s.eval.d2;
    OUT_OF_PRIM();
    if (n < 1 || m < 1)
        FAIL(GL_INVALID_VALUE);
    gc->s.eval.n2[0] = n;
    gc->s.eval.n2[1] = m;
    to[0] = a; to[1] = b; to[2] = c; to[3] = d;
}
API(void, MapGrid2d)(GLint n, GLdouble a, GLdouble b, GLint m, GLdouble c, GLdouble d)
{
    gl_MapGrid2f(n, (float)a, (float)b, m, (float)c, (float)d);
}

static float grid(const float *d, int n, int i) { return i == n ? d[1] : d[0] + (d[1] - d[0]) * (float)i / (float)n; }
API(void, EvalPoint1)(GLint i) { point(0, grid(gc->s.eval.d1, gc->s.eval.n1, i), 0); }
API(void, EvalPoint2)(GLint i, GLint j)
{
    point(1, grid(gc->s.eval.d2, gc->s.eval.n2[0], i), grid(gc->s.eval.d2 + 2, gc->s.eval.n2[1], j));
}
API(void, EvalMesh1)(GLenum mode, GLint a, GLint b)
{
    OUT_OF_PRIM();
    if (mode != GL_POINT && mode != GL_LINE)
        FAIL(GL_INVALID_ENUM);
    gl_Begin(mode == GL_POINT ? GL_POINTS : GL_LINE_STRIP);
    for (int i = a; i <= b; i++)
        gl_EvalPoint1(i);
    gl_End();
}
API(void, EvalMesh2)(GLenum mode, GLint a, GLint b, GLint c, GLint d)
{
    OUT_OF_PRIM();
    if (mode != GL_POINT && mode != GL_LINE && mode != GL_FILL)
        FAIL(GL_INVALID_ENUM);
    if (mode == GL_FILL)
        for (int j = c; j < d; j++) {
            gl_Begin(GL_TRIANGLE_STRIP);
            for (int i = a; i <= b; i++) {
                gl_EvalPoint2(i, j + 1);
                gl_EvalPoint2(i, j);
            }
            gl_End();
        }
    else
        for (int pass = 0; pass < (mode == GL_LINE ? 2 : 1); pass++)
            for (int j = pass ? a : c; j <= (pass ? b : d); j++) {
                gl_Begin(mode == GL_POINT ? GL_POINTS : GL_LINE_STRIP);
                for (int i = pass ? c : a; i <= (pass ? d : b); i++)
                    gl_EvalPoint2(pass ? j : i, pass ? i : j);
                gl_End();
            }
}
