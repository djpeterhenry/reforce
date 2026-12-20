// Dancers (PLAN 5P, docs/dancers-design.md): render/DancerPipeline on the GPU, offscreen.
//   - nothing is drawn without dancers and floor; a dancer lands where the stage camera puts it
//   - the visuals light the dancers (a red frame tints them red)
//   - cost with five dancers and the floor at 1920x1080, and no render-thread allocations
//   - the mirror ball's spots on the floor and the wall; the low fog lies on the floor, textured, the air above clear;
//     a CO2 jet shows (engine/StageFx)
//   - the camera drone draws on the stage and its view in a picture in picture in the bottom right (engine/Drone)
//   - CO2 smoke puffs (co2style linger) show where they are, soft against the dancers, never darker; their cost
//   - snow on the floor (engine/Snow): white where it lies, the floor where it was cleared, flakes in the air; none
//     exactly as before; its cost
#include <doctest/doctest.h>

#include "PerfBudget.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "engine/Dancers.hpp"
#include "engine/Drone.hpp"
#include "engine/Party.hpp"
#include "engine/Snow.hpp"
#include "engine/Perf.hpp"
#include "engine/StageFx.hpp"
#include "engine/StageRig.hpp"
#include "engine/Bubbles.hpp"
#include "render/BubblePipeline.hpp"
#include "render/DancerPipeline.hpp"
#include "render/ImageFiles.hpp"

using namespace reforce;
using namespace reforce::engine::dance;

namespace {

MTL::Device* device() {
    static MTL::Device* d = MTL::CreateSystemDefaultDevice();
    return d;
}

MTL::Texture* makeOutput(int W, int H) {
    MTL::TextureDescriptor* td =
        MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, NS::UInteger(W), NS::UInteger(H), false);
    td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    td->setStorageMode(MTL::StorageModeShared);
    return device()->newTexture(td);
}

void fill(MTL::Texture* t, std::uint8_t b, std::uint8_t g, std::uint8_t r, std::uint8_t a = 255) {
    const int W = int(t->width()), H = int(t->height());
    std::vector<std::uint8_t> px(std::size_t(W * H * 4));
    for (int i = 0; i < W * H; ++i) {
        px[std::size_t(i * 4)] = b;
        px[std::size_t(i * 4 + 1)] = g;
        px[std::size_t(i * 4 + 2)] = r;
        px[std::size_t(i * 4 + 3)] = a;
    }
    t->replaceRegion(MTL::Region(0, 0, NS::UInteger(W), NS::UInteger(H)), 0, px.data(), NS::UInteger(W * 4));
}

std::vector<std::uint8_t> read(MTL::Texture* t) {
    const int W = int(t->width()), H = int(t->height());
    std::vector<std::uint8_t> px(std::size_t(W * H * 4));
    t->getBytes(px.data(), NS::UInteger(W * 4), MTL::Region(0, 0, NS::UInteger(W), NS::UInteger(H)), 0);
    return px;
}

render::DancerStage stageWith(int n, int W, int H, float floor) {
    render::DancerStage st;
    st.cam = engine::stageCamera(double(W) / double(H), 0.42);
    const auto slots = engine::stageSlots(n, st.cam);
    st.bodies.resize(std::size_t(n));
    for (int k = 0; k < n; ++k) {
        const engine::DancerSpec spec = engine::generateDancer(engine::dance::Style(k % kStyleCount), std::uint32_t(k));
        const Skeleton sk = makeSkeleton(spec.look);
        Frame place;
        place.o = {slots[std::size_t(k)].first, 0, slots[std::size_t(k)].second};
        buildBody(spec.look, sk, restPose(sk), place, 1.0f, st.bodies[std::size_t(k)]);
    }
    st.bodyCount = n;
    st.floor = floor;
    st.shadows = n > 0 ? 1.0f : 0.0f;
    return st;
}

double encodeOnce(render::DancerPipeline& p, MTL::CommandQueue* q, MTL::Texture* out, const render::DancerStage& st,
                  bool* drew = nullptr, bool trackAlpha = false) {
    MTL::CommandBuffer* cmd = q->commandBuffer();
    const bool d = p.encode(cmd, out, st, trackAlpha);
    if (drew) *drew = d;
    cmd->commit();
    cmd->waitUntilCompleted();
    REQUIRE(cmd->status() != MTL::CommandBufferStatusError);
    return (cmd->GPUEndTime() - cmd->GPUStartTime()) * 1000.0;
}

}  // namespace

TEST_CASE("dancers: nothing without dancers or floor; a dancer lands where the camera puts it; the visuals light it") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);

    fill(out, 10, 20, 30);
    bool drew = true;
    encodeOnce(p, q, out, stageWith(0, W, H, 0), &drew);
    CHECK_FALSE(drew);
    auto px = read(out);
    CHECK(px[0] == 10);
    CHECK(px[std::size_t((H / 2 * W + W / 2) * 4)] == 10);

    // One dancer: its chest is drawn (opaque, not the background), the sky above the heads is untouched.
    const render::DancerStage one = stageWith(1, W, H, 0);
    const V3 chest = engine::projectStage(one.cam, {0, 0.6f, 0});
    fill(out, 10, 20, 30);
    encodeOnce(p, q, out, one, &drew);
    CHECK(drew);
    px = read(out);
    auto at = [&](float u, float v) {
        const int x = std::clamp(int(u * W), 0, W - 1), y = std::clamp(int(v * H), 0, H - 1);
        return std::array<int, 3>{px[std::size_t((y * W + x) * 4 + 2)], px[std::size_t((y * W + x) * 4 + 1)],
                                  px[std::size_t((y * W + x) * 4)]};
    };
    const auto c = at(chest.x, chest.y);
    CHECK((c[0] != 30 || c[1] != 20 || c[2] != 10));
    const auto sky = at(0.5f, 0.1f);
    CHECK(sky[0] == 30);
    CHECK(sky[2] == 10);

    // Lit by the visuals: on a red frame the dancer comes out redder than on a blue one (Lighting 1).
    render::DancerStage lit = one;
    lit.lighting = 1;
    fill(out, 0, 0, 230);  // red (BGRA)
    encodeOnce(p, q, out, lit);
    px = read(out);
    const auto onRed = at(chest.x, chest.y);
    fill(out, 230, 0, 0);  // blue
    encodeOnce(p, q, out, lit);
    px = read(out);
    const auto onBlue = at(chest.x, chest.y);
    CHECK(onRed[0] - onRed[2] > onBlue[0] - onBlue[2] + 20);

    out->release();
    q->release();
}

TEST_CASE("dancers: reflections in the floor: under the dancer only, by the Reflection strength") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    {
        render::DancerStage st = stageWith(1, W, H, 1.0f);
        st.shadows = 0;  // the blob shadow would darken the same spot
        auto render = [&](float strength) {
            st.reflection = strength;
            fill(out, 40, 40, 40);
            encodeOnce(p, q, out, st);
            return read(out);
        };
        const auto off = render(0), on = render(1);
        auto lum = [&](const std::vector<std::uint8_t>& px, V3 w) {
            const V3 s = engine::projectStage(st.cam, w);
            const int x = std::clamp(int(s.x * W), 0, W - 1), y = std::clamp(int(s.y * H), 0, H - 1);
            const std::size_t i = std::size_t((y * W + x) * 4);
            return int(px[i]) + int(px[i + 1]) + int(px[i + 2]);
        };
        // Just under the feet: the mirrored shins change the floor there.
        int changed = 0;
        for (float y : {-0.06f, -0.1f, -0.14f})
            for (float x : {-0.05f, 0.0f, 0.05f}) changed += std::abs(lum(on, {x, y, 0}) - lum(off, {x, y, 0})) > 12;
        CHECK(changed >= 3);
        // The body above the floor and the floor away from the dancer are the same either way.
        CHECK(std::abs(lum(on, {0, 0.6f, 0}) - lum(off, {0, 0.6f, 0})) <= 2);
        CHECK(std::abs(lum(on, {0.9f, 0, 0.8f}) - lum(off, {0.9f, 0, 0.8f})) <= 2);
    }
    out->release();
    q->release();
}

TEST_CASE("dancers: the Syphon alpha: bodies and floor opaque, shadows partly, the rest untouched; color the same") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage one = stageWith(1, W, H, 0);  // no floor, the shadows on
    const V3 chest = engine::projectStage(one.cam, {0, 0.6f, 0});
    const V3 root = one.bodies[0].rootFloor;
    const V3 shadow = engine::projectStage(one.cam, {root.x, 0, root.z + 0.15f});  // in front of the feet

    // Not tracked: the frame's alpha stays 1.
    fill(out, 10, 20, 30);
    encodeOnce(p, q, out, one);
    const auto plain = read(out);
    // Tracked (the frame's alpha starts at 0): the color is the same, the alpha says what stays opaque.
    fill(out, 10, 20, 30, 0);
    encodeOnce(p, q, out, one, nullptr, true);
    const auto tracked = read(out);
    auto idx = [&](float u, float v) {
        const int x = std::clamp(int(u * W), 0, W - 1), y = std::clamp(int(v * H), 0, H - 1);
        return std::size_t((y * W + x) * 4);
    };
    for (std::size_t i = 0; i < plain.size(); i += 4) {
        REQUIRE(plain[i + 3] == 255);
        REQUIRE(tracked[i] == plain[i]);
        REQUIRE(tracked[i + 1] == plain[i + 1]);
        REQUIRE(tracked[i + 2] == plain[i + 2]);
    }
    CHECK(tracked[idx(chest.x, chest.y) + 3] == 255);
    CHECK(tracked[idx(0.5f, 0.1f) + 3] == 0);
    const int sa = tracked[idx(shadow.x, shadow.y) + 3];
    INFO("shadow alpha " << sa);
    CHECK(sa > 20);
    CHECK(sa < 250);

    // The disco floor is not keyed either: opaque where it covers the frame.
    render::DancerStage floorOnly = stageWith(0, W, H, 1);
    fill(out, 10, 20, 30, 0);
    encodeOnce(p, q, out, floorOnly, nullptr, true);
    const auto fl = read(out);
    const V3 front = engine::projectStage(floorOnly.cam, {0, 0, 1.0f});
    CHECK(fl[idx(front.x, front.y) + 3] == 255);
    CHECK(fl[idx(0.5f, 0.1f) + 3] == 0);  // the sky above the floor is still keyed
    CHECK((fl[idx(front.x, front.y)] != 10 || fl[idx(front.x, front.y) + 2] != 30));  // the floor is there

    out->release();
    q->release();
}

TEST_CASE("dancers: mirror ball spots on the floor and the wall; low fog on the floor, textured") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(1, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 12, 12, 12);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto lum = [&](const std::vector<std::uint8_t>& px, int x, int y) {
        const std::size_t i = std::size_t((y * W + x) * 4);
        return int(px[i]) + int(px[i + 1]) + int(px[i + 2]);
    };
    // Pixels of a screen band (rows y0..y1) where `b` is brighter than `a` by more than `by`; and the mean change.
    auto brighter = [&](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, int y0, int y1, int by) {
        int n = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < W; ++x) n += lum(b, x, y) - lum(a, x, y) > by;
        return n;
    };
    const V3 floorBack = engine::projectStage(base.cam, {0, 0, -1.9f});  // the floor's back edge, at the wall
    const V3 floorFront = engine::projectStage(base.cam, {0, 0, 0.6f});
    const int wallY = std::clamp(int(floorBack.y * H) - 40, 1, H - 1);
    const int floorY0 = std::clamp(int(floorBack.y * H) + 4, 0, H - 1), floorY1 = std::clamp(int(floorFront.y * H), 1, H);
    const auto plain = renderWith(base);

    // The mirror ball, lit: spots on the wall above the floor and on the floor.
    render::DancerStage ball = base;
    ball.fx.ballCenter = {0.0f, 2.0f, -0.9f};
    ball.fx.ballRadius = 0.2f;
    ball.fx.ballLight[0] = ball.fx.ballLight[1] = 1.0f;
    const auto lit = renderWith(ball);
    const int wallSpots = brighter(plain, lit, 0, wallY, 60), floorSpots = brighter(plain, lit, floorY0, floorY1, 60);
    INFO("wall " << wallSpots << " floor " << floorSpots);
    CHECK(wallSpots > 200);
    CHECK(floorSpots > 200);
    // Spots, not a wash: most of the wall stays as it was.
    CHECK(wallSpots < W * wallY / 3);

    // Low fog: the floor gets lighter (a soft wash lights it), in billows (not flat), and the air above stays clear.
    render::DancerStage fog = base;
    fog.fx.fogCover = fog.fx.fogDensity = 1.0f;
    fog.fx.fogTime = 3.0f;
    fog.fx.grid.assign(std::size_t(engine::stagefx::kGridW * engine::stagefx::kGridH), 0.0f);
    fog.fx.gridX0 = -float(base.cam.halfWidth) * 1.6f;
    fog.fx.gridX1 = float(base.cam.halfWidth) * 1.6f;
    fog.fx.gridZ0 = -2.0f;
    fog.fx.gridZ1 = 2.0f;
    const auto foggy = renderWith(fog);
    const int rowY = (floorY0 + floorY1) / 2;
    double sum = 0, sum2 = 0;
    for (int x = W / 8; x < W * 7 / 8; ++x) {
        const double d = lum(foggy, x, rowY) - lum(plain, x, rowY);
        sum += d;
        sum2 += d * d;
    }
    const double n = W * 3 / 4, mean = sum / n, sd = std::sqrt(std::max(0.0, sum2 / n - mean * mean));
    INFO("fog on the floor: mean +" << mean << ", spread " << sd);
    CHECK(mean > 60);
    CHECK(sd > 6);
    CHECK(brighter(plain, foggy, 0, wallY, 6) == 0);

    out->release();
    q->release();
}

TEST_CASE("dancers: lasers and sparks draw where they are; the fountains light the floor warm") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(0, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 12, 12, 12);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto px = [&](const std::vector<std::uint8_t>& v, V3 w) {
        const V3 s = engine::projectStage(base.cam, w);
        const int x = std::clamp(int(s.x * W), 0, W - 1), y = std::clamp(int(s.y * H), 0, H - 1);
        const std::size_t i = std::size_t((y * W + x) * 4);
        return std::array<int, 3>{v[i + 2], v[i + 1], v[i]};  // r, g, b
    };
    const auto plain = renderWith(base);
    render::DancerStage st = base;
    engine::stagefx::Streak laser;
    laser.kind = engine::stagefx::Streak::Laser;
    laser.a = {-1.0f, 1.2f, -1.0f};
    laser.b = {1.0f, 0.4f, 0.0f};
    laser.widthA = laser.widthB = 0.02f;
    laser.color = {0.1f, 1.0f, 0.2f};
    laser.bright = 3.0f;
    st.fx.streaks.push_back(laser);
    engine::stagefx::Streak spark;
    spark.kind = engine::stagefx::Streak::Spark;
    spark.a = {0.8f, 0.9f, -0.5f};
    spark.b = {0.8f, 1.0f, -0.5f};
    spark.widthA = spark.widthB = 0.03f;
    spark.color = {1.0f, 0.7f, 0.3f};
    spark.bright = 2.0f;
    st.fx.streaks.push_back(spark);
    st.fx.lights.push_back({{-1.0f, 0.25f, 0.0f}, 1.0f});
    const auto lit = renderWith(st);
    const auto lMid = px(lit, {0.0f, 0.8f, -0.5f}), lPlain = px(plain, {0.0f, 0.8f, -0.5f});
    INFO("laser " << lMid[0] << "," << lMid[1] << "," << lMid[2]);
    CHECK(lMid[1] > lPlain[1] + 40);
    CHECK(lMid[1] > lMid[0] + 20);  // green
    const auto sp = px(lit, {0.8f, 0.95f, -0.5f});
    CHECK(sp[0] > px(plain, {0.8f, 0.95f, -0.5f})[0] + 40);
    // The fountain's light: the floor under it warmer than before, the floor far from it as it was.
    const auto near = px(lit, {-1.0f, 0.0f, 0.1f}), nearPlain = px(plain, {-1.0f, 0.0f, 0.1f});
    CHECK(near[0] > nearPlain[0] + 20);
    CHECK(near[0] - near[2] > nearPlain[0] - nearPlain[2] + 10);
    out->release();
    q->release();
}

TEST_CASE("dancers: cost at 1920x1080 with five dancers and the floor; no render-thread allocations") {
    if (!device()) return;
    const int W = 1920, H = 1080;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    fill(out, 40, 80, 120);
    render::DancerStage st = stageWith(5, W, H, 1);
    double sum = 0;
    int n = 0;
    std::uint64_t allocs0 = 0;
    const int frames = 90, warm = 15;
    for (int f = 0; f < frames; ++f) {
        if (f == warm) allocs0 = perf::renderAllocs().load();
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        st.beat = f * 0.05;
        const double ms = encodeOnce(p, q, out, st);
        if (f >= warm) {
            sum += ms;
            ++n;
        }
        pool->release();
    }
    int parts = 0;
    for (int k = 0; k < st.bodyCount; ++k) parts += int(st.bodies[std::size_t(k)].parts.size());
    const double avg = sum / n;
    MESSAGE("1920x1080, 5 dancers (" << parts << " parts) + floor, msaa " << p.msaa() << ": " << avg << " ms GPU");
    CHECK(p.lastParts() == parts);
    PERF_BUDGET(avg < 3.0);  // target 0.5 ms; loose here (shared GPU)
    CHECK(perf::renderAllocs().load() == allocs0);
    out->release();
    q->release();
}

TEST_CASE("dancers: generated characters (every fabric, print and sunglasses shape) draw, at a similar cost") {
    if (!device()) return;
    const int W = 1920, H = 1080;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    fill(out, 40, 80, 120);
    render::DancerStage st;
    st.cam = engine::stageCamera(double(W) / double(H), 0.42);
    const int n = 9;
    const auto slots = engine::stageSlots(n, st.cam);
    st.bodies.resize(std::size_t(n));
    for (int k = 0; k < n; ++k) {
        engine::DancerSpec spec = engine::generateDancer(engine::dance::Style(k % kStyleCount), std::uint32_t(k * 31 + 5));
        // Make sure every lens shape, fabric and print is on stage.
        spec.look.glasses = Glasses(1 + k % (int(Glasses::Count) - 1));
        spec.look.topFabric = Fabric(k % int(Fabric::Count));
        spec.look.topPattern = Pattern(k % int(Pattern::Count));
        spec.look.mirrored = k % 2 == 0;
        spec.look.glowSticks = k % 3 == 0;
        const Skeleton sk = makeSkeleton(spec.look);
        Frame place;
        place.o = {slots[std::size_t(k)].first, 0, slots[std::size_t(k)].second};
        buildBody(spec.look, sk, restPose(sk), place, 1.0f, st.bodies[std::size_t(k)]);
    }
    st.bodyCount = n;
    st.floor = 1;
    st.shadows = 1;
    bool drew = false;
    double sum = 0;
    for (int f = 0; f < 40; ++f) {
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        st.beat = f * 0.05;
        const double ms = encodeOnce(p, q, out, st, &drew);
        if (f >= 10) sum += ms;
        pool->release();
    }
    MESSAGE("9 generated dancers (" << p.lastParts() << " parts) + floor at 1080p: " << sum / 30 << " ms GPU");
    CHECK(drew);
    PERF_BUDGET(sum / 30 < 5.0);  // ~1.7 ms alone; 3.35 ms seen with ctest -j8 sharing the GPU
    out->release();
    q->release();
}

