"""Landmarks -> beat-aligned AIST++-style keypoints -> a reforce move (tools/video_import).

The steps, each a function (viral.py runs them per dance from the manifest's settings):
  keypoints()     common landmarks (landmarks.py) -> COCO-17 + heels / toes, cm, y up, 60 fps, with travel; gaps,
                  out-of-frame joints and foot contact handled
  beat_grid()     the beat times: from the clip's own audio (librosa), or the manifest's bpm / first beat
  phrase()        the phrase cut from the beat grid (bar 1 = the cut beat), warped onto an even grid, and its repeats
                  averaged into one cleaner performance
  make_move()     tools/aist_import's retarget and loop building -> one move (RFMOVES2 samples)
"""
import subprocess, tempfile
from pathlib import Path
import sys
import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.interpolate import CubicSpline

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / 'aist_import')]
from landmarks import J, NJ, CORE, mirror_world  # noqa: E402

FPS = 60.0
LSHO, RSHO, LHIP, RHIP, LANK, RANK = J['lsho'], J['rsho'], J['lhip'], J['rhip'], J['lank'], J['rank']
FOOT = {'L': [J['lank'], J['lheel'], J['ltoe']], 'R': [J['rank'], J['rheel'], J['rtoe']]}
# bones from the hips outwards (parent, child), made constant length in this order
CHAIN = [(LHIP, J['lkne']), (J['lkne'], LANK), (LANK, J['lheel']), (LANK, J['ltoe']),
         (RHIP, J['rkne']), (J['rkne'], RANK), (RANK, J['rheel']), (RANK, J['rtoe']),
         (LHIP, LSHO), (RHIP, RSHO), (LSHO, J['lelb']), (J['lelb'], J['lwri']), (RSHO, J['relb']), (J['relb'], J['rwri'])]
HEAD = [J['nose'], J['leye'], J['reye'], J['lear'], J['rear']]


def descendants(j):
    out = []
    for p, c in CHAIN:
        if p == j: out += [c] + descendants(c)
    return out


def runs(mask):
    """(start, end) of each run of True."""
    m = np.r_[False, mask, False].astype(int)
    d = np.diff(m)
    return list(zip(np.nonzero(d == 1)[0], np.nonzero(d == -1)[0]))


def bridge(x, good, max_gap):
    """x (N, ...) where good is False: a straight line between the good frames around, for gaps up to max_gap frames
    (and at the ends: held). Longer gaps keep what they had. Returns (x, bridged mask)."""
    x = x.copy()
    n = len(x)
    done = np.zeros(n, bool)
    idx = np.nonzero(good)[0]
    if len(idx) == 0: return x, done
    for a, b in runs(~good):
        if b - a > max_gap and 0 < a and b < n: continue
        lo, hi = a - 1, b
        for i in range(a, b):
            if lo < 0: x[i] = x[hi]
            elif hi >= n: x[i] = x[lo]
            else:
                f = (i - lo) / (hi - lo)
                x[i] = x[lo] * (1 - f) + x[hi] * f
            done[i] = True
    return x, done


def rot_between(a, b):
    v = np.cross(a, b); c = float(np.dot(a, b))
    if np.linalg.norm(v) < 1e-9: return np.eye(3)
    vx = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
    return np.eye(3) + vx + vx @ vx / (1 + c)


