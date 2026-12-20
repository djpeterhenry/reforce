#pragma once
// The layered G-Force frame on the GPU pipeline: FlowField + WaveShape +
// ColorMap, each with its own independent transition (architecture §5a).
// Owned and driven by one thread (the render/sim thread; the main thread in
// the windowed app).
//
// step(t) runs one simulation tick (1/TargetFrameRate):
//   - FlowField: adopt a finished build (worker threads) and start its
//     transition; advance/finish the running transition
//   - WaveShape: evaluate the current config (and, while morphing, the
//     incoming one: both stay audio-reactive) -> morph -> line segments
//   - ColorMap: re-evaluate every CCal seconds; blend palettes while morphing
//   - encode flow (+ field blend) + lines into the intensity buffer
// colorize() maps the latest intensity through the palette (display rate).
//
// Interruptions (a switch while the layer is morphing) start from the current
// blend: FlowField bakes the blended field, ColorMap bakes the palette,
// WaveShape keeps the composite (both shapes at the frozen weight) as "from",
// at most two deep (a third change snaps the oldest morph to its target).

#include <array>
#include <map>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/ConfigCache.hpp"
#include "engine/AudioFlash.hpp"
#include "engine/SceneLibrary.hpp"
#include "engine/Blend.hpp"
#include "engine/Commands.hpp"
#include "engine/FileJobs.hpp"
#include "engine/FlowFieldBuilder.hpp"
#include "engine/LineGeometry.hpp"
#include "engine/MovieBeatSync.hpp"
#include "engine/Palette.hpp"
#include "engine/Particles.hpp"
#include "engine/Prefs.hpp"
#include "engine/Sprites.hpp"
#include "engine/Transition.hpp"
#include "render/ScenePipeline.hpp"
#include "render/ImageFiles.hpp"
#include "engine/Dancers.hpp"
#include "engine/Party.hpp"
#include "engine/Snow.hpp"
#include "engine/StageFx.hpp"
#include "engine/StageRig.hpp"
#include "engine/Winter.hpp"
#include "engine/ToonFlats.hpp"
#include "engine/Drone.hpp"
#include "engine/HeartMeter.hpp"
#include "engine/Vip.hpp"
#include "engine/BottleService.hpp"
#include "engine/Circus.hpp"
#include "engine/FloorVibes.hpp"
#include "engine/Organics.hpp"
#include "engine/Solids.hpp"
#include "engine/Knight.hpp"
#include "engine/PieceColors.hpp"
#include "engine/StickerColors.hpp"
#include "render/DancerPipeline.hpp"
#include "render/FieldPipeline.hpp"
#include "render/SolidPipeline.hpp"
#include "render/JigsawPipeline.hpp"
#include "render/ModelPipeline.hpp"
#include "render/RainPipeline.hpp"
#include "render/HanoiPipeline.hpp"
#include "render/BubblePipeline.hpp"
#include "render/ShatterPipeline.hpp"
#include "render/KaleidoPipeline.hpp"
#include "render/TerrainPipeline.hpp"
#include "render/FractalPipeline.hpp"
#include "app/ModelLoader.hpp"
#include "app/MilkLayer.hpp"
#include "render/VideoMips.hpp"
#include "scene/Evaluate.hpp"
#include "sync/BeatClock.hpp"
#include "sync/DeckFeed.hpp"
#include "sync/NowPlaying.hpp"
#include "sync/Lyrics.hpp"
#include "render/TextOverlay.hpp"
#include "render/HeartMeterPipeline.hpp"
#include "web/GuestBook.hpp"
#include "web/Guests.hpp"
#include "sync/DeckStarts.hpp"
#include "sync/DropDetector.hpp"
#include "sync/LiveDrops.hpp"
#include "sync/LiveMarks.hpp"
#include "sync/PhraseClock.hpp"
#include "video/BodyTracker.hpp"
#include "video/VideoSource.hpp"
#include "engine/Body.hpp"
#include "engine/Say.hpp"

namespace MTL { class Device; class Texture; class CommandBuffer; }
namespace reforce::audio { struct AudioFrame; }
namespace reforce::lights { class LightsOutput; }
namespace reforce::render { class LightsCapture; }

namespace reforce::app {

struct VisualizerOptions {
    uint32_t width = 1920, height = 1080;  // render size (supersample x the output size)
    int supersample = 1;                    // reforce.Supersample, for the Look panel's state
    std::uint64_t seed = 1;
    render::ScenePipelineOptions pipeline;
    engine::Settings prefs;
    int fieldThreads = 0;    // 0 = all cores
    int evalThreads = -1;    // WaveShape evaluation workers besides the render thread (-1 = auto, 0 = serial)
    bool syncBuilds = false; // deterministic: FlowField builds complete inside the switch call
                             // (and video sources deliver the exact frame for the sim time)
    // TEST HOOK (PLAN 5L.2, --solid-test): hard-coded 3D solids that live from the first step on, each holding a
    // slot of reforce.Object.MaxLive + 1. Solid scene files (startSolid) are the real way in (PLAN 5L.4).
    std::vector<render::SolidTestSpec> solidTests;
    // TEST HOOK (PLAN 5P, --dancer-test STYLE[,STYLE...]): built-in characters dancing from the first step on.
    std::vector<std::string> dancerTests;
    // TEST HOOK (--name-tags; Peter 2026-11-27, for trying dancer changes): a name tag over every dancer, generated
    // ones too (normally guests only).
    bool nameTagsAll = false;
    // TEST HOOK (--dancer-probe PATH; measurements, docs/dancers-design.md "Feet sliding"): every dancer's spot, body,
    // ankles and VIP phase each step, and the VIP area when it changes, as tab-separated rows (tools/dancer_probe).
    std::string dancerProbe;
    // Stream guests (web/Guests.hpp) may poll the guest service. Off for offline renders and --background instances.
    bool network = false;
    // A test guest service (--guests-url, e.g. a local `wrangler dev`): polled even by a --background instance, with
    // guests on and nothing remembered or saved (no guests-seen.txt, no past guests written). Key: --guests-key.
    std::string guestsTestUrl, guestsTestKey;
    // Room lights (docs/lights.md): the paired Nanoleaf (nanoleaf.json next to settings.json). Empty: no lights (offline
    // renders, and --background instances unless --lights).
    std::filesystem::path lightsConfig;
};

struct FrameTimings {
    double waveEvalMs = 0;   // WaveShape evaluation (+ morph)
    double geometryMs = 0;   // segment building
    double colorMs = 0;      // ColorMap + LUT
    double encodeMs = 0;     // Metal encoding
    std::size_t segments = 0;
    double totalCpuMs() const { return waveEvalMs + geometryMs + colorMs + encodeMs; }
};

struct TransitionSpec {
    double duration = 0;  // seconds; <= 0 = cut
    std::shared_ptr<const engine::TransitionFunction> fn;
};

// Particle / sprite lifetime (probe #19): fade-in and fade-out of `fade`
// seconds with `fn`, `defaultHold` seconds at full pen unless the config sets PDur.
struct FadeSpec {
    double fade = 6.0;
    double defaultHold = 25.0;
    bool forever = false;  // Dancers with Duration 0 (∞): stay until cleared or made way for (wins over PDur)
    std::shared_ptr<const engine::TransitionFunction> fn;
};

struct LayerStatus {
    std::string current, target, unionName;
    bool pending = false, transitioning = false, crossfaderHeld = false;
    double progress = 0, weight = 0;
    int depth = 0;
};

class Visualizer {
public:
    Visualizer(MTL::Device* device, const VisualizerOptions& opts);
    ~Visualizer();

    // ---- configs
    // Compiles a scene file/text for `type` (logs errors). nullptr if unreadable.
    // Files go through the prepared-config cache (ConfigCache): compiled on a
    // worker ahead of time when prefetched, else here.
    std::shared_ptr<const scene::CompiledConfig> compileFile(const std::filesystem::path& path, scene::SceneType type);
    // Queues a background compile (and, for a .png ColorMap, the palette decode;
    // for a Sprite image, its params). `front`: before the bulk warm-up.
    void prefetchConfig(const std::filesystem::path& path, scene::SceneType type, bool front = false);
    std::shared_ptr<const scene::CompiledConfig> compileText(const std::string& text, const std::string& label,
                                                             scene::SceneType type) const;

    // ---- switches. Without a current config (startup) or with duration <= 0: cut.
    void switchWaveShape(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t,
                         const TransitionSpec& spec);
    void switchColorMap(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t,
                        const TransitionSpec& spec);
    void switchColorMapPalette(const engine::Palette& palette, const std::string& label, double t,
                               const TransitionSpec& spec);
    // .txt or .png ColorMap.
    bool switchColorMapFile(const std::filesystem::path& path, const std::string& label, double t,
                            const TransitionSpec& spec);
    // Starts the field build (or takes the preloaded one) and, with `unionCfg`,
    // the Union mask build; the transition starts when both are ready
    // (G-Force's ConfigPrepTime idea). A newer switch replaces a pending one.
    void switchFlowField(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t,
                         const TransitionSpec& spec, std::shared_ptr<const scene::CompiledConfig> unionCfg = nullptr,
                         const std::string& unionLabel = {});
    // Builds a field ahead of its switch (slideshow preload). One slot.
    void preloadFlowField(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t);
    const std::string& preloadLabel() const { return preloadLabel_; }

    // ---- convenience loaders (cuts; used at startup and by tests)
    bool loadFlowField(const std::filesystem::path& path, double t = 0);
    bool loadWaveShape(const std::filesystem::path& path, double t = 0);
    bool loadColorMap(const std::filesystem::path& path, double t = 0);
    bool loadFlowFieldText(const std::string& text, const std::string& label, double t = 0);
    bool loadWaveShapeText(const std::string& text, const std::string& label, double t = 0);
    bool loadColorMapText(const std::string& text, const std::string& label, double t = 0);

    // Blocks until a pending FlowField switch is ready and starts it at `t`.
    void waitForField(double t = 0);
    bool fieldPending() const { return ffPending_.has_value(); }

    // ---- per-layer controls
    // Blend mode index (engine::blend::*); takes effect on the next transition.
    void setBlendMode(engine::Layer layer, int mode);
    int blendMode(engine::Layer layer) const;
    // Manual crossfader: holds the running transition at weight w; nullopt
    // releases it (the timer resumes from there). Returns false when the layer
    // has no transition to hold.
    bool setCrossfader(engine::Layer layer, std::optional<double> w, double t);

    // ---- particles and sprites (M6). Several may be alive at once.
    void startParticle(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t,
                       const FadeSpec& fade);
    // Fades every live particle out over `fade` seconds (0 = remove now).
    void killParticles(double t, double fade = 0);
    // Image sprite; params from the sibling .txt or _default_sprite_params.txt.
    // The image is decoded on a worker thread (or taken from prefetchSprite);
    // the sprite starts at the first step after it is ready (at once with
    // syncBuilds). False when the params do not compile. A sprite that covers
    // the frame fades out the running ones that do ([VH 3.6]).
    // (Superseded by probe #44: a new EPen-only sprite fades out the running
    // EPen-only ones; with reforce.SpriteReplace = own only those of its kind.)
    bool startSprite(const std::filesystem::path& image, const std::string& label, double t, const FadeSpec& fade);
    // Starts decoding an image ahead of its startSprite (slideshow). One slot.
    void prefetchSprite(const std::filesystem::path& image);
    // Image sprites vs movie / live video sprites (control panel cards; reforce.SpriteReplace).
    enum class SpriteKind { All, Images, Movies };
    // Fades every live sprite (of `kind`) out over `fade` seconds (0 = remove
    // now) and drops the ones still being decoded.
    void killSprites(double t, double fade = 0, SpriteKind kind = SpriteKind::All);
    // Fades out the live sprites named in `names` (their labels, the file stems) over `fade`
    // seconds and drops the ones still being decoded. Returns how many.
    std::size_t fadeOutSprites(double t, double fade, const std::vector<std::string>& names);
    std::size_t spritesPending() const { return spritePending_.size(); }
    // Sprite Mix (PLAN 5K; reforce.Sprite.Mix / reforce.MovieSprite.Mix, 0..1): `movie` = movie and live
    // video sprites, else image sprites. Applies to every live sprite of that kind from the next step.
    void setSpriteMix(bool movie, double mix);
    double spriteMix(bool movie) const { return movie ? movieSpriteMix_ : spriteMix_; }
    // Luminance levels of a movie / live sprite (PLAN 5K): the movie's Black / White / Gamma (.reforce.txt, in its
    // spec) with the Gamma multiplied by reforce.MovieSprite.Gamma.
    render::VideoLevels videoLevels(const video::SourceSpec& spec) const;
    std::vector<std::string> particleNames() const { return particles_.names(); }

