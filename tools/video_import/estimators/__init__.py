"""Pose estimator backends (tools/video_import). Each turns video frames into per-frame candidate bodies in the
common joint layout (landmarks.JOINTS); `run` does the rest the same way for every backend: picks and follows one
person, and returns the common landmark format (landmarks.py).

A backend is a module here with either (per frame)
    NAME = 'mediapipe'
    class Backend:
        def __init__(self, models_dir, max_people): ...
        def frame(self, rgb, t_ms) -> list[Candidate]   # every body found in this frame
        def close(self): ...
or (a whole clip at once: models that track a person through the clip or look at many frames together, and backends
built on another backend's track)
    def run_clip(video, models_dir, start, end, person, flip, log, prior) -> landmark dict (as `run` returns)
where prior(name) gives another estimator's landmarks for the same clip (cached), e.g. MediaPipe's track of the
person for a backend that needs a box per frame; and an entry in BACKENDS. Candidate fields: world (21, 3) meters, origin between the hips, x right / y up / z towards
the camera; image (21, 2) 0..1; conf (21,) 0..1 (visible and inside the frame).

To add one (SAM 3D Body, Apple Vision, ...): write the module, map its joints to landmarks.JOINTS (heels / toes may be
estimated from the ankle and knee if the model has none, with low conf), register it, and rebuild the library with
`viral.py build --estimator NAME`. Landmarks are cached per estimator, so backends can be compared side by side.
"""
from dataclasses import dataclass
from pathlib import Path
import os, time
import numpy as np
import cv2
from landmarks import NJ, J, CORE

BACKENDS = {'mediapipe': 'estimators.mediapipe_backend',
            'sam3d': 'estimators.sam3d_backend',           # SAM 3D Body, per frame, in MediaPipe's person boxes
            'sam3d_smooth': 'estimators.sam3d_smooth',     # sam3d with a temporal filter on its bones (no new model)
            'motionbert': 'estimators.motionbert_backend'}  # MotionBERT 243-frame lifting of sam3d's 2D keypoints
# Large model weights and third-party model code: outside the repo and outside the library (shared by libraries)
MODELS = Path(os.environ.get('VIDEO_IMPORT_MODELS', Path.home() / 'reforce' / 'models'))


@dataclass
class Candidate:
    world: np.ndarray
    image: np.ndarray
    conf: np.ndarray

    def box(self):
        ok = self.conf > 0.3
        p = self.image[ok] if ok.sum() >= 4 else self.image
        return np.array([p[:, 0].min(), p[:, 1].min(), p[:, 0].max(), p[:, 1].max()])

    def hips(self):
        return (self.image[J['lhip']] + self.image[J['rhip']]) / 2

    def height(self):
        b = self.box()
        return max(b[3] - b[1], 1e-3)


def get(name, models_dir, max_people=3):
    import importlib
    if name not in BACKENDS: raise SystemExit(f'unknown estimator {name}; have {", ".join(BACKENDS)}')
    return importlib.import_module(BACKENDS[name]).Backend(models_dir, max_people)


def read_frames(video, start=0.0, end=None, max_side=1280, flip=False):
    """(t seconds, RGB frame) from start to end; frames scaled so the long side is at most max_side."""
    cap = cv2.VideoCapture(str(video))
    if not cap.isOpened(): raise SystemExit(f"can't read {video}")
    fps = cap.get(cv2.CAP_PROP_FPS) or 30.0
    if start > 0: cap.set(cv2.CAP_PROP_POS_MSEC, start * 1000)
    i0 = None
    while True:
        ok, img = cap.read()
        if not ok: break
        t = cap.get(cv2.CAP_PROP_POS_MSEC) / 1000.0
        if i0 is None: i0 = t
        if end is not None and t > end: break
        h, w = img.shape[:2]
        s = max_side / max(h, w)
        if s < 1: img = cv2.resize(img, (int(w * s), int(h * s)), interpolation=cv2.INTER_AREA)
        if flip: img = img[:, ::-1]
        yield t, fps, cv2.cvtColor(np.ascontiguousarray(img), cv2.COLOR_BGR2RGB)


