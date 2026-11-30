#!/bin/bash
# Autopilot footage: whole games the CPU plays by itself, recorded, with the highlights cut (docs/AUTOPILOT.md).
#
#   tools/capture/autopilot.sh [--games N] [--no-record] [--all] [NAME]
#
# Opens New Blitz (your Modern build) on a copy of your data (build/autopilot_data: your settings, saves and records are
# never touched) in a 1920x1080 window, turns Autopilot on Back to Back (the live command AUTOPILOT loop) and lets it run:
# the app sets up each Arcade game itself (random teams), the CPU plays both sides with the normal game camera, and the
# screens between quarters and after the game are pressed through. After N games (default 1; about 15-25 minutes each)
# the game quits and every touchdown, turnover and big gain becomes its own clip (tools/capture/cut.py; --all: every
# play). Hands off the keyboard and controllers while it records: Start would ask to stop Autopilot.
#
# Output: ~/Movies/New Blitz Trailer/autopilot/<date time> NAME/: session.mov, events.jsonl, clips/ (and app.log).
# --no-record: no recording, no clips (a long unattended run, or a test). Env as session.sh: BLITZ_CAPTURE_CODEC=prores,
# BLITZ_CAPTURE_W/H; BLITZ_APP=<build dir> another build.
set -u
GAMES=1 RECORD=1 ALL="" NAME=autopilot
while [ $# -gt 0 ]; do
    case "$1" in
    --games) GAMES="$2"; shift 2 ;;
    --no-record) RECORD=0; shift ;;
    --all) ALL=--all; shift ;;
    -h|--help) sed -n 2,16p "$0"; exit 0 ;;
    *) NAME="$1"; shift ;;
    esac
done
source "$(dirname "$0")/common.sh"
export BLITZ_DATA="$ROOT/build/autopilot_data"
export BLITZ_LIVE_DIR="$ROOT/build/live_autopilot"
OUT="$HOME/Movies/New Blitz Trailer/autopilot/$(date +%Y-%m-%d\ %H.%M) $NAME"
[ "$RECORD" = 1 ] || OUT="$ROOT/build/autopilot_runs/$(date +%Y-%m-%d_%H.%M)_$NAME"
capture_prepare "$OUT"
rsync -a --delete --exclude savestates --exclude "*.log" --exclude dumps --exclude pak_history "$ROOT/build/appdata2026/" "$BLITZ_DATA/"
LOG="$BLITZ_LIVE_DIR/app.log"
echo "Autopilot: $OUT ($GAMES game(s))"

[ "$RECORD" = 1 ] || export BLITZ_LIVE_SOUND=0
capture_start_game "$OUT"
if [ "$RECORD" = 1 ]; then capture_record "$OUT" || { L stop; exit 1; }; fi
L autopilot loop

# Each game ends with "[autopilot] final whistle"; after the last one, the screens after it, then quit.
GAME=$(cat "$BLITZ_LIVE_DIR/pid")
done_games=0
while kill -0 "$GAME" 2>/dev/null; do
    sleep 5
    n=$(grep -c "\[autopilot\] final whistle" "$LOG" 2>/dev/null); n=${n:-0}
    if [ "$n" != "$done_games" ]; then done_games=$n; echo "  game $done_games of $GAMES over ($(date +%H:%M))"; fi
    if [ "$done_games" -ge "$GAMES" ]; then
        L autopilot on   # no next game: the menus once the final screens are through
        for _ in $(seq 1 24); do grep -q "\[autopilot\] back at the title" "$LOG" && break; sleep 5; done
        sleep 2
        L quit
        break
    fi
done
for _ in $(seq 1 20); do kill -0 "$GAME" 2>/dev/null || break; sleep 1; done
L stop >/dev/null 2>&1
cp "$LOG" "$OUT/app.log" 2>/dev/null
if [ "$RECORD" = 1 ]; then
    capture_finish "$OUT" $ALL
    open "$OUT/clips" 2>/dev/null
fi
echo "Done: $OUT"
