# Stream guests

Viewers of a live stream can join the dance floor as dancers with their own name tag. They sign up on a web page
(a name and a dancer look); saving it or tapping "I'm here" while the stream is live checks them in. reforce polls
a small **guest service** for those check-ins and brings each guest on stage for `reforce.Guests.Minutes`.

reforce contains only the client side. You run the guest service yourself, anywhere that serves HTTPS: the protocol
below is all reforce needs. (The maintainer's is a Cloudflare Worker with a sign-up page that makes a dancer look
from a photo; it is a separate project.)

## Settings

| Setting | Default | |
|---|---|---|
| `reforce.Guests.Enabled` | 0 | poll the guest service (also the Dancers card) |
| `reforce.Guests.Url` | (none) | the service's base URL, e.g. `https://guests.example.com`; nothing is polled until it is set |
| `reforce.Guests.Key` | (none) | a read key, sent as `Authorization: Bearer KEY` (keep it private) |
| `reforce.Guests.Minutes` | 30 | how long a guest stays on stage |
| `reforce.Guests.Blocked` | (none) | guest ids never put on stage |
| `reforce.Guests.Qr` | 0 | the QR code to the guest page (djpeterhenry.com/dance) in the upper left corner (Dancers card, Stage: **QR code**, `beatset guestqr on|off`) |

```sh
reforce --write-setting "reforce.Guests.Url=https://guests.example.com" \
        --write-setting "reforce.Guests.Key=$(openssl rand -hex 24)" \
        --write-setting "reforce.Guests.Enabled=1"
```

Only the live instance polls: never offline (`--deterministic`) or in a `--background` test copy. Every guest's
latest dancer is also kept on this Mac (`~/Library/Application Support/reforce/Guests/`), so past guests can be
brought back from the Dancers card.

**After a restart** (2026-11-27): the live instance keeps who is on the floor and when each one's stay ends in
`guests-floor.txt` next to settings.json, and brings them back when it starts again with the time they had left
(guests brought on by hand: until cleared, if reforce was gone at most 10 minutes). Blocked guests and those whose
time ran out stay away.

## Protocol

reforce polls every second:

```
GET {reforce.Guests.Url}/api/checkins?after=SEQ&msgAfter=SEQ&reqAfter=SEQ&floor=ID,ID&bust=ID:STATE:S,...&vip=ID:STATE[:N],...&minutes=M
Authorization: Bearer {reforce.Guests.Key}        (only when the key is set)
User-Agent: reforce
```

