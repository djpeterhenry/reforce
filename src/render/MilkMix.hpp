#pragma once
// Puts the MilkDrop layer (app/MilkLayer) over the colorized frame: up to two preset pictures (the outgoing and the
// incoming one of a crossfade), each with its weight, scaled to the output with linear filtering. The weights add up
// to the layer's opacity; where it is below 1 the frame shows through. MilkDrop's pictures are opaque, so with the
// Syphon alpha tracked the layer raises the alpha by its opacity.

#include <cstdint>

namespace MTL { class Device; class Texture; class CommandBuffer; class RenderPipelineState; class SamplerState; }

namespace reforce::render {

class MilkMix {
public:
    explicit MilkMix(MTL::Device* device);
    ~MilkMix();
    MilkMix(const MilkMix&) = delete;
    MilkMix& operator=(const MilkMix&) = delete;

    // `output`: BGRA8. `a` / `b` may be null (weight ignored).
    void encode(MTL::CommandBuffer* cmd, MTL::Texture* output, MTL::Texture* a, float wa, MTL::Texture* b, float wb,
                bool trackAlpha);
    // Mixes `src`'s brightness (its brightest channel) into `intensity` (reforce's R8Unorm or R16Float trail buffer)
    // by `w`: the melt from MilkDrop back to reforce.
    void encodeValue(MTL::CommandBuffer* cmd, MTL::Texture* intensity, MTL::Texture* src, float w);

private:
    MTL::Device* device_;
    MTL::RenderPipelineState* pso_[2] = {nullptr, nullptr};  // [alpha written]
    MTL::RenderPipelineState* valuePso_[2] = {nullptr, nullptr};  // [R8Unorm, R16Float]
    MTL::SamplerState* linear_ = nullptr;
};

}  // namespace reforce::render
