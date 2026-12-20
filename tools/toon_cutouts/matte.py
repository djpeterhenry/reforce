#!/usr/bin/env python3.11
"""Step 3: each performer's cutout loop, from the SAM masks (segment.py) and the pixel owners (owners.py).

For each performer:
  - the loop's period: the lag at which its masked drawings repeat best (cel animation reuses drawings exactly);
  - the window: the period-long stretch of the shot that repeats most cleanly and is least covered by others;
  - the matte: SAM's mask (only the pixels it owns), small holes filled, the edge refined against the background
    plate (the soft alpha of the ink line's outer edge, the background's color taken out of the edge pixels);
  - extra layers asked for in the config ("dust": the scribbled dust cloud round the bass player, found as what differs
    from the background inside a box);
  - the loop rotated so frame 0 falls on a downbeat of the source's music, identical drawings shared, packed into an
    atlas (padded cells), with <name>.json for reforce (engine/ToonFlats.hpp) and a contact sheet to check by eye.

Local work only: everything goes to ~/reforce/toon_ref/cutouts/<name>/. Nothing derived from the footage goes in the
repo.

Usage: matte.py [name ...]
"""
import json
import os, sys, math
from pathlib import Path
import numpy as np
import cv2

REF = Path.home() / "reforce/toon_ref"
WORK = REF / "work"
OUT = REF / "cutouts"

FPS = 24000 / 1001
BPM = 160.9
FIRST_BEAT = 4.42      # source frame of the first beat (measured from the audio's onsets)
FRAMES_PER_BEAT = 60 / BPM * FPS
KID_UNITS = 1.0        # a standing kid's height on the stage (stage units: the 3D dancers are about 1 tall)
PAD = 8                # transparent pixels round each atlas cell (mip levels don't bleed)


def load_owner(name):
    z = np.load(WORK / "sam" / name / "owners.npz")
    shp = tuple(z["shape"])
    return np.unpackbits(z["own"], axis=-1, count=shp[-1]).astype(bool).reshape(shp)


def fill_small_holes(m, img, bg, bgv, max_area):
    inv = (~m).astype(np.uint8)
    n, lab, stats, _ = cv2.connectedComponentsWithStats(inv, connectivity=4)
    h, w = m.shape
    out = m.copy()
    for k in range(1, n):
        x, y, ww, hh, area = stats[k]
        if x == 0 or y == 0 or x + ww >= w or y + hh >= h:
            continue  # touches the crop's border: outside
        if area > max_area:
            continue
        sel = lab == k
        # A real gap shows the floor: keep it open when its pixels look like the background plate.
        v = bgv[sel]
        if v.mean() > 0.7:
            d = np.abs(img[sel].astype(np.float32) - bg[sel].astype(np.float32)).max(axis=1)
            if np.median(d) < 18:
                continue
        out[sel] = True
    return out


def refine(img, bg, bgv, m, others, logit=None):
    """Soft alpha from SAM's mask, its edge snapped to the ink line.

    SAM's boundary sits within a pixel or two of the black outline. Outside it, dark ink pixels SAM left out come back
    (by how much darker than the floor they are); inside its outermost pixels, ones that look exactly like the floor
    there (a halo) go. Light parts of the drawing (white shoes on a pale floor) are inside their own outline, so they
    are never judged against the floor."""
    k5 = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (5, 5))
    mu = m.astype(np.uint8)
    rim = m & ~(cv2.erode(mu, k5) > 0)
    outer = (cv2.dilate(mu, k5) > 0) & ~m
    fl = img.astype(np.float32)
    bgf = bg.astype(np.float32)
    diff = np.abs(fl - bgf).max(axis=2)
    luma = fl @ np.array([0.114, 0.587, 0.299], np.float32)
    bl = bgf @ np.array([0.114, 0.587, 0.299], np.float32)
    a = cv2.GaussianBlur(m.astype(np.float32), (0, 0), 0.6)
    a[cv2.erode(mu, k5) > 0] = 1.0
    # Ink SAM left out, just outside.
    ink = np.clip((bl - luma - 18.0) / 45.0, 0, 1)
    sel = outer & bgv & ~others
    a[sel] = np.maximum(a[sel], ink[sel])
    a[outer & ~bgv] = np.minimum(a[outer & ~bgv], 0.5)
    # A floor halo inside the rim: pixels matching the plate.
    halo = rim & bgv & (diff < 16)
    a[halo] = np.minimum(a[halo], np.clip((diff[halo] - 5.0) / 14.0, 0, 1))
    a[others & ~m] = 0.0
    a = np.clip(a, 0, 1)
    # Color: take the background out of partly covered edge pixels (F = (I - (1 - a) B) / a).
    f = fl.copy()
    part = (a > 0.08) & (a < 0.98) & bgv
    if part.any():
        aa = a[part][:, None]
        f[part] = np.clip((f[part] - (1 - aa) * bgf[part]) / aa, 0, 255)
    return a, f.astype(np.uint8)