TEST_CASE("dancers: long hair that bends: drawn with the tube mesh; still, as the straight tube; bent, the hair moves") {
    if (!device()) return;
    const int W = 640, H = 640;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    engine::DancerSpec spec = engine::generateDancer(engine::dance::Style::Jazz, 5);
    spec.look.hairStyle = HairStyle::Long;
    spec.look.hat = Hat::None;
    spec.look.glasses = Glasses::None;
    const Skeleton sk = makeSkeleton(spec.look);
    // Close up, from behind and a little to the side (the hair fills the frame).
    render::DancerStage st;
    st.cam = engine::stageCamera(1.0, 0.95);
    st.bodies.resize(1);
    st.bodyCount = 1;
    Frame place;
    place.o = {0, 0, 0};
    place = place.rotatedY(2.6f);
    place.o = {0, 0, 0};
    auto render = [&](const BodyOut& body) {
        st.bodies[0] = body;
        fill(out, 0, 0, 0);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto differ = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        int n = 0;
        for (std::size_t i = 0; i < a.size(); i += 4)
            n += std::abs(int(a[i]) - int(b[i])) + std::abs(int(a[i + 1]) - int(b[i + 1])) +
                     std::abs(int(a[i + 2]) - int(b[i + 2])) > 24;
        return n;
    };
    auto unbent = [](BodyOut b) {
        for (BodyPart& part : b.parts) part.bent = false;
        return b;
    };
    auto drawn = [](const std::vector<std::uint8_t>& a) {
        int n = 0;
        for (std::size_t i = 0; i < a.size(); i += 4) n += a[i] + a[i + 1] + a[i + 2] > 0;
        return n;
    };
    // Still: the bend changes nothing (only the tube mesh's extra rings: a few edge pixels).
    HairState still;
    still.bendLong = true;
    BodyOut rest;
    buildBody(spec.look, sk, restPose(sk), place, 1.0f, rest, &still);
    const auto a = render(rest), b = render(unbent(rest));
    const int body = drawn(a);
    MESSAGE("still: " << differ(a, b) << " of " << body << " body pixels differ");
    CHECK(body > 10000);
    CHECK(differ(a, b) * 200 < body);
    // Spun: the columns swing out and the drawn hair follows them (unlike the straight tube with the same parts).
    engine::DancerRun run(spec, 5, 0.0, 0.0, 0.0);
    for (int i = 0; i < 60; ++i) run.step(i / 60.0, 1.0 / 60, MusicState{}, 1.0f);
    DancePose spin = restPose(sk);
    for (int i = 0; i < 50; ++i) {
        spin.bodyYaw = float(i) / 60.0f * 9.0f;
        run.stepHairWithPose(spin, 1.0 / 60);
    }
    spin.bodyYaw = 0;  // (the hair as the spin left it, the body facing as before)
    BodyOut bent;
    buildBody(spec.look, sk, spin, place, 1.0f, bent, &run.hairState());
    const auto c = render(bent), d = render(unbent(bent));
    MESSAGE("spun: " << differ(c, d) << " of " << drawn(c) << " body pixels differ from the straight tube");
    CHECK(differ(c, d) * 20 > drawn(c));
    out->release();
    q->release();
}

// Not part of the suite: still views of the long styles, rigid (LongHair 0) and bending (1), each settled standing,
// from the front, 3/4 and behind, written as PNGs (REFORCE_REST_VIEWS=dir).
// Run: REFORCE_REST_VIEWS=/tmp/x reforce_render_tests -tc="*rest views*" --no-skip
TEST_CASE("dancers: long hair that bends: rest views" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_REST_VIEWS");
    if (!device() || !dir) return;
    const int W = 520, H = 520;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    render::DancerStage st;
    st.cam = engine::stageCamera(1.0, 1.0, engine::kFloorZMin, 0.75);
    st.bodies.resize(1);
    st.bodyCount = 1;
    const struct {
        const char* name;
        HairStyle style;
        engine::dance::Style dance;
    } looks[] = {{"long", HairStyle::Long, engine::dance::Style::Jazz},
                 {"layers", HairStyle::Layers, engine::dance::Style::House},
                 {"bangs", HairStyle::Bangs, engine::dance::Style::Pop},
                 {"hugecurls", HairStyle::HugeCurls, engine::dance::Style::Disco}};
    for (const auto& l : looks) {
        engine::DancerSpec spec = engine::generateDancer(l.dance, 3);
        spec.look.hairStyle = l.style;
        spec.look.hat = Hat::None;
        const Skeleton sk = makeSkeleton(spec.look);
        for (int bend = 0; bend < 2; ++bend) {
            engine::DancerRun run(spec, 3, 0.0, 0.0, 0.0);
            run.setLongHair(bend == 1);
            for (int i = 0; i < 60; ++i) run.step(i / 60.0, 1.0 / 60, MusicState{}, 1.0f);
            for (int i = 0; i < 300; ++i) run.stepHairWithPose(restPose(sk), 1.0 / 60);
            const char* views[] = {"front", "34", "back"};
            const float yaw[] = {0.0f, 0.8f, 3.1416f};
            for (int v = 0; v < 3; ++v) {
                Frame place;
                place = place.rotatedY(yaw[v]);
                place.o = {0, 0, 0.2f};
                BodyOut body;
                buildBody(spec.look, sk, restPose(sk), place, 1.0f, body, &run.hairState());
                st.bodies[0] = body;
                fill(out, 0, 0, 0);
                encodeOnce(p, q, out, st);
                const auto px = read(out);
                const std::string path = std::string(dir) + "/" + l.name + "_" + views[v] + "_" + (bend ? "after" : "before") + ".png";
                CHECK(render::writePngBgra8(path, px.data(), W, H, std::size_t(W) * 4));
            }
        }
    }
    out->release();
    q->release();
}

// Not part of the suite: each laser pattern at four moments of a bar (beats 0.1, 1.5, 2.25, 3.6 of a bar), in the
// low fog with one dancer, as a 2x2 sheet a pattern (REFORCE_LASER_VIEWS=dir).
// Run: REFORCE_LASER_VIEWS=/tmp/x reforce_render_tests -tc="*laser pattern views*" --no-skip
TEST_CASE("dancers: laser pattern views" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_LASER_VIEWS");
    if (!device() || !dir) return;
    const int W = 480, H = 270;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    render::DancerStage base = stageWith(1, W, H, 1.0f);
    base.fx.fogCover = base.fx.fogDensity = 1.0f;
    base.fx.fogTime = 3.0f;
    base.fx.grid.assign(std::size_t(engine::stagefx::kGridW * engine::stagefx::kGridH), 0.0f);
    base.fx.gridX0 = -float(base.cam.halfWidth) * 1.6f;
    base.fx.gridX1 = float(base.cam.halfWidth) * 1.6f;
    base.fx.gridZ0 = -2.0f;
    base.fx.gridZ1 = 2.0f;
    engine::stagefx::Stage st;
    st.halfWidth = float(base.cam.halfWidth);
    st.eyeZ = float(base.cam.eye.z);
    using engine::stagefx::Lasers;
    const double moments[4] = {0.1, 1.5, 2.25, 3.6};
    for (int k = 0; k < Lasers::kPatterns; ++k) {
        const auto pat = Lasers::Pattern(k);
        std::vector<std::uint8_t> sheet(std::size_t(W) * 2 * H * 2 * 4, 0);
        for (int m = 0; m < 4; ++m) {
            Lasers l;
            l.set(true);
            for (double b = 0.0; b <= 16.0 + moments[m] + 1e-9; b += 1.0 / 60.0) {
                l.step(1.0 / 120.0, b, 0.0);
                l.setPattern(pat);
            }
            render::DancerStage s = base;
            l.streaks(st, "rgb", s.fx.streaks);
            fill(out, 10, 10, 14);
            encodeOnce(p, q, out, s);
            const auto px = read(out);
            const int ox = (m % 2) * W, oy = (m / 2) * H;
            for (int y = 0; y < H; ++y)
                std::copy_n(px.begin() + std::ptrdiff_t(y) * W * 4, W * 4,
                            sheet.begin() + (std::ptrdiff_t(oy + y) * W * 2 + ox) * 4);
        }
        const std::string path = std::string(dir) + "/" + std::to_string(k) + "_" + Lasers::patternName(pat) + ".png";
        CHECK(render::writePngBgra8(path, sheet.data(), W * 2, H * 2, std::size_t(W) * 2 * 4));
    }
    out->release();
    q->release();
}

// ---- the camera drone (engine/Drone; docs/dancers-design.md "Camera drone")
namespace {
// A colorful frame of visuals: diagonal bands over a gradient (so the wall of visuals reads in the drone's view).
void fillVisuals(MTL::Texture* t) {
    const int W = int(t->width()), H = int(t->height());
    std::vector<std::uint8_t> px(std::size_t(W * H * 4));
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const float u = float(x) / float(W), v = float(y) / float(H);
            const float band = 0.5f + 0.5f * std::sin((u * 9.0f + v * 5.0f) * 3.14159f);
            const std::size_t i = std::size_t(y * W + x) * 4;
            px[i] = std::uint8_t(40 + 180 * band * (1.0f - u));
            px[i + 1] = std::uint8_t(20 + 120 * (1.0f - band) * v);
            px[i + 2] = std::uint8_t(60 + 160 * u * band);
            px[i + 3] = 255;
        }
    t->replaceRegion(MTL::Region(0, 0, NS::UInteger(W), NS::UInteger(H)), 0, px.data(), NS::UInteger(W * 4));
}
engine::drone::Stage droneStage(const render::DancerStage& s) {
    engine::drone::Stage st;
    st.halfWidth = float(s.cam.halfWidth);
    st.eyeZ = s.cam.eye.z;
    st.floorBack = s.cam.floorBack;
    st.ceiling = 2.3f;
    return st;
}
// The drone flown `seconds` at 120 BPM over the stage's dancers, in shot `shot` from the start; its parts and camera
// put on the stage.
void flyDrone(render::DancerStage& s, engine::drone::Shot shot, double seconds, std::uint64_t seed = 3) {
    engine::drone::Drone d(seed);
    d.set(true);
    const engine::drone::Stage st = droneStage(s);
    double beat = 0.2;
    for (int i = 0; i < int(seconds * 60); ++i) {
        beat += 2.0 / 60.0;
        if (i == 1) d.setShot(shot);
        d.step(1.0 / 60.0, beat, 2.0, st, s.bodies.data(), s.bodyCount);
    }
    s.drone.clear();
    d.parts(s.drone);
    const engine::drone::View v = d.view();
    s.droneCam.feed = d.feed();
    s.droneCam.eye = v.eye;
    s.droneCam.forward = v.forward;
    s.droneCam.up = v.up;
    s.droneCam.fovY = v.fovY;
    s.droneCam.roomHalfWidth = float(s.cam.halfWidth) * 1.6f;
    s.droneCam.roomTop = 4.0f;
    s.droneCam.roomFront = s.cam.eye.z + 0.8f;
}
}  // namespace

TEST_CASE("dancers: the camera drone: drawn on the stage, its view in a picture in picture bottom right") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    render::DancerStage base = stageWith(3, W, H, 1.0f);
    fillVisuals(out);
    encodeOnce(p, q, out, base);
    const auto plain = read(out);
    CHECK(!p.lastDroneView());

    render::DancerStage s = base;
    flyDrone(s, engine::drone::Shot::Overhead, 6.0);
    REQUIRE(s.droneCam.feed == doctest::Approx(1.0f));
    REQUIRE(!s.drone.empty());
    fillVisuals(out);
    encodeOnce(p, q, out, s);
    CHECK(p.lastDroneView());
    const auto with = read(out);
    const auto r = p.pipRect();
    CHECK(r[2] <= float(W));
    CHECK(r[3] <= float(H));
    CHECK(r[0] > float(W) * 0.6f);  // bottom right
    CHECK(r[1] > float(H) * 0.5f);
    // Inside the picture: (nearly) all of it changed; outside it, only where the drone (and its shadow) are.
    int inChanged = 0, inAll = 0, outChanged = 0, outAll = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const std::size_t i = std::size_t(y * W + x) * 4;
            const int diff = std::abs(int(with[i]) - int(plain[i])) + std::abs(int(with[i + 1]) - int(plain[i + 1])) +
                             std::abs(int(with[i + 2]) - int(plain[i + 2]));
            const bool in = float(x) > r[0] + 3 && float(x) < r[2] - 3 && float(y) > r[1] + 3 && float(y) < r[3] - 3;
            const bool nearPip = float(x) > r[0] - 20 && float(y) > r[1] - 20;  // its shadow
            if (in) {
                ++inAll;
                inChanged += diff > 12;
            } else if (!nearPip) {
                ++outAll;
                outChanged += diff > 12;
            }
        }
    CHECK(inChanged > inAll * 0.9);
    CHECK(outChanged > 30);              // the drone itself
    CHECK(outChanged < outAll * 0.05);   // and not much else

    // No feed: no picture (the drone still drawn).
    s.droneCam.feed = 0.0f;
    fillVisuals(out);
    encodeOnce(p, q, out, s);
    CHECK(!p.lastDroneView());
    const auto noPip = read(out);
    const std::size_t mid = std::size_t(int((r[1] + r[3]) / 2) * W + int((r[0] + r[2]) / 2)) * 4;
    CHECK(noPip[mid] == plain[mid]);
    out->release();
    q->release();
}

// Hearts (Peter 2026-11-30: "the view it chooses doesn't let you see the hearts"; then "the hearts in the drone view
// look weird and different and pink"): a heart sent by a dancer, moving as the app's do (rising over them, coming
// towards the audience), the drone glancing at it and them. The soap heart (the frame's own: a copy of its sim, moved
// to where the drone sees it on stage, Sim::moveHeart) is composited over the drone's view (DancerStage::droneOverlay)
// where projectDroneView puts it, and nowhere in the stage camera's view. REFORCE_DRONE_VIEWS=dir: a sheet of its view
// over the glance (dir/heart_view.png).
TEST_CASE("dancers: the drone glancing at a heart sees it, and the sender") {
    if (!device()) return;
    const int W = 1280, H = 720;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    MTL::Texture* view = makeOutput(int(p.droneView()->width()), int(p.droneView()->height()));
    const int VW = int(view->width()), VH = int(view->height());
    const double VA = double(VW) / double(VH);
    render::BubblePipeline soap(device(), uint32_t(VW), uint32_t(VH));
    engine::bubbles::Sim hearts(engine::bubbles::guestHearts().settings, double(W) / H, 0.0);
    const std::uint32_t heartId = hearts.placeHeart(0.5 * W / H, 0.4, 0.04);
    REQUIRE(heartId != 0);
    render::BubbleLook look;
    look.tint = 0.15f;
    const char* dir = std::getenv("REFORCE_DRONE_VIEWS");
    std::vector<std::uint8_t> sheet(std::size_t(VW) * 2 * VH * 2 * 4, 0);
    for (int shot = 0; shot < engine::drone::kShots; ++shot) {
        render::DancerStage base = stageWith(3, W, H, 1.0f);
        engine::drone::Drone d(3);
        d.set(true);
        const engine::drone::Stage st = droneStage(base);
        double beat = 0.2;
        const int who = 0;
        const engine::dance::BodyOut& sender = base.bodies[std::size_t(who)];
        engine::dance::V3 heart{sender.rootFloor.x, sender.headTop + 0.15f, sender.rootFloor.z};
        const float r = 0.085f;  // a half's radius on stage
        int shown = 0, seenBoth = 0, frames = 0;
        auto draw = [&](render::DancerStage& s, std::vector<std::uint8_t>& px) {
            fillVisuals(out);
            MTL::CommandBuffer* cmd = q->commandBuffer();
            p.encode(cmd, out, s, false);
            MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
            blit->copyFromTexture(p.droneView(), view);
            blit->endEncoding();
            cmd->commit();
            cmd->waitUntilCompleted();
            px = read(view);
        };
        for (int i = 0; i < int(9.0 * 60); ++i) {
            beat += 2.0 / 60.0;
            if (i == 1) d.setShot(engine::drone::Shot(shot));
            const bool glancing = i >= 5 * 60;
            if (i == 5 * 60) d.glance();
            if (glancing) {
                heart.y += 0.25f / 60.0f;
                heart.z += 0.2f / 60.0f;
            }
            d.aim(-1, glancing ? who : -1, glancing ? &heart : nullptr);
            d.step(1.0 / 60.0, beat, 2.0, st, base.bodies.data(), base.bodyCount);
            const int g = i - 5 * 60;
            if (!glancing || g % 30 != 15 || g > int(engine::drone::kGlanceSeconds * 60) - 40) continue;
            render::DancerStage s = base;
            s.drone.clear();
            d.parts(s.drone);
            const engine::drone::View v = d.view();
            s.droneCam.feed = 1.0f;
            s.droneCam.eye = v.eye;
            s.droneCam.forward = v.forward;
            s.droneCam.up = v.up;
            s.droneCam.fovY = v.fovY;
            s.droneCam.roomHalfWidth = float(s.cam.halfWidth) * 1.6f;
            s.droneCam.roomTop = 4.0f;
            s.droneCam.roomFront = s.cam.eye.z + 0.8f;
            // The heart and the sender's head in its picture?
            double hu = 0, hv = 0, hpu = 0, su = 0, sv = 0, spu = 0;
            const bool hIn = render::projectDroneView(s.droneCam, VA, heart, hu, hv, hpu) && hu > 0.04 && hu < 0.96 &&
                             hv > 0.04 && hv < 0.96;
            const bool sIn = render::projectDroneView(s.droneCam, VA, sender.headCenter, su, sv, spu) && su > 0.04 &&
                             su < 0.96 && sv > 0.04 && sv < 0.96;
            ++frames;
            seenBoth += hIn && sIn;
            // The soap heart over its view, where the projection says.
            std::vector<std::uint8_t> without, with;
            draw(s, without);
            const auto frameWithout = read(out);
            engine::bubbles::Sim moved = hearts;
            REQUIRE(moved.moveHeart(heartId, hu * VA, hv, r * hpu));
            s.droneOverlay = [&](MTL::CommandBuffer* cmd, MTL::Texture* t, MTL::Texture*) { soap.encodeComposite(cmd, t, moved, look, false, nullptr, false); };
            draw(s, with);
            const auto frameWith = read(out);
            int changed = 0;
            double cx = 0, cy = 0;
            for (int y = 0; y < VH; ++y)
                for (int x = 0; x < VW; ++x) {
                    const std::size_t k = std::size_t(y * VW + x) * 4;
                    if (std::abs(int(with[k]) - int(without[k])) + std::abs(int(with[k + 1]) - int(without[k + 1])) +
                            std::abs(int(with[k + 2]) - int(without[k + 2])) > 24) {
                        ++changed;
                        cx += x;
                        cy += y;
                    }
                }
            if (changed > 30 && hIn) {
                cx /= changed;
                cy /= changed;
                // (a heart's middle is a little above its halves' centers' box: allow a heart's size)
                const double tol = 3.0 * r * hpu * VH + 4.0;
                shown += std::fabs(cx - hu * VW) < tol && std::fabs(cy - hv * VH) < tol;
            }
            // The stage camera's view outside the picture: untouched.
            const auto pr = p.pipRect();
            int outside = 0;
            for (int y = 0; y < H; y += 2)
                for (int x = 0; x < W; x += 2) {
                    if (float(x) > pr[0] - 24 && float(y) > pr[1] - 24) continue;
                    const std::size_t k = std::size_t(y * W + x) * 4;
                    outside += frameWith[k] != frameWithout[k] || frameWith[k + 2] != frameWithout[k + 2];
                }
            CHECK(outside == 0);
            if (dir && shot == 0 && frames <= 4) {
                const int vx = ((frames - 1) % 2) * VW, vy = ((frames - 1) / 2) * VH;
                for (int y = 0; y < VH; ++y)
                    std::copy_n(with.begin() + std::ptrdiff_t(y) * VW * 4, VW * 4,
                                sheet.begin() + (std::ptrdiff_t(vy + y) * VW * 2 + vx) * 4);
            }
        }
        INFO("shot ", engine::drone::shotName(engine::drone::Shot(shot)), ": both in view ", seenBoth, " / ", frames,
             ", heart drawn there ", shown);
        REQUIRE(frames >= 4);
        CHECK(seenBoth >= frames - 1);  // (the first, still turning, may miss)
        CHECK(shown >= frames - 1);
    }
    if (dir) CHECK(render::writePngBgra8(std::string(dir) + "/heart_view.png", sheet.data(), VW * 2, VH * 2, std::size_t(VW) * 2 * 4));
    view->release();
    out->release();
    q->release();
}

