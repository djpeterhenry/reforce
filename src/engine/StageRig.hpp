#pragma once
// reforce extension (Peter 2026-12-11, a prototype; docs/dancers-design.md "Lighting rig"): a "big moment" for the
// dance floor. Peter: "some additional lighting and laser rigging structure that could maybe hang from the ceiling above
// the dance floor and descend and be super showy and impressive. I'd want everything to interact in a fun way with it,
// like the smoke with the lights, and the balloons and confetti." He picked a lighting truss and said "prototype both"
// shapes: a halo (a ring of box truss) and a rectangle.
//
// The rig is hidden above the frame. Started (by hand: the Lights card's Rig, beatset rig on), it comes down on its four
// chain hoists (about 8 bars, eased, heavy: a little bounce and swing as it stops; quicker when started on a drop),
// hangs just over the dancers' heads for its show (until turned off, or 16 bars), then goes back up and is gone (nothing hangs there between
// moments, like the prism). On it: ten moving-head beam lights throwing tight punchy beams in moves locked to the beat
// (a fan snapping open, pillars round the dancers, crossing beams, all on one dancer, a swirl, a wave, beams out over
// the crowd, a turning crown; a new one every 2 bars, seeded, never the same twice running), LED strips along the
// truss chasing and pulsing on the beat, and four blinders facing the crowd that hit on the drop (a strobe
// through its first two beats). A drop while it comes down or during the show lands the big hit on the drop.
//
// Pure C++ like the rest of engine/StageFx: this decides where everything is and when (unit-tested,
// tests/test_engine_rig.cpp); render/DancerPipeline draws the truss and fixtures as stage parts, the beams in the haze,
// the low fog and the CO2 smoke (with the dancers' shadows), and their light on the dancers, the floor, the balloons and
// the confetti.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/DancerRig.hpp"
#include "engine/RigCollider.hpp"
#include "engine/StageFx.hpp"

