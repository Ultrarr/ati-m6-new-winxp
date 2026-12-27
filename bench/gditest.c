/* GDITEST.EXE - GDI on the screen: right, and how fast.
 *
 * First the same random fills, patterns, copies and texts go to the screen
 * and to a bitmap in memory, which GDI draws with the CPU, and both are
 * compared. Then it times typical operations and prints the CRC of each
 * picture, so that two drivers can be compared. In the desktop's own mode
 * or, with /B n, in 640x480 at n bits a pixel.
 * Log: C:\GDITEST.LOG and port E9.
 *   /N n   operations to compare (4000)     /S n   first seed (1)
 *   /E n   operations between two comparisons (8)
 *   /M     compare a bitmap of the display (CreateCompatibleBitmap) instead,
 *          each time shown on the screen
 *   /D     DirectDraw fills a surface of its own between the operations
 *   /L     only compare long lines through a small clip
 *   /T n   ms for each timed scene (400; 0: none)
 *     /O n   the first scene (0)
 * Exit code: the number of failures.
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <ddraw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 512, H = 384 };

static FILE *f;
static int bad, bpp, every = 8;
static HDC sdc, mdc, tdc, work;      /* work: what is compared, the screen or a bitmap */
static BYTE *model, *shot;
static LONG row;
static HBITMAP picture;
static HFONT font;

static void say(const char *fmt, ...)
{
    char b[300], line[340];
    va_list a;
    va_start(a, fmt);
    wvsprintfA(b, fmt, a);
    va_end(a);
    sprintf(line, "GDITEST: %s\r\n", b);
    fputs(line, f);
    fflush(f);
    if (GetVersion() & 0x80000000)          /* Windows 9x lets programs use ports */
        for (const char *p = line; *p; p++)
            if (*p != '\r')
                __asm__ volatile("outb %0, $0xE9" : : "a"(*p));
    if (!(GetVersion() & 0x80000000))
        OutputDebugStringA(line);
}

static unsigned seed = 1;
static int rnd(int n)
{
    seed = seed * 1103515245 + 12345;
    return (int)((seed >> 16 & 0x7FFF) * (unsigned)n >> 15);
}

/* a bitmap in memory laid out as the screen */
static HDC memory(HBITMAP *bm, BYTE **bits)
{
    struct { BITMAPINFOHEADER h; DWORD c[256]; } i = { .h = { sizeof i.h, W, -H, 1, (WORD)bpp, BI_RGB } };
    HDC dc = CreateCompatibleDC(sdc);
    if (bpp == 16) {
        i.h.biCompression = BI_BITFIELDS;
        i.c[0] = 0xF800; i.c[1] = 0x7E0; i.c[2] = 0x1F;
    } else if (bpp == 8)
        GetSystemPaletteEntries(sdc, 0, 256, (PALETTEENTRY *)i.c);
    if (bpp == 8)
        for (int k = 0; k < 256; k++)
            i.c[k] = (i.c[k] & 0xFF00) | (i.c[k] >> 16 & 0xFF) | (i.c[k] & 0xFF) << 16;
    *bm = CreateDIBSection(dc, (BITMAPINFO *)&i, DIB_RGB_COLORS, (void **)bits, NULL, 0);
    SelectObject(dc, *bm);
    return dc;
}

static void setup(HDC dc)
{
    SelectObject(dc, font);
    SetBkColor(dc, 0xFFFFFF);
    SetTextColor(dc, 0);
    SetBkMode(dc, OPAQUE);
}

/* 20 colours that a palette always has, so that 8 bpp compares */
static COLORREF color(void)
{
    static const COLORREF c[] = { 0, 0x80, 0x8000, 0x8080, 0x800000, 0x800080, 0x808000, 0xC0C0C0,
                                  0x808080, 0xFF, 0xFF00, 0xFFFF, 0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF };
    return bpp == 8 || rnd(2) ? c[rnd(16)] : RGB(rnd(256), rnd(256), rnd(256));
}

