#!/usr/bin/env python3.11
"""Mockup 2, "the stage builds itself": a stage seen from the floor; each element owns a fixture, which arrives a
bar before the element comes in (flown in under the truss, or powering up) and leaves a bar after it stops, so the
rig fills up into the drop and empties in the breakdown. Each hit fires its own fixture:

    kick       the LED floor (a pulse from the middle; a sweep row by row in the bar before it comes back)
    clap       blinders under the truss          hats      lasers from the foot of the back wall
    perc       a pair of moving heads each, its own color, aiming somewhere new on every hit
    bass loop  the LED strip along the front and a low glow on the wall
    synth loop a group of LED columns on the back wall each (sustained: the group breathes)
    pad        the wash on the back wall         vocals    a spotlight in the middle

    python3.11 tools/elements_mock/stage.py "John Summit - In Chicago (Extended Mix)" 76 112 OUT.mp4
"""
import math
import sys

import skia

import common as cm
from common import H, W, color, paint, smooth

WALL_Y = 440          # where the back wall meets the floor
TRUSS_Y = 74
PERC_COLS = ["#ffb347", "#7cf29a", "#ff6fb5", "#b49cff", "#ffe066"]
SYNTH_COLS = ["#5fd4ff", "#ff7d5f", "#c3ff5f", "#ff5fe0", "#ffd25f", "#5fffd0"]


def floor_pt(u, v):
    """u -1..1 across, v 0 (back wall) .. 1 (front edge) to screen."""
    half = 430 + 330 * v
    return W / 2 + u * half, WALL_Y + (H - WALL_Y) * (v ** 1.15)


class Stage:
    def __init__(self, els, bar):
        self.els, self.bar = els, bar
        self.items = []
        perc = synth = 0
        self.percs, self.synths = [], []
        for e in els:
            e.look = None
            if e.kind == "kick":
                e.look, e.col = "floor", "#fff1d6"
            elif e.kind == "clap":
                e.look, e.col = "blinders", "#ffd9a0"
            elif e.kind in ("hat", "open_hat", "cymbal"):
                e.look, e.col = "lasers", "#4ff0ff"
            elif e.family == "drums":
                e.look, e.col, e.lane = "heads", PERC_COLS[perc % len(PERC_COLS)], perc
                perc += 1
                self.percs.append(e)
            elif e.family == "bass":
                e.look, e.col = "strip", "#8a5cff"
            elif e.kind == "loop":
                e.look, e.col, e.lane = "columns", SYNTH_COLS[synth % len(SYNTH_COLS)], synth
                synth += 1
                self.synths.append(e)
            elif e.kind == "pad":
                e.look, e.col = "wash", "#3a6cff"
            elif e.kind == "vocal":
                e.look, e.col = "spot", "#ffffff"
            if e.look:
                self.items.append((e.label, e.col, e))

    def p(self, e, t):
        return e.presence(t, lead=self.bar, tail=self.bar)


def draw_room(c, st, t):
    c.clear(color("#000000").toColor())
    wash = [e for e in st.els if e.look == "wash"]
    pad = max((st.p(e, t) * (0.5 + 0.5 * e.sounding(t)) for e in wash), default=0.0)
    p = skia.Paint()
    top = color("#06070d")
    low = color("#121a3a" if pad < 0.05 else "#1a2d6e", 1.0)
    p.setShader(skia.GradientShader.MakeLinear([(0, 0), (0, WALL_Y)], [top.toColor(), low.toColor()]))
    c.drawRect(skia.Rect(0, 0, W, WALL_Y), p)
    if pad > 0:
        c.drawOval(skia.Rect(80, 120, W - 80, WALL_Y + 80), paint(color(wash[0].col, 0.35 * pad), blur=90))
    # floor
    floor = skia.Path()
    for i, (u, v) in enumerate(((-1, 0), (1, 0), (1, 1), (-1, 1))):
        q = floor_pt(u, v)
        floor.moveTo(*q) if i == 0 else floor.lineTo(*q)
    floor.close()
    c.drawRect(skia.Rect(0, WALL_Y, W, H), skia.Paint(Color4f=color("#030305")))
    c.drawPath(floor, skia.Paint(Color4f=color("#0a0a10"), AntiAlias=True))


