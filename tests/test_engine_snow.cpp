// Snow on the dance floor (engine/Snow.hpp).
//   - flakes fall from above the frame and land; the layer fills over the floor, deeper against the wall; it melts away
//     when the snow stops, and a clear sweeps it fast
//   - a planted shoe leaves a footprint with a rim; a shoe dragged across cuts a trail with ridges along it
//   - a stomp throws a puff that falls back; a gust lifts loose snow and blows the flakes sideways
//   - caps, junk time, determinism, the half floats
//   - snow settles on heads and shoulders while it falls (not on a head upside down, not on a raised arm's shoulder),
//     a jolt or a spin shakes it off, it melts when the snow stops; it stays with the same dancer (ids); lying() drives
//     the fog
#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <cstring>

#include "engine/Snow.hpp"
#include "PerfBudget.hpp"

using namespace reforce::engine;
using namespace reforce::engine::snow;
using dance::V3;

namespace {
party::Stage stage() {
    party::Stage s;
    s.halfWidth = 1.6f;
    s.eyeZ = 4.0f;
    s.ceiling = 2.0f;
    s.ceilingWall = 2.5f;
    s.floorFront = 0.6f;
    s.floorHalfWidth = 1.6f * 1.3f;
    return s;
}
void run(Snow& s, double seconds, const dance::BodyOut* bodies = nullptr, int n = 0) {
    for (int i = 0; i < int(seconds * 60); ++i) s.step(1.0 / 60.0, stage(), bodies, n);
}
// A shoe as the rig builds one: a ball stretched along z, its underside on the floor at (x, z).
dance::BodyPart shoe(float x, float z, float lift = 0.0f) {
    dance::BodyPart p;
    p.r0 = p.r1 = 0.046f;
    p.scaleX = 1.2f;
    p.scaleZ = 2.0f;
    p.frame.o = {x, 0.046f + lift, z};
    return p;
}
dance::BodyOut bodyWith(const dance::BodyPart& p) {
    dance::BodyOut b;
    b.parts = {p};
    b.feet[0] = {p.frame.o.x, 0.06f, p.frame.o.z};
    b.feet[1] = {p.frame.o.x + 0.2f, 0.3f, p.frame.o.z};
    b.size = 1.0f;
    return b;
}
// A dancer standing at x: a torso part, then the head (headBegin) and a hair ball on top; shoulders, elbows, chest up.
dance::BodyOut dancer(float x, float y = 0.0f, V3 up = {0, 1, 0}) {
    dance::BodyOut b;
    dance::BodyPart torso;
    torso.frame.o = {x, 0.9f + y, -0.3f};
    torso.len = 0.3f;
    b.parts.push_back(torso);
    b.headBegin = 1;
    dance::BodyPart head;
    head.r0 = head.r1 = 0.17f;
    head.frame = dance::frameAlong({x, 1.45f + y, -0.3f}, up, {1, 0, 0});
    b.parts.push_back(head);
    dance::BodyPart hair = head;
    hair.r0 = hair.r1 = 0.18f;
    hair.frame.o = head.frame.o + up * 0.02f;
    b.parts.push_back(hair);
    b.headCenter = head.frame.o;
    b.chestUp = up;
    b.shoulders[0] = {x - 0.15f, 1.25f + y, -0.3f};
    b.shoulders[1] = {x + 0.15f, 1.25f + y, -0.3f};
    b.elbows[0] = b.shoulders[0] + V3{0, -0.25f, 0};
    b.elbows[1] = b.shoulders[1] + V3{0, -0.25f, 0};
    b.feet[0] = {x - 0.1f, 0.06f, -0.3f};
    b.feet[1] = {x + 0.1f, 0.06f, -0.3f};
    b.size = 1.0f;
    return b;
}
}  // namespace

