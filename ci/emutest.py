#!/usr/bin/env python3
"""Runs the driver on win98rw in QEMU: Radeon 7000 (the M6 for desktops), 8 or 16 MB,
with the model of its 3D part from tools/qemu.

  emutest.py --qemu DIR/qemu-system-i386 --image win98rw.img --runner RUNNER.EXE
             --driver driver/build --bench bench --out DIR

One machine installs the driver from its INF, then each test runs on its own
copy of that disk, as many at a time as there are processors. Needs mtools.
Exit code 1: a test failed; the logs and a picture of each failed machine's
screen stay in --out.
"""
import argparse
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

PART = "@@32256"            # the disk's only partition starts at sector 63
DRIVER_FILES = ("atim6.drv", "atim6.vxd", "atim6dd.dll", "atim6gl.dll", "atim6.inf")
BENCH_FILES = ("DDTEST.EXE", "D3DTEST.EXE", "D3DOLD.EXE", "D3BENCH.EXE", "GDITEST.EXE", "OVTEST.EXE",
               "D3D8TEST.EXE", "GLTEST.EXE", "DOSVGA.COM")
# D3BENCH's pictures as the driver and the model drew them on 26. and 27.12.2026
PICTURES = {"tri ": "e28a63dc", "tri_tex_z": "7151b117", "small_draws": "7151b117",
            "texture_switch": "13961df2", "state_switch": "bca47305", "mesh": "8492f815", "texture_upload": "baf73281"}

# What OVTEST shows: colours (red 1, green 2, blue 4) in the middle of the
# quarters of the middle, then of those of the upper left and lower right part
RGBW, YBRG, KEY, GREEN, NO = (1, 2, 4, 7), (3, 4, 1, 2), (5,) * 4, (2,) * 4, (0,) * 4
SHOWN = {"key": (RGBW, NO, NO), "flip": (YBRG, NO, NO), "corner": (KEY, YBRG, NO), "moved": (KEY, NO, YBRG),
         "part": (GREEN, NO, NO), "hidden": (KEY, NO, NO), "UYVY": (RGBW, NO, NO), "YV12": (RGBW, NO, NO),
         "IYUV": (RGBW, NO, NO), "released": (KEY, NO, NO)}

# SAY.COM: its command line and a line feed go to port E9h
SAY = bytes.fromhex("be8200 ac 3c0d 7404 e6e9 ebf7 b00a e6e9 c3")

AUTOEXEC = ["@ECHO OFF", "PATH C:\\WINDOWS;C:\\TESTS;C:\\", r"SET WINDIR=C:\WINDOWS",
            "SET W98RW_PCSPK=0", "SET W98RW_TRACE=1", "SET W98RW_DDHAL=1"]


def mtool(*args, data=None):
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
    return subprocess.run(args, input=data, env=env, check=True, stdout=subprocess.PIPE).stdout


