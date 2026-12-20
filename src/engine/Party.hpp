#pragma once
// reforce extension (Peter 2026-11-28, docs/dancers-design.md "Confetti and balloons"): party props dropped on the
// dancers by hand (beatset confetti / balloons / partyclear, the Dancers card). They live on the stage, in stage
// units (the dancers' world: x right, y up, z towards the camera, the floor at y = 0), and are drawn by the stage pass
// as extra body parts (render/DancerPipeline), so they share the dancers' depth, light, outlines, floor reflection and
// shadows.
//
//   - Both cover all of the floor that shows (the wall of visuals to the frame's bottom edge, side to side).
//   - Confetti: small paper strips (some metallic) fall from above the frame over the floor, tumbling and fluttering
//     (slower while they lie flat to the air), land and lie flat on the floor, and stay. A dancer's foot shuffling
//     through kicks them up again. Cleared: they shrink away.
//   - Balloons: glossy party balloons float down slowly (air-filled: heavy drag), bounce on the floor, roll, bump each
//     other, and are knocked around by every moving body part (each part's capsule, with its velocity from the last
//     step). Kept on the floor's area. Cleared: they pop.
//   - A light breeze (Peter 2026-11-30): slow swirling eddies drifting across the floor (curl noise: neighbors drift
//     different ways and circle round; never piling them up) nudge the balloons around on the floor a little; a balloon kicked off the floor (past the frame's sides or bottom edge) now and then catches a
//     gust that carries it back on, towards the dancers.
//
// Time: fixed substeps (kSubstep) for the flight; contacts with the dancers once per step (the bodies move per step).
// Seeded: the same drops and the same bodies give the same props.

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "engine/DancerRig.hpp"
#include "engine/RigCollider.hpp"

namespace reforce::engine::party {

inline constexpr double kSubstep = 1.0 / 120.0;
// Peter 2026-11-30: "cover the entire dance floor": drops spread over all of the floor that shows (the wall of
// visuals to the frame's bottom edge, side to side), more of them (were 900 / 24, at most 1600 / 40).
inline constexpr int kMaxConfetti = 4000;   // more: the oldest shrink away
inline constexpr int kMaxBalloons = 64;     // more: the oldest pop
inline constexpr int kConfettiDrop = 2400;  // pieces in one drop (beatset confetti with no number)
inline constexpr int kBalloonDrop = 44;     // balloons in one drop
// How far past the floor that shows (out past the frame's sides and bottom edge) a kicked balloon may roll; the
// breeze's gusts bring it back on now and then (Peter 2026-11-30).
inline constexpr float kBalloonOffFloor = 0.7f;

// Where things may be (from the stage camera; Visualizer::stepParty).
struct Stage {
    float halfWidth = 1.6f;  // half the visible width at z = 0
    float eyeZ = 4.0f;       // the camera's z (the visible width grows towards the back as (eyeZ - z) / eyeZ)
    float zBack = -0.75f, zFront = 0.3f;  // where dancers may stand
    float ceiling = 2.0f;    // the world height of the frame's top edge over z = 0
    // The floor that shows, where drops land: from the wall of visuals to where the frame's bottom edge meets the
    // floor, and side to side as wide as the frame is there (but at most floorHalfWidth: the disco floor's edge).
    float wallZ = -2.0f;
    float floorFront = 0.6f;
    float floorHalfWidth = 2.1f;
    float floorHalfWidthMax = 0;  // floorHalfWidth with the camera pulled back all the way (0: as floorHalfWidth)
    float ceilingWall = 2.4f;  // the world height of the frame's top edge over the wall (it is a straight line in z)
    // The whole floor is seen, not only the frame's view (the drone is up, Peter 2026-12-19: "also consider the stage
    // as seen by the drone"): snow falls over all of it.
    bool wide = false;
    float halfWidthAt(float z) const;
    float floorHalfWidthAt(float z) const { return std::min(halfWidthAt(z), floorHalfWidth); }
    float ceilingAt(float z) const;
};

struct Confetto {
    dance::V3 p, v;
    dance::Frame f;          // the strip: local y along it, local z its face's normal
    dance::V3 axis{0, 0, 1}; // tumble axis
    float spin = 0;          // tumble rate (rad / s)
    float flutter = 0;       // flutter phase
    float len = 0.036f, wid = 0.017f;
    dance::Rgb color;
    bool metal = false;
    bool landed = false;
    float age = 0;
    float gone = -1;         // < 0: here; >= 0 seconds into shrinking away (after `wait`)
    float wait = 0;
};

struct Balloon {
    dance::V3 p, v;
    dance::Frame f;          // local y: from the knot up
    dance::V3 w;             // angular velocity (rad / s, world)
    float r = 0.12f;
    dance::Rgb color;
    bool metal = false;
    float age = 0;
    float pop = -1;          // < 0: whole; >= 0 seconds since it popped (after `wait`)
    float wait = 0;
    // A gust carrying it back on the floor after it was kicked off (the breeze): seconds left (<= 0: none), seconds
    // into it, its direction on the floor (x, z).
    float gust = 0, gustAge = 0, gustX = 0, gustZ = 0;
    float snow = 0;          // snow settled on top (0..1; engine/Snow, Party::setSnow)
};

class Party {
public:
    explicit Party(std::uint64_t seed = 1);

