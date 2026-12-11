// Bottle service in the VIP (engine/BottleService.hpp; docs/dancers-design.md "Bottle service").
//   - the request kinds and spirits (bottle, bottle:SPIRIT; unknown spirits served as vodka)
//   - each spirit's bottle looks different (height, width, glass, liquid, flat sides)
//   - the order of things: walk in, present, set down, the sparkler burns out, walk off; timing; the bottle stays on
//     the table kBottleStaySeconds; orders wait their turn (at most kOrderQueue); a full table gives up its oldest;
//     the VIP going away sends the servers off and takes the table
//   - the sparkler's sparks; the servers' looks and poses
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "engine/BottleService.hpp"

using namespace reforce::engine;
using namespace reforce::engine::vip;
using dance::V3;

namespace {
bool finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The servers walk to their slots at a walking pace (as DancerRun's spring does, at most .75 units/s).
struct Walkers {
    std::array<std::pair<float, float>, 2> at{};
    bool stuck = false;
    void step(const BottleService& s, double dt) {
        for (int i = 0; i < 2; ++i) {
            auto& p = at[std::size_t(i)];
            if (stuck && s.phase() == Serve::WalkIn) continue;
            const float dx = s.slotX(i) - p.first, dz = s.slotZ(i) - p.second, d = std::hypot(dx, dz);
            const float most = float(0.75 * dt);
            if (d <= most) p = {s.slotX(i), s.slotZ(i)};
            else p = {p.first + dx / d * most, p.second + dz / d * most};
        }
    }
};

// Runs until `until` holds or `seconds` pass; returns the time taken (seconds), or -1.
template <class F>
double run(BottleService& s, Walkers& w, const Area& a, bool up, double seconds, F until) {
    const double dt = 1.0 / 60;
    for (double t = 0; t < seconds; t += dt) {
        s.step(dt, a, up, w.at);
        w.step(s, dt);
        if (until()) return t + dt;
    }
    return -1;
}
}  // namespace

TEST_CASE("bottles: request kinds and spirits") {
    CHECK(parseBottleRequest("bottle") == Spirit::Vodka);
    CHECK(parseBottleRequest("bottle:vodka") == Spirit::Vodka);
    CHECK(parseBottleRequest("bottle:tequila") == Spirit::Tequila);
    CHECK(parseBottleRequest("bottle:Scotch") == Spirit::Scotch);
    CHECK(parseBottleRequest("bottle:gin") == Spirit::Vodka);  // (a newer page's spirit: served all the same)
    CHECK_FALSE(parseBottleRequest("heart").has_value());
    CHECK_FALSE(parseBottleRequest("bottles").has_value());
    CHECK_FALSE(parseBottleRequest("").has_value());
    for (int i = 0; i < kSpiritCount; ++i) CHECK(parseSpirit(spiritName(Spirit(i))) == Spirit(i));
    CHECK_FALSE(parseSpirit("rum").has_value());
}

TEST_CASE("bottles: each spirit's bottle looks different") {
    struct Shape {
        float height = 0, width = 0, flat = 1;
        dance::Rgb liquid, glass;
    };
    Shape sh[kSpiritCount];
    for (int i = 0; i < kSpiritCount; ++i) {
        std::vector<dance::BodyPart> parts;
        bottleParts(Spirit(i), {0, 0, 0}, {0, 1, 0}, 1.0f, parts);
        REQUIRE(parts.size() >= 5);
        float top = 0, bottom = 1;
        for (const auto& p : parts) {
            CHECK(finite(p.frame.o));
            CHECK(p.len >= 0);
            top = std::max(top, p.frame.o.y + p.len + p.r1);
            bottom = std::min(bottom, p.frame.o.y - p.r0);
        }
        CHECK(bottom > -1e-4f);  // (stands on its base)
        CHECK(top == doctest::Approx(bottleHeight(Spirit(i))).epsilon(0.03));
        const auto& body = parts[0];  // the body: the liquid below its split, the glass above
        CHECK(body.split > 0);
        CHECK(body.split < body.len + body.r1);
        sh[i] = {top, body.r0, body.scaleZ, body.color0, body.color1};
    }
    const Shape &vodka = sh[0], &tequila = sh[1], &scotch = sh[2];
    // Vodka the tallest and slimmest; tequila squat and wide; scotch flat-sided (a decanter) in dark glass.
    CHECK(vodka.height > scotch.height);
    CHECK(scotch.height > tequila.height);
    CHECK(vodka.width < tequila.width);
    CHECK(vodka.width < scotch.width);
    CHECK(scotch.flat < 0.8f);
    CHECK(vodka.flat == 1.0f);
    CHECK(tequila.flat == 1.0f);
    auto lum = [](dance::Rgb c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; };
    CHECK(lum(scotch.glass) < 0.4f);
    CHECK(lum(vodka.glass) > 0.8f);
    // The spirit: near clear (vodka: blue over red, as clear glass), amber (tequila), deep amber (scotch).
    CHECK(vodka.liquid.b > vodka.liquid.r);
    CHECK(tequila.liquid.r > tequila.liquid.b + 0.5f);
    CHECK(scotch.liquid.r > scotch.liquid.b + 0.4f);
    CHECK(lum(scotch.liquid) < lum(tequila.liquid));
    // Scaled and placed: the same parts, moved and smaller.
    std::vector<dance::BodyPart> small;
    bottleParts(Spirit::Tequila, {1, 0.5f, -0.2f}, {0, 1, 0}, 0.5f, small);
    REQUIRE(!small.empty());
    CHECK(small[0].r0 == doctest::Approx(0.5f * tequila.width));
    CHECK(small[0].frame.o.x == doctest::Approx(1.0f));
}

TEST_CASE("bottles: the table stands in the VIP's back left corner") {
    for (const float width : {kWidth, 2.6f, kWidthMax}) {
        const auto cam = stageCamera(16.0 / 9.0, 0.42);
        const Area a = area(cam, width);
        const V3 t = tablePlace(a);
        CHECK(a.inside(t.x, t.z, kTableRadius));
        CHECK(t.z < a.z0 + kPlanIn + 0.05f);  // (in the strip by the back rope where nobody's spot is planned)
        CHECK(t.x < 0.5f * (a.edgeAt(t.z) + a.x1));  // (the left side)
        for (int s = 0; s < kTableBottles; ++s) {
            const V3 p = tableSlot(t, s);
            CHECK(std::hypot(p.x - t.x, p.z - t.z) < kTableRadius - 0.04f);
            CHECK(p.y > kTableTop);
        }
        std::vector<dance::BodyPart> parts;
        tableParts(t, 1.0f, parts);
        CHECK(parts.size() >= 4);
        parts.clear();
        tableParts(t, 0.0f, parts);
        CHECK(parts.empty());
    }
}

TEST_CASE("bottles: walk in, present, set down, the sparkler burns out, walk off; the bottle stays its time") {
    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area a = area(cam);
    BottleService s;
    Walkers w;
    CHECK_FALSE(s.serving());
    REQUIRE(s.order(Spirit::Tequila, "Sam"));
    s.step(1.0 / 60, a, true, w.at);
    REQUIRE(s.phase() == Serve::WalkIn);
    CHECK(s.spirit() == Spirit::Tequila);
    CHECK(s.who() == "Sam");
    CHECK(s.bottleInHand());
    // They come in from off the frame's left edge (out of sight), in front of the table.
    for (int i = 0; i < 2; ++i) {
        const auto e = s.entry(i);
        CHECK(e.first < a.edgeAt(e.second) - 0.5f);
        CHECK(e.second > s.table().z + kTableRadius + kBodyRadius);
        w.at[std::size_t(i)] = e;
    }
    // Walking in: the sparkler lit, the bottle up high, the table coming up.
    const double walk = run(s, w, a, true, 30, [&] { return s.phase() != Serve::WalkIn; });
    REQUIRE(walk > 0);
    CHECK(walk < kWalkMaxSeconds);
    CHECK(s.phase() == Serve::Present);
    CHECK(s.sparkle() > 0.9f);
    CHECK(s.arm(0).up > 0.9f);
    CHECK(s.arm(1).up > 0.9f);
    CHECK(s.tableShown() == doctest::Approx(1.0f));
    // Nobody walks through the table on the way: the servers stood clear of it the whole walk (checked below on the
    // way out too). At the table: both inside the VIP, beside the table, not on it.
    for (int i = 0; i < 2; ++i) {
        CHECK(a.inside(w.at[std::size_t(i)].first, w.at[std::size_t(i)].second));
        CHECK(std::hypot(w.at[std::size_t(i)].first - s.table().x, w.at[std::size_t(i)].second - s.table().z) >
              kTableRadius + 0.12f);
    }
    // Presenting: kPresentSeconds, then the bottle goes down onto the table.
    const double shown = run(s, w, a, true, 30, [&] { return s.phase() != Serve::Present; });
    CHECK(shown == doctest::Approx(kPresentSeconds).epsilon(0.02));
    CHECK(s.phase() == Serve::SetDown);
    CHECK(s.bottles().empty());
    double settled = 0;
    const double down = run(s, w, a, true, 30, [&] {
        settled = std::max(settled, double(s.settle()));
        return s.phase() != Serve::SetDown;
    });
    CHECK(down == doctest::Approx(kSetDownSeconds).epsilon(0.03));
    CHECK(settled > 0.95);
    CHECK(s.arm(0).down > 0.9f);  // (reached down to the table)
    REQUIRE(s.phase() == Serve::Burnout);
    REQUIRE(s.bottles().size() == 1);
    CHECK(s.bottles()[0].spirit == Spirit::Tequila);
    CHECK_FALSE(s.bottleInHand());
    // The sparkler burns on over it, then goes out; they head off.
    float lowest = 1;
    const double burn = run(s, w, a, true, 30, [&] {
        if (s.phase() == Serve::Burnout && s.now() > 0) lowest = std::min(lowest, s.sparkle());
        return s.phase() != Serve::Burnout;
    });
    CHECK(burn > kSparklerAfter + kSparklerOut);
    CHECK(lowest == 0.0f);
    CHECK(s.phase() == Serve::WalkOut);
    CHECK(s.sparkle() == 0.0f);
    CHECK(s.burnt() == 1.0f);
    float closest = 9;
    const double out = run(s, w, a, true, 30, [&] {
        for (int i = 0; i < 2; ++i)
            closest = std::min(closest, std::hypot(w.at[std::size_t(i)].first - s.table().x,
                                                   w.at[std::size_t(i)].second - s.table().z));
        return s.phase() != Serve::WalkOut;
    });
    REQUIRE(out > 0);
    CHECK(out < kWalkMaxSeconds);
    CHECK(closest > kTableRadius + 0.1f);
    CHECK(s.phase() == Serve::None);
    // The bottle stays on the table kBottleStaySeconds from when it was set down, then shrinks away with the table.
    REQUIRE(s.bottles().size() == 1);
    const double setAt = s.bottles()[0].since;
    const double gone = run(s, w, a, true, kBottleStaySeconds + 60, [&] { return s.bottles().empty(); });
    REQUIRE(gone > 0);
    CHECK(s.now() - setAt == doctest::Approx(kBottleStaySeconds + kBottleGone).epsilon(0.01));
    run(s, w, a, true, 2, [] { return false; });
    CHECK(s.tableShown() == 0.0f);
}

TEST_CASE("bottles: orders wait their turn; a full table gives up its oldest bottle") {
    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area a = area(cam);
    BottleService s;
    Walkers w;
    w.at = {s.entry(0), s.entry(1)};
    CHECK(s.order(Spirit::Vodka, "a"));
    std::vector<std::string> served;
    s.step(1.0 / 60, a, true, w.at);  // (a is served at once: the rest wait)
    REQUIRE(s.phase() == Serve::WalkIn);
    served.push_back(s.who());
    CHECK(s.order(Spirit::Tequila, "b"));
    CHECK(s.order(Spirit::Scotch, "c"));
    CHECK(s.order(Spirit::Vodka, "d"));
    CHECK_FALSE(s.order(Spirit::Vodka, "e"));  // (kOrderQueue waiting already)
    int nones = 0;
    Serve last = Serve::WalkIn;
    const double dt = 1.0 / 60;
    for (double t = 0; t < 200 && served.size() < 4; t += dt) {
        s.step(dt, a, true, w.at);
        if (s.phase() == Serve::WalkIn && last != Serve::WalkIn) {
            served.push_back(s.who());
            w.at = {s.entry(0), s.entry(1)};  // (new servers come on for each)
        }
        if (s.phase() == Serve::None && last != Serve::None) ++nones;
        last = s.phase();
        w.step(s, dt);
        CHECK(int(std::count_if(s.bottles().begin(), s.bottles().end(), [](const auto& b) { return b.gone < 0; })) <=
              kTableBottles);
    }
    CHECK(served == std::vector<std::string>{"a", "b", "c", "d"});
    CHECK(nones == 3);  // (each service ends with a step of none: the stage takes its servers away)
    run(s, w, a, true, 60, [&] { return s.phase() == Serve::None; });
    // Four set down on a table of three: the first gave its place to the fourth.
    REQUIRE(s.bottles().size() == 3);
    std::vector<Spirit> on;
    std::vector<int> slots;
    for (const auto& b : s.bottles()) on.push_back(b.spirit), slots.push_back(b.slot);
    CHECK(on == std::vector<Spirit>{Spirit::Tequila, Spirit::Scotch, Spirit::Vodka});
    std::sort(slots.begin(), slots.end());
    CHECK(slots == std::vector<int>{0, 1, 2});
}

TEST_CASE("bottles: the VIP going away sends the servers off; a crowd in the way doesn't hold them up") {
    const auto cam = stageCamera(16.0 / 9.0, 0.42);
    const Area a = area(cam);
    {
        BottleService s;
        Walkers w;
        w.at = {s.entry(0), s.entry(1)};
        s.order(Spirit::Scotch, "x");
        s.order(Spirit::Vodka, "y");
        run(s, w, a, true, 30, [&] { return s.phase() == Serve::Present; });
        REQUIRE(s.phase() == Serve::Present);
        s.step(1.0 / 60, a, false, w.at);
        CHECK(s.phase() == Serve::WalkOut);
        CHECK(s.waiting() == 0);
        CHECK(s.bottleInHand());  // (she takes it back with her)
        run(s, w, a, false, 30, [&] { return s.phase() == Serve::None; });
        CHECK(s.phase() == Serve::None);
        run(s, w, a, false, 2, [] { return false; });
        CHECK(s.tableShown() == 0.0f);
        CHECK(s.bottles().empty());
        CHECK_FALSE(s.bottleInHand());
    }
    {
        BottleService s;
        Walkers w;
        w.at = {s.entry(0), s.entry(1)};
        w.stuck = true;
        s.order(Spirit::Vodka, "z");
        const double t = run(s, w, a, true, 30, [&] { return s.phase() == Serve::Present; });
        CHECK(t == doctest::Approx(kWalkMaxSeconds).epsilon(0.01));
    }
}

TEST_CASE("bottles: the sparkler sprays while lit and stops") {
    Sparkler sp(3);
    const V3 tip{0.2f, 1.1f, -0.1f};
    const double dt = 1.0 / 60;
    for (int f = 0; f < 60; ++f) sp.step(dt, tip, 1.0f);
    CHECK(sp.count() > 100);
    CHECK(sp.count() <= std::size_t(kMaxSparklerSparks));
    std::vector<stagefx::Streak> st;
    sp.streaks(st);
    REQUIRE(st.size() == sp.count() + 1);  // (and the hot tip)
    float high = 0;
    for (const auto& s : st) {
        CHECK(finite(s.a));
        CHECK(finite(s.b));
        CHECK(s.bright >= 0);
        high = std::max(high, s.b.y);
        CHECK(std::hypot(s.b.x - tip.x, s.b.z - tip.z) < 0.6f);  // (a small fountain, not a stage effect)
    }
    CHECK(high > tip.y + 0.1f);
    CHECK(high < tip.y + 0.6f);
    std::vector<stagefx::SparkLight> l;
    sp.lights(l);
    CHECK(l.size() == 1);
    for (int f = 0; f < 60; ++f) sp.step(dt, tip, 0.0f);
    CHECK(sp.count() == 0);
    CHECK_FALSE(sp.active());
    l.clear();
    sp.lights(l);
    CHECK(l.empty());
    std::vector<dance::BodyPart> parts;
    const V3 end = sparklerParts({0, 1, 0}, 1.0f, 1.0f, 0.0f, parts);
    CHECK(end.y > 1.05f);
    std::vector<dance::BodyPart> burnt;
    const V3 end2 = sparklerParts({0, 1, 0}, 1.0f, 0.0f, 1.0f, burnt);
    CHECK(end2.y < end.y);
    CHECK(burnt.size() < parts.size());  // (no glowing end)
}

TEST_CASE("bottles: the servers are feminine, in black cocktail dresses; their poses") {
    for (std::uint32_t seed : {1u, 2u, 77u, 1234u}) {
        for (int role = 0; role < 2; ++role) {
            const DancerSpec sp = serverSpec(seed, role);
            CHECK(sp.feminine);
            CHECK(sp.look.outfit == dance::Outfit::Dress);
            CHECK(sp.look.topFabric == dance::Fabric::Matte);
            CHECK(sp.look.top.r + sp.look.top.g + sp.look.top.b < 0.3f);  // (black)
            CHECK(sp.look.beard == dance::Beard::None);
            CHECK(sp.look.hat == dance::Hat::None);
            CHECK(sp.tag.empty());
        }
    }
    const DancerSpec sp = serverSpec(5, 0);
    const dance::Skeleton sk = dance::makeSkeleton(sp.look);
    const dance::DancePose high = serverPose(3.25, sk, {1, 0, 0});
    const dance::DancePose down = serverPose(3.25, sk, {0, 1, 0});
    const dance::DancePose open = serverPose(3.25, sk, {0, 0, 1});
    CHECK(high.handR.y > sk.shoulderY + 0.15f);  // (up beside her head)
    // The sparkler server: both hands up, the left mirroring the right (one at rest: the left on her hip).
    ServerArm bothUp{1, 0, 0};
    bothUp.both = true;
    const dance::DancePose two = serverPose(3.25, sk, bothUp);
    CHECK(two.handL.y > sk.shoulderY + 0.15f);
    CHECK(two.handL.x == doctest::Approx(-two.handR.x));
    CHECK(high.handL.y < sk.shoulderY);
    ServerArm bothRest{};
    bothRest.both = true;
    CHECK(serverPose(3.25, sk, bothRest).handL.y < sk.shoulderY);
    CHECK(high.handR.x < -sk.shoulderHalf);       // (outside it: not through it)
    CHECK(down.handR.z > 0.15f);                  // (reaching forward)
    CHECK(down.chestPitch > 0.1f);
    CHECK(open.fist < 0.1f);
    for (const auto* p : {&high, &down, &open}) {
        float f[dance::kPoseFloats];
        dance::poseToFloats(*p, f);
        for (float v : f) CHECK(std::isfinite(v));
    }
    // The arm within reach in every pose (no over-stretched arm).
    for (const auto* p : {&high, &down, &open}) {
        const V3 sh{-sk.shoulderHalf, sk.shoulderY, 0};
        CHECK(dance::length(p->handR - sh) < sk.upperArm + sk.forearm + 0.01f);
    }
}
