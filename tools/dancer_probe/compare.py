#!/usr/bin/env python3.11
"""tools/dancer_probe/compare.py A.json B.json ...: feet.py --json summaries side by side (weighted by planted time)."""
import json, sys
from collections import defaultdict
def agg(path):
    d = json.load(open(path)); acc = defaultdict(lambda: defaultdict(float))
    for run in (d.values() if isinstance(d, dict) else d):
        for where, v in run["feet"].items():
            w = v["planted_s"]; a = acc[where]; a["t"] += w
            for k in ("cm_per_s", "visible_pct", "pops_per_min", "p95_cm_s"): a[k] += w * v[k]
    return {k: {m: (a[m] / a["t"] if m != "t" else a["t"]) for m in a} for k, a in acc.items()}
A = [(p, agg(p)) for p in sys.argv[1:]]
keys = sorted(set().union(*[set(a) for _, a in A]))
print(f"{'situation':34}" + "".join(f"| {p.split('/')[-1][:22]:>34} " for p, _ in A))
for k in keys:
    row = f"{k[:34]:34}"
    for _, a in A:
        v = a.get(k)
        row += f"| {v['cm_per_s']:6.2f} cm/s {v['visible_pct']:5.1f}% vis {v['pops_per_min']:5.2f} pop/min " if v else "| " + " " * 34
    print(row)