// Swapped views (Peter 2026-11-30): the drone's view, drawn at the frame's size, is the frame (outside the picture
// exactly, but for its viewfinder marks: corners and REC, there now), and the picture shows the stage camera's frame
// (no marks).
TEST_CASE("dancers: swapped, the drone's view is the frame and the stage camera's is in the picture") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    REQUIRE(p.droneFullView());
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    MTL::Texture* full = makeOutput(W, H);
    render::DancerStage s = stageWith(3, W, H, 1.0f);
    flyDrone(s, engine::drone::Shot::Orbit, 6.0);
    s.dronePictureLater = true;
    // The stage camera's frame, as usual (the picture left for later and not drawn).
    fillVisuals(out);
    encodeOnce(p, q, out, s);
    CHECK(!p.lastDroneSwap());
    const auto stage = read(out);
    // Swapped.
    s.droneSwap = true;
    fillVisuals(out);
    {
        MTL::CommandBuffer* cmd = q->commandBuffer();
        p.encode(cmd, out, s, false);
        p.encodeDronePicture(cmd, out, s, false);
        MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
        blit->copyFromTexture(p.droneFullView(), full);
        blit->endEncoding();
        cmd->commit();
        cmd->waitUntilCompleted();
        REQUIRE(cmd->status() != MTL::CommandBufferStatusError);
    }
    CHECK(p.lastDroneSwap());
    const auto swapped = read(out);
    const auto view = read(full);
    const auto r = p.pipRect();
    int outside = 0, same = 0, inside = 0, fromView = 0, diffStage = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const std::size_t i = std::size_t(y * W + x) * 4;
            auto diff = [&](const std::vector<std::uint8_t>& a) {
                return std::abs(int(swapped[i]) - int(a[i])) + std::abs(int(swapped[i + 1]) - int(a[i + 1])) +
                       std::abs(int(swapped[i + 2]) - int(a[i + 2]));
            };
            const bool pip = float(x) > r[0] - 24 && float(y) > r[1] - 24;  // (with its shadow)
            if (!pip) {
                ++outside;
                same += diff(view) == 0;
                diffStage += diff(stage) > 12;
            } else if (float(x) > r[0] + 4 && float(x) < r[2] - 4 && float(y) > r[1] + 4 && float(y) < r[3] - 4) {
                ++inside;
                fromView += diff(view) <= 4;
            }
        }
    CHECK(same > outside * 98 / 100);        // the frame is the drone's view (but for its marks)
    // Its viewfinder corner, top left, on the frame (white), at twice the picture's size.
    {
        const float sc = 2.0f * float(H) / 1080.0f;
        const int bx = int(12.0f * sc + 1.0f * sc), by = int(12.0f * sc + 10.0f * sc);
        const std::size_t i = std::size_t(by * W + bx) * 4;
        CHECK(int(swapped[i]) + swapped[i + 1] + swapped[i + 2] > 600);
    }
    // No corners in the picture: where the picture's top left corner mark would be it is the frame's own.
    {
        const float sc = float(H) / 1080.0f;
        int white = 0;
        for (int dy = 0; dy < int(20.0f * sc) + 2; ++dy)
            for (int dx = 0; dx < int(3.0f * sc) + 2; ++dx) {
                const int x = int(r[0] + 12.0f * sc) + dx, y = int(r[1] + 12.0f * sc) + dy;
                const std::size_t i = std::size_t(y * W + x) * 4;
                white += int(swapped[i]) + swapped[i + 1] + swapped[i + 2] > 690;
            }
        CHECK(white == 0);
    }
    CHECK(diffStage > outside / 3);          // (which is not the stage camera's)
    CHECK(fromView < inside / 4);            // the picture is something else: the stage camera's frame
    // Its view really is the drone's: the room it sees is opaque all over.
    int opaque = 0;
    for (std::size_t i = 3; i < view.size(); i += 4) opaque += view[i] > 250;
    CHECK(opaque > int(view.size() / 4) * 95 / 100);
    full->release();
    out->release();
    q->release();
}

TEST_CASE("dancers: the camera drone's view costs little at 1920x1080") {
    if (!device()) return;
    const int W = 1920, H = 1080;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    render::DancerStage plain = stageWith(5, W, H, 1.0f);
    render::DancerStage with = plain;
    flyDrone(with, engine::drone::Shot::Orbit, 6.0);
    auto avg = [&](const render::DancerStage& s) {
        double sum = 0;
        for (int i = 0; i < 3; ++i) encodeOnce(p, q, out, s);  // warm up
        for (int i = 0; i < 20; ++i) sum += encodeOnce(p, q, out, s);
        return sum / 20.0;
    };
    const double a = avg(plain), b = avg(with);
    MESSAGE("stage alone " << a << " ms, with the drone and its view " << b << " ms");
    CHECK(b - a < 2.0);
    // The dancers' reflections in its view (DancerStage::droneReflections; Peter 2026-12-06: what do they cost?), in
    // the picture in picture and swapped (its view the whole frame). Best of three runs each, so contention shows less.
    CHECK(with.droneReflections);  // on to start (Peter 2026-12-06)
    render::DancerStage none = with;
    none.droneReflections = false;
    render::DancerStage refl = with;
    render::DancerStage sw = none;
    sw.droneSwap = true;
    render::DancerStage swRefl = with;
    swRefl.droneSwap = true;
    REQUIRE(with.reflection > 0.0f);
    auto best = [&](const render::DancerStage& s) {
        double m = 1e9;
        for (int k = 0; k < 3; ++k) m = std::min(m, avg(s));
        return m;
    };
    const double pip = best(none), pipR = best(refl), full = best(sw), fullR = best(swRefl);
    MESSAGE("drone reflections: picture in picture " << pip << " -> " << pipR << " ms (+" << pipR - pip
                                                     << "), swapped " << full << " -> " << fullR << " ms (+"
                                                     << fullR - full << ")");
    CHECK(pipR - pip < 1.0);
    CHECK(fullR - full < 2.0);
    out->release();
    q->release();
}

// Not part of the suite: each drone shot at four moments (1, 2.5, 4.5 and 7 s in), the frame with its picture in
// picture and, larger, the drone's view alone (REFORCE_DRONE_VIEWS=dir).
// Run: REFORCE_DRONE_VIEWS=/tmp/x reforce_render_tests -tc="*drone views*" --no-skip
TEST_CASE("dancers: drone views" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_DRONE_VIEWS");
    if (!device() || !dir) return;
    const int W = 1280, H = 720;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    MTL::Texture* view = makeOutput(int(p.droneView()->width()), int(p.droneView()->height()));
    const int VW = int(view->width()), VH = int(view->height());
    render::DancerStage base = stageWith(5, W, H, 1.0f);
    const bool fog = std::getenv("REFORCE_DRONE_FOG") != nullptr;
    if (fog) {
        base.fx.fogCover = base.fx.fogDensity = 1.0f;
        base.fx.fogTime = 3.0f;
        base.fx.grid.assign(std::size_t(engine::stagefx::kGridW * engine::stagefx::kGridH), 0.0f);
        base.fx.gridX0 = -float(base.cam.halfWidth) * 1.6f;
        base.fx.gridX1 = float(base.cam.halfWidth) * 1.6f;
        base.fx.gridZ0 = -2.0f;
        base.fx.gridZ1 = 2.0f;
    }
    const double moments[4] = {1.0, 2.5, 4.5, 7.0};
    for (int k = 0; k < engine::drone::kShots; ++k) {
        const auto shot = engine::drone::Shot(k);
        std::vector<std::uint8_t> sheet(std::size_t(W) * H * 4, 0), views(std::size_t(VW) * 2 * VH * 2 * 4, 0);
        for (int m = 0; m < 4; ++m) {
            render::DancerStage s = base;
            flyDrone(s, shot, 4.0 + moments[m]);
            fillVisuals(out);
            MTL::CommandBuffer* cmd = q->commandBuffer();
            p.encode(cmd, out, s, false);
            MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
            blit->copyFromTexture(p.droneView(), view);
            blit->endEncoding();
            cmd->commit();
            cmd->waitUntilCompleted();
            const auto px = read(out);
            const auto vp = read(view);
            if (std::getenv("REFORCE_DRONE_FULL"))
                render::writePngBgra8(std::string(dir) + "/" + std::to_string(k) + "_full" + std::to_string(m) + ".png",
                                      px.data(), W, H, std::size_t(W) * 4);
            // The frame at half size in its quarter of the sheet.
            const int ox = (m % 2) * (W / 2), oy = (m / 2) * (H / 2);
            for (int y = 0; y < H / 2; ++y)
                for (int x = 0; x < W / 2; ++x)
                    std::copy_n(px.begin() + (std::ptrdiff_t(y * 2) * W + x * 2) * 4, 4,
                                sheet.begin() + (std::ptrdiff_t(oy + y) * W + ox + x) * 4);
            const int vx = (m % 2) * VW, vy = (m / 2) * VH;
            for (int y = 0; y < VH; ++y)
                std::copy_n(vp.begin() + std::ptrdiff_t(y) * VW * 4, VW * 4,
                            views.begin() + (std::ptrdiff_t(vy + y) * VW * 2 + vx) * 4);
        }
        const std::string name = std::string(dir) + "/" + std::to_string(k) + "_" + engine::drone::shotName(shot);
        CHECK(render::writePngBgra8(name + "_frame.png", sheet.data(), W, H, std::size_t(W) * 4));
        CHECK(render::writePngBgra8(name + "_view.png", views.data(), VW * 2, VH * 2, std::size_t(VW) * 2 * 4));
    }
    view->release();
    out->release();
    q->release();
}

namespace {
// A cloud of CO2 smoke puffs (co2style linger): `n` puffs of radius `r` scattered in the box [x0, x1] x [y0, y1] x
// [z0, z1] (seeded), `mass` each, settled (warm, a while old).
void addPuffs(render::DancerStage& st, int n, float r, float mass, float x0, float x1, float y0, float y1, float z0,
              float z1) {
    std::uint32_t h = 12345u;
    auto rnd = [&h] {
        h = h * 1664525u + 1013904223u;
        return float(h >> 8) / float(1u << 24);
    };
    for (int i = 0; i < n; ++i) {
        engine::stagefx::Puff p;
        p.p = {x0 + (x1 - x0) * rnd(), y0 + (y1 - y0) * rnd(), z0 + (z1 - z0) * rnd()};
        p.r = r;
        p.mass = mass;
        p.age = 10.0f;
        p.cold = 0.2f;
        p.seed = rnd();
        st.fx.puffs.push_back(p);
    }
    st.fx.grid.assign(std::size_t(engine::stagefx::kGridW * engine::stagefx::kGridH), 0.0f);
    st.fx.gridX0 = -float(st.cam.halfWidth) * 1.6f;
    st.fx.gridX1 = float(st.cam.halfWidth) * 1.6f;
    st.fx.gridZ0 = -2.0f;
    st.fx.gridZ1 = 2.0f;
}
// The smoke a CO2 blast leaves `seconds` after it fired (engine::stagefx::Fog, the stage of `st`).
std::vector<engine::stagefx::Puff> blastPuffs(const render::DancerStage& st, double seconds, int blasts = 1) {
    engine::stagefx::Fog f;
    engine::stagefx::Stage s;
    s.halfWidth = float(st.cam.halfWidth);
    s.eyeZ = st.cam.eye.z;
    double beat = 0.5;
    for (int b = 0; b < blasts; ++b) {
        f.fireCo2();
        const double gap = b + 1 < blasts ? 6.0 : seconds;
        for (int i = 0; i < int(std::lround(gap * 60)); ++i) {
            beat += 2.0 / 60.0;
            f.step(1.0 / 60.0, beat, 2.0, s, st.bodies.data(), st.bodyCount);
        }
    }
    return f.puffs();
}
}  // namespace

TEST_CASE("dancers: CO2 smoke puffs show where they are, soft, never darken; off exactly as before") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(1, W, H, 1.0f);
    std::uint8_t bg = 12;
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, bg, bg, bg);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto lumAt = [&](const std::vector<std::uint8_t>& v, int x, int y) {
        const std::size_t i = std::size_t((std::clamp(y, 0, H - 1) * W + std::clamp(x, 0, W - 1)) * 4);
        return int(v[i]) + int(v[i + 1]) + int(v[i + 2]);
    };
    auto lum = [&](const std::vector<std::uint8_t>& v, V3 w) {
        const V3 s = engine::projectStage(base.cam, w);
        return lumAt(v, int(s.x * W), int(s.y * H));
    };
    // The mean change over the cloud's middle (a grid of points at z -1.2).
    auto gain = [&](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        double g = 0;
        int n = 0;
        for (float x = -1.3f; x <= -0.5f; x += 0.1f)
            for (float y = 1.7f; y <= 2.7f; y += 0.1f, ++n) g += lum(b, {x, y, -1.2f}) - lum(a, {x, y, -1.2f});
        return g / n;
    };
    const auto plain = renderWith(base);
    render::DancerStage st = base;
    addPuffs(st, 60, 0.45f, 0.6f, -1.6f, -0.2f, 1.4f, 3.0f, -1.6f, -0.8f);
    const auto smoky = renderWith(st);
    // Over the cloud (dark visuals behind): lighter.
    const double over = gain(plain, smoky);
    INFO("smoke over dark visuals: +" << over);
    CHECK(over > 40);
    // Elsewhere: as it was.
    CHECK(std::abs(lum(smoky, {1.2f, 2.2f, -1.2f}) - lum(plain, {1.2f, 2.2f, -1.2f})) < 4);
    CHECK(std::abs(lum(smoky, {0.8f, 0.3f, 0.5f}) - lum(plain, {0.8f, 0.3f, 0.5f})) < 4);
    // Soft, billowy: not one flat color over the cloud.
    {
        double s = 0, s2 = 0;
        int n = 0;
        for (float x = -1.2f; x <= -0.6f; x += 0.02f, ++n) {
            const double d = lum(smoky, {x, 2.2f, -1.2f});
            s += d;
            s2 += d * d;
        }
        const double sd = std::sqrt(std::max(0.0, s2 / n - (s / n) * (s / n)));
        INFO("spread across the cloud " << sd);
        CHECK(sd > 4);
    }
    // Never a dark smear: over bright visuals it is not darker (thin smoke glows with the light behind it).
    bg = 200;
    const auto brightPlain = renderWith(base);
    const auto brightSmoky = renderWith(st);
    const double overBright = gain(brightPlain, brightSmoky);
    INFO("smoke over bright visuals: " << overBright);
    CHECK(overBright > -12);
    bg = 12;
    // Behind the dancer: hidden by the dancer (soft particles: the stage's distance), not drawn over it.
    {
        const auto& body = base.bodies[0];
        const V3 chest{body.rootFloor.x, 0.75f, body.rootFloor.z};
        render::DancerStage behind = base;
        addPuffs(behind, 6, 0.3f, 1.0f, chest.x - 0.05f, chest.x + 0.05f, 0.7f, 0.8f, chest.z - 1.0f, chest.z - 0.9f);
        render::DancerStage before = base;
        addPuffs(before, 6, 0.3f, 1.0f, chest.x - 0.05f, chest.x + 0.05f, 0.7f, 0.8f, chest.z + 0.9f, chest.z + 1.0f);
        const auto b = renderWith(behind), f = renderWith(before);
        const V3 s = engine::projectStage(base.cam, chest);
        const int cx = int(s.x * W), cy = int(s.y * H);
        int changedBehind = 0, changedBefore = 0;
        for (int dy = -3; dy <= 3; ++dy)
            for (int dx = -3; dx <= 3; ++dx) {
                changedBehind += std::abs(lumAt(b, cx + dx, cy + dy) - lumAt(plain, cx + dx, cy + dy)) > 6;
                changedBefore += std::abs(lumAt(f, cx + dx, cy + dy) - lumAt(plain, cx + dx, cy + dy)) > 6;
            }
        INFO("the dancer's chest changed: smoke behind " << changedBehind << ", in front " << changedBefore);
        CHECK(changedBehind <= 2);
        CHECK(changedBefore > 30);
    }
    // A real blast, a second in (the jets blowing), three (the heads up high) and twelve (on the floor): drawn.
    for (double t : {1.0, 3.0, 12.0}) {
        render::DancerStage blast = base;
        blast.fx.puffs = blastPuffs(base, t);
        addPuffs(blast, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        REQUIRE(!blast.fx.puffs.empty());
        const auto v = renderWith(blast);
        long long sum = 0, sum0 = 0;
        for (int y = 0; y < H; y += 2)
            for (int x = 0; x < W; x += 2) {
                sum += lumAt(v, x, y);
                sum0 += lumAt(plain, x, y);
            }
        INFO(t << " s after a blast: mean " << double(sum) / (W * H / 4) << " vs " << double(sum0) / (W * H / 4));
        CHECK(sum > sum0 + (W * H / 4) * 10);
    }
    // Off (no puffs): exactly as before.
    st.fx.puffs.clear();
    st.fx.grid.clear();
    CHECK(renderWith(st) == plain);
    out->release();
    q->release();
}

