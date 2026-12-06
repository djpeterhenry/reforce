// Bubbles (docs/3d-design.md "Bubbles"): engine/Bubbles' simulation and the bubble solid's keys.
//   - pops land on beat lines: planned a beat ahead (the film's doom rising over that beat), started in the substep
//     the beat line is crossed; a drop pops many at once (on the next beat line) and blows a burst in
//   - bubbles are blown in on the bar's 16ths; a build blows more in and makes them tremble; a breakdown's start is calm
//   - determinism (same seed; the same at 30 / 60 / 144 fps without a clock), seeds differ
//   - bounded catch-up and clock jumps (re-based), junk inputs (NaN, inf, 1e300) stay finite, the count stays bounded
//   - the air is divergence free; touching bubbles bounce or cluster (walls at the 120-degree distance); the spray
//   - Src sides: both wands blow every bar
//   - Src side: the wand stays on one seeded side (both occur over seeds), low, blowing inward; new bubbles aren't lost
//     off their own side
//   - hearts (Hart): blown in bonded pairs of equal halves that share one point below their wall, stay nearly upright,
//     never stick to others, and pop together on one beat line
//   - Kind ruby: one stone, inside the frame, beating on the beat, flaring on a drop, never popping
//   - the guests' gems (Settings::leaves, blowGem): each its own cut and stone, rising and turning, fading out from a
//     beat line after Life (never popping), refused past Max (those fading out don't count)
//   - the solid's keys (Src literal, defaults, the scene files)
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "engine/Bubbles.hpp"
#include "engine/Solids.hpp"
#include "scene/SceneConfig.hpp"
#include "scene/SceneFile.hpp"
#include "scene/SceneType.hpp"

using namespace reforce::engine;
using namespace reforce::engine::bubbles;

namespace {

constexpr double kAspect = 16.0 / 9.0;

Clock clock120(double t) {
    Clock c;
    c.on = true;
    c.beat = 2.0 * t;
    c.bar = c.beat / 4.0;
    c.phrase = c.bar / 16.0;
    return c;
}

void run(Sim& s, const bubbles::Controls& c, double seconds, double fps, bool withClock, double t0 = 0.0) {
    const int n = int(std::lround(seconds * fps));
    for (int i = 1; i <= n; ++i) {
        const double t = t0 + double(i) / fps;
        s.step(t, c, withClock ? clock120(t) : Clock{});
    }
}

bool same(const Sim& a, const Sim& b) {
    if (a.bubbles().size() != b.bubbles().size()) return false;
    for (std::size_t i = 0; i < a.bubbles().size(); ++i) {
        const Bubble& x = a.bubbles()[i];
        const Bubble& y = b.bubbles()[i];
        if (x.id != y.id || x.x != y.x || x.y != y.y || x.r != y.r || x.pop != y.pop || x.mode != y.mode) return false;
    }
    return a.droplets().size() == b.droplets().size() && a.tally().popped == b.tally().popped;
}

void checkBounds(const Sim& s) {
    CHECK(int(s.bubbles().size()) <= kMaxBubbles);
    CHECK(int(s.droplets().size()) <= kMaxDroplets);
    for (const Bubble& b : s.bubbles()) {
        REQUIRE(std::isfinite(b.x));
        REQUIRE(std::isfinite(b.y));
        REQUIRE(std::isfinite(b.vx));
        REQUIRE(std::isfinite(b.vy));
        REQUIRE(std::isfinite(b.r));
        CHECK(b.r > 0);
        CHECK(b.x > -0.6);
        CHECK(b.x < s.aspect() + 0.6);
        CHECK(b.y > -0.6);
        CHECK(b.y < 2.5);
        for (double m : b.mode) CHECK(std::fabs(m) <= 0.12 + 1e-12);
        CHECK(b.doom >= 0.0);
        CHECK(b.doom <= 1.0);
    }
    for (const Droplet& d : s.droplets()) {
        REQUIRE(std::isfinite(d.x));
        REQUIRE(std::isfinite(d.y));
    }
}

}  // namespace

TEST_CASE("bubbles: sources parse; the air is divergence free and smooth") {
    CHECK(parseSource("wand") == Source::Wand);
    CHECK(parseSource(" Edge ") == Source::Edge);
    CHECK(parseSource("AIR") == Source::Air);
    CHECK(parseSource("") == Source::Wand);
    CHECK_FALSE(parseSource("bathtub"));
    CHECK(std::string(sourceName(Source::Edge)) == "edge");
    // div v = d vx / dx + d vy / dy = 0 (the curl of a potential), and the speeds are of order 1.
    double maxDiv = 0, maxSpeed = 0, meanSpeed = 0;
    int n = 0;
    for (double t : {0.0, 3.3, 17.0})
        for (int y = 1; y < 20; ++y)
            for (int x = 1; x < 35; ++x) {
                const double px = x / 20.0, py = y / 20.0, e = 1e-3;
                double vx, vy, ax, ay, bx, by, cx, cy, dx, dy;
                Sim::airAt(px, py, t, 7, vx, vy);
                Sim::airAt(px + e, py, t, 7, ax, ay);
                Sim::airAt(px - e, py, t, 7, bx, by);
                Sim::airAt(px, py + e, t, 7, cx, cy);
                Sim::airAt(px, py - e, t, 7, dx, dy);
                const double div = (ax - bx) / (2 * e) + (cy - dy) / (2 * e);
                maxDiv = std::max(maxDiv, std::fabs(div));
                maxSpeed = std::max(maxSpeed, std::hypot(vx, vy));
                meanSpeed += std::hypot(vx, vy);
                ++n;
            }
    meanSpeed /= n;
    CHECK(maxDiv < 0.05 * std::max(1.0, maxSpeed));
    CHECK(meanSpeed > 0.1);
    CHECK(maxSpeed < 6.0);
    double vx, vy;
    Sim::airAt(std::nan(""), 0.5, 0.0, 1, vx, vy);
    CHECK(vx == 0.0);
}

