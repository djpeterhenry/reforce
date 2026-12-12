// The camera drone over the dance floor (engine/Drone.hpp).
//   - it flies in from above the frame, its picture comes in, it changes shot on bar lines (never the same twice
//     running) and goes through all of them; off: it flies up and out and is gone
//   - wherever it flies it stays over the heads, inside the room, clear of the mirror ball, and its camera never
//     looks back at the audience; the horizon stays level
//   - a follow shot stays with its dancer; the parts are sane; determinism
//   - aim: following a dancer holds the follow shot on them past bar lines, let go a new shot starts; a glance turns
//     the camera to a dancer and back
#include <doctest/doctest.h>

#include <cmath>
#include <set>

#include "engine/Drone.hpp"

using namespace reforce::engine;
using namespace reforce::engine::drone;
using dance::V3;

namespace {
Stage stage() {
    Stage s;
    s.halfWidth = 2.6f;
    s.eyeZ = 6.0f;
    s.ceiling = 3.0f;
    return s;
}
// Three dancers (a head and a floor point each; parts so they count).
std::vector<dance::BodyOut> crowd(float shift = 0.0f) {
    std::vector<dance::BodyOut> b(3);
    const float xs[3] = {-0.9f, 0.1f, 1.0f};
    for (int k = 0; k < 3; ++k) {
        b[std::size_t(k)].parts.resize(1);
        b[std::size_t(k)].rootFloor = {xs[k] + (k == 1 ? shift : 0.0f), 0.0f, k == 1 ? -0.35f : 0.0f};
        b[std::size_t(k)].headCenter = b[std::size_t(k)].rootFloor + V3{0, 0.85f, 0};
        b[std::size_t(k)].headTop = 1.02f;
    }
    return b;
}
struct Run {
    double beat = 0.3;
    int frames = 0;
};
// 120 BPM at 60 fps for `seconds`; `each` after every step.
template <class F>
void fly(Drone& d, Run& r, double seconds, const Stage& st, std::vector<dance::BodyOut>& bodies, F each) {
    for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
        r.beat += 2.0 / 60.0;
        d.step(1.0 / 60.0, r.beat, 2.0, st, bodies.data(), int(bodies.size()));
        ++r.frames;
        each();
    }
}
void fly(Drone& d, Run& r, double seconds, const Stage& st, std::vector<dance::BodyOut>& bodies) {
    fly(d, r, seconds, st, bodies, [] {});
}
}  // namespace

TEST_CASE("drone: flies in, changes shots on bar lines, flies out") {
    Drone d(7);
    Stage st = stage();
    auto bodies = crowd();
    Run r;
    CHECK(!d.active());
    d.set(true);
    CHECK(d.phase() == Drone::Phase::Arriving);
    fly(d, r, 1.0 / 60.0, st, bodies);
    CHECK(d.position().y > st.ceiling);  // starts above the frame
    CHECK(std::fabs(d.position().x) > st.halfWidth);
    CHECK(d.feed() == 0.0f);
    fly(d, r, 3.5, st, bodies);
    CHECK(d.phase() == Drone::Phase::Flying);
    CHECK(d.feed() == doctest::Approx(1.0f));
    // Shots change only on bar lines, never the same twice running, and all of them come up.
    std::set<int> seen{int(d.shot())};
    Shot last = d.shot();
    int changes = 0;
    bool offBar = false;
    fly(d, r, 120.0, st, bodies, [&] {
        if (d.shot() != last) {
            ++changes;
            const double inBar = std::fmod(r.beat, 4.0);
            if (inBar > 2.0 / 60.0 + 1e-6 && inBar < 4.0 - 1e-6) offBar = true;
            CHECK(d.shot() != last);
            last = d.shot();
            seen.insert(int(d.shot()));
        }
    });
    CHECK(!offBar);
    CHECK(changes >= 14);  // 240 beats, 16 a shot
    CHECK(changes <= 16);
    CHECK(seen.size() == std::size_t(kShots));
    d.set(false);
    CHECK(d.phase() == Drone::Phase::Leaving);
    fly(d, r, 0.6, st, bodies);
    CHECK(d.feed() == 0.0f);  // the picture goes first
    fly(d, r, 5.0, st, bodies);
    CHECK(!d.active());
    std::vector<dance::BodyPart> parts;
    d.parts(parts);
    CHECK(parts.empty());
}