class Machine:
    def __init__(self, a, name, disk):
        self.dir = (a.out / name).resolve()
        shutil.rmtree(self.dir, ignore_errors=True)
        self.dir.mkdir(parents=True)
        self.name, self.qemu = name, a.qemu.resolve()
        self.disk = self.dir / "disk.img"
        subprocess.run(["cp", "--sparse=always", disk, self.disk], check=True)
        self.log = self.dir / "e9.log"
        self.proc = None

    def put(self, data, path):
        if isinstance(data, (list, tuple)):
            data = "".join(s + "\r\n" for s in data).encode("ascii")
        elif isinstance(data, Path):
            data = data.read_bytes()
        mtool("mcopy", "-o", "-i", f"{self.disk}{PART}", "-", f"::{path}", data=data)

    def get(self, path):
        return mtool("mtype", "-i", f"{self.disk}{PART}", f"::{path}")

    def text(self):
        return self.log.read_bytes().decode("latin-1") if self.log.exists() else ""

    def screen(self, name="screen"):
        """a picture of the screen, by QEMU's monitor"""
        try:
            with socket.socket(socket.AF_UNIX) as m:
                m.settimeout(10)
                m.connect(str(self.dir / "mon"))
                m.sendall(f"screendump {self.dir}/{name}.ppm\n".encode())
                time.sleep(2)
        except OSError as e:
            print(f"{self.name}: no picture: {e}")

    def run(self, end, timeout):
        """boots the machine until its log has the text END; False: it did not"""
        vram = 8 if self.name == "d3dtest_8mb" else 16
        with open(self.dir / "qemu.out", "wb") as out:
            self.proc = subprocess.Popen(
                [self.qemu, "-L", "/usr/share/qemu", "-L", "/usr/share/seabios", "-cpu", "pentium3", "-m", "64", "-display", "none", "-no-reboot", "-nic", "none",
                 "-serial", "none", "-debugcon", f"file:{self.log}",
                 "-vga", "none", "-device", f"ati-vga,model=rv100,vgamem_mb={vram},guest_hwcursor=true",
                 "-monitor", f"unix:{self.dir}/mon,server,nowait",
                 "-drive", f"file={self.disk},format=raw,if=ide,cache=writeback", "-boot", "c"],
                stdout=out, stderr=out, stdin=subprocess.DEVNULL, start_new_session=True)
        t0, ok, looks = time.time(), False, 0
        try:
            while time.time() - t0 < timeout and self.proc.poll() is None:
                time.sleep(0.5)
                log = self.text()
                shown = [s.split()[-1] for s in log.splitlines() if s.startswith("OVTEST: look ")]
                if len(shown) > looks:      # it stays for 3 seconds
                    looks = len(shown)
                    time.sleep(0.5)         # the overlay changes with the next blank, after the text
                    self.screen(shown[-1])
                if "PANIC" in log:
                    break
                if end in log:
                    ok = True
                    break
            if ok:
                time.sleep(2)       # the last writes reach the disk
            else:
                print(f"{self.name}: no '{end}' after {time.time() - t0:.0f} s, "
                      f"emulator exit code {self.proc.poll()}")
                self.screen()
        finally:
            if self.proc.poll() is None:
                os.killpg(self.proc.pid, signal.SIGKILL)
            self.proc.wait()
        self.seconds = time.time() - t0
        return ok


def install(a):
    """a disk with the driver installed by win98rw's own DRVINST"""
    m = Machine(a, "install", a.image)
    m.put(SAY, "/SAY.COM")
    m.put(a.runner, "/RUNNER.EXE")
    mtool("mmd", "-i", f"{m.disk}{PART}", "::/DRV")
    for f in DRIVER_FILES:
        m.put(a.driver / f, f"/DRV/{f.upper()}")
    m.put(AUTOEXEC + [r"C:\WINDOWS\W32RUN C:\WINDOWS\DRVINST.EXE /F /A C:\DRV > C:\INST.TXT",
                      r"C:\SAY INSTALL DONE"], "/AUTOEXEC.BAT")
    ok = m.run("INSTALL DONE", 120)
    text = m.get("/INST.TXT").decode("latin-1") if ok else ""
    print(text)
    have = mtool("mdir", "-b", "-i", f"{m.disk}{PART}", "::/WINDOWS/SYSTEM").decode("latin-1").upper()
    missing = [f for f in DRIVER_FILES[:4] if f"/{f.upper()}" not in have]
    if not ok or missing:
        sys.exit(f"FAIL install: not in C:\\WINDOWS\\SYSTEM: {missing}")
    print(f"PASS install, {m.seconds:.0f} s")
    m.put(AUTOEXEC + [r"C:\WINDOWS\W32RUN C:\WINDOWS\SHELL.EXE", r"C:\SAY SHELL ENDED"], "/AUTOEXEC.BAT")
    # [Startup] is the last section of SHELL.INI
    m.put(m.get("/WINDOWS/SHELL.INI") + b"\r\nRunner=C:\\RUNNER.EXE\r\n", "/WINDOWS/SHELL.INI")
    return m


def pictures(log):
    """each of the 3 DirectX versions drew each scene as it should"""
    ok = True
    for dx in "678":
        for scene, crc in PICTURES.items():
            line = [s for s in log.splitlines() if s.startswith(f"D3BENCH: dx{dx} {scene}")]
            if len(line) != 1 or not line[0].endswith("crc " + crc):
                print(f"d3bench: dx{dx} {scene.strip()}: not the picture {crc}: {line}")
                ok = False
    return ok


