# Terrain (`Mesh="terrain"`, Peter 2026-12-09)

Peter: "develop a new object. I want a generative low-polygon terrain with trees and rivers and mountains that you fly
through." An endless low-poly landscape, flown through, built as an object (a solid, like the kaleidoscope), so it is
started from the Objects card (Landscapes group), the `Objects: Landscapes` theme or `switch:object:NAME`, and fades
in and out like any object. Fully procedural: no assets.

Content (reforce.Solid.package, Landscapes group, content/Categories/Object/9c Landscapes.txt):

| Scene | What |
|---|---|
| (Terrain Flight) | Natural look, high over the valleys and between the mountains, its own sky. In parentheses (Peter 2026-12-10): not in the slideshow, started by hand only. |
| (Terrain River Run) | Natural, low along the river through the bends; more lakes (`Lake .45`) and forest (`Tree 1.3`). By hand only (Peter 2026-12-10). |
| Terrain Drift Neon | `Path drift` in the neon look: the camera drifts slowly between the overview and the river (Peter 2026-12-10). In the slideshow. The Objects card's **Param** sweeps it to the palette look (`Kin2 palette`, `Styl PARAM`, below). |
| Terrain Drift Palette | The same in the palette look, `Sky 0`; **Param** sweeps it to neon. |
| (Terrain Neon) | Synthwave: dark facets under glowing magenta and cyan edges, half tinted by the ColorMap, a striped sun and stars; a little lower (`Hite 55`). |
| (Terrain Palette) | Every kind of ground in a color of the ColorMap, no sky of its own (`Sky 0`): the visuals show only in the sky. |
| (Terrain River Neon) | The river run (`Path river`, `Lake .45`, `Tree 1.3`) in the neon look (Peter 2026-12-10: "I really like the river run viewpoint"). |
| (Terrain River Palette) | The river run in the palette look, the visuals as the sky (`Sky 0`). |

The two drift scenes are in the slideshow, the four neon and palette flights and river runs by hand only for now
(Peter 2026-12-10: "Make the two drift ones non-manual (slideshow) and make the four non-drift ones manual").

