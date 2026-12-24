"""The bugs whose panels didn't meet cleanly, drawn again from how television has them (team, 2026-12-24): Quad, Capsule,
Gilt, Ignition and Pennant, and Marquee, which had Gilt's faults. Import.py runs it last, over what it made from the handoff.

What the broadcasts do and these now do: panels meet edge to edge with one line around the lot, never a line through; nothing
behind the bug shows through it; Quad's down is a tab exactly as wide as the team over it; Capsule's clock is as tall as its
bar; Gilt's down has the colour of the team with the ball and its mark hangs from the bar's edge over that team's score;
Ignition's cells are lit from below in their team's colour; Pennant's marks and words share one middle.

Everything's in the pixels of the 1920x1080 layout, drawn four times as big and brought down to each size. A tinted picture
is multiplied by its colour, so its own greys are its shading.
"""
import hashlib, io, json, math
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFont

SS = 4
SIZES = ["1920x1080/tv", "1280x720/tv", "1280x960/tv"]
INK = "#ffffff"


def rgba(c, a=None):
    c = c.lstrip("#")
    v = tuple(int(c[i:i + 2], 16) for i in range(0, len(c), 2))
    return (v + (255,))[:4] if a is None else v[:3] + (a,)


class Art:
    """One picture as big as the bug."""

    def __init__(self, w, h, scale):
        self.w, self.h, self.k = w, h, scale * SS
        self.size = (round(w * scale), round(h * scale))
        self.im = Image.new("RGBA", (self.size[0] * SS, self.size[1] * SS), (0, 0, 0, 0))

    def mask(self, shape):
        m = Image.new("L", self.im.size, 0)
        d, k = ImageDraw.Draw(m), self.k
        kind, *v = shape
        if kind == "poly":
            d.polygon([(x * k, y * k) for x, y in v[0]], fill=255)
        else:  # box: left, top, right, bottom, radius, which corners (left top, right top, right bottom, left bottom)
            x0, y0, x1, y1, r, corners = v
            l, t, rr, u = x0 * k, y0 * k, x1 * k - 1, y1 * k - 1
            q = min(r * k, (u - t) / 2, (rr - l) / 2)
            d.rectangle((l, t, rr, u), fill=255)
            for on, sx, sy, cx, cy in zip(corners, (l, rr - q, rr - q, l), (t, t, u - q, u - q), (l, rr - 2 * q, rr - 2 * q, l), (t, t, u - 2 * q, u - 2 * q)):
                if on and q >= 1:  # PIL's own rounded rectangle can't have two whole ends
                    d.rectangle((sx, sy, sx + q, sy + q), fill=0)
                    d.pieslice((cx, cy, cx + 2 * q, cy + 2 * q), 0, 360, fill=255)
        return m

    def fill(self, shape, stops, across=False, clip=None, hole=None):
        """stops: a colour, or (place 0 to 1, colour) pairs down (or across) the shape's own box."""
        m = self.mask(shape)
        if clip:
            m = ImageChops.multiply(m, self.mask(clip))
        if hole:
            m = ImageChops.subtract(m, self.mask(hole))
        if isinstance(stops, str):
            stops = [(0, stops), (1, stops)]
        box = self.mask(shape).getbbox()
        if box is None:
            return self
        n = box[2] - box[0] if across else box[3] - box[1]
        line = Image.new("RGBA", (n, 1))
        px = line.load()
        stops = [(p, rgba(c)) for p, c in stops]
        for i in range(n):
            t = i / max(1, n - 1)
            a, b = stops[0], stops[-1]
            for s, e in zip(stops, stops[1:]):
                if s[0] <= t <= e[0]:
                    a, b = s, e
                    break
            f = 0 if b[0] == a[0] else min(1, max(0, (t - a[0]) / (b[0] - a[0])))
            px[i, 0] = tuple(round(u + (v - u) * f) for u, v in zip(a[1], b[1]))
        if not across:
            line = line.rotate(-90, expand=True)
        paint = Image.new("RGBA", self.im.size, (0, 0, 0, 0))
        paint.paste(line.resize((box[2] - box[0], box[3] - box[1])), box[:2])
        paint.putalpha(ImageChops.multiply(paint.getchannel("A"), m))
        self.im = Image.alpha_composite(self.im, paint)
        return self

    def edge(self, shape, inner, stops, across=False):
        """What's in a shape and not in the one inside it."""
        return self.fill(shape, stops, across, hole=inner)

    def slashes(self, clip, step, thick, colour, lean=0.6):
        m = Image.new("L", self.im.size, 0)
        d, k = ImageDraw.Draw(m), self.k
        x = -self.h
        while x < self.w + self.h:
            d.line((x * k, 0, (x - lean * self.h) * k, self.h * k), fill=255, width=max(1, round(thick * k)))
            x += step
        paint = Image.new("RGBA", self.im.size, rgba(colour, 0))
        paint.putalpha(ImageChops.multiply(m, self.mask(clip)).point(lambda v: v * rgba(colour)[3] // 255))
        self.im = Image.alpha_composite(self.im, paint)
        return self

    def dots(self, clip, step, size, colour):
        m = Image.new("L", self.im.size, 0)
        d, k = ImageDraw.Draw(m), self.k
        for row in range(int(self.h / step) + 1):
            for col in range(int(self.w / step) + 1):
                x, y = (col + (row % 2) * 0.5) * step, row * step
                d.ellipse((x * k, y * k, (x + size) * k, (y + size) * k), fill=255)
        paint = Image.new("RGBA", self.im.size, rgba(colour, 0))
        paint.putalpha(ImageChops.multiply(m, self.mask(clip)).point(lambda v: v * rgba(colour)[3] // 255))
        self.im = Image.alpha_composite(self.im, paint)
        return self

    def done(self):
        return self.im.resize(self.size, Image.LANCZOS)


class Bug:
    """A style's "bug" group, made again layer by layer. keep() takes one of the handoff's own pictures along."""

    def __init__(self, folder, size, w, h):
        self.dir, self.path = folder, folder / size / "layout.json"
        self.up = "../" * (1 + size.count("/"))
        self.layout = json.loads(self.path.read_text())
        self.group = self.layout["groups"]["bug"]
        self.w, self.h, self.k = w, h, self.group["box"][2] / w
        self.old, self.layers = self.group["layers"], []

    def art(self):
        return Art(self.w, self.h, self.k)

    def box(self, b):
        x0, y0, x1, y1 = round(b[0] * self.k), round(b[1] * self.k), round((b[0] + b[2]) * self.k), round((b[1] + b[3]) * self.k)
        return [x0, y0, x1 - x0, y1 - y0]

    def store(self, name, im):
        out = io.BytesIO()
        im.save(out, "PNG", optimize=True)
        file = f"{name}-{hashlib.sha1(out.getvalue()).hexdigest()[:8]}.png"
        (self.dir / "slices" / file).write_bytes(out.getvalue())
        return self.up + "slices/" + file

    def add(self, name, art, tint=None, when="always"):
        im = art.done()
        b = im.getbbox()  # only the part with something in it
        layer = {"box": [b[0], b[1], b[2] - b[0], b[3] - b[1]], "when": when, "sprite": self.store("bug_" + name, im.crop(b))}
        if tint:
            layer["tint"] = tint
        self.layers.append(layer)

    def keep(self, name, box):
        """The New Blitz mark, from the handoff's picture at its own size or smaller."""
        layer = dict(next(l for l in self.old if ("/bug_" + name + "-") in l.get("sprite", "")))
        im = Image.open(self.dir / "slices" / layer["sprite"].split("/")[-1]).convert("RGBA")
        im = im.crop(im.getbbox())
        want = self.box(box)
        f = min(want[2] / im.width, want[3] / im.height)
        im = im.resize((round(im.width * f), round(im.height * f)), Image.LANCZOS)
        layer["box"] = [want[0] + (want[2] - im.width) // 2, want[1] + (want[3] - im.height) // 2, *im.size]
        layer["sprite"] = self.store("bug_" + name, im)
        self.layers.append(layer)

    def logo(self, side, box):
        self.layers.append({"box": self.box(box), "when": "always", "runtime": "logo" + side})

    def text(self, field, box, font, px, color=INK, when="always", shadow=0):
        layer = {"field": field, "box": self.box(box), "when": when, "font": font, "px": max(10, round(px * self.k)), "color": color}
        if shadow:
            layer["shadowPx"] = max(1, round(shadow * self.k))
        self.layers.append(layer)

    def save(self):
        self.group["layers"] = self.layers
        self.path.write_text(json.dumps(self.layout, separators=(",", ":")) + "\n")


def mirror(w, shape):
    kind, *v = shape
    if kind == "poly":
        return ("poly", [(w - x, y) for x, y in v[0]])
    x0, y0, x1, y1, r, c = v
    return ("box", w - x1, y0, w - x0, y1, r, (c[1], c[0], c[3], c[2]))


def box(x0, y0, x1, y1, r=0, corners=(1, 1, 1, 1)):
    return ("box", x0, y0, x1, y1, r, corners)


def sides(b, shape):
    return (("A", shape), ("B", mirror(b.w, shape)))


def flip(b, side, bx):
    return bx if side == "A" else [b.w - bx[0] - bx[2], bx[1], bx[2], bx[3]]


def pointer(b, side, x, y, w, h, out):
    """The mark by the team with the ball. out: which way side A's points; B's is its mirror."""
    pts = {"right": [(x, y), (x + w, y + h / 2), (x, y + h)], "left": [(x + w, y), (x, y + h / 2), (x + w, y + h)], "down": [(x, y), (x + w, y), (x + w / 2, y + h)]}[out]
    shape = ("poly", pts)
    b.add("ball_" + side, b.art().fill(shape if side == "A" else mirror(b.w, shape), "#ffe14a"), when="owner" + side)


def quad(b):
    top, low, foot = 4, 97, 137
    wing, hub = box(4, top, 430, low, 8, (1, 0, 0, 1)), box(430, top, 607, low)
    bar = box(4, top, 1033, low, 8)
    b.add("ground", b.art().fill(bar, "#0a0f16"))
    for s, tab in sides(b, box(4, 82, 430, foot, 8, (0, 0, 1, 1))):  # from behind the wing, so its corner is filled too
        b.add("shelf_" + s, b.art().fill(tab, [(0, "#a0a0a0"), (0.3, "#8c8c8c"), (1, "#a8a8a8")]).edge(tab, mirror(b.w, box(5.5, 80, 428.5, foot - 1.5, 7, (0, 0, 1, 1))) if s == "B" else box(5.5, 80, 428.5, foot - 1.5, 7, (0, 0, 1, 1)), "#ffffff60"), "team" + s, "call" + s)
    for s, shape in sides(b, wing):
        b.add("team_" + s, b.art().fill(shape, [(0, "#ffffff"), (0.5, "#ececec"), (1, "#bdbdbd")]), "team" + s)
    b.add("finish", b.art()
          .fill(box(4, top, 430, 50, 8, (1, 0, 0, 0)), [(0, "#ffffff3c"), (1, "#ffffff00")]).fill(box(607, top, 1033, 50, 8, (0, 1, 0, 0)), [(0, "#ffffff3c"), (1, "#ffffff00")])
          .fill(hub, [(0, "#2d3643"), (0.45, "#0c1117"), (1, "#18222e")])
          .edge(bar, box(5.5, top + 1.5, 1031.5, low - 1.5, 7), "#dbeafa70")
          .fill(box(429, top, 430.5, low), "#00000090").fill(box(606.5, top, 608, low), "#00000090")
          .fill(box(299, 22, 300.5, 79), "#ffffff90").fill(box(736.5, 22, 738, 79), "#ffffff90"))
    b.keep("new_blitz", [454, 7, 129, 28])
    for s in "AB":
        b.logo(s, flip(b, s, [14, 11, 80, 80]))
        b.text("team" + s, flip(b, s, [102, 12, 187, 77]), "inter", 50)
        b.text("score" + s, flip(b, s, [308, 8, 114, 85]), "inter", 62, shadow=1)
        b.text("down", flip(b, s, [117, 98, 200, 38]), "inter", 31, when="call" + s)
        pointer(b, s, 330, 108, 13, 18, "right")
    b.text("clock", [440, 36, 157, 34], "inter", 36)
    b.text("quarter", [440, 70, 157, 24], "inter", 23, "#e7edf7")


def capsule(b):
    y0, y1, r = 4, 112, 54
    bar, hub = box(4, y0, 1517, y1, r), box(562, y0, 959, y1, r)
    b.add("ground", b.art().fill(bar, [(0, "#23272e"), (0.5, "#07090c"), (1, "#101318")]))
    for s, zone in sides(b, box(152, y0, 760.5, y1, r, (1, 0, 0, 1))):
        b.add("team_" + s, b.art().fill(zone, [(0, "#ffffff"), (0.55, "#e4e4e4"), (1, "#b4b4b4")]), "team" + s)
    pills = b.art()
    for s, pill in sides(b, box(410, y0, 700, y1, r, (1, 0, 0, 1))):  # it runs in behind the clock
        inside = box(412, y0 + 2, 700, y1 - 2, r - 2, (1, 0, 0, 1))
        pills.fill(pill, [(0, "#ffffff50"), (0.6, "#ffffff28"), (1, "#ffffff40")]).edge(pill, inside if s == "A" else mirror(b.w, inside), "#ffffff90")
    b.add("pill", pills.fill(hub, [(0, "#222a35"), (0.5, "#070b11"), (1, "#121923")]).edge(hub, box(564, y0 + 2, 957, y1 - 2, r - 2), "#ffffff70")
          .edge(bar, box(5.5, y0 + 1.5, 1515.5, y1 - 1.5, r - 1.5), "#dbeafa80"))
    b.keep("new_blitz", [30, 17, 112, 82])
    for s in "AB":
        b.logo(s, flip(b, s, [172, 18, 80, 80]))
        b.text("team" + s, flip(b, s, [254, 12, 126, 92]), "cond", 52)
        b.text("score" + s, flip(b, s, [424, 10, 136, 96]), "cond", 77)
        pointer(b, s, 387, 48, 14, 20, "left")
    b.text("quarter", [600, 12, 122, 46], "inter", 33)
    b.text("clock", [728, 12, 190, 46], "inter", 44)
    b.text("down", [600, 60, 321, 40], "inter", 37)
    b.text("series", [1379, 16, 118, 84], "italic", 44)


def gilt(b):
    y0, y1, gold = 27, 139, [(0, "#8a6a2c"), (0.25, "#ffe9a8"), (0.5, "#c99a45"), (0.75, "#ffe9a8"), (1, "#8a6a2c")]
    bar = box(4, y0, 1778, y1, 3)
    b.add("ground", b.art().fill(bar, [(0, "#1c1e22"), (0.5, "#060709"), (1, "#0e0f12")]))
    for s, zone in sides(b, box(4, y0, 306, y1, 3, (1, 0, 0, 1))):
        b.add("team_" + s, b.art().fill(zone, [(0, "#ffffff"), (0.55, "#dcdcdc"), (1, "#9c9c9c")]), "team" + s)
    trim = b.art().slashes(bar, 7, 1, "#ffffff10")
    for s, tile in sides(b, box(306, y0, 438, y1)):
        trim.fill(tile, [(0, "#8d9299"), (0.22, "#e9ecef"), (0.5, "#ffffff"), (0.78, "#e9ecef"), (1, "#8d9299")], across=True)
        trim.fill(tile, [(0, "#ffffff00"), (0.6, "#00000000"), (1, "#0000003c")])
        for x in (306, 435):
            line = box(x, y0, x + 3, y1)
            trim.fill(line if s == "A" else mirror(b.w, line), [(0, "#ffe9a8"), (0.5, "#c99a45"), (1, "#ffe9a8")])
    trim.fill(box(4, y0, 1778, y0 + 2.5), gold, across=True).fill(box(4, y1 - 2.5, 1778, y1), gold, across=True)
    b.add("trim", trim)
    tab = [(644, 27), (668, 3), (1114, 3), (1138, 27), (1114, 70), (668, 70)]
    inside = [(647.5, 27), (669.3, 5.5), (1112.7, 5.5), (1134.5, 27), (1112.3, 67.5), (669.7, 67.5)]
    b.add("tab", b.art().fill(("poly", tab), [(0, "#ffffff"), (0.5, "#d8d8d8"), (1, "#8e8e8e")]), "possession")
    b.add("tab_edge", b.art().edge(("poly", tab), ("poly", inside), gold, across=True).fill(box(847, 82, 849, 128), "#c99a45"))
    for s in "AB":
        b.text("team" + s, flip(b, s, [14, 33, 282, 100]), "inter", 64)
        b.logo(s, flip(b, s, [317, 28, 110, 110]))
        b.text("score" + s, flip(b, s, [452, 38, 194, 96]), "inter", 84)
        pointer(b, s, 538, 29.5, 22, 14, "down")
    b.text("down", [676, 6, 430, 62], "inter", 46)
    b.text("quarter", [682, 78, 160, 54], "inter", 39)
    b.text("clock", [856, 78, 244, 54], "inter", 50)


def ignition(b):
    y0, y1 = 2, 93
    cells = {"brand": (3, 272), "A": (278, 665), "B": (671, 1058), "clock": (1064, 1404), "down": (1410, 1717)}
    b.add("ground", b.art().fill(box(0, 0, 1720, 95, 4), "#030406"))
    base = b.art()
    for name, (x0, x1) in cells.items():
        base.fill(box(x0, y0, x1, y1, 3), [(0, "#1b1f25"), (0.35, "#07090c"), (1, "#07090c" if name != "brand" else "#14171c")])
    b.add("cells", base)

    def lit(x0, x1):  # a line along the top, a brighter one along the bottom, and its light on the cell
        cell = box(x0, y0, x1, y1, 3)
        return (b.art().fill(cell, [(0, "#ffffff00"), (0.42, "#ffffff0c"), (0.75, "#ffffff58"), (1, "#ffffffb8")])
                .edge(cell, box(x0 + 1.5, y0 + 1.5, x1 - 1.5, y1 - 1.5, 2), [(0, "#ffffffd0"), (0.4, "#ffffff50"), (1, "#ffffffd0")])
                .fill(box(x0, y1 - 5, x1, y1, 3, (0, 0, 1, 1)), "#ffffff"))
    b.add("lit_A", lit(*cells["A"]), "glowA")
    b.add("lit_B", lit(*cells["B"]), "glowB")
    b.add("lit_clock", lit(*cells["clock"]), "#a9b4c2")
    b.add("lit_idle", b.art().edge(box(*(cells["down"][0], y0, cells["down"][1], y1), 3), box(cells["down"][0] + 1.5, y0 + 1.5, cells["down"][1] - 1.5, y1 - 1.5, 2), "#a9b4c260"))
    b.add("situation", lit(*cells["down"]), "glowBall", "down")
    b.add("dividers", b.art().fill(box(1194, 18, 1196, 76), "#ffffff70"))
    b.keep("new_blitz", [20, 9, 236, 77])
    for s in "AB":
        f = (lambda bx: bx if s == "A" else [1336 - bx[0] - bx[2], *bx[1:]])  # the pair's middle is at 668
        b.logo(s, f([291, 9, 74, 74]))
        b.text("team" + s, f([372, 7, 126, 78]), "cond", 51)
        b.text("score" + s, f([502, 7, 129, 78]), "inter", 66, shadow=1)
        x = f([647, 0, 16, 0])[0]
        pts = [(x + 16, 35), (x, 47), (x + 16, 59)] if s == "A" else [(x, 35), (x + 16, 47), (x, 59)]
        b.add("ball_" + s, b.art().fill(("poly", pts), "#ffe14a"), when="owner" + s)
    b.text("quarter", [1068, 7, 124, 78], "inter", 42)
    b.text("clock", [1200, 7, 200, 78], "inter", 53)
    b.text("down", [1414, 7, 299, 78], "inter", 46)


def pennant(b):
    y0, y1, mid = 8, 96, 438
    bar = ("poly", [(36, y0), (840, y0), (824, y1), (52, y1)])
    tab, inner = box(189, y1 - 1, 687, 148), box(191.5, y1 + 1.5, 684.5, 145.5)
    b.add("ground", b.art().fill(bar, "#0a0f16").fill(tab, "#ffffff").fill(inner, "#090c12"))
    for s, half in (("A", box(0, y0, mid, y1)), ("B", box(mid, y0, b.w, y1))):
        b.add("team_" + s, b.art().fill(half, [(0, "#ffffff"), (0.6, "#ebebeb"), (1, "#c4c4c4")], clip=bar), "team" + s)
    finish = b.art().dots(bar, 6, 1.8, "#00000030")  # a jersey's mesh
    finish.fill(("poly", [(36, y0), (840, y0), (839.6, y0 + 2), (36.4, y0 + 2)]), "#ffffff50").fill(box(mid - 1, y0, mid + 1, y1), "#00000050")
    finish.fill(box(290, 106, 291.5, 138), "#ffffff80").fill(box(446, 106, 447.5, 138), "#ffffff80")
    b.add("finish", finish)
    for s in "AB":
        b.logo(s, flip(b, s, [8, 0, 104, 104]))
        b.text("team" + s, flip(b, s, [124, 11, 172, 74]), "anton", 47)
        b.text("score" + s, flip(b, s, [306, 11, 126, 74]), "anton", 64, shadow=1)
        line = box(306, 88, 432, y1)
        b.add("arrow_" + s, b.art().fill(line if s == "A" else mirror(b.w, line), "#ffe14a"), when="owner" + s)
    b.text("quarter", [194, 98, 94, 48], "anton", 31)
    b.text("clock", [294, 98, 150, 48], "anton", 35)
    b.text("down", [450, 98, 234, 48], "anton", 33)


def marquee(b):
    y0, y1, gold = 10, 102, [(0, "#a07a35"), (0.5, "#ffe3a0"), (1, "#a07a35")]
    bar, mid = box(3, y0, b.w - 3, y1, 8), b.w / 2
    b.add("ground", b.art().fill(bar, [(0, "#1c1f26"), (0.5, "#07090d"), (1, "#10131a")]))
    for s, zone in sides(b, box(3, y0, mid - 124, y1, 8, (1, 0, 0, 1))):  # its colour, going to black at the clock
        b.add("team_" + s, b.art().fill(zone, [(0, "#ffffff"), (0.55, "#ffffff"), (1, "#ffffff00")] if s == "A" else [(0, "#ffffff00"), (0.45, "#ffffff"), (1, "#ffffff")], across=True), "team" + s)
    trim = b.art().fill(bar, [(0, "#ffffff30"), (0.4, "#ffffff00"), (0.55, "#00000000"), (1, "#00000070")])
    b.add("trim", trim.edge(bar, box(5, y0 + 2, b.w - 5, y1 - 2, 6), gold, across=True).fill(box(mid - 33, 58, mid - 31.5, 92), "#c99a45"))
    tab = [(mid - 146, y0), (mid - 134, 2), (mid + 134, 2), (mid + 146, y0), (mid + 130, 46), (mid - 130, 46)]
    inner = [(mid - 143.6, y0), (mid - 133, 4), (mid + 133, 4), (mid + 143.6, y0), (mid + 128.4, 44), (mid - 128.4, 44)]
    b.add("tab", b.art().fill(("poly", tab), [(0, "#ffffff"), (0.5, "#dcdcdc"), (1, "#979797")]), "possession")
    b.add("tab_edge", b.art().edge(("poly", tab), ("poly", inner), gold, across=True))
    for s in "AB":
        b.logo(s, flip(b, s, [15, 19, 74, 74]))
        b.text("team" + s, flip(b, s, [98, 14, 100, 84]), "inter", 41)
        b.text("score" + s, flip(b, s, [206, 14, 104, 84]), "inter", 55)
        pointer(b, s, 249, y0 + 2, 18, 11, "down")
    b.text("down", [mid - 124, 5, 248, 38], "inter", 29)
    b.text("quarter", [mid - 124, 52, 88, 46], "inter", 27)
    b.text("clock", [mid - 26, 52, 150, 46], "inter", 37)


def float_text(b, field, bx, font, px, thick, when="always"):
    """White words with nothing behind them: a dark line around each letter, so they read over snow and white jerseys too."""
    for i in range(8):
        a = i * math.pi / 4
        b.text(field, [bx[0] + thick * math.cos(a), bx[1] + thick * math.sin(a), bx[2], bx[3]], font, px, "#0a0f16", when)
    b.text(field, bx, font, px, when=when)


def plain(b, side, bx, px, color=INK):
    """A team with no logo to show has its letters there."""
    b.text("team" + side, bx, "cond", px, color, "bare" + side)


def pivot(b):
    bar, hub = box(1, 1, 809, 114, 7), (262, 548)
    b.add("ground", b.art().fill(bar, "#07090d"))
    for s, zone in sides(b, box(1, 1, hub[0], 114, 7, (1, 0, 0, 1))):
        b.add("team_" + s, b.art().fill(zone, [(0, "#ffffff"), (0.55, "#ececec"), (1, "#c2c2c2")]), "team" + s)
    b.add("call", b.art().fill(box(hub[0], 1, hub[1], 60), [(0, "#ffffff"), (1, "#d0d0d0")]), "possession")
    b.add("finish", b.art().dots(bar, 5, 1.6, "#00000026").fill(box(hub[0], 60, hub[1], 114), [(0, "#15181d"), (0.2, "#050608"), (1, "#0b0d11")])
          .fill(box(hub[0] - 1, 1, hub[0] + 1, 114), "#000000b0").fill(box(hub[1] - 1, 1, hub[1] + 1, 114), "#000000b0")
          .fill(box(369, 71, 371, 104), "#ffffff70").edge(bar, box(2.5, 2.5, 807.5, 112.5, 6), "#ffffff38"))
    for s in "AB":
        b.logo(s, flip(b, s, [8, 5, 105, 105]))
        plain(b, s, flip(b, s, [8, 5, 105, 105]), 52)
        b.text("score" + s, flip(b, s, [134, 12, 122, 92]), "inter", 80)
        pointer(b, s, 118, 48, 12, 20, "right")
    b.text("down", [270, 6, 270, 50], "inter", 38)
    b.text("quarter", [268, 63, 98, 48], "inter", 30)
    b.text("clock", [374, 63, 170, 48], "inter", 41)


def air(b):
    for s in "AB":  # the down over the team with the ball: a tab as wide as its mark and score
        tab = box(12, 5, 316, 48, 2)
        b.add("tab_" + s, b.art().fill(tab if s == "A" else mirror(b.w, tab), [(0, "#ffffff"), (1, "#d4d4d4")]), "team" + s, "call" + s)
        b.text("down", flip(b, s, [22, 7, 284, 39]), "inter", 33, when="call" + s)
    hub = box(330, 64, 476, 162, 4)
    b.add("clock", b.art().fill(hub, [(0, "#23282fF2"), (1, "#0d1015F2")]).edge(hub, box(331.5, 65.5, 474.5, 160.5, 3), "#ffffff30"))
    for s in "AB":
        b.logo(s, flip(b, s, [8, 54, 124, 124]))
        float_text(b, "team" + s, flip(b, s, [8, 54, 124, 124]), "cond", 56, 2.5, "bare" + s)
        float_text(b, "score" + s, flip(b, s, [138, 56, 180, 118]), "inter", 106, 3.5)
    b.text("clock", [334, 72, 138, 48], "inter", 42)
    b.text("quarter", [334, 118, 138, 36], "inter", 28, "#e7edf7")


def keystone(b):
    y0, y1 = 3, 112
    lean = 28 / (y1 - y0)  # its seams all lean this way on the left, the other on the right
    at = lambda x, y: x + (y - y0) * lean
    bar = [(2, y0), (912, y0), (874, 96), (858, y1), (56, y1), (40, 96)]
    inner = [(5, y0 + 2), (909, y0 + 2), (872, 95), (857, y1 - 2), (57, y1 - 2), (42, 95)]
    b.add("ground", b.art().fill(("poly", bar), [(0, "#2a313c"), (0.45, "#0b0f16"), (1, "#05070b")]))
    for s, zone in sides(b, ("poly", [(0, y0), (150, y0), (at(150, y1), y1), (0, y1)])):
        b.add("wing_" + s, b.art().fill(zone, [(0, "#ffffff"), (0.5, "#e2e2e2"), (1, "#9a9a9a")], clip=("poly", bar)), "team" + s)
    for s, zone in sides(b, ("poly", [(150, y0), (264, y0), (at(264, y1), y1), (at(150, y1), y1)])):
        b.add("score_" + s, b.art().fill(zone, [(0, "#8c8c8c"), (0.5, "#6c6c6c"), (1, "#4c4c4c")]), "team" + s)
    seams = b.art().edge(("poly", bar), ("poly", inner), "#c9d8ea70")
    for x, wide, glow in ((150, 3, "#ffffff70"), (264, 5, "#e6f2ff")):
        for s, line in sides(b, ("poly", [(x - wide / 2, y0), (x + wide / 2, y0), (at(x + wide / 2, y1), y1), (at(x - wide / 2, y1), y1)])):
            seams.fill(line, glow)
    for s, soft in sides(b, ("poly", [(267, y0), (283, y0), (at(283, y1), y1), (at(267, y1), y1)])):  # their light on the middle
        seams.fill(soft, [(0, "#8fc4ff38"), (1, "#8fc4ff10")])
    plate = ("poly", [(388, 9), (640, 9), (627, 60), (401, 60)])
    b.add("seams", seams.fill(plate, [(0, "#ffffff"), (0.6, "#eef3f9"), (1, "#c5d2e2")]).fill(box(430, 74, 431.5, 104), "#ffffff70"))
    b.keep("new_blitz", [289, 7, 96, 55])
    for s in "AB":
        b.logo(s, flip(b, s, [42, 6, 104, 100]))
        plain(b, s, flip(b, s, [48, 6, 92, 100]), 48)
        b.text("score" + s, flip(b, s, [168, 12, 108, 92]), "inter", 70)
        pointer(b, s, 206, y0 + 2, 20, 12, "down")
    b.text("down", [402, 10, 224, 50], "inter", 36, "#091326")
    b.text("quarter", [308, 65, 118, 46], "inter", 32)
    b.text("clock", [436, 65, 172, 46], "inter", 41)


def strip(b, bar, cells, ends):
    """The long flat bars: cells that meet, a hair of dark between."""
    b.add("ground", b.art().fill(bar, "#05070b"))
    for s in "AB":
        x0, x1 = cells[s]
        b.add("team_" + s, b.art().fill(box(x0, ends[0], x1, ends[1]), cells["shade"]), "team" + s)


def relay(b):
    y0, y1 = 3, 103
    cells = {"A": (178, 530), "B": (532, 884), "shade": [(0, "#ffffff"), (0.5, "#f0f0f0"), (1, "#d2d2d2")]}
    strip(b, box(3, y0, 1437, y1), cells, (y0, y1))
    b.add("down", b.art().fill(box(1178, y0, 1437, y1), cells["shade"]), "possession")
    fixed = b.art().fill(box(3, y0, 176, y1), [(0, "#13294d"), (1, "#0a1a35")]).fill(box(886, y0, 1176, y1), [(0, "#ffffff"), (0.55, "#eef1f5"), (1, "#c9ced7")])
    for x0, _ in (cells["A"], cells["B"]):
        fixed.fill(box(x0 + 226, y0 + 1, x0 + 228, y1 - 1), "#ffffff60")
    b.add("fixed", fixed.fill(box(1000, 22, 1002, 84), "#09132650"))
    b.keep("new_blitz", [12, 9, 155, 88])
    for s in "AB":
        x = cells[s][0]
        b.logo(s, [x + 5, 7, 92, 92])
        b.text("team" + s, [x + 98, 9, 124, 88], "italic", 58)
        b.text("score" + s, [x + 246, 9, 102, 88], "anton", 70)
        b.add("ball_" + s, b.art().fill(("poly", [(x + 228, 39), (x + 242, 53), (x + 228, 67)]), "#ffffff"), when="owner" + s)
    b.add("notch", b.art().fill(("poly", [(1178, 39), (1192, 53), (1178, 67)]), "#ffffff"), when="down")
    b.text("quarter", [890, 7, 108, 92], "inter", 40, "#091326")
    b.text("clock", [1004, 7, 170, 92], "inter", 53, "#091326")
    b.text("down", [1194, 7, 241, 92], "italic", 49)


def bulletin(b):
    y0, y1 = 3, 102
    cells = {"A": (142, 562), "B": (566, 986), "shade": [(0, "#ffffff"), (0.12, "#e6e6e6"), (0.6, "#d6d6d6"), (1, "#a8a8a8")]}
    strip(b, box(2, y0, 1595, y1), cells, (y0, y1))
    b.add("down", b.art().fill(box(1348, y0, 1595, y1), cells["shade"]), "possession")
    fixed = b.art().fill(box(2, y0, 138, y1), [(0, "#2a2e35"), (0.5, "#0b0d11"), (1, "#191c21")]).fill(box(990, y0, 1344, y1), [(0, "#33383f"), (0.5, "#0c0e12"), (1, "#1b1f25")])
    for x0, x1 in (cells["A"], cells["B"], (1348, 1595)):  # a light line along the top and the foot of each colour
        fixed.fill(box(x0, y0, x1, y0 + 3), "#ffffffb0").fill(box(x0, y1 - 3, x1, y1), "#ffffff80")
    b.add("fixed", fixed.fill(box(1124, 18, 1126, 86), "#ffffff70"))
    b.keep("new_blitz", [12, 10, 116, 85])
    for s in "AB":
        x = cells[s][0]
        b.logo(s, [x + 8, 7, 92, 92])
        b.text("team" + s, [x + 104, 7, 158, 91], "inter", 54)
        b.text("score" + s, [x + 292, 7, 122, 91], "inter", 68)
        b.add("ball_" + s, b.art().fill(("poly", [(x + 268, 41), (x + 284, 53), (x + 268, 65)]), "#ffe14a"), when="owner" + s)
    b.text("quarter", [994, 7, 128, 91], "inter", 42)
    b.text("clock", [1130, 7, 210, 91], "inter", 55)
    b.text("down", [1352, 7, 239, 91], "inter", 40)


def pressbox(b):
    y0, y1 = 3, 97
    cells = {"A": (160, 514), "B": (514, 868), "shade": [(0, "#ffffff"), (1, "#e2e2e2")]}
    strip(b, box(3, y0, 1495, y1), cells, (y0, y1))
    fixed = b.art().fill(box(3, y0, 160, y1), "#040506").fill(box(868, y0, 1495, y1), "#060709").fill(box(876, y0, 990, y1), [(0, "#ffffff"), (1, "#e9ebee")])
    for x0, x1 in (cells["A"], cells["B"]):  # the score's own cell, a shade lighter
        fixed.fill(box(x0 + 250, y0, x1, y1), "#ffffff26")
    b.add("fixed", fixed.fill(box(1192, 22, 1194, 78), "#ffffff50"))
    b.keep("new_blitz", [12, 9, 138, 82])
    for s in "AB":
        x = cells[s][0]
        b.logo(s, [x + 8, 6, 88, 88])
        b.text("team" + s, [x + 100, 9, 124, 83], "anton", 52)
        b.text("score" + s, [x + 254, 7, 96, 86], "anton", 66)
        b.add("ball_" + s, b.art().fill(("poly", [(x + 230, 39), (x + 244, 50), (x + 230, 61)]), "#ffe14a"), when="owner" + s)
    b.text("quarter", [878, 7, 110, 86], "anton", 44, "#091326")
    b.text("clock", [996, 7, 192, 86], "anton", 52)
    b.text("down", [1198, 7, 294, 86], "anton", 45)


def lens(cx, cy, rx, ry, turn):
    """A football's outline."""
    pts = []
    for i in range(41):
        t = -1 + i / 20
        pts.append((t * rx, -ry * (1 - t * t) ** 0.72))
    pts += [(x, -y) for x, y in reversed(pts)]
    c, s = math.cos(turn), math.sin(turn)
    return ("poly", [(cx + x * c - y * s, cy + x * s + y * c) for x, y in pts])


def bow(b):
    m, top = b.w / 2, 47
    curve = lambda x, up=0: 109 - up + 65 * ((x - m) / m) ** 2
    ribbon = lambda d: ("poly", [(d, top + d), (b.w - d, top + d)] + [(x, curve(x, d)) for x in [b.w - d - i * (b.w - 2 * d) / 80 for i in range(81)]])
    silver = [(0, "#f4f8fc"), (0.5, "#a9b6c6"), (1, "#e6edf5")]
    foot = lambda d: ("poly", [(278 + d, 90), (586 - d, 90), (560 - d, 172 - d), (304 + d, 172 - d)])  # its top is behind the ribbon
    b.add("foot", b.art().fill(foot(0), silver).fill(foot(2.5), [(0, "#1d2735"), (0.4, "#0a1018"), (1, "#141c28")]))
    b.add("ground", b.art().fill(ribbon(0), silver, across=True))
    for s, half in (("A", box(0, 0, m, 178)), ("B", box(m, 0, b.w, 178))):
        b.add("team_" + s, b.art().fill(ribbon(2.5), [(0, "#ffffff"), (0.45, "#dedede"), (1, "#a2a2a2")], clip=half), "team" + s)
    ends = b.art()
    for s, end in sides(b, box(9, top + 9, 13, 160)):
        ends.fill(end, "#ffffffd8")
    dome = [(m - 60, 109.5)] + [(m - 58 * math.cos(i * math.pi / 40), 111 - 61 * math.sin(i * math.pi / 40) ** 0.8) for i in range(41)] + [(m + 60, 109.5)]
    b.add("dome", ends.fill(("poly", dome), [(0, "#ffffff"), (0.35, "#dfe6ee"), (0.7, "#9fadbe"), (1, "#d3dce6")]).fill(box(405, 126, 406.5, 160), "#ffffff70"))
    tab = lambda d: ("poly", [(275 + d, 25), (291 + d / 2, 3 + d), (573 - d / 2, 3 + d), (589 - d, 25), (573 - d / 2, top), (291 + d / 2, top)])
    b.add("tab", b.art().fill(tab(0), [(0, "#ffffff"), (0.5, "#e0e0e0"), (1, "#a8a8a8")]), "possession", "down")
    for s in "AB":
        marks = b.art()
        for x in (300, 312, 540, 552):
            pts = [(x, 14), (x + 5, 14), (x + 14, 25), (x + 5, 36), (x, 36), (x + 9, 25)]
            marks.fill(("poly", pts if s == "A" else [(2 * x + 14 - px, y) for px, y in pts]), "#ffffff")
        b.add("way_" + s, marks, when="call" + s)
    b.keep("new_blitz", [382, 57, 100, 48])
    for s in "AB":
        b.logo(s, flip(b, s, [20, 54, 92, 92]))
        b.text("team" + s, flip(b, s, [116, 54, 126, 66]), "cond", 53)
        b.text("score" + s, flip(b, s, [250, 50, 100, 60]), "inter", 58)
        ball = lens(361, 82, 10, 5.5, -0.6)
        b.add("ball_" + s, b.art().fill(ball if s == "A" else mirror(b.w, ball), "#ffffff"), when="owner" + s)
    b.text("down", [330, 5, 204, 41], "cond", 34)
    b.text("quarter", [308, 118, 94, 48], "inter", 31)
    b.text("clock", [408, 118, 152, 48], "inter", 41)


def paper(b):
    y0, mid, y1 = 3, 73, 116
    bar = box(3, y0, 813, y1)
    b.add("ground", b.art().fill(bar, "#14181d").fill(box(3, y0, 813, mid), [(0, "#ffffff"), (0.7, "#f4f6f8"), (1, "#dfe3e8")]).fill(box(3, mid, 813, y1), [(0, "#0b0e12"), (0.3, "#1a1f25"), (1, "#13171c")]))
    for s, tile in sides(b, box(3, y0, 93, mid)):
        b.add("tile_" + s, b.art().fill(tile, [(0, "#ffffff"), (1, "#d8d8d8")]), "team" + s)
    lines = b.art()
    for x in (315, 499):
        lines.fill(box(x, 13, x + 2, 63), "#0913261c")
    for x in (296, 518):
        lines.fill(box(x, 81, x + 2, 108), "#ffffff40")
    b.add("lines", lines)
    b.keep("new_blitz", [326, 6, 164, 64])
    for s in "AB":
        b.logo(s, flip(b, s, [9, 2, 78, 72]))
        b.text("team" + s, flip(b, s, [96, 5, 106, 66]), "cond", 50, "team" + s)
        b.text("score" + s, flip(b, s, [216, 6, 96, 64]), "inter", 54, "#091326")
        dot = box(203, 33, 213, 43, 5)
        b.add("ball_" + s, b.art().fill(dot if s == "A" else mirror(b.w, dot), "#ffffff"), "team" + s, "owner" + s)
        b.text("down", flip(b, s, [20, 75, 236, 40]), "inter", 32, when="call" + s)  # under the team with the ball, and its arrow
        way = ("poly", [(262, 84), (278, 94.5), (262, 105)])
        b.add("way_" + s, b.art().fill(way if s == "A" else mirror(b.w, way), "#ffffff"), when="call" + s)
    b.text("quarter", [302, 75, 72, 40], "inter", 27, "#cfd6de")
    b.text("clock", [376, 75, 140, 40], "inter", 36)


def campus(b):
    head, y0, y1 = 3, 34, 116
    top, low = box(10, head, 958, y0 + 6, 6), box(2, y0, 966, y1, 5)
    hub = box(350, head, 618, y1)
    b.add("ground", b.art().fill(top, "#0a0e14").fill(low, "#0a0e14"))
    for s, half in (("A", box(0, 0, 350, 119)), ("B", box(618, 0, 968, 119))):
        b.add("team_" + s, b.art().fill(top, [(0, "#a4a4a4"), (1, "#7c7c7c")], clip=half).fill(low, [(0, "#e8e8e8"), (0.12, "#ffffff"), (0.55, "#d8d8d8"), (1, "#a6a6a6")], clip=half), "team" + s)
    glass = b.art().edge(low, box(4, y0 + 2, 964, y1 - 2, 4), [(0, "#ffffff90"), (0.5, "#ffffff30"), (1, "#ffffff90")])
    glass.fill(hub, [(0, "#323b47"), (0.27, "#141a22"), (0.3, "#0a0e14"), (1, "#121821")])
    for s, side in sides(b, box(344, y0, 356, y1)):  # the middle's own bevel, a step out under the names
        glass.fill(side, [(0, "#0a0e14"), (0.5, "#53606f"), (1, "#0a0e14")], across=True)
    b.add("glass", glass.fill(box(372, y0 + 1, 596, y0 + 2.5), "#ffffff40"))
    for s, line in sides(b, box(346, y0 + 2, 351, y1 - 2, 2)):
        b.add("lit_" + s, b.art().fill(line, "#ffffff"), when="owner" + s)
    for s in "AB":
        b.logo(s, flip(b, s, [18, 32, 100, 84]))
        b.text("team" + s, flip(b, s, [28, 5, 150, 30]), "inter", 28)
        b.text("score" + s, flip(b, s, [186, 16, 150, 90]), "anton", 82, shadow=1)
        ptr = ("poly", [(250, y1), (262, y1 - 9), (274, y1)])  # a notch under the score
        b.add("ball_" + s, b.art().fill(ptr if s == "A" else mirror(b.w, ptr), "#ffffff"), when="owner" + s)
    b.text("down", [362, 4, 244, 31], "inter", 29)
    b.text("clock", [366, 38, 236, 44], "inter", 43)
    b.text("quarter", [366, 81, 236, 31], "inter", 27, "#e7edf7")


def one_line(folder, size, where):
    """Orbit's and Summit's down hangs from the wing by the wing's own edge: its own line there made two."""
    path = folder / size / "layout.json"
    layout = json.loads(path.read_text())
    group = layout["groups"]["bug"]
    for layer in group["layers"]:
        if "/bug_shelf_trim_" not in layer.get("sprite", ""):
            continue
        name = layer["sprite"].split("/")[-1]
        im = Image.open(folder / "slices" / name).convert("RGBA")
        im.paste((0, 0, 0, 0), (0, 0, im.width, max(0, round(where * group["box"][3]) - layer["box"][1])))
        out = io.BytesIO()
        im.save(out, "PNG", optimize=True)
        file = f"{name.rsplit('-', 1)[0]}-{hashlib.sha1(out.getvalue()).hexdigest()[:8]}.png"
        (folder / "slices" / file).write_bytes(out.getvalue())
        layer["sprite"] = layer["sprite"].rsplit("/", 1)[0] + "/" + file
    path.write_text(json.dumps(layout, separators=(",", ":")) + "\n")


def corner(folder):
    """Arcade lives where the game has its own score, top left; its turbo meters come along from the other layout."""
    for size in ("1920x1080", "1280x720", "1280x960"):
        path, tv = folder / size / "layout.json", folder / size / "tv" / "layout.json"
        layout = json.loads(path.read_text())
        layout["meters"] = [{**m, **{k: m[k].replace("../", "", 1) for k in ("sprite", "fillSprite")}} for m in json.loads(tv.read_text())["meters"]]
        path.write_text(json.dumps(layout, separators=(",", ":")) + "\n")
        tv.unlink()
        tv.parent.rmdir()


def own_plate(out):
    """A likeness of the game's own score, drawn here (nothing of the game's): the preview shows it for Off."""
    w, h, cyan = 300, 146, "#3fdfe6"
    for size, k, screen in (("1920x1080", 1, [1920, 1080]), ("1280x720", 2 / 3, [1280, 720]), ("1280x960", 8 / 9, [1280, 960])):
        folder = out / "_game"
        (folder / size).mkdir(parents=True, exist_ok=True)
        (folder / "slices").mkdir(exist_ok=True)
        b = Bug.__new__(Bug)
        b.dir, b.path, b.up, b.w, b.h, b.k, b.layers = folder, folder / size / "layout.json", "../", w, h, k, []
        a = b.art().fill(box(10, 12, 290, 134), cyan).fill(box(13, 15, 287, 131), "#050708")
        for x in range(50, 287, 41):
            a.fill(box(x, 15, x + 4, 131), "#1f4f4f")
        for y in (52, 94):
            a.fill(box(13, y, 287, y + 4), "#1f4f4f")
        steel = [(0, "#aab6c6"), (0.5, "#66758a"), (1, "#3a4657")]
        a.fill(("poly", [(0, 66), (0, 18), (22, 2), (150, 2), (138, 20), (48, 20), (18, 42), (18, 58)]), steel)
        a.fill(("poly", [(300, 80), (300, 128), (278, 144), (212, 144), (226, 126), (256, 126), (282, 106), (282, 88)]), steel)
        b.add("plate", a)
        for i, s in enumerate("AB"):
            y = 34 + 42 * i
            for when, ink in (("owner", "#ffff40"), ("rest", "#ffffff")):
                b.text("team" + s, [136, y, 82, 40], "inter", 34, ink, when + s)
                b.text("score" + s, [218, y, 56, 40], "inter", 34, ink, when + s)
        b.text("clock", [24, 34, 108, 40], "inter", 34, "#ff3b2f")
        b.text("quarter", [24, 76, 108, 40], "inter", 34)
        at = [round(60 * k), round(45 * k), round(w * k), round(h * k)]
        b.path.write_text(json.dumps({"version": "1", "style": "Off", "screen": screen, "eventAnchors": {e: at for e in ("center", "A", "B")}, "groups": {"bug": {"box": at, "layers": b.layers}}}, separators=(",", ":")) + "\n")
    tidy(folder)


def tidy(folder):
    """Pictures no layout names any more."""
    named = set()
    for path in folder.rglob("layout.json"):
        def walk(v):
            if isinstance(v, dict):
                for x in v.values(): walk(x)
            elif isinstance(v, list):
                for x in v: walk(x)
            elif isinstance(v, str) and v.endswith(".png"):
                named.add(v.split("/")[-1])
        walk(json.loads(path.read_text()))
    for f in (folder / "slices").iterdir():
        if f.name not in named:
            f.unlink()


HERE = Path(__file__).resolve().parent
# With Network Logos on, a style goes by its broadcaster's name and wears its mark (tools/on_air/networks/README.md): where its
# own New Blitz mark is, or in a box of its own; "station": the picture's top right corner.
NETWORKS = {
    "pivot": ("CBS", {"station": ("cbs_sports", "white")}),
    "air": ("FOX", {"station": ("fox", "white")}),
    "orbit": ("NBC Sunday Night", {"bug": ("nbc", "silver", None)}),
    "summit": ("NBC Playoffs", {"bug": ("nbc", "silver", None)}),
    "ignition": ("ESPN Monday Night", {"bug": ("espn+MNF", "white", [14, 20, 248, 55])}),
    "keystone": ("Prime Video", {"bug": ("TNF", "white", [296, 12, 84, 46]), "station": ("prime", "white")}),
    "relay": ("NFL Network", {"bug": ("NFL|NETWORK", "white", [14, 18, 152, 70])}),
    "bow": ("Netflix", {"bug": ("netflix", "", [402, 56, 60, 50])}),
    "paper": ("YouTube", {"bug": ("youtube", "", [326, 14, 164, 48])}),
    "campus": ("ESPN College", {"station": ("espn", "white")}),
    "pennant": ("FOX College", {"station": ("fox", "white")}),
    "bulletin": ("CBS College", {"bug": ("cbs_eye", "white", [28, 14, 84, 77])}),
    "quad": ("NBC College", {"bug": ("nbc", "", [476, 7, 85, 28])}),
    "marquee": ("ABC College", {"station": ("abc", "flip")}),
    "capsule": ("TNT College", {"bug": ("tnt+SPORTS", "white", [34, 28, 112, 60])}),
    "pressbox": ("The CW", {"bug": ("cw", "", [22, 20, 120, 60])}),
    "gilt": ("ESPN Playoff", {"station": ("espn", "white")}),
}


def word(text, face, px, slant=0.0):
    font = ImageFont.truetype(str(HERE.parent.parent / "assets/on_air/fonts" / face), px)
    l, t, r, u = font.getbbox(text)
    im = Image.new("L", (r - l, u - t), 0)
    ImageDraw.Draw(im).text((-l, -t), text, font=font, fill=255)
    if slant:
        more = round(slant * im.height)
        im = im.transform((im.width + more, im.height), Image.AFFINE, (1, slant, -more, 0, 1, 0), Image.BICUBIC)
    out = Image.new("RGBA", im.size, "white")
    out.putalpha(im)
    return out


def beside(a, b, gap):
    h = max(a.height, b.height)
    out = Image.new("RGBA", (a.width + gap + b.width, h), (0, 0, 0, 0))
    out.paste(a, (0, (h - a.height) // 2))
    out.paste(b, (a.width + gap, (h - b.height) // 2))
    return out


def mark(name, ink):
    """A broadcaster's mark, big: a picture from networks/, lettering, or both."""
    if name == "TNF":
        im = word("TNF", "OnAirInter.ttf", 300, 0.22)
    elif "|" in name:
        a, c = (word(t, "OnAirInter.ttf", 200) for t in name.split("|"))
        im = Image.new("RGBA", (max(a.width, c.width), a.height + c.height + 50), (0, 0, 0, 0))
        im.paste(a, (0, 0))
        im.paste(c, (0, a.height + 50))
    else:
        file, _, text = name.partition("+")
        im = Image.open(HERE / "networks" / (file + ".png")).convert("RGBA")
        if text == "MNF":
            im = beside(im, word(text, "OnAirInter.ttf", round(im.height * 1.36), 0.2), 26)
        elif text:
            im = beside(im, word(text, "OnAirInter.ttf", round(im.height * 0.44)), 50)
    if ink == "white":
        im = Image.merge("RGBA", (*Image.new("RGB", im.size, "white").split(), im.getchannel("A")))
    elif ink == "silver":
        shade = Image.linear_gradient("L").resize(im.size).point(lambda v: 250 - v * 90 // 255)
        im = Image.merge("RGBA", (shade, shade, shade.point(lambda v: min(255, v + 8)), im.getchannel("A")))
    elif ink == "flip":
        im = Image.merge("RGBA", (*(c.point(lambda v: 255 - v) for c in im.split()[:3]), im.getchannel("A")))
    return im


def networks(out, style):
    called, marks = NETWORKS[style]
    for size in SIZES:
        folder, path = out / style, out / style / size / "layout.json"
        layout = json.loads(path.read_text())
        layout["network"] = called
        k = {"1920x1080/tv": 1.0, "1280x720/tv": 2 / 3}.get(size) or layout["groups"]["bug"]["box"][2] / json.loads((out / style / SIZES[0] / "layout.json").read_text())["groups"]["bug"]["box"][2]
        for name, (what, ink, *where) in marks.items():
            if name == "station" and "station" not in layout["groups"]:
                w, h, gap = round(188 * k), round(63 * k), round(60 * k)
                layout["groups"]["station"] = {"box": [layout["screen"][0] - gap - w, round(45 * k), w, h], "layers": []}
            group = layout["groups"][name]
            ours = [l for l in group["layers"] if "new_blitz" in l.get("sprite", "")]
            at = [round(v * k) for v in where[0]] if where and where[0] else ours[0]["box"] if ours else [0, 0, *group["box"][2:]]
            im = mark(what, ink)
            room = (at[2], at[3]) if name == "bug" else (at[2], round(at[3] * 0.8))
            f = min(room[0] / im.width, room[1] / im.height)
            im = im.resize((max(1, round(im.width * f)), max(1, round(im.height * f))), Image.LANCZOS)
            if name == "station":  # as a station's mark is: a little of the picture comes through
                im.putalpha(im.getchannel("A").point(lambda v: v * 225 // 255))
            data = io.BytesIO()
            im.save(data, "PNG", optimize=True)
            file = f"network-{hashlib.sha1(data.getvalue()).hexdigest()[:8]}.png"
            (folder / "slices" / file).write_bytes(data.getvalue())
            left = at[0] + (at[2] - im.width) // (2 if name == "bug" else 1)
            for l in ours:
                l["when"] = "ours"
            layer = {"box": [left, at[1] + (at[3] - im.height) // 2, *im.size], "when": "network", "sprite": "../" * (1 + size.count("/")) + "slices/" + file}
            place = group["layers"].index(ours[-1]) + 1 if ours else len(group["layers"])
            group["layers"].insert(place, layer)
        path.write_text(json.dumps(layout, separators=(",", ":")) + "\n")
    tidy(folder)


def redraw(out):
    for draw, w, h in ((quad, 1037, 139), (capsule, 1521, 116), (gilt, 1782, 145), (ignition, 1720, 95), (pennant, 876, 151), (marquee, 908, 107), (pivot, 810, 115), (air, 806, 182),
                       (keystone, 914, 115), (relay, 1440, 106), (bulletin, 1597, 105), (pressbox, 1498, 100), (bow, 864, 178), (paper, 816, 119), (campus, 968, 119)):
        for size in SIZES:
            b = Bug(out / draw.__name__, size, w, h)
            draw(b)
            b.save()
    for size in SIZES:
        one_line(out / "orbit", size, 92.5 / 122)
        one_line(out / "summit", size, 91 / 122)
    corner(out / "arcade")
    own_plate(out)
    tidy(out / "arcade")
    for style in NETWORKS:
        networks(out, style)