namespace reforce::engine::stagefx {

// The truss's shape (reforce.Dancer.RigShape, beatset rigshape; Peter 2026-12-11: "prototype both").
enum class RigShape { Halo, Rect };
const char* rigShapeName(RigShape s);  // halo, rect
std::optional<RigShape> parseRigShape(std::string_view s);

// The beams' colors (reforce.Dancer.RigColor, beatset rigcolor): mixed (white, a colored move now and then, the hits
// always white; the default; "looks" until Peter 2026-12-11: "Rename it to 'Mixed'", still read as mixed), white
// (every move white), lasers (the lasers' color, reforce.Dancer.LaserColor).
const std::vector<std::string>& rigColorNames();
bool rigColorKnown(std::string_view name);  // (a name, or the old "looks")
std::string canonicalRigColor(std::string_view name);  // "looks" -> "mixed"; others as they are
inline constexpr const char* kDefaultRigColor = "mixed";

inline constexpr int kRigHeads = 10;            // moving heads on the truss (Peter: "8-12")
inline constexpr double kRigStrobeBeats = 2.0;  // the hit's strobe: a flash every sixteenth this long, then on the beats
inline constexpr float kRigHaloDepth = 1.5f;  // the halo's half depth at most (front to back) ...
inline constexpr float kRigHaloBack = -1.5f;  // ... its back's middle line (z): clear of what is at the back
inline constexpr int kRigBlinders = 4;          // two-lamp blinders on the front, facing the crowd
inline constexpr double kRigLowerBeats = 32;    // coming down: 8 bars ...
inline constexpr double kRigFastLowerBeats = 8; // ... 2 started on a drop
inline constexpr double kRigLandBeats = 4;      // a drop while it comes down: the rest of the way in a bar
inline constexpr double kRigShowBeats = 64;     // the show: 16 bars ...
inline constexpr double kRigDropShowBeats = 32; // ... and at least 8 more after a drop in it
inline constexpr double kRigMoveBeats = 8;      // a move: 2 bars
// The guests' hearts (Peter 2026-12-11, the heart meter: "hearts during the show aim beams"): a heart from a dancer's
// guest turns kRigHeartHeads beams onto that dancer (2 when the cap is near) for kRigHeartBeats, then they glide back
// into the move over kRigHeartGlideBeats; at most kRigHeartCap heads at once (the move stays readable: the rest keep
// it; rapid hearts take the oldest aimed heads first).
inline constexpr int kRigHeartHeads = 3;
inline constexpr int kRigHeartCap = 6;
inline constexpr double kRigHeartBeats = 1.0;
inline constexpr double kRigHeartGlideBeats = 0.75;
// A heart-brought show (the heart meter): kRigShowBeats from its hit whatever the hold setting; a fill whose turn is
// the rig while it is out: kRigHeartMoreBeats more from now and a fresh hit.
inline constexpr double kRigHeartMoreBeats = 32;
inline constexpr double kRigCloseBeats = 4;     // the beams close and go out over a bar ...
inline constexpr double kRigRaiseBeats = 16;    // ... then it goes back up: 4 bars
inline constexpr float kRigHalfAngle = 0.05f;   // a beam's half-angle (rad; about 6 degrees across: a tight beam)
inline constexpr float kRigReach = 6.0f;        // a beam fades out in the air by here (never up to the camera)
inline constexpr float kRigHangY = 1.74f;       // the truss's middle when it hangs (a dancer is about 1 tall)
inline constexpr float kRigRake = 0.12f;        // rad: the front raised, the back lowered (seen from the floor)
inline constexpr float kRigZ = -0.5f;           // the middle of the floor the dancers use
inline constexpr float kRigTruss = 0.17f;       // the box truss's section (about 29 cm)

// One moving head's beam, for the renderer: from the lens `o` along `dir` (unit), a cone of half-angle `half`, its
// color times its level (0: off).
struct RigBeam {
    dance::V3 o, dir{0, -1, 0};
    float half = kRigHalfAngle;
    float reach = kRigReach;
    dance::Rgb color{1, 1, 1};
    float level = 0;
};

// A beam's shadows (the dancers', the balloons'): across its cone, kRigShadowRes x kRigShadowRes bins (row-major,
// -1..1 each way along e1 and cross(dir, e1), as a fraction of the cone's radius at each distance), the distance along
// the beam of the nearest part its light meets there. `bins` is lowered where a part is nearer; start it at
// kSheetOpen. Parts thinner than 2 cm (confetti, hair strands' tips) are left out. A part blocks from its far side on
// (each capsule as balls along its axis), so it never shadows its own lit half; what is behind it is dark.
inline constexpr int kRigShadowRes = 24;
void rigShadow(const RigBeam& b, dance::V3 e1, const dance::BodyPart* parts, std::size_t count, float* bins);
// The first axis of a beam's shadow map (any way across it; the renderer gets it with the beam).
dance::V3 rigShadowAxis(dance::V3 dir);
// A glint on something small and shiny in the beams (the camera drone, its middle `p`, about `r` round): the beams'
// light there, stronger on a beam's axis, as a dot just in front of it towards the camera at `eye` (it flashes as a
// beam sweeps across it). False when no beam reaches it.
bool rigGlint(const std::vector<RigBeam>& beams, dance::V3 p, float r, dance::V3 eye, Streak& out);

class Rig {
public:
    enum class Phase { Gone, Lowering, Show, Closing, Raising };
    // Fan: snapping open on the bar, closing through it (the drop's hit). Pillars: straight down round the dancers,
    // the two halves on alternate beats. Cross: beams scissoring across the middle to the floor on the other side.
    // Converge: all on one dancer, opening a little at the end of each bar. Swirl: a slow ballyhoo, every beam turning.
    // Wave: a tilt rippling round the ring. Flyout: out over the crowd, snapping wide and narrow on the beat. Crown:
    // leaning in under the middle, a chase running round on the sixteenths.
    enum class Move { Fan, Pillars, Cross, Converge, Swirl, Wave, Flyout, Crown };
    static constexpr int kMoves = 8;
    static const char* moveName(Move m);
    static const char* phaseName(Phase p);  // gone, lowering, show, closing, raising

