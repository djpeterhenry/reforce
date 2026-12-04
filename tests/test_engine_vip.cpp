// The VIP section (engine/Vip.hpp).
//   - the area: in the front left corner; confine keeps people on their side of the ropes
//   - Mingle with a zone: the main floor's spots keep out of the area, the VIP's stay in it
//   - the bouncer: guards, unhooks the rope, swings it open, holds it while wanted, closes and hooks it again
//   - the ropes come up (posts, ropes, sign) and go away again; the bouncer's pose stays finite
//   - a crowd: the area grows wider and deeper with the people in it (up to kCapacity), more posts along its back, and
//     the main floor keeps clear of the line at the rope; the bouncer's stop hand
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "engine/Vip.hpp"

using namespace reforce::engine;
using namespace reforce::engine::vip;
using dance::V3;

namespace {
bool finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
}  // namespace

TEST_CASE("vip: the area is the front left corner; confine keeps each side to its side") {
    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area a = area(cam);
    CHECK(a.x1 < 0.0f);
    CHECK(a.x1 > a.edgeX + 1.0f);
    CHECK(a.z0 < 0.0f);
    CHECK(a.z0 > cam.floorBack);
    CHECK(a.gateA < a.gateB);
    CHECK(a.gateB < a.front);
    for (float x = -4.0f; x <= 2.0f; x += 0.1f)
        for (float z = -1.0f; z <= 0.4f; z += 0.05f) {
            float ix = x, iz = z;
            confine(a, ix, iz, true);
            CHECK(a.inside(ix, iz, kPadIn - 1e-3f));
            float ox = x, oz = z;
            confine(a, ox, oz, false);
            CHECK_FALSE(a.inside(ox, oz, -kPadOut + 1e-3f));
            // Already on their side: unmoved.
            float sx = ix, sz = iz;
            CHECK_FALSE(confine(a, sx, sz, true));
        }
}

TEST_CASE("vip: Mingle with a zone keeps the main floor out of the area and the VIPs in it") {
    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area a = area(cam);
    for (int inside = 0; inside < 2; ++inside) {
        Mingle m;
        m.setZone(zone(a, inside != 0));
        std::vector<MinglePerson> people;
        const int n = inside ? 3 : 6;
        for (int i = 0; i < n; ++i) people.push_back({std::uint64_t(200 + i), 0, 0, 0, false});
        const double dt = 1.0 / 30;
        int bad = 0, total = 0;
        for (int f = 0; f < 30 * 120; ++f) {
            const auto spots = m.plan(people, cam, f * dt * 2.0, dt, 7);
            for (std::size_t i = 0; i < people.size(); ++i) {
                auto& p = people[i];
                const auto& s = spots[i];
                if (!p.placed) p.x = s.x, p.z = s.z, p.placed = true;
                const float dx = s.x - p.x, dz = s.z - p.z, d = std::hypot(dx, dz), step = 0.75f * float(dt);
                if (d > step) p.x += dx / d * step, p.z += dz / d * step;
                else p.x = s.x, p.z = s.z;
                ++total;
                const bool in = a.inside(s.x, s.z, -0.02f);
                bad += inside ? !a.inside(s.x, s.z, kPadIn - 0.05f) : (in || a.inside(s.x, s.z, -kPadOut + 0.05f));
            }
        }
        INFO("inside " << inside);
        CHECK(bad == 0);
        CHECK(total > 0);
    }
}

TEST_CASE("vip: the bouncer unhooks the rope, holds it open while wanted, then hooks it back") {
    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area a = area(cam);
    Bouncer b;
    float x = a.x1 + 0.42f, z = a.gateMid();
    const double dt = 1.0 / 60;
    auto run = [&](double seconds, bool want) {
        for (int i = 0; i < int(seconds / dt); ++i) {
            const V3 hand{x - 0.2f, 0.5f, z};
            b.step(dt, a, want, hand, x, z);
            // He walks to his spot.
            const float dx = b.spotX() - x, dz = b.spotZ() - z, d = std::hypot(dx, dz), s = 1.0f * float(dt);
            if (d > s) x += dx / d * s, z += dz / d * s;
            else x = b.spotX(), z = b.spotZ();
            CHECK(finite(b.ropeEnd()));
            CHECK(std::isfinite(b.facing()));
        }
    };
    run(1.0, false);
    CHECK(b.gate() == Gate::Guard);
    CHECK(b.hold() == doctest::Approx(0.0f));
    run(5.0, true);
    CHECK(b.open());
    CHECK(b.hold() == doctest::Approx(1.0f));
    run(3.0, true);
    CHECK(b.open());  // (held while wanted)
    run(8.0, false);
    CHECK(b.gate() == Gate::Guard);
    CHECK(b.ropeEnd().x == doctest::Approx(a.x1));
    CHECK(b.ropeEnd().z == doctest::Approx(a.gateB));
    // Wanted again while closing: back to open.
    run(5.0, true);
    CHECK(b.open());
}

