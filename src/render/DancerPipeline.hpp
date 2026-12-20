#pragma once
// reforce extension (PLAN 5P, docs/dancers-design.md): the GPU pass for the dancers, in full color over the
// colorized frame.
//
// encode() runs inside the colorize step (app/Visualizer colorize), after the frame (and the color video layer and
// movie sprites) is in `output`:
//   1. light: `output` is downsampled into a small mipmapped light texture (256 px wide). The visuals light the
//      dancers: each surface samples it near its own screen position, pushed in the direction its normal faces, at a
//      blurry mip; a rim light comes from the frame around the silhouette; the floor reflects it.
//   2. stage: into a frame-size BGRA8 target (premultiplied alpha), 4x MSAA with memoryless color and depth:
//      the disco floor (with blob shadows and the dancers' reflection, drawn just before into its own half-size
//      target, opaque so overlapping parts never double up), then every body part as an instance of one "capsule" mesh
//      (engine/DancerRig.hpp BodyPart), then the outline pass (the same instances, front faces culled, pushed out
//      along the normal by a pixel width).
//   3. composite: the target alpha-over `output` (premultiplied: out = stage + output * (1 - a)).
// Nothing is encoded while no dancer is live and the floor is faded out. Every pipeline state and buffer is made in
// the constructor (no render-thread allocations); instance data goes into a ring of shared buffers.

#include <cstdint>
#include <array>
#include <functional>
#include <utility>
#include <vector>

#include "engine/DancerRig.hpp"
#include "engine/Dancers.hpp"
#include "engine/StageFx.hpp"
#include "engine/StageRig.hpp"
#include "engine/ToonFlats.hpp"

namespace MTL {
class Device; class Texture; class CommandBuffer; class RenderPipelineState; class DepthStencilState; class Buffer;
}

namespace reforce::render {

// The floor's special moments (engine/StageFx; docs/dancers-design.md "Mirror ball, low fog and CO2").
struct StageFxView {
    // The mirror ball (radius 0: none): its center, its axes (it turns), how bright each pin spot is.
    engine::dance::V3 ballCenter;
    float ballRadius = 0;
    engine::dance::V3 ballX{1, 0, 0}, ballY{0, 1, 0}, ballZ{0, 0, 1};
    float ballLight[2] = {0, 0};
    // Each pin spot's color, and how much it takes of the visuals' colors on its side instead (engine::stagefx::
    // SpotColors; reforce.Dancer.BallColor).
    engine::dance::Rgb ballColor[2] = {{1.0f, 0.96f, 0.9f}, {1.0f, 0.96f, 0.9f}};
    float ballVisuals[2] = {0.25f, 0.25f};
    // How strongly its beams show in the CO2 smoke (1 as designed; 0: not at all, as before 2026-12-01).
    float ballSmoke = 1.0f;
    // Low fog: how far it has rolled in and how thick it is (0: none), its running time (drift); the grid of fog the
    // dancers pushed away (engine::stagefx::kGridW x kGridH, empty: none) and its area.
    float fogCover = 0, fogDensity = 0, fogTime = 0;
    float gridX0 = 0, gridX1 = 0, gridZ0 = 0, gridZ1 = 0;
    std::vector<float> grid;
    // The CO2 smoke puffs (at most engine::stagefx::kMaxPuffs) and their clock (s).
    std::vector<engine::stagefx::Puff> puffs;
    float puffTime = 0;
    // Lasers, sparks and glow dots (the streak pass), and the spark fountains' and the flames' warm light (at most 16).
    std::vector<engine::stagefx::Streak> streaks;
    std::vector<engine::stagefx::SparkLight> lights;
    // Flame pyro (engine::stagefx::Pyro; at most 16 shots drawn): each a volume of fire, marched per pixel at half
    // size and laid over the stage after the fog and smoke.
    std::vector<engine::stagefx::Flame> flames;
    // Laser sheets (at most engine::stagefx::kMaxSheets): in the haze, cutting the dancers and the floor, lighting
    // slices of the CO2 smoke.
    std::vector<engine::stagefx::Sheet> sheets;
    // The lighting rig (engine/StageRig; Peter 2026-12-11, a prototype): its truss, LED strips, hoists and fixtures
    // (drawn as stage parts after the props; they cast no shadows of their own), and its beams (at most 12): in the
    // haze, the low fog and the CO2 smoke, lighting the dancers, the props and the floor, the dancers' and balloons'
    // shadows in them. rigHaze: how much the beams show in clear air (1 as designed).
    std::vector<engine::dance::BodyPart> rigParts;
    std::vector<engine::stagefx::RigBeam> rigBeams;
    float rigHaze = 1.0f;
    bool ball() const { return ballRadius > 0; }
    // The low fog's pass; and that or the CO2 smoke puffs.
    bool fogMarch() const { return fogDensity > 0.001f; }
    bool fog() const { return fogMarch() || !puffs.empty(); }
    bool any() const {
        return ball() || fog() || !streaks.empty() || !lights.empty() || !sheets.empty() || !flames.empty() ||
               !rigParts.empty() || !rigBeams.empty();
    }
};

}  // namespace reforce::render

