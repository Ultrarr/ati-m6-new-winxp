/* GLTEST.EXE - checks an OpenGL driver: draws small scenes, reads the
 * pixels back and compares them with what OpenGL's rules give.
 *   /B 16|32    depth (16)         /W n  only scene n
 *   /S          a stencil buffer (with /B 32 there may be one without)
 *   /P          a picture of each scene to C:\GLnn.BMP
 * Log: C:\GLTEST.LOG and port E9. Exit code: 1 if something failed.
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define W 256
#define H 256
static FILE *f;
static int bad, checks, bpp = 16, only, bmp, scene_bad;
static const char *scene;
static HWND win;
static HDC dc;
static HGLRC rc;

static void say(const char *fmt, ...)
{
    char b[400];
    va_list a;
    va_start(a, fmt);
    wvsprintfA(b, fmt, a);
    va_end(a);
    if (f) {                                /* a live CD has no C: */
        fprintf(f, "%s\r\n", b);
        fflush(f);
    }
    if (GetVersion() & 0x80000000) {        /* Windows 9x lets programs use ports */
        for (const char *p = "GLTEST: "; *p; p++)
            __asm__ volatile("outb %0, $0xE9" : : "a"(*p));
        for (const char *p = b; *p; p++)
            __asm__ volatile("outb %0, $0xE9" : : "a"(*p));
        __asm__ volatile("outb %0, $0xE9" : : "a"((char)10));
    } else {
        char line[420];
        wsprintfA(line, "GLTEST: %s\n", b);
        OutputDebugStringA(line);
    }
}
static void fail(void) { bad++; scene_bad++; }

/* a pixel, x and y from the lower left corner; steps of 5 bits are 8 */
static int near_ = 9;
static void see(int x, int y, int r, int g, int b, const char *what)
{
    BYTE p[4] = { 1, 2, 3, 4 };
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    checks++;
    if (abs(p[0] - r) > near_ || abs(p[1] - g) > near_ || abs(p[2] - b) > near_) {
        fail();
        if (scene_bad < 12)
            say("FAIL %s: %s at %d,%d: %d %d %d, should be %d %d %d", scene, what, x, y, p[0], p[1], p[2], r, g, b);
    }
}
static void is(int got, int want, const char *what)
{
    checks++;
    if (got != want) {
        fail();
        say("FAIL %s: %s: %d, should be %d", scene, what, got, want);
    }
}
static void isf(double got, double want, const char *what)
{
    double d = got - want;
    checks++;
    if (d > 0.002 || d < -0.002) {
        fail();
        say("FAIL %s: %s: %d/1000, should be %d/1000", scene, what, (int)(got * 1000), (int)(want * 1000));
    }
}
#define ERR(e) is((int)glGetError(), e, "glGetError in line " STR(__LINE__))
#define STR(x) STR1(x)
#define STR1(x) #x

/* everything as in a new context but one unit of the matrices a pixel */
static void start(void)
{
    glPopAttrib();
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    while (glGetError())
        ;
    glDisable(GL_DITHER);
    glViewport(0, 0, W, H);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, W, 0, H, -100, 100);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glColor3f(1, 1, 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
}
static void quad(float x0, float y0, float x1, float y1, float z)
{
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex3f(x0, y0, z);
    glTexCoord2f(1, 0); glVertex3f(x1, y0, z);
    glTexCoord2f(1, 1); glVertex3f(x1, y1, z);
    glTexCoord2f(0, 1); glVertex3f(x0, y1, z);
    glEnd();
}
/* a texture of one colour */
static GLuint one_colour(GLint internal, int r, int g, int b, int a)
{
    BYTE t[16 * 4];
    GLuint n;
    for (int i = 0; i < 16; i++)
        t[4 * i] = (BYTE)r, t[4 * i + 1] = (BYTE)g, t[4 * i + 2] = (BYTE)b, t[4 * i + 3] = (BYTE)a;
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, t);
    return n;
}

/* ------------------------------------------------------------- scenes */

static void s_clear(void)
{
    glClearColor(0, 0, 1, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    see(0, 0, 0, 0, 255, "clear"); see(255, 255, 0, 0, 255, "clear");
    glEnable(GL_SCISSOR_TEST);
    glScissor(10, 20, 30, 40);
    glClearColor(1, 1, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    see(10, 20, 255, 255, 0, "first in the scissor"); see(39, 59, 255, 255, 0, "last in the scissor");
    see(9, 20, 0, 0, 255, "left of it"); see(40, 59, 0, 0, 255, "right of it");
    see(10, 19, 0, 0, 255, "below it"); see(39, 60, 0, 0, 255, "above it");
    glColor3f(1, 0, 0);
    glRectf(0, 0, W, H);
    see(10, 20, 255, 0, 0, "a rectangle in the scissor"); see(9, 20, 0, 0, 255, "a rectangle out of it");
    glScissor(0, 0, 0, 0);
    glRectf(0, 0, W, H);
    see(100, 100, 0, 0, 255, "an empty scissor");
}
static void s_edges(void)
{
    glColor3f(0, 1, 0);
    quad(10, 20, 15, 23, 0);
    see(10, 20, 0, 255, 0, "corner"); see(14, 22, 0, 255, 0, "corner");
    see(9, 20, 0, 0, 0, "outside"); see(15, 22, 0, 0, 0, "outside"); see(10, 19, 0, 0, 0, "outside"); see(14, 23, 0, 0, 0, "outside");
    /* neighbours without a gap or an overlap */
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glColor3f(0.5f, 0, 0);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(150, 150);
    glVertex2f(100, 100); glVertex2f(200, 110); glVertex2f(190, 200); glVertex2f(105, 190); glVertex2f(100, 100);
    glEnd();
    for (int i = 0; i < 40; i++)
        see(125 + i, 125 + (i * 7) % 40, 128, 0, 0, "a fan's triangles");
    /* the left and the lower half of a pixel's width further: still the same pixels */
    glDisable(GL_BLEND);
    glColor3f(0, 0, 1);
    quad(30.3f, 40.3f, 34.3f, 44.3f, 0);
    see(30, 40, 0, 0, 255, "fractions"); see(33, 43, 0, 0, 255, "fractions"); see(34, 43, 0, 0, 0, "fractions"); see(29, 41, 0, 0, 0, "fractions");
}
static void s_shade(void)
{
    glBegin(GL_QUADS);
    glColor3f(0, 0, 0); glVertex2f(0, 0);
    glColor3f(1, 0, 0); glVertex2f(256, 0);
    glColor3f(1, 1, 0); glVertex2f(256, 256);
    glColor3f(0, 1, 0); glVertex2f(0, 256);
    glEnd();
    see(64, 64, 64, 64, 0, "smooth"); see(192, 64, 192, 64, 0, "smooth"); see(128, 200, 128, 200, 0, "smooth");
    glShadeModel(GL_FLAT);
#define C(i) glColor3ub((i) & 1 ? 255 : 0, (i) & 2 ? 255 : 0, (i) & 4 ? 255 : 0)
    glBegin(GL_TRIANGLES);
    C(1); glVertex2f(0, 0); C(2); glVertex2f(20, 0); C(4); glVertex2f(0, 20);
    glEnd();
    see(3, 3, 0, 0, 255, "flat triangle: the last vertex");
    glBegin(GL_TRIANGLE_STRIP);
    for (int i = 0; i < 6; i++) {
        C(i + 1);
        glVertex2f((float)(40 + 20 * (i / 2)), (float)(20 * (i & 1)));
    }
    glEnd();
    see(43, 5, 255, 255, 0, "flat strip, triangle 1"); see(57, 15, 0, 0, 255, "flat strip, triangle 2"); see(63, 5, 255, 0, 255, "flat strip, triangle 3");
    glBegin(GL_TRIANGLE_FAN);
    C(1); glVertex2f(100, 0); C(2); glVertex2f(120, 0); C(4); glVertex2f(120, 20); C(3); glVertex2f(100, 20);
    glEnd();
    see(115, 5, 0, 0, 255, "flat fan, triangle 1"); see(105, 15, 255, 255, 0, "flat fan, triangle 2");
    glBegin(GL_POLYGON);
    C(1); glVertex2f(140, 0); C(2); glVertex2f(160, 0); C(4); glVertex2f(160, 20); C(3); glVertex2f(140, 20);
    glEnd();
    see(155, 5, 255, 0, 0, "flat polygon: the first"); see(145, 15, 255, 0, 0, "flat polygon: the first");
    glBegin(GL_QUADS);
    C(1); glVertex2f(180, 0); C(2); glVertex2f(200, 0); C(4); glVertex2f(200, 20); C(3); glVertex2f(180, 20);
    glEnd();
    see(195, 5, 255, 255, 0, "flat quad: the last"); see(185, 15, 255, 255, 0, "flat quad: the last");
    glBegin(GL_QUAD_STRIP);
    C(1); glVertex2f(210, 0); C(2); glVertex2f(210, 20); C(4); glVertex2f(230, 0); C(3); glVertex2f(230, 20);
    glEnd();
    see(215, 5, 255, 255, 0, "flat quad strip: the last"); see(225, 15, 255, 255, 0, "flat quad strip: the last");
}
static void s_depth(void)
{
    float z[1];
    static const struct { GLenum f; BYTE pass; } t[] = {        /* bits: less, equal, greater */
        { GL_NEVER, 0 }, { GL_LESS, 1 }, { GL_EQUAL, 2 }, { GL_LEQUAL, 3 }, { GL_GREATER, 4 }, { GL_NOTEQUAL, 5 }, { GL_GEQUAL, 6 }, { GL_ALWAYS, 7 } };
    glEnable(GL_DEPTH_TEST);
    glColor3f(1, 0, 0);
    glDepthFunc(GL_ALWAYS);
    quad(0, 0, W, H, 0);
    glReadPixels(5, 5, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, z);
    isf(z[0], 0.5, "the middle's depth");
    glDepthMask(0);
    glColor3f(0, 1, 0);
    for (int i = 0; i < 8; i++) {
        glDepthFunc(t[i].f);
        for (int k = 0; k < 3; k++) {
            quad((float)(k * 20), (float)(i * 20), (float)(k * 20 + 10), (float)(i * 20 + 10), (float)(10 - 10 * k));
            see(k * 20 + 5, i * 20 + 5, t[i].pass >> k & 1 ? 0 : 255, t[i].pass >> k & 1 ? 255 : 0, 0, "a depth function");
        }
    }
    glDepthMask(1);
    glClearDepth(0.25);
    glClear(GL_DEPTH_BUFFER_BIT);
    glReadPixels(100, 100, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, z);
    isf(z[0], 0.25, "the depth of glClear");
    glDepthFunc(GL_LESS);
    glDepthRange(0, 0.2);
    quad(100, 100, 120, 120, 0);
    see(110, 110, 0, 255, 0, "glDepthRange");
    glReadPixels(110, 110, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, z);
    isf(z[0], 0.1, "the depth of glDepthRange");
    glDisable(GL_DEPTH_TEST);
    glColor3f(0, 0, 1);
    quad(100, 100, 120, 120, -90);
    see(110, 110, 0, 0, 255, "without the test");
    glReadPixels(110, 110, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, z);
    isf(z[0], 0.1, "the depth is not written without the test");
}
static void s_cull(void)
{
    glEnable(GL_CULL_FACE);
    for (int i = 0; i < 4; i++) {
        BOOL cw = i & 1, front = i >> 1;
        glFrontFace(cw ? GL_CW : GL_CCW);
        glCullFace(front ? GL_FRONT : GL_BACK);
        glColor3f(1, 1, 1);
        glRectf((float)(i * 40), 0, (float)(i * 40 + 20), 20);          /* counterclockwise */
        see(i * 40 + 10, 10, cw == front ? 255 : 0, cw == front ? 255 : 0, cw == front ? 255 : 0, "counterclockwise");
        glRectf((float)(i * 40 + 20), 40, (float)(i * 40), 60);
        see(i * 40 + 10, 50, cw != front ? 255 : 0, cw != front ? 255 : 0, cw != front ? 255 : 0, "clockwise");
    }
    glCullFace(GL_FRONT_AND_BACK);
    glRectf(0, 100, 20, 120);
    see(10, 110, 0, 0, 0, "front and back");
    glBegin(GL_LINES);
    glVertex2f(100, 100.5f); glVertex2f(120, 100.5f);
    glVertex2f(120, 110.5f); glVertex2f(100, 110.5f);
    glVertex2f(130.5f, 100); glVertex2f(130.5f, 120);
    glVertex2f(140.5f, 120); glVertex2f(140.5f, 100);
    glEnd();
    see(110, 100, 255, 255, 255, "lines are not culled"); see(110, 110, 255, 255, 255, "lines are not culled");
    see(130, 110, 255, 255, 255, "lines are not culled"); see(140, 110, 255, 255, 255, "lines are not culled");
    glPointSize(5);
    for (int i = 0; i < 2; i++) {
        glCullFace(i ? GL_BACK : GL_FRONT);
        glBegin(GL_POINTS);
        glVertex2f(160 + 20.5f * (float)i, 100.5f);
        glEnd();
        see(160 + 20 * i, 100, 255, 255, 255, "points are not culled");
    }
}
static void s_blend(void)
{
    static const GLenum fs[] = { GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA },
                        fd[] = { GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA };
    static const float s[4] = { 0.75f, 0.5f, 0.25f, 0.625f }, d[3] = { 0.5f, 0.25f, 0.75f };
    glColor3fv(d);
    quad(0, 0, W, H, 0);
    glEnable(GL_BLEND);
    near_ = 17;
    for (int i = 0; i < 6; i++)
        for (int k = 0; k < 6; k++) {
            int o[3];
            glBlendFunc(fs[i], fd[k]);
            glColor4fv(s);
            quad((float)(i * 30), (float)(k * 30), (float)(i * 30 + 20), (float)(k * 30 + 20), 0);
            for (int c = 0; c < 3; c++) {
                float a = i == 0 ? 0 : i == 1 ? 1 : i == 2 ? d[c] : i == 3 ? 1 - d[c] : i == 4 ? s[3] : 1 - s[3];
                float b = k == 0 ? 0 : k == 1 ? 1 : k == 2 ? s[c] : k == 3 ? 1 - s[c] : k == 4 ? s[3] : 1 - s[3];
                o[c] = (int)((s[c] * a + d[c] * b) * 255);
                if (o[c] > 255)
                    o[c] = 255;
            }
            see(i * 30 + 10, k * 30 + 10, o[0], o[1], o[2], "blend functions");
        }
    near_ = 9;
}
static void s_alpha(void)
{
    static const BYTE pass[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    glEnable(GL_ALPHA_TEST);
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 3; k++) {
            int v = pass[i] >> k & 1 ? 255 : 0;
            glAlphaFunc(GL_NEVER + (GLenum)i, 128 / 255.0f);
            glColor4ub(255, 255, 255, (GLubyte)(100 + 28 * k));
            quad((float)(k * 20), (float)(i * 20), (float)(k * 20 + 10), (float)(i * 20 + 10), 0);
            see(k * 20 + 5, i * 20 + 5, v, v, v, "an alpha function");
        }
}

/* what a texture environment gives: OpenGL 1.1, table 3.11 */
static void environment(GLenum mode, GLint base, const float *f, const float *t, const float *c, float *o)
{
    float l = t[0], i = t[0];
    BOOL color = base != GL_ALPHA, alpha = base != GL_RGB && base != GL_LUMINANCE;
    float tc[3] = { t[0], base == GL_RGB || base == GL_RGBA ? t[1] : l, base == GL_RGB || base == GL_RGBA ? t[2] : l };
    float ta = base == GL_INTENSITY ? i : t[3];
    for (int k = 0; k < 3; k++)
        switch (mode) {
        case GL_MODULATE: o[k] = color ? f[k] * tc[k] : f[k]; break;
        case GL_REPLACE: o[k] = color ? tc[k] : f[k]; break;
        case GL_DECAL: o[k] = base == GL_RGBA ? f[k] * (1 - ta) + tc[k] * ta : tc[k]; break;
        case GL_BLEND: o[k] = color ? f[k] * (1 - tc[k]) + c[k] * tc[k] : f[k]; break;
        case GL_ADD: o[k] = color ? f[k] + tc[k] : f[k]; break;
        }
    o[3] = mode == GL_DECAL || !alpha ? f[3] : mode == GL_ADD && base == GL_INTENSITY ? f[3] + ta : mode == GL_REPLACE ? ta : f[3] * ta;
    for (int k = 0; k < 4; k++)
        o[k] = o[k] > 1 ? 1 : o[k];
}
static void s_env(void)
{
    static const GLenum modes[] = { GL_MODULATE, GL_REPLACE, GL_DECAL, GL_BLEND, GL_ADD };
    static const GLint bases[] = { GL_RGB, GL_RGBA, GL_ALPHA, GL_LUMINANCE, GL_LUMINANCE_ALPHA, GL_INTENSITY };
    static const float v[4] = { 0.75f, 0.5f, 0.25f, 0.8f }, c[4] = { 0.2f, 0.4f, 0.6f, 0.5f };
    static const char *names[] = { "modulate", "replace", "decal", "blend", "add" };
    int ext = strstr((const char *)glGetString(GL_EXTENSIONS), "texture_env_add") != NULL;
    glEnable(GL_TEXTURE_2D);
    glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, c);
    near_ = 20;                         /* textures may have 4 bits */
    for (int b = 0; b < 6; b++) {
        float t[4] = { 200 / 255.0f, 100 / 255.0f, 50 / 255.0f, 150 / 255.0f };
        GLuint n = one_colour(bases[b], 200, 100, 50, 150);
        for (int m = 0; m < (ext ? 5 : 4); m++) {
            float o[4];
            char what[60];
            if (modes[m] == GL_DECAL && b > 1)
                continue;               /* not defined */
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, (GLint)modes[m]);
            environment(modes[m], bases[b], v, t, c, o);
            glColor4fv(v);
            quad((float)(b * 40), (float)(m * 40), (float)(b * 40 + 16), (float)(m * 40 + 16), 0);
            wsprintfA(what, "%s, format %x", names[m], bases[b]);
            see(b * 40 + 8, m * 40 + 8, (int)(o[0] * 255), (int)(o[1] * 255), (int)(o[2] * 255), what);
            if (modes[m] == GL_ADD && bases[b] == GL_INTENSITY)
                continue;               /* the chip cannot add alphas */
            /* its alpha: over black by it */
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ZERO);
            quad((float)(b * 40 + 20), (float)(m * 40), (float)(b * 40 + 36), (float)(m * 40 + 16), 0);
            strcat(what, ", alpha");
            see(b * 40 + 28, m * 40 + 8, (int)(o[0] * o[3] * 255), (int)(o[1] * o[3] * 255), (int)(o[2] * o[3] * 255), what);
            glDisable(GL_BLEND);
        }
        glDeleteTextures(1, &n);
    }
    near_ = 9;
}

