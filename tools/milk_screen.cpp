// reforce-milk-screen: renders every MilkDrop preset in a folder offline with the same music and measures what a
// stream cannot use: black, static, flat-colored, flashing (seizure risk), broken (shaders that do not compile) and
// slow presets (docs/milkdrop-design.md "Screening"). The app's Random / Next / Auto pick only the presets that pass
// (reforce.MilkDrop.Pick), less the ones rejected in the review page (tools/milk_review), plus the ones kept there.
//
//   reforce-milk-screen DIR --audio FILE [--out DIR] [--start S] [--seconds S] [--fps F] [--size WxH] [--jobs N]
//                       [--only TEXT] [--limit N] [--redo] [--time0 S]
//
// Writes OUT/screen.tsv (one row a preset: verdict, warnings, measurements) and OUT/thumbs/<id>.png (six frames a
// preset). OUT defaults to DIR/screen. Presets already in screen.tsv are skipped unless --redo, so a stopped run
// continues where it left off. --jobs N (default: half the cores) runs N worker processes; a preset that crashes
// its worker is recorded as "crashed" and the worker starts again after it.
//
// Measurements (after the first 2 s, while a preset starts from black; Y' = Rec. 709 luma of the picture as shown):
//   luma       median and 90th percentile over frames of the mean Y'
//   detail     median spatial standard deviation of Y' (a flat fill has ~0)
//   motion     median and 90th percentile of the mean |Y' change| from the previous frame
//   flash      the most hard flashes in any one second in any of 9 screen cells (3 x 3, each 11% of the screen,
//              about WCAG's area: 25% of a 10-degree field): a flash is a pair of opposing changes of relative luminance of at least 0.1 where
//              the darker side is below 0.8 (WCAG 2.x general flash: more than 3 a second fails), each change made
//              within 0.1 s (a strobe; a smooth beat pulse is not a flash here)
//   flash_full the same over the whole screen. The verdict "flashing" uses this one (Peter 2026-12-16: only
//              full-screen flashes count); more than 3 in a cell alone is the warning "local flashes"
//   pulse      the same count with every change, slow ones too (WCAG's own count): "pulsing" above 3
//   cpu / gpu  ms a frame: the preset's code; the GPU at the screening size

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "audio/AudioFileSource.hpp"
#include "milk/MilkAudio.hpp"
#include "milk/MilkShader.hpp"
#include "milk/Preset.hpp"
#include "milk/PresetFile.hpp"
#include "render/GpuPoison.hpp"
#include "render/ImageFiles.hpp"
#include "render/MilkPipeline.hpp"

extern char** environ;

using namespace reforce;
namespace fs = std::filesystem;

namespace {

int usage() {
    std::fprintf(stderr,
                 "usage: reforce-milk-screen DIR --audio FILE [--out DIR] [--start S] [--seconds S] [--fps F]\n"
                 "                           [--size WxH] [--jobs N] [--only TEXT] [--limit N] [--redo] [--time0 S]\n");
    return 2;
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string idOf(const std::string& rel) {  // FNV-1a, hex: the thumbnail's file name
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : rel) {
        h ^= c;
        h *= 1099511628211ull;
    }
    char buf[20];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

std::string clean(std::string s) {  // one TSV field
    for (char& c : s)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

struct Args {
    std::string dir, audio, out;
    double start = 30, seconds = 16, fps = 60;
    // The presets' clock at their first frame: the app's per-preset clock (the `clock` choice's default) starts one
    // frame in, so presets that divide by the time there don't go black. --time0 60 is like MilkDrop's running clock.
    double time0 = 1.0 / 60.0;
    int w = 320, h = 180, jobs = 0, limit = 0;
    std::string only;
    bool redo = false;
    int shard = -1, shards = 0;  // a worker: its share of the list
    std::string part;            // a worker's output
};

struct Entry {
    std::string path, rel;
};

std::vector<Entry> scan(const fs::path& dir, const fs::path& out) {
    std::vector<Entry> list;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path& p = it->path();
        if (p == out) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec) || lower(p.extension().string()) != ".milk") continue;
        fs::path rel = p.lexically_relative(dir);
        rel.replace_extension();
        list.push_back({p.string(), rel.generic_string()});
    }
    std::sort(list.begin(), list.end(), [](const Entry& a, const Entry& b) { return lower(a.rel) < lower(b.rel); });
    return list;
}

