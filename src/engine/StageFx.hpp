#pragma once
// reforce extension (Peter 2026-11-28, docs/dancers-design.md "Mirror ball, low fog and CO2"): special moments for the
// dance floor, set off by hand (the Dancers card; beatset mirrorball, fog, co2, droplooks). Pure C++ (no Metal),
// seeded by nothing (no randomness), unit-tested (tests/test_engine_stagefx.cpp). The stage pass draws them
// (render/DancerPipeline): this module only decides where things are and when.
//
//   - MirrorBall: a mirror ball lowers on its cable from above the frame (about 3.5 s), swings a little as it stops,
//     and on the next bar line two pin spots click on (a flash). The ball turns (one turn per 64 beats) and throws
//     spots over the floor, the dancers and the wall of visuals, its beams showing in the haze. Off: the spots click
//     off on the next beat and the ball goes back up.
//   - Fog: low fog rolls in from the sides of the floor (8 s) and lies around the dancers' shins; their feet stir it
//     (a small grid of how much fog was pushed away, which slowly fills back in); floor work sweeps it aside. Off: it
//     thins away (9 s).
//   - CO2: cryo jets (four along the back, in front of the visuals, and one at each front corner, leaning in) blast
//     up for 1.6 s from the next beat (all at once), or one after another a sixteenth apart, a sweep every two beats,
//     four of them (chase; since Peter 2026-12-01, about 1.4 blasts of smoke, each jet pausing between its blasts).
//     They blow out
//     smoke puffs that shoot up, slow, curl over, sink and spread over the floor in billowing clouds, thinning away
//     over half a minute or so (below; Peter 2026-12-01; the plume that vanished about 1.5 s after the jets closed,
//     leaving a little fog on the floor, was removed the same day: "always use linger").
//   - Lasers and cold-spark fountains (below; Peter 2026-11-28).
//
// Stage units: the dancers' world (x right, y up, z towards the camera, the floor at y = 0, a dancer about 1 tall).

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/DancerRig.hpp"

namespace reforce::engine::stagefx {

// Where things are (from the stage camera; Visualizer::stepStageFx).
struct Stage {
    float halfWidth = 1.6f;  // half the visible width at z = 0
    float eyeZ = 8.0f;       // the camera's z (the visible width grows towards the back as (eyeZ - z) / eyeZ)
    float wallZ = -2.0f;     // the wall of visuals (the floor stops there)
    float zFront = 2.0f;     // the front of the fog's grid
    float ceiling = 3.8f;    // world height of the frame's top edge above the ball's spot (z = kBallZ)
    float hangY = 3.0f;      // where the ball's center hangs
    float halfWidthAt(float z) const;
};

// ---- mirror ball

// The pin spots' colors (reforce.Dancer.BallColor, the Dancers card's Spots; Peter 2026-11-28): each spot's color and
// how much it takes of the visuals' colors on its side of the frame instead (0..1).
struct SpotColors {
    std::array<dance::Rgb, 2> color;
    std::array<float, 2> visuals{0, 0};
};
// The names, in the order the card lists them: white (warm white, a quarter from the visuals; the default), visuals,
// red, blue, green, purple, pink, amber, redblue (the left spot red, the right one blue).
const std::vector<std::string>& spotColorNames();
std::optional<SpotColors> spotColors(std::string_view name);
inline constexpr const char* kDefaultSpotColor = "white";

inline constexpr float kBallZ = -0.9f;       // over the back half of the floor
inline constexpr float kBallRadius = 0.2f;
inline constexpr double kBallTurnBeats = 64; // one turn per 16 bars

class MirrorBall {
public:
    enum class Phase { Gone, Lowering, Waiting, Lit, Dimming, Raising };

    void set(bool on) { want_ = on; }
    bool wanted() const { return want_; }
    bool active() const { return phase_ != Phase::Gone; }
    Phase phase() const { return phase_; }

    // beat: the running beat count; beatsPerSecond: the tempo (<= 0: 2).
    void step(double dt, double beat, double beatsPerSecond, const Stage& st);

