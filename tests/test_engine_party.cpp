// Party props (engine/Party.hpp): confetti and balloons dropped on the dancers.
//   - confetti falls from above the frame, lands flat on the floor and stays; a moving foot kicks it up; a clear sweeps it
//   - balloons fall slowly, bounce, stay on the floor's area, bump each other, and a moving body part knocks them away
//   - caps, junk dt, determinism; what is drawn (parts, shadows)
#include <doctest/doctest.h>

#include <cmath>

#include "engine/Party.hpp"

using namespace reforce::engine;
using namespace reforce::engine::party;
using dance::V3;

namespace {
Stage stage() {
    Stage s;
    s.halfWidth = 1.6f;
    s.eyeZ = 4.0f;
    s.ceiling = 2.0f;
    s.ceilingWall = 2.5f;
    s.floorFront = 0.6f;
    s.floorHalfWidth = 1.6f * 1.3f;
    return s;
}
void run(Party& p, double seconds, const dance::BodyOut* bodies = nullptr, int n = 0) {
    for (int i = 0; i < int(seconds * 60); ++i) p.step(1.0 / 60.0, stage(), bodies, n);
}
}  // namespace

TEST_CASE("party: confetti falls, lands flat and stays; a foot kicks it up; a clear sweeps it") {
    Party p(3);
    p.dropConfetti();
    run(p, 0.2);
    CHECK(!p.confetti().empty());
    for (const Confetto& c : p.confetti()) CHECK(c.p.y > stage().ceilingAt(c.p.z) - 0.15f);  // from above the frame (a fifth of a second's fall)
    run(p, 20.0);
    REQUIRE(int(p.confetti().size()) == kConfettiDrop);
    int landed = 0;
    for (const Confetto& c : p.confetti()) {
        landed += c.landed;
        if (c.landed) {
            CHECK(c.p.y == doctest::Approx(0.0015f));
            CHECK(std::fabs(c.f.z.y) == doctest::Approx(1.0f));  // lying flat
            CHECK(std::fabs(c.p.x) <= stage().floorHalfWidthAt(c.p.z) + 0.2f);
        }
    }
    CHECK(landed == kConfettiDrop);
    // A foot shuffling across the floor kicks up what it passes.
    dance::BodyOut body;
    body.parts.resize(1);
    body.parts[0].frame.o = {5, 0, 0};  // (a part far away: only the feet matter here)
    body.headTop = 1.0f;
    const Confetto first = p.confetti()[0];
    for (int i = 0; i <= 40; ++i) {
        const float x = first.p.x - 0.4f + 0.02f * float(i);
        body.feet[0] = {x, 0.02f, first.p.z};
        body.feet[1] = {50, 0, 50};
        p.step(1.0 / 60.0, stage(), &body, 1);
    }
    CHECK(p.kicks() >= 1);
    run(p, 10.0);
    for (const Confetto& c : p.confetti()) CHECK(c.landed);  // back down
    std::vector<dance::BodyPart> parts;
    p.parts(parts);
    CHECK(int(parts.size()) == kConfettiDrop);
    p.clear();
    run(p, 3.0);
    CHECK(p.confetti().empty());
    CHECK(p.empty());
}

TEST_CASE("party: balloons float down, bounce, stay on the floor and are knocked around by a moving part") {
    Party p(5);
    p.dropBalloons();
    run(p, 25.0);
    REQUIRE(int(p.balloons().size()) == kBalloonDrop);
    for (const Balloon& b : p.balloons()) {
        CHECK(b.p.y >= b.r - 1e-4f);
        CHECK(b.p.y < 0.5f);  // settled near the floor
        CHECK(std::fabs(b.p.x) <= stage().floorHalfWidthAt(b.p.z) + kBalloonOffFloor + 1e-3f);
        CHECK(b.p.z >= stage().wallZ + b.r);
        CHECK(b.p.z <= stage().floorFront + 0.06f + kBalloonOffFloor);
    }
    // No two overlapping much.
    for (std::size_t i = 0; i < p.balloons().size(); ++i)
        for (std::size_t j = i + 1; j < p.balloons().size(); ++j) {
            const V3 d = p.balloons()[i].p - p.balloons()[j].p;
            CHECK(dance::length(d) > 0.8f * (p.balloons()[i].r + p.balloons()[j].r));
        }
    // A leg sweeping through a balloon knocks it away.
    const Balloon target = p.balloons()[0];
    dance::BodyOut body;
    body.rootFloor = {target.p.x, 0, target.p.z};
    body.headTop = 1.0f;
    body.parts.resize(1);
    dance::BodyPart& leg = body.parts[0];
    leg.len = 0.4f;
    leg.r0 = leg.r1 = 0.05f;
    body.feet[0] = body.feet[1] = {50, 1, 50};
    double before = 0;
    for (int i = 0; i <= 30; ++i) {
        leg.frame.o = {target.p.x - 0.5f + 0.04f * float(i), 0.0f, target.p.z};  // standing up, sweeping along +x
        p.step(1.0 / 60.0, stage(), &body, 1);
        if (i == 0) before = p.balloons()[0].v.x;
    }
    CHECK(p.hits() >= 1);
    double vmax = 0;
    for (const Balloon& b : p.balloons()) vmax = std::max(vmax, double(b.v.x));
    CHECK(vmax > before + 0.5);
    // Popped by a clear.
    std::vector<std::array<float, 4>> sh;
    p.shadows(sh);
    CHECK(int(sh.size()) == kBalloonDrop);
    p.clear();
    run(p, 2.0);
    CHECK(p.balloons().empty());
}

