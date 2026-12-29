/* GLBENCH.EXE - speed of an OpenGL driver: each test draws the same frames
 * for some time in a window of 160x120, so that the processor and not the
 * chip is what counts, and counts them.
 *   /B 16|32    depth (16)         /T n  milliseconds a test (700)
 *   /W n        only test n        /I n  wglSwapIntervalEXT(n)
 * Log: C:\GLBENCH.LOG and port E9.
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define W 160
#define H 120
static FILE *f;
static int bpp = 16, ms = 700, only, interval = -1;
static HDC dc;

static void say(const char *fmt, ...)
{
    char b[400];
    va_list a;
    va_start(a, fmt);
    wvsprintfA(b, fmt, a);
    va_end(a);
    if (f)
        fprintf(f, "%s\r\n", b);
    fflush(f);
    if (GetVersion() & 0x80000000) {        /* Windows 9x lets programs use ports */
        for (const char *p = "GLBENCH: "; *p; p++)
            __asm__ volatile("outb %0, $0xE9" : : "a"(*p));
        for (const char *p = b; *p; p++)
            __asm__ volatile("outb %0, $0xE9" : : "a"(*p));
        __asm__ volatile("outb %0, $0xE9" : : "a"((char)10));
    }
}

static PFNGLMULTITEXCOORD2FARBPROC MultiTexCoord2f;
static PFNGLACTIVETEXTUREARBPROC ActiveTexture;
static PFNGLLOCKARRAYSEXTPROC LockArrays;
static PFNGLUNLOCKARRAYSEXTPROC UnlockArrays;
static GLuint tex[32], font, mesh_list;
static BYTE texels[256 * 256 * 4];

#define N 24                            /* the mesh: N x N quads */
static struct { float s, t, n[3], v[3]; BYTE c[4]; } mesh[(N + 1) * (N + 1)];
static WORD index_[N * N * 6];

static void make(void)
{
    WORD *x = index_;
    for (int y = 0; y <= N; y++)
        for (int i = 0; i <= N; i++) {
            float a = (float)i / N, b = (float)y / N, z = 0.3f * a * (1 - a) + 0.2f * b * (1 - b);
            mesh[y * (N + 1) + i].s = a * 4;
            mesh[y * (N + 1) + i].t = b * 4;
            mesh[y * (N + 1) + i].n[0] = 0.6f * a;
            mesh[y * (N + 1) + i].n[1] = 0.6f * b;
            mesh[y * (N + 1) + i].n[2] = 0.8f;
            mesh[y * (N + 1) + i].v[0] = a - 0.5f;
            mesh[y * (N + 1) + i].v[1] = b - 0.5f;
            mesh[y * (N + 1) + i].v[2] = z;
            mesh[y * (N + 1) + i].c[0] = (BYTE)(a * 255);
            mesh[y * (N + 1) + i].c[1] = (BYTE)(b * 255);
            mesh[y * (N + 1) + i].c[2] = 128;
            mesh[y * (N + 1) + i].c[3] = 255;
            if (i < N && y < N) {
                WORD v = (WORD)(y * (N + 1) + i);
                *x++ = v; *x++ = (WORD)(v + 1); *x++ = (WORD)(v + N + 1);
                *x++ = (WORD)(v + 1); *x++ = (WORD)(v + N + 2); *x++ = (WORD)(v + N + 1);
            }
        }
    for (int i = 0; i < 256 * 256; i++) {
        int k = (i >> 4 ^ i >> 12) & 1;
        texels[4 * i] = (BYTE)(k ? 255 : i & 255);
        texels[4 * i + 1] = (BYTE)(i >> 8);
        texels[4 * i + 2] = (BYTE)(k ? 64 : 200);
        texels[4 * i + 3] = 255;
    }
    glGenTextures(32, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (int i = 0; i < 32; i++) {
        glBindTexture(GL_TEXTURE_2D, tex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, 3, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels + i * 512);
    }
    font = glGenLists(256);
    wglUseFontBitmapsA(dc, 0, 256, font);
}

static void start(void)
{
    glPopAttrib();
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_DITHER);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.4, 0.4, -0.3, 0.3, 1, 100);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0, 0, -1.5f);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
}

/* --------------------------------------------------------------- tests */