    // ---- 3D solids (PLAN 5L.4): reforce.Solid.package scene files. Up to reforce.Object.MaxLive (solids and organics together) at full strength:
    // a new one fades the oldest out under it (each holds one of MaxLive + 1 render targets; with none free the
    // oldest already fading goes at once). PBar sets the hold in bars. False when solids are unavailable or the Mesh
    // name is unknown.
    bool startSolid(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t,
                    const FadeSpec& fade);
    // Fades every live solid out over `fade` seconds (0 = remove now).
    void killSolids(double t, double fade = 0);
    std::vector<std::string> solidNames() const;
    // ---- Organics (PLAN 5N): reforce.Organic.package scene files, drawn as line segments after the particles.
    // Up to reforce.Object.MaxLive (with the solids) at full strength (a new one fades the oldest out under it). PBar sets the hold in
    // bars. False for an unknown Kind.
    bool startOrganic(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t,
                      const FadeSpec& fade);
    // Fades every live organic out over `fade` seconds (trees with Wthr ungrow; 0 = remove now).
    void killOrganics(double t, double fade = 0);
    std::vector<std::string> organicNames() const;
    // ---- Objects (solids and organics as one layer, 2026-11-22): reforce.Object.MaxLive counts both.
    void killObjects(double t, double fade = 0);
    std::vector<std::string> objectNames() const;
    // Room for a slideshow start on `layer` (Object: fewer than MaxLive at full strength; true for the others): the
    // slideshow waits until the live one starts fading out, so long pieces (PBar) are never cut.
    bool spawnRoom(engine::Layer layer, double t) const;
    // The same for movie / live video sprites (reforce.MovieSprite.MaxLive; prerolling ones count).
    bool movieRoom(double t) const;
    // A solid, an organic or a movie / live video sprite at full strength (or a movie prerolling): the slideshow
    // starts none of the three meanwhile (reforce.Slideshow.OneFeature).
    bool featureActive(double t) const;
    // ---- Dancers (PLAN 5P): reforce.Dancer.package characters, drawn in full color over the colorized frame.
    // Up to reforce.Dancer.MaxLive at once (a new one sends the oldest off). False when dancers are unavailable.
    bool startDancer(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t,
                     const FadeSpec& fade);
    bool startDancerSpec(engine::DancerSpec spec, double t, double hold);
    // Sends every dancer off (a wave goodbye, then they shrink away over `fade` seconds; 0 = remove now).
    void killDancers(double t, double fade = 0);
    std::vector<std::string> dancerNames() const;
    std::vector<std::string> spriteNames(SpriteKind kind = SpriteKind::All) const;

    // ---- video (Phase 5F; architecture §5c)
    // Movie sprites go through startSprite/prefetchSprite (video files in the
    // Sprite package or an explicit path): same params, flags, fades. A live
    // (camera / Syphon) or explicit-source sprite: params from `paramsFor`
    // (spriteParamsFor: its sibling .txt or the package defaults) and a hold
    // of fade.defaultHold seconds (live: until stopped).
    bool startVideoSprite(const video::SourceSpec& spec, const std::string& label, double t, const FadeSpec& fade,
                          const std::filesystem::path& paramsFor);
    // Fades every movie/live sprite out over `fade` seconds.
    void stopVideoSprites(double t, double fade);
    // Control panel "Loop until stopped": every movie sprite running or about to
    // start loops and stays (no ageing out, not replaced by new background
    // sprites) until a stop or kill. Session only. Returns how many.
    int holdVideoSprites();
    // The objects' parameter (PARAM in every object's expressions, 0..1; Peter 2026-12-10): set at once, or swept to
    // the other end over `seconds` (< 0: kObjectParamSweep), smootherstep. Not saved: 0 on each launch.
    void setObjectParam(double t, double value);
    void sweepObjectParam(double t, double seconds = -1);
    double objectParam() const { return objParam_; }
    double objectParamTarget() const { return objParamTo_; }
    static constexpr double kObjectParamSweep = 8.0;
    bool videoSpritesHeld() const;
    // Color video layer: opens `spec` (preroll on its own thread) and
    // crossfades to it over params().crossfade once its first frame is in.
    void playVideoLayer(const video::SourceSpec& spec, double t);
    // Fades the color layer out over params().crossfade (0: at once).
    void stopVideoLayer(double t);
    // One `videoset` key (engine::applyVideoSetting); "" or an error.
    std::string setVideoParam(const std::string& key, const std::string& value);
    // Rhythm (PLAN 5O): phrase clock and kick zoom keys of engine::CommandType::BeatSet (the quantize keys are the
    // Director's). "" or an error.
    std::string setBeatParam(const std::string& key, const std::string& value);
    // Whether a dancer scene file may be picked as the next dancer: named characters always; a generated one
    // ("Random STYLE") only in a style ticked in reforce.Dancer.RandomStyles.
    bool dancerFileAllowed(const std::filesystem::path& path);
    void rhythmState(engine::RhythmState& out) const;
    const sync::PhraseState& phraseState() const { return phrase_.state(); }
    // Deck starts (PLAN 5O.8): the live rkbx_link / MIDI feed (owned by the App; null offline and in tests). The first
    // feed also starts watching the lyrics folder (sync/Lyrics).
    void setDeckFeed(sync::DeckFeed* feed);
    // True once per drop (PLAN 5O.5): the Director cuts the layers when reforce.Drop.Switch is on.
    bool takeDrop() {
        const bool d = dropPending_;
        dropPending_ = false;
        return d;
    }
    const engine::VideoLayerParams& videoParams() const { return videoParams_; }
    // A source is on the color layer (shown or fading).
    bool videoLayerActive() const { return vlA_.src || vlB_.src; }
    bool videoToSyphon() const { return videoParams_.toSyphon; }
    void videoState(engine::VideoState& out, double t) const;
    // Applies loop / rate / offset / feedback settings to a spec.
    video::SourceSpec withVideoDefaults(video::SourceSpec spec) const;

    // ---- Look (engine/Look.hpp): live rendering-quality A/B (thin lines,
    // intensity format, flow rounding, AA; FlowPrecision from the next field build).
    // Applies a CommandType::Look; returns "" or ": note" for the engine log.
    std::string handleLook(const engine::Command& c);
    // MilkDrop presets (CommandType::MilkDrop; app/MilkLayer): the layer is made on the first command. Returns a note.
    std::string handleMilkDrop(const engine::Command& c, double t);
    void milkState(engine::MilkState& s, double t) const;
    // For the Director's MilkDrop stretches (Director::runMilk). milkPrepare makes the layer (it reads the presets
    // folder in the background); milkPasses is -1 until it has.
    void milkPrepare();
    int milkPasses() const { return milk_ ? milk_->passes() : -1; }
    bool milkOn() const { return milk_ && milk_->on(); }
    bool milkDirected() const { return milk_ && milk_->directed(); }
    void milkDirect(bool on, double t) {
        if (milk_) milk_->direct(on, t);
    }
    MilkLayer::Options milkOptions() const;  // from the settings (reforce.MilkDrop.*)
    void lookState(engine::LookState& out) const;

    LayerStatus status(engine::Layer layer, double t) const;
    bool busy(engine::Layer layer) const;  // pending or transitioning

    // Seeds the intensity buffer with value noise (static M3 demo).
    void seedNoise(MTL::CommandBuffer* cmd);

    // One simulation step at time t.
    void step(MTL::CommandBuffer* cmd, double t, const audio::AudioFrame* audio);
    // Steps the beat and phrase clocks for this step ahead of step() (which then skips them), so the Director's
    // slideshow sees the phrase clock of the same step as the Link beat, not the step before (Peter 2026-11-27).
    void stepClocks(double t, const audio::AudioFrame* audio);
    // Colorizes the latest simulation frame into `output` (display rate), with
    // the color video layer composited unless `withVideo` is false. `trackAlpha`: the output's alpha holds how
    // much must stay opaque in the Syphon alpha (encodeSyphonAlpha), else it is 1.
    // `backdrop`: the camera backdrop is mixed in after the visuals and before the dancers and text (encodeBackdrop);
    // the output is then opaque.
    // `visualsCopy` (same size, BGRA8): also gets a copy of the visuals alone (movie layer and sprites included),
    // taken before the backdrop, dancers and text. `overlays` false: stop there (no backdrop, dancers or text).
    void colorize(MTL::CommandBuffer* cmd, MTL::Texture* output, double t, bool withVideo = true,
                  bool trackAlpha = false, bool backdrop = false, MTL::Texture* visualsCopy = nullptr,
                  bool overlays = true);
    // The window shows the visuals only (reforce.Window.VisualsOnly): no backdrop, dancers or text there, so screen
    // mirroring for room lights (Nanoleaf) follows the visuals; Syphon still gets everything.
    bool windowVisualsOnly() const { return windowVisualsOnly_; }
    // Room lights (reforce.Lights.Enabled, docs/lights.md): the Nanoleaf panels follow the visuals.
    bool lightsOn() const { return lights_.enabled; }
    // Puts the panels back and stops their thread (App::onShutdown, after the GPU is idle).
    void shutdownLights();
    // The Syphon output with transparency (reforce.Syphon.Alpha, docs/syphon-alpha.md): `frame` colorized with
    // trackAlpha, into `output` (same size, BGRA8) with the color unchanged and the alpha keyed.
    bool syphonAlpha() const { return syphonAlpha_; }
    // Sync test flash (videoset beatflash, this session only, never saved; docs/usage.md "Sync test flash"): the
    // whole frame, window and Syphon, opaque white for the first quarter of each beat and black otherwise (dark gray
    // while the beat clock is not locked), with the Beat offset applied, for measuring A/V sync in an OBS recording.
    // `beatflash audio` (Peter 2026-12-01): white on each kick heard in the audio input instead (engine/AudioFlash),
    // for measuring how late the audio-reactive visuals are on the stream.
    bool beatFlashOn() const { return beatFlash_; }
    bool audioFlashOn() const { return beatFlash_ && audioFlash_; }
    float beatFlashLevel() const;  // 0..1 gray for this frame
    void encodeSyphonAlpha(MTL::CommandBuffer* cmd, MTL::Texture* frame, MTL::Texture* output);
    // Camera backdrop (docs/backdrop.md): `spec` under everything (nullopt = off; fades in / out over 0.4 s).
    void setBackdrop(const std::optional<video::SourceSpec>& spec);
    // On (a source set, or one still fading out): colorize with `backdrop` (mixed in before the dancers), and the
    // Syphon output is the opaque result.
    bool backdropActive() const { return bdWanted_.has_value() || bdSrc_ != nullptr; }
    // In place on `frame` (visuals colorized with trackAlpha, no dancers yet): the backdrop where the Syphon alpha
    // would be transparent.
    void encodeBackdrop(MTL::CommandBuffer* cmd, MTL::Texture* frame);

