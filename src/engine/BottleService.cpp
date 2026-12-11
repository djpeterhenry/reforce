#include "engine/BottleService.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace reforce::engine::vip {

using dance::BodyPart;
using dance::Rgb;
using dance::V3;

namespace {
constexpr float kPi = 3.14159265f;
// Fabrics (dance::Fabric): the toon plastic, shiny (glass, metal: reflects the visuals), glowing.
constexpr std::uint8_t kMatte = 0, kShiny = 1, kNeon = 4;
const Rgb kBrass{0.86f, 0.66f, 0.30f};
const Rgb kGold{1.0f, 0.74f, 0.18f};

float ease(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
float popIn(float t) {  // 0..1 with an overshoot (a cartoon pop)
    t = std::clamp(t, 0.0f, 1.0f);
    const float c1 = 1.7f, c3 = c1 + 1.0f;
    return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
}
float approach(float v, float target, float rate) {
    return v < target ? std::min(target, v + rate) : std::max(target, v - rate);
}

// A round-ended piece of a bottle from `y0` to `y1` along `up` from `base` (before `scale`), radii r0 / r1; colored
// c0 below `split` (the liquid; from base, before scale) and c1 above it (the empty glass).
BodyPart piece(V3 base, V3 up, float scale, float y0, float y1, float r0, float r1, Rgb c0, Rgb c1, float split,
               std::uint8_t fabric, float flat = 1.0f) {
    BodyPart p;
    p.frame = dance::frameAlong(base + up * (y0 * scale), up, std::fabs(up.y) > 0.9f ? V3{1, 0, 0} : V3{0, 1, 0});
    p.len = std::max(0.0f, (y1 - y0) * scale);
    p.r0 = r0 * scale;
    p.r1 = r1 * scale;
    p.scaleZ = flat;
    p.color0 = c0;
    p.color1 = c1;
    p.split = (split - y0) * scale;
    p.fabric[0] = p.fabric[1] = fabric;
    return p;
}
BodyPart plain(V3 base, V3 up, float scale, float y0, float y1, float r0, float r1, Rgb c, std::uint8_t fabric,
               float flat = 1.0f) {
    return piece(base, up, scale, y0, y1, r0, r1, c, c, 1e9f, fabric, flat);
}
// A flat disc at `o` (a table top), radius r, `half` its half thickness.
BodyPart disc(V3 o, float r, float half, Rgb c, std::uint8_t fabric) {
    BodyPart p;
    p.frame = dance::frameAlong(o, V3{1, 0, 0}, V3{0, 0, 1});  // (local z is world up: scaleZ flattens it)
    p.len = 0;
    p.r0 = p.r1 = r;
    p.scaleZ = half / std::max(r, 1e-4f);
    p.color0 = p.color1 = c;
    p.fabric[0] = p.fabric[1] = fabric;
    return p;
}
BodyPart segment(V3 a, V3 b, float r, Rgb c, std::uint8_t fabric, bool outline = true) {
    BodyPart p;
    const V3 d = b - a;
    const float len = dance::length(d);
    const V3 axis = len > 1e-5f ? d * (1.0f / len) : V3{0, 1, 0};
    p.frame = dance::frameAlong(a, axis, std::fabs(axis.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0});
    p.len = len;
    p.r0 = p.r1 = r;
    p.color0 = p.color1 = c;
    p.fabric[0] = p.fabric[1] = fabric;
    p.outline = outline;
    return p;
}
}  // namespace

// ---- what was ordered

const char* spiritName(Spirit s) {
    switch (s) {
        case Spirit::Vodka: return "vodka";
        case Spirit::Tequila: return "tequila";
        case Spirit::Scotch: return "scotch";
    }
    return "vodka";
}

std::optional<Spirit> parseSpirit(std::string_view name) {
    std::string n;
    for (char c : name) n.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    for (int i = 0; i < kSpiritCount; ++i)
        if (n == spiritName(Spirit(i))) return Spirit(i);
    return std::nullopt;
}

std::optional<Spirit> parseBottleRequest(std::string_view kind) {
    if (kind == "bottle") return Spirit::Vodka;
    if (kind.substr(0, 7) != "bottle:") return std::nullopt;
    return parseSpirit(kind.substr(7)).value_or(Spirit::Vodka);
}

// ---- the bottles

float bottleHeight(Spirit s) {
    switch (s) {
        case Spirit::Vodka: return 0.275f;
        case Spirit::Tequila: return 0.194f;
        case Spirit::Scotch: return 0.234f;
    }
    return 0.25f;
}

void bottleParts(Spirit s, V3 base, V3 up, float scale, std::vector<BodyPart>& out) {
    if (scale <= 0.01f) return;
    up = dance::normalize(up);
    switch (s) {
        case Spirit::Vodka: {
            // Tall and slim, frosted clear glass, nearly clear spirit; a royal blue label, a long neck, a silver cap.
            const Rgb glass{0.90f, 0.95f, 1.0f}, spirit{0.76f, 0.87f, 0.96f};
            out.push_back(piece(base, up, scale, 0.03f, 0.15f, 0.03f, 0.03f, spirit, glass, 0.135f, kShiny));
            out.push_back(plain(base, up, scale, 0.055f, 0.11f, 0.0318f, 0.0318f, {0.12f, 0.26f, 0.66f}, kMatte));
            out.push_back(plain(base, up, scale, 0.115f, 0.118f, 0.0322f, 0.0322f, {0.85f, 0.87f, 0.92f}, kShiny));
            out.push_back(plain(base, up, scale, 0.15f, 0.2f, 0.03f, 0.011f, glass, kShiny));
            out.push_back(plain(base, up, scale, 0.2f, 0.245f, 0.011f, 0.011f, glass, kShiny));
            out.push_back(plain(base, up, scale, 0.245f, 0.262f, 0.0125f, 0.0125f, {0.80f, 0.82f, 0.86f}, kShiny));
            break;
        }
        case Spirit::Tequila: {
            // Squat and round-shouldered, a golden amber reposado; a cream label with an agave green band, a cork.
            const Rgb glass{0.93f, 0.92f, 0.84f}, spirit{0.95f, 0.60f, 0.16f}, wood{0.62f, 0.42f, 0.24f};
            out.push_back(piece(base, up, scale, 0.045f, 0.085f, 0.045f, 0.045f, spirit, glass, 0.12f, kShiny));
            out.push_back(plain(base, up, scale, 0.05f, 0.078f, 0.0468f, 0.0468f, {0.96f, 0.90f, 0.74f}, kMatte));
            out.push_back(plain(base, up, scale, 0.083f, 0.087f, 0.0472f, 0.0472f, {0.20f, 0.50f, 0.32f}, kMatte));
            out.push_back(plain(base, up, scale, 0.12f, 0.155f, 0.016f, 0.016f, glass, kShiny));
            out.push_back(plain(base, up, scale, 0.155f, 0.165f, 0.017f, 0.019f, wood, kMatte));
            out.push_back(plain(base, up, scale, 0.17f, 0.17f, 0.024f, 0.024f, wood, kMatte));
            break;
        }
        case Spirit::Scotch: {
            // A flat-sided decanter in dark smoky glass, deep amber whisky; a black label trimmed in gold, a crystal
            // stopper.
            const Rgb glass{0.30f, 0.25f, 0.20f}, spirit{0.60f, 0.30f, 0.07f};
            const float flat = 0.6f;
            out.push_back(piece(base, up, scale, 0.05f, 0.1f, 0.05f, 0.05f, spirit, glass, 0.13f, kShiny, flat));
            out.push_back(plain(base, up, scale, 0.062f, 0.088f, 0.0515f, 0.0515f, {0.05f, 0.05f, 0.06f}, kMatte, flat));
            for (const float y : {0.056f, 0.094f})
                out.push_back(plain(base, up, scale, y, y + 0.004f, 0.052f, 0.052f, kGold, kShiny, flat));
            out.push_back(plain(base, up, scale, 0.15f, 0.175f, 0.02f, 0.02f, glass, kShiny));
            out.push_back(plain(base, up, scale, 0.2f, 0.2f, 0.034f, 0.034f, {0.86f, 0.84f, 0.80f}, kShiny));
            break;
        }
    }
}

// ---- the table

V3 tablePlace(const Area& a) {
    const float z = a.z0 + 0.3f;
    return {a.edgeAt(z) + 0.42f, 0.0f, z};
}

V3 tableSlot(V3 table, int slot) {
    static constexpr float kAt[kTableBottles][2] = {{0.05f, 0.0f}, {-0.07f, -0.06f}, {-0.06f, 0.07f}};
    const int i = std::clamp(slot, 0, kTableBottles - 1);
    return {table.x + kAt[i][0], kTableTop + 0.012f, table.z + kAt[i][1]};
}

void tableParts(V3 table, float shown, std::vector<BodyPart>& out) {
    const float s = popIn(shown);
    if (s <= 0.01f) return;
    const float x = table.x, z = table.z, top = kTableTop * s;
    // A weighted round base, a brass pedestal, a brass rim under a glossy black top.
    BodyPart base = segment({x, 0.012f * s, z}, {x, 0.012f * s, z}, 0.02f * s, kBrass, kShiny);
    base.scaleX = base.scaleZ = 4.5f;
    out.push_back(base);
    out.push_back(segment({x, 0.01f, z}, {x, top - 0.02f * s, z}, 0.018f * s, kBrass, kShiny));
    out.push_back(disc({x, top - 0.006f * s, z}, (kTableRadius + 0.008f) * s, 0.01f * s, kBrass, kShiny));
    out.push_back(disc({x, top + 0.002f * s, z}, kTableRadius * s, 0.01f * s, {0.04f, 0.04f, 0.05f}, kShiny));
}

// ---- the servers

DancerSpec serverSpec(std::uint32_t seed, int role) {
    DancerSpec s;
    for (std::uint32_t k = 0; k < 64; ++k) {  // (half of generateDancer's characters are feminine)
        s = generateDancer(dance::Style::Disco, seed + k * 7919u);
        if (s.feminine) break;
    }
    s.name = role == 0 ? "Bottle service" : "Bottle service (sparkler)";
    s.tag.clear();
    s.random = false;
    s.feminine = true;
    dance::Look& L = s.look;
    // Little black cocktail dresses (Peter 2026-12-09: "more like black cocktail dresses"), black heels; no hat, no
    // glasses, no glow sticks. Not pure black: the toon shading and the highlight still show the dress's shape.
    L.outfit = dance::Outfit::Dress;
    L.top = {0.07f, 0.065f, 0.075f};
    L.bottom = L.top;
    L.topFabric = L.bottomFabric = dance::Fabric::Matte;
    L.topPattern = L.bottomPattern = dance::Pattern::None;
    L.shoes = {0.05f, 0.04f, 0.05f};
    L.accent = {0.55f, 0.035f, 0.10f};
    L.hat = dance::Hat::None;
    L.glasses = dance::Glasses::None;
    L.glowSticks = false;
    L.beard = dance::Beard::None;
    L.lashes = true;
    L.lips = Rgb{0.62f, 0.05f, 0.12f};
    L.mouth = dance::Mouth::Smile;
    // (Within the usual ranges: as tall as most, a little slimmer.)
    L.build = std::min(L.build, 0.95f);
    L.belly = 0.0f;
    return s;
}

dance::DancePose serverPose(double beat, const dance::Skeleton& sk, const ServerArm& arm) {
    dance::DancePose p = dance::restPose(sk);
    const float sy = sk.shoulderY, b = float(std::max(0.0, beat));
    // A small sway, the weight from foot to foot on the beat; a smile.
    const float sw = std::sin(b * kPi);
    p.hip.x = 0.012f * sw;
    p.hipRoll = 0.05f * sw;
    p.chestRoll = -0.035f * sw;
    p.headRoll = 0.035f * std::sin(b * kPi + 0.6f);
    p.mouth = 0.3f;
    p.brow = 0.25f;
    // Her left hand on her hip, the elbow out.
    p.handL = {sk.shoulderHalf - 0.01f, sy - 0.17f, -0.01f};
    p.elbowL = {1.0f, 0.0f, -0.4f};
    // Her right arm: at rest, reaching down to the table, up high, or an open hand.
    V3 h = p.handR, e{};
    const V3 down{-0.10f, sy - 0.04f, 0.21f}, high{-sk.shoulderHalf - 0.06f, sy + 0.2f, 0.04f},
        open{-sk.shoulderHalf - 0.15f, sy - 0.1f, 0.12f};
    const float d = ease(arm.down), u = ease(arm.up), g = ease(arm.gesture);
    h = dance::lerp(h, down, d);
    e = dance::lerp(e, V3{-0.5f, -0.7f, -0.1f}, d);
    h = dance::lerp(h, high, u);
    e = dance::lerp(e, V3{-1.0f, 0.0f, -0.15f}, u);
    h = dance::lerp(h, open, g);
    e = dance::lerp(e, V3{-0.6f, -0.6f, -0.2f}, g);
    p.handR = h;
    p.elbowR = e;
    // Both up (a sparkler in each hand): the left arm off her hip, mirroring the right's reach up.
    if (arm.both && u > 0) {
        p.handL = dance::lerp(p.handL, V3{-high.x, high.y, high.z}, u);
        p.elbowL = dance::lerp(p.elbowL, V3{1.0f, 0.0f, -0.15f}, u);
    }
    p.chestPitch = 0.2f * d;
    p.hipPitch = 0.08f * d;
    p.hip.y = -0.02f * d;
    p.fist = 0.7f * (1.0f - g);
    p.headPitch = 0.1f * d;
    return p;
}

// ---- the order of things

const char* serveName(Serve s) {
    switch (s) {
        case Serve::None: return "none";
        case Serve::WalkIn: return "bringing a bottle to the VIP";
        case Serve::Present: return "presenting the bottle";
        case Serve::SetDown: return "setting the bottle down";
        case Serve::Burnout: return "the sparkler burning out";
        case Serve::WalkOut: return "heading back";
    }
    return "";
}

bool BottleService::order(Spirit s, std::string who) {
    if (int(queue_.size()) >= kOrderQueue) return false;
    queue_.push_back({s, std::move(who)});
    return true;
}

void BottleService::clear() {
    const double t = time_;
    const std::uint32_t r = rng_;
    *this = BottleService();
    time_ = t;
    rng_ = r;
}

std::pair<float, float> BottleService::entry(int i) const {
    // In front of the table (clear of it), off the frame's left edge; the sparkler half a step behind.
    const float z = table_.z + 0.45f;
    return {area_.edgeAt(z) - 0.75f - (i == 1 ? 0.5f : 0.0f), z};
}

int BottleService::freeSlot() {
    for (int s = 0; s < kTableBottles; ++s)
        if (std::none_of(bottles_.begin(), bottles_.end(), [&](const OnTable& b) { return b.slot == s && b.gone < 0; }))
            return s;
    // Full: the oldest one makes room (gone long before the new one is set down).
    OnTable* oldest = nullptr;
    for (OnTable& b : bottles_)
        if (b.gone < 0 && (!oldest || b.since < oldest->since)) oldest = &b;
    if (!oldest) return 0;
    oldest->gone = time_;
    return oldest->slot;
}

void BottleService::begin() {
    const Order o = queue_.front();
    queue_.pop_front();
    spirit_ = o.spirit;
    who_ = o.who;
    phase_ = Serve::WalkIn;
    since_ = time_;
    carrying_ = true;
    leg_[0] = leg_[1] = 0;
    slotNo_ = freeSlot();
    arm_[0] = {1.0f, 0.0f, 0.0f};  // (the bottle up from the start: they come in with it)
    arm_[1] = {1.0f, 0.0f, 0.0f};
    sparkle_ = 0;
    burnt_ = 0;
    for (int i = 0; i < 2; ++i) slot_[std::size_t(i)] = entry(i);
}

float BottleService::settle() const {
    if (phase_ != Serve::SetDown) return 0.0f;
    const float k = float((time_ - since_) / kSetDownSeconds);
    return ease((k - 0.45f) / 0.55f);
}

float BottleService::bottleScale(const OnTable& b) const {
    if (b.gone < 0) return 1.0f;
    return 1.0f - ease(float((time_ - b.gone) / kBottleGone));
}

void BottleService::step(double dt, const Area& a, bool up, const std::array<std::pair<float, float>, 2>& at) {
    dt = std::clamp(dt, 0.0, 0.25);
    time_ += dt;
    area_ = a;
    table_ = tablePlace(a);
    // The VIP gone (its last guest out, or Clear): the servers head off with whatever they carry, the waiting orders
    // are dropped, the bottles go with the table.
    if (!up) {
        queue_.clear();
        if (phase_ != Serve::None && phase_ != Serve::WalkOut) {
            phase_ = Serve::WalkOut;
            since_ = time_;
            leg_[0] = leg_[1] = 1;  // (straight off: the table is going)
        }
        for (OnTable& b : bottles_)
            if (b.gone < 0) b.gone = time_;
    }
    if (phase_ == Serve::None && up && !queue_.empty()) begin();
    const double in = time_ - since_;
    const float tx = table_.x, tz = table_.z;
    // (The bottle in front, by the table; the sparkler behind her to the right, held up over her: neither hides the
    // other from the stage camera. Just over kMinApart apart.)
    const std::pair<float, float> spot[2] = {{tx + 0.32f, tz + 0.25f}, {tx + 0.70f, tz - 0.04f}};
    const float laneZ = tz + 0.45f;
    auto near = [&](int i, std::pair<float, float> p, float r) {
        return std::hypot(at[std::size_t(i)].first - p.first, at[std::size_t(i)].second - p.second) < r;
    };
    auto go = [&](Serve s) {
        phase_ = s;
        since_ = time_;
    };
    const float nan = std::nanf("");
    ServerArm want[2] = {arm_[0], arm_[1]};
    switch (phase_) {
        case Serve::None: break;
        case Serve::WalkIn: {
            // Along the lane in front of the table, then to their spots.
            for (int i = 0; i < 2; ++i) {
                const std::pair<float, float> lane{spot[i].first, laneZ};
                if (leg_[i] == 0 && near(i, lane, 0.15f)) leg_[i] = 1;
                slot_[std::size_t(i)] = leg_[i] == 0 ? lane : spot[i];
                facing_[std::size_t(i)] = nan;
            }
            want[0] = want[1] = {1.0f, 0.0f, 0.0f};
            const bool there = leg_[0] == 1 && leg_[1] == 1 && near(0, spot[0], 0.12f) && near(1, spot[1], 0.12f);
            if (there || in > kWalkMaxSeconds) go(Serve::Present);
            break;
        }
        case Serve::Present:
            slot_ = {spot[0], spot[1]};
            facing_ = {-0.3f, -0.45f};
            want[0] = want[1] = {1.0f, 0.0f, 0.0f};
            if (in >= kPresentSeconds) go(Serve::SetDown);
            break;
        case Serve::SetDown: {
            slot_ = {spot[0], spot[1]};
            const V3 to = tableSlot(table_, slotNo_);
            facing_ = {std::atan2(to.x - spot[0].first, to.z - spot[0].second), -0.45f};
            want[0] = {0.0f, 1.0f, 0.0f};
            want[1] = {1.0f, 0.0f, 0.0f};
            if (in >= kSetDownSeconds) {
                bottles_.push_back({spirit_, slotNo_, time_, -1.0});
                carrying_ = false;
                go(Serve::Burnout);
            }
            break;
        }
        case Serve::Burnout:
            slot_ = {spot[0], spot[1]};
            facing_ = {-0.3f, -0.45f};
            want[0] = {0.0f, 0.0f, 1.0f};
            want[1] = {in < kSparklerAfter + kSparklerOut ? 1.0f : 0.0f, 0.0f, 0.0f};
            if (in >= kSparklerAfter + kSparklerOut + 0.6) {
                go(Serve::WalkOut);
                leg_[0] = leg_[1] = 0;
            }
            break;
        case Serve::WalkOut: {
            // Back to the lane, then off the left edge; the sparkler a moment after the bottle.
            for (int i = 0; i < 2; ++i) {
                if (i == 1 && in < 0.7 && leg_[1] == 0) {
                    slot_[1] = spot[1];
                    continue;
                }
                const std::pair<float, float> lane{spot[i].first, laneZ};
                if (leg_[i] == 0 && near(i, lane, 0.15f)) leg_[i] = 1;
                slot_[std::size_t(i)] = leg_[i] == 0 ? lane : entry(i);
                facing_[std::size_t(i)] = nan;
            }
            want[0] = want[1] = {};
            const bool off = leg_[0] == 1 && leg_[1] == 1 && at[0].first < entry(0).first + 0.2f &&
                             at[1].first < entry(1).first + 0.2f;
            if (off || in > kWalkMaxSeconds) {
                carrying_ = false;
                phase_ = Serve::None;  // (the stage takes the servers away; the next order begins on the next step)
                since_ = time_;
            }
            break;
        }
    }
    // The arms ease (about half a second); the bottle arm's reach down is quicker (it is short).
    for (int i = 0; i < 2; ++i) {
        ServerArm& m = arm_[std::size_t(i)];
        const float r = float(dt / 0.5);
        m.up = approach(m.up, want[i].up, r * (phase_ == Serve::SetDown ? 1.6f : 1.0f));
        m.down = approach(m.down, want[i].down, r * 1.6f);
        m.gesture = approach(m.gesture, want[i].gesture, r);
    }
    // The sparkler: lit as they come in, burning while the bottle is shown and set down and a little after, then
    // sputtering out.
    {
        float level = 0;
        if (phase_ == Serve::WalkIn) level = ease(float(in / 0.3));
        else if (phase_ == Serve::Present || phase_ == Serve::SetDown) level = 1;
        else if (phase_ == Serve::Burnout && in < kSparklerAfter) level = 1;
        else if (phase_ == Serve::Burnout && in < kSparklerAfter + kSparklerOut) {
            const float k = float((in - kSparklerAfter) / kSparklerOut);
            rng_ = rng_ * 1664525u + 1013904223u;
            const float r = float(rng_ >> 8) / float(1u << 24);
            level = (1.0f - k) * (r < 0.55f * k ? 0.15f : 1.0f);  // (dropping out now and then as it dies)
        }
        sparkle_ = level;
        if (phase_ != Serve::None) {
            constexpr double kBurn = 13.0;  // about how long it burns: the stick burnt down by the end
            if (level > 0) burnt_ = std::min(1.0f, burnt_ + float(dt / kBurn));
            if (phase_ == Serve::WalkOut || (phase_ == Serve::Burnout && in >= kSparklerAfter + kSparklerOut))
                burnt_ = 1.0f;
        }
    }
    // The bottles: each kBottleStaySeconds, then shrinking away.
    for (OnTable& b : bottles_)
        if (b.gone < 0 && time_ - b.since >= kBottleStaySeconds) b.gone = time_;
    std::erase_if(bottles_, [&](const OnTable& b) { return b.gone >= 0 && time_ - b.gone >= kBottleGone; });
    // The table: up while something is served or stands on it.
    const bool table = up && (phase_ != Serve::None || !bottles_.empty());
    tableShown_ = approach(tableShown_, table ? 1.0f : 0.0f, float(dt / kTableAppear));
}

// ---- the sparkler

float Sparkler::rand01() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return float(rng_ >> 8) / float(1u << 24);
}