TEST_CASE("vip: the ropes come up and go away; the bouncer's pose stays finite") {
    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area a = area(cam);
    Ropes r;
    CHECK_FALSE(r.active());
    std::vector<dance::BodyPart> parts;
    const double dt = 1.0 / 60;
    std::size_t most = 0;
    for (int i = 0; i < 180; ++i) {
        r.step(dt, a, true, {a.x1, kPostHeight, a.gateB}, false, i * dt * 2);
        parts.clear();
        r.parts(parts);
        most = std::max(most, parts.size());
        for (const auto& p : parts) {
            CHECK(finite(p.frame.o));
            CHECK(std::isfinite(p.len));
        }
    }
    CHECK(r.up());
    CHECK(most > 40);
    CHECK(r.posts().size() >= 4);
    std::vector<std::array<float, 4>> sh;
    r.shadows(sh);
    CHECK(sh.size() == r.posts().size());
    // The gate swung open (its end in the bouncer's hand).
    parts.clear();
    r.step(dt, a, true, {a.x1 + 0.6f, 0.6f, a.z0 - 0.1f}, true, 0);
    r.parts(parts);
    for (const auto& p : parts) CHECK(finite(p.frame.o));
    for (int i = 0; i < 180; ++i) r.step(dt, a, false, {}, false, 0);
    CHECK_FALSE(r.active());
    parts.clear();
    r.parts(parts);
    CHECK(parts.empty());

    const auto spec = bouncerSpec(5);
    const auto sk = dance::makeSkeleton(spec.look);
    for (double beat = 0; beat < 16; beat += 0.13)
        for (float hold : {0.0f, 0.5f, 1.0f})
            for (float wave : {0.0f, 1.0f}) {
                const auto p = bouncerPose(beat, sk, hold, wave);
                CHECK(finite(p.handL));
                CHECK(finite(p.handR));
                CHECK(std::isfinite(p.headYaw));
            }
}

TEST_CASE("vip: the area grows with the crowd up to its capacity, and the main floor keeps clear of the line") {
    CHECK(widthFor(0) == doctest::Approx(kWidth));
    CHECK(widthFor(kRoomy) == doctest::Approx(kWidth));
    CHECK(widthFor(kRoomy + 1) > kWidth);
    CHECK(widthFor(kCapacity) == doctest::Approx(kWidthMax));
    CHECK(widthFor(kCapacity + 5) == doctest::Approx(kWidthMax));
    for (int n = 1; n <= kCapacity; ++n) CHECK(widthFor(n) >= widthFor(n - 1));

    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area small = area(cam), big = area(cam, kWidthMax);
    CHECK(big.x1 == doctest::Approx(small.x1 + (kWidthMax - kWidth)));
    CHECK(big.z0 < small.z0);  // deeper too
    CHECK(big.z0 > cam.floorBack - 0.2f);  // (full: a little behind the main floor's back row, well clear of the wall)
    CHECK(big.gateA < big.gateB);
    // Clamped to its range.
    CHECK(area(cam, 10.0f).x1 == doctest::Approx(big.x1));
    CHECK(area(cam, 0.0f).x1 == doctest::Approx(small.x1));

    // The main floor's zone widens its apron while a line waits at the rope.
    const auto plain = zone(big, false), lined = zone(big, false, 2);
    CHECK(lined.x1 > plain.x1);
    CHECK(zone(big, true).x1 == doctest::Approx(big.x1));

    // More posts along the back of the big one, all up once it has grown.
    auto postsFor = [&](const Area& a) {
        Ropes r;
        for (int i = 0; i < 240; ++i) r.step(1.0 / 60, a, true, {a.x1, kPostHeight, a.gateB}, false, 0);
        return r.posts().size();
    };
    CHECK(postsFor(big) > postsFor(small));
    // Growing while up: the posts it passes come up, nothing goes non-finite.
    Ropes r;
    std::vector<dance::BodyPart> parts;
    for (int i = 0; i < 360; ++i) {
        const float w = kWidth + (kWidthMax - kWidth) * std::min(1.0f, float(i) / 240.0f);
        const Area a = area(cam, w);
        r.step(1.0 / 60, a, true, {a.x1, kPostHeight, a.gateB}, false, i / 30.0);
        parts.clear();
        r.parts(parts);
        for (const auto& p : parts) {
            CHECK(finite(p.frame.o));
            CHECK(std::isfinite(p.len));
        }
    }
    CHECK(r.posts().size() == postsFor(big));
}

