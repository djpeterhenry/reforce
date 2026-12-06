// reforce extension: the kaleidoscope's settings and motion. See Kaleido.hpp and docs/kaleidoscope.md.
#include "engine/Kaleido.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace reforce::engine::kaleido {

namespace {

std::string lower(const std::string& s) {
    std::string o;
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c))) o += char(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

double fin(double v, double lo, double hi, double fb) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fb; }

std::uint64_t mix(std::uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33;
    return x;
}
double unit(std::uint64_t seed, std::uint64_t k) { return double(mix(seed * 0x9E3779B97F4A7C15ULL + k) >> 11) / 9007199254740992.0; }

constexpr double kTwoPi = 6.283185307179586;
constexpr double kKick = 2.4;       // a drop's kick (radians, at Brst 1)
constexpr double kKickTime = 0.5;   // its time constant (s): ~95 % in 1.5 s

}  // namespace

std::optional<Kind> parseKind(const std::string& s) {
    const std::string k = lower(s);
    if (k.empty() || k == "mirror" || k == "mirrors") return Kind::Mirror;
    if (k == "gem" || k == "brilliant") return Kind::Gem;
    return std::nullopt;
}

std::optional<Gem> parseGem(const std::string& s) {
    const std::string k = lower(s);
    if (k.empty() || k == "clear" || k == "diamond") return Gem::Clear;
    if (k == "ruby") return Gem::Ruby;
    if (k == "sapphire") return Gem::Sapphire;
    if (k == "emerald") return Gem::Emerald;
    if (k == "amethyst") return Gem::Amethyst;
    return std::nullopt;
}

const char* kindName(Kind k) { return k == Kind::Gem ? "gem" : "mirror"; }

const char* gemName(Gem g) {
    switch (g) {
        case Gem::Clear: return "clear";
        case Gem::Ruby: return "ruby";
        case Gem::Sapphire: return "sapphire";
        case Gem::Emerald: return "emerald";
        case Gem::Amethyst: return "amethyst";
    }
    return "clear";
}

Settings clampSettings(Settings s) {
    s.mirrors = s.mirrors >= 3 ? 3 : 2;
    s.segs = std::clamp(s.segs, kMinSegs, kMaxSegs);
    s.cut = std::clamp(s.cut, kMinCut, kMaxCut);
    return s;
}

Player::Player(const Settings& s, double startTime) : s_(clampSettings(s)), start_(fin(startTime, -1e9, 1e9, 0.0)) {
    for (int i = 0; i < 4; ++i) phase_[i] = kTwoPi * unit(s_.seed, std::uint64_t(i) + 1);
    kickDir_ = 1;
}

const Frame& Player::step(double t, const Clock& clk, const Controls& c) {
    const double now = fin(t - start_, 0.0, 1e7, lastT_);
    const double dt = first_ ? 0.0 : std::clamp(now - lastT_, 0.0, 0.25);
    first_ = false;
    lastT_ = now;
    const bool on = clk.on && std::isfinite(clk.beat) && std::fabs(clk.beat) < 1e7;
    const double beat = on ? clk.beat : now * 2.0;  // 120 BPM without the clock
    const double build = fin(clk.build, 0.0, 1.0, 0.0);
    const double drop = fin(clk.drop, 0.0, 1.0, 0.0);  // (a drop counts without the clock too: Drop!)
    const double burst = fin(c.burst, 0.0, 2.0, 1.0);
    // The turn: Spin (faster in a build), the beat's clicks, the drops' kicks.
    spun_ = std::fmod(spun_ + fin(c.spin, -20.0, 20.0, 0.12) * (1.0 + 2.0 * build) * dt, kTwoPi * 1024.0);
    const double fb = beat - std::floor(beat);
    const double e = fb < 0.25 ? 1.0 - std::pow(1.0 - fb / 0.25, 3.0) : 1.0;
    const double tick = fin(c.tick, -1.0, 1.0, 0.05);
    const double click = std::fmod(tick * std::floor(beat), kTwoPi) + tick * e;
    if (drop > 0.5 && !dropHigh_) {
        // A new drop: the kick in flight is kept where it got to, and a new one starts (its way seeded).
        kickBase_ = std::fmod(kickBase_ + kickAmp_ * kickDir_ * (1.0 - std::exp(-(now - kickAt_) / kKickTime)), kTwoPi * 64.0);
        kickAt_ = now;
        kickAmp_ = kKick * burst;
        kickDir_ = unit(s_.seed, 100 + std::uint64_t(drops_++)) < 0.7 ? 1.0 : -1.0;
    }
    dropHigh_ = drop > 0.5 ? true : drop < 0.3 ? false : dropHigh_;
    const double kick = kickBase_ + kickAmp_ * kickDir_ * (1.0 - std::exp(-std::max(0.0, now - kickAt_) / kKickTime));
    f_.angle = std::fmod(spun_ + click + kick, kTwoPi);
    // The mirrored part of the picture wanders (two seeded sines each way, tens of seconds).
    const double d = fin(c.drift, 0.0, 1.0, 0.12);
    f_.cx = d * (0.6 * std::sin(0.13 * now + phase_[0]) + 0.4 * std::sin(0.31 * now + phase_[1]));
    f_.cy = d * (0.6 * std::sin(0.11 * now + phase_[2]) + 0.4 * std::sin(0.27 * now + phase_[3]));
    // The beat's pump (a swell on the beat, settling over it), a build's push in.
    f_.pump = std::exp(-4.0 * fb);
    f_.zoom = fin(c.zoom, 0.1, 8.0, 1.0) * (1.0 + fin(c.pump, 0.0, 0.5, 0.04) * f_.pump) * (1.0 + 0.25 * build);
    f_.flare = std::min(1.0, drop * drop * std::min(1.0, burst));
    f_.burst = drop * burst;
    f_.build = build;
    f_.beat = std::fmod(beat, 4096.0);
    f_.line16 = std::int64_t(std::floor(std::fmod(beat, 1e6) * 4.0));
    return f_;
}

}  // namespace reforce::engine::kaleido
