#!/usr/bin/env python3.11
"""Hold strategies for standing feet replayed offline on the move's own feet, scored alike (docs/dancers-design.md
"Planted feet: what the hold costs the move").

    FEET_SEEDS=3 [FEET_MINGLE=1] FEET_DUMP=PATH.tsv build/reforce_engine_tests -tc="feet: measure what the hold costs*" --no-skip
    tools/dancer_probe/holds.py PATH.tsv ['strategy|strategy']

Columns: slide (ankle path on the floor, cm/s), net (over 0.2 s), plntd (while the source has it planted), toe (the
faster of toe and heel), turn (deg/s), vis% (> 5 cm/s), pop/m, dev (the held foot from the move's, cm; mean, p95,
> 6 cm %), air95 (how fast the foot is corrected in the air), step/m (catch-up steps a foot-minute). The "engine"
rows read the dump's drawn feet; their slide counts steps' and pivots' motion (the dump has no held foot height):
for the engine use the test's own report.
"""
import sys, numpy as np, pandas as pd
FPS = 60.0; DT = 1 / FPS
LOW = 0.008; TOE = 0.11; HEEL = 0.05

def tracks(path):
    df = pd.read_csv(path, sep='\t')
    for (seed, d), g in df.groupby(['seed', 'dancer']):
        g = g.reset_index(drop=True)
        stand = ((g.ground < 0.05) & (g.k > 0.95) & (g.walk < 0.02)).to_numpy()
        for side in 'lr':
            yield dict(stand=stand, m=g[[side + 'x', side + 'z']].to_numpy(), y=g[side + 'y'].to_numpy(), w=g['w' + side].to_numpy(),
                       yaw=g['yaw' + side].to_numpy(), k=g.k.to_numpy(), fade=g.fading.to_numpy(), pitch=g['pitch' + side].to_numpy(),
                       held=g[['h' + side + 'x', 'h' + side + 'z']].to_numpy(), hyaw=g['hyaw' + side].to_numpy(),
                       drawn=g[['d' + side + 'x', 'd' + side + 'z']].to_numpy(), dy=g['d' + side + 'y'].to_numpy())

def sharp(w): return np.clip((w - 0.05) / 0.25, 0, 1)

# ---- strategies: return held positions h (n,2), extra lift (n), yaw (n), steps
def s_none(T, **o): return T['m'].copy(), np.zeros(len(T['y'])), T['yaw'].copy(), 0

def s_current(T, **o):
    m, w, st = T['m'], T['w'], T['stand']; n = len(w); h = m.copy()
    on = False; px = pz = 0; held = 0; amt = 1; gave = False; let = False
    for i in range(n):
        want = w[i] if st[i] else 0
        if want < 0.02 and not (on and held > 0.02): on = False; held = 0; gave = False; let = False; continue
        if want < 0.02: let = True
        if let and want >= 0.02:
            px, pz = m[i] + (np.array([px, pz]) - m[i]) * held; held = 1; let = False
        if not on: on = True; px, pz = m[i]; amt = 1; gave = False
        if gave: amt = max(0, amt - DT / 0.15)
        wi = want * amt
        wi = max(wi, held - DT / 0.3)
        held = wi
        d = np.array([px, pz]) - m[i]
        if not gave and not let and np.hypot(*d) > 0.12: gave = True
        h[i] = m[i] + d * wi
    return h, np.zeros(n), T['yaw'].copy(), 0

