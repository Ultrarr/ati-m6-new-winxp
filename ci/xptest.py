#!/usr/bin/env python3
"""Runs the driver for Windows XP on ReactOS, a free system that loads it, in
QEMU: Radeon 7000 (the M6 for desktops), 16 MB, with the model from tools/qemu.

  xptest.py --qemu DIR/qemu-system-i386 --iso reactos-live.iso --run XPRUN.EXE
            --driver driver/build --bench bench --out DIR [--only NAMES]

Each test gets a live CD of its own with the driver already in the registry,
and XPRUN.EXE in the place of its setup program, before the desktop starts. What the driver, the tests and the
kernel say comes through the serial port. Needs 7z, genisoimage, hivexregedit.
Exit code 1: a test failed; its log and a picture of the screen stay in --out.
"""
import argparse
import os
import shutil
import signal
import socket
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

if __package__:
    from .emutest import overlays, scene_sums
    from .selection import select_tests
else:
    from emutest import overlays, scene_sums
    from selection import select_tests

VIDEO = "{4D36E968-E325-11CE-BFC1-08002BE10318}"
SERVICE = r"[\ControlSet001\Services\atim6mp"


def registry(w, h, bpp):
    """the lines of atim6xp.inf that a system without an installation needs"""
    system = ["Windows Registry Editor Version 5.00", "",
              r"[\ControlSet001\Control\CriticalDeviceDatabase\PCI#VEN_1002&DEV_5159]",
              '"Service"="atim6mp"', f'"ClassGUID"="{VIDEO}"', "",
              SERVICE + "]", '"ErrorControl"=dword:00000000', '"Group"="Video"',
              r'"ImagePath"="system32\\drivers\\atim6mp.sys"', '"Start"=dword:00000003', '"Type"=dword:00000001', "",
              SERVICE + r"\Video]", '"Service"="atim6mp"', "",
              SERVICE + r"\Device0]", '"Device Description"="ATI Radeon 7000 (atim6xp)"',
              '"InstalledDisplayDrivers"=hex(7):' + ",".join(f"{b:02x}" for b in "atim6xp\0\0".encode("utf-16le")),
              '"VgaCompatible"=dword:00000000', f'"DefaultSettings.XResolution"=dword:{w:08x}',
              f'"DefaultSettings.YResolution"=dword:{h:08x}', f'"DefaultSettings.BitsPerPel"=dword:{bpp:08x}', "",
              r"[\Setup]", r'"CmdLine"="X:\\XPRUN.EXE"', ""]
    return system


# what XPTEST's pointers look like in the middle of their quarters
UNDER = (0x20, 0x40, 0x60)
POINTERS = {"mono": ((0, 0, 0), (255, 255, 255), tuple(255 - c for c in UNDER), UNDER),
            "color": ((255, 0, 0), (0, 255, 0), (0, 0, 255), UNDER),
            "alpha": ((255, 0, 0), (0, 255, 0), (0x10, 0x20, 0xAF), UNDER)}


def wrong_pointer(ppm, want):
    """what is wrong with it, or nothing; 16 bpp rounds the colours"""
    if not ppm.exists():
        return "no picture"
    kind, size, _, data = ppm.read_bytes().split(b"\n", 3)
    w = int(size.split()[0])
    for (x, y), color in zip(((104, 104), (120, 104), (104, 120), (120, 120)), want):
        got = tuple(data[(y * w + x) * 3:][:3])
        if max(abs(a - b) for a, b in zip(got, color)) > 8:
            return f"at {x},{y} is {got}, want {color}"
    return ""