TEST_CASE("vip: the bouncer's stop hand goes up when the VIP is full") {
    const auto spec = bouncerSpec(5);
    const auto sk = dance::makeSkeleton(spec.look);
    for (double beat = 0; beat < 8; beat += 0.37) {
        const auto calm = bouncerPose(beat, sk, 0, 0, 0), stop = bouncerPose(beat, sk, 0, 0, 1);
        CHECK(finite(stop.handL));
        CHECK(stop.handL.y > calm.handL.y);  // raised
        for (float s : {0.25f, 0.5f, 0.75f}) CHECK(finite(bouncerPose(beat, sk, 1, 0, s).handL));
    }
}

TEST_CASE("vip: the ropes run to the edges of the stage, and none loom up at the stage camera's bottom edge") {
    for (const float height : {0.42f, 0.28f}) {  // (a crowd pulls the camera back)
        const auto cam = stageCamera(16.0 / 9.0, height, -1.2f, 0.29 + 0.6 * (1.0 - height / 0.42));
        const Area a = area(cam);
        Ropes r;
        for (int i = 0; i < 240; ++i) r.step(1.0 / 60, a, true, {a.x1, kPostHeight, a.gateB}, false, 0);
        const auto& posts = r.posts();
        // From the room's left wall (the drone sees it) ...
        CHECK(posts.front().first == doctest::Approx(a.wallX));
        CHECK(posts.front().first < -1.5f * float(cam.halfWidth));
        // ... to the front of the floor.
        CHECK(posts.back().second == doctest::Approx(a.endZ));
        CHECK(posts.back().first == doctest::Approx(a.x1));
        for (std::size_t i = 1; i < posts.size(); ++i)  // (no gap wider than a rope)
            CHECK(std::hypot(posts[i].first - posts[i - 1].first, posts[i].second - posts[i - 1].second) < 1.7f);
        // Past the front post: wholly below the stage camera's frame.
        for (const auto& [x, z] : posts)
            if (z > a.frontPost + 0.01f) CHECK(projectStage(cam, {x, kPostHeight + 0.06f, z}).y > 1.0f);
    }
}

TEST_CASE("vip: confine with a body's pads") {
    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area a = area(cam);
    float x = a.x1 - 0.05f, z = 0.0f;
    CHECK(confine(a, x, z, true, kBodyPadIn, kBodyPadOut));
    CHECK(x == doctest::Approx(a.x1 - kBodyPadIn));
    x = a.x1 + 0.1f, z = 0.0f;
    CHECK(confine(a, x, z, false, kBodyPadIn, kBodyPadOut));
    CHECK(x == doctest::Approx(a.x1 + kBodyPadOut));
}

TEST_CASE("vip: someone coming through the gate walks on to a free spot, not dancing in the gateway") {
    // (Peter 2026-12-03: "when people are in VIP, they seem to sometimes clump towards the entrance")
    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area a = area(cam, kWidthMax);
    const GateSpots g = gateSpots(a);
    int farOff = 0;
    for (std::uint32_t seed = 1; seed <= 20; ++seed) {
        Mingle m;
        m.setZone(zone(a, true));
        std::vector<MinglePerson> people;
        // Two inside already, and one just through the gate.
        people.push_back({std::uint64_t(300), a.x1 - 2.2f, 0.0f, 0, true});
        people.push_back({std::uint64_t(301), a.x1 - 1.4f, 0.1f, 0, true});
        people.push_back({std::uint64_t(302 + seed), g.inX, g.inZ, 0, true});
        const auto spots = m.plan(people, cam, 0.0, 1.0 / 60, seed);
        farOff += std::hypot(spots[2].x - g.inX, spots[2].z - g.inZ) > 0.5f;
        CHECK(a.inside(spots[2].x, spots[2].z, kPadIn - 1e-3f));
    }
    CHECK(farOff >= 16);  // (pickSpot avoids walks under .3; a free spot next to the gate is rare)
}

