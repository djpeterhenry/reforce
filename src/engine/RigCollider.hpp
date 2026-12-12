#pragma once
// reforce extension (Peter 2026-12-11, round 2 of the lighting rig; docs/dancers-design.md "Lighting rig"): the rig's
// solid shape, for what else is in the room. Peter: "I do want the balloons to physically interact with these trusses
// correctly ... The key idea is to make the 3D space feel physically plausible without weird unrealistic unmodeled
// intersections."
//
// engine::stagefx::Rig::collider fills it each step from the same description the truss is drawn from (Rig::parts), so
// the two cannot drift apart: each truss segment's outer box (solid: a balloon is bigger than the lattice's gaps, and
// confetti lands on a chord), and every fixture as a capsule (the moving heads, their yokes and bases, the blinders, the
// hoists' motors, the chains up out of the frame). The rig moves as one rigid body (coming down, its bounce and swing,
// going up), so a contact takes the collider's own speed at that point (velocityAt): a balloon is pushed and bounces off
// the moving truss, the way it bounces off a dancer's moving arm in engine/Party.
//
// The queries are general, for whatever needs the rig later (the camera drone, Peter: to decide): the nearest distance
// to it and which way is out, and whether a segment (a path, a line of sight, a cable) is blocked by it.

#include <array>
#include <cstdint>
#include <vector>

#include "engine/DancerRig.hpp"

namespace reforce::engine::stagefx {

// An oriented box: its center, unit axes (right-handed) and half extents along them.
struct RigBox {
    dance::V3 c;
    dance::V3 ax[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    float h[3] = {0, 0, 0};
};
// A capsule from a to b, radius r.
struct RigCapsule {
    dance::V3 a, b;
    float r = 0;
    bool moving = false;  // turns on its own (a moving head's yoke and head): nothing can lie on it
};

inline constexpr float kRigSweepSeconds = 1.5f;  // (sweepDy's look ahead)

class RigCollider {
public:
    std::vector<RigBox> boxes;
    std::vector<RigCapsule> capsules;
    // The rig's frame now and a step ago, and that step (seconds): its rigid motion.
    dance::Frame now, prev;
    float dt = 0;
    // Where it is going: how far its middle will have moved up (+) or down (-) kRigSweepSeconds from now, from its
    // own plan (coming down, the beams closing before it goes up, going up), not guessed from its speed: a rig about
    // to start up is not moving yet. The drone keeps clear of all of that sweep.
    float sweepDy = 0;

    bool empty() const { return boxes.empty() && capsules.empty(); }
    void clear();
    // After filling boxes and capsules: the bounds (quick rejects).
    void finish();
    // Whether p is within `margin` of the bounds of everything.
    bool near(dance::V3 p, float margin) const {
        return !empty() && p.x > lo_.x - margin && p.x < hi_.x + margin && p.y > lo_.y - margin &&
               p.y < hi_.y + margin && p.z > lo_.z - margin && p.z < hi_.z + margin;
    }
    // The distance from p to the rig's surface (negative inside) and the way out there (unit, world); `maxDist`: shapes
    // further than that are skipped (returns maxDist and n up when nothing is that near).
    float distance(dance::V3 p, dance::V3& n, float maxDist = 1e9f) const;
    // ... and whether the nearest shape is one that turns on its own (RigCapsule::moving).
    float distance(dance::V3 p, dance::V3& n, bool& moving, float maxDist = 1e9f) const;
    // How fast the rig's surface moves at p (world units a second): the rigid motion from prev to now.
    dance::V3 velocityAt(dance::V3 p) const;
    // Whether the segment a -> b, thickened by r, touches the rig (marched in steps of at most `step`).
    bool blocked(dance::V3 a, dance::V3 b, float r = 0.0f, float step = 0.03f) const;
    // The top of the truss (its segment boxes; the chains go on up out of the frame) and its bottom with the fixtures
    // under it (the heads), world y.
    float trussTop() const { return trussTop_; }
    float trussBottom() const { return trussBottom_; }
    dance::V3 lo() const { return lo_; }
    dance::V3 hi() const { return hi_; }

private:
    float shapeDistance(std::size_t i, dance::V3 p, dance::V3& n) const;
    dance::V3 lo_{0, 0, 0}, hi_{0, 0, 0};
    float trussTop_ = 0, trussBottom_ = 0;
    std::vector<std::array<dance::V3, 2>> bounds_;  // per shape (boxes, then capsules)
    // A grid over the floor (x, z) of the shapes near each cell (within kGridMargin): a query nearer than that looks
    // only at its cell's (most of the room is empty; 4000 confetti in the air cost a tenth as much).
    static constexpr float kCell = 0.25f, kGridMargin = 0.2f;
    int gx_ = 0, gz_ = 0;
    std::vector<int> cellStart_;          // gx_ * gz_ + 1 offsets into cellShapes_
    std::vector<std::uint16_t> cellShapes_;
};

float rigBoxDistance(const RigBox& b, dance::V3 p, dance::V3& n);
float rigCapsuleDistance(const RigCapsule& c, dance::V3 p, dance::V3& n);

}  // namespace reforce::engine::stagefx
