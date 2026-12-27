/* XPRUN.EXE - on the test CD (ci/xptest.py) in the place of the
 * setup program:
 * runs the commands of \RUN.CMD, one in each line, and says on the kernel's
 * debug port how they ended.
 * SPDX-License-Identifier: MIT */
#include <windows.h>
#include <string.h>

static void say(const char *fmt, ...)
{
    char b[400];
    va_list a;
    va_start(a, fmt);
    wvsprintfA(b, fmt, a);
    va_end(a);
    OutputDebugStringA(b);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    static char text[4096], dir[MAX_PATH];
    char *line, *next;
    DWORD n = 0, code;
    HANDLE f;

    GetWindowsDirectoryA(dir, sizeof dir);
    dir[3] = 0;                         /* the CD's root */
    SetCurrentDirectoryA(dir);
    f = CreateFileA("RUN.CMD", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE)
        ReadFile(f, text, sizeof text - 1, &n, NULL);
    say("RUN begins in %s, %lu bytes\n", dir, n);
    for (line = text; line && *line; line = next) {
        STARTUPINFOA si = { .cb = sizeof si };
        PROCESS_INFORMATION pi;
        next = strstr(line, "\r\n");
        if (next) {
            *next = 0;
            next += 2;
        }
        if (!*line)
            continue;
        say("RUN %s\n", line);
        if (!CreateProcessA(NULL, line, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
            say("RUN exit -1, error %lu\n", GetLastError());
            continue;
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        say("RUN exit %ld\n", (LONG)code);
    }
    say("RUN done\n");
    Sleep(INFINITE);                    /* the system would restart */
    return 0;
}
