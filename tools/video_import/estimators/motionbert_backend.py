"""MotionBERT backend (Zhu et al., ICCV 2023; Apache-2.0 code and weights): lifts a whole clip of 2D keypoints to 3D
with a spatio-temporal transformer that looks at 243 frames at once, so the depth of every joint is decided from the
motion around it rather than frame by frame (temporally consistent, no per-frame depth flips). Small (16 M
parameters); a clip takes seconds on the GPU (MPS).

The 2D keypoints are SAM 3D Body's (`prior('sam3d')`: its 2D is very good, also for limbs crossing the body), mapped
to Human3.6M's 17 joints (MotionBERT's layout). MotionBERT has no eyes, ears, heels or toes: those are SAM 3D Body's,
carried along with the nose and the ankles. Its output is scaled to SAM 3D Body's size (meters).

Setup (once; nothing of it in the repo), MODELS = ~/reforce/models (estimators.MODELS):
    MODELS/thirdparty/MotionBERT/lib/model/{DSTformer.py, drop.py}   from huggingface.co/walterzhu/MotionBERT
    MODELS/motionbert/FT_MB_release_MB_ft_h36m.bin                    checkpoint/pose3d/FT_MB_release_MB_ft_h36m/best_epoch.bin
"""
import sys
import numpy as np
from scipy.interpolate import interp1d
from landmarks import J
import estimators as E

NAME = 'motionbert'
CODE = 'thirdparty/MotionBERT'
WEIGHTS = 'motionbert/FT_MB_release_MB_ft_h36m.bin'
CLIP = 243
RATE = 50.0  # Human3.6M's frame rate: the clip is resampled to it for the model and back
# H36M-17: 0 pelvis, 1 rhip, 2 rknee, 3 rankle, 4 lhip, 5 lknee, 6 lankle, 7 spine, 8 thorax, 9 nose, 10 head top,
# 11 lsho, 12 lelb, 13 lwri, 14 rsho, 15 relb, 16 rwri; ours (landmarks.JOINTS) from it:
OURS = {'nose': 9, 'lsho': 11, 'rsho': 14, 'lelb': 12, 'relb': 15, 'lwri': 13, 'rwri': 16, 'lhip': 4, 'rhip': 1,
        'lkne': 5, 'rkne': 2, 'lank': 6, 'rank': 3}


def to_h36m(k):
    """Our 21 joints (..., 21, D) -> H36M-17 (..., 17, D)."""
    g = lambda n: k[..., J[n], :]
    pelvis = (g('lhip') + g('rhip')) / 2
    thorax = (g('lsho') + g('rsho')) / 2
    ears = (g('lear') + g('rear')) / 2
    out = [pelvis, g('rhip'), g('rkne'), g('rank'), g('lhip'), g('lkne'), g('lank'), (pelvis + thorax) / 2, thorax,
           g('nose'), ears + (ears - thorax) * 0.45, g('lsho'), g('lelb'), g('lwri'), g('rsho'), g('relb'), g('rwri')]
    return np.stack(out, -2)


def load_model(log=print):
    import torch
    from functools import partial
    root = E.MODELS
    if not (root / CODE / 'lib/model/DSTformer.py').exists() or not (root / WEIGHTS).exists():
        raise SystemExit(f'motionbert: needs {root / CODE} and {root / WEIGHTS} (see estimators/motionbert_backend.py)')
    if str(root / CODE) not in sys.path: sys.path.insert(0, str(root / CODE))
    from lib.model.DSTformer import DSTformer
    m = DSTformer(dim_in=3, dim_out=3, dim_feat=512, dim_rep=512, depth=5, num_heads=8, mlp_ratio=2,
                  norm_layer=partial(torch.nn.LayerNorm, eps=1e-6), maxlen=CLIP, num_joints=17)
    ck = torch.load(str(root / WEIGHTS), map_location='cpu', weights_only=False)
    sd = {k.replace('module.', '', 1): v for k, v in ck['model_pos'].items()}
    m.load_state_dict(sd, strict=True)
    dev = 'mps' if torch.backends.mps.is_available() else 'cpu'
    return m.to(dev).eval(), dev


def flip_h36m(x):
    """Mirror (x negated, left and right exchanged), as MotionBERT's own test-time flip."""
    y = x.copy()
    y[..., 0] *= -1
    L, R = [4, 5, 6, 11, 12, 13], [1, 2, 3, 14, 15, 16]
    y[..., L + R, :] = y[..., R + L, :]
    return y


