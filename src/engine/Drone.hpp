#pragma once
// reforce extension (Peter 2026-11-29, docs/dancers-design.md "Camera drone"): a small cartoon camera drone flies
// over the dancers, and what its camera sees is shown as a picture in picture in the bottom right corner
// (render/DancerPipeline draws the stage a second time from its camera). Set off by hand (the Dancers card; beatset
// drone on|off; session only), only with the dance floor. Pure C++ (no Metal), seeded, unit-tested
// (tests/test_engine_drone.cpp); this module only decides where the drone is, where its camera looks, and what it
// looks like (stage parts, drawn like the dancers' body parts).
//
//   - Flight: a spring towards a goal that moves with the shot, so it lags and overshoots a little like a real one;
//     it tilts into its acceleration and hovers with a small wobble. It flies in from above one side of the frame and
//     leaves up and out the other.
//   - Shots, a new one every 4 bars (on a bar line, seeded, never the same twice running), all looking towards the
//     wall of visuals or down at the floor, never back towards the audience (the room behind the stage camera is not
//     built): overhead (a slow pass straight over the crowd, looking down), fly-through (low over the heads towards
//     the wall, pulling up at the end), orbit (an arc round the front of the crowd, looking in), reveal (from close
//     over one dancer, rising and pulling back to the whole floor and the wall), follow (hovering in front of one
//     dancer, staying with them as they move).
//   - The camera is on a gimbal: it turns smoothly on its own and keeps the horizon level (looking straight down, the
//     top of the picture is towards the wall).
//   - Downwash: under it the low fog is pushed away and balloons and confetti are blown about (Visualizer).
//   - Options (Peter 2026-11-30; the Visualizer decides who, the drone how): follow one dancer (a dancer busting a
//     move): the follow shot on them, framed for floor work, held until let go (then a new shot); and a glance: the
//     camera turns briefly to one dancer and up a little (where a heart someone sent rises), then back to the shot.
//
// Stage units: the dancers' world (x right, y up, z towards the camera, the floor at y = 0, a dancer about 1 tall).

#include <cstdint>
#include <vector>

#include "engine/DancerRig.hpp"
#include "engine/RigCollider.hpp"

namespace reforce::engine::drone {

// Where things are (from the stage camera; Visualizer::stepDrone).
struct Stage {
    float halfWidth = 1.6f;   // half the visible width at z = 0
    float eyeZ = 8.0f;        // the stage camera's z (the visible width grows towards the back)
    float ceiling = 3.0f;     // world height of the frame's top edge over z = 0
    float wallZ = -2.0f;      // the wall of visuals
    float floorBack = -0.75f, floorFront = 0.3f;  // where the dancers stand
    // The mirror ball (radius 0: none): kept clear of, its cable too.
    dance::V3 ball{0, 0, 0};
    float ballRadius = 0;
    // Cables hanging straight up out of the frame (stage x, z; from y up): kept clear of like the ball's (the VIP
    // sign's, Peter 2026-12-11: "Have the drone keep clear of the VIP cables").
    struct Cable {
        float x = 0, z = 0, bottom = 0;
    };
    std::vector<Cable> cables;
    // The lighting rig's solid shape (null or empty: none; engine/RigCollider): never touched (kRigClearance).
    const stagefx::RigCollider* rig = nullptr;
    float halfWidthAt(float z) const;
};

enum class Shot : std::uint8_t { Overhead, FlyThrough, Orbit, Reveal, Follow };
inline constexpr int kShots = 5;
const char* shotName(Shot s);
inline constexpr double kShotBeats = 16;  // 4 bars
inline constexpr float kSize = 1.3f;      // the drone's size (1: about 0.36 across the props; a dancer is about 1 tall)
inline constexpr double kGlanceSeconds = 3.5;  // how long a glance holds (turning there and back included)
// The lighting rig (Peter 2026-12-11: "make the 3D space feel physically plausible without weird unrealistic unmodeled
// intersections"): the drone (about .47 across its props: a radius of .24) plans to keep kRigClearance from every part
// of it (the truss, the lights under it, the chains), over where the rig will be in the next kRigLookahead seconds (its
// own plan, RigCollider::sweepDy: out of the way of the truss coming down or going up in time), and is never let
// nearer than kRigMinGap (a last resort: the plan alone keeps it farther in the tests).
inline constexpr float kRigClearance = 0.42f;
inline constexpr float kRigMinGap = 0.32f;
inline constexpr float kRigLookahead = stagefx::kRigSweepSeconds;

// The drone's camera (gimbal stabilized): where it is, where it looks, which way is up in its picture.
struct View {
    dance::V3 eye{0, 1.5f, 2.0f};
    dance::V3 forward{0, 0, -1};
    dance::V3 up{0, 1, 0};
    float fovY = 54.0f;  // degrees
};

class Drone {
public:
    enum class Phase { Gone, Arriving, Flying, Leaving };

    explicit Drone(std::uint64_t seed = 1);
    void set(bool on);
    bool wanted() const { return want_; }
    bool active() const { return phase_ != Phase::Gone; }
    Phase phase() const { return phase_; }
    // Gone with the dance floor: it leaves (as turned off).
    void clearAway() { set(false); }

