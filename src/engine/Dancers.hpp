#pragma once
// reforce extension (PLAN 5P, docs/dancers-design.md): live dancers on the stage. Pure C++ (no Metal).
//
//   - StageCamera: the fixed perspective camera looking slightly down at the stage line near the bottom of the frame.
//   - stageSlots: where n dancers stand (spread across the frame, alternate ones a step back when there are 3+).
//   - DancerRun: one live dancer: its look, skeleton and choreographer, the entrance pop (a hop in, scale with an
//     overshoot, waving hello), gliding to its slot, the lifetime, and the exit (a goodbye wave, then shrinking away).
//   - DancerSpec / dancerSpec(): a character from a reforce.Dancer.package scene file.

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/DanceClips.hpp"
#include "engine/DanceMoves.hpp"
#include "engine/DancerRig.hpp"
#include "engine/Meshes.hpp"

namespace reforce::scene {
class CompiledConfig;
}

namespace reforce::engine {

inline constexpr float kFloorZMin = -0.75f, kFloorZMax = 0.3f;  // where dancers may stand (stage z), by default

struct StageCamera {
    Mat4 viewProj;
    dance::V3 eye;
    double fovY = 28.0;    // degrees
    double distance = 0;   // eye to the stage line (z = 0)
    double halfWidth = 0;  // half the visible width at z = 0 (stage units)
    float proj11 = 1;      // projection y scale (for pixel-sized outlines)
    // The back of where dancers may stand (stage z): further back when the camera pulls back for a crowd, so a
    // big crowd spreads over more rows. The front is always kFloorZMax.
    float floorBack = kFloorZMin;
    dance::V3 target;    // where the eye looks
    double aspect = 16.0 / 9.0;
};
// `height`: dancer height as a fraction of the frame height (reforce.Dancer.Height).
// `floorBack`: StageCamera::floorBack. `eyeHeight`: the eye's height over its distance (0.29: looking slightly down;
// higher looks down more, so rows further back rise up the frame: a crowd).
StageCamera stageCamera(double aspect, double height = 0.42, float floorBack = kFloorZMin, double eyeHeight = 0.29);
// How much wider the visible floor is at stage depth z than at z = 0 (perspective: further back shows more width).
inline float floorWiden(const StageCamera& cam, float z) { return std::max(0.5f, (cam.eye.z - z) / std::max(cam.eye.z, 0.1f)); }
// Screen position (0..1, origin top-left) of a stage point; z = depth 0..1 (NaN behind the camera).
dance::V3 projectStage(const StageCamera& cam, dance::V3 p);
// A spot's x moved left as far as needed (and no further) to keep a dancer standing at (x, z) clear of the screen's
// lower right corner from (u0, v0) (0..1, origin top left): the camera drone's picture (Peter 2026-11-30: "nudge
// dancers so they don't dance behind it"). The dancer counts as a box `halfWidth` either side of x (arms out) from
// the floor to `height`; a dancer whose box ends above v0 or left of u0 keeps x.
float clearOfCorner(const StageCamera& cam, float x, float z, float u0, float v0, float halfWidth = 0.38f,
                    float height = 1.15f);
// Stage spots (x, z) for n dancers.
std::vector<std::pair<float, float>> stageSlots(int n, const StageCamera& cam);

// Where the stage puts a dancer this step and what it asks of them (planned by engine::Mingle, below). Mingle is the
// only social mode: the crew-wide formations (show, partners, call & response, face to face, cypher; pickSocialMode,
// planStage, scatterSpots) were removed 2026-11-27.
struct StageSpot {
    float x = 0, z = 0;
    float facing = std::nanf("");  // NaN = the audience
    float look = 0;                // extra head turn
    int leader = -1;               // index of the dancer whose routines to dance (-1 = own): partners
    bool mirror = false;
    bool react = false;            // watching `other` (DanceDirection::react)
    int other = -1;                // who this dancer is with / watching (-1 = nobody)
    const char* role = "";         // "dancing", "showing off", "with", "watching", "cheering", "wandering"...
    float effort = 1;              // size of the moves (< 1: taking it easy)
    float floorRoom = 1e30f;       // DanceDirection::floorRoom
};

// ---- mingle (Peter, 2026-11-20): "something more natural in feel where people are just milling around", not the
// whole crew switching from one formation to the next in sync. No crew-wide plan: every dancer runs their own small
// state machine on their own clock (changes land on a beat, but each on their own: after 5 beats, 11 bars...):
//   dancing on their spot | showing off (others may come over to watch and hype them) | wandering to a new spot |
//   taking a break near the edge (smaller moves, looking around) | walking over to someone free or to a group |
//   in a group: a pair (partners as mirror images, face to face, or call & response swapping on the pair's own
//   2-bar clock) or 3-4 in a horseshoe open to the audience (dancing to each other, now and then one solos and the
//   rest cheer). Members leave a group one at a time, each when their own time is up.
// One personality for everyone (Mingle::kPersonality; Peter, 2026-11-27: no hidden different personalities):
// sociability (how often they join someone, how long they stay), restlessness (how often they move on), showiness.
// What varies is each dancer's own clock and their seeded choices (what next, where to wander, how long). Glances:
// now and then a dancer looks at someone nearby (more often at someone showing off, walking past, or coming over to
// them) for a second or two.
//
// Stream guests choose how social they are (Peter, 2026-11-27; docs/guests.md "Social"):
//   Mingle  the same personality as everyone else;
//   Solo    dance on their own: never walk over to anyone or join a group, and nobody comes to join them (someone
//           who picked them to dance with dances near them, watching);
//   Crew    always with others: join the biggest group with room (anywhere on the floor), or walk over to someone,
//           and stay;
// and may pick someone to dance with (`with`): they walk over to that dancer (or the group they are in, which may
// then grow past its usual 4, up to 6) and stay with them, following them when they move on. The one picked
// stays a little longer in a group with whoever picked them.
enum class MingleVibe : std::uint8_t { Mingle, Solo, Crew };
std::optional<MingleVibe> parseMingleVibe(std::string_view s);
struct MinglePerson {
    std::uint64_t id = 0;  // stable while on stage
    float x = 0, z = 0;    // where they are now
    float facing = 0;      // body turn now
    bool placed = false;   // not yet on the floor: the first spot places them
    MingleVibe vibe = MingleVibe::Mingle;
    std::uint64_t with = 0;  // wants to dance with this person (their id; 0 = nobody in particular)
    // Busting a move (DancerRun::bustMove, asked or on): dances where they are; the others they were dancing with
    // make room and watch them (an arc open to the audience, dancing as watchers do), nobody new joins them.
    bool bustMove = false;
    // Floor work (DancerRun::floorInfo; 2026-11-27, docs/dancers-design.md "Floor moves held still, room to go
    // down"): 0 standing, 1 a floor move (or a bust) waiting for room, 2 on the floor; `reach` how far it reaches
    // (stage units, this dancer's size). Mingle holds a dancer going down or on the floor where they are (no new
    // plans, nobody walks over to them), clears `reach` round them (neighbors step back), turns them at the start so
    // the reach points into open space (mostly to the audience), and says when there is room (StageSpot::floorRoom).
    int floor = 0;
    dance::FloorReach reach = {};
    // Their dance style (dance::Style; -1 unknown). A pair dancing as partners (one mirroring the other's routine)
    // only when both dance the same style; otherwise face to face, each their own moves (Peter, 2026-11-27).
    int style = -1;
    // Their size (DancerRun::size: 1, a child less). Round a group of 3 or more the smaller ones get the places at
    // the front (the horseshoe's ends), so a child isn't hidden behind a grown-up.
    float size = 1;
};
class Mingle {
public:
    // Spots for `people` (same order) at the music's `beat`; `dt` seconds since the last call. `seed` seeds the
    // choices of dancers new to the floor (with their id).
    std::vector<StageSpot> plan(const std::vector<MinglePerson>& people, const StageCamera& cam, double beat,
                                double dt, std::uint32_t seed = 1);
    void clear();
    // A corner of the screen nobody dances behind (clearOfCorner: from (u0, v0) to the lower right; the camera
    // drone's picture, Peter 2026-11-30): the floor's right side stops short of it at each depth, so spots, walks and
    // spacing all stay out of it. u0 >= 1: none (the default).
    void setKeepOut(float u0, float v0) {
        keepU_ = u0;
        keepV_ = v0;
    }
    // A part of the floor (Peter 2026-12-03: the VIP section, engine/Vip): `inside`: only the roped-off corner (x < x1,
    // z > z0; padIn from its ropes, padEdge from the floor's left edge); else the floor without it (padOut round it,
    // where it reaches: z > z0 - padOut). Off: the whole floor (as before, to the bit). With a zone, someone who joins
    // already standing somewhere (through the VIP's gate, in or out) walks to a free spot at once instead of dancing a
    // moment where they are (Peter 2026-12-03: they "clump towards the entrance").
    struct Zone {
        bool on = false, inside = false;
        float x1 = 0, z0 = 0, padIn = 0.2f, padOut = 0.3f, padEdge = 0.2f;
    };
    void setZone(const Zone& z) { zone_ = z; }
    // The share of the floor (0..1, by area, from the back to the front) left to plan spots on with the zone and the
    // keep-out corner (the camera pulls back by it: Visualizer::stepDancers).
    float floorShare(const StageCamera& cam) const;
    // For tests: the size of the group `id` is in (0: not in one).
    int groupSize(std::uint64_t id) const;
    // For tests: whether `a` and `b` are in the same group; who `id` is watching (0: nobody).
    bool together(std::uint64_t a, std::uint64_t b) const;
    std::uint64_t watching(std::uint64_t id) const;
    // The personality (0..1 each): the same for every dancer, guests and generated ones alike (Peter, 2026-11-27:
    // "just a single generally decent personality"); about the middle of the seeded spread (0..1 each) dancers had
    // before, set so the crowd's time alone, in groups and showing off stays as it was (docs/dancers-design.md).
    struct Traits {
        float sociable, restless, showy;
    };
    static constexpr Traits kPersonality{0.45f, 0.5f, 0.6f};
    // For tests: the personality of `id` on the floor (all zero: not on it).
    Traits traits(std::uint64_t id) const;

private:
    enum class Act { Solo, Show, Wander, Rest, Seek, Watch, Group };
    enum class Kind { Partners, Facing, Call, Circle };
    struct Agent {
        std::uint64_t id = 0;
        std::uint32_t rng = 1;
        Act act = Act::Solo;
        double until = 0;           // (clock) when this activity ends; in a group: when this one leaves it
        float sx = 0, sz = 0;       // own spot (alone, wandering, resting, watching, walking over)
        float tilt = 0;             // turn towards the audience when alone
        std::uint64_t target = 0;   // walking over to / watching this person
        int targetGroup = 0;        // walking over to join this group
        int group = 0;              // in this group
        std::uint64_t approachedBy = 0;
        // Glances (seconds).
        std::uint64_t glanceAt = 0;
        double glanceUntil = 0, nextGlance = 0;
        float look = 0;
        // This frame.
        float x = 0, z = 0, facing = 0;
        bool placed = false, seen = false;
        float outX = 0, outZ = 0;   // the spot handed out last
        // Chosen by a stream guest (MinglePerson).
        MingleVibe vibe = MingleVibe::Mingle;
        std::uint64_t with = 0;
        bool bustMove = false;
        int style = -1;      // (MinglePerson::style)
        float size = 1;      // (MinglePerson::size)
        float nearSide = 0;  // dancing near a Solo dancer: the side they came from (+1 / -1), kept
        // Following their place in a group (or near someone) with their own lag, `react` seconds (Peter, 2026-11-27:
        // groups shifted in unison).
        float react = 0.6f;
        bool held = false;
        float hx = 0, hz = 0;
        // Floor work (MinglePerson::floor): where they went down and the turn they were given; the room kept round
        // them (eased: neighbors drift back as they get up).
        int floor = 0;
        dance::FloorReach reach;
        float ax = 0, az = 0, floorFacing = 0, room = 0, waitT = 0, wantT = 0;
        bool anchored = false;
        bool clearNow = false;
    };
    struct Group {
        int id = 0;
        std::vector<std::uint64_t> members;  // in their places, left to right round the horseshoe
        double start = 0;                    // (clock) the group's own beat zero: turns, kind changes
        Kind kind = Kind::Facing;
        float cx = 0, cz = 0, tilt = 0, phase = 0;
        std::uint32_t rng = 1;
        long kindBar = 0;                    // the group's 8-bar block the kind was last chosen in
        std::uint64_t floorId = 0;           // a member going down / on the floor: the rest make room and watch
    };
    Agent* find(std::uint64_t id);
    Group* findGroup(int id);
    void decide(Agent& a, const StageCamera& cam, double beat);
    // `with` / Solo / Crew (MingleVibe): true when it set what `a` does now.
    bool keepWith(Agent& a, const StageCamera& cam, double beat);
    float sociable(const Agent& a) const;
    void enter(Agent& a, Act act, double bars, double beat);
    void leaveGroup(Agent& a, double beat);
    void layout(Group& g);
    std::pair<float, float> pickSpot(Agent& a, const StageCamera& cam, bool edge);
    // Floor work: whether `a` may go down now (on their own spot, showing off, a horseshoe's soloist, busting a move).
    bool mayGoDown(const Agent& a) const;
    float pickFloorFacing(const Agent& a) const;
    float clearPad(const Agent& a) const;
    float roomHalfWidth(const StageCamera& cam) const;

