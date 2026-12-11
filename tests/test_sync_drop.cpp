// Drop detector (PLAN 5O.5): breakdowns, build, drops from the low end on the beat clock.
#include <doctest/doctest.h>

#include <cmath>
#include <vector>

#include "expr/Rng.hpp"
#include "sync/DropDetector.hpp"

using namespace reforce::sync;

namespace {

BeatClockState clockAt(double beat) {
    BeatClockState s;
    s.source = BeatSource::Link;
    s.confident = true;
    s.bpm = 128;
    s.beat = beat;
    s.bars = true;
    return s;
}

// Low end per step: a kick on every beat at `level`, plus noise.
double bassAt(double beat, double level, reforce::expr::Pcg32& rng) {
    const double kick = std::exp(-6.0 * (beat - std::floor(beat)));
    return level * (0.6 + 0.4 * kick) + 0.03 * rng.uniform01();
}

}  // namespace

TEST_CASE("drop: steady music never drops; a breakdown builds, and the bass coming back drops at once") {
    DropDetector d;
    reforce::expr::Pcg32 rng(3);
    const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
    double beat = 0;
    auto run = [&](double beats, double level) {
        int fired = 0;
        const double end = beat + beats;
        for (; beat < end; beat += perStep) {
            d.update(dt, clockAt(beat), bassAt(beat, level, rng));
            fired += d.dropped() ? 1 : 0;
        }
        return fired;
    };
    CHECK(run(64, 1.0) == 0);
    CHECK_FALSE(d.state().breakdown);
    CHECK(d.state().usual == doctest::Approx(0.67).epsilon(0.1));
    // A two-beat dip is not a breakdown.
    CHECK(run(2, 0.1) == 0);
    CHECK(run(16, 1.0) == 0);
    CHECK_FALSE(d.state().breakdown);
    // A breakdown: 16 quiet beats; the build rises.
    CHECK(run(8, 0.1) == 0);
    CHECK(d.state().breakdown);
    const double b1 = d.state().build;
    CHECK(run(8, 0.1) == 0);
    CHECK(d.state().build > b1);
    CHECK(d.state().build < 1.0);
    // The drop: within a beat of the bass coming back on a bar line (Link).
    const double dropAt = 4.0 * std::ceil(beat / 4.0);
    run(dropAt - beat, 0.1);
    int fired = 0;
    double firedAt = -1;
    for (; beat < dropAt + 1; beat += perStep) {
        d.update(dt, clockAt(beat), bassAt(beat, 1.0, rng));
        if (d.dropped()) {
            ++fired;
            firedAt = beat;
        }
    }
    CHECK(fired == 1);
    CHECK(firedAt - dropAt < 1.0);  // the half-beat average needs most of a beat to rise
    CHECK(d.state().drops == 1);
    CHECK(d.state().drop > 0.5);
    CHECK_FALSE(d.state().breakdown);
    // The pulse dies away over about a bar.
    run(8, 1.0);
    CHECK(d.state().drop < 0.2);
    // Silence (the end of the track) breaks down but never drops by itself.
    CHECK(run(32, 0.0) == 0);
    CHECK(d.state().breakdown);
}

TEST_CASE("drop: works without a beat clock (120 BPM)") {
    DropDetector d;
    reforce::expr::Pcg32 rng(4);
    BeatClockState none;
    const double dt = 1.0 / 60.0;
    int fired = 0;
    double t = 0;
    auto run = [&](double seconds, double level) {
        for (const double end = t + seconds; t < end; t += dt) {
            d.update(dt, none, bassAt(t * 2.0, level, rng));
            fired += d.dropped() ? 1 : 0;
        }
    };
    run(30, 1.0);
    run(8, 0.05);
    CHECK(d.state().breakdown);
    run(2, 1.0);
    CHECK(fired == 1);
}

