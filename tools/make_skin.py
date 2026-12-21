#!/usr/bin/env python3
"""Stationz skin: a 2000s ROM sound module drawn from code, in violet: lilac control plates with a lime edge,
brush-painted broadcast waves, rubber end cheeks, a green backlit LCD in a navy hood, black fluted knobs and black keys
with red LEDs. (The first, orange-gold skin is kept in docs/orange-skin-0.1.0.)

    python tools/make_skin.py build/params.json skins [--preview docs/skin-preview]

Needs Pillow + numpy. Writes skins/ (TUI.json, Q-Links.json, PNGs). No maker's names or logos: our own wordmark and
the Greasy.wtf mark (tools/gc_mark.py).

Pages (function key / sub-page; press a key again for its next page):
  PLAY    KNOBS (the 16 real-time knobs A-P), PRESET, ROMS (load your banks)
  LAYER   SOUND, RANGE, LFO
  ENV     FILTER (filter + filter envelope), AMP ENV, AUX ENV
  CORDS   six pages of four patch cords
  ARP     the arpeggiator
  FX      the two effects, then three pages of preset cords
The layer pages show the "Layer ..." parameters, a copy of the layer picked with the four EDIT LAYER keys in the
header (the plugin keeps them in step), so their Q-Links are fixed and still edit any layer.
Every page: controls in vertical columns of four, each column one Q-Link bank (house rule).
"""
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(HERE)
SDK = os.path.abspath(os.environ.get("MPC_SDK") or os.path.join(PROJ, "..", ".."))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(SDK, "tools"))

import gc_mark  # noqa: E402
from gen_ui import (Obj, obj, dump_json, entry, component_definition, action, label_data,  # noqa: E402
                    knob_filmstrip_data, button_data, knob_overlay_data, menu_overlay_data, overlay_component)

W, H = 1280, 628
COLX = [30, 338, 646, 954]
ROWY = [128, 252, 376, 500]
CW, CH = 296, 118
PAD = 4                                       # Q-Link rectangle round a column's cells

VIOLET_TOP, VIOLET_BOT = (84, 54, 152), (58, 34, 116)
PLATE_TOP, PLATE_BOT = (188, 158, 236), (164, 130, 218)
PALE = (240, 234, 255)                        # print on the violet
LIME = (222, 236, 96)                         # accent print and the plates' edge
NAVY = (26, 22, 62)                           # the LCD's hood
INK = (28, 14, 54)                            # print on the lilac plates
LCD_HI, LCD_LO = (178, 224, 104), (138, 192, 78)
LCD_INK = (22, 38, 12)
BG = (26, 18, 44)
KNOB = 80                                     # knob diameter
FR = 101                                      # pointer frames


def font(size, black=False):
    f = "ArchivoBlack-Regular.ttf" if black else "BarlowSemiCondensed-SemiBold.ttf"
    return ImageFont.truetype(os.path.join(HERE, "fonts", f), size)


def argb(rgb, a=255):
    return "%02x%02x%02x%02x" % (a, rgb[0], rgb[1], rgb[2])


def slug(s):
    return "".join(c if c.isalnum() else "_" for c in s.lower())


def rect(x, y, w, h):
    return "%d %d %d %d" % (round(x), round(y), round(w), round(h))


def ss(w, h, k=4):
    """A transparent supersampled canvas and its draw."""
    im = Image.new("RGBA", (w * k, h * k), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)


