#pragma once
// Puts the MilkDrop layer (app/MilkLayer) over the colorized frame: up to two preset pictures (the outgoing and the
// incoming one of a crossfade), each with its weight, scaled to the output with linear filtering. The weights add up
// to the layer's opacity; where it is below 1 the frame shows through. With the Syphon alpha tracked (the camera
// backdrop's key too: docs/backdrop.md), a keyed picture adds no opacity of its own, so its black lets the camera and
// OBS through like G-Force's (the key goes by its color), and it covers what was opaque below by its weight; a solid
// picture raises the alpha by its weight.

#include <cstdint>

namespace MTL { class Device; class Texture; class CommandBuffer; class RenderPipelineState; class SamplerState; }

namespace reforce::render {

class MilkMix {
public:
    explicit MilkMix(MTL::Device* device);
    ~MilkMix();
    MilkMix(const MilkMix&) = delete;
    MilkMix& operator=(const MilkMix&) = delete;

    // `output`: BGRA8. `a` / `b` may be null (weight ignored). solidA / solidB: kept out of the key.
    void encode(MTL::CommandBuffer* cmd, MTL::Texture* output, MTL::Texture* a, float wa, MTL::Texture* b, float wb,
                bool trackAlpha, bool solidA = true, bool solidB = true);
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