def rigid_repair(rgba, spec, off):
    """A rigid prop (an instrument that hardly changes from drawing to drawing) that another performer crossed in the
    shot: in some frames a bite out of it, a dark smear or specks. `spec` (config "rigid", full-frame pixels):
    "good", the loop frames where it is whole (picked by eye from the sheet); "region", rectangles [x0, y0, x1, y1]
    that are the prop alone (no hands, no strings): those are rebuilt in every other frame; "align", a rectangle of
    the prop that is intact everywhere, to line the donor up by (the prop rocks a little from drawing to drawing).
    Each bad frame takes the good frame, shifted by up to 8 px, that matches it best over "align", and gets its
    region from it, feathered. `off`: the loop frames' origin in the full frame. Returns the frames and the rebuilt
    indices."""
    ox, oy = off
    if spec.get("follow"):
        return rigid_follow(rgba, spec, off)
    H, W = rgba.shape[1:3]
    good = [int(g) for g in spec["good"] if 0 <= int(g) < len(rgba)]
    region = np.zeros((H, W), bool)
    for x0, y0, x1, y1 in spec["region"]:
        region[max(0, y0 - oy):max(0, y1 - oy), max(0, x0 - ox):max(0, x1 - ox)] = True
    ax0, ay0, ax1, ay1 = spec["align"]
    ax0, ay0, ax1, ay1 = ax0 - ox, ay0 - oy, ax1 - ox, ay1 - oy
    w = cv2.GaussianBlur(region.astype(np.float32), (9, 9), 2.0)[..., None]
    out = rgba.copy()
    fixed = []
    S = 8
    F = rgba.astype(np.float32)
    for i in range(len(rgba)):
        if i in good:
            continue
        tgt = F[i, ay0:ay1, ax0:ax1]
        best = None
        for j in good:
            for dy in range(-S, S + 1):
                for dx in range(-S, S + 1):
                    src = F[j, ay0 - dy:ay1 - dy, ax0 - dx:ax1 - dx]
                    if src.shape != tgt.shape:
                        continue
                    e = float(np.abs(src - tgt).mean())
                    if best is None or e < best[0]:
                        best = (e, j, dx, dy)
        _, j, dx, dy = best
        donor = np.roll(np.roll(F[j], dy, axis=0), dx, axis=1)
        out[i] = np.clip(F[i] * (1 - w) + donor * w + 0.5, 0, 255).astype(np.uint8)
        fixed.append((i, j, dx, dy))
    return out, fixed