TEST_CASE("party: a drop covers the whole floor that shows, wall to the frame's bottom, side to side") {
    Party p(4);
    p.dropConfetti();
    p.dropBalloons();
    run(p, 25.0);
    const Stage st = stage();
    // The floor in 4 x 6 cells (depth rows from the wall to the front, columns across each row's width): confetti in
    // every one, close to evenly (each within half and double the average), and balloons in every row.
    constexpr int R = 4, C = 6;
    int cells[R][C] = {};
    int balloonRows[R] = {};
    auto cellOf = [&](V3 q, int& r, int& c) {
        r = std::clamp(int((q.z - st.wallZ) / (st.floorFront - st.wallZ) * R), 0, R - 1);
        const float w = st.floorHalfWidthAt(q.z);
        c = std::clamp(int((q.x + w) / (2.0f * w) * C), 0, C - 1);
    };
    for (const Confetto& c : p.confetti()) {
        CHECK(c.landed);
        CHECK(c.p.z >= st.wallZ - 0.05f);
        CHECK(c.p.z <= st.floorFront + 0.2f);
        CHECK(std::fabs(c.p.x) <= st.floorHalfWidthAt(c.p.z) + 0.2f);
        int r = 0, k = 0;
        cellOf(c.p, r, k);
        ++cells[r][k];
    }
    const double avg = double(kConfettiDrop) / (R * C);
    for (int r = 0; r < R; ++r)
        for (int k = 0; k < C; ++k) {
            CHECK(cells[r][k] > 0.5 * avg);
            CHECK(cells[r][k] < 2.0 * avg);
        }
    for (const Balloon& b : p.balloons()) {
        int r = 0, k = 0;
        cellOf(b.p, r, k);
        ++balloonRows[r];
    }
    for (int r = 0; r < R; ++r) {
        INFO("row ", r, ": ", balloonRows[0], " ", balloonRows[1], " ", balloonRows[2], " ", balloonRows[3]);
        CHECK(balloonRows[r] >= 3);
    }
    // They start above the frame's top edge where they are (higher towards the wall).
    Party q(4);
    q.dropConfetti();
    run(q, 0.1);
    REQUIRE(!q.confetti().empty());
    for (const Confetto& c : q.confetti()) CHECK(c.p.y > st.ceilingAt(c.p.z) - 0.02f);
}

