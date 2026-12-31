#!/bin/bash
# The PS5's "Add your ROM" phone upload (src/main/rom_upload.cpp) on its own, driven with curl: what a phone sends, and what a
# phone (or someone else on the network) could get wrong. No ROM needed: the stand-in for the app's check takes a file whose
# first byte isn't 'X'.
set -u
cd "$(dirname "$0")/.."
T="$(mktemp -d)"; trap 'kill $PID 2>/dev/null; rm -rf "$T"' EXIT
cat > "$T/main.cpp" <<'C'
#include "rom_upload.h"
#include <cstdio>
#include <fstream>
#include <thread>
int main(int, char** a) {
    if (!blitz::rom_upload::start(a[1])) return 1;
    std::printf("%s\n", blitz::rom_upload::url().c_str());
    std::fflush(stdout);
    for (;;) {
        std::filesystem::path f; std::string name;
        if (blitz::rom_upload::take(f, name)) {
            std::ifstream in(f, std::ios::binary); char c = 0; in.get(c);
            blitz::rom_upload::answer(c != 'X', c == 'X' ? "Not \"the\" game" : f.extension().string() + " " + std::to_string(std::filesystem::file_size(f)) + " " + name);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
}
C
clang++ -std=c++20 -O1 -g -fsanitize=address,undefined -Wall -Isrc/main -Iinclude src/main/rom_upload.cpp src/main/local_web.cpp "$T/main.cpp" -o "$T/t" || exit 1
mkdir "$T/in"; "$T/t" "$T/in" > "$T/url" 2> "$T/log" & PID=$!
for _ in $(seq 50); do [ -s "$T/url" ] && break; sleep 0.1; done
U="$(cat "$T/url")"; BASE="${U%/*}"; U="http://127.0.0.1:${BASE##*:}/${U##*/}"; BASE="http://127.0.0.1:${BASE##*:}"
fails=0
is() { if [[ "$2" == *"$3"* ]]; then echo "ok   $1"; else echo "FAIL $1: got '$2', wanted '$3'"; fails=$((fails + 1)); fi; }
code() { curl -s -m 20 -o /dev/null -w '%{http_code}' "$@"; }
head -c 16777216 /dev/urandom > "$T/r"; printf 'N' | dd of="$T/r" conv=notrunc 2>/dev/null
(printf 'PK\003\004'; head -c 3000000 /dev/urandom) > "$T/z"; printf 'Xabc' > "$T/x"; : > "$T/e"
send() { curl -s -m 30 --data-binary "@$1" "$U/rom?name=$2"; }
is "the page" "$(curl -s "$U")" "Choose ROM"
is "wrong code" "$(code "$BASE/AAAAAAAA")" 404
is "no code" "$(code "$BASE/")" 404
is "upload with a wrong code" "$(code --data-binary "@$T/x" "$BASE/AAAAAAAA/rom")" 404
is "a 16 MB ROM" "$(send "$T/r" 'My%20Blitz%20%282000%29.z64')" '{"ok":true,"message":".z64 16777216 My Blitz (2000).z64"}'
is "a zip, whatever it's called" "$(send "$T/z" game.bin)" '".zip 3000004 game.bin"'
is "the wrong game, quotes kept" "$(send "$T/x" x.z64)" '{"ok":false,"message":"Not \"the\" game"}'
is "a path in the name" "$(send "$T/z" '..%2F..%2Fetc%2Fpw%3Cb%3E')" '"ok":true,"message":".zip 3000004 ....etcpwb"'
is "an empty file" "$(send "$T/e" e.z64)" "empty"
is "too big" "$(head -c 70000000 /dev/zero > "$T/b"; send "$T/b" b.z64)" "too big"
is "a silly length" "$(printf 'POST /%s/rom HTTP/1.1\r\nContent-Length: 99999999999999999999\r\n\r\n' "${U##*/}" | nc -w 3 127.0.0.1 "${BASE##*:}")" "400"
curl -s -m 60 --limit-rate 3M --data-binary "@$T/r" "$U/rom?name=slow" > "$T/slow" & SLOW=$!
sleep 1; is "a second phone meanwhile" "$(send "$T/z" two)" "Another phone"
wait $SLOW; is "the first one still lands" "$(cat "$T/slow")" '"ok":true'
curl -s -m 1 --limit-rate 2M --data-binary "@$T/r" "$U/rom?name=gone" > /dev/null; sleep 0.5
is "a phone that walked off, then a good one" "$(send "$T/z" back)" '"ok":true'
for i in $(seq 30); do (printf 'GARBAGE\r\n\r\n' | nc -w 1 127.0.0.1 "${BASE##*:}" > /dev/null) & done; wait $(jobs -p | grep -v "^$PID$")
is "after 30 junk connections" "$(code "$U")" 200
is "nothing left behind" "[$(ls -A "$T/in")]" "[]"
kill -0 $PID 2>/dev/null && ! grep -q "ERROR: AddressSanitizer\|runtime error" "$T/log" && echo "ok   still running, no memory errors" || { echo "FAIL crashed"; tail -20 "$T/log"; fails=$((fails + 1)); }
[ $fails = 0 ] && echo "rom_upload: all passed" || { echo "rom_upload: $fails failed"; exit 1; }
