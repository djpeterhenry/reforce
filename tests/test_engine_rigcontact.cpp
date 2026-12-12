// The lighting rig as a solid thing in the room (engine/RigCollider, engine/Party; Peter 2026-12-11: "I do want the
// balloons to physically interact with these trusses correctly ... make the 3D space feel physically plausible without
// weird unrealistic unmodeled intersections"):
//   - its collider covers everything drawn (truss, fixtures, chains): built from the same description
//   - the queries: distance and the way out, a blocked segment, the rig's own speed at a point
//   - a balloon dropped on the truss: rests on it (centered) or rolls off (at an edge), never inside it; the truss
//     coming down fast onto a balloon pushes it down; one resting on it rides it up or slides off, never inside
//   - confetti passes through it (Peter 2026-12-11: stuck on the truss it hung off the side unnaturally)
//   - the mirror ball and its cable stay clear of it; the halo stays off the wall of visuals and what is at the back
//   - the cost of the contacts with a full floor (4000 confetti, 64 balloons)
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "engine/Party.hpp"
#include "engine/StageRig.hpp"

using namespace reforce::engine;
using namespace reforce::engine::stagefx;
using dance::V3;

namespace {
Stage rigStage(float halfWidth = 2.1f) {
    Stage s;
    s.halfWidth = halfWidth;
    s.eyeZ = 4.8f;
    s.eyeY = 1.4f;
    s.ceiling = 2.4f;
    s.hangY = 2.0f;
    return s;
}
party::Stage partyStage(const Stage& r) {
    party::Stage s;
    s.halfWidth = r.halfWidth;
    s.eyeZ = r.eyeZ;
    s.ceiling = r.ceiling;
    s.ceilingWall = r.ceiling + 0.2f;
    s.floorHalfWidth = r.halfWidth * 1.3f;
    return s;
}

// The rig and the party together, 120 BPM, 120 steps a second.
struct Room {
    Rig rig{3};
    party::Party party{5};
    RigCollider col;
    Stage st;
    party::Stage pst;
    double beat = 0.5, drop = 0;
    float minGapBalloon = 1e9f;  // the least clearance seen (negative: inside)
    explicit Room(RigShape shape = RigShape::Halo, float halfWidth = 2.1f) : st(rigStage(halfWidth)), pst(partyStage(st)) {
        rig.setShape(shape);
    }
    void go(double seconds, double fps = 120.0) {
        for (int i = 0; i < int(std::lround(seconds * fps)); ++i) {
            beat += 2.0 / fps;
            drop = std::max(0.0, drop - 0.5 / fps);
            rig.step(1.0 / fps, beat, 2.0, drop, st, {});
            rig.collider(col);
            party.setRig(col.empty() ? nullptr : &col);
            party.step(1.0 / fps, pst, nullptr, 0);
            check();
        }
    }
    void check() {
        if (col.empty()) return;
        V3 n;
        for (const auto& b : party.balloons())
            if (b.pop < 0) minGapBalloon = std::min(minGapBalloon, col.distance(b.p, n, 1.0f) - b.r * 1.05f);
    }
    // Down and hanging (the first hit's bounce over).
    void down() {
        rig.start();
        go(20.0);
        REQUIRE(rig.phase() == Rig::Phase::Show);
    }
    // The top middle of truss segment j (and its box).
    V3 top(std::size_t j, RigBox* box = nullptr) const {
        const RigBox& b = col.boxes.at(j);
        if (box) *box = b;
        return b.c + b.ax[1] * b.h[1];
    }
};
}  // namespace

TEST_CASE("lighting rig collider: everything drawn is inside it, both shapes, narrow and wide") {
    for (RigShape shape : {RigShape::Halo, RigShape::Rect})
        for (float hw : {2.1f, 3.6f}) {
            Room r(shape, hw);
            r.down();
            std::vector<dance::BodyPart> parts;
            r.rig.parts(parts);
            REQUIRE(!r.col.empty());
            int worst = 0;
            float worstGap = -1;
            for (const auto& p : parts) {
                const float pr = std::max(p.r0, p.r1);
                for (float t : {0.0f, 0.5f, 1.0f}) {
                    V3 n;
                    const V3 q = p.frame.o + p.frame.y * (p.len * t);
                    const float d = r.col.distance(q, n, 1.0f);
                    // (The middle of every drawn part within its own radius of the solid: no drawn thing sticks out.)
                    if (d > pr + 1e-3f && d > worstGap) {
                        worstGap = d;
                        ++worst;
                    }
                }
            }
            INFO(rigShapeName(shape) << " hw " << hw << ": " << worst << " points outside, worst " << worstGap);
            CHECK(worst == 0);
            // The halo is kept off the wall of visuals (z -2) and what stands at the back (the projectors at -1.7, the
            // spark fountains at -1.88).
            CHECK(r.col.lo().z > -1.65f);
            CHECK(r.col.hi().y > 1.7f);
        }
}

