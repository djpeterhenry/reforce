#!/usr/bin/env python3.11
"""Put rekordbox's phrases back on the song after a djtools grid reload (rekordbox must be closed to write).

    tools/drop_review/rekordbox_phrase_shift.py [--song "ARTIST - TITLE" ...] [--all] [--write]

rekordbox keeps a song's phrases (EXT tag PSSI) as beat numbers counted on the grid it analyzed (EXT PQT2). After the
grid is reloaded from djtools (DAT PQTZ), rekordbox counts those numbers on Peter's grid, which often starts on another
beat: Chris Lake, Marco Lys "La Tromba (Marco Lys Rework)" starts 16 beats later (0:07.68, not 0:00), so every phrase
showed 4 bars late. This rewrites the beat numbers to count on the grid now, in place (only those bytes change), for
songs whose two grids agree (same tempo, within 20 ms everywhere) and start a whole number of beats apart.

Without --write it only shows what it would do. With --write (rekordbox closed) each changed EXT is copied first to
~/reforce/drops/rekordbox-backup/phrase-shift-STAMP/, and the shift is recorded in
~/reforce/drops/rekordbox-phrase-shift.json, which rekordbox_phrases.py reads (it then counts those songs' phrases on
the grid now, not the analysis grid). Run rekordbox_phrases.py after it.
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import shutil
import struct
import subprocess
import sys
import time
from multiprocessing import Pool
from pathlib import Path

import numpy as np
from pyrekordbox.anlz import AnlzFile

USBANLZ = Path.home() / "Library/Pioneer/rekordbox/share/PIONEER/USBANLZ"
RECORD = Path.home() / "reforce" / "drops" / "rekordbox-phrase-shift.json"
BACKUP = Path.home() / "reforce" / "drops" / "rekordbox-backup"
TOL = 0.020  # s


def ext_stamp(d: str) -> list[int]:
    st = os.stat(f"{d}/ANLZ0000.EXT")
    return [st.st_mtime_ns, st.st_size]


def load_record() -> dict:
    try:
        return json.loads(RECORD.read_text())
    except (OSError, ValueError):
        return {}


def shifted(d: str, record: dict | None = None) -> int:
    """Beats already taken off this folder's phrases by this tool (0: none, or rekordbox rewrote the file since)."""
    r = (record if record is not None else load_record()).get(str(d))
    if not r:
        return 0
    try:
        return int(r["offset"]) if r["stamp"] == ext_stamp(str(d)) else 0
    except OSError:
        return 0


def pssi_offset(data: bytes) -> int:
    """Where the PSSI tag starts in an ANLZ file's bytes (-1: none)."""
    i = struct.unpack(">I", data[4:8])[0]  # the file header's length
    while i + 12 <= len(data):
        tag, len_tag = data[i:i + 4], struct.unpack(">I", data[i + 8:i + 12])[0]
        if tag == b"PSSI":
            return i
        if len_tag <= 0:
            break
        i += len_tag
    return -1


def plan(d: str) -> dict:
    """What shifting one folder's phrases would do: offset (beats to take off), or why not."""
    dat = AnlzFile.parse_file(f"{d}/ANLZ0000.DAT")
    ext = AnlzFile.parse_file(f"{d}/ANLZ0000.EXT")
    out = dict(dir=d, stem=Path(str(dat.get("path"))).stem)
    if "PSSI" not in ext.tag_types or "PQT2" not in ext.tag_types or "PQTZ" not in dat.tag_types:
        return out | dict(why="no phrases")
    if shifted(d):
        return out | dict(why="already shifted")
    t = np.array(dat.get_tag("PQTZ").times)
    c = ext.get_tag("PQT2").content
    n, t0, t1 = c.entry_count, c.bpm[0].time / 1000, c.bpm[1].time / 1000
    if n < 2 or t1 <= t0 or len(t) < 2:
        return out | dict(why="no analysis grid")
    spb = (t1 - t0) / (n - 1)
    a = t0 + np.arange(n) * spb
    i = np.clip(np.searchsorted(t, a), 1, len(t) - 1)
    near = np.where(np.abs(t[i] - a) < np.abs(t[i - 1] - a), i, i - 1)
    inside = (a >= t[0] - 0.05) & (a <= t[-1] + 0.05)
    if not inside.any() or np.abs(t[near] - a)[inside].max() > TOL:
        return out | dict(why="the grids differ")
    off = (t[0] - t0) / spb
    if abs(off - round(off)) > 0.05:
        return out | dict(why="the grids start part of a beat apart")
    off = int(round(off))
    if off == 0:
        return out | dict(why="already on the grid")
    s = ext.get_tag("PSSI").content
    beats = [e.beat for e in s.entries]
    if any(b - off < 1 for b in beats[1:]):
        return out | dict(why="a phrase would start before the grid")
    return out | dict(offset=off, first=beats[:4])


def plan_safe(d: str) -> dict:
    try:
        return plan(d)
    except Exception as e:  # noqa: BLE001 - a file rekordbox is writing, or one pyrekordbox can't read
        return dict(dir=d, why=f"unreadable: {e!r}"[:120])


