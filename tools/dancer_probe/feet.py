#!/usr/bin/env python3.11
"""Feet sliding and where the VIPs stand, from reforce --dancer-probe files (docs/dancers-design.md "Feet sliding").

    tools/dancer_probe/feet.py RUN.tsv [RUN.tsv ...]          one table per run
    tools/dancer_probe/feet.py --json OUT.json RUN.tsv ...    and the numbers as JSON

A foot is planted while its ankle is within PLANT (8 mm) of its resting height (that dancer's and foot's 5th
percentile while standing) in two frames running; its slide is how far the ankle moves over the floor meanwhile.
Units are stage units (a dancer is about 1 tall); 0.01 is called a cm, as in the floor-slide measurements.
Floor work (the pose's ground > .25) is left out (tests/test_engine_floorslide.cpp measures it).
"""
import argparse
import json
import math
import sys
from collections import defaultdict

import numpy as np
import pandas as pd

VERBOSE = False
PLANT = 0.008      # ankle within this of its resting height: planted
VISIBLE = 0.05     # a planted ankle moving faster than this (units/s, 5 cm/s) is visibly sliding
JUMP = 0.02        # ... more than this in one frame (2 cm): a pop


def load(path):
    area = []
    cols = defaultdict(list)
    with open(path) as f:
        for line in f:
            p = line.rstrip("\n").split("\t")
            if p[0] == "A":
                area.append([float(v) for v in p[1:10]])
            elif p[0] == "D":
                cols["t"].append(float(p[1]))
                cols["id"].append(int(p[3]))
                cols["vip"].append(p[4])
                for k, i in (("walk", 5), ("ground", 6), ("anch", 7), ("x", 8), ("z", 9), ("bx", 10), ("bz", 11),
                             ("face", 12), ("lx", 13), ("ly", 14), ("lz", 15), ("rx", 16), ("ry", 17), ("rz", 18)):
                    cols[k].append(float(p[i]))
                cols["size"].append(float(p[19]))
                cols["desc"].append(p[20] if len(p) > 20 else "")
    d = {k: np.array(v) if k not in ("vip", "desc") else np.array(v, dtype=object) for k, v in cols.items()}
    return np.array(area), d


def area_at(area, t):
    """The VIP area row in force at time t (array of t, x1, z0, front, edgeX, widenK, gateA, gateB, shown)."""
    i = np.searchsorted(area[:, 0], t, side="right") - 1
    return area[np.clip(i, 0, len(area) - 1)]


def situation(vip, walk, prev_vip):
    if vip == "bouncer":
        return "bouncer"
    if vip in ("going in", "going out"):
        return "VIP way (to / through the gate)"
    where = "VIP inside" if vip == "in" else "main floor"
    if vip == "waiting":
        where = "main floor"
    return where + (", walking" if walk > 0.3 else ", in place")


def move_of(desc):
    """'showing off: house routine 17 · dancer 21' -> 'house routine 17'."""
    m = desc.split(" · ")[0]
    return m.split(": ", 1)[1] if ": " in m else m


