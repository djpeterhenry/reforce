#!/usr/bin/env python3.11
"""tools/dancer_probe/plants.py DUMP.tsv (FEET_DUMP, see holds.py): how standing moves plant and lift their feet, and where a planted foot's drift comes from (the move's own feet, not held)."""
import sys, numpy as np, pandas as pd
df = pd.read_csv(sys.argv[1], sep='\t')
FPS = 60
out = []
def pr(*a): print(*a)
plants = []; swings = []; parts = {'spot': 0, 'turn': 0, 'move': 0, 'total': 0}; fadeD = [0, 0]; fadeT = [0, 0]
for (seed, d), g in df.groupby(['seed', 'dancer']):
    g = g.reset_index(drop=True)
    stand = ((g.ground < 0.05) & (g.k > 0.95) & (g.walk < 0.02)).to_numpy()
    sx, sz, fa = g.spotx.to_numpy(), g.spotz.to_numpy(), g.facing.to_numpy()
    fad = g.fading.to_numpy()
    for side in 'lr':
        x, y, z = g['%sx' % side].to_numpy(), g['%sy' % side].to_numpy(), g['%sz' % side].to_numpy()
        w = g['w%s' % side].to_numpy()
        n = len(g)
        i = 0
        while i < n:
            if not stand[i] or w[i] <= 0.02: i += 1; continue
            j = i
            while j + 1 < n and stand[j + 1] and w[j + 1] > 0.02: j += 1
            dur = (j - i + 1) / FPS
            dr = np.hypot(x[i:j + 1] - x[i], z[i:j + 1] - z[i])
            # how the plant ends: the foot lifts (> 2 cm within .5 s) or stays down
            k2 = min(n, j + 1 + 30)
            lifted = np.argmax(y[j + 1:k2] > 0.02) if np.any(y[j + 1:k2] > 0.02) else -1
            ended_by = 'still standing' if j + 1 >= n or not stand[min(n - 1, j + 1)] else ('lift' if lifted >= 0 else 'stays down')
            plants.append(dict(dur=dur, end=dr[-1], far=dr.max(), ended=ended_by, lift_after=(lifted + 1) / FPS if lifted >= 0 else np.nan,
                               fade=fad[i:j + 1].mean() > 0, minw=w[i:j + 1].min(), meanw=w[i:j + 1].mean(), move=g.move[i]))
            # per frame decomposition of the planted foot's motion
            for f in range(i + 1, j + 1):
                dx, dz = x[f] - x[f - 1], z[f] - z[f - 1]
                spx, spz = sx[f] - sx[f - 1], sz[f] - sz[f - 1]
                # turn: the facing change turns the foot about the spot
                a = fa[f] - fa[f - 1]; rx, rz = x[f - 1] - sx[f - 1], z[f - 1] - sz[f - 1]
                tx, tz = rx * np.cos(a) + rz * np.sin(a) - rx, -rx * np.sin(a) + rz * np.cos(a) - rz
                parts['total'] += np.hypot(dx, dz); parts['spot'] += np.hypot(spx, spz); parts['turn'] += np.hypot(tx, tz)
                parts['move'] += np.hypot(dx - spx - tx, dz - spz - tz)
                fadeD[fad[f]] += np.hypot(dx, dz); fadeT[fad[f]] += 1 / FPS
            # the swing after: to the next plant
            k = j + 1
            while k < n and stand[k] and w[k] <= 0.02: k += 1
            if k < n and stand[k] and k > j + 1:
                swings.append(dict(dur=(k - j - 1) / FPS, lift=y[j + 1:k].max(), travel=np.hypot(x[k] - x[j], z[k] - z[j]),
                                   air=(y[j + 1:k] > 0.008).sum() / FPS))
            i = j + 1
P = pd.DataFrame(plants); S = pd.DataFrame(swings)
T = P.dur.sum()
pr(f"plants {len(P)}, {T:.0f} s planted")
q = lambda s: f"p10 {s.quantile(.1):.2f} p50 {s.quantile(.5):.2f} p90 {s.quantile(.9):.2f} max {s.max():.2f}"
pr("  plant length (s)        ", q(P.dur))
pr("  drift by the end (cm)   ", q(100 * P.end))
pr("  furthest drift (cm)     ", q(100 * P.far))
pr("  drift rate end/len cm/s ", q(100 * P.end / P.dur.clip(lower=.05)))
pr("  weight never full (min w < .5): %.1f %% of plants; mean weight < .9: %.1f %%" % (100 * (P.minw < .5).mean(), 100 * (P.meanw < .9).mean()))
pr("  in a crossfade: %.1f %% of plants, %.1f %% of planted time" % (100 * P.fade.mean(), 100 * P[P.fade].dur.sum() / T))
for e, gg in P.groupby('ended'):
    pr(f"  ends: {e:15} {100*len(gg)/len(P):5.1f} % of plants; drift at end {q(100*gg.end)}; lifts after (s) {gg.lift_after.median():.2f}")
pr("swings", len(S))
pr("  swing length (s)        ", q(S.dur))
pr("  off the floor (>8 mm) s ", q(S.air))
pr("  highest (cm)            ", q(100 * S.lift))
pr("  swings with no lift > 8 mm: %.1f %%; > 2 cm: %.1f %% of swings" % (100 * (S.lift < 0.008).mean(), 100 * (S.lift > 0.02).mean()))
tot = parts['total']
pr("planted foot motion (cm/s over planted time): total %.2f = spot %.2f, turn %.2f, move %.2f (path lengths, not additive)" % tuple(100 * parts[k] / T for k in ('total', 'spot', 'turn', 'move')))
pr("planted foot speed: in a crossfade %.2f cm/s (%.1f %% of time), outside %.2f" % (100 * fadeD[1] / max(fadeT[1], 1e-9), 100 * fadeT[1] / sum(fadeT), 100 * fadeD[0] / fadeT[0]))