TEST_CASE("dancers: CO2 smoke settled on the lit disco floor colors it without blowing it out") {
    // Peter 2026-12-01: "when this new CO2 descends on top of the disco floor ... it gets quite bright". Measured live
    // then: the floor's mean went from 52 to 164 of 255 with 13 % of it blown out (stacked puffs added up to nearly
    // twice their light, and the tiles lit them at 1.5).
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(0, W, H, 1.0f);  // the disco floor fully lit, nobody on it
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 12, 12, 12);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    const auto plain = renderWith(base);
    render::DancerStage st = base;
    // A dense, settled bank on the floor: many overlapping puffs low over it.
    addPuffs(st, 260, 0.4f, 0.8f, -2.2f, 2.2f, 0.05f, 0.7f, -1.6f, 0.4f);
    const auto smoky = renderWith(st);
    // The floor's part of the frame (below the floor's back edge).
    const int y0 = int(engine::projectStage(base.cam, {0.0f, 0.0f, -1.6f}).y * H) + 4;
    double meanPlain = 0, meanSmoky = 0;
    int n = 0, blown = 0, blownPlain = 0;
    for (int y = std::max(0, y0); y < H; ++y)
        for (int x = 0; x < W; ++x, ++n) {
            const std::size_t i = std::size_t((y * W + x) * 4);
            meanPlain += (plain[i] + plain[i + 1] + plain[i + 2]) / 3.0;
            meanSmoky += (smoky[i] + smoky[i + 1] + smoky[i + 2]) / 3.0;
            blown += std::max({smoky[i], smoky[i + 1], smoky[i + 2]}) >= 250;
            blownPlain += std::max({plain[i], plain[i + 1], plain[i + 2]}) >= 250;
        }
    REQUIRE(n > 0);
    meanPlain /= n;
    meanSmoky /= n;
    INFO("floor mean " << meanPlain << " -> " << meanSmoky << ", blown " << blownPlain << " -> " << blown << " of " << n);
    CHECK(meanSmoky > meanPlain + 5);           // it shows, lit
    CHECK(meanSmoky < meanPlain * 1.8 + 20);    // ... without piling up past its own light
    CHECK(blown <= blownPlain + n / 200);       // nothing more blown out (half a percent at most)
    out->release();
    q->release();
}

TEST_CASE("dancers: CO2 smoke puffs cost at 1920x1080 (five dancers)") {
    if (!device()) return;
    const int W = 1920, H = 1080;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    fill(out, 40, 80, 120);
    render::DancerStage st = stageWith(5, W, H, 1);
    auto measure = [&](const render::DancerStage& s, double* worst = nullptr) {
        double sum = 0, most = 0;
        int n = 0;
        for (int f = 0; f < 40; ++f) {
            NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
            const double ms = encodeOnce(p, q, out, s);
            if (f >= 8) {
                sum += ms;
                most = std::max(most, ms);
                ++n;
            }
            pool->release();
        }
        if (worst) *worst = most;
        return sum / n;
    };
    const double without = measure(st);
    // Through a blast's life (the jets, the clouds coming down, on the floor) and blast after blast.
    double total = 0, worstExtra = 0;
    int n = 0;
    std::string where;
    for (auto [t, blasts] : {std::pair{1.0, 1}, {3.0, 1}, {6.0, 1}, {9.0, 1}, {14.0, 1}, {25.0, 1}, {3.0, 3}, {9.0, 3}}) {
        render::DancerStage s = st;
        s.fx.puffs = blastPuffs(st, t, blasts);
        addPuffs(s, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        double worst = 0;
        const double ms = measure(s, &worst);
        MESSAGE("  " << blasts << " blast(s), " << t << " s on: " << s.fx.puffs.size() << " puffs, " << ms - without
                     << " ms more (worst frame " << worst << ")");
        if (blasts == 1) {
            total += ms - without;
            ++n;
        }
        worstExtra = std::max(worstExtra, ms - without);
    }
    MESSAGE("1920x1080, 5 dancers: " << without << " ms GPU; the CO2 smoke " << total / n << " ms more on average over a "
                                     << "blast's life, at most " << worstExtra);
    // Lasers lighting it: 33 beams (three fans of 11, as Fan) through a blast's clouds coming down.
    {
        render::DancerStage s = st;
        s.fx.puffs = blastPuffs(st, 9.0, 1);
        addPuffs(s, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        const double smokeOnly = measure(s);
        for (int pr = 0; pr < 3; ++pr)
            for (int i = 0; i < 11; ++i) {
                engine::stagefx::Streak l;
                l.kind = engine::stagefx::Streak::Laser;
                l.a = {-1.2f + 1.2f * float(pr), 2.4f, -1.9f};
                l.b = {-3.0f + 0.6f * float(i) + 0.3f * float(pr), 0.0f, 2.0f};
                l.widthA = l.widthB = 0.006f;
                l.color = {0.1f, 1.0f, 0.2f};
                l.bright = 1.0f;
                s.fx.streaks.push_back(l);
            }
        double worst = 0;
        const double withLasers = measure(s, &worst);
        render::DancerStage noSmoke = st;
        noSmoke.fx.streaks = s.fx.streaks;
        const double lasersOnly = measure(noSmoke);
        MESSAGE("  33 laser beams in the smoke: " << withLasers - smokeOnly - (lasersOnly - without)
                                                 << " ms more than the smoke and the beams apart (worst frame " << worst << ")");
        PERF_BUDGET(withLasers - smokeOnly - (lasersOnly - without) < 1.5);  // about .8 here; loose (shared GPU)
    }
    // Laser sheets: three stacked (Layers) in clear air, and through a blast's clouds coming down.
    {
        engine::stagefx::Sheets sh;
        sh.set(true);
        for (double b = 0.0; b < 1.5; b += 1.0 / 60.0) {
            sh.step(1.0 / 60.0, b, 0.0);
            sh.setPattern(engine::stagefx::Sheets::Pattern::Layers);
        }
        render::DancerStage air = st, smoky = st;
        sh.sheets(engine::stagefx::Stage{float(st.cam.halfWidth), float(st.cam.eye.z)}, "green", air.fx.sheets,
                  air.fx.streaks);
        smoky.fx.puffs = blastPuffs(st, 9.0, 1);
        addPuffs(smoky, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        const double smokeOnly = measure(smoky);
        smoky.fx.sheets = air.fx.sheets;
        smoky.fx.streaks = air.fx.streaks;
        const double sheetsAir = measure(air) - without;
        double worst = 0;
        const double sheetsSmoke = measure(smoky, &worst) - smokeOnly;
        MESSAGE("  3 laser sheets: " << sheetsAir << " ms in clear air, " << sheetsSmoke
                                     << " ms more through the smoke (worst frame " << worst << ")");
        PERF_BUDGET(sheetsAir < 1.0);
        PERF_BUDGET(sheetsSmoke < 2.0);
    }
    // The mirror ball lit through a blast's clouds coming down (its beams again, lit by the smoke).
    {
        render::DancerStage ball = st;
        ball.fx.ballCenter = {0.0f, 2.4f, -0.9f};
        ball.fx.ballRadius = 0.2f;
        ball.fx.ballLight[0] = ball.fx.ballLight[1] = 1.0f;
        render::DancerStage smokyBall = ball, smoky = st;
        smoky.fx.puffs = blastPuffs(st, 9.0, 1);
        addPuffs(smoky, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        smokyBall.fx.puffs = smoky.fx.puffs;
        smokyBall.fx.grid = smoky.fx.grid;
        smokyBall.fx.gridX0 = smoky.fx.gridX0;
        smokyBall.fx.gridX1 = smoky.fx.gridX1;
        smokyBall.fx.gridZ0 = smoky.fx.gridZ0;
        smokyBall.fx.gridZ1 = smoky.fx.gridZ1;
        render::DancerStage before = smokyBall;
        before.fx.ballSmoke = 0.0f;  // (the ball lit in the smoke as before: its spots catching in the puffs)
        const double ballOnly = measure(ball) - without, smokeOnly = measure(smoky), was = measure(before);
        double worst = 0;
        const double now = measure(smokyBall, &worst);
        const double extra = now - was;
        MESSAGE("  the mirror ball lit in the smoke: " << was - smokeOnly - ballOnly << " ms over the two apart before; "
                                                      << "its beams in the smoke " << extra << " ms more (worst frame "
                                                      << worst << ")");
        PERF_BUDGET(extra < 1.5);
    }
    PERF_BUDGET(total / n < 1.5);  // loose (shared GPU)
    PERF_BUDGET(worstExtra < 3.0);
    out->release();
    q->release();
}

TEST_CASE("dancers: lasers light the CO2 smoke in their color along their line; smoke in front hides a beam") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(0, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 12, 12, 12);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto px = [&](const std::vector<std::uint8_t>& v, V3 w) {
        const V3 s = engine::projectStage(base.cam, w);
        const int x = std::clamp(int(s.x * W), 0, W - 1), y = std::clamp(int(s.y * H), 0, H - 1);
        const std::size_t i = std::size_t((y * W + x) * 4);
        return std::array<int, 3>{v[i + 2], v[i + 1], v[i]};  // r, g, b
    };
    auto beam = [](V3 a, V3 b) {
        engine::stagefx::Streak l;
        l.kind = engine::stagefx::Streak::Laser;
        l.a = a;
        l.b = b;
        l.widthA = l.widthB = 0.006f;
        l.color = {0.1f, 1.0f, 0.2f};
        l.bright = 1.0f;
        return l;
    };
    // A green beam straight through a cloud (z -1.2, the cloud -1.6 .. -.8).
    render::DancerStage smoke = base;
    addPuffs(smoke, 60, 0.45f, 0.6f, -1.6f, -0.2f, 1.4f, 3.0f, -1.6f, -0.8f);
    render::DancerStage lit = smoke;
    lit.fx.streaks.push_back(beam({-2.2f, 2.2f, -1.2f}, {1.8f, 2.2f, -1.2f}));
    const auto s0 = renderWith(smoke), s1 = renderWith(lit);
    // Near its line in the cloud: the smoke glows green (more green than red or blue added), over a band, not a hairline.
    int near = 0, nearRB = 0;
    for (float x = -1.2f; x <= -0.6f; x += 0.1f)
        for (float dy : {-0.05f, 0.0f, 0.05f}) {
            const auto a = px(s0, {x, 2.2f + dy, -1.2f}), b = px(s1, {x, 2.2f + dy, -1.2f});
            near += b[1] - a[1];
            nearRB += (b[0] - a[0]) + (b[2] - a[2]);
        }
    near /= 21;
    nearRB /= 42;
    // Far from it (half a unit below, still in the cloud): hardly any.
    int far = 0;
    for (float x = -1.2f; x <= -0.6f; x += 0.1f) {
        const auto a = px(s0, {x, 1.7f, -1.2f}), b = px(s1, {x, 1.7f, -1.2f});
        far += std::abs(b[1] - a[1]);
    }
    far /= 7;
    INFO("green added near the beam in the smoke " << near << " (red / blue " << nearRB << "), far from it " << far);
    CHECK(near > 40);
    CHECK(near > 3 * nearRB);
    CHECK(far < 6);
    // A beam behind a cloud (z -1.9, the cloud -.6 .. .2 in front of it): hidden by it, not brightened.
    render::DancerStage behind = base;
    behind.fx.streaks.push_back(beam({-2.2f, 1.6f, -1.9f}, {1.8f, 1.6f, -1.9f}));
    render::DancerStage behindSmoke = behind;
    addPuffs(behindSmoke, 60, 0.4f, 1.0f, -1.4f, -0.2f, 1.2f, 2.0f, -0.6f, 0.2f);
    render::DancerStage cloudOnly = base;
    addPuffs(cloudOnly, 60, 0.4f, 1.0f, -1.4f, -0.2f, 1.2f, 2.0f, -0.6f, 0.2f);
    const auto b0 = renderWith(behind), b1 = renderWith(behindSmoke), c1 = renderWith(cloudOnly);
    int clear = 0, hidden = 0;
    for (float x = -1.0f; x <= -0.6f; x += 0.05f) {
        clear += px(b0, {x, 1.6f, -1.9f})[1] - 12;
        hidden += px(b1, {x, 1.6f, -1.9f})[1] - px(c1, {x, 1.6f, -1.9f})[1];
    }
    INFO("the beam's green: in clear air " << clear << ", behind the cloud " << hidden);
    CHECK(clear > 300);
    CHECK(hidden < clear / 3);
    // Green beams through fresh white smoke stay green (Peter 2026-12-01: "the lasers through the smoke seem to blow
    // out as white when the lasers are green"): a fan of five bright beams crossing a fresh, thick, white cloud.
    render::DancerStage fresh = base;
    addPuffs(fresh, 80, 0.45f, 1.2f, -1.6f, -0.2f, 1.4f, 3.0f, -1.6f, -0.8f);
    for (auto& pf : fresh.fx.puffs) {
        pf.cold = 1.0f;
        pf.age = 0.5f;
    }
    render::DancerStage fan = fresh;
    for (int k = 0; k < 5; ++k) {
        auto l = beam({-2.4f, 2.6f, -1.2f}, {1.8f, 1.9f + 0.04f * float(k), -1.2f});
        l.bright = 2.5f;
        fan.fx.streaks.push_back(l);
    }
    const auto f0 = renderWith(fresh), f1 = renderWith(fan);
    int litPx = 0, white = 0, greenest = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const std::size_t i = std::size_t((y * W + x) * 4);
            const int r = f1[i + 2], g = f1[i + 1], b = f1[i];
            if (int(g) - int(f0[i + 1]) < 40) continue;  // where the beams light it
            ++litPx;
            white += std::min({r, g, b}) >= 225;
            greenest = std::max(greenest, g - std::max(r, b));
        }
    INFO("green beams in white smoke: " << litPx << " pixels lit, " << white << " white, most green over red / blue "
                                        << greenest);
    REQUIRE(litPx > 200);
    CHECK(white * 100 <= litPx);  // 1 % at most
    CHECK(greenest > 80);
    out->release();
    q->release();
}

TEST_CASE("dancers: a laser sheet cuts a line round a dancer and lights swirling slices in the CO2 smoke") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(1, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 12, 12, 12);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto green = [&](const std::vector<std::uint8_t>& v, V3 w) {
        const V3 s = engine::projectStage(base.cam, w);
        const int x = std::clamp(int(s.x * W), 0, W - 1), y = std::clamp(int(s.y * H), 0, H - 1);
        const std::size_t i = std::size_t((y * W + x) * 4);
        return int(v[i + 1]) - std::max(int(v[i]), int(v[i + 2]));  // green over red and blue
    };
    auto level = [](float y) {
        engine::stagefx::Sheet sh;
        sh.o = {0.0f, y, -1.7f};
        sh.n = {0.0f, 1.0f, 0.0f};
        sh.mid = {0.0f, 0.0f, 1.0f};
        sh.half = 0.9f;
        sh.reach = 7.0f;
        sh.color = {0.15f, 1.0f, 0.2f};
        sh.bright = 1.0f;
        return sh;
    };
    // At waist height: lit only where the dancer faces the aperture (Peter 2026-12-01: projectors behind the dancers
    // drew lines on their fronts). From behind: no line on the front the camera sees; the same sheet from in front: a
    // green line there, not a hand's width below.
    const auto plain = renderWith(base);
    {
        const auto& body = base.bodies[0];
        const V3 front{body.rootFloor.x, 0.9f, body.rootFloor.z + 0.12f};
        auto lineAt = [&](const std::vector<std::uint8_t>& v, float y) {
            int most = -999;
            // (at and just over its height: seen from above, the rays there do not pass through its plane first)
            for (float dy = 0.0f; dy <= 0.025f; dy += 0.005f)
                most = std::max(most, green(v, {front.x, y + dy, front.z}) - green(plain, {front.x, y + dy, front.z}));
            return most;
        };
        render::DancerStage fromBack = base, fromFront = base;
        fromBack.fx.sheets.push_back(level(0.9f));
        engine::stagefx::Sheet f = level(0.9f);
        f.o = {0.0f, 0.9f, 3.0f};
        f.mid = {0.0f, 0.0f, -1.0f};
        fromFront.fx.sheets.push_back(f);
        const auto vb = renderWith(fromBack), vf = renderWith(fromFront);
        const int back = lineAt(vb, 0.9f), on = lineAt(vf, 0.9f), below = lineAt(vf, 0.7f);
        // (below it the sheet's own faint plane lies over the dancer: seen from above, in front of it)
        INFO("green on the dancer's front at the sheet: lit from behind " << back << ", from in front " << on
                                                                           << " (20 cm below " << below << ")");
        CHECK(back < 20);
        CHECK(on > 60);
        CHECK(on > below + 30);
    }
    // The dancer shadows the sheet from behind it (Peter 2026-12-01: "the dancers should technically occlude the laser
    // sheets that pass through them from behind"): in a cloud just in front of the dancer, its slice is dark straight
    // in front of them and lit to either side.
    {
        const auto& body = base.bodies[0];
        const V3 c = body.rootFloor;
        render::DancerStage fog = base;
        addPuffs(fog, 80, 0.3f, 0.8f, c.x - 1.0f, c.x + 1.0f, 0.7f, 1.1f, c.z + 0.4f, c.z + 1.0f);
        render::DancerStage litFog = fog;
        litFog.fx.sheets.push_back(level(0.9f));
        const auto f0 = renderWith(fog), f1 = renderWith(litFog);
        auto gain = [&](float dx) {
            double g = 0;
            for (float dz = 0.5f; dz <= 0.9f; dz += 0.1f) g += green(f1, {c.x + dx, 0.9f, c.z + dz}) - green(f0, {c.x + dx, 0.9f, c.z + dz});
            return g / 5;
        };
        const double behind = gain(0.0f), side = 0.5 * (gain(-0.55f) + gain(0.55f));
        INFO("the slice in front of the dancer " << behind << ", to the sides " << side);
        CHECK(side > 15);
        CHECK(behind < 0.4 * side);
    }
    // Through a cloud (z -1.6 .. -.8; at 1.8, the middle of it in the frame): its slice glows green far more than the sheet in clear air there, and in
    // swirls (wisps and gaps), not one flat wash.
    render::DancerStage smoke = base;
    addPuffs(smoke, 60, 0.45f, 0.6f, -1.6f, -0.2f, 1.4f, 3.0f, -1.6f, -0.8f);
    render::DancerStage clear = base, lit = smoke;
    clear.fx.sheets.push_back(level(1.8f));
    lit.fx.sheets.push_back(level(1.8f));
    const auto s0 = renderWith(smoke), s1 = renderWith(lit), c1 = renderWith(clear);
    if (const char* dir = std::getenv("REFORCE_SHEET_VIEWS"))
        render::writePngBgra8(std::string(dir) + "/test_cloud.png", s1.data(), W, H, std::size_t(W) * 4);
    double inSmoke = 0, inAir = 0, sum2 = 0;
    int n = 0;
    for (float x = -1.2f; x <= -0.6f; x += 0.01f, ++n) {
        const double g = green(s1, {x, 1.8f, -1.2f}) - green(s0, {x, 1.8f, -1.2f});
        inSmoke += g;
        sum2 += g * g;
        inAir += green(c1, {x, 1.8f, -1.2f}) - green(plain, {x, 1.8f, -1.2f});
    }
    inSmoke /= n;
    inAir /= n;
    const double spread = std::sqrt(std::max(0.0, sum2 / n - inSmoke * inSmoke));
    INFO("green the sheet adds in the cloud " << inSmoke << " (spread " << spread << "), in clear air " << inAir);
    CHECK(inSmoke > 30);
    CHECK(inSmoke > 3 * std::max(inAir, 1.0));
    CHECK(spread > 8);
    // Well above the cloud the sheet lights none of it.
    render::DancerStage high = smoke;
    high.fx.sheets.push_back(level(3.6f));
    const auto h1 = renderWith(high);
    double above = 0;
    for (float x = -1.2f; x <= -0.6f; x += 0.05f) above += std::abs(green(h1, {x, 1.8f, -1.2f}) - green(s0, {x, 1.8f, -1.2f}));
    INFO("a sheet over the cloud adds " << above / 13 << " green in it");
    CHECK(above / 13 < 4);
    out->release();
    q->release();
}

// Snapshot sheets of the laser sheets' patterns (Peter looks at them): per pattern 2 x 2, three dancers: in clear air
// two moments (top), through a CO2 blast 4 s and 10 s after it fired (bottom). With REFORCE_SHEET_MOVIE=dir too: 90
// frames (30 a second) of the lift through a blast's cloud, to see the slices swirl.
// Run: REFORCE_SHEET_VIEWS=/tmp/x reforce_render_tests -tc="*laser sheet views*" --no-skip
TEST_CASE("dancers: laser sheet views" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_SHEET_VIEWS");
    if (!device() || !dir) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(3, W, H, 1.0f);
    engine::stagefx::Stage st;
    st.halfWidth = float(base.cam.halfWidth);
    st.eyeZ = float(base.cam.eye.z);
    using engine::stagefx::Sheets;
    auto at = [&](Sheets::Pattern pat, double beat) {
        Sheets s;
        s.set(true);
        for (double b = 0.0; b <= 16.0 + beat + 1e-9; b += 1.0 / 60.0) {
            s.step(1.0 / 120.0, b, 0.0);
            s.setPattern(pat);
        }
        return s;
    };
    const auto blast4 = blastPuffs(base, 4.0), blast10 = blastPuffs(base, 10.0);
    for (int k = 0; k < Sheets::kPatterns; ++k) {
        const auto pat = Sheets::Pattern(k);
        std::vector<std::uint8_t> sheet(std::size_t(W) * 2 * H * 2 * 4, 0);
        for (int m = 0; m < 4; ++m) {
            const Sheets s = at(pat, m % 2 == 0 ? 0.1 : 2.6);
            render::DancerStage v = base;
            if (m >= 2) {
                v.fx.puffs = m == 2 ? blast4 : blast10;
                addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
            }
            s.sheets(st, "green", v.fx.sheets, v.fx.streaks);
            fill(out, 10, 10, 14);
            encodeOnce(p, q, out, v);
            const auto px = read(out);
            const int ox = (m % 2) * W, oy = (m / 2) * H;
            for (int y = 0; y < H; ++y)
                std::copy_n(px.begin() + std::ptrdiff_t(y) * W * 4, W * 4,
                            sheet.begin() + (std::ptrdiff_t(oy + y) * W * 2 + ox) * 4);
        }
        const std::string path = std::string(dir) + "/" + std::to_string(k) + "_" + Sheets::patternName(pat) + ".png";
        CHECK(render::writePngBgra8(path, sheet.data(), W * 2, H * 2, std::size_t(W) * 2 * 4));
    }
    if (const char* movie = std::getenv("REFORCE_SHEET_MOVIE")) {
        engine::stagefx::Fog f;
        engine::stagefx::Stage fs;
        fs.halfWidth = st.halfWidth;
        fs.eyeZ = st.eyeZ;
        double beat = 0.5;
        f.fireCo2();
        Sheets s;
        s.set(true);
        for (int i = 0; i < 60 * 3 + 90 * 2; ++i) {
            beat += 2.0 / 60.0;
            f.step(1.0 / 60.0, beat, 2.0, fs, base.bodies.data(), base.bodyCount);
            s.step(1.0 / 60.0, beat, 0.0);
            s.setPattern(Sheets::Pattern::Lift);
            if (i < 60 * 3 || i % 2) continue;
            render::DancerStage v = base;
            v.fx.puffs = f.puffs();
            v.fx.puffTime = float(f.time());
            addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
            s.sheets(st, "green", v.fx.sheets, v.fx.streaks);
            fill(out, 10, 10, 14);
            encodeOnce(p, q, out, v);
            const auto px = read(out);
            char name[32];
            std::snprintf(name, sizeof name, "/f%03d.png", (i - 60 * 3) / 2);
            CHECK(render::writePngBgra8(std::string(movie) + name, px.data(), W, H, std::size_t(W) * 4));
        }
    }
    out->release();
    q->release();
}

TEST_CASE("dancers: a balloon behind thin CO2 smoke shows once (blurred), not twice") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    render::DancerStage base = stageWith(0, W, H, 1.0f);
    engine::party::Party party(7);
    engine::party::Stage ps;
    ps.halfWidth = float(base.cam.halfWidth);
    ps.eyeZ = float(base.cam.eye.z);
    party.dropBalloons(1);
    for (int i = 0; i < 60 * 4; ++i) party.step(1.0 / 60.0, ps, nullptr, 0);
    REQUIRE(party.balloons().size() == 1);
    const auto& b = party.balloons()[0];
    party.parts(base.props);
    // A thin, even cloud between it and the camera.
    render::DancerStage st = base;
    addPuffs(st, 40, 0.35f, 0.25f, b.p.x - 0.6f, b.p.x + 0.6f, b.p.y - 0.4f, b.p.y + 0.4f, b.p.z + 0.5f, b.p.z + 0.8f);
    const V3 c = engine::projectStage(base.cam, b.p);
    const int cx = int(c.x * W), cy = int(c.y * H);
    // Across the balloon's middle: as many bright peaks through the smoke as in clear air (its highlight and rim);
    // seen twice, a copy adds peaks.
    auto peaksIn = [&](const render::DancerStage& s, std::string& rs) {
        fill(out, 10, 10, 14);
        encodeOnce(p, q, out, s);
        const auto v = read(out);
        std::vector<int> row;
        for (int x = cx - 40; x <= cx + 40; ++x) {
            const std::size_t i = std::size_t((cy * W + std::clamp(x, 0, W - 1)) * 4);
            row.push_back(int(v[i]) + int(v[i + 1]) + int(v[i + 2]));
        }
        const int top = *std::max_element(row.begin(), row.end());
        int peaks = 0;
        for (std::size_t i = 3; i + 3 < row.size(); ++i) {
            const int m = row[i];
            if (m < top * 0.6) continue;
            if (m >= row[i - 3] + 6 && m >= row[i + 3] + 6 &&
                m == *std::max_element(row.begin() + std::ptrdiff_t(i) - 3, row.begin() + std::ptrdiff_t(i) + 4))
                ++peaks;
        }
        for (int r : row) rs += std::to_string(r) + " ";
        return peaks;
    };
    std::string clearRow, smokeRow;
    const int clear = peaksIn(base, clearRow), smoked = peaksIn(st, smokeRow);
    INFO("peaks across the balloon: clear " << clear << " (" << clearRow << "), behind smoke " << smoked << " ("
                                            << smokeRow << ")");
    CHECK(clear >= 1);
    CHECK(smoked <= clear);
    out->release();
    q->release();
}