def analyze(path):
    area, d = load(path)
    out = {"file": path}
    dt_frame = np.median(np.diff(np.unique(d["t"])))
    frames = []
    for i in np.unique(d["id"]):
        m = d["id"] == i
        t = d["t"][m]
        if len(t) < 3:
            continue
        g, vip, walk, desc = d["ground"][m], d["vip"][m], d["walk"][m], d["desc"][m]
        sx, sz, fa, k = d["x"][m], d["z"][m], d["face"][m], d["size"][m]
        # Full size only (not popping in, not shrinking away), and not in their first 3 s.
        full = (np.abs(k - np.median(k)) < 0.01 * np.median(k)) & (t > t[0] + 3)
        c, sn = np.cos(fa), np.sin(fa)
        where = np.array([situation(v, w, None) for v, w in zip(vip, walk)], dtype=object)
        moves = np.array([move_of(x) for x in desc], dtype=object)
        for side in ("l", "r"):
            x, y, z = d[side + "x"][m], d[side + "y"][m], d[side + "z"][m]
            stand = (g < 0.05) & full
            if stand.sum() < 30:
                continue
            rest = np.percentile(y[stand], 5)
            low = (y < rest + PLANT) & (g < 0.25) & full
            pl = low[1:] & low[:-1] & (np.diff(t) < 1.5 * dt_frame)
            # The foot in the dancer's own frame (spot, stage facing, size taken out); each frame's slide split into
            # the spot, the stage's turn and the move.
            wx, wz = x - sx, z - sz
            lx, lz = (wx * c - wz * sn) / k, (wx * sn + wz * c) / k
            rot = lambda cc, ss, ax, az: (ax * cc + az * ss, -ax * ss + az * cc)
            t1x, t1z = rot(c[1:], sn[1:], lx[:-1], lz[:-1])
            t0x, t0z = rot(c[:-1], sn[:-1], lx[:-1], lz[:-1])
            m1x, m1z = rot(c[1:], sn[1:], lx[1:] - lx[:-1], lz[1:] - lz[:-1])
            j = np.nonzero(pl)[0]
            frames.append(pd.DataFrame({
                "where": where[j + 1], "move": moves[j + 1], "t": t[j + 1], "id": i, "doing": desc[j + 1],
                "dt": np.diff(t)[j],
                "slide": np.hypot(np.diff(x), np.diff(z))[j],
                "spot": np.hypot(np.diff(sx), np.diff(sz))[j],
                "turn": (k[:-1] * np.hypot(t1x - t0x, t1z - t0z))[j],
                "mv": (k[1:] * np.hypot(m1x, m1z))[j],
            }))
    F = pd.concat(frames, ignore_index=True)
    F["speed"] = F["slide"] / F["dt"]

    def summary(G):
        T = max(G["dt"].sum(), 1e-9)
        sp = G["speed"].to_numpy()
        return {
            "planted_s": round(float(T), 1),
            "cm_per_s": round(100 * G["slide"].sum() / T, 2),
            "spot_cm_per_s": round(100 * G["spot"].sum() / T, 2),
            "turn_cm_per_s": round(100 * G["turn"].sum() / T, 2),
            "move_cm_per_s": round(100 * G["mv"].sum() / T, 2),
            "p50_cm_s": round(100 * float(np.percentile(sp, 50)), 2),
            "p95_cm_s": round(100 * float(np.percentile(sp, 95)), 2),
            "visible_pct": round(100 * float(G["dt"][G["speed"] > VISIBLE].sum()) / T, 1),
            "pops_per_min": round(60 * float((G["slide"] > JUMP).sum()) / T, 2),
        }
    out["feet"] = {k: summary(G) for k, G in F.groupby("where")}
    out["feet"]["ALL (not the bouncer)"] = summary(F[F["where"] != "bouncer"])
    mv = [(G["slide"].sum(), k, G) for k, G in F.groupby(["where", "move"]) if G["dt"].sum() >= 5]
    mv.sort(key=lambda e: -e[0])
    out["moves"] = [{"where": k[0], "move": k[1], **summary(G)} for _, k, G in mv[:15]]
    W = F[F["slide"] > JUMP].sort_values("slide", ascending=False).head(10)
    out["worst_pops"] = [{"cm": round(100 * r.slide, 1), "t": round(r.t, 2), "id": int(r.id), "where": r.where,
                          "doing": r.doing, "spot_cm": round(100 * r.spot, 1), "turn_cm": round(100 * r.turn, 1),
                          "move_cm": round(100 * r.mv, 1)} for r in W.itertuples()]
    out["vip_space"] = vip_space(area, d) if len(area) else None
    out["gate_crowd"] = gate_crowd(area, d)
    return out