def pick_first(cands, person):
    """The person to follow among the first frame's bodies: 'auto' = biggest and most central, an integer = the k-th
    from the left."""
    if isinstance(person, int) or (isinstance(person, str) and person.isdigit()):
        order = sorted(cands, key=lambda c: c.hips()[0])
        k = int(person)
        return order[k] if k < len(order) else None
    return max(cands, key=lambda c: c.height() ** 2 * (1.2 - abs(c.hips()[0] - 0.5)) * (c.conf[CORE].mean() + 0.1))


def run(backend_name, video, models_dir, start=0.0, end=None, person='auto', flip=False, log=print, prior=None):
    """Video -> common landmark dict (landmarks.py), following one person. prior(name): another estimator's landmarks
    of the same clip (whole-clip backends built on another's track); default: run it here, uncached."""
    import importlib
    if backend_name not in BACKENDS: raise SystemExit(f'unknown estimator {backend_name}; have {", ".join(BACKENDS)}')
    mod = importlib.import_module(BACKENDS[backend_name])
    if hasattr(mod, 'run_clip'):
        if prior is None:
            prior = lambda name: run(name, video, models_dir, start, end, person, flip, log)
        t0 = time.time()
        out = mod.run_clip(video, models_dir, start, end, person, flip, log, prior)
        out.setdefault('seconds', time.time() - t0)
        return out
    multi = not (isinstance(person, str) and person == 'single')
    be = get(backend_name, models_dir, max_people=4 if multi else 1)
    world, image, conf, valid, box, ts = [], [], [], [], [], []
    cur = None          # the followed person's last candidate
    lost = 0.0          # seconds since we last saw them
    fps = 30.0; w = h = 0
    t0 = time.time()
    try:
        for t, fps, rgb in read_frames(video, start, end, flip=flip):
            h, w = rgb.shape[:2]
            cands = [c for c in be.frame(rgb, int(round(t * 1000))) if c.conf[CORE].mean() > 0.3]
            pick = None
            if cands:
                if cur is None:
                    pick = pick_first(cands, 'auto' if person == 'single' else person)
                else:
                    # the nearest by hip position (in the person's heights), of a similar size
                    def d(c):
                        return np.linalg.norm(c.hips() - cur.hips()) / cur.height()
                    near = min(cands, key=d)
                    ratio = near.height() / cur.height()
                    limit = 0.5 + lost * 1.0  # lost for a while: they may have moved further
                    if d(near) < limit and 0.6 < ratio < 1.6: pick = near
                    elif lost > 0.4:  # gone a while (a cut, kneeling, a zoom): pick afresh
                        if person in ('auto', 'single'):
                            pick = pick_first(cands, 'auto')
                        elif d(near) < 1.5:  # one of several: whoever is nearest where they were (not "k-th")
                            pick = near
            if pick is not None:
                cur, lost = pick, 0.0
                world.append(pick.world); image.append(pick.image); conf.append(pick.conf)
                valid.append(True); box.append(pick.box())
            else:
                lost += 1.0 / fps
                world.append(np.full((NJ, 3), np.nan)); image.append(np.full((NJ, 2), np.nan))
                conf.append(np.zeros(NJ)); valid.append(False); box.append(np.full(4, np.nan))
            ts.append(t)
    finally:
        be.close()
    n = len(ts)
    dt = time.time() - t0
    log(f'{backend_name}: {n} frames {w}x{h} in {dt:.1f} s ({n / max(dt, 1e-9):.0f} fps), '
        f'person found in {100 * np.mean(valid) if n else 0:.0f} %')
    return dict(world=np.asarray(world, np.float32), image=np.asarray(image, np.float32),
                conf=np.asarray(conf, np.float32), valid=np.asarray(valid, bool), box=np.asarray(box, np.float32),
                t=np.asarray(ts, np.float64), fps=fps, width=w, height=h, estimator=backend_name,
                person=str(person), seconds=dt)
