#!/usr/bin/env python3
"""package.py [--xp] OUT.zip: the driver, the test programs and instructions for
a laptop, in one archive; with --xp those for Windows XP. After `make -C driver` and `make -C bench`.
Text files get DOS line ends and code page 1251, names fit 8.3."""
import os
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def text(path):
    s = path.read_text(encoding="utf-8")
    return s.replace("\r\n", "\n").replace("\n", "\r\n").encode("cp1251")


def main():
    xp, out = sys.argv[1] == "--xp", sys.argv[-1]
    build, bench = ROOT / "driver/build", ROOT / "bench"
    if xp:
        readme, driver = "README-XP.txt", ("atim6xp.inf", "atim6mp.sys", "atim6xp.dll", "atim6ogl.dll")
        tests = ("GDITEST", "XPTEST", "DDTEST", "OVTEST", "D3DTEST", "D3DOLD", "D3D8TEST", "CUBETEST", "D3BENCH",
                 "GLTEST", "GLBENCH", "XPGL")
    else:
        readme, driver = "README.txt", ("atim6.inf", "atim6.drv", "atim6.vxd", "atim6dd.dll", "atim6gl.dll")
        tests = ("GDITEST", "DDTEST", "D3DTEST", "D3DOLD", "D3BENCH", "OVTEST", "CUBETEST", "D3D8TEST",
                 "GLTEST", "GLBENCH")
    files = {"README.TXT": text(ROOT / "package" / readme),
             "LICENSE.TXT": text(ROOT / "reference/vmdisp9x/LICENSE")}
    for name in driver:
        files["DRIVER/" + name.upper()] = (build / name).read_bytes()
    for name in tests:
        files["TESTS/%s.EXE" % name] = (bench / (name + ".EXE")).read_bytes()
    if not xp:
        files["TESTS/DOSVGA.COM"] = (bench / "DOSVGA.COM").read_bytes()
    part = out + ".part"        # an error must not leave half an archive behind
    with zipfile.ZipFile(part, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, data)
            print("%8d  %s" % (len(data), name))
    os.replace(part, out)


main()
