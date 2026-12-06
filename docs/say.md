# Messages to the guests

Type a message in the control panel and it shows over the output (window and Syphon): as big type in the middle of
the picture, or as a speech bubble beside the DJ's head that follows them around. Prototype, 2026-12-05.

Control panel: the message bar at the top, stuck under the favorites (always there while scrolling): type, Enter
shows it, Esc clears it; Show as (big text / over my head), how long, Show, Clear, and what shows now. The text box offers the
quick messages as suggestions. The **Message to guests** fold (below Lyrics) has the rest: size and the quick
messages as buttons.

## Big text

Bold white type, 96 px at 1080 p (Size %), wrapped to at most three centered lines (about 22 characters a line; a line
still too wide gets smaller type). It pops in with a little overshoot, pulses slightly on each beat while the beat clock
runs, and fades out over half a second. A soft dark shadow (as the dancers' name tags) keeps it readable on bright
pictures. Emoji are drawn white, as shapes (the text layout is a coverage mask).

## Bubble over the head

The guests' speech bubble (dark, rounded, outlined; emoji in color), 48 px type, wrapped at 600 px. It needs the
[camera backdrop](backdrop.md) and [Body tracking](body.md): while this style is picked the tracker also runs the 2D
pose, and the head comes from its face joints (`engine::say::headFrom`: the middle of the nose, eyes and ears; the
head's width from the ears, the eyes or nose-to-neck, whichever is there; its top 0.65 of a width above the eyes).

- The bubble sits above the head, off to one side, its tail leaning in to point at the top of the head. It stays on
  its side while it fits there and flips when the head gets too near that edge.
- With no room above the head (a head near the top of the frame) it goes beside the head, level with its top.
- The tail's tip follows the head with a critically damped spring (~0.2 s), on top of the pose's own one-euro
  smoothing, so it floats with you rather than jittering.
- No head (tracking off, nobody in view, the pose lost): the message shows big instead, crossfading over 0.3 s when
  the head comes or goes. The panel's status line says which.

## How long

30 s by default (Peter 2026-12-05), picked in the bar: 10 s .. 2 min, until cleared, or `auto` (5 s + 0.08 s a
character, at most 20 s). A new message replaces the one
showing at once.

## Settings and commands

| | Command (`beatset`) | Saved as | Default |
|---|---|---|---|
| The message ("" clears it), at most 280 bytes | `say` | not saved | |
| Show as | `saystyle` big / head | `reforce.Say.Style` | big |
| How long | `saytime` 3..120 s / hold / auto | `reforce.Say.Time` | 30 |
| Size | `saysize` 25..300 % | `reforce.Say.Size` | 100 |

e.g. `POST /api/command {"action":"beatset","key":"say","value":"Thanks for coming! 💖"}`, or offline
`--command 2=beatset:say:Hello`. Every message is logged ("message to guests: ...").

Drawn over the finished frame after the lyrics, under the now-playing text (`Visualizer::encodeSay`); never in the room
lights' picture. Code: `engine/Say` (wrapping, timing, the head, the bubble's side; tests/test_engine_say.cpp),
`render/TextOverlay` (`TextBlockSpec::center`, `TextBlockSpec::tail`).

## Ideas not built yet

- Show it on the guests' /dance page too (the Worker passes it on), so phone viewers can read it at their own pace.
- Reply to a guest: their message in the panel with a Reply button; the bubble starts "@Name".
- Auto welcome: "Welcome, Name!" from the DJ's head when a guest checks in (opt-in).
- Typing live: the bubble shows letters as they are typed (a "…" bubble while typing).
- Bubble look options: beat-bounce, a shout style (spiky outline, bigger) for one-word hype ("DROP!").
