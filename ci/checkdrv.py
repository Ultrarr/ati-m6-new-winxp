#!/usr/bin/env python3
"""checkdrv.py driver/build: the built files are what Windows 98 and Windows XP
can load.

The emulator tests find most mistakes too, but not all: win98rw is less strict
than Windows 98 in places, and a DLL that starts to import something works in
the emulator as long as that DLL happens to be loaded.
"""
import argparse
import re
import struct
import sys
from pathlib import Path

bad = 0


def check(ok, what):
    global bad
    print(("ok    " if ok else "FAIL  ") + what)
    bad += not ok


def u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def names(b, o):
    """a resident name table of an NE or LE file: {name: ordinal}"""
    r = {}
    while b[o]:
        n = b[o]
        r[b[o + 1:o + 1 + n].decode("latin-1")] = u16(b, o + 1 + n)
        o += n + 3
    return r


def drv(b):
    h = u32(b, 0x3C)
    check(b[h:h + 2] == b"NE", "atim6.drv is a 16-bit (NE) file")
    check(b[h + 0x36] == 2 and u16(b, h + 0x0C) & 0x8000, "atim6.drv is a library for Windows")
    check(u16(b, h + 0x3E) == 0x400, "atim6.drv expects Windows 4.0")
    check("DISPLAY" in names(b, h + u16(b, h + 0x26)), "atim6.drv's module name is DISPLAY")


def vxd(b):
    h = u32(b, 0x3C)
    check(b[h:h + 2] == b"LE", "atim6.vxd is an LE file")
    check(u16(b, h + 0x0A) == 4, "atim6.vxd is made for Windows 386 (VxD)")
    all_names = {**names(b, h + u32(b, h + 0x58)), **names(b, u32(b, h + 0x88))}
    check(any(o == 1 and n.endswith("_DDB") for n, o in all_names.items()), "atim6.vxd exports its DDB as 1")


def pe(b, name, subsystem=(4, 0)):
    """checks what all PE files need; its base, sections, imports and exports"""
    h = u32(b, 0x3C)
    opt = h + 24
    check(b[h:h + 4] == b"PE\0\0" and u16(b, h + 4) == 0x14C, f"{name} is a PE file for the 386")
    check((u16(b, opt + 48), u16(b, opt + 50)) == subsystem, "%s asks for subsystem %d.%d" % (name, *subsystem))
    size = u16(b, h + 20)
    sections = [(b[o:o + 8].rstrip(b"\0").decode(), b[o:o + 40])
                for o in range(opt + size, opt + size + 40 * u16(b, h + 6), 40)]

    def at(rva):
        for _, s in sections:
            if u32(s, 12) <= rva < u32(s, 12) + max(u32(s, 8), u32(s, 16)):
                return rva - u32(s, 12) + u32(s, 20)
        raise ValueError(hex(rva))

    imports, exports, relocs = u32(b, opt + 104), u32(b, opt + 96), u32(b, opt + 136)
    used, i = set(), at(imports) if imports else 0
    while i and u32(b, i + 12):
        used.add(b[at(u32(b, i + 12)):].split(b"\0", 1)[0].decode().upper())
        i += 20
    check(relocs != 0, f"{name} can be relocated")
    e = at(exports) if exports else 0
    if not e:
        return u32(b, opt + 28), sections, used, []
    found = [b[at(u32(b, at(u32(b, e + 32)) + 4 * i)):].split(b"\0", 1)[0].decode() for i in range(u32(b, e + 24))]
    return u32(b, opt + 28), sections, used, found


def dll(b):
    base, sections, used, found = pe(b, "atim6dd.dll")
    check(base >= 0x80000000, "atim6dd.dll's base is in the shared memory above 2 GB")
    check(all(u32(s, 36) & 0x10000000 for _, s in sections), "atim6dd.dll's sections are all shared")
    # KERNEL32 and DDRAW are at the same place in every process, other DLLs are not
    check(used <= {"KERNEL32.DLL", "DDRAW.DLL"}, f"atim6dd.dll imports from KERNEL32 and DDRAW at most: {sorted(used)}")
    check({"DriverInit", "OpenGLCalls"} <= set(found), f"atim6dd.dll exports DriverInit and OpenGLCalls ({', '.join(found)})")


