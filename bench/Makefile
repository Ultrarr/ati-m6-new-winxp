# Tests and benchmarks for Windows 98: MinGW-w64, no C runtime beyond MSVCRT
# and, for a Pentium MMX, not MinGW's start code. DOSVGA.COM: Open Watcom
CC = i686-w64-mingw32-gcc
CFLAGS = -O2 -march=pentium -mtune=pentium-mmx -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -D__USE_MINGW_ANSI_STDIO=0
LINK = -s -mwindows -nostartfiles -Wl,--subsystem,windows:4.0,--disable-runtime-pseudo-reloc
all: D3BENCH.EXE D3DTEST.EXE D3DOLD.EXE DDTEST.EXE GDITEST.EXE CURTEST.EXE OVTEST.EXE CUBETEST.EXE D3D8TEST.EXE GLTEST.EXE GLBENCH.EXE XPTEST.EXE XPDD.EXE XPD3D.EXE XPGL.EXE DOSVGA.COM
D3BENCH.EXE: d3bench.c d3bench8.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^ -lddraw -ldxguid -luuid
D3DTEST.EXE: d3dtest.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^ -lddraw -ldxguid -luuid
D3DOLD.EXE: d3dold.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^ -lddraw -ldxguid -luuid
DDTEST.EXE: ddtest.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^ -lddraw
OVTEST.EXE: ovtest.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^ -lddraw
CUBETEST.EXE: cubetest.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^ -lddraw -ldxguid -luuid
GLTEST.EXE: gltest.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^ -lopengl32
GLBENCH.EXE: glbench.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^ -lopengl32
D3D8TEST.EXE: d3d8test.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^
GDITEST.EXE: gditest.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^ -lddraw
CURTEST.EXE: curtest.c start.c
	$(CC) $(CFLAGS) $(LINK) -o $@ $^
XPTEST.EXE: xptest.c xptext.c start.c ../driver/xp/text.c ../driver/xp/xpdrv.h
	$(CC) $(CFLAGS) -I../driver/xp -I../driver/hal -I../driver -o $@ $(LINK) $(filter-out ../%,$^)
XPDD.EXE: xpdd.c start.c ../driver/xp/ddtest.h
	$(CC) $(CFLAGS) -I../driver/xp -o $@ $(LINK) $(filter-out ../%,$^)
XPD3D.EXE: d3dtest.c start.c xpd3d.h ../driver/xp/ddtest.h
	$(CC) $(CFLAGS) -DXPD3D -I../driver/xp -o $@ $(LINK) d3dtest.c start.c -lddraw -ldxguid -luuid
XPGL.EXE: xpgl.c start.c ../driver/m6glesc.h
	$(CC) $(CFLAGS) -o $@ $(LINK) xpgl.c start.c -lopengl32
# Launchers used by ci/emutest.py and ci/xptest.py.
.PHONY: runners
runners: RUNNER.EXE XPRUN.EXE
RUNNER.EXE: ../ci/runner.c start.c
XPRUN.EXE: ../ci/xprun.c start.c
RUNNER.EXE XPRUN.EXE:
	$(CC) -O2 -march=pentium -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter \
	  -s -mwindows -nostartfiles -Wl,--subsystem,windows:4.0 -o $@ $^
DOSVGA.COM: dosvga.asm
	wasm -q -fo=dosvga.obj $<
	wlink op quiet disable 1014 format dos com file dosvga.obj name $@
clean:
	rm -f D3BENCH.EXE D3DTEST.EXE D3DOLD.EXE DDTEST.EXE GDITEST.EXE CURTEST.EXE OVTEST.EXE CUBETEST.EXE D3D8TEST.EXE GLTEST.EXE GLBENCH.EXE XPTEST.EXE XPDD.EXE XPD3D.EXE XPGL.EXE DOSVGA.COM dosvga.obj RUNNER.EXE XPRUN.EXE