    dance::V3 center() const { return center_; }
    float radius() const { return kBallRadius; }
    // The ball's frame (origin at its center): turning about its cable, tilted by the swing.
    const dance::Frame& frame() const { return frame_; }
    // How bright each pin spot is: 0 off, 1 on, up to ~1.8 in the flash as they come on.
    float light(int k) const;
    double angle() const { return angle_; }
    float cableTop() const { return cableTop_; }
    // The ball, its cap and its cable as stage parts (fabric 6: the mirror facets, drawn by the stage pass).
    void parts(std::vector<dance::BodyPart>& out) const;

private:
    Phase phase_ = Phase::Gone;
    bool want_ = false;
    float drop_ = 0;           // 0 above the frame .. 1 hanging
    double angle_ = 0, spin_ = 0;  // rad, rad / s
    float swingX_ = 0, swingXv_ = 0, swingZ_ = 0, swingZv_ = 0;  // tilt about x (forward / back) and z (sideways)
    float light_ = 0, flash_ = 0, lightTarget_ = 0;
    double lastBeat_ = -1;
    bool beatSeen_ = false;
    dance::V3 center_{0, 5, kBallZ};
    dance::Frame frame_;
    float cableTop_ = 6;
};

// ---- low fog and CO2

inline constexpr int kGridW = 64, kGridH = 32;  // how much fog was pushed away, over the floor
inline constexpr int kMaxJets = 8;
inline constexpr double kJetSeconds = 1.6;      // one blast (all jets at once)
inline constexpr double kJetChaseSeconds = 0.55;
inline constexpr int kChaseSweeps = 4;      // a chase: this many sweeps (Peter 2026-12-01) ...
inline constexpr int kChaseSweepBeats = 2;  // ... one every this many beats (each jet then pauses between its blasts)

// A puff of CO2 smoke (drawn as a soft, turning, billowing blob: render/DancerPipeline). Each jet
// blows them out fast along its axis; a puff takes in air as it goes (it grows and slows: its speed times its size is
// kept, the way a jet spreads), turns over when its push is spent and, cold and heavy, sinks, lands and spreads out
// along the floor; slow turbulence (curl noise) carries it, the dancers push it aside, the drone's downwash blows it
// down and out. It thins as it grows (its opacity goes with mass / radius^2) and fades away (mass).
struct Puff {
    dance::V3 p, v;
    float r = 0.05f;   // radius
    float mass = 1;    // how much smoke it holds (1 when blown out)
    float age = 0;     // seconds since it was blown out
    float cold = 1;    // 1 fresh from the jet .. 0 warmed to the room: how heavy it is (it sinks) and how white
    float seed = 0;    // 0..1: its own pace (fading, which way it spreads on the floor)
    // Where its smoke's detail is in the shared world-space field: the field is looked up at (point - tex), so the
    // detail moves with the smoke (tex follows it at kPuffTexFollow of its motion and settles towards its
    // neighbors': overlapping puffs show one continuous texture).
    dance::V3 tex;
    bool brief = false;  // a jet puff that hands its smoke over to the lasting ones and goes (kPuffBrief)
    float heavy = 1;   // how heavy it is next to the others (some sink faster, some hang)
};
inline constexpr int kMaxPuffs = 2000;
inline constexpr float kPuffRate = 40.0f;      // lasting puffs a second from each jet while it blows (as many brief)
inline constexpr float kPuffSpeed = 16.0f;     // units a second out of the nozzle
inline constexpr float kPuffR0 = 0.05f;        // radius at the nozzle
inline constexpr float kPuffEntrain = 0.10f;   // radius gained per unit travelled through the air
inline constexpr float kPuffKeep = 0.8f;       // speed x radius^keep stays (1: a round jet's momentum; less: carries further)
inline constexpr float kPuffSink = 1.25f;      // units / s^2: how heavy a fresh (cold) puff is
inline constexpr float kPuffWarm = 7.0f;       // seconds: e-folding of its cold (it sinks slower and goes gray)
inline constexpr float kPuffFade = 26.0f;      // seconds: e-folding of its mass (plus a slow linear thinning)
inline constexpr float kPuffThin = 0.009f;     // mass a second (linear): the last of it goes within about a minute
inline constexpr float kPuffMaxR = 0.75f;      // the biggest a puff grows
inline constexpr float kPuffRef = 0.28f;       // opacity = mass x (kPuffRef / r)^2, at most 1
inline constexpr float kPuffMaxMass = 550.0f; // more smoke than this about: the old fades faster (a blast is ~380)
inline constexpr float kPuffCrowd = 0.7f;      // units / s^2: overlapping puffs push apart (the cloud billows out)
inline constexpr float kPuffCrowdReach = 0.6f; // ... within this times the sum of their radii
inline constexpr float kPuffCell = 0.7f;       // the crowding's hash cells (its reach at most)
inline constexpr float kPuffMaxOpacity = 0.6f; // the most a single puff hides (more overlap, no outlines)
inline constexpr float kPuffBrief0 = 0.6f;     // seconds: brief puffs hand over their smoke from this age ...
inline constexpr float kPuffBrief1 = 1.2f;     // ... to this, and go (a jet blows twice as many, half as thick)
inline constexpr float kPuffFadeIn = 0.06f;    // seconds: a new puff fades in
inline constexpr float kPuffTexFollow = 0.6f;  // how much of its motion its texture follows
// How much a puff shows (0 .. kPuffMaxOpacity): its smoke (mass x (kPuffRef / r)^2) times its share (a jet puff half
// of it, its brief partner's half coming to it as that one goes) and its fade-in.
float puffOpacity(const Puff& p);
// Its share of the smoke (1 once settled; a jet puff 1/2, brief ones going to 0, lasting ones to 1).
float puffShare(const Puff& p);

class Fog {
public:
    Fog();
    void set(bool on) {
        want_ = on;
        if (on) quick_ = false;
    }
    bool wanted() const { return want_; }
    // Gone with the dance floor: off, and everything (the fog, what CO2 left) thins away in about 2 s.
    void clearAway() {
        want_ = false;
        quick_ = true;
        puffQuick_ = true;
        pending_ = false;
        chaseLeft_ = 0;
    }
    // CO2 from the next beat (now when the last one was under a sixth of a beat ago): all jets for `seconds`, or a
    // chase: kChaseSweeps sweeps (left to right, a sixteenth apart, each jet kJetChaseSeconds), one every
    // kChaseSweepBeats beats from the next.
    void fireCo2(bool chase = false, double seconds = kJetSeconds);