def rigid_twins(rgba, spec, off, order, imgs, own, oth, matte_frame):
    """rigid_repair with "twins": true (Peter 2026-12-19, after "follow": "the bass still looks weird ... figure out
    something that fixes it both per frame and is decent temporally"). The prop's drawings come back elsewhere in the
    shot, not only a whole loop later (the bass player's cels are reused out of order: 79 to 100 frames apart), while
    whoever crossed it dances to another cycle and is somewhere else then. So each bitten loop frame takes its region
    from a twin: a frame of the shot showing the same drawing (over "align", the player's own pixels, mean difference
    under "twin_diff", default 3.5: the same cel differs by video noise, about 2) with nobody else over the region.
    The same cel at the same place: right in every frame and the loop moves as the cartoon does. Frames with no clean
    twin are left as they are (listed). Returns the frames and (loop frame, source, twin, diff, covered px)."""
    ox, oy = off
    n = len(imgs)
    H, W = rgba.shape[1:3]
    good = {int(g) for g in spec["good"]}
    region = np.zeros((H, W), bool)
    for x0, y0, x1, y1 in spec["region"]:
        region[max(0, y0 - oy):max(0, y1 - oy), max(0, x0 - ox):max(0, x1 - ox)] = True
    ax0, ay0, ax1, ay1 = spec["align"]
    abox = np.zeros((H, W), bool)
    abox[max(0, ay0 - oy):ay1 - oy, max(0, ax0 - ox):ax1 - ox] = True
    near = cv2.dilate(region.astype(np.uint8), np.ones((15, 15), np.uint8)) > 0
    cov = np.array([(oth[q] & near).sum() for q in range(n)])
    G = imgs.astype(np.float32).mean(-1)
    w = cv2.GaussianBlur(region.astype(np.float32), (9, 9), 2.0)[..., None]
    lim = float(spec.get("twin_diff", 3.5))
    out = rgba.copy()
    info = []
    for k, i in enumerate(order):
        if k in good:
            continue
        sel = abox & own[i]
        d = np.array([np.abs(G[q][sel] - G[i][sel]).mean() for q in range(n)])
        same = [q for q in range(n) if d[q] < lim]
        q = min(same, key=lambda q: (cov[q], d[q]))
        if os.environ.get("TWIN_DEBUG"):
            print("   ", k, i, sorted([(round(float(d[j]), 2), j, int(cov[j])) for j in range(n)])[:10])
        if cov[q] > spec.get("twin_cover", 40):
            info.append((k, i, None, None, int(cov[q])))
            continue
        twin = matte_frame(q).astype(np.float32)
        out[k] = np.clip(rgba[k].astype(np.float32) * (1 - w) + twin * w + 0.5, 0, 255).astype(np.uint8)
        info.append((k, i, q, round(float(d[q]), 2), int(cov[q])))
    return out, info


def rigid_follow(rgba, spec, off):
    """rigid_repair with "follow": true (Peter 2026-12-19: every repaired frame looked right, but "the animation of
    the repaired region looks jumpy": each took the best-matching good frame and a whole-pixel shift, so the donor
    drawing and its shift changed from frame to frame). Here one good frame ("ref", default the first good one) is the
    prop's only drawing: its region goes into every frame (the good ones too, so the whole loop moves alike), moved and
    turned to follow the prop where it is intact ("align"), sub-pixel (ECC, rotation and shift), the motion smoothed
    round the loop a little ("smooth", frames; 0 off). Returns the frames and (frame, dx, dy, degrees) per frame."""
    ox, oy = off
    n, H, W = rgba.shape[:3]
    good = [int(g) for g in spec["good"] if 0 <= int(g) < n]
    ref = int(spec.get("ref", good[0]))
    region = np.zeros((H, W), bool)
    for x0, y0, x1, y1 in spec["region"]:
        region[max(0, y0 - oy):max(0, y1 - oy), max(0, x0 - ox):max(0, x1 - ox)] = True
    ax0, ay0, ax1, ay1 = spec["align"]
    amask = np.zeros((H, W), np.uint8)
    amask[max(0, ay0 - oy):ay1 - oy, max(0, ax0 - ox):ax1 - ox] = 255
    w = cv2.GaussianBlur(region.astype(np.float32), (9, 9), 2.0)[..., None]
    F = rgba.astype(np.float32)

    def gray(f):  # the drawing over black, smoothed (ECC likes gradients)
        g = (f[..., :3].mean(-1) * f[..., 3] / 255.0).astype(np.float32)
        return cv2.GaussianBlur(g, (0, 0), 1.5)

    G = [gray(F[i]) for i in range(n)]
    # Each frame's warp from the reference (2x3, euclidean), chained from the frame before as the first guess.
    warps = [None] * n
    crit = (cv2.TERM_CRITERIA_EPS | cv2.TERM_CRITERIA_COUNT, 200, 1e-6)
    order = list(range(ref, n)) + list(range(ref - 1, -1, -1))
    for i in order:
        if i == ref:
            warps[i] = np.eye(2, 3, dtype=np.float32)
            continue
        guess = warps[i - 1] if i > ref else warps[i + 1]
        m = guess.copy()
        try:
            _, m = cv2.findTransformECC(G[ref], G[i], m, cv2.MOTION_EUCLIDEAN, crit, amask, 5)
        except cv2.error:
            m = guess.copy()
        warps[i] = m
    # (angle, dx, dy) per frame, smoothed round the loop.
    p = np.array([[np.degrees(np.arctan2(m[1, 0], m[0, 0])), m[0, 2], m[1, 2]] for m in warps])
    k = int(spec.get("smooth", 0))
    if k > 0:
        ker = np.exp(-0.5 * (np.arange(-2 * k, 2 * k + 1) / k) ** 2)
        ker /= ker.sum()
        pad = np.concatenate([p[-2 * k:], p, p[:2 * k]])
        p = np.stack([np.convolve(pad[:, c], ker, "valid") for c in range(3)], 1)
    out = rgba.copy()
    info = []
    for i in range(n):
        a, dx, dy = p[i]
        c, s_ = np.cos(np.radians(a)), np.sin(np.radians(a))
        m = np.array([[c, -s_, dx], [s_, c, dy]], np.float32)
        # (ECC's warp maps the reference's coordinates to the frame's: warp the reference with its inverse map)
        donor = cv2.warpAffine(F[ref], m, (W, H), flags=cv2.INTER_LINEAR | cv2.WARP_INVERSE_MAP,
                               borderMode=cv2.BORDER_CONSTANT, borderValue=0)
        out[i] = np.clip(F[i] * (1 - w) + donor * w + 0.5, 0, 255).astype(np.uint8)
        info.append((i, round(float(dx), 2), round(float(dy), 2), round(float(a), 2)))
    return out, info


