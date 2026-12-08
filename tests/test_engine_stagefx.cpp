// The floor's special moments (engine/StageFx.hpp): the mirror ball, low fog and CO2 jets.
//   - the ball comes down to its spot, the pin spots come on at a bar line (with a flash), it turns one turn per 64
//     beats, swings a little and settles; off: the spots go out on a beat, it goes back up and is gone
//   - fog rolls in and thins away; CO2 fires on the next beat (or at once just after one), a chase staggers the jets,
//     the jets close and fade and leave a little fog behind
//   - feet moving through the fog push it away and it fills back in; floor work sweeps it; determinism
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

#include "engine/StageFx.hpp"

using namespace reforce::engine;
using namespace reforce::engine::stagefx;
using dance::V3;

namespace {
Stage stage() {
    Stage s;
    s.halfWidth = 2.0f;
    s.eyeZ = 8.0f;
    s.ceiling = 3.8f;
    s.hangY = 3.0f;
    return s;
}
// 120 BPM from beat `beat` (updated): steps `seconds` at 60 fps.
void runBall(MirrorBall& b, double& beat, double seconds) {
    for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
        beat += 2.0 / 60.0;
        b.step(1.0 / 60.0, beat, 2.0, stage());
    }
}
void runFog(Fog& f, double& beat, double seconds, const dance::BodyOut* bodies = nullptr, int n = 0) {
    for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
        beat += 2.0 / 60.0;
        f.step(1.0 / 60.0, beat, 2.0, stage(), bodies, n);
    }
}
float cell(const Fog& f, float x, float z) {
    const int gx = std::clamp(int((x - f.gridX0()) / (f.gridX1() - f.gridX0()) * kGridW), 0, kGridW - 1);
    const int gz = std::clamp(int((z - f.gridZ0()) / (f.gridZ1() - f.gridZ0()) * kGridH), 0, kGridH - 1);
    return f.cleared()[std::size_t(gz * kGridW + gx)];
}
}  // namespace

TEST_CASE("stagefx: the mirror ball comes down, lights up on a bar line, turns, and goes back up") {
    MirrorBall b;
    double beat = 0.5;
    runBall(b, beat, 1.0);
    CHECK(!b.active());
    b.set(true);
    runBall(b, beat, 0.1);
    CHECK(b.phase() == MirrorBall::Phase::Lowering);
    CHECK(b.center().y > stage().ceiling);  // starts above the frame
    CHECK(b.light(0) == 0.0f);
    runBall(b, beat, 3.6);
    CHECK(b.phase() != MirrorBall::Phase::Lowering);
    // Lit by the next bar line (at most a bar, 2 s at 120 BPM), with a flash over full brightness.
    float most = 0;
    for (int i = 0; i < 150 && b.phase() != MirrorBall::Phase::Lit; ++i) runBall(b, beat, 1.0 / 60.0);
    REQUIRE(b.phase() == MirrorBall::Phase::Lit);
    CHECK(std::fmod(beat, 4.0) < 0.1);
    for (int i = 0; i < 10; ++i) {
        runBall(b, beat, 1.0 / 60.0);
        most = std::max(most, b.light(0));
    }
    CHECK(most > 1.3f);
    runBall(b, beat, 4.0);
    CHECK(b.light(0) == doctest::Approx(1.0f).epsilon(0.02));
    // Hanging at its spot, the swing settled; the cable goes up out of the frame.
    CHECK(b.center().y == doctest::Approx(3.0f).epsilon(0.02));
    CHECK(std::fabs(b.center().x) < 0.02f);
    CHECK(b.center().z == doctest::Approx(kBallZ).epsilon(0.02));
    CHECK(b.cableTop() > stage().ceiling);
    // One turn per 64 beats: 8 beats (4 s) turn it an eighth.
    const double a0 = b.angle();
    runBall(b, beat, 4.0);
    double turned = b.angle() - a0;
    if (turned < 0) turned += 2 * 3.14159265358979;
    CHECK(turned == doctest::Approx(2 * 3.14159265358979 / 8).epsilon(0.03));
    // Its parts: the ball (mirror fabric), its cap and the cable.
    std::vector<dance::BodyPart> parts;
    b.parts(parts);
    REQUIRE(parts.size() == 3);
    CHECK(parts[0].fabric[0] == 6);
    CHECK(parts[0].r0 == doctest::Approx(kBallRadius));
    // Off: dark by the next beat, then back up and gone.
    b.set(false);
    for (int i = 0; i < 40; ++i) runBall(b, beat, 1.0 / 60.0);
    CHECK(b.light(0) == 0.0f);
    runBall(b, beat, 3.0);
    CHECK(!b.active());
    parts.clear();
    b.parts(parts);
    CHECK(parts.empty());
}

TEST_CASE("stagefx: the ball swings a little as it stops, and changing its mind halfway is smooth") {
    MirrorBall b;
    double beat = 0;
    b.set(true);
    runBall(b, beat, 3.55);
    float maxOff = 0;
    for (int i = 0; i < 60; ++i) {
        runBall(b, beat, 1.0 / 60.0);
        maxOff = std::max(maxOff, std::fabs(b.center().z - kBallZ));
    }
    CHECK(maxOff > 0.02f);
    CHECK(maxOff < 0.5f);
    // Back up halfway down: it never jumps.
    MirrorBall c;
    c.set(true);
    runBall(c, beat, 1.5);
    float y = c.center().y;
    c.set(false);
    for (int i = 0; i < 300; ++i) {
        runBall(c, beat, 1.0 / 60.0);
        CHECK(std::fabs(c.center().y - y) < 0.08f);
        y = c.center().y;
    }
    CHECK(!c.active());
}

TEST_CASE("stagefx: low fog rolls in and thins away") {
    Fog f;
    double beat = 0;
    runFog(f, beat, 1.0);
    CHECK(!f.active());
    f.set(true);
    runFog(f, beat, 4.0);
    CHECK(f.active());
    CHECK(f.cover() == doctest::Approx(0.5f).epsilon(0.05));
    runFog(f, beat, 5.0);
    CHECK(f.cover() == 1.0f);
    CHECK(f.density() == 1.0f);
    f.set(false);
    runFog(f, beat, 4.5);
    CHECK(f.density() == doctest::Approx(0.5f).epsilon(0.05));
    runFog(f, beat, 5.0);
    CHECK(!f.active());
}

// The nozzles puffs are coming out of now (fresh puffs near the floor), keyed by position.
static std::set<int> blowingNozzles(const Fog& f) {
    std::set<int> n;
    for (const Puff& p : f.puffs())
        if (p.p.y < 0.5f && p.age < 0.1f) n.insert(int(std::lround(p.p.x * 4.0f)) * 100 + int(std::lround(p.p.z * 2.0f)));
    return n;
}