TEST_CASE("drop: with bar lines, bass back mid-bar waits for the next downbeat; without, it fires at once") {
    for (const double gate : {0.5, 0.0}) {
        DropConfig cfg;
        cfg.barGate = gate;
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(5);
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        double beat = 0, firedAt = -1;
        auto run = [&](double until, double level) {
            for (; beat < until; beat += perStep) {
                d.update(dt, clockAt(beat), bassAt(beat, level, rng));
                if (d.dropped()) firedAt = beat;
            }
        };
        run(64, 1.0);
        run(64 + 16, 0.1);
        REQUIRE(d.state().breakdown);
        run(64 + 16 + 4 + 2, 0.1);  // the bass comes back on beat 3 of a bar
        run(64 + 16 + 4 + 8, 1.0);
        REQUIRE(firedAt >= 0);
        if (gate > 0) {
            CHECK(firedAt >= 88.0);  // the next downbeat
            CHECK(firedAt < 88.0 + gate);
        } else {
            CHECK(firedAt < 87.0);
        }
    }
}

namespace {
// Runs `beats` beats of `level(beat)` (a function of the beat) through d; returns the beats where drops fired.
template <class F>
std::vector<double> runFn(DropDetector& d, double& beat, double beats, F level) {
    std::vector<double> fired;
    const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
    for (const double end = beat + beats; beat < end; beat += perStep) {
        d.update(dt, clockAt(beat), level(beat));
        if (d.dropped()) fired.push_back(beat);
    }
    return fired;
}
double kickOnTheOne(double beat) {  // a 2-step garage breakdown: only beat 1 of the bar keeps a kick
    const double b = beat - 4.0 * std::floor(beat / 4.0);
    return b < 1.0 ? 0.65 * std::exp(-6.0 * b) + 0.2 : 0.2;
}
}  // namespace

TEST_CASE("drop: a breakdown that keeps a kick on the one still counts, and that kick is not the drop") {
    DropDetector d;
    double beat = 0;
    CHECK(runFn(d, beat, 64, [](double) { return 1.0; }).empty());
    CHECK(runFn(d, beat, 32, kickOnTheOne).empty());  // no drop on any of those kicks
    CHECK(d.state().breakdown);
    const auto fired = runFn(d, beat, 4, [](double) { return 1.0; });
    REQUIRE(fired.size() == 1);
    CHECK(fired[0] - 96.0 < 1.0);
}

TEST_CASE("drop: a dip shorter than minBreakdownBeats ends quietly, and the detector is not stuck") {
    DropConfig cfg;
    cfg.minBreakdownBeats = 12;  // well past the dip (a breakdown's start is dated back to its first quiet beats)
    cfg.stepFrom = 0;            // the full groove back after the dip is a step up, which the step rule takes as a drop
    DropDetector d(cfg);
    double beat = 0;
    runFn(d, beat, 64, [](double) { return 1.0; });
    runFn(d, beat, 5, [](double) { return 0.1; });
    CHECK(d.state().breakdown);
    CHECK(runFn(d, beat, 16, [](double) { return 1.0; }).empty());  // back before 8 beats: no drop
    CHECK_FALSE(d.state().breakdown);
    // A real breakdown later still drops.
    runFn(d, beat, 16, [](double) { return 0.1; });
    CHECK(d.state().breakdown);
    CHECK(runFn(d, beat, 4, [](double) { return 1.0; }).size() == 1);
}

TEST_CASE("drop: defaults: bass back on beat 3 (a pickup) drops on the next downbeat") {
    DropDetector d;
    double beat = 0;
    runFn(d, beat, 64, [](double) { return 1.0; });
    runFn(d, beat, 32 + 2, [](double) { return 0.1; });  // the breakdown, to beat 98 (beat 3 of the bar from 96)
    REQUIRE(d.state().breakdown);
    const auto fired = runFn(d, beat, 8, [](double) { return 1.0; });
    REQUIRE(fired.size() == 1);
    CHECK(fired[0] >= 100.0);  // not on the pickup: on the downbeat at 100
    CHECK(fired[0] < 100.75);
}

TEST_CASE("drop: a lighter section after a breakdown ends it (endLevel)") {
    DropDetector d;
    double beat = 0;
    runFn(d, beat, 64, [](double) { return 1.0; });
    runFn(d, beat, 12, [](double) { return 0.3; });
    REQUIRE(d.state().breakdown);
    // 0.73: above the end level, below the drop level from a .3 breakdown (usual settles at about .94, as the
    // breakdown's first quiet beats still count toward it: end level .70, drop level .3 + .7 x .64 = .75).
    CHECK(runFn(d, beat, 24, [](double) { return 0.73; }).empty());
    CHECK_FALSE(d.state().breakdown);
    DropConfig off;
    off.endLevel = 0;  // without it, the same music keeps the breakdown going
    DropDetector d2(off);
    beat = 0;
    runFn(d2, beat, 64, [](double) { return 1.0; });
    runFn(d2, beat, 12, [](double) { return 0.3; });
    runFn(d2, beat, 24, [](double) { return 0.73; });
    CHECK(d2.state().breakdown);
}

