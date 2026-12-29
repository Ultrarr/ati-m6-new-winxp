/* XPDD.EXE - the DirectDraw part of the driver for Windows XP, called through
 * the way in that only its test build has (driver/xp/ddtest.c), because
 * the DirectDraw of ReactOS 0.4.15 calls no driver. Fills, copies with and
 * without a colour key and GDI's own drawing are repeated in memory by the
 * CPU and compared; then page flips, and the video overlay, which cannot be
 * read back: for each picture it writes "LOOK name" and waits 3 seconds, and
 * ci/xptest.py looks at the screen. The last line, also in C:\XPDD.LOG, says
 * PASS or FAIL.
 *
 *   XPDD [/S SEED] [/N COUNT]
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <ddraw.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ddtest.h"

static HDC sdc;
static BYTE *memory;                    /* the video memory in this program */
static int bad, bpp, W, H;
static DDT t;
static FILE *f;                         /* C:\XPDD.LOG; not on a system on a CD */

static void say(const char *fmt, ...)
{
    char b[300];
    int n = sprintf(b, "XPDD: ");
    va_list a;
    va_start(a, fmt);
    n += vsprintf(b + n, fmt, a);
    va_end(a);
    strcpy(b + n, "\n");
    OutputDebugStringA(b);
    if (f) {
        fputs(b, f);
        fflush(f);
    }
}

static void check(BOOL ok, const char *what)
{
    if (!ok) {
        bad++;
        say("FAIL %s: handled %lu, result %lx, %lx %lx", what, t.handled, t.result, t.out[0], t.out[1]);
    }
}

static unsigned seed = 1;
static int rnd(int n)
{
    seed = seed * 1103515245 + 12345;
    return (int)((seed >> 16 & 0x7FFF) * (unsigned)n >> 15);
}

/* one call of the driver; its answer stays in t */
static HRESULT ask(DDT q)
{
    int r;
    t = q;
    t.handled = 0xDEAD;
    GdiFlush();
    r = ExtEscape(sdc, DDT_ESCAPE, sizeof t, (LPCSTR)&t, sizeof t, (LPSTR)&t);
    if (r <= 0 || t.handled == 0xDEAD) {
        say("FAIL the driver has no way in for this test: escape %lu gives %d", q.op, r);
        bad++;
        return DDERR_GENERIC;
    }
    return t.result;
}
#define ASK(...) ask((DDT){ __VA_ARGS__ })

/* as DirectDraw does it when a program wants to wait; FALSE: no end after a second */
static BOOL done(DDT q)
{
    DWORD from = GetTickCount();
    while (ask(q) == DDERR_WASSTILLDRAWING)
        if (GetTickCount() - from > 1000)
            return FALSE;
    return t.result == DD_OK;
}
#define DONE(...) done((DDT){ __VA_ARGS__ })

/* ------------------------------------------- the surfaces and their model */

typedef struct { DWORD at, pitch, w, h; BYTE *model; } SURFACE;
static SURFACE s[DDT_SURFACES];

static DWORD colour(int r, int g, int b)
{
    return bpp == 16 ? (DWORD)(r >> 3 << 11 | g >> 2 << 5 | b >> 3) : (DWORD)(r << 16 | g << 8 | b);
}

static BOOL create(int n, DWORD caps, DWORD w, DWORD h, const char *code)
{
    DWORD c = 0;
    if (code)
        memcpy(&c, code, 4);
    if (ASK(.op = DDT_CREATE, .a = (DWORD)n, .b = caps | DDSCAPS_VIDEOMEMORY, .from = { 0, 0, (LONG)w, (LONG)h }, .color = c) != DD_OK) {
        check(FALSE, code ? code : "create");
        return FALSE;
    }
    s[n].at = t.out[0];
    s[n].pitch = t.out[1];
    s[n].w = w;
    s[n].h = h;
    return TRUE;
}

