"""Camera check for a dance clip (tools/video_import): does the camera stay put? Shot cuts, pans, zooms and handheld
shake all break what the pipeline assumes (one fixed camera: the person's travel is read from the image, a cut swaps
the view mid-move, a zoom changes the body's size). Per clip a verdict and the reasons:

    ok       a fixed camera (or near enough)
    flag     some camera movement: usable, but check the review (travel / heading may be off)
    reject   a cut, or the camera pans / zooms / shakes too much: the dance is left out of the build
    unknown  too little background to tell (a plain wall filling the frame is fine to treat as fixed)

How: frames at up to 15 a second, 480 pixels wide. Shot cuts: the color histogram (HSV) of a frame against the
previous one, plus the share of background points that can't be followed. Camera motion: corners in the background
(the followed person's box and a margin left out) followed with Lucas-Kanade optical flow to the next frame, and a
similarity transform (shift, scale, rotation) fitted to them with RANSAC, so other people moving in the background
count as outliers; then the transforms chained over the clip.

Measures (relative to the frame width, so the resolution doesn't matter) and thresholds (THRESHOLDS; flag / reject):
    cuts      shot cuts in the phrase                                         -    / 1
    pan       the largest distance the view drifted from where it started     5 %  / 12 %
    zoom      the largest scale change from the start                         6 %  / 15 %
    turn      the largest rotation from the start (degrees)                   2    / 5
    shake     frame-to-frame jitter (RMS of the shift minus its 0.5 s mean)    0.25 % / 0.6 %
A dance whose manifest says "camera": "ok" is built whatever the verdict (checked by eye).
"""
import numpy as np
import cv2

THRESHOLDS = {'cuts': (None, 1), 'pan': (0.05, 0.12), 'zoom': (0.06, 0.15), 'turn': (2.0, 5.0),
              'shake': (0.0025, 0.006)}
VERSION = 3            # of the method: cached results of another version are redone
WIDTH = 480
MAX_FPS = 15.0
CUT_HIST = 0.55        # histogram correlation below this (0..1) ...
CUT_LOST = 0.5         # ... or, below 0.8, more than half the background points lost: a cut, if the followed
CUT_SCALE = 0.12       # person's size changes by more than this across it, or their hips move by more than
MIN_INLIERS = 30       # background points agreeing on one camera motion, at least ...
SPREAD = (0.4, 0.3)    # ... spread over this much of the frame's width and height (else: no reading)
PLAIN = 0.03           # backdrop pixels with texture in at least half the frames below this share: a plain backdrop
CUT_SHIFT = 0.5       # this many torso lengths (else graphics changed: a lyric card, a flash; ignored)


def _hist(img):
    hsv = cv2.cvtColor(img, cv2.COLOR_BGR2HSV)
    h = cv2.calcHist([hsv], [0, 1], None, [30, 32], [0, 180, 0, 256])
    return cv2.normalize(h, h).flatten()


def person_jump(track, t, n=3):
    """How much the followed person's size (torso length in pixels) and place (hips, in torso lengths) change across
    time t: the median of the n frames before against the n after. (scale ratio - 1, shift) or None."""
    if track is None: return None
    tt = track['t']
    i = int(np.searchsorted(tt, t))
    a, b = slice(max(0, i - n - 1), max(0, i - 1)), slice(i, i + n)
    if not (track['valid'][a].all() and track['valid'][b].all()) or i - n - 1 < 0 or i + n > len(tt): return None
    px = track['image'].astype(np.float64) * np.array([track['width'], track['height']])
    torso = (np.linalg.norm(px[:, 5] - px[:, 11], axis=1) + np.linalg.norm(px[:, 6] - px[:, 12], axis=1)) / 2
    hips = (px[:, 11] + px[:, 12]) / 2
    ta, tb = np.median(torso[a]), np.median(torso[b])
    return tb / ta - 1, float(np.linalg.norm(np.median(hips[b], 0) - np.median(hips[a], 0)) / ta)