    void step(double dt, double beat, double beatsPerSecond, const Stage& st, const dance::BodyOut* bodies,
              int bodyCount);
    // Air blown down onto the floor (the camera drone's downwash; after step): the fog pushed away round (x, z),
    // `amount` 0..1 at the middle.
    void blow(float x, float z, float radius, float amount);

    bool active() const;          // anything to draw
    float cover() const { return cover_; }      // 0..1 how far it has rolled in from the sides
    float density() const { return density_; }  // 0..1 (thins away when turned off)
    double time() const { return time_; }       // seconds the fog has been running (its drift)
    // The grid (kGridW x kGridH, row-major from the back, 0 = untouched .. 1 = pushed away) and its area.
    const std::vector<float>& cleared() const { return grid_; }
    float gridX0() const { return gx0_; }
    float gridX1() const { return gx1_; }
    float gridZ0() const { return gz0_; }
    float gridZ1() const { return gz1_; }
    int bursts() const { return bursts_; }  // jets opened so far (tests)

    // The smoke puffs, how much smoke there is (the sum of their masses), and the clock of their
    // turbulence.
    const std::vector<Puff>& puffs() const { return puffs_; }
    float puffMass() const { return puffMass_; }
    bool puffsActive() const { return !puffs_.empty(); }
    double puffTime() const { return puffTime_; }

private:
    struct Jet {
        float x = 0, z = 0, tilt = 0;
        // When it opens and closes (time_; on < 0: not used): a blast once, a chase's sweeps overlapping (the next
        // sweep's first jets open before the last one's last jets have closed).
        struct Window {
            double on = -1, off = -1;
        };
        std::array<Window, kChaseSweeps> win{};
        float power = 1;           // ... this hard (each jet a little different, every blast)
        double carry = 0;          // puffs owed (a fraction of one)
        unsigned count = 0;        // puffs blown this blast (every other one brief)
    };
    void layoutJets(const Stage& st);
    void openSweep(double bps);
    void stir(const Stage& st, const dance::BodyOut* bodies, int bodyCount, double dt);
    void push(float px, float pz, float radius, float amount);
    void puffTick(float h, const Stage& st, const dance::BodyOut* bodies, int bodyCount, double now);
    float rand01();

