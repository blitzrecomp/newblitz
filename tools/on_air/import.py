#!/usr/bin/env python3
"""On Air's score bugs, from a design handoff folder into assets/on_air (src/game/on_air.cpp reads them).

  tools/on_air/import.py <handoff>/OnAir            every package, and the fonts
  tools/on_air/import.py <handoff>/OnAir --doors snowfall   that package's closing doors too (build/on_air_doors: a separate download, not in the app)

Per style: <style>/<W>x<H>/layout.json (the groups and event boxes; the handoff's sample teams and scores are dropped)
and slices/, only what a layout names. A layer for something the game can't fill in (timeouts, a play clock, records) stops
the import: the packages have had none since the handoff's fourth revision.

The fonts are cut to plain ASCII and renamed: RmlUi picks a face by family name, and the app's own Inter and Barlow
Condensed are other weights. Each one's ascent and descent are set so that a capital or a digit sits in the exact middle
of its line, which is how the layouts place text; fonts.json has the widths, for squeezing a long value into its box.
"""
import argparse, colorsys, functools, hashlib, io, json, shutil
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from PIL import Image, ImageDraw, ImageFilter

from redraw import redraw

ROOT = Path(__file__).resolve().parent.parent.parent
SIZES = ["1920x1080", "1280x720", "1280x960"]
KNOWN = {"always", "down", "ownerA", "ownerB", "callA", "callB"}  # src/game/on_air.cpp's flags
FONTS = {  # the layouts' key: file, Inter's weight
    "inter": ("InterVariable.ttf", 830), "medium": ("InterVariable.ttf", 715), "cond": ("BarlowCondensed-Bold.ttf", None),
    "italic": ("BarlowCondensed-ExtraBoldItalic.ttf", None), "anton": ("Anton-Regular.ttf", None),
}


def png(src, paint=None):
    """Lossless, whichever is smaller: a fresh encode or the original. paint: a pair of colours, the first becomes the second."""
    image = Image.open(src).convert("RGBA")
    if paint:
        (h0, l0, s0), (h1, l1, s1) = (colorsys.rgb_to_hls(*(int(c[i:i + 2], 16) / 255 for i in (1, 3, 5))) for c in paint)
        @functools.cache
        def change(p):
            h, l, s = colorsys.rgb_to_hls(*(v / 255 for v in p[:3]))
            if s < 0.2 or abs((h - h0 + 0.5) % 1 - 0.5) > 0.08:
                return p
            l = l * l1 / l0 if l < l0 else 1 - (1 - l) * (1 - l1) / (1 - l0)
            return tuple(round(255 * v) for v in colorsys.hls_to_rgb(h1, l, min(1, s * s1 / s0))) + p[3:]
        image.putdata([change(p) for p in image.getdata()])
    out = io.BytesIO()
    image.save(out, "PNG", optimize=True)
    return out.getvalue() if paint else min(src.read_bytes(), out.getvalue(), key=len)


def backed(data):
    """Air's ground has nothing behind its white words: a soft dark one, so they read over snow and white jerseys."""
    ground = Image.open(io.BytesIO(data)).convert("RGBA")
    w, h = ground.size
    shade = Image.new("L", ground.size, 0)
    ImageDraw.Draw(shade).rounded_rectangle((w * 0.02, h * 0.30, w * 0.98, h * 0.97), h * 0.12, fill=150)
    back = Image.new("RGBA", ground.size, (8, 12, 20, 0))
    back.putalpha(shade.filter(ImageFilter.GaussianBlur(h * 0.03)))
    back.alpha_composite(ground)
    out = io.BytesIO()
    back.save(out, "PNG", optimize=True)
    return out.getvalue()


def bugs(handoff, out):
    for pkg in sorted((handoff / "packages").iterdir()):
        if not pkg.is_dir():
            continue
        style = pkg.name.split("-", 1)[1]
        for size in [s + part for s in SIZES for part in ("", "/tv")]:  # the upper left corner's, and where TV has it
            src = pkg / size
            layout = json.loads((src / "layout.json").read_text())
            dst = out / style.lower() / size
            dst.mkdir(parents=True, exist_ok=True)

            def picture(name, paint=None):  # one copy of each in the style's own folder: most repeat, in the looks and the sizes
                data = png(src / name, paint)
                if style == "Air" and Path(name).stem == "bug_ground":
                    data = backed(data)
                file = f"{Path(name).stem}-{hashlib.sha1(data).hexdigest()[:8]}.png"
                (out / style.lower() / "slices").mkdir(exist_ok=True)
                (out / style.lower() / "slices" / file).write_bytes(data)
                return "../" * (1 + size.count("/")) + "slices/" + file

            def tidy(group, box=None):
                layers = []
                for layer in group["layers"]:
                    if layer["when"] not in KNOWN:
                        raise SystemExit(f"{style} {size}: a layer for {layer['when']}")
                    keep = {k: layer[k] for k in ("field", "box", "tint", "when", "runtime", "font", "px", "color", "shadowPx") if layer.get(k) not in (None, 0)}
                    if "sprite" in layer and "runtime" not in layer:
                        keep["sprite"] = picture(layer["sprite"])
                    layers.append(keep)
                return {"box": box or group["box"], "layers": layers}

            groups = {name: tidy(group) for name, group in layout["groups"].items()}
            for name, look in layout.get("eventLooks", {}).items():  # the card's other colours: a gain, a loss, a turnover
                groups["event." + name] = {**tidy(look, layout["groups"]["event"]["box"]), "palette": look["palette"]}
            meters = []
            if "turbo" in layout:
                turbo = layout["turbo"]
                if "bug" in turbo:  # narrower, with the meters at its ends
                    groups["bug.turbo"] = tidy(turbo["bug"])
                # The game's own colours, as on its markers over the players: 2 is green and 3 is red. The handoff has them the other way round.
                colour = {s["player"]: s["color"] for s in turbo["slots"]}
                for slot in sorted(turbo["slots"], key=lambda s: s["player"]):
                    n = slot["player"]
                    paint = (colour[n], colour[5 - n]) if n in (2, 3) else None
                    meters.append({"box": slot["box"], "sprite": picture(slot["sprite"], paint), "fill": slot["fill"]["box"], "fillSprite": picture(slot["fill"]["sprite"], paint)})
            (dst / "layout.json").write_text(json.dumps(
                {"version": layout["version"], "style": style, "screen": layout["screen"], "eventAnchors": layout["eventAnchors"], "groups": groups,
                 **({"meters": meters} if meters else {})}, separators=(",", ":")) + "\n")