// Balloons behind CO2 smoke (Peter 2026-12-01: "duplicate balloons behind smoke plumes"): a snapshot.
// Run: REFORCE_SHEET_VIEWS=/tmp/x reforce_render_tests -tc="*balloons behind smoke view*" --no-skip
TEST_CASE("dancers: balloons behind smoke view" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_SHEET_VIEWS");
    if (!device() || !dir) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    render::DancerStage base = stageWith(2, W, H, 1.0f);
    engine::party::Party party(7);
    engine::party::Stage ps;
    ps.halfWidth = float(base.cam.halfWidth);
    ps.eyeZ = float(base.cam.eye.z);
    party.dropBalloons();
    for (int i = 0; i < 60 * 6; ++i) party.step(1.0 / 60.0, ps, base.bodies.data(), base.bodyCount);
    party.parts(base.props);
    for (double t : {2.0, 6.0}) {
        render::DancerStage v = base;
        v.fx.puffs = blastPuffs(base, t);
        addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        fill(out, 10, 10, 14);
        encodeOnce(p, q, out, v);
        const auto px = read(out);
        CHECK(render::writePngBgra8(std::string(dir) + "/balloons_" + std::to_string(int(t)) + ".png", px.data(), W, H,
                                    std::size_t(W) * 4));
    }
    out->release();
    q->release();
}

TEST_CASE("dancers: the mirror ball's beams show through the CO2 smoke as shafts") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(0, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 12, 12, 12);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    render::DancerStage ball = base;
    ball.fx.ballCenter = {0.0f, 1.95f, -0.9f};
    ball.fx.ballRadius = 0.2f;
    ball.fx.ballLight[0] = ball.fx.ballLight[1] = 1.0f;
    // A cloud to the ball's left, in the beams' way (not over the ball itself): with its beams in the smoke and without
    // (as before), the same otherwise.
    render::DancerStage on = ball;
    addPuffs(on, 60, 0.4f, 0.7f, -1.6f, -0.5f, 1.0f, 2.2f, -1.2f, -0.4f);
    render::DancerStage off = on;
    off.fx.ballSmoke = 0.0f;
    const auto vOn = renderWith(on), vOff = renderWith(off);
    double add = 0, s2 = 0;
    int n = 0;
    for (float x = -1.3f; x <= -0.8f; x += 0.02f)
        for (float y = 1.3f; y <= 1.9f; y += 0.1f, ++n) {
            const V3 sp = engine::projectStage(base.cam, {x, y, -0.8f});
            const int px = std::clamp(int(sp.x * W), 0, W - 1), py = std::clamp(int(sp.y * H), 0, H - 1);
            const std::size_t i = std::size_t((py * W + px) * 4);
            const double g = (double(vOn[i]) + vOn[i + 1] + vOn[i + 2]) - (double(vOff[i]) + vOff[i + 1] + vOff[i + 2]);
            add += g;
            s2 += g * g;
        }
    add /= n;
    const double spread = std::sqrt(std::max(0.0, s2 / n - add * add));
    // Away from the cloud (the other side): nothing changes.
    long long elsewhere = 0;
    for (int y = 0; y < H; ++y)
        for (int x = W * 3 / 4; x < W; ++x) {
            const std::size_t i = std::size_t((y * W + x) * 4);
            elsewhere += std::abs(int(vOn[i + 1]) - int(vOff[i + 1]));
        }
    INFO("its beams add over the cloud " << add << " (spread " << spread << "); away from it " << elsewhere);
    CHECK(add > 8);
    CHECK(spread > 10);  // shafts and gaps, not a wash
    CHECK(elsewhere < 200);
    // No smoke: exactly as before.
    render::DancerStage clearOff = ball;
    clearOff.fx.ballSmoke = 0.0f;
    CHECK(renderWith(ball) == renderWith(clearOff));
    out->release();
    q->release();
}

// The mirror ball's beams through CO2 smoke (Peter 2026-12-01): 2 x 2, three dancers, the ball lit: in clear air, a
// blast 3 s, 6 s and 12 s after it fired. Run: REFORCE_SHEET_VIEWS=/tmp/x reforce_render_tests -tc="*ball smoke view*"
// --no-skip
TEST_CASE("dancers: ball smoke view" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_SHEET_VIEWS");
    if (!device() || !dir) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    render::DancerStage base = stageWith(3, W, H, 1.0f);
    base.fx.ballCenter = {0.0f, 1.95f, -0.9f};
    base.fx.ballRadius = 0.2f;
    base.fx.ballLight[0] = base.fx.ballLight[1] = 1.0f;
    std::vector<std::uint8_t> sheet(std::size_t(W) * 2 * H * 2 * 4, 0);
    const double times[4] = {0.0, 3.0, 6.0, 12.0};
    for (int m = 0; m < 4; ++m) {
        render::DancerStage v = base;
        if (times[m] > 0) {
            v.fx.puffs = blastPuffs(base, times[m]);
            addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        }
        fill(out, 10, 10, 14);
        encodeOnce(p, q, out, v);
        const auto px = read(out);
        const int ox = (m % 2) * W, oy = (m / 2) * H;
        for (int y = 0; y < H; ++y)
            std::copy_n(px.begin() + std::ptrdiff_t(y) * W * 4, W * 4,
                        sheet.begin() + (std::ptrdiff_t(oy + y) * W * 2 + ox) * 4);
    }
    CHECK(render::writePngBgra8(std::string(dir) + "/ball_smoke.png", sheet.data(), W * 2, H * 2, std::size_t(W) * 2 * 4));
    out->release();
    q->release();
}

namespace {
// The stage camera's stagefx::Stage for `st`.
engine::stagefx::Stage fxStage(const render::DancerStage& st) {
    engine::stagefx::Stage s;
    s.halfWidth = float(st.cam.halfWidth);
    s.eyeZ = st.cam.eye.z;
    return s;
}
// Flame pyro `seconds` after a shot fired (on a beat; 120 BPM): its flames, its light and its clock, into `st`.
void pyroAt(render::DancerStage& st, double seconds, bool chase = false, double open = engine::stagefx::kPyroShot) {
    engine::stagefx::Pyro p(7);
    const engine::stagefx::Stage s = fxStage(st);
    double beat = 0.98;
    p.step(1.0 / 60.0, beat, 2.0, s);
    p.fire(chase ? engine::stagefx::PyroPattern::Chase : engine::stagefx::PyroPattern::Shot, open);
    const int steps = int(std::lround(seconds * 240.0));
    for (int i = 0; i < steps; ++i) {
        beat += 2.0 / 240.0;
        p.step(1.0 / 240.0, beat, 2.0, s);
    }
    st.fx.flames.clear();
    p.flames(st.fx.flames);
    p.lights(st.fx.lights);
    p.streaks(st.fx.streaks);
}
}  // namespace

// Snapshot sheets of the flame pyro (Peter looks at them): REFORCE_PYRO_VIEWS=dir, three dancers, 3 x 3: a shot .06,
// .15, .3, .5, .75 s into its life over dark visuals; a chase; a shot through a CO2 blast's smoke 5 s on, in the low
// fog, over bright visuals; the drone's view of a shot (pyro.png). With REFORCE_PYRO_MOVIE=dir too: 60 frames a second
// of a shot, then a chase. REFORCE_PYRO_SIZE=W (default 640).
// Run: REFORCE_PYRO_VIEWS=/tmp/x reforce_render_tests -tc="*flame pyro views*" --no-skip
TEST_CASE("dancers: flame pyro views" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_PYRO_VIEWS");
    if (!device() || !dir) return;
    const int W = std::getenv("REFORCE_PYRO_SIZE") ? std::atoi(std::getenv("REFORCE_PYRO_SIZE")) : 640, H = W * 9 / 16;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(3, W, H, 1.0f);
    auto frame = [&](const render::DancerStage& v, bool bright = false) {
        if (bright) fillVisuals(out);
        else fill(out, 22, 14, 10);
        encodeOnce(p, q, out, v);
        return read(out);
    };
    {
        std::vector<std::uint8_t> sheet(std::size_t(W) * 3 * H * 3 * 4, 0);
        const auto smoke = blastPuffs(base, 5.0);
        for (int m = 0; m < 9; ++m) {
            render::DancerStage v = base;
            const double ages[] = {0.06, 0.15, 0.3, 0.5, 0.75};
            bool bright = false;
            if (m < 5) {
                pyroAt(v, ages[m]);
            } else if (m == 5) {
                pyroAt(v, 0.9, true);
            } else if (m == 6) {
                v.fx.puffs = smoke;
                addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
                pyroAt(v, 0.3);
            } else if (m == 7) {
                v.fx.fogCover = v.fx.fogDensity = 1.0f;
                v.fx.fogTime = 3.0f;
                addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
                pyroAt(v, 0.3);
                bright = true;
            } else {
                pyroAt(v, 0.3);
                v.droneCam.feed = 1.0f;
                v.droneSwap = true;
                v.droneCam.eye = {1.6f, 0.9f, 0.6f};
                v.droneCam.forward = engine::dance::normalize(V3{-1.4f, 0.45f, -2.0f});
            }
            std::vector<std::uint8_t> px = frame(v, bright);
            if (m == 8 && p.lastDroneSwap()) {
                // (the drone's own view, at the frame's size)
                MTL::CommandBuffer* cmd = q->commandBuffer();
                MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
                blit->copyFromTexture(p.droneFullView(), out);
                blit->endEncoding();
                cmd->commit();
                cmd->waitUntilCompleted();
                px = read(out);
            }
            const int ox = (m % 3) * W, oy = (m / 3) * H;
            for (int y = 0; y < H; ++y)
                std::copy_n(px.begin() + std::ptrdiff_t(y) * W * 4, W * 4,
                            sheet.begin() + (std::ptrdiff_t(oy + y) * W * 3 + ox) * 4);
        }
        CHECK(render::writePngBgra8(std::string(dir) + "/pyro.png", sheet.data(), W * 3, H * 3, std::size_t(W) * 3 * 4));
    }
    if (const char* movie = std::getenv("REFORCE_PYRO_MOVIE")) {
        for (int i = 0; i < 150; ++i) {
            render::DancerStage v = base;
            const double t = i / 60.0;
            if (t < 1.4) pyroAt(v, t);
            else pyroAt(v, t - 1.4, true);
            const auto px = frame(v);
            char name[32];
            std::snprintf(name, sizeof name, "/f%03d.png", i);
            CHECK(render::writePngBgra8(std::string(movie) + name, px.data(), W, H, std::size_t(W) * 4));
        }
    }
    out->release();
    q->release();
}


TEST_CASE("dancers: flame pyro: fire over each jet, warm; hidden behind a dancer in front; none, the stage as before") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(0, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 30, 12, 10);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto px = [&](const std::vector<std::uint8_t>& v, V3 w) {
        const V3 s = engine::projectStage(base.cam, w);
        const int x = std::clamp(int(s.x * W), 0, W - 1), y = std::clamp(int(s.y * H), 0, H - 1);
        const std::size_t i = std::size_t((y * W + x) * 4);
        return std::array<int, 3>{v[i + 2], v[i + 1], v[i]};
    };
    const auto plain = renderWith(base);
    // An empty flame list draws exactly what was drawn before.
    {
        render::DancerStage none = base;
        none.fx.flames.clear();
        CHECK(renderWith(none) == plain);
    }
    render::DancerStage st = base;
    pyroAt(st, 0.25);
    REQUIRE(st.fx.flames.size() == std::size_t(engine::stagefx::kPyroJets));
    const auto lit = renderWith(st);
    // Up each jet's column: bright and warm (red over blue); between two jets, high up, the background (and the light
    // on it: nothing, the visuals are not lit).
    for (const auto& f : st.fx.flames) {
        int best = 0;
        std::array<int, 3> at{};
        for (float y = 0.3f; y < 1.2f; y += 0.05f) {
            const auto c = px(lit, f.base + V3{0.0f, y, 0.0f});
            if (c[0] > best) {
                best = c[0];
                at = c;
            }
        }
        INFO("jet at x " << f.base.x << ": " << at[0] << "," << at[1] << "," << at[2]);
        CHECK(at[0] > 200);
        CHECK(at[0] > at[2] + 60);
    }
    {
        const auto& a = st.fx.flames[2];
        const auto& b = st.fx.flames[3];
        const V3 mid{0.5f * (a.base.x + b.base.x), 0.6f, a.base.z};
        const auto c = px(lit, mid), c0 = px(plain, mid);
        INFO("between jets " << c[0] << "," << c[1] << "," << c[2]);
        CHECK(std::abs(c[2] - c0[2]) < 12);
    }
    // The floor in front of the jets warmer than before (the fire's light).
    {
        const auto& f = st.fx.flames[1];
        const auto c = px(lit, {f.base.x, 0.0f, f.base.z + 0.8f}), c0 = px(plain, {f.base.x, 0.0f, f.base.z + 0.8f});
        CHECK(c[0] > c0[0] + 25);
        CHECK(c[0] - c[2] > c0[0] - c0[2] + 15);
    }
    // A dancer standing in front of a jet hides its fire (its own pixels stay the dancer's, if lit warmer).
    {
        render::DancerStage d = stageWith(1, W, H, 1.0f);
        const auto& f = st.fx.flames[2];
        const engine::DancerSpec spec = engine::generateDancer(engine::dance::Style(0), 0u);
        const Skeleton sk = makeSkeleton(spec.look);
        Frame place;
        place.o = {f.base.x, 0, f.base.z + 1.2f};
        buildBody(spec.look, sk, restPose(sk), place, 1.0f, d.bodies[0]);
        const auto dancer = renderWith(d);
        d.fx = st.fx;
        const auto both = renderWith(d);
        const V3 chest = d.bodies[0].headCenter + V3{0.0f, -0.3f, 0.0f};
        const auto c = px(both, chest), c0 = px(dancer, chest);
        INFO("chest " << c0[0] << "," << c0[1] << "," << c0[2] << " -> " << c[0] << "," << c[1] << "," << c[2]);
        CHECK(c[2] > c0[2] - 15);  // not covered by the fire (that would be orange, its blue gone)
        CHECK(c[2] < 235);
    }
    out->release();
    q->release();
}

