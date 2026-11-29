"""Reading RFMOVES2 files back (tools/video_import); writing is tools/aist_import/build_moves.write."""
import struct
from pathlib import Path
import numpy as np


def read_moves(path):
    """Moves file -> list of dicts (id, label, genre, kind, bpm, beats, spb, turns, samples (beats*spb, C), names)."""
    b = Path(path).read_bytes()
    assert b[:8] == b'RFMOVES2'
    p = 8
    C = struct.unpack_from('<I', b, p)[0]; p += 4
    names = []
    for _ in range(C):
        L = b[p]; names.append(b[p + 1:p + 1 + L].decode()); p += 1 + L
    bits = list(b[p:p + C]); p += C
    n = struct.unpack_from('<I', b, p)[0]; p += 4
    out = []
    for _ in range(n):
        L = b[p]; mid = b[p + 1:p + 1 + L].decode(); p += 1 + L
        L = b[p]; label = b[p + 1:p + 1 + L].decode(); p += 1 + L
        genre = b[p:p + 2].decode(); p += 2
        kind, bpm, beats, spb, turns = struct.unpack_from('<BHHHh', b, p); p += 9
        mm = np.frombuffer(b, '<f4', 2 * C, p).reshape(C, 2); p += 8 * C
        dt = np.dtype([(f'c{c}', '<u2' if bits[c] == 16 else 'u1') for c in range(C)])
        rec = np.frombuffer(b, dt, beats * spb, p); p += dt.itemsize * beats * spb
        s = np.stack([rec[f'c{c}'].astype(np.float64) / ((1 << bits[c]) - 1) * (mm[c, 1] - mm[c, 0]) + mm[c, 0]
                      for c in range(C)], -1)
        out.append(dict(id=mid, label=label, genre=genre, kind=kind, bpm=bpm, beats=beats, spb=spb, turns=turns,
                        samples=s, names=names))
    return out