static BOOL start(void)
{
    if (ASK(.op = DDT_START) != DD_OK)
        return FALSE;
    check(!t.out[5] && t.out[0] == 1 && t.out[3] == 4 && t.out[2] > t.out[1], "the description of the card");
    say("%dx%d, %d bpp, heap %lx to %lx", W, H, bpp, t.out[1], t.out[2]);
    s[0].at = 0;
    s[0].w = (DWORD)W;
    s[0].h = (DWORD)H;
    s[0].pitch = ((DWORD)(W * bpp / 8) + 63) & ~63u;
    if (ASK(.op = DDT_MAP, .a = 1) != DD_OK || !t.out[0]) {
        check(FALSE, "map the memory");
        return FALSE;
    }
    memory = (BYTE *)t.out[0];
    return TRUE;
}

static void stop(void)
{
    ASK(.op = DDT_MAP, .a = 0, .b = (DWORD)memory);
    check(t.result == DD_OK && IsBadReadPtr(memory, 4), "unmap the memory");
}

static DWORD get(const BYTE *p, DWORD x) { return bpp == 16 ? ((const WORD *)p)[x] : ((const DWORD *)p)[x]; }
static void put(BYTE *p, DWORD x, DWORD c)
{
    if (bpp == 16)
        ((WORD *)p)[x] = (WORD)c;
    else
        ((DWORD *)p)[x] = c;
}

static BOOL same(int n, const char *what)
{
    for (int i = 0; i < 4; i++) {
        check(DONE(.op = DDT_LOCK, .a = (DWORD)i, .flags = DDLOCK_WAIT) && !t.handled, "Lock");
        for (DWORD y = 0; y < s[i].h; y++) {
            const BYTE *a = memory + s[i].at + y * s[i].pitch, *b = s[i].model + y * s[i].pitch;
            if (!memcmp(a, b, s[i].w * (DWORD)bpp / 8))
                continue;
            for (DWORD x = 0; x < s[i].w; x++)
                if ((get(a, x) ^ get(b, x)) & (i || bpp < 32 ? ~0u : 0xFFFFFFu)) {
                    say("FAIL after operation %d, %s: surface %d at %lu,%lu is %lx, want %lx", n, what, i, x, y, get(a, x), get(b, x));
                    bad++;
                    ASK(.op = DDT_UNLOCK, .a = (DWORD)i);
                    return FALSE;
                }
        }
        ASK(.op = DDT_UNLOCK, .a = (DWORD)i);
    }
    return TRUE;
}