    explicit Rig(std::uint64_t seed = 1);
    void setShape(RigShape s) { shape_ = s; }
    // How long the show lasts (Peter 2026-12-11: "when I manually trigger the trusses, I'd like them to stay down until
    // I ask them to go back up. Or at least I'd like that option"): held (the default), until stop(); else
    // kRigShowBeats from the first hit (a drop in it: kRigDropShowBeats more at least). Held, a drop is still a new hit.
    void setHold(bool on) { hold_ = on; }
    bool hold() const { return hold_; }
    // This show timed whatever the hold setting (the heart meter's: kRigShowBeats, then up); false: as the setting
    // says again (the DJ took it over). Cleared when it is gone.
    void setTimed(bool on) { timed_ = on; }
    bool timed() const { return timed_; }
    // More show: at least `beats` from now and a fresh hit on the next bar line (closing or going up: back to the
    // show / down again).
    void more(double beats);
    // A guest's heart (their dancer is targets[target] in step): beams onto them for a beat (kRigHeartHeads; see
    // above); while it is coming down or showing. Returns the heads turned (0: not now).
    int heart(int target);
    int heartHeads() const;  // heads on a heart's dancer now (tests, status)
    RigShape shape() const { return shape_; }
    // The beams' colors (rigColorNames) and the lasers' color (for "lasers").
    void setColor(std::string_view rigColor, std::string_view laserColor);

    // Start the moment: it comes down (kRigLowerBeats; kRigFastLowerBeats with `onDrop`, the hit at once). While it is
    // going back up it comes down again from where it is. Already down or coming down: nothing.
    void start(bool onDrop = false);
    // Back up early: the beams close on the next bar line, then up.
    void stop();
    // Gone with the dance floor: the beams out at once, up quickly (no hit, no show).
    void clear();
    // drop: SYNC_DROP (a rise past .5 is a drop). targets: where the beams may converge (the dancers' chests).
    void step(double dt, double beat, double beatsPerSecond, double drop, const Stage& st,
              const std::vector<dance::V3>& targets);

    bool active() const { return phase_ != Phase::Gone; }
    bool running() const { return phase_ == Phase::Lowering || phase_ == Phase::Show; }  // (not closing or going up)
    Phase phase() const { return phase_; }
    Move move() const { return move_; }
    void setMove(Move m);  // until the next move line (tests, views)
    float down() const { return down_; }          // 0 above the frame .. 1 hanging
    dance::V3 center() const { return frame_.o; }  // the truss's middle
    const dance::Frame& frame() const { return frame_; }  // its frame (y up through the ring, raked and swinging)
    float blinder() const { return blind_; }      // 0 .. ~1.3: the blinders' hit
    float strobe() const { return strobe_; }      // 0 / 1: the strobe flashing now
    int hits() const { return hits_; }            // big hits so far (tests)
    int moves() const { return movesStarted_; }   // moves started so far (tests)

    // The truss, its LED strips, the chain hoists, the moving heads and the blinders as stage parts.
    void parts(std::vector<dance::BodyPart>& out) const;
    // The beams (one a head; level 0 while off).
    void beams(std::vector<RigBeam>& out) const;
    // The heads' lenses (a glow, bigger turned to the camera), the blinders' lamps, the LED strips' glow.
    void streaks(const Stage& st, std::vector<Streak>& out) const;
    // The blinders' and the strobe's light on the stage.
    void lights(std::vector<SparkLight>& out) const;
    // Its solid shape now (engine/RigCollider: the truss segments' outer boxes, the fixtures and chains as capsules,
    // its motion over the last step); cleared while gone. Built from what parts() draws.
    void collider(RigCollider& out) const;
    // How far its middle will move in y over the next `seconds` (its plan: coming down, closing, going up).
    float sweepDy(float seconds) const;

