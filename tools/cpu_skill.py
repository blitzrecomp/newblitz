#!/usr/bin/env python3
"""NFL CPU skill from the live standings (skill.json): how hard each club plays when the computer has it.

The game gives each team a hidden CPU skill, 3 (easiest) to 11 (hardest). New Blitz's "CPU Skill: 2026 (Live)"
setting lays this file's values over the NFL teams (1999's own are the other choice). The daily job writes it
from nflverse's game results (the same schedules/games.csv the rosters job reads), regular season only.

Formula (documented so it can be argued with):
  every club starts with 3 games of 0.5 win rate and an even score, so a club with 1 game played doesn't jump to
  either end:                      wp = (W + T/2 + 1.5) / (G + 3)
                                   pd = (PF - PA) / (G + 3)             points per game, + for a good club
  strength = 0.6 * wp + 0.4 * (0.5 + clamp(pd / 28, -0.5, 0.5))         a +14 per game club tops the score term
  skill    = round(4 + 7 * (strength - lowest) / (highest - lowest))    best club 11, worst 4, the rest between
A 10-3 and a 9-4 club with different margins land a point apart; two clubs with the same record separate by margin.

  skill.json: {"format": "blitz-skill/1", "season": 2026, "through_week": 13, "made": "...",
               "teams": {"ARI": {"skill": 6, "w": 5, "l": 8, "t": 0, "pf": 300, "pa": 330}, ...}}
Older apps never download it (their safe-list names players.json and lineups/ only).
"""
import csv
import datetime
import io
import json
import sys
import urllib.request
from pathlib import Path

URL = "https://github.com/nflverse/nflverse-data/releases/download/schedules/games.csv"
TEAM = {"LA": "LAR"}  # nflverse -> our franchise codes (the rest agree)
FORMAT = "blitz-skill/1"
BEST, WORST = 11, 4


def standings(rows, season):
    """{franchise: [w, l, t, pf, pa]} and the last regular-season week with a result."""
    st, last = {}, 0
    for g in rows:
        if g["season"] != str(season) or g["game_type"] != "REG" or g["result"] == "" or g["home_score"] == "":
            continue
        last = max(last, int(g["week"]))
        h, a = TEAM.get(g["home_team"], g["home_team"]), TEAM.get(g["away_team"], g["away_team"])
        hs, as_ = int(float(g["home_score"])), int(float(g["away_score"]))
        for t, pf, pa in ((h, hs, as_), (a, as_, hs)):
            r = st.setdefault(t, [0, 0, 0, 0, 0])
            r[0 if pf > pa else 1 if pf < pa else 2] += 1
            r[3] += pf
            r[4] += pa
    return st, last


def strength(r):
    w, l, t, pf, pa = r
    g = w + l + t
    wp = (w + t / 2 + 1.5) / (g + 3)
    pd = (pf - pa) / (g + 3)
    return 0.6 * wp + 0.4 * (0.5 + max(-0.5, min(0.5, pd / 28)))


def table(st):
    s = {t: strength(r) for t, r in st.items()}
    lo, hi = min(s.values()), max(s.values())
    out = {}
    for t, r in st.items():
        skill = round(WORST + (BEST - WORST) * (s[t] - lo) / (hi - lo)) if hi - lo > 1e-9 else 7
        out[t] = {"skill": skill, "w": r[0], "l": r[1], "t": r[2], "pf": r[3], "pa": r[4]}
    return out


def build(rows, season, made):
    """The skill.json document, or None before any game has been played."""
    st, last = standings(rows, season)
    if len(st) < 32 or last == 0:
        return None
    return {"format": FORMAT, "season": season, "through_week": last, "made": made, "teams": dict(sorted(table(st).items()))}


def fetch_rows():
    last = None
    for _ in range(3):
        try:
            req = urllib.request.Request(URL, headers={"User-Agent": "BlitzRecomp roster job"})
            with urllib.request.urlopen(req, timeout=120) as r:
                return list(csv.DictReader(io.StringIO(r.read().decode("utf-8"))))
        except Exception as e:  # noqa: BLE001
            last = e
    raise last


def write(d, season, rows=None, made=None):
    """skill.json into d (only when the values changed: `made` doesn't count). True when the file is new or changed."""
    d = Path(d)
    made = made or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%MZ")
    doc = build(rows if rows is not None else fetch_rows(), season, made)
    if doc is None:
        return False
    path = d / "skill.json"
    try:
        old = json.loads(path.read_text())
    except (OSError, ValueError):
        old = {}
    if {k: v for k, v in old.items() if k != "made"} == {k: v for k, v in doc.items() if k != "made"}:
        return False
    path.write_text(json.dumps(doc, indent=1) + "\n")
    return True


if __name__ == "__main__":  # cpu_skill.py [DIR] [SEASON]: print the table; with a DIR, write skill.json there
    season = int(sys.argv[3]) if len(sys.argv) > 3 else datetime.datetime.now().year
    rows = fetch_rows()
    doc = build(rows, season, "")
    if doc is None:
        sys.exit("no games played yet")
    print(f"{season} through week {doc['through_week']}")
    for t, v in sorted(doc["teams"].items(), key=lambda kv: -kv[1]["skill"]):
        print(f"{t:4}{v['w']}-{v['l']}" + (f"-{v['t']}" if v["t"] else "") + f"  {v['pf'] - v['pa']:+d}  skill {v['skill']}")
    if len(sys.argv) > 1 and sys.argv[1] != "-":
        print("written" if write(sys.argv[1], season, rows) else "unchanged")
