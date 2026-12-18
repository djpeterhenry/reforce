#pragma once
// The MilkDrop presets folder as one list: every .milk file below it, with the screening's verdict
// (screen/screen.tsv, tools/milk_screen) and Peter's own pass / fail (screen/decisions.json, written by the control
// panel's preset browser and tools/milk_review: {"<rel>": "keep" | "reject"}), and the presets kept out of the camera
// key (screen/keying.json, the MilkDrop card: {"<rel>": "off"}).
// Shared by app/MilkLayer (what Next / Random / Auto pick from) and the web server (the browser's list).

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace reforce::engine {

struct MilkPreset {
    std::string path;      // absolute
    std::string rel;       // below the presets folder, '/' separated, without ".milk"
    std::string key;       // rel as screen.tsv and decisions.json spell it (no tabs, no trailing spaces)
    std::string verdict;   // the screening's ("" = not screened)
    std::string warnings;  // the screening's, comma separated
    std::string thumb;     // the screening's thumbnail file in screen/thumbs ("" = none)
    std::string decision;  // Peter's: "keep" (passed), "reject" (failed) or ""
    // Picked by others (screen/picks.tsv, tools/milk_review/picks.py): tier 1 first (1 Geiss rated 4-3, 2 Geiss 2,
    // 3 Geiss's other picks, 4 butterchurn's sets); 0 = nobody's pick. source: "Geiss 3", "butterchurn", ...
    int tier = 0;
    std::string source;
    bool noKey = false;    // shown solid over the camera backdrop and in the Syphon alpha (keying.json "off")
};

// What Next / Prev / Random / Auto pick from (reforce.MilkDrop.Pick).
//   mine:   the presets Peter passed; while there are none yet, as `passed`
//   passed: the screening's passes and Peter's, less the ones he failed
//   all:    every preset
bool milkPickable(const MilkPreset& p, const std::string& pick, bool screened, int mine);

std::filesystem::path milkScreenDir(const std::filesystem::path& presetsDir);
std::vector<MilkPreset> scanMilkPresets(const std::filesystem::path& presetsDir);  // sorted by rel, case ignored

std::map<std::string, std::string> readMilkDecisions(const std::filesystem::path& presetsDir);
// Sets (decision "keep" / "reject") or clears ("") one preset's (rel's) decision; written atomically. Returns "" or
// the error.
std::string setMilkDecision(const std::filesystem::path& presetsDir, const std::string& rel, const std::string& decision);

// The presets kept out of the camera key (keying.json), by key.
std::map<std::string, std::string> readMilkKeying(const std::filesystem::path& presetsDir);
// Keeps one preset (rel) out of the key (key false) or lets the key apply again (true); written atomically. Returns ""
// or the error.
std::string setMilkKeying(const std::filesystem::path& presetsDir, const std::string& rel, bool key);

// The browser's list as JSON: {"dir", "screened", "presets": [[rel, verdict, warnings, decision, thumb, tier, source,
// noKey], ...]}.
std::string milkPresetsJson(const std::filesystem::path& presetsDir, const std::vector<MilkPreset>& list);

}  // namespace reforce::engine
