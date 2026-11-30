// The floor's special moments (engine/StageFx.hpp): the mirror ball, low fog and CO2 jets.
//   - the ball comes down to its spot, the pin spots come on at a bar line (with a flash), it turns one turn per 64
//     beats, swings a little and settles; off: the spots go out on a beat, it goes back up and is gone
//   - fog rolls in and thins away; CO2 fires on the next beat (or at once just after one), a chase staggers the jets,
//     the jets close and fade and leave a little fog behind
//   - feet moving through the fog push it away and it fills back in; floor work sweeps it; determinism
#include <doctest/doctest.h>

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

TEST_CASE("stagefx: CO2 fires on the next beat, a chase staggers, jets close, fade and leave some fog") {
    Fog f;
    double beat = 10.4;  // mid-beat: waits for beat 11
    f.fireCo2();
    std::vector<JetView> jets;
    runFog(f, beat, 1.0 / 60.0);
    f.jets(jets);
    CHECK(jets.empty());
    CHECK(f.active());
    while (beat < 10.98) runFog(f, beat, 1.0 / 60.0);
    f.jets(jets);
    CHECK(jets.empty());
    runFog(f, beat, 2.0 / 60.0);
    f.jets(jets);
    REQUIRE(jets.size() == 6);
    CHECK(f.bursts() == 6);
    for (const JetView& j : jets) CHECK(j.ageOff < 0);
    // Four along the back in front of the wall, two at the front corners leaning in; left to right.
    for (std::size_t i = 1; i < jets.size(); ++i) CHECK(jets[i].x > jets[i - 1].x);
    CHECK(jets[0].tilt > 0);
    CHECK(jets[5].tilt < 0);
    CHECK(jets[1].z < -1.5f);
    runFog(f, beat, kJetSeconds);
    f.jets(jets);
    REQUIRE(!jets.empty());
    for (const JetView& j : jets) CHECK(j.ageOff >= 0);
    CHECK(f.linger() > 0.3f);  // what they left lies on the floor ...
    runFog(f, beat, 2.0);
    f.jets(jets);
    CHECK(jets.empty());
    CHECK(f.linger() > 0.1f);
    runFog(f, beat, 60.0);  // ... for a while
    CHECK(!f.active());

    // Pressed just after a beat: at once. A chase: one after another, a sixteenth (1/8 s at 120 BPM) apart.
    Fog g;
    double b2 = 20.05;
    g.fireCo2(true);
    runFog(g, b2, 1.0 / 60.0);
    g.jets(jets);
    REQUIRE(jets.size() == 1);
    runFog(g, b2, 0.13);
    g.jets(jets);
    CHECK(jets.size() == 2);
    runFog(g, b2, 0.5);
    g.jets(jets);
    CHECK(jets.size() == 6);
    CHECK(jets[0].ageOff >= 0);  // the first already closed (kJetChaseSeconds)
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

TEST_CASE("stagefx: fog cleared away with the dance floor thins in about 2 s, what CO2 left too; on again is normal") {
    Fog f;
    double beat = 0;
    f.set(true);
    f.fireCo2();
    runFog(f, beat, 10.0);
    CHECK(f.density() == 1.0f);
    CHECK(f.linger() > 0.1f);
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
    int lasers = 0, onSurface = 0;
    for (const Streak& k : s) {
        if (k.kind != Streak::Laser) continue;
        ++lasers;
        CHECK(k.color.g > 0.9f);
        CHECK(k.b.z <= stage().eyeZ - 2.5f + 1e-3f);  // never past the camera
        if (!k.fadeEnd) {
            ++onSurface;
            CHECK((std::fabs(k.b.y) < 1e-3f || std::fabs(k.b.z - stage().wallZ) < 1e-3f));
        }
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
    CHECK(laserColor("cycle", 0, 0).g != doctest::Approx(laserColor("cycle", 0, 4).g).epsilon(0.01));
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
            l.streaks(stage(), "cycle", s);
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
