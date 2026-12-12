// The camera drone and the lighting rig (engine/Drone.hpp, engine/RigCollider; Peter 2026-12-11: "make the 3D space
// feel physically plausible without weird unrealistic unmodeled intersections"):
//   - long seeded runs, both shapes, the rig coming down, showing and going up: the drone's body never comes within
//     kRigMinGap of any part of it (every step, the least distance reported), and its plan keeps kRigClearance
//   - it gets out of the way of the truss coming down (in its way when it starts)
//   - the fly-through goes down through the ring, both shapes (over the truss, then inside the opening under its top)
//   - the overhead pass goes over the truss while it is down
//   - a glint where a beam crosses it; the rig's plan ahead (sweepDy) shows it going up before it moves
//   - the cost of the planning
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "engine/Drone.hpp"
#include "engine/StageRig.hpp"

using namespace reforce::engine;
using dance::V3;

namespace {
stagefx::Stage rigStage() {
    stagefx::Stage s;
    s.halfWidth = 2.1f;
    s.eyeZ = 4.8f;
    s.eyeY = 1.4f;
    s.ceiling = 2.4f;
    s.hangY = 2.0f;
    return s;
}
drone::Stage droneStage(const stagefx::Stage& r) {
    drone::Stage s;
    s.halfWidth = r.halfWidth;
    s.eyeZ = r.eyeZ;
    s.ceiling = r.ceiling;
    return s;
}
std::vector<dance::BodyOut> crowd() {
    std::vector<dance::BodyOut> b(4);
    const float xs[4] = {-1.0f, -0.3f, 0.35f, 1.0f};
    for (int k = 0; k < 4; ++k) {
        b[std::size_t(k)].parts.resize(1);
        b[std::size_t(k)].rootFloor = {xs[k], 0.0f, k % 2 ? -0.45f : -0.1f};
        b[std::size_t(k)].headCenter = b[std::size_t(k)].rootFloor + V3{0, 0.85f, 0};
        b[std::size_t(k)].headTop = 1.02f;
    }
    return b;
}
// The rig and the drone together, 120 BPM at 60 fps (the app's order: the rig, its collider, then the drone).
struct Show {
    stagefx::Rig rig{3};
    stagefx::RigCollider col;
    drone::Drone drone;
    stagefx::Stage rst = rigStage();
    drone::Stage dst = droneStage(rst);
    std::vector<dance::BodyOut> bodies = crowd();
    double beat = 0.3;
    float minGap = 1e9f;  // the least distance from the drone's middle to the rig, every step
    Show(stagefx::RigShape shape, std::uint64_t seed) : drone(seed) { rig.setShape(shape); }
    template <class F>
    void go(double seconds, F each) {
        for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
            beat += 2.0 / 60.0;
            rig.step(1.0 / 60.0, beat, 2.0, 0.0, rst, {});
            rig.collider(col);
            dst.rig = col.empty() ? nullptr : &col;
            drone.step(1.0 / 60.0, beat, 2.0, dst, bodies.data(), int(bodies.size()));
            if (dst.rig && drone.active()) {
                V3 n;
                minGap = std::min(minGap, col.distance(drone.position(), n, 3.0f));
            }
            each();
        }
    }
    void go(double seconds) {
        go(seconds, [] {});
    }
};
}  // namespace

// The rig hanging (Show), alone: where the truss will be.
stagefx::RigCollider hanging(stagefx::RigShape shape) {
    Show s(shape, 1);
    s.rig.start();
    s.go(22.0);
    REQUIRE(s.rig.phase() == stagefx::Rig::Phase::Show);
    return s.col;
}

TEST_CASE("drone and rig: long seeded runs, both shapes, it never comes near the rig") {
    for (auto shape : {stagefx::RigShape::Halo, stagefx::RigShape::Rect}) {
        float worst = 1e9f;
        for (std::uint64_t seed : {1ull, 2ull, 3ull, 4ull, 5ull, 6ull}) {
            Show s(shape, seed);
            s.rig.setHold(false);  // (16 bars, then up)
            s.drone.set(true);
            s.go(3.0 + 0.7 * double(seed));
            // Down, the show, up; again with the drone told to film a shot each time; then the drone flies out
            // while the rig is down.
            for (int round = 0; round < 2; ++round) {
                s.rig.start();
                if (round == 1) s.drone.setShot(drone::Shot(seed % drone::kShots));
                s.go(60.0);
                CHECK(!s.rig.active());
            }
            s.rig.start();
            s.go(14.0);
            s.drone.set(false);
            s.go(6.0);
            CHECK(!s.drone.active());
            // (its own count: every flight substep, 120 a second)
            CHECK(s.drone.rigMinGap() <= s.minGap + 1e-4f);
            CHECK(s.drone.rigMinGap() >= drone::kRigMinGap - 1e-3f);
            CHECK(s.drone.rigPushes() == 0);  // (the plan alone kept it away: the last-resort push never acted)
            worst = std::min(worst, s.drone.rigMinGap());
        }
        MESSAGE("least distance from the drone to the rig (" << (shape == stagefx::RigShape::Halo ? "halo" : "rect")
                                                             << "): " << worst);
    }
}