    // Drops: released over about a second and a half from above the frame (n <= 0: the usual amount).
    void dropConfetti(int n = kConfettiDrop);
    void dropBalloons(int n = kBalloonDrop);
    // Confetti shrinks away and balloons pop, staggered over about a second; drops still to come are cancelled.
    void clear();
    // A balloon or a piece of confetti placed now (tests: one where it should be).
    void placeBalloon(dance::V3 p, dance::V3 v = {0, 0, 0}, float r = 0.12f);
    void placeConfetto(dance::V3 p, bool metal = false);

    // Advances by dt seconds (clamped to a quarter second). bodies[0 .. bodyCount): the dancers this step.
    void step(double dt, const Stage& stage, const dance::BodyOut* bodies, int bodyCount);
    // The lighting rig's solid shape for the next steps (engine/RigCollider; nullptr or empty: none). Kept by pointer:
    // the caller keeps it alive and updates it before each step. Balloons bounce off it, roll off or come to rest on it
    // and ride along; confetti lands on it and stays (sliding off when it shakes); none ever passes through it.
    void setRig(const stagefx::RigCollider* rig) { rig_ = rig; }
    // Air blown down from `from` (the camera drone's downwash; after step), `strength` 0..1: balloons and confetti in
    // the air in the cone under it are pushed down and out, confetti lying under it is lifted now and then.
    void blow(dance::V3 from, float strength, double dt);
    // Snow settling on the balloons (engine/Snow::settling: the share of a full cap a second; < 0 melting; 0 none): a cap on top
    // of each one that builds up while it lies still, falls off as it rolls, spins or is knocked about.
    void setSnow(float rate) { snowRate_ = rate; }
    // What the balloons rest on: the floor (null: y = 0) or the top of deep snow on it (engine/Snow::groundAt).
    void setGround(std::function<float(float, float)> ground) { ground_ = std::move(ground); }

    // Appends what to draw (stage parts, the stage pass) and the balloons' floor shadows (x, z, radius, strength).
    void parts(std::vector<dance::BodyPart>& out) const;
    void shadows(std::vector<std::array<float, 4>>& out) const;

    bool empty() const { return confetti_.empty() && balloons_.empty() && confettiQueue_ == 0 && balloonQueue_ == 0; }
    const std::vector<Confetto>& confetti() const { return confetti_; }
    const std::vector<Balloon>& balloons() const { return balloons_; }
    // Kicks so far (tests): confetti kicked up by a foot, balloon hits by a body part.
    std::int64_t kicks() const { return kicks_; }
    std::int64_t hits() const { return hits_; }
    std::int64_t blown() const { return blown_; }  // confetti lifted off the floor by blow (tests)
    std::int64_t gusts() const { return gusts_; }  // gusts that took a balloon back on the floor (tests)
    std::int64_t rigHits() const { return rigHits_; }      // balloons bouncing off the rig (tests)
    // How far balloon `b` is off the floor that shows (<= 0: on it).
    static float offFloor(const Stage& st, const Balloon& b);
    // The breeze at floor point (x, z) now (stage units a second squared on a balloon resting there; tests).
    dance::V3 breeze(float x, float z) const;

private:
    void release(const Stage& st, double dt);
    void spawnConfetto(const Stage& st);
    void spawnBalloon(const Stage& st);
    // A point on the floor that shows, even over its area (z weighted by the width there), `in` from its edges.
    // `depth` 0..1 (from the wall to the front): at that depth instead of a random one.
    void floorPoint(const Stage& st, float in, float& x, float& z, float depth = -1.0f);
    void flyConfetti(const Stage& st, double h);
    void flyBalloons(const Stage& st, double h);
    void touchDancers(const Stage& st, const dance::BodyOut* bodies, int bodyCount, double dt);
    void touchRig(double h);         // each substep: balloons against the rig (confetti passes through)
    float rand01();

    std::uint64_t rng_;
    std::vector<Confetto> confetti_;
    std::vector<Balloon> balloons_;
    int confettiQueue_ = 0, balloonQueue_ = 0;
    int confettiHere_ = 0, balloonsHere_ = 0;
    double balloonDepth_ = 0;  // balloons' depths: a golden-ratio sequence (a few dozen still spread wall to front)  // not going (gone / pop < 0), counted at each release
    double confettiRate_ = 0, balloonRate_ = 0, confettiCarry_ = 0, balloonCarry_ = 0;
    double carry_ = 0;  // substep remainder
    // The bodies' parts (segment ends) and feet at the last step, for their velocities.
    std::vector<std::vector<std::array<dance::V3, 2>>> prevParts_;
    std::vector<std::array<dance::V3, 2>> prevFeet_;
    std::int64_t kicks_ = 0, hits_ = 0, blown_ = 0, gusts_ = 0, rigHits_ = 0;
    const stagefx::RigCollider* rig_ = nullptr;
    double breezeTime_ = 0;
    float snowRate_ = 0;
    std::function<float(float, float)> ground_;
    float groundAt(float x, float z) const { return ground_ ? ground_(x, z) : 0.0f; }
    // The breeze's swirls (seeded): plane waves of a stream function, each a direction (cos, sin), a wavenumber, a
    // speed (rad / s) and a phase.
    static constexpr int kBreezeWaves = 7;
    float breezeWave_[kBreezeWaves][5] = {};
};

}  // namespace reforce::engine::party