    bool want_ = false, quick_ = false;
    float cover_ = 0, density_ = 0;
    double time_ = 0;
    std::vector<float> grid_, scratch_;
    float gx0_ = -2.6f, gx1_ = 2.6f, gz0_ = -2.0f, gz1_ = 2.0f;
    std::array<Jet, kMaxJets> jets_{};
    int jetCount_ = 0;
    bool pending_ = false, pendingChase_ = false, pendingFresh_ = false;
    int chaseLeft_ = 0;     // a chase's sweeps still to open ...
    int chaseBeats_ = 0;    // ... the next after this many more beat lines
    double pendingSeconds_ = kJetSeconds;
    double lastBeat_ = -1;
    bool beatSeen_ = false;
    int bursts_ = 0;
    std::vector<std::array<dance::V3, 2>> prevFeet_;
    // The smoke puffs.
    struct Blow {
        float x = 0, z = 0, radius = 0, amount = 0;
    };
    std::vector<Puff> puffs_;
    float puffMass_ = 0;
    double puffTime_ = 0;
    bool puffQuick_ = false;  // cleared away with the dance floor (until the next blast)
    std::uint64_t rng_ = 0x70756666ull;
    std::vector<dance::V3> prevRoot_;
    std::vector<dance::V3> crowd_;  // (scratch: the crowding's push on each puff, its hash)
    std::vector<dance::V3> texSum_;  // (scratch: the neighbors' textures, weighted)
    std::vector<float> texW_;
    std::vector<int> cellOf_, order_;
    std::array<Blow, 4> blows_{};
    int blowCount_ = 0;
};

// ---- lasers and cold sparks (Peter 2026-11-28)

// A line of light to draw (render/DancerPipeline's streak pass): a laser beam, a spark (a short streak along its
// motion) or a dot (where a laser lands, a projector's aperture: a glow at `a`, radius widthA).
struct Streak {
    enum Kind : std::uint8_t { Laser = 0, Spark = 1, Dot = 2 };
    dance::V3 a, b;
    float widthA = 0.01f, widthB = 0.01f;  // world units across, at each end
    dance::Rgb color;
    float bright = 1.0f;
    Kind kind = Laser;
    bool fadeEnd = false;  // a laser that ends in the air (not on a surface): faded out towards its end
};

// The lasers' colors (reforce.Dancer.LaserColor, the Dancers card's Lasers): green (the default), red, blue, cyan,
// magenta, rgb (the left projector red, the middle green, the right blue). (Cycle, a new color every 4 bars, was
// taken out 2026-12-01, Peter: "remove the 'cycle' laser coloring option"; a saved "cycle" loads as green.)
const std::vector<std::string>& laserColorNames();
bool laserColorKnown(std::string_view name);
// Projector p (0 left, 1 middle, 2 right) in color `name` at bar `bar`.
dance::Rgb laserColor(std::string_view name, int p, double bar);
inline constexpr const char* kDefaultLaserColor = "green";

// The light shows' running order (Lasers, Sheets): on from the next beat, off at once; a pattern holds 4 bars, then
// the next (seeded, never the same twice); each beat a little flash; a drop changes the pattern at once with a bigger
// one.
class LightShow {
public:
    void set(bool on) { want_ = on; }
    bool wanted() const { return want_; }
    bool active() const { return level_ > 0.0f || want_; }
    float level() const { return level_; }
    // drop: SYNC_DROP (a rise past .5 is a drop).
    void step(double dt, double beat, double drop);

protected:
    LightShow(int patterns, std::uint64_t salt) : patterns_(patterns), salt_(salt) {}
    bool want_ = false, armed_ = false;
    float level_ = 0, flash_ = 0;
    double beat_ = 0, lastBeat_ = -1, patternBar_ = 0, lastDrop_ = 0;
    bool beatSeen_ = false;
    int pattern_ = 0;
    std::uint32_t picks_ = 0;

private:
    int patterns_;
    std::uint64_t salt_;
};

// Lasers: three projectors at the back of the stage, over the dancers' heads, throw fans of thin beams out over the
// floor towards the camera (LightShow: from the next beat, 4 bars a pattern).
class Lasers : public LightShow {
public:
    // Sweep: fans swinging side to side. Scan: tilting floor to sky and back each beat. Cross: single beams crossing
    // over the middle. Tunnel: a turning cone aimed just over the camera. Fan: fans snapping wide on the beat and
    // closing through it. Chase: one beam stepping across all three projectors on the sixteenths, back and forth,
    // with a fading tail. Wave: a sheet of beams whose tilt rolls across like a wave, once a bar. Burst: on every
    // eighth, beams in new scattered directions that flash and die. Spin: four-spoke propellers, the outer two turning
    // against the middle one.
    enum class Pattern { Sweep, Scan, Cross, Tunnel, Fan, Chase, Wave, Burst, Spin };
    static constexpr int kPatterns = 9;
    static const char* patternName(Pattern p);