static GLuint checker(int size, BOOL mips)      /* red, green / blue, white from below */
{
    static BYTE t[256 * 256 * 3];
    static const BYTE c[4][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 }, { 255, 255, 255 } };
    GLuint n;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++)
            memcpy(t + (y * size + x) * 3, c[(y >= size / 2) * 2 + (x >= size / 2)], 3);
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, 3, size, size, 0, GL_RGB, GL_UNSIGNED_BYTE, t);
    if (mips)
        for (int l = 1, s = size / 2; s; l++, s /= 2) {        /* level l has its own colour */
            for (int i = 0; i < s * s; i++)
                t[3 * i] = (BYTE)(l * 40), t[3 * i + 1] = 0, t[3 * i + 2] = (BYTE)(255 - l * 40);
            glTexImage2D(GL_TEXTURE_2D, l, 3, s, s, 0, GL_RGB, GL_UNSIGNED_BYTE, t);
        }
    return n;
}
static void corners(int x, int y, int s, const char *what)
{
    see(x + s / 4, y + s / 4, 255, 0, 0, what); see(x + s * 3 / 4, y + s / 4, 0, 255, 0, what);
    see(x + s / 4, y + s * 3 / 4, 0, 0, 255, what); see(x + s * 3 / 4, y + s * 3 / 4, 255, 255, 255, what);
}
static void s_texture(void)
{
    GLuint n, m;
    static BYTE back[64 * 64 * 4], part[8 * 8 * 4];
    GLint v = 0;
    glEnable(GL_TEXTURE_2D);
    n = checker(64, FALSE);
    quad(0, 0, 64, 64, 0);
    corners(0, 0, 64, "a texture");
    see(31, 31, 255, 0, 0, "one pixel a texel"); see(32, 32, 255, 255, 255, "one pixel a texel");
    glBegin(GL_QUADS);                  /* repeated */
    glTexCoord2f(-1, -1); glVertex2f(70, 0); glTexCoord2f(1, -1); glVertex2f(134, 0);
    glTexCoord2f(1, 1); glVertex2f(134, 64); glTexCoord2f(-1, 1); glVertex2f(70, 64);
    glEnd();
    corners(70, 0, 32, "GL_REPEAT"); corners(102, 32, 32, "GL_REPEAT");
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex2f(140, 0); glTexCoord2f(2, 0); glVertex2f(204, 0);
    glTexCoord2f(2, 2); glVertex2f(204, 64); glTexCoord2f(0, 2); glVertex2f(140, 64);
    glEnd();
    see(148, 8, 255, 0, 0, "GL_CLAMP"); see(196, 8, 0, 255, 0, "GL_CLAMP"); see(148, 56, 0, 0, 255, "GL_CLAMP"); see(196, 56, 255, 255, 255, "GL_CLAMP");
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    /* levels: 64 texels on 64, 32, 16 pixels */
    m = checker(64, TRUE);
    quad(0, 80, 64, 144, 0);
    corners(0, 80, 64, "level 0");
    quad(70, 80, 102, 112, 0);
    see(86, 96, 40, 0, 215, "level 1");
    quad(110, 80, 126, 96, 0);
    see(118, 88, 80, 0, 175, "level 2");
    /* a level is missing: as if there were no texture */
    glTexImage2D(GL_TEXTURE_2D, 3, 3, 16, 16, 0, GL_RGB, GL_UNSIGNED_BYTE, back);
    glColor3f(1, 1, 0);
    quad(130, 80, 140, 90, 0);
    see(135, 85, 255, 255, 0, "an incomplete texture");
    glColor3f(1, 1, 1);
    /* parts */
    glBindTexture(GL_TEXTURE_2D, n);
    memset(part, 128, sizeof part);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 8, 16, 8, 8, GL_RGBA, GL_UNSIGNED_BYTE, part);
    quad(0, 160, 64, 224, 0);
    see(8, 176, 128, 128, 128, "glTexSubImage2D"); see(15, 183, 128, 128, 128, "glTexSubImage2D"); see(16, 183, 255, 0, 0, "beside it"); see(8, 184, 255, 0, 0, "above it");
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, back);
    is(back[0], 255, "glGetTexImage"); is(back[1], 0, "glGetTexImage"); is(abs(back[(16 * 64 + 8) * 4] - 128) < 9, 1, "glGetTexImage of the part");
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &v);
    is(v, 64, "the width");
    /* from the screen */
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 32, 0, 0, 200, 32, 16);
    quad(70, 160, 134, 224, 0);
    see(70 + 40, 164, 0, 0, 255, "glCopyTexSubImage2D");
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 70, 0, 32, 32, 0);
    quad(140, 160, 172, 192, 0);
    corners(140, 160, 32, "glCopyTexImage2D");
    ERR(0);
    glTexImage2D(GL_TEXTURE_2D, 0, 3, 48, 64, 0, GL_RGB, GL_UNSIGNED_BYTE, back);
    ERR(GL_INVALID_VALUE);
    glTexImage2D(GL_PROXY_TEXTURE_2D, 0, 3, 64, 64, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
    glGetTexLevelParameteriv(GL_PROXY_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &v);
    is(v, 64, "the proxy's width");
    glTexImage2D(GL_PROXY_TEXTURE_2D, 0, 3, 8192, 8192, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
    glGetTexLevelParameteriv(GL_PROXY_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &v);
    is(v, 0, "the proxy of a texture too large");
    ERR(0);
    /* one row */
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_TEXTURE_1D);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    { static const BYTE row[] = { 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255 }; glTexImage1D(GL_TEXTURE_1D, 0, 3, 4, 0, GL_RGB, GL_UNSIGNED_BYTE, row); }
    quad(200, 160, 232, 176, 0);
    see(204, 168, 255, 0, 0, "a 1D texture"); see(212, 163, 0, 255, 0, "a 1D texture"); see(220, 173, 0, 0, 255, "a 1D texture"); see(228, 168, 255, 255, 255, "a 1D texture");
    glDisable(GL_TEXTURE_1D);
    glDeleteTextures(1, &n);
    glDeleteTextures(1, &m);
    is(glIsTexture(n), 0, "glIsTexture of a deleted one");
}
static void s_formats(void)
{
    /* one pixel, red 1, green 1/3, blue 2/3, in many forms */
    static const BYTE rgb[] = { 255, 85, 170 }, bgr[] = { 170, 85, 255 }, bgra[] = { 170, 85, 255, 255 }, abgr[] = { 255, 170, 85, 255 };
    static const float fl[] = { 1, 1 / 3.0f, 2 / 3.0f };
    static const WORD us[] = { 65535, 21845, 43690 }, w565 = 31 << 11 | 21 << 5 | 21, w4444 = 0xF5AF, w5551 = 31 << 11 | 10 << 6 | 21 << 1 | 1;
    static const signed char sb[] = { 127, 42, 85 };
    static const DWORD ui[] = { 0xFFFFFFFF, 0x55555555, 0xAAAAAAAA };
    static const struct { GLenum format, type; const void *p; const char *ext, *name; } t[] = {
        { GL_RGB, GL_UNSIGNED_BYTE, rgb, NULL, "bytes" }, { GL_RGB, GL_FLOAT, fl, NULL, "floats" }, { GL_RGB, GL_UNSIGNED_SHORT, us, NULL, "words" },
        { GL_RGB, GL_BYTE, sb, NULL, "signed bytes" }, { GL_RGB, GL_UNSIGNED_INT, ui, NULL, "integers" },
        { GL_BGR_EXT, GL_UNSIGNED_BYTE, bgr, "GL_EXT_bgra", "BGR" }, { GL_BGRA_EXT, GL_UNSIGNED_BYTE, bgra, "GL_EXT_bgra", "BGRA" },
        { GL_ABGR_EXT, GL_UNSIGNED_BYTE, abgr, "GL_EXT_abgr", "ABGR" }, { GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4_EXT, &w4444, "GL_EXT_packed_pixels", "4444" },
        { GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1_EXT, &w5551, "GL_EXT_packed_pixels", "5551" }, { GL_RGB, 0x8363, &w565, "GL_EXT_packed_pixels", "565" } };
    static BYTE big[8 * 8 * 3];
    const char *all = (const char *)glGetString(GL_EXTENSIONS);
    glEnable(GL_TEXTURE_2D);
    for (int i = 0; i < (int)(sizeof t / sizeof *t); i++) {
        GLuint n;
        if (t[i].ext && !strstr(all, t[i].ext))
            continue;
        glGenTextures(1, &n);
        glBindTexture(GL_TEXTURE_2D, n);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, 3, 1, 1, 0, t[i].format, t[i].type, t[i].p);
        quad((float)(i * 20), 0, (float)(i * 20 + 10), 10, 0);
        see(i * 20 + 5, 5, 255, 85, 170, t[i].name);
        glDeleteTextures(1, &n);
    }
    /* a part of a larger picture */
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            big[(y * 8 + x) * 3 + 1] = x >= 3 && x < 5 && y >= 4 && y < 6 ? 255 : 0, big[(y * 8 + x) * 3] = x >= 3 && x < 5 && y >= 4 && y < 6 ? 0 : 255;
    { GLuint n;
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 8);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 4);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 3);
    glTexImage2D(GL_TEXTURE_2D, 0, 3, 2, 2, 0, GL_RGB, GL_UNSIGNED_BYTE, big);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    quad(0, 20, 20, 40, 0);
    see(3, 23, 0, 255, 0, "a part of a picture"); see(17, 37, 0, 255, 0, "a part of a picture");
    glDeleteTextures(1, &n); }
    ERR(0);
}