TEST_CASE("drone and rig: it gets out of the way of the truss coming down") {
    for (auto shape : {stagefx::RigShape::Halo, stagefx::RigShape::Rect}) {
        const stagefx::RigCollider hang = hanging(shape);
        int inTheWay = 0;
        for (std::uint64_t seed = 1; seed <= 12; ++seed)
            for (int shot = 0; shot < drone::kShots; ++shot) {
                Show s(shape, seed);
                s.drone.set(true);
                s.drone.setShot(drone::Shot(shot));
                s.go(4.0 + 0.25 * double(seed));
                V3 n;
                const bool wasInTheWay = hang.distance(s.drone.position(), n, 3.0f) < drone::kRigClearance;
                s.rig.start();
                s.go(22.0);
                CHECK(s.drone.rigMinGap() >= drone::kRigMinGap - 1e-3f);
                CHECK(s.drone.rigPushes() == 0);
                if (wasInTheWay) {
                    ++inTheWay;
                    CHECK(hang.distance(s.drone.position(), n, 3.0f) >= drone::kRigMinGap);
                }
            }
        CHECK(inTheWay >= 5);  // (the test means something)
        MESSAGE("in the truss's way when it started: " << inTheWay << " of 60");
    }
}

TEST_CASE("drone and rig: the fly-through dives through the ring, the overhead pass goes over the truss") {
    for (auto shape : {stagefx::RigShape::Halo, stagefx::RigShape::Rect}) {
        const stagefx::RigCollider hang = hanging(shape);
        int through = 0;
        for (std::uint64_t seed : {1ull, 2ull, 3ull, 4ull}) {
            Show s(shape, seed);
            s.drone.set(true);
            s.go(3.0);
            s.rig.start();
            s.go(22.0);
            // Inside the ring's opening (well inside its outline, the truss's middle line about at the outline less a
            // truss), below the truss's top after being over it.
            const V3 lo = hang.lo(), hi = hang.hi();
            auto inRing = [&](V3 p) {
                const float cx = (lo.x + hi.x) * 0.5f, cz = (lo.z + hi.z) * 0.5f;
                const float rx = (hi.x - lo.x) * 0.5f - 0.35f, rz = (hi.z - lo.z) * 0.5f - 0.35f;
                const float ex = (p.x - cx) / rx, ez = (p.z - cz) / rz;
                if (shape == stagefx::RigShape::Halo) return ex * ex + ez * ez < 1.0f;
                return std::fabs(ex) < 1.0f && std::fabs(ez) < 1.0f;
            };
            bool over = false, dived = false;
            s.drone.setShot(drone::Shot::FlyThrough);
            s.go(8.0, [&] {
                const V3 p = s.drone.position();
                if (p.y > hang.trussTop() + drone::kRigClearance - 0.05f) over = true;
                if (over && inRing(p) && p.y < hang.trussTop() - 0.25f) dived = true;
            });
            CHECK(dived);
            through += dived;
            // The overhead pass: over the truss, wherever it crosses it.
            float lowestOverTruss = 9;
            s.drone.setShot(drone::Shot::Overhead);
            s.go(2.0);
            s.go(6.0, [&] {
                const V3 p = s.drone.position();
                V3 n;
                if (hang.distance({p.x, hang.trussTop(), p.z}, n, 3.0f) < 0.3f)
                    lowestOverTruss = std::min(lowestOverTruss, p.y);
            });
            CHECK(lowestOverTruss >= hang.trussTop() + drone::kRigClearance - 0.05f);  // (less its hover wobble)
            CHECK(s.minGap >= drone::kRigMinGap - 1e-3f);
        }
        MESSAGE("fly-throughs down through the " << (shape == stagefx::RigShape::Halo ? "halo" : "rect") << ": "
                                                   << through << " of 4");
    }
}