TEST_CASE("bubbles: pops land on beat lines, planned a beat ahead, the film draining black first") {
    bubbles::Settings st;
    st.seed = 11;
    bubbles::Controls c;
    c.blow = 8;
    c.pop = 1.5;
    Sim s(st, kAspect, 0.0);
    // One substep per step (120 fps): a pop must start in a step whose beat crossed a whole number.
    std::int64_t popped = 0;
    int checked = 0;
    double maxDoomBefore = 0;
    for (int i = 1; i <= 120 * 40; ++i) {
        const double t = i / 120.0;
        const Clock k = clock120(t);
        const double prevBeat = 2.0 * (i - 1) / 120.0;
        for (const Bubble& b : s.bubbles())
            if (b.popLine != 0 && b.pop < 0) maxDoomBefore = std::max(maxDoomBefore, b.doom);
        s.step(t, c, k);
        if (s.tally().popped > popped) {
            CHECK(std::floor(k.beat + 1e-9) != std::floor(prevBeat + 1e-9));  // a beat line was crossed
            ++checked;
        }
        popped = s.tally().popped;
    }
    CHECK(checked > 20);
    CHECK(s.tally().offBeatPops == 0);
    for (const PopEvent& e : s.pops()) {
        CHECK(e.line % 4 == 0);
        CHECK(std::floor(e.beat * 4.0 + 1e-9) == double(e.line));  // started at the line, in its substep
        CHECK(e.beat - double(e.line) / 4.0 < 1.0 / 120.0 * 2.0 + 1e-9);
    }
    CHECK(maxDoomBefore > 0.9);  // the planned pops' films drained over the beat before
    checkBounds(s);
    // A planned pop goes on the next beat line, and not before.
    bubbles::Controls quiet;
    quiet.blow = 0;
    quiet.pop = 0;
    Sim p(st, kAspect, 0.0);
    p.step(0.0, quiet, clock120(0.0));
    const std::uint32_t id = p.place(0.8, 0.5, 0.06);
    p.step(0.1, quiet, clock120(0.1));  // beat .2
    p.planPop(id);
    REQUIRE_FALSE(p.bubbles().empty());
    CHECK(p.bubbles()[0].popLine == 4);  // beat 1
    for (int i = 1; i <= 20; ++i) p.step(0.1 + i / 120.0, quiet, clock120(0.1 + i / 120.0));  // to beat .53
    CHECK(p.tally().popped == 0);
    CHECK(p.bubbles()[0].doom > 0.3);
    for (int i = 21; i <= 60; ++i) p.step(0.1 + i / 120.0, quiet, clock120(0.1 + i / 120.0));  // past beat 1
    CHECK(p.tally().popped == 1);
    REQUIRE(p.pops().size() == 1);
    CHECK(p.pops()[0].line == 4);
    CHECK(p.pops()[0].planned);
    // The pop takes kPopSeconds, then the bubble is gone and a spray is in the air.
    CHECK(p.bubbles().empty());
    CHECK(p.droplets().size() >= 8);
}

TEST_CASE("bubbles: blown in on the bar's 16ths; a build blows more and trembles, a breakdown's start is calm") {
    bubbles::Settings st;
    st.seed = 3;
    st.maxBubbles = 96;
    bubbles::Controls c;
    c.blow = 6;
    c.pop = 0;
    c.life = 4096;
    Sim s(st, kAspect, 0.0);
    std::int64_t was = 0;
    std::vector<int> sixteenths;
    for (int i = 1; i <= 120 * 8; ++i) {
        const double t = i / 120.0;
        s.step(t, c, clock120(t));
        if (s.tally().blown > was) sixteenths.push_back(int(std::floor(2.0 * t * 4.0 + 1e-9)) % 16);
        was = s.tally().blown;
    }
    REQUIRE(sixteenths.size() >= 12);
    for (int k : sixteenths) CHECK(k < 8);  // the puff comes out over the bar's first half
    CHECK(s.tally().blown >= 6 * 3);
    auto blown = [&](double build) {
        Sim b(st, kAspect, 0.0);
        for (int i = 1; i <= 60 * 16; ++i) {
            Clock k = clock120(i / 60.0);
            k.build = build;
            b.step(i / 60.0, c, k);
        }
        return b;
    };
    const Sim calm = blown(0.0), tense = blown(0.9), early = blown(0.15);
    CHECK(tense.tally().blown > calm.tally().blown * 2);
    CHECK(tense.tremble() > 0.7);
    CHECK(calm.tremble() == 0.0);
    CHECK(early.calm() > 0.5);
    // Early in a breakdown they come bigger.
    auto meanR = [](const Sim& x) {
        double r = 0;
        for (const Bubble& b : x.bubbles()) r += b.r;
        return x.bubbles().empty() ? 0.0 : r / double(x.bubbles().size());
    };
    CHECK(meanR(early) > meanR(calm) * 1.2);
    // Trembling bubbles wobble more.
    auto wobble = [](const Sim& x) {
        double m = 0;
        for (const Bubble& b : x.bubbles()) m = std::max(m, std::hypot(b.mode[0], b.mode[1]));
        return m;
    };
    CHECK(wobble(tense) > wobble(calm));
}

TEST_CASE("bubbles: a drop pops many at once on the next beat line and blows a burst in") {
    bubbles::Settings st;
    st.seed = 21;
    bubbles::Controls c;
    c.blow = 10;
    c.pop = 0;
    c.life = 4096;
    Sim s(st, kAspect, 0.0);
    run(s, c, 12, 120, true);
    int alive = 0;
    for (const Bubble& b : s.bubbles()) alive += b.pop < 0 && b.grow >= 1;
    REQUIRE(alive >= 10);
    const auto popped0 = s.tally().popped, blown0 = s.tally().blown;
    // The drop fires a third of a beat after beat 24 (t = 12.0): nothing pops until beat 25 (t = 12.5).
    for (int i = 1; i <= 60; ++i) {
        const double t = 12.0 + i / 120.0;
        Clock k = clock120(t);
        k.drop = t >= 12.17 ? std::exp(-(t - 12.17) / 2.0) : 0.0;
        s.step(t, c, k);
        if (t < 12.5 - 1e-9) CHECK(s.tally().popped == popped0);
    }
    CHECK(s.tally().bursts == 1);
    CHECK(s.tally().dropPops >= int(0.5 * alive));
    CHECK(s.tally().popped - popped0 >= int(0.5 * alive));
    CHECK(s.tally().blown - blown0 >= 10);
    for (const PopEvent& e : s.pops())
        if (!e.planned) CHECK(e.line == 100);  // beat 25
    // The drop staying high does not fire again.
    for (int i = 61; i <= 480; ++i) {
        const double t = 12.0 + i / 120.0;
        Clock k = clock120(t);
        k.drop = 0.8;
        s.step(t, c, k);
    }
    CHECK(s.tally().bursts == 1);
    checkBounds(s);
}

TEST_CASE("bubbles: deterministic, and the same at any frame rate without a clock") {
    bubbles::Settings st;
    st.seed = 42;
    bubbles::Controls c;
    c.blow = 8;
    for (Source src : {Source::Wand, Source::Edge, Source::Air}) {
        CAPTURE(int(src));
        st.source = src;
        Sim a(st, kAspect, 10.0), b(st, kAspect, 10.0), c30(st, kAspect, 10.0), c144(st, kAspect, 10.0);
        run(a, c, 20, 60, false, 10.0);
        run(b, c, 20, 60, false, 10.0);
        run(c30, c, 20, 30, false, 10.0);
        run(c144, c, 20, 144, false, 10.0);
        REQUIRE(a.bubbles().size() > 5);
        CHECK(a.tally().popped > 5);
        CHECK(same(a, b));
        CHECK(same(a, c30));
        CHECK(same(a, c144));
        // With the clock too: repeatable.
        Sim d(st, kAspect, 0.0), e(st, kAspect, 0.0);
        run(d, c, 15, 60, true);
        run(e, c, 15, 60, true);
        CHECK(same(d, e));
    }
    st.source = Source::Wand;
    Sim x(st, kAspect, 10.0);
    run(x, c, 20, 60, false, 10.0);
    st.seed = 43;
    Sim y(st, kAspect, 10.0);
    run(y, c, 20, 60, false, 10.0);
    CHECK_FALSE(same(x, y));
}