TEST_CASE("lighting rig collider: distance, blocked segments, its own speed") {
    Room r;
    r.down();
    RigBox b;
    const V3 t = r.top(0, &b);
    V3 n;
    CHECK(r.col.distance(t + V3{0, 0.3f, 0}, n, 2.0f) == doctest::Approx(0.3f).epsilon(0.05));
    CHECK(n.y > 0.95f);
    CHECK(r.col.distance(b.c, n, 2.0f) < 0.0f);  // inside the box
    CHECK(r.col.blocked(t + V3{0, 0.5f, 0}, t - V3{0, 0.6f, 0}));          // straight down through it
    CHECK_FALSE(r.col.blocked(t + V3{-0.4f, 0.2f, 0}, t + V3{0.4f, 0.2f, 0}));  // over it
    CHECK(r.col.blocked(t + V3{-0.4f, 0.2f, 0}, t + V3{0.4f, 0.2f, 0}, 0.25f)); // ... thickened
    // Hanging still (the bounce over): hardly moving. Going up: its speed at a point is the truss's.
    CHECK(dance::length(r.col.velocityAt(t)) < 0.05f);
    r.rig.stop();
    r.go(2.0 + 6.0);  // closes on the next bar line (4 beats), then half way up
    REQUIRE(r.rig.phase() == Rig::Phase::Raising);
    const V3 p = r.top(0);
    const V3 v = r.col.velocityAt(p);
    r.go(1.0 / 120.0);
    const V3 moved = (r.top(0) - p) * 120.0f;
    CHECK(v.y > 0.1f);
    CHECK(dance::length(v - moved) < 0.05f);
}

TEST_CASE("lighting rig and balloons: rests on top or rolls off, never inside; pushed by it coming down; rides up") {
    for (RigShape shape : {RigShape::Halo, RigShape::Rect}) {
        Room r(shape);
        r.down();
        RigBox b;
        const V3 t = r.top(0, &b);
        // Centered over a segment: lands and comes to rest on it.
        r.party.placeBalloon(t + V3{0, 0.5f, 0});
        // At its outer edge: lands on the edge and rolls off, down to the floor.
        const V3 edge = t + b.ax[2] * (b.h[2] + 0.06f);
        r.party.placeBalloon(edge + V3{0.0f, 0.5f, 0.0f}, {}, 0.11f);
        r.go(8.0);
        const auto& bs = r.party.balloons();
        REQUIRE(bs.size() == 2);
        INFO(rigShapeName(shape) << ": resting at " << bs[0].p.y << " (top " << t.y << "), the other at " << bs[1].p.y
                                 << "; least clearance " << r.minGapBalloon);
        CHECK(bs[0].p.y == doctest::Approx(t.y + bs[0].r * 1.05f).epsilon(0.02));
        CHECK(dance::length(bs[0].v) < 0.05f);
        CHECK(bs[1].p.y < 0.2f);  // rolled off, on the floor
        CHECK(r.party.rigHits() >= 1);
        CHECK(r.minGapBalloon > -0.003f);
        // Going up: the one on top rides it (or slides off), never inside.
        r.rig.stop();
        r.go(2.0 + 4.0);
        CHECK(r.rig.phase() == Rig::Phase::Raising);
        CHECK(bs[0].p.y > t.y + 0.2f);
        r.go(6.0);
        CHECK(r.minGapBalloon > -0.003f);
    }
    // Coming down fast (started on a drop) onto a balloon in its way: pushed down faster than it falls, never inside.
    {
        Room r;
        r.rig.start(true);
        r.go(1.0 / 120.0);
        const V3 front = r.top(0);
        r.party.placeBalloon({front.x, 2.75f, front.z});
        float fastest = 0;
        for (int i = 0; i < 240; ++i) {
            r.go(1.0 / 120.0);
            fastest = std::min(fastest, r.party.balloons()[0].v.y);
        }
        INFO("fastest down " << fastest << "; least clearance " << r.minGapBalloon);
        CHECK(fastest < -0.6f);  // (it falls at .45 at most on its own)
        CHECK(r.minGapBalloon > -0.003f);
    }
}

