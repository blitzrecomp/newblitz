#!/usr/bin/env python3
"""A league's skin shades, measured again with tools/skin_from_portrait.py's calibrated match (2026-11-28).

  <python with numpy, opencv, Pillow> tools/league_skins.py --league pac12 --research <dir>/league_pak_research/pac12
      [--keep 'pac12:fre:some-player=why;...'] [--out tools/leagues/<league>_skins.json]

For every player in <research>/<ID>/selected_players*.json: the research's own sample (appearance_audit.sample_rgb) when it
has one, else the official portrait (appearance_source) downloaded and measured the same way. The sample's ITA is
matched to the team's calibrated shade references (tools/skin_calibration_espn.json). --keep: players whose research shade
stays, each with the reason in the file. The result goes to tools/league_roster.py --skins.
"""
import argparse
import io
import json
import math
import sys
import time
import urllib.request
from pathlib import Path

import cv2
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import skin_from_portrait as sfp  # noqa: E402


def lab(rgb):
    return cv2.cvtColor(np.array(rgb, dtype=np.float32).reshape(1, 1, 3) / 255, cv2.COLOR_RGB2LAB).reshape(3)


def fetch(url, cache):
    if cache.exists():
        return Image.open(cache)
    for _ in range(3):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "BlitzRecomp roster tools"}), timeout=20) as r:
                data = r.read()
            cache.parent.mkdir(parents=True, exist_ok=True)
            cache.write_bytes(data)
            return Image.open(io.BytesIO(data))
        except Exception:
            time.sleep(1)
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--league", required=True)
    ap.add_argument("--research", required=True)
    ap.add_argument("--keep", default="", help="player_uid=reason pairs separated by ';' whose research shade stays")
    ap.add_argument("--out")
    a = ap.parse_args()
    cal = {int(s): v["ita"] for s, v in json.loads((ROOT / "tools" / "skin_calibration_espn.json").read_text())["shades"].items()}
    sfp.CALIBRATION = cal
    keep = dict((k.split("=", 1) + [""])[:2] for k in a.keep.split(";") if k)
    out, flagged = {}, []
    for f in sorted(Path(a.research).glob("*/selected_players*.json")):
        for p in json.loads(f.read_text())["players"]:
            uid = p.get("player_uid")
            if not uid or uid in out:
                continue
            old = (p.get("blitz") or {}).get("skin")
            audit = p.get("appearance_audit")
            rgb = audit.get("sample_rgb") if isinstance(audit, dict) else None
            source = (audit or {}).get("source_local") if isinstance(audit, dict) else None
            how = "the research's own sample"
            if rgb is None:
                url = p.get("appearance_source")
                img = fetch(url, ROOT / "build" / "skin_portraits" / a.league / (uid.split(":")[-1] + Path(url).suffix)) if url else None
                if img is None:
                    flagged.append({"player_uid": uid, "name": p.get("full_name"), "why": "no portrait"})
                    continue
                shade, _, ev = sfp.appearance(img)
                if "Provisional" in ev["method"]:
                    flagged.append({"player_uid": uid, "name": p.get("full_name"), "why": "face detector fallback: research shade kept"})
                    continue
                rgb, source, how = ev["sample_rgb"], url, "the official portrait, measured again"
            l = lab(rgb)
            ita = math.degrees(math.atan2(l[0] - 50, l[2]))
            new = min(cal, key=lambda s: abs(ita - cal[s]))
            entry = {"name": p.get("full_name"), "skin": new, "research_skin": old, "sample_rgb": list(map(int, rgb)), "ita": round(ita, 1),
                     "from": how, "portrait": p.get("appearance_source") or source}
            if uid in keep:
                entry.update(skin=old, kept="research shade kept: " + (keep[uid] or "by eye"), calibrated_skin=new)
            out[uid] = entry
    dest = Path(a.out or ROOT / "tools" / "leagues" / f"{a.league}_skins.json")
    dest.write_text(json.dumps({"about": "Skin shades from each player's official portrait (tools/league_skins.py, tools/skin_from_portrait.py's "
                                         "calibrated ITA match; no name, position, race or ethnicity input). tools/league_roster.py --skins.",
                                "made": time.strftime("%Y-%m-%d"), "players": out, "flagged": flagged}, indent=1, ensure_ascii=False) + "\n")
    changed = sum(1 for e in out.values() if e["skin"] != e["research_skin"])
    print(f"{a.league}: {len(out)} players, {changed} changed from the research shade, {len(flagged)} flagged -> {dest}")
    for fl in flagged:
        print("  flagged:", fl)


if __name__ == "__main__":
    main()