static BOOL same(int n, const char *what)
{
    DWORD mask = bpp == 32 ? 0xFFFFFF : 0xFFFFFFFF;
    if (work != sdc)
        BitBlt(sdc, 0, 0, W, H, work, 0, 0, SRCCOPY);
    BitBlt(tdc, 0, 0, W, H, sdc, 0, 0, SRCCOPY);
    GdiFlush();
    for (int y = 0; y < H; y++) {
        const DWORD *a = (const DWORD *)(shot + y * row), *b = (const DWORD *)(model + y * row);
        for (int x = 0; x < row / 4; x++)
            if ((a[x] ^ b[x]) & mask) {
                say("FAIL after operation %d, %s: near pixel %d,%d is %lx, want %lx", n, (LPSTR)what,
                    x * 32 / bpp, y, a[x], b[x]);
                bad++;
                return FALSE;
            }
    }
    return TRUE;
}

/* the raster operations of a brush and the screen, and of a source and it */
static const DWORD pat_rops[16] = {
    0x00000042, 0x000500A9, 0x000A0329, 0x000F0001, 0x00500325, 0x00550009, 0x005A0049, 0x005F00E9,
    0x00A000C9, 0x00A50065, 0x00AA0029, 0x00AF0229, 0x00F00021, 0x00F50225, 0x00FA0089, 0x00FF0062,
};
static const DWORD src_rops[16] = {
    0x00000042, 0x001100A6, 0x00220326, 0x00330008, 0x00440328, 0x00550009, 0x00660046, 0x007700E6,
    0x008800C6, 0x00990066, 0x00AA0029, 0x00BB0226, 0x00CC0020, 0x00DD0228, 0x00EE0086, 0x00FF0062,
};

/* ------------------------------------------------ DirectDraw in between */

static LPDIRECTDRAWSURFACE between;

static BOOL open_between(void)
{
    LPDIRECTDRAW dd;
    DDSURFACEDESC d = { .dwSize = sizeof d, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT, .dwWidth = 64, .dwHeight = 64 };
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;
    return !DirectDrawCreate(NULL, &dd, NULL) && !IDirectDraw_SetCooperativeLevel(dd, NULL, DDSCL_NORMAL) &&
           !IDirectDraw_CreateSurface(dd, &d, &between, NULL);
}

/* a fill, and before each comparison a look at it */
static BOOL draw_between(int n)
{
    DDBLTFX fx = { .dwSize = sizeof fx, .dwFillColor = (DWORD)n & 0xFF };
    DDSURFACEDESC d = { .dwSize = sizeof d };
    BYTE first, last;

    if (IDirectDrawSurface_Blt(between, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx))
        return FALSE;
    if (n % every)
        return TRUE;
    if (IDirectDrawSurface_Lock(between, NULL, &d, DDLOCK_WAIT, NULL))
        return FALSE;
    first = *(BYTE *)d.lpSurface;
    last = ((BYTE *)d.lpSurface)[63 * d.lPitch + 63 * bpp / 8];
    IDirectDrawSurface_Unlock(between, NULL);
    return first == (BYTE)n && last == (BYTE)n;
}

static HBRUSH brush(char *what)
{
    int kind = rnd(4);
    if (kind == 1) {                        /* a hatch */
        strcpy(what, "hatched brush");
        return CreateHatchBrush(rnd(6), color());
    }
    if (kind == 2) {                        /* two colours */
        WORD bits[8];
        for (int i = 0; i < 8; i++)
            bits[i] = (WORD)rnd(256);
        HBITMAP b = CreateBitmap(8, 8, 1, 1, bits);
        HBRUSH r = CreatePatternBrush(b);
        DeleteObject(b);
        strcpy(what, "pattern brush");
        return r;
    }
    if (kind == 3) {                        /* many colours */
        HBITMAP b = CreateCompatibleBitmap(sdc, 8, 8);
        HDC dc = CreateCompatibleDC(sdc);
        HGDIOBJ old = SelectObject(dc, b);
        for (int i = 0; i < 64; i++)
            SetPixel(dc, i & 7, i >> 3, color());
        SelectObject(dc, old);
        DeleteDC(dc);
        HBRUSH r = CreatePatternBrush(b);
        DeleteObject(b);
        strcpy(what, "bitmap brush");
        return r;
    }
    strcpy(what, "plain brush");
    return CreateSolidBrush(color());
}

/* GDI is that of ReactOS: its lines in memory do not know SetROP2, and take
 * another pixel half way between two than the systems of Microsoft */
