# MilkDrop support: design sketch

Status: route B built on the milkdrop branch (see "Status on the milkdrop branch" and "The app layer"). PLAN.md #32 points here.

## Fit with reforce

MilkDrop is a cousin of G-Force: warp the previous frame, draw waves, color, present. Most of reforce carries over
as is: the Analyzer, BeatTracker, rkbx_link, the Director and slideshow, Syphon, Nanoleaf capture, the web UI, and
sprites and dancers drawn on top. What differs:

| | G-Force (reforce today) | MilkDrop |
|---|---|---|
| Feedback buffer | Single-channel intensity, colorized at the end by a ColorMap | Full RGB feedback; no palette stage |
| Warp | FlowField built **once per scene load** on a worker thread | Per-vertex equations on a ~48×36 mesh, run **every frame**, using time and audio |
| Language | G-Force expressions (`expr/` VM) | EEL2: `;` statements, `if(c,a,b)`, `loop`, `megabuf`, `q1..q32`, `above`/`sqr`/`bnot`, ... |
| Shaders | None | MilkDrop 2 presets carry HLSL warp and comp pixel shaders, plus blur1-3 passes and noise textures |

The per-vertex warp is cheap on the CPU (~2-3k vertices × a few dozen ops). The HLSL shaders are the expensive part,
and most good presets from after 2007 use them.

## Two routes

### A. Embed libprojectM (v4, LGPL-2.1, works with GPL-3.0)
- projectM renders with OpenGL 3.3 into an IOSurface-backed texture (`CGLTexImageIOSurface2D`). reforce wraps the
  same IOSurface as an `MTL::Texture`, the zero-copy pattern `video/VideoSourceMac.mm` already uses, and composites
  it as a full-color layer like the video layer.
- Audio: feed reforce's own wave data with `projectm_pcm_add_float`. Turn off projectM's preset switching so the
  Director stays in charge.
- Pros: days, not weeks; projectM's compatibility (and its HLSL conversion) is the hard-won part.
- Cons: a second GPU API, and OpenGL is deprecated on macOS (it still works on Apple silicon). There's no clean
  GPU timing hand-off between GL and Metal, so it needs a per-frame sync point. It fits poorly with deterministic
  mode and golden tests, and it limits how deeply MilkDrop can mix with G-Force scenes.

### B. Native in the Metal pipeline
- **EEL2:** a new front end compiling to the existing `expr` VM (preferred: it keeps persistent state, seeded RNG
  and diagnostics), or embed `ns-eel2` from WDL (permissive license, ARM64 JIT).
- **Warp pass:** a new `MilkPipeline`. Evaluate the per-vertex equations each frame on the CPU, upload the mesh,
  and draw it sampling the previous frame. It draws a mesh instead of reading a FlowField texture.
- **Waves and shapes:** MilkDrop's built-in wave modes, 4 custom waves and 4 custom shapes. These map onto the
  existing line and quad drawing.
- **Shaders:** translate HLSL to MSL at preset load on a worker thread, the same pattern as `startFieldBuild`.
  Options: the Thekla `hlslparser` (has an MSL backend; projectM uses a fork), or DXC → SPIR-V → SPIRV-Cross → MSL.
  The MilkDrop shader prelude (`sampler_*` names, `GetBlur1`, `_qa`..`_qh`, `rand_frame`) becomes a hand-written
  MSL header.
- Pros: one API, deterministic mode, golden tests, full control over transitions and layering.
- Cons: weeks of work; shader compatibility is a long tail.

## Recommendation: A as a trial, then B with projectM as the reference

1. **Spike (A):** projectM behind a `MilkDrop` layer, with presets in a configured folder (e.g. `~/reforce/milkdrop`).
   Like the G-Force scenes, the presets stay local and out of the repo, because preset licenses vary. Peter tries it
   live. The questions are whether MilkDrop belongs in the show, and what it costs at 1080p (measured with the 5G
   tools). About a day.
2. **If it stays (B):** build it natively in stages: EEL2, then mesh warp and waves (presets without shaders work
   here), then shaders. Use projectM the way the probes use G-Force: render the same preset and audio in both and
   compare (the `docs/parity.md` workflow). Copy MilkDrop quirks only as options, per the "match G-Force vs do it
   right" rule.

## reforce-specific ideas

- **Handoff transitions:** when switching from a G-Force scene to a MilkDrop preset, seed MilkDrop's feedback
  buffer with reforce's current frame, so the MilkDrop warp visibly takes over the G-Force image instead of a
  crossfade. Going the other way, the frame's luminance seeds the intensity buffer. Only route B does this properly.