static void drawing(int count)
{
    static const WORD size[4][2] = { { 0, 0 }, { 200, 150 }, { 333, 77 }, { 1100, 40 } };
    DWORD colours[4] = { colour(255, 0, 255), colour(0, 128, 64), colour(16, 32, 200), colour(255, 255, 255) };
    BYTE *copy = malloc(1200 * 4);
    int made[4] = { 0 };

    for (int i = 0; i < 4; i++) {
        if (i && !create(i, DDSCAPS_OFFSCREENPLAIN, size[i][0], size[i][1], NULL))
            return;
        s[i].model = malloc(s[i].pitch * s[i].h);
        check(DONE(.op = DDT_LOCK, .a = (DWORD)i), "Lock");
        for (DWORD y = 0; y < s[i].h; y++)
            for (DWORD x = 0; x < s[i].w; x++) {
                DWORD c = rnd(2) ? colours[rnd(4)] : colour(rnd(256), rnd(256), rnd(256));
                put(memory + s[i].at + y * s[i].pitch, x, c);
                put(s[i].model + y * s[i].pitch, x, c);
            }
        ASK(.op = DDT_UNLOCK, .a = (DWORD)i);
    }
    if (!same(0, "the CPU's own writes"))
        return;
    for (int n = 1; n <= count; n++) {
        int kind = rnd(4), to = rnd(4), from = rnd(3) ? rnd(4) : to;
        int w, h, x, y, u, v;
        DWORD c = colours[rnd(4)];
        static char log[16][120];           /* the operations since the last comparison */
        char *what = log[n % 16];
        const char *name;
        BOOL ok;

        if (kind == 3)
            to = 0;
        w = (int)min(s[to].w, s[from].w);
        h = (int)min(s[to].h, s[from].h);
        if (rnd(2)) {
            w = min(w, 40);
            h = min(h, 20);
        }
        w = 1 + rnd(w);
        h = 1 + rnd(h);
        x = rnd((int)s[to].w - w + 1);
        y = rnd((int)s[to].h - h + 1);
        u = rnd((int)s[from].w - w + 1);
        v = rnd((int)s[from].h - h + 1);
        if (to == from && rnd(2)) {         /* over each other by a few pixels */
            u = x + rnd(17) - 8;
            v = y + rnd(5) - 2;
            u = max(0, min((int)s[from].w - w, u));
            v = max(0, min((int)s[from].h - h, v));
        }
        made[kind]++;
        switch (kind) {
        case 0:
            name = "fill";
            ok = DONE(.op = DDT_BLT, .a = (DWORD)to, .b = DDT_NONE, .to = { x, y, x + w, y + h }, .color = c,
                      .flags = DDBLT_COLORFILL | (rnd(2) ? DDBLT_WAIT : 0));
            break;
        case 1: case 2:
            name = kind == 1 ? "copy" : "copy with a key";
            ok = DONE(.op = DDT_BLT, .a = (DWORD)to, .b = (DWORD)from, .to = { x, y, x + w, y + h }, .from = { u, v, u + w, v + h },
                      .rop = SRCCOPY, .key = c, .flags = DDBLT_ROP | (kind == 2 ? DDBLT_KEYSRCOVERRIDE : 0) | (rnd(2) ? DDBLT_WAIT : 0));
            break;
        default: {                          /* GDI has the same engine */
            COLORREF rgb = RGB(rnd(2) * 255, rnd(2) * 255, rnd(2) * 255);
            HBRUSH b = CreateSolidBrush(rgb);
            HGDIOBJ old = SelectObject(sdc, b);
            name = "GDI";
            c = colour(GetRValue(rgb), GetGValue(rgb), GetBValue(rgb));
            ok = PatBlt(sdc, x, y, w, h, PATCOPY);
            t.handled = 1;
            SelectObject(sdc, old);
            DeleteObject(b);
        }
        }
        sprintf(what, "%s %d to %d, %d,%d to %d,%d %dx%d colour %lx", name, from, to, u, v, x, y, w, h, c);
        if (!ok || !t.handled) {
            check(FALSE, what);
            return;
        }
        for (int i = 0; i < h; i++) {
            int row = v >= y ? i : h - 1 - i;
            BYTE *d = s[to].model + (DWORD)(y + row) * s[to].pitch;
            if (kind == 1 || kind == 2)
                memcpy(copy, s[from].model + (DWORD)(v + row) * s[from].pitch + u * bpp / 8, (size_t)(w * bpp / 8));
            for (int k = 0; k < w; k++) {
                DWORD p = kind == 1 || kind == 2 ? get(copy, (DWORD)k) : c;
                if (kind != 2 || p != c)
                    put(d, (DWORD)(x + k), p);
            }
        }
        if ((n % 16 == 0 || n == count) && !same(n, what)) {
            for (int i = max(1, n - 15); i <= n; i++)
                say("%d: %s", i, log[i % 16]);
            return;
        }
    }
    say("%d fills, %d copies, %d with a key, %d by GDI equal to memory", made[0], made[1], made[2], made[3]);

    /* what the driver leaves to DirectDraw, and what it refuses */
    ASK(.op = DDT_BLT, .a = 1, .b = 2, .to = { 0, 0, 20, 20 }, .from = { 0, 0, 10, 10 }, .rop = SRCCOPY, .flags = DDBLT_ROP | DDBLT_WAIT);
    check(!t.handled, "a stretching copy is not for the driver");
    ASK(.op = DDT_BLT, .a = 1, .b = 2, .to = { 0, 0, 20, 20 }, .from = { 0, 0, 20, 20 }, .rop = SRCINVERT, .flags = DDBLT_ROP | DDBLT_WAIT);
    check(!t.handled, "a copy with XOR is not for the driver");
    ASK(.op = DDT_CREATE, .a = 9, .b = DDSCAPS_OFFSCREENPLAIN, .from = { 0, 0, 64, 64 }, .key = bpp == 16 ? 32 : 16);
    check(t.result == DDERR_INVALIDPIXELFORMAT, "a surface with another format");
    ASK(.op = DDT_CREATE, .a = 9, .b = DDSCAPS_TEXTURE, .from = { 0, 0, 64, 64 });
    check(t.result == DDERR_INVALIDPIXELFORMAT, "a texture, before there is Direct3D");
    check(DONE(.op = DDT_BLT_STATUS, .a = 1, .flags = DDGBS_ISBLTDONE), "GetBltStatus");
    free(copy);
}