namespace reforce::render {

struct DancerPipelineOptions {
    int msaa = 4;          // 4 | 1
    int maxParts = 8192;   // instances per frame (about 40-110 per dancer: 32 on stage with big hair, plus leavers;
                           // and the party's props: up to 4000 confetti, 64 balloons with knots)
};

// One frame of the stage (filled on the sim step, drawn at colorize).
struct DancerStage {
    engine::StageCamera cam;
    std::vector<engine::dance::BodyOut> bodies;
    int bodyCount = 0;     // bodies[0 .. bodyCount) are live this frame (the vector keeps its capacity)
    float floor = 0;       // floor visibility 0..1
    float shadows = 0;     // shadow strength 0..1 (fades with the dancers)
    double beat = 0;       // for the tile patterns
    // The floor's vibe (engine::FloorVibe, engine/FloorVibes.hpp), faded in over the one before (0 .. 1), each with
    // its variation seed 0..1.
    int vibe = 0, vibeFrom = 0;
    float vibeFade = 1.0f;
    float vibeSeed = 0.0f, vibeFromSeed = 0.0f;
    // How bright the lit tiles are (reforce.Dancer.FloorLights): 1 = full (the first floor), lower = subtler.
    float floorLights = 1.0f;
    float lighting = 0.75f;  // 0 studio light .. 1 lit only by the visuals
    float outline = 2.0f;    // outline width, pixels at 1080p (0 = none)
    float pulse = 0;         // 0..1 beat pulse for the floor
    // Reflections of the dancers in the floor (reforce.Dancer.Reflection): 0 = none, 1 = strong.
    float reflection = 0.35f;
    // The whole stage (dancers, floor) faded by this: hiding the dancers (Visualizer, dancehide).
    float opacity = 1.0f;
    // The VIP section's carpet (engine/Vip): inside x < vipX1, z > vipZ0, rolled out as vipShown goes 0 .. 1.
    float vipX1 = 0, vipZ0 = 0, vipShown = 0;
    float zoom = 1.0f;     // the crowd zoom (1 = the set dancer size; smaller: the camera pulled back), for the tags
    // More shadows on the floor (x, z, radius, strength), after the dancers' while there is room: the guests' hearts,
    // the party's balloons.
    std::vector<std::array<float, 4>> extraShadows;
    // Props on the stage drawn like body parts (engine/Party: confetti, balloons; the mirror ball), after the dancers.
    std::vector<engine::dance::BodyPart> props;
    StageFxView fx;
    // Snow on the dance floor (engine/Snow; docs/dancers-design.md "Snow on the dance floor"): the layer's heights
    // (engine::snow::kW x kH, stage units, row-major from the back; snowShow 0 or the wrong size: none) and its area
    // (x0, x1, z0, z1); the falling flakes and kicked-up snow (8 floats each, engine::snow::Snow::sprites); its clock
    // (the sparkle).
    std::vector<float> snowField;
    std::array<float, 4> snowArea{};
    float snowShow = 0;
    // Deep snow (engine/Snow::deep): how many times a dusting's depth (0: a dusting, painted on the floor); drawn as a
    // surface of its own that the dancers' feet sink into.
    float snowDeep = 0;
    float snowTime = 0;
    std::vector<float> snowSprites;
    // Flat toon dancers (engine/ToonFlats; Peter 2026-12-19, a prototype): the cards to draw (back to front; each its
    // clip's atlas, DancerPipeline::setFlatAtlas), and how much the visuals light them (0: flat as drawn).
    std::vector<engine::toonflat::Flat> flats;
    float flatLight = 0.3f;
    // The camera drone (engine/Drone; docs/dancers-design.md "Camera drone"): its parts (drawn in the stage camera's
    // view, not in its own), and its camera, shown as a picture in picture in the bottom right corner (feed 0: none).
    std::vector<engine::dance::BodyPart> drone;
    // Drawn over its view once the stage is in it, before it goes into the picture (Peter 2026-11-30: the guests'
    // soap hearts, which in the stage camera's view are laid over the frame after the stage; Visualizer::stepDrone).
    // `dist`: its view's distance from its eye (as DancerPipeline::distance), or null when not kept.
    std::function<void(MTL::CommandBuffer*, MTL::Texture* view, MTL::Texture* dist)> droneOverlay;
    // The picture goes over the frame later, by encodeDronePicture (Visualizer: after what is laid over the stage in
    // front of the dancers, the guests' hearts and the bubble machine's bubbles, so they never cover it).
    bool dronePictureLater = false;
    // The views swapped (Peter 2026-11-30): the drone's view, drawn at the frame's size, is the frame, and the stage
    // camera's finished frame (with all that encodeDronePicture's caller laid over it) goes in the picture.
    bool droneSwap = false;
    // The dancers' reflections in the floor in the drone's view too (Peter 2026-12-06: on; off: the floor there mirrors
    // only the wall).
    bool droneReflections = true;
    struct DroneCam {
        float feed = 0;  // 0..1: the picture coming in (static, torn lines) .. clear
        engine::dance::V3 eye{0, 1.5f, 2.0f}, forward{0, 0, -1}, up{0, 1, 0};
        float fovY = 54.0f;
        // The room round the stage the drone sees (only it): half its width, its top, its front (stage z).
        float roomHalfWidth = 4.0f, roomTop = 4.0f, roomFront = 7.0f;
        bool rec = true;  // the REC light (blinking)
        double time = 0;  // seconds (the static)
    } droneCam;
};

// Where stage point `p` is in the drone's view (`aspect` its width over height, as its targets): u, v 0..1 from the
// top left, and how many view heights one stage unit spans there. False behind its lens.
bool projectDroneView(const DancerStage::DroneCam& c, double aspect, engine::dance::V3 p, double& u, double& v,
                      double& heightsPerUnit);

class DancerPipeline {
public:
    DancerPipeline(MTL::Device* device, uint32_t width, uint32_t height, const DancerPipelineOptions& opts = {});
    ~DancerPipeline();
    DancerPipeline(const DancerPipeline&) = delete;
    DancerPipeline& operator=(const DancerPipeline&) = delete;