- **Hybrids:** a G-Force WaveShape or the dancers over a MilkDrop warp; a MilkDrop comp shader as a post-effect on
  any reforce scene; a G-Force ColorMap applied to a MilkDrop frame's luminance.
- **Beat and phrase values:** presets only know `bass`/`mid`/`treb`. Expose `beat`, `bpm`, `bar_phase`, `phrase`
  and `drop` (extra variables or q values). Change presets on rekordbox phrase starts and drops.
- **Screening and curation:** collections run to ~10k+ presets, many dark, static or harsh. Render each offline for
  N seconds and auto-reject black and static ones (flashing dropped as a reject 2026-12-17). Review the rest with
  the same keep/reject tooling as the movie and drop reviews; favorites go in the web UI browser and Try menu.
- **Naming:** "MilkDrop · <name>" or MilkDrop Categories, so the slideshow can mix the two sources or keep them apart.

## MilkDrop3 and other forks (checked 2026-12-15)

MilkDrop3 (github.com/milkdrop2077/MilkDrop3) is a community fork of BeatDrop, the standalone build of Geiss's
open-sourced MilkDrop 2. It is Windows and DirectX 9 only, under a BSD license. Additions: `.milk2` double presets
(two presets shown at once; its README calls the feature unstable) and up to 16 custom waves and 16 custom shapes
instead of 4. Nothing found says libprojectM reads `.milk2`. foo_vis_milk2 (foobar2000) added `.milk2` in 0.8.0.

Peter's take: a MilkDrop 2 reimplementation basically covers it. Nearly all presets are plain `.milk`, raising the
wave/shape limit is a constant in route B, and a double preset is the same two-layer blend the handoff transitions
need.

## Status on the milkdrop branch (2026-12-15)

Route B was started directly (Peter: "start a re-implementation of milkdrop support"), in a worktree, without
touching the app yet.

- CPU side (`milk/`): the expression language, .milk reader, audio values, per-frame / per-pixel code, waves,
  shapes, motion vectors. Cream of the Crop: 72,453 code blocks, 6 fail (broken files).
- GPU side (`render/MilkPipeline`): warp mesh, feedback images (BGRA8; `--hp` for RGBA16Float), draws,
  composite, blur levels, noise and image textures.
- Shaders (`milk/MilkShader`): HLSL -> GLSL (hlslparser) -> SPIR-V (glslang) -> MSL (SPIRV-Cross), ~3 ms a
  shader plus the Metal compile. 15,894 of 15,895 corpus shaders translate and compile.
- Tools: `reforce-milk` (preset + audio file -> PNGs, `--feed` dumps the feedback image and blur1),
  `reforce-milk-shaders DIR [--metal] [--info]` (translation over a folder).