#define M(y, x) mesh[(y) * (N + 1) + (x)]
static void colour_triangles(void)
{
    glBegin(GL_TRIANGLES);
    for (int i = 0; i < N * N * 6; i++) {
        glColor4ubv(mesh[index_[i]].c);
        glVertex3fv(mesh[index_[i]].v);
    }
    glEnd();
}
static void texture_triangles(void)
{
    glEnable(GL_TEXTURE_2D);
    glBegin(GL_TRIANGLES);
    for (int i = 0; i < N * N * 6; i++) {
        glTexCoord2fv(&mesh[index_[i]].s);
        glVertex3fv(mesh[index_[i]].v);
    }
    glEnd();
}
static void texture_strips(void)
{
    glEnable(GL_TEXTURE_2D);
    for (int y = 0; y < N; y++) {
        glBegin(GL_TRIANGLE_STRIP);
        for (int x = 0; x <= N; x++) {
            glTexCoord2fv(&M(y + 1, x).s); glVertex3fv(M(y + 1, x).v);
            glTexCoord2fv(&M(y, x).s); glVertex3fv(M(y, x).v);
        }
        glEnd();
    }
}
/* as Quake draws its walls: a glBegin for each polygon */
static void polygons(void)
{
    glEnable(GL_TEXTURE_2D);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            if (!(x & 7))
                glBindTexture(GL_TEXTURE_2D, tex[(y + x) & 7]);
            glBegin(GL_POLYGON);
            glTexCoord2f(M(y, x).s, M(y, x).t); glVertex3fv(M(y, x).v);
            glTexCoord2f(M(y, x + 1).s, M(y, x + 1).t); glVertex3fv(M(y, x + 1).v);
            glTexCoord2f(M(y + 1, x + 1).s, M(y + 1, x + 1).t); glVertex3fv(M(y + 1, x + 1).v);
            glTexCoord2f(M(y + 1, x).s, M(y + 1, x).t); glVertex3fv(M(y + 1, x).v);
            glEnd();
        }
}
static void two_textures(void)
{
    if (!MultiTexCoord2f)
        return;
    for (int u = 1; u >= 0; u--) {
        ActiveTexture(GL_TEXTURE0_ARB + (GLenum)u);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, tex[u]);
    }
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            static const BYTE dx[] = { 0, 1, 1, 0 }, dy[] = { 0, 0, 1, 1 };
            glBegin(GL_POLYGON);
            for (int i = 0; i < 4; i++) {
                float *p = &M(y + dy[i], x + dx[i]).s;
                MultiTexCoord2f(GL_TEXTURE0_ARB, p[0], p[1]);
                MultiTexCoord2f(GL_TEXTURE1_ARB, p[0], p[1]);
                glVertex3fv(p + 5);
            }
            glEnd();
        }
    ActiveTexture(GL_TEXTURE1_ARB);
    glDisable(GL_TEXTURE_2D);
    ActiveTexture(GL_TEXTURE0_ARB);
}
/* corridors: polygons that reach far, with all levels of a texture */
static void floors(void)
{
    static GLuint n;
    if (!n) {
        glGenTextures(1, &n);
        glBindTexture(GL_TEXTURE_2D, n);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
        for (int l = 0; l < 7; l++)
            glTexImage2D(GL_TEXTURE_2D, l, 3, 64 >> l, 64 >> l, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    }
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, n);
    for (int i = 0; i < 144; i++) {
        float x = (float)(i / 4 % 6) - 3, y = (float)(i / 24 % 6) - 3;
        static const BYTE side[4][4] = { { 0, 0, 1, 0 }, { 1, 0, 1, 1 }, { 1, 1, 0, 1 }, { 0, 1, 0, 0 } };
        const BYTE *s = side[i & 3];
        glBegin(GL_POLYGON);
        glTexCoord2f(0, 0); glVertex3f(x + s[0], y + s[1], 0);
        glTexCoord2f(1, 0); glVertex3f(x + s[2], y + s[3], 0);
        glTexCoord2f(1, 8); glVertex3f(x + s[2], y + s[3], -12);
        glTexCoord2f(0, 8); glVertex3f(x + s[0], y + s[1], -12);
        glEnd();
    }
}
/* as Quake II draws its walls: each polygon with a texture and a light map */
static void walls(void)
{
    if (!MultiTexCoord2f)
        return;
    ActiveTexture(GL_TEXTURE1_ARB);
    glEnable(GL_TEXTURE_2D);
    ActiveTexture(GL_TEXTURE0_ARB);
    glEnable(GL_TEXTURE_2D);
    for (int i = 0; i < 576; i++) {
        float x = (float)(i % 24) / 24 - 0.5f, y = (float)(i / 24) / 24 - 0.5f;
        glBindTexture(GL_TEXTURE_2D, tex[i & 15]);
        ActiveTexture(GL_TEXTURE1_ARB);
        glBindTexture(GL_TEXTURE_2D, tex[16 + (i / 3 & 7)]);
        ActiveTexture(GL_TEXTURE0_ARB);
        glBegin(GL_POLYGON);
        for (int k = 0; k < 4; k++) {
            float s = k == 1 || k == 2, t = k > 1;
            MultiTexCoord2f(GL_TEXTURE0_ARB, s, t);
            MultiTexCoord2f(GL_TEXTURE1_ARB, s, t);
            glVertex2f(x + 0.04f * s, y + 0.04f * t);
        }
        glEnd();
    }
    ActiveTexture(GL_TEXTURE1_ARB);
    glDisable(GL_TEXTURE_2D);
    ActiveTexture(GL_TEXTURE0_ARB);
}
static void arrays_on(BOOL normals)
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof *mesh, mesh[0].v);
    glEnableClientState(normals ? GL_NORMAL_ARRAY : GL_COLOR_ARRAY);
    glDisableClientState(normals ? GL_COLOR_ARRAY : GL_NORMAL_ARRAY);
    glNormalPointer(GL_FLOAT, sizeof *mesh, mesh[0].n);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof *mesh, mesh[0].c);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glTexCoordPointer(2, GL_FLOAT, sizeof *mesh, &mesh[0].s);
}
static void elements(void)
{
    glEnable(GL_TEXTURE_2D);
    arrays_on(FALSE);
    if (LockArrays)
        LockArrays(0, (N + 1) * (N + 1));
    glDrawElements(GL_TRIANGLES, N * N * 6, GL_UNSIGNED_SHORT, index_);
    if (LockArrays)
        UnlockArrays();
}
static void light_one(void)
{
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    arrays_on(TRUE);
    glDrawElements(GL_TRIANGLES, N * N * 6, GL_UNSIGNED_SHORT, index_);
}
static void light_three(void)
{
    static const float at[3][4] = { { 1, 1, 1, 0 }, { -1, 1, 1, 1 }, { 0, 0, 2, 1 } }, white[4] = { 1, 1, 1, 1 };
    for (int i = 0; i < 3; i++) {
        glEnable(GL_LIGHT0 + (GLenum)i);
        glLightfv(GL_LIGHT0 + (GLenum)i, GL_POSITION, at[i]);
        glLightfv(GL_LIGHT0 + (GLenum)i, GL_SPECULAR, white);
    }
    glMaterialfv(GL_FRONT, GL_SPECULAR, white);
    glMaterialf(GL_FRONT, GL_SHININESS, 20);
    glEnable(GL_NORMALIZE);
    glEnable(GL_TEXTURE_2D);
    light_one();
}
static void fog(void)
{
    glEnable(GL_FOG);
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, 1);
    glFogf(GL_FOG_END, 2);
    elements();
}
/* larger than the window on all sides */
static void clipped(void)
{
    glScalef(8, 8, 8);
    glTranslatef(0, 0, 0.05f);
    elements();
}
static void list(void)
{
    if (!mesh_list) {
        mesh_list = glGenLists(1);
        glNewList(mesh_list, GL_COMPILE);
        texture_strips();
        glEndList();
    }
    glCallList(mesh_list);
}
static void many_textures(void)
{
    glEnable(GL_TEXTURE_2D);
    for (int i = 0; i < 576; i++) {
        float x = (float)(i % 24) / 24 - 0.5f, y = (float)(i / 24) / 24 - 0.5f;
        glBindTexture(GL_TEXTURE_2D, tex[i & 31]);
        glBegin(GL_QUADS);
        glTexCoord2f(0, 0); glVertex2f(x, y); glTexCoord2f(1, 0); glVertex2f(x + 0.04f, y);
        glTexCoord2f(1, 1); glVertex2f(x + 0.04f, y + 0.04f); glTexCoord2f(0, 1); glVertex2f(x, y + 0.04f);
        glEnd();
    }
}
/* A crowd in Half-Life: strips of 20 triangles, each with a texture of its
 * own and a palette of its own for that. The same without palettes before. */
