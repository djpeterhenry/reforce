"""A private library of dance moves made from videos (tools/video_import). Everything lives outside the repo:

    LIB/viral.json                 the manifest: per dance its source and every setting the build needs
    LIB/sources/ID/video.mp4       the source video (downloaded by `fetch`), SOURCE.txt (URL, creator, dates)
    LIB/cache/ID/ESTIMATOR.npz     landmarks (landmarks.py format), per estimator; remade when the clip settings change
    LIB/viral.moves                the built moves (RFMOVES2, kind 2 = viral)
    LIB/review/ID/                 contact sheet, overlay, toon render (`review`)
    LIB/build.json                 the last build's report per dance

    tools/video_import/run viral.py fetch  [--lib ~/reforce/viral] [--only a,b]
    tools/video_import/run viral.py build  [--estimator sam3d_smooth] [--only a,b] [--force]
    tools/video_import/run viral.py review [--only a,b]
    tools/video_import/run viral.py all    (fetch what's missing, build, review)

Rebuilding the whole library with another pose estimator later is `viral.py build --estimator NAME` (estimators/).

Manifest entry (only id, name and source.url are required; the rest has defaults):
  {"id": "mydance", "name": "My Dance", "song": "Artist - Title", "bpm": 128,
   "source": {"url": "https://...", "creator": "...", "title": "...", "note": "..."},
   "clip": {"start": 0, "end": null},          seconds of the video to track (keep it short: speed, other people)
   "person": "auto",                           "auto" (biggest, most central), "single", or k-th from the left
   "mirror": false,                            the dance as performed, or mirrored (tutorials facing you)
   "beat": {"mode": "audio", "bpm": 140, "first_beat": 0.0, "nudge": 0.0},   audio: from the clip, bpm a hint;
                                               manual: bpm and first_beat as given
   "beat_scale": 1,                            2: double time (each song beat is two of reforce's), 0.5 half
   "cut": {"time": 12.3},                      bar 1 of the move: a time (snapped to the beat grid) or {"beat": n}
   "beats": 16, "repeats": 1,                  the move's length; repeats > 1 averages that many takes in a row
   "loop": true,                               loops (false: a one-shot, played once)
   "legs": "auto",                             "stand": standing legs (upper-body clips; auto when feet unseen)
   "facing": "front", "depth_gain": 1.0,       hold the heading / "track" it; stretch reach towards the camera
   "root": "image", "contact": true,           travel from the image or on the spot; feet planted
   "notes": "..."}
"""
import argparse, json, hashlib, sys, subprocess, shutil, time, datetime, wave, struct
from pathlib import Path
import numpy as np

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path[:0] = [str(HERE), str(HERE.parent / 'aist_import')]
import landmarks as lmk          # noqa: E402
import estimators                # noqa: E402
import pipeline as pl            # noqa: E402

REFORCE = '/Applications/reforce.app/Contents/MacOS/reforce'


def load_manifest(lib):
    p = lib / 'viral.json'
    m = json.loads(p.read_text())
    return m


def dances(man, only):
    ds = man['dances']
    if only:
        want = set(only.split(','))
        ds = [d for d in ds if d['id'] in want]
    return [d for d in ds if not d.get('disabled')] if not only else ds


def source_file(lib, d):
    folder = lib / 'sources' / d['id']
    vids = sorted(folder.glob('video.*')) if folder.exists() else []
    return vids[0] if vids else None


# --- fetch ------------------------------------------------------------------------------------------------------

def fetch(lib, d, force=False):
    import yt_dlp
    folder = lib / 'sources' / d['id']
    if source_file(lib, d) and not force: return
    folder.mkdir(parents=True, exist_ok=True)
    for f in folder.glob('video.*'): f.unlink()
    opts = {'outtmpl': str(folder / 'video.%(ext)s'), 'quiet': True, 'no_warnings': True,
            'format': 'bv*[height<=720][ext=mp4]+ba[ext=m4a]/b[height<=720][ext=mp4]/bv*[height<=720]+ba/b',
            'merge_output_format': 'mp4', 'noplaylist': True, 'noprogress': True}
    with yt_dlp.YoutubeDL(opts) as y:
        info = y.extract_info(d['source']['url'], download=True)
    src = d['source']
    lines = [f"url: {src['url']}",
             f"title: {info.get('title', '')}",
             f"creator: {info.get('uploader') or info.get('channel') or src.get('creator', '')}",
             f"uploaded: {info.get('upload_date', '')}",
             f"downloaded: {datetime.date.today().isoformat()}",
             f"duration: {info.get('duration', '')} s",
             'private use only; never commit']
    (folder / 'SOURCE.txt').write_text('\n'.join(lines) + '\n')
    print(f"{d['id']}: {source_file(lib, d).name} ({info.get('duration')} s, {info.get('uploader')})")


