# Rhythm: phrases, drops, kick zoom (PLAN 5O)

Beat-related structure on top of the beat clock (sync/BeatClock.hpp: Link when a session runs, else the audio phase
lock). Peter's request (2026-11-17): "1, then 3, then 11" from the list of procedural beat ideas: phrase awareness,
the pendulum wave, kick zoom; then more prototypes.

Everything here is in the control panel's **Rhythm** section and saved to settings.json from there.

## Phrases (5O.1, sync/PhraseClock)

Dance music is built in 8 / 16 / 32-bar phrases; big changes land on phrase lines. The phrase clock places the beat
clock's count in phrases of `reforce.Phrase.Bars` (16) bars and exposes `SYNC_BAR` and `SYNC_PHRASE` to every scene
type.

Where does a phrase start? Link gives bar lines but not phrase lines (its timeline is arbitrary beyond the quantum),
and the audio clock gives neither. So:

0. **Deck starts** (5O.8, below): with rkbx_link and the DJ controller, the start of the song just brought in.
   Auto-align never moves it; the buttons do, until the next song.

1. **Auto-align** (`reforce.Phrase.AutoAlign`, on): after every beat, the boundary two beats back is scored by how
   much the loudness (mean of LEVEL and BASS) of the 2 beats after it differs from the 4 beats before
   (|log ratio| >= .25). Scores go into a histogram over the phrase's beats that forgets over ~4 phrases. Its peak,
   once clear (>= 1 and >= 1.5 x the next best that is not a neighbor), is the phrase start; with Link only bar
   lines are candidates. An existing origin moves only for a peak 1.25 x stronger. Drops (below) vote too.
2. **Phrase starts now** (panel button, `beatset:phrasenow`): snaps to the nearest bar line (Link) or beat (audio)
   and votes strongly, so auto keeps it unless the music keeps disagreeing. **‹ bar / bar ›** nudge it.
3. Otherwise the clock's own zero (Link's bar 1).

**Quantize** (`reforce.Link.Quantize`, `.QuantizeManual`, new `reforce.Quantize.Spawn`): off | beat | bar | phrase.
Beat and bar wait for Link's lines (as before); phrase waits for the phrase clock's line with any beat clock source
and never waits without one. Spawn quantize makes a due slideshow particle / sprite / solid / organic wait for the
next line (default off).

Tests (tests/test_sync_phrase.cpp): a synthetic track whose sections change every 16 bars at beat 24 is found within
5 phrases (Link and audio clocks), 8-bar phrases on the same track, manual start / nudges / wrap, auto overriding a
wrong manual start, a source switch resets. On a real house track (Lose Control, Jacques Lu Cont edit) auto settled
after ~2 minutes; **no ground truth yet**: rekordbox's own phrase analysis (ANLZ .EXT PSSI) would make a proper
evaluation.

## Deck starts (5O.8, sync/DeckStarts, sync/DeckFeed)

Peter 2026-11-18: "better than an audio signal would be to take advantage of how I've structured my DJ library. I
start almost every song (hotcue 1 as well as others) at the beginning of at least an 8 bar phrase." So the start
point of the song he brings in is a phrase line, until the next song. "Sometimes I'll start a song with the fader
fully down off-phrase and then later restart it on phrase of the last song": a start counts only once the deck is
heard.

**Inputs.** rkbx_link (a patched build for rekordbox 7.2.19; the module is not in rkbx_link yet) gained a `reforce` output
module: one UDP datagram per update (120 Hz) to 127.0.0.1:4470 with every deck's position (s), running beat on the
track's beatgrid and tempo (`rkbx 1 <t> <master>` + `d <deck> <pos> <grid beat> <bpm> <original bpm>`). The faders
come from the DJ controller's own MIDI, which CoreMIDI shares with rekordbox. Which messages are the channel faders,
crossfader, assign switches and hot cue pads comes from a controller map, a data file in `content/Controllers/`
(format: src/sync/ControllerMap.hpp; user maps in `~/Library/Application Support/reforce/Controllers/` win). The
DDJ-1000 map's numbers are from rekordbox's DDJ-1000.midi.csv: channel faders CC 0x13/0x33 on channels 1-4,
crossfader CC 0x1F/0x3F on channel 7, assign A/THRU/B notes 0x16/0x1D/0x18, hot cue pads notes 0x00-0x07 on channels
8/10/12/14 (decks 1-4).

**Per deck** (Peter's choices):
- A **start** is the deck beginning to play from standing still (Play, Cue, a hot cue while stopped): its start
  point is the grid beat where the playback run began, rounded. rekordbox moves the position in audio buffers
  (~12 ms), so "stopped" is 0.12 s without movement and "playing" is 0.15 s advancing at the deck's rate; a jog
  nudge is neither.
- A **jump while playing** is a start only when a hot cue pad on that deck was pressed within 0.5 s (either order);
  loops and beat jumps are not, and the phrase keeps going through them.
- **Elapsed beats** since the start are counted as play time x tempo, not from the position, so loops and jumps after
  the start do not change them.
- **Audible**: channel fader >= 1/3 (`reforce.Phrase.FaderUp`), and the crossfader not at the far end from the deck's
  assign side. A fader not seen yet counts as down (the DDJ sends a fader only when it moves; Peter 2026-11-18), so
  right after reforce starts a deck counts only once its fader has moved.
- A start **commits** (sets the phrase lines) when made on an audible deck, or when the deck becomes audible while
  still playing from it; at most once. A start with the fader down replaced by another before the fader comes up is
  never used. The phrase clock's origin = beat clock now - elapsed, snapped to the nearest bar line with Link (songs
  start on a downbeat), else a beat (`how` = "deck"). It is placed 0.4 s after the start: a hot cue moves the master
  deck's bar phase and rkbx_link then moves Link's timeline by whole beats, which arrives after the jump (first live
  test, 2026-11-18: hammered hot cues landed 1 or 3 beats off the bar).

