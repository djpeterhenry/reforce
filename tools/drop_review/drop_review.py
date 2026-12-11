#!/usr/bin/env python3.11
"""Drop detection review: run reforce's drop detector offline on DJ library songs, listen, and give feedback.

    tools/drop_review/drop_review.py analyze [--songs DIR] [--recent N] [--add "ARTIST - TITLE"]
                                                       # run the N most recently played songs (+ songs added by name)
    tools/drop_review/drop_review.py                                       # serve the review page, open the browser
    tools/drop_review/drop_review.py score [CONFIG ...]                    # score configs against labels + feedback

Build first: cmake --build build --target reforce-drop-eval.

The library is a djtools Songs folder (database.json: per song its audio file, warp markers = the beat grid, the clip's
start cue, play history). --songs DIR, or REFORCE_SONGS, or the folder the last analyze used. It is only read.
Each song runs through the app's real Analyzer, BeatClock (Link fed from the beat grid, as rkbx_link does live) and
DropDetector (sync/DropDetector), started as if a mix were already playing at the song's level.

Everything written goes to ~/reforce/drops/ (never searched for sprites): data.json (the page's data), feedback.json
(Peter's verdicts), seen.json (the drops shown when a song was marked reviewed), runs/ (per-song traces), audio/ (AAC
copies of AIFF files, which Chrome cannot play).

The page (http://127.0.0.1:8421, this Mac only): per song, the low end with breakdowns, detected drops, bar and phrase
lines; play from any point, zoom around the playhead. Feedback, saved as you go:
  ✓ / ✗ on a detected drop     right / false
  Missed drop (key m)          a drop at the playhead, snapped to the bar line just before it (reaction time)
  Note, Reviewed               free text; done with this song

score: hits / false drops / latency per CONFIG (NAME:low|bass[:key=value,...], default "now:low:" = the app's
defaults). Truth for a reviewed song: Peter's ✓ and missed drops plus the drops he was shown and left unmarked. For the
others: the offline labels (a downbeat where the low end is back after >= 2 quiet bars) with the feedback on top:
✓ and missed drops are drops, ✗ marks a false drop (a label there is dropped), a "maybe" missed drop and a detected drop marked ? count neither way.
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import webbrowser
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
EVAL = ROOT / "build" / "reforce-drop-eval"
HOME = Path.home() / "reforce" / "drops"
DATA, FEEDBACK, CONFIG, RUNS, AUDIO = (HOME / "data.json", HOME / "feedback.json", HOME / "config.json",
                                       HOME / "runs", HOME / "audio")
SEEN = HOME / "seen.json"  # per reviewed song, the drops shown when it was reviewed (unmarked ones count as right)
# Phrase restarts for reforce (sync/PhraseRestarts): per song, the artist and title rkbx_link reports and the times a
# new phrase starts. Not a tool file: reforce reads it live (reforce.Phrase.RestartsFile).
PHRASES = Path.home() / "reforce" / "phrases.json"
# rekordbox's phrase starts (rekordbox_phrases.py writes them; reforce reads them too): a song there drops only on them.
RB_PHRASES = Path.home() / "reforce" / "rekordbox-phrases.json"
_rb: dict[str, dict] | None = None
# The phrase names a Chorus start goes by (DropInput::chorus: a drop on a smaller rise there).
CHORUS = set(os.environ.get("REFORCE_CHORUS_KINDS", "Chorus").split(","))


def rb_song(key: str) -> dict:
    global _rb
    if _rb is None:
        _rb = {x["song"]: x for x in load_json(RB_PHRASES, {}).get("songs", [])}
    return _rb.get(key, {})


def rb_starts(key: str) -> list[float]:
    """The song's rekordbox phrase starts (s), [] when it has none (then the 4-bar lines)."""
    return rb_song(key).get("restarts", [])


def rb_chorus(key: str) -> list[float]:
    """The song's rekordbox phrase starts called a Chorus (s)."""
    x = rb_song(key)
    return [t for t, k in zip(x.get("restarts", []), x.get("kinds", [])) if k in CHORUS]