TEST_CASE("stagefx: CO2 fires on the next beat, a chase staggers, the jets close and the smoke goes") {
    Fog f;
    double beat = 10.4;  // mid-beat: waits for beat 11
    f.fireCo2();
    runFog(f, beat, 1.0 / 60.0);
    CHECK(!f.puffsActive());
    CHECK(f.active());
    while (beat < 10.98) runFog(f, beat, 1.0 / 60.0);
    CHECK(!f.puffsActive());
    runFog(f, beat, 3.0 / 60.0);
    CHECK(f.bursts() == 6);
    CHECK(blowingNozzles(f).size() == 6);
    runFog(f, beat, kJetSeconds + 0.2);
    CHECK(blowingNozzles(f).empty());  // closed
    CHECK(f.puffsActive());            // ... the smoke stays a while
    runFog(f, beat, 90.0);
    CHECK(!f.active());

    // Pressed just after a beat: at once. A chase: one after another, a sixteenth (1/8 s at 120 BPM) apart.
    Fog g;
    double b2 = 20.05;
    g.fireCo2(true);
    runFog(g, b2, 2.0 / 60.0);
    CHECK(blowingNozzles(g).size() == 1);
    runFog(g, b2, 0.13);
    CHECK(blowingNozzles(g).size() == 2);
    CHECK(g.bursts() == 6);
    // ... kChaseSweeps sweeps, one every kChaseSweepBeats beats (Peter 2026-12-01): beats 22, 24, 26.
    for (int k = 1; k < kChaseSweeps; ++k) {
        while (b2 < 20.0 + k * kChaseSweepBeats - 0.02) runFog(g, b2, 1.0 / 60.0);
        CHECK(g.bursts() == 6 * k);
        runFog(g, b2, 3.0 / 60.0);  // over the beat line
        CHECK(g.bursts() == 6 * (k + 1));
    }
    runFog(g, b2, 4.0);
    CHECK(g.bursts() == 6 * kChaseSweeps);  // no more
    CHECK(blowingNozzles(g).empty());

    // Each jet pauses between its blasts (at 120 BPM: .55 s on, .45 s off): the first jet's nozzle goes quiet between
    // its first and second sweeps.
    Fog c;
    double bc = 30.05;
    c.fireCo2(true);
    runFog(c, bc, 2.0 / 60.0);
    const std::set<int> first = blowingNozzles(c);
    REQUIRE(first.size() == 1);
    bool quiet = false;
    while (bc < 32.0 - 0.02) {
        runFog(c, bc, 1.0 / 60.0);
        const std::set<int> now = blowingNozzles(c);
        if (bc > 30.6 && !now.count(*first.begin())) quiet = true;
    }
    CHECK(quiet);
    runFog(c, bc, 4.0 / 60.0);  // beat 32: its second blast
    CHECK(blowingNozzles(c).count(*first.begin()) == 1);
}

TEST_CASE("stagefx: a CO2 chase blows its sweeps' smoke: each sweep as much as the one chase sweep was") {
    // One sweep: 6 jets x kJetChaseSeconds x kPuffRate lasting puffs (as many brief); a chase: kChaseSweeps of them.
    auto lasting = [](const Fog& f) {
        int n = 0;
        for (const Puff& p : f.puffs()) n += !p.brief;
        return n;
    };
    Fog g;
    double b = 20.05;
    g.fireCo2(true);
    runFog(g, b, 5.0);  // all four sweeps out (the last from 3 s), the youngest puffs a second or so old
    const double sweep = 6.0 * kJetChaseSeconds * kPuffRate;
    INFO("lasting puffs " << lasting(g) << ", one sweep " << sweep);
    CHECK(lasting(g) > 0.85 * kChaseSweeps * sweep);
    CHECK(lasting(g) < 1.02 * kChaseSweeps * sweep + 6);
    // A blast is as it was.
    Fog f;
    double fb = 20.05;
    f.fireCo2();
    runFog(f, fb, 2.5);
    CHECK(f.bursts() == 6);
    CHECK(std::abs(lasting(f) - 6.0 * kJetSeconds * kPuffRate) < 8);
}

TEST_CASE("stagefx: feet stir the fog and it fills back in; floor work sweeps it") {
    Fog f;
    double beat = 0;
    f.set(true);
    dance::BodyOut body;
    body.parts.resize(1);
    body.rootFloor = {0.0f, 0.0f, 0.0f};
    body.feet[0] = {-0.6f, 0.02f, 0.0f};
    body.feet[1] = {-0.6f, 0.02f, 0.3f};
    runFog(f, beat, 1.0, &body, 1);
    CHECK(cell(f, 1.0f, 0.0f) < 0.01f);  // nobody there
    CHECK(cell(f, 0.0f, 0.0f) > 0.2f);   // legs stand in it
    // A foot sliding across: pushes the fog away along its path.
    for (int i = 0; i < 30; ++i) {
        body.feet[0].x = -0.6f + 1.2f * float(i) / 29.0f;
        runFog(f, beat, 1.0 / 60.0, &body, 1);
    }
    CHECK(cell(f, -0.3f, 0.0f) > 0.4f);  // (passed earlier: filling in already)
    CHECK(cell(f, 0.4f, 0.0f) > 0.5f);
    // Everyone gone: it fills back in.
    runFog(f, beat, 8.0);
    CHECK(cell(f, 0.4f, 0.0f) < 0.05f);
    // Floor work clears a wide patch.
    body.feet[0] = body.feet[1] = {-0.9f, 0.5f, -0.5f};  // up in the air (not stirring)
    body.rootFloor = {-0.9f, 0.0f, -0.5f};
    body.headCenter = {-0.6f, 0.2f, -0.5f};
    body.ground = 1.0f;
    runFog(f, beat, 0.2, &body, 1);
    CHECK(cell(f, -0.9f, -0.5f) > 0.9f);
    CHECK(cell(f, -0.9f, -0.25f) > 0.15f);
}

TEST_CASE("stagefx: determinism") {
    auto run = [] {
        Fog f;
        MirrorBall b;
        double beat = 3.3;
        f.set(true);
        b.set(true);
        f.fireCo2(true);
        dance::BodyOut body;
        body.parts.resize(1);
        for (int i = 0; i < 400; ++i) {
            beat += 2.0 / 60.0;
            body.feet[0] = {std::sin(float(i) * 0.1f), 0.01f, 0.2f};
            f.step(1.0 / 60.0, beat, 2.0, stage(), &body, 1);
            b.step(1.0 / 60.0, beat, 2.0, stage());
        }
        return std::make_pair(f.cleared(), b.center().z + float(b.angle()));
    };
    const auto a = run(), c = run();
    CHECK(a.first == c.first);
    CHECK(a.second == c.second);
}

TEST_CASE("stagefx: the pin spots' colors: every listed name works, unknown ones don't; red + blue splits the spots") {
    for (const std::string& name : spotColorNames()) CHECK(spotColors(name).has_value());
    CHECK(spotColors(kDefaultSpotColor).has_value());
    CHECK_FALSE(spotColors("chartreuse").has_value());
    CHECK_FALSE(spotColors("").has_value());
    const SpotColors red = *spotColors("red"), rb = *spotColors("redblue"), white = *spotColors("white");
    CHECK(red.color[0].r > 0.9f);
    CHECK(red.color[0].b < 0.2f);
    CHECK(red.visuals[0] == 0.0f);
    CHECK(rb.color[0].r > rb.color[0].b);
    CHECK(rb.color[1].b > rb.color[1].r);
    CHECK(white.visuals[0] == doctest::Approx(0.25f));
    CHECK(spotColors("visuals")->visuals[1] == 1.0f);
}

TEST_CASE("stagefx: fog cleared away with the dance floor thins in about 2 s, the CO2 smoke too; on again is normal") {
    Fog f;
    double beat = 0;
    f.set(true);
    f.fireCo2();
    runFog(f, beat, 10.0);
    CHECK(f.density() == 1.0f);
    CHECK(f.puffsActive());
    f.fireCo2();  // waiting for its beat: called off
    f.clearAway();
    runFog(f, beat, 1.0);
    CHECK(f.density() == doctest::Approx(0.5f).epsilon(0.05));
    runFog(f, beat, 4.0);
    CHECK(!f.active());
    CHECK(f.bursts() == 6);  // the second blast never went off
    f.set(true);
    runFog(f, beat, 3.0);
    f.set(false);
    runFog(f, beat, 4.5);
    CHECK(f.density() == doctest::Approx(0.5f).epsilon(0.05));  // the usual 9 s thinning
}

