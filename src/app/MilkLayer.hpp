#pragma once
// MilkDrop presets in the app (docs/milkdrop-design.md, route B): a full-color layer put over the colorized frame,
// before the kaleidoscope and everything else that goes on top (so the kaleidoscope folds it too).
//
//   - The presets: every .milk below the presets folder (~/reforce/milkdrop, local only), listed by a worker thread;
//     shader textures come from the preset's own folder, then ~/reforce/milkdrop/textures.
//   - Loading: reading the file, compiling its code, translating and compiling its shaders and reading its image
//     files run on a worker thread; the render thread only takes the result. One load at a time; a newer request
//     replaces a waiting one.
//   - Two decks (a MilkPipeline each, made once): a switch crossfades from the shown preset to the new one over
//     `fade` seconds, and the new one starts from the old one's picture (MilkDrop keeps the picture across presets).
//     A request that is ready during a crossfade waits for it to finish.
//   - On / off: the layer fades in and out over `fade` seconds. Coming on, the first preset starts from reforce's
//     frame, so the MilkDrop warp takes over the G-Force picture (the "handoff" idea).
//   - Auto: a random preset every `auto` seconds.
//
// Owned and driven by the render thread (step, composite, command); the workers touch only what they were given.

#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "milk/MilkAudio.hpp"
#include "milk/Preset.hpp"
#include "render/MilkPipeline.hpp"

namespace MTL { class Device; class Texture; class CommandBuffer; }
namespace reforce::audio { struct AudioFrame; }
namespace reforce::engine { struct MilkState; }
namespace reforce::render { class MilkMix; }

namespace reforce::app {

class MilkLayer {
public:
    struct Options {
        std::filesystem::path presetsDir;   // searched recursively for .milk files
        std::filesystem::path texturesDir;  // shared shader textures (may not exist)
        std::uint32_t width = 1920, height = 1080;  // the presets' canvas (scaled to the output)
        bool highPrecision = true;          // 16-bit feedback (MilkPipeline)
        bool exactMath = false;             // preset shaders without fast math (MilkPipeline::setExactMath)
        std::uint64_t seed = 1;
        double fade = 2.5, opacity = 1.0, autoSeconds = 0.0;
        // On the beat (the beat clock: Link from rkbx_link, or the audio's; the phrase clock). Auto switches wait,
        // once autoSeconds have passed, for the next `sync` line: time (at once) | beat | bar | phrase; the next
        // preset is loaded ahead so it lands on the line. Manual picks (next, previous, random, play) wait for
        // `manualSync`: now | beat | bar. Crossfades, and fading the layer on and off, last fadeBeats beats (0: `fade`
        // seconds). dropSwitch: with Auto on, a drop switches at once (a 0.4 s crossfade). Without a confident beat
        // clock nothing waits and fades take `fade` seconds.
        // (sync also: 4bars | 8bars: every 4 or 8 bars counted from the phrase start; without the phrase clock, every 4
        // or 8 bars of the beat clock.)
        std::string sync = "phrase", manualSync = "beat";
        double fadeBeats = 4.0;
        bool dropSwitch = true;
        // Fading MilkDrop on and off. melt (default): coming on, reforce's picture keeps flowing into the preset's
        // feedback while it fades in (less as it comes up), so the preset's warp takes reforce's picture over; going
        // off, the preset's brightness flows into reforce's trail buffer (less as it goes), so reforce's flow carries
        // MilkDrop's shapes away in its own colors. Off: a plain crossfade (the preset still starts from reforce's
        // picture).
        bool melt = true;
        // What Next / Previous / Random / Auto pick from (engine::milkPickable): mine (the presets Peter passed in
        // the browser; while there are none, as passed), passed (the screening's, less his fails), all.
        std::string pick = "mine";
        // Where MilkDrop, projectM and reforce differ (render::MilkPipeline::Options; precision is highPrecision).
        bool fullHue = false, halfPixel = false, flatBlur = false, projectMWaveAlpha = false, projectMNoise = false;
        bool projectMWrap = false, projectMDots = false, projectMVectors = false;
        // The presets' time and frame: MilkDrop's and projectM's run from the layer's first frame and go on across
        // presets (default); reforce's start at 0 with each preset (presetClock).
        bool presetClock = true;
        bool projectMAudio = false, projectMCode = false, projectMDecay = false, projectMMesh = false, projectMEdges = false, projectMWaves = false, projectMColors = false, projectMVol = true;
        // reforce's fixes of MilkDrop's audio analysis, decay and colors (the `fixed` value; projectM* win).
        bool fixedAudio = true, fixedDecay = true, fixedColors = true, fixedVectors = true;
        // Main wave modes 2, 3 and 5 dimmed by canvas size (MilkDrop on a power-of-two canvas, projectM) instead of
        // MilkDrop's default window-size canvas (FrameInput::waveWindowCanvas).
        bool dimmedWaveModes = false;
        // Over the camera backdrop and in the Syphon alpha: keyed like G-Force (black lets the camera through) or
        // solid. Presets in keying.json stay solid either way (Entry::noKey).
        bool key = true;
        // The tracked body painted into the presets' pictures (setBody): white | wave (the preset's main wave color)
        // | off.
        std::string body = "white";
        bool nanReset = true;  // milk::FrameInput::nanReset
    };
    // Starts the setup (Metal objects, the preset list) on a worker thread; nothing shows until a preset is asked for.
    MilkLayer(MTL::Device* device, Options opts);
    ~MilkLayer();  // waits for the workers
    MilkLayer(const MilkLayer&) = delete;
    MilkLayer& operator=(const MilkLayer&) = delete;

