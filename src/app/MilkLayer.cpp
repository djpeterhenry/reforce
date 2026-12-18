#include "app/MilkLayer.hpp"
#include "sync/LinkClock.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>

#include "audio/Analyzer.hpp"
#include "engine/Commands.hpp"
#include "engine/MilkCatalog.hpp"
#include "json/Json.hpp"
#include "milk/MilkShader.hpp"
#include "milk/PresetFile.hpp"
#include "render/GpuPoison.hpp"
#include "render/MilkMix.hpp"
#include "render/MilkPipeline.hpp"

namespace reforce::app {
namespace {

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }

std::uint64_t splitmix(std::uint64_t& s) {
    std::uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

template <class T>
bool isReady(const std::future<T>& f) {
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

double smooth(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

}  // namespace

MilkLayer::MilkLayer(MTL::Device* device, Options opts)
    : device_(device->retain()), opts_(std::move(opts)), rng_(opts_.seed ^ 0x6D696C6B64726F70ull) {
    audio_.setProjectM(opts_.projectMAudio);
    audio_.setFixed(opts_.fixedAudio);
    const std::uint32_t w = std::max(16u, opts_.width), h = std::max(16u, opts_.height);
    const bool hp = opts_.highPrecision, exact = opts_.exactMath;
    const std::uint64_t seed = opts_.seed;
    MTL::Device* dev = device_;
    setupJob_ = std::async(std::launch::async, [dev, w, h, hp, exact, seed]() {
        Setup s;
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        try {
            for (int i = 0; i < 2; ++i) {
                s.pipes[i] = std::make_unique<render::MilkPipeline>(dev, w, h, hp, seed + std::uint64_t(i));
                s.pipes[i]->setExactMath(exact);
                MTL::TextureDescriptor* td =
                    MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, w, h, false);
                td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
                td->setStorageMode(MTL::StorageModePrivate);
                s.outs[i] = render::makeTexture(dev, td);
                if (!s.outs[i]) throw std::runtime_error("picture allocation failed");
                s.outs[i]->setLabel(NS::String::string("milkdrop deck", NS::UTF8StringEncoding));
            }
            s.mix = std::make_unique<render::MilkMix>(dev);
        } catch (const std::exception& e) {
            s.problem = e.what();
        }
        pool->release();
        return s;
    });
    const std::filesystem::path dir = opts_.presetsDir;
    scanJob_ = std::async(std::launch::async, [dir]() { return scan(dir); });
}

MilkLayer::~MilkLayer() {
    if (setupJob_.valid()) setupJob_.wait();
    if (scanJob_.valid()) scanJob_.wait();
    if (loadJob_.valid()) loadJob_.wait();
    if (setupJob_.valid()) {  // never taken: free what it made
        Setup s = setupJob_.get();
        for (auto* t : s.outs)
            if (t) t->release();
    }
    for (auto& d : decks_)
        if (d.out) d.out->release();
    device_->release();
}

std::vector<MilkLayer::Entry> MilkLayer::scan(const std::filesystem::path& dir) {
    std::vector<Entry> list;
    for (engine::MilkPreset& p : engine::scanMilkPresets(dir)) {
        Entry e;
        e.path = std::move(p.path);
        e.rel = std::move(p.rel);
        e.verdict = std::move(p.verdict);
        e.decision = std::move(p.decision);
        e.noKey = p.noKey;
        list.push_back(std::move(e));
    }
    return list;
}

void MilkLayer::countPickable() {
    screened_ = false;
    mineCount_ = 0;
    for (const auto& e : presets_) {
        screened_ = screened_ || !e.verdict.empty();
        mineCount_ += e.decision == "keep" ? 1 : 0;
    }
    pickableCount_ = 0;
    for (auto& e : presets_) {
        engine::MilkPreset p;
        p.verdict = e.verdict;
        p.decision = e.decision;
        e.pickable = engine::milkPickable(p, opts_.pick, screened_, mineCount_);
        pickableCount_ += e.pickable ? 1 : 0;
    }
}

void MilkLayer::direct(bool on, double t) {
    if (on) {
        directed_ = true;
        nextAuto_ = -1;
        if (scanned_ && mineCount_ > 0) requestRandom();
        return;
    }
    directed_ = false;
    command("off", {}, t);
}

std::size_t MilkLayer::step(std::size_t at, int dir) const {
    const long long n = static_cast<long long>(presets_.size());
    auto wrap = [n](long long i) { return std::size_t(((i % n) + n) % n); };
    for (long long k = 1; k <= n; ++k)
        if (const std::size_t i = wrap(static_cast<long long>(at) + dir * k); pickable(i)) return i;
    return wrap(static_cast<long long>(at) + dir);
}

void MilkLayer::applyPipeOptions() {
    render::MilkPipeline::Options o;
    o.fullHueShade = opts_.fullHue;
    o.halfTexelComposite = opts_.halfPixel;
    o.flatCloseBlur = opts_.flatBlur;
    o.projectMNoiseVolume = opts_.projectMNoise;
    o.projectMWarpWrap = opts_.projectMWrap;
    o.projectMEdges = opts_.projectMEdges;
    for (auto& d : decks_)
        if (d.pipe) d.pipe->setOptions(o);
}

std::optional<std::size_t> MilkLayer::find(const std::string& name) const {
    const std::string n = lower(name);
    std::optional<std::size_t> part;
    for (std::size_t i = 0; i < presets_.size(); ++i) {
        const std::string rel = lower(presets_[i].rel);
        const auto slash = rel.rfind('/');
        const std::string stem = slash == std::string::npos ? rel : rel.substr(slash + 1);
        if (stem == n || rel == n) return i;
        if (!part && rel.find(n) != std::string::npos) part = i;
    }
    return part;
}

std::string MilkLayer::command(const std::string& op, const std::string& arg, double t) {
    auto num = [&]() { return std::strtod(arg.c_str(), nullptr); };
    if (op == "opacity") {
        opts_.opacity = std::clamp(num(), 0.0, 1.0);
        return {};
    }
    if (op == "fade") {
        opts_.fade = std::clamp(num(), 0.0, 60.0);
        return {};
    }
    if (op == "auto") {
        opts_.autoSeconds = std::clamp(num(), 0.0, 3600.0);
        nextAuto_ = opts_.autoSeconds > 0 ? t + opts_.autoSeconds : -1;
        return {};
    }
    if (op == "pick") {
        opts_.pick = arg;
        if (scanned_) countPickable();
        return {};
    }
    if (op == "sync") {
        opts_.sync = arg;
        return {};
    }
    if (op == "manualsync") {
        opts_.manualSync = arg;
        return {};
    }
    if (op == "fadebeats") {
        opts_.fadeBeats = std::clamp(num(), 0.0, 32.0);
        return {};
    }
    if (op == "ondrop") {
        opts_.dropSwitch = arg == "switch";
        return {};
    }
    if (op == "transition") {
        opts_.melt = arg == "melt";
        return {};
    }
    if (op == "key") {
        opts_.key = arg == "on";
        return {};
    }
    if (op == "nanreset") {
        opts_.nanReset = arg == "on";
        return {};
    }
    if (op == "body") {
        opts_.body = arg;
        return {};
    }
    if (op == "clock") {
        opts_.presetClock = arg == "preset";
        return {};
    }
    if (op == "wavealpha") {
        opts_.projectMWaveAlpha = arg == "projectm";
        return {};
    }
    if (op == "dots") {
        opts_.projectMDots = arg == "projectm";
        return {};
    }
    if (op == "vectors") {
        opts_.projectMVectors = arg == "projectm";
        opts_.fixedVectors = arg == "fixed";
        return {};
    }
    if (op == "wavemodes") {
        opts_.dimmedWaveModes = arg == "dimmed";
        return {};
    }
    if (op == "audio" || op == "code" || op == "decay" || op == "mesh" || op == "edges" || op == "waves" || op == "colors" || op == "vol") {
        const bool pm = arg == "projectm";
        if (op == "audio") opts_.projectMAudio = pm, opts_.fixedAudio = arg == "fixed";
        if (op == "code") opts_.projectMCode = pm;
        if (op == "decay") opts_.projectMDecay = pm, opts_.fixedDecay = arg == "fixed";
        if (op == "mesh") opts_.projectMMesh = pm;
        if (op == "edges") opts_.projectMEdges = pm;
        if (op == "waves") opts_.projectMWaves = pm;
        if (op == "colors") opts_.projectMColors = pm, opts_.fixedColors = arg == "fixed";
        if (op == "vol") opts_.projectMVol = pm;
        audio_.setProjectM(opts_.projectMAudio);
        audio_.setFixed(opts_.fixedAudio);
        applyPipeOptions();
        return {};
    }
    if (op == "hue" || op == "halfpixel" || op == "blurrange" || op == "noisevol" || op == "wrap") {
        if (op == "noisevol") opts_.projectMNoise = arg == "projectm";
        if (op == "wrap") opts_.projectMWrap = arg == "projectm";
        if (op == "hue") opts_.fullHue = arg == "full";
        if (op == "halfpixel") opts_.halfPixel = arg == "on";
        if (op == "blurrange") opts_.flatBlur = arg == "flat";
        applyPipeOptions();
        return {};
    }
    if (op == "off") {
        target_ = 0;
        directed_ = false;
        queued_.reset();
        queuedName_.clear();
        return {};
    }
    if (op == "decide") {  // saved by the web server already (engine::setMilkDecision): the list follows
        const auto colon = arg.find(':');
        const std::string d = arg.substr(0, colon), rel = colon == std::string::npos ? std::string() : arg.substr(colon + 1);
        if (!scanned_) return {};  // the scan reads the file
        const std::string want = lower(rel);
        for (auto& e : presets_)
            if (lower(e.rel) == want) {
                e.decision = d == "clear" ? std::string() : d;
                countPickable();
                return {};
            }
        return "milkdrop: no preset \"" + rel + "\"";
    }
    if (op == "keying") {  // saved by the web server already (engine::setMilkKeying)
        const auto colon = arg.find(':');
        const bool keyed = arg.substr(0, colon) == "on";
        const std::string rel = colon == std::string::npos ? std::string() : arg.substr(colon + 1);
        if (!scanned_) return {};  // the scan reads the file
        const std::string want = lower(rel);
        for (auto& e : presets_)
            if (lower(e.rel) == want) {
                e.noKey = !keyed;
                return {};
            }
        return "milkdrop: no preset \"" + rel + "\"";
    }
    if (op == "rescan") {
        if (scanJob_.valid()) return "milkdrop: the presets folder is being read already";
        scanned_ = false;
        const std::filesystem::path dir = opts_.presetsDir;
        scanJob_ = std::async(std::launch::async, [dir]() { return scan(dir); });
        return {};
    }
    // The rest pick a preset.
    target_ = 1;
    if (!scanned_) {  // after the scan
        queuedName_ = op == "play" || op == "review" ? arg : op;
        return "milkdrop: reading the presets folder";
    }
    if (presets_.empty()) return "milkdrop: no presets in " + opts_.presetsDir.string();
    const Deck* d = shownConst();
    const std::size_t at = loadingNow_ ? loadingIndex_ : (queued_ ? *queued_ : (d ? d->index : 0));
    if (op == "play" || op == "review") {
        const auto i = find(arg);
        if (!i) return "milkdrop: no preset named \"" + arg + "\"";
        request(*i);
        queuedQuick_ = op == "review";  // reviewing: no wait for the beat, a short crossfade
    } else if (op == "next") {
        request(d || loadingNow_ || queued_ ? step(at, 1) : step(presets_.size() - 1, 1));
    } else if (op == "previous") {
        request(step(at, -1));
    } else {  // random
        requestRandom();
    }
    return {};
}

void MilkLayer::requestRandom() {
    if (const auto i = pickRandom()) request(*i);
}

void MilkLayer::requestStandby() {
    if (const auto i = pickRandom()) {
        queued_ = *i;
        queuedStandby_ = true;
    }
}

bool MilkLayer::crossed(const std::string& unit) const {
    if (!grid_.on || unit == "time" || unit == "now") return true;
    if (!gridValid_ || !gridPrev_.on) return false;
    const bool phrases = grid_.phraseOn && gridPrev_.phraseOn;
    if (unit == "beat") return sync::crossedBoundary(gridPrev_.beat, grid_.beat, 1.0);
    if (unit == "phrase" && phrases) return sync::crossedBoundary(gridPrev_.phrase, grid_.phrase, 1.0);
    if (unit == "4bars" || unit == "8bars") {
        const int n = unit == "4bars" ? 4 : 8;
        if (phrases) return sync::crossedPhraseBars(gridPrev_.bar, grid_.bar, grid_.barInPhrase, n);
        return sync::crossedBoundary(gridPrev_.beat, grid_.beat, std::max(1.0, grid_.quantum) * n);
    }
    if (phrases) return sync::crossedBoundary(gridPrev_.bar, grid_.bar, 1.0);  // bar (or phrase without phrases)
    return sync::crossedBoundary(gridPrev_.beat, grid_.beat, std::max(1.0, grid_.quantum));
}

double MilkLayer::crossfadeSeconds() const {
    if (opts_.fadeBeats > 0 && grid_.on && grid_.bpm > 0) return sync::beatsToSeconds(opts_.fadeBeats, grid_.bpm);
    return opts_.fade;
}

void MilkLayer::setGrid(const Grid& g) {
    const bool drop = grid_.drop;
    gridPrev_ = grid_;
    gridValid_ = lastT_ >= 0;
    grid_ = g;
    grid_.drop = g.drop || drop;  // kept until a step takes it
}

std::optional<std::size_t> MilkLayer::pickRandom() {
    if (presets_.empty()) return std::nullopt;
    const Deck* d = shownConst();
    const std::size_t count = std::size_t(directed_ ? mineCount_ : pickableCount_);
    if (count == 0) {
        log("milkdrop: nothing to pick from (Pick: all picks from every preset)");
        return std::nullopt;
    }
    std::size_t nth = std::size_t(splitmix(rng_) % count), i = 0;  // (count 0 returned above)
    for (std::size_t k = 0; k < presets_.size(); ++k)
        if (pickable(k) && nth-- == 0) {
            i = k;
            break;
        }
    if (count > 1 && d && i == d->index) i = step(i, 1);
    return i;
}

void MilkLayer::request(std::size_t index) {
    if (readyStandby_) {  // a pick by hand replaces the standby
        readyLoad_.reset();
        readyStandby_ = false;
    }
    queued_ = index;
    queuedStandby_ = false;
    queuedQuick_ = false;
    target_ = 1;
}

void MilkLayer::pollWorkers(double t) {
    if (!ready_ && isReady(setupJob_)) {
        Setup s = setupJob_.get();
        ready_ = true;
        if (!s.problem.empty()) {
            setupProblem_ = s.problem;
            log("milkdrop: unavailable: " + s.problem);
            for (auto* tx : s.outs)
                if (tx) tx->release();
        } else {
            for (int i = 0; i < 2; ++i) {
                decks_[i].pipe = std::move(s.pipes[i]);
                decks_[i].out = s.outs[i];
            }
            mix_ = std::move(s.mix);
            applyPipeOptions();
        }
    }
    if (isReady(scanJob_)) {
        presets_ = scanJob_.get();
        scanned_ = true;
        countPickable();
        log("milkdrop: " + std::to_string(presets_.size()) + " presets in " + opts_.presetsDir.string() +
            (screened_ ? ", " + std::to_string(pickableCount_) + " to pick from (" + opts_.pick + ", " +
                             std::to_string(mineCount_) + " passed by you)"
                       : ", not screened"));
        if (!queuedName_.empty()) {
            const std::string q = std::exchange(queuedName_, {});
            command(q == "next" || q == "previous" || q == "random" ? q : "play", q, t);
        }
    }
    if (!ready_ || !setupProblem_.empty()) return;
    // Start the waiting request once the worker is free.
    if (queued_ && !loadJob_.valid() && !readyLoad_) {
        const std::size_t index = *queued_;
        queued_.reset();
        loadStandby_ = std::exchange(queuedStandby_, false);
        loadQuick_ = std::exchange(queuedQuick_, false);
        if (index < presets_.size()) {
            const std::string path = presets_[index].path;
            const std::string texDir = opts_.texturesDir.string();
            const std::uint64_t seed = splitmix(rng_);
            const render::MilkPipeline* pipe = decks_[0].pipe.get();  // both decks are alike: its shaders fit either
            loadingIndex_ = index;
            loadingNow_ = true;
            loadJob_ = std::async(std::launch::async, [index, path, texDir, seed, pipe]() {
                Loaded l;
                l.index = index;
                NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
                try {
                    auto file = milk::PresetFile::load(path);
                    if (!file) {
                        l.problem = "cannot read the file";
                    } else {
                        l.preset = std::make_unique<milk::Preset>(*file, seed);
                        if (l.preset->hasWarpShader() || l.preset->hasCompShader()) {
                            milk::TranslatedShader warp, comp;
                            if (l.preset->hasWarpShader())
                                warp = milk::translateShader(l.preset->warpShader(), milk::ShaderKind::Warp);
                            if (l.preset->hasCompShader())
                                comp = milk::translateShader(l.preset->compShader(), milk::ShaderKind::Comp);
                            render::MilkPipeline::TextureDirs dirs;
                            dirs.presetDir = std::filesystem::path(path).parent_path().string();
                            std::error_code ec;
                            if (std::filesystem::is_directory(texDir, ec)) dirs.texturesDir = texDir;
                            l.shaders = pipe->makeShaders(l.preset->hasWarpShader() ? &warp : nullptr,
                                                          l.preset->hasCompShader() ? &comp : nullptr, dirs, seed);
                            l.problem = l.shaders->problems();
                        }
                    }
                } catch (const std::exception& e) {
                    l.preset.reset();
                    l.shaders.reset();
                    l.problem = e.what();
                }
                pool->release();
                return l;
            });
        }
    }
}

void MilkLayer::adopt(MTL::CommandBuffer* cmd, Loaded&& l, double t, double fade) {
    const std::string name = l.index < presets_.size() ? presets_[l.index].rel : std::string("?");
    if (!l.preset) {
        problem_ = name + ": " + l.problem;
        log("milkdrop: " + problem_);
        if (!shownConst()) target_ = 0;
        return;
    }
    problem_ = l.problem;
    while (!problem_.empty() && problem_.back() == '\n') problem_.pop_back();
    log("milkdrop: " + name + (problem_.empty() ? std::string() : " (" + problem_ + ")"));
    Deck* from = shown();
    Deck& to = decks_[from ? 1 - cur_ : cur_];
    to.preset = std::move(l.preset);
    to.shaders = std::move(l.shaders);
    to.index = l.index;
    to.start = t;
    to.frame = 0;
    to.pipe->clear(cmd);
    if (from && level_ > 0) {
        // MilkDrop keeps the picture: the new preset warps on from the old one's.
        to.pipe->seed(cmd, from->pipe->image());
        to.seedFromOutput = false;
        cur_ = 1 - cur_;
        fadeStart_ = t;
        fadeLen_ = fade;
    } else {
        // From nothing: it takes over reforce's frame.
        if (from) {  // shown but faded out: drop it
            from->preset.reset();
            from->shaders.reset();
            cur_ = int(&to - decks_);
        }
        to.seedFromOutput = true;
        fadeStart_ = -1;
    }
    nextAuto_ = autoSeconds() > 0 ? t + autoSeconds() : -1;
}

void MilkLayer::runDeck(MTL::CommandBuffer* cmd, Deck& d, double t, double fps) {
    const auto c0 = Clock::now();
    milk::FrameInput in;
    // The preset clock starts one frame in: presets that divide by time (or by time less a value their init took
    // from it) on their first frame would otherwise make inf/NaN there with MilkDrop's math and go black.
    in.time = opts_.presetClock ? t - d.start + 1.0 / std::max(fps, 1.0) : t - clockStart_;
    in.frame = opts_.presetClock ? d.frame + 1 : clockFrame_;
    ++d.frame;
    in.fps = fps;
    in.progress = autoSeconds() > 0 ? std::clamp((t - d.start) / autoSeconds(), 0.0, 1.0) : 0.0;
    in.width = int(d.pipe->width());
    in.height = int(d.pipe->height());
    in.audio = &audio_.data();
    in.projectMWaveAlpha = opts_.projectMWaveAlpha;
    in.projectMDots = opts_.projectMDots;
    in.projectMVectors = opts_.projectMVectors;
    in.projectMDecay = opts_.projectMDecay;
    in.fixedDecay = opts_.fixedDecay;
    in.fixedColors = opts_.fixedColors;
    in.fixedVectors = opts_.fixedVectors;
    in.waveWindowCanvas = !opts_.dimmedWaveModes;
    in.projectMMesh = opts_.projectMMesh;
    in.projectMWaves = opts_.projectMWaves;
    in.projectMColors = opts_.projectMColors;
    in.projectMVol = opts_.projectMVol;
    in.projectMCode = opts_.projectMCode;
    in.nanReset = opts_.nanReset;
    d.preset->frame(in, out_);
    cpuMs_ += msSince(c0);
    const auto e0 = Clock::now();
    // The tracked body, after this frame's warp so it lines up with the camera (the preset's color: this frame's).
    const bool body = opts_.body != "off";
    d.pipe->encode(cmd, out_, d.out, d.shaders.get(), body ? &body_ : nullptr,
                   opts_.body == "wave" ? out_.waveColor : std::array<float, 3>{1, 1, 1});
    encodeMs_ += msSince(e0);
}

void MilkLayer::step(MTL::CommandBuffer* cmd, double t, const audio::AudioFrame* audio) {
    const double dt = lastT_ < 0 ? 1.0 / 60.0 : std::clamp(t - lastT_, 1e-4, 0.25);
    stepDt_ = dt;
    lastT_ = t;
    meltInDone_ = false;
    pollWorkers(t);
    if (!ready_ || !setupProblem_.empty()) return;

    // A finished load: taken now, or after a running crossfade.
    if (isReady(loadJob_)) {
        readyLoad_ = loadJob_.get();
        loadingNow_ = false;
        readyStandby_ = loadStandby_;
        readyQuick_ = loadQuick_;
        if (readyStandby_ && queued_) {  // a pick by hand came while the standby loaded
            readyLoad_.reset();
            readyStandby_ = false;
        }
    }
    const bool fading = fadeStart_ >= 0 && t - fadeStart_ < fadeLen_;
    const bool drop = std::exchange(grid_.drop, false);
    if (readyLoad_) {
        bool take = false;
        double fade = crossfadeSeconds();
        if (readyQuick_) {  // a review pick: at once, cutting a running crossfade short
            take = true;
            fade = std::min(fade, 0.25);
        } else if (!readyStandby_) {
            take = !fading && crossed(opts_.manualSync);
        } else if (drop && opts_.dropSwitch && autoSeconds() > 0 && shownConst()) {
            take = true;
            fade = 0.4;
            log("milkdrop: drop: switching");
        } else {
            take = !fading && autoSeconds() > 0 && nextAuto_ >= 0 && t >= nextAuto_ && crossed(opts_.sync);
        }
        if (take) {
            if (fadeStart_ >= 0) {  // the crossfade ended (or a drop cuts it short): the old deck goes
                Deck& old = decks_[1 - cur_];
                old.preset.reset();
                old.shaders.reset();
                fadeStart_ = -1;
            }
            Loaded l = std::move(*readyLoad_);
            readyLoad_.reset();
            readyStandby_ = false;
            adopt(cmd, std::move(l), t, fade);
        }
    }
    if (fadeStart_ >= 0 && t - fadeStart_ >= fadeLen_) {
        Deck& old = decks_[1 - cur_];
        old.preset.reset();
        old.shaders.reset();
        fadeStart_ = -1;
    }

    // On / off.
    const double onOff = crossfadeSeconds();
    const double rate = onOff > 0 ? dt / onOff : 1.0;
    if (!shownConst()) level_ = 0;
    else level_ = target_ > level_ ? std::min(target_, level_ + rate) : std::max(target_, level_ - rate);
    if (target_ == 0 && level_ == 0) {
        for (auto& d : decks_) {
            d.preset.reset();
            d.shaders.reset();
        }
        fadeStart_ = -1;
        nextAuto_ = -1;
        if (readyStandby_) {
            readyLoad_.reset();
            readyStandby_ = false;
        }
        if (queuedStandby_) {
            queued_.reset();
            queuedStandby_ = false;
        }
        return;
    }
    // Auto: the next preset loads ahead and waits for its moment (above).
    if (autoSeconds() > 0 && target_ > 0 && shownConst() && !queued_ && !loadJob_.valid() && !readyLoad_)
        requestStandby();
    if (autoSeconds() > 0 && nextAuto_ < 0 && shownConst()) nextAuto_ = t + autoSeconds();
    if (!shownConst()) return;

    // The presets' audio: the newest raw samples, stereo at 44.1 kHz when the source has it (as MilkDrop gets them).
    if (audio && audio->pcmStereo44.size() >= 2 * std::size_t(milk::kAudioBuffer))
        audio_.pushStereo(audio->pcmStereo44.data() + (audio->pcmStereo44.size() - 2 * std::size_t(milk::kAudioBuffer)),
                          std::size_t(milk::kAudioBuffer));
    else if (audio && audio->pcm.size() >= std::size_t(milk::kAudioBuffer))
        audio_.pushMono(audio->pcm.data() + (audio->pcm.size() - std::size_t(milk::kAudioBuffer)),
                        std::size_t(milk::kAudioBuffer));
    else {
        static const std::vector<float> silence(std::size_t(milk::kAudioBuffer), 0.0f);
        audio_.pushMono(silence.data(), silence.size());
    }
    audio_.update(dt);
    cpuMs_ = encodeMs_ = 0;
    const double fps = 1.0 / dt;
    if (clockStart_ < 0) clockStart_ = t;
    runDeck(cmd, decks_[cur_], t, fps);
    if (fadeStart_ >= 0 && decks_[1 - cur_].preset) runDeck(cmd, decks_[1 - cur_], t, fps);
    ++clockFrame_;
}

void MilkLayer::meltInto(MTL::CommandBuffer* cmd, MTL::Texture* intensity) {
    if (!opts_.melt || !mix_ || !intensity || target_ > 0 || !(level_ > 0)) return;
    const Deck* d = shownConst();
    if (!d || !d->out) return;
    // Melting out: all of MilkDrop's picture at first, none once it is gone.
    const double w = smooth(level_);
    mix_->encodeValue(cmd, intensity, d->out, float(w));
}

void MilkLayer::composite(MTL::CommandBuffer* cmd, MTL::Texture* output, bool trackAlpha) {
    if (!mix_ || !output) return;
    Deck* d = shown();
    if (!d) return;
    if (d->seedFromOutput) {  // the handoff: the preset's next frame warps reforce's picture
        d->pipe->seed(cmd, output);
        d->seedFromOutput = false;
        meltInDone_ = true;
    } else if (opts_.melt && target_ > 0 && level_ < 1 && !meltInDone_ && fadeStart_ < 0) {
        // Melting in: a trickle of reforce's picture each step (15% at 60 steps a second while MilkDrop is faint,
        // none once it is fully on), so the preset's warp carries a few frames of it and takes it over. (Once a
        // step: the window may composite a second time.)
        const double per = 1.0 - std::pow(1.0 - 0.15, std::clamp(stepDt_ * 60.0, 0.1, 4.0));
        d->pipe->mixIn(cmd, output, float(per * (1.0 - smooth(level_))));
        meltInDone_ = true;
    }
    const double level = smooth(level_) * opts_.opacity;
    if (!(level > 0)) return;
    double w = 1;
    if (fadeStart_ >= 0 && fadeLen_ > 0 && lastT_ >= 0) w = smooth((lastT_ - fadeStart_) / fadeLen_);
    Deck& old = decks_[1 - cur_];
    const bool both = fadeStart_ >= 0 && old.preset && w < 1;
    auto solid = [&](const Deck& k) { return !opts_.key || (k.index < presets_.size() && presets_[k.index].noKey); };
    mix_->encode(cmd, output, d->out, float(level * w), both ? old.out : nullptr, float(level * (1 - w)), trackAlpha,
                 solid(*d), both && solid(old));
}

void MilkLayer::fillState(engine::MilkState& s, double t) const {
    s.available = setupProblem_.empty();
    s.on = target_ > 0 || level_ > 0;
    s.preset.clear();
    s.folder.clear();
    if (const Deck* d = shownConst(); d && d->index < presets_.size()) {
        const std::string& rel = presets_[d->index].rel;
        const auto slash = rel.rfind('/');
        s.preset = slash == std::string::npos ? rel : rel.substr(slash + 1);
        s.folder = slash == std::string::npos ? std::string() : rel.substr(0, slash);
        s.rel = rel;
        s.noKey = presets_[d->index].noKey;
    } else {
        s.rel.clear();
        s.noKey = false;
    }
    s.key = opts_.key ? "on" : "off";
    s.body = opts_.body;
    s.loading.clear();
    if (loadingNow_ && loadingIndex_ < presets_.size()) s.loading = presets_[loadingIndex_].rel;
    else if (!queuedName_.empty()) s.loading = queuedName_;
    s.problem = setupProblem_.empty() ? problem_ : setupProblem_;
    s.crossfade = fadeStart_ >= 0 && fadeLen_ > 0 ? std::clamp((t - fadeStart_) / fadeLen_, 0.0, 1.0) : -1;
    s.opacity = opts_.opacity;
    s.fade = opts_.fade;
    s.autoSeconds = opts_.autoSeconds;
    s.sync = opts_.sync;
    s.manualSync = opts_.manualSync;
    s.fadeBeats = opts_.fadeBeats;
    s.onDrop = opts_.dropSwitch ? "switch" : "none";
    s.transition = opts_.melt ? "melt" : "fade";
    s.nextIn = nextAuto_ >= 0 && s.on ? std::max(0.0, nextAuto_ - t) : -1;
    s.presets = scanned_ ? int(presets_.size()) : -1;
    s.dir = opts_.presetsDir.string();
    s.pick = opts_.pick;
    s.clock = opts_.presetClock ? "preset" : "global";
    s.hue = opts_.fullHue ? "full" : "fshader";
    s.halfPixel = opts_.halfPixel;
    s.blurRange = opts_.flatBlur ? "flat" : "spread";
    s.precision = opts_.highPrecision ? "16bit" : "8bit";
    s.math = opts_.exactMath ? "exact" : "fast";
    s.waveAlpha = opts_.projectMWaveAlpha ? "projectm" : "milkdrop";
    s.noiseVolume = opts_.projectMNoise ? "projectm" : "milkdrop";
    s.wrap = opts_.projectMWrap ? "projectm" : "milkdrop";
    s.dots = opts_.projectMDots ? "projectm" : "milkdrop";
    s.vectors = opts_.projectMVectors ? "projectm" : opts_.fixedVectors ? "fixed" : "milkdrop";
    s.waveModes = opts_.dimmedWaveModes ? "dimmed" : "bright";
    s.audio = opts_.projectMAudio ? "projectm" : opts_.fixedAudio ? "fixed" : "milkdrop";
    s.code = opts_.projectMCode ? "projectm" : "milkdrop";
    s.nanReset = opts_.nanReset;
    s.decay = opts_.projectMDecay ? "projectm" : opts_.fixedDecay ? "fixed" : "milkdrop";
    s.mesh = opts_.projectMMesh ? "projectm" : "milkdrop";
    s.edges = opts_.projectMEdges ? "projectm" : "milkdrop";
    s.waves = opts_.projectMWaves ? "projectm" : "milkdrop";
    s.colors = opts_.projectMColors ? "projectm" : opts_.fixedColors ? "fixed" : "milkdrop";
    s.vol = opts_.projectMVol ? "projectm" : "milkdrop";
    s.passed = scanned_ && screened_ ? pickableCount_ : -1;
    s.mine = mineCount_;
    s.cpuMs = cpuMs_;
    s.gpuMs = encodeMs_;
}

std::string MilkLayer::shownPreset() const {
    const Deck* d = shownConst();
    return d && d->index < presets_.size() ? presets_[d->index].rel : std::string();
}

std::vector<std::string> MilkLayer::takeLog() { return std::exchange(log_, {}); }

}  // namespace reforce::app