`after`, `msgAfter` and `reqAfter` are the highest check-in, message and request sequence numbers reforce has already
handed over (`-1` at first). `floor` lists the ids of the guests on stage now (empty when nobody is); a service can show them on its
page (the maintainer's lists them so guests can pick someone to dance with). `bust` (2026-11-27) says where each
guest's "Bust a move" stands, so the service can show it on the guest's page: one `ID:STATE:S` per guest on stage
that has one (comma-separated; a guest without one is left out, so it is empty most of the time, but always sent):
`STATE` `wait` (asked, waiting for the next 8-bar point), `room` (an 8-bar point came without room to go down: put
off to the next one while the crowd makes room) or `on` (busting); `S`: whole seconds until it starts (`wait`,
`room`) or ends (`on`), left out (`ID:wait`) for the moment it is asked and not yet planned. A guest gone from the
list after `on`: it ended (or they left the floor). The seconds count down from poll to poll, so a service should
store only changes (the maintainer's keeps the state and the time it starts / ends, written again only when the state
changes or that time moves by 3 s or more: on a tempo change or a bust put off for room). A service that doesn't know
`bust` ignores it; one that does can tell an older reforce by its missing `bust`. `vip` (2026-12-03) the same for the
VIP section: one entry per guest in it or waiting for it (always sent, empty too): `ID:in` (inside, or going through
the gate), `ID:line:N` (in the line at the rope, `N` their place from 1) or `ID:full:N` (the VIP is full: the bouncer
keeps the rope closed; `N` their place counting the line, so the first while nobody else waits is `full:1`). It
changes only when someone moves, so a service can store it as sent when it differs (the maintainer's does, and its
page says "The VIP is full right now: you're next in line"). reforce remembers them per URL (`guests-seen.txt` next to settings.json), so a restart never brings the
same check-in twice. The service answers `200` with JSON:

```json
{
  "seq": 42,
  "checkins": [
    { "seq": 41, "id": "g7f3", "name": "Sam", "dancer": { "Style": "house", "HairStyle": "afro", "Skin": "#5a3825", "Top": "#e04a2f" }, "minutes": 60 }
  ],
  "msgSeq": 9,
  "messages": [
    { "seq": 9, "id": "g7f3", "name": "Sam", "text": "hello from Berlin!" }
  ],
  "social": [
    { "id": "g7f3", "vibe": "crew", "with": "", "vip": true },
    { "id": "a91c", "vibe": "mingle", "with": "g7f3" }
  ],
  "reqSeq": 5,
  "requests": [
    { "seq": 5, "id": "g7f3", "kind": "bust" }
  ]
}
```

- Families (2026-12-17): a check-in may carry `"family": "ID"` (lowercase hex, up to 32): the family the guest
  belongs to, the id of the guest who signed up and added the others (their own check-ins carry it too). reforce
  writes it into the dancer (`Family=`), so family members on stage dance together (each follows the family's anchor:
  the one whose id it is, else the first grown-up on stage) with the children at the front of the group, Past guests'
  Bring on brings the whole family, and on a drop a child (`Age` 1-8) may ride on a grown-up of theirs (at most every
  2 minutes per family; docs/dancers-design.md "Shoulder ride"). A child's dancer has `Age` (years, 1..16) among its
  keys.
- `seq` / `msgSeq`: the newest sequence numbers the service has. If one is lower than what reforce has seen, the
  service was reset and reforce starts over.
- `checkins`: check-ins with `seq > after`, oldest first. Return the recent ones only (the maintainer's service
  checks guests in only while reforce is live and returns the last 5 minutes, so nobody walks on after they've gone;
  every save of a dancer while live is a check-in too). `id` is stable per guest (a guest already on stage who checks
  in again is not doubled). `name` is the name tag (up to 48 characters are used).
  `dancer` holds dancer scene file keys (docs/scene-format.md, "Dancer"): letters-only keys, string, number or boolean
  values, up to 64 characters each; `Name`, `Meta`, `Vers` and `Random` are ignored. An unknown value falls back to
  the default, so a service may offer only some of the keys. A check-in for a guest already on stage changes their
  dancer in place to the look it carries (name, clothes, style) and starts their stay over from now: a service
  can send one when a guest edits their dancer while dancing. `minutes` (optional, 2026-11-27): how long the guest
  wants to stay, picked on the guest page (1 to 240 used); without it, `reforce.Guests.Minutes`. reforce sends that
  setting with every poll as `&minutes=M`, so a page can show it as the usual stay. `"session": true` (optional): the
  guest stays until the end of the stream (until reforce quits or Clear; back after a restart like those brought on
  by hand).
- `messages` (optional): speech bubbles over a guest's dancer, `seq > msgAfter`, oldest first; keep them short-lived
  (the maintainer's: 2 minutes). Up to 1024 characters of `text` are shown.

Any other status counts as an error and shows in the Dancers card (a `401` or `403` names the key). The service may
treat reforce's polls as "the stream is live", as the maintainer's sign-up page does.
- `requests` (optional, 2026-11-27): one-off requests from guests, `seq > reqAfter`, oldest first; keep them
  short-lived (the maintainer's: 2 minutes); a service may rate-limit them per guest (the maintainer's: no limit for
  now, only for a guest on the floor while live). `kind` `bust`: the page's "Bust a move" (Peter, 2026-11-27; the same button on the Dancers card): from their next 8-bar point
  their dancer does two whole break routines with floor work in them (32 bars), whatever their style, then their own
  moves again (docs/dancers-design.md "Floor moves by default, and bust a move"). reforce ignores a request for a
  guest who isn't on stage, one for a guest whose bust is already coming up or on, and kinds it doesn't know (the
  polls' `bust` shows what came of it); a service without requests just doesn't send them. `kind` `heart` (Peter,
  2026-11-28: viewers' hearts as bubble hearts; since 2026-12-05 small gems): three hearts float up on stream for
  each heart sent, 0.3 s apart (Peter 2026-12-03; the drone looks at the first); from just above the guest's dancer's
  head when they are on stage, else from the lower right corner, over whatever the Objects show. Each is logged
  (who, when, the song playing) for the favorites bar's ♡ list (Peter 2026-12-07: hearts missed live; docs/usage.md). What they are is the
  Dancers card's **Guests' hearts** (`reforce.Guests.HeartStyle`, `beatset heartstyle gem|soap|random`, gem to start; **Random**, Peter 2026-12-06: each send is all gems or all
  soap hearts, a coin toss):
  - **Gems** (Peter 2026-12-05: "Send a heart" sends a small ruby heart, a VIP's a diamond): faceted ruby hearts,
    each about a soap heart's size, turning and sparkling as they rise (the visuals bent and colored through them),
    swelling lub-dub on every beat and lighting up on a drop. A guest in the VIP (they asked on the page, or the
    card's VIP put their dancer in) sends diamond hearts. After 24 beats a gem starts fading out on a beat line,
    rising a little quicker and a little smaller, gone in 1.2 s (a gem doesn't pop), or it floats out of the top.
  - **Soap bubbles** (as before): soap-bubble hearts that pop on a beat line after 24 beats or float out of the top.

  Hearts also fill the **heart meter** (Peter 2026-12-09; dancers-design.md "The heart meter"): enough of them from a
  few guests in a short time bring the mirror ball or the drone. It is all on stream: the page and the service need no
  change for it.

  A drop never takes them early (Peter 2026-11-30), and they fade with Hide dancers (2026-12-01; at most 40 at once of
  each; more are dropped until some go). The request is still `heart` either way: the page and the service need no
  change. The hearts are in the stage's 3D
  space (Peter 2026-11-28): one starts at its dancer's depth and size on screen and drifts slowly towards the camera as
  it rises, growing as it comes (in perspective); it is drawn after the dancers, hidden pixel by pixel where a dancer is
  nearer the camera (a soap heart's halves at the heart's middle distance), and casts a faint soft shadow on the floor (a gem's fading with it). Any guest may send one (on the floor
  or not; not a blocked guest); the maintainer's service takes them only while live, one per 0.5 s per guest (`POST
  /api/heart {token}`; the page's "Send a heart"). The Dancers card's heart button and `beatset danceheart` do the same. `kind` `leave` (Peter,
  2026-12-02: guests can choose to leave the floor, the page doesn't encourage it): their dancer waves and walks off,
  as the Dancers card's Send off (ignored for a guest not on stage); a later check-in brings them back. The
  maintainer's service takes it only from a guest on the floor while live (`POST /api/leave {token}`; the page's
  small "Leave the floor" link). `kind` `bottle:SPIRIT` (Peter 2026-12-09, bottle service; `SPIRIT` `vodka`,
  `tequila` or `scotch`; plain `bottle`, or a spirit reforce doesn't know, is vodka): two servers bring that bottle
  out, one with a sparkler, and set it on a table in the VIP's corner, where it stays 5 minutes (docs/dancers-design.md
  "Bottle service"); only for a guest whose dancer is inside the VIP (the polls' `vip` says `ID:in`), ignored otherwise.
  Orders while one is served wait their turn (at most 3; more are dropped). The maintainer's service takes it only from
  a guest in the VIP while live, one per 60 s per guest (`POST /api/bottle {token, spirit}`; the page's "Bottle
  service" buttons). `reqSeq`:
  as `seq` (lower than reforce has seen: the service was reset). reforce remembers `reqAfter` with the others.
- `social` (optional): how the guests on the floor (and those arriving) want to dance; when present, it replaces what
  reforce had, so send every guest that has a setting. `vibe`: `solo` (dances alone: never joins anyone, and nobody
  joins them), `mingle` (the default: like every other dancer; since 2026-11-27 every dancer, guest or generated, has
  the same personality, no hidden differences) or `crew` (always with others: joins the biggest group anywhere on the
  floor and stays). `with`: the id of a guest on stage to dance with: their dancer walks over to that guest (or the
  group they are in) and stays with them, following when they move on; with a `solo` guest they dance close by,
  watching. Unknown vibes count as `mingle`; a `with` not on stage is ignored. `vip` (optional, since 2026-12-03):
  true when the guest wants to be in the VIP section (a roped-off corner at the front left with a bouncer at its gate;
  docs/dancers-design.md "VIP section"): their dancer walks to the rope and the bouncer lets them in; false or absent,
  out (back through the gate). A guest arriving with it pops in inside. A `with` across the ropes is ignored. The
  maintainer's service takes it from a guest on the floor while live (`POST /api/vip {token, vip}`; the page's "Go VIP"
  button) and clears it when they leave the floor or check in fresh.

## Families (the maintainer's service, 2026-12-17)

Peter: "a way for guest dancers to add multiple family members from one login ... their wife and children".
Each family member is an ordinary guest (own id, token, dancer, stay, social, hearts, Bust a move); the `family`
table links them to the login that added them. The page keeps the login's token and gets the members' tokens from
`GET /api/family?token=` (only the login's own token gets them); a chip per person picks who the page acts for, and
"Bring everyone" checks them all in. `POST /api/family/add {token, name, dancer}` (at most 8 besides the login; while
live and the family is on the floor the new member comes on too), `POST /api/family/remove {token, id}` (their dancer
leaves). "Been here before?" lists a family's names and brings the members back with the login ("That's us").

Age (the child's size) is only asked for a child (Peter 2026-12-17: "Age should only apply to children, no asking
Adults to supply their age"): adding someone, the page asks grown-up or child, and only for a child how old (1 to 16).
The editor shows Age only for a child, who can also be "all grown up". The photo look never sets it.

A family goes in and out of the VIP together (Peter 2026-12-17): `/api/vip` sets the same for the family's others on
the floor, and reforce's panel VIP toggle (`beatset dancevip`) moves everyone of theirs on stage. Children (`Age`) get
no bottle service: the page hides it, `/api/bottle` refuses them (403), and reforce ignores a child's order.

The family can take a break (Peter 2026-12-17: "go back to dancing alone while still preserving the family dancers
for later"): a switch on the login's page, `POST /api/family/on {token, on}`, kept in the `family_off` table. Off: the
members on the floor leave, their chips and "Bring everyone" are hidden, a member's check-in is refused, and nobody's
check-in carries `family` (so reforce's Bring on brings only the one picked). The members stay saved. On again while
the login is on the floor: the members come on too. Adding someone turns the family back on.

## Testing

`reforce --background --guests-url URL [--guests-key KEY]` polls a test service (e.g. one running on this Mac at
`http://127.0.0.1:8787`) even from a background test copy, without disturbing a live reforce: guests on, nothing
remembered (no `guests-seen.txt`) and no past guests saved. Add `--dancer-test house,pop` for a few generated dancers
around them.