def s_air(T, step=0.08, down=0.008, sharpen=True, yawhold=False, follow=False, steptime=0.25, ahead=0.0, hard=0.15, **o):
    """Planted: held. Let go as the move's foot lifts (paid in the air; 0.5 s at most). Too far: a step there.
    follow: once let go and still down, the foot moves with the move's own motion (keeping the offset) instead of
    blending back; the offset is paid off as it lifts."""
    m, y, st, yaw = T['m'], T['y'], T['stand'], T['yaw']; w = sharp(T['w']) if sharpen else T['w']
    n = len(w); h = m.copy(); lift = np.zeros(n); hy = yaw.copy()
    off = np.zeros(2); offy = 0.0; mode = 0  # 0 free (offset decaying in the air), 1 planted
    pin = np.zeros(2); piny = 0.0; letT = 0; stepT = -1; steps = 0; prevm = m[0]
    # lookahead (the move is known in advance): how long this plant goes on
    P = (w > 0.5) & st; rem = np.zeros(n); r = 0.0
    for i in range(n - 1, -1, -1):
        r = r + DT if P[i] else 0.0; rem[i] = r
    for i in range(n):
        if not st[i]:
            off[:] = 0; offy = 0; mode = 0; stepT = -1; h[i] = m[i]; continue
        if w[i] > 0.5 and mode == 0:  # comes down: held where it is shown now
            mode = 1; pin = m[i] + off; piny = yaw[i] + offy; stepT = -1
        if mode == 1 and w[i] <= 0.5 and stepT < 0:
            mode = 0; letT = 0
        if mode == 1:
            off = pin - m[i]; offy = piny - yaw[i]
            far = np.hypot(*off)
            if stepT < 0 and far > step and (rem[i] > ahead or far > hard): stepT = 0
            if stepT >= 0:
                stepT = min(1, stepT + DT / steptime); e = stepT * stepT * (3 - 2 * stepT)
                lift[i] = 0.04 * np.sin(np.pi * stepT)
                cur = pin + (m[i] - pin) * e; h[i] = cur
                if yawhold: hy[i] = piny + (yaw[i] - piny) * e
                if stepT >= 1: pin = m[i].copy(); piny = yaw[i]; stepT = -1; steps += 1
                continue
            h[i] = pin; hy[i] = piny if yawhold else yaw[i]; continue
        # free: the offset paid off in the air
        letT += DT
        air = np.clip(1 - (y[i] - down) / 0.03, 0, 1)
        if letT > 0.5: keep = max(0, 1 - DT / 0.3)
        else: keep = air if not follow else air
        off *= keep if letT > 0.5 else 1
        if letT <= 0.5:
            # scale the offset by how far up the foot is (relative to when it let go)
            pass
        h[i] = m[i] + off * (air if letT <= 0.5 else 1)
        if letT <= 0.5 and air < 1: off = off * air  # once paid, stays paid
        hy[i] = (yaw[i] + offy * air) if yawhold else yaw[i]
        if yawhold: offy *= air
    return h, lift, hy, steps

def s_oracle(T, **o):
    """Knows the future: each plant held at its mean place; the offsets eased across the swings between plants."""
    m, st = T['m'], T['stand']; w = sharp(T['w']); n = len(w); h = m.copy()
    on = (w > 0.5) & st
    off = np.full((n, 2), np.nan)
    i = 0
    while i < n:
        if not on[i]: i += 1; continue
        j = i
        while j + 1 < n and on[j + 1]: j += 1
        c = m[i:j + 1].mean(0); off[i:j + 1] = c - m[i:j + 1]; h[i:j + 1] = c; i = j + 1
    # between plants: interpolate the offset (zero at standing edges)
    idx = np.where(~np.isnan(off[:, 0]))[0]
    i = 0
    while i < n:
        if not np.isnan(off[i, 0]) or not st[i]: i += 1; continue
        j = i
        while j + 1 < n and np.isnan(off[j + 1, 0]) and st[j + 1]: j += 1
        a = off[i - 1] if i > 0 and not np.isnan(off[i - 1, 0]) else np.zeros(2)
        b = off[j + 1] if j + 1 < n and not np.isnan(off[j + 1, 0]) else np.zeros(2)
        L = j - i + 2
        for f in range(i, j + 1):
            u = (f - i + 1) / L; u = u * u * (3 - 2 * u); h[f] = m[f] + a + (b - a) * u
        i = j + 1
    return h, np.zeros(n), T['yaw'].copy(), 0

def s_engine(T, **o): return T['held'].copy(), np.zeros(len(T['y'])), T['hyaw'].copy(), 0
def s_engine_none(T, **o): return T['drawn'].copy(), np.zeros(len(T['y'])), T['yaw'].copy(), 0