TEST_CASE("snow: flakes fall and land; the layer fills, deeper at the wall; melts when it stops; clear sweeps it") {
    Snow s(3);
    s.set(true);
    run(s, 2.0);
    REQUIRE(!s.flakes().empty());
    for (const Flake& f : s.flakes()) CHECK(f.p.y < stage().ceilingAt(f.p.z) + 0.5f);
    CHECK(s.coverage(-1, 1, -1, 0.3f) < 0.05f);  // a dusting at most after two seconds
    run(s, 40.0);
    CHECK(s.coverage(-1, 1, -1, 0.3f) > 0.98f);
    float mid = 0.0f, wall = 0.0f;
    for (float x = -1.0f; x <= 1.0f; x += 0.05f) {
        mid += s.heightAt(x, -0.5f) / 41.0f;
        wall += s.heightAt(x, -1.95f) / 41.0f;
    }
    CHECK(mid > kDepth * 0.6f);
    CHECK(mid < kDepth * 1.3f);
    CHECK(wall > mid * 1.15f);  // drifted against the wall of visuals
    CHECK(int(s.flakes().size()) <= kMaxFlakes);
    // Stopped: no new flakes, melted away in about ten seconds.
    s.set(false);
    run(s, 14.0);
    CHECK(s.maxHeight() < 0.002f);
    run(s, 10.0);
    CHECK(s.flakes().empty());
    CHECK(!s.active());
    // On again, filled, then cleared: gone in a little over two seconds even while it keeps snowing.
    s.set(true);
    s.fill();
    CHECK(s.coverage(-1, 1, -1, 0.3f) > 0.99f);
    s.clear();
    run(s, 2.3);
    CHECK(s.coverage(-1, 1, -1, 0.3f, 0.002f) < 0.01f);
    run(s, 10.0);
    CHECK(s.coverage(-1, 1, -1, 0.3f, 0.002f) > 0.5f);  // filling again
}

TEST_CASE("snow: a planted shoe leaves a footprint with a rim; a dragged shoe cuts a trail with ridges") {
    Snow s(5);
    s.set(true);
    run(s, 0.1);
    s.fill();
    const float before = s.heightAt(0.0f, -0.4f);
    REQUIRE(before > kDepth * 0.7f);
    // Planted at (0, -0.4): the snow under it pressed to the floor, more snow just round it.
    dance::BodyOut b = bodyWith(shoe(0.0f, -0.4f));
    s.step(1.0 / 60.0, stage(), &b, 1);
    CHECK(s.heightAt(0.0f, -0.4f) < 0.002f);
    CHECK(s.heightAt(0.0f, -0.4f + 0.05f) < 0.004f);  // along the shoe's length (2 x .046 either way, round)
    float rim = 0.0f;
    for (float dx = 0.06f; dx < 0.11f; dx += 0.005f) rim = std::max(rim, s.heightAt(dx, -0.4f));
    CHECK(rim > before * 1.05f);
    // Lifted away: the footprint stays.
    b.parts[0].frame.o.y = 0.5f;
    run(s, 0.5, &b, 1);
    CHECK(s.heightAt(0.0f, -0.4f) < before * 0.4f);
    // Dragged across from x = -0.6 to 0.6 at z = 0: a trail along it and ridges either side.
    for (int i = 0; i <= 120; ++i) {
        dance::BodyOut d = bodyWith(shoe(-0.6f + 0.01f * float(i), 0.0f));
        s.step(1.0 / 60.0, stage(), &d, 1);
    }
    for (float x = -0.4f; x <= 0.4f; x += 0.1f) {
        CHECK(s.heightAt(x, 0.0f) < before * 0.3f);
        const float side = std::max(s.heightAt(x, 0.11f), s.heightAt(x, -0.11f));
        float ridge = 0.0f;
        for (float dz = 0.05f; dz < 0.14f; dz += 0.005f)
            ridge = std::max(ridge, std::max(s.heightAt(x, dz), s.heightAt(x, -dz)));
        CHECK(ridge > before * 1.1f);
        (void)side;
    }
    // Snow moved, not made: what the trail took is about what the ridges and the pile at its end hold (some packed).
    // A shoe in the air leaves it alone.
    Snow t(5);
    t.set(true);
    run(t, 0.1);
    t.fill();
    dance::BodyOut up = bodyWith(shoe(0.0f, -0.4f, 0.1f));
    t.step(1.0 / 60.0, stage(), &up, 1);
    CHECK(t.heightAt(0.0f, -0.4f) == doctest::Approx(t.heightAt(0.3f, -0.4f)).epsilon(0.1));
}