TEST_CASE("stagefx: lasers come on at the next beat, hold a pattern 4 bars, change on a drop, end on surfaces") {
    Lasers l;
    double beat = 0.5;
    auto run = [&](double seconds, double drop = 0) {
        for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
            beat += 2.0 / 60.0;
            l.step(1.0 / 60.0, beat, drop);
        }
    };
    l.set(true);
    l.step(1.0 / 60.0, beat, 0);
    CHECK(l.level() == 0.0f);  // waits for the beat
    run(0.3);
    CHECK(l.level() == 1.0f);
    std::vector<Streak> s;
    l.streaks(stage(), "green", s);
    REQUIRE(!s.empty());
    int lasers = 0;
    for (const Streak& k : s) {
        if (k.kind != Streak::Laser) continue;
        ++lasers;
        CHECK(k.color.g > 0.9f);
        CHECK(k.b.z <= stage().eyeZ - 2.5f + 1e-3f);  // never past the camera
        if (!k.fadeEnd) CHECK((std::fabs(k.b.y) < 1e-3f || std::fabs(k.b.z - stage().wallZ) < 1e-3f));
    }
    CHECK(lasers >= 5);
    // A pattern holds about 4 bars; over 16 bars it changes, never to itself.
    const auto first = l.pattern();
    int changes = 0;
    auto last = first;
    for (int i = 0; i < 16 * 4 * 30; ++i) {
        beat += 2.0 / 60.0;
        l.step(1.0 / 60.0, beat, 0);
        if (l.pattern() != last) {
            ++changes;
            last = l.pattern();
        }
    }
    CHECK(changes >= 3);
    CHECK(changes <= 5);
    // A drop changes it at once.
    const auto before = l.pattern();
    run(0.05, 1.0);
    CHECK(l.pattern() != before);
    // Every color name works; rgb gives the projectors different colors.
    for (const std::string& n : laserColorNames()) CHECK(laserColorKnown(n));
    CHECK_FALSE(laserColorKnown("plaid"));
    CHECK(laserColor("rgb", 0, 0).r > 0.9f);
    CHECK(laserColor("rgb", 2, 0).b > 0.9f);
    CHECK_FALSE(laserColorKnown("cycle"));  // taken out 2026-12-01
    // Off: dark at once.
    l.set(false);
    run(0.2);
    CHECK(!l.active());
    s.clear();
    l.streaks(stage(), "green", s);
    CHECK(s.empty());
}

TEST_CASE("stagefx: cold sparks spray from the next beat for two bars, arc, bounce, cool and light the floor") {
    Sparks sp(5);
    const Stage st = stage();
    double beat = 3.4;
    auto run = [&](double seconds) {
        for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
            beat += 2.0 / 60.0;
            sp.step(1.0 / 60.0, beat, 2.0, st);
        }
    };
    sp.fire();
    run(1.0 / 60.0);
    CHECK(sp.emitted() == 0);
    CHECK(sp.active());
    while (beat < 3.98) run(1.0 / 60.0);
    CHECK(sp.emitted() == 0);
    run(0.1);
    CHECK(sp.spraying());
    CHECK(sp.emitted() > 50);
    REQUIRE(sp.fountains().size() == std::size_t(kSparkFountains));
    std::vector<SparkLight> lights;
    sp.lights(lights);
    CHECK(lights.size() == std::size_t(kSparkFountains));
    run(1.5);
    std::vector<Streak> s;
    sp.streaks(s);
    REQUIRE(!s.empty());
    float top = 0;
    for (const Streak& k : s) {
        CHECK(k.kind == Streak::Spark);
        CHECK(k.b.y >= 0.0f);
        top = std::max(top, k.b.y);
    }
    CHECK(top > 0.6f);   // shot up about a dancer's height
    CHECK(top < 2.0f);
    CHECK(sp.bounces() > 0);
    // Two bars (4 s at 120 BPM) in all, then the last sparks fall and fade.
    run(2.5);
    CHECK(!sp.spraying());
    lights.clear();
    sp.lights(lights);
    CHECK(lights.empty());
    run(2.0);
    CHECK(!sp.active());
    CHECK(sp.count() == 0);
}

TEST_CASE("stagefx: every laser pattern draws beams that stay in the room, and all of them come round") {
    // Each pattern through two bars: beams (a burst only while it flashes), finite, never past the camera.
    for (int k = 0; k < Lasers::kPatterns; ++k) {
        const auto pat = Lasers::Pattern(k);
        INFO(Lasers::patternName(pat));
        CHECK(std::string(Lasers::patternName(pat)) != "?");
        Lasers l;
        l.set(true);
        int most = 0;
        for (double b = 0.0; b < 8.0; b += 1.0 / 30.0) {
            l.step(1.0 / 60.0, b, 0.0);
            l.setPattern(pat);
            std::vector<Streak> s;
            l.streaks(stage(), "rgb", s);
            int beams = 0;
            for (const Streak& x : s) {
                if (x.kind != Streak::Laser) continue;
                ++beams;
                REQUIRE((std::isfinite(x.b.x) && std::isfinite(x.b.y) && std::isfinite(x.b.z)));
                CHECK(x.b.z <= stage().eyeZ - 2.5f + 1e-3f);
                CHECK(x.b.y >= -1e-3f);
            }
            most = std::max(most, beams);
        }
        CHECK(most >= 4);
        CHECK(most <= 60);  // the streak budget
    }
    // Left alone, the lasers go through every pattern (a new one every 4 bars, never the same twice running).
    Lasers l;
    l.set(true);
    std::set<int> seen;
    int last = -1;
    for (double b = 0.0; b < 4.0 * 4 * 60; b += 1.0 / 30.0) {
        l.step(1.0 / 60.0, b, 0.0);
        const int p = int(l.pattern());
        if (p != last) {
            CHECK(p != last);
            seen.insert(p);
            last = p;
        }
    }
    CHECK(int(seen.size()) == Lasers::kPatterns);
}

TEST_CASE("stagefx: laser sheets come on at the next beat, stay level-ish over the floor, and go through every pattern") {
    Sheets sh;
    double beat = 0.5;
    sh.set(true);
    sh.step(1.0 / 60.0, beat, 0);
    CHECK(sh.level() == 0.0f);  // waits for the beat
    for (int i = 0; i < 20; ++i) sh.step(1.0 / 60.0, beat += 2.0 / 60.0, 0);
    CHECK(sh.level() == 1.0f);
    // Each pattern through two bars: one to kMaxSheets sheets, unit vectors, horizontal within a few degrees of roll
    // and pitch, apertures at the back, over the floor; every aperture glows (a dot each).
    for (int k = 0; k < Sheets::kPatterns; ++k) {
        const auto pat = Sheets::Pattern(k);
        INFO(Sheets::patternName(pat));
        CHECK(std::string(Sheets::patternName(pat)) != "?");
        Sheets s;
        s.set(true);
        float lowest = 9, highest = -9;
        for (double b = 0.0; b < 9.0; b += 1.0 / 30.0) {
            s.step(1.0 / 60.0, b, 0.0);
            s.setPattern(pat);
            std::vector<Sheet> out;
            std::vector<Streak> dots;
            s.sheets(stage(), "green", out, dots);
            if (b < 1.05) continue;  // (on from the first beat)
            REQUIRE(!out.empty());
            CHECK(out.size() <= std::size_t(kMaxSheets));
            CHECK(dots.size() == out.size());
            for (const Sheet& x : out) {
                CHECK(dance::length(x.n) == doctest::Approx(1.0f).epsilon(1e-3));
                CHECK(dance::length(x.mid) == doctest::Approx(1.0f).epsilon(1e-3));
                CHECK(std::fabs(dance::dot(x.n, x.mid)) < 1e-3f);
                CHECK(x.n.y > 0.97f);  // horizontal sheets (within about 14 degrees)
                CHECK(x.mid.z > 0.9f);  // out towards the camera
                CHECK(x.o.z < stage().wallZ + 0.5f);
                CHECK(x.o.y > 0.2f);
                CHECK(x.reach > 2.0f);
                CHECK(x.color.g > 0.9f);
                lowest = std::min(lowest, x.o.y);
                highest = std::max(highest, x.o.y);
            }
        }
        if (pat == Sheets::Pattern::Lift) {
            CHECK(lowest < 0.5f);  // down to the knees and below
            CHECK(highest > 1.8f);
        }
    }
    // Left alone they go through every pattern, never the same twice running; a drop changes it at once.
    std::set<int> seen;
    int last = -1;
    for (double b = 0.0; b < 4.0 * 4 * 50; b += 1.0 / 30.0) {
        sh.step(1.0 / 60.0, b, 0.0);
        const int p = int(sh.pattern());
        if (p != last) {
            CHECK(p != last);
            seen.insert(p);
            last = p;
        }
    }
    CHECK(int(seen.size()) == Sheets::kPatterns);
    const auto before = sh.pattern();
    sh.step(1.0 / 60.0, 4.0 * 4 * 50 + 0.01, 1.0);
    CHECK(sh.pattern() != before);
    // Off: dark at once.
    sh.set(false);
    for (int i = 0; i < 12; ++i) sh.step(1.0 / 60.0, 4.0 * 4 * 50 + 0.1 + i / 30.0, 1.0);
    CHECK(!sh.active());
    std::vector<Sheet> out;
    std::vector<Streak> dots;
    sh.sheets(stage(), "green", out, dots);
    CHECK(out.empty());
    CHECK(dots.empty());
}