def check(video, start=0.0, end=None, track=None, log=print):
    """track: the followed person's landmarks (landmarks.py; MediaPipe's): their box is left out of the background,
    and a cut must change their size or place (else it was graphics changing, not the view). Returns a dict: verdict,
    reasons, measures, cut times, frames checked."""
    person_box = (track['t'], track['box']) if track is not None else None
    cap = cv2.VideoCapture(str(video))
    fps = cap.get(cv2.CAP_PROP_FPS) or 30.0
    step = max(1, int(round(fps / MAX_FPS)))
    if start > 0: cap.set(cv2.CAP_PROP_POS_MSEC, start * 1000)
    prev = prev_g = prev_h = None
    prev_t = None
    k = 0
    rows = []  # (t, tx, ty, log scale, rotation, ok)
    cuts, flashes = [], []
    tex_n = tex_d = None
    textured = 0
    pairs = 0
    while True:
        ok, img = cap.read()
        if not ok: break
        t = cap.get(cv2.CAP_PROP_POS_MSEC) / 1000.0
        if end is not None and t > end: break
        k += 1
        if (k - 1) % step: continue
        h0, w0 = img.shape[:2]
        s = WIDTH / w0
        img = cv2.resize(img, (WIDTH, int(round(h0 * s))), interpolation=cv2.INTER_AREA)
        g = cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
        hst = _hist(img)
        if prev is not None:
            pairs += 1
            H, W = g.shape
            mask = np.full(g.shape, 255, np.uint8)
            if person_box is not None:
                bt, bb = person_box
                i = int(np.argmin(np.abs(bt - prev_t)))
                b = bb[i]
                if np.isfinite(b).all():
                    bw, bh = b[2] - b[0], b[3] - b[1]
                    x0, x1 = int((b[0] - 0.15 * bw) * W), int((b[2] + 0.15 * bw) * W)
                    y0, y1 = int((b[1] - 0.2 * bh) * H), int((b[3] + 0.1 * bh) * H)
                    mask[max(0, y0):max(0, y1), max(0, x0):max(0, x1)] = 0
            pts = cv2.goodFeaturesToTrack(prev_g, 300, 0.01, 8, mask=mask)
            # where the background has texture (edges), counted per pixel over the clip
            bl = cv2.GaussianBlur(prev_g, (5, 5), 0)
            mag = cv2.magnitude(cv2.Sobel(bl, cv2.CV_32F, 1, 0), cv2.Sobel(bl, cv2.CV_32F, 0, 1))
            out = mask > 0
            if tex_n is None: tex_n, tex_d = np.zeros(g.shape), np.zeros(g.shape)
            tex_n += (mag > 40) & out; tex_d += out
            corr = float(cv2.compareHist(prev_h, hst, cv2.HISTCMP_CORREL))
            tx = ty = ls = rot = 0.0
            good = False
            lost = 0.0
            if pts is not None and len(pts) >= 20:
                nxt, st, _ = cv2.calcOpticalFlowPyrLK(prev_g, g, pts, None, winSize=(21, 21), maxLevel=3)
                # forward-backward check: a point that doesn't track back to where it started is unreliable
                back, st2, _ = cv2.calcOpticalFlowPyrLK(g, prev_g, nxt, None, winSize=(21, 21), maxLevel=3)
                fb = np.linalg.norm((back - pts).reshape(-1, 2), axis=1)
                st = st.ravel().astype(bool) & st2.ravel().astype(bool) & (fb < 0.7)
                lost = 1 - st.mean()
                if st.sum() >= 12:
                    M, inl = cv2.estimateAffinePartial2D(pts[st], nxt[st], method=cv2.RANSAC,
                                                         ransacReprojThreshold=1.0, maxIters=2000, confidence=0.99)
                    if M is not None and inl is not None and inl.sum() >= MIN_INLIERS and inl.mean() > 0.4:
                        q = pts[st][inl.ravel().astype(bool)].reshape(-1, 2)
                        spread = np.ptp(q[:, 0]) / W, np.ptp(q[:, 1]) / H
                        # the inliers must span the frame (a camera move moves all of it; a lyric or a logo
                        # sliding about is local)
                        if spread[0] > SPREAD[0] and spread[1] > SPREAD[1]:
                            textured += 1
                            sc = float(np.hypot(M[0, 0], M[1, 0]))
                            tx, ty = M[0, 2] / WIDTH, M[1, 2] / WIDTH
                            ls, rot = np.log(sc), float(np.degrees(np.arctan2(M[1, 0], M[0, 0])))
                            good = True
                    else:
                        lost = max(lost, 1 - (inl.mean() if inl is not None else 0))
            if corr < CUT_HIST or (corr < 0.8 and lost > CUT_LOST):
                j = person_jump(track, t)
                if j is None or abs(j[0]) > CUT_SCALE or j[1] > CUT_SHIFT:
                    cuts.append(round(t, 2))
                else:
                    flashes.append(round(t, 2))
                good = False  # a new view (or a full-frame graphic): its "motion" is meaningless
                tx = ty = ls = rot = 0.0
            rows.append((t, tx, ty, ls, rot, good))
        prev, prev_g, prev_h, prev_t = img, g, hst, t
    cap.release()
    if not rows:
        return dict(verdict='unknown', reasons=['no frames'], measures={}, cuts=[], frames=0)
    a = np.array(rows, dtype=np.float64)
    # chained over the clip (restarting at cuts is moot: a cut rejects anyway)
    cx, cy, cs, cr = np.cumsum(a[:, 1]), np.cumsum(a[:, 2]), np.cumsum(a[:, 3]), np.cumsum(a[:, 4])
    pan = float(np.max(np.hypot(cx, cy)))
    zoom = float(np.max(np.abs(np.expm1(cs))))
    turn = float(np.max(np.abs(cr)))
    # shake: frame-to-frame shift minus its running mean over about half a second
    from scipy.ndimage import uniform_filter1d
    n_s = max(3, int(round(0.5 * fps / step)))
    sx = a[:, 1] - uniform_filter1d(a[:, 1], n_s, mode='nearest')
    sy = a[:, 2] - uniform_filter1d(a[:, 2], n_s, mode='nearest')
    shake = float(np.sqrt(np.mean(sx ** 2 + sy ** 2)))
    # a plain backdrop (a green screen keyed to white, a blank wall): the only "background" texture is graphics laid
    # over the video (lyrics, arrows) that come and go; their motion says nothing about the camera
    lasting = float(np.mean((tex_n / np.maximum(tex_d, 1))[tex_d > 0.5 * len(rows)] > 0.5)) if tex_n is not None else 0.0
    plain = lasting < PLAIN
    meas = dict(cuts=len(cuts), flashes=len(flashes), backdrop_texture=round(lasting, 3), pan=round(pan, 4), zoom=round(zoom, 4), turn=round(turn, 2), shake=round(shake, 5),
                textured=round(textured / max(pairs, 1), 2))
    reasons, verdict = [], 'ok'
    for name, (fl, rj) in THRESHOLDS.items():
        if plain and name != 'cuts': continue
        v = meas[name]
        unit = {'cuts': '', 'pan': ' of the frame width', 'zoom': '', 'turn': ' degrees', 'shake': ' of the width a frame'}[name]
        shown = f'{v:.1%}' if name in ('pan', 'zoom', 'shake') else f'{v:g}'
        if rj is not None and v >= rj:
            verdict = 'reject'
            reasons.append(f'{name} {shown}{unit}' + (f' (at {", ".join(f"{c:.1f}" for c in cuts[:4])} s)' if name == 'cuts' else ''))
        elif fl is not None and v >= fl:
            if verdict == 'ok': verdict = 'flag'
            reasons.append(f'some {name}: {shown}{unit}')
    if verdict == 'ok' and plain:
        verdict = 'unknown'
        reasons.append(f'plain backdrop: camera motion unmeasurable (lasting texture {lasting:.1%} of it)')
    elif verdict == 'ok' and meas['textured'] < 0.3:
        verdict = 'unknown'
        reasons.append(f'little background texture ({meas["textured"]:.0%} of frames)')
    log(f'  camera: {verdict}{": " + "; ".join(reasons) if reasons else ""} '
        f'(pan {pan:.1%}, zoom {zoom:.1%}, turn {turn:.1f} deg, shake {shake:.2%}, cuts {len(cuts)})')
    path = [[round(float(x), 4) for x in r] for r in np.stack([a[:, 0], cx, cy, np.expm1(cs), cr, a[:, 5]], 1)]
    return dict(verdict=verdict, reasons=reasons, measures=meas, cuts=cuts, flashes=flashes, frames=len(rows) + 1,
                window=[start, end], version=VERSION, path=path)  # path: t, pan x / y, zoom, turn, measured
