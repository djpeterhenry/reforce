#include "engine/Vip.hpp"

#include <algorithm>
#include <cmath>

namespace reforce::engine::vip {

using dance::BodyPart;
using dance::Frame;
using dance::Rgb;
using dance::V3;

namespace {
constexpr float kPi = 3.14159265f;
constexpr float kGate = 0.55f;      // the gate's width (the rope that swings)
constexpr float kApron = 0.55f;     // the main floor's spots keep this much further right of the side rope
const Rgb kBrass{0.86f, 0.66f, 0.30f};
const Rgb kVelvet{0.55f, 0.035f, 0.10f};
const Rgb kGold{1.0f, 0.74f, 0.18f};
const Rgb kPink{1.0f, 0.16f, 0.58f};

float ease(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
float popIn(float t) {  // 0..1 with an overshoot (a cartoon pop)
    t = std::clamp(t, 0.0f, 1.0f);
    const float c1 = 1.7f, c3 = c1 + 1.0f;
    return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
}
float approach(float v, float target, float rate) {  // at most `rate` closer
    return v < target ? std::min(target, v + rate) : std::max(target, v - rate);
}
float yawTo(float fx, float fz, float tx, float tz) { return std::atan2(tx - fx, tz - fz); }

BodyPart segment(V3 a, V3 b, float r, Rgb c, std::uint8_t fabric, bool outline = true) {
    BodyPart p;
    const V3 d = b - a;
    const float len = dance::length(d);
    const V3 axis = len > 1e-5f ? d * (1.0f / len) : V3{0, 1, 0};
    // (x as close as may be to straight up; for an upright part, to the right)
    p.frame = dance::frameAlong(a, axis, std::fabs(axis.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0});
    p.len = len;
    p.r0 = p.r1 = r;
    p.color0 = p.color1 = c;
    p.fabric[0] = p.fabric[1] = fabric;
    p.outline = outline;
    return p;
}
BodyPart ball(V3 o, float r, Rgb c, std::uint8_t fabric) {
    BodyPart p;
    p.frame.o = o;
    p.len = 0;
    p.r0 = p.r1 = r;
    p.color0 = p.color1 = c;
    p.fabric[0] = p.fabric[1] = fabric;
    return p;
}
// A rope hanging between two hooks: `length` long (taut when the hooks are further apart), drawn as far as `extent`
// (0..1 from a, as it stretches out), in segments.
void rope(std::vector<BodyPart>& out, V3 a, V3 b, float length, float extent) {
    if (extent <= 0.01f) return;
    const float chord = dance::length(b - a);
    const float sag = length > chord ? std::min(0.22f, std::sqrt(0.375f * chord * (length - chord))) : 0.0f;
    constexpr int kSeg = 8;
    auto at = [&](float t) {
        V3 p = dance::lerp(a, b, t);
        p.y -= sag * 4.0f * t * (1.0f - t);
        return p;
    };
    const int n = std::max(1, int(std::ceil(extent * kSeg)));
    for (int i = 0; i < n; ++i) {
        const float t0 = float(i) / kSeg, t1 = std::min(extent, float(i + 1) / kSeg);
        out.push_back(segment(at(t0), at(t1), 0.021f, kVelvet, 3));
    }
    // The brass ends (each where the rope is).
    out.push_back(segment(at(0.0f), at(std::min(extent, 0.04f)), 0.026f, kBrass, 1));
    if (extent >= 0.999f) out.push_back(segment(at(0.96f), at(1.0f), 0.026f, kBrass, 1));
}
}  // namespace

Area area(const StageCamera& cam, float width) {
    Area a;
    a.edgeX = -float(cam.halfWidth) * 0.92f;  // (Mingle::leftAt at z 0)
    a.widenK = 1.0f / std::max(cam.eye.z, 0.1f);
    a.x1 = a.edgeX + std::clamp(width, kWidth, kWidthMax);
    // (Deeper as it grows too, the back rope from -.45 to -.9: rows of dancers instead of one strip.)
    a.z0 = -0.45f - 0.45f * (std::clamp(width, kWidth, kWidthMax) - kWidth) / (kWidthMax - kWidth);
    a.front = kFloorZMax;
    a.gateA = a.z0;
    a.gateB = a.z0 + kGate;
    a.frontPost = kFloorZMax + 0.22f;
    a.wallX = -1.6f * float(cam.halfWidth) + 0.12f;  // (the drone's room: 1.6 x the half width)
    a.endZ = 2.45f;                                  // (the floor fades out from 1.2 to 2.5 in front)
    a.hideZ = a.endZ;
    for (float z = a.frontPost + 0.4f; z < a.endZ; z += 0.05f)
        if (projectStage(cam, {a.x1, kPostHeight + 0.08f, z}).y > 1.0f) {
            a.hideZ = z;
            break;
        }
    return a;
}

bool confine(const Area& a, float& x, float& z, bool inside, float padIn, float padOut) {
    const float x0 = x, z0 = z;
    if (inside) {
        z = std::max(z, a.z0 + padIn);
        x = std::clamp(x, std::min(a.edgeAt(z) + padIn, a.x1 - padIn), a.x1 - padIn);
    } else if (x < a.x1 + padOut && z > a.z0 - padOut) {
        // In the roped-off corner (or too close to its ropes): out the nearer way, to the right or behind it.
        const float right = a.x1 + padOut - x, back = z - (a.z0 - padOut);
        if (right <= back) x = a.x1 + padOut;
        else z = a.z0 - padOut;
    }
    return x != x0 || z != z0;
}

Mingle::Zone zone(const Area& a, bool inside, int line) {
    Mingle::Zone z;
    z.on = true;
    z.inside = inside;
    // The main floor plans its spots clear of an apron right of the side rope too: the bouncer's room to swing the rope
    // open and the queue's (confine still holds only the ropes themselves).
    // ... and with a line, clear of where its first one stands (gateSpots out).
    z.x1 = inside ? a.x1 : a.x1 + kApron + (line > 0 ? 0.65f : 0.0f);
    z.z0 = inside ? a.z0 : a.z0 - 0.35f;  // (behind the hinge, where he stands holding it open)
    z.padIn = kPlanIn;
    z.padOut = kPadOut;
    z.padEdge = kPadIn;
    return z;
}

GateSpots gateSpots(const Area& a) {
    const float m = a.gateMid();
    GateSpots g;
    // (outside: clear of the bouncer's walk as he swings the rope open, about 0.85 round the hinge)
    g.outX = a.x1 + 1.05f;
    g.outZ = m + 0.15f;
    g.inX = a.x1 - 0.58f;
    g.inZ = m + 0.08f;
    g.waitInX = a.x1 - 0.42f;
    g.waitInZ = m + 0.02f;
    g.exitX = a.x1 + 0.8f;
    g.exitZ = m + 0.4f;
    return g;
}

// ---- the bouncer

const char* gateName(Gate g) {
    switch (g) {
        case Gate::Guard: return "guarding the VIP";
        case Gate::Grab: return "unhooking the rope";
        case Gate::Swing: return "opening the rope";
        case Gate::Open: return "holding the rope open";
        case Gate::Return: return "closing the rope";
        case Gate::Hook: return "hooking the rope";
    }
    return "";
}

void Bouncer::step(double dt, const Area& a, bool want, V3 hand, float atX, float atZ) {
    const float fdt = float(std::clamp(dt, 0.0, 0.1));
    inState_ += fdt;
    const V3 hook{a.x1, kPostHeight - 0.02f, a.gateB};
    if (!started_) {
        end_ = hook;
        started_ = true;
    }
    // Where he stands for each part (stage x, z) and which way he faces.
    const float guardX = a.x1 + 0.42f, guardZ = a.gateMid() + 0.04f;
    const float grabX = a.x1 + 0.32f, grabZ = a.gateB + 0.12f;
    const float openX = a.x1 + 0.45f, openZ = a.z0 - 0.3f;  // (behind the hinge: clear of the way through)
    auto near = [&](float x, float z, float r) { return std::hypot(atX - x, atZ - z) < r; };
    auto go = [&](Gate g) {
        gate_ = g;
        inState_ = 0;
    };
    switch (gate_) {
        case Gate::Guard:
            sx_ = guardX, sz_ = guardZ;
            facing_ = 0.45f;  // towards the crowd, a little to his left
            hold_ = approach(hold_, 0.0f, fdt / 0.35f);
            attach_ = 0;
            if (want) go(Gate::Grab);
            break;
        case Gate::Grab: {
            sx_ = grabX, sz_ = grabZ;
            facing_ = yawTo(atX, atZ, a.x1, a.gateB);
            const bool there = near(grabX, grabZ, 0.1f) || inState_ > 4.0;
            hold_ = approach(hold_, near(grabX, grabZ, 0.4f) ? 1.0f : 0.0f, fdt / 0.35f);
            if (there && hold_ > 0.8f) attach_ = approach(attach_, 1.0f, fdt / 0.3f);
            if (attach_ >= 1.0f) go(Gate::Swing);
            if (!want && attach_ <= 0.0f) go(Gate::Guard);
            break;
        }
        case Gate::Swing:
            sx_ = openX, sz_ = openZ;
            facing_ = yawTo(atX, atZ, a.x1, a.z0);
            hold_ = attach_ = 1.0f;
            if (near(openX, openZ, 0.1f) || inState_ > 4.0) go(Gate::Open);
            break;
        case Gate::Open:
            sx_ = openX, sz_ = openZ;
            facing_ = yawTo(atX, atZ, a.x1, a.z0);
            hold_ = attach_ = 1.0f;
            idle_ = want ? 0.0 : idle_ + fdt;
            if (idle_ > 1.2) go(Gate::Return);
            break;
        case Gate::Return:
            sx_ = grabX, sz_ = grabZ;
            facing_ = yawTo(atX, atZ, a.x1, a.gateB);
            hold_ = attach_ = 1.0f;
            if (want) go(Gate::Swing);
            else if (near(grabX, grabZ, 0.1f) || inState_ > 4.0) go(Gate::Hook);
            break;
        case Gate::Hook:
            sx_ = grabX, sz_ = grabZ;
            facing_ = yawTo(atX, atZ, a.x1, a.gateB);
            attach_ = approach(attach_, 0.0f, fdt / 0.3f);
            if (attach_ < 0.5f) hold_ = approach(hold_, 0.0f, fdt / 0.35f);
            if (want) go(Gate::Swing);
            else if (attach_ <= 0.0f) go(Gate::Guard);
            break;
    }
    end_ = dance::lerp(hook, hand, ease(attach_));
}

dance::DancePose bouncerPose(double beat, const dance::Skeleton& sk, float hold, float wave, float stop) {
    dance::DancePose p = dance::restPose(sk);
    const float sy = sk.shoulderY;
    // Planted wide, toes out, knees soft, chest out.
    p.footL = {sk.footHalf * 1.7f, 0, 0};
    p.footR = {-sk.footHalf * 1.7f, 0, 0};
    p.footYawL = 0.28f;
    p.footYawR = -0.28f;
    p.hip.y = -0.018f;
    p.chestPitch = -0.05f;
    // Arms crossed: each hand at the other elbow, the left forearm over the right; elbows out.
    p.handL = {-0.10f, sy - 0.15f, 0.17f};
    p.handR = {0.10f, sy - 0.19f, 0.14f};
    p.elbowL = {0.85f, -0.35f, 0.25f};
    p.elbowR = {-0.85f, -0.35f, 0.25f};
    p.fist = 0.6f;
    // A small nod on every other beat, a slow look round the room, a stern brow.
    const double b = std::max(0.0, beat);
    const float ph = float(b - 2.0 * std::floor(b / 2.0));  // 0..2
    const float nod = ph < 0.35f ? std::sin(ph / 0.35f * kPi) : 0.0f;
    p.headPitch = 0.09f * nod;
    p.hip.y -= 0.008f * nod;
    p.headYaw = 0.32f * std::sin(float(b) * kPi / 14.0f) + 0.12f * std::sin(float(b) * kPi / 5.3f);
    p.brow = -0.45f;
    p.mouth = 0;
    // Holding the rope: the right hand out in front at the hooks' height, a fist round it, the left arm down.
    if (hold > 0) {
        const float h = ease(hold);
        auto mixV = [h](V3 a, V3 c) { return dance::lerp(a, c, h); };
        p.handR = mixV(p.handR, {-0.14f, sy - 0.30f, 0.33f});
        p.elbowR = mixV(p.elbowR, {-0.4f, -0.8f, -0.1f});
        p.handL = mixV(p.handL, {sk.shoulderHalf + 0.05f, sy - 0.24f, 0.05f});
        p.elbowL = mixV(p.elbowL, {});
        p.fist = 0.6f + 0.4f * h;
        p.headYaw *= 1.0f - 0.6f * h;
        p.brow = -0.45f + 0.35f * h;  // (letting someone in: friendlier)
    }
    // Waving them through: the left arm out to his side, sweeping towards the gate.
    if (wave > 0) {
        const float w = ease(wave);
        const float sweep = 0.5f + 0.5f * std::sin(float(b) * kPi);  // a sweep each beat
        const V3 to{sk.shoulderHalf + 0.20f + 0.08f * sweep, sy - 0.10f, 0.22f - 0.12f * sweep};
        p.handL = dance::lerp(p.handL, to, w);
        p.elbowL = dance::lerp(p.elbowL, {0.6f, -0.6f, 0.0f}, w);
        p.mouth = 0.25f * w;
        p.brow += 0.3f * w;
    }
    // Full: his left hand up at shoulder height, out in front, palm out (an open hand), a stern look straight at them.
    if (stop > 0) {
        const float s = ease(stop);
        p.handL = dance::lerp(p.handL, {sk.shoulderHalf * 0.6f, sy + 0.06f, 0.30f}, s);
        p.elbowL = dance::lerp(p.elbowL, {0.5f, -0.8f, 0.0f}, s);
        p.fist *= 1.0f - s;
        p.headYaw *= 1.0f - s;
        p.brow = std::min(p.brow, -0.6f * s + p.brow * (1.0f - s));
        p.mouth *= 1.0f - s;
    }
    return p;
}

DancerSpec bouncerSpec(std::uint32_t seed) {
    DancerSpec s = generateDancer(dance::Style::House, seed);
    s.name = "Bouncer";
    s.tag.clear();
    s.random = false;
    s.feminine = false;
    dance::Look& L = s.look;
    const Rgb black{0.05f, 0.05f, 0.06f};
    L.outfit = dance::Outfit::Suit;
    L.top = black;
    L.bottom = black;
    L.shoes = {0.04f, 0.04f, 0.04f};
    L.accent = kVelvet;  // the tie, to go with the ropes
    L.topPattern = L.bottomPattern = dance::Pattern::None;
    L.topFabric = dance::Fabric::Matte;
    L.bottomFabric = dance::Fabric::Matte;
    L.hat = dance::Hat::None;
    const std::uint32_t h = seed * 0x9e3779b9U + 0x7f4a7c15U;
    L.hairStyle = (h >> 3) % 3 == 0 ? dance::HairStyle::Bald : dance::HairStyle::Buzz;
    // (Always some beard: masculine, Peter 2026-12-03.)
    static constexpr dance::Beard kBeards[] = {dance::Beard::Stubble, dance::Beard::Goatee, dance::Beard::Short,
                                               dance::Beard::Full};
    L.beard = kBeards[(h >> 7) % 4];
    L.glasses = dance::Glasses::Aviator;
    L.lens = {0.04f, 0.04f, 0.05f};
    L.clearLens = false;
    L.mirrored = false;
    L.frame = kBrass;
    L.glowSticks = false;
    L.earpiece = true;
    L.badge = true;
    // Large and masculine (Peter 2026-12-03: "The bouncer should be masculine and large", then "large but within
    // normal dancer bounds"): the big end of each of generateDancer's ranges for a masculine character: stocky
    // build, broad shoulders, thick arms and legs, tall, a long chest; the smallest usual head.
    L.build = 1.25f;
    L.shoulders = 1.15f;
    L.limbs = 1.3f;
    L.tall = 1.12f;
    L.torso = 1.1f;
    L.legs = 1.0f;
    L.head = 0.95f;
    L.belly = 0.3f;
    L.brows = dance::Brows::Thick;
    L.mouth = dance::Mouth::Small;
    L.eyeShape = dance::EyeShape::Oval;
    L.lashes = false;
    L.lips.reset();
    L.blush = 0.0f;
    return s;
}

// ---- the ropes, posts and sign

void Ropes::layoutPosts(const Area& a) {
    posts_.clear();
    // Along the back rope from past the floor's left edge (off the frame) to the corner, about 0.6 apart.
    // (At a fixed pitch from the left, so that as the area grows or shrinks the corner slides along and the posts it
    // passes come up out of the floor or sink back in, postGrow, instead of all of them moving.)
    // (From the room's left wall: the rope runs into it, as seen from the drone.)
    for (float x = a.wallX; x < a.x1 - 0.12f; x += 0.62f) posts_.push_back({x, a.z0});
    corner_ = posts_.size();
    posts_.push_back({a.x1, a.z0});
    hook_ = posts_.size();
    posts_.push_back({a.x1, a.gateB});
    posts_.push_back({a.x1, a.frontPost});
    // On to the front of the floor, below the stage camera's frame (the rope from the front post runs out of it).
    if (a.hideZ < a.endZ - 0.05f) {
        const int n = std::max(1, int(std::ceil((a.endZ - a.hideZ) / 0.62f)));
        for (int k = 0; k <= n; ++k) posts_.push_back({a.x1, a.hideZ + (a.endZ - a.hideZ) * float(k) / float(n)});
    } else {
        posts_.push_back({a.x1, a.endZ});
    }
}

// Each post's turn in the appearance (the corner first, then the gate's post and the front one, then out along the
// back rope), its pop 0..1 at the area's time now.
float Ropes::postGrow(std::size_t i) const {
    if (i >= corner_) return 1.0f;
    return ease((area_.x1 - 0.12f - posts_[i].first) / 0.3f);
}

float Ropes::postScale(std::size_t i) const {
    std::size_t rank;
    if (i == corner_) rank = 0;
    else if (i > corner_) rank = i - corner_;
    else rank = 2 + (corner_ - i);
    const float t = shown_ * kAppear - 0.1f * float(rank);
    return popIn(t / 0.35f) * postGrow(i);
}

// A rope's stretch from post i to i + 1 (0..1): after both are up.
float Ropes::ropeExtent(std::size_t i) const {
    std::size_t rank = i >= corner_ ? i + 1 - corner_ : 2 + (corner_ - i);
    const float t = shown_ * kAppear - 0.1f * float(rank) - 0.3f;
    return ease(t / 0.3f);
}

void Ropes::step(double dt, const Area& a, bool want, V3 gateEnd, bool gateLoose, double beat) {
    area_ = a;
    want_ = want;
    beat_ = beat;
    t_ += dt;
    shown_ = approach(shown_, want ? 1.0f : 0.0f, float(std::clamp(dt, 0.0, 0.1)) / kAppear);
    gateEnd_ = gateEnd;
    gateLoose_ = gateLoose;
    layoutPosts(a);
}

void Ropes::signPlace(float& x, float& y, float& z, float& scale) const {
    x = std::max(0.5f * (area_.edgeAt(area_.z0) + area_.x1), area_.edgeAt(area_.z0) + 0.75f);
    z = area_.z0 - 0.1f;
    y = 1.24f;
    scale = popIn((shown_ * kAppear - 0.9f) / 0.4f);
}

bool Ropes::signCables(std::array<std::pair<float, float>, 2>& xz, float& bottom) const {
    float x, y, z, s;
    signPlace(x, y, z, s);
    if (s <= 0.01f) return false;
    const float hw = 0.36f * s, hh = 0.19f * s;  // (as parts draws them)
    xz[0] = {x - 0.8f * hw, z - 0.03f};
    xz[1] = {x + 0.8f * hw, z - 0.03f};
    bottom = y + 0.5f * hh;
    return true;
}

void Ropes::parts(std::vector<BodyPart>& out) const {
    if (shown_ <= 0.0f) return;
    auto hookAt = [&](std::size_t i) { return V3{posts_[i].first, kPostHeight - 0.02f, posts_[i].second}; };
    for (std::size_t i = 0; i < posts_.size(); ++i) {
        const float s = postScale(i);
        if (s <= 0.01f) continue;
        const float x = posts_[i].first, z = posts_[i].second;
        // A weighted round base, the pole, a ball on top.
        BodyPart base = ball({x, 0.012f * s, z}, 0.02f * s, kBrass, 1);
        base.scaleX = base.scaleZ = 4.2f;
        out.push_back(base);
        out.push_back(segment({x, 0.01f, z}, {x, kPostHeight * s, z}, 0.017f * s, kBrass, 1));
        out.push_back(ball({x, kPostHeight * s + 0.022f * s, z}, 0.034f * s, kBrass, 1));
    }
    // The ropes between neighbors (the gate: from the corner to its free end, on its post or in the bouncer's hand).
    // (A back post still coming up as the area grows, or going down as it shrinks, is left out: it rises under the
    // rope, or sinks from under it.)
    for (std::size_t i = 0; i + 1 < posts_.size(); ++i) {
        if (postGrow(i) < 0.999f) continue;
        std::size_t j = i + 1;
        while (j < corner_ && postGrow(j) < 0.999f) ++j;
        const float e = ropeExtent(i);
        if (e <= 0.01f) continue;
        const V3 a = hookAt(i);
        V3 b = hookAt(j);
        float length = dance::length(b - a) + 0.06f;
        if (i == corner_) {
            length = kGate + 0.05f;
            if (gateLoose_) b = gateEnd_;
        }
        rope(out, a, b, length, e);
    }
    // The neon sign over the back rope: VIP in gold on a dark panel with a pink border, hung on two cables
    // (signPlace; signCables for the drone).
    const float t = shown_ * kAppear;
    const bool lit = t > 1.45f || (t > 1.1f && t < 1.17f) || (t > 1.26f && t < 1.33f);  // flickering on
    float signX, signY, signZ, s;
    signPlace(signX, signY, signZ, s);
    if (s > 0.01f) {
        const float hw = 0.36f * s, hh = 0.19f * s;
        BodyPart panel = segment({signX - hw, signY, signZ - 0.03f}, {signX + hw, signY, signZ - 0.03f}, hh,
                                 {0.035f, 0.03f, 0.05f}, 0);
        panel.scaleZ = 0.12f;  // (flat: local z is the panel's depth)
        out.push_back(panel);
        for (const float dx : {-0.8f * hw, 0.8f * hw})
            out.push_back(segment({signX + dx, signY + 0.5f * hh, signZ - 0.03f}, {signX + dx, 7.0f, signZ - 0.03f},
                                  0.005f, {0.08f, 0.08f, 0.09f}, 0, false));
        if (lit) {
            const std::uint8_t neon = 4;
            const float r = 0.013f * s;
            // The border, a rounded rectangle just inside the panel's edge.
            const float bx = hw + 0.06f * s, by = hh * 0.78f;
            const V3 c[4] = {{signX - bx, signY - by, signZ}, {signX + bx, signY - by, signZ},
                             {signX + bx, signY + by, signZ}, {signX - bx, signY + by, signZ}};
            for (int k = 0; k < 4; ++k) out.push_back(segment(c[k], c[(k + 1) % 4], r * 0.8f, kPink, neon, false));
            // The letters (sign-local u right, v up; cell height `h`).
            const float h = 0.2f * s, w = 0.125f * s, gap = 0.06f * s, rr = 0.275f * h, px = 0.45f * w;
            const float total = w + gap + gap + px + rr;
            const float u0 = signX - 0.5f * total, v0 = signY - 0.5f * h;
            auto L = [&](float ua, float va, float ub, float vb) {
                out.push_back(segment({u0 + ua, v0 + va, signZ}, {u0 + ub, v0 + vb, signZ}, r, kGold, neon, false));
            };
            L(0, h, 0.5f * w, 0);  // V
            L(0.5f * w, 0, w, h);
            const float iu = w + gap;  // I
            L(iu, 0, iu, h);
            const float pu = iu + gap;  // P: the stem, then the bowl
            L(pu, 0, pu, h);
            L(pu, h, pu + px, h);
            constexpr int kArc = 6;
            for (int k = 0; k < kArc; ++k) {
                const float a0 = kPi * 0.5f - kPi * float(k) / kArc, a1 = kPi * 0.5f - kPi * float(k + 1) / kArc;
                L(pu + px + rr * std::cos(a0), h - rr + rr * std::sin(a0), pu + px + rr * std::cos(a1),
                  h - rr + rr * std::sin(a1));
            }
            L(pu + px, h - 2 * rr, pu, h - 2 * rr);
        }
    }
}

void Ropes::shadows(std::vector<std::array<float, 4>>& out) const {
    if (shown_ <= 0.0f) return;
    for (std::size_t i = 0; i < posts_.size(); ++i) {
        const float s = postScale(i);
        if (s > 0.05f) out.push_back({posts_[i].first, posts_[i].second, 0.13f * s, 0.5f * std::min(1.0f, s)});
    }
}

}  // namespace reforce::engine::vip