    Lasers() : LightShow(kPatterns, 0x6c61736572ull) {}
    Pattern pattern() const { return Pattern(pattern_); }
    void setPattern(Pattern p) { pattern_ = int(p); }  // until the next change (a 4-bar line or a drop)
    // The beams (and their dots) for colors `color` at the beat of the last step.
    void streaks(const Stage& st, std::string_view color, std::vector<Streak>& out) const;
};

// ---- laser sheets ("liquid sky"; Peter 2026-12-01: "horizontal sheets in various patterns", "swirling smoke when it
// intersects the CO2 clouds")

// A sheet of laser light: a fan scanned so fast it reads as a plane. From the aperture `o`, in the plane through it
// with normal `n`, the directions within `half` of `mid`, out to `reach` (fading over its last stretch, in the air
// short of the camera). It shows faintly in the haze, as a bright line where it cuts the dancers or the floor, and in
// the CO2 smoke as the smoke's swirling slice (render/DancerPipeline).
struct Sheet {
    dance::V3 o, n{0, 1, 0}, mid{0, 0, 1};
    float half = 0.8f;     // rad
    float reach = 8.0f;    // world units along mid
    float thick = 0.025f;  // world units
    dance::Rgb color;
    float bright = 1.0f;
    // Chopped into blades across the fan (0: whole): how many across, how much of each is lit, where they are.
    float blades = 0, duty = 1, phase = 0;
};
inline constexpr int kMaxSheets = 6;

// The shadows in a sheet (Peter 2026-12-01: "the dancers should technically occlude the laser sheets that pass through
// them from behind"): across its fan, kSheetShadowBins directions from its left edge (-half, about its normal) to
// its right (+half; the angle atan2(dot(v, cross(mid, n)), dot(v, mid)) of a way v from the aperture in its plane),
// how far its light gets: each part its plane cuts (a capsule's round cross-section there) blocks the directions it
// covers from a little past its middle on (the lit near side of a body stays lit). `bins` is lowered where a part is
// nearer; start it at kSheetOpen.
inline constexpr int kSheetShadowBins = 256;
inline constexpr float kSheetOpen = 1e4f;
void sheetShadow(const Sheet& s, const dance::BodyPart* parts, std::size_t count, float* bins);

// Sheets: horizontal sheets from the back of the stage (LightShow: from the next beat, 4 bars a pattern), in the
// lasers' colors.
class Sheets : public LightShow {
public:
    // Ceiling: one wide sheet just over the heads, breathing. Layers: three stacked sheets (knee, waist, over the
    // heads), the beat's one blazing. Lift: one sheet gliding down to the floor and back up, a bar each way. Stairs:
    // one sheet stepping down a level each beat. Rock: one sheet rolling side to side like a deck at sea. Blades: the
    // ceiling chopped into blades sweeping across. Cross: two sheets from the sides, rolled against each other,
    // swapping every two beats.
    enum class Pattern { Ceiling, Layers, Lift, Stairs, Rock, Blades, Cross };
    static constexpr int kPatterns = 7;
    static const char* patternName(Pattern p);

    Sheets() : LightShow(kPatterns, 0x7368656574ull) {}
    Pattern pattern() const { return Pattern(pattern_); }
    void setPattern(Pattern p) { pattern_ = int(p); }
    // The sheets (at most kMaxSheets) for colors `color` at the beat of the last step, and their apertures' glow.
    void sheets(const Stage& st, std::string_view color, std::vector<Sheet>& out, std::vector<Streak>& dots) const;
};

// Cold-spark fountains: five along the back in front of the visuals and one at each front corner. A burst starts on
// the next beat (now when the press came just after one) and sprays for `beats` beats (2 bars by default): sparks shoot
// up in a narrow cone, arc over, bounce and skitter on the floor, cooling from white to gold to orange. While they
// spray the fountains light the floor, the dancers and the fog warm (lights()).
inline constexpr int kMaxSparks = 6000;
inline constexpr int kSparkFountains = 7;

struct SparkLight {
    dance::V3 p;
    float level = 0;  // 0..~1.2 (flickering)
    dance::Rgb color{1.0f, 0.62f, 0.3f};  // (the sparks' warm gold; the flames' deeper orange)
    float falloff = 6.0f;                 // level / (1 + falloff x distance^2): the flames reach further
};

class Sparks {
public:
    explicit Sparks(std::uint64_t seed = 1);
    void fire(double beats = 8.0);
    void step(double dt, double beat, double beatsPerSecond, const Stage& st);
    void clear();  // stop spraying (the sparks in the air fall and fade)
    bool active() const { return !sparks_.empty() || pending_ || spraying(); }
    bool spraying() const { return time_ < until_; }
    void streaks(std::vector<Streak>& out) const;
    void lights(std::vector<SparkLight>& out) const;
    const std::vector<dance::V3>& fountains() const { return fountains_; }
    std::int64_t emitted() const { return emitted_; }
    std::int64_t bounces() const { return bounces_; }
    std::size_t count() const { return sparks_.size(); }

private:
    struct Spark {
        dance::V3 p, v;
        float age = 0, life = 1;
        float heat = 1;  // brightness scale (each spark a little different)
    };
    float rand01();
    void layout(const Stage& st);

