#!/usr/bin/env python3
# Run with tools/aist_import/.venv/bin/python tools/dancer_probe/source_feet.py [CLIPS=150] [win]
"""What a real dancer's foot does on the floor (AIST++): ankle keypoints + the SMPL fit's ankle rotation for the toe.
Where it touches (heel, ball, flat), how still that point is, and how the importer's plants and toe guess compare."""
import sys, random, numpy as np
from pathlib import Path
import os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'aist_import'))
from aistlib import load_keypoints, parse_name, _Safe, LANK, RANK, LHIP, RHIP, LKNE, RKNE
import retarget
from scipy.spatial.transform import Rotation as Rot
from scipy.ndimage import gaussian_filter1d
D = Path.home() / 'reforce/aist/data'
files = sorted((D / 'keypoints3d').glob('*.pkl'))
random.seed(1)
files = [f for f in files if parse_name(f.stem) and parse_name(f.stem)['genre'] != 'BR' and (D / 'motions' / f.name).exists()]
files = random.sample(files, int(sys.argv[1]) if len(sys.argv) > 1 else 150)
WIN = len(sys.argv) > 2
CHAIN = {'L': [0, 1, 4, 7], 'R': [0, 2, 5, 8]}
OFF = {'L': np.array([0.03, -0.06, 0.12]), 'R': np.array([-0.03, -0.06, 0.12])}
acc = dict()
def add(key, t, d):
    a = acc.setdefault(key, [0.0, 0.0]); a[0] += t; a[1] += d
