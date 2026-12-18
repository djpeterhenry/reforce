// MilkDrop preset evaluation (milk/Preset, milk/MilkAudio): base values, per-frame and per-pixel code, the warp mesh,
// q/t variables flowing into waves and shapes, draw lists, composite values.
#include <algorithm>
#include <doctest/doctest.h>

#include <cmath>
#include <string>

#include "milk/MilkAudio.hpp"
#include "milk/Preset.hpp"

using namespace reforce::milk;

namespace {

FrameInput input(double t = 0.0) {
    FrameInput in;
    in.time = t;
    in.width = 640;
    in.height = 480;
    in.meshX = 8;
    in.meshY = 6;
    return in;
}

// The warp's source coordinate at the mesh vertex (i, j).
std::pair<float, float> uvAt(const FrameOut& o, int i, int j) {
    const auto k = (std::size_t(j) * std::size_t(o.meshX + 1) + std::size_t(i)) * 2;
    return {o.warpUV[k], o.warpUV[k + 1]};
}

}  // namespace

TEST_CASE("milk preset: base values and the identity warp") {
    const PresetFile f = PresetFile::parse("[preset00]\nzoom=1\nrot=0\nwarp=0\nfDecay=0.9\nfGammaAdj=1.5\n");
    Preset p(f);
    FrameOut o;
    p.frame(input(), o);
    CHECK(o.decay == doctest::Approx(229.0f / 255.0f));  // MilkDrop: an 8-bit color, (int)(0.9 * 255) = 229
    FrameInput pm = input();
    pm.projectMDecay = true;
    p.frame(pm, o);
    CHECK(o.decay == doctest::Approx(0.9f));
    // decay above 1: MilkDrop wraps it to dark (256/255 -> 0), the fix (default) caps it at 1
    const PresetFile over = PresetFile::parse("[preset00]\nfDecay=1.01\n");
    Preset po(over);
    po.frame(input(), o);
    CHECK(o.decay == doctest::Approx(1.0f));
    FrameInput md = input();
    md.fixedDecay = false;
    po.frame(md, o);
    CHECK(o.decay == doctest::Approx(1.0f / 255.0f));  // (int)(1.01 * 255) = 257, & 255 = 1
    p.frame(input(), o);
    CHECK(o.comp.gamma == doctest::Approx(1.5f));
    CHECK(o.meshX == 8);
    CHECK(o.warpUV.size() == 9 * 7 * 2);
    // zoom 1, no rotation, no warp: every vertex samples where it is (image space, y down)
    for (int j = 0; j <= 6; ++j) {
        for (int i = 0; i <= 8; ++i) {
            auto [u, v] = uvAt(o, i, j);
            CHECK(u == doctest::Approx(float(i) / 8.0f));
            CHECK(v == doctest::Approx(float(j) / 6.0f));
        }
    }
}

TEST_CASE("milk preset: zoom, translation and per-pixel code") {
    SUBCASE("zoom in samples closer to the center") {
        Preset p(PresetFile::parse("zoom=2\nwarp=0\n"));
        FrameOut o;
        p.frame(input(), o);
        auto [u, v] = uvAt(o, 0, 0);
        CHECK(u == doctest::Approx(0.25f));
        CHECK(v == doctest::Approx(0.25f));
    }
    SUBCASE("dy > 0 moves the picture down: it samples from above") {
        Preset p(PresetFile::parse("warp=0\nper_frame_1=dy = 0.1;\n"));
        FrameOut o;
        p.frame(input(), o);
        auto [u, v] = uvAt(o, 4, 3);
        CHECK(u == doctest::Approx(0.5f));
        CHECK(v == doctest::Approx(0.5f - 0.1f / 0.75f));  // in aspect-corrected units (640 x 480: y is 0.75)
    }
    SUBCASE("per-pixel code sees x/y (y down) and changes the motion per vertex") {
        Preset p(PresetFile::parse("warp=0\nper_pixel_1=dx = if(below(y, 0.5), 0.1, 0);\n"));
        FrameOut o;
        p.frame(input(), o);
        CHECK(uvAt(o, 4, 0).first == doctest::Approx(0.4f));  // top row moved
        CHECK(uvAt(o, 4, 6).first == doctest::Approx(0.5f));  // bottom row not
    }
}