    const FrameTimings& lastTimings() const { return timings_; }
    const std::string& flowFieldName() const { return ffName_; }
    const std::string& waveShapeName() const { return wsName_; }
    const std::string& colorMapName() const { return cmName_; }
    double lastFieldBuildSeconds() const { return lastFieldBuild_; }
    const engine::Palette& palette() const { return palette_; }

private:
    struct WaveNode;
    // A FlowField on the GPU: built and uploaded on a worker (Phase 5D: the
    // render thread never touches the CPU grid).
    struct GpuField {
        render::TextureHandle texture;
        double buildSeconds = 0;
        bool polar = false;
        bool float32 = false;  // built with reforce.FlowPrecision = float32
    };
    struct FieldBuild {
        std::future<GpuField> future;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::shared_ptr<const GpuField> ready;
        std::string label;
    };
    struct PendingField {
        FieldBuild field;
        std::future<render::TextureHandle> mask;
        std::shared_ptr<std::atomic<bool>> maskCancel;
        bool hasMask = false;
        std::string unionLabel;
        TransitionSpec spec;
    };
    struct FieldTransition {
        std::shared_ptr<const GpuField> to;
        render::TextureHandle mask;
        engine::TransitionClock clock;
        int mode = 0;
        std::string toName, unionName;
    };

    scene::Environment environment(double t) const;
    engine::FlowFieldBuildOptions buildOptions() const;
    FieldBuild startFieldBuild(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t);
    // Cancels a build without waiting for it (Phase 5D): its future is parked
    // in retired*_ and dropped once ready (a std::async future's destructor
    // would block the render thread until the worker notices the cancel).
    void cancelBuild(FieldBuild& b);
    void cancelPending();
    void reapRetired();
    std::vector<std::future<GpuField>> retiredFields_;
    std::vector<std::future<render::TextureHandle>> retiredMasks_;
    bool pendingReady(bool block);
    void beginFieldTransition(double t);
    void switchColorMapSource(std::unique_ptr<engine::ColorMapSource> src, const std::string& label, double t,
                              const TransitionSpec& spec);
    void stepFlowField(double t);
    void stepWaveShape(double t, const audio::AudioFrame* audio);
    void stepColorMap(double t);
    void stepParticles(double t, const audio::AudioFrame* audio);
    void stepSprites(double t, const audio::AudioFrame* audio);

