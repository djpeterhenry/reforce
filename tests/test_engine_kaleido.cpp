// The kaleidoscope's settings and motion (engine/Kaleido, docs/kaleidoscope.md):
//   - Kind and Gem parse (and refuse junk); the settings are clamped
//   - the turn clicks on by Tick over each beat's first quarter and holds; a build turns it faster; a drop kicks it
//     round and bursts / flares; the pump swells on the beat
//   - without the clock it runs at 120 BPM from the start; the same at 30 and 144 fps; junk is safe
//   - the content scenes compile cleanly, follow the beat and evaluate to their settings
#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>

#include "engine/Kaleido.hpp"
#include "engine/ObjectBeat.hpp"
#include "engine/Solids.hpp"
#include "scene/SceneConfig.hpp"
#include "scene/SceneFile.hpp"
#include "scene/SceneType.hpp"

using namespace reforce::engine;
namespace ka = reforce::engine::kaleido;

namespace {

ka::Clock clockAt(double beat, double build = 0, double drop = 0) {
    ka::Clock c;
    c.on = true;
    c.beat = beat;
    c.build = build;
    c.drop = drop;
    return c;
}

double wrapDiff(double a, double b) {
    double d = std::fmod(a - b, 2 * M_PI);
    if (d > M_PI) d -= 2 * M_PI;
    if (d < -M_PI) d += 2 * M_PI;
    return d;
}

}  // namespace

TEST_CASE("kaleido: kinds, gems and clamped settings") {
    CHECK(ka::parseKind("") == ka::Kind::Mirror);
    CHECK(ka::parseKind(" Gem ") == ka::Kind::Gem);
    CHECK(ka::parseKind("mirror") == ka::Kind::Mirror);
    CHECK_FALSE(ka::parseKind("prism").has_value());
    CHECK(ka::parseGem("") == ka::Gem::Clear);
    CHECK(ka::parseGem("Diamond") == ka::Gem::Clear);
    CHECK(ka::parseGem("ruby") == ka::Gem::Ruby);
    CHECK(ka::parseGem("emerald") == ka::Gem::Emerald);
    CHECK_FALSE(ka::parseGem("opal").has_value());
    ka::Settings s;
    s.mirrors = 7;
    s.segs = 99;
    s.cut = -3;
    s = ka::clampSettings(s);
    CHECK(s.mirrors == 3);
    CHECK(s.segs == ka::kMaxSegs);
    CHECK(s.cut == ka::kMinCut);
}

TEST_CASE("kaleido: the turn clicks on the beat; a build turns it faster; a drop kicks, bursts and flares") {
    ka::Controls c;
    c.spin = 0;
    c.tick = 0.1;
    c.drift = 0;
    {
        ka::Player p({}, 0.0);
        const double a0 = p.step(0.0, clockAt(10.0), c).angle;
        const double aQ = p.step(0.125, clockAt(10.25), c).angle;  // a quarter beat on: the whole notch
        const double aH = p.step(0.25, clockAt(10.5), c).angle;    // and it holds
        CHECK(wrapDiff(aQ, a0) == doctest::Approx(0.1).epsilon(1e-6));
        CHECK(wrapDiff(aH, aQ) == doctest::Approx(0.0).epsilon(1e-9));
        const double aN = p.step(0.5, clockAt(11.25), c).angle;  // the next beat's notch
        CHECK(wrapDiff(aN, a0) == doctest::Approx(0.2).epsilon(1e-6));
        // The pump: full on the beat, settling over it.
        CHECK(p.step(0.5, clockAt(12.0), c).pump == doctest::Approx(1.0));
        CHECK(p.step(0.75, clockAt(12.5), c).pump < 0.2);
    }
    {
        // Spin only: a build (1) turns it three times as fast.
        ka::Controls s;
        s.spin = 0.5;
        s.tick = 0;
        s.drift = 0;
        ka::Player calm({}, 0.0), built({}, 0.0);
        double ac = 0, ab = 0;
        for (int i = 0; i <= 60; ++i) {
            ac = calm.step(i / 60.0, clockAt(i / 30.0), s).angle;
            ab = built.step(i / 60.0, clockAt(i / 30.0, 1.0), s).angle;
        }
        CHECK(ac == doctest::Approx(0.5).epsilon(1e-6));
        CHECK(ab == doctest::Approx(1.5).epsilon(1e-6));
        CHECK(built.frame().zoom > calm.frame().zoom * 1.2);  // and pushes in
    }
    {
        // A drop: kicked round by ~2.4 rad over ~1.5 s, the facets burst and the edges flare, fading with the drop.
        ka::Controls s;
        s.spin = 0;
        s.tick = 0;
        ka::Player p({}, 0.0);
        const double a0 = p.step(0.0, clockAt(0.0), s).angle;
        const ka::Frame f1 = p.step(1.0 / 60, clockAt(0.033, 0, 1.0), s);
        CHECK(f1.flare == doctest::Approx(1.0));
        CHECK(f1.burst == doctest::Approx(1.0));
        double a = 0;
        for (int i = 2; i <= 180; ++i) a = p.step(i / 60.0, clockAt(i / 30.0, 0, std::exp(-i / 120.0)), s).angle;
        CHECK(std::fabs(wrapDiff(a, a0)) == doctest::Approx(2.4).epsilon(0.03));
        CHECK(p.frame().flare < 0.25);
    }
}