# Verdicts Peter gave live in reforce (the Rhythm card's recent drops): one JSON object a line, appended by reforce
# (sync/LiveDrops): artist and title as rkbx_link reports them, t (seconds into the song), v (false | right | maybe |
# "" = taken back), at. The last line for a drop wins. Merged into the feedback as if marked on the page.
LIVE = HOME / "live.jsonl"
PORT = 8421
APP = "now:low:"                    # the app's defaults
COMPARE = "bass:bass:"              # the same rules on BASS, for comparison
BD, UP, MINBARS = 0.5, 0.6, 2       # labeler: quiet bars below BD x the level coming back; back >= UP x typical
PLAYABLE = {".mp3", ".m4a", ".aac", ".wav", ".flac", ".mp4", ".ogg"}


# ---------- files ----------
def load_json(p: Path, default):
    try:
        return json.loads(p.read_text())
    except (OSError, ValueError):
        return default


def save_json(p: Path, obj) -> None:
    p.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=p.parent, prefix=p.name, suffix=".tmp")
    with os.fdopen(fd, "w") as f:
        json.dump(obj, f, indent=1, ensure_ascii=False)
    os.replace(tmp, p)


def songs_dir(arg: str | None) -> Path:
    d = arg or os.environ.get("REFORCE_SONGS") or load_json(CONFIG, {}).get("songs")
    if not d:
        sys.exit("no music library: pass --songs DIR (a djtools Songs folder with database.json) or set REFORCE_SONGS")
    p = Path(d).expanduser()
    if not (p / "database.json").is_file():
        sys.exit(f"{p}: no database.json")
    return p


# ---------- songs ----------
def pick(songs: Path, recent: int, keep: list[str]) -> list[dict]:
    """The `recent` most recently played songs with a trusted grid, plus any song in `keep` (songs with feedback)."""
    db = json.loads((songs / "database.json").read_text())
    out, seen = [], set()

    def add(key: str) -> bool:
        r = db.get(key) or {}
        c = r.get("clip")
        if key in seen or not c or len(c.get("warp_markers", [])) < 2 or not r.get("bpm"):
            return False
        path = (songs / c["sample"]).resolve()
        if not path.is_file():
            return False
        marks = sorted((w["sec_time"], w["beat_time"]) for w in c["warp_markers"])
        (s0, b0), (s1, b1) = marks[0], marks[1]
        if s1 <= s0 or abs(60 * (b1 - b0) / (s1 - s0) / r["bpm"] - 1) > 0.01:  # grid disagrees with the BPM
            return False
        seen.add(key)
        out.append(dict(key=key, id=key.rsplit(".", 1)[0], path=str(path), marks=marks, bpm=r["bpm"],
                        start=c.get("loop_start", 0) + c.get("start_relative", 0)))
        return True

    n = 0
    for _, key in sorted(((max(r.get("ts_list") or [0]), k) for k, r in db.items()), reverse=True):
        if n >= recent:
            break
        n += add(key)
    for key in keep:
        add(key)
    return out


def phrase_arg(s: dict, shift: float | None = None) -> str:
    """--phrase: the start cue's beat, then the song's phrase restarts (seconds) from the feedback and its rekordbox
    phrase starts; `shift`: a test
    restart one bar off at that time (a song that drops a bar late and starts a new phrase there)."""
    restarts = sorted(r["t"] for r in load_json(FEEDBACK, {}).get(s["key"], {}).get("phrase", []))
    restarts = sorted(set(restarts) | set(rb_starts(s["key"])))
    if shift is not None:
        restarts = sorted(restarts + [shift])
    return ",".join(["%g" % s["start"]] + ["%g" % t for t in restarts])


def run_song(s: dict, configs: list[str], tag: str, warm: str | None, shift: float | None = None) -> dict:
    RUNS.mkdir(parents=True, exist_ok=True)
    out = RUNS / f"{hashlib.sha1(s['key'].encode()).hexdigest()[:12]}.{tag}.csv"
    chorus = ",".join("%g" % t for t in rb_chorus(s["key"]))
    cmd = [str(EVAL), "--phrase", phrase_arg(s, shift)] + (["--starts"] if rb_starts(s["key"]) else []) + (
        ["--chorus", chorus] if chorus else []) + (["--warm", warm] if warm is not None else []) + [
        s["path"], ",".join("%f:%f" % m for m in s["marks"]), str(out)] + configs
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode:
        raise RuntimeError(f"{s['id']}: {p.stderr.strip()}")
    ev, end = {}, 0.0
    for line in p.stdout.splitlines():
        f = line.split()
        if f[0] == "END":
            end = float(f[1])
        else:
            ev.setdefault(f[1], []).append((f[2], float(f[3]), float(f[4])))
    return dict(events=ev, dur=end, csv=str(out))