void Sparkler::step(double dt, V3 tip, float level) {
    dt = std::clamp(dt, 0.0, 0.1);
    const float h = float(dt);
    tip_ = tip;
    level_ = std::clamp(level, 0.0f, 1.0f);
    flicker_ = 0.8f + 0.4f * rand01();
    // A bottle sparkler: a fountain of fine sparks out of the top, about 40 cm high (a dancer is about 1.7 m),
    // fanning out and falling, white hot cooling to gold. (Peter 2026-12-09: "just a little bit bigger and more
    // prominent": more sparks, higher and wider, a little longer lived; was 420 a second, 30 cm.)
    if (level_ > 0) {
        carry_ += dt * 560.0 * double(level_);
        const int n = int(carry_);
        carry_ -= n;
        for (int i = 0; i < n && int(sparks_.size()) < kMaxSparklerSparks; ++i) {
            Spark s;
            const float a = 2.0f * kPi * rand01(), c = 0.62f * std::sqrt(rand01());
            const float sp = 1.05f + 1.15f * rand01();
            s.v = {std::cos(a) * std::sin(c) * sp, std::cos(c) * sp, std::sin(a) * std::sin(c) * sp};
            s.p = tip + s.v * float(dt * rand01());
            s.life = 0.35f + 0.45f * rand01();
            s.heat = 0.7f + 0.5f * rand01();
            sparks_.push_back(s);
        }
    } else {
        carry_ = 0;
    }
    for (Spark& s : sparks_) {
        s.age += h;
        s.v.y -= 5.8f * h;
        const float drag = std::exp(-1.2f * h);
        s.v = s.v * drag;
        s.p = s.p + s.v * h;
    }
    std::erase_if(sparks_, [](const Spark& s) { return s.age >= s.life || s.p.y < 0.0f; });
}

