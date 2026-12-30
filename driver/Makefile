# ATIM6.DRV, ATIM6.VXD (Open Watcom), ATIM6DD.DLL and ATIM6GL.DLL (MinGW-w64) in build/.
# Open Watcom's wcc, wcc386, wasm, wlink, wlib and wrc must be on the PATH and
# WATCOM set; its linker must know the systems "windows", "dos" and "win_vxd".
V    = ../reference/vmdisp9x
B    = build
MCC  = i686-w64-mingw32-gcc
HOST = gcc

INC16 = -I. -Idrv -I$(V) -I$(V)/ddk -I$(WATCOM)/h/win -I$(WATCOM)/h
C16   = wcc -q -wx -s -zu -zls -4 -zW -wcd=303 $(INC16)
C32   = wcc386 -q -wx -s -zls -mf -DVXD32 -ei -oeatxhn -4s -d0 -wcd=303 -I. -I$(V) -I$(V)/ddk -I$(V)/vmware -I$(WATCOM)/h/win -I$(WATCOM)/h
CDLL  = -O2 -march=pentium -mtune=pentium-mmx -std=gnu11 -Wall -Wextra -Wno-unused-parameter -ffreestanding

DRV = enable init modes scrsw dibcall palette control dddrv rt16 accel pointer bitmaps
OBJ = $(DRV:%=$(B)/%.obj) $(B)/u4d.obj $(B)/dibwait.obj $(B)/fast.obj $(B)/dibthunk.obj $(B)/sswhook.obj

all: $(B)/atim6.drv $(B)/atim6.vxd $(B)/atim6dd.dll $(B)/atim6gl.dll $(B)/atim6.inf xp
# Windows XP; MinGW-w64 alone builds it
xp: $(B)/atim6mp.sys $(B)/atim6xp.dll $(B)/test/atim6xp.dll $(B)/atim6ogl.dll $(B)/atim6xp.inf

$(B)/%.obj: drv/%.c m6info.h line.h drv/m6drv.h | $(B)
	$(C16) -fo=$@ $<
$(B)/u4d.obj $(B)/dibwait.obj $(B)/fast.obj: $(B)/%.obj: drv/%.asm | $(B)
	wasm -q -fo=$@ $<
# without the jumps for what drv/ has itself
$(B)/dibthunk.asm: $(V)/dibthunk.asm Makefile | $(B)
	sed -E '/^DIB(FWD|THK)\s+(BitBlt|Output|RealizeObject|DibBlt|Pixel|Strblt|ScanLR|FastBorder|DibToDevice|StretchBlt|StretchDIBits|BitmapBits)\b/d' $< > $@
$(B)/dibthunk.obj: $(B)/dibthunk.asm
	wasm -q -fo=$@ $<
$(B)/%.obj: $(V)/%.asm | $(B)
	wasm -q -fo=$@ $<
$(B)/%.bin: $(V)/res/%.c | $(B)
	wcc -q -fo=$(B)/r_$*.obj $(INC16) $<
	wlink op quiet disable 1014, 1023 name $@ sys dos output raw file $(B)/r_$*.obj
$(B)/atim6.res: drv/atim6.rc $(B)/config.bin $(B)/colortab.bin $(B)/fonts.bin $(B)/fonts120.bin
	wrc -q -r -ad -bt=windows -fo=$@ -I$(B) -I$(WATCOM)/h/win -I$(WATCOM)/h $<
$(B)/dibeng.lib: $(V)/ddk/dibeng.lbc | $(B)
	wlib -b -q -n -fo -ii @$< $@
$(B)/fixlink: $(V)/fixlink/fixlink.c | $(B)
	$(HOST) -w -o $@ $<
$(B)/atim6.drv: $(OBJ) $(B)/dibeng.lib $(B)/atim6.res $(B)/fixlink drv/atim6.lnk
	cd $(B) && wlink op quiet, start=DriverInit_ disable 2055 @../drv/atim6.lnk
	wrc -q $(B)/atim6.res $@
	$(B)/fixlink -40 $@

$(B)/atim6vxd.obj: vxd/atim6vxd.c vxd/dosports.h m6info.h | $(B)
	$(C32) -fo=$@ $<
$(B)/vxd_lib.obj: $(V)/vxd_lib.c | $(B)
	$(C32) -fo=$@ $<
$(B)/atim6.vxd: $(B)/atim6vxd.obj $(B)/vxd_lib.obj $(B)/fixlink vxd/atim6vxd.lnk
	cd $(B) && wlink op quiet @../vxd/atim6vxd.lnk
	$(B)/fixlink -vxd32 $@

$(B)/atim6dd.dll: hal/atim6dd.c hal/atim6cp.c hal/atim6d3d.c hal/atim6ov.c hal/m6hal.h hal/m6eng.h hal/m6ucode.h hal/atim6dd.def hal/ddraw.def m6glhal.h m6info.h $(B)/fixlink
	i686-w64-mingw32-dlltool -k -d hal/ddraw.def -l $(B)/libheap.a
	$(MCC) $(CDLL) -I. -s -shared -nostdlib -o $@ hal/atim6dd.c hal/atim6cp.c hal/atim6d3d.c hal/atim6ov.c hal/atim6dd.def $(B)/libheap.a -lkernel32 -lgcc \
	  -Wl,-e,_DllMain@12,--image-base,0xB0060000,--disable-dynamicbase,--disable-nxcompat,--subsystem,windows:4.0
	$(B)/fixlink -shared $@