    int msaa() const { return msaa_; }
    // Keep each pixel's distance from the eye (R16F, stage units; 60 where nothing near was drawn: the floor, the
    // lights, the empty stage) after the next encodes, not just with the fog: the stage's bubbles are hidden behind
    // what is nearer (render::BubbleOcclusion; Peter 2026-12-01).
    void setKeepDistance(bool keep) { keepDistance_ = keep; }
    // The stage camera's from the last encode (the render size), or null when it was not kept or nothing was drawn.
    MTL::Texture* distance() const { return lastDistance_ ? dist_ : nullptr; }
    // Draws the stage over `output` (BGRA8, the render size). Returns false when there was nothing to draw.
    // Color only; with `trackAlpha` (reforce.Syphon.Alpha) the output's alpha also gains how much must stay
    // opaque: the bodies fully, the floor (and its shadows) by its coverage (ScenePipeline::encodeSyphonAlpha).
    bool encode(MTL::CommandBuffer* cmd, MTL::Texture* output, const DancerStage& stage, bool trackAlpha = false);
    // Flat toon dancers' atlases (engine/ToonFlats): slot = the card's clip. RGBA8 straight alpha, rows top to bottom
    // (render::ImageRgba8); premultiplied and mipmapped here. Null pixels or a zero size empties the slot.
    void setFlatAtlas(int slot, int width, int height, const std::uint8_t* rgba);
    void clearFlatAtlases();
    int flatAtlases() const { return int(flatAtlas_.size()); }
    // Cards drawn by the last encode (tests).
    int lastFlats() const { return lastFlats_; }
    // Parts drawn by the last encode (tests, perf).
    int lastParts() const { return lastParts_; }
    // The camera drone's view (its own size, BGRA8): drawn by the last encode (tests: its picture alone).
    bool lastDroneView() const { return lastDroneView_; }
    MTL::Texture* droneView() const { return droneTarget_; }
    // The picture in picture over `output` (DancerStage::dronePictureLater): only when the last encode drew its view.
    // Swapped (DancerStage::droneSwap): `output` (the stage camera's finished frame) goes in the picture and the
    // drone's full-size view becomes the frame.
    void encodeDronePicture(MTL::CommandBuffer* cmd, MTL::Texture* output, const DancerStage& stage, bool trackAlpha);
    // Whether the last encode drew the drone's view at the frame's size (swapped), and that view.
    bool lastDroneSwap() const { return lastDroneSwap_; }
    MTL::Texture* droneFullView() const { return droneFull_[0]; }
    // Where the picture in picture goes in the frame (pixels: x0, y0, x1, y1).
    std::array<float, 4> pipRect() const;

private:
    void encodeDroneComposite(MTL::CommandBuffer* cmd, MTL::Texture* output, const DancerStage& stage, bool trackAlpha,
                              MTL::Texture* picture = nullptr, bool marks = false);

