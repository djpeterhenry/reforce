// The heart meter (engine/HeartMeter.hpp): fill, drain, a sender's cap, the trigger, the cooldown, what it brings (the
// ball, the drone, the lighting rig: turns, more rig), and its saved settings.

#include <doctest/doctest.h>

#include "engine/Commands.hpp"
#include "engine/HeartMeter.hpp"
#include "engine/Prefs.hpp"

using namespace reforce::engine;
using namespace reforce::engine::heartmeter;

TEST_CASE("heart meter: each heart fills a step, held a moment, then drains") {
    Meter m;
    CHECK(m.need() == kNeedDefault);
    CHECK(m.level() == 0.0);
    CHECK(m.add("a", 10.0) == Meter::Add::Counted);
    CHECK(m.hearts() == doctest::Approx(1.0));
    CHECK(m.add("b", 10.0) == Meter::Add::Counted);
    CHECK(m.level() == doctest::Approx(2.0 / kNeedDefault));
    m.step(10.0 + kHoldSeconds);  // held
    CHECK(m.hearts() == doctest::Approx(2.0));
    // 1 / kHeartSeconds hearts a second after the hold.
    const double rate = 1.0 / kHeartSeconds;
    m.step(10.0 + kHoldSeconds + 2.0);
    CHECK(m.hearts() == doctest::Approx(2.0 - 2.0 * rate));
    // A new heart holds it again.
    CHECK(m.add("c", 12.0 + kHoldSeconds) == Meter::Add::Counted);
    m.step(12.0 + kHoldSeconds + 1.0);
    CHECK(m.hearts() == doctest::Approx(3.0 - 2.0 * rate));
    // Down to empty, never below.
    m.step(1000.0);
    CHECK(m.hearts() == 0.0);
    CHECK(m.burst(1000.0) == 0.0);
    CHECK_FALSE(m.cooling(1000.0));
}

TEST_CASE("heart meter: one sender counts at most perSender in the window") {
    Meter m;
    for (int i = 0; i < m.perSender(); ++i) CHECK(m.add("spam", 1.0 + i * 0.1) == Meter::Add::Counted);
    for (int i = 0; i < 10; ++i) CHECK(m.add("spam", 1.2 + i * 0.01) == Meter::Add::Capped);  // (within the hold)
    CHECK(m.hearts() == doctest::Approx(double(m.perSender())));
    CHECK(m.counted("spam", 3.0) == m.perSender());
    // Someone else still counts.
    CHECK(m.add("other", 3.0) == Meter::Add::Counted);
    // Once the first of theirs is older than the window, one more of theirs counts.
    CHECK(m.add("spam", 1.0 + kSenderWindow - 0.01) == Meter::Add::Capped);
    CHECK(m.add("spam", 1.0 + kSenderWindow) == Meter::Add::Counted);
    // One guest alone never fills it (6 hearts need 3 senders).
    Meter solo;
    for (int i = 0; i < 100; ++i) CHECK(solo.add("me", i * 0.5) != Meter::Add::Filled);
}

