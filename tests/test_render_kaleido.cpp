// The kaleidoscope (docs/kaleidoscope.md): render/KaleidoPipeline on the GPU, offscreen.
//   - two mirrors: each piece is the next one's mirror image (and two pieces on, the same), round the middle
//   - three mirrors: the picture repeats on the triangle lattice, and is mirrored in each triangle's edges
//   - the gem: the picture is broken up (not the frame as it was), the crown's edges are lighter lines; a ruby turns a
//     gray picture red; as a disc it leaves the frame outside it (past its shadow) as it was
//   - at opacity 0 nothing is drawn; a little opacity barely moves the picture (the fold eases in)
//   - junk looks and frames draw sanely
//   - cost at 1920x1080 (mirror, triangles, gem, ruby disc); no render-thread allocations
//   - preview images (REFORCE_KALEIDO_PREVIEW=DIR)
#include <doctest/doctest.h>

#include "PerfBudget.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

#include "engine/Kaleido.hpp"
#include "engine/Perf.hpp"
#include "render/ImageFiles.hpp"
#include "render/KaleidoPipeline.hpp"

using namespace reforce;
namespace ka = reforce::engine::kaleido;

namespace {

MTL::Device* device() {
    static MTL::Device* d = MTL::CreateSystemDefaultDevice();
    return d;
}

struct Target {
    int w, h;
    MTL::Texture* tex = nullptr;
    std::vector<std::uint8_t> px;
    Target(int w_, int h_) : w(w_), h(h_), px(std::size_t(w_ * h_ * 4)) {
        MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm,
                                                                                 NS::UInteger(w), NS::UInteger(h), false);
        td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
        td->setStorageMode(MTL::StorageModeShared);
        tex = device()->newTexture(td);
    }
    ~Target() { tex->release(); }
    // A test picture: `mode` 0 smooth color gradients with soft blobs (no hard edges, so bilinear lookups agree),
    // 1 flat gray, 2 a sharp checker with colored circles (for the previews).
    void fill(int mode = 0) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                std::uint8_t* p = &px[std::size_t((y * w + x) * 4)];
                const double u = double(x) / w, v = double(y) / h;
                if (mode == 0) {
                    const double b = 0.5 + 0.5 * std::sin(9.0 * u + 4.0 * v) * std::cos(7.0 * v - 3.0 * u);
                    p[0] = std::uint8_t(40 + 180 * b);
                    p[1] = std::uint8_t(30 + 200 * v);
                    p[2] = std::uint8_t(30 + 200 * u);
                } else if (mode == 1) {
                    p[0] = p[1] = p[2] = 128;
                } else {
                    const int c = ((x / (h / 12)) + (y / (h / 12))) % 2;
                    double dx = u * w / h - 0.62, dy = v - 0.4;
                    const bool disc = dx * dx + dy * dy < 0.03;
                    dx = u * w / h - 1.2;
                    dy = v - 0.65;
                    const bool disc2 = dx * dx + dy * dy < 0.02;
                    p[0] = std::uint8_t(disc ? 40 : disc2 ? 230 : c ? 200 : 30 + 120 * u);
                    p[1] = std::uint8_t(disc ? 200 : disc2 ? 60 : c ? 180 : 20 + 150 * v);
                    p[2] = std::uint8_t(disc ? 240 : disc2 ? 90 : c ? 60 : 160);
                }
                p[3] = 255;
            }
        tex->replaceRegion(MTL::Region(0, 0, NS::UInteger(w), NS::UInteger(h)), 0, px.data(), NS::UInteger(w * 4));
    }
    std::vector<std::uint8_t> read() const {
        std::vector<std::uint8_t> out(px.size());
        tex->getBytes(out.data(), NS::UInteger(w * 4), MTL::Region(0, 0, NS::UInteger(w), NS::UInteger(h)), 0);
        return out;
    }
    int at(const std::vector<std::uint8_t>& v, double x, double y, int c) const {
        const int ix = std::clamp(int(std::floor(x)), 0, w - 1), iy = std::clamp(int(std::floor(y)), 0, h - 1);
        return int(v[std::size_t((iy * w + ix) * 4 + c)]);
    }
    int diff(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, double x, double y) const {
        int m = 0;
        for (int c = 0; c < 3; ++c) m = std::max(m, std::abs(at(a, x, y, c) - at(b, x, y, c)));
        return m;
    }
    void save(const std::vector<std::uint8_t>& v, const char* name) const {
        if (const char* dir = std::getenv("REFORCE_KALEIDO_PREVIEW"))
            render::writePngBgra8(std::string(dir) + "/" + name + ".png", v.data(), w, h, std::size_t(w) * 4);
    }
};

