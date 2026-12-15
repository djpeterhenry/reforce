#!/usr/bin/env python3.11
"""Mockup 1, "travel": you move forward along a path; every hit of every element is an object placed ahead at its
distance (the distance travelled until it sounds), so each element's hits are seen coming and light up as they cross
the hit line a little ahead of you. Each element is its own kind of object:

    kick       gates over the path              clap      light pillars at the sides
    hats       sparks along the edges           perc      small shapes floating at the sides, one lane each
    bass loop  glowing slabs on the floor (as long as the note)
    synth loop lanterns with ribbons overhead, one lane each (sustained: wide soft ribbons)
    pad        the horizon's glow                sections  the palette (breakdown dim, build warmer and faster)

    python3.11 tools/elements_mock/travel.py "John Summit - In Chicago (Extended Mix)" 76 112 OUT.mp4
"""
import math
import sys

import numpy as np
import skia

import common as cm
from common import H, W, color, paint

AHEAD = 4.2        # seconds of hits visible ahead
HIT_LINE = 7.0     # world units ahead of the camera where a hit sounds
BASE_SPEED = 11.0  # units per second
F = 640.0          # focal length, pixels
HORIZON = H * 0.42
CAM_Y = 1.7

PALETTES = {       # section kind -> (sky top, sky horizon, floor lines)
    "Down": ("#05040c", "#1d1440", "#3b2d6e"),
    "Up": ("#0b0508", "#4a1830", "#9c3d4f"),
    "Chorus": ("#03060c", "#123a5a", "#2f86b0"),
}
PERC_COLS = ["#ffb347", "#7cf29a", "#ff6fb5", "#b49cff", "#ffe066"]
SYNTH_COLS = ["#5fd4ff", "#ff7d5f", "#c3ff5f", "#ff5fe0", "#ffd25f", "#5fffd0"]


def path_x(z):
    return 3.2 * math.sin(z / 37.0) + 1.4 * math.sin(z / 13.0 + 1.0)


class World:
    def __init__(self, sidecar, grid, els, t0, t1):
        self.grid, self.els = grid, els
        self.sections = sidecar["sections"]
        # distance travelled: the build sections speed up towards their end, the drop resets
        self.ts = np.arange(t0 - 2.0, t1 + AHEAD + 2.0, 1 / 240)
        speed = np.array([BASE_SPEED * self.speed_factor(t) for t in self.ts])
        self.zs = np.concatenate([[0.0], np.cumsum(speed[1:] * np.diff(self.ts))])
        self.assign()

    def section(self, t):
        cur = self.sections[0]
        for s in self.sections:
            if s["t"] <= t:
                cur = s
        return cur

    def speed_factor(self, t):
        s = self.section(t)
        if s["kind"] == "Up":
            # the build gathers speed over its stretch (to the next non-Up section)
            end = next((x["t"] for x in self.sections if x["t"] > t and x["kind"] != "Up"), s["end"])
            start = s["t"]
            for x in self.sections:
                if x["kind"] == "Up" and x["t"] <= t and all(y["kind"] == "Up" for y in self.sections
                                                             if x["t"] <= y["t"] <= t):
                    start = min(start, x["t"])
            return 1.0 + 0.9 * ((t - start) / max(1.0, end - start)) ** 2
        if s["kind"] == "Down":
            return 0.75
        return 1.0

    def z(self, t):
        return float(np.interp(t, self.ts, self.zs))

    def assign(self):
        """Element -> how it is drawn, by kind and family (works for any song)."""
        self.items = []
        perc = synth = 0
        for e in self.els:
            if e.kind == "kick":
                e.look, e.col = "gate", "#fff1d6"
            elif e.kind in ("clap",):
                e.look, e.col = "pillars", "#ff4fa3"
            elif e.kind in ("hat", "open_hat", "cymbal"):
                e.look, e.col = "sparks", "#8ff3ff"
            elif e.family == "drums":
                e.look, e.col, e.lane = "perc", PERC_COLS[perc % len(PERC_COLS)], perc
                perc += 1
            elif e.family == "bass":
                e.look, e.col = "slab", "#8a5cff"
            elif e.kind == "loop":
                e.look, e.col, e.lane = "lantern", SYNTH_COLS[synth % len(SYNTH_COLS)], synth
                synth += 1
            elif e.kind == "pad":
                e.look, e.col = "pad", "#ffffff"
            else:
                e.look, e.col = None, "#888888"
            if e.look:
                self.items.append((e.label, e.col, e))


def project(x, y, dz, cam_x):
    s = F / dz
    return W / 2 + (x - cam_x) * s, HORIZON - (y - CAM_Y) * s, s