fwd_dots = []; yaw_err = []
for f in files:
    k = load_keypoints(f)
    with open(D / 'motions' / f.name, 'rb') as fh: m = _Safe(fh).load()
    poses = np.asarray(m['smpl_poses']).reshape(-1, 24, 3); sc = float(np.asarray(m['smpl_scaling']).ravel()[0])
    n = min(len(k), len(poses)); k = k[:n]; poses = poses[:n]
    if np.isnan(k).any(): continue
    info = parse_name(f.stem); bf = 60.0 * 60.0 / info['bpm']
    b = retarget.Body(k)
    w = retarget.pins(k, b, bf)  # importer's plant weights (feet: 2, 3)
    hipL, hipR = k[:, LHIP], k[:, RHIP]
    left = hipL - hipR; left[:, 1] = 0; left /= np.linalg.norm(left, axis=1, keepdims=True)
    fwdB = np.cross(left, [0, 1, 0])  # body forward on the floor
    for si, (side, ank, kne) in enumerate((('L', LANK, LKNE), ('R', RANK, RKNE))):
        R = Rot.identity(n)
        for j in CHAIN[side]: R = R * Rot.from_rotvec(poses[:, j])
        toe = k[:, ank] + R.apply(OFF[side]) * sc
        a = gaussian_filter1d(k[:, ank], 1, axis=0); t = gaussian_filter1d(toe, 1, axis=0)
        ha = a[:, 1] - np.percentile(a[:, 1], 5); ht = t[:, 1] - np.percentile(t[:, 1], 5)
        fd = t - a; fd[:, 1] = 0; fd /= np.maximum(np.linalg.norm(fd, axis=1, keepdims=True), 1e-9)
        fwd_dots.append(np.median((fd * fwdB).sum(1)))
        H = 6  # net motion over 0.2 s (jitter cancels), as a speed
        def wspeed(q):
            v = np.zeros(len(q)); v[H:-H] = np.linalg.norm(q[2 * H:, [0, 2]] - q[:-2 * H, [0, 2]], axis=1) / (2 * H / 60); return v[1:]
        va = wspeed(a) if WIN else np.linalg.norm(np.diff(a[:, [0, 2]], axis=0), axis=1) * 60
        vt = wspeed(t) if WIN else np.linalg.norm(np.diff(t[:, [0, 2]], axis=0), axis=1) * 60
        # the foot's heading change (rad/s)
        yaw = np.unwrap(np.arctan2(fd[:, 0], fd[:, 2]))
        if WIN:
            vy = np.zeros(len(yaw)); vy[H:-H] = np.abs(yaw[2 * H:] - yaw[:-2 * H]) / (2 * H / 60); vy = vy[1:]
        else: vy = np.abs(np.diff(yaw)) * 60
        # the importer's toe guess: the knee's bend direction on the floor against the body's forward, as retarget
        kh = retarget.bend_hint(k[:, LHIP if side == 'L' else RHIP], k[:, kne], k[:, ank], np.broadcast_to(np.eye(3), (n, 3, 3)), b.thigh)
        sx = 1 if side == 'L' else -1
        hw = np.linalg.norm(kh, axis=1)
        khf = kh.copy(); khf[:, 1] = 0
        bodyH = np.unwrap(np.arctan2(fwdB[:, 0], fwdB[:, 2]))
        kdir = np.arctan2(khf[:, 0], khf[:, 2])
        rel = np.angle(np.exp(1j * (kdir - bodyH)))
        guess = bodyH + np.clip(rel, -0.6, 0.6) * hw
        guess = gaussian_filter1d(guess, 3)  # (the importer smooths the hints over a few frames)
        smplH = gaussian_filter1d(yaw, 1)
        if WIN:
            def wr(q):
                v = np.zeros(len(q)); v[H:-H] = np.abs(q[2 * H:] - q[:-2 * H]) / (2 * H / 60); return v[1:]
            vg, vb, vs = wr(guess), wr(bodyH), wr(smplH)
        else:
            vg, vb, vs = (np.abs(np.diff(q)) * 60 for q in (guess, bodyH, smplH))
        wp = w[2 + si][1:]
        pm = (wp > 0.5) & (ha[1:] < 1.5)
        add(('yaw', 'planted', 'body heading'), pm.sum() / 60, vb[pm].sum() / 60)
        add(('yaw', 'planted', 'toe guess (body + knee)'), pm.sum() / 60, vg[pm].sum() / 60)
        add(('yaw', 'planted', 'real foot (SMPL)'), pm.sum() / 60, vs[pm].sum() / 60)
        err = np.abs(np.angle(np.exp(1j * (guess - smplH))))[1:]
        add(('yaw', 'planted', 'guess vs real: mean error (deg)'), pm.sum() / 60, err[pm].sum() / 60)
        heel = ha[1:] < 1.5; ball = ht[1:] < 1.5
        cls = np.where(heel & ball, 'flat', np.where(ball, 'ball only', np.where(heel, 'heel only', 'neither')))
        pin = wp > 0.5
        for c in ('flat', 'ball only', 'heel only', 'neither'):
            for p_, lab in ((pin, 'planted (importer)'), (~pin, 'not planted')):
                mk = (cls == c) & p_
                T = mk.sum() / 60
                add((lab, c, 'ankle'), T, (va[mk]).sum() / 60); add((lab, c, 'toe'), T, (vt[mk]).sum() / 60)
                add((lab, c, 'turn'), T, (vy[mk]).sum() / 60)
                # the contact point: flat or heel: the ankle-ish; ball: the toe
                cp = vt if c == 'ball only' else va
                add((lab, c, 'contact'), T, (cp[mk]).sum() / 60)
                # the stillest of the two (a pivot on either)
                add((lab, c, 'stillest'), T, (np.minimum(va, vt)[mk]).sum() / 60)
print(f"{len(files)} clips; toe direction vs body forward: median dot {np.median(fwd_dots):.2f} (sanity: toes forward)")
for lab in ('planted (importer)', 'not planted'):
    tot = sum(acc[(lab, c, 'ankle')][0] for c in ('flat', 'ball only', 'heel only', 'neither'))
    print(f"{lab}: {tot:.0f} s")
    for c in ('flat', 'ball only', 'heel only', 'neither'):
        T = acc[(lab, c, 'ankle')][0]
        if T <= 0: continue
        r = lambda q: acc[(lab, c, q)][1] / T
        print(f"  {c:10} {100*T/tot:5.1f} %  ankle {r('ankle'):6.2f} cm/s  toe {r('toe'):6.2f}  stillest {r('stillest'):6.2f}  foot turning {57.3*r('turn'):6.1f} deg/s")

for key, (t, v) in acc.items():
    if key[0] == 'yaw': print(f"  {key[1]} {key[2]:34} {57.3 * v / t:6.1f} deg{'/s' if 'error' not in key[2] else ''}")
