// Live marks: good mixes (the favorites bar's ♥ Good mix) and the guests' hearts log.
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>

#include "json/Json.hpp"
#include "sync/LiveMarks.hpp"

using namespace reforce::sync;

namespace {
DeckTrack song(const std::string& title) { return {title, "Night & Harbor", "[#y24]"}; }
}  // namespace

TEST_CASE("good mixes: the two audible decks, in the order they came in") {
    GoodMixes g;
    g.update(0, 0, song("Silver Lakes"), 1.0, 10, 124);
    g.update(0, 1, song("Low Tide"), 0, 0, 124);
    CHECK(g.pick(0).size() == 1);
    g.update(30, 0, song("Silver Lakes"), 1.0, 40, 124);
    g.update(30, 1, song("Low Tide"), 0.8, 5, 124);
    const auto p = g.pick(30);
    REQUIRE(p.size() == 2);
    CHECK(p[0].track.title == "Silver Lakes");  // the outgoing song first
    CHECK(p[1].track.title == "Low Tide");
    CHECK(p[1].level == doctest::Approx(0.8));
}

TEST_CASE("good mixes: the outgoing song dipping out and back keeps its place") {
    // Peter 2026-12-11: a mark came out in the wrong order (the outgoing song's fader cut and up again after the
    // incoming one came in).
    GoodMixes g;
    g.update(0, 1, song("Low Tide"), 1.0, 400, 125);
    g.update(10, 0, song("Silver Lakes"), 0.6, 5, 125);   // in
    g.update(12, 1, song("Low Tide"), 0.0, 412, 125);     // out for a moment ...
    g.update(13, 1, song("Low Tide"), 0.9, 413, 125);     // ... and back
    g.update(40, 1, song("Low Tide"), 0.0, 440, 125);     // faded out
    g.update(45, 0, song("Silver Lakes"), 1.0, 40, 125);
    auto p = g.pick(45);
    REQUIRE(p.size() == 2);
    CHECK(p[0].track.title == "Low Tide");
    CHECK(p[1].track.title == "Silver Lakes");
    // Out longer than kRecentSeconds and back: it came in again (after the other).
    g.update(40 + GoodMixes::kRecentSeconds + 5, 1, song("Low Tide"), 0.8, 300, 125);
    g.update(40 + GoodMixes::kRecentSeconds + 5, 0, song("Silver Lakes"), 1.0, 170, 125);
    p = g.pick(40 + GoodMixes::kRecentSeconds + 5);
    REQUIRE(p.size() == 2);
    CHECK(p[0].track.title == "Silver Lakes");
}

TEST_CASE("good mixes: pressed late, the song that faded out still counts; not after kRecentSeconds") {
    GoodMixes g;
    g.update(0, 0, song("Silver Lakes"), 1.0, 100, 124);
    g.update(10, 1, song("Low Tide"), 1.0, 0, 124);
    g.update(20, 0, song("Silver Lakes"), 1.0, 120, 124);
    g.update(21, 0, song("Next One"), 0, 0, 124);  // faded out, then the next song loaded on it
    g.update(40, 1, song("Low Tide"), 1.0, 30, 124);
    auto p = g.pick(40);
    REQUIRE(p.size() == 2);
    CHECK(p[0].track.title == "Silver Lakes");
    CHECK(p[0].level == 0);
    CHECK(p[0].position == doctest::Approx(120));
    CHECK(p[1].track.title == "Low Tide");
    g.update(20 + GoodMixes::kRecentSeconds + 1, 1, song("Low Tide"), 1.0, 130, 124);
    CHECK(g.pick(20 + GoodMixes::kRecentSeconds + 1).size() == 1);
}

TEST_CASE("good mixes: the same song on two decks counts once; unknown decks never") {
    GoodMixes g;
    g.update(0, 0, song("Silver Lakes"), 1.0, 10, 124);
    g.update(0, 1, song("Silver Lakes"), 0.5, 10, 124);
    g.update(0, 2, DeckTrack{}, 1.0, 10, 124);
    CHECK(g.pick(0).size() == 1);
}

TEST_CASE("good mixes: one JSON line, readable") {
    GoodMix m;
    m.id = "gm-1";
    m.epoch = 1765170000.5;
    MixSong a;
    a.deck = 0;
    a.track = {"Take \"Me\"", "Night & Harbor", "[#vocal]"};
    a.position = 12.3456;
    m.songs = {a, a};
    m.songs[1].deck = 1;
    const std::string s = goodMixLine(m);
    CHECK(s.find('\n') == std::string::npos);
    auto j = reforce::json::parse(s);
    REQUIRE(j);
    CHECK(j->get("id")->str == "gm-1");
    REQUIRE(j->get("songs")->array.size() == 2);
    CHECK(j->get("songs")->array[0].get("title")->str == "Take \"Me\"");
    CHECK(j->get("songs")->array[1].get("deck")->num == 2);
    CHECK(mixText(m) == "Night & Harbor – Take \"Me\" → Night & Harbor – Take \"Me\"");
    CHECK(reforce::json::parse(goodMixUndoLine("gm-1", 0))->get("undo")->str == "gm-1");
}

TEST_CASE("hearts: a line round trips; the log keeps the last few; bad lines skipped") {
    HeartMark h{1000.25, "g1", "Robin", true, false, "Night & Harbor", "Silver Lakes"};
    auto back = parseHeartLine(heartLine(h));
    REQUIRE(back);
    CHECK(back->guestId == "g1");
    CHECK(back->name == "Robin");
    CHECK(back->vip);
    CHECK_FALSE(back->gem);
    CHECK(back->title == "Silver Lakes");
    CHECK_FALSE(parseHeartLine("not json"));

    const auto path = std::filesystem::temp_directory_path() / "reforce_test_hearts.jsonl";
    {
        std::ofstream f(path);
        for (int i = 0; i < 10; ++i) {
            h.epoch = 1000 + i;
            f << heartLine(h) << "\n";
        }
        f << "{broken\n";
    }
    const auto log = readHeartLog(path.string(), 4);
    REQUIRE(log.size() == 4);
    CHECK(log.front().epoch == doctest::Approx(1006));
    CHECK(log.back().epoch == doctest::Approx(1009));
    std::filesystem::remove(path);
    CHECK(readHeartLog(path.string(), 4).empty());
}

TEST_CASE("hearts: grouped per guest while close together and during one song, newest first") {
    std::vector<HeartMark> hs;
    const auto add = [&](double t, const std::string& id, const std::string& title, bool gem = true) {
        hs.push_back({t, id, "Guest " + id, false, gem, "Night & Harbor", title});
    };
    add(0, "a", "Silver Lakes");
    add(10, "b", "Silver Lakes");
    add(20, "a", "Silver Lakes", false);  // interleaved with b: still a's first group
    add(200, "a", "Silver Lakes");      // too long after: a new one
    add(210, "a", "Low Tide");          // another song: a new one
    const auto g = groupHearts(hs, 120, 10);
    REQUIRE(g.size() == 4);
    CHECK(g[0].title == "Low Tide");
    CHECK(g[3].guestId == "a");
    CHECK(g[3].count == 2);
    CHECK(g[3].gems == 1);
    CHECK(g[3].first == 0);
    CHECK(g[3].last == 20);
    CHECK(g[2].guestId == "b");
    CHECK(groupHearts(hs, 120, 2).size() == 2);
}
