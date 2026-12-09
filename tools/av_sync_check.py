#!/usr/bin/env python3
"""av_sync_check.py CLIP [--window 2.0] [--plot out.png]

Measures how far a recording's sound sits from its picture, by pairing sharp sound onsets (the play-select
flip, menu clicks, hits) with sudden picture changes (a page flip, a cut). Prints each pair, then the median
offset and how it moves through the clip. Positive offset = the sound comes AFTER the picture (audio late);
negative = the sound comes BEFORE the picture (audio early, as in the team's 2026-11-30 iPhone clip, about -1.23 s).
Needs ffmpeg/ffprobe; plain Python (no numpy).
"""
import argparse, array, json, math, statistics, subprocess, sys

SR = 8000          # audio analysis rate
HOP = 0.005        # 5 ms energy windows


def probe(clip):
    out = subprocess.run(["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", clip],
                         capture_output=True, text=True, check=True).stdout
    return json.loads(out)


def audio_onsets(clip, start):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", clip, "-map", "0:a:0", "-ac", "1", "-ar", str(SR),
                          "-f", "s16le", "-"], capture_output=True, check=True).stdout
    a = array.array("h"); a.frombytes(raw[: len(raw) // 2 * 2])
    if sys.byteorder == "big": a.byteswap()
    hop = int(SR * HOP)
    n = len(a) // hop
    db = []
    for i in range(n):
        seg = a[i * hop:(i + 1) * hop]
        e = math.sqrt(sum(x * x for x in seg) / hop) / 32768.0 + 1e-6
        db.append(20 * math.log10(e))
    onsets = []
    last = -10 ** 9
    for i in range(20, n):
        base = statistics.median(db[max(0, i - 40):i - 2])            # the last ~200 ms
        if db[i] > -45 and db[i] - base > 12 and (i - last) * HOP > 0.25:
            onsets.append((start + i * HOP, db[i] - base))
            last = i
    return onsets, n * HOP


def video_changes(clip):
    # Frame times as presented (variable frame rate kept), and a 64x36 grey picture of each.
    cmd = ["ffmpeg", "-v", "info", "-i", clip, "-map", "0:v:0", "-vf", "scale=64:36,format=gray,showinfo",
           "-fps_mode", "passthrough", "-f", "rawvideo", "-"]
    p = subprocess.run(cmd, capture_output=True, check=True)
    fs = 36 * 64
    frames = [p.stdout[i:i + fs] for i in range(0, len(p.stdout) - fs + 1, fs)]
    times = []
    for line in p.stderr.decode(errors="replace").splitlines():
        if "pts_time:" in line:
            times.append(float(line.split("pts_time:")[1].split()[0]))
    m = min(len(times), len(frames))
    times, frames = times[:m], frames[:m]
    diff = [0.0] + [sum(abs(x - y) for x, y in zip(frames[i], frames[i - 1])) / fs for i in range(1, len(frames))]
    changes = []
    for i in range(1, len(diff)):
        base = statistics.median(diff[max(0, i - 15):i]) + 1.0
        if diff[i] > 18 and diff[i] > 4 * base:
            if not changes or times[i] - changes[-1][0] > 0.25:
                changes.append((times[i], diff[i]))
    return changes, (times[-1] if times else 0.0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("clip")
    ap.add_argument("--window", type=float, default=2.0, help="largest offset looked for, seconds")
    args = ap.parse_args()
    info = probe(args.clip)
    v = next(s for s in info["streams"] if s["codec_type"] == "video")
    a = next((s for s in info["streams"] if s["codec_type"] == "audio"), None)
    if a is None:
        sys.exit("no audio track")
    a_start, v_start = float(a.get("start_time", 0)), float(v.get("start_time", 0))
    print(f"{args.clip}\n  video {v.get('codec_name')} start {v_start:.3f}s dur {float(v.get('duration', 0)):.2f}s"
          f" ({v.get('avg_frame_rate')}); audio {a.get('codec_name')} {a.get('sample_rate')} Hz start {a_start:.3f}s"
          f" dur {float(a.get('duration', 0)):.2f}s")
    onsets, alen = audio_onsets(args.clip, a_start)
    changes, vlen = video_changes(args.clip)
    print(f"  {len(onsets)} sound onsets, {len(changes)} picture changes")
    pairs = []
    for vt, vs in changes:
        cands = [(ot - vt, ot, os_) for ot, os_ in onsets if abs(ot - vt) <= args.window]
        if cands:
            off, ot, os_ = min(cands, key=lambda c: abs(c[0]))
            pairs.append((vt, off, vs, os_))
    if not pairs:
        print("  no sound/picture pairs found (try --window 3)")
        return
    offs = [p[1] for p in pairs]
    # The dominant offset: the densest 120 ms bin, then the median of the pairs near it.
    bins = {}
    for o in offs:
        k = math.floor((o + args.window) / 0.12)
        bins[k] = bins.get(k, 0) + 1
    kbest = max(bins, key=bins.get)
    centre = kbest * 0.12 - args.window + 0.06
    near = [o for o in offs if abs(o - centre) < 0.12]
    print(f"  {len(pairs)} pairs; dominant offset {statistics.median(near) * 1000:+.0f} ms from {len(near)} pairs"
          f" (positive: sound after picture)")
    third = max(vlen, alen) / 3
    for k, name in enumerate(["start", "middle", "end"]):
        sel = [p[1] for p in pairs if k * third <= p[0] < (k + 1) * third and abs(p[1] - centre) < 0.25]
        if sel:
            print(f"    {name:6s}: {statistics.median(sel) * 1000:+.0f} ms ({len(sel)} pairs)")
    print("  pairs (picture time, offset ms):")
    for vt, off, vs, os_ in pairs[:40]:
        mark = " *" if abs(off - centre) < 0.12 else ""
        print(f"    {vt:8.2f}s  {off * 1000:+6.0f}{mark}")


if __name__ == "__main__":
    main()