def draw_truss(c):
    g = color("#3a3d48")
    p = paint(g, width=3, fill=False, add=False)
    for y in (TRUSS_Y - 10, TRUSS_Y + 10):
        c.drawLine(90, y, W - 90, y, p)
    x = 90
    while x < W - 90:
        c.drawLine(x, TRUSS_Y - 10, x + 14, TRUSS_Y + 10, paint(g, width=1.5, fill=False, add=False))
        c.drawLine(x + 14, TRUSS_Y + 10, x + 28, TRUSS_Y - 10, paint(g, width=1.5, fill=False, add=False))
        x += 28


def draw_floor_leds(c, st, e, t):
    p = st.p(e, t)
    if p <= 0:
        return
    rows, cols = 6, 14
    i = cm.bisect.bisect_right(e.t, t) - 1
    since = t - e.t[i] if i >= 0 else 9.0
    v = e.v[i] if i >= 0 else 0.0
    # the bar before the kick comes back: rows light one after another towards the front, the countdown
    sweep = -1.0
    for a, _b in e.spans:
        if a - st.bar <= t < a:
            sweep = (t - (a - st.bar)) / st.bar
    for r in range(rows):
        for k in range(cols):
            u0, u1 = -1 + 2 * k / cols, -1 + 2 * (k + 1) / cols
            v0, v1 = r / rows, (r + 1) / rows
            cu, cv = (u0 + u1) / 2, (v0 + v1) / 2
            d = math.hypot(cu * 1.0, (cv - 0.55) * 1.6)
            ring = math.exp(-((d - since * 3.2) ** 2) / 0.05) * math.exp(-since / 0.35) * v
            glow = 0.05 * p + 0.9 * ring
            if sweep >= 0:
                glow = max(glow, 0.7 * smooth(1 - abs(cv - sweep) * 3))
            if glow < 0.02:
                continue
            tile = skia.Path()
            for j, (uu, vv) in enumerate(((u0, v0), (u1, v0), (u1, v1), (u0, v1))):
                q = floor_pt(uu * 0.97, vv)
                tile.moveTo(*q) if j == 0 else tile.lineTo(*q)
            tile.close()
            c.drawPath(tile, paint(color(e.col, 0.55 * glow), blur=6))
            c.drawPath(tile, paint(color(e.col, 0.25 * glow), width=1.2, fill=False))


def draw_blinders(c, st, e, t):
    p = st.p(e, t)
    if p <= 0:
        return
    f = e.flash(t, 0.16)
    for x in (210, W - 210):
        y = TRUSS_Y + 34 - (1 - p) * 260
        c.drawLine(x, TRUSS_Y, x, y - 18, paint(color("#555555"), width=2, fill=False, add=False))
        c.drawRoundRect(skia.Rect(x - 34, y - 18, x + 34, y + 18), 5, 5,
                        skia.Paint(Color4f=color("#1c1c22"), AntiAlias=True))
        for dx in (-16, 16):
            for dy in (-8, 8):
                c.drawCircle(x + dx, y + dy, 7, paint(color(e.col, 0.15 + 0.85 * min(1, f))))
        if f > 0.02:
            c.drawCircle(x, y, 90, paint(color(e.col, 0.55 * min(1, f)), blur=60))
    if f > 0.05:
        c.drawRect(skia.Rect(0, 0, W, H), paint(color(e.col, 0.08 * min(1, f))))