static PFNGLACTIVETEXTUREARBPROC ActiveTexture;
static PFNGLCLIENTACTIVETEXTUREARBPROC ClientActiveTexture;
static PFNGLMULTITEXCOORD2FARBPROC MultiTexCoord2f;
static BOOL has(const char *ext)
{
    const char *p = strstr((const char *)glGetString(GL_EXTENSIONS), ext);
    return p && (p[strlen(ext)] == ' ' || !p[strlen(ext)]);
}
static void s_multi(void)
{
    static const GLenum modes[] = { GL_MODULATE, GL_REPLACE, GL_DECAL, GL_BLEND, GL_ADD };
    static const char *names[] = { "modulate", "replace", "decal", "blend", "add" };
    static const float black[4] = { 0, 0, 0, 0 }, v[4] = { 1, 0.8f, 0.9f, 1 };
    float t[2][4] = { { 200 / 255.0f, 100 / 255.0f, 50 / 255.0f, 1 }, { 150 / 255.0f, 220 / 255.0f, 80 / 255.0f, 1 } };
    GLuint n[2];
    GLint units = 0;
    if (!has("GL_ARB_multitexture")) {
        say("%s: not offered", scene);
        return;
    }
    glGetIntegerv(GL_MAX_TEXTURE_UNITS_ARB, &units);
    is(units, 3, "units");
    n[0] = one_colour(GL_RGB, 200, 100, 50, 255);
    n[1] = one_colour(GL_RGB, 150, 220, 80, 255);
    for (int u = 0; u < 2; u++) {
        ActiveTexture(GL_TEXTURE0_ARB + (GLenum)u);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, n[u]);
        glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, black);
    }
    near_ = 17;                         /* the chip multiplies two textures of 5 bits */
    for (int a = 0; a < 5; a++)
        for (int b = 0; b < 5; b++) {
            float o[4], q[4];
            char what[60];
            if (a == 4 && (b == 0 || b == 3))
                continue;               /* more than the chip does at a time */
            wsprintfA(what, "%s and %s", names[a], names[b]);
            environment(modes[a], GL_RGB, v, t[0], black, o);
            environment(modes[b], GL_RGB, o, t[1], black, q);
            ActiveTexture(GL_TEXTURE0_ARB);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, (GLint)modes[a]);
            ActiveTexture(GL_TEXTURE1_ARB);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, (GLint)modes[b]);
            glColor4fv(v);
            quad((float)(a * 40), (float)(b * 40), (float)(a * 40 + 30), (float)(b * 40 + 30), 0);
            see(a * 40 + 15, b * 40 + 15, (int)(q[0] * 255), (int)(q[1] * 255), (int)(q[2] * 255), what);
        }
    near_ = 9;
    /* each unit's own coordinates */
    { GLuint c = checker(64, FALSE), w = one_colour(GL_RGB, 255, 255, 255, 255);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glColor3f(1, 1, 1);
    for (int k = 0; k < 2; k++) {
        ActiveTexture(GL_TEXTURE0_ARB);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glBindTexture(GL_TEXTURE_2D, k ? c : w);
        ActiveTexture(GL_TEXTURE1_ARB);
        glBindTexture(GL_TEXTURE_2D, k ? w : c);
        glBegin(GL_QUADS);
        for (int i = 0; i < 4; i++) {
            float s = i == 1 || i == 2, t_ = i > 1;
            MultiTexCoord2f(GL_TEXTURE0_ARB + (GLenum)!k, s, t_);
            MultiTexCoord2f(GL_TEXTURE0_ARB + (GLenum)k, 0, 0);
            glVertex2f(200 + 32 * s, (float)(k * 40) + 32 * t_);
        }
        glEnd();
        corners(200, k * 40, 32, k ? "coordinates of unit 0" : "coordinates of unit 1");
    }
    /* unit 1 alone */
    ActiveTexture(GL_TEXTURE0_ARB);
    glDisable(GL_TEXTURE_2D);
    ActiveTexture(GL_TEXTURE1_ARB);
    glBindTexture(GL_TEXTURE_2D, c);
    glBegin(GL_QUADS);
    for (int i = 0; i < 4; i++) {
        float s = i == 1 || i == 2, t_ = i > 1;
        MultiTexCoord2f(GL_TEXTURE1_ARB, s, t_);
        glVertex2f(200 + 32 * s, 80 + 32 * t_);
    }
    glEnd();
    corners(200, 80, 32, "unit 1 alone");
    glDeleteTextures(1, &c);
    glDeleteTextures(1, &w); }
    glDisable(GL_TEXTURE_2D);
    ActiveTexture(GL_TEXTURE0_ARB);
    glDeleteTextures(2, n);
    ERR(0);
}
static void s_perspective(void)
{
    GLuint n = checker(64, FALSE);
    glEnable(GL_TEXTURE_2D);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 100);
    glMatrixMode(GL_MODELVIEW);
    /* a floor from z -1 to -9: the texture's middle is at z -5 */
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex3f(-1, -1, -1); glTexCoord2f(1, 0); glVertex3f(1, -1, -1);
    glTexCoord2f(1, 1); glVertex3f(1, -1, -9); glTexCoord2f(0, 1); glVertex3f(-1, -1, -9);
    glEnd();
    /* row y is at the distance 1 / (1 - y / 128) */
    see(60, 50, 255, 0, 0, "near, left"); see(190, 50, 0, 255, 0, "near, right"); see(115, 95, 255, 0, 0, "just before the middle");
    see(141, 95, 0, 255, 0, "just before the middle"); see(118, 108, 0, 0, 255, "just behind the middle"); see(138, 108, 255, 255, 255, "just behind the middle");
    see(128, 120, 0, 0, 0, "above"); see(80, 108, 0, 0, 0, "beside it");
    glDeleteTextures(1, &n);
}
static void s_near(void)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 100);
    glMatrixMode(GL_MODELVIEW);
    glColor3f(0, 1, 1);
    glBegin(GL_TRIANGLES);
    glVertex3f(-5, 1, -5); glVertex3f(5, 1, -5); glVertex3f(0, 1, 50);
    glEnd();
    see(128, 200, 0, 255, 255, "a triangle through the eye"); see(128, 250, 0, 255, 255, "a triangle through the eye"); see(128, 140, 0, 0, 0, "behind it");
    /* far larger than the window */
    glLoadIdentity();
    glColor3f(1, 0, 1);
    glBegin(GL_TRIANGLES);
    glVertex3f(-5000, -5000, -2); glVertex3f(5000, -5000, -2); glVertex3f(0, 9000, -2);
    glEnd();
    see(3, 3, 255, 0, 255, "a huge triangle"); see(250, 250, 255, 0, 255, "a huge triangle");

    /* Homogeneous coordinates. For w = 2, |x| > 1 is still visible.
     * The same rectangle outside either depth plane must not cover it. */
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glClear(GL_COLOR_BUFFER_BIT);
    for (int i = 0; i < 4; i++) {
        const float w = i == 3 ? -2 : 2, z = i == 1 ? -2.01f : i == 2 ? 2.01f : 0;
        glColor3f(i != 0, i == 0, 0);
        glBegin(GL_QUADS);
        glVertex4f(-1.5f, -1.5f, z, w); glVertex4f(1.5f, -1.5f, z, w);
        glVertex4f(1.5f, 2, z, w); glVertex4f(-1.5f, 2, z, w);
        glEnd();
    }
    see(36, 128, 0, 255, 0, "inside with w = 2");
    see(128, 128, 0, 255, 0, "behind the eye and beyond near/far planes");
    see(30, 128, 0, 0, 0, "outside the projected rectangle");

    /* Switch from scale and translation to a matrix with off-diagonal terms. */
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(1, 1, 0);
    glScalef(0.5f, 0.5f, 1);
    glTranslatef(0.5f, 0, 0);
    quad(0, 0, 1, 1, 0);
    glColor3f(0, 0, 1);
    glRotatef(90, 0, 0, 1);
    quad(0, 0, 1, 1, 0);
    see(190, 160, 255, 255, 0, "axis-aligned quad");
    see(130, 160, 0, 0, 255, "rotated quad");
}
static void lit_quad(int x, int y)
{
    glBegin(GL_QUADS);
    glVertex2f((float)x, (float)y); glVertex2f((float)x + 20, (float)y); glVertex2f((float)x + 20, (float)y + 20); glVertex2f((float)x, (float)y + 20);
    glEnd();
}
static void s_light(void)
{
    static const float zero[4] = { 0, 0, 0, 1 }, sun[4] = { 0, 0, 1, 0 }, side[4] = { 0.8f, 0, 0.6f, 0 }, red[4] = { 0.8f, 0, 0, 1 },
                       white[4] = { 1, 1, 1, 1 }, dim[4] = { 0.5f, 0.5f, 0.5f, 1 }, lamp[4] = { 10, 110, 10, 1 }, down[3] = { 0, 0, -1 };
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, zero);
    glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, red);
    glLightfv(GL_LIGHT0, GL_POSITION, sun);
    glNormal3f(0, 0, 1);
    lit_quad(0, 0);
    see(10, 10, 204, 0, 0, "diffuse, head on");
    glLightfv(GL_LIGHT0, GL_POSITION, side);
    lit_quad(30, 0);
    see(40, 10, 122, 0, 0, "diffuse, from the side");
    glNormal3f(0, 0, -1);
    lit_quad(60, 0);
    see(70, 10, 0, 0, 0, "diffuse, from behind");
    glNormal3f(0, 0, 5);
    glEnable(GL_NORMALIZE);
    lit_quad(90, 0);
    see(100, 10, 122, 0, 0, "GL_NORMALIZE");
    glPushMatrix();
    glScalef(2, 2, 2);
    lit_quad(60, 0);
    glPopMatrix();
    see(140, 20, 122, 0, 0, "GL_NORMALIZE and a scale");
    glDisable(GL_NORMALIZE);
    glNormal3f(0, 0, 1);
    glLightfv(GL_LIGHT0, GL_AMBIENT, dim);
    lit_quad(180, 0);
    see(190, 10, 224, 0, 0, "and ambient");
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, dim);
    glLightfv(GL_LIGHT0, GL_AMBIENT, zero);
    glDisable(GL_LIGHT0);
    lit_quad(210, 0);
    see(220, 10, 102, 0, 0, "the scene's ambient");
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, zero);
    glMaterialfv(GL_FRONT, GL_EMISSION, dim);
    lit_quad(0, 60);
    see(10, 70, 128, 128, 128, "emission");
    glMaterialfv(GL_FRONT, GL_EMISSION, zero);
    /* specular: half between (0.8, 0, 0.6) and the eye: cos^2 = (1 + 0.6) / 2 */
    glEnable(GL_LIGHT0);
    glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, zero);
    glMaterialfv(GL_FRONT, GL_SPECULAR, white);
    glMaterialf(GL_FRONT, GL_SHININESS, 2);
    lit_quad(30, 60);
    see(40, 70, 204, 204, 204, "specular");
    glMaterialf(GL_FRONT, GL_SHININESS, 8);
    lit_quad(60, 60);
    see(70, 70, 104, 104, 104, "specular, shininess 8");
    glMaterialfv(GL_FRONT, GL_SPECULAR, zero);
    /* a lamp near by, weaker with distance; at (10, 110) its light falls straight */
    glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, white);
    glLightfv(GL_LIGHT0, GL_POSITION, lamp);
    glLightf(GL_LIGHT0, GL_CONSTANT_ATTENUATION, 1);
    glLightf(GL_LIGHT0, GL_LINEAR_ATTENUATION, 0.1f);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(10, 110); glVertex2f(0, 100); glVertex2f(20, 100); glVertex2f(20, 120); glVertex2f(0, 120); glVertex2f(0, 100);
    glEnd();
    see(10, 110, 128, 128, 128, "a lamp and its distance");
    glLightf(GL_LIGHT0, GL_LINEAR_ATTENUATION, 0);
    glLightfv(GL_LIGHT0, GL_SPOT_DIRECTION, down);
    glLightf(GL_LIGHT0, GL_SPOT_CUTOFF, 30);
    glPushMatrix();
    glTranslatef(30, 0, 0);
    glLightfv(GL_LIGHT0, GL_POSITION, lamp);
    glPopMatrix();
    glBegin(GL_TRIANGLE_FAN);           /* corners at 45 degrees and more: dark */
    glVertex2f(40, 110); glVertex2f(30, 100); glVertex2f(50, 100); glVertex2f(50, 120); glVertex2f(30, 120); glVertex2f(30, 100);
    glEnd();
    see(40, 110, 240, 240, 240, "a spot's middle"); see(31, 101, 36, 36, 36, "out of the spot");
    glLightf(GL_LIGHT0, GL_SPOT_CUTOFF, 180);
    /* colours as material */
    glLightfv(GL_LIGHT0, GL_POSITION, sun);
    glEnable(GL_COLOR_MATERIAL);
    glColor3f(0, 0.5f, 1);
    lit_quad(60, 100);
    see(70, 110, 0, 128, 255, "GL_COLOR_MATERIAL");
    glBegin(GL_QUADS);
    glColor3f(1, 0, 0); glVertex2f(90, 100); glColor3f(0, 1, 0); glVertex2f(110, 100); glVertex2f(110, 120); glColor3f(1, 0, 0); glVertex2f(90, 120);
    glEnd();
    see(91, 110, 240, 15, 0, "GL_COLOR_MATERIAL in a primitive"); see(108, 110, 20, 235, 0, "GL_COLOR_MATERIAL in a primitive");
    glDisable(GL_COLOR_MATERIAL);
    /* two sides */
    glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, red);
    glMaterialfv(GL_BACK, GL_AMBIENT_AND_DIFFUSE, dim);
    glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, 1);
    glNormal3f(0, 0, 1);
    lit_quad(120, 100);
    see(130, 110, 204, 0, 0, "the front of two sides");
    glNormal3f(0, 0, -1);
    glBegin(GL_QUADS);
    glVertex2f(150, 100); glVertex2f(150, 120); glVertex2f(170, 120); glVertex2f(170, 100);
    glEnd();
    see(160, 110, 128, 128, 128, "the back of two sides");
    glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, 0);
    /* the specular part not under the texture */
    if (has("GL_EXT_separate_specular_color")) {
        GLuint n = one_colour(GL_RGB, 0, 0, 0, 255);
        glNormal3f(0, 0, 1);
        glEnable(GL_TEXTURE_2D);
        glMaterialfv(GL_FRONT, GL_SPECULAR, dim);
        lit_quad(180, 100);
        see(190, 110, 0, 0, 0, "specular under a black texture");
        glLightModeli(GL_LIGHT_MODEL_COLOR_CONTROL_EXT, GL_SEPARATE_SPECULAR_COLOR_EXT);
        lit_quad(210, 100);
        see(220, 110, 128, 128, 128, "specular over a black texture");
        glLightModeli(GL_LIGHT_MODEL_COLOR_CONTROL_EXT, GL_SINGLE_COLOR_EXT);
        glDeleteTextures(1, &n);
    }
    ERR(0);
}
static void s_fog(void)
{
    static const float c[4] = { 0, 0, 1, 1 };
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, W, 0, H, 0, 100);
    glMatrixMode(GL_MODELVIEW);
    glEnable(GL_FOG);
    glFogfv(GL_FOG_COLOR, c);
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, 10);
    glFogf(GL_FOG_END, 50);
    glColor3f(1, 1, 0);
    quad(0, 0, 20, 20, -5);
    quad(30, 0, 50, 20, -20);
    quad(60, 0, 80, 20, -60);
    see(10, 10, 255, 255, 0, "before the fog"); see(40, 10, 191, 191, 64, "in the fog"); see(70, 10, 0, 0, 255, "behind the fog");
    glFogi(GL_FOG_MODE, GL_EXP);
    glFogf(GL_FOG_DENSITY, 0.05f);
    quad(0, 40, 20, 60, -20);
    see(10, 50, 94, 94, 161, "GL_EXP");
    glFogi(GL_FOG_MODE, GL_EXP2);
    quad(30, 40, 50, 60, -10);
    see(40, 50, 199, 199, 56, "GL_EXP2");
    /* over a slope */
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glBegin(GL_QUADS);
    glVertex3f(100, 0, -10); glVertex3f(140, 0, -50); glVertex3f(140, 40, -50); glVertex3f(100, 40, -10);
    glEnd();
    see(120, 20, 125, 125, 130, "a slope in the fog");
}
static void s_clip(void)
{
    static const double left[4] = { 1, 0, 0, -50 }, low[4] = { 0, -1, 0, 100 };
    double e[4];
    glEnable(GL_CLIP_PLANE0);
    glClipPlane(GL_CLIP_PLANE0, left);          /* x > 50 */
    glColor3f(1, 1, 1);
    quad(0, 0, 100, 200, 0);
    see(48, 50, 0, 0, 0, "clipped"); see(52, 50, 255, 255, 255, "not clipped");
    glEnable(GL_CLIP_PLANE1);
    glClipPlane(GL_CLIP_PLANE1, low);           /* y < 100 */
    glColor3f(1, 0, 0);
    quad(0, 0, 100, 200, 0);
    see(75, 98, 255, 0, 0, "two planes"); see(75, 102, 255, 255, 255, "two planes");
    glGetClipPlane(GL_CLIP_PLANE0, e);
    isf(e[3], -50, "glGetClipPlane");
    glBegin(GL_LINES);
    glVertex2f(0, 50.5f); glVertex2f(200, 50.5f);
    glEnd();
    see(40, 50, 0, 0, 0, "a line clipped"); see(150, 50, 255, 0, 0, "a line not clipped");
}
static void s_lines(void)
{
    glBegin(GL_LINES);
    glVertex2f(10, 10.5f); glVertex2f(30, 10.5f);
    glVertex2f(40.5f, 10); glVertex2f(40.5f, 30);
    glVertex2f(50, 10); glVertex2f(70, 30);
    glEnd();
    see(10, 10, 255, 255, 255, "a level line"); see(28, 10, 255, 255, 255, "a level line"); see(20, 11, 0, 0, 0, "above it"); see(20, 9, 0, 0, 0, "below it");
    see(40, 11, 255, 255, 255, "an upright line"); see(40, 28, 255, 255, 255, "an upright line"); see(39, 20, 0, 0, 0, "left of it"); see(41, 20, 0, 0, 0, "right of it");
    see(60, 20, 255, 255, 255, "a diagonal line"); see(63, 20, 0, 0, 0, "beside it");
    glColor3f(1, 0, 0);
    glBegin(GL_LINE_LOOP);
    glVertex2f(80.5f, 10.5f); glVertex2f(100.5f, 10.5f); glVertex2f(100.5f, 30.5f); glVertex2f(80.5f, 30.5f);
    glEnd();
    see(90, 10, 255, 0, 0, "a loop"); see(100, 20, 255, 0, 0, "a loop"); see(90, 30, 255, 0, 0, "a loop"); see(80, 20, 255, 0, 0, "a loop"); see(90, 20, 0, 0, 0, "in the loop");
    glLineWidth(5);
    glBegin(GL_LINE_STRIP);
    glVertex2f(110, 20.5f); glVertex2f(130, 20.5f);
    glEnd();
    see(120, 18, 255, 0, 0, "a wide line"); see(120, 22, 255, 0, 0, "a wide line"); see(120, 24, 0, 0, 0, "above it"); see(120, 16, 0, 0, 0, "below it");
    glLineWidth(1);
    glPointSize(1);
    glBegin(GL_POINTS);
    glVertex2f(140.5f, 20.5f);
    glEnd();
    see(140, 20, 255, 0, 0, "a point"); see(141, 20, 0, 0, 0, "beside it"); see(140, 21, 0, 0, 0, "above it");
    glPointSize(6);
    glBegin(GL_POINTS);
    glVertex2f(160, 20);
    glEnd();
    see(157, 17, 255, 0, 0, "a large point"); see(162, 22, 255, 0, 0, "a large point"); see(156, 20, 0, 0, 0, "beside it"); see(163, 20, 0, 0, 0, "beside it");
    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    glColor3f(0, 1, 0);
    glBegin(GL_POLYGON);
    glVertex2f(180.5f, 10.5f); glVertex2f(210.5f, 10.5f); glVertex2f(210.5f, 40.5f); glVertex2f(180.5f, 40.5f);
    glEnd();
    see(195, 10, 0, 255, 0, "a polygon's edge"); see(195, 25, 0, 0, 0, "no edge inside it");
    glBegin(GL_TRIANGLES);
    glVertex2f(180.5f, 50.5f); glEdgeFlag(0); glVertex2f(210.5f, 50.5f); glEdgeFlag(1); glVertex2f(180.5f, 80.5f);
    glEnd();
    see(195, 50, 0, 255, 0, "an edge"); see(180, 65, 0, 255, 0, "an edge"); see(195, 65, 0, 0, 0, "glEdgeFlag(0)");
}
static void s_arrays(void)
{
    static const float v[4][3] = { { 0, 0, 0 }, { 40, 0, 0 }, { 40, 40, 0 }, { 0, 40, 0 } };
    static const short vs[4][2] = { { 50, 0 }, { 90, 0 }, { 90, 40 }, { 50, 40 } };
    static const BYTE c[4][4] = { { 255, 0, 0, 255 }, { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 255, 0, 255 } };
    static const float cf[4][3] = { { 0, 0, 1 }, { 0, 0, 1 }, { 1, 1, 1 }, { 1, 1, 1 } };
    static const BYTE i8[] = { 0, 1, 2, 0, 2, 3 };
    static const WORD i16[] = { 0, 1, 2, 3 };
    static const DWORD i32[] = { 1, 2, 0, 3 };
    struct { float s, t; BYTE c[4]; float v[3]; } all[4];
    GLuint n = checker(32, FALSE);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, v);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, c);
    glDrawArrays(GL_QUADS, 0, 4);
    see(20, 5, 223, 32, 0, "glDrawArrays"); see(20, 35, 32, 223, 0, "glDrawArrays");
    glVertexPointer(2, GL_SHORT, 0, vs);
    glColorPointer(3, GL_FLOAT, 0, cf);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_BYTE, i8);
    see(70, 5, 32, 32, 255, "glDrawElements, other types"); see(70, 35, 223, 223, 255, "glDrawElements, other types");
    glVertexPointer(3, GL_FLOAT, 0, v);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, c);
    glTranslatef(100, 0, 0);
    glDrawElements(GL_QUADS, 4, GL_UNSIGNED_SHORT, i16);
    see(120, 5, 223, 32, 0, "quads by words");
    glTranslatef(50, 0, 0);
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_INT, i32);
    see(155, 35, 32, 223, 0, "a strip by integers"); see(185, 5, 223, 32, 0, "a strip by integers");
    glTranslatef(50, 0, 0);
    glBegin(GL_QUADS);
    for (int i = 0; i < 4; i++)
        glArrayElement(i);
    glEnd();
    see(220, 5, 223, 32, 0, "glArrayElement");
    glDisableClientState(GL_COLOR_ARRAY);
    glColor3f(1, 0, 1);
    glLoadIdentity();
    glTranslatef(0, 50, 0);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    see(20, 70, 255, 0, 255, "one colour for all");
    for (int i = 0; i < 4; i++) {
        all[i].s = i == 1 || i == 2;
        all[i].t = i > 1;
        memset(all[i].c, 255, 4);
        memcpy(all[i].v, v[i], 12);
    }
    glEnable(GL_TEXTURE_2D);
    glInterleavedArrays(GL_T2F_C4UB_V3F, 0, all);
    glTranslatef(50, 0, 0);
    glDrawArrays(GL_QUADS, 0, 4);
    corners(50, 50, 40, "glInterleavedArrays");
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDeleteTextures(1, &n);
    ERR(0);
}
static void s_lists(void)
{
    static const float v[4][3] = { { 0, 0, 0 }, { 20, 0, 0 }, { 20, 20, 0 }, { 0, 20, 0 } };
    static const float sun[4] = { 0, 0, 1, 0 };
    static const BYTE names[] = { 0, 1, 1, 0 };
    static const BYTE tex[] = { 0, 255, 0 };
    GLuint l = glGenLists(4), n;
    is(l != 0, 1, "glGenLists");
    glNewList(l, GL_COMPILE);
    glColor3f(1, 0, 0);
    lit_quad(0, 0);
    glTranslatef(30, 0, 0);
    glEndList();
    see(10, 10, 0, 0, 0, "GL_COMPILE does not draw");
    glPushMatrix();
    glCallList(l);
    glCallList(l);
    see(10, 10, 255, 0, 0, "a list"); see(40, 10, 255, 0, 0, "a list a second time");
    glNewList(l + 1, GL_COMPILE_AND_EXECUTE);
    glColor3fv(v[0]);
    glColor3ub(0, 255, 0);
    lit_quad(0, 0);
    glTranslatef(30, 0, 0);
    glEndList();
    see(70, 10, 0, 255, 0, "GL_COMPILE_AND_EXECUTE");
    glPopMatrix();
    glPushMatrix();
    glTranslatef(0, 30, 0);
    glListBase(l);
    glCallLists(4, GL_UNSIGNED_BYTE, names);
    glPopMatrix();
    see(10, 40, 255, 0, 0, "glCallLists 1"); see(40, 40, 0, 255, 0, "glCallLists 2"); see(70, 40, 0, 255, 0, "glCallLists 3"); see(100, 40, 255, 0, 0, "glCallLists 4");
    /* with a list inside, arrays, a light and a texture */
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, v);
    glGenTextures(1, &n);
    glNewList(l + 2, GL_COMPILE);
    glPushMatrix();
    glLightfv(GL_LIGHT0, GL_POSITION, sun);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glNormal3f(0, 0, 1);
    glDrawArrays(GL_QUADS, 0, 4);
    glDisable(GL_LIGHTING);
    glTranslatef(30, 0, 0);
    glCallList(l);
    glColor3f(1, 1, 1);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, 3, 1, 1, 0, GL_RGB, GL_UNSIGNED_BYTE, tex);
    lit_quad(0, 0);
    glDisable(GL_TEXTURE_2D);
    glPopMatrix();
    glEndList();
    glDisableClientState(GL_VERTEX_ARRAY);
    glTranslatef(0, 60, 0);
    glCallList(l + 2);
    see(10, 70, 214, 214, 214, "arrays and a light in a list"); see(40, 70, 255, 0, 0, "a list in a list"); see(70, 70, 0, 255, 0, "a texture in a list");
    is(glIsList(l + 2), 1, "glIsList"); is(glIsList(l + 3), 1, "glIsList of an empty one");
    glDeleteLists(l, 4);
    is(glIsList(l + 2), 0, "glIsList of a deleted one");
    glDeleteTextures(1, &n);
    glNewList(0, GL_COMPILE);
    ERR(GL_INVALID_VALUE);
    glEndList();
    ERR(GL_INVALID_OPERATION);
}
static void s_pixels(void)
{
    static BYTE p[40 * 30 * 4], q[40 * 30 * 4];
    static const BYTE bits[8] = { 0xF0, 0xF0, 0xF0, 0xF0, 0x0F, 0x0F, 0x0F, 0x0F };
    int same = 1;
    WORD w[2];
    for (int i = 0; i < 40 * 30; i++)
        p[4 * i] = (BYTE)(i % 40 * 6), p[4 * i + 1] = (BYTE)(i / 40 * 8), p[4 * i + 2] = (BYTE)(i & 1 ? 255 : 0), p[4 * i + 3] = 255;
    glRasterPos2i(10, 20);
    glDrawPixels(40, 30, GL_RGBA, GL_UNSIGNED_BYTE, p);
    glReadPixels(10, 20, 40, 30, GL_RGBA, GL_UNSIGNED_BYTE, q);
    for (int i = 0; i < 40 * 30 * 4; i++)
        same &= abs(p[i] - q[i]) < 9 || (i & 3) == 3;
    is(same, 1, "glDrawPixels and glReadPixels");
    see(9, 20, 0, 0, 0, "left of it"); see(10, 50, 0, 0, 0, "above it");
    glPixelZoom(2, 3);
    glRasterPos2i(60, 20);
    glDrawPixels(10, 10, GL_RGBA, GL_UNSIGNED_BYTE, p);         /* its row has 10 pixels of p's first 100 */
    see(60, 20, 0, 0, 0, "glPixelZoom"); see(62, 22, p[4], p[5], p[6], "glPixelZoom"); see(78, 48, p[99 * 4], p[99 * 4 + 1], p[99 * 4 + 2], "glPixelZoom");
    glPixelZoom(1, 1);
    glRasterPos2i(100, 20);
    glCopyPixels(10, 20, 40, 30, GL_COLOR);
    see(101, 20, 6, 0, 255, "glCopyPixels"); see(138, 48, 228, 224, 0, "glCopyPixels");
    glColor3f(1, 1, 0);
    glRasterPos2i(10, 100);
    glBitmap(8, 8, 0, 0, 10, 0, bits);
    glBitmap(8, 8, 0, 0, 10, 0, bits);
    see(10, 100, 255, 255, 0, "glBitmap"); see(13, 103, 255, 255, 0, "glBitmap"); see(14, 103, 0, 0, 0, "glBitmap"); see(14, 104, 255, 255, 0, "glBitmap");
    see(17, 107, 255, 255, 0, "glBitmap"); see(13, 104, 0, 0, 0, "glBitmap"); see(20, 100, 255, 255, 0, "the next glBitmap"); see(27, 107, 255, 255, 0, "the next glBitmap");
    glReadPixels(10, 100, 1, 1, GL_RGB, 0x8363, w);
    is(w[0], glGetError() ? w[0] : 0xFFE0, "565");
    { float r[4]; GLboolean ok;
    glGetFloatv(GL_CURRENT_RASTER_POSITION, r);
    isf(r[0], 30, "the raster position");
    glRasterPos2i(-10, 0);
    glGetBooleanv(GL_CURRENT_RASTER_POSITION_VALID, &ok);
    is(ok, 0, "a raster position outside"); }
    ERR(0);
}
static void s_state(void)
{
    GLint v[4];
    float m[16];
    GLboolean b;
    glColor3f(0.25f, 0.5f, 0.75f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_COLOR, GL_ZERO);
    glPushAttrib(GL_COLOR_BUFFER_BIT | GL_CURRENT_BIT);
    glColor3f(1, 1, 1);
    glBlendFunc(GL_ONE, GL_ONE);
    glDisable(GL_BLEND);
    glPopAttrib();
    glGetIntegerv(GL_BLEND_SRC, v);
    is(v[0], GL_DST_COLOR, "GL_BLEND_SRC after glPopAttrib");
    glGetFloatv(GL_CURRENT_COLOR, m);
    isf(m[2], 0.75, "GL_CURRENT_COLOR");
    is(glIsEnabled(GL_BLEND), 1, "GL_BLEND");
    glDisable(GL_BLEND);
    glLoadIdentity();
    glTranslatef(1, 2, 3);
    glPushMatrix();
    glScalef(2, 2, 2);
    glRotatef(90, 0, 0, 1);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    isf(m[1], 2, "a turned matrix"); isf(m[4], -2, "a turned matrix"); isf(m[0], 0, "a turned matrix"); isf(m[13], 2, "a turned matrix");
    glPopMatrix();
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    isf(m[0], 1, "glPopMatrix"); isf(m[14], 3, "glPopMatrix");
    glPopMatrix();
    ERR(GL_STACK_UNDERFLOW);
    glGetIntegerv(GL_VIEWPORT, v);
    is(v[2], W, "GL_VIEWPORT");
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, v);
    is(v[0] >= 256, 1, "GL_MAX_TEXTURE_SIZE");
    glGetBooleanv(GL_DOUBLEBUFFER, &b);
    is(b, 1, "GL_DOUBLEBUFFER");
    glEnable(0x1234);
    ERR(GL_INVALID_ENUM);
    ERR(0);
    glBegin(GL_TRIANGLES);
    glEnable(GL_BLEND);
    glEnd();
    ERR(GL_INVALID_OPERATION);
    is(glIsEnabled(GL_BLEND), 0, "a call between glBegin and glEnd");
}
static void s_eval(void)
{
    static const float p[2][2][3] = { { { 10, 10, 0 }, { 110, 10, 0 } }, { { 10, 110, 0 }, { 110, 110, 0 } } };
    static const float c[2][4] = { { 1, 0, 0, 1 }, { 0, 0, 1, 1 } };
    static const float arc[3][3] = { { 130, 10, 0 }, { 180, 110, 0 }, { 230, 10, 0 } };
    glMap2f(GL_MAP2_VERTEX_3, 0, 1, 3, 2, 0, 1, 6, 2, &p[0][0][0]);
    glEnable(GL_MAP2_VERTEX_3);
    glMapGrid2f(5, 0, 1, 5, 0, 1);
    glColor3f(0, 1, 0);
    glEvalMesh2(GL_FILL, 0, 5, 0, 5);
    see(12, 12, 0, 255, 0, "glEvalMesh2"); see(108, 108, 0, 255, 0, "glEvalMesh2"); see(60, 60, 0, 255, 0, "glEvalMesh2"); see(112, 60, 0, 0, 0, "beside it");
    glMap1f(GL_MAP1_VERTEX_3, 0, 1, 3, 3, &arc[0][0]);
    glMap1f(GL_MAP1_COLOR_4, 0, 1, 4, 2, &c[0][0]);
    glEnable(GL_MAP1_VERTEX_3);
    glEnable(GL_MAP1_COLOR_4);
    glPointSize(5);
    glBegin(GL_POINTS);
    glEvalCoord1f(0.5f);
    glEvalCoord1f(0);
    glEnd();
    see(180, 60, 128, 0, 128, "the top of an arc"); see(130, 10, 255, 0, 0, "its beginning");
    { float col[4]; glGetFloatv(GL_CURRENT_COLOR, col); isf(col[1], 1, "the colour stays"); }
}
static void s_select(void)
{
    GLuint buf[64];
    float fb[64];
    int n;
    glSelectBuffer(64, buf);
    glRenderMode(GL_SELECT);
    glInitNames();
    glPushName(1);
    quad(10, 10, 20, 20, 0);
    glLoadName(2);
    quad(-50, 10, -20, 20, 0);          /* outside */
    glLoadName(3);
    glPushName(4);
    quad(30, 10, 50, 20, 50);
    glPopName();
    n = glRenderMode(GL_RENDER);
    is(n, 2, "hits");
    is((int)buf[0], 1, "names of the first"); is((int)buf[3], 1, "the first name"); is((int)buf[4], 2, "names of the second"); is((int)buf[8], 4, "its second name");
    isf(buf[1] / 4294967295.0, 0.5, "the first one's depth"); isf(buf[5] / 4294967295.0, 0.25, "the second one's depth");
    see(15, 15, 0, 0, 0, "nothing is drawn");
    glFeedbackBuffer(64, GL_2D, fb);
    glRenderMode(GL_FEEDBACK);
    glPassThrough(7);
    glBegin(GL_TRIANGLES);
    glVertex2f(10, 10); glVertex2f(50, 10); glVertex2f(10, 60);
    glEnd();
    n = glRenderMode(GL_RENDER);
    is(n, 10, "numbers");
    isf(fb[0], GL_PASS_THROUGH_TOKEN, "a token"); isf(fb[1], 7, "glPassThrough"); isf(fb[2], GL_POLYGON_TOKEN, "a token"); isf(fb[3], 3, "corners");
    isf(fb[6], 50, "a corner"); isf(fb[9], 60, "a corner");
}
static void s_texgen(void)
{
    GLuint n = checker(64, FALSE);
    static const float s[4] = { 1 / 64.0f, 0, 0, 0 }, t[4] = { 0, 1 / 64.0f, 0, 0 };
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);
    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
    glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
    glTexGenfv(GL_S, GL_OBJECT_PLANE, s);
    glTexGenfv(GL_T, GL_OBJECT_PLANE, t);
    glPushMatrix();
    glTranslatef(20, 0, 0);
    quad(0, 0, 64, 64, 0);
    glPopMatrix();
    corners(20, 0, 64, "GL_OBJECT_LINEAR");
    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glTexGenfv(GL_S, GL_EYE_PLANE, s);
    glTexGenfv(GL_T, GL_EYE_PLANE, t);
    glPushMatrix();
    glTranslatef(128, 0, 0);
    quad(0, 0, 64, 64, 0);
    glPopMatrix();
    corners(128, 0, 64, "GL_EYE_LINEAR");
    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_SPHERE_MAP);
    glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_SPHERE_MAP);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 100);
    glMatrixMode(GL_MODELVIEW);
    glNormal3f(0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    quad(-2, -2, 2, 2, -2);
    /* towards the eye the reflected ray's s is 1/2 + x/2 */
    corners(0, 0, 256, "GL_SPHERE_MAP");
    /* the texture matrix */
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glMatrixMode(GL_TEXTURE);
    glTranslatef(0.5f, 0.5f, 0);
    glMatrixMode(GL_MODELVIEW);
    glClear(GL_COLOR_BUFFER_BIT);
    quad(-2, -2, 2, 2, -2);
    see(64, 64, 255, 255, 255, "the texture matrix"); see(192, 64, 0, 0, 255, "the texture matrix"); see(192, 192, 255, 0, 0, "the texture matrix");
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glDeleteTextures(1, &n);
}
/* nothing but glBindTexture between the pictures */
static void s_binding(void)
{
    static const GLenum kind[6] = { GL_RGB, GL_RGBA, GL_LUMINANCE, GL_RGB, GL_ALPHA, GL_RGB };
    static const BYTE texel[6][4] = { { 255, 0, 0 }, { 0, 255, 0, 255 }, { 128 }, { 0, 0, 255 }, { 255 }, { 255, 255, 0 } };
    static const BYTE want[6][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 128, 128, 128 }, { 0, 0, 255 }, { 255, 255, 255 }, { 255, 255, 0 } };
    BYTE t[16 * 4];
    GLuint n[6];
    glGenTextures(6, n);
    for (int i = 0; i < 6; i++) {
        int size = kind[i] == GL_RGB ? 3 : kind[i] == GL_RGBA ? 4 : 1;
        for (int k = 0; k < 16 * size; k++)
            t[k] = texel[i][k % size];
        glBindTexture(GL_TEXTURE_2D, n[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, i & 1 ? GL_LINEAR : GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)kind[i], 4, 4, 0, kind[i], GL_UNSIGNED_BYTE, t);
    }
    glEnable(GL_TEXTURE_2D);
    for (int round = 0; round < 2; round++)
        for (int i = 0; i < 6; i++) {
            glBindTexture(GL_TEXTURE_2D, n[i]);
            quad(i * 40, round * 40, i * 40 + 32, round * 40 + 32, 0);
        }
    for (int round = 0; round < 2; round++)
        for (int i = 0; i < 6; i++)
            see(i * 40 + 16, round * 40 + 16, want[i][0], want[i][1], want[i][2], "the texture bound last");
    glDeleteTextures(6, n);
    ERR(0);
}
/* rows long enough for the driver to convert several pixels at once: the
 * texture must be the same as when it is given pixel by pixel */