def draw_sky(c, w, t):
    sec = w.section(t)["kind"]
    top, hor, _ = PALETTES.get(sec, PALETTES["Chorus"])
    pad = max((e.sounding(t) for e in w.els if e.look == "pad"), default=0.0)
    p = skia.Paint()
    p.setShader(skia.GradientShader.MakeLinear([(0, 0), (0, HORIZON + 4)], [color(top).toColor(),
                                                                                 color(hor).toColor()]))
    c.drawRect(skia.Rect(0, 0, W, HORIZON + 4), p)
    # the pad: a soft glow on the horizon
    glow = 0.25 + 0.75 * pad
    c.drawOval(skia.Rect(W * 0.1, HORIZON - 90, W * 0.9, HORIZON + 50),
               paint(color(PALETTES.get(sec, PALETTES["Chorus"])[2], 0.35 * glow), blur=60))
    c.drawRect(skia.Rect(0, HORIZON, W, H), skia.Paint(Color4f=color("#020205")))
    p = skia.Paint()        # haze where the floor meets the sky
    p.setShader(skia.GradientShader.MakeLinear([(0, HORIZON), (0, HORIZON + 70)],
                                               [color(hor, 0.55).toColor(), color(hor, 0.0).toColor()]))
    c.drawRect(skia.Rect(0, HORIZON, W, HORIZON + 70), p)


def draw_floor(c, w, t, cam_z, cam_x):
    sec = w.section(t)["kind"]
    line = PALETTES.get(sec, PALETTES["Chorus"])[2]
    kick = max((e.flash(t, 0.12) for e in w.els if e.look == "gate"), default=0.0)
    # cross lines every 3 units
    z0 = math.floor(cam_z / 3.0) * 3.0
    for i in range(1, 60):
        z = z0 + i * 3.0
        dz = z - cam_z
        if dz < 2.5:
            continue
        a = max(0.0, 1.0 - dz / 160.0) * (0.35 + 0.4 * kick)
        xs = path_x(z)
        x1, y1, _ = project(xs - 6, 0, dz, cam_x)
        x2, y2, _ = project(xs + 6, 0, dz, cam_x)
        c.drawLine(x1, y1, x2, y2, paint(color(line, a), width=max(0.6, 8 / dz), fill=False))
    # rails along the path
    for off in (-6, -2.2, 2.2, 6):
        pts = []
        for i in range(0, 80):
            dz = 1.0 + i * 2.0
            pts.append(project(path_x(cam_z + dz) + off, 0, dz, cam_x)[:2])
        path = skia.Path()
        path.moveTo(*pts[0])
        for q in pts[1:]:
            path.lineTo(*q)
        c.drawPath(path, paint(color(line, 0.5 if abs(off) > 3 else 0.25), width=1.6, fill=False))


def lit(e, j, t):
    """An object's brightness: dim while approaching, flashing as it crosses the hit line, fading after."""
    d = t - e.t[j]
    if d < 0:
        return 0.1 + 0.32 * max(0.0, 1.0 + d / AHEAD) ** 2
    return 0.25 + 0.75 * math.exp(-d / 0.22) * (0.5 + 0.5 * e.v[j])


def render(song, bar0, bar1, out):
    sidecar, grid, els = cm.load(song)
    t0, t1 = grid.time_at(bar0 * 4), grid.time_at(bar1 * 4)
    w = World(sidecar, grid, els, t0, t1)
    info = skia.ImageInfo.Make(W, H, skia.kRGBA_8888_ColorType, skia.kPremul_AlphaType)
    surface = skia.Surface.MakeRaster(info)
    writer = cm.Writer(out, sidecar["sample"], t0, t1 - t0)
    n = int((t1 - t0) * cm.FPS)
    for k in range(n):
        t = t0 + k / cm.FPS
        cam_z = w.z(t) - HIT_LINE      # a hit at time th sits at z(th): it crosses HIT_LINE ahead when it sounds
        cam_x = path_x(cam_z + 10.0) * 0.8
        c = surface.getCanvas()
        draw_sky(c, w, t)
        draw_floor(c, w, t, cam_z, cam_x)
        objs = []   # (dz, draw)
        for e in w.els:
            if not e.look or e.look == "pad":
                continue
            for j in e.window(t - 1.2, t + AHEAD):
                z = w.z(e.t[j])
                dz = z - cam_z
                if dz < 0.8:
                    continue
                objs.append((dz, e, j, z))
        objs.sort(key=lambda o: -o[0])
        for dz, e, j, z in objs:
            draw_object(c, w, e, j, z, dz, t, cam_z, cam_x)
        # a breath of the kick over everything
        kick = max((e.flash(t, 0.1) for e in w.els if e.look == "gate"), default=0.0)
        if kick > 0.05:
            c.drawRect(skia.Rect(0, 0, W, H), paint(color("#fff1d6", 0.05 * kick)))
        cm.legend(c, w.items, t)
        writer.frame(surface)
        if k % 300 == 0:
            print(f"  {k}/{n}", file=sys.stderr)
    writer.close()