TEST_CASE("bubbles: touching bubbles bounce softly or cluster at the 120-degree distance") {
    bubbles::Controls quiet;
    quiet.blow = 0;
    quiet.pop = 0;
    quiet.air = 0;
    quiet.rise = 0;
    quiet.life = 4096;
    // Never stick: two pushed together end up apart (no overlap left).
    {
        bubbles::Settings st;
        st.cluster = 0;
        Sim s(st, kAspect, 0.0);
        s.step(0.0, quiet, {});
        s.place(0.8, 0.5, 0.05);
        s.place(0.88, 0.5, 0.05);  // overlapping by .02
        run(s, quiet, 3, 60, false);
        REQUIRE(s.bubbles().size() == 2);
        const Bubble& a = s.bubbles()[0];
        const Bubble& b = s.bubbles()[1];
        CHECK(std::hypot(a.x - b.x, a.y - b.y) > 0.097);
        CHECK(s.tally().bonds == 0);
    }
    // Always stick: they settle where their films meet at 120 degrees (equal radii: centers one radius apart).
    {
        bubbles::Settings st;
        st.cluster = 1;
        Sim s(st, kAspect, 0.0);
        s.step(0.0, quiet, {});
        s.place(0.8, 0.5, 0.05);
        s.place(0.89, 0.5, 0.05);
        run(s, quiet, 6, 60, false);
        REQUIRE(s.bubbles().size() == 2);
        const Bubble& a = s.bubbles()[0];
        const Bubble& b = s.bubbles()[1];
        CHECK(s.tally().bonds == 1);
        CHECK(a.bonds() == 1);
        CHECK(std::hypot(a.x - b.x, a.y - b.y) == doctest::Approx(0.05).epsilon(0.08));
        // One pops: the other is free again.
        s.planPop(a.id);
        run(s, quiet, 1, 60, false, 6.0);
        REQUIRE(s.bubbles().size() == 1);
        CHECK(s.bubbles()[0].bonds() == 0);
    }
}

TEST_CASE("bubbles: catch-up is bounded, clock jumps re-base, the count stays bounded") {
    bubbles::Settings st;
    st.maxBubbles = 30;
    bubbles::Controls c;
    c.blow = 64;
    c.pop = 0;
    c.life = 4096;
    Sim s(st, kAspect, 0.0);
    run(s, c, 8, 60, true);
    int alive = 0;
    for (const Bubble& b : s.bubbles()) alive += b.pop < 0;
    CHECK(alive <= 30);
    const auto lines = s.tally().lines;
    s.step(70.0, c, clock120(70.0));
    CHECK(s.lastDt() <= kMaxCatchUp * kSubstep + 1e-12);
    CHECK(s.tally().lines - lines <= kMaxLines);
    for (double beat : {10.0, 1e6, -5.0, 3e8, 0.0}) {
        Clock k = clock120(71.0);
        k.beat = beat;
        k.bar = beat / 4;
        k.phrase = beat / 64;
        const auto l0 = s.tally().lines;
        s.step(71.0 + beat * 1e-9 + 0.1, c, k);
        CHECK(s.tally().lines - l0 <= kMaxLines);
        checkBounds(s);
    }
    // After a jump back, planned pops still happen (re-planned near the clock).
    bubbles::Controls popping = c;
    popping.pop = 2;
    popping.blow = 6;
    const auto p0 = s.tally().popped;
    for (int i = 1; i <= 600; ++i) s.step(72.0 + i / 60.0, popping, clock120(i / 60.0));
    CHECK(s.tally().popped > p0 + 10);
    // Time going backwards: no substeps.
    s.step(10.0, c, clock120(10.0));
    CHECK(s.lastDt() == 0.0);
    // A drop burst may overfill Max for a moment; the extras pop on the next beat lines.
    bubbles::Settings sb;
    sb.maxBubbles = 12;
    sb.seed = 2;
    Sim b(sb, kAspect, 0.0);
    bubbles::Controls bc;
    bc.blow = 12;
    bc.pop = 0;
    bc.life = 4096;
    int peak = 0;
    for (int i = 1; i <= 120 * 20; ++i) {
        const double t = i / 120.0;
        Clock k = clock120(t);
        k.drop = (t > 8.1 && t < 9) ? 1.0 : 0.0;
        b.step(t, bc, k);
        int n = 0;
        for (const Bubble& x : b.bubbles()) n += x.pop < 0;
        peak = std::max(peak, n);
    }
    int n = 0;
    for (const Bubble& x : b.bubbles()) n += x.pop < 0;
    CHECK(peak <= 12 + 6);
    CHECK(n <= 12);
}

TEST_CASE("bubbles: junk inputs stay finite and in bounds") {
    const double inf = std::numeric_limits<double>::infinity(), nan = std::nan("");
    for (Source src : {Source::Wand, Source::Edge, Source::Air}) {
        bubbles::Settings st;
        st.source = src;
        st.maxBubbles = -5;
        st.cluster = nan;
        Sim s(st, nan, nan);
        CHECK(std::isfinite(s.aspect()));
        for (double junk : {nan, inf, -inf, 1e300, -1e300, 0.0, 1e15}) {
            bubbles::Controls c;
            c.blow = junk;
            c.size = junk;
            c.pop = junk;
            c.life = junk;
            c.air = junk;
            c.rise = junk;
            Clock k;
            k.on = true;
            k.beat = junk;
            k.bar = junk;
            k.phrase = junk;
            k.build = junk;
            k.drop = junk;
            for (int i = 0; i < 20; ++i) s.step(junk == junk ? 1.0 + i / 60.0 : junk, c, k);
            s.step(5.0, c, k);
            s.place(junk, junk, junk);
            checkBounds(s);
        }
        run(s, bubbles::Controls{}, 6, 60, false, 6.0);
        checkBounds(s);
        CHECK(s.tally().blown > 0);
    }
}

