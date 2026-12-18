// reforce-milk: renders a MilkDrop preset offline (docs/milkdrop-design.md, route B). No window, no Syphon, no audio
// output: safe to run next to a live reforce.
//
//   reforce-milk PRESET.milk [--audio FILE] [--seconds S | --frames N] [--fps F] [--size WxH] [--canvas WxH]
//                [--mesh XxY] [--every K] [--out DIR] [--start S] [--hp] [--seed N]
//
//   --audio    any file ExtAudioFile reads (silence without one); --start skips into it
//   --size     the PNGs' size (default 1280x720); --canvas the feedback images' size (default: --size)
//   --every    writes every Kth frame (default: only the last); names are DIR/NNNNN.png
//   --hp       16-bit feedback (the app's default) instead of MilkDrop's 8 bits
// Prints the preset's diagnostics (code that did not compile; shaders it cannot run yet) and the CPU time per frame.
#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "audio/AudioFileSource.hpp"
#include "milk/CompareRandom.hpp"
#include "milk/MilkAudio.hpp"
#include "milk/Preset.hpp"
#include "render/GpuPoison.hpp"
#include "render/ImageFiles.hpp"
#include "render/MilkPipeline.hpp"

using namespace reforce;

namespace {

bool parseSize(const char* s, int& w, int& h) { return std::sscanf(s, "%dx%d", &w, &h) == 2 && w > 0 && h > 0; }

int usage() {
    std::fprintf(stderr,
                 "usage: reforce-milk PRESET.milk [--audio FILE] [--seconds S | --frames N] [--fps F] [--size WxH]\n"
                 "                    [--canvas WxH] [--mesh XxY] [--every K] [--out DIR] [--start S] [--time0 S] [--hp] [--feed]\n"
                 "                    [--seed N]\n"
                 "                    [--full-hue] [--half-texel] [--flat-blur] [--projectm-noise] [--projectm-wave-alpha] [--projectm-wrap] [--projectm-dots]\n"
                 "                    [--projectm-vectors] [--projectm-audio] [--projectm-code] [--projectm-decay] [--projectm-mesh]\n"
                 "                    [--projectm-edges] [--projectm-waves] [--projectm-colors] [--projectm-vol] [--exact-math]\n"
                 "                    [--milkdrop-audio] [--milkdrop-decay] [--milkdrop-colors] [--milkdrop-vectors]\n"
                 "                    [--milkdrop-vol] [--wave-dimmed]\n"
                 "                    (projectM's choices)\n"
                 "                    [--compare S] [--f32 FILE]   (comparing with the patched projectM)\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    std::string presetPath = argv[1], audioPath, outDir = ".";
    int frames = 0, every = 0, w = 1280, h = 720, cw = 0, ch = 0, meshX = 48, meshY = 36;
    double fps = 60.0, seconds = 10.0, start = 0.0, time0 = 1.0 / 60.0;  // time0: as the app (one frame in)
    bool hp = false, feed = false;
    unsigned long long seed = 1;
    std::string f32Path;  // --f32 FILE: raw float32 stereo at 44.1 kHz, 735 frames a frame (what pm_ref feeds projectM)
    bool compare = false;  // --compare S: the random values a patched projectM draws too (milk/CompareRandom.hpp)
    bool projectMWaveAlpha = false, projectMDots = false, projectMVectors = false, exactMath = false;
    bool projectMAudio = false, projectMCode = false, projectMDecay = false, projectMMesh = false, projectMWaves = false,
         projectMColors = false, projectMVol = true;  // vol: the app's default
    // MilkDrop's exact side where reforce's fix is the default (the projectM flags win over these)
    bool milkDropAudio = false, milkDropDecay = false, milkDropColors = false, milkDropVectors = false, waveWindowCanvas = true;
    render::MilkPipeline::Options pipeOpts;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        const char* v = nullptr;
        if (a == "--hp") {
            hp = true;
            continue;
        }
        if (a == "--milkdrop-audio" || a == "--milkdrop-decay" || a == "--milkdrop-colors" || a == "--milkdrop-vectors" ||
            a == "--milkdrop-vol" || a == "--wave-dimmed") {
            if (a == "--wave-dimmed") waveWindowCanvas = false;
            if (a == "--milkdrop-vectors") milkDropVectors = true;
            if (a == "--milkdrop-vol") projectMVol = false;
            if (a == "--milkdrop-audio") milkDropAudio = true;
            if (a == "--milkdrop-decay") milkDropDecay = true;
            if (a == "--milkdrop-colors") milkDropColors = true;
            continue;
        }
        if (a == "--full-hue" || a == "--half-texel" || a == "--flat-blur" || a == "--projectm-noise" ||
            a == "--projectm-wave-alpha" || a == "--projectm-wrap" || a == "--projectm-dots" || a == "--projectm-vectors" ||
            a == "--exact-math" || a == "--projectm-audio" || a == "--projectm-code" || a == "--projectm-decay" ||
            a == "--projectm-mesh" || a == "--projectm-edges" || a == "--projectm-waves" || a == "--projectm-colors" ||
            a == "--projectm-vol") {
            if (a == "--projectm-audio") projectMAudio = true;
            if (a == "--projectm-code") projectMCode = true;
            if (a == "--projectm-decay") projectMDecay = true;
            if (a == "--projectm-mesh") projectMMesh = true;
            if (a == "--projectm-edges") pipeOpts.projectMEdges = true;
            if (a == "--projectm-waves") projectMWaves = true;
            if (a == "--projectm-colors") projectMColors = true;
            if (a == "--projectm-vol") projectMVol = true;
            if (a == "--exact-math") exactMath = true;
            if (a == "--projectm-noise") pipeOpts.projectMNoiseVolume = true;
            if (a == "--projectm-wrap") pipeOpts.projectMWarpWrap = true;
            if (a == "--projectm-wave-alpha") projectMWaveAlpha = true;
            if (a == "--projectm-dots") projectMDots = true;
            if (a == "--projectm-vectors") projectMVectors = true;
            if (a == "--full-hue") pipeOpts.fullHueShade = true;
            if (a == "--half-texel") pipeOpts.halfTexelComposite = true;
            if (a == "--flat-blur") pipeOpts.flatCloseBlur = true;
            continue;
        }
        if (a == "--feed") {  // write the feedback image (before the composite) as well, as fNNNNN.png
            feed = true;
            continue;
        }
        if (!(v = next())) return usage();
        if (a == "--audio") audioPath = v;
        else if (a == "--seconds") seconds = std::atof(v);
        else if (a == "--frames") frames = std::atoi(v);
        else if (a == "--fps") fps = std::atof(v);
        else if (a == "--size") { if (!parseSize(v, w, h)) return usage(); }
        else if (a == "--canvas") { if (!parseSize(v, cw, ch)) return usage(); }
        else if (a == "--mesh") { if (!parseSize(v, meshX, meshY)) return usage(); }
        else if (a == "--every") every = std::atoi(v);
        else if (a == "--out") outDir = v;
        else if (a == "--start") start = std::atof(v);
        else if (a == "--time0") time0 = std::atof(v);  // the clock at the first frame (MilkDrop's runs from its start)
        else if (a == "--seed") seed = std::strtoull(v, nullptr, 10);
        else if (a == "--f32") f32Path = v;
        else if (a == "--compare") { seed = std::strtoul(v, nullptr, 10) & 0xFFFFFFFFu; compare = true; }
        else return usage();
    }
    if (frames <= 0) frames = std::max(1, int(seconds * fps + 0.5));
    if (cw <= 0) {
        cw = w;
        ch = h;
    }

    auto file = milk::PresetFile::load(presetPath);
    if (!file) {
        std::fprintf(stderr, "reforce-milk: cannot read %s\n", presetPath.c_str());
        return 1;
    }
    // Comparing: rand() is MilkDrop's (and projectM's) one stream from its fixed start; the rest from the seed.
    milk::Preset preset(*file, compare ? milk::eel::kMilkDropRandSeed : seed);
    if (compare)
        preset.setHueOffsets({milk::compare::hueOffset(std::uint32_t(seed), 0), milk::compare::hueOffset(std::uint32_t(seed), 1),
                              milk::compare::hueOffset(std::uint32_t(seed), 2), milk::compare::hueOffset(std::uint32_t(seed), 3)});
    for (const auto& d : preset.diagnostics()) std::fprintf(stderr, "  code: %s\n", d.c_str());

    audio::AudioFileSource src;
    bool haveAudio = false;
    if (!audioPath.empty()) {
        audio::FileOptions fo;
        fo.path = audioPath;
        fo.ringCapacity = 1u << 20;
        if (!src.open(fo)) {
            std::fprintf(stderr, "reforce-milk: cannot open %s: %s\n", audioPath.c_str(), src.lastError().c_str());
            return 1;
        }
        haveAudio = true;
    }
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);

