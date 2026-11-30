#!/usr/bin/env python3
"""Skin shades from official headshots (the design agent's Pac-12 method, the team's OK 2026-11-28).

`skin` is a render field: which of the game's six skin swatches the model draws with. It's chosen by sampling the
visible colour of the player's own official portrait and taking the nearest game swatch. The player's name,
position, race or ethnicity play no part. A missing portrait is flagged, never guessed or copied from a 1999 player.

  1. Face box (OpenCV Haar detector; a documented central fallback when it finds none, marked low confidence).
  2. Samples: left cheek, right cheek, forehead. Drop very dark, near-white and low-saturation pixels when enough
     remain, keep the 20th-85th luma percentiles, take the median RGB.
  3. Nearest swatch in CIELAB, lightness weighted 1.5 and a*/b* 0.65. IDs are out of brightness order:
     5 #E3C3A8, 1 #915B36, 2 #865333, 3 #7A4A30, 4 #6E422E, 0 #633A2B. ESPN's studio lighting reads faces 1-2 swatches
     light against that table (32% agreement with the team's 362 eye picks), so by default a sample is matched to each
     shade's ESPN reference instead: the median sample of the team's picks of it (tools/skin_calibration_espn.json; within
     one shade of him 93%). --raw: the table as is. Both answers go in the evidence.
  4. Evidence per player (portrait URL, boxes, median RGB, swatch, distance, runner-up margin, confidence) and a
     review sheet per team: portrait crop with its boxes, sampled colour, game swatch.

Needs numpy, opencv and Pillow (the Pac-12 work's venv has them):
  <python> tools/skin_from_portrait.py [--players build/blitz-rosters/players.json] [--all] [--ids 1,2] [--apply]
Default: active players with no shade. --apply writes the shades into the players file (low confidence included,
as the Pac-12 run did; they're listed in the report for review). Output in build/skin_portraits/.
"""
import argparse
import io
import json
import time
import urllib.request
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build" / "skin_portraits"
SWATCH = {5: "#e3c3a8", 1: "#915b36", 2: "#865333", 3: "#7a4a30", 4: "#6e422e", 0: "#633a2b"}
FACE = cv2.CascadeClassifier(cv2.data.haarcascades + "haarcascade_frontalface_default.xml")
FONT = "/System/Library/Fonts/Supplemental/Arial.ttf"
PORTRAIT = "https://a.espncdn.com/i/headshots/nfl/players/full/{id}.png"
CALIBRATION = None  # {shade: CIELAB}, from --calibration (default tools/skin_calibration_espn.json); --raw: the game swatches


def fetch(pid):
    """The full-size official headshot, cached. None when ESPN has none."""
    cache = OUT / "cache" / f"{pid}.png"
    if cache.exists():
        return Image.open(cache), PORTRAIT.format(id=pid)
    if not str(pid).isdigit():
        return None, None
    for _ in range(3):
        try:
            req = urllib.request.Request(PORTRAIT.format(id=pid), headers={"User-Agent": "BlitzRecomp roster tools"})
            with urllib.request.urlopen(req, timeout=20) as r:
                data = r.read()
            cache.parent.mkdir(parents=True, exist_ok=True)
            cache.write_bytes(data)
            return Image.open(io.BytesIO(data)), PORTRAIT.format(id=pid)
        except urllib.error.HTTPError as e:
            if e.code == 404:
                return None, None
            time.sleep(1)
        except Exception:
            time.sleep(1)
    return None, None