def main():
    cfg = json.loads((REF / "cutouts/config.json").read_text())
    names = sys.argv[1:] or [n for n, c in cfg["chars"].items()
                             if (WORK / "sam" / c.get("sam", n) / "owners.npz").exists()]
    a0, b0 = cfg["range"]
    z = np.load(WORK / "bg.npz")
    BG, BGV = z["bg"], z["valid"]
    report = {}
    for name in names:
        c = cfg["chars"][name]
        x0, y0, x1, y1 = c["crop"]
        sam = c.get("sam", name)  # (a second loop of the same performer: its SAM masks)
        own = load_owner(sam)  # frames x h x w
        n = own.shape[0]
        imgs = np.stack([cv2.imread(str(WORK / "frames" / f"{a0 + i:04d}.png"))[y0:y1, x0:x1] for i in range(n)])
        bg, bgv = BG[y0:y1, x0:x1], BGV[y0:y1, x0:x1]
        # Others: pixels anyone else owns (their SAM masks), per frame.
        others = []
        for o in cfg["chars"]:
            if o in (name, sam) or not (WORK / "sam" / o / "owners.npz").exists():
                continue
            ox0, oy0, ox1, oy1 = cfg["chars"][o]["crop"]
            ix0, iy0, ix1, iy1 = max(x0, ox0), max(y0, oy0), min(x1, ox1), min(y1, oy1)
            if ix0 >= ix1 or iy0 >= iy1:
                continue
            others.append((o, load_owner(o), (ix0, iy0, ix1, iy1)))
        oth = np.zeros_like(own)
        for o, om, (ix0, iy0, ix1, iy1) in others:
            ox0, oy0 = cfg["chars"][o]["crop"][:2]
            oth[:, iy0 - y0:iy1 - y0, ix0 - x0:ix1 - x0] |= om[:, iy0 - oy0:iy1 - oy0, ix0 - ox0:ix1 - ox0]
        # Extra layers (dust): what differs from the plate inside a box, not owned by anyone else.
        extra = np.zeros_like(own)
        if "dust" in c:
            dx0, dy0, dx1, dy1 = c["dust"]
            box = np.zeros(own.shape[1:], bool)
            box[dy0 - y0:dy1 - y0, dx0 - x0:dx1 - x0] = True
            for i in range(n):
                d = np.abs(imgs[i].astype(np.float32) - bg.astype(np.float32)).max(axis=2)
                near = cv2.dilate(oth[i].astype(np.uint8), np.ones((15, 15), np.uint8)) > 0  # (others' soft edges)
                e = (d > c.get("dust_thresh", 38)) & box & bgv & ~near
                e = cv2.morphologyEx(e.astype(np.uint8), cv2.MORPH_OPEN, np.ones((2, 2), np.uint8)) > 0
                e = cv2.dilate(e.astype(np.uint8), np.ones((3, 3), np.uint8)) > 0
                extra[i] = e
        # Period: the lag at which the masked drawings repeat best.
        small = [cv2.resize((imgs[i] * (own[i] | extra[i])[..., None]).astype(np.float32), None, fx=0.5, fy=0.5)
                 for i in range(n)]
        small = np.stack(small)
        lo, hi = c.get("period_range", [12, 80])
        if "period" in c:
            P = int(c["period"])
        else:
            best = None
            for lag in range(lo, min(hi, n - 8) + 1):
                d = np.abs(small[:-lag] - small[lag:]).mean()
                if best is None or d < best[0] - 1e-6:
                    best = (d, lag)
            P = best[1]
            # Prefer the shortest lag that repeats nearly as well (a two-bar repeat also repeats at four bars).
            for lag in range(lo, P):
                if lag < n - 8 and np.abs(small[:-lag] - small[lag:]).mean() < best[0] * 1.15 and P % lag == 0:
                    P = lag
                    break
        # Window: the start whose loop repeats most cleanly against the next period and is least covered by others.
        cover = np.array([(oth[i] & cv2.dilate((own[i]).astype(np.uint8), np.ones((9, 9), np.uint8)).astype(bool)).sum()
                          for i in range(n)], np.float32)
        area = np.array([own[i].sum() for i in range(n)], np.float32)
        cands = []
        win = c.get("window")
        for s in range(0, n - P + 1):
            if win and not (win[0] <= s <= win[1]):
                continue
            idx = np.arange(s, s + P)
            seam = np.abs(small[s] - small[(s + P) if s + P < n else s + P - P]).mean() if s + P < n else \
                np.abs(small[s + P - 1] - small[s - 1]).mean() if s > 0 else 0
            rep = np.abs(small[idx[idx + P < n]] - small[idx[idx + P < n] + P]).mean() if (idx + P < n).any() else \
                np.abs(small[idx[idx - P >= 0]] - small[idx[idx - P >= 0] - P]).mean()
            occ = cover[idx].sum() / max(area[idx].sum(), 1)
            cands.append((rep + seam * 0.5 + occ * 400.0, s, rep, seam, occ))
        cands.sort()
        _, s, rep, seam, occ = cands[0]
        beats = max(1, round(P / FRAMES_PER_BEAT))
        if beats == 3:
            beats = 4
        if beats > 4:
            beats = 8
        # Rotate: frame 0 on a downbeat (beat k with k % 4 == 0 counted from the first beat), or for loops under a bar,
        # on any beat.
        step = FRAMES_PER_BEAT * (4 if beats >= 4 else beats)
        src0 = a0 + s
        j = math.ceil((src0 - FIRST_BEAT) / step)
        down = FIRST_BEAT + j * step  # first downbeat at or after the window start (source frames)
        rot = int(round(down - src0)) % P
        order = [s + (rot + k) % P for k in range(P)]
        # Occlusion patch: cel animation repeats its drawings exactly, so each loop frame may come from any cycle of
        # the shot; take the one least covered by others (ties: the nearest to the window).
        patched = 0
        for k, i in enumerate(order):
            cyc = [i + j * P for j in range(-n // P - 1, n // P + 2) if 0 <= i + j * P < n]
            # Only cycles that really show the same drawing (the shot's first frames may be another move).
            same = [q for q in cyc if np.abs(small[q] - small[i]).mean() < min(4.0, max(2.0, rep * 2.5)) or q == i]
            q = min(same, key=lambda q: (cover[q] / max(area[q], 1) > 0.002, cover[q], abs(q - i)))
            if q != i:
                patched += 1
            order[k] = q
        # Mattes.
        def matte_frame(i):
            m = own[i]
            m = fill_small_holes(m, imgs[i], bg, bgv, c.get("hole_area", 300))
            a, f = refine(imgs[i], bg, bgv, m, oth[i])
            if extra[i].any():
                d = np.abs(imgs[i].astype(np.float32) - bg.astype(np.float32)).max(axis=2)
                ea = np.clip((d - 20.0) / 40.0, 0, 1) * extra[i]
                fe = imgs[i].astype(np.float32)
                part = (ea > 0.05) & (ea < 0.98)
                aa = ea[part][:, None]
                fe[part] = np.clip((fe[part] - (1 - aa) * bg[part].astype(np.float32)) / aa, 0, 255)
                take = ea > a
                f[take] = fe[take].astype(np.uint8)
                a = np.maximum(a, ea)
            # Small specks off the body (noise) go: components under 12 px not touching the body.
            solid = (a > 0.5).astype(np.uint8)
            nlab, lab, st, _ = cv2.connectedComponentsWithStats(solid, connectivity=8)
            if nlab > 2:
                for k in range(1, nlab):
                    if st[k, 4] < c.get("speck", 12):
                        a[lab == k] = 0
            # Levels: the upload is dim (its whites at about 155 of 255); stretched back so white is white.
            gain = cfg.get("gain", 1.0)
            if gain != 1.0:
                f = np.clip(255.0 * (f.astype(np.float32) * gain / 255.0) ** cfg.get("gamma", 1.0), 0, 255).astype(np.uint8)
            return (np.dstack([f, (a * 255 + 0.5).astype(np.uint8)]))

        rgba = [matte_frame(i) for i in order]
        rgba = np.stack(rgba)
        if "rigid" in c and c["rigid"].get("twins"):
            rgba, fixed = rigid_twins(rgba, c["rigid"], (x0, y0), order, imgs, own, oth, matte_frame)
            if fixed:
                print(f"  {name}: rigid part from twins (loop frame, source frame, twin, diff, covered px): {fixed}",
                      flush=True)
        elif "rigid" in c:
            rgba, fixed = rigid_repair(rgba, c["rigid"], (x0, y0))
            if fixed:
                print(f"  {name}: rigid part rebuilt (frame, from, dx, dy): {fixed}", flush=True)
        # Bounding box over the loop.
        al = rgba[..., 3] > 8
        ys, xs = np.where(al.any(0))
        bx0, bx1, by0, by1 = xs.min(), xs.max() + 1, ys.min(), ys.max() + 1
        rgba = rgba[:, by0:by1, bx0:bx1]
        H, W = rgba.shape[1:3]
        # Feet: the lowest solid row of each drawing; the floor is where they are most of the time (the 85th
        # percentile: hops lift above it); x the middle of the lowest solid pixels.
        feet = []
        for f in rgba:
            sol = f[..., 3] > 128
            rows = np.where(sol.any(1))[0]
            yb = rows.max()
            xsb = np.where(sol[max(0, yb - 3):yb + 1].any(0))[0]
            feet.append((float(xsb.mean()), float(yb)))
        feet = np.array(feet)
        if "anchor_x" in c:
            ax = float(c["anchor_x"]) - x0 - bx0
        else:
            ax = float(np.median(feet[:, 0]))
        ay = float(np.percentile(feet[:, 1], 85))
        # Standing height: the anchor up to the top of the tallest drawing that is on the floor.
        tops = [np.where((f[..., 3] > 128).any(1))[0].min() for f in rgba]
        height_px = float(ay - np.median(tops))
        # Identical drawings shared (cel animation: each drawing held two frames or more).
        cells, uniq = [], []
        for f in rgba:
            hit = -1
            for k, u in enumerate(uniq):
                if np.abs(u.astype(np.int16) - f.astype(np.int16)).mean() < 1.2:
                    hit = k
                    break
            if hit < 0:
                uniq.append(f)
                hit = len(uniq) - 1
            cells.append(hit)
        cw, ch = W + 2 * PAD, H + 2 * PAD
        cols = max(1, min(len(uniq), int(math.ceil(math.sqrt(len(uniq) * ch / cw)))))
        rows = int(math.ceil(len(uniq) / cols))
        atlas = np.zeros((rows * ch, cols * cw, 4), np.uint8)
        for k, u in enumerate(uniq):
            cx, cy = k % cols, k // cols
            atlas[cy * ch + PAD:cy * ch + PAD + H, cx * cw + PAD:cx * cw + PAD + W] = u
        od = OUT / name
        (od / "frames").mkdir(parents=True, exist_ok=True)
        for old in (od / "frames").glob("*.png"):
            old.unlink()
        for k, f in enumerate(rgba):
            cv2.imwrite(str(od / "frames" / f"{k:03d}.png"), f[..., [0, 1, 2, 3]])
        cv2.imwrite(str(od / f"{name}_atlas.png"), atlas)
        feet_full = [(fx + x0 + bx0, fy + y0 + by0) for fx, fy in feet]
        meta = {
            "name": name,
            "atlas": f"{name}_atlas.png",
            "frames": P,
            # "speed" (config): the loop played that many times faster (Peter 2026-12-19: the girls in the blue and
            # green dresses "seem to move slowly", their long moves at reforce's tempi; "let's try playing those 2
            # at double time"): the same frames over fewer beats.
            "beats": beats / c.get("speed", 1),
            "cols": cols, "rows": rows, "cell_w": cw, "cell_h": ch,
            "cells": cells,
            "anchor": [round(ax + PAD, 1), round(ay + PAD, 1)],
            "height_px": round(height_px, 1),
            "units_per_px": None,  # filled below once every kid's height is known
            # Where it stood in the shot: x across the frame, depth from the back row's feet (y 330) to the front's (970).
            "scene": c.get("scene", [round((ax + x0 + bx0) / 1440.0, 3),
                                     round(min(1.0, max(0.0, (ay + y0 + by0 - 330.0) / 640.0)), 3)]),
            "source": {"video": cfg["source"], "frames": [a0 + i for i in order], "window_start": a0 + s,
                       "downbeat_frame": round(down, 2), "crop": [int(x0 + bx0), int(y0 + by0), int(W), int(H)]},
            "feet": [[round(fx + PAD, 1), round(fy + PAD, 1)] for fx, fy in feet],
            "kind": c.get("kind", "kid"),
            "gang": c.get("gang", True),
            "performer": c.get("sam", name),  # (an extra loop of another performer: theirs; either one is out, not both)
            "quality": {"repeat_error": round(float(rep), 2), "seam_error": round(float(seam), 2),
                        "covered_by_others": round(float(occ), 4), "drawings": len(uniq),
                        "patched_frames": patched,
                        # Loop frames whose mask reaches the crop's edge (cut off: widen the crop).
                        "edge_frames": int(sum(1 for q in order if own[q][[0, -1]].any() or own[q][:, [0, -1]].any())),
                        "covered_after_patch": round(float(sum(cover[q] for q in order) / max(sum(area[q] for q in order), 1)), 4)},
        }
        (od / f"{name}.json").write_text(json.dumps(meta, indent=1))
        report[name] = meta
        print(f"{name}: period {P} ({beats} beats), window {a0 + s}, rot {rot}, {len(uniq)} drawings, "
              f"{W}x{H}, repeat {rep:.2f} seam {seam:.2f} covered {occ:.4f} patched {patched}", flush=True)
        sheet(name, rgba, ay, ax)
    scale_all(cfg)


def scale_all(cfg):
    """One px-to-stage scale for everyone (sizes as drawn): a standing kid's median height is KID_UNITS."""
    metas = {}
    for d in OUT.iterdir():
        j = d / f"{d.name}.json"
        if d.is_dir() and j.exists():
            metas[d.name] = json.loads(j.read_text())
    kids = [m["height_px"] for m in metas.values() if m.get("kind", "kid") == "kid"]
    if not kids:
        return
    upp = KID_UNITS / float(np.median(kids))
    for name, m in metas.items():
        m["units_per_px"] = round(upp, 6)
        (OUT / name / f"{name}.json").write_text(json.dumps(m, indent=1))


def checker(h, w, s=12):
    y, x = np.mgrid[0:h, 0:w]
    c = (((x // s) + (y // s)) % 2).astype(np.uint8)
    return np.where(c[..., None] == 1, 205, 160).astype(np.uint8).repeat(3, 2)


def sheet(name, rgba, ay, ax):
    """Contact sheet: every frame over a checkerboard (top) and over a dark and a saturated color (fringe shows)."""
    n, H, W = rgba.shape[:3]
    cols = 9 if n % 9 == 0 else (10 if n % 10 == 0 else 6)
    rows = int(math.ceil(n / cols))
    tiles = []
    backs = [checker(H, W), np.full((H, W, 3), (40, 30, 30), np.uint8), np.full((H, W, 3), (40, 200, 60), np.uint8)]
    for bi, back in enumerate(backs):
        for k in range(n):
            f = rgba[k].astype(np.float32)
            a = f[..., 3:4] / 255.0
            o = (f[..., :3] * a + back.astype(np.float32) * (1 - a)).astype(np.uint8)
            cv2.line(o, (0, int(ay)), (W - 1, int(ay)), (0, 0, 255), 1)
            cv2.drawMarker(o, (int(ax), int(ay)), (255, 0, 0), cv2.MARKER_CROSS, 10, 1)
            cv2.putText(o, str(k), (3, 14), 0, 0.45, (0, 255, 255), 1)
            tiles.append(o)
    rows_all = rows * len(backs)
    sh = np.zeros((rows_all * H, cols * W, 3), np.uint8)
    for t, o in enumerate(tiles):
        bi, k = divmod(t, n)
        r, cc = bi * rows + k // cols, k % cols
        sh[r * H:(r + 1) * H, cc * W:(cc + 1) * W] = o
    cv2.imwrite(str(OUT / name / f"{name}_sheet.png"), sh)


if __name__ == "__main__":
    main()
