/* DDTEST.EXE - checks the DirectDraw driver against a software model.
 *
 * Fills, copies (also overlapping, and to another size) and copies with a source colour key, at
 * random places in two video memory surfaces, are repeated in system memory
 * and compared; then flips of three pages, their order and rate. Log:
 * C:\DDTEST.LOG and port E9.
 *   /B 8|16|32  depth (16)    /N n   blits (3000)      /F n   flips (180)
 *   /T ms   time usual calls so long each, as sprites and dirty rectangles
 *           make them (0: not); two drivers can be compared
 * Exit code: the number of failures.
 * SPDX-License-Identifier: MIT */
#define INITGUID
#include <windows.h>
#include <ddraw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 640, H = 480, SW = 320, SH = 240, KEY = 0x25 };

static FILE *f;
static int bad, bpp = 16;
static int scales;              /* the driver can copy to another size */
static BYTE model[2][SH][SW * 4];
static LPDIRECTDRAWSURFACE s[2];

static void say(const char *fmt, ...)
{
    char b[300];
    va_list a;
    va_start(a, fmt);
    wvsprintfA(b, fmt, a);
    va_end(a);
    fprintf(f, "%s\r\n", b);
    fflush(f);
    if (GetVersion() & 0x80000000) {        /* Windows 9x lets programs use ports */
        for (const char *p = "DDTEST: "; *p; p++)
            __asm__ volatile("outb %0, $0xE9" : : "a"(*p));
        for (const char *p = b; *p; p++)
            __asm__ volatile("outb %0, $0xE9" : : "a"(*p));
        __asm__ volatile("outb %0, $0xE9" : : "a"((char)10));
    }
}

static int hr(HRESULT r, const char *what)
{
    if (r != DD_OK) {
        bad++;
        say("FAIL %s: %lx", what, (DWORD)r);
    }
    return r == DD_OK;
}

static unsigned seed = 1;
static int rnd(int n)
{
    seed = seed * 1103515245 + 12345;
    return (int)((seed >> 16 & 0x7FFF) * (unsigned)n >> 15);
}

static DWORD get(const BYTE *p) { return bpp == 8 ? *p : bpp == 16 ? *(const WORD *)p : *(const DWORD *)p; }
static void put(BYTE *p, DWORD c) { memcpy(p, &c, (size_t)(bpp / 8)); }

/* compares a surface with its model; 1: equal */
static int same(int i, const char *what, int n)
{
    int by = bpp / 8, ok = 1;
    DDSURFACEDESC d = { 0 };
    d.dwSize = sizeof d;
    if (!hr(IDirectDrawSurface_Lock(s[i], NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL), "Lock"))
        return 0;
    for (int y = 0; y < SH && ok; y++) {
        const BYTE *p = (BYTE *)d.lpSurface + y * d.lPitch;
        if (memcmp(p, model[i][y], (size_t)(SW * by))) {
            int x = 0;
            while (get(p + x * by) == get(model[i][y] + x * by))
                x++;
            say("FAIL %s %d: surface %d, pixel %d,%d is %lx, want %lx", what, n, i, x, y,
                get(p + x * by), get(model[i][y] + x * by));
            bad++;
            ok = 0;
        }
    }
    IDirectDrawSurface_Unlock(s[i], NULL);
    return ok;
}

/* the source pixels that may appear in each of n, from a source of sn */
struct span { int from, to; };
static void spans(struct span *s, int n, int sn)
{
    for (int i = 0; i < n; i++) {
        double at = (i + .5) * sn / n, off = .01 + i / 4000.;
        if (sn >= 24 * n)                   /* any pixel of those that fall on it */
            off = sn * .5 / n;
        s[i].from = max(0, (int)(at - off));
        s[i].to = min(sn - 1, (int)(at + off));
    }
}

/* After a copy to another size: each pixel must be the nearest one of the
 * source, give or take what 12 bits of fraction lose. The model takes over
 * what is there. */
static int stretched(int to, int from, const RECT *d, const RECT *r, int keyed)
{
    int by = bpp / 8, w = d->right - d->left, h = d->bottom - d->top, wrong = 0;
    int sw = r->right - r->left, sh = r->bottom - r->top;
    DDSURFACEDESC q = { 0 };
    q.dwSize = sizeof q;
    if (!hr(IDirectDrawSurface_Lock(s[to], NULL, &q, DDLOCK_WAIT | DDLOCK_READONLY, NULL), "Lock"))
        return 0;
    static struct span col[SW], line[SH];
    spans(col, w, sw);
    spans(line, h, sh);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            BYTE *m = model[to][d->top + y] + (d->left + x) * by;
            DWORD is = get((BYTE *)q.lpSurface + (d->top + y) * q.lPitch + (d->left + x) * by), was = get(m);
            int ok = 0;
            for (int v = line[y].from; v <= line[y].to && !ok; v++)
                for (int u = col[x].from; u <= col[x].to && !ok; u++) {
                    DWORD c = get(model[from][r->top + v] + (r->left + u) * by);
                    ok = is == (keyed && c == KEY ? was : c);
                }
            if (!ok && !wrong++)
                say("FAIL %dx%d to %dx%d%s: pixel %d,%d is %lx", sw, sh, w, h, keyed ? ", keyed" : "", x, y, is);
            put(m, is);
        }
    IDirectDrawSurface_Unlock(s[to], NULL);
    bad += wrong != 0;
    return !wrong;
}

