// engine/ToonFlats (Peter 2026-12-19, a prototype): flat cartoon cutouts as dancers, locked to the beat.
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <map>
#include <vector>
#include <string>

#include "engine/Dancers.hpp"
#include "engine/ToonFlats.hpp"
#include "engine/Vip.hpp"

using namespace reforce::engine;
using toonflat::Clip;
using dance::V3;

namespace {
Clip clip(const std::string& name, float u, float d, int frames = 36, double beats = 4) {
    Clip c;
    c.name = name;
    c.atlas = "/nowhere/" + name + ".png";
    c.frames = frames;
    c.beats = beats;
    c.cols = 6;
    c.rows = (frames + 5) / 6;
    c.cellW = 200;
    c.cellH = 300;
    for (int i = 0; i < frames; ++i) c.cells.push_back(i);
    c.anchorX = 100;
    c.anchorY = 290;
    c.unitsPerPx = 1.0f / 280.0f;
    c.sceneU = u;
    c.sceneD = d;
    return c;
}
}  // namespace

TEST_CASE("toon flats: a clip's json parses; bad ones say why") {
    Clip c;
    const std::string ok = R"({"name":"dog","atlas":"dog_atlas.png","frames":4,"beats":4,"cols":2,"rows":1,
        "cell_w":100,"cell_h":120,"cells":[0,0,1,1],"anchor":[50,110],"height_px":100,"units_per_px":0.01,
        "scene":[0.48,0.95],"gang":false})";
    CHECK(toonflat::parseClip(ok, "/cut/dog", c) == "");
    CHECK(c.name == "dog");
    CHECK(c.atlas == "/cut/dog/dog_atlas.png");
    CHECK(c.frames == 4);
    CHECK(c.cells.size() == 4);
    CHECK(c.cells[2] == 1);
    CHECK(c.anchorY == doctest::Approx(110));
    CHECK(c.height() == doctest::Approx(1.2f));
    CHECK(c.sceneD == doctest::Approx(0.95f));
    CHECK(!c.inGang);
    CHECK(toonflat::parseClip("[]", "", c) != "");
    CHECK(toonflat::parseClip(R"({"atlas":"a.png","frames":0,"cell_w":1,"cell_h":1})", "", c) != "");
    CHECK(toonflat::parseClip(R"({"atlas":"a.png","frames":2,"cell_w":1,"cell_h":1,"cells":[0,5]})", "", c) != "");
    CHECK(toonflat::parseClip(R"({"atlas":"a.png","frames":2,"cell_w":1,"cell_h":1,"cells":[0]})", "", c) != "");
    CHECK(toonflat::parseClip(R"({"frames":2,"cell_w":1,"cell_h":1})", "", c) != "");
}

TEST_CASE("toon flats: the loop is locked to the bar, frame 0 on every downbeat at any tempo") {
    const Clip c = clip("kid", 0.5f, 0.5f);
    CHECK(toonflat::loopFrame(c, 0.0) == 0);
    CHECK(toonflat::loopFrame(c, 4.0) == 0);
    CHECK(toonflat::loopFrame(c, 400.0) == 0);
    CHECK(toonflat::loopFrame(c, 1.0) == 9);   // a beat is 9 of the 36 frames
    CHECK(toonflat::loopFrame(c, 2.0) == 18);
    CHECK(toonflat::loopFrame(c, 3.999) == 35);
    CHECK(toonflat::loopFrame(c, -1.0) == 27);  // before the first downbeat: the end of the loop before
    // At 120 and 128 BPM, rendered at 30 fps: the frame shown depends only on where in the bar the beat clock is; the
    // loop goes round once a bar, never skipping more than a beat's share of frames between video frames.
    for (const double bpm : {120.0, 128.0, 161.0}) {
        int wraps = 0, prev = -1;
        for (int f = 0; f < 30 * 16; ++f) {
            const double beat = f / 30.0 * bpm / 60.0;
            const int k = toonflat::loopFrame(c, beat);
            CHECK(k == toonflat::loopFrame(c, std::fmod(beat, 4.0)));
            if (prev >= 0) {
                if (k < prev) ++wraps;
                else CHECK(k - prev <= int(std::ceil(36.0 / 4.0 * bpm / 60.0 / 30.0)) + 1);
            }
            prev = k;
        }
        const double bars = 16.0 * bpm / 60.0 / 4.0;
        CHECK(wraps == int(std::floor(bars - 1e-9)));
    }
    // A two-bar clip: frame 0 on every other downbeat; a two-beat one twice a bar.
    const Clip two = clip("piano", 0.2f, 0.9f, 72, 8);
    CHECK(toonflat::loopFrame(two, 4.0) == 36);
    CHECK(toonflat::loopFrame(two, 8.0) == 0);
    const Clip half = clip("curly", 0.4f, 0.1f, 20, 2);
    CHECK(toonflat::loopFrame(half, 2.0) == 0);
    CHECK(toonflat::loopFrame(half, 1.0) == 10);
    CHECK(toonflat::loopFrame(half, std::nan("")) == 0);
}

