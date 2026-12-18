#pragma once
// The GPU side of a MilkDrop preset (docs/milkdrop-design.md, route B; the CPU side is milk/Preset).
//
// MilkDrop keeps a full-color feedback image. Per frame (encode()):
//   1. motion vectors (FrameOut::preWarp) are drawn into the previous image;
//   2. warp: the mesh (FrameOut::warpPos/warpUV) is drawn into the other image. Without a warp shader each vertex
//      samples the previous image at its (u, v), times decay; wrap repeats the image at the edges, otherwise its edge
//      pixels are stretched. With one (MilkShaders), the preset's shader decides each pixel from uv, uv_orig, rad, ang;
//   3. the blur levels the shaders read (blur1 = 1/4 size, blur2 = 1/8, blur3 = 1/16; a long horizontal then a
//      short vertical pass each, stored scaled to blurN_min..max), made after the warp from the PREVIOUS image
//      (MilkDrop's order: the warp shader reads levels a frame older than sampler_main) when a shader asks;
//   4. the draws (FrameOut::draws: shapes, waves, darken center, borders) go over it, alpha-blended or additive;
//      textured shapes sample the previous image;
//   5. composite into `output` (any size, linear scaling). Without a composite shader: the video echo (a zoomed,
//      possibly flipped second copy mixed in by echo_alpha), gamma, the fShader tint, then brighten / darken /
//      solarize / invert. With one: the preset's shader over MilkDrop's 32x24 composite grid (hue_shader corners,
//      rad and ang with the seams MilkDrop puts at the center).
// The images are BGRA8 by default, as MilkDrop's: with 8 bits a slow decay stalls at a floor (the GPU rounds to
// nearest, so 0.98 x 24/255 is 24/255 again: a gray haze). `highPrecision` (RGBA16Unorm, reforce's default) fades
// trails to black, with less banding (docs/milkdrop-design.md). Still clamped to 0..1 like MilkDrop's: a float image
// would let additive draws pile up past white, frame after frame.
//
// No render-thread allocations: the images, blur levels, noise textures, the composite grid and three vertex rings
// are made in the constructor; MilkShaders (translation, Metal compiles, image files) is made off the render thread.
// At most two frames may be in flight (the ring has three slots); a frame's draws beyond the ring's capacity are
// dropped.

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "milk/MilkShader.hpp"
#include "milk/Preset.hpp"

namespace MTL {
class Device; class Texture; class CommandBuffer; class RenderPipelineState; class SamplerState; class Buffer;
class Function; class RenderCommandEncoder;
}

namespace reforce::render {

class MilkPipeline;

// A preset's warp and composite shaders, compiled for one MilkPipeline. Slow to make (Metal compiles, image files):
// make it off the render thread with MilkPipeline::makeShaders(), then pass it to encode().
class MilkShaders {
public:
    ~MilkShaders();
    MilkShaders(const MilkShaders&) = delete;
    MilkShaders& operator=(const MilkShaders&) = delete;

    bool hasWarp() const { return warp_.pso != nullptr; }
    bool hasComp() const { return comp_.pso != nullptr; }
    int blurLevel() const { return blurLevel_; }
    // Why a stage stayed fixed-function, and textures that were not found (empty when all is well).
    const std::string& problems() const { return problems_; }

private:
    friend class MilkPipeline;
    MilkShaders() = default;

    // Where a uniform's value comes from (resolved once, by name).
    struct Slot {
        enum Kind : std::uint8_t { RandFrame, RandPreset, C, Q, Rot, Const } kind = Const;
        std::uint8_t index = 0;
        std::uint32_t offset = 0, size = 0;
        std::array<float, 4> value{};  // Const (texsize_*)
    };
    struct Stage {
        MTL::RenderPipelineState* pso = nullptr;
        std::vector<milk::ShaderTexture> textures;
        std::vector<MTL::Texture*> own;  // per texture: an image file (File, Random), else null
        std::vector<Slot> slots;
        std::uint32_t uniformBytes = 0;
    };
    Stage warp_, comp_;
    int blurLevel_ = 0;
    std::array<float, 4> randPreset_{};
    std::array<std::array<float, 3>, 20> rotCenter_{}, rotSpeed_{}, rotShift_{};
    std::string problems_;
};

class MilkPipeline {
public:
    MilkPipeline(MTL::Device* device, std::uint32_t width, std::uint32_t height, bool highPrecision = false,
                 std::uint64_t seed = 1);
    ~MilkPipeline();
    MilkPipeline(const MilkPipeline&) = delete;
    MilkPipeline& operator=(const MilkPipeline&) = delete;