/* --------------------------------------------------------------- flips */

#define CRTC_OFFSET 0x224

static void flips(void)
{
    static const BYTE rgb[3][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 } };
    DWORD from, ms, last, next;
    int n;

    for (n = 0; n < 3; n++) {
        if (n && !create(3 + n, DDSCAPS_FLIP | DDSCAPS_BACKBUFFER | DDSCAPS_OFFSCREENPLAIN, (DWORD)W, (DWORD)H, NULL))
            return;
        DONE(.op = DDT_BLT, .a = n ? (DWORD)n + 3 : 0, .b = DDT_NONE, .to = { 0, 0, W, H },
             .color = colour(rgb[n][0], rgb[n][1], rgb[n][2]), .flags = DDBLT_COLORFILL | DDBLT_WAIT);
    }
    check(DONE(.op = DDT_VBLANK, .flags = DDWAITVB_BLOCKBEGIN), "wait for the vertical blank");
    from = GetTickCount();
    for (n = 0, last = 0; n < 60; n++, last = next) {   /* 0, 4, 5 and again */
        next = last == 0 ? 4 : last == 4 ? 5 : 0;
        if (!DONE(.op = DDT_FLIP, .a = last, .b = next)) {
            check(FALSE, "Flip");
            return;
        }
        ASK(.op = DDT_REGISTER, .a = CRTC_OFFSET);
        if ((t.out[0] & 0x7FFFFFF) != s[next].at) {
            check(FALSE, "the page that the chip shows");
            return;
        }
        /* the old page is busy until the chip has left it */
        ASK(.op = DDT_LOCK, .a = last);
        ASK(.op = DDT_UNLOCK, .a = last);
        check(DONE(.op = DDT_FLIP_STATUS, .a = 0, .flags = DDGFS_ISFLIPDONE), "GetFlipStatus");
        check(ASK(.op = DDT_LOCK, .a = last) == DD_OK, "Lock after the flip");
        ASK(.op = DDT_UNLOCK, .a = last);
    }
    ms = GetTickCount() - from;
    say("60 flips in %lu ms", ms);
    /* 60 Hz; the emulator's clock may be coarse */
    check(ms >= 500, "flips wait for the vertical blank");
    check(DONE(.op = DDT_FLIP, .a = 0, .b = 5), "Flip");
    ASK(.op = DDT_TO_GDI);
    ASK(.op = DDT_REGISTER, .a = CRTC_OFFSET);
    check((t.out[0] & 0x7FFFFFF) == 0, "back to GDI's page");
    ASK(.op = DDT_DESTROY, .a = 4);
    ASK(.op = DDT_DESTROY, .a = 5);
}

/* --------------------------------------------------------------- video */

typedef struct { BYTE y, u, v; } YUV;
static const YUV RED = { 81, 90, 240 }, GREEN = { 145, 54, 34 }, BLUE = { 41, 240, 110 }, WHITE = { 235, 128, 128 },
                 YELLOW = { 210, 16, 146 };

