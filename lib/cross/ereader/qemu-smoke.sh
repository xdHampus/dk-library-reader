#!/usr/bin/env bash
#
# Smoke-test a Nix-built libbiblo_lua.so under qemu-arm, inside the LuaJIT
# of the KOReader release it was linked against:
#
#   lib/cross/ereader/qemu-smoke.sh kindlepw2
#   lib/cross/ereader/qemu-smoke.sh kindlehf
#   lib/cross/ereader/qemu-smoke.sh kobo
#
# Runs lib/cross/kobo/smoke.lua: load the module, live HTTPS to Biblo
# (anonymous) and the offline demo patron. It catches load failures, missing
# symbols and TLS problems; it does not test KOReader's UI or the device's
# own glibc (the build's symbol-version check covers that).
set -euo pipefail

TARGET="${1:?usage: qemu-smoke.sh kobo|kindlepw2|kindlehf}"
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
WORK="${WORKDIR:-$(mktemp -d)}"

LIB=$(nix build --no-link --print-out-paths "$ROOT#$TARGET-lib")
SDK=$(nix eval --raw "$ROOT#$TARGET-lib.libresslSdk.outPath")
VER=$(nix eval --raw "$ROOT#$TARGET-lib.libresslSdk.runtimeBaseline.koreaderVersion")
TC=$(nix build --no-link --print-out-paths "$ROOT#$TARGET-lib.toolchain")
ZIP=$(nix store prefetch-file --json \
    "https://github.com/koreader/koreader/releases/download/$VER/koreader-$TARGET-$VER.zip" \
    | sed -n 's/.*"storePath":"\([^"]*\)".*/\1/p')
: "$SDK"

# A newer ARM glibc hosts the test: old toolchain loaders can't always run
# KOReader's release binaries under qemu. Soft-float targets need an armel
# glibc, hard-float ones armhf.
case "$TARGET" in
    kindlepw2) GLIBC=$(nix build --no-link --print-out-paths 'nixpkgs#pkgsCross.armv5tel-multiplatform.glibc^out') ;;
    *)         GLIBC=$(nix build --no-link --print-out-paths 'nixpkgs#pkgsCross.armv7l-hf-multiplatform.glibc^out') ;;
esac

rm -rf "$WORK/koreader" "$WORK/qroot" "$WORK/mod"
mkdir -p "$WORK/qroot/lib" "$WORK/mod"
unzip -q "$ZIP" 'koreader/luajit' 'koreader/libs/*' 'koreader/data/ca-bundle.crt' -d "$WORK"
cp -L "$GLIBC"/lib/*.so* "$WORK/qroot/lib/"
cp -L "$WORK/koreader/libs/libstdc++.so.6" "$WORK/koreader/libs/libssl.so.60" \
      "$WORK/koreader/libs/libcrypto.so.57" "$WORK/qroot/lib/"
cp -L "$(find "$TC" -name libgcc_s.so.1 | head -1)" "$WORK/qroot/lib/"
cp -L "$LIB/lib/libbiblo_lua.so" "$WORK/mod/"
chmod -R u+w "$WORK"

echo "== $TARGET: $(basename "$LIB") in KOReader $VER"
exec nix shell nixpkgs#qemu --command env \
    BIBLO_CA_BUNDLE="$WORK/koreader/data/ca-bundle.crt" \
    BIBLO_MOCK_DIR="$ROOT/lib/mock" \
    LD_LIBRARY_PATH="$WORK/qroot/lib" \
    LUA_CPATH="$WORK/mod/?.so" \
    qemu-arm -L "$WORK/qroot" "$WORK/koreader/luajit" "$ROOT/lib/cross/kobo/smoke.lua"