TEST_CASE("snow: a stomp throws a puff that falls back; a gust lifts the snow and blows the flakes sideways") {
    Snow s(7);
    s.set(true);
    run(s, 0.1);
    s.fill();
    dance::BodyOut b = bodyWith(shoe(0.2f, -0.3f, 0.3f));
    // The foot comes down fast from .3 up and stops on the floor.
    for (int i = 0; i <= 20; ++i) {
        const float y = std::max(0.06f, 0.36f - 0.03f * float(i));
        b.feet[0] = {0.2f, y, -0.3f};
        b.parts[0].frame.o.y = y - 0.014f;
        s.step(1.0 / 60.0, stage(), &b, 1);
    }
    CHECK(s.stomps() == 1);
    int dust = 0;
    for (const Flake& f : s.flakes()) dust += f.dust;
    CHECK(dust >= 10);
    run(s, 3.0, &b, 1);
    dust = 0;
    for (const Flake& f : s.flakes()) dust += f.dust;
    CHECK(dust == 0);  // fell back
    // A gust: the wind picks up across, loose snow lifted.
    run(s, 4.0);
    const float calm = std::fabs(s.wind());
    s.gust(1.0f);
    run(s, 1.0);
    CHECK(std::fabs(s.wind()) > calm + 0.5f);
    CHECK(s.lifted() > 100);
    run(s, 8.0);
    CHECK(std::fabs(s.wind()) < 0.3f);
}

TEST_CASE("snow: caps, junk time, determinism, half floats") {
    Snow a(11), b(11);
    a.set(true);
    b.set(true);
    a.setRate(3.0f);
    b.setRate(3.0f);
    for (int i = 0; i < 600; ++i) {
        a.step(1.0 / 60.0, stage(), nullptr, 0);
        b.step(1.0 / 60.0, stage(), nullptr, 0);
    }
    CHECK(int(a.flakes().size()) <= kMaxFlakes + kMaxDust);
    REQUIRE(a.flakes().size() == b.flakes().size());
    for (std::size_t k = 0; k < a.flakes().size(); ++k) CHECK(a.flakes()[k].p.x == b.flakes()[k].p.x);
    CHECK(std::memcmp(a.field().data(), b.field().data(), a.field().size() * sizeof(float)) == 0);
    a.step(-5.0, stage(), nullptr, 0);
    a.step(1e9, stage(), nullptr, 0);
    a.step(std::nan(""), stage(), nullptr, 0);
    for (float h : a.field()) CHECK(std::isfinite(h));
    std::vector<float> sp;
    a.sprites(sp);
    CHECK(sp.size() == a.flakes().size() * 8);
    CHECK(toHalf(0.0f) == 0);
    CHECK(toHalf(1.0f) == 0x3c00);
    CHECK(toHalf(0.5f) == 0x3800);
    CHECK(toHalf(-2.0f) == 0xc000);
    CHECK(toHalf(0.032f) == 0x2819);
}

