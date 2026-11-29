// The disco floor's vibes (engine/FloorVibes): how long one holds, that it changes on phrase lines, never twice the
// same in a row, and what breakdowns and drops do. docs/dancers-design.md "Floor vibes".
#include <doctest/doctest.h>

#include <cmath>
#include <set>
#include <vector>

#include "engine/FloorVibes.hpp"

using namespace reforce::engine;

namespace {
struct Change {
    double bar;
    FloorVibe vibe;
};
// Runs the scheduler at 60 steps a second, 120 BPM (a bar every 2 s), from bar `from` for `bars` bars. `build` and
// `drop` give the drop detector's outputs at a bar.
template <class Build, class Drop>
std::vector<Change> run(FloorVibeScheduler& s, double from, double bars, Build build, Drop drop) {
    std::vector<Change> out;
    const double step = 1.0 / 30.0;  // beats per step at 120 BPM, 60 fps
    FloorVibe last{};
    bool first = true;
    for (double beat = from * 4; beat < (from + bars) * 4; beat += step) {
        const double bar = beat / 4;
        const FloorVibeView& v = s.step(beat, bar, build(bar), drop(bar));
        if (first || v.vibe != last) out.push_back({bar, v.vibe});
        first = false;
        last = v.vibe;
    }
    return out;
}
auto none = [](double) { return 0.0; };
}  // namespace

TEST_CASE("floor vibes: names round-trip, lists parse") {
    std::set<std::string> names;
    for (int i = 0; i < kFloorVibeCount; ++i) {
        const auto v = FloorVibe(i);
        CHECK(parseFloorVibe(floorVibeName(v)) == v);
        CHECK(parseFloorVibe(floorVibeLabel(v)) == v);  // case is ignored
        names.insert(floorVibeName(v));
    }
    CHECK(names.size() == std::size_t(kFloorVibeCount));
    CHECK(kFloorVibeCount >= 6);
    CHECK(parseFloorVibeList("all") == kAllFloorVibes);
    CHECK(parseFloorVibeList(" Wash, chase ") == ((1u << int(FloorVibe::Wash)) | (1u << int(FloorVibe::Chase))));
    CHECK_FALSE(parseFloorVibeList("wash,disco").has_value());
    CHECK_FALSE(parseFloorVibeList("").has_value());
    CHECK(floorVibeListText(kAllFloorVibes) == "all");
    CHECK(floorVibeListText(*parseFloorVibeList("wash,chase")) == "chase,wash");
}

TEST_CASE("floor vibes: by default a vibe holds 8 bars and changes on every 8-bar line, never the same twice") {
    FloorVibeScheduler s(7);
    CHECK(s.holdBars() == kDefaultFloorHold);
    CHECK(kDefaultFloorHold == 8);
    CHECK(s.gridBars() == 8);
    CHECK_FALSE(s.musicEvents());  // breakdowns and drops leave the floor alone by default (Peter 2026-11-28)
    const auto ch = run(s, 0.0, 8 * 20, none, none);
    REQUIRE(ch.size() == 20);
    CHECK(ch[0].bar == doctest::Approx(0.0));
    for (std::size_t i = 1; i < ch.size(); ++i) {
        // On an 8-bar line (just after it: the step that crosses it), 8 bars after the last change.
        const double line = std::round(ch[i].bar / 8) * 8;
        CHECK(std::abs(ch[i].bar - line) < 0.05);
        CHECK(ch[i].bar - ch[i - 1].bar == doctest::Approx(8.0).epsilon(0.01));
        CHECK(ch[i].vibe != ch[i - 1].vibe);
        CHECK(ch[i].vibe != FloorVibe::Chill);  // Chill is not in the rotation (by hand or breakdowns only)
    }
    CHECK(ch[0].vibe != FloorVibe::Chill);
    // Every vibe in the rotation (all but Chill) comes up within two rounds of the bag (8 vibes, 20 changes).
    std::set<FloorVibe> seen;
    for (const Change& c : ch) seen.insert(c.vibe);
    CHECK(seen.size() == std::size_t(kFloorVibeCount - 1));
}

TEST_CASE("floor vibes: a 16-bar hold changes on every phrase line") {
    FloorVibeScheduler s(7);
    s.setHoldBars(16);
    CHECK(s.gridBars() == 16);
    const auto ch = run(s, 0.0, 16 * 20, none, none);
    REQUIRE(ch.size() == 20);
    for (std::size_t i = 1; i < ch.size(); ++i) {
        const double line = std::round(ch[i].bar / 16) * 16;
        CHECK(std::abs(ch[i].bar - line) < 0.05);
        CHECK(ch[i].bar - ch[i - 1].bar == doctest::Approx(16.0).epsilon(0.01));
        CHECK(ch[i].vibe != ch[i - 1].vibe);
    }
}

