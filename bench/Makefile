# D3BENCH.EXE, D3DTEST.EXE and DDTEST.EXE for Windows 98: MinGW-w64, no C runtime beyond MSVCRT
CC = i686-w64-mingw32-gcc
CFLAGS = -O2 -march=pentium -mtune=pentium-mmx -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type
all: D3BENCH.EXE D3DTEST.EXE DDTEST.EXE
D3BENCH.EXE: d3bench.c d3bench8.c
	$(CC) $(CFLAGS) -s -mwindows -Wl,--subsystem,windows:4.0 -o $@ $^ -lddraw -ldxguid -luuid
D3DTEST.EXE: d3dtest.c
	$(CC) $(CFLAGS) -s -mwindows -Wl,--subsystem,windows:4.0 -o $@ $^ -lddraw -ldxguid -luuid
DDTEST.EXE: ddtest.c
	$(CC) $(CFLAGS) -s -mwindows -Wl,--subsystem,windows:4.0 -o $@ $^ -lddraw
clean:
	rm -f D3BENCH.EXE D3DTEST.EXE DDTEST.EXE