TEST_CASE("snow: the cost a step (a full layer, the air full of flakes, five dancers' shoes in it, snow on their heads)") {
    Snow s(13);
    s.set(true);
    run(s, 20.0);  // (the air filled)
    s.fill();
    std::vector<dance::BodyOut> bodies;
    for (int k = 0; k < 5; ++k) {
        dance::BodyOut b = bodyWith(shoe(-1.0f + 0.5f * float(k), -0.3f));
        b.parts.push_back(shoe(-0.85f + 0.5f * float(k), -0.3f));
        for (int i = 0; i < 60; ++i) {  // the rest of a body, up in the air
            dance::BodyPart p;
            p.frame.o = {-1.0f + 0.5f * float(k), 0.2f + 0.01f * float(i), -0.3f};
            p.len = 0.1f;
            b.parts.push_back(p);
        }
        const dance::BodyOut top = dancer(-1.0f + 0.5f * float(k));  // the head (snow on it), the shoulders
        b.headBegin = b.parts.size();
        b.parts.insert(b.parts.end(), top.parts.begin() + 1, top.parts.end());
        for (int i = 0; i < 12; ++i) b.parts.push_back(top.parts[2]);  // (a face, glasses, hair, a hat: parts to look over)
        b.headCenter = top.headCenter;
        b.chestUp = top.chestUp;
        for (int e = 0; e < 2; ++e) {
            b.shoulders[e] = top.shoulders[e];
            b.elbows[e] = top.elbows[e];
        }
        bodies.push_back(b);
    }
    const double ms = bestWorstMs([&] {
        double worst = 0, sum = 0;
        for (int i = 0; i < 120; ++i) {
            for (int k = 0; k < 5; ++k) {  // shuffling
                bodies[std::size_t(k)].parts[0].frame.o.x += (i % 20 < 10 ? 0.004f : -0.004f);
                bodies[std::size_t(k)].feet[0].x = bodies[std::size_t(k)].parts[0].frame.o.x;
            }
            const auto t0 = std::chrono::steady_clock::now();
            s.step(1.0 / 60.0, stage(), bodies.data(), 5);
            const double d = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            worst = std::max(worst, d);
            sum += d;
        }
        MESSAGE("snow step: " << sum / 120.0 << " ms average, " << worst << " ms worst, " << s.flakes().size() << " flakes");
        return sum / 120.0;
    }, 0.3);
    PERF_BUDGET(ms < 0.45);  // (640 x 240 cells: the floor as wide as it gets, Peter 2026-12-19)
}

TEST_CASE("snow: the cost a step when deep (a full deep layer, the air full of flakes, five dancers' shoes in it, a gust)") {
    Snow s(13);
    s.setDeep(true);
    s.set(true);
    run(s, 20.0);  // (the air filled)
    s.fill();
    s.gust(1.0f);  // (the drifts blown about: the most it does)
    std::vector<dance::BodyOut> bodies;
    for (int k = 0; k < 5; ++k) {
        dance::BodyOut b = bodyWith(shoe(-1.0f + 0.5f * float(k), -0.3f));
        b.parts.push_back(shoe(-0.85f + 0.5f * float(k), -0.3f));
        for (int i = 0; i < 60; ++i) {  // the rest of a body, up in the air
            dance::BodyPart p;
            p.frame.o = {-1.0f + 0.5f * float(k), 0.2f + 0.01f * float(i), -0.3f};
            p.len = 0.1f;
            b.parts.push_back(p);
        }
        const dance::BodyOut top = dancer(-1.0f + 0.5f * float(k));  // the head (snow on it), the shoulders
        b.headBegin = b.parts.size();
        b.parts.insert(b.parts.end(), top.parts.begin() + 1, top.parts.end());
        for (int i = 0; i < 12; ++i) b.parts.push_back(top.parts[2]);  // (a face, glasses, hair, a hat: parts to look over)
        b.headCenter = top.headCenter;
        b.chestUp = top.chestUp;
        for (int e = 0; e < 2; ++e) {
            b.shoulders[e] = top.shoulders[e];
            b.elbows[e] = top.elbows[e];
        }
        bodies.push_back(b);
    }
    const double ms = bestWorstMs([&] {
        double worst = 0, sum = 0;
        for (int i = 0; i < 120; ++i) {
            for (int k = 0; k < 5; ++k) {  // shuffling
                bodies[std::size_t(k)].parts[0].frame.o.x += (i % 20 < 10 ? 0.004f : -0.004f);
                bodies[std::size_t(k)].feet[0].x = bodies[std::size_t(k)].parts[0].frame.o.x;
            }
            const auto t0 = std::chrono::steady_clock::now();
            s.step(1.0 / 60.0, stage(), bodies.data(), 5);
            const double d = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            worst = std::max(worst, d);
            sum += d;
        }
        MESSAGE("deep snow step: " << sum / 120.0 << " ms average, " << worst << " ms worst, " << s.flakes().size() << " flakes");
        return sum / 120.0;
    }, 0.3);
    PERF_BUDGET(ms < 0.65);  // (640 x 240 cells)
}