def beats_of(beats_csv: str) -> dict[int, tuple[float, float]]:
    """Per beat of the grid: (start time, mean low end)."""
    return {int(x["beat"]): (float(x["t"]), float(x["low"])) for x in csv.DictReader(open(beats_csv))}


def warm_level(s: dict, beats_csv: str) -> str:
    """The level to start the detector at (as if a mix were already playing at this song's level): what its usual
    levels measure, the per-beat mean low end and kick, of a typical loud bar (70th percentile of bar means)."""
    rows = list(csv.DictReader(open(beats_csv)))
    if not rows:
        return "0"
    st = round(s["start"])
    bars = [rows[j:j + 4] for j in range(len(rows)) if (int(rows[j]["beat"]) - st) % 4 == 0 and j + 4 <= len(rows)]
    pick = lambda col: sorted(sum(float(x[col]) for x in b) / 4 for b in bars)[int(0.7 * (len(bars) - 1))] if bars else 0
    if "hiflux" not in rows[0]:
        return "%g" % pick("low")
    return "%g,%g,%g,%g" % (pick("low"), pick("kick"), pick("hi"), pick("hiflux"))


def labels(s: dict, beats: dict[int, tuple[float, float]]) -> tuple[list[dict], float]:
    """Offline drop labels, on downbeats (bars counted from the start cue). A drop is a downbeat D where
      - the low end is back: the 2 bars from D average >= UP x the song's typical bar, and D's own beat is loud
        (>= BD x that level: the drop lands on the one, a stab that dies away again is not it);
      - before it, >= MINBARS bars each below BD x that level; the 2 beats just before D may be loud (a pickup: bass or
        a kick run-in on beats 3-4 still drops on the next one).
    A quiet stretch from the song's start is an intro (kind "intro"). Returns (labels, typical bar level)."""
    if not beats:
        return [], 1.0
    b0, b1 = min(beats), max(beats)
    lvl = lambda b: beats[b][1] if b in beats else 0.0
    bar = lambda d: math.sqrt(sum(lvl(d + k) ** 2 for k in range(4)) / 4)
    first = b0 + (round(s["start"]) - b0) % 4
    downs = list(range(first, b1 - 7, 4))
    lv = sorted(bar(d) for d in downs) or [1.0]
    typ = lv[int(0.7 * (len(lv) - 1))] or 1.0
    out, last = [], -10**9
    for d in downs:
        back = (bar(d) + bar(d + 4)) / 2
        if back < UP * typ or lvl(d) < BD * back or d - last < 16:
            continue
        # Quiet bars before D: the bar just before counts by its first 2 beats (its last 2 may be a pickup).
        quiet, k = 0, d - 4
        while k >= b0:
            q = math.sqrt((lvl(k) ** 2 + lvl(k + 1) ** 2) / 2) if k == d - 4 else bar(k)
            if q >= BD * back:
                break
            quiet += 1
            k -= 4
        if quiet >= MINBARS:
            out.append(dict(t=round(beats[d][0], 2), bars=quiet, kind="intro" if k < b0 else "drop"))
            last = d
    return out, typ


def drum_entries(s: dict, beats_csv: str) -> list[float]:
    """Where the drums kick in (offline, for scoring): a downbeat where the drum hits (the high band's rises) are back
    for 2 bars (>= UP x the song's typical bar, the downbeat itself loud) after >= MINBARS bars each below BD x that,
    with the low end there (>= BD x its typical bar)."""
    rows = list(csv.DictReader(open(beats_csv)))
    if not rows or "hiflux" not in rows[0]:
        return []
    beat = {int(x["beat"]): (float(x["t"]), float(x["hiflux"]), float(x["low"])) for x in rows}
    b0, b1 = min(beat), max(beat)
    val = lambda b, k: beat[b][k] if b in beat else 0.0
    bar = lambda d, k: sum(val(d + i, k) for i in range(4)) / 4
    first = b0 + (round(s["start"]) - b0) % 4
    downs = list(range(first, b1 - 7, 4))
    if not downs:
        return []
    typ = lambda k: sorted(bar(d, k) for d in downs)[int(0.7 * (len(downs) - 1))] or 1.0
    th, tl = typ(1), typ(2)
    out, last = [], -10**9
    for d in downs:
        back = (bar(d, 1) + bar(d + 4, 1)) / 2
        if back < UP * th or val(d, 1) < BD * back or bar(d, 2) < BD * tl or d - last < 16:
            continue
        quiet, k = 0, d - 4
        while k >= b0 and bar(k, 1) < BD * back:
            quiet += 1
            k -= 4
        if quiet >= MINBARS and k >= b0:
            out.append(round(beat[d][0], 2))
            last = d
    return out


