#!/usr/bin/env python3.11
"""tools/dancer_probe/turning.py DUMP.tsv: how fast planted feet turn, and what turns them (body heading, the stage's
facing, the foot's own knee-guessed yaw)."""
import sys, numpy as np, pandas as pd
df = pd.read_csv(sys.argv[1], sep='\t'); DT = 1 / 60
def sharp(w): return np.clip((w - 0.05) / 0.25, 0, 1)
acc = {}
def add(k, t, v): a = acc.setdefault(k, [0, 0]); a[0] += t; a[1] += v
for (s, d), g in df.groupby(['seed', 'dancer']):
    st = ((g.ground < .05) & (g.k > .95) & (g.walk < .02)).to_numpy()
    by = np.unwrap(g.yaw.to_numpy()); fac = g.facing.to_numpy()
    for side, sg in (('l', 1), ('r', -1)):
        fy = np.unwrap(g['yaw' + side].to_numpy()); own = fy - by
        low = (g[side + 'y'].to_numpy() < 0.008) & st
        P = (sharp(g['w' + side].to_numpy()) > .5) & low
        fd = g.fading.to_numpy()
        for name, mk in (('planted', P[1:] & P[:-1]), ('planted, in a crossfade', P[1:] & P[:-1] & (fd[1:] > 0)),
                         ('planted, not fading', P[1:] & P[:-1] & (fd[1:] == 0)), ('low, not planted', low[1:] & low[:-1] & ~(P[1:] & P[:-1]))):
            t = mk.sum() * DT
            add((name, 'foot'), t, np.abs(np.diff(fy))[mk].sum()); add((name, 'body heading (move + stage)'), t, np.abs(np.diff(by))[mk].sum())
            add((name, 'stage facing'), t, np.abs(np.diff(fac))[mk].sum()); add((name, "foot's own (knee guess)"), t, np.abs(np.diff(own))[mk].sum())
for k, (t, v) in sorted(acc.items()): print(f"{k[0]:26} {k[1]:30} {57.3 * v / t:6.1f} deg/s  ({t:.0f} s)")