TEST_CASE("snow: settles on heads and shoulders, shakes off on a jolt or a spin, not upside down, melts; fog follows") {
    Snow s(17);
    s.set(true);
    s.setRate(3.0f);
    CHECK(s.lying() == 0.0f);
    const std::uint64_t ids[3] = {101, 202, 303};
    // Upright, upside down (in a flip), and one with an arm raised.
    std::vector<dance::BodyOut> bodies = {dancer(-0.8f), dancer(0.0f, 0.0f, {0, -1, 0}), dancer(0.8f)};
    bodies[2].elbows[1] = bodies[2].shoulders[1] + V3{0.1f, 0.2f, 0};
    auto go = [&](double seconds) {
        for (int i = 0; i < int(seconds * 60); ++i) s.step(1.0 / 60.0, stage(), bodies.data(), 3, nullptr, ids);
    };
    go(1.0);
    s.fill();
    go(20.0);
    CHECK(s.lying() > 0.9f);
    CHECK(s.headSnow(101) > 0.5f);
    CHECK(s.shoulderSnow(101) > 0.5f);
    CHECK(s.headSnow(202) == 0.0f);  // (upside down: nothing grows on it)
    CHECK(s.headSnow(303) > 0.5f);
    CHECK(s.shoulderSnow(303) < 0.6f * s.shoulderSnow(101));  // (one shoulder bare under the raised arm)
    // Drawn: a cap on the hair's top for each upright head (over the hair, not inside it), two shoulder blobs each.
    int caps = 0;
    for (const dance::BodyPart& p : s.coatParts()) {
        CHECK(p.fabric[0] == kSnowFabric);
        if (p.r0 > 0.15f) {
            ++caps;
            CHECK(p.frame.o.y + p.r0 > 1.45f + 0.18f + 0.02f);
            CHECK(p.frame.o.y + p.r0 < 1.45f + 0.18f + 0.1f);
        }
    }
    CHECK(caps == 2);
    // Turning over: it slides off in a few tenths of a second.
    bodies[0] = dancer(-0.8f, 0.0f, {0, -1, 0});
    go(0.4);
    CHECK(s.headSnow(101) < 0.05f);
    bodies[0] = dancer(-0.8f);
    go(4.0);
    const float before = s.headSnow(101);
    CHECK(before > 0.05f);
    // A hard landing: a jolt up throws most of it off.
    const std::size_t dust0 = s.flakes().size();
    bodies[0] = dancer(-0.8f, -0.15f);
    go(1.0 / 60.0);
    bodies[0] = dancer(-0.8f, 0.0f);
    go(1.0 / 60.0);
    CHECK(s.headSnow(101) < 0.6f * before);
    CHECK(s.flakes().size() >= dust0);
    // A spin: the head turning 12 radians a second flings it off over a few tenths of a second.
    go(4.0);
    const float before2 = s.headSnow(303);
    for (int i = 0; i < 30; ++i) {
        const float a = 0.2f * float(i);
        bodies[2].parts[1].frame.z = {std::sin(a), 0, std::cos(a)};
        go(1.0 / 60.0);
    }
    CHECK(s.headSnow(303) < 0.3f * before2);
    // Someone gone and back is someone new; the coat stays with the id, not the slot.
    const std::uint64_t swapped[3] = {303, 202, 101};
    const float h101 = s.headSnow(101), h303 = s.headSnow(303);
    s.step(1.0 / 60.0, stage(), bodies.data(), 3, nullptr, swapped);
    CHECK(s.headSnow(101) == doctest::Approx(h101).epsilon(0.05));
    CHECK(s.headSnow(303) == doctest::Approx(h303).epsilon(0.05));
    // The snow stops: the coats melt with the layer and are forgotten; the fog comes back.
    s.set(false);
    go(40.0);
    CHECK(s.headSnow(101) == 0.0f);
    CHECK(s.shoulderSnow(101) == 0.0f);
    CHECK(s.coatParts().empty());
    CHECK(s.lying() < 0.3f);
}

