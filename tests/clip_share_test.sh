#!/bin/bash
# The clips' page (src/main/clip_share.cpp) on its own, driven with curl: whole clips, parts, resumed downloads, and names that aren't clips.
set -u
cd "$(dirname "$0")/.."
T="$(mktemp -d)"; trap 'kill $PID 2>/dev/null; rm -rf "$T"' EXIT
cat > "$T/main.cpp" <<'C'
#include "clip_info.h"
#include "clip_share.h"
#include <cstdio>
#include <thread>
static std::filesystem::path marked;
void blitz::clip_info::mark_sent(const std::filesystem::path& c) { marked = c; std::fprintf(stderr, "sent %s\n", c.filename().string().c_str()); }
int main(int, char** a) {
    const std::filesystem::path d = a[1];
    if (!blitz::clip_share::start([d] {
            std::vector<blitz::clip_share::Item> v;
            if (std::filesystem::exists(d / "NewBlitz-1.mp4")) v.push_back({d / "NewBlitz-1.mp4", "DET 21, NYJ 14, Final", "Dec 30, 9:24 PM", d / "1.jpg", marked == d / "NewBlitz-1.mp4"});
            if (std::filesystem::exists(d / "NewBlitz-2.mp4")) v.push_back({d / "NewBlitz-2.mp4", "Dec 28, 1:00 PM", "3 MB", "", false});
            v.push_back({d / "NewBlitz-gone.mp4", "Dec 29, <1:00> PM", "1.4 GB", "", false});
            return v; }, [](const std::filesystem::path& f) { return std::filesystem::remove(f); })) return 1;
    std::printf("%s\n", blitz::clip_share::url().c_str());
    std::fflush(stdout);
    for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
}
C
clang++ -std=c++20 -O1 -g -fsanitize=address,undefined -Wall -Isrc/main -Iinclude src/main/clip_share.cpp src/main/local_web.cpp "$T/main.cpp" -o "$T/t" || exit 1
mkdir "$T/d"; head -c 41943040 /dev/urandom > "$T/d/NewBlitz-1.mp4"; echo secret > "$T/d/secret.txt"; echo jpeg > "$T/d/1.jpg"; echo two > "$T/d/NewBlitz-2.mp4"; F="$T/d/NewBlitz-1.mp4"
"$T/t" "$T/d" > "$T/url" 2> "$T/log" & PID=$!
for _ in $(seq 50); do [ -s "$T/url" ] && break; sleep 0.1; done
U="$(cat "$T/url")"; BASE="${U%/*}"; BASE="http://127.0.0.1:${BASE##*:}"; U="$BASE/${U##*/}"; bad=0
ok() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "BAD  $1: got '$2', wanted '$3'"; bad=1; fi; }
code() { curl -s -m 10 -o /dev/null -w '%{http_code}' --path-as-is "$@"; }
sum() { shasum -a 256 | cut -c1-16; }
P="$(curl -s "$U")"
ok "the page has the clips" "$(echo "$P" | grep -o 'class="save"' | wc -l | tr -d ' ')" 3
ok "text is escaped" "$(echo "$P" | grep -c '&lt;1:00> PM')" 1
ok "a whole clip" "$(curl -s "$U/f/NewBlitz-1.mp4?save=1" | sum)" "$(sum < "$F")"
ok "as a download" "$(curl -sI "$U/f/NewBlitz-1.mp4?save=1" | grep -ci 'attachment; filename="NewBlitz-1.mp4"')" 1
ok "the middle of it" "$(curl -s -r 1000000-1999999 "$U/f/NewBlitz-1.mp4" | sum)" "$(tail -c +1000001 "$F" | head -c 1000000 | sum)"
ok "the end of it" "$(curl -s -r -500 "$U/f/NewBlitz-1.mp4" | sum)" "$(tail -c 500 "$F" | sum)"
ok "a part's code" "$(code -r 0-1 "$U/f/NewBlitz-1.mp4")" 206
ok "past the end" "$(code -r 99999999- "$U/f/NewBlitz-1.mp4")" 416
head -c 9000000 "$F" > "$T/half"; curl -s -C - -o "$T/half" "$U/f/NewBlitz-1.mp4"
ok "a download picked up again" "$(sum < "$T/half")" "$(sum < "$F")"
ok "a clip that's gone" "$(code "$U/f/NewBlitz-gone.mp4")" 404
ok "another file" "$(code "$U/f/secret.txt")" 404
ok "a path out" "$(code "$U/f/../secret.txt")$(code "$U/f/..%2fsecret.txt")" 404404
ok "without the code" "$(code "$BASE/f/NewBlitz-1.mp4")$(code "$BASE/")" 404404
ok "only its own way to delete" "$(code -X DELETE "$U/f/NewBlitz-1.mp4")$(code -X POST -d x "$U")$(code -X POST "$U/f/NewBlitz-1.mp4")$(code "$U/x/NewBlitz-2.mp4")" 404404404404
ok "a picture" "$(curl -s "$U/p/NewBlitz-1.mp4")" jpeg
ok "no picture" "$(code "$U/p/NewBlitz-2.mp4")$(code "$U/p/secret.txt")" 404404
ok "downloaded is marked" "$(curl -s "$U" | grep -o 'class="sent"' | wc -l | tr -d ' ')$(grep -c 'sent NewBlitz-1.mp4' "$T/log" | sed 's/[1-9][0-9]*/ yes/')" "1 yes"
ok "watching a part doesn't mark" "$(curl -s "$U/f/NewBlitz-2.mp4" >/dev/null; grep -c 'sent NewBlitz-2' "$T/log")" 0
ok "deleting needs the code" "$(code -X POST "$BASE/x/NewBlitz-2.mp4")$([ -f "$T/d/NewBlitz-2.mp4" ] && echo there)" 404there
ok "not another file" "$(code -X POST "$U/x/secret.txt")$(code -X POST "$U/x/..%2fsecret.txt")$(cat "$T/d/secret.txt")" 404404secret
ok "deletes a clip" "$(code -X POST "$U/x/NewBlitz-2.mp4")$([ -f "$T/d/NewBlitz-2.mp4" ] || echo gone)$(code -X POST "$U/x/NewBlitz-2.mp4")" 200gone404
curl -s -m 1 --limit-rate 1M -o /dev/null "$U/f/NewBlitz-1.mp4"
for _ in 1 2 3 4; do curl -s "$U/f/NewBlitz-1.mp4" | sum & done > "$T/four"; wait $(jobs -p | grep -v "^$PID$") 2>/dev/null
ok "four at once, after one that hung up" "$(sort -u "$T/four")" "$(sum < "$F")"
ok "still running, no memory errors" "$(kill -0 $PID && grep -c 'Sanitizer\|runtime error' "$T/log")" 0
[ $bad = 0 ] && echo "clip_share: all passed"; exit $bad