    std::uint64_t rng_;
    std::vector<Spark> sparks_;
    std::vector<dance::V3> fountains_;
    double time_ = 0, until_ = -1, start_ = -1;
    double carry_ = 0;
    bool pending_ = false, fresh_ = false;
    double pendingBeats_ = 8;
    double lastBeat_ = -1;
    bool beatSeen_ = false;
    std::int64_t emitted_ = 0, bounces_ = 0;
};

// ---- flame pyro (Peter 2026-12-05: "prototype flame pyro effects, vaguely like the CO2. I want generative flames that
// look good")
//
// Flame projectors, the concert kind: six along the back in front of the visuals. A shot
// opens a jet's valve for `open` seconds: a column of fire shoots up about 3 m in a fifth of a second, its head rolling
// out into a fireball; when the valve closes the fire lets go of the nozzle, rises, breaks up into licks and is gone
// about kPyroBurn s later. fire(): every jet at once on the next beat (now when pressed just after one); chase: left to
// right a sixteenth apart, back right to left on the next beat, kPyroChaseSweeps sweeps; wave (Peter 2026-12-06: "a pyro
// effect that goes for 8 beats: all 6, outer, middle, inner, all 6, inner, middle, outer"): one step a beat, the jets in
// pairs from the ends in (kPyroWave). Either can repeat its pattern (fire's `repeats`): twice 2026-12-06 ("twice as long
// repeating the pattern"), back to once 2026-12-07 (Peter: "go back to normal length for each of those but leave open
// the option to repeat like now for later"); kPyroChaseRepeats / kPyroWaveRepeats are what the buttons and the drops
// use. The renderer draws each shot
// (Flame) as a volume of fire (render/DancerPipeline pyro_fs); lights() is the warm flash it throws on the floor, the
// dancers, the fog and the smoke.
inline constexpr int kPyroJets = 6;
inline constexpr int kPyroShots = 3;            // shots a jet can have burning at once
inline constexpr double kPyroShot = 0.8;        // seconds a valve stays open (fire; .4 until Peter 2026-12-06)
inline constexpr double kPyroChaseShot = 0.18;  // ... in a chase
inline constexpr int kPyroChaseSweeps = 4;      // a chase's pattern: this many sweeps, one a beat, there and back
inline constexpr int kPyroChaseRepeats = 1;     // the pattern once: 4 beats (twice 2026-12-06..07)
inline constexpr double kPyroWaveShot = 0.3;    // seconds a valve stays open in a wave's step
// A wave's steps, one a beat: which jets (bit j: jet j, left to right) fire. All six, outer, middle, inner, all six,
// inner, middle, outer.
inline constexpr std::array<std::uint8_t, 8> kPyroWave = {0x3f, 0x21, 0x12, 0x0c, 0x3f, 0x0c, 0x12, 0x21};
inline constexpr int kPyroWaveRepeats = 1;  // the pattern once: 8 beats (twice 2026-12-06..07)
inline constexpr int kPyroMaxRepeats = 8;
enum class PyroPattern { Shot, Chase, Wave };
inline constexpr float kPyroBurn = 0.9f;        // seconds the fire burns on after the valve closes
inline constexpr float kPyroHeight = 1.75f;     // a column's full height (a dancer is about 1 tall: about 3 m)
inline constexpr int kMaxEmbers = 2400;         // embers in the air at once (all jets)

// One shot's fire, for the renderer.
struct Flame {
    dance::V3 base, axis{0, 1, 0};  // the nozzle, and the way it shoots (unit; the front corners lean in a little)
    float age = 0;                  // seconds since the valve opened
    float open = float(kPyroShot);  // seconds it stays open
    float height = kPyroHeight;
    float power = 1;  // each shot a little stronger or weaker
    float seed = 0;   // 0..1: its own fire
};
// How bright a shot's fire is (0..~1): up as the column shoots up, held while the valve is open, dying away after.
float flameGlow(float age, float open);
// Whether a shot's fire is still burning.
inline bool flameBurning(float age, float open) { return age >= 0.0f && age < open + kPyroBurn; }

class Pyro {
public:
    explicit Pyro(std::uint64_t seed = 1);
    // From the next beat: every jet for `seconds` (0.1..4; Shot), a chase or a wave, its pattern `repeats` times
    // (1..kPyroMaxRepeats; 0: kPyroChaseRepeats or kPyroWaveRepeats; not for Shot).
    void fire(PyroPattern pattern = PyroPattern::Shot, double seconds = kPyroShot, int repeats = 0);
    void step(double dt, double beat, double beatsPerSecond, const Stage& st);
    // Gone with the dance floor: a shot still waiting for its beat or a chase's next sweep is called off (the fire
    // burning burns out).
    void clear();
    bool active() const;
    void flames(std::vector<Flame>& out) const;
    void lights(std::vector<SparkLight>& out) const;  // one a jet while its fire burns
    // The embers the fire throws up (Peter 2026-12-05: "More notion of wisps of flame and spark upward"): sparks
    // rising on the heat, wobbling, cooling from yellow to deep red.
    void streaks(std::vector<Streak>& out) const;
    std::size_t embers() const { return embers_.size(); }
    const std::vector<dance::V3>& jets() const { return jets_; }
    int shots() const { return shots_; }  // shots fired so far (tests)

private:
    struct Shot {
        double on = -1;  // when the valve opens (time_; < 0: unused)
        float open = 0, power = 1, seed = 0;
    };
    struct Ember {
        dance::V3 p, v;
        float age = 0, life = 1, heat = 1, phase = 0;
    };
    float rand01();
    void layout(const Stage& st);
    void shoot(int jet, double on, double open);
    void emitEmbers(double dt);
    void sweep(double bps, bool leftToRight);
    void waveStep();