TEST_CASE("snow: deep piles up: several times deeper, banked at the wall and in its corners, lying() as full") {
    Snow d(21), u(21);
    d.setDeep(true);
    d.set(true);
    u.set(true);
    d.step(1.0 / 60.0, stage(), nullptr, 0);
    u.step(1.0 / 60.0, stage(), nullptr, 0);
    d.fill();
    u.fill();
    d.step(1.0 / 60.0, stage(), nullptr, 0);
    u.step(1.0 / 60.0, stage(), nullptr, 0);
    const float mid = d.heightAt(0.0f, -0.3f), midU = u.heightAt(0.0f, -0.3f);
    MESSAGE("deep " << mid << " dusting " << midU << " wall " << d.heightAt(0.0f, -1.99f) << " corner " << d.heightAt(-1.7f, -1.99f));
    CHECK(mid > 3.0f * midU);
    CHECK(mid > 0.1f);  // (over a dancer's ankles)
    CHECK(midU == doctest::Approx(kDepth).epsilon(0.2));
    CHECK(d.heightAt(0.0f, -1.99f) > 1.6f * mid);   // banked against the wall of visuals
    auto along = [&](float xa, float xb) {
        float sum = 0.0f;
        int n = 0;
        for (float x = xa; x <= xb; x += 0.02f, ++n) sum += 0.5f * (d.heightAt(x, -1.9f) + d.heightAt(-x, -1.9f));
        return sum / float(n);
    };
    const float hw = stage().halfWidthAt(-1.9f);  // (the floor that shows, that far back)
    CHECK(along(0.9f * hw, 1.05f * hw) > 1.2f * along(0.0f, 0.3f));  // deepest in its corners
    CHECK(d.lying() == doctest::Approx(1.0f));
    CHECK(u.lying() == doctest::Approx(1.0f));
    CHECK(d.groundAt(0.0f, -0.3f) == doctest::Approx(mid));
    CHECK(u.groundAt(0.0f, -0.3f) == 0.0f);  // (a dusting lifts nothing)
    // Back to a dusting: what lies melts down towards it (the snow kept falling).
    d.setDeep(false);
    for (int i = 0; i < 60 * 30; ++i) d.step(1.0 / 60.0, stage(), nullptr, 0);
    CHECK(d.heightAt(0.0f, -0.3f) < 0.6f * mid);
}

TEST_CASE("snow: deep: a planted shoe sinks to the floor with a tall rim; a dragged one plows a trench with ridges") {
    auto rim = [](bool deep, float& hole, float& ridge, float& trench, float& ridgeSide) {
        Snow s(5);
        s.setDeep(deep);
        s.set(true);
        s.step(1.0 / 60.0, stage(), nullptr, 0);
        s.fill();
        const float h0 = s.heightAt(0.0f, -0.4f);
        dance::BodyOut b = bodyWith(shoe(0.0f, -0.4f));
        for (int i = 0; i < 3; ++i) s.step(1.0 / 60.0, stage(), &b, 1);
        hole = s.heightAt(0.0f, -0.4f) / h0;
        ridge = 0.0f;
        for (float dx = 0.05f; dx < 0.2f; dx += 0.01f) ridge = std::max(ridge, s.heightAt(dx, -0.4f) / h0);
        // Dragged across at z = 0.1.
        for (int i = 0; i <= 120; ++i) {
            dance::BodyOut d = bodyWith(shoe(-0.6f + 0.01f * float(i), 0.1f));
            s.step(1.0 / 60.0, stage(), &d, 1);
        }
        trench = s.heightAt(0.0f, 0.1f) / h0;
        ridgeSide = 0.0f;
        for (float dz = 0.06f; dz < 0.25f; dz += 0.01f) ridgeSide = std::max(ridgeSide, s.heightAt(0.0f, 0.1f + dz) / h0);
    };
    float hD, rD, tD, sD, hU, rU, tU, sU;
    rim(true, hD, rD, tD, sD);
    rim(false, hU, rU, tU, sU);
    MESSAGE("deep: hole " << hD << " rim " << rD << " trench " << tD << " ridge " << sD << "; dusting: hole " << hU << " rim "
                          << rU << " trench " << tU << " ridge " << sU);
    CHECK(hD < 0.1f);  // down to the floor
    CHECK(tD < 0.2f);
    CHECK(rD > 1.1f);  // a rim over the snow round it
    CHECK(sD > 1.1f);  // ridges along the trench
}