TEST_CASE("toon flats: the gang stands where it stood in the scene, on the floor and in the frame") {
    const StageCamera cam = stageCamera(16.0 / 9.0);
    // Back left, front left, front middle (the bass, the piano, the dog).
    const V3 bass = toonflat::sceneSpot(cam, 0.15f, 0.45f);
    const V3 piano = toonflat::sceneSpot(cam, 0.2f, 0.9f);
    const V3 dog = toonflat::sceneSpot(cam, 0.48f, 1.0f);
    CHECK(bass.x < -0.5f);
    CHECK(piano.x < -0.5f);
    CHECK(std::fabs(dog.x) < 0.2f);
    CHECK(bass.z < piano.z);
    CHECK(dog.z == doctest::Approx(kFloorZMax));
    CHECK(toonflat::sceneSpot(cam, 0.5f, 0.0f).z == doctest::Approx(std::min(cam.floorBack, toonflat::kGangBackZ)));
    CHECK(toonflat::sceneSpot(cam, 0.5f, 0.0f).z > -2.0f);  // in front of the wall of visuals
    for (const float u : {0.0f, 1.0f})
        for (const float d : {0.0f, 1.0f}) {
            const V3 p = toonflat::sceneSpot(cam, u, d);
            CHECK(p.y == 0.0f);
            const V3 s = projectStage(cam, p);
            CHECK(s.x > 0.0f);
            CHECK(s.x < 1.0f);
            CHECK(s.y > 0.0f);
            CHECK(s.y < 1.0f);
        }
}

TEST_CASE("toon flats: the gang pops in staggered, back to front, feet on the floor, shadows; goes on off") {
    toonflat::Gang g;
    g.setClips({clip("bass", 0.15f, 0.45f), clip("piano", 0.2f, 0.9f), clip("dog", 0.48f, 1.0f),
                clip("marcher", 0.6f, 0.0f)});
    const StageCamera cam = stageCamera(16.0 / 9.0);
    std::vector<toonflat::Flat> out;
    std::vector<std::array<float, 4>> shadows;
    CHECK(!g.active());
    g.step(1.0 / 30, 0.0, cam, 1.0f, out, &shadows);
    CHECK(out.empty());
    CHECK(g.set(true) == 4);
    CHECK(g.wanted());
    // The back row first: after a frame only the marcher (furthest back) is on its way.
    g.step(1.0 / 30, 0.0, cam, 1.0f, out, &shadows);
    REQUIRE(out.size() == 1);
    CHECK(g.clips()[std::size_t(out[0].clip)].name == "marcher");
    for (int f = 0; f < 60; ++f) {
        shadows.clear();
        g.step(1.0 / 30, f / 30.0 * 2.0, cam, 1.0f, out, &shadows);
    }
    REQUIRE(out.size() == 4);
    CHECK(shadows.size() == 4);
    for (std::size_t i = 0; i < out.size(); ++i) {
        CHECK(out[i].feet.y == 0.0f);
        CHECK(out[i].alpha == doctest::Approx(1.0f));
        CHECK(out[i].height == doctest::Approx(300.0f / 280.0f));
        CHECK(out[i].anchorY == doctest::Approx(290.0f / 300.0f));
        CHECK(out[i].uv[0] >= 0.0f);
        CHECK(out[i].uv[2] <= 1.0f);
        if (i > 0) CHECK(out[i - 1].feet.z <= out[i].feet.z);
    }
    for (const auto& s : shadows) {
        CHECK(s[2] > 0.1f);
        CHECK(s[3] > 0.5f);
    }
    // Everyone on the same beat shows the same loop frame (the same cell, as all four clips are alike here).
    for (const auto& f : out) CHECK(f.uv[0] == doctest::Approx(out[0].uv[0]));
    // An extra loop (gang false) stays out of the gang, comes by name.
    {
        toonflat::Gang g2;
        std::vector<Clip> cs{clip("dog", 0.48f, 1.0f), clip("dogstand", 0.48f, 1.0f)};
        cs[1].inGang = false;
        g2.setClips(cs);
        CHECK(g2.set(true) == 1);
        CHECK(g2.set(true, {"dogstand"}) == 1);
    }
    // Only some by name; then off: gone within half a second.
    CHECK(g.set(true, {"dog", "nobody"}) == 1);
    for (int f = 0; f < 15; ++f) g.step(1.0 / 30, 0.0, cam, 1.0f, out, &shadows);
    REQUIRE(out.size() == 1);
    CHECK(g.clips()[std::size_t(out[0].clip)].name == "dog");
    CHECK(g.set(false) == 0);
    for (int f = 0; f < 15; ++f) g.step(1.0 / 30, 0.0, cam, 1.0f, out, &shadows);
    CHECK(out.empty());
    CHECK(!g.active());
}

