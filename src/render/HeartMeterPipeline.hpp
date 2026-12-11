#pragma once
// The heart meter (engine/HeartMeter.hpp; docs/dancers-design.md "The heart meter"): a glowing ruby glass heart over the
// finished frame, lower right, filling from its point up with red liquid as the guests' hearts come in (a wavy
// surface, small bubbles rising), beating with the music, a flash and a ring when it fills, its glow gone silver while
// it cools down. One quad, the heart a distance field (Inigo Quilez's exact 2D heart), premultiplied "over".

namespace MTL { class Device; class Texture; class CommandBuffer; class RenderPipelineState; }

namespace reforce::render {

struct HeartMeterLook {
    float x = 0, y = 0;     // the heart's middle, px of the output
    float size = 90;        // its height, px
    float level = 0;        // 0..1 filled
    float opacity = 0;      // 0..1
    float time = 0;         // s (the liquid's wave, the bubbles)
    float beat = 0;         // 0..1: the heartbeat's swell now
    float flash = 0;        // 1 when it fills, down to 0 (the burst)
    float pop = 0;          // 1 when a heart comes in, down to 0
    float cooling = 0;      // 0..1: the cooldown left after the burst (silver; a silver line rises as it recharges)
};

class HeartMeterPipeline {
public:
    explicit HeartMeterPipeline(MTL::Device* device);  // throws on a shader / pipeline failure
    ~HeartMeterPipeline();
    HeartMeterPipeline(const HeartMeterPipeline&) = delete;
    HeartMeterPipeline& operator=(const HeartMeterPipeline&) = delete;
    // `trackAlpha`: the frame's alpha is the Syphon key: the heart's coverage goes into it too.
    void encode(MTL::CommandBuffer* cmd, MTL::Texture* output, const HeartMeterLook& look, bool trackAlpha);

private:
    MTL::RenderPipelineState* pso_ = nullptr;
    MTL::RenderPipelineState* alphaPso_ = nullptr;
};

}  // namespace reforce::render