TEST_CASE("drone: over the heads, in the room, clear of the ball, never looking back") {
    for (std::uint64_t seed : {1ull, 2ull, 3ull, 4ull}) {
        Drone d(seed);
        Stage st = stage();
        st.ball = {0.1f, 2.2f, -0.9f};
        st.ballRadius = 0.2f;
        auto bodies = crowd();
        Run r;
        d.set(true);
        fly(d, r, 4.0, st, bodies);
        float lowest = 9, maxFwdZ = -9, worstTilt = 0, nearestBall = 9;
        fly(d, r, 160.0, st, bodies, [&] {
            const V3 p = d.position();
            lowest = std::min(lowest, p.y);
            CHECK(p.z > st.wallZ + 0.5f);
            CHECK(std::fabs(p.x) < st.halfWidthAt(p.z) * 1.2f);
            const View v = d.view();
            maxFwdZ = std::max(maxFwdZ, v.forward.z);
            // Level: the picture's right is horizontal.
            const V3 right = dance::cross(v.forward, v.up);
            worstTilt = std::max(worstTilt, std::fabs(right.y));
            CHECK(dance::dot(v.forward, v.up) == doctest::Approx(0.0f).epsilon(1e-3));
            const float dx = p.x - st.ball.x, dz = p.z - st.ball.z;
            if (p.y > st.ball.y - 0.6f) nearestBall = std::min(nearestBall, std::sqrt(dx * dx + dz * dz));
        });
        CHECK(lowest >= 1.59f);
        CHECK(maxFwdZ <= 0.21f);
        CHECK(worstTilt < 0.01f);
        CHECK(nearestBall >= st.ballRadius + 0.3f);
    }
}

TEST_CASE("drone: clear of the VIP sign's cables") {
    // Peter 2026-12-11: "Have the drone keep clear of the VIP cables" (two cables straight up from the sign's top).
    for (std::uint64_t seed : {1ull, 2ull, 3ull, 4ull, 5ull, 6ull}) {
        Drone d(seed);
        Stage st = stage();
        st.cables = {{-0.5f, -0.6f, 1.33f}, {0.0f, -0.6f, 1.33f}};  // (two near the middle: in the drone's way)
        auto bodies = crowd();
        Run r;
        d.set(true);
        fly(d, r, 4.0, st, bodies);
        float nearest = 9;
        fly(d, r, 160.0, st, bodies, [&] {
            const V3 p = d.position();
            for (const auto& c : st.cables)
                if (p.y > c.bottom - 0.2f) nearest = std::min(nearest, std::hypot(p.x - c.x, p.z - c.z));
        });
        INFO("seed " << seed << ": nearest " << nearest);
        CHECK(nearest >= 0.36f);
    }
}

TEST_CASE("drone: a follow shot stays with its dancer") {
    Drone d(11);
    Stage st = stage();
    auto bodies = crowd();
    Run r;
    d.set(true);
    fly(d, r, 4.0, st, bodies);
    d.setShot(Shot::Follow);
    fly(d, r, 0.1, st, bodies);
    REQUIRE(d.shot() == Shot::Follow);
    const int who = d.subject();
    REQUIRE(who >= 0);
    // The dancer walks 0.8 to the right (if it is the middle one; any of them is followed the same way).
    for (int i = 0; i < 120; ++i) {
        bodies[std::size_t(who)].rootFloor.x += 0.8f / 120.0f;
        bodies[std::size_t(who)].headCenter.x += 0.8f / 120.0f;
        r.beat += 2.0 / 60.0;
        d.step(1.0 / 60.0, r.beat, 2.0, st, bodies.data(), int(bodies.size()));
    }
    fly(d, r, 2.0, st, bodies);
    REQUIRE(d.shot() == Shot::Follow);
    const V3 head = bodies[std::size_t(who)].headCenter;
    CHECK(std::fabs(d.position().x - head.x) < 0.5f);
    CHECK(d.position().z > head.z);  // in front of them
    // Its camera is on them.
    const View v = d.view();
    const V3 to = dance::normalize(head - v.eye);
    CHECK(dance::dot(to, v.forward) > 0.9f);
}

TEST_CASE("drone: following a dancer holds the shot on them; let go, a new one") {
    Drone d(5);
    Stage st = stage();
    auto bodies = crowd();
    Run r;
    d.set(true);
    fly(d, r, 4.0, st, bodies);
    d.aim(2, -1);
    // Held well past the 4-bar changes, on dancer 2.
    bool held = true;
    fly(d, r, 30.0, st, bodies, [&] { held = held && d.shot() == Shot::Follow && d.subject() == 2 && d.following() == 2; });
    CHECK(held);
    // On them: the camera on their middle, the drone in front and over their head.
    const V3 mid = dance::lerp(bodies[2].rootFloor + V3{0, 0.3f, 0}, bodies[2].headCenter, 0.5f);
    const View v = d.view();
    CHECK(dance::dot(dance::normalize(mid - v.eye), v.forward) > 0.9f);
    CHECK(d.position().z > bodies[2].rootFloor.z + 0.5f);
    CHECK(d.position().y > bodies[2].headTop + 0.4f);
    // Another dancer: on them.
    d.aim(0, -1);
    fly(d, r, 0.1, st, bodies);
    CHECK(d.subject() == 0);
    // Let go: a new shot at once, and shots change again.
    d.aim(-1, -1);
    fly(d, r, 1.0 / 60.0, st, bodies);
    CHECK(d.following() == -1);
    CHECK(d.shot() != Shot::Follow);
    std::set<int> seen;
    fly(d, r, 40.0, st, bodies, [&] { seen.insert(int(d.shot())); });
    CHECK(seen.size() >= 3);
    // A dancer gone (no parts): let go too.
    d.aim(1, -1);
    fly(d, r, 0.5, st, bodies);
    CHECK(d.following() == 1);
    bodies[1].parts.clear();
    fly(d, r, 1.0 / 60.0, st, bodies);
    CHECK(d.following() == -1);
}