TEST_CASE("dancers: flame pyro costs at 1920x1080 (five dancers)") {
    if (!device()) return;
    const int W = 1920, H = 1080;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    fill(out, 40, 80, 120);
    const render::DancerStage st = stageWith(5, W, H, 1);
    auto measure = [&](const render::DancerStage& s, double* worst = nullptr) {
        double sum = 0, most = 0;
        int n = 0;
        for (int f = 0; f < 40; ++f) {
            NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
            const double ms = encodeOnce(p, q, out, s);
            if (f >= 8) {
                sum += ms;
                most = std::max(most, ms);
                ++n;
            }
            pool->release();
        }
        if (worst) *worst = most;
        return sum / n;
    };
    // (Warm up first: the GPU's clock ramps up, and a baseline measured cold made the fire look free.)
    {
        render::DancerStage s = st;
        pyroAt(s, 0.3);
        measure(s);
        measure(st);
    }
    const double without = 0.5 * (measure(st) + measure(st));
    double total = 0, worstExtra = 0;
    int n = 0;
    for (const double t : {0.05, 0.15, 0.3, 0.45, 0.6, 0.8, 1.0, 1.2}) {
        render::DancerStage s = st;
        pyroAt(s, t);
        double worst = 0;
        const double ms = measure(s, &worst) - without;
        MESSAGE("  a shot " << t << " s on: " << s.fx.flames.size() << " flames, " << ms << " ms more (worst frame "
                            << worst << ")");
        total += ms;
        ++n;
        worstExtra = std::max(worstExtra, ms);
    }
    // A chase in full swing (overlapping shots), and a shot through a CO2 blast's clouds.
    {
        render::DancerStage s = st;
        pyroAt(s, 1.2, true);
        const double ms = measure(s) - without;
        MESSAGE("  a chase 1.2 s on: " << s.fx.flames.size() << " flames, " << ms << " ms more");
        worstExtra = std::max(worstExtra, ms);
        render::DancerStage smoky = st;
        smoky.fx.puffs = blastPuffs(st, 3.0);
        addPuffs(smoky, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        const double smokeOnly = measure(smoky);
        pyroAt(smoky, 0.3);
        const double both = measure(smoky) - smokeOnly;
        MESSAGE("  a shot .3 s on through CO2 smoke: " << both << " ms more than the smoke alone");
        worstExtra = std::max(worstExtra, both);
    }
    MESSAGE("1920x1080, 5 dancers: " << without << " ms GPU; flame pyro " << total / n
                                     << " ms more on average over a shot's life, at most " << worstExtra);
    PERF_BUDGET(total / n < 1.5);  // loose (shared GPU)
    PERF_BUDGET(worstExtra < 3.0);
    out->release();
    q->release();
}

// ---- bright visuals (Peter 2026-12-05: "a combination of bright background, and maybe lasers or other illumination,
// can make them too white and blown out in places"): the dancers' color eases into white (shadeBody's bodyShoulder)
namespace {
struct BrightBg { const char* name; int b, g, r; };  // b < 0: fillVisuals
constexpr BrightBg kBrightBgs[] = {{"dark", 22, 10, 14},     {"visuals", -1, 0, 0}, {"magenta", 200, 0, 255},
                                   {"green", 60, 255, 0},    {"pale", 200, 240, 255}, {"white", 255, 255, 255}};
void paintBg(MTL::Texture* t, const BrightBg& b) {
    if (b.b < 0) fillVisuals(t);
    else fill(t, std::uint8_t(b.b), std::uint8_t(b.g), std::uint8_t(b.r));
}
// The pixels the stage changed over the frame (the dancers, no floor).
std::vector<char> stageMask(const std::vector<std::uint8_t>& bg, const std::vector<std::uint8_t>& px) {
    std::vector<char> m(bg.size() / 4);
    for (std::size_t i = 0; i < m.size(); ++i)
        m[i] = std::abs(px[i * 4] - bg[i * 4]) + std::abs(px[i * 4 + 1] - bg[i * 4 + 1]) +
                   std::abs(px[i * 4 + 2] - bg[i * 4 + 2]) > 6;
    return m;
}
// With the mirror ball (which & 1), lasers (& 2) and two spark lights (& 4) on as well.
render::DancerStage withStageLights(render::DancerStage s, int which = 7) {
    if (which & 1) {
        s.fx.ballCenter = {0.0f, 2.0f, -0.9f};
        s.fx.ballRadius = 0.2f;
        s.fx.ballLight[0] = s.fx.ballLight[1] = 1.0f;
    }
    if (which & 2) {
    engine::stagefx::Stage fst;
    fst.halfWidth = float(s.cam.halfWidth);
    fst.eyeZ = float(s.cam.eye.z);
    engine::stagefx::Lasers l;
    l.set(true);
    for (double b = 0.0; b <= 17.5; b += 1.0 / 60.0) {
        l.step(1.0 / 120.0, b, 0.0);
        l.setPattern(engine::stagefx::Lasers::Pattern(1));
    }
    l.streaks(fst, "rgb", s.fx.streaks);
    }
    for (int k = 0; k < ((which & 4) ? 2 : 0); ++k) {
        engine::stagefx::SparkLight sl;
        sl.p = {k ? 1.5f : -1.5f, 0.3f, -0.6f};
        sl.level = 1.1f;
        s.fx.lights.push_back(sl);
    }
    return s;
}
}  // namespace

TEST_CASE("dancers: bright visuals don't blow them out; still bright, dark visuals as before") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(5, W, H, 0.0f);
    for (const BrightBg& b : kBrightBgs) {
        paintBg(out, b);
        const auto bg = read(out);
        encodeOnce(p, q, out, base);
        const auto mask = stageMask(bg, read(out));
        for (const int lights : {0, 1, 2, 4}) {
            paintBg(out, b);
            encodeOnce(p, q, out, lights ? withStageLights(base, lights) : base);
            const auto px = read(out);
            int n = 0, clipped = 0;
            double luma = 0;
            for (std::size_t i = 0; i < mask.size(); ++i) {
                if (!mask[i]) continue;
                ++n;
                const int bl = px[i * 4], g = px[i * 4 + 1], r = px[i * 4 + 2];
                clipped += std::max({r, g, bl}) >= 253;
                luma += 0.3 * r + 0.6 * g + 0.1 * bl;
            }
            REQUIRE(n > 20000);
            luma /= n;
            const std::string label = std::string(b.name) + " lights " + std::to_string(lights);
            INFO(label << ": clipped " << 100.0 * clipped / n
                        << " %, mean luma " << luma);
            // Before: 40-60 % of the body clipped a channel over the saturated and the bright frames.
            CHECK(clipped < n / 50);
            // Not dimmed across the board: brighter frames still light them brighter (dark ~53, white ~155).
            if (std::string(b.name) == "dark") CHECK(luma < 70);
            if (std::string(b.name) == "pale" || std::string(b.name) == "white") CHECK(luma > 135);
        }
    }
    out->release();
    q->release();
}

// Snapshot sheets of the dancers over bright visuals (Peter looks at them): REFORCE_BRIGHT_VIEWS=dir, five dancers,
// a row a frame (dark, visuals, magenta, green, pale, white), plain | with the ball, lasers and sparks; bright.png and
// bright_clip.png (cyan: a channel at 250+, magenta: near white, the rest dimmed). REFORCE_BRIGHT_LIGHTING=0..1.
// Run: REFORCE_BRIGHT_VIEWS=/tmp/x reforce_render_tests -tc="*bright visuals views*" --no-skip
TEST_CASE("dancers: bright visuals views" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_BRIGHT_VIEWS");
    if (!device() || !dir) return;
    const int W = 640, H = 360, nb = int(std::size(kBrightBgs));
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    render::DancerStage base = stageWith(5, W, H, 0.0f);
    if (const char* l = std::getenv("REFORCE_BRIGHT_LIGHTING")) base.lighting = float(std::atof(l));
    std::vector<std::uint8_t> sheet(std::size_t(W) * 2 * H * nb * 4, 0), clip = sheet;
    for (int bi = 0; bi < nb; ++bi) {
        paintBg(out, kBrightBgs[bi]);
        const auto bg = read(out);
        encodeOnce(p, q, out, base);
        const auto mask = stageMask(bg, read(out));
        for (int v = 0; v < 2; ++v) {
            paintBg(out, kBrightBgs[bi]);
            encodeOnce(p, q, out, v ? withStageLights(base) : base);
            const auto px = read(out);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const std::size_t si = std::size_t(y * W + x) * 4;
                    const std::size_t di = (std::size_t(bi * H + y) * W * 2 + std::size_t(v * W + x)) * 4;
                    std::copy_n(px.begin() + std::ptrdiff_t(si), 4, sheet.begin() + std::ptrdiff_t(di));
                    const int b = px[si], g = px[si + 1], r = px[si + 2], k = mask[si / 4] ? 2 : 4;
                    const bool m = mask[si / 4];
                    const std::array<int, 3> c = m && std::min({r, g, b}) >= 230   ? std::array<int, 3>{255, 0, 255}
                                                 : m && std::max({r, g, b}) >= 250 ? std::array<int, 3>{255, 255, 0}
                                                                                   : std::array<int, 3>{b / k, g / k, r / k};
                    for (int j = 0; j < 3; ++j) clip[di + std::size_t(j)] = std::uint8_t(c[std::size_t(j)]);
                    clip[di + 3] = 255;
                }
        }
    }
    CHECK(render::writePngBgra8(std::string(dir) + "/bright.png", sheet.data(), W * 2, H * nb, std::size_t(W) * 2 * 4));
    CHECK(render::writePngBgra8(std::string(dir) + "/bright_clip.png", clip.data(), W * 2, H * nb, std::size_t(W) * 2 * 4));
    out->release();
    q->release();
}

// ---- lasers through a prism (Peter 2026-12-05: "Your stage lasers could hit a big diamond above the dancers and fan
// out into rainbow beams. This would be a strong drop moment.")
namespace {
// The prism as the Visualizer runs it: hung (on) for 4 s at 120 BPM, then `beats` after a drop (< 0: quiet; `build`:
// the build's level while quiet), its beams and light added to the stage; the diamond's instance for the gem pass.
engine::stagefx::Stage prismStage(const render::DancerStage& st) {
    engine::stagefx::Stage fst;
    fst.halfWidth = float(st.cam.halfWidth);
    fst.eyeZ = st.cam.eye.z;
    // Where the Visualizer hangs things: the frame's top edge over the ball's spot, and a little under a fifth down.
    auto heightAt = [&](float v) {
        float lo = 0.0f, hi = 20.0f;
        for (int i = 0; i < 40; ++i) {
            const float m = 0.5f * (lo + hi);
            (engine::projectStage(st.cam, {0.0f, m, engine::stagefx::kBallZ}).y > v ? lo : hi) = m;
        }
        return 0.5f * (lo + hi);
    };
    fst.ceiling = heightAt(0.0f);
    fst.hangY = heightAt(0.17f);
    return fst;
}
render::BubbleGpu prismAt(render::DancerStage& st, int W, int H, double beats, double build = 0.0) {
    const engine::stagefx::Stage fst = prismStage(st);
    engine::stagefx::Prism p;
    p.set(true);
    double beat = 0.0;
    auto run = [&](double seconds, double b) {
        for (int i = 0; i < int(std::lround(seconds * 120)); ++i) {
            beat += 2.0 / 120.0;
            p.step(1.0 / 120.0, beat, 2.0, b, fst, false);
        }
    };
    run(4.0, 0.0);
    if (beats < 0) {
        if (build > 0) run(3.0, build);
    } else {
        // (on a beat line, as a drop is)
        run(std::ceil(beat) / 2.0 - beat / 2.0, 0.0);
        p.fire();
        run(std::max(beats / 2.0, 1.0 / 120.0), 0.0);
    }
    p.streaks(fst, st.fx.streaks);
    p.lights(st.fx.lights);
    const render::BubbleGpu g = render::prismGemGpu(st.cam, p.gem(), W, H);
    // Projected by hand (the drone's view uses this): the same instance.
    const engine::dance::V3 s = engine::projectStage(st.cam, p.gem().center),
                            up = engine::projectStage(st.cam, p.gem().center + engine::dance::V3{0, p.gem().radius, 0});
    const render::BubbleGpu h = render::prismGemGpuAt(p.gem(), s.x * W, s.y * H, std::hypot((up.x - s.x) * W, (up.y - s.y) * H),
                                                      engine::dance::length(p.gem().center - st.cam.eye));
    for (int k = 0; k < 4; ++k) {
        CHECK(h.a[k] == g.a[k]);
        CHECK(h.o[k] == g.o[k]);
        CHECK(h.f[k] == g.f[k]);
    }
    return g;
}
// The stage, then the diamond over it (hidden where the stage is nearer). GPU ms of both.
double encodePrism(render::DancerPipeline& p, render::BubblePipeline& gems, MTL::CommandQueue* q, MTL::Texture* out,
                   const render::DancerStage& st, const render::BubbleGpu& gem) {
    p.setKeepDistance(true);
    MTL::CommandBuffer* cmd = q->commandBuffer();
    p.encode(cmd, out, st, false);
    render::BubbleLook look;
    look.tint = 0.0f;
    gems.encodeGems(cmd, out, &gem, 1, look, false, p.distance());
    cmd->commit();
    cmd->waitUntilCompleted();
    REQUIRE(cmd->status() != MTL::CommandBufferStatusError);
    return (cmd->GPUEndTime() - cmd->GPUStartTime()) * 1000.0;
}
}  // namespace

TEST_CASE("dancers: the prism: a diamond over the dancers; on the drop white beams in, rainbow beams out") {
    if (!device()) return;
    const int W = 960, H = 540;
    render::DancerPipeline p(device(), W, H, {});
    render::BubblePipeline gems(device(), W, H);
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(3, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st, const render::BubbleGpu& g) {
        fill(out, 22, 14, 10);
        encodePrism(p, gems, q, out, st, g);
        return read(out);
    };
    auto px = [&](const std::vector<std::uint8_t>& v, int x, int y) {
        const std::size_t i = std::size_t((std::clamp(y, 0, H - 1) * W + std::clamp(x, 0, W - 1)) * 4);
        return std::array<int, 3>{v[i + 2], v[i + 1], v[i]};
    };
    const auto plain = renderWith(base, render::BubbleGpu{});
    // No diamond (a[2] 0): the stage exactly as before.
    {
        fill(out, 22, 14, 10);
        encodeOnce(p, q, out, base);
        CHECK(read(out) == plain);
    }
    // Quiet: the diamond, over the dancers' heads, catching the light (bright facets), and no beams.
    render::DancerStage quiet = base;
    const render::BubbleGpu g0 = prismAt(quiet, W, H, -1.0);
    REQUIRE(g0.a[2] > 20.0f);  // big: over 40 px across at 540
    CHECK(g0.a[1] > 0.08f * H);
    CHECK(g0.a[1] < 0.4f * H);
    CHECK(std::count_if(quiet.fx.streaks.begin(), quiet.fx.streaks.end(),
                        [](const auto& s) { return s.kind == engine::stagefx::Streak::Laser; }) == 0);
    const auto q0 = renderWith(quiet, g0);
    int bright = 0;
    for (int y = int(g0.a[1] - g0.a[2]); y < int(g0.a[1] + g0.a[2]); ++y)
        for (int x = int(g0.a[0] - g0.a[2]); x < int(g0.a[0] + g0.a[2]); ++x) {
            const auto c = px(q0, x, y);
            bright += c[0] + c[1] + c[2] > 300;
        }
    INFO("bright pixels in the quiet diamond: " << bright);
    CHECK(bright > 20);
    // Far from it (the floor's middle front) nothing changed.
    {
        const auto a = px(q0, W / 2, H - 20), b = px(plain, W / 2, H - 20);
        CHECK(std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) < 9);
    }
    // The drop: the diamond blazes; its fans' beams in the haze below it in many colors (red, green and blue each
    // somewhere strong, apart), more light round it.
    render::DancerStage drop = base;
    const render::BubbleGpu g1 = prismAt(drop, W, H, 0.5);
    const auto d1 = renderWith(drop, g1);
    {
        int r = 0, gr = 0, bl = 0, changed = 0;
        for (int y = int(g1.a[1] + 1.2f * g1.a[2]); y < H * 3 / 4; y += 2)
            for (int x = 0; x < W; x += 2) {
                const auto c = px(d1, x, y), c0 = px(plain, x, y);
                if (std::abs(c[0] - c0[0]) + std::abs(c[1] - c0[1]) + std::abs(c[2] - c0[2]) > 30) ++changed;
                r += c[0] > 90 && c[0] > c[1] + 50 && c[0] > c[2] + 50;
                gr += c[1] > 90 && c[1] > c[0] + 40 && c[1] > c[2] + 40;
                bl += c[2] > 90 && c[2] > c[0] + 40 && c[2] > c[1] + 40;
            }
        INFO("changed " << changed << ", red " << r << ", green " << gr << ", blue " << bl);
        CHECK(changed > 600);
        CHECK(r > 20);
        CHECK(gr > 20);
        CHECK(bl > 20);
    }
    {
        double sum0 = 0, sum1 = 0;
        for (int y = int(g1.a[1] - g1.a[2]); y < int(g1.a[1] + g1.a[2]); ++y)
            for (int x = int(g1.a[0] - g1.a[2]); x < int(g1.a[0] + g1.a[2]); ++x) {
                const auto a = px(q0, x, y), b = px(d1, x, y);
                sum0 += a[0] + a[1] + a[2];
                sum1 += b[0] + b[1] + b[2];
            }
        INFO("the diamond quiet " << sum0 << ", on the drop " << sum1);
        CHECK(sum1 > sum0 * 1.5);
    }
    out->release();
    q->release();
}