# ---------- analyze ----------
def analyze(args) -> None:
    if not EVAL.exists():
        sys.exit(f"{EVAL} missing: cmake --build build --target reforce-drop-eval")
    songs = songs_dir(args.songs)
    cfg = load_json(CONFIG, {})
    cfg["songs"] = str(songs)
    save_json(CONFIG, cfg)
    fb = load_json(FEEDBACK, {})
    live = live_verdicts()  # songs with live verdicts are kept too
    db = json.loads((songs / "database.json").read_text())
    keep = [k for k, v in fb.items()
            if v.get("verdicts") or v.get("missed") or v.get("note") or v.get("phrase") or v.get("reviewed")]
    keep += [k for k in db if song_norm(*artist_title(k)) in live and k not in keep]
    # Songs added by name (--add): exact names, so "Echo" is not "Echo (Jody Wisternoff Extended Mix)".
    stems = {k.rsplit(".", 1)[0]: k for k in db}
    for name in args.add:
        key = name if name in db else stems.get(name)
        if key is None:
            sys.exit(f"no song named {name!r} in {songs / 'database.json'}")
        if key not in cfg.setdefault("added", []):
            cfg["added"].append(key)
    save_json(CONFIG, cfg)
    keep += [k for k in cfg.get("added", []) if k in db and k not in keep]
    sel = pick(songs, args.recent, keep)
    print(f"{len(sel)} songs")

    def one(s):
        cold = run_song(s, [APP], "cold", None)  # the song's own level first (for the warm start and the labels)
        beats = beats_of(cold["csv"] + ".beats")
        lab, typ = labels(s, beats)
        r = run_song(s, [APP, COMPARE], "warm", warm_level(s, cold["csv"] + ".beats"))
        rows = list(csv.DictReader(open(r["csv"])))
        k = 1 - math.exp(-2 * 0.1 * s["bpm"] / 60)  # half a beat at 10 Hz
        ema, pts, bd, cur = 0.0, [], [], None
        for x in rows:
            ema += k * (float(x["low"]) - ema)
            t = float(x["t"])
            pts.append([round(t, 1), round(min(2.0, ema / typ), 3)])
            on = x["bd_now"] == "1"
            if on and cur is None:
                cur = t
            if not on and cur is not None:
                bd.append([cur, t])
                cur = None
        if cur is not None:
            bd.append([cur, r["dur"]])
        brows = list(csv.DictReader(open(r["csv"] + ".beats")))
        beats = {int(x["beat"]): float(x["t"]) for x in brows}
        # The drums per beat (the high band's rises) against a typical beat, for the page.
        hf = sorted(float(x["hiflux"]) for x in brows) if brows and "hiflux" in brows[0] else []
        htyp = hf[int(0.7 * (len(hf) - 1))] if hf and hf[int(0.7 * (len(hf) - 1))] > 0 else 1.0
        dpts = [[round(float(x["t"]), 2), round(min(2.0, float(x["hiflux"]) / htyp), 3)] for x in brows] if hf else []
        st = round(s["start"])
        drops = lambda n: [round(t, 2) for kind, t, _ in r["events"].get(n, []) if kind == "drop"]
        return dict(key=s["key"], id=s["id"], bpm=s["bpm"], dur=round(r["dur"], 1), audio=audio_copy(Path(s["path"])),
                    pts=pts, bd=bd, drops=drops("now"), bass=drops("bass"), labels=lab,
                    drums=drum_entries(s, cold["csv"] + ".beats"), dpts=dpts,
                    bar=[round(beats[b], 2) for b in sorted(beats) if (b - st) % 4 == 0],
                    phrase=phrase_lines(beats, st, fbk.get(s["key"], {}).get("phrase", []), rb_starts(s["key"])),
                    phrase_start=round(beats[st], 2) if st in beats else None)

    fbk = load_json(FEEDBACK, {})
    with ThreadPoolExecutor(os.cpu_count() or 4) as ex:
        data = list(ex.map(one, sel))
    save_json(DATA, dict(made=time.strftime("%Y-%m-%d %H:%M"), songs=data))
    print(f"wrote {DATA}: {sum(len(d['drops']) for d in data)} drops in {len(data)} songs")