TEST_CASE("drop: a shallow 2-bar dip inside a full section is a break, not a drop (minMissing)") {
    auto run = [](DropConfig cfg) {
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(7);
        double beat = 0;
        std::vector<double> fired;
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        auto go = [&](double until, double level) {
            for (; beat < until; beat += perStep) {
                d.update(dt, clockAt(beat), bassAt(beat, level, rng));
                if (d.dropped()) fired.push_back(beat);
            }
        };
        go(64, 1.0);
        go(72, 0.38);  // 2 bars at under half: a breakdown by level, with ~5 beats' worth of energy missing
        go(96, 1.0);
        return fired;
    };
    DropConfig on;
    on.stepFrom = 0;    // this dip is a step up to full, which the step rule takes as a drop: off to test minMissing
    on.minMissing = 7;  // well above this dip's ~5 beats' worth (the default, 4, sits between Peter's cases)
    CHECK(run(on).empty());
    DropConfig off;
    off.stepFrom = 0;
    off.minMissing = 0;
    CHECK(run(off).size() == 1);
}

TEST_CASE("drop: hits newly happening in many bands on a phrase line drop on a bassline that came in first") {
    // The low end steady throughout; 8 bands: hits on every 16th in bands 2..7, then 4 bars without them (the bassline
    // alone), then back on the phrase line at beat 128.
    auto run = [](DropConfig cfg, bool withBands, double origin) {
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(9);
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        double beat = 0;
        std::vector<double> fired;
        float bands[8] = {};
        auto go = [&](double until, bool hits) {
            for (; beat < until; beat += perStep) {
                const double sixteenth = 4.0 * beat - std::floor(4.0 * beat);
                for (int j = 0; j < 8; ++j)
                    bands[j] = float(j >= 2 && hits ? 0.2 * std::exp(-12.0 * sixteenth) + 0.01 : 0.01);
                DropInput in;
                in.low = bassAt(beat, 1.0, rng);
                if (withBands) {
                    in.bands = bands;
                    in.nbands = 8;
                }
                in.phraseOrigin = origin;
                d.update(dt, clockAt(beat), in);
                if (d.dropped()) fired.push_back(beat);
            }
        };
        go(112, true);
        go(128, false);
        go(136, true);
        return fired;
    };
    const auto on = run(DropConfig{}, true, 0.0);
    REQUIRE(on.size() == 1);
    CHECK(on[0] >= 128.0);
    CHECK(on[0] < 128.75);
    CHECK(run(DropConfig{}, false, 0.0).empty());  // no band levels: no new hits (the low end never dipped)
    CHECK(run(DropConfig{}, true, 8.0).empty());   // beat 128 is not an 8-bar line of a phrase from beat 8
    DropConfig off;
    off.hitsBands = 0;
    CHECK(run(off, true, 0.0).empty());
}