    std::vector<Agent> agents_;
    float keepU_ = 2.0f, keepV_ = 2.0f;
    Zone zone_;
    // The back of the floor (stage z): the camera's, or the VIP area's back rope (Zone::inside).
    float backAt(const StageCamera& cam) const;
    // The floor's x range at depth z (Mingle's: .92 of the visible half width there), its right end short of the
    // keep-out corner.
    float leftAt(const StageCamera& cam, float z) const;
    float rightAt(const StageCamera& cam, float z) const;
    std::vector<Group> groups_;
    double clock_ = 0, lastBeat_ = 0, t_ = 0;
    bool started_ = false;
    int nextGroup_ = 1;
};

// A character (scene file keys, docs/dancers-design.md).
struct DancerSpec {
    std::string name;
    std::string tag;             // Name: the name tag shown over the dancer (a stream guest's name); "" = none
    std::string guestId;         // a stream guest (web/Guests.hpp): their id; "" = a character
    // Family (a stream guest's family, docs/guests.md "Families"): the id the family shares (the guest who signed up
    // and added the others); "" = none. Family members on stage dance together (Visualizer: each follows the family's
    // anchor, as a guest's `with` does).
    std::string family;
    dance::Look look;
    dance::Style style = dance::Style::Pop;
    float snap = -1;             // Snap (< 0: the style's)
    std::vector<int> likes;      // Moves (move indices)
    double duration = std::nan("");  // PDur
    bool random = false;         // Random=1: a new character each time it starts (generateDancer), dressed for Style
    bool feminine = false;       // generateDancer: feminine (else masculine; tests and statistics)
    std::vector<std::string> warnings;
};
// Reads a compiled Dancer config's keys (unknown values keep the defaults and add a warning). In DancerScene.cpp
// (the scene compiler is not part of the web preview build).
DancerSpec dancerSpec(const scene::CompiledConfig& cfg, const std::string& name);
// The same from any key lookup: `lookup("HAIRSTYLE")` gives the value written for HairStyle ("" when absent). The
// web preview (web/dancer-preview) reads a guest's keys with this.
DancerSpec dancerSpecFromKeys(const std::function<std::string(const char*)>& lookup, const std::string& name);
// A new character dressed for `style` (Peter, 2026-11-19: "a bunch more variety"): a first name, body proportions,
// a matched color scheme, the style's wardrobe (outfits, hats, prints, fabrics), sunglasses, glow sticks and a
// face. The same seed gives the same character.
DancerSpec generateDancer(dance::Style style, std::uint32_t seed);
// reforce.Dancer.RandomStyles: which styles the generated ("Random STYLE") characters may be picked from when the
// next dancer is chosen: "all", "none" or a comma list of styles ("disco,rave"). Named characters are not affected.
// normalizeRandomStyles: the canonical form ("all", "none" or the styles in their order, comma separated), or
// nothing when a name isn't a style.
std::optional<std::string> normalizeRandomStyles(std::string_view value);
bool randomStyleAllowed(std::string_view list, dance::Style style);

// Room to go down (docs/dancers-design.md "Floor moves held still, room to go down"): how far a neighbor's body
// center must be from a floor dancer at (0, 0) turned `facing`, towards (dx, dz): the move's reach that way plus
// `pad` (a neighbor's body and air). Mingle clears with kFloorClear, keepApart holds kFloorKeep.
inline constexpr float kFloorClear = 0.4f, kFloorKeep = 0.3f;
float floorNeed(const dance::FloorReach& r, float facing, float dx, float dz, float pad);
// Partners (a pair dancing the first one's routine mirrored): when the leader goes down, the follower makes room and
// watches, dancing as watchers do (false); true: the follower mirrors the floor move too (as before 2026-11-27).
inline constexpr bool kFollowerMirrorsFloor = false;
// The floor-move fixes one by one, for measurements only (tests/test_engine_floorslide.cpp): the spot and turn held
// on the floor, the humanising faded out there, planted contacts held. All on in the app.
// `feet`: standing moves' planted feet held too (Peter 2026-12-03, docs/dancers-design.md "Feet sliding").
struct FloorFixes {
    bool hold = true, fade = true, pins = true, feet = true;
    int feetMode = std::getenv("FEET_MODE") ? std::atoi(std::getenv("FEET_MODE")) : 0;  // PROTOTYPE: 0 the foot held (the leg takes it), 1 the body takes it, 2 paid in the air
};
inline FloorFixes floorFixes;

// Shoulder rides (families, docs/dancers-design.md "Shoulder ride"; Peter 2026-12-17: "a shoulder ride rather than
// riding on the head, and they should get up and down more naturally"). The child sits on the grown-up's shoulders
// behind their head (the cartoon head is wider than the shoulders), legs out round it, waving over the top
// (perchPose, `seated` 1); standing behind them before, reaching up to climb on (`seated` 0). The grown-up crouches
// to let them on and off (carryPose's `crouch` 0..1), and holds the child's legs, bouncing on the beat. Both at a beat
// of the dancer's clock.
dance::DancePose perchPose(const dance::Skeleton& sk, double beat, float seated = 1);
dance::DancePose carryPose(const dance::Skeleton& sk, double beat, float crouch = 0);
// Where the child sits on the shoulders of a grown-up whose head is at `carrierHead` (stage units, world as built)
// with radius `carrierHeadR`, facing `facing`: the child's pelvis origin, just behind the head.
dance::V3 rideSeat(dance::V3 carrierHead, float carrierHeadR, float facing);

// What the stage (engine::Mingle) asks of a dancer this step.
struct DanceDirection {
    dance::Choreographer* leader = nullptr;  // dance the leader's routines instead of this dancer's own (partners)
    bool mirror = false;                      // the leader's routines mirrored (partners)
    bool react = false;                       // watch someone else dance (watchPose)
    float facing = std::nanf("");             // body turn, radians (+ = towards +x); NaN = the audience
    float look = 0;                           // extra head turn towards whoever is being watched
    std::string role;                         // for the panel: "with Dex", "solo", "cheering Nia"...
    // Room to go down (Choreographer::setFloorRoom: the widest floor move reach that fits round the dancer now,
    // stage units; < 0 not now). Infinite: no say (as before).
    float floorRoom = 1e30f;
    // A pose of the stage's own instead of dancing (the VIP bouncer, engine/Vip): the pose at a beat of this dancer's
    // clock. Blended in and out like any change of source, humanised like the rest.
    std::function<dance::DancePose(double beat)> pose;
};

class DancerRun;

// Dancers don't walk through each other (Peter, 2026-11-19). No path planning: on an open floor with a dozen people
// local steering is enough, as in crowd simulation.
//   avoidEachOther (before the step): anticipation. For each pair that would come closer than two body radii within
//     kAvoidHorizon seconds at their current velocities, both get a push away from where they would meet, stronger
//     the sooner it is; head-on, both keep to their right so they pass instead of stalling. The one walking does most
//     of the avoiding; someone dancing on their spot gives way a little.
//   keepApart (after the step): the backstop. Any pair closer than kMinApart is pushed apart (half each, or all onto
//     the one walking), so bodies never overlap even when someone pops in on top of a passer-by.
//   Bodies, not just spots (2026-12-03): a move carries the body (bodyX / bodyZ) up to about .3 from its spot. Bodies
//     closer than kMinApart + kBodySoft are steered apart (avoidEachOther, kBodyGain per unit closer: smooth, the
//     spots drift aside), and never let closer than kBodyHard (keepApart). A hard kMinApart for bodies tugged the
//     neighbors' spots back and forth with every step of a traveling move.
// (Peter, 2026-11-27: arms went into neighbors; they reach about 0.48 from the body's axis. Was 0.21 / 0.38.)
inline constexpr float kBodyRadius = 0.25f;  // stage units (a dancer is about 1 tall)
inline constexpr float kMinApart = 0.46f;
inline constexpr float kAvoidHorizon = 2.0f;  // seconds
inline constexpr float kBodySoft = 0.1f, kBodyGain = 60.0f, kBodyHard = 0.4f;
void avoidEachOther(const std::vector<DancerRun*>& runs);
void keepApart(const std::vector<DancerRun*>& runs);
// Things standing on the floor that nobody walks through (the flat toons, the tree, the snowman, the presents; Peter
// 2026-12-19: "3D dancers should ... avoid walking through the toons"): circles (x, z, radius). steerAround, with
// avoidEachOther: a dancer heading into one steers round it (keeping right, as round each other) and a body too close
// is eased out; pushOutOf, after keepApart: a spot inside one walks out of it (at most 1.5 units/s, so a thing popping
// up on someone moves them off without a jump).
// hw: a stadium, the segment x - hw .. x + hw at z with r round it (a flat toon's card, as wide as its drawing).
struct FloorThing {
    float x = 0, z = 0, r = 0;
    float hw = 0;
};
void steerAround(const std::vector<DancerRun*>& runs, const std::vector<FloorThing>& things);
void pushOutOf(const std::vector<DancerRun*>& runs, const std::vector<FloorThing>& things, double dt);
// The share of the floor (0..1, by area, as Mingle::floorShare measures it) no dancer can stand on for `things`
// (within pushOutOf's reach of one): the camera pulls back by it as by the VIP's (Peter 2026-12-19: "The camera should
// allow for the floor taken by the toons").
float floorTaken(const StageCamera& cam, const std::vector<FloorThing>& things);

class DancerRun {
public:
    // `hold`: seconds on stage before leaving by itself (<= 0: until killed). `beat`: the music's beat now.
    DancerRun(DancerSpec spec, std::uint32_t seed, double t, double beat, double hold);

