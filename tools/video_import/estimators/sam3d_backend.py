"""SAM 3D Body backend (Meta, SAM License; DINOv3 backbone + the MHR body model), run per frame on Apple Silicon (MPS)
through ComfyUI's native reimplementation of the model (GPL-3.0), which loads Comfy-Org's ungated single-file
repackaging of the weights. About 0.45 s a frame on an M4 Pro (fp32 on the GPU, body only, no hand refinement).

It needs a box around the person per frame: they come from MediaPipe's track of the same clip (`prior('mediapipe')`,
which follows one person as the manifest says), padded, gaps up to 0.6 s bridged. So the person followed is the same
as with MediaPipe; only the pose comes from SAM 3D Body.

Setup (once; nothing of it in the repo), MODELS = ~/reforce/models (estimators.MODELS):
    git clone --depth 1 https://github.com/comfyanonymous/ComfyUI.git MODELS/thirdparty/ComfyUI
    curl -L -o MODELS/sam3d_body/sam_3d_body_dinov3_bf16.safetensors \\
        https://huggingface.co/Comfy-Org/sam-3d-body/resolve/main/detection/sam_3d_body_dinov3_bf16.safetensors
    tools/video_import/.venv/bin/pip install -r tools/video_import/requirements-torch.txt
(Meta's own repo, facebook/sam-3d-body-dinov3, is gated: access must be requested on Hugging Face. The Comfy-Org copy
is the same model under the same license, repackaged for ComfyUI.)

Besides the common landmarks the cache keeps SAM 3D Body's own 70 keypoints (kp70_3d camera space m, kp70_2d pixels),
its camera translation and focal length per frame, for backends built on it (motionbert, sam3d_smooth).
"""
import sys
import numpy as np
from landmarks import NJ, J
import estimators as E

NAME = 'sam3d'
WEIGHTS = 'sam3d_body/sam_3d_body_dinov3_bf16.safetensors'
COMFY = 'thirdparty/ComfyUI'
# MHR70 keypoints for landmarks.JOINTS: COCO-17 (wrists are 62 left, 41 right), heels 17 / 20, big toes 15 / 18
MHR = [0, 1, 2, 3, 4, 5, 6, 7, 8, 62, 41, 9, 10, 11, 12, 13, 14, 17, 20, 15, 18]
CHUNK = 16


def load_model(log=print):
    import torch
    root = E.MODELS
    if not (root / COMFY).exists() or not (root / WEIGHTS).exists():
        raise SystemExit(f'sam3d: needs {root / COMFY} and {root / WEIGHTS} (see estimators/sam3d_backend.py)')
    if str(root / COMFY) not in sys.path: sys.path.insert(0, str(root / COMFY))
    import comfy.utils, comfy.ops, comfy.model_management as mm
    from comfy.ldm.sam3d_body.model.model import SAM3DBody
    import comfy.ldm.sam3d_body.mhr.mhr_rig as rig
    # MHR's forward kinematics runs in float64, which MPS hasn't: that small step on the CPU
    if not getattr(rig, '_reforce_patched', False):
        orig = rig._global_skel_state_from_local

        def fk(local, levels):
            if local.device.type != 'mps': return orig(local, levels)
            return orig(local.cpu(), [(a.cpu(), b.cpu()) for a, b in levels]).to(local.device)
        rig._global_skel_state_from_local = fk
        rig._reforce_patched = True
    sd = comfy.utils.load_torch_file(str(root / WEIGHTS), safe_load=True)
    sd = {k.replace('.layers.0.0.', '.layers.0.'): v for k, v in sd.items()}
    dev = mm.get_torch_device()
    dt = torch.float32  # bf16 compute trips over mixed dtypes on MPS; fp32 is fine in 24 GB
    ops = comfy.ops.pick_operations(dt, None, load_device=dev, disable_fast_fp8=True)
    model = SAM3DBody(dtype=dt, operations=ops)
    sd.pop('hand_cls_embed.weight', None); sd.pop('hand_cls_embed.bias', None)
    missing, unexpected = model.load_state_dict(sd, strict=False)
    if missing or unexpected: raise SystemExit(f'sam3d: weights do not match ({len(missing)} missing, {len(unexpected)} unexpected)')
    model.backbone_dtype = dt
    model.to(dev).eval()
    log(f'sam3d: model on {dev}')
    return model


