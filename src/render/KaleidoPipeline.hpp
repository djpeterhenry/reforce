#pragma once
// reforce extension (docs/kaleidoscope.md, Peter 2026-12-05): the visuals through a kaleidoscope (Mesh="kaleido"; the
// motion is engine/Kaleido). Laid over the colorized frame right after colorize, so the visuals, the color video layer
// and the color sprites are folded; everything drawn later (bubbles, the shatter pane, the dancers) is not.
//
// encode(), per step while one is live:
//   1. The frame is copied with mips (the copies are often smaller than the visuals: sampled at their scale, they
//      don't shimmer). Mirrored-repeat addressing: a copy reaching past the frame's edge sees the frame mirrored.
//   2. One full-screen pass: each pixel finds its piece and samples the copy where that piece looks.
//      - mirror, two mirrors: the angle round the middle folded into one wedge (pi / Segs) and mirrored, so 2 Segs
//        pieces; three mirrors: the nearest point of the triangle lattice, then folded into the equilateral triangle
//        (the toy's triangle tube, mirrored over the whole frame). Faint seams where the mirrors meet, flaring on a
//        drop.
//      - gem: the round brilliant's facets from above (Cut sectors): the pavilion's main facets (2 Cut mirrored
//        wedges) and its lower girdle facets near the rim (mirrored once more about their edge); over them the
//        crown's table, stars, kites and upper girdle facets, each shifting its view along its own tilt (Bend; more in
//        a drop's burst) with the colors split by how far they bend (Disp). The crown's edges catch the light (a fine
//        bright line), the pavilion's show as soft dark lines through the stone; each facet's brightness differs a
//        little (the stone's contrast), facets flash as the stone turns past three lights, a few glint on each beat
//        (on the 16ths in a build), the stone's color absorbs along a path that is longer in the outer facets.
//      With Size the effect is a disc (an eyepiece's black rim, or the stone's girdle with a soft shadow); the rest of
//      the frame is left as it is. The fade folds the picture in: each pixel's view moves from where it is to its
//      piece's.
// Resources at startup (no render-thread allocations): the frame copy (BGRA8 + mips).

#include <cstdint>

#include "engine/Kaleido.hpp"

namespace MTL {
class Device; class Texture; class CommandBuffer; class RenderPipelineState;
}

namespace reforce::render {

class KaleidoPipeline {
public:
    KaleidoPipeline(MTL::Device* device, uint32_t width, uint32_t height);
    ~KaleidoPipeline();
    KaleidoPipeline(const KaleidoPipeline&) = delete;
    KaleidoPipeline& operator=(const KaleidoPipeline&) = delete;

    // `output`: BGRA8, the render size, readable (the colorized frame). Nothing is encoded at opacity 0.
    // `trackAlpha`: the Syphon alpha is tracked (folded with the picture; look.opaque raises it inside the disc).
    void encode(MTL::CommandBuffer* cmd, MTL::Texture* output, const engine::kaleido::Frame& f,
                const engine::kaleido::Look& look, bool trackAlpha);

private:
    MTL::Device* device_;
    uint32_t width_, height_;
    MTL::Texture* copy_ = nullptr;
    MTL::RenderPipelineState* pso_[2] = {nullptr, nullptr};     // mirror [alpha written]
    MTL::RenderPipelineState* gemPso_[2] = {nullptr, nullptr};  // gem [alpha written]
};

}  // namespace reforce::render