static void blits(int count)
{
    int by = bpp / 8, done[5] = { 0 };
    static BYTE tmp[SH][SW * 4];

    for (int i = 0; i < 2; i++) {
        DDSURFACEDESC d = { 0 };
        d.dwSize = sizeof d;
        if (!hr(IDirectDrawSurface_Lock(s[i], NULL, &d, DDLOCK_WAIT, NULL), "Lock"))
            return;
        for (int y = 0; y < SH; y++) {
            for (int x = 0; x < SW; x++)
                put(model[i][y] + x * by, rnd(4) ? (DWORD)rnd(256) : KEY);
            memcpy((BYTE *)d.lpSurface + y * d.lPitch, model[i][y], (size_t)(SW * by));
        }
        IDirectDrawSurface_Unlock(s[i], NULL);
        same(i, "write", 0);
    }
    for (int n = 1; n <= count; n++) {
        int op = rnd(scales ? 5 : 4), to = rnd(2), from = op == 2 ? to : !to;    /* 0 fill, 1 copy, 2 within one, 3 keyed, 4 to another size */
        int w = 1 + rnd(rnd(3) ? 40 : SW - 1), h = 1 + rnd(rnd(3) ? 40 : SH - 1);
        int x = rnd(SW - w + 1), y = rnd(SH - h + 1), u = rnd(SW - w + 1), v = rnd(SH - h + 1);
        RECT rd = { x, y, x + w, y + h }, rs = { u, v, u + w, v + h };
        HRESULT r;

        if (op == 4) {
            int keyed = rnd(2);
            rs.right = u + 1 + rnd(SW - u);
            rs.bottom = v + 1 + rnd(SH - v);
            r = IDirectDrawSurface_Blt(s[to], &rd, s[from], &rs, DDBLT_WAIT | (keyed ? DDBLT_KEYSRC : 0), NULL);
            if (r == DD_OK && !stretched(to, from, &rd, &rs, keyed))
                return;
        }
        done[op]++;
        if (op == 4)
            ;
        else if (op == 0) {
            DDBLTFX fx = { 0 };
            fx.dwSize = sizeof fx;
            fx.dwFillColor = (DWORD)rnd(256) * (bpp == 8 ? 1 : bpp == 16 ? 0x101 : 0x10101);
            r = IDirectDrawSurface_Blt(s[to], &rd, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
            for (int j = 0; j < h; j++)
                for (int i = 0; i < w; i++)
                    put(model[to][y + j] + (x + i) * by, fx.dwFillColor);
        } else {
            r = IDirectDrawSurface_Blt(s[to], &rd, s[from], &rs, DDBLT_WAIT | (op == 3 ? DDBLT_KEYSRC : 0), NULL);
            for (int j = 0; j < h; j++)
                memcpy(tmp[j], model[from][v + j] + u * by, (size_t)(w * by));
            for (int j = 0; j < h; j++)
                for (int i = 0; i < w; i++)
                    if (op != 3 || get(tmp[j] + i * by) != KEY)
                        put(model[to][y + j] + (x + i) * by, get(tmp[j] + i * by));
        }
        if (r != DD_OK) {
            bad++;
            say("FAIL blit %d, kind %d: %lx", n, op, (DWORD)r);
            return;
        }
        if (n % 5 == 0) {                   /* GDI uses the same engine in between */
            HDC dc = GetDC(NULL);
            COLORREF c = n % 2 ? 0xFFFFFF : 0;
            PatBlt(dc, n % 600, 8, 20, 20, c ? WHITENESS : BLACKNESS);
            BitBlt(dc, n % 600, 40, 20, 20, dc, n % 600, 8, SRCCOPY);
            if (GetPixel(dc, n % 600 + 19, 59) != c) {
                bad++;
                say("FAIL GDI after blit %d", n);
            }
            ReleaseDC(NULL, dc);
        }
        if ((n % 8 == 0 || n == count) && (!same(0, "after blit", n) || !same(1, "after blit", n)))
            return;
    }
    say("blits equal to the model: %d fills, %d copies, %d in one surface, %d keyed, %d to another size",
        done[0], done[1], done[2], done[3], done[4]);
}

/* ---------------------------------------------------------------- speed */

static LPDIRECTDRAWSURFACE in_memory;
static int step;

static RECT place(int w, int h)
{
    const int x = step * 37 % (SW - w + 1), y = step * 23 % (SH - h + 1);
    const RECT r = { x, y, x + w, y + h };
    return r;
}
static HRESULT fill_of(int w, int h)
{
    DDBLTFX fx = { .dwSize = sizeof fx, .dwFillColor = (DWORD)(step & 0xFF) };
    RECT r = place(w, h);
    return IDirectDrawSurface_Blt(s[0], &r, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
}
static HRESULT copy_of(LPDIRECTDRAWSURFACE from, int w, int h, DWORD how)
{
    RECT r = place(w, h), t = { 8, 8, 8 + w, 8 + h };
    return IDirectDrawSurface_Blt(s[0], &r, from, &t, how | DDBLT_WAIT, NULL);
}
static HRESULT fast_of(int w, int h, DWORD how)
{
    RECT r = place(w, h), t = { 8, 8, 8 + w, 8 + h };
    return IDirectDrawSurface_BltFast(s[0], (DWORD)r.left, (DWORD)r.top, s[1], &t, how | DDBLTFAST_WAIT);
}
static HRESULT t_fill(void) { return fill_of(16, 16); }
static HRESULT t_fill_all(void) { return fill_of(SW, SH); }
static HRESULT t_copy(void) { return copy_of(s[1], 32, 32, 0); }
static HRESULT t_copy_keyed(void) { return copy_of(s[1], 32, 32, DDBLT_KEYSRC); }
static HRESULT t_fast(void) { return fast_of(32, 32, DDBLTFAST_NOCOLORKEY); }
static HRESULT t_fast_keyed(void) { return fast_of(32, 32, DDBLTFAST_SRCCOLORKEY); }
static HRESULT t_from_memory(void) { return copy_of(in_memory, 32, 32, 0); }
static HRESULT t_lock(void)
{
    DDSURFACEDESC d = { .dwSize = sizeof d };
    HRESULT r = IDirectDrawSurface_Lock(s[0], NULL, &d, DDLOCK_WAIT, NULL);
    return FAILED(r) ? r : IDirectDrawSurface_Unlock(s[0], NULL);
}
static HRESULT t_fill_lock(void)
{
    HRESULT r = fill_of(16, 16);
    return FAILED(r) ? r : t_lock();
}
static HRESULT t_status(void)
{
    HRESULT r = IDirectDrawSurface_GetBltStatus(s[0], DDGBS_ISBLTDONE);
    return r == DDERR_WASSTILLDRAWING ? DD_OK : r;
}

static void speed(LPDIRECTDRAW dd, DWORD ms)
{
    static const struct { const char *name; HRESULT (*call)(void); } t[] = {
        { "fill_16x16", t_fill }, { "fill_320x240", t_fill_all }, { "copy_32x32", t_copy }, { "copy_keyed", t_copy_keyed },
        { "bltfast_32x32", t_fast }, { "bltfast_keyed", t_fast_keyed }, { "from_memory", t_from_memory },
        { "lock_unlock", t_lock }, { "fill_lock", t_fill_lock }, { "blt_status", t_status },
    };
    DDSURFACEDESC d = { .dwSize = sizeof d, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT, .dwWidth = 64, .dwHeight = 64,
                        .ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY };

    if (!hr(IDirectDraw_CreateSurface(dd, &d, &in_memory, NULL), "CreateSurface in memory"))
        return;
    for (int i = 0; i < (int)(sizeof t / sizeof *t); i++) {
        DWORD n = 0, t0, now;
        HRESULT r = DD_OK;
        step = 0;
        t[i].call();
        for (t0 = GetTickCount(); GetTickCount() == t0; )
            ;
        for (t0 = GetTickCount(); (now = GetTickCount()) - t0 < ms && SUCCEEDED(r); )
            for (int k = 0; k < 16; k++, n++, step++)
                if (FAILED(r = t[i].call()))
                    break;
        if (hr(r, t[i].name))
            say("%-20s %7lu a second", (LPSTR)t[i].name, (DWORD)((double)n * 1000 / (now - t0)));
    }
    IDirectDrawSurface_Release(in_memory);
}

static void flips(LPDIRECTDRAWSURFACE front, int count, DWORD how)
{
    LPDIRECTDRAWSURFACE back;
    DDSCAPS c = { DDSCAPS_BACKBUFFER };
    if (!hr(IDirectDrawSurface_GetAttachedSurface(front, &c, &back), "GetAttachedSurface"))
        return;
    DDSURFACEDESC d = { 0 };
    DWORD t0 = 0;
    for (int n = 0; n < count + 10; n++) {
        DDBLTFX fx = { 0 };
        fx.dwSize = sizeof fx;
        fx.dwFillColor = (DWORD)(n & 0xFF);
        if (!hr(IDirectDrawSurface_Blt(back, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx), "fill of the back page") ||
            !hr(IDirectDrawSurface_Flip(front, NULL, DDFLIP_WAIT | how), "Flip"))
            return;
        if (n == 9)
            t0 = GetTickCount();
        if (n % 16)
            continue;
        d.dwSize = sizeof d;
        if (!hr(IDirectDrawSurface_Lock(front, NULL, &d, DDLOCK_WAIT, NULL), "Lock of the front page"))
            return;
        DWORD a = get(d.lpSurface), b = get((BYTE *)d.lpSurface + (H - 1) * d.lPitch + (W - 1) * bpp / 8);
        IDirectDrawSurface_Unlock(front, NULL);
        if (a != fx.dwFillColor || b != fx.dwFillColor) {
            bad++;
            say("FAIL flip %d: the front page has %lx and %lx, want %lx", n, a, b, fx.dwFillColor);
            return;
        }
    }
    DWORD ms = max(1, GetTickCount() - t0);
    say("%d flips%s in %lu ms: %lu.%lu a second", count, (LPSTR)(how ? " at once" : ""), ms, count * 1000 / ms, count * 10000 / ms % 10);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    int count = 3000, nflip = 180, ms = 0;
    char *p;
    if ((p = strstr(cmd, "/B")))
        bpp = atoi(p + 2);
    if ((p = strstr(cmd, "/N")))
        count = atoi(p + 2);
    if ((p = strstr(cmd, "/F")))
        nflip = atoi(p + 2);
    if ((p = strstr(cmd, "/T")))
        ms = atoi(p + 2);
    f = fopen("C:\\DDTEST.LOG", "wb");
    if (!f || (bpp != 8 && bpp != 16 && bpp != 32))
        return 255;

    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = inst;
    wc.lpszClassName = "DDTEST";
    RegisterClassA(&wc);
    HWND wnd = CreateWindowExA(WS_EX_TOPMOST, "DDTEST", "DDTEST", WS_POPUP | WS_VISIBLE, 0, 0, W, H, NULL, NULL, inst, NULL);

    LPDIRECTDRAW dd;
    LPDIRECTDRAWSURFACE front;
    DDSURFACEDESC d = { 0 };
    DDCAPS caps = { 0 };
    if (!hr(DirectDrawCreate(NULL, &dd, NULL), "DirectDrawCreate"))
        return bad;
    caps.dwSize = sizeof caps;
    hr(IDirectDraw_GetCaps(dd, &caps, NULL), "GetCaps");
    say("caps %lx, %lu KiB of video memory free", caps.dwCaps, caps.dwVidMemFree / 1024);
    scales = bpp != 8 && caps.dwCaps & DDCAPS_BLTSTRETCH;
    if (caps.dwCaps & DDCAPS_NOHARDWARE) {
        say("FAIL no hardware driver");
        return ++bad;
    }
    hr(IDirectDraw_SetCooperativeLevel(dd, wnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN), "SetCooperativeLevel");
    if (hr(IDirectDraw_SetDisplayMode(dd, W, H, (DWORD)bpp), "SetDisplayMode")) {
        d.dwSize = sizeof d;
        d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
        d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_VIDEOMEMORY;
        d.dwBackBufferCount = 2;
        if (hr(IDirectDraw_CreateSurface(dd, &d, &front, NULL), "CreateSurface of the pages")) {
            memset(&d, 0, sizeof d);
            d.dwSize = sizeof d;
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;
            d.dwWidth = SW;
            d.dwHeight = SH;
            DDCOLORKEY key = { KEY, KEY };
            if (hr(IDirectDraw_CreateSurface(dd, &d, &s[0], NULL), "CreateSurface") &&
                hr(IDirectDraw_CreateSurface(dd, &d, &s[1], NULL), "CreateSurface") &&
                hr(IDirectDrawSurface_SetColorKey(s[0], DDCKEY_SRCBLT, &key), "SetColorKey") &&
                hr(IDirectDrawSurface_SetColorKey(s[1], DDCKEY_SRCBLT, &key), "SetColorKey")) {
                blits(count);
                if (ms)
                    speed(dd, (DWORD)ms);
            }
            flips(front, nflip, 0);
            DDCAPS caps = { .dwSize = sizeof caps };
            if (IDirectDraw_GetCaps(dd, &caps, NULL) == DD_OK && caps.dwCaps2 & DDCAPS2_FLIPNOVSYNC)
                flips(front, nflip, DDFLIP_NOVSYNC);
        }
    }
    IDirectDraw_RestoreDisplayMode(dd);
    IDirectDraw_Release(dd);
    say("%s, %d bpp, %d failures", bad ? "FAIL" : "PASS", bpp, bad);
    return bad;
}