    const std::string& name() const { return spec_.name; }
    const DancerSpec& spec() const { return spec_; }
    // Size now: 0 .. 1 with the entrance pop's overshoot; shrinks to 0 as it leaves. Head radius (character units).
    float scale() const { return scale_ / sk_.size; }
    // The body's size on the stage at full scale: 1, a child less (Look::age, Skeleton::size).
    float size() const { return sk_.size; }
    float headRadius() const { return sk_.headR; }
    std::uint32_t seed() const { return seed_; }
    double startTime() const { return start_; }
    dance::Choreographer& choreographer() { return choreo_; }
    // Bust a move (Peter, 2026-11-27; docs/dancers-design.md "Bust a move"): two whole break routines with floor work
    // from the next 8-bar point (Choreographer::bustMove), whatever their style; the stage doesn't send them over to
    // anyone meanwhile (MinglePerson::bustMove). inBustMove: asked or on at the music's `beat`.
    void bustMove() { choreo_.bustMove(32); }
    bool inBustMove(double beat) const { return choreo_.bustMoveAt(beat, true); }
    // A ride on a grown-up (families, docs/dancers-design.md "Shoulder ride"): set by the stage before each step.
    // `on` 0..1: 0 on their own feet, 1 perched on `seat` (stage units: where the pelvis sits), the hop between
    // eased with an arc; `yaw` the body turn up there; `ground` where they stand on the floor before and after. The
    // pose comes from the stage too (DanceDirection::pose: perchPose). on 0: nothing (as before).
    struct Ride {
        float on = 0;
        dance::V3 seat, ground;
        float yaw = 0;
    };
    void setRide(const Ride& r) { ride_ = r; }
    bool riding() const { return ride_.on > 0; }
    // A stunt (circus tricks, engine/Circus; docs/dancers-design.md "Circus tricks"): set by the stage before each
    // step, the pose from the stage too (DanceDirection::pose). The whole body may be turned about the pelvis (flips,
    // cartwheels, hanging upside down) and placed by one of its points: `Floor` the pelvis over (at.x, at.z) with the
    // body's lowest point (feet, knees, hands, head, pelvis) at.y over the floor (0: standing on whatever touches it;
    // tumbling lifts it); `Pelvis`, `Hands`, `Knees`, `Feet` that point (the wrists', knees' or
    // ankles' middle) at `at` (the stage: a hoop's bar, a trapeze, someone's back). `on` 0..1 blends from the dancer's
    // own placement (0: nothing, as before). The feet aren't planted or stepped meanwhile.
    enum class Anchor : std::uint8_t { Floor, Pelvis, Hands, Knees, Feet };
    struct Stunt {
        float on = 0;
        Anchor anchor = Anchor::Floor;
        dance::V3 at{};
        float yaw = std::nanf("");  // the body turn (NaN: as it is)
        // Turned about the pelvis (radians, about the dancer's own axes as `yaw` faces): + pitch heads forward (a
        // front somersault), + roll to the dancer's right (a cartwheel that way).
        float pitch = 0, roll = 0;
        // The order: pitch first (then roll), or roll first.
        bool rollFirst = false;
        // Then turned `spin` radians about a world axis (unit; none: no turn): a tumbling pass turns about the axis
        // across its lane whichever way the body faces (the facing turning about the body's own length mid-flip is a
        // twist: a round-off).
        dance::V3 axis{};
        float spin = 0;
    };
    void setStunt(const Stunt& s) { stunt_ = s; }
    bool inStunt() const { return stunt_.on > 0; }
    const Stunt& stunt() const { return stunt_; }
    // Where the body is drawn (world = o + dir(p) * scale of a character-space point p): (x, lift, z) unturned, or as
    // a stunt places and turns it.
    const dance::Frame& placement() const { return placeF_; }
    // A character-space point of the body as last stepped, on the stage.
    dance::V3 worldOf(dance::V3 p) const { return placeF_.o + placeF_.dir(p) * scale_; }
    // Where it stands at the music's `beat` (Choreographer::bustPhase, on this dancer's own beat; `beats` as there).
    dance::Choreographer::BustPhase bustPhase(double beat, double* beats = nullptr) const {
        return choreo_.bustPhase(danceBeat(beat), beats);
    }

