#!/usr/bin/env python3.11
"""Runs reforce offline with --dancer-probe over a set of crowd / VIP scenarios, then feet.py on them.

    tools/dancer_probe/run.py OUTDIR [--seconds 300] [--seeds 1,2] [--only NAME,...] [--jobs 4]

Each run: a --background, --no-settings, deterministic offline render at 60 fps (small, no PNGs) of generated
dancers (all the styles in turn) to a steady 124 BPM track (made here: kick, hats, bass, an 8-bar breakdown and a drop
every 64 bars), the VIP turned on for some of them by `beatset dancevip #N=on` at 3 s.
"""
import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(REPO, "build/reforce.app/Contents/MacOS/reforce")
STYLES = ["house", "pop", "lock", "break", "disco", "stomp", "hiphop", "jazz", "ballet"]


def vip(ns, at=3.0):
    return [f"{at}=beatset:dancevip:#{n}=on" for n in ns]


def churn(n, seconds):
    """Every 15 s someone else goes in, and every 15 s (offset) the earliest one in comes out: 3-5 inside."""
    cmds, inside, t, k = [], [], 3.0, 1
    while t < seconds - 10:
        cmds.append(f"{t}=beatset:dancevip:#{k}=on")
        inside.append(k)
        k = k % n + 1
        if len(inside) > 4:
            cmds.append(f"{t + 7.5}=beatset:dancevip:#{inside.pop(0)}=off")
        t += 15
    return cmds


# name: (dancers, commands)
SCENARIOS = {
    "05_novip": (5, []),
    "10_novip": (10, []),
    "10_vip2": (10, vip([1, 2])),
    "10_vip4": (10, vip([1, 2, 3, 4])),
    "14_vip6": (14, vip(range(1, 7))),
    "16_vip9": (16, vip(range(1, 10))),
    "20_vip12": (20, vip(range(1, 13))),
    "12_churn": (12, None),
    "32_novip": (32, []),
    "32_vip9_drone": (32, vip(range(1, 10)) + ["0=beatset:drone:on"]),
}


def track(path):
    if os.path.exists(path):
        return
    import wave
    import numpy as np
    sr, bpm, secs = 44100, 124, 15 * 60
    spb = 60 / bpm
    n = int(sr * secs)
    y = np.zeros(n)
    t = np.arange(int(sr * 0.35)) / sr
    kick = np.sin(2 * np.pi * (50 + 90 * np.exp(-t * 30)) * t) * np.exp(-t * 9)
    th = np.arange(int(sr * 0.05)) / sr
    hat = np.random.default_rng(1).standard_normal(len(th)) * np.exp(-th * 80) * 0.25
    bt = np.arange(int(sr * spb * 0.5)) / sr
    for b in range(int(secs / spb)):
        bar = b // 4
        breakdown = 48 <= bar % 64 < 56
        i, j = int(b * spb * sr), int((b + 0.5) * spb * sr)
        if not breakdown:
            y[i:i + len(kick)] += kick[:n - i]
        if j < n:
            y[j:j + len(hat)] += hat[:n - j]
            if not breakdown:
                seg = 0.3 * np.sin(2 * np.pi * [55, 55, 65.4, 49][bar % 4] * bt) * np.exp(-bt * 6)
                y[j:j + len(seg)] += seg[:n - j]
    y /= np.abs(y).max() * 1.1
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes((y * 32767).astype(np.int16).tobytes())


def run(out, name, seed, seconds, audio):
    n, cmds = SCENARIOS[name]
    if cmds is None:
        cmds = churn(n, seconds)
    styles = ",".join(STYLES[(k + seed) % len(STYLES)] + f"#{seed * 100 + k}" for k in range(n))
    tsv = os.path.join(out, f"{name}_s{seed}.tsv")
    args = [APP, "--background", "--no-ui", "--no-settings", "--no-log-file", "--deterministic", "--seed", str(seed),
            "--fps", "60", "--render-size", "384x216", "--render-frames", str(int(seconds * 60)),
            "--audio-file", audio, "--dancer-test", styles, "--dancer-probe", tsv,
            "--command", "0=beatset:dancemax:32"]
    for c in cmds:
        args += ["--command", c]
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode:
        print(name, seed, "failed:", r.stderr[-500:], file=sys.stderr)
    return tsv


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--seconds", type=float, default=300)
    ap.add_argument("--seeds", default="1,2")
    ap.add_argument("--only")
    ap.add_argument("--jobs", type=int, default=4)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    audio = os.path.join(a.out, "beat124.wav")
    track(audio)
    names = a.only.split(",") if a.only else list(SCENARIOS)
    jobs = [(nm, int(s)) for nm in names for s in a.seeds.split(",")]
    with ThreadPoolExecutor(a.jobs) as ex:
        tsvs = list(ex.map(lambda j: run(a.out, j[0], j[1], a.seconds, audio), jobs))
    print("\n".join(tsvs))


if __name__ == "__main__":
    main()
