// reforce-milk-shaders: translate every warp and composite shader under a folder of .milk presets and report how
// many make it through each stage (docs/milkdrop-design.md). With --metal, also compile the MSL with Metal.
//
//   reforce-milk-shaders DIR [--metal] [--limit N] [--show-failures N] [--dump DIR]

#include "milk/MilkShader.hpp"
#include "milk/Preset.hpp"
#include "milk/PresetFile.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace milk = reforce::milk;

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s DIR [--metal] [--limit N] [--show-failures N] [--dump DIR [--dump-all]] [--info]\n", argv[0]);
        return 2;
    }
    const fs::path dir = argv[1];
    bool metal = false;
    std::size_t limit = 0;
    int show = 5;
    fs::path dump;
    bool dumpAll = false;
    bool info = false;  // print each shader's textures and uniforms
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--metal")
            metal = true;
        else if (a == "--limit" && i + 1 < argc)
            limit = std::strtoul(argv[++i], nullptr, 10);
        else if (a == "--show-failures" && i + 1 < argc)
            show = std::atoi(argv[++i]);
        else if (a == "--info")
            info = true;
        else if (a == "--dump" && i + 1 < argc)
            dump = argv[++i];
        else if (a == "--dump-all")  // every shader, not only the failures
            dumpAll = true;
    }

    std::vector<fs::path> files;
    for (const auto& e : fs::recursive_directory_iterator(dir))
        if (e.is_regular_file() && e.path().extension() == ".milk")
            files.push_back(e.path());
    std::sort(files.begin(), files.end());
    if (limit && files.size() > limit)
        files.resize(limit);

    MTL::Device* device = metal ? MTL::CreateSystemDefaultDevice() : nullptr;
    std::map<std::string, int> failures; // stage -> count
    int shaders = 0, ok = 0, metalOk = 0, shown = 0;
    double ms = 0;
    for (const auto& f : files) {
        const auto pf = milk::PresetFile::load(f.string());
        if (!pf)
            continue;
        const milk::Preset preset(*pf);
        for (int k = 0; k < 2; ++k) {
            const milk::ShaderKind kind = k == 0 ? milk::ShaderKind::Warp : milk::ShaderKind::Comp;
            const std::string& code = k == 0 ? preset.warpShader() : preset.compShader();
            if (code.empty())
                continue;
            ++shaders;
            const auto t0 = std::chrono::steady_clock::now();
            const milk::TranslatedShader t = milk::translateShader(code, kind);
            ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (info) {
                std::printf("== %s (%s) %s, blur %d, %u uniform bytes\n", f.filename().string().c_str(), k == 0 ? "warp" : "comp",
                            t.ok ? "ok" : t.error.c_str(), t.blurLevel, t.uniformBytes);
                for (const auto& tx : t.textures)
                    std::printf("   texture %u %s (%s)%s%s\n", tx.index, tx.name.c_str(), tx.baseName.c_str(), tx.clamp ? " clamp" : "",
                                tx.point ? " point" : "");
                for (const auto& u : t.uniforms) std::printf("   uniform %s @%u (%u)\n", u.name.c_str(), u.offset, u.size);
            }
            std::string stage;
            if (!t.ok) {
                stage = t.error.substr(0, t.error.find(':'));
            } else {
                ++ok;
                if (device) {
                    NS::Error* err = nullptr;
                    auto* src = NS::String::string(t.msl.c_str(), NS::UTF8StringEncoding);
                    MTL::Library* lib = device->newLibrary(src, nullptr, &err);
                    if (lib) {
                        ++metalOk;
                        lib->release();
                    } else {
                        stage = "metal";
                        if (shown < show && err)
                            std::fprintf(stderr, "%s\n", err->localizedDescription()->utf8String());
                    }
                }
            }
            if (!stage.empty()) {
                ++failures[stage];
                if (shown < show) {
                    ++shown;
                    std::fprintf(stderr, "== %s (%s): %s\n", f.filename().string().c_str(), k == 0 ? "warp" : "comp",
                                 t.error.substr(0, 600).c_str());
                }
            }
            if (!dump.empty() && (!stage.empty() || dumpAll)) {
                {
                    fs::create_directories(dump);
                    std::ofstream(dump / (f.stem().string() + (k == 0 ? ".warp" : ".comp") + ".txt"))
                        << t.error << "\n\n---- hlsl\n" << code << "\n\n---- glsl\n" << t.glsl << "\n\n---- msl\n" << t.msl;
                }
            }
        }
    }
    std::printf("presets %zu, shaders %d, translated %d (%.1f%%)", files.size(), shaders, ok, shaders ? 100.0 * ok / shaders : 0.0);
    if (device)
        std::printf(", Metal compiled %d (%.1f%%)", metalOk, shaders ? 100.0 * metalOk / shaders : 0.0);
    std::printf(", %.2f ms a shader\n", shaders ? ms / shaders : 0.0);
    for (const auto& [stage, n] : failures)
        std::printf("  failed at %-16s %d\n", stage.c_str(), n);
    return 0;
}
