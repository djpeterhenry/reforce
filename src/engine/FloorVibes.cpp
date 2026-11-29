#include "engine/FloorVibes.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace reforce::engine {

namespace {
struct VibeInfo {
    const char* name;
    const char* label;
};
constexpr VibeInfo kVibes[kFloorVibeCount] = {
    {"checker", "Checker"}, {"chase", "Chase"},   {"ripple", "Ripple"},   {"confetti", "Confetti"},
    {"twinkle", "Twinkle"}, {"wash", "Wash"},     {"beams", "Beams"},     {"breathe", "Breathe"},
    {"chill", "Chill"},
};
constexpr std::uint32_t bit(FloorVibe v) { return 1u << unsigned(v); }
}  // namespace

const char* floorVibeName(FloorVibe v) { return kVibes[std::min(int(v), kFloorVibeCount - 1)].name; }
const char* floorVibeLabel(FloorVibe v) { return kVibes[std::min(int(v), kFloorVibeCount - 1)].label; }

std::optional<FloorVibe> parseFloorVibe(std::string_view name) {
    std::string s;
    for (char c : name)
        if (!std::isspace(static_cast<unsigned char>(c))) s.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    for (int i = 0; i < kFloorVibeCount; ++i)
        if (s == kVibes[i].name) return FloorVibe(i);
    return std::nullopt;
}

std::optional<std::uint32_t> parseFloorVibeList(std::string_view list) {
    std::string all;
    for (char c : list)
        if (!std::isspace(static_cast<unsigned char>(c))) all.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    if (all == "all") return kAllFloorVibes;
    std::uint32_t mask = 0;
    std::size_t at = 0;
    while (at <= all.size()) {
        const std::size_t comma = std::min(all.find(',', at), all.size());
        if (comma > at) {
            const auto v = parseFloorVibe(std::string_view(all).substr(at, comma - at));
            if (!v) return std::nullopt;
            mask |= bit(*v);
        }
        at = comma + 1;
    }
    if (!mask) return std::nullopt;
    return mask;
}

std::string floorVibeListText(std::uint32_t mask) {
    mask &= kAllFloorVibes;
    if (mask == kAllFloorVibes || !mask) return "all";
    std::string s;
    for (int i = 0; i < kFloorVibeCount; ++i)
        if (mask & (1u << i)) {
            if (!s.empty()) s += ',';
            s += kVibes[i].name;
        }
    return s;
}

std::string floorVibeNames() {
    std::string s;
    for (int i = 0; i < kFloorVibeCount; ++i) {
        if (i) s += ", ";
        s += kVibes[i].name;
    }
    return s;
}

FloorVibeScheduler::FloorVibeScheduler(std::uint32_t seed) : rng_(seed * 2654435761u ^ 0x9e3779b9u) {
    if (!rng_) rng_ = 0x6d2b79f5u;
}

void FloorVibeScheduler::setHoldBars(int bars) { hold_ = std::clamp(bars, 1, 128); }

void FloorVibeScheduler::setAllowed(std::uint32_t mask) {
    mask &= kAllFloorVibes;
    if (!mask) mask = kAllFloorVibes;
    if (mask == allowed_) return;
    allowed_ = mask;
    bagN_ = bagAt_ = 0;  // a new bag from the allowed ones on the next pick
}

void FloorVibeScheduler::force(std::optional<FloorVibe> v) { forced_ = v; }

int FloorVibeScheduler::gridBars() const {
    if (hold_ >= kPhraseBars) return kPhraseBars;
    int g = 1;
    while (g * 2 <= hold_) g *= 2;
    return g;
}

float FloorVibeScheduler::nextUnit() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return float(rng_ >> 8) / float(1u << 24);
}

