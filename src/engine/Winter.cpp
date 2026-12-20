// reforce extension: winter and Christmas things for the dance floor (engine/Winter.hpp; docs/dancers-design.md
// "Winter and Christmas").
#include "engine/Winter.hpp"

#include <algorithm>
#include <cmath>

namespace reforce::engine::winter {

using dance::Frame;
using dance::Material;

namespace {

constexpr float kPi = 3.14159265f;
// Fabrics in the stage shader (DancerPipeline shadeBody): 0 matte, 1 shiny, 3 velvet, 7 lit by itself (LED: as bright
// as its color), 8 snow (matte white with glitter).
constexpr std::uint8_t kMatte = 0, kShiny = 1, kVelvet = 3, kLit = 7, kSnow = 8;

std::uint64_t mix64(std::uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x;
}
float hash01(std::uint32_t a, std::uint32_t b) {
    return float(mix64((std::uint64_t(a) << 32) ^ b ^ 0x9e3779b97f4a7c15ull) >> 40) / float(1u << 24);
}
float approach(float v, float target, float rate) {
    return v < target ? std::min(target, v + rate) : std::max(target, v - rate);
}
Rgb scaled(Rgb c, float k) { return {c.r * k, c.g * k, c.b * k}; }
Rgb mixRgb(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

BodyPart seg(V3 a, V3 b, float r0, float r1, Rgb c, std::uint8_t fabric, bool outline = true, V3 xHint = {0, 0, 1}) {
    BodyPart p;
    const V3 d = b - a;
    p.frame = dance::frameAlong(a, dance::length(d) > 1e-6f ? d : V3{0, 1, 0}, xHint);
    p.len = dance::length(d);
    p.r0 = r0;
    p.r1 = r1;
    p.color0 = p.color1 = c;
    p.fabric[0] = p.fabric[1] = fabric;
    p.outline = outline;
    return p;
}
BodyPart ball(V3 o, float r, Rgb c, std::uint8_t fabric, bool outline = true) {
    return seg(o, o, r, r, c, fabric, outline);
}
// A rounded box (Material::Box: the capsule mesh drawn as a superellipsoid): its center, width (x), height, depth
// (z), turned `yaw` about the vertical, then by `f` (a frame whose axes turn it; its origin ignored).
BodyPart box(V3 center, float w, float h, float d, Rgb c, std::uint8_t fabric, const Frame& turn = Frame{}) {
    BodyPart p;
    p.frame.o = center;
    p.frame.x = turn.x;
    p.frame.y = turn.y;
    p.frame.z = turn.z;
    p.len = 0;
    p.r0 = p.r1 = 0.5f * h;
    p.scaleX = w / std::max(h, 1e-5f);
    p.scaleZ = d / std::max(h, 1e-5f);
    p.color0 = p.color1 = c;
    p.fabric[0] = p.fabric[1] = fabric;
    p.material = Material::Box;
    return p;
}
Frame yawFrame(float yaw) { return Frame{}.rotatedY(yaw); }

}  // namespace

std::string_view bulbsName(Bulbs b) { return b == Bulbs::Warm ? "warm" : "multi"; }

Rgb bulbColor(Bulbs b, int i) {
    if (b == Bulbs::Warm) return {1.0f, 0.70f, 0.36f};
    // Classic big bulbs: red, green, blue, amber, magenta (in that order along a string).
    static const Rgb kMulti[] = {{1.0f, 0.10f, 0.08f}, {0.12f, 0.95f, 0.25f}, {0.15f, 0.35f, 1.0f},
                                 {1.0f, 0.62f, 0.08f}, {0.95f, 0.18f, 0.75f}};
    return kMulti[((i % 5) + 5) % 5];
}

float popIn(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float c1 = 1.7f, c3 = c1 + 1.0f;
    return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
}
float ease(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float chase(int pattern, int i, int n, double beat, float build, float burst, std::uint32_t seed) {
    n = std::max(n, 1);
    const double bi = std::floor(beat);
    const float ph = float(beat - bi);
    const float decay = std::exp(-ph * 3.0f);
    const float t = (float(i) + 0.5f) / float(n);  // along the string (the tree: bottom to top)
    float l = 0.12f;
    switch (pattern) {
        case 0: {  // chase: a comet every 8 bulbs runs one gap a beat
            double x = double(i) / 8.0 - beat;
            x -= std::floor(x);
            const float k = 1.0f - float(x);
            l = 0.1f + 1.05f * k * k * k * k;
            break;
        }
        case 1:  // alternate: every other bulb, flipping on the beat
            l = (i + std::int64_t(bi)) % 2 == 0 ? 0.3f + 0.85f * decay : 0.1f;
            break;
        case 2: {  // twinkle: random bulbs on every half beat, a soft glow under them
            const double hb = std::floor(beat * 2.0);
            const float h = hash01(std::uint32_t(i) * 2654435761u + seed, std::uint32_t(std::int64_t(hb)));
            const float hp = float(beat * 2.0 - hb);
            l = 0.22f + 0.08f * std::sin(float(i) * 1.7f + float(beat) * 0.8f);
            if (h > 0.6f) l = std::max(l, 1.15f * std::exp(-hp * 2.2f));
            break;
        }
        case 3: {  // fill: over a bar they fill up from the start of the string, then all flash on the downbeat
            const float f = float(beat / 4.0 - std::floor(beat / 4.0));
            l = t < f * 1.15f ? 0.35f + 0.7f * decay : 0.1f;
            break;
        }
        default: break;
    }
    if (build > 0.02f) {
        // A breakdown building: the bulbs fill up as it rises, the top of the fill flickering in sixteenths.
        const float lvl = std::clamp(build, 0.0f, 1.0f) * 1.05f;
        float b = 0.06f;
        if (t < lvl) {
            const bool top = t > lvl - 0.12f;
            const float h = hash01(std::uint32_t(i) * 747796405u + seed, std::uint32_t(std::int64_t(std::floor(beat * 4.0))));
            b = top ? (h > 0.45f ? 1.25f : 0.3f) : 0.55f + 0.45f * decay;
        }
        l += (b - l) * ease((build - 0.02f) / 0.2f);
    }
    if (burst > 0.0f) l += (2.0f - l) * std::clamp(burst, 0.0f, 1.0f);
    return l;
}

// ---- the tree

namespace {
// Its tiers: bottom, top, radius at the bottom (stage units, before the pop).
struct Tier {
    float y0, y1, r;
};
constexpr Tier kTiers[] = {{0.10f, 0.52f, 0.34f}, {0.30f, 0.68f, 0.27f}, {0.48f, 0.82f, 0.20f}, {0.64f, 0.93f, 0.13f}};
constexpr float kStarY = 0.955f;
const Rgb kTreeGreen{0.07f, 0.36f, 0.16f};
const Rgb kTreeGreenTop{0.12f, 0.48f, 0.22f};
const Rgb kGold{1.0f, 0.76f, 0.22f};
}  // namespace

float Tree::radiusAt(float y) {
    float r = 0.0f;
    for (const Tier& t : kTiers)
        if (y >= t.y0 && y <= t.y1) r = std::max(r, t.r * (1.0f - (y - t.y0) / (t.y1 - t.y0)) + 0.012f);
    return r;
}

Tree::Tree(std::uint64_t seed) : rng_(seed) {}

float Tree::rand01() {
    rng_ = mix64(rng_ + 0x9e3779b97f4a7c15ull);
    return float(rng_ >> 40) / float(1u << 24);
}

V3 Tree::bulbAt(int i) const {
    // A garland spiraling up the tree, 5.5 turns, just outside the needles.
    const float t = (float(i) + 0.5f) / float(kTreeBulbs);
    const float y = 0.12f + 0.8f * t;
    const float a = t * 5.5f * 2.0f * kPi + 0.6f;
    const float r = radiusAt(y) + 0.008f;
    const float s = popIn(shown_) * kTreeScale;
    return base_ + V3{std::sin(a) * r, y, std::cos(a) * r} * s;
}

V3 Tree::starAt() const { return base_ + V3{0, kStarY + 0.04f, 0} * (popIn(shown_) * kTreeScale); }

void Tree::step(double dt, const Music& m, const Stage& s) {
    // Its corner, or a spot clear of the toons; moved further than a step: out (a quick pop), then in there.
    const V3 to = std::isfinite(s.treeX) ? V3{s.treeX, 0.0f, s.treeZ} : V3{kTreeSide * s.st.halfWidthAt(kTreeZ), 0.0f, kTreeZ};
    const bool away = shown_ > 0.01f && dance::length(to - base_) > 0.05f;
    shown_ = approach(shown_, want_ && !away ? 1.0f : 0.0f, float(dt) / (away ? 0.35f : want_ ? 1.3f : 0.7f));
    if (!away || shown_ <= 0.01f) base_ = to;
    beat_ = m.beat;
    build_ = approach(build_, float(m.build), float(dt) * 0.8f);
    // A drop: every bulb blazes and fades back over two beats, the star flashes and throws sparks, a new pattern.
    if (m.drop > 0.9 && lastDrop_ < 0.5 && shown_ > 0.5f) {
        burst_ = 1.0f;
        starFlash_ = 1.0f;
        build_ = 0.0f;
        patternBar_ = -1;
        const V3 star = starAt();
        for (int k = 0; k < 150; ++k) {
            Spark sp;
            const float az = rand01() * 2.0f * kPi, up = 0.2f + 0.8f * rand01();
            const float speed = 0.8f + 1.4f * rand01();
            const float across = std::sqrt(std::max(0.0f, 1.0f - up * up));
            sp.p = star;
            sp.v = V3{std::cos(az) * across, up, std::sin(az) * across} * speed;
            sp.life = 0.7f + 0.9f * rand01();
            const float w = rand01();
            sp.c = w < 0.5f ? Rgb{1.0f, 0.85f, 0.45f} : w < 0.8f ? Rgb{1.0f, 1.0f, 0.95f} : bulbColor(bulbs_, int(rand01() * 5.0f));
            sparks_.push_back(sp);
        }
    }
    lastDrop_ = m.drop;
    burst_ = std::max(0.0f, burst_ - float(dt * m.bps) / 2.0f);
    starFlash_ = std::max(0.0f, starFlash_ - float(dt) / 1.2f);
    // A new pattern every 4 bars (seeded, never the same twice running).
    const std::int64_t bar4 = std::int64_t(std::floor(m.beat / 16.0));
    if (bar4 != patternBar_) {
        patternBar_ = bar4;
        int next;
        do {
            picks_ = picks_ * 1664525u + 1013904223u;
            next = int((picks_ >> 16) % std::uint32_t(kChasePatterns));
        } while (next == pattern_);
        pattern_ = next;
    }
    for (int i = 0; i < kTreeBulbs; ++i)
        level_[std::size_t(i)] = chase(pattern_, i, kTreeBulbs, m.beat, build_, burst_, 0x7ee5u);
    for (Spark& sp : sparks_) {
        sp.age += float(dt);
        sp.v = sp.v * std::exp(-1.6f * float(dt));
        sp.v.y -= 2.4f * float(dt);
        sp.p = sp.p + sp.v * float(dt);
    }
    sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(),
                                 [](const Spark& sp) { return sp.age >= sp.life || sp.p.y < 0.0f; }),
                  sparks_.end());
}

void Tree::parts(std::vector<BodyPart>& out) const {
    const float s = popIn(shown_) * kTreeScale;
    if (s <= 0.01f) return;
    const V3 o = base_;
    auto at = [&](V3 p) { return o + p * s; };
    // The skirt: red velvet with a white fur trim.
    {
        BodyPart rim = ball(at({0, 0.008f, 0}), 0.33f * s, {0.92f, 0.92f, 0.95f}, kSnow, false);
        rim.frame = dance::frameAlong(at({0, 0.008f, 0}), {1, 0, 0}, {0, 0, 1});
        rim.scaleZ = 0.03f;
        out.push_back(rim);
        BodyPart skirt = rim;
        skirt.frame.o = at({0, 0.016f, 0});
        skirt.r0 = skirt.r1 = 0.29f * s;
        skirt.scaleZ = 0.05f;
        skirt.color0 = skirt.color1 = {0.62f, 0.04f, 0.07f};
        skirt.fabric[0] = skirt.fabric[1] = kVelvet;
        out.push_back(skirt);
    }
    out.push_back(seg(at({0, 0.0f, 0}), at({0, 0.16f, 0}), 0.045f * s, 0.04f * s, {0.36f, 0.22f, 0.12f}, kMatte));
    // The tiers: cones (the capsule's bottom cap cut away), darker below.
    for (const Tier& t : kTiers) {
        BodyPart c = seg(at({0, t.y0, 0}), at({0, t.y1, 0}), t.r * s, 0.012f * s, kTreeGreen, kMatte);
        c.color1 = kTreeGreenTop;
        c.split = 0.45f * (t.y1 - t.y0) * s;
        c.clip = {0, -1, 0, 0};
        c.pattern[0] = c.pattern[1] = 5;  // zigzag: boughs
        c.ink = scaled(kTreeGreen, 0.62f);
        c.period = 0.045f * s;
        out.push_back(c);
    }
    // Ornaments: shiny balls, red, gold, silver and blue, all round.
    static const Rgb kBalls[] = {{0.85f, 0.06f, 0.08f}, {1.0f, 0.74f, 0.2f}, {0.85f, 0.87f, 0.92f}, {0.15f, 0.3f, 0.95f}};
    for (int j = 0; j < kTreeOrnaments; ++j) {
        const float y = 0.17f + 0.68f * (float(j) + 0.5f) / float(kTreeOrnaments);
        const float a = float(j) * 2.39996f + 0.3f;
        const float r = radiusAt(y) + 0.012f;
        out.push_back(ball(at({std::sin(a) * r, y, std::cos(a) * r}), 0.026f * s, kBalls[j % 4], kShiny));
    }
    // The garland's bulbs: lit by themselves (a dim glass color when off).
    for (int i = 0; i < kTreeBulbs; ++i) {
        const float l = level_[std::size_t(i)] * std::min(1.0f, shown_ * 1.5f);
        const Rgb c = bulbColor(bulbs_, i);
        const Rgb lit = mixRgb(scaled(c, 0.25f + 0.85f * std::min(l, 1.0f)), {1.0f, 1.0f, 0.95f}, std::clamp(l - 1.0f, 0.0f, 0.7f));
        out.push_back(ball(bulbAt(i), 0.015f * s, lit, kLit, false));
    }
    // The star: five gold points in the plane facing the camera.
    const V3 star = starAt();
    const float glow = 0.85f + 0.25f * float(std::exp(-3.0 * (beat_ / 4.0 - std::floor(beat_ / 4.0)) * 4.0)) + 0.6f * starFlash_;
    const Rgb sc = scaled(kGold, std::min(glow, 1.25f));
    for (int k = 0; k < 5; ++k) {
        const float a = kPi * 0.5f + float(k) * 2.0f * kPi / 5.0f;
        BodyPart p = seg(star, star + V3{std::cos(a), std::sin(a), 0} * (0.075f * s), 0.03f * s, 0.004f * s, sc, kLit, true,
                         {0, 0, 1});
        p.scaleX = 0.45f;  // (local x is world z: flat)
        out.push_back(p);
    }
}

void Tree::streaks(std::vector<stagefx::Streak>& out) const {
    const float s = popIn(shown_) * kTreeScale;
    if (s <= 0.01f) return;
    const float on = std::min(1.0f, shown_ * 1.5f);
    for (int i = 0; i < kTreeBulbs; ++i) {
        const float l = level_[std::size_t(i)];
        if (l < 0.2f) continue;
        stagefx::Streak d;
        d.kind = stagefx::Streak::Dot;
        d.a = d.b = bulbAt(i);
        d.widthA = d.widthB = 0.05f * s * (0.8f + 0.25f * std::min(l, 2.0f));
        d.color = bulbColor(bulbs_, i);
        d.bright = 0.55f * std::min(l, 2.0f) * on;
        out.push_back(d);
    }
    stagefx::Streak st;
    st.kind = stagefx::Streak::Dot;
    st.a = st.b = starAt();
    st.widthA = st.widthB = (0.16f + 0.14f * starFlash_) * s;
    st.color = {1.0f, 0.82f, 0.45f};
    st.bright = (0.5f + 1.2f * starFlash_) * on;
    out.push_back(st);
    for (const Spark& sp : sparks_) {
        stagefx::Streak k;
        k.kind = stagefx::Streak::Spark;
        k.a = sp.p;
        k.b = sp.p - sp.v * 0.03f;
        k.widthA = k.widthB = 0.006f;
        k.color = sp.c;
        k.bright = 1.6f * (1.0f - sp.age / sp.life);
        out.push_back(k);
    }
}

void Tree::lights(std::vector<stagefx::SparkLight>& out) const {
    if (shown_ <= 0.01f || out.size() >= 16) return;
    float sum = 0;
    for (float l : level_) sum += std::min(l, 2.0f);
    stagefx::SparkLight L;
    L.p = base_ + V3{0, 0.45f * kTreeScale * popIn(shown_), 0.25f * kTreeScale};
    L.level = std::min(1.2f, 0.25f * shown_ + 0.35f * sum / float(kTreeBulbs) + 0.5f * burst_);
    L.color = bulbs_ == Bulbs::Warm ? Rgb{1.0f, 0.7f, 0.4f} : Rgb{1.0f, 0.75f, 0.6f};
    L.falloff = 5.0f;
    out.push_back(L);
}

void Tree::shadows(std::vector<std::array<float, 4>>& out) const {
    if (shown_ > 0.01f) out.push_back({base_.x, base_.z, 0.42f * kTreeScale * popIn(shown_), 0.55f * std::min(1.0f, shown_)});
}

Keep Tree::keep() const { return {base_.x, base_.z, shown_ > 0.01f || want_ ? 0.36f * kTreeScale : 0.0f}; }

// ---- string lights

void Garland::step(double dt, const Music& m, const Stage& s) {
    time_ += dt;
    shown_ = approach(shown_, want_ ? 1.0f : 0.0f, float(dt) / (want_ ? 1.6f : 1.0f));
    build_ = approach(build_, float(m.build), float(dt) * 0.8f);
    const float hw = s.st.halfWidthAt(kGarlandZ) * 1.04f;
    // Lowered on from above the frame (and back up).
    const float lift = (1.0f - ease(shown_)) * 0.7f;
    for (int k = 0; k <= kGarlandSwags; ++k) {
        const float x = -hw + 2.0f * hw * float(k) / float(kGarlandSwags);
        // (The end posts a little lower: the swags frame the top of the picture.)
        const float edge = std::fabs(float(k) / float(kGarlandSwags) * 2.0f - 1.0f);
        anchor_[std::size_t(k)] = V3{x, s.topAtGarland - 0.03f - 0.12f * edge * edge + lift, kGarlandZ};
    }
    sag_ = 0.2f * (2.0f * hw / float(kGarlandSwags));
    // Each swag swings about the line between its posts: a damped pendulum, kicked on drops and a little each bar.
    const bool drop = m.drop > 0.9 && lastDrop_ < 0.5;
    lastDrop_ = m.drop;
    if (drop && shown_ > 0.5f) {
        burst_ = 1.0f;
        patternBar_ = -1;
        for (int k = 0; k < kGarlandSwags; ++k) swingV_[std::size_t(k)] += (k % 2 == 0 ? 1.0f : -1.0f) * 1.6f;
    }
    burst_ = std::max(0.0f, burst_ - float(dt * m.bps) / 2.0f);
    const float w = 3.2f;  // rad/s
    for (int k = 0; k < kGarlandSwags; ++k) {
        float& th = swing_[std::size_t(k)];
        float& v = swingV_[std::size_t(k)];
        v += (-w * w * th - 1.1f * v) * float(dt);
        th += v * float(dt);
        // A gentle draft keeps them moving a little.
        th += 0.02f * std::sin(float(time_) * 0.9f + float(k) * 1.9f) * float(dt);
    }
    const std::int64_t bar4 = std::int64_t(std::floor(m.beat / 16.0));
    if (bar4 != patternBar_) {
        patternBar_ = bar4;
        int next;
        do {
            picks_ = picks_ * 1664525u + 1013904223u;
            next = int((picks_ >> 16) % std::uint32_t(kChasePatterns));
        } while (next == pattern_);
        pattern_ = next;
    }
    const int n = count();
    for (int i = 0; i < n; ++i) {
        const int k = i / kGarlandPerSwag, j = i % kGarlandPerSwag;
        const float u = (float(j) + 0.5f) / float(kGarlandPerSwag);
        const V3 a = anchor_[std::size_t(k)], b = anchor_[std::size_t(k + 1)];
        const float th = swing_[std::size_t(k)];
        const V3 down{0.0f, -std::cos(th), std::sin(th)};
        at_[std::size_t(i)] = dance::lerp(a, b, u) + down * (sag_ * 4.0f * u * (1.0f - u));
        down_[std::size_t(i)] = V3{0.0f, -std::cos(th * 1.3f), std::sin(th * 1.3f)};
        level_[std::size_t(i)] = chase(pattern_, i, n, m.beat, build_, burst_, 0x6a1du);
    }
}

void Garland::parts(std::vector<BodyPart>& out) const {
    if (shown_ <= 0.0f) return;
    const Rgb wire{0.04f, 0.12f, 0.06f};
    for (int k = 0; k < kGarlandSwags; ++k) {
        // The wire: from post to post through every bulb.
        V3 prev = anchor_[std::size_t(k)];
        for (int j = 0; j <= kGarlandPerSwag; ++j) {
            const V3 next = j < kGarlandPerSwag ? at_[std::size_t(k * kGarlandPerSwag + j)] : anchor_[std::size_t(k + 1)];
            out.push_back(seg(prev, next, 0.008f, 0.008f, wire, kMatte, false));
            prev = next;
        }
    }
    for (int i = 0; i < count(); ++i) {
        const V3 p = at_[std::size_t(i)], d = down_[std::size_t(i)];
        constexpr float k = 1.9f;  // (big old-fashioned bulbs: they read at stream size)
        out.push_back(seg(p, p + d * (0.016f * k), 0.0105f * k, 0.0105f * k, wire, kMatte, false));
        const float l = level_[std::size_t(i)];
        const Rgb c = bulbColor(bulbs_, i);
        const Rgb lit = mixRgb(scaled(c, 0.25f + 0.85f * std::min(l, 1.0f)), {1.0f, 1.0f, 0.95f}, std::clamp(l - 1.0f, 0.0f, 0.7f));
        // A big old-fashioned bulb: round at the socket, pointed at the tip.
        out.push_back(seg(p + d * (0.026f * k), p + d * (0.05f * k), 0.016f * k, 0.008f * k, lit, kLit, false));
    }
}

void Garland::streaks(std::vector<stagefx::Streak>& out) const {
    if (shown_ <= 0.0f) return;
    for (int i = 0; i < count(); ++i) {
        const float l = level_[std::size_t(i)];
        if (l < 0.2f) continue;
        stagefx::Streak d;
        d.kind = stagefx::Streak::Dot;
        d.a = d.b = at_[std::size_t(i)] + down_[std::size_t(i)] * 0.068f;
        d.widthA = d.widthB = 0.12f * (0.8f + 0.25f * std::min(l, 2.0f));
        d.color = bulbColor(bulbs_, i);
        d.bright = 0.5f * std::min(l, 2.0f) * std::min(1.0f, shown_ * 2.0f);
        out.push_back(d);
    }
}

// ---- presents

Gifts::Gifts(std::uint64_t seed) : rng_(seed) {}

float Gifts::rand01() {
    rng_ = mix64(rng_ + 0x9e3779b97f4a7c15ull);
    return float(rng_ >> 40) / float(1u << 24);
}

void Gifts::clear() {
    want_ = false;
    for (Box& b : boxes_)
        if (b.gone < 0) b.gone = 0;
}

void Gifts::wrap(const Stage& s, V3 tree, V3 snowman) {
    (void)s;
    boxes_.clear();
    wrapTree_ = tree;
    wrapSnowman_ = snowman;
    // Three under the tree (in front of it, on the skirt), three by the snowman.
    const float ts = kTreeScale, ss = kSnowmanScale;
    const V3 spots[kGifts] = {tree + V3{-0.26f, 0, 0.2f} * ts,     tree + V3{0.02f, 0, 0.3f} * ts,
                              tree + V3{0.25f, 0, 0.16f} * ts,     snowman + V3{0.3f, 0, 0.1f} * ss,
                              snowman + V3{0.15f, 0, 0.3f} * ss,   snowman + V3{-0.2f, 0, 0.26f} * ss};
    static const Rgb kPaper[] = {{0.80f, 0.06f, 0.09f}, {0.06f, 0.46f, 0.20f}, {0.12f, 0.24f, 0.75f},
                                 {0.95f, 0.93f, 0.90f}, {0.50f, 0.14f, 0.62f}, {0.95f, 0.70f, 0.16f}};
    static const Rgb kRibbon[] = {{1.0f, 0.78f, 0.25f}, {0.88f, 0.08f, 0.10f}, {0.88f, 0.90f, 0.95f},
                                  {0.85f, 0.06f, 0.10f}, {1.0f, 0.78f, 0.25f}, {0.10f, 0.50f, 0.22f}};
    for (int k = 0; k < kGifts; ++k) {
        Box b;
        b.at = spots[k];
        const V3 from = k < 3 ? tree : snowman;
        b.away = dance::normalize(V3{b.at.x - from.x, 0.0f, std::max(0.0f, b.at.z - from.z) + 0.15f}, {0, 0, 1});
        b.w = (0.12f + 0.08f * rand01()) * kGiftScale;
        b.h = (0.08f + 0.08f * rand01()) * kGiftScale;
        b.d = (0.11f + 0.07f * rand01()) * kGiftScale;
        if (k == 1 || k == 4) b.h += 0.04f * kGiftScale;  // a tall one in each pile
        b.yaw = (rand01() - 0.5f) * 0.9f;
        const int look = int((looks_ + std::uint32_t(k) * 7u) % 6u);
        b.paper = kPaper[look];
        b.ribbon = kRibbon[look];
        const float pr = rand01();
        b.pattern = pr < 0.35f ? 0 : pr < 0.7f ? 2 : 1;  // plain, dots, stripes
        b.ink = look == 3 ? Rgb{0.85f, 0.1f, 0.12f} : look == 5 ? Rgb{0.95f, 0.95f, 0.92f} : Rgb{1.0f, 0.95f, 0.85f};
        b.born = -0.12f * float(k);  // (popping in one after another)
        b.lid = b.at + V3{0, b.h, 0};
        boxes_.push_back(b);
    }
    looks_ += 1;
    openedBeat_ = -1;
}

void Gifts::burstFrom(const Box& b) {
    static const Rgb kConfetti[] = {{1.0f, 0.15f, 0.2f}, {1.0f, 0.8f, 0.2f}, {0.2f, 0.85f, 0.35f},
                                    {0.25f, 0.55f, 1.0f}, {1.0f, 1.0f, 1.0f}, {0.95f, 0.35f, 0.85f}};
    const V3 top = b.at + V3{0, b.h, 0};
    for (int k = 0; k < kGiftConfetti; ++k) {
        Bit c;
        const float az = rand01() * 2.0f * kPi;
        const float up = 0.55f + 0.45f * rand01();
        const float across = std::sqrt(std::max(0.0f, 1.0f - up * up));
        const float speed = 1.3f + 1.4f * rand01();
        c.p = top + V3{(rand01() - 0.5f) * b.w * 0.6f, 0.0f, (rand01() - 0.5f) * b.d * 0.6f};
        c.v = V3{std::cos(az) * across, up, std::sin(az) * across} * speed;
        c.axis = dance::normalize(V3{rand01() - 0.5f, rand01() - 0.5f, rand01() - 0.5f}, {1, 0, 0});
        c.spin = 6.0f + 8.0f * rand01();
        c.angle = rand01() * 6.28f;
        const float w = rand01();
        c.c = w < 0.3f ? b.ribbon : kConfetti[int(rand01() * 6.0f) % 6];
        c.shiny = rand01() < 0.3f;
        c.w = 0.022f + 0.014f * rand01();
        c.h = 0.011f + 0.006f * rand01();
        c.life = 1e9f;
        confetti_.push_back(c);
    }
    for (int k = 0; k < 40; ++k) {  // sparkles
        Bit c;
        c.spark = true;
        const float az = rand01() * 2.0f * kPi, up = 0.4f + 0.6f * rand01();
        const float across = std::sqrt(std::max(0.0f, 1.0f - up * up));
        c.p = top;
        c.v = V3{std::cos(az) * across, up, std::sin(az) * across} * (1.0f + 1.6f * rand01());
        c.c = rand01() < 0.6f ? Rgb{1.0f, 0.86f, 0.5f} : Rgb{1.0f, 1.0f, 1.0f};
        c.life = 0.5f + 0.6f * rand01();
        confetti_.push_back(c);
    }
}

void Gifts::step(double dt, const Music& m, const Stage& s, V3 tree, V3 snowman) {
    const float fdt = float(dt);
    beat_ = m.beat;
    // The tree or the snowman moved (out of the toons' way): the presents go with them, wrapped anew there.
    if (!boxes_.empty() && (dance::length(tree - wrapTree_) > 0.3f || dance::length(snowman - wrapSnowman_) > 0.3f))
        boxes_.clear();
    if (want_ && boxes_.empty()) wrap(s, tree, snowman);
    // Opened by a drop, or by hand on the next beat.
    const bool drop = m.drop > 0.9 && lastDrop_ < 0.5;
    lastDrop_ = m.drop;
    if (openAsked_) {
        openAsked_ = false;
        openBeatAt_ = std::floor(m.beat) + 1.0;
        openNext_ = true;
    }
    const bool openNow = drop || (openNext_ && m.beat >= openBeatAt_);
    if (openNow) openNext_ = false;
    if (openNow && wrapped() > 0) {
        for (std::size_t k = 0; k < boxes_.size(); ++k) {
            Box& b = boxes_[k];
            if (b.open || b.gone >= 0 || b.born < 0.4f) continue;
            b.open = true;
            b.openAge = -0.05f * float(k);  // (a quick ripple)
        }
        openedBeat_ = m.beat;
    }
    // New ones 16 bars later (the empty ones and the paper shrink away first).
    if (want_ && openedBeat_ >= 0 && m.beat - openedBeat_ >= kGiftRewrapBeats) {
        for (Box& b : boxes_)
            if (b.gone < 0) b.gone = 0;
        for (Bit& c : confetti_)
            if (!c.spark) c.life = std::min(c.life, c.age + 0.8f);
        openedBeat_ = -1;
    }
    flash_ = std::max(0.0f, flash_ - fdt / 0.5f);
    for (Box& b : boxes_) {
        b.born += fdt;
        if (b.gone >= 0) b.gone += fdt;
        if (!b.open) continue;
        const float before = b.openAge;
        b.openAge += fdt;
        if (before < 0.0f && b.openAge >= 0.0f) {
            // Pop: the lid flies off, spinning, and out comes the surprise.
            b.lid = b.at + V3{0, b.h, 0};
            const float out = 0.35f + 0.25f * rand01();
            b.lidV = V3{b.away.x * out, 1.6f + 0.5f * rand01(), b.away.z * out};
            b.lidSpinV = (rand01() < 0.5f ? -1.0f : 1.0f) * (5.0f + 5.0f * rand01());
            burstFrom(b);
            flash_ = 1.0f;
            flashAt_ = b.at + V3{0, b.h + 0.1f, 0};
        }
        if (b.openAge >= 0.0f && !b.lidDown) {
            b.lidV.y -= 4.0f * fdt;
            b.lid = b.lid + b.lidV * fdt;
            b.lidSpin += b.lidSpinV * fdt;
            b.lidTilt += b.lidSpinV * 0.35f * fdt;
            if (b.lid.y <= 0.02f && b.lidV.y < 0.0f) {
                b.lid.y = 0.02f;
                if (b.lidV.y < -0.8f) {
                    b.lidV = V3{b.lidV.x * 0.5f, -b.lidV.y * 0.3f, b.lidV.z * 0.5f};
                    b.lidSpinV *= 0.5f;
                } else {
                    b.lidDown = true;
                    // It lands the right way up or upside down.
                    b.lidTilt = std::fmod(std::fabs(b.lidTilt), 2.0f * kPi) < kPi ? 0.0f : kPi;
                }
            }
        }
    }
    boxes_.erase(std::remove_if(boxes_.begin(), boxes_.end(), [](const Box& b) { return b.gone > 0.5f; }), boxes_.end());
    if (!want_ && boxes_.empty()) openedBeat_ = -1;
    // The confetti: up, tumbling, fluttering down, lying on the floor until the next wrap.
    for (Bit& c : confetti_) {
        c.age += fdt;
        if (c.spark) {
            c.v = c.v * std::exp(-1.8f * fdt);
            c.v.y -= 2.6f * fdt;
            c.p = c.p + c.v * fdt;
            continue;
        }
        if (c.down) continue;
        c.angle += c.spin * fdt;
        // Paper: heavy drag (terminal about .35 a second), a flutter sideways.
        c.v = c.v * std::exp(-2.6f * fdt);
        c.v.y -= 3.2f * fdt;
        c.v.y = std::max(c.v.y, -0.38f);
        const float fl = std::sin(c.angle * 0.7f) * 0.25f;
        c.p = c.p + (c.v + V3{fl, 0, fl * 0.6f}) * fdt;
        if (c.p.y <= 0.004f) {
            c.p.y = 0.004f;
            c.down = true;
            c.axis = {0, 1, 0};  // flat on the floor
        }
    }
    confetti_.erase(std::remove_if(confetti_.begin(), confetti_.end(),
                                   [](const Bit& c) { return c.age >= c.life || (c.spark && c.p.y < 0.0f); }),
                    confetti_.end());
    if (!want_)
        for (Bit& c : confetti_)
            if (!c.spark) c.life = std::min(c.life, c.age + 1.0f);
}

int Gifts::wrapped() const {
    return int(std::count_if(boxes_.begin(), boxes_.end(), [](const Box& b) { return !b.open && b.gone < 0; }));
}
int Gifts::opened() const {
    return int(std::count_if(boxes_.begin(), boxes_.end(), [](const Box& b) { return b.open && b.openAge >= 0.0f; }));
}

void Gifts::parts(std::vector<BodyPart>& out) const {
    for (const Box& b : boxes_) {
        float s = popIn(std::clamp(b.born / 0.45f, 0.0f, 1.0f));
        if (b.gone >= 0) s *= 1.0f - ease(b.gone / 0.5f);
        if (s <= 0.01f) continue;
        const Frame turn = yawFrame(b.yaw);
        const float w = b.w * s, h = b.h * s, d = b.d * s;
        const V3 c = b.at + V3{0, 0.5f * h, 0};
        const float rw = 0.022f * kGiftScale * s;  // ribbon width
        const bool off = b.open && b.openAge >= 0.0f;
        BodyPart body = box(c, w, h, d, b.paper, kMatte, turn);
        body.pattern[0] = body.pattern[1] = b.pattern;
        body.ink = b.ink;
        body.period = 0.04f;
        if (off) body.clip = {0, 1, 0, 0.43f * h};  // the top open (local y: -h/2 .. h/2)
        out.push_back(body);
        // The ribbon round it both ways (on the sides; the lid has its own).
        BodyPart r1 = box(c, w + 0.006f * s, h + 0.002f * s, rw, b.ribbon, kShiny, turn);
        BodyPart r2 = box(c, rw, h + 0.002f * s, d + 0.006f * s, b.ribbon, kShiny, turn);
        if (off) r1.clip = r2.clip = body.clip;
        out.push_back(r1);
        out.push_back(r2);
        if (off) {
            // Tissue paper puffed up in the opening.
            const Rgb tissue{0.97f, 0.93f, 0.95f};
            out.push_back(box(c + V3{0, -0.06f * h, 0}, w * 0.9f, h * 0.9f, d * 0.9f, tissue, kMatte, turn));
            for (int k = 0; k < 4; ++k) {
                const float a = float(k) * 1.57f + b.yaw;
                const V3 p = b.at + V3{std::sin(a) * w * 0.22f, h * 0.86f, std::cos(a) * d * 0.22f};
                out.push_back(ball(p, 0.03f * s, tissue, kMatte));
            }
        }
        // The lid (with its ribbon and bow): on the box, or flying off and lying where it landed.
        Frame lf;
        V3 lc;
        const float lidH = 0.032f * kGiftScale * s;
        if (off) {
            lf = yawFrame(b.yaw + b.lidSpin).rotatedX(b.lidTilt);
            lc = b.lidDown ? V3{b.lid.x, 0.5f * lidH, b.lid.z} : b.lid;
        } else {
            lf = turn;
            lc = b.at + V3{0, h - 0.5f * lidH + 0.008f * s, 0};
        }
        out.push_back(box(lc, w + 0.014f * s, lidH, d + 0.014f * s, b.paper, kMatte, lf));
        out.push_back(box(lc, w + 0.018f * s, lidH + 0.003f * s, rw, b.ribbon, kShiny, lf));
        out.push_back(box(lc, rw, lidH + 0.003f * s, d + 0.018f * s, b.ribbon, kShiny, lf));
        // The bow: two loops and a knot on top.
        const V3 top = lc + lf.y * (0.5f * lidH);
        for (int k = 0; k < 2; ++k) {
            const float sx = k == 0 ? 1.0f : -1.0f;
            BodyPart loop = ball(top + lf.x * (sx * 0.028f * s) + lf.y * (0.018f * s), 0.022f * s, b.ribbon, kShiny);
            loop.frame = Frame{top + lf.x * (sx * 0.028f * s) + lf.y * (0.018f * s), lf.x, lf.y, lf.z}.rotatedZ(sx * -0.5f);
            loop.scaleX = 1.5f;
            loop.scaleZ = 0.55f;
            out.push_back(loop);
        }
        out.push_back(ball(top + lf.y * (0.012f * s), 0.013f * s, b.ribbon, kShiny));
    }
    for (const Bit& c : confetti_) {
        if (c.spark) continue;
        float k = 1.0f;
        if (c.life < 1e8f) k = std::clamp((c.life - c.age) / 0.8f, 0.0f, 1.0f);
        if (k <= 0.01f) continue;
        BodyPart p;
        const V3 ax = c.down ? V3{0, 1, 0} : c.axis;
        Frame f = dance::frameAlong(c.p, ax, {1, 0, 0});
        f = f.rotatedY(c.angle);
        // (A flat strip: along local x, thin in z... the axis is the strip's face normal.)
        p.frame = Frame{c.p, f.z, f.x, f.y};  // (right-handed: local y along the strip, z its face)
        p.frame.o = c.p - p.frame.y * (0.5f * c.w * k);
        p.len = c.w * k;
        p.r0 = p.r1 = 0.5f * c.h * k;
        p.scaleZ = 0.15f;
        p.color0 = p.color1 = c.c;
        p.fabric[0] = p.fabric[1] = c.shiny ? kShiny : kMatte;
        p.outline = false;
        out.push_back(p);
    }
}

void Gifts::streaks(std::vector<stagefx::Streak>& out) const {
    for (const Bit& c : confetti_) {
        if (!c.spark) continue;
        stagefx::Streak k;
        k.kind = stagefx::Streak::Spark;
        k.a = c.p;
        k.b = c.p - c.v * 0.035f;
        k.widthA = k.widthB = 0.007f;
        k.color = c.c;
        k.bright = 1.8f * (1.0f - c.age / c.life);
        out.push_back(k);
    }
    if (flash_ > 0.0f) {
        stagefx::Streak d;
        d.kind = stagefx::Streak::Dot;
        d.a = d.b = flashAt_;
        d.widthA = d.widthB = 0.25f;
        d.color = {1.0f, 0.9f, 0.6f};
        d.bright = 0.9f * flash_;
        out.push_back(d);
    }
}

void Gifts::lights(std::vector<stagefx::SparkLight>& out) const {
    if (flash_ <= 0.0f || out.size() >= 16) return;
    stagefx::SparkLight L;
    L.p = flashAt_;
    L.level = 1.1f * flash_;
    L.color = {1.0f, 0.85f, 0.55f};
    L.falloff = 6.0f;
    out.push_back(L);
}

void Gifts::shadows(std::vector<std::array<float, 4>>& out) const {
    for (const Box& b : boxes_) {
        float s = popIn(std::clamp(b.born / 0.45f, 0.0f, 1.0f));
        if (b.gone >= 0) s *= 1.0f - ease(b.gone / 0.5f);
        if (s > 0.01f) out.push_back({b.at.x, b.at.z, 0.6f * std::max(b.w, b.d) * s, 0.6f});
    }
}

void Gifts::keeps(std::vector<Keep>& out) const {
    for (const Box& b : boxes_) out.push_back({b.at.x, b.at.z, 0.16f});
}

// ---- the snowman

namespace {
const Rgb kSnowWhite{0.94f, 0.96f, 1.0f};
const Rgb kCoal{0.05f, 0.05f, 0.06f};
const Rgb kStick{0.33f, 0.20f, 0.10f};
constexpr float kBottomR = 0.15f, kMiddleR = 0.112f, kHeadR = 0.088f;
constexpr float kBottomY = 0.138f, kMiddleY = 0.338f, kHeadY = 0.5f;
}  // namespace

Snowman::Snowman(std::uint64_t) {}

void Snowman::step(double dt, const Music& m, const Stage& s) {
    const float fdt = float(dt);
    const V3 to = std::isfinite(s.snowmanX) ? V3{s.snowmanX, 0.0f, s.snowmanZ}
                                            : V3{kSnowmanSide * s.st.halfWidthAt(kSnowmanZ), 0.0f, kSnowmanZ};
    const bool away = shown_ > 0.01f && dance::length(to - base_) > 0.05f;
    shown_ = approach(shown_, want_ && !away ? 1.0f : 0.0f, fdt / (away ? 0.35f : want_ ? 1.0f : 0.7f));
    if (!away || shown_ <= 0.01f) base_ = to;
    beat_ = m.beat;
    build_ = approach(build_, float(m.build), fdt * 0.8f);
    if (m.drop > 0.9 && lastDrop_ < 0.5 && shown_ > 0.5f) {
        jumpBeat_ = m.beat;
        hatFlying_ = true;
        hatV_ = 1.5f;
    }
    lastDrop_ = m.drop;
    const double ph = m.beat - std::floor(m.beat);
    // A little bop every beat: up between the beats, squashed as he lands on it.
    const float bop = float(std::sin(kPi * ph));
    hop_ = 0.012f * bop;
    squash_ = 0.07f * float(std::exp(-ph * 7.0));
    // Swaying side to side over two beats (more as a build rises), nodding on the beat.
    lean_ = (0.09f + 0.1f * build_) * float(std::sin(m.beat * kPi * 0.5));
    nod_ = 0.12f * float(std::exp(-ph * 5.0)) - 0.03f;
    // Arms waving in turn; in a build both shake up high.
    const float wave = float(std::sin(m.beat * kPi));
    arm_[0] = 0.35f + 0.55f * std::max(0.0f, wave);
    arm_[1] = 0.35f + 0.55f * std::max(0.0f, -wave);
    if (build_ > 0.05f) {
        const float shake = 0.15f * float(std::sin(m.beat * kPi * 4.0));
        for (float& a : arm_) a += (1.1f + shake - a) * ease((build_ - 0.05f) / 0.3f);
    }
    // The drop: a jump (a beat), both arms up, the hat flying off and landing back on.
    const double jb = m.beat - jumpBeat_;
    if (jb >= 0.0 && jb < 1.0) {
        const float t = float(jb);
        hop_ = 0.13f * 4.0f * t * (1.0f - t);
        squash_ = t < 0.1f ? 0.12f * (1.0f - t / 0.1f) : 0.0f;
        arm_[0] = arm_[1] = 1.3f;
    } else if (jb >= 1.0 && jb < 1.4) {
        squash_ = 0.12f * float(1.0 - (jb - 1.0) / 0.4);
    }
    if (hatFlying_) {
        hatV_ -= 4.5f * fdt;
        hatY_ += hatV_ * fdt;
        hatSpin_ += 9.0f * fdt;
        if (hatY_ <= 0.0f && hatV_ < 0.0f) {
            hatY_ = 0.0f;
            hatFlying_ = false;
            hatSpin_ = 0.0f;
        }
    }
}

void Snowman::parts(std::vector<BodyPart>& out) const {
    const float s = popIn(shown_) * kSnowmanScale;
    if (s <= 0.01f) return;
    // His frame: on the floor, hopping, leaning from the base.
    Frame f;
    f.o = base_ + V3{0, hop_ * s, 0};
    f = f.rotatedZ(lean_);
    auto at = [&](const Frame& fr, V3 p) { return fr.point(p * s); };
    const float sq = squash_;
    // Snow: three balls (the bottom one squashed as he lands).
    BodyPart bottom = ball(at(f, {0, kBottomY * (1.0f - sq), 0}), kBottomR * (1.0f - sq) * s, kSnowWhite, kSnow);
    bottom.frame.x = f.x;
    bottom.frame.y = f.y;
    bottom.frame.z = f.z;
    bottom.scaleX = bottom.scaleZ = (1.0f + sq * 1.4f) / 1.0f;
    out.push_back(bottom);
    const float drop = (kBottomR * 2.0f) * sq;
    const Frame mid = f.translated(V3{0, (kMiddleY - drop) * s, 0});
    out.push_back(ball(mid.o, kMiddleR * s, kSnowWhite, kSnow));
    const Frame head = mid.translated(V3{0, (kHeadY - kMiddleY) * s, 0}).rotatedX(nod_).rotatedZ(-lean_ * 0.6f);
    out.push_back(ball(head.o, kHeadR * s, kSnowWhite, kSnow));
    // Coal buttons down his middle.
    for (int k = 0; k < 3; ++k) {
        const float y = 0.055f - 0.05f * float(k);
        const float z = std::sqrt(std::max(0.0f, kMiddleR * kMiddleR - y * y)) * 0.97f;
        out.push_back(ball(at(mid, {0, y, z}), 0.012f * s, kCoal, kMatte, false));
    }
    // The face: coal eyes, a coal smile, a carrot nose.
    for (int k = 0; k < 2; ++k) {
        const float x = (k == 0 ? -1.0f : 1.0f) * 0.03f;
        const V3 e{x, 0.022f, std::sqrt(kHeadR * kHeadR - x * x - 0.022f * 0.022f) * 0.98f};
        out.push_back(ball(at(head, e), 0.0125f * s, kCoal, kMatte, false));
    }
    for (int k = 0; k < 5; ++k) {
        const float a = -0.62f + 0.31f * float(k);
        const float x = 0.048f * std::sin(a), y = -0.036f + 0.03f * a * a;
        const V3 p{x, y, std::sqrt(std::max(0.0f, kHeadR * kHeadR - x * x - y * y)) * 0.98f};
        out.push_back(ball(at(head, p), 0.008f * s, kCoal, kMatte, false));
    }
    out.push_back(seg(at(head, {0, 0.0f, 0.07f}), at(head, {0.005f, -0.008f, 0.155f}), 0.016f * s, 0.003f * s,
                      {1.0f, 0.48f, 0.08f}, kMatte));
    // A scarf: a red knitted ring under his head, an end hanging down his front.
    {
        const Rgb red{0.78f, 0.06f, 0.1f};
        BodyPart ring = ball(mid.point(V3{0, 0.088f, 0} * s), 0.085f * s, red, kMatte);
        ring.frame = Frame{mid.point(V3{0, 0.09f, 0} * s), mid.x, mid.z * -1.0f, mid.y};  // (local z: up)
        ring.scaleZ = 0.32f;
        ring.pattern[0] = ring.pattern[1] = 1;
        ring.ink = {0.96f, 0.96f, 0.96f};
        ring.period = 0.025f;
        out.push_back(ring);
        BodyPart end = seg(at(mid, {0.05f, 0.085f, 0.07f}), at(mid, {0.07f + 0.02f * lean_, -0.03f, 0.1f}), 0.021f * s,
                           0.019f * s, red, kMatte);
        end.scaleX = 0.45f;
        end.pattern[0] = end.pattern[1] = 1;
        end.ink = {0.96f, 0.96f, 0.96f};
        end.period = 0.025f;
        out.push_back(end);
    }
    // Stick arms with twig fingers, waving.
    for (int k = 0; k < 2; ++k) {
        const float sx = k == 0 ? -1.0f : 1.0f;
        const float a = arm_[std::size_t(k)];
        const V3 sh{sx * kMiddleR * 0.85f, 0.03f, 0.0f};
        const V3 dir{sx * std::cos(a), std::sin(a), 0.12f};
        const V3 tip = sh + dir * 0.2f;
        out.push_back(seg(at(mid, sh), at(mid, tip), 0.009f * s, 0.006f * s, kStick, kMatte));
        for (int g = 0; g < 2; ++g) {
            const float ga = a + (g == 0 ? 0.55f : -0.5f);
            const V3 gd{sx * std::cos(ga), std::sin(ga), 0.1f};
            const V3 from = sh + dir * (g == 0 ? 0.13f : 0.2f);
            out.push_back(seg(at(mid, from), at(mid, from + gd * 0.05f), 0.005f * s, 0.003f * s, kStick, kMatte));
        }
    }
    // A black top hat with a red band (flying off on the drop).
    {
        Frame hat = head.translated(V3{0, (kHeadR * 0.82f) * s, 0});
        if (hatY_ > 0.0f) {
            hat.o = hat.o + V3{0, hatY_ * s, 0};
            hat = hat.rotatedX(0.4f * std::sin(hatSpin_)).rotatedY(hatSpin_);
        }
        BodyPart brim = ball(hat.o, 0.105f * s, {0.06f, 0.06f, 0.07f}, kMatte);
        brim.frame = Frame{hat.o, hat.x, hat.z * -1.0f, hat.y};
        brim.scaleZ = 0.1f;
        out.push_back(brim);
        BodyPart crown = seg(hat.o, hat.point(V3{0, 0.1f, 0} * s), 0.06f * s, 0.064f * s, {0.06f, 0.06f, 0.07f}, kMatte);
        crown.color0 = {0.75f, 0.06f, 0.1f};
        crown.split = 0.025f * s;
        crown.clip = {0, 1, 0, 0.1f * s};  // (flat on top: a lid over it)
        out.push_back(crown);
        BodyPart lid = ball(hat.point(V3{0, 0.1f, 0} * s), 0.064f * s, {0.06f, 0.06f, 0.07f}, kMatte);
        lid.frame = Frame{lid.frame.o, hat.x, hat.z * -1.0f, hat.y};
        lid.scaleZ = 0.06f;
        out.push_back(lid);
    }
}

void Snowman::shadows(std::vector<std::array<float, 4>>& out) const {
    if (shown_ > 0.01f) out.push_back({base_.x, base_.z, 0.22f * kSnowmanScale * popIn(shown_), 0.6f});
}

Keep Snowman::keep() const { return {base_.x, base_.z, shown_ > 0.01f || want_ ? 0.2f * kSnowmanScale : 0.0f}; }

}  // namespace reforce::engine::winter
