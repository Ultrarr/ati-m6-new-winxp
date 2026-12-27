/* OVTEST.EXE - the video overlay and YUV blits. The overlay is not in the
 * screen's memory, so a program cannot read it back: each picture is shown
 * for some time with a line about it in the log, and whoever watches (a
 * person, or ci/emutest.py with screenshots of the emulator) compares.
 * The blits are checked here. Log: C:\OVTEST.LOG and port E9.
 *   /B 8|16|32  depth (16)      /S n  milliseconds a picture (2500)
 *   /X          double the picture's lines: the 320x240 mode
 * Exit code: the number of failures.
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <ddraw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *f;
static int bad, bpp = 16, ms = 2500, W = 640, H = 480;
static LPDIRECTDRAW dd;
static LPDIRECTDRAWSURFACE screen;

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
        for (const char *p = "OVTEST: "; *p; p++)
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

/* red, green, blue, white, grey as Y, U, V */
typedef struct { BYTE y, u, v; } YUV;
static const YUV RED = { 81, 90, 240 }, GREEN = { 145, 54, 34 }, BLUE = { 41, 240, 110 }, WHITE = { 235, 128, 128 },
                 YELLOW = { 210, 16, 146 };

static LPDIRECTDRAWSURFACE make(const char *code, DWORD w, DWORD h, DWORD caps, DWORD backs)
{
    LPDIRECTDRAWSURFACE s = NULL;
    DDSURFACEDESC d;
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | (backs ? DDSD_BACKBUFFERCOUNT : 0);
    d.ddsCaps.dwCaps = caps | DDSCAPS_VIDEOMEMORY | (backs ? DDSCAPS_FLIP | DDSCAPS_COMPLEX : 0);
    d.dwBackBufferCount = backs;
    d.dwWidth = w;
    d.dwHeight = h;
    d.ddpfPixelFormat.dwSize = sizeof d.ddpfPixelFormat;
    d.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
    memcpy(&d.ddpfPixelFormat.dwFourCC, code, 4);
    d.ddpfPixelFormat.dwYUVBitCount = code[0] == 'Y' && code[1] == 'V' ? 12 : code[0] == 'I' ? 12 : 16;
    hr(dd->lpVtbl->CreateSurface(dd, &d, &s, NULL), code);
    return s;
}

/* The driver names it: not every card has the planar ones. */
static int offered(const char *code)
{
    DWORD n = 0, all[32], want;
    memcpy(&want, code, 4);
    if (dd->lpVtbl->GetFourCCCodes(dd, &n, NULL) == DD_OK && n <= 32 && dd->lpVtbl->GetFourCCCodes(dd, &n, all) == DD_OK)
        while (n--)
            if (all[n] == want)
                return 1;
    say("%s is not offered", code);
    return 0;
}

/* four quarters: a b / c d */
static void paint(LPDIRECTDRAWSURFACE s, const char *code, YUV a, YUV b, YUV c, YUV e)
{
    DDSURFACEDESC d;
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    if (!hr(s->lpVtbl->Lock(s, NULL, &d, DDLOCK_WAIT, NULL), "Lock"))
        return;
    BYTE *p = d.lpSurface;
    int planar = code[1] == 'V' || code[0] == 'I', vfirst = code[1] == 'V', uyvy = code[0] == 'U';
    BYTE *p1 = p + d.lPitch * (LONG)d.dwHeight, *p2 = p1 + d.lPitch / 2 * (LONG)d.dwHeight / 2;
    for (DWORD y = 0; y < d.dwHeight; y++)
        for (DWORD x = 0; x < d.dwWidth; x += 2) {
            YUV k = y < d.dwHeight / 2 ? x < d.dwWidth / 2 ? a : b : x < d.dwWidth / 2 ? c : e;
            BYTE *q = p + (LONG)y * d.lPitch + (planar ? x : 2 * x);
            if (planar) {
                q[0] = q[1] = k.y;
                p1[(LONG)(y / 2) * (d.lPitch / 2) + (LONG)x / 2] = vfirst ? k.v : k.u;
                p2[(LONG)(y / 2) * (d.lPitch / 2) + (LONG)x / 2] = vfirst ? k.u : k.v;
            } else if (uyvy) {
                q[0] = k.u; q[1] = k.y; q[2] = k.v; q[3] = k.y;
            } else {
                q[0] = k.y; q[1] = k.u; q[2] = k.y; q[3] = k.v;
            }
        }
    s->lpVtbl->Unlock(s, NULL);
}