def phrase_lines(beats: dict[int, float], start: int, restarts: list[dict], starts: list[float] = ()) -> list[float]:
    """Phrase line times: every 16 bars from the start cue, and from each restart (snapped to the nearest bar) on; with
    rekordbox phrase starts, the start cue and those (snapped to the nearest bar), where the song may drop."""
    if not beats:
        return []
    if starts:
        out = {round(beats[start], 2)} if start in beats else set()
        for r in sorted(set(starts) | {x["t"] for x in restarts}):
            b = min(beats, key=lambda k: abs(beats[k] - r))
            b = start + 4 * round((b - start) / 4)
            if b in beats:
                out.add(round(beats[b], 2))
        return sorted(out)
    origins = [(float("-inf"), start)]
    for r in sorted(x["t"] for x in restarts):
        b = min(beats, key=lambda k: abs(beats[k] - r))
        b = start + 4 * round((b - start) / 4)
        origins.append((r, b))
    out = []
    for b in sorted(beats):
        o = [ob for t, ob in origins if beats[b] >= t - 0.05][-1]
        if (b - o) % 64 == 0:
            out.append(round(beats[b], 2))
    return out


def audio_copy(p: Path) -> str:
    """A path the browser can play: the file itself, or an AAC copy of an AIFF (cached in ~/reforce/drops/audio)."""
    if p.suffix.lower() in PLAYABLE:
        return str(p)
    AUDIO.mkdir(parents=True, exist_ok=True)
    dst = AUDIO / f"{hashlib.sha1(str(p).encode()).hexdigest()[:12]}.m4a"
    if not dst.exists():
        tmp = dst.with_suffix(".tmp.m4a")
        if shutil.which("ffmpeg"):
            cmd = ["ffmpeg", "-v", "error", "-y", "-i", str(p), "-vn", "-c:a", "aac", "-b:a", "256k", str(tmp)]
        else:
            cmd = ["afconvert", "-f", "m4af", "-d", "aac", "-b", "256000", str(p), str(tmp)]
        subprocess.run(cmd, check=True)
        os.replace(tmp, dst)
    return str(dst)


# ---------- score ----------
def truth(song: dict, fb: dict, spb: float, seen: list[float] | None = None) -> tuple[list[float], list[float], list[float]]:
    """(drops, false drops, don't-care times). A reviewed song is what Peter heard: his ✓ and missed drops, and the
    drops he was shown and left unmarked (`seen`); the labels do not count. Otherwise the labels with the feedback on
    top."""
    near = lambda t, ts, w: any(abs(t - u) <= w for u in ts)
    false = [v["t"] for v in fb.get("verdicts", []) if v["v"] == "false"]
    right = [v["t"] for v in fb.get("verdicts", []) if v["v"] == "right"]
    unsure = [v["t"] for v in fb.get("verdicts", []) if v["v"] == "maybe"]  # a detected drop he is not sure of
    missed = [m["t"] for m in fb.get("missed", []) if not m.get("maybe")]
    maybe = [m["t"] for m in fb.get("missed", []) if m.get("maybe")] + unsure
    # Neutral (a detection there is neither right nor false): intros, maybes, and where the drums kick in.
    neutral = [L["t"] for L in song["labels"] if L["kind"] == "intro"] + maybe + song.get("drums", [])
    if fb.get("reviewed"):
        drops = [t for t in seen or [] if not near(t, false + right + missed + unsure, 2 * spb)]
        # On a reviewed song, Peter's ear decides; places where the low end comes back that he did not mark either
        # way are neutral too (a drop there would be fine).
        neutral += [L["t"] for L in song["labels"] if L["kind"] == "drop"]
        neutral = [t for t in neutral if not near(t, false, spb)]
        return sorted(drops + right + missed), false, neutral
    drops = [L["t"] for L in song["labels"] if L["kind"] == "drop" and not near(L["t"], false, 2 * spb)]
    for t in right + missed:
        if not near(t, drops, 2 * spb):
            drops.append(t)
    return sorted(drops), false, [t for t in neutral if not near(t, false, spb)]