class Machine:
    def __init__(self, a, name, mode, lines):
        self.a, self.name = a, name
        self.dir = (a.out / name).resolve()
        shutil.rmtree(self.dir, ignore_errors=True)
        self.dir.mkdir(parents=True)
        self.log = self.dir / "serial.log"
        tree = self.dir / "cd"
        shutil.copytree(a.tree, tree, copy_function=os.link)
        root = tree / "reactos"
        hive = root / "system32/config/system"
        data = hive.read_bytes()
        hive.unlink()                       # it is a link
        hive.write_bytes(data)
        reg = self.dir / "system.reg"
        reg.write_text("\n".join(registry(*mode)) + "\n")
        subprocess.run(["hivexregedit", "--merge", hive, reg], check=True)
        shutil.copy(a.driver / "atim6mp.sys", root / "system32/drivers/atim6mp.sys")
        # the build that lets XPDD and XPD3D in; the others get what people install
        shutil.copy(a.driver / ("test" if name.startswith(("xp_dd", "xp_d3d", "xp_gl")) else "") / "atim6xp.dll", root / "system32/atim6xp.dll")
        # OpenGL: what atim6xp.inf writes for OPENGL32.DLL
        shutil.copy(a.driver / "atim6ogl.dll", root / "system32/atim6ogl.dll")
        hive = root / "system32/config/software"
        data = hive.read_bytes()
        hive.unlink()
        hive.write_bytes(data)
        reg.write_text("\n".join(["Windows Registry Editor Version 5.00", "",
                                  r"[\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers]", "",
                                  r"[\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\ATIM6XP]", '"Dll"="atim6ogl.dll"',
                                  '"Version"=dword:00000002', '"DriverVersion"=dword:00000001', '"Flags"=dword:00000001', ""]))
        subprocess.run(["hivexregedit", "--merge", hive, reg], check=True)
        shutil.copy(a.run, tree / "XPRUN.EXE")
        for f in a.bench.glob("*.EXE"):
            shutil.copy(f, tree / f.name)
        (tree / "RUN.CMD").write_bytes("".join(s + "\r\n" for s in lines).encode("ascii"))
        ini = (tree / "freeldr.ini").read_text()
        # ReactOS 0.4.16 combines setup and live boot on one disc.
        debug = "LiveImg_Debug" if "[LiveImg_Debug]" in ini else "LiveCD_Debug"
        (tree / "freeldr.ini").unlink()
        (tree / "freeldr.ini").write_text("\n".join(
            "DefaultOS=" + debug if s.startswith("DefaultOS=") else "TimeOut=0" if s.startswith("TimeOut=") else s
            for s in ini.splitlines()) + "\n")
        self.iso = self.dir / "cd.iso"
        subprocess.run(["genisoimage", "-quiet", "-o", self.iso, "-iso-level", "4", "-V", "ReactOS", "-b",
                        "loader/isoboot.bin", "-c", "boot.catalog", "-hide", "boot.catalog", "-no-emul-boot",
                        "-boot-load-size", "4", tree], check=True)
        shutil.rmtree(tree)

    def text(self):
        return self.log.read_bytes().decode("latin-1") if self.log.exists() else ""

    def monitor(self, command, wait=0.3):
        try:
            with socket.socket(socket.AF_UNIX) as m:
                m.settimeout(10)
                m.connect(str(self.dir / "mon"))
                m.sendall(f"{command}\n".encode())
                time.sleep(wait)
        except OSError as e:
            print(f"{self.name}: the emulator did not take '{command}': {e}")

    def screen(self, name="screen"):
        self.monitor(f"screendump {self.dir}/{name}.ppm", 1)

    def ask_debugger(self, question):
        """the kernel has stopped in its debugger; the answer goes to the log"""
        for key in [*question, "ret"]:
            self.monitor(f"sendkey {key}")
        time.sleep(1)

    def boot(self, end, timeout):
        """until the log has the text END; False: it did not come"""
        with open(self.dir / "qemu.out", "wb") as out:
            proc = subprocess.Popen(
                [self.a.qemu.resolve(), "-L", "/usr/share/qemu", "-L", "/usr/share/seabios", "-cpu", "pentium3", "-m", "256",
                 "-display", "none", "-no-reboot", "-nic", "none", "-serial", f"file:{self.log}",
                 "-vga", "none", "-device", "ati-vga,model=rv100,vgamem_mb=16,guest_hwcursor=true",
                 "-monitor", f"unix:{self.dir}/mon,server,nowait", "-d", "guest_errors,unimp",
                 "-cdrom", self.iso, "-boot", "d"],
                stdout=out, stderr=out, stdin=subprocess.DEVNULL, start_new_session=True)
        t0, ok, looks = time.time(), False, 0
        try:
            while time.time() - t0 < timeout and proc.poll() is None:
                time.sleep(0.5)
                log = self.text()
                shown = [s.split("LOOK ")[1].split()[0] for s in log.splitlines() if "LOOK " in s]
                if len(shown) > looks:      # it stays for 3 seconds
                    looks = len(shown)
                    time.sleep(0.5)         # the overlay changes with the next blank, after the text
                    self.screen(shown[-1])
                if "kdb:>" in log:
                    self.ask_debugger("bt")
                    break
                if end in log:
                    ok = True
                    break
            self.screen()
            if not ok:
                print(f"{self.name}: no '{end}' after {time.time() - t0:.0f} s, emulator exit code {proc.poll()}")
        finally:
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
        self.seconds = time.time() - t0
        self.iso.unlink()
        return ok


