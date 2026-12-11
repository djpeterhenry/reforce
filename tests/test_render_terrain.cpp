// The low-poly landscape on the GPU (render/TerrainPipeline, docs/terrain-design.md), offscreen:
//   - natural: the land covers the lower frame, the sky the upper; with its own sky every pixel is covered, without
//     (Sky 0) the sky is left to the visuals and the land is opaque (only the haze over the horizon thins out)
//   - the same frame twice: the same pixels (chunks built on the workers in any order)
//   - neon: dark facets under bright, saturated edges; palette: the ColorMap's colors
//   - cost at 3840x2160 while flying (the chunks streaming in), GPU and the render thread's CPU; no render-thread
//     allocations after warm-up
//   - preview images (REFORCE_TERRAIN_PREVIEW=DIR)
#include <doctest/doctest.h>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "PerfBudget.hpp"
#include "engine/Perf.hpp"
#include "engine/Terrain.hpp"
#include "render/ImageFiles.hpp"
#include "render/ScenePipeline.hpp"
#include "render/SolidPipeline.hpp"
#include "render/TerrainPipeline.hpp"

using namespace reforce;
namespace tr = reforce::engine::terrain;

namespace {

MTL::Device* device() {
    static MTL::Device* d = MTL::CreateSystemDefaultDevice();
    return d;
}

std::vector<std::uint8_t> readTarget(MTL::Texture* t, int w, int h) {
    std::vector<std::uint8_t> px(std::size_t(w * h * 4));
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Buffer* buf = device()->newBuffer(NS::UInteger(w * h * 4), MTL::ResourceStorageModeShared);
    MTL::CommandBuffer* cmd = q->commandBuffer();
    MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
    blit->copyFromTexture(t, 0, 0, MTL::Origin(0, 0, 0), MTL::Size(NS::UInteger(w), NS::UInteger(h), 1), buf, 0,
                          NS::UInteger(w * 4), NS::UInteger(w * h * 4));
    blit->endEncoding();
    cmd->commit();
    cmd->waitUntilCompleted();
    std::memcpy(px.data(), buf->contents(), px.size());
    buf->release();
    q->release();
    return px;
}

MTL::Texture* newOutput(int w, int h, MTL::StorageMode mode) {
    MTL::TextureDescriptor* td =
        MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, NS::UInteger(w), NS::UInteger(h), false);
    td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    td->setStorageMode(mode);
    return device()->newTexture(td);
}

void clearOutput(MTL::Texture* t, int w, int h) {
    std::vector<std::uint8_t> init(std::size_t(w * h * 4), 0);
    for (std::size_t i = 3; i < init.size(); i += 4) init[i] = 255;
    t->replaceRegion(MTL::Region(0, 0, NS::UInteger(w), NS::UInteger(h)), 0, init.data(), NS::UInteger(w * 4));
}

tr::FlightClock clockAt(double t) {
    tr::FlightClock c;
    c.on = true;
    c.beat = t * 2.0;
    c.bar = c.beat / 4;
    c.phrase = c.beat / 32;
    c.energy = 0.6;
    return c;
}

// The flight `seconds` in (60 steps a second, from the start).
tr::FlightFrame flown(const std::shared_ptr<const tr::World>& w, tr::Path p, double seconds) {
    tr::Flight f(w, tr::flightDefaults(p), 0.0);
    tr::FlightFrame fr;
    for (int i = 0; i <= int(seconds * 60); ++i) fr = f.step(i / 60.0, clockAt(i / 60.0), {});
    return fr;
}

render::TerrainDraw draw(const std::shared_ptr<const tr::World>& w, const tr::FlightFrame& f, tr::Look look) {
    render::TerrainDraw d;
    d.world = w;
    d.frame = f;
    d.look = look;
    d.slot = 0;
    for (int i = 0; i < 8; ++i) d.palette[std::size_t(i)] = {i / 7.0f, 0.3f, 1.0f - i / 7.0f};  // blue to red
    return d;
}

std::vector<std::uint8_t> render1(MTL::CommandQueue* q, render::TerrainPipeline& tp, MTL::Texture* out, int W, int H,
                                  const render::TerrainDraw& d) {
    clearOutput(out, W, H);
    tp.prepare(d);
    REQUIRE(tp.waitReady(d, 30));
    MTL::CommandBuffer* cmd = q->commandBuffer();
    tp.encode(cmd, out, d, false);
    cmd->commit();
    cmd->waitUntilCompleted();
    REQUIRE(cmd->status() != MTL::CommandBufferStatusError);
    std::vector<std::uint8_t> px(std::size_t(W * H * 4));
    out->getBytes(px.data(), NS::UInteger(W * 4), MTL::Region(0, 0, NS::UInteger(W), NS::UInteger(H)), 0);
    if (const char* dir = std::getenv("REFORCE_TERRAIN_PREVIEW")) {
        static int n = 0;
        render::writePngBgra8(std::string(dir) + "/terrain-" + std::to_string(n++) + ".png", px.data(), W, H,
                              std::size_t(W) * 4);
    }
    return px;
}

}  // namespace