def keypoints(lm, mirror=False, root='image', fov=60.0, smooth=1.0, contact=True, depth_gain=1.0, legs='auto', log=print):
    """Common landmarks -> (keypoints (M, 21, 3) cm at 60 fps, source times (M,), report dict)."""
    w = lm['world'].astype(np.float64)
    im = lm['image'].astype(np.float64)
    conf = lm['conf'].astype(np.float64)
    valid = lm['valid'] & np.isfinite(w).all(axis=(1, 2))
    fps, width, height = lm['fps'], lm['width'], lm['height']
    n = len(w)
    rep = {'frames': n, 'found': float(valid.mean())}
    if valid.sum() < 10: raise SystemExit('the person is hardly ever found')
    if mirror:
        w = mirror_world(w)
        im = im.copy(); im[..., 0] = 1 - im[..., 0]
        from landmarks import LR
        for a, b in LR:
            im[:, [a, b]] = im[:, [b, a]]; conf[:, [a, b]] = conf[:, [b, a]]
    # 1. whole frames without the person: bridged (up to 0.6 s), body and image position alike
    gap = int(0.6 * fps)
    w, _ = bridge(np.nan_to_num(w), valid, gap)
    im, _ = bridge(np.nan_to_num(im), valid, gap)
    conf = np.where(valid[:, None], conf, 0.0)
    # 2. joints the backend wasn't sure of (hidden, out of frame): bridged where short, relative to the hips
    weak = conf < 0.35
    rep['weak_joints'] = float(weak[valid].mean())
    for j in range(NJ):
        if j in CORE: continue
        w[:, j], _ = bridge(w[:, j], ~weak[:, j] | ~valid, gap)
    # out of frame for long stretches (a cropped head or feet): those joints are guesses all along
    rep['out_of_frame'] = {name: float(np.mean(conf[valid][:, J[name]] < 0.2)) for name in ('nose', 'lank', 'rank', 'lwri', 'rwri')}
    # 3. visibility-weighted smoothing: sure joints keep their detail, unsure ones lean on their neighbours in time
    if smooth > 0:
        c = np.clip(conf, 0.05, 1)[..., None]
        w = gaussian_filter1d(w * c, smooth, axis=0, mode='nearest') / gaussian_filter1d(c, smooth, axis=0, mode='nearest')
    # 4. gravity: the median spine to vertical (a tilted camera)
    spine = (w[:, LSHO] + w[:, RSHO]) / 2 - (w[:, LHIP] + w[:, RHIP]) / 2
    up = np.median(spine / np.linalg.norm(spine, axis=1, keepdims=True), axis=0)
    R = rot_between(up / np.linalg.norm(up), np.array([0.0, 1.0, 0.0]))
    w = w @ R.T
    # 4b. depth: a monocular tracker squashes reaching towards / away from the camera; depth_gain > 1 stretches it
    #     back (about the hips; the bone lengths below then restore the limbs' lengths, so a reach turns forward)
    if depth_gain != 1.0:
        hm = (w[:, LHIP] + w[:, RHIP]) / 2
        w[..., 2] = hm[:, None, 2] + (w[..., 2] - hm[:, None, 2]) * depth_gain
    # 5. bones constant (median lengths), hips outwards
    hipMid = (w[:, LHIP] + w[:, RHIP]) / 2
    hw = np.median(np.linalg.norm(w[:, LHIP] - w[:, RHIP], axis=1)) / 2
    d = w[:, LHIP] - w[:, RHIP]; d /= np.linalg.norm(d, axis=1, keepdims=True)
    w[:, LHIP], w[:, RHIP] = hipMid + d * hw, hipMid - d * hw
    shoMid0 = (w[:, LSHO] + w[:, RSHO]) / 2
    wob = []
    for a, b in CHAIN:
        v = w[:, b] - w[:, a]
        ln = np.linalg.norm(v, axis=1, keepdims=True)
        L = np.median(ln[valid])
        wob.append(float(np.std(ln[valid]) / L))
        new = w[:, a] + v / np.maximum(ln, 1e-9) * L
        delta = new - w[:, b]
        w[:, b] = new
        for c_ in descendants(b): w[:, c_] += delta
    w[:, HEAD] += ((w[:, LSHO] + w[:, RSHO]) / 2 - shoMid0)[:, None, :]
    rep['bone_wobble'] = float(np.mean(wob))
    # 5b. legs out of frame most of the time (upper-body clips): the tracker's legs are guesses, often folded; then
    #     the legs just stand under the hips (knees a little soft), so the upper body carries the dance
    feet_seen0 = float(np.mean(conf[valid][:, [LANK, RANK]].min(1) > 0.3))
    if legs == 'stand' or (legs == 'auto' and feet_seen0 < 0.3):
        log(f'  legs standing (feet seen {feet_seen0:.0%} of the time)')
        rep['legs'] = 'stand'
        for side, (hip, kne, ank, heel, toe) in (('L', (LHIP, J['lkne'], LANK, J['lheel'], J['ltoe'])),
                                                 ('R', (RHIP, J['rkne'], RANK, J['rheel'], J['rtoe']))):
            thigh = np.median(np.linalg.norm(w[:, hip] - w[:, kne], axis=1))
            shin = np.median(np.linalg.norm(w[:, kne] - w[:, ank], axis=1))
            down = np.array([0.0, -1.0, 0.0])
            w[:, kne] = w[:, hip] + down * thigh * 0.995 + np.array([0, 0, 0.03])
            w[:, ank] = w[:, kne] + down * shin * 0.995 - np.array([0, 0, 0.03])
            w[:, heel] = w[:, ank] + np.array([0, -0.05, -0.04])
            w[:, toe] = w[:, ank] + np.array([0, -0.06, 0.14])
    else:
        rep['legs'] = 'tracked'
    # 6. travel: hips' pixel position and the body's pixel size through a pinhole camera; needs the hips and feet
    #    in frame, else dancing on the spot
    hips_seen = float(np.mean(conf[valid][:, [LHIP, RHIP]].min(1) > 0.3))
    feet_seen = float(np.mean(conf[valid][:, [LANK, RANK]].min(1) > 0.3))
    if root == 'image' and (hips_seen < 0.8 or feet_seen < 0.6):
        log(f'  travel off: hips seen {hips_seen:.0%}, feet {feet_seen:.0%} of the time')
        root = 'none'
    rep['root'] = root
    if root == 'image':
        f = 0.5 * height / np.tan(np.radians(fov) / 2)
        px = im * np.array([width, height])

        def size(p):
            return (np.linalg.norm((p[:, LSHO] + p[:, RSHO]) / 2 - (p[:, LANK] + p[:, RANK]) / 2, axis=1)
                    + np.linalg.norm(p[:, LSHO] - p[:, RSHO], axis=1))
        s_m = np.median(size(w))
        Z = gaussian_filter1d(f * s_m / np.maximum(size(px), 1), 0.5 * fps, mode='nearest')
        hp = (px[:, LHIP] + px[:, RHIP]) / 2
        X = (hp[:, 0] - width / 2) / f * Z
        Y = -(hp[:, 1] - height / 2) / f * Z
        rootPos = gaussian_filter1d(np.stack([X, Y, -Z], -1) @ R.T, 1.5, axis=0, mode='nearest')
        w = w + (rootPos - rootPos.mean(0))[:, None, :]
    else:
        low = np.min(w[:, FOOT['L'] + FOOT['R'], 1], axis=1)
        w[:, :, 1] -= gaussian_filter1d(low, 2, mode='nearest')[:, None]
    # 7. 60 fps (cubic), cm
    t = lm['t'] - lm['t'][0]
    t2 = np.arange(0, t[-1] + 1e-9, 1 / FPS)
    k = CubicSpline(t, w, axis=0)(t2) * 100.0
    src_t = t2 + lm['t'][0]
    # 8. feet planted: where a foot is down and hardly moving, it stays put (no skating)
    if contact:
        k, rep['contact'] = plant_feet(k)
    return k, src_t, rep