void Sparkler::streaks(std::vector<stagefx::Streak>& out) const {
    for (const Spark& s : sparks_) {
        const float t = s.age / s.life;
        Rgb c;
        if (t < 0.3f) {
            const float k = t / 0.3f;
            c = {1.0f, 0.97f - 0.15f * k, 0.88f - 0.4f * k};
        } else {
            const float k = std::min(1.0f, (t - 0.3f) / 0.7f);
            c = {1.0f, 0.82f - 0.3f * k, 0.48f - 0.3f * k};
        }
        stagefx::Streak st;
        st.kind = stagefx::Streak::Spark;
        st.b = s.p;
        st.a = s.p - s.v * 0.035f;
        st.widthA = 0.004f;
        st.widthB = 0.008f;
        st.color = c;
        st.bright = s.heat * std::pow(1.0f - t, 1.2f) * 1.9f;
        out.push_back(st);
    }
    // The burning tip itself: a hot white dot.
    if (level_ > 0) {
        stagefx::Streak d;
        d.kind = stagefx::Streak::Dot;
        d.a = d.b = tip_;
        d.widthA = d.widthB = 0.045f * (0.7f + 0.3f * level_);
        d.color = {1.0f, 0.93f, 0.75f};
        d.bright = 1.7f * level_ * flicker_;
        out.push_back(d);
    }
}