TEST_CASE("bubbles: a long run stays bounded, finite and lively") {
    bubbles::Settings st;
    st.seed = 5;
    st.maxBubbles = 60;
    bubbles::Controls c;
    c.blow = 16;
    c.pop = 1;
    Sim s(st, kAspect, 0.0);
    std::size_t maxDroplets = 0;
    double worst = 0, total = 0;
    for (int i = 1; i <= 60 * 300; ++i) {
        const double t = i / 60.0;
        Clock k = clock120(t);
        const double phrase = std::fmod(t, 32.0);
        k.build = phrase > 16 && phrase < 30 ? (phrase - 16) / 14 : 0;
        k.drop = phrase >= 30 ? 1.0 : 0.0;
        const auto t0 = std::chrono::steady_clock::now();
        s.step(t, c, k);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        worst = std::max(worst, ms);
        total += ms;
        maxDroplets = std::max(maxDroplets, s.droplets().size());
        if (i % 600 == 0) checkBounds(s);
    }
    MESSAGE("CPU per 60 fps step (up to 60 bubbles): " << total / (60 * 300) << " ms mean, " << worst << " ms worst");
    CHECK(s.tally().popped > 300);
    CHECK(s.tally().bursts >= 8);
    CHECK(maxDroplets > 20);
    CHECK(s.tally().offBeatPops == 0);
}

TEST_CASE("bubbles: the solid's keys and the content scenes") {
    namespace fs = std::filesystem;
    const fs::path pkg = fs::path(REFORCE_SOURCE_DIR) / "content/Packages/reforce.Solid.package";
    for (const char* name : {"Bubbles Drift.txt", "Bubbles Burst.txt", "Bubbles Breeze.txt", "Bubbles Hearts.txt",
                             "Ruby Heart.txt", "Ruby Hearts.txt", "Gems Diamond.txt"}) {
        CAPTURE(name);
        std::ifstream in(pkg / name);
        REQUIRE(in);
        std::stringstream ss;
        ss << in.rdbuf();
        auto file = reforce::scene::parseSceneText(ss.str(), name);
        auto cfg = std::make_shared<reforce::scene::CompiledConfig>(
            reforce::scene::compileConfig(file, reforce::scene::SceneType::Solid));
        REQUIRE(solidMesh(*cfg) == MeshKind::Bubbles);
        reforce::scene::Environment env;
        env.seed = 77;
        SolidRun r(cfg, env, name, MeshKind::Bubbles, 0.0, 1.0, 40.0, nullptr);
        r.setAspect(kAspect);
        std::size_t most = 0;
        int seen = 0, upper = 0;  // bubbles on screen after 10 s, and those in the frame's top half
        for (int i = 0; i < 60 * 30; ++i) {
            SpriteAudio a;
            a.sync.on = 1;
            a.sync.beat = 2.1 * i / 60.0;  // 126 BPM
            a.sync.bar = a.sync.beat / 4;
            a.sync.phrase = a.sync.bar / 16;
            const SolidSpec sp = r.evaluate(i / 60.0, a);
            REQUIRE(sp.mesh == MeshKind::Bubbles);
            REQUIRE(sp.bubbles);
            CHECK(std::isfinite(sp.bubbleLook.film));
            CHECK(sp.bubbleLook.opacity >= 0.0f);
            most = std::max(most, sp.bubbles->bubbles().size());
            if (i >= 600 && i % 6 == 0)
                for (const Bubble& b : sp.bubbles->bubbles()) {
                    if (b.pop >= 0 || b.y - b.r > 1.0) continue;
                    ++seen;
                    upper += b.y < 0.5;
                }
        }
        CHECK(most >= (r.bubbleSettings().kind == Kind::Ruby ? 1u : 3u));
        // The gem scenes: their cut and stone read, all their stones in after 30 s.
        const std::string n = name;
        if (n == "Ruby Hearts.txt") CHECK(most == 5u);
        if (n == "Gems Diamond.txt") {
            CHECK(r.bubbleSettings().cut == Cut::Round);
            CHECK(r.bubbleSettings().gem == Gem::Diamond);
        }
        // From the bottom edge they rise well up the frame at a club tempo, not popped near where they come in (Bubbles
        // Burst's Pop 2.5 a beat against 12 blown a bar: hardly any above .6 of the frame, Peter 2026-12-01 "I don't
        // think Bubbles Burst even works anymore").
        if (r.bubbleSettings().kind == Kind::Soap && r.bubbleSettings().source == Source::Edge) {
            MESSAGE(std::string(name) << ": in the top half " << upper << " of " << seen);
            CHECK(upper * 5 >= seen);
        }
        if (r.bubbleSettings().kind == Kind::Soap) CHECK(r.bubbleSim()->tally().popped > 0);
        CHECK(r.bubbleSim()->aspect() == doctest::Approx(kAspect));
    }
    auto compile = [](const std::string& text) {
        auto file = reforce::scene::parseSceneText(text, "test");
        return std::make_shared<reforce::scene::CompiledConfig>(
            reforce::scene::compileConfig(file, reforce::scene::SceneType::Solid));
    };
    reforce::scene::Environment env;
    env.seed = 5;
    {
        SolidRun r(compile("Mesh=\"bubbles\"\n"), env, "b", MeshKind::Bubbles, 0.0, 1.0, 40.0, nullptr);
        CHECK(r.bubbleSettings().source == Source::Wand);
        CHECK(r.bubbleSettings().maxBubbles == 40);
        const SolidSpec sp = r.evaluate(0.5);
        CHECK(sp.bubbleLook.film == doctest::Approx(520.0));
        CHECK(sp.bubbleLook.depth == doctest::Approx(0.3));
    }
    {
        SolidRun r(compile("Mesh=\"bubbles\"\nSrc=\"edge\"\nSeed=\"12\"\nMax=\"500\"\nClst=\"0\"\nFilm=\"300 + 100\"\n"
                           "Iris=\"9\"\nTint=\".5\"\n"),
                   env, "e", MeshKind::Bubbles, 0.0, 1.0, 40.0, nullptr);
        CHECK(r.bubbleSettings().source == Source::Edge);
        CHECK(r.bubbleSettings().seed == 12);
        CHECK(r.bubbleSettings().maxBubbles == kMaxBubbles);  // clamped
        CHECK(r.bubbleSettings().cluster == 0.0);
        const SolidSpec sp = r.evaluate(0.5);
        CHECK(sp.bubbleLook.film == doctest::Approx(400.0));
        CHECK(sp.bubbleLook.iris == doctest::Approx(3.0));  // clamped
        CHECK(sp.bubbleLook.tint == doctest::Approx(0.5));
    }
    CHECK(parseMeshKind("Bubbles") == MeshKind::Bubbles);
    CHECK(std::string(meshKindName(MeshKind::Bubbles)) == "bubbles");
}