void run(MTL::CommandQueue* q, render::KaleidoPipeline& kp, Target& t, const ka::Frame& f, const ka::Look& look,
         double* gpuMs = nullptr) {
    MTL::CommandBuffer* cmd = q->commandBuffer();
    kp.encode(cmd, t.tex, f, look, false);
    cmd->commit();
    cmd->waitUntilCompleted();
    REQUIRE(cmd->status() != MTL::CommandBufferStatusError);
    if (gpuMs) *gpuMs = (cmd->GPUEndTime() - cmd->GPUStartTime()) * 1000.0;
}

// A still frame: no turn, the middle in the middle, the copies at the visuals' scale, no flare.
ka::Frame still() {
    ka::Frame f;
    f.angle = 0;
    f.zoom = 1;
    return f;
}

ka::Look mirrorLook(int mirrors, int segs = 6) {
    ka::Look l;
    l.kind = ka::Kind::Mirror;
    l.mirrors = mirrors;
    l.segs = segs;
    l.seam = 0;  // (no seams or darkening: the pieces are exact copies)
    return l;
}

}  // namespace

TEST_CASE("kaleido render: two mirrors fold the picture into mirrored wedges round the middle") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::KaleidoPipeline kp(device(), W, H);
    MTL::CommandQueue* q = device()->newCommandQueue();
    Target t(W, H);
    t.fill(0);
    const auto before = t.read();
    run(q, kp, t, still(), mirrorLook(2, 6));
    const auto after = t.read();
    const double w = M_PI / 6;
    int checked = 0, changed = 0;
    for (double r : {40.0, 90.0, 150.0})
        for (double a = 0.05; a < w - 0.02; a += 0.09) {
            const double x0 = W / 2.0 + r * std::cos(a), y0 = H / 2.0 + r * std::sin(a);
            // The mirror image across the wedge's first edge, and the same piece two wedges on.
            const double x1 = W / 2.0 + r * std::cos(-a), y1 = H / 2.0 + r * std::sin(-a);
            const double x2 = W / 2.0 + r * std::cos(a + 2 * w), y2 = H / 2.0 + r * std::sin(a + 2 * w);
            for (int c = 0; c < 3; ++c) {
                CHECK(std::abs(t.at(after, x0, y0, c) - t.at(after, x1, y1, c)) <= 6);
                CHECK(std::abs(t.at(after, x0, y0, c) - t.at(after, x2, y2, c)) <= 6);
            }
            changed += t.diff(after, before, x2, y2) > 8 ? 1 : 0;
            ++checked;
        }
    CHECK(checked > 10);
    CHECK(changed > checked / 3);  // (the folded picture is not the picture)
    q->release();
}

TEST_CASE("kaleido render: three mirrors repeat the picture on the triangle lattice") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::KaleidoPipeline kp(device(), W, H);
    MTL::CommandQueue* q = device()->newCommandQueue();
    Target t(W, H);
    t.fill(0);
    run(q, kp, t, still(), mirrorLook(3));
    const auto after = t.read();
    // The lattice: points L sqrt 3 apart (L = .42 frame heights), and the hexagon round each is the same.
    const double S = 0.42 * std::sqrt(3.0) * H;
    int checked = 0;
    for (double dx : {-40.0, -10.0, 25.0})
        for (double dy : {-110.0, -90.0, -70.0}) {
            const double x0 = W / 2.0 + dx, y0 = H / 2.0 + dy;
            for (int c = 0; c < 3; ++c) {
                CHECK(std::abs(t.at(after, x0, y0, c) - t.at(after, x0 + S, y0, c)) <= 6);
                CHECK(std::abs(t.at(after, x0, y0, c) - t.at(after, x0 + S / 2, y0 + S * 0.8660254, c)) <= 6);
            }
            ++checked;
        }
    // And mirrored about a triangle's edge through the lattice point (the line at 30 degrees).
    for (double r : {30.0, 60.0}) {
        const double a = 0.5235988 + 0.3, b = 0.5235988 - 0.3;
        for (int c = 0; c < 3; ++c)
            CHECK(std::abs(t.at(after, W / 2.0 + r * std::cos(a), H / 2.0 + r * std::sin(a), c) -
                           t.at(after, W / 2.0 + r * std::cos(b), H / 2.0 + r * std::sin(b), c)) <= 6);
    }
    CHECK(checked == 9);
    q->release();
}

