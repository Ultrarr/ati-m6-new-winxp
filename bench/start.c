/* The tests' entry point. MinGW's own start code is built for a Pentium Pro
 * and up (CMOV): on the Pentium MMX of these laptops Windows 98 stops it.
 * SPDX-License-Identifier: MIT */
#include <windows.h>

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show);

void WinMainCRTStartup(void)
{
    char *p = GetCommandLineA(), end = *p == '"' ? '"' : ' ';
    if (end == '"')
        p++;
    while (*p && *p != end)
        p++;
    while (*p == '"' || *p == ' ')
        p++;
    ExitProcess((UINT)WinMain(GetModuleHandleA(NULL), NULL, p, SW_SHOWDEFAULT));
}