# --- build ------------------------------------------------------------------------------------------------------

def clip_key(d, est):
    c = d.get('clip', {})
    return hashlib.sha1(json.dumps([est, c.get('start', 0), c.get('end'), str(d.get('person', 'auto')),
                                    source_file_size(d)], sort_keys=True).encode()).hexdigest()[:12]


def source_file_size(d):
    return d.get('_size', 0)


def landmarks_for(lib, d, est, force=False):
    video = source_file(lib, d)
    d['_size'] = video.stat().st_size
    key = clip_key(d, est)
    cache = lib / 'cache' / d['id'] / f'{est}.npz'
    if cache.exists() and not force:
        z = np.load(cache, allow_pickle=False)
        if 'key' in z and str(z['key']) == key: return lmk.load(cache)
    c = d.get('clip', {})
    out = estimators.run(est, video, lib / 'models', start=float(c.get('start', 0) or 0), end=c.get('end'),
                         person=d.get('person', 'auto'), log=lambda s: print('  ' + s),
                         prior=lambda name: landmarks_for(lib, d, name))
    cache.parent.mkdir(parents=True, exist_ok=True)
    lmk.save(cache, key=key, **out)
    return lmk.load(cache)


def phrase_window(d):
    """Roughly where the move is in the source (seconds): from the cut, beats x repeats at the manifest's bpm (the
    build snaps the cut to the audio's beat grid, so a little either way); the whole clip without a cut time."""
    c = d.get('clip', {})
    s0, s1 = float(c.get('start', 0) or 0), c.get('end')
    cut = d.get('cut', {})
    if 'time' not in cut or not d.get('bpm'): return s0, s1
    period = 60 / float(d['bpm']) / float(d.get('beat_scale', 1))
    a = max(s0, cut['time'] - 0.25 * period)
    b = cut['time'] + (int(d.get('beats', 16)) * int(d.get('repeats', 1)) - 0.25) * period
    return a, (min(b, s1) if s1 else b)


def camera_for(lib, d, force=False):
    """The camera check (camera.py) of the dance's clip, cached in cache/ID/camera.json."""
    import camera
    video = source_file(lib, d)
    d['_size'] = video.stat().st_size
    key = clip_key(d, ['camera', phrase_window(d)])
    path = lib / 'cache' / d['id'] / 'camera.json'
    if path.exists() and not force:
        c = json.loads(path.read_text())
        if c.get('key') == key and c.get('version') == camera.VERSION and \
                c.get('thresholds') == {k: list(v) for k, v in camera.THRESHOLDS.items()}:
            print(f"  camera: {c['verdict']}{': ' + '; '.join(c['reasons']) if c['reasons'] else ''}")
            return c
    mp = landmarks_for(lib, d, 'mediapipe')
    t0, t1 = phrase_window(d)
    out = camera.check(video, t0, t1, track=mp, log=print)
    out['key'] = key
    out['thresholds'] = {k: list(v) for k, v in camera.THRESHOLDS.items()}
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(out, indent=1))
    return out


DEFAULT_ESTIMATOR = 'sam3d_smooth'  # Peter 2026-11-28 (was mediapipe)


def library_estimator(man):
    """The library's own estimator: manifest "estimator", else DEFAULT_ESTIMATOR."""
    return man.get('estimator', DEFAULT_ESTIMATOR)


def out_dir(lib, man, est):
    """Where a build with this estimator goes: the library itself for its own estimator (manifest "estimator",
    default sam3d_smooth), else LIB/compare/EST/ (viral.moves, build.json, review/), so other backends can be built and
    reviewed side by side without touching the library."""
    return lib if est == library_estimator(man) else lib / 'compare' / est


