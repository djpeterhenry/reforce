"""sam3d with a temporal filter (no new model): SAM 3D Body's joints per frame (`prior('sam3d')`), each joint's
single-frame glitches (more than GLITCH m from the median of the frames around it) replaced from their neighbors,
then a Savitzky-Golay filter over about a fifth of a second, which keeps the peaks of a fast arm swing better than a
plain blur. A baseline for the temporal models: how much of their gain is just smoothing.
"""
import numpy as np
from scipy.ndimage import median_filter
from scipy.signal import savgol_filter
from landmarks import J

NAME = 'sam3d_smooth'
GLITCH = 0.10  # m
WINDOW = 0.2   # s


def run_clip(video, models_dir, start, end, person, flip, log, prior):
    from pipeline import bridge
    sam = prior('sam3d')
    valid = sam['valid']
    w = np.nan_to_num(sam['world'].astype(np.float64))
    w, _ = bridge(w, valid, len(w))
    fps = float(sam['fps'])
    k = max(3, int(round(0.1 * fps)) | 1)
    med = median_filter(w, size=(k, 1, 1), mode='nearest')
    bad = np.linalg.norm(w - med, axis=-1) > GLITCH
    for j in range(w.shape[1]):
        w[:, j], _ = bridge(w[:, j], ~bad[:, j], k)
    n = max(5, int(round(WINDOW * fps)) | 1)
    if len(w) > n: w = savgol_filter(w, n, 2, axis=0, mode='interp')
    w -= (w[:, J['lhip']] + w[:, J['rhip']])[:, None] / 2
    w[~valid] = np.nan
    log(f'sam3d_smooth: {bad.mean():.1%} joint glitches replaced, Savitzky-Golay over {n} frames')
    out = {k_: sam[k_] for k_ in ('image', 'conf', 'valid', 'box', 't', 'fps', 'width', 'height')}
    out.update(world=w.astype(np.float32), estimator=NAME, person=str(person), seconds=float(sam.get('seconds', 0)))
    return out