TEST_CASE("drop: with phrase lines, drops land on 4-bar lines (an unmistakable one off them may drop, or move the phrase)") {
    // 64 full beats, a breakdown at `depth` until `back`, full again; and optionally a second breakdown and drop later.
    auto run = [](double origin, double back, double depth, double second = -1, double offGrid = 0,
                  double offLine = 0) {
        DropConfig cfg;
        cfg.offGridMargin = offGrid;
        cfg.offLineMissing = offLine;
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(13);
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        double beat = 0;
        std::vector<double> fired;
        auto go = [&](double until, double level) {
            for (; beat < until; beat += perStep) {
                DropInput in;
                in.low = bassAt(beat, level, rng);
                in.phraseOrigin = origin;
                d.update(dt, clockAt(beat), in);
                if (d.dropped()) fired.push_back(beat);
            }
        };
        go(64, 1.0);
        go(back - 12, 0.7);  // lighter: little energy missing before the breakdown proper
        go(back, depth);
        go(second > 0 ? second - 12 : back + 24, 1.0);
        if (second > 0) {
            go(second, 0.15);
            go(second + 12, 1.0);
        }
        return fired;
    };
    // A phrase from beat 4: the bass back at 84 (bar 21) is on a 4-bar line of it.
    auto f = run(4.0, 84, 0.15);
    REQUIRE(f.size() == 1);
    CHECK(f[0] - 84.0 < 0.75);
    // A phrase from beat 0: bar 21 is mid-phrase. A shallow breakdown there is not a drop...
    CHECK(run(0.0, 84, 0.45).empty());
    // ... a pickup on beat 3 before the 4-bar line at 96 drops on the line ...
    f = run(0.0, 94, 0.15);
    REQUIRE(f.size() == 1);
    CHECK(f[0] >= 96.0);
    CHECK(f[0] < 96.75);
    // ... an unmistakable one off the grid is not a drop either by default (nothing moves the phrase on its own) ...
    CHECK(run(0.0, 84, 0.05).empty());
    // ... unless off-line drops are on (the default, offLineMissing 6): then it drops there and the lines stay put ...
    f = run(0.0, 84, 0.05, -1, 0, 6);
    REQUIRE(f.size() == 1);
    CHECK(f[0] - 84.0 < 0.75);
    // ... while a shallow one off the lines still is not a drop ...
    CHECK(run(0.0, 84, 0.45, -1, 0, 6).empty());
    // ... but with offGridMargin it fires and moves the detector's phrase lines: the next drop, 8 bars on (bar 29:
    // off the old grid, on the new one), is on a line.
    f = run(0.0, 84, 0.05, 116, 1.6);
    REQUIRE(f.size() == 2);
    CHECK(f[0] - 84.0 < 0.75);
    CHECK(f[1] >= 116.0);
    CHECK(f[1] < 116.75);
}

TEST_CASE("drop: a lighter stretch inside a long breakdown does not block the drop after it (Chris Lake's intro)") {
    DropDetector d;
    reforce::expr::Pcg32 rng(11);
    const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
    double beat = 0;
    std::vector<double> fired;
    auto go = [&](double until, double level) {
        for (; beat < until; beat += perStep) {
            d.update(dt, clockAt(beat), bassAt(beat, level, rng));
            if (d.dropped()) fired.push_back(beat);
        }
    };
    go(64, 1.0);
    go(72, 0.2);   // quiet: a breakdown starts
    go(104, 0.62); // a lighter stretch with its kicks: above the breakdown line, below the end line
    go(136, 0.1);  // quiet again
    REQUIRE(d.state().breakdown);
    go(144, 1.0);  // the drop on the downbeat at 136
    REQUIRE(fired.size() == 1);
    CHECK(fired[0] >= 136.0);
    CHECK(fired[0] < 137.0);
}

TEST_CASE("drop: the song's own grid decides the 4-bar lines when known, not the phrase") {
    auto run = [](double phraseOrigin, double gridOrigin) {
        DropConfig cfg;
        cfg.offLineMissing = 0;  // only the lines (a deep breakdown's return may drop off them: tested below)
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(17);
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        double beat = 0, firedAt = -1;
        auto go = [&](double until, double level) {
            for (; beat < until; beat += perStep) {
                DropInput in;
                in.low = bassAt(beat, level, rng);
                in.phraseOrigin = phraseOrigin;
                in.gridOrigin = gridOrigin;
                d.update(dt, clockAt(beat), in);
                if (d.dropped()) firedAt = beat;
            }
        };
        go(64, 1.0);
        go(84, 0.1);  // the bass back at beat 84 (bar 21)
        go(100, 1.0);
        return firedAt;
    };
    // The phrase (a deck start from a hot cue 1 bar off the song's lines) says bar 21 is mid-phrase; the song's grid
    // (lines every 4 bars from beat 4) says it is a 4-bar line: the drop fires.
    const double t = run(0.0, 4.0);
    CHECK(t >= 84.0);
    CHECK(t < 84.75);
    // And the other way round: the phrase would allow it, the grid does not.
    CHECK(run(4.0, 0.0) < 0);
}