TEST_CASE("party: a light breeze moves the balloons on the floor a little") {
    Party p(4);
    p.dropBalloons();
    run(p, 25.0);
    for (int k = 0; k < 3; ++k) {
        const std::vector<Balloon> before = p.balloons();
        run(p, 20.0);
        REQUIRE(p.balloons().size() == before.size());
        double sum = 0, most = 0;
        for (std::size_t i = 0; i < before.size(); ++i) {
            const double d = std::hypot(p.balloons()[i].p.x - before[i].p.x, p.balloons()[i].p.z - before[i].p.z);
            sum += d;
            most = std::max(most, d);
        }
        // Every 20 s: they drift (centimeters a second), never far.
        CHECK(sum / double(before.size()) > 0.05);
        CHECK(most < 1.0);
        for (const Balloon& b : p.balloons()) CHECK(b.p.y < b.r + 0.05f);  // still on the floor
    }
    // The breeze: light, and it swings round (over a few minutes it blows every way).
    double mostK = 0;
    bool east = false, west = false, north = false, south = false;
    for (int i = 0; i < 300 * 60; ++i) {
        p.step(1.0 / 60.0, stage(), nullptr, 0);
        if (i % 60) continue;
        const V3 w = p.breeze(0.0f, 0.0f);
        mostK = std::max(mostK, double(dance::length(w)));
        east |= w.x > 0.01f;
        west |= w.x < -0.01f;
        north |= w.z < -0.01f;
        south |= w.z > 0.01f;
    }
    CHECK(mostK < 0.3);
    CHECK((east && west && north && south));
    // Swirly: across the floor at one moment it blows different ways (the directions at points a unit or so apart
    // spread round the compass), and it has no sources or sinks (divergence about 0: nothing piles up).
    for (int moment = 0; moment < 4; ++moment) {
        for (int i = 0; i < 37 * 60; ++i) p.step(1.0 / 60.0, stage(), nullptr, 0);
        int quadrant[4] = {};
        double mean = 0;
        int n = 0;
        for (float x = -2.0f; x <= 2.0f; x += 0.8f)
            for (float z = -2.0f; z <= 0.6f; z += 0.65f) {
                const V3 w = p.breeze(x, z);
                ++quadrant[(w.x >= 0 ? 0 : 1) + (w.z >= 0 ? 0 : 2)];
                mean += dance::length(w);
                ++n;
                const float e = 1e-3f;
                const float div = (p.breeze(x + e, z).x - p.breeze(x - e, z).x + p.breeze(x, z + e).z - p.breeze(x, z - e).z) / (2 * e);
                CHECK(std::fabs(div) < 1e-2f);
            }
        for (int q = 0; q < 4; ++q) CHECK(quadrant[q] >= 2);
        mean /= n;
        CHECK(mean > 0.04);
        CHECK(mean < 0.13);  // light
    }
}

TEST_CASE("party: the breeze draws the balloons in from the sides and the front and back, gently") {
    Party p(4);
    p.dropBalloons();
    run(p, 25.0);
    const Stage st = stage();
    const float midZ = 0.5f * (st.wallZ + st.floorFront), halfZ = 0.5f * (st.floorFront - st.wallZ);
    // Outside the middle 45 % of the floor either way (where it pulls), and how spread they are left to right.
    auto outer = [&] {
        int n = 0;
        for (const Balloon& b : p.balloons())
            n += std::fabs(b.p.x) > 0.45f * st.floorHalfWidthAt(b.p.z) || std::fabs(b.p.z - midZ) > 0.45f * halfZ;
        return n;
    };
    auto meanX = [&] {
        double m = 0;
        for (const Balloon& b : p.balloons()) m += std::fabs(b.p.x);
        return m / double(p.balloons().size());
    };
    const int o0 = outer();
    run(p, 180.0);
    const int o180 = outer();
    INFO("outside the middle: ", o0, " then ", o180, "; mean |x| ", meanX());
    CHECK(o180 * 4 <= o0 * 3);   // fewer out at the edges
    CHECK(o180 > 0);              // a nudge: some still out there
    CHECK(meanX() > 0.4);         // spread over the middle, not gathered to a point
}

TEST_CASE("party: balloons kicked off the floor catch a gust back on now and then") {
    Party p(6);
    p.dropBalloons();
    run(p, 25.0);
    // The floor shrinks under them (as though they were kicked off past its sides): those past it are off.
    Stage narrow = stage();
    narrow.floorHalfWidth = 0.9f;
    int offAtStart = 0;
    for (const Balloon& b : p.balloons()) offAtStart += Party::offFloor(narrow, b) > 0.0f;
    REQUIRE(offAtStart >= 6);
    for (int i = 0; i < 90 * 60; ++i) p.step(1.0 / 60.0, narrow, nullptr, 0);
    int offNow = 0;
    for (const Balloon& b : p.balloons()) {
        offNow += Party::offFloor(narrow, b) > 0.0f;
        CHECK(Party::offFloor(narrow, b) <= kBalloonOffFloor + 1e-3f);  // never further than that
    }
    INFO("off the floor: ", offAtStart, " then ", offNow, ", gusts ", p.gusts());
    CHECK(p.gusts() >= offAtStart / 2);
    CHECK(offNow * 3 <= offAtStart);
}

