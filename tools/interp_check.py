#!/usr/bin/env python3
"""Frame-by-frame check of RT64's in-between frames (docs/ENHANCEMENTS.md item 9), from a pass dump.

A pass dump is what the live command PASSDUMP <count> <dir> writes (tools/live.sh, src/main/dev_input.cpp): every pass the
window shows, the game's own frames and RT64's in-between ones, as p<seq>_w<workload>_<pass>of<passes>.ppm.

  tools/interp_check.py <dir>                      one line per pass, then the camera cuts and how each was shown
  tools/interp_check.py <dir> --strip A B out.png  passes A..B (seq numbers) side by side, as a PNG (ffmpeg); the game's
                                                   own frames (each present's last pass) have a white bar under them, RT64's in-between ones none
  tools/interp_check.py <dir> --crop x,y,w,h ...   the strip from that part of each picture (fractions 0..1)

At a cut, an in-between frame should be one of the two pictures it sits between (snapped). Its "smear" is its distance to
the nearer of the two over their distance to each other: 0 = snapped, about 0.5 = a blend of two camera angles.
Plain Python (no numpy); pictures are compared at 1/4 size.
"""
import os
import re
import subprocess
import sys

NAME = re.compile(r"p(\d+)_w(\d+)_(\d+)of(\d+)\.ppm$")


def read_ppm(path, step=4):
    with open(path, "rb") as f:
        data = f.read()
    # P6\n<w> <h>\n255\n
    parts = data.split(b"\n", 3)
    w, h = (int(v) for v in parts[1].split())
    pix = parts[3]
    out = bytearray()
    for y in range(0, h, step):
        row = pix[y * w * 3:(y + 1) * w * 3]
        for x in range(0, w, step):
            i = x * 3
            out.append((row[i] * 3 + row[i + 1] * 6 + row[i + 2]) // 10)
    return w, h, bytes(out)


def dist(a, b):
    if len(a) != len(b):
        return 255.0
    return sum(abs(x - y) for x, y in zip(a, b)) / max(len(a), 1)


def load(d):
    frames = []
    for n in sorted(os.listdir(d)):
        m = NAME.match(n)
        if m:
            frames.append({"seq": int(m[1]), "w": int(m[2]), "pass": int(m[3]), "passes": int(m[4]), "path": os.path.join(d, n)})
    frames.sort(key=lambda f: f["seq"])
    return frames


def report(d, cut=20.0):
    frames = load(d)
    if not frames:
        print("no passes in", d)
        return 1
    for f in frames:
        f["img"] = read_ppm(f["path"])[2]
    prev = None
    for f in frames:
        f["dprev"] = dist(f["img"], prev["img"]) if prev else 0.0
        prev = f
    # The game's frames: the last pass of each present (with MSAA, as Blitz's default 4x, every pass is drawn by RT64's
    # interpolation and the last has the whole step: the game's own frame; checked by dumping the same moment twice).
    reals = [i for i, f in enumerate(frames) if f["pass"] == f["passes"] - 1]
    print("seq   workload pass  d(prev)")
    for f in frames:
        print("%5d %8d %d/%d %8.2f" % (f["seq"], f["w"], f["pass"], f["passes"], f["dprev"]))
    print()
    cuts = 0
    smeared = 0
    for a, b in zip(reals, reals[1:]):
        ra, rb = frames[a], frames[b]
        dab = dist(ra["img"], rb["img"])
        if dab < cut:
            continue
        cuts += 1
        between = frames[a + 1:b]
        worst = 0.0
        parts = []
        for f in between:
            ea, eb = dist(f["img"], ra["img"]), dist(f["img"], rb["img"])
            s = min(ea, eb) / dab
            worst = max(worst, s)
            parts.append("%d:%.2f" % (f["seq"], s))
        smeared += 1 if worst > 0.15 else 0
        print("cut %d->%d (w%d->w%d) distance %.1f: smear %s  %s" % (ra["seq"], rb["seq"], ra["w"], rb["w"], dab,
              "%.2f" % worst, " ".join(parts)))
    print("\n%d passes, %d game frames, %d cuts, %d of them smeared (an in-between frame > 0.15 from both sides)" %
          (len(frames), len(reals), cuts, smeared))
    return 0


def strip(d, first, last, out, crop=None):
    frames = [f for f in load(d) if first <= f["seq"] <= last]
    if not frames:
        print("no passes in that range")
        return 1
    args = ["ffmpeg", "-loglevel", "error", "-y"]
    for f in frames:
        args += ["-i", f["path"]]
    chains = []
    for i, f in enumerate(frames):
        c = "[%d:v]" % i
        if crop:
            x, y, w, h = crop
            c += "crop=iw*%g:ih*%g:iw*%g:ih*%g," % (w, h, x, y)
        # A game frame gets a white bar under it, RT64's in-between frames none (this ffmpeg may lack drawtext).
        c += "scale=-2:270,pad=iw+4:ih+8:2:0:%s" % ("white" if f["pass"] == f["passes"] - 1 else "black")
        chains.append(c + "[v%d]" % i)
    graph = ";".join(chains) + ";" + "".join("[v%d]" % i for i in range(len(frames))) + "hstack=inputs=%d" % len(frames)
    if len(frames) == 1:
        graph = chains[0].rsplit("[", 1)[0]
    args += ["-filter_complex", graph, "-frames:v", "1", out]
    subprocess.run(args, check=True)
    print(out)
    return 0


if __name__ == "__main__":
    a = sys.argv[1:]
    if not a:
        print(__doc__)
        sys.exit(2)
    crop = None
    if "--crop" in a:
        i = a.index("--crop")
        crop = [float(v) for v in a[i + 1].split(",")]
        del a[i:i + 2]
    if len(a) >= 5 and a[1] == "--strip":
        sys.exit(strip(a[0], int(a[2]), int(a[3]), a[4], crop))
    sys.exit(report(a[0]))