def draw_lasers(c, st, e, t):
    p = st.p(e, t)
    if p <= 0:
        return
    i = cm.bisect.bisect_right(e.t, t) - 1
    f = e.flash(t, 0.09)
    step = int(e.step[i]) if i >= 0 else 0
    for side, x0 in ((-1, 300), (1, W - 300)):
        c.drawRect(skia.Rect(x0 - 12, WALL_Y - 10, x0 + 12, WALL_Y), skia.Paint(Color4f=color("#22262e")))
        if f < 0.03:
            continue
        spread = 0.5 + 0.35 * math.sin(step * 0.9 + side)
        for k in range(5):
            ang = -math.pi / 2 + side * (0.15 + spread * k / 4)
            x1, y1 = x0 + 900 * math.cos(ang), WALL_Y + 900 * math.sin(ang)
            c.drawLine(x0, WALL_Y - 6, x1, y1, paint(color(e.col, 0.35 * f * p), width=6, blur=4, fill=False))
            c.drawLine(x0, WALL_Y - 6, x1, y1, paint(color(e.col, 0.9 * f * p), width=1.3, fill=False))


def draw_heads(c, st, t):
    n = len(st.percs)
    for idx, e in enumerate(st.percs):
        p = st.p(e, t)
        if p <= 0:
            continue
        f = e.flash(t, 0.2)
        i = cm.bisect.bisect_right(e.t, t) - 1
        targets = [(-0.6, 0.55), (0.0, 0.35), (0.6, 0.6), (-0.25, 0.85), (0.3, 0.8)]
        for side in (-1, 1):
            hx = W / 2 + side * (160 + 330 * (idx + 0.5) / max(1, n))
            hy = TRUSS_Y + 26 - (1 - p) * 260
            c.drawLine(hx, TRUSS_Y, hx, hy - 12, paint(color("#555555"), width=2, fill=False, add=False))
            c.drawRoundRect(skia.Rect(hx - 13, hy - 12, hx + 13, hy + 12), 4, 4,
                            skia.Paint(Color4f=color("#202028"), AntiAlias=True))
            # the beam swings to the next target over a beat after each hit
            k = max(0, i) + (0 if side < 0 else 2)
            a, b = targets[k % len(targets)], targets[(k + 1) % len(targets)]
            since = t - e.t[i] if i >= 0 else 0.0
            m = smooth(min(1.0, since / 0.45))
            tu = (a[0] + (b[0] - a[0]) * m) * side
            tv = a[1] + (b[1] - a[1]) * m
            fx, fy = floor_pt(tu, tv)
            inten = (0.18 + 0.82 * min(1.0, f)) * p
            beam = skia.Path()
            r = 26 + 40 * tv
            beam.moveTo(hx - 5, hy + 8)
            beam.lineTo(hx + 5, hy + 8)
            beam.lineTo(fx + r, fy)
            beam.lineTo(fx - r, fy)
            beam.close()
            bp = skia.Paint(AntiAlias=True)
            bp.setShader(skia.GradientShader.MakeLinear([(hx, hy), (fx, fy)], [color(e.col, 0.55 * inten).toColor(),
                                                                               color(e.col, 0.08 * inten).toColor()]))
            bp.setBlendMode(skia.BlendMode.kPlus)
            bp.setMaskFilter(skia.MaskFilter.MakeBlur(skia.kNormal_BlurStyle, 3))
            c.drawPath(beam, bp)
            c.drawOval(skia.Rect(fx - r, fy - r * 0.3, fx + r, fy + r * 0.3), paint(color(e.col, 0.5 * inten),
                                                                                     blur=10))
            c.drawCircle(hx, hy + 6, 6, paint(color(e.col, 0.4 + 0.6 * inten)))


