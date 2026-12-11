#pragma once
// reforce extension (docs/terrain-design.md, Peter 2026-12-09): the low-poly landscape (Mesh="terrain") on the GPU.
// The world, its chunks and the flight are engine/Terrain; the chunks stream in on worker threads
// (engine/TerrainStream), whose upload hook makes each chunk's buffer there (vertices, then trees), so the render
// thread only binds them and releases dropped ones.
//
// encode(), after colorize, into the object's solid slot target (render/SolidPipeline's RGBA8 targets, its MSAA color
// and depth scratch; reversed depth: 1 near, 0 far, for precision out to the fog):
//   1. the chunks in view (frustum-culled boxes, near first): one draw each for the ground and the water (flat-shaded:
//      each vertex reads its triangle's three corners for the face normal; the water's corners bob in waves that
//      repeat every chunk, so chunks meet exactly), then the trees, instanced (a near model, a far one; between
//      700 and 1100 m each tree changes at its own distance);
//      positions are relative to the eye's chunk (exact floats), so neighboring chunks share edge vertices bit for bit;
//   2. the sky where nothing was drawn (depth still 0): a gradient with the sun, or (neon) a striped synthwave sun
//      and stars, or (Sky 0: the visuals are the sky) only the land's haze below the horizon, thinning out
//      over a few degrees above it; the land itself is opaque either way;
//   3. the slot target composited over the frame, premultiplied, by the object's fade.
// Shading by look: natural (a low warm sun, a sky and ground ambient, flat facets with a small per-face jitter),
// neon (dark facets under glowing edges in two ColorMap-tinted neon colors, brighter on the beat), palette (every class
// a color of the ColorMap). Distance fog to the sky's horizon color hides the chunks' edge; beats lift the sun and the
// water's glints (Glow), the trees bob (Bob).
//
// Up to two worlds stream at once (a terrain crossfading into another); retain() drops the others' streamers.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "engine/Terrain.hpp"
#include "engine/TerrainStream.hpp"
#include "render/SolidPipeline.hpp"

namespace MTL {
class Device; class Texture; class CommandBuffer; class RenderPipelineState; class DepthStencilState; class Buffer;
}

namespace reforce::render {

struct TerrainDraw {
    std::shared_ptr<const engine::terrain::World> world;
    engine::terrain::FlightFrame frame;
    engine::terrain::Look look = engine::terrain::Look::Natural;
    int slot = -1;
    bool ownSky = true;      // Sky 1; 0: the visuals show as the sky
    // Kin2 / Styl: the second look (its own sky, ownSky2) and the sweep to it (0 .. 1), a front from the horizon in.
    std::optional<engine::terrain::Look> look2;
    bool ownSky2 = true;
    float style = 0;
    float fog = 1;           // Fog: the fog's reach x this
    float glow = 1;          // Glow: the beat's light accents x this
    float tint = 0;          // Tint: natural colors pulled towards the ColorMap (0..1)
    float bob = 0.05f;       // Bob: the trees' bob on the beat
    float res = 1;           // Res: render scale (.5 .. 1)
    std::array<std::array<float, 3>, 8> palette{};  // the ColorMap at i / 7 (sRGB)
    float opacity = 1;
    bool opaque = false;     // ColorKey 0: raises the tracked alpha
};

class TerrainPipeline {
public:
    static constexpr double kDrawRadius = 2300.0;  // m; the fog is closed by then
    // m; trees nearer than kTreeBandNear use the near model, past kTreeBandFar the far one; in between each tree
    // switches at its own distance (no whole chunk changing at once).
    static constexpr double kFadeIn = 1.5;  // s; a chunk coming within the draw radius fades in from the sky
    static constexpr double kTreeBandNear = 700.0;
    static constexpr double kTreeBandFar = 1100.0;

    explicit TerrainPipeline(SolidPipeline& solids);
    ~TerrainPipeline();
    TerrainPipeline(const TerrainPipeline&) = delete;
    TerrainPipeline& operator=(const TerrainPipeline&) = delete;

    // The render thread, each step: streams the chunks around the camera (starting the world's streamer on first
    // use). Cheap; call for every live terrain before encode.
    void prepare(const TerrainDraw& d);
    // Draws over `output` (BGRA8, the render size). Nothing until the chunks in reach are all in once (the first
    // frames of a new world); afterwards whatever is in.
    void encode(MTL::CommandBuffer* cmd, MTL::Texture* output, const TerrainDraw& d, bool trackAlpha);
    // Keep only these worlds' streamers (null: none).
    void retain(const engine::terrain::World* a, const engine::terrain::World* b = nullptr);
    // Tests and offline: block until the chunks around the camera are in.
    bool waitReady(const TerrainDraw& d, double seconds = 30.0);

    struct Stats {
        int chunks = 0, culled = 0, trees = 0;
        std::uint64_t triangles = 0;
    };
    const Stats& stats() const { return stats_; }

private:
    struct Stream {
        const engine::terrain::World* world = nullptr;
        std::unique_ptr<engine::terrain::Streamer> streamer;
        bool started = false;    // the first full set has been in
        bool drawnOnce = false;  // a frame drawn (the chunks in reach then need no fade-in)
    };
    Stream* stream(const TerrainDraw& d, bool create);

    SolidPipeline& solids_;
    MTL::Device* device_;
    std::uint32_t width_, height_;
    int msaa_;
    MTL::RenderPipelineState* groundPso_ = nullptr;
    MTL::RenderPipelineState* treePso_ = nullptr;
    MTL::RenderPipelineState* skyPso_ = nullptr;
    MTL::RenderPipelineState* compositePso_ = nullptr;
    MTL::RenderPipelineState* compositeOpaquePso_ = nullptr;
    MTL::DepthStencilState* depth_ = nullptr;
    MTL::DepthStencilState* skyDepth_ = nullptr;
    MTL::Buffer* treeNear_ = nullptr;  // [conifer, leafy] x kTreeTris x 3 TreeVertex
    MTL::Buffer* treeFar_ = nullptr;
    std::array<Stream, 2> streams_;
    std::vector<const engine::terrain::Streamer::Chunk*> visible_;
    Stats stats_;
};

}  // namespace reforce::render