    VisualizerOptions opts_;
    std::unique_ptr<render::ScenePipeline> pipeline_;
    // 3D solids (PLAN 5L): the solid pass; its targets are sprite textures of pipeline_ (declared after it, so
    // destroyed first). Null when it could not be created.
    std::unique_ptr<render::SolidPipeline> solids_;
    // 3D models (PLAN 5R, docs/model-design.md): the model pass (shares solids_' slots; declared after it, so
    // destroyed first) and the worker that loads models (declared after the pass it uploads with).
    std::unique_ptr<render::ModelPipeline> models_;
    std::unique_ptr<ModelLoader> modelLoader_;
    // Rain on glass (Mesh="rain", docs/3d-design.md "Rain on glass"): stepped with the solids, laid over the
    // colorized frame after the glass (encodeComposite). One rain at a time (a newer one replaces an older).
    std::unique_ptr<render::RainPipeline> rain_;
    struct RainDraw {
        std::shared_ptr<const engine::rain::Sim> sim;
        render::RainLook look;
    };
    std::vector<RainDraw> rainDraws_;
    // The glass Tower of Hanoi (Mesh="hanoi", docs/3d-design.md "Tower of Hanoi"): laid over the colorized frame after
    // the glass puzzle, before the rain.
    std::unique_ptr<render::HanoiPipeline> hanoi_;
    std::vector<render::HanoiDraw> hanoiDraws_;
    // Soap bubbles (Mesh="bubbles", docs/3d-design.md "Bubbles"; not the dancers' speech bubbles_): stepped with the
    // solids, laid over the colorized frame after the rain (encodeComposite). The pass keeps no state between frames,
    // so several may run at once.
    std::unique_ptr<render::BubblePipeline> soap_;
    struct BubbleDraw {
        std::shared_ptr<const engine::bubbles::Sim> sim;
        render::BubbleLook look;
        engine::bubbles::Sim* stageSim = nullptr;  // the same sim, for stepSoapOnStage
    };
    std::vector<BubbleDraw> soapDraws_;
    // Per soapDraws_ entry (kept between steps for their capacity): which bubbles are flat (laid over the frame) and
    // which on stage (drawn after the dancers, render::BubbleOcclusion), and the stage ones' look (faded with it).
    struct SoapStage {
        std::vector<std::uint8_t> flat, onStage;
        std::vector<std::array<float, 2>> at;
        bool anyFlat = true, anyStage = false;
        render::BubbleLook look;
    };
    std::vector<SoapStage> soapStage_;
    // Bubble::tag of a bubble that stays flat (not on stage); 0: not yet placed; else its stage depth.
    static constexpr double kFlatTag = -1000.0;
    void stepSoapOnStage();
    // Guest hearts (Peter 2026-11-28: viewers' hearts as bubble hearts): a guest's "heart" request (docs/guests.md) or
    // beatset danceheart floats a soap-bubble heart up from over their dancer's name tag (from the lower right corner
    // when they aren't on stage). Their own bubble sim, on whatever the Objects show, stepped after the solids and
    // laid over the frame with them; they pop on beat lines after engine::bubbles::kHeartBeats (their settings, controls
    // and reactions: engine::bubbles::guestHearts()). Created on the first heart.
    static constexpr double kHeartToward = 0.2;  // stage units a second a heart comes towards the camera
    static constexpr float kHeartFront = 2.2f;    // ... up to this stage depth (the floor's front is kFloorZMax, .3)
    std::shared_ptr<engine::bubbles::Sim> guestHearts_;
    // A heart sent is kHeartsPerSend of them (Peter 2026-12-03: "3 heart bubbles"), kHeartGap s apart.
    static constexpr int kHeartsPerSend = 3;
    static constexpr double kHeartGap = 0.3;
    struct HeartDue {
        const engine::DancerRun* run = nullptr;  // over this dancer (nullptr: from the corner; checked still on stage)
        int nth = 0;                             // its place in the send (0 blows at once)
        double at = -1;                          // when it blows (-1: set on the next step, t + nth x kHeartGap)
        bool vip = false;                        // sent by a VIP (a gem: a diamond)
        bool gem = true;                         // a gem, else a soap heart (heartStyle_ when it was sent)
    };
    std::vector<HeartDue> heartQueue_;
    bool queueHearts(const engine::DancerRun* run, bool vip) {  // true: gems
        // random (Peter 2026-12-06): each send is all gems or all soap hearts, a coin toss (seeded by the sends' count).
        bool gem = heartStyle_ != "soap";
        if (heartStyle_ == "random") {
            std::uint64_t z = ++heartSends_ * 0x9E3779B97F4A7C15ull;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            gem = ((z ^ (z >> 31)) >> 63) != 0;
        }
        for (int i = 0; i < kHeartsPerSend; ++i) heartQueue_.push_back({run, i, -1, vip, gem});
        return gem;
    }
    std::uint64_t heartCount_ = 0;
    bool heartsShow_ = false;
    std::vector<std::array<float, 2>> heartsAt_;  // per bubble of guestHearts_: render::BubbleOcclusion::at
    render::BubbleLook heartsLook_;
    // Guest gems (Peter 2026-12-05: "Send a heart" sends a small ruby heart instead, a VIP's a diamond heart): the same
    // sends blown into a sim of their own of kind ruby (Kind is a sim's, so not the hearts' sim;
    // engine::bubbles::guestGems()), each a soap heart's size, placed and moved on stage like the hearts, fading out
    // after kHeartBeats. Which a send blows: reforce.Guests.HeartStyle (beatset heartstyle gem|soap|random; gem to start,
    // the soap hearts kept as the other choice; random: each send one or the other). Those in flight finish either way. Created on the first gem.
    static constexpr double kGemScale = 1.3;  // a gem's radius over a soap heart's half (about the same size)
    std::shared_ptr<engine::bubbles::Sim> guestGems_;
    std::string heartStyle_ = "gem";  // gem | soap | random
    std::uint64_t heartSends_ = 0;    // sends so far (random's coin)
    bool gemsShow_ = false;
    std::vector<std::array<float, 2>> gemsAt_;  // per stone of guestGems_: render::BubbleOcclusion::at
    render::BubbleLook gemsLook_;
    // A guest's send is a VIP's: they asked for the VIP (the page, or beatset dancevip on their dancer).
    bool heartFromVip(const std::string& guestId, const engine::DancerRun* run) const;
    void stepGuestHearts(double t);
    // The heart meter (engine/HeartMeter.hpp; Peter 2026-12-09: "When enough guests do 'heart' in a short period of
    // time, it can trigger the disco ball or the drone"): every heart sent while someone dances fills it a step (one
    // sender at most kPerSender a window), it drains, and filled it brings the mirror ball, the drone or the rig
    // (heartmeter::rewardFor) for kRewardSeconds, then cools down. Saved: reforce.Guests.HeartMeter (beatset heartmeter
    // on|off, on to start), ...HeartMeterShow (heartmetershow fade|always), ...HeartMeterNeed (heartmeterneed 3..30),
    // ...HeartMeterReward (heartmeterreward: a list of ball,drone,rig; auto = ball,drone). Drawn lower right (above the drone's picture while it
    // shows) by render/HeartMeterPipeline.
    engine::heartmeter::Meter heartMeter_;
    bool heartMeterOn_ = true;
    engine::heartmeter::Display heartMeterShow_ = engine::heartmeter::Display::Fade;
    engine::heartmeter::Brings heartMeterBrings_;
    std::optional<engine::heartmeter::Reward> heartMeterLast_;  // what it brought last (the lit ones take turns)
    // The ball / the drone the meter brought: back up / away at this time (s; < 0: not the meter's). Turned on or off
    // by hand meanwhile, they are the DJ's again.
    double heartBallUntil_ = -1, heartDroneUntil_ = -1;
    // The lighting rig the meter brought (Peter 2026-12-11: "the crowd starts it and the music lands it"): timed
    // (Rig::setTimed), until it is gone or the DJ presses its button (then it is his, as the hold setting says).
    bool heartRig_ = false;
    // A guest's heart while the rig is down: beams onto their dancer (Rig::heart; Peter: "hearts during the show aim
    // beams"), however the rig was started.
    void rigHeart(const engine::DancerRun* run);
    double heartMeterT_ = -1;            // the last stepHeartMeter's time
    double heartMeterAlpha_ = 0;         // shown 0..1 (fades in and out)
    double heartMeterPopAt_ = -1e9;      // when the last heart came in (the swell)
    bool heartMeterWasCooling_ = false;  // cooling down at the last step (it pops when ready again)
    float heartMeterY_ = -1;             // its middle's y, px (eases up over the drone's picture and back)
    static constexpr float kHeartMeterSize = 0.085f;  // the heart's height over the frame's (92 px at 1080p)
    std::unique_ptr<render::HeartMeterPipeline> heartMeterPipe_;
    // A heart for the meter: from `sender` (a guest's id; the panel's ♥ the dancer's) at `t` (the frame time).
    void heartMeterAdd(const std::string& sender, double t);
    void stepHeartMeter(double t);
    void encodeHeartMeter(MTL::CommandBuffer* cmd, MTL::Texture* output, bool trackAlpha);
    // A stage bubble sim's bubbles' distances from the stage camera's eye and radii (render::BubbleOcclusion::at;
    // Bubble::tag is its stage depth): those stuck together (a cluster, a heart's halves) share their mean distance,
    // so they are hidden together.
    void stageDistances(const engine::bubbles::Sim& sim, std::vector<std::array<float, 2>>& at) const;
    // The bubble machine (Peter 2026-11-28; beatset bubbles on|off, session only): machines just off both sides blow
    // bubbles across the floor, each at its own stage depth (sized for it); they drift and sink slowly, and pop when a
    // dancer's hand, head or foot touches them or they reach the floor. Drawn like the guests' hearts (over the dancers, hidden where the stage is nearer).
    bool bubbleMachine_ = false;
    std::shared_ptr<engine::bubbles::Sim> machineBubbles_;
    bool machineShow_ = false;
    std::vector<std::array<float, 2>> machineAt_;  // per bubble of machineBubbles_: render::BubbleOcclusion::at
    render::BubbleLook machineLook_;
    void stepBubbleMachine(double t);
    void popMachineBubbles();
    // Confetti and balloons dropped on the dancers by hand (engine/Party; beatset confetti / balloons / partyclear),
    // stepped after the dancers, drawn by the stage pass as props. Created on the first drop.
    std::unique_ptr<engine::party::Party> party_;
    double partyT_ = -1;
    void stepParty(double t);
    // Where the party's props (and the snow) may be this step: the floor that shows, the frame's top edge over it.
    engine::party::Stage floorStage() const;
    // Snow on the dance floor (engine/Snow; Peter 2026-12-18, a prototype; beatset snow, saved as reforce.Dancer.Snow
    // and SnowRate): falls whenever someone is dancing, the dancers clear it. Created when first turned on. After
    // stepParty (the balloons roll through it). snowLoud_ / snowSlow_: the music's loudness over a second and over
    // half a minute (heavier snow in quiet parts).
    std::unique_ptr<engine::snow::Snow> snow_;
    double snowT_ = -1;
    bool snowPref_ = false;
    std::string snowRate_ = "normal";
    std::string snowDepth_ = "dusting";  // dusting | deep (reforce.Dancer.SnowDepth)
    double snowLoud_ = 0, snowSlow_ = 0;
    float snowFog_ = 1.0f;  // the low fog's density while snow lies (1: as it is .. about a third)
    std::vector<std::uint64_t> snowIds_;  // who each body is (engine::Snow's coats)
    void stepSnow(double t, const audio::AudioFrame* audio);
    // The floor's special moments (engine/StageFx; beatset mirrorball, fog, co2; session only): the mirror ball (its
    // parts join the props), low fog and CO2 jets. After stepParty.
    engine::stagefx::MirrorBall ball_;
    engine::stagefx::Fog fog_;
    double fxT_ = -1, fxDrop_ = 0;
    // What each drop sets off (engine::stagefx::DropLook; beatset droplooks, saved as reforce.Dancer.DropLooks): one of
    // the ticked CO2 looks, and as often as dropFlames_ says (beatset dropflames, reforce.Dancer.DropFlames) one of the ticked flame looks on top;
    // each never the last one twice running while another is ticked.
    std::uint32_t dropLooks_ = engine::stagefx::kDefaultDropLooks;
    engine::stagefx::DropFlames dropFlames_ = engine::stagefx::DropFlames::Off;
    int dropCo2Look_ = -1, dropFlameLook_ = -1;  // the last CO2 / flame look picked (-1: none yet)
    bool dropFlamesLast_ = false;                // the last drop had flames
    std::string dropLookNow_;                    // the last drop's looks, for the card ("co2chase,flamewave")
    std::uint32_t dropLookPicks_ = 0x44524f50u;
    // The floor's things (confetti, balloons, the mirror ball, fog, CO2) belong to the dance floor (Peter 2026-11-28):
    // without anyone on stage they are refused, and half a second after the last dancer leaves they go too (the ball goes up,
    // the fog thins away, the party is swept up, a waiting CO2 blast is called off).
    bool stageUp() const;
    double noStageSince_ = -1;
    bool stageGoneDone_ = true;
    std::string ballColor_ = engine::stagefx::kDefaultSpotColor;  // reforce.Dancer.BallColor
    // Lasers (beatset lasers, session; lasercolor, saved as reforce.Dancer.LaserColor) and cold sparks (beatset sparks
    // fire|BEATS).
    engine::stagefx::Lasers lasers_;
    // Laser sheets (beatset sheets on|off, session only; in the lasers' color).
    engine::stagefx::Sheets sheets_;
    engine::stagefx::Sparks sparks_{0x53504152ull};
    std::string laserColor_ = engine::stagefx::kDefaultLaserColor;
    // Flame pyro (beatset pyro fire|chase|SECONDS; Peter 2026-12-05).
    engine::stagefx::Pyro pyro_{0x5059524full};
    // Lasers through a prism (beatset prism on|off, session only; the Prism drop look; Peter 2026-12-05): the diamond
    // over the dancers, drawn by the gem renderer after the stage (prismGem_, a[2] 0: not shown).
    engine::stagefx::Prism prism_;
    render::BubbleGpu droneGem_{};  // the prism's diamond in the drone's view (stepDroneSoap)
    // The lighting rig (beatset rig on|off, session only; rigshape, rigcolor saved as reforce.Dancer.RigShape,
    // .RigColor; Peter 2026-12-11, a prototype: "some additional lighting and laser rigging structure that could maybe
    // hang from the ceiling above the dance floor and descend and be super showy and impressive"): a truss that comes
    // down on its chains, a show of moving heads, back up. By hand only (a big moment, not every drop).
    engine::stagefx::Rig rig_{0x52494721ull};
    std::string rigColor_ = engine::stagefx::kDefaultRigColor;
    std::vector<engine::dance::V3> rigTargets_;
    // Its solid shape this step (empty while gone): the party's balloons and confetti, the bubbles and the guests'
    // hearts meet it (Peter 2026-12-11: "make the 3D space feel physically plausible without weird unrealistic
    // unmodeled intersections"); the drone may use it later.
    engine::stagefx::RigCollider rigCollider_;
    // Winter and Christmas (engine/Winter; Peter 2026-12-18, prototypes; docs/dancers-design.md "Winter and
    // Christmas"), session only: beatset xmastree, stringlights, gifts, snowman, dancewinter.
    engine::winter::Tree winterTree_;
    engine::winter::Garland winterGarland_;
    engine::winter::Gifts winterGifts_;
    engine::winter::Snowman winterSnowman_;
    // The winter wardrobe (dancewinter): a Santa hat and a scarf on everyone dancing; each dancer's own hat and
    // scarf kept (by seed) to give back when it is turned off.
    bool winterWardrobe_ = false;
    struct WinterWorn {
        engine::dance::Hat hat;
        bool scarf;
        engine::dance::Rgb scarfColor;
    };
    std::map<std::uint32_t, WinterWorn> winterWorn_;
    std::vector<engine::winter::Keep> winterKeeps_;  // where the dancers don't plan to stand (the tree, the snowman, ...)
    double winterT_ = -1;
    void stepWinter(double t);
    void stepWinterWardrobe();
    // Where the tree and the snowman stand while the flat toons are out: clear of every toon's fixed spot (cached).
    void winterAroundToons(engine::winter::Stage& ws);
    struct WinterSpots {
        std::size_t clips = 0;
        float scale = 0, aspect = 0, vipX1 = 0;
        float treeX = 0, treeZ = 0, snowmanX = 0, snowmanZ = 0;
        bool set = false;
    } winterSpots_;
    std::string winterCommand(const std::string& key, const std::string& value);
    // Flat toon dancers (engine/ToonFlats; Peter 2026-12-19, a prototype; docs/dancers-design.md "Flat toon dancers"):
    // cartoon cutouts from a local folder (reforce.Dancer.ToonFlatsDir; never in the repo) as flat cards on the floor,
    // their loops locked to the bar. Session only, off until asked for: beatset toonflats on | off | NAME,NAME...
    engine::toonflat::Gang toonGang_;
    std::string toonFlatsDir_;
    std::vector<std::string> toonFlatsWant_;   // the names asked for while loading (empty: everyone)
    bool toonFlatsAsked_ = false;              // on, waiting for the atlases
    bool toonFlatsUploaded_ = false;           // the atlases are in the dancer pipeline
    // The performers in the cutouts folder (subfolders with their json), for the panel's Each toon; read once.
    std::vector<std::string> toonFlatNames() const;
    std::vector<std::string> toonFlatPerformers() const;  // whose loop each of those is (the dog's two: "dog")
    mutable std::vector<std::string> toonFlatNames_, toonFlatPerformers_;
    mutable bool toonFlatNamesRead_ = false;
    struct ToonFlatAtlases {
        std::vector<engine::toonflat::Clip> clips;
        std::vector<render::ImageRgba8> images;
        std::string error;
    };
    std::future<ToonFlatAtlases> toonFlatsLoad_;
    float toonFlatScale_ = 1.0f;               // beatset toonflatsize (0.5 .. 2)
    float toonFlatLight_ = 0.3f;               // beatset toonflatlight (0 .. 1)
    double toonFlatsT_ = -1;
    void stepToonFlats(double t);
    // The stage camera pulled back for a crowd (zoom 1: not at all; kCrowdZoomMin: all the way).
    static constexpr float kCrowdZoomMin = 0.5f;
    // The camera with the toons out: pulled back as the whole gang (eleven, each once counted as two dancers) did.
    static constexpr float kToonZoom = 0.8f;
    engine::StageCamera crowdCamera(double aspect, float zoom) const;
    // The floor a toon's card keeps the dancers off (a strip as wide as its drawing; docs "Flat toons on the floor").
    static engine::FloorThing toonKeep(const engine::toonflat::Flat& f);
    std::string toonFlatsCommand(const std::string& key, const std::string& value);
    bool fogPref_ = true;     // reforce.Dancer.Fog: roll in whenever the floor is up (saved, Peter 2026-12-07)
    bool prismPref_ = false;  // reforce.Dancer.Prism: hang it whenever the floor is up (saved, Peter 2026-12-06)
    render::BubbleGpu prismGem_{};
    // Lasers on drops (beatset laserdrops on|off, session only): a drop turns the lasers on for 16 bars in a random
    // color (a new one each drop, not the last); lasers already on by hand stay as they are. Since 2026-12-01 each
    // drop also picks what: the beams, the sheets or both (never the same twice running; Peter: "I want laser sheets
    // included in the 'lasers on drops' rotation"); sheets on by hand stay as they are too.
    static constexpr int kLaserDropBars = 16;  // Peter 2026-11-29 (8 felt short)
    bool laserDrops_ = true;
    bool laserByDrop_ = false;     // the lasers are on because of a drop (off again at laserDropUntil_)
    bool laserDropFade_ = false;   // ... and then fading out, still in the drop's color
    bool sheetByDrop_ = false, sheetDropFade_ = false;  // the same for the laser sheets
    int laserDropKind_ = -1;       // what the last drop picked: 0 beams, 1 sheets, 2 both
    double laserDropUntil_ = 0;    // beat
    double laserDropBeat_ = 0;     // the beat now (stepStageFx), for the bars left
    std::string laserDropColor_;
    std::uint32_t laserDropPicks_ = 0x4c415352u;
    void stepStageFx(double t);
    // The camera drone (engine/Drone; beatset drone on|off, droneshot NAME; session only, Peter 2026-11-29): flies over
    // the dancers, its camera a picture in picture in the bottom right corner; its downwash pushes the fog away and
    // blows the party about. After stepStageFx. Goes with the dance floor like the rest.
    engine::drone::Drone drone_{0x64726f6eull};
    double droneT_ = -1;
    // Its options (Peter 2026-11-30; session only): follow a dancer busting a move (beatset dronebust), glance at
    // whoever sent a heart (beatset droneheart). The dancers they are on (compared, never dereferenced).
    bool droneBust_ = true, droneHearts_ = true;  // on to start (Peter 2026-11-30)
    // Swap the views (beatset droneswap; session only, off to start): the drone's view is the frame while its picture
    // is fully in, the stage camera's frame in the picture.
    bool droneSwap_ = false;
    const engine::DancerRun* droneBustRun_ = nullptr;
    const engine::DancerRun* droneGlanceRun_ = nullptr;
    std::uint32_t droneGlanceHeart_ = 0;  // the heart it looks at (its first half's id; 0: none)
    bool droneGlancePrism_ = false;       // a look at the prism's diamond as it fires (Peter 2026-12-06)
    void dronePrismGlance();
    bool droneGlanceGem_ = false;         // ... a gem (guestGems_' id), not a soap heart
    // Where each guest heart is on stage (stepGuestHearts; the id of its first half, its middle, a half's radius), for
    // the drone: it looks at them, and its view draws them as solid hearts (in the stage camera's they are soap).
    struct HeartWorld {
        std::uint32_t id = 0;
        engine::dance::V3 c;
        float r = 0;
        int halves = 0;
        bool gem = false;  // a guest gem (one stone; its id is guestGems_')
    };
    std::vector<HeartWorld> heartWorld_;
    // The hearts in the drone's picture: a copy of guestHearts_ each step, every heart moved to where its camera sees
    // it (same shape, scaled), composited over its view by droneSoap_ (sized to it) before the picture.
    std::unique_ptr<render::BubblePipeline> droneSoap_;
    std::unique_ptr<render::BubblePipeline> droneSoapFull_;  // (swapped: its view at the frame's size)
    std::optional<engine::bubbles::Sim> droneHeartSim_;
    std::vector<std::uint8_t> droneHeartsOnly_;
    std::vector<std::array<float, 2>> droneHeartsAt_;  // (from the drone's eye)
    std::optional<engine::bubbles::Sim> droneGemSim_;  // the gems likewise (each stone moved and scaled)
    std::vector<std::uint8_t> droneGemsOnly_;
    std::vector<std::array<float, 2>> droneGemsAt_;
    // The bubble machine's bubbles likewise (each bubble on its own: where it is on stage, its world radius).
    struct BubbleWorld {
        std::uint32_t id = 0;
        engine::dance::V3 p;
        float r = 0;
    };
    std::vector<BubbleWorld> machineWorld_;
    // A stage bubble sim's step on stage: its new bubbles (Bubble::tag 0) placed at a stage depth while `stageUp`
    // (a real depth of 0 moved to .001), else flat (kFlatTag); the placed ones popped by touch, the floor and the drone,
    // pushed by its downwash, and listed in `world` (the drone's view). `objects`: a Bubbles object's (puffs from a wand
    // share a depth; from the bottom edge they come up off the floor; the ruby heart at the back, kept above the floor,
    // with a soft shadow faded by `opacity`).
    void soapOnStage(engine::bubbles::Sim& sim, bool stageUp, bool objects, std::vector<BubbleWorld>* world,
                     float opacity = 0.0f);
    std::optional<engine::bubbles::Sim> droneMachineSim_;
    std::vector<std::uint8_t> droneMachineOnly_;
    std::vector<std::array<float, 2>> droneMachineAt_;
    // Bubbles objects' bubbles on stage in the drone's view (Peter 2026-12-06), as the machine's: per soapDraws_ entry
    // its stage bubbles (stepSoapOnStage), and the copy moved to where the drone sees them (stepDroneSoap).
    std::vector<std::vector<BubbleWorld>> soapWorld_;
    struct DroneObjects {
        std::optional<engine::bubbles::Sim> sim;
        std::vector<std::uint8_t> only;
        std::vector<std::array<float, 2>> at;
        render::BubbleLook look;
        bool any = false;
    };
    std::vector<DroneObjects> droneObjects_;
    // Builds the soap layers over the drone's view (DancerStage::droneOverlay) after stepDrone and stepBubbleMachine.
    void stepDroneSoap();
    void stepDrone(double t);  // (then stepBubbleMachine, then stepDroneSoap)
    // Shatter (Mesh="shatter", docs/3d-design.md "Shatter"): the glass pane over the colorized frame, after the rain.
    std::unique_ptr<render::ShatterPipeline> shatter_;
    struct ShatterDraw {
        std::shared_ptr<const engine::shatter::Player> player;
        engine::shatter::Look look;
    };
    std::vector<ShatterDraw> shatterDraws_;
    // The kaleidoscope (Mesh="kaleido", docs/kaleidoscope.md): folds the colorized frame right after colorize.
    std::unique_ptr<render::KaleidoPipeline> kaleido_;
    // MilkDrop presets over the colorized frame, before the kaleidoscope (app/MilkLayer).
    std::unique_ptr<MilkLayer> milk_;
    struct KaleidoDraw {
        engine::kaleido::Frame frame;
        engine::kaleido::Look look;
    };
    std::vector<KaleidoDraw> kaleidoDraws_;
    // The low-poly landscape (Mesh="terrain", docs/terrain-design.md): drawn right after colorize, under everything else.
    std::unique_ptr<render::TerrainPipeline> terrain_;
    std::vector<render::TerrainDraw> terrainDraws_;
    std::vector<render::ModelDraw> modelColorDraws_;  // this step's look-B models (encodeColor after colorize)
    // The jigsaw (docs/3d-design.md "Jigsaw"): its pass over the colorized frame and this step's draws.
    std::unique_ptr<render::JigsawPipeline> jigsaws_;
    std::vector<render::JigsawDraw> jigsawDraws_;
    void preloadModels();
    // Fractal zooms (PLAN 5L.14, docs/3d-design.md "Fractal zoom"): the raymarching pass (shares solids_' slots;
    // declared after it, so destroyed first). Null when unavailable.
    std::unique_ptr<render::FractalPipeline> fractals_;
    std::filesystem::path contentDir_;  // reforce.ContentDir: camera presets (content/Camera)
public:
    void setContentDir(const std::filesystem::path& dir) { contentDir_ = dir; }
private:
    // TEST HOOK (--solid-test): live test solids, each on its own target slot.
    struct LiveSolidTest {
        render::SolidTestSpec spec;
        int slot = -1;
        double start = -1;
        bool logged = false;
    };
    std::vector<LiveSolidTest> solidTests_;
    // Solids from scene files (start order), each on its own target slot.
    struct LiveSolid {
        std::unique_ptr<engine::SolidRun> run;
        int slot = -1;
        // Model solids: the loader key, the model once resident, and what it takes to start the run again when
        // the model arrives (it waits, invisible, while loading: `waiting`).
        std::string modelKey;
        std::shared_ptr<const render::ModelGpu> model;
        bool waiting = false;
        std::shared_ptr<const scene::CompiledConfig> cfg;
        FadeSpec fade;
        std::unique_ptr<engine::jigsaw::Solver> jigsaw;  // Mesh="jigsaw": its plans (made at start)
    };
    std::vector<LiveSolid> liveSolids_;
    void stepModel(MTL::CommandBuffer* cmd, LiveSolid& s, double t, const engine::SpriteAudio& a);
    void stepFractal(MTL::CommandBuffer* cmd, LiveSolid& s, double t, const engine::SpriteAudio& a);
    std::vector<render::SpriteQuad> opaqueSolids_;  // this step's ColorKey = 0 solids (encodeColorize)
    std::vector<render::SpriteQuad> colorSolids_;  // this step's rubik solids, drawn in color (encodeColorize)
    std::vector<render::GlassDraw> glassDraws_;     // this step's glass puzzles (encodeGlass after colorize)
    engine::StickerPicker stickerPicker_;           // rubik sticker intensities for the current ColorMap
    int stickerLogged_ = -1;
    engine::TilePicker tilePicker_;                 // the 15 puzzle's row colors and numbers for the current ColorMap
    engine::knight::TourCache knightTours_;         // the knight solids' tours (searched once per Seed)
    // The ColorMap's colors for the organics (engine::OrganicColors), recomputed when the palette or MapFunction LUT
    // changes (the copies say what they were made from).
    engine::OrganicColors organicColors_{};
    engine::Palette organicPal_{};
    engine::MapLut organicLut_{};
    bool organicColorsHave_ = false;
    int tileLogged_ = -1;
    engine::TrioPicker trioPicker_;                 // the labyrinth's board, walls and ball colors
    int trioLogged_ = -1;
    engine::PiecePicker piecePicker_;               // the soma's seven piece colors for the current ColorMap
    int pieceLogged_ = -1;
    std::vector<std::unique_ptr<engine::OrganicRun>> organics_;  // start order
    void stepOrganics(double t, const audio::AudioFrame* audio);
    // Dancers (PLAN 5P).
    std::unique_ptr<render::DancerPipeline> dancers_;
    std::vector<std::unique_ptr<engine::DancerRun>> liveDancers_;  // start order
    render::DancerStage stage_;
    std::vector<std::string> dancerTestsPending_;
    std::uint32_t dancerSeed_ = 1;
    double danceBass_ = 0, lastDanceT_ = -1;
    bool danceFloor_ = true;
    std::string danceRandom_ = "all";  // reforce.Dancer.RandomStyles
    std::map<std::string, int> dancerFileStyle_;  // scene file -> its generated style, or -1 (a named character)
    engine::Mingle mingle_;
    double danceLighting_ = 0.75, danceOutline_ = 2, danceHeight_ = 0.24, danceHuman_ = 1;
    double danceMocap_ = 1.0;  // reforce.Dancer.Mocap: share of routines that are mocap moves
    double danceHair_ = 1.0;   // reforce.Dancer.Hair: 0 classic swing .. 1 hair physics .. 2 loose
    bool danceLongHair_ = true;  // reforce.Dancer.LongHair: long hair bends (false: the rigid tube, as before)
    int danceTry_ = -1;        // beatset dancetry: the mocap move every dancer loops (a moveLibrary index), -1 none
    double danceReflection_ = 0.35;  // reforce.Dancer.Reflection
    int danceMaxLive_ = 5;
    // The disco floor's vibes (engine/FloorVibes): which one shows, how long one holds, which are in rotation, and how
    // bright the lit tiles are (reforce.Dancer.FloorLights / FloorHold / FloorVibes / FloorMusic).
    engine::FloorVibeScheduler floorVibes_;
    double danceFloorLights_ = engine::kDefaultFloorLights;
    void stepFloorVibe(const engine::dance::MusicState& m);
    // The VIP section (engine/Vip.hpp; docs/dancers-design.md "VIP section"): a roped-off corner at the front left
    // with a bouncer at its gate, there while anyone wants in (a guest's VIP on the guest page, or beatset dancevip).
    // Each dancer's way in and out (by DancerRun::seed): on the main floor, walking to the gate and waiting, going
    // through it, inside, waiting to go out, going out. The main floor and the VIP each mingle on their own.
public:
    // (Waitlist: wants in, but the line at the rope is full: on the main floor until there is room in it.)
    enum class VipPhase : std::uint8_t { Main, ToGate, Entering, Inside, ToGateOut, Leaving, Waitlist };
private:
    struct VipWay {
        VipPhase phase = VipPhase::Main;
        double since = 0;  // when this phase began (seconds)
        double asked = 0;  // when they asked to go through (the queue's order)
    };
    std::map<std::uint32_t, VipWay> vipWay_;
    std::map<std::uint32_t, bool> vipByHand_;  // beatset dancevip: in (true) or out, over the guest's own choice
    engine::Mingle vipMingle_;
    std::unique_ptr<engine::DancerRun> vipBouncer_;
    std::uint32_t vipBouncerSeed_ = 0x51b0u;
    engine::vip::Bouncer vipGate_;
    engine::vip::Ropes vipRopes_;
    engine::vip::Area vipArea_;
    // --dancer-probe: the open file and the last area written.
    std::FILE* probe_ = nullptr;
    engine::vip::Area probeArea_{};
    void writeDancerProbe(double t, double beat);
    float vipWave_ = 0;  // the bouncer waving people through 0..1
    float vipStop_ = 0;  // ... holding up a hand (full) 0..1
    float vipWidth_ = engine::vip::kWidth;  // the area's width now (eased towards vip::widthFor)
    std::string guestVipSent_;  // the last &vip= handed to the feed
    void reportVipLine();
    engine::dance::V3 vipHand_{};  // the bouncer's rope hand (his right wrist) as last built
    bool vipHandSet_ = false;
    engine::dance::Skeleton vipBouncerSk_{};
    bool vipWanted(const engine::DancerRun& d) const;
    void stepVipWays(double t, double dt);
    // A dancer's spot while on their way in or out (StageSpot::role says what they are doing); false: not on the way.
    bool vipWaySpot(const engine::DancerRun& d, engine::StageSpot& sp) const;
    void stepVipBouncer(double t, double dt, const engine::dance::MusicState& m);
    void confineVip(double dt);
    void steerOffRopes();
public:
    // beatset dancevip WHO[=on|off|auto]: a dancer (id, name or #N on stage) into the VIP (on), out of it (off) or
    // back to the guest's own choice (auto); "" toggles. Returns false when nobody matches.
    std::string setDancerVip(const std::string& value);  // "" or an error
    // Whether a dancer is in the VIP, on their way in or out (for the panel): "in", "going in", "going out", "".
    std::string dancerVipState(const engine::DancerRun& d) const;
private:
    // Bottle service (engine/BottleService.hpp; docs/dancers-design.md "Bottle service"; Peter 2026-12-09): a guest in
    // the VIP orders a bottle (the guest page's request bottle:SPIRIT, or beatset dancebottle); two servers walk in
    // from the frame's left edge, one holding it high, one with a lit sparkler, set it on a table in the VIP's back
    // left corner and walk off; it stays there engine::vip::kBottleStaySeconds. The servers are DancerRuns of their
    // own (not in liveDancers_, no name tags, not in the panel's list; their bodies after the bouncer's).
    engine::vip::BottleService bottles_;
    std::unique_ptr<engine::DancerRun> bottleServer_[2];  // 0 the bottle, 1 the sparkler
    engine::dance::Skeleton bottleServerSk_[2]{};
    engine::dance::V3 bottleHand_[2]{};  // each one's right wrist as last built (world)
    float bottleHandSize_[2] = {1, 1};   // ... and her size then (the entrance pop)
    bool bottleHandSet_[2] = {false, false};
    engine::dance::V3 sparklerHandL_{};  // the sparkler server's left wrist (her second sparkler)
    std::uint32_t bottleServerSeed_ = 0xb071u;
    engine::vip::Sparkler bottleSparkler_;      // her right hand's fountain
    engine::vip::Sparkler bottleSparklerL_{29};  // ... and her left's (a seed of its own: not in step)
    static constexpr float kBottleScale = 1.4f;  // the bottles' size (cartoon big: about her head's size, readable on stream)
    bool bottlesActive() const {
        return bottles_.serving() || bottles_.tableShown() > 0 || bottleServer_[0] || bottleServer_[1] ||
               bottleSparkler_.active() || bottleSparklerL_.active();
    }
    void stepBottleService(double t, double dt, const engine::dance::MusicState& m);
    // After the bodies are built (`first`: the first server's index in stage_.bodies): the hands, the sparkler.
    void bottleServersBuilt(std::size_t first, double dt);
    void bottleProps();   // the table, the bottles, the sparkler stick (Visualizer::step, with the other props)
    void bottleSparks();  // the sparkler's sparks and glow (after stepStageFx)
    // An order for dancer `d` (they must be in the VIP): "" or why not.
    std::string orderBottleFor(const engine::DancerRun& d, engine::vip::Spirit s);
public:
    // beatset dancebottle WHO[=vodka|tequila|scotch] (vodka when none is named): a bottle brought to that dancer in
    // the VIP, as when a guest orders one on the page. "" or an error.
    std::string orderBottle(const std::string& value);
    // Circus tricks (engine/Circus.hpp; docs/dancers-design.md "Circus tricks"; Peter 2026-12-18, a prototype): acts
    // asked for with beatset circus TRICK[=WHO,WHO...] (off: everyone winds down). Floor dancers perform as the show
    // cues them (their pose, a stunt, their spot); the aerial acts bring their own cast (DancerRuns of their own, as
    // the bottle servers, after them in stage_.bodies).
    engine::circus::Show circus_;
    std::map<std::uint32_t, std::unique_ptr<engine::DancerRun>> circusCast_;
    std::string startCircus(const std::string& value, double t);
    std::string circusError_;  // why the last beatset circus failed (the panel; "" when it didn't)
    engine::circus::Ctx circusCtx(double t, double dt, const engine::dance::MusicState& m) const;
    void stepCircus(double t, double dt, const engine::dance::MusicState& m);      // the acts (before the dancers)
    void stepCircusCast(double t, double dt, const engine::dance::MusicState& m);  // the aerialists
    void circusBuilt(std::size_t firstCast);  // the performers' hands as built, then the props catch up
    void circusProps();                       // the balls, clubs, hoop ... (with the other props)
    void circusFx();                          // light trails and lights (after stepStageFx)
    // Pushes planned spots of dancers not performing out of the acts' room (engine::circus::KeepOut).
    void circusKeepOut(std::vector<engine::StageSpot>& spots, const std::vector<int>& act) const;
    // The stage camera the floor is laid out on (Mingle, the acts, the rigs, the drone). (It was kept apart from
    // stage_.cam for the circus close-up, dropped 2026-12-19; now always the same.)
    engine::StageCamera stageLayout_;
    engine::dance::MusicState circusMusic_{};
private:
    // Name tags (stream guests'): a name over each guest's head, following them about. The anchor is the
    // dancer's floor spot at a steadied head height (a low-passed head, so the tag doesn't bob with every move); the
    // tag pops in and out with the dancer. Text blocks are laid out once per name (render/TextOverlay slots).
    static constexpr int kMaxNameTags = 32;   // = the most dancers on stage (reforce.Dancer.MaxLive)
    std::unique_ptr<render::TextOverlay> tags_;
    struct NameTag {
        const engine::DancerRun* run = nullptr;
        std::string text;
        bool placed = false;
        float x = 0, y = 0, z = 0;   // stage point the tag's bottom center sits on
        float headY = 0;             // low-passed head-top height
        float standTop = 0;          // the highest head top seen (standing): floor work keeps the tag above half of it
        float scale = 0;             // the dancer's pop
        float fade = 1;              // the tag alone (0: hidden while carrying a child on their head; the bubble stays)
        bool seen = false;
        std::string bubble;          // a guest's message showing over them ("" = none)
        double bubbleAge = 0;        // seconds since it arrived
    };
    // Guest messages (web/Guests.hpp GuestMessage, Peter 2026-11-20): a speech bubble over the guest's dancer, above
    // the name tag, for kBubbleSeconds (a new message replaces it). Drawn by bubbles_ in full color (emoji).
    static constexpr double kBubbleSeconds = 30;
    struct GuestBubble {
        const engine::DancerRun* run = nullptr;
        std::string text;
        double start = 0;  // lastDanceT_ when it arrived
    };
    std::vector<GuestBubble> guestBubbles_;
    std::unique_ptr<render::TextOverlay> bubbles_;
    std::array<std::string, kMaxNameTags> bubbleSlotText_;
    std::vector<NameTag> nameTags_;
    double tagsLastT_ = -1;
    std::array<std::string, kMaxNameTags> tagSlotText_;  // what each text slot holds (render thread)
    void stepNameTags(double dt);
    // Stream guests (web/Guests.hpp, reforce.Guests.*): new check-ins become dancers with their name tag.
    std::unique_ptr<web::GuestFeed> guestFeed_;   // null when opts.network is off
    // Small file writes off the render thread (guest files, guests-floor.txt, drop verdicts); inline with syncBuilds.
    // Declared before guestBook_, which posts to it, so it outlives it (and finishes what is queued at quit).
    std::unique_ptr<engine::FileJobs> fileJobs_;
    std::unique_ptr<web::GuestBook> guestBook_;   // past guests (Guests/ next to settings.json)
    bool callGuest(const std::string& idOrLabel, double t);  // beatset guestcall: a past guest on stage, until cleared
    bool guestsOn_ = false;
    std::string guestsUrl_;
    std::string guestsKey_;  // reforce.Guests.Key
    double guestsMinutes_ = 30;
    // Hide dancers (beatset dancehide on|off, not saved): the stage fades out over half a second but keeps going
    // (dancers keep their time, guests still arrive), so showing it again brings back whoever is still due.
    bool danceHidden_ = false;
    float danceShow_ = 1;   // 0 hidden .. 1 shown (eased)
    // A crowd pulls the camera back (Peter, 2026-11-20: up to 32 dancers): dancer size x sqrt(14 / n) above 14 on
    // stage (32: 0.66), eased over a couple of seconds so arrivals don't jump the view.
    float danceZoom_ = 1;
    void startGuests(double t);
    std::vector<std::string> guestsBlocked_;        // reforce.Guests.Blocked
    std::map<std::string, std::string> guestNames_; // guest id -> name, as seen this session (the panel)
    // Social settings from the guest page (web::GuestSocial: Solo / Mingle / Crew, who to dance with), by guest id.
    std::map<std::string, web::GuestSocial> guestSocial_;
    bool guestSocialSeen_ = false;                  // a social list came in already (later ones' changes are taps)
    // Shoulder rides (families; docs/dancers-design.md "Shoulder ride"): a child perched on a grown-up of their family
    // for 8 bars from a drop (or beatset danceride). Dancers by seed; beats of the music's clock.
    struct DanceRide {
        std::uint32_t kid = 0, carrier = 0;
        double start = 0, end = 0;  // up from `start` (kRideClimb beats), down from `end` (kRideOff); 0: walking over
        double asked = 0;           // (scene time) when it was asked: walking over gives up after 10 s
        float gx = 0, gz = 0;       // where the child stood (and comes back down to)
        float cx = 0, cz = 0;       // where the grown-up stands meanwhile
        float lx = 0, lz = 0;       // where the child climbs on from and lands (where they were when the climb began)
        bool landSet = false;
        engine::dance::V3 seat;     // the last seat (the grown-up gone: the child hops down from there)
        bool seatSet = false;
    };
    std::vector<DanceRide> rides_;
    std::map<std::string, double> rideLast_;  // family -> scene time of its last ride
    double rideDropLevel_ = 0;
    // beatset danceride WHO: the child (id, name or #N; "any": the youngest on stage) up on the nearest grown-up of
    // their family (else the nearest grown-up). "" or what went wrong.
    std::string startRide(const std::string& who, double beat, double t);
    // beatset dancefamily (the Dancers card's New dancer: Family): a generated family as pretend guests (name tags, not
    // counted in Max dancers, until sent off or Clear): two grown-ups and one or two children (2-8), to try families.
    void bringTestFamily(double t);
    int testFamilies_ = 0;
    bool rideFor(std::uint32_t kid, std::uint32_t carrier, double beat, double t);
    void stepRides(const engine::dance::MusicState& m, double t);
    // When each guest last did something from the page (Peter 2026-12-02: "how long ago each dancer actually 'tagged'
    // themselves in by any means or interaction"): a check-in, a message, a request (bust, heart, leave) or a change of
    // Solo / Mingle / Crew or who with; ms since 1970, this session (else their last check-in in the guest book).
    std::map<std::string, std::int64_t> guestTagged_;
    std::vector<std::string> guestFloorSent_;       // the guests on stage as last told to the feed
    std::string guestBustSent_;                     // their busts as last told (web::bustParam)
    bool guestsTest_ = false;                       // --guests-url: nothing saved
    double guestsMinutesSent_ = -1;                 // reforce.Guests.Minutes as last told to the feed (&minutes=)
    // Who was on the floor (guests-floor.txt next to settings.json; web::floorText): a restart brings them back with
    // the time they had left (Peter 2026-11-27). "" in a test copy (--guests-url) and without the network.
    std::string floorPath_;
    bool floorRestored_ = false;    // restoreFloor ran (the file is written only after)
    std::string floorSaved_;        // what was last written (ids and stays)
    std::int64_t floorSavedAt_ = 0; // when (ms since 1970)
    void saveFloor(double t);
    void restoreFloor(double t);
    void setGuestsBlocked(const std::string& list);
    void encodeNameTags(MTL::CommandBuffer* cmd, MTL::Texture* output);
    engine::dance::MusicState danceMusic(double t, const audio::AudioFrame* audio);
    void stepDancers(double t, const audio::AudioFrame* audio);
    // GPU organics (PLAN 5O.6: julia, mandel): drawn into fields_ slots, composited like solids. Null when it could
    // not be created (those kinds then do not start).
    std::unique_ptr<render::FieldPipeline> fields_;
    std::vector<render::SpriteQuad> fieldFeedback_, fieldDisplay_;
    void stepFields(MTL::CommandBuffer* cmd);
    int freeSolidSlot() const;
    void stepSolids(MTL::CommandBuffer* cmd, double t, const audio::AudioFrame* audio);
    // One solid's composite through the sprite pass (Pen / EPen / Flag layering plan).
    void addSolidQuads(const render::SolidQuad& sq, const engine::SpriteDrawSpec& ds,
                       std::vector<render::SpriteQuad>& feedback, std::vector<render::SpriteQuad>& display,
                       bool over = false) const;
    std::vector<render::SpriteQuad> solidFeedback_, solidDisplay_;  // per-step scratch
    // Text=0 face source: wsOut_ mapped into the WaveShape tile (PLAN 5L.3); reused, no per-step allocation once
    // grown.
    std::vector<engine::LineSegment> tileSegments_;
    void appendTileSegments(const engine::MorphFrame& frame, std::vector<engine::LineSegment>& out) const;
    engine::LineStyle lineStyle_;
    engine::LookControl look_;
    void applyLook(unsigned changed, std::string& note);
    std::atomic<int> modes_[3] = {0, 0, 0};  // WaveShape, ColorMap, FlowField (read by the main thread's hotkeys)
    std::uint64_t loads_ = 0;   // per-load seed offset

