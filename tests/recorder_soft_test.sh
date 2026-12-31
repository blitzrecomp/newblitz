#!/bin/bash
# The software recorder (src/main/recorder_soft.cpp) alone, on the Mac: a clip's length, size, sync and index; one killed
# part-way; one that runs out of disk; a slow disk; a hole in the sound. Needs ffmpeg. About 15 s.
cd "$(dirname "$0")/.." || exit 1
tools/recorder_deps.sh mac >/dev/null || exit 1
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
D=build/recorder_deps/mac
clang++ -std=c++20 -O2 -g -fsanitize=address,undefined -Wall -Isrc/main -I$D/include tests/recorder_soft_test.cpp src/main/recorder_soft.cpp $D/lib/libx264.a $D/lib/libvo-aacenc.a -o "$T/san" || exit 1
clang++ -std=c++20 -O2 -Wall -Isrc/main -I$D/include tests/recorder_soft_test.cpp src/main/recorder_soft.cpp $D/lib/libx264.a $D/lib/libvo-aacenc.a -o "$T/t" || exit 1
"$T/t" "$T/plain.mp4" 8 1920 1080 plain >"$T/plain.txt" 2>&1 & "$T/t" "$T/kill.mp4" 9 1280 720 kill >"$T/kill.txt" 2>&1 & "$T/san" "$T/hole.mp4" 6 1280 720 hole >"$T/hole.txt" 2>&1 &
BLITZ_RECORD_SLOW_DISK=1500 "$T/t" "$T/slow.mp4" 8 1280 720 plain >"$T/slow.txt" 2>&1 &
( ulimit -f 400; "$T/t" "$T/full.mp4" 9 1280 720 plain ) >"$T/full.txt" 2>&1 &
wait
"$T/t" "$T/fast.mp4" 6 3840 2160 fast >"$T/fast.txt" 2>&1
python3 -I - "$T" <<'P'
import json,subprocess,sys,array
T=sys.argv[1]; bad=0
def ok(c,what):
    global bad; bad+=not c; print(("ok   " if c else "FAIL ")+what)
def txt(n): return open(f"{T}/{n}.txt").read().strip()
def probe(n):
    r=subprocess.run(["ffprobe","-v","error","-count_packets","-show_entries","format=duration:stream=codec_name,profile,width,height,nb_frames,nb_read_packets,avg_frame_rate,duration,start_time,color_space,color_range","-of","json",f"{T}/{n}.mp4"],capture_output=True,text=True)
    j=json.loads(r.stdout or "{}"); s={x["codec_name"]:x for x in j.get("streams",[])}
    return s.get("h264",{}),s.get("aac",{}),float(j.get("format",{}).get("duration",0)),r.stderr.strip()
def decode_errors(n): return subprocess.run(["ffmpeg","-v","error","-i",f"{T}/{n}.mp4","-f","null","-"],capture_output=True,text=True).stderr.strip()
def sync(n):
    v=subprocess.run(["ffmpeg","-v","error","-copyts","-i",f"{T}/{n}.mp4","-map","0:v","-vf","scale=16:16,format=gray,showinfo","-f","null","-loglevel","info","-"],capture_output=True,text=True).stderr
    import re
    flash=[float(m[0]) for m in re.findall(r"pts_time:([\d.]+).*?mean:\[(\d+)",v) if int(m[1])>200]
    raw=subprocess.run(["ffmpeg","-v","error","-i",f"{T}/{n}.mp4","-map","0:a","-ac","1","-f","s16le","-"],capture_output=True).stdout
    a=array.array("h"); a.frombytes(raw); click=[]; i=0
    while i<len(a):
        if abs(a[i])>12000: click.append(i/48000); i+=24000
        else: i+=1
    return flash,click
v,a,d,e=probe("plain"); print(txt("plain"))
ok("ok," in txt("plain") and not e and not decode_errors("plain"),"a clip: finished, checked, decodes without a complaint")
ok((v.get("width"),v.get("height"),v.get("nb_frames"),v.get("avg_frame_rate"))==(1920,1080,"240","30/1"),f"1920x1080, 240 frames, 30/1: {v.get('width')}x{v.get('height')} {v.get('nb_frames')} {v.get('avg_frame_rate')}")
ok(abs(float(v.get("duration",0))-8)<.04 and abs(float(a.get("duration",0))-8)<.08,f"8 s of both: {v.get('duration')} {a.get('duration')}")
ok(v.get("color_space")=="bt709" and v.get("color_range")=="tv","BT.709, limited range")
f,c=sync("plain"); off=[round((y-x)*1000,1) for x,y in zip(f,c)]
ok(len(f)==8==len(c) and all(abs(o)<12 for o in off),f"flash and click together (ms apart): {off}")
v,a,d,e=probe("kill"); print(txt("kill"))
ok("killed" in txt("kill") and d>=6 and not decode_errors("kill"),f"killed at 9 s: plays, {d:.1f} s of it, no errors")
print(txt("full")); v,a,d,e=probe("full")
ok("failure after" in txt("full") and "File too large" in txt("full"),"no room: said at once, not at the end")
ok(d>=1.9,f"and what was written before plays: {d:.1f} s")
print(txt("slow")); f,c=sync("slow"); ok("ok, " in txt("slow") and "dropped 0, sound dropped 0" in txt("slow") and len(f)>=7 and all(min(abs(x-y) for x in f)<0.012 for y in c),"a disk 1.5 s behind at every write: nothing dropped, still in time")
print(txt("hole")); f,c=sync("hole"); off=[round((y-min(f,key=lambda x:abs(x-y)))*1000,1) for y in c]
ok("ok," in txt("hole") and "ERROR" not in txt("hole") and "runtime error" not in txt("hole") and len(c) in (5,6) and all(abs(o)<12 for o in off),f"a hole in the sound: the rest stays in time {off}; no memory errors")
v,a,d,e=probe("fast"); print(txt("fast")); ok(v.get("width")==3840 and v.get("nb_frames")=="180" and not decode_errors("fast"),"3840x2160: every frame there")
print("recorder_soft:", "all passed" if not bad else f"{bad} FAILED"); sys.exit(bad>0)
P