TEST_CASE("dancers: the prism costs at 1920x1080 (five dancers)") {
    if (!device()) return;
    const int W = 1920, H = 1080;
    render::DancerPipeline p(device(), W, H, {});
    render::BubblePipeline gems(device(), W, H);
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    fill(out, 40, 80, 120);
    const render::DancerStage st = stageWith(5, W, H, 1);
    auto measure = [&](const render::DancerStage& s, const render::BubbleGpu& g) {
        double sum = 0;
        int n = 0;
        for (int f = 0; f < 40; ++f) {
            NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
            const double ms = encodePrism(p, gems, q, out, s, g);
            if (f >= 8) {
                sum += ms;
                ++n;
            }
            pool->release();
        }
        return sum / n;
    };
    render::DancerStage quiet = st, drop = st, fading = st;
    const render::BubbleGpu gq = prismAt(quiet, W, H, -1.0), gd = prismAt(drop, W, H, 1.0), gf = prismAt(fading, W, H, 24.0);
    measure(drop, gd);  // (warm up: the GPU's clock ramps up)
    measure(st, {});
    const double without = 0.5 * (measure(st, {}) + measure(st, {}));
    const double msQuiet = measure(quiet, gq) - without, msDrop = measure(drop, gd) - without,
                 msFade = measure(fading, gf) - without;
    MESSAGE("1920x1080, 5 dancers: " << without << " ms GPU; the prism quiet " << msQuiet << " ms more, on the drop "
                                     << msDrop << ", fading " << msFade);
    PERF_BUDGET(msQuiet < 1.0);  // loose (shared GPU)
    PERF_BUDGET(msDrop < 1.5);
    out->release();
    q->release();
}

// Snapshot sheets of the prism (Peter looks at them): REFORCE_PRISM_VIEWS=dir, five dancers, 3 x 3: quiet, a build
// hunting (.5), found (1), the drop .1 beat, 1 beat, 4 beats, 20 beats (fading); over bright visuals; in the low fog
// (prism.png). With REFORCE_PRISM_MOVIE=dir too: 60 frames a second of a build's end and a drop (12 s). REFORCE_PRISM_SIZE=W
// (default 640).
// Run: REFORCE_PRISM_VIEWS=/tmp/x reforce_render_tests -tc="*prism views*" --no-skip
TEST_CASE("dancers: prism views" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_PRISM_VIEWS");
    if (!device() || !dir) return;
    const int W = std::getenv("REFORCE_PRISM_SIZE") ? std::atoi(std::getenv("REFORCE_PRISM_SIZE")) : 640, H = W * 9 / 16;
    render::DancerPipeline p(device(), W, H, {});
    render::BubblePipeline gems(device(), W, H);
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(5, W, H, 1.0f);
    auto paint = [&](render::DancerStage& v, bool bright, bool fog) {
        if (bright) fillVisuals(out);
        else fill(out, 22, 14, 10);
        if (fog) {
            v.fx.fogCover = v.fx.fogDensity = 1.0f;
            v.fx.fogTime = 3.0f;
            addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        }
    };
    auto frame = [&](render::DancerStage v, double beats, double build, bool bright, bool fog) {
        paint(v, bright, fog);
        const render::BubbleGpu g = prismAt(v, W, H, beats, build);
        encodePrism(p, gems, q, out, v, g);
        return read(out);
    };
    {
        std::vector<std::uint8_t> sheet(std::size_t(W) * 3 * H * 3 * 4, 0);
        const double beats[] = {-1, -1, -1, 0.1, 1.0, 4.0, 20.0, 0.6, 0.6};
        const double builds[] = {0, 0.5, 1.0, 0, 0, 0, 0, 0, 0};
        for (int m = 0; m < 9; ++m) {
            const std::vector<std::uint8_t> px = frame(base, beats[m], builds[m], m == 7, m == 8);
            const int ox = (m % 3) * W, oy = (m / 3) * H;
            for (int y = 0; y < H; ++y)
                std::copy_n(px.begin() + std::ptrdiff_t(y) * W * 4, W * 4,
                            sheet.begin() + (std::ptrdiff_t(oy + y) * W * 3 + ox) * 4);
        }
        CHECK(render::writePngBgra8(std::string(dir) + "/prism.png", sheet.data(), W * 3, H * 3, std::size_t(W) * 3 * 4));
    }
    if (const char* movie = std::getenv("REFORCE_PRISM_MOVIE")) {
        // Hung, then 3 s of a build's end (rising .4 .. 1), the drop on the beat after, 9 s on. 120 BPM. (The dancers
        // stand still.)
        const engine::stagefx::Stage fst = prismStage(base);
        engine::stagefx::Prism pr;
        pr.set(true);
        double beat = 0.0;
        for (int i = 0; i < 480; ++i) {
            beat += 2.0 / 120.0;
            pr.step(1.0 / 120.0, beat, 2.0, 0.0, fst, false);
        }
        bool fired = false;
        for (int i = 0; i < 720; ++i) {
            const double t = i / 60.0;
            beat += 2.0 / 60.0;
            if (t >= 3.0 && !fired && std::floor(beat) > std::floor(beat - 2.0 / 60.0)) {
                pr.fire();
                fired = true;
            }
            pr.step(1.0 / 60.0, beat, 2.0, t < 3.0 ? 0.4 + 0.2 * t : 0.0, fst, false);
            render::DancerStage v = base;
            paint(v, false, false);
            pr.streaks(fst, v.fx.streaks);
            pr.lights(v.fx.lights);
            encodePrism(p, gems, q, out, v, render::prismGemGpu(v.cam, pr.gem(), W, H));
            const auto px = read(out);
            char name[32];
            std::snprintf(name, sizeof name, "/f%03d.png", i);
            CHECK(render::writePngBgra8(std::string(movie) + name, px.data(), W, H, std::size_t(W) * 4));
        }
    }
    out->release();
    q->release();
}

// ---- the lighting rig (engine/StageRig; Peter 2026-12-11, a prototype: "more impressive lasers and effects ... lighting
// and laser rigging structure that could maybe hang from the ceiling above the dance floor and descend")
namespace {
engine::stagefx::Stage rigStage(const render::DancerStage& st) {
    engine::stagefx::Stage s = prismStage(st);
    s.eyeY = st.cam.eye.y;
    return s;
}
// The rig as the Visualizer runs it, at 120 BPM, its beams converging on the dancers' chests.
struct RigRun {
    engine::stagefx::Rig rig{1};
    engine::stagefx::Stage fst;
    double beat = 0.5, drop = 0;
    std::vector<V3> targets;
    explicit RigRun(const render::DancerStage& st, engine::stagefx::RigShape shape = engine::stagefx::RigShape::Halo)
        : fst(rigStage(st)) {
        rig.setShape(shape);
        for (int b = 0; b < st.bodyCount; ++b) targets.push_back(st.bodies[std::size_t(b)].headCenter - V3{0, 0.3f, 0});
    }
    // `seconds` on (a drop on the first beat line at or after `dropAt` s; `move` >= 0: held on that move).
    void go(double seconds, double dropAt = -1, int move = -1, double fps = 120.0) {
        for (int i = 0; i < int(std::lround(seconds * fps)); ++i) {
            const double b0 = beat;
            beat += 2.0 / fps;
            if (dropAt >= 0 && i / fps >= dropAt && std::floor(beat) > std::floor(b0)) {
                drop = 1.0;
                dropAt = -1;
            } else {
                drop = std::max(0.0, drop - 0.5 / fps);
            }
            if (move >= 0) rig.setMove(engine::stagefx::Rig::Move(move));
            rig.step(1.0 / fps, beat, 2.0, drop, fst, targets);
        }
    }
    // Started on a drop, down and lit: a bar of the hit's fan, then `move` for `beats` beats.
    void show(int move, double beats) {
        rig.start(true);
        go(4.5);
        go(beats / 2.0, -1, move);
    }
    void into(render::DancerStage& v) const {
        rig.parts(v.fx.rigParts);
        rig.beams(v.fx.rigBeams);
        rig.streaks(fst, v.fx.streaks);
        rig.lights(v.fx.lights);
    }
};
// The party's props `seconds` after a drop of confetti and balloons (engine/Party), knocked about by the dancers.
std::vector<engine::dance::BodyPart> partyProps(const render::DancerStage& st, double seconds, int confetti, int balloons) {
    engine::party::Party party(11);
    engine::party::Stage ps;
    ps.halfWidth = float(st.cam.halfWidth);
    ps.eyeZ = float(st.cam.eye.z);
    const engine::stagefx::Stage fs = rigStage(st);
    ps.ceiling = fs.ceiling;
    ps.ceilingWall = fs.ceiling + 0.2f;
    if (confetti > 0) party.dropConfetti(confetti);
    if (balloons > 0) party.dropBalloons(balloons);
    for (int i = 0; i < int(seconds * 60); ++i) party.step(1.0 / 60.0, ps, st.bodies.data(), st.bodyCount);
    std::vector<engine::dance::BodyPart> out;
    party.parts(out);
    return out;
}
engine::stagefx::RigBeam beamAt(V3 o, V3 to, float half, float level = 1.0f) {
    engine::stagefx::RigBeam b;
    b.o = o;
    b.dir = engine::dance::normalize(to - o);
    b.half = half;
    b.level = level;
    b.color = {0.9f, 0.95f, 1.0f};
    return b;
}
}  // namespace

TEST_CASE("dancers: the lighting rig: none draws as before; a beam lights the floor and the haze; dancers shadow it") {
    if (!device()) return;
    const int W = 960, H = 540;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(1, W, H, 1.0f);
    const render::DancerStage empty = stageWith(0, W, H, 1.0f);
    auto render = [&](const render::DancerStage& st) {
        fill(out, 22, 14, 10);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto lum = [&](const std::vector<std::uint8_t>& v, V3 w) {
        const V3 s = engine::projectStage(base.cam, w);
        int sum = 0;
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) {
                const int x = std::clamp(int(s.x * W) + dx, 0, W - 1), y = std::clamp(int(s.y * H) + dy, 0, H - 1);
                const std::size_t i = std::size_t((y * W + x) * 4);
                sum += v[i] + v[i + 1] + v[i + 2];
            }
        return sum / 25;
    };
    const auto plain = render(base);
    // No beams, no parts: exactly as before (the rig's light in every shader stays out).
    {
        render::DancerStage v = base;
        v.fx.rigHaze = 1.0f;
        CHECK(render(v) == plain);
    }
    // A beam from up left, down to the floor right of the dancer: its pool on the floor and its shaft in the haze;
    // the dancer in its way leaves a shadow in the pool (the dancer stands at the slot's spot).
    const V3 d0 = base.bodies[0].rootFloor;
    const V3 o{d0.x - 1.4f, 1.9f, d0.z}, to{d0.x + 0.65f, 0.0f, d0.z};
    render::DancerStage lit = base, litEmpty = empty;
    lit.fx.rigBeams.push_back(beamAt(o, to, 0.16f));
    litEmpty.fx.rigBeams = lit.fx.rigBeams;
    const auto a = render(lit), e = render(litEmpty), e0 = render(empty);
    // (Floor points well inside the pool: on its far side from the dancer, and where the dancer's shadow falls.)
    const V3 poolFar{to.x + 0.12f, 0.0f, to.z + 0.12f}, shade{to.x - 0.05f, 0.0f, to.z};
    INFO("pool (no dancer) " << lum(e, poolFar) << " vs no beam " << lum(e0, poolFar));
    CHECK(lum(e, poolFar) > lum(e0, poolFar) + 40);
    // The shaft in the haze, half way along.
    const V3 mid = o + (to - o) * 0.45f;
    INFO("haze half way: " << lum(e, mid) << " vs " << lum(e0, mid));
    CHECK(lum(e, mid) > lum(e0, mid) + 8);
    // The dancer's shadow: the pool behind them (from the lens) much darker than without them.
    const int withD = lum(a, shade) - lum(plain, shade), without = lum(e, shade) - lum(e0, shade);
    INFO("the pool where the dancer's shadow falls: +" << withD << " with the dancer, +" << without << " without");
    CHECK(without > 40);
    CHECK(withD < without / 2);
    out->release();
    q->release();
}