static BOOL reactos;

/* the 16 ways to mix a pen with the screen, against the arithmetic */
static void pens(void)
{
    static const COLORREF c[4] = { 0, 0xFFFFFF, 0xFF00FF, 0x00FF00 };

    for (int k = R2_BLACK; k <= R2_WHITE; k++)
        for (int i = 0; i < 16; i++) {
            COLORREF pen = c[i & 3], under = c[i >> 2], want = 0, got, slow;
            HPEN p = CreatePen(PS_SOLID, 1, pen);
            for (int bit = 0; bit < 24; bit++)
                want |= (COLORREF)(k - 1) >> ((pen >> bit & 1) * 2 + (under >> bit & 1)) << bit & 1u << bit;
            for (int j = 0; j < 2; j++) {
                HDC dc = j ? mdc : sdc;
                HGDIOBJ old = SelectObject(dc, p);
                SetPixel(dc, 5, 5, under);
                SetROP2(dc, k);
                MoveToEx(dc, 4, 5, NULL);
                LineTo(dc, 7, 5);
                SetROP2(dc, R2_COPYPEN);
                SelectObject(dc, old);
            }
            DeleteObject(p);
            GdiFlush();
            got = GetPixel(sdc, 5, 5);
            slow = GetPixel(mdc, 5, 5);
            if (slow != want)
                reactos = TRUE;
            if (got != want) {
                say("FAIL pen %lx, raster operation %d, on %lx: %lx, want %lx", pen, k, under, got, want);
                bad++;
                return;
            }
        }
    say("16 raster operations of pens right%s", reactos ? ", but not in memory" : "");
}

/* does a line go through the middle between two pixels? */
static BOOL half_way(int dx, int dy)
{
    int a = max(abs(dx), abs(dy)), b = min(abs(dx), abs(dy)), t, major = a;
    while (b) {
        t = a % b;
        a = b;
        b = t;
    }
    return a && !(major / a % 2);
}

/* Odd major lengths avoid half-pixel ties on ReactOS. The lines cross
 * the clip in both directions and have both endpoints outside it. */
static void clipped_lines(void)
{
    HDC dcs[2] = { work, mdc };
    const int cx = W / 2, cy = H / 2;
    for (int i = 0; i < 2; i++) {
        HDC dc = dcs[i];
        HGDIOBJ old = SelectObject(dc, GetStockObject(BLACK_BRUSH));
        PatBlt(dc, 0, 0, W, H, PATCOPY);
        SelectObject(dc, old);
        old = SelectObject(dc, GetStockObject(WHITE_PEN));
        IntersectClipRect(dc, cx - 43, cy - 31, cx + 44, cy + 32);
        for (int j = 0; j < 8; j++) {
            int u = j & 1 ? 307 : 2651, v = j & 1 ? 2651 : 917;
            int sx = j & 2 ? -1 : 1, sy = j & 4 ? -1 : 1;
            MoveToEx(dc, cx - sx * u, cy - sy * v + j - 4, NULL);
            LineTo(dc, cx + sx * (u + 1), cy + sy * (v + 1) + j - 4);
        }
        SelectClipRgn(dc, NULL);
        SelectObject(dc, old);
    }
    if (same(8, "clipped lines")) {
        int n = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                n += model[y * row + x * (bpp / 8)] != 0;
        if (n == 561)                    /* distinct pixels of the eight clipped lines */
            say("clipped lines: %d lit pixels", n);
        else {
            say("FAIL clipped lines: %d lit pixels, want 561", n);
            bad++;
        }
    }
}