TEST_CASE("terrain render: land below, sky above; the same frame twice is the same; looks") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::ScenePipeline scene(device(), W, H, {});
    render::SolidPipelineOptions so;
    so.maxLive = 1;
    render::SolidPipeline solids(scene, so);
    render::TerrainPipeline tp(solids);
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = newOutput(W, H, MTL::StorageModeShared);
    tr::Settings ws;
    ws.seed = 4;
    const auto w = std::make_shared<const tr::World>(ws);
    const tr::FlightFrame f = flown(w, tr::Path::Flight, 12.0);
    REQUIRE(f.eye[2] > 300);

    // Natural with its own sky: every pixel covered; the bottom rows land (green / brown / water), the top rows sky
    // (blue over the other channels).
    render::TerrainDraw d = draw(w, f, tr::Look::Natural);
    const auto a = render1(q, tp, out, W, H, d);
    CHECK(tp.stats().chunks > 10);
    CHECK(tp.stats().trees > 100);
    CHECK(tp.stats().culled > 0);
    const auto cov = readTarget(solids.target(0), W, H);
    int covered = 0, skyTop = 0, landBottom = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const std::size_t i = std::size_t((y * W + x) * 4);
            covered += cov[i + 3] >= 250;
            const int b = a[i], g = a[i + 1], r = a[i + 2];
            if (y < H / 10) skyTop += b > r + 10 && b > 90;
            if (y >= H * 9 / 10) landBottom += !(b > r + 10 && b > g);
        }
    CHECK(covered == W * H);
    CHECK(skyTop > W * (H / 10) * 8 / 10);
    CHECK(landBottom > W * (H / 10) * 8 / 10);

    // The same frame again, after the streamer dropped and rebuilt everything: the same pixels.
    tp.retain(nullptr);
    const auto b = render1(q, tp, out, W, H, d);
    CHECK(a == b);

    // Without its own sky: the upper frame is left to the visuals (black here); the land is opaque, far off too (its
    // haze, not the visuals, behind it), so only a thin band at the horizon is partly covered.
    d.ownSky = false;
    const auto c = render1(q, tp, out, W, H, d);
    const auto cov2 = readTarget(solids.target(0), W, H);
    int clearTop = 0, coveredLower = 0, partial = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const std::size_t i = std::size_t((y * W + x) * 4);
            if (y < H / 10) clearTop += cov2[i + 3] < 8 && c[i] + c[i + 1] + c[i + 2] < 8;
            if (y >= H / 2) coveredLower += cov2[i + 3] >= 250;
            partial += cov2[i + 3] >= 8 && cov2[i + 3] < 250;
        }
    CHECK(clearTop > W * (H / 10) * 8 / 10);
    CHECK(coveredLower == W * (H - H / 2));
    CHECK(partial > 0);              // the haze thins out above the horizon
    CHECK(partial < W * H * 12 / 100);

    // Neon: mostly dark, with bright saturated edges.
    d.ownSky = true;
    d.look = tr::Look::Neon;
    const auto n = render1(q, tp, out, W, H, d);
    int dark = 0, neon = 0;
    for (int y = H / 2; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const std::size_t i = std::size_t((y * W + x) * 4);
            const int bb = n[i], g = n[i + 1], r = n[i + 2];
            const int mx = std::max({bb, g, r}), mn = std::min({bb, g, r});
            dark += mx < 70;
            neon += mx > 150 && mx - mn > 90;
        }
    CHECK(dark > W * (H / 2) / 4);  // (the edges are wide at this size)
    CHECK(neon > W * (H / 2) / 100);

    // Palette (blue to red here): the land in those hues (red and blue over green), none of the natural greens.
    d.look = tr::Look::Palette;
    const auto p = render1(q, tp, out, W, H, d);
    int greenish = 0, mapped = 0;
    for (int y = H * 3 / 4; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const std::size_t i = std::size_t((y * W + x) * 4);
            const int bb = p[i], g = p[i + 1], r = p[i + 2];
            greenish += g > r + 15 && g > bb + 15;
            mapped += std::max(r, bb) > g + 10;
        }
    CHECK(greenish < W * (H / 4) / 50);
    CHECK(mapped > W * (H / 4) / 2);

    // The look sweep (Kin2 / Styl): neon to palette (its sky the visuals). At 0 exactly the neon frame, at 1 exactly
    // the palette one; in between the near land still neon (dark), the sky already the visuals' (clear).
    d.look = tr::Look::Neon;
    d.look2 = tr::Look::Palette;
    d.ownSky2 = false;
    d.style = 0;
    CHECK(render1(q, tp, out, W, H, d) == n);
    d.style = 0.6f;
    const auto mid = render1(q, tp, out, W, H, d);
    const auto covMid = readTarget(solids.target(0), W, H);
    int clearSky = 0, darkNear = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const std::size_t i = std::size_t((y * W + x) * 4);
            if (y < H / 10) clearSky += covMid[i + 3] < 8;
            if (y >= H * 9 / 10) darkNear += std::max({mid[i], mid[i + 1], mid[i + 2]}) < 70;
        }
    CHECK(clearSky > W * (H / 10) * 8 / 10);
    CHECK(darkNear > W * (H / 10) / 4);
    CHECK(mid != n);
    d.style = 1;
    const auto end = render1(q, tp, out, W, H, d);
    render::TerrainDraw pd = draw(w, f, tr::Look::Palette);
    pd.ownSky = false;
    CHECK(end == render1(q, tp, out, W, H, pd));
    out->release();
    q->release();
}

