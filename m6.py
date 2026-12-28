#!/usr/bin/env python3
"""Local builds use the same Makefiles, binary checks and ZIPs as GitHub Actions."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
BUILD = Path("driver/build")
PY = sys.executable
WIN = os.name == "nt"
XP = ["make", "sed", "i686-w64-mingw32-gcc"] + (["sh.exe"] if WIN else [])
FULL = XP + ["gcc", "i686-w64-mingw32-dlltool", "wcc", "wcc386", "wasm", "wlink", "wlib", "wrc"]


def prerequisites(action):
    verbose = action == "doctor"
    tools = ["gcc"] if action == "host" else XP if action == "xp" else FULL
    missing = []
    for tool in tools:
        path = shutil.which(tool)
        if not path:
            missing.append(tool)
        elif verbose:
            print(f"{tool:25} {path}")
    if action not in ("host", "xp"):
        watcom = os.environ.get("WATCOM")
        if not watcom or not (Path(watcom) / "h/win/windows.h").is_file():
            missing.append("WATCOM (Open Watcom root)")
        for src in ("ddk/dibeng.lbc", "fixlink/fixlink.c"):
            if not (Path("reference/vmdisp9x") / src).is_file():
                missing.append("git submodule update --init --recursive reference/vmdisp9x")
                break
    if missing:
        sys.exit("Missing prerequisites:\n  " + "\n  ".join(missing))
    if verbose:
        print("Full build prerequisites found. Guest tools and images not checked.")


def run(*args):
    print("+", " ".join(map(str, args)), flush=True)
    subprocess.run(args, check=True, stdin=subprocess.DEVNULL)


def host():
    # No driver toolchain, checkout of submodules or guest disk needed.
    for src in [Path(__file__), *Path("ci").glob("*.py")]:
        compile(src.read_bytes(), str(src), "exec")
    with tempfile.TemporaryDirectory() as tmp:
        test = Path(tmp) / ("lines.exe" if WIN else "lines")
        run("gcc", "-O2", "-Wall", "-Wextra", "-Werror", "ci/lines.c", "-o", test)
        run(test)
    run(PY, "-B", "-m", "unittest", "discover", "-s", "ci")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["doctor", "list", "host", "xp", "check", "package"],
                        help="check tools, list guest cases, run host tests, build XP only, check both drivers, or build both ZIPs")
    parser.add_argument("-j", type=int, default=2, help="parallel make jobs")
    parser.add_argument("--rebuild", action="store_true", help="force make to rebuild without deleting build/")
    args = parser.parse_args()
    if args.j < 1:
        parser.error("-j must be positive")
    os.chdir(ROOT)
    if args.action == "list":
        for script in ("ci/emutest.py", "ci/xptest.py"):
            run(PY, "-B", script, "--list")
        return
    prerequisites(args.action)
    if args.action == "doctor":
        return
    if args.action != "xp":
        host()
    if args.action == "host":
        return

    make = ["make", f"-j{args.j}"]
    if args.rebuild:
        make.append("-B")
    if WIN:
        make.append("SHELL=sh.exe")
        # w64devkit keeps DDK headers next to bin, unlike Debian MinGW.
        ddk = Path(shutil.which("i686-w64-mingw32-gcc")).parent.parent / "include/ddk"
        if (ddk / "video.h").is_file():
            make.append("DDK=" + ddk.as_posix())
    xp = args.action == "xp"
    run(*make, "-C", "driver", "xp" if xp else "all")
    run(PY, "ci/checkdrv.py", BUILD, *(["--xp"] if xp else []))
    if args.action == "package":
        run(*make, "-C", "bench", "all", "runners")
        run(PY, "ci/package.py", BUILD / "atim6.zip")
        run(PY, "ci/package.py", "--xp", BUILD / "atim6xp.zip")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        sys.exit(error.returncode)
