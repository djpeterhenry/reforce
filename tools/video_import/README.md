# video_import

Turns videos of people dancing into reforce dance moves: a pose estimator backend (MediaPipe, SAM 3D Body, MotionBERT) -> a common
landmark format -> AIST++-style 3D keypoints on the song's beat grid -> the AIST++ importer's retargeting and loop
building (`tools/aist_import`) -> an RFMOVES2 moves file.

Its main use is a **private library** of viral dances (`viral.py`). **Nothing from it is ever committed**: the
videos, landmarks, moves and the manifest (which names the dances and their sources) live in `~/reforce/viral/`,
outside the repo. Only this generic code is in the repo.

## The library

```
~/reforce/viral/
  viral.json               manifest: per dance its source URL and every setting the build needs
  sources/ID/video.mp4     the source video, SOURCE.txt (URL, creator, upload and download dates)
  cache/ID/ESTIMATOR.npz   landmarks per pose estimator (common format, landmarks.py)
  cache/ID/camera.json     the camera check of the dance's phrase (camera.py)
  models/                  estimator models (MediaPipe's pose_landmarker_heavy.task, downloaded on first use)
  viral.moves              the built moves (kind 2 = viral; genre "VI")
  build.json               the last build's report per dance (camera verdict, tempo, tracking, loop closure, ...)
  review/ID/               sheet.jpg (source vs toon), toon.mp4, a few toon frames; compare.mp4 / compare.jpg
  compare/EST/             builds with another estimator than the library's own: viral.moves, build.json, review/
~/reforce/models/          large weights and third-party model code, shared (estimators.MODELS; see below)
```

```sh
tools/video_import/run viral.py fetch                 # download what's missing (yt-dlp)
tools/video_import/run viral.py scan --only ID        # where in the video the dance is best tracked: suggests clip / cut
tools/video_import/run viral.py camera                # the camera check alone: a verdict and reasons per dance
tools/video_import/run viral.py track --estimator NAME   # landmarks only (the slow part with a heavy model)
tools/video_import/run viral.py build                 # every dance -> ~/reforce/viral/viral.moves
tools/video_import/run viral.py build --estimator NAME [--no-camera]   # -> ~/reforce/viral/compare/NAME/
tools/video_import/run viral.py review [--only ID] [--estimator NAME] [--human 0]   # toon renders (reforce --background)
tools/video_import/run viral.py compare [--only ID]  # review/ID/compare.mp4 + .jpg: source and every estimator's toon
tools/video_import/run viral.py all                   # fetch, build, review
```

A build with the library's own estimator (manifest `"estimator"`, default `sam3d_smooth` since 2026-11-28; was `mediapipe`) writes the library; any other
estimator builds into `compare/EST/` and leaves the library alone, so backends can be compared side by side
(`compare` lines up the source phrase, retimed to the renders' 125 BPM, with each estimator's toon).

`--lib DIR` uses another library folder. `run` makes `.venv` on first use (requirements.txt).

### Manifest entry

```json
{"id": "mydance", "name": "My Dance", "song": "Artist - Title", "bpm": 128,
 "source": {"url": "https://www.youtube.com/watch?v=..."},
 "clip": {"start": 23, "end": 33.5},      // seconds of the video to track
 "person": "auto",                        // "auto" (biggest, most central), "single", or k-th from the left
 "mirror": false,                         // mirrored tutorials ("mirror mode"): true gives the real choreography
 "beat": {"mode": "audio", "nudge": 0.0}, // audio: the clip's own audio (bpm above is the hint / fallback);
                                          // manual: {"mode": "manual", "bpm": 128, "first_beat": 12.34}
 "beat_scale": 1,                         // 2: double time (each song beat is two of reforce's), 0.5: half
 "cut": {"time": 25.0},                   // bar 1 of the move: a time (snapped to the beat grid) or {"beat": n}
 "beats": 16, "repeats": 1,               // length; repeats > 1 averages that many identical takes in a row
 "loop": true,                            // false: a one-shot
 "facing": "front",                       // hold the heading (default) or "track" it (turning dances)
 "depth_gain": 1.0,                       // > 1 undoes the tracker's squashed reach towards the camera
 "legs": "auto",                          // "stand" when the feet are out of frame (auto: seen under 30 %)
 "root": "image", "contact": true, "untwist": true,
 "camera": "ok",                          // build it even if the camera check rejects it (checked by eye)
 "notes": "..."}
```