    // Where head i hangs (its tilt axis) and which way it faces out (horizontal, unit); the ring's radius / the
    // rectangle's half sizes. (Tests.)
    dance::V3 headMount(int i) const;
    dance::V3 headDir(int i) const { return dir_[std::size_t(i)]; }
    float headLevel(int i) const { return level_[std::size_t(i)]; }

private:
    struct Layout {
        std::vector<dance::V3> path;  // the truss's middle line (local, a closed loop)
        dance::V3 mid{0, 0, 0};       // its middle (local)
        std::array<dance::V3, kRigHeads> head{};   // where the heads hang (local)
        std::array<dance::V3, kRigHeads> out{};    // which way each faces out (local, horizontal)
        std::array<float, kRigHeads> around{};     // 0..1 round the loop (the chases)
        std::array<dance::V3, kRigBlinders> blind{};
        std::array<dance::V3, 4> pick{};           // the chain hoists
    };
    void layout(const Stage& st);
    void hit(double beat);
    void startMove(double beat, bool snap);
    dance::V3 world(dance::V3 local) const { return frame_.point(local); }
    // The truss's box section: the outward normal at each path vertex (mitred), a corner of it (so -1/1 out, su -1/1
    // up), segment j's outer box; the fixtures (hoists, chains, heads, blinders) as parts. Shared by parts() and
    // collider(), so what is drawn is what is solid.
    std::vector<dance::V3> cornerNormals() const;
    dance::V3 corner(const std::vector<dance::V3>& nrm, std::size_t j, float so, float su) const;
    RigBox segmentBox(std::size_t j) const;
    void fixtures(std::vector<dance::BodyPart>& out, std::vector<char>* moving = nullptr) const;
    dance::V3 target(int i, double beat, float& level, float& snap) const;
    dance::Rgb color(int i) const;
    std::uint32_t next();

    RigShape shape_ = RigShape::Halo;
    bool hold_ = true, timed_ = false;
    std::array<int, kRigHeads> heartTarget_{};    // the dancer (targets_) head i is on for a heart; -1: none
    std::array<double, kRigHeads> heartBeat_{};   // when (beat)
    std::string color_ = kDefaultRigColor, laserColor_ = kDefaultLaserColor;
    Phase phase_ = Phase::Gone;
    Move move_ = Move::Fan;
    std::uint32_t rng_;
    float down_ = 0, downFrom_ = 0;
    double progress_ = 0, lowerBeats_ = kRigLowerBeats;
    double bps_ = 2.0;  // (the last step's beats a second: sweepDy)
    double moveStart_ = 0, showEnd_ = 0, closeStart_ = 0, beat_ = 0, lastBeat_ = -1, lastDrop_ = 0;
    bool beatSeen_ = false, fast_ = false, hitPending_ = false, stopping_ = false, hitDone_ = false, quickUp_ = false;
    double time_ = 0, hitTime_ = -1e9, hitBeat_ = -1e9, landTime_ = -1e9, popTime_ = -1e9;
    float blind_ = 0, strobe_ = 0, master_ = 0, swingVel_ = 0;
    int hits_ = 0, movesStarted_ = 0, look_ = 0, focus_ = 0, lastMove_ = -1;
    float moveSeed_ = 0;
    Layout lay_;
    float upY_ = 3.5f, hangY_ = kRigHangY, layoutKey_ = -1.0f;
    dance::Frame frame_, prevFrame_;
    float stepDt_ = 0;
    std::array<dance::V3, kRigHeads> dir_{};
    std::array<float, kRigHeads> level_{};
    std::vector<dance::V3> targets_;
};

}  // namespace reforce::engine::stagefx
