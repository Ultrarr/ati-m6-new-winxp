/* XPTEST.EXE - what GDITEST leaves out and the driver for Windows XP has:
 * bitmaps with one bit for each pixel, clip regions of many parts, bitmaps
 * of other formats, text, other modes, pointers. GDI draws the same in
 * memory. The last line, also in C:\XPTEST.LOG, says PASS or FAIL.
 *
 *   XPTEST [/S SEED] [/N COUNT]
 *
 * For each pointer it writes "LOOK name" and waits 3 seconds; its hot spot is
 * at 100,100 on the colour 204060h (ci/xptest.py looks at a picture of the screen).
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int test_text(int (*rnd)(int), int strings);

#define W 640
#define H 480

static HDC sdc, mdc, tdc;
static BYTE *model, *shot;
static int bad, bpp, row;
static FILE *f;                         /* C:\XPTEST.LOG; not on a system on a CD */

static void say(const char *fmt, ...)
{
    char b[300];
    int n = sprintf(b, "XPTEST: ");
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

static unsigned seed = 1;
static int rnd(int n)
{
    seed = seed * 1103515245 + 12345;
    return (int)((seed >> 16 & 0x7FFF) * (unsigned)n >> 15);
}

static HDC memory(int w, int h, int bits, BYTE **pixels, HBITMAP *bm)
{
    struct { BITMAPINFOHEADER h; DWORD c[256]; } i = { .h = { sizeof i.h, w, -h, 1, (WORD)bits, BI_RGB } };
    HDC dc = CreateCompatibleDC(sdc);
    if (bits == 16) {
        i.h.biCompression = BI_BITFIELDS;
        i.c[0] = 0xF800; i.c[1] = 0x7E0; i.c[2] = 0x1F;
    } else
        i.c[1] = 0xFFFFFF;
    *bm = CreateDIBSection(dc, (BITMAPINFO *)&i, DIB_RGB_COLORS, (void **)pixels, NULL, 0);
    SelectObject(dc, *bm);
    return dc;
}

static BOOL same(int n, const char *what)
{
    DWORD mask = bpp == 32 ? 0xFFFFFF : 0xFFFFFFFF;
    BitBlt(tdc, 0, 0, W, H, sdc, 0, 0, SRCCOPY);
    GdiFlush();
    for (int y = 0; y < H; y++) {
        const DWORD *a = (const DWORD *)(shot + y * row), *b = (const DWORD *)(model + y * row);
        for (int x = 0; x < row / 4; x++)
            if ((a[x] ^ b[x]) & mask) {
                say("FAIL after operation %d, %s: near pixel %d,%d is %lx, want %lx", n, what, x * 32 / bpp, y, a[x], b[x]);
                bad++;
                return FALSE;
            }
    }
    return TRUE;
}

static void pictures(int count)
{
    static const DWORD rops[] = { SRCCOPY, SRCCOPY, SRCCOPY, SRCAND, SRCPAINT, SRCINVERT, NOTSRCCOPY, MERGECOPY, 0x00B8074A };
    static const int depths[] = { 1, 16, 24, 32 };
    HDC dcs[2] = { sdc, mdc }, from[5];
    HBITMAP bm[5];
    BYTE *bits;
    int regions = 0;

    for (int i = 0; i < 4; i++) {
        from[i] = memory(200, 150, depths[i], &bits, &bm[i]);
        GdiFlush();
        for (int k = 0; k < (200 * depths[i] + 31) / 32 * 4 * 150; k++)
            bits[k] = (BYTE)rnd(256);
    }
    from[4] = CreateCompatibleDC(sdc);  /* not a DIB: GDI's own order of bits and colours */
    bm[4] = CreateBitmap(200, 150, 1, 1, NULL);
    SelectObject(from[4], bm[4]);
    BitBlt(from[4], 0, 0, 200, 150, from[0], 0, 0, SRCCOPY);
    for (int n = 1; n <= count; n++) {
        int k = rnd(5), w = 1 + rnd(rnd(2) ? 199 : 40), h = 1 + rnd(rnd(2) ? 149 : 30), u = rnd(200 - w + 1), v = rnd(150 - h + 1);
        int x = rnd(W + 60) - 60, y = rnd(H + 40) - 40;
        COLORREF fore = RGB(rnd(256), rnd(256), rnd(256)), back = RGB(rnd(256), rnd(256), rnd(256));
        DWORD rop = rops[rnd(sizeof rops / sizeof *rops)];
        HBRUSH b = CreateSolidBrush(RGB(rnd(256), rnd(256), rnd(256)));
        HRGN region = NULL;
        char what[120];

        if (n % 8 == 1) {
            x = 9 + rnd(W - 318);
            y = 7 + rnd(H - 214);
        }
        if (!rnd(3)) {                      /* many rectangles, also with holes */
            region = CreateEllipticRgn(rnd(W), rnd(H), rnd(W), rnd(H));
            for (int i = 0; i < 4; i++) {
                HRGN r = CreateRectRgn(rnd(W), rnd(H), rnd(W), rnd(H));
                CombineRgn(region, region, r, i & 1 ? RGN_XOR : RGN_OR);
                DeleteObject(r);
            }
            regions++;
        }
        sprintf(what, "bitmap %d, rop %lx, %d,%d to %d,%d %dx%d%s", k, rop >> 16, u, v, x, y, w, h, region ? ", region" : "");
        for (int i = 0; i < 2; i++) {
            HGDIOBJ old = SelectObject(dcs[i], b);
            SelectClipRgn(dcs[i], region);
            SetTextColor(dcs[i], fore);
            SetBkColor(dcs[i], back);
            if (n % 8 == 0)
                PatBlt(dcs[i], x, y, w * 2, h * 2, PATCOPY);
            else if (n % 8 == 1)            /* the screen onto itself through the region */
                BitBlt(dcs[i], x, y, 300, 200, dcs[i], x + (n / 8 % 3 - 1) * 9, y + (n / 24 % 3 - 1) * 7, SRCCOPY);
            else
                BitBlt(dcs[i], x, y, w, h, from[k], u, v, rop);
            SelectClipRgn(dcs[i], NULL);
            SelectObject(dcs[i], old);
        }
        DeleteObject(b);
        if (region)
            DeleteObject(region);
        if ((n % 8 == 7 || n == count) && !same(n, what))
            return;
    }
    say("%d bitmaps equal to memory, %d of them through regions", count, regions);
}

static void messages(int ms)
{
    MSG m;
    for (DWORD t = GetTickCount(); GetTickCount() - t < (DWORD)ms; Sleep(10))
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE))
            DispatchMessageA(&m);
}