TEST_CASE("terrain render: cost at 3840x2160 while flying; no render-thread allocations") {
    if (!device()) return;
    const int W = 3840, H = 2160;
    render::ScenePipeline scene(device(), W, H, {});
    render::SolidPipelineOptions so;
    so.maxLive = 2;
    render::SolidPipeline solids(scene, so);
    render::TerrainPipeline tp(solids);
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = newOutput(W, H, MTL::StorageModePrivate);
    for (const tr::Look look : {tr::Look::Natural, tr::Look::Neon}) {
        CAPTURE(int(look));
        tr::Settings ws;
        ws.seed = 12;
        const auto w = std::make_shared<const tr::World>(ws);
        tr::Flight flight(w, tr::flightDefaults(tr::Path::Flight), 0.0);
        std::vector<double> gpu, cpu;
        gpu.reserve(1000);
        cpu.reserve(1000);
        std::uint64_t allocs0 = 0;
        const int frames = 300, warm = 20;  // 5 s of flight at 60 fps: about 300 m, a chunk row every ~5 s
        int step = 0;  // the flight goes on across tries
        auto measure = [&] {
            double worst = 0;
            gpu.clear();
            cpu.clear();
            for (int i = 0; i < frames; ++i, ++step) {
                NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
                if (i == warm) allocs0 = perf::renderAllocs().load();
                tr::FlightClock k = clockAt(step / 60.0);
                k.energy = 1.0;  // the fastest cruise
                const render::TerrainDraw d = draw(w, flight.step(step / 60.0, k, {}), look);
                const auto t0 = std::chrono::steady_clock::now();
                tp.prepare(d);
                if (step == 0) REQUIRE(tp.waitReady(d, 30));
                MTL::CommandBuffer* cmd = q->commandBuffer();
                tp.encode(cmd, out, d, false);
                const double c = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                cmd->commit();
                cmd->waitUntilCompleted();
                REQUIRE(cmd->status() != MTL::CommandBufferStatusError);
                const double g = (cmd->GPUEndTime() - cmd->GPUStartTime()) * 1000.0;
                if (i >= warm) {
                    gpu.push_back(g);
                    cpu.push_back(c);
                    worst = std::max(worst, g);
                }
                pool->release();
            }
            return worst;
        };
        const double worst = bestWorstMs(measure, 12.0);
        double sg = 0, sc = 0, wc = 0;
        for (double g : gpu) sg += g;
        for (double c : cpu) {
            sc += c;
            wc = std::max(wc, c);
        }
        const double mg = sg / double(gpu.size()), mc = sc / double(cpu.size());
        MESSAGE("terrain " << std::string(tr::lookName(look)) << " at 3840x2160: GPU " << mg << " ms mean, " << worst
                           << " ms worst; render thread " << mc << " ms mean, " << wc << " ms worst; "
                           << tp.stats().chunks << " chunks, " << tp.stats().trees << " trees, "
                           << tp.stats().triangles << " triangles");
        PERF_BUDGET(mg < 6.0);
        PERF_BUDGET(worst < 12.0);
        PERF_BUDGET(mc < 1.0);
        CHECK(perf::renderAllocs().load() == allocs0);
        tp.retain(nullptr);
    }
    out->release();
    q->release();
}