- Local data, never in the repo: presets in ~/reforce/milkdrop/cream, textures in ~/reforce/milkdrop/textures
  (projectM's texture pack), review sheets in ~/reforce/milkdrop/review.
- Checked against projectM rendering the same presets offline (a scratch harness, not in the repo): test presets
  that isolate uv, rad/ang, blur and noise match; real presets look alike.

Choices made where MilkDrop has a quirk (Peter may want to flip any):
- Noise textures keep MilkDrop's channel carry (values past 255 spill into the next channel): presets are tuned
  on that distribution.
- Blur levels come from the previous image after the warp, as MilkDrop does.
- blur min/max closer than 0.1: MilkDrop and projectM set max = avg - 0.05 (max = min, divide by zero);
  this uses avg + 0.05.
- No half-texel offsets (a Direct3D 9 artifact); projectM's composite has one, which reads the wrapped edge
  (the `halfpixel` choice: +0.5 texel in y, and projectM's quad drawn one pixel larger, scale 1/(1+1/W)).

Differences from projectM, checked one by one (2026-12-15):
- Waves: reforce read the newest 480 samples; MilkDrop and projectM read the first 480 after AlignWaves (now ported
  from MilkDrop 2.25c). Wave modes 0-7 now match in shape. Fixed: a bug, not a choice.
- Softer lines in projectM: not line smoothing (projectM turns GL_LINE_SMOOTH off for waves) but its half-pixel
  composite (below): with it reforce matches projectM's line width and brightness.
- Presets whose colors still differ ("craving 'spinach man'", "loin bowel"): their shapes pick colors with rand()
  every frame, so they differ by design. Presets that read rand_preset or random textures differ the same way.
- Blur1 is within about 4 levels of projectM (blur2/3 nearly exact). Noise: projectM keeps MilkDrop's channel carry
  too, same statistics.

## Choices (2026-12-15)

Where MilkDrop, projectM and reforce differ on purpose, the control panel's MilkDrop card has a choice
("Choices: MilkDrop vs projectM", settings reforce.MilkDrop.*, commands milkdrop:KEY:VALUE). Peter picks the
defaults, by what looks and works best (Peter 2026-12-16: "I want to prefer 'best' behavior ... between milkdrop,
projectm, and possibly bugfixing in each case"), so a choice can have a third, fixed value. Side-by-side sheets:
~/reforce/milkdrop/review/2026-12-15-choice-1..4.png, 2026-12-16-vectors/vol/wavemodes/precision.png.

| Choice | MilkDrop | projectM | reforce option | Presets affected |
|---|---|---|---|---|
| Corner hues (`hue`) | mixed in by fShader | always full | `fshader` (default) / `full` | 604 without a composite shader and fShader 0 |
| Final picture (`halfpixel`) | exact | half a pixel off: softer, the far edge bleeds in | `off` (default) / `on` | all |
| Close blur ranges (`blurrange`) | collapse to one value (a divide by zero): blur reads flat | same | `spread` (default) / `flat` | 7 |
| Feedback precision (`precision`) | 8-bit | 8-bit | `16bit` (default since 2026-12-16, RGBA16Unorm: fades reach black, smoother gradients, still capped at white) / `8bit` (a slow fade stalls at a gray floor: the GPU rounds to nearest, so 0.98 stops near 24/255; MilkDrop too) | all with decay < 1 |
| Main wave brightness (`wavealpha`) | mode 1 x1.25, mode 3 sets its own alpha, volume modulation scales it (uncapped ratio) | modulation replaces the alpha (wave_a x ratio, capped at 1), dropping the mode factors; no x1.25 | `milkdrop` (default) / `projectm` | 1,751 modulate, 285 mode 1, 209 mode 3 |
| 3D noise (`noisevol`) | noisevol_hq smoothed through the volume | slices mixed up while smoothing (a projectM bug) | `milkdrop` (default) / `projectm` | 2,182 read noisevol_hq |
| Picture edge (`wrap`) | the warp shader's sampler name decides (main/fw_main wrap, fc_main clamps); the `wrap` variable counts above 0.5 | `wrap` decides for main, fw_main and fc_main alike (pw_/pc_ keep theirs), above 0.0001 | `milkdrop` (default) / `projectm` | 2,330 with wrap off that read a wrapping main, 780 the reverse |
| Wave dots (`dots`) | custom wave dots 1 pixel, 2 from 1024 wide, +1 thick | always 1 pixel (desktop GL ignores its point size) | `milkdrop` (default) / `projectm` | 1,885 with dotted custom waves |
| Motion vectors (`vectors`) | each line shows the motion of the spot mirrored top to bottom (frame drawing has y = +1 at the bottom, the warp texture does not), at least 1/width long, threshold 0.001 | the same mirrored lines with the grid placed from the bottom, at least hypot(1.25/W, 1.25/H), threshold 0.0001 | `fixed` (default: MilkDrop's grid, length and threshold, each line showing the motion at its own spot; picked by me as best, Peter 2026-12-16 "you pick") / `milkdrop` / `projectm` | 1,242 draw them |
| Bass, mid, treble (`audio`) | left channel only, after the waves are aligned (480 samples + 96 zeros when they move), no smoothing, envelope and equalizer over 576 | both channels averaged, damped, over 480, unaligned | `fixed` (default: MilkDrop's band spectrum, but of both channels and before the alignment, which in MilkDrop zeroes the last 96 samples whenever the wave moves and so makes a steady tone read 0.6 to 1.7 frame to frame) / `milkdrop` / `projectm` | every audio-driven preset |
| Expression math (`code`) | ns-eel2 on x87 as MilkDrop sets it: single precision truncated, x/0 = inf, `%` on the magnitudes (zero divisor 0), `&`/`|`/megabuf indexes truncated, pow as C, NaN counts as "below" (above/below/equal/bnot/`!` true, min(NaN, x) NaN), if/?: true from 0.00001 | projectm-eval: double, x/0 = 0, `%` signed, floor for indexes, if/?: true when nonzero | `milkdrop` (default) / `projectm` | all with code |
| Fade (`decay`) | 8-bit: 0.99 becomes 0.988; above 1 wraps nearly to black; the warp shader's vertex color is white | min(decay, 1); the warp shader's color is the decay | `fixed` (default: MilkDrop's 8-bit steps, decay capped to 0..1 first) / `milkdrop` / `projectm` | 1,435 without a warp shader, plus those setting decay in code |
| Warp mesh (`mesh`) | each cell split bottom-right to top-left; the warp shader's `ang` is the per-pixel one; the middle row drawn in two halves (ang -pi below, +pi above) | the other diagonal, warp shader `ang` sign flipped, one sweep through all angles across the left middle row | `milkdrop` (default) / `projectm` | all with a mesh; 352 read `ang` in a warp shader |
| Picture edges (`edges`) | the video echo and textured shapes sample with the warp pass's edge mode (wrap when it wraps) | the echo always clamps, shapes always wrap | `milkdrop` (default) / `projectm` | 322 with an echo zoom below 1, textured shapes |
| Custom waves (`waves`) | samples from the middle of the 480, `sep` offsets left from right; the spectrum over 576 | from the start, `sep` ignored, spectrum over 480 | `milkdrop` (default) / `projectm` | 510 custom waves, 253 XY waves with sep |
| Colors (`colors`) | colors as Direct3D gets them: (int)(x*255) & 0xFF, so 1.5 becomes 0.49 (borders, motion vectors, shapes, custom waves); the main wave clamped to 0..1 before maximize | wrapped or clamped, unclamped main wave | `fixed` (default: every color capped to 0..1, NaN 0) / `milkdrop` / `projectm` | 3,136 set wave colors in code, 1,824 border colors |
| Shader `vol` (`vol`) | treb / 3 and treb_att / 3 (a comma-expression slip in MilkDrop) | the real average of the three bands | `projectm` (default since 2026-12-16) / `milkdrop` | 96 read vol in a shader |
| Wave modes 2, 3, 5 (`wavemodes`) | on its default canvas (the window size) not dimmed, mode 3 at the raw treble energy squared (full in practice); dimmed only on a 256/512/1024/2048-wide canvas | dimmed by canvas size buckets, mode 3 by the relative treble | `bright` (default, Peter 2026-12-16) / `dimmed` | 2,584 use modes 2, 3 or 5 |
| Preset clock (`clock`) | `time` and `frame` count from MilkDrop's start and run on across presets | same | `preset` (default since 2026-12-16: each preset from one frame in, so those dividing by the time on their first frame don't go black: 17 of the first 600 black against 40 from 0 and 14 running; also keeps single-precision code math accurate over hours) / `global` | 1,739 read `frame`, most read `time` |
| Shader math (`math`) | IEEE (0/0, normalize(0), NaN in max) | same | `fast` (default, Metal fast math) / `exact` (about 3x the shader GPU time: Lasershow at 1080p 1.0-1.2 ms against 0.3-0.4) | the few that divide by zero or make NaN |

A float feedback image was tried first and dropped: uncapped, additive draws pile up past white frame after frame
and change how presets look.

## Screening (2026-12-15)

`reforce-milk-screen ~/reforce/milkdrop --audio ~/reforce/milkdrop/screen/track.wav --start 4` renders every preset
for 16 s at 60 fps (320x180, the first 2 s skipped while it starts from black) with the screening track
(tools/milk_review/make_track.py: synthetic 124 BPM, reproducible) and writes ~/reforce/milkdrop/screen/screen.tsv
plus six thumbnails a preset. Verdicts, first match:
- broken: a shader that does not translate or compile; crashed: the worker crashed on it.
- black (90th percentile of mean luma < 0.03), static (90th percentile of frame change < 0.0015), flat (median
  spatial spread < 0.015), slow (preset code > 4 ms a frame).
- Warnings, not rejects: dark, slow-moving, heavy, missing texture, code errors.
- No flash rule (Peter 2026-12-17: "I don't want a flash rule at all"). Flashes are still measured and shown in the
  review page (WCAG 2.x general flash counting: opposing changes of relative luminance >= 0.1, darker side < 0.8,
  each within 0.1 s; `flash` the busiest ninth of the screen, `flash_full` the whole screen, `pulse` every change),
  but they never reject a preset or warn.

First full run (2026-12-15, 9,795 presets, 35 minutes): pass 3,887, flashing 5,289, black 412, flat 114, static
92, broken 1. Flashing is the big one: the median preset has 4 hard flashes a second with the 124 BPM track (eighth
notes are 4.1 a second), so the WCAG rule rejects most beat-driven presets. Counted only over the full screen, 3,507
flash more than 3 times a second. Peter chose the full-screen rule (2026-12-16); the verdicts were re-derived from
the recorded numbers (no new run): pass 5,619, flashing 3,507, black 427, flat 149, static 92, broken 1; 1,782
carry "local flashes". Presets that stopped counting as flashing can fail a later check (black, flat) instead.
Flash rule dropped (2026-12-17, Peter: "I don't want a flash rule at all"; the full-screen rule had come from a
choice between the two rules, not a wish for one): re-derived from the recorded numbers (no new run) from the
2026-12-16 re-screen (pass 5,524, flashing 3,555): pass 8,969, black 483, flat 257, static 85, broken 1.

`tools/milk_review/review.py` (http://127.0.0.1:8421) shows the thumbnails and numbers, filters by verdict and
warning, and writes Keep / Reject to ~/reforce/milkdrop/screen/decisions.json; Play shows a preset in the running
reforce. The control panel's preset browser (below) writes the same file.

## Preset browser (2026-12-17)

Peter: "I will quickly review and pass or fail a bunch of presets, and then only want to play passed ones." The
MilkDrop card (the fourth card of the top row, right of FlowField / WaveShape / ColorMap, Peter 2026-12-17; a tab on
phones; its settings in a Settings fold) has a "Browse and review" section that lists the presets (engine/MilkCatalog: the folder joined with screen.tsv and
decisions.json; GET /api/milkdrop/presets) with a screening thumbnail each (GET /api/milkdrop/thumb, the six-frame
strip for the selected one). Views: to review (no pass / fail yet, the screening's passes), my passes, my fails, all,
screening rejects; a name filter. Selecting a preset shows it in reforce at once (`milkdrop:review:NAME`: no wait for
the beat, a 0.25 s crossfade; "Show in reforce" turns it off). Pass / Fail (keys P / F, 0 clears; up / down or J / K
move) save to screen/decisions.json as keep / reject (POST /api/milkdrop/decision, then `milkdrop:decide` updates the
layer's list without a rescan) and move on to the next preset.

The scan follows linked folders (a presets folder may be a link). Browse and review's Order "shuffled" (2026-12-17,
Peter: "browse the 'to review' scenes more randomly") gives each preset a random key, kept until ↻ Shuffle, so passing
and failing never reorder the list. (Pass / Fail buttons for the preset showing were tried the same day and taken
out: Random plays only Peter's passes anyway.)

Picks by others (2026-12-17; Peter asked for an existing ranking to review in preference order, optionally). No
community ranking exists, and every Cream preset's own fRating is 5. What exists: Ryan Geiss's favorites pack of
2021-01-03 (https://www.geisswerks.com/milkdrop/favorite_presets_2021_01_03.zip, 1,715 presets, picked from Cream of
the Crop; the server refuses scripted downloads, Peter downloaded it): about 1,300 of them have Cream's text with only
fRating changed (0-4, mostly 1), so those are his ratings; the rest are byte for byte Cream's (5, unrated). And
butterchurn's curated sets (jberg/butterchurn-presets presetPackMeta.js, 472 names, 247 here). `tools/milk_review/
picks.py --geiss ZIP` writes ~/reforce/milkdrop/screen/picks.tsv (local, like the presets): tier 1 Geiss 4-3 (49
here, counting Cream's edits of the same preset), 2 Geiss 2 (154), 3 his other picks (1,254), 4 butterchurn (97). The
browser's Order "picked by others first" sorts by tier, then his rating, then folder order, and tags each row
("★ Geiss 3", "butterchurn").

reforce.MilkDrop.Pick (engine::milkPickable): `mine` (default): Next / Prev / Random / Auto pick only Peter's passes;
until he has passed one, as `passed`. `passed`: the screening's passes plus his, less his fails. `all`: every preset.
Play by name finds any preset.

## The app layer (2026-12-15)

`app/MilkLayer` puts MilkDrop over the colorized frame, before the terrain, the kaleidoscope and everything else
(the kaleidoscope folds MilkDrop too). Made on the first `milkdrop` command; until then it costs nothing.
- Presets: every .milk below ~/reforce/milkdrop (9,795 with Cream of the Crop), listed on a worker thread, in folder
  order. Shader textures come from the preset's folder, then ~/reforce/milkdrop/textures.
- Loading (file, code, shader translation, Metal compiles, images) runs on a worker thread; one at a time, the
  newest request wins.
- Two decks: a switch crossfades over Crossfade seconds, and the new preset warps on from the old one's picture
  (MilkDrop keeps the picture across presets). Coming on, the first preset starts from reforce's frame (the handoff),
  so the MilkDrop warp takes over the G-Force picture as it fades in.
- Audio: stereo, the newest 576 frames resampled to 44.1 kHz (AudioFrame::pcmStereo44: the input and file
  sources fill a stereo ring next to the mono one; MilkDrop's waves are tuned on 576 samples at 44.1 kHz).
- Canvas: the output size (render size / supersample; 1920x1080 by default), scaled linearly into the output. At
  1080p a shader-heavy preset adds about 0.4 ms GPU a frame on average.
- Commands: `milkdrop:next`, `:prev`, `:random`, `:play:NAME` (the first preset whose name contains NAME),
  `:off`, `:opacity:0..1`, `:fade:SECONDS`, `:auto:SECONDS` (a random preset every so often; 0 = off), `:rescan`,
  `:pick:passed|all` and the choices. The control panel's MilkDrop card has all of them.
- Cost at 1280x720 (M-series): frame work p99 3.8 ms, GPU p99 2.7 ms with a preset showing.

Settings are saved (reforce.MilkDrop.Opacity, Fade, Auto, Pick and the choices above; Folder sets the presets
folder).

On the beat (2026-12-16): the layer gets the beat grid each step (the beat clock, Link from rkbx_link or the
audio's, and the phrase clock) and the drops. Auto switches wait, once Auto seconds have passed, for the next
`sync` line (phrase start by default; every 8 or 4 bars counted from the phrase start (Peter 2026-12-17), bar,
beat, or any time); the next preset is loaded ahead (a standby) so it
lands on the line. Picks by hand wait for `manualsync` (beat by default; bar, or at once). Crossfades, and fading
the layer on and off, last `fadebeats` beats (4 by default; 0 = the Crossfade seconds). `ondrop:switch` (default):
with Auto on, a drop switches to the standby at once with a 0.4 s crossfade. Without a confident beat clock nothing
waits and fades take seconds. Settings reforce.MilkDrop.Sync, ManualSync, FadeBeats, OnDrop.

Melting on and off (2026-12-16, `transition`: melt by default, or fade). Coming on, the preset starts from reforce's
picture (the handoff) and keeps getting a trickle of it while it fades in (15% a frame at 60 fps times how far it
still has to go: MilkDrop/MilkPipeline::mixIn), so its warp takes reforce's picture over: its lines form in
G-Force's colors first. Going off, MilkDrop's picture (its brightest channel) is mixed into reforce's trail buffer
by how much of it is still showing (render/MilkMix::encodeValue into ScenePipeline::previousIntensity), so
G-Force's flow carries MilkDrop's shapes away in G-Force's palette; G-Force's own trails are replaced at first.
Sheets: ~/reforce/milkdrop/review/2026-12-16-melt-in.png and -melt-out.png (offline renders, Rovastar - Parallel
Universe over the startup scene, 3 s fades).

In the slideshow (2026-12-17, Director::runMilk; Peter's calls): about every reforce.MilkDrop.Slideshow.Interval
seconds (+-25%, 0 = never, the default) MilkDrop comes on for Slideshow.Duration seconds (120), on a phrase start,
melting in and out; G-Force keeps running and switching underneath. A stretch plays only Peter's passes (never the
screening's fallback) and starts only once he has passed 10; a new preset every Auto seconds, and with Auto off one
preset for the whole stretch (Peter 2026-12-17, replacing his earlier "every 30 s with Auto off": Auto means the same
everywhere). A due stretch waits while an object or movie sprite is up, and while MilkDrop is on (the slideshow's or by hand)
the slideshow starts nothing but dancers (particles, sprites and objects drawn into the picture would be hidden under
it; Peter: no object slideshow at the same time as MilkDrop). Starts by hand still go: rain, bubbles, glass,
landscapes, models in color, the kaleidoscope and the jigsaw draw over MilkDrop. Drops switch the preset, never bring
MilkDrop in. MilkDrop on by hand stays until Off (the stretches wait); Off during a stretch ends it. No energy-aware
picks (Peter: not needed). Card: Slideshow every / for, and a status line. Commands milkdrop:every / milkdrop:for.

## Over the camera (2026-12-17)

Peter: "Is there a way I could incorporate my camera into milkdrop like I do with g-force? ... color key and my tracked
outline"; "I'd like to be able to choose to disable it on certain specific presets as well as globally"; outline and
trails "give me options for both white and for preset wave color".

- **Camera key** (`reforce.MilkDrop.Key` on / off, `milkdrop:key:on|off`; on by default). MilkDrop is composited
  before the camera backdrop pass, with the alpha tracked (docs/backdrop.md). Keyed, a preset adds no opacity of its
  own (render/MilkMix: the alpha is kept by 1 - its weight, through the blend color), so the backdrop's black key
  (KeySimilarity / KeySmoothness) goes by MilkDrop's colors: its black shows the camera, as G-Force's does; the Syphon
  alpha to OBS follows the same way. It covers what was opaque under it (a ColorKey = 0 movie) by its weight. Solid:
  the old behavior, the alpha rises by the layer's weight, so the camera never shows where MilkDrop is on.
- **One preset solid**: the card's "No camera key for this preset" (the preset showing) writes
  `screen/keying.json` (`{"<rel>": "off"}`, POST /api/milkdrop/keying, then `milkdrop:keying:off|on:REL`); the
  browser list says "no camera key". A crossfade between a keyed and a solid preset mixes their alphas by weight.
- **Body in MilkDrop** (`reforce.MilkDrop.Body` white / wave / off, `milkdrop:body:...`; white by default). The Body
  tracking card's silhouette in visuals (Burn fill / outline / motion, BurnAmount) and hand trails are painted into
  each shown preset's feedback picture after its warp and draws, before the composite (MilkPipeline::encode's `body`,
  mixed towards the color by coverage), so the fresh outline shows where the camera has it and the next frames'
  warps carry and decay it, as G-Force's flow does in its trails. (First built painting before the warp: every
  preset's zoom / rotation / warp then moved the fresh outline off the camera image; Peter 2026-12-17.) `wave`: the preset's
  main wave color this frame (wave_r/g/b after the per-frame code, clamped, maximized if the preset says so;
  FrameOut::waveColor), whether or not the wave is drawn. Up to 4 hand lines a step (2 are made).
- Person in front and Show tracking needed nothing: they are in the backdrop pass, after MilkDrop.
- Tests: tests/test_render_milk.cpp (keyed / solid / crossfade alpha, the silhouette, mirror, outline, a hand line),
  test_engine_milk_catalog.cpp, test_engine_m5.cpp, test_web_server.cpp.

## Comparing with projectM (2026-12-15)

No Windows machine for MilkDrop itself, so projectM (4.x, built from source) is the reference, read against the
MilkDrop 2.25c source where the two disagree. Nothing of it is in the repo; it lives in a scratch folder:
- `pm_ref PRESET AUDIO.f32 W H FRAMES EVERY OUTDIR [TEXDIR]`: a small offscreen GL program on libprojectM, 60 fps,
  48x36 mesh, 735 stereo frames a frame from raw float32 stereo. TEXDIR must be the resolved texture folder
  (projectM does not follow the symlinked ~/reforce/milkdrop/textures).
- projectM patched for comparison only: the random values (rand_preset, rand_frame, rot, the corner hues, noise
  seeds, randNN texture picks) come from `PM_COMPARE_SEED` through a copy of `milk/CompareRandom.hpp`, the hue
  shade mixed by fShader as MilkDrop does, and projectM's first-frame blur bug fixed (below).
- `reforce-milk --compare SEED --f32 FILE` draws the same random values, starts the audio averages as projectM does
  (its first frame has dt 0) and reads the same audio. `--half-texel --flat-blur --projectm-noise
  --projectm-wave-alpha --projectm-wrap --projectm-dots --projectm-vectors --exact-math` pick projectM's side of each
  choice.
- `tools/milk_review/compare.py ~/reforce/milkdrop --pm-ref PM_REF --f32 TRACK.f32 --count 200 --out DIR` sweeps
  random presets through both, scores frames 14 and 29 exactly (mean absolute difference, 0..255) and later frames
  by statistics (feedback presets drift apart), ranks worst first in DIR/compare.tsv with a worst.png sheet, and
  flags rows where projectM failed a shader, reforce failed one or a texture was missing.

Sweep of 200 random presets with projectM's side of every choice (2026-12-15, after the fixes below): 16 flagged
(a shader or texture one side cannot use); of the other 184, the first half second is within 1 level for 40% and
within 5 for 64% (18% and 42% when this started); median score 8.0, 90th percentile 60.

Checked to match: time, frame and audio values (3 decimals), q variables and rand() (the EEL rand is MilkDrop's
MT19937 seeded 0x4141f00d, shared by all code, as in projectM), the 2D and 3D noise textures (byte for byte), the
composite (shader and fixed: exact, within 2 levels with echo and gamma), decay / zoom / rotation rounding over 120
frames (within 1 level), blur levels sampled anywhere including outside 0..1 (exact).

Fixed in reforce on the way (bugs, not choices): blur textures read uninitialized memory on the first frame;
the half-pixel shift went the wrong way in y; the fixed composite's half-pixel scale was off; main wave alpha
(now MilkDrop's rules, projectM's as the `wavealpha` choice); custom wave dots were projectM's size, and `wrap`
switched on above 0.0001 instead of MilkDrop's 0.5. (A motion vector "fix" from this pass was itself wrong and was
redone on 2026-12-16; see below.)

projectM bugs found (left out of reforce, not offered as choices):
- First frame after a load or resize: BlurTexture::Update allocates the blur textures before it remembers the bound
  framebuffer, so the shapes, waves and borders of every blur-using preset are drawn to nowhere on that frame.
  Feedback presets never recover the difference.
- GLSL pow with a negative base (e.g. a negative zoom exponent) gives NaN uv; HLSL/MilkDrop gives a number.
- GL atan2(0,0) is NaN and GL round(-2.5) is -3 (MilkDrop: 0 and -2).
- A preset function named like a GLSL built-in (`noise4`) fails to compile in projectM.
- The preset scanner skips symlinked folders.
- Motion vectors: the vertex count is not trimmed when grid points fall outside, so stale points draw (a stray
  line from the corner); the grid sits mirrored from MilkDrop's (offered as the `vectors` choice, being a look).
- The per-frame `wrap` overrides the warp shader's own sampler modes (offered as the `wrap` choice).
- Thick custom wave dots: a point size the desktop GL core profile ignores (offered as the `dots` choice).

What still differs, by design of the platforms: projectM draws motion vectors with GL line smoothing (soft 2-pixel
lines; MilkDrop's and reforce's are plain), and thin wave lines rasterize a little differently in GL and Metal. Both
are a level or two at first, but feedback presets amplify any difference (reaction-diffusion and "voronoi" warps
most). Presets whose shapes or waves draw rand() scaled by the live volume (int(rand(int(vol)))) also drift.
Line smoothing for the projectM side of `vectors` is a possible addition (approximate at best).

## Second parity pass against the MilkDrop source (2026-12-16)

projectM was the measured reference, so reforce had taken on projectM's own departures from MilkDrop. Reading
MilkDrop 2.25 (the copy in MilkDrop3), ns-eel2 and projectM 4.x side by side turned up the rows from `vectors` down
in the Choices table; each now defaults to MilkDrop with projectM's way as the choice (`reforce-milk
--projectm-audio --projectm-code --projectm-decay --projectm-mesh --projectm-edges --projectm-waves
--projectm-colors --projectm-vol`; compare.py passes them all by default; `--milkdrop-audio --milkdrop-decay
--milkdrop-colors` pick MilkDrop's exact side where reforce's fix is the default). With every projectM flag on, 40 of 40
presets render byte-identical to the build before this pass.

How MilkDrop's expression math was worked out: MilkDrop sets the FPU to 24-bit precision, round to nearest
(MungeFPCW; the D3D9 device is made without FPU_PRESERVE), and ns-eel2 switches to truncation while code runs
(GLUE_CALL_CODE, as EEL_NO_CHANGE_FPFLAGS is not defined). The x87 compare sets C0 for "below" and for NaN and the
generated code tests C0 alone, which is why NaN makes above(), below(), equal() and bnot() true. ORB - Radiation
depends on it: it computes 0/0 and resets with `if(above(difftime, 2000), 0, difftime)`.

The clock matters with MilkDrop's math: presets like `tic = min(time - tin, .1); ra = 1/tic` make inf/NaN on a
first frame at time 0, which projectm-eval hides by dividing to 0. MilkDrop's clock runs on from its start, so such
a preset never sees time 0 unless it is the first one. `reforce-milk --time0 S` and `reforce-milk-screen --time0 S`
(default 60) start the clock later to match.

Screening the first 600 presets (track.wav, start 4) before and after: black 14 -> 14, flashing 176 -> 164, flat 6
-> 8, static 1 -> 2, pass 403 -> 412. Some presets that passed now flash and some dim (the MilkDrop audio analysis
is jumpier frame to frame, and suksma - party without compromise j4 and EoS - glowsticks v2 05 go black with it).
screen.tsv was made before this pass; re-run the screening to re-derive it.

Peter's picks from the sheets (2026-12-16): wave modes bright, 16-bit feedback, the real vol, the per-preset clock;
the fixed vectors were picked as best on Peter's "you pick". `reforce-milk` and `reforce-milk-screen` default to the app's choices (16-bit in
the screener; `--hp` in reforce-milk; `--wave-dimmed`, `--milkdrop-vol`, `--milkdrop-vectors`, `--time0 60` for the
other sides); compare.py adds `--wave-dimmed --time0 0` to its projectM list.

Still open:
- Blur2 and blur3 sit about 4 and 12 px up and left at 1080p in MilkDrop by Direct3D 9's pixel rules (reasoned,
  not measured).
- Minor: without a composite shader the corner hues sit rotated 180 degrees; with video echo MilkDrop ignores a
  gamma below 1 (2 presets); `mip_y` uses the width; wave mode 0 point spacing; a preset with a shader version but
  no shader code gets a generated shader in MilkDrop (1 preset); `progress` sits at 0 when auto-switching is off (23
  presets read it); the x87 `sign`, `while` and `loop` edge cases at NaN.

## Risks

- Shader compatibility in route B: some presets will always come out a little wrong.
- Preset quality varies a lot; curation is half the work.
- Resolution: presets assume a smallish internal frame; at 4K, render small and scale up.
- Licenses: the projectM/MilkDrop code can ship with reforce; the presets can't be bundled.
