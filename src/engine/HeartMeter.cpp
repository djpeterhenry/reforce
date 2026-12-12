#include "engine/HeartMeter.hpp"

#include <algorithm>

namespace reforce::engine::heartmeter {

const char* displayName(Display d) { return d == Display::Always ? "always" : "fade"; }

std::optional<Display> parseDisplay(const std::string& s) {
    if (s == "fade") return Display::Fade;
    if (s == "always") return Display::Always;
    return std::nullopt;
}

std::string bringsName(Brings b) {
    std::string s;
    auto add = [&](bool on, const char* n) {
        if (!on) return;
        if (!s.empty()) s += ",";
        s += n;
    };
    add(b.ball, "ball");
    add(b.drone, "drone");
    add(b.rig, "rig");
    return s;
}

std::optional<Brings> parseBrings(const std::string& s) {
    if (s == "auto") return Brings{};
    Brings b{false, false, false};
    std::size_t at = 0;
    while (at <= s.size()) {
        const std::size_t end = std::min(s.find(',', at), s.size());
        const std::string w = s.substr(at, end - at);
        if (w == "ball") b.ball = true;
        else if (w == "drone") b.drone = true;
        else if (w == "rig") b.rig = true;
        else return std::nullopt;
        at = end + 1;
    }
    if (!b.ball && !b.drone && !b.rig) return std::nullopt;
    return b;
}

const char* rewardName(Reward r) {
    switch (r) {
        case Reward::Ball: return "the mirror ball";
        case Reward::Drone: return "the drone";
        case Reward::Rig: return "the lighting rig";
        case Reward::RigMore: return "more lighting rig";
        case Reward::Burst: break;
    }
    return "a burst (confetti and sparks)";
}

Reward rewardFor(Brings b, bool ballOut, bool droneOut, bool rigOut, bool rigMore, std::optional<Reward> last) {
    const Reward order[3] = {Reward::Ball, Reward::Drone, Reward::Rig};
    const bool lit[3] = {b.ball, b.drone, b.rig}, out[3] = {ballOut, droneOut, rigOut};
    int from = 0;
    if (last == Reward::Ball) from = 1;
    else if (last == Reward::Drone) from = 2;
    else if (last == Reward::Rig || last == Reward::RigMore) from = 0;
    for (int k = 0; k < 3; ++k) {
        const int i = (from + k) % 3;
        if (!lit[i]) continue;
        if (i == 2 && rigOut && rigMore) return Reward::RigMore;
        if (!out[i]) return order[i];
    }
    return Reward::Burst;
}

void Meter::setNeed(int n) {
    const double was = level();
    need_ = std::clamp(n, kNeedMin, kNeedMax);
    hearts_ = std::clamp(was, 0.0, 1.0) * need_;
    if (hearts_ >= need_ && firedAt_ < 0) hearts_ = need_ - 1;  // (lowered under what it held: not filled by a setting)
}

void Meter::prune(double t) {
    for (auto it = senders_.begin(); it != senders_.end();) {
        auto& q = it->second;
        while (!q.empty() && t - q.front() >= kSenderWindow) q.pop_front();
        it = q.empty() ? senders_.erase(it) : std::next(it);
    }
}

int Meter::counted(const std::string& sender, double t) const {
    auto it = senders_.find(sender);
    if (it == senders_.end()) return 0;
    return int(std::count_if(it->second.begin(), it->second.end(), [&](double a) { return t - a < kSenderWindow; }));
}

Meter::Add Meter::add(const std::string& sender, double t) {
    step(t);
    if (cooling(t)) return Add::Cooling;
    prune(t);
    auto& q = senders_[sender];
    if (int(q.size()) >= perSender()) return Add::Capped;
    q.push_back(t);
    lastAt_ = t;
    hearts_ = std::min(double(need_), hearts_ + 1.0);
    if (hearts_ + kFillSlack < need_) return Add::Counted;
    hearts_ = double(need_);
    firedAt_ = t;
    senders_.clear();  // (a new round after the cooldown)
    return Add::Filled;
}

void Meter::step(double t) {
    const double dt = std::max(0.0, t - t_);
    t_ = std::max(t_, t);
    if (firedAt_ >= 0 && t - firedAt_ < kBurstSeconds) {
        hearts_ = need_ * std::clamp(1.0 - (t - firedAt_) / kBurstSeconds, 0.0, 1.0);
        return;
    }
    if (firedAt_ >= 0 && lastAt_ <= firedAt_) {  // (the burst is over: empty, and nothing counted since)
        hearts_ = 0;
        return;
    }
    // Draining: dt's share past the hold after the last heart.
    const double from = std::max(t - dt, lastAt_ + kHoldSeconds);
    if (t > from) hearts_ = std::max(0.0, hearts_ - (t - from) / kHeartSeconds);
}

double Meter::burst(double t) const {
    if (firedAt_ < 0 || t < firedAt_) return 0.0;
    return std::clamp(1.0 - (t - firedAt_) / kBurstSeconds, 0.0, 1.0);
}

void Meter::reset() {
    hearts_ = 0;
    lastAt_ = -1e9;
    firedAt_ = -1;
    senders_.clear();
}

}  // namespace reforce::engine::heartmeter
