#!/usr/bin/env python3.11
"""rekordbox's phrase starts, for reforce's drop lines: ~/reforce/rekordbox-phrases.json.

    tools/drop_review/rekordbox_phrases.py [--songs DIR] [--out FILE]

Run after analyzing songs in rekordbox with BPM/Grid + Phrase and reloading the grids from djtools (rekordbox finds the
phrases on its own grid; the reload puts Peter's grid back and leaves the phrases). Reads rekordbox's analysis files
(~/Library/Pioneer/rekordbox/share/PIONEER/USBANLZ, only read) and the djtools database (which song is which file).
Only analysis files changed since the last run are read again (~/reforce/drops/rekordbox-phrases-cache.json): the
first run takes about a minute, later ones a few seconds.

A song is written only when its phrases can be trusted on Peter's grid: rekordbox's analysis grid (EXT PQT2) within
20 ms of the grid now (DAT PQTZ, djtools') everywhere, and every phrase start within 20 ms of a downbeat of it. Then
reforce lets the song drop only on its phrase starts instead of every 4 bars (sync/DropDetector, DropInput::startsOnly):
on Peter's 22 reviewed songs 75 of 80 drops are phrase starts (the 5 others on songs that fail this check).

Format (as ~/reforce/phrases.json, sync/PhraseRestarts reads both): {"version": 1, "songs": [{"artist", "title",
"song", "restarts": [s, ...], "kinds": [...]}]}: per song the artist and title rkbx_link reports and the phrase starts
in seconds of the audio file (not the first phrase, which starts the song), with rekordbox's names for them.
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import sys
import time
from multiprocessing import Pool
from pathlib import Path

import numpy as np
from pyrekordbox.anlz import AnlzFile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import drop_review as dr  # noqa: E402
import rekordbox_phrase_shift as shift  # noqa: E402

USBANLZ = Path.home() / "Library/Pioneer/rekordbox/share/PIONEER/USBANLZ"
OUT = Path.home() / "reforce" / "rekordbox-phrases.json"
CACHE = Path.home() / "reforce" / "drops" / "rekordbox-phrases-cache.json"  # per analysis folder: stamps and result
CACHE_VERSION = 3  # bump when song_phrases changes
TOL = 0.020  # s
NAMES = {1: {1: "Intro", 2: "Up", 3: "Down", 5: "Chorus", 6: "Outro"},
         2: {1: "Intro", 2: "Verse1", 3: "Verse2", 4: "Verse3", 5: "Verse4", 6: "Verse5", 7: "Verse6", 8: "Bridge",
             9: "Chorus", 10: "Outro"}}
NAMES[3] = {1: "Intro", 2: "Verse1", 3: "Verse1b", 4: "Verse1c", 5: "Verse2", 6: "Verse2b", 7: "Verse2c", 8: "Bridge",
            9: "Chorus", 10: "Outro"}  # low mood


_shifts: dict | None = None  # rekordbox_phrase_shift.py's record (read once per process)


def song_phrases(d: str) -> dict | None:
    """One analysis folder: the file's stem, its phrase starts on the grid now, and why not if they can't be trusted."""
    try:
        dat = AnlzFile.parse_file(f"{d}/ANLZ0000.DAT")
        ext = AnlzFile.parse_file(f"{d}/ANLZ0000.EXT")
    except Exception as e:  # noqa: BLE001 - a file rekordbox is writing, or one pyrekordbox can't read
        return dict(dir=d, why=f"unreadable: {e!r}"[:200])
    if "PSSI" not in ext.tag_types or "PQT2" not in ext.tag_types or "PQTZ" not in dat.tag_types:
        return None
    stem = Path(str(dat.get("path"))).stem
    q = dat.get_tag("PQTZ")
    t, num = np.array(q.times), np.array(q.beats)
    c = ext.get_tag("PQT2").content
    n = c.entry_count
    t0, t1 = c.bpm[0].time / 1000, c.bpm[1].time / 1000
    if n < 2 or len(t) < 2 or t1 <= t0:
        return dict(stem=stem, why="no analysis grid")
    a = t0 + np.arange(n) * (t1 - t0) / (n - 1)  # rekordbox's analysis grid (constant tempo)

    def nearest(x):
        i = np.clip(np.searchsorted(t, x), 1, len(t) - 1)
        return np.where(np.abs(t[i] - x) < np.abs(t[i - 1] - x), i, i - 1)

    inside = (a >= t[0] - 0.05) & (a <= t[-1] + 0.05)
    if not inside.any() or np.abs(t[nearest(a)] - a)[inside].max() > TOL:
        return dict(stem=stem, why="rekordbox's grid differs")
    s = ext.get_tag("PSSI").content
    # Phrases rekordbox_phrase_shift.py moved onto the grid now count from its first beat, not the analysis grid's.
    global _shifts
    if _shifts is None:
        _shifts = shift.load_record()
    off = shift.shifted(d, _shifts)
    starts, kinds = [], []
    for e in s.entries[1:]:
        at = float(a[min(max(0, e.beat + off - 1), n - 1)])
        i = int(nearest(np.array([at]))[0])
        if abs(t[i] - at) > TOL or num[i] != 1:
            return dict(stem=stem, why="a phrase off the downbeats")
        starts.append(round(at, 3))
        kinds.append(NAMES.get(s.mood, {}).get(e.kind, str(e.kind)))
    return dict(stem=stem, restarts=starts, kinds=kinds)


def main(argv: list[str]) -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--songs", help="djtools Songs folder (default: as drop_review)")
    ap.add_argument("--out", default=str(OUT))
    args = ap.parse_args(argv)
    db = json.loads((dr.songs_dir(args.songs) / "database.json").read_text())
    by_stem: dict[str, list[str]] = {}
    for k, v in db.items():
        if v.get("rekordbox_local_sample"):
            by_stem.setdefault(Path(v["rekordbox_local_sample"]).stem, []).append(k)
    # Only folders whose DAT or EXT changed since the last run are read again (the cache: their stamps and results).
    dirs = sorted(os.path.dirname(p) for p in glob.glob(f"{USBANLZ}/*/*/ANLZ0000.EXT"))
    cache = dr.load_json(CACHE, {})
    if cache.get("version") != CACHE_VERSION:
        cache = {}
    old = cache.get("dirs", {})
    stamps, results, todo = {}, {}, []
    for d in dirs:
        try:
            st = [os.stat(f"{d}/ANLZ0000.{x}") for x in ("DAT", "EXT")]
        except OSError:
            continue
        stamps[d] = [x for f in st for x in (f.st_mtime_ns, f.st_size)]
        if d in old and old[d]["stamp"] == stamps[d]:
            results[d] = old[d]["r"]
        else:
            todo.append(d)
    if len(todo) > 50:
        with Pool(os.cpu_count() or 4) as pool:
            fresh = pool.map(song_phrases, todo, chunksize=50)
    else:
        fresh = [song_phrases(d) for d in todo]
    results.update(zip(todo, fresh))
    dr.save_json(CACHE, dict(version=CACHE_VERSION, dirs={
        d: dict(stamp=stamps[d], r=r) for d, r in results.items()
        if not (r and str(r.get("why", "")).startswith("unreadable"))}))  # rekordbox writing it: read again next time
    found = [r for r in results.values() if r]
    songs, why = [], {}
    for r in found:
        keys = by_stem.get(r.get("stem", ""), [])
        if "restarts" in r and len(keys) == 1:
            artist, title = dr.artist_title(keys[0])
            songs.append(dict(artist=artist, title=title, song=keys[0], restarts=r["restarts"], kinds=r["kinds"]))
            continue
        w = r.get("why") or ("not in djtools" if not keys else "two djtools songs with this file name")
        why[w] = why.get(w, 0) + 1
    songs.sort(key=lambda s: s["song"])
    out = Path(args.out)
    lines = ",\n".join(json.dumps(s, ensure_ascii=False, separators=(",", ":")) for s in songs)
    try:
        same = json.loads(out.read_text()).get("songs") == json.loads(f"[{lines}]")
    except (OSError, ValueError):
        same = False
    if same:  # unchanged: leave the file alone (reforce rereads it on every change)
        print(f"{out} unchanged: {len(songs)} songs with phrases ({len(found)} analyzed, {len(todo)} read again)")
    else:
        tmp = out.with_suffix(".tmp")
        tmp.write_text(f'{{"version":1,"made":"{time.strftime("%Y-%m-%d %H:%M")}","songs":[\n{lines}\n]}}\n')
        tmp.replace(out)  # reforce reads it when it changes: never half written
        print(f"wrote {out}: {len(songs)} songs with phrases ({len(found)} analyzed, {len(todo)} read again)")
    for w, k in sorted(why.items(), key=lambda x: -x[1]):
        print(f"  left out, {w}: {k}")


if __name__ == "__main__":
    main(sys.argv[1:])
