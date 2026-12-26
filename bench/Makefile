# Tests and benchmarks for Windows 98: MinGW-w64, no C runtime beyond MSVCRT
CC = i686-w64-mingw32-gcc
CFLAGS = -O2 -march=pentium -mtune=pentium-mmx -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type
all: D3BENCH.EXE D3DTEST.EXE DDTEST.EXE GDITEST.EXE CURTEST.EXE
D3BENCH.EXE: d3bench.c d3bench8.c
	$(CC) $(CFLAGS) -s -mwindows -Wl,--subsystem,windows:4.0 -o $@ $^ -lddraw -ldxguid -luuid
D3DTEST.EXE: d3dtest.c
	$(CC) $(CFLAGS) -s -mwindows -Wl,--subsystem,windows:4.0 -o $@ $^ -lddraw -ldxguid -luuid
DDTEST.EXE: ddtest.c
	$(CC) $(CFLAGS) -s -mwindows -Wl,--subsystem,windows:4.0 -o $@ $^ -lddraw
GDITEST.EXE: gditest.c
	$(CC) $(CFLAGS) -s -mwindows -Wl,--subsystem,windows:4.0 -o $@ $^ -lddraw
CURTEST.EXE: curtest.c
	$(CC) $(CFLAGS) -s -mwindows -Wl,--subsystem,windows:4.0 -o $@ $^
clean:
	rm -f D3BENCH.EXE D3DTEST.EXE DDTEST.EXE GDITEST.EXE CURTEST.EXE