    // FlowField
    std::shared_ptr<const GpuField> ffCur_;  // current, or "from" while morphing
    std::optional<FieldTransition> ffTrans_;
    std::optional<PendingField> ffPending_;
    std::optional<double> ffPendingHold_;
    FieldBuild preload_;
    std::string preloadLabel_;
    std::string ffName_;
    std::string ffHeldUnion_;  // Union whose blend is held after its transition ended (probe #45)
    double lastFieldBuild_ = 0;

    // WaveShape
    std::unique_ptr<WaveNode> wsCur_, wsTo_;
    engine::TransitionClock wsClock_;
    int wsTransMode_ = 0;
    engine::AlignCache wsCache_;
    engine::MorphFrame wsFrom_, wsToFrame_, wsOut_;
    bool wsOutValid_ = false;                         // wsOut_ is this step's output
    std::pair<double, double> wsExtents_{1.0, 1.0};   // its config extents (X_EXTENTS, Y_EXTENTS), morph-blended
    std::string wsName_;
    std::vector<engine::LineSegment> segments_;

    // ColorMap
    std::unique_ptr<engine::ColorMapSource> cmCur_, cmTo_;
    engine::Palette palCur_{}, palTo_{};
    engine::TransitionClock cmClock_;
    int cmTransMode_ = 0;
    std::string cmName_, cmToName_;
    engine::Palette palette_{};
    engine::MapFunction mapFn_;
    engine::MapLut lut_{};
    bool lutValid_ = false;