## Camera check (camera.py)

Every build first checks the dance's phrase (from the cut, beats x repeats at the manifest's bpm, the last quarter
beat left out) for a moving camera, cached in `cache/ID/camera.json`. Verdicts: **ok**, **flag** (some movement:
check the review), **reject** (the dance is left out of the build, with the reason in build.json; `"camera": "ok"` in
the manifest overrides; `--no-camera` builds everything, for comparisons), **unknown** (can't tell).

- Shot cuts: the HSV color histogram of a frame against the previous one (correlation below 0.55, or below 0.8 with
  more than half the background points lost). A cut only counts if the followed person's size changes by more than
  12 % or their hips move by more than half a torso across it; else it was graphics changing (a lyric card, a flash).
- Camera motion: background corners (the person's box and a margin left out) followed with Lucas-Kanade optical
  flow at up to 15 frames a second, 480 pixels wide, forward-backward checked; a similarity transform fitted with
  RANSAC (other people moving count as outliers), trusted only with 30+ agreeing points spread over 40 % of the
  width and 30 % of the height; chained over the phrase.
- Plain backdrops (a green screen keyed to white, a blank wall: under 3 % of the backdrop has lasting texture): the
  only "background" is graphics laid over the video, so pan / zoom / turn / shake aren't judged (**unknown**; cuts
  still are). Limitation: a digital zoom on a plain backdrop goes unseen (the Floss source zooms out just as its
  phrase starts).

| measure | flag | reject |
|---|---|---|
| cuts in the phrase | - | 1 |
| pan: largest drift of the view from the start | 5 % of the width | 12 % |
| zoom: largest scale change from the start | 6 % | 15 % |
| turn: largest rotation | 2 degrees | 5 degrees |
| shake: RMS of the frame-to-frame shift minus its 0.5 s mean | 0.25 % of the width | 0.6 % |

## Pose estimators (swappable)

`estimators/` holds the backends; each turns a frame into candidate bodies in the common joint layout
(`landmarks.JOINTS`: COCO-17 in order, then heels and toes). `estimators.run` does the rest the same way for every
backend: follows one person through the clip (the first pick by size and centrality or position, then the nearest
of a similar size; re-picked after a cut) and writes the common format (`landmarks.py`: world meters about the hips,
x right / y up / z towards the camera, image positions, per-joint confidence including "inside the frame").

Two kinds of backend: per frame (`Backend.frame(rgb, t_ms)`, MediaPipe) and whole clip (`run_clip(video, ...,
prior)`: models that look at many frames together, and backends built on another backend's track; `prior(name)` gives
another estimator's cached landmarks of the same clip). Each dance keeps its source video and all its settings in the
manifest, so a new backend is a module, an entry in `estimators.BACKENDS` and `viral.py build --estimator NAME`.

| name | what | runs | per clip (M4 Pro) |
|---|---|---|---|
| `mediapipe` | MediaPipe Pose Landmarker heavy, per frame | CPU | 5-20 s |
| `sam3d` | Meta's SAM 3D Body (DINOv3, MHR body model), per frame, in MediaPipe's person boxes | MPS, fp32 | 0.45 s a frame: 1.5-9 min |
| `sam3d_smooth` | sam3d, single-frame glitches (> 10 cm off the local median) replaced, Savitzky-Golay over 0.2 s | CPU | seconds (after sam3d) |
| `motionbert` | MotionBERT (ICCV 2023) lifting sam3d's 2D keypoints to 3D, 243 frames at a time (temporal), test-time flip | MPS | ~5 s (after sam3d) |

Setup of the heavy ones (nothing of it in the repo; `MODELS` = `~/reforce/models`, or `$VIDEO_IMPORT_MODELS`):

```sh
tools/video_import/.venv/bin/pip install -r tools/video_import/requirements-torch.txt
git clone --depth 1 https://github.com/comfyanonymous/ComfyUI.git ~/reforce/models/thirdparty/ComfyUI
curl -L -o ~/reforce/models/sam3d_body/sam_3d_body_dinov3_bf16.safetensors \
  https://huggingface.co/Comfy-Org/sam-3d-body/resolve/main/detection/sam_3d_body_dinov3_bf16.safetensors
# MotionBERT (Apache-2.0), from huggingface.co/walterzhu/MotionBERT: lib/model/{DSTformer,drop}.py into
# ~/reforce/models/thirdparty/MotionBERT/lib/model/, checkpoint/pose3d/FT_MB_release_MB_ft_h36m/best_epoch.bin as
# ~/reforce/models/motionbert/FT_MB_release_MB_ft_h36m.bin
```

SAM 3D Body runs through ComfyUI's own reimplementation (it loads Comfy-Org's ungated repackaging of the weights,
same SAM License; Meta's `facebook/sam-3d-body-dinov3` on Hugging Face is gated). Its MHR forward kinematics wants
float64, which MPS hasn't: the backend runs that step on the CPU. Meta's own repo (detectron2, CUDA-minded) isn't
needed.

Not tried, and why: WHAM, TRAM, GVHMR, TokenHMR, CameraHMR, PromptHMR, 4DHumans all output SMPL / SMPL-X and need the
SMPL body model files, which are behind a registration and license at smpl.is.tue.mpg.de (and most assume CUDA);
SAM-Body4D (temporal SAM 3D Body) is CUDA-only.

## The pipeline (pipeline.py)

1. `keypoints()`: whole frames without the person bridged (up to 0.6 s); joints the tracker wasn't sure of (hidden,
   out of frame) bridged relative to the hips; visibility-weighted smoothing; gravity from the median spine;
   optional depth gain; constant bone lengths; travel from the hips' image position and size (only when hips and feet
   are in frame, else on the spot); 60 fps; **feet planted** (heel / toe within 4 cm of the floor and slower than
   35 cm/s = contact: the foot keeps its place, sole on the floor).