TEST_CASE("heart meter: filling triggers once, bursts empty, then cools down") {
    Meter m;
    m.setNeed(4);
    CHECK(m.add("a", 0.0) == Meter::Add::Counted);
    CHECK(m.add("a", 0.5) == Meter::Add::Counted);
    CHECK(m.add("b", 1.0) == Meter::Add::Counted);
    CHECK(m.add("b", 1.5) == Meter::Add::Filled);
    CHECK(m.level() == doctest::Approx(1.0));
    CHECK(m.burst(1.5) == doctest::Approx(1.0));
    CHECK(m.cooling(1.5));
    // The burst runs it empty over kBurstSeconds.
    m.step(1.5 + kBurstSeconds / 2);
    CHECK(m.level() == doctest::Approx(0.5));
    CHECK(m.burst(1.5 + kBurstSeconds / 2) == doctest::Approx(0.5));
    // Cooling down: hearts don't count (nobody's cap used up meanwhile).
    CHECK(m.add("c", 1.5 + kBurstSeconds / 2) == Meter::Add::Cooling);
    CHECK(m.cooldownLeft(1.5 + kBurstSeconds / 2) == doctest::Approx(kCooldownSeconds - kBurstSeconds / 2));
    CHECK(m.add("d", 1.5 + kCooldownSeconds - 0.01) == Meter::Add::Cooling);
    m.step(1.5 + kCooldownSeconds);
    CHECK(m.level() == 0.0);
    // After it, a new round (the senders' counts start over).
    const double t = 1.5 + kCooldownSeconds;
    CHECK_FALSE(m.cooling(t));
    CHECK(m.add("a", t) == Meter::Add::Counted);
    CHECK(m.add("a", t) == Meter::Add::Counted);
    CHECK(m.add("a", t) == Meter::Add::Capped);
    CHECK(m.add("b", t + 1) == Meter::Add::Counted);
    CHECK(m.add("b", t + 1) == Meter::Add::Filled);
}

TEST_CASE("heart meter: too slow never fills") {
    // A heart every kHeartSeconds + the hold from different guests: each drains away before the next adds up.
    Meter m;
    for (int i = 0; i < 50; ++i) CHECK(m.add("g" + std::to_string(i), i * (kHeartSeconds + kHoldSeconds)) ==
                                       Meter::Add::Counted);
    CHECK(m.level() < 0.5);
}

TEST_CASE("heart meter: need clamps and keeps the level") {
    Meter m;
    m.setNeed(1);
    CHECK(m.need() == kNeedMin);
    m.setNeed(500);
    CHECK(m.need() == kNeedMax);
    m.setNeed(10);
    m.add("a", 0);
    m.add("b", 0);
    m.add("c", 0);
    m.add("d", 0);
    m.add("e", 0);
    CHECK(m.level() == doctest::Approx(0.5));
    m.setNeed(4);
    CHECK(m.level() == doctest::Approx(0.5));
    // The level is kept, not the hearts (a setting never fires it).
    m.setNeed(10);
    for (const char* s : {"f", "g", "h", "i"}) m.add(s, 0);
    CHECK(m.level() == doctest::Approx(0.9));
    m.setNeed(3);
    CHECK(m.hearts() == doctest::Approx(2.7));
    CHECK_FALSE(m.cooling(0));
    m.reset();
    CHECK(m.level() == 0.0);
}