TEST_CASE("milk preset: per-frame state resets, user variables persist, q values flow") {
    const PresetFile f = PresetFile::parse(
        "warp=0\n"
        "per_frame_init_1=count = 10; q1 = 5;\n"
        "per_frame_1=count = count + 1; zoom = zoom + 0.5; q2 = count; q1 = q1 + 1;\n"
        "per_pixel_1=dx = q2 * 0;\n");
    Preset p(f);
    FrameOut o;
    p.frame(input(0.0), o);
    CHECK(o.q[0] == 6);   // q1 starts each frame at its value after the init code
    CHECK(o.q[1] == 11);
    p.frame(input(0.1), o);
    CHECK(o.q[0] == 6);   // not 7
    CHECK(o.q[1] == 12);  // user variables carry over
    auto [u, v] = uvAt(o, 0, 0);
    CHECK(u == doctest::Approx(0.5f - 0.5f / 1.5f));  // zoom reset to 1 then + 0.5, not accumulating
}

TEST_CASE("milk preset: borders, darken center, shapes and custom waves draw") {
    const PresetFile f = PresetFile::parse(
        "ob_size=0.1\nob_a=1\nob_r=1\nbDarkenCenter=1\nfWaveAlpha=0\n"
        "shapecode_0_enabled=1\nshapecode_0_sides=5\nshapecode_0_num_inst=3\nshapecode_0_additive=1\n"
        "shape_0_per_frame1=x = 0.2 + 0.3 * instance; t1 = t1 + 1;\n"
        "shape_0_init1=t1 = 4;\n"
        "wavecode_0_enabled=1\nwavecode_0_samples=100\n"
        "wave_0_per_point1=x = sample; y = 0.5; r = q1;\n"
        "per_frame_1=q1 = 0.25;\n");
    Preset p(f);
    FrameOut o;
    FrameInput in = input();
    in.fixedColors = false;  // MilkDrop's 8-bit colors
    p.frame(in, o);
    REQUIRE_FALSE(o.draws.calls.empty());
    int tris = 0, strips = 0;
    for (const DrawCall& c : o.draws.calls) {
        if (c.prim == Prim::Triangles) tris += int(c.count) / 3;
        if (c.prim == Prim::LineStrip) {
            ++strips;
            CHECK(c.count == 199);  // 100 points smoothed to 2n - 1
            const DrawVertex& v0 = o.draws.verts[c.first];
            CHECK(v0.r == doctest::Approx(63.0f / 255.0f));  // q1 = 0.25 reached the per-point code (8 bits, truncated)
            CHECK(v0.x == doctest::Approx(-1.0f * (640.0f / 640.0f)));  // x = 0 -> left edge
            CHECK(v0.y == doctest::Approx(0.0f));
        }
    }
    CHECK(tris == 3 * 5 + 4 + 8);  // 3 pentagons, the darken-center diamond, one border ring
    CHECK(strips == 1);
    CHECK(p.diagnostics().empty());
}

TEST_CASE("milk preset: shapes' y is up, the warp's y is down") {
    const PresetFile f = PresetFile::parse(
        "fWaveAlpha=0\nshapecode_0_enabled=1\nshapecode_0_y=0.9\nshapecode_0_rad=0.01\n");
    Preset p(f);
    FrameOut o;
    p.frame(input(), o);
    REQUIRE(!o.draws.verts.empty());
    CHECK(o.draws.verts[0].y == doctest::Approx(-0.8f));  // near the top: clip y down is negative
}

TEST_CASE("milk preset: code that fails to compile is reported and skipped") {
    Preset p(PresetFile::parse("per_frame_1=zoom = (1;\nper_pixel_1=rot = 0.1;\n"));
    FrameOut o;
    p.frame(input(), o);
    REQUIRE(p.diagnostics().size() == 1);
    CHECK(p.diagnostics()[0].find("per_frame_") == 0);
}

TEST_CASE("milk preset: shader presets are detected") {
    Preset p(PresetFile::parse("MILKDROP_PRESET_VERSION=201\nPSVERSION_WARP=2\nPSVERSION_COMP=0\n"
                               "warp_1=`shader_body\nwarp_2=`{ ret = 0; }\ncomp_1=`shader_body{}\n"));
    CHECK(p.hasWarpShader());
    CHECK_FALSE(p.hasCompShader());  // PSVERSION_COMP=0 ignores the comp code
    CHECK(p.warpShader() == "shader_body\n{ ret = 0; }\n");
}