/* four quarters: a b / c d */
static void paint(int n, const char *code, YUV a, YUV b, YUV c, YUV e)
{
    const DWORD pitch = s[n].pitch, h = s[n].h, w = s[n].w;
    const BOOL planar = code[1] == 'V' || code[0] == 'I', vfirst = code[1] == 'V', uyvy = code[0] == 'U';
    BYTE *p = memory + s[n].at, *p1 = p + pitch * h, *p2 = p1 + pitch / 2 * (h / 2);

    for (DWORD y = 0; y < h; y++)
        for (DWORD x = 0; x < w; x += 2) {
            YUV k = y < h / 2 ? x < w / 2 ? a : b : x < w / 2 ? c : e;
            BYTE *q = p + y * pitch + (planar ? x : 2 * x);
            if (planar) {
                q[0] = q[1] = k.y;
                p1[y / 2 * (pitch / 2) + x / 2] = vfirst ? k.v : k.u;
                p2[y / 2 * (pitch / 2) + x / 2] = vfirst ? k.u : k.v;
            } else if (uyvy) {
                q[0] = k.u; q[1] = k.y; q[2] = k.v; q[3] = k.y;
            } else {
                q[0] = k.y; q[1] = k.u; q[2] = k.y; q[3] = k.v;
            }
        }
}

static void look(const char *name)
{
    say("LOOK %s", name);
    Sleep(3000);
}

static void box(int l, int u, int r, int b, DWORD c)
{
    check(DONE(.op = DDT_BLT, .a = 0, .b = DDT_NONE, .to = { l, u, r, b }, .color = c, .flags = DDBLT_COLORFILL | DDBLT_WAIT), "fill");
}

static void over(int n, RECTL to, RECTL from, DWORD flags)
{
    check(ASK(.op = DDT_OVERLAY, .a = (DWORD)n, .b = 0, .to = to, .from = from, .flags = flags) == DD_OK && t.handled, "UpdateOverlay");
}

/* The pictures are those of OVTEST. Flips come in two ways: the pages exchange
 * their addresses, or keep them. */
static void video(void)
{
    static const char *const codes[] = { "UYVY", "YV12", "IYUV" };
    const DWORD key = colour(255, 0, 255);
    const RECTL whole = { 0, 0, 160, 120 };

    box(0, 0, W, H, 0);
    box(W / 4, H / 4, W * 3 / 4, H * 3 / 4, key);
    box(W / 2 - 20, H / 2 - 20, W / 2 + 20, H / 2 + 20, colour(0, 255, 255));
    ASK(.op = DDT_KEY, .a = 0, .key = key, .flags = DDCKEY_DESTOVERLAY);
    if (!create(6, DDSCAPS_OVERLAY | DDSCAPS_FLIP, 160, 120, "YUY2") || !create(7, DDSCAPS_OVERLAY | DDSCAPS_FLIP, 160, 120, "YUY2"))
        return;
    paint(6, "YUY2", RED, GREEN, BLUE, WHITE);
    paint(7, "YUY2", YELLOW, BLUE, RED, GREEN);
    over(6, (RECTL){ 0, 0, W, H }, whole, DDOVER_SHOW | DDOVER_KEYDEST);
    look("key");
    check(DONE(.op = DDT_FLIP, .a = 6, .b = 7), "Flip of the overlay");
    look("flip");
    over(7, (RECTL){ 0, 0, W / 4, H / 4 }, whole, DDOVER_SHOW);     /* it is 7 that is shown */
    look("corner");
    /* there and back, the other way: 7 stays the one that is shown, its address changes */
    check(DONE(.op = DDT_FLIP, .a = 7, .b = 6, .key = 1), "Flip that exchanges addresses");
    over(7, (RECTL){ 0, 0, W / 4, H / 4 }, whole, DDOVER_SHOW);
    check(DONE(.op = DDT_FLIP, .a = 7, .b = 6, .key = 1), "Flip that exchanges addresses");
    check(ASK(.op = DDT_POSITION, .a = 7, .b = 0, .to = { W * 3 / 4, H * 3 / 4, 0, 0 }) == DD_OK, "SetOverlayPosition");
    look("moved");
    over(7, (RECTL){ W / 4, H / 4, W * 3 / 4, H * 3 / 4 }, (RECTL){ 80, 60, 160, 120 }, DDOVER_SHOW);
    look("part");
    if (create(8, DDSCAPS_OVERLAY, 160, 120, "UYVY"))
        check(ASK(.op = DDT_OVERLAY, .a = 8, .b = 0, .to = { 0, 0, 160, 120 }, .from = whole, .flags = DDOVER_SHOW) == DDERR_OUTOFCAPS,
              "a second overlay");
    over(7, whole, whole, DDOVER_HIDE);
    look("hidden");
    ASK(.op = DDT_DESTROY, .a = 6);
    ASK(.op = DDT_DESTROY, .a = 7);
    for (int i = 0; i < 3; i++) {
        if (!create(9 + i, DDSCAPS_OVERLAY, 720, 480, codes[i]))    /* a DVD's picture, smaller */
            continue;
        paint(9 + i, codes[i], RED, GREEN, BLUE, WHITE);
        over(9 + i, (RECTL){ W / 4, H / 4, W * 3 / 4, H * 3 / 4 }, (RECTL){ 0, 0, 720, 480 }, DDOVER_SHOW);
        look(codes[i]);
        ASK(.op = DDT_DESTROY, .a = 9 + (DWORD)i);                  /* shown until now */
    }
    look("released");
}