const char* kHeader =
    "rel\tverdict\twarnings\tluma_med\tluma_p90\tdetail_med\tmotion_med\tmotion_p90\tflash\tflash_full\tpulse\t"
    "cpu_avg\tcpu_max\tgpu_avg\twarp\tcomp\tproblems\tthumb\n";

// Rows already done (first field) in a TSV.
std::set<std::string> doneIn(const fs::path& tsv) {
    std::set<std::string> done;
    std::ifstream in(tsv);
    std::string line;
    while (std::getline(in, line)) {
        const auto tab = line.find('\t');
        if (tab != std::string::npos && line.compare(0, tab, "rel") != 0) done.insert(line.substr(0, tab));
    }
    return done;
}

double pct(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, std::size_t(p * double(v.size() - 1) + 0.5))];
}

// Flashes in the busiest one-second window of a relative luminance series (WCAG 2.x general flash: opposing changes
// of at least 0.1, the darker side below 0.8, two make a flash). `all`: every such change, a smooth beat pulse too;
// `hard`: only changes that happen within `hardFrames` (a strobe, not a pulse).
struct Flashes {
    double all = 0, hard = 0;
};
Flashes flashesPerSecond(const std::vector<float>& L, double fps, int hardFrames) {
    std::vector<int> all, hard;  // frame index of each transition
    if (L.empty()) return {};
    float ext = L[0];  // the extreme of the current swing ...
    int extAt = 0;     // ... and when it was reached
    int dir = 0;       // +1 rising, -1 falling, 0 not known yet
    for (std::size_t i = 1; i < L.size(); ++i) {
        const float v = L[i];
        if ((dir == 1 && v >= ext) || (dir == -1 && v <= ext)) {
            ext = v;  // the swing goes on
            extAt = int(i);
            continue;
        }
        // Against the swing (or the first move): a transition once it is big enough.
        if (std::fabs(v - ext) >= 0.1f && std::min(v, ext) < 0.8f) {
            all.push_back(int(i));
            if (int(i) - extAt <= hardFrames) hard.push_back(int(i));
            dir = v > ext ? 1 : -1;
            ext = v;
            extAt = int(i);
        }
    }
    const int window = std::max(1, int(std::lround(fps)));
    auto busiest = [&](const std::vector<int>& t) {
        int best = 0;
        std::size_t lo = 0;
        for (std::size_t hi = 0; hi < t.size(); ++hi) {
            while (t[hi] - t[lo] >= window) ++lo;
            best = std::max(best, int(hi - lo + 1));
        }
        return best / 2.0;
    };
    return {busiest(all), busiest(hard)};
}

