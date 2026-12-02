#pragma once
// reforce extension (Peter 2026-11-28, docs/dancers-design.md "Mirror ball, low fog and CO2"): special moments for the
// dance floor, set off by hand (the Dancers card; beatset mirrorball, fog, co2, co2drops). Pure C++ (no Metal),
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
// magenta, rgb (the left projector red, the middle green, the right blue), cycle (all the same, a new color every 4
// bars).
const std::vector<std::string>& laserColorNames();
bool laserColorKnown(std::string_view name);
// Projector p (0 left, 1 middle, 2 right) in color `name` at bar `bar`.
dance::Rgb laserColor(std::string_view name, int p, double bar);
inline constexpr const char* kDefaultLaserColor = "green";

// Lasers: three projectors at the back of the stage, over the dancers' heads, throw fans of thin beams out over the
// floor towards the camera. On: from the next beat; off: at once. A pattern holds 4 bars, then the next (seeded, never
// the same twice): sweep (fans swing side to side), scan (wide fans tilting from the floor to over the camera and back
// on the beats), cross (single beams crossing between the projectors), tunnel (a turning cone of beams from the
// middle, seen down its length). Each beat a little flash; a drop changes the pattern at once with a bigger one.
class Lasers {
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

    void set(bool on) { want_ = on; }
    bool wanted() const { return want_; }
    bool active() const { return level_ > 0.0f || want_; }
    float level() const { return level_; }
    Pattern pattern() const { return pattern_; }
    void setPattern(Pattern p) { pattern_ = p; }  // until the next change (a 4-bar line or a drop)
    // drop: SYNC_DROP (a rise past .5 is a drop).
    void step(double dt, double beat, double drop);
    // The beams (and their dots) for colors `color` at the beat of the last step.
    void streaks(const Stage& st, std::string_view color, std::vector<Streak>& out) const;

private:
    bool want_ = false, armed_ = false;
    float level_ = 0, flash_ = 0;
    double beat_ = 0, lastBeat_ = -1, patternBar_ = 0, lastDrop_ = 0;
    bool beatSeen_ = false;
    Pattern pattern_ = Pattern::Sweep;
    std::uint32_t picks_ = 0;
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

}  // namespace reforce::engine::stagefx