TEST_CASE("bubbles: Src side blows in low from one seeded side and keeps to it") {
    CHECK(parseSource("side") == Source::Side);
    CHECK(parseSource("SIDE") == Source::Side);
    CHECK(std::string(sourceName(Source::Side)) == "side");
    int left = 0, right = 0;
    for (std::uint64_t seed = 1; seed <= 24; ++seed) {
        bubbles::Settings st;
        st.seed = seed;
        st.source = Source::Side;
        Sim s(st, kAspect, 0.0);
        (s.side() < 0 ? left : right)++;
        bubbles::Controls c;
        c.pop = 0;
        c.life = 4096;
        c.rise = 0.6;
        c.air = 0.8;
        // The wand: off its side of the frame, in the lower part, aimed inward and not down.
        for (std::int64_t k = 0; k < 64 * 16; k += 16) {
            double x, y, aim;
            s.wand(k, x, y, aim);
            if (s.side() < 0) {
                CHECK(x < 0.0);
                CHECK(std::cos(aim) > 0.9);
            } else {
                CHECK(x > kAspect);
                CHECK(std::cos(aim) < -0.9);
            }
            CHECK(y > 0.65);
            CHECK(y < 0.95);
            CHECK(std::sin(aim) <= 0.01);  // y down: not aimed downward
        }
        run(s, c, 8.0, 60.0, true);
        CHECK(s.tally().blown >= 8);
        // They came in: most of them inside the frame, on the wand's half, none lost off their own side yet.
        int inside = 0, near = 0;
        for (const Bubble& b : s.bubbles()) {
            inside += b.x > 0 && b.x < kAspect;
            near += s.side() < 0 ? b.x < 0.6 * kAspect : b.x > 0.4 * kAspect;
        }
        CHECK(inside >= int(s.bubbles().size()) * 3 / 4);
        CHECK(near >= int(s.bubbles().size()) / 2);
        CHECK(s.tally().exited <= s.tally().blown / 4);
        checkBounds(s);
    }
    CHECK(left >= 4);
    CHECK(right >= 4);
    // Deterministic at any frame rate without a clock.
    bubbles::Settings st;
    st.seed = 9;
    st.source = Source::Side;
    Sim a(st, kAspect, 0.0), b(st, kAspect, 0.0);
    bubbles::Controls c;
    run(a, c, 12.0, 30.0, false);
    run(b, c, 12.0, 144.0, false);
    CHECK(same(a, b));
}

TEST_CASE("bubbles: Src sides blows in low from both sides every bar") {
    CHECK(parseSource("sides") == Source::Sides);
    CHECK(std::string(sourceName(Source::Sides)) == "sides");
    for (std::uint64_t seed = 1; seed <= 8; ++seed) {
        bubbles::Settings st;
        st.seed = seed;
        st.source = Source::Sides;
        st.maxBubbles = 96;
        Sim s(st, kAspect, 0.0);
        bubbles::Controls c;
        c.pop = 0;
        c.life = 4096;
        c.rise = 0.6;
        c.air = 0.8;
        // Every bar both wands blow: right after each bar's puff starts, new bubbles near both edges.
        int bars = 0, both = 0;
        for (int i = 1; i <= 60 * 16; ++i) {
            const double t = i / 60.0;
            s.step(t, c, clock120(t));
            if (i % 120 != 60) continue;  // half way through each 2 s bar
            ++bars;
            int left = 0, right = 0;
            for (const Bubble& b : s.bubbles()) {
                if (b.age > 1.0) continue;
                left += b.x < 0.4 * kAspect;
                right += b.x > 0.6 * kAspect;
            }
            both += left > 0 && right > 0;
        }
        CHECK(both >= bars - 1);
        CHECK(s.tally().exited <= s.tally().blown / 4);
        double x, y, aim;
        s.sideWand(64, -1, x, y, aim);
        CHECK(x < 0);
        CHECK(std::cos(aim) > 0.9);
        s.sideWand(64, 1, x, y, aim);
        CHECK(x > kAspect);
        CHECK(std::cos(aim) < -0.9);
        checkBounds(s);
    }
}

TEST_CASE("bubbles: hearts are bonded pairs that share a point, stay upright and pop together") {
    bubbles::Settings st;
    st.seed = 4;
    st.hearts = true;
    st.cluster = 1;  // would stick anything that meets: hearts must not
    st.maxBubbles = 40;
    Sim s(st, kAspect, 0.0);
    bubbles::Controls c;
    c.blow = 3;
    c.pop = 0.5;
    c.life = 32;
    std::int64_t maxTilt = 0;
    double worstTilt = 0;
    for (int i = 1; i <= 60 * 60; ++i) {
        const double t = i / 60.0;
        s.step(t, c, clock120(t));
        if (i % 30 != 0) continue;
        for (const Bubble& b : s.bubbles()) {
            if (b.mate == 0) continue;  // its other half drifted out of the frame first
            const Bubble* o = nullptr;
            for (const Bubble& q : s.bubbles())
                if (q.id == b.mate) o = &q;
            if (!o) continue;
            CHECK(o->mate == b.id);
            CHECK(b.r == doctest::Approx(o->r));
            // Only the one wall.
            CHECK(b.bonds() <= 1);
            if (b.pop >= 0 || o->pop >= 0) {
                CHECK(b.pop >= 0);  // popping together
                CHECK(o->pop >= 0);
                continue;
            }
            if (b.grow < 1 || b.age < 1.5) continue;
            double tilt = std::atan2(o->y - b.y, o->x - b.x);
            if (tilt > 0.5 * M_PI) tilt -= M_PI;
            if (tilt < -0.5 * M_PI) tilt += M_PI;
            worstTilt = std::max(worstTilt, std::fabs(tilt));
            ++maxTilt;
            // Both halves point at the same spot, below them.
            double ax, ay, bx, by;
            REQUIRE(s.heartTip(b, ax, ay));
            REQUIRE(s.heartTip(*o, bx, by));
            CHECK(b.x + ax == doctest::Approx(o->x + bx).epsilon(1e-6));
            CHECK(b.y + ay == doctest::Approx(o->y + by).epsilon(1e-6));
            CHECK(ay > 0.8 * Sim::drawnRadius(b));
        }
    }
    MESSAGE("hearts checked " << maxTilt << " times, worst tilt " << worstTilt << " rad");
    CHECK(maxTilt > 50);
    CHECK(worstTilt < 0.45);
    CHECK(s.tally().popped >= 10);
    CHECK(s.tally().popped % 2 == 0);
    CHECK(s.tally().offBeatPops == 0);
    // Pops come in pairs on the same line.
    std::vector<std::int64_t> lines;
    for (const PopEvent& e : s.pops()) lines.push_back(e.line);
    std::sort(lines.begin(), lines.end());
    for (std::size_t i = 0; i < lines.size();) {
        std::size_t j = i;
        while (j < lines.size() && lines[j] == lines[i]) ++j;
        CHECK((j - i) % 2 == 0);
        i = j;
    }

    // A placed heart: popping one half pops both on the same line, the film of both drained.
    bubbles::Settings ps;
    ps.seed = 2;
    Sim p(ps, kAspect, 0.0);
    bubbles::Controls q;
    q.blow = 0;
    q.pop = 0;
    q.life = 4096;
    q.air = 0;
    q.rise = 0;
    p.step(0.0, q, {});
    const std::uint32_t id = p.placeHeart(0.8, 0.5, 0.12);
    REQUIRE(id != 0);
    REQUIRE(p.bubbles().size() == 2);
    double t = 0;
    for (int i = 0; i < 100; ++i) p.step(t += 1.0 / 120.0, q, {});
    p.planPop(id);
    bool bothDoomed = false;
    while (!p.bubbles().empty() && t < 5) {
        p.step(t += 1.0 / 120.0, q, {});
        if (p.bubbles().size() == 2 && p.bubbles()[0].pop < 0)
            bothDoomed = bothDoomed || (p.bubbles()[0].doom > 0.5 && p.bubbles()[1].doom > 0.5);
    }
    CHECK(bothDoomed);
    CHECK(p.tally().popped == 2);
    REQUIRE(p.pops().size() == 2);
    CHECK(p.pops()[0].line == p.pops()[1].line);
}

