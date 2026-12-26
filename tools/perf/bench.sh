#!/bin/bash
# One measured stretch of field play on the Mac, set up like an iPhone 15 Pro (2556x1179, 2x MSAA, the original frame rate):
#   PF=<suffix> XAPP=<build dir> tools/perf/bench.sh <label> [mark] [seconds] [ENV=VALUE...]
# Data: build/perf_data<suffix>. Leaves the game running if KEEP=1. Prints tools/perf/meter's lines and the last [fps].
cd "$(dirname "$0")/../.."
L=$1; M=${2:-t3_q2}; N=${3:-30}; shift; shift; shift
export BLITZ_LIVE_DIR=$PWD/build/live_perf${PF:-} BLITZ_DATA=$PWD/build/perf_data${PF:-} BLITZ_FLAVOUR=2026 BLITZ_APP=$PWD/${XAPP:-build/app_modern} BLITZ_LIVE_MAX=1200
mkdir -p $BLITZ_LIVE_DIR; IN=$BLITZ_LIVE_DIR/input.txt; LOG=$BLITZ_LIVE_DIR/app.log
tools/live.sh start BLITZ_WINDOW_SIZE=${WIN:-1278x590} BLITZ_RETINA=1 BLITZ_MEM_LEDGER=1 "$@" >/dev/null || exit 1
for i in $(seq 40); do grep -q 'background preload: prefetched' $LOG && break; sleep 0.5; done
echo "MARK load $M" >> $IN; for i in $(seq 20); do grep -q 'restored' $LOG && break; sleep 0.5; done
echo "AUTOPILOT loop" >> $IN; echo "AUTOPILOT skill catchup" >> $IN; sleep ${WARM:-12}
build/tools/meter $(cat $BLITZ_LIVE_DIR/pid) $N "$L" ${ONE:+x}
grep '^\[fps\]' $LOG | tail -1 | cut -c1-90; grep -E '^\[(render|frames)\]' $LOG | tail -2
[ -n "${KEEP:-}" ] || tools/live.sh stop > /dev/null
