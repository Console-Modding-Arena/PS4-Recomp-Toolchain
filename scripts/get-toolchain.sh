#!/usr/bin/env bash
# Download the pinned PS4 toolchain bundle (a release of this repo), check its SHA-256 and unpack it.
#   get-toolchain.sh <dir>      -> <dir>/ps4-toolchain, then: . <dir>/ps4-toolchain/env.sh
# Refuses to touch an existing <dir>/ps4-toolchain: delete it yourself to reinstall.
set -euo pipefail

# The bundle the WWE All Stars port was verified on hardware with. Bump both together.
TAG=ps4-toolchain-6163727
SHA=9c9b04609e159136cdaf559e3364b6352572a91c37df1382cb0577c6e278ff34
URL="https://github.com/Console-Modding-Arena/PS4-Recomp-Toolchain/releases/download/$TAG/ps4-toolchain.tar.gz"

die() { echo "!! $*" >&2; exit 1; }
[ $# -eq 1 ] || die "usage: $0 <dir>"
for t in curl sha256sum tar; do command -v "$t" >/dev/null || die "needs $t"; done

dir="$1"; dest="$dir/ps4-toolchain"
[ -e "$dest" ] && die "$dest exists; delete it to reinstall"
mkdir -p "$dir"

part="$dir/ps4-toolchain.tar.gz.part"
trap 'rm -f "$part"' EXIT
echo "downloading $TAG ..."
curl -fL --retry 3 -o "$part" "$URL" || die "download failed: $URL"
echo "$SHA  $part" | sha256sum -c --quiet - || die "checksum mismatch: the download is not the pinned bundle"

tmp="$dir/.ps4-toolchain.unpack"; rm -rf "$tmp"; mkdir "$tmp"
tar -xzf "$part" -C "$tmp" || { rm -rf "$tmp"; die "unpack failed"; }
[ -f "$tmp/ps4-toolchain/env.sh" ] || { rm -rf "$tmp"; die "bundle has no env.sh"; }
mv "$tmp/ps4-toolchain" "$dest" && rmdir "$tmp"

command -v /usr/lib/llvm-22/bin/clang >/dev/null || echo "note: clang 22 not found; run scripts/install-clang22.sh"
echo "ok: . \"$dest/env.sh\""