def fonts(handoff, out):
    out.mkdir(parents=True, exist_ok=True)
    widths = {}
    for key, (file, weight) in FONTS.items():
        font = TTFont(handoff / "fonts" / file)
        if weight:
            font = instancer.instantiateVariableFont(font, {"wght": weight, **({"opsz": font["fvar"].axes[0].minValue} if any(a.axisTag == "opsz" for a in font["fvar"].axes) else {})})
        # Digits all as wide as each other, where the font has them, so a clock doesn't shiver.
        cmap = font.getBestCmap()
        order = set(font.getGlyphOrder())
        tab = {c: cmap[c] + ".tf" for c in range(0x30, 0x3A)}
        if not all(g in order for g in tab.values()) and "GSUB" in font:
            gsub = font["GSUB"].table
            for rec in gsub.FeatureList.FeatureRecord:
                if rec.FeatureTag != "tnum":
                    continue
                for i in rec.Feature.LookupListIndex:
                    for st in gsub.LookupList.Lookup[i].SubTable:
                        st = getattr(st, "ExtSubTable", st)
                        for c in range(0x30, 0x3A):
                            if cmap[c] in getattr(st, "mapping", {}):
                                tab[c] = st.mapping[cmap[c]]
        for table in font["cmap"].tables:
            for c, g in tab.items():
                if c in table.cmap and g in order:
                    table.cmap[c] = g
        opt = subset.Options()
        opt.layout_features = []
        opt.hinting = False
        opt.name_IDs = [0, 13, 14]
        s = subset.Subsetter(opt)
        s.populate(unicodes=range(0x20, 0x7F))
        s.subset(font)
        family = "OnAir" + key.capitalize()
        name = font["name"]
        for i, text in {1: family, 2: "Regular", 3: family, 4: family, 6: family}.items():
            name.setName(text, i, 3, 1, 0x409)
            name.setName(text, i, 1, 0, 0)
        os2, hhea = font["OS/2"], font["hhea"]
        os2.usWeightClass = 400
        os2.fsSelection = (os2.fsSelection & ~0x21) | 0x40
        font["head"].macStyle = 0
        if "post" in font:
            font["post"].italicAngle = 0  # one face a family: nothing to pick an italic by
        glyphs, cm, em = font["glyf"], font.getBestCmap(), font["head"].unitsPerEm
        cap = glyphs[cm[ord("0")]].yMax
        descent = round(0.25 * em)
        hhea.ascent, hhea.descent, hhea.lineGap = cap + descent, -descent, 0
        os2.sTypoAscender, os2.sTypoDescender, os2.sTypoLineGap = cap + descent, -descent, 0
        os2.usWinAscent, os2.usWinDescent = cap + descent, descent
        font.save(out / f"{family}.ttf")
        widths[key] = {"family": family, "cap": round(cap / em, 4), "advance": [round(font["hmtx"][cm[c]][0] / em, 4) for c in range(0x20, 0x7F)]}
    (out / "fonts.json").write_text(json.dumps(widths, separators=(",", ":")) + "\n")
    for lic in ("Inter-OFL.txt", "BarlowCondensed-OFL.txt", "Anton-OFL.txt"):
        shutil.copy(handoff / "fonts" / lic, out / lic)


def doors(handoff, out, style, quality):
    src_pkg = next(p for p in (handoff / "packages").iterdir() if p.name.split("-", 1)[-1].lower() == style)
    for size in ("1920x1080", "1280x960"):  # a 1280x720 window shows the 1920x1080 ones
        src, dst = src_pkg / size / "bumper", out / style / size
        dst.mkdir(parents=True, exist_ok=True)
        for part in ("left", "right"):  # opaque: JPEG
            Image.open(src / f"{part}.png").convert("RGB").save(dst / f"{part}.jpg", quality=quality, subsampling=0, optimize=True)
        (dst / "title.png").write_bytes(png(src / "title.png"))
        layout = json.loads((src / "layout.json").read_text())
        title = next(l for l in layout["layers"] if "oneOf" in l)
        (dst / "layout.json").write_text(json.dumps({"screen": layout["screen"], "title": title["closed"]}, separators=(",", ":")) + "\n")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("handoff", type=Path)
    p.add_argument("--doors", nargs="*", default=[])
    p.add_argument("--quality", type=int, default=90)
    a = p.parse_args()
    bugs(a.handoff, ROOT / "assets/on_air")
    redraw(ROOT / "assets/on_air")  # the ones drawn again since
    fonts(a.handoff, ROOT / "assets/on_air/fonts")
    for style in a.doors:
        doors(a.handoff, ROOT / "build/on_air_doors", style, a.quality)
