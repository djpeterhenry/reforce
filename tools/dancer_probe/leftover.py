#!/usr/bin/env python3.11
"""tools/dancer_probe/leftover.py DUMP.tsv: low feet the source doesn't call planted, by speed (missed contacts or real
footwork?), and the moves with the most slide left under the best hold."""
import sys, numpy as np, pandas as pd
import os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from holds import tracks, s_air, sharp
DT = 1 / 60
tr = list(tracks(sys.argv[1]))
df = pd.read_csv(sys.argv[1], sep='\t', usecols=['seed', 'dancer', 'move', 'style'])
moves = [g.move.to_numpy() for _, g in df.groupby(['seed', 'dancer']) for _ in (0, 1)]
bins = [0, 5, 10, 20, 40, 1e9]; hist = np.zeros(len(bins) - 1); D = np.zeros(len(bins) - 1)
per = {}
for T, mv in zip(tr, moves):
    m, y, st = T['m'], T['y'], T['stand']; P = sharp(T['w']) > 0.5
    low = (y < 0.008) & st
    both = low[1:] & low[:-1] & ~P[1:] & ~P[:-1]
    sp = np.linalg.norm(np.diff(m, axis=0), axis=1) / DT
    for i in range(len(bins) - 1):
        mk = both & (sp * 100 >= bins[i]) & (sp * 100 < bins[i + 1]); hist[i] += mk.sum() * DT; D[i] += sp[mk].sum() * DT
    h, lift, hy, _ = s_air(T, step=10.0, yawhold=True)
    lowh = ((y + lift) < 0.008) & st; bh = lowh[1:] & lowh[:-1]
    d = np.linalg.norm(np.diff(h, axis=0), axis=1)
    for i in np.where(bh)[0]:
        e = per.setdefault(mv[i + 1], [0, 0, 0]); e[0] += DT; e[1] += d[i]; e[2] += d[i] if not P[i + 1] else 0
print("low, not planted frames, by the move's own foot speed (cm/s):")
for i in range(len(bins) - 1): print(f"  {bins[i]:>3}-{bins[i+1]:<4} {hist[i]:6.0f} s  ({100*hist[i]/hist.sum():4.1f} %), {100*D[i]/hist.sum():5.2f} cm/s of the not-planted slide")
tot = sum(v[1] for v in per.values())
print("moves with the most slide left (air, never step, turn held):")
for mv, (t, d, u) in sorted(per.items(), key=lambda kv: -kv[1][1])[:15]:
    print(f"  {mv:28} {t:5.0f} s low  {100*d/t:6.2f} cm/s  {100*d/tot:4.1f} % of all left")
