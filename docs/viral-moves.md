# Viral moves: guest-requested special dances (PLAN draft, phase 2 design)

Stream guests can ask their dancer to do a well-known viral dance. The moves are made from videos with
`tools/video_import` (see its README) into a **private** moves file that is never committed: reforce only loads it
when it is there. Phase 1 (done, 2026-11-27) is the importer and a private library; this is the design for phase 2,
not built yet. Decisions so far (Peter, 2026-11-27): private use only; named choreographies are fine; no
choreographer credit on screen; only guests trigger them, from a "Viral" menu on the /dance page; the page never
shows the dance itself; MediaPipe for now, the library rebuilt with better pose estimators later.

## Loading: a private extra moves file

- `reforce.Dancer.ExtraMoves` (settings.json, a path or a list of paths; default
  `~/reforce/viral/viral.moves`): loaded after `aist.moves` / `aist_floor.moves` **only if the file exists**; a missing
  or broken file is a line in the log, never an error. Same RFMOVES2 format, same `loadClips` (it already appends).
- Never in `content/`, so a public checkout or install has none, and `scripts/install-app.sh` doesn't copy it.

## A "viral" move kind the choreographer never picks

- The kind byte gets bit 1 = **viral** (bit 0 routine, bits 4-5 floor tier stay as they are). `ClipInfo::viral`.
  The importer already writes kind 2 and genre `VI`.
- `loadClips` keeps viral clips out of `moveLibrary()`'s pickable set: not in any style, never chosen by the
  choreographer, the drop picker, watching or the move browser (`dancetry` can still play one by id or label, for
  testing). A separate list `viralMoves()` gives id, label, beats, loop / one-shot.
- One-shots (`loop` false in the manifest; needs a bit in the file too: bit 2 = one-shot) play once; loops play
  their length once per request (a 16-beat dance: 4 bars), optionally twice for short ones (under 4 bars).

## A guest's request: `viral:<id>`

Reuses the guest-triggered request plumbing being added for "Break it down (32 bars)" (another change, in flight):
the service queues a request per guest, reforce receives it in the poll answer, acts on it once (by sequence number)
and can answer "done". Phase 2 adds the request value `viral:<id>` (`id` = the manifest id, e.g. lowercase letters).

- reforce ignores an id it doesn't have (an old page, a stale list) and a guest who isn't on stage.
- Rate: one viral request in flight per guest; a new one replaces a waiting one; at most one every 2 minutes per
  guest (service side, and reforce keeps its own cooldown so a bad service can't spam).
- `beatset dancerviral GUEST_ID|NAME:ID` does the same by hand (testing, or Peter from the panel later).

## How the guest's dancer performs it

- The request waits for the dancer's **next 8-bar point** (the phrase grid routines already use: bar 1 or 9), so
  the dance starts on a phrase line like a routine. A drop on the way doesn't cancel it; the dance takes the drop's
  place if it lands there.
- The dancer stops mingling steps (walking off), turns to face the audience (as the stage does for watching), plays
  the move from its bar 1 to its end, then picks up its normal choreography on the next 4-bar line. Partners keep
  dancing around them (no crew moment for now).
- Other guests' dancers aren't affected. Two guests asking for the same dance at once start together on the same
  phrase line if they're within a few seconds of each other (a free "crew" moment, cheap: same start bar).
- Tempo: a move is per beat, so it plays at the stream's tempo; the move's source BPM is informational.

## The list of dances on the /dance page, without exposing the moves

- reforce sends **only ids and names** (no motion, no sources) to the service, in its poll:
  `GET .../api/checkins?...&viral=1` with a header or, simpler, a small `PUT /api/viral` with
  `[{"id": "...", "name": "..."}]` when the list changes (startup, the file changed). The service stores it and the
  page shows it while the stream is live; offline, the menu is hidden. The names are just text; the moves never leave
  the Mac.
- Alternative: a static list in the Worker's config (simpler, but it drifts from what reforce has). Recommended: reforce
  publishes it, so the page only offers what will actually play.

## The mystery preview on the page

The page's preview dancer must never show the wrong dance (or any dance) for a viral request. Timing is unknown on the
page (the dance starts on the next 8-bar point on stream, and the stream is delayed), so no countdown either.

Recommended: **the curtain**. When the guest taps a dance, the preview dancer stops, takes a small bow, and a velvet
curtain closes over the preview with the dance's name on it ("Coming up on stream: <name>") and a gentle sparkle
around the edge; under it, "Watch the stream". The curtain stays until reforce reports the request done (or two
minutes pass), then opens on the dancer doing their usual moves again. Simple to draw in the existing preview canvas
(two cloth panels), reads instantly as "something is about to happen", and never needs to know the dance.

Fallbacks considered: the dancer turns its back and waits (reads as "sulking"), a spinning "?" (cheap), a shadow
silhouette (still shows motion: risky).

## Tests (when built)

Extra moves loaded only when present; a broken file only logs; viral clips never in the choreographer / drop / watch
/ browser picks over thousands of bars; a request starts on the next 8-bar point and ends on a 4-bar line; unknown
ids and off-stage guests ignored; cooldown; the published list has ids and names only.
