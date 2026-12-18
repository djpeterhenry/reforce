// MilkDrop over the camera (docs/milkdrop-design.md, "Over the camera"): render/MilkMix and render/MilkPipeline on
// the GPU, offscreen.
//   - keyed: MilkDrop adds no opacity of its own (the key goes by its color) and covers what was opaque by its weight;
//     solid: it raises the alpha by its weight; a crossfade of a solid and a keyed preset; no alpha tracking leaves it
//   - the tracked body painted into the feedback picture: the silhouette (fill, mirrored, outline) in the given color,
//     and a hand trail line
//   - through a whole frame of a preset that zooms hard, the silhouette shows where the camera has it (painted after
//     the warp, not before: Peter 2026-12-17, the outline did not line up with the camera)
#include <doctest/doctest.h>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <vector>

#include "milk/Preset.hpp"
#include "milk/PresetFile.hpp"
#include "render/MilkMix.hpp"
#include "render/MilkPipeline.hpp"

using namespace reforce;

namespace {

MTL::Device* device() {
    static MTL::Device* d = MTL::CreateSystemDefaultDevice();
    return d;
}

MTL::Texture* sharedTexture(MTL::PixelFormat fmt, int w, int h, const void* bytes, int bpp) {
    MTL::TextureDescriptor* td =
        MTL::TextureDescriptor::texture2DDescriptor(fmt, NS::UInteger(w), NS::UInteger(h), false);
    td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    td->setStorageMode(MTL::StorageModeShared);
    MTL::Texture* t = device()->newTexture(td);
    if (bytes) t->replaceRegion(MTL::Region(0, 0, NS::UInteger(w), NS::UInteger(h)), 0, bytes, NS::UInteger(w * bpp));
    return t;
}

std::vector<std::uint8_t> readBgra(MTL::Texture* t) {
    const int w = int(t->width()), h = int(t->height());
    std::vector<std::uint8_t> px(std::size_t(w * h * 4));
    t->getBytes(px.data(), NS::UInteger(w * 4), MTL::Region(0, 0, NS::UInteger(w), NS::UInteger(h)), 0);
    return px;
}

void run(const std::function<void(MTL::CommandBuffer*)>& f) {
    static MTL::CommandQueue* q = device()->newCommandQueue();
    MTL::CommandBuffer* cmd = q->commandBuffer();
    f(cmd);
    cmd->commit();
    cmd->waitUntilCompleted();
}

// The pixel at (x, y): b, g, r, a.
std::array<int, 4> at(const std::vector<std::uint8_t>& px, int w, int x, int y) {
    const std::uint8_t* p = &px[std::size_t((y * w + x) * 4)];
    return {p[0], p[1], p[2], p[3]};
}

bool near(int a, int b, int tol = 3) { return std::abs(a - b) <= tol; }

}  // namespace

TEST_CASE("milk over the camera: keyed and solid alpha") {
    constexpr int W = 8, H = 4;
    // MilkDrop's picture: the left half black, the right half white.
    std::vector<std::uint8_t> src(W * H * 4);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            std::uint8_t* p = &src[std::size_t((y * W + x) * 4)];
            p[0] = p[1] = p[2] = x < W / 2 ? 0 : 255;
            p[3] = 255;
        }
    MTL::Texture* milk = sharedTexture(MTL::PixelFormatBGRA8Unorm, W, H, src.data(), 4);
    // The frame below: gray, half opaque (a ColorKey = 0 movie at half strength, say).
    std::vector<std::uint8_t> under(W * H * 4);
    for (std::size_t i = 0; i < under.size(); i += 4) {
        under[i] = under[i + 1] = under[i + 2] = 100;
        under[i + 3] = 128;
    }
    render::MilkMix mix(device());
    auto frame = [&](float wa, MTL::Texture* b, float wb, bool track, bool solidA, bool solidB) {
        MTL::Texture* out = sharedTexture(MTL::PixelFormatBGRA8Unorm, W, H, under.data(), 4);
        run([&](MTL::CommandBuffer* cmd) { mix.encode(cmd, out, milk, wa, b, wb, track, solidA, solidB); });
        auto px = readBgra(out);
        out->release();
        return px;
    };

    SUBCASE("keyed, full: no opacity of its own, the color is MilkDrop's") {
        const auto px = frame(1, nullptr, 0, true, false, true);
        CHECK(at(px, W, 0, 0)[3] == 0);
        CHECK(at(px, W, 0, 0)[2] == 0);
        CHECK(at(px, W, W - 1, 0)[3] == 0);  // the key goes by the color: white is kept by the backdrop pass
        CHECK(at(px, W, W - 1, 0)[2] == 255);
    }
    SUBCASE("solid, full: opaque") {
        const auto px = frame(1, nullptr, 0, true, true, true);
        CHECK(at(px, W, 0, 0)[3] == 255);
        CHECK(at(px, W, W - 1, 0)[3] == 255);
    }
    SUBCASE("keyed, half: covers half of what was opaque, mixes half the color") {
        const auto px = frame(0.5f, nullptr, 0, true, false, true);
        CHECK(near(at(px, W, 0, 0)[3], 64));
        CHECK(near(at(px, W, 0, 0)[2], 50));
        CHECK(near(at(px, W, W - 1, 0)[2], 178));
    }
    SUBCASE("solid, half: raises the alpha by its weight") {
        const auto px = frame(0.5f, nullptr, 0, true, true, true);
        CHECK(near(at(px, W, 0, 0)[3], 192));
    }
    SUBCASE("crossfade of a solid and a keyed preset: the solid one's weight") {
        const auto px = frame(0.5f, milk, 0.5f, true, true, false);
        CHECK(near(at(px, W, 0, 0)[3], 128));
        const auto px2 = frame(0.25f, milk, 0.75f, true, false, true);
        CHECK(near(at(px2, W, 0, 0)[3], 191));
    }
    SUBCASE("no alpha tracked: the alpha stays") {
        const auto px = frame(1, nullptr, 0, false, false, false);
        CHECK(at(px, W, 0, 0)[3] == 128);
        CHECK(at(px, W, W - 1, 0)[2] == 255);
    }
    milk->release();
}

