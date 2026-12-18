#include "render/MilkMix.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "render/GpuPoison.hpp"
#include "render/ShaderCompiler.hpp"

namespace reforce::render {
namespace {

constexpr const char* kShaders = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct FullOut { float4 position [[position]]; float2 uv; };
vertex FullOut mm_full_vs(uint vid [[vertex_id]]) {
    const float2 p = float2((vid << 1) & 2, vid & 2);
    FullOut o;
    o.position = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    o.uv = float2(p.x, 1.0f - p.y);
    return o;
}

struct MU { float wa; float wb; float sa; float sb; };

// Premultiplied: blended One / OneMinusBlendAlpha (the blend color's alpha is wa + wb), so the frame keeps
// 1 - (wa + wb) of its color and its alpha; the alpha adds the solid pictures' weights (sa, sb: 1 solid, 0 keyed).
fragment float4 mm_fs(FullOut in [[stage_in]], constant MU& U [[buffer(0)]], texture2d<float> a [[texture(0)]],
                      texture2d<float> b [[texture(1)]], sampler s [[sampler(0)]]) {
    float3 c = float3(0.0f);
    if (U.wa > 0.0f) c += U.wa * a.sample(s, in.uv).rgb;
    if (U.wb > 0.0f) c += U.wb * b.sample(s, in.uv).rgb;
    return float4(c, U.wa * U.sa + U.wb * U.sb);
}

// The melt back to reforce: a MilkDrop picture's brightness (its brightest channel, so saturated colors count)
// mixed into reforce's intensity buffer by `w` (alpha-blended).
fragment float4 mm_value_fs(FullOut in [[stage_in]], constant float& w [[buffer(0)]], texture2d<float> a [[texture(0)]],
                            sampler s [[sampler(0)]]) {
    const float3 c = a.sample(s, in.uv).rgb;
    return float4(max(c.r, max(c.g, c.b)), 0.0f, 0.0f, w);
}
)MSL";

struct MU {
    float wa, wb, sa, sb;
};

}  // namespace

MilkMix::MilkMix(MTL::Device* device) : device_(device->retain()) {
    MTL::Library* lib = compileLibrary(device_, kShaders, "reforce.milkmix");
    MTL::Function* v = loadFunction(lib, "mm_full_vs");
    MTL::Function* f = loadFunction(lib, "mm_fs");
    MTL::Function* fv = loadFunction(lib, "mm_value_fs");
    lib->release();
    const MTL::PixelFormat valueFormats[2] = {MTL::PixelFormatR8Unorm, MTL::PixelFormatR16Float};
    for (int k = 0; k < 2; ++k) {
        MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
        d->setLabel(NS::String::string("milkdrop melt into reforce", NS::UTF8StringEncoding));
        d->setVertexFunction(v);
        d->setFragmentFunction(fv);
        auto* at = d->colorAttachments()->object(0);
        at->setPixelFormat(valueFormats[k]);
        at->setBlendingEnabled(true);
        at->setSourceRGBBlendFactor(MTL::BlendFactorSourceAlpha);
        at->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        NS::Error* e = nullptr;
        valuePso_[k] = device_->newRenderPipelineState(d, &e);
        d->release();
        if (!valuePso_[k]) {
            v->release();
            f->release();
            fv->release();
            throw std::runtime_error(std::string("milkdrop melt pipeline failed: ") +
                                     (e ? e->localizedDescription()->utf8String() : "?"));
        }
    }
    fv->release();
    for (int k = 0; k < 2; ++k) {
        MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
        d->setLabel(NS::String::string("milkdrop mix", NS::UTF8StringEncoding));
        d->setVertexFunction(v);
        d->setFragmentFunction(f);
        auto* at = d->colorAttachments()->object(0);
        at->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
        at->setBlendingEnabled(true);
        at->setSourceRGBBlendFactor(MTL::BlendFactorOne);
        at->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusBlendAlpha);
        at->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
        at->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusBlendAlpha);
        if (k == 0) at->setWriteMask(MTL::ColorWriteMaskRed | MTL::ColorWriteMaskGreen | MTL::ColorWriteMaskBlue);
        NS::Error* e = nullptr;
        pso_[k] = device_->newRenderPipelineState(d, &e);
        d->release();
        if (!pso_[k]) {
            v->release();
            f->release();
            throw std::runtime_error(std::string("milkdrop mix pipeline failed: ") +
                                     (e ? e->localizedDescription()->utf8String() : "?"));
        }
    }
    v->release();
    f->release();
    MTL::SamplerDescriptor* sd = MTL::SamplerDescriptor::alloc()->init();
    sd->setMinFilter(MTL::SamplerMinMagFilterLinear);
    sd->setMagFilter(MTL::SamplerMinMagFilterLinear);
    sd->setSAddressMode(MTL::SamplerAddressModeClampToEdge);
    sd->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
    linear_ = device_->newSamplerState(sd);
    sd->release();
}

MilkMix::~MilkMix() {
    for (auto* p : pso_)
        if (p) p->release();
    for (auto* p : valuePso_)
        if (p) p->release();
    if (linear_) linear_->release();
    device_->release();
}

void MilkMix::encode(MTL::CommandBuffer* cmd, MTL::Texture* output, MTL::Texture* a, float wa, MTL::Texture* b,
                     float wb, bool trackAlpha, bool solidA, bool solidB) {
    MU u{a ? std::clamp(wa, 0.0f, 1.0f) : 0.0f, b ? std::clamp(wb, 0.0f, 1.0f) : 0.0f, solidA ? 1.0f : 0.0f,
         solidB ? 1.0f : 0.0f};
    const float sum = u.wa + u.wb;
    if (!output || !(sum > 0.0f)) return;
    if (sum > 1.0f) {
        u.wa /= sum;
        u.wb /= sum;
    }
    MTL::RenderPassDescriptor* rp = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* at = rp->colorAttachments()->object(0);
    at->setTexture(output);
    at->setLoadAction(MTL::LoadActionLoad);
    at->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, rp);
    enc->setLabel(NS::String::string("milkdrop", NS::UTF8StringEncoding));
    enc->setRenderPipelineState(pso_[trackAlpha ? 1 : 0]);
    enc->setBlendColor(0.0f, 0.0f, 0.0f, u.wa + u.wb);
    enc->setFragmentBytes(&u, sizeof(u), 0);
    enc->setFragmentTexture(a ? a : b, 0);
    enc->setFragmentTexture(b ? b : a, 1);
    enc->setFragmentSamplerState(linear_, 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    enc->endEncoding();
}

void MilkMix::encodeValue(MTL::CommandBuffer* cmd, MTL::Texture* intensity, MTL::Texture* src, float w) {
    if (!intensity || !src || !(w > 0.0f)) return;
    const MTL::PixelFormat fmt = intensity->pixelFormat();
    const int k = fmt == MTL::PixelFormatR8Unorm ? 0 : fmt == MTL::PixelFormatR16Float ? 1 : -1;
    if (k < 0) return;
    w = std::min(w, 1.0f);
    MTL::RenderPassDescriptor* rp = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* at = rp->colorAttachments()->object(0);
    at->setTexture(intensity);
    at->setLoadAction(MTL::LoadActionLoad);
    at->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, rp);
    enc->setLabel(NS::String::string("milkdrop melt into reforce", NS::UTF8StringEncoding));
    enc->setRenderPipelineState(valuePso_[k]);
    enc->setFragmentBytes(&w, sizeof(w), 0);
    enc->setFragmentTexture(src, 0);
    enc->setFragmentSamplerState(linear_, 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    enc->endEncoding();
}

}  // namespace reforce::render