def vip_space(area, d):
    """Where those inside the VIP stand: across the area (0 the floor's left edge .. 1 the side rope) and back to
    front (0 the back rope .. 1 the area's front), against an even spread over the same area."""
    m = d["vip"] == "in"
    if m.sum() < 60:
        return None
    t, bx, bz = d["t"][m], d["bx"][m], d["bz"][m]
    A = np.array([area_at(area, tt) for tt in t])
    x1, z0, front, edgeX, widenK, gateA, gateB = A[:, 1], A[:, 2], A[:, 3], A[:, 4], A[:, 5], A[:, 6], A[:, 7]
    # The part of the area the stage camera shows: from the back rope to the frame's bottom (front post: z ~ .45;
    # the probe's `front` is the floor's front, past the frame's edge, so use the gate's far post + .35 as the
    # front post (vip::area: frontPost) when it is nearer).
    edge = edgeX * (1 + widenK * -bz)
    u = (bx - edge) / np.maximum(x1 - edge, 1e-3)
    v = (bz - z0) / np.maximum(front - z0, 1e-3)
    gate = np.hypot(bx - x1, bz - 0.5 * (gateA + gateB))
    # The same for points spread evenly over each frame's area (Monte Carlo), within the planned pad.
    rng = np.random.default_rng(1)
    k = min(len(t), 4000)
    pick = rng.choice(len(t), k, replace=False)
    zs = z0[pick] + 0.35 + rng.random(k) * np.maximum(front[pick] - z0[pick] - 0.55, 0.05)
    ed = edgeX[pick] * (1 + widenK[pick] * -zs)
    xs = ed + 0.2 + rng.random(k) * np.maximum(x1[pick] - 0.35 - ed - 0.2, 0.05)
    gate_even = np.hypot(xs - x1[pick], zs - 0.5 * (gateA[pick] + gateB[pick]))
    # Nearest other VIP (same frame).
    nn = []
    for tt in np.unique(t)[::6]:
        f = t == tt
        if f.sum() < 2:
            continue
        P = np.stack([bx[f], bz[f]], 1)
        D = np.hypot(P[:, None, 0] - P[None, :, 0], P[:, None, 1] - P[None, :, 1])
        np.fill_diagonal(D, 9)
        nn.extend(D.min(1).tolist())
    # By how long they have been inside (this stay).
    since = np.zeros(len(t))
    ids = d["id"][m]
    for i in np.unique(ids):
        f = np.nonzero(ids == i)[0]
        tt = t[f]
        start = tt[0]
        for n, j in enumerate(f):
            if n and tt[n] - tt[n - 1] > 0.1:  # (out and in again)
                start = tt[n]
            since[j] = t[j] - start
    by_since = {}
    for lo, hi, name in ((0, 10, "0-10s"), (10, 30, "10-30s"), (30, 1e9, "30s+")):
        f = (since >= lo) & (since < hi)
        if f.sum() > 30:
            by_since[name] = {"share_pct": round(100 * float(f.mean()), 1),
                              "gate_dist_median": round(float(np.median(gate[f])), 2),
                              "within_0.8_pct": round(100 * float((gate[f] < 0.8).mean()), 1)}
    hist_u = np.histogram(np.clip(u, 0, 0.999), bins=5, range=(0, 1))[0]
    hist_v = np.histogram(np.clip(v, 0, 0.999), bins=4, range=(0, 1))[0]
    return {
        "frames": int(m.sum()),
        "area_w": round(float(np.median(x1 - edgeX)), 2), "area_d": round(float(np.median(front - z0)), 2),
        "gate_dist_median": round(float(np.median(gate)), 2),
        "gate_dist_even": round(float(np.median(gate_even)), 2),
        "within_0.8_of_gate_pct": round(100 * float((gate < 0.8).mean()), 1),
        "within_0.8_even_pct": round(100 * float((gate_even < 0.8).mean()), 1),
        "across_left_to_rope_pct": [round(100 * float(h) / len(u), 1) for h in hist_u],
        "back_to_front_pct": [round(100 * float(h) / len(v), 1) for h in hist_v],
        "nearest_vip_median": round(float(np.median(nn)), 2) if nn else None,
        # Pressed against the ropes (Peter 2026-12-03, "jammed ... against the ropes"): the body within .25 of each.
        "near_back_rope_pct": round(100 * float((bz - z0 < 0.25).mean()), 1),
        "near_side_rope_pct": round(100 * float((x1 - bx < 0.25).mean()), 1),
        "z_range": [round(float(np.percentile(bz, 2)), 2), round(float(np.percentile(bz, 98)), 2)],
        "by_time_inside": by_since,
    }


