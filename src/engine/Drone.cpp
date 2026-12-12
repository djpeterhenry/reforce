// reforce extension: the camera drone over the dance floor (engine/Drone.hpp).
#include "engine/Drone.hpp"

#include <algorithm>
#include <cmath>

namespace reforce::engine::drone {

using dance::BodyOut;
using dance::BodyPart;
using dance::Frame;
using dance::V3;

namespace {

constexpr float kPi = 3.14159265f;

float smooth(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

std::uint64_t mix64(std::uint64_t z) {
    z += 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

// The heights it flies at: over the heads (a dancer is about 1 tall, arms up about 1.25), and high.
float lowY() { return 1.6f; }
float highY(const Stage& st) { return std::clamp(st.ceiling * 0.82f, lowY() + 0.45f, 2.7f); }

// Forward never points back at the audience (the room behind the stage camera is not built): z at most this.
constexpr float kMaxForwardZ = 0.2f;

V3 limitForward(V3 f) {
    f = dance::normalize(f, {0, -0.3f, -1});
    if (f.z > kMaxForwardZ) {
        const float h = std::sqrt(std::max(0.0f, 1.0f - kMaxForwardZ * kMaxForwardZ));
        const float sx = std::sqrt(f.x * f.x + f.y * f.y);
        if (sx > 1e-4f) f = {f.x / sx * h, f.y / sx * h, kMaxForwardZ};
        else f = {0, -h, kMaxForwardZ};
    }
    return f;
}

// Turns unit vector a towards unit vector b by at most fraction k (normalized lerp).
V3 turnTowards(V3 a, V3 b, float k) { return dance::normalize(a + (b - a) * std::clamp(k, 0.0f, 1.0f), b); }

}  // namespace

float Stage::halfWidthAt(float z) const {
    const float e = std::max(eyeZ, 0.1f);
    return halfWidth * std::max(0.5f, (e - z) / e);
}

const char* shotName(Shot s) {
    switch (s) {
    case Shot::Overhead: return "overhead";
    case Shot::FlyThrough: return "fly-through";
    case Shot::Orbit: return "orbit";
    case Shot::Reveal: return "reveal";
    case Shot::Follow: return "follow";
    }
    return "?";
}

Drone::Drone(std::uint64_t seed) : rng_(mix64(seed ^ 0x64726f6e65ull)) {}

float Drone::rand01() {
    rng_ = mix64(rng_);
    return float(rng_ >> 40) / float(1ull << 24);
}

void Drone::set(bool on) {
    if (on == want_) return;
    want_ = on;
    if (on) {
        if (phase_ == Phase::Gone) {
            phase_ = Phase::Arriving;
            phaseTime_ = 0;
            time_ = 0;
            started_ = false;  // placed off the frame on the first step
            feed_ = 0;
            following_ = false;
            glanceLeft_ = 0;
        } else {
            phase_ = Phase::Flying;  // turned back on while leaving: back to work
            phaseTime_ = 0;
        }
    } else if (phase_ != Phase::Gone) {
        phase_ = Phase::Leaving;
        phaseTime_ = 0;
    }
}

void Drone::setShot(Shot s) {
    shot_ = s;
    shotForced_ = true;
}

void Drone::aim(int follow, int glanceAt, const V3* glancePoint) {
    follow_ = follow;
    glanceAt_ = glanceAt;
    hasGlancePoint_ = glancePoint != nullptr;
    if (glancePoint) glancePoint_ = *glancePoint;
}

void Drone::glance(double seconds) {
    // Again while one runs: the camera is already there, so it stays turned (no dip back towards the shot).
    glanceTime_ = glanceLeft_ > 0 ? std::max(glanceTime_, 0.4) : 0.0;
    glanceLeft_ = std::max(0.0, seconds);
}

void Drone::pickShot(double beat, const Crowd& crowd, int bodyCount) {
    // Until the bar line 4 bars on from this bar's (3 to 4 bars from now).
    shotStart_ = beat;
    shotEnd_ = std::floor(beat / 4.0) * 4.0 + kShotBeats;
    if (!shotForced_) {
        Shot next = shot_;
        for (int tries = 0; tries < 16 && (next == shot_ || ((next == Shot::Follow || next == Shot::Reveal) && crowd.n == 0));
             ++tries)
            next = Shot(int(rand01() * kShots) % kShots);
        if (next == shot_ && started_) next = Shot((int(shot_) + 1) % kShots);
        shot_ = next;
    }
    shotForced_ = false;
    side_ = rand01() < 0.5f ? -1.0f : 1.0f;
    offset_ = rand01() * 2.0f - 1.0f;
    subject_ = bodyCount > 0 ? std::min(bodyCount - 1, int(rand01() * float(bodyCount))) : -1;
}

V3 Drone::keepClear(const Stage& st, V3 p) const {
    p.y = std::max(p.y, lowY());
    p.y = std::min(p.y, std::max(lowY() + 0.2f, st.ceiling + 0.2f));
    p.z = std::clamp(p.z, st.wallZ + 0.55f, st.floorFront + 2.4f);
    const float hw = st.halfWidthAt(p.z) * 1.15f;
    p.x = std::clamp(p.x, -hw, hw);
    // The laser projectors stand at the back over the heads (y 1.5 .. 1.9 at the wall): over them or in front.
    if (p.z < st.wallZ + 0.9f && p.y < 2.15f) p.z = st.wallZ + 0.9f;
    // The mirror ball and its cable: kept a ball's width and more away.
    if (st.ballRadius > 0.0f) {
        const V3 b = st.ball;
        const float clear = st.ballRadius + 0.38f;
        const float dx = p.x - b.x, dz = p.z - b.z;
        const float hd = std::sqrt(dx * dx + dz * dz);
        if (p.y > b.y - clear && hd < clear) {
            const float k = hd > 1e-3f ? clear / hd : 0.0f;
            p.x = hd > 1e-3f ? b.x + dx * k : b.x + clear;
            p.z = hd > 1e-3f ? b.z + dz * k : p.z;
        }
    }
    // Cables (the VIP sign's): kept as far from them as from the ball's cable (the drone's radius, about .24, and a
    // margin), from just under where they start.
    for (const Stage::Cable& c : st.cables) {
        constexpr float kClear = 0.4f;
        const float dx = p.x - c.x, dz = p.z - c.z;
        const float hd = std::sqrt(dx * dx + dz * dz);
        if (p.y > c.bottom - 0.25f && hd < kClear) {
            p.x = hd > 1e-3f ? c.x + dx * (kClear / hd) : c.x + kClear;
            p.z = hd > 1e-3f ? c.z + dz * (kClear / hd) : p.z;
        }
    }
    return p;
}

float Drone::rigGap(const Stage& st, V3 p, float ahead) const {
    if (!st.rig || st.rig->empty()) return 1e9f;
    const stagefx::RigCollider& R = *st.rig;
    // Where the rig will be: it moves as one body, up or down; its shape now and moved along its plan over the next
    // `ahead` seconds (sweepDy: it knows when it will start up, its speed would not), plus its sideways swing now.
    const V3 v = R.velocityAt(R.now.o);
    const V3 side{v.x, 0.0f, v.z};
    const float dy = ahead > 0.0f ? R.sweepDy * std::min(1.0f, ahead / stagefx::kRigSweepSeconds) : 0.0f;
    const int n = std::fabs(dy) > 0.01f || dance::length(side) * ahead > 0.01f ? 6 : 0;
    float g = 1e9f;
    for (int k = 0; k <= n; ++k) {
        V3 m;
        const float f = n ? float(k) / float(n) : 0.0f;
        g = std::min(g, R.distance(p - side * (ahead * f) - V3{0.0f, dy * f, 0.0f}, m, 2.0f));
    }
    return g;
}

V3 Drone::rigFree(const Stage& st, V3 g) {
    if (rigGap(st, g, kRigLookahead) >= kRigClearance) {
        rigLastSet_ = false;
        return g;
    }
    const stagefx::RigCollider& R = *st.rig;
    const float yMax = std::max(lowY() + 0.2f, st.ceiling + 0.2f);
    const float over = R.trussTop() + kRigClearance + 0.06f;
    V3 best = g;
    float bestCost = 1e9f;
    auto consider = [&](V3 c, float bias) {
        const V3 k = keepClear(st, c);
        if (dance::length(k - c) > 1e-3f) return;  // (out of the room)
        if (rigGap(st, c, kRigLookahead) < kRigClearance) return;
        float cost = dance::length(c - g) * bias;
        if (rigLastSet_) cost += 0.5f * dance::length(c - rigLast_);
        if (cost < bestCost) {
            bestCost = cost;
            best = c;
        }
    };
    // Over it (where there is room above it in the frame), straight up from the goal; or aside: rings round it, at its
    // height and a little higher.
    if (over <= yMax) consider({g.x, std::max(g.y, over), g.z}, 0.9f);
    for (float r : {0.15f, 0.3f, 0.45f, 0.6f, 0.8f, 1.0f, 1.3f, 1.7f, 2.2f}) {
        if (bestCost < 1e8f && r > dance::length(best - g) + 0.2f) break;  // (nothing further can be nearer)
        for (int a = 0; a < 16; ++a) {
            const float t = 2.0f * kPi * float(a) / 16.0f;
            for (float dy : {0.0f, 0.3f, -0.3f, -0.6f}) consider(g + V3{std::cos(t) * r, dy, std::sin(t) * r}, 1.0f);
        }
    }
    if (bestCost < 1e8f) {
        rigLast_ = best;
        rigLastSet_ = true;
    }
    return best;
}

V3 Drone::rigRoute(const Stage& st, V3 g, bool room) {
    if (!st.rig || st.rig->empty()) {
        rigLastSet_ = false;
        return g;
    }
    const stagefx::RigCollider& R = *st.rig;
    if (room) g = rigFree(st, g);
    const float path = kRigClearance * 0.9f;
    // (Crossing it now, or where its plan takes it in the next moments: half way and all the way along its sweep.)
    const V3 sweep{0.0f, R.sweepDy, 0.0f};
    auto blocked = [&](V3 a, V3 b) {
        if (R.blocked(a, b, path)) return true;
        if (std::fabs(R.sweepDy) < 0.01f) return false;
        return R.blocked(a - sweep * 0.5f, b - sweep * 0.5f, path) || R.blocked(a - sweep, b - sweep, path);
    };
    if (!blocked(p_, g)) return g;
    // The straight way crosses it: over it (up where it is first, then across), or round it (a waypoint to one side
    // of the way, from which the goal is in the clear).
    const float yMax = std::max(lowY() + 0.2f, st.ceiling + 0.2f);
    const float over = R.trussTop() + kRigClearance + 0.08f;
    auto ok = [&](V3 w) {
        return (!room || dance::length(keepClear(st, w) - w) < 1e-3f) &&
               rigGap(st, w, kRigLookahead) >= kRigClearance &&
               !blocked(p_, w);
    };
    const bool canOver = over <= yMax;
    const V3 across{g.x, std::max(g.y, over), g.z};
    if (canOver) {
        if (ok(across)) return across;
        if (p_.y < over - 0.05f) {
            const V3 up{p_.x, over, p_.z};
            if (ok(up)) return up;
        }
    }
    // Round it: a waypoint to one side of the way (at the height between, or over the truss among the chains), from
    // which the goal (or the way over to it) is clear; else one that at least gets nearer.
    const V3 to = canOver ? across : g;
    const V3 mid = (p_ + to) * 0.5f;
    V3 side = dance::cross(to - p_, {0, 1, 0});
    side.y = 0;
    side = dance::normalize(side, {1, 0, 0});
    const float heights[2] = {mid.y, canOver ? over : mid.y};
    for (int pass = 0; pass < 2; ++pass)
        for (float wy : heights)
            for (float k : {0.4f, 0.8f, 1.2f, 1.7f, 2.3f})
                for (float s : {1.0f, -1.0f}) {
                    V3 w = mid + side * (k * s);
                    w.y = wy;
                    if (!ok(w)) continue;
                    if (pass == 0 ? !blocked(w, to) : dance::length(w - to) < dance::length(p_ - to) - 0.15f)
                        return w;
                }
    // Nothing clear: hold a free spot near where it is.
    return room ? rigFree(st, p_) : p_;
}

V3 Drone::goal(const Stage& st, const Crowd& crowd, const BodyOut* bodies, int bodyCount, V3& look) const {
    const float u = float(std::clamp((beat_ - shotStart_) / std::max(1.0, shotEnd_ - shotStart_), 0.0, 1.0));
    const float hi = highY(st), lo = lowY();
    const BodyOut* who = subject_ >= 0 && subject_ < bodyCount && !bodies[subject_].parts.empty() ? &bodies[subject_]
                                                                                                   : nullptr;
    V3 g;
    switch (shot_) {
    case Shot::Overhead: {
        // A slow pass straight over the crowd, side to side, looking down (a little ahead, towards the wall).
        const float x0 = crowd.x0 - 0.5f, x1 = crowd.x1 + 0.5f;
        const float s = smooth(u * 1.1f - 0.05f);
        g = {side_ > 0 ? x0 + (x1 - x0) * s : x1 - (x1 - x0) * s, hi, crowd.cz + 0.15f * offset_};
        look = g + V3{0.15f * side_, -1.0f, -0.28f};
        // The lighting rig down: over its truss (between its chains: they hang over the ends), filming down through
        // the ring (Peter 2026-12-11: the 3D space physically plausible).
        if (st.rig && !st.rig->empty()) {
            const float over = st.rig->trussTop() + kRigClearance + 0.06f;
            if (over <= std::max(lo + 0.2f, st.ceiling + 0.2f)) g.y = std::max(g.y, over);
            look = g + V3{0.15f * side_, -1.0f, -0.28f};
        }
        break;
    }
    case Shot::FlyThrough: {
        // Low over the heads from the front towards the wall, pulling up over the back row at the end.
        const float s = smooth(u);
        const float z0 = st.floorFront + 1.7f, z1 = st.wallZ + 0.95f;
        const float x = crowd.cx + 0.45f * offset_ * (1.0f - s) + 0.15f * side_ * s;
        g = {x, lo + 0.05f + (hi - lo) * 0.75f * smooth((u - 0.65f) / 0.35f), z0 + (z1 - z0) * s};
        look = g + V3{0.0f, -0.36f - 0.25f * smooth((u - 0.6f) / 0.4f), -1.0f};
        // The lighting rig down (there is no room under its truss): in over the front of the truss, a dive down
        // through the ring into its opening, low over the heads in there, then the pull up all the way over the back
        // of the truss instead of into it.
        if (st.rig && !st.rig->empty()) {
            const float over = st.rig->trussTop() + kRigClearance + 0.06f;
            if (over <= std::max(lo + 0.2f, st.ceiling + 0.2f)) {
                // (The dive once past the front of the truss, wherever that is: the rectangle's front is further
                // back than the ring's.)
                const float front = st.rig->hi().z - kRigClearance;
                const float dive = smooth((front - g.z) / 0.4f), climb = smooth((u - 0.86f) / 0.14f);
                g.y = over + (lo + 0.05f - over) * dive * (1.0f - climb);
                look = g + V3{0.0f, -0.36f - 0.5f * (1.0f - dive) - 0.25f * climb, -1.0f};
            }
        }
        break;
    }
    case Shot::Orbit: {
        // An arc round the front of the crowd (never round the back: it would look at the audience), looking in.
        const V3 t{crowd.cx, 0.62f, crowd.cz};
        const float r = std::max(1.35f, 0.55f * (crowd.x1 - crowd.x0) + 0.9f);
        const float a = side_ * (-1.1f + 2.2f * smooth(u));
        g = {t.x + std::sin(a) * r, lo + 0.25f, t.z + std::cos(a) * r};
        look = t;
        break;
    }
    case Shot::Reveal: {
        // From close over one dancer, rising and pulling back to the whole floor and the wall.
        const V3 head = who ? who->headCenter : V3{crowd.cx, 0.85f, crowd.cz};
        const V3 a{head.x + 0.18f * side_, lo + 0.05f, head.z + 0.55f};
        const V3 b{crowd.cx * 0.5f, hi, st.floorFront + 1.9f};
        const float s = smooth((u - 0.12f) / 0.8f);
        g = dance::lerp(a, b, s);
        look = dance::lerp(head - V3{0, 0.2f, 0}, V3{crowd.cx * 0.6f, 0.55f, st.wallZ + 0.6f}, s);
        break;
    }
    case Shot::Follow: {
        // Hovering in front of one dancer and a little above, staying with them.
        const V3 head = who ? who->headCenter : V3{crowd.cx, 0.85f, crowd.cz};
        const float top = who ? who->headTop : 1.0f;
        if (following_) {
            // Held on them (aim: busting a move): a little higher and further back, on their middle, so floor work
            // (the head low, legs swinging wide) stays in the picture.
            const V3 root = who ? who->rootFloor : V3{crowd.cx, 0.0f, crowd.cz};
            g = {root.x + 0.4f * side_, std::max(lo + 0.15f, top + 0.75f), root.z + 1.25f};
            look = dance::lerp(root + V3{0, 0.3f, 0}, head, 0.5f);
            break;
        }
        g = {head.x + 0.3f * side_, std::max(lo, top + 0.5f), head.z + 0.95f};
        look = head - V3{0, 0.22f, 0};
        break;
    }
    }
    return g;
}

float Drone::wash() const {
    if (!active()) return 0.0f;
    return std::clamp(1.3f - 0.42f * p_.y, 0.15f, 0.8f);
}

void Drone::step(double dt, double beat, double beatsPerSecond, const Stage& st, const BodyOut* bodies, int bodyCount,
                 int crowdCount) {
    const int crowdN = crowdCount < 0 ? bodyCount : std::min(crowdCount, bodyCount);
    if (phase_ == Phase::Gone) return;
    dt = std::clamp(dt, 0.0, 0.25);
    (void)beatsPerSecond;
    time_ += dt;
    phaseTime_ += dt;
    beat_ = beat;
    // The crowd: where the dancers are.
    Crowd crowd;
    {
        float sx = 0, sz = 0;
        float x0 = 1e9f, x1 = -1e9f;
        for (int k = 0; k < crowdN; ++k) {
            if (bodies[k].parts.empty()) continue;
            const V3 r = bodies[k].rootFloor;
            sx += r.x;
            sz += r.z;
            x0 = std::min(x0, r.x);
            x1 = std::max(x1, r.x);
            ++crowd.n;
        }
        if (crowd.n > 0) {
            crowd.cx = sx / float(crowd.n);
            crowd.cz = sz / float(crowd.n);
            crowd.x0 = x0;
            crowd.x1 = x1;
        }
    }
    if (!started_) {
        // In from above one side of the frame.
        entrySide_ = rand01() < 0.5f ? -1.0f : 1.0f;
        p_ = {entrySide_ * st.halfWidthAt(-0.4f) * 1.25f, st.ceiling + 0.45f, -0.4f};
        v_ = {-entrySide_ * 0.6f, -0.2f, 0.0f};
        yaw_ = 0;
        camFwd_ = dance::normalize({-entrySide_ * 0.6f, -0.35f, -1.0f});
        started_ = true;
        pickShot(beat, crowd, crowdN);
    }
    // Following one dancer (aim): the follow shot on them, held while they are set; let go, a new shot at once.
    const bool canFollow = follow_ >= 0 && follow_ < bodyCount && !bodies[follow_].parts.empty();
    if (phase_ != Phase::Leaving && canFollow) {
        if (!following_ || subject_ != follow_) {
            following_ = true;
            side_ = rand01() < 0.5f ? -1.0f : 1.0f;
        }
        shot_ = Shot::Follow;
        subject_ = follow_;
        shotStart_ = beat;
        shotEnd_ = beat + kShotBeats;
        shotForced_ = false;  // (the follow comes first)
    } else if (following_) {
        following_ = false;
        if (phase_ != Phase::Leaving) pickShot(beat, crowd, crowdN);
    }
    if (phase_ != Phase::Leaving && (beat >= shotEnd_ || shotForced_)) pickShot(beat, crowd, crowdN);
    if (subject_ >= (following_ ? bodyCount : crowdN) || (subject_ >= 0 && bodies[subject_].parts.empty())) {
        subject_ = -1;
        for (int k = 0; k < crowdN; ++k)
            if (!bodies[k].parts.empty()) {
                subject_ = k;
                break;
            }
    }

    V3 look{0, 0.5f, st.wallZ};
    V3 g = goal(st, crowd, bodies, bodyCount, look);
    // A glance: the camera turns to that dancer and looks up with what rises over them, then back (eased in and out).
    if (glanceLeft_ > 0) {
        glanceTime_ += dt;
        glanceLeft_ = std::max(0.0, glanceLeft_ - dt);
    }
    glanceW_ = 0;
    const bool glanceBody = glanceAt_ >= 0 && glanceAt_ < bodyCount && !bodies[glanceAt_].parts.empty();
    if (glanceLeft_ > 0 && phase_ != Phase::Leaving && (glanceBody || hasGlancePoint_)) {
        glanceW_ = smooth(float(glanceTime_ / 0.4)) * smooth(float(glanceLeft_ / 0.7));
        // Both in the picture: aimed a little under the point (the heart), towards the sender's head under it, as
        // long as that still keeps the point in the top part of the picture (54 degrees high: about 20 above the
        // middle is safe); with no point, a little over their head.
        V3 at;
        if (hasGlancePoint_ && glanceBody) {
            const V3 head = bodies[glanceAt_].headCenter;
            const float dist = std::max(0.3f, dance::length(glancePoint_ - p_));
            const float room = std::tan(20.0f * kPi / 180.0f) * dist;  // how far under the point it may aim
            const V3 down = head - glancePoint_;
            const float dl = dance::length(down);
            at = dl > 1e-4f ? glancePoint_ + down * (std::min(dl * 0.5f, room) / dl) : glancePoint_;
        } else if (hasGlancePoint_) {
            at = glancePoint_;
        } else {
            at = bodies[glanceAt_].headCenter + V3{0, 0.12f + 0.2f * float(std::min(glanceTime_, 2.5)), 0};
        }
        look = dance::lerp(look, at, glanceW_);
        // ... and drifts over to a spot in front of it, a little above and to the shot's side (hearts drift
        // towards the audience: a turn alone would lose them behind it, where its camera never looks).
        const V3 subject = hasGlancePoint_ ? glancePoint_ : at;
        const V3 spot{subject.x + 0.45f * side_, subject.y + 0.25f, subject.z + 1.45f};
        g = dance::lerp(g, spot, 0.75f * glanceW_);
    }
    if (phase_ == Phase::Leaving) {
        // Up and out over the other side of the frame.
        g = {-entrySide_ * st.halfWidthAt(-0.6f) * 1.4f, st.ceiling + 1.0f, -0.6f};
        look = p_ + V3{-entrySide_ * 0.7f, -0.3f, -1.0f};
        g = rigRoute(st, g, false);  // (round the rig on the way out)
    } else {
        // A little hover wobble.
        const float t = float(time_);
        g = g + V3{0.035f * std::sin(t * 1.31f) + 0.015f * std::sin(t * 3.7f), 0.028f * std::sin(t * 1.73f + 1.0f),
                   0.03f * std::sin(t * 1.07f + 2.0f)};
        g = keepClear(st, g);
        // The lighting rig: to a free point near the goal, over or round it when the way crosses it.
        g = rigRoute(st, g, true);
    }

    // Flight: a spring towards the goal (slightly under damped: it lags and settles like a real one), in substeps.
    const float omega = phase_ == Phase::Arriving ? 1.9f : 2.3f;
    const float maxA = 5.5f;
    V3 aSum{0, 0, 0};
    const int subs = std::max(1, int(std::ceil(dt * 120.0)));
    const float h = float(dt) / float(subs);
    for (int i = 0; i < subs; ++i) {
        V3 a = (g - p_) * (omega * omega) - v_ * (1.7f * omega);
        const float al = dance::length(a);
        if (al > maxA) a = a * (maxA / al);
        v_ = v_ + a * h;
        p_ = p_ + v_ * h;
        if (phase_ != Phase::Leaving) {
            // Never into the ball or below the heads, even mid-swing.
            const V3 kept = keepClear(st, p_);
            if (dance::length(kept - p_) > 1e-5f) {
                const V3 n = dance::normalize(kept - p_);
                const float vn = dance::dot(v_, n);
                if (vn < 0) v_ = v_ - n * vn;
                p_ = kept;
            }
        }
        if (st.rig && !st.rig->empty()) {
            // Never nearer the rig than kRigMinGap (the plan keeps more: this only catches a swing or a surprise),
            // moving with it where it pushes (its own speed there); at the lowest it may fly, pushed aside.
            V3 n;
            const float d = st.rig->distance(p_, n, kRigMinGap + 0.05f);
            if (d < kRigMinGap) {
                ++rigPushes_;
                if (n.y < -0.3f && p_.y < lowY() + 0.08f) {
                    n.y = 0;
                    n = dance::normalize(n, {1, 0, 0});
                }
                for (int it = 0; it < 4; ++it) {
                    V3 m;
                    const float dd = st.rig->distance(p_, m, kRigMinGap + 0.05f);
                    if (dd >= kRigMinGap) break;
                    p_ = p_ + (it == 0 ? n : m) * (kRigMinGap - dd + 1e-3f);
                }
                const V3 vr = st.rig->velocityAt(p_);
                const float vn = dance::dot(v_ - vr, n);
                if (vn < 0) v_ = v_ - n * vn;
            }
            rigMinGap_ = std::min(rigMinGap_, st.rig->distance(p_, n, 2.0f));
        }
        aSum = aSum + a;
    }
    accel_ = aSum * (1.0f / float(subs));

    if (phase_ == Phase::Arriving && (phaseTime_ > 3.0 || dance::length(g - p_) < 0.25f)) {
        phase_ = Phase::Flying;
        phaseTime_ = 0;
    }
    if (phase_ == Phase::Leaving && (phaseTime_ > 5.0 || (p_.y > st.ceiling + 0.5f && feed_ <= 0.0f))) {
        phase_ = Phase::Gone;
        feed_ = 0;
        return;
    }

    // The picture in picture: on half a second after it sets off, off as it leaves.
    const float df = float(dt);
    if (phase_ == Phase::Leaving) feed_ = std::max(0.0f, feed_ - df / 0.45f);
    else if (time_ > 0.5) feed_ = std::min(1.0f, feed_ + df / 0.5f);

    // The gimbal: the camera turns smoothly towards where the shot looks.
    const V3 want = limitForward(look - p_);
    camFwd_ = limitForward(turnTowards(camFwd_, want, 1.0f - std::exp(-df * (3.2f + 3.0f * glanceW_))));

    // The body: tilted into its acceleration (thrust = acceleration + gravity, exaggerated), facing where it films.
    const V3 thrust = dance::normalize(accel_ + V3{0, 6.0f, 0});
    up_ = turnTowards(up_, thrust, 1.0f - std::exp(-df * 10.0f));
    const float wantYaw = std::atan2(camFwd_.x, -camFwd_.z);
    float dy = wantYaw - yaw_;
    while (dy > kPi) dy -= 2 * kPi;
    while (dy < -kPi) dy += 2 * kPi;
    yaw_ += dy * (1.0f - std::exp(-df * 2.5f));
    const V3 heading{std::sin(yaw_), 0, -std::cos(yaw_)};
    frame_.o = p_;
    frame_.y = up_;
    frame_.z = dance::normalize(heading - up_ * dance::dot(heading, up_), {0, 0, -1});
    frame_.x = dance::cross(frame_.y, frame_.z);

    rotor_ = std::fmod(rotor_ + df * 2.0f * kPi * 7.3f, 2.0f * kPi);
    strobe_ = float(beat - std::floor(beat)) < 0.09f ? 1.0f : 0.0f;
    rec_ = std::fmod(time_, 1.0) < 0.5 ? 1.0f : 0.0f;
}

View Drone::view() const {
    View v;
    // The lens: under the front of the body, a little out along where it looks.
    v.eye = frame_.o + (frame_.point({0.0f, -0.034f, 0.035f}) + camFwd_ * 0.03f - frame_.o) * kSize;
    v.forward = camFwd_;
    // Level horizon: the picture's right is horizontal (forward x world up). Looking down the shots keep a little
    // of the way towards the wall in it, so the top of the picture is towards the wall (straight down: +x).
    const V3 right = dance::normalize(V3{-camFwd_.z, 0.0f, camFwd_.x}, {1, 0, 0});
    v.up = dance::normalize(dance::cross(right, camFwd_));
    return v;
}

void Drone::parts(std::vector<BodyPart>& out) const {
    if (phase_ == Phase::Gone || !started_) return;
    const std::size_t first = out.size();
    const Frame& f = frame_;
    const dance::Rgb white{0.93f, 0.93f, 0.95f}, coral{1.0f, 0.42f, 0.3f}, dark{0.2f, 0.2f, 0.23f},
        prop{0.8f, 0.82f, 0.86f};
    auto part = [&](Frame fr, float len, float r0, float r1, dance::Rgb c) {
        BodyPart p;
        p.frame = fr;
        p.len = len;
        p.r0 = r0;
        p.r1 = r1;
        p.color0 = p.color1 = c;
        return p;
    };
    auto glow = [&](V3 at, float r, dance::Rgb c, bool on) {
        BodyPart p = part(dance::frameAlong(at, f.y, f.x), 0.0f, r, r, on ? c : dance::Rgb{c.r * 0.25f, c.g * 0.25f, c.b * 0.25f});
        if (on) p.fabric[0] = p.fabric[1] = 4;  // glows by itself
        p.outline = false;
        out.push_back(p);
    };
    // Body: a rounded white pod (flattened top to bottom), a coral canopy on top.
    {
        BodyPart b = part(dance::frameAlong(f.point({0, 0, -0.04f}), f.z, f.x), 0.08f, 0.046f, 0.05f, white);
        b.scaleX = 1.2f;
        b.scaleZ = 0.62f;
        out.push_back(b);
        BodyPart c = part(dance::frameAlong(f.point({0, 0.016f, -0.022f}), f.z, f.x), 0.05f, 0.036f, 0.034f, coral);
        c.scaleX = 1.15f;
        c.scaleZ = 0.6f;
        out.push_back(c);
    }
    // Arms, motors and props (the diagonals), the left front motor's light red, the right one's green.
    for (int k = 0; k < 4; ++k) {
        const float sx = (k & 1) ? -1.0f : 1.0f, sz = (k & 2) ? -1.0f : 1.0f;
        const V3 d = dance::normalize(f.x * sx + f.z * sz);
        BodyPart arm = part(dance::frameAlong(f.o + d * 0.035f, d, f.y), 0.085f, 0.013f, 0.011f, dark);
        out.push_back(arm);
        const V3 m = f.o + d * 0.125f;
        BodyPart motor = part(dance::frameAlong(m - f.y * 0.012f, f.y, f.x), 0.024f, 0.019f, 0.017f, coral);
        out.push_back(motor);
        const V3 hub = m + f.y * 0.022f;
        const float a = rotor_ * ((k == 0 || k == 3) ? 1.0f : -1.0f) + float(k) * 0.9f;
        const V3 bd = f.x * std::cos(a) + f.z * std::sin(a);
        BodyPart blade = part(dance::frameAlong(hub - bd * 0.058f, bd, f.y), 0.116f, 0.009f, 0.009f, prop);
        blade.scaleX = 0.25f;  // flat (local x is up)
        blade.outline = false;
        out.push_back(blade);
        if (sz > 0) glow(m + d * 0.022f - f.y * 0.004f, 0.009f, sx > 0 ? dance::Rgb{1.0f, 0.12f, 0.1f} : dance::Rgb{0.15f, 1.0f, 0.3f}, true);
    }
    // The white strobe at the back, on the beat; the little red recording light on top.
    glow(f.point({0, 0.012f, -0.088f}), 0.009f, {1.0f, 1.0f, 1.0f}, strobe_ > 0.5f);
    glow(f.point({0.018f, 0.034f, 0.02f}), 0.006f, {1.0f, 0.1f, 0.1f}, rec_ > 0.5f);
    // Skids.
    for (int s = 0; s < 2; ++s) {
        const float sx = s ? -1.0f : 1.0f;
        for (int e = 0; e < 2; ++e) {
            const float ez = e ? -0.025f : 0.025f;
            const V3 top = f.point({sx * 0.03f, -0.018f, ez});
            const V3 bot = f.point({sx * 0.042f, -0.05f, ez});
            BodyPart leg = part(dance::frameAlong(top, bot - top, f.z), dance::length(bot - top), 0.0055f, 0.0055f, dark);
            leg.outline = false;
            out.push_back(leg);
        }
        BodyPart skid = part(dance::frameAlong(f.point({sx * 0.042f, -0.05f, -0.04f}), f.z, f.x), 0.08f, 0.0065f, 0.0065f, dark);
        out.push_back(skid);
    }
    // The camera on its gimbal under the front, its lens on where it films.
    {
        const V3 g = f.point({0.0f, -0.034f, 0.035f});
        BodyPart ball = part(dance::frameAlong(g, f.y, f.x), 0.0f, 0.021f, 0.021f, {0.14f, 0.14f, 0.16f});
        out.push_back(ball);
        BodyPart lens = part(dance::frameAlong(g + camFwd_ * 0.008f, camFwd_, f.x), 0.012f, 0.014f, 0.012f, {0.06f, 0.08f, 0.16f});
        lens.fabric[0] = lens.fabric[1] = 1;  // glossy glass
        lens.outline = false;
        out.push_back(lens);
    }
    // Laid out at size 1 (about 0.36 across the props), then scaled about its center.
    for (std::size_t i = first; i < out.size(); ++i) {
        BodyPart& p = out[i];
        p.frame.o = f.o + (p.frame.o - f.o) * kSize;
        p.len *= kSize;
        p.r0 *= kSize;
        p.r1 *= kSize;
    }
}

}  // namespace reforce::engine::drone