TEST_CASE("kaleido render: the gem breaks the picture up; a ruby reddens it; a disc leaves the rest alone") {
    if (!device()) return;
    const int W = 1280, H = 720;
    render::KaleidoPipeline kp(device(), W, H);
    MTL::CommandQueue* q = device()->newCommandQueue();
    Target t(W, H);
    {
        t.fill(0);
        const auto before = t.read();
        ka::Look l;
        l.kind = ka::Kind::Gem;
        l.sparkle = 0;
        run(q, kp, t, still(), l);
        const auto after = t.read();
        int changed = 0, n = 0;
        for (int y = 10; y < H; y += 17)
            for (int x = 10; x < W; x += 17) {
                changed += t.diff(after, before, x, y) > 10 ? 1 : 0;
                ++n;
            }
        CHECK(changed > n / 2);
        // A crown edge (the table's, between the table vertex and the next one's edge midpoint) is lighter than
        // the facets on either side of it, over flat gray.
        t.fill(1);
        run(q, kp, t, still(), l);
        const auto gray = t.read();
        const double R = 1.06 * std::hypot(W / 2.0, H / 2.0);
        const double w = 2 * M_PI / 8, c2 = std::cos(w / 2), s2 = std::sin(w / 2);
        // The table edge's middle point between V (.56, 0) and M (.56 c2 (c2, s2)), and points either side of it.
        const double mx = 0.5 * (0.56 + 0.56 * c2 * c2), my = 0.5 * (0.56 * c2 * s2);
        const double nx = 0.56 * c2 * s2, ny = 0.56 - 0.56 * c2 * c2;  // the edge's normal (not normalized)
        const double nl = std::hypot(nx, ny);
        auto px = [&](double ox) { return W / 2.0 + (mx + ox * nx / nl) * R; };
        auto py = [&](double ox) { return H / 2.0 + (my + ox * ny / nl) * R; };
        int onEdge = 0;  // (the brightest pixel across the line: it is about a pixel wide)
        for (double o = -3.0; o <= 3.0; o += 0.5) onEdge = std::max(onEdge, t.at(gray, px(o / R), py(o / R), 1));
        const int inside = t.at(gray, px(-0.03), py(-0.03), 1), outside = t.at(gray, px(0.03), py(0.03), 1);
        CHECK(onEdge > inside + 4);
        CHECK(onEdge > outside + 4);
    }
    {
        // A ruby disc over flat gray: red inside, the frame outside past the shadow.
        t.fill(1);
        ka::Look l;
        l.kind = ka::Kind::Gem;
        l.gem = ka::Gem::Ruby;
        l.size = 0.4f;
        l.sparkle = 0;
        run(q, kp, t, still(), l);
        const auto v = t.read();
        const double x = W / 2.0 + 0.2 * H, y = H / 2.0 + 0.05 * H;
        CHECK(t.at(v, x, y, 2) > t.at(v, x, y, 1) + 25);  // R over G
        CHECK(t.at(v, x, y, 2) > t.at(v, x, y, 0) + 25);  // R over B
        CHECK(t.at(v, 10, 10, 0) == 128);                   // far outside: untouched
        CHECK(t.at(v, W / 2.0, H / 2.0 + 0.44 * H, 1) < 128);  // just outside the girdle: its shadow
        t.save(v, "test_ruby_gray");
    }
    q->release();
}

TEST_CASE("kaleido render: opacity 0 draws nothing; the fold eases in; junk draws sanely") {
    if (!device()) return;
    const int W = 320, H = 180;
    render::KaleidoPipeline kp(device(), W, H);
    MTL::CommandQueue* q = device()->newCommandQueue();
    Target t(W, H);
    for (int kind = 0; kind < 2; ++kind) {
        CAPTURE(kind);
        ka::Look l = mirrorLook(2);
        if (kind == 1) l.kind = ka::Kind::Gem;
        t.fill(0);
        const auto before = t.read();
        l.opacity = 0;
        run(q, kp, t, still(), l);
        CHECK(t.read() == before);
        l.opacity = 0.03f;  // (eased: about .003 of the way)
        run(q, kp, t, still(), l);
        const auto little = t.read();
        int maxd = 0;
        for (int y = 2; y < H; y += 7)
            for (int x = 2; x < W; x += 7) maxd = std::max(maxd, t.diff(little, before, x, y));
        CHECK(maxd <= 12);
    }
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    ka::Frame f;
    f.angle = nan;
    f.zoom = 0;
    f.cx = inf;
    f.cy = -1e300;
    f.flare = nan;
    f.burst = inf;
    f.beat = 1e300;
    f.line16 = -5;
    ka::Look l;
    l.kind = ka::Kind::Gem;
    l.size = std::numeric_limits<float>::infinity();
    l.bend = std::numeric_limits<float>::quiet_NaN();
    l.segs = -4;
    l.cut = 1000;
    l.tint = 1;
    l.tintColor[0] = std::numeric_limits<float>::quiet_NaN();
    t.fill(0);
    run(q, kp, t, f, l);
    l.kind = ka::Kind::Mirror;
    l.mirrors = 9;
    run(q, kp, t, f, l);
    const auto v = t.read();
    int nonBlack = 0;
    for (std::size_t i = 0; i < v.size(); i += 4) nonBlack += (v[i] | v[i + 1] | v[i + 2]) ? 1 : 0;
    CHECK(nonBlack > int(v.size() / 4) / 2);
    q->release();
}