def build_one(lib, d, est, force=False, camera_check=True):
    print(f"== {d['id']} ({d.get('name', '')})")
    video = source_file(lib, d)
    if video is None: raise SystemExit(f"{d['id']}: no source video (viral.py fetch)")
    cam = camera_for(lib, d)
    if cam['verdict'] == 'reject' and d.get('camera') != 'ok' and camera_check:
        raise SystemExit(f"camera: {'; '.join(cam['reasons'])} (\"camera\": \"ok\" in the manifest builds it anyway)")
    lm = landmarks_for(lib, d, est, force)
    k, src_t, rk = pl.keypoints(lm, mirror=d.get('mirror', False), root=d.get('root', 'image'),
                                contact=d.get('contact', True), depth_gain=float(d.get('depth_gain', 1.0)), legs=d.get('legs', 'auto'), log=lambda s: print(s))
    beat = dict(d.get('beat', {}))
    beat.setdefault('bpm', d.get('bpm'))
    grid = pl.beat_grid(video, beat, window=(float(d.get('clip', {}).get('start', 0) or 0), d.get('clip', {}).get('end')), log=lambda s: print(s))
    beats = int(d.get('beats', 16))
    kp, P, rp = pl.phrase(k, src_t, grid, d.get('cut', {'beat': 0}), beats, int(d.get('repeats', 1)),
                          float(d.get('beat_scale', 1)), log=lambda s: print(s))
    label = d.get('name', d['id'])
    m, rm = pl.make_move(kp, P, beats, d['id'], label, kind=2, genre='VI',
                         bpm=grid['bpm'] * float(d.get('beat_scale', 1)), untwist=d.get('untwist', True), facing=d.get('facing', 'front'))
    rep = dict(estimator=est, camera=dict(verdict=cam['verdict'], reasons=cam['reasons'], **cam['measures']), grid=dict(bpm=round(grid['bpm'], 2), first=round(grid['first'], 3), source=grid['source']),
               **{f'track_{a}': b for a, b in rk.items()}, **{f'phrase_{a}': b for a, b in rp.items()}, **rm)
    print(f"  {beats} beats at {grid['bpm'] * float(d.get('beat_scale', 1)):.1f} BPM from {rp['start']:.2f} s "
          f"({grid['source']} grid); closure {rm['closure']}, jumps {rm['jumps']}, usable {rm['usable']}{' (' + '; '.join(rm['why']) + ')' if rm['why'] else ''}, "
          f"found {rk['found']:.0%}, weak joints {rk['weak_joints']:.0%}, wobble {rk['bone_wobble']:.3f}")
    return m, rep


def build(lib, man, est, only, force, camera_check=True):
    import build_moves as bm
    od = out_dir(lib, man, est)
    od.mkdir(parents=True, exist_ok=True)
    out, reports = [], {}
    old = {}
    rp = od / 'build.json'
    if rp.exists(): old = json.loads(rp.read_text())
    for d in dances(man, None):
        if only and d['id'] not in only.split(','):
            continue
        try:
            t0 = time.time()
            m, rep = build_one(lib, d, est, force, camera_check)
            rep['build_seconds'] = round(time.time() - t0, 1)
            out.append(m); reports[d['id']] = rep
        except SystemExit as e:
            print(f"  {d['id']} FAILED: {e}"); reports[d['id']] = {'failed': str(e)}
    if only:  # keep the other dances' moves from the existing file
        from movesfile import read_moves
        mf = od / 'viral.moves'
        if mf.exists():
            have = {m['stem'] for m in out}
            for m in read_moves(mf):
                stem = m['id'].split(':', 1)[1].rsplit('@', 1)[0]
                if stem not in have:
                    out.append(dict(samples=m['samples'], turns=m['turns'], kind=m['kind'], label=m['label'], b0=0,
                                    beats=m['beats'], stem=stem, info=dict(genre=m['genre'], bpm=m['bpm'])))
        old.update(reports); reports = old
    order = {d['id']: i for i, d in enumerate(man['dances'])}
    out.sort(key=lambda m: order.get(m['stem'], 999))
    bm.write(od / 'viral.moves', out, prefix='viral')
    rp.write_text(json.dumps(reports, indent=1, default=float))
    print(f"{od / 'viral.moves'}: {len(out)} moves")


# --- review -----------------------------------------------------------------------------------------------------