static void compare(int count)
{
    char what[100] = "start";
    HDC dcs[2] = { work, mdc };
    /* win98rw says where the pixels are */
    int (WINAPI *in_video)(HBITMAP) = (void *)GetProcAddress(GetModuleHandleA("GDI32"), "W98RW_GdiInVideo");
    int there = 0;
    for (int i = 0; i < 2; i++)
        BitBlt(dcs[i], 0, 0, W, H, 0, 0, 0, WHITENESS);
    for (int n = 1; n <= count; n++) {
        int op = rnd(9), big = !rnd(4);
        int w = 1 + rnd(big ? W - 1 : 60), h = 1 + rnd(big ? H - 1 : 40);
        int x = rnd(W - w + 1), y = rnd(H - h + 1), u = rnd(W - w + 1), v = rnd(H - h + 1), k;

        if (op < 3) {                       /* most fills are plain copies of the brush */
            HBRUSH b = brush(what);
            k = rnd(2) ? 12 : rnd(16);
            sprintf(what + strlen(what), ", rop %lx, %d,%d %dx%d", pat_rops[k] >> 16, x, y, w, h);
            for (int i = 0; i < 2; i++) {
                HGDIOBJ old = SelectObject(dcs[i], b);
                PatBlt(dcs[i], x, y, w, h, pat_rops[k]);
                SelectObject(dcs[i], old);
            }
            DeleteObject(b);
        } else if (op < 6) {
            k = rnd(3) ? 12 : rnd(16);
            sprintf(what, "copy, rop %lx, %d,%d to %d,%d %dx%d", src_rops[k] >> 16, u, v, x, y, w, h);
            for (int i = 0; i < 2; i++)
                BitBlt(dcs[i], x, y, w, h, dcs[i], u, v, src_rops[k]);
        } else if (op == 6) {
            COLORREF t = color(), b = color();
            sprintf(what, "text at %d,%d", x, y);
            for (int i = 0; i < 2; i++) {
                RECT r = { x, y, x + w, y + h };
                SetTextColor(dcs[i], t);
                SetBkColor(dcs[i], b);
                ExtTextOutA(dcs[i], x, y, ETO_CLIPPED | (n & 1 ? ETO_OPAQUE : 0), &r, "Brown fox 0123", 14, NULL);
                setup(dcs[i]);
            }
        } else if (op == 7) {
            char kind[40];
            HBRUSH b = brush(kind);
            HPEN p = CreatePen(PS_SOLID, 1, color());
            int hollow = !rnd(3), bare = !rnd(3);
            sprintf(what, "rectangle%s%s, %s, %d,%d %dx%d", hollow ? ", hollow" : "", bare ? ", no pen" : "", kind, x, y, w, h);
            k = rnd(2) ? R2_COPYPEN : 1 + rnd(16);
            if (work != sdc && (w < 2 || h < 2))    /* GDI32 and the DIB engine of win98rw differ in NOT and the like */
                k = R2_COPYPEN;
            if (reactos)
                k = R2_COPYPEN;
            for (int i = 0; i < 2; i++) {
                HGDIOBJ old = SelectObject(dcs[i], hollow ? GetStockObject(HOLLOW_BRUSH) : b);
                HGDIOBJ pen = SelectObject(dcs[i], bare ? GetStockObject(NULL_PEN) : p);
                SetROP2(dcs[i], k);
                Rectangle(dcs[i], x, y, x + w, y + h);
                SetROP2(dcs[i], R2_COPYPEN);
                SelectObject(dcs[i], pen);
                SelectObject(dcs[i], old);
            }
            DeleteObject(p);
            DeleteObject(b);
        } else {
            HPEN p = CreatePen(PS_SOLID, 1, color());
            while (reactos && n % 4 != 1 && n % 4 != 2 && half_way(u - x, v - y))
                u = (u + 1) % W;
            sprintf(what, "line from %d,%d to %d,%d", x, y, n % 4 == 2 ? x : u, n % 4 == 1 ? y : v);
            for (int i = 0; i < 2; i++) {
                HGDIOBJ old = SelectObject(dcs[i], p);
                MoveToEx(dcs[i], x, y, NULL);
                LineTo(dcs[i], n % 4 == 2 ? x : u, n % 4 == 1 ? y : v);
                SelectObject(dcs[i], old);
            }
            DeleteObject(p);
        }
        if (work != sdc && in_video && in_video(GetCurrentObject(work, OBJ_BITMAP)) == 1)
            there++;
        if (between && !draw_between(n)) {
            say("FAIL after operation %d: DirectDraw's surface", n);
            bad++;
            return;
        }
        if ((n % every == 0 || n == count) && !same(n, what))
            return;
    }
    say("%d operations equal to memory", count);
    if (work != sdc && in_video)
        say("the bitmap was in video memory for %d of them", there);
}

/* ------------------------------------------------------------- times */

