#!/usr/bin/env python3.11
"""Review page for the MilkDrop screening (tools/milk_screen.cpp, docs/milkdrop-design.md "Screening").

    python3.11 tools/milk_review/review.py [--dir ~/reforce/milkdrop] [--port 8421] [--reforce-port 8411] [--no-open]

Serves http://127.0.0.1:8421 (this Mac only). One row a preset: six frames from the screening, its verdict
(pass, black, static, flat, broken, slow, crashed), warnings (dark, slow-moving, heavy, missing texture, code errors)
and the numbers behind them (flash counts are shown, never a verdict). Filter by verdict, decision, warning or name.

Keep / Reject write DIR/screen/decisions.json ({"<preset>": "keep" | "reject"}). reforce's Next / Prev / Random /
Auto pick the presets you kept (reforce.MilkDrop.Pick = mine, the default) or, with Pick = passed, the screening's
passes and yours, less the ones you rejected. The control panel's preset browser (MilkDrop card) writes the same file;
after each decision reforce reads the list again (milkdrop:rescan, when it is running).
Play shows the preset in the running reforce (its control panel API on --reforce-port).

Keys: j / k or arrows move, 1 Keep, 3 Reject, 0 clear, p or Enter play in reforce.
"""
from __future__ import annotations

import argparse
import html
import json
import os
import sys
import threading
import urllib.request
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

COLUMNS = ["rel", "verdict", "warnings", "luma_med", "luma_p90", "detail_med", "motion_med", "motion_p90", "flash",
           "flash_full", "pulse", "cpu_avg", "cpu_max", "gpu_avg", "warp", "comp", "problems", "thumb"]
LOCK = threading.Lock()


def load_rows(screen: Path) -> list[dict]:
    rows = []
    tsv = screen / "screen.tsv"
    if not tsv.exists():
        return rows
    with tsv.open(encoding="utf-8", errors="replace") as f:
        header = f.readline().rstrip("\n").split("\t")
        for line in f:
            parts = line.rstrip("\n").split("\t")
            rows.append({k: (parts[i] if i < len(parts) else "") for i, k in enumerate(header)})
    return rows