static DWORD colour(int r, int g, int b)
{
    return bpp == 8 ? (r > 127 ? 1u : 0) + (g > 127 ? 2u : 0) + (b > 127 ? 4u : 0) + 32 :
           bpp == 16 ? (DWORD)(r >> 3 << 11 | g >> 2 << 5 | b >> 3) : (DWORD)(r << 16 | g << 8 | b);
}

static void fill(int l, int t, int r, int b, DWORD c)
{
    RECT q = { l, t, r, b };
    DDBLTFX x;
    memset(&x, 0, sizeof x);
    x.dwSize = sizeof x;
    x.dwFillColor = c;
    hr(screen->lpVtbl->Blt(screen, &q, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &x), "fill");
}

static void look(const char *name)
{
    say("look %s", name);
    Sleep((DWORD)ms);
}

static HRESULT over(LPDIRECTDRAWSURFACE o, const RECT *from, int l, int t, int r, int b, DWORD flags)
{
    RECT to = { l, t, r, b };
    return o->lpVtbl->UpdateOverlay(o, (LPRECT)from, screen, &to, DDOVER_SHOW | flags, NULL);
}

static void overlays(void)
{
    LPDIRECTDRAWSURFACE o, back = NULL;
    DDSCAPS bc = { DDSCAPS_BACKBUFFER };
    DDCOLORKEY key = { colour(255, 0, 255), colour(255, 0, 255) };
    RECT part = { 80, 60, 160, 120 };
    LONG x, y;

    fill(0, 0, W, H, colour(0, 0, 0));
    fill(W / 4, H / 4, W * 3 / 4, H * 3 / 4, key.dwColorSpaceLowValue);
    fill(W / 2 - 20, H / 2 - 20, W / 2 + 20, H / 2 + 20, colour(0, 255, 255));
    hr(screen->lpVtbl->SetColorKey(screen, DDCKEY_DESTOVERLAY, &key), "SetColorKey");
    o = make("YUY2", 160, 120, DDSCAPS_OVERLAY, 1);
    if (!o)
        return;
    hr(o->lpVtbl->GetAttachedSurface(o, &bc, &back), "GetAttachedSurface");
    paint(o, "YUY2", RED, GREEN, BLUE, WHITE);
    if (back)
        paint(back, "YUY2", YELLOW, BLUE, RED, GREEN);
    /* twice the size of the key's hole: only the hole shows it */
    hr(over(o, NULL, 0, 0, W, H, DDOVER_KEYDEST), "UpdateOverlay");
    look("key");
    hr(o->lpVtbl->Flip(o, NULL, DDFLIP_WAIT), "Flip");
    look("flip");
    hr(over(o, NULL, 0, 0, W / 4, H / 4, 0), "UpdateOverlay without a key");
    look("corner");
    hr(o->lpVtbl->SetOverlayPosition(o, W * 3 / 4, H * 3 / 4), "SetOverlayPosition");
    hr(o->lpVtbl->GetOverlayPosition(o, &x, &y), "GetOverlayPosition");
    if (x != W * 3 / 4 || y != H * 3 / 4) {
        bad++;
        say("FAIL position %d,%d", (int)x, (int)y);
    }
    look("moved");
    hr(over(o, &part, W / 4, H / 4, W * 3 / 4, H * 3 / 4, 0), "UpdateOverlay of a part");
    look("part");
    hr(o->lpVtbl->UpdateOverlay(o, NULL, screen, NULL, DDOVER_HIDE, NULL), "hide");
    look("hidden");
    if (back)
        back->lpVtbl->Release(back);
    o->lpVtbl->Release(o);

    static const char *const codes[] = { "UYVY", "YV12", "IYUV" };
    for (int i = 0; i < 3; i++) {
        if (!offered(codes[i]))
            continue;
        o = make(codes[i], W == 320 ? 360 : 720, 480, DDSCAPS_OVERLAY, 0);  /* a DVD's picture, smaller */
        if (!o)
            continue;
        paint(o, codes[i], RED, GREEN, BLUE, WHITE);
        hr(over(o, NULL, W / 4, H / 4, W * 3 / 4, H * 3 / 4, 0), "UpdateOverlay");
        look(codes[i]);
        o->lpVtbl->Release(o);                                  /* shown until now */
    }
    look("released");
}