TEST_CASE("bubbles: Hart and Src side keys") {
    auto compile = [](const std::string& text) {
        auto file = reforce::scene::parseSceneText(text, "test");
        return std::make_shared<reforce::scene::CompiledConfig>(
            reforce::scene::compileConfig(file, reforce::scene::SceneType::Solid));
    };
    reforce::scene::Environment env;
    env.seed = 5;
    SolidRun off(compile("Mesh=\"bubbles\"\n"), env, "b", MeshKind::Bubbles, 0.0, 1.0, 40.0, nullptr);
    CHECK_FALSE(off.bubbleSettings().hearts);
    SolidRun on(compile("Mesh=\"bubbles\"\nSrc=\"side\"\nHart=\"1\"\n"), env, "b", MeshKind::Bubbles, 0.0, 1.0, 40.0,
                nullptr);
    CHECK(on.bubbleSettings().hearts);
    CHECK(on.bubbleSettings().source == Source::Side);
    SolidRun two(compile("Mesh=\"bubbles\"\nSrc=\"sides\"\n"), env, "b", MeshKind::Bubbles, 0.0, 1.0, 40.0, nullptr);
    CHECK(two.bubbleSettings().source == Source::Sides);
}

TEST_CASE("bubbles: Kind key") {
    auto compile = [](const std::string& text) {
        auto file = reforce::scene::parseSceneText(text, "test");
        return std::make_shared<reforce::scene::CompiledConfig>(
            reforce::scene::compileConfig(file, reforce::scene::SceneType::Solid));
    };
    reforce::scene::Environment env;
    env.seed = 5;
    SolidRun soap(compile("Mesh=\"bubbles\"\n"), env, "b", MeshKind::Bubbles, 0.0, 1.0, 40.0, nullptr);
    CHECK(soap.bubbleSettings().kind == Kind::Soap);
    SolidRun ruby(compile("Mesh=\"bubbles\"\nKind=\"ruby\"\nMax=\"1\"\n"), env, "b", MeshKind::Bubbles, 0.0, 1.0, 40.0,
                  nullptr);
    CHECK(ruby.bubbleSettings().kind == Kind::Ruby);
    CHECK(ruby.bubbleSettings().maxBubbles == 1);
    CHECK_FALSE(parseKind("foil").has_value());  // removed (Peter 2026-11-28)
    CHECK_FALSE(parseKind("paper").has_value());
    CHECK_FALSE(parseSource("top").has_value());
}

TEST_CASE("bubbles: the ruby heart: one stone, inside the frame, beating on the beat, flaring on a drop") {
    CHECK(parseKind("ruby") == Kind::Ruby);
    bubbles::Settings st;
    st.seed = 8;
    st.kind = Kind::Ruby;
    st.source = Source::Air;
    st.maxBubbles = 1;
    Sim s(st, kAspect, 0.0);
    bubbles::Controls c;
    c.blow = 1;
    c.size = 190;
    c.air = 0.5;
    double flareMax = 0, flareAt8 = 0;
    double onBeat = 0, offBeat = 0;
    int nOn = 0, nOff = 0;
    for (int i = 1; i <= 60 * 60; ++i) {
        const double t = i / 60.0;
        Clock k = clock120(t);
        k.drop = t > 20.0 && t < 23.0 ? 1.0 : 0.0;
        s.step(t, c, k);
        REQUIRE(s.bubbles().size() <= 1);
        const double f = k.beat - std::floor(k.beat);
        if (f < 0.04) {
            onBeat += s.pulse();
            ++nOn;
        } else if (f > 0.55 && f < 0.95) {
            offBeat += s.pulse();
            ++nOff;
        }
        flareMax = std::max(flareMax, s.flare());
        if (i == 60 * 28) flareAt8 = s.flare();
        if (t > 3.0) {
            REQUIRE(s.bubbles().size() == 1);
            const Bubble& b = s.bubbles()[0];
            const double rd = Sim::drawnRadius(b);
            CHECK(b.x > 0.7 * rd);
            CHECK(b.x < kAspect - 0.7 * rd);
            CHECK(b.y > 0.7 * rd);
            CHECK(b.y < 1.0 - 0.7 * rd);
        }
    }
    CHECK(onBeat / nOn > 0.8);
    CHECK(offBeat / nOff < 0.1);
    CHECK(flareMax > 0.8);
    CHECK(flareAt8 < 0.01);
    CHECK(s.tally().popped == 0);
    CHECK(s.tally().blown == 1);
    CHECK(s.tally().bursts >= 1);
}

TEST_CASE("bubbles: blowHeart (guest hearts) blows one heart in that rises and pops as one on a beat line") {
    bubbles::Settings st;
    st.source = Source::Edge;
    st.hearts = true;
    st.cluster = 0;
    st.maxBubbles = 48;
    Sim s(st, kAspect, 0.0);
    bubbles::Controls c;
    c.blow = 0;
    c.pop = 0;
    c.life = 24;
    c.air = 0.7;
    c.rise = 2.5;
    s.step(0.0, c, clock120(0.0));
    REQUIRE(s.blowHeart(1.6, 1.06, 45.0 / 1080.0, 0.0, -0.25) != 0);
    CHECK(s.bubbles().size() == 2);
    CHECK(s.blowHeart(std::nan(""), 0.5, 0.04, 0, 0) == 0);
    double minY = 2;
    for (int i = 1; i <= 60 * 16; ++i) {
        const double t = i / 60.0;
        s.step(t, c, clock120(t));
        for (const Bubble& b : s.bubbles()) minY = std::min(minY, b.y);
    }
    CHECK(minY < 0.8);  // it came up into the frame
    CHECK(s.tally().popped + s.tally().exited == 2);
    CHECK(s.tally().offBeatPops == 0);
    if (s.tally().popped == 2) CHECK(s.pops()[0].line == s.pops()[1].line);
    // The count bound: refused past Max.
    int ok = 0;
    for (int i = 0; i < 40; ++i) ok += s.blowHeart(0.5 + 0.02 * i, 1.06, 0.03, 0, -0.2) != 0;
    CHECK(ok == 24);  // Max 48: 24 hearts
}