def person_boxes(track, w, h, pad_top=0.12):
    """Per frame the followed person's box in pixels (xyxy) from another backend's track, the head's top added
    (landmark boxes end at the nose), gaps up to 0.6 s bridged; None where there is no box."""
    from pipeline import bridge
    b = track['box'].astype(np.float64).copy()
    ok = track['valid'] & np.isfinite(b).all(1)
    if ok.sum() == 0: return [None] * len(b), ok
    b, done = bridge(np.nan_to_num(b), ok, int(0.6 * track['fps']))
    have = ok | done
    hh = b[:, 3] - b[:, 1]
    b[:, 1] -= pad_top * hh
    b[:, [0, 2]] *= w; b[:, [1, 3]] *= h
    b[:, [0, 2]] = np.clip(b[:, [0, 2]], 0, w); b[:, [1, 3]] = np.clip(b[:, [1, 3]], 0, h)
    return [b[i] if have[i] else None for i in range(len(b))], have


def _run_batched(model, frames, boxes):
    import torch
    from comfy_extras.sam3d_body.utils import run_batched_frames
    with torch.no_grad():
        out = run_batched_frames(model, [torch.from_numpy(f) for f in frames],
                                 [torch.tensor(np.array([b]), dtype=torch.float32) for b in boxes], None,
                                 model.image_size, 'body', crops_per_chunk=CHUNK)
    return [o[0] for o in out]


def run_clip(video, models_dir, start, end, person, flip, log, prior):
    import time
    track = prior('mediapipe')
    model = load_model(log)
    n = len(track['t'])
    t0 = time.time()
    ts, frames, idx = [], [], []
    kp3 = np.full((n, 70, 3), np.nan, np.float32); kp2 = np.full((n, 70, 2), np.nan, np.float32)
    cam_t = np.full((n, 3), np.nan, np.float32); focal = np.full(n, np.nan, np.float32)
    boxes = None
    w = h = 0
    fps = 30.0

    def flush():
        if not frames: return
        outs = _run_batched(model, frames, [boxes[i] for i in idx])
        for i, p in zip(idx, outs):
            kp3[i] = p['pred_keypoints_3d']; kp2[i] = p['pred_keypoints_2d']
            cam_t[i] = p['pred_cam_t']; focal[i] = p['focal_length']
        frames.clear(); idx.clear()

    i = 0
    for t, fps, rgb in E.read_frames(video, start, end, flip=flip):
        if i >= n: break
        if boxes is None:
            h, w = rgb.shape[:2]
            boxes, have = person_boxes(track, w, h)
        if abs(t - track['t'][i]) > 0.02:
            log(f'sam3d: frame times disagree with the track at {t:.3f} s')
        ts.append(t)
        if boxes[i] is not None:
            frames.append(rgb); idx.append(i)
            if len(frames) >= CHUNK: flush()
        i += 1
        if i % 150 == 0: log(f'sam3d: {i}/{n} frames, {(time.time() - t0) / i:.2f} s a frame')
    flush()
    n = len(ts)
    kp3, kp2, cam_t, focal = kp3[:n], kp2[:n], cam_t[:n], focal[:n]
    valid = np.isfinite(kp3).all(axis=(1, 2))
    world = kp3[:, MHR] * np.array([1, -1, -1], np.float32)          # camera (y down, z away) -> y up, z towards
    world -= (world[:, J['lhip']] + world[:, J['rhip']])[:, None] / 2
    image = kp2[:, MHR] / np.array([w, h], np.float32)
    inside = ((image > -0.01) & (image < 1.01)).all(-1)
    conf = np.where(valid[:, None], np.where(inside, 0.9, 0.2), 0.0).astype(np.float32)
    world[~valid] = np.nan; image[~valid] = np.nan
    box = np.full((n, 4), np.nan, np.float32)
    im = image[valid]
    box[valid] = np.stack([im[..., 0].min(1), im[..., 1].min(1), im[..., 0].max(1), im[..., 1].max(1)], 1)
    dt = time.time() - t0
    log(f'sam3d: {n} frames {w}x{h} in {dt:.0f} s ({dt / max(n, 1):.2f} s a frame), person found in {valid.mean():.0%}')
    return dict(world=world, image=image, conf=conf, valid=valid, box=box, t=np.asarray(ts, np.float64), fps=fps,
                width=w, height=h, estimator=NAME, person=str(person), seconds=dt,
                kp70_3d=kp3, kp70_2d=kp2, cam_t=cam_t, focal=focal)