# ---- scoring
def score(tr, fn, **o):
    A = dict(lowT=0, ank=0, ank_net=0, toe=0, turn=0, vis=0, pops=0, devs=[], air=[], steps=0, standT=0, plantT=0, plantD=0)
    for T in tr:
        h, lift, hy, steps = fn(T, **o); A['steps'] += steps
        st, y, k = T['stand'], T['y'] + lift, T['k']
        low = (y < LOW) & st
        both = low[1:] & low[:-1]
        d = np.linalg.norm(np.diff(h, axis=0), axis=1)
        fw = np.stack([np.sin(hy), np.cos(hy)], 1) * (TOE * k)[:, None]
        toe = h + fw; heel = h - fw * (HEEL / TOE)
        dt_ = np.linalg.norm(np.diff(toe, axis=0), axis=1); dh = np.linalg.norm(np.diff(heel, axis=0), axis=1)
        flat = both & (np.abs(T['pitch'][1:]) < 0.05)
        A['lowT'] += both.sum() * DT; A['ank'] += d[both].sum(); A['vis'] += (d[both] / DT > 0.05).sum() * DT
        A['pops'] += (d[both] > 0.02).sum()
        A['toe'] += np.maximum(dt_, dh)[both].sum()
        dy = np.abs(np.angle(np.exp(1j * np.diff(hy)))); A['turn'] += dy[both].sum()
        # net motion over 0.2 s while low throughout
        H = 6
        if len(h) > 2 * H:
            lowrun = np.convolve(low.astype(int), np.ones(2 * H + 1, int), 'valid') == 2 * H + 1
            net = np.linalg.norm(h[2 * H:] - h[:-2 * H], axis=1) / (2 * H * DT)
            A['ank_net'] += net[lowrun].sum() * DT
            A.setdefault('netT', 0); A['netT'] += lowrun.sum() * DT
        dev = np.linalg.norm(h - T['m'], axis=1)[st]; A['devs'].append(dev)
        air = (y > LOW) & st
        corr = np.linalg.norm(np.diff(h - T['m'], axis=0), axis=1) / DT
        A['air'].append(corr[air[1:] & air[:-1]])
        A['standT'] += st.sum() * DT
        P = (sharp(T['w']) > 0.5) & st
        A['plantT'] += (P[1:] & P[:-1] & both).sum() * DT; A['plantD'] += d[P[1:] & P[:-1] & both].sum()
    devs = np.concatenate(A['devs']); air = np.concatenate(A['air'])
    return dict(slide=100 * A['ank'] / A['lowT'], net=100 * A['ank_net'] / A['netT'], planted=100 * A['plantD'] / A['plantT'],
                toe=100 * A['toe'] / A['lowT'], turn=57.3 * A['turn'] / A['lowT'],
                vis=100 * A['vis'] / A['lowT'], pops_min=A['pops'] / (A['standT'] / 60), dev=100 * devs.mean(),
                dev95=100 * np.percentile(devs, 95), dev6=100 * (devs > 0.06).mean(), air95=100 * np.percentile(air, 95) if len(air) else 0,
                steps_min=A['steps'] / (A['standT'] / 60))

if __name__ == '__main__':
    tr = list(tracks(sys.argv[1]))
    S = [('engine, not held (drawn)', s_engine_none, {}), ('move targets, not held', s_none, {}),
         ('engine, held now (drawn)', s_engine, {}), ('sim: held now', s_current, {}),
         ('air: step 8', s_air, dict(step=0.08)), ('air: step 12', s_air, dict(step=0.12)),
         ('air: step 8, foot turn held', s_air, dict(step=0.08, yawhold=True)),
         ('air: step 8, ahead .3', s_air, dict(step=0.08, ahead=0.3)), ('air: step 8, ahead .5', s_air, dict(step=0.08, ahead=0.5)),
         ('air: step 8, ahead 1', s_air, dict(step=0.08, ahead=1.0)), ('air: step 6, ahead .5', s_air, dict(step=0.06, ahead=0.5)),
         ('air: step 8, ahead .5, hard 20', s_air, dict(step=0.08, ahead=0.5, hard=0.2)),
         ('air: never step', s_air, dict(step=10.0)), ('air: never step, turn held', s_air, dict(step=10.0, yawhold=True)),
         ('oracle: plants at their mean', s_oracle, {})]
    if len(sys.argv) > 2: S = [s for s in S if s[0] in sys.argv[2].split('|')]
    print(f"{'strategy':32} {'slide':>6} {'net':>5} {'plntd':>5} {'toe':>5} {'turn':>5} {'vis%':>5} {'pop/m':>6} {'dev':>5} {'dev95':>5} {'>6cm%':>5} {'air95':>6} {'step/m':>6}")
    for name, fn, o in S:
        r = score(tr, fn, **o)
        print(f"{name:32} {r['slide']:6.2f} {r['net']:5.2f} {r['planted']:5.2f} {r['toe']:5.2f} {r['turn']:5.1f} {r['vis']:5.1f} {r['pops_min']:6.2f} {r['dev']:5.2f} {r['dev95']:5.2f} {r['dev6']:5.1f} {r['air95']:6.1f} {r['steps_min']:6.2f}")
