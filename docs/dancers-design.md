# Dancers: 3D cartoon characters dancing to the beat (PLAN 5P)

Peter's decisions (2026-11-18):
- **Full color on top** of the visualizer (composited after colorize, like the color movie sprites), so skin,
  clothes and later friends' faces read as themselves.
- **Procedural, built in**: our own chibi cartoon style (big round head, pill body, mitten hands, rounded shoes)
  made from rounded primitives; dance moves written as poses on the beat phase, so hits land exactly on the beat.
- **Staging**: the dancers stand along the bottom of the frame and by default **each does its own moves**.
  Canon (the same move rippling along the line) and together are options. An optional **perspective disco floor**
  appears under them, only while a dancer is live.

## Where it sits

- `SceneType::Dancer` (scene files in `reforce.Dancer.package`, committed under `content/Packages/`) and
  `Layer::Dancer`, a spawn layer like Solids and Organics: `switch:dancer:NAME`, `next:dancer`, `kill:dancer`,
  `life:dancer:SEC`, `interval:dancer:SEC`. Settings `Dancer.*` like `Solid.*` (interval 0 = not in the default
  slideshow; Duration 90 s). A Theme may set `Dancer.Slideshow.Interval.Duration` (content theme "Dance Party").
- Up to `reforce.Dancer.MaxLive` (5; at most 32) generated dancers live at once; another replaces the oldest. Stream
  guests don't count against it (Peter, 2026-11-21): they come and go regardless; the stage holds 32 in all
  (the renderer's budget), past which characters make way first, then the oldest guest. **A crowd pulls the camera
  back** (2026-11-20): above 14 on stage the dancer size is scaled by sqrt(14 / n) (32: 0.66), the floor reaches
  further back and the camera rises to look down more, so the back rows stand higher in the frame; it eases over a
  couple of seconds as people come and go. Name tags shrink a little with it. A scene file is **one character**
  (looks and move preferences). Starting the same file twice gives two dancers with different seeds.
- **Stage line**: dancer k of n stands at x = evenly spread across the frame width near the bottom; when one
  arrives or leaves, the others glide to their new spots over a beat or two (a little side-step).
- **Entrance / exit**: a cartoon pop (scale up with overshoot, landing from a small hop) and a wave goodbye before
  shrinking away, instead of an alpha fade (alpha would show the overlapping body parts through each other).

## Rendering (render/DancerPipeline)

One pass per sim step into one frame-size premultiplied BGRA8 target (4x MSAA memoryless color + depth), then
alpha-over onto the colorized frame inside `Visualizer::colorize`, so the window, Syphon and the split-video window
all get it. Nothing is encoded while no dancer is live (goldens unchanged).

- **Geometry**: every body part is an instance of one "capsule" mesh: a unit sphere split at the equator, the top
  half moved to one end and the bottom half to the other, with tapered radii r0, r1. That one mesh gives spheres
  (length 0), ellipsoids (non-uniform scale), limbs (capsules) and cones (r1 ~ 0, hair spikes). Instances carry a
  model matrix, length, radii, color, a material id and a clip plane (hair shells cut open at the face).
  Hair: close styles (short, spiky, ponytail, bun) are shells just larger than the head, cut open at the face (a
  smooth per-pixel hairline; the inside seen through the cut is shaded as solid hair). Fuller styles (bob, long,
  pigtails, afro) are solid masses set up and back so the face pokes out in front: a shell standing off the head
  shows its hollow inside as a hood or bowl around the face (2026-11-19). A mass must cross the head steeply or the
  mesh steps along the hairline.
- **Look**: soft toon shading (wrapped Lambert through a soft two-band ramp), a sky/ground hemisphere ambient, a
  plastic specular highlight, a rim light tinted by the current palette (so they sit in the scene's colors), and a
  thin dark outline (inverted hull, width in pixels). Settings `reforce.Dancer.Outline` (px, 0 = none).
- **The visuals are the lighting** (Peter, 2026-11-18): the dancers are drawn after colorize, each display frame, and
  light themselves from a small blurred, mipmapped copy of the finished frame. A surface takes light from the visuals
  in the direction its normal faces (a red flash on the left lights their left side red), a rim light comes from the
  frame behind them, and the floor reflects the visuals and its tiles take their colors.
  `reforce.Dancer.Lighting` (0..1, default .75) mixes a studio key light (0) with lighting from the visuals only (1),
  so they stay readable when the screen is dark.
- **Face**: drawn in the head's fragment shader from the head-local direction: eyes (with highlights; blink),
  brows, mouth (smile; opens on the beat / on drops), blush. Later: `Face="faces/name.png"` maps a portrait image on
  the face area instead (friends' faces) — the key is reserved now.
- **Floor** (`reforce.Dancer.Floor` on/off, default on; no panel button (Peter, 2026-11-20: always wanted)): a perspective grid of tiles in the stage plane that light
  up in palette colors on the beat (since 2026-11-27 in vibes that hold for 8 bars: "Floor vibes" below;
  before, four patterns changed every two bars: checker, chase, ripple from the center, random),
  fading out towards the back and the sides so it melts into the visualizer, with a soft blob shadow under each
  dancer. It fades in when the first dancer arrives and out after the last leaves.
- **Name tags** (2026-11-20, for stream guests): `Name="Sam"` in a dancer file puts the name over the dancer's
  head, white bold system type with a soft dark shadow (a second render/TextOverlay with a slot per dancer). The tag
  stands on the dancer's floor spot at a low-passed head height plus room for a top hat or big hair, so it follows
  them about without bobbing to every move, and pops in and out with them. `reforce.Dancer.NameTags`: named (only
  files with Name) | all (every dancer, its own name otherwise) | off; the panel's Names select.
- **Stream guests** (2026-11-20; setup and protocol: docs/guests.md): viewers sign up once on a guest page (the
  maintainer's: a name, and a dancer picked by Claude from a photo, which is not kept; or built by hand) and tap
  "I'm here" while watching. The guest service is separate from reforce (the maintainer's: a Cloudflare Worker with a
  D1 database). `web/GuestFeed` polls its `/api/checkins` every second on its own thread (HTTPS through NSURLSession); each new
  check-in becomes a dancer from the guest's keys plus `Name`, staying `reforce.Guests.Minutes` (30); checking in
  again while dancing changes the dancer in place to the look it carries and renews the stay (the guest page
  sends one when a guest edits their dancer on the floor). Guests choose how social they are (2026-11-27): Solo,
  Mingle (as everyone: one personality for all since 2026-11-27) or Crew (always in a group), and may pick a guest on stage to dance with (they walk
  over and stay; engine::Mingle, MingleVibe); reforce sends who is on stage with each poll and gets these back. When the stage is full, characters make way before guests. Polling also tells the
  page reforce is live (LIVE while it polled in the last minute). The first poll takes every check-in of the last 3
  hours that were never handed over; `guests-seen.txt` next to settings.json remembers the last check-in handed over,
  so a restart never brings anyone twice. Off by default with no built-in service (2026-11-22, for open source:
  `reforce.Guests.Enabled`, `reforce.Guests.Url`, and `reforce.Guests.Key`, a read key sent as a bearer token; the
  Dancers card shows the status, no button). Never polls offline (`--deterministic`)
  or in a `--background` test instance.
- **Guest messages** (2026-11-20): a guest types a message on the page ("Say something", up to 140 characters, no
  filter, no rate limit: Peter's choice); the service keeps it (`/api/say`, also a check-in) and hands it out with the
  check-ins for 2 minutes. reforce shows it in a speech bubble above the guest's name tag for 30 s (a new one replaces
  it): white bold text wrapped to at most 5 lines, emoji in color, on a dark rounded box with a light outline and a
  tail (render/TextOverlay `bubble`: drawn by Core Text into a color image). It pops in and fades over the last
  second. `beatset dancesay NAME=TEXT` gives any dancer a bubble (tests, or by hand).
- **Hide dancers** (2026-11-20): `beatset dancehide on|off` (session only; the panel's button removed 2026-12-10, Peter: "I never use anymore") fades the whole
  stage and the name tags out over half a second (the guests' hearts and the bubble machine's bubbles with it, Peter
  2026-12-01); everything keeps running behind it (hold times count down, guests
  still arrive), so showing it again brings back whoever is still due.
- **More looks for stream guests** (2026-11-20, Peter: "match people's appearance"): hairstyles pixie, bangs, wavy,
  braid, side pony, space buns, top knot and locs; outfits skirt, crop top, jumpsuit and long dress (random
  characters use them too); clear lenses (`Lens="clear"`: only the frame is drawn, in its `Frame` color). No gender
  setting (Peter: just make the clothes and hair available).
- **Web preview** (`tools/dancer_web`): the dancer code (DancerRig, DanceMoves, Dancers, DancerInstances, Meshes)
  compiled to WebAssembly with Emscripten, drawn by a WebGL2 port of the body and outline passes with the studio
  light, so a guest page shows the exact character, dancing. Both renderers pack parts with
  `engine::packDancerPart`; when the Metal body shader changes, port the change to `dancer_gl.js`. Build with
  `tools/dancer_web/build.sh`, then copy `build-web/dancer/*.js` to the site's `assets/dancer/`.
- **Camera**: fixed perspective (about 28° vertical FOV) slightly above, looking down at the stage; dancers are about
  `reforce.Dancer.Height` (0.24; Peter: dancers in about the bottom quarter) of the frame height tall.

## Animation (engine/DancerRig, engine/DanceMoves)

- **Rig**: hips (root), spine, chest, neck/head, shoulders → upper arm → forearm → hand, hips → thigh → shin →
  foot. Arms and legs are **two-bone IK** chains (elbows bend back/out, knees forward), so moves are written as
  hand and foot targets plus hip, torso and head motion: feet stay planted, claps meet, points land.
- **Dance styles** (Peter, 2026-11-18: "different characters could have different dance styles, and within each
  style a lot of variety"): each character has a `Style`. Originally disco, hiphop, house, pop, robot, latin, rave,
  retro, chill; since 2026-11-21 the mocap genres (below, "Styles are the dance genres"). A style changes the feel
  (hip-hop grooves down on the beat, house bounces up) and which moves it draws from.
- **Moves** come in three parts: **footwork** (29: two-step, running man, T-step, heel-toe, salsa, cha-cha, samba,
  charleston, grapevine, popping walk, skate, ...), **arm patterns** (31: disco point, roll, hitchhike, raise the
  roof, robot arms, tut, tick-tock, swim, maracas, lighter, hand jive, finger guns, ...) and **signature full-body
  moves** (21: spin, jump, floss, dab, cabbage patch, moonwalk, body roll, shimmy, freeze poses, salsa turn, conga,
  slow-mo run, ...). A routine is footwork + arms, or a signature move, plus a variation: mirrored, half / double
  time, a move-specific variant (which arm leads, clap overhead, kick height...), and amplitude. Each style offers
  60-155 footwork x arms combinations before variations (unit-tested to stay >= 30).
- A move is a function of the beat phase over its length (1, 2, 4 or 8 beats) writing a pose, tagged with the
  styles it belongs to and its energy (chill, groove, hype).
- **Choreographer** (per dancer, seeded): changes move on bar lines every 2 or 4 bars (phrase lines always), with a
  half-beat blend between moves. The choice follows the music: breakdowns (`SYNC_BUILD`) pick chill moves (sway,
  clap overhead, hands-up wave), builds raise the pace, a **drop** (`SYNC_DROP`) fires a jump and then hype moves.
  Amplitude follows the bass. Without a beat lock the dancers groove gently at the clock's tempo.
- **Sync mode** (`reforce.Dancer.Sync`, control panel): `own` (default: each picks its own moves), `together`
  (everyone does the same move), `canon` (the same move, dancer k one beat behind dancer k-1), `mirror` (the same
  move, every other dancer mirrored). Gone: off the panel 2026-11-21, out of the code 2026-11-27 ("Mingle only, one
  personality" below).

## Scene keys (`reforce.Dancer.package`)

Every key is a literal (no expressions; nothing in a character needs per-frame maths). Full list: scene-format §5.9.

| Key | Default | Meaning |
|---|---|---|
| `Skin`, `Hair`, `Top`, `Bottom`, `Shoes`, `Eyes` | various | Colors, `"#rrggbb"`. |
| `HairStyle` | `short` | `short` (`crew`, `crop`), `buzz`, `shaved`, `sidepart`, `quiff`, `pompadour`, `slickback`, `undercut`, `coils` (`twists`, `hightop`), `waves` (360 waves), `curtains` (a middle part), `balding`, `manbun`, `mullet`, `bowl`, `spiky`, `mohawk`, `anime` (`messy`), `curly`, `curls` (long curls past the shoulders; `longcurls`), `bigcurls` (a bigger curly mane), `hugecurls` (a huge one; `mane`), `afro`, `bob` (`lob`), `long` (`wavy`, `locs`), `layers`, `bangs` (long with a fringe), `shag`, `halfup`, `pixie`, `ponytail` (`lowbun`), `sidepony`, `braid` (a side braid), `pigtails`, `bun`, `topknot`, `spacebuns`, `bald`. |
| `Outfit` | `tee` | `tee`, `tank`, `hoodie`, `dress`, `suit` (sleeve length, skirt, collar). |
| `Hat` | `none` | `none`, `cap`, `beanie`, `top`, `headphones`. |
| `Build` | 1 | Body width (0.8 slim .. 1.25 wide). `Tall` 1: height (0.85 .. 1.15). |
| `Style` | `pop` | Dance style: `disco`, `hiphop`, `house`, `pop`, `robot`, `latin`, `rave`, `retro`, `chill`. |
| `Moves` | none | Comma list of move names the character likes (picked 4x as often), e.g. `floss,dab`. |
| `Snap` | the style's | 0 = loose and floppy .. 1 = normal .. 2 = sharp and snappy (how hard the hits are). |
| `Face` | none | Later: a face image (friends' faces). Not read yet. |
| `PDur` | Dancer.Duration | Seconds on stage. |

## Phases

| # | Deliverable | Done when |
|---|---|---|
| 1 | `engine::DancerRig` (math, skeleton, IK, body parts), `engine::DanceMoves` (moves, choreographer) + unit tests | feet planted, IK reaches, every move finite and hits on the beat, deterministic |
| 2 | `render/DancerPipeline` (capsule instances, toon shading, face, outline, floor, composite), test hook `--dancer-test` | offline frames look right; < 0.5 ms GPU at 1080p for 5 dancers; 0 render allocations |
| 3 | `Layer::Dancer` through scene type, Director, Visualizer, commands, settings, themes, web API | `switch:dancer:NAME` renders offline |
| 4 | Control panel Dancers card (floor toggle, sync mode), content characters, Dance Party theme, docs | Peter tries it |

## Social mode and milling (Peter, 2026-11-18)

(History: the crew-wide social modes below, pickSocialMode, planStage and scatterSpots were removed 2026-11-27;
mingle is the only social mode. See "Mingle only, one personality".)

"I'd like the dancers to spend a lot more time facing each other and dancing with each other ... and then sometimes
they face the audience"; "more like people milling around" (not lined up); "fade the disco floor sooner behind the
dancers".

- **Social mode** (`reforce.Dancer.Social`, card "Social": auto | always | partners | call | facing | cypher | off).
  Every 8 bars the crew picks a mode (engine::pickSocialMode; auto: about 3/4 social, never two audience segments
  in a row):
  - *partners*: pairs face each other and dance the first one's routine as mirror images;
  - *call & response*: one dances (half turned to the audience), the partner watches and hypes them (claps, points,
    raise the roof, nods; engine::dance::reactionPose); they swap every 2 bars;
  - *face to face*: pairs face each other, each with their own moves;
  - *cypher* (3+): an arc facing the middle, one dancer solos in front to the audience, the rest cheer; the solo
    passes on every 2 bars;
  - *show*: facing the audience (where the Moves crew setting applies).
  With an odd count the last three make a trio. Changing source (own, leader, reacting) blends over 0.35 s; turning
  takes about half a second.
- **Milling** (engine::scatterSpots): dancers (and in social modes, the pairs) stand at scattered spots on the floor,
  at least 0.75 apart (depth counts half: one behind the other still overlaps on screen); each wanders to a new spot
  every 3-5 bars on its own schedule, the spots drift a little all the time, pairs stand at a random tilt. They walk
  at most 0.75 units/s with a bounce in the step, turned partly towards where they are going.
- The floor now fades out between z -1.05 and -2.3, just behind the furthest dancers (z -0.75).

## Walking steps and smoother transitions (Peter, 2026-11-18)

"Explore real walking steps and perhaps smoother transitions between dance moves."

- **Footsteps** (DancerRun::stepFeet): while a dancer travels, each foot stays planted on the floor (stage x, z) and
  the body moves over it; on each 8th note the foot furthest from where the dance wants it (a little ahead in the
  direction of travel) steps there in 0.4 beats with a lift. Blended in and out with how fast the dancer moves, so
  dancing in place keeps the moves' own footwork. Test: a planted foot never slides; several steps per walk.
- **Moves made continuous**: 25 moves had jumps (a sawtooth wrapping, an arm or foot swapping sides at full extension,
  a cycle shorter than its own sway, a full turn wrapping to 0). Stepping moves (step-touch, grapevine, cha-cha) are
  now keyframed footwork (each foot moves spot to spot with a lift), side swaps are eased (`sideWeight`), held poses
  (freeze, dab, spin) release before the cycle ends. Test: every move, every variant, < 0.14 units a frame at 60 fps
  / 120 BPM, also across the wrap (the robot's deliberate snaps are the fastest).
- **Routine changes**: the next routine is scheduled a beat ahead and crossfades over two beats centered on the bar
  line (smootherstep), the incoming one playing the end of its cycle so it arrives in motion; a drop's jump still
  cuts in. Turns blend the short way round.
- **Source changes** (own -> a partner's routine -> watching): inertial blending (the offset from the last pose and
  its velocity decay with a critically damped spring, ~0.4 s) instead of a fade from a frozen pose.
- Measured (frame-to-frame, 9 styles x 4 seeds x 4 min): at routine changes the 99th-percentile jump went from 0.15
  to 0.04 units a frame (inside routines 0.05), the median acceleration from 2x to ~1.4x that inside routines.

## Humanising (Peter, 2026-11-19)

"Add subtle randomization to the movements to make them more human." `reforce.Dancer.Human` (0 = machine-exact,
1 = as designed, 2 = sloppy; the Human slider). Everything is seeded per dancer and smooth (quintic value noise, no
per-frame jitter), so it reads as personality, not shake:

- **Timing**: each dancer dances to its own beat: a fixed lean (up to ~20 ms behind or ~15 ms ahead at 128 BPM;
  half that for snappy styles) plus a slow drift of +-0.015 beats and a beat-to-beat variation of +-0.008 beats
  (each hit lands a few ms differently). A crew in Together mode no longer moves as one.
  - Per body part (2026-11-19): the core (hips, chest, feet, face) is on the dancer's beat; the arms trail it by up
    to 0.03 beats (~14 ms), each hand by its own amount (+-0.008), and the head by up to 0.02 beats: the same moves
    sampled that much earlier. Always behind the core, never ahead of the clock the routines were planned to. The
    feet stay with the core (no sliding).
  - Feel within the beat (2026-11-19): the moves run on `danceBeat` = b + s sin(2 pi b) / 2 pi of the dancer's beat
    b: the hits stay on the beat, but a punchy dancer (s > 0, up to 0.15) snaps through them and hangs between, a
    laid-back one (s < 0) lands softly and hurries between. s drifts +-0.05 bar by bar; |s| <= 0.4 keeps the clock
    monotonic.
- **Size of the moves**: per-dancer gains on the arms (0.82-1.15), hips and chest (0.8-1.25), knee bend and foot lift
  (0.85-1.15) and head (0.7-1.3), one hand livelier than the other (+-10 %), an effort level that drifts +-12 % over
  a few bars, and hands that never hit the same spot twice (a slow wander of a centimeter or two).
- **Posture**: a slouch or an upright chest, a head tilt, a nod, weight on one leg, a narrower or wider stance;
  breathing (a 3-4.6 s chest rise); the head looks around slowly.
- **Follow-through**: the hands and head trail the body through a spring (damping 0.75, ~40-55 / 22-30 rad/s, stiffer
  for snappy styles) so hits overshoot a touch and settle. Head turns (spins, looking at a partner) stay crisp.
- **Not touched**: the feet's floor positions (no sliding) and the body's travel; the face.
- Test: two dancers sharing a leader with Human 0 are identical; with Human 1 they differ (mean part offset ~0.012
  units) but are no jerkier, every part stays finite and above the floor, and the dancer's clock never runs backwards.
  The dance clock: Human 0 is the music's beat exactly; with Human 1 and 2 it never runs backwards and stays within
  0.4 / 2 pi beats of the hits' clock; across 40 dancers the feel goes both ways.

## Arms not through the head (Peter, 2026-11-19)

"I notice the arms going through the dancers own heads quite a bit." The cartoon head (radius 0.18) is nearly as big
as an arm is long (0.235), so many moves as designed put a hand, forearm or elbow inside it: 19 % of frames across
all styles, up to 17 cm deep.

- `buildBody` keeps the forearm, the hand and the upper arm (from a third of the way out) outside the head ball
  (1.02 R plus the limb's radius): the whole arm, its bend kept, swings about the shoulder away from the head by the
  smallest angle that clears it (a coarse scan, then bisection). "Away" is the nearest way out across the arm, with a
  gentle preference for out to the own side and forward, so it stays steady where the arm reaches along the head.
- Stateless, so where a move's path crosses deep through the head the way out can switch sides: a hand may step a
  few cm in one frame (fist pumps, the tut). Two moves that asked for impossible poses were changed: Hands up is a V
  beside the head (an arm can't reach over a head this big), the Sprinkler's other hand is by the ear, not inside
  the back of the head.
- Test (28 samples a beat, every style, 3 dancers each, 160 beats): over 5 mm into the head in 4 of 120960 frames,
  at most 2.2 cm (a graze; a forearm is 8 cm thick); a hand's step from one frame to the next at most 6.6 cm more than
  the move itself.

## Not walking through each other (Peter, 2026-11-19)

"Make the dancers not pass through each other when moving... maybe this ends up being some complex path planning
problem." It doesn't need path planning: the floor is open and there are at most a dozen people, so local steering
as in crowd simulation is enough (engine::avoidEachOther before the step, engine::keepApart after):

- **Anticipation**: for each pair that would come within two body radii (0.42) in the next 2 s at their current
  velocities, both steer away from where they would meet, harder the sooner it is (time to collision). Head-on, both
  also keep to their right, so they pass instead of stalling face to face. The one walking takes most of the
  avoiding; someone dancing on their spot gives way a little and then drifts back.
- **Backstop**: any pair closer than 0.38 is pushed apart directly (someone popping in on top of a passer-by).
- Measured (tests): head-on swap, a four-way crossing, walking through someone standing: closest 0.37 by steering
  alone, the backstop never needed. A crowd of 3 / 6 / 9 through every social mode for two minutes: closest 0.355 by
  steering, backstop never pushing more than 4 cm. Without this the same crowds came within 1 cm of each other, and
  9 dancers were inside each other (< 0.2 apart) in 1126 of 7200 frames.
- **Bodies, not just spots** (Peter 2026-12-03: "I've seen some dancers getting too close to each other"): the
  backstop (now kMinApart .46) kept the *spots* apart, but a move carries the body up to about .3 from its spot (mocap
  travel is held to .75 leg lengths: ballet jazz, stomp, hip-hop, disco and lock routines most), so two dancers on
  spots .46 apart came within .22 of each other, pelvis to pelvis, whenever one danced towards the other. Measured in
  the app over 3 minutes with 10 dancers: 43 such close calls of up to 2 s each, the spots never closer than .456.
  Now the crowd knows where the bodies are (DancerRun::bodyX / bodyZ: the pelvis over the floor as last stepped):
  avoidEachOther steers two bodies closer than kMinApart + .1 apart (kBodyGain 60 per unit closer, shared as for
  spots: most onto a walker, none onto someone on the floor), so their spots drift aside smoothly, and keepApart never
  lets them closer than .40 (kBodyHard; spots and bodies both in each of its 4 passes). A hard .46 for bodies first
  tugged the neighbors' spots back and forth with every step of a traveling move (direction reversals 2-10x); a wider
  soft margin (.15) took limbs out of neighbors almost entirely but had everyone gliding about twice as much.
  tests/test_engine_dancers.cpp, 4 seeds x 3 minutes x 8 dancers each (before -> after): limb ends inside a
  neighbor 281 -> 20, 869 -> 21, 67 -> 6, 553 -> 26, 554 -> 8 (8 mingling, another seed, five pick one, two near a
  solo, three crew); reversing steps 48 -> 29, 87 -> 20, 5 -> 3, 111 -> 55, 25 -> 18; stuck dancers fewer. "a
  mingling crowd never overlaps" checks the bodies too.

## More variety (Peter, 2026-11-19)

"A bunch more variety in the visual appearance of the dancers." Chosen from a list of ideas: generated characters
dressed for their style, body proportions, prints, fabrics that use the visuals as lighting, sunglasses (with
variety), glow sticks, and faces.

- **Generated characters** (engine::generateDancer; `Random="1"` scene files, one per style): a first name (86),
  a body type (stocky / lanky / in between, head size .85..1.3), skin (ten natural tones from light to dark, chosen independently of gender, style and hair),
  hair (natural, or dyed: often for rave / pop / robot), a color scheme (a base hue and a harmony: complementary,
  analogous, triad or mono, with the style's saturation and brightness: neon rave, candy pop, muted chill, grays
  and one accent for robot, reds / black / gold for latin, 70s oranges / teal for retro), the style's wardrobe
  (weighted outfits, hats, hair, prints and fabrics; metallic tops are often gold or silver), sunglasses (each
  style its favorite shapes; mirrored lenses), glow sticks (rave mostly) and a face. Tall hair never meets a hat;
  beards only with natural hair. The same seed gives the same character; each slideshow start is a new seed.
- **Proportions** (Head, Legs, Torso, Shoulders, Belly, Limbs): the skeleton and the part radii scale; hair, hats,
  ears, nose and glasses follow the head size.
- **Prints** (drawn in the shader, free): stripes, dots, plaid, gradient, zigzag, in the part's own coordinates
  (around and along it), antialiased; a dress takes the top's print.
- **Fabrics**: shiny (a tinted reflection of the visuals: the light texture sampled along the reflected view;
  a studio sky on a dark frame), sequins (facets of the print grid, each sparkling on its own beat), velvet (dark
  face-on, a sheen in its own color at the edges), neon (unlit, saturated, pulsing on the beat: glow sticks too).
- **Sunglasses**: flat lens discs in front of the eyes cut to their shape in the shader (round, aviator, visor:
  one wide lens, heart, star, cat-eye: the outer corner swept up, square), a frame rim drawn on the edge, a bridge
  and arms to the ears; dark, tinted or mirrored lenses.
- **Faces**: eye shapes (oval, round, sleepy with a lid line, happy arcs, big with two highlights, dot), lashes,
  brows (normal, thick in the hair color, thin, arched), mouths (smile, grin with teeth, small, smirk), lipstick,
  freckles, blush, beards (stubble, moustache, goatee, full; 3D and more since 2026-11-21, below).
- The 12 named characters keep their looks and gain a signature touch each (Coco sequins and lipstick, Gus a
  moustache, Ozzie a mirrored visor and glow sticks, Kiko heart shades, Moss square shades and dot eyes, ...).
- Cost: nine generated dancers wearing everything (240 parts) + the floor, 0.77 ms GPU at 1080p. With the new keys at
  their defaults the old characters render the same (largest difference 12/255 on a thin ring along head outlines,
  from reordered shader maths).

## More hairstyles (Peter, 2026-11-20)

"A bunch more hairstyles." Eight more, from the same pieces (18 in all):

- **Curly**: a close shell under ~20 small balls over the top, back and sides (a Fibonacci spread with the face
  and the forehead left out): a lumpy outline, looser than the afro.
- **Curls / BigCurls / HugeCurls** (2026-11-27): one long curly mane in three sizes, curly masses that merge into
  one lumpy outline over a curly curtain, close on top and widest at the shoulders, the lower ones swinging. The
  smaller sizes stand out less from the head, sit a little forward (framing the face) and are shorter.
- **Pompadour**: tight short sides and a big roll (a wide capsule) rising up and forward over the forehead.
- **Side part**: short hair under a second layer cut by a tilted plane, so the hairline runs from high over one
  brow down over the other brow and the outer corner of that eye. (Strands laid along the head looked beaded.)
- **Undercut**: the sides and back a thin shell in a fade color (hair over skin), a thick cap on top (its cut edge
  shows as a solid slab) and a flick at the front.
- **High top**: a tall flat-topped block (a capsule clipped flat, its inside shaded as solid hair), faded sides.
- **Bowl**: a shell cut level all round just above the brows.
- **Mullet**: short on top, a flattened mass hanging down the back of the neck with two tapering side pieces.
- **Shag**: a full mass with pointed tufts flicking out round the back and sides at the jaw and wispy bangs.

Generated characters wear them by style (pompadour, shag, mullet, bowl for retro; high top, undercut for hip-hop;
side part for pop and rave; curly for disco and latin; big and huge curls for disco and retro, long curls now and
then everywhere; ...). Curly, pompadour, high top and undercut count as tall
hair: never under a cap, beanie or top hat.

## Better everyday hair (Peter, 2026-11-21)

"Better looking variety of normal hairstyles for men and women; remove or edit existing styles." From a contact
sheet of all 33 styles on one character (`--dancer-test pop@STYLE`, `reforce.Dancer.Height` .75): every style read
as a smooth plastic helmet, the long styles (bob, long, wavy, bangs) were one ball round the head, several styles
looked the same from the front (short / crew / slick back; ponytail / braid / side pony / man bun / mullet) and a
few did not read at all (pompadour a ball on top, balding ear muffs, curtains a hood, pixie and shag fringes loose
teeth, locs sticks).

- **Hair material** (`Material::Strands`, every hair part; skirts and hats keep `Hair`): fine strands (periodic 1D
  value noise, faded where they would alias), a sheen band across them (Kajiya-Kay, broken up strand by strand)
  and, per part (`BodyPart::strands`), which way they run: along the axis (from the crown down a shell, down a lock),
  parted (combed sideways from a front-to-back parting, with the parting drawn as a line of scalp), combed back,
  360-wave rings, coils (a nubbly texture, no lines); a wavy flag. Very dark hair colors now read on the dark stage. A second
  clip plane (`clip2`) per hair part. Packed into slots only the head reads (face.w, eyes.w, the lips); ported to
  the WebGL preview.
- **Long hair** (bob, lob, long, layers, wavy, long curls, bangs, shag, half-up): a close top (parted) over a
  curtain: a tube round the head, open in front of the cheeks (its inside shows as the hair behind the neck), cut
  level at the hem by `clip2`, swinging with the dance. Layers: the hem slants up to the front. Wavy, shag and long
  curls flare out towards the ends (curls: coils and a ring of ringlet ends).
- **Lifts** (side part, quiff, pompadour, slick back, undercut, pixie's fringe, messy): a layer like the head's
  ball, off-center, so it stands off the head where it should (the front, the top) and sinks into the hair under it
  elsewhere, cut by planes across the forehead (and along the parting).
- **Merged / reworked**: crew is short (`crew` still parses); side part is now a classic short side part (the
  emo sweep is gone); pompadour and the new quiff rise from the forehead; balding is a smooth band round the back and
  sides; curtains are short at the sides; high top is lower, a little wider at the top; ponytail is high; pigtails
  low, parted; braid a side braid over the shoulder; man bun at the crown; locs 22 ropes plus two each side in front
  of the ears.
- **New** (41 styles): quiff, messy, coils, waves (360), lob, long curls, layers, half-up, low bun. `quiff` and
  `waves` now name their own styles (they were aliases of pompadour and wavy).
- **Generated characters**: every dance style draws on everyday hair, each with a small flavor of its own; any
  hairstyle can turn up on any style and any skin tone.
- **Cut the same day** (Peter, from the contact sheets): locs, low bun, long curls, wavy, lob, crop and messy. Their
  names still read, as the closest style left (wavy, locs: long; lob: bob; crop: short; long curls: curly; low bun:
  ponytail; messy: anime), so saved guests keep a look; the wavy strand flag went with wavy.
- **Anime** (in place of messy, "more like anime hair"): a full cap under big pointed clumps, each flat against the
  head and tapering to a point: a fringe of five over the forehead (straight pieces from under the cap: a bent
  lock's round joint stood out as a ridge along the hairline), a lock each side from the temple past the cheek to
  the jaw, flicks sticking out round the back, and a cowlick on the crown; the side and back locks bounce with the
  dance. Under a cap or a beanie it is short. 35 styles.

## Feminine or masculine generated characters (Peter, 2026-11-21)

"A better way to divide up the traditional men's vs women's hair." Generated characters picked hair, outfit,
beard, lashes and lipstick each on their own (pigtails with a full beard and a suit). Now each generated character is
feminine or masculine, half and half, drawn first (only for randomly generated characters: stream guests and scene
files combine hair, outfit, beard and face freely):

- Only feminine ones wear dresses, skirts and long dresses (their weights x1.5), lashes (65 %) and lipstick (38 %,
  disco 70 %); only masculine ones have beards (38 %, retro 70 %; natural hair only, as before).
- Hair leans (engine `hairLean`): masculine short, buzz, side part, quiff, pompadour, slick back, undercut, waves,
  balding, man bun, mullet, bald, bowl; feminine bob, long, layers, bangs, half-up, ponytail, side pony, braid,
  pigtails, bun, top knot, space buns, pixie; either curly, afro, coils, shag, curtains, spiky, mohawk, anime, high
  top. Each character's own lean and either's at full weight, the other's at 0.15 (a woman with an undercut, a man
  with a ponytail now and then). Robot gained a ponytail and a bun so feminine robots have hair of their own.
- Masculine shoulders .9-1.15 -> 1.0-1.15, feminine .88-1.02. Height (`Tall`): masculine .93-1.1 (lanky 1.05-1.12),
  feminine .88-1.05 (lanky 1.0-1.07): about 6 % apart on average. Tall hair under a hat: short (masculine) or long
  (feminine, hanging out below).
- First names in three lists (feminine, masculine, either); each picks from its own and either.
- `DancerSpec::feminine` records it (tests, statistics).
- No named characters anywhere (Peter, 2026-11-21: "delete the named characters entirely"): the built-in samples
  (Ruby, Dex, Kiko, ...) behind `--dancer-test` and the tests are gone; `--dancer-test STYLE` is a generated
  character seeded by its place in the list. (With the big generated heads arms grazed the head in 0.1 % of frames;
  with heads 0.95-1.05, 0.003 %: the test's 0.01 % stands.)
- Stream guests: nothing about body size or shape is guessed from their photo (Peter, 2026-11-21); Height is a
  slider in the /dance page's editor (0.9-1.1, 1 until moved); no build setting (the guest service no longer takes one).
  Their other proportions stay 1. The page's preview frames a fixed height (room for a 1.1 guest with an afro; more
  only for a top hat on a tall one), so Height shows as standing taller or shorter, not as the camera zooming.
- Not a setting, and stream guests choose their own look: their hair menu (the guest page) is grouped by
  kind (short, long, tied up, curly and textured, bold), not by gender.

## Hair variety per style, masculine-only styles, shaved (Peter, 2026-11-21)

- **Masculine only** (never on a feminine character): bald, balding, man bun, slick back, buzz, quiff, undercut,
  shaved, mullet, bowl, pompadour. **Feminine only**: bob, layers, half-up, braid, bangs, pixie, pigtails, bun, side
  pony, space buns, and the long curls (curls, big curls, huge curls). Short, side part, waves, spiky and mohawk lean masculine and long, ponytail and top knot
  feminine: on the other side's characters now and then (x0.15). Either way: curly, coils, afro, curtains, shag,
  anime.
- **Shaved** (new, masculine): a close shell barely darker than the skin, smooth (`kStrandsNone`: strands or the
  coil texture read as a cap). 36 styles.
- **Every style draws from the same everyday hair** (long, bob, ponytail, layers, half-up, bangs, bun, braid, pixie,
  side pony, pigtails, top knot; short, side part, quiff, buzz, undercut, shaved, slick back, waves, balding, man
  bun, bald, mullet, bowl; curly, coils, afro, curtains, shag, anime, spiky, mohawk, high top), plus a small flavor
  of its own on top (engine `generateDancer`); every hairstyle stays possible for every style, independent of skin
  tone.
- **The hat comes first**; under a cap, beanie or top hat tall hair is simply not picked (it used to become long or
  short, so long and short swamped hip-hop).
- Generated heads: 0.95-1.05 (Peter: no small / medium / large heads; they were 0.85-1.3, mean about 1.07, since
  the 2026-11-19 variety work).
- **High top cut** (`hightop` reads as coils). 35 styles.

## Fewer sunglasses, everyday glasses (Peter, 2026-11-21)

A third of generated dancers wore sunglasses (and nobody wore ordinary glasses), hiding a lot of faces on a dark
stage. Now about 19 % wear sunglasses (most in popping 35 %, disco 30 % and rave 40 %; everyday styles 8 %) and about
9 % ordinary glasses (clear lenses, just the frame: round and square mostly, cat-eye on feminine characters now and
then, an aviator rarely; black, tortoiseshell, gold, silver or the scheme's second color; a little more often for
lock and chill), the same for feminine and masculine characters.

## 3D beards (Peter, 2026-11-21)

"Broadly make beards look better": hair material, 3D structure, more options, aligned with the mouth, ears and hair.
They were painted on the face; now all but stubble are built (DancerRig buildBody, after the hats), in the hair
color, drawn with strands (Material::Strands), laid out in the face's own angles (drawFace: u around, v up):

- **Moustache**: a center piece under the nose and a tapering, drooping piece each side to the mouth's corners,
  flat against the face and tall enough to read as hair. **Handlebar**: slimmer, the ends curled up.
- **Goatee**: a rounded tuft set into the chin, a little pointed below. **Circle**: moustache and goatee joined
  down the sides of the mouth.
- **Full**: the moustache over a beard that grows out of the skin: a ball like the head's, shifted down and back,
  poking out of the head only on the lower face; where the two surfaces cross is its edge (zero thickness there:
  no gap), under the mouth at the front and rising to the ears, thickest at the chin and under the jaw; cut away
  behind the ears. (First a shell standing off the face cut by planes: it hovered, the cheek showing under its
  edge.) **Short**: close-cropped, the same but thin, with a slimmer moustache (in place of chinstrap, cut the
  same day). **Long**: full, and a hank hanging from the chin that swings.
- **Stubble** stays painted (a shadow), now on the full beard's area and the upper lip.
- **The mouth** sits a little lower (v -0.35, was -0.30) under any moustache, clear of it; open mouths stay above
  a full beard's line.
- **No sideburns**: strips stood off the head like sticks, a slice of a shell made a big patch in profile, and a
  band round the head would show over a bald crown; a beard ends at the jaw in front of the ear.
- Pieces on the face (moustache, goatee, circle, handlebar) are centered on the face's surface (flat against it), so
  their edges meet the skin.
- Glow sticks: generated house dancers only, about 1 in 5 (40 % in rave gear, 11 % otherwise); guests can't choose
  anything to hold yet.
- Test hook seeds: `--dancer-test house#8@short@none@full` (a chosen generated character).
- Generated (masculine only): stubble, moustache, goatee, full, circle as before, plus handlebar (retro, disco),
  short (hip-hop most), long (now and then). Test hook: `--dancer-test pop@short@none@full`.

## Hat-aware hair (Peter, 2026-11-20)

"I've seen some big hair poking out beyond hats." Checked every hairstyle under every hat (`--dancer-test
pop@HAIR@HAT`): bob, long and shag (allowed by the generator) and the tall styles (kept from hats by the generator,
but not in scene files) poked through caps, beanies and top hats; headphones are fine with everything.

- Under a cap or a beanie, big hair is built to hang out below the hat: bob, long and shag become a close layer, side
  locks from under the band and a back piece (shag keeps its tufts, loses its bangs); afro and curly become puffs /
  curls round the sides and back below the band; pigtails a close layer and the two tails.
- Then fitHairUnderHat (every frame, after the hair swings; stateless, no allocation): each hair part without a clip
  of its own is cut at the hat's band; a part mostly above the band (a spike, a bun, the pompadour roll) is left out;
  a part whose surface at or above the band would still be outside the hat shrinks until it fits (a shell towards
  the head center, a mass or lock towards its lowest point), or is dropped if it would have to shrink by over 55 %.
  Top hats keep the usual shapes (hair shows round and below the brim) through the same fitting.
- Test: every hairstyle under cap, beanie and top hat, at rest and through 5 s of dancing with swinging hair: no hair
  point outside the hat as built (its dome above its cut, or its crown above the brim). Without the fitting it fails
  84 checks.
- Cost: buildBody 1 us without a hat, about 12 us with a cap or beanie, 6.5 us with a top hat.

## Hair colors (Peter, 2026-11-20)

Natural hair: 12 colors, equally likely: black, soft black, dark brown, brown, chestnut, auburn, copper, dark blond,
blond, gray, silver, platinum (silver and platinum moved here from dyed). Dyed hair is a bright color of any hue and
only rave (50 %), robot (30 %) and house (20 %) dancers get it; pop, hip-hop, disco, retro and chill are always
natural. Beards still come only with natural hair.

## Latin style removed (Peter, 2026-11-20)

"I'd like to eliminate the latin style completely." Style::Latin is gone (8 styles), with `Random Latin` and the
five moves only it used (salsa, salsa turn, merengue, samba, the Latin frame arms): 76 moves now (26 footwork, 30
arms, 20 signature). Shared moves it had (latin side step, cha-cha, maracas, shimmy, conga, hand jive, ...) stay with
their other styles. Vera is now a disco dancer (same look). A saved `reforce.Dancer.RandomStyles` naming `latin` is
read without it; a scene file with `Style="latin"` gets the unknown-style warning and the default style.

## Roster trimmed (Peter, 2026-11-20)

Reviewed on a roster page: Gus, Kiko, Luna and Ruby were discarded (their scene files removed); Coco, Dex, Moss, Nia,
Ozzie, Pip, Theo and Vera stay. Pop, retro and chill now have no named character, only their `Random` files.
(The `--dancer-test` hook's built-in looks, engine::sampleDancer, were removed 2026-11-21 with the last named characters: the hook and the tests use generated characters.)

## Random styles for the next dancer (Peter, 2026-11-20)

"Select a subset of random dancer styles that will be selected for the next one." `reforce.Dancer.RandomStyles`
(`all` | `none` | a comma list such as `disco,rave`; beatset `dancerandom`), toggles under Max dancers on the
Dancers card. When Start next or the slideshow picks the next dancer file (Director::nextId), a `Random STYLE` file
in a style switched off is skipped and the shuffle moves on; named characters are never skipped. A file's style is
read once (Visualizer::dancerFileAllowed). Picking a file by name still starts it.

## Hair in motion (Peter, 2026-11-20)

Since 2026-11-27 the classic swing (`reforce.Dancer.Hair` 0): hair physics (chains that bend, collisions, loose
volumes) is the default, see [Hair physics](#hair-physics-peter-2026-11-27) below.

Hanging hair swings with the dance: ponytail, pigtails, the back of long hair, the mullet and the shag's tufts.

- Each dancer has two hair ends (DancerRun::stepHair), behind and below the left and right of the head, each a
  point on a bouncy spring (about 2 Hz, damping 0.22; the right side a little faster, so pigtails don't swing as
  one) pulled along by where the head carries it, damped relative to the head, sub-stepped at 240 Hz. Gravity pulls
  the target partly towards straight down, so when the head tilts the hair hangs the other way.
- The lag of each end behind the head, in the head's frame and per unit hair length (held to 0.9), is
  `DancePose::hairSwing[2]` (set after the pose is made: not one of the pose floats, not mixed or mirrored).
  buildBody swings the free end of each hanging piece by it, keeping the piece's length: pigtails and mullet sides
  their own side, the ponytail, the long hair and the mullet's back the average (the heavy ones by half), the shag's
  tufts a little. A swing into the head or neck is held back.
- Spins fling the hair out; robot snaps leave it behind for a moment; a bounce makes it bob. Entrances start it
  still.
- Measured (pigtails, every style, 20 s at 120 BPM): mean swing 0.08-0.24, at most 0.64; the two sides differ.

## Hair physics (Peter, 2026-11-27)

"Right now hair is pretty static and doesn't do much in response to head spins or arm motions." Wanted: more motion
detail (hair that bends, whips and trails instead of swinging stiffly) and arm and body collision (hands and arms push
hair aside, hair rests on the shoulders and back instead of going through them). Then: "make shorter styles move
too", subtly. Why it looked static: two end points for the whole head, driven by the head only (not the arms, not
the body), each hanging piece swung whole as one stiff capsule, nothing pushed it, and short and big hair (afro,
curls, buns, spikes, lifts, every close cut) did not move at all.

`reforce.Dancer.Hair` (0..2, default 1; Hair motion slider under Look on the Dancers card; `beatset dancehair`):
0 = the classic swing (as before, same parts), 1 = hair physics, 2 = looser (softer shapes, twice the volume lag).

- **Chains** (DancerRun::stepHairSim, stage space): each hanging piece is a chain of points pinned at its root on the
  head: tails (ponytail, pigtails, side pony) and the braid 4 links, the mullet's back and tufts and the locks under
  a cap or beanie 2, the long hair (bob, long, bangs, layers, half-up, shag) one 2-link chain for the part below the
  head; up to 4 chains a dancer. buildBody lays each piece out (root, rest tip, thickness, how much it droops) in
  `BodyOut::hairChains`; the sim reads that once from a rest build, so the shapes live in one place.
- **Each step** (sub-stepped at 120 Hz; the head frame and the body between frames interpolated): Verlet with air
  drag and gravity (6 units/s²); each point's motion relative to the one above it damped (hair is lossy: a swing dies
  in about a second) and held to 5 units/s (a pose that jumps flings the hair, it doesn't throw it over the head);
  each link pulled towards its rest direction (30 rad/s at the root, half at the tip, so a bend travels down the chain:
  whip and trail), below the first link partly carrying on its parent's direction; lengths kept root to tip; no joint
  bends more than 30 degrees (a curve, not a fold); then out of the body, and again tip to root, up to four times
  until nothing is pushed (a point wedged between head and shoulder settles outwards; 2026-12-18).
- **Collision** (`hairColliders`, character space, as buildBody builds them): the torso (flattened), the head, upper
  arms, forearms and hands. Each link where it comes closest to a collider, and its end point; the push removes the
  velocity into the body and some along it (it rests there). Each collider is shrunk, per chain, by how far the chain
  passes into it as designed at rest (the long hair's middle runs inside the torso's outline; a pigtail past the
  shoulder; a tail's top along the head), so the rest look stays as designed and only what moves into the hair pushes
  it. Above the floor too.
- **Upside down / near the floor**: as the head turns over the rest shape gives way to hanging straight down (the
  pull weaker), so the hair falls off the head, never through the floor. Test: tipped into a handstand the tips hang
  below the roots, all above the floor.
- **Long hair** (LongHair 0, as first built): the tube round the head stays one piece and turns about its top 60 %
  of the way towards the chain's end (pieces of a tube this wide showed their joins as dark shards through the opening
  at the face; all the way would show the tube's inside round the head). It trails, settles and is pushed by the arms
  but does not bend: bending below.
- **Loose volumes** (Peter: shorter styles move too): one lag per dancer, a point after the head's center (3.5 Hz,
  damping 0.3) and a frame after its turn (2.5 Hz, 0.35), both relative to the head's own motion plus a little air
  drag (a steady spin trails them a little), held to 0.3 head radii and 0.35 rad. buildBody moves loose parts by it,
  each by its own share: afro lobes (the middle 0.3, the outer lobes 0.6: the outline wobbles), curls (more on top),
  coils, buns, top knot, space buns, the half-up bun, spike and mohawk tips, the anime locks' tips and cowlick, lifts
  (pompadour, quiff, side part, slick back, undercut top, fringes; their hairline cut stays with the head), and every
  close shell turns a little (12 % of the turn: the hairline and strands drift a few millimeters; a shift would show
  the scalp). Hats don't move.
- **Classic kept**: Hair 0 passes no sim to buildBody: the same parts as before. DancePose::hairSwing is still worked
  out (the anime side and back locks still use it, plus the lag).
- Entrances start still (the chains start in their rest shape when the dancer appears); a change of size (the pop,
  the crowd scale) resizes the state, so it doesn't fling; a long frame (over 0.1 s) or a jump of the head (over half
  the dancer's size) restarts from rest. Deterministic (the determinism render test passes).
- Measured (13 hanging looks x all 543 mocap moves, 77000 s at 120 BPM): mean swing (tip off where it settles, in the
  head's frame, per unit length) 0.21-0.30 (classic 0.21 on the same moves), the busiest move 0.54-0.76. Into the
  body (each link at five points, the colliders as the sim sees them): over 1 cm in 0.17 % of frames, arms p99
  1.8 cm, p99.9 3.2 cm, worst 4.4 cm (arms), 4.8 cm (head), 7.7 cm (torso, a waacking move under a long hair chain);
  hand-made moves: over 1 cm in 3 of 74100 frames, worst 2.8 cm. Mostly where a joint can bend no further, so a link
  can't wrap round an arm.
- Cost: CPU per dancer per frame (hand-made moves, 60 fps) pigtails 0.55 -> 5.1 us, long 0.53 -> 2.3 us, mullet 0.53
  -> 3.4 us (step; building the parts ~1 us either way); a crowd of 30 adds about 0.06 ms a frame. GPU at 1080p:
  hanging pieces are more parts (pigtails 27 -> 33, mullet 26 -> 29, long the same): five dancers within noise
  (0.79-1.10 ms either way), thirty 2.49 -> 2.56 ms.
- Web preview: the same engine code (DancerRun), so `tools/dancer_web/build.sh` carries it; checked in node (every
  hanging style steps, all finite).

- Tests: tests/test_engine_hair.cpp (layout, every hanging look through the hand-made routines: finite, no jumps, out
  of the body; a spin flings the ponytail out and the volumes lag; upside down; entrances, stalls, Hair 0 and back;
  determinism; loose volumes move hair parts and never the head). Measurements: `reforce_engine_tests -tc="hair
  physics: measure*" --no-skip`.

### Long hair that bends (Peter, 2026-11-27)

"Long hair still doesn't really move": swings, bends and trails on spins, flicks where the arms push it, falls upside
down, the curls riding it. `reforce.Dancer.LongHair` (1 default = bends, 0 = the rigid turning tube above, rendered
exactly as before: offline frames byte-identical to main, Hair 1 and Hair 0); settings.json and `beatset
dancelonghair on|off` only: Peter compared, kept bending and dropped the panel selector (2026-11-27). Only with hair physics (Hair 0: the classic swing, never bent).
The long styles built on the curtain (long, bob, bangs, layers, half-up, shag; curls, bigcurls, hugecurls).

- **Why not pieces**: separate parts meet with round caps whose insides show through the face opening (the shards),
  and overlap or clip planes can't hide a seam both inside and out. So the tube stays **one part, drawn bent**: a
  second mesh (the capsule with 24 rings along its band, `capsuleMesh(32, 12, 24)`) and a vertex-shader bend
  (DancerPipeline `bendHair`; `bendHairPoint` the same in C++; the WebGL port in dancer_gl.js), one extra draw per
  pass for the bent parts (packed last). No seams anywhere: every point of the one surface moves continuously; the
  clip planes (face opening, hem, the layers' slant) are in the part's unbent local space, so they bend with it.
- **The bend** (`HairBend`, in `BodyOut::bend`; the instance grows 6 float4s, 304 -> 400 bytes): rigid with the head
  down to `y0`, below that each point follows one of three columns'
  curves, blended across the tube by local x / radius (back at 0, left / right sides at +-1). A curve is a cubic Bezier
  leaving the rigid part along the axis (no kink at y0), ending at the column's end along its last link (fitting the
  middle as well overshot into loops and shelves). A wall point is its column's anchor moved along the curve with its
  offset from the anchor turned as the curve turns (so a wall keeps its width; turning about the tube's axis instead
  lifted and dropped the side walls). Normals turn with it. Still, the bend is the identity (tests: < 0.2 mm).
- **Columns**: three chains (back, left, right; 3 links; root on the tube's wall at y0; parallel to the axis, the
  tube's own widening spreads the hem), all kept out of the head. `HairChainDef::cone`: the column's end may turn
  at most 66 degrees from hanging (link i i/3 of it), past that it turns back softly (30 % a sub-step: a hard limit
  fought the collisions and popped); upside down the cone opens towards 166 degrees, more near the root, so the hair
  falls. The first link (by the shoulder) doesn't collide with the arms: an upper arm raised through it flicked the
  whole side column round from its root in a frame; the arms push the lower two links.
- **Calmer, from higher** (Peter after trying it: "a bit calmer", and "could start higher vertically"): the bend
  starts 0.45 head radii below the tube's top (about ear height; first 1 radius, below the jaw), shape stiffness
  0.7 -> 0.9, the cone 80 -> 66 degrees, the relative damping x 1.35 (`HairChainDef::damp`; tails 1). Still looks the
  same (the bend is the identity at rest; rest views front, 3/4 and back: the settled droop differs by 0.2-5 % of
  the pixels, the curls up to 9 %, no shards, no scalp). Measured (`long hair that bends: measure the swing`; the
  columns' ends off where they settle, head frame, hand-made routines, five long styles; per unit length of the
  column, which is a third longer now): mean 0.169 -> 0.111, p90 0.316 -> 0.209, p99 0.632 -> 0.431, max 1.38 -> 1.07,
  in distance (long) mean about 0.29 -> 0.25 head radii; a hard spin flings the side column out 1.48 -> 1.26 R and it
  settles within 5 % 0.85 -> 0.48 s after; the hem in the spin test 1.18 -> 1.03 R.
- **Curls** (curls, bigcurls, hugecurls): every mass placed with onCurtain goes where the bend puts its rest point,
  so the lower masses ride the bent sheet and the top ones stay.
- **Looks** (contact sheets, scratchpad longhair/): long hair now swings out on spins (the hem up to 1 head radius
  off in a test spin), flicks to the side under waacking arms, wraps round the body and drops towards the floor in
  inversions instead of the rigid tube sticking out; hugecurls' lower masses sway with it. Not perfect: a side
  column pushed forward by an arm can fold so its inside (darker) shows for a moment; a fast flick reads as a flat
  blade from some angles; upside down the sheet curls (a C) rather than hanging straight, and an arm raised at the
  shoulder passes through the side hair (as it did through the old tube).
- **Measured**: hand-made moves, every hanging look (long styles bending): into the body over 1 cm in 3 of 74100
  frames (arms 2.8 cm, head 0.9 cm, torso 1.9 cm worst, the first links' arm contact not counted), largest point step
  0.59 per unit length (as before: < 0.8); the long columns' last link at most 74 degrees from hanging standing. CPU:
  step 2.4 -> 6.0 us per long-haired dancer, build the same (curls +0.9 us); 30 long-haired dancers at 1080p
  (offline, first version): CPU 0.31 -> 0.40 ms, GPU 2.75 -> 2.82 ms a frame; LongHair 0 costs what main did.
- Tests: tests/test_engine_hair.cpp ("long hair that bends": layout, still is the identity, smooth and length-keeping
  bend, normals, the curls ride it, switching restarts from rest, the cone, the bend starts at ear height);
  tests/test_render_dancers.cpp (drawn with the tube mesh: still, 2 of 108,000 pixels differ from the straight tube;
  spun, 15 %; skipped: rest views as PNGs, `REFORCE_REST_VIEWS=dir`). Swing and cost:
  `reforce_engine_tests -tc="long hair that bends: measure*" --no-skip`.

## Floor that reflects a wall of visuals (Peter, 2026-11-19)

"Seeing the visuals through the disco floor is a bit weird. It would be cooler if the floor reflected the visuals as
though the visuals were on a vertical wall behind the disco floor... or add this as an option while also maintaining
current behavior." `reforce.Dancer.FloorLook` = `mirror` (default) | `seethrough` (the original look); Floor selector
on the Dancers card. **2026-11-20: the see-through floor was removed** (Peter: "make the reflective dance floor the
only option"); the setting, the selector and the shader branch are gone.

- Mirror: the floor is opaque out to the frame's sides. Per pixel, the view ray reflects off the floor (it comes from
  the eye's mirror image below the floor) and is followed back to a wall at z = -2 (where the floor stops, on a tile line, since 2026-11-28: a hard edge as
  though the visuals were a wall standing on the floor, the last .4 of floor a little darker where the wall shades it;
  before, it faded out over the last tile behind
  the dancers); that wall point is projected with the stage camera and the visuals there (the full-resolution frame,
  with a little of its blurred copy: slightly glossy) are what the floor shows. Fresnel: stronger towards the back.
  Lit tiles glow on top; the grout dulls the reflection. Behind the floor's edge the visuals themselves are the wall.
- The reflection is of the visuals only (the frame before the dancers are drawn); the dancers aren't reflected yet.

## Mingle (Peter, 2026-11-20)

"I'm curious to explore a mode where they don't all shift from one 'mode' to another basically in sync. That looks
too much like a marching band formation ... something more natural in feel where people are just milling around."
The other social modes are crew-wide: one mode per 8-bar segment, pairs fixed by index (0+1, 2+3), call & response
and cypher turns on one shared 2-bar clock, so every pair re-forms and swaps at the same downbeat.

Social = `mingle` (`reforce.Dancer.Social`): engine::Mingle, a stateful planner in place of planStage. No crew plan;
each dancer is an agent:

- **Activities**, each with its own end (a whole number of beats, sometimes plus the off-beat, from when it began:
  changes land at different moments, not on the bar line): dancing on their spot (to the audience, turned their own
  way), showing off, wandering to a free spot (the one furthest from everyone among a few candidates, not too far a
  walk), taking a break near the sides or the back (moves at 55 %), walking over to someone free (who stops to wait
  and glances at them; they meet at arm's length from the side the walker comes from), walking over to join a group,
  watching someone showing off (in front of them, a little to the side; up to two watchers; the show-off half turns
  to them).
- **Personality** (seeded per dancer): sociable (more joining, longer in groups, more glances), restless (more
  wandering, shorter stays), showy (more showing off). Over many dancers the most sociable third spends ~40 % more
  time in groups than the least. (Since 2026-11-27 one personality for everyone: "Mingle only, one personality".)
- **Groups**: two meet -> a pair at the tilt they met at (partners: mirror images; face to face; call & response,
  swapping on the pair's own 2-bar clock); a pair may change how it dances at its own 8-bar marks. Someone joining
  makes 3-4 a horseshoe open to the audience (members keep their order round it, nobody crosses the middle): they
  dance to each other, and in about half of the group's own 2-bar turns one solos (half to the audience) while the
  rest cheer. Each member has their own time to leave; the last one left of a pair dances a moment and moves on.
- **Glances** (idea 4): every 1.5-6 s (sociable ones more often, in a group half as often, only at outsiders) a dancer
  looks at someone in front of them for 0.8-2.4 s, more likely someone showing off, walking past, or coming over to
  them; the head turns up to ~0.85 rad, eased.
- Its own beat clock follows the music but a jump (new track) moves it by at most half a beat, so schedules survive.
- Measured (6 dancers, 10 min at 124 BPM, simple walkers): alone 47 %, pairs 37 %, threes 12 %, fours 3 %; 653
  changes of activity, 13 % on a bar line; at most 4 of 6 change in any one beat (5 of 406 beats: separate events
  coinciding). With real dancers and steering, 3-12 dancers for 3 minutes: closest 0.355 by steering alone up to 6;
  with 9 or 12 one backstop push in 10800 frames.
- Not done: a drop moment everyone shares (idea 5, left out on purpose).

## Results (2026-11-18)

- All four phases built. 81 moves (29 footwork, 31 arms, 21 signature), 60-155 combinations per style; 12 content
  characters covering every style; Dance Party theme.
- Cost: 0.55 ms GPU for five dancers (113 parts) + the floor at 1080p, 4x MSAA; 0 render-thread allocations.
  2026-11-19: the capsule mesh is drawn indexed (378 unique vertices + 1920 16-bit indices per part instead of 1920
  vertices; pixel-identical output, 12 of 12 frames byte-equal): dancers alone 0.36 -> 0.25 ms for five at 1080p,
  0.53 -> 0.35 ms for nine; at 4K 0.82 -> 0.72 ms (five) and 1.10 -> 0.92 ms (nine).
  Later the same day the mesh went from 20 x 8 to 32 x 12 (858 unique vertices per part) so solid hair masses meet
  the head in a smooth hairline: five dancers + floor at 1080p 0.66 -> 0.83 ms GPU.
- Lighting: the visuals tint the dancers (a red frame makes them clearly redder than a blue one, test); they never go
  darker than 60 % of the studio light so they read on a black frame.
- Bright visuals (Peter 2026-12-05: "sometimes a combination of bright background, and maybe lasers or other
  illumination, can make them too white and blown out in places"): lit from bright visuals a surface takes up to
  about 2.4 times the studio light, plus the rim, the highlights and the stage's lights, and the 8-bit stage clipped it.
  Five dancers over a white frame: 58 % of their pixels clipped a channel and 13 % went flat white (white shirts,
  skin, blond hair, no shading left); over saturated magenta or green 40-57 % clipped a channel (skin flat pink or
  lime, green hair turned yellow). The ball, lasers and sparks added a point or two (the ball's beams in the haze
  striped them white).
  - shadeBody's color past kBodyKnee .75 eases towards kBodyCeiling 1 (its brightest channel; the color scaled as a
    whole, its hue kept), the lens and the self-lit neon and mirror ball aside. Below the knee nothing changes: on dark
    visuals they are as before (mean luma 53 both).
  - The ball's beams in the haze go on as a screen (dst + beam x (1 - dst)): the same over the visuals (the stage
    target is clear there), but never clipping a lit dancer they pass in front of.
  - Clipping over the six frames of the test, alone and with the ball, the lasers or the sparks: at most 1.1 % (white
    frame with the ball; .3 % is the self-lit glow sticks). Tried and left out: compressing the visuals' light before the toon shading as well (more
    form on a white frame, but murky over saturated green). Snapshot sheets: the "bright visuals views" test
    (REFORCE_BRIGHT_VIEWS=dir); ~/reforce/blowout_previews.
- Not done yet: `Face=` images, per-dancer trails into the feedback. (Hair in motion: 2026-11-20, below.)

## Later

Friends' faces (`Face=` images), props (glow sticks), solos/spotlights, a trail silhouette into the feedback, crowd
mode (many tiny dancers), walk-ons from the side.

## Mocap moves (Peter, 2026-11-21)

"I'm curious to explore some other sources for dance moves." Moves recorded from real dancers, played through the
same rig: the IK still places hands and feet, so feet stay planted and the cartoon proportions hold.

- **Source: AIST++** (Google, 2021; annotations CC BY 4.0, credited in content/README.md): 3D keypoints (COCO-17,
  cm, y up, 60 fps) of 30 dancers in 10 genres: break, pop, lock, middle hip-hop, LA hip-hop, house, waack, krump,
  street jazz, ballet jazz. Every clip is cut to its music: a basic clip (sBM) is exactly 16 beats, an advanced
  routine (sFM) 64, from frame 0 on the beat, at the tempo of its music ID (80-130 BPM, house 110-135). Checked:
  the lengths are 16.0 / 64.0 beats at those tempos, and dancers of the same choreography agree on where the beats
  fall measured from frame 0 (0.6-0.86 phase agreement against about 0.3 by chance). The music itself is no
  longer downloadable (its storage host is gone); it isn't needed.
- **Importer** (tools/aist_import, Python): `retarget.py` turns every frame into size-free channels (DanceClips.hpp
  lists them): the body's spot and heading (the pelvis smoothed over about a beat), pelvis offset and yaw / roll /
  pitch in the body frame, chest relative to the pelvis, head relative to the chest (neutral pitch calibrated over
  the set), each wrist from its own shoulder in arm lengths (chest frame; stretched arms clamped to 1.1), each ankle
  in the body frame (across in stance half-widths, else leg lengths), toes following the knee, heel lifts, and the
  **bend hints**. Joint angles take the smaller of the two Euler solutions and are clamped to what a body does
  (a head turned "backwards" is the tracking flipping); only the body's heading is unwrapped (spins add up).
- **Loops (Peter, 2026-11-21: "16 bar loops")**: a move is a whole clip. A basic move is its 4 bars (one step,
  repeated); a routine its 16 bars (a phrase); a routine that can't be used whole gives its better clean 8-bar half.
  Loop closing: the last 2 beats blend into the start (the rest stays as recorded; a ramp over 16 bars pushed arms
  far out), travel and turning are evened out over the loop, and travel stays within 0.75 leg lengths of the spot
  (eased, at most 1.3x: crowd avoidance knew only spots then; keepApart keeps the bodies apart too since 2026-12-03). Short tracking glitches (a hand, foot or hip jumping 0.6
  limb lengths in a 16th of a beat, an angle 0.8 rad) are bridged by a straight line, up to 4 % of a move.
  Left out: floor work (hips more than 0.45 leg down: freezes, drops; most break routines), lying or upside down
  (break floor work since 2026-11-27 in its own file: "Break floor work" below).
- **Tempo (Peter: "I generally DJ between 120 and 130")**: of each basic choreography's dozen performances, every
  usable one recorded at 120-130 BPM is kept (Peter, 2026-11-21: more performances per basic move, now that the
  dancers use only these; different dancers do the same step differently), at least 2 (the best of the rest by
  score, where a tempo outside 120-130 costs 0.03 per BPM, plus the loop closure, steady tracking and movement).
  Labels: "house basic 1 · dancer 19 · take 2" (takes numbered per dancer, slowest first). The choreographer weights
  mocap moves by tempo too (1 within 118-132, less further off, at least 1/3), since every usable routine is kept.
- Result: 543 moves: 376 basic (4 bars), 123 routines of 16 bars and 44 of 8. Basic / 16-bar / 8-bar per genre:
  house 60 / 13 / 4, pop 40 / 20 / 0, lock 40 / 16 / 4, break 20 / 1 / 6, middle hip-hop 39 / 17 / 3, LA hip-hop
  40 / 21 / 0, krump 37 / 9 / 8, waack 35 / 14 / 5, street jazz 36 / 3 / 12, ballet jazz 29 / 9 / 2. Recorded at
  120-130 BPM: 438. content/Moves/aist.moves, 11 MB: channels quantized to 8 bits over their range within a move
  (about 2 mm on a character, half a degree), the body's heading 16 (spins).
- **Bend hints** (`DancePose::elbowL/R`, `kneeL/R`): the direction the elbow (chest frame) or knee (body frame) bends,
  its length how clear the bend is (0 straight .. 1). The rig turns its own pole (elbows back and out, knees forward)
  towards the hint by that much, so procedural moves (no hints) are unchanged and a crossfade between the two is
  smooth. Mixed, mirrored and blended like the targets (`kPoseFloats` 35 -> 47).
- **Hands on cartoon shoulders**: our shoulders are wider for the arms than a person's (half-width 0.64 arm against
  0.38), so a hand moving in towards the middle is pulled in by the difference (claps meet in the middle), never
  further from its shoulder than the dancer had it or an arm's length. Arms through the head: the rig's swing-away
  (below) handles it as for every move.
- **Engine** (engine/DanceClips): `loadClips` at startup (main.cpp, `<content>/Moves/aist.moves`) adds each loop to
  `moveLibrary()` as a Full move (`MoveDef::clip`), tagged with the styles its genre joins: house -> house, rave;
  break, krump, LA hip-hop -> hip-hop; middle hip-hop -> hip-hop, pop; pop -> pop, robot; lock -> retro, disco, robot;
  waack -> disco; street jazz -> pop, chill; ballet jazz -> chill. Energy by thirds of motion within the genre.
  `clipPose` plays a loop at a beat phase (Catmull-Rom) for any skeleton (lengths times its arm / leg).
- **Choreographer**: `reforce.Dancer.Mocap` (0..1, default 1 since 2026-11-21, Peter: "move to using entirely these
  motion capture moves"; settings.json only: the card's slider was removed the same day, Peter: "if I really want the
  hand-made moves back I can mess with settings later") is the share of routines that are a mocap move of the dancer's style (by
  energy and tempo, never the same twice running). At 1 the hand-made moves are unused (kept: the setting brings them
  back). Still hand-made: the hello / goodbye waves and the reactions (watching, cheering: social modes and mingle).
  A **drop** starts a high-energy (hype) mocap move of the style on the drop, by the same share, instead of the jump. **Routines play whole**
  (Peter, 2026-11-21: "getting the 16-bar routines to always play at least the full 16-bar routine would be good
  ... fine to start them on either 8 or 16 bar points"): a routine (16 bars, or an 8-bar half) is only picked on an
  8-bar point of the phrase (bar 1 or 9) and plays from its own bar 1 to its end (a routine started on bar 9 runs
  over the phrase line to the next bar 9); anywhere else a basic move fills in: on the phrase's 4-bar grid
  (`Routine::origin`; joining mid-cycle when picked off it), finishing its cycle, changing on the phrase line at the
  latest. A drop still cuts in. **Balance** (Peter: routines "50% of the time", then "roughly 60%"): on an 8-bar point a
  routine is started with chance `kRoutineChance` (0.43), else basics, then the move within that group by energy and
  tempo (by count alone routines were 26-42 % of the time). Every routine fills 16 bars (an 8-bar half twice), so the
  share is 2p / (1 + p): measured 59 % in every style (20 dancers x 512 bars each, no breakdowns or drops). In steady play every basic move plays its
  full 4 bars; shorter only after a drop off the 4-bar grid (the next basic joins its cycle to get back on it). No style groove is added on top (the recording has its own).
- **Trying moves** (Dancers card, "Mocap moves"): Style + Move, Prev / Try / Next: `beatset dancetry ID` (or the
  label; `off` to stop; not saved) makes every dancer loop that move from its own bar 1, starting on the next bar
  line, no drops in between.
- Tests: tests/test_engine_danceclips.cpp (the file loads, every genre has basic moves and routines, broken files
  refused, every move finite / above the floor / in reach / continuous round its loop for three body shapes, sizes
  follow the skeleton, hints steer elbows and knees, the Mocap share, trying a move from the next bar line).

## Past guests (Peter, 2026-11-21)

"Keep guests last sign-on available as something I could launch manually and indefinitely." A guest's check-in
puts them on stage for `reforce.Guests.Minutes` (30) and then they leave; before this reforce kept nothing of them.

- **Guest book** (web/GuestBook): every check-in (not a blocked guest's) saves or updates the guest's latest dancer
  as a scene file in `Guests/` next to settings.json: their scene text (look, Style, Name) plus `Guest="<id>"` and
  `Seen="<ms>"`. Files are named after the guest; names need not be unique (the service tells guests apart by a random
  id), so a second "Sam" is "Sam 2.txt", and a guest who changes their name moves to a file of the new name. Written
  to a temporary file and renamed over the old one. Photos are never involved (the service never keeps them).
- **Bringing one back**: the Dancers card's **Past guests** list (newest first, blocked guests left out): name, style,
  when last seen, and **Bring on**, or "on stage" while they dance. `beatset guestcall ID|NAME`. A guest brought on by
  hand stays until sent off or Clear (no time limit), keeps their name tag, and is the same guest as far as reforce
  is concerned (`DancerSpec::guestId`, also read from the file's `Guest=` key): blocking, messages and "checked in
  again (already dancing)" work as for a check-in. Not in the slideshow.
- The book is read at startup even without the network (a test copy can bring guests on); only a real check-in
  writes it.
- **Before the guest book** existed guests are imported from the guest service with `reforce --import-guests
  FILE.json` (a JSON list of {id, name, dancer, at}, e.g. from the maintainer's Cloudflare D1 database: `npx wrangler d1 execute reforce-guests --remote
  --json --command "SELECT g.id, g.name, g.dancer, (SELECT MAX(at) FROM checkins c WHERE c.guest_id = g.id) AS at
  FROM guests g"`): done once (2026-11-21) for the guests from before.
- Tests: tests/test_web_guests.cpp (kept, named, numbered for repeated names, updated, renamed, read back, imported;
  file names from any name).

## Mingle only, watching with mocap moves (Peter, 2026-11-21)

- **Always mingle** ("make mingle the only social mode I do"): the Visualizer plans every step with engine::Mingle;
  the Social and Moves (crew sync) menus are gone from the Dancers card and `reforce.Dancer.Social` / `Sync` are not
  read (the formations and sync modes stayed in engine/Dancers and its tests until they were removed 2026-11-27).
- **Watching is AIST too** ("move to 100% AIST"): measured before, a mingling dancer spent 9-11 % of the time
  watching someone (cheering a soloist, hyping someone showing off, a partner's turn) with the hand-made claps,
  points and nods; now `watchPose` dances a basic mocap move of their own style (calm ones only until 2026-11-27, then any energy:
  Peter, "I don't want to restrict the watchers' moves as much"), a new one every
  4 bars (seeded per dancer); since 2026-11-27 also whole routines (Peter: "watchers should also dance full 16-bar
  routines"): per 16-bar block of the watcher's clock a routine about as often as a dancer picks one
  (kRoutineChance; an 8-bar one plays once and the second half is picked afresh), else basics; standing moves only, never floor work; turned towards the one watched (the stage sets the facing and the head turn). The
  hand-made reactions remain only when the Mocap share is 0. What is left hand-made: the hello and goodbye waves,
  and the walking steps (below).
- **Walking** (unchanged): the stage moves each dancer's spot; the dancer glides there on a critically damped
  spring (at most 0.75 units/s, a body is about 1 tall), turned partly towards where they're going. While moving
  (over about a third of top speed) the feet take real steps: on each 8th note the foot furthest from where it
  should be swings there in 0.4 beats with a small lift, the other stays planted; the body bobs a little on the
  beat. The rest of the body keeps dancing its move. Walking eases in and out (about a quarter of a second), so
  the dance's own footwork returns when they arrive.

## Name tags: guests only (Peter, 2026-11-21)

"Guests name tags always show, and generated dancers tags never show. No need for a control panel item": a tag is
drawn over a dancer whose file sets `Name` (stream guests, past guests brought back), never over generated dancers;
the Names menu (named / all / off, `reforce.Dancer.NameTags`) is gone.

## Jazz split, style buttons (Peter, 2026-11-21)

- **Jazz split in two** (Peter, after the numbers: ballet jazz turns 51 degrees a beat against 11-30 for every other
  style, a foot off the floor half the time, arms up a quarter; street jazz is slow, compact and the sharpest of all,
  closer to pop): **jazz** is street jazz, **ballet** is ballet jazz (`Style::Ballet`; the old "chill" reads as jazz, Peter).
  9 styles. Looks: jazz dresses from the old pop wardrobe, ballet from chill (60 %) or pop. Moves: jazz 36 basic, 3
  routines of 16 bars and 12 of 8; ballet 29 / 9 / 2.
- **Every routine fills 16 bars**: an 8-bar half plays twice (street jazz, with 3 whole routines, still dances
  routines half the time; it measured 40 % with halves played once). **Since 2026-11-27 an 8-bar routine plays
  once** (Peter: don't force repeats; a random one is fine): the next 8-bar point picks afresh. The routine chance
  allows for the candidates' length instead (kRoutineShare 0.6: p = s / (s + (1 - s) E), E their weighted length in
  8-bar units; 0.43 for whole routines, 0.6 for 8-bar ones): routines measured 57 % house, 55 % hip-hop, 58 % jazz.
- **Panel**: the "New dancers in these styles" chips (always all on, Peter: "doesn't do me much good") became one
  **New dancer** button per style (`switch:dancer:Random <Style>`), and the Dancers card has no library list any more
  (only the Random entries were left in it; Past guests has its own list). `reforce.Dancer.RandomStyles` stays, in
  settings.json only, for Start next and the slideshow. The buttons sit three to a row; blocked guests (✕ unblocks)
  are listed at the end of the Past guests section (Peter: blocking won't be common).

## Styles are the dance genres (Peter, 2026-11-21)

"Choosing a dance move genre should be the top-level thing, and then choosing an appearance to go with it should be
secondary." The dancer styles are now the AIST++ genres, two pairs combined and two renamed (Peter: "I'm at least not
familiar with those terms"): **house**, **pop** (popping), **lock** (locking), **break** (breaking; toprock only, the
floor work is left out), **disco** (waack), **stomp** (krump), **hip-hop** (middle hip-hop, labeled "party hip-hop",
and LA hip-hop) and **jazz** (street and ballet jazz). `Style` in engine/DanceMoves: House, Pop, Lock, Break, Disco,
Stomp, HipHop, Jazz (+ Ballet, below).

- **Moves**: each AIST genre is exactly one style (DanceClips `clipGenreStyle`), so a dancer dances only its own
  genre(s); the old genre -> styles table is gone. Basic / 16-bar / 8-bar moves per style: house 60 / 13 / 4, pop
  40 / 20 / 0, lock 40 / 16 / 4, break 20 / 1 / 6, disco 35 / 14 / 5, stomp 37 / 9 / 8, hip-hop 79 / 38 / 3, jazz
  65 / 12 / 14 (tested: every style has at least 20 basic moves and 5 routines).
- **Looks**: `generateDancer` keeps the wardrobes written for the old styles and dresses each new one from the closest:
  house from house (30 % rave gear: neon, glow sticks, dyed hair), pop from robot (grays and one bright accent,
  visors), lock from retro (70s: stripes, pompadours, moustaches, aviators), break and hip-hop from hip-hop (hoodies,
  caps), stomp from hip-hop in a hard, dark palette, disco from disco (sequins, suits, afros), jazz from pop (60 %) or
  chill (40 %).
- **No named characters**: the eight (Coco, Dex, Moss, Nia, Ozzie, Pip, Theo, Vera) and the old Random entries are
  gone; content has one `Random <Style>` per style. The panel's "New dancers in these styles" chips are the 8 styles.
- **Old names still read** (`parseStyle`): robot -> pop, rave -> house, retro -> lock, chill -> jazz, plus the dances'
  own names (popping, locking, breaking / b-boy, waack / waacking, krump, shuffle, street / ballet jazz, middle / LA /
  party hip-hop), so saved settings, old scene files and stream guests' Style= keep working.
- **Hand-made moves** (unused at Mocap 1): tagged with their old styles, each counting for the closest new ones
  (hip-hop -> hip-hop, break, stomp; robot -> pop, lock; retro -> lock, disco; rave -> house; chill -> jazz); the feel
  per style reuses the old styles' values.
- **Move browser**: Style is the 8 styles; within one, basic moves first, then routines; hip-hop and jazz keep the
  genre in the label ("party hip-hop basic 3 · dancer 23").
- **The /dance page's preview dances them too** (Peter: "can people see some actual example moves for their dance
  style?"): `tools/aist_import/web_moves.py` writes a web sample, per style 3 basic moves (120-130 BPM first, the
  most movement, different choreographies, both genres for hip-hop and jazz) and 1 routine (a whole 16 bars where
  there is one): 32 moves, 645 KB, `moves.bin` next to dancer.js (tools/dancer_web/build.sh makes it). dancer_gl.js
  fetches it after the first frame and calls `dancer_moves` (DanceClips `loadClipsFromMemory`), then makes the
  dancer again; dancer_wasm cycles through the style's moves in order, each from its bar 1 on a bar line (basics 4
  bars, then the routine), no button (Peter: "just cycle through what's there"). Until the file arrives, or without
  it, the hand-made moves.

## Dancers reflected in the floor (Peter, 2026-11-20)

"Can the dancers' reflections show up in the disco floor in a subtle but nice way?" `reforce.Dancer.Reflection`
0..1 (default 0.35; Reflections slider on the Dancers card).

- The bodies are drawn a second time mirrored under the floor plane (`body_reflect_vs`: world y and the normal's y
  negated), shaded like them (`shadeBody`, winding flipped), 15 % darker and fading with depth below the floor
  (exp(-2.4 depth)), **opaque with depth into their own half-size target** before the stage pass, so each pixel holds
  only the nearest surface. `floor_fs` then blends that image into the floor once (premultiplied, under the grout
  lines and shadows), where the floor is. A first version blended every body part into the floor on its own, which
  doubled the reflection wherever parts overlap (knees, elbows, hair over the head).
- Half size keeps it cheap and slightly soft, like a glossy floor. It never raises the Syphon alpha's opaque share.
- Test: tests/test_render_dancers.cpp (under the feet changes with the strength, the body and the floor elsewhere
  do not).


## Break floor work (Peter, 2026-11-27)

"Extend the dancers' moves to the break floor work the AIST++ import left out": footwork and drops, freezes, power
moves. A prototype: content/Moves/aist_floor.moves, loaded after aist.moves, off until weighted in.

- **What was dropped** (raw keypoints; per frame "floor" = hips more than 0.45 leg down, the spine within 60 degrees
  of level, or head below hips): break basics 41 % of frames (60 of 120 clips with some: choreographies 7-10 are
  floor footwork from start to end, 5 a toprock with a drop), break routines 30 % (20 of 21 clips; 6 % of frames
  upside down). Other genres hardly: street jazz routines 22 % (knee work), ballet jazz / house routines 6-8 %, the
  rest under 3 %; not imported (Peter asked for break).
- **Tracking on the floor**: bones' length off by 20 % or more in 0.4 % of standing break frames, 5.8 % of floor
  basic frames, 43 % of floor routine frames; joint jumps (15 cm in a frame) 0.2 / 1000 standing, 14 / 1000 floor
  basics, 230 / 1000 floor routines; left and right swapped 9 / 1000 there (never standing). Floor basics (footwork)
  track about as well as standing (median bone error 0.03-0.06). Upside down, the hips' width wobbles by half and
  the face (nose, ears) flips. The two routines with real power moves (7, dancer 4; 14, dancer 5: by the look of
  them windmills / back spins) are garbage (bone error median 0.3-0.9, limbs flying): unusable. What survives as
  "power" is short inversions: kick-ups into a handstand, hand hops, rolls over the shoulder.
- **Freezes**: none in AIST++ worth the name. The longest hold off the feet anywhere in break is 2 beats (routine 5,
  lying); everything else held still on the floor is a routine's final pose. The tier exists (engine and importer)
  with 0 moves.
- **Importer** (tools/aist_import/build_floor.py; retarget / build_moves get a `floor` path, the standing path
  untouched: aist.moves rebuilds byte-identical): joints smoothed over 1.5 frames, the hips' and shoulders'
  left-right lines over 4; the pelvis follows the spine (not 65 % "up"); its whole turn in the body frame is a
  quaternion (`hipQx..w`; the Euler hip angles stay 0: they lock lying on the side, and were clamped to +-1 rad);
  the body's heading from the pelvis's facing plus the spine's lie, smoothed as a vector (lying, the facing is
  vertical; upside down, the spine); head and toe angles smoothed (a 16th of a beat) and not counted as glitches;
  `clear`: how far the upper body's lowest point (hands, elbows, knees, shoulders, pelvis, the top of the head) is
  above the floor, / leg. Kept where the source bones hold (median error < 0.15, < 10 % of frames off by 30 %),
  glitches bridged up to 16 % of a move (standing: 4 %), loops close over 4 beats (standing 2; at most an 8th of a
  move). Moves: the floor basics' 120-130 BPM performances; every break routine build_moves left out, whole, else its
  better clean half, else clean 4-bar stretches with floor work (no overlap, the most daring first). Ids
  `aistfloor:` (a routine may be in both files: its clean standing half in aist.moves, the whole here).
- **Tiers** (the move kind's bits 4-5, `ClipInfo::tier`; per beat, on the floor = hips low, the pelvis past 60
  degrees or the upper body touching): flips (3; first called power) = upside down (pelvis past 120 degrees) or
  rolling face down to face up, 2 beats or more; else floor (1; first called footwork). A move's tier is the most
  daring thing in it. (Freezes, 2, were looked for and none found; dropped 2026-11-27, below.)
- **Result** (first build): 33 moves, 932 KB: 29 footwork (the 16 floor basics, choreographies 7-10, dancers 5 and 6,
  120 and 130 BPM; 10 whole routines, 1 half, 2 four-bar stretches), 4 power (routines 5, 20, 21; 13 bars 7-10).
  Most floor routines were mostly toprock with a drop in them; pruned 2026-11-27 (below).
- **Engine**: `DancePose::hipQx..w` (applied before hipYaw / roll / pitch; exactly identity for standing moves,
  so the rig skips it), `ground` (floor moves 1) and `clear` (`kPoseFloats` 47 -> 53). `mix` takes the quaternion
  the short way round, `mirrored` negates its y and z, clipPose lines up the four Catmull-Rom samples' signs, and
  DancerRun keeps the raw pose's quaternion on the side of its last output so inertial blending never crosses a
  sign flip. **groundPose** (DancerRig, after the energy mix in DancerRun::step, before the hair): the upper body
  (head ball, pelvis, chest, shoulders, elbows, hand balls, knees, by the rig's own IK) moved up or down so its
  lowest point is at `clear` where the move has it near the floor (fully below 0.05 leg, none above 0.25 leg: a
  toprock in a floor routine keeps its own hips), and never below the floor; feet in the air move with it, planted
  feet stay. It moves `hip.y` only (twice, the knees follow). 0.18 us a pose. Our big heads and short arms are why
  it is needed: a headstand's head is 2-3 times a person's, so the body stands higher on it.
- **What assumed an upright dancer** (first build; hair, name tags and shadows fixed 2026-11-27, below), and what happens now: the 0.45 hip and 1.2 rad tilt filter (floor file only:
  replaced by tracking checks); the clamped Euler hip angles and the "smaller solution" (quaternion); the pelvis
  leaning only partly with the spine; the heading from the pelvis's facing; only the feet touching the floor
  (groundPose); arms swung away from the head (faded out for `ground`: on the floor hands are planted by the head
  and the swing jumped by up to 0.35 a 16th of a beat); walking steps replacing the feet (not while `ground` >= 0.5:
  the spot glides instead); humanize's deeper knees (groundPose corrects them); watching someone (never a floor
  move). Left as they are (notes): **hair** hangs from the head's frame plus gravity, so upside down the tips sit
  above the head and big hair can brush through the floor (groundPose holds the head ball, not the hair; hats too);
  the hair code is being changed elsewhere, so not touched here. **Name tags** follow the head top low-passed over
  0.6 s: they sink to the floor in a drop (guests only; a floor guest's tag would want a floor of its own, e.g. at
  least half standing height). **Shadows**: the body's blob shrinks with the head's height (headCenter.y / 0.82), so
  a body lying down casts almost none. **Crowd spacing** knows only spots (`kMinApart` 0.38, `kBodyRadius` 0.21):
  a dancer lying is about a body long, so neighbors can overlap the legs. Travel is held to 0.75 leg lengths as
  for every move. Heading unwrapping (spins add up) and the floor reflection needed nothing.
- **Settings** (first build; settings.json only, 0..4, default 0 = off): `reforce.Dancer.Footwork`, `Freezes`,
  `Power`, each tier's weight against a standing break move. Since 2026-11-27 (below): `reforce.Dancer.FloorMoves`
  alone, default 0.5. Trying a move (the Dancers card's Mocap moves browser, or `beatset dancetry LABEL|ID`) plays
  any floor move regardless.
- **Web preview**: the same engine code (it compiles and grounds); its moves sample (web_moves.py, from aist.moves)
  has no floor moves, as the app's default has none.
- **Measured** (tests/test_engine_danceclips.cpp, "floor work"): standing dancers render byte-identical to before
  (12 offline frames of five generated dancers incl. two break, against a build of the previous commit); every floor
  move finite for three body shapes; never more than 3 cm through the floor (hair and shoes aside); where the source
  dancer's upper body touches the floor, ours does in 13,186 of 13,188 samples; a hand, foot or the head moving 0.2
  (a fifth of a body) in a 16th of a beat in 5 of 81 standing break moves, 11 of 87 footwork, 10 of 12 power (kick-
  ups and flips are fast, and power loops close by blending a 4-beat flip back to standing); fastest 0.33 / 0.38 /
  0.32. By eye (offline frames): footwork reads as footwork (low crouch, a hand down, legs sweeping; the face-down
  basics 10 come at the camera head first, as the source dancer faced); inversions land on the head and hands with
  the legs up; the big cartoon head fills the frame up close.
- **Other sources** (not downloaded; for power moves and freezes, which AIST++ can't give; licenses as I remember
  them, to be checked before any use): AMASS (SMPL fits of many mocap sets; non-commercial research license),
  Motorica Dance (CC BY-NC 4.0, I believe), BRACE (Red Bull BC One battles, break-specific, keypoints from video, so
  the same tracking problem upside down; license to check), FineDance and PopDanceSet (research only), Mixamo
  (keyframed mocap with windmills, headspins, flares and freezes; free to use in a project, not to redistribute the
  files, so the GPL repo couldn't ship them). None is as open as AIST++ (CC BY 4.0).
- Not done: freezes (no source); power moves worth the name (no source); floor work for other styles.

### Peter's feedback on the floor moves (2026-11-27)

Peter tried them: "footwork" vs "power" confused him, many looked like nothing new, the hands don't quite touch the
floor, the head-first floor basic 10 was hard to find; big hair, long hair and hats went through the floor. He
approved four fixes:

- **Sorted by how much is on the floor** (build_floor.py `MIN_FLOOR`, so a rebuild reproduces it): a move on the
  floor (`clear` under a quarter leg, or the pelvis upside down) less than 25 % of the time is mostly toprock with a
  drop or some floor work in it: first left out, then (Peter, same day: "more break variety") kept as a **standing
  break move** (tier 0, a plain label "break routine 3 · dancer 4", picked like any break move, not gated by
  FloorMoves): routines 3 (17 %), 6 (4 %), 9 (6 %), 10 (18 %), 19 bars 1-8 (14 %), and the 4-bar stretches 8 bars
  13-16 (17 %) and 13 bars 3-6 (0 %). None goes upside down for 2 beats (6 and 9 for a moment: 2 and 4 % of the
  samples). The rest are **floor moves** (22): the 16 floor basics (96-100 % on the floor) and routines 2, 4, 11,
  15, 17, 18 (29-55 %). aist.moves rebuilds byte-identical; aist_floor.moves 29 moves, 845 KB.
- **Renamed** floor (low work on the hands, knees and hips) and flips (goes upside down): labels "break floor basic
  10 · dancer 5 · take 1" (`reforce.Dancer.Floor` is the disco floor, hence FloorMoves). The freeze tier is gone (a
  file's tier 2 reads as floor). The Dancers card's Mocap moves list has the floor moves as their own entry after
  break, **break floor (22)** (`library.danceMoves[].tier`); the standing ones with floor work are under **break**;
  Try and `beatset dancetry` by id or label as before.
- **Flips eliminated** (Peter, same day): build_floor.py finds them (routine 5, 13 bars 7-10, 20, 21) and leaves them
  out; no `Flips` setting or list entry (the engine keeps the tier: a file's flips would never be picked). For coming
  back to flips / power moves, what was learned: the inversions in AIST++ are real (on the raw keypoints the
  shoulders 23-42 cm below the hips, the hips 49-87 cm up, in 92-100 % of the inverted samples, held 2-3 beats:
  kick-ups into a handstand), but upside down the tracking wobbles (the hips' width by half, the face flips; bone
  error 0.06-0.22 there against 0.03-0.06 standing), and the two routines with real power moves (7, 14) are garbage;
  our big head and short arms: upside down the head reaches the floor before the hands, so 23 % of the samples
  with the source's hand down still float (77 % within 1 cm after planting, 90 % within 6.8 cm), and a top hat
  stands the dancer on the hat (it would want to fall off or tilt); candidate sources (licenses to check): Mixamo
  (keyframed windmills, headspins, flares, freezes; usable in a project, files not redistributable, so not in the GPL
  repo), BRACE (Red Bull BC One battles, keypoints from video: the same tracking problem), AMASS, Motorica Dance,
  FineDance, PopDanceSet (research / non-commercial licenses). Ideas: stretch the arms a little (cartoon) while a
  hand is planted upside down, tuck the head, knock a hat off on a headstand.
- **Planted hands**: the importer writes each wrist's, knee's and the head's own clearance (`floorHandL/R`,
  `floorKneeL/R`, `floorHead`, / leg, 0..0.5; not scored in the loop closing, so no choice changed). loadClips makes
  a plant weight per hand from it (1 under 2 % of a leg, 0 over 7 %, widened and smoothed over an 8th of a beat so
  a slap eases down), `DancePose::plantL/R` (`kPoseFloats` 55; mixed, mirrored, blended like the rest). groundPose,
  after holding the body to `clear`: each planted hand's target moved down (chest frame, within the arm's reach) until
  the hand ball's lowest point (the ellipsoid buildBody draws) is on the floor, by `plant` of the way; where the arm
  is too short the body is lowered, at most 0.12 leg and never putting anything else through the floor. Measured
  over every floor move and three body shapes, where the source wrist was down: floor tier, hand ball bottom median
  0.04 cm, 90 % 0.9 cm, 91 % within 1 cm before; planted median 0, 90 % 0.02 cm, 99.3 % within 1 cm (worst 9.7 cm
  where the 0.12 leg cap binds); the standing break routines with floor work 89 / 93 % within 1 cm (flips, before
  they went: 55 / 77 %). Never more than 0.07 cm through the floor; no faster hand than before. Knees (not moved):
  where the source knee is down ours is at median 0.05 cm, 90 % 4.2 cm. The source head is on the floor in 36 of
  37,707 samples (median 0.8 cm off; all in the flips): the floor work is on the hands.
- **Hair and hats out of the floor**: `headExtent` (once per look, the first floor move): up to 64 points on the
  outside of every head part that moves with the head (hats, big hair, buns, spikes, shells, ears, glasses; not
  `BodyPart::hangs`: chain links, the long hair's tube, the curls riding it), in the head frame; groundPose counts
  them with the body (1 cm margin: big hair lags a little). Hanging hair: each chain kept as far above the floor as
  it is drawn thick (`HairChainDef::floor`; the curls' columns as far as the curls reach). What still dips under
  (the lag, hair lying on the floor) is cut off there when drawn (hair materials only, DancerPipeline). Measured
  (tests/test_engine_hair.cpp: every hairstyle, and cap / beanie / top hat / headphones on afro, huge curls, short,
  long and bun, on floor basic 10 and the three flips then): deepest through the floor before / after: hats and
  ears 25 / 0 cm (a top hat on a headstand), hair with the head 17.6 / 3.4 cm (anime spikes lagging; afro 17 / 1.2),
  hanging 17.8 / 4.4 cm (huge curls). (The test now uses floor basics 10 and 8, floor routine 11 and break routine 9:
  hats 0, hair with the head 1.9 cm.)
- **Name tags** keep at least 55 % of the highest the guest's head top has been (standing). **Shadows**: the body's
  blob as big as the body in floor work (it shrank with the head's height, made for the entrance pop), and one more
  under the head while it is near the floor (up to 4 a dancer, 136 in all).
- Standing dancers render byte-identical (offline frames of 5 and 6 generated dancers, against a build of main),
  except single pixels where HugeCurls' lowest curls already dipped through the floor in a deep crouch: now cut there.

### Floor moves by default, and bust a move (Peter, 2026-11-27)

- **Break dancers mix floor moves in by themselves** (generated dancers and guests whose style is break; nothing to
  set): `reforce.Dancer.FloorMoves` default 0.5 (each floor move's weight against a standing break move; 0 = never,
  as before up to 4), and the music has a say (Choreographer::pick): x1.6 in a breakdown (build 0.05-0.6), x0.15
  while a build climbs (over 0.6), x2.2 after a drop (drop over 0.2, also the drop's own hype pick), x1.4 on a phrase
  line; a floor routine (16 bars) never right after another. Measured (tests/test_engine_danceclips.cpp, six break
  dancers each held in a section): groove 28 % of the mocap picks are floor moves, breakdown 46 %, build 7 %, after
  drops 35 %; FloorMoves 1 instead: 41 % (92 of 222). Other styles never.
- **Bust a move** (first called break time / "Break it down"; a stream guest's "Bust a move", or `beatset dancebust
  ID|NAME|#N` and the Dancers card's per-dancer **Bust a move** button): any dancer, any style, from their next
  8-bar point plays two whole 16-bar break routines with floor work in them, different ones back to back (32 bars),
  then their own moves again
  (Choreographer::bustMove; the set: the floor routines 2, 4, 11, 15, 17, 18 and the standing ones with floor work
  3, 6, 9, 10; not the 4-bar floor basics). The routines play whole (no drop cuts in); routine changes cross-fade as
  usual, the stage's own blending carries the rest. Meanwhile the dancer isn't directed (no partner to mirror, no
  watching): Mingle (`MinglePerson::bustMove`, from the moment it is asked) takes them out of any group at once and
  has them show off where they are: nobody walks over to join them, they walk to nobody, neighbors may come over to
  watch (measured: watched 116 % of the time summed over watchers; moved at most 0.19 by the crowd). Asked again while
  on: ignored. The panel's dancer list marks it (`danceRuns[].bustMove`).
- Found on the way: a 16-bar routine starts only on an 8-bar point of the phrase, and the check was exact (1e-6
  beats), but each dancer's own beat (humanBeat: timing lean, drift, feel) drifts against the music's bar and phrase
  count, so live it hardly ever passed: with a 0.05-beat drift a house dancer started 1 routine in 248 mocap picks,
  against 33 in 153 without drift; basic moves filled in.

### Peter's calls (2026-11-27, later)

- **Routines start as easily as basics** ("I don't want anything keeping dancers from being able to start routines
  and moves just as easily regardless of the length"): a move due within a quarter beat of an 8-bar point starts
  exactly on it (Choreographer::pose's scheduling loop; the earlier move ends there), and `onEight` allows a quarter
  beat. A bust cuts a routine still running at its start (it used to be cut only when asked; a routine picked
  after the ask ran on through it).
- **Floor moves are ordinary break moves** ("into the normal break cycle without special distribution weighting"):
  FloorMoves default 1, no say of the music, floor routines may follow each other (the above's x1.6 / x0.15 / x2.2 /
  x1.4 and the no-two-in-a-row rule are gone). Measured (same test): groove 42 % of break's mocap picks are floor
  moves, breakdown 48 %, build 42 %, after drops 34 % (they are 22 of break's 56 moves).
- **"Bust a move" has no limit for now**: the maintainer's service takes every request from a guest on the floor
  while live (BREAK_REPEAT_MS 0); asked again while on, reforce ignores it as before.

### Floor moves held still, room to go down (Peter, 2026-11-27)

Measured first (tests/test_engine_floorslide.cpp, skipped "measure" cases; 124 BPM, FloorMoves 2, 600 s): floor
contacts (hands, elbows, knees, feet, head, hips within 1 cm of the floor) slid 22-24 cm a beat; the ones the move
itself holds still 8-10 (planted standing feet: 2-3). Causes: the spot gliding (Mingle kept sending floor dancers
places and stepFeet is off on the floor: 17-20 % of floor time over 0.15 units/s, any crowd size), keepApart
pushing them (14 dancers), the stage turning them, the runtime layers (lags, humanize, follow-through, the energy mix
towards the standing rest pose) and most of all the retargeted moves themselves (our proportions: the source's
hands are planted 58 % of their floor time, ours held 10 %). Neighbors overlapped a floor dancer's body 14 / 31 / 47 %
of the time with 5 / 9 / 14 dancers, up to 33 cm deep. Peter approved all of it:

- **Held still on the floor** (DancerRun::step): with `ground` (0.25 .. 0.6) the spot is held where they went down
  (any walk eases out in ~0.3 s), no steering, the stage's turn held; avoidEachOther / keepApart push only the other
  dancer. Mingle makes no plans for them meanwhile (due plans wait), nobody walks over to them, their spot stays put.
- **Runtime layers faded with `ground`**: the arm / head lags, humanize (gains, effort, hand wander, posture), the
  follow-through springs and the energy / effort mix towards the standing rest pose.
- **Planted contacts pinned**: build_floor.py writes `pinHandL/R`, `pinFootL/R`, `pinKneeL/R`, `pinHead` (0..1: the
  source's contact within 3 % of a leg of the floor and moving under 0.12 legs a beat to plant, 6 % / 0.3 to stay,
  at least an 8th of a beat, eased over a 16th inside the plant; `DancePose` pin*, `kPoseFloats` 62, mixed and
  mirrored). aist.moves rebuilds byte-identical, aist_floor.moves the same moves (954 KB). DancerRun::pinContacts (after
  groundPose): a contact takes hold where it is when its weight rises (no jump) and is held there on the stage: feet
  by their body-frame targets, hands by their chest-frame targets (`chestFrame`, within the arm's reach; groundPose's
  vertical planting as before), knees and the head (and a hand out of reach) by shifting the whole body (at most 0.15,
  0.6 units/s; eases back when nothing holds it); it lets go with the source's weight and gives up, eased out over
  0.15 s, past 8 cm (hands), 12 cm (feet), 20 cm (knees, head).
- **Room to go down** (Choreographer::setFloorRoom, Mingle): every floor-file move knows its reach (ClipInfo::reach:
  the body's support in 8 directions over the loop, grounded, standard body; 0.37-0.86; `headFirst` for the face-down
  basics 10). The choreographer picks the move it wants as before; if it doesn't fit round the dancer (or the dancer
  is walking: "not now") the dancer dances standing basics and the same move (mirroring too) starts on its next 4-bar
  (basic) or 8-bar (routine) point of the phrase (within a quarter beat, as routines start) once it fits. Meanwhile
  Mingle anchors the dancer (on their own spot, showing off, in a pair or group, busting a move; a walk stops; never
  inside someone else's room), turns them so the reach points into open space (towards the audience when close;
  head-first moves at most 0.25 rad, others 0.6) and clears the reach plus 0.4 round them: neighbors' spots pushed out
  (sideways where the front or back of the floor stops them), walking there with real steps; pickSpot keeps out, and
  avoidEachOther / keepApart already keep the others out of the reach. The room eases away over ~2 s as they get up:
  people drift back.
- **Never give up** (Peter, later the same day): the chosen move keeps waiting, on its grid, while the room is cleared
  ever more firmly: the air round the reach grows by up to 0.35 (0.04 a second waited), the turn is looked at again
  every 2 s, the last 12 cm are left to keepApart (it pushes the others out at about 1.4 units/s), after 4 s the
  dancer steps away (at most 0.3 units/s) from whoever is boxed in by the edge of the floor, someone else going down
  in the way makes them step out of it first (of two waiting, the later one), and in a pair or group one goes down at
  a time (whoever has waited longest; after 6 s waiting for the other one's turn they leave the group to go down on
  their own). Only after 6 grid points does a move start anyway (`kFloorLastResort`; never seen in the runs below);
  a bust waits the same way on its 8-bar points.
- **Pairs and groups**: the one going down stays; the others make room in an arc open to the audience at the reach +
  0.45, facing them, dancing as watchers do (watchPose); the pair or group carries on afterwards (Mingle's
  `Group::floorId`). The same for a bust. **Partners**: a follower doesn't mirror a floor move, they make room and
  watch (`kFollowerMirrorsFloor` in Dancers.hpp: true copies it, as before).
- **Measured** (600 s, before / after; all fixes): floor contacts 23.7 / 15.2 cm a beat (5 dancers), 22.5 / 14.0 (9),
  21.9 / 14.8 (14); held by the move 9.6 / 1.6, 9.4 / 1.4, 9.0 / 1.6; planted in the source 16.9 / 3.9, 16.1 / 3.4,
  15.3 / 3.5; spot over 0.15 units/s 17-20 % / 0 %; overlap 13.9 / 0.0 %, 31.7 / 0.8 %, 47.4 / 1.0 % (max 30-33 / 8-19
  cm). How long a floor move waits (6 seeds x 600 s, in grid points: 4 bars for a basic, 8 for a routine): 5 dancers
  mean 0.30, 90 % within 1, at most 2 (340 floor moves); 9 dancers 0.60, 1, at most 5 (591); 14 dancers 0.79, 1 (one
  seed 2), at most 6 (828); never the last resort; waiting 5 / 10 / 12 % of break dancers' time. Pops: every floor
  move tried in turn, the fastest hand, foot or head a frame p99.9 12.2 / 11.8 cm, max 46.5 / 43.3. One by one (9
  dancers, first version): fade alone 21.3, pins alone 20.1 (held 6.1, planted 6.4), room alone 19.4 (overlap 1.0 %),
  hold + room 18.6. Test "floor slide: floor moves held still, given room, no new pops" checks these on 150 s (and
  that every floor move starts within 2 grid points); standing dancers render byte-identical to before (9 generated
  dancers, 40 s, 4 offline frames).
- **Renamed**: break time is **Bust a move** throughout (Peter, 2026-11-27): the panel's button, the guest request
  (`kind` `bust`), `beatset dancebust`, Choreographer::bustMove / bustMoveAt, MinglePerson::bustMove,
  `danceRuns[].bustMove`.

### Bust a move on the guest page: what's really happening (Peter, 2026-11-27)

- The guest page's "Bust a move" used to say "Coming up at the next 8 bars! 🔥" for good after a tap. reforce now
  tells the service where each guest's bust stands with every poll (`&bust=ID:STATE:S`, docs/guests.md):
  Choreographer::bustPhase (DancerRun::bustPhase, on the dancer's own beat): `wait` (asked, or planned for its 8-bar
  point), `room` (its point came without room to go down: put off, the crowd making room; from the first put-off
  on), `on` (the 32 bars), with the seconds until it starts / ends at the current tempo. The page shows "Coming up at
  the next 8 bars! 🔥 In 12 s.", "Making room on the floor… 🔥 Next try in 20 s.", "Busting a move now! 🔥 68 s to
  go.", then "That was 🔥" for a few seconds and the button again (disabled while one is coming up or on: asked again
  then, reforce ignores it, and the service returns the one under way instead of asking again). Not taken within
  15 s (the dancer left), or the stream not live: it says so.
- Measured on the local stack (14 generated dancers plus guests; six guests asking together, twice): from the tap,
  the page shows it coming up within 1-2 s and busting within 2-3 s of its 8-bar point; no bust waited for room in
  these runs (the `room` state is covered by test_engine_danceclips "floor moves wait for room" and by hand-made
  polls against the service).

## Mingle only, one personality (Peter, 2026-11-27)

- **Mingle is the only social mode** (code cleanup): the app has planned every step with engine::Mingle since
  2026-11-21; now the leftovers are gone: `SocialMode` (show, partners, call, face to face, cypher, mingle),
  pickSocialMode, planStage and its formations, scatterSpots (only planStage used it; Mingle picks its own spots,
  Mingle::pickSpot), DanceDirection::delay (canon, crew sync), the app's planStage branch and `socialMode_`, the
  "dancers: mingling" log line, the panel's mode after the On stage count (`danceMode` in the API) and their tests.
  Kept, all used by Mingle: partners (leader / mirror), call & response, watching (`react`, watchPose), horseshoes,
  pickSpot, steering (avoidEachOther / keepApart), Bust a move, room for floor moves. Behavior unchanged: an offline
  render of a mingling crew (`--deterministic --dancer-test house,pop,break,disco,lock,stomp`, 3600 frames, 72 saved)
  is byte-identical before and after.
- **One personality for everyone** (Peter: "I don't want guest dancers to have hidden different personalities. So I
  want just a single generally decent personality for all guest dancers (and generated dancers as well)"): Mingle no
  longer seeds sociable / restless / showy per dancer (each was uniform 0..1); every dancer has `Mingle::kPersonality`
  = sociable 0.45, restless 0.5, showy 0.6. The plain mean (0.5 each) left people a little less alone (45 / 44 %
  against 48 / 45 %) and showing off less (4.4 / 3.8 % against 5.3 / 4.5 %; the showy ones used to show off more
  than their share), so sociable went down and showy up until the shares matched. Guests' choices still apply (vibe
  Solo / Mingle / Crew, `with`); the variety left is each dancer's own clock and their seeded choices (what next,
  how long, where to wander, who to go over to) and the humanising's own personality (timing, posture: DancerRun).
  Measured (tests/test_engine_dancers.cpp, skipped "measure the shares" case: 24 runs x 10 minutes at 124 BPM,
  simple walkers), before / after:

  | | 6 dancers | 12 dancers |
  |---|---|---|
  | alone | 47.8 / 47.0 % | 45.0 / 45.3 % |
  | pairs | 40.7 / 41.1 % | 41.1 / 41.2 % |
  | threes | 9.4 / 9.7 % | 11.3 / 10.9 % |
  | fours | 2.2 / 2.2 % | 2.7 / 2.5 % |
  | changes of activity a dancer-minute | 10.90 / 10.78 | 10.69 / 10.75 |
  | dancing on their own spot | 31.9 / 30.9 % | 28.8 / 28.9 % |
  | showing off | 5.3 / 5.7 % | 4.5 / 4.9 % |
  | wandering | 5.3 / 5.3 % | 6.7 / 6.5 % |
  | taking a break | 2.4 / 2.2 % | 1.9 / 1.7 % |
  | going over to someone | 1.9 / 1.9 % | 1.8 / 1.9 % |
  | watching | 1.0 / 1.0 % | 1.3 / 1.4 % |

  The test that the most sociable third spends longer in groups is gone; a new one checks that dancers with
  different ids on differently seeded floors (a Crew guest among them) all have the same personality.
- Found on the way: the "no jitter" crowd test checked one 3-minute run per case, and reversing steps are
  heavy-tailed: most runs have a few, but now and then two walkers stall against each other for a few seconds (seen:
  head-on at the back of the floor, where keeping right pushes one into the back edge) and one run gets 50-130.
  Over 64 seeds (8 mingling, 3 minutes each): 0.40 per thousand moving steps before, 4 runs over the 1 per thousand
  limit; after 0.43 (0.5 each) / 0.51 (as chosen), 5 / 8 runs over. The new trajectories put one of those stalls in
  the test's own run, so each case now pools four seeds (same limits). Not fixed: the stall itself (avoidEachOther).

## Spin glitches fixed (Peter, 2026-11-27)

Dancers sometimes whipped round super-rapidly. Measured with tests/test_engine_spin.cpp ("spin: measure*", skipped:
the body heading as drawn split by cause, mingle crowds of 5 / 9 / 14 at 124 BPM, 10 minutes, a bust every 90 s) and
tools/aist_import/heading_speed.py (per move). Fixed, each where it came from:

- **Energy mix**: `mix(restPose, pose, e)` (effort under 1: wandering, resting, unlocked beat) scaled the heading,
  stage facing included, so it snapped by 2 pi (1 - e) whenever it passed +-pi. The heading stays out of the mix.
- **Routine churn**: Choreographer::advance snaps a routine's start to an 8-bar point within a quarter beat, on the
  dancer's own (drifting) grid; Bust a move's start and end, planned on an earlier frame's grid, sat a few hundredths
  of a beat off, and the routine between was cut to nothing, picked again up to 64 times a frame, every frame, for up
  to 24 s. Now a bust's start / end there moves with the snap (bustPhase reads the moved one), the snap never leaves
  the last routine under a beat, and no routine is under a beat (the last one plays on instead; always progress).
- **Inertial blending**: the output's heading speed (taken over at a change of source) now the short way; a source's
  heading jumping by whole turns (a loop's seam, a crossfade's end) whipped them round 2-7 times.
- **Crossfades**: the heading's difference between the two routines followed continuously from the fade's start
  (Routine::fadeYaw), not chosen the short way every frame (a flip of 2 pi x w when it passed half a turn).
  Overlapping fades stack (a drop cutting in while the fade into the routine playing still runs dropped that fade:
  a jump); a drop keeps a routine already fading in (cut to nothing; its fade carries on under the drop's).
- **Watchers** (watchPose): a change of watch move (every 4 bars at most; reactions every 2) crossfades over 2 beats
  like the routines, the heading's difference followed in eighth beats from the fade's start (either may spin).
- **Floor importer** (retarget.py, floor file only): the heading smoothed as an angle (unwrapped) weighted by the
  facing-plus-spine vector's length, not as the vector (it shrank in fast turns and its angle whipped). aist.moves
  is byte-identical. Per move, peak / p99 turns a second at 124 BPM, before -> after: break routine 10 · dancer 5
  3.77 -> 1.10 / 1.62 -> 0.99; routine 19 · dancer 6 2.72 -> 0.99; floor routine 17 · dancer 6 2.70 -> 1.46; routine
  6 · dancer 4 2.07 -> 1.11; floor routine 11 1.95 -> 1.04; none of the floor file over 1.5 (7 moves before).
  **Break routine 9 · dancer 5 is gone**: its whip was taken for a tracking glitch and bridged straight over, which
  also flattened its moment upside down; without it, it is upside down long enough to count as flips (left out,
  as all flips). 22 floor moves, 6 standing break routines with floor work (7). Floor tests all pass; their numbers
  moved a little with the move gone (floor slide: worst pop 29 -> 19 cm; hair through the floor 2 cm -> 0).
- **Partners copy only within a style**: a mingle pair dancing partners (one mirroring the other's routine) does so
  only when both dance the same style (MinglePerson::style); otherwise face to face, each their own moves. Call &
  response and watching unchanged (a watcher dances their own style).
- **Facing the audience** (Peter: busting dancers spent a lot of time facing the back): each clip gets a fixed turn
  at load (DanceClips faceAudience; the files unchanged): the one with the most samples within 90 degrees of the
  camera, ties by the mean heading nearest it; none for under 2 points gained. Heading and travel turn together (the
  dance is unchanged, mirroring mirrors it), before the floor reach is measured. Turned noticeably (over 20 degrees, 5
  points less facing away): 140 of 543 standing clips, 12 of 28 floor-file clips. The bust routines facing away
  before -> after: floor routine 2 89 -> 9 %, 11 93 -> 2 %, 15 87 -> 6 %, 17 74 -> 16 %, 18 82 -> 14 %, break routine
  10 79 -> 8 %, 6 31 -> 10 % (floor routine 4 and break routine 3 faced the camera already). In the crowds: a
  busting dancer faces away 60 -> 10 % of the time, everyone 30 -> 10 %.
- Kept as recorded: the moves' own spins (ballet jazz pirouettes and the like): no caps.

Visible spin events (a run over 1.5 turns a second turning at least 1 rad, or a one-frame step over 0.5 rad) per
dancer-minute, before -> after, by what led them (move / crossfade / cut / inertial / stage facing / energy mix):

| crowd | all | move | crossfade | cut | inertial | facing | energy | churn s | snaps |
|---|---|---|---|---|---|---|---|---|---|
| 5 | 3.12 -> 0.66 | 1.16 -> 0.44 | 0.26 -> 0.16 | 0.78 -> 0 | 0.20 -> 0.04 | 0.10 -> 0.02 | 0.62 -> 0 | 0.5 -> 0.1 | 85 -> 0 |
| 9 | 3.66 -> 1.19 | 0.98 -> 1.01 | 0.34 -> 0.11 | 0.47 -> 0 | 0.32 -> 0.06 | 0.02 -> 0.01 | 1.53 -> 0 | 0.8 -> 0.1 | 220 -> 0 |
| 14 | 3.39 -> 0.64 | 0.51 -> 0.48 | 0.23 -> 0.11 | 0.41 -> 0 | 0.25 -> 0.04 | 0.04 -> 0.01 | 1.95 -> 0 | 13.8 -> 0.3 | 381 -> 0 |
| 9, seed 7 | 3.76 -> 0.87 | 0.90 -> 0.62 | 0.34 -> 0.19 | 0.59 -> 0 | 0.40 -> 0.04 | 0.01 -> 0.02 | 1.52 -> 0 | 24.3 -> 0.2 | 237 -> 0 |
| 9, unlocked | 9.17 -> 1.20 | 0.43 -> 0.99 | 0.24 -> 0.16 | 0.31 -> 0 | 0.06 -> 0.03 | 0.01 -> 0.02 | 8.12 -> 0 | 0.8 -> 0.1 | 799 -> 0 |

What is left: the moves' own spins and gentle blends (no one-frame step over 0.41 rad; the fastest not led by the
move about 3.3 turns a second, a crossfade or a change of source into a turning move). The churn left is a drop
cutting in right after a routine started (two changes in a row, blended). The checks: "spin: no routine churn, no
heading snaps, nothing fast but the moves' own spins; busts face the camera". Standing crowds look a little
different: the heading fixes, and above all the clips turned to the audience.

## Floor vibes (Peter, 2026-11-27)

"Make the dance floor less repetitive. Can stay on one vibe longer, and maybe make up some more vibes. And consider
making the floor a bit more subtle lighting overall (for me to consider)." Before, the floor hashed one of four
patterns from the bar count every two bars (about 4 s at 120 BPM). After looking at contact sheets (2026-11-28) Peter
chose: Floor lights .8, a 16-bar hold, no breakdown / drop effect by default, Chill in the normal rotation, and no
Spotlights vibe (pools under the dancers; they stand near the back, where the floor fades, so the pools hardly read).
Then, after trying it live (2026-11-28): Floor lights .9, an 8-bar hold, and Chill out of the rotation again (by hand
or for breakdowns only), so the rotation is the other eight.

- **Scheduling** (engine/FloorVibes, pure and seeded; tests/test_engine_floorvibes.cpp): a vibe holds
  `reforce.Dancer.FloorHold` bars (8, about 15 s at 125 BPM) and changes only when the phrase-aligned bar count
  crosses a line of its grid: 8 bars by default (holds under 16 use their own grid of 1, 2, 4 or 8 bars; 16 or more
  change on 16-bar phrase lines, rounding up: 24 -> 32), so a vibe that started between lines (the first one) runs on
  to the next line after its hold. The next vibe is drawn from a shuffled bag of the allowed ones
  (`reforce.Dancer.FloorVibes`) but Chill (in the bag only when it is the only one allowed), never the one showing; each draw gets a seed 0..1 that varies it (chase direction or diagonal, ripple center, which tiles
  twinkle, beam phase, wash hue). A change fades over two beats from the downbeat.
- **Music** (`reforce.Dancer.FloorMusic`, off by default since 2026-11-28; kept as an option): from the drop detector
  (SYNC_BUILD / SYNC_DROP, MusicState): build at .1 or more (a few beats into a breakdown) goes Chill on the next bar
  line (a four-beat fade) and that Chill holds through the breakdown; the drop cuts straight to a new vibe (no fade),
  not the one the breakdown interrupted. A drop without a breakdown changes a vibe only once it has held 8 bars; a
  breakdown that ends without a drop leaves its Chill on the next line. A Chill picked by hand stays until Auto.
- **Vibes** (floor_fs `vibeLight`, the same order as engine::FloorVibe; each returns how lit a tile is and how much of
  its color is a floor-wide wash): Checker, Chase, Ripple, Confetti (the four first patterns, Chase and Ripple now
  seeded), Twinkle (a fifth of the tiles on their own 4-bar glow clocks, 5 % flash on the beat), Wash (one color
  across the floor from the visuals straight above it or a slow rainbow, a soft wave rolling through, breathing on the
  beat), Beams (two slanted beams sweep across and back every four bars, crossing), Breathe (2x2 blocks in a checker
  breathe in turn, a breath a bar), Chill (near dark, a faint glow drifting across). While a change fades, both vibes
  are evaluated (a uniform branch, for two beats).
- **Floor lights** (`reforce.Dancer.FloorLights`, 0..1, default .9): scales how lit the tiles are; the glossy
  reflection fills in as the tiles dim (it is weighted by 1 - .45 lit). 1 is the floor as it was. The card's Look
  section has the slider and the Floor vibe picker (Auto, or one vibe held: `beatset dancevibe`, not saved).
- Cost: one float4 pair more in StageU; per pixel the same work as before outside a fade. No allocations.

## Confetti and balloons (Peter 2026-11-28)

Dropped on the dancers by hand: the Dancers card's **Confetti**, **Balloons** and **Clear** (beatset `confetti drop|N`,
`balloons drop|N`, `partyclear`). Peter wanted them to read as part of the dance floor, and the balloons knocked around
by the dancers. `engine/Party` simulates them in stage units (the dancers' world); the stage pass draws them as extra
body parts (`DancerStage::props`, packed after the dancers), so they get the dancers' depth (in front of and behind
them per pixel), light from the visuals, outlines, the floor's reflection and its blob shadows (`extraShadows`, shared
with the guests' hearts; kMaxShadows 160).

- **The whole floor** (Peter 2026-11-30: "cover the entire dance floor"; it was only the strip the dancers stand on):
  drops land on all of the floor that shows, from the wall of visuals (z -2) to where the frame's bottom edge meets the
  floor (bisected from the stage camera, about z .6), side to side as wide as the frame is at each depth but no wider
  than the disco floor's opaque edge (1.3 x the half width at z = 0). Confetti is even over that area (rejection
  sampling: the back is wider); balloons are spread in depth by a golden-ratio sequence (so 44 always reach the front
  and the back), even across. Each starts just above the frame's top edge at its own depth (`Stage::ceilingAt`: the
  edge's height at z = 0 and at the wall, a straight line between).
- **Confetti** (2400 a drop, released over 1.5 s; at most 4000, more: the oldest shrink away; were 900 / 1600):
  paper strips 3-4.5 x 1.4-2 cm-ish (stage units .03-.045 x .014-.02), flat capsules (scaleZ .12), party colors, one
  in five metallic (the lame fabric). They start just above the frame's top edge (above), tumble about a seeded axis (5-12 rad/s), fall at
  .2-.48 a second (slower while their face meets the air) and flutter sideways; on the floor they lie flat at a random
  turn and stay. A foot within 7 cm, low (under .1) and moving at .35-8 a second kicks them up (60 % of the foot's
  speed, .5-1.1 up, a fast tumble), and they land again. Clear: they shrink away over 1.2 s, staggered.
- **Balloons** (44 a drop over 1.6 s; at most 64, more: the oldest pop; were 24 / 40): radius .105-.135 (a bit bigger than a
  head): one part, a sphere stretched 8 % along its axis (narrowed to .92 across: an egg, no seams; Peter 2026-11-28:
  the first try, a capsule with a bigger top end, read as two spheres), and a tied neck under it (pinched, a little
  ring at the end). Glossy latex (fabric 5 in the stage shader): smooth light with no toon step (the dancers' two-band
  ramp drew a hard line across a big balloon), the visuals' light sampled much blurrier than for a dancer (a sharp
  edge in the visuals split a balloon down the middle), the color glowing through at the edges, a small sharp
  highlight with a soft halo and a dimmer second one; party colors, 15 % gold or silver foil. Air-filled: gravity .9 against drag 2 (terminal
  ~.45 a second); on the floor they bounce (.55) and roll (friction, the spin following the roll); soft walls keep them
  on the floor that shows (the wall of visuals at the back, a little past the frame's bottom edge in front); they push each other apart. Every dancer's body part is a capsule: a balloon inside one is
  pushed out and bounces off the part's own velocity there (from its ends at the last step; restitution .6, a glancing
  touch drags it a little and sets it spinning), so arms, heads and kicking feet knock them around. They keep turning
  back to knot-down slowly.
- **A light breeze** (Peter 2026-11-30: "a light breeze that nudges the balloons around on the ground... a chance of
  getting back on the dance floor after they're kicked off"; then "more swirly and random... still doesn't need to be
  strong"; Party::breeze): curl noise. A stream function made of seven seeded plane waves (wavelengths 1.4-3.4, each
  drifting at its own .12-.42 rad / s), the wind its curl: eddies a dancer or two across that drift and change over
  seconds, with no sources or sinks, so neighboring balloons go different ways and circle round instead of piling up.
  About .075 stage units a second squared on a resting balloon (Peter: "just a bit stronger"; was .05; half that in
  the air), two or three centimeters a second. And a gentle pull in from the edges (Peter: "nudges balloons towards
  the center of the dance floor", then "doesn't need to be all towards the very center, but could just be somewhat
  towards the center left/right and towards the center front/back"; a first try pulling to one point gathered them
  into a cluster in a minute and a half): left/right and front/back each on its own, none in the middle 45 % of the
  floor that shows that way, growing to .025 a second squared at its edge, on balloons on the floor. Over a few
  minutes balloons drift off the edges into the middle of the floor (of 44, those outside its middle from about 29 to
  20), spread over it and still swirling; the dancers kick them out again. (The first breeze turned one direction slowly: they all
  drifted together.) Kicked balloons may now roll off the floor that shows, up to .7
  (kBalloonOffFloor) past the frame's sides or bottom edge (the wall still stops them at the back). Off it and resting,
  a balloon has a .12 a second chance (once in 8 s or so) of catching a gust back on: 3-5 s, eased in and out, .45 a
  second squared towards a seeded spot across the dancers' part of the floor (often enough to bring it back; else
  another later). Clear: they pop (a quick swell, gone), staggered over a second.
- Substeps 1/120 s for the flight, contacts with the bodies once per step; seeded and deterministic; tested
  (test_engine_party.cpp, a drop covering every part of the floor too). A full floor (4000 confetti, 64 balloons, the
  drone blowing) costs about .13 ms CPU a frame; the props are 4128 of the stage pass's 8192 parts (32 dancers with
  long hair are about 3500). Balloon shadows come after the dancers' in the 160 shadow slots, so with a big crowd the
  last balloons go without.

## Mirror ball, low fog and CO2 (Peter 2026-11-28)

Special moments for the dance floor, set off by hand from the Dancers card (**Mirror ball**, **Fog**, **CO₂**, **CO₂
chase**; beatset `mirrorball`, `fog`, `co2 fire|chase|SECONDS`; session only, except the fog since 2026-12-07 (Peter: "remember the Fog setting ... start on by default": `reforce.Dancer.Fog`, on; it rolls in whenever the floor is up and leaves with it, pressable with nobody dancing like Prism on drops); on drops: "Drop looks" below). Picked
by Peter from a list of ideas ("make them cool"). `engine/StageFx` decides where things are and when (pure, unit-tested:
tests/test_engine_stagefx.cpp); render/DancerPipeline draws them in the stage pass and one pass after it
(tests/test_render_dancers.cpp checks the spots, the fog and a jet on the GPU).

- **Mirror ball** (engine::stagefx::MirrorBall): radius .2 (about 8 % of the frame height), hung over the back half of
  the floor (z -.9) a little under a fifth of the way down the frame. Turned on, it comes down on its cable from above
  the frame (3.5 s, eased), swings a little as it stops (a damped pendulum, gone in about 4 s), and on the next bar line
  two pin spots (upper left and upper right, in front) click on with a flash (up to 1.8 for a third of a second). It
  turns one turn per 64 beats (16 bars) at the tempo. Off: the spots go out on the next beat (in a blink), then it goes
  back up (2.5 s). Changing your mind halfway is smooth. While the spots are on, the floor's tiles step back to .45 of
  Floor lights (spots on a lit floor hardly show).
  - The ball is a stage part (fabric 6): flat mirrors in 16 rows of latitude, each band with as many as fit round it,
    every band turned by its own offset; each mirror reflects the visuals around it at its own angle and brightness,
    dark grout between them; a mirror turning a pin spot at the camera blazes, with a star glint on it (an additive
    sprite per mirror, from the same layout). Cap and cable (out of the top of the frame) are parts too, so it gets the
    outline, the depth and the dancers' light.
  - The spots come from a finer layout (46 rows, about 2,700 mirrors): a world point is lit when the mirror whose normal
    lies halfway between the way to it and the way to a pin spot holds it inside its beam (half-angle .016 rad), each
    mirror a little brighter or dimmer than the next. The same function lights the floor, the dancers (facing the ball;
    not in the floor's reflection), the wall of visuals (a plane at the wall behind everything, added at .5) and the top
    of the low fog (where the ray first meets thick fog: the spots bend over the billows). Spot color: warm white, a
    quarter towards the visuals' colors on that pin spot's side.
  - Beams in the haze: one thin quad from the ball to where the beam lands (the floor, the wall, or out of the frame;
    never close past the camera), as wide as the beam's cone there, from a random half of the mirrors (every mirror still
    throws its spot; half the cost and less of a hedgehog), depth tested against the dancers, brighter in the low fog.
    The two pin spots' own beams come in from off the frame.
- **Low fog** (engine::stagefx::Fog): rolls in from both sides of the floor over 8 s, lies a little under knee height
  with a rolling top (a 32³ tiling noise volume, two octaves, drifting), and thins away over 9 s when turned off. Lit by
  a soft cool stage wash (so it reads over dark visuals too), by the visuals behind it (or the studio light, by
  Lighting), and by the tiles under it (the floor's tile light rendered from above into a small mipmapped image: the
  higher the fog, the blurrier and dimmer). The dancers stir it: a 64 x 32 grid over the floor of how much fog was
  pushed away: legs standing in it a little, moving feet more the faster they go, floor work a wide patch; it fills back
  in over about 2 s and spreads. Drawn per pixel after the stage pass: a ray from the eye to the first thing it meets
  (the stage pass now keeps each pixel's distance from the eye in a third target), 20 steps through the fog's layer,
  laid over the stage (and the Syphon alpha's opaque target).
- **CO2 jets**: four along the back in front of the visuals and one at each front corner leaning in. A blast opens on
  the next beat (at once when pressed within a sixth of a beat after one) for 1.6 s; a chase opens them left to right a
  sixteenth apart, .55 s each, a sweep every two beats from the next, four of them (kChaseSweeps, kChaseSweepBeats;
  Peter 2026-12-01: "Let's make CO2 chase do 4 blasts, each on beat, while keeping each blast what it is now", then
  "starting every 2 beats": one sweep was a third of a blast's smoke, four are about 1.4 blasts; a sweep on every
  beat kept each jet blowing (.55 s open, .5 s apart at 120 BPM), two beats apart each pauses .45 s between its
  blasts, .14 s even at 174 BPM; a jet open in two sweeps at once, at faster tempos, blows once). They blow smoke
  puffs (below). **CO₂ on drops** fires a blast on every drop the drop
  detector reports (SYNC_DROP; the drop is on a beat). (Until 2026-12-01 the jets were also drawn another way, the
  default then: a marched column that lifted off and was gone about 1.5 s after the jets closed, leaving a little fog
  on the floor. Peter: "I want to switch the CO2 to always use linger, we can take away the control panel for
  classic": the column, the fog it left, `beatset co2style` and the card's CO₂ pick are gone.)
- **CO₂ linger** (Peter 2026-12-01: "some sort of sophisticated system where the fog it shoots out hangs around and
  swirls in a realistic and subtle way before disappearing much more slowly"; "as an alternative, I might go back to
  the CO2 the way it is now"): first an option beside the plume, then the only CO2 look (same day). Two density-grid
  hazes came first and were turned down ("It
  just looks like layers moving oddly up and down and doesn't look at all like it's coming from the CO2 streams");
  Peter then asked for "the same plumes that come out of the CO2 blasters drift downwards and spread out in natural
  looking puffy clouds of smoke machine haze. It's ok if it obscures the dancers some, the key is to make it look much
  more organic and like plumes and actual smoke machine output" (Peter 2026-12-01). So linger is smoke puffs
  (engine::stagefx::Puff, Fog::puffs), and the plume itself is made of the puffs that become the cloud:
  - Blown out: each jet puts out 80 puffs a second along its axis (a little spread; each jet a little stronger or weaker every
    blast), radius .05, 16 units a second, placed along the step so they come out evenly. Every other one is brief:
    each shows half its smoke at first (and at most .3: many faint puffs overlapping, no single outline), and between
    .6 and 1.2 s old the brief ones hand theirs over to the lasting ones and go (Puff::brief, puffShare); a new puff
    fades in over .06 s. (Peter 2026-12-01: "I can see that it's separate spinning particle textures at the
    beginning a bit.")
  - Moving (stepped at most 1/60 s at a time): a puff takes in air as it goes (radius + .1 per unit through the air,
    and a little anyway, to .75 at most) and slows as it does (speed x radius^.8 kept: a jet spreading), so a plume
    rises to about 3.3 in a second and a half and its head billows out; puffs that overlap push apart (a hash of
    .7-unit cells; the head mushrooms out and rolls over, a pile on the floor spreads); cold, heavy puffs sink (1.25
    units/s² times its own heaviness, .55-1.45, times its cold, which warms off over 7 s), land and spread out along
    the floor the way they were going; the wall of visuals holds them. Slow turbulence carries them (the curl of ten
    seeded drifting plane waves: five big slow eddies, five smaller quicker ones; about .1-.2 unit a second). The
    dancers push them aside and drag them along (a column round each, with its speed); the drone's downwash (Fog::blow)
    blows them down and out from under it and thins them.
  - Fading: opacity = mass x (.28 / radius)², at most 1 (dense in the jet, thinner as it spreads); mass e-folds over 26
    s plus a slow linear thinning (each puff its own pace): about a fifth of the smoke left 20 s after a blast, under a tenth at 30 s, gone
    by about 55 s. Cleared away with the dance floor in about 2 s (e-folding .6 s, until the next blast). Bounded: at most
    2000 puffs, and with more smoke about than kPuffMaxMass (550; a blast is about 380) or the pool past half full,
    puffs older than 3 s fade faster, so every new blast still looks full (a blast every 4 s for a minute stays under
    650; 8 s blasts under 900).
  - Drawn (render/DancerPipeline puff_vs, puff_fs): each puff a soft blob facing the camera, sorted back to front,
    stretched along its motion over a 30th of a second (a fast puff out of the nozzle is a streak reaching the next
    one), at half size into an RGBA16F target (premultiplied) and laid over the stage after the low fog (smoke_fs;
    the Syphon alpha's opaque target too). Its billows come from one noise field in the room shared by every puff
    (no texture of its own, nothing spinning; Peter 2026-12-01), looked up at the shaded point (on the puff's front,
    as a ball seen from the eye) minus the puff's texture offset (Puff::tex: it follows the puff at .6 of its motion
    and settles towards its overlapping neighbors' offsets, so overlapping puffs show one continuous texture that
    moves with the smoke): two coarse octaves (lumps about .2 across) and a fine one that follows the smoke a little
    faster and drifts with the clock (the detail evolves), sharpened, eating the edge away; the lumps lit from above
    (the field's slope upwards). Soft where it meets the dancers and the floor (the stage's distance target: dancers stand inside the smoke,
    some in front, some behind) and round the eye. Lit like stage smoke: the room (as the low fog: the wash, the
    visuals, the studio light, the sparks; once a corner), the tiles under it from below, and what is right behind it
    (the stage, or the visuals where the stage is empty; blurred more the thicker it is) through its thin parts, so
    thin smoke glows over the wall of visuals and never dims what is behind it; thick cores a little shaded; fresh
    puffs cold and white for a few seconds. The mirror ball's spots catch in thick smoke. The drone's view gets it
    too. Not too bright on the floor (Peter 2026-12-01: "when this new CO2 descends on top of the disco floor ... it
    gets quite bright"; measured then, three dancers, one blast, at 12 s: the floor's mean 52 -> 164 of 255, 13 %
    blown out): a puff hides all it covers and passes what is behind it on through its thin parts (it hid .55-1 of it
    while adding its own light, so stacked puffs settled at nearly twice their light); the tiles light it at
    kSmokeUnder .8 (was 1.5, as the low fog), fading faster with height; the light it scatters levels off from a
    luminance of .4 towards .75 (smokeShoulder); and the low fog is drawn over the smoke, not under it (the smoke
    now hiding what it covers hid the fog's glow). Now: 52 -> 85, nothing blown out; with the fog machine too 112 ->
    125 (the fog alone 112).
  - Lasers light the smoke (Peter 2026-12-01: he wants the lasers to light up the CO2 smoke): the frame's laser beams
    (at most 48; their ends, color times brightness, fading towards an end in the air) go to the puff pass; each puff
    marks the beams passing within its reach (the vertex stage), and per pixel, for a beam within reach on screen
    (projected per view on the CPU, clipped at the eye), the light it scatters into the smoke along the view ray
    through the puff: the beam's closest approach to that stretch of the ray, a core 3 cm wide (1.6; 3.5 until Peter
    2026-12-01: "ever so slightly too big") and a halo three times as wide (.2), in the beam's color, stronger in thick
    smoke. In its own color however bright (Peter 2026-12-01: "the lasers through the smoke seem to blow out as white
    when the lasers are green"; a fan crossing fresh white smoke was 37 % white): past .7 the glow levels off by its
    strongest channel towards 1.5, where it is strong the smoke's own (room-lit, near white when fresh) color steps
    back by up to .6 so the beam's color carries it, and a puff's color is held under white in every channel with its
    hue kept. It is the smoke's own light, so a beam in
    smoke reads as a glowing shaft or sheet, thicker smoke in front hides it (drawn back to front), and in clear air
    the beam is the thin line it always was. The smoke pass also keeps how far the smoke is (an R16F target, its
    distance times its alpha, blended the same way): the lines, sparks and dots drawn after it (streak_post_fs) are
    hidden by smoke in front of them only (no longer brightened in screen space). Cost at 1080p: 33 beams (three fans)
    through a blast's clouds coming down, .7-1.1 ms GPU on top of the smoke and the beams apart (the extreme); none
    without smoke. Tests: a beam through a cloud adds its green near its line (+100) and nothing half a unit away; a
    beam behind a cloud is hidden (none of its green through it); five bright green beams across fresh white smoke stay
    green (none of it white); lasers without smoke render byte for
    byte as before (offline PNGs, against the pre-linger build).
    - The mirror ball's beams through it (Peter 2026-12-01, picked from three ideas: "Let's build 1"): until then a beam
    in the haze knew nothing of the CO2 (only its spots caught in thick smoke, at one point of each puff). Now the
    puffs are also splatted each frame into a coarse density grid in the room (20 cm cells, 40 x 20 x 26, from the
    wall; each puff a soft ball as thick as it shows: its opacity over its width), and each beam is drawn a second
    time after the smoke (beam_smoke_fs), as bright as the smoke is dense where it passes (kBallSmoke 10, times the
    beams' brightness; at most 2.5 density), textured by the smoke's own field, hidden behind the dancers and by smoke
    in front: shafts radiating from the ball through the clouds. Most of a beam's length has no smoke on its pixel at
    all and stops at once (the smoke target's coverage). StageFxView::ballSmoke scales it (0: as before). Cost at
    1080p, five dancers, a blast's clouds coming down: .7 ms GPU (the ball lit in the smoke already cost about 1 ms
    over the two apart: its spots in the puffs). Tests: over a cloud in the beams' way they add light in shafts and
    gaps; away from it, and with no smoke, nothing changes. Snapshot: `REFORCE_SHEET_VIEWS=dir reforce_render_tests
    -tc="*ball smoke view*" --no-skip`.
  - What is behind thin smoke shows once, blurred (Peter 2026-12-01: "duplicate balloons behind smoke plumes"): a puff
    took the stage behind it as the mean of two taps a few pixels either side, so a sharp, bright balloon behind thin
    smoke showed twice. Now the stage is copied at half size, mipmapped, once a view before the puffs, and a puff takes
    one trilinear tap of it (level .6-2.2 by its thickness). Test: across a balloon behind thin smoke no more peaks
    than in clear air (the two taps added one).
- Cost at 1080p, five dancers (tests/test_render_dancers.cpp): about .4-.6 ms GPU more on average over a blast's
    life (jets .25, clouds coming down .8-.9, on the floor .55-.75), 1.6-1.7 ms with three blasts on top of each other
    (measured back to back, the world-space detail costs the same as the per-puff one did; the GPU's timings vary
    by a third from run to run here); about .2-.3 ms CPU a frame with a blast's puffs.
  - Tests: tests/test_engine_stagefx.cpp (the puffs come out of the jets, small, fast and dense; they slow, grow, sink
    and spread over the floor; last half a minute or more and are gone within about a minute; the same every run
    and still moving; bounded under blast after blast; cleared away; the downwash and a dancer clear them; a blast on
    the next beat, a chase staggered), tests/test_render_dancers.cpp (they show where they are, billowy; never darker over bright visuals;
    hidden behind a dancer, over one in front; a real blast draws; none is exactly as before; the cost).
- Cost at 1080p (offline, five dancers): the stage alone .57 ms GPU; with the ball 1.30; with the fog 1.10; both 1.97;
  both with CO2 blasting 2.2 (p99 3.5).
- A pitfall found on the way: the noise volume's blur, built with -O2, was auto-vectorized across its wrap-around and
  read past the end of the array, so the fog's texture was garbage that changed from build to build (the fog vanished
  in some runs and not others). The blur loop is not vectorized now; Guard Malloc (DYLD_INSERT_LIBRARIES=
  /usr/lib/libgmalloc.dylib) found it.
- **Spot colors** (Peter 2026-11-28: "light the mirror ball in red or blue instead of white"): the card's **Spots**
  (`reforce.Dancer.BallColor`, saved; `beatset ballcolor`): white (warm white, a quarter from the visuals' colors on that
  spot's side; the default), visuals (all from the visuals), red, blue, green, purple, pink, amber, and redblue (the left
  pin spot red, the right one blue). engine::stagefx::spotColors; everything the spots light takes it (floor, dancers,
  wall, fog, beams, the ball's own mirrors and glints). A colored spot is lifted to about the brightness of a white one
  (pure red or blue carries much less light; at most 2.2x). Changes at once, also while lit.
- **The card** (Peter 2026-11-28, "clean up and organize the buttons"): labeled sections, compact grids: Stage (Hide
  dancers, Max dancers, the guests' status), the folded New dancer (Peter 2026-12-01) with Start next and Clear right
  under it; then the folded Look, Mocap moves and Past guests. Clear sends off the generated dancers only: stream
  guests stay (Visualizer::killDancers; until 2026-12-01 it sent the guests off too). The stage's
  effects moved out to their own **Stage** row above the extra layers (Peter 2026-12-01: "the various ways to trigger
  things can be in appropriate sections above the particles/sprites/movie/objects row ... keep the stuff that's
  actually about the dancers themselves as the 5th column"): a card per effect with its on-drops switch and color,
  Party, Lights & fog, Lasers, CO₂ & sparks, Drone (app.js setupDancerControls, section#stage); the row dims while
  nobody is dancing; the disco floor stays in the Dancers card's Look.
- **Only with the dance floor** (Peter 2026-11-28: "all of this dance stuff should only work when there's a dance floor
  present"): with nobody dancing, Confetti, Balloons, CO₂ and turning the Mirror ball or Fog on are refused (beatset
  answers "nobody is dancing"; the card greys those buttons out, a toggle that is on can still be turned off). Half a
  second after the last dancer leaves (a dancer swap never empties the stage), everything goes with the floor: the
  spots go out and the ball goes up, the fog and what CO2 left thin away in about 2 s (Fog::clearAway), the party is
  swept up, a CO2 blast still waiting for its beat is called off. CO₂ on drops fires only with someone dancing. The
  guests' hearts are not floor things: they still float up from the corner with nobody on stage.

## The guests' gems (Peter 2026-12-05)

A guest's "Send a heart" (and the card's ♥, `beatset danceheart`) floats three small ruby hearts up from over their
dancer instead of the soap-bubble hearts; a VIP's are diamond hearts (Peter: "Send a heart" sends a small ruby heart,
VIP guests a diamond). The soap hearts stay as the other choice (reforce.Guests.HeartStyle gem | soap | random, random each send one or the other, the Dancers
card's Guests' hearts, `beatset heartstyle`; gem to start). The style and the VIP are taken when the heart is sent
(HeartDue), so a switch never changes hearts already queued or in the air.

- **Their own sim.** Kind is a Bubbles sim's (the renderer draws a sim as soap or as gems), so the gems are a second
  sim of kind ruby (Visualizer::guestGems_, engine::bubbles::guestGems()) beside the hearts' (guestHearts_), each
  created on its first send. Sim::blowGem puts one stone in with its own cut and stone (Bubble::cut / gem; the heart
  cut, ruby or diamond), growing in like the objects' gems. Settings::leaves is what makes them the guests': off, a
  ruby sim's stones drift kept inside the frame and stay (the Ruby Heart and Gems scenes, unchanged); on, they rise on
  the air like soap bubbles of their size (Rise; the top open), turn quicker (about 1.1 rad/s, so the facets catch
  the light), and after Life (kHeartBeats, 24) start fading out on a beat line (Bubble::popLine; Bubble::doom is the
  fade), over kGemFadeSeconds 1.2, rising a little quicker and drawn up to 15 % smaller (Sim::gemShown), then go
  (Tally::faded). Max 40 stones; those already fading out don't count against it.
- **The music.** The ruby's heartbeat (lub-dub on every beat, Sim::pulse) swells them; a drop flares them and kicks
  their turn (dropBurst: the ruby never blows a burst, so only gems someone sent); a build quickens the turn; a
  breakdown's start slows the air. The reactions matrix in tests/test_engine_bubbles.cpp has their row.
- **On stage.** Visualizer::stepGuestHearts places and moves both sims the same way: each from its dancer's head at the
  dancer's depth and size on screen, drifting towards the camera as it rises (perspective), a faint floor shadow (a
  gem's fading with it), drawn after the dancers and hidden pixel by pixel where the stage is nearer (gemsAt_), and in
  the drone's picture (droneGemSim_: each stone moved and scaled to where its camera sees it). HeartWorld::gem keeps
  the drone's glance on the right sim. The look: the stone's own color, a touch of the ColorMap (Tint .08).
- **Cost.** The gem shader marches the stone per pixel. 40 at once at 1080p (the most), 60 px each: 1.9 ms GPU; 90 px
  each (a crowd of gems near the front): 3.2-3.5 ms (tests/test_render_bubbles.cpp, M-series). A gem over a dancer is
  about 55-80 px at 1080p.
- **Over black** a diamond reads as pale gray glass (it shows what is behind it, and there is nothing); over the usual
  colorful visuals it bends them, with a little color fire. A stronger light of its own was tried and left out (it
  looked milky, not brighter).

## The heart meter (Peter 2026-12-09)

Peter: "the idea of a 'heart meter'. When enough guests do 'heart' in a short period of time, it can trigger the disco
ball or the drone. Maybe start showing the meter in the lower right either always or every time there's a heart that
starts it, I'm not sure." The logic is engine/HeartMeter (pure, tests/test_engine_heartmeter.cpp); the app's part
Visualizer::heartMeterAdd / stepHeartMeter / encodeHeartMeter (app/VisualizerHeartMeter.cpp); the picture
render/HeartMeterPipeline.

- **Filling and draining.** Every "Send a heart" (a guest's, or the panel's ♥: `danceheart`) counts one while someone
  is dancing; with nobody on stage hearts still float up but don't count (what it brings needs the floor). Hearts to
  fill: `reforce.Guests.HeartMeterNeed`, 6 to start (3..30). It holds kHoldSeconds (1.5) after each heart counted,
  then drains a heart's worth every kHeartSeconds (20 s; Peter 2026-12-09, at first a full meter in 30 s, then 10 s a
  heart, then longer: "a good chance of this happening with a small number of dancers"): with 6 to fill, 7 hearts
  within about 40 s fill it, one every 21.5 s never does.
- **Shared by the guests, as many as are dancing.** A sender's hearts count at most Meter::perSender in any
  kSenderWindow (30 s): the need shared by kSendersToFill (3) senders, rounded up, or by the dancers on stage when
  fewer (Meter::setCrowd, the live dancers not leaving, set with each heart; Peter 2026-12-09: "if there is 1 or 2
  dancers they should still be able to fill the heart meter"). With 6: 2 each with 3 or more dancers, 3 each with 2,
  all 6 by one guest alone with 1. The rest still float up. Full within kFillSlack (.5) of the need: the shares add up
  to the need exactly, so what drains between the hearts would otherwise keep it from filling (6 hearts by one guest
  fill it when sent within about 17 s). Senders are the guests' ids; the panel's ♥ by a dancer
  counts as that dancer's guest (a generated dancer as itself), ♥ "any" as one sender, "panel" (so Peter can fill it by
  hand from three dancers' ♥s).
- **Full.** The heart that fills it is the trigger: the meter flashes, swells, sends a ring out and runs empty over
  kBurstSeconds (2); hearts don't count for kCooldownSeconds from the fill (5 s; Peter 2026-12-11: "as long as it's
  still clear during those 5 seconds that hearts go to the heart meter and that it's cooling down and will be back
  soon"; at first 90, then 30; a static_assert keeps it at least the burst, or hearts sent during it would be lost).
  Cooling after the burst: it stays shown (On a heart too), the rim silver, a silver line rising from the point to the
  top as it recharges (HeartMeterLook::cooling, 1 to 0 over the cooldown after the burst), the rim back to pink in its
  last fifth; a heart sent meanwhile still makes it swell (it got there, it just doesn't count), and it pops when ready.
  With so short a cooldown, quick fills bring the other reward, then bursts, each restarting the 60 s of what the
  meter brought.
- **What it brings** (2026-12-11, Peter: "I think I just want the truss mixed in with the other heart fill behavior
  options I can choose from generally"): the Dancers card's **Brings** chips, **Mirror ball**, **Drone** and
  **Lighting rig**, any of them, at least one (heartmeter::Brings; `reforce.Guests.HeartMeterReward`, saved as a list,
  "ball,drone" to start; `beatset heartmeterreward ball,drone,rig`; the old values load as before: auto is the ball and
  the drone, ball, drone). heartmeter::rewardFor (pure, unit-tested): the lit ones take turns (ball, drone, rig, round,
  starting after the last one it brought, the ball first), skipping any already out; every lit one out, a burst (a
  confetti drop and cold sparks for 2 bars). Ball and drone alone are exactly the old auto. The ball or drone it
  brought goes again after kRewardSeconds (60; a burst while it is out restarts that); turning it on or off by hand
  meanwhile (`mirrorball`, `drone`) makes it the DJ's again, so it stays. They go with the floor like always.
  - **The lighting rig** (Peter picked "the crowd starts it and the music lands it"): it starts coming down at once
    (Rig::start; 8 bars), and its hit lands on the next drop (a drop while it comes down lands it within a bar), or, with
    no drop, on the next bar line once it hangs, as when started by hand (a bar line rather than a phrase start: the
    rig has no phrase clock, and a phrase can be 8 bars off). Timed whatever Rig show says (Rig::setTimed): 16 bars from
    its hit (a drop in it: 8 more at least), then the beams close and it goes up. Pressing **Lighting rig** while it is
    out makes it the DJ's, as Rig show says (Until off: down until he presses it again); the button shows "Rig · show
    (hearts)" while it is the meter's, and status has danceRigHeart. A fill whose turn is the rig while the hearts' rig
    is still out (Reward::RigMore) gives it 8 bars more from now and a fresh hit on the next bar line (Rig::more;
    closing: the show goes on; going up: down again); while the DJ's rig is out the rig is skipped like the others.
    Ball and drone fills are unchanged.
  - **Hearts aim beams** (Peter picked "hearts during the show aim beams"; Visualizer::rigHeart, Rig::heart): while the
    rig comes down or shows, however it was started, a heart from a guest whose dancer is on stage (the panel's ♥ by a
    dancer too: the same sender as the meter's) turns kRigHeartHeads (3) beams, the free heads nearest that dancer, onto
    their chest for kRigHeartBeats (1), overriding the move for those heads (snapping there, a little brighter), then
    they glide back into the move over kRigHeartGlideBeats (.75). At most kRigHeartCap (6) heads at once, so the move
    stays readable on the other 4: near the cap a heart gets 2, at it the heads on a heart longest move to the new one;
    another heart from the same dancer gives theirs a new beat. Hearts from the corner (no dancer) only fill the meter.
  - Each step and trigger is logged ("heart meter: 2.0 of 6", "heart meter full (6 hearts): the lighting rig (16 bars
    from its hit, then up)", "more lighting rig (8 bars more and a new hit, then up)", "lighting rig: 3 beams on Uma (a
    heart)", "lighting rig: yours now"). Tests: tests/test_engine_heartmeter.cpp (turns over any combination, more rig,
    the names and the old values, saved settings), tests/test_engine_rig.cpp (a heart-brought show timed with Until
    off, more show and a fresh hit, taken over; hearts turn beams onto a dancer and back, split under the cap).
- **Shown** (`reforce.Guests.HeartMeterShow`; Peter undecided): **fade** (to start) from the first heart until it has
  drained empty, then fading out over 1.2 s; **always** all the time while someone dances (empty until hearts come
  in). Off (`reforce.Guests.HeartMeter` 0): nothing counts or shows. It fades with Hide dancers.
- **The look.** Not a widget: a ruby glass heart (Inigo Quilez's exact 2D heart as a distance field, 8.5 % of the
  frame's height, 92 px at 1080p), dark see-through glass above red liquid that fills from its point up, the
  surface waving and lit, small bubbles rising in it; a pink rim and a glow round it that grow as it fills; it beats
  lub-dub on the beat like the ruby hearts, swells as a heart comes in, flashes white and sends a ring out when it
  fills. Over everything of the stage's, after the drone's picture, under the lyrics and now playing; its coverage goes
  into the Syphon alpha like the picture's.
- **Where.** The lower right corner, 3 % of the height in from the edges. The drone's picture is there too (a quarter
  of the width, DancerPipeline::pipRect): while it shows the meter eases up to just above it, right-aligned with it,
  and back down when it leaves.

## Lasers, cold sparks and a bubble machine (Peter 2026-11-28)

Picked from a second list of ideas ("lasers through the fog, cold-spark fountain, and bubble machine"). The card's
sections are now Party (Confetti, Balloons, Bubbles, Sweep up), Lights & fog (Mirror ball, Lasers, Fog; the Spots and
Lasers colors) and CO₂ & sparks (CO₂, CO₂ chase, Sparks; CO₂ on drops, Sparks on drops). All of them follow the dance
floor rule above (refused with nobody dancing, gone with the last dancer).

- **Lasers** (engine::stagefx::Lasers): three projectors at the back over the dancers' heads (the middle one higher),
  their apertures glowing. Patterns hold 4 bars, then the next (seeded, never the same twice): sweep (fans of 9 beams
  swinging side to side), scan (wide fans tilting from the floor to over the camera on one beat and back on the next,
  snapping then gliding), cross (single beams from the outer projectors crossing, the middle one swinging the other
  way), tunnel (a turning cone of 14 beams from the middle aimed just above the camera, seen down its length), and
  (Peter 2026-11-29, "more laser patterns") fan (each projector's 11-beam fan snapping wide on the beat and closing
  through it), chase (two chasers, one from each side, stepping across 21 aims a sixteenth, there and back, crossing in
  the middle; each aim a bundle of 3 beams with a fading tail), wave (a broad sheet of 21 beams from the middle just over
  the crowd, its tilt rippling across once a bar, the outer fans riding the same wave), burst (on every eighth, 5 beams a
  projector in new scattered directions, hashed from the eighth, flashing and dying) and spin (four-spoke propellers, the
  outer two turning against the middle one, half a turn a bar). Snapshot sheets of all nine:
  `REFORCE_LASER_VIEWS=dir reforce_render_tests -tc="*laser pattern views*" --no-skip`. On from
  the next beat; off at once. A little flash every beat; a drop changes the pattern at once with a bigger flash. A beam
  ends on the floor or the wall with a glow dot, or fades out in the air short of the camera. Colors:
  `reforce.Dancer.LaserColor` (green, red, blue, cyan, magenta, rgb: one projector each; saved. Cycle, a new color
  every 4 bars, was taken out 2026-12-01: "remove the 'cycle' laser coloring option"; a saved cycle loads as green).
- **Streak pass** (render/DancerPipeline): laser beams, sparks and glow dots are one instanced quad each, added in the
  stage pass and depth tested against the dancers. A laser shows in the haze (faint, patchy, drifting) and blazes in the
  low fog. With the fog on they are drawn after it (hidden behind dancers by the distance target), so a beam blazes in
  the fog instead of being covered by it.
- **Cold sparks** (engine::stagefx::Sparks): seven fountains (five along the back, one at each front corner) spray for
  2 bars from the next beat (`beatset sparks BEATS` for another length): about 520 sparks a second each, up a narrow
  cone at 3-4.5 units a second (about a dancer's height), arcing over under gravity (5.8 units / s², a dancer being
  about 1.7 m), bouncing low off the floor and skittering, cooling from white to gold to orange over .7-1.4 s, drawn as
  short streaks along their motion. While they spray each fountain is a flickering warm light (up to 8) that lights the
  floor, the dancers (by their normals) and the fog. **Sparks on drops** fires them on every drop.
- **Bubble machine** (Visualizer::stepBubbleMachine): an engine::bubbles::Sim with Src sides (a wand just off each
  side, low, blowing in), 14 a bar, 30 px, sinking slowly (Rise -.35), at most 70. Each new bubble gets its own stage
  depth over the floor where the dancers are (seeded by its id) and the size for it; it pops at once (Sim::popNow,
  Tally::touchPops) when a dancer's hand, foot (7 cm) or head (15 cm) touches it or it reaches the floor, and otherwise
  after 48 beats. Drawn like the guests' hearts: after the dancers, each pixel hidden where the stage is nearer the
  camera (the dancers, their props, the drone: the stage pass's distance from the eye, DancerPipeline::distance and
  render::BubbleOcclusion; Peter 2026-12-01: each bubble used to go wholly behind or in front of the dancers, so of two
  stuck together near a dancer one came and went). Bubbles stuck together share their mean distance. The same in the
  drone's view, against its own distance. Sweep up pops them all.
- Cost at 1080p (offline, five dancers, the mirror ball, lasers, fog and bubbles on, two spark bursts): 2.4 ms GPU on
  average, 3.0 ms p99 (the stage alone .7).

## Laser sheets (Peter 2026-12-01)

Peter: "new laser effects ... something that's like horizontal sheets in various patterns. And I want it to have the
sweet effect of swirling smoke when it intersects the CO2 clouds." The Lasers card's **Sheets** (`beatset sheets
on|off`, session only; in the lasers' color, `reforce.Dancer.LaserColor`; both can be on at once). Follows the dance
floor rule (refused with nobody dancing, gone with the last dancer). On drops since the same day (Peter: "I want laser
sheets included in the 'lasers on drops' rotation"): each drop picks the beams, the sheets or both, never the same
pick twice running (and never the same color); one on by hand is left alone (the drop brings the other).

- **engine::stagefx::Sheets** (pure, unit-tested): a sheet is a fan scanned so fast it reads as a plane (Sheet: the
  aperture, the plane's normal, the fan's middle direction and half-angle, its reach, thickness 2.5 cm; optionally
  chopped into blades across the fan). Its running order is the lasers' (engine::stagefx::LightShow, shared with
  Lasers: on from the next beat, off at once, 4 bars a pattern, seeded, never the same twice, a drop a new one at once
  with a bigger flash). Patterns: **ceiling** (one wide sheet just over the heads, breathing), **layers** (three level
  sheets stacked at knee, waist and over the heads, the beat's one blazing: low, middle, high, middle), **lift** (one
  level sheet gliding down to the floor over a bar and back up over the next), **stairs** (down a level each beat,
  from over the heads to the knees, up again the next bar), **rock** (rolling side to side at head height, a swing a
  bar), **blades** (the ceiling chopped into ten blades sweeping across, half a blade a beat, widening on the beat),
  **cross** (two sheets from the outer projectors rolled against each other, an X seen from the front, swapping every
  two beats). Every sheet stays within about 14 degrees of level. The apertures glow (dots in the streak pass).
- **Drawn** (render/DancerPipeline sheet_fs): per pixel after the stage, the low fog and the smoke (the distance target
  is kept while sheets are up). Where the pixel's ray crosses a sheet's plane before it meets anything: faint and
  patchy in the haze (kSheetHaze), brighter at a glance along it (the path through a thin sheet, up to 14x), blazing in
  the low fog; where the ray meets a dancer, the floor or the wall within the sheet's thickness of its plane: a bright
  line (kSheetLine; at least a pixel and a half wide, its light spread), only where the surface faces the sheet's
  aperture (Peter 2026-12-01: "the laser is shining from behind the dancers?": the line showed on their fronts; the
  normal comes from the neighbor pixels' points, on each axis the nearer one so not across an outline): with the
  projectors at the back, the camera sees rims at the dancers' sides, not rings on their fronts; nothing shadows (a
  dancer in front of another along the sheet does not hide it from the one behind). Inside the fan only (soft edges), fading over
  the last 45 % of its reach, brighter near the aperture (the fan spreads, 2.2 / (1.2 + distance)). Hidden by CO2
  smoke in front, as the beams are.
- **Shadows** (Peter 2026-12-01: "the dancers should technically occlude the laser sheets that pass through them from
  behind"): each frame, for each sheet, engine::stagefx::sheetShadow cuts every body part and prop (balloons, the
  ball; parts under 3 cm left out) with its plane and keeps, for 256 directions across its fan, how far its light gets
  (a part blocks from a little past its middle, so the near side of a body stays lit). sheetAt darkens a point past
  that (soft over a direction and 12 cm), so the haze, the lines on what it cuts and the smoke's slices all show the
  dancers' shadows: a dark wake streaming from each dancer through the lit smoke, no line on a dancer or floor
  behind another. From the stage camera a wake runs towards the eye, mostly behind the dancer in clear air; it shows
  in smoke in front of them. Tests: the cut's distance and spread (tests/test_engine_stagefx.cpp); in a cloud just in
  front of a dancer the slice is dark straight in front of them and lit to either side.
- **In the CO2 smoke** (puff_fs, sheetSlices): each puff marks the sheets whose plane passes through it (the vertex
  stage); per pixel, where the view ray's chord through the puff crosses a sheet's slab, the puff gives back light of
  its own (added whatever its outline there) in the sheet's color: as much as it holds smoke at that point (a soft
  ball round its center) times its mass, longer paths at a glance brighter (up to 8x), hidden behind what the stage
  has nearer. The slice's texture (sheetSwirl) is the shared noise field turned into curls by a slow drifting warp
  (big, about 2.4 units of it), thin bright wisps where the field crosses its middle and denser pockets, evolving with
  the smoke's clock. It follows only .15 of each puff's texture offset (kSheetFollow): overlapping puffs' offsets
  differ, and following them fully the thin wisps did not line up (grain). Leveled off in its own color as the beams'
  glow is; the smoke's own room light steps back where it is strong. From the stage camera a level sheet is seen at a
  glance (the eye is about at head height), so a slice reads as a glowing, swirling band across the cloud; from the
  drone, from above.
- Cost at 1080p, five dancers: three sheets (layers) .18 ms GPU in clear air, .77 ms more through a blast's clouds
  coming down (tests/test_render_dancers.cpp, the CO2 cost test).
- Tests: tests/test_engine_stagefx.cpp (on at the next beat; every pattern level-ish, in the room, an aperture dot
  each; all patterns come round; a drop changes it; off at once), tests/test_render_dancers.cpp (a sheet from behind
  leaves the dancer's front dark, the same sheet from in front draws a line there; the slice in a cloud far brighter than the sheet in clear air there, with swirls; a sheet over
  the cloud lights none of it). Snapshot sheets of every pattern, in clear air and through a blast, and a short run of
  frames: `REFORCE_SHEET_VIEWS=dir [REFORCE_SHEET_MOVIE=dir] reforce_render_tests -tc="*laser sheet views*" --no-skip`.

## Flame pyro (Peter 2026-12-05, a prototype)

Peter: "prototype flame pyro effects, vaguely like the CO2. I want generative flames that look good, take your time."
The CO₂ card (now **CO₂, sparks & flames**) has **Flames**, **Flame chase** and **Flame wave** (`beatset pyro
fire|chase|wave|SECONDS`; session only); on drops: "Drop looks" below.

**Flame wave** (Peter 2026-12-06: "a pyro effect that goes for 8 beats: all 6, outer, middle, inner, all 6, inner,
middle, outer. This should be a pyro option for drops"): one step a beat from the next (the drop's own beat on a
drop), the jets in pairs from the ends in: all six, the outer pair, the middle pair, the inner pair, all six, inner,
middle, outer (engine::stagefx::kPyroWave): 8 beats. Twice 2026-12-06..07 (Peter: "Make flame wave twice as long
repeating the pattern"), once again 2026-12-07 (Peter: "go back to normal length for each of those but leave open the
option to repeat like now for later"): Pyro::fire's `repeats` plays a chase's or a wave's pattern that many times;
kPyroWaveRepeats and kPyroChaseRepeats (1) are what the buttons and the drops use, 2 for the doubled length. Each shot 0.3 s (kPyroWaveShot), between a fire's 0.8 and a chase's 0.18,
so a beat's shot has let go before the next one at dance tempos. A drop look of its own (`flamewave`).
Follows the dance floor rule (refused with nobody dancing; a shot still waiting for its beat or a chase's next sweep is
called off with the last dancer, fire already burning burns out). Previews (stills and a clip): ~/reforce/pyro_previews.

- **engine::stagefx::Pyro** (pure, unit-tested): six flame jets along the back, in front of the visuals (.3 in front of
  the wall, across .9 of the width there), straight up. (Front corners as the CO₂'s were tried: from the stage camera
  their nozzles sit on the frame's bottom corners and their fire stood over the back row's outer jets.) A shot opens a
  jet's valve for `open` seconds (kPyroShot .8, .4 until Peter 2026-12-06: "Maybe make the Flames single shot last twice as long too"; a chase kPyroChaseShot .18; `pyro SECONDS` .1-4 holds the column that
  long); its fire burns on kPyroBurn (.9 s) after the valve closes. Fire: every jet at once on the next beat (at once
  when pressed within a sixth of a beat after one); chase: left to right a sixteenth apart, back right to left on the
  next beat, four sweeps (kPyroChaseSweeps × kPyroChaseRepeats; eight 2026-12-06..07, "Flame wave" above), each jet up to three shots burning at once. Each shot a little stronger or
  weaker and its own seed. Flame (one shot's fire for the renderer: nozzle, axis, age, open, height kPyroHeight 1.75 =
  about 3 m, power, seed); flameGlow(age, open): how bright (up in about .1 s, held while open, dying away over about
  .3 s, gone at kPyroBurn).
- **Light**: one light a jet while its fire burns (Pyro::lights, from about the middle of its brightest shot, rising as
  the fire rises; a quick flicker), deep orange, reaching further than the sparks' (SparkLight now has a color and a
  falloff; the stage takes 16 lights, was 8). It lights the floor, the dancers, the low fog and the CO₂ smoke as the
  sparks' lights do. The disco floor also mirrors the fire: each flame light as a column of fire from the floor up,
  where the view ray bounced off the floor passes it, a soft warm streak towards the camera (floor_fs; not on the VIP's
  carpet).
- **Drawn** (render/DancerPipeline pyro_vs, pyro_fs, pyro_over_fs): each shot a volume of fire, marched per pixel (30
  steps, jittered) at half size into its own RGBA16F target within a rectangle round its box on screen, back to front,
  then laid over the stage after the CO₂ smoke and the low fog (before the lasers and sparks). The fire's shape at its
  age (flameShape): a cone from the nozzle whose head shoots up (most of its height in about .2 s) and rolls out into a
  fireball a little taller than wide; once the valve closes the foot lets go and rises fast, the head rises on, buoyant,
  and it breaks up (only the strongest of the turbulence left: licks) and cools to dark red. Its turbulence: the fog's
  tiling noise volume, rising with the fire (finer octaves faster), a gentle warp leaning the big rolls; it tears the
  edge into billows (more higher up and as it burns out; little low in the column, which stays whole). Heat: hot through
  most of it, the billows' tops hottest, the folds between them cooler, cooling at the edge and towards the head; color
  from heat: dark red, orange, yellow, yellow-white, its light rising steeply with heat; the cooler parts hide more
  (soot). Laid over the stage with each channel leveled off past .6 (the hottest go yellow-white, not flat), hidden
  where the stage is nearer than the fire (a dancer in front: the fire's distance weighted by its light, kept in a
  second target, against each full-size pixel's) and mostly by CO₂ smoke in front (a fifth of its glare still shows
  through thick smoke, which the fire's light also lights orange). The drone's view gets it too (a true volume from
  any side).
- **More real, wisps and embers** (Peter 2026-12-05: "iterate to improve flame appearance. More realistic. More
  notion of wisps of flame and spark upward?"; 15 rounds of snapshot sheets and clips, ~/reforce/pyro_previews
  v2_*). The first look read as soft yellow cotton: one tone, no tongues, a brown haze as it burned out. Now:
  - Tongues: a ridged octave of the noise stretched up the flame (features about 2.5 times taller than wide, rising
    faster than the billows) tears the edge into licks, more higher up; the edge is crisp (a narrow band) and the
    inside not solid (the sheets along the tongues dense, the gaps between them thin).
  - Wisps: over the head a narrow plume just outside the fire (fireInside) that only the strongest tongues reach
    into: licks curling up off the fireball and tearing away. The box reaches .3 H higher for them (it cut the heads
    off flat).
  - Color: heat varied strongly (bright sheets, darker orange folds), a more saturated ramp (deep red, orange,
    yellow-orange, a yellow core) and less light (kFireEmit 12 -> 4.5): the core no longer flattens to cream.
  - Burning out: what is left keeps burning (heat falls only to .55) while the threshold eats the fire down to its
    strongest licks; a cool fringe hides next to nothing (fireSigma ~ T^2), so no brown haze and no dark rim.
  - Glow: the fire's light bloomed round it from the half-size target's mip levels (8, 16, 32 pixels; one blit a
    frame), and its light sharpened against the next level down (the color only: sharpening what it hides drew dark
    rims in the smoke). 36 steps (30 left a sandy grain).
  - Embers (engine::stagefx::Pyro::streaks, drawn as the sparks are): thrown up out of each burning shot, most from
    the head (140 a second while the valve is open, a burst of 260 decaying over .25 s as the fire lets go), from
    inside the fire as flameShape grows it; carried up on the hot air (slowing as they cool), a wobble in the
    turbulence, .45-1.55 s, yellow-hot to orange to a deep red, twinkling. At most kMaxEmbers 2400 (the streak
    buffer grew by as many). The pyro stays active until its last ember is gone.
  - No hard edges (Peter: "the main 'texture' sometimes ends abruptly in a hard edge with the background"): the
    tongues pushed the fire past two limits that cut it off, the box's sides (straight vertical edges) and fireAt's
    early out at fireInside 1.7 (an arc round the fireball). Now the reach is kFireReach 2.4 with the fire fading out
    over its last .45, the box is wider (R x 2, H x .27) and the fire fades out towards its sides and top. A coarse
    look along each ray (16 points, the envelope only, no noise) finds where it can meet fire, and the 32 steps march
    only that stretch. The sharpening is down to .1 (more of it brought out the march's grain at the fringes);
    interleaved gradient noise for the jitter drew diagonal hatching, so the jitter stays random.
  - Tried and left out: a lower opacity over the stage (to lose faint rims in thick CO2 smoke, which the first look
    had too): over bright visuals the flames went see-through and pink.
  - Cost now (same test): .83-.87 ms more on average over a shot's life (was .48 for the first look), about 1.4 with
    a chase in full swing (was .71), about 1.05 through CO2 smoke.
- **Three looks tried** (snapshot sheets kept in ~/reforce/pyro_previews: compare_A_volume, compare_B_sheet,
  compare_C_puffs; the code of B and C is in the prototype's first commit): (A) the marched volume above; (B) the same
  fire on one sheet through the jet's axis facing the camera, as thick as the envelope there: punchier and crisper, but
  a cut-out (pale soot fringes at the heads where nothing glows) and flat from the drone; (C) billboard puffs: 48 soft
  noisy blobs a shot, blown out while the valve is open and worked out from the age alone: a string of beads early, a
  soft cartoon mushroom later, no tongues, and it would want many more puffs and sorting. A won: real tongues and
  billows, depth, right from any side, at a cost like the CO₂'s.
- Cost at 1080p, five dancers (tests/test_render_dancers.cpp): .48 ms GPU more on average over a shot's life (.36 as
  it shoots up, .62 at its biggest), .71 with a chase in full swing (13 shots), .55 more than the smoke alone through a
  CO₂ blast's clouds; CPU negligible.
- Tests: tests/test_engine_stagefx.cpp (on the next beat, every jet at once, six along the back, lights while it
  burns, gone after kPyroBurn; a chase's stagger and its way back, four sweeps, eight when repeated; called off with the dance floor; a
  longer shot); tests/test_render_dancers.cpp (fire up each jet, warm; nothing between two jets; the floor in front
  warmer; a dancer in front not covered by it; no flames draws byte for byte as before; the cost). Snapshot sheet and a
  clip: `REFORCE_PYRO_VIEWS=dir [REFORCE_PYRO_MOVIE=dir] [REFORCE_PYRO_SIZE=960] reforce_render_tests -tc="*flame pyro
  views*" --no-skip` (a shot through its life, a chase, through CO₂ smoke, in the fog over bright visuals, the drone's
  view).
- For Peter to decide: whether to keep it; on drops off (as now) or on like the others; six along the back, or fewer,
  or some at the front; height (kPyroHeight, now about 3 m: the heads reach the frame's top); a shot's length (.4 s)
  and how long it burns on; color (now natural; a "colored flame" option is easy: the ramp in fireColor); how strongly
  it lights the stage (Pyro::lights 1.4).

## Drop looks (Peter 2026-12-05)

Peter: "Having either CO2 or sparks at the same time as flames on drops seems like overkill. I also want a way to
sometimes get CO2 chase and pyro chase on drops. CO2 and sparks at the same time is fine. ... I would be fine with
randomly selecting different behavior per drop." Before, CO₂, sparks and flames were each on drops or not
(co2drops, sparkdrops, pyrodrops), and all those on went off together.

- Six looks (engine::stagefx::DropLook): **CO₂**, **Sparks**, **CO₂ + sparks**, **CO₂ chase**, **Flames**, **Flame
  chase**. The flames are looks of their own, so they never go off with the CO₂ or the sparks. A seventh since the same
  evening: **Prism** ("Lasers through a prism" below), the Lasers card's Prism since 2026-12-06 (Peter: "The prism goes
  more with lasers than with CO2, sparks, and flames"); **Flame wave** 2026-12-06 ("Flame pyro" above). Since
  2026-12-06 too (Peter: "Change the CO2 chase on drops option to be both CO2 chase and sparks. And get rid of the
  basic CO2 and Sparks on drops options"): five looks, **CO₂ + sparks**, **CO₂ chase + sparks** (`co2chase`, the
  sparks for 2 bars from the drop as with CO₂ + sparks), **Flames**, **Flame chase**, **Flame wave**; "co2", "sparks"
  and "prism" in a saved list were skipped until 2026-12-09 (now unknown names: the list is ignored).
- Each drop fires one of the lit looks, picked at random (equal odds, pickDropLook), never the one before while another
  is lit. One lit: every drop fires it. None: nothing on drops. Logged ("on the drop: flamechase"); the card shows the
  last pick with a dot.
- The card's **On drops · one at random** chips (in CO₂, sparks & flames); saved (Peter: "Save between sessions"):
  `reforce.Dancer.DropLooks`, "none" or a comma list, `beatset droplooks`. CO₂ + sparks to start (what the drops fired before). (The older `co2drops`,
  `sparkdrops`, `pyrodrops on|off` lit or unlit CO₂ + sparks or Flames until 2026-12-09.) Lasers on drops is apart, as before, and goes with any look.
- Without a beat clock (rekordbox not playing yet) a drop by hand (Drop!) or a heard one set off nothing on the stage:
  syncInput left SYNC_DROP at 0 with no clock (the Director's scene switch took the drop anyway). It passes the drop
  now (not SYNC_BUILD), so the drop looks, lasers on drops and the dancers go off without a clock too.
- Tests: test_engine_stagefx.cpp (parse / print every mask, one lit always it, never twice running, about even),
  test_web_api.cpp, test_engine_m6.cpp (saved in its own words).
- **Two parts since 2026-12-07** (Peter: "I now think that I very frequently or even always want CO2 and sparks on
  drops, and sometimes want flames as well"; "sometimes for the flames be a fixed chance ... 1 in 3 drops"). The
  flames-alone rule above is gone. Each drop picks one of the lit CO₂ looks (`co2sparks` shown as CO₂ blast,
  `co2chase`; kCo2DropLooks) as before, and on top of it, as often as **Flames** says (engine::stagefx::DropFlames:
  **Off**, **1 in 3**, **Every drop**; `reforce.Dancer.DropFlames`, `beatset dropflames off|sometimes|every`), one of
  the lit flame looks (Shot, Chase, Wave; kFlameDropLooks). Each part never repeats its last pick while another is
  lit. 1 in 3 (dropFlamesFire): never two drops running, an even chance after a drop without, so p = (1 − p)/2 = 1/3
  over a set. The saved list (`DropLooks`) keeps its names. With no DropFlames saved yet, a list with a flame look in it
  loads as 1 in 3 (closest to how the flames came up before), else Off. The card: lighting a flame look while Off sets 1
  in 3; turning the flames on with none lit lights all three; the flame looks dim while Off. The status's
  `danceDropLook` is the last drop's picks as a list ("co2chase,flamewave"); `danceDropFlames` the setting.
  Tests: test_engine_stagefx.cpp (1 in 3, never twice running),
  test_engine_m6.cpp (saved, the load rule), test_web_api.cpp.

## Lasers through a prism (Peter 2026-12-05)

From a list of ideas for the gem renderer, Peter picked: "Your stage lasers could hit a big diamond above the dancers
and fan out into rainbow beams. This would be a strong drop moment."

- **The diamond** (engine::stagefx::Prism, PrismGem): a round brilliant, kPrismRadius .32 (about 55 cm next to a
  dancer of 1.7 m), hanging over the back of the floor (z kPrismZ -.55, in front of the mirror ball's spot; a little
  under the ball's height, `Stage::hangY - .2`; to the right, .58 of the half width, while the mirror ball is up).
  It comes down from above the frame in 2.8 s (on) or drops in in .45 s, slowing as it arrives (a drop look), bobs a
  little (2.5 cm over 2 bars), and turns about its own axis: a turn every 16 beats quiet, spun up to a turn every 6
  beats by a drop, easing back over about two bars. Quiet it only glints (the facets catching the light as it turns,
  a faint light inside).
- **Drawn by the gem renderer** (render::BubblePipeline, the Ruby kind's rubyHeart; docs/3d-design.md "Ruby"): one
  instance made by render::prismGemGpu (projected with the stage camera: its center and the pixels of its radius; cut
  round, stone diamond: ior 2.42, dispersion 7 %), drawn by BubblePipeline::encodeGems after the stage, hidden pixel
  by pixel where the stage is nearer (the distance target, as the stage's bubbles). New in the shader, used only by it
  (o.z 1, "upright"): its axis (the table's normal) up the picture, tipped .32 rad towards the camera, the spin about
  that axis (the hearts keep turning about the picture's vertical). So it reads as the familiar diamond: table on top,
  pavilion to a point below. It refracts what is behind it, the beams meeting in it included. Its flare (m.w) for the
  upright one is the diamond's fire: each facet flashes a color of the spectrum (a hue from the way the light leaves
  it, turning as it turns) over a soft white glow, instead of the ruby's even inner glow (which turned the diamond
  milky white).
- **The drop** (Prism::fire): white laser beams (.012 wide) from seven sources converge on it: the lasers' three
  projectors at the back (their apertures glowing), two low at the front corners and two out at the sides, level with
  it; where they meet, a white blaze (two glow dots, under the gem, so it refracts them). Out of it: kPrismBundles 9
  fans, each one beam split into kPrismColors 7 (engine::stagefx::spectral: red, orange, yellow, green, cyan, blue,
  violet, about equally bright), the colors spreading apart by .075-.12 rad as they go, so each fan reads as a rainbow
  ribbon. Their directions turn with the diamond (the fans sweep round the room, faster on the drop); two in three
  aim down onto the floor and the wall of visuals (rainbow dots where they land), every third out over the heads.
  They are the lasers' streaks (kind Laser), so they show in the haze, blaze in the low fog, light the CO₂ smoke and
  are hidden behind dancers like the lasers. A light at the diamond (falloff .9, white washing slowly through the
  spectrum as it turns) lights the floor, the dancers and the fog. Full for kPrismFullBeats 16 (a punch on each beat,
  a flash on the drop), fading out by kPrismBeats 32 (8 bars); the beams go in a quarter second when it is cut short.
- **A build** (SYNC_BUILD, with a beat clock): while it hangs and is not firing, one white beam from the middle
  projector hunts for it, circling round it (up to .9 rad off at the start of the build, closing in as the build
  rises), and finds it at the top (build .95): three faint fans leave it and it lights a little. The drop then fires
  the whole moment.
- **How it's turned on**: the Lasers card's **Prism** (`beatset prism on|off`; saved since 2026-12-06,
  reforce.Dancer.Prism, Peter: "save prism's setting"; on to start): every drop the diamond drops in, fires and goes
  back up after the moment, with whatever drop look fires too, shown as "Prism · firing" while a moment runs. Until
  2026-12-06 it came down and hung there between drops, and the Prism was also a drop look; Peter ("Somehow I got a
  prism just hanging out with no laser shining through it"; "Keep the switch, but have it mean every drop fires the
  prism without the diamond waiting on stage between drops. And remove the Prism option under on drops"): no hanging
  any more (engine Prism::set is unused by the app), and "prism" in a saved drop-look list was skipped (until 2026-12-09). With the last
  dancer it goes up, a moment cut short.
- **In the camera drone's picture** (Peter 2026-12-06: it was missing): Visualizer::stepDroneSoap projects it with
  the drone's camera (render::projectDroneView, render::prismGemGpuAt) and draws it over its view with the guests'
  hearts, hidden where the stage is nearer; not when the drone is right by it (over half its view's height: up against
  the lens it would be a flat disc). The drone filmed the dancers from above and almost never had the diamond in
  shot, so when the prism fires (by hand or the drop look) the drone glances at it for 6 s (Visualizer::dronePrismGlance,
  Drone::glance with the diamond as its point and no dancer): it turns and drifts to just in front of it, the rainbow
  fans round it, then back to its shot. A guest's heart glance takes over from it.
- Cost at 1080p, five dancers (tests/test_render_dancers.cpp, the prism cost test): about .25 ms GPU quiet (mostly
  the gem pass's copy of the frame with its mips), about .3 on the drop and fading (some 130 streaks; the gem a few
  hundred pixels across).
- Tests: tests/test_engine_stagefx.cpp (the spectrum; comes down, turns, quiet without beams; a drop: white beams
  ending at it from every source, rainbow fans from it in many hues, its light, spun up, the fans sweep; full then
  gone, the diamond staying; the drop look alone drops it in and takes it back up; to the side with the ball; gone
  with the floor; a build's beam hunting round it, then on it with three fans), tests/test_render_dancers.cpp (none
  draws the stage as before; quiet: big, over the heads, bright facets, no beams; the drop: red, green and blue beams
  below it, the diamond much brighter; cost), test_web_api.cpp, test_engine_m6.cpp (the drop look and the toggle saved). Snapshot sheet and a clip: `REFORCE_PRISM_VIEWS=dir [REFORCE_PRISM_MOVIE=dir] [REFORCE_PRISM_SIZE=960]
  reforce_render_tests -tc="*prism views*" --no-skip` (quiet, a build hunting, found, the drop .1, 1, 4 and 20 beats
  on, over bright visuals, in the low fog; the clip: a build's end and a drop, 12 s).
- For Peter to decide: on drops by default (now only by hand or ticked); its size and height; how long the moment
  lasts (8 bars); white beams in (now) or in the lasers' color; whether the fans should also hit the dancers (now they
  pass in front of or behind them, like the lasers).

## Lighting rig (Peter 2026-12-11, a prototype)

Peter: "I'd like to prototype some more impressive lasers and effects. I'm thinking about some additional lighting and
laser rigging structure that could maybe hang from the ceiling above the dance floor and descend and be super showy
and impressive. I'd want everything to interact in a fun way with it, like the smoke with the lights, and the balloons
and confetti. It's possible this will be too noisy and distracting but I'm thinking about 'big moment'
possibilities." Both truss shapes were prototyped ("prototype both"); one setting picks.

- **The truss** (engine::stagefx::Rig, src/engine/StageRig.hpp): aluminum box truss (kRigTruss .17 square: four
  chords, a zigzag of lacing on each face), drawn as the dancers' parts are (metallic capsules, outlined chords). Two
  shapes: **halo**, a ring of 32 segments, radius .6 of the frame's half width at its depth (.9 .. 2.0), at most
  kRigHaloDepth 1.5 deep from its middle with its back at kRigHaloBack z -1.5 (round 2: at radius 2 the round ring's
  back went through the wall of visuals at z -2; now its middle moves forward and it is a little oval, its front where
  it was, clear of the wall, the lasers' projectors at -1.7 and the spark fountains at -1.88); **rect**, a
  rectangle .65 of the half width either side (1 .. 2.2) and .95 deep, in segments of about .25. It hangs over the
  middle of the floor (z kRigZ -.5) with its bottom at kRigHangY 1.74 (a little over half a dancer's height above the
  heads), raked kRigRake .12 rad towards the camera so we see into it. An LED strip runs under it (emissive, fabric 7
  in the shader): two bands chasing round once a bar over a dim glow while it comes down; in the show a punch on every
  beat and a band sweeping round in the last beat of each bar; white on the hit and with the strobe. Four chain hoists
  (a motor on top, the chain straight up out of the frame).
- **Coming down and going up**: hidden above the frame, it comes down on its chains over kRigLowerBeats 32 (8 bars;
  eased in and out, heavier and slower than the mirror ball), settles with a small damped bounce and swing, and sways
  slowly while the heads move. **The hit** is the first drop while it is coming down or hanging (it lands within a
  bar if the drop comes early), else the next bar line once it hangs. **How long the show lasts** (Peter 2026-12-11,
  round 2: "when I manually trigger the trusses, I'd like them to stay down until I ask them to go back up. Or at
  least I'd like that option"): **Until off** (the default, Rig::setHold, `beatset righold on`, saved as
  reforce.Dancer.RigHold): the show runs, a new move every 2 bars, until the button is pressed again; or **16 bars**
  (`righold off`): kRigShowBeats 64 from the hit, a drop in the show keeping it going at least kRigDropShowBeats 32
  (8 bars) more. Either way a drop in the show is a new hit (blinders, fan, strobe). At the end (or on off) the beams close on the next bar line (straight down, fading over a beat), and it goes up in kRigRaiseBeats
  16 (4 bars). Started just after a drop (SYNC_DROP still over .6 when the button is pressed) it comes down in
  kRigFastLowerBeats 8 (2 bars) and that drop is the hit. Gone between moments (nothing drawn, nothing costs).
- **The moving heads** (kRigHeads 10, evenly round the truss, hanging under it) and **four blinders** (on the front's
  outer face, two either side of the middle). Before the hit the heads search slowly at half level. On the hit the blinders flash (a hard hit fading like
  tungsten, an orange tail) and light the dancers, the beams snap open from straight down into a fan, and the strobe
  (Peter, round 2: "don't worry about photosensitive viewers"; it was one flash a beat for three beats) is a real
  strobe: a flash on every sixteenth through the hit's first kRigStrobeBeats 2 beats (8 a second at 120 BPM), then one
  on each of the next two beats (white light on everything). Then a new move every kRigMoveBeats 8
  (2 bars), seeded, never the same twice running: **fan** (snapping wide open on the bar, closing through it),
  **pillars** (straight down round the dancers, leaning out one bar and in the next, alternate heads on alternate
  beats), **cross** (scissoring to the floor across the middle), **converge** (all on one dancer's chest, a new
  dancer each time, opening a little in the last beat of each bar and snapping shut on the one), **swirl** (ballyhoo:
  every beam circling, tilting in and out), **wave** (a tilt rippling round the truss once a bar), **flyout** (out over
  the crowd towards the camera, wide and narrow on alternate beats: the lenses flare) and **crown** (leaning in under
  the middle, a chase running round). Each move snaps (quick) or glides into place
  (heavier heads, smoothed: real moving heads have mass); the dimmers are quick (25 ms). Colors (beatset rigcolor):
  **mixed** (default; "looks" until Peter 2026-12-11: "Rename it to 'Mixed'", still read; half the moves white, the rest one of deep blue, magenta, amber, ice cyan, red, the LEDs
  following), **white**, or **lasers** (the lasers' color, as the Lasers card sets it).
- **What it does to the rest** (render::DancerPipeline; the beams go to the GPU as RigU: lens, direction, cone, color,
  reach, a shadow axis): each beam a soft cone (kRigHalfAngle .05 rad, a brighter core, fading out by kRigReach 6).
  - It lights **the floor** (pools, a highlight), **the dancers and props** (diffuse, a sharp highlight), **the wall of
    visuals** a little; the floor's tiles step back while it hangs (as for the mirror ball's spots).
  - **Haze, fog and smoke** (rig_fs, after the low fog and the smoke): the ray's stretch inside each cone is marched (3
    to 10 jittered steps): faint and patchy in the haze (kRigHaze 1, drifting noise), blazing in the low fog (kRigFog
    5 x its density). In a **CO2 blast's clouds** each puff lights its own part of the beam (puff_fs, rigPuffGlow,
    kRigPuff 9): bright swirling slices in the sheets' swirl texture, hidden by the smoke in front as it should be.
  - **Shadows**: the dancers and the balloons (every body part and prop thicker than 2 cm) block the beams. Per beam
    a 24 x 24 map across the cone (engine rigShadow, on the CPU: each capsule as balls along its axis) of the nearest
    blocker's distance; past it the beam is dark: on the floor, on whoever is behind, and in the haze (the shadows
    stream through it).
  - **Balloons** in a beam glow all through (lit from inside, stronger at the edges); foil balloons and **metallic
    confetti** flash (a broad metal highlight, 7x) as they tumble through.
  - **Lens flares**: each head's lens a glow dot (bigger and brighter facing the camera), the blinders' lamps.
- **A solid thing in the room** (round 2, Peter: "I do want the balloons to physically interact with these trusses
  correctly ... The key idea is to make the 3D space feel physically plausible without weird unrealistic unmodeled
  intersections"). engine::stagefx::RigCollider (src/engine/RigCollider.hpp), filled each step by Rig::collider from
  the same description Rig::parts draws (Rig::segmentBox, Rig::fixtures), so they cannot drift apart (a test checks
  every drawn part is inside it): each truss segment's outer box, solid (a balloon is bigger than the lattice's gaps;
  the boxes overlap at the joints and fill the rectangle's corners), and every fixture as a capsule (the heads' bases,
  yokes and heads, the blinders, the hoists' motors, the chains up out of the frame; the yokes and heads marked as
  turning on their own). The rig moves as one rigid body, so a contact takes its speed at that point (velocityAt, from
  its frame now and a step ago). Queries: distance (and the way out; a grid over the floor of the shapes near each
  cell makes the near ones cheap), velocityAt, and blocked (a segment, thickened, sphere-traced): for the camera drone.
  - **Balloons** (engine/Party, each substep): pushed out of it, bouncing off (restitution .5) at its own speed there,
    with friction; on a top they grip (rubber on aluminum holds on the 7 degree rake) and come to rest and ride along;
    at an edge the surface turns away under them and they roll off. The truss coming down fast pushes a balloon in its
    way down; one resting on it as it goes up rides up out of the frame (or slides off up there); after the rig is gone
    those fall back in from above, as if they slid off up there (never left floating where it was).
  - **Confetti** passes through it. Round 2 had it land and lie on the tops (gripping, shaken off by the bounce, riding
    it up); Peter 2026-12-11: "confetti getting stuck on the truss isn't realistic because it hangs off the side
    unnaturally. I think just go back to letting confetti pass through the truss" (Party's confetti contact and
    rideRig removed).
  - **Bubbles** (the bubble machine, the Bubbles objects on stage) pop on touching it; **the guests' hearts** (soap
    bubbles) pop on it, both halves; **the guests' gems** and the objects' ruby heart (stones: they never pop) glide
    round it: from .18 before its surface their velocity turns along the surface, their speed kept, more the nearer
    (eased in); heading straight in, a gem turns towards the camera (the way it already drifts), the ruby heart
    sideways (it stays at its depth). Pushed out only as a last resort. (Round 2 pushed them out and stopped their
    rise each frame; Peter 2026-12-11: "The bouncing of the ruby hearts off the truss is unnatural...maybe they can
    more gently maintain their same speed but just in a way that doesn't intersect?")
  - **Audit of what else hangs or rises there** (round 2): the **mirror ball** (z -.9, x 0) and its cable hang inside
    the ring's or the rectangle's opening, clear of the truss and the heads in both shapes, narrow and wide shots (a
    test checks the ball is over .1 clear and its cable never crosses the rig): left as it is. The **prism**'s diamond
    hangs where the truss is (z -.55 in the middle, or to the side by the rectangle's side chord), and **flame pyro**
    (columns about 1.75 tall plus their fireballs, from the back) goes through the truss. Round 2 held both back while
    the rig was out; Peter 2026-12-11: "Flames and prism both allowed while the rig is down", so they fire as without
    it (the one place the rig is passed through, by his choice). The
    **lasers' projectors** (z -1.7) and the **cold spark fountains** (z -1.88) are behind the halo's back (it was moved
    for them); the rectangle's back is at -1.45. **CO2 smoke** passes through the truss (smoke flows through a lattice;
    the puffs collide with nothing). The **laser beams and sheets** are light. The **dancers** never reach it (the
    truss's bottom is at 1.74, a dancer about 1 tall). The **camera drone** flew through it: round 3 (below) keeps it clear.
  - CPU cost (tests/test_engine_rigcontact.cpp, RelWithDebInfo, M-series): the extreme, 4000 confetti and 64 balloons
    all in the air over the rig, the party's step .21 ms a frame without the rig, .38 with it (+.18 ms); with them
    mostly on the floor (lying confetti is never tested against it) far less.
- **The camera drone and the rig** (round 3, Peter 2026-12-11, the same principle: "make the 3D space feel physically
  plausible without weird unrealistic unmodeled intersections"; engine/Drone, tests/test_engine_dronerig.cpp):
  - **Never touches it.** The drone (about .47 across its props) plans to keep kRigClearance (.42 from its middle: its
    props' reach and a margin) from every part of the collider (truss boxes, heads, blinders, motors, chains), and is
    never let nearer than kRigMinGap (.32): a last-resort push in its flight substeps that the tests check never acts.
    It plans rather than pushes (Drone::rigFree, rigRoute): a goal inside the keep-out moves to the nearest free point
    (over the truss if there is room under the frame's top, else rings round the goal at its height, a little over
    and under it; preferring where it went last, so it keeps to one way round and does not flip), and a straight way
    that crosses the rig goes over it (up where it is, then across) or round it (a waypoint to one side, at the
    height between or over the truss among the chains). Its spring, lag and tilt are as before: the plan only moves
    the goal it springs to. With the truss at 1.74 there is no room under it (the drone flies at 1.6 and up), so
    while it is down the drone is over it or in its opening, clear of the chains.
  - **Out of the way as it comes down and goes up**: the rig says where it is going (RigCollider::sweepDy, from
    Rig::sweepDy: how far its middle moves in the next 1.5 s by its own plan: coming down, the bar of closing beams
    before it starts up, going up); a guess from its speed came too late (a rig about to start up is not moving yet,
    and the drone, hovering over the truss under the frame's top, was pinned by it). The drone keeps clear of all of
    that sweep, and checks its way against it.
  - **Shots while it is down**: the **overhead** pass goes over the truss (its top + .48), between the chains (they
    hang at the ends), filming down through the ring. The **fly-through** comes in over the front of the truss, dives
    through the ring into the opening once past the front (wherever that is: the rectangle's front is further back than
    the ring's), low over the heads in there, then pulls up all the way over the back of the truss instead of into it.
    The openings have room: the ring's middle is over 1.1 from its truss and heads, the rectangle's .75. The other shots
    follow the rule (orbit, reveal and follow mostly sit in front of it or beside it). The camera keeps its rules
    (gimbal, level horizon, never looking back at the audience).
  - **The beams on it**: lit like the dancers (the body pass's rig light), shadowing the beams in the haze, fog and
    smoke (its parts go through rigShadow with the dancers' and props'), and a glint as a beam crosses it
    (stagefx::rigGlint: a dot in the beam's color just in front of it towards the camera, strongest on the beam's
    axis; streak dots within .25 of a lens are not drawn, so its own view never sees it). In practice the beams aim
    down from under the truss and the drone stays over the heads and clear of the truss, above the lenses, so a beam
    reaches it rarely (in the clips, never).
  - Tests (tests/test_engine_dronerig.cpp): six seeded runs a shape of the rig coming down, showing, going up twice
    (once with a shot forced) and the drone flying out while it is down, every flight substep measured: the least
    distance .36 (halo) and .37 (rect), the last-resort push never acting; the truss coming down with the drone in its
    way (12 seeds x 5 shots a shape, 31 and 21 of 60 in the way): always out of the way; the fly-through through the
    opening, 4 of 4 seeds in both shapes; the overhead pass over the truss; the glint; Rig::sweepDy. Cost: the drone's
    step .017 ms a frame with the rig down (about nothing without). Clips, the whole app offline (as below, with
    `--command 0.5=beatset:drone:on --command 6=beatset:droneshot:orbit --command 19=beatset:droneshot:overhead
    --command 24=beatset:droneshot:fly-through --command 29=beatset:droneswap:on --command 32=beatset:rig:off
    --render-frames 1080`).
- **How it's turned on**: by hand only, the Dancers card's Lights & fog **Lighting rig** button (`beatset rig on|off`;
  not saved), shown as "Rig · coming down / show / closing / going up"; **Truss** (`beatset rigshape halo|rect`,
  reforce.Dancer.RigShape, saved, halo to start) and **Rig beams** (`beatset rigcolor mixed|white|lasers`,
  reforce.Dancer.RigColor, saved, mixed to start) and **Rig show** (Until off / 16 bars: `beatset righold on|off`,
  reforce.Dancer.RigHold, saved, until off to start; pressing Lighting rig while it is out sends it up). Not automatic
  on drops; since 2026-12-11 also one of what the heart meter can bring (its Brings chips; "The heart meter": 16 bars,
  its hit on the next drop, pressing the button takes it over), and guests' hearts during any rig show turn beams onto
  their dancers. A dance floor thing: refused with nobody dancing; with the last dancer it goes (the beams out, up quickly).
  Status: danceRig, danceRigPhase, danceRigShape, danceRigColor, danceRigHold.
- **Cost** at 1920x1080, five dancers (tests/test_render_dancers.cpp "the lighting rig costs"; M-series Mac, offline,
  2026-12-11): the stage alone .89 ms GPU; the rig on the hit (fan, blinders) 2.0 ms more, swirling 2.1, in the low
  fog 2.0 more than the fog alone, through a CO2 blast's clouds 2.4 more than the smoke alone. About half is the truss
  (354 parts for the halo, each a capsule mesh through the shadow, reflection, body and outline passes: .8 ms; cut from
  546 parts, 1.06 ms, by dropping the lacing's rungs and the outer LED strip, 32 segments instead of 40), half the
  beams (.9 ms; about .08 per beam: their light in the floor, wall, body and fog shaders). Only while it is on.
  Cheaper if needed: 8 heads, a low-poly mesh for the truss's rods, the beams' fog at half size.
- Tests: tests/test_engine_rig.cpp (comes down in 8 bars and hangs, settles; the hit on the bar line, the strobe's
  eight sixteenths and two beats; held: still showing after two minutes, a drop a new hit, off: closes and goes up;
  timed: a move every 8 beats never the same twice, closes after 64 beats, up, gone; every move comes round; a drop
  while it is coming down is the hit and it lands; started on a drop: fast, a drop in the show extends it; stop and
  clear; beams under the truss and never into the lens, converge on a target; parts for both shapes; deterministic;
  names), tests/test_render_dancers.cpp (none draws as before; a beam's pool on the floor and its shaft in the haze;
  a dancer's shadow in the pool; a balloon in a beam glows; metallic confetti flashes; brighter through CO2 smoke than
  in clear air; cost), tests/test_engine_rigcontact.cpp (the collider covers everything drawn, both shapes, narrow and
  wide, and stays off the back; distance, blocked, its speed; a balloon rests on top or rolls off an edge, never
  inside, rides it up; the truss coming down fast pushes a balloon; confetti passes through it to the floor; the mirror ball and its cable clear; the contacts' cost), test_web_api.cpp (the commands),
  test_engine_m6.cpp (shape, colors and show length saved, on/off not). The party on the rig, the whole app offline:
  as below with `--command 1=beatset:rig:on --command 17=beatset:balloons:64 --command 17=beatset:confetti:4000
  --command 30=beatset:rig:off --render-frames 1200` (balloons and confetti landing on it, it going up with some).
  Snapshot sheets and a clip: `REFORCE_RIG_VIEWS=dir [REFORCE_RIG_MOVIE=dir] [REFORCE_RIG_SIZE=960]
  reforce_render_tests -tc="*lighting rig views*" --no-skip` (rig_halo.png, rig_rect.png: coming down, landed and
  searching, the hit, pillars, crossing, converging, a swirl through CO2 clouds, flyout in the low fog over bright
  visuals, the crown through confetti and balloons; the clip: 20 s of the halo coming down, a CO2 blast, the drop's
  hit with confetti and balloons, three moves). The whole app offline (no window): `reforce --no-settings --no-ui
  --no-link --no-audio --deterministic --fps 30 --render-size 960x540 --render-frames 1020 --out DIR --save-every 1
  --dancer-test disco,house,pop,robot,rave --command 0.2=beatset:laserdrops:off --command 0.2=beatset:prism:off
  --command 0.2=beatset:droplooks:none --command 0.3=beatset:rigshape:halo --command 1=beatset:rig:on --command
  12=beatset:drop --command 12.6=beatset:confetti:drop --command 12.6=beatset:balloons:drop --command
  21=beatset:co2:fire` (110 BPM without a clock).
- For Peter to decide: impressive or too much (it is a lot on screen at once; the hit with the blinders and strobe is
  the loudest moment reforce has); halo or rect by default; whether the beams should be brighter in the plain haze
  (now faint, as asked: they come alive in fog and smoke); the GPU cost (about 2 ms at 1080p while on). Settled
  (Peter, round 2): size and height good; timing fine for now; looks colors good; nothing else dims during the show;
  drops never start it; a real strobe.

## Camera drone (Peter 2026-11-29)

"Sometimes at a show there's a small drone that flies over the crowd": render the drone flying round the 3D dance
floor, and show its camera's view as a small picture in picture. Peter's calls: started by hand only (the Dancers
card's **Drone**, `beatset drone on|off`, session only), a cartoon drone, the bottom right corner, and it is fine for its
camera to mostly avoid looking backwards (the room behind the stage camera is not built). It follows the dance floor
rule above (refused with nobody dancing, gone with the last dancer).

- **Flight** (engine/Drone, pure, seeded; tests/test_engine_drone.cpp): a spring towards a goal that moves with the
  shot (slightly under damped: it lags and settles like a real one, at most 5.5 units / s²), tilted into its
  acceleration (thrust = acceleration + exaggerated gravity), turned to face where its camera looks, with a small hover
  wobble. It flies in from above one side of the frame and leaves up and out over the other (its picture goes first).
  It stays over the heads (y 1.6 and up), in the room, in front of the laser projectors unless over them, and a ball's
  width and more from the mirror ball and its cable. Clear of the VIP sign's two cables too (Peter 2026-12-11: "Have the drone keep
  clear of the VIP cables"; vip::Ropes::signCables, drone::Stage::cables: .4 from each, from just under the sign's top
  up; it flew through them before, within 2 cm in the test's runs). Clear of the lighting rig, coming down, hanging and going up (2026-12-11: the
  Lighting rig section's round 3).
- **Shots**, 4 bars each, changing on a bar line (seeded, never the same twice running): **overhead** (a slow pass
  side to side straight over the crowd, looking down and a little towards the wall), **fly-through** (low over the
  heads from the front towards the wall, pulling up over the back row), **orbit** (an arc round the front of the crowd,
  looking in), **reveal** (from close over one dancer, rising and pulling back to the whole floor and the wall),
  **follow** (in front of one dancer and a little above, staying with them). The camera is on a gimbal: it turns
  smoothly by itself, keeps the horizon level, and never points back at the audience (forward z at most .2). The
  button shows the shot; `beatset droneshot NAME` picks one now (until the next change).
- **The drone** (stage parts, drawn like the dancers' props, about .47 across the props): a rounded white pod with a
  coral canopy, four dark arms, coral motors, spinning two-blade props (7 turns a second), a red light on the left
  front motor and a green one on the right (glowing, the neon fabric), a white strobe at the back on every beat, a
  blinking red REC light, skids, and the camera on a gimbal ball under the front, its lens on what it films. A soft
  shadow on the floor, fainter the higher it flies.
- **Downwash** (Fog::blow, Party::blow): under it the low fog is pushed away (a patch .3 + .12 x its height across,
  stronger the lower it flies), balloons in the cone of air under it are pushed down and out, confetti in the air is
  blown out and confetti lying under it is lifted now and then.
- **The bubble machine's bubbles** (Peter 2026-11-30: "add interactivity between the drone and the bubbles";
  Visualizer::stepBubbleMachine, from each bubble's stage point): in the same cone of air under it they are pushed down
  and out (up to 5 stage units a second squared down and 4 out, times the downwash's strength there; turned into
  frame heights at the bubble's depth and added to its velocity, Sim::nudge, which fades into its own drift in under
  a second: soap bubbles are much lighter than balloons), and one it flies into (its middle within the bubble's radius
  + .25, about its props' reach) pops.
- **Its view** (render/DancerPipeline): the same stage drawn a second time from its camera (54 degrees high) into its
  own targets, a quarter of the frame's width, 16:9, 4x MSAA, before the stage is composited (so the visuals are still
  alone in the frame). Its own parts are left out; the dancers' reflections in the floor are drawn at half its view's
  size (DancerStage::droneReflections, on since 2026-12-06, Peter: measured at 1080p, five dancers, about +.07 ms GPU
  in the picture in picture and +.13 ms swapped; faint from its mostly steep look down); the mirror ball, its spots and beams, the lasers, sparks, low fog and CO2 are all there. Over its
  view (droneOverlay, Visualizer::stepDroneSoap, each moved to where its camera sees it): the guests' hearts and gems,
  the bubble machine's bubbles, Bubbles objects' bubbles on stage (2026-12-06) and the prism's diamond. Not the name
  tags (labels on the frame, not on stage; Peter 2026-12-06: leave them out). What the stage camera
  sees is decoupled from the camera drawing the view (StageU frameViewProj, frameUV): the visuals' light on the dancers,
  the fog and the floor's reflection of the wall all look up the frame by where a point is in the stage camera's view
  (in the stage camera's own view, exactly the pixel as before; the floor reflection's dancers-only half-size pass now
  takes its light from the right place too).
- **The room** (only the drone sees it; room_fs): a dark box round the stage, as wide as the disco floor reaches (1.6
  x the visible half width at z = 0), its top 1.7 over the frame's top edge at the wall, its front behind the stage
  camera. The **wall of visuals is a screen**: where a point of the back wall lies inside the stage camera's frame it
  shows the frame there (emissive), LED pixels showing as round dots when the drone is close (only where they are 4+
  pixels apart, else moire), a thin lit edge and dark wall round it. The other walls take the screen's glow (fading
  away from it), uplights along the side walls in the visuals' colors on that side, the mirror ball's spots and the
  sparks' light; faint truss lines cross the ceiling.
- **The picture in picture** (pip_fs): bottom right, a quarter of the frame's width, 16:9, 3 % of the height in from the
  edges: rounded corners, a thin light edge and a soft shadow, the middle a little magnified like a wide lens, a
  vignette, viewfinder corners (the small cross in the middle was taken out, Peter 2026-11-30), a blinking red dot and REC. While the signal comes in (the first half
  second) static and lines torn sideways. It fades with Hide dancers; with the Syphon alpha it is opaque.
- **Nobody dances behind the picture** (Peter 2026-11-30: "nudge dancers so they don't dance behind it"): while it
  shows, Mingle::setKeepOut gets its top left corner (a little room added); Mingle's floor then stops short of it on
  the right at each depth (Mingle::rightAt: clearOfCorner, a dancer a box .38 either side of their spot, arms out, from
  the floor to 1.15, moved left until its right edge meets the corner; never narrower than .6 from the left end), and
  every place Mingle bounds x (new spots, walks, spacing, room for floor work) uses it, so the crowd plans, spreads and
  spaces itself in the room left and walks over. (Adjusting the spots after Mingle did not work: clamping piled the
  right-hand dancers into a clump, and squeezing the row compounded every frame, since Mingle plans from where they
  stand.) Picture gone: the whole floor again.
- **Swap the views** (Peter 2026-11-30: "an option to swap the main camera view and the drone pip view"; the Dancers
  card's **Swap drone view**, `beatset droneswap on|off`, session only, off to start): once its picture is fully in
  (a cut) and until it leaves, DancerStage::droneSwap draws its view at the frame's size into its own full-size
  targets (droneFull_, MSAA and depth memoryless where the GPU can; the soap over it by droneSoapFull_, a
  BubblePipeline at that size). encodeDronePicture then copies the finished stage camera frame (with the hearts,
  bubbles and name tags laid over it) to frameCopy_ (mipmapped), copies the drone's view in as the frame and draws the
  copy in the picture; the lyrics and now playing still go on top. The viewfinder marks go with the drone's view
  (Peter 2026-11-30: "the white corners shouldn't be in the pip view when it's the main view... both the white
  corners and the rec dot should be in the main view"): swapped, pip_fs draws them alone over the whole frame at
  twice the picture's size (P.q.w 2), before the picture, and the stage camera's picture has none (P.q.w 1). The dancers' keep-out is off while
  swapped (the picture then covers the drone's view, not theirs). Memory at 1080p: about 25 MB more on the GPU (and 11
  MB for the full-size soap copy); while swapped about one stage pass more.
- Cost at 1920x1080 (offline, five dancers): about .05 ms GPU more than the stage alone (the view is 480 x 270).
- Snapshot sheets of every shot (the frame and the drone's view): `REFORCE_DRONE_VIEWS=dir reforce_render_tests
  -tc="*drone views*" --no-skip` (REFORCE_DRONE_FOG=1: in the low fog; REFORCE_DRONE_FULL=1: full frames too).
- **Options** (Peter 2026-11-30: "an option where the drone follows a dancer that is doing bust a move" and "briefly
  turn to look at someone who sends a heart"; the Dancers card's **Drone follows busts** and **Drone looks at
  hearts**, `beatset dronebust on|off`, `beatset droneheart on|off`, session only, on to start: Peter 2026-11-30). Visualizer::stepDrone
  says who (stage_.bodies[k] is liveDancers_[k]) and Drone::aim(follow, glanceAt) how. Its crowd (Drone::step's
  crowdCount: what it frames, its own shots' subjects) is the dancers alone, never the VIP bouncer (Peter 2026-12-09);
  past them it films only by a follow:
  - **Bottle service** (Peter 2026-12-09: "The drone should focus on the bottle service ladies when they come out"):
    from the moment the servers come out until they head back (WalkOut), it follows the one with the bottle (the
    sparkler server beside her is in the shot), ahead of a bust; then back to its shots.
  - **Follow busts**: a dancer whose bust is on, or due within a bar (Waiting / Room with at most 4 beats to go), is
    followed: the follow shot on them, held past the 4-bar changes (the one it is on keeps it while two bust at
    once), framed for floor work (.4 to the side, 1.25 in front, .75 over their head top and at least 1.75 high, the
    camera on halfway between their hips and head). When the bust ends (or they leave) it picks a new shot at once
    (never the follow again straight away). A follow wins over `droneshot`.
  - **Looks at hearts**: a heart from someone on stage (a guest's ♥, or the panel's ♥ / `danceheart`) turns its
    camera to the heart and them for 3.5 s (Drone::glance, kGlanceSeconds): eased in over .4 s, out over the last .7
    s, the gimbal turning faster meanwhile. It aims under the heart towards the sender's head, as far as keeps the
    heart in the top part of the picture (20 degrees over the middle), and drifts over to a spot in front of the heart
    (.45 to the shot's side, .25 up, 1.45 nearer the audience; three quarters of the way, the shot's goal the rest):
    the hearts come towards the audience, and a turn alone lost them behind it, where its camera never looks. The
    flight and the shot carry on after. Another heart while one runs: it looks at the newest, without dipping back.
    Hearts from the corner (a guest not on stage) are not looked at.
  - **Hearts in its view** (Peter 2026-11-30: "the view it chooses doesn't let you see the hearts", then, about a
    first try with solid 3D hearts, "look weird and different and pink"): in the stage camera's view the hearts are
    soap bubbles laid over the frame (engine/Bubbles, the soap composite), which the drone's view (the stage drawn
    again) never had. Visualizer::stepGuestHearts keeps each heart's place on stage (HeartWorld: both halves' stage
    points averaged, a half's world radius); stepDrone copies the hearts' sim each step and moves every heart in
    the copy to where the drone's camera sees it (render::projectDroneView, the same view and projection as its
    targets; Sim::moveHeart: the halves' layout scaled about the heart's middle, so the shape, the film, the wobble
    and the pop are the frame's own). DancerStage::droneOverlay composites them over its view once the stage is in
    it, before the picture (a BubblePipeline sized to the view, droneSoap_; the heart look as in the frame). They are
    always over the dancers in its view, and the pop's spray is left out (its droplets are in the frame's places).
  - **The bubble machine's bubbles** (Peter 2026-11-30: "it didn't look like it interacted correctly with the drone
    picture"): the same, each bubble on its own (Visualizer::stepBubbleMachine keeps every placed bubble's stage point
    and world radius; stepDroneSoap, after it, moves each in a copy of its sim to where the drone sees it and
    composites them under the hearts). And the picture now goes over everything laid on the stage: the hearts and
    bubbles in front of the dancers and the name tags were composited after the dancer pass, so over the picture;
    with DancerStage::dronePictureLater the Visualizer composites it after them
    (DancerPipeline::encodeDronePicture), the lyrics and now playing still on top.
  - Tested in test_engine_drone.cpp (held past bar lines, on their middle, switching dancers, let go, a dancer gone; a
    glance reaching the dancer and ending, never looking back); test_render_dancers.cpp "the drone glancing at a
    heart" (from each shot, a heart rising and drifting towards the audience: the heart and the sender in its picture,
    the soap heart composited over its view where the projection puts it, the stage camera's view untouched;
    REFORCE_DRONE_VIEWS=dir writes dir/heart_view.png).
- Not yet: the dancers looking up at it or waving (the rig has no head pitch), the room behind the stage camera.

## VIP section (Peter 2026-12-03)

"I want to try out a VIP section. A guest dancer can choose to enter (or exit) VIP. It should be a little section on
the lower left side. There should be a bouncer character who mans the ropes and lets people in and out. The area and
bouncer should appear when VIP is needed and go away when the last person leaves VIP. Take your time and make it cool."

- **The area** (engine/Vip.hpp, vip::area): the floor's front left corner, 1.8 wide at z 0 from the floor's left edge
  (Mingle's: .92 of the visible half width; it follows the camera as a crowd pulls it back), back to z -.45, open to
  the camera and the frame's left edge. Roped off along its right side and its back: brass posts (a weighted base, the
  pole, a ball on top; .42 tall) about .6 apart, velvet ropes sagging between them (a parabola for each rope's length),
  the back rope running on past the frame's edge. The gate is the first .55 of the side rope from the back corner,
  hinged on the corner post and hooked on the next. A neon sign over the back rope (VIP in gold, a pink border, on a
  dark panel hung on two cables) and a red velvet carpet with a gold trim inside the ropes (the floor shader:
  DancerStage::vipX1 / vipZ0 / vipShown into StageU.room.yzw; matte, no reflections at all: Peter 2026-12-03, "carpet
  is not reflective").
- **Not stuck at the ropes** (Peter 2026-12-03: "a guy still seems jammed by himself against the ropes ... it would be
  more natural for people to not just stay stuck up against the ropes, either inside or outside the VIP area"): a
  move carries the body up to about .3 from its spot, and the VIP's spots were planned .2 from the ropes, so a dancer
  there danced into the rope again and again and the wall held them on it. Now the VIP plans its spots kPlanIn .35
  from the ropes (Mingle::Zone::padIn; the frame's left edge, no rope, padEdge .2 as before), the ropes push back
  softly like a neighbor (Visualizer::steerOffRopes, with avoidEachOther: a body within .35 inside or .4 outside is
  steered off at kBodyGain per unit closer), it grows from the third person and gets deeper (above). Measured, the
  share of time a VIP's body is within .25 of a rope over 5 minutes (before -> after): 2 inside 9.7 % -> 0, 4 inside
  10.3 % -> 0, 6 inside 31 % -> 3.6 %, 9 inside 7.3 % -> .5 %; the main floor's never (its spots keep .65 and more).
- **Room for the crowd: the camera pulls back** (Peter 2026-12-03: "When the drone is on and VIP is on, it does seem
  like people can get cramped. Would it help to pull the camera back as though there were more people to give them
  room? Make sure to consider the 32 dancer state too."): the VIP takes a stripe of the main floor the whole way back
  (its width plus the apron, as Mingle keeps the main floor out of it at every depth) and the drone's picture its
  right side (pulled back for a crowd, the camera looks down from so far that the whole floor, back row too, is in
  the bottom quarter of the frame, where the picture is). Mingle::floorShare measures what is left (by area, back to
  front); the camera pulls back as for a crowd of (those on the main floor) / share when that is more than are on
  stage (more than 14: sqrt(14 / crowd), as before), and as far as .5 instead of .6 then (.6 x sqrt(share)). Pulling
  back gives room in stage units: the floor grows, the VIP's stripe doesn't, the picture's share stays. Measured over 3
  minutes with the drone on, main-floor dancers with someone closer than .56 (the soft push): 12 on stage, 4 in the
  VIP (share .35): 73 % -> 46 % (zoom 1 -> .78); 32 on stage, 9 in the VIP: 84 % -> 70 % (zoom .66 -> .5).
- **Fully blocked off** (Peter 2026-12-03: the ropes should "fully block off" the VIP "as visible from the main camera
  (even with 32 dancers) and from the drone", and "the carpet should extend to the edge of the stage as well as the
  ropes"): the back rope runs from the drone's room's left wall (Area::wallX, 1.6 x the visible half width), the side
  rope on from its front post (at the frame's bottom edge) towards the camera to the front of the floor (Area::endZ
  2.45; the floor fades out from 1.2 to 2.5). Its next post is at the first depth where a whole post is below the
  stage camera's frame (Area::hideZ, projected; about 1.5-1.9), so none looms up at the bottom edge, then about .6
  apart. The carpet rolls out to the floor quad's front (2.6) and fades with the floor; it had stopped 1.6 from the
  back rope, and a camera pulled back for a crowd saw plain floor in front of it. The covered tiles don't light the low
  fog over the carpet either (floorlight_fs: Peter, "The floor under the carpet should not illuminate the fog above
  the carpet"; vipCarpet, the floor's and the fog's one test).
- **Coming and going** (vip::Ropes, 1.6 s): the posts pop up one by one with a cartoon overshoot (the corner first,
  then the gate's post and the front one, then out along the back rope), each rope stretches out once both its posts
  are up, the carpet rolls out from the back rope towards the camera, the sign drops in and flickers on. Going: the same
  backwards. Up while anyone is in the area or on their way in or out (waving goodbye inside counts), and while the
  bouncer is on the door.
- **The bouncer** (vip::Bouncer, bouncerSpec, bouncerPose): masculine and large (Peter 2026-12-03: "The bouncer should
  be masculine and large", then "large but within normal dancer bounds"): the big end of each of generateDancer's
  ranges for a masculine character (build 1.25, shoulders 1.15, limbs 1.3, 1.12 tall, torso 1.1, belly .3, head .95,
  the smallest usual), so as big as the biggest dancers, not bigger. Bald or a buzz cut and always a beard (stubble, goatee, short or full), thick
  brows, a small stern mouth, no blush; in a black suit with a velvet red tie and aviators with brass frames,
  with security gear (Look::earpiece, Look::badge; Peter: "You can add new appearance options for the bouncer if you
  want"; rig parts, not scene keys, so guests' dancers and the page are unchanged): an earpiece in his right ear, its
  pale coiled cord dropping behind the jaw into his collar (from the head frame to the chest's, so it follows his
  head), and a brass oval badge with a dark enamel middle on the left of his chest. A
  DancerRun of his own (not in liveDancers_, no name tag, not in the panel's list; his body after the dancers' in
  stage_.bodies), posed by the stage (DanceDirection::pose: the pose at a beat instead of dancing, blended in and
  humanised like any source): planted wide, arms crossed, a nod every other beat, a slow look round the room. He pops
  in when the area is first wanted and, once the last one is out and the rope hooked, waves goodbye and goes (at once
  when nobody is left on stage, after Clear). His gate: **Guard** (in front of it, arms crossed) -> **Grab** (walks to
  the gate's post, his right hand out, takes the rope's end) -> **Swing** (walks round behind the hinge carrying the
  end: the rope swings open in his hand; DancerRun's hands as built, placed: BodyOut::handsWorld) -> **Open** (holds
  it; the other arm waves people through while someone passes) -> **Return** (1.2 s after nobody needs it: back to the
  post) -> **Hook** (hooks it on, back to Guard). Wanted again while closing: open again.
- **The way in and out** (Visualizer::stepVipWays, vipWaySpot; by DancerRun::seed): main floor -> walking to the rope
  (a queue to the right of the gate, clear of his swing) -> going through (once he holds it open; one at a time, in
  the order they asked, both ways) -> inside -> waiting at the rope inside -> going out -> main floor. A dancer arriving
  already wanting in pops in inside. The bouncer opens up when the first in the queue is nearly there (they see him do
  it) and holds it while anyone else is on their way. Each section mingles on its own (two engine::Mingle, each with
  a Mingle::Zone: inside, the area less .2 from the ropes and the floor's edge; the main floor, everything right of the
  side rope plus a .55 apron for the bouncer and the queue, and behind the hinge where he holds the rope open); a pair
  or group never spans the ropes. After keepApart a backstop (Visualizer::confineVip) eases anyone onto their side of
  the ropes: put back at once (their spot kPadIn .2 / kPadOut .3 from the ropes, and their body, where a move has
  carried it, kBodyPadIn .14 / kBodyPadOut .2; Peter 2026-12-03: someone in the VIP was pushed against and through
  the ropes by another one in it: a neighbor going down to the floor clears room round them, and keepApart's push,
  .8 cm a pass, outran the backstop's 1.5 units/s at 60 fps and more); only someone well over (more than .15: where
  the area comes up) walks out at 1.5 units/s. The panel's dancer list says "VIP, ..." for those inside and "heading to the VIP",
  "waiting at the VIP rope", "going into the VIP", "leaving the VIP" on the way.
- **A crowd** (Peter 2026-12-03, "What happens when too many dancers go in the VIP area?", then "Build all 3"):
  - *It grows*: 1.8 wide for up to 2 people (vip::kRoomy; was 4), then about .26 wider for each one more up to 9
    (kCapacity, 3.6 wide: vip::widthFor), and deeper with it (the back rope from z -.45 back to -.9; was -.65: a crowd
    stood in a strip and was pressed into the ropes), counting those inside, on
    their way through and those at the rope who fit. It eases out (and back in once they leave) at .45 units/s; new
    back posts pop up as the corner passes them (Ropes::postGrow) and the rope runs on to them once they are up.
  - *Full*: with 9 in, the bouncer keeps the rope closed and, while anyone stands at it, holds his left hand up, palm
    out (bouncerPose's `stop`; the panel says "the VIP is full"). At most 3 (kLine) wait at the rope, the first at it
    and the rest behind, a little to the right and nearer the camera; anyone else who wants in dances on the main floor
    (VipPhase::Waitlist, "waiting for the VIP" in the panel) and joins the line, in the order they asked, as it moves
    up. A dancer doing floor work drops back in the line (they hold their spot) so they never block the head of it.
  - *A faster gate*: the next one goes through about a second (1.1 s) after the last, without the gate closing in
    between; out goes before in (it makes room), never both ways at once. Only the first waiting to come out walks to
    the rope inside (the rest dance on); if one can't quite get to their spot for 10 s, within 1 of it counts.
  - Kept clear: the main floor's zone widens its apron while a line waits; the planned spots of everyone else keep .6
    from the line, the people going through and the bouncer; anyone in the way is nudged aside (2 units/s, kept
    kMinApart + .04 from them); and nobody starts floor work near the rope (DanceDirection::floorRoom -1 within 1.6 of
    the spot at the rope or 1 of the gate).
  - The guest page shows where they stand (reforce sends it with each poll as `&vip=`, docs/guests.md): "The VIP is
    full right now: you're next in line" (or their number), at the rope, or in.
- Who wants in: a stream guest's `vip` in the social settings (docs/guests.md; the page's "Go VIP" button), or the
  panel's VIP button on each dancer (`beatset dancevip ID|NAME|#N=on|off|auto`), which wins until the guest changes
  their own choice (turning it off counts even when that takes them out of the service's social list).
- Fixed on the way: BodyOut::hands are the wrists in character space (before placement); the bubbles popped by a
  dancer's hand compared them with stage points, so only heads and feet popped them. They use handsWorld now.
- Tested in test_engine_vip.cpp (the area and confine on both sides; Mingle with each zone keeps its spots on its side;
  the bouncer's gate from guard to open and back, and open again when wanted while closing; the ropes up and gone, the
  pose finite) and in offline renders (two dancers in one after the other and out again; the gate, the carpet rolling
  out, the bouncer waving goodbye; 13 dancers all wanting in: 9 let in a second apart, the line and the stop hand,
  everyone out again and the bouncer gone) and with the local guest stack (the page's VIP in and out, leaving the floor
  clears it; a guest waiting while it is full sees "you're next in line", then gets in when someone comes out).
  Also test_engine_vip.cpp's crowd cases: widthFor, the area wider and deeper, the line's apron, the posts growing in,
  the stop hand.

## Feet sliding, and where the VIPs stand: measured (Peter 2026-12-03)

"I want you to measure how much dancers feet slide on the floor, especially when VIP is enabled, but generally across
various scenarios. I also think that when people are in VIP, they seem to sometimes clump towards the entrance and not
use the full VIP space naturally."

Measured in the app itself (VIP, bouncer, both Mingles, the drone): `--dancer-probe PATH` (test hook) writes every
dancer's spot, body, ankles (BodyOut::feet) and VIP phase each step; tools/dancer_probe/run.py runs 10 scenarios x 2
seeds x 5 min offline (`--background --no-settings --deterministic`, 60 fps, a generated 124 BPM track with a
breakdown and drop every 64 bars, the styles in turn, `beatset dancevip #N=on` at 3 s, churn: someone in every 15 s
and the earliest out); tools/dancer_probe/feet.py reads them. A foot is planted while its ankle is within 8 mm of its
resting height in two frames running (not popping in or out, not floor work); slide = its travel over the floor then,
split exactly into the spot, the stage's turn and the move (the foot in the dancer's own frame).

- **Feet** (cm/s while planted; pops: > 2 cm in a frame):

  | | main floor, in place | walking | VIP, in place | VIP, walking | to / through the gate | bouncer |
  |---|---|---|---|---|---|---|
  | 5-32 dancers, no VIP | 13-17 (8-26 pops/min) | 5.4-6.7 | | | | |
  | VIP 2-12 inside, churn, 32 + drone | 14-18 | 5.1-7.0 | 11-20 (3-32 pops/min) | 4.4-6.3 | 8-15 | 0.4-2.1 |

  The VIP doesn't make it worse: in place the move itself is ~15 cm/s of it everywhere (spot 1.3-2.2, stage turn
  1.3-1.8). The engine harness agrees (test_engine_floorslide.cpp, 9 dancers, 200 s, standing feet in place: 18.6
  cm/s, the move alone as retargeted 17.6, runtime layers 1.3 (pose) + .6 (root); feet the move itself holds: 4.1). The AIST++ source
  measured the same way (ankle within .024 legs, all genres but break, 4500 planted s): 8.0 cm/s in our units (pop 4.3,
  lock 5.8, stomp 6.8, disco 8.9, LA hip-hop 9.1, house 12.3, party hip-hop 13.6, ballet jazz 20.3): about half is in
  the data (tracking, real pivots and glides), half comes from the import (candidates: the loop seam's drift taken
  out linearly over the clip, travel past .75 legs eased away "the feet glide a little", feet across remapped to our
  stance while the body's travel is only / leg). Worst move families in place: ballet jazz routines 43 cm/s, house
  routines 26, break basics 25 (41 pops/min), party hip-hop 24.
- **Pops**: most 2-8 cm ones are the moves (dancing, not walking). The big ones (13-28 cm in one frame) are stepFeet's
  "lost track" reset: a footstep foot more than .5 from where the dance wants it is put back at once, shown at
  `walk_` of it while walking eases in or out (ballet jazz's and toprock's wide legs). confineVip's put-back-at-once
  jumps the spot too: 4-21 times in 5 minutes, most with a full VIP.
- **The VIP space**: settled VIPs (30 s+ inside) don't clump at the gate: within .8 of it about as an even spread over
  the planned area would be (2 inside 36 % / 35 %; 4-12 inside 6-15 % / 10-23 %). Newcomers do: in their first 10 s 66-80 % within .8 (median .45-.5 from it):
  Mingle's new agent dances "a moment where they popped in" (0.5-3 bars), and a Solo or Show after keeps the spot. With
  churn that is 18 % of VIP time, and the one waiting to go out stands there too: bodies inside the ropes within .8 of
  the gate 24-29 % (even ~20 %), 2+ there in 15-26 % of frames. The depth is used evenly over where spots are planned
  (the spots' median distance from the back rope is what an even spread gives); the strip by the back rope stays
  empty because spots keep kPlanIn from the ropes ("Not stuck at the ropes"). Tried (Peter picked it): planning .25
  from the back rope and .1 further forward: the spots' depth didn't change (p5 / p25 / p50 from the back rope .30 /
  .46 / .75 -> .28 / .43 / .73), bodies within .25 of the back rope 1.7 -> 2.5 %; left out.

### Planted feet held, newcomers walk off from the gate, lost feet step back (Peter 2026-12-03: "2, 3, 5", then 1)

- **Standing moves' planted feet** (5): build_moves.py writes `pinFootL` / `pinFootR` for every standing move
  (retarget.pins, as the floor moves': the source's foot within .03 legs of the floor and moving under .12 legs a
  beat; appended after the pose channels, which rebuild byte-identical; 543 moves, 11.0 -> 11.5 MB; each foot planted
  37 % of the time). The loader reads them for standing clips; DancerRun::pinContacts holds standing feet too (not
  while walking: by 1 - walk_; FloorFixes::feet), and a standing foot lets go over kFootRelease .3 s whatever the
  reason (the source's weight falls in a 16th of a beat with the foot still down, or it is given up past 12 cm): at
  once, what the hold kept back caught up in a frame (first try: pops over 4 cm 1.3 -> 4.3 a minute, over 8 cm 0 ->
  1). Measured (the 20 runs above, before -> after): dancing in place, main floor 16.1 -> 10.5 cm/s, in the VIP 15.9
  -> 11.6; planted time sliding visibly (> 5 cm/s) 55 -> 36 %; pops (> 2 cm a frame) in place 18.4 -> 15.5 a minute
  on the main floor, 17.1 -> 17.6 in the VIP; walking, the gate, the bouncer as before; floor work unchanged
  (test_engine_floorslide, 9 dancers: floor contacts 14.21 cm a beat before and after). What is left is mostly the
  source's own (8 cm/s measured the same way) and feet that move in the source.
- **Through the gate, on to a free spot** (2): Mingle with a zone (the VIP's, or the main floor's while the VIP is
  up): someone who joins already standing (through the gate, either way) picks a free spot and walks there at once
  (Act::Wander) instead of dancing "a moment where they popped in". In their first 10 s inside, within .8 of the gate:
  27-80 % -> 9-54 % of the time (with 4 or more inside 9-37 %; with 2 the area is small and the gate is near
  everything); bodies inside the ropes within .8 of the gate about an even spread's share (churn 24-25 % / 20 %).
- **A lost foot steps back** (1, Peter: "Yes, fix it"): stepFeet's "lost track" (a footstep foot more than .5 from
  where the dance wants it) put the foot back under the body at once, shown at walk_ of the way while walking eased in
  or out: up to 40-51 cm in a frame. It takes an ordinary step (0.4 beats) back now. Measured (10 and 32 dancers, 2
  seeds each, every foot frame while walking eases in or out): over 15 cm in a frame 74 -> 5, over 8 cm 275 -> 233,
  the biggest 40-51 -> 11-20 cm; sliding unchanged. (A quick 0.2-beat step was tried: over 8 cm 348.)
- Not done (Peter 2026-12-03): confineVip's put-back stays at once (eased, a push got people through the ropes).
- Tests: test_engine_danceclips.cpp (standing moves' foot pins: only the feet, 20-60 % planted, planted feet down),
  test_engine_vip.cpp (someone through the gate gets a spot away from it).

### Planted feet: what the hold costs the move, and a better way (measured; undecided, Peter 2026-12-03)

"I'd like you to take a deeper look at all of this. The interplay between feet locked and respecting the move. Is
there a better approach?", then "I'm not sure yet. Measure more. Reconsider how it's all done", then "Explain
everything for later". Nothing below is committed as the default: it is a prototype behind environment variables
(below), for Peter to look at and decide.

**How it was measured.** Three levels, all standing feet only (not floor work, not walking):

- *The source* (tools/dancer_probe/source_feet.py, run with tools/aist_import/.venv/bin/python): 150 AIST++ clips (not
  break), the ankle keypoints plus a toe point from the SMPL fit's ankle rotation (`motions/*.pkl`; offset (±.03, -.06,
  .12) m x smpl_scaling, checked: toes point along the body's forward, median dot .97). Speeds as net motion over
  0.2 s (jitter cancels).
- *The moves as played* (test_engine_floorslide.cpp "feet: measure the standing clips' own foot slide"): every
  standing clip through clipPose alone, own tempo and 124 BPM, a 3 x 3 build x legs grid, 12 generated characters.
- *The engine, paired* (test_engine_floorslide.cpp "feet: measure what the hold costs the move"): 10 dancers x 3 seeds
  x 180 s, fixed spots or Mingle (FEET_MINGLE=1), stepped twice in lockstep, held (A) and not held (B; never out of
  lockstep: pins don't feed back into choreography). Slide is measured on the ankles as drawn (BodyOut::feet, the leg's
  IK), plus the toe / heel (0.11 / 0.05 from the ankle along the foot's heading), the foot's turning, pops on the
  floor, the held foot's distance from the move's own (relative to the pelvis: the leg's shape), catch-up steps and
  pivots. FEET_DUMP=PATH writes B's (the move's own) and A's feet each frame for offline analysis:
  tools/dancer_probe/holds.py replays hold strategies on the move's own feet and scores them alike (checked against
  the engine: today's hold simulated 5.84 cm/s vs 6.09 in the engine, the leg's distance from the move 1.48 = 1.48),
  plants.py (how moves plant and lift), turning.py (what turns a planted foot), leftover.py (what is left). The dumps
  are ~90 MB each: regenerate, never commit.

**What the source is like.**

- Even "planted, flat" feet in AIST++ drift ~5 cm/s at the ankle (toe 7.6, the foot turning ~33 deg/s), measured as
  net motion: not jitter, the capture and fit. So there is no cleaner contact model to take from the source: no toes
  or heels in the keypoints (COCO-17), and the SMPL foot rotation is fit to 17 keypoints without toes (barely
  constrained by the data). The feet have to be held by us.
- The importer's plant rule (retarget.pins: within .03 legs of the floor, moving under .12 legs a beat to start, .3 to
  stay) is lenient, and its weights are soft (eased over a 16th of a beat): 70 % of plants never average .9.
- The foot's heading isn't recorded at all: footYaw is guessed from the knee's bend direction. On planted source feet
  the guess turns about as fast as the real foot (34 vs 36 deg/s) but is ~14 deg off it on average.

**What the moves do with their feet** (the move's own feet in the engine, fixed spots / Mingle):

- Plants are short: median 0.28 s (p90 1.3 s). 82 % end with the foot lifting (median .07 s later); swings median
  0.5 s, 78 % lift over 2 cm. So almost every plant gives a chance to pay a debt in the air.
- A planted foot drifts by the plant's end: median 2 cm, p90 8-11 cm. Clips alone: over 12 cm only 1-2 % of planted
  time; in the engine crossfades between routines are 7 % of planted time but move a planted foot 30-33 cm/s (10-13
  outside): 60 % of today's give-ups start within .6 beats of a crossfade.
- Where a planted foot's slide comes from in the pipeline (clips alone, pinned frames): source 4.4 cm/s, our stance
  remap +1.6 (acrossTo scales the foot's offset by footHalf where the source had hipHalf: 1.9x, so a body swaying over
  a planted foot slides it ~85 % of the sway), loop making +.8, tempo and proportions +1-2. In the app Mingle's spot
  moves and turns add ~1 each.
- Planted feet turn ~55-69 deg/s (frame to frame), from the body's heading (~32: footYaw is relative to the body, so
  a body turning over a planted foot turns the foot) and the knee guess (~40; they overlap). That sweeps the toe and
  heel 18-22 cm/s: more than the ankle slides, and nothing held it.
- Left over under any good hold: the moves' own fast footwork. Of low feet the source doesn't call planted, 81 % move
  over 10 cm/s (house and pop routines most), only ~1 cm/s of the slide is slow enough to be a missed contact.
  Procedural moves ("wave" ...) have no plant weights at all: never held.

**What today's hold costs** (the committed one: the leg takes it). The held foot is close to the move's: median 0.3
cm, mean 1.5, p95 6.3, the pelvis untouched; the drawn ankle reaches its target (gap .09 cm). While it holds the foot
slides 0.7 cm/s. What is left (5.7 cm/s, fixed spots) is where it lets go on the floor: given up past 12 cm 27 %,
the release skate (26 cm/s for 0.3 s) 17 %, partial source weights 15 %, the move's own unplanted footwork 32 %.

**Approaches compared** (engine, drawn feet, Mingle, 3 seeds; the test's own report):

| | ankle slide cm/s | toe / heel | turning deg/s | pops on the floor | held foot from the move's: mean / p95 cm | extra |
|---|---|---|---|---|---|---|
| not held | 12.6 | 21.8 | 68 | 335 | | |
| today (the leg takes it) | 7.5 | 18.4 | 69 | 291 | 1.1 / 6.0 | |
| the body takes it (feetMode 1) | | | | | 0.8 / 4.2 (fixed spots) | the pelvis 7.7 cm off the move, at the 15 cm cap |
| paid in the air, steps at 8 cm | 3.2 | 15.0 | 68 | 126 | 1.4 / 6.3 | a step every 2.4 s a dancer |
| ... and the heading held, pivots | 4.3 | 7.7 | 27 | 141 | 1.4 / 6.4 | + a pivot every 4 s |
| ... never stepping | 5.9 | 9.9 | 33 | 190 | 2.9 / 14 (max 63) | |

In the app (tools/dancer_probe/run.py, all 20 runs; "paid in the air", no heading): main floor in place 10.4 -> 5.4
cm/s (visibly sliding 40 -> 21 %, pops 15.5 -> 8.7 a minute), VIP in place 11.3 -> 6.7 (42 -> 25 %, 17.3 -> 11.5);
walking, the gate and the bouncer about the same.

- *The body takes it*: rejected. The drift has a direction, so the pelvis walks off to the cap; paying it back is a
  slide again.
- *Never stepping*: rejected: legs up to 63 cm from the move.
- *Paid in the air* (feetMode 2): a planted foot is held fully once the source's weight passes ~.3 (FEET_SHARP), held
  after the source lets go until the move's foot is off the floor (8 mm, FEET_DOWN) and let go as it rises over 3 cm
  (at most 0.5 s: a foot the move drags), and past FEET_STEP (8 cm) from the move's foot it takes a step there (0.25
  s, 4 cm up) instead of sliding. Clear win, no taste call.
- *Looking ahead* (simulated only, holds.py `ahead`): the moves are recorded, so the runtime can know whether the move
  lifts this foot soon; step only if the plant goes on another 0.5 s (or the foot is 15 cm off). Halves the steps (Mingle
  about one every 7 s a dancer instead of 3.5) with the legs as close (p95 6.5). Not built: needs the source weight a
  little ahead (the choreographer's pose or just the pin channels at beat + 0.5).
- *The heading held* (FEET_YAW): the planted foot keeps its heading on the floor; twisted more than .6 rad (35 deg)
  from the move's, it pivots on the ball (.09 ahead of the ankle, 0.2 s; the ankle swings round it). Toe sweep 15 ->
  7.7 cm/s, turning 68 -> 27 deg/s, but the pivots move the ankle (+1 cm/s) and come every ~4 s. No ground truth
  (real dancers do turn on planted feet; our heading is a guess anyway): Peter's call by eye.
- *Cleaning the moves at import* (plants exactly still, the offsets spread across the swings; non-causal): two thirds
  of the catch-up steps come from drift inside a routine, so it would cut steps further; less needed with looking
  ahead. An oracle doing it at runtime (holds.py) gives no fewer pops than paid in the air.

**Recommendation** (not decided): paid in the air with steps, plus looking ahead and the steps on the 8th note; the
heading hold only if it looks better to Peter. Then perhaps a contact rule for the procedural moves (low and slow).

**The prototype in the working tree** (uncommitted when written; all off unless set; the installed app has none of it):
FloorFixes::feetMode (FEET_MODE: 0 today, 1 the body takes it, 2 paid in the air), FEET_STEP, FEET_SHARP, FEET_DOWN,
FEET_YAW, read with getenv in src/engine/Dancers.hpp / Dancers.cpp pinContacts (Pin::letT, stepT, yaw, pivT;
DancerRun::fixSteps / fixPivots / footHeld / footGaveUp / footLettingGo for the tests). To look at it:
`open -n -a build/reforce.app --env FEET_MODE=2 --env FEET_STEP=0.08 --env FEET_SHARP=1 --env FEET_DOWN=0.008`
(add `--env FEET_YAW=1` for the heading). The real version would replace the getenv switches with plain code.

## Bottle service (Peter 2026-12-09)

"I'm thinking it's something that guests can request once they're in VIP. It will be a bottle brought out by special
feminine dancers, another carrying some sort of sparkler or fancy thing like they do. Maybe set down on a table off to
the side in the VIP area? Maybe they can choose the type of alcohol and it changes the bottle? Vodka, tequila, scotch?"

- **Asking** (engine/BottleService.hpp): a guest inside the VIP orders on the guest page (request kind `bottle:SPIRIT`,
  docs/guests.md), or the Dancers card's **Bottle…** on a dancer in the VIP (`beatset dancebottle WHO=SPIRIT`). Anyone
  not inside (in the line, on the way, on the main floor) is turned away (logged). One service at a time; up to
  kOrderQueue 3 more wait their turn, more are dropped.
- **The bottles** (bottleParts, the dancers' rounded parts; nothing downloaded): the body is one part colored the
  liquid below its `split` and empty glass above it, shiny (it takes the visuals like the brass). **Vodka**: tall and
  slim, frosted clear glass, a royal blue label with a silver band, a long neck, a silver cap. **Tequila**: squat and
  round-shouldered, golden amber, a cream label with an agave green band, a cork stopper. **Scotch**: a flat-sided
  decanter (scaleZ .6) in dark smoky glass, deep amber, a black label trimmed in gold, a round crystal stopper. Drawn
  at kBottleScale 1.4 (about a head's size: these dancers' heads are big, a true-to-life bottle didn't read on stream).
- **The table** (tablePlace, tableParts): a high cocktail table (top at .5, black glossy top on a brass rim and
  pedestal, a weighted base like the posts') in the VIP's back left corner, .3 in front of the back rope: the strip
  where nobody's spot is planned (kPlanIn), so it takes no room from the VIPs; Mingle's planned spots keep .6 from it
  (the `held` points, as the line and the bouncer). It pops up with the first order and sinks away once its last bottle
  is gone. Up to kTableBottles 3 bottles; a fourth takes the oldest one's place (it shrinks away first).
- **The servers** (serverSpec, serverPose): two generated feminine characters (generateDancer's seed walked on until
  feminine; new ones each order) in little black cocktail dresses (matte near-black; Peter 2026-12-09, at first gold
  sequins), black heels, lashes and red lipstick, no hats or glasses. DancerRuns of their own like the bouncer (not
  in liveDancers_, no name tags; bodies after his), posed by the stage: the left hand on the hip (the sparkler
  server's up with the right, mirrored: ServerArm::both, a sparkler in each hand), a small sway on the beat, a smile,
  the right arm blended between rest, up high beside the head (the bottle; the sparkler), reaching forward and down to
  the table top, and an open hand out to the side, palm up. They are in the crowd (avoidEachOther / keepApart) but
  not confined to the ropes: they come in from off the frame's left edge, where the VIP is open (no gate, no bouncer).
- **The order of things** (BottleService::step; named constants): **WalkIn** along a lane in front of the table (clear
  of it) then to their spots, the bottle up and the sparkler lit (at most kWalkMaxSeconds 9, then on anyway);
  **Present** kPresentSeconds 4 (the bottle held high, angled towards the table; the sparkler behind her to the right
  and held up over her, so neither hides the other from the stage camera); **SetDown** kSetDownSeconds 1.4 (she turns
  to the table and reaches down; the bottle moves from her hand onto its spot over the second half); **Burnout**
  kSparklerAfter 2.5 s still burning over it, then kSparklerOut 1.5 s sputtering out (dropping out now and then), her
  open hand towards the bottle; **WalkOut** back to the lane and off the edge, the sparkler a moment after the bottle
  (removed once off the frame; one held up in sight shrinks away). The bottle stays on the table kBottleStaySeconds 300
  (5 minutes, a song or two), then shrinks away (kBottleGone .5 s).
- **The sparklers** (Sparkler, sparklerParts): one in each of her hands, held up (Peter 2026-12-09: "both hands
  aloft each with a sparkler"; each with a fountain of its own, seeded apart). Each a wire stick burning down as it goes, its end
  glowing; a fountain of fine sparks (560 a second, a .62 rad cone up, about 40 cm, life .35-.8 s, gravity and drag; Peter 2026-12-09: a little bigger, from 420, 30 cm) drawn
  as the cold sparks' streaks, white hot cooling to gold, a hot dot at the tip and one warm light (a short reach) on
  the dancers and floor near it.
- **The VIP closing** (its last guest out, Clear): the bouncer waving goodbye calls it off: the servers walk off with
  whatever they carry, waiting orders are dropped, the bottles go with the table.
- Tested in test_engine_bottles.cpp (request kinds and spirits; each bottle's height, width, flat sides, glass and
  liquid; the table inside the area's back left strip; the whole sequence with its timings, nobody through the table,
  the bottle on the table for its time then gone with the table; orders in turn and a full table; the VIP closing; a
  walk that never arrives; the sparkler's fountain; the servers' looks and poses within reach) and in offline renders
  (two VIPs ordering tequila then scotch: walk in, present, set down, burn out, walk off, the second served after).
- Open (Peter): the durations (5 minutes on the table, 4 s presenting), the
  sparkler's size; a champagne bucket or glasses on the table; the guest's dancer turning to watch.

## Children, families and shoulder rides (Peter 2026-12-17)

Peter: "a way for guest dancers to add multiple family members from one login ... I'd like to explore child sized
dancers as part of this", then "let them choose the child's age as a proxy for size".

- **Age** (`Age`, years 1..16; Look::age): the dancer is built in character units like everyone, so every move fits,
  and drawn smaller (Skeleton::size): the top of the head lands where a child that age would stand next to a
  grown-up (children's average heights, the boys' and girls' 50th percentiles, childHeight; a grown-up 170 cm). On top
  of the look's own proportions (proportionsOf) a child gets a bigger head (the cartoon head is big already, so up to
  1.45x for a toddler rather than a real child's 1.7x), shorter legs (-14 %) and arms (-8 %), narrower shoulders, a
  toddler's round middle, and a livelier personality: bigger hips, head and legs in every move, little ones looser
  on the beat. Steps, hops and the entrance pop scale with the size; name tags sit on the child's head.
  `scale()` stays the entrance pop alone; `size()` is the body's size.
- **Families** (docs/guests.md "Families"): `Family=` in a guest's dancer. Each member follows the family's anchor (as a
  guest's own `with`; a pick of their own comes first). Round a group of 3 or more the smaller dancers get the
  horseshoe's front places (its ends, nearest the audience): Mingle's layout puts the smallest there and keeps the
  others in their order. Bring on (Past guests) brings the family.
- **Shoulder ride** (Peter 2026-12-17: "a shoulder ride rather than riding on the head, and they should get up and
  down more naturally"): the cartoon grown-up's head is wider than their shoulders (head radius .18, shoulders .15 to
  a side) and a small child's legs (about .17 on the stage) can't reach round it, so the child sits on the shoulders
  just behind the head, the pelvis up by the back of it (rideSeat: .95 R behind, .55 R up), legs out to the sides,
  head, arms (a V, waving in turn) and chest up over the grown-up's head (perchPose); the grown-up holds the child's
  legs either side of the head and bounces on the beat (carryPose). From the front the legs are mostly hidden by the
  head. The grown-up's name tag fades while the child is up (it would sit on them).
  Getting up and down (beats): the child walks round behind the grown-up (who waits where they are, on their feet:
  a floor move or bust finishes first; given up after 10 s), up on their toes, arms up; the grown-up crouches (1),
  the child climbs on from close behind (1), the grown-up stands up with them (1.5); 8 bars up there; then the
  grown-up crouches (1), the child slides off behind (1), the grown-up stands (1). From the crouch on the child is
  out of the crowd's steering (keepApart, avoidEachOther), their feet not planted or stepped while up.
  A drop starts one per family on stage (a child 1-8, the youngest, and a grown-up of theirs within 1.5, the one who
  signed up first; at most every 2 minutes per family); `beatset danceride WHO|any` starts one by hand (for any
  child, on the nearest grown-up of their family or else the nearest grown-up). The first version (the child on top
  of the head) is in git history.
- Tests: "children (Age) are smaller...", "a family dances together, the children at the front", "a shoulder ride".
  Renders: `--dancer-test pop#4,pop#4+2,pop#4+7` (STYLE+AGE: a child), `--command 4=beatset:danceride:any`.
- Open (Peter): the head and leg factors; whether 8 bars and every 2 minutes per family are right for rides; kid
  outfits (overalls, tutu, dinosaur hoodie); holding hands walking on and off.

## Toon style (2026-12-18 to 12-19, removed)

A tenth dance style of hand-made cartoon moves after a 1960s TV cartoon's dance scene, with props (guitar, upright
bass, toy piano, blanket, dust) as pose floats, and later an eleven-kid costumed "toon gang". Removed 2026-12-19
(Peter: "completely forget about the use of toon dance moves for the 3D dancers, remove all that"): the cutouts
below (Flat toons) took its place. The hair sim's repeated collision pass it led to (a pigtail wedged between head
and shoulder) stays. In git history: 2522d07, 0a4da34, 001044e.

## Flat toon dancers (Peter 2026-12-19, a prototype)

"Try an alternative toon dance approach. Carefully mask out the characters from the actual source video so I can try
them out directly as dancers. We might keep them 2D or then look for something that goes 2D to 3D... but I think the
flat cartoon look always facing the camera might be neat." A second path beside the 3D toon style (that one is
untouched): the cartoon's own drawings, cut out, standing on the dance floor as flat cards.

- **Cutouts (local only, never in the repo)**: `tools/toon_cutouts` (README there) cuts each performer out of the
  sharp upload's wide, still shot (frames 580-794: the camera holds within a pixel, so no registration is needed) with
  SAM 2.1 video propagation, pixels two performers claim going to the stronger claim, the edge snapped to the ink line
  against a background plate, occluded frames swapped for the same drawing from another cycle (cel animation reuses
  its drawings exactly), levels stretched (the upload's white sits at about 155). Each loop's period is measured, not
  assumed, and rotated so frame 0 falls on a downbeat of the source's music (160.9 BPM, first beat at frame 4.4).
  Output in `~/reforce/toon_ref/cutouts/NAME/`: an atlas of the loop's distinct drawings, `NAME.json`
  (engine/ToonFlats.hpp documents it), the frames and a contact sheet.
- **What the loops turned out to be**: not all one bar. In this upload most kids repeat every 18-20 frames (about two
  beats; 20 frames is 2.2 beats, so not every loop was timed to the music), the dog strums every 8 frames (a beat), and
  his stood-guitar dance repeats every 22. Each clip says its frames and its beats (rounded to 1, 2, 4 or 8), and
  reforce stretches it to that many beats.
- **In reforce** (engine/ToonFlats, app/VisualizerToonFlats, render/DancerPipeline's flat pass): `beatset toonflats
  on` (the Toons card's **All toons**; its folded **Each toon** has a toggle per cutout, `beatset toonflat NAME | -NAME`,
  Peter 2026-12-19: "bring them all on, plus a collapsed set of controls that toggles each one") brings the gang out, each where it stood in the scene (x across the frame,
  depth from the back row to the front: the bass player back left, the piano front left, the dog front middle ...),
  popping in back row first; `toonflats NAME,NAME` some by name (an extra loop, `"gang": false`, only so:
  `dogstand`); `off`. `toonflatsize` (0.3-3, the size), `toonflatlight` (0-1, how much the visuals tint them; 0.3).
  The loop frame is `floor(frac(beats / clip.beats) * frames)` on the bar clock (frame 0 on every downbeat; no clock:
  110 BPM). The cards stand upright on their feet, turned round the vertical to face the eye; alpha to coverage
  (4x MSAA) writes depth, so they and the 3D dancers hide each other properly; a blob shadow each, and the floor
  reflection (mirrored card). Sizes as drawn, one px-to-stage scale: a standing kid is 1 stage unit, as a 3D dancer.
  They need no 3D dancers: the floor comes up with them. Not in the drone's view. Session only, off by default;
  the cutouts folder is `reforce.Dancer.ToonFlatsDir` (default `~/reforce/toon_ref/cutouts`): missing or empty, the
  command reports nothing there and nothing changes.
- **Tests**: tests/test_engine_toonflats.cpp: the json parses (bad ones say why), the bar lock (frame 0 on every
  downbeat at 120, 128 and 161 BPM at 30 fps, one wrap a bar, never skipping more than a beat's share; two-bar and
  two-beat clips), the scene placement (back left / front left / front middle, on the floor and inside the frame), the
  gang (staggered pops back to front, feet at y 0, shadows, an extra loop only by name, off), the pop.
- **2D or 3D**: see "Flat toon dancers: 2D to 3D?" below.

### Flat toon dancers: 2D to 3D? (an opinion, nothing built)

- **Flat, facing the camera (built)**: the drawings as drawn, ink line and all; cheap (one card each); reads on any
  visuals. Its limits: the camera never sees them from the side (the cards turn to face it; on the drone's orbit they
  would spin, so they are left out of its view), and the visuals only tint them (no shading).
- **Relief from the silhouette (cheap, the one worth trying)**: a normal map made from each drawing's mask (the
  distance to its edge inflated into a pillow, Teddy / "Ink-and-Ray" style), used only for lighting: the visuals and
  the rig's beams would light the cards with a soft rim and shading. A shader change and one more texture per atlas;
  consistent from drawing to drawing because it comes from the mask. Risk: the drawings stop looking printed.
- **A thin extrusion (cheap)**: the card given an edge (a cardboard cutout): it would hold up in the drone's view and
  the close-up camera, a deliberate paper-doll look rather than a fake 3D.
- **Monocular depth (Depth Anything and the like) as relief**: flat cel colors give it nothing to work with; depth
  flickers from drawing to drawing (each is estimated on its own). Not worth it.
- **Image-to-3D per drawing (TripoSR, Hunyuan3D, ...)**: a mesh per drawing that won't agree with the next one; the
  1965 drawings cheat the anatomy view to view. (A 3D toon style was tried and removed: see above.)
- **Recommendation**: stay flat (Peter's lean); if they look too pasted on, try the silhouette normals for light only.

### Flat toons on the floor (Peter 2026-12-19)

- **They bring the floor**: with toons out, the floor's effects work as with dancers (`stageUp` counts them: confetti,
  balloons, the winter things, snow, fog...), and they go with the floor when the last dancer and toon have gone.
- **Dancers walk round them** ("3D dancers should stay on and avoid walking through the toons"): `steerAround` (with
  avoidEachOther: heading into one, a dancer steers round it, keeping right) and `pushOutOf` (after keepApart: a
  spot inside one walks out at most 1.5 units/s, so a toon popping up on someone moves them off without a jump). The
  things are all of `winterKeeps_`: the toons, and the tree, the snowman and the presents too. Tested: walking
  straight at a toon passes .55 from its middle (its keep .3) and gets where it was going.
- **Each toon's room is its drawing** (Peter: "make sure they each carve out the right amount of space so that the
  3D dancers won't intersect them"): the first keep, a circle a third of the card wide, missed most of every drawing
  (the toons reach .4 to .9 either side of their feet; the piano 1.65 across, the bass with its dust 1.45, the dog's
  guitar .7 to one side). Now `toonflat::measureSolid` reads each atlas at load for the columns where any drawing of
  the loop is solid, and the keep is a thin strip (a stadium: `Keep::hw`, `FloorThing::hw`) from the drawing's left
  edge to its right, .2 in front and behind (the card is flat); the dancers' body radius goes on top. A dancer
  headed somewhere behind a card walks along it to the nearer end and round (head on, the push only met the walk);
  the mingle planner moves spots off the strip's nearest point. The VIP keep-out uses the drawing's left edge too.
  Checked offline: all eleven toons and the dancers for 60 s, no body nearer a card than .06 past its radius
  (median .21). Tested: a 1.6-wide card walked round, not through.
- **The camera allows for their floor** (Peter: "The camera should allow for the floor taken by the toons"): the
  crowd pull-back counts the main floor's dancers as if the floor left them were whole (as for the VIP and the drone);
  the floor the toons' strips take (`engine::floorTaken`, within pushOutOf's reach) comes off that share too. All
  eleven out with five dancers: 56 % of the floor taken, the camera at .65 instead of .72. (Each toon also still
  counts as two in the crowd, for the gang's rows; they never count towards Max dancers or the stage's cap of 32.)
- **Each toon's spot is fixed** (Peter: "When I add and remove Curly Girl the piano player moves ... I would think
  that they each have a fixed spot independent of which ones are active"; and "Have you considered what happens
  when VIP grows?"). Two things moved them: each toon out counted as two dancers in the crowd pull-back, so one
  coming or going moved the camera, and the spots (sceneSpot) and the VIP corner were worked out on the camera now.
  Now any toon out holds the camera at least at `kToonZoom` (.8, as the whole gang pulled it), the same however many,
  and the spots and the VIP corner are worked out on that camera (`crowdCamera(aspect, kToonZoom)`): a crowd pulling
  it back further moves neither (the frame's left edge, and the VIP corner with it, only go further left).
  `Gang::spots` works every performer's spot out from all the clips, out or not: those outside the corner at their
  scene spots; those in it, in clip order, to the nearest place right of the side rope or behind the back rope where
  their drawing doesn't overlap another's by more than a third at about the same depth (the cartoon's own spots
  overlap a little), or the least-overlapping. As the VIP grows the toons in the way step aside the same way (at
  most 1 unit/s), and a toon stepping aside clears no snow on the way (`Flat::moving`): the marks on the piano
  player's path were its feet carving the snow as it slid. Tested.
- **Never in the VIP corner** ("never spawn the toons inside where the VIP area could be"): a toon whose scene spot
  falls in the VIP area (its first size when the ropes are down, its size now when they are up), with its drawing's
  left edge .3 clear, stands just right of the side rope or behind the back rope, whichever is nearer; as the VIP grows with
  more guests, those in the way step aside at most 1 unit/s. Its biggest size (9 guests) covers more than half of
  this shallow floor, so it isn't kept clear all the time. Tested.
- **The drone** (Peter: "draw the toons in the drone camera too. It's fine if they appear flat and disappear from
  the side"): drawn in the drone's view too, each card still facing the stage camera (`FlatU::face`), so from the
  drone they are flat cutouts, thin as paper edge on, mirrored from behind; the picture in picture may cover toons on
  the main view (Peter: fine).
- **They clear the snow they stand on** (Peter: "Maybe the toons should clear out the snow that they're on?"):
  `Snow::setStanding`, a strip at each card's foot pushed clear every step (to a rim, as round a dancer's foot).
  Where: the drawing showing now's solid columns in its bottom 18 px (`Clip::footX0/X1` by cell, measureSolid), so
  the patches follow the steps; the whole drawing's width first read as black bars under them.
- **The bass player's cutout**: another performer crossed the bass in the shot and bit its lower right bout off in
  16 of 36 frames; tools/toon_cutouts' `"rigid"` rebuilds it from the whole frames (picked from the contact sheet).

## Winter and Christmas (Peter 2026-12-18, prototypes)

Peter: "other winter and Christmas themed things we could do either with objects or with the dance floor. Go ahead and
prototype several, then bring back for me to refine." (Snow falling and piling up on the floor, and circus tricks, are
other agents' prototypes.) Six things, each off until turned on, session only (nothing saved), cleared with the floor
when the last dancer leaves (dancewinter stays: the next dancers come dressed). The panel's Stage row has a **Winter**
card: Tree, String lights, Presents, Open them, Snowman, Santa hats, Bulbs (Colors / Warm white). `engine/Winter` (pure, seeded; tests/test_engine_winter.cpp) keeps the state and builds the parts; drawn as
the stage's props (the dancers' rounded parts: light from the visuals, outlines, the floor's reflection, blob shadows),
the bulbs' glow as the streak pass's dots, a warm SparkLight from the tree; `app/VisualizerWinter.cpp` wires it.

- **Christmas** (`beatset christmas on|off`; Peter 2026-12-19: "one switch"): the tree, the string lights, the
  presents, the snowman, Santa hats and snow ("Snow on the dance floor", turned on for the session, not saved) on or off
  at once. The card's **Christmas** button is lit while all six are on. Peter's other calls
  (2026-12-19): presents open on every drop and Santa hats on everyone, as built.
- **With the toons out** (2026-12-19, Peter: "Adjust the christmas options so that they work well with the toons
  when they're out. Don't mess with the toons"): the tree and the snowman leave their corners (the bass player hid the
  snowman, the tree stood over the girl in the blue dress) for the nearest place, on the toons' kToonZoom stage, where
  they neither stand in a toon's room on the floor nor cover a toon in the picture (a toon in front covering a little
  of them counts less; out of the VIP's corner). Worked out once from every toon's fixed spot
  (toonflat::Gang::places, read only), so who is out never moves them; moving, each pops out and back in, and the
  presents are wrapped anew beside them. The toons go: back to the corners. String lights and snow were fine as
  they were. (Now: the tree at about (3.3, -.7), the snowman at (-2.6, -.7), between the bass player and the
  blond kid.)
- **Christmas tree** (`beatset xmastree on|off|multi|warm`): grows in (a cartoon pop, 1.3 s) in the back right corner
  (z -1.3, x .72 of the frame's half width there; about twice a dancer's height, kTreeScale 1.6): a red velvet skirt
  with a white snow trim, a trunk, four stacked cones (the capsule's bottom cap cut away; a zigzag print for the
  boughs), 18 shiny ornaments, a garland of 64 bulbs spiraling up (5.5 turns) and a gold star that glows (brighter on
  each bar). The bulbs chase the beat in one of four patterns (a comet running a gap a beat, alternate, twinkle, fill
  up over a bar), a new one every 4 bars, never the same twice. Through a breakdown (SYNC_BUILD) they fill up the tree
  from the bottom as the build rises, the top of the fill flickering in sixteenths; on the drop they all blaze white
  and fade back over two beats, the star flashes and throws 150 sparks (gold, white and bulb colors), and a new pattern
  starts. Multi (red, green, blue, amber, magenta) or warm white. Dancers plan no spots within its .58 (Mingle's spots
  move off it, as off the VIP's line).
- **String lights** (`beatset stringlights on|off|multi|warm`): four swags of big old-fashioned bulbs (11 a swag; a
  socket and a pointed bulb, lit by themselves, a glow dot each) hung across the top of the frame at z -1 from posts
  just under its top edge (lower at the ends, so they frame the picture), lowered on from above. The same chase
  patterns along the whole string (left to right), the same build fill and drop blaze; each swag swings about its
  posts (a damped pendulum, kicked the opposite way to its neighbor on a drop, a slow draft between).
- **Presents** (`beatset gifts on|off|open`): six wrapped boxes, three under the tree and three by the snowman (where
  they would be whether those are up or not): rounded boxes (Material::Box, below), paper in red, green, blue, white,
  purple or gold, plain, dotted or striped, a shiny ribbon both ways round and over the lid, a bow (two loops and a
  knot). A drop (or Open them: on the next beat) pops them in a quick ripple: the lid flies off spinning (away from
  the tree or the snowman, towards the camera), bounces and lies on the floor right way up or upside down; the box is
  open (its top cut away, the inside in shadow) with tissue paper puffed up in it; out bursts 140 pieces of confetti
  (the ribbon's color and party colors, a third metallic) that flutter down and stay, 40 sparkles, and a warm flash.
  16 bars later the opened boxes and the paper shrink away and new ones are wrapped (another look each).
- **Snowman** (`beatset snowman on|off`): three glittery snowballs (the snow fabric) in the back left corner (z -1.25,
  about a dancer's height, kSnowmanScale 1.55), coal eyes, smile and buttons, a carrot nose, a red striped scarf, stick
  arms with twig fingers, a black top hat with a red band. He bops on every beat (squashed as he lands), sways over two
  beats (more through a build), nods, waves his arms in turn (both up and shaking through a build); on the drop he jumps
  (a beat), arms up, and his hat flies off spinning and lands back on his head.
- ~~**Frost**~~: removed 2026-12-19 (Peter: "Let's remove the frost"). Frost creeping in from the floor's edges
  through a breakdown and shattering on the drop, or the whole floor an ice rink. In git history before the merge
  "remove the frost".
- **Santa hats and scarves** (`beatset dancewinter on|off`; also `Hat="santa"` and `Scarf="#rrggbb"` in a dancer file):
  everyone dancing gets a Santa hat (the beanie's cap in red, a fluffy white band of the coils' strands, a floppy tip
  falling back to one side, a pom-pom; hair fits under it like the beanie's) and a knitted scarf (red, green, white,
  blue or gold, striped or plain in their print color: a thick ring round the neck under the chin, an end down the
  front), done with `restyle`; off gives each their own hat back. A guest who changes their look while it is on is
  dressed again.

New in the renderer: **Material::Box** (5): the capsule mesh drawn as a superellipsoid (|x|^6 + |y|^6 + |z|^6 = 1, its
normal the gradient) sized by r0 (half the height) and scaleX / scaleZ; an open box's inside (back faces seen through
its clip) is darkened. **Fabric 8, snow**: soft white, a cool blue in the shade, glitter twinkling on the half beats.

Measured (1920x1080, 8 dancers, offline, gpu avg; with none of them 1.20 ms): tree +0.15, string lights +0.15,
snowman +0.01, presents +0.45 (opened: about 840 confetti parts and the sparkles), Santa hats +0.07, frost / ice rink
+0.4 (since removed); all at once 2.72 ms (+1.5, with the frost). CPU about +0.06 ms a frame. Parts: tree
about 100, string lights about 140, presents about 80 wrapped (+840 confetti opened), snowman about 30.

Renders: `--dancer-test pop,hiphop,disco,house,pop --command 0.1=beatset:xmastree:on --command
0.1=beatset:stringlights:on --command 0.1=beatset:snowman:on --command 0.1=beatset:gifts:on --command
0.1=beatset:dancewinter:on --command 5=beatset:drop` (add `beatset:droplooks:none`,
`laserdrops:off`, `prism:off` to see them alone on the drop).

Open (Peter):
- Which to keep; whether any should come with a theme (a "Christmas" theme turning on several at once) or be saved.
- Placement: tree back right, snowman back left (behind the VIP's back rope when the VIP is up; the drone's picture
  covers the bottom right corner, near the tree's presents). Sizes (tree about twice a dancer, snowman one).
- The tree's bulbs: patterns, the drop's blaze and sparks; multi or warm by default; a topper other than a star.
- String lights: across the top (now) or along the floor's back edge / the wall; how many swags.
- Presents: what comes out (confetti and sparkles now; balloons from the party, a jack-in-the-box, a gem for a
  guest?); every drop or by hand only; 16 bars before new ones; a guest sending one from the page.
- Santa hats: everyone, or a share of the crowd; elf hats, reindeer antlers, ugly sweaters (a print) as more of the
  wardrobe; on the guest page (the Worker repo's hat list).
- Not prototyped from the list: a sleigh fly-by across the backdrop, an aurora / falling-star backdrop, ornament mirror
  balls, candy-cane floor tiles (a floor vibe), a mistletoe moment pairing dancers, a fireplace glow.

## Snow on the dance floor (Peter 2026-12-18, prototype)

Peter: "I'm imagining something where snow falls on the dance floor and accumulates and the dancers clear paths
through it." Off unless chosen: the Party card's **Snow** (a toggle), **Clear snow**, **Snowfall** (light | normal |
heavy) and **Snow depth** (dusting | deep; below); `beatset snow on|off|clear|gust|fill|light|normal|heavy`, `beatset
snowdepth dusting|deep`. On and off are saved (`reforce.Dancer.Snow`, off to start), so are the rate
(`reforce.Dancer.SnowRate`, normal) and the depth (`reforce.Dancer.SnowDepth`, dusting). Snowfall is how hard it
snows: light, normal and heavy are .5, 1 and 1.8 times the flakes in the air and how fast the floor fills (the layer's
depth is the same: Snow depth sets that). Like the fog: on, it snows whenever someone is dancing
(now, or from the next dancer); with the last dancer gone the snow stops and what lies is swept away with the floor.
`clear` sweeps the floor now (it keeps snowing and settles again), `gust` blows a gust (as a drop does), `fill` snows
the floor in at once (to look at it, or start a set snowed in).

- **engine/Snow** (stage units, like engine/Party; seeded, deterministic; tests/test_engine_snow.cpp):
  - **Flakes** (at most 2600) fall from just above the frame's top edge over the floor that shows (and a little in
    front of it, nearer the camera), 1.4-3.6 cm across, at .2-.45 a second with a sway of their own, carried by a light
    swirling wind (the curl of six drifting plane waves, eddies about a dancer across, and a slow drift across that
    turns now and then). The music's loudness over a second against over half a minute (no audio: as usual) sets the
    mood: quieter, heavier snowfall (up to 1.35x) with bigger, slower flakes; louder, lighter and more swirly.
  - **A gust on every drop** (and `snow gust`): the wind sweeps across one way, up in a third of a second and dying away
    over about three (2 stage units a second at its height, the swirls 3.5x), the flakes streaking with it, and
    loose snow lifted off the top of the layer in streamers that settle again downwind.
  - **The layer**: a height field over the floor (320 x 168 cells, about 1.5 cm each on a 16:9 frame, from the wall of
    visuals to past the frame's bottom edge, a little wider than the opaque floor). It fills towards drifts of about
    3.2 cm (`kDepth`; a third of a shoe's height), swelling a little across the floor, deeper against the wall of visuals
    (x1.45) and at the sides: a dusting in 3 seconds, white in about 10, about two thirds full in 22 (`kFillSeconds`;
    light half as fast, heavy 1.8x). Off, it melts away in about 8 seconds; `clear` sweeps it in about 2.
  - **The dancers clear it**: every body part (each a tapered capsule, ellipsoids for shoes) whose underside reaches into
    the layer cuts the snow in each cell under it down to the part's underside (a little lower: packed) along the
    vertical line through the cell (solved exactly for the part's nearest sphere); 85 % of what it moved goes to a ring
    of cells round it, 3.5 cm wide at a shoe's size, more ahead of a moving part and to its sides, none behind: a
    planted shoe leaves a footprint with a rim, a dragged one a trail with ridges along it, floor work (hands, knees,
    backs) wide patches, and the balloons roll tracks. Snow steeper than a slope of 1.4 slides down a fifth of the
    excess a step (where it was moved in the last two steps only). Trodden cells (1, fading over about 25 s) fill only
    8 % as fast, so the paths the dancers keep using stay open, and fill in again once they move on.
  - **Kicked up**: a foot coming down fast (.55 a second or more) onto the floor throws a puff (6-46 grains, 1.2-2.8 cm, as
    strong as the stomp and as deep as the snow it hit, out and up, falling back); a fast kick low through the snow
    (over 1 a second) sprays grains ahead of it, each taking a little snow with it and leaving it where it lands.
- **The fog thins while it snows** (Peter 2026-12-19): the low fog over the floor hid the trails. While snow lies
  (`Snow::lying()`: the layer's mean height against a third of `kDepth`, 0..1), the fog's density eases (about 2.5 s)
  towards a third of what it would be (x(1 - .67 lying)); as the snow melts or is cleared it comes back the same way.
  Only the density: the fog's look, its drift and the drop's gust are as they were (stepSnow, after the fog's own step).
- **The snow covers the whole floor as it is drawn** (Peter 2026-12-19: "I pulled back the camera with more dancers
  and the snow doesn't cover the whole stage"; "also consider the stage as seen by the drone"): it was laid out once,
  for the floor as wide as it was then (the crowd pull-back makes it up to twice as wide) and to just past the
  frame's bottom edge. Now laid out once for the floor as wide as it gets (floor_fs draws it 1.56 x the half width;
  `party::Stage::floorHalfWidthMax`, the camera pulled back all the way, `Visualizer::crowdCamera` at
  `kCrowdZoomMin`), first grown with the camera; Peter: "Why dynamically size the snow with the camera moves at
  all?", so one size from the start; `Snow::grow` is left only for a frame changing to a wider shape. From the wall to
  where the floor has faded out in front (`kFloorFadeZ` 2.5: the drone sees that far). 640 x 240 cells, about 2 cm
  at the widest (step: dusting about 0.35 ms, deep 0.5; GPU deep 1.5 ms at 1080p). With the drone up
  (`party::Stage::wide`) the flakes fall over the whole floor, up to 2.5 x as many, the main view as dense as ever.
- **Snow settles on the dancers and the balloons** (Peter 2026-12-19; **on the dancers no longer drawn**, Peter the same
  day: "I don't like the snow collecting on the dancers, let's stop doing that"; **on the balloons no longer either**: "Stop collecting snow on balloons", Party::setSnow
  given a melt, so any there goes; the coats are
  still worked out, `Snow::coatParts`, just not drawn), building up while it falls (showing within a
  few seconds, a full coat in about 30 s at normal, 17 heavy, 60 light; `Snow::settling()`), melting in about 8 s once
  it stops:
  - **Heads**: a cap on whatever is on top of the head, found among the head's parts (head, hair, hat; not hanging
    hair, nothing under .3 of the head's radius such as a bobble or a pompom, nothing more than .6 of it off to the
    side such as a bun or a ponytail, and nothing whose top its clip planes cut away such as a curtain of hair): a
    slice of a sphere over that part's own end sphere, so it sits on an afro, a top hat's crown, a cap's crown or the
    Santa hat's cone and does not float. It thickens (4 -> 26 % of the head's radius) and spreads (a half angle of 26
    -> 52 degrees) as it builds up. It grows only on a head the right way up (fully past about 25 degrees from upright,
    not at all past 60); a head turned past 60 degrees (a flip, a handstand, a stunt upside down) loses it in a few
    tenths of a second, as grains.
  - **Shoulders**: a flattened ellipsoid on each, along the chest's up, growing with the chest upright; an arm raised
    past level sheds its shoulder's snow, and so does a chest tipped over.
  - **Shaken off**: a jolt up of over 20 units a second squared (a hard landing, a stomp, a toss or a jump; the
    dancing's own bounces reach 14-18) throws off 45-85 % of it at once; a spin over 9 radians a second (turning moves
    reach 6-8) flings it off over a few tenths of a second. What comes off falls as grains (the stomp puff's), outward
    and up from the head or the shoulder.
  - Coats follow each dancer (the dancer's seed as the id, so the coat stays with them as they move between slots);
    someone leaving loses theirs. Drawn as the snowman's snow fabric (soft white, a blue shade, glints; fabric 8), its
    cut-open underside shaded as packed snow.
  - **Balloons** lying still gather a cap too (with the egg's own vertical extent, thicker and wider as it builds up);
    rolling, spinning or knocked about (over .35 a second at the surface) they lose it; it melts with the rest
    (Party::setSnow).
- **Drawn** (render/DancerPipeline): the layer goes to the floor shader each frame (an R16F texture, a ring like the
  other per-frame buffers) and lies over the tiles, the reflections and the VIP's carpet, covering the grout: soft
  white shaded by its slopes (footprints, ridges) from a key light up front on the left, a fine grain and soft swells
  where it is deep, darker and bluer in hollows (lower than round about: inside a footprint, along a trail), lit by the
  visuals as much as Lighting says (the wall of visuals behind it, much blurred) with a faint sheen of their
  reflection at grazing angles, the lit tiles glowing through where it is thin, crystals glinting here and there
  (twinkling on their own clocks, brighter in bright light), bright but easing towards white instead of clipping.
  Where it was cleared the floor shows as always (tiles, reflections of the visuals and the dancers, shadows). The
  flakes and grains are soft round sprites in the stage pass, behind and in front of the dancers by their depth,
  stretched along their motion over a 60th of a second (streaks in a gust), white with a touch of the visuals' light,
  tiny ones drawn bigger and fainter (no shimmer). The low fog, the CO2 smoke and the drone's view see all of it.
- **Deep snow** (Snow depth: Deep; Peter 2026-12-19: "I really like this snow appearance, but I'd also like to try an
  alternative where the snow piles up more"). The dusting above stays as it was and the default; deep is a second
  look, chosen in the panel:
  - **How deep**: `kDeepScale` (4.5) times a dusting, about 11-14 cm across the floor (over a dancer's ankles, up their
    shins), banked against the wall of visuals (a steep face there, about 28 cm) and deepest in its corners (the
    sides at the back), low swells and wind ripples (sastrugi: ridges across the wind a hand apart, wandering) across
    the floor. It fills a little slower (1.4x the time), trodden snow refills slower (3 % as fast while packed, against
    8 %), and the gust lifts more snow off it (2.4x the grains).
  - **The wind shapes it**: a gust (every drop, `snow gust`) blows the loose top of each cell (over 70 % of its drift's
    depth) downwind across the floor, a share a step, and leans the drifts that way (the drifts' depth +-60 % from one
    side of the floor to the other, kept after the gust and filling towards it; the next gust may lean them back).
  - **The dancers plow it**: the same carving as a dusting, with the snow thrown aside 2.2x as far (a ring about 8
    cm wide at a shoe's size): deep footprints down to the floor with tall rims (about 1.4x the snow round them),
    trenches with ridges along them (about 1.8x) where a foot drags through; their feet stand on the floor, sunk in it
    to the shins.
  - **Balloons rest on top** of it (Party::setGround with Snow::groundAt; their carving here only pushes aside what
    reaches 2 cm into the snow, so they don't bore down to the floor); confetti that lands lies under it.
  - **Drawn as a surface** (render/DancerPipeline snow_vs, snow_fs): the layer as a mesh over the floor, a vertex at
    every other cell corner (160 x 84 quads, 3 cm; 0 along the area's edge, so it comes down to the floor there),
    drawn with depth after the floor, before the dancers: their feet and legs are hidden where they are in the snow,
    the drifts and the rims stand in front of what is behind them, and the bank against the wall makes the floor's
    far edge a skyline of snow. Its color is the floor's own shading at the snow's height (floorShade: the same
    function the floor uses; the floor itself leaves the snow's area to it), so where the snow is cleared the two are
    the same floor. The surface's real slopes shade it (no exaggeration) and the bluish hollows are scaled to the
    depth. The coats on the dancers, the fog thinning (`lying()` against a third of the deep depth) and the props
    (the Christmas tree, the presents and the snowman standing in it, circus props) work as with a dusting.
  - Cost: CPU, the step about .28 ms (the test: a full deep layer, the air full, five dancers, a gust; a dusting .19);
    a tile map of the highest snow (8 x 8 cells) lets parts high over the snow skip the carving, which deep snow's
    bank at the wall made everyone do. GPU about .2 ms more than a dusting at 1920x1080 (the render test: 1.30
    against 1.09 ms, the stage without snow .98-1.15; quads of one cell, 1.5 cm, cost about twice that).
  - Tests: test_engine_snow.cpp (several times deeper, banked at the wall and in its corners, lying(); a planted shoe
    sinks to the floor with a rim, a dragged one plows a trench with ridges; gusts blow the drifts downwind; balloons
    rest on top; the cost), test_render_dancers.cpp (a ball sunk in deep snow is hidden, one lying on it shows, a
    dusting hides nothing; the cost), test_engine_m6.cpp (saved key).
- Cost (measured 2026-12-18, M-series, offline at 1920x1080, five dancers, fog off, the floor snowed in and the air
  full): CPU about .25 ms a frame (the app's sim: .15 -> .40 ms average; the step alone .2 ms in
  tests/test_engine_snow.cpp: the layer, 2500 flakes, five dancers' shoes), GPU about .15-.4 ms (the render test: within
  the run-to-run noise of the stage alone; the app: .76 -> .9-1.15 ms average). The snow on the dancers (2026-12-19):
  three extra parts a dancer and one a balloon, within the noise (the same run: cpu .37 ms, gpu .88 ms average; the
  step with five snow-capped heads .17 ms in the test).
- Try it (the whole app offline, no window): `reforce --no-settings --no-ui --no-link --no-audio --deterministic --fps 30
  --render-size 960x540 --render-frames 2400 --out DIR --save-every 30 --dancer-test disco,house,pop,robot,rave
  --command 0.2=beatset:fog:off --command 0.5=beatset:snow:on --command 20=beatset:drop --command 50=beatset:snow:clear
  --command 62=beatset:snow:off` (falling and settling, a gust on the drop with the drop looks, swept, settling again,
  melting); `--command 1=beatset:snow:fill` starts it snowed in (footprints and trails show best on deep snow, at
  1920x1080). Tests: tests/test_engine_snow.cpp (falls, fills, deeper at the wall, melts, cleared; a footprint with a
  rim, a trail with ridges, a shoe in the air leaves it alone; a stomp's puff falls back, a gust lifts snow and dies
  away; caps, junk time, determinism, the half floats; snow on heads and shoulders, none upside down or under a
  raised arm, shaken off by a jolt or a spin, kept by id, melting, lying(); the cost), tests/test_engine_party.cpp
  (snow on the balloons lying still, off one knocked rolling, melting), tests/test_render_dancers.cpp (white where it lies,
  the floor where cleared, flakes where they are, none byte for byte as before; the cost), test_engine_m6.cpp (saved
  keys).
- What it looks like (honestly): at stream size the snowed-in floor reads as soft cartoon snow, white over dark
  visuals and tinted by bright ones; the dancers' patches of trampled snow, with the floor's reflections showing
  through, read well; single footprints show best when someone walks across untrodden snow (most dancing is in place,
  so it becomes a trampled patch with a rim). The flakes look like a gentle snowfall (over black visuals a little
  like a starfield); the gust's streaks read as wind. The kicked-up puffs are small and easy to miss.
- Peter's calls (2026-12-19): the fog thins while it snows; the gust stays on every drop and the flakes stay as they
  are; snow on the dancers and on the balloons: dropped; Deep liked; a deeper alternative (built 2026-12-19 as Snow depth: Deep, above,
  the dusting the default). Still open: Deep's depth and drift sizes; bigger, more
  visible stomp puffs; lit tiles melting the snow over them (a pattern melting through); snow on the dancers' arms or
  on the props (the Christmas tree, the presents).

## Circus tricks (Peter 2026-12-18, prototypes)

Peter: "prototype ideas around various tricks dancers could do. I'm thinking juggling, acrobatics, trapeze, classic
circus stuff. Also cirque du soleil inspired stuff." Eighteen tricks and a finale at first; eight tricks are left (below). Nothing happens unless asked for:
`beatset circus TRICK[=WHO,WHO...]` (WHO: a seed, a name or `#N`; left out: the free dancers nearest the front
middle), `beatset circus off` (each act winds down: finishes the throw, the crossing, the pass, the routine; aerials
go back up), `beatset circus clear` (all gone at once), or the panel's Circus tricks fold in the Dancers card (below). The Cirque feel is only borrowed as a
mood (sequined unitards, a follow spot, slow aerial holds); no show's choreography, characters or costumes are copied.

How it works (engine/Circus.hpp, CircusAct.hpp; acts in CircusAcro.cpp, CircusProps.cpp,
CircusAerial.cpp, CircusMore.cpp; the stage side in app/VisualizerCircus.cpp):

- **Stunts** (DancerRun::Stunt): the whole body turned (pitch, roll, a spin about any world axis) about the pelvis and
  placed by one point: `Floor` (the lowest of soles, toes, knees, hands, head with its hair and hat, pelvis on the
  floor: a handspring never sinks in, a bun upside down neither), `Pelvis`, `Hands`, `Knees` or `Feet` at a given
  spot. Walking, steps and planted contacts are off while a stunt is on; the hair sim follows the turned body.
- **Acts** cue their performers each frame (a pose function on the beat, a stunt, a spot, a facing), humanising off
  (Human 0) so hands meet props and partners exactly. The performers' real palms and ankles (BodyOut::palmsWorld,
  feet) come back to the act after the build, so props follow the hands as drawn. Everyone else keeps out of an
  act's room (KeepOut: a circle or a lane, pushed straight out of it).
- **Timing**: everything starts on a bar line (the next one, a beat or more ahead); throws on the 8ths; landings,
  catches and ta-das on bar lines; patterns change every 2 bars; a drop changes something (below).
- **Cast**: the aerials bring their own performers (castSpec: a Ballet-generated look in a sequined or shiny unitard,
  five show color schemes, ballet slippers, hair up). They come down from above the frame and go back up; a cast
  member who ends on the floor waves and goes (Cue::leave).

The tricks (`beatset circus ...`; times at 110 BPM):

1.-4. ~~**juggle**, **clubs**, **led**, **pass**~~: dropped 2026-12-19 (Peter: "remove all the juggling ones"):
   balls, clubs, LED balls and club passing, with the siteswap patterns and the juggling simulation (CircusJuggle.cpp).
   In git history before the merge "drop the juggling, the close-up and the stilts".
5. **tumble**: a tumbling pass across the front (z .2): salute, set, then three standing back saltos in a row (tuck,
   pike, tuck), each landing straight into the next take-off, the last on a bar line, ta-da, bow; then back the other
   way. The crowd steps back out of the lane. (2026-12-19: was a run, round-off, two back handsprings and a tuck; on
   its hands the cartoon's big head went 17 to 23 cm into the floor with its short arms, so the hand elements went.)
6. **poi**: LED poi, a turn a beat, a new pattern every 2 bars: wheels together, split time, butterfly, antispin
   4-petal flowers, reels; a drop: flowers for 2 bars with trails 1.6 times as long (first faster, but that strobed into a polygon at 30 fps). Trails .6 beat, wide; lights.
7. **fire**: the same with fire poi: a fat orange flame with a white-hot core, the wicks lighting the dancer warm.
8. **unicycle**: rides the front back and forth (4 crossings of 4 bars: 3 bars riding, a bar rocking and turning at
   the end), arms out forward and back for balance (side on, arms out to the sides would vanish), a wave every other
   bar. The wheel turns with the distance; the feet ride the pedals.
9. ~~**stilts**~~: dropped 2026-12-19 (Peter: "Remove the stilts trick"). Was a stilt walker striding along the
   back, stepping round on the stilts' tips at the ends. In git history before the merge "drop the juggling, the
   close-up and the stilts".
10. ~~**tightrope**~~ and 11. ~~**pyramid**~~: dropped 2026-12-19 (Peter: "Remove tightrope", "Remove pyramid").
    The wire walk with a parasol between brass posts, and two bases on all fours with the smallest standing on their
    backs. In git history before the merge "drop the juggling, the close-up and the stilts".
12. ~~**toss** (3, basket toss)~~: dropped 2026-12-19 (Peter: "drop the circus basket toss trick"; the flyer stood
    into the cartoon bases' heads at the dips). In git history before the merge "drop the basket toss".
13. **hoop**: a visiting aerialist comes down from above on an aerial hoop over the middle of the floor, a white
    follow spot. Lengthened 2026-12-19 (Peter: "make the aerial hoop moves look more realistic", "longer routines with
    more tricks"): 112 beats (28 bars), then up and out. Down hanging by the hands (legs straddling), a pullover
    (tucked upside down under the bar, over into the seat), the mermaid (sideways, leaning back on the side, a leg up
    the ring; spinning), standing up into the star, an arabesque on one foot (leaning from the hips), the star, down
    to the seat, a back balance (lying back across the bar, no hands) rolling on back into the knee hang, one knee
    with the other leg straight up, down to the hands, a second pullover, a spinning seat, a bow and wave.
    How it moves: each hold names what is on the bar (hands, seat, feet, one foot, the small of the back, knees,
    one knee) and the body is placed by that point, so a move turns the body about the bar (pitches add up: a
    pullover is a whole turn back) instead of sliding through it; between two holds the point on the bar is out on
    the body's surface (Key::side). The hoop hangs from a swivel and spins with momentum (each hold asks for a spin;
    it winds up in about a second and runs down over three), sways on its rope as the body's weight moves (a damped
    pendulum driven by the body's acceleration; up to .22), and bounces a little on the rope's stretch. Hands take
    the ring where they can reach it (the cartoon's arms are short: in the star they reach for it). A drop: a push
    that spins the hoop faster, and from a seat with two bars to spare, the fall back into the knee hang.
14. ~~**trapeze**~~: dropped 2026-12-19 (Peter: "remove trapeze"). A flyer and a catcher on two swings, a
    somersault and a half across, caught by the ankles. In git history as above.
15. ~~**adagio**~~ (lift): dropped 2026-12-19 (Peter: "Remove adagio lift"). A press lift to a swan beside the
    base's head, a fish dive and a star. In git history as above.
16. **wheel** (1, aliases cyr, cyrwheel, germanwheel; 2026-12-19): a German wheel, not a cyr wheel. A cyr wheel is
    one ring the performer stands in, hands and feet on it; the cartoon's arms reach .24 from the shoulder (.84 high
    overhead) and the head's top is at .97, so any ring round the whole body is .13 or more out of the hands' reach at
    the sides (measured). A German wheel has two rings (radius .55) joined by six bars, a padded foot board, and a
    handle bar on brackets where the hands reach overhead. The wheel rolls in, the performer steps in, rolls across
    the front head over heels (one turn), rocks, tips onto one ring for a spiral (two turns round, rolling a turn in
    its own plane, a hand off waving), rolls back, steps out, ta-da, bows; the empty wheel rolls off.
17. **silks** (an aerialist of its own): two long deep-red silks fall from above the frame to the floor left of the
    middle. Lengthened 2026-12-19 (Peter: "longer routines with more tricks"): 92 beats (23 bars). Down upside down
    in a split, rolled up to a foot lock leaning out, a straddle split up on the silks, a climb, a hip key over into
    a straddle upside down (the fabric twisting and untwisting: it winds up and runs down like the hoop's swivel), back
    up into an arabesque in the foot lock, a climb, the roll-down (three somersaults down the fabric at an even
    pace), the angel (arched back, arms open), a climb, the star drop at 76 (a free fall of .5, caught upside down
    with a little bounce, held 2 bars), a split, and up and out; the silks go up after. A drop in the music brings the
    star drop forward when a hold has 7 beats to spare. The crowd keeps out from under (a .6 circle).
18. **teeter** (2, aliases teeterboard, seesaw; 2026-12-19): a teeterboard (a red A-frame, a plank with red end pads)
    between two towers. One stands on the low end; the other jumps from the far tower onto the high end on the bar
    line, which throws the first up and over backwards (a back somersault) onto the tower behind them, landing two
    beats later; then the other way round: four launches a bar apart (a tuck, a tuck with a full twist, a layout, a
    double; a drop makes the next a double), then both jump down to the front, ta-da, bows. The flights go no higher
    than the frame's top allows.
19. ~~**finale**~~: dropped 2026-12-19 (Peter: "Remove finale"). Everything at once from the free dancers.

**The panel** (2026-12-19): a Circus card in the Stage row, later a folded **Circus tricks** section in the Dancers
card (Peter 2026-12-19: "Move the circus control panel card content somewhere within the dancer card"): a trick menu (with how many dancers each takes), Start
and Off, and a line with what runs now (RhythmState danceCircus, Show::status) or why the last start failed
(danceCircusError, e.g. "needs 2 dancers free on the floor"). Peter: no tricks on drops, nothing on the guest page.

**The close-up camera** (2026-12-19): dropped the same day. Peter: "either make the camera move respect the
background visuals the way the moving drone camera does, or eliminate the camera zooming for tricks entirely". The
zoom narrowed the stage camera's lens on the act (trapeze, pass, tightrope, unicycle), but the visuals behind stayed
full frame, so the dancers grew while the backdrop didn't. Respecting the visuals would have meant drawing the main
view the drone's way, the visuals as a wall in the room, magnified and soft when zoomed in. Too much for a
prototype, so the zoom went (Act::focus, Show::focus, engine::focusCamera, Visualizer::stepCircusFocus). The stage
camera is the layout camera again (stageLayout_ kept as the floor's camera).

**Physics** (Peter 2026-12-19: "the juggling balls and other items didn't seem to follow natural arcs. The tumbling
looked very unnatural. The german wheel rolled right through the person. Go through the tricks one at a time"):

- **One gravity**: kGravity 9.81/1.7 stage units/s² (a grown-up is about 1.7 m), times the performer's size (a child
  falls the same in their own body heights); gravityPerBeat turns it into beats at the measured tempo (Ctx::spb).
  ballisticAt flies a point from A to B in a given time: straight across, a parabola up and down. Everything in the
  air uses it (the juggled balls and clubs did too, before they were dropped): the tumbler's center of mass, the teeterboard
  flyers, the silks' star drop (a free fall of .5, as long as that takes).
- **Turning in the air** at a steady rate about the center of mass, from take-off to landing; clubs a whole number
  of turns. Nothing spins standing: the tumbler's feet stay flat and planted through the set and landings (the
  turn starts in the air), the unicycle turns on its
  wheel.
- **Contacts stay put**: the tumbler's feet, the unicycle's tire (it turns by the
  distance over its radius, the right way, the feet on the pedals it turns, rider and unicycle leaning together about
  the contact), the German wheel's contact (rolled about it, no slip; the spiral tipped about where the lower ring
  touches).
- **Nothing through bodies**: no prop passes a head or chest (the clubs' handles cleared the face only once the
  juggler leaned the chest back a little; the hoop's bar is held in front of the face, the body hanging
  leaning back under them, because a cartoon's arms straight up don't reach past the top of its head; the silks'
  strands are drawn round the head and chest; the hoop is sized for its
  aerialist). The hoop's hips go round behind the bar. The German wheel: the performer steps in sideways through a ring, ducking under the
  grips, and out the same way; the wheel rolls in and off on the far side.

Measured (tests "circus: ..." and "circus physics: ..." in tests/test_engine_circus.cpp, and renders):

- Flights fall at g within 0.005% (tumble, teeter, silks); the tumbler's feet slide
  under 1 cm, its center of mass moves under 8 cm a frame; the German wheel's contact slips under 2 cm a beat (in
  practice 0), the ring stays within 3 mm of the floor, nothing of it within 1 cm of the performer's trunk; the unicycle slips 0, the ankles stay on the pedals (under 2 cm, in
  practice 0); no prop within 1 cm into a head or chest in
  any trick with props.

- Every trick plays through and ends (1 to 3 dancers on a small test stage), deterministic, nothing non-finite. The
  performers' lowest point stays within 5 cm of the floor plane (rounded soles landing and squatting: about -1 cm); the hoop aerialist never comes below 1.04, the silks one .61.
  The wheel and the teeterboard first sank half a body through the floor as their stunt eased off: a stunt eased off
  turns by a share of its pitch, and theirs ended on whole turns (the spiral's, a double's 4 pi); now dropped to 0.
- The floor anchor at any turn (0 to upside down): the lowest point -1.1 to +0.7 cm. It first let the shoe's toes
  (5 cm, leaning forward) and a bun (7 cm, upside down) through; it now counts both.
- Arm reach: the trick poses' hand targets are within reach. The tuck first had the hands on the shins (twice the
  cartoon's arm reach away: the IK just stretched); now hands on the knees.
- Renders (`--dancer-test jazz,house,pop --command 2=beatset:circus:TRICK`, 960x540 and 1920x1080): fire poi
  and the hoop read best at stream size.

Decided (Peter 2026-12-19): a panel menu (by hand only: not on drops, not on the guest page), a closer camera for
the small acts (dropped later that day, above), and more tricks (adagio, since dropped; cyr wheel → German wheel, silks, teeterboard).

Open (Peter):

- Which to keep. Dropped so far (2026-12-19): the juggling (4), the stilts, the adagio lift, the tightrope, the
  pyramid, the basket toss, the trapeze, the finale. Left: tumble, poi, fire, unicycle, wheel, teeter, hoop, silks.
- More: a contortion hold on a pedestal, a human wheel.
- The basket toss (2026-12-19): dropped (its flyer stood into the bases' heads at the dips).