TEST_CASE("toon flats: one by one (the panel's Each toon): on and off by name, the others left as they are") {
    using namespace reforce::engine::toonflat;
    Gang g;
    g.setClips({clip("bass", 0.15f, 0.45f), clip("piano", 0.2f, 0.9f), clip("dog", 0.48f, 1.0f)});
    CHECK(g.setOne("dog", true));
    CHECK(g.setOne("bass", true));
    CHECK(g.wantedNames() == std::vector<std::string>{"bass", "dog"});
    CHECK(g.setOne("dog", false));
    CHECK(g.wantedNames() == std::vector<std::string>{"bass"});
    CHECK_FALSE(g.setOne("nobody", true));
    CHECK(g.count() == 1);
    g.set(true);
    CHECK(g.count() == 3);
    g.set(false);
    CHECK_FALSE(g.wanted());
}

TEST_CASE("toon flats: the pop overshoots a little and lands at 1") {
    CHECK(toonflat::popScale(0.0f) == doctest::Approx(0.0f));
    CHECK(toonflat::popScale(1.0f) == doctest::Approx(1.0f));
    float most = 0;
    for (int i = 0; i <= 100; ++i) most = std::max(most, toonflat::popScale(i / 100.0f));
    CHECK(most > 1.05f);
    CHECK(most < 1.15f);
}

TEST_CASE("toon flats: never in the VIP corner (where it is or would come up); stepping aside smoothly as it grows") {
    using namespace reforce::engine;
    const StageCamera cam = stageCamera(16.0 / 9.0);
    toonflat::Gang g;
    // At the cartoon's piano, twin and dog spots: the front left and front middle.
    g.setClips({clip("piano", 0.22f, 0.93f), clip("twin", 0.44f, 0.62f), clip("dog", 0.48f, 1.0f), clip("bow", 0.94f, 0.27f)});
    g.set(true);
    std::vector<toonflat::Flat> out;
    auto inside = [&](float x1, float z0) {
        int n = 0;
        for (const auto& f : out) n += f.feet.x + f.solidL < x1 && f.feet.z > z0;  // (any of its drawing)
        return n;
    };
    vip::Area a = vip::area(cam, vip::kWidth);
    g.setKeepOut(a.x1, a.z0);
    for (int i = 0; i < 60; ++i) g.step(1.0 / 30, i / 15.0, cam, 1.0f, out);
    REQUIRE(out.size() == 4);
    CHECK(inside(a.x1 + 0.1f, a.z0 - 0.1f) == 0);
    // The VIP grows to its biggest: they step aside, at most 1 unit/s, and end up clear of it.
    a = vip::area(cam, vip::kWidthMax);
    g.setKeepOut(a.x1, a.z0);
    std::map<int, V3> prev;
    for (const auto& f : out) prev[f.clip] = f.feet;
    float most = 0;
    for (int i = 0; i < 150; ++i) {
        g.step(1.0 / 30, 4 + i / 15.0, cam, 1.0f, out);
        for (const auto& f : out) {
            most = std::max(most, std::hypot(f.feet.x - prev[f.clip].x, f.feet.z - prev[f.clip].z));
            prev[f.clip] = f.feet;
        }
    }
    CHECK(most <= 1.0f / 30 + 1e-4f);
    CHECK(inside(a.x1 + 0.1f, a.z0 - 0.1f) == 0);
}

TEST_CASE("toon flats: a performer's loops are either/or (the dog strumming, or with the guitar stood)") {
    using namespace reforce::engine::toonflat;
    Clip stand = clip("dogstand", 0.48f, 1.0f, 22, 2);
    stand.performer = "dog";
    stand.inGang = false;
    Gang g;
    g.setClips({clip("dog", 0.48f, 1.0f), stand, clip("bow", 0.94f, 0.27f)});
    CHECK(g.set(true) == 2);  // the gang: the dog's own loop, not the extra one
    CHECK(g.wantedNames() == std::vector<std::string>{"dog", "bow"});
    CHECK(g.setOne("dogstand", true));  // swaps
    CHECK(g.wantedNames() == std::vector<std::string>{"dogstand", "bow"});
    CHECK(g.setOne("dog", true));  // and back
    CHECK(g.wantedNames() == std::vector<std::string>{"dog", "bow"});
    const std::string json = R"({"name":"dogstand","atlas":"a.png","frames":2,"beats":2,"cols":2,"rows":1,"cell_w":10,
        "cell_h":10,"cells":[0,1],"performer":"dog"})";
    Clip parsed;
    CHECK(parseClip(json, "/x", parsed).empty());
    CHECK(parsed.who() == "dog");
}