TEST_CASE("bubbles: blowGem (guest gems) rises, turns, and fades out from a beat line after Life, never popping") {
    const bubbles::Preset p = bubbles::guestGems();
    CHECK(p.settings.kind == Kind::Ruby);
    CHECK(p.settings.leaves);
    CHECK(p.settings.maxBubbles == 40);
    Sim s(p.settings, kAspect, 0.0);
    s.step(0.0, p.controls, clock120(0.0));
    const std::uint32_t ruby = s.blowGem(0.8, 0.7, 50.0 / 1080.0, 0.0, -0.1, Cut::Heart, Gem::Ruby, 1.5);
    const std::uint32_t diamond = s.blowGem(1.0, 0.7, 50.0 / 1080.0, 0.0, -0.1, Cut::Heart, Gem::Diamond);
    REQUIRE(ruby != 0);
    REQUIRE(diamond != 0);
    CHECK(s.blowGem(std::nan(""), 0.5, 0.04, 0, 0, Cut::Heart, Gem::Ruby) == 0);
    REQUIRE(s.bubbles().size() == 2);
    // Its own cut and stone (Mix: the setting's), its tag.
    CHECK(s.gemOfStone(s.bubbles()[0]) == Gem::Ruby);
    CHECK(s.gemOfStone(s.bubbles()[1]) == Gem::Diamond);
    CHECK(s.cutOfStone(s.bubbles()[1]) == Cut::Heart);
    CHECK(s.bubbles()[0].tag == 1.5);
    // A soap sim takes none.
    {
        Sim soap(bubbles::guestHearts().settings, kAspect, 0.0);
        CHECK(soap.blowGem(0.8, 0.7, 0.05, 0, 0, Cut::Heart, Gem::Ruby) == 0);
    }
    const double y0 = s.bubbles()[0].y;
    double spin0 = s.bubbles()[0].spin, turned = 0;
    double fadeFrom = -1;  // the beat its fade started on
    bool shownWhole = true, fadedOnce = false;
    for (int i = 1; i <= 60 * 16 && !s.bubbles().empty(); ++i) {
        const double t = i / 60.0;
        s.step(t, p.controls, clock120(t));
        checkBounds(s);
        for (const Bubble& b : s.bubbles()) {
            if (b.id != ruby) continue;
            turned += std::fabs(std::remainder(b.spin - spin0, 2 * 3.141592653589793));
            spin0 = b.spin;
            const double beats = 2.0 * t;
            if (beats < kHeartBeats - 0.01) shownWhole = shownWhole && s.gemShown(b) == 1.0;
            if (b.popLine != 0 && fadeFrom < 0) {
                fadeFrom = double(b.popLine) / 4.0;
                CHECK(b.popLine % 4 == 0);  // on a beat line
            }
            if (b.doom > 0.5) fadedOnce = fadedOnce || s.gemShown(b) < 0.5;
            if (i == 60 * 6) CHECK(b.y < y0 - 0.1);  // it rose
        }
    }
    CHECK(shownWhole);
    CHECK(fadeFrom >= kHeartBeats);
    CHECK(fadeFrom <= kHeartBeats + 1.25);
    CHECK(fadedOnce);
    CHECK(turned > 3.0);  // more than half a turn in its life (~1.1 rad/s)
    CHECK(s.tally().popped == 0);
    CHECK(s.tally().faded + s.tally().exited == 2);
    // The count bound: 40 at most, and those fading out make room.
    Sim m(p.settings, kAspect, 0.0);
    m.step(0.0, p.controls, clock120(0.0));
    int ok = 0;
    for (int i = 0; i < 50; ++i) ok += m.blowGem(0.3 + 0.02 * i, 0.9, 0.04, 0, -0.1, Cut::Heart, Gem::Ruby) != 0;
    CHECK(ok == 40);
    for (int i = 1; i <= int(60 * (kHeartBeats / 2.0 + 1.0)); ++i) m.step(i / 60.0, p.controls, clock120(i / 60.0));
    CHECK(m.blowGem(1.0, 0.9, 0.04, 0, -0.1, Cut::Heart, Gem::Ruby) != 0);
}

TEST_CASE("bubbles: the objects' gems (leaves off) still stay and never fade") {
    bubbles::Settings st;
    st.kind = Kind::Ruby;
    st.source = Source::Air;
    st.maxBubbles = 3;
    st.seed = 5;
    Sim s(st, kAspect, 0.0);
    bubbles::Controls c;
    c.blow = 3;
    c.life = 4;  // (ignored: an object's stone stays)
    for (int i = 1; i <= 60 * 30; ++i) s.step(i / 60.0, c, clock120(i / 60.0));
    CHECK(s.bubbles().size() == 3);
    for (const Bubble& b : s.bubbles()) CHECK(s.gemShown(b) == 1.0);
    CHECK(s.tally().faded == 0);
}

// The reactions matrix (Peter 2026-11-30: the guests' hearts got the objects' drop for free and blew hearts nobody
// sent). Every user of the sim (an object with its defaults, the guests' hearts, the bubble machine on and off) through
// the same music: a build, a drop at its height, and quiet after. Adding a reaction to Reactions, or a new user: give
// it a row here and a decision in each preset (Bubbles.hpp), then update this count.
static_assert(sizeof(bubbles::Reactions) == 4 * sizeof(bool),
              "a new reaction: decide it in bubbles::guestHearts() / guestGems() / bubbleMachine() and in the reactions "
              "matrix");

namespace {
struct MatrixRun {
    Tally tally;
    std::int64_t blownAtDrop = 0;  // blown before the drop's beat line
    std::int64_t blownJustAfter = 0;  // ... and by its next beat (8.6 s)
    double maxTremble = 0;
    bool handHeartLived = true;    // a heart put in by hand just before the drop was still whole after it
};
// 0-3 s quiet, 3-8 s a build rising to 1, a drop at 8.1 s, quiet to 16 s. `hand`: a heart put in at 7.5 s.
MatrixRun runMatrix(const bubbles::Settings& st, const bubbles::Controls& c, bool hand) {
    Sim s(st, kAspect, 0.0);
    MatrixRun m;
    std::uint32_t heart = 0;
    for (int i = 0; i <= 60 * 16; ++i) {
        const double t = i / 60.0;
        Clock k = clock120(t);
        k.build = t >= 3.0 && t < 8.1 ? std::min(1.0, (t - 3.0) / 5.0) : 0.0;
        k.drop = t >= 8.1 && t < 10.0 ? 1.0 : 0.0;
        if (hand && i == 450) heart = s.blowHeart(1.6, 0.6, 0.04, 0.0, -0.02);
        if (t < 8.1) m.blownAtDrop = s.tally().blown;
        s.step(t, c, k);
        if (t < 8.6) m.blownJustAfter = s.tally().blown;
        m.maxTremble = std::max(m.maxTremble, s.tremble());
        if (heart && t >= 8.1 && t < 15.0) {
            int whole = 0;
            for (const Bubble& b : s.bubbles()) whole += (b.id == heart || b.mate == heart) && b.pop < 0;
            if (whole != 2) m.handHeartLived = false;
        }
    }
    m.tally = s.tally();
    checkBounds(s);
    return m;
}
}  // namespace