def test(a, name, mode, lines, want):
    m = Machine(a, name, mode, lines)
    ok = m.boot("RUN done", a.timeout)
    log = m.text()
    model = [s for s in (m.dir / "qemu.out").read_text(errors="replace").splitlines() if "r100" in s]
    if model:
        print(f"{name}: the model of the chip complains {len(model)} times: {model[0]}")
    for s in [s.split()[-1] for s in log.splitlines() if "LOOK " in s]:
        why = s in POINTERS and wrong_pointer(m.dir / f"{s}.ppm", POINTERS[s])
        if why:
            print(f"{name}: pointer {s}: {why}")
            ok = False
    if name.startswith("xp_dd"):
        ok = overlays(m) and ok
    if name.startswith("xp_d3d"):
        ok = scene_sums(m, log) and ok
    ran = [s for s in log.splitlines() if "RUN exit" in s]
    ok = (ok and len(ran) == len(lines) and all(s.rstrip().endswith("RUN exit 0") for s in ran) and
          all(w in log for w in want) and "FAIL" not in log and not model)
    return name, ok, m


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--timeout", type=int, default=300, help="seconds for a test")

    small, wide = (640, 480), (1024, 768)
    tests = [
        ("xp_gdi16", (*wide, 16), ["GDITEST.EXE /L", "GDITEST.EXE /N 3000 /T 30"],
         ["1024x768, 16 bpp", "clipped lines: 561", "GDITEST: PASS"]),
        ("xp_gdi32", (*wide, 32), ["GDITEST.EXE /L", "GDITEST.EXE /N 400 /E 1 /T 0"],
         ["1024x768, 32 bpp", "clipped lines: 561", "GDITEST: PASS"]),
        ("xp_rest16", (*wide, 16), ["XPTEST.EXE"], ["1024x768, 16 bpp", "LOOK color", "XPTEST: PASS"]),
        ("xp_rest32", (*small, 32), ["XPTEST.EXE"], ["640x480, 32 bpp", "LOOK alpha", "XPTEST: PASS"]),
        ("xp_dd16", (*wide, 16), ["XPDD.EXE /N 3000"], ["1024x768, 16 bpp", "XPDD: PASS"]),
        ("xp_dd32", (*small, 32), ["XPDD.EXE /N 3000"], ["640x480, 32 bpp", "XPDD: PASS"]),
        ("xp_d3d", (*small, 16), ["XPD3D.EXE"], ["D3DTEST: PASS"]),
        ("xp_d3d_32", (*small, 32), ["XPD3D.EXE /T"], ["D3DTEST: PASS"]),
        ("xp_d3d_stencil", (*small, 16), ["XPD3D.EXE /D"], ["D3DTEST: PASS"]),
        ("xp_gl16", (*small, 16), ["GLTEST.EXE /B 16"], ["ATIM6GL", "16 bpp", "GLTEST: PASS"]),
        ("xp_gl32", (*small, 32), ["GLTEST.EXE /B 32"], ["ATIM6GL", "32 bpp", "GLTEST: PASS"]),
        ("xp_gl16s", (*small, 16), ["GLTEST.EXE /B 16 /S"], ["ATIM6GL", "16 bpp", "GLTEST: PASS"]),
        ("xp_glwin", (*wide, 16), ["XPGL.EXE"], ["ATIM6GL", "XPGL: PASS"]),
    ]
    a, tests = select_tests(p, tests, ("qemu", "iso", "run", "driver", "bench", "out"))
    a.out.mkdir(parents=True, exist_ok=True)
    a.tree = a.out / "tree"
    shutil.rmtree(a.tree, ignore_errors=True)
    subprocess.run(["7z", "x", "-y", f"-o{a.tree}", a.iso], check=True, stdout=subprocess.DEVNULL)
    shutil.rmtree(a.tree / "[BOOT]", ignore_errors=True)
    failed = 0
    with ThreadPoolExecutor(min(len(tests), os.cpu_count() or 1)) as pool:
        for name, ok, m in pool.map(lambda t: test(a, *t), tests):
            print(f"\n{'PASS' if ok else 'FAIL'} {name}, {m.seconds:.0f} s")
            log = m.text().splitlines()
            show = [s for s in log if any(k in s for k in ("RUN ", "TEST: ", "XPDD: ", "XPGL: ", "FAIL", "Fatal", "atim6"))]
            print("\n".join("  " + s for s in (show[-40:] if ok or show else log[-60:])))
            failed += not ok
    shutil.rmtree(a.tree)
    return failed > 0


if __name__ == "__main__":
    sys.exit(main())
