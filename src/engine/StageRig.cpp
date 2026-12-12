// The lighting rig (Peter 2026-12-11, a prototype): engine/StageRig.hpp.
#include "engine/StageRig.hpp"

#include <algorithm>
#include <cmath>

namespace reforce::engine::stagefx {

using dance::BodyPart;
using dance::Rgb;
using dance::V3;

namespace {

constexpr double kPi = 3.14159265358979;
constexpr float kPif = 3.14159265f;

float smoother(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}
float easeOut(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}
bool crossed(double a, double b, double every) { return std::floor(b / every) > std::floor(a / every); }
double frac(double x) { return x - std::floor(x); }

// The beams' white: a cool, slightly blue white (a discharge lamp), and the looks' colors.
constexpr Rgb kWhite{0.9f, 0.95f, 1.0f};
constexpr std::array<Rgb, 5> kLookColors = {{
    {0.12f, 0.3f, 1.0f},   // deep blue
    {1.0f, 0.12f, 0.7f},   // magenta
    {1.0f, 0.55f, 0.12f},  // amber
    {0.2f, 0.85f, 1.0f},   // ice cyan
    {1.0f, 0.1f, 0.08f},   // red
}};
constexpr Rgb kHousing{0.05f, 0.05f, 0.055f}, kYoke{0.13f, 0.13f, 0.14f}, kAlu{0.8f, 0.82f, 0.86f},
    kChain{0.2f, 0.2f, 0.22f}, kMotor{0.1f, 0.1f, 0.11f}, kTungsten{1.0f, 0.74f, 0.45f};

// A capsule from a to b (radius r), for the stage pass.
BodyPart rod(V3 a, V3 b, float r, Rgb c, std::uint8_t fabric, bool outline) {
    BodyPart p;
    const V3 d = b - a;
    const float len = dance::length(d);
    p.frame = dance::frameAlong(a, len > 1e-5f ? d * (1.0f / len) : V3{0, 1, 0}, {1, 0, 0});
    p.len = len;
    p.r0 = p.r1 = r;
    p.color0 = p.color1 = c;
    p.fabric[0] = p.fabric[1] = fabric;
    p.outline = outline;
    return p;
}

Rgb scale(Rgb c, float s) { return {c.r * s, c.g * s, c.b * s}; }
Rgb mixc(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

}  // namespace

const char* rigShapeName(RigShape s) { return s == RigShape::Rect ? "rect" : "halo"; }
std::optional<RigShape> parseRigShape(std::string_view s) {
    if (s == "halo" || s == "ring" || s == "circle") return RigShape::Halo;
    if (s == "rect" || s == "rectangle" || s == "box") return RigShape::Rect;
    return std::nullopt;
}

const std::vector<std::string>& rigColorNames() {
    static const std::vector<std::string> names = {"mixed", "white", "lasers"};
    return names;
}
std::string canonicalRigColor(std::string_view name) { return name == "looks" ? "mixed" : std::string(name); }

bool rigColorKnown(std::string_view name) {
    if (name == "looks") return true;
    for (const auto& n : rigColorNames())
        if (n == name) return true;
    return false;
}

bool rigGlint(const std::vector<RigBeam>& beams, V3 p, float r, V3 eye, Streak& out) {
    float cr = 0, cg = 0, cb = 0, total = 0;
    for (const RigBeam& b : beams) {
        if (b.level <= 0.0f) continue;
        const V3 v = p - b.o;
        const float s = dance::dot(v, b.dir);
        if (s <= 0.0f || s > b.reach) continue;
        const float radial = dance::length(v - b.dir * s);
        const float cone = s * std::tan(b.half) + r;
        if (radial >= cone) continue;
        const float core = 1.0f - radial / cone;
        // (As the renderer lights a surface: brighter nearer the lens, where the cone is narrow.)
        const float w = b.level * core * core * 1.4f / (0.5f + s);
        cr += b.color.r * w;
        cg += b.color.g * w;
        cb += b.color.b * w;
        total += w;
    }
    if (total < 0.02f) return false;
    const float k = 1.0f / std::max(cr, std::max(cg, std::max(cb, 1e-4f)));
    out = Streak{};
    out.kind = Streak::Dot;
    out.a = out.b = p + dance::normalize(eye - p, {0, 0, 1}) * r;  // (in front of its body: dots are depth tested)
    out.widthA = out.widthB = r * (0.9f + 1.1f * std::min(total, 1.0f));
    out.color = {cr * k, cg * k, cb * k};
    out.bright = std::min(3.0f, 2.2f * total);
    return true;
}

dance::V3 rigShadowAxis(V3 dir) {
    const V3 ref = std::fabs(dir.z) < 0.9f ? V3{0, 0, 1} : V3{1, 0, 0};
    return dance::normalize(dance::cross(dir, ref), {1, 0, 0});
}

void rigShadow(const RigBeam& b, V3 e1, const BodyPart* parts, std::size_t count, float* bins) {
    const V3 d = dance::normalize(b.dir), e2 = dance::cross(d, e1);
    const float tanh = std::tan(std::clamp(b.half, 0.005f, 1.2f));
    constexpr int R = kRigShadowRes;
    for (std::size_t pi = 0; pi < count; ++pi) {
        const BodyPart& p = parts[pi];
        const float r = std::max(p.r0, p.r1) * std::max(1.0f, std::max(p.scaleX, p.scaleZ));
        if (r < 0.02f) continue;
        const V3 a = p.frame.o, e = p.frame.o + p.frame.y * p.len;
        const int n = std::clamp(int(std::ceil(p.len / std::max(0.6f * r, 0.02f))) + 1, 1, 12);
        for (int i = 0; i < n; ++i) {
            const V3 c = n == 1 ? a : dance::lerp(a, e, float(i) / float(n - 1));
            const V3 v = c - b.o;
            const float s = dance::dot(v, d);
            if (s <= 0.05f) continue;
            const V3 lat = v - d * s;
            const float rad = s * tanh;
            const float u = dance::dot(lat, e1) / rad, w = dance::dot(lat, e2) / rad, rn = r / rad;
            if (std::fabs(u) - rn > 1.0f || std::fabs(w) - rn > 1.0f) continue;
            // The bins whose centers the ball covers.
            auto bin = [&](float x) { return (x * 0.5f + 0.5f) * float(R) - 0.5f; };
            const int x0 = std::max(0, int(std::ceil(bin(u - rn)))), x1 = std::min(R - 1, int(std::floor(bin(u + rn))));
            const int y0 = std::max(0, int(std::ceil(bin(w - rn)))), y1 = std::min(R - 1, int(std::floor(bin(w + rn))));
            for (int y = y0; y <= y1; ++y) {
                const float cy = (float(y) + 0.5f) / float(R) * 2.0f - 1.0f - w;
                for (int x = x0; x <= x1; ++x) {
                    const float cx = (float(x) + 0.5f) / float(R) * 2.0f - 1.0f - u;
                    if (cx * cx + cy * cy > rn * rn) continue;
                    float& m = bins[y * R + x];
                    m = std::min(m, s + r);  // (from its far side: a part never shadows its own lit half)
                }
            }
        }
    }
}

const char* Rig::moveName(Move m) {
    switch (m) {
    case Move::Fan: return "fan";
    case Move::Pillars: return "pillars";
    case Move::Cross: return "cross";
    case Move::Converge: return "converge";
    case Move::Swirl: return "swirl";
    case Move::Wave: return "wave";
    case Move::Flyout: return "flyout";
    case Move::Crown: return "crown";
    }
    return "?";
}
const char* Rig::phaseName(Phase p) {
    switch (p) {
    case Phase::Gone: return "gone";
    case Phase::Lowering: return "lowering";
    case Phase::Show: return "show";
    case Phase::Closing: return "closing";
    case Phase::Raising: return "raising";
    }
    return "?";
}

Rig::Rig(std::uint64_t seed) : rng_(std::uint32_t(seed * 2654435761ull + 0x72696721u)) {
    for (auto& d : dir_) d = {0, -1, 0};
    level_.fill(0.0f);
    heartTarget_.fill(-1);
}

std::uint32_t Rig::next() {
    rng_ = rng_ * 1664525u + 1013904223u;
    return rng_ >> 8;
}

void Rig::setColor(std::string_view rigColor, std::string_view laserColor) {
    if (rigColorKnown(rigColor)) color_ = canonicalRigColor(rigColor);
    if (laserColorKnown(laserColor)) laserColor_ = std::string(laserColor);
}

void Rig::start(bool onDrop) {
    if (phase_ == Phase::Lowering || phase_ == Phase::Show) return;
    if (phase_ == Phase::Closing) {
        // Changed its mind while the beams were closing: the show goes on (a new hit on the next bar line).
        phase_ = Phase::Show;
        showEnd_ = beat_ + kRigShowBeats;
        hitPending_ = true;
        stopping_ = false;
        return;
    }
    phase_ = Phase::Lowering;
    downFrom_ = down_;
    progress_ = 0;
    fast_ = onDrop;
    lowerBeats_ = (onDrop ? kRigFastLowerBeats : kRigLowerBeats) * std::max(0.25, 1.0 - double(down_));
    hitDone_ = false;
    hitPending_ = onDrop;  // (the hit on the next step: it was started on the drop)
    stopping_ = quickUp_ = false;
    move_ = Move::Swirl;
    moveStart_ = beat_;
    look_ = 0;
}

void Rig::more(double beats) {
    if (phase_ == Phase::Gone) return;
    if (phase_ == Phase::Closing || phase_ == Phase::Raising) {
        start();  // (closing: the show goes on with a new hit; going up: down again, the hit when it hangs)
        if (phase_ == Phase::Lowering) return;
    }
    showEnd_ = std::max(showEnd_, beat_ + beats);
    stopping_ = false;
    if (hitDone_) hitPending_ = true;  // a fresh hit on the next bar line (or a drop before it)
}

int Rig::heart(int target) {
    if (!running() || target < 0) return 0;
    // Heads already on this dancer: a new beat for them; the rest from the free heads nearest them, or (at the cap)
    // the ones on a heart longest.
    int on = 0, aimed = 0;
    for (int i = 0; i < kRigHeads; ++i) {
        if (heartTarget_[std::size_t(i)] < 0) continue;
        ++aimed;
        if (heartTarget_[std::size_t(i)] == target) {
            heartBeat_[std::size_t(i)] = beat_;
            ++on;
        }
    }
    const int want = std::max(0, (kRigHeartCap - aimed >= kRigHeartHeads ? kRigHeartHeads : 2) - on);
    const V3 at = target < int(targets_.size()) ? targets_[std::size_t(target)] : world(lay_.mid);
    int took = 0;
    for (int k = 0; k < want; ++k) {
        int best = -1;
        float bestD = 1e9f;
        const bool steal = aimed >= kRigHeartCap;
        for (int i = 0; i < kRigHeads; ++i) {
            const int ht = heartTarget_[std::size_t(i)];
            if (ht == target) continue;
            if (steal ? ht < 0 : ht >= 0) continue;
            const V3 m = headMount(i);
            // (Free: the nearest to the dancer; at the cap: the one on a heart longest.)
            const float d = steal ? float(heartBeat_[std::size_t(i)] - beat_)
                                  : (m.x - at.x) * (m.x - at.x) + (m.z - at.z) * (m.z - at.z);
            if (d < bestD) {
                bestD = d;
                best = i;
            }
        }
        if (best < 0) break;
        if (heartTarget_[std::size_t(best)] < 0) ++aimed;
        heartTarget_[std::size_t(best)] = target;
        heartBeat_[std::size_t(best)] = beat_;
        ++took;
    }
    return on + took;
}

int Rig::heartHeads() const {
    int n = 0;
    for (int t : heartTarget_) n += t >= 0;
    return n;
}

void Rig::stop() {
    if (phase_ == Phase::Lowering && !hitDone_) {
        // Not lit yet: straight back up.
        phase_ = Phase::Raising;
        downFrom_ = down_;
        progress_ = 0;
        return;
    }
    if (running()) stopping_ = true;
}

void Rig::clear() {
    if (phase_ == Phase::Gone) return;
    phase_ = Phase::Raising;
    downFrom_ = down_;
    progress_ = 0;
    quickUp_ = true;
    master_ = 0;
    blind_ = strobe_ = 0;
    hitPending_ = stopping_ = false;
    level_.fill(0.0f);
}

void Rig::setMove(Move m) {
    move_ = m;
    lastMove_ = int(m);
}

void Rig::hit(double beat) {
    ++hits_;
    const bool first = !hitDone_;
    hitDone_ = true;
    hitPending_ = false;
    hitTime_ = time_;
    hitBeat_ = beat;
    // The fan snapping open from straight down (the heads closed and dark for an instant: the dimmers snap on as they
    // open, so the jump to straight down never shows).
    for (auto& d : dir_) d = {0, -1, 0};
    level_.fill(0.0f);
    move_ = Move::Fan;
    lastMove_ = int(Move::Fan);
    moveStart_ = beat;
    moveSeed_ = float(next() % 1000u) / 1000.0f;
    look_ = 0;  // the hit is white
    ++movesStarted_;
    // The show runs kRigShowBeats from the first hit; a drop in it keeps it going kRigDropShowBeats more at least.
    showEnd_ = first ? beat + kRigShowBeats : std::max(showEnd_, beat + kRigDropShowBeats);
}

void Rig::startMove(double beat, bool snap) {
    (void)snap;
    int m;
    do {
        m = int(next() % unsigned(kMoves));
    } while (m == lastMove_);
    lastMove_ = m;
    move_ = Move(m);
    moveStart_ = beat;
    moveSeed_ = float(next() % 1000u) / 1000.0f;
    ++movesStarted_;
    focus_ = targets_.empty() ? 0 : int(next() % unsigned(targets_.size()));
    // A look: white half the time, else one of the colors (mixed); the lasers' color; white.
    if (color_ == "mixed") {
        const unsigned r = next() % 10u;
        look_ = r < 5 ? 0 : 1 + int(next() % unsigned(kLookColors.size()));
    } else {
        look_ = 0;
    }
    // Every other move line (a 4-bar phrase) the blinders pop a little.
    if (int(std::lround((beat - hitBeat_) / kRigMoveBeats)) % 2 == 0) popTime_ = time_;
}

void Rig::layout(const Stage& st) {
    Layout L;
    float rectX = 1.2f, rectZ = 0.95f;
    if (shape_ == RigShape::Halo) {
        // A ring of box truss, most of the floor's width (the frame is about 2.3 either side at its middle). In the app's
        // wide shot that is a radius of 2, which reached through the wall of visuals (z -2) at the back: so its back is
        // kept at kRigHaloBack (clear of the wall, the lasers' projectors and the cold spark fountains there), its
        // middle moved forward for that, and it is no deeper than kRigHaloDepth from its middle (a slightly oval truss,
        // as rigs have; its front where the round one's was, so it looks as it did).
        const float R = std::clamp(st.halfWidthAt(kRigZ) * 0.6f, 0.9f, 2.0f);  // (2.0: the app's wide shot)
        const float Rz = std::min(R, kRigHaloDepth);
        const float zc = kRigHaloBack + Rz - kRigZ;  // (its middle, from the frame's origin)
        const int n = 32;  // (enough to read round; each segment is 9 parts: cost)
        for (int j = 0; j < n; ++j) {
            const float a = 2.0f * kPif * float(j) / float(n) + 0.5f * kPif;  // from the front, going round
            L.path.push_back({R * std::cos(a), 0.0f, zc + Rz * std::sin(a)});
        }
    } else {
        // A rectangle, wider than deep; each side cut into segments about .25 long.
        const float hx = std::clamp(st.halfWidthAt(kRigZ) * 0.65f, 1.0f, 2.2f), hz = rectZ;
        rectX = hx;
        const V3 corners[4] = {{hx, 0, hz}, {hx, 0, -hz}, {-hx, 0, -hz}, {-hx, 0, hz}};
        // From the front middle, round the same way as the halo (towards +x first).
        auto side = [&](V3 a, V3 b) {
            const int k = std::max(2, int(std::lround(dance::length(b - a) / 0.25f)));
            for (int j = 0; j < k; ++j) L.path.push_back(dance::lerp(a, b, float(j) / float(k)));
        };
        side({0, 0, hz}, corners[0]);
        side(corners[0], corners[1]);
        side(corners[1], corners[2]);
        side(corners[2], corners[3]);
        side(corners[3], {0, 0, hz});
    }
    // Places along the loop by length (u 0..1 from the front middle).
    const std::size_t n = L.path.size();
    for (const V3& p : L.path) L.mid = L.mid + p * (1.0f / float(n));
    std::vector<float> acc(n + 1, 0.0f);
    for (std::size_t j = 0; j < n; ++j) acc[j + 1] = acc[j] + dance::length(L.path[(j + 1) % n] - L.path[j]);
    const float total = acc[n];
    auto at = [&](float u, V3& out) {
        const float s = std::fmod(std::fmod(u, 1.0f) + 1.0f, 1.0f) * total;
        std::size_t j = 0;
        while (j + 1 < n && acc[j + 1] < s) ++j;
        const V3 a = L.path[j], b = L.path[(j + 1) % n];
        const float f = (s - acc[j]) / std::max(acc[j + 1] - acc[j], 1e-5f);
        const V3 p = dance::lerp(a, b, f);
        const V3 t = dance::normalize(b - a);
        V3 o{t.z, 0.0f, -t.x};  // outwards (from the loop's middle)
        if (dance::dot(o, p - L.mid) < 0) o = -o;
        out = o;
        return p;
    };
    const float drop = 0.5f * kRigTruss + 0.03f + 0.1f;  // under the truss: its base, the yoke's arms
    for (int i = 0; i < kRigHeads; ++i) {
        const float u = float(i) / float(kRigHeads);
        V3 o;
        const V3 p = at(u, o);
        L.head[std::size_t(i)] = p + V3{0, -drop, 0};
        L.out[std::size_t(i)] = o;
        L.around[std::size_t(i)] = u;
    }
    // Blinders on the front's outer face, two either side of the middle.
    const float bu[kRigBlinders] = {-0.17f, -0.07f, 0.07f, 0.17f};
    for (int k = 0; k < kRigBlinders; ++k) {
        V3 o;
        const float u = shape_ == RigShape::Halo ? bu[k] * 0.75f : bu[k] * 0.55f;
        const V3 p = at(u, o);
        L.blind[std::size_t(k)] = p + o * (0.5f * kRigTruss + 0.05f);
    }
    // The chain hoists: four picks, round the ring or near the rectangle's corners.
    for (int k = 0; k < 4; ++k) {
        V3 o, p;
        if (shape_ == RigShape::Halo) p = at(0.125f + 0.25f * float(k), o);
        else p = {(k == 0 || k == 3 ? 1.0f : -1.0f) * (rectX - 0.3f), 0.0f, (k < 2 ? 1.0f : -1.0f) * (rectZ - 0.0f)};
        L.pick[std::size_t(k)] = p + V3{0, 0.5f * kRigTruss, 0};
    }
    lay_ = std::move(L);
}

V3 Rig::headMount(int i) const { return world(lay_.head[std::size_t(i)]); }

// Where head i's beam should point now (world, unit), how bright (0..~1.4), and how fast it gets there (seconds).
V3 Rig::target(int i, double beat, float& level, float& snap) const {
    const V3 down{0, -1, 0};
    const V3 mount = headMount(i);
    V3 out = frame_.dir(lay_.out[std::size_t(i)]);
    out.y = 0;
    out = dance::normalize(out, {0, 0, 1});
    const V3 side{-out.z, 0.0f, out.x};
    const float around = lay_.around[std::size_t(i)];
    const double ph = beat - moveStart_;
    const double b = frac(beat), bar = frac(beat / 4.0);
    const float punch = float(std::exp(-b * 5.0));
    auto tilt = [&](float th, float phi = 0.0f) {
        return dance::normalize(down * std::cos(th) + (out * std::cos(phi) + side * std::sin(phi)) * std::sin(th));
    };
    snap = 0.08f;
    level = 0.85f + 0.35f * punch;
    if (!hitDone_) {
        // Before the first hit: searching, a slow narrow swirl, low.
        const float a = std::atan2(out.z, out.x) + float(2.0 * kPi * beat / 16.0);
        const float th = 0.22f + 0.08f * std::sin(float(beat * kPi / 4.0) + 1.7f * float(i));
        snap = 0.3f;
        level = 0.5f;
        return dance::normalize(down * std::cos(th) + V3{std::cos(a), 0.0f, std::sin(a)} * std::sin(th));
    }
    switch (move_) {
    case Move::Fan: {
        // Snapping open on the bar, closing through it.
        const float th = 1.05f - 0.8f * smoother(float(bar) * 1.15f);
        snap = bar < 0.05 ? 0.035f : 0.09f;
        return tilt(th);
    }
    case Move::Pillars: {
        // Straight down round the dancers, leaning out a little one bar and in the next; the two halves on alternate
        // beats.
        const int bi = int(std::floor(beat));
        const float th = (int(std::floor(beat / 4.0)) % 2 == 0 ? 0.1f : -0.06f) + 0.03f * std::sin(float(i) * 2.1f);
        const bool lit = (i + bi) % 2 == 0;
        level = lit ? 0.6f + 0.7f * punch : 0.12f;
        snap = 0.12f;
        return tilt(th);
    }
    case Move::Cross: {
        // To the floor on the other side of the middle, scissoring over two beats.
        const float k = 0.3f + 0.7f * (0.5f - 0.5f * std::cos(float(ph * kPi)));
        const V3 c = world(lay_.mid);  // (the loop's middle)
        const V3 rel{mount.x - c.x, 0.0f, mount.z - c.z};
        const V3 t = V3{c.x, 0.0f, c.z} - rel * k + side * (0.25f * std::sin(float(ph * kPi / 2.0) + float(i)));
        snap = 0.1f;
        return dance::normalize(t - mount);
    }
    case Move::Converge: {
        // All on one dancer (their chest), opening a little in the last beat of each bar and snapping shut on the one.
        V3 t = targets_.empty() ? V3{world(lay_.mid).x, 0.5f, world(lay_.mid).z}
                                : targets_[std::size_t(std::clamp(focus_, 0, int(targets_.size()) - 1))];
        const float open = 0.45f * smoother(float((bar - 0.72) / 0.28));
        const float a = 2.0f * kPif * float(i) / float(kRigHeads) + float(ph * 0.5);
        t = t + V3{std::cos(a), 0.0f, std::sin(a)} * open;
        snap = bar < 0.05 ? 0.05f : 0.12f;
        level = 0.9f + 0.4f * punch;
        return dance::normalize(t - mount);
    }
    case Move::Swirl: {
        // Ballyhoo: every beam turning round, tilting in and out, slowly.
        const float dirn = moveSeed_ < 0.5f ? 1.0f : -1.0f;
        const float a = std::atan2(out.z, out.x) + dirn * float(2.0 * kPi * ph / 8.0);
        const float th = 0.5f + 0.2f * std::sin(float(2.0 * kPi * ph / 8.0) + 0.9f * float(i));
        snap = 0.2f;
        level = 1.0f;
        return dance::normalize(down * std::cos(th) + V3{std::cos(a), 0.0f, std::sin(a)} * std::sin(th));
    }
    case Move::Wave: {
        // A tilt rippling round the ring, once a bar; brighter as it leans out.
        const float w = 0.5f + 0.5f * std::sin(float(2.0 * kPi * (ph / 4.0 - around)));
        level = 0.35f + 0.8f * w;
        snap = 0.1f;
        return tilt(0.08f + 0.85f * w);
    }
    case Move::Flyout: {
        // Out over the crowd: aimed at the front, snapping wide and narrow on alternate beats, swaying over 2 bars.
        const bool wide = int(std::floor(beat)) % 2 == 0;
        const float u = (mount.x - frame_.o.x) / 1.4f;
        const float sway = 0.7f * std::sin(float(2.0 * kPi * ph / 8.0) + moveSeed_ * 6.0f);
        const V3 t{u * (wide ? 2.6f : 0.6f) + sway, 0.35f, 3.0f};
        snap = 0.045f;
        level = 0.75f + 0.55f * punch;
        return dance::normalize(t - mount);
    }
    case Move::Crown: {
        // Leaning in under the middle, a chase running round on the sixteenths with a tail.
        const float dirn = moveSeed_ < 0.5f ? 1.0f : -1.0f;
        const float head = float(frac(dirn * beat / 2.5) * kRigHeads);  // (a turn every 2.5 beats)
        float d = std::fmod(head - float(i) + 2.0f * kRigHeads, float(kRigHeads));
        level = 0.2f + 1.1f * std::exp(-d * 0.8f);
        snap = 0.1f;
        return tilt(-0.36f);
    }
    }
    return down;
}

Rgb Rig::color(int i) const {
    if (color_ == "lasers") return laserColor(laserColor_, i % 3, 0.0);
    if (look_ <= 0) return kWhite;
    return kLookColors[std::size_t(look_ - 1) % kLookColors.size()];
}

void Rig::step(double dt, double beat, double beatsPerSecond, double drop, const Stage& st,
               const std::vector<V3>& targets) {
    dt = std::clamp(dt, 0.0, 0.25);
    const double bps = beatsPerSecond > 0 ? beatsPerSecond : 2.0;
    bps_ = bps;
    const bool beatLine = beatSeen_ && crossed(lastBeat_, beat, 1.0);
    const bool barLine = beatSeen_ && crossed(lastBeat_, beat, 4.0);
    lastBeat_ = beat;
    beatSeen_ = true;
    beat_ = beat;
    time_ += dt;
    const bool dropNow = drop > 0.5 && lastDrop_ <= 0.5;
    lastDrop_ = drop;
    targets_ = targets;
    (void)beatLine;
    if (phase_ == Phase::Gone) {
        down_ = 0;
        master_ = 0;
        stepDt_ = 0;
        return;
    }
    // (Laid out again when the shape or the frame's width changes.)
    const float key = st.halfWidthAt(kRigZ) + (shape_ == RigShape::Rect ? 100.0f : 0.0f);
    if (lay_.path.empty() || key != layoutKey_) {
        layout(st);
        layoutKey_ = key;
    }
    upY_ = std::max(st.ceiling, 1.8f) + 1.0f;
    hangY_ = kRigHangY;

    // The sequence.
    switch (phase_) {
    case Phase::Lowering: {
        progress_ = std::min(1.0, progress_ + dt * bps / std::max(lowerBeats_, 0.5));
        if (hitPending_ || (dropNow && !hitDone_)) {
            // A drop while it comes down (or started on one): the hit now, the rest of the way down in a bar.
            hit(beat);
            if (progress_ < 1.0) {
                downFrom_ = down_;
                progress_ = 0;
                lowerBeats_ = kRigLandBeats * std::max(0.25, 1.0 - double(down_));
                fast_ = true;
            }
        }
        const float p = float(progress_);
        down_ = downFrom_ + (1.0f - downFrom_) * (fast_ ? easeOut(p) : smoother(p));
        if (progress_ >= 1.0) {
            down_ = 1;
            landTime_ = time_;
            phase_ = Phase::Show;
            if (!hitDone_) hitPending_ = true;  // the first hit on the next bar line (or a drop before it)
        }
        break;
    }
    case Phase::Show:
        if (dropNow) hit(beat);
        else if (hitPending_ && barLine) hit(beat);
        if (hitDone_ && !hitPending_) {
            if (((!hold_ || timed_) && barLine && beat >= showEnd_ - 1e-6) || (stopping_ && barLine)) {
                phase_ = Phase::Closing;
                closeStart_ = beat;
            } else if (beat - moveStart_ >= kRigMoveBeats - 1e-6) {
                startMove(moveStart_ + kRigMoveBeats * std::floor((beat - moveStart_ + 1e-6) / kRigMoveBeats), false);
            }
        } else if (stopping_ && barLine) {
            phase_ = Phase::Closing;
            closeStart_ = beat;
        }
        break;
    case Phase::Closing:
        if (beat - closeStart_ >= kRigCloseBeats) {
            phase_ = Phase::Raising;
            downFrom_ = down_;
            progress_ = 0;
            stopping_ = false;
        }
        break;
    case Phase::Raising: {
        const double secs = quickUp_ ? 2.5 : kRigRaiseBeats / bps;
        progress_ = std::min(1.0, progress_ + dt / secs);
        down_ = downFrom_ * (1.0f - smoother(float(progress_)));
        if (progress_ >= 1.0) {
            phase_ = Phase::Gone;
            down_ = 0;
            master_ = 0;
            blind_ = strobe_ = 0;
            level_.fill(0.0f);
            quickUp_ = false;
            hitDone_ = false;
            timed_ = false;
            heartTarget_.fill(-1);
            stepDt_ = 0;
            return;
        }
        break;
    }
    case Phase::Gone: break;
    }

    // Where it hangs: raked (the front up), bouncing a little on its chains and swinging as it stops.
    const float y = upY_ + (hangY_ - upY_) * down_;
    const float tl = float(time_ - landTime_);
    float bounce = 0, swingX = 0, swingZ = 0;
    if (tl >= 0.0f && tl < 8.0f) {
        const float k = fast_ ? 1.8f : 1.0f;  // (landing fast: a harder stop)
        bounce = -0.035f * k * std::exp(-tl / 0.45f) * std::sin(2.0f * kPif * tl / 0.8f);
        swingX = 0.03f * k * std::exp(-tl / 1.6f) * std::sin(2.0f * kPif * tl / 2.1f);
        swingZ = 0.018f * k * std::exp(-tl / 1.8f) * std::sin(2.0f * kPif * tl / 2.5f + 1.0f);
    }
    // (A slow sway while it moves.)
    const bool moving = phase_ == Phase::Lowering || phase_ == Phase::Raising;
    swingVel_ += float(dt) * ((moving ? 1.0f : 0.0f) - swingVel_) * 1.5f;
    swingX += 0.012f * swingVel_ * std::sin(float(time_) * 2.0f * kPif / 3.1f);
    swingZ += 0.008f * swingVel_ * std::sin(float(time_) * 2.0f * kPif / 3.7f + 0.6f);
    dance::Frame f;
    f.o = {0.0f, y + bounce, kRigZ};
    const bool fresh = stepDt_ <= 0.0f;
    prevFrame_ = frame_;
    frame_ = f.rotatedX(-kRigRake + swingX).rotatedZ(swingZ);
    if (fresh) prevFrame_ = frame_;  // (just appeared: not moving from wherever it was last time)
    stepDt_ = float(dt);

    // The beams: on (dimmed while searching) once it is well into the frame; full after the first hit; closing.
    float masterTo = 0.0f;
    if (phase_ == Phase::Lowering) masterTo = hitDone_ ? 1.0f : 0.45f * smoother((down_ - 0.55f) / 0.4f);
    else if (phase_ == Phase::Show) masterTo = hitDone_ ? 1.0f : 0.45f;
    else if (phase_ == Phase::Closing) masterTo = 1.0f - smoother(float((beat - closeStart_) / kRigCloseBeats));
    master_ += (masterTo - master_) * float(1.0 - std::exp(-dt / 0.05));
    for (int i = 0; i < kRigHeads; ++i) {
        float lv = 0, snap = 0.1f;
        V3 t = target(i, beat, lv, snap);
        if (phase_ == Phase::Closing) {
            // Closing: all straight down as they go out.
            const float c = smoother(float((beat - closeStart_) / (0.5 * kRigCloseBeats)));
            t = dance::normalize(dance::lerp(t, {0, -1, 0}, c));
        }
        // A guest's heart: this head onto their dancer for a beat (snapping there), then gliding back into the move.
        const int ht = heartTarget_[std::size_t(i)];
        if (ht >= 0 && (ht >= int(targets_.size()) || phase_ == Phase::Closing)) heartTarget_[std::size_t(i)] = -1;
        else if (ht >= 0) {
            const double age = beat - heartBeat_[std::size_t(i)];
            if (age >= kRigHeartBeats + kRigHeartGlideBeats || age < -1.0) {
                heartTarget_[std::size_t(i)] = -1;
            } else {
                const float w = smoother(float(std::max(0.0, age) / 0.12)) *
                                (1.0f - smoother(float((age - kRigHeartBeats) / kRigHeartGlideBeats)));
                const V3 on = dance::normalize(targets_[std::size_t(ht)] - headMount(i), {0, -1, 0});
                t = dance::normalize(dance::lerp(t, on, w), on);
                lv = lv + (std::max(lv, 1.25f) - lv) * w;
                snap = age < kRigHeartBeats ? std::min(snap, 0.06f) : std::max(snap, 0.12f);
            }
        }
        const float a = float(1.0 - std::exp(-dt / std::max(0.01f, snap)));
        dir_[std::size_t(i)] = dance::normalize(dance::lerp(dir_[std::size_t(i)], t, a), {0, -1, 0});
        // The dimmers are quick (on in about 25 ms).
        level_[std::size_t(i)] += (lv - level_[std::size_t(i)]) * float(1.0 - std::exp(-dt / 0.025));
    }
    // The blinders: a hard hit fading like tungsten (an orange tail); a little pop every 4 bars. The strobe (Peter
    // 2026-12-11: "don't worry about photosensitive viewers"): a real strobe through the hit's first two beats, a flash on
    // every sixteenth (8 a second at 120 BPM), then a punch on each of the next two beats.
    const float th = float(time_ - hitTime_), tp = float(time_ - popTime_);
    blind_ = (th >= 0 ? 1.3f * std::exp(-th / 0.22f) + 0.35f * std::exp(-th / 0.9f) : 0.0f) +
             (tp >= 0 && hitDone_ ? 0.3f * std::exp(-tp / 0.18f) : 0.0f);
    const double sb = beat - hitBeat_;
    const bool flash = sb >= 0.0 && sb < kRigStrobeBeats ? frac(sb * 4.0) < 0.3 : sb >= kRigStrobeBeats && sb < 4.0 && frac(sb) < 0.1;
    strobe_ = flash && phase_ == Phase::Show ? 1.0f : 0.0f;
    if (phase_ == Phase::Raising) blind_ = strobe_ = 0;
}

std::vector<V3> Rig::cornerNormals() const {
    const std::size_t n = lay_.path.size();
    std::vector<V3> nrm(n);
    for (std::size_t j = 0; j < n; ++j) {
        const V3 a = lay_.path[(j + n - 1) % n], p = lay_.path[j], b = lay_.path[(j + 1) % n];
        auto outOf = [&](V3 t) {
            V3 o{t.z, 0.0f, -t.x};
            if (dance::dot(o, p - lay_.mid) < 0) o = -o;
            return dance::normalize(o);
        };
        const V3 n0 = outOf(dance::normalize(p - a)), n1 = outOf(dance::normalize(b - p));
        V3 m = dance::normalize(n0 + n1, n1);
        m = m * (1.0f / std::max(0.5f, dance::dot(m, n1)));
        nrm[j] = m;
    }
    return nrm;
}

V3 Rig::corner(const std::vector<V3>& nrm, std::size_t j, float so, float su) const {
    const std::size_t n = lay_.path.size();
    const float hw = 0.5f * kRigTruss;
    return world(lay_.path[j % n] + nrm[j % n] * (so * hw) + V3{0, su * hw, 0});
}

RigBox Rig::segmentBox(std::size_t j) const {
    // The box round the segment's four chords (their radius included) and the LED strip under it, a little longer at
    // each end so the boxes overlap at the joints (a ring's segments meet at an angle: no gap on the outside).
    const std::size_t n = lay_.path.size(), k = (j + 1) % n;
    const V3 a = world(lay_.path[j]), b = world(lay_.path[k]);
    const V3 up = frame_.y;
    V3 u = b - a;
    u = u - up * dance::dot(u, up);
    const float len = dance::length(u);
    u = dance::normalize(u, frame_.x);
    const float hw = 0.5f * kRigTruss + 0.012f;
    RigBox box;
    box.ax[0] = u;
    box.ax[1] = up;
    box.ax[2] = dance::cross(u, up);
    box.h[0] = 0.5f * len + hw;  // (a rectangle's corners filled, a ring's joints closed)
    box.h[1] = hw + 0.01f;  // (the LED strip under it)
    box.h[2] = hw;
    box.c = (a + b) * 0.5f - up * 0.01f;
    return box;
}

void Rig::fixtures(std::vector<BodyPart>& out, std::vector<char>* moving) const {
    auto mark = [&](bool m) {
        if (moving) moving->resize(out.size(), char(m));
    };
    const V3 up = frame_.y;
    // The chain hoists: a motor just over the truss, its chain straight up out of the frame.
    for (const V3& p : lay_.pick) {
        const V3 base = world(p);
        out.push_back(rod(base, base + up * 0.03f, 0.03f, kYoke, 1, true));
        const V3 m0 = base + V3{0, 0.06f, 0};
        out.push_back(rod(m0, m0 + V3{0, 0.08f, 0}, 0.055f, kMotor, 0, true));
        out.push_back(rod(m0 + V3{0, 0.14f, 0}, V3{m0.x, upY_ + 4.0f, m0.z}, 0.008f, kChain, 1, false));
        mark(false);
    }
    // The moving heads: a base under the truss, a yoke turning about the truss's down axis, the head tilting in it.
    for (int i = 0; i < kRigHeads; ++i) {
        const V3 m = headMount(i);
        const V3 d = dir_[std::size_t(i)];
        V3 h = d - up * dance::dot(d, up);
        if (dance::length(h) < 1e-3f) h = frame_.dir(lay_.out[std::size_t(i)]);
        h = dance::normalize(h);
        const V3 sd = dance::normalize(dance::cross(up, h));
        const V3 top = m + up * 0.1f;
        out.push_back(rod(top + up * 0.03f, top + up * 0.06f, 0.055f, kHousing, 0, true));  // its base box
        mark(false);
        out.push_back(rod(top - sd * 0.06f, top + sd * 0.06f, 0.012f, kYoke, 1, true));
        out.push_back(rod(top - sd * 0.06f, m - sd * 0.06f, 0.011f, kYoke, 1, true));
        out.push_back(rod(top + sd * 0.06f, m + sd * 0.06f, 0.011f, kYoke, 1, true));
        out.push_back(rod(m - d * 0.045f, m + d * 0.035f, 0.044f, kHousing, 1, true));
        mark(true);  // (the yoke and the head turn)
    }
    // The blinders: a dark two-lamp box facing the crowd.
    for (const V3& p : lay_.blind) {
        const V3 w = world(p);
        out.push_back(rod(w - V3{0.04f, 0, 0}, w + V3{0.04f, 0, 0}, 0.035f, kHousing, 1, true));
    }
    mark(false);
}

void Rig::collider(RigCollider& out) const {
    out.clear();
    if (!active() || lay_.path.empty()) return;
    for (std::size_t j = 0; j < lay_.path.size(); ++j) out.boxes.push_back(segmentBox(j));
    std::vector<BodyPart> fx;
    std::vector<char> moving;
    fixtures(fx, &moving);
    for (std::size_t i = 0; i < fx.size(); ++i) {
        const BodyPart& p = fx[i];
        out.capsules.push_back({p.frame.o, p.frame.o + p.frame.y * p.len, std::max(p.r0, p.r1), moving[i] != 0});
    }
    out.now = frame_;
    out.prev = prevFrame_;
    out.dt = stepDt_;
    out.sweepDy = sweepDy(kRigSweepSeconds);
    out.finish();
}

float Rig::sweepDy(float seconds) const {
    // down_ `seconds` from now, the way step() will move it (the bounce and sway left out: small, and the clearance
    // covers them).
    double t = std::max(0.0f, seconds);
    float d = down_;
    switch (phase_) {
    case Phase::Lowering: {
        const double p = std::min(1.0, progress_ + t * bps_ / std::max(lowerBeats_, 0.5));
        d = downFrom_ + (1.0f - downFrom_) * (fast_ ? easeOut(float(p)) : smoother(float(p)));
        break;
    }
    case Phase::Show: break;  // (a close starts on a bar line, then the beams close for a bar before it moves)
    case Phase::Closing:
    case Phase::Raising: {
        double p = progress_;
        if (phase_ == Phase::Closing) {
            const double left = std::max(0.0, (closeStart_ + kRigCloseBeats - beat_) / bps_);
            if (t <= left) break;
            t -= left;
            p = 0;
        }
        const double secs = quickUp_ ? 2.5 : kRigRaiseBeats / bps_;
        p = std::min(1.0, p + t / secs);
        const float from = phase_ == Phase::Closing ? down_ : downFrom_;
        d = from * (1.0f - smoother(float(p)));
        break;
    }
    case Phase::Gone: return 0.0f;
    }
    return (upY_ + (hangY_ - upY_) * d) - (upY_ + (hangY_ - upY_) * down_);
}

void Rig::parts(std::vector<BodyPart>& out) const {
    if (!active() || lay_.path.empty()) return;
    const std::size_t n = lay_.path.size();
    const float hw = 0.5f * kRigTruss;
    const std::vector<V3> nrm = cornerNormals();
    auto corner = [&](std::size_t j, float so, float su) { return this->corner(nrm, j, so, su); };
    const float rc = 0.012f, rl = 0.0055f;
    // The LED strips: brightness and color now (their chase and punch), per segment.
    const double b = frac(beat_), bar = frac(beat_ / 4.0);
    Rgb ledC = look_ <= 0 || color_ == "lasers" ? Rgb{0.55f, 0.72f, 1.0f} : color(0);
    if (color_ == "lasers") ledC = laserColor(laserColor_, 1, 0.0);
    const float th = float(time_ - hitTime_);
    const float flash = th >= 0 ? std::exp(-th / 0.3f) : 0.0f;
    const float fade = phase_ == Phase::Raising ? 0.0f : phase_ == Phase::Closing ? master_ : 1.0f;
    for (std::size_t j = 0; j < n; ++j) {
        const std::size_t k = j + 1;
        // Four chords.
        for (int c = 0; c < 4; ++c) {
            const float so = (c & 1) ? 1.0f : -1.0f, su = (c & 2) ? 1.0f : -1.0f;
            out.push_back(rod(corner(j, so, su), corner(k, so, su), rc, kAlu, 1, true));
        }
        // Lacing: a zigzag diagonal on each face (no rungs: the GPU draws each rod as a part, 2026-12-11 cost).
        const float z = (j % 2 == 0) ? 1.0f : -1.0f;
        out.push_back(rod(corner(j, -1, z), corner(k, 1, z), rl, kAlu, 1, false));        // (top or bottom)
        out.push_back(rod(corner(j, 1, -z), corner(k, -1, -z), rl, kAlu, 1, false));
        out.push_back(rod(corner(j, z, -1), corner(k, z, 1), rl, kAlu, 1, false));        // (outer or inner)
        out.push_back(rod(corner(j, -z, 1), corner(k, -z, -1), rl, kAlu, 1, false));
        // An LED strip under the bottom (emissive: fabric 7; the camera is below the truss, so it faces us).
        const float u = float(j) / float(n);
        // (How far round the loop from the place c, 0 .. .5.)
        auto from = [&](double c) { return float(std::fabs(frac(double(u) - c + 0.5) - 0.5)); };
        float lv;
        if (!hitDone_) {
            // Coming down: two bands chasing round once a bar over a dim glow.
            const float d0 = from(bar), d1 = from(bar + 0.5);
            lv = 0.1f + 0.9f * (std::exp(-(d0 * d0) / 0.0025f) + std::exp(-(d1 * d1) / 0.0025f));
            lv *= smoother(down_ * 2.0f);
        } else {
            // The show: a punch on every beat; in the last beat of each bar a band sweeps round.
            lv = 0.22f + 0.55f * float(std::exp(-b * 6.0));
            if (bar > 0.75) {
                const float d = from((bar - 0.75) * 4.0);
                lv += 0.8f * std::exp(-(d * d) / 0.0036f);
            }
        }
        Rgb c = scale(ledC, lv * fade);
        c = mixc(c, Rgb{1, 1, 1}, std::max(flash, strobe_) * fade);
        const V3 a0 = world(lay_.path[j] + V3{0, -hw - 0.004f, 0}), a1 = world(lay_.path[k % n] + V3{0, -hw - 0.004f, 0});
        out.push_back(rod(a0, a1, 0.011f, c, 7, false));
    }
    fixtures(out);
}

void Rig::beams(std::vector<RigBeam>& out) const {
    if (!active() || master_ <= 0.002f) return;
    for (int i = 0; i < kRigHeads; ++i) {
        const float lv = level_[std::size_t(i)] * master_ * (1.0f + 0.5f * strobe_);
        if (lv <= 0.003f) continue;
        RigBeam b;
        b.dir = dir_[std::size_t(i)];
        b.o = headMount(i) + b.dir * 0.08f;
        b.color = color(i);
        b.level = lv;
        out.push_back(b);
    }
}

void Rig::streaks(const Stage& st, std::vector<Streak>& out) const {
    if (!active()) return;
    const V3 eye{0.0f, st.eyeY, st.eyeZ};
    // The lenses: a glow, much bigger and brighter turned towards the camera.
    for (int i = 0; i < kRigHeads; ++i) {
        const float lv = level_[std::size_t(i)] * master_;
        if (lv <= 0.01f) continue;
        const V3 d = dir_[std::size_t(i)];
        const V3 lens = headMount(i) + d * 0.082f;
        const float facing = std::max(0.0f, dance::dot(d, dance::normalize(eye - lens)));
        Streak s;
        s.kind = Streak::Dot;
        s.a = s.b = lens;
        s.widthA = s.widthB = 0.05f + 0.32f * std::pow(facing, 10.0f);
        s.color = color(i);
        s.bright = lv * (0.7f + 3.0f * std::pow(facing, 6.0f));
        out.push_back(s);
    }
    // The blinders' lamps.
    if (blind_ > 0.01f) {
        for (const V3& p : lay_.blind) {
            for (int k = 0; k < 2; ++k) {
                Streak s;
                s.kind = Streak::Dot;
                s.a = s.b = world(p) + V3{(k ? 0.025f : -0.025f), 0.0f, 0.04f};
                s.widthA = s.widthB = 0.08f + 0.3f * std::min(1.0f, blind_);
                s.color = mixc(kTungsten, Rgb{1, 0.97f, 0.9f}, std::min(1.0f, blind_));
                s.bright = 2.2f * blind_;
                out.push_back(s);
            }
        }
    }
}

void Rig::lights(std::vector<SparkLight>& out) const {
    if (!active()) return;
    if (blind_ > 0.01f) {
        for (int side = 0; side < 2; ++side) {
            const V3 a = world(lay_.blind[std::size_t(side * 2)]), b = world(lay_.blind[std::size_t(side * 2 + 1)]);
            SparkLight l;
            l.p = (a + b) * 0.5f + V3{0.0f, -0.1f, 0.35f};
            l.level = 1.6f * blind_;
            l.color = mixc(kTungsten, Rgb{1, 0.95f, 0.88f}, std::min(1.0f, blind_));
            l.falloff = 0.5f;
            out.push_back(l);
        }
    }
    if (strobe_ > 0.0f) {
        SparkLight l;
        l.p = frame_.o + V3{0.0f, -0.4f, 0.3f};
        l.level = 1.8f;
        l.color = {0.95f, 0.97f, 1.0f};
        l.falloff = 0.4f;
        out.push_back(l);
    }
}

}  // namespace reforce::engine::stagefx