def draw_strip(c, st, e, t):
    p = st.p(e, t)
    if p <= 0:
        return
    s = e.sounding(t)
    f = e.flash(t, 0.12)
    lv = (0.12 + 0.6 * s + 0.4 * min(1, f)) * p
    y = H - 10
    c.drawLine(40, y, W - 40, y, paint(color(e.col, 0.6 * lv), width=10, blur=8, fill=False))
    c.drawLine(40, y, W - 40, y, paint(color(e.col, lv), width=3, fill=False))
    c.drawOval(skia.Rect(100, WALL_Y - 70, W - 100, WALL_Y + 40), paint(color(e.col, 0.25 * lv), blur=50))


def draw_columns(c, st, t):
    n = max(1, len(st.synths))
    span = W - 360
    for idx, e in enumerate(st.synths):
        p = st.p(e, t)
        if p <= 0:
            continue
        gx = 180 + span * (idx + 0.5) / n
        f = e.flash(t, 0.35 if not e.sustained else 0.8)
        s = e.sounding(t)
        lv = min(1.0, (0.6 * s + 0.6 * f) if not e.sustained else (0.35 + 0.65 * s))
        i = cm.bisect.bisect_right(e.t, t) - 1
        pitch = e.pitch[i] if i >= 0 else 60
        for k in range(3):
            x = gx + (k - 1) * 26
            full = 250 * p                  # columns grow up from the floor when the element arrives
            c.drawRect(skia.Rect(x - 7, WALL_Y - 10 - full, x + 7, WALL_Y - 10), skia.Paint(Color4f=color("#101218")))
            hgt = full * min(1.0, lv * (0.55 + 0.45 * ((pitch + k * 3) % 12) / 11))
            if hgt < 2:
                continue
            r = skia.Rect(x - 6, WALL_Y - 10 - hgt, x + 6, WALL_Y - 10)
            c.drawRect(r, paint(color(e.col, 0.5 * p), blur=8))
            c.drawRect(r, paint(color(e.col, 0.8 * p)))


def draw_spot(c, st, e, t):
    p = st.p(e, t)
    if p <= 0:
        return
    s = 0.25 + 0.75 * e.sounding(t)
    fx, fy = floor_pt(0, 0.5)
    beam = skia.Path()
    beam.moveTo(W / 2 - 8, 0)
    beam.lineTo(W / 2 + 8, 0)
    beam.lineTo(fx + 90, fy)
    beam.lineTo(fx - 90, fy)
    beam.close()
    c.drawPath(beam, paint(color(e.col, 0.12 * s * p), blur=12))
    c.drawOval(skia.Rect(fx - 95, fy - 26, fx + 95, fy + 26), paint(color(e.col, 0.3 * s * p), blur=14))


def render(song, bar0, bar1, out):
    sidecar, grid, els = cm.load(song)
    t0, t1 = grid.time_at(bar0 * 4), grid.time_at(bar1 * 4)
    bar = grid.time_at(bar0 * 4 + 4) - t0
    st = Stage(els, bar)
    info = skia.ImageInfo.Make(W, H, skia.kRGBA_8888_ColorType, skia.kPremul_AlphaType)
    surface = skia.Surface.MakeRaster(info)
    writer = cm.Writer(out, sidecar["sample"], t0, t1 - t0)
    n = int((t1 - t0) * cm.FPS)
    for k in range(n):
        t = t0 + k / cm.FPS
        c = surface.getCanvas()
        draw_room(c, st, t)
        for e in els:
            if e.look == "floor":
                draw_floor_leds(c, st, e, t)
        draw_columns(c, st, t)
        for e in els:
            if e.look == "strip":
                draw_strip(c, st, e, t)
            elif e.look == "lasers":
                draw_lasers(c, st, e, t)
            elif e.look == "spot":
                draw_spot(c, st, e, t)
        draw_truss(c)
        draw_heads(c, st, t)
        for e in els:
            if e.look == "blinders":
                draw_blinders(c, st, e, t)
        cm.legend(c, st.items, t)
        writer.frame(surface)
        if k % 300 == 0:
            print(f"  {k}/{n}", file=sys.stderr)
    writer.close()


if __name__ == "__main__":
    render(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4])