TEST_CASE("heart meter: the reward") {
    using R = Reward;
    const Brings auto_{};  // the ball and the drone (the old "auto")
    // Ball and drone: the ball first, then they take turns; whichever isn't out; both out: a burst.
    CHECK(rewardFor(auto_, false, false, false, false, std::nullopt) == R::Ball);
    CHECK(rewardFor(auto_, false, false, false, false, R::Ball) == R::Drone);
    CHECK(rewardFor(auto_, false, false, false, false, R::Drone) == R::Ball);
    CHECK(rewardFor(auto_, false, false, false, false, R::Burst) == R::Ball);
    CHECK(rewardFor(auto_, true, false, false, false, R::Drone) == R::Drone);
    CHECK(rewardFor(auto_, false, true, false, false, R::Ball) == R::Ball);
    CHECK(rewardFor(auto_, true, true, false, false, std::nullopt) == R::Burst);
    CHECK(rewardFor(auto_, true, true, true, true, std::nullopt) == R::Burst);  // (the rig not lit: never more of it)
    // One lit: that one, or a burst when it is already out.
    const Brings ball{true, false, false}, drone{false, true, false}, rig{false, false, true};
    CHECK(rewardFor(ball, false, true, false, false, std::nullopt) == R::Ball);
    CHECK(rewardFor(ball, true, false, false, false, std::nullopt) == R::Burst);
    CHECK(rewardFor(drone, true, false, false, false, R::Drone) == R::Drone);
    CHECK(rewardFor(drone, false, true, false, false, std::nullopt) == R::Burst);
    CHECK(rewardFor(rig, true, true, false, false, R::Rig) == R::Rig);
    // The rig out: the DJ's (not more): a burst; the hearts' own: more of it.
    CHECK(rewardFor(rig, false, false, true, false, std::nullopt) == R::Burst);
    CHECK(rewardFor(rig, false, false, true, true, std::nullopt) == R::RigMore);
    // All three: ball, drone, rig, round, skipping any out.
    const Brings all{true, true, true};
    CHECK(rewardFor(all, false, false, false, false, std::nullopt) == R::Ball);
    CHECK(rewardFor(all, false, false, false, false, R::Ball) == R::Drone);
    CHECK(rewardFor(all, false, false, false, false, R::Drone) == R::Rig);
    CHECK(rewardFor(all, false, false, false, false, R::Rig) == R::Ball);
    CHECK(rewardFor(all, false, false, false, false, R::RigMore) == R::Ball);
    CHECK(rewardFor(all, true, false, false, false, R::Rig) == R::Drone);
    CHECK(rewardFor(all, false, true, false, false, R::Ball) == R::Rig);
    CHECK(rewardFor(all, true, true, false, false, R::Rig) == R::Rig);
    CHECK(rewardFor(all, true, true, true, false, R::Drone) == R::Burst);
    // The rig's turn while the hearts' rig is out: more of it (not skipped); not its turn: the next one not out.
    CHECK(rewardFor(all, false, false, true, true, R::Drone) == R::RigMore);
    CHECK(rewardFor(all, false, false, true, true, R::Rig) == R::Ball);
    CHECK(rewardFor(all, false, false, true, false, R::Drone) == R::Ball);  // (the DJ's rig: skipped)
    CHECK(rewardFor(all, true, true, true, true, R::Ball) == R::RigMore);
    // Names: a list in a fixed order; the old values load as before; nothing lit or an unknown word: none.
    CHECK(bringsName(auto_) == "ball,drone");
    CHECK(bringsName(all) == "ball,drone,rig");
    CHECK(bringsName(rig) == "rig");
    CHECK(parseBrings("auto") == auto_);
    CHECK(parseBrings("ball") == ball);
    CHECK(parseBrings("drone") == drone);
    CHECK(parseBrings("rig,ball") == Brings{true, false, true});
    CHECK(parseBrings("ball,drone,rig") == all);
    CHECK_FALSE(parseBrings(""));
    CHECK_FALSE(parseBrings("lasers"));
    CHECK_FALSE(parseBrings("ball,lasers"));
    CHECK_FALSE(parseBrings("ball,"));
    CHECK(parseDisplay("always") == Display::Always);
    CHECK(parseDisplay("fade") == Display::Fade);
    CHECK_FALSE(parseDisplay("never"));
}

namespace {
std::string one(const PrefsTable& t, const char* key) { return t.string(key, "?"); }
}  // namespace