def gl(b, name="atim6gl.dll", windows=(4, 0)):
    base, sections, used, found = pe(b, name, windows)
    check(base < 0x80000000 and not any(u32(s, 36) & 0x10000000 for _, s in sections), f"{name} belongs to each process")
    system = {"KERNEL32.DLL", "USER32.DLL", "GDI32.DLL"} | ({"DDRAW.DLL"} if windows == (4, 0) else set())
    check(used <= system, f"{name} imports from Windows only: {sorted(used)}")
    want = {"DrvCreateContext", "DrvDeleteContext", "DrvSetContext", "DrvReleaseContext", "DrvDescribePixelFormat",
            "DrvSetPixelFormat", "DrvSwapBuffers", "DrvGetProcAddress", "DrvShareLists", "DrvValidateVersion"}
    check(want <= set(found), f"{name} exports what OPENGL32 asks for {sorted(want - set(found))}")


def kernel(b, name, imports):
    """a driver of Windows XP: nothing but its port driver may be imported"""
    used = pe(b, name, (5, 1))[2]
    h = u32(b, 0x3C)
    check(u16(b, h + 24 + 68) == 1, f"{name} is for the kernel")
    check(used == {imports}, f"{name} imports from {imports} only: {sorted(used)}")
    # the loader refuses a boot driver whose checksum is wrong
    data = b[:h + 88] + b"\0\0\0\0" + b[h + 92:] + b"\0" * (len(b) % 2)
    total = sum(struct.unpack("<%dH" % (len(data) // 2), data))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    check(u32(b, h + 88) == total + len(b), f"{name}'s checksum is right")


def xp_inf(b, build):
    check(b.count(b"\n") == b.count(b"\r\n"), "atim6xp.inf has DOS line ends")
    t = b.decode("ascii")
    parts = {m[1].lower(): m[2] for m in re.finditer(r"^\[([^\]]+)\]\r?\n(.*?)(?=^\[|\Z)", t, re.M | re.S)}
    files = [s.split("=")[0].strip().lower() for s in parts["sourcedisksfiles"].split("\n") if "=" in s]
    copied = [s.strip().lower() for k in ("m6.miniport", "m6.display") for s in parts[k].split("\n") if s.strip()]
    check(sorted(files) == sorted(copied), "atim6xp.inf copies the files that it lists")
    check(all((build / f).is_file() for f in files), f"the files of atim6xp.inf are built ({', '.join(files)})")
    for dev in ("4C59", "4C5A", "5159", "515A"):
        check(f"PCI\\VEN_1002&DEV_{dev}" in t, f"atim6xp.inf knows the card 1002:{dev}")


def inf(b, build):
    check(b.count(b"\n") == b.count(b"\r\n"), "atim6.inf has DOS line ends")
    t = b.decode("ascii")
    parts = {m[1].lower(): m[2] for m in re.finditer(r"^\[([^\]]+)\]\r?\n(.*?)(?=^\[|\Z)", t, re.M | re.S)}
    files = [s.split("=")[0].strip().lower() for s in parts["sourcedisksfiles"].split("\n") if "=" in s]
    copied = [s.strip().lower() for s in parts["m6.copy"].split("\n") if s.strip()]
    check(sorted(files) == sorted(copied), "atim6.inf copies the files that it lists")
    check(all((build / f).is_file() for f in files), f"the files of atim6.inf are built ({', '.join(files)})")
    for dev in ("4C59", "4C5A", "5159", "515A"):
        check(f"PCI\\VEN_1002&DEV_{dev}" in t, f"atim6.inf knows the card 1002:{dev}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--xp", action="store_true", help="check just the files for Windows XP")
    args = parser.parse_args()
    build = args.build
    if not args.xp:
        for name, f in (("atim6.drv", drv), ("atim6.vxd", vxd), ("atim6dd.dll", dll), ("atim6gl.dll", gl)):
            f((build / name).read_bytes())
        inf((build / "atim6.inf").read_bytes(), build)
    kernel((build / "atim6mp.sys").read_bytes(), "atim6mp.sys", "VIDEOPRT.SYS")
    kernel((build / "atim6xp.dll").read_bytes(), "atim6xp.dll", "WIN32K.SYS")
    gl((build / "atim6ogl.dll").read_bytes(), "atim6ogl.dll", (5, 1))
    xp_inf((build / "atim6xp.inf").read_bytes(), build)
    return bad > 0


if __name__ == "__main__":
    sys.exit(main())