void Sparkler::lights(std::vector<stagefx::SparkLight>& out) const {
    if (level_ <= 0) return;
    stagefx::SparkLight l;
    l.p = tip_ + V3{0.0f, 0.08f, 0.0f};
    l.level = 0.95f * level_ * flicker_;
    l.color = {1.0f, 0.8f, 0.5f};
    l.falloff = 7.0f;  // (a little further reach)
    out.push_back(l);
}

V3 sparklerParts(V3 hand, float scale, float sparkle, float burnt, std::vector<BodyPart>& out) {
    // A thin wire stick held upright, gray where it is still to burn, dark where it has; the lit end glowing.
    const float len = 0.15f * scale, gone = 0.6f * std::clamp(burnt, 0.0f, 1.0f);
    const V3 a = hand + V3{0.0f, -0.02f * scale, 0.0f};
    const V3 end = a + V3{0.0f, len * (1.0f - gone), 0.0f};
    BodyPart stick = segment(a, end, 0.0045f * scale, {0.62f, 0.62f, 0.6f}, kShiny);
    // (The coated part, thicker, between the handle and the lit end.)
    out.push_back(stick);
    if (len * (1.0f - gone) > 0.05f * scale) {
        BodyPart coat = segment(a + V3{0.0f, 0.05f * scale, 0.0f}, end, 0.008f * scale, {0.55f, 0.5f, 0.45f}, kMatte);
        out.push_back(coat);
    }
    if (sparkle > 0) {
        BodyPart glow = segment(end, end, 0.011f * scale, {1.0f, 0.9f, 0.6f}, kNeon, false);
        out.push_back(glow);
    }
    return end;
}

}  // namespace reforce::engine::vip
