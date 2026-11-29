// Infinity Hexagon (Peter 2026-11-28: the one Infinity scene kept): reforce's own G-Force-type scenes in
// content/Packages/G-Force.*.package are read after G-Force's; today that is one WaveShape.
//   - it compiles without a diagnostic, its name starts with the type name, and nothing else is there
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "engine/SceneLibrary.hpp"
#include "scene/SceneConfig.hpp"
#include "scene/SceneFile.hpp"
#include "scene/SceneType.hpp"

using namespace reforce;
using reforce::scene::SceneType;
namespace fs = std::filesystem;

namespace {

scene::CompiledConfig compileFile(const fs::path& p, SceneType type) {
    std::ifstream in(p);
    REQUIRE(in);
    std::stringstream ss;
    ss << in.rdbuf();
    return scene::compileConfig(scene::parseSceneText(ss.str(), p.stem().string()), type);
}

}  // namespace

TEST_CASE("infinity: the content's own G-Force-type scenes are Infinity Hexagon only, and it compiles cleanly") {
    const fs::path content = fs::path(REFORCE_SOURCE_DIR) / "content";
    CHECK(engine::listScenes(content, SceneType::FlowField).empty());
    CHECK(engine::listScenes(content, SceneType::ColorMap).empty());
    CHECK(engine::listScenes(content, SceneType::Particle).empty());
    const auto waves = engine::listScenes(content, SceneType::WaveShape);
    REQUIRE(waves.size() == 1);
    CHECK(waves[0].name == "Infinity Hexagon");
    const auto cfg = compileFile(waves[0].path, SceneType::WaveShape);
    CHECK(cfg.diags.items().empty());
}