TEST_CASE("bubbles: the reactions matrix: each user gets the music's reactions it decided on, and nothing else") {
    SUBCASE("an object (the defaults): blows, a build trembles, a drop pops many and bursts in") {
        bubbles::Settings st;
        st.seed = 7;
        bubbles::Controls c;
        c.pop = 0;
        c.life = 4096;
        const MatrixRun m = runMatrix(st, c, false);
        CHECK(m.blownAtDrop > 0);
        CHECK(m.maxTremble > 0.5);
        CHECK(m.tally.bursts == 1);
        CHECK(m.tally.dropPops > 0);
        CHECK(m.tally.blown - m.blownAtDrop >= 16);  // the burst (2 Blow + 4) and the bars after
    }
    SUBCASE("the guests' hearts: only hearts put in, none lost to the drop, trembling on the build") {
        const bubbles::Preset p = bubbles::guestHearts();
        const MatrixRun m = runMatrix(p.settings, p.controls, true);
        CHECK(m.tally.blown == 2);  // the one heart put in by hand: no puff, no burst
        CHECK(m.tally.dropPops == 0);
        CHECK(m.handHeartLived);
        CHECK(m.maxTremble > 0.5);
    }
    SUBCASE("the guests' gems: nothing blown, the drop only a flare, turning quicker on the build") {
        const bubbles::Preset p = bubbles::guestGems();
        const MatrixRun m = runMatrix(p.settings, p.controls, false);
        CHECK(m.tally.blown == 0);
        CHECK(m.tally.dropPops == 0);
        CHECK(m.tally.bursts == 1);  // (the ruby's: a flare)
        CHECK(m.maxTremble > 0.5);
    }
    SUBCASE("the bubble machine on: blows, a drop pops many and bursts in") {
        const bubbles::Preset p = bubbles::bubbleMachine(true);
        const MatrixRun m = runMatrix(p.settings, p.controls, false);
        CHECK(m.blownAtDrop > 0);
        CHECK(m.tally.dropPops > 0);
        CHECK(m.tally.blown - m.blownAtDrop >= 32);  // the burst: 2 x 14 + 4
    }
    SUBCASE("the bubble machine off: nothing blown, through the build and the drop") {
        const bubbles::Preset p = bubbles::bubbleMachine(false);
        const MatrixRun m = runMatrix(p.settings, p.controls, false);
        CHECK(m.tally.blown == 0);
    }
    SUBCASE("a heart put in by hand into an object's sim still goes with the drop (the default)") {
        bubbles::Settings st;
        st.hearts = true;
        bubbles::Controls c;
        c.blow = 0;
        c.pop = 0;
        c.life = 4096;
        const MatrixRun m = runMatrix(st, c, true);
        CHECK(m.tally.blown == 2);  // Blow 0: no burst either way
        CHECK(m.tally.dropPops >= 1);
        CHECK_FALSE(m.handHeartLived);
    }
}

TEST_CASE("bubbles: Blow 0 stops a bar's puff at once (the bubble machine switched off mid-puff)") {
    const bubbles::Preset on = bubbles::bubbleMachine(true), off = bubbles::bubbleMachine(false);
    Sim s(on.settings, kAspect, 0.0);
    // On through the bar line at beat 8 (t = 4.0) and one 16th after it, then off.
    for (int i = 0; i <= 60 * 4 + 10; ++i) {
        const double t = i / 60.0;
        s.step(t, on.controls, clock120(t));
    }
    const auto blown = s.tally().blown;
    REQUIRE(blown > 0);
    for (int i = 60 * 4 + 11; i <= 60 * 6; ++i) {
        const double t = i / 60.0;
        s.step(t, off.controls, clock120(t));
    }
    CHECK(s.tally().blown == blown);
}

TEST_CASE("bubbles: each reaction switched off on its own") {
    bubbles::Settings st;
    st.seed = 9;
    bubbles::Controls c;
    c.pop = 0;
    c.life = 4096;
    SUBCASE("build") {
        st.reacts.build = false;
        CHECK(runMatrix(st, c, false).maxTremble == 0.0);
    }
    SUBCASE("dropPops") {
        st.reacts.dropPops = false;
        const MatrixRun m = runMatrix(st, c, false);
        CHECK(m.tally.bursts == 1);
        CHECK(m.tally.dropPops == 0);
    }
    SUBCASE("dropBurst") {
        const MatrixRun with = runMatrix(st, c, false);
        st.reacts.dropBurst = false;
        const MatrixRun m = runMatrix(st, c, false);
        CHECK(m.tally.dropPops > 0);
        CHECK(m.blownAtDrop == with.blownAtDrop);
        // The same run but the burst (2 Blow + 4 = 16, on the drop's beat line; Max may cut it a little).
        CHECK(with.blownJustAfter - m.blownJustAfter >= 10);
    }
    SUBCASE("breakdown") {
        st.reacts.breakdown = false;
        Sim s(st, kAspect, 0.0);
        Clock k = clock120(1.0);
        k.build = 0.2;  // early in a breakdown: calm would be .8
        s.step(1.0, c, k);
        CHECK(s.calm() == 0.0);
    }
}

TEST_CASE("bubbles: popNow pops at once (the bubble machine's touched bubbles), counted apart from off-beat pops") {
    reforce::engine::bubbles::Settings s;
    s.seed = 3;
    reforce::engine::bubbles::Sim sim(s, 16.0 / 9.0, 0.0);
    reforce::engine::bubbles::Controls c;
    c.blow = 0;
    reforce::engine::bubbles::Clock k;
    k.on = true;
    sim.step(0.1, c, k);
    const std::uint32_t id = sim.place(0.8, 0.5, 0.05);
    REQUIRE(id != 0);
    k.beat = 0.37;
    sim.step(0.2, c, k);
    sim.popNow(id);
    bool popped = false;
    for (const auto& b : sim.bubbles())
        if (b.id == id) popped = b.pop >= 0;
    CHECK(popped);
    CHECK(sim.tally().touchPops == 1);
    CHECK(sim.tally().offBeatPops == 0);
    sim.popNow(id);  // already popping: nothing more
    CHECK(sim.tally().touchPops == 1);
}
