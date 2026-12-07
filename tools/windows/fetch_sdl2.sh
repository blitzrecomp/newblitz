#!/bin/bash
# SDL2 for the Windows build: 2.32.10 (team, 2026-12-05), in place of RT64's bundled 2.26.3 (lib/rt64's
# mupen64plus-win32-deps), whose controller handling crashed in SDL_PollEvent when a PS5 pad was unplugged and plugged in
# again (crash report 2026-12-04, Windows 1.0.9). SDL's own release (zlib license), pinned by hash, into
# build/windows/sdl2; CMakeLists.txt uses it when it's there. Same ABI: RT64 and the app build against its headers.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
VER=2.32.10
OUT="$ROOT/build/windows/sdl2"
URL="https://github.com/libsdl-org/SDL/releases/download/release-$VER/SDL2-devel-$VER-VC.zip"
SHA=af347939395a58b365846aaea27391e69f9ec9d4dd650d6ac40802159b418a6e
mkdir -p "$OUT"
ZIP="$OUT/SDL2-devel-$VER-VC.zip"
[ -f "$ZIP" ] || curl -sfL -o "$ZIP" "$URL"
echo "$SHA  $ZIP" | shasum -a 256 -c - >/dev/null
[ -d "$OUT/SDL2-$VER" ] || unzip -q "$ZIP" -d "$OUT"
echo "$OUT/SDL2-$VER"
