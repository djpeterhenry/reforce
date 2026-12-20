// Visualizer: the frame (step, colorize), scene compiling and prefetch, Look, status, Syphon alpha and lights.
// The layers live in Visualizer<Area>.cpp; helpers shared between them in VisualizerInternal.hpp.
#include "app/Visualizer.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <thread>

#include <pthread.h>

#include "audio/Analyzer.hpp"
#include "engine/DanceClips.hpp"
#include "engine/MediaOptions.hpp"
#include "engine/Log.hpp"
#include "engine/Perf.hpp"
#include "lights/LightsOutput.hpp"
#include "render/ImageFiles.hpp"
#include "render/LightsCapture.hpp"
#include "scene/SceneConfig.hpp"
#include "scene/SceneFile.hpp"

#include "app/VisualizerInternal.hpp"

namespace reforce::app {
using engine::Layer;
using namespace visdetail;

// Our own simple configs (scene-format §5), not G-Force content.
const char* const kBuiltinFlowField = R"CFG(Aspc=1 srcR=".985 * r" srcT="theta + .012")CFG";
const char* const kBuiltinWaveShape =
    R"CFG(Aspc=0 ConB=1 X0="2 * s - 1" Y0=".45 * mag( s )" Pen="1" LWdt="1.5")CFG";
const char* const kBuiltinColorMap = R"CFG(H=".62 + .25 * i" S="1 - .6 * i" V="i ^ .8")CFG";

// ---------------------------------------------------------------- setup

Visualizer::Visualizer(MTL::Device* device, const VisualizerOptions& opts)
    : opts_(opts),
      pipeline_(std::make_unique<render::ScenePipeline>(device, opts.width, opts.height, opts.pipeline)),
      mapFn_(opts.prefs.mapFunction),
      cache_(std::make_unique<ConfigCache>(opts.syncBuilds ? 0 : 2)),
      evalPool_(std::make_unique<scene::WorkerPool>(opts.evalThreads)) {
    fileJobs_ = std::make_unique<engine::FileJobs>(opts.syncBuilds);
    particles_.setPool(evalPool_.get());
    {
        sync::PhraseConfig pc;
        pc.bars = opts.prefs.phraseBars;
        pc.autoAlign = opts.prefs.phraseAutoAlign;
        phrase_.setConfig(pc);
        deckStartsOn_ = opts.prefs.phraseDeckStarts;
        sync::DeckStartsConfig dc;
        dc.faderUp = opts.prefs.phraseFaderUp;
        deckStarts_.setConfig(dc);
        kickZoom_ = opts.prefs.kickZoom;
        kickRotateDeg_ = opts.prefs.kickRotate;
        kickDecayMs_ = opts.prefs.kickDecayMs;
        nowPlayingOn_ = opts.prefs.nowPlaying;
        nowPlayingSize_ = opts.prefs.nowPlayingSize;
        nowPlayingCorner_ = opts.prefs.nowPlayingCorner;
        npShadow_.strength = opts.prefs.nowPlayingShadow;
        npShadow_.from = opts.prefs.nowPlayingShadowFrom;
        sync::NowPlayingConfig nc;
        nc.switchSeconds = opts.prefs.nowPlayingSwitch;
        nowPlaying_.setConfig(nc);
        lyricsOn_ = opts.prefs.lyrics;
        lyricsSize_ = opts.prefs.lyricsSize;
        lyricsPosition_ = opts.prefs.lyricsPosition;
        lyricsOffsetMs_ = opts.prefs.lyricsOffsetMs;
        lyricsReviewedOnly_ = opts.prefs.lyricsReviewedOnly;
        sayStyle_ = engine::say::parseStyle(opts.prefs.sayStyle).value_or(engine::say::Style::Big);
        sayTime_ = opts.prefs.sayTime;
        saySize_ = opts.prefs.saySize;
    }
    {
        const render::ScenePipelineOptions& po = opts.pipeline;
        engine::LookValues cur = engine::lookFromSettings(opts.prefs);
        cur[engine::LookKey::ThinLines] = po.thinLines == render::ThinLines::GForce ? "gforce" : "smooth";
        cur[engine::LookKey::Intensity] = po.format == render::IntensityFormat::Half16 ? "hq" : "gforce";
        static const char* const kRounding[] = {"nearest", "floor", "point", "fixed16", "fixed256"};
        cur[engine::LookKey::FlowRounding] = kRounding[std::clamp(int(po.flowRounding), 0, 4)];
        cur[engine::LookKey::Antialias] = po.antialias ? "on" : "off";
        cur[engine::LookKey::LineEdges] = po.colorEdges ? "color" : "gforce";
        cur[engine::LookKey::Supersample] = opts.supersample > 1 ? "2x" : "1x";
        look_ = engine::LookControl(cur, engine::lookFromSettings(opts.prefs));
        opts_.prefs.flowPrecision = cur[engine::LookKey::FlowPrecision];
    }
    // Live A/B of reforce.Intensity: the other format's pipelines compile on a
    // worker now, so the first switch does not stall a frame.
    if (!opts.syncBuilds) pipeline_->prewarmOtherFormat();
    {
        render::SolidPipelineOptions so;
        // One target more than MaxLive: a replaced solid fades out under the one replacing it.
        so.maxLive = opts.prefs.objectMaxLive + 1;
        so.msaa = opts.prefs.solidMsaa;
        so.tileSize = opts.prefs.solidTileSize;
        try {
            solids_ = std::make_unique<render::SolidPipeline>(*pipeline_, so);
        } catch (const std::exception& e) {
            rlog("[reforce] 3D solids unavailable: %s\n", e.what());
        }
        if (solids_) {
            try {
                jigsaws_ = std::make_unique<render::JigsawPipeline>(pipeline_->device(), pipeline_->width(),
                                                                    pipeline_->height());
                jigsawDraws_.reserve(4);
            } catch (const std::exception& e) {
                rlog("[reforce] jigsaw unavailable: %s\n", e.what());
            }
            try {
                models_ = std::make_unique<render::ModelPipeline>(*solids_);
                modelLoader_ = std::make_unique<ModelLoader>(*models_, opts.prefs.modelMaxTexture, opts.prefs.modelCache);
                preloadModels();
            } catch (const std::exception& e) {
                rlog("[reforce] 3D models unavailable: %s\n", e.what());
                models_.reset();
            }
            try {
                rain_ = std::make_unique<render::RainPipeline>(*solids_);
            } catch (const std::exception& e) {
                rlog("[reforce] rain unavailable: %s\n", e.what());
                rain_.reset();
            }
            try {
                hanoi_ = std::make_unique<render::HanoiPipeline>(*solids_);
            } catch (const std::exception& e) {
                rlog("[reforce] the Tower of Hanoi is unavailable: %s\n", e.what());
                hanoi_.reset();
            }
            try {
                soap_ = std::make_unique<render::BubblePipeline>(*solids_);
                soapDraws_.reserve(4);
            } catch (const std::exception& e) {
                rlog("[reforce] bubbles unavailable: %s\n", e.what());
                soap_.reset();
            }
            try {
                shatter_ = std::make_unique<render::ShatterPipeline>(pipeline_->device(), pipeline_->width(),
                                                                     pipeline_->height());
                shatterDraws_.reserve(2);
            } catch (const std::exception& e) {
                rlog("[reforce] shatter unavailable: %s\n", e.what());
                shatter_.reset();
            }
            try {
                kaleido_ = std::make_unique<render::KaleidoPipeline>(pipeline_->device(), pipeline_->width(),
                                                                     pipeline_->height());
                kaleidoDraws_.reserve(4);
            } catch (const std::exception& e) {
                rlog("[reforce] the kaleidoscope is unavailable: %s\n", e.what());
                kaleido_.reset();
            }
            try {
                terrain_ = std::make_unique<render::TerrainPipeline>(*solids_);
                terrainDraws_.reserve(4);
            } catch (const std::exception& e) {
                rlog("[reforce] the terrain is unavailable: %s\n", e.what());
                terrain_.reset();
            }
            try {
                fractals_ = std::make_unique<render::FractalPipeline>(*solids_);
            } catch (const std::exception& e) {
                rlog("[reforce] fractal zooms unavailable: %s\n", e.what());
                fractals_.reset();
            }
        }
        try {
            render::FieldPipelineOptions fo;
            fo.maxLive = std::max(1, opts.prefs.objectMaxLive) + 1;  // + 1: see the solids
            fields_ = std::make_unique<render::FieldPipeline>(*pipeline_, fo);
        } catch (const std::exception& e) {
            rlog("[reforce] Julia / Mandelbrot sets unavailable: %s\n", e.what());
        }
        try {
            text_ = std::make_unique<render::TextOverlay>(pipeline_->device());
            lyricsText_ = std::make_unique<render::TextOverlay>(pipeline_->device(), kLyricSlots);
            sayText_ = std::make_unique<render::TextOverlay>(pipeline_->device(), 2);
            qrText_ = std::make_unique<render::TextOverlay>(pipeline_->device(), 1);
        } catch (const std::exception& e) {
            rlog("[reforce] now playing text unavailable: %s\n", e.what());
        }
        try {
            heartMeterPipe_ = std::make_unique<render::HeartMeterPipeline>(pipeline_->device());
        } catch (const std::exception& e) {
            rlog("[reforce] heart meter unavailable: %s\n", e.what());
        }
        try {
            tags_ = std::make_unique<render::TextOverlay>(pipeline_->device(), kMaxNameTags);
            bubbles_ = std::make_unique<render::TextOverlay>(pipeline_->device(), kMaxNameTags);
        } catch (const std::exception& e) {
            rlog("[reforce] dancer name tags unavailable: %s\n", e.what());
        }
        try {
            render::DancerPipelineOptions dop;
            dop.msaa = opts.prefs.dancerMsaa;
            dancers_ = std::make_unique<render::DancerPipeline>(pipeline_->device(), opts.width, opts.height, dop);
        } catch (const std::exception& e) {
            rlog("[reforce] dancers unavailable: %s\n", e.what());
        }
        // The guests' hearts in the camera drone's picture (sized to its view).
        if (dancers_ && soap_ && dancers_->droneView()) {
            try {
                droneSoap_ = std::make_unique<render::BubblePipeline>(pipeline_->device(),
                                                                      uint32_t(dancers_->droneView()->width()),
                                                                      uint32_t(dancers_->droneView()->height()));
                if (dancers_->droneFullView())
                    droneSoapFull_ = std::make_unique<render::BubblePipeline>(
                        pipeline_->device(), uint32_t(dancers_->droneFullView()->width()),
                        uint32_t(dancers_->droneFullView()->height()));
            } catch (const std::exception& e) {
                rlog("[reforce] hearts in the drone's view unavailable: %s\n", e.what());
            }
        }
        danceFloor_ = opts.prefs.dancerFloor;
        guestsOn_ = opts.prefs.guestsEnabled;
        guestsUrl_ = opts.prefs.guestsUrl;
        guestsKey_ = opts.prefs.guestsKey;
        guestsMinutes_ = opts.prefs.guestsMinutes;
        heartStyle_ = opts.prefs.guestsHeartStyle;
        heartMeterOn_ = opts.prefs.guestsHeartMeter;
        guestQr_ = opts.prefs.guestsQr;
        heartMeterShow_ = engine::heartmeter::parseDisplay(opts.prefs.guestsHeartMeterShow).value_or(heartMeterShow_);
        heartMeter_.setNeed(opts.prefs.guestsHeartMeterNeed);
        heartMeterBrings_ = engine::heartmeter::parseBrings(opts.prefs.guestsHeartMeterReward).value_or(heartMeterBrings_);
        setGuestsBlocked(opts.prefs.guestsBlocked);
        {
            // Every guest's latest dancer, to bring back by hand later (Dancers card: Past guests). Read even without
            // the network (a test copy can bring them on); written only when a guest checks in.
            const std::string settings = engine::defaultSettingsPath();
            guestBook_ = std::make_unique<web::GuestBook>(settings.substr(0, settings.find_last_of('/') + 1) + "Guests");
            guestBook_->setFileJobs(fileJobs_.get(), [](const std::string& err) {
                rlog("[reforce] guest not saved: %s\n", err.c_str());
            });
            // Guests' hearts, earlier nights too (the favorites bar's ♥ list; sync/LiveMarks).
            heartLogPath_ = settings.substr(0, settings.find_last_of('/') + 1) + "Guests/hearts.jsonl";
            heartLog_ = sync::readHeartLog(heartLogPath_, 1500);
        }
        if (!opts.guestsTestUrl.empty()) {
            // A test service (--guests-url): its own, remembering nothing between runs.
            guestsTest_ = true;
            guestsOn_ = true;
            guestsUrl_ = opts.guestsTestUrl;
            guestsKey_ = opts.guestsTestKey;
            guestFeed_ = std::make_unique<web::GuestFeed>("");
            guestFeed_->configure(guestsOn_, guestsUrl_, 1.0, guestsKey_);
            rlog("[reforce] stream guests from the test service %s (nothing saved)\n", guestsUrl_.c_str());
        } else if (opts.network) {
            // Remembers which check-ins were handed over (next to settings.json): a restart never repeats them.
            const std::string settings = engine::defaultSettingsPath();
            guestFeed_ = std::make_unique<web::GuestFeed>(settings.substr(0, settings.find_last_of('/') + 1) +
                                                          "guests-seen.txt");
            floorPath_ = settings.substr(0, settings.find_last_of('/') + 1) + "guests-floor.txt";
            guestFeed_->configure(guestsOn_, guestsUrl_, 1.0, guestsKey_);
        }
        danceRandom_ = opts.prefs.dancerRandomStyles;
        danceLighting_ = opts.prefs.dancerLighting;
        danceReflection_ = opts.prefs.dancerReflection;
        danceOutline_ = opts.prefs.dancerOutline;
        danceHeight_ = opts.prefs.dancerHeight;
        danceHuman_ = opts.prefs.dancerHuman;
        danceMocap_ = opts.prefs.dancerMocap;
        danceHair_ = opts.prefs.dancerHair;
        danceLongHair_ = opts.prefs.dancerLongHair;
        danceMaxLive_ = opts.prefs.dancerMaxLive;
        floorVibes_ = engine::FloorVibeScheduler(std::uint32_t(opts.seed) ^ 0x5eed7u);
        floorVibes_.setHoldBars(opts.prefs.dancerFloorHold);
        floorVibes_.setAllowed(engine::parseFloorVibeList(opts.prefs.dancerFloorVibes).value_or(engine::kAllFloorVibes));
        floorVibes_.setMusicEvents(opts.prefs.dancerFloorMusic);
        danceFloorLights_ = opts.prefs.dancerFloorLights;
        ballColor_ = opts.prefs.dancerBallColor;
        dropLooks_ = engine::stagefx::parseDropLooks(opts.prefs.dancerDropLooks).value_or(engine::stagefx::kDefaultDropLooks);
        dropFlames_ = engine::stagefx::parseDropFlames(opts.prefs.dancerDropFlames).value_or(engine::stagefx::DropFlames::Off);
        laserColor_ = opts.prefs.dancerLaserColor;
        prismPref_ = opts.prefs.dancerPrism;
        rig_.setShape(engine::stagefx::parseRigShape(opts.prefs.dancerRigShape).value_or(engine::stagefx::RigShape::Halo));
        rigColor_ = opts.prefs.dancerRigColor;
        rig_.setHold(opts.prefs.dancerRigHold);
        fogPref_ = opts.prefs.dancerFog;
        snowPref_ = opts.prefs.dancerSnow;
        toonFlatsDir_ = opts.prefs.dancerToonFlatsDir;
        snowRate_ = opts.prefs.dancerSnowRate;
        snowDepth_ = opts.prefs.dancerSnowDepth;
        dancerTestsPending_ = opts.dancerTests;
        // Test hook (--solid-test): one target slot each, up to reforce.Object.MaxLive + 1.
        for (const auto& spec : opts.solidTests) {
            if (!solids_ || int(solidTests_.size()) >= solids_->maxLive()) {
                rlog("[reforce] solid test \"%s\" skipped: no free solid slot (reforce.Object.MaxLive + 1)\n",
                     spec.text.c_str());
                continue;
            }
            solidTests_.push_back({spec, int(solidTests_.size())});
        }
    }
    lineStyle_.scale = opts.prefs.lineWidthScale;
    lineStyle_.offset = opts.prefs.lineWidthOffset;
    lineStyle_.autoScale = opts.prefs.autoLineScale;
    lineStyle_.sizeMode = opts.prefs.lineScale == "frame" ? engine::LineScaleMode::Frame : engine::LineScaleMode::GForce;
    spriteLayering_ = engine::parseSpriteLayering(opts.prefs.spriteLayering).value_or(engine::SpriteLayering::GForce);
    spriteTrails_ = std::clamp(opts.prefs.spriteTrails, 0.0, 1.0);
    spriteIgnoreAlpha_ = opts.prefs.spriteAlpha == "ignore";
    movieColorOver_ = opts.prefs.movieSpriteColor == "over";
    syphonAlpha_ = opts.prefs.syphonAlpha;
    syphonPremultiplied_ = opts.prefs.syphonAlphaPremultiplied;
    windowVisualsOnly_ = opts.prefs.windowVisualsOnly;
    lights_ = opts.prefs.lights;
    if (!opts.lightsConfig.empty()) {
        lightsOut_ = std::make_shared<lights::LightsOutput>(opts.lightsConfig);
        applyLightsSettings();
    }
    keySimilarity_ = opts.prefs.syphonKeySimilarity;
    keySmoothness_ = opts.prefs.syphonKeySmoothness;
    bdMirror_ = opts.prefs.backdropMirror;
    bdFit_ = engine::parseVideoFit(opts.prefs.backdropFit).value_or(engine::VideoFit::Cover);
    bdOpacity_ = std::clamp(opts.prefs.backdropOpacity, 0.0, 1.0);
    body_ = opts.prefs.body;
    if (opts.prefs.movieSpriteColor != "over" && opts.prefs.movieSpriteColor != "off")
        rlog("[reforce] reforce.MovieSprite.Color \"%s\": expected off or over (using off)\n",
             opts.prefs.movieSpriteColor.c_str());
    setSpriteMix(false, opts.prefs.spriteMix);
    setSpriteMix(true, opts.prefs.movieSpriteMix);
    if (opts.prefs.spriteAlpha != "ignore" && opts.prefs.spriteAlpha != "black")
        rlog("[reforce] reforce.SpriteAlpha \"%s\": expected black or ignore (using black)\n", opts.prefs.spriteAlpha.c_str());
    if (!mapFn_.error().empty())
        rlog("[reforce] ColorMap.MapFunction \"%s\": %s (using i)\n", mapFn_.source().c_str(),
                     mapFn_.error().c_str());
    // Until a ColorMap loads: grayscale.
    for (int k = 0; k < engine::kPaletteSize; ++k) {
        const float v = float(k) / 255.f;
        palette_[std::size_t(k)] = {v, v, v, 1.f};
    }
    palCur_ = palette_;
    ffCur_ = std::make_shared<GpuField>(GpuField{pipeline_->currentField(), 0, false});
    videoParams_ = opts.prefs.videoLayer;
    {
        std::vector<std::string> errs;
        videoLoopRules_ = engine::parseExcludeList(opts.prefs.videoLoopList, &errs);
        for (const auto& e : errs) rlog("[reforce] reforce.Video.Loop: %s (ignored)\n", e.c_str());
    }
    try {
        videoMips_ = std::make_unique<render::VideoMips>(device);
    } catch (const std::exception& e) {
        rlog("[reforce] video mips unavailable (%s): minified video is sampled bilinearly\n", e.what());
    }
}

Visualizer::~Visualizer() {
    if (probe_) std::fclose(probe_);
    shutdownLights();
    releaseBodyMasks();
    cancelBuild(preload_);
    cancelPending();
    // std::async futures (incl. the retired ones) join in their destructors.
}

scene::Environment Visualizer::environment(double t) const {
    scene::Environment env;
    env.width = opts_.width;
    env.height = opts_.height;
    env.numFftBins = opts_.prefs.fftNumBins;
    env.numSampleBins = opts_.prefs.pcmNumBins;
    env.particleDuration = opts_.prefs.particle.duration > 0 ? opts_.prefs.particle.duration : 25.0;
    env.seed = opts_.seed;
    env.loadTime = t;
    env.flowFloat32 = opts_.prefs.flowPrecision == "float32";
    return env;
}

engine::FlowFieldBuildOptions Visualizer::buildOptions() const {
    engine::FlowFieldBuildOptions bo;
    bo.width = int(opts_.width);
    bo.height = int(opts_.height);
    // Leave two cores for the render and present threads (Phase 5D); the
    // result does not depend on the thread count.
    const int hw = int(std::thread::hardware_concurrency());
    bo.threads = opts_.fieldThreads > 0 ? opts_.fieldThreads : std::max(1, hw - 2);
    return bo;
}

std::shared_ptr<const scene::CompiledConfig> Visualizer::compileText(const std::string& text,
                                                                     const std::string& label, scene::SceneType type) const {
    scene::SceneFile file = scene::parseSceneText(text, label);
    auto cfg = std::make_shared<scene::CompiledConfig>(scene::compileConfig(file, type));
    const auto errors = cfg->diags.errorCount();
    if (errors) {
        rlog("[reforce] %s: %zu error(s), %zu warning(s)\n", label.c_str(), errors,
                     cfg->diags.warningCount());
        for (const auto& d : cfg->diags.items())
            if (d.severity == expr::Severity::Error)
                rlog("  line %d %s: %s\n", d.line, d.key.c_str(), d.message.c_str());
    }
    return cfg;
}

std::shared_ptr<const scene::CompiledConfig> Visualizer::compileFile(const std::filesystem::path& path,
                                                                     scene::SceneType type) {
    const std::string key = "cfg|" + std::to_string(int(type)) + "|" + path.string();
    std::function<std::shared_ptr<const scene::CompiledConfig>()> make =
        [this, path, type]() -> std::shared_ptr<const scene::CompiledConfig> {
        std::string text;
        if (!readFile(path, text)) {
            rlog("[reforce] cannot read %s\n", path.string().c_str());
            return nullptr;
        }
        return compileText(text, path.string(), type);
    };
    return cache_->get<scene::CompiledConfig>(key, make);
}

std::shared_ptr<const engine::Palette> Visualizer::pngPalette(const std::filesystem::path& path) {
    std::function<std::shared_ptr<const engine::Palette>()> make = [path]() -> std::shared_ptr<const engine::Palette> {
        render::ImageRgba8 img;
        if (!render::loadImageRgba8(path.string(), img) || img.width <= 0) return nullptr;
        // N x 1 strip; for taller images use the first row.
        return std::make_shared<engine::Palette>(engine::paletteFromStrip(img.rgba.data(), img.width));
    };
    return cache_->get<engine::Palette>("png|" + path.string(), make);
}

void Visualizer::prefetchConfig(const std::filesystem::path& path, scene::SceneType type, bool front) {
    if (!cache_->background()) return;
    if (type == scene::SceneType::Sprite) {
        cache_->prefetch("sprite|" + path.string(), [this, path]() -> ConfigCache::Value {
            auto p = makeSpriteParams(path);
            return p ? std::make_shared<const SpriteParams>(std::move(*p)) : nullptr;
        }, front);
        return;
    }
    if (type == scene::SceneType::ColorMap && lowerExt(path) == ".png") {
        cache_->prefetch("png|" + path.string(), [path]() -> ConfigCache::Value {
            render::ImageRgba8 img;
            if (!render::loadImageRgba8(path.string(), img) || img.width <= 0) return nullptr;
            return std::make_shared<const engine::Palette>(engine::paletteFromStrip(img.rgba.data(), img.width));
        }, front);
        return;
    }
    const std::string key = "cfg|" + std::to_string(int(type)) + "|" + path.string();
    cache_->prefetch(key, [this, path, type]() -> ConfigCache::Value {
        std::string text;
        if (!readFile(path, text)) {
            rlog("[reforce] cannot read %s\n", path.string().c_str());
            return nullptr;
        }
        return compileText(text, path.string(), type);
    }, front);
}

// ---------------------------------------------------------------- controls / status

bool Visualizer::setCrossfader(Layer layer, std::optional<double> w, double t) {
    engine::TransitionClock* clock = nullptr;
    if (layer == Layer::WaveShape && wsTo_) clock = &wsClock_;
    if (layer == Layer::ColorMap && cmTo_) clock = &cmClock_;
    if (layer == Layer::FlowField) {
        if (ffTrans_) clock = &ffTrans_->clock;
        else if (ffPending_) {
            ffPendingHold_ = w;
            return true;
        }
    }
    if (!clock) return false;
    if (w) clock->hold(*w);
    else clock->release(t);
    return true;
}

bool Visualizer::busy(Layer layer) const {
    switch (layer) {
        case Layer::WaveShape: return wsTo_ != nullptr;
        case Layer::ColorMap: return cmTo_ != nullptr;
        case Layer::FlowField: return ffTrans_.has_value() || ffPending_.has_value();
        default: return false;
    }
}

// ---------------------------------------------------------------- Look

void Visualizer::applyLook(unsigned changed, std::string& note) {
    using engine::LookKey;
    const engine::LookValues& v = look_.current();
    auto has = [&](LookKey k) { return (changed & (1u << int(k))) != 0; };
    if (has(LookKey::ThinLines))
        pipeline_->setThinLines(v[LookKey::ThinLines] == "gforce" ? render::ThinLines::GForce : render::ThinLines::Smooth);
    if (has(LookKey::FlowRounding)) {
        const std::string& r = v[LookKey::FlowRounding];
        pipeline_->setFlowRounding(r == "nearest"    ? render::FlowRounding::Nearest
                                   : r == "point"    ? render::FlowRounding::PointFloor
                                   : r == "floor"    ? render::FlowRounding::Floor
                                   : r == "fixed256" ? render::FlowRounding::Fixed256Floor
                                                     : render::FlowRounding::Fixed16Floor);
    }
    if (has(LookKey::Antialias)) pipeline_->setAntialias(v[LookKey::Antialias] == "on");
    if (has(LookKey::LineScale))
        lineStyle_.sizeMode = v[LookKey::LineScale] == "frame" ? engine::LineScaleMode::Frame : engine::LineScaleMode::GForce;
    if (has(LookKey::SpriteLayering))
        spriteLayering_ = engine::parseSpriteLayering(v[LookKey::SpriteLayering]).value_or(engine::SpriteLayering::GForce);
    if (has(LookKey::Intensity)) {
        perf::tag(perf::TagCommand);
        pipeline_->setIntensityFormat(v[LookKey::Intensity] == "hq" ? render::IntensityFormat::Half16
                                                                    : render::IntensityFormat::GForce8);
    }
    if (has(LookKey::LineEdges)) pipeline_->setColorEdges(v[LookKey::LineEdges] == "color");
    if (has(LookKey::Supersample))
        note = ": Supersample " + v[LookKey::Supersample] + " applies the next time reforce starts (Save as default to keep "
               "it; now running at " + std::string(opts_.supersample > 1 ? "2x" : "1x") + ")";
    if (has(LookKey::FlowPrecision)) {
        opts_.prefs.flowPrecision = v[LookKey::FlowPrecision];
        // A preloaded field was built with the old precision: drop it, so the
        // next switch builds with the new one.
        cancelBuild(preload_);
        preloadLabel_.clear();
        note = ": FlowPrecision applies from the next FlowField build";
    }
}

MilkLayer::Options Visualizer::milkOptions() const {
    const engine::Settings& p = opts_.prefs;
    MilkLayer::Options o;
    const char* home = std::getenv("HOME");
    const std::filesystem::path base = std::filesystem::path(home ? home : "") / "reforce" / "milkdrop";
    o.presetsDir = p.milkFolder.empty() ? base : std::filesystem::path(p.milkFolder);
    o.texturesDir = o.presetsDir / "textures";
    const int ss = std::max(1, opts_.supersample);
    o.width = std::max(16u, opts_.width / std::uint32_t(ss));
    o.height = std::max(16u, opts_.height / std::uint32_t(ss));
    o.seed = opts_.seed;
    o.opacity = p.milkOpacity;
    o.fade = p.milkFade;
    o.autoSeconds = p.milkAuto;
    o.sync = p.milkSync;
    o.manualSync = p.milkManualSync;
    o.fadeBeats = p.milkFadeBeats;
    o.dropSwitch = p.milkOnDrop == "switch";
    o.melt = p.milkTransition == "melt";
    o.key = p.milkKey == "on";
    o.body = p.milkBody;
    o.pick = p.milkPick;
    o.presetClock = p.milkClock == "preset";
    o.fullHue = p.milkHue == "full";
    o.halfPixel = p.milkHalfPixel;
    o.flatBlur = p.milkBlurRange == "flat";
    o.highPrecision = p.milkPrecision == "16bit";
    o.projectMWaveAlpha = p.milkWaveAlpha == "projectm";
    o.projectMNoise = p.milkNoiseVolume == "projectm";
    o.projectMWrap = p.milkWrap == "projectm";
    o.projectMDots = p.milkDots == "projectm";
    o.projectMVectors = p.milkVectors == "projectm";
    o.fixedVectors = p.milkVectors == "fixed";
    o.dimmedWaveModes = p.milkWaveModes == "dimmed";
    o.projectMAudio = p.milkAudio == "projectm";
    o.fixedAudio = p.milkAudio == "fixed";
    o.fixedDecay = p.milkDecay == "fixed";
    o.fixedColors = p.milkColors == "fixed";
    o.projectMCode = p.milkCode == "projectm";
    o.nanReset = p.milkNanReset;
    o.projectMDecay = p.milkDecay == "projectm";
    o.projectMMesh = p.milkMesh == "projectm";
    o.projectMEdges = p.milkEdges == "projectm";
    o.projectMWaves = p.milkWaves == "projectm";
    o.projectMColors = p.milkColors == "projectm";
    o.projectMVol = p.milkVol == "projectm";
    o.exactMath = p.milkMath == "exact";
    return o;
}

std::string Visualizer::handleMilkDrop(const engine::Command& c, double t) {
    if (c.text == "precision" || c.text == "math") {  // the images' format or the shaders' math: the layer is made
                                                     // again, the preset kept
        MilkLayer::Options o = milk_ ? milk_->options() : milkOptions();
        if (c.text == "precision") {
            o.highPrecision = c.arg == "16bit";
            opts_.prefs.milkPrecision = o.highPrecision ? "16bit" : "8bit";
        } else {
            o.exactMath = c.arg == "exact";
            opts_.prefs.milkMath = o.exactMath ? "exact" : "fast";
        }
        if (!milk_ || (milk_->options().highPrecision == o.highPrecision && milk_->options().exactMath == o.exactMath))
            return {};
        const std::string shown = milk_->shownPreset();
        const bool on = milk_->on();
        milk_ = std::make_unique<MilkLayer>(pipeline_->device(), o);
        if (on && !shown.empty()) milk_->command("play", shown, t);
        return {};
    }
    if (!milk_) {
        // Settings before the layer is made: kept for when it is (no Metal objects, no preset list yet).
        engine::Settings& p = opts_.prefs;
        const double v = std::strtod(c.arg.c_str(), nullptr);
        if (c.text == "off" || c.text == "rescan" || c.text == "decide") return {};
        if (c.text == "opacity") { p.milkOpacity = v; return {}; }
        if (c.text == "fade") { p.milkFade = v; return {}; }
        if (c.text == "auto") { p.milkAuto = v; return {}; }
        if (c.text == "sync") { p.milkSync = c.arg; return {}; }
        if (c.text == "manualsync") { p.milkManualSync = c.arg; return {}; }
        if (c.text == "fadebeats") { p.milkFadeBeats = v; return {}; }
        if (c.text == "ondrop") { p.milkOnDrop = c.arg; return {}; }
        if (c.text == "transition") { p.milkTransition = c.arg; return {}; }
        if (c.text == "key") { p.milkKey = c.arg; return {}; }
        if (c.text == "body") { p.milkBody = c.arg; return {}; }
        if (c.text == "keying") return {};  // the layer's scan reads keying.json
        if (c.text == "pick") { p.milkPick = c.arg; return {}; }
        if (c.text == "clock") { p.milkClock = c.arg; return {}; }
        if (c.text == "hue") { p.milkHue = c.arg; return {}; }
        if (c.text == "halfpixel") { p.milkHalfPixel = c.arg == "on"; return {}; }
        if (c.text == "blurrange") { p.milkBlurRange = c.arg; return {}; }
        if (c.text == "wavealpha") { p.milkWaveAlpha = c.arg; return {}; }
        if (c.text == "noisevol") { p.milkNoiseVolume = c.arg; return {}; }
        if (c.text == "wrap") { p.milkWrap = c.arg; return {}; }
        if (c.text == "dots") { p.milkDots = c.arg; return {}; }
        if (c.text == "vectors") { p.milkVectors = c.arg; return {}; }
        if (c.text == "wavemodes") { p.milkWaveModes = c.arg; return {}; }
        if (c.text == "audio") { p.milkAudio = c.arg; return {}; }
        if (c.text == "code") { p.milkCode = c.arg; return {}; }
        if (c.text == "nanreset") { p.milkNanReset = c.arg == "on"; return {}; }
        if (c.text == "decay") { p.milkDecay = c.arg; return {}; }
        if (c.text == "mesh") { p.milkMesh = c.arg; return {}; }
        if (c.text == "edges") { p.milkEdges = c.arg; return {}; }
        if (c.text == "waves") { p.milkWaves = c.arg; return {}; }
        if (c.text == "colors") { p.milkColors = c.arg; return {}; }
        if (c.text == "vol") { p.milkVol = c.arg; return {}; }
        milk_ = std::make_unique<MilkLayer>(pipeline_->device(), milkOptions());
    }
    const std::string note = milk_->command(c.text, c.arg, t);
    return note.empty() ? std::string() : " (" + note + ")";
}

void Visualizer::milkPrepare() {
    if (!milk_) milk_ = std::make_unique<MilkLayer>(pipeline_->device(), milkOptions());
}

void Visualizer::milkState(engine::MilkState& s, double t) const {
    if (milk_) {
        milk_->fillState(s, t);
        return;
    }
    // Not made yet: the settings it will start with.
    const MilkLayer::Options o = milkOptions();
    s = engine::MilkState{};
    s.opacity = o.opacity;
    s.fade = o.fade;
    s.autoSeconds = o.autoSeconds;
    s.sync = o.sync;
    s.manualSync = o.manualSync;
    s.fadeBeats = o.fadeBeats;
    s.onDrop = o.dropSwitch ? "switch" : "none";
    s.transition = o.melt ? "melt" : "fade";
    s.key = o.key ? "on" : "off";
    s.body = o.body;
    s.pick = o.pick;
    s.clock = o.presetClock ? "preset" : "global";
    s.hue = o.fullHue ? "full" : "fshader";
    s.halfPixel = o.halfPixel;
    s.blurRange = o.flatBlur ? "flat" : "spread";
    s.precision = o.highPrecision ? "16bit" : "8bit";
    s.waveAlpha = o.projectMWaveAlpha ? "projectm" : "milkdrop";
    s.math = o.exactMath ? "exact" : "fast";
    s.noiseVolume = o.projectMNoise ? "projectm" : "milkdrop";
    s.wrap = o.projectMWrap ? "projectm" : "milkdrop";
    s.dots = o.projectMDots ? "projectm" : "milkdrop";
    s.vectors = o.projectMVectors ? "projectm" : o.fixedVectors ? "fixed" : "milkdrop";
    s.waveModes = o.dimmedWaveModes ? "dimmed" : "bright";
    s.audio = o.projectMAudio ? "projectm" : o.fixedAudio ? "fixed" : "milkdrop";
    s.code = o.projectMCode ? "projectm" : "milkdrop";
    s.nanReset = o.nanReset;
    s.decay = o.projectMDecay ? "projectm" : o.fixedDecay ? "fixed" : "milkdrop";
    s.mesh = o.projectMMesh ? "projectm" : "milkdrop";
    s.edges = o.projectMEdges ? "projectm" : "milkdrop";
    s.waves = o.projectMWaves ? "projectm" : "milkdrop";
    s.colors = o.projectMColors ? "projectm" : o.fixedColors ? "fixed" : "milkdrop";
    s.vol = o.projectMVol ? "projectm" : "milkdrop";
    s.dir = o.presetsDir.string();
}

std::string Visualizer::handleLook(const engine::Command& c) {
    if (auto e = engine::validateLook(c); !e.empty()) return ": " + e;
    std::string note;
    unsigned changed = 0;
    if (c.text == "ab") {
        changed = look_.toggleAB();
        note = std::string(": slot ") + look_.state().slot;
    } else if (c.text == "preset") {
        changed = look_.preset(*engine::lookPreset(c.arg));
    } else if (c.text == "reset") {
        changed = look_.resetToSaved(c.arg.empty() || c.arg == "all" ? std::nullopt : engine::parseLookKey(c.arg));
    } else if (c.text == "save") {
        return ": saving goes through the web UI (POST /api/command on the running app) or --write-setting";
    } else if (c.text == "saved") {
        const auto eq = c.arg.find('=');
        look_.markSaved(*engine::parseLookKey(c.arg.substr(0, eq)), c.arg.substr(eq + 1));
        return {};
    } else {
        const std::string err = look_.set(*engine::parseLookKey(c.text), c.arg, &changed);
        if (!err.empty()) return ": " + err;
    }
    std::string applyNote;
    applyLook(changed, applyNote);
    return note + applyNote;
}

void Visualizer::lookState(engine::LookState& out) const {
    out = look_.state();
    const GpuField* shown = ffTrans_ && ffTrans_->to ? ffTrans_->to.get() : ffCur_.get();
    const bool f32 = shown && shown->buildSeconds > 0 ? shown->float32 : opts_.prefs.flowPrecision == "float32";
    out.fieldPrecision = f32 ? "float32" : "double";
}

LayerStatus Visualizer::status(Layer layer, double t) const {
    LayerStatus s;
    switch (layer) {
        case Layer::WaveShape:
            s.current = wsCur_ ? wsCur_->label() : std::string();
            if (wsTo_) {
                s.target = wsTo_->name;
                s.transitioning = true;
                s.progress = wsClock_.progress(t);
                s.weight = wsClock_.weight(t);
                s.crossfaderHeld = wsClock_.held();
                s.depth = 1 + (wsCur_ ? wsCur_->depth() : 0);
            }
            break;
        case Layer::ColorMap:
            s.current = cmName_;
            if (cmTo_) {
                s.target = cmToName_;
                s.transitioning = true;
                s.progress = cmClock_.progress(t);
                s.weight = cmClock_.weight(t);
                s.crossfaderHeld = cmClock_.held();
            }
            break;
        case Layer::FlowField:
            s.current = ffName_;
            if (ffTrans_) {
                s.target = ffTrans_->toName;
                s.transitioning = true;
                s.progress = ffTrans_->clock.progress(t);
                s.weight = ffTrans_->clock.weight(t);
                s.crossfaderHeld = ffTrans_->clock.held();
                s.unionName = ffTrans_->unionName;
            } else {
                s.unionName = ffHeldUnion_;  // a Union blend held after its transition (probe #45)
            }
            if (ffPending_) {
                s.pending = true;
                if (!ffTrans_) s.target = ffPending_->field.label;
            }
            break;
        case Layer::Particle:
        case Layer::Sprite:
        case Layer::Object: {
            const auto names = layer == Layer::Particle ? particleNames()
                               : layer == Layer::Sprite ? spriteNames()
                                                        : objectNames();
            for (const auto& n : names) s.current += (s.current.empty() ? "" : ", ") + n;
            break;
        }
        default: break;
    }
    return s;
}

// ---------------------------------------------------------------- frame

void Visualizer::seedNoise(MTL::CommandBuffer* cmd) { pipeline_->encodeNoise(cmd, uint32_t(opts_.seed)); }

void Visualizer::stepClocks(double t, const audio::AudioFrame* audio) {
    stepBeatClock(t, audio);
    clocksStepped_ = true;
}

void Visualizer::step(MTL::CommandBuffer* cmd, double t, const audio::AudioFrame* audio) {
    timings_ = {};
    if (!clocksStepped_) stepBeatClock(t, audio);  // first: SYNC_* for every config this step, movie beat sync
    clocksStepped_ = false;
    stepObjectParam(t);  // PARAM
    // The audio sync test flash: this frame's new samples, as the waveforms get them (no new samples: peak 0).
    if (beatFlash_ && audioFlash_) {
        audioKicks_.step(t, audio ? audio->rms : 0.0f, audio && audio->peak > 0.0f);
    }
    stepFlowField(t);
    stepWaveShape(t, audio);
    stepParticles(t, audio);
    stepOrganics(t, audio);
    stepDancers(t, audio);
    stepSprites(t, audio);
    stepFields(cmd);
    stepSolids(cmd, t, audio);
    // The stage's lists that several of the steps below add to start empty here, so their order does not matter (they
    // were each cleared inside one of them: a step moved before it lost its shadows or props).
    stage_.extraShadows.clear();  // floor shadows: the guests' hearts, the party, the drone
    stage_.props.clear();         // the party's balloons and confetti, the mirror ball
    stage_.droneOverlay = nullptr;  // (set by stepDroneSoap, while the drone's picture has soap in it)
    stepGuestHearts(t);
    if (dancers_) {  // the VIP's ropes, posts and sign (stepVipBouncer)
        vipRopes_.parts(stage_.props);
        vipRopes_.shadows(stage_.extraShadows);
        bottleProps();  // bottle service: the table, the bottles, the sparkler
        circusProps();  // circus tricks: poi, the unicycle, the wheel, the hoop, the silks ...
    }
    stepStageFx(t);
    stepParty(t);  // (after the stage's effects: the lighting rig where it is this step, for the balloons and confetti)
    stepSnow(t, audio);  // (after the party: balloons roll through the snow)
    if (dancers_) bottleSparks();  // (after the stage's effects: they start the streaks and lights afresh)
    stepWinter(t);  // the tree, the string lights, presents, the snowman (after the stage's effects too)
    stepToonFlats(t);  // flat toon dancers (their shadows with the others)
    if (dancers_) circusFx();      // (light trails and lights, the same)
    stepHeartMeter(t);  // (before the drone: what it brings flies in this step)
    {  // The guest page's QR code fading in or out (the simulation clock: offline renders too).
        const double dt = qrLastT_ < 0 ? 0 : std::clamp(t - qrLastT_, 0.0, 0.25);
        qrLastT_ = t;
        qrAlpha_ = guestQr_ ? std::min(1.0, qrAlpha_ + dt / 0.5) : std::max(0.0, qrAlpha_ - dt / 0.5);
    }
    stepDrone(t);
    stepBubbleMachine(t);
    stepSoapOnStage();
    stepDroneSoap();
    stepBody(t);  // hand trails join the line segments
    timings_.segments = segments_.size();

    auto t0 = Clock::now();
    stepColorMap(t);
    timings_.colorMs = msSince(t0);

    t0 = Clock::now();
    render::FlowBlend fb;
    if (ffTrans_) {
        fb.active = true;
        fb.weight = float(ffTrans_->clock.weight(t));
        fb.mode = ffTrans_->mode;
        fb.useMask = ffTrans_->mask != nullptr;
    }
    // Minified video sprites: sample a prefiltered, mipmapped copy (no shimmer).
    for (auto& v : videoSpriteDraws_) {
        MTL::Texture* tex = minified(cmd, v.slot, v.frame, v.scale);
        if (tex != v.frame->texture()) pipeline_->setSpriteFrame(v.texture, tex);
    }
    videoSpriteDraws_.clear();  // the frames stay alive in stepFrames_
    if (videoMips_) videoMips_->collect();
    pipeline_->encodeStep(cmd, segments_.data(), segments_.size(), fb, feedbackQuads_.data(), feedbackQuads_.size(),
                          spriteLayering_ != engine::SpriteLayering::Melt, displayQuads_.data(), displayQuads_.size());
    if (tracker_ && body_.burn != engine::BodyBurn::Off && maskCur_ >= 0) {
        engine::UvTransform uv;
        if (backdropUv(uv))
            pipeline_->encodeBodyBurn(cmd, maskTex_[std::size_t(maskCur_)],
                                      maskPrev_ >= 0 ? maskTex_[std::size_t(maskPrev_)] : nullptr, uv, bdMirror_,
                                      int(body_.burn), float(body_.burnAmount));
    }
    holdFrames(cmd, stepFrames_);
    if (milk_) {
        {  // the beat grid: the beat clock (Link from rkbx_link, or the audio's) and the phrase clock
            const sync::BeatClockState& bs = beatClock_.state();
            const sync::PhraseState& ps = phrase_.state();
            MilkLayer::Grid g;
            g.on = bs.confident && bs.bpm > 0;
            g.beat = bs.beat;
            g.bpm = bs.bpm;
            g.quantum = ps.quantum;
            g.phraseOn = ps.on;
            g.bar = ps.bar;
            g.barInPhrase = ps.barInPhrase;
            g.phrase = ps.phrase;
            g.drop = std::exchange(milkDropPending_, false);
            milk_->setGrid(g);
        }
        {  // the tracked body (docs/body.md): the silhouette as Body.Burn draws it, and this step's hand trail lines
            render::MilkPipeline::BodyPaint b;
            engine::UvTransform uv;
            if (tracker_ && backdropUv(uv)) {
                b.scale[0] = uv.scale[0];
                b.scale[1] = uv.scale[1];
                b.offset[0] = uv.offset[0];
                b.offset[1] = uv.offset[1];
                b.mirror = bdMirror_;
                b.aspect = float(double(opts_.width) / double(std::max(1u, opts_.height)));
                if (body_.burn != engine::BodyBurn::Off && maskCur_ >= 0) {
                    b.mask = maskTex_[std::size_t(maskCur_)];
                    b.prevMask = maskPrev_ >= 0 ? maskTex_[std::size_t(maskPrev_)] : nullptr;
                    b.mode = int(body_.burn);
                    b.amount = float(body_.burnAmount);
                }
                const float W = float(opts_.width), H = float(std::max(1u, opts_.height));
                for (const auto& l : handLines_) {
                    if (b.segments >= render::MilkPipeline::BodyPaint::kMaxSegments) break;
                    b.seg[std::size_t(b.segments++)] = {l.ax / W, l.ay / H, l.bx / W, l.by / H, std::fabs(l.radius) / H,
                                                        std::max(l.penA, l.penB)};
                }
            }
            milk_->setBody(b);
        }
        milk_->step(cmd, t, audio);
        // The melt back: while MilkDrop fades out, its picture flows into the trail buffer the next step reads.
        if (milk_->visible() && !milk_->on()) milk_->meltInto(cmd, pipeline_->previousIntensity(cmd));
        for (const auto& m : milk_->takeLog()) rlog("[reforce] %s\n", m.c_str());
    }
    stepVideoLayer(t);
    stepBackdrop(t);
    timings_.encodeMs = msSince(t0);
}

void Visualizer::colorize(MTL::CommandBuffer* cmd, MTL::Texture* output, double t, bool withVideo, bool trackAlpha,
                          bool backdrop, MTL::Texture* visualsCopy, bool overlays) {
    if (!lutValid_ || mapFn_.timeDependent()) {
        mapFn_.evaluate(t, lut_);
        lutValid_ = true;
    }
    render::VideoLayerDraw draw;
    const render::VideoLayerDraw* layer = nullptr;
    if (withVideo && videoLayerActive()) {
        const video::FramePtr& fa = vlFading_ ? vlA_.frame : nullptr;
        const video::FramePtr& fb = vlFading_ ? vlB_.frame : vlA_.frame;
        auto fit = [&](const video::FramePtr& f) {
            return f ? engine::fitTransform(f->width(), f->height(), opts_.width, opts_.height, videoParams_.fit)
                     : engine::UvTransform{};
        };
        draw.uvA = fit(fa);
        draw.uvB = fit(fb);
        // Drawn output pixels per video pixel along the more minified axis.
        auto scale = [&](const video::FramePtr& f, const engine::UvTransform& uv) {
            if (!f || f->width() <= 0 || f->height() <= 0) return 1.0;
            const double sx = double(opts_.width) / (double(f->width()) * std::max(1e-6, double(uv.scale[0])));
            const double sy = double(opts_.height) / (double(f->height()) * std::max(1e-6, double(uv.scale[1])));
            return std::min(sx, sy);
        };
        draw.a = fa ? minified(cmd, vlA_.src.get(), fa, scale(fa, draw.uvA)) : nullptr;
        draw.b = fb ? minified(cmd, vlFading_ ? vlB_.src.get() : vlA_.src.get(), fb, scale(fb, draw.uvB)) : nullptr;
        draw.weight = vlFading_ ? float(vlWeight_) : 1.0f;
        draw.params = videoParams_;
        if (draw.a || draw.b) {
            layer = &draw;
            std::vector<video::FramePtr> keep;
            if (fa) keep.push_back(fa);
            if (fb) keep.push_back(fb);
            holdFrames(cmd, keep);
        }
    }
    if (!colorQuads_.empty() && !colorFrames_.empty()) {
        colorHold_ = colorFrames_;
        holdFrames(cmd, colorHold_);
    }
    const std::vector<render::SpriteQuad>* opaque = &opaqueSolids_;
    if (!opaqueMovies_.empty()) {
        opaqueScratch_ = opaqueSolids_;
        opaqueScratch_.insert(opaqueScratch_.end(), opaqueMovies_.begin(), opaqueMovies_.end());
        opaque = &opaqueScratch_;
    }
    pipeline_->encodeColorize(cmd, palette_, lut_, output, layer, colorQuads_.data(), colorQuads_.size(),
                              trackAlpha || backdrop, opaque->data(), opaque->size(),
                              colorSolids_.data(), colorSolids_.size());
    // MilkDrop presets over the colorized frame (app/MilkLayer); the terrain, the kaleidoscope and the rest go on top.
    if (milk_) milk_->composite(cmd, output, trackAlpha || backdrop);
    // The terrain's landscape over the visuals (or under them as its sky), before anything else goes on top
    // (docs/terrain-design.md).
    if (terrain_)
        for (const auto& d : terrainDraws_) terrain_->encode(cmd, output, d, trackAlpha || backdrop);
    // The kaleidoscope folds the colorized frame (the color video layer and color sprites with it) before anything
    // else goes on top (docs/kaleidoscope.md).
    if (kaleido_)
        for (const auto& d : kaleidoDraws_) kaleido_->encode(cmd, output, d.frame, d.look, trackAlpha || backdrop);
    // The jigsaw of the frame (docs/3d-design.md "Jigsaw"), cut from the colorized frame.
    if (jigsaws_)
        for (const auto& d : jigsawDraws_) jigsaws_->encode(cmd, output, d, trackAlpha || backdrop);
    // Glass puzzles (Glas = 1) over the colorized frame, before anything else goes on top.
    if (solids_)
        for (const auto& g : glassDraws_) solids_->encodeGlass(cmd, output, g, trackAlpha || backdrop);
    // The glass Tower of Hanoi, likewise.
    if (hanoi_)
        for (const auto& h : hanoiDraws_) hanoi_->encode(cmd, output, h, trackAlpha || backdrop);
    // Rain on glass over the colorized frame (and the glass puzzle), likewise.
    if (rain_)
        for (const auto& r : rainDraws_) rain_->encodeComposite(cmd, output, *r.sim, r.look, trackAlpha || backdrop);
    // Bubbles over that (they reflect and shift what is under them, rain included). Under the camera backdrop they go
    // on after it (Peter 2026-12-01: over the key's black a bubble's faint film was keyed as a dim, nearly opaque
    // color, darker than the camera, until its film thinned under the key and it vanished): there they bend and mirror
    // the camera too. (Not while the window takes the visuals alone, which keep their bubbles.) The stage's bubbles
    // (the guests' hearts, the bubble machine's) go on after the dancers, hidden where the stage is nearer; with no
    // stage this pass (no overlays) here, all of them.
    const bool soapAfterBackdrop = backdrop && overlays && !visualsCopy;
    auto drawSoap = [&](bool track) {
        if (!soap_) return;
        for (std::size_t i = 0; i < soapDraws_.size(); ++i) {
            const auto& b = soapDraws_[i];
            const SoapStage* st = overlays && i < soapStage_.size() && soapStage_[i].anyStage ? &soapStage_[i] : nullptr;
            if (!st) soap_->encodeComposite(cmd, output, *b.sim, b.look, track);
            else if (st->anyFlat) soap_->encodeComposite(cmd, output, *b.sim, b.look, track, &st->flat, false);
        }
    };
    if (!soapAfterBackdrop) drawSoap(trackAlpha || backdrop);
    if (soap_ && !overlays) {
        if (heartsShow_ && guestHearts_)
            soap_->encodeComposite(cmd, output, *guestHearts_, heartsLook_, trackAlpha || backdrop);
        if (gemsShow_ && guestGems_)
            soap_->encodeComposite(cmd, output, *guestGems_, gemsLook_, trackAlpha || backdrop);
        if (machineShow_ && machineBubbles_)
            soap_->encodeComposite(cmd, output, *machineBubbles_, machineLook_, trackAlpha || backdrop);
    }
    // 3D models in color (look B) over the colorized frame, likewise.
    if (models_)
        for (const auto& d : modelColorDraws_) models_->encodeColor(cmd, output, d, trackAlpha || backdrop);
    // The shatter's glass pane in front of it all (docs/3d-design.md "Shatter").
    if (shatter_)
        for (const auto& d : shatterDraws_)
            shatter_->encode(cmd, output, d.player->frame(), d.look, trackAlpha || backdrop);
    // The visuals alone (reforce.Window.VisualsOnly): copied before anything goes on top. Its alpha may hold the
    // Syphon key; the window ignores alpha.
    if (visualsCopy) {
        MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
        blit->copyFromTexture(output, visualsCopy);
        blit->endEncoding();
    }
    // Room lights: the visuals alone, from the pass that has the color video layer (docs/lights.md).
    if (withVideo && lightsOut_ && lightsOut_->wantsFrames()) captureLights(cmd, output);
    if (!overlays) return;
    // Camera backdrop (docs/backdrop.md): under the visuals, before the dancers (the person in front of the visuals
    // stays behind the dancers); the frame is opaque from here on.
    if (backdrop) encodeBackdrop(cmd, output);
    if (soapAfterBackdrop) drawSoap(false);  // (the frame is opaque now)
    // Dancers (PLAN 5P): in full color over the finished frame, lit by it.
    const bool dancersDrawn =
        dancers_ &&
        (stage_.bodyCount > 0 || stage_.floor > 0.001f || !stage_.props.empty() || !stage_.drone.empty() || stage_.fx.any() ||
         !stage_.flats.empty()) &&
        stage_.opacity > 0.001f;
    const bool prism = soap_ && dancersDrawn && prismGem_.a[2] > 0.0f;  // the stage's prism (Peter 2026-12-05)
    const bool hearts = soap_ && heartsShow_ && guestHearts_, machine = soap_ && machineShow_ && machineBubbles_;
    const bool gems = soap_ && gemsShow_ && guestGems_;
    bool objects = false;  // Bubbles objects with bubbles on stage
    for (std::size_t i = 0; soap_ && i < soapDraws_.size() && i < soapStage_.size(); ++i) objects |= soapStage_[i].anyStage;
    if (dancers_) dancers_->setKeepDistance(hearts || gems || machine || objects || prism);
    if (dancersDrawn) dancers_->encode(cmd, output, stage_, trackAlpha && !backdrop);
    // The stage's bubbles over the dancers, each pixel hidden where the stage is nearer (Peter 2026-12-01: each bubble
    // went wholly behind or in front of the dancers, so of two stuck together near a dancer one came and went).
    MTL::Texture* dist = dancersDrawn ? dancers_->distance() : nullptr;
    // The prism's diamond: the gem renderer over the stage (it refracts the beams meeting in it), behind what is nearer.
    if (prism) {
        render::BubbleLook gl;
        gl.tint = 0.0f;
        gl.opacity = stage_.opacity;
        soap_->encodeGems(cmd, output, &prismGem_, 1, gl, trackAlpha && !backdrop, dist);
    }
    if (hearts) {
        const render::BubbleOcclusion occ{dist, &heartsAt_};
        soap_->encodeComposite(cmd, output, *guestHearts_, heartsLook_, trackAlpha && !backdrop, nullptr, true,
                               dist ? &occ : nullptr);
    }
    if (gems) {
        const render::BubbleOcclusion occ{dist, &gemsAt_};
        soap_->encodeComposite(cmd, output, *guestGems_, gemsLook_, trackAlpha && !backdrop, nullptr, true,
                               dist ? &occ : nullptr);
    }
    if (machine) {
        const render::BubbleOcclusion occ{dist, &machineAt_};
        soap_->encodeComposite(cmd, output, *machineBubbles_, machineLook_, trackAlpha && !backdrop, nullptr, true,
                               dist ? &occ : nullptr);
    }
    for (std::size_t i = 0; objects && i < soapDraws_.size() && i < soapStage_.size(); ++i) {
        const SoapStage& st = soapStage_[i];
        if (!st.anyStage) continue;
        const render::BubbleOcclusion occ{dist, &st.at};
        soap_->encodeComposite(cmd, output, *soapDraws_[i].sim, st.look, trackAlpha && !backdrop, &st.onStage, true,
                               dist ? &occ : nullptr);
    }
    encodeNameTags(cmd, output);
    // The camera drone's picture in picture over all of the stage's (Peter 2026-11-30: the bubbles in front of the
    // dancers were laid over it); the lyrics and now playing still go on top.
    if (dancersDrawn) dancers_->encodeDronePicture(cmd, output, stage_, trackAlpha && !backdrop);
    encodeHeartMeter(cmd, output, trackAlpha && !backdrop);  // (lower right, above the drone's picture)
    encodeLyrics(cmd, output);
    encodeSay(cmd, output);
    encodeNowPlaying(cmd, output);
    encodeGuestQr(cmd, output);
}

void Visualizer::encodeSyphonAlpha(MTL::CommandBuffer* cmd, MTL::Texture* frame, MTL::Texture* output) {
    pipeline_->encodeSyphonAlpha(cmd, frame, output, float(keySimilarity_ / 1000.0), float(keySmoothness_ / 1000.0),
                                 syphonPremultiplied_);
}

// ---------------------------------------------------------------- room lights (docs/lights.md)

void Visualizer::applyLightsSettings() {
    if (!lightsOut_) return;
    lights::MapSettings m;
    m.brightness = lights_.brightness;
    m.saturation = lights_.saturation;
    m.floor = lights_.floor;
    m.release = lights_.smoothing;
    m.pulse = lights_.pulse;
    m.pulseLeadMs = lights_.pulseTimingMs;
    lightsOut_->setSettings(m);
    lightsOut_->setEnabled(lights_.enabled);
}

void Visualizer::shutdownLights() {
    if (lightsOut_) lightsOut_->shutdown();
}

void Visualizer::captureLights(MTL::CommandBuffer* cmd, MTL::Texture* frame) {
    // At most 30 captures a second (the panels get 20).
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (lightsLastCapture_ >= 0 && now - lightsLastCapture_ < 1.0 / 30.0) return;
    if (!lightsCap_) {
        std::weak_ptr<lights::LightsOutput> out = lightsOut_;
        perf::countRenderAlloc();  // once, when the lights first stream
        lightsCap_ = std::make_unique<render::LightsCapture>(
            pipeline_->device(), opts_.width, opts_.height, [out](const std::uint8_t* p, int w, int h, int row) {
                if (auto o = out.lock()) o->submit(p, w, h, row);
            });
    }
    if (lightsCap_->encode(cmd, frame)) lightsLastCapture_ = now;
}

}  // namespace reforce::app
