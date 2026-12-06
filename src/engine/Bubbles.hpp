#pragma once
// reforce extension (docs/3d-design.md "Bubbles", Peter 2026-11-26): the CPU side of the bubbles object
// (Mesh="bubbles"). The GPU side (the thin-film optics) is render/BubblePipeline.
//
// Soap bubbles drifting over the visuals. Each bubble is a thin spherical shell: it drifts on smooth air currents
// (the curl of seeded value noise, so the flow has no sources or sinks) and rises gently, wobbles in its low-order shape
// modes (n = 2 and 3, damped oscillators kicked by the air, by contacts and by a build's tremble), bounces softly off
// the others, or sticks to one in a cluster with a flat shared wall (two touching bubbles settle where their films meet
// at 120 degrees: centers sqrt(r1^2 + r2^2 - r1 r2) apart). New bubbles are blown in from a seeded source (Src: a wand,
// the bottom edge, anywhere in the air, or a wand just off one side of the frame or each side), inflating as they come.
//
// Hearts (Hart = 1, Peter 2026-11-28): bubbles are blown in bonded pairs, and each pair is drawn as one heart: two
// round lobes sharing the flat wall, each film drawn out to a point below the wall (render/BubblePipeline). A soft
// spring keeps the pair nearly upright (a little sway), a heart's bubbles never stick to others, and they pop together.
//
// Kinds (Kind, Peter 2026-11-28): soap (the bubbles above) or ruby (a faceted ruby glass heart, usually one: it drifts
// and turns slowly, beats lub-dub on every beat and flares on a drop; never pops; render/BubblePipeline traces the
// visuals through it). (Foil heart balloons and paper heart confetti were tried the same day and removed, Peter.)
//
// Pops land exactly on beat lines and are planned on the beat clock a beat ahead: on beat line k the victims for line
// k + 4 are picked (the oldest first, seeded), their film drains towards black from the top over that beat ("doom"),
// and on line k + 4 the film tears from one point; the hole's rim runs round the shell in kPopSeconds and throws a
// faint spray of droplets. A drop (SYNC_DROP rising past .5) pops many at once on the next beat line and blows a
// burst in; a build (SYNC_BUILD) blows more in and makes them tremble; early in a breakdown they turn slow and big.
//
// Units: frame heights. x runs 0 .. aspect (left to right), y 0 .. 1 (top to bottom). Radii are the bubbles' rest
// radii; a bubble being blown in is drawn at r x its inflation.
//
// Time: fixed substeps (kSubstep = 1/120 s) from the start, so the state depends on the beat clock and the seed, not
// on the frame rate. A step that jumps more than kMaxCatchUp substeps simulates only the last ones, and at most
// kMaxLines 16th lines are visited for it; a clock jumping back re-bases. Junk inputs (NaN, inf, 1e300) are clamped
// or treated as no clock.

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace reforce::engine::bubbles {

enum class Source { Wand, Edge, Air, Side, Sides };
// "wand" | "edge" | "air" | "side" | "sides" (case-insensitive; "" = wand)
std::optional<Source> parseSource(std::string_view s);

enum class Kind { Soap, Ruby };
// "soap" | "ruby" (case-insensitive; "" = soap)
std::optional<Kind> parseKind(std::string_view s);
const char* kindName(Kind k);

// Kind ruby: the gem's cut (key Shape) and stone (key Stone), Peter 2026-12-05 ("I want to explore some things that take advantage
// of that. Maybe multiple hearts? Or other gem shapes?"). Mix: each stone its own, seeded (cutOf / gemOf).
enum class Cut { Heart, Round, Oval, Pear, Emerald, Marquise, Star, Mix };
enum class Gem { Ruby, Sapphire, Emerald, Amethyst, Citrine, Diamond, Mix };
// "heart" | "round" | "oval" | "pear" | "emerald" | "marquise" | "star" | "mix" (case-insensitive; "" = heart)
std::optional<Cut> parseCut(std::string_view s);
// "ruby" | "sapphire" | "emerald" | "amethyst" | "citrine" | "diamond" | "mix" (case-insensitive; "" = ruby)
std::optional<Gem> parseGem(std::string_view s);
const char* cutName(Cut c);
const char* gemName(Gem g);
// A stone's own cut and gem: the setting, or with Mix one picked by the stone's id and the seed (never Mix).
Cut cutOf(Cut setting, std::uint32_t id, std::uint64_t seed);
Gem gemOf(Gem setting, std::uint32_t id, std::uint64_t seed);
// The stone's look: sRGB color (what it lets through), refractive index, dispersion (each color's extra bend).
struct GemOptics {
    float rgb[3];
    float ior;
    float dispersion;
};
GemOptics gemOptics(Gem g);
const char* sourceName(Source s);

inline constexpr double kSubstep = 1.0 / 120.0;
inline constexpr int kMaxCatchUp = 30;      // substeps simulated per step at most (a quarter second)
inline constexpr int kMaxLines = 16;        // 16th lines visited per step at most
inline constexpr int kMaxBubbles = 96;      // alive at most, whatever Max says
inline constexpr int kMaxDroplets = 640;    // spray droplets alive at most
inline constexpr int kMaxPerLine = 24;      // bubbles blown in on one 16th line at most
inline constexpr int kMaxBonds = 3;         // cluster walls per bubble
inline constexpr double kPopSeconds = 0.045;  // the hole's rim runs round the shell in this long (~3 frames)
inline constexpr double kInflateSeconds = 0.3;
inline constexpr double kGemFadeSeconds = 1.2;  // Settings::leaves: a gem's fade out

// What the music does to them on its own (Peter 2026-11-30: the guests' hearts reused the object's sim and got its
// drop for free: hearts nobody sent on every drop). Each user of the sim decides every one of these: the objects take
// them all (the defaults), the guests' hearts and the bubble machine say in their presets below. Adding a reaction:
// decide it in each preset and in the tests' "reactions" matrix (tests/test_engine_bubbles.cpp).
struct Reactions {
    bool dropPops = true;   // a drop pops 60 % of them at once on the next beat line, without warning
    bool dropBurst = true;  // ... and blows a burst of 2 Blow + 4 in (none while Blow is 0); the ruby: flares
    bool build = true;      // a build blows up to 3x more, makes them tremble and plans fewer pops
    bool breakdown = true;  // early in a breakdown they come up to 60 % bigger and the air slows
};

// Load-time settings.
struct Settings {
    Source source = Source::Wand;
    int maxBubbles = 40;   // Max: bubbles alive at most (the extras are planned to pop on the next beat lines)
    double cluster = 0.5;  // Clst: the chance that two bubbles meeting gently stick together (0..1)
    bool hearts = false;   // Hart: blown in bonded pairs, each pair drawn as a heart (soap)
    Kind kind = Kind::Soap;  // Kind: soap bubbles or a ruby glass heart
    Cut cut = Cut::Heart;    // Shape (kind ruby): the gem's cut
    Gem gem = Gem::Ruby;     // Stone (kind ruby): what it is cut from
    // Kind ruby: the stones rise on the air like soap bubbles (Rise; the top open) and leave after Life beats: from a
    // beat line each fades out over kGemFadeSeconds, a little smaller and still rising (the guests' gems, Peter
    // 2026-12-05). Off: they drift, kept inside the frame, and stay (the objects' gems).
    bool leaves = false;
    Reactions reacts;
    std::uint64_t seed = 0;
};

// Per-frame controls.
struct Controls {
    double blow = 6.0;   // Blow: bubbles blown in per bar
    double size = 55.0;  // Size: mean radius, px at 1080p
    double pop = 1.0;    // Pop: bubbles popped per beat line (expected; planned a beat ahead)
    double life = 32.0;  // Life: beats a bubble lives at most before its pop is planned
    double air = 1.0;    // Air: how strongly the air currents carry them
    double rise = 1.0;   // Rise: how fast they rise
    double wind = 0.0;   // Wind: a breeze whose heading and strength wander slowly (0 none .. 4)
};

// The look (render/BubblePipeline), per frame.
struct Look {
    float film = 520.0f;  // Film: mean film thickness, nm (the interference colors' order)
    float iris = 1.0f;    // Iris: strength of the interference colors (0 gray reflections .. 3)
    float swirl = 1.0f;   // Swrl: how much the film swirls (0 smooth bands .. 3)
    float drain = 1.0f;   // Drn: how fast the bands flow down and the top thins (0 still .. 4)
    float bend = 1.0f;    // Bend: how much the visuals shift through the shell (strongest at the rim; 0 none .. 4)
    float spec = 1.0f;    // Spec: the window highlight
    float rim = 1.0f;     // Rim: the Fresnel reflection at the edge (0 physical .. 3)
    float depth = 0.3f;   // Dpth: the visuals' distance behind the bubbles, frame heights (what the rim reflects)
    float tint = 0.2f;    // Tint: how much the ColorMap colors the light the bubbles reflect (0..1)
    float tintColor[3] = {1.0f, 1.0f, 1.0f};  // that color (sRGB 0..1; the Visualizer's ColorMap at .8)
    float opacity = 1.0f; // fade envelope
    bool opaque = false;  // ColorKey = 0: the bubbles raise the tracked alpha
};

// The sim's users besides the objects (whose Settings and Controls come from their keys, Solids.cpp): every setting,
// control and reaction they use, in one place.
struct Preset {
    Settings settings;
    Controls controls;
};
// The guests' hearts (Visualizer, docs/guests.md): none blown by the sim (blowHeart puts each in), from the bottom
// edge when no dancer, each living its whole kHeartBeats (no Pop, no drop's pops).
inline constexpr double kHeartBeats = 24;
Preset guestHearts();
// The bubble machine (Visualizer, Dancers card Bubbles): off each side, low, blowing 14 a bar while on (none off),
// sinking slowly; popped by touch, the floor or age (no Pop). The music's reactions all on.
Preset bubbleMachine(bool on);
// The guests' gems (Visualizer, docs/guests.md; Peter 2026-12-05: "Send a heart" sends a small ruby heart, a VIP's a
// diamond): kind ruby, each put in by blowGem with its own cut and stone, rising like the soap hearts and leaving after
// kHeartBeats (fading out; a gem doesn't pop). 40 on screen at most. A drop flares them (no burst: the ruby never
// blows one), a build quickens their turn, a breakdown's start slows the air.
Preset guestGems();

// The beat clock (scene::SyncInput's SYNC_* values).
struct Clock {
    bool on = false;
    double beat = 0, bar = 0, phrase = 0, build = 0, drop = 0;
};

struct Bubble {
    double x = 0, y = 0;    // center (frame heights)
    double vx = 0, vy = 0;
    double r = 0;           // rest radius (frame heights)
    double grow = 1;        // inflation 0..1 (drawn at r x an ease of it)
    double age = 0;         // seconds since it was blown in
    std::array<double, 4> mode{};  // shape modes: n = 2 (cos, sin), n = 3 (cos, sin), relative to r
    std::array<double, 4> modeV{};
    double pop = -1;        // seconds since the film tore (< 0: intact)
    double tear[3] = {0, 0, 1};  // where it tore (unit, x right, y down, z towards the viewer)
    double film = 0;        // a seeded offset into the film's swirl
    double doom = 0;        // 0..1: how far its planned pop is (the film drains black from the top)
    std::int64_t bornLine = 0;  // the 16th line it was blown in on
    std::int64_t popLine = 0;   // planned: the beat line it pops on (0 = none)
    std::int64_t planLine = 0;  // the line its pop was planned on
    std::array<std::uint32_t, kMaxBonds> bond{};  // ids of the bubbles it shares a wall with (0 = none)
    std::uint32_t id = 0;
    std::uint32_t mate = 0;  // Hart: the other half of its heart (0 = none)
    // Ruby: the turn about the heart's own vertical axis (radians), its rate, the rock in the picture (radians,
    // clockwise) and the rock's seeded phase.
    double spin = 0, spinV = 0, roll = 0, rollV = 0;
    double tag = 0;  // the caller's own value, carried along (the guests' hearts: their stage depth)
    // Ruby: this stone's own cut and gem (blowGem; the numbers of Cut and Gem), -1: the settings' (cutOf / gemOf).
    // (Settings::leaves: doom is how far it has faded out, 0..1, and popLine the beat line its fade started on.)
    std::int8_t cut = -1, gem = -1;
    int bonds() const {
        int n = 0;
        for (auto b : bond) n += b != 0;
        return n;
    }
};

struct Droplet {
    double x = 0, y = 0, vx = 0, vy = 0;
    double r = 0;     // radius (frame heights)
    double age = 0, life = 0.5;
};

// Totals for the tests.
struct Tally {
    std::int64_t blown = 0, popped = 0, exited = 0, lines = 0, bonds = 0, unbonds = 0, dropPops = 0, bursts = 0;
    std::int64_t offBeatPops = 0;  // pops that started anywhere but on a beat line (never, the tests check)
    std::int64_t touchPops = 0;    // popped now by the caller (popNow)
    std::int64_t faded = 0;        // Ruby, Settings::leaves: gone after fading out
};

// A pop, as it started (the tests check they land on beat lines).
struct PopEvent {
    std::int64_t line = 0;  // the 16th line (a beat line: line % 4 == 0)
    double beat = 0;        // the clock's beat at the substep the tear started
    std::uint32_t id = 0;
    bool planned = true;    // false: a drop's (or the count bound's) pop without warning
};

class Sim {
public:
    // aspect = width / height of the frame; startTime = the object's start (seconds).
    Sim(const Settings& s, double aspect, double startTime);

    // Advances to scene time t.
    void step(double t, const Controls& c, const Clock& clock);

    // Puts a bubble (fully inflated, at rest) at (x, y) with radius r now (tests). Returns its id (0: refused).
    std::uint32_t place(double x, double y, double r);
    // Blows one heart in now (Hart: two halves of radius r, bonded, inflating) centered at (x, y), moving at (vx, vy)
    // (frame heights / s): the guests' hearts (Visualizer, Peter 2026-11-28). Returns the left half's id (0: refused,
    // Max reached).
    // `tag`: kept on both halves (Bubble::tag).
    std::uint32_t blowHeart(double x, double y, double r, double vx, double vy, double tag = 0);
    // Kind ruby: blows one gem in now (growing in) at (x, y), rest radius r, moving at (vx, vy), its own cut and stone
    // (never Mix: the setting's then) and `tag`: the guests' gems. Returns its id (0: refused: junk, not kind ruby, or
    // Max stones that aren't fading out yet).
    std::uint32_t blowGem(double x, double y, double r, double vx, double vy, Cut cut, Gem gem, double tag = 0);
    // A stone's cut and gem: its own (blowGem), else the settings' (cutOf / gemOf).
    Cut cutOfStone(const Bubble& b) const;
    Gem gemOfStone(const Bubble& b) const;
    // Settings::leaves: how much of the stone is left as it fades out (1 whole .. 0 gone; eased), else 1.
    double gemShown(const Bubble& b) const;
    // Moves the bubble `id` to (x, y) with rest radius r and tag (the guests' hearts: kept in the stage's perspective as
    // they come towards the camera). Junk is ignored.
    void reposition(std::uint32_t id, double x, double y, double r, double tag);
    // Moves the whole heart that bubble `id` is half of (alone: just it) so its middle is at (x, y) and a half's drawn
    // radius `r`, its shape kept (the halves' places scaled about the middle). For the camera drone's view of the
    // guests' hearts. False: no such bubble, or junk.
    bool moveHeart(std::uint32_t id, double x, double y, double r);
    // Puts a heart (two halves of radius r, bonded, at rest) centered at (x, y) now (tests). Returns the left half's
    // id (0: refused).
    std::uint32_t placeHeart(double x, double y, double r);
    // Plans the bubble `id` to pop on the next beat line (tests).
    void planPop(std::uint32_t id);
    // Pops the bubble `id` now, off the beat (touched: the bubble machine's bubbles popped by a dancer or the floor;
    // Tally::touchPops, not an off-beat pop).
    void popNow(std::uint32_t id);
    // Adds (dvx, dvy) (frame heights a second, y down) to the bubble `id`'s velocity (the camera drone's downwash on the
    // bubble machine's bubbles). Junk and popping bubbles are ignored.
    void nudge(std::uint32_t id, double dvx, double dvy);

    const Settings& settings() const { return settings_; }
    double aspect() const { return aspect_; }
    const std::vector<Bubble>& bubbles() const { return bubbles_; }
    const std::vector<Droplet>& droplets() const { return droplets_; }
    const Tally& tally() const { return tally_; }
    // The last pops (at most 256 kept) and the 16th lines visited (the last 256).
    const std::vector<PopEvent>& pops() const { return pops_; }
    const std::vector<std::int64_t>& lines() const { return lines_; }
    double simTime() const { return double(done_) * kSubstep; }
    double lastDt() const { return lastDt_; }
    // Tremble (the build) and calm (a breakdown's start), 0..1, as of the last step.
    double tremble() const { return tremble_; }
    // Ruby: the heartbeat (0..~1.2: a lub on the beat, a dub a fifth of a beat later, each decaying fast) and the drop's
    // flare (1 on the drop's beat line, fading over about a second), as of the last step.
    double pulse() const { return pulse_; }
    double flare() const { return flare_; }
    double calm() const { return calm_; }
    // The air's velocity at (x, y) and sim time t (frame heights / s; without Air / Rise scaling): the curl of a
    // seeded noise potential, so it neither converges nor diverges.
    static void airAt(double x, double y, double t, std::uint32_t seed, double& vx, double& vy);
    // The bubble's drawn radius now (r x its inflation).
    static double drawnRadius(const Bubble& b);
    // The wand (Src wand, side): where bubbles are blown from and the aim (radians, 0 = +x, y down), for the line k.
    void wand(std::int64_t k, double& x, double& y, double& aim) const;
    // Src side: the side the wand is on for this run (-1 left, blowing right; +1 right, blowing left), seeded.
    // Src sides: a wand on each side; the bubbles alternate between them.
    int side() const { return side_; }
    // The side wand on `side` (-1 left, +1 right) for the line k (Src side and sides).
    void sideWand(std::int64_t k, int side, double& x, double& y, double& aim) const;
    // Hart: the point of the heart that the bubble is half of, relative to its center (frame heights, y down).
    // False when it is not (or no longer) half of a heart.
    bool heartTip(const Bubble& b, double& tx, double& ty) const;

private:
    void visitLine(std::int64_t k, double beatAt, const Clock& clock, const Controls& c, double frac);
    void blow(std::int64_t k, int n, bool burst, const Controls& c, std::uint64_t& h);
    void startPop(Bubble& b, std::int64_t line, double beat, bool planned, std::uint64_t h);
    void substep(const Controls& c);
    void unbond(Bubble& a, std::uint32_t other);
    Bubble* find(std::uint32_t id);
    const Bubble* find(std::uint32_t id) const;
    double rand01(std::uint64_t& h) const;

    Settings settings_;
    double aspect_ = 16.0 / 9.0;
    double start_ = 0;
    std::int64_t done_ = 0;
    bool first_ = true;
    double lastBeat_ = 0;
    std::int64_t nextLine_ = 0;
    double lastDt_ = 0;
    double lastDrop_ = 0;     // the clock's drop at the last beat line (a drop is a rise past .5)
    bool dropArmed_ = false;  // a drop seen since the last beat line, not yet popped
    double tremble_ = 0, calm_ = 0;
    double pulse_ = 0, flare_ = 0;
    int queue_ = 0;           // bubbles still to blow in (a bar's puff, released over its 16ths)
    std::uint32_t seed32_ = 0;
    int side_ = -1;
    int nextSide_ = -1;  // Src sides: the wand the next bubble comes from
    std::uint32_t nextId_ = 1;
    std::vector<Bubble> bubbles_;
    std::vector<Droplet> droplets_;
    std::vector<PopEvent> pops_;
    std::vector<std::int64_t> lines_;
    std::vector<std::uint32_t> pick_;  // scratch: candidates for the pops
    Tally tally_;
    Controls controls_;
    double curBeat_ = 0;      // the beat at the substep being simulated (pop events)
};

}  // namespace reforce::engine::bubbles