TEST_CASE("stagefx: a body in a laser sheet's plane blocks the directions it covers, from a little past its middle") {
    Sheet s;
    s.o = {0.0f, 0.9f, -2.0f};
    s.n = {0.0f, 1.0f, 0.0f};
    s.mid = {0.0f, 0.0f, 1.0f};
    s.half = 0.8f;
    // A standing torso (vertical, radius 15 cm) 2 units out, straight ahead; an arm well above the plane; a confetto.
    dance::BodyPart torso, arm, bit;
    torso.frame.o = {0.0f, 0.5f, 0.0f};
    torso.len = 0.8f;
    torso.r0 = torso.r1 = 0.15f;
    arm.frame.o = {0.6f, 1.5f, 0.0f};
    arm.len = 0.3f;
    arm.r0 = arm.r1 = 0.05f;
    bit.frame.o = {-0.5f, 0.9f, 0.0f};
    bit.len = 0.01f;
    bit.r0 = bit.r1 = 0.01f;
    const dance::BodyPart parts[3] = {torso, arm, bit};
    std::vector<float> bins(kSheetShadowBins, kSheetOpen);
    sheetShadow(s, parts, 3, bins.data());
    const int mid = kSheetShadowBins / 2;
    CHECK(bins[std::size_t(mid)] == doctest::Approx(2.0f + 0.6f * 0.15f).epsilon(0.02));
    // It covers about atan(.15 / 2) either way: a few bins, not the fan.
    int blocked = 0;
    for (float b : bins) blocked += b < kSheetOpen;
    const int expect = int(2.0f * std::atan(0.15f / 2.0f) / (2.0f * s.half) * kSheetShadowBins);
    CHECK(blocked >= expect - 2);
    CHECK(blocked <= expect + 3);
    CHECK(bins[0] == kSheetOpen);
    CHECK(bins[std::size_t(kSheetShadowBins - 1)] == kSheetOpen);
    // To the right of the fan's middle, as seen along it (+x is its left: cross(mid, n) = -x).
    Sheet r = s;
    std::vector<float> rb(kSheetShadowBins, kSheetOpen);
    dance::BodyPart right = torso;
    right.frame.o.x = -1.0f;
    sheetShadow(r, &right, 1, rb.data());
    int first = -1, last = -1;
    for (int i = 0; i < kSheetShadowBins; ++i)
        if (rb[std::size_t(i)] < kSheetOpen) {
            if (first < 0) first = i;
            last = i;
        }
    const float u = std::atan2(1.0f, 2.0f) / (2.0f * s.half) + 0.5f;  // across: dot((-1, 0, 2), -x) = 1
    CHECK(0.5f * float(first + last + 1) == doctest::Approx(u * kSheetShadowBins).epsilon(0.02));
}

TEST_CASE("stagefx: air blown onto the fog pushes it away there, and it fills back in") {
    Fog f;
    double beat = 0.5;
    f.set(true);
    runFog(f, beat, 10.0);
    CHECK(cell(f, 0.3f, -0.4f) < 0.05f);
    f.blow(0.3f, -0.4f, 0.4f, 0.8f);
    CHECK(cell(f, 0.3f, -0.4f) > 0.7f);
    CHECK(cell(f, 1.5f, -0.4f) < 0.05f);  // only there
    runFog(f, beat, 6.0);
    CHECK(cell(f, 0.3f, -0.4f) < 0.1f);
}

// ---- CO2 smoke (Peter 2026-12-01; the only CO2 look since the same day): the smoke puffs a blast blows out

namespace {
struct PuffStats {
    int n = 0;
    float mass = 0, opacity = 0;      // sums
    float meanY = 0, meanR = 0;       // mass-weighted
    float spreadX = 0, spreadZ = 0;   // mass-weighted standard deviations
    float lowShare = 0;               // the mass under a dancer's height (y < 1)
    float topY = 0;                   // the highest puff
};
PuffStats stats(const Fog& f) {
    PuffStats s;
    double w = 0, sx = 0, sxx = 0, sz = 0, szz = 0, sy = 0, sr = 0, lo = 0;
    for (const Puff& p : f.puffs()) {
        ++s.n;
        const double m = std::max(0.0f, p.mass);
        s.opacity += puffOpacity(p);
        w += m;
        sx += m * p.p.x;
        sxx += m * p.p.x * p.p.x;
        sz += m * p.p.z;
        szz += m * p.p.z * p.p.z;
        sy += m * p.p.y;
        sr += m * p.r;
        if (p.p.y < 1.0f) lo += m;
        s.topY = std::max(s.topY, p.p.y);
    }
    s.mass = float(w);
    if (w > 0) {
        s.meanY = float(sy / w);
        s.meanR = float(sr / w);
        s.spreadX = float(std::sqrt(std::max(0.0, sxx / w - (sx / w) * (sx / w))));
        s.spreadZ = float(std::sqrt(std::max(0.0, szz / w - (sz / w) * (sz / w))));
        s.lowShare = float(lo / w);
    }
    return s;
}
// How much smoke lies near (x, z) (within `radius`, any height): the sum of the puffs' masses there.
float massNear(const Fog& f, float x, float z, float radius) {
    float m = 0;
    for (const Puff& p : f.puffs()) {
        const float dx = p.p.x - x, dz = p.p.z - z;
        if (dx * dx + dz * dz < radius * radius) m += std::max(0.0f, p.mass);
    }
    return m;
}
}  // namespace

TEST_CASE("stagefx: CO2 linger: the jets blow puffs that shoot up out of them, fast, small and dense") {
    Fog f;
    double beat = 0.5;
    f.fireCo2();
    runFog(f, beat, 0.75);  // opened on the next beat (.25 s), blowing for half a second
    REQUIRE(f.puffsActive());
    // Every puff came out of a jet: near one of the six nozzles' axes (x), in a column going up.
    std::set<int> nozzles;
    int fastLow = 0, low = 0;
    for (const Puff& p : f.puffs()) {
        CHECK(p.p.y > 0.0f);
        CHECK(p.p.y < 4.5f);
        if (p.p.y < 0.8f) {
            ++low;
            fastLow += p.v.y > 5.0f;
            CHECK(p.r < 0.2f);
            if (p.age > kPuffFadeIn) CHECK(puffOpacity(p) > 0.25f);  // (each a share: twice as many, half as thick)
        }
        if (p.p.y < 0.8f) nozzles.insert(int(std::lround(p.p.x * 4.0f)) * 100 + int(std::lround(p.p.z * 2.0f)));
    }
    CHECK(low > 12);
    CHECK(fastLow > low * 3 / 4);
    CHECK(nozzles.size() >= 6);
    // 6 jets for half a second (as many brief puffs as lasting ones).
    CHECK(int(f.puffs().size()) > int(2 * 6 * 0.4f * kPuffRate));
    CHECK(int(f.puffs().size()) < int(2 * 6 * 0.6f * kPuffRate) + 12);
    int brief = 0;
    for (const Puff& p : f.puffs()) brief += p.brief;
    CHECK(std::abs(2 * brief - int(f.puffs().size())) <= 6);
}

