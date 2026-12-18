#!/usr/bin/env python3.11
"""Picks by others for the MilkDrop preset browser's "picked by others first" order (docs/milkdrop-design.md
"Picks by others").

    python3.11 tools/milk_review/picks.py --geiss ~/Downloads/favorite_presets_2021_01_03.zip \
        [--butterchurn presetPackMeta.js] [--dir ~/reforce/milkdrop]

Writes DIR/screen/picks.tsv: one row a preset of the folder that someone else picked
(rel, tier, source), tier 1 first:
  1  Ryan Geiss rated it 4 or 3 (his favorites pack of 2021-01-03, picked from Cream of the Crop)
  2  Geiss rated it 2
  3  Geiss picked it: rated 1 (his baseline), 0 (kept, never random), or left unrated (the file is byte for byte
     Cream's, or says 5: every Cream preset does, so a 5 is never his)
  4  in butterchurn's curated sets (jberg/butterchurn-presets presetPackMeta.js: base, extra, image, minimal, ...)
Presets are matched by name (case, punctuation and Cream's "--- Isosceles edit" suffix ignored); a name in several
folders tags each. Nothing is read from the zip but .milk text; it is never unpacked to disk.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
import unicodedata
import urllib.request
import zipfile
from pathlib import Path

BUTTERCHURN_META = "https://raw.githubusercontent.com/jberg/butterchurn-presets/master/presetPackMeta.js"


def norm(s: str) -> str:
    s = unicodedata.normalize("NFC", s).lower()
    return re.sub(r"[^a-z0-9]+", "", s)


def stripped(s: str) -> str:  # Cream's edits: "NAME --- Isosceles edit", "... edit2"
    return norm(re.sub(r"\s*-+\s*isosceles edit\s*\d*\s*$", "", s, flags=re.I))


def body(text: str) -> str:
    return re.sub(r"^fRating=.*$", "", text.replace("\r", ""), flags=re.M | re.I).strip()


def local_presets(d: Path) -> list[tuple[str, Path]]:
    out = []
    for dp, _, fs in os.walk(d):
        if Path(dp).relative_to(d).parts[:1] in (("screen",), ("review",)):
            continue
        for f in fs:
            if f.lower().endswith(".milk"):
                p = Path(dp) / f
                rel = p.relative_to(d).with_suffix("").as_posix()
                out.append((rel, p))
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--geiss", type=Path, help="Geiss's favorites zip (favorite_presets_2021_01_03.zip)")
    ap.add_argument("--butterchurn", help="presetPackMeta.js (a file, or a URL; default: GitHub)", default=BUTTERCHURN_META)
    ap.add_argument("--no-butterchurn", action="store_true")
    ap.add_argument("--dir", type=Path, default=Path.home() / "reforce" / "milkdrop")
    a = ap.parse_args()

    local = local_presets(a.dir)
    by_name: dict[str, list[tuple[str, Path]]] = {}
    for rel, p in local:
        stem = rel.rsplit("/", 1)[-1]
        for k in {norm(stem), stripped(stem)}:
            by_name.setdefault(k, []).append((rel, p))

    def find(name: str) -> list[tuple[str, Path]]:
        return by_name.get(norm(name)) or by_name.get(stripped(name)) or []

    tiers: dict[str, tuple[int, str]] = {}

    def tag(rel: str, tier: int, source: str) -> None:
        if rel not in tiers or tier < tiers[rel][0]:
            tiers[rel] = (tier, source)

    if a.geiss:
        n = unmatched = unrated = 0
        with zipfile.ZipFile(a.geiss) as z:
            for info in z.infolist():
                name = info.filename.rsplit("/", 1)[-1]
                if info.is_dir() or not name.lower().endswith(".milk"):
                    continue
                n += 1
                text = z.read(info).decode("latin-1")
                m = re.search(r"^fRating=([0-9.]+)", text, re.M | re.I)
                rating = float(m.group(1)) if m else -1
                hits = find(name[:-5])
                if not hits:
                    unmatched += 1
                for rel, p in hits:
                    ours = p.read_text(encoding="latin-1")
                    # Every Cream preset says 5: a 5 is Cream's, carried over, never Geiss's own rating.
                    left_as_is = rating >= 5 or text.replace("\r", "").strip() == ours.replace("\r", "").strip()
                    if rating >= 3 and not left_as_is:
                        tag(rel, 1, f"Geiss {rating:g}")
                    elif rating >= 2 and not left_as_is:
                        tag(rel, 2, f"Geiss {rating:g}")
                    else:
                        if left_as_is:
                            unrated += 1
                        tag(rel, 3, "Geiss" if left_as_is or rating < 0 else f"Geiss {rating:g}")
        print(f"Geiss: {n} presets, {n - unmatched} found here ({unrated} unrated), {unmatched} not in the folder")

    if not a.no_butterchurn:
        src = a.butterchurn
        if re.match(r"https?://", src):
            with urllib.request.urlopen(src, timeout=30) as r:
                text = r.read().decode("utf-8")
        else:
            text = Path(src).read_text(encoding="utf-8")
        names: set[str] = set()
        for m in re.finditer(r"(\w+Presets)\s*=\s*\[", text):
            end = text.index("\n];", m.end())
            names.update(json.loads(x) for x in re.findall(r'^\s*("(?:[^"\\]|\\.)*")\s*,?\s*$', text[m.end():end], re.M))
        found = 0
        for name in names:
            hits = find(name)
            found += bool(hits)
            for rel, _ in hits:
                tag(rel, 4, "butterchurn")
        print(f"butterchurn: {len(names)} presets, {found} found here")

    out = a.dir / "screen" / "picks.tsv"
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_suffix(".tsv.tmp")
    with tmp.open("w", encoding="utf-8") as f:
        f.write("rel\ttier\tsource\n")
        for rel in sorted(tiers, key=lambda r: (tiers[r][0], r.lower())):
            f.write(f"{rel}\t{tiers[rel][0]}\t{tiers[rel][1]}\n")
    os.replace(tmp, out)
    counts = {t: sum(1 for v in tiers.values() if v[0] == t) for t in (1, 2, 3, 4)}
    print(f"{out}: {len(tiers)} presets; tier 1 {counts[1]}, 2 {counts[2]}, 3 {counts[3]}, 4 {counts[4]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