static DWORD crc(const BYTE *p, int n)
{
    DWORD c = ~0u;
    for (int i = 0; i < n; i++) {
        c ^= bpp == 32 && i % 4 == 3 ? 0 : p[i];
        for (int j = 0; j < 8; j++)
            c = c >> 1 ^ (c & 1 ? 0xEDB88320 : 0);
    }
    return ~c;
}

static HBRUSH plain[2], gray;
static int step;

static void fill(int w, int h)
{
    RECT r = { step * 37 % (W - w), step * 23 % (H - h), 0, 0 };
    r.right = r.left + w;
    r.bottom = r.top + h;
    FillRect(sdc, &r, plain[step & 1]);
}
static void fill_10(void) { fill(10, 10); }
static void fill_50(void) { fill(50, 50); }
static void fill_300(void) { fill(300, 300); }
static void pattern(void)
{
    RECT r = { step * 37 % (W - 100), step * 23 % (H - 100), 0, 0 };
    r.right = r.left + 100;
    r.bottom = r.top + 100;
    FillRect(sdc, &r, gray);
}
static void invert(void) { PatBlt(sdc, step * 37 % (W - 100), step * 23 % (H - 100), 100, 100, DSTINVERT); }
static void scroll(void) { BitBlt(sdc, 0, 0, W, H - 16, sdc, 0, 16, SRCCOPY); }
static void move(void) { BitBlt(sdc, 8 + step % 16, 8, 200, 150, sdc, 8 + (step + 15) % 16, 8, SRCCOPY); }
static void text(void) { TextOutA(sdc, 8, step * 16 % (H - 16), "The quick brown fox jumps over the lazy dog", 43); }
static void from_memory(void) { BitBlt(sdc, step * 37 % (W - 100), step * 23 % (H - 100), 100, 100, mdc, 0, 0, SRCCOPY); }
static void to_memory(void) { BitBlt(tdc, 0, 0, 100, 100, sdc, step * 37 % (W - 100), step * 23 % (H - 100), SRCCOPY); }
static HDC bdc;                         /* a bitmap of the display's own, where the driver wants it */
static void from_bitmap(void) { BitBlt(sdc, step * 37 % (W - 100), step * 23 % (H - 100), 100, 100, bdc, 0, 0, SRCCOPY); }
static void rectangle(void)
{
    int x = step * 37 % (W - 100), y = step * 23 % (H - 60);
    SelectObject(sdc, plain[step & 1]);
    Rectangle(sdc, x, y, x + 100, y + 60);
}
static void lines(void) { MoveToEx(sdc, step * 37 % W, 0, NULL); LineTo(sdc, W - step * 23 % W, H); }

static const struct { const char *name; void (*draw)(void); } scenes[] = {
    { "fill_10x10", fill_10 }, { "fill_50x50", fill_50 }, { "fill_300x300", fill_300 },
    { "pattern_100x100", pattern }, { "invert_100x100", invert }, { "scroll_512x368", scroll },
    { "move_200x150", move }, { "text_43_chars", text }, { "from_memory_100x100", from_memory },
    { "to_memory_100x100", to_memory }, { "line", lines },
    { "bitmap_100x100", from_bitmap }, { "rectangle_100x60", rectangle },
};

