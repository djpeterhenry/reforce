// The heart meter's picture (render/HeartMeterPipeline): the shader builds, the heart is drawn where asked, filled red
// from its point up to the level, glass above, nothing far from it; the Syphon alpha only when tracked.
//   REFORCE_HEARTMETER_PNG=path writes the test frame (four levels side by side) for a look.
#include <doctest/doctest.h>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <cstdint>
#include <cstdlib>
#include <vector>

#include "render/HeartMeterPipeline.hpp"
#include "render/ImageFiles.hpp"

using namespace reforce::render;

TEST_CASE("heart meter: drawn, filled to its level") {
    MTL::Device* dev = MTL::CreateSystemDefaultDevice();
    REQUIRE(dev);
    const int W = 800, H = 300;
    MTL::TextureDescriptor* td =
        MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, NS::UInteger(W), NS::UInteger(H), false);
    td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    td->setStorageMode(MTL::StorageModeShared);
    MTL::Texture* out = dev->newTexture(td);
    std::vector<std::uint8_t> px(std::size_t(W * H * 4));
    for (int i = 0; i < W * H; ++i) {  // dark gray, alpha 0
        px[std::size_t(i * 4)] = px[std::size_t(i * 4 + 1)] = px[std::size_t(i * 4 + 2)] = 40;
        px[std::size_t(i * 4 + 3)] = 0;
    }
    out->replaceRegion(MTL::Region(0, 0, NS::UInteger(W), NS::UInteger(H)), 0, px.data(), NS::UInteger(W * 4));
    MTL::CommandQueue* q = dev->newCommandQueue();
    HeartMeterPipeline meter(dev);
    const float levels[4] = {0.0f, 0.35f, 0.7f, 1.0f};
    MTL::CommandBuffer* c = q->commandBuffer();
    for (int i = 0; i < 4; ++i) {
        HeartMeterLook l;
        l.x = 100.0f + 200.0f * float(i);
        l.y = 150.0f;
        l.size = 120.0f;
        l.level = levels[i];
        l.opacity = 1.0f;
        l.time = 1.0f;
        meter.encode(c, out, l, i == 3);  // (only the full one into the alpha)
    }
    c->commit();
    c->waitUntilCompleted();
    out->getBytes(px.data(), NS::UInteger(W * 4), MTL::Region(0, 0, NS::UInteger(W), NS::UInteger(H)), 0);
    if (const char* png = std::getenv("REFORCE_HEARTMETER_PNG")) writePngBgra8(png, px.data(), W, H, std::size_t(W * 4));
    auto at = [&](int x, int y, int ch) { return int(px[std::size_t((y * W + x) * 4 + ch)]); };  // B G R A
    // Heart units: y up from its point; the middle (.56) at l.y, so the point is .56 x 120 = 67 px below it.
    const int low = 150 + 45, high = 150 - 40;  // near the point; in the lobes
    for (int i = 0; i < 4; ++i) {
        const int x = 100 + 200 * i;
        INFO("level " << levels[i]);
        const bool redLow = at(x, low, 2) > at(x, low, 1) + 60;
        const bool redHigh = at(x - 30, high, 2) > at(x - 30, high, 1) + 60;
        CHECK(redLow == (levels[i] > 0.2f));
        CHECK(redHigh == (levels[i] > 0.9f));
        CHECK(at(x + 99, 5, 2) == 40);  // far from it: untouched
    }
    CHECK(at(100, low, 3) == 0);   // not tracked: alpha left alone
    CHECK(at(700, low, 3) > 200);  // tracked: the heart is opaque in the alpha
    q->release();
    out->release();
    dev->release();
}