// One preset: render, measure, write a row (and the thumbnail).
std::string screenOne(const Args& a, const Entry& e, MTL::Device* device, MTL::CommandQueue* queue,
                      render::MilkPipeline& pipe, MTL::Texture* target, const std::vector<float>& pcm,
                      double sampleRate, const fs::path& thumbs) {
    const std::string id = idOf(e.rel);
    auto row = [&](const std::string& verdict, const std::string& warnings, const std::string& metrics,
                   const std::string& warp, const std::string& comp, const std::string& problems,
                   const std::string& thumb) {
        return clean(e.rel) + "\t" + verdict + "\t" + warnings + "\t" + metrics + "\t" + warp + "\t" + comp + "\t" +
               clean(problems) + "\t" + thumb + "\n";
    };
    const std::string noMetrics = "\t\t\t\t\t\t\t\t\t\t";
    auto file = milk::PresetFile::load(e.path);
    if (!file) return row("broken", "", noMetrics, "", "", "cannot read the file", "");
    milk::Preset preset(*file, 1);

    std::string warp = "none", comp = "none", problems;
    std::unique_ptr<render::MilkShaders> shaders;
    bool shaderFailed = false;
    if (preset.hasWarpShader() || preset.hasCompShader()) {
        milk::TranslatedShader tw, tc;
        if (preset.hasWarpShader()) tw = milk::translateShader(preset.warpShader(), milk::ShaderKind::Warp);
        if (preset.hasCompShader()) tc = milk::translateShader(preset.compShader(), milk::ShaderKind::Comp);
        render::MilkPipeline::TextureDirs dirs;
        dirs.presetDir = fs::path(e.path).parent_path().string();
        std::error_code ec;
        const fs::path tex = fs::path(a.dir) / "textures";
        if (fs::is_directory(tex, ec)) dirs.texturesDir = tex.string();
        shaders = pipe.makeShaders(preset.hasWarpShader() ? &tw : nullptr, preset.hasCompShader() ? &tc : nullptr, dirs,
                                   1);
        if (preset.hasWarpShader()) warp = shaders->hasWarp() ? "ok" : "failed";
        if (preset.hasCompShader()) comp = shaders->hasComp() ? "ok" : "failed";
        shaderFailed = warp == "failed" || comp == "failed";
        problems = shaders->problems();
    }
    if (!preset.diagnostics().empty())
        problems += std::to_string(preset.diagnostics().size()) + " code block(s) did not compile; ";

    {
        MTL::CommandBuffer* cmd = queue->commandBuffer();
        pipe.clear(cmd);
        cmd->commit();
        cmd->waitUntilCompleted();
    }
    milk::MilkAudio audio;
    const int frames = std::max(1, int(a.seconds * a.fps));
    const int warm = int(2.0 * a.fps);
    const std::size_t W = std::size_t(a.w), H = std::size_t(a.h);
    std::vector<std::uint8_t> px(W * H * 4);
    std::vector<float> lumaPrev(W * H, 0.0f), luma(W * H);
    // sRGB -> linear, by byte.
    static std::array<float, 256> lin = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const float c = float(i) / 255.0f;
            t[std::size_t(i)] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    std::vector<double> lumaMean, detail, motion;
    std::array<std::vector<float>, 9> cells;
    std::vector<float> full;
    double cpuSum = 0, cpuMax = 0, gpuSum = 0;
    int gpuN = 0;
    const int thumbsAt[6] = {warm + (frames - warm) * 1 / 12, warm + (frames - warm) * 3 / 12,
                             warm + (frames - warm) * 5 / 12, warm + (frames - warm) * 7 / 12,
                             warm + (frames - warm) * 9 / 12, warm + (frames - warm) * 11 / 12};
    const std::size_t TW = W / 2, TH = H / 2;
    std::vector<std::uint8_t> strip(TW * 6 * TH * 4, 0);
    milk::FrameOut out;
    std::size_t sample = std::size_t(std::max(0.0, a.start) * sampleRate);
    double debt = 0;
    std::string verdictOverride;
    for (int f = 0; f < frames; ++f) {
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        debt += sampleRate / a.fps;
        const auto n = std::size_t(debt);
        debt -= double(n);
        if (sample + n <= pcm.size()) audio.pushMono(pcm.data() + sample, n);
        sample += n;
        audio.update(1.0 / a.fps);
        milk::FrameInput in;
        in.time = a.time0 + double(f) / a.fps;
        in.frame = int(std::lround(a.time0 * a.fps)) + f;
        in.fps = a.fps;
        in.progress = double(f) / double(frames);
        in.width = a.w;
        in.height = a.h;
        in.audio = &audio.data();
        const auto c0 = std::chrono::steady_clock::now();
        preset.frame(in, out);
        const double cpu = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        MTL::CommandBuffer* cmd = queue->commandBuffer();
        pipe.encode(cmd, out, target, shaders.get());
        cmd->commit();
        cmd->waitUntilCompleted();
        const double gpu = (cmd->GPUEndTime() - cmd->GPUStartTime()) * 1000.0;
        if (f >= warm) {
            cpuSum += cpu;
            cpuMax = std::max(cpuMax, cpu);
            if (gpu > 0) {
                gpuSum += gpu;
                ++gpuN;
            }
        }
        if (cpu > 250) {  // a preset this slow is no use live; do not wait for it
            pool->release();
            verdictOverride = "slow";
            break;
        }
        if (f < warm) {
            pool->release();
            continue;
        }
        target->getBytes(px.data(), NS::UInteger(W * 4), MTL::Region(0, 0, NS::UInteger(W), NS::UInteger(H)), 0);
        double sum = 0, sum2 = 0, diff = 0, linSum = 0;
        std::array<double, 9> cellSum{};
        for (std::size_t y = 0; y < H; ++y)
            for (std::size_t x = 0; x < W; ++x) {
                const std::uint8_t* p = &px[(y * W + x) * 4];  // BGRA
                const float yv = (0.2126f * p[2] + 0.7152f * p[1] + 0.0722f * p[0]) / 255.0f;
                const float lv = 0.2126f * lin[p[2]] + 0.7152f * lin[p[1]] + 0.0722f * lin[p[0]];
                luma[y * W + x] = yv;
                sum += yv;
                sum2 += double(yv) * yv;
                diff += std::fabs(yv - lumaPrev[y * W + x]);
                linSum += lv;
                cellSum[(y * 3 / H) * 3 + (x * 3 / W)] += lv;
            }
        const double N = double(W * H);
        const double mean = sum / N;
        lumaMean.push_back(mean);
        detail.push_back(std::sqrt(std::max(0.0, sum2 / N - mean * mean)));
        if (f > warm) motion.push_back(diff / N);
        std::swap(luma, lumaPrev);
        for (std::size_t c = 0; c < 9; ++c) cells[c].push_back(float(cellSum[c] / (N / 9.0)));
        full.push_back(float(linSum / N));
        for (int k = 0; k < 6; ++k)
            if (f == thumbsAt[k])
                for (std::size_t y = 0; y < TH; ++y)
                    for (std::size_t x = 0; x < TW; ++x)
                        for (std::size_t c = 0; c < 4; ++c) {
                            const auto at = [&](std::size_t xx, std::size_t yy) { return int(px[(yy * W + xx) * 4 + c]); };
                            const int v = (at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) +
                                           at(2 * x + 1, 2 * y + 1) + 2) / 4;
                            strip[(y * TW * 6 + std::size_t(k) * TW + x) * 4 + c] = std::uint8_t(c == 3 ? 255 : v);
                        }
        pool->release();
    }
    const int measured = int(lumaMean.size());
    const double cpuAvg = measured > 0 ? cpuSum / measured : cpuMax;
    const double gpuAvg = gpuN > 0 ? gpuSum / gpuN : 0;
    const int hardFrames = std::max(1, int(std::lround(0.1 * a.fps)));
    double flash = 0, pulse = 0;
    for (const auto& c : cells) {
        const Flashes fl = flashesPerSecond(c, a.fps, hardFrames);
        flash = std::max(flash, fl.hard);
        pulse = std::max(pulse, fl.all);
    }
    const double flashFull = flashesPerSecond(full, a.fps, hardFrames).hard;
    const double lumaMed = pct(lumaMean, 0.5), lumaP90 = pct(lumaMean, 0.9), detailMed = pct(detail, 0.5);
    const double motionMed = pct(motion, 0.5), motionP90 = pct(motion, 0.9);

    // The verdict: the first problem found; smaller ones are warnings. Flashes are measured (flash, flash_full, pulse)
    // but never reject or warn (Peter 2026-12-17: "I don't want a flash rule at all").
    std::string verdict = "pass";
    std::vector<std::string> warn;
    if (!verdictOverride.empty()) verdict = verdictOverride;
    else if (shaderFailed) verdict = "broken";
    else if (lumaP90 < 0.03) verdict = "black";
    else if (motionP90 < 0.0015) verdict = "static";
    else if (detailMed < 0.015) verdict = "flat";
    else if (cpuAvg > 4.0) verdict = "slow";
    if (verdict == "pass" && lumaMed < 0.06) warn.push_back("dark");
    if (verdict == "pass" && motionMed < 0.003) warn.push_back("slow-moving");
    if (problems.find("texture") != std::string::npos) warn.push_back("missing texture");
    if (!preset.diagnostics().empty()) warn.push_back("code errors");
    if (cpuAvg > 2.0 && verdict != "slow") warn.push_back("heavy");
    std::string warnings;
    for (const auto& w : warn) warnings += (warnings.empty() ? "" : ",") + w;

    std::string thumb;
    if (measured > 0) {
        thumb = id + ".png";
        render::writePngBgra8((thumbs / thumb).string(), strip.data(), int(TW * 6), int(TH), TW * 6 * 4);
    }
    char m[512];
    std::snprintf(m, sizeof m, "%.4f\t%.4f\t%.4f\t%.5f\t%.5f\t%.1f\t%.1f\t%.1f\t%.2f\t%.2f\t%.3f", lumaMed,
                  lumaP90, detailMed, motionMed, motionP90, flash, flashFull, pulse, cpuAvg, cpuMax, gpuAvg);
    return row(verdict, warnings, m, warp, comp, problems, thumb);
}