def score_events(det: list[float], drops: list[float], false: list[float], care_not: list[float], spb: float):
    """Hits (a detection 0.5 beat before to 4 beats after a drop), false detections, latencies in beats."""
    used, lat, hits = set(), [], 0
    for d in drops:
        m = [x for x in det if d - 0.5 * spb <= x <= d + 4 * spb and x not in used]
        if m:
            used.add(m[0])
            hits += 1
            lat.append((m[0] - d) / spb)
    for c in care_not:
        used |= {x for x in det if c - 0.5 * spb <= x <= c + 4 * spb}
    fa = [x for x in det if x not in used]
    return hits, fa, lat


def score(args) -> None:
    data = load_json(DATA, None)
    if not data:
        sys.exit("no data: run analyze first")
    fb = with_live(load_json(FEEDBACK, {}), [d["key"] for d in data["songs"]])
    seen = load_json(SEEN, {})
    songs = songs_dir(None)
    sel = {s["key"]: s for s in pick(songs, 0, [d["key"] for d in data["songs"]])}
    if args.reviewed:
        sel = {k: v for k, v in sel.items() if fb.get(k, {}).get("reviewed")}
    configs = args.configs or [APP]
    names = [c.split(":")[0] for c in configs]

    def one(d):
        s = sel[d["key"]]
        cold = RUNS / f"{hashlib.sha1(s['key'].encode()).hexdigest()[:12]}.cold.csv.beats"
        shift = None
        if args.shift_test:  # from halfway, the phrase grid one bar off the music (a phrase restart nobody marked)
            beats = beats_of(str(cold))
            line = min((b for b in beats if (b - round(s["start"])) % 64 == 0 and beats[b][0] >= d["dur"] / 2),
                       default=None)
            if line is not None and line + 4 in beats:
                shift = beats[line + 4][0]
        return d, run_song(s, configs, "score", warm_level(s, str(cold)), shift)

    with ThreadPoolExecutor(os.cpu_count() or 4) as ex:
        runs = list(ex.map(one, [d for d in data["songs"] if d["key"] in sel]))
    total = {n: [0, 0, []] for n in names}
    ndrops = 0
    detail = []
    for d, r in runs:
        spb = 60 / d["bpm"]
        drops, false, care_not = truth(d, fb.get(d["key"], {}), spb, seen.get(d["key"], {}).get("drops"))
        ndrops += len(drops)
        for n in names:
            det = [t for kind, t, _ in r["events"].get(n, []) if kind == "drop"]
            h, fa, lat = score_events(det, drops, false, care_not, spb)
            total[n][0] += h
            total[n][1] += len(fa)
            total[n][2] += lat
            if n == names[0] and args.detail:
                miss = [t for t in drops if not any(t - 0.5 * spb <= x <= t + 4 * spb for x in det)]
                detail.append((d["id"], miss, fa))
    print(f"{ndrops} drops in {len(runs)} songs ({sum(1 for d, _ in runs if fb.get(d['key'], {}).get('reviewed'))} reviewed)")
    print("%-28s %5s %6s  %s" % ("config", "found", "false", "median latency (beats)"))
    for n in sorted(names, key=lambda n: -(total[n][0] - total[n][1])):
        h, f, lat = total[n]
        print("%-28s %5d %6d  %s" % (n, h, f, "%.2f" % statistics.median(lat) if lat else "-"))
    fmt = lambda t: "%d:%04.1f" % (t // 60, t % 60)
    for sid, miss, fa in detail:
        if miss or fa:
            print(f"  {sid[:50]:50}  missed {' '.join(map(fmt, miss)) or '-':20}  false {' '.join(map(fmt, fa)) or '-'}")


def artist_title(key: str) -> tuple[str, str]:
    """The artist and title the rekordbox export gives a song, which rkbx_link reports: djtools'
    get_artist_and_track on the Ableton file name ("Artist - Title.alc"), transliterated to ASCII."""
    stem = os.path.splitext(key)[0]
    parts = stem.split(" - ")
    artist, title = ("", parts[0]) if len(parts) == 1 else (parts[0], " - ".join(parts[1:]))
    try:
        from unidecode import unidecode
    except ImportError:
        unidecode = lambda x: x
    return unidecode(artist.strip()), unidecode(title.strip())


def song_norm(artist: str, title: str) -> str:
    """reforce's lyricsKey: lowercase, runs of whitespace as one space, artist TAB title."""
    n = lambda x: " ".join(x.split()).lower()
    return n(artist) + "\t" + n(title)


def live_verdicts() -> dict[str, dict[float, str]]:
    """Per song (song_norm), the live verdicts by time (the last line for a drop wins; "" = taken back)."""
    out: dict[str, dict[float, str]] = {}
    try:
        lines = LIVE.read_text().splitlines()
    except OSError:
        return out
    for line in lines:
        try:
            x = json.loads(line)
            out.setdefault(song_norm(x["artist"], x["title"]), {})[round(float(x["t"]), 1)] = x.get("v", "")
        except (ValueError, KeyError, TypeError):
            continue  # a half-written line
    return out


def with_live(fb: dict, keys) -> dict:
    """The feedback with Peter's live verdicts added for these songs (not where the page already has a verdict
    within a second: a verdict marked on the page, or a live one saved there by the page since)."""
    live = live_verdicts()
    if not live:
        return fb
    fb = json.loads(json.dumps(fb))
    for key in keys:
        got = live.get(song_norm(*artist_title(key)))
        if not got:
            continue
        f = fb.setdefault(key, {})
        vs = f.setdefault("verdicts", [])
        for t, v in sorted(got.items()):
            if v in ("false", "right", "maybe") and not any(abs(x["t"] - t) <= 1.0 for x in vs):
                vs.append(dict(t=t, v=v))
    return fb


def write_phrases(fb: dict) -> None:
    """~/reforce/phrases.json from the feedback: every song with phrase restarts."""
    songs = []
    for key, v in sorted(fb.items()):
        ts = [r["t"] for r in v.get("phrase", [])]
        if ts:
            artist, title = artist_title(key)
            songs.append(dict(artist=artist, title=title, restarts=ts, song=key))
    save_json(PHRASES, dict(version=1, songs=songs))


# ---------- serve ----------
def serve(args) -> None:
    if not DATA.exists():
        sys.exit("no data: run analyze first")
    lock = threading.Lock()

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def send(self, code: int, body: bytes, ctype: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            path = urllib.parse.urlparse(self.path).path
            if path == "/":
                return self.send(200, (HERE / "index.html").read_bytes(), "text/html; charset=utf-8")
            if path == "/api/data":
                data = load_json(DATA, {})
                fb = with_live(load_json(FEEDBACK, {}), [s["key"] for s in data.get("songs", [])])
                seen = load_json(SEEN, {})
                for s in data.get("songs", []):
                    s["feedback"] = fb.get(s["key"], {})
                    s["seen"] = seen.get(s["key"], {}).get("drops")  # the drops shown when it was ticked Reviewed
                    s["audio"] = f"/audio/{urllib.parse.quote(s['key'])}"
                return self.send(200, json.dumps(data).encode(), "application/json")
            m = re.fullmatch(r"/audio/(.+)", path)
            if m:
                key = urllib.parse.unquote(m.group(1))
                song = next((s for s in load_json(DATA, {}).get("songs", []) if s["key"] == key), None)
                if not song:
                    return self.send(404, b"no such song", "text/plain")
                return self.file(Path(song["audio"]))
            self.send(404, b"not found", "text/plain")

        def file(self, p: Path):
            try:
                size = p.stat().st_size
            except OSError:
                return self.send(404, b"audio file missing", "text/plain")
            start, end = 0, size - 1
            m = re.match(r"bytes=(\d*)-(\d*)", self.headers.get("Range") or "")
            if m:
                if m.group(1):
                    start = int(m.group(1))
                    end = int(m.group(2)) if m.group(2) else end
                elif m.group(2):
                    start = max(0, size - int(m.group(2)))
            end = min(end, size - 1)
            types = {".mp3": "audio/mpeg", ".m4a": "audio/mp4", ".wav": "audio/wav", ".flac": "audio/flac"}
            self.send_response(206 if m else 200)
            self.send_header("Content-Type", types.get(p.suffix.lower(), "application/octet-stream"))
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Content-Length", str(end - start + 1))
            if m:
                self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
            self.end_headers()
            with open(p, "rb") as f:
                f.seek(start)
                left = end - start + 1
                try:
                    while left > 0:
                        chunk = f.read(min(left, 1 << 16))
                        if not chunk:
                            break
                        self.wfile.write(chunk)
                        left -= len(chunk)
                except (BrokenPipeError, ConnectionResetError):
                    pass

        def do_POST(self):
            m = re.fullmatch(r"/api/feedback/(.+)", urllib.parse.urlparse(self.path).path)
            if not m:
                return self.send(404, b"not found", "text/plain")
            key = urllib.parse.unquote(m.group(1))
            try:
                body = json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)))
            except ValueError:
                return self.send(400, b"bad json", "text/plain")
            clean = dict(
                verdicts=[dict(t=round(float(v["t"]), 2), v=v["v"]) for v in body.get("verdicts", [])
                          if v.get("v") in ("right", "false", "maybe")],
                missed=[dict(t=round(float(x["t"]), 2), **({"maybe": True} if x.get("maybe") else {}))
                        for x in body.get("missed", [])],
                phrase=[dict(t=t) for t in sorted({round(float(x["t"]), 2) for x in body.get("phrase", [])})],
                note=str(body.get("note", ""))[:2000], reviewed=bool(body.get("reviewed")),
                updated=time.strftime("%Y-%m-%d %H:%M:%S"))
            with lock:
                fb = load_json(FEEDBACK, {})
                old_phrase = fb.get(key, {}).get("phrase", [])
                fb[key] = clean
                save_json(FEEDBACK, fb)
                if clean["phrase"] != old_phrase:
                    write_phrases(fb)
                # Reviewed: remember the drops shown now (the ones left unmarked were right).
                seen = load_json(SEEN, {})
                if clean["reviewed"] and key not in seen:
                    song = next((x for x in load_json(DATA, {}).get("songs", []) if x["key"] == key), None)
                    if song:
                        seen[key] = dict(drops=song["drops"], made=load_json(DATA, {}).get("made"))
                        save_json(SEEN, seen)
                elif not clean["reviewed"] and key in seen:
                    del seen[key]
                    save_json(SEEN, seen)
            self.send(200, json.dumps(dict(ok=True, updated=clean["updated"])).encode(), "application/json")

    srv = ThreadingHTTPServer(("127.0.0.1", args.port), H)
    url = f"http://127.0.0.1:{args.port}/"
    print(f"Drop review at {url} (Ctrl-C to stop); feedback goes to {FEEDBACK}")
    if not args.no_open:
        webbrowser.open(url)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