static void s_rows(void)
{
    static const GLint kind[4] = { GL_RGB5, GL_RGB5_A1, GL_RGBA4, GL_RGBA8 };
    static const GLenum order[2] = { GL_RGBA, GL_BGRA_EXT };
    enum { WIDE = 32, HIGH = 4 };
    static BYTE t[WIDE * HIGH * 4], at_once[WIDE * HIGH * 4], one_by_one[WIDE * HIGH * 4];
    DWORD r = 1;
    for (int i = 0; i < (int)sizeof t; i++)
        t[i] = (BYTE)((r = r * 69069 + 1) >> 24);
    for (int k = 0; k < 4; k++)
        for (int o = 0; o < (has("GL_EXT_bgra") ? 2 : 1); o++)
            for (int path = 0; path < 2; path++) {
                int differ = 0;
                /* the second time by the code for glPixelTransfer, which is another */
                glPixelTransferf(GL_RED_SCALE, path ? 0.5f : 1);
                glPixelTransferf(GL_RED_BIAS, 0);
                glTexImage2D(GL_TEXTURE_2D, 0, kind[k], WIDE, HIGH, 0, order[o], GL_UNSIGNED_BYTE, NULL);
                for (int y = 0; y < HIGH; y++)
                    for (int x = 0; x < WIDE; x++)
                        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, 1, 1, order[o], GL_UNSIGNED_BYTE, t + 4 * (y * WIDE + x));
                glPixelTransferf(GL_RED_SCALE, 1);
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, one_by_one);
                glPixelTransferf(GL_RED_SCALE, path ? 0.5f : 1);
                glTexImage2D(GL_TEXTURE_2D, 0, kind[k], WIDE, HIGH, 0, order[o], GL_UNSIGNED_BYTE, t);
                /* and a part that is no whole number of fours */
                glTexSubImage2D(GL_TEXTURE_2D, 0, 3, 1, 13, 1, order[o], GL_UNSIGNED_BYTE, t + 4 * (WIDE + 3));
                glPixelTransferf(GL_RED_SCALE, 1);
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, at_once);
                for (int i = 0; i < (int)sizeof t; i++)
                    differ += at_once[i] != one_by_one[i];
                is(differ, 0, "bytes that differ from those given one by one");
                ERR(0);
            }
}
static void s_palette(void)
{
    PFNGLCOLORTABLEEXTPROC ColorTable = (PFNGLCOLORTABLEEXTPROC)wglGetProcAddress("glColorTableEXT");
    PFNGLGETCOLORTABLEEXTPROC GetTable = (PFNGLGETCOLORTABLEEXTPROC)wglGetProcAddress("glGetColorTableEXT");
    PFNGLGETCOLORTABLEPARAMETERIVEXTPROC GetTableSize =
        (PFNGLGETCOLORTABLEPARAMETERIVEXTPROC)wglGetProcAddress("glGetColorTableParameterivEXT");
    BYTE pal[256 * 3], back[256 * 3], t[16];
    GLint size = 0;
    GLuint n;
    if (!has("GL_EXT_paletted_texture") || !ColorTable) {
        say("%s: not offered", scene);
        return;
    }
    for (int i = 0; i < 256; i++)
        pal[3 * i] = (BYTE)i, pal[3 * i + 1] = (BYTE)(255 - i), pal[3 * i + 2] = 0;
    for (int i = 0; i < 16; i++)
        t[i] = (BYTE)(i * 16);
    glEnable(GL_TEXTURE_2D);
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT, 4, 4, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, t);
    ColorTable(GL_TEXTURE_2D, GL_RGB, 256, GL_RGB, GL_UNSIGNED_BYTE, pal);
    quad(0, 0, 64, 64, 0);
    see(8, 8, 0, 255, 0, "colour 0"); see(56, 56, 240, 15, 0, "colour 240"); see(24, 40, 144, 111, 0, "colour 144");
    for (int i = 0; i < 256; i++)
        pal[3 * i + 2] = 255;
    ColorTable(GL_TEXTURE_2D, GL_RGB, 256, GL_RGB, GL_UNSIGNED_BYTE, pal);
    quad(70, 0, 134, 64, 0);
    see(78, 8, 0, 255, 255, "other colours"); see(8, 8, 0, 255, 0, "what was drawn before");
    if (GetTable && GetTableSize) {
        GetTableSize(GL_TEXTURE_2D, GL_COLOR_TABLE_WIDTH_EXT, &size);
        is(size, 256, "the size of the palette");
        ZeroMemory(back, sizeof back);
        GetTable(GL_TEXTURE_2D, GL_RGB, GL_UNSIGNED_BYTE, back);
        is(memcmp(back, pal, sizeof pal), 0, "the palette read back");
    } else
        is(0, 1, "glGetColorTableEXT is there");
    glDeleteTextures(1, &n);
    ERR(0);
}
/* a palette for each texture, and one that keeps changing */
static void shared_colours(PFNGLCOLORTABLEEXTPROC table, int n)
{
    static BYTE pal[1024];
    for (int i = 0; i < 256; i++) {
        pal[4 * i] = (BYTE)(n % 32 * 8), pal[4 * i + 1] = (BYTE)(n / 32 * 8);
        pal[4 * i + 2] = (BYTE)(i == 255 ? 255 : 0), pal[4 * i + 3] = 255;
    }
    if (n & 1)
        for (int i = 0; i < 256; i++)
            MoveMemory(pal + 3 * i, pal + 4 * i, 3);
    table(GL_SHARED_TEXTURE_PALETTE_EXT, GL_RGB, 256, n & 1 ? GL_RGB : GL_RGBA, GL_UNSIGNED_BYTE, pal);
}
static void s_palettes(void)
{
    PFNGLCOLORTABLEEXTPROC ColorTable = (PFNGLCOLORTABLEEXTPROC)wglGetProcAddress("glColorTableEXT");
    static GLuint n[100];
    BYTE t[64], red[64 * 3], last[64];
    if (!has("GL_EXT_paletted_texture") || !has("GL_EXT_shared_texture_palette") || !ColorTable) {
        say("%s: not offered", scene);
        return;
    }
    for (int i = 0; i < 64; i++)
        t[i] = 0, last[i] = 255, red[3 * i] = 255, red[3 * i + 1] = red[3 * i + 2] = 0;
    glEnable(GL_TEXTURE_2D);
    glGenTextures(100, n);
    for (int i = 0; i < 100; i++) {
        glBindTexture(GL_TEXTURE_2D, n[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT, 8, 8, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, t);
    }
    for (int pass = 0; pass < 3; pass++) {
        glClear(GL_COLOR_BUFFER_BIT);
        for (int i = 0; i < 100; i++) {
            int x = i % 10 * 12, y = i / 10 * 12;
            shared_colours(ColorTable, i * 5 + pass);
            glBindTexture(GL_TEXTURE_2D, n[i]);
            quad((float)x, (float)y, (float)x + 12, (float)y + 12, 0);
        }
        for (int i = 0; i < 100; i += 9)
            see(i % 10 * 12 + 6, i / 10 * 12 + 6, (i * 5 + pass) % 32 * 8, (i * 5 + pass) / 32 * 8, 0, "a palette for each texture");
    }
    glBindTexture(GL_TEXTURE_2D, n[0]);
    for (int i = 0; i < 1000; i++) {
        shared_colours(ColorTable, i);
        quad((float)(i % 40 * 4), 130 + (float)(i / 40 * 4), (float)(i % 40 * 4 + 4), 134 + (float)(i / 40 * 4), 0);
    }
    for (int i = 0; i < 1000; i += 37)
        see(i % 40 * 4 + 2, 132 + i / 40 * 4, i % 32 * 8, i / 32 * 8, 0, "a palette that changes all the time");
    glBindTexture(GL_TEXTURE_2D, n[1]);
    shared_colours(ColorTable, 7);
    quad(200, 0, 220, 20, 0);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 4, 0, 4, 8, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, last);
    quad(220, 0, 240, 20, 0);
    see(210, 10, 56, 0, 0, "before a part is changed");
    see(225, 10, 56, 0, 0, "the part that stays"); see(235, 10, 56, 0, 255, "the part that is new");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 8, 8, 0, GL_RGB, GL_UNSIGNED_BYTE, red);
    quad(200, 20, 220, 40, 0);
    see(210, 30, 255, 0, 0, "without a palette");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT, 8, 8, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, last);
    quad(200, 40, 220, 60, 0);
    see(210, 50, 56, 0, 255, "with a palette again");
    glDeleteTextures(100, n);
    ERR(0);
}
static void s_long(void)
{
    /* more vertices than any buffer: pieces have to fit */
    glColor3f(1, 1, 1);
    glBegin(GL_TRIANGLE_STRIP);
    for (int i = 0; i <= 6000; i++) {
        float x = (float)i * 256 / 6000;
        glColor3f(i < 3000 ? 1 : 0, 1, 0);
        glVertex2f(x, 0);
        glVertex2f(x, 20);
    }
    glEnd();
    for (int x = 0; x < 256; x += 5)
        see(x, 10, x < 128 ? 255 : 0, 255, 0, "a long strip");
    glColor3f(0, 0, 1);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(128, 80);
    for (int i = 0; i <= 5000; i++) {   /* round a square */
        int side = i * 4 / 5000 & 3;
        float k = (float)(i % 1250) / 1250 * 80;
        glVertex2f(side == 0 ? 88 + k : side == 1 ? 168 : side == 2 ? 168 - k : 88, side == 0 ? 40 : side == 1 ? 40 + k : side == 2 ? 120 : 120 - k);
    }
    glEnd();
    for (int i = 0; i < 30; i++)
        see(90 + i * 13 % 76, 42 + i * 29 % 76, 0, 0, 255, "a long fan");
    glColor3f(1, 0, 0);
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < 5000; i++) {
        int side = i * 4 / 5000;
        float k = (float)(i % 1250) / 1250 * 40;
        glVertex2f(side == 0 ? 10.5f + k : side == 1 ? 50.5f : side == 2 ? 50.5f - k : 10.5f, side == 0 ? 60.5f : side == 1 ? 60.5f + k : side == 2 ? 100.5f : 100.5f - k);
    }
    glEnd();
    see(30, 60, 255, 0, 0, "a long loop"); see(50, 80, 255, 0, 0, "a long loop"); see(30, 100, 255, 0, 0, "a long loop"); see(10, 80, 255, 0, 0, "a long loop"); see(30, 80, 0, 0, 0, "in the loop");
    glBegin(GL_QUADS);
    for (int i = 0; i < 3000; i++) {
        float x = (float)(i % 100) * 2, y = 130 + (float)(i / 100) * 2;
        glColor3f((float)(i & 1), 1, 0);
        glVertex2f(x, y); glVertex2f(x + 2, y); glVertex2f(x + 2, y + 2); glVertex2f(x, y + 2);
    }
    glEnd();
    for (int i = 0; i < 30; i++)
        see(i * 2 * 3, 130 + i, i * 3 & 1 ? 255 : 0, 255, 0, "many quads");
}
static void s_many(void)
{
    /* more textures than the video memory holds: 80 of 256 KB */
    static GLuint n[80];
    static WORD t[256 * 256];
    glEnable(GL_TEXTURE_2D);
    glGenTextures(80, n);
    for (int i = 0; i < 80; i++) {
        BYTE *p = (BYTE *)t;
        for (int k = 0; k < 65536; k++)
            p[k] = (BYTE)(i * 3);
        glBindTexture(GL_TEXTURE_2D, n[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, 256, 256, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, t);
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 80; i++) {
            glBindTexture(GL_TEXTURE_2D, n[i]);
            quad((float)(i % 10 * 20), (float)(i / 10 * 20), (float)(i % 10 * 20 + 20), (float)(i / 10 * 20 + 20), 0);
        }
        for (int i = 0; i < 80; i++)
            see(i % 10 * 20 + 10, i / 10 * 20 + 10, i * 3, i * 3, i * 3, "one of many textures");
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glDeleteTextures(80, n);
    ERR(0);
}
static void s_names(void)
{
    /* more textures than the driver had numbers for once */
    enum { N = 1500 };
    static GLuint n[N];
    BYTE t[8 * 8 * 3];
    glEnable(GL_TEXTURE_2D);
    glGenTextures(N, n);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < N; i++) {
            for (int k = 0; k < 64; k++)
                t[3 * k] = (BYTE)(i % 16 * 16), t[3 * k + 1] = (BYTE)(i / 16 % 16 * 16), t[3 * k + 2] = (BYTE)(i / 256 * 40);
            glBindTexture(GL_TEXTURE_2D, n[i]);
            if (!pass) {
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 8, 8, 0, GL_RGB, GL_UNSIGNED_BYTE, t);
            }
            quad((float)(i % 50 * 4), (float)(i / 50 * 4), (float)(i % 50 * 4 + 4), (float)(i / 50 * 4 + 4), 0);
        }
        for (int i = 0; i < N; i += 7)
            see(i % 50 * 4 + 2, i / 50 * 4 + 2, i % 16 * 16, i / 16 % 16 * 16, i / 256 * 40, "one of 1500 textures");
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glDeleteTextures(N, n);
    ERR(0);
}
static void s_thin(void)
{
    /* a fan of thin triangles: the texture has to go through them unbent */
    BYTE t[32 * 3];
    GLuint n;
    for (int i = 0; i < 32; i++)
        t[3 * i] = t[3 * i + 1] = t[3 * i + 2] = i < 16 ? 0 : 255;
    glEnable(GL_TEXTURE_2D);
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 32, 1, 0, GL_RGB, GL_UNSIGNED_BYTE, t);
    glBegin(GL_TRIANGLE_FAN);
    glTexCoord2f(0, 0); glVertex2f(0, 10);
    for (int i = 0; i <= 220; i++) {
        const float x = 1.1f * (float)i;
        glTexCoord2f(x / 32, 0); glVertex2f(x, 110);
    }
    glEnd();
    for (int y = 50; y < 110; y += 10)
        for (int x = 8; x < (y - 12) * 242 / 100; x += 16) {
            int v = x / 16 % 2 * 255;
            see(x, y, v, v, v, "a stripe across thin triangles");
        }
    glDeleteTextures(1, &n);
    ERR(0);
}
static GLuint indexed(const BYTE *t)
{
    GLuint n;
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT, 8, 8, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, t);
    return n;
}
static void s_shared(void)
{
    /* Half-Life loads the shared palette and never enables it */
    PFNGLCOLORTABLEEXTPROC ColorTable = (PFNGLCOLORTABLEEXTPROC)wglGetProcAddress("glColorTableEXT");
    BYTE pal[256 * 3], own[256 * 3], t[64];
    GLuint n, m;
    if (!has("GL_EXT_shared_texture_palette") || !ColorTable) {
        say("%s: not offered", scene);
        return;
    }
    for (int i = 0; i < 256; i++) {
        pal[3 * i] = 255, pal[3 * i + 1] = 128, pal[3 * i + 2] = 0;
        own[3 * i] = 0, own[3 * i + 1] = 0, own[3 * i + 2] = 255;
    }
    for (int i = 0; i < 64; i++)
        t[i] = (BYTE)(i * 4);
    glEnable(GL_TEXTURE_2D);
    ColorTable(GL_SHARED_TEXTURE_PALETTE_EXT, GL_RGB, 256, GL_RGB, GL_UNSIGNED_BYTE, pal);
    n = indexed(t);
    quad(0, 0, 32, 32, 0);
    see(16, 16, 255, 128, 0, "the shared palette, not enabled");
    m = indexed(t);
    ColorTable(GL_TEXTURE_2D, GL_RGB, 256, GL_RGB, GL_UNSIGNED_BYTE, own);
    quad(40, 0, 72, 32, 0);
    see(56, 16, 0, 0, 255, "a palette of its own");
    glEnable(GL_SHARED_TEXTURE_PALETTE_EXT);
    quad(80, 0, 112, 32, 0);
    see(96, 16, 255, 128, 0, "the shared one instead, enabled");
    glDisable(GL_SHARED_TEXTURE_PALETTE_EXT);
    quad(120, 0, 152, 32, 0);
    see(136, 16, 0, 0, 255, "its own again");
    glDeleteTextures(1, &n);
    glDeleteTextures(1, &m);
    ERR(0);
}
static void s_mask(void)
{
    glEnable(GL_DEPTH_TEST);
    glColorMask(0, 0, 0, 0);
    quad(0, 0, 40, 40, 50);
    see(20, 20, 0, 0, 0, "no colours");
    glColorMask(1, 1, 1, 1);
    glColor3f(1, 0, 0);
    quad(0, 0, 80, 40, 0);
    see(20, 20, 0, 0, 0, "behind the depths alone"); see(60, 20, 255, 0, 0, "beside them");
}
static void s_swap(void)
{
    COLORREF c;
    POINT p = { 0, 0 };
    HDC s;
    glClearColor(1, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(0, 1, 0);
    quad(0, 0, 128, 128, 0);
    is(SwapBuffers(dc), TRUE, "SwapBuffers");
    glFinish();
    ClientToScreen(win, &p);
    s = GetDC(NULL);
    c = GetPixel(s, p.x + 10, p.y + 10);
    is(GetRValue(c) > 240 && GetGValue(c) < 10, 1, "the screen's upper left is red");
    c = GetPixel(s, p.x + 10, p.y + H - 10);
    is(GetGValue(c) > 240 && GetRValue(c) < 10, 1, "the screen's lower left is green");
    /* the front buffer */
    glDrawBuffer(GL_FRONT);
    glColor3f(0, 0, 1);
    quad(200, 200, 256, 256, 0);
    glFinish();
    c = GetPixel(s, p.x + W - 10, p.y + 10);
    is(GetBValue(c) > 240 && GetRValue(c) < 10, 1, "drawn to the front buffer");
    ReleaseDC(NULL, s);
}

/* A floor that reaches far, each level of its texture in a colour of its
 * own: the first one near, not too small ones farther on. */
static void s_floor(void)
{
    static const BYTE level[7][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 }, { 255, 255, 0 }, { 255, 0, 255 }, { 0, 255, 255 }, { 255, 255, 255 } };
    static BYTE t[64 * 64 * 3];
    GLuint n;
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    for (int l = 0; l < 7; l++) {
        for (int i = 0; i < 64 * 64 * 3; i++)
            t[i] = level[l][i % 3];
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGB, 64 >> l, 64 >> l, 0, GL_RGB, GL_UNSIGNED_BYTE, t);
    }
    glEnable(GL_TEXTURE_2D);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 100);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glBegin(GL_POLYGON);                /* 32 texels a unit, 128 pixels a unit at 1: depth * depth / 4 texels a row */
    glTexCoord2f(-6, 0); glVertex3f(-12, -1, -1);
    glTexCoord2f(6, 0); glVertex3f(12, -1, -1);
    glTexCoord2f(6, 12); glVertex3f(12, -1, -25);
    glTexCoord2f(-6, 12); glVertex3f(-12, -1, -25);
    glEnd();
    see(128, 4, 255, 0, 0, "near: the first level"); see(20, 40, 255, 0, 0, "1.4 deep, to the left");
    see(128, 54, 255, 0, 0, "1.7 deep: 0.7 texels a row");
    {                                   /* 4.7 deep: 5.6 texels a row, level 2.5 */
        BYTE p[3];
        glReadPixels(128, 100, 1, 1, GL_RGB, GL_UNSIGNED_BYTE, p);
        is((p[2] > 200 && p[0] < 50 && p[1] < 50) || (p[0] > 200 && p[1] > 200 && p[2] < 50), 1, "4.7 deep: level 2 or 3");
    }
    glDeleteTextures(1, &n);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, W, 0, H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    ERR(0);
}
/* a dark grey light map: no tint, neither from 5 and 6 bits nor from the dither */
static void s_dark(void)
{
    static const BYTE grey[4] = { 12, 20, 28, 45 };
    static BYTE p[16 * 16 * 3];
    BYTE t[16 * 4];
    GLuint n;
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_DITHER);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    for (int g = 0; g < 4; g++) {
        int sum[3] = { 0, 0, 0 };
        memset(t, grey[g], sizeof t);
        glTexImage2D(GL_TEXTURE_2D, 0, 3, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, t);
        quad(g * 40, 0, g * 40 + 32, 32, 0);
        glReadPixels(g * 40 + 8, 8, 16, 16, GL_RGB, GL_UNSIGNED_BYTE, p);
        for (int i = 0; i < 16 * 16 * 3; i++)
            sum[i % 3] += p[i];
        is(abs(sum[0] - sum[1]) <= 3 * 256 && abs(sum[2] - sum[1]) <= 3 * 256, 1, "a dark grey without a tint");
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glDeleteTextures(1, &n);
    ERR(0);
}

