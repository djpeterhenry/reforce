#!/usr/bin/env python3.11
"""Step 2: who owns each pixel. Every performer's SAM logits go into the full frame; a pixel claimed by more than one
goes to the highest logit, so a neighbor's arm never ends up in someone's cutout. Also the background plate: the
median of each pixel over the frames no one covers it (pixels always covered: marked invalid).

Local work only: reads ~/reforce/toon_ref/work/sam/*/logits.npy, writes owners.npz per performer and bg.npz.
"""
import json
from pathlib import Path
import numpy as np
import cv2

REF = Path.home() / "reforce/toon_ref"
WORK = REF / "work"


def main():
    cfg = json.loads((REF / "cutouts/config.json").read_text())
    names = [n for n in cfg["chars"] if (WORK / "sam" / n / "logits.npy").exists()]
    a, b = cfg["range"]
    L = {n: np.load(WORK / "sam" / n / "logits.npy", mmap_mode="r") for n in names}
    H, W = 1080, 1440
    own = {n: [] for n in names}
    free_sum = None
    samples = []
    for i in range(b - a):
        best = np.full((H, W), -1e9, np.float32)
        who = np.full((H, W), -1, np.int16)
        for k, n in enumerate(names):
            x0, y0, x1, y1 = cfg["chars"][n]["crop"]
            lg = L[n][i, 0].astype(np.float32)
            sub = best[y0:y1, x0:x1]
            take = (lg > sub) & (lg > 0)
            sub[take] = lg[take]
            who[y0:y1, x0:x1][take] = k
        for k, n in enumerate(names):
            x0, y0, x1, y1 = cfg["chars"][n]["crop"]
            own[n].append(who[y0:y1, x0:x1] == k)
        anyone = cv2.dilate((who >= 0).astype(np.uint8), np.ones((15, 15), np.uint8)) > 0
        if i % 2 == 0:
            samples.append((i, anyone))
        if i % 20 == 0:
            print("frame", i, flush=True)
    for n in names:
        np.savez_compressed(WORK / "sam" / n / "owners.npz", own=np.packbits(np.stack(own[n]), axis=-1),
                            shape=np.array(np.stack(own[n]).shape))
    # Background plate: per pixel median over free frames (every other frame).
    stack = np.zeros((len(samples), H, W, 3), np.uint8)
    freem = np.zeros((len(samples), H, W), bool)
    for j, (i, anyone) in enumerate(samples):
        stack[j] = cv2.imread(str(WORK / "frames" / f"{a + i:04d}.png"))
        freem[j] = ~anyone
    cnt = freem.sum(0)
    bg = np.zeros((H, W, 3), np.uint8)
    med = np.zeros((H, W, 3), np.float32)
    for r in range(0, H, 60):
        st = stack[:, r:r + 60].astype(np.float32)
        st[~freem[:, r:r + 60]] = np.nan
        with np.errstate(all="ignore"):
            med[r:r + 60] = np.nan_to_num(np.nanmedian(st, axis=0))
    valid = cnt >= 3
    bg[valid] = med[valid].astype(np.uint8)
    np.savez_compressed(WORK / "bg.npz", bg=bg, valid=valid)
    vis = bg.copy()
    vis[~valid] = (255, 0, 255)
    cv2.imwrite(str(WORK / "bg.png"), vis)
    print("bg valid", valid.mean())


if __name__ == "__main__":
    main()