TEST_CASE("toon flats: each carves out the room its drawing takes (every loop frame's solid columns)") {
    // Peter 2026-12-19: "make sure they each carve out the right amount of space so that the 3D dancers won't intersect
    // them". A 2-cell loop: cell 0 solid at columns 20..59, cell 1 at 50..179 (a bass reaching right); an unused cell 2
    // solid everywhere is left out.
    Clip c = clip("bass", 0.5f, 0.5f, 2);
    c.cells = {0, 1};
    c.rows = 1;
    c.cols = 3;
    const int w = c.cols * c.cellW, h = c.cellH;
    std::vector<std::uint8_t> rgba(std::size_t(w * h * 4), 0);
    auto fill = [&](int cell, int x0, int x1) {
        for (int y = 100; y < 200; ++y)
            for (int x = x0; x < x1; ++x) rgba[(std::size_t(y) * w + std::size_t(cell * c.cellW + x)) * 4 + 3] = 255;
    };
    fill(0, 20, 60);
    fill(1, 50, 180);
    fill(2, 0, 200);
    // Cell 1's foot: columns 90..109 in its bottom rows (the anchor's line at 290); cell 0 has none down there.
    for (int y = 280; y < 290; ++y)
        for (int x = 90; x < 110; ++x) rgba[(std::size_t(y) * w + std::size_t(c.cellW + x)) * 4 + 3] = 255;
    toonflat::measureSolid(c, rgba.data(), w, h);
    CHECK(c.solidX0 == doctest::Approx(20));
    CHECK(c.solidX1 == doctest::Approx(180));
    REQUIRE(c.footX0.size() == 3);
    CHECK(std::isnan(c.footX0[0]));
    CHECK(c.footX0[1] == doctest::Approx(90));
    CHECK(c.footX1[1] == doctest::Approx(110));
    // On the floor: from feet.x - 80 px to + 80 px (the anchor at 100), in stage units at full size.
    toonflat::Gang g;
    g.setClips({c});
    g.set(true);
    std::vector<toonflat::Flat> out;
    const StageCamera cam = stageCamera(16.0 / 9.0);
    for (int i = 0; i < 60; ++i) g.step(1.0 / 30, i / 15.0, cam, 1.5f, out);
    REQUIRE(out.size() == 1);
    CHECK(out[0].solidL == doctest::Approx(-80.0f / 280.0f * 1.5f).epsilon(0.01));
    CHECK(out[0].solidR == doctest::Approx(80.0f / 280.0f * 1.5f).epsilon(0.01));
}

TEST_CASE("toon flats: each stands at its own spot whoever else is out, out of the VIP corner without landing on another") {
    // Peter 2026-12-19: "When I add and remove Curly Girl the piano player moves ... I would think that they each
    // have a fixed spot independent of which ones are active."
    const StageCamera cam = stageCamera(16.0 / 9.0);
    auto spots = [&](const std::vector<std::string>& out, float vipWidth) {
        toonflat::Gang g;
        g.setClips({clip("piano", 0.22f, 0.93f), clip("dog", 0.48f, 1.0f), clip("curly", 0.25f, 0.2f),
                    clip("bass", 0.08f, 0.5f), clip("twin", 0.44f, 0.62f)});
        const vip::Area a = vip::area(cam, vipWidth);
        g.setKeepOut(a.x1, a.z0);
        g.set(true, out);
        std::vector<toonflat::Flat> flats;
        for (int i = 0; i < 90; ++i) g.step(1.0 / 30, i / 15.0, cam, 1.0f, flats);
        std::map<std::string, V3> at;
        for (const auto& f : flats) at[g.clips()[std::size_t(f.clip)].name] = f.feet;
        return at;
    };
    for (float w : {vip::kWidth, vip::kWidthMax}) {
        CAPTURE(w);
        const auto all = spots({}, w), some = spots({"piano", "dog"}, w), alone = spots({"piano"}, w);
        CHECK(all.at("piano").x == doctest::Approx(alone.at("piano").x));
        CHECK(all.at("piano").z == doctest::Approx(alone.at("piano").z));
        CHECK(all.at("piano").x == doctest::Approx(some.at("piano").x));
        CHECK(all.at("dog").x == doctest::Approx(some.at("dog").x));
        // Nobody's drawing much over another's at about the same depth (the clip's card: 200 px, 80 % solid).
        for (const auto& [n1, p1] : all)
            for (const auto& [n2, p2] : all)
                if (n1 < n2 && std::fabs(p1.z - p2.z) < 0.3f) {
                    CAPTURE(n1);
                    CAPTURE(n2);
                    CHECK(std::fabs(p1.x - p2.x) > 0.66f * 0.6f * 200.0f / 280.0f);
                }
    }
}