GLC = $(addprefix gl/,main.c state.c vertex.c tex.c pixels.c list.c eval.c chip.c)
$(B)/atim6gl.dll: $(GLC) gl/dev98.c $(wildcard gl/*.h) gl/atim6gl.def gl/kernel32.def m6glhal.h | $(B)
	i686-w64-mingw32-dlltool -k -d gl/kernel32.def -l $(B)/liblock.a
	$(MCC) $(CDLL) -Wno-cast-function-type -ffast-math -s -shared -nostdlib -o $@ $(GLC) gl/dev98.c gl/atim6gl.def $(B)/liblock.a \
	  -lkernel32 -luser32 -lgdi32 -lddraw -lgcc \
	  -Wl,-e,_DllMain@12,--image-base,0x69D00000,--disable-dynamicbase,--disable-nxcompat,--subsystem,windows:4.0

# the same for Windows XP
$(B)/atim6ogl.def: gl/atim6gl.def | $(B)
	sed 's/ATIM6GL.DLL/ATIM6OGL.DLL/' $< > $@
$(B)/atim6ogl.dll: $(GLC) gl/devxp.c $(wildcard gl/*.h) $(B)/atim6ogl.def m6glhal.h m6glesc.h | $(B)
	$(MCC) $(CDLL) -Wno-cast-function-type -ffast-math -s -shared -nostdlib -o $@ $(GLC) gl/devxp.c $(B)/atim6ogl.def \
	  -lkernel32 -luser32 -lgdi32 -lgcc \
	  -Wl,-e,_DllMain@12,--image-base,0x69D00000,--disable-dynamicbase,--disable-nxcompat,--subsystem,windows:5.1

$(B)/%.inf: %.inf | $(B)
	sed 's/$$/\r/' $< > $@
$(B)/%.inf: xp/%.inf | $(B)
	sed 's/$$/\r/' $< > $@

# in the kernel: no FPU, no library but GCC's own
CXP = -O2 -march=pentium -mtune=pentium-mmx -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -ffreestanding \
  -fno-asynchronous-unwind-tables -mno-80387 -msoft-float -I. -Ihal -Ixp
LXP = -s -shared -nostdlib -Wl,--subsystem,native:5.1,--major-os-version,5,--minor-os-version,1,--disable-dynamicbase,--disable-nxcompat,--exclude-all-symbols
DDK = $(shell $(MCC) -print-sysroot)/usr/i686-w64-mingw32/include/ddk
$(B)/atim6mp.sys: xp/atim6mp.c xp/atim6xp.h m6info.h | $(B)
	$(MCC) $(CXP) -I$(DDK) $(LXP) -o $@ xp/atim6mp.c -lvideoprt -lgcc -Wl,-e,_DriverEntry@8,--image-base,0x10000
# Direct3D works with floats, between fpu_begin() and fpu_end()
CXPF = $(filter-out -mno-80387 -msoft-float,$(CXP))
XPC = xp/disp.c xp/draw.c xp/text.c xp/pointer.c xp/ddraw.c xp/gl.c hal/atim6cp.c hal/atim6dd.c hal/atim6ov.c
XPH = xp/xpdrv.h xp/atim6xp.h xp/ddrawint.h xp/d3dnthal.h hal/m6hal.h hal/m6eng.h hal/m6ucode.h m6info.h m6glhal.h m6glesc.h line.h $(B)/libeng.a
$(B)/libeng.a: xp/win32k.def | $(B)
	i686-w64-mingw32-dlltool -k -d $< -l $@
$(B)/xpd3d.o: hal/atim6d3d.c $(XPH) | $(B)
	$(MCC) $(CXPF) -DATIM6XP -c -o $@ $<
$(B)/test/xpd3d.o: hal/atim6d3d.c $(XPH) | $(B)
	mkdir -p $(B)/test
	$(MCC) $(CXPF) -DATIM6XP -DATIM6_TEST -c -o $@ $<
$(B)/atim6xp.dll: $(XPC) $(B)/xpd3d.o $(XPH) | $(B)
	$(MCC) $(CXP) -DATIM6XP $(LXP) -o $@ $(XPC) $(B)/xpd3d.o $(B)/libeng.a -lwin32k -lgcc -Wl,-e,_DrvEnableDriver@12,--image-base,0x10000
# the same with a way in for bench/xpdd.c and bench/xpd3d.h: only for tests, it trusts every program
$(B)/test/atim6xp.dll: $(XPC) $(B)/test/xpd3d.o xp/ddtest.c xp/ddtest.h $(XPH) | $(B)
	$(MCC) $(CXP) -DATIM6XP -DATIM6_TEST $(LXP) -o $@ $(XPC) xp/ddtest.c $(B)/test/xpd3d.o $(B)/libeng.a -lwin32k -lgcc -Wl,-e,_DrvEnableDriver@12,--image-base,0x10000
$(B):
	mkdir -p $@
clean:
	rm -rf $(B)
.PHONY: all xp clean
