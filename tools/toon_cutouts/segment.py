#!/usr/bin/env python3.11
"""Segment each toon performer from the source video with SAM 2.1 video propagation.

Local work only: reads ~/reforce/toon_ref/cutouts/config.json and the frames extracted to
~/reforce/toon_ref/work/frames, writes logits to ~/reforce/toon_ref/work/sam/<name>/. Nothing here
ever goes into the repo but this script.

Usage: segment.py [name ...]   (default: every performer in the config)
"""
import json, os, sys, shutil
from pathlib import Path
import numpy as np
import cv2
import torch

REF = Path.home() / "reforce/toon_ref"
WORK = REF / "work"


def main():
    cfg = json.loads((REF / "cutouts/config.json").read_text())
    names = sys.argv[1:] or list(cfg["chars"])
    from sam2.build_sam import build_sam2_video_predictor_hf
    pred = build_sam2_video_predictor_hf("facebook/sam2.1-hiera-large", device="mps")
    a, b = cfg["range"]
    for name in names:
        c = cfg["chars"][name]
        a, b = c.get("range", cfg["range"])
        ref = c.get("ref", cfg["ref"])
        x0, y0, x1, y1 = c["crop"]
        jdir = WORK / "sam" / name / "jpg"
        if jdir.exists():
            shutil.rmtree(jdir)
        jdir.mkdir(parents=True)
        for i in range(a, b):
            im = cv2.imread(str(WORK / "frames" / f"{i:04d}.png"))
            cv2.imwrite(str(jdir / f"{i - a:05d}.jpg"), im[y0:y1, x0:x1], [cv2.IMWRITE_JPEG_QUALITY, 98])
        with torch.inference_mode(), torch.autocast("mps", dtype=torch.bfloat16, enabled=False):
            st = pred.init_state(video_path=str(jdir))
            # objects: 1 = the performer; 2.. = neighbors given as their own objects so they compete for pixels
            # More prompts on other frames ("prompts": [{"frame": F, "pos": [...], "neg": [...], "box": [...]}], absolute
            # frame numbers): a performer whose shape changes a lot (a whirling head) needs a few.
            for p in c.get("prompts", []):
                fr = p["frame"]
                pts = [[x - x0, y - y0] for x, y in p.get("pos", [])] + [[x - x0, y - y0] for x, y in p.get("neg", [])]
                lab = [1] * len(p.get("pos", [])) + [0] * len(p.get("neg", []))
                kw = {"points": np.array(pts, np.float32), "labels": np.array(lab, np.int32)}
                if p.get("box"):
                    bx = p["box"]
                    kw["box"] = np.array([bx[0] - x0, bx[1] - y0, bx[2] - x0, bx[3] - y0], np.float32)
                pred.add_new_points_or_box(st, frame_idx=fr - a, obj_id=1, **kw)
            prompts = [(1, c)] + [(k + 2, n) for k, n in enumerate(c.get("others", []))]
            for oid, p in prompts:
                for fr in p.get("frames", [ref]):
                    pts = [[x - x0, y - y0] for x, y in p.get("pos", [])] + [[x - x0, y - y0] for x, y in p.get("neg", [])]
                    lab = [1] * len(p.get("pos", [])) + [0] * len(p.get("neg", []))
                    box = p.get("box")
                    kw = {}
                    if box and fr == ref:
                        kw["box"] = np.array([box[0] - x0, box[1] - y0, box[2] - x0, box[3] - y0], np.float32)
                    if pts:
                        kw["points"] = np.array(pts, np.float32)
                        kw["labels"] = np.array(lab, np.int32)
                    pred.add_new_points_or_box(st, frame_idx=fr - a, obj_id=oid, **kw)
            out = {}
            for rev in (False, True):
                for fi, oids, logits in pred.propagate_in_video(st, reverse=rev):
                    out[fi] = logits[:, 0].float().cpu().numpy().astype(np.float16)
            pred.reset_state(st)
        arr = np.stack([out[i] for i in range(b - a)])  # frames x objects x h x w
        np.save(WORK / "sam" / name / "logits.npy", arr)
        print(name, arr.shape, flush=True)


if __name__ == "__main__":
    main()