/* A long room from inside, first with a picture that has smaller levels,
 * then once more with a light map: the second time has to meet every pixel of
 * the first one, and no pixel is left out where walls meet. */
static void room(BOOL two)
{
    static const signed char face[6][4] = { { 0, 1, 5, 4 }, { 2, 3, 7, 6 }, { 1, 3, 2, 0 }, { 4, 6, 7, 5 }, { 1, 5, 7, 3 }, { 0, 2, 6, 4 } };
    for (int f = 0; f < 6; f++) {
        glBegin(GL_POLYGON);
        for (int i = 0; i < 4; i++) {
            int k = face[f][i];
            float s = (float)(i == 1 || i == 2), t = (float)(i > 1);
            if (two) {
                MultiTexCoord2f(GL_TEXTURE0_ARB, 16 * s, 16 * t);
                MultiTexCoord2f(GL_TEXTURE1_ARB, s, t);
            } else
                glTexCoord2f(16 * s, 16 * t);
            glVertex3f(k & 1 ? 3.3f : -2.7f, k & 2 ? 2.1f : -1.3f, k & 4 ? -61 : 1.7f);
        }
        glEnd();
    }
}
static void s_passes(void)
{
    static BYTE p[W * H * 3];
    static const BYTE light[3] = { 20, 90, 27 };
    static const char *names[] = { "a second pass, GL_LEQUAL", "a second pass, GL_EQUAL", "two textures" };
    GLuint base = one_colour(GL_RGB, 255, 255, 255, 255), map = one_colour(GL_RGB, light[0], light[1], light[2], 255);
    static BYTE white[32 * 32 * 3];
    memset(white, 255, sizeof white);
    glBindTexture(GL_TEXTURE_2D, base);
    for (int l = 0; l < 6; l++)
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGB, 32 >> l, 32 >> l, 0, GL_RGB, GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_DEPTH_TEST);
    glColor3f(1, 1, 1);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.5, 0.5, -0.5, 0.5, 0.5, 200);
    glMatrixMode(GL_MODELVIEW);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glClearColor(1, 0, 1, 0);
    for (int k = 0; k < (has("GL_ARB_multitexture") ? 3 : 2); k++)
        for (int view = 0; view < 4; view++) {
            int unlit = 0, holes = 0, sum[3] = { 0, 0, 0 };
            glLoadIdentity();
            glRotatef(view * 17 - 20.0f, 0, 1, 0);
            glRotatef(view * 9 - 11.0f, 1, 0, 0);
            glRotatef(view * 13.0f, 0, 0, 1);
            glDepthMask(1);
            glDepthFunc(GL_LEQUAL);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glBindTexture(GL_TEXTURE_2D, base);
            if (k == 2) {
                ActiveTexture(GL_TEXTURE1_ARB);
                glEnable(GL_TEXTURE_2D);
                glBindTexture(GL_TEXTURE_2D, map);
                room(TRUE);
                glDisable(GL_TEXTURE_2D);
                ActiveTexture(GL_TEXTURE0_ARB);
            } else {
                room(FALSE);
                glBindTexture(GL_TEXTURE_2D, map);
                glEnable(GL_BLEND);
                glBlendFunc(GL_ZERO, GL_SRC_COLOR);
                glDepthMask(0);
                glDepthFunc(k ? GL_EQUAL : GL_LEQUAL);
                room(FALSE);
                glDisable(GL_BLEND);
            }
            glReadPixels(0, 0, W, H, GL_RGB, GL_UNSIGNED_BYTE, p);
            for (int i = 0; i < W * H * 3; i += 3) {
                holes += p[i + 1] < 40;
                unlit += p[i] > 60;
                for (int c = 0; c < 3; c++)
                    sum[c] += p[i + c];
            }
            is(holes, 0, "pixels between the walls");
            is(unlit - holes, 0, names[k]);
            for (int c = 0; c < 3; c++)
                is(abs(sum[c] / (W * H) - light[c]) <= 5, 1, "a dark light map's own colour");
        }
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glDepthMask(1);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);
    glClearColor(0, 0, 0, 0);
    glDeleteTextures(1, &base);
    glDeleteTextures(1, &map);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, W, 0, H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    ERR(0);
}