def load_decisions(screen: Path) -> dict:
    try:
        return json.loads((screen / "decisions.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def save_decisions(screen: Path, d: dict) -> None:
    tmp = screen / "decisions.json.tmp"
    tmp.write_text(json.dumps(d, indent=1, sort_keys=True, ensure_ascii=False), encoding="utf-8")
    os.replace(tmp, screen / "decisions.json")


def reforce_command(port: int, command: str) -> str:
    """Sends one command to the running reforce. Returns "" or why not."""
    req = urllib.request.Request(f"http://127.0.0.1:{port}/api/command",
                                 data=json.dumps({"command": command}).encode(),
                                 headers={"Content-Type": "application/json"}, method="POST")
    try:
        with urllib.request.urlopen(req, timeout=2) as r:
            body = json.loads(r.read() or b"{}")
            return "" if body.get("ok") else body.get("error", "refused")
    except Exception as e:  # not running, wrong port, ...
        return f"reforce is not reachable on port {port} ({e.__class__.__name__})"


PAGE = r"""<!doctype html><html><head><meta charset="utf-8"><title>MilkDrop screening</title>
<style>
body{font:13px -apple-system,system-ui,sans-serif;background:#111;color:#ddd;margin:0}
header{position:sticky;top:0;background:#1b1b1b;padding:8px 12px;border-bottom:1px solid #333;z-index:2;
 display:flex;gap:10px;align-items:center;flex-wrap:wrap}
select,input{background:#222;color:#ddd;border:1px solid #444;border-radius:4px;padding:3px 6px}
#count{color:#999}
.row{display:flex;gap:12px;padding:6px 12px;border-bottom:1px solid #222;align-items:center}
.row.sel{background:#203040}
.row img{width:720px;height:68px;object-fit:cover;background:#000;flex:none}
.info{flex:1;min-width:0}
.name{font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.folder,.nums{color:#888;font-size:12px}
.chip{display:inline-block;padding:0 6px;border-radius:8px;font-size:11px;margin-right:4px;background:#333}
.v-pass{background:#1f5f2f}.v-black,.v-flat,.v-static{background:#444}
.v-broken,.v-crashed,.v-slow{background:#6a4a10}.w{background:#2a2a40}
.d-keep{outline:2px solid #3c3}.d-reject{opacity:.45}
button{background:#2a2a2a;color:#ddd;border:1px solid #444;border-radius:4px;padding:3px 8px;cursor:pointer}
button.on{background:#2f5f3f}button.off{background:#6f2f2f}
#toast{position:fixed;bottom:12px;right:12px;background:#333;padding:6px 10px;border-radius:6px;display:none}
</style></head><body>
<header>
 <b>MilkDrop screening</b>
 <select id="fv"><option value="">all verdicts</option></select>
 <select id="fd"><option value="">any decision</option><option value="none">undecided</option>
  <option value="keep">kept</option><option value="reject">rejected</option></select>
 <select id="fw"><option value="">any warning</option></select>
 <input id="fq" type="search" placeholder="name or folder">
 <span id="count"></span>
 <span style="color:#777">j/k move · 1 keep · 3 reject · 0 clear · p play</span>
</header>
<div id="list"></div><div id="toast"></div>
<script>
let rows=[], dec={}, shown=[], sel=0, limit=200;
const $=(s)=>document.querySelector(s);
const esc=(s)=>s.replace(/[&<>"]/g,(c)=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
function toast(t){const e=$('#toast');e.textContent=t;e.style.display='block';clearTimeout(e._t);e._t=setTimeout(()=>e.style.display='none',2500);}
async function load(){
  const r=await (await fetch('/rows')).json(); rows=r.rows; dec=r.decisions;
  const vs=[...new Set(rows.map(x=>x.verdict))].sort(), ws=new Set();
  rows.forEach(x=>x.warnings&&x.warnings.split(',').forEach(w=>ws.add(w)));
  for(const v of vs){const n=rows.filter(x=>x.verdict===v).length;$('#fv').insertAdjacentHTML('beforeend',`<option value="${v}">${v} (${n})</option>`);}
  for(const w of [...ws].sort())$('#fw').insertAdjacentHTML('beforeend',`<option value="${w}">${w}</option>`);
  render();
}
function filter(){
  const v=$('#fv').value,d=$('#fd').value,w=$('#fw').value,q=$('#fq').value.toLowerCase();
  shown=rows.filter(x=>(!v||x.verdict===v)&&(!w||(','+x.warnings+',').includes(','+w+','))
    &&(!q||x.rel.toLowerCase().includes(q))&&(!d||(d==='none'?!dec[x.rel]:dec[x.rel]===d)));
}
function rowHtml(x,i){
  const slash=x.rel.lastIndexOf('/'), name=x.rel.slice(slash+1), folder=x.rel.slice(0,slash);
  const d=dec[x.rel]||'';
  const warn=(x.warnings?x.warnings.split(','):[]).map(w=>`<span class="chip w">${esc(w)}</span>`).join('');
  const nums=x.luma_med?`luma ${(+x.luma_med).toFixed(2)} · motion ${(+x.motion_p90*100).toFixed(2)} · flash ${x.flash}/s (whole ${x.flash_full}) · pulse ${x.pulse}/s · cpu ${x.cpu_avg} ms`:'';
  return `<div class="row ${i===sel?'sel':''} ${d?'d-'+d:''}" data-i="${i}">
   ${x.thumb?`<img loading="lazy" src="/thumbs/${x.thumb}">`:'<img>'}
   <div class="info"><div class="name">${esc(name)}</div><div class="folder">${esc(folder)}</div>
    <div><span class="chip v-${x.verdict}">${x.verdict}</span>${warn}</div>
    <div class="nums">${nums}${x.problems?' · '+esc(x.problems):''}</div></div>
   <div><button class="${d==='keep'?'on':''}" data-a="keep">Keep</button>
    <button class="${d==='reject'?'off':''}" data-a="reject">Reject</button>
    <button data-a="play">Play</button></div></div>`;
}
function render(){
  filter(); sel=Math.min(sel,Math.max(0,shown.length-1));
  const n=Math.min(shown.length,limit);
  $('#list').innerHTML=shown.slice(0,n).map(rowHtml).join('')+(shown.length>n?'<div class="row" id="more">… more (scroll)</div>':'');
  const kept=Object.values(dec).filter(x=>x==='keep').length, rej=Object.values(dec).filter(x=>x==='reject').length;
  $('#count').textContent=`${shown.length} shown · ${kept} kept · ${rej} rejected`;
}
function rerow(i){const el=document.querySelector(`.row[data-i="${i}"]`);if(el)el.outerHTML=rowHtml(shown[i],i);}
async function decide(i,d){
  const x=shown[i]; if(!x)return;
  const r=await (await fetch('/decide',{method:'POST',body:JSON.stringify({rel:x.rel,decision:d})})).json();
  if(d)dec[x.rel]=d; else delete dec[x.rel];
  if(r.note)toast(r.note);
  rerow(i);
}
async function play(i){
  const x=shown[i]; if(!x)return;
  const r=await (await fetch('/play',{method:'POST',body:JSON.stringify({rel:x.rel})})).json();
  toast(r.error||('playing '+x.rel.slice(x.rel.lastIndexOf('/')+1)));
}
function select(i){const old=sel;sel=Math.max(0,Math.min(shown.length-1,i));rerow(old);rerow(sel);
  const el=document.querySelector(`.row[data-i="${sel}"]`);if(el)el.scrollIntoView({block:'nearest'});
  if(sel>=limit-5){limit+=200;render();}}
$('#list').addEventListener('click',(e)=>{
  const row=e.target.closest('.row[data-i]'); if(!row)return; const i=+row.dataset.i;
  const a=e.target.dataset.a;
  if(a==='play')play(i); else if(a)decide(i,(dec[shown[i].rel]===a)?'':a); else select(i);
});
for(const id of ['fv','fd','fw'])$('#'+id).addEventListener('change',()=>{sel=0;limit=200;render();});
$('#fq').addEventListener('input',()=>{sel=0;limit=200;render();});
window.addEventListener('scroll',()=>{if(innerHeight+scrollY>document.body.offsetHeight-800&&limit<shown.length){limit+=200;render();}});
document.addEventListener('keydown',(e)=>{
  if(e.target.tagName==='INPUT')return;
  if(e.key==='j'||e.key==='ArrowDown'){select(sel+1);e.preventDefault();}
  else if(e.key==='k'||e.key==='ArrowUp'){select(sel-1);e.preventDefault();}
  else if(e.key==='1')decide(sel,'keep'); else if(e.key==='3')decide(sel,'reject'); else if(e.key==='0')decide(sel,'');
  else if(e.key==='p'||e.key==='Enter')play(sel);
});
load();
</script></body></html>"""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dir", default=str(Path.home() / "reforce/milkdrop"))
    ap.add_argument("--port", type=int, default=8421)
    ap.add_argument("--reforce-port", type=int, default=8411)
    ap.add_argument("--no-open", action="store_true")
    args = ap.parse_args()
    screen = Path(args.dir).expanduser() / "screen"
    if not (screen / "screen.tsv").exists():
        print(f"no screening in {screen} (run reforce-milk-screen first)", file=sys.stderr)
        return 1

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def send(self, code: int, body: bytes, ctype: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def json(self, obj) -> None:
            self.send(200, json.dumps(obj, ensure_ascii=False).encode(), "application/json")

        def body(self) -> dict:
            n = int(self.headers.get("Content-Length") or 0)
            try:
                return json.loads(self.rfile.read(n) or b"{}")
            except ValueError:
                return {}

        def do_GET(self):
            if self.path == "/":
                return self.send(200, PAGE.encode(), "text/html; charset=utf-8")
            if self.path == "/rows":
                with LOCK:
                    return self.json({"rows": load_rows(screen), "decisions": load_decisions(screen)})
            if self.path.startswith("/thumbs/"):
                name = os.path.basename(self.path[len("/thumbs/"):])
                f = screen / "thumbs" / name
                if f.suffix == ".png" and f.is_file():
                    return self.send(200, f.read_bytes(), "image/png")
            self.send(404, b"not found", "text/plain")

        def do_POST(self):
            b = self.body()
            rel = str(b.get("rel", ""))
            if self.path == "/decide":
                d = b.get("decision", "")
                if d not in ("", "keep", "reject") or not rel:
                    return self.send(400, b"bad decision", "text/plain")
                with LOCK:
                    decisions = load_decisions(screen)
                    if d:
                        decisions[rel] = d
                    else:
                        decisions.pop(rel, None)
                    save_decisions(screen, decisions)
                err = reforce_command(args.reforce_port, "milkdrop:rescan")
                return self.json({"ok": True, "note": "" if not err else ""})
            if self.path == "/play":
                err = reforce_command(args.reforce_port, "milkdrop:play:" + rel)
                return self.json({"ok": not err, "error": err})
            self.send(404, b"not found", "text/plain")

    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    url = f"http://127.0.0.1:{args.port}/"
    print(f"MilkDrop screening review: {url}  (Ctrl-C to stop)")
    if not args.no_open:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