TEST_CASE("drone: its crowd is the dancers; a body past them only by a follow") {
    // Bodies 0-2 the dancers, 3 the bouncer, 4 a bottle service server (crowdCount 3): its own shots never pick the
    // bouncer or the server; a follow on the server holds on her; let go, back to the dancers.
    Drone d(11);
    Stage st = stage();
    auto bodies = crowd();
    for (int k = 0; k < 2; ++k) {
        dance::BodyOut extra;
        extra.parts.resize(1);
        extra.rootFloor = {-2.0f + 0.4f * float(k), 0.0f, -0.8f};
        extra.headCenter = extra.rootFloor + V3{0, 0.85f, 0};
        extra.headTop = 1.02f;
        bodies.push_back(extra);
    }
    d.set(true);
    double beat = 0.3;
    auto step = [&](double seconds, int count, auto each) {
        for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
            beat += 2.0 / 60.0;
            d.step(1.0 / 60.0, beat, 2.0, st, bodies.data(), count, 3);
            each();
        }
    };
    bool dancersOnly = true;
    step(60.0, 4, [&] { dancersOnly = dancersOnly && d.subject() < 3; });
    CHECK(dancersOnly);
    d.aim(4, -1);
    bool onHer = true;
    step(10.0, 5, [&] { onHer = onHer && d.following() == 4 && d.subject() == 4; });
    CHECK(onHer);
    d.aim(-1, -1);
    step(1.0 / 60.0, 4, [] {});
    CHECK(d.following() == -1);
    CHECK(d.subject() < 3);
}

TEST_CASE("drone: a glance turns the camera to a dancer, then back") {
    Drone d(9);
    Stage st = stage();
    auto bodies = crowd();
    Run r;
    d.set(true);
    fly(d, r, 4.0, st, bodies);
    d.setShot(Shot::Overhead);  // looking down, so the dancer's face is not already in the middle of the picture
    fly(d, r, 1.0, st, bodies);
    const int who = 0;
    auto onThem = [&] {
        const View v = d.view();
        return dance::dot(dance::normalize(bodies[who].headCenter + V3{0, 0.3f, 0} - v.eye), v.forward);
    };
    d.aim(-1, who);
    CHECK(d.glancing() == 0.0f);
    d.glance();
    float best = -1.0f, most = 0.0f;
    fly(d, r, 1.6, st, bodies, [&] {
        best = std::max(best, onThem());
        most = std::max(most, d.glancing());
    });
    CHECK(most == doctest::Approx(1.0f).epsilon(0.02));
    CHECK(best > 0.93f);
    fly(d, r, kGlanceSeconds, st, bodies);
    CHECK(d.glancing() == 0.0f);
    // Never looking back at the audience, glance or not.
    d.aim(-1, who);
    d.glance();
    bool forwardOk = true;
    fly(d, r, kGlanceSeconds, st, bodies, [&] { forwardOk = forwardOk && d.view().forward.z <= 0.2f + 1e-3f; });
    CHECK(forwardOk);
}

TEST_CASE("drone: parts, lights and determinism") {
    Drone a(5), b(5);
    Stage st = stage();
    auto bodies = crowd();
    Run ra, rb;
    a.set(true);
    b.set(true);
    fly(a, ra, 20.0, st, bodies);
    fly(b, rb, 20.0, st, bodies);
    CHECK(a.position().x == b.position().x);
    CHECK(a.position().y == b.position().y);
    CHECK(a.shot() == b.shot());
    std::vector<dance::BodyPart> parts;
    a.parts(parts);
    CHECK(parts.size() >= 20);
    int glowing = 0;
    for (const auto& p : parts) {
        CHECK(dance::length(p.frame.o - a.position()) < 0.25f * kSize);  // all of it about its center
        if (p.fabric[0] == 4) ++glowing;
    }
    CHECK(glowing >= 2);  // the red and green lights at least
    CHECK(a.wash() > 0.0f);
    CHECK(a.wash() <= 0.8f);
}
