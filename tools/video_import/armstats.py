"""tools/video_import/run armstats.py EST,EST [ID,ID]: arm extension through the stages, per estimator and dance.
ext = |wrist - shoulder| / (upper arm + forearm) (median bone lengths).
  2D lower bound: SAM 3D Body's 2D keypoints (pixels), arm length = 95th pct of (upper + fore) in 2D over the phrase
  raw   : the estimator's world landmarks (per frame)
  kp    : after pipeline.keypoints + phrase (bones constant, smoothed, 60 fps)
  chan  : the retargeted hand channels |(u, v, w)| (what the engine gets, in arm lengths)
Prints p50 / p90 of ext over the phrase, and 'short' = mean over frames of max(0, ext2d - ext3d) (3D arm more bent
than the image allows) and 'bent%' = share of frames where the 3D arm is > 0.1 shorter than the 2D bound."""
import sys, json
from pathlib import Path
import numpy as np
HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / 'aist_import')]
import landmarks as L, pipeline as pl, viral
import retarget as rt

lib = Path.home() / 'reforce/viral'
man = viral.load_manifest(lib)
ests = sys.argv[1].split(',')
only = sys.argv[2].split(',') if len(sys.argv) > 2 else None
J = L.J


def ext(w, s, e, wr):
    up = np.linalg.norm(w[:, e] - w[:, s], axis=-1); fo = np.linalg.norm(w[:, wr] - w[:, e], axis=-1)
    arm = np.nanmedian(up) + np.nanmedian(fo)
    return np.linalg.norm(w[:, wr] - w[:, s], axis=-1) / arm


rows = []
for d in man['dances']:
    if only and d['id'] not in only: continue
    samp = lib / 'cache' / d['id'] / 'sam3d.npz'
    if not samp.exists(): continue
    sam = L.load(samp)
    rep = None
    for e in ests:
        bj = viral.out_dir(lib, man, e) / 'build.json'
        if bj.exists():
            rep = json.loads(bj.read_text()).get(d['id'])
            if rep and 'phrase_start' in rep: break
    if not rep or 'phrase_start' not in rep: continue
    t0, t1 = rep['phrase_start'], rep['phrase_end']
    m = (sam['t'] >= t0) & (sam['t'] < t1) & sam['valid']
    px = sam['image'] * [sam['width'], sam['height']]
    mirror = d.get('mirror', False)
    out = {}
    for side, (s, e_, wr) in (('L', ('lsho', 'lelb', 'lwri')), ('R', ('rsho', 'relb', 'rwri'))):
        s, e_, wr = J[s], J[e_], J[wr]
        up = np.linalg.norm(px[:, e_] - px[:, s], axis=-1); fo = np.linalg.norm(px[:, wr] - px[:, e_], axis=-1)
        arm2 = np.nanpercentile((up + fo)[m], 95)
        out[side] = np.linalg.norm(px[:, wr] - px[:, s], axis=-1) / arm2
    for e in ests:
        f = lib / 'cache' / d['id'] / f'{e}.npz'
        if not f.exists(): continue
        lm = L.load(f)
        mm = (lm['t'] >= t0) & (lm['t'] < t1) & lm['valid']
        line = [d['id'], e]
        for side, (s, e_, wr) in (('L', ('lsho', 'lelb', 'lwri')), ('R', ('rsho', 'relb', 'rwri'))):
            x = ext(lm['world'], J[s], J[e_], J[wr])
            i = np.searchsorted(sam['t'], lm['t'][mm]).clip(0, len(sam['t']) - 1)
            b2 = out[side][i]
            x3 = x[mm]
            ok = np.isfinite(b2) & np.isfinite(x3)
            short = np.mean(np.maximum(0, b2[ok] - x3[ok]))
            bent = np.mean(b2[ok] - x3[ok] > 0.1)
            line += [np.percentile(x3[ok], 50), np.percentile(x3[ok], 90), np.percentile(b2[ok], 90), short, bent]
        # through the pipeline
        k, st, _ = pl.keypoints(lm, mirror=mirror, root=d.get('root', 'image'), contact=d.get('contact', True),
                                depth_gain=float(d.get('depth_gain', 1.0)), legs=d.get('legs', 'auto'), log=lambda s: None)
        grid = dict(bpm=rep['grid']['bpm'], first=rep['grid']['first'])
        kp, P, _ = pl.phrase(k, st, grid, d.get('cut', {'beat': 0}), int(d.get('beats', 16)), int(d.get('repeats', 1)),
                             float(d.get('beat_scale', 1)), log=lambda s: None)
        k17 = kp[:, :17].astype(np.float64)
        kx = [ext(k17, J['lsho'], J['lelb'], J['lwri']), ext(k17, J['rsho'], J['relb'], J['rwri'])]
        chan, body = rt.retarget(k17, P)
        cr = [np.linalg.norm(chan[:, [rt.CH['handLu'], rt.CH['handLv'], rt.CH['handLw']]], axis=1),
              np.linalg.norm(chan[:, [rt.CH['handRu'], rt.CH['handRv'], rt.CH['handRw']]], axis=1)]
        # raised hands: a wrist above the nose (the toon can't: its straight arm up ends about level with its eyes)
        over = np.mean(np.maximum(k17[:, J['lwri'], 1], k17[:, J['rwri'], 1]) > k17[:, J['nose'], 1])
        # jitter: wrists' mean acceleration (root-relative, m/s^2) in the raw landmarks over the phrase
        wr = lm['world'][:, [J['lwri'], J['rwri']]].astype(float)
        fps = lm['fps']
        acc = np.linalg.norm(np.diff(wr[mm], 2, axis=0), axis=-1) * fps * fps
        zj = np.abs(np.diff(wr[mm][..., 2], 2, axis=0)) * fps * fps
        line += [np.percentile(np.r_[kx[0], kx[1]], 90), np.percentile(np.r_[cr[0], cr[1]], 90), over,
                 np.nanmedian(acc), np.nanmedian(zj)]
        rows.append(line)

print(f"{'dance':11s} {'est':13s} | {'L p50':>5s} {'p90':>5s} {'2Dp90':>5s} {'short':>5s} {'bent':>5s} | "
      f"{'R p50':>5s} {'p90':>5s} {'2Dp90':>5s} {'short':>5s} {'bent':>5s} | {'kp90':>5s} {'ch90':>5s} {'over':>5s} {'acc':>6s} {'zacc':>6s}")
for r in rows:
    print(f'{r[0]:11s} {r[1]:13s} | ' + ' '.join(f'{v:5.2f}' for v in r[2:7]) + ' | '
          + ' '.join(f'{v:5.2f}' for v in r[7:12]) + ' | ' + ' '.join(f'{v:5.2f}' for v in r[12:15])
          + ' ' + ' '.join(f'{v:6.1f}' for v in r[15:]))