    // Where MilkDrop, projectM and reforce differ (docs/milkdrop-design.md "Choices"); the defaults are reforce's.
    // Read at each encode().
    struct Options {
        // projectM: the fixed-function composite tints by the corner hues in full. MilkDrop (default): mixed in by
        // the preset's fShader, not at all when it is 0.
        bool fullHueShade = false;
        // projectM: the composite samples half a pixel off (a Direct3D 9 compensation GL does not need), which
        // softens the picture (a 1-pixel line becomes 2 pixels at half the brightness) and reads the wrapped edge.
        bool halfTexelComposite = false;
        // MilkDrop and projectM: blur min/max closer than 0.1 collapse to one value, so the blur levels read flat.
        // Default: pushed 0.1 apart around their middle.
        bool flatCloseBlur = false;
        // projectM: noisevol_hq is smoothed with slices indexed wrongly (a projectM bug), so it looks different.
        // MilkDrop (default): smoothed through the whole volume.
        bool projectMNoiseVolume = false;
        // projectM: the warp shader's bilinear main image (main, fw_main, fc_main) wraps or clamps by the per-frame
        // `wrap`, whatever the name says (fc_main wraps when wrap is on); pw_/pc_ keep theirs. MilkDrop (default):
        // by the name (fc_/pc_ clamp).
        bool projectMWarpWrap = false;
        // projectM: textured shapes always repeat the picture and the video echo clamps. MilkDrop (default): both
        // take the edge mode the warp left on texture stage 0 (the fixed warp's `wrap`, or the warp shader's first
        // sampler's).
        bool projectMEdges = false;
    };
    void setOptions(const Options& o);
    // Comparison runs only (milk/CompareRandom.hpp): rand_preset, rot_*, rand_frame and randNN picks come from
    // compare::draw(seed, ...) so a patched projectM can make the same ones. Set before makeShaders().
    void setCompareSeed(std::uint32_t seed) { compareSeed_ = seed; compare_ = true; }
    // Preset shaders compiled without fast math (docs/milkdrop-design.md "Choices"): NaN and infinity behave as in
    // MilkDrop and projectM (0/0, normalize(0), max(NaN, x)), at about 3x the GPU time. Read by makeShaders().
    void setExactMath(bool on) { exactMath_ = on; }  // render thread (a changed noise choice remakes that texture)
    const Options& options() const { return options_; }

    std::uint32_t width() const { return width_; }
    std::uint32_t height() const { return height_; }

    // Where image files for sampler_<name> and sampler_randNN are looked for: the preset's own folder first, then
    // the shared textures folder (either may be empty).
    struct TextureDirs {
        std::string presetDir, texturesDir;
    };
    // Compiles a preset's translated shaders (milk::translateShader) for this pipeline; null or !ok entries stay
    // fixed-function. Thread-safe, slow: call off the render thread. `seed` picks the random textures and rotations.
    std::unique_ptr<MilkShaders> makeShaders(const milk::TranslatedShader* warp, const milk::TranslatedShader* comp,
                                             const TextureDirs& dirs, std::uint64_t seed) const;