TEST_CASE("milk audio: loudness is relative to its long average (projectM's analysis)") {
    MilkAudio a;
    a.setProjectM(true);
    std::vector<float> buf(735);
    for (int f = 0; f < 200; ++f) {
        for (std::size_t i = 0; i < buf.size(); ++i) buf[i] = 0.3f * std::sin(float(f * 735 + int(i)) * 0.02f);
        a.pushMono(buf.data(), buf.size());
        a.update(1.0 / 60.0);
    }
    CHECK(a.data().bass == doctest::Approx(1.0f).epsilon(0.15));  // a steady tone is "normal"
    for (std::size_t i = 0; i < buf.size(); ++i) buf[i] *= 3.0f;
    a.pushMono(buf.data(), buf.size());
    a.update(1.0 / 60.0);
    CHECK(a.data().bass > 2.0f);  // a sudden louder frame
    CHECK(a.data().bassAtt < a.data().bass);
    CHECK(std::fabs(a.data().waveL[575]) <= 128.0f * 0.9f + 1e-3f);
}

TEST_CASE("milk audio: MilkDrop's analysis") {
    // The left channel after the alignment, unsmoothed: a pure low tone reads unevenly frame to frame (the aligned
    // window's phase changes), as in MilkDrop, but averages out to normal, and the right channel is not heard.
    MilkAudio a;
    a.setFixed(false);
    std::vector<float> buf(735 * 2);
    auto feed = [&](int f, float left, float right) {
        for (std::size_t i = 0; i < 735; ++i) {
            const float x = std::sin(float(f * 735 + int(i)) * 0.02f);
            buf[2 * i] = left * x;
            buf[2 * i + 1] = right * x;
        }
        a.pushStereo(buf.data(), 735);
        a.update(1.0 / 60.0);
    };
    double sum = 0;
    for (int f = 0; f < 300; ++f) {
        feed(f, 0.3f, 0.3f);
        if (f >= 240) sum += a.data().bass;
    }
    CHECK(sum / 60.0 == doctest::Approx(1.0).epsilon(0.2));
    sum = 0;
    for (int f = 300; f < 330; ++f) {
        feed(f, 0.9f, 0.3f);
        sum += a.data().bass;
    }
    CHECK(sum / 30.0 > 1.8);  // louder on the left
    MilkAudio b;
    b.setFixed(false);
    for (int f = 0; f < 300; ++f) {
        for (std::size_t i = 0; i < 735; ++i) {
            buf[2 * i] = 0.3f * std::sin(float(f * 735 + int(i)) * 0.02f);
            buf[2 * i + 1] = f >= 270 ? 3.0f * buf[2 * i] : buf[2 * i];
        }
        b.pushStereo(buf.data(), 735);
        b.update(1.0 / 60.0);
        if (f == 269) sum = b.data().bassAtt;
    }
    CHECK(b.data().bassAtt == doctest::Approx(sum).epsilon(0.3));  // louder on the right only: no change
}

TEST_CASE("milk audio: the fixed analysis (default)") {
    // Both channels, before the alignment: a steady tone reads steady, and louder on the right is heard.
    MilkAudio a;
    std::vector<float> buf(735 * 2);
    float lo = 10, hi = 0, before = 0;
    for (int f = 0; f < 300; ++f) {
        for (std::size_t i = 0; i < 735; ++i) {
            buf[2 * i] = 0.3f * std::sin(float(f * 735 + int(i)) * 0.02f);
            buf[2 * i + 1] = f >= 270 ? 3.0f * buf[2 * i] : buf[2 * i];
        }
        a.pushStereo(buf.data(), 735);
        a.update(1.0 / 60.0);
        if (f >= 200 && f < 270) lo = std::min(lo, a.data().bass), hi = std::max(hi, a.data().bass);
        if (f == 269) before = a.data().bassAtt;
    }
    CHECK(lo > 0.9f);
    CHECK(hi < 1.1f);
    CHECK(a.data().bassAtt > 1.6f * before);
}

TEST_CASE("milk preset: colors past 1 (the colors choice)") {
    const PresetFile f = PresetFile::parse("ob_size=0.1\nob_a=1\nob_r=1.2\nfWaveAlpha=0\n");
    Preset p(f);
    FrameOut o;
    p.frame(input(), o);
    REQUIRE_FALSE(o.draws.verts.empty());
    CHECK(o.draws.verts.back().r == doctest::Approx(1.0f));  // fixed (default): capped
    FrameInput md = input();
    md.fixedColors = false;
    p.frame(md, o);
    CHECK(o.draws.verts.back().r == doctest::Approx(50.0f / 255.0f));  // MilkDrop: (int)(1.2 * 255) = 306, & 255 = 50
}