    // Particles and sprites
    engine::ParticleSystem particles_;
    struct LiveSprite {
        std::unique_ptr<engine::SpriteRun> run;
        int texture = -1;
        std::unique_ptr<video::VideoSource> video;  // movie / live sprite
        bool videoFailed = false;                   // source failed after it started: fading out
        bool held = false;                          // "loop until stopped": loops, never ages out
        std::unique_ptr<engine::MovieBeatSync> beatSync;  // movie with a BPM: playhead follows the beat clock
    };
    std::vector<LiveSprite> sprites_;
    // Beat-synced movies (PLAN 5J.4): one clock per sim step, Link or the audio PLL.
    sync::BeatClock beatClock_;
    double beatClockT_ = -1, beatClockDt_ = 0;
    bool clocksStepped_ = false;  // stepClocks() ran for the coming step()
    sync::PhraseClock phrase_;  // PLAN 5O.1, configured from settings in the constructor
    double kickZoom_ = 0, kickRotateDeg_ = 0, kickDecayMs_ = 120;  // PLAN 5O.3 (settings, panel)
    double kick_ = 0;           // kick pulse this step, 0..1
    sync::DropDetector drop_;   // PLAN 5O.5
    sync::DeckFeed* deckFeed_ = nullptr;  // PLAN 5O.8
    sync::DeckStarts deckStarts_;
    bool deckStartsOn_ = true;            // reforce.Phrase.DeckStarts
    // Now playing (sync/NowPlaying, render/TextOverlay): picked each step, drawn over the finished frame.
    sync::NowPlaying nowPlaying_;
    std::unique_ptr<render::TextOverlay> text_;
    bool nowPlayingOn_ = false;           // reforce.NowPlaying.Show
    double nowPlayingSize_ = 100;         // reforce.NowPlaying.Size (%)
    std::string nowPlayingCorner_ = "bl"; // reforce.NowPlaying.Corner
    render::TextOverlay::Shadow npShadow_;  // reforce.NowPlaying.Shadow / ShadowFrom
    struct TextFade {
        bool on = false;                  // the block should be visible
        double alpha = 0;
        render::TextBlockSpec spec;       // what it shows (kept while it fades out)
    };
    TextFade npMain_, npVocal_;
    double npLastT_ = -1;
    void encodeNowPlaying(MTL::CommandBuffer* cmd, MTL::Texture* output);
    // The QR code to the guest page (Peter 2026-12-09), upper left: a white card with the address over the code
    // (render/TextOverlay rasterizeQr), faded in and out over .5 s. reforce.Guests.Qr (beatset guestqr on|off).
    static constexpr const char* kGuestUrl = "djpeterhenry.com/dance";
    std::unique_ptr<render::TextOverlay> qrText_;
    bool guestQr_ = false;
    double qrAlpha_ = 0, qrLastT_ = -1;  // (stepped on the simulation clock)
    void encodeGuestQr(MTL::CommandBuffer* cmd, MTL::Texture* output);
    // Lyrics (sync/Lyrics): karaoke for the deck heard most that has lyrics, over the finished frame. Line i of the
    // song is laid out in slot i % kLyricSlots (at most three lines show at once).
    static constexpr int kLyricSlots = 4;
    std::unique_ptr<sync::LyricsLibrary> lyricsLib_;
    std::array<sync::DeckClock, sync::DeckStarts::kDecks> deckClocks_;
    std::unique_ptr<sync::PhraseRestarts> phraseRestarts_;       // songs' mid-song phrase restarts
    std::unique_ptr<sync::PhraseRestarts> rekordboxPhrases_;     // songs' rekordbox phrase starts (drops land on them)
    std::array<double, sync::DeckStarts::kDecks> restartPos_{};  // each deck's position at the last step (s)
    void stepPhraseRestarts(const sync::BeatClockState& s, double now);
    // Each deck's latest rkbx_link frame and when it came (DeckFeed::now()); the song grid's 4-bar origin for drops.
    std::array<std::pair<sync::DeckFrame, double>, sync::DeckStarts::kDecks> deckFrames_{};
    // startsOnly: set when the origin is the song's last rekordbox phrase start (drops only on those); chorus: that
    // start is one rekordbox calls a Chorus.
    double songGridOrigin(const sync::BeatClockState& s, bool* startsOnly = nullptr, bool* chorus = nullptr) const;
    // The deck playing the song drops belong to: the one whose start set the phrase, else the master deck; -1 when
    // none is playing (or no rkbx_link).
    int songDeck() const;
    // The last drops fired live, for the Rhythm card's list (beatset dropverdict ID=false|right|maybe|clear);
    // verdicts go to ~/reforce/drops/live.jsonl for tools/drop_review.
    sync::LiveDrops liveDrops_;
    // Good mixes (the favorites bar's ♥ Good mix, beatset goodmix / goodmixundo): the songs in the mix, appended to
    // ~/reforce/mixes/good.jsonl for djtools (sync/LiveMarks); this session's for the panel.
    sync::GoodMixes goodMixPick_;
    std::vector<sync::GoodMix> goodMixes_;
    std::pair<std::string, double> goodMixNote_;  // why the last press saved nothing, and when ("" = it saved)
    std::string goodMixesPath() const;
    // Guests' hearts: each "Send a heart" with who and the song, appended to <settings folder>/Guests/hearts.jsonl
    // (not for a test service) and kept here, the file's last ones read on launch (the favorites bar's ♥ list).
    std::vector<sync::HeartMark> heartLog_;
    std::string heartLogPath_;
    void logHeart(const std::string& guestId, const std::string& name, bool vip, bool gem);
    sync::KaraokePicker karaokePick_;
    std::unique_ptr<render::TextOverlay> lyricsText_;
    bool lyricsOn_ = false;                   // reforce.Lyrics.Show
    double lyricsSize_ = 100;                 // reforce.Lyrics.Size (%)
    std::string lyricsPosition_ = "bottom";   // reforce.Lyrics.Position
    double lyricsOffsetMs_ = 0;               // reforce.Lyrics.OffsetMs
    bool lyricsReviewedOnly_ = false;         // reforce.Lyrics.ReviewedOnly
    struct DeckLyrics {
        sync::DeckTrack track;                // what the song was looked up for
        std::uint64_t version = ~std::uint64_t(0);
        std::shared_ptr<const sync::LyricsSong> song;
    };
    std::array<DeckLyrics, sync::DeckStarts::kDecks> deckLyrics_;
    int lyricsDeck_ = -1;                     // picked this step
    std::shared_ptr<const sync::LyricsSong> lyricsSong_;  // drawn (kept while it fades out)
    int lyricsSongDeck_ = -1;
    double lyricsAlpha_ = 0;
    double lyricsLastT_ = -1;
    int lyricsLineNow_ = -1;                  // the line being sung (or next), for the panel
    void stepLyrics(double now);
    void encodeLyrics(MTL::CommandBuffer* cmd, MTL::Texture* output);
    double lyricsSongTime(int deck, const sync::LyricsSong& song, double now) const;
    // Messages to the guests (engine/Say, docs/say.md): typed in the panel (beatset say), shown as big type in the
    // middle of the output or as a speech bubble over the DJ's tracked head (big when no head is tracked).
    std::unique_ptr<render::TextOverlay> sayText_;   // slot 0: the big type; slot 1: the bubble
    std::string say_;                         // the message ("" = none)
    std::string sayShown_;                    // the one drawn (kept while it fades out)
    double sayStart_ = -1;                    // when it came (DeckFeed::now; -1 = on the next draw)
    double sayAlpha_ = 0;                     // in / out
    double sayHeadMix_ = 0;                   // 0 = big type, 1 = the bubble (eased)
    double sayLastT_ = -1;
    engine::say::Style sayStyle_ = engine::say::Style::Big;  // reforce.Say.Style
    std::string sayTime_ = "30";            // reforce.Say.Time
    double saySize_ = 100;                    // reforce.Say.Size (%)
    engine::say::Head sayHead_;               // from the pose each step (stepBody)
    int saySide_ = 1;                         // the bubble right (+1) or left (-1) of the head
    engine::say::Follow sayTip_;              // where the bubble's tail points (smoothed)
    // The pose runs while the bubble style is picked (not only while a message shows), so a message finds the head at
    // once; next to the silhouette it costs no extra time (docs/body.md).
    bool sayWantsHead() const { return sayStyle_ == engine::say::Style::Head; }
    void encodeSay(MTL::CommandBuffer* cmd, MTL::Texture* output);
    std::vector<std::pair<double, sync::DeckCommit>> deckPending_;  // (apply at, commit): waits for Link to settle
    void stepDeckStarts(const sync::BeatClockState& s);
    bool dropPending_ = false;  // a drop the Director has not taken yet
    bool milkDropPending_ = false;  // ... and the MilkDrop layer (MilkLayer::Grid::drop)
    void stepKick(const audio::AudioFrame* audio);
    double lastAudioTempo_ = 0, loggedAudioTempo_ = 0;  // TEMPO seen / last logged (changes > 3 % are logged)
    bool lastKick_ = true;
    std::optional<bool> beatSyncOverride_;  // panel toggle (videoset beatsync); else reforce.Video.BeatSync
    bool movieBeatSyncOn() const { return beatSyncOverride_.value_or(opts_.prefs.movieBeatSync); }
    std::optional<double> beatOffsetOverride_;  // panel nudge (videoset beatoffset); else reforce.BeatClock.OffsetMs

public:
    // Beat clock latency nudge, ms (+ = beats earlier). The app samples Link this much further ahead.
    double beatOffsetMs() const { return beatOffsetOverride_.value_or(opts_.prefs.beatClockOffsetMs); }
    // For the periodic log line: "audio 124.0 BPM locked (lock 0.98), kick, TEMPO 123.9, offset +45 ms".
    std::string beatSummary() const;

private:
    void stepBeatClock(double t, const audio::AudioFrame* audio);
    engine::BeatSample beatSample() const;
    // The beat clock as SYNC_* scene variables (PLAN 5L.4); all 0 without a source.
    scene::SyncInput syncInput() const;
    void stepObjectParam(double t);
    double objParam_ = 0, objParamFrom_ = 0, objParamTo_ = 0, objParamT0_ = -1, objParamDur_ = 0;
    // Analyzer scalars + LINK_* + SYNC_* for sprite and solid configs.
    engine::SpriteAudio spriteAudio(const audio::AudioFrame* audio) const;
    // A beat sync for a movie whose options have a BPM (else null); `who` for the log.
    std::unique_ptr<engine::MovieBeatSync> makeBeatSync(const video::VideoSource& src, const std::string& who) const;
    struct DecodedSprite {
        bool ok = false;
        MTL::Texture* texture = nullptr;  // created and filled on the decode worker (owned)
        bool hasAlpha = false;            // of the luminance/alpha texture
        int width = 0, height = 0;
        bool alpha = false;
        double decodeMs = 0;
        ~DecodedSprite();
    };
    using SpriteImage = std::shared_future<std::shared_ptr<const DecodedSprite>>;
    struct SpriteParams {
        std::shared_ptr<const scene::CompiledConfig> cfg;
        std::string origin;
        bool nameInvert = false, invert = false;
    };
    struct PendingSprite {
        SpriteImage image;
        std::unique_ptr<video::VideoSource> video;  // movie / live sprite (instead of `image`)
        SpriteParams params;
        std::filesystem::path path;
        std::string label;
        FadeSpec fade;
        double requested = 0;
        std::uint64_t seed = 0;
        bool held = false;
    };
    std::optional<SpriteParams> spriteParams(const std::filesystem::path& image);  // cached
    std::optional<SpriteParams> makeSpriteParams(const std::filesystem::path& image) const;
    SpriteImage decodeSprite(const std::filesystem::path& image, bool invert);
    void adoptSprites(double t);
    // Solids and organics at full strength (not fading out); makes room for a new object (fades the oldest out).
    int activeObjects(double t) const;
    void makeRoomForObject(double t, double fade, const std::string& label);
    std::vector<PendingSprite> spritePending_;  // request order
    std::string prefetchKey_;
    SpriteImage prefetch_;
    std::unique_ptr<video::VideoSource> prefetchVideo_;  // next slideshow movie sprite, prerolling
    std::vector<render::SpriteQuad> feedbackQuads_, displayQuads_;
    engine::SpriteLayering spriteLayering_ = engine::SpriteLayering::GForce;  // reforce.SpriteLayering (Look: sprites)
    double spriteTrails_ = 0.35;                                               // reforce.SpriteTrails
    bool spriteIgnoreAlpha_ = false;                                           // reforce.SpriteAlpha = ignore
    double spriteMix_ = 0, movieSpriteMix_ = 0;                                // reforce.Sprite.Mix / MovieSprite.Mix
    // reforce.MovieSprite.Color = over (PLAN 5K): movie / live sprites skip the intensity buffer; their frames are
    // drawn in color over the colorized frame (colorQuads_, alpha = envelope x (0.5 + 0.5 movie Mix)).
    bool movieColorOver_ = false;
    // Syphon alpha (reforce.Syphon.Alpha; videoset syphonalpha / keysimilarity / keysmoothness, OBS's units).
    bool syphonAlpha_ = true, syphonPremultiplied_ = false;
    bool beatFlash_ = false;  // videoset beatflash (beatFlashOn)
    bool audioFlash_ = false;  // ... audio: on the kicks heard (audioFlashOn)
    engine::AudioFlash audioKicks_;
    bool windowVisualsOnly_ = false;
    // Room lights: settings, the connection (its own thread) and the GPU readback (made at the first capture).
    engine::LightsSettings lights_;
    std::shared_ptr<lights::LightsOutput> lightsOut_;
    std::unique_ptr<render::LightsCapture> lightsCap_;
    double lightsLastCapture_ = -1;  // wall seconds
    void applyLightsSettings();
    void captureLights(MTL::CommandBuffer* cmd, MTL::Texture* frame);
    double keySimilarity_ = 80, keySmoothness_ = 50;
    std::vector<render::SpriteQuad> colorQuads_;  // this step's color sprites, drawn by every colorize until the next
    std::vector<render::SpriteQuad> opaqueMovies_;  // this step's ColorKey = 0 movie sprites in the visuals (wholeRect)
    std::vector<render::SpriteQuad> opaqueScratch_; // opaqueSolids_ + opaqueMovies_ for encodeColorize
    std::vector<video::FramePtr> colorFrames_;     // their frames, kept alive for those colorize passes
    std::vector<video::FramePtr> colorHold_;       // scratch for holdFrames
    // Camera backdrop (reforce.Backdrop.*; videoset backdrop / backdropmirror / backdropfit / backdropopacity).
    std::optional<video::SourceSpec> bdWanted_;          // what should show (nullopt = off)
    std::unique_ptr<video::VideoSource> bdSrc_, bdPending_;  // shown (or fading out) / opening
    double bdStart_ = 0, bdLevel_ = 0, bdLastT_ = -1;    // source start, fade 0..1, last step time
    bool bdFailReported_ = false;
    bool bdMirror_ = false;
    engine::VideoFit bdFit_ = engine::VideoFit::Cover;
    double bdOpacity_ = 1;
    std::vector<video::FramePtr> bdHold_;
    // The frame the backdrop shows: the newest, or with Body.Sync the one the current silhouette is from.
    video::FramePtr backdropFrame();
    void stepBackdrop(double t);
    // The backdrop's fit to the frame (false while it has no size yet).
    bool backdropUv(engine::UvTransform& uv) const;