/* ------------------------------------------ what OpenGL 1.1 does not have */

/* small numbers that are the same in every run */
static DWORD dice_;
static int dice(int n)
{
    dice_ = dice_ * 1103515245 + 12345;
    return (int)((dice_ >> 16) % (DWORD)n);
}
typedef struct { GLenum op, source[3], operand[3]; int scale; } SIDE;
static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static const char *op_name(GLenum op)
{
    switch (op) {
    case GL_REPLACE: return "REPLACE";
    case GL_MODULATE: return "MODULATE";
    case GL_ADD: return "ADD";
    case GL_ADD_SIGNED_EXT: return "ADD_SIGNED";
    case GL_INTERPOLATE_EXT: return "INTERPOLATE";
    case GL_SUBTRACT_ARB: return "SUBTRACT";
    case GL_DOT3_RGB_ARB: return "DOT3_RGB";
    case GL_DOT3_RGBA_ARB: return "DOT3_RGBA";
    case GL_MODULATE_ADD_ATI: return "MODULATE_ADD";
    case GL_MODULATE_SIGNED_ADD_ATI: return "MODULATE_SIGNED_ADD";
    default: return "MODULATE_SUBTRACT";
    }
}
static double combined(GLenum op, const double *a, int scale)
{
    double v;
    switch (op) {
    case GL_REPLACE: v = a[0]; break;
    case GL_MODULATE: v = a[0] * a[1]; break;
    case GL_ADD: v = a[0] + a[1]; break;
    case GL_ADD_SIGNED_EXT: v = a[0] + a[1] - 0.5; break;
    case GL_INTERPOLATE_EXT: v = a[0] * a[2] + a[1] * (1 - a[2]); break;
    case GL_SUBTRACT_ARB: v = a[0] - a[1]; break;
    case GL_MODULATE_ADD_ATI: v = a[0] * a[2] + a[1]; break;
    case GL_MODULATE_SIGNED_ADD_ATI: v = a[0] * a[2] + a[1] - 0.5; break;
    default: v = a[0] * a[2] - a[1]; break;
    }
    return clamp01(v * scale);
}
/* random operations in every unit, each picture against OpenGL's formulas */
static void s_combine(void)
{
    static const GLenum ops[] = { GL_REPLACE, GL_MODULATE, GL_ADD, GL_ADD_SIGNED_EXT, GL_INTERPOLATE_EXT, GL_SUBTRACT_ARB, GL_DOT3_RGB_ARB,
                                  GL_DOT3_RGBA_ARB, GL_MODULATE_ADD_ATI, GL_MODULATE_SIGNED_ADD_ATI, GL_MODULATE_SUBTRACT_ATI };
    GLint units = 1;
    GLuint t[4];
    double texel[4][4], constant[4][4], vertex[4], out[4];
    BOOL dot3 = has("GL_ARB_texture_env_dot3"), crossbar = has("GL_ARB_texture_env_crossbar"), ati = has("GL_ATI_texture_env_combine3");
    if (!has("GL_ARB_texture_env_combine") || !ActiveTexture)
        return;
    glGetIntegerv(GL_MAX_TEXTURE_UNITS_ARB, &units);
    if (units > 4)
        units = 4;
    dice_ = 1;
    near_ = bpp == 16 ? 12 : 9;
    for (int k = 0; k < units; k++) {
        int c[4];
        for (int i = 0; i < 4; i++)
            texel[k][i] = (c[i] = 16 + dice(224)) / 255.0;
        ActiveTexture(GL_TEXTURE0_ARB + (GLenum)k);
        t[k] = one_colour(GL_RGBA8, c[0], c[1], c[2], c[3]);
        glEnable(GL_TEXTURE_2D);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE_EXT);
    }
    for (int n = 0; n < 1024; n++) {
        const int x = n % 32 * 8, y = n / 32 * 8, used = 1 + n % units;
        SIDE how[4][2];
        char what[200];
        int at = 0;
        for (int i = 0; i < 4; i++)
            vertex[i] = dice(256) / 255.0, out[i] = vertex[i];
        glColor4d(vertex[0], vertex[1], vertex[2], vertex[3]);
        for (int k = 0; k < units; k++) {
            double r[4];
            GLfloat f[4];
            ActiveTexture(GL_TEXTURE0_ARB + (GLenum)k);
            if (k >= used) {
                glDisable(GL_TEXTURE_2D);
                continue;
            }
            glEnable(GL_TEXTURE_2D);
            for (int i = 0; i < 4; i++)
                f[i] = (GLfloat)(constant[k][i] = dice(256) / 255.0);
            glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, f);
            for (int alpha = 0; alpha < 2; alpha++) {
                SIDE *s = &how[k][alpha];
                double a[3][3];
                do
                    s->op = ops[dice(ati ? 11 : 8)];
                while ((s->op == GL_DOT3_RGB_ARB || s->op == GL_DOT3_RGBA_ARB) && (!dot3 || alpha));
                s->scale = s->op == GL_DOT3_RGB_ARB || s->op == GL_DOT3_RGBA_ARB ? 1 : 1 << dice(3);
                if (k == used - 1 && n % 8 >= 6 && !alpha)      /* the alpha of the one before */
                    s->op = GL_REPLACE, s->scale = 1;
                for (int i = 0; i < 3; i++) {
                    static const GLenum from[] = { GL_TEXTURE, GL_CONSTANT_EXT, GL_PRIMARY_COLOR_EXT, GL_PREVIOUS_EXT };
                    int w = dice(crossbar ? 4 + units : 4);
                    const double *c;
                    if (k == used - 1 && n % 8 >= 6 && !alpha && !i)
                        w = 3;
                    if (w >= 4 && w - 4 >= used)                /* a unit that is off has no colour */
                        w = 0;
                    s->source[i] = w < 4 ? from[w] : GL_TEXTURE0_ARB + (GLenum)(w - 4);
                    c = w == 0 ? texel[k] : w == 1 ? constant[k] : w == 2 ? vertex : w == 3 ? out : texel[w - 4];
                    s->operand[i] = alpha ? GL_SRC_ALPHA + (GLenum)dice(2) : GL_SRC_COLOR + (GLenum)dice(4);
                    if (k == used - 1 && n % 8 >= 6 && !alpha && !i)
                        s->operand[i] = GL_SRC_ALPHA;
                    for (int m = 0; m < 3; m++) {
                        double v = alpha || s->operand[i] >= GL_SRC_ALPHA ? c[3] : c[m];
                        a[m][i] = s->operand[i] == GL_ONE_MINUS_SRC_COLOR || s->operand[i] == GL_ONE_MINUS_SRC_ALPHA ? 1 - v : v;
                    }
                    glTexEnvi(GL_TEXTURE_ENV, (alpha ? GL_SOURCE0_ALPHA_EXT : GL_SOURCE0_RGB_EXT) + (GLenum)i, (GLint)s->source[i]);
                    glTexEnvi(GL_TEXTURE_ENV, (alpha ? GL_OPERAND0_ALPHA_EXT : GL_OPERAND0_RGB_EXT) + (GLenum)i, (GLint)s->operand[i]);
                }
                glTexEnvi(GL_TEXTURE_ENV, alpha ? GL_COMBINE_ALPHA_EXT : GL_COMBINE_RGB_EXT, (GLint)s->op);
                glTexEnvi(GL_TEXTURE_ENV, alpha ? GL_ALPHA_SCALE : GL_RGB_SCALE_EXT, s->scale);
                if (s->op == GL_DOT3_RGB_ARB || s->op == GL_DOT3_RGBA_ARB) {
                    double d = 0;
                    for (int m = 0; m < 3; m++)
                        d += 4 * (a[m][0] - 0.5) * (a[m][1] - 0.5);
                    r[0] = r[1] = r[2] = clamp01(d);
                }
                else if (alpha)
                    r[3] = combined(s->op, a[0], s->scale);
                else
                    for (int m = 0; m < 3; m++)
                        r[m] = combined(s->op, a[m], s->scale);
            }
            if (how[k][0].op == GL_DOT3_RGBA_ARB)
                r[3] = r[0];
            CopyMemory(out, r, sizeof out);
            if (at < 120)
                at += wsprintfA(what + at, "%s*%d %s*%d, ", op_name(how[k][0].op), how[k][0].scale, op_name(how[k][1].op), how[k][1].scale);
        }
        wsprintfA(what + at, "picture %d", n);
        glRecti(x, y, x + 8, y + 8);
        see(x + 4, y + 4, (int)(out[0] * 255 + 0.5), (int)(out[1] * 255 + 0.5), (int)(out[2] * 255 + 0.5), what);
    }
    ERR(0);
    for (int k = units; k-- > 0;) {
        ActiveTexture(GL_TEXTURE0_ARB + (GLenum)k);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE_EXT);
        glTexEnvi(GL_TEXTURE_ENV, GL_RGB_SCALE_EXT, 3);
        is((int)glGetError(), GL_INVALID_VALUE, "a scale of 3");
        glDisable(GL_TEXTURE_2D);
        glDeleteTextures(1, &t[k]);
    }
}