Each lasts 96 bars (`PBar 96`: six phrases, about 3 minutes at 120-128 BPM, whatever `Object.Duration`; Peter
2026-12-10). All of them have `ColorKey 0` (Peter 2026-12-10: the camera backdrop showed through the neon's dark sky like clouds,
and through Palette's dark land): the land, and with its own sky the whole frame, is opaque over the camera backdrop
and in the Syphon alpha; Palette's sky (the visuals) is keyed like the visuals.

Keys: docs/scene-format.md §5.7 "Terrain". Code: engine/Terrain (the world, chunks, flight, tree models; pure C++),
engine/TerrainStream (chunks on worker threads), render/TerrainPipeline (Metal), engine/Solids (the keys),
app/VisualizerSolids (wiring). Tests: tests/test_engine_terrain.cpp, tests/test_render_terrain.cpp.

## The world (engine/Terrain)

Meters; x sideways, y up, z the way the flight goes (downstream). Everything is a pure function of the seed, so a chunk
built twice, on any thread, is the same bytes (tested).

- **The river.** A main river meanders along z (three sines of seeded wavelengths). Its water level only ever falls
  downstream: knots every 700 m, each segment's fall eased by a seeded amount (a calm stretch, or rapids at the knots);
  at a lake knot both neighboring segments are flat at the knot, where the river widens into a lake (a Gaussian bulge
  of its half width). The whole world descends slowly along z, which nobody can see.
- **The ground** is the water level, plus the channel below the water and banks rising away from it (`tanh`), plus
  relief that is never negative: rolling hills near the valley floor, ridged mountains further out (a slowly varying
  "mountain region" mask makes some stretches gorges, others open plains). Never below the water outside a channel, so
  there are no stray ponds.
- **Tributaries** join from either side every 700 m or so (seeded; never two in a row on one side; never into a lake):
  a bent two-piece path running upstream and away, carving a V-shaped valley (a smooth minimum, walls that steepen with
  the distance). Their level rises with the distance from the junction (half the main valley's bank rise), so they
  always run downhill into the river and their water stays below the banks (tested); a path that would come back to
  the river or run downstream is dropped.
- **Classes:** each triangle one flat color by class: grass (moisture shades it), forest floor, rock (by slope), snow
  (above a noisy snow line, by slope), shore (also under the water: one sand color, no darker bed), water (separate
  triangles over the channels), plus trunks, conifer and leafy foliage for the trees.
- **Trees:** at most one per 8 m cell on a jittered grid, standing on the facet below them: conifers higher up, round
  leafy trees low and moist, by seeded forest patches; none on water, steep rock or snow.
- **Chunks:** 256 m squares of 32 x 32 cells (two triangles each), every grid vertex jittered sideways by its global
  index (in 1/64 m steps), so neighbors share their edge vertices bit for bit: no seams, no holes (tested). A chunk
  builds in about 0.7 ms.

## Streaming (engine/TerrainStream)

Three worker threads build the chunks within 2.75 km of the camera, nearest first, and make each chunk's Metal buffer
there (the upload hook): the render thread only binds buffers and releases the ones left behind. A direct-mapped 64 x
64 table and fixed rings: nothing allocates on the render thread after start (tested at 4K). A new world shows nothing
until every chunk within the draw radius is in (40-60 ms, while the object fades in); offline renders and tests wait
for it (deterministic frames).

## The flight

The camera follows a smoothed copy of the river's course (the flight path cuts the tight bends more than the river
path), at a height above the water that rises over anything in its way: the highest ground across the path in a
window from 120 m behind to 220 m ahead, averaged over +-80 m, plus a clearance (38 m flight, 11 m river), so it
climbs before a hill and never comes closer than the clearance (tested over minutes of both paths with drops, builds
and junk inputs). That height is worked out every 8 m and joined by a cubic B-spline (Peter 2026-12-10, "jitter in the
camera pose": taken at the camera itself, samples entering and leaving the window stepped it by up to 0.6 m); each
node clears the ground for 40 m behind it to 140 m ahead, so the curve, a weighted average of nodes within 16 m, does
too. The height over the river it would like follows a smoothed copy of the river's level (whose slope changes at each
knot), the two joined by a log-sum-exp soft maximum, and the phrases' new framings ease in by smootherstep: the height
has no jolts, the view turns smoothly (tested frame by frame). It looks ahead along the path, slightly down, and banks into the turns by the sideways acceleration
(the path's curvature x the speed squared, anticipated half a second, at most 20 degrees).

**The look sweep** (`Kin2`, `Styl`; Peter 2026-12-10: "I like the sweeping front transition idea. It should change
only from a control panel option"): the same world and camera, a second look swept in by a front. `Styl` 0..1 puts
the front at (1 - Styl) x (draw radius + 250 m) from the eye: nearer, the scene's look; beyond, the second; within
25 m + 5% of its distance either side the two are mixed and a seam of light (the two looks' neon colors) runs along
it, dimmer while far off. So the second look comes in from the horizon to the camera, after the sky (mixed over the
first 15% of `Styl`, premultiplied: a palette sky's visuals fade in as the neon sky fades out). Both looks' uniforms
go to the fragment shaders (buffers 0 and 1); a pixel shades only the look its side of the front needs, both only on
the seam. The drift scenes take `Styl` from `PARAM`, the Objects card's one generic knob (slider, or **⇄ Sweep**:
smootherstep over 8 s, reversing mid-way; the front itself is linear in `Styl`). At 0 or 1 it costs nothing extra.

**Path drift** (Peter 2026-12-10: "have the viewpoint slowly and smoothly change between the two viewpoints"): the
path is the flight's and the river's mixed (their x is linear in the mix), and so are the speed, height, clearance,
sideways reach, look-ahead, lens and pitch. The river's share follows a 64-bar cycle from the start: 16 bars high, 16
easing down (smootherstep), 16 on the river, 16 easing back up, smoothed over 1.5 s against clock jumps. The ground to
clear is worked out three ways per node (around the flight path, around the river path, across both and all between;
cached, B-splined like the rest); at either end the matching one, over the middle 70% of the mix the one across both
(a soft maximum), eased in and out over the first and last 15%: smooth in the path and in the mix, and safe wherever
the mixed path is (tested with the other paths: clearance, no steps, no sharp motions).

The music (the beat clock; 120 BPM from the start without one):

- **Energy** swells the cruise speed (smoothed over ~2 s; `Swel`).
- **Phrases:** a new framing each phrase (left, right or over the path, lower or higher, looking further or nearer;
  never the same twice running), eased in over the phrase's first four bars (two were too quick: sharp swings, Peter
  2026-12-10).
- **Bars:** a gentle lean, alternating sides.
- **Beats:** a pulse that lifts the sun and the water's glints (`Glow`), brightens the neon edges, and bobs the trees
  (`Bob`, a squash and stretch).
- **A build** slows the flight and lifts the camera for a view over the land; **a drop** rushes it (x1.7 speed, a
  quarter lower, a wider lens), easing in over a third of a second and back over a few bars.

## Rendering (render/TerrainPipeline)

Drawn in color after colorize, before the kaleidoscope (which folds it like the visuals), into the object's solid slot
target with the solid pipeline's MSAA color and depth, then composited over the frame by the fade (premultiplied).

- Positions are relative to the eye's chunk (exact float offsets), so precision holds however far it has flown.
  Reversed infinite depth (near .8 m), fine out to the horizon.
- Flat shading: the vertex shader reads its triangle's three corners and computes the face normal; a per-face random
  byte jitters the color a little, the classic low-poly look.
- Chunks are frustum-culled by their boxes; trees are instanced from two models (32 triangles near, 8 far). Against
  pop-in (Peter 2026-12-10) the models overlap in a band from 700 to 1100 m: a chunk reaching into it draws both, and
  each tree shows one by its own distance and a random threshold (the other model's triangles collapse to a point),
  so trees change one by one instead of a whole 256 m chunk at once.
- The water's corners bob in waves that repeat every chunk (so chunks meet exactly), with a sky reflection by Fresnel
  and sun glints.
- The water's variety (Peter 2026-12-10: "big patches look flat"), low-poly, per facet: each water triangle carries the
  depth under it and, on the main river, how fast it falls there (engine/Terrain, the attr's aux byte and bits 20-23).
  Shallow water is lighter and a touch greener, the channel's middle deeper blue, with a wider spread of facet shades;
  a slow shimmer brightens single facets now and then, each at its own pace; at the rapids (the river falling faster
  than 1.3x its mean, near the knots) and right at the edge some facets turn white in turn, drifting. Neon: the same
  as a brighter cyan fill.
- Fog closes by the draw radius (2.3 km), hiding the chunks' edge, into the haze right behind each point: the sky's
  gradient there with the sun's glow, without the sun's disc and the stars, so the land always stands in front of the
  sun (the neon sun sets behind the hills, at the true horizon; no stars over the sun). A chunk coming within the draw
  radius fades in over 1.5 s from the whole sky behind it (sun and stars included), so nothing pops up on the horizon
  (Peter 2026-12-10: mountains popped up there while the fog was the color just above the horizon at any height; fading
  into the whole sky instead put the sun in front of far hills, which looked wrong). The chunks in reach when the
  world first shows need no fade. Without a sky of its own
  (`Sky 0`) the land stays opaque all the same (Peter: only the actual sky should show the visuals): the sky pass
  fills the haze in below the horizon (where the world ends) and thins it out over the first 4 degrees above it; the
  land, far mountains included, stays opaque in the haze's color, always in front of the visuals (Peter 2026-12-10:
  letting far mountains fade into the visuals looked like broken ordering); only a chunk coming into reach fades in
  from the sky behind it.
- Looks: natural (a low warm sun, sky and ground ambient), neon (dark facets, glowing edges from the barycentrics in
  two neon colors tinted towards vivid ColorMap colors by `Tint`, a striped sun, stars), palette (each class takes a
  ColorMap color's hue, its brightness normalized to the class's own, so a dark or gray map still reads).

**Cost** (tests/test_render_terrain.cpp, M-series, 3840x2160, MSAA 4, flying at full speed with chunks streaming in;
~90 chunks, ~19,000 trees, ~500,000 triangles in view): GPU 1.3 ms mean, 2.1 ms worst (natural), 1.4 / 2.2 ms (neon);
the render thread 0.07 ms a frame.

## Peter's review (2026-12-10)

The Landscapes group stays; the neon look stays; the drop's rush and the build's lift are fine for now; a new world
each start. Changed: ColorKey 0 on all four, Sky 0 keeps the land opaque, trees change model one by one; then the
camera's height made smooth (the jitter), and chunks fade in as they come into reach (mountains popping in on the
horizon), the fog staying the haze in front of the sun.