def down(im, k=4):
    return im.resize((im.width // k, im.height // k), Image.LANCZOS)


# ---- art -------------------------------------------------------------------------------------------------------------
def brush_waves():
    """Our own artwork: broadcast waves from a station at the lower left, painted with a dry brush. An "L" mask."""
    k = 2
    rng = np.random.default_rng(23)
    im = Image.new("L", (W * k, H * k), 0)
    cx, cy = 60, H + 90
    for radius, width, a0, a1 in ((250, 46, -88, -14), (440, 70, -84, -6), (668, 92, -80, -12), (930, 108, -66, -8), (1200, 90, -50, -10)):
        lay = Image.new("L", im.size, 0)
        d = ImageDraw.Draw(lay)
        n = int(width * 0.9)
        wob = rng.uniform(0, 6.28, 2)
        for b in range(n):                                  # one bristle at a time: each runs dry at its own point
            off = (b / (n - 1.0) - 0.5) * width
            edge = abs(off) / (width / 2.0)
            s0 = a0 + rng.uniform(0, 3 + 6 * edge)
            s1 = a1 - rng.uniform(0, 10 + 16 * edge)
            dry = rng.uniform(0.45, 1.0) - 0.25 * edge
            tone = int(rng.uniform(150, 255))
            ang = np.arange(s0, s1, 0.5)
            t = (ang - a0) / (a1 - a0)
            rr = radius + off + 7 * np.sin(t * 4 + wob[0]) + 3 * np.sin(t * 11 + wob[1])
            xs, ys = (cx + rr * np.cos(np.radians(ang))) * k, (cy + rr * np.sin(np.radians(ang))) * k
            gap = 0
            for i in range(len(ang) - 1):
                if gap > 0:
                    gap -= 1
                    continue
                if t[i] > dry and rng.random() < 0.16:
                    gap = int(rng.integers(2, 9))
                    continue
                d.line([xs[i], ys[i], xs[i + 1], ys[i + 1]], fill=tone, width=int(rng.integers(2, 5)))
        im = Image.fromarray(np.maximum(np.asarray(im), np.asarray(lay)))
    return im.resize((W, H), Image.LANCZOS)


_BODY = {}


def body_art():
    """The violet body with the waves, and the lilac plate stock with the same waves running through it (cut to size by
    plate()), so the painting continues from one to the other."""
    if _BODY:
        return _BODY["panel"], _BODY["plate"]
    rng = np.random.default_rng(7)
    y = np.linspace(0, 1, H, dtype=np.float32)[:, None, None]
    grain = np.round(rng.normal(0, 1.1, (H // 2, W // 2, 1))).repeat(2, 0).repeat(2, 1)     # powder coat
    m = (np.asarray(brush_waves()).astype(np.float32) / 255.0)[..., None]
    head = np.clip((np.arange(H, dtype=np.float32) - 60) / 90.0, 0.25, 1)[:, None, None]     # calmer behind the header
    out = []
    for top, bot, paint, amount in ((VIOLET_TOP, VIOLET_BOT, (140, 122, 214), 0.75 * head), (PLATE_TOP, PLATE_BOT, (214, 194, 250), 0.6)):
        a = np.array(top, np.float32) * (1 - y) + np.array(bot, np.float32) * y
        a = np.repeat(a, W, axis=1)
        a = a * (1 - m * amount) + np.array(paint, np.float32) * m * amount + grain
        out.append(Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).convert("RGBA"))
    _BODY["panel"], _BODY["plate"] = out
    return out


def panel():
    """The violet body between its dark rubber cheeks."""
    im = body_art()[0].copy()
    d = ImageDraw.Draw(im)
    for x0, x1 in ((0, 16), (W - 16, W)):
        for i in range(x0, x1):
            t = (i - x0) / 15.0
            g = int(30 + 22 * (1 - abs(t - 0.45) * 2) ** 2)
            d.line([i, 0, i, H], fill=(g, g, g + 4, 255))
    d.line([16, 0, 16, H], fill=(26, 14, 56, 255))
    d.line([W - 17, 0, W - 17, H], fill=(132, 106, 206, 255))
    d.line([17, 0, W - 18, 0], fill=(142, 116, 214, 255))
    return im


def plate(im, box):
    """A lilac control plate with its lime edge, behind one column (the same box as its Q-Link rectangle)."""
    x0, y0, x1, y1 = box
    shadow(im, box, 5, (0, 2), 4, 120)
    mask = Image.new("L", im.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle([x0, y0, x1 - 1, y1 - 1], 5, fill=255)
    im.paste(body_art()[1], (0, 0), mask)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([x0, y0, x1 - 1, y1 - 1], 5, outline=(222, 206, 252, 255))
    d.rectangle([x0 + 4, y0 + 8, x0 + 8, y1 - 9], fill=LIME + (255,))


def shadow(im, box, radius, off=(0, 3), blur=4, alpha=110):
    sh = Image.new("RGBA", im.size, (0, 0, 0, 0))
    ImageDraw.Draw(sh).rounded_rectangle([box[0] + off[0], box[1] + off[1], box[2] + off[0], box[3] + off[1]], radius,
                                         fill=(14, 4, 36, alpha))
    im.alpha_composite(sh.filter(ImageFilter.GaussianBlur(blur)))


def lcd_glass(w, h):
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    t = (y / max(h - 1, 1))[..., None]
    a = np.array(LCD_HI, np.float32) * (1 - t) + np.array(LCD_LO, np.float32) * t
    u = (x / w - 0.5) * 2
    a *= (1.0 - 0.10 * u ** 4)[..., None]
    edge = np.minimum(np.minimum(y / 6.0, x / 6.0), np.minimum((h - 1 - y) / 3.0, (w - 1 - x) / 3.0)).clip(0, 1)
    a *= (0.72 + 0.28 * edge ** 0.7)[..., None]
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).convert("RGBA")


def lcd(im, box, bezel=8, radius=10):
    x0, y0, x1, y1 = box
    shadow(im, box, radius, (0, 3), 4, 140)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle(box, radius, fill=NAVY + (255,))
    d.rounded_rectangle([x0 + 1, y0 + 1, x1 - 1, y0 + 3], 2, fill=(84, 76, 146, 255))
    im.alpha_composite(lcd_glass(x1 - x0 - 2 * bezel, y1 - y0 - 2 * bezel), (x0 + bezel, y0 + bezel))


_KNOB = []


def knob_art():
    """A black fluted knob lit from the top left: a soft floor shadow, a skirt, twenty flutes and a dished cap."""
    if _KNOB:
        return _KNOB[0]
    k, s = 4, KNOB + 24
    r, c = KNOB / 2.0, s / 2.0
    sh, d = ss(s, s, k)
    d.ellipse([(c - r + 3) * k, (c - r + 7) * k, (c + r + 3) * k, (c + r + 7) * k], fill=(16, 4, 40, 190))
    sh = sh.filter(ImageFilter.GaussianBlur(4 * k))
    n = s * k
    yy, xx = np.mgrid[0:n, 0:n].astype(np.float32)
    x, y = (xx + 0.5) / k - c, (yy + 0.5) / k - c
    rad, ang = np.hypot(x, y), np.arctan2(y, x)
    lit = np.cos(ang - np.radians(-125))                              # 1 where the side faces the light
    g = np.zeros_like(rad)
    skirt = 24 + 26 * np.clip(lit, 0, 1) ** 2
    g = np.where(rad <= r, skirt, g)
    g = np.where((rad <= r) & (rad > r - 1.2), 14 + 70 * np.clip(lit, 0, 1) ** 2, g)
    side = r - 4 - 1.3 * (0.5 + 0.5 * np.cos(ang * 20))                # the flutes
    ridge = np.cos(ang * 20 + 0.9)
    g = np.where(rad <= side, 22 + 30 * np.clip(lit, 0, 1) + 16 * np.clip(-ridge, 0, 1) * (0.35 + 0.65 * np.clip(lit, 0, 1)), g)
    cap = r - 10
    u = np.clip(rad / cap, 0, 1)
    dish = 40 - 16 * lit * u ** 1.5 + 5 * (1 - u)                      # dished: the far wall catches the light
    g = np.where(rad <= cap, dish, g)
    rim = np.exp(-((rad - cap) / 0.9) ** 2)
    g = g + rim * (12 + 84 * np.clip(lit, 0, 1) ** 1.5)
    alpha = np.clip((r - rad) * k + 0.5, 0, 1) * 255
    body = Image.fromarray(np.dstack([np.clip(g, 0, 255), np.clip(g, 0, 255), np.clip(g * 1.08 + 2, 0, 255), alpha]).astype(np.uint8), "RGBA")
    _KNOB.append(down(Image.alpha_composite(sh, body), k))
    return _KNOB[0]


def knob_body(im, cx, cy):
    """The knob is baked into the page; its pointer is a film strip on top."""
    art = knob_art()
    im.alpha_composite(art, (int(cx - art.width / 2), int(cy - art.height / 2)))


def pointer_strip():
    """The white pointer line, FR frames, -135..+135 degrees."""
    k, s = 4, KNOB
    frames = []
    for f in range(FR):
        a = np.radians(-135 + 270.0 * f / (FR - 1))
        im, d = ss(s, s, k)
        c = s / 2.0
        r0, r1 = 9.0, s / 2.0 - 10
        p0 = (c + r0 * np.sin(a), c - r0 * np.cos(a))
        p1 = (c + r1 * np.sin(a), c - r1 * np.cos(a))
        d.line([p0[0] * k, p0[1] * k, p1[0] * k, p1[1] * k], fill=(246, 244, 236, 255), width=int(4.2 * k))
        for p in (p0, p1):
            d.ellipse([(p[0] - 2.1) * k, (p[1] - 2.1) * k, (p[0] + 2.1) * k, (p[1] + 2.1) * k], fill=(246, 244, 236, 255))
        frames.append(down(im, k))
    strip = Image.new("RGBA", (s, s * FR), (0, 0, 0, 0))
    for i, fr in enumerate(frames):
        strip.alpha_composite(fr, (0, i * s))
    return strip


def key_art(w, h, lit, caption=None):
    """A glossy black key with its LED; lit = the LED on. Drawn with room for the shadow."""
    k, pad = 4, 6
    im, d = ss(w + 2 * pad, h + 2 * pad, k)
    sh, sd = ss(w + 2 * pad, h + 2 * pad, k)
    sd.rounded_rectangle([pad * k, (pad + 3) * k, (pad + w) * k, (pad + h + 3) * k], 10 * k, fill=(16, 4, 40, 190))
    im.alpha_composite(sh.filter(ImageFilter.GaussianBlur(3 * k)))
    for j in range(h * k):
        t = j / float(h * k)
        v = 66 - 30 * t / 0.42 if t < 0.42 else 26 + 16 * (t - 0.42)      # a sheen over the top, then the dark face
        g = (int(v), int(v), int(v * 1.08 + 2), 255)
        d.line([pad * k, (pad * k) + j, (pad + w) * k, (pad * k) + j], fill=g)
    mask = Image.new("L", im.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle([pad * k, pad * k, (pad + w) * k, (pad + h) * k], 10 * k, fill=255)
    base = Image.new("RGBA", im.size, (0, 0, 0, 0))
    base.alpha_composite(sh.filter(ImageFilter.GaussianBlur(3 * k)))
    base.paste(im, (0, 0), mask)
    d = ImageDraw.Draw(base)
    d.rounded_rectangle([pad * k, pad * k, (pad + w) * k, (pad + h) * k], 10 * k, outline=(10, 8, 16, 255), width=k)
    lx, ly, lw, lh = pad + w / 2 - 12, pad + 8, 24, 7
    if lit:
        glow, gd = ss(w + 2 * pad, h + 2 * pad, k)
        gd.rounded_rectangle([(lx - 4) * k, (ly - 3) * k, (lx + lw + 4) * k, (ly + lh + 3) * k], 5 * k, fill=(255, 70, 30, 200))
        base.alpha_composite(glow.filter(ImageFilter.GaussianBlur(4 * k)))
        d.rounded_rectangle([lx * k, ly * k, (lx + lw) * k, (ly + lh) * k], 3 * k, fill=(255, 92, 54, 255))
        d.rounded_rectangle([(lx + 3) * k, (ly + 1) * k, (lx + lw - 3) * k, (ly + 3) * k], 2 * k, fill=(255, 200, 170, 255))
    else:
        d.rounded_rectangle([lx * k, ly * k, (lx + lw) * k, (ly + lh) * k], 3 * k, fill=(96, 26, 30, 255))
    if caption:
        d.text(((pad + w / 2) * k, (pad + h / 2 + 7) * k), caption, font=font(26 * k), fill=(250, 248, 255, 255), anchor="mm")
    return down(base, k), pad


# ---- the skin --------------------------------------------------------------------------------------------------------
def overlay_name(p):
    if p["kind"] == "choice" and 2 <= len(p.get("choices") or []) <= 64:
        return "menu overlay"
    if p["kind"] == "int" and p.get("min", 0) < 0:
        return "bipolar overlay"
    return "knob overlay"


def is_key(p):
    return p["kind"] == "bool" or (p["kind"] == "int" and p.get("min") == 0 and p.get("max") == 1)


class Skin:
    def __init__(self, params):
        data = json.load(open(params, encoding="utf-8"))
        self.table = {p["name"]: p for p in data["params"]}
        self.assets, self.defs, self.used = {}, {}, set()
        self.assets["pointer.png"] = pointer_strip()
        for lit in (False, True):
            self.assets["key_%s.png" % ("on" if lit else "off")] = key_art(84, 60, lit)[0]
            for n in range(4):
                self.assets["layer%d_%s.png" % (n + 1, "on" if lit else "off")] = key_art(64, 56, lit, str(n + 1))[0]

    def index(self, name):
        if name not in self.table:
            sys.exit("make_skin: no parameter named %r" % name)
        return self.table[name]["index"]

    def bind(self, name):
        self.used.add(name)
        return [("Data", "Parameter %d" % self.index(name))]


def focus(w, h):
    return entry("focus", "Focus", obj(("version", 1), ("backgroundColour", "16ffffff"), ("outlineColour", argb((255, 255, 255))),
                                       ("backgroundInset", 2.0), ("outlineThickness", 2.0)), rect(0, 0, w, h), "No", "Show", "WhenFocussed")


class Page:
    def __init__(self, skin, fn, sub, tab, title, layer, cols, big):
        self.s, self.fn, self.sub, self.tab, self.title, self.layer = skin, fn, sub, tab, title, layer
        self.cols = cols
        self.bg = panel()
        self.children, self.frames, self.banks = [], [], []
        self.header(big)
        for c, col in enumerate(cols):
            rows = [r for r, item in enumerate(col) if item]
            if rows:
                self.frames.append((COLX[c] - PAD, ROWY[rows[0]] - PAD, COLX[c] + CW + PAD, ROWY[rows[-1]] + CH + PAD))
                plate(self.bg, self.frames[-1])
        for c, col in enumerate(cols):
            names = []
            for r, item in enumerate(col):
                if item:
                    self.cell(item, COLX[c], ROWY[r])
                    names.append(item[0])
            self.banks.append(names)

    # ---- header: wordmark, the LCD, the layer keys --------------------------------------------------------------
    def value_label(self, param, x, y, w, h, size, col, just="left"):
        key = "lbl_%s_%d" % (slug(param), size)
        jus = {"left": "left verticallyCentred", "centre": "horizontallyCentred verticallyCentred",
               "right": "right verticallyCentred"}[just]
        self.s.defs[key] = component_definition([], [entry("v", "Label", label_data("Value", argb(col), float(size), jus),
                                                           rect(0, 0, w, h), "No", "Show", "Always")], "00000000", ignore_mouse=True)
        self.children.append(entry("%s text" % param, key, obj(("version", 1), ("handleName", "Data")), rect(x, y, w, h),
                                   "No", "Hide", "Always", remap=self.s.bind(param)))

    def header(self, big):
        d = ImageDraw.Draw(self.bg)
        d.text((32, 12), "STATIONZ", font=font(40, True), fill=PALE + (255,))
        gc_mark.stamp(self.bg, 34, 62, 104, PALE)
        d.text((150, 86), "ROM SYNTH", font=font(24), fill=LIME + (255,), anchor="lm")
        lcd(self.bg, (300, 10, 936, 116))
        g = ImageDraw.Draw(self.bg)
        g.text((916, 34), self.title, font=font(22), fill=LCD_INK + (255,), anchor="rm")
        self.value_label("Preset" if self.layer else "ROM Slot", 318, 18, 420, 32, 24, LCD_INK)
        self.value_label(big, 318, 52, 600, 54, 40, LCD_INK)
        if self.layer:
            d.text((1096, 22), "EDIT LAYER", font=font(24), fill=LIME + (255,), anchor="mm")
            kids = []
            for n in range(4):
                kx = 2 + n * 74
                kids.append(entry("layer %d" % (n + 1), "Button", button_data("layer%d_on.png" % (n + 1), "layer%d_off.png" % (n + 1), n, 4),
                                  rect(kx, 0, 76, 68), "No", "Show", "Always"))
            self.s.defs["layer_keys"] = component_definition([], kids, "00000000")
            self.children.append(entry("Edit Layer", "layer_keys", obj(("version", 1), ("handleName", "Data")), rect(946, 40, 300, 68),
                                       "No", "Hide", "Always", remap=self.s.bind("Edit Layer")))
        else:
            d.text((1098, 62), self.tab, font=font(34, True), fill=LIME + (255,), anchor="mm")

    # ---- one control ------------------------------------------------------------------------------------------------
    def cell(self, item, x0, y0):
        param, text = item
        p = self.s.table.get(param)
        if p is None:
            sys.exit("make_skin: page %s: no parameter named %r" % (self.tab, param))
        d = ImageDraw.Draw(self.bg)
        d.text((x0 + 110, y0 + 32), text.upper(), font=font(24), fill=INK + (255,), anchor="lm")
        d.line([x0 + 110, y0 + 52, x0 + CW - 10, y0 + 52], fill=INK + (150,), width=2)       # the printed rule under a name
        d.line([x0 + 110, y0 + 54, x0 + CW - 10, y0 + 54], fill=(236, 224, 255, 150), width=1)
        kids = [focus(CW, CH)]
        if is_key(p):
            kids.append(entry("key", "Button", button_data("key_on.png", "key_off.png", 1, 1), rect(8, 23, 96, 72), "No", "Show", "Always"))
            acts = [action("Mouse Down", "Q-Link", "Data", "")]
        else:
            knob_body(self.bg, x0 + 56, y0 + 59)
            kids.append(entry("knob", "Knob", knob_filmstrip_data("pointer.png", FR), rect(16, 19, KNOB, KNOB), "No", "Show", "Always"))
            ov = overlay_name(p)
            acts = [action("Mouse Down", "Q-Link", "Data", ""), action("Double Click", "Show Overlay", "Data", ov),
                    action("Enter Pressed", "Show Overlay", "Data", ov)]
        kids.append(entry("value", "Label", label_data("Value", argb(INK), 28.0, "left verticallyCentred", weight="SemiBold"),
                          rect(110, 58, CW - 116, 44), "No", "Show", "Always"))
        key = "ctl_%s" % slug(param)
        self.s.defs[key] = component_definition(acts, kids, "00000000")
        self.children.append(entry(param, key, obj(("version", 1), ("handleName", "Data")), rect(x0, y0, CW, CH),
                                   "Yes", "Hide", "Always", remap=self.s.bind(param)))

    def qmap(self):
        m = {}
        for b, names in enumerate(self.banks):
            for i, n in enumerate(names):
                m[13 + b - 4 * i] = self.s.index(n)
        return Obj(("Q-Link %d" % q, m.get(q, -1)) for q in range(1, 17))


# ---- what is on each page -----------------------------------------------------------------------------------------
def L(name, text=None):
    return ("Layer " + name, text or name)


def env_page(e, first):
    st = ["A1", "A2", "D1", "D2", "R1", "R2"]
    cols = [first]
    for k in range(3):
        a, b = st[2 * k], st[2 * k + 1]
        cols.append([L("%sEnv %s Rate" % (e, a), a + " Rate"), L("%sEnv %s Level" % (e, a), a + " Level"),
                     L("%sEnv %s Rate" % (e, b), b + " Rate"), L("%sEnv %s Level" % (e, b), b + " Level")])
    return cols


def cord_cols(fmt, first, n=4):
    return [[(fmt % c + " Src", "%d Source" % c), (fmt % c + " Dst", "%d Dest" % c), (fmt % c + " Amt", "%d Amount" % c), None]
            for c in range(first, first + n)]


def pages(skin):
    P = []

    def add(fn, sub, tab, title, layer, cols, big=None):
        P.append(Page(skin, fn, sub, tab, title, layer, cols, big or ("Layer Instrument" if layer else "Preset")))

    knobs = [[("Knob %c" % chr(65 + 4 * c + r), "Knob %c" % chr(65 + 4 * c + r)) for r in range(4)] for c in range(4)]
    add(0, 0, "KNOBS", "REAL-TIME KNOBS", False, knobs)
    add(0, 1, "PRESET", "PRESET", False, [
        [("ROM Slot", "ROM"), ("Preset", "Preset"), ("Volume", "Volume"), ("Tuning", "Tuning")],
        [("Transpose", "Transpose"), ("Bend Range", "Bend Range"), ("Tempo", "Tempo"), ("Voices", "Voices")],
        [("Arp", "Arp"), ("Arp Latch", "Latch"), ("FX A", "FX A"), ("FX B", "FX B")],
        [None, None, None, None]])
    add(0, 2, "ROMS", "YOUR ROMS", False, [
        [("Bank File", "Bank File"), ("Load To Slot", "Load To"), ("Load Bank", "Load"), ("Rescan Drives", "Rescan")],
        [None] * 4, [None] * 4, [None] * 4])
    add(1, 0, "SOUND", "LAYER SOUND", True, [
        [L("Inst ROM", "Inst ROM"), L("Instrument"), L("Volume"), L("Pan")],
        [L("Coarse Tune", "Coarse"), L("Fine Tune", "Fine"), L("Transpose"), L("Non-Transpose", "Non-Transp")],
        [L("Chorus"), L("Chorus Width", "Chorus Width"), L("Submix"), L("Sample Loop", "Loop")],
        [L("Start Delay"), L("Start Offset"), L("Solo Mode", "Solo"), L("Assign Group", "Group")]])
    add(1, 1, "RANGE", "LAYER RANGES", True, [
        [L("Key Low"), L("Key Low Fade", "Key Lo Fade"), L("Key High"), L("Key High Fade", "Key Hi Fade")],
        [L("Vel Low"), L("Vel Low Fade", "Vel Lo Fade"), L("Vel High"), L("Vel High Fade", "Vel Hi Fade")],
        [L("RT Low"), L("RT Low Fade", "RT Lo Fade"), L("RT High"), L("RT High Fade", "RT Hi Fade")],
        [L("Bend Range"), L("Glide Rate"), L("Glide Curve"), None]])
    add(1, 2, "LFO", "LAYER LFOS", True, [
        [L("LFO1 Shape"), L("LFO1 Rate"), L("LFO1 Delay"), L("LFO1 Variation", "LFO1 Var")],
        [L("LFO1 Sync"), None, None, None],
        [L("LFO2 Shape"), L("LFO2 Rate"), L("LFO2 Delay"), L("LFO2 Variation", "LFO2 Var")],
        [L("LFO2 Sync"), None, None, None]])
    add(2, 0, "FILTER", "FILTER + ENV", True,
        env_page("F", [L("Filter"), L("Filter Freq", "Freq"), L("Filter Q", "Q"), L("FEnv Mode", "Env Mode")]))
    add(2, 1, "AMP ENV", "AMP ENVELOPE", True,
        env_page("V", [L("VEnv Mode", "Env Mode"), L("Volume"), L("Pan"), None]))
    add(2, 2, "AUX ENV", "AUX ENVELOPE", True, env_page("A", [L("AEnv Mode", "Env Mode"), None, None, None]))
    for s in range(6):
        add(3, s, "CORDS %d" % (s + 1), "CORDS %d-%d" % (4 * s + 1, 4 * s + 4), True, cord_cols("Layer Cord %d", 4 * s + 1))
    add(4, 0, "ARP", "ARPEGGIATOR", False, [
        [("Arp Mode", "Mode"), ("Arp Pattern", "Pattern"), ("Arp Note", "Note"), ("Arp Speed", "Speed")],
        [("Arp Velocity", "Velocity"), ("Arp Gate", "Gate"), ("Arp Ext Count", "Ext Count"), ("Arp Ext Intvl", "Ext Interval")],
        [("Arp Sync", "Sync"), ("Arp Pre-Delay", "Pre-Delay"), ("Arp Duration", "Duration"), ("Arp Post-Delay", "Post-Delay")],
        [("Arp Recycle", "Recycle"), ("Arp Kbd Thru", "Kbd Thru"), ("Arp Key Low", "Key Low"), ("Arp Key High", "Key High")]])
    add(5, 0, "FX", "EFFECTS", False, [
        [("FX A", "FX A"), ("FX A Decay", "A Decay"), ("FX A HF Damp", "A HF Damp"), ("FX B > A", "B Into A")],
        [("FX A Send %d" % i, "A Send %d" % i) for i in range(1, 5)],
        [("FX B", "FX B"), ("FX B Feedback", "B Feedback"), ("FX B LFO Rate", "B LFO Rate"), ("FX B Delay", "B Delay")],
        [("FX B Send %d" % i, "B Send %d" % i) for i in range(1, 5)]])
    for s in range(3):
        add(5, s + 1, "PCORD %d" % (s + 1), "PRESET CORDS %d-%d" % (4 * s + 1, 4 * s + 4), False, cord_cols("PCord %d", 4 * s + 1))
    return P


def roms_panel(page):
    """ROMS: a big LCD beside the four load controls, with the status, the chosen file and how to add banks."""
    box = (COLX[1], ROWY[0], COLX[3] + CW, ROWY[3] + CH)
    lcd(page.bg, box, 10, 12)
    d = ImageDraw.Draw(page.bg)
    x = box[0] + 28
    d.text((x, box[1] + 34), "STATUS", font=font(22), fill=LCD_INK + (255,), anchor="lm")
    page.value_label("Status", x, box[1] + 50, box[2] - box[0] - 56, 38, 28, LCD_INK)
    page.value_label("Status Detail", x, box[1] + 86, box[2] - box[0] - 56, 38, 28, LCD_INK)
    d.text((x, box[1] + 150), "BANK FILE", font=font(22), fill=LCD_INK + (255,), anchor="lm")
    page.value_label("Bank File", x, box[1] + 166, box[2] - box[0] - 56, 38, 28, LCD_INK)
    d.text((x, box[1] + 228), "LOAD TO", font=font(22), fill=LCD_INK + (255,), anchor="lm")
    page.value_label("Load To Slot", x, box[1] + 244, box[2] - box[0] - 56, 38, 28, LCD_INK)
    help_lines = ["Put SoundFonts (.sf2) or folders of WAV files in a folder named",
                  "\"Stationz ROMs\" at the top of a USB drive or SD card.",
                  "Tap RESCAN, pick a BANK FILE and a slot (2-4), then tap LOAD.",
                  "Slot 1 is the built-in Station ROM. Projects remember their banks."]
    for i, s in enumerate(help_lines):
        d.text((x, box[1] + 318 + i * 34), s, font=font(24), fill=LCD_INK + (255,), anchor="lm")


def main():
    def arg(k):
        return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else None
    skin = Skin(sys.argv[1])
    out = sys.argv[2]
    os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        os.remove(os.path.join(out, f))
    P = pages(skin)
    roms_panel(next(p for p in P if p.tab == "ROMS"))

    tabs, maps = [], []
    for p in P:
        for i, a in enumerate(p.frames):
            assert a[0] >= 2 and a[1] >= 2 and a[2] <= W - 2 and a[3] <= H - 2, (p.tab, a)
        bg = "bg_%s.png" % slug(p.tab)
        p.bg.convert("RGB").save(os.path.join(out, bg), optimize=True)
        tabs.append(obj(("version", 1), ("tabName", p.tab), ("fnKeyIndex", p.fn), ("fnKeySubIndex", p.sub),
                        ("componentDefinition", component_definition([], p.children, argb(BG), bg_image=bg)),
                        ("qlinkBoundsData", ["%d %d %d %d" % (a, b, c - a, e - b) for a, b, c, e in p.frames])))
        maps.append(obj(("Tab", p.fn + 1), ("SubTab", p.sub + 1), ("Bank Direction", "Column"), ("Q-Links", p.qmap())))
    skin.defs["knob overlay"] = overlay_component("KnobOverlay", knob_overlay_data(False), argb(BG))
    skin.defs["bipolar overlay"] = overlay_component("KnobOverlay", knob_overlay_data(True), argb(BG))
    skin.defs["menu overlay"] = overlay_component("MenuOverlay", menu_overlay_data(), argb(BG))
    for name, im in skin.assets.items():
        im.save(os.path.join(out, name), optimize=True)
    repl = [obj(("key", "Parameter %d" % skin.table[n]["index"]), ("value", list(skin.table[n]["choices"])))
            for n in sorted(skin.used, key=lambda n: skin.table[n]["index"])
            if skin.table[n]["kind"] in ("bool", "choice") and skin.table[n].get("choices")]
    info = obj(("version", 1), ("type", "CompleteDescription"))
    tui = obj(("version", 1),
              ("componentDefinitions", obj(("version", 2), ("importFiles", []),
                                           ("localComponentDefinitions", [obj(("key", k), ("value", v)) for k, v in skin.defs.items()]))),
              ("replacementStrings", repl), ("info", info), ("tabs", tabs))
    qlinks = obj(("version", 4), ("info", info), ("Screen Mode Q-Links", obj(("version", 4), ("map", maps))),
                 ("Program Mode Q-Links", P[0].qmap()))
    for name, data in (("TUI.json", obj(("pageData", tui))), ("Q-Links.json", qlinks)):
        with open(os.path.join(out, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(dump_json(data) + "\n")

    prev = arg("--preview")
    if prev:
        os.makedirs(prev, exist_ok=True)
        for p in P:
            im = p.bg.copy()
            d = ImageDraw.Draw(im)
            for f in p.frames:
                d.rectangle(f, outline=(255, 255, 255), width=2)
            im.convert("RGB").save(os.path.join(prev, "Stationz - %d.%d %s.png" % (p.fn + 1, p.sub + 1, p.tab)))
    pngs = [Image.open(os.path.join(out, f)).size for f in os.listdir(out) if f.endswith(".png")]
    print("skin written to %s (%d tabs, %d files, %.1f MB on disk, %.0f MB decoded)"
          % (out, len(tabs), len(os.listdir(out)), sum(os.path.getsize(os.path.join(out, f)) for f in os.listdir(out)) / 1e6,
             sum(w * h * 4 for w, h in pngs) / 1e6))


if __name__ == "__main__":
    main()