/* red grows with s and green with t */
static GLuint ramp(void)
{
    static BYTE p[128 * 128 * 3];
    GLuint n;
    for (int y = 0; y < 128; y++)
        for (int x = 0; x < 128; x++)
            p[(y * 128 + x) * 3] = (BYTE)(2 * x + 1), p[(y * 128 + x) * 3 + 1] = (BYTE)(2 * y + 1), p[(y * 128 + x) * 3 + 2] = 0;
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 128, 128, 0, GL_RGB, GL_UNSIGNED_BYTE, p);
    return n;
}
/* a q of its own for each texture */
static void s_q(void)
{
    PFNGLMULTITEXCOORD4FARBPROC MultiTexCoord4f = (PFNGLMULTITEXCOORD4FARBPROC)wglGetProcAddress("glMultiTexCoord4fARB");
    static const float q[2][4] = { { 1, 4, 4, 1 }, { 3, 1, 1, 3 } };    /* at the left and right */
    static const float xy[4][2] = { { 0, 0 }, { 128, 0 }, { 128, 128 }, { 0, 128 } };
    GLint units = 0;
    GLuint t[2];
    if (!MultiTexCoord4f || !ActiveTexture)
        return;
    glGetIntegerv(GL_MAX_TEXTURE_UNITS_ARB, &units);
    t[0] = ramp();
    t[1] = ramp();
    for (int only_one = 0; only_one < 3; only_one++) {
        for (int k = 0; k < 2; k++) {
            ActiveTexture(GL_TEXTURE0_ARB + (GLenum)k);
            glBindTexture(GL_TEXTURE_2D, t[k]);
            if (only_one == 2 || only_one == k) glEnable(GL_TEXTURE_2D); else glDisable(GL_TEXTURE_2D);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, only_one == 2 && k ? GL_ADD : GL_REPLACE);
        }
        glClear(GL_COLOR_BUFFER_BIT);
        glBegin(GL_QUADS);
        for (int i = 0; i < 4; i++) {
            for (int k = 0; k < 2; k++)
                MultiTexCoord4f(GL_TEXTURE0_ARB + (GLenum)k, xy[i][0] / 256 * q[k][i], 0.25f * q[k][i], 0, q[k][i]);
            glVertex2f(xy[i][0], xy[i][1]);
        }
        glEnd();
        for (int x = 16; x < 128; x += 32) {
            /* s*q and q are linear over the screen, s is their quotient */
            double r = 0, g = 0, f = (x + 0.5) / 128;
            for (int k = 0; k < 2; k++)
                if (only_one == 2 || only_one == k) {
                    double d = q[k][0] + (q[k][1] - q[k][0]) * f;
                    r += f * q[k][1] * 0.5 / d * 255;
                    g += 64;
                }
            see(x, 64, (int)r, (int)g, 0, only_one == 2 ? "two textures, each with its q" : only_one ? "the second texture's q" : "the first texture's q");
        }
    }
    for (int k = 2; k-- > 0;) {
        ActiveTexture(GL_TEXTURE0_ARB + (GLenum)k);
        glDisable(GL_TEXTURE_2D);
    }
    glDeleteTextures(2, t);
    ERR(0);
}
static void s_reflect(void)
{
    GLuint n;
    static const float eye[3] = { 2, 1, -4 };
    if (!has("GL_NV_texgen_reflection"))
        return;
    n = ramp();
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 100);
    glMatrixMode(GL_MODELVIEW);
    for (int k = 0; k < 2; k++) {
        glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, k ? GL_NORMAL_MAP_ARB : GL_REFLECTION_MAP_ARB);
        glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, k ? GL_NORMAL_MAP_ARB : GL_REFLECTION_MAP_ARB);
        glClear(GL_COLOR_BUFFER_BIT);
        if (k) glNormal3f(0.6f, 0.48f, 0.64f); else glNormal3f(0, 0, 1);
        glBegin(GL_QUADS);
        glVertex3f(eye[0] - 0.1f, eye[1] - 0.1f, eye[2]); glVertex3f(eye[0] + 0.1f, eye[1] - 0.1f, eye[2]);
        glVertex3f(eye[0] + 0.1f, eye[1] + 0.1f, eye[2]); glVertex3f(eye[0] - 0.1f, eye[1] + 0.1f, eye[2]);
        glEnd();
        if (k) see(192, 160, 153, 122, 0, "GL_NORMAL_MAP"); else see(192, 160, 111, 56, 0, "GL_REFLECTION_MAP");        /* 2, 1 and 4 / sqrt(21) */
    }
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glDeleteTextures(1, &n);
    ERR(0);
}
static void s_cube(void)
{
    static const BYTE colour[6][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 255, 0, 255 } };
    static BYTE p[16 * 16 * 3];
    GLuint n;
    if (!has("GL_ARB_texture_cube_map")) {
        say("no cube maps here: not tested");
        return;
    }
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARB, n);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARB, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARB, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    /* the corner where s and t of the face are below 1/2 is white */
    for (int f = 0; f < 6; f++) {
        for (int i = 0; i < 256; i++)
            for (int c = 0; c < 3; c++)
                p[i * 3 + c] = i % 16 < 8 && i / 16 < 8 ? 255 : colour[f][c];
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB + (GLenum)f, 0, GL_RGB8, 16, 16, 0, GL_RGB, GL_UNSIGNED_BYTE, p);
    }
    ERR(0);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_TEXTURE_CUBE_MAP_ARB);          /* it goes before the 2D texture */
    for (int f = 0; f < 6; f++) {
        /* the specification's table: the main axis, and those of s and t with their signs */
        static const signed char main_[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        static const signed char s[6][3] = { { 0, 0, -1 }, { 0, 0, 1 }, { 1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 }, { -1, 0, 0 } };
        static const signed char t[6][3] = { { 0, -1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, -1, 0 }, { 0, -1, 0 } };
        static const float corner[4][2] = { { -0.9f, -0.9f }, { 0.9f, -0.9f }, { 0.9f, 0.9f }, { -0.9f, 0.9f } };
        const int x = f % 3 * 64, y = f / 3 * 64;
        glBegin(GL_QUADS);
        for (int i = 0; i < 4; i++) {
            float d[3];
            for (int c = 0; c < 3; c++)
                d[c] = 3 * (main_[f][c] + s[f][c] * corner[i][0] + t[f][c] * corner[i][1]);
            glTexCoord3fv(d);
            glVertex2i(x + (i == 1 || i == 2 ? 64 : 0), y + (i >= 2 ? 64 : 0));
        }
        glEnd();
        see(x + 10, y + 10, 255, 255, 255, "a face's first corner");
        see(x + 50, y + 10, colour[f][0], colour[f][1], colour[f][2], "a face, s");
        see(x + 10, y + 50, colour[f][0], colour[f][1], colour[f][2], "a face, t");
    }
    /* the reflection of a mirror towards the eye shows what is behind the eye */
    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);
    glEnable(GL_TEXTURE_GEN_R);
    for (GLenum c = GL_S; c <= GL_R; c++)
        glTexGeni(c, GL_TEXTURE_GEN_MODE, GL_REFLECTION_MAP_ARB);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 100);
    glMatrixMode(GL_MODELVIEW);
    glClear(GL_COLOR_BUFFER_BIT);
    glNormal3f(0, 0, 1);
    glRectf(0, 0, 0, 0);
    glBegin(GL_QUADS);
    glVertex3f(-1, -1, -4); glVertex3f(1, -1, -4); glVertex3f(1, 1, -4); glVertex3f(-1, 1, -4);
    glEnd();
    see(140, 116, 0, 255, 255, "a reflection");
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glDisable(GL_TEXTURE_GEN_R);
    glDisable(GL_TEXTURE_CUBE_MAP_ARB);
    glDisable(GL_TEXTURE_2D);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glDeleteTextures(1, &n);
    ERR(0);
}
static void s_dxt(void)
{
    PFNGLCOMPRESSEDTEXIMAGE2DARBPROC image = (PFNGLCOMPRESSEDTEXIMAGE2DARBPROC)wglGetProcAddress("glCompressedTexImage2DARB");
    PFNGLCOMPRESSEDTEXSUBIMAGE2DARBPROC sub = (PFNGLCOMPRESSEDTEXSUBIMAGE2DARBPROC)wglGetProcAddress("glCompressedTexSubImage2DARB");
    PFNGLGETCOMPRESSEDTEXIMAGEARBPROC get = (PFNGLGETCOMPRESSEDTEXIMAGEARBPROC)wglGetProcAddress("glGetCompressedTexImageARB");
    static const GLenum formats[4] = { GL_COMPRESSED_RGB_S3TC_DXT1_EXT, GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, GL_COMPRESSED_RGBA_S3TC_DXT3_EXT, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT };
    static const char *names[4] = { "DXT1", "DXT1 with alpha", "DXT3", "DXT5" };
    /* red and blue; the columns of a block are red, blue and the two between */
    static const BYTE rgb[8] = { 0x00, 0xF8, 0x1F, 0x00, 0xE4, 0xE4, 0xE4, 0xE4 };
    static const BYTE a3[8] = { 0x40, 0xC8, 0x40, 0xC8, 0x40, 0xC8, 0x40, 0xC8 };     /* 0, 4, 8 and 12 of 15 */
    static const BYTE a5[8] = { 255, 0, 0x88, 0x86, 0x68, 0x88, 0x86, 0x68 };         /* 0: 255, 1: 0, 2: 6/7 and 3: 5/7 */
    static BYTE b[4 * 16], q[4 * 16];
    GLint v;
    GLuint n;
    if (!has("GL_EXT_texture_compression_s3tc") || !image || !sub || !get) {
        say("no DXT textures here: not tested");
        return;
    }
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    for (int f = 0; f < 4; f++) {
        const int block = f < 2 ? 8 : 16, y = f * 40;
        for (int i = 0; i < 4; i++) {
            BYTE *d = b + i * block;
            if (f >= 2)
                CopyMemory(d, f == 2 ? a3 : a5, 8), d += 8;
            CopyMemory(d, rgb, 8);
        }
        glGenTextures(1, &n);
        glBindTexture(GL_TEXTURE_2D, n);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        image(GL_TEXTURE_2D, 0, formats[f], 8, 8, 0, 4 * block, b);
        ERR(0);
        image(GL_TEXTURE_2D, 0, formats[f], 8, 8, 0, 4 * block - 1, b);
        ERR(GL_INVALID_VALUE);
        quad(0, (float)y, 32, (float)y + 32, 0);
        see(2, y + 2, 255, 0, 0, names[f]); see(6, y + 2, 0, 0, 255, names[f]); see(10, y + 2, 170, 0, 85, names[f]); see(14, y + 30, 85, 0, 170, names[f]);
        see(18, y + 18, 255, 0, 0, names[f]);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED_ARB, &v);
        is(v, 1, "GL_TEXTURE_COMPRESSED");
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED_IMAGE_SIZE_ARB, &v);
        is(v, 4 * block, "the size of a compressed picture");
        ZeroMemory(q, sizeof q);
        get(GL_TEXTURE_2D, 0, q);
        is(memcmp(b, q, (size_t)(4 * block)), 0, "glGetCompressedTexImage");
        if (f >= 2) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ZERO);
            quad(40, (float)y, 72, (float)y + 32, 0);
            glDisable(GL_BLEND);
            if (f == 2) { see(42, y + 2, 0, 0, 0, "DXT3's alpha"); see(46, y + 2, 0, 0, 68, "DXT3's alpha"); see(50, y + 2, 91, 0, 45, "DXT3's alpha"); }
            else { see(42, y + 2, 255, 0, 0, "DXT5's alpha"); see(46, y + 2, 0, 0, 0, "DXT5's alpha"); see(50, y + 2, 146, 0, 73, "DXT5's alpha"); }
        }
        /* the upper right block in blue alone */
        b[block - 4] = b[block - 3] = b[block - 2] = b[block - 1] = 0x55;
        sub(GL_TEXTURE_2D, 0, 4, 4, 4, 4, formats[f], block, b);
        ERR(0);
        quad(80, (float)y, 112, (float)y + 32, 0);
        see(98, y + 18, 0, 0, 255, "glCompressedTexSubImage2D"); see(82, y + 18, 255, 0, 0, "glCompressedTexSubImage2D");
        glDeleteTextures(1, &n);
    }
    /* the driver may compress or not, but it draws the picture */
    n = one_colour((GLint)formats[3], 200, 100, 50, 255);
    ERR(0);
    quad(0, 200, 20, 220, 0);
    see(10, 210, 200, 100, 50, "a picture to be compressed");
    glDeleteTextures(1, &n);
}
static void s_wrap(void)
{
    static const BYTE row[] = { 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255 };       /* red, green, blue, white */
    static const float border[4] = { 1, 1, 0, 1 };
    static BYTE p[4 * 4 * 3];
    GLuint n;
    for (int i = 0; i < 4; i++)
        CopyMemory(p + i * 12, row, 12);
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 4, 4, 0, GL_RGB, GL_UNSIGNED_BYTE, p);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    for (int k = 0; k < 4; k++) {
        static const GLenum how[4] = { GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT_ARB, GL_CLAMP_TO_BORDER_ARB };
        static const char *names[4] = { "GL_REPEAT", "GL_CLAMP_TO_EDGE", "GL_MIRRORED_REPEAT", "GL_CLAMP_TO_BORDER" };
        static const char *exts[4] = { "GL_", "GL_EXT_texture_edge_clamp", "GL_ARB_texture_mirrored_repeat", "GL_ARB_texture_border_clamp" };
        static const BYTE right[4][3] = { { 255, 0, 0 }, { 255, 255, 255 }, { 255, 255, 255 }, { 255, 255, 0 } };
        static const BYTE left[4][3] = { { 255, 255, 255 }, { 255, 0, 0 }, { 255, 0, 0 }, { 255, 255, 0 } };
        const float y = (float)(k * 20);
        if (k && !has(exts[k]))
            continue;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)how[k]);
        glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
        glBegin(GL_QUADS);
        glTexCoord2f(-1, 0); glVertex2f(0, y); glTexCoord2f(2, 0); glVertex2f(96, y);
        glTexCoord2f(2, 1); glVertex2f(96, y + 16); glTexCoord2f(-1, 1); glVertex2f(0, y + 16);
        glEnd();
        see(36, k * 20 + 8, 255, 0, 0, names[k]); see(60, k * 20 + 8, 255, 255, 255, names[k]);
        see(68, k * 20 + 8, right[k][0], right[k][1], right[k][2], names[k]);
        see(28, k * 20 + 8, left[k][0], left[k][1], left[k][2], names[k]);
    }
    glDeleteTextures(1, &n);
    ERR(0);
}
static void s_stencil(void)
{
    static BYTE q[16];
    GLint bits;
    glGetIntegerv(GL_STENCIL_BITS, &bits);
    if (!bits) {
        say("no stencil buffer here: not tested");
        return;
    }
    glClearStencil(5);
    glClear(GL_STENCIL_BUFFER_BIT);
    glReadPixels(100, 100, 4, 4, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, q);
    is(q[0], 5, "a cleared stencil"); is(q[15], 5, "a cleared stencil");
    /* a hole */
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 255);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glColorMask(0, 0, 0, 0);
    glRecti(20, 20, 60, 60);
    glColorMask(1, 1, 1, 1);
    glStencilFunc(GL_EQUAL, 1, 255);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glRecti(0, 0, 80, 80);
    see(20, 20, 255, 255, 255, "in the hole"); see(59, 59, 255, 255, 255, "in the hole"); see(19, 20, 0, 0, 0, "beside the hole"); see(60, 59, 0, 0, 0, "beside the hole");
    /* each function: 5 is there, the reference comes first */
    for (int k = 0; k < 8; k++) {
        const GLenum f = GL_NEVER + (GLenum)k;
        for (int r = 4; r <= 6; r++) {
            const int x = 100 + k * 10, y = (r - 4) * 10;
            const BOOL pass = (r < 5 && k & 1) || (r == 5 && k & 2) || (r > 5 && k & 4);
            glStencilFunc(f, r, 255);
            glRecti(x, y, x + 10, y + 10);
            see(x + 5, y + 5, pass ? 255 : 0, pass ? 255 : 0, pass ? 255 : 0, "a function of the stencil test");
        }
    }
    /* each operation on 5, and at the ends */
    { static const GLenum ops[] = { GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP_EXT, GL_DECR_WRAP_EXT };
    static const BYTE want[3][8] = { { 5, 0, 9, 6, 4, 250, 6, 4 }, { 255, 0, 9, 255, 254, 0, 0, 254 }, { 0, 0, 9, 1, 0, 255, 1, 255 } };
    static const BYTE from[3] = { 5, 255, 0 };
    for (int v = 0; v < 3; v++)
        for (int k = 0; k < (has("GL_EXT_stencil_wrap") ? 8 : 6); k++)
            for (int when = 0; when < 3; when++) {
                const int x = 100 + k * 10, y = 100 + v * 30 + when * 10;
                glEnable(GL_SCISSOR_TEST);
                glScissor(x, y, 10, 10);
                glClearStencil(from[v]);
                glClear(GL_STENCIL_BUFFER_BIT);
                glDisable(GL_SCISSOR_TEST);
                glStencilFunc(when ? GL_ALWAYS : GL_NEVER, 9, 255);
                if (when) glEnable(GL_DEPTH_TEST);
                glDepthFunc(when == 1 ? GL_NEVER : GL_ALWAYS);
                glStencilOp(when == 0 ? ops[k] : GL_ZERO, when == 1 ? ops[k] : GL_ZERO, when == 2 ? ops[k] : GL_ZERO);
                glRecti(x, y, x + 10, y + 10);
                glDisable(GL_DEPTH_TEST);
                glReadPixels(x + 5, y + 5, 1, 1, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, q);
                is(q[0], want[v][k], when == 0 ? "an operation where the stencil test fails" : when == 1 ? "an operation where the depth test fails" : "an operation where both pass");
            } }
    /* masks */
    glDepthFunc(GL_LESS);
    glClearStencil(0xA5);
    glClear(GL_STENCIL_BUFFER_BIT);
    glStencilMask(0x0F);
    glStencilFunc(GL_ALWAYS, 0x3C, 255);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glRecti(0, 200, 10, 210);
    glReadPixels(5, 205, 1, 1, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, q);
    is(q[0], 0xAC, "glStencilMask");
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    glReadPixels(5, 205, 1, 1, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, q);
    is(q[0], 0xA0, "glClear with glStencilMask");
    glStencilMask(~0u);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glStencilFunc(GL_EQUAL, 0x2F, 0x60);
    glRecti(20, 200, 30, 210);
    see(25, 205, 255, 255, 255, "the mask of the function");
    /* the depth stays when the stencil alone is cleared, and the other way */
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_DEPTH_TEST);
    glColor3f(1, 0, 0);
    glBegin(GL_QUADS); glVertex3f(0, 220, 0); glVertex3f(20, 220, 0); glVertex3f(20, 240, 0); glVertex3f(0, 240, 0); glEnd();
    glClearStencil(3);
    glClear(GL_STENCIL_BUFFER_BIT);
    glColor3f(0, 1, 0);
    glBegin(GL_QUADS); glVertex3f(0, 220, -0.5f); glVertex3f(20, 220, -0.5f); glVertex3f(20, 240, -0.5f); glVertex3f(0, 240, -0.5f); glEnd();
    see(10, 230, 255, 0, 0, "the depth after a clear of the stencil");
    glClear(GL_DEPTH_BUFFER_BIT);
    glReadPixels(10, 230, 1, 1, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, q);
    is(q[0], 3, "the stencil after a clear of the depth");
    glDisable(GL_DEPTH_TEST);
    glClearStencil(0);
    ERR(0);
}
static void s_offset(void)
{
    glEnable(GL_DEPTH_TEST);
    for (int k = 0; k < 4; k++) {
        const float x = (float)(k * 60), far_ = k & 1 ? 60 : 0;         /* flat, and steep */
        int holes = 0;
        static BYTE p[40 * 40 * 3];
        glDisable(GL_POLYGON_OFFSET_FILL);
        glColor3f(1, 0, 0);
        glBegin(GL_QUADS);
        glVertex3f(x, 0, 0); glVertex3f(x + 40, 0, 0); glVertex3f(x + 40, 40, -far_); glVertex3f(x, 40, -far_);
        glEnd();
        /* the same plane in other triangles, nearer or farther */
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(k < 2 ? -1.0f : 1.0f, k < 2 ? -2.0f : 2.0f);
        glDepthFunc(k < 2 ? GL_LESS : GL_LEQUAL);
        glColor3f(0, 1, 0);
        glBegin(GL_TRIANGLE_FAN);
        glVertex3f(x + 13, 17, -far_ * 17 / 40); glVertex3f(x, 0, 0); glVertex3f(x + 40, 0, 0); glVertex3f(x + 40, 40, -far_); glVertex3f(x, 40, -far_); glVertex3f(x, 0, 0);
        glEnd();
        glReadPixels((int)x, 0, 40, 40, GL_RGB, GL_UNSIGNED_BYTE, p);
        for (int i = 0; i < 40 * 40; i++)
            holes += p[i * 3 + 1] < 200;
        is(holes, k < 2 ? 0 : 1600, k < 2 ? "pixels that glPolygonOffset did not bring nearer" : "pixels that it moved away");
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(0, 0);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);
    ERR(0);
}
static void s_colour_masks(void)
{
    for (int m = 0; m < 8; m++) {
        const int x = m * 20;
        glColorMask(1, 1, 1, 1);
        glColor3ub(40, 80, 120);
        glRecti(x, 0, x + 20, 40);
        glColorMask((GLboolean)(m & 1), (GLboolean)(m >> 1 & 1), (GLboolean)(m >> 2), 1);
        glColor3ub(200, 160, 240);
        glRecti(x, 0, x + 20, 20);
        glEnable(GL_SCISSOR_TEST);
        glScissor(x, 20, 20, 20);
        glClearColor(1, 1, 1, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        see(x + 10, 10, m & 1 ? 200 : 40, m & 2 ? 160 : 80, m & 4 ? 240 : 120, "a rectangle with glColorMask");
        see(x + 10, 30, m & 1 ? 255 : 40, m & 2 ? 255 : 80, m & 4 ? 255 : 120, "glClear with glColorMask");
    }
    glColorMask(1, 1, 1, 1);
    ERR(0);
}
static void s_sizes(void)
{
    static const struct { GLenum internal; const char *name; BYTE replaced[4]; } t[] = {
        { GL_LUMINANCE8, "GL_LUMINANCE8", { 200, 200, 200, 255 } }, { GL_ALPHA8, "GL_ALPHA8", { 255, 255, 255, 120 } },
        { GL_INTENSITY8, "GL_INTENSITY8", { 200, 200, 200, 200 } }, { GL_LUMINANCE8_ALPHA8, "GL_LUMINANCE8_ALPHA8", { 200, 200, 200, 120 } },
        { GL_LUMINANCE4_ALPHA4, "GL_LUMINANCE4_ALPHA4", { 204, 204, 204, 119 } }, { GL_RGBA8, "GL_RGBA8", { 200, 100, 50, 120 } },
        { GL_RGBA4, "GL_RGBA4", { 204, 102, 51, 119 } }, { GL_RGB5_A1, "GL_RGB5_A1", { 197, 99, 49, 0 } }, { GL_RGB5, "GL_RGB5", { 197, 99, 49, 255 } },
        { GL_RGB8, "GL_RGB8", { 200, 100, 50, 255 } } };
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    for (int i = 0; i < (int)(sizeof t / sizeof *t); i++) {
        const BYTE *c = t[i].replaced;
        GLuint n = one_colour((GLint)t[i].internal, 200, 100, 50, 120);
        quad((float)(i * 20), 0, (float)(i * 20 + 16), 16, 0);
        see(i * 20 + 8, 8, c[0], c[1], c[2], t[i].name);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ZERO);
        quad((float)(i * 20), 20, (float)(i * 20 + 16), 36, 0);
        glDisable(GL_BLEND);
        see(i * 20 + 8, 28, c[0] * c[3] / 255, c[1] * c[3] / 255, c[2] * c[3] / 255, t[i].name);
        glDeleteTextures(1, &n);
    }
    ERR(0);
}
/* 8 texels to a pixel one way and one the other */
static void s_aniso(void)
{
    static BYTE p[128 * 128 * 3];
    float most = 0;
    GLuint n;
    if (!has("GL_EXT_texture_filter_anisotropic"))
        return;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &most);
    is(most >= 2, 1, "GL_MAX_TEXTURE_MAX_ANISOTROPY");
    glGenTextures(1, &n);
    glBindTexture(GL_TEXTURE_2D, n);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    for (int l = 0, w = 128; w; l++, w /= 2) {
        for (int i = 0; i < w * w; i++)
            p[i * 3] = (BYTE)(l * 50 < 255 ? l * 50 : 255), p[i * 3 + 1] = (BYTE)(l ? 0 : 255), p[i * 3 + 2] = 0;
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGB8, w, w, 0, GL_RGB, GL_UNSIGNED_BYTE, p);
    }
    quad(0, 0, 128, 16, 0);
    see(64, 8, 150, 0, 0, "without anisotropic filtering: the fourth level");
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, most);
    quad(0, 20, 128, 36, 0);
    if (most >= 8)
        see(64, 28, 0, 255, 0, "with it: the first level");
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 0.5f);
    ERR(GL_INVALID_VALUE);
    glDeleteTextures(1, &n);
}

