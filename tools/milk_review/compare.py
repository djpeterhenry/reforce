#!/usr/bin/env python3.11
"""Comparison sweep: renders presets in reforce-milk and in a patched projectM (pm_ref) with the same audio and the
same random values (src/milk/CompareRandom.hpp), scores how far apart they are and ranks them worst first
(docs/milkdrop-design.md, "Comparing with projectM").

    compare.py PRESET_DIR --pm-ref PATH [--count N] [--jobs J] [--out DIR] [--frames F] [--size WxH]

Writes OUT/compare.tsv (one row per preset, worst first) and OUT/worst.png (reforce left, projectM right, for the
worst presets at an early and a late frame). Early frames are scored pixel by pixel (the two should agree exactly
until small differences compound); late frames by their statistics (brightness, contrast, color, detail), since
feedback makes any difference grow.
"""
import argparse
import concurrent.futures as cf
import hashlib
import os
import random
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
TEXTURES = (Path.home() / "reforce/milkdrop/textures").resolve()  # projectM does not follow a symlinked folder
SEED = 7
EVERY = 15


def presets(root: Path, count: int, sample_seed: int) -> list[Path]:
    found = sorted(p for p in root.rglob("*.milk") if p.is_file())
    if count and count < len(found):
        found = sorted(random.Random(sample_seed).sample(found, count))
    return found


def load(path: Path) -> np.ndarray | None:
    try:
        return np.asarray(Image.open(path).convert("RGB")).astype(np.float32)
    except Exception:
        return None


def stats(a: np.ndarray) -> np.ndarray:
    luma = a @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    gx = np.abs(np.diff(luma, axis=1)).mean()
    gy = np.abs(np.diff(luma, axis=0)).mean()
    return np.array([luma.mean(), luma.std(), *a.mean(axis=(0, 1)), gx + gy], np.float32)


def run_one(preset: Path, args, work: Path) -> dict:
    key = hashlib.sha1(str(preset).encode()).hexdigest()[:12]
    d = work / key
    r, p = d / "r", d / "p"
    if not (d / "done").exists():
        shutil.rmtree(d, ignore_errors=True)
        r.mkdir(parents=True)
        p.mkdir(parents=True)
        w, h = args.size.split("x")
        env = dict(os.environ, PM_COMPARE_SEED=str(SEED))
        try:
            subprocess.run(["nice", "-n", "15", args.pm_ref, str(preset), str(args.f32), w, h, str(args.frames),
                            str(EVERY), str(p), str(TEXTURES)], env=env, stdout=subprocess.DEVNULL,
                           stderr=open(d / "pm.log", "w"), timeout=300)
        except subprocess.TimeoutExpired:
            pass
        try:
            subprocess.run(["nice", "-n", "15", str(args.milk), str(preset), "--f32", str(args.f32), "--compare",
                            str(SEED), "--frames", str(args.frames), "--every", str(EVERY), "--size", args.size,
                            "--out", str(r), *args.choices], stdout=subprocess.DEVNULL,
                           stderr=open(d / "reforce.log", "w"), timeout=300)
        except subprocess.TimeoutExpired:
            pass
        (d / "done").write_text("")
    row = {"preset": str(preset.relative_to(args.root)), "key": key}
    # A shader one side cannot run makes the two differ for a known reason: flagged, ranked after the rest.
    pm_log = (d / "pm.log").read_text(errors="replace") if (d / "pm.log").exists() else ""
    rf_log = (d / "reforce.log").read_text(errors="replace") if (d / "reforce.log").exists() else ""
    flags = []
    if "Error compiling" in pm_log or "preset failed" in pm_log:
        flags.append("projectM shader error")
    if " shader: " in rf_log:
        flags.append("reforce shader error")
    if "texture not found" in rf_log:
        flags.append("texture missing")
    row["flags"] = ", ".join(flags)
    frames = [f"{i:05d}.png" for i in range(EVERY - 1, args.frames, EVERY)]
    early, late, missing = [], [], 0
    for i, f in enumerate(frames):
        a, b = load(r / f), load(p / f)
        if a is None or b is None or a.shape != b.shape:
            missing += 1
            continue
        if i < 2:
            early.append(float(np.abs(a - b).mean()))
        else:
            sa, sb = stats(a), stats(b)
            late.append(np.abs(sa - sb))
    row["missing"] = missing
    row["early"] = round(float(np.mean(early)), 2) if early else -1
    if late:
        m = np.mean(late, axis=0)
        row.update(luma=round(float(m[0]), 2), contrast=round(float(m[1]), 2),
                   color=round(float(m[2:5].mean()), 2), detail=round(float(m[5]), 2))
    else:
        row.update(luma=-1, contrast=-1, color=-1, detail=-1)
    row["score"] = round(row["early"] + row["luma"] + row["contrast"] + row["color"] + 2 * row["detail"]
                         if not missing else 999, 2)
    return row