static void messages(int ms)
{
    MSG m;
    for (DWORD from = GetTickCount(); GetTickCount() - from < (DWORD)ms; Sleep(10))
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE))
            DispatchMessageA(&m);
}

/* the whole screen is this program's */
static HWND open_window(void)
{
    HWND wnd;
    W = GetSystemMetrics(SM_CXSCREEN);
    H = GetSystemMetrics(SM_CYSCREEN);
    SetCursorPos(W - 1, H - 1);
    wnd = CreateWindowExA(WS_EX_TOPMOST, "XPDD", "XPDD", WS_POPUP | WS_VISIBLE, 0, 0, W, H, NULL, NULL, GetModuleHandle(NULL), NULL);
    messages(300);
    ShowCursor(FALSE);
    sdc = CreateDCA("DISPLAY", NULL, NULL, NULL);     /* ReactOS may give a window one of the old mode */
    bpp = GetDeviceCaps(sdc, BITSPIXEL);
    return wnd;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA wc = { .lpfnWndProc = DefWindowProcA, .hInstance = inst, .lpszClassName = "XPDD" };
    DEVMODEA d = { .dmSize = sizeof d, .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL, .dmPelsWidth = 800, .dmPelsHeight = 600 };
    int count = 3000;
    HWND wnd;
    char *p;

    if ((p = strstr(cmd, "/N")))
        count = atoi(p + 2);
    if ((p = strstr(cmd, "/S")))
        seed = (unsigned)atoi(p + 2);
    f = fopen("C:\\XPDD.LOG", "w");
    RegisterClassA(&wc);
    wnd = open_window();
    if (start()) {
        drawing(count);
        flips();
        video();
        stop();
    }
    DeleteDC(sdc);
    DestroyWindow(wnd);
    d.dmBitsPerPel = bpp == 16 ? 32 : 16;
    if (!bad && ChangeDisplaySettingsA(&d, 0) == DISP_CHANGE_SUCCESSFUL) {  /* and in another mode */
        wnd = open_window();
        check(W == 800 && bpp == (int)d.dmBitsPerPel, "the other mode");
        if (start()) {
            drawing(count / 4);
            flips();
            stop();
        }
        DeleteDC(sdc);
        DestroyWindow(wnd);
        ChangeDisplaySettingsA(NULL, 0);
    }
    say("%s, %d failures", bad ? "FAIL" : "PASS", bad);
    return bad;
}