def apply(d: str, off: int, backup_dir: Path) -> None:
    """Shifts the PSSI beat numbers of folder `d` by -off in place, after a backup; checks the result."""
    p = Path(d) / "ANLZ0000.EXT"
    data = bytearray(p.read_bytes())
    i = pssi_offset(bytes(data))
    if i < 0:
        raise RuntimeError(f"{p}: no PSSI tag")
    n = struct.unpack(">H", data[i + 16:i + 18])[0]
    hdr = struct.unpack(">I", data[i + 4:i + 8])[0]  # the tag header's length (32): the entries follow
    assert struct.unpack(">I", data[i + 12:i + 16])[0] == 24, "unexpected PSSI entry size"

    def shift(pos: int, keep_one: bool = False) -> None:
        v = struct.unpack(">H", data[pos:pos + 2])[0]
        if v == 0:
            return  # unset
        struct.pack_into(">H", data, pos, max(1, v - off) if keep_one else v - off)

    shift(i + 26)  # end_beat
    for k in range(n):
        e = i + hdr + 24 * k
        shift(e + 2, keep_one=(k == 0))  # beat (the first phrase still starts the song)
        for f in (12, 14, 16, 22):  # beat_2, beat_3, beat_4, beat_fill
            shift(e + f)
    before = AnlzFile.parse_file(str(p)).get_tag("PSSI").content
    dest = backup_dir / Path(d).relative_to(USBANLZ)
    dest.mkdir(parents=True, exist_ok=True)
    shutil.copy2(p, dest / p.name)
    tmp = p.with_name("reforce-shift-" + p.name)  # (pyrekordbox goes by the extension: keep .EXT)
    tmp.write_bytes(bytes(data))
    after = AnlzFile.parse_file(str(tmp)).get_tag("PSSI").content
    ok = len(after.entries) == len(before.entries) and all(
        x.beat == (max(1, y.beat - off) if k == 0 else y.beat - off) and x.kind == y.kind
        for k, (x, y) in enumerate(zip(after.entries, before.entries)))
    if not ok:
        tmp.unlink()
        raise RuntimeError(f"{p}: the patched file does not read back as expected; left unchanged")
    os.replace(tmp, p)


def main(argv: list[str]) -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--song", action="append", default=[], help='"ARTIST - TITLE": the audio file\'s name (repeatable)')
    ap.add_argument("--all", action="store_true", help="every song whose phrases are off the grid now")
    ap.add_argument("--write", action="store_true", help="change the files (rekordbox must be closed)")
    args = ap.parse_args(argv)
    if not args.song and not args.all:
        ap.error("give --song or --all")
    if args.write and subprocess.run(["pgrep", "-x", "rekordbox"], capture_output=True).returncode == 0:
        sys.exit("rekordbox is running: quit it first (it keeps the analysis files open)")
    dirs = sorted(os.path.dirname(p) for p in glob.glob(f"{USBANLZ}/*/*/ANLZ0000.EXT"))
    if args.song:  # (the DAT's file name: PPTH, near the start of the file)
        want = [n.encode("utf-16-be") for n in args.song]
        dirs = [d for d in dirs if any(w in Path(f"{d}/ANLZ0000.DAT").read_bytes()[:4096] for w in want)]
    with Pool(os.cpu_count() or 4) as pool:
        plans = pool.map(plan_safe, dirs, chunksize=50)
    if args.song:
        plans = [p for p in plans if p.get("stem") in args.song]
    if args.song:
        missing = set(args.song) - {p.get("stem") for p in plans}
        for m in sorted(missing):
            print(f"no analysis found for {m!r}")
    todo = [p for p in plans if "offset" in p]
    why: dict[str, int] = {}
    for p in plans:
        if "why" in p:
            why[p["why"]] = why.get(p["why"], 0) + 1
            if args.song:
                print(f"{p.get('stem')}: {p['why']}")
    for p in todo[:20] if args.all else todo:
        print(f"{p['stem']}: phrases {p['offset']:+d} beats off; beat numbers {p['first']} ... -> minus {p['offset']}")
    if args.all and len(todo) > 20:
        print(f"... and {len(todo) - 20} more")
    print(f"{len(todo)} songs to shift" + "".join(f"; {k}: {v}" for k, v in sorted(why.items(), key=lambda x: -x[1])))
    if not args.write or not todo:
        if todo:
            print("(nothing written: --write to change them, rekordbox closed)")
        return
    backup_dir = BACKUP / time.strftime("phrase-shift-%Y%m%d-%H%M%S")
    record = load_record()
    done = 0
    for p in todo:
        apply(p["dir"], p["offset"], backup_dir)
        record[p["dir"]] = dict(offset=p["offset"], stamp=ext_stamp(p["dir"]), song=p["stem"])
        done += 1
        if done % 200 == 0:
            RECORD.write_text(json.dumps(record, indent=0))
    RECORD.write_text(json.dumps(record, indent=0))
    print(f"shifted {done} songs (originals in {backup_dir}); now run tools/drop_review/rekordbox_phrases.py")


if __name__ == "__main__":
    main(sys.argv[1:])
