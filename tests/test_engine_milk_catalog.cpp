// MilkDrop presets folder (engine/MilkCatalog): what Next / Random / Auto pick from, and Peter's pass / fail file.

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <unistd.h>

#include "engine/MilkCatalog.hpp"

using namespace reforce::engine;

TEST_CASE("milk catalog: pick modes") {
    MilkPreset pass, black, kept, failed, unscreened;
    pass.verdict = "pass";
    black.verdict = "black";
    kept.verdict = "black";
    kept.decision = "keep";
    failed.verdict = "pass";
    failed.decision = "reject";
    // passed: the screening's passes and Peter's, less his fails
    CHECK(milkPickable(pass, "passed", true, 1));
    CHECK_FALSE(milkPickable(black, "passed", true, 1));
    CHECK(milkPickable(kept, "passed", true, 1));
    CHECK_FALSE(milkPickable(failed, "passed", true, 1));
    CHECK(milkPickable(unscreened, "passed", true, 1));
    CHECK(milkPickable(black, "passed", false, 0));  // no screening: everything
    // mine: only his passes ...
    CHECK(milkPickable(kept, "mine", true, 1));
    CHECK_FALSE(milkPickable(pass, "mine", true, 1));
    // ... until he has passed none: as passed
    CHECK(milkPickable(pass, "mine", true, 0));
    CHECK_FALSE(milkPickable(failed, "mine", true, 0));
    // all
    CHECK(milkPickable(failed, "all", true, 1));
}

TEST_CASE("milk catalog: scan joins the screening and the decisions; decisions round-trip") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("reforce-milkcatalog-" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir / "B");
    fs::create_directories(dir / "screen");
    std::ofstream(dir / "b.milk") << "x";
    std::ofstream(dir / "B" / "a.MILK") << "x";
    std::ofstream(dir / "notes.txt") << "x";
    std::ofstream(dir / "screen" / "screen.tsv") << "rel\tverdict\twarnings\tflash\tthumb\nB/a\tflat\theavy,code errors\t4.0\tff.png\n";

    auto list = scanMilkPresets(dir);
    REQUIRE(list.size() == 2);
    CHECK(list[0].rel == "b");  // sorted, case ignored ("b" < "b/a")
    CHECK(list[0].verdict.empty());
    CHECK(list[1].rel == "B/a");
    CHECK(list[1].verdict == "flat");
    CHECK(list[1].warnings == "heavy,code errors");
    CHECK(list[1].thumb == "ff.png");

    CHECK(setMilkDecision(dir, "B/a", "keep").empty());
    CHECK(setMilkDecision(dir, "b", "reject").empty());
    CHECK_FALSE(setMilkDecision(dir, "b", "maybe").empty());
    auto d = readMilkDecisions(dir);
    CHECK(d.size() == 2);
    CHECK(d["B/a"] == "keep");
    list = scanMilkPresets(dir);
    CHECK(list[1].decision == "keep");
    CHECK(list[0].decision == "reject");
    CHECK(setMilkDecision(dir, "b", "").empty());
    CHECK(readMilkDecisions(dir).count("b") == 0);
    CHECK_FALSE(fs::exists(dir / "screen" / "decisions.json.tmp"));

    // Presets kept out of the camera key (keying.json), apart from the decisions.
    CHECK(setMilkKeying(dir, "B/a", false).empty());
    CHECK(readMilkKeying(dir).count("B/a") == 1);
    list = scanMilkPresets(dir);
    CHECK(list[1].noKey);
    CHECK_FALSE(list[0].noKey);
    CHECK(list[1].decision == "keep");  // untouched
    CHECK(setMilkKeying(dir, "B/a", true).empty());
    CHECK(readMilkKeying(dir).empty());
    CHECK_FALSE(scanMilkPresets(dir)[1].noKey);
    CHECK_FALSE(setMilkKeying(dir, "", false).empty());
    CHECK_FALSE(fs::exists(dir / "screen" / "keying.json.tmp"));
    fs::remove_all(dir);
}

TEST_CASE("milk catalog: picks by others (screen/picks.tsv)") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("reforce-milkpicks-" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir / "screen");
    std::ofstream(dir / "a.milk") << "x";
    std::ofstream(dir / "b.milk") << "x";
    std::ofstream(dir / "screen" / "picks.tsv") << "rel\ttier\tsource\nb\t1\tGeiss 4\n";
    const auto list = scanMilkPresets(dir);
    REQUIRE(list.size() == 2);
    CHECK(list[0].tier == 0);
    CHECK(list[1].tier == 1);
    CHECK(list[1].source == "Geiss 4");
    CHECK(milkPresetsJson(dir, list).find("\"Geiss 4\"") != std::string::npos);
    fs::remove_all(dir);
}