TEST_CASE("party: snow settles on the balloons lying still, falls off one knocked rolling, melts") {
    Party p(9);
    p.dropBalloons();
    run(p, 25.0);
    REQUIRE(!p.balloons().empty());
    std::vector<dance::BodyPart> before;
    p.parts(before);
    p.setSnow(0.1f);
    run(p, 15.0);
    int capped = 0;
    for (const Balloon& b : p.balloons()) capped += b.snow > 0.5f;
    CHECK(capped > int(p.balloons().size()) / 2);
    std::vector<dance::BodyPart> withSnow;
    p.parts(withSnow);
    CHECK(withSnow.size() >= before.size() + std::size_t(capped));
    // A leg sweeping through one: it rolls and its snow comes off.
    const std::size_t k = 0;
    const float had = p.balloons()[k].snow;
    dance::BodyOut body;
    body.parts.resize(1);
    dance::BodyPart& leg = body.parts[0];
    leg.len = 0.4f;
    leg.r0 = leg.r1 = 0.05f;
    body.feet[0] = body.feet[1] = {50, 1, 50};
    const Balloon target = p.balloons()[k];
    for (int i = 0; i <= 30; ++i) {
        leg.frame.o = {target.p.x - 0.5f + 0.04f * float(i), 0.0f, target.p.z};
        p.step(1.0 / 60.0, stage(), &body, 1);
    }
    run(p, 0.5);
    CHECK(p.balloons()[k].snow < 0.5f * had);
    // The snow gone: it melts.
    p.setSnow(-1.0f / 8.0f);
    run(p, 10.0);
    for (const Balloon& b : p.balloons()) CHECK(b.snow == 0.0f);
    std::vector<dance::BodyPart> after;
    p.parts(after);
    CHECK(after.size() == before.size());
}

TEST_CASE("party: caps, junk time, determinism") {
    Party p(1);
    for (int i = 0; i < 5; ++i) p.dropBalloons(30);
    run(p, 30.0);
    int whole = 0;
    for (const Balloon& b : p.balloons()) whole += b.pop < 0;
    CHECK(whole <= kMaxBalloons);
    for (int i = 0; i < 4; ++i) {
        p.dropConfetti(1500);
        run(p, 3.0);
    }
    run(p, 20.0);
    int here = 0;
    for (const Confetto& c : p.confetti()) here += c.gone < 0;
    CHECK(here <= kMaxConfetti);
    p.step(std::nan(""), stage(), nullptr, 0);
    p.step(-1.0, stage(), nullptr, 0);
    p.step(1e9, stage(), nullptr, 0);
    for (const Confetto& c : p.confetti()) CHECK(std::isfinite(c.p.x));
    Party a(9), b(9);
    a.dropConfetti(300);
    b.dropConfetti(300);
    a.dropBalloons(10);
    b.dropBalloons(10);
    run(a, 8.0);
    run(b, 8.0);
    REQUIRE(a.confetti().size() == b.confetti().size());
    for (std::size_t i = 0; i < a.confetti().size(); ++i) CHECK(a.confetti()[i].p.x == b.confetti()[i].p.x);
    REQUIRE(a.balloons().size() == b.balloons().size());
    for (std::size_t i = 0; i < a.balloons().size(); ++i) CHECK(a.balloons()[i].p.y == b.balloons()[i].p.y);
}

TEST_CASE("party: the drone's downwash lifts confetti under it and pushes balloons down and out") {
    Party p(9);
    p.dropConfetti(900);
    p.dropBalloons(24);
    run(p, 25.0);  // all landed, the balloons settled
    const V3 drone{0.0f, 1.6f, -0.2f};
    // Balloons under it: how far they are from straight under it, before and after.
    auto spread = [&] {
        float sum = 0;
        int n = 0;
        for (const Balloon& b : p.balloons()) {
            const float d = std::hypot(b.p.x - drone.x, b.p.z - drone.z);
            if (d < 0.6f) {
                sum += d;
                ++n;
            }
        }
        return n ? sum / float(n) : 1.0f;
    };
    const float before = spread();
    for (int i = 0; i < 180; ++i) {
        p.step(1.0 / 60.0, stage(), nullptr, 0);
        p.blow(drone, 0.7f, 1.0 / 60.0);
    }
    CHECK(p.blown() > 5);
    CHECK(spread() >= before);
    // Nothing far from it is touched.
    Party q(9);
    q.dropConfetti(900);
    run(q, 25.0);
    for (int i = 0; i < 180; ++i) {
        q.step(1.0 / 60.0, stage(), nullptr, 0);
        q.blow({40.0f, 1.6f, 0.0f}, 0.7f, 1.0 / 60.0);
    }
    CHECK(q.blown() == 0);
}
