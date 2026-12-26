#!/usr/bin/env bash
# watcom.sh DIR: the pinned Open Watcom snapshot, only the parts the builds use
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/versions.env"
out=$1
[[ -f $out/.sha256 && $(cat "$out/.sha256") == "$OW_SHA256" ]] && exit 0
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -fsSL --retry 3 -o "$tmp/ow.tar.xz" "$OW_URL"
echo "$OW_SHA256  $tmp/ow.tar.xz" | sha256sum -c --quiet -
mkdir -p "$out"
tar xJf "$tmp/ow.tar.xz" -C "$out" ./binl64 ./h ./lib286 ./lib386
echo "$OW_SHA256" > "$out/.sha256"