TEST_CASE("drone and rig: the cost of the planning") {
    using Clock = std::chrono::steady_clock;
    double withRig = 0, without = 0;
    int frames = 0;
    for (auto shape : {stagefx::RigShape::Halo, stagefx::RigShape::Rect}) {
        Show s(shape, 2);
        s.drone.set(true);
        s.go(3.0);
        s.rig.start();
        s.go(22.0);
        drone::Drone twin = s.drone;
        drone::Stage bare = s.dst;
        bare.rig = nullptr;
        for (int i = 0; i < 1200; ++i) {
            s.beat += 2.0 / 60.0;
            if (i % 240 == 0) {
                s.drone.setShot(drone::Shot((i / 240) % drone::kShots));
                twin.setShot(drone::Shot((i / 240) % drone::kShots));
            }
            const auto t0 = Clock::now();
            s.drone.step(1.0 / 60.0, s.beat, 2.0, s.dst, s.bodies.data(), int(s.bodies.size()));
            const auto t1 = Clock::now();
            twin.step(1.0 / 60.0, s.beat, 2.0, bare, s.bodies.data(), int(s.bodies.size()));
            const auto t2 = Clock::now();
            withRig += std::chrono::duration<double, std::milli>(t1 - t0).count();
            without += std::chrono::duration<double, std::milli>(t2 - t1).count();
            ++frames;
        }
    }
    MESSAGE("drone step: " << withRig / frames << " ms a frame with the rig down, " << without / frames << " without");
    CHECK(withRig / frames < 0.5);
}

TEST_CASE("drone and rig: a glint where a beam crosses it, none out of the beams") {
    stagefx::RigBeam b;
    b.o = {0.0f, 1.74f, -0.5f};
    b.dir = dance::normalize(V3{0.0f, 0.3f, 1.0f});
    b.color = {0.2f, 0.4f, 1.0f};
    b.level = 1.0f;
    const std::vector<stagefx::RigBeam> beams{b};
    const V3 eye{0.0f, 1.4f, 4.8f};
    stagefx::Streak on, edge, off;
    const V3 axis = b.o + b.dir * 1.2f;
    REQUIRE(stagefx::rigGlint(beams, axis, 0.15f, eye, on));
    CHECK(on.kind == stagefx::Streak::Dot);
    CHECK(on.color.b == doctest::Approx(1.0f));
    CHECK(on.color.r < on.color.b);
    CHECK(dance::length(on.a - axis) == doctest::Approx(0.15f));  // (towards the camera, in front of its body)
    CHECK(on.a.z > axis.z);
    const V3 across = dance::normalize(dance::cross(b.dir, {1, 0, 0}));
    const float coneR = 1.2f * std::tan(b.half);
    REQUIRE(stagefx::rigGlint(beams, axis + across * coneR, 0.15f, eye, edge));
    CHECK(edge.bright < on.bright);  // (strongest on the axis: it flashes as the beam sweeps over it)
    CHECK(!stagefx::rigGlint(beams, axis + across * (coneR + 0.3f), 0.15f, eye, off));
    CHECK(!stagefx::rigGlint(beams, b.o - b.dir * 0.5f, 0.15f, eye, off));  // (behind the lens)
    b.level = 0.0f;
    CHECK(!stagefx::rigGlint({b}, axis, 0.15f, eye, off));
}

TEST_CASE("drone and rig: the rig says where it is going (its plan, ahead of its speed)") {
    Show s(stagefx::RigShape::Halo, 1);
    CHECK(s.rig.sweepDy(1.5f) == 0.0f);  // (gone)
    s.rig.setHold(false);
    s.rig.start();
    s.go(6.0);
    CHECK(s.rig.sweepDy(1.5f) < -0.1f);  // coming down
    CHECK(s.col.sweepDy == doctest::Approx(s.rig.sweepDy(stagefx::kRigSweepSeconds)));
    s.go(16.0);
    REQUIRE(s.rig.phase() == stagefx::Rig::Phase::Show);
    CHECK(s.rig.sweepDy(1.5f) == 0.0f);
    s.rig.stop();
    bool rising = false;
    s.go(4.0, [&] {
        // The beams closing: not moving yet, but the plan already shows it going up before it starts.
        if (s.rig.phase() == stagefx::Rig::Phase::Closing && s.rig.sweepDy(1.5f) > 0.01f) rising = true;
    });
    CHECK(rising);
}