TEST_CASE("floor vibes: a 32-bar hold changes on every other phrase line") {
    FloorVibeScheduler s(7);
    s.setHoldBars(32);
    const auto ch = run(s, 0.0, 16 * 20, none, none);
    REQUIRE(ch.size() == 10);
    for (std::size_t i = 1; i < ch.size(); ++i) {
        CHECK(ch[i].bar - ch[i - 1].bar == doctest::Approx(32.0).epsilon(0.01));
        CHECK(ch[i].vibe != ch[i - 1].vibe);
    }
}

TEST_CASE("floor vibes: started mid-phrase, the first vibe waits for the phrase line after its hold") {
    FloorVibeScheduler s(3);
    s.setHoldBars(16);
    const auto ch = run(s, 5.0, 60, none, none);
    REQUIRE(ch.size() >= 3);
    CHECK(ch[1].bar == doctest::Approx(32.0).epsilon(0.002));  // 5 + 16 = 21 -> the line at 32
    CHECK(ch[2].bar == doctest::Approx(48.0).epsilon(0.002));
    FloorVibeScheduler d(3);  // the default 8: 5 + 8 = 13 -> the line at 16, then every 8
    const auto cd = run(d, 5.0, 30, none, none);
    REQUIRE(cd.size() >= 3);
    CHECK(cd[1].bar == doctest::Approx(16.0).epsilon(0.002));
    CHECK(cd[2].bar == doctest::Approx(24.0).epsilon(0.002));
}

TEST_CASE("floor vibes: hold lengths and their grid") {
    FloorVibeScheduler s(1);
    s.setHoldBars(64);
    CHECK(s.gridBars() == 16);
    auto ch = run(s, 0.0, 200, none, none);
    REQUIRE(ch.size() >= 3);
    CHECK(ch[1].bar == doctest::Approx(64.0).epsilon(0.002));
    CHECK(ch[2].bar == doctest::Approx(128.0).epsilon(0.002));

    FloorVibeScheduler t(1);
    t.setHoldBars(24);  // rounded up to the next phrase line: 32
    ch = run(t, 0.0, 100, none, none);
    REQUIRE(ch.size() >= 2);
    CHECK(ch[1].bar == doctest::Approx(32.0).epsilon(0.002));

    FloorVibeScheduler u(1);
    u.setHoldBars(4);  // short holds change on their own grid
    CHECK(u.gridBars() == 4);
    ch = run(u, 0.0, 40, none, none);
    REQUIRE(ch.size() >= 9);
    for (std::size_t i = 1; i < ch.size(); ++i) CHECK(ch[i].bar - ch[i - 1].bar == doctest::Approx(4.0).epsilon(0.01));
    u.setHoldBars(1000);
    CHECK(u.holdBars() == 128);
}

TEST_CASE("floor vibes: only the allowed ones; one allowed never changes; two alternate") {
    FloorVibeScheduler s(5);
    s.setAllowed(*parseFloorVibeList("wash,beams"));
    auto ch = run(s, 0.0, 400, none, none);
    REQUIRE(ch.size() > 5);
    for (std::size_t i = 0; i < ch.size(); ++i) {
        CHECK((ch[i].vibe == FloorVibe::Wash || ch[i].vibe == FloorVibe::Beams));
        if (i) CHECK(ch[i].vibe != ch[i - 1].vibe);
    }
    FloorVibeScheduler one(5);
    one.setAllowed(*parseFloorVibeList("twinkle"));
    ch = run(one, 0.0, 400, none, none);
    REQUIRE(ch.size() == 1);
    CHECK(ch[0].vibe == FloorVibe::Twinkle);
}

TEST_CASE("floor vibes: a breakdown goes Chill on the next bar line, the drop cuts to a new vibe") {
    FloorVibeScheduler s(9);
    s.setHoldBars(32);
    s.setMusicEvents(true);
    // Breakdown from bar 40 (build rising over 8 bars), the drop at bar 48.
    auto build = [](double bar) { return bar >= 40 && bar < 48 ? (bar - 40) / 8 : 0.0; };
    auto drop = [](double bar) { return bar >= 48 ? std::exp(-(bar - 48) * 2) : 0.0; };
    const auto ch = run(s, 0.0, 120, build, drop);
    // 0: first vibe; 32: the phrase line; ~41: Chill (build passes 0.1 at bar 40.8, the next bar line is 41); 48: drop.
    REQUIRE(ch.size() >= 5);
    CHECK(ch[1].bar == doctest::Approx(32.0).epsilon(0.002));
    CHECK(ch[2].vibe == FloorVibe::Chill);
    CHECK(ch[2].bar == doctest::Approx(41.0).epsilon(0.002));
    CHECK(ch[3].vibe != FloorVibe::Chill);
    CHECK(ch[3].vibe != ch[1].vibe);  // not straight back to the vibe the breakdown interrupted
    CHECK(ch[3].bar == doctest::Approx(48.0).epsilon(0.002));
    // The drop's vibe then holds its 32 bars and changes on the phrase line after (48 + 32 = 80).
    CHECK(ch[4].bar == doctest::Approx(80.0).epsilon(0.002));
}