    Shot shot() const { return shot_; }
    // This shot now, until the next change (tests; beatset droneshot).
    void setShot(Shot s);

    // Who to film, set before each step (body indices into step's bodies; -1: nobody). `follow`: the follow shot on
    // that dancer, held while set (framed for floor work: their whole body, from a little higher and further back);
    // let go, a new shot starts at once. `glanceAt`: the dancer a glance (below) looks at; `glancePoint`: what it
    // looks at with them (a heart they sent rising over them; null: a little over their head).
    void aim(int follow, int glanceAt, const dance::V3* glancePoint = nullptr);
    // Turns the camera for kGlanceSeconds to the glance dancer and point (aim), framed on both (the point in the
    // upper part of the picture, the dancer under it), then back to the shot. Again while one runs: starts over.
    void glance(double seconds = kGlanceSeconds);
    int following() const { return following_ ? subject_ : -1; }
    // 0..1: how far the camera is turned to the glance now (0: none running).
    float glancing() const { return glanceW_; }

    // beat: the running beat count; beatsPerSecond: the tempo (<= 0: 2). bodies[0 .. bodyCount): everyone it may
    // film; bodies[0 .. crowdCount) the dancers (-1: all): the crowd it frames and picks its own shots' subjects
    // from. Past them only by aim's follow (the bottle service's servers, Peter 2026-12-09).
    void step(double dt, double beat, double beatsPerSecond, const Stage& st, const dance::BodyOut* bodies,
              int bodyCount, int crowdCount = -1);

    // The drone as stage parts (body, arms, motors, spinning props, lights, the camera on its gimbal).
    void parts(std::vector<dance::BodyPart>& out) const;
    dance::V3 position() const { return p_; }
    dance::V3 velocity() const { return v_; }
    const dance::Frame& frame() const { return frame_; }
    View view() const;
    // 0..1: how much of the picture in picture shows (comes in once it is on its way, goes as it leaves).
    float feed() const { return feed_; }
    // 0..1: how hard its downwash reaches the floor under it (lower: stronger).
    float wash() const;
    // The dancer (body index) a follow or reveal shot is on (-1: none).
    int subject() const { return subject_; }
    double flown() const { return time_; }  // seconds since it came on (tests)

private:
    struct Crowd {
        float cx = 0, cz = -0.3f, x0 = -0.5f, x1 = 0.5f;
        int n = 0;
    };
    float rand01();
    void pickShot(double beat, const Crowd& crowd, int bodyCount);
    dance::V3 goal(const Stage& st, const Crowd& crowd, const dance::BodyOut* bodies, int bodyCount,
                   dance::V3& look) const;
    dance::V3 keepClear(const Stage& st, dance::V3 p) const;
    // The lighting rig: the least distance from p to it now and over the next `ahead` seconds of its motion; a free
    // point near g (over it, or aside: the nearest, preferring where it went last); the goal to fly to now (g, or a
    // waypoint over or round the rig when the straight way crosses it).
    float rigGap(const Stage& st, dance::V3 p, float ahead) const;
    dance::V3 rigFree(const Stage& st, dance::V3 g);
    dance::V3 rigRoute(const Stage& st, dance::V3 g, bool room);

    std::uint64_t rng_;
    bool want_ = false;
    Phase phase_ = Phase::Gone;
    Shot shot_ = Shot::Overhead;
    bool shotForced_ = false;
    double shotStart_ = 0, shotEnd_ = 0, beat_ = 0;
    float side_ = 1;      // the shot's direction (+1 / -1)
    float offset_ = 0;    // the shot's sideways offset (-1..1)
    int subject_ = -1;
    float entrySide_ = 1;
    double time_ = 0, phaseTime_ = 0;
    dance::V3 p_{0, 3, 0}, v_{0, 0, 0}, accel_{0, 0, 0};
    dance::V3 up_{0, 1, 0};
    float yaw_ = 0;          // heading (rad, about y; 0 = facing -z, the wall)
    dance::V3 camFwd_{0, -0.3f, -1};
    float rotor_ = 0;
    float feed_ = 0;
    float strobe_ = 0, rec_ = 0;
    dance::Frame frame_;
    bool started_ = false;
    int follow_ = -1, glanceAt_ = -1;
    bool hasGlancePoint_ = false;
    dance::V3 glancePoint_{0, 0, 0};
    bool following_ = false;
    double glanceTime_ = 0, glanceLeft_ = 0;  // seconds into / left of the glance
    float glanceW_ = 0;
    dance::V3 rigLast_{0, 0, 0};  // the last free point it took (hysteresis: it keeps to one way round)
    bool rigLastSet_ = false;
public:
    float rigMinGap() const { return rigMinGap_; }  // the least distance to the rig seen (tests)
    int rigPushes() const { return rigPushes_; }    // flight substeps the plan let it nearer than kRigMinGap (tests)
private:
    float rigMinGap_ = 1e9f;
    int rigPushes_ = 0;
};

}  // namespace reforce::engine::drone