TEST_CASE("dancers: the lighting rig: a balloon in a beam glows; metallic confetti flashes; beams blaze in CO2 smoke") {
    if (!device()) return;
    const int W = 960, H = 540;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(0, W, H, 1.0f);
    auto render = [&](const render::DancerStage& st) {
        fill(out, 22, 14, 10);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto boxSum = [&](const std::vector<std::uint8_t>& v, V3 w, int r) {
        const V3 s = engine::projectStage(base.cam, w);
        long sum = 0;
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                const int x = std::clamp(int(s.x * W) + dx, 0, W - 1), y = std::clamp(int(s.y * H) + dy, 0, H - 1);
                const std::size_t i = std::size_t((y * W + x) * 4);
                sum += v[i] + v[i + 1] + v[i + 2];
            }
        return sum;
    };
    // A red latex balloon hanging in the air.
    engine::dance::BodyPart ball;
    const V3 bc{0.3f, 0.9f, -0.3f};
    ball.frame.o = bc - V3{0, 0.12f, 0};
    ball.len = 0.24f;
    ball.r0 = ball.r1 = 0.12f;
    ball.color0 = ball.color1 = {0.8f, 0.08f, 0.1f};
    ball.fabric[0] = ball.fabric[1] = 5;
    render::DancerStage dark = base;
    dark.props.push_back(ball);
    render::DancerStage inBeam = dark;
    inBeam.fx.rigBeams.push_back(beamAt({bc.x - 0.2f, 1.9f, bc.z}, bc, 0.06f));
    const long b0 = boxSum(render(dark), bc, 18), b1 = boxSum(render(inBeam), bc, 18);
    INFO("the balloon: " << b0 << " out of the beam, " << b1 << " in it");
    CHECK(b1 > b0 * 3 / 2);
    // Metallic confetti tumbling through a beam: some pieces flash bright (a highlight turned to the camera).
    {
        render::DancerStage c = base;
        std::uint32_t h = 99u;
        auto rnd = [&h] {
            h = h * 1664525u + 1013904223u;
            return float(h >> 8) / float(1u << 24);
        };
        for (int i = 0; i < 200; ++i) {
            engine::dance::BodyPart cf;
            const V3 pos{-0.25f + 0.5f * rnd(), 0.5f + 0.7f * rnd(), -0.55f + 0.5f * rnd()};
            const V3 axis = engine::dance::normalize({rnd() - 0.5f, rnd() - 0.5f, rnd() - 0.5f});
            cf.frame = engine::dance::frameAlong(pos, axis, engine::dance::normalize({rnd() - 0.5f, rnd() - 0.5f, rnd() - 0.5f}));
            cf.len = 0.03f;
            cf.r0 = cf.r1 = 0.009f;
            cf.scaleZ = 0.12f;
            cf.color0 = cf.color1 = {0.85f, 0.75f, 0.35f};
            cf.fabric[0] = cf.fabric[1] = 1;
            c.props.push_back(cf);
        }
        render::DancerStage cl = c;
        cl.fx.rigBeams.push_back(beamAt({0.0f, 2.0f, -0.3f}, {0.0f, 0.0f, -0.3f}, 0.2f));
        render::DancerStage beamOnly = base;
        beamOnly.fx.rigBeams = cl.fx.rigBeams;
        const auto v0 = render(c), v1 = render(cl), vb = render(beamOnly);
        int flashes = 0;
        for (std::size_t i = 0; i < v0.size(); i += 4) {
            // (brighter than the beam's own shaft behind it, and than the piece out of the beam)
            const int l1 = v1[i] + v1[i + 1] + v1[i + 2], l0 = v0[i] + v0[i + 1] + v0[i + 2], lb = vb[i] + vb[i + 1] + vb[i + 2];
            flashes += l1 > 600 && l1 > lb + 120 && l1 > l0 + 300;
        }
        INFO("confetti pixels flashing in the beam: " << flashes);
        CHECK(flashes > 20);
    }
    // Through a CO2 blast's cloud: much brighter along the beam in the cloud than in the haze of clear air.
    {
        render::DancerStage clear = base;
        const V3 o{0.0f, 1.9f, -0.9f}, to{0.0f, 0.0f, -0.9f};
        clear.fx.rigBeams.push_back(beamAt(o, to, 0.06f));
        render::DancerStage cloud = clear, cloudOnly = base;
        addPuffs(cloud, 60, 0.3f, 0.6f, -0.5f, 0.5f, 0.3f, 1.2f, -1.3f, -0.5f);
        cloudOnly.fx.puffs = cloud.fx.puffs;
        addPuffs(cloudOnly, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
        const V3 at = o + (to - o) * 0.6f;
        const long c0 = boxSum(render(clear), at, 4) - boxSum(render(base), at, 4);
        const long c1 = boxSum(render(cloud), at, 4) - boxSum(render(cloudOnly), at, 4);
        INFO("the beam's light along it: +" << c0 << " in clear air, +" << c1 << " in the cloud");
        CHECK(c1 > 2 * std::max(c0, 1L));
    }
    out->release();
    q->release();
}

TEST_CASE("dancers: the lighting rig costs at 1920x1080 (five dancers)") {
    if (!device()) return;
    const int W = 1920, H = 1080;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    fill(out, 40, 80, 120);
    const render::DancerStage st = stageWith(5, W, H, 1);
    auto measure = [&](const render::DancerStage& s) {
        double sum = 0;
        int n = 0;
        for (int f = 0; f < 40; ++f) {
            NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
            const double ms = encodeOnce(p, q, out, s);
            if (f >= 8) {
                sum += ms;
                ++n;
            }
            pool->release();
        }
        return sum / n;
    };
    using Move = engine::stagefx::Rig::Move;
    render::DancerStage fan = st, swirl = st, fog = st, smoke = st, smokeOnly = st, fogOnly = st;
    {
        RigRun r(st);
        r.show(int(Move::Fan), 0.2);
        r.into(fan);
    }
    {
        RigRun r(st);
        r.show(int(Move::Swirl), 3.0);
        r.into(swirl);
        r.into(fog);
        r.into(smoke);
    }
    for (auto* v : {&fog, &fogOnly}) {
        v->fx.fogCover = v->fx.fogDensity = 1.0f;
        v->fx.fogTime = 3.0f;
        addPuffs(*v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
    }
    smoke.fx.puffs = blastPuffs(st, 6.0);
    smoke.fx.puffTime = 6.0f;
    addPuffs(smoke, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
    smokeOnly.fx.puffs = smoke.fx.puffs;
    smokeOnly.fx.puffTime = 6.0f;
    addPuffs(smokeOnly, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
    measure(smoke);  // (warm up: the GPU's clock ramps up)
    const double without = 0.5 * (measure(st) + measure(st));
    const double msFan = measure(fan) - without, msSwirl = measure(swirl) - without;
    const double msFog = measure(fog) - measure(fogOnly), msSmoke = measure(smoke) - measure(smokeOnly);
    MESSAGE("1920x1080, 5 dancers: " << without << " ms GPU; the rig on the hit (fan, blinders) " << msFan
                                     << " ms more, swirling " << msSwirl << ", in the low fog " << msFog
                                     << " more than the fog alone, through a CO2 blast's clouds " << msSmoke
                                     << " more than the smoke alone; " << fan.fx.rigParts.size() << " parts");
    // Where it goes: the truss's parts (drawn as the dancers' are) and the beams (their light on everything, their
    // shafts), about half each.
    render::DancerStage partsOnly = swirl, beamsOnly = swirl;
    partsOnly.fx.rigBeams.clear();
    beamsOnly.fx.rigParts.clear();
    MESSAGE("the swirl's parts alone " << measure(partsOnly) - without << " ms, its beams alone "
                                       << measure(beamsOnly) - without);
    PERF_BUDGET(msSwirl < 3.0);  // loose (shared GPU; about 2.1 on an M-series Mac, 2026-12-11)
    PERF_BUDGET(msSmoke < 3.5);
    out->release();
    q->release();
}

// Snapshot sheets of the rig (Peter looks at them): REFORCE_RIG_VIEWS=dir, five dancers, 3 x 3 for each shape
// (rig_halo.png, rig_rect.png): coming down (LEDs chasing), landed (the beams searching), the hit (the fan snapping
// open, blinders), pillars, crossing beams, converging on a dancer, a swirl through a CO2 blast's clouds, out over the
// crowd in the low fog, the crown through confetti and balloons. With REFORCE_RIG_MOVIE=dir too: 30 frames a second
// of the halo coming down, the hit on a drop and three moves (20 s; a blast of CO2, confetti and balloons on the way).
// REFORCE_RIG_SIZE=W (default 640).
// Run: REFORCE_RIG_VIEWS=/tmp/x reforce_render_tests -tc="*lighting rig views*" --no-skip
TEST_CASE("dancers: lighting rig views" * doctest::skip()) {
    const char* dir = std::getenv("REFORCE_RIG_VIEWS");
    if (!device() || !dir) return;
    const int W = std::getenv("REFORCE_RIG_SIZE") ? std::atoi(std::getenv("REFORCE_RIG_SIZE")) : 640, H = W * 9 / 16;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(5, W, H, 1.0f);
    using engine::stagefx::Rig;
    using Move = Rig::Move;
    const auto blast = blastPuffs(base, 7.0);
    const auto props = partyProps(base, 6.0, 2400, 30);
    for (auto shape : {engine::stagefx::RigShape::Halo, engine::stagefx::RigShape::Rect}) {
        std::vector<std::uint8_t> sheet(std::size_t(W) * 3 * H * 3 * 4, 0);
        for (int m = 0; m < 9; ++m) {
            render::DancerStage v = base;
            RigRun r(base, shape);
            bool fog = false, smoke = false, party = false;
            switch (m) {
            case 0: r.rig.start(); r.go(9.0); break;                    // coming down
            case 1: r.rig.start(); r.go(16.5); break;                   // landed, searching
            case 2: r.rig.start(); r.go(17.0); r.go(0.33, 0.0); break;  // the hit (a drop once it is down)
            case 3: r.show(int(Move::Pillars), 2.05); break;
            case 4: r.show(int(Move::Cross), 1.5); break;
            case 5: r.show(int(Move::Converge), 4.2); break;
            case 6: r.show(int(Move::Swirl), 3.0); smoke = true; break;
            case 7: r.show(int(Move::Flyout), 2.1); fog = true; break;
            default: r.show(int(Move::Crown), 2.6); party = true; break;
            }
            r.into(v);
            if (fog) {
                v.fx.fogCover = v.fx.fogDensity = 1.0f;
                v.fx.fogTime = 3.0f;
                addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
            }
            if (smoke) {
                v.fx.puffs = blast;
                v.fx.puffTime = 7.0f;
                addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
            }
            if (party) v.props.insert(v.props.end(), props.begin(), props.end());
            if (m == 7) fillVisuals(out);
            else fill(out, 18, 10, 12);
            encodeOnce(p, q, out, v);
            const auto px = read(out);
            const int ox = (m % 3) * W, oy = (m / 3) * H;
            for (int y = 0; y < H; ++y)
                std::copy_n(px.begin() + std::ptrdiff_t(y) * W * 4, W * 4,
                            sheet.begin() + (std::ptrdiff_t(oy + y) * W * 3 + ox) * 4);
        }
        const std::string path = std::string(dir) + "/rig_" + engine::stagefx::rigShapeName(shape) + ".png";
        CHECK(render::writePngBgra8(path, sheet.data(), W * 3, H * 3, std::size_t(W) * 3 * 4));
    }
    if (const char* movie = std::getenv("REFORCE_RIG_MOVIE")) {
        // 120 BPM: started, a CO2 blast at 9 s, the drop at 12 s (the rig still coming down: the hit on the drop,
        // down within a bar), confetti and balloons from 12 s, 8 s of the show after it.
        RigRun r(base);
        engine::stagefx::Fog fogSim;
        engine::stagefx::Stage fs = r.fst;
        engine::party::Party party(11);
        engine::party::Stage ps;
        ps.halfWidth = float(base.cam.halfWidth);
        ps.eyeZ = float(base.cam.eye.z);
        ps.ceiling = fs.ceiling;
        ps.ceilingWall = fs.ceiling + 0.2f;
        r.rig.start();
        const int fps = 30;
        bool co2 = false, dropped = false;
        for (int i = 0; i < 20 * fps; ++i) {
            const double t = double(i) / fps;
            if (!co2 && t >= 9.0) {
                fogSim.fireCo2();
                co2 = true;
            }
            const bool dropNow = !dropped && t >= 12.0;
            if (dropNow) {
                party.dropConfetti(2400);
                party.dropBalloons(30);
                dropped = true;
            }
            for (int k = 0; k < 4; ++k) {
                const double b0 = r.beat;
                r.beat += 2.0 / (fps * 4);
                if (dropNow && k == 0) r.drop = 1.0;
                else r.drop = std::max(0.0, r.drop - 0.5 / (fps * 4));
                (void)b0;
                r.rig.step(1.0 / (fps * 4), r.beat, 2.0, r.drop, fs, r.targets);
                fogSim.step(1.0 / (fps * 4), r.beat, 2.0, fs, base.bodies.data(), base.bodyCount);
                party.step(1.0 / (fps * 4), ps, base.bodies.data(), base.bodyCount);
            }
            render::DancerStage v = base;
            r.into(v);
            v.fx.puffs = fogSim.puffs();
            v.fx.puffTime = float(fogSim.puffTime());
            if (!v.fx.puffs.empty()) addPuffs(v, 0, 0.0f, 0.0f, 0, 0, 0, 0, 0, 0);
            party.parts(v.props);
            fill(out, 18, 10, 12);
            encodeOnce(p, q, out, v);
            const auto px = read(out);
            char name[32];
            std::snprintf(name, sizeof name, "/f%03d.png", i);
            CHECK(render::writePngBgra8(std::string(movie) + name, px.data(), W, H, std::size_t(W) * 4));
        }
    }
    out->release();
    q->release();
}

namespace {
// A snow layer kDepth deep over the floor with a strip cleared across it (z in [-0.45, -0.25]), and its area.
void snowWithPath(render::DancerStage& st) {
    st.snowArea = {-3.0f, 3.0f, -2.0f, 1.2f};
    st.snowField.assign(std::size_t(engine::snow::kW) * engine::snow::kH, engine::snow::kDepth);
    for (int j = 0; j < engine::snow::kH; ++j) {
        const float z = st.snowArea[2] + (float(j) + 0.5f) * (st.snowArea[3] - st.snowArea[2]) / float(engine::snow::kH);
        if (z > -0.45f && z < -0.25f)
            for (int i = 0; i < engine::snow::kW; ++i) st.snowField[std::size_t(j * engine::snow::kW + i)] = 0.0f;
    }
    st.snowShow = 1.0f;
    st.snowTime = 2.0f;
}
}  // namespace

TEST_CASE("dancers: snow lies white on the floor, the floor shows where it was cleared, flakes in the air; none as before") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(0, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 12, 12, 12);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto rgb = [&](const std::vector<std::uint8_t>& px, V3 w) {
        const V3 s = engine::projectStage(base.cam, w);
        const int x = std::clamp(int(s.x * W), 0, W - 1), y = std::clamp(int(s.y * H), 0, H - 1);
        const std::size_t i = std::size_t((y * W + x) * 4);
        return std::array<int, 3>{px[i + 2], px[i + 1], px[i]};
    };
    auto lum = [](std::array<int, 3> c) { return c[0] + c[1] + c[2]; };
    const auto plain = renderWith(base);
    // None (not shown, or no layer): byte for byte as before.
    render::DancerStage off = base;
    off.snowField.assign(std::size_t(engine::snow::kW) * engine::snow::kH, engine::snow::kDepth);
    off.snowArea = {-3.0f, 3.0f, -2.0f, 1.2f};
    CHECK(renderWith(off) == plain);
    // Lying snow: bright and near white (no channel far below the others) on a dark floor; the cleared path the floor.
    render::DancerStage snowy = base;
    snowWithPath(snowy);
    const auto lying = renderWith(snowy);
    for (float x : {-0.6f, 0.0f, 0.5f}) {
        const auto c = rgb(lying, {x, 0, -0.9f}), f = rgb(plain, {x, 0, -0.9f});
        INFO("snow " << c[0] << "," << c[1] << "," << c[2] << " floor " << f[0] << "," << f[1] << "," << f[2]);
        CHECK(lum(c) > lum(f) + 300);
        CHECK(std::min({c[0], c[1], c[2]}) > 150);
        CHECK(std::max({c[0], c[1], c[2]}) < 255);  // (easing towards white, not clipped)
        const auto cut = rgb(lying, {x, 0, -0.35f}), cutPlain = rgb(plain, {x, 0, -0.35f});
        INFO("path " << cut[0] << "," << cut[1] << "," << cut[2] << " floor " << cutPlain[0] << "," << cutPlain[1] << "," << cutPlain[2]);
        CHECK(std::abs(lum(cut) - lum(cutPlain)) < 60);
    }
    // Flakes: a few soft dots in the air where they are, nothing elsewhere.
    render::DancerStage flakes = base;
    for (int k = 0; k < 5; ++k)
        flakes.snowSprites.insert(flakes.snowSprites.end(), {-0.8f + 0.4f * float(k), 0.9f, -0.5f, 0.04f, 0, -0.3f, 0, 1.0f});
    const auto air = renderWith(flakes);
    for (int k = 0; k < 5; ++k) CHECK(lum(rgb(air, {-0.8f + 0.4f * float(k), 0.9f, -0.5f})) > lum(rgb(plain, {-0.8f + 0.4f * float(k), 0.9f, -0.5f})) + 300);
    CHECK(lum(rgb(air, {-0.6f, 0.9f, -0.5f})) < lum(rgb(plain, {-0.6f, 0.9f, -0.5f})) + 10);  // between two
    out->release();
    q->release();
}

TEST_CASE("dancers: deep snow is a surface: a ball sunk in it is hidden, lying on it shows; a dusting hides nothing") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(0, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 12, 12, 12);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto rgb = [&](const std::vector<std::uint8_t>& px, V3 w) {
        const V3 s = engine::projectStage(base.cam, w);
        const int x = std::clamp(int(s.x * W), 0, W - 1), y = std::clamp(int(s.y * H), 0, H - 1);
        const std::size_t i = std::size_t((y * W + x) * 4);
        return std::array<int, 3>{px[i + 2], px[i + 1], px[i]};
    };
    const float depth = engine::snow::kDepth * engine::snow::kDeepScale;
    auto ball = [](V3 at) {
        BodyPart b;
        b.frame.o = at;
        b.r0 = b.r1 = 0.05f;
        b.color0 = b.color1 = {0.9f, 0.05f, 0.05f};
        return b;
    };
    render::DancerStage dusting = base;
    snowWithPath(dusting);
    dusting.props = {ball({-0.4f, 0.03f, -0.9f}), ball({0.4f, depth + 0.05f, -0.9f})};
    render::DancerStage deep = dusting;
    for (float& h : deep.snowField) h *= engine::snow::kDeepScale;
    deep.snowDeep = engine::snow::kDeepScale;
    const auto a = renderWith(dusting), b = renderWith(deep);
    const V3 sunk{-0.4f, 0.045f, -0.9f}, onTop{0.4f, depth + 0.05f, -0.9f};
    auto red = [](std::array<int, 3> c) { return c[0] > 2 * std::max(c[1], c[2]) + 30; };
    auto white = [](std::array<int, 3> c) { return std::min({c[0], c[1], c[2]}) > 150; };
    CHECK(red(rgb(a, sunk)));      // a dusting: drawn on the floor, the ball shows
    CHECK(white(rgb(b, sunk)));    // deep: the snow's surface in front of it
    CHECK(red(rgb(a, onTop)));
    CHECK(red(rgb(b, onTop)));
    out->release();
    q->release();
}

TEST_CASE("dancers: snow costs at 1920x1080 (five dancers, a full layer, the air full of flakes)") {
    if (!device()) return;
    const int W = 1920, H = 1080;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    fill(out, 40, 80, 120);
    const render::DancerStage base = stageWith(5, W, H, 1);
    render::DancerStage snowy = base;
    snowWithPath(snowy);
    engine::snow::Snow s(3);
    s.set(true);
    engine::party::Stage fs;
    fs.halfWidth = float(base.cam.halfWidth);
    fs.floorHalfWidth = fs.halfWidth * 1.3f;
    for (int i = 0; i < 1200; ++i) s.step(1.0 / 60.0, fs, nullptr, 0);
    s.sprites(snowy.snowSprites);
    auto avgOf = [&](const render::DancerStage& st) {
        double sum = 0;
        int n = 0;
        for (int f = 0; f < 60; ++f) {
            NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
            const double ms = encodeOnce(p, q, out, st);
            if (f >= 10) {
                sum += ms;
                ++n;
            }
            pool->release();
        }
        return sum / n;
    };
    const double without = avgOf(base), with = avgOf(snowy);
    MESSAGE("snow at 1920x1080, 5 dancers, " << snowy.snowSprites.size() / 8 << " flakes: " << with << " ms GPU (" << without
                                             << " without)");
    PERF_BUDGET(with - without < 1.0);  // (about .2-.4 measured)
    // Deep: the same layer piled up, drawn as a surface (the floor's shading at its height, the floor itself left out
    // under it).
    render::DancerStage deep = snowy;
    for (float& h : deep.snowField) h *= engine::snow::kDeepScale;
    deep.snowDeep = engine::snow::kDeepScale;
    const double withDeep = avgOf(deep);
    MESSAGE("deep snow at 1920x1080: " << withDeep << " ms GPU");
    PERF_BUDGET(withDeep - without < 1.2);
    out->release();
    q->release();
}

TEST_CASE("dancers: a flat toon card shows its drawing upright on its feet, hidden behind a nearer 3D dancer; none as before") {
    if (!device()) return;
    const int W = 640, H = 360;
    render::DancerPipeline p(device(), W, H, {});
    MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::Texture* out = makeOutput(W, H);
    const render::DancerStage base = stageWith(0, W, H, 1.0f);
    auto renderWith = [&](const render::DancerStage& st) {
        fill(out, 12, 12, 12);
        encodeOnce(p, q, out, st);
        return read(out);
    };
    auto rgb = [&](const std::vector<std::uint8_t>& px, const render::DancerStage& st, V3 w) {
        const V3 s = engine::projectStage(st.cam, w);
        const int x = std::clamp(int(s.x * W), 0, W - 1), y = std::clamp(int(s.y * H), 0, H - 1);
        const std::size_t i = std::size_t((y * W + x) * 4);
        return std::array<int, 3>{px[i + 2], px[i + 1], px[i]};
    };
    // A two-cell atlas: cell 0 a red figure on transparent, its top half red and its bottom half blue; cell 1 green.
    const int cw = 32, ch = 64;
    std::vector<std::uint8_t> atlas(std::size_t(2 * cw * ch * 4), 0);
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < 2 * cw; ++x) {
            const int lx = x % cw;
            if (lx < 4 || lx >= cw - 4 || y < 2) continue;  // a transparent margin
            std::uint8_t* px = &atlas[std::size_t((y * 2 * cw + x) * 4)];
            if (x < cw) {
                px[0] = y < ch / 2 ? 230 : 20;
                px[2] = y < ch / 2 ? 20 : 230;
            } else {
                px[1] = 230;
            }
            px[3] = 255;
        }
    p.setFlatAtlas(0, 2 * cw, ch, atlas.data());
    CHECK(p.flatAtlases() == 1);
    const auto plain = renderWith(base);
    // No cards: as before (the atlas alone draws nothing).
    CHECK(renderWith(base) == plain);
    CHECK(p.lastFlats() == 0);
    render::DancerStage st = base;
    engine::toonflat::Flat f;
    f.clip = 0;
    f.feet = {0.0f, 0.0f, -0.3f};
    f.width = 0.5f;
    f.height = 1.0f;
    f.anchorX = 0.5f;
    f.anchorY = 1.0f;
    f.uv[0] = 0.0f;
    f.uv[1] = 0.0f;
    f.uv[2] = 0.5f;
    f.uv[3] = 1.0f;
    st.flatLight = 0.0f;
    st.flats.push_back(f);
    const auto card = renderWith(st);
    CHECK(p.lastFlats() == 1);
    const auto top = rgb(card, st, {0.0f, 0.8f, -0.3f}), low = rgb(card, st, {0.0f, 0.2f, -0.3f});
    INFO("top " << top[0] << "," << top[1] << "," << top[2] << " low " << low[0] << "," << low[1] << "," << low[2]);
    CHECK(top[0] > 180);  // upright: red above
    CHECK(top[2] < 60);
    CHECK(low[2] > 180);  // blue below, standing on its feet
    CHECK(low[0] < 60);
    // Outside the card (beside it, above its head): the floor and the frame as before.
    for (const V3 w : {V3{0.6f, 0.5f, -0.3f}, V3{0.0f, 1.2f, -0.3f}}) {
        const auto a = rgb(card, st, w), b = rgb(plain, st, w);
        CHECK(std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) < 30);
    }
    // The other cell: green.
    st.flats[0].uv[0] = 0.5f;
    st.flats[0].uv[2] = 1.0f;
    const auto green = rgb(renderWith(st), st, {0.0f, 0.5f, -0.3f});
    CHECK(green[1] > 180);
    CHECK(green[0] < 60);
    // A 3D dancer standing in front of it hides it; behind it, it is hidden by the card.
    st.flats[0].uv[0] = 0.0f;
    st.flats[0].uv[2] = 0.5f;
    render::DancerStage front = stageWith(1, W, H, 1.0f);
    front.flats = st.flats;
    front.flatLight = 0.0f;
    front.flats[0].feet = {front.bodies[0].rootFloor.x, 0.0f, front.bodies[0].rootFloor.z - 0.6f};
    const auto behind = rgb(renderWith(front), front, {front.flats[0].feet.x, 0.55f, front.flats[0].feet.z});
    INFO("card behind a dancer: " << behind[0] << "," << behind[1] << "," << behind[2]);
    CHECK(!(behind[2] > 180 && behind[0] < 60));  // not the card's blue: the dancer is in front
    front.flats[0].feet.z = front.bodies[0].rootFloor.z + 0.5f;
    const auto before = rgb(renderWith(front), front, {front.flats[0].feet.x, 0.3f, front.flats[0].feet.z});
    CHECK(before[2] > 180);  // in front: the card
    p.clearFlatAtlases();
    CHECK(p.flatAtlases() == 0);
    out->release();
    q->release();
}