    MTL::Device* device_;
    uint32_t width_, height_;
    int msaa_ = 4;
    int maxParts_;
    uint32_t meshIndices_ = 0;
    MTL::Buffer* mesh_ = nullptr;     // unique capsule vertices
    MTL::Buffer* meshIdx_ = nullptr;  // 16-bit triangle indices
    // The tube mesh (a capsule with rings along its band): long hair that bends.
    uint32_t tubeIndices_ = 0;
    MTL::Buffer* tube_ = nullptr;
    MTL::Buffer* tubeIdx_ = nullptr;
    std::vector<MTL::Buffer*> ring_;
    std::size_t ringNext_ = 0;
    MTL::Texture* target_ = nullptr;
    MTL::Texture* msaaColor_ = nullptr;
    MTL::Texture* opaque_ = nullptr;      // R8: how much of the Syphon alpha stays opaque (resolved)
    MTL::Texture* msaaOpaque_ = nullptr;
    MTL::Texture* depth_ = nullptr;
    MTL::Texture* light_ = nullptr;
    MTL::Texture* reflect_ = nullptr;       // the dancers mirrored under the floor (half size, premultiplied)
    MTL::Texture* reflectDepth_ = nullptr;
    MTL::Texture* droneReflect_ = nullptr;       // the same for the drone's view (half its size; DancerStage::droneReflections)
    MTL::Texture* droneReflectDepth_ = nullptr;
    // The mirror ball and the fog: each pixel's distance from the eye (the stage pass's third target), the floor's
    // tile light from above, a tiling noise volume, and a ring of buffers for the stir grid.
    MTL::Texture* dist_ = nullptr;
    MTL::Texture* msaaDist_ = nullptr;
    MTL::Texture* floorLight_ = nullptr;
    MTL::Texture* noise_ = nullptr;
    std::vector<MTL::Buffer*> gridRing_;
    // The CO2 smoke puffs: their instances (the stage camera's, then the drone's; per frame), drawn
    // at half size into smoke_ (premultiplied) and laid over the stage; the sort's scratch.
    std::vector<MTL::Buffer*> puffRing_;
    MTL::Texture* smoke_ = nullptr;
    MTL::Texture* smokeDepth_ = nullptr;
    // What the smoke sees behind it: the stage at half size, mipmapped (blurred by thickness; the stage camera's view
    // or the swapped drone's, and the drone's small view).
    MTL::Texture* stageHalf_[2] = {nullptr, nullptr};
    MTL::RenderPipelineState* stageHalfPso_ = nullptr;  // (R16F: its distance from the eye times its alpha, summed the same way)
    std::vector<std::pair<float, int>> puffOrder_;
    MTL::RenderPipelineState* puffPso_ = nullptr;
    MTL::RenderPipelineState* smokePso_ = nullptr;
    // The CO2 smoke's density on a coarse grid in the room (the mirror ball's beams through it), per frame.
    std::vector<MTL::Buffer*> smokeVolRing_;
    // The laser sheets' shadows (engine::stagefx::sheetShadow: per sheet kSheetShadowBins distances), per frame.
    std::vector<MTL::Buffer*> sheetShadowRing_;
    MTL::RenderPipelineState* beamSmokePso_ = nullptr;  // the ball's beams again after the smoke, lit by it
    // The lighting rig's beams: their shadow maps (engine::stagefx::rigShadow, per beam kRigShadowRes^2 distances),
    // per frame; drawn per pixel after the fog and smoke.
    std::vector<MTL::Buffer*> rigShadowRing_;
    MTL::RenderPipelineState* rigPso_ = nullptr;
    // Flame pyro: marched at half size into pyro_ (premultiplied fire, HDR) and pyroDepth_ (its distance from the eye
    // times its brightness, and its brightness, summed), then laid over the stage after the fog and smoke.
    MTL::Texture* pyro_ = nullptr;
    MTL::Texture* pyroDepth_ = nullptr;
    MTL::RenderPipelineState* pyroPso_ = nullptr;
    MTL::RenderPipelineState* pyroOverPso_ = nullptr;
    std::vector<std::pair<float, int>> flameOrder_;
    std::vector<MTL::Buffer*> streakRing_;  // lasers, sparks, dots (engine::stagefx::Streak), per frame
    // Snow (engine/Snow): the layer's heights (R16F, per frame) and the flakes' sprites (per frame).
    std::vector<MTL::Texture*> snowRing_;
    std::vector<MTL::Buffer*> flakeRing_;
    std::vector<std::uint16_t> snowHalf_;
    MTL::RenderPipelineState* flakePso_ = nullptr;
    MTL::RenderPipelineState* flatPso_ = nullptr;
    MTL::RenderPipelineState* flatReflectPso_ = nullptr;
    std::vector<MTL::Texture*> flatAtlas_;
    int lastFlats_ = 0;
    int spotFacets_ = 0, lookFacets_ = 0;
    MTL::RenderPipelineState* wallPso_ = nullptr;
    MTL::RenderPipelineState* beamPso_ = nullptr;
    MTL::RenderPipelineState* glintPso_ = nullptr;
    MTL::RenderPipelineState* streakPso_ = nullptr;
    MTL::RenderPipelineState* streakPostPso_ = nullptr;  // after the fog (1 sample, hidden by the distance target)
    MTL::RenderPipelineState* sheetPso_ = nullptr;       // the laser sheets, per pixel after the fog and smoke
    MTL::RenderPipelineState* floorLightPso_ = nullptr;
    MTL::RenderPipelineState* fogPso_ = nullptr;
    MTL::DepthStencilState* depthTest_ = nullptr;
    MTL::RenderPipelineState* lightPso_ = nullptr;
    MTL::RenderPipelineState* floorPso_ = nullptr;
    MTL::RenderPipelineState* snowSurfPso_ = nullptr;  // deep snow's surface (snow_vs, snow_fs)
    MTL::RenderPipelineState* bodyPso_ = nullptr;
    MTL::RenderPipelineState* reflectPso_ = nullptr;
    MTL::RenderPipelineState* outlinePso_ = nullptr;
    MTL::RenderPipelineState* compositePso_ = nullptr;
    MTL::RenderPipelineState* compositeAlphaPso_ = nullptr;
    MTL::DepthStencilState* depthWrite_ = nullptr;
    MTL::DepthStencilState* depthFloor_ = nullptr;
    int lastParts_ = 0;
    bool keepDistance_ = false, lastDistance_ = false;
    // The camera drone's view: its own targets (droneW_ x droneH_, 16:9), the room round the stage, the picture in
    // picture.
    uint32_t droneW_ = 0, droneH_ = 0;
    MTL::Texture* droneTarget_ = nullptr;
    MTL::Texture* droneMsaa_ = nullptr;
    MTL::Texture* droneOpaque_ = nullptr;
    MTL::Texture* droneMsaaOpaque_ = nullptr;
    MTL::Texture* droneDepth_ = nullptr;
    MTL::Texture* droneDist_ = nullptr;
    MTL::Texture* droneMsaaDist_ = nullptr;
    // Swapped views: the drone's view at the frame's size (color, MSAA color, opaque, MSAA opaque, depth, distance,
    // MSAA distance), and a copy of the finished frame (mipmapped) for the picture.
    MTL::Texture* droneFull_[7] = {};
    MTL::Texture* frameCopy_ = nullptr;
    bool lastDroneSwap_ = false;
    MTL::RenderPipelineState* roomPso_ = nullptr;
    MTL::RenderPipelineState* pipPso_ = nullptr;
    MTL::RenderPipelineState* pipAlphaPso_ = nullptr;
    bool lastDroneView_ = false;
};

}  // namespace reforce::render