def appearance(img):
    """The Pac-12 appearance() measurement, unchanged but for the transparent ESPN background (flattened on grey)."""
    if img.mode in ("RGBA", "LA", "P"):
        img = img.convert("RGBA")
        bg = Image.new("RGBA", img.size, (128, 128, 128, 255))
        img = Image.alpha_composite(bg, img)
    im = img.convert("RGB")
    im.thumbnail((900, 1000))
    arr = np.array(im)
    faces = FACE.detectMultiScale(cv2.cvtColor(arr, cv2.COLOR_RGB2GRAY), scaleFactor=1.08, minNeighbors=4, minSize=(35, 35))
    valid = [f for f in faces if f[1] < im.height * 0.65]
    if len(valid):
        x, y, w, h = map(int, max(valid, key=lambda f: f[2] * f[3]))
        method, conf = "Haar face detector; bilateral cheeks and forehead", "medium"
    else:
        w = int(im.width * 0.36); h = int(im.height * 0.28); x = (im.width - w) // 2; y = int(im.height * 0.14)
        method, conf = "Provisional central headshot geometry; detector failed", "low"
    rects, pixels = [], []
    for cx, cy, rw, rh in [(0.28, 0.64, 0.16, 0.15), (0.72, 0.64, 0.16, 0.15), (0.50, 0.29, 0.20, 0.12)]:
        a = max(0, int(x + (cx - rw / 2) * w)); b = max(0, int(y + (cy - rh / 2) * h))
        c = min(im.width, int(x + (cx + rw / 2) * w)); d = min(im.height, int(y + (cy + rh / 2) * h))
        rects.append([a, b, c, d])
        pix = arr[b:d, a:c].reshape(-1, 3)
        if len(pix):
            pixels.append(pix)
    pix = np.concatenate(pixels)
    hsv = cv2.cvtColor(pix.reshape(-1, 1, 3), cv2.COLOR_RGB2HSV).reshape(-1, 3)
    keep = (hsv[:, 1] > 20) & (hsv[:, 2] > 35) & (hsv[:, 2] < 250)
    if keep.sum() > 20:
        pix = pix[keep]
    luma = pix @ np.array([0.2126, 0.7152, 0.0722])
    lo, hi = np.percentile(luma, [20, 85])
    pix = pix[(luma >= lo) & (luma <= hi)]
    rgb = np.median(pix, axis=0).round().astype(np.uint8)
    rgbp = np.array([tuple(bytes.fromhex(c[1:])) for c in SWATCH.values()], dtype=np.uint8)
    lab = cv2.cvtColor(np.vstack([rgb, rgbp]).reshape(-1, 1, 3).astype(np.float32) / 255, cv2.COLOR_RGB2LAB).reshape(-1, 3)
    dist = np.sqrt((((lab[1:] - lab[0]) * np.array([1.5, 0.65, 0.65])) ** 2).sum(axis=1))
    table_shade = list(SWATCH)[int(np.argmin(dist))]
    if CALIBRATION is not None:
        # ESPN portraits: matched to how the team's own picks of each shade sample under the same lighting (skin_calibration_espn.json).
        # The match is on ITA (atan2(L - 50, b*), degrees), which leaves redness out: flushed light faces read dark otherwise.
        ita = float(np.degrees(np.arctan2(lab[0][0] - 50.0, lab[0][2])))
        dist = np.array([abs(ita - CALIBRATION[s]) for s in SWATCH], dtype=np.float32)
    idx = int(np.argmin(dist)); shade = list(SWATCH)[idx]
    margin = sorted(dist)[1] - sorted(dist)[0]
    if CALIBRATION is not None:
        # ITA degrees: neighbouring shades sit about 10 apart, so "close" and "distant" scale to that.
        margin, far = margin / 4.0 * 2.5, float(dist[idx]) > 12
    else:
        far = float(dist[idx]) > 25
    reasons = []
    if margin < 2.5: reasons.append("nearest two palette shades are close")
    if min(w, h) < 70: reasons.append("small face sample")
    if far: reasons.append("nearest shade is still a distant match")
    if "Provisional" in method: reasons.append("face detector fallback")
    if margin < 2.5 or min(w, h) < 70: conf = "low"
    if conf != "low" and margin > 7 and min(w, h) > 120 and not far: conf = "high"
    if far: conf = "low"
    return shade, im, {
        "method": method, "confidence": conf, "confidence_reasons": reasons, "sample_rgb": list(map(int, rgb)),
        "selected_hex": SWATCH[shade], "distance": round(float(dist[idx]), 2), "runner_up_margin": round(float(margin), 2),
        "matched_against": "ITA against the team's calibrated ESPN shade references (distance in degrees)" if CALIBRATION is not None else "game swatches", "raw_swatch_match": table_shade,
        "sample_regions_xyxy": rects, "face_xywh": [x, y, w, h], "image_size": list(im.size), "sample_pixels": int(len(pix)),
    }