def sheet(rows: list[dict], work: Path, out: Path, args, n: int = 24) -> None:
    w, h = (int(x) for x in args.size.split("x"))
    tw, th = w // 4, h // 4
    picks = [f"{EVERY * 2 - 1:05d}.png", f"{args.frames - 1 - (args.frames % EVERY):05d}.png"]
    rows = rows[:n]
    img = Image.new("RGB", (tw * 4 + 10, (th + 14) * len(rows)), (20, 20, 20))
    draw = ImageDraw.Draw(img)
    for k, row in enumerate(rows):
        y = k * (th + 14)
        draw.text((2, y), f"{row['score']:>6}  {row['preset'][:110]}", fill=(220, 220, 220))
        for j, f in enumerate(picks):
            for side, sub in enumerate(("r", "p")):
                path = work / row["key"] / sub / f
                if path.exists():
                    img.paste(Image.open(path).convert("RGB").resize((tw, th)), ((j * 2 + side) * tw + j * 10, y + 14))
    img.save(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("root", type=Path)
    ap.add_argument("--pm-ref", required=True)
    ap.add_argument("--f32", type=Path, required=True, help="raw float32 stereo, 44.1 kHz")
    ap.add_argument("--milk", type=Path, default=REPO / "build/reforce-milk")
    ap.add_argument("--count", type=int, default=200)
    ap.add_argument("--sample-seed", type=int, default=1)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--frames", type=int, default=300)
    ap.add_argument("--size", default="640x360")
    ap.add_argument("--out", type=Path, default=Path.home() / "reforce/milkdrop/compare")
    ap.add_argument("--choices", nargs="*",
                    default=["--half-texel", "--flat-blur", "--projectm-noise", "--projectm-wave-alpha", "--projectm-wrap",
                             "--projectm-dots", "--projectm-vectors", "--projectm-audio", "--projectm-code",
                             "--projectm-decay", "--projectm-mesh", "--projectm-edges", "--projectm-waves",
                             "--projectm-colors", "--projectm-vol", "--wave-dimmed", "--exact-math", "--time0", "0"],
                    help="reforce-milk flags that pick projectM's way (default: all of them but --full-hue: the "
                         "patched projectM mixes the corner hues by fShader, as MilkDrop does; and projectM's clock "
                         "from 0)")
    args = ap.parse_args()
    args.root = args.root.resolve()
    work = args.out / "work"
    work.mkdir(parents=True, exist_ok=True)
    todo = presets(args.root, args.count, args.sample_seed)
    rows = []
    with cf.ThreadPoolExecutor(args.jobs) as ex:
        futs = {ex.submit(run_one, p, args, work): p for p in todo}
        for i, fut in enumerate(cf.as_completed(futs), 1):
            rows.append(fut.result())
            if i % 20 == 0:
                print(f"{i}/{len(todo)}", file=sys.stderr, flush=True)
    rows.sort(key=lambda r: (bool(r["flags"]), -r["score"]))
    cols = ["score", "early", "luma", "contrast", "color", "detail", "missing", "flags", "key", "preset"]
    with open(args.out / "compare.tsv", "w") as f:
        f.write("\t".join(cols) + "\n")
        for r in rows:
            f.write("\t".join(str(r[c]) for c in cols) + "\n")
    sheet(rows, work, args.out / "worst.png", args)
    clean = [r for r in rows if not r["flags"]]
    scores = np.array([r["score"] for r in clean if r["score"] < 999])
    early = np.array([r["early"] for r in clean if r["score"] < 999])
    print(f"{len(rows) - len(clean)} flagged (a shader or texture one side cannot use); of the other {len(clean)}: "
          f"first half second within 1 level {np.mean(early < 1) * 100:.0f}%, within 5 {np.mean(early < 5) * 100:.0f}%",
          file=sys.stderr)
    print(f"{len(rows)} presets; median score {np.median(scores):.2f}, p90 {np.percentile(scores, 90):.2f}; "
          f"{sum(r['score'] >= 999 for r in rows)} missing frames", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