static const struct { const char *name; void (*f)(void); } scenes[] = {
    { "clear", s_clear }, { "edges", s_edges }, { "shade", s_shade }, { "depth", s_depth }, { "cull", s_cull }, { "blend", s_blend },
    { "alpha", s_alpha }, { "environments", s_env }, { "texture", s_texture }, { "formats", s_formats }, { "multitexture", s_multi },
    { "perspective", s_perspective }, { "near plane", s_near }, { "light", s_light }, { "fog", s_fog }, { "clip planes", s_clip }, { "lines", s_lines },
    { "arrays", s_arrays }, { "lists", s_lists }, { "pixels", s_pixels }, { "states", s_state }, { "evaluators", s_eval },
    { "selection", s_select }, { "texgen", s_texgen }, { "binding", s_binding }, { "palette", s_palette }, { "long primitives", s_long }, { "many textures", s_many },
    { "masks", s_mask }, { "swap", s_swap }, { "floor", s_floor }, { "dark", s_dark }, { "passes", s_passes },
    { "combine", s_combine }, { "q", s_q }, { "reflection", s_reflect }, { "cube maps", s_cube }, { "DXT", s_dxt }, { "wrapping", s_wrap },
    { "stencil", s_stencil }, { "polygon offset", s_offset }, { "colour masks", s_colour_masks }, { "sizes", s_sizes }, { "anisotropy", s_aniso }, { "texture names", s_names },
    { "thin triangles", s_thin }, { "shared palette", s_shared }, { "many palettes", s_palettes }, { "long rows", s_rows } };

static void save(int n)
{
    static BYTE p[W * H * 3];
    BITMAPFILEHEADER h = { 0x4D42, sizeof h + sizeof(BITMAPINFOHEADER) + sizeof p, 0, 0, sizeof h + sizeof(BITMAPINFOHEADER) };
    BITMAPINFOHEADER i = { sizeof i, W, H, 1, 24, 0, sizeof p, 0, 0, 0, 0 };
    char name[20];
    FILE *o;
    wsprintfA(name, "C:\\GL%02d.BMP", n);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, GL_RGB, GL_UNSIGNED_BYTE, p);
    for (int k = 0; k < W * H; k++) {
        BYTE t = p[3 * k];
        p[3 * k] = p[3 * k + 2];
        p[3 * k + 2] = t;
    }
    if ((o = fopen(name, "wb"))) {
        fwrite(&h, sizeof h, 1, o);
        fwrite(&i, sizeof i, 1, o);
        fwrite(p, sizeof p, 1, o);
        fclose(o);
    }
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA c = { .lpfnWndProc = DefWindowProcA, .hInstance = inst, .lpszClassName = "GLTEST", .style = CS_OWNDC };
    DEVMODEA m = { .dmSize = sizeof m, .dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT, .dmPelsWidth = 640, .dmPelsHeight = 480 };
    PIXELFORMATDESCRIPTOR d = { .nSize = sizeof d, .nVersion = 1, .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                .cColorBits = 16, .cDepthBits = 16 };
    int n;
    MSG msg;

    for (char *p = cmd; *p; p++)
        if (*p == '/')
            switch (p[1] & ~32) {
            case 'B': bpp = atoi(p + 2); break;
            case 'W': only = atoi(p + 2); break;
            case 'S': d.cStencilBits = 8; d.cDepthBits = 24; break;
            case 'P': bmp = 1; break;
            }
    f = fopen("C:\\GLTEST.LOG", "wb");
    m.dmBitsPerPel = (DWORD)bpp;
    ChangeDisplaySettingsA(&m, CDS_FULLSCREEN);
    RegisterClassA(&c);
    win = CreateWindowA("GLTEST", "GLTEST", WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, W, H, NULL, NULL, inst, NULL);
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageA(&msg);
    dc = GetDC(win);
    n = ChoosePixelFormat(dc, &d);
    if (!n || !SetPixelFormat(dc, n, &d) || !(rc = wglCreateContext(dc)) || !wglMakeCurrent(dc, rc)) {
        say("FAIL: no context: format %d, error %d", n, GetLastError());
        return 1;
    }
    say("%s, %s, %d bpp", glGetString(GL_VENDOR), glGetString(GL_RENDERER), GetDeviceCaps(dc, BITSPIXEL));
    ActiveTexture = (PFNGLACTIVETEXTUREARBPROC)wglGetProcAddress("glActiveTextureARB");
    ClientActiveTexture = (PFNGLCLIENTACTIVETEXTUREARBPROC)wglGetProcAddress("glClientActiveTextureARB");
    MultiTexCoord2f = (PFNGLMULTITEXCOORD2FARBPROC)wglGetProcAddress("glMultiTexCoord2fARB");
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    for (int i = 0; i < (int)(sizeof scenes / sizeof *scenes); i++) {
        if (only && only != i + 1)
            continue;
        scene = scenes[i].name;
        scene_bad = 0;
        near_ = 9;
        start();
        scenes[i].f();
        if (bmp)
            save(i + 1);
        SwapBuffers(dc);
        say("scene %d, %s: %s", i + 1, scene, scene_bad ? "bad" : "good");
    }
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(rc);
    ReleaseDC(win, dc);
    DestroyWindow(win);
    ChangeDisplaySettingsA(NULL, 0);
    say(bad ? "FAIL, %d checks, %d bad" : "PASS, %d checks", checks, bad);
    if (f)
        fclose(f);
    return bad != 0;
}
