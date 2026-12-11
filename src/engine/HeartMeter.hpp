#pragma once
// The heart meter (Peter 2026-12-09: "When enough guests do 'heart' in a short period of time, it can trigger the
// disco ball or the drone"): every guest's "Send a heart" fills it a step, it drains away over time, and when it fills
// the stage gets a reward (app::Visualizer::stepHeartMeter: the mirror ball comes down or the camera drone flies in).
// Pure C++, unit-tested (tests/test_engine_heartmeter.cpp); drawn by render/HeartMeterPipeline (a glowing ruby heart
// filling up, lower right). docs/dancers-design.md "The heart meter".
//
// Counting: each heart counts one, but one sender's hearts count at most perSender() in any kSenderWindow seconds (the
// rest still float up, they just don't fill the meter): need / kSendersToFill (6 hearts: 2 each, 3 guests), but with
// fewer dancers on stage (setCrowd) fewer can fill it (Peter 2026-12-09: "if there is 1 or 2 dancers they should still
// be able to fill the heart meter"): with 2, half the need each; with 1, all of it alone. Each heart drains away in kHeartSeconds (1 / kHeartSeconds hearts a second, whatever the need),
// starting kHoldSeconds after the last heart counted. The heart that fills it is the trigger: the meter flashes and runs empty
// over kBurstSeconds, then cools down kCooldownSeconds, while hearts don't count.

#include <deque>
#include <map>
#include <optional>
#include <string>

namespace reforce::engine::heartmeter {

constexpr int kNeedDefault = 6;           // hearts that fill it (reforce.Guests.HeartMeterNeed)
constexpr int kNeedMin = 3, kNeedMax = 30;
constexpr int kSendersToFill = 3;         // senders it takes to fill it (fewer with fewer dancers: setCrowd)
constexpr double kSenderWindow = 30.0;    // s
constexpr double kHeartSeconds = 20.0;    // one heart's worth drains away in this long (Peter 2026-12-09: 10, then longer)
constexpr double kHoldSeconds = 1.5;      // no draining this long after a heart counted
// Full within this much of the need (the senders' shares add up to the need exactly: what drained between their
// hearts would otherwise keep it from ever filling; up to 10 s of draining at 20 s a heart).
constexpr double kFillSlack = 0.5;
constexpr double kBurstSeconds = 2.0;     // filled: it flashes and runs empty over this long
// After filling, hearts don't count this long (from the fill; Peter 2026-12-11: 5, "as long as it's still clear during
// those 5 seconds that hearts go to the heart meter and that it's cooling down and will be back soon"; at first 90, then
// 30). Never shorter than the burst: hearts counted during it would be lost (step runs it empty).
constexpr double kCooldownSeconds = 5.0;
static_assert(kCooldownSeconds >= kBurstSeconds, "hearts counted during the burst would be lost");
constexpr double kRewardSeconds = 60.0;   // a reward the meter brought stays this long (the app's)

// Shown: from the first heart until it has drained empty (then fading out), or always (while it is on).
enum class Display : int { Fade = 0, Always = 1 };
const char* displayName(Display d);
std::optional<Display> parseDisplay(const std::string& s);

// What a full meter brings: Auto picks (rewardFor), or always the ball / the drone.
enum class RewardPick : int { Auto = 0, Ball = 1, Drone = 2 };
const char* rewardPickName(RewardPick p);
std::optional<RewardPick> parseRewardPick(const std::string& s);

// What it brings this time. Burst: both are already out (or the one asked for is): a confetti drop and cold sparks,
// and the rewards the meter brought stay longer.
enum class Reward : int { Ball = 0, Drone = 1, Burst = 2 };
const char* rewardName(Reward r);
// Auto: whichever of the two is not out yet; neither out, the other one than `last` (the ball first); both: Burst.
// Ball / Drone: that one, or Burst when it is already out.
Reward rewardFor(RewardPick pick, bool ballOut, bool droneOut, std::optional<Reward> last);

class Meter {
public:
    enum class Add { Counted, Filled, Capped, Cooling };

    void setNeed(int n);
    int need() const { return need_; }
    // The dancers on stage now (the senders it takes: at most kSendersToFill, at least 1).
    void setCrowd(int dancers) { crowd_ = dancers; }
    int sendersToFill() const { return crowd_ < 1 ? 1 : crowd_ < kSendersToFill ? crowd_ : kSendersToFill; }
    // One sender's hearts counted in any kSenderWindow: the need shared by sendersToFill, rounded up.
    int perSender() const { return (need_ + sendersToFill() - 1) / sendersToFill(); }
    // A heart from `sender` (a guest's id; anything that tells senders apart) at `t` (s, non-decreasing).
    // Filled: this heart filled the meter (the trigger; the burst and the cooldown start).
    Add add(const std::string& sender, double t);
    // Drains to `t`.
    void step(double t);
    double hearts() const { return hearts_; }                  // 0..need
    double level() const { return hearts_ / double(need_); }  // 0..1
    bool cooling(double t) const { return firedAt_ >= 0 && t - firedAt_ < kCooldownSeconds; }
    double cooldownLeft(double t) const { return cooling(t) ? kCooldownSeconds - (t - firedAt_) : 0.0; }
    // 1 at the fill, down to 0 over kBurstSeconds (the flash).
    double burst(double t) const;
    // Seconds since the last heart counted (large before any).
    double sinceHeart(double t) const { return lastAt_ < -1e8 ? 1e9 : t - lastAt_; }
    // A sender's hearts counted in the window now.
    int counted(const std::string& sender, double t) const;
    void reset();

private:
    void prune(double t);
    int need_ = kNeedDefault;
    int crowd_ = kSendersToFill;
    double hearts_ = 0;
    double t_ = -1e9;
    double lastAt_ = -1e9;
    double firedAt_ = -1;
    std::map<std::string, std::deque<double>> senders_;
};

}  // namespace reforce::engine::heartmeter