TEST_CASE("stagefx: CO2 linger: the puffs slow, grow, sink and spread out over the floor, and last half a minute or "
          "more") {
    Fog linger;
    double b2 = 0.5;
    linger.fireCo2();
    runFog(linger, b2, 1.0);
    const PuffStats s1 = stats(linger);  // 1 s: blowing, up high
    CHECK(s1.meanY > 1.4f);
    runFog(linger, b2, 2.0);
    const PuffStats s3 = stats(linger);  // 3 s: the jets closed a second ago; the plumes at their highest
    CHECK(s3.topY > 2.8f);
    CHECK(s3.meanR > s1.meanR);
    runFog(linger, b2, 9.0);
    const PuffStats s12 = stats(linger);  // 12 s: sunk, spread out along the floor
    CHECK(s12.meanY < 0.5f * s3.meanY);
    CHECK(s12.lowShare > 0.6f);
    CHECK(s12.spreadZ > 1.3f * s3.spreadZ);
    CHECK(s12.meanR > s3.meanR);
    runFog(linger, b2, 8.0);
    const PuffStats s20 = stats(linger);  // 20 s: still there, thinner
    CHECK(s20.mass > 0.12f * s3.mass);
    CHECK(s20.mass < 0.8f * s3.mass);
    runFog(linger, b2, 15.0);  // 35 s: going
    CHECK(linger.puffsActive());
    CHECK(stats(linger).opacity < 0.3f * s20.opacity);
    runFog(linger, b2, 30.0);  // over a minute: gone
    CHECK(!linger.puffsActive());
    CHECK(!linger.active());
}

TEST_CASE("stagefx: CO2 linger: the same every run; the turbulence moves it") {
    auto run = [](double seconds) {
        Fog f;
        double beat = 0.5;
        f.fireCo2();
        runFog(f, beat, seconds);
        return f;
    };
    const Fog a = run(9.0), b = run(9.0);
    REQUIRE(a.puffs().size() == b.puffs().size());
    for (std::size_t i = 0; i < a.puffs().size(); ++i) {
        CHECK(a.puffs()[i].p.x == b.puffs()[i].p.x);
        CHECK(a.puffs()[i].p.y == b.puffs()[i].p.y);
        CHECK(a.puffs()[i].r == b.puffs()[i].r);
        CHECK(a.puffs()[i].mass == b.puffs()[i].mass);
    }
    // Settled smoke still moves (a little, slowly): the turbulence and the crowding.
    const Fog c = run(14.0), d = run(16.0);
    double moved = 0;
    int n = 0;
    for (std::size_t i = 0; i < std::min(c.puffs().size(), d.puffs().size()); ++i) {
        // (puffs keep their order: the same puff while none has gone)
        if (c.puffs().size() != d.puffs().size()) break;
        moved += dance::length(c.puffs()[i].p - d.puffs()[i].p);
        ++n;
    }
    if (n > 0) {
        INFO("mean drift over 2 s: " << moved / n);
        CHECK(moved / n > 0.03);
        CHECK(moved / n < 1.0);
    }
}

TEST_CASE("stagefx: CO2 linger stays bounded under blast after blast") {
    Fog f;
    double beat = 0.5;
    float most = 0;
    int count = 0;
    for (int n = 0; n < 16; ++n) {  // a blast every 4 s (8 beats) for a minute
        f.fireCo2();
        for (int s = 0; s < 4; ++s) {
            runFog(f, beat, 1.0);
            most = std::max(most, f.puffMass());
            count = std::max(count, int(f.puffs().size()));
        }
    }
    CHECK(f.bursts() == 16 * 6);
    MESSAGE("a blast every 4 s: most smoke " << most << ", most puffs " << count);
    CHECK(most < kPuffMaxMass * 1.3f);
    CHECK(count <= kMaxPuffs);
    // And long blasts the same.
    Fog g;
    for (int n = 0; n < 6; ++n) {
        g.fireCo2(false, 8.0);
        runFog(g, beat, 8.5);
        CHECK(g.puffMass() < kPuffMaxMass * 1.7f);
        CHECK(int(g.puffs().size()) <= kMaxPuffs);
    }
}

TEST_CASE("stagefx: CO2 linger: cleared away with the dance floor in a couple of seconds; the next blast lingers again") {
    Fog f;
    double beat = 0.5;
    f.fireCo2();
    runFog(f, beat, 8.0);
    const float before = f.puffMass();
    CHECK(before > 100.0f);
    f.clearAway();
    runFog(f, beat, 1.0);
    CHECK(f.puffMass() < 0.3f * before);
    runFog(f, beat, 3.0);
    CHECK(!f.puffsActive());
    CHECK(!f.active());
    f.fireCo2();
    runFog(f, beat, 15.0);
    CHECK(f.puffMass() > 0.3f * before);  // the usual slow fade
}

TEST_CASE("stagefx: CO2 linger: the drone's downwash blows the smoke out from under it and thins it") {
    auto run = [](bool blow) {
        Fog f;
        double beat = 0.5;
        f.fireCo2();
        runFog(f, beat, 10.0);
        for (int i = 0; i < 4 * 60; ++i) {
            beat += 2.0 / 60.0;
            f.step(1.0 / 60.0, beat, 2.0, stage(), nullptr, 0);
            if (blow) f.blow(-0.62f, -1.2f, 0.5f, 1.0f);
        }
        return f;
    };
    const Fog calm = run(false), blown = run(true);
    const float c = massNear(calm, -0.62f, -1.2f, 0.4f), b = massNear(blown, -0.62f, -1.2f, 0.4f);
    INFO("under the drone: calm " << c << ", blown " << b);
    CHECK(c > 1.0f);
    CHECK(b < 0.5f * c);
    // Away from it, about the same.
    const float c2 = massNear(calm, 1.4f, -0.5f, 0.5f), b2 = massNear(blown, 1.4f, -0.5f, 0.5f);
    CHECK(b2 == doctest::Approx(c2).epsilon(0.3));
}

TEST_CASE("stagefx: CO2 linger: a dancer pushes the smoke aside") {
    auto run = [](bool dancer) {
        Fog f;
        double beat = 0.5;
        f.fireCo2();
        dance::BodyOut body;
        body.parts.resize(1);
        body.size = 1.0f;
        body.headCenter = {0.75f * 1.6f, 0.85f, -1.3f};
        body.rootFloor = {0.75f * 1.6f, 0.0f, -1.3f};
        body.feet[0] = body.feet[1] = body.rootFloor;
        runFog(f, beat, 12.0, dancer ? &body : nullptr, dancer ? 1 : 0);
        return f;
    };
    const Fog none = run(false), there = run(true);
    const float a = massNear(none, 0.75f * 1.6f, -1.3f, 0.2f), b = massNear(there, 0.75f * 1.6f, -1.3f, 0.2f);
    INFO("where the dancer stands: without " << a << ", with " << b);
    CHECK(a > 0.3f);
    CHECK(b < 0.6f * a);
}

