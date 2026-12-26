/* RUNNER.EXE - started by the desktop of the test machine: runs the lines of
 * C:\RUN.CMD one after another and reports to port E9h, which the emulator
 * writes to a file (ci/emutest.py reads it).
 * SPDX-License-Identifier: MIT */
#include <windows.h>

static void say(const char *s)
{
    for (; *s; s++)
        __asm__ volatile("outb %0, $0xE9" : : "a"(*s));
}

static void run(char *line)
{
    STARTUPINFOA si = { .cb = sizeof si };
    PROCESS_INFORMATION pi;
    DWORD code;
    char t[64];

    say("RUN ");
    say(line);
    say("\n");
    if (!CreateProcessA(NULL, line, NULL, NULL, FALSE, 0, NULL, "C:\\", &si, &pi)) {
        say("RUN cannot start\n");
        return;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    wsprintfA(t, "RUN exit %lu\n", code);
    say(t);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    static char b[4096];
    DWORD n = 0;
    HANDLE h = CreateFileA("C:\\RUN.CMD", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

    if (h == INVALID_HANDLE_VALUE || !ReadFile(h, b, sizeof b - 1, &n, NULL)) {
        say("RUN no RUN.CMD\n");
        return 1;
    }
    CloseHandle(h);
    say("RUN start\n");
    Sleep(4000);                    /* the desktop finishes drawing */
    for (char *p = b; *p; ) {
        char *line = p;
        while (*p && *p != '\r' && *p != '\n')
            p++;
        while (*p == '\r' || *p == '\n')
            *p++ = 0;
        if (*line)
            run(line);
    }
    say("RUN done\n");
    return 0;
}
