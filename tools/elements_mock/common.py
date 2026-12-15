"""Shared bits for the element mockup clips: the sidecar, the song's grid, hit envelopes, and the video writer.

The clips read a djtools elements sidecar (~/Music/PioneerDJ/LocalSamples/Elements/<song>.elements.json, see
djtools docs/elements.md) and render offline with skia, audio cut from the sample the sidecar names.
"""
import bisect
import json
import math
import pathlib
import subprocess
import sys

import numpy as np
import skia

ELEMENTS = pathlib.Path.home() / "Music" / "PioneerDJ" / "LocalSamples" / "Elements"
W, H, FPS = 1280, 720, 30


class Grid:
    """The sidecar's beatgrid: [seconds, beat] markers, linear between them, the outer tempo beyond."""

    def __init__(self, markers):
        self.s = [m[0] for m in markers]
        self.b = [m[1] for m in markers]

    def _seg(self, xs, x):
        return min(max(bisect.bisect_right(xs, x) - 1, 0), len(xs) - 2)

    def time_at(self, beat):
        i = self._seg(self.b, beat)
        return self.s[i] + (beat - self.b[i]) * (self.s[i + 1] - self.s[i]) / (self.b[i + 1] - self.b[i])

    def beat_at(self, t):
        i = self._seg(self.s, t)
        return self.b[i] + (t - self.s[i]) * (self.b[i + 1] - self.b[i]) / (self.s[i + 1] - self.s[i])


class Element:
    """One element's hits as arrays, and its spans in seconds."""

    def __init__(self, e, grid):
        self.id, self.kind, self.family, self.label = e["id"], e["kind"], e["family"], e["label"]
        self.sustained = bool(e.get("stats", {}).get("sustained"))
        ev = e["events"]
        self.t = np.array([x["t"] for x in ev])
        self.v = np.array([x["v"] for x in ev])
        self.dur = np.array([x.get("dur", 0.15) or 0.15 for x in ev])
        self.step = np.array([x.get("step", 0) for x in ev])
        self.pitch = np.array([x.get("pitch") or 60.0 for x in ev])
        self.spans = [(grid.time_at(s["bar"] * 4), grid.time_at(s["end_bar"] * 4)) for s in e.get("spans", [])]

    def flash(self, t, tau=0.18):
        """Sum of the recent hits' strengths, each decaying with tau seconds."""
        i = bisect.bisect_right(self.t, t)
        out = 0.0
        for j in range(max(0, i - 6), i):
            out += self.v[j] * math.exp(-(t - self.t[j]) / tau)
        return min(1.5, out)

    def sounding(self, t):
        """0..1 while a hit's duration lasts (for long sounds)."""
        i = bisect.bisect_right(self.t, t) - 1
        if i < 0:
            return 0.0
        d = t - self.t[i]
        return float(self.v[i]) * max(0.0, 1.0 - d / max(0.05, self.dur[i]))

    def window(self, a, b):
        """Indexes of hits with a <= t < b."""
        return range(bisect.bisect_left(self.t, a), bisect.bisect_left(self.t, b))

    def presence(self, t, lead, tail):
        """0..1: 1 inside a span, easing in over `lead` seconds before it and out over `tail` after."""
        best = 0.0
        for a, b in self.spans:
            if a - lead <= t <= b + tail:
                if t < a:
                    p = 1.0 - (a - t) / lead
                elif t > b:
                    p = 1.0 - (t - b) / tail
                else:
                    p = 1.0
                best = max(best, p)
        return smooth(best)


def smooth(x):
    x = min(1.0, max(0.0, x))
    return x * x * (3 - 2 * x)


def load(song):
    path = ELEMENTS / f"{song}.elements.json"
    s = json.loads(path.read_text())
    grid = Grid(s["grid"]["markers"])
    els = [Element(e, grid) for e in s["elements"] if not e.get("hidden") and e.get("events")]
    return s, grid, els


def color(hex_rgb, a=1.0):
    r, g, b = (int(hex_rgb[i:i + 2], 16) for i in (1, 3, 5))
    return skia.Color4f(r / 255, g / 255, b / 255, max(0.0, min(1.0, a)))


def paint(c, width=0.0, blur=0.0, fill=True, add=True):
    p = skia.Paint(Color4f=c, AntiAlias=True)
    p.setStyle(skia.Paint.kFill_Style if fill else skia.Paint.kStroke_Style)
    if not fill:
        p.setStrokeWidth(width)
        p.setStrokeCap(skia.Paint.kRound_Cap)
    if blur > 0:
        p.setMaskFilter(skia.MaskFilter.MakeBlur(skia.kNormal_BlurStyle, blur))
    if add:
        p.setBlendMode(skia.BlendMode.kPlus)
    return p


class Writer:
    """Frames to an MP4 through ffmpeg, with the song's audio from t0 for dur seconds."""

    def __init__(self, out, sample, t0, dur):
        self.out = out
        fade = f"afade=t=in:d=0.8,afade=t=out:st={dur - 1.5:.3f}:d=1.5"
        self.p = subprocess.Popen(
            ["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba", "-s", f"{W}x{H}", "-r", str(FPS),
             "-i", "-", "-ss", f"{t0:.4f}", "-t", f"{dur:.4f}", "-i", sample, "-af", fade,
             "-c:v", "libx264", "-preset", "medium", "-crf", "20", "-pix_fmt", "yuv420p",
             "-c:a", "aac", "-b:a", "192k", "-shortest", "-movflags", "+faststart", str(out)],
            stdin=subprocess.PIPE)

    def frame(self, surface):
        self.p.stdin.write(surface.makeImageSnapshot().tobytes())

    def close(self):
        self.p.stdin.close()
        self.p.wait()
        print(f"{self.out}: {pathlib.Path(self.out).stat().st_size / 1e6:.1f} MB", file=sys.stderr)


def legend(canvas, items, t, x=18, y=H - 18):
    """Element names at the bottom left, each lit by its hits: for judging the mapping by eye."""
    font = skia.Font(skia.Typeface("Helvetica"), 13)
    for name, col, el in reversed(items):
        f = el.flash(t, 0.15)
        p = skia.Paint(Color4f=color(col, 0.28 + 0.72 * min(1.0, f)), AntiAlias=True)
        canvas.drawString(name, x, y, font, p)
        y -= 17