def draw_object(c, w, e, j, z, dz, t, cam_z, cam_x):
    b = lit(e, j, t)
    fog = max(0.0, 1.0 - dz / (BASE_SPEED * AHEAD * 1.9))
    a = b * fog
    px = path_x(z)
    if e.look == "gate":
        pts = []
        for i in range(0, 25):
            ang = math.pi * i / 24
            x = px + 4.2 * math.cos(ang)
            y = 3.0 + 2.2 * math.sin(ang) if i not in (0, 24) else 3.0
            pts.append(project(x, y, dz, cam_x)[:2])
        bl = project(px - 4.2, 0, dz, cam_x)[:2]
        br = project(px + 4.2, 0, dz, cam_x)[:2]
        path = skia.Path()
        path.moveTo(*bl)
        for q in reversed(pts):
            path.lineTo(*q)
        path.lineTo(*br)
        wd = max(1.0, 30.0 / dz)
        c.drawPath(path, paint(color(e.col, 0.6 * a), width=wd * 3, blur=wd * 1.5, fill=False))
        c.drawPath(path, paint(color(e.col, a), width=wd, fill=False))
    elif e.look == "pillars":
        for side in (-1, 1):
            x = px + side * 5.0
            xa, ya, s = project(x, 0, dz, cam_x)
            xb, yb, _ = project(x, 5.5, dz, cam_x)
            wd = max(1.5, 0.35 * s)
            c.drawLine(xa, ya, xb, yb, paint(color(e.col, 0.5 * a), width=wd * 3, blur=wd, fill=False))
            c.drawLine(xa, ya, xb, yb, paint(color(e.col, a), width=wd, fill=False))
    elif e.look == "sparks":
        side = -1 if e.step[j] % 4 < 2 else 1
        x, y, s = project(px + side * 3.4, 0.08, dz, cam_x)
        r = max(1.2, 0.14 * s)
        c.drawCircle(x, y, r * 3, paint(color(e.col, 0.45 * a), blur=r * 2))
        c.drawCircle(x, y, r, paint(color(e.col, a)))
    elif e.look == "perc":
        side = -1 if e.lane % 2 == 0 else 1
        x, y, s = project(px + side * (2.4 + 0.75 * e.lane), 0.9 + 0.55 * e.lane, dz, cam_x)
        r = max(1.5, 0.22 * s) * (0.8 + 0.4 * e.v[j])
        shape = skia.Path()
        sides = 3 + e.lane % 3
        spin = t * (1.5 + e.lane) + j
        for i in range(sides):
            ang = spin + 2 * math.pi * i / sides
            q = (x + r * math.cos(ang), y + r * math.sin(ang))
            shape.moveTo(*q) if i == 0 else shape.lineTo(*q)
        shape.close()
        c.drawPath(shape, paint(color(e.col, 0.5 * a), blur=r))
        c.drawPath(shape, paint(color(e.col, a)))
    elif e.look == "slab":
        z2 = w.z(e.t[j] + min(e.dur[j], 0.9) * 0.9)
        dz2 = max(dz + 0.3, z2 - cam_z)
        quad = skia.Path()
        for k, (zz, sx) in enumerate(((dz, -1), (dz, 1), (dz2, 1), (dz2, -1))):
            pxz = path_x(cam_z + zz)
            q = project(pxz + sx * 1.3, 0.02, zz, cam_x)[:2]
            quad.moveTo(*q) if k == 0 else quad.lineTo(*q)
        quad.close()
        c.drawPath(quad, paint(color(e.col, 0.45 * a), blur=max(1.0, 12 / dz)))
        c.drawPath(quad, paint(color(e.col, 0.55 * a)))
    elif e.look == "lantern":
        lx = px + (-3.6 + 1.45 * e.lane)
        ly = 3.6 + 0.45 * (e.lane % 3)
        dz = max(dz, HIT_LINE if e.sustained else 3.0)   # a held note: what is left of it, from the hit line
        x, y, s = project(path_x(cam_z + dz) + (-3.6 + 1.45 * e.lane), ly, dz, cam_x)
        z2 = w.z(e.t[j] + min(e.dur[j], 1.6))
        dz2 = max(dz + 0.2, z2 - cam_z)
        x2, y2, _ = project(path_x(cam_z + dz2) + (-3.6 + 1.45 * e.lane), ly, dz2, cam_x)
        if e.sustained:
            wd = min(14.0, max(2.0, 0.25 * s))
            c.drawLine(x, y, x2, y2, paint(color(e.col, 0.35 * a), width=wd * 2.5, blur=wd, fill=False))
            c.drawLine(x, y, x2, y2, paint(color(e.col, 0.5 * a), width=wd, fill=False))
        else:
            c.drawLine(x, y, x2, y2, paint(color(e.col, 0.45 * a), width=max(1.0, 0.08 * s), fill=False))
            r = max(1.5, 0.2 * s)
            c.drawCircle(x, y, r * 2.6, paint(color(e.col, 0.45 * a), blur=r * 1.6))
            c.drawCircle(x, y, r, paint(color(e.col, a)))


if __name__ == "__main__":
    render(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4])
