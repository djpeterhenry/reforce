// reforce extension: confetti and balloons dropped on the dancers (engine/Party.hpp).
#include "engine/Party.hpp"

#include <algorithm>
#include <cmath>

namespace reforce::engine::party {

using dance::BodyOut;
using dance::BodyPart;
using dance::Frame;
using dance::Rgb;
using dance::V3;

namespace {

constexpr float kPi = 3.14159265f;

std::uint64_t mix64(std::uint64_t z) {
    z += 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

// Turns a frame by angle a about the world axis k (unit): Rodrigues on each axis.
V3 turn(V3 v, V3 k, float c, float s) { return v * c + dance::cross(k, v) * s + k * (dot(k, v) * (1.0f - c)); }
Frame turned(const Frame& f, V3 k, float a) {
    const float c = std::cos(a), s = std::sin(a);
    Frame g = f;
    g.x = dance::normalize(turn(f.x, k, c, s), {1, 0, 0});
    g.y = dance::normalize(turn(f.y, k, c, s), {0, 1, 0});
    g.z = dance::normalize(dance::cross(g.x, g.y), {0, 0, 1});
    g.x = dance::cross(g.y, g.z);  // re-orthonormalized
    return g;
}

// Party colors (sRGB): paper, and balloons' latex.
constexpr Rgb kPaper[] = {{0.93f, 0.16f, 0.22f}, {1.0f, 0.55f, 0.1f}, {1.0f, 0.86f, 0.15f}, {0.25f, 0.78f, 0.35f},
                          {0.15f, 0.62f, 0.95f}, {0.55f, 0.3f, 0.9f}, {1.0f, 0.4f, 0.7f},  {0.96f, 0.96f, 0.96f}};
constexpr Rgb kMetal[] = {{1.0f, 0.8f, 0.35f}, {0.85f, 0.87f, 0.92f}, {0.95f, 0.6f, 0.55f}};  // gold, silver, rose
constexpr Rgb kLatex[] = {{0.9f, 0.1f, 0.14f}, {0.12f, 0.42f, 0.95f}, {1.0f, 0.82f, 0.1f}, {0.2f, 0.75f, 0.3f},
                          {1.0f, 0.45f, 0.72f}, {0.58f, 0.28f, 0.88f}, {1.0f, 0.5f, 0.08f}, {0.97f, 0.97f, 0.97f}};

V3 closestOnSegment(V3 a, V3 b, V3 p, float& t) {
    const V3 ab = b - a;
    const float l2 = dot(ab, ab);
    t = l2 > 1e-12f ? std::clamp(dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    return a + ab * t;
}

}  // namespace

float Stage::halfWidthAt(float z) const {
    const float e = std::max(eyeZ, 0.1f);
    return halfWidth * std::max(0.5f, (e - z) / e);
}

float Stage::ceilingAt(float z) const {
    const float k = std::fabs(wallZ) > 1e-3f ? z / wallZ : 0.0f;  // 0 at z = 0, 1 at the wall
    return ceiling + (ceilingWall - ceiling) * k;
}

Party::Party(std::uint64_t seed) : rng_(mix64(seed ^ 0x7061727479ull)) {
    confetti_.reserve(kMaxConfetti + 64);
    balloons_.reserve(kMaxBalloons + 8);
    for (auto& w : breezeWave_) {
        const float a = 2.0f * kPi * rand01();
        w[0] = std::cos(a);
        w[1] = std::sin(a);
        w[2] = 1.4f + 2.0f * rand01();   // wavelength about 2-4.5 stage units: eddies a dancer or two across
        w[3] = (rand01() < 0.5f ? -1.0f : 1.0f) * (0.12f + 0.3f * rand01());  // drifting, changing in seconds
        w[4] = 2.0f * kPi * rand01();
    }
}

float Party::rand01() {
    rng_ = mix64(rng_);
    return float(double(rng_ >> 11) * (1.0 / 9007199254740992.0));
}

void Party::dropConfetti(int n) {
    if (n <= 0) n = kConfettiDrop;
    confettiQueue_ = std::min(kMaxConfetti, confettiQueue_ + n);
    confettiRate_ = double(confettiQueue_) / 1.5;
}

void Party::dropBalloons(int n) {
    if (n <= 0) n = kBalloonDrop;
    balloonQueue_ = std::min(kMaxBalloons, balloonQueue_ + n);
    balloonRate_ = double(balloonQueue_) / 1.6;
}

void Party::clear() {
    confettiQueue_ = balloonQueue_ = 0;
    for (Confetto& c : confetti_)
        if (c.gone < 0) {
            c.gone = 0;
            c.wait = 0.9f * rand01();
        }
    for (Balloon& b : balloons_)
        if (b.pop < 0) {
            b.pop = 0;
            b.wait = 1.0f * rand01();
        }
}

void Party::floorPoint(const Stage& st, float in, float& x, float& z, float depth) {
    const float z0 = st.wallZ + in, z1 = std::max(z0 + 0.1f, st.floorFront - in);
    if (depth >= 0.0f) {
        z = z0 + (z1 - z0) * std::min(depth, 1.0f);
        const float w = std::max(0.0f, st.floorHalfWidthAt(z) - in);
        x = (2.0f * rand01() - 1.0f) * w;
        return;
    }
    const float wMax = std::max(st.floorHalfWidthAt(z0), st.floorHalfWidthAt(z1)) - in;
    // Rejection: a point in the box, kept when it is inside the floor's width at its depth (a few tries; the box is
    // at most a little wider than the floor anywhere).
    for (int tries = 0; tries < 8; ++tries) {
        z = z0 + (z1 - z0) * rand01();
        x = (2.0f * rand01() - 1.0f) * wMax;
        if (std::fabs(x) <= st.floorHalfWidthAt(z) - in) return;
    }
    x = std::clamp(x, -(st.floorHalfWidthAt(z) - in), st.floorHalfWidthAt(z) - in);
}

void Party::spawnConfetto(const Stage& st) {
    Confetto c;
    float x = 0, z = 0;
    floorPoint(st, 0.01f, x, z);
    // From just above the frame's top edge there (so a bit under it lands where it started, give or take a flutter).
    c.p = {x, st.ceilingAt(z) + 0.05f + 0.6f * rand01(), z};
    c.v = {0.0f, -0.25f, 0.0f};
    c.f = turned(turned(Frame{}, {0, 1, 0}, 2 * kPi * rand01()), dance::normalize({rand01() - 0.5f, 0.2f, rand01() - 0.5f}),
                 kPi * rand01());
    c.axis = dance::normalize({rand01() - 0.5f, rand01() - 0.5f, rand01() - 0.5f}, {1, 0, 0});
    c.spin = (rand01() < 0.5f ? -1.0f : 1.0f) * (5.0f + 7.0f * rand01());
    c.flutter = 2 * kPi * rand01();
    c.len = 0.03f + 0.015f * rand01();
    c.wid = 0.014f + 0.006f * rand01();
    c.metal = rand01() < 0.2f;
    c.color = c.metal ? kMetal[std::size_t(rand01() * 3) % 3] : kPaper[std::size_t(rand01() * 8) % 8];
    // Over the cap: the oldest still here shrink away.
    if (confettiHere_ >= kMaxConfetti)
        for (Confetto& o : confetti_)
            if (o.gone < 0) {
                o.gone = 0;
                --confettiHere_;
                break;
            }
    if (int(confetti_.size()) < kMaxConfetti + 64) {
        confetti_.push_back(c);
        ++confettiHere_;
    }
}

void Party::spawnBalloon(const Stage& st) {
    Balloon b;
    float x = 0, z = 0;
    balloonDepth_ = std::fmod(balloonDepth_ + 0.6180339887, 1.0);
    floorPoint(st, 0.12f, x, z, float(std::fmod(balloonDepth_ + 0.08 * (rand01() - 0.5) + 1.0, 1.0)));
    b.p = {x, st.ceilingAt(z) + 0.15f + 0.8f * rand01(), z};
    b.v = {0.05f * (rand01() - 0.5f), -0.15f, 0.05f * (rand01() - 0.5f)};
    b.f = turned(Frame{}, dance::normalize({rand01() - 0.5f, 0.0f, rand01() - 0.5f}, {1, 0, 0}), 0.5f * (rand01() - 0.5f));
    b.w = {0.6f * (rand01() - 0.5f), 0.6f * (rand01() - 0.5f), 0.6f * (rand01() - 0.5f)};
    b.r = 0.105f + 0.03f * rand01();
    b.metal = rand01() < 0.15f;
    b.color = b.metal ? kMetal[std::size_t(rand01() * 2) % 2] : kLatex[std::size_t(rand01() * 8) % 8];
    if (balloonsHere_ >= kMaxBalloons)
        for (Balloon& o : balloons_)
            if (o.pop < 0) {
                o.pop = 0;
                --balloonsHere_;
                break;
            }
    if (int(balloons_.size()) < kMaxBalloons + 8) {
        balloons_.push_back(b);
        ++balloonsHere_;
    }
}

void Party::placeBalloon(V3 p, V3 v, float r) {
    Balloon b;
    b.p = p;
    b.v = v;
    b.r = r;
    b.color = kLatex[0];
    balloons_.push_back(b);
}

void Party::placeConfetto(V3 p, bool metal) {
    Confetto c;
    c.p = p;
    c.v = {0.0f, -0.25f, 0.0f};
    c.f = turned(Frame{}, dance::normalize({rand01() - 0.5f, 0.2f, rand01() - 0.5f}), kPi * rand01());
    c.axis = dance::normalize({rand01() - 0.5f, rand01() - 0.5f, rand01() - 0.5f}, {1, 0, 0});
    c.spin = 6.0f;
    c.flutter = 2 * kPi * rand01();
    c.metal = metal;
    c.color = metal ? kMetal[0] : kPaper[0];
    confetti_.push_back(c);
}

void Party::release(const Stage& st, double dt) {
    if (confettiQueue_ > 0 || balloonQueue_ > 0) {
        confettiHere_ = balloonsHere_ = 0;
        for (const Confetto& o : confetti_) confettiHere_ += o.gone < 0;
        for (const Balloon& o : balloons_) balloonsHere_ += o.pop < 0;
    }
    if (confettiQueue_ > 0) {
        confettiCarry_ += confettiRate_ * dt;
        while (confettiCarry_ >= 1.0 && confettiQueue_ > 0) {
            spawnConfetto(st);
            confettiCarry_ -= 1.0;
            --confettiQueue_;
        }
    } else {
        confettiCarry_ = 0;
    }
    if (balloonQueue_ > 0) {
        balloonCarry_ += balloonRate_ * dt;
        while (balloonCarry_ >= 1.0 && balloonQueue_ > 0) {
            spawnBalloon(st);
            balloonCarry_ -= 1.0;
            --balloonQueue_;
        }
    } else {
        balloonCarry_ = 0;
    }
}

void Party::flyConfetti(const Stage& st, double hd) {
    const float h = float(hd);
    for (Confetto& c : confetti_) {
        c.age += h;
        if (c.gone >= 0) {
            if (c.wait > 0) c.wait -= h;
            else c.gone += h;
        }
        if (c.landed) continue;
        // Falls at a slow terminal speed, slower while its face meets the air; flutters sideways as it tumbles.
        const float face = std::fabs(c.f.z.y);
        const float fall = 0.2f + 0.28f * (1.0f - face);
        c.flutter += h * 3.0f;
        const V3 target{0.12f * std::sin(c.flutter) * face, -fall, 0.08f * std::cos(1.3f * c.flutter) * face};
        const float k = 1.0f - std::exp(-h / 0.3f);
        c.v = c.v + (target - c.v) * k;
        c.p = c.p + c.v * h;
        c.f = turned(c.f, c.axis, c.spin * h);
        if (c.p.y <= 0.002f) {
            // Down: flat on the floor, turned at random.
            c.landed = true;
            c.p.y = 0.0015f;
            c.v = {0, 0, 0};
            const float a = std::atan2(c.f.y.x, c.f.y.z) + 0.3f * (rand01() - 0.5f);
            c.f.z = {0, 1, 0};
            c.f.y = {std::sin(a), 0, std::cos(a)};
            c.f.x = dance::cross(c.f.y, c.f.z);
        }
        (void)st;
    }
    confetti_.erase(std::remove_if(confetti_.begin(), confetti_.end(),
                                   [](const Confetto& c) {
                                       return c.gone > 1.2f || !std::isfinite(c.p.x) || !std::isfinite(c.p.y) ||
                                              c.p.y < -1.0f || c.age > 3600.0f * 4;
                                   }),
                    confetti_.end());
}

float Party::offFloor(const Stage& st, const Balloon& b) {
    const float x = std::fabs(b.p.x) - (st.floorHalfWidthAt(b.p.z) * 0.98f - b.r);
    const float z = b.p.z - (st.floorFront + 0.05f);
    return std::max(x, z);
}

V3 Party::breeze(float x, float z) const {
    // A light, swirly breeze (Peter 2026-11-30: "more swirly and random... still doesn't need to be strong"): curl
    // noise. A stream function psi(x, z, t), a sum of seeded plane waves in different directions drifting at their own
    // speeds; the wind is its curl (d psi / dz, -d psi / dx), so it has no sources or sinks: eddies a dancer or two
    // across that drift and change over seconds, neighboring balloons going different ways and circling round rather
    // than all one way into a pile. About .075 stage units a second squared on a resting balloon (rarely over .18):
    // with the floor's friction and the air's drag, a drift of two or three centimeters a second.
    const float t = float(breezeTime_);
    float wx = 0.0f, wz = 0.0f;
    for (const auto& w : breezeWave_) {
        // d psi along the wave's direction: A k cos(k (d . p) + omega t + phase), A k = .045 (Peter 2026-11-30: "just
        // a bit stronger"; was .03).
        const float c = 0.045f * std::cos(w[2] * (w[0] * x + w[1] * z) + w[3] * t + w[4]);
        wx += c * w[1];   // d psi / dz
        wz -= c * w[0];   // -d psi / dx
    }
    return {wx, 0.0f, wz};
}

void Party::flyBalloons(const Stage& st, double hd) {
    const float h = float(hd);
    breezeTime_ += hd;
    // The dancers' part of the floor: where a gust takes a balloon back to.
    const float homeZ = 0.5f * (st.zBack + st.zFront);
    // The floor that shows and kBalloonOffFloor round it (the wall at the back): kicked out there, a balloon is off the
    // picture until a gust brings it back.
    const float zMin = st.wallZ + 0.02f, zMax = std::max(zMin + 0.2f, st.floorFront + 0.05f) + kBalloonOffFloor;
    for (Balloon& b : balloons_) {
        b.age += h;
        if (b.pop >= 0) {
            if (b.wait > 0) b.wait -= h;
            else b.pop += h;
            continue;
        }
        // The breeze (half as much in the air: it falls through it), and a gust back in from an edge.
        {
            const bool down = b.p.y < b.r + groundAt(b.p.x, b.p.z) + 0.03f;
            const V3 w = breeze(b.p.x, b.p.z) * (down ? 1.0f : 0.5f);
            b.v.x += w.x * h;
            b.v.z += w.z * h;
            // ... and a gentle pull in from the sides and from the front and back (Peter 2026-11-30: "somewhat towards
            // the center left/right and towards the center front/back", not to one point): each way on its own, none in
            // the middle 45 % of the floor that shows that way, growing to .025 a second squared at its edge, so they
            // spread over the middle of the floor, still swirled about.
            if (down) {
                auto pull = [](float off, float half) {  // towards 0 from `off`, the floor `half` wide that way
                    const float free = 0.45f * half, d = std::fabs(off) - free;
                    if (d <= 0.0f || !(half > 0.0f)) return 0.0f;
                    return (off > 0.0f ? -1.0f : 1.0f) * 0.025f * std::min(1.0f, d / (half - free));
                };
                const float midZ = 0.5f * (st.wallZ + st.floorFront), halfZ = 0.5f * (st.floorFront - st.wallZ);
                b.v.x += pull(b.p.x, st.floorHalfWidthAt(b.p.z)) * h;
                b.v.z += pull(b.p.z - midZ, halfZ) * h;
            }
            // Kicked off the floor: now and then (once in 8 s or so) a gust, back on towards the dancers (somewhere
            // across their part of the floor), for 3-5 s.
            if (b.gust <= 0.0f && down && offFloor(st, b) > 0.0f && rand01() < 0.12f * h) {
                const float tx = (rand01() - 0.5f) * st.halfWidth, tz = homeZ + (rand01() - 0.5f) * 0.4f;
                const float dx = tx - b.p.x, dz = tz - b.p.z, dl = std::sqrt(dx * dx + dz * dz);
                if (dl > 0.2f) {
                    b.gust = 3.0f + 2.0f * rand01();
                    b.gustAge = 0;
                    b.gustX = dx / dl;
                    b.gustZ = dz / dl;
                    ++gusts_;
                }
            }
            if (b.gust > 0.0f) {
                const float env = std::min(1.0f, b.gustAge / 0.7f) * std::min(1.0f, b.gust / 0.7f);
                b.v.x += b.gustX * 0.45f * env * h;
                b.v.z += b.gustZ * 0.45f * env * h;
                b.gust -= h;
                b.gustAge += h;
            }
        }
        // Air-filled: a little gravity against a lot of drag (terminal speed about .45 stage units a second).
        b.v.y -= 0.9f * h;
        b.v = b.v * std::exp(-2.0f * h);
        b.p = b.p + b.v * h;
        // The floor (or deep snow on it): a bounce, and it rolls.
        const float ground = groundAt(b.p.x, b.p.z);
        if (b.p.y < b.r + ground) {
            b.p.y = b.r + ground;
            if (b.v.y < 0) b.v.y = -b.v.y * 0.55f;
            b.v.x *= std::exp(-0.8f * h);
            b.v.z *= std::exp(-0.8f * h);
            const V3 roll = dance::cross({0, 1, 0}, {b.v.x, 0, b.v.z}) * (1.0f / b.r);
            b.w = b.w + (roll - b.w) * (1.0f - std::exp(-8.0f * h));
        }
        // The floor's area: soft walls.
        const float hw = st.floorHalfWidthAt(b.p.z) * 0.98f - b.r + kBalloonOffFloor;
        if (b.p.x < -hw) {
            b.p.x = -hw;
            if (b.v.x < 0) b.v.x = -b.v.x * 0.5f;
        }
        if (b.p.x > hw) {
            b.p.x = hw;
            if (b.v.x > 0) b.v.x = -b.v.x * 0.5f;
        }
        if (b.p.z < zMin + b.r) {  // (against the wall)
            b.p.z = zMin + b.r;
            if (b.v.z < 0) b.v.z = -b.v.z * 0.5f;
        }
        if (b.p.z > zMax) {
            b.p.z = zMax;
            if (b.v.z > 0) b.v.z = -b.v.z * 0.5f;
        }
        // Turning: slows in the air, a slow pull back to knot-down.
        b.w = b.w * std::exp(-0.6f * h);
        const V3 up = dance::cross(b.f.y, {0, 1, 0});
        b.w = b.w + up * (1.2f * h);
        const float wl = dance::length(b.w);
        if (wl > 1e-5f) b.f = turned(b.f, b.w * (1.0f / wl), wl * h);
        // Speed limit.
        const float sp = dance::length(b.v);
        if (sp > 4.0f) b.v = b.v * (4.0f / sp);
    }
    // Balloons against each other.
    for (std::size_t i = 0; i < balloons_.size(); ++i)
        for (std::size_t j = i + 1; j < balloons_.size(); ++j) {
            Balloon &a = balloons_[i], &b = balloons_[j];
            if (a.pop >= 0 || b.pop >= 0) continue;
            V3 d = b.p - a.p;
            const float dl = dance::length(d), R = a.r + b.r;
            if (dl >= R || dl < 1e-6f) continue;
            const V3 n = d * (1.0f / dl);
            const float pen = R - dl;
            a.p = a.p - n * (0.5f * pen);
            b.p = b.p + n * (0.5f * pen);
            const float vn = dot(b.v - a.v, n);
            if (vn < 0) {
                a.v = a.v + n * (0.8f * vn);
                b.v = b.v - n * (0.8f * vn);
            }
        }
    balloons_.erase(std::remove_if(balloons_.begin(), balloons_.end(),
                                   [](const Balloon& b) {
                                       return b.pop > 0.12f || !std::isfinite(b.p.x) || !std::isfinite(b.p.y);
                                   }),
                    balloons_.end());
}

void Party::touchDancers(const Stage& st, const BodyOut* bodies, int bodyCount, double dt) {
    (void)st;
    const float inv = dt > 1e-4 ? float(1.0 / dt) : 0.0f;
    if (int(prevParts_.size()) < bodyCount) prevParts_.resize(std::size_t(bodyCount));
    if (int(prevFeet_.size()) < bodyCount) prevFeet_.resize(std::size_t(bodyCount));
    for (int k = 0; k < bodyCount; ++k) {
        const BodyOut& body = bodies[k];
        auto& prev = prevParts_[std::size_t(k)];
        const bool track = prev.size() == body.parts.size() && inv > 0;
        if (body.parts.empty()) {
            prev.clear();
            continue;
        }
        // Balloons: every part is a capsule; a balloon inside one is pushed out and takes the part's speed there.
        for (Balloon& b : balloons_) {
            if (b.pop >= 0) continue;
            const float dx = b.p.x - body.rootFloor.x, dz = b.p.z - body.rootFloor.z;
            if (dx * dx + dz * dz > 0.6f * 0.6f || b.p.y - b.r > body.headTop + 0.1f) continue;
            for (std::size_t i = 0; i < body.parts.size(); ++i) {
                const BodyPart& part = body.parts[i];
                const V3 a = part.frame.o, e = part.frame.o + part.frame.y * part.len;
                const float pr = std::max(part.r0, part.r1) * std::max(part.scaleX, part.scaleZ);
                float t;
                const V3 q = closestOnSegment(a, e, b.p, t);
                V3 d = b.p - q;
                const float dl = dance::length(d), R = b.r + pr;
                if (dl >= R) continue;
                const V3 n = dl > 1e-6f ? d * (1.0f / dl) : V3{0, 1, 0};
                b.p = q + n * R;
                V3 vq{0, 0, 0};
                if (track) {
                    const V3 va = (a - prev[i][0]) * inv, ve = (e - prev[i][1]) * inv;
                    vq = va + (ve - va) * t;
                    const float vl = dance::length(vq);
                    if (vl > 6.0f) vq = vq * (6.0f / vl);
                }
                const V3 rel = b.v - vq;
                const float vn = dot(rel, n);
                if (vn < 0) {
                    b.v = b.v - n * (1.6f * vn);  // bounce (restitution .6)
                    // A glancing touch drags it along a little, and sets it spinning.
                    const V3 tang = rel - n * vn;
                    b.v = b.v - tang * 0.25f;
                    b.w = b.w + dance::cross(n, tang) * (-2.0f / b.r);
                    if (-vn > 0.3f) ++hits_;
                }
            }
        }
        // Confetti on the floor: a foot shuffling through kicks it up.
        if (track && k < int(prevFeet_.size()))
            for (int s = 0; s < 2; ++s) {
                const V3 ft = body.feet[s];
                const V3 fv = (ft - prevFeet_[std::size_t(k)][std::size_t(s)]) * inv;
                const float speed = std::sqrt(fv.x * fv.x + fv.z * fv.z);
                if (ft.y > 0.1f || speed < 0.35f || speed > 8.0f) continue;
                for (Confetto& c : confetti_) {
                    if (!c.landed || c.gone >= 0) continue;
                    const float dx = c.p.x - ft.x, dz = c.p.z - ft.z;
                    if (dx * dx + dz * dz > 0.07f * 0.07f) continue;
                    c.landed = false;
                    c.p.y = 0.01f;
                    c.v = {fv.x * 0.6f + 0.3f * (rand01() - 0.5f), 0.5f + 0.6f * rand01(), fv.z * 0.6f + 0.3f * (rand01() - 0.5f)};
                    c.axis = dance::normalize({rand01() - 0.5f, rand01() - 0.5f, rand01() - 0.5f}, {1, 0, 0});
                    c.spin = (rand01() < 0.5f ? -1.0f : 1.0f) * (8.0f + 8.0f * rand01());
                    ++kicks_;
                }
            }
        prev.resize(body.parts.size());
        for (std::size_t i = 0; i < body.parts.size(); ++i)
            prev[i] = {body.parts[i].frame.o, body.parts[i].frame.o + body.parts[i].frame.y * body.parts[i].len};
        prevFeet_[std::size_t(k)] = {body.feet[0], body.feet[1]};
    }
    for (int k = bodyCount; k < int(prevParts_.size()); ++k) prevParts_[std::size_t(k)].clear();
}

void Party::touchRig(double hd) {
    if (!rig_ || rig_->empty()) return;
    const stagefx::RigCollider& R = *rig_;
    const float h = float(hd);
    // Balloons: pushed out of the rig, bouncing off it (restitution .5) at its own speed there (the moving truss pushes
    // a balloon it meets: down, aside, or up as it rises); touching it they roll with it (friction), so one on top comes
    // to rest and rides along until it tips off an edge.
    for (Balloon& b : balloons_) {
        if (b.pop >= 0) continue;
        const float r = b.r * 1.05f;  // (as drawn: a little long along its axis)
        if (!R.near(b.p, r)) continue;
        V3 n;
        float d = R.distance(b.p, n, r + 0.02f);
        if (d >= r) continue;
        for (int it = 0; it < 4 && d < r; ++it) {  // (out of one shape and maybe into the next: again)
            b.p = b.p + n * (r - d);
            V3 m;
            d = R.distance(b.p, m, r + 0.02f);
            if (d < r) n = m;
        }
        const V3 vq = R.velocityAt(b.p - n * r);
        const V3 rel = b.v - vq;
        const float vn = dot(rel, n);
        if (vn < 0.0f) {
            b.v = b.v - n * (1.5f * vn);
            if (-vn > 0.25f) ++rigHits_;
        }
        if (h > 0.0f) {
            const V3 rel2 = b.v - vq;
            const V3 tang = rel2 - n * dot(rel2, n);
            if (n.y > 0.95f && dance::length(tang) < 0.06f) {
                // Resting on a top (rubber on aluminum: it grips on the rig's slight rake, about 7 degrees, and rides
                // along; past the edge the surface turns away under it and it rolls off).
                b.v = b.v - tang;
            } else {
                b.v = b.v - tang * (1.0f - std::exp(-5.0f * h));
                b.w = b.w + dance::cross(n, tang) * (-1.5f * h / b.r);
            }
        }
    }
    // (Confetti passes through it: Peter 2026-12-11, "confetti getting stuck on the truss isn't realistic because it
    // hangs off the side unnaturally. I think just go back to letting confetti pass through the truss".)
}

void Party::step(double dt, const Stage& stage, const BodyOut* bodies, int bodyCount) {
    if (!std::isfinite(dt) || dt <= 0) return;
    dt = std::min(dt, 0.25);
    release(stage, dt);
    carry_ += dt;
    int n = 0;
    while (carry_ >= kSubstep && n < 30) {
        flyConfetti(stage, kSubstep);
        flyBalloons(stage, kSubstep);
        touchRig(kSubstep);
        carry_ -= kSubstep;
        ++n;
    }
    if (n == 30) carry_ = 0;
    // Snow on the balloons: building up on one lying still, off one rolling, spinning or knocked about.
    for (Balloon& b : balloons_) {
        if (snowRate_ > 0.0f) {
            const float still = std::clamp(1.0f - dance::length(b.v) / 0.5f, 0.0f, 1.0f);
            b.snow = std::min(1.0f, b.snow + snowRate_ * float(dt) * still);
        } else {
            b.snow = std::max(0.0f, b.snow + snowRate_ * float(dt));
        }
        const float roll = dance::length(b.w) * b.r + dance::length(b.v);
        if (roll > 0.35f) b.snow *= std::exp(-float(dt) * 4.0f * (roll - 0.35f) / 0.35f);
    }
    if (bodies && bodyCount > 0) touchDancers(stage, bodies, bodyCount, dt);
    else prevParts_.clear();
    // (A dancer's push may have put a balloon into the rig: out again.)
    if (bodies && bodyCount > 0) touchRig(0.0);
}

void Party::blow(V3 from, float strength, double dt) {
    strength = std::clamp(strength, 0.0f, 1.0f);
    const float h = float(std::clamp(dt, 0.0, 0.25));
    if (strength <= 0.0f || h <= 0.0f) return;
    // The cone of air under it: wider further down.
    auto reach = [&](V3 p, V3& out) {
        const float below = from.y - p.y;
        if (below <= 0.0f) return 0.0f;
        const float r = 0.22f + 0.32f * below;
        const float dx = p.x - from.x, dz = p.z - from.z;
        const float d = std::sqrt(dx * dx + dz * dz);
        if (d >= r) return 0.0f;
        out = d > 1e-4f ? V3{dx / d, 0, dz / d} : V3{1, 0, 0};
        const float k = 1.0f - d / r;
        return strength * k * k;
    };
    for (Balloon& b : balloons_) {
        if (b.pop >= 0) continue;
        V3 o;
        const float f = reach(b.p, o);
        if (f <= 0.0f) continue;
        b.v = b.v + (V3{0, -2.6f, 0} + o * 1.8f) * (f * h);
    }
    for (Confetto& c : confetti_) {
        if (c.gone >= 0) continue;
        V3 o;
        const float f = reach(c.p, o);
        if (f <= 0.0f) continue;
        if (!c.landed) {
            c.v = c.v + (V3{0, -1.2f, 0} + o * 4.0f) * (f * h * 3.0f);
        } else if (rand01() < f * h * 1.4f) {
            // Lifted off the floor and blown out from under it.
            c.landed = false;
            c.p.y = 0.01f;
            c.v = {o.x * (0.6f + 0.8f * rand01()), 0.35f + 0.5f * rand01() * f, o.z * (0.6f + 0.8f * rand01())};
            c.axis = dance::normalize({rand01() - 0.5f, rand01() - 0.5f, rand01() - 0.5f}, {1, 0, 0});
            c.spin = (rand01() < 0.5f ? -1.0f : 1.0f) * (8.0f + 8.0f * rand01());
            ++blown_;
        }
    }
}

void Party::parts(std::vector<BodyPart>& out) const {
    for (const Confetto& c : confetti_) {
        const float s = c.gone < 0 ? 1.0f : std::max(0.0f, 1.0f - c.gone / 1.2f);
        if (s <= 0.02f) continue;
        BodyPart p;
        p.frame = c.f;
        p.len = c.len * s;
        p.r0 = p.r1 = 0.5f * c.wid * s;
        p.frame.o = c.p - c.f.y * (0.5f * p.len);
        p.scaleZ = 0.12f;  // a flat strip, its face along local z
        p.color0 = p.color1 = c.color;
        p.fabric[0] = p.fabric[1] = c.metal ? 1 : 0;
        p.outline = false;
        out.push_back(p);
    }
    for (const Balloon& b : balloons_) {
        // Popping: swells a touch, then it's gone.
        const float s = b.pop < 0 || b.wait > 0 ? 1.0f : 1.0f + 1.5f * b.pop;
        if (b.pop > 0.08f) continue;
        // One smooth surface: a sphere stretched a little along its axis (a single part, so no seams), and the tied
        // neck under it: pinched where it meets the balloon, a little rolled ring at the end.
        BodyPart p;
        p.frame = b.f;
        const float r = b.r * s;
        p.len = 0.0f;
        p.r0 = p.r1 = 1.08f * r;  // along the axis
        p.scaleX = p.scaleZ = 0.92f;  // across it (x 1.08: about r)
        p.frame.o = b.p;
        p.color0 = p.color1 = b.color;
        p.fabric[0] = p.fabric[1] = b.metal ? 1 : 5;  // foil, or glossy latex
        out.push_back(p);
        BodyPart knot;
        knot.frame = b.f;
        knot.len = 0.016f * s;
        knot.frame.o = b.p - b.f.y * (1.08f * r + knot.len - 0.004f);
        knot.r0 = 0.011f * s;  // the ring
        knot.r1 = 0.005f * s;  // the pinch
        knot.color0 = knot.color1 = b.color;
        knot.fabric[0] = knot.fabric[1] = b.metal ? 1 : 5;
        knot.outline = false;
        out.push_back(knot);
        if (b.snow > 0.02f && s <= 1.0f) {
            // Snow on top (whichever way the balloon is turned): a cap of its round top, raised a little.
            const float k = b.snow;
            const float ext = r * std::sqrt(1.08f * 1.08f * b.f.y.y * b.f.y.y +
                                             0.92f * 0.92f * (b.f.x.y * b.f.x.y + b.f.z.y * b.f.z.y));  // its top, how high
            BodyPart cap;
            cap.frame = dance::frameAlong(b.p + V3{0, 0.004f + 0.035f * k * r / 0.12f, 0}, {0, 1, 0}, {1, 0, 0});
            cap.r0 = cap.r1 = ext;
            cap.clip = {0.0f, -1.0f, 0.0f, -cap.r0 * std::cos(0.45f + 0.4f * k)};
            cap.color0 = cap.color1 = {0.95f, 0.97f, 1.0f};
            cap.fabric[0] = cap.fabric[1] = 8;  // (the stage shader's snow: engine::snow::kSnowFabric)
            out.push_back(cap);
        }
    }
}

void Party::shadows(std::vector<std::array<float, 4>>& out) const {
    for (const Balloon& b : balloons_) {
        if (b.pop >= 0 && b.wait <= 0) continue;
        const float h = std::max(0.0f, b.p.y - b.r);
        out.push_back({b.p.x, b.p.z, b.r * 1.1f + 0.15f * h, 0.7f * std::clamp(1.0f - h / 2.0f, 0.0f, 1.0f)});
    }
}

}  // namespace reforce::engine::party