TEST_CASE("milk preset: motion vectors show the motion at their spot (the vectors choice)") {
    // A vertical motion that grows down the screen. The fix (default) draws at each spot the motion there, pointing
    // to where the picture came from (the warp's uv); MilkDrop and projectM show the spot mirrored top to bottom.
    const PresetFile f = PresetFile::parse("[preset00]\nzoom=1\nwarp=0\nmv_a=1\nmv_l=5\nnMotionVectorsX=1.5\n"
                                           "nMotionVectorsY=2.5\nper_pixel_1=dy = -0.02 * (y + 0.2);\n");
    FrameOut o;
    auto lines = [&](bool fixed) {
        Preset p(f);
        FrameInput in = input();
        in.fixedVectors = fixed;
        p.frame(in, o);
        p.frame(in, o);
        std::vector<std::pair<float, float>> r;  // (start y, length y), clip y down
        for (std::size_t k = 0; k + 1 < o.preWarp.verts.size(); k += 2)
            r.emplace_back(o.preWarp.verts[k].y, o.preWarp.verts[k + 1].y - o.preWarp.verts[k].y);
        std::sort(r.begin(), r.end());
        return r;
    };
    const auto md = lines(false), fx = lines(true);
    REQUIRE(fx.size() == 2);
    REQUIRE(md.size() == 2);
    // the warp's v shift (uv - identity, v down) at a clip y, from the mesh (6 rows, row 0 at the top)
    auto dv = [&](float clipY) {
        const int j = std::clamp(int(std::lround((clipY + 1) * 0.5f * 6)), 0, 6);
        return uvAt(o, 4, j).second - float(j) / 6.0f;
    };
    for (int k = 0; k < 2; ++k) {
        CHECK((fx[std::size_t(k)].second > 0) == (dv(fx[std::size_t(k)].first) > 0));  // toward the source
    }
    CHECK(std::fabs(dv(fx[0].first)) != doctest::Approx(std::fabs(dv(fx[1].first))));  // the motion differs by row
    CHECK((std::fabs(fx[0].second) < std::fabs(fx[1].second)) == (std::fabs(dv(fx[0].first)) < std::fabs(dv(fx[1].first))));
    // MilkDrop: the top line shows the bottom's motion, upside down
    CHECK((md[0].second > 0) != (fx[0].second > 0));
}

TEST_CASE("milk preset: a warp shader's ang (the mesh choice)") {
    const PresetFile f = PresetFile::parse("[preset00]\nMILKDROP_PRESET_VERSION=201\nPSVERSION_WARP=2\n"
                                           "warp_1=`shader_body\nwarp_2=`{ ret = 0; }\n");
    Preset p(f);
    FrameOut o;
    auto angAt = [&](int i, int j) { return o.warpRadAng[(std::size_t(j) * std::size_t(o.meshX + 1) + std::size_t(i)) * 2 + 1]; };
    p.frame(input(), o);
    CHECK(o.milkdropMesh);
    CHECK(angAt(8, 0) > 0.1f);  // top right: counterclockwise from +x, as per-pixel code sees it
    CHECK(angAt(8, 6) < -0.1f);
    CHECK(angAt(0, 3) == doctest::Approx(3.14159265f));  // the seam (the pipeline gives the cells below -pi)
    FrameInput pm = input();
    pm.projectMMesh = true;
    p.frame(pm, o);
    CHECK_FALSE(o.milkdropMesh);
    CHECK(angAt(8, 0) < -0.1f);  // projectM: clockwise
    CHECK(angAt(0, 3) == doctest::Approx(3.14159265f));
}

TEST_CASE("milk preset: a NaN in the preset's variables goes back to 0 (nanReset)") {
    // As flexi - grind my glitch up: a running sum of (bass - mid) / (bass - mid), 0/0 = NaN with MilkDrop's math on a
    // frame with level audio, poisons the sum (and the q value from it) for good without the reset.
    const char* code = "[preset00]\nper_frame_1=s = s + (bass-mid)/(bass-mid);\nper_frame_2=q1 = s;\n";
    for (bool reset : {true, false}) {
        Preset p(PresetFile::parse(code));
        AudioData a;
        FrameOut o;
        for (int k = 0; k < 4; ++k) {
            FrameInput fi = input(k / 60.0);
            fi.nanReset = reset;
            a.bass = 1.0f;
            a.mid = k == 0 ? 1.0f : 0.5f;  // level on the first frame only
            fi.audio = &a;
            p.frame(fi, o);
        }
        if (reset) {
            CHECK(std::isfinite(o.q[0]));
            CHECK(o.q[0] == doctest::Approx(3.0));  // frames 2-4 count; frame 1's NaN went back to 0
        } else {
            CHECK(std::isnan(o.q[0]));  // MilkDrop: stuck
        }
    }
}
