// The heart meter: see HeartMeterPipeline.hpp.
#include "render/HeartMeterPipeline.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <stdexcept>
#include <string>

#include "render/GpuPoison.hpp"
#include "render/ShaderCompiler.hpp"

namespace reforce::render {
namespace {

constexpr const char* kShaders = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct MeterU {
    float4 a;   // middle x, y (px), size (px), frame width
    float4 b;   // frame height, level, opacity, time
    float4 c;   // beat, flash, pop, cooling
};
struct MOut { float4 position [[position]]; float2 px; };
constant float kReach = 1.9f;  // the quad's half size over the heart's size (its glow and the fill's ring)

vertex MOut meter_vs(uint vid [[vertex_id]], constant MeterU& U [[buffer(0)]]) {
    const float2 c = float2(float(vid & 1u), float((vid >> 1) & 1u)) * 2.0f - 1.0f;
    const float2 px = U.a.xy + c * U.a.z * kReach;
    MOut o;
    o.position = float4(px.x / U.a.w * 2.0f - 1.0f, 1.0f - px.y / U.b.x * 2.0f, 0.0f, 1.0f);
    o.px = px;
    return o;
}

static float dot2(float2 v) { return dot(v, v); }
// Inigo Quilez's exact heart: its point at the origin, the lobes' tops at about y 1.1, x within about +-.62.
static float sdHeart(float2 p) {
    p.x = abs(p.x);
    if (p.y + p.x > 1.0f) return sqrt(dot2(p - float2(0.25f, 0.75f))) - sqrt(2.0f) / 4.0f;
    return sqrt(min(dot2(p - float2(0.0f, 1.0f)), dot2(p - 0.5f * max(p.x + p.y, 0.0f)))) * sign(p.x - p.y);
}
static float hash21(float2 p) {
    p = fract(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return fract(p.x * p.y);
}

fragment float4 meter_fs(MOut in [[stage_in]], constant MeterU& U [[buffer(0)]]) {
    const float size = U.a.z, level = saturate(U.b.y), op = saturate(U.b.z), t = U.b.w;
    const float beat = U.c.x, flash = U.c.y, pop = U.c.z, cool = U.c.w;
    // Heart units: y up from its point, the middle of the heart at the quad's middle; it swells with the beat and a
    // heart coming in.
    const float swell = 1.0f + 0.05f * beat + 0.10f * pop + 0.12f * flash;
    const float2 q = (in.px - U.a.xy) / size;
    const float2 p = float2(q.x, 0.56f - q.y) / swell;
    const float aa = 1.2f / (size * swell);
    const float d = sdHeart(p);
    const float inside = 1.0f - smoothstep(-aa, aa, d);

    // The liquid: from the point up to the level, its surface waving (flat when empty or full).
    const float top = mix(-0.04f, 1.14f, level);
    const float waveAmp = 0.03f * smoothstep(0.0f, 0.08f, level) * (1.0f - smoothstep(0.92f, 1.0f, level));
    const float surf = top + waveAmp * (sin(p.x * 11.0f + t * 3.1f) + 0.6f * sin(p.x * 17.0f - t * 4.3f));
    const float wet = 1.0f - smoothstep(-aa, aa, p.y - surf);
    float3 ruby = mix(float3(0.42f, 0.0f, 0.06f), float3(1.0f, 0.12f, 0.28f), saturate(p.y / max(top, 0.2f)));
    ruby += float3(1.0f, 0.55f, 0.65f) * 0.55f * exp(-abs(p.y - surf) / (0.025f + aa));  // the bright surface line
    // Bubbles rising through it.
    {
        const float2 g = float2(p.x * 9.0f, p.y * 9.0f - t * 1.6f);
        const float2 cell = floor(g), f = fract(g) - 0.5f;
        const float h = hash21(cell);
        const float r = 0.08f + 0.1f * h;
        ruby += float3(1.0f, 0.7f, 0.75f) * 0.5f * step(0.72f, h) * (1.0f - smoothstep(r - 0.05f, r, length(f)));
    }
    // The glass above the liquid: dark, a little red, see-through.
    const float3 glass = float3(0.16f, 0.03f, 0.06f);
    const float glassA = 0.42f;
    // The rim: bright, warm pink; silver while it cools down (all silver until the last fifth, then back to pink).
    const float silver = saturate(cool * 5.0f);
    const float3 rimCol = mix(float3(1.0f, 0.45f, 0.6f), float3(0.85f, 0.88f, 0.95f), silver);
    // Recharging: a silver line rising from the point to the top as the cooldown runs out, faint silver below it.
    const float chargeTop = mix(-0.04f, 1.14f, 1.0f - cool);
    const float chargeOn = step(0.001f, cool);
    const float chargeLine = chargeOn * inside * exp(-abs(p.y - chargeTop) / (0.02f + aa));
    const float chargeBelow = chargeOn * inside * (1.0f - smoothstep(-aa, aa, p.y - chargeTop)) * 0.18f;
    const float rim = exp(-abs(d) / (0.018f + aa)) * (0.65f + 0.35f * beat);
    // Its glow round it, stronger the fuller it is (and on the beat), and the flash when it fills.
    const float glowAmt = (0.25f + 0.75f * level) * (0.7f + 0.3f * beat) * (1.0f - 0.6f * silver) + 2.5f * flash;
    const float glow = exp(-max(d, 0.0f) / 0.12f) * (1.0f - inside) * glowAmt * 0.55f;
    // A ring going out when it fills.
    const float ringR = (1.0f - flash) * 0.9f;
    const float ring = flash * exp(-abs(d - ringR) / 0.03f) * (1.0f - inside);
    // A gloss on the upper left lobe.
    const float2 gp = (p - float2(-0.26f, 0.86f)) / float2(0.13f, 0.07f);
    const float gloss = inside * (1.0f - smoothstep(0.6f, 1.0f, length(gp))) * 0.55f;

    float3 col = mix(glass, ruby, wet);
    float a = inside * mix(glassA, 1.0f, wet);
    col = col * a;  // premultiplied from here
    col += rimCol * rim * 0.9f;
    col += float3(1.0f, 0.95f, 0.97f) * gloss;
    col += float3(1.0f, 0.95f, 0.98f) * flash * 0.6f * inside;  // the whole heart lights up as it fills
    col += float3(0.85f, 0.88f, 0.95f) * (chargeLine * 0.8f + chargeBelow);
    col += float3(1.0f, 0.2f, 0.4f) * glow;
    col += float3(1.0f, 0.75f, 0.85f) * ring;
    a = saturate(a + rim * 0.6f + glow * 0.25f + ring * 0.4f + chargeLine * 0.5f + chargeBelow);
    return float4(col, a) * op;
}
)MSL";

MTL::RenderPipelineState* makePso(MTL::Device* device, MTL::Library* lib, const char* label, MTL::ColorWriteMask mask) {
    MTL::Function* v = loadFunction(lib, "meter_vs");
    MTL::Function* f = loadFunction(lib, "meter_fs");
    MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
    d->setLabel(NS::String::string(label, NS::UTF8StringEncoding));
    d->setVertexFunction(v);
    d->setFragmentFunction(f);
    auto* ca = d->colorAttachments()->object(0);
    ca->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
    ca->setBlendingEnabled(true);
    ca->setRgbBlendOperation(MTL::BlendOperationAdd);
    ca->setAlphaBlendOperation(MTL::BlendOperationAdd);
    ca->setSourceRGBBlendFactor(MTL::BlendFactorOne);
    ca->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
    ca->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
    ca->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
    ca->setWriteMask(mask);
    NS::Error* e = nullptr;
    MTL::RenderPipelineState* pso = device->newRenderPipelineState(d, &e);
    d->release();
    v->release();
    f->release();
    if (!pso)
        throw std::runtime_error(std::string("pipeline '") + label +
                                 "' failed: " + (e ? e->localizedDescription()->utf8String() : "?"));
    return pso;
}

}  // namespace

HeartMeterPipeline::HeartMeterPipeline(MTL::Device* device) {
    MTL::Library* lib = compileLibrary(device, kShaders, "reforce.heartmeter");
    try {
        // Color only: the frame's alpha is 1, or the tracked Syphon alpha (alphaPso_).
        pso_ = makePso(device, lib, "heart meter",
                       MTL::ColorWriteMask(MTL::ColorWriteMaskRed | MTL::ColorWriteMaskGreen | MTL::ColorWriteMaskBlue));
        alphaPso_ = makePso(device, lib, "heart meter (Syphon alpha)", MTL::ColorWriteMaskAlpha);
    } catch (...) {
        lib->release();
        if (pso_) pso_->release();
        throw;
    }
    lib->release();
}

HeartMeterPipeline::~HeartMeterPipeline() {
    if (pso_) pso_->release();
    if (alphaPso_) alphaPso_->release();
}

void HeartMeterPipeline::encode(MTL::CommandBuffer* cmd, MTL::Texture* output, const HeartMeterLook& l, bool trackAlpha) {
    if (!cmd || !output || l.opacity <= 0.001f || l.size < 2.0f) return;
    struct {
        float a[4], b[4], c[4];
    } U{{l.x, l.y, l.size, float(output->width())},
        {float(output->height()), std::clamp(l.level, 0.0f, 1.0f), std::clamp(l.opacity, 0.0f, 1.0f), l.time},
        {std::clamp(l.beat, 0.0f, 1.0f), std::clamp(l.flash, 0.0f, 1.0f), std::clamp(l.pop, 0.0f, 1.0f),
         std::clamp(l.cooling, 0.0f, 1.0f)}};
    MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* att = pass->colorAttachments()->object(0);
    att->setTexture(output);
    att->setLoadAction(MTL::LoadActionLoad);
    att->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
    enc->setLabel(NS::String::string("heart meter", NS::UTF8StringEncoding));
    enc->setVertexBytes(&U, sizeof U, 0);
    enc->setFragmentBytes(&U, sizeof U, 0);
    enc->setRenderPipelineState(pso_);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4));
    if (trackAlpha) {
        enc->setRenderPipelineState(alphaPso_);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4));
    }
    enc->endEncoding();
}

}  // namespace reforce::render