FloorVibe FloorVibeScheduler::pick() {
    // The vibes in rotation: the allowed ones but Chill (by hand or for breakdowns only: Peter 2026-11-28), unless
    // Chill is all that is allowed.
    std::uint8_t cand[kFloorVibeCount];
    int n = 0;
    for (int i = 0; i < kFloorVibeCount; ++i)
        if ((allowed_ & (1u << i)) && FloorVibe(i) != FloorVibe::Chill) cand[n++] = std::uint8_t(i);
    if (n == 0) return (allowed_ & bit(FloorVibe::Chill)) ? FloorVibe::Chill : FloorVibe::Checker;
    if (n == 1) return FloorVibe(cand[0]);
    const FloorVibe now = view_.vibe;
    const bool started = started_;
    // Never the vibe showing now; after a breakdown's Chill, not the one it interrupted either (when there is a
    // choice).
    auto strict = [&](std::uint8_t v) {
        if (!started) return true;
        if (FloorVibe(v) == now) return false;
        return !(breakChill_ && n > 2 && FloorVibe(v) == beforeChill_);
    };
    auto relaxed = [&](std::uint8_t v) { return !started || FloorVibe(v) != now; };
    for (int round = 0; round < 3; ++round) {
        if (bagAt_ >= bagN_) {  // a fresh shuffled bag (Fisher-Yates)
            bagN_ = n;
            bagAt_ = 0;
            std::copy(cand, cand + n, bag_);
            for (int i = n - 1; i > 0; --i) std::swap(bag_[i], bag_[std::min(i, int(nextUnit() * float(i + 1)))]);
        }
        for (int pass = 0; pass < 2; ++pass)
            for (int j = bagAt_; j < bagN_; ++j)
                if (pass == 0 ? strict(bag_[j]) : relaxed(bag_[j])) {
                    std::swap(bag_[bagAt_], bag_[j]);
                    return FloorVibe(bag_[bagAt_++]);
                }
        bagAt_ = bagN_;  // only the one showing now was left: start the next bag
    }
    return FloorVibe(cand[0]);
}

void FloorVibeScheduler::change(FloorVibe v, double beat, double bar, double fadeBeats) {
    if (v == FloorVibe::Chill && view_.vibe != FloorVibe::Chill) beforeChill_ = view_.vibe;
    view_.from = started_ ? view_.vibe : v;
    view_.fromSeed = view_.seed;
    view_.vibe = v;
    view_.seed = nextUnit();
    if (!started_) view_.fromSeed = view_.seed;
    startBar_ = bar;
    startBeat_ = beat;
    fadeBeats_ = started_ ? fadeBeats : 0.0;
    started_ = true;
}

const FloorVibeView& FloorVibeScheduler::step(double beat, double bar, double build, double drop) {
    if (!std::isfinite(beat) || !std::isfinite(bar)) return view_;
    const int grid = gridBars();
    const auto cell = (long long)std::floor(bar / grid);
    const auto whole = (long long)std::floor(bar);
    if (!started_) {
        change(forced_ ? *forced_ : pick(), beat, bar, 0);
        lastCell_ = cell;
        lastBar_ = whole;
        lastDrop_ = drop;
    }
    if (cell < lastCell_ || bar < startBar_ - 1) {  // the clock went back (re-aligned, a new Link session): re-anchor
        startBar_ = std::min(startBar_, bar);
        lastCell_ = cell;
        lastBar_ = whole;
    }
    const bool newCell = cell > lastCell_;
    const bool newBar = whole > lastBar_;
    const bool dropHit = drop >= 0.9 && lastDrop_ < 0.9;
    const bool breakdown = build >= kBreakdownBuild;
    const bool chillOk = (allowed_ & bit(FloorVibe::Chill)) != 0;
    const double held = bar - startBar_ + 0.5;  // (half a bar of slack: a change lands just after its line)
    const bool chill = view_.vibe == FloorVibe::Chill;
    if (!music_) breakChill_ = false;  // (turned off during a breakdown: its Chill is an ordinary vibe now)
    const bool breakChill = chill && breakChill_;
    if (forced_) {
        if (view_.vibe != *forced_) change(*forced_, beat, bar, 1);
        breakChill_ = false;
    } else if (music_ && dropHit && (breakChill || held >= kDropHoldBars)) {
        const FloorVibe v = pick();  // the drop: a new vibe, cut in on the beat
        change(v, beat, bar, 0);
        breakChill_ = false;
    } else if (music_ && breakdown && chillOk && !chill && newBar) {
        change(FloorVibe::Chill, beat, bar, 4);  // a breakdown: the floor goes quiet on the next bar line
        breakChill_ = true;
    } else if (newCell && !(music_ && breakdown && breakChill) && (breakChill || held >= double(hold_))) {
        const FloorVibe v = pick();  // held long enough: a new vibe on the phrase line
        change(v, beat, bar, 2);
        breakChill_ = false;
    }
    lastCell_ = cell;
    lastBar_ = whole;
    lastDrop_ = drop;
    view_.fade = fadeBeats_ <= 0 ? 1.0f : float(std::clamp((beat - startBeat_) / fadeBeats_, 0.0, 1.0));
    return view_;
}

}  // namespace reforce::engine
