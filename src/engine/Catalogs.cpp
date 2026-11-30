#include "engine/Catalogs.hpp"

#include <algorithm>
#include <cctype>

#include "engine/ModelScenes.hpp"
#include "engine/Sprites.hpp"

namespace reforce::engine {

namespace {

using scene::SceneType;

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Appends the entries of `more` whose id (any case) is not in `into` yet.
void addNew(std::vector<SceneEntry>& into, std::vector<SceneEntry> more) {
    for (auto& e : more)
        if (std::none_of(into.begin(), into.end(), [&](const SceneEntry& c) { return lower(c.id) == lower(e.id); }))
            into.push_back(std::move(e));
}

constexpr SceneType kLayerTypes[kLayerCount] = {SceneType::WaveShape, SceneType::ColorMap, SceneType::FlowField,
                                                SceneType::FlowFieldUnion, SceneType::Particle, SceneType::Sprite,
                                                SceneType::Organic, SceneType::Dancer};

}  // namespace

scene::SceneType SceneCatalogs::objectType(const std::string& id) const {
    return solidIds.count(lower(id)) ? SceneType::Solid : SceneType::Organic;
}

SceneCatalogs buildSceneCatalogs(const CatalogSources& src) {
    SceneCatalogs out;
    std::vector<std::string> excludeErrors;
    const auto rules = parseExcludeList(src.exclude, &excludeErrors);
    for (const auto& e : excludeErrors) out.notes.push_back(e + " (ignored)");
    auto note = [&](std::string s) { out.notes.push_back(std::move(s)); };
    auto skipped = [&](std::size_t n, SceneType type) {
        if (n) note("reforce.Exclude: " + std::to_string(n) + " " + std::string(scene::sceneTypeName(type)) + "(s) skipped");
    };

    // G-Force types: scenes/, then content/.
    for (Layer l : {Layer::WaveShape, Layer::ColorMap, Layer::FlowField, Layer::Union, Layer::Particle, Layer::Sprite}) {
        const SceneType type = kLayerTypes[int(l)];
        std::vector<SceneEntry>& cat = out.of(l);
        if (!src.scenesDir.empty()) cat = listScenes(src.scenesDir, type);
        if (!src.contentDir.empty()) addNew(cat, listScenes(src.contentDir, type));
        std::size_t n = removeExcluded(cat, type, rules);
        if (l == Layer::Sprite) {
            for (const auto& e : cat)
                if (isSpriteVideoFile(e.path)) out.spriteMovies.push_back({"Sprites/" + e.id, e.name, e.path});
            if (!src.externalSpritesDir.empty()) {
                auto ext = listMediaFolder(src.externalSpritesDir, "External/", false);
                note("external sprites (reforce.ExternalSpritesDir " + src.externalSpritesDir.string() + "): " +
                     std::to_string(ext.size()) + " file(s)");
                n += removeExcluded(ext, type, rules);
                for (auto& e : ext) {
                    if (isSpriteVideoFile(e.path)) out.spriteMovies.push_back(e);
                    cat.push_back(std::move(e));
                }
            }
        }
        skipped(n, type);
    }

    // Objects: solids, then organics; each list skips its own type's exclude rules.
    {
        std::vector<SceneEntry>& cat = out.of(Layer::Object);
        auto add = [&](std::vector<SceneEntry> more, SceneType type) {
            removeExcluded(more, type, rules);
            for (auto& e : more) {
                if (std::any_of(cat.begin(), cat.end(), [&](const SceneEntry& c) { return lower(c.id) == lower(e.id); }))
                    continue;
                if (type == SceneType::Solid) out.solidIds.insert(lower(e.id));
                cat.push_back(std::move(e));
            }
        };
        const SceneType S = SceneType::Solid, O = SceneType::Organic;
        if (!src.contentDir.empty()) add(listScenes(src.contentDir, S), S);
        if (!src.scenesDir.empty()) add(listScenes(src.scenesDir, S), S);
        if (!src.solidDir.empty()) add(listSceneFolder(src.solidDir, S, "Extra/"), S);
        // 3D model scenes (docs/model-design.md): scenes whose model file is missing are left out.
        if (!src.modelDir.empty()) {
            std::vector<std::string> left;
            auto models = listModelScenes(src.modelDir, &left);
            for (const auto& s : left) note("model scene left out: " + s);
            if (!models.empty()) note("models: " + std::to_string(models.size()) + " model scene file(s)");
            add(std::move(models), S);
        }
        if (!src.contentDir.empty()) add(listScenes(src.contentDir, O), O);
        if (!src.scenesDir.empty()) add(listScenes(src.scenesDir, O), O);
        if (!cat.empty())
            note("objects: " + std::to_string(cat.size()) + " scene file(s) (" + std::to_string(out.solidIds.size()) +
                 " solids, " + std::to_string(cat.size() - out.solidIds.size()) + " organics)");
    }

    // Dancers: content/, then scenes/.
    {
        std::vector<SceneEntry>& cat = out.of(Layer::Dancer);
        if (!src.contentDir.empty()) cat = listScenes(src.contentDir, SceneType::Dancer);
        if (!src.scenesDir.empty()) addNew(cat, listScenes(src.scenesDir, SceneType::Dancer));
        skipped(removeExcluded(cat, SceneType::Dancer, rules), SceneType::Dancer);
        if (!cat.empty()) note("dancers: " + std::to_string(cat.size()) + " scene file(s)");
    }
    return out;
}

}  // namespace reforce::engine
