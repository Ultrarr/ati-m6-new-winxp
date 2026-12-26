# Test programs for Windows 98: MinGW-w64, no C runtime beyond MSVCRT
CC = i686-w64-mingw32-gcc
CFLAGS = -O2 -march=pentium -mtune=pentium-mmx -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type
all: DDTEST.EXE
DDTEST.EXE: ddtest.c
	$(CC) $(CFLAGS) -s -mwindows -Wl,--subsystem,windows:4.0 -o $@ $^ -lddraw
clean:
	rm -f *.EXE