def overlays(m):
    """the pictures of the screen have the overlay's where it should be"""
    ok = True
    for name, want in SHOWN.items():
        file = m.dir / f"{name}.ppm"
        if not file.exists():
            print(f"{m.name}: no picture of {name}")
            ok = False
            continue
        kind, size, most, data = file.read_bytes().split(b"\n", 3)
        w, h = map(int, size.split())
        got = []
        for x0, y0, part in ((w // 4, h // 4, 2), (0, 0, 4), (w * 3 // 4, h * 3 // 4, 4)):
            at = [3 * (x0 + w * i // (part * 4) + w * (y0 + h * j // (part * 4))) for j in (1, 3) for i in (1, 3)]
            got.append(tuple((data[n] > 127) + 2 * (data[n + 1] > 127) + 4 * (data[n + 2] > 127) for n in at))
        if tuple(got) != want:
            print(f"{m.name}: {name} shows {got}, should be {want}")
            ok = False
    return ok


def scene_sums(m, log):
    """Are D3DTEST's pictures those of ci/d3dsums.txt? The software device it
    compares with allows small differences; these allow none."""
    rows = re.findall(r"D3DTEST: (?:ok|FAIL) (\w+): [^\r\n]*, sum ([\da-fA-F]{8})\r*$", log, re.M)
    rows = {(scene, value.lower()) for scene, value in rows}
    sums = dict(rows)
    (m.dir / "sums.txt").write_text("".join(f"{scene} {value}\n" for scene, value in sorted(sums.items())))
    mode = 2 if m.name.endswith("_32") else 3 if m.name.endswith("_stencil") else 1
    table = [s.split() for s in Path(__file__).with_name("d3dsums.txt").read_text().splitlines() if not s.startswith("#")]
    want = {s[0]: s[mode] for s in table}
    other = want.pop("viewport_xp")
    if m.name.startswith("xp"):
        want["viewport"] = other
    wrong = sorted(scene for scene in want.keys() | sums.keys() if want.get(scene) != sums.get(scene))
    if wrong or len(rows) != len(sums):
        print(f"{m.name}: {len(wrong)} of {len(want)} pictures are not those of d3dsums.txt: {' '.join(wrong)}")
        return False
    return True


def test(a, base, name, lines, want, timeout):
    m = Machine(a, name, base.disk)
    for f in BENCH_FILES:
        m.put(a.bench / f, f"/{f}")
    m.put(lines, "/RUN.CMD")
    ok = m.run("RUN done", timeout)
    log = m.text()
    if not any(s.startswith("gdi: display driver ") and "atim6.drv," in s.lower() for s in log.splitlines()):
        print(f"{name}: win98rw did not activate ATIM6.DRV")
        ok = False
    ran = [s for s in log.splitlines() if s.startswith("RUN exit")]
    ok = ok and ran == ["RUN exit 0"] * len(lines) and all(w in log for w in want) and "FAIL" not in log
    if name == "d3dtest_8mb":
        # Check local bytes independently of the RAM-backed texture heap.
        heaps = re.findall(r"driver heap 0: flags 1, ([0-9a-f]+)-([0-9a-f]+)", log)
        ok = ok and any(int(b, 16) - int(a, 16) + 1 == 7588 * 1024 for a, b in heaps)
    if name == "d3dtest_8mb" and not ok:
        for line in log.splitlines():
            if "KiB video memory" in line or "texture uploads" in line or "driver heap " in line:
                print(f"{name}: {line}")
    if name.startswith("d3dtest"):
        ok = scene_sums(m, log) and ok
    if name == "d3bench":
        ok = pictures(log) and ok
    if name.startswith("overlay"):
        ok = overlays(m) and ok
    return name, ok, m


def main():
    if __package__:
        from .selection import select_tests
    else:
        from selection import select_tests

    p = argparse.ArgumentParser()
    tests = [
        ("ddtest16", [r"C:\DDTEST.EXE /B 16 /N 3000"], ["DDTEST: PASS, 16 bpp"], 300),
        ("ddtest32", [r"C:\DDTEST.EXE /B 32 /N 3000"], ["DDTEST: PASS, 32 bpp"], 300),
        ("gditest16", [r"C:\GDITEST.EXE /B 16 /L", r"C:\GDITEST.EXE /B 16 /N 3000 /T 30"],
         ["16 bpp", "clipped lines: 561", "GDITEST: PASS"], 300),
        ("gditest32", [r"C:\GDITEST.EXE /B 32 /L", r"C:\GDITEST.EXE /B 32 /N 3000 /T 0"],
         ["32 bpp", "clipped lines: 561", "GDITEST: PASS"], 300),
        ("gdibitmap16", [r"C:\GDITEST.EXE /B 16 /M /N 3000 /T 0"], ["the bitmap was in video memory", "GDITEST: PASS"], 300),
        ("gdiddraw", [r"C:\GDITEST.EXE /B 16 /D /N 8000 /T 0"], ["GDITEST: PASS"], 300),
        ("d3dtest", [r"C:\D3DTEST.EXE"], ["D3DTEST: PASS"], 420),
        # The HAL heap excludes the 640x480x16 primary and the 4 KiB cursor.
        ("d3dtest_8mb", [r"C:\D3DTEST.EXE /P"], ["driver heap 1: flags 1,", "textures allocated with local memory full",
                                               "full and partial texture uploads OK", "D3DTEST: PASS"], 420),
        ("d3dtest_32", [r"C:\D3DTEST.EXE /T"], ["D3DTEST: PASS"], 420),
        ("d3dtest_stencil", [r"C:\D3DTEST.EXE /D"], ["D3DTEST: PASS"], 420),
        ("d3dold", [r"C:\D3DOLD.EXE"], ["D3DOLD: PASS"], 240),
        ("d3d8test", [r"C:\D3D8TEST.EXE"], ["D3D8TEST: PASS"], 240),
        ("d3bench", [r"C:\D3BENCH.EXE /E /F 4"], ["D3BENCH: done, 0 failed"], 420),
        ("gltest16", [r"C:\GLTEST.EXE /B 16"], ["ATIM6GL", "16 bpp", "GLTEST: PASS"], 240),
        ("gltest32", [r"C:\GLTEST.EXE /B 32"], ["ATIM6GL", "32 bpp", "GLTEST: PASS"], 240),
        ("gltest16s", [r"C:\GLTEST.EXE /B 16 /S"], ["ATIM6GL", "16 bpp", "GLTEST: PASS"], 240),
        ("gltest32s", [r"C:\GLTEST.EXE /B 32 /S"], ["ATIM6GL", "32 bpp", "GLTEST: PASS"], 240),
        ("overlay16", [r"C:\OVTEST.EXE /B 16 /S 3000"], ["OVTEST: PASS"], 240),
        ("overlay32", [r"C:\OVTEST.EXE /B 32 /S 3000"], ["OVTEST: PASS"], 240),
        ("dosvga", [r"C:\DOSVGA.COM", r"C:\DOSVGA.COM /F", r"C:\DOSVGA.COM", r"C:\DDTEST.EXE /B 16 /N 500"],
         ["DOSVGA: PASS", "DDTEST: PASS"], 180),
        ("haltest", [r"C:\TESTS\HALTEST.EXE /T"], ["checks: PASS"], 600),
    ]
    a, tests = select_tests(p, tests, ("qemu", "image", "runner", "driver", "bench", "out"))
    base = install(a)
    failed = 0
    with ThreadPoolExecutor(min(len(tests), os.cpu_count() or 1)) as pool:
        for name, ok, m in pool.map(lambda t: test(a, base, *t), tests):
            print(f"\n{'PASS' if ok else 'FAIL'} {name}, {m.seconds:.0f} s")
            log = m.text().splitlines()
            show = [s for s in log if s.startswith(("RUN", "DOSVGA", "DDTEST", "GDITEST", "HALTEST", "D3DTEST: PASS", "D3DOLD: PASS", "D3D8TEST: PASS", "D3BENCH", "OVTEST", "GLTEST")) or "FAIL" in s or "PANIC" in s]
            print("\n".join("  " + s for s in (show[-40:] if ok or show else log[-60:])))
            failed += not ok
            m.disk.unlink()
    base.disk.unlink()
    return failed > 0


if __name__ == "__main__":
    sys.exit(main())
