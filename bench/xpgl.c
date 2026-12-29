/* XPGL.EXE - OpenGL on Windows XP, what GLTEST does not see: windows that lie
 * over the picture, that move and change their size, another mode while a
 * program draws, programs that end without a word, and calls of the display
 * driver with nonsense in them (driver/m6glesc.h).
 *   /K    draws and ends without cleaning up: the test starts itself so
 * What it says goes to the debugger, and to C:\XPGL.LOG if there is a C:.
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <ddraw.h>
#include <ddrawi.h>
#include <d3dhal.h>
#include <GL/gl.h>
#include <stdio.h>
#include "../driver/m6glesc.h"

static FILE *f;
static int bad;

static void say(const char *fmt, ...)
{
    char b[300], line[320];
    va_list a;
    va_start(a, fmt);
    wvsprintfA(b, fmt, a);
    va_end(a);
    wsprintfA(line, "XPGL: %s\n", b);
    OutputDebugStringA(line);
    if (f) {
        fprintf(f, "%s\r\n", b);
        fflush(f);
    }
}
static BOOL check(BOOL ok, const char *what)
{
    if (!ok) {
        bad++;
        say("FAIL %s", what);
    }
    return ok;
}

static void messages(void)
{
    MSG m;
    for (DWORD from = GetTickCount(); GetTickCount() - from < 200; Sleep(10))
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE))
            DispatchMessageA(&m);
}

static HWND window(int x, int y, int w, int h, HBRUSH color)
{
    static int n;
    char name[20];
    WNDCLASSA c = { .lpfnWndProc = DefWindowProcA, .hInstance = GetModuleHandleA(NULL), .hbrBackground = color, .style = CS_OWNDC };
    HWND win;
    wsprintfA(name, "XPGL%d", n++);
    c.lpszClassName = name;
    RegisterClassA(&c);
    win = CreateWindowExA(WS_EX_TOPMOST, name, name, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, x, y, w, h, NULL, NULL,
                          c.hInstance, NULL);
    messages();
    return win;
}

static HGLRC context(HDC dc)
{
    PIXELFORMATDESCRIPTOR d = { .nSize = sizeof d, .nVersion = 1, .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                .cColorBits = 16, .cDepthBits = 16 };
    HGLRC rc;
    int n = ChoosePixelFormat(dc, &d);
    if (!n || !SetPixelFormat(dc, n, &d) || !(rc = wglCreateContext(dc)) || !wglMakeCurrent(dc, rc))
        return NULL;
    return rc;
}

/* red above, green below, with a texture of the other colour's share: it has to survive as well */
static GLuint texture;
static void draw(HDC dc, int w, int h)
{
    static const BYTE texels[16] = { 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 };
    if (!texture) {
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
        glEnable(GL_TEXTURE_2D);
    }
    glViewport(0, 0, w, h);
    glClearColor(1, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glColor3f(0, 1, 0);
    glRectf(-1, -1, 1, 0);
    SwapBuffers(dc);
    glFinish();
}

enum { RED = 1, GREEN = 2, BLUE = 4 };
static int seen(int x, int y)
{
    HDC s = CreateDCA("DISPLAY", NULL, NULL, NULL);
    COLORREF c = GetPixel(s, x, y);
    DeleteDC(s);
    return (GetRValue(c) > 127) + 2 * (GetGValue(c) > 127) + 4 * (GetBValue(c) > 127);
}
static void see(int x, int y, int want, const char *what)
{
    int got = seen(x, y);
    if (got != want) {
        bad++;
        say("FAIL %s: at %d,%d is %d, should be %d", what, x, y, got, want);
    }
}

static HRESULT call(M6GLCALL *t, DWORD op)
{
    HDC dc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    int r;
    t->op = op;
    t->version = M6GL_CALLS;
    t->result = 0x12345678;
    r = ExtEscape(dc, M6GL_ESCAPE, sizeof *t, (LPCSTR)t, sizeof *t, (LPSTR)t);
    DeleteDC(dc);
    return r > 0 ? t->result : E_FAIL;
}

static void windows(HWND win, HDC dc)
{
    HWND over;

    draw(dc, 200, 200);
    see(105, 105, RED, "the upper half");
    see(105, 295, GREEN, "the lower half");
    over = window(150, 150, 100, 100, GetStockObject(WHITE_BRUSH));
    draw(dc, 200, 200);
    see(105, 105, RED, "beside a window that covers it");
    see(200, 200, 7, "a window that covers it");
    see(152, 152, 7, "its corner");
    see(295, 295, GREEN, "behind its other corner");
    SetWindowPos(over, HWND_TOPMOST, 220, 220, 0, 0, SWP_NOSIZE);
    messages();
    draw(dc, 200, 200);
    see(160, 160, RED, "where the window was");
    see(260, 260, 7, "where it is now");
    DestroyWindow(over);
    messages();
    draw(dc, 200, 200);
    see(260, 260, GREEN, "after it has gone");

    SetWindowPos(win, HWND_TOPMOST, 300, 50, 0, 0, SWP_NOSIZE);
    messages();
    draw(dc, 200, 200);
    see(305, 55, RED, "at another place");
    see(495, 245, GREEN, "at another place, below");
    SetWindowPos(win, HWND_TOPMOST, 300, 50, 300, 100, 0);
    messages();
    draw(dc, 300, 100);             /* finds the new size when it shows the old one */
    draw(dc, 300, 100);
    see(595, 55, RED, "with another size");
    see(595, 145, GREEN, "with another size, below");
    /* partly beside the screen */
    SetWindowPos(win, HWND_TOPMOST, -100, -50, 200, 200, 0);
    messages();
    draw(dc, 200, 200);
    draw(dc, 200, 200);
    see(5, 5, RED, "beyond the screen's edge");
    see(95, 145, GREEN, "beyond the screen's edge, below");
}

static void modes(HWND win, HDC dc)
{
    static const struct { int w, h, bpp; } m[] = { { 800, 600, 0 }, { 640, 480, 0 }, { 1024, 768, 0 } };
    SetWindowPos(win, HWND_TOPMOST, 100, 100, 200, 200, 0);
    messages();
    for (int i = 0; i < 3; i++) {
        DEVMODEA d = { .dmSize = sizeof d, .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT, .dmPelsWidth = (DWORD)m[i].w, .dmPelsHeight = (DWORD)m[i].h };
        LONG r = ChangeDisplaySettingsA(&d, CDS_FULLSCREEN);
        if (!check(r == DISP_CHANGE_SUCCESSFUL, "ChangeDisplaySettings"))
            continue;
        SetWindowPos(win, HWND_TOPMOST, 100, 100, 200, 200, 0);
        messages();
        draw(dc, 200, 200);             /* may be lost */
        draw(dc, 200, 200);
        say("%dx%d", m[i].w, m[i].h);
        see(105, 105, RED, "after a change of the mode");
        see(295, 295, GREEN, "after a change of the mode, below");
        see(310, 310, 0, "beside the window");
    }
}

static DWORD count(void)
{
    M6GLCALL t = { 0 };
    return call(&t, GLK_START) == DD_OK ? t.count : 0xFFFFFFFF;
}

static void ends(void)
{
    const DWORD before = count();
    char me[MAX_PATH + 8];
    STARTUPINFOA s = { .cb = sizeof s };
    PROCESS_INFORMATION p;
    DWORD code = 0;

    GetModuleFileNameA(NULL, me, MAX_PATH);
    lstrcatA(me, " /K");
    for (int i = 0; i < 3; i++) {
        if (!check(CreateProcessA(NULL, me, NULL, NULL, FALSE, 0, NULL, NULL, &s, &p), "CreateProcess"))
            return;
        WaitForSingleObject(p.hProcess, 60000);
        GetExitCodeProcess(p.hProcess, &code);
        check(code == 77, "the other program has drawn");
    }
    say("%lu surfaces, %lu after three programs were killed", before, count());
    check(count() == before, "what killed programs had is free again");
}

/* Nothing of this may do more than fail. */
static void nonsense(void)
{
    static const DWORD places[] = { 0, 0x10, 0x7FFE0000, 0x80000000, 0x90000000, 0xFFFFF000 };
    M6GLCALL t = { 0 }, c;
    HDC dc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    DWORD rt, z, id;
    static DWORD commands[64];

    /* one of our own to compare */
    t.kind = GLK_TARGET; t.width = t.height = 64; t.levels = 1;
    check(call(&t, GLK_CREATE) == DD_OK, "a target");
    rt = t.surface;
    t.kind = GLK_DEPTH;
    t.format.dwSize = sizeof t.format;
    t.format.dwFlags = DDPF_ZBUFFER;
    t.format.dwZBufferBitDepth = 16;
    t.format.dwZBitMask = 0xFFFF;
    check(call(&t, GLK_CREATE) == DD_OK, "a depth buffer");
    z = t.surface;
    ZeroMemory(&c, sizeof c);
    c.surface = rt; c.depth = z;
    check(call(&c, GLK_CONTEXT) == DD_OK, "a context");
    id = c.context;

    /* sizes and kinds */
    for (int i = 0; i < 7; i++) {
        ZeroMemory(&t, sizeof t);
        t.kind = i == 0 ? 4 : i == 1 ? 0xFFFFFFFF : i == 2 ? GLK_CUBE : GLK_TARGET;
        t.width = i == 3 ? 0 : i == 4 ? 0x80000001 : i == 5 ? 2049 : 64;
        t.height = i == 2 ? 32 : 64;
        t.levels = i == 6 ? 0xFFFFFFFF : 1;
        check(FAILED(call(&t, GLK_CREATE)), "a surface that cannot be");
    }
    ZeroMemory(&t, sizeof t);
    t.kind = GLK_TEXTURE; t.width = t.height = 64; t.levels = 7;
    check(FAILED(call(&t, GLK_CREATE)), "a texture without a format");
    memset(&t.format, 0xFF, sizeof t.format);
    check(FAILED(call(&t, GLK_CREATE)), "a texture with a wild format");

    /* numbers that are not ours */
    for (int i = 0; i < 4; i++) {
        const DWORD n = i == 0 ? 0 : i == 1 ? 16000 : i == 2 ? 16385 : 0xFFFFFFFF;
        ZeroMemory(&t, sizeof t);
        t.surface = n;
        call(&t, GLK_FREE);
        t.surface = n;
        check(FAILED(call(&t, GLK_CONTEXT)), "a context without a target");
        t.surface = n;
        t.width = t.height = 64;
        t.window = (DWORD)GetDesktopWindow();
        check(FAILED(call(&t, GLK_SHOW)), "to show what is not there");
        t.context = id + n;
        if (n)
            check(FAILED(call(&t, GLK_DRAW)), "to draw with a foreign context");
        call(&t, GLK_CONTEXT_FREE);
        if (!n) {
            ZeroMemory(&c, sizeof c);
            c.surface = rt; c.depth = z;
            check(call(&c, GLK_CONTEXT) == DD_OK, "another context");
            id = c.context;
        }
    }
    ZeroMemory(&t, sizeof t);
    t.surface = z;
    check(FAILED(call(&t, GLK_CONTEXT)), "a depth buffer as the target");
    t.surface = rt; t.depth = rt;
    check(FAILED(call(&t, GLK_CONTEXT)), "a target as the depth buffer");

    /* places where nothing is, or what is not ours */
    for (int i = 0; i < 6; i++) {
        ZeroMemory(&t, sizeof t);
        t.context = id;
        t.commands = places[i]; t.bytes = 256;
        t.vertices = (DWORD)commands; t.count = 4; t.stride = 24; t.fvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR;
        check(FAILED(call(&t, GLK_DRAW)), "commands from nowhere");
        commands[0] = D3DDP2OP_TRIANGLELIST | 1ul << 16;
        t.commands = (DWORD)commands; t.bytes = 6;
        t.vertices = places[i];
        check(FAILED(call(&t, GLK_DRAW)), "vertices from nowhere");
    }
    t.commands = (DWORD)commands; t.bytes = 0xFFFFFFFF; t.vertices = (DWORD)commands;
    check(FAILED(call(&t, GLK_DRAW)), "too many commands");
    t.op = 1000; t.version = M6GL_CALLS;
    check(FAILED(call(&t, 1000)), "an unknown call");
    t.op = GLK_START; t.version = 77;
    ExtEscape(dc, M6GL_ESCAPE, sizeof t, (LPCSTR)&t, sizeof t, (LPSTR)&t);
    check(FAILED(t.result), "another version");
    check(ExtEscape(dc, M6GL_ESCAPE, 8, (LPCSTR)&t, 8, (LPSTR)&t) <= 0, "a short call");
    check(ExtEscape(dc, WNDOBJ_SETUP, 4, (LPCSTR)&t, 0, NULL) <= 0, "a short window");
    {
        M6GLWINDOW w = { M6GL_WINDOW, 0x12345678 };
        check(ExtEscape(dc, WNDOBJ_SETUP, sizeof w, (LPCSTR)&w, 0, NULL) <= 0, "a window that is none");
    }

    /* the good one still works */
    ZeroMemory(&t, sizeof t);
    commands[0] = D3DDP2OP_RENDERSTATE | 1ul << 16;
    commands[1] = D3DRENDERSTATE_ZENABLE;
    commands[2] = 0;
    t.context = id;
    t.commands = (DWORD)commands; t.bytes = 12;
    t.vertices = (DWORD)commands; t.count = 1; t.stride = 24; t.fvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR;
    check(call(&t, GLK_DRAW) == DD_OK, "a good call after all this");
    /* the target goes before its context */
    t.surface = rt;
    call(&t, GLK_FREE);
    t.context = id;
    call(&t, GLK_DRAW);
    t.surface = z;
    call(&t, GLK_FREE);
    t.context = id;
    check(call(&t, GLK_CONTEXT_FREE) == DD_OK, "to free the context");
    DeleteDC(dc);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    const BOOL killed = cmd[0] == '/' && (cmd[1] & ~32) == 'K';
    HWND under, win;
    HDC dc;
    HGLRC rc;
    DWORD was;

    if (!killed)
        f = fopen("C:\\XPGL.LOG", "wb");
    under = killed ? NULL : window(0, 0, 1024, 768, GetStockObject(BLACK_BRUSH));
    win = window(100, 100, 200, 200, NULL);
    dc = GetDC(win);
    if (!(rc = context(dc))) {
        say("FAIL no context, error %lu", GetLastError());
        return 1;
    }
    draw(dc, 200, 200);
    if (killed) {
        TerminateProcess(GetCurrentProcess(), glGetError() ? 1 : 77);
        return 1;
    }
    say("%s, %d bpp", glGetString(GL_RENDERER), GetDeviceCaps(dc, BITSPIXEL));
    was = count();
    say("windows");
    windows(win, dc);
    say("modes");
    modes(win, dc);
    say("programs that are killed");
    ends();
    say("nonsense");
    nonsense();
    SetWindowPos(win, HWND_TOPMOST, 100, 100, 200, 200, 0);
    messages();
    draw(dc, 200, 200);
    draw(dc, 200, 200);
    see(105, 105, RED, "at last");
    check(count() == was, "nothing is left over");
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(rc);
    DestroyWindow(win);
    DestroyWindow(under);
    ChangeDisplaySettingsA(NULL, 0);
    say("%s, %d failures", bad ? "FAIL" : "PASS", bad);
    return bad != 0;
}