// Not part of the suite: how a blast's smoke goes, a line a second (REFORCE_PUFF_STATS=1 to print).
TEST_CASE("stagefx: CO2 linger stats" * doctest::skip()) {
    Fog f;
    double beat = 0.5;
    f.fireCo2();
    for (int s = 0; s < 60; ++s) {
        runFog(f, beat, 1.0);
        const PuffStats p = stats(f);
        MESSAGE((s + 1) << " s: " << p.n << " puffs, mass " << p.mass << ", opacity " << p.opacity << ", y " << p.meanY
                      << " (top " << p.topY << "), r " << p.meanR << ", spread x " << p.spreadX << " z " << p.spreadZ
                      << ", low " << p.lowShare);
    }
}

TEST_CASE("stagefx: flame pyro fires on the next beat, every jet at once, burns out and lights the floor while it does") {
    Pyro py(3);
    const Stage st = stage();
    double beat = 3.4;
    auto run = [&](double seconds) {
        for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
            beat += 2.0 / 60.0;
            py.step(1.0 / 60.0, beat, 2.0, st);
        }
    };
    CHECK(!py.active());
    py.fire();
    run(1.0 / 60.0);
    CHECK(py.active());
    std::vector<Flame> f;
    py.flames(f);
    CHECK(f.empty());
    CHECK(py.shots() == 0);
    while (beat < 3.98) run(1.0 / 60.0);
    CHECK(py.shots() == 0);
    run(0.1);
    REQUIRE(py.shots() == kPyroJets);
    REQUIRE(py.jets().size() == std::size_t(kPyroJets));
    // Six along the back, left to right, in front of the wall, straight up.
    for (std::size_t j = 0; j < py.jets().size(); ++j) {
        CHECK(py.jets()[j].z > st.wallZ);
        CHECK(py.jets()[j].z < st.wallZ + 0.5f);
        if (j > 0) CHECK(py.jets()[j].x > py.jets()[j - 1].x);
    }
    f.clear();
    py.flames(f);
    REQUIRE(f.size() == std::size_t(kPyroJets));
    for (const Flame& k : f) {
        CHECK(k.age == doctest::Approx(f[0].age).epsilon(1e-6));  // all at once
        CHECK(k.age < 0.12f);
        CHECK(k.open == doctest::Approx(kPyroShot));
        CHECK(k.axis.y == doctest::Approx(1.0f));
    }
    std::vector<SparkLight> lights;
    py.lights(lights);
    REQUIRE(lights.size() == std::size_t(kPyroJets));
    for (const SparkLight& l : lights) {
        CHECK(l.level > 0.5f);
        CHECK(l.p.y > 0.3f);  // from the fire, not the nozzle
    }
    // Brightest while the valve is open, dying away after it closes, gone about kPyroBurn later.
    CHECK(flameGlow(0.0f, 0.4f) == 0.0f);
    CHECK(flameGlow(0.3f, 0.4f) > 0.95f);
    CHECK(flameGlow(0.7f, 0.4f) < 0.4f * flameGlow(0.3f, 0.4f));
    CHECK(flameGlow(0.4f + kPyroBurn, 0.4f) == 0.0f);
    run(float(kPyroShot) + kPyroBurn + 0.1);
    f.clear();
    py.flames(f);
    CHECK(f.empty());
    lights.clear();
    py.lights(lights);
    CHECK(lights.empty());
    // (Its last embers float on a little longer.)
    run(1.6);
    CHECK(!py.active());
}

TEST_CASE("stagefx: a flame chase sweeps left to right a sixteenth apart, back on the next beat, eight sweeps") {
    Pyro py(4);
    const Stage st = stage();
    double beat = 0.97;
    auto run = [&](double seconds) {
        for (int i = 0; i < int(std::lround(seconds * 240)); ++i) {
            beat += 2.0 / 240.0;
            py.step(1.0 / 240.0, beat, 2.0, st);
        }
    };
    py.fire(PyroPattern::Chase);
    run(0.02);  // the beat line
    REQUIRE(py.shots() == kPyroJets);
    // Each jet opens a sixteenth (.125 s at 120 BPM) after the one on its left: four open before the next beat.
    run(0.43);
    std::vector<Flame> f;
    py.flames(f);
    REQUIRE(f.size() == 4);
    std::sort(f.begin(), f.end(), [](const Flame& a, const Flame& b) { return a.base.x < b.base.x; });
    for (std::size_t j = 1; j < f.size(); ++j) CHECK(f[j - 1].age - f[j].age == doctest::Approx(0.125).epsilon(0.02));
    CHECK(f[0].open == doctest::Approx(kPyroChaseShot));
    // The next beat: the next sweep, right to left (the rightmost jet's newest shot first).
    run(0.3);
    CHECK(py.shots() == 2 * kPyroJets);
    f.clear();
    py.flames(f);
    float rightNewest = 1e9f, leftNewest = 1e9f;
    for (const Flame& k : f) {
        if (k.base.x > 0.0f && k.base.x == py.jets().back().x) rightNewest = std::min(rightNewest, k.age);
        if (k.base.x == py.jets().front().x) leftNewest = std::min(leftNewest, k.age);
    }
    CHECK(rightNewest < leftNewest);
    run(4.0);
    CHECK(py.shots() == kPyroChaseSweeps * kPyroChaseRepeats * kPyroJets);
    run(3.0);
    CHECK(!py.active());
    // Its pattern twice when asked (the 2026-12-06 length): twice the sweeps.
    const int before = py.shots();
    py.fire(PyroPattern::Chase, kPyroShot, 2);
    run(8.0);
    CHECK(py.shots() - before == 2 * kPyroChaseSweeps * kPyroJets);
    run(3.0);
    CHECK(!py.active());
}

TEST_CASE("stagefx: a flame wave fires all six, outer, middle, inner, all six, inner, middle, outer, repeated if asked") {
    Pyro py(6);
    const Stage st = stage();
    double beat = 0.97;
    // Which jets open on each beat (bit j: jet j, left to right): the shots fired since the last look, by jet.
    std::vector<std::uint8_t> steps;
    auto run = [&](double seconds) {
        for (int i = 0; i < int(std::lround(seconds * 240)); ++i) {
            const int before = py.shots();
            beat += 2.0 / 240.0;
            py.step(1.0 / 240.0, beat, 2.0, st);
            if (py.shots() == before) continue;
            std::vector<Flame> f;
            py.flames(f);
            std::uint8_t m = 0;
            for (const Flame& k : f)
                if (k.age < 0.01f) {
                    CHECK(k.open == doctest::Approx(kPyroWaveShot));
                    for (int j = 0; j < kPyroJets; ++j)
                        if (k.base.x == py.jets()[std::size_t(j)].x) m |= std::uint8_t(1u << j);
                }
            steps.push_back(m);
        }
    };
    py.fire(PyroPattern::Wave);
    run(9.0);  // eighteen beats at 120 BPM
    REQUIRE(steps.size() == kPyroWave.size() * kPyroWaveRepeats);
    for (std::size_t i = 0; i < steps.size(); ++i) CHECK(int(steps[i]) == int(kPyroWave[i % kPyroWave.size()]));
    CHECK(steps[0] == 0x3f);  // all six
    CHECK(steps[1] == 0x21);  // the outer pair
    CHECK(steps[3] == 0x0c);  // the inner pair
    CHECK(py.shots() == kPyroWaveRepeats * (6 + 2 + 2 + 2 + 6 + 2 + 2 + 2));
    run(3.0);
    CHECK(!py.active());
    // Called off with the dance floor mid-wave: no more steps.
    py.fire(PyroPattern::Wave);
    run(0.3);
    const int shots = py.shots();
    py.clear();
    run(3.0);
    CHECK(py.shots() == shots);
    CHECK(!py.active());
    // Twice when asked (the 2026-12-06 length): sixteen steps, the pattern over again.
    steps.clear();
    py.fire(PyroPattern::Wave, kPyroShot, 2);
    run(9.0);
    REQUIRE(steps.size() == 2 * kPyroWave.size());
    for (std::size_t i = 0; i < steps.size(); ++i) CHECK(int(steps[i]) == int(kPyroWave[i % kPyroWave.size()]));
    run(3.0);
    CHECK(!py.active());
}