def click_track(path, bpm=125.0, seconds=60):
    sr = 44100
    n = int(sr * seconds)
    y = np.zeros(n)
    per = 60 / bpm
    t = np.arange(int(0.12 * sr)) / sr
    kick = np.sin(2 * np.pi * (50 + 120 * np.exp(-t * 30)) * t) * np.exp(-t * 18)
    hat = np.random.default_rng(1).normal(0, 1, int(0.03 * sr)) * np.exp(-np.arange(int(0.03 * sr)) / 200)
    b = 0
    while b * per < seconds - 0.2:
        i = int(b * per * sr)
        y[i:i + len(kick)] += 0.9 * kick[: n - i]
        j = int((b + 0.5) * per * sr)
        if j + len(hat) < n: y[j:j + len(hat)] += 0.15 * hat
        b += 1
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(sr)
        w.writeframes((np.clip(y, -1, 1) * 32000).astype('<i2').tobytes())


def content_farm(lib):
    farm = lib / 'review' / '_content'
    if farm.exists(): shutil.rmtree(farm)
    (farm / 'Moves').mkdir(parents=True)
    for f in (REPO / 'content').iterdir():
        if f.name != 'Moves': (farm / f.name).symlink_to(f)
    (farm / 'Moves' / 'aist.moves').symlink_to(lib / 'viral.moves')
    return farm


def review(lib, man, only, est=None, human=None, suffix=''):
    """Renders a toon doing each built move (reforce --background): review/ID/ toon.mp4, sheet.jpg. human: the
    dancer's humanizing (reforce.Dancer.Human, 0..2; None = the app's default, 1), which among other things pulls
    each dancer's arms towards rest by up to 18 % (a personality's arm gain) and so bends straight arms; 0 shows the
    move as built. suffix: review/ID<suffix>/ (keep renders apart)."""
    est = est or library_estimator(man)
    import cv2
    from movesfile import read_moves
    if subprocess.run(['pgrep', '-x', 'reforce'], capture_output=True).returncode == 0:
        print('note: a live reforce is running; renders use --background and leave it alone')
    od = out_dir(lib, man, est)
    moves = {m['id'].split(':', 1)[1].rsplit('@', 1)[0]: m for m in read_moves(od / 'viral.moves')}
    farm = content_farm(od)
    click = od / 'review' / '_click125.wav'
    if not click.exists(): click_track(click)
    reports = json.loads((od / 'build.json').read_text()) if (od / 'build.json').exists() else {}
    for d in dances(man, only):
        if d['id'] not in moves: continue
        m = moves[d['id']]
        out = od / 'review' / (d['id'] + suffix)
        if out.exists(): shutil.rmtree(out)
        frames = out / 'frames'
        frames.mkdir(parents=True)
        secs = m['beats'] * 60 / 125 + 7.0
        nfr = int(secs * 30)
        cmd = [REFORCE, '--background', '--no-settings', '--no-ui', '--deterministic', '--fps', '30',
               '--audio-file', str(click), '--render-size', '960x540', '--render-frames', str(nfr), '--save-every', '1',
               '--out', str(frames), '--content', str(farm), '--dancer-test', 'pop',
               '--command', f"0=beatset:dancetry:{m['label']}", '--command', '0=beatset:danceheight:0.5']
        if human is not None: cmd += ['--command', f'0=beatset:dancehuman:{human}']
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0: print(d['id'], 'render failed', r.stderr[-500:]); continue
        pngs = sorted(frames.glob('frame_*.png'))
        # the toon movie
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-framerate', '30', '-i', str(frames / 'frame_%05d.png'),
                        '-pix_fmt', 'yuv420p', '-vf', 'scale=960:-2', str(out / 'toon.mp4')])
        # the source with the tracked skeleton, over the phrase
        rep = reports.get(d['id'], {})
        src = source_file(lib, d)
        t0, t1 = rep.get('phrase_start', 0), rep.get('phrase_end', 8)
        lm = lmk.load(lib / 'cache' / d['id'] / f"{rep.get('estimator', library_estimator(man))}.npz")
        src_tiles = source_tiles(src, lm, t0, t1, 8)
        # toon tiles: after the hello wave and the first bar line (about 4 s in), over one pass of the move
        beat_s = 60 / 125
        toon_t = 5.0 + np.linspace(0, m['beats'] * beat_s, 16, endpoint=False)
        toon_tiles = [cv2.imread(str(pngs[min(len(pngs) - 1, int(t * 30))])) for t in toon_t]
        sheet(src_tiles, toon_tiles, out / 'sheet.jpg', f"{d.get('name', d['id'])} ({rep.get('estimator', est)})")
        keep = {int(t * 30) for t in toon_t}
        for i, p in enumerate(pngs):
            if i not in keep: p.unlink()
        print(f"{d['id']}: {out / 'sheet.jpg'}, {out / 'toon.mp4'}")