static HWND window(int w, int h)
{
    HWND wnd = CreateWindowExA(WS_EX_TOPMOST, "XPTEST", "XPTEST", WS_POPUP | WS_VISIBLE, 0, 0, w, h, NULL, NULL,
                               GetModuleHandle(NULL), NULL);
    messages(300);
    return wnd;
}

static void modes(void)
{
    static const WORD list[][3] = { { 640, 480, 32 }, { 800, 600, 16 }, { 1024, 768, 32 }, { 640, 480, 16 }, { 1280, 1024, 16 } };
    int done = 0;

    for (int i = 0; i < (int)(sizeof list / sizeof *list); i++) {
        DEVMODEA d = { .dmSize = sizeof d, .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL };
        int w, h, b;
        HWND wnd;
        HDC dc;
        LONG r;
        d.dmPelsWidth = list[i][0];
        d.dmPelsHeight = list[i][1];
        d.dmBitsPerPel = list[i][2];
        r = ChangeDisplaySettingsA(&d, 0);
        dc = CreateDCA("DISPLAY", NULL, NULL, NULL);
        w = GetDeviceCaps(dc, HORZRES);
        h = GetDeviceCaps(dc, VERTRES);
        b = GetDeviceCaps(dc, BITSPIXEL);
        if (r != DISP_CHANGE_SUCCESSFUL || w != list[i][0] || h != list[i][1] || b != list[i][2]) {
            say("FAIL mode %dx%dx%d: result %ld, now %dx%dx%d", list[i][0], list[i][1], list[i][2], r, w, h, b);
            bad++;
            DeleteDC(dc);
        } else {
            /* a stripe that the engine draws and copies, read at both ends */
            HBRUSH red = CreateSolidBrush(0x0000FF);
            RECT all = { 0, 0, w, h }, end = { w - 40, h - 40, w, h };
            DeleteDC(dc);
            wnd = window(w, h);             /* the desktop paints itself when it likes */
            dc = GetDC(wnd);
            FillRect(dc, &all, GetStockObject(BLACK_BRUSH));
            FillRect(dc, &end, red);
            BitBlt(dc, 0, 0, 40, 40, dc, w - 40, h - 40, SRCCOPY);
            if (GetPixel(dc, w - 1, h - 1) != 0xFF || GetPixel(dc, 0, 0) != 0xFF || GetPixel(dc, 39, 39) != 0xFF ||
                GetPixel(dc, 40, 39) != 0 || GetPixel(dc, w - 41, h - 1) != 0) {
                say("FAIL mode %dx%dx%d: pixels %lx %lx %lx %lx %lx", w, h, b, GetPixel(dc, w - 1, h - 1), GetPixel(dc, 0, 0),
                    GetPixel(dc, 39, 39), GetPixel(dc, 40, 39), GetPixel(dc, w - 41, h - 1));
                bad++;
            } else
                done++;
            DeleteObject(red);
            ReleaseDC(wnd, dc);
            DestroyWindow(wnd);
        }
    }
    ChangeDisplaySettingsA(NULL, 0);
    say("%d other modes work", done);
}