def plant_feet(k, near=4.0, slow=35.0, min_frames=6):
    """Foot contact from heel and toe: a foot within `near` cm of the floor and slower than `slow` cm/s is down; while
    down its ankle, heel and toe keep the place it landed (blended in and out over a few frames), sole on the floor."""
    k = k.copy()
    share = {}
    floor = np.percentile(np.min(k[:, FOOT['L'] + FOOT['R'], 1], axis=1), 5)
    for side, js in FOOT.items():
        low = np.min(k[:, js[1:], 1], axis=1)  # heel or toe, whichever is lower
        ctr = k[:, js].mean(1)
        sp = np.linalg.norm(np.gradient(gaussian_filter1d(ctr[:, [0, 2]], 2, axis=0), axis=0), axis=1) * FPS
        down = (low - floor < near) & (sp < slow)
        off = np.zeros((len(k), 3)); wgt = np.zeros(len(k))
        for a, b in runs(down):
            if b - a < min_frames: continue
            m = (a + b) // 2
            target = ctr[m, [0, 2]]
            off[a:b, [0, 2]] = target - ctr[a:b, [0, 2]]
            off[a:b, 1] = floor - low[a:b]
            ramp = np.ones(b - a)
            r = min(4, (b - a) // 2)
            ramp[:r] = np.linspace(0.25, 1, r); ramp[-r:] = np.linspace(1, 0.25, r)
            wgt[a:b] = ramp
        off = gaussian_filter1d(off * wgt[:, None], 1.5, axis=0)
        for j in js: k[:, j] += off
        share[side] = float(down.mean())
    return k, share


# --- beats ------------------------------------------------------------------------------------------------------

def audio_beats(video, bpm_hint=None, window=None, log=print):
    """Beat times (s) of the clip's own audio (only the window (start, end) seconds, a little either side, if given:
    tutorials change music and tempo), or None (no audio). librosa's beat tracker with a tempo prior, then a steady
    grid fitted to its beats, outliers dropped."""
    import librosa
    off = 0.0
    cut = []
    if window:
        off = max(0.0, window[0] - 3)
        cut = ['-ss', f'{off:.3f}'] + (['-to', f'{window[1] + 3:.3f}'] if window[1] else [])
    with tempfile.TemporaryDirectory() as td:
        wav = Path(td) / 'a.wav'
        r = subprocess.run(['ffmpeg', '-v', 'error'] + cut + ['-i', str(video), '-vn', '-ac', '1', '-ar', '22050',
                            str(wav)], capture_output=True)
        if r.returncode != 0 or not wav.exists() or wav.stat().st_size < 10000: return None
        y, sr = librosa.load(str(wav), sr=22050)
    if np.sqrt(np.mean(y ** 2)) < 1e-3: return None
    onset = librosa.onset.onset_strength(y=y, sr=sr)
    kw = dict(start_bpm=bpm_hint) if bpm_hint else {}
    tempo, beats = librosa.beat.beat_track(onset_envelope=onset, sr=sr, units='time', tightness=200, **kw)
    tempo = float(np.atleast_1d(tempo)[0])
    beats = np.asarray(beats) + off
    if len(beats) < 8: return None
    # a steady grid fitted to the tracked beats (songs are steady; the tracker wobbles): least squares beat n -> time,
    # twice, the second time without the beats more than 50 ms off the first fit
    ibi = np.median(np.diff(beats))
    idx = np.round((beats - beats[0]) / ibi)
    keep = np.ones(len(beats), bool)
    for _ in range(2):
        A = np.stack([idx[keep], np.ones(keep.sum())], 1)
        period, t0 = np.linalg.lstsq(A, beats[keep], rcond=None)[0]
        resid = beats - (idx * period + t0)
        keep = np.abs(resid) < 0.05
        if keep.sum() < 8: break
    resid = resid[np.abs(resid) < 0.05] if (np.abs(resid) < 0.05).sum() >= 8 else resid
    log(f'  beats on the grid (within 50 ms): {np.mean(keep):.0%}')
    log(f'  audio: {60 / period:.2f} BPM (librosa {tempo:.1f}), {len(beats)} beats, '
        f'fit residual {1000 * np.std(resid):.0f} ms')
    return dict(bpm=60 / period, t0=t0, period=period, beats=beats, resid=float(np.std(resid)))


def beat_grid(video, beat, window=None, log=print):
    """The beat grid for a dance: {'bpm', 'first'} where `first` is a beat time (bar lines are chosen by the cut).
    beat: the manifest's settings: mode 'audio' (default: the clip's own audio, bpm as a hint and fallback) or
    'manual' (bpm and first_beat as given); `nudge` seconds added in either case."""
    mode = beat.get('mode', 'audio')
    g = None
    if mode == 'audio':
        a = audio_beats(video, beat.get('bpm'), window, log)
        if a is not None:
            bpm = a['bpm']
            hint = beat.get('bpm')
            if hint:  # librosa's octave errors: take the octave nearest the hint
                while bpm > hint * 1.4: bpm /= 2
                while bpm < hint / 1.4: bpm *= 2
                if abs(bpm - hint) / hint > 0.06:
                    log(f'  audio tempo {bpm:.1f} far from the manifest {hint}: using the manifest')
                    a = None
            if a is not None:
                period = 60 / bpm
                g = dict(bpm=bpm, first=a['t0'] % period, source='audio')
    if g is None:
        if not beat.get('bpm'): raise SystemExit('no beat grid: no usable audio and no bpm in the manifest')
        g = dict(bpm=float(beat['bpm']), first=float(beat.get('first_beat', 0.0)), source='manual')
    g['first'] += float(beat.get('nudge', 0.0))
    return g


# --- phrase -----------------------------------------------------------------------------------------------------

def yaw_of(k):
    d = k[:, LHIP] - k[:, RHIP]
    return np.arctan2(-d[:, 2], d[:, 0])  # 0 when the hips face the camera


def phrase(k, src_t, grid, cut, beats, repeats=1, beat_scale=1.0, log=print):
    """The dance from the cut on, `beats` beats (reforce's) times `repeats`, warped onto an even beat grid at the
    song's tempo (times beat_scale) and, with repeats, averaged into one. Returns (keypoints at 60 fps with exactly
    beats * P frames, P frames per beat, report)."""
    period = 60 / grid['bpm'] / beat_scale            # seconds per (reforce) beat in the video
    # the cut: a time snapped to the grid (or a beat number from the first beat)
    if 'time' in cut:
        n0 = round((cut['time'] - grid['first']) / period)
    else:
        n0 = int(cut.get('beat', 0))
    start = grid['first'] + n0 * period
    P = FPS * 60 / (grid['bpm'] * beat_scale)          # 60 fps frames per beat of the output
    nout = int(round((beats + 1) * P))  # one beat past the end: where the dance goes on (the loop's seam blends it)
    reps = []
    for r in range(repeats):
        ts = start + (r * beats + np.arange(nout) / P) * period
        if r == 0 and ts[-1] > src_t[-1] + 0.05 and ts[-int(P)] <= src_t[-1]:
            log('  the clip ends right after the phrase: the extra beat is held')
        elif ts[-int(P) - 1] > src_t[-1] + 0.05 or ts[0] < src_t[0] - 0.05:
            if r == 0: raise SystemExit(f'the clip ends before the phrase: {ts[0]:.2f}-{ts[-1]:.2f} s of '
                                        f'{src_t[0]:.2f}-{src_t[-1]:.2f}')
            log(f'  only {r} of {repeats} repeats in the clip'); break
        reps.append(CubicSpline(src_t, k, axis=0)(np.clip(ts, src_t[0], src_t[-1])))
    rep = {'start': float(start), 'end': float(start + len(reps) * beats * period), 'repeats': len(reps)}
    if len(reps) > 1:
        base = reps[0]
        y0 = np.median(yaw_of(base[: int(P)]))
        aligned = [base]
        for x in reps[1:]:
            # same facing and spot at the start as the first, then the best shift within a quarter beat (the hands)
            a = y0 - np.median(yaw_of(x[: int(P)]))
            c, s = np.cos(a), np.sin(a)
            Ry = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
            hip0 = (x[:int(P), LHIP] + x[:int(P), RHIP]).mean(0) / 2
            hipb = (base[:int(P), LHIP] + base[:int(P), RHIP]).mean(0) / 2
            x = (x - hip0) @ Ry.T + hipb
            best = (1e18, 0)
            for sh in range(-int(P / 4), int(P / 4) + 1):
                e = np.mean((np.roll(x, sh, axis=0)[:, [J['lwri'], J['rwri']]] - base[:, [J['lwri'], J['rwri']]]) ** 2)
                if e < best[0]: best = (e, sh)
            aligned.append(np.roll(x, best[1], axis=0))
        stack = np.stack(aligned)
        spread = float(np.mean(np.linalg.norm(stack - stack.mean(0), axis=3)))
        rep['repeat_spread_cm'] = spread
        log(f'  {len(reps)} repeats averaged: they differ by {spread:.1f} cm on average')
        out = stack.mean(0)
        # the average is softer than any one take; restore bone lengths happen in retarget (lengths are measured)
    else:
        out = reps[0]
    return out, P, rep


# --- move -------------------------------------------------------------------------------------------------------

def make_move(k, P, beats, mid, label, kind=2, genre='VI', bpm=120, untwist=True, facing='front', log=print):
    """Keypoints (beats * P frames, 21 joints, cm) -> a move dict for build_moves.write, and a report."""
    import retarget as rt
    import build_moves as bm
    k17 = k[:, :17].astype(np.float64)
    rt.calibrate_head([k17])
    hand = rt.check_handedness(k17)
    chan, body = rt.retarget(k17, P)
    # MediaPipe's depth for the hips vs the shoulders is biased by the camera: every clip came out with the chest
    # turned 20-30 degrees against the hips (mirrored clips the other way), the head ~10. A dancer's twist averages
    # out over a phrase, so the median twist is taken off (untwist=False keeps it).
    if untwist:
        for c in ('chestYaw', 'headYaw'):
            chan[:, rt.CH[c]] -= np.median(chan[:, rt.CH[c]])
    # facing: MediaPipe's hip depth makes the tracked heading wander (a dancer facing the camera throughout came out
    # turning 50 degrees); most of these dances face the audience, so by default the heading is held (`facing:
    # "front"`) and only the hips' own twist (hipYaw) is kept. "track" keeps the tracked heading (turning dances).
    if facing == 'front':
        chan[:, rt.CH['bodyYaw']] = 0.0
    loop = bm.make_loop(chan, P, 0, beats)
    if loop is None: raise SystemExit('no loop: a joint ends turned the other way round')
    s, turns, err, motion = loop
    jumps = int(bm.jumps(s).sum())
    r = bm.repair(s)
    repaired = r is not None
    if r is None: r = s
    ok = bool(bm.usable(r))
    why = []
    if r[:, rt.CH['hipY']].min() < -0.45: why.append(f"hips low ({r[:, rt.CH['hipY']].min():.2f} leg)")
    big = np.abs(r[:, [rt.CH[c] for c in ('chestPitch', 'chestRoll', 'hipPitch', 'hipRoll')]]).max(0)
    if big.max() > 1.2: why.append('lean ' + ', '.join(f'{c} {v:.2f}' for c, v in
                                                     zip(('chestPitch', 'chestRoll', 'hipPitch', 'hipRoll'), big) if v > 1.2))
    if bm.jumps(r).any(): why.append(f'{int(bm.jumps(r).sum())} jumps left')
    rep = dict(handedness=round(hand, 1), closure=round(err, 2), motion=round(motion, 2), jumps=jumps,
               repaired=repaired, usable=ok, why=why, turns=turns)
    m = dict(samples=r, turns=turns, kind=kind, label=label, b0=0, beats=beats, stem=mid,
             info=dict(genre=genre, bpm=int(round(bpm))))
    return m, rep