TEST_CASE("kaleido: 120 BPM without the clock; the same at any frame rate; junk is safe") {
    ka::Controls c;
    ka::Settings st;
    st.seed = 5;
    auto run = [&](int fps) {
        ka::Player p(st, 2.0);
        for (int i = 0; i <= 10 * fps; ++i) p.step(2.0 + double(i) / fps, ka::Clock{}, c);
        return p.frame();
    };
    const ka::Frame a = run(30), b = run(144);
    CHECK(a.beat == doctest::Approx(20.0));
    CHECK(wrapDiff(a.angle, b.angle) == doctest::Approx(0.0).epsilon(1e-6));
    CHECK(a.cx == doctest::Approx(b.cx));
    CHECK(a.zoom == doctest::Approx(b.zoom));
    CHECK(std::fabs(a.cx) <= c.drift + 1e-9);
    // Junk: NaN / inf / huge times, beats and keys.
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    ka::Player p(st, 0.0);
    ka::Controls junk;
    junk.spin = nan;
    junk.tick = inf;
    junk.pump = -inf;
    junk.zoom = 1e300;
    junk.drift = nan;
    junk.burst = inf;
    for (double t : {0.0, nan, inf, 1e300, -5.0, 3.0})
        for (double beat : {0.0, nan, inf, 1e300, -1e300}) {
            ka::Clock k;
            k.on = true;
            k.beat = beat;
            k.build = nan;
            k.drop = inf;
            const ka::Frame& f = p.step(t, k, junk);
            CHECK(std::isfinite(f.angle));
            CHECK(std::isfinite(f.cx));
            CHECK(std::isfinite(f.cy));
            CHECK(std::isfinite(f.zoom));
            CHECK(f.zoom > 0);
            CHECK(std::isfinite(f.beat));
            CHECK(std::isfinite(f.flare));
            CHECK(std::isfinite(f.burst));
        }
}

TEST_CASE("kaleido: the content scenes") {
    namespace fs = std::filesystem;
    const fs::path pkg = fs::path(REFORCE_SOURCE_DIR) / "content/Packages/reforce.Solid.package";
    struct Want {
        const char* name;
        ka::Kind kind;
        int mirrors;
        ka::Gem gem;
        double size;
    };
    for (const Want w : {Want{"Kaleidoscope Mirror", ka::Kind::Mirror, 2, ka::Gem::Clear, 0.0},
                         Want{"Kaleidoscope Triangle", ka::Kind::Mirror, 3, ka::Gem::Clear, 0.0}}) {
        CAPTURE(w.name);
        std::ifstream in(pkg / (std::string(w.name) + ".txt"));
        REQUIRE(in);
        std::stringstream ss;
        ss << in.rdbuf();
        auto file = reforce::scene::parseSceneText(ss.str(), w.name);
        auto cfg = std::make_shared<reforce::scene::CompiledConfig>(
            reforce::scene::compileConfig(file, reforce::scene::SceneType::Solid));
        for (const auto& d : cfg->diags.items()) {
            CAPTURE(d.message);
            CHECK(false);
        }
        REQUIRE(solidMesh(*cfg) == MeshKind::Kaleido);
        CHECK(objectFollowsBeat(reforce::scene::SceneType::Solid, *cfg));
        reforce::scene::Environment env;
        env.seed = 9;
        SolidRun r(cfg, env, w.name, MeshKind::Kaleido, 0.0, 1.0, 60.0, nullptr);
        CHECK(r.kaleidoError().empty());
        CHECK(r.kaleidoSettings().kind == w.kind);
        CHECK(r.kaleidoSettings().gem == w.gem);
        if (w.kind == ka::Kind::Mirror) CHECK(r.kaleidoSettings().mirrors == w.mirrors);
        SpriteAudio a;
        a.sync.on = 1;
        double lastAngle = 0;
        for (int i = 0; i <= 240; ++i) {
            a.sync.beat = i / 30.0;
            const SolidSpec sp = r.evaluate(i / 60.0, a);
            REQUIRE(sp.mesh == MeshKind::Kaleido);
            CHECK(sp.kaleidoLook.size == doctest::Approx(w.size));
            CHECK(sp.kaleidoLook.kind == w.kind);
            CHECK(std::isfinite(sp.kaleido.angle));
            lastAngle = sp.kaleido.angle;
            if (i == 240) CHECK(sp.kaleidoLook.opacity == doctest::Approx(1.0));
        }
        CHECK(lastAngle != 0.0);  // it turns
    }
}
