// engine/Winter (Peter 2026-12-18, prototypes): the Christmas tree, string lights, presents, the snowman.
#include <doctest/doctest.h>

#include <cmath>

#include "engine/Winter.hpp"

using namespace reforce::engine;
using winter::V3;

namespace {
winter::Stage stage() {
    winter::Stage s;
    s.st.halfWidth = 1.6f;
    s.st.eyeZ = 6.0f;
    s.topAtGarland = 2.2f;
    return s;
}
bool finite(V3 p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
bool finiteParts(const std::vector<winter::BodyPart>& ps) {
    for (const auto& p : ps)
        if (!finite(p.frame.o) || !std::isfinite(p.len) || !std::isfinite(p.r0) || !(p.r0 >= 0.0f)) return false;
    return true;
}
}  // namespace

TEST_CASE("winter chase patterns: every pattern lights some and not all; a build fills from the bottom; a burst blazes") {
    for (int pat = 0; pat < winter::kChasePatterns; ++pat) {
        int lit = 0;
        for (int i = 0; i < 64; ++i) {
            const float l = winter::chase(pat, i, 64, 10.1, 0.0f, 0.0f, 3);
            CHECK(std::isfinite(l));
            CHECK(l >= 0.0f);
            lit += l > 0.5f;
        }
        CHECK(lit > 0);
        CHECK(lit < 64);
    }
    // Half way through a build: the lower half on, the top dark.
    float low = 0, high = 0;
    for (int i = 0; i < 20; ++i) low += winter::chase(1, i, 64, 10.3, 0.5f, 0.0f, 3);
    for (int i = 44; i < 64; ++i) high += winter::chase(1, i, 64, 10.3, 0.5f, 0.0f, 3);
    CHECK(low > 4.0f * high);
    for (int i = 0; i < 64; ++i) CHECK(winter::chase(2, i, 64, 3.0, 0.0f, 1.0f, 3) == doctest::Approx(2.0f));
}

TEST_CASE("the Christmas tree grows in at the back right, its bulbs on the tree, bursts on a drop, goes") {
    winter::Tree tree;
    const winter::Stage s = stage();
    winter::Music m;
    tree.set(true);
    for (int f = 0; f < 120; ++f) {
        m.beat += 2.0 / 60.0;
        tree.step(1.0 / 60.0, m, s);
    }
    CHECK(tree.shown() == doctest::Approx(1.0f));
    CHECK(tree.base().x > 0.9f);
    CHECK(tree.base().z == doctest::Approx(winter::kTreeZ));
    for (int i = 0; i < winter::kTreeBulbs; ++i) {
        const V3 b = (tree.bulbAt(i) - tree.base()) * (1.0f / winter::kTreeScale);
        const float r = std::hypot(b.x, b.z);
        CHECK(r == doctest::Approx(winter::Tree::radiusAt(b.y) + 0.008f).epsilon(0.02));
        CHECK(b.y > 0.1f);
        CHECK(b.y < winter::kTreeHeight);
    }
    std::vector<winter::BodyPart> parts;
    tree.parts(parts);
    CHECK(parts.size() > 80);
    CHECK(finiteParts(parts));
    // The drop: all blazing, sparks from the star.
    m.drop = 1.0;
    tree.step(1.0 / 60.0, m, s);
    CHECK(tree.burst() > 0.9f);
    CHECK(tree.sparks() > 100);
    for (int i = 0; i < winter::kTreeBulbs; ++i) CHECK(tree.bulb(i) > 1.8f);
    m.drop = 0.0;
    for (int f = 0; f < 240; ++f) {
        m.beat += 2.0 / 60.0;
        tree.step(1.0 / 60.0, m, s);
    }
    CHECK(tree.burst() == 0.0f);
    CHECK(tree.sparks() == 0);
    // Its keep-out round the trunk; off: it shrinks away.
    CHECK(tree.keep().r > 0.4f);
    tree.set(false);
    for (int f = 0; f < 60; ++f) tree.step(1.0 / 60.0, m, s);
    CHECK(!tree.active());
    parts.clear();
    tree.parts(parts);
    CHECK(parts.empty());
}

TEST_CASE("string lights hang across the top of the frame and swing on a drop") {
    winter::Garland g;
    const winter::Stage s = stage();
    winter::Music m;
    g.set(true);
    for (int f = 0; f < 180; ++f) {
        m.beat += 2.0 / 60.0;
        g.step(1.0 / 60.0, m, s);
    }
    for (int i = 0; i < g.count(); ++i) {
        const V3 p = g.bulbAt(i);
        CHECK(p.y < s.topAtGarland);
        CHECK(p.y > s.topAtGarland - 0.6f);
        CHECK(std::fabs(p.x) < s.st.halfWidthAt(winter::kGarlandZ) * 1.1f);
    }
    const V3 before = g.bulbAt(6);
    m.drop = 1.0;
    g.step(1.0 / 60.0, m, s);
    for (int f = 0; f < 10; ++f) g.step(1.0 / 60.0, m, s);
    CHECK(std::fabs(g.bulbAt(6).z - before.z) > 0.01f);
    std::vector<winter::BodyPart> parts;
    g.parts(parts);
    CHECK(finiteParts(parts));
    std::vector<stagefx::Streak> dots;
    g.streaks(dots);
    CHECK(dots.size() > 20);
}

TEST_CASE("presents: wrapped by the tree and the snowman, a drop pops them open, new ones 16 bars later") {
    winter::Gifts gifts;
    const winter::Stage s = stage();
    winter::Music m;
    const V3 tree{1.4f, 0, winter::kTreeZ}, snow{-1.4f, 0, winter::kSnowmanZ};
    gifts.set(true);
    for (int f = 0; f < 60; ++f) {
        m.beat += 2.0 / 60.0;
        gifts.step(1.0 / 60.0, m, s, tree, snow);
    }
    CHECK(gifts.wrapped() == winter::kGifts);
    std::vector<winter::Keep> keeps;
    gifts.keeps(keeps);
    CHECK(keeps.size() == std::size_t(winter::kGifts));
    m.drop = 1.0;
    gifts.step(1.0 / 60.0, m, s, tree, snow);
    m.drop = 0.0;
    for (int f = 0; f < 30; ++f) {
        m.beat += 2.0 / 60.0;
        gifts.step(1.0 / 60.0, m, s, tree, snow);
    }
    CHECK(gifts.wrapped() == 0);
    CHECK(gifts.opened() == winter::kGifts);
    CHECK(gifts.confetti() > std::size_t(winter::kGifts * winter::kGiftConfetti / 2));
    std::vector<winter::BodyPart> parts;
    gifts.parts(parts);
    CHECK(finiteParts(parts));
    // The confetti comes down and stays; 16 bars on new ones are wrapped.
    for (int f = 0; f < 60 * 8; ++f) {
        m.beat += 2.0 / 60.0;
        gifts.step(1.0 / 60.0, m, s, tree, snow);
    }
    CHECK(gifts.confetti() > 100);
    for (int f = 0; f < 60 * 30 && gifts.wrapped() < winter::kGifts; ++f) {
        m.beat += 2.0 / 60.0;
        gifts.step(1.0 / 60.0, m, s, tree, snow);
    }
    CHECK(gifts.wrapped() == winter::kGifts);
    for (int f = 0; f < 60; ++f) {  // (popped in)
        m.beat += 2.0 / 60.0;
        gifts.step(1.0 / 60.0, m, s, tree, snow);
    }
    // Opened by hand: on the next beat.
    gifts.open();
    for (int f = 0; f < 50; ++f) {
        m.beat += 2.0 / 60.0;
        gifts.step(1.0 / 60.0, m, s, tree, snow);
    }
    CHECK(gifts.opened() == winter::kGifts);
    gifts.clear();
    for (int f = 0; f < 120; ++f) gifts.step(1.0 / 60.0, m, s, tree, snow);
    CHECK(!gifts.active());
}

TEST_CASE("the snowman bops on the beat and jumps on a drop, his hat flying up and landing back") {
    winter::Snowman sm;
    const winter::Stage s = stage();
    winter::Music m;
    sm.set(true);
    float maxHop = 0, minLean = 1, maxLean = -1;
    for (int f = 0; f < 240; ++f) {
        m.beat += 2.0 / 60.0;
        sm.step(1.0 / 60.0, m, s);
        maxHop = std::max(maxHop, sm.hop());
        minLean = std::min(minLean, sm.lean());
        maxLean = std::max(maxLean, sm.lean());
    }
    CHECK(sm.base().x < -0.9f);
    CHECK(maxHop > 0.005f);
    CHECK(maxHop < 0.03f);
    CHECK(minLean < -0.05f);
    CHECK(maxLean > 0.05f);
    m.drop = 1.0;
    sm.step(1.0 / 60.0, m, s);
    m.drop = 0.0;
    float jump = 0, hat = 0;
    for (int f = 0; f < 90; ++f) {
        m.beat += 2.0 / 60.0;
        sm.step(1.0 / 60.0, m, s);
        jump = std::max(jump, sm.hop());
        hat = std::max(hat, sm.hatLift());
    }
    CHECK(jump > 0.1f);
    CHECK(hat > 0.15f);
    CHECK(sm.hatLift() == 0.0f);
    std::vector<winter::BodyPart> parts;
    sm.parts(parts);
    CHECK(parts.size() > 20);
    CHECK(finiteParts(parts));
}

