# Kaleidoscope (`Mesh="kaleido"`, exploration, Peter 2026-12-05)

Peter: "I'd also like to explore kaleidoscope rendering." One idea from the Ruby Heart (a faceted ruby glass heart
refracting the visuals, docs/3d-design.md "Ruby"): look at the whole picture through the table of a giant cut gem, so
the visuals break into repeating faceted copies. Built as an object (a solid, like Shatter and the Ruby Heart), so it is
started from the Objects card (Overlay group), a Theme or `switch:object:NAME`, and fades in and out like any object.

Content (reforce.Solid.package, Overlay group):

| Scene | What |
|---|---|
| Kaleidoscope Mirror | Two mirrors, six wedge pairs round the middle (12 pieces). |
| Kaleidoscope Triangle | Three mirrors: a toy kaleidoscope's triangle tube, the triangle mirrored over the whole frame (rows of six-fold stars, no middle). |

Kaleidoscope Gem (the whole frame through a clear round brilliant) and Kaleidoscope Ruby (a ruby disc over the middle)
were removed 2026-12-06 (Peter); `Kind gem` stays for scenes of your own.

Keys: docs/scene-format.md §5.7 "Kaleido".

## Options considered

1. **A mirror kaleidoscope pass over the visuals** (built: Kind mirror). N mirrored wedges round the middle, or the three
   mirror triangle tube (no singular middle, tiles the whole 16:9 frame evenly). Cheapest, reads instantly on a stream,
   works with anything under it (G-Force visuals, movies, color sprites).
2. **A gem table kaleidoscope** (built: Kind gem). The pavilion facets under the table act as mirrors (the classic
   wedge fold, with a second mirror in the lower girdle facets near the rim); the crown facets over them (table, stars,
   kites, upper girdle facets) each shift their view by their tilt, so the copies break up facet by facet. Facet edges
   catch the light, colors split by how far they bend (dispersion), facets flash as the stone turns past three lights,
   a few glint on each beat, a colored stone absorbs along a path that is longer in the outer facets. Closest to the
   Ruby Heart idea, more "jewel" than "toy".
3. **A limited-size disc vs the whole frame.** Not a separate mode: `Size` (frame heights; 0 = whole frame) turns
   either kind into a disc over the visuals (an eyepiece with a dark tube rim, or the stone's girdle with a soft
   shadow). (The removed Kaleidoscope Ruby was the disc version of the gem.)
4. **A G-Force FlowField** (not built). The expression language can fold the angle (`srcR = r`, `srcT` = the angle
   mod a wedge, mirrored with `abs`), and G-Force has fields like that. But a FlowField is a feedback warp on the
   intensity buffer, not a view: the fold feeds back into itself and turns the visuals symmetric over a few frames
   rather than mirroring what is there, it cannot move (FlowFields have no time or beat), and it does not touch
   movies, color sprites or anything drawn after the feedback. Worth keeping in mind as a look of its own, not as the
   kaleidoscope.

A post effect in the Look card / `reforce.*` settings was also possible (a global "kaleidoscope" switch), but an
object fits better: it can be started, faded, put in Themes and slideshows, reacts to the music through its keys, and
several variants live side by side as scene files.

## How it works

- **Engine** (`engine/Kaleido.{hpp,cpp}`): load-time settings (Kind, Mirr, Segs, Cut, Gem, Seed) and the motion. The
  turn: `Spin` rad/s integrated per step (up to 3x in a build), plus a click of `Tick` rad on each beat eased over its
  first quarter (a hand turning the tube), plus a kick of 2.4 rad on a drop settling over ~1.5 s (`Brst`; its way
  seeded, mostly with the turn). The pump: the copies swell by `Pump` on the beat and settle. A build pushes in (up to
  25 %) and ticks glints on the 16ths. A drop (SYNC_DROP: 1 at the drop, decaying over a bar) bursts the gem's facets
  apart (their shifts grow 2.5x and settle back over the bar) and flares the edges and seams. The mirrored part of
  the picture wanders (`Drft`, two seeded sines each way). Without the beat clock: 120 BPM from the start; a drop
  (Drop!) counts without the clock too. Deterministic and frame-rate independent (tested at 30 and 144 fps).
- **Pipeline** (`render/KaleidoPipeline.{hpp,cpp}`): Visualizer::colorize calls it right after the colorize pass, so
  the visuals, the color video layer and the color sprites are folded, and everything drawn later (glass puzzles,
  rain, bubbles, the Ruby Heart, the shatter pane, the camera backdrop, the dancers) stays on top, unfolded. The frame
  is copied with mips (copies smaller than the visuals are sampled at their scale), then one full-screen pass.
  Mirrored-repeat addressing: a copy reaching past the frame's edge sees the frame mirrored, never a smear.
  - mirror: the mirrors turn at .3 of the turn, the picture under them at the full turn, so the pattern blooms
    rather than just rotating. Each reflection loses 3.5 % (silvered mirrors); faint seams where mirrors meet.
  - gem: the facet layout is analytic per pixel (a half sector of the brilliant: the table edge, star, kite and upper
    girdle lines; the pavilion's main / lower girdle split at 78 % of the radius). No raymarching.
  - The fade folds the picture in: each pixel's view moves from where it is to its piece's (`amount` eased).
  - Alpha: with the Syphon alpha tracked it is folded with the picture (ColorKey 0: opaque inside the disc).
- Several kaleidoscopes may be live (each folds the result of the last), e.g. for a moment while one replaces another.

## Cost (1920x1080, M-series, test_render_kaleido.cpp; Peter's own reforce was running live at the same time)

| Variant | GPU mean (frame copy with mips included) |
|---|---|
| Mirror (2 mirrors, 6 wedge pairs) | 0.44-0.67 ms |
| Triangle (3 mirrors) | 0.47-0.64 ms |
| Gem (whole frame) | 0.61-0.69 ms |
| Ruby disc (Size .46) | 0.27-0.30 ms |

Two runs each; single frames peaked at ~2.3 ms under the shared GPU. Nothing is encoded while none is live. Resources at startup: the frame copy (BGRA8 + mips, 11 MB). No render-thread
allocations (tested).

## Tests

- `tests/test_engine_kaleido.cpp`: parsing and clamping; the beat's click, a build's faster turn and push, a drop's
  kick / burst / flare; 120 BPM without the clock, the same at 30 and 144 fps, junk; the four content scenes compile
  cleanly, follow the beat and evaluate to their settings.
- `tests/test_render_kaleido.cpp`: two mirrors mirror and repeat round the middle; three mirrors repeat on the
  triangle lattice and mirror in the triangle's edges; the gem breaks the picture up and its crown edges are lighter
  lines; a ruby disc reddens gray inside, shades just outside and leaves the rest; opacity 0 draws nothing and a little
  barely moves the picture; junk draws sanely; the cost. `REFORCE_KALEIDO_PREVIEW=DIR` writes preview images of a
  test picture.

## Open questions for Peter

- Picked 2026-12-06: Mirror and Triangle kept, the gem scenes removed.
- Music: is the beat's click (Tick) plus the drop's kick and burst the right amount, or should a drop do something
  bigger (e.g. double the wedges for a bar)?
- Not built yet: a gem disc that drifts like the Ruby Heart; a heart-shaped "stone" (the Ruby Heart's outline with
  this facet fold inside).