def sheet(team, rows, path):
    cols, cw, ch = 6, 230, 300
    n = len(rows)
    img = Image.new("RGB", (cols * cw + 20, ((n + cols - 1) // cols) * ch + 60), "#14181f")
    dr = ImageDraw.Draw(img)
    font, small = ImageFont.truetype(FONT, 15), ImageFont.truetype(FONT, 12)
    dr.text((12, 14), f"{team}: portrait crop (cyan face, yellow samples) / sampled colour / game swatch", fill="white", font=font)
    for i, (p, im, ev) in enumerate(rows):
        xx, yy = 10 + (i % cols) * cw, 50 + (i // cols) * ch
        crop = im.copy(); d = ImageDraw.Draw(crop)
        x, y, w, h = ev["face_xywh"]
        d.rectangle((x, y, x + w, y + h), outline="#00d8ff", width=3)
        for r in ev["sample_regions_xyxy"]:
            d.rectangle(r, outline="#ffec00", width=2)
        crop = crop.crop((max(0, x - w * 0.4), max(0, y - h * 0.3), min(crop.width, x + w * 1.4), min(crop.height, y + h * 1.3)))
        crop.thumbnail((210, 180))
        img.paste(crop, (xx, yy))
        dr.text((xx, yy + 186), f"#{p.get('number', '')} {p.get('first', '')} {p.get('last', '')}"[:30], fill="white", font=small)
        dr.rectangle((xx, yy + 206, xx + 60, yy + 250), fill=tuple(ev["sample_rgb"]))
        dr.rectangle((xx + 66, yy + 206, xx + 126, yy + 250), fill=SWATCH[p["_shade"]])
        col = {"high": "#7ee787", "medium": "#e3b341", "low": "#ff7b72"}[ev["confidence"]]
        dr.text((xx + 134, yy + 208), f"skin {p['_shade']}\n{ev['confidence']}\nd {ev['distance']} m {ev['runner_up_margin']}", fill=col, font=small)
        dr.text((xx, yy + 256), "sampled / game", fill="#aeb8c7", font=small)
    img.save(path, quality=88)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--players", default=str(ROOT / "build" / "blitz-rosters" / "players.json"))
    ap.add_argument("--all", action="store_true", help="every active player, not only those without a shade")
    ap.add_argument("--ids", default="", help="only these ids (comma-separated)")
    ap.add_argument("--apply", action="store_true", help="write the shades into the players file")
    ap.add_argument("--calibration", default=str(ROOT / "tools" / "skin_calibration_espn.json"))
    ap.add_argument("--raw", action="store_true", help="match the game swatches directly (the Pac-12 table, uncalibrated)")
    a = ap.parse_args()
    global CALIBRATION
    if not a.raw:
        CALIBRATION = {int(s): v["ita"] for s, v in json.loads(Path(a.calibration).read_text())["shades"].items()}
    P = json.loads(Path(a.players).read_text())
    players = P["players"]
    ids = [i for i in a.ids.split(",") if i] or [pid for pid, p in players.items()
                                                 if p.get("team") and p.get("status") == "active" and (a.all or p.get("skin") is None)]
    OUT.mkdir(parents=True, exist_ok=True)
    evidence, missing, by_team = {}, [], {}
    for n, pid in enumerate(ids, 1):
        p = players[pid]
        img, url = fetch(pid)
        if img is None:
            missing.append({"id": pid, "team": p.get("team"), "name": f"{p.get('first')} {p.get('last')}", "why": "no official portrait found"})
            continue
        try:
            shade, im, ev = appearance(img)
        except Exception as e:
            missing.append({"id": pid, "team": p.get("team"), "name": f"{p.get('first')} {p.get('last')}", "why": f"measurement failed: {e}"})
            continue
        ev.update(portrait=url, accessed=time.strftime("%Y-%m-%d"), skin=shade, team=p.get("team"), name=f"{p.get('first')} {p.get('last')}")
        evidence[pid] = ev
        by_team.setdefault(p.get("team"), []).append((dict(p, _shade=shade), im, ev))
        if n % 50 == 0:
            print(f"  {n}/{len(ids)}")
    (OUT / "sheets").mkdir(exist_ok=True)
    for team, rows in sorted(by_team.items(), key=lambda kv: str(kv[0])):
        rows.sort(key=lambda r: (str(r[0].get("depth", "zz")), r[0].get("last", "")))
        sheet(team, rows, OUT / "sheets" / f"{team}.jpg")
    old = json.loads((OUT / "evidence.json").read_text()) if (OUT / "evidence.json").exists() else {}
    old.update(evidence)
    (OUT / "evidence.json").write_text(json.dumps(old, indent=1) + "\n")
    (OUT / "missing.json").write_text(json.dumps(missing, indent=1) + "\n")
    conf = {}
    for ev in evidence.values():
        conf[ev["confidence"]] = conf.get(ev["confidence"], 0) + 1
    print(f"{len(evidence)} measured ({conf}), {len(missing)} without a usable portrait; sheets in {OUT / 'sheets'}")
    if a.apply:
        skipped = [pid for pid, ev in evidence.items() if "Provisional" in ev["method"]]
        for pid, ev in evidence.items():
            if pid not in skipped:  # no face found: needs a face box by hand (as the Pac-12 run's five did), not a guess
                players[pid]["skin"] = ev["skin"]
        if skipped:
            print(f"left {len(skipped)} without a shade (face detector fallback): " + ", ".join(evidence[p]["name"] for p in skipped))
        evidence = {p: e for p, e in evidence.items() if p not in skipped}
        Path(a.players).write_text(json.dumps(P, indent=1, ensure_ascii=False) + "\n")
        print(f"wrote {len(evidence)} shades into {a.players}")


if __name__ == "__main__":
    main()
