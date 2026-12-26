#!/bin/bash
# In-run A/B of one live dial in the running bench game: tools/perf/ab.sh "<command A>" "<command B>" [seconds each] [pairs]
# Alternates A B B A ..., so drift and the game's own changes fall on both; prints each stretch, then the means and the change.
cd "$(dirname "$0")/../.."
D=$PWD/build/live_perf${PF:-}; P=$(cat $D/pid); N=${3:-8}; K=${4:-3}; O=$(mktemp)
for ((i = 0; i < K * 2; i++)); do
  if (( (i + 1) / 2 % 2 == 0 )); then W=A; C=$1; else W=B; C=$2; fi
  printf '%s\n' "$C" | tr ';' '\n' >> $D/input.txt; sleep 1
  build/tools/meter $P $N $W x | tee -a $O
done
python3 -I - $O <<'P'
import re, sys, collections
d = {'A': collections.defaultdict(list), 'B': collections.defaultdict(list)}
for l in open(sys.argv[1]):
    for k, v in re.findall(r'(cpu|instr|cycles|energy|csw|wake|syscalls|gpu|mem)\s+([\d.]+)', l): d[l[0]][k].append(float(v))
for k in d['A']:
    a, b = (sum(d[w][k]) / len(d[w][k]) for w in 'AB')
    print(f'  {k:9s} A {a:9.1f}   B {b:9.1f}   {100 * (b - a) / a if a else 0:+6.1f}%')
P
rm $O