    // Body tracking on the backdrop source (reforce.Body.*, docs/body.md; videoset body<key>).
    engine::BodySettings body_;
    // While tracking is on and a backdrop source is set. Shared: a live source's frame listener holds it weakly.
    std::shared_ptr<video::BodyTracker> tracker_;
    bool trackerListens_ = false;     // the source hands it frames itself (live); else stepBody offers them
    video::FramePtr bdSyncFrame_;     // the frame the current mask is from (reforce.Body.Sync)
    double bdCamFps_ = 0;             // backdrop frames per second (measured)
    std::uint64_t bdCamCount_ = 0;
    double bdCamT_ = -1;
    const void* trackedSrc_ = nullptr;
    std::uint64_t bodySeq_ = 0;
    double bodyLastT_ = -1;
    engine::PoseSample poseSample_;
    engine::PoseSmoother pose_;
    engine::HandTrails trails_;
    std::vector<engine::LineSegment> handLines_;  // this step's hand trail lines (MilkDrop paints them too)
    std::array<float, 4 * render::BackdropBody::kJoints> bodyJoints_{};  // screen uv x, y, weight, 0
    // The person mask: a ring of R8 textures (uploads at the tracker's rate while earlier frames may still read).
    std::array<MTL::Texture*, 4> maskTex_{};
    int maskW_ = 0, maskH_ = 0, maskCur_ = -1, maskPrev_ = -1;
    void stepBody(double t);
    void resetBody();
    void uploadBodyMask(const std::vector<std::uint8_t>& mask, int w, int h);
    void releaseBodyMasks();