TEST_CASE("floor vibes: a breakdown without a drop: Chill until the next phrase line after it ends") {
    FloorVibeScheduler s(2);
    s.setHoldBars(32);
    s.setMusicEvents(true);
    auto build = [](double bar) { return bar >= 20 && bar < 36 ? 0.5 : 0.0; };
    const auto ch = run(s, 0.0, 60, build, none);
    REQUIRE(ch.size() >= 3);
    CHECK(ch[1].vibe == FloorVibe::Chill);
    CHECK(ch[1].bar == doctest::Approx(20.0).epsilon(0.002));
    // Still Chill on the line at 32 (the breakdown goes on), changed at 48.
    CHECK(ch[2].vibe != FloorVibe::Chill);
    CHECK(ch[2].bar == doctest::Approx(48.0).epsilon(0.002));
}

TEST_CASE("floor vibes: a drop out of nowhere changes only a vibe that has held 8 bars; events can be turned off") {
    FloorVibeScheduler s(4);
    s.setHoldBars(32);
    s.setMusicEvents(true);
    auto drop = [](double bar) { return (bar >= 4 && bar < 5) || (bar >= 20 && bar < 21) ? 1.0 : 0.0; };
    auto ch = run(s, 0.0, 30, none, drop);
    REQUIRE(ch.size() == 2);  // the drop at bar 4 is too soon; the one at 20 changes it
    CHECK(ch[1].bar == doctest::Approx(20.0).epsilon(0.002));

    FloorVibeScheduler quiet(4);  // (music events off, the default)
    quiet.setHoldBars(32);
    auto build = [](double bar) { return bar >= 10 && bar < 20 ? 0.8 : 0.0; };
    ch = run(quiet, 0.0, 30, build, drop);
    CHECK(ch.size() == 1);
}

TEST_CASE("floor vibes: forced, the fade, and the same seed the same order") {
    FloorVibeScheduler s(6);
    s.step(0, 0, 0, 0);
    s.force(s.view().vibe == FloorVibe::Beams ? FloorVibe::Wash : FloorVibe::Beams);
    const FloorVibe want = *s.forced();
    const FloorVibeView& v = s.step(0.5, 0.125, 0, 0);
    CHECK(v.vibe == want);
    CHECK(v.fade == doctest::Approx(0.0));
    CHECK(s.step(1.0, 0.25, 0, 0).fade == doctest::Approx(0.5));  // a one-beat fade when forced
    // Forced, it stays past every hold.
    auto ch = run(s, 1.0, 100, none, none);
    CHECK(ch.size() == 1);
    s.force(std::nullopt);
    ch = run(s, 101.0, 40, none, none);  // (the 8-bar hold: changes at 104, 112, ...)
    CHECK(ch.size() >= 2);

    FloorVibeScheduler a(11), b(11);
    const auto ca = run(a, 0.0, 300, none, none), cb = run(b, 0.0, 300, none, none);
    REQUIRE(ca.size() == cb.size());
    for (std::size_t i = 0; i < ca.size(); ++i) CHECK(ca[i].vibe == cb[i].vibe);
    // A phrase change fades over two beats.
    FloorVibeScheduler f(1);
    f.setHoldBars(32);
    f.step(0, 0, 0, 0);
    for (int k = 0; k <= 1281; ++k) f.step(k * 0.1, k * 0.1 / 4, 0, 0);  // to beat 128.1 (bar 32 is beat 128)
    CHECK(f.view().fade < 0.1f);
    f.step(129.0, 129.0 / 4, 0, 0);
    CHECK(f.view().fade == doctest::Approx(0.5).epsilon(0.05));
}

TEST_CASE("floor vibes: Chill stays out of the rotation unless it is all there is; held by hand it stays") {
    FloorVibeScheduler s(5);
    s.setAllowed(*parseFloorVibeList("chill,wash"));
    auto ch = run(s, 0.0, 100, none, none);
    REQUIRE(ch.size() == 1);  // only Wash is in the rotation: it never changes
    CHECK(ch[0].vibe == FloorVibe::Wash);
    FloorVibeScheduler only(5);
    only.setAllowed(*parseFloorVibeList("chill"));
    ch = run(only, 0.0, 40, none, none);
    REQUIRE(ch.size() == 1);
    CHECK(ch[0].vibe == FloorVibe::Chill);
    FloorVibeScheduler hand(5);
    hand.force(FloorVibe::Chill);
    ch = run(hand, 0.0, 40, none, none);
    REQUIRE(ch.size() == 1);
    CHECK(ch[0].vibe == FloorVibe::Chill);
}

TEST_CASE("floor vibes: music events off ignore breakdowns and drops") {
    FloorVibeScheduler q(5);
    q.setHoldBars(16);
    auto build = [](double bar) { return bar >= 20 && bar < 40 ? 0.8 : 0.0; };
    auto drop = [](double bar) { return bar >= 40 && bar < 41 ? 1.0 : 0.0; };
    const auto ch = run(q, 0.0, 64, build, drop);
    REQUIRE(ch.size() == 4);  // 0, 16, 32, 48: the breakdown and the drop change nothing
    CHECK(ch[3].bar == doctest::Approx(48.0).epsilon(0.002));
}