// A worker: its share of the presets not done yet, one row each, appended to `part`.
int worker(const Args& a) {
    const fs::path out = a.out;
    const fs::path thumbs = out / "thumbs";
    std::vector<Entry> list = scan(a.dir, out);
    std::set<std::string> done = a.redo ? std::set<std::string>{} : doneIn(out / "screen.tsv");
    for (const auto& d : doneIn(a.part)) done.insert(d);
    std::vector<Entry> mine;
    std::size_t k = 0;
    for (const auto& e : list) {
        if (!a.only.empty() && lower(e.rel).find(lower(a.only)) == std::string::npos) continue;
        if (a.limit > 0 && k >= std::size_t(a.limit)) break;
        if (int(k++ % std::size_t(a.shards)) != a.shard) continue;
        if (!done.count(clean(e.rel))) mine.push_back(e);
    }
    audio::AudioFileSource src;
    audio::FileOptions fo;
    fo.path = a.audio;
    fo.ringCapacity = 1u << 20;
    if (!src.open(fo)) {
        std::fprintf(stderr, "reforce-milk-screen: cannot open %s\n", a.audio.c_str());
        return 1;
    }
    const std::size_t need = std::size_t((a.start + a.seconds + 1) * src.sampleRate());
    std::vector<float> pcm(need, 0.0f);
    for (std::size_t got = 0; got < need;) {  // (zeros past the end of the file)
        const std::size_t n = std::min<std::size_t>(1u << 16, need - got);
        src.advance(n);
        const std::size_t r = src.ring().read(pcm.data() + got, n);
        if (r == 0) break;
        got += r;
    }
    MTL::Device* device = MTL::CreateSystemDefaultDevice();
    if (!device) return 1;
    MTL::CommandQueue* queue = device->newCommandQueue();
    render::MilkPipeline pipe(device, std::uint32_t(a.w), std::uint32_t(a.h), true, 1);  // 16-bit, as the app
    MTL::TextureDescriptor* td =
        MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, NS::UInteger(a.w), NS::UInteger(a.h), false);
    td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    td->setStorageMode(MTL::StorageModeShared);
    MTL::Texture* target = render::makeTexture(device, td);
    const fs::path current = a.part + ".current";
    for (const auto& e : mine) {
        { std::ofstream(current) << e.rel; }  // who to blame if this crashes the worker
        std::string r;
        try {
            r = screenOne(a, e, device, queue, pipe, target, pcm, src.sampleRate(), thumbs);
        } catch (const std::exception& ex) {
            r = clean(e.rel) + "\tbroken\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t" + clean(ex.what()) + "\t\n";
        }
        std::ofstream(a.part, std::ios::app) << r;
    }
    std::error_code ec;
    fs::remove(current, ec);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    Args a;
    a.dir = argv[1];
    for (int i = 2; i < argc; ++i) {
        const std::string s = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        if (s == "--redo") {
            a.redo = true;
            continue;
        }
        const char* v = next();
        if (!v) return usage();
        if (s == "--audio") a.audio = v;
        else if (s == "--out") a.out = v;
        else if (s == "--start") a.start = std::atof(v);
        else if (s == "--time0") a.time0 = std::max(0.0, std::atof(v));
        else if (s == "--seconds") a.seconds = std::max(4.0, std::atof(v));
        else if (s == "--fps") a.fps = std::max(10.0, std::atof(v));
        else if (s == "--size") {
            if (std::sscanf(v, "%dx%d", &a.w, &a.h) != 2 || a.w < 16 || a.h < 16) return usage();
            a.w &= ~1;
            a.h &= ~1;
        } else if (s == "--jobs") a.jobs = std::atoi(v);
        else if (s == "--only") a.only = v;
        else if (s == "--limit") a.limit = std::atoi(v);
        else if (s == "--shard") {
            if (std::sscanf(v, "%d/%d", &a.shard, &a.shards) != 2) return usage();
        } else if (s == "--part") a.part = v;
        else return usage();
    }
    if (a.audio.empty()) return usage();
    if (a.out.empty()) a.out = (fs::path(a.dir) / "screen").string();
    std::error_code ec;
    fs::create_directories(fs::path(a.out) / "thumbs", ec);
    if (a.shard >= 0) return worker(a);

    // The coordinator: N workers, restarted past a preset that crashes one, then one merged, sorted screen.tsv.
    const int jobs = a.jobs > 0 ? a.jobs : std::max(1, int(std::thread::hardware_concurrency()) / 2);
    const fs::path out = a.out;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::string> parts;
    for (int k = 0; k < jobs; ++k) parts.push_back((out / ("part-" + std::to_string(k) + ".tsv")).string());
    auto spawn = [&](int k) -> pid_t {
        std::vector<std::string> args = {argv[0], a.dir, "--audio", a.audio, "--out", a.out,
                                         "--start", std::to_string(a.start), "--seconds", std::to_string(a.seconds),
                                         "--fps", std::to_string(a.fps), "--time0", std::to_string(a.time0),
                                         "--size", std::to_string(a.w) + "x" + std::to_string(a.h),
                                         "--shard", std::to_string(k) + "/" + std::to_string(jobs), "--part", parts[std::size_t(k)]};
        if (!a.only.empty()) args.insert(args.end(), {"--only", a.only});
        if (a.limit > 0) args.insert(args.end(), {"--limit", std::to_string(a.limit)});
        if (a.redo) args.push_back("--redo");
        std::vector<char*> cargv;
        for (auto& s : args) cargv.push_back(s.data());
        cargv.push_back(nullptr);
        pid_t pid = 0;
        if (posix_spawn(&pid, argv[0], nullptr, nullptr, cargv.data(), environ) != 0) return -1;
        return pid;
    };
    std::map<pid_t, int> running;
    std::vector<int> crashes(std::size_t(jobs), 0);
    for (int k = 0; k < jobs; ++k)
        if (pid_t p = spawn(k); p > 0) running[p] = k;
    while (!running.empty()) {
        int status = 0;
        const pid_t p = waitpid(-1, &status, 0);
        if (p <= 0) break;
        auto it = running.find(p);
        if (it == running.end()) continue;
        const int k = it->second;
        running.erase(it);
        const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
        const fs::path current = parts[std::size_t(k)] + ".current";
        if (!ok && fs::exists(current) && crashes[std::size_t(k)] < 50) {
            std::string rel;
            std::getline(std::ifstream(current), rel);
            std::fprintf(stderr, "reforce-milk-screen: %s crashed its worker; going on after it\n", rel.c_str());
            std::ofstream(parts[std::size_t(k)], std::ios::app)
                << clean(rel) << "\tcrashed\t\t\t\t\t\t\t\t\t\t\t\t\t\t\tthe worker crashed on this preset\t\n";
            fs::remove(current, ec);
            ++crashes[std::size_t(k)];
            if (pid_t q = spawn(k); q > 0) running[q] = k;
        }
    }
    // Merge: the old rows (unless --redo replaced them), then the parts.
    std::map<std::string, std::string> rows;
    auto readRows = [&](const fs::path& f) {
        std::ifstream in(f);
        std::string line;
        while (std::getline(in, line)) {
            const auto tab = line.find('\t');
            if (tab == std::string::npos || line.compare(0, tab, "rel") == 0) continue;
            rows[line.substr(0, tab)] = line;
        }
    };
    readRows(out / "screen.tsv");
    for (const auto& p : parts) readRows(p);
    {
        std::ofstream o(out / "screen.tsv.tmp");
        o << kHeader;
        for (const auto& [rel, line] : rows) o << line << "\n";
    }
    fs::rename(out / "screen.tsv.tmp", out / "screen.tsv", ec);
    for (const auto& p : parts) fs::remove(p, ec);
    std::map<std::string, int> counts;
    for (const auto& [rel, line] : rows) {
        const auto t1 = line.find('\t'), t2 = line.find('\t', t1 + 1);
        ++counts[line.substr(t1 + 1, t2 - t1 - 1)];
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%zu presets screened (%.0f s):", rows.size(), secs);
    for (const auto& [v, n] : counts) std::printf(" %s %d", v.c_str(), n);
    std::printf("\n%s\n", (out / "screen.tsv").string().c_str());
    return 0;
}