static void blits(void)
{
    static const char *const codes[] = { "YUY2" };      /* the engine reads no UYVY */
    for (int i = 0; i < 1; i++) {
        LPDIRECTDRAWSURFACE o = make(codes[i], 160, 120, DDSCAPS_OFFSCREENPLAIN, 0);
        RECT to = { 30, 20, 30 + 256, 20 + 200 };
        DDSURFACEDESC d;
        if (!o)
            continue;
        paint(o, codes[i], RED, GREEN, BLUE, WHITE);
        fill(0, 0, W, H, 0);
        HRESULT r = screen->lpVtbl->Blt(screen, &to, o, NULL, DDBLT_WAIT, NULL);
        if (r == DDERR_UNSUPPORTED)         /* win98rw's DirectDraw does not ask the driver */
            say("no blits from %s here", codes[i]);
        else if (hr(r, "Blt from YUV")) {
            memset(&d, 0, sizeof d);
            d.dwSize = sizeof d;
            if (hr(screen->lpVtbl->Lock(screen, NULL, &d, DDLOCK_WAIT, NULL), "Lock")) {
                static const DWORD want[4] = { 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF };
                int wrong = 0;
                for (int y = 0; y < 240; y++)
                    for (int x = 0; x < 320; x++) {
                        const BYTE *p = (const BYTE *)d.lpSurface + y * d.lPitch + x * bpp / 8;
                        DWORD c = bpp == 16 ? *(const WORD *)p : *(const DWORD *)p, w = 0;
                        int r = bpp == 16 ? (int)(c >> 8 & 0xF8) : (int)(c >> 16 & 255);
                        int g = bpp == 16 ? (int)(c >> 3 & 0xFC) : (int)(c >> 8 & 255);
                        int b = bpp == 16 ? (int)(c << 3 & 0xF8) : (int)(c & 255);
                        if (x >= 30 && x < 286 && y >= 20 && y < 220)
                            w = want[(x >= 158) + 2 * (y >= 120)];
                        if ((r > 127) != (w >> 23 & 1) || (g > 127) != (w >> 15 & 1) || (b > 127) != (w >> 7 & 1)) {
                            /* where the colours meet they may mix */
                            if (abs(x - 158) > 4 && !wrong++)
                                say("%s %d,%d: %lx, should be %lx", codes[i], x, y, c, w);
                        }
                    }
                screen->lpVtbl->Unlock(screen, NULL);
                if (wrong) {
                    bad++;
                    say("FAIL blit from %s: %d pixels", codes[i], wrong);
                } else
                    say("blit from %s ok", codes[i]);
            }
        }
        o->lpVtbl->Release(o);
    }
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    HWND w;
    DDSURFACEDESC d;
    for (char *p = cmd; *p; p++)
        if (*p == '/') {
            p++;
            if (*p == 'B' || *p == 'b')
                bpp = atoi(p + 1);
            else if (*p == 'S' || *p == 's')
                ms = atoi(p + 1);
            else if (*p == 'X' || *p == 'x') {
                W = 320;
                H = 240;
            }
        }
    f = fopen("C:\\OVTEST.LOG", "wb");
    if (!f)
        return 1;
    w = CreateWindowExA(0, "STATIC", "OVTEST", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, NULL, NULL, inst, NULL);
    if (hr(DirectDrawCreate(NULL, &dd, NULL), "DirectDrawCreate") &&
        hr(dd->lpVtbl->SetCooperativeLevel(dd, w, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_ALLOWMODEX), "SetCooperativeLevel") &&
        hr(dd->lpVtbl->SetDisplayMode(dd, (DWORD)W, (DWORD)H, (DWORD)bpp), "SetDisplayMode")) {
        memset(&d, 0, sizeof d);
        d.dwSize = sizeof d;
        d.dwFlags = DDSD_CAPS;
        d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        if (hr(dd->lpVtbl->CreateSurface(dd, &d, &screen, NULL), "CreateSurface")) {
            ShowCursor(FALSE);
            if (bpp == 8) {
                PALETTEENTRY e[256];
                LPDIRECTDRAWPALETTE p;
                memset(e, 0, sizeof e);
                for (int i = 32; i < 40; i++) {
                    e[i].peRed = i & 1 ? 255 : 0;
                    e[i].peGreen = i & 2 ? 255 : 0;
                    e[i].peBlue = i & 4 ? 255 : 0;
                }
                if (hr(dd->lpVtbl->CreatePalette(dd, DDPCAPS_8BIT, e, &p, NULL), "CreatePalette"))
                    hr(screen->lpVtbl->SetPalette(screen, p), "SetPalette");
            }
            overlays();
            if (bpp > 8 && W >= 640)
                blits();
            screen->lpVtbl->Release(screen);
        }
        dd->lpVtbl->RestoreDisplayMode(dd);
    }
    if (dd)
        dd->lpVtbl->Release(dd);
    say("%s, %d bpp, %d failures", bad ? "FAIL" : "PASS", bpp, bad);
    fclose(f);
    return bad;
}