    // Where to stand. The first call places the dancer there; later ones glide.
    void setSlot(float x, float z);
    float slotX() const { return tx_; }  // where it is headed (the last setSlot)
    float slotZ() const { return tz_; }
    // Crowd (avoidEachOther / keepApart): position and walking velocity on the floor (stage units), an extra
    // steering acceleration for the next step, and a direct correction of the position.
    float z() const { return z_; }
    float vx() const { return vx_; }
    float vz() const { return vz_; }
    bool placed() const { return placed_; }
    void steer(float ax, float az) {
        avoidX_ += ax;
        avoidZ_ += az;
    }
    void nudge(float dx, float dz) {
        x_ += dx;
        z_ += dz;
    }
    // A new look (a stream guest changed their dancer while on stage): the body, clothes and name change in place;
    // a new dance style gets that style's moves. Keeps the seed (personality, place in the mingle) and guestId.
    void restyle(DancerSpec spec);
    // Stay `hold` seconds from `t` (a guest checking in again); <= 0 leaves the hold as it is.
    void stayFor(double t, double hold) {
        if (hold > 0 && hold_ > 0) hold_ = std::max(hold_, t - start_ + hold);
    }
    // Stay exactly `hold` more seconds from `t` (a guest who picked another stay on the page: shorter too); <= 0, or a
    // dancer staying until cleared, as it is.
    void setStay(double t, double hold) {
        if (hold > 0 && hold_ > 0) hold_ = std::max(0.0, t - start_ + hold);
    }
    // A stay the guest picked: `hold` seconds from `t`, or <= 0 until cleared (also for one brought on by hand).
    void pickStay(double t, double hold) { hold_ = hold > 0 ? std::max(1e-3, t - start_ + hold) : 0.0; }
    // When the stay runs out (scene time), or < 0: staying until cleared (or leaving already).
    double leavesAt() const { return hold_ > 0 && !leaving() ? start_ + hold_ : -1.0; }
    // Leave: a goodbye wave, then shrink away over `fade` seconds in all (at least 1.6 s).
    void leave(double t, double beat, double fade);
    bool leaving() const { return exitStart_ >= 0; }
    bool expired(double t) const { return leaving() && t >= exitStart_ + exitLen_; }

