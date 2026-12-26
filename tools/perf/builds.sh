#!/bin/bash
# Several builds over the same live play, in turn: tools/perf/builds.sh <mark> <seconds> <build dir> <build dir> ... ; each is
# started once and measured twice from the same mark. Compare the instructions, cycles and energy (the clock moves the rest).
cd "$(dirname "$0")/../.."
M=$1; N=$2; shift 2
for b in "$@"; do
  XAPP=$b KEEP=1 ONE=1 WARM=4 tools/perf/bench.sh warm $M 1 > /dev/null 2>&1
  D=$PWD/build/live_perf${PF:-}
  for i in 1 2; do echo "MARK load $M" >> $D/input.txt; sleep 1.5; build/tools/meter $(cat $D/pid) $N "$(basename $b)" x; done
  BLITZ_LIVE_DIR=$D tools/live.sh stop > /dev/null
done