Panel: **Deck starts** toggle (`reforce.Phrase.DeckStarts`, on); status "deck N start · phrase P"; a line with each
deck (▶ / ■, up / down, ★ the start in use, ✓ used before, (start) waiting for its fader) and whether rkbx_link and
the MIDI source are there. Log: `phrase: deck N start|hot cue|fader, X beats ago -> phrase line at beat B`.

Tests (tests/test_sync_deckstarts.cpp): a simulated rekordbox (120 Hz frames, buffer-quantized positions): start on
an audible deck, a deck already playing sets nothing, fader down then up, the off-phrase start replaced by the
restart, loops / beat jumps / hot cues (pad before and after the jump, a stale pad), jog nudge, pitch, a fader first
seen down, the crossfader, no beatgrid; datagram and MIDI parsing; the phrase clock keeping a deck origin against
auto. Smoke test against the real DDJ-1000 and a UDP datagram: connected, start committed.

## Pendulum wave (5O.2, Organics kind `pendulums`)

Pendulum k of `Num` swings `Osc + k` times per cycle of `Cyc` bars, so they drift into waves and chaos and line up
exactly on every cycle line; on the phrase clock's bars a 16-bar cycle lines up on the phrase lines. Three views: from
above (a row of bobs and the "snake" through them), from the side (strings), a ring (swinging radially: flowers and
stars). Content: Pendulum Wave, Pendulum Wave (Side), Pendulum Ring.

## Pendulum Double (5O.10, Organics kind `double`, engine/DoublePendulum)