    // Video (Phase 5F)
    std::unique_ptr<video::VideoSource> openVideo(const video::SourceSpec& spec);
    void stepVideoLayer(double t);
    // Keeps video frames alive until the GPU has finished `cmd`.
    void holdFrames(MTL::CommandBuffer* cmd, std::vector<video::FramePtr>& frames);
    void videoError(const std::string& msg);
    struct LayerSlot {
        std::unique_ptr<video::VideoSource> src;
        double start = 0;
        video::FramePtr frame;
        bool failReported = false;
        bool endHandled = false;  // a play-once movie started its fade-out
        std::unique_ptr<engine::MovieBeatSync> beatSync;  // movie with a BPM: playhead follows the beat clock
        double lastT = -1;
    };
    engine::VideoLayerParams videoParams_;
    std::vector<engine::ExcludeRule> videoLoopRules_;  // reforce.Video.Loop
    // True when `path` loops: `fallback` (the layer/sprite Loop setting) or listed in reforce.Video.Loop.
    bool movieLoops(const std::string& path, bool fallback) const;
    // Files: loop from movieLoops, then the movie's own "<stem>.reforce.txt" (Loop, Rate, Start) wins.
    void applyMovieOptions(video::SourceSpec& spec, bool loopDefault) const;
    LayerSlot vlA_, vlB_;           // shown (or outgoing) / incoming; a fade with no B fades out
    std::unique_ptr<video::VideoSource> vlPending_;  // waiting for its first frame
    bool vlFading_ = false;
    double vlFadeStart_ = 0, vlFadeDur_ = 0, vlWeight_ = 1;
    std::vector<video::FramePtr> stepFrames_;
    std::string videoError_;
    // Minified video frames get a prefiltered, mipmapped copy (render/VideoMips).
    std::unique_ptr<render::VideoMips> videoMips_;
    struct VideoSpriteDraw {
        int texture = -1;
        const void* slot = nullptr;
        video::FramePtr frame;
        double scale = 1;  // drawn size / frame size (more minified axis)
    };
    std::vector<VideoSpriteDraw> videoSpriteDraws_;  // this step's video sprite frames
    MTL::Texture* minified(MTL::CommandBuffer* cmd, const void* slot, const video::FramePtr& f, double scale);

    FrameTimings timings_;

    std::shared_ptr<const engine::Palette> pngPalette(const std::filesystem::path& path);
    // Last members: destroyed first (join their workers, which use the above).
    std::unique_ptr<ConfigCache> cache_;
    // WaveShape step / morph evaluation on the render thread's behalf (Phase 5D).
    std::unique_ptr<scene::WorkerPool> evalPool_;
};

// Built-in scenes (our own text, not G-Force content): used when no scene
// directory is available.
extern const char* const kBuiltinFlowField;
extern const char* const kBuiltinWaveShape;
extern const char* const kBuiltinColorMap;

}  // namespace reforce::app
