#pragma once
// The scene catalogs of every layer, built once from the scene folders and settings. The Director's slideshow and
// the control panel's library (web/Api buildLibrary) both use them, so the two always list the same scenes.
//
//   - G-Force types (WaveShape, ColorMap, FlowField, Union, Particle, Sprite): G-Force's scenes/, then reforce's own
//     G-Force-type scenes in content/; the first of an id wins, so a G-Force scene of the same name is never shadowed.
//   - Sprite: then the extra sprite folder (reforce.ExternalSpritesDir, "External/..." ids).
//   - Object: solids (content/, scenes/, reforce.Solid.Dir as "Extra/...", reforce.Model.Dir as "Model/..."), then
//     organics (content/, scenes/); the first of an id wins. `solidIds` says which are solids.
//   - Dancer: content/, then scenes/; the first of an id wins.
//   - reforce.Exclude applies to every catalog.

#include <array>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "engine/SceneLibrary.hpp"
#include "engine/Transition.hpp"

namespace reforce::engine {

struct CatalogSources {
    std::filesystem::path scenesDir;           // G-Force-style scene root; may be empty
    std::filesystem::path contentDir;          // reforce's own content root; may be empty
    std::string exclude;                       // reforce.Exclude
    std::filesystem::path externalSpritesDir;  // reforce.ExternalSpritesDir; may be empty
    std::filesystem::path solidDir;            // reforce.Solid.Dir; may be empty
    std::filesystem::path modelDir;            // reforce.Model.Dir (engine::modelFolder); may be empty
};

struct SceneCatalogs {
    std::array<std::vector<SceneEntry>, kLayerCount> layers;  // indexed by Layer
    std::set<std::string> solidIds;                           // lower-case ids of the Object catalog's solids
    // Movies among the sprites, for the video source picker: package ones as "Sprites/<id>", external ones as listed.
    std::vector<SceneEntry> spriteMovies;
    std::vector<std::string> notes;  // what was found or skipped, for the log

    const std::vector<SceneEntry>& of(Layer l) const { return layers[std::size_t(l)]; }
    std::vector<SceneEntry>& of(Layer l) { return layers[std::size_t(l)]; }
    // An Object entry's type: Solid or Organic.
    scene::SceneType objectType(const std::string& id) const;
};

SceneCatalogs buildSceneCatalogs(const CatalogSources& src);

}  // namespace reforce::engine