    std::uint64_t rng_;
    std::vector<dance::V3> jets_;
    std::vector<dance::V3> axes_;
    std::array<std::array<Shot, kPyroShots>, kPyroJets> shot_{};
    std::vector<Ember> embers_;
    double emberCarry_ = 0;
    double time_ = 0;
    bool pending_ = false, fresh_ = false;
    PyroPattern pendingPattern_ = PyroPattern::Shot;
    double pendingSeconds_ = kPyroShot;
    int chaseLeft_ = 0;
    bool chaseRight_ = true;  // the next sweep's way
    int pendingRepeats_ = 1;
    int wave_ = -1;           // a wave's next step (-1: none)
    int waveSteps_ = 0;       // ... and its length
    double lastBeat_ = -1;
    bool beatSeen_ = false;
    int shots_ = 0;
};

// ---- lasers through a prism (Peter 2026-12-05: "Your stage lasers could hit a big diamond above the dancers and fan
// out into rainbow beams. This would be a strong drop moment.")
//
// A big round brilliant hangs over the back of the dancers, turning slowly and glinting (drawn by the gem renderer,
// render::BubblePipeline, over the stage). Quiet between drops. On a drop (fire()) white laser beams from the three
// projectors at the back, two low at the front corners and two from the sides converge on it, and it throws out fans
// of rainbow beams (each beam split into the spectrum, red to violet, the colors spreading apart as they go) that
// sweep round as it turns, faster on the drop, landing on the floor and the wall of visuals as rainbow dots; its
// facets flash in colors and it lights the stage. The moment holds kPrismFullBeats, then fades out by kPrismBeats. Through a build a single beam
// from the middle projector searches for it, finding it at the top of the build. On (set): it comes down and stays
// (every drop fires it); a drop by itself (fire() while not set): it drops in on the drop and goes back up after the
// moment. The app only does the second since Peter 2026-12-06 (the Lasers card's Prism: every drop fires it, no
// diamond waiting on stage between drops).
inline constexpr float kPrismRadius = 0.32f;       // the diamond's radius (about 55 cm: a dancer is about 1.7 m)
inline constexpr float kPrismZ = -0.55f;           // over the back of the floor (in front of the mirror ball's spot)
inline constexpr double kPrismTurnBeats = 16;      // one turn every 4 bars, quiet
inline constexpr double kPrismDropTurnBeats = 6;   // spun up by a drop (easing back over about two bars)
inline constexpr double kPrismFullBeats = 16;      // the moment at full blaze ...
inline constexpr double kPrismBeats = 32;          // ... fading out by here (8 bars)
inline constexpr int kPrismBundles = 9;            // rainbow fans leaving the diamond
inline constexpr int kPrismColors = 7;             // beams in each, red .. violet
inline constexpr int kPrismSources = 7;            // white beams in: three at the back, two front corners, two sides

// The diamond for the renderer.
struct PrismGem {
    dance::V3 center;
    float radius = kPrismRadius;
    float spin = 0;     // rad about its own axis (vertical; its table up)
    float tilt = 0.32f; // rad: its table tipped towards the camera
    float flare = 0;    // 0..~1.4: lit from inside (the beams hitting it)
    float opacity = 0;  // 0..1 (it fades in as it comes down past the frame's top)
};

// The spectrum, red (0) to violet (1), as a saturated laser color (about equally bright).
dance::Rgb spectral(float u);

class Prism {
public:
    void set(bool on) { want_ = on; }
    bool wanted() const { return want_; }
    // The drop moment, now (a drop is on a beat): it comes down fast first when it was not there.
    void fire();
    // Gone with the dance floor: off, a moment cut short (its beams fade), the diamond goes back up.
    void clear();
    // build: SYNC_BUILD (0..1 through a breakdown).
    void step(double dt, double beat, double beatsPerSecond, double build, const Stage& st, bool ballUp);
    bool active() const { return down_ > 0.0f || want_ || run_ || blaze_ > 0.0f; }
    bool firing() const { return run_; }
    // How strong the moment is now (0 quiet .. ~1.4 on the drop's beat).
    float blaze() const { return blaze_; }
    float searching() const { return search_; }
    PrismGem gem() const;
    // The beams (incoming white, outgoing rainbow) and their dots.
    void streaks(const Stage& st, std::vector<Streak>& out) const;
    // Its light on the stage (white from the diamond, colored where the fans land).
    void lights(std::vector<SparkLight>& out) const;
    int fired() const { return fired_; }  // (tests)

private:
    bool want_ = false, byDrop_ = false, run_ = false, fast_ = false, pendingSpin_ = false;
    float down_ = 0;        // 0 above the frame .. 1 hanging
    float blaze_ = 0, flash_ = 0, search_ = 0;
    double beat_ = 0, runStart_ = 0, lastBeat_ = -1, time_ = 0;
    double spin_ = 0, spinRate_ = 0;  // rad, rad a second
    bool beatSeen_ = false;
    float build_ = 0;
    dance::V3 center_{0, 5, kPrismZ}, proj_[kPrismSources];
    int fired_ = 0;
};

// What a drop sets off (reforce.Dancer.DropLooks, beatset droplooks; the Dancers card's "On drops" chips; Peter
// 2026-12-05: "Having either CO2 or sparks at the same time as flames on drops seems like overkill. I also want a way
// to sometimes get CO2 chase and pyro chase on drops. CO2 and sparks at the same time is fine."). Each drop fires one
// look, picked at random from the ones ticked, never the one before while there is another; the flames were looks of
// their own, so they never went off with the CO2 or the sparks (until 2026-12-07, below). (Before: CO2, sparks and flames each on drops or not,
// all of those on together.) Prism was a look 2026-12-05..06; it is the Lasers card's Prism now (Peter 2026-12-06: "The
// prism goes more with lasers than with CO2, sparks, and flames"), and "prism" in a saved list is skipped.
// CO2 and Sparks by themselves went 2026-12-06 too, and the CO2 chase brings the sparks (Peter: "Change the CO2 chase
// on drops option to be both CO2 chase and sparks. And get rid of the basic CO2 and Sparks on drops options"); "co2"
// and "sparks" in a saved list are skipped like "prism".
enum class DropLook { Co2Sparks, Co2Chase, Flames, FlameChase, FlameWave };
inline constexpr int kDropLookCount = 5;
inline constexpr std::uint32_t kAllDropLooks = (1u << kDropLookCount) - 1;
// CO2 + sparks: what the drops fired before (CO2 and sparks on drops on, flames off).
inline constexpr std::uint32_t kDefaultDropLooks = 1u << int(DropLook::Co2Sparks);
const char* dropLookName(DropLook l);  // co2sparks, co2chase, flames, flamechase, flamewave
std::string dropLookNames();           // "co2, sparks, ..." (for messages)
// "none" (0), "all", or a comma list of names; nullopt when a name is unknown (the old looks "prism", "co2" and
// "sparks" are skipped).
std::optional<std::uint32_t> parseDropLooks(std::string_view list);
std::string dropLooksText(std::uint32_t mask);  // "none" or "co2sparks,flames,..."
// The next drop's look: one of `mask` at random (`rng` steps), not `last` while another is ticked; -1: none ticked.
int pickDropLook(std::uint32_t mask, int last, std::uint32_t& rng);
// Two parts since 2026-12-07 (Peter: "I very frequently or even always want CO2 and sparks on drops, and sometimes want
// flames as well"): each drop picks one of the ticked CO2 looks (CO2 + sparks, CO2 chase + sparks) and, on top of it,
// how often the flames say (reforce.Dancer.DropFlames, beatset dropflames), one of the ticked flame looks. Flames no
// longer go instead of the CO2 (the 2026-12-05 "flames never with the CO2" rule is gone).
inline constexpr std::uint32_t kCo2DropLooks = (1u << int(DropLook::Co2Sparks)) | (1u << int(DropLook::Co2Chase));
inline constexpr std::uint32_t kFlameDropLooks =
    (1u << int(DropLook::Flames)) | (1u << int(DropLook::FlameChase)) | (1u << int(DropLook::FlameWave));
// How often the flames go off on drops: never, 1 drop in 3 (Peter 2026-12-07: "a fixed chance ... 1 in 3 drops"), every.
enum class DropFlames { Off, Sometimes, Every };
const char* dropFlamesName(DropFlames f);  // off, sometimes, every
std::optional<DropFlames> parseDropFlames(std::string_view s);
// Whether this drop's flames go off. Sometimes: never two drops running, an even chance after a drop without, so 1 drop
// in 3 over a set (`rng` steps).
bool dropFlamesFire(DropFlames f, bool firedLast, std::uint32_t& rng);

}  // namespace reforce::engine::stagefx
