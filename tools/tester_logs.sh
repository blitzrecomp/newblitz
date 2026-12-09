#!/bin/bash
# The tester editions' logs (docs/TESTERS.md), from the season server (tools/rosters_hub_worker, GET /<key>/testers).
#   tools/tester_logs.sh                 the newest 200: when, code, why, app, system, size
#   tools/tester_logs.sh ABC234          only that tester code's
#   tools/tester_logs.sh get <id> [out]  one log (to build/tester_logs/<id>.txt by default)
# Reads build/pak_server and build/pak_hub_key, as daily_numbers.sh does; never prints the key.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ -s "$ROOT/build/pak_server" ] && [ -s "$ROOT/build/pak_hub_key" ] || { echo "needs build/pak_server and build/pak_hub_key"; exit 1; }
base=$(tr -d '\n' < "$ROOT/build/pak_server"); base=${base%/}; base=${base%/paks}
key=$(tr -d '\n' < "$ROOT/build/pak_hub_key")
if [ "${1:-}" = get ]; then
    id=${2:?id}
    out=${3:-$ROOT/build/tester_logs/$id.txt}
    mkdir -p "$(dirname "$out")"
    curl -fsS --max-time 30 "$base/$key/testers/$id" -o "$out" && echo "$out"
    exit
fi
q=""; [ -n "${1:-}" ] && q="?code=$1"
curl -fsS --max-time 30 "$base/$key/testers$q" | python3 -c '
import json, sys
rows = json.load(sys.stdin)
for r in rows:
    g = lambda k, n: str(r.get(k, ""))[:n].ljust(n)
    print(r["id"], g("code", 6), g("why", 28), g("app", 34), g("system", 40), str(r.get("bytes", 0) // 1024) + " KB", sep="  ")
print(len(rows), "log(s)")'
