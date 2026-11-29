"""The common landmark format every pose estimator backend writes (tools/video_import).

A backend (estimators/) turns a video into this; everything after it (to_keypoints.py, build, the library) reads only
this, so a better estimator later (SAM 3D Body, Apple Vision, ...) is one new backend and a rebuild.

Landmarks .npz:
  joints     JOINTS below (21): COCO-17 in COCO order (so [:17] is AIST++'s layout), then heels and toes
  world      (N, 21, 3) float32  meters, origin between the hips, camera-aligned axes: x to the image's right,
                                 y up, z towards the camera (right-handed; the person's left stays their left)
  image      (N, 21, 2) float32  position in the frame, 0..1 (x right, y down); may lie outside 0..1 (out of frame)
  conf       (N, 21)    float32  0..1 how sure the backend is the joint is where it says (visible and in frame)
  valid      (N,)       bool     a body (the followed person) was found in this frame
  box        (N, 4)     float32  the person's box in the frame (x0, y0, x1, y1, 0..1)
  t          (N,)       float64  seconds into the source video
  fps, width, height, estimator (str), person (str: how the person was picked)
"""
import numpy as np

JOINTS = ['nose', 'leye', 'reye', 'lear', 'rear', 'lsho', 'rsho', 'lelb', 'relb', 'lwri', 'rwri',
          'lhip', 'rhip', 'lkne', 'rkne', 'lank', 'rank', 'lheel', 'rheel', 'ltoe', 'rtoe']
J = {n: i for i, n in enumerate(JOINTS)}
NJ = len(JOINTS)
# left / right pairs (for mirroring)
LR = [(J['leye'], J['reye']), (J['lear'], J['rear']), (J['lsho'], J['rsho']), (J['lelb'], J['relb']),
      (J['lwri'], J['rwri']), (J['lhip'], J['rhip']), (J['lkne'], J['rkne']), (J['lank'], J['rank']),
      (J['lheel'], J['rheel']), (J['ltoe'], J['rtoe'])]
# joints that must be seen for a frame to count (shoulders and hips: the body's frame)
CORE = [J['lsho'], J['rsho'], J['lhip'], J['rhip']]


def save(path, **d):
    for k in ('world', 'image', 'conf', 'valid', 'box', 't'):
        assert k in d, k
    np.savez_compressed(path, joints=np.array(JOINTS), **d)


def load(path):
    d = dict(np.load(path, allow_pickle=False))
    assert list(d['joints']) == JOINTS, 'not a landmarks file of this layout'
    for k in ('fps', 'width', 'height'):
        d[k] = float(d[k])
    d['estimator'] = str(d['estimator']); d['person'] = str(d['person'])
    return d


def mirror_world(w):
    """World landmarks of the mirrored dance: x negated, left and right exchanged."""
    m = w.copy()
    m[..., 0] *= -1
    for a, b in LR:
        m[..., [a, b], :] = m[..., [b, a], :]
    return m
