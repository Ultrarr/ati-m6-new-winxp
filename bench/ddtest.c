/* DDTEST.EXE - checks the DirectDraw driver against a software model.
 *
 * Fills, copies (also overlapping) and copies with a source colour key, at
 * random places in two video memory surfaces, are repeated in system memory
 * and compared; then flips of three pages, their order and rate. Log:
 * C:\DDTEST.LOG and port E9.
 *   /B 8|16   depth (16)      /N n   blits (3000)      /F n   flips (180)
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
static BYTE model[2][SH][SW * 2];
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

static DWORD get(const BYTE *p) { return bpp == 8 ? *p : *(const WORD *)p; }
static void put(BYTE *p, DWORD c) { if (bpp == 8) *p = (BYTE)c; else *(WORD *)p = (WORD)c; }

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

static void blits(int count)
{
    int by = bpp / 8, done[4] = { 0 };
    static BYTE tmp[SH][SW * 2];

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
        int op = rnd(4), to = rnd(2), from = op == 2 ? to : !to;    /* 0 fill, 1 copy, 2 within one, 3 keyed */
        int w = 1 + rnd(rnd(3) ? 40 : SW - 1), h = 1 + rnd(rnd(3) ? 40 : SH - 1);
        int x = rnd(SW - w + 1), y = rnd(SH - h + 1), u = rnd(SW - w + 1), v = rnd(SH - h + 1);
        RECT rd = { x, y, x + w, y + h }, rs = { u, v, u + w, v + h };
        HRESULT r;

        done[op]++;
        if (op == 0) {
            DDBLTFX fx = { 0 };
            fx.dwSize = sizeof fx;
            fx.dwFillColor = (DWORD)(bpp == 8 ? rnd(256) : rnd(256) * 257);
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
        if ((n % 8 == 0 || n == count) && (!same(0, "after blit", n) || !same(1, "after blit", n)))
            return;
    }
    say("blits equal to the model: %d fills, %d copies, %d in one surface, %d keyed",
        done[0], done[1], done[2], done[3]);
}

static void flips(LPDIRECTDRAWSURFACE front, int count)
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
            !hr(IDirectDrawSurface_Flip(front, NULL, DDFLIP_WAIT), "Flip"))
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
    DWORD ms = GetTickCount() - t0;
    say("%d flips in %lu ms: %lu.%lu a second", count, ms, count * 1000 / ms, count * 10000 / ms % 10);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    int count = 3000, nflip = 180;
    char *p;
    if ((p = strstr(cmd, "/B")))
        bpp = atoi(p + 2);
    if ((p = strstr(cmd, "/N")))
        count = atoi(p + 2);
    if ((p = strstr(cmd, "/F")))
        nflip = atoi(p + 2);
    f = fopen("C:\\DDTEST.LOG", "wb");
    if (!f || (bpp != 8 && bpp != 16))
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
                hr(IDirectDrawSurface_SetColorKey(s[1], DDCKEY_SRCBLT, &key), "SetColorKey"))
                blits(count);
            flips(front, nflip);
        }
    }
    IDirectDraw_RestoreDisplayMode(dd);
    IDirectDraw_Release(dd);
    say("%s, %d bpp, %d failures", bad ? "FAIL" : "PASS", bpp, bad);
    return bad;
}