TEST_CASE("drop: with the song's phrase starts (startsOnly), drops land only on the last start, odd bar or not") {
    // A breakdown, the bass back at `back`; with startsOnly the song's last phrase start at `start` (gridOrigin), else
    // the 4-bar lines from hot cue 1.
    auto run = [](double start, double back, bool startsOnly, double offLine) {
        DropConfig cfg;
        cfg.stepFrom = 0;
        cfg.offLineMissing = offLine;
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(19);
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        double beat = 0, firedAt = -1;
        auto go = [&](double until, double level) {
            for (; beat < until; beat += perStep) {
                DropInput in;
                in.low = bassAt(beat, level, rng);
                in.gridOrigin = startsOnly && beat >= start ? start : 0.0;  // else hot cue 1's 4-bar lines
                in.startsOnly = startsOnly;
                d.update(dt, clockAt(beat), in);
                if (d.dropped() && firedAt < 0) firedAt = beat;
            }
        };
        go(64, 1.0);
        go(back - 12, 0.7);  // lighter: little energy missing before the breakdown proper
        go(back, 0.1);
        go(back + 24, 1.0);
        return firedAt;
    };
    // A phrase starts on bar 21 (beat 84, off the 4-bar lines): the return there drops with startsOnly ...
    double t = run(84, 84, true, 0);
    CHECK(t >= 84.0);
    CHECK(t < 84.75);
    // ... and not on the 4-bar lines alone (bar 21 is off them; off-line drops off) ...
    CHECK(run(84, 84, false, 0) < 0);
    // The bass back on a 4-bar line (beat 96) that is not a phrase start: no drop with startsOnly, not even with
    // off-line drops on (the default) ...
    CHECK(run(84, 96, true, 6) < 0);
    // ... while without it the line drops.
    t = run(84, 96, false, 6);
    CHECK(t >= 96.0);
    CHECK(t < 96.75);
}

TEST_CASE("drop: a Chorus start drops on a return short of full from a quieter stretch (chorus)") {
    // Full, then 2 bars at `quiet`, then back at `back` on the phrase start at beat 72 (no breakdown: not that deep).
    auto run = [](double quiet, double back, bool chorus, double level = 0.85) {
        DropConfig cfg;
        cfg.chorusLevel = level;
        cfg.stepFrom = 0;           // only the Chorus rule: no energy step ...
        cfg.breakdownLevel = 0.3;   // ... and no breakdown
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(23);
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        double beat = 0, firedAt = -1;
        auto go = [&](double until, double lv) {
            for (; beat < until; beat += perStep) {
                DropInput in;
                in.low = bassAt(beat, lv, rng);
                in.gridOrigin = beat >= 72 ? 72.0 : 0.0;
                in.startsOnly = true;
                in.chorus = chorus && beat >= 72;
                d.update(dt, clockAt(beat), in);
                if (d.dropped() && firedAt < 0) firedAt = beat;
            }
        };
        go(64, 1.0);
        go(72, quiet);
        go(96, back);
        return firedAt;
    };
    // Back to .9 from .4: a Chorus start drops ...
    const double t = run(0.4, 0.9, true);
    CHECK(t >= 72.0);
    CHECK(t < 72.75);
    // ... any other phrase start does not (the step wants it back to full), nor does chorusLevel 0 ...
    CHECK(run(0.4, 0.9, false) < 0);
    CHECK(run(0.4, 0.9, true, 0.0) < 0);
    // ... nor a Chorus in a full section, or after one barely quieter.
    CHECK(run(1.0, 1.0, true) < 0);
    CHECK(run(0.85, 1.0, true) < 0);
}

TEST_CASE("drop: bass slamming back in at 80 % of usual drops on that downbeat (beatMean)") {
    for (const double bm : {0.7, 0.0}) {
        DropConfig cfg;
        cfg.beatMean = bm;
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(9);
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        double beat = 0, firedAt = -1;
        // A flat low end (a held bass note): the half-beat average lags a sudden return.
        auto run = [&](double until, double level) {
            for (; beat < until; beat += perStep) {
                d.update(dt, clockAt(beat), level + 0.01 * rng.uniform01());
                if (d.dropped() && firedAt < 0) firedAt = beat;
            }
        };
        run(64, 1.0);
        run(64 + 32, 0.02);
        REQUIRE(d.state().breakdown);
        run(64 + 32 + 16, 0.8);  // back on the downbeat of beat 96
        INFO("beatMean " << bm << " fired at " << firedAt);
        if (bm > 0)
            CHECK((firedAt >= 96.0 && firedAt < 96.75));
        else
            CHECK_FALSE((firedAt >= 96.0 && firedAt < 96.75));
    }
}

