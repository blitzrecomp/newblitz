#!/bin/bash
# The software recorder's two libraries (src/main/recorder_soft.cpp, docs/RECORDER.md): x264 (H.264; GPL 2 or later) and
# vo-aacenc (AAC; Apache 2.0), as static libraries in build/recorder_deps/<target>/{include,lib}.
#   tools/recorder_deps.sh ps5 | mac
# The PS5 has no libm or libpthread of its own (its C library has both): empty ones answer x264's -lm.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
T="${1:?ps5 or mac}" D="$ROOT/build/recorder_deps"
OUT="$D/$T"
[ -f "$OUT/lib/libx264.a" ] && [ -f "$OUT/lib/libvo-aacenc.a" ] && exit 0
mkdir -p "$D" "$OUT/lib" "$OUT/include"
get() {  # name url sha256
    [ -f "$D/$1" ] || curl -fsSL -o "$D/$1" "$2"
    echo "$3  $D/$1" | shasum -a 256 -c - >/dev/null || { echo "$1: not the file expected (checksum)"; exit 1; }
}
# The stable branch at commit b35605ac.
get x264.tar.bz2 https://code.videolan.org/videolan/x264/-/archive/b35605ace3ddf7c1a5d67a2eb553f034aef41d55/x264-stable.tar.bz2 740126cb48549ca4e2f09b4ae13beed592d5b54744044e38f28662fd96d0ba56
get vo-aacenc.tar.gz https://github.com/mstorsjo/vo-aacenc/archive/refs/tags/v0.1.3.tar.gz ae38610405f862237f6c70360c406297cc4222abf82e86722c505ba74b53a97d
W="$D/work-$T"; rm -rf "$W"; mkdir -p "$W/x264" "$W/aac"
tar xjf "$D/x264.tar.bz2" -C "$W/x264" --strip-components 1
tar xzf "$D/vo-aacenc.tar.gz" -C "$W/aac" --strip-components 1
J=6
X=(--enable-static --enable-pic --disable-cli --disable-opencl --bit-depth=8 --chroma-format=420 --disable-avs --disable-swscale --disable-lavf --disable-ffms --disable-gpac --disable-lsmash --prefix="$OUT")
if [ "$T" = ps5 ]; then
    get nasm.tar.xz https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/nasm-2.16.03.tar.xz 1412a1c760bbd05db026b6c0d1657affd6631cd0a63cddb6f73cc6d4aa616148
    if [ ! -x "$D/nasm/nasm" ]; then  # x264's x86 assembly; built here, not installed
        mkdir -p "$D/nasm"; tar xJf "$D/nasm.tar.xz" -C "$D/nasm" --strip-components 1
        (cd "$D/nasm" && ./configure -q && nice make -s -j$J nasm) >"$D/nasm.log" 2>&1
    fi
    export PS5_PAYLOAD_SDK="$ROOT/build/ps5/sdk-m" LLVM_CONFIG=/opt/homebrew/opt/llvm/bin/llvm-config
    B="$PS5_PAYLOAD_SDK/bin"
    export CC="$B/prospero-clang" AR="$B/prospero-ar" RANLIB="$B/llvm-ranlib" STRIP="$B/llvm-strip" AS="$D/nasm/nasm"
    for l in m pthread; do "$AR" rc "$W/lib$l.a"; done
    X+=(--host=x86_64-freebsd --extra-ldflags="-L$W")
    CFL=(-O2 -fPIC)
else
    export CC="clang" AR=ar RANLIB=ranlib
    X+=(--extra-cflags="-mmacosx-version-min=13.0" --extra-asflags="-mmacosx-version-min=13.0" --extra-ldflags="-mmacosx-version-min=13.0")
    CFL=(-O2 -fPIC -mmacosx-version-min=13.0)
fi
(cd "$W/x264" && ./configure "${X[@]}" && nice make -s -j$J lib-static && make -s install-lib-static) >"$D/x264-$T.log" 2>&1 || { tail -20 "$D/x264-$T.log"; tail -15 "$W/x264/config.log"; exit 1; }
cd "$W/aac"
rm -rf o; mkdir o
for f in common/cmnMemory.c aacenc/basic_op/*.c aacenc/src/*.c; do
    "$CC" "${CFL[@]}" -w -Iaacenc/inc -Iaacenc/basic_op -Icommon/include -c "$f" -o "o/$(basename "$f" .c).o"
done
"$AR" rcs "$OUT/lib/libvo-aacenc.a" o/*.o
cp common/include/*.h "$OUT/include/"
grep -E "^(asm|platform|bit depth):" "$D/x264-$T.log" || true
rm -rf "$W"
ls -l "$OUT/lib"