TEST_CASE("milk over the camera: the tracked body painted into the picture") {
    constexpr int W = 64, H = 32;
    render::MilkPipeline pipe(device(), W, H, false);  // 8-bit feedback: BGRA8
    // The person mask: the left half (camera coordinates).
    constexpr int MW = 32, MH = 16;
    std::vector<std::uint8_t> m(MW * MH);
    for (int y = 0; y < MH; ++y)
        for (int x = 0; x < MW; ++x) m[std::size_t(y * MW + x)] = x < MW / 2 ? 255 : 0;
    MTL::Texture* mask = sharedTexture(MTL::PixelFormatR8Unorm, MW, MH, m.data(), 1);
    MTL::Texture* copy = sharedTexture(MTL::PixelFormatBGRA8Unorm, W, H, nullptr, 4);
    auto paint = [&](const render::MilkPipeline::BodyPaint& b, std::array<float, 3> color) {
        run([&](MTL::CommandBuffer* cmd) {
            pipe.clear(cmd);
            pipe.paintBody(cmd, b, color);
            MTL::BlitCommandEncoder* bl = cmd->blitCommandEncoder();
            bl->copyFromTexture(pipe.image(), copy);
            bl->endEncoding();
        });
        return readBgra(copy);
    };
    render::MilkPipeline::BodyPaint b;
    b.mask = mask;
    b.amount = 1;

    SUBCASE("fill, in the given color") {
        b.mode = 1;
        const auto px = paint(b, {1, 0, 0});
        CHECK(at(px, W, 4, 16)[2] == 255);  // red
        CHECK(at(px, W, 4, 16)[0] == 0);
        CHECK(at(px, W, W - 5, 16)[2] == 0);  // outside the person: untouched (black)
    }
    SUBCASE("fill, mirrored") {
        b.mode = 1;
        b.mirror = true;
        const auto px = paint(b, {1, 1, 1});
        CHECK(at(px, W, 4, 16)[1] == 0);
        CHECK(at(px, W, W - 5, 16)[1] == 255);
    }
    SUBCASE("outline: the edge, not the inside") {
        b.mode = 2;
        const auto px = paint(b, {1, 1, 1});
        CHECK(at(px, W, 4, 16)[1] == 0);
        CHECK(at(px, W, W / 2, 16)[1] > 100);
    }
    SUBCASE("amount 0 and no hand lines: nothing") {
        b.mode = 1;
        b.amount = 0;
        const auto px = paint(b, {1, 1, 1});
        CHECK(at(px, W, 4, 16)[1] == 0);
    }
    SUBCASE("a hand trail line, without the silhouette") {
        b.mode = 0;
        b.segments = 1;
        b.seg[0] = {0.1f, 0.5f, 0.9f, 0.5f, 3.0f / H, 1.0f};  // across the middle, 3 px radius
        const auto px = paint(b, {0, 0, 1});
        CHECK(at(px, W, W / 2, H / 2)[0] == 255);  // blue on the line
        CHECK(at(px, W, W / 2, 2)[0] == 0);        // off it
        CHECK(at(px, W, 1, H / 2)[0] == 0);        // past its end
    }
    copy->release();
    mask->release();
}

TEST_CASE("milk over the camera: the silhouette lines up through a zooming preset") {
    constexpr int W = 64, H = 32;
    render::MilkPipeline pipe(device(), W, H, false);
    // The person: the left quarter of the camera.
    constexpr int MW = 32, MH = 16;
    std::vector<std::uint8_t> m(MW * MH);
    for (int y = 0; y < MH; ++y)
        for (int x = 0; x < MW; ++x) m[std::size_t(y * MW + x)] = x < MW / 4 ? 255 : 0;
    MTL::Texture* mask = sharedTexture(MTL::PixelFormatR8Unorm, MW, MH, m.data(), 1);
    MTL::Texture* out = sharedTexture(MTL::PixelFormatBGRA8Unorm, W, H, nullptr, 4);
    // Zoom 2 about the middle: painted before the warp, the quarter would be pushed off the picture.
    milk::Preset preset(milk::PresetFile::parse(
        "[preset00]\nzoom=2\nrot=0\nwarp=0\nfDecay=1\nfGammaAdj=1\nfWaveAlpha=0\nfVideoEchoAlpha=0\n"));
    milk::FrameInput in;
    in.width = W;
    in.height = H;
    in.meshX = 8;
    in.meshY = 6;
    milk::FrameOut f;
    preset.frame(in, f);
    render::MilkPipeline::BodyPaint b;
    b.mask = mask;
    b.mode = 1;
    b.amount = 1;
    run([&](MTL::CommandBuffer* cmd) {
        pipe.clear(cmd);
        pipe.encode(cmd, f, out, nullptr, &b, {1, 1, 1});
    });
    const auto px = readBgra(out);
    CHECK(at(px, W, 8, H / 2)[1] > 200);  // inside the person, as on the camera
    CHECK(at(px, W, 24, H / 2)[1] < 30);  // outside
    out->release();
    mask->release();
}