Chaotic double pendulums that start in sync and drift apart over a phrase, then come back together and start again.
`Num` double pendulums are released from one start pose (`Th1`, `Th2`: 120 and 150 degrees from straight down, both
arms raised to one side), each a tiny angle apart in the upper arm. For the first bars they swing as one; then the
chaos (the double pendulum's sensitivity to its start) fans them out into a bloom of diverging arms and tip traces;
over the last bar they are gathered back to the start pose and released again exactly on the next phrase line.

- **The physics.** The standard double pendulum (two point masses on massless rods; lower arm `LRat` x the upper,
  lower bob `MRat` x the upper), integrated with RK4 in fixed steps of 1/48 beat from the cycle line (more substeps
  when a pose or ratio makes the motion quick for that step). Every state is a function of the clock position alone:
  a step is never split by the frame rate, and a frame between steps shows a partial step from the last whole one
  (not kept). So 24, 60 and 144 fps draw exactly the same picture at the same beat, and runs repeat. Without kicks
  the energy stays within about 1e-4 of its range over a 15-bar run.
- **On the tempo.** Time is in beats; g (per beat^2, unit upper arm) is chosen at load so the first swing out and back
  from the start pose (the upper arm's velocity changing sign twice) takes `Prd` beats (2). So the synchronized
  pendulums' first swing lands on beat 2, and a tempo change just plays the same motion faster or slower. (A pose
  balanced near the top would swing back very slowly; g is capped at a simple-pendulum period of `Prd` / 2.)
- **The spread and when the fan opens.** How soon nearby pendulums part depends on the trajectory, so the spread at
  the release is chosen at load: a tiny difference is followed along the reference motion (kicks included,
  renormalized so it stays small, a Lyapunov-style growth) up to `Div` bars, and the spread is set so the outermost
  pendulums' tips are 3 % of the reach from the middle one's by then. Pendulum Double: 1.1e-8 radians between
  neighbors, the fan opening at about bar 5.8 of 16, wide open (tips across the whole reach) from bar 8 or 9.
- **The cycle** (`Cyc` bars, 16; on the phrase-aligned bar clock, so cycles start on phrase lines): released at rest
  from the pose on the line; free (with kicks) until the gather; over the last `Back` beats (4) each arm is eased
  from its free motion to the pose plus the whole turns nearest where it was as the gather began (a smootherstep
  blend, so it slows into place, no unwinding), arriving exactly, at rest, on the next line. The next cycle releases
  from there, so the motion is continuous across the line. A clock jump, a deck start or a phrase re-alignment puts
  it where it belongs on the next frames: a jump within a cycle or into another plays that cycle again from its line,
  at most 12,000 pendulum-steps a frame (a fast-forward over a frame or two; a jump to beat 38 of a 16-pendulum cycle
  catches up in two frames). Fading out from a cycle line (its `PBar` follows the live clock, as for the dragon) the
  pendulums stay gathered at the pose instead of being released into the next cycle.
- **Music.** Kicks (`Kick`, .25 rad / beat): on every beat line after the release, until the gather, each upper arm is
  pushed along its own motion over an eighth of a beat (a smooth function of the state, so the synchronized pendulums
  get the same push and stay together; in the bloom every arm twitches at once). The energy is held at its release
  level (a pull along or against the arm's momentum in proportion to the difference), so the kicks never pump it up:
  a beat after a kick every pendulum is back within .1 of its range. Drops (`SYNC_DROP` rising past .5, once a cycle,
  before the gather): every upper arm is thrown along its motion by `Drop` (2.5 rad / beat) and the energy is held at
  the new, higher level for the rest of the cycle (more chaos, wider arms); everything flashes with the drop. Builds
  (`SYNC_BUILD`): with `BldG` (0..1; 0 by default since Peter 2026-11-26: gathered only in the last bar) the gather
  lengthens to up to (1 + `BldG`) x `Back` (decided once a cycle, `2 Back` beats before the line), so through a
  breakdown the pendulums are drawn together early and hang poised for the release on the line.
- **Drawn** as line art through the OrganicCanvas into the feedback, so arms and tips trail and take the ColorMap:
  each tip's trace over the last `Trl` beats (fading to its tail), the arms (`Arm`), an elbow dot, the tip bob. The
  pendulums' intensities spread over 1 - `Shd` .. 1; layers drawn traces, arms, bobs, each dimmest first, so while
  they swing as one the brightest is the one seen.
- **Content** (Pendulums): **Pendulum Double** (16 from the center, 1.5-beat traces: one pendulum, a flower opening
  around bar 4 (`Div` 4), a chaotic bloom, gathered back to one over the last bar), `PBar` 32 (two cycles) and `SBar`
  16 (the slideshow starts it on a phrase line). Two comparisons, a denser fan of 28 and arms released nearly upright,
  were tried and removed 2026-11-26 (Peter: the plain one as it is). Pendulum Double Row (a row of pivots) and
  Pendulum Double Trace (four with long traces) were removed 2026-11-26 (Peter: the plain one is best).
- **Cost** (Release, per step, at the busiest, in the chaos): Pendulum Double 1,175 segments, 0.015 ms average,
  0.04 ms worst; Row 609 / 0.009 ms; Trace (5 x 8 beats) 1,837 / 0.017 ms; the maximum (32 pendulums, 16-beat traces)
  23,339 segments, 0.21 ms. A jump far into a cycle: about 1.1 ms on each of its catch-up frames. Load (finding g and
  the spread by simulation): about 0.6 ms. Offline at 1920 x 1080, a whole cycle of Pendulum Double, the whole frame:
  CPU p99 0.09 ms, GPU p99 0.5 ms.

Tests: tests/test_engine_double_pendulum.cpp (the small-swing normal modes against (2 -+ sqrt 2) g, energy without
kicks over a whole cycle for three poses / ratios, the first swing taking `Prd` beats; the release at the pose, as one
for three bars, the fan opening between bars 4 and 8.5 and wide open later, the pose exactly at rest on the next line,
a smooth gather; kicks the same for all and holding the energy, a drop's push and its held level; the same frames at
24 / 60 / 144 fps and at 120 / 128 BPM, a jump forward caught up, a jump back, into the next cycle; drops, builds,
variants, junk keys, huge or broken clocks; fading out on the line; cost).

## Kick zoom (5O.3, render/ScenePipeline flow pass)

On every beat the FlowField's source coordinates are scaled by (1 - zoom) and turned about the center (aspect-correct),
with a pulse exp(-age / decay): trails surge outward (and turn) with the kick. The pulse comes from the beat clock when
it is confident (exactly on the grid, with the beat offset), else from the detected onsets (BEAT). Settings
`reforce.Kick.Zoom` (0 = off, the default; .01 = 1 % per frame at the peak), `reforce.Kick.Rotate` (degrees per frame),
`reforce.Kick.DecayMs` (120). At 0 the flow pass runs the old code path, bit for bit (parity tests unchanged).

## Drops (5O.5, sync/DropDetector)

- **Input**: `AudioFrame::low`, the raw amplitude of 20-150 Hz (kick and bass), with no auto-gain.
- **Breakdown**: the low end averaged over the last 4 beats falls below .45 x its usual level (a slow average over full
  stretches). It is an average, not 4 quiet beats in a row, so a breakdown that keeps a kick on the one (2-step
  garage) still counts.
- **Build**: 0..1 over 32 beats of breakdown (`SYNC_BUILD`).
- **Drop**: after at least 8 beats of breakdown, the low end averaged over half a beat comes back 70 % of the way from
  the breakdown's level to the usual one, and above 1.3 x the loudest moment of the breakdown's finished beats (that
  kick on the one is not the drop), with at least 4 beats' worth of energy missing over the last 12 (per beat, 1 - the
  bar ending there against usual, the lower of low end and kick; the kick is the low end's rises within a beat). That
  tells a real drop from a shallow 2-bar dip inside a full section, which is a break (Prodigy "Smack My Bitch Up
  (MGR Mike's Groove)" 2:16.8). With bar lines (Link) it lands on a downbeat: it fires within the first .75 beat of
  a bar, and bass that comes back later in a bar (a pickup on beats 3-4) waits for the next downbeat. From .7 beat into
  a beat the beat's mean so far also counts as the low end (`beatMean`): bass slamming back in on the downbeat is
  there in the mean before the half-beat average catches up after the .75 gate, and without it each loud beat then
  raised the breakdown's loudest moment so the drop never fired (Paul Kalkbrenner "Feed Your Head (Robin Schulz
  Remix)" 4:19.7; .6 and .8 scored worse). Then the detector
  rests 8 beats. `SYNC_DROP` = 1, falling to 1/e over a bar. The phrase clock gets a vote at the drop's bar line
  (ignored while a deck start sets the phrase). An optional kick check (`kickLevel`) made no difference.
- **New hits**: a drop also when hits are newly happening in many bands on the one: in at least 2 of 8 raw band levels
  (`AudioFrame::bands`, 20 Hz-20 kHz), the downbeat's hits (rises) at least 4 x their rate over the 4 bars before
  (without the last 2 beats: a pickup), judged once, .7 beat in, with the low end there, only on 8-bar lines of the
  song's own grid (else of the phrase). Drums, percussion and stabs dropping on a bassline that came in first (Ruso
  "The Word" 0:31.5, 3:08.8). It replaced a hats-only drums path (5-16 kHz), which found the same drops and no more.
  Offline, "bands with new hits" ranks Ruso's drops 1st-3rd of 144 downbeats where the low end ranks them 5th-18th;
  across all reviewed songs the low end alone separates drops best (0.96 vs 0.80), so new hits is a second way to drop,
  not a blend. Which lines (Peter asked for 4-bar, 2026-11-29), by his 43 marks: 4-bar 37 right with 12 false drops
  overall (new hits are common: at four times the downbeats it needs stricter thresholds and then misses Ruso), 8-bar
  37 with 10, 16-bar of the live phrase 37 with 8 but only as right as the deck start's 16-bar guess. 8-bar of the
  song's grid it is: hot cue 1 is on one for 92 % of songs.
- **Energy step** (2026-12-08, Peter: "drops can be 'increases in sonic energy', not just following a breakdown"): a
  drop also on a line when the low end is back to its usual level (`stepLevel` 1.0) from a lower stretch, breakdown or
  not: the last 8 beats averaged at most .6 x usual (`stepFrom`) and now at least 1.5 x that (`stepRatio`). A
  half-energy section or a 1-bar gap into the full groove: Solomun "Around" 2:55.3, Madonna "Like a Prayer" 3:52.3,
  Paul Kalkbrenner "Feed Your Head" 2:46.8, all marked missed by Peter. It fires on the downbeat like the others; it
  cannot ask whether the step lasts (that needs the bars after). Peter's existing labels mark what is a drop, not
  everything he would accept, so the drops it adds on reviewed songs are new drops for him to check, not false ones:
  Orbital "Are We Here" 0:15.3 and 2:31.4, Wiley "Never Be Your Woman" 2:13.3, Nufrequency "Go That Deep" 1:34.2. On
  the 22 reviewed songs: .5 found the same 3 with 1 new drop, .6 the 3 with 4, .7 one more with 16; looking back 4
  beats instead of 8 added many more, 12 found none. Over a long half-energy section the usual level drifts down to it
  (it follows everything above the breakdown level), so a step up after one shorter than about 4 bars counts best.
- **Held for the line at most a bar** (`maxHoldBeats` 4): bass back earlier than the bar before a line is not held
  for it. It was firing there up to 2 bars after the bass came back (The Chemical Brothers "Hey Boy Hey Girl (ARTBAT
  Edit)" 3:48.7 and 4:26.8, Rufus du Sol "Innerbloom (RUMPUS Edit)" 2:40.0: unreviewed songs whose returns land 2 bars
  off the 4-bar grid, which may want a phrase restart).
- **Off the 4-bar lines** (2026-12-08, Peter: "I want to move away from the 4-bar line restriction"; some songs drop
  on odd bars): on any other downbeat, a deep breakdown's unmistakable return drops too: at least 6 beats' worth of
  energy missing (`offLineMissing`) and the low end back above 1.3 x the breakdown's loudest moment
  (`offLineMargin`). The lines do not move. Pretty Pink, Gracie Thunder "Echo" (added with `analyze --add`) drops on
  bars 73, 91, 138 and 156 from hot cue 1, which are exactly where rekordbox's phrase analysis starts a Chorus; the
  4-bar lines found only 156, this finds all four (plus 2:20.2, unmarked). Peter's 22 reviewed songs have every drop
  on a 4-bar line, so they only show the cost: 70 found (71), 14 unconfirmed (12): the Wiley stab at 0:57.5 a bar
  before the drop (marked false) fires and uses up the drop at 0:59.3, and Foals "Late Night" gets 2:59.1 and 5:18.8
  (2 bars before 5:22.7). 8 / 1.6 missed Echo's bar 91; any downbeat at all (`phraseBars` 1) found the same with 21
  unconfirmed. Songs with rekordbox phrases now use those instead (next).
- **rekordbox's phrase starts** (2026-12-09, Peter: "Yes build this"): where a song has trusted rekordbox phrases it
  drops only on its phrase starts, any bar, instead of the 4-bar lines and off-line drops (`DropInput::startsOnly`:
  `gridOrigin` is the bar of the last start passed; hot cue 1 before the first). Peter analyzed his whole library in
  rekordbox with BPM/Grid + Phrase (phrase analysis does not run without BPM/Grid, which re-analyzes the grid), then
  reloaded every grid from djtools: 9604 of 9605 grids came back identical, and the phrases (ANLZ EXT, PSSI) stay. The
  phrases are found on rekordbox's own grid, so `tools/drop_review/rekordbox_phrases.py` writes a song to
  `~/reforce/rekordbox-phrases.json` only when that grid (EXT PQT2) is within 20 ms of djtools' everywhere and every
  phrase start is on a djtools downbeat: 6794 of 9418 songs (2031 had a different grid: BPM, half / double, tempo
  changes, offset; 578 a phrase off the downbeats). Same format as phrases.json (artist, title as rkbx_link reports
  them, starts in seconds, plus rekordbox's names); reforce reads it when it changes (sync/PhraseRestarts) and also
  takes marked phrase restarts as starts. Reviewed songs: 75 of 80 drops (Echo included) are phrase starts, all 5
  others on the two songs whose phrases fail the check (Rachael Starr "Till There Was You": rekordbox's grid up to 80
  ms off; The Prodigy "Smack My Bitch Up"); 52 of them start a "Chorus", most others an "Up". About 1 phrase start in
  6 is a drop, so the starts say where, the low end whether. 72 found (70), 11 unconfirmed (14): Burial "Archangel"
  3:35.6 and Wiley 0:59.3 found, the Wiley stab, Foals 2:59.1 / 5:18.8 and Dusky "Take Me High" 2:51.6 / 3:36.1
  gone; new: Nelly Furtado 2:57.2 and Animal Picnic "XX" 4:15.9 (both phrase starts). Rerun the script after
  analyzing new songs in rekordbox (and reloading their grids from djtools). The visual phrase clock is unchanged.
- **Chorus starts** (2026-12-09, Peter: "I like this chorus idea"): rekordbox names its phrases (High mood: Intro, Up,
  Down, Chorus, Outro; Mid and Low: Intro, Verses, Bridge, Chorus, Outro), and 52 of the 75 of Peter's drops on a phrase
  start are on a Chorus (Up 8, Down 2, Intro 1; Mid songs: Verses 6, Bridge 2, Chorus 2). On a Chorus start the low end
  may drop on a return short of full (`chorusLevel` .85 x usual instead of the step's 1.0), from 8 beats averaging at
  most .8 x usual (`chorusFrom`; the step: .6), at 2 x their average (`chorusRatio`). Without `chorusFrom` every Chorus
  in a full section fired (59 unconfirmed): a kick's half-beat average is well over its bar's. Found: Nelly Furtado
  "Say It Right" 3:35.3; new to check: Orbital "Are We Here" 2:01.3, 3:39.6, 4:32.5, Solomun "Around" 0:15.6 (all
  Chorus starts). Ruso "The Word" 1:34.4 stays missed: its bass never dips (drums arrive), and only a rule with no
  dip at all caught it. The names come with the starts in rekordbox-phrases.json (`kinds`).
- **4-bar lines from the song's own grid**: drops land only on 4-bar lines. All 45 of Peter's reviewed drops are on
  4-bar lines from hot cue 1 (89 % on 8-bar lines, 58 % on 16-bar lines), against 25 % of all bar lines. Live, the
  lines come from the playing song's grid (`DropInput::gridOrigin`): the deck whose start set the phrase (else the
  master deck), its rkbx_link grid beat, which is a multiple of 16 on every 4-bar line from hot cue 1 because djtools
  builds the rekordbox grid back from the start cue in 16-beat steps (all 299 recent songs checked). So they are right
  whichever hot cue a song was started from, through loops and beat jumps, and whether or not a deck start guessed the
  16-bar phrase. Hot cues are on 4-bar lines but only sometimes on 16-bar lines (Peter), so the 16-bar phrase cannot
  be read off them. Without rkbx_link the phrase clock's lines are used. Bass back on a downbeat in the bar before a
  line (a pickup) waits for it; elsewhere it is not a drop. (An option, `offGridMargin`, off, lets an unmistakable drop
  off the lines fire and moves the detector's own lines there; Peter would rather nothing moved them on its own.) This
  alone fixed Wiley "Never Be Your Woman" (the stab at 0:57.5 is mid-phrase; the drop at 0:59.3 is on the line). With
  the lines one bar off from halfway through every song (`drop_review.py score --shift-test`), 7 of 50 drops are lost:
  that is what marked phrase restarts are for (usage.md "Phrase restarts"): they shift the grid's 4-bar lines from
  the marked point on, and move the live phrase when the phrase's deck plays through them.
- Checked 2026-11-29 (read-only, pyrekordbox): rekordbox plays copies of Ableton's audio files that are sample-aligned
  with them (0 ms on all 20 review songs, FLAC / WAV to AIFF included), its grid matches Ableton's within 0.5 ms, its
  beat 1 is always a bar line from the start cue, and hot cue 1 is the start cue to the millisecond. rkbx_link's grid
  beat is the index into rekordbox's grid (rkbx_link src/beatkeeper.rs). Song seconds and grid beats are the same in
  Ableton, rekordbox and rkbx_link.
- **No drop**: a breakdown ends quietly when its last 4 beats average back above the drop level without a drop (a
  short dip, or a return the drop tests rejected), when its last 8 beats average .75 x usual (a lighter section, not a
  breakdown), or after 256 beats (the usual level was too high, e.g. after a much bassier song: it takes the level it
  settled at). Without these the loudness rule could keep a breakdown going forever. A lighter stretch inside a
  breakdown (at least 8 beats above the breakdown line) that goes quiet again starts its level and loudest moment over
  (Chris Lake "Turn off the Lights": an intro at .6, a quiet bar, then the drop at 1:01.5).
- **On a drop: change scenes** (`reforce.Drop.Switch`, off): FlowField, WaveShape and ColorMap cut to their next configs
  over 0.4 s.

Tuning (2026-11-29, Peter: "resume drop detection improvements") with tools/drop_review. The first version used BASS.
BASS is 4 x LEVEL: the whole spectrum after G-Force's per-band auto-gain (7.4 s release), which turns a breakdown's
pads and vocals back up within seconds. So it missed long breakdowns (Caribou "Never Come Back" 1:53-2:23: the low end
~20 dB down, BASS at its usual level) or dropped early inside them. It was tuned on one track (Lose Control).

`tools/drop_review/drop_review.py analyze` runs Peter's 20 most recently played songs through the real Analyzer,
BeatClock (Link fed from the warp-marker grid, as rkbx_link does live) and DropDetector (`reforce-drop-eval`). Each
song starts as if a mix were already playing at its level, as it is live. The labels are downbeats (bars counted from
the start cue) where the low end is back, the downbeat itself loud, after at least 2 bars each below half of that
level; the 2 beats before may be loud (a pickup). A quiet stretch from the song's start is an intro and counts neither
way. Peter's feedback on the review page (`drop_review.py`, http://127.0.0.1:8421: ✓ / ✗ / ? (maybe, neutral) on drops, missed drops,
notes) overrides the labels; it lives in `~/reforce/drops/feedback.json`. On a reviewed song the drops shown when it
was ticked Reviewed count as right unless marked (`seen.json`); a drop a later analysis adds there counts as false until
marked, so the page flags it "new drop" (Show: New drops to check; also All / Unreviewed / Reviewed). Unticking and
ticking Reviewed again takes the drops shown then as the reviewed set. His first notes: Burial "Archangel (Boy
8-Bit Remix)" 0:37 and 2:07 are drops; The Ones "Flawless" 0:51 and 0:59 are not; Zero7 "Home (Ben Watt Remix)"
drops on the downbeat at 3:04.8, not on the pickup at 3:03.9.

| Detector | Found | False | Median time after the downbeat |
|---|---|---|---|
| Low end, first retune (.35, in a row, no loudness rule, no bar gate) | 37 / 45 | 29 | 0.25 beat |
| Low end, bar gate + end level | 42 / 48 | 7 | 0.23 beat |
| Same, scored against Peter's reviews (12 songs) | 44 / 56 | 8 | |
| + missing energy | 44 / 56 | 7 | |
| + drums back, lighter-stretch restart | 48 / 56 | 9 | |
| + phrase lines; new hits replace drums back | 50 / 56 | 8 | |
| + beatMean, maxHoldBeats, energy step (22 reviewed songs, 2026-12-08) | 71 / 76 | 12 (4 new to check) | |
| + off-line drops | 70 / 76 | 14 | |
| + rekordbox phrase starts (2026-12-09) | 72 / 76 | 11 | |
| Now (+ Chorus starts) | 73 / 76 | 15 (4 new to check) | |

Scoring (Peter, 2026-11-29: "where drums kick in, considering it a drop would be fine"): where the drums kick in
(found offline from the high band, like the labels) is neutral, and on a reviewed song so are low-end returns he did
not mark either way. Of his 43 marks (✓, ✗, missed) the detector now gets 37 right.

(Counts against the truth of the time; it changed as labels got stricter and reviews came in.) A reviewed song's truth
is what Peter heard: his ✓ and missed drops plus the drops he was shown and left unmarked (`seen.json`).

Tried 2026-11-29 and dropped: arming a drop on the energy of the previous 12-16 beats instead of a breakdown (with or
without the kick, per beat or per bar): it fixed Wiley's stab and Solomun's half-energy section but lost more real
drops than it fixed; a bar-level rule (the full groove for two bars after a quieter stretch) fit the reviews well but
needs the two bars after the downbeat, which a live detector does not have.

Still wrong (Peter's reviews, after phrase lines and new hits): small bumps deep in a quiet outro (Zero7 "Home" 5:38, 5:53); a bassline arriving before the
drums (Ruso "The Word" 2:53, on an 8-bar line, fires; 1:34.4 is missed); a half-energy section ending in a 1-bar gap (Solomun "Around" 2:55.3) or a shallow breakdown (Nelly
Furtado "Say It Right" 3:35.3).

Tests: tests/test_sync_drop.cpp (steady music and short dips never drop, the build rises, the drop within a beat,
silence never drops, 120 BPM without a clock, the bar gate, a pickup drops on the next downbeat, a kick on the one
through a breakdown, a dip that ends without a drop, a lighter section ends a breakdown, a shallow 2-bar dip is a
break).

## More procedural kinds (5O.4, engine/OrganicKinds)

Small "bodies" drawing through an OrganicCanvas (tree units, the organic's transform, one path); scene keys in
docs/scene-format.md §5.8.

| Kind | Content | Beat use |
|---|---|---|
| `phyllotaxis` | Spiral Galaxy | one seed per 16th (Rate per beat); Spiral Galaxy sweeps the angle once per phrase |
| `harmonograph` | Harmonograph, Harmonograph Rose | frequencies in cycles per bar, so the figure closes on the bar |
| `automaton` | Rule 30 | one row per 8th, scrolling up |
| `life` | Game of Life | one generation per beat, a fresh soup every 16 bars (phrase lines) |
| `lsystem` | (none: Fern and Bush removed 2026-11-22; the kind stays) | one generation per 1-2 bars, each traced in over its first bar |
| `attractor` | Clifford Attractor | parameters glide over 24-40 bars |
| `double` | Pendulum Double | released on the phrase line, swinging as one, fanning out by bar 4, gathered over the last bar; the first swing takes 2 beats; a push along the swing on every beat |
| `dragon` | Dragon Fold, Dragon Rounded | a fold every 2 beats, landing on the line; unfold, hold and refold every 8 bars (Peter 2026-11-23; Dragon Pinwheel, four dragons tail to tail, removed the same day: `Num` stays) |

## Dragon (5O.9, engine/Dragon)

Peter 2026-11-23: "a 'dragon' fractal ... the pattern you get with iterative copies and rotations of 90 degree
angles". The Heighway (paper-folding) dragon: generation n + 1 is generation n plus a copy of it turned 90 degrees
about its end point, so its turns are the regular paper-folding sequence and generation n has 2^n unit segments on
the square lattice (it touches itself only at corners, never along an edge).

- **The fold.** The copy starts folded back onto the curve, like a strip of paper folded in half, and swings open
  about the end point over the last `Swng` (half) of a fold interval, accelerating (angle x s^2) and snapping flat
  at exactly `Angl` (90) degrees **on the fold line** (a beat line with `Fold` 1). Then the next copy waits folded
  until its own swing. The newest copy flashes as it lands (`Flsh`, fading over a beat), or (`Rise`, Dragon Fold; Peter 2026-11-23)
  swings out dim and brightens smoothly once landed, full just as the next fold starts to swing. Dragon Fold (Peter
  2026-11-23, "settle"): one even level for the whole curve (`Shd` 0) and `Setl` .25: a segment's brightness only
  depends on how long ago it landed: a ghost at 1 - `Rise` of the level while it swings, rising past the level to a
  glow (full; the level is 1 / (1 + `Setl`)) just as the next fold starts to swing, then settling back to the level
  over the next fold interval. So at most two halves differ from the level: the newest rising, the one before it
  settling. (Before: the generation shading was relative to the current generation, so every old segment dimmed a
  little with every fold, under the rise; Peter found it weird.) How much the glow shows depends on the ColorMap. Dragon Rounded (Peter 2026-11-23): the same even level (`Shd` 0, `Flsh` 0)
  with only the running band (`Run` .45) over it.
- **Always phrase-aligned** (Peter 2026-11-23: "anything that moves where we are in a dragon phrase should update the
  dragon"). The cycle is a pure function of the phrase-aligned bar clock, so a deck start, a phrase re-alignment, a
  hot cue moving Link's timeline or the lock arriving puts the dragon at the right place in its cycle on the next
  frame. The end follows too: an organic's PBar keeps ending on a phrase line of the live clock
  (`OrganicRun::followBars`; bars left counted as the clock runs, so tempo changes move it, the end snapped every
  frame to the nearest line), and a dragon fading out from a cycle line stays one still segment (`OrganicStep::ending`)
  instead of showing the next cycle's first fold.
- **The cycle** (`Cyc` bars, 4; on the phrase-aligned bar clock, so cycles start on phrase lines): fold k lands on
  beat k x `Fold` of the cycle, up to `Gens` (12: 4096 segments) or as many as fit before the refold; it holds full
  grown; over the last `Back` beats (2) every generation folds back up (smoothly, all the way, newest first) and the
  cycle line itself shows one segment. The content: 8-bar cycles at a fold every 2 beats (Peter 2026-11-23), so Dragon Fold unfolds 12
  generations over 24 beats, holds 4 and refolds over the last 4; two cycles a phrase.
  Each cycle is mirrored and/or turned half way round (seeded), so consecutive dragons differ.
- **The view.** Each generation's chord (start to end) is turned 45 degrees from the last and sqrt 2 longer; with
  `Spin` 0 (default) the view turns with it, so every generation sits the same way, as large as fits (the angle
  that fills a 16:9 frame best, found once at the start: the chord about 11 degrees off horizontal for one dragon).
  So on screen a fold opens like a book: the old half turns one way as the copy swings the other. `Spin` 1 keeps the
  view of the full-grown curve: the old half stands still and only the copy moves, but the young generations sit
  at 45-degree steps and fill less of the frame. The scale moves geometrically from one generation's fit to the
  next's through the swing, but never so far that the swinging copy leaves the frame (its box is larger
  mid-swing): a slight breath on each fold.
- **Intensity.** By the generation a segment was born in (`Shd`): the newest copy brightest, the first segment
  dimmest, so the nested halves of the fold read in the ColorMap. Lines thin as segments shrink on screen (`Thin`
  LWdt per pixel of segment, at most `Wdth`), so the folds stay apart at 4096 segments.
- **Variants.** `Num` 2 (the twindragon), 3 or 4 dragons tail to tail about one point (four tile the plane around
  it), each at its own intensity (`Sprd`; neighbors at least a third of it apart), all folding together (a
  pinwheel), or each `Stag` fold intervals after the last (on the 16ths with `Stag` .25: busier, tried and not used
  in the content). `Rnd` rounds the corners (a quadratic curve through each corner, `Rnd` x the segment back from
  it), so the curve never touches itself and reads as one winding line. `Angl` other than 90 folds at that angle
  (120 makes overlapping lace; not the terdragon, which is a different construction). `Run`: a bright band runs
  along the curve once per bar (the rest dims by up to half to make room). Its place (Peter 2026-11-23) is measured
  along a length that grows smoothly with the unfolding (2^G segments, G the continuous generations), so it never
  jumps when a swinging copy appears or a refold takes one away and slides from the old curve onto the opening copy;
  and it runs from three widths before the start (just after the bar line) to three widths past the end (just before
  the next), so there is one band a bar, never split across the two ends.
- **Drops and breakdowns.** A drop (`SYNC_DROP` rising past .5) collapses it to one segment and bursts every
  generation open within `Brst` beats (1), fastest at first, everything flashing with the drop; it then stays open
  until the refold. In a breakdown (`SYNC_BUILD`) the flap trembles as it swings (up to 9 degrees x build, six times
  a beat), still landing exactly on the line.
- **Cost.** The points are made once for the last generation (with a fixed angle every generation is a prefix of the
  next), so a frame turns only the moving half and fits the view; the schedule is a pure function of the clock, so a
  jump of any size costs one frame. At most 16,384 segments (Num x 2^Gens), 2 per segment more with `Rnd`. Release,
  per step: 14 generations (16,384 segments) 0.18 ms; four dragons at 12 0.18 ms; four rounded at 12 (32,764) 0.33
  ms; offline at 1920 x 1080 the whole frame's GPU time stays about 2 ms at most.

Tests: tests/test_engine_dragon.cpp (the turns against the paper-folding sequence, 2^n unit lattice segments, the
end at (1 - i)^n, prefixes, no edge twice; every fold landing on its line, the swing, hold and refold; the copy at
90 degrees just before the line; the frame fit; determinism and a 4e9-beat jump; drops; variants, junk keys, huge
or broken clocks; cost).

## GPU kinds (5O.6, render/FieldPipeline)

Peter 2026-11-18: "build these". Not line segments: each live one draws into its own frame-sized RG8 texture
(premultiplied luminance, alpha) that the sprite pass composites like a solid, so it gets Pen, `Flag`, the fade
envelope and trails. Slots = `reforce.Object.MaxLive` + 1 (the spare for a crossfade), allocated at startup.

- **ripples** (removed 2026-11-26, Peter: he prefers Rain Pool, the rain object's floor of water): the wave
  equation on a grid with a drop on the beat; the kind, its GPU passes and Ripples Kick / Pond / Ring are gone.
- **julia**: one pass per frame, smooth escape-time shading; the set is dark. Content: Julia Drift (c runs once per
  phrase along the outside of the Mandelbrot set's main cardioid: always connected, so never dust), Julia Pulse
  (San Marco, swelling on every beat), Julia Bands (escape-count bands flowing in once per beat).

- **mandel** (Peter 2026-11-22: "does a mandelbrot somehow cool ... zooming in is the usual cool thing"): an endless
  Mandelbrot zoom on the beat clock (engine/MandelDive). Each dive (`Dive` bars, 16 = a phrase) heads for a target on
  the set's edge in a seeded order, the magnification doubling every `Dbl` beats (2: about 2^30 by the end of a
  phrase), easing in over the first beat and softly capped at `Deep`; over the last `Out` beats (4) it rushes back
  out to the whole set, so the phrase line itself is seamless and the next dive starts from the same overview. The
  view center slides from the overview's center to the target as it zooms (T + (H - T) 2^(-1.5 depth)). Beats: the
  escape-count bands flow inward one band per beat; started mid-dive (by hand; from the slideshow the configs' `SBar`
  waits for a dive line) it starts from the whole set and catches up at `Ent` doublings a beat; every beat line surges the zoom in by `Kick` doublings, relaxing
  over the beat; a drop (SYNC_DROP) pulls out by `Drop` doublings with an 80 ms attack, then follows the drop's decay
  over the bar and the dive resumes; the content turns the view slowly over the phrase (`Rot`).
  Endings (Peter 2026-11-22: no more zooms into the "cross points"; minis "sound awesome if you can check what the
  compute is"; more variety): 14 targets of four kinds (MandelKind), which take turns, never the same kind twice in a
  row; each kind's targets in a seeded order. The sequence is shared by the whole process, so the next Mandelbrot
  object carries on with the next dive (another kind) instead of starting over.
  - Spiral (5): seahorse-valley Misiurewicz points with 2, 3, 4 and 5 arms (M(28,2), M(20,3), M(20,4), M(20,5)) and a
    swirl in the period-5 bulb's valley (M(12,4)); spirals all the way down.
  - Lace (2): elephant-valley Misiurewicz points M(13,3), M(12,2).
  - Mini (4): a mini-Mandelbrot filling the frame like the whole set at the start, turned upright over the last 10
    doublings: on the west antenna (period 13, 2^20, spiky antenna crown), in elephant valley (p19, 2^19, lace
    around it), by the snowflake branch (p20, 2^19), south (p49, 2^31.5, a ring of fine teeth).
  - Decor (3): the ring of Julia-like decorations a dive passes on its way to a deep mini, ending about half way down
    (in log) centered on the mini: a swirl ring (p112 mini, 2^23), a spiral ring (p49, 2^27), a star (p32, 2^24).
  Misiurewicz points (the boundary passes through each and looks the same at every depth) by Newton in 50 digits
  from random seeds per valley, exact (k, p) checked; the branch points (top M(4,1), west antenna M(3,1), period-3
  bulb M(10,2), south dendrite M(7,1)) dropped. Minis: the period a small box near a Misiurewicz point first
  surrounds 0, the nucleus by Newton (f^p(0) = 0), the size by the estimate 1 / (b l^2); distorted ones (elephant
  p15, double spiral p54) dropped, and the seahorse p936 at 2^27 (45 x 936 iterations a pixel: 236 ms).
  Iterations follow the target: on the way a fit of the 99.5th percentile escape count over the dive's frames
  (itA + itB depth, numpy) x `Itk` (1.5), at least `Iter`; landing on a mini they ramp to 45 x its period (the
  99th percentile around a framed mini: about 14 % of the frame is inside, the outside's median 6 x period), on a
  decoration 10 x. The inside of a mini: the shader maps each pixel into the mini's own coordinates
  (w = (c - nucleus) / size) and skips the main cardioid and period-2 bulb (shrunk 10 %), about 85 % of the inside,
  with no false insides against the CPU (render test, every mini, upright and turned); 33-40 % less GPU time
  (`Aff` 0 turns it off). Tried and not worth it: derivative / periodicity interior tests (catch an inside pixel only
  after ~37-53 periods), series approximation (the deltas stop being linear within one period).
  Precision: float32 pixelates past ~2^17 (at 2^30 the whole frame is one float: one flat color). Two deep paths,
  both checked against a CPU double reference (the render test at 2^30, by hand at 2^33, 2^38, 2^44: > 99.9 % of
  pixels shaded the same, except double-float at 2^44, 97 %):
  double-float (float2 hi + lo, two-sum / fma two-product, ~48 bits, its own library compiled without fast math),
  and perturbation (the view center's orbit in double on the CPU each frame, each pixel iterating only its float
  difference e' = 2 Z e + e^2 + dc, rebasing to the reference's start when |z| < |e|: no glitches, one reference).
  The default (`Prec` 0) is float32 to 2^12, perturbation beyond; both stay clean to ~2^40 (the double center is
  the limit; df64 starts to drift at 2^44, perturbation holds). Shading comes from the distance estimate in pixels,
  so it looks the same at every depth. Content (Peter's 2026-11-22 review): one config, Mandelbrot Dive: one dive of `Dive` bars (32; PBar="Dive", so
  that one number sets the length), paced (Dbl 0) to 2^32 just before 4 bars out; from the slideshow it starts on a
  phrase line (SBar 16). (Mandelbrot Abyss, a slower deeper variant, was folded into it.)
  GPU cost at 1920x1080 (M4 Pro, headless render, whole frame, held at the ending; budget 10 ms): spirals 1.6-8.0 ms
  (the double spiral the most), lace 1.1-1.3, minis 2.4 (p13) / 4.0 (p19) / 3.6 (p20) / 9.0 (p49) ms (without the
  affine test 4.0 / 6.0 / 5.8 / 13.3), decorations 8.9 (p112 ring) / 2.6 / 1.7 ms. Not kept: minis p24 4.5, p32
  5.7, p35 6.0 (look like p20), p112 27.8 ms (Res .75 14.7, .5 7.2). First measured (Peter 2026-11-22): float32
  2.5 ms on the double spiral (wrong past 2^17), double-float 21 ms, perturbation 10 ms.

GPU cost at 1920x1080: about 1 ms a frame for one live ripple or Julia (Apple silicon, measured in the headless
render). Tests: tests/test_render_fields.cpp (a ring's speed, stability, decay, reset; the Julia set dark and its
edge lit; the Mandelbrot dark inside and shaded like a CPU reference at depth 0 and 2^30 in double-float and
perturbation, float32 flat there), tests/test_engine_organics.cpp (drops on the beat lines, DX / DY placement, Julia
keys), tests/test_engine_mandel.cpp (depth on the beat clock, the rush out and the reset on the dive line, kicks,
drops, the seeded target order, keys, junk).

## Groups (5O.7)

Peter 2026-11-18: organics grouped by theme, browsable and selectable by theme. Each group is a category
(content/Categories/Object) with a theme of its own, `Objects: <group>` (CategoryExpr "+<group>", an organic every
~30 s). The library API gives the organic layer `groups` [{name, theme}]; the Objects card lists the configs under
group headings, its dropdown shows one group, and **▶ Play <group>** sets that theme (pressed again: back to
Organics). The general library dropdowns stay theme-free.

## Not done

Tempo-scaled time for scenes written "at 120 BPM".