static GLuint skin[32];
static void crowd(BOOL palettes)
{
    static BYTE pal[32][768];
    static PFNGLCOLORTABLEEXTPROC ColorTable;
    if (!skin[0]) {
        ColorTable = (PFNGLCOLORTABLEEXTPROC)wglGetProcAddress("glColorTableEXT");
        glGenTextures(32, skin);
        for (int i = 0; i < 32; i++) {
            glBindTexture(GL_TEXTURE_2D, skin[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            for (int k = 0; k < 768; k++)
                pal[i][k] = (BYTE)(k * (i + 3));
            if (ColorTable)
                glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT, 64, 64, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, texels + i * 512);
        }
    }
    if (palettes && !ColorTable)
        return;
    glEnable(GL_TEXTURE_2D);
    for (int i = 0; i < 160; i++) {
        float x = (float)(i % 16) / 16 - 0.5f, y = (float)(i / 16) / 10 - 0.5f;
        if (palettes)
            ColorTable(GL_SHARED_TEXTURE_PALETTE_EXT, GL_RGB, 256, GL_RGB, GL_UNSIGNED_BYTE, pal[i & 31]);
        glBindTexture(GL_TEXTURE_2D, (palettes ? skin : tex)[i & 31]);
        glBegin(GL_TRIANGLE_STRIP);
        for (int k = 0; k < 22; k++) {
            glColor3f(1, 1, 1);
            glTexCoord2f((float)(k & 1), (float)k / 22); glVertex2f(x + (float)(k & 1) * 0.05f, y + (float)k * 0.004f);
        }
        glEnd();
    }
}
static void crowd_plain(void) { crowd(FALSE); }
static void crowd_palettes(void) { crowd(TRUE); }
static void many_states(void)
{
    for (int i = 0; i < 576; i++) {
        float x = (float)(i % 24) / 24 - 0.5f, y = (float)(i / 24) / 24 - 0.5f;
        if (i & 1) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDisable(GL_TEXTURE_2D);
            glDepthMask(0);
        } else {
            glDisable(GL_BLEND);
            glEnable(GL_TEXTURE_2D);
            glDepthMask(1);
        }
        glColor4f(1, 1, 0, 0.5f);
        glRectf(x, y, x + 0.04f, y + 0.04f);
    }
}
/* as Quake changes its light maps: a part of a texture, then a polygon */
static void upload(void)
{
    static int k;
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex[31]);
    for (int i = 0; i < 32; i++) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, i & 48, 64, 16, GL_RGBA, GL_UNSIGNED_BYTE, texels + (k++ & 63) * 256);
        glRectf((float)i / 32 - 0.5f, -0.5f, (float)i / 32 - 0.48f, 0);
    }
}
static void large_upload(void)
{
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex[30]);
    glTexImage2D(GL_TEXTURE_2D, 0, 3, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glRectf(-0.5f, -0.5f, 0.5f, 0.5f);
}
static void text(void)
{
    static const char s[] = "The quick brown fox jumps over the lazy dog 0123456789";
    glDisable(GL_DEPTH_TEST);
    glListBase(font);
    for (int i = 0; i < 24; i++) {
        glRasterPos2f(-0.5f, 0.4f - 0.035f * (float)i);
        glCallLists(sizeof s - 1, GL_UNSIGNED_BYTE, s);
    }
}
static void lines(void)
{
    glBegin(GL_LINES);
    for (int i = 0; i < N * N * 6; i++)
        glVertex3fv(mesh[index_[i]].v);
    glEnd();
}
static void points(void)
{
    glPointSize(2);
    arrays_on(FALSE);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDrawArrays(GL_POINTS, 0, (N + 1) * (N + 1));
}
static void draw_pixels(void)
{
    glDisable(GL_DEPTH_TEST);
    glRasterPos2f(-0.5f, -0.4f);
    glDrawPixels(256, 128, GL_RGBA, GL_UNSIGNED_BYTE, texels);
}
static void read_pixels(void)
{
    static BYTE p[256 * 128 * 4];
    glRectf(-0.5f, -0.5f, 0.5f, 0.5f);
    glReadPixels(0, 0, 256, 128, GL_RGBA, GL_UNSIGNED_BYTE, p);
}
static void nothing(void) { }