2. `beat_grid()`: librosa's beat tracker on the clip's own audio (only the clip's window: tutorials change music), a
   steady grid fitted to its beats with outliers dropped, the octave nearest the manifest's bpm; the manifest's bpm /
   first beat when there is no usable audio or it disagrees by more than 6 %; `nudge` either way.
3. `phrase()`: the move cut from the grid (bar 1 = the cut beat), warped onto an even grid (the source's own beat
   times), one beat past the end for the loop seam; `repeats` takes aligned (facing, spot, a quarter-beat shift) and
   averaged (only for identical takes: a dance that alternates sides must not be averaged).
4. `make_move()`: aist_import's `retarget`, the median chest / head twist taken off (MediaPipe's depth bias), the
   heading held (`facing`), `make_loop` (2-beat seam), `repair`, the `usable` check (reported, not enforced).

## Other tools

- `estimate.py`: one video -> landmarks, any backend (trying clips by hand).
- `movesfile.py`: reads RFMOVES2 files back.

Findings from the first investigation (2026-11-27): MediaPipe can't read our cartoon dancers (a render -> estimate
round trip fails), so there is no cheap ground truth; on real dancers the estimates disagree with their own mirror
image by ~9 cm per joint (mostly depth).

Findings of the estimator comparison (2026-11-27, `armstats.py`, `viral.py compare`; the details in the private
report): on the 13 library dances SAM 3D Body, its smoothed variant and MotionBERT come out close to MediaPipe on the
toon; none of them bends arms more than the 2D image allows, and the retarget keeps the reach (hand channels at full
arm length where the source arm is straight). The temporal ones cut the wrists' jitter (median acceleration) 2-5x
(sam3d) and 5-15x (sam3d_smooth, motionbert), depth jitter most. What mutes big arm shapes is the toon: its straight
arm up reaches 0.235 above the shoulder, the head's center sits 0.385 above it (head radius 0.18, wide shoulders), so
hands above the head (a fifth to a third of the phrase in Whip, Macarena, Cupid, Say So, APT., Blinding Lights) end at
head height, pushed aside by the head avoidance.
