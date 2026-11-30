// Live drops (PLAN 5O.5): the Rhythm card's last drops and their verdicts for tools/drop_review.
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "sync/LiveDrops.hpp"

using namespace reforce::sync;

TEST_CASE("live drops: newest first, the last few kept, verdicts by id") {
    LiveDrops l;
    for (int i = 0; i < 8; ++i) l.add("A", "T" + std::to_string(i), 10.0 * i, 1000 + i);
    REQUIRE(l.list().size() == LiveDrops::kKeep);
    CHECK(l.list().front().title == "T7");
    CHECK(l.list().back().title == "T2");
    const int id = l.list()[1].id;
    REQUIRE(l.setVerdict(id, "false"));
    CHECK(l.list()[1].verdict == "false");
    CHECK(l.setVerdict(id, "nonsense") == nullptr);
    CHECK(l.setVerdict(1, "false") == nullptr);  // gone from the list
    REQUIRE(l.setVerdict(id, ""));
    CHECK(l.list()[1].verdict.empty());
}

TEST_CASE("live drops: a verdict line is one JSON object, escaped") {
    LiveDrop d;
    d.artist = "Dusky";
    d.title = "Take \"Me\" High\\";
    d.position = 216.234;
    d.epoch = 0;
    d.verdict = "false";
    const std::string s = liveVerdictLine(d);
    CHECK(s.find("\"artist\":\"Dusky\"") != std::string::npos);
    CHECK(s.find("\"title\":\"Take \\\"Me\\\" High\\\\\"") != std::string::npos);
    CHECK(s.find("\"t\":216.23") != std::string::npos);
    CHECK(s.find("\"v\":\"false\"") != std::string::npos);
    CHECK(s.find('\n') == std::string::npos);

    const auto dir = std::filesystem::temp_directory_path() / "reforce_livedrops_test";
    std::filesystem::remove_all(dir);
    const std::string path = (dir / "sub" / "live.jsonl").string();
    REQUIRE(appendLine(path, s));
    REQUIRE(appendLine(path, s));
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    CHECK(ss.str() == s + "\n" + s + "\n");
    std::filesystem::remove_all(dir);
}