TEST_CASE("stagefx: flame pyro throws embers up out of the fire, over the jets; they rise, cool and are gone") {
    Pyro py(5);
    const Stage st = stage();
    double beat = 0.98;
    auto run = [&](double seconds) {
        for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
            beat += 2.0 / 60.0;
            py.step(1.0 / 60.0, beat, 2.0, st);
        }
    };
    CHECK(py.embers() == 0);
    py.fire();
    run(0.3);
    REQUIRE(py.embers() > 20);
    std::vector<Streak> s;
    py.streaks(s);
    REQUIRE(s.size() == py.embers());
    // Sparks, warm, over the jets (between the outer two, above the floor), mostly going up.
    float minX = 1e9f, maxX = -1e9f;
    for (const auto& j : py.jets()) {
        minX = std::min(minX, j.x);
        maxX = std::max(maxX, j.x);
    }
    int rising = 0;
    for (const Streak& k : s) {
        CHECK(k.kind == Streak::Spark);
        CHECK(k.color.r >= k.color.g);
        CHECK(k.color.g >= k.color.b);
        CHECK(k.b.y > 0.0f);
        CHECK(k.b.x > minX - 0.8f);
        CHECK(k.b.x < maxX + 0.8f);
        if (k.b.y > k.a.y) ++rising;
    }
    CHECK(rising > int(s.size()) * 9 / 10);
    // More as the fire lets go, then none: after the fire and the last ember, nothing left (and not active).
    const std::size_t burning = py.embers();
    run(0.25);
    CHECK(py.embers() > burning);
    run(3.0);
    CHECK(py.embers() == 0);
    CHECK(!py.active());
    s.clear();
    py.streaks(s);
    CHECK(s.empty());
    CHECK(int(burning) < kMaxEmbers);
}

TEST_CASE("stagefx: flame pyro called off with the dance floor: a shot waiting for its beat never fires") {
    Pyro py(5);
    const Stage st = stage();
    double beat = 2.5;
    py.fire();
    py.step(1.0 / 60.0, beat, 2.0, st);
    py.clear();
    for (int i = 0; i < 120; ++i) {
        beat += 2.0 / 60.0;
        py.step(1.0 / 60.0, beat, 2.0, st);
    }
    CHECK(py.shots() == 0);
    CHECK(!py.active());
    // A longer shot (pyro SECONDS) holds its column that long.
    py.fire(PyroPattern::Shot, 1.5);
    for (int i = 0; i < 60; ++i) {
        beat += 2.0 / 60.0;
        py.step(1.0 / 60.0, beat, 2.0, st);
    }
    std::vector<Flame> f;
    py.flames(f);
    REQUIRE(!f.empty());
    CHECK(f[0].open == doctest::Approx(1.5f));
}

// ---- drop looks (reforce.Dancer.DropLooks; Peter 2026-12-05: flames never with the CO2 or the sparks, chases now and
// then, one look at random each drop)
TEST_CASE("stagefx: drop looks parse, print, and pick one at random, never the last twice running") {
    CHECK(parseDropLooks("none") == 0u);
    CHECK(parseDropLooks("all") == kAllDropLooks);
    CHECK(parseDropLooks("co2sparks") == kDefaultDropLooks);
    // The prism was a look until 2026-12-06 (the Lasers card's Prism now): skipped in a saved list.
    CHECK(parseDropLooks("co2sparks,prism") == kDefaultDropLooks);
    CHECK(parseDropLooks("prism") == 0u);
    CHECK(parseDropLooks(" CO2Chase , flamechase") == ((1u << int(DropLook::Co2Chase)) | (1u << int(DropLook::FlameChase))));
    CHECK_FALSE(parseDropLooks("co2,lava").has_value());
    CHECK_FALSE(parseDropLooks("").has_value());
    CHECK(dropLooksText(0) == "none");
    CHECK(dropLooksText(kAllDropLooks) == "co2sparks,co2chase,flames,flamechase,flamewave");
    CHECK(parseDropLooks("prism, co2, sparks, flames") == (1u << int(DropLook::Flames)));
    for (std::uint32_t m = 0; m <= kAllDropLooks; ++m) CHECK(parseDropLooks(dropLooksText(m)) == m);

    std::uint32_t rng = 7;
    CHECK(pickDropLook(0, -1, rng) == -1);
    // One ticked: always that one (also right after itself).
    const std::uint32_t flames = 1u << int(DropLook::Flames);
    for (int i = 0; i < 10; ++i) CHECK(pickDropLook(flames, int(DropLook::Flames), rng) == int(DropLook::Flames));
    // Several: only ticked ones, never the one before, and each of them comes up.
    const std::uint32_t some = (1u << int(DropLook::Co2Sparks)) | (1u << int(DropLook::Co2Chase)) | (1u << int(DropLook::FlameChase));
    int last = -1;
    std::set<int> seen;
    for (int i = 0; i < 300; ++i) {
        const int l = pickDropLook(some, last, rng);
        REQUIRE(l >= 0);
        CHECK(((some >> l) & 1u) == 1u);
        CHECK(l != last);
        seen.insert(l);
        last = l;
    }
    CHECK(seen.size() == 3);
    // Roughly even (equal odds): each of three about a third of the time.
    int counts[kDropLookCount] = {};
    for (int i = 0; i < 3000; ++i) ++counts[pickDropLook(some, -1, rng)];
    for (int l : {int(DropLook::Co2Sparks), int(DropLook::Co2Chase), int(DropLook::FlameChase)}) {
        CHECK(counts[l] > 800);
        CHECK(counts[l] < 1200);
    }
}

// Flames on drops (Peter 2026-12-07: "a fixed chance ... 1 in 3 drops"), on top of the CO2 look.
TEST_CASE("stagefx: flames on drops off, 1 in 3 never twice running, or every drop") {
    CHECK(parseDropFlames("off") == DropFlames::Off);
    CHECK(parseDropFlames(" Sometimes ") == DropFlames::Sometimes);
    CHECK(parseDropFlames("every") == DropFlames::Every);
    CHECK_FALSE(parseDropFlames("often").has_value());
    for (DropFlames f : {DropFlames::Off, DropFlames::Sometimes, DropFlames::Every})
        CHECK(parseDropFlames(dropFlamesName(f)) == f);
    CHECK((kCo2DropLooks | kFlameDropLooks) == kAllDropLooks);
    CHECK((kCo2DropLooks & kFlameDropLooks) == 0u);
    std::uint32_t rng = 11;
    bool last = false;
    int fired = 0;
    for (int i = 0; i < 3000; ++i) {
        CHECK_FALSE(dropFlamesFire(DropFlames::Off, last, rng));
        CHECK(dropFlamesFire(DropFlames::Every, true, rng));
        const bool now = dropFlamesFire(DropFlames::Sometimes, last, rng);
        CHECK_FALSE((now && last));
        fired += now;
        last = now;
    }
    CHECK(fired > 900);  // about 1000
    CHECK(fired < 1100);
}

// ---- lasers through a prism (Peter 2026-12-05: "Your stage lasers could hit a big diamond above the dancers and fan
// out into rainbow beams")
namespace {
// 120 BPM from beat `beat` (updated): steps `seconds` at 60 fps, the build at `build`.
void runPrism(Prism& p, double& beat, double seconds, double build = 0.0, bool ball = false) {
    for (int i = 0; i < int(std::lround(seconds * 60)); ++i) {
        beat += 2.0 / 60.0;
        p.step(1.0 / 60.0, beat, 2.0, build, stage(), ball);
    }
}
int lasers(const std::vector<Streak>& v) {
    return int(std::count_if(v.begin(), v.end(), [](const Streak& s) { return s.kind == Streak::Laser; }));
}
bool whiteish(const dance::Rgb& c) { return std::min({c.r, c.g, c.b}) > 0.8f; }
}  // namespace

