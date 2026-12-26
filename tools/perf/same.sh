#!/bin/bash
# The same held frame drawn with each live dial, and how much the pictures differ (the bench game has to be running with
# BLITZ_SHOTS_DIR=<dir>):   tools/perf/same.sh <dir> <mark> <frames after it> "<name>=<command>" "<name>=<command>" ...
# The first name is what the others are compared with. Pictures: <dir>/<mark>_<frames>_<name>.png (the window, title bar too).
cd "$(dirname "$0")/../.."
D=$1; M=$2; F=$3; shift 3; I=$PWD/build/live_perf${PF:-}/input.txt; N=()
echo "HOLD off" >> $I; echo "AUTOPILOT off" >> $I; echo "MARK load $M" >> $I; sleep 2.5; echo "HOLD on $F" >> $I; sleep 1.5
for a in "$@"; do
  n=${a%%=*}; N+=("$n"); printf '%s\n' "${a#*=}" | tr ';' '\n' >> $I; sleep 0.2; echo "HOLD refresh" >> $I; sleep 3
  echo SHOT >> $I; sleep 3; mv "$(ls -t "$D"/Blitz*.png | head -1)" "$D/${M}_${F}_$n.png"
done
echo "HOLD off" >> $I
python3 -I - "$D/${M}_${F}_" "${N[@]}" <<'P'
import sys
from PIL import Image, ImageChops, ImageStat
p, *n = sys.argv[1:]; im = [Image.open(f'{p}{k}.png').convert('RGB') for k in n]
for i in im: i.paste(0, (int(i.width * .7), int(i.height * .82), i.width, i.height))  # the "screenshot saved" toast
for k, i in zip(n[1:], im[1:]):
    d = ImageChops.difference(im[0], i); g = d.convert('L'); t = sum(g.histogram()[25:]) / (g.width * g.height) * 100
    print(f'  {n[0]} vs {k}: mean {sum(ImageStat.Stat(d).mean) / 3:.3f}, {t:.2f}% of pixels differ by 25+, box {d.getbbox()}')
P