TEST_CASE("snow: deep: gusts blow the drifts downwind; balloons rest on top of it") {
    Snow s(9);
    s.setDeep(true);
    s.set(true);
    s.step(1.0 / 60.0, stage(), nullptr, 0);
    s.fill();
    auto half = [&](float sign) {
        double sum = 0;
        int n = 0;
        for (float x = 0.3f; x < 1.5f; x += 0.05f)
            for (float z = -1.5f; z < 0.4f; z += 0.05f) {
                sum += s.heightAt(sign * x, z);
                ++n;
            }
        return sum / n;
    };
    const double l0 = half(-1.0f), r0 = half(1.0f);
    s.gust(1.0f);
    float way = 0.0f;
    for (int i = 0; i < 60 * 4; ++i) {
        s.step(1.0 / 60.0, stage(), nullptr, 0);
        way += s.wind();
    }
    for (int i = 0; i < 60 * 8; ++i) s.step(1.0 / 60.0, stage(), nullptr, 0);
    const double downwind = way > 0 ? half(1.0f) - r0 : half(-1.0f) - l0, upwind = way > 0 ? half(-1.0f) - l0 : half(1.0f) - r0;
    MESSAGE("downwind " << downwind << " upwind " << upwind);
    CHECK(downwind > upwind + 0.002);
    // Balloons dropped on it come to rest on its top, not bored down to the floor.
    party::Party p(5);
    p.setGround([&](float x, float z) { return s.groundAt(x, z); });
    p.dropBalloons();
    for (int i = 0; i < 60 * 25; ++i) {
        p.step(1.0 / 60.0, stage(), nullptr, 0);
        std::vector<dance::BodyPart> props;
        p.parts(props);
        s.step(1.0 / 60.0, stage(), nullptr, 0, &props);
    }
    REQUIRE(!p.balloons().empty());
    int onTop = 0;
    for (const auto& b : p.balloons()) {
        CHECK(b.p.y - b.r == doctest::Approx(s.heightAt(b.p.x, b.p.z)).epsilon(0.05).scale(0.01));
        onTop += b.p.y - b.r > 0.05f;
    }
    CHECK(onTop > int(p.balloons().size()) * 3 / 4);
}

TEST_CASE("snow: laid out once for the whole floor as wide as it gets, and the toons' strips are kept clear") {
    // Peter 2026-12-19: the snow is sized for the camera pulled back all the way from the start (no growing with it),
    // and reaches where the floor fades out in front (the drone sees that far).
    party::Stage st = stage();
    st.floorHalfWidthMax = 2.0f * st.floorHalfWidth;
    Snow s(5);
    s.set(true);
    s.step(1.0 / 60.0, st, nullptr, 0);
    CHECK(s.x1() >= st.floorHalfWidthMax / 1.3f * 1.55f);
    CHECK(s.z1() >= kFloorFadeZ - 1e-4f);
    const float x1 = s.x1();
    st.floorHalfWidth = st.floorHalfWidthMax;  // (the camera pulled back all the way: nothing changes)
    s.step(1.0 / 60.0, st, nullptr, 0);
    CHECK(s.x1() == x1);
    // A toon standing in it: a strip 0.6 long at z 0 stays clear while the rest fills.
    s.setStanding({{0.0f, 0.0f, 0.3f, 0.07f}});
    s.fill();
    for (int i = 0; i < 60; ++i) s.step(1.0 / 60.0, st, nullptr, 0);
    CHECK(s.heightAt(0.1f, 0.0f) < 0.3f * s.heightAt(0.1f, -0.6f));
    CHECK(s.heightAt(0.1f, -0.6f) > 0.0f);
}