/* 32 x 32, hot spot 4,4: the upper left quarter black (red), the upper right
 * white (green), the lower left inverts (blue, in the one with alpha half
 * clear), the lower right clear */
static void pointer(HWND wnd, const char *name, int kind)
{
    BYTE and[128], xor[128], *bits;
    ICONINFO info = { FALSE, 4, 4, NULL, NULL };
    HBITMAP color;
    HCURSOR c;
    HDC dc;

    for (int i = 0; i < 128; i++) {
        BOOL low = i >= 64, right = i % 4 >= 2;
        and[i] = low && (kind != 1 || right) ? 0xFF : 0;
        xor[i] = kind == 0 && low != right ? 0xFF : 0;
    }
    if (kind == 0)
        c = CreateCursor(GetModuleHandle(NULL), 4, 4, 32, 32, and, xor);
    else {
        dc = memory(32, 32, 32, &bits, &color);
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++)
                ((DWORD *)bits)[y * 32 + x] = (y < 16 ? x < 16 ? 0xFF0000 : 0x00FF00 : x < 16 ? 0x0000FF : 0) |
                                              (kind == 2 ? y < 16 ? 0xFF000000 : x < 16 ? 0x80000000 : 0 : 0);
        DeleteDC(dc);
        info.hbmMask = CreateBitmap(32, 32, 1, 1, and);
        info.hbmColor = color;
        c = CreateIconIndirect(&info);
    }
    if (!c) {
        say("FAIL no pointer %s: %lu", name, GetLastError());
        bad++;
        return;
    }
    SetClassLongA(wnd, GCL_HCURSOR, (LONG)c);
    SetCursorPos(120, 100);
    SetCursor(c);
    SetCursorPos(100, 100);
    messages(300);
    say("LOOK %s", name);
    Sleep(3000);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA wc = { .lpfnWndProc = DefWindowProcA, .hInstance = inst, .lpszClassName = "XPTEST",
                     .hbrBackground = CreateSolidBrush(RGB(0x20, 0x40, 0x60)) };
    int count = 4000, wrong;
    HBITMAP one, two;
    HWND wnd;
    RECT all = { 0, 0, W, H };
    char *p;

    if ((p = strstr(cmd, "/N")))
        count = atoi(p + 2);
    if ((p = strstr(cmd, "/S")))
        seed = (unsigned)atoi(p + 2);
    f = fopen("C:\\XPTEST.LOG", "w");
    RegisterClassA(&wc);
    SetCursorPos(GetSystemMetrics(SM_CXSCREEN) - 1, GetSystemMetrics(SM_CYSCREEN) - 1);
    wnd = window(W, H);
    sdc = GetDC(wnd);
    bpp = GetDeviceCaps(sdc, BITSPIXEL);
    row = (W * bpp / 8 + 3) & ~3;
    say("%dx%d, %d bpp", GetDeviceCaps(sdc, HORZRES), GetDeviceCaps(sdc, VERTRES), bpp);
    if (bpp != 16 && bpp != 32) {
        say("FAIL this needs 16 or 32 bits for a pixel");
        return 1;
    }
    mdc = memory(W, H, bpp, &model, &one);
    tdc = memory(W, H, bpp, &shot, &two);
    PatBlt(sdc, 0, 0, W, H, WHITENESS);
    PatBlt(mdc, 0, 0, W, H, WHITENESS);

    wrong = test_text(rnd, 1000);
    say("%s: %d of 1000 strings wrong", wrong ? "FAIL" : "text", wrong);
    bad += wrong;
    pictures(count);
    FillRect(sdc, &all, wc.hbrBackground);
    pointer(wnd, "mono", 0);
    pointer(wnd, "color", 1);
    if (bpp == 32)                      /* ReactOS knows alpha only here */
        pointer(wnd, "alpha", 2);
    modes();
    say("%s, %d failures", bad ? "FAIL" : "PASS", bad);
    return bad;
}