static const struct { const char *name; void (*f)(void); } tests[] = {
    { "clear and swap", nothing }, { "coloured triangles", colour_triangles }, { "textured triangles", texture_triangles },
    { "textured strips", texture_strips }, { "polygons one by one", polygons }, { "polygons, 2 textures", two_textures },
    { "vertex arrays", elements }, { "one light", light_one }, { "three lights", light_three }, { "fog", fog },
    { "clipped", clipped }, { "display list", list }, { "many textures", many_textures }, { "many states", many_states },
    { "small uploads", upload }, { "large upload", large_upload }, { "text", text }, { "lines", lines }, { "points", points },
    { "glDrawPixels", draw_pixels }, { "glReadPixels", read_pixels }, { "walls, 2 textures", walls },
    { "corridors", floors },
    { "crowd", crowd_plain }, { "crowd, palettes", crowd_palettes } };

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA c = { .lpfnWndProc = DefWindowProcA, .hInstance = inst, .lpszClassName = "GLBENCH", .style = CS_OWNDC };
    DEVMODEA m = { .dmSize = sizeof m, .dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT, .dmPelsWidth = 640, .dmPelsHeight = 480 };
    PIXELFORMATDESCRIPTOR d = { .nSize = sizeof d, .nVersion = 1, .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                .cColorBits = 16, .cDepthBits = 16 };
    HGLRC rc;
    HWND win;
    MSG msg;
    int n;

    for (char *p = cmd; *p; p++)
        if (*p == '/')
            switch (p[1] & ~32) {
            case 'B': bpp = atoi(p + 2); break;
            case 'T': ms = atoi(p + 2); break;
            case 'W': only = atoi(p + 2); break;
            case 'I': interval = atoi(p + 2); break;
            }
    f = fopen("C:\\GLBENCH.LOG", "wb");
    m.dmBitsPerPel = (DWORD)bpp;
    ChangeDisplaySettingsA(&m, CDS_FULLSCREEN);
    RegisterClassA(&c);
    win = CreateWindowA("GLBENCH", "GLBENCH", WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, W, H, NULL, NULL, inst, NULL);
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageA(&msg);
    dc = GetDC(win);
    n = ChoosePixelFormat(dc, &d);
    if (!n || !SetPixelFormat(dc, n, &d) || !(rc = wglCreateContext(dc)) || !wglMakeCurrent(dc, rc)) {
        say("FAIL: no context: format %d, error %d", n, GetLastError());
        return 1;
    }
    say("%s, %s, %d bpp, %d ms a test", glGetString(GL_VENDOR), glGetString(GL_RENDERER), GetDeviceCaps(dc, BITSPIXEL), ms);
    MultiTexCoord2f = (PFNGLMULTITEXCOORD2FARBPROC)wglGetProcAddress("glMultiTexCoord2fARB");
    ActiveTexture = (PFNGLACTIVETEXTUREARBPROC)wglGetProcAddress("glActiveTextureARB");
    LockArrays = (PFNGLLOCKARRAYSEXTPROC)wglGetProcAddress("glLockArraysEXT");
    UnlockArrays = (PFNGLUNLOCKARRAYSEXTPROC)wglGetProcAddress("glUnlockArraysEXT");
    if (interval >= 0) {
        BOOL (WINAPI *SwapInterval)(int) = (BOOL (WINAPI *)(int))wglGetProcAddress("wglSwapIntervalEXT");
        say("swap interval %d%s", interval, SwapInterval && SwapInterval(interval) ? "" : ": refused");
    }
    make();
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    for (int i = 0; i < (int)(sizeof tests / sizeof *tests); i++) {
        DWORD t0, t, frames = 0;
        if (only && only != i + 1)
            continue;
        for (int warm = 0; warm < 2; warm++) {
            glFinish();
            t0 = GetTickCount();
            frames = 0;
            do {
                start();
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                tests[i].f();
                SwapBuffers(dc);
                frames++;
                t = GetTickCount() - t0;
            } while (t < (warm ? (DWORD)ms : 50));
            glFinish();
            t = GetTickCount() - t0;
        }
        say("%2d %-22s %6d.%d frames/s", i + 1, tests[i].name, frames * 1000 / t, frames * 10000 / t % 10);
    }
    say("done, error %d", glGetError());
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(rc);
    ReleaseDC(win, dc);
    DestroyWindow(win);
    ChangeDisplaySettingsA(NULL, 0);
    fclose(f);
    return 0;
}
