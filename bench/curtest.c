/* CURTEST.EXE - shows a pointer through the display driver's SetCursor and
 * MoveCursor. Only on win98rw: it draws its own pointer and never calls
 * these, so this program does, through its W16HOST.DLL. Look at the screen.
 *
 *   CURTEST X Y [/C] [/N]    the hot spot's position; /C a coloured one,
 *                            /N takes the pointer away again after a second
 *
 * The pointer is 32 x 32 with the hot spot at 4,4: the upper left quarter is
 * black, the upper right one white, the lower left one inverts, the lower
 * right one is clear, with a white diagonal from corner to corner; in the
 * coloured one black is red and white is green.
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <stdio.h>
#include <string.h>

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    static struct {
        short hotx, hoty, w, h, row;
        BYTE planes, bpp;
        BYTE bits[4 * 32 + 32 * 32 * 4];
    } __attribute__((packed)) c = { 4, 4, 32, 32, 4, 1, 1, { 0 } };
    HMODULE host = GetModuleHandleA("W16HOST.DLL");
    WORD (WINAPI *load)(const char *);
    DWORD (WINAPI *proc)(WORD, const char *);
    DWORD (WINAPI *call)(DWORD, const WORD *, int, void *);
    DWORD (WINAPI *map)(const void *, DWORD);
    DWORD set, move, shape;
    WORD m, a[2];
    HDC dc = GetDC(NULL);
    int x = 0, y = 0, color = strstr(cmd, "/C") != NULL, bytes = GetDeviceCaps(dc, BITSPIXEL) / 8;

    sscanf(cmd, "%d %d", &x, &y);
    if (!host)
        host = LoadLibraryA("W16HOST.DLL");
    if (!host)
        return 1;
    load = (void *)GetProcAddress(host, "W16_LoadModule");
    proc = (void *)GetProcAddress(host, "W16_GetProcAddress");
    call = (void *)GetProcAddress(host, "W16_CallProc");
    map = (void *)GetProcAddress(host, "W16_MapLS");
    m = load("ATIM6.DRV");
    if (!m)
        m = load("C:\\WINDOWS\\SYSTEM\\ATIM6.DRV");
    set = m ? proc(m, (const char *)102) : 0;
    move = m ? proc(m, (const char *)103) : 0;
    if (!set || !move)
        return 2;
    if (color) {
        c.bpp = (BYTE)(bytes * 8);
        c.row = (short)(32 * bytes);
    }
    for (int j = 0; j < 32; j++)
        for (int i = 0; i < 32; i++) {
            int and = j >= 16, xor = j < 16 ? i >= 16 : i < 16;
            if (i == j) {
                and = 0;
                xor = 1;
            }
            c.bits[j * 4 + i / 8] |= (BYTE)(and << (7 - i % 8));
            if (!color)
                c.bits[4 * 32 + j * 4 + i / 8] |= (BYTE)(xor << (7 - i % 8));
            else {
                DWORD v = and ? xor ? 0xFFFFFFFF : 0 : bytes == 2 ? xor ? 0x7E0 : 0xF800 : xor ? 0xFF00 : 0xFF0000;
                memcpy(c.bits + 4 * 32 + j * c.row + i * bytes, &v, (size_t)bytes);
            }
        }
    /* something under it */
    for (int i = 0; i < 40; i++)
        PatBlt(dc, i * 16, 0, 8, 480, i & 1 ? WHITENESS : BLACKNESS);
    GdiFlush();
    shape = map(&c, sizeof c);
    a[0] = HIWORD(shape);
    a[1] = LOWORD(shape);
    call(set, a, 2, NULL);
    a[0] = (WORD)x;
    a[1] = (WORD)y;
    call(move, a, 2, NULL);
    PatBlt(dc, 0, 100, 640, 8, WHITENESS);      /* drawing under it leaves it whole */
    BitBlt(dc, 0, 120, 640, 100, dc, 0, 200, SRCCOPY);
    Sleep(1000);
    if (strstr(cmd, "/N")) {
        a[0] = a[1] = 0;
        call(set, a, 2, NULL);
    }
    return 0;
}