TEST_CASE("lighting rig and confetti: passes through it, down to the floor") {
    // Peter 2026-12-11: "confetti getting stuck on the truss isn't realistic because it hangs off the side unnaturally.
    // I think just go back to letting confetti pass through the truss".
    for (RigShape shape : {RigShape::Halo, RigShape::Rect}) {
        Room r(shape);
        r.down();
        for (std::size_t j = 0; j < r.col.boxes.size(); ++j)
            for (int k = 0; k < 6; ++k) {
                RigBox b;
                const V3 t = r.top(j, &b);
                r.party.placeConfetto(t + b.ax[0] * (b.h[0] * (k / 3.0f - 0.8f)) + V3{0.0f, 0.12f + 0.02f * float(k), 0.0f});
            }
        const std::size_t n = r.party.confetti().size();
        r.go(14.0);  // falling 2-plus units at .2-.48 a second
        int floor = 0;
        for (const auto& c : r.party.confetti()) floor += c.landed;
        INFO(rigShapeName(shape) << ": " << floor << " of " << n << " on the floor");
        CHECK(floor == int(n));
    }
}

TEST_CASE("lighting rig: the mirror ball and its cable stay clear of it (both shapes, narrow and wide)") {
    for (RigShape shape : {RigShape::Halo, RigShape::Rect})
        for (float hw : {2.1f, 3.6f}) {
            Room r(shape, hw);
            r.down();
            MirrorBall ball;
            ball.set(true);
            for (int i = 0; i < 1200; ++i) ball.step(1.0 / 120.0, 0.5 + i / 60.0, 2.0, r.st);
            const V3 c = ball.center();
            V3 n;
            const float gap = r.col.distance(c, n, 2.0f) - ball.radius();
            INFO(rigShapeName(shape) << " hw " << hw << ": the ball " << gap << " clear");
            CHECK(gap > 0.1f);
            CHECK_FALSE(r.col.blocked(c, {c.x, ball.cableTop(), c.z}, 0.01f));
        }
}

TEST_CASE("lighting rig contacts: the cost with a full floor (4000 confetti, 64 balloons in the air over it)") {
    Room r;
    r.down();
    std::uint32_t h = 7u;
    auto rnd = [&h] {
        h = h * 1664525u + 1013904223u;
        return float(h >> 8) / float(1u << 24);
    };
    const V3 lo = r.col.lo(), hi = r.col.hi();
    for (int i = 0; i < 4000; ++i)
        r.party.placeConfetto({lo.x + (hi.x - lo.x) * rnd(), 1.4f + 1.0f * rnd(), lo.z + (hi.z - lo.z) * rnd()}, i % 5 == 0);
    for (int i = 0; i < 64; ++i)
        r.party.placeBalloon({lo.x + (hi.x - lo.x) * rnd(), 1.6f + 1.2f * rnd(), lo.z + (hi.z - lo.z) * rnd()});
    party::Party twin = r.party;  // the same, without the rig
    twin.setRig(nullptr);
    using Clock = std::chrono::steady_clock;
    double with = 0, without = 0;
    for (int f = 0; f < 120; ++f) {
        r.beat += 2.0 / 60.0;
        r.rig.step(1.0 / 60.0, r.beat, 2.0, 0.0, r.st, {});
        auto t0 = Clock::now();
        r.rig.collider(r.col);
        r.party.setRig(&r.col);
        r.party.step(1.0 / 60.0, r.pst, nullptr, 0);
        auto t1 = Clock::now();
        twin.step(1.0 / 60.0, r.pst, nullptr, 0);
        auto t2 = Clock::now();
        with += std::chrono::duration<double, std::milli>(t1 - t0).count();
        without += std::chrono::duration<double, std::milli>(t2 - t1).count();
        r.check();
    }
    MESSAGE("party step with the rig " << with / 120 << " ms a frame, without " << without / 120 << " ms ("
                                        << r.party.rigHits() << " balloon hits)");
    CHECK(r.minGapBalloon > -0.003f);
#ifdef NDEBUG
    CHECK((with - without) / 120 < 0.5);  // ms a frame (loose: a shared CPU)
#endif
}