    // Clears the feedback images to black (a new preset starts from black unless it should take over the picture).
    void clear(MTL::CommandBuffer* cmd);
    // Copies `image` (any size, scaled) into the feedback image the next frame warps: the hand-off from another
    // visual (docs/milkdrop-design.md, "handoff transitions").
    // Mixes `image` into the feedback picture by `weight` (0..1; 1 = seed): a melt from another picture.
    void mixIn(MTL::CommandBuffer* cmd, MTL::Texture* image, float weight);
    void seed(MTL::CommandBuffer* cmd, MTL::Texture* image);
    // The tracked body (docs/body.md) for paintBody: the silhouette mask (R8, camera coordinates, fitted like the
    // backdrop by scale / offset after the mirror) drawn as reforce.Body.Burn mode 1 fill, 2 outline, 3 motion
    // (against prevMask), times amount; and the hand trail lines.
    struct BodyPaint {
        static constexpr int kMaxSegments = 4;
        MTL::Texture* mask = nullptr;
        MTL::Texture* prevMask = nullptr;
        float scale[2] = {1, 1}, offset[2] = {0, 0};
        bool mirror = false;
        int mode = 0;
        float amount = 0;
        float aspect = 0;  // the output's width / height (0: the canvas's)
        int segments = 0;
        // ax, ay, bx, by in output uv (y down), radius as a fraction of the output height, pen 0..1
        std::array<std::array<float, 6>, kMaxSegments> seg{};
    };
    // Paints `b` into the current feedback image, mixed towards `color` by its coverage. The app passes the body to
    // encode() instead, which paints it after the warp (so it lines up with the camera) and lets later frames carry it.
    void paintBody(MTL::CommandBuffer* cmd, const BodyPaint& b, const std::array<float, 3>& color);

    // One frame (see above). `output`: BGRA8 (any size), written whole. `shaders` may be null (fixed-function).
    // `body`: the tracked body painted into this frame's picture after the warp and draws, before the composite.
    void encode(MTL::CommandBuffer* cmd, const milk::FrameOut& frame, MTL::Texture* output,
                const MilkShaders* shaders = nullptr, const BodyPaint* body = nullptr,
                const std::array<float, 3>& bodyColor = {1, 1, 1});

    // The feedback image after the last encode() (before the composite).
    MTL::Texture* image() const { return feed_[cur_]; }
    // Blur level 1..3 as the shaders read it (scaled to blurN_min..max), for inspection.
    MTL::Texture* blurImage(int level) const { return blurTex_[std::clamp(level, 1, 3) * 2 - 1]; }

    struct Values;  // one frame's uniform values (MilkPipeline.cpp)

private:
    void paintBodyInto(MTL::CommandBuffer* cmd, MTL::Texture* target, const BodyPaint& b,
                       const std::array<float, 3>& color);
    void uploadNoise(int i);
    void clearBlurs(MTL::CommandBuffer* cmd);
    void blur(MTL::CommandBuffer* cmd, MTL::Texture* src, const Values& v, float edgeDarken, int level);
    // wrap: the frame's `wrap` (the warp stage), or -1 (the composite).
    void bindStage(MTL::RenderCommandEncoder* enc, const MilkShaders::Stage& st, const Values& v,
                   MTL::Texture* main, int wrap) const;

    MTL::Device* device_;
    std::uint32_t width_, height_;
    bool highPrecision_;
    MTL::Texture* feed_[2] = {nullptr, nullptr};
    int cur_ = 0;
    MTL::RenderPipelineState* warpPso_ = nullptr;
    MTL::RenderPipelineState* drawPso_[2][2] = {};  // [additive][textured]
    MTL::RenderPipelineState* compPso_ = nullptr;
    MTL::RenderPipelineState* mixInPso_ = nullptr;
    MTL::RenderPipelineState* bodyPso_ = nullptr;
    MTL::RenderPipelineState* copyPso_ = nullptr;
    MTL::RenderPipelineState* blurPso_[2] = {};     // horizontal, vertical
    MTL::Function* shaderVs_ = nullptr;             // vertex function for the preset's shaders
    MTL::Texture* blurTex_[6] = {};                 // per level: horizontal pass, then the level itself
    MTL::Texture* noise_[6] = {};                   // noise_lq, _lq_lite, _mq, _hq, noisevol_lq, _hq
    MTL::SamplerState* samplers_[4] = {};           // [point][clamp]: linear/nearest x repeat/clamp
    MTL::Texture* blank_ = nullptr;                 // 1x1 black: a texture file that is missing
    MTL::Buffer* compGrid_ = nullptr;               // the composite grid, a triangle list
    std::uint32_t compGridVerts_ = 0;
    MTL::Buffer* ring_[3] = {nullptr, nullptr, nullptr};
    int slot_ = 0;
    std::uint64_t rng_;
    Options options_;
    std::uint32_t noiseBase_ = 1;
    bool compare_ = false;
    bool exactMath_ = false;
    bool blursCleared_ = false;
    std::uint32_t compareSeed_ = 0;
    std::uint64_t frameCount_ = 0;
};

}  // namespace reforce::render