def main(argv: list[str]) -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd")
    a = sub.add_parser("analyze", help="run the detector on recently played songs")
    a.add_argument("--songs", help="djtools Songs folder (database.json)")
    a.add_argument("--recent", type=int, default=20, help="most recently played songs (default 20)")
    a.add_argument("--add", action="append", default=[], metavar='"ARTIST - TITLE"',
                   help="also this song (exact name, as in the djtools Songs folder; remembered for later analyses)")
    s = sub.add_parser("score", help="score detector configs against labels + feedback")
    s.add_argument("configs", nargs="*", help='NAME:low|bass[:key=value,...] (default "now:low:")')
    s.add_argument("--detail", action="store_true", help="per song: missed and false drops of the first config")
    s.add_argument("--reviewed", action="store_true", help="score only the songs Peter reviewed")
    s.add_argument("--shift-test", action="store_true",
                   help="from halfway through each song, the phrase grid one bar off (an unmarked phrase restart)")
    v = sub.add_parser("serve", help="serve the review page (the default)")
    for p in (ap, v):
        p.add_argument("--port", type=int, default=PORT)
        p.add_argument("--no-open", action="store_true", help="do not open the browser")
    args = ap.parse_args(argv)
    {"analyze": analyze, "score": score}.get(args.cmd, serve)(args)


if __name__ == "__main__":
    main(sys.argv[1:])