    // CommandType::MilkDrop (engine::validateMilkDrop has checked it). Returns a note for the log ("" = none).
    std::string command(const std::string& op, const std::string& arg, double t);

    // The beat grid for the next step (call before step()).
    struct Grid {
        bool on = false;        // a confident beat clock
        double beat = 0, bpm = 0, quantum = 4;
        bool phraseOn = false;  // the phrase clock runs
        double bar = 0, phrase = 0;  // running counts aligned to the phrase
        int barInPhrase = 0;         // 0 .. phrase bars - 1
        bool drop = false;      // a drop happened since the last step
    };
    void setGrid(const Grid& g);
    // The tracked body for the next step (call before step(); docs/body.md): the silhouette as reforce.Body.Burn and
    // this step's hand trail lines, painted into each shown preset's picture before it warps (Options::body). Masks
    // are borrowed for the step.
    void setBody(const render::MilkPipeline::BodyPaint& b) { body_ = b; }
    // One simulation step: takes finished loads, runs the shown presets' code and encodes their pictures.
    void step(MTL::CommandBuffer* cmd, double t, const audio::AudioFrame* audio);
    // The melt back to reforce while the layer fades out: MilkDrop's picture into `intensity` (reforce's trail
    // buffer that the next step flows; ScenePipeline::previousIntensity). Call once a step, after step().
    void meltInto(MTL::CommandBuffer* cmd, MTL::Texture* intensity);
    // Puts the layer over `output` (the colorized frame).
    void composite(MTL::CommandBuffer* cmd, MTL::Texture* output, bool trackAlpha);

    bool visible() const { return level_ > 0 || target_ > 0; }
    const Options& options() const { return opts_; }
    // The preset shown, below the presets folder ("" = none), and whether the layer is on.
    std::string shownPreset() const;
    bool on() const { return target_ > 0; }
    // The Director's MilkDrop stretches (Director::runMilk): on picks a random preset from Peter's passes only (and
    // Next / Random / Auto keep to them until off); off fades the layer out. A pick or Off by hand: see `directed`.
    void direct(bool on, double t);
    bool directed() const { return directed_ && target_ > 0; }
    int passes() const { return scanned_ ? mineCount_ : -1; }  // Peter's passes (-1 = not read yet)
    void fillState(engine::MilkState& s, double t) const;
    // Problems to log once (load failures, shaders that stayed fixed-function); cleared by the call.
    std::vector<std::string> takeLog();

private:
    struct Entry {
        std::string path;    // absolute
        std::string rel;     // below the presets folder, '/' separated, without ".milk"
        std::string verdict;  // the screening's ("" = not screened)
        std::string decision;  // Peter's: keep (passed) / reject (failed) / ""
        bool pickable = true;  // engine::milkPickable under opts_.pick
        bool noKey = false;    // solid over the camera (keying.json)
    };
    struct Loaded {
        std::size_t index = 0;
        std::unique_ptr<milk::Preset> preset;
        std::unique_ptr<render::MilkShaders> shaders;
        std::string problem;  // non-empty and no preset: the load failed
    };
    struct Deck {
        std::unique_ptr<render::MilkPipeline> pipe;
        MTL::Texture* out = nullptr;  // the composite at canvas size
        std::unique_ptr<milk::Preset> preset;
        std::unique_ptr<render::MilkShaders> shaders;
        std::size_t index = 0;
        double start = 0;
        int frame = 0;
        bool seedFromOutput = false;  // take reforce's frame in the next composite
    };
    struct Setup {
        std::unique_ptr<render::MilkPipeline> pipes[2];
        MTL::Texture* outs[2] = {nullptr, nullptr};
        std::unique_ptr<render::MilkMix> mix;
        std::string problem;
    };