TEST_CASE("heart meter: saved settings") {
    CHECK(one(slideshowSaveEntries(Command::beatSet("heartmeter", "off")), "reforce.Guests.HeartMeter") == "0");
    CHECK(one(slideshowSaveEntries(Command::beatSet("heartmeter", "on")), "reforce.Guests.HeartMeter") == "1");
    CHECK(one(slideshowSaveEntries(Command::beatSet("heartmetershow", "always")), "reforce.Guests.HeartMeterShow") ==
          "always");
    CHECK(slideshowSaveEntries(Command::beatSet("heartmetershow", "never")).entries().empty());
    CHECK(one(slideshowSaveEntries(Command::beatSet("heartmeterneed", "8")), "reforce.Guests.HeartMeterNeed") == "8");
    CHECK(slideshowSaveEntries(Command::beatSet("heartmeterneed", "2")).entries().empty());
    CHECK(one(slideshowSaveEntries(Command::beatSet("heartmeterreward", "drone")), "reforce.Guests.HeartMeterReward") ==
          "drone");
    CHECK(one(slideshowSaveEntries(Command::beatSet("heartmeterreward", "rig,ball")), "reforce.Guests.HeartMeterReward") ==
          "ball,rig");
    CHECK(one(slideshowSaveEntries(Command::beatSet("heartmeterreward", "auto")), "reforce.Guests.HeartMeterReward") ==
          "ball,drone");
    CHECK(slideshowSaveEntries(Command::beatSet("heartmeterreward", "lasers")).entries().empty());
    Settings d;
    CHECK(d.guestsHeartMeter);
    CHECK(d.guestsHeartMeterShow == "fade");
    CHECK(d.guestsHeartMeterNeed == kNeedDefault);
    CHECK(d.guestsHeartMeterReward == "ball,drone");
    PrefsTable t;
    t.set("reforce.Guests.HeartMeter", "0", false);
    t.set("reforce.Guests.HeartMeterShow", "always", true);
    t.set("reforce.Guests.HeartMeterNeed", "10", false);
    t.set("reforce.Guests.HeartMeterReward", "ball", true);
    d.apply(t);
    CHECK_FALSE(d.guestsHeartMeter);
    CHECK(d.guestsHeartMeterShow == "always");
    CHECK(d.guestsHeartMeterNeed == 10);
    CHECK(d.guestsHeartMeterReward == "ball");
    t.set("reforce.Guests.HeartMeterShow", "sometimes", true);
    t.set("reforce.Guests.HeartMeterNeed", "99", false);
    t.set("reforce.Guests.HeartMeterReward", "lasers", true);
    d.apply(t);
    CHECK(d.guestsHeartMeterShow == "fade");
    CHECK(d.guestsHeartMeterNeed == kNeedMax);
    CHECK(d.guestsHeartMeterReward == "ball,drone");
    // Saved before the rig was one (2026-12-11): auto loads as the ball and the drone; a list as it is.
    t.set("reforce.Guests.HeartMeterReward", "auto", true);
    d.apply(t);
    CHECK(d.guestsHeartMeterReward == "ball,drone");
    t.set("reforce.Guests.HeartMeterReward", "drone,rig", true);
    d.apply(t);
    CHECK(d.guestsHeartMeterReward == "drone,rig");
}

TEST_CASE("heart meter: one or two dancers can fill it") {
    Meter m;
    CHECK(m.perSender() == 2);  // (3 or more dancers: 6 takes 3 guests)
    m.setCrowd(5);
    CHECK(m.perSender() == 2);
    // Two dancers: 3 each; the two of them fill it.
    m.setCrowd(2);
    CHECK(m.perSender() == 3);
    for (int i = 0; i < 3; ++i) CHECK(m.add("a", 1.0 + i * 0.5) == Meter::Add::Counted);
    CHECK(m.add("a", 2.6) == Meter::Add::Capped);
    CHECK(m.add("b", 3.0) == Meter::Add::Counted);
    CHECK(m.add("b", 3.5) == Meter::Add::Counted);
    CHECK(m.add("b", 4.0) == Meter::Add::Filled);
    // One dancer: one guest fills it alone (a heart every 2 s, draining in between).
    Meter one;
    one.setCrowd(1);
    CHECK(one.perSender() == kNeedDefault);
    Meter::Add last = Meter::Add::Counted;
    for (int i = 0; i < 10 && last != Meter::Add::Filled; ++i) last = one.add("solo", 1.0 + 2.0 * i);
    CHECK(last == Meter::Add::Filled);
    // Nobody counted (0): as one.
    one.setCrowd(0);
    CHECK(one.sendersToFill() == 1);
    // An odd need rounds up: 7 with 2 dancers is 4 each.
    Meter odd;
    odd.setNeed(7);
    odd.setCrowd(2);
    CHECK(odd.perSender() == 4);
}