TEST_CASE("stagefx: the spectrum runs red to violet") {
    const dance::Rgb red = spectral(0.0f), green = spectral(0.5f), violet = spectral(1.0f);
    CHECK(red.r > 0.9f);
    CHECK(red.g < 0.2f);
    CHECK(red.b < 0.2f);
    CHECK(green.g > 0.9f);
    CHECK(green.r < 0.5f);
    CHECK(violet.b > 0.9f);
    CHECK(violet.r > 0.4f);
    CHECK(violet.g < 0.3f);
    // Junk stays in range.
    const dance::Rgb j = spectral(std::nanf(""));
    CHECK(j.r == doctest::Approx(red.r));
    CHECK(spectral(3.0f).b == doctest::Approx(violet.b));
}

TEST_CASE("stagefx: the prism comes down and turns, quiet; a drop fires rainbow fans from it; it fades out after") {
    Prism p;
    double beat = 0.5;
    runPrism(p, beat, 1.0);
    CHECK_FALSE(p.active());
    p.set(true);
    runPrism(p, beat, 3.5);
    REQUIRE(p.active());
    const PrismGem g = p.gem();
    CHECK(g.opacity == doctest::Approx(1.0f));
    CHECK(g.center.y > 1.6f);       // over the dancers' heads ...
    CHECK(g.center.y < stage().ceiling);  // ... in the picture
    CHECK(g.center.z == doctest::Approx(kPrismZ));
    CHECK(g.flare < 0.2f);
    // Quiet: turning (a turn every kPrismTurnBeats), no beams.
    std::vector<Streak> v;
    p.streaks(stage(), v);
    CHECK(lasers(v) == 0);
    {
        const float a = p.gem().spin;
        runPrism(p, beat, 1.0);  // two beats: an eighth of a turn
        float d = p.gem().spin - a;
        if (d < 0) d += 2.0f * 3.14159265f;
        CHECK(d == doctest::Approx(2.0 * 3.14159265 / 8.0).epsilon(0.05));
    }
    // The drop: white beams in from every source, kPrismBundles fans of kPrismColors out, the diamond lit.
    p.fire();
    runPrism(p, beat, 0.1);
    CHECK(p.firing());
    CHECK(p.fired() == 1);
    CHECK(p.blaze() > 0.7f);
    CHECK(p.gem().flare > 0.5f);
    v.clear();
    p.streaks(stage(), v);
    CHECK(lasers(v) == kPrismSources + kPrismBundles * kPrismColors);
    int in = 0;
    std::set<int> hues;
    const V3 c = p.gem().center;
    for (const Streak& s : v) {
        if (s.kind != Streak::Laser) continue;
        if (whiteish(s.color)) {
            // In: ends at the diamond.
            ++in;
            CHECK(dance::length(s.b - c) < 0.7f * kPrismRadius);
        } else {
            // Out: from the diamond, in a color of the spectrum.
            CHECK(dance::length(s.a - c) < kPrismRadius);
            hues.insert(int(std::lround(std::atan2(s.color.b - s.color.g, s.color.r - s.color.g) * 4.0)));
        }
    }
    CHECK(in == kPrismSources);
    CHECK(hues.size() >= 5);  // red to violet
    // Its light on the stage.
    std::vector<SparkLight> l;
    p.lights(l);
    REQUIRE(l.size() == 1);
    CHECK(l[0].level > 0.8f);
    // The drop spins it up: a beat now turns it further than a beat quiet did.
    {
        const float a = p.gem().spin;
        runPrism(p, beat, 0.5);
        float d = p.gem().spin - a;
        if (d < 0) d += 2.0f * 3.14159265f;
        CHECK(d > 2.0 * 3.14159265 / kPrismTurnBeats * 2.0);
    }
    // The fans sweep as it turns: an outgoing beam's end moves.
    {
        std::vector<Streak> a, b;
        p.streaks(stage(), a);
        runPrism(p, beat, 0.25);
        p.streaks(stage(), b);
        auto beams = [](const std::vector<Streak>& v) {
            std::vector<Streak> o;
            for (const Streak& s : v)
                if (s.kind == Streak::Laser && !whiteish(s.color)) o.push_back(s);
            return o;
        };
        const auto oa = beams(a), ob = beams(b);
        REQUIRE(oa.size() == ob.size());
        float moved = 0;
        for (std::size_t i = 0; i < oa.size(); ++i) moved = std::max(moved, dance::length(oa[i].b - ob[i].b));
        CHECK(moved > 0.2f);
    }
    // Full through kPrismFullBeats, gone by kPrismBeats; the diamond stays (on).
    runPrism(p, beat, (kPrismFullBeats - 2.0) / 2.0);
    CHECK(p.blaze() > 0.6f);
    runPrism(p, beat, (kPrismBeats - kPrismFullBeats + 1.0) / 2.0);
    CHECK_FALSE(p.firing());
    runPrism(p, beat, 0.5);
    CHECK(p.blaze() == 0.0f);
    v.clear();
    p.streaks(stage(), v);
    CHECK(lasers(v) == 0);
    CHECK(p.gem().opacity == doctest::Approx(1.0f));
    // Off: back up and gone.
    p.set(false);
    runPrism(p, beat, 3.0);
    CHECK_FALSE(p.active());
}

TEST_CASE("stagefx: the prism look alone drops it in on the drop and takes it back up after the moment") {
    Prism p;
    double beat = 0.5;
    runPrism(p, beat, 0.5);
    p.fire();
    runPrism(p, beat, 0.5);
    CHECK(p.firing());
    CHECK(p.gem().opacity == doctest::Approx(1.0f));
    const float hung = p.gem().center.y;
    CHECK(hung < stage().ceiling);
    runPrism(p, beat, kPrismBeats / 2.0 + 0.2);
    CHECK_FALSE(p.firing());
    runPrism(p, beat, 3.0);
    CHECK_FALSE(p.active());
    // With the mirror ball up it hangs to one side.
    Prism q;
    q.set(true);
    runPrism(q, beat, 4.0, 0.0, true);
    CHECK(q.gem().center.x > 0.5f);
    // Gone with the dance floor: a moment cut short, back up.
    q.fire();
    runPrism(q, beat, 0.2);
    q.clear();
    runPrism(q, beat, 3.0);
    CHECK_FALSE(q.active());
}

TEST_CASE("stagefx: through a build one beam hunts for the prism and finds it at the top") {
    Prism p;
    double beat = 0.5;
    p.set(true);
    runPrism(p, beat, 3.5);
    std::vector<Streak> v;
    runPrism(p, beat, 1.0, 0.4);
    p.streaks(stage(), v);
    CHECK(lasers(v) == 1);  // hunting: one beam, not yet on it
    const V3 c = p.gem().center;
    {
        const auto it = std::find_if(v.begin(), v.end(), [](const Streak& s) { return s.kind == Streak::Laser; });
        REQUIRE(it != v.end());
        CHECK(whiteish(it->color));
        // Its line passes the diamond by more than its radius.
        const V3 d = dance::normalize(it->b - it->a), w = c - it->a;
        CHECK(dance::length(w - d * dance::dot(w, d)) > kPrismRadius);
    }
    // The top of the build: on it, a few faint fans leave it.
    runPrism(p, beat, 1.5, 1.0);
    v.clear();
    p.streaks(stage(), v);
    CHECK(lasers(v) == 1 + 3 * kPrismColors);
    CHECK(p.gem().flare > 0.3f);
    // The drop: the full moment (the build's beam gives way).
    p.fire();
    runPrism(p, beat, 0.2, 0.0);
    v.clear();
    p.streaks(stage(), v);
    CHECK(lasers(v) == kPrismSources + kPrismBundles * kPrismColors);
}
