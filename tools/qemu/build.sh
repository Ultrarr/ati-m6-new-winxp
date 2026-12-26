#!/usr/bin/env bash
# build.sh DIR: QEMU 8.2.2 (only the i386 system emulator) with the test
# model of the Radeon in it, as DIR/qemu-system-i386. Ubuntu 24.04 needs
# ninja-build pkg-config libglib2.0-dev libpixman-1-dev python3-venv.
# The ROMs come from the packages seabios and qemu-system-data.
#
# QEMU is under the GPL, and so are ati_r100.c and ati-hooks.patch here;
# nothing of them goes into the driver.
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
mkdir -p "$1"
out=$(cd -- "$1" && pwd)
src=$(mktemp -d)
trap 'rm -rf "$src"' EXIT
cd "$src"
curl -fsSL --retry 3 -o qemu.tar.xz http://archive.ubuntu.com/ubuntu/pool/main/q/qemu/qemu_8.2.2+ds.orig.tar.xz
echo "5e692dd20950a819ff6550cd3974e00319a93f47c0a15f808c58df1a9e4d2478  qemu.tar.xz" | sha256sum -c --quiet -
tar xf qemu.tar.xz
cd qemu-8.2.2
# Ubuntu's archive is without the wheels and without the EFI firmware
mkdir -p python/wheels build
python3 -m pip download -q --no-deps -d python/wheels meson==1.2.3
sed -i '2s/.*/if false/' pc-bios/meson.build
cp "$here/ati_r100.c" hw/display/
patch -p1 < "$here/ati-hooks.patch"
cd build
../configure --target-list=i386-softmmu --disable-docs --disable-werror --disable-install-blobs \
    --without-default-features --enable-tcg --enable-pixman --enable-vnc > configure.log
ninja qemu-system-i386 > ninja.log || { tail -40 ninja.log; exit 1; }
strip -o "$out/qemu-system-i386" qemu-system-i386
"$out/qemu-system-i386" --version | head -1
