#!/usr/bin/env bash
# The build's tools on Linux (GitHub Actions' ubuntu runners, or any x86-64 Linux):
#   toolchain/OpenOrbis/PS4Toolchain   OpenOrbis PS4 Toolchain (headers, libraries, create-fself, PkgTool)
#   toolchain/zig/zig                  Zig (its clang and lld), from PyPI's ziglang package
#   toolchain/openssl11                OpenSSL 1.1 for PkgTool.Core (a .NET 3.1 program: newer OpenSSL does not load)
#   third_party/qrcodegen, sdefl       the two small C libraries the app includes (CREDITS.md)
# Everything is downloaded at pinned versions; a folder already there is kept (the workflow caches toolchain/).
# Afterwards: export LD_LIBRARY_PATH="$PWD/toolchain/openssl11" and run python3 build_chat.py.
set -euo pipefail
cd "$(dirname "$0")/../.."
ROOT=$PWD
TC=$ROOT/toolchain
mkdir -p "$TC" third_party

OO_URL=https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/v0.5.4/toolchain-llvm-18.tar.gz
ZIG_VERSION=0.13.0
OPENSSL_TAG=OpenSSL_1_1_1w
QR_COMMIT=9a217d443937f60cc56c1458c39a211d7f2d3af5
SDEFL_COMMIT=5a3f3aba052e63ffae8eb0214c6bb8ffffedea3c

if [ ! -x "$TC/OpenOrbis/PS4Toolchain/bin/linux/PkgTool.Core" ]; then
  echo "== OpenOrbis PS4 Toolchain"
  curl -fsSL "$OO_URL" | tar xz -C "$TC"
fi

if [ ! -x "$TC/zig/zig" ]; then
  echo "== Zig $ZIG_VERSION"
  python3 -m pip install --quiet --target "$TC/zig-py" "ziglang==$ZIG_VERSION"
  mkdir -p "$TC/zig"
  ln -sf "$TC/zig-py/ziglang/zig" "$TC/zig/zig"
fi

if [ ! -e "$TC/openssl11/libssl.so.1.1" ]; then
  echo "== OpenSSL 1.1 (for PkgTool.Core)"
  tmp=$(mktemp -d)
  git clone -q --depth 1 --branch "$OPENSSL_TAG" https://github.com/openssl/openssl "$tmp/openssl"
  (cd "$tmp/openssl" && ./config shared no-tests >/dev/null && make -j"$(nproc)" build_libs >/dev/null)
  mkdir -p "$TC/openssl11"
  cp -a "$tmp/openssl"/libssl.so* "$tmp/openssl"/libcrypto.so* "$TC/openssl11/"
  rm -rf "$tmp"
fi

fetch() {   # repo commit dest files...
  local repo=$1 commit=$2 dest=$3; shift 3
  local tmp; tmp=$(mktemp -d)
  git -C "$tmp" init -q && git -C "$tmp" remote add origin "https://github.com/$repo"
  git -C "$tmp" fetch -q --depth 1 origin "$commit" && git -C "$tmp" checkout -q FETCH_HEAD
  mkdir -p "$dest"
  for f in "$@"; do cp "$tmp/$f" "$dest/"; done
  rm -rf "$tmp"
}
[ -f third_party/qrcodegen/qrcodegen.c ] || fetch nayuki/QR-Code-generator "$QR_COMMIT" third_party/qrcodegen c/qrcodegen.c c/qrcodegen.h
[ -f third_party/sdefl/sinfl.h ] || fetch vurtun/lib "$SDEFL_COMMIT" third_party/sdefl sdefl.h sinfl.h

echo "== ready: GARLIC_TOOLCHAIN=$TC LD_LIBRARY_PATH=$TC/openssl11"