def gate_crowd(area, d):
    """Per frame: everyone whose body is inside the ropes (any phase: in, coming in, waiting to go out), how many of
    them within .8 of the gate, against how many an even spread would put there."""
    if not len(area):
        return None
    m = d["vip"] != "bouncer"
    t, bx, bz = d["t"][m], d["bx"][m], d["bz"][m]
    A = np.array([area_at(area, tt) for tt in t])
    x1, z0, edgeX, widenK, gA, gB = A[:, 1], A[:, 2], A[:, 4], A[:, 5], A[:, 6], A[:, 7]
    inside = (bx < x1) & (bz > z0) & (bx > edgeX * (1 + widenK * -bz))
    near = inside & (np.hypot(bx - x1, bz - 0.5 * (gA + gB)) < 0.8)
    F = pd.DataFrame({"t": t, "in": inside, "near": near}).groupby("t").sum()
    F = F[F["in"] > 0]
    if F.empty:
        return None
    share = F["near"].sum() / F["in"].sum()
    return {"frames_with_vips": len(F), "near_gate_share_pct": round(100 * float(share), 1),
            "frames_2plus_near_pct": round(100 * float((F["near"] >= 2).mean()), 1),
            "frames_3plus_near_pct": round(100 * float((F["near"] >= 3).mean()), 1),
            "frames_half_or_more_near_pct": round(100 * float((F["near"] * 2 >= F["in"]).mean()), 1)}


def show(r):
    print(f"\n== {r['file']}")
    hdr = f"{'s':>6s} {'cm/s':>6s} {'spot':>5s} {'turn':>5s} {'move':>5s} {'p50':>5s} {'p95':>6s} {'>5cm/s':>7s} {'pops/m':>6s}"
    row = lambda v: (f"{v['planted_s']:6.0f} {v['cm_per_s']:6.2f} {v['spot_cm_per_s']:5.2f} {v['turn_cm_per_s']:5.2f} "
                     f"{v['move_cm_per_s']:5.2f} {v['p50_cm_s']:5.2f} {v['p95_cm_s']:6.2f} {v['visible_pct']:6.1f}% "
                     f"{v['pops_per_min']:6.2f}")
    print(f"  {'feet (planted)':34s} {hdr}")
    for k, v in r["feet"].items():
        print(f"  {k:34s} {row(v)}")
    if VERBOSE:
        print("  moves that slide most:")
        for v in r["moves"][:8]:
            print(f"    {(v['where'][:18] + ': ' + v['move'])[:42]:42s} {row(v)}")
        for w in r["worst_pops"][:5]:
            print(f"    pop {w['cm']} cm t={w['t']} id {w['id']} {w['where']} (spot {w['spot_cm']} turn {w['turn_cm']} "
                  f"move {w['move_cm']}) {w['doing'][:50]}")
    s = r["vip_space"]
    if s:
        print(f"  VIP space: area {s['area_w']} x {s['area_d']}, to the gate median {s['gate_dist_median']} "
              f"(even spread {s['gate_dist_even']}), within .8 of it {s['within_0.8_of_gate_pct']}% "
              f"(even {s['within_0.8_even_pct']}%), nearest other VIP {s['nearest_vip_median']}")
        print(f"    body within .25 of the back rope {s['near_back_rope_pct']}%, of the side rope "
              f"{s['near_side_rope_pct']}%; z from {s['z_range'][0]} to {s['z_range'][1]} (2-98 %)")
        print(f"    across, left edge -> side rope: {s['across_left_to_rope_pct']}   back rope -> front: {s['back_to_front_pct']}")
        print("    by time inside:", "  ".join(f"{k}: {v['share_pct']}% of time, gate {v['gate_dist_median']}, "
                                                f"within .8 {v['within_0.8_pct']}%" for k, v in s["by_time_inside"].items()))
    g = r.get("gate_crowd")
    if g:
        print(f"  inside the ropes (any phase): {g['near_gate_share_pct']}% within .8 of the gate; frames with 2+ there "
              f"{g['frames_2plus_near_pct']}%, 3+ {g['frames_3plus_near_pct']}%, half or more of those inside "
              f"{g['frames_half_or_more_near_pct']}%")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("files", nargs="+")
    ap.add_argument("--json")
    ap.add_argument("-v", action="store_true", help="the moves that slide most, the worst pops")
    a = ap.parse_args()
    global VERBOSE
    VERBOSE = a.v
    res = [analyze(f) for f in a.files]
    for r in res:
        show(r)
    if a.json:
        with open(a.json, "w") as f:
            json.dump(res, f, indent=1)


if __name__ == "__main__":
    main()