    MTL::Device* device = MTL::CreateSystemDefaultDevice();
    if (!device) {
        std::fprintf(stderr, "reforce-milk: no Metal device\n");
        return 1;
    }
    MTL::CommandQueue* queue = device->newCommandQueue();
    render::MilkPipeline pipe(device, std::uint32_t(cw), std::uint32_t(ch), hp, seed);
    pipe.setOptions(pipeOpts);
    if (compare) pipe.setCompareSeed(std::uint32_t(seed));
    pipe.setExactMath(exactMath);
    // The preset's shaders (the app does this off the render thread).
    std::unique_ptr<render::MilkShaders> shaders;
    if (preset.hasWarpShader() || preset.hasCompShader()) {
        const auto t0 = std::chrono::steady_clock::now();
        milk::TranslatedShader warp, comp;
        if (preset.hasWarpShader()) warp = milk::translateShader(preset.warpShader(), milk::ShaderKind::Warp);
        if (preset.hasCompShader()) comp = milk::translateShader(preset.compShader(), milk::ShaderKind::Comp);
        render::MilkPipeline::TextureDirs dirs;
        dirs.presetDir = std::filesystem::path(presetPath).parent_path().string();
        if (const char* home = std::getenv("HOME")) {
            const std::string t = std::string(home) + "/reforce/milkdrop/textures";
            if (std::filesystem::is_directory(t, ec)) dirs.texturesDir = t;
        }
        shaders = pipe.makeShaders(preset.hasWarpShader() ? &warp : nullptr, preset.hasCompShader() ? &comp : nullptr,
                                   dirs, seed);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::fprintf(stderr, "  shaders: warp %s, comp %s, blur %d (%.0f ms)\n",
                     preset.hasWarpShader() ? (shaders->hasWarp() ? "on" : "FAILED") : "none",
                     preset.hasCompShader() ? (shaders->hasComp() ? "on" : "FAILED") : "none", shaders->blurLevel(), ms);
        if (!shaders->problems().empty()) std::fprintf(stderr, "%s", shaders->problems().c_str());
    }
    MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, NS::UInteger(w),
                                                                             NS::UInteger(h), false);
    td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    td->setStorageMode(device->hasUnifiedMemory() ? MTL::StorageModeShared : MTL::StorageModeManaged);
    MTL::Texture* target = render::makeTexture(device, td);
    MTL::Texture* feedCopy = nullptr;
    MTL::Texture* blurCopy = nullptr;
    if (feed && !hp) {
        MTL::TextureDescriptor* fd = MTL::TextureDescriptor::texture2DDescriptor(
            MTL::PixelFormatBGRA8Unorm, NS::UInteger(cw), NS::UInteger(ch), false);
        fd->setStorageMode(MTL::StorageModeShared);
        feedCopy = render::makeTexture(device, fd);
        MTL::Texture* b1 = pipe.blurImage(1);
        MTL::TextureDescriptor* bd = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, b1->width(),
                                                                                 b1->height(), false);
        bd->setStorageMode(MTL::StorageModeShared);
        blurCopy = render::makeTexture(device, bd);
    }
    {
        MTL::CommandBuffer* cmd = queue->commandBuffer();
        pipe.clear(cmd);
        cmd->commit();
        cmd->waitUntilCompleted();
    }

    milk::MilkAudio audio;
    audio.setProjectM(projectMAudio);
    audio.setFixed(!milkDropAudio);
    std::vector<float> samples, f32;
    if (!f32Path.empty()) {
        if (FILE* fp = std::fopen(f32Path.c_str(), "rb")) {
            std::fseek(fp, 0, SEEK_END);
            f32.resize(std::size_t(std::ftell(fp)) / 4);
            std::fseek(fp, 0, SEEK_SET);
            f32.resize(std::fread(f32.data(), 4, f32.size(), fp));
            std::fclose(fp);
        } else {
            std::fprintf(stderr, "reforce-milk: cannot read %s\n", f32Path.c_str());
            return 1;
        }
    }
    double sampleDebt = 0.0;
    if (haveAudio && start > 0) {
        const auto skip = std::size_t(start * src.sampleRate());
        std::size_t done = 0;
        samples.resize(1u << 16);
        while (done < skip) {
            const std::size_t n = std::min(samples.size(), skip - done);
            src.advance(n);
            src.ring().read(samples.data(), n);
            done += n;
        }
    }
    std::vector<std::uint8_t> pixels(std::size_t(w) * std::size_t(h) * 4);
    milk::FrameOut out;
    double cpuSum = 0, cpuMax = 0, gpuSum = 0;
    int written = 0;
    for (int f = 0; f < frames; ++f) {
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        const auto c0 = std::chrono::steady_clock::now();
        if (haveAudio) {
            sampleDebt += src.sampleRate() / fps;
            const auto n = std::size_t(sampleDebt);
            sampleDebt -= double(n);
            samples.resize(n);
            src.advance(n);
            const std::size_t got = src.ring().read(samples.data(), n);
            audio.pushMono(samples.data(), got);
        } else if (!f32.empty()) {
            const std::size_t at = std::size_t(f) * 735 * 2;
            if (at + 735 * 2 <= f32.size()) audio.pushStereo(f32.data() + at, 735);
        }
        audio.update(compare && f == 0 ? 0.0 : 1.0 / fps);  // projectM: no time has passed at its first frame
        milk::FrameInput in;
        in.time = time0 + double(f) / fps;
        in.frame = int(std::lround(time0 * fps)) + f;
        in.fps = fps;
        in.progress = double(f) / double(frames);
        in.width = cw;
        in.height = ch;
        in.meshX = meshX;
        in.meshY = meshY;
        in.audio = &audio.data();
        in.projectMWaveAlpha = projectMWaveAlpha;
        in.projectMDots = projectMDots;
        in.projectMVectors = projectMVectors;
        in.projectMDecay = projectMDecay;
        in.fixedDecay = !milkDropDecay;
        in.fixedColors = !milkDropColors;
        in.waveWindowCanvas = waveWindowCanvas;
        in.fixedVectors = !milkDropVectors;
        in.projectMMesh = projectMMesh;
        in.projectMWaves = projectMWaves;
        in.projectMColors = projectMColors;
        in.projectMVol = projectMVol;
        in.projectMCode = projectMCode;
        preset.frame(in, out);
        const double cpu = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        cpuSum += cpu;
        cpuMax = std::max(cpuMax, cpu);
        MTL::CommandBuffer* cmd = queue->commandBuffer();
        pipe.encode(cmd, out, target, shaders.get());
        const bool write = every > 0 ? (f % every == every - 1) : (f == frames - 1);
        if (write && feedCopy) {
            MTL::BlitCommandEncoder* b = cmd->blitCommandEncoder();
            b->copyFromTexture(pipe.image(), feedCopy);
            b->copyFromTexture(pipe.blurImage(1), blurCopy);
            b->endEncoding();
        }
        cmd->commit();
        cmd->waitUntilCompleted();
        gpuSum += (cmd->GPUEndTime() - cmd->GPUStartTime()) * 1000.0;
        if (write && feedCopy) {
            std::vector<std::uint8_t> fp(std::size_t(cw) * std::size_t(ch) * 4);
            feedCopy->getBytes(fp.data(), NS::UInteger(cw) * 4, MTL::Region(0, 0, NS::UInteger(cw), NS::UInteger(ch)), 0);
            char name[32];
            std::snprintf(name, sizeof name, "f%05d.png", f);
            render::writePngBgra8((std::filesystem::path(outDir) / name).string(), fp.data(), cw, ch, std::size_t(cw) * 4);
            const int bw = int(blurCopy->width()), bh = int(blurCopy->height());
            std::vector<std::uint8_t> bp(std::size_t(bw) * std::size_t(bh) * 4);
            blurCopy->getBytes(bp.data(), NS::UInteger(bw) * 4, MTL::Region(0, 0, NS::UInteger(bw), NS::UInteger(bh)), 0);
            std::snprintf(name, sizeof name, "b%05d.png", f);
            render::writePngBgra8((std::filesystem::path(outDir) / name).string(), bp.data(), bw, bh, std::size_t(bw) * 4);
        }
        if (write) {
            target->getBytes(pixels.data(), NS::UInteger(w) * 4, MTL::Region(0, 0, NS::UInteger(w), NS::UInteger(h)), 0);
            char name[32];
            std::snprintf(name, sizeof name, "%05d.png", f);
            const std::string path = (std::filesystem::path(outDir) / name).string();
            if (!render::writePngBgra8(path, pixels.data(), w, h, std::size_t(w) * 4)) {
                std::fprintf(stderr, "reforce-milk: cannot write %s\n", path.c_str());
                pool->release();
                return 1;
            }
            ++written;
        }
        pool->release();
    }
    std::printf("%d frames, %d written to %s; preset CPU %.2f ms/frame (max %.2f), GPU %.2f ms/frame\n", frames,
                written, outDir.c_str(), cpuSum / frames, cpuMax, gpuSum / frames);
    target->release();
    if (feedCopy) feedCopy->release();
    if (blurCopy) blurCopy->release();
    queue->release();
    device->release();
    return 0;
}
