// Every .milk preset in a local collection: its expression code compiles (skipped when there is no collection).
// The collection is $REFORCE_MILK_PRESETS, else ~/reforce/milkdrop; presets are never in the repo.
#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "milk/Eel.hpp"
#include "milk/PresetFile.hpp"

namespace fs = std::filesystem;
using namespace reforce::milk;

namespace {

fs::path presetRoot() {
    if (const char* e = std::getenv("REFORCE_MILK_PRESETS")) return e;
    if (const char* h = std::getenv("HOME")) return fs::path(h) / "reforce" / "milkdrop";
    return {};
}

std::vector<fs::path> presetFiles(const fs::path& root) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return out;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (it->is_regular_file(ec) && it->path().extension() == ".milk") out.push_back(it->path());
    }
    return out;
}

}  // namespace

TEST_CASE("milk corpus: every preset's code compiles") {
    const auto files = presetFiles(presetRoot());
    if (files.empty()) {
        MESSAGE("no MilkDrop presets under " << presetRoot() << ": skipped");
        return;
    }
    int presets = 0, blocks = 0, failed = 0;
    std::map<std::string, int> errors;  // message (without the position) -> count
    std::vector<std::string> examples;
    for (const auto& path : files) {
        auto file = PresetFile::load(path.string());
        if (!file) continue;
        ++presets;
        std::vector<std::string> prefixes = {"per_frame_init_", "per_frame_", "per_pixel_"};
        for (int i = 0; i < 4; ++i) {
            const std::string w = "wave_" + std::to_string(i) + "_";
            const std::string s = "shape_" + std::to_string(i) + "_";
            prefixes.insert(prefixes.end(), {w + "init", w + "per_frame", w + "per_point", s + "init", s + "per_frame"});
        }
        for (const auto& prefix : prefixes) {
            const std::string code = file->code(prefix);
            if (code.empty()) continue;
            ++blocks;
            eel::Globals g;
            eel::Context ctx(&g);
            eel::Program p = eel::Program::compile(ctx, code);
            if (!p.ok()) p = eel::Program::compile(ctx, file->code(prefix, ""));  // as milk::Preset retries
            if (p.ok()) continue;
            ++failed;
            std::string msg = p.error().substr(0, p.error().find(" (line"));
            ++errors[msg];
            if (examples.size() < 12) examples.push_back(path.filename().string() + " " + prefix + ": " + p.error());
        }
    }
    std::cout << "milk corpus: " << presets << " presets, " << blocks << " code blocks, " << failed
              << " fail to compile\n";
    for (const auto& [msg, n] : errors) std::cout << "  " << n << " x " << msg << "\n";
    for (const auto& e : examples) std::cout << "  e.g. " << e << "\n";
    // MilkDrop itself rejects some blocks too (projectM logs them and runs the preset without that block); a few
    // per thousand is expected, more means a parser bug.
    CHECK(failed * 200 < blocks);
}