TEST_CASE("drop: by hand (trigger) fires on the next beat line, once, and says so") {
    DropDetector d;
    reforce::expr::Pcg32 rng(5);
    const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
    double beat = 0;
    for (; beat < 16.3; beat += perStep) d.update(dt, clockAt(beat), bassAt(beat, 1.0, rng));
    REQUIRE(d.state().drops == 0);
    d.trigger();
    double firedAt = -1;
    int fired = 0;
    for (; beat < 24; beat += perStep) {
        d.update(dt, clockAt(beat), bassAt(beat, 1.0, rng));
        if (d.dropped()) {
            CHECK(d.byHand());
            if (fired++ == 0) firedAt = beat;
        } else {
            CHECK_FALSE(d.byHand());
        }
    }
    CHECK(fired == 1);
    CHECK(firedAt >= 17.0);
    CHECK(firedAt < 17.0 + 2 * perStep);
    CHECK(d.state().drops == 1);
    CHECK(d.state().drop < 0.5);  // the pulse decays as a heard drop's
}

TEST_CASE("drop: bass back more than a bar before the line is not held for it (maxHoldBeats)") {
    // Phrase from beat 0, a breakdown, the bass back on beat 3 of bar 22 (beat 90): 6 beats before the line at 96.
    auto run = [](double hold, double back) {
        DropConfig cfg;
        cfg.maxHoldBeats = hold;
        cfg.stepFrom = 0;
        cfg.offLineMissing = 0;  // this deep a breakdown's return would drop off the line
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(17);
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        double beat = 0;
        std::vector<double> fired;
        auto go = [&](double until, double level) {
            for (; beat < until; beat += perStep) {
                DropInput in;
                in.low = bassAt(beat, level, rng);
                in.phraseOrigin = 0;
                d.update(dt, clockAt(beat), in);
                if (d.dropped()) fired.push_back(beat);
            }
        };
        go(64, 1.0);
        go(back, 0.1);
        go(back + 24, 1.0);
        return fired;
    };
    // Without the cap it fires on the line, 6 beats after the bass came back (late).
    auto f = run(0, 90);
    REQUIRE(f.size() == 1);
    CHECK(f[0] >= 96.0);
    // With it, no drop: the moment has passed.
    CHECK(run(4, 90).empty());
    // A pickup in the bar before the line still drops on it.
    f = run(4, 94);
    REQUIRE(f.size() == 1);
    CHECK(f[0] >= 96.0);
    CHECK(f[0] < 96.75);
}

TEST_CASE("drop: a step up from a half-energy section drops on the line without a breakdown (step)") {
    // 64 full beats, 2 bars at `mid` x (above the breakdown level), full again from beat 72 (a 4-bar line of a phrase
    // from beat 8). Over a long half-energy section the usual level drifts down to it, so a short one.
    auto run = [](double stepFrom, double mid) {
        DropConfig cfg;
        cfg.stepFrom = stepFrom;
        DropDetector d(cfg);
        reforce::expr::Pcg32 rng(19);
        const double dt = 1.0 / 60.0, perStep = 128.0 / 60.0 * dt;
        double beat = 0;
        std::vector<double> fired;
        bool breakdown = false;
        auto go = [&](double until, double level) {
            for (; beat < until; beat += perStep) {
                DropInput in;
                in.low = bassAt(beat, level, rng);
                in.phraseOrigin = 8;
                d.update(dt, clockAt(beat), in);
                breakdown = breakdown || d.state().breakdown;
                if (d.dropped()) fired.push_back(beat);
            }
        };
        go(64, 1.0);
        go(72, mid);
        go(96, 1.0);
        return std::make_pair(fired, breakdown);
    };
    auto [f, bd] = run(0.6, 0.5);
    CHECK_FALSE(bd);
    REQUIRE(f.size() == 1);
    CHECK(f[0] >= 72.0);
    CHECK(f[0] < 72.75);
    CHECK(run(0, 0.5).first.empty());    // off: no breakdown, no drop
    CHECK(run(0.6, 0.8).first.empty());  // a small rise is not a step
}