    static std::vector<Entry> scan(const std::filesystem::path& dir);
    void request(std::size_t index);
    void applyPipeOptions();
    // The next pickable preset after (+1) or before (-1) `at` in folder order.
    std::size_t step(std::size_t at, int dir) const;
    bool pickable(std::size_t i) const { return directed_ ? presets_[i].decision == "keep" : presets_[i].pickable; }
    // Auto's interval: the setting, in a Director stretch too (off: one preset for the stretch; Peter 2026-12-17, in
    // place of his earlier every 30 s with Auto off).
    double autoSeconds() const { return opts_.autoSeconds; }
    void countPickable();  // screened_, mineCount_, each preset's pickable and pickableCount_
    void requestRandom();
    void requestStandby();  // a random preset loaded ahead for the next auto (or drop) switch
    std::optional<std::size_t> pickRandom();
    // The grid line `unit` (time / now: always) was crossed in this step.
    bool crossed(const std::string& unit) const;
    double crossfadeSeconds() const;
    void pollWorkers(double t);
    void adopt(MTL::CommandBuffer* cmd, Loaded&& l, double t, double fade);
    std::optional<std::size_t> find(const std::string& name) const;
    Deck* shown() { return decks_[cur_].preset ? &decks_[cur_] : nullptr; }
    const Deck* shownConst() const { return decks_[cur_].preset ? &decks_[cur_] : nullptr; }
    void runDeck(MTL::CommandBuffer* cmd, Deck& d, double t, double fps);
    void log(std::string s) { log_.push_back(std::move(s)); }

    MTL::Device* device_;
    Options opts_;
    std::future<Setup> setupJob_;
    std::future<std::vector<Entry>> scanJob_;
    std::future<Loaded> loadJob_;
    bool ready_ = false;  // setup done
    std::string setupProblem_;
    std::unique_ptr<render::MilkMix> mix_;
    Deck decks_[2];
    int cur_ = 0;                 // the shown deck (the incoming one while fading)
    double fadeStart_ = -1;       // crossfade start (sim time), -1 = none
    double fadeLen_ = 0;
    std::vector<Entry> presets_;
    bool scanned_ = false;
    bool screened_ = false;   // a screen.tsv was found
    int pickableCount_ = 0;
    int mineCount_ = 0;       // presets Peter passed
    bool directed_ = false;   // on for a Director stretch (direct)
    std::optional<std::size_t> queued_;   // waits for the worker (or the scan)
    std::string queuedName_;              // a play NAME before the scan finished
    std::optional<Loaded> readyLoad_;    // loaded, waiting for the crossfade to end or the switch's line
    bool queuedStandby_ = false, loadStandby_ = false, readyStandby_ = false;  // ... a standby (auto) pick
    bool queuedQuick_ = false, loadQuick_ = false, readyQuick_ = false;        // ... a review pick (no wait)
    Grid grid_, gridPrev_;
    render::MilkPipeline::BodyPaint body_;
    bool gridValid_ = false;
    bool meltInDone_ = false;
    double stepDt_ = 1.0 / 60.0;  // reforce's picture went into the preset's feedback in this step
    std::size_t loadingIndex_ = 0;
    bool loadingNow_ = false;
    double level_ = 0, target_ = 0;       // on/off envelope
    double lastT_ = -1;
    double clockStart_ = -1;  // the layer's first frame (MilkDrop's clock: Options::presetClock off)
    int clockFrame_ = 0;
    double nextAuto_ = -1;
    std::uint64_t rng_;
    milk::MilkAudio audio_;
    milk::FrameOut out_;
    std::string problem_;
    double cpuMs_ = 0, encodeMs_ = 0;
    std::vector<std::string> log_;
};

}  // namespace reforce::app