TEST_CASE("kaleido render: cost at 1920x1080; no render-thread allocations") {
    if (!device()) return;
    const int W = 1920, H = 1080;
    render::KaleidoPipeline kp(device(), W, H);
    MTL::CommandQueue* q = device()->newCommandQueue();
    Target t(W, H);
    t.fill(0);
    struct Case {
        const char* name;
        ka::Look look;
    };
    ka::Look mirror = mirrorLook(2, 6), tri = mirrorLook(3), gem, ruby;
    mirror.seam = tri.seam = 1;
    gem.kind = ruby.kind = ka::Kind::Gem;
    ruby.gem = ka::Gem::Ruby;
    ruby.size = 0.46f;
    for (const Case& c : {Case{"mirror", mirror}, Case{"triangles", tri}, Case{"gem", gem}, Case{"ruby disc", ruby}}) {
        CAPTURE(c.name);
        ka::Player p({}, 0.0);
        ka::Controls ctl;
        ctl.zoom = 0.7;  // (minified copies: the mips are used)
        for (int i = 0; i < 10; ++i) run(q, kp, t, p.step(i / 60.0, ka::Clock{}, ctl), c.look);  // warm up
        const std::uint64_t allocs0 = perf::renderAllocs().load();
        const double worstOk = 3.0;
        double mean = 0;
        const double worst = bestWorstMs(
            [&] {
                double sum = 0, mx = 0;
                for (int i = 0; i < 90; ++i) {
                    NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
                    ka::Clock k;
                    k.on = true;
                    k.beat = i / 30.0;
                    k.drop = i > 45 ? std::exp(-(i - 45) / 30.0) : 0.0;
                    double ms = 0;
                    run(q, kp, t, p.step(i / 60.0, k, ctl), c.look, &ms);
                    sum += ms;
                    mx = std::max(mx, ms);
                    pool->release();
                }
                mean = sum / 90;
                return mx;
            },
            worstOk);
        MESSAGE("kaleidoscope " << std::string(c.name) << " at 1920x1080: " << mean << " ms GPU mean (worst " << worst
                                << "), frame copy with mips included");
        PERF_BUDGET(mean < 1.5);
        PERF_BUDGET(worst < worstOk);
        CHECK(perf::renderAllocs().load() == allocs0);
    }
    q->release();
}

TEST_CASE("kaleido render: preview images (REFORCE_KALEIDO_PREVIEW)") {
    const char* dir = std::getenv("REFORCE_KALEIDO_PREVIEW");
    if (!device() || !dir) return;
    const int W = 960, H = 540;
    render::KaleidoPipeline kp(device(), W, H);
    MTL::CommandQueue* q = device()->newCommandQueue();
    Target t(W, H);
    t.fill(2);
    t.save(t.read(), "test_source");
    struct Shot {
        const char* name;
        ka::Kind kind;
        int mirrors;
        ka::Gem gem;
        float size;
        double drop;
    };
    for (const Shot s : {Shot{"test_mirror", ka::Kind::Mirror, 2, ka::Gem::Clear, 0, 0},
                         Shot{"test_mirror_drop", ka::Kind::Mirror, 2, ka::Gem::Clear, 0, 1},
                         Shot{"test_triangle", ka::Kind::Mirror, 3, ka::Gem::Clear, 0, 0},
                         Shot{"test_gem", ka::Kind::Gem, 2, ka::Gem::Clear, 0, 0},
                         Shot{"test_gem_drop", ka::Kind::Gem, 2, ka::Gem::Clear, 0, 1},
                         Shot{"test_ruby_disc", ka::Kind::Gem, 2, ka::Gem::Ruby, 0.46f, 0},
                         Shot{"test_sapphire_disc", ka::Kind::Gem, 2, ka::Gem::Sapphire, 0.46f, 0},
                         Shot{"test_mirror_disc", ka::Kind::Mirror, 2, ka::Gem::Clear, 0.46f, 0}}) {
        t.fill(2);
        ka::Player p({}, 0.0);
        ka::Controls ctl;
        ka::Clock k;
        k.on = true;
        k.beat = 7.02;
        k.drop = s.drop;
        p.step(0.0, ka::Clock{}, ctl);
        const ka::Frame f = p.step(1.0, k, ctl);
        ka::Look l;
        l.kind = s.kind;
        l.mirrors = s.mirrors;
        l.gem = s.gem;
        l.size = s.size;
        run(q, kp, t, f, l);
        t.save(t.read(), s.name);
    }
    q->release();
}