static void times(DWORD ms, int from)
{
    LARGE_INTEGER hz, a, b;
    WORD bits[8] = { 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA };
    HBITMAP bm = CreateBitmap(8, 8, 1, 1, bits);
    gray = CreatePatternBrush(bm);
    plain[0] = CreateSolidBrush(0x800000);
    plain[1] = CreateSolidBrush(0xC0C0C0);
    bdc = CreateCompatibleDC(sdc);
    SelectObject(bdc, CreateCompatibleBitmap(sdc, 100, 100));
    PatBlt(bdc, 0, 0, 100, 100, BLACKNESS);
    QueryPerformanceFrequency(&hz);
    for (int i = from; i < (int)(sizeof scenes / sizeof scenes[0]); i++) {
        DWORD c, n = 0;
        PatBlt(sdc, 0, 0, W, H, WHITENESS);
        for (int y = 0; y < H; y += 16)
            TextOutA(sdc, y, y, "Scroll and move this", 20);
        for (step = 0; step < 100; step++)          /* the same picture for every driver */
            scenes[i].draw();
        BitBlt(tdc, 0, 0, W, H, sdc, 0, 0, SRCCOPY);
        GdiFlush();
        c = crc(shot, H * row);
        QueryPerformanceCounter(&a);
        do {
            for (int k = 0; k < 5; k++, step++, n++)
                scenes[i].draw();
            GdiFlush();
            GetPixel(sdc, 0, 0);                    /* waits for the engine */
            QueryPerformanceCounter(&b);
        } while ((b.QuadPart - a.QuadPart) * 1000 < (LONGLONG)ms * hz.QuadPart);
        say("%-20s %7lu a second, crc %08lx", (LPSTR)scenes[i].name,
            (DWORD)(n * hz.QuadPart / (b.QuadPart - a.QuadPart)), c);
    }
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    int count = 4000, ms = 400, from = 0, want = 0;
    char *p;
    HBITMAP keep;
    if ((p = strstr(cmd, "/N")))
        count = atoi(p + 2);
    if ((p = strstr(cmd, "/S")))
        seed = (unsigned)atoi(p + 2);
    if ((p = strstr(cmd, "/E")))
        every = max(1, atoi(p + 2));
    if ((p = strstr(cmd, "/T")))
        ms = atoi(p + 2);
    if ((p = strstr(cmd, "/O")))
        from = atoi(p + 2);
    if ((p = strstr(cmd, "/B")))
        want = atoi(p + 2);
    f = fopen("C:\\GDITEST.LOG", "wb");
    if (!f)
        f = fopen("NUL", "wb");             /* a system on a CD */
    if (!f)
        return 255;

    if (want) {
        DEVMODEA d = { .dmSize = sizeof d, .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL };
        d.dmPelsWidth = 640;
        d.dmPelsHeight = 480;
        d.dmBitsPerPel = (DWORD)want;
        LONG r = ChangeDisplaySettingsA(&d, 0);
        if (r != DISP_CHANGE_SUCCESSFUL) {
            say("FAIL no such mode: %ld", r);
            return 1;
        }
    }

    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = inst;
    wc.lpszClassName = "GDITEST";
    RegisterClassA(&wc);
    HWND wnd = CreateWindowExA(WS_EX_TOPMOST, "GDITEST", "GDITEST", WS_POPUP | WS_VISIBLE, 0, 0, W, H, NULL, NULL, inst, NULL);
    MSG m;
    SetCursorPos(GetSystemMetrics(SM_CXSCREEN) - 1, GetSystemMetrics(SM_CYSCREEN) - 1);
    UpdateWindow(wnd);
    for (DWORD t = GetTickCount(); GetTickCount() - t < 500; Sleep(10))
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE))
            DispatchMessageA(&m);

    sdc = GetDC(wnd);
    bpp = GetDeviceCaps(sdc, BITSPIXEL);
    row = (W * bpp / 8 + 3) & ~3;
    say("%dx%d, %d bpp", GetDeviceCaps(sdc, HORZRES), GetDeviceCaps(sdc, VERTRES), bpp);
    font = GetStockObject(SYSTEM_FONT);
    mdc = memory(&picture, &model);
    tdc = memory(&keep, &shot);
    if (!model || !shot) {
        say("FAIL no bitmap");
        return 255;
    }
    setup(sdc);
    setup(mdc);
    work = sdc;
    if (strstr(cmd, "/M")) {
        work = CreateCompatibleDC(sdc);
        SelectObject(work, CreateCompatibleBitmap(sdc, W, H));
        setup(work);
    }
    if (strstr(cmd, "/D") && !open_between()) {
        say("FAIL no DirectDraw surface");
        return 255;
    }
    if (strstr(cmd, "/L")) {
        clipped_lines();
        count = ms = 0;
    }
    if (count && bpp > 8)
        pens();
    if (count)
        compare(count);
    if (ms)
        times((DWORD)ms, from);
    SetCursorPos(GetSystemMetrics(SM_CXSCREEN) / 2, GetSystemMetrics(SM_CYSCREEN) / 2);    /* DDTEST looks at the corner */
    say("%s, %d failures", (LPSTR)(bad ? "FAIL" : "PASS"), bad);
    return bad;
}