LEAD = 2 * 4 * 60 / 125.0  # the review renders start the move two bars in (after the hello wave), at 125 BPM


def compare(lib, man, only, ests):
    """Per dance, the estimators' reviews side by side: LIB/review/ID/compare.mp4 (the source phrase retimed to the
    renders' 125 BPM and started where they start the move, so source and toons move together, then each estimator's
    toon, followed) and compare.jpg (8 moments of it, one per row)."""
    import cv2
    for d in dances(man, only):
        have = [(e, out_dir(lib, man, e) / 'review' / d['id']) for e in ests]
        have = [(e, p) for e, p in have if (p / 'toon.mp4').exists()]
        if not have: continue
        rep = json.loads((out_dir(lib, man, have[0][0]) / 'build.json').read_text()).get(d['id'], {})
        if 'phrase_start' not in rep: continue
        out = lib / 'review' / d['id']
        out.mkdir(parents=True, exist_ok=True)
        bpm = rep['grid']['bpm'] * float(d.get('beat_scale', 1))
        t0, t1 = rep['phrase_start'], rep['phrase_end']
        stretch = bpm / 125.0  # the source's seconds -> the render's
        src = source_file(lib, d)
        # the person's crop over the phrase (from the first estimator's landmarks), 3:4
        lm = lmk.load(lib / 'cache' / d['id'] / f"{have[0][0]}.npz")
        m = (lm['t'] >= t0) & (lm['t'] <= t1) & lm['valid']
        W, H = int(lm['width']), int(lm['height'])
        b = lm['box'][m]
        cy = (np.nanmin(b[:, 1]) + np.nanmax(b[:, 3])) / 2 * H
        ch = min(H, (np.nanmax(b[:, 3]) - np.nanmin(b[:, 1])) * H * 1.3)
        cx = np.nanmedian((b[:, 0] + b[:, 2]) / 2) * W
        cw = min(W, ch * 3 / 4)
        y0 = int(np.clip(cy - ch / 2, 0, H - ch)); x0 = int(np.clip(cx - cw / 2, 0, W - cw))
        dur = (t1 - t0) * stretch
        inputs = ['-ss', f'{t0:.3f}', '-t', f'{t1 - t0:.3f}', '-i', str(src)]
        filt = [f'[0:v]scale={W}:{H},crop={int(cw)}:{int(ch)}:{x0}:{y0},scale=-2:540,setpts=PTS*{stretch:.5f},'
                f'fps=30,tpad=start={int(round(LEAD * 30))}:start_mode=clone,setsar=1,'
                f"drawtext=text='source':x=8:y=8:fontsize=22:fontcolor=yellow[v0]"]
        for i, (e, p) in enumerate(have, 1):
            follow_toon(p / 'toon.mp4', p / 'toon_follow.mp4')
            inputs += ['-i', str(p / 'toon_follow.mp4')]
            filt.append(f"[{i}:v]setsar=1,drawtext=text='{e}':x=8:y=8:fontsize=22:fontcolor=yellow[v{i}]")
        filt.append(''.join(f'[v{i}]' for i in range(len(have) + 1)) + f'hstack=inputs={len(have) + 1}:shortest=1[out]')
        movie = out / 'compare.mp4'
        r = subprocess.run(['ffmpeg', '-v', 'error', '-y', *inputs, '-filter_complex', ';'.join(filt), '-map', '[out]',
                            '-t', f'{LEAD + dur + 1.0:.2f}', '-pix_fmt', 'yuv420p', '-an', str(movie)],
                           capture_output=True, text=True)
        if r.returncode != 0: print(d['id'], 'compare.mp4 failed:', r.stderr[-400:]); continue
        # the still: 8 moments over one pass of the move, a row each
        cap = cv2.VideoCapture(str(movie))
        rows = []
        for t in LEAD + np.linspace(0, dur, 8, endpoint=False) + dur / 16:
            cap.set(cv2.CAP_PROP_POS_MSEC, t * 1000)
            ok, img = cap.read()
            if not ok: continue
            img = cv2.resize(img, (img.shape[1] // 2, img.shape[0] // 2))
            cv2.putText(img, f'beat {(t - LEAD) / 60 * 125 + 1:.1f}', (img.shape[1] - 120, 20), cv2.FONT_HERSHEY_SIMPLEX,
                        0.5, (0, 255, 255), 1)
            rows.append(img)
        if rows: cv2.imwrite(str(out / 'compare.jpg'), np.vstack(rows), [cv2.IMWRITE_JPEG_QUALITY, 82])
        print(f"{d['id']}: {movie}, {out / 'compare.jpg'}")


def follow_toon(src, dst, w=405):
    """The toon render cropped to a w x height window that follows the dancer (its teal trousers: --dancer-test pop),
    so a dance that travels stays in view."""
    import cv2
    from scipy.ndimage import uniform_filter1d
    cap = cv2.VideoCapture(str(src))
    fps = cap.get(cv2.CAP_PROP_FPS) or 30
    frames, xs = [], []
    while True:
        ok, img = cap.read()
        if not ok: break
        b_, g_, r_ = [img[..., i].astype(int) for i in range(3)]
        m = (g_ > 100) & (b_ > 100) & (g_ - r_ > 60)
        x = np.nonzero(m)[1]
        xs.append(np.median(x) if len(x) > 50 else np.nan)
        frames.append(img)
    if not frames: return
    xs = np.array(xs)
    if np.isnan(xs).all(): xs[:] = frames[0].shape[1] / 2
    ok = ~np.isnan(xs)
    xs = np.interp(np.arange(len(xs)), np.nonzero(ok)[0], xs[ok])
    xs = uniform_filter1d(xs, int(fps / 2), mode='nearest')
    H, W = frames[0].shape[:2]
    tmp = dst.with_suffix('.tmp.mp4')
    vw = cv2.VideoWriter(str(tmp), cv2.VideoWriter_fourcc(*'mp4v'), fps, (w, H))
    for img, x in zip(frames, xs):
        x0 = int(np.clip(x - w / 2, 0, W - w))
        vw.write(np.ascontiguousarray(img[:, x0:x0 + w]))
    vw.release()
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', str(tmp), '-pix_fmt', 'yuv420p', str(dst)])
    tmp.unlink()


def source_tiles(video, lm, t0, t1, n):
    import cv2
    want = np.linspace(t0, t1, n, endpoint=False)
    cap = cv2.VideoCapture(str(video))
    tiles = []
    for t in want:
        cap.set(cv2.CAP_PROP_POS_MSEC, t * 1000)
        ok, img = cap.read()
        if not ok: tiles.append(None); continue
        h, w = img.shape[:2]
        i = int(np.argmin(np.abs(lm['t'] - t)))
        if lm['valid'][i]:
            p = (lm['image'][i] * [w, h]).astype(int)
            for a, b in BONES:
                cv2.line(img, tuple(p[a]), tuple(p[b]), (0, 255, 0) if a % 2 == 1 or a == 0 else (0, 140, 255),
                         max(2, w // 250))
        tiles.append(img)
    # one crop for all tiles: around where the person is over the phrase (3:4), so they are as big as the toon
    m = (lm['t'] >= t0) & (lm['t'] <= t1) & lm['valid']
    if m.any() and tiles and tiles[0] is not None:
        h, w = tiles[0].shape[:2]
        b = lm['box'][m]
        cy = (np.nanmin(b[:, 1]) + np.nanmax(b[:, 3])) / 2 * h
        ch = min(h, (np.nanmax(b[:, 3]) - np.nanmin(b[:, 1])) * h * 1.25)
        cx = np.nanmedian((b[:, 0] + b[:, 2]) / 2) * w
        cw = min(w, ch * 3 / 4)
        y0 = int(np.clip(cy - ch / 2, 0, h - ch)); x0 = int(np.clip(cx - cw / 2, 0, w - cw))
        tiles = [x[y0:y0 + int(ch), x0:x0 + int(cw)] if x is not None else None for x in tiles]
    return tiles


def scan(lib, man, only, est):
    """Where in each source video is the dance best tracked? A quick pass (6 frames a second, up to 4 people): per
    second the people found, whether the biggest is whole in frame and how much they move, and the audio's beat grid;
    then the best windows of the dance's length. Prints manifest suggestions (clip, cut); doesn't change it."""
    import cv2
    for d in dances(man, only):
        video = source_file(lib, d)
        if video is None: continue
        print(f"== {d['id']}: {video}")
        beat = dict(d.get('beat', {})); beat.setdefault('bpm', d.get('bpm'))
        try:
            grid = pl.beat_grid(video, beat, log=lambda s: print(s))
        except SystemExit as e:
            print('  no grid:', e); grid = None
        be = estimators.get(est, lib / 'models', max_people=4)
        rows = []
        prev = None
        for t, fps, rgb in estimators.read_frames(video, 0, None, max_side=640):
            if prev is not None and t - prev < 1 / 6: continue
            cands = [c for c in be.frame(rgb, int(t * 1000)) if c.conf[lmk.CORE].mean() > 0.3]
            prev = t
            if not cands: rows.append((t, 0, 0, 0, None)); continue
            big = max(cands, key=lambda c: c.height())
            whole = float(min(big.conf[[lmk.J['nose'], lmk.J['lank'], lmk.J['rank']]]) > 0.5)
            rows.append((t, len(cands), whole, big.height(), big.world))
        be.close()
        T = np.array([r[0] for r in rows]); N = np.array([r[1] for r in rows]); W = np.array([r[2] for r in rows])
        Hh = np.array([r[3] for r in rows])
        mot = np.zeros(len(rows))
        for i in range(1, len(rows)):
            if rows[i][4] is not None and rows[i - 1][4] is not None:
                mot[i] = np.linalg.norm(rows[i][4][[9, 10, 15, 16]] - rows[i - 1][4][[9, 10, 15, 16]], axis=1).mean()
        beats = int(d.get('beats', 16)) * int(d.get('repeats', 1))
        bpm = grid['bpm'] * float(d.get('beat_scale', 1)) if grid else float(d.get('bpm') or 120)
        L = beats * 60 / bpm
        print(f'  {T[-1]:.0f} s; one person {np.mean(N == 1):.0%}, several {np.mean(N > 1):.0%}, nobody '
              f'{np.mean(N == 0):.0%}; whole body {np.mean(W):.0%}; window {L:.1f} s ({beats} beats at {bpm:.1f})')
        # per-second summary line (compact)
        sec = np.floor(T).astype(int)
        line = ''
        for s in range(0, sec.max() + 1, 2):
            m = (sec >= s) & (sec < s + 2)
            if not m.any(): line += ' '; continue
            n_ = int(np.round(np.median(N[m])))
            line += '.' if n_ == 0 else ('W' if W[m].mean() > 0.7 else 'p') if n_ == 1 else str(min(n_, 9))
        print('  2 s per char (W one person whole, p one person partly, digit = people, . nobody):')
        for i in range(0, len(line), 60):
            print(f'  {2 * i:4d} s  {line[i:i + 60]}')
        # windows
        cands = []
        for t0 in np.arange(0, max(T[-1] - L, 0) + 0.01, 0.5):
            m = (T >= t0) & (T < t0 + L)
            if m.sum() < 3: continue
            single = (N[m] >= 1).mean() * (1 if d.get('person', 'auto') != 'auto' else (N[m] == 1).mean())
            score = single * W[m].mean() * min(mot[m].mean() / 0.05, 1.0) * min(Hh[m].mean() / 0.5, 1.0)
            cands.append((score, t0))
        cands.sort(reverse=True)
        picked = []
        for s, t0 in cands:
            if all(abs(t0 - p) > L for _, p in picked): picked.append((s, t0))
            if len(picked) == 3: break
        for s, t0 in picked:
            cut = t0 + 0.5
            if grid:
                per = 60 / grid['bpm'] / float(d.get('beat_scale', 1))
                cut = grid['first'] + np.ceil((t0 + 0.3 - grid['first']) / per) * per
            print(f'  window {t0:6.1f}-{t0 + L:6.1f} s  score {s:.2f}  -> "clip": {{"start": {max(0, t0 - 1):.1f}, '
                  f'"end": {t0 + L + 2.5:.1f}}}, "cut": {{"time": {cut:.2f}}}')


BONES = [(5, 6), (5, 7), (7, 9), (6, 8), (8, 10), (5, 11), (6, 12), (11, 12), (11, 13), (13, 15), (12, 14),
         (14, 16), (15, 17), (15, 19), (16, 18), (16, 20), (0, 3), (0, 4)]


def sheet(src, toon, path, title):
    import cv2
    H = 300

    def fit(img, crop_dancer=False):
        if img is None: return np.zeros((H, H * 9 // 16, 3), np.uint8)
        if crop_dancer:  # the toon: centered on its trousers (--dancer-test pop always wears teal)
            b_, g_, r_ = [img[..., i].astype(int) for i in range(3)]  # the test dancer's teal trousers
            g = (g_ > 100) & (b_ > 100) & (g_ - r_ > 60)
            ys, xs = np.nonzero(g)
            if len(xs):
                cx = int(np.median(xs)); w = img.shape[0] * 3 // 4
                x0 = int(np.clip(cx - w // 2, 0, img.shape[1] - w))
                img = img[:, x0:x0 + w]
        h, w = img.shape[:2]
        return cv2.resize(img, (int(w * H / h), H))
    a = [fit(x) for x in src]; b = [fit(x, True) for x in toon]
    b1, b2 = b[:len(b) // 2], b[len(b) // 2:]
    wa = sum(x.shape[1] for x in a); wb = max(sum(x.shape[1] for x in b1), sum(x.shape[1] for x in b2))
    W = max(wa, wb)
    rows = []
    for r in (a, b1, b2):
        row = np.hstack(r)
        rows.append(np.pad(row, ((0, 0), (0, W - row.shape[1]), (0, 0))))
    top = np.zeros((30, W, 3), np.uint8)
    cv2.putText(top, f'{title}: source (top: the phrase, 8 steps) / toon (2 rows: one pass, 16 steps; phase not aligned)', (8, 21),
                cv2.FONT_HERSHEY_SIMPLEX, 0.6, (255, 255, 255), 1)
    cv2.imwrite(str(path), np.vstack([top] + rows), [cv2.IMWRITE_JPEG_QUALITY, 85])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cmd', choices=['fetch', 'scan', 'track', 'camera', 'build', 'review', 'compare', 'all'])
    ap.add_argument('--lib', default=str(Path.home() / 'reforce' / 'viral'))
    ap.add_argument('--only', default='')
    ap.add_argument('--estimator', default=None, help='default: the library estimator (manifest "estimator", else sam3d_smooth)')
    ap.add_argument('--force', action='store_true', help='fetch / track again even if cached')
    ap.add_argument('--human', type=float, default=None, help='review: the dancer humanizing 0..2 (0: the move as built)')
    ap.add_argument('--suffix', default='', help='review: renders into review/ID<suffix>/')
    ap.add_argument('--no-camera', action='store_true', help="build even what the camera check rejects (comparisons)")
    ap.add_argument('--estimators', default='mediapipe,sam3d,sam3d_smooth,motionbert', help='compare: which builds')
    a = ap.parse_args()
    lib = Path(a.lib).expanduser()
    man = load_manifest(lib)
    a.estimator = a.estimator or library_estimator(man)
    if a.cmd in ('fetch', 'all'):
        for d in dances(man, a.only):
            try: fetch(lib, d, a.force and a.cmd == 'fetch')
            except Exception as e: print(f"{d['id']}: fetch failed: {e}")
    if a.cmd == 'scan':
        scan(lib, man, a.only, a.estimator)
    if a.cmd == 'camera':  # the camera check alone, every dance: verdict and reasons
        res = {}
        for d in dances(man, a.only):
            print(f"== {d['id']}")
            res[d['id']] = camera_for(lib, d, a.force)
        print(f"\n{'dance':12s} {'verdict':8s} {'pan':>6s} {'zoom':>6s} {'turn':>5s} {'shake':>6s} cuts  reasons")
        for i, c in res.items():
            m = c['measures']
            print(f"{i:12s} {c['verdict']:8s} {m.get('pan', 0):6.1%} {m.get('zoom', 0):6.1%} {m.get('turn', 0):5.1f} "
                  f"{m.get('shake', 0):6.2%} {m.get('cuts', 0):4d}  {'; '.join(c['reasons'])}")
    if a.cmd == 'track':  # landmarks only (cached per estimator): the slow part of a build, e.g. a heavy model
        for d in dances(man, a.only):
            t0 = time.time()
            print(f"== {d['id']}")
            landmarks_for(lib, d, a.estimator, a.force)
            print(f"  {a.estimator}: {time.time() - t0:.0f} s")
    if a.cmd in ('build', 'all'):
        build(lib, man, a.estimator, a.only, a.force and a.cmd == 'build', camera_check=not a.no_camera)
    if a.cmd in ('review', 'all'):
        review(lib, man, a.only, a.estimator, a.human, a.suffix)
    if a.cmd == 'compare':
        compare(lib, man, a.only, a.estimators.split(','))


if __name__ == '__main__':
    main()
