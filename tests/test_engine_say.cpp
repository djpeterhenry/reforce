// Messages to the guests (engine/Say.hpp, docs/say.md): wrapping, timing, the head from the pose, the bubble's side.

#include <doctest/doctest.h>

#include <cmath>

#include "engine/Commands.hpp"
#include "engine/Prefs.hpp"
#include "engine/Say.hpp"

using namespace reforce::engine;

TEST_CASE("say: style and time parse") {
    CHECK(say::parseStyle("big") == say::Style::Big);
    CHECK(say::parseStyle("head") == say::Style::Head);
    CHECK_FALSE(say::parseStyle("bubble"));
    CHECK(say::parseTime("auto") == 0.0);
    CHECK(say::parseTime("hold") == -1.0);
    CHECK(say::parseTime("15") == 15.0);
    CHECK_FALSE(say::parseTime("2"));
    CHECK_FALSE(say::parseTime("200"));
    CHECK_FALSE(say::parseTime("soon"));
    CHECK(say::autoSeconds("hi") == doctest::Approx(5.16));
    CHECK(say::autoSeconds(std::string(400, 'x')) == 20.0);
    CHECK(say::autoSeconds("héllo") == doctest::Approx(5.4));  // code points, not bytes
    CHECK(std::isinf(say::showSeconds(-1, "x")));
    CHECK(say::showSeconds(30, "x") == 30.0);
    // 30 s unless picked otherwise (Peter 2026-12-05); a bad saved value falls back to it.
    Settings d;
    CHECK(d.sayTime == "30");
    PrefsTable t;
    t.set("reforce.Say.Time", "soon", true);
    d.apply(t);
    CHECK(d.sayTime == "30");
}

TEST_CASE("say: the beatset keys validate") {
    CHECK(validateBeatSetting("say", "Thanks for coming! 💖").empty());
    CHECK(validateBeatSetting("say", "").empty());  // clears
    CHECK(Command::beatSet("say", "Hi Sam").arg == "Hi Sam");  // keeps its capitals
    CHECK(Command::beatSet("saystyle", "HEAD").arg == "head");
    CHECK_FALSE(validateBeatSetting("say", std::string(400, 'x')).empty());
    CHECK(validateBeatSetting("saystyle", "head").empty());
    CHECK_FALSE(validateBeatSetting("saystyle", "side").empty());
    CHECK(validateBeatSetting("saytime", "hold").empty());
    CHECK_FALSE(validateBeatSetting("saytime", "1").empty());
    CHECK(validateBeatSetting("saysize", "150").empty());
    CHECK_FALSE(validateBeatSetting("saysize", "5").empty());
}

TEST_CASE("say: wrap on spaces, newlines break, at most maxLines") {
    CHECK(say::wrap("hello", 10, 3) == std::vector<std::string>{"hello"});
    CHECK(say::wrap("one two three four", 9, 3) == std::vector<std::string>{"one two", "three", "four"});
    CHECK(say::wrap("  spaced   out  ", 20, 3) == std::vector<std::string>{"spaced out"});
    CHECK(say::wrap("a\nb", 20, 3) == std::vector<std::string>{"a", "b"});
    CHECK(say::wrap("aa bb cc dd ee", 2, 2) == std::vector<std::string>{"aa", "bb cc dd ee"});
    CHECK(say::wrap("a\nb\nc", 20, 2) == std::vector<std::string>{"a", "b c"});
    CHECK(say::wrap("", 20, 3).empty());
}

TEST_CASE("say: the head from the pose") {
    say::ScreenJoints j{};
    CHECK_FALSE(say::headFrom(j, 1920, 1080).found);  // nobody
    // A face in the middle: eyes 40 px apart, ears 110 px apart, the nose under the eyes.
    auto put = [&](int k, double x, double y) { j[std::size_t(k)] = {x / 1920, y / 1080, 1.0}; };
    put(JLeftEye, 940, 400);
    put(JRightEye, 980, 400);
    put(JNose, 960, 430);
    put(JLeftEar, 905, 410);
    put(JRightEar, 1015, 410);
    put(JNeck, 960, 520);
    const say::Head h = say::headFrom(j, 1920, 1080);
    CHECK(h.found);
    CHECK(h.x == doctest::Approx(960).epsilon(0.01));
    CHECK(h.size == doctest::Approx(110));
    CHECK(h.top == doctest::Approx(400 - 0.65 * 110));
    CHECK(h.top < 400);
    // Only the nose: still found, a default size.
    say::ScreenJoints n{};
    n[JNose] = {0.5, 0.5, 0.9};
    const say::Head hn = say::headFrom(n, 1920, 1080);
    CHECK(hn.found);
    CHECK(hn.weight == doctest::Approx(0.9));
    // Faint joints don't count.
    say::ScreenJoints f{};
    f[JNose] = {0.5, 0.5, 0.1};
    CHECK_FALSE(say::headFrom(f, 1920, 1080).found);
}

TEST_CASE("say: the bubble keeps its side while it fits") {
    CHECK(say::pickSide(1, 500, 400, 1920, 10) == 1);
    CHECK(say::pickSide(-1, 500, 400, 1920, 10) == -1);   // fits on the left too: keeps it
    CHECK(say::pickSide(-1, 200, 400, 1920, 10) == 1);    // no room left any more
    CHECK(say::pickSide(1, 1800, 400, 1920, 10) == -1);   // nor right
}

TEST_CASE("say: follow settles on the target") {
    say::Follow f;
    f.step(100, 50, 1.0 / 60);
    CHECK(f.x == 100);  // the first step snaps
    for (int i = 0; i < 60; ++i) f.step(200, 50, 1.0 / 60);
    CHECK(f.x == doctest::Approx(200).epsilon(0.01));
    f.step(300, 50, 1.0 / 60);
    CHECK(f.x < 210);  // and does not jump
}