def lift(model, dev, x2d):
    """(T, 17, 3) normalized 2D + conf -> (T, 17, 3) root-relative 3D (MotionBERT's units), windows of 243 frames
    overlapping by half, blended; each window also mirrored and averaged (as MotionBERT's evaluation does)."""
    import torch
    T = len(x2d)
    out = np.zeros((T, 17, 3)); wsum = np.zeros(T)
    starts = list(range(0, max(T - CLIP, 0) + 1, CLIP // 2))
    if starts[-1] + CLIP < T: starts.append(T - CLIP)
    for s in starts:
        seg = x2d[s:s + CLIP]
        n = len(seg)
        with torch.no_grad():
            a = model(torch.from_numpy(seg[None]).float().to(dev)).cpu().numpy()[0]
            b = model(torch.from_numpy(flip_h36m(seg)[None]).float().to(dev)).cpu().numpy()[0]
        p = (a + flip_h36m(b)) / 2
        p -= p[:, :1]
        w = np.minimum(np.arange(1, n + 1), np.arange(n, 0, -1)).astype(float)  # triangular: trust the middle
        out[s:s + n] += p * w[:, None, None]; wsum[s:s + n] += w
    return out / wsum[:, None, None]


def run_clip(video, models_dir, start, end, person, flip, log, prior):
    import time
    sam = prior('sam3d')
    t0 = time.time()
    model, dev = load_model(log)
    valid = sam['valid']
    t = sam['t']
    if valid.sum() < 10: raise SystemExit('motionbert: the person is hardly ever found')
    w, h = float(sam['width']), float(sam['height'])
    # 2D: SAM's, in pixels, gaps filled (MotionBERT needs every frame), as H36M, normalized as MotionBERT's
    # crop_scale: the clip's whole extent into -1..1, aspect kept
    from pipeline import bridge
    px = sam['image'].astype(np.float64) * [w, h]
    px, _ = bridge(np.nan_to_num(px), valid, len(px))
    conf = np.where(valid[:, None], np.clip(sam['conf'], 0.3, 1.0), 0.0)
    k2 = np.concatenate([px, conf[..., None]], -1)
    h2 = to_h36m(k2)  # (the made-up joints' confidence: the average of theirs)
    xy = h2[..., :2][valid]
    lo, hi = xy.reshape(-1, 2).min(0), xy.reshape(-1, 2).max(0)
    scale = (hi - lo).max()
    ctr = (lo + hi) / 2
    h2[..., :2] = (h2[..., :2] - ctr) / scale * 2
    # resampled to 50 frames a second for the model, and back
    tr = np.arange(t[0], t[-1] - 1e-6, 1 / RATE)
    hr = interp1d(t, h2, axis=0)(tr).astype(np.float32)
    p3 = lift(model, dev, hr)
    p3 = interp1d(tr, p3, axis=0, bounds_error=False, fill_value=(p3[0], p3[-1]))(t)
    p3 = p3 * np.array([1, -1, -1])  # MotionBERT: x right, y down, z away -> y up, z towards the camera
    # to meters: MotionBERT's limbs scaled to SAM 3D Body's (median over the clip, arms and legs)
    sw = sam['world'].astype(np.float64)
    hs = to_h36m(np.nan_to_num(sw))
    bones = [(11, 12), (12, 13), (14, 15), (15, 16), (4, 5), (5, 6), (1, 2), (2, 3), (11, 14), (4, 1)]
    ls = lambda x: sum(np.median(np.linalg.norm(x[valid, a] - x[valid, b], axis=-1)) for a, b in bones)
    p3 *= ls(hs) / ls(p3)
    world = np.full_like(sw, np.nan)
    for n, i in OURS.items(): world[:, J[n]] = p3[:, i]
    world -= (world[:, J['lhip']] + world[:, J['rhip']])[:, None] / 2
    # eyes, ears from SAM 3D Body (relative to its nose), heels and toes (relative to its ankles)
    for n in ('leye', 'reye', 'lear', 'rear'):
        world[:, J[n]] = world[:, J['nose']] + sw[:, J[n]] - sw[:, J['nose']]
    for n, a in (('lheel', 'lank'), ('ltoe', 'lank'), ('rheel', 'rank'), ('rtoe', 'rank')):
        world[:, J[n]] = world[:, J[a]] + sw[:, J[n]] - sw[:, J[a]]
    world[~valid] = np.nan
    dt = time.time() - t0
    log(f'motionbert: {len(t)} frames lifted in {dt:.1f} s on {dev}')
    out = {k: sam[k] for k in ('image', 'conf', 'valid', 'box', 't', 'fps', 'width', 'height')}
    out.update(world=world.astype(np.float32), estimator=NAME, person=str(person),
               seconds=float(dt + float(sam.get('seconds', 0))))
    return out
