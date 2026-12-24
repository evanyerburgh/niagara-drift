#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# The app's compiler: the open pi32v2 LLVM (github.com/jvitkauskas/pi32v2-llvm, Apache-2.0 with LLVM exceptions), one
# fixed release, checked against its SHA-256 before it's unpacked.
#   tools/get_open_toolchain.sh        -> ~/.pi32v2-llvm/pi32v2-llvm-VERSION-PLATFORM (tools/build.py looks there)
# Another version is another build: the same sound shown again, the build's checks and the heavy test on the FM-1 before
# VERSION moves (the sums: the release's SHA256SUMS).
set -eu
VERSION=23.1.8-4
case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)               P=macos-arm64 SHA=7df79600c0602c64af6ee89ba30d21c451a7fa846f5ecb67397a139c49837e0b ;;
    Darwin-x86_64)              P=macos-x64   SHA=f42e9b5638eed03d5dc7aa3b75d4f8f07a0168eb263e9709e9334453ee5c2e7a ;;
    Linux-x86_64)               P=linux-x64   SHA=9139a1a850f2af8a25539ebe57a7aa9e8c43c4de681c036d83037bd9eac4d9f4 ;;
    Linux-aarch64|Linux-arm64)  P=linux-arm64 SHA=f8d127504a9abd9850d51e9192efca71a29fb7cf8cab978ae16157300a216bf4 ;;
    *) echo "get_open_toolchain: no build of the compiler for $(uname -s) $(uname -m)" >&2; exit 1 ;;
esac
DEST="$HOME/.pi32v2-llvm"
NAME="pi32v2-llvm-$VERSION-$P"
if [ -x "$DEST/$NAME/bin/clang" ]; then
    echo "get_open_toolchain: $NAME is there already"
    exit 0
fi
mkdir -p "$DEST"
TMP="$(mktemp -d "$DEST/.get.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
curl -fL --retry 3 -o "$TMP/$NAME.tar.xz" \
    "https://github.com/jvitkauskas/pi32v2-llvm/releases/download/pi32v2-$VERSION/$NAME.tar.xz"
if command -v sha256sum >/dev/null 2>&1; then GOT="$(sha256sum "$TMP/$NAME.tar.xz")"; else GOT="$(shasum -a 256 "$TMP/$NAME.tar.xz")"; fi
if [ "${GOT%% *}" != "$SHA" ]; then
    echo "get_open_toolchain: $NAME.tar.xz has SHA-256 ${GOT%% *}, not $SHA: not unpacked" >&2
    exit 1
fi
tar -xJf "$TMP/$NAME.tar.xz" -C "$TMP"
mv "$TMP/$NAME" "$DEST/$NAME"
"$DEST/$NAME/bin/clang" --version | head -1