    // One step, as directed (DanceDirection; the own choreographer always does hello and goodbye). A change of
    // source (own / leader / reacting) blends over 0.35 s; turning to a new facing takes about half a second.
    void step(double t, double dt, const dance::MusicState& m, float energy, const DanceDirection& dir = {});
    float facing() const { return facing_; }
    // The body as last stepped (appends to out.parts; sets the face, head and feet).
    void build(dance::BodyOut& out) const;
    void stepFeet(double beat, double dt, float moving);
    // Floor work for the stage (MinglePerson::floor, reach): going down, on the floor, how far it reaches.
    void floorInfo(MinglePerson& p, double beat) const;
    // On the floor (0..1): the spot and the turn are held, the crowd doesn't push them (avoidEachOther, keepApart);
    // the reach of the move playing (stage units).
    float anchored() const { return floorHold_; }
    // Going down soon (a floor move or bust waiting for room, the stage holding their place): the crowd keeps out of
    // the move's reach as from someone on the floor (avoidEachOther, keepApart).
    bool clearing() const { return clearing_; }
    const dance::FloorReach& floorReachNow() const { return reachNow_; }
    std::string describe(double beat) const;
    float x() const { return x_; }
    // Where the body is (the pelvis over the floor, stage x, z): the spot plus where the move has carried it (as of
    // the last step; moves with the spot).
    float bodyX() const { return x_ + bodyOffX_; }
    float bodyZ() const { return z_ + bodyOffZ_; }
    // Humanising (PLAN 5P.8, reforce.Dancer.Human): 0 = machine-exact .. 1 = as designed .. 2 = sloppy. Each dancer
    // has a seeded personality (laid back or eager on the beat, bigger arms or smaller steps, a slouch, a head tilt,
    // one hand livelier than the other, punchy or laid back within the beat) plus drifts (timing, effort, where the
    // head looks, breathing); the arms and head move a little after the core, and the hands and head follow through
    // a little behind the body. The feet are left alone (no sliding).
    void setHuman(float amount) { humanAmt_ = std::clamp(amount, 0.0f, 2.0f); }
    // The beat this dancer's hits land on (the music's beat plus its timing lean, a slow drift and a little
    // beat-to-beat variation).
    double humanBeat(double beat) const;
    // The clock the moves run on: humanBeat with this dancer's feel within each beat (punch or lay back; the hits
    // themselves stay on humanBeat). Never runs backwards.
    double danceBeat(double beat) const;

private:
    DancerSpec spec_;
    dance::Skeleton sk_;
    dance::Choreographer choreo_;
    std::uint32_t seed_;
    double start_, hold_;
    double exitStart_ = -1, exitLen_ = 0;
    bool placed_ = false;
    float x_ = 0, z_ = 0, vx_ = 0, vz_ = 0, tx_ = 0, tz_ = 0;
    float avoidX_ = 0, avoidZ_ = 0;  // steering from the crowd for the next step
    dance::DancePose pose_;
    float scale_ = 0, lift_ = 0;
    bool usedLeader_ = false;
    std::string desc_;
    std::string sourceKey_;
    // Inertial blending (a change of source keeps its motion): the offset from the old pose and its velocity decay
    // to zero with a critically damped spring.
    float inertOff_[dance::kPoseFloats] = {}, inertVel_[dance::kPoseFloats] = {};
    float lastOut_[dance::kPoseFloats] = {}, outVel_[dance::kPoseFloats] = {};
    bool haveOut_ = false;
    // Footsteps while wandering: each foot planted on the floor (stage x, z) or swinging to its next spot.
    struct Foot {
        float x = 0, z = 0;
        bool swinging = false;
        double swingBeat = 0;
        float fromX = 0, fromZ = 0, lift = 0;
    };
    Foot feet_[2];
    // Floor work (2026-11-27, "Floor moves held still"): how much the spot and turn are held; the reach playing; each
    // planted contact (hands, feet, knees, the head: DancePose pin*) held where it came down, on the stage; the body's
    // shift that holds the knees and head (and hands out of reach).
    float floorHold_ = 0;
    float bodyOffX_ = 0, bodyOffZ_ = 0;  // bodyX / bodyZ
    bool clearing_ = false;
    dance::FloorReach reachNow_;
    struct Pin {
        bool on = false, gaveUp = false;
        float x = 0, z = 0, amt = 0;
        float held = 0;          // the weight applied last step (a standing foot lets go of it gradually)
        bool letGo = false;      // the source let go of it: easing out (a new plant takes hold afresh)
        float letT = 0;          // PROTOTYPE (feetMode 2): seconds letting go
        float stepT = -1;        // PROTOTYPE (feetMode 2): a step to where the move has the foot (0..1), -1 none
        float yaw = 0;           // PROTOTYPE (FEET_YAW): the planted foot's heading on the floor
        float pivT = -1;         // PROTOTYPE (FEET_YAW): a pivot on the ball towards the move's heading (0..1), -1 none
        float pivFrom = 0;
    };
    int fixSteps_ = 0, fixPivots_ = 0;
    Pin pins_[7];
    float rootX_ = 0, rootZ_ = 0;
    float legRatio_ = 1;
    void pinContacts(double dt);
    float walk_ = 0;  // 0 dancing in place .. 1 walking (feet planted / stepping)
    Ride ride_;
    Stunt stunt_;
    dance::Frame placeF_;  // placement(): (x_, lift_, z_), turned by a stunt
    void placeStunt();
    bool feetPlaced_ = false;
    double lastStepBeat_ = -1e9;
    int steps_ = 0;

public:
    float walking() const { return walk_; }
    // The pose as last stepped (character space; measurements: tests/test_engine_floorslide.cpp).
    const dance::DancePose& poseNow() const { return pose_; }
    int stepsTaken() const { return steps_; }
    // Planted contacts held this step (tests): how many, and the body's shift for them (stage units).
    int pinsHeld() const {
        int n = 0;
        for (const Pin& p : pins_) n += p.on && p.amt > 0.5f;
        return n;
    }
    float pinShift() const { return std::hypot(rootX_, rootZ_); }
    // A standing foot's hold (tests): its weight this step, whether it gave up, whether it is letting go.
    float footHeld(int side) const { return pins_[2 + side].on ? pins_[2 + side].held : 0.0f; }
    bool footGaveUp(int side) const { return pins_[2 + side].gaveUp; }
    bool footLettingGo(int side) const { return pins_[2 + side].letGo; }
    int fixSteps() const { return fixSteps_; }
    int fixPivots() const { return fixPivots_; }
    // Feet on the floor (stage x, z), for tests.
    std::pair<float, float> footSpot(int i) const { return {feet_[i].x, feet_[i].z}; }
    bool footSwinging(int i) const { return feet_[i].swinging; }

private:
    float facing_ = 0;
    bool facingSet_ = false;
    // Humanising: the personality (seeded once) and the follow-through springs on the hands and head.
    struct Personality {
        float lean = 0;                // beats ahead (+) / behind (-) the music
        float armGain = 1, legGain = 1, hipGain = 1, headGain = 1;
        float asym = 0;                // + the left hand moves bigger, - the right
        float slouch = 0, tilt = 0, nod = 0, weight = 0, stance = 1;
        float breath = 4;              // seconds per breath
        float handWn = 30, headWn = 16;  // follow-through stiffness (rad/s)
        // Timing (beats): the arms and head trail the core (each hand its own lag); the feel within a beat
        // (+ snaps through the hit and hangs between beats, - lands softly and hurries between).
        float armLag = 0, armLagAsym = 0, headLag = 0, punch = 0;
    };
    Personality pers_;
    float humanAmt_ = 1;
    float rest_[dance::kPoseFloats] = {};
    float follow_[dance::kPoseFloats] = {}, followVel_[dance::kPoseFloats] = {};
    bool followSet_ = false;
    void humanize(float* pose, double beat, double t) const;
    // Hair in motion: a point behind each side of the head (where hanging hair ends) on a bouncy spring, pulled
    // along by the head and partly down by gravity; its lag behind the head is the pose's hairSwing.
    struct HairTip {
        dance::V3 x{}, v{}, target{};
        bool set = false;
    };
    HairTip hair_[2];
    void stepHair(double dt);
    // Hair physics (2026-11-27, reforce.Dancer.Hair; docs/dancers-design.md "Hair physics"): each hanging piece a
    // short chain of points (stage space) on the head, bent towards its rest shape, under gravity, kept out of the
    // body; the loose volumes' lag (a shift and a turn behind the head, on springs).
    struct HairSim {
        bool defsSet = false, set = false;
        int chains = 0;
        dance::HairChainDef def[dance::kHairChains];
        float shrink[dance::kHairChains][dance::kHairColliders] = {};  // a collider shrunk for a chain (as designed)
        dance::V3 x[dance::kHairChains][dance::kHairChainPts] = {}, xp[dance::kHairChains][dance::kHairChainPts] = {};
        // The last step's head frame, placement, scale and body (stage space), to sub-step between.
        dance::Frame head;
        dance::V3 place{};
        float k = 1;
        dance::HairCollider col[dance::kHairColliders];
        // Volume lag: a point following the head center, and a frame following its turn (stage space).
        dance::V3 jp{}, jv{}, lw{};
        dance::Frame lag;
    };
    HairSim sim_;
    dance::HairState hairOut_;
    // The look's hair and hat round the head, held off the floor in floor work (made on the first floor move).
    dance::HeadExtent headExt_;
    bool headExtSet_ = false;
    float hairAmt_ = 1;  // reforce.Dancer.Hair: 0 the classic swing, 1 hair physics as designed, 2 loose
    bool longHair_ = true;  // reforce.Dancer.LongHair: long hair bends (three columns) / the rigid tube turning
    void stepHairSim(double dt);

public:
    // Hair swing (head frame, per unit length) as last stepped, for tests.
    dance::V3 hairSwing(int side) const { return pose_.hairSwing[side & 1]; }
    // reforce.Dancer.Hair: 0 = the classic swing (two springs, each hanging piece swung whole), above 0 hair physics
    // (chains, collisions, loose volumes): 1 as designed, 2 loose (softer shapes, more lag).
    void setHairMotion(float amount) { hairAmt_ = std::clamp(amount, 0.0f, 2.0f); }
    bool hairPhysics() const { return hairAmt_ > 0.001f; }
    // reforce.Dancer.LongHair (with hair physics): 1 = long hair bends along three columns (back, left, right; the
    // tube drawn bent), 0 = the tube turns whole towards one chain (as before 2026-11-27). A change starts the hair
    // again from rest.
    void setLongHair(bool bend) {
        if (bend == longHair_) return;
        longHair_ = bend;
        sim_.defsSet = sim_.set = false;
    }
    bool longHair() const { return longHair_; }
    // The hair sim's output as last stepped (character space; tests), and the body it collides with.
    const dance::HairState& hairState() const { return hairOut_; }
    void hairBody(dance::HairCollider out[dance::kHairColliders]) const;
    float hairShrink(int chain, int collider) const { return sim_.shrink[chain][collider]; }
    const dance::HairChainDef& hairChain(int chain) const { return sim_.def[chain]; }
    // The head frame as last stepped (character space).
    dance::Frame headNow() const { return dance::headFrame(sk_, pose_); }
    // The head's center and radius on the stage as last stepped (where buildBody puts them).
    dance::V3 headWorld() const { return worldOf(headNow().o); }
    float headRadiusWorld() const { return sk_.headR * scale_; }
    const dance::Skeleton& skeleton() const { return sk_; }
    // Tests: step only the hair with this pose (full size, standing where the dancer stands).
    void stepHairWithPose(const dance::DancePose& p, double dt) {
        pose_ = p;
        scale_ = sk_.size;
        placeStunt();
        stepHair(dt);
        stepHairSim(dt);
    }

private:
};

}  // namespace reforce::engine
