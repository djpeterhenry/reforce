// reforce extension: circus acrobatics (engine/Circus.hpp; docs/dancers-design.md "Circus tricks"): a tumbling pass
// across the front of the floor (the human pyramid was dropped 2026-12-19). The whole body turns as one (DancerRun::Stunt):
// the poses are the body's shape (a tuck, an arch, a star), the stunt turns it about the pelvis and sets its lowest
// point on the floor (or up in the air).
#include <algorithm>
#include <cmath>
#include <memory>

#include "engine/CircusAct.hpp"

namespace reforce::engine::circus {

namespace {

// A bow: bent forward from the hips, one arm across the waist, the other out to the side.
dance::DancePose bowPose(const dance::Skeleton& sk, float k) {
    dance::DancePose p = dance::restPose(sk);
    const float reach = sk.upperArm + sk.forearm, b = smooth(k);
    p.hipPitch = 0.45f * b;
    p.chestPitch = 0.25f * b;
    p.headPitch = 0.2f * b;
    p.handR = dance::lerp(p.handR, V3{0.02f, -0.22f, 0.12f}, b);
    p.handL = dance::lerp(p.handL, V3{sk.shoulderHalf + 0.6f * reach, sk.shoulderY - 0.2f * reach, -0.1f}, b);
    p.footR.z = -0.06f * b;
    p.mouth = 0.4f;
    return p;
}

// The salute before a pass (one arm up, chest out) and the stance after landing.
dance::DancePose salutePose(const dance::Skeleton& sk, double beat) {
    dance::DancePose p = tadaPose(sk, beat);
    p.footL = {sk.footHalf * 0.8f, 0, 0.02f};
    p.footR = {-sk.footHalf * 0.8f, 0, -0.02f};
    p.footYawL = p.footYawR = 0;
    return p;
}

// ---- the tumbling pass

// The tumbler's shapes (character space, the body frame facing +z), mixed from one to the next as the pass goes.
namespace shape {

void armsUp(const dance::Skeleton& sk, dance::DancePose& p) {
    // Straight overhead, by the ears (archPose's arms).
    const float arm = sk.upperArm + sk.forearm;
    p.handL = {sk.shoulderHalf + 0.12f * arm, sk.shoulderY + 0.95f * arm, -0.1f * arm};
    p.handR = {-sk.shoulderHalf - 0.12f * arm, sk.shoulderY + 0.95f * arm, -0.1f * arm};
    p.fist = 0;
}
void feetTogether(dance::DancePose& p, float z = 0) {
    p.footL = {0.06f, 0, z};
    p.footR = {-0.06f, 0, z};
    p.footYawL = p.footYawR = 0;
}
// Arms up, the feet as in the salute (so the turn to the lane moves no foot).
dance::DancePose ready(const dance::Skeleton& sk) {
    dance::DancePose p = dance::restPose(sk);
    armsUp(sk, p);
    p.footL = {sk.footHalf * 0.8f, 0, 0.02f};
    p.footR = {-sk.footHalf * 0.8f, 0, -0.02f};
    p.chestPitch = -0.08f;
    p.mouth = 0.3f;
    p.brow = 0.4f;
    return p;
}
// Down on the feet, the arms still up.
dance::DancePose landing(const dance::Skeleton& sk) {
    dance::DancePose p = dance::restPose(sk);
    armsUp(sk, p);
    feetTogether(p);
    p.hip.y = -0.03f;
    p.hipPitch = 0.1f;
    p.mouth = 0.3f;
    return p;
}
// Squatting to spring (or taking a landing): the knees bent by `deep`, the arms swung down and back (or forward).
dance::DancePose crouch(const dance::Skeleton& sk, float deep, bool armsForward = false) {
    dance::DancePose p = dance::restPose(sk);
    const float arm = sk.upperArm + sk.forearm;
    for (int side = 0; side < 2; ++side) {
        const float sx = side == 0 ? 1.0f : -1.0f;
        (side == 0 ? p.handL : p.handR) = armsForward ? V3{sx * (sk.shoulderHalf + 0.05f), sk.shoulderY + 0.1f * arm, 0.85f * arm}
                                                       : V3{sx * (sk.shoulderHalf + 0.03f), sk.shoulderY - 0.85f * arm, -0.4f * arm};
    }
    feetTogether(p);
    p.hip.y = -deep;
    p.hipPitch = 0.4f;
    p.chestPitch = 0.15f;
    p.mouth = 0.2f;
    p.fist = 0.3f;
    return p;
}
// Springing off: straight, the arms up, the toes pointing.
dance::DancePose takeoff(const dance::Skeleton& sk) {
    dance::DancePose p = dance::restPose(sk);
    armsUp(sk, p);
    feetTogether(p, -0.02f);
    p.hipPitch = -0.05f;
    p.chestPitch = -0.12f;
    p.headPitch = -0.2f;
    p.footPitchL = p.footPitchR = -0.4f;
    p.mouth = 0.3f;
    return p;
}
// A pike: folded at the hips, the legs straight, the hands reaching for the shins.
dance::DancePose pike(const dance::Skeleton& sk) {
    dance::DancePose p = dance::restPose(sk);
    const float arm = sk.upperArm + sk.forearm;
    p.handL = {sk.shoulderHalf - 0.02f, sk.shoulderY - 0.3f * arm, 0.8f * arm};
    p.handR = {-sk.shoulderHalf + 0.02f, sk.shoulderY - 0.3f * arm, 0.8f * arm};
    feetTogether(p, 0.04f);
    p.hipPitch = 1.25f;
    p.chestPitch = 0.3f;
    p.headPitch = 0.25f;
    p.footPitchL = p.footPitchR = -0.6f;
    p.fist = 0.5f;
    p.mouth = 0.3f;
    return p;
}
// Opening out of the tuck or pike for the landing: the legs down, the arms forward.
dance::DancePose opened(const dance::Skeleton& sk) {
    dance::DancePose p = dance::restPose(sk);
    const float arm = sk.upperArm + sk.forearm;
    p.handL = {sk.shoulderHalf + 0.05f, sk.shoulderY + 0.35f * arm, 0.6f * arm};
    p.handR = {-sk.shoulderHalf - 0.05f, sk.shoulderY + 0.35f * arm, 0.6f * arm};
    feetTogether(p, 0.05f);
    p.hipPitch = 0.15f;
    p.footPitchL = p.footPitchR = -0.2f;
    p.mouth = 0.4f;
    p.brow = 0.4f;
    return p;
}

}  // namespace shape

// A tumbling pass: back saltos in a row, a tuck, a pike and a tuck, landed on a bar line, then a ta-da and a bow (and
// the same back again). Real mechanics (Peter 2026-12-19, "the tumbling looked very unnatural"): the pass is planned
// once as a chain of contacts and flights. On the feet they stay planted (flat, the ankles bending) while the body
// crouches, swings its arms and leans into the next spring; in the air the body's center of mass flies a parabola
// under the act's gravity (kGravity times the dancer's size) and the body turns about it at a steady rate, tucking or
// piking and opening out meanwhile. Each flight leaves with the speed across it had on the ground (within what a
// tumbler carries) and lands where that takes it, the push up whatever the flight's time needs. The times are seconds
// (a real pass's), so the landing is set on a bar line and the rest counted back from it.
//
// (No round-offs or handsprings: with the dancers' big heads and short arms the head goes through the floor on the
// hands. The earlier pass lifted the body off its hands instead, which looked wrong. 2026-12-19.)
class TumbleAct final : public Act {
public:
    TumbleAct(int id, const std::vector<Who>& who, const Ctx& c) : Act(Trick::Tumble, id) {
        floor.push_back(who[0].seed);
        name = "tumble (" + who[0].name + ")";
        sk_ = who[0].sk;
        k_ = who[0].size;
        spb_ = std::clamp(c.spb, 0.3, 1.0);
        z_ = std::clamp(0.2f, c.cam ? c.cam->floorBack + 0.3f : -0.5f, 0.22f);
        const float L = c.left ? c.left(z_) + 0.35f : -1.6f, R = c.right ? c.right(z_) - 0.35f : 1.6f;
        // From the side they are nearer, across.
        dir_ = who[0].x <= 0 ? 1 : -1;
        plan_[0] = plan(dir_);
        plan_[1] = plan(-dir_);
        len_ = std::fabs(plan_[0].back().C.x);
        const float mid = 0.5f * (L + R);
        x0_ = std::clamp(mid - dir_ * 0.5f * len_, std::min(L, R), std::max(L, R));
        x0_ = dir_ > 0 ? std::min(x0_, R - len_) : std::max(x0_, L + len_);
        // The landing on a bar line, with room before it for the salute, the turn and a moment's readiness.
        touch_ = plan_[0].back().t0;
        land_ = 4.0 * std::ceil((3.25 + touch_ / spb_) / 4.0);
        passBeats_ = land_ + 8.0;
        startT_ = c.t;
    }

    void step(const Ctx& c, const std::vector<const Who*>& who) override {
        if (!who[0]) {
            done = true;
            return;
        }
        const double beat = c.m.beat;
        const Who& w = *who[0];
        Cue& q = cues[0];
        cueOn[0] = true;
        q.role = "tumbling";
        q.crowd = true;
        q.stunt = {};
        q.facing = std::nanf("");
        if (S_ < 0) {  // walking to the start of the lane
            q.x = x0_;
            q.z = z_;
            q.pose = nullptr;
            if (std::hypot(w.x - x0_, w.z - z_) < 0.06f || c.t - startT_ > 6.0) S_ = nextBar(c.m, 1.0);
            return;
        }
        // Two passes: across, then back (from where the first landed).
        const double rel = beat - S_;
        const int pass = rel < passBeats_ ? 0 : 1;
        if (rel >= 2 * passBeats_ || (stopAsked < 1e17 && pass == 1 && beat >= S_ + passBeats_)) {
            done = true;
            return;
        }
        const double r = rel - pass * passBeats_;
        const int d = pass == 0 ? dir_ : -dir_;
        const float xs = pass == 0 ? x0_ : x0_ + dir_ * len_;
        now_ = at(r, pass, beat);
        now_.pel.x += xs;
        q.x = now_.pel.x;
        q.z = z_;
        q.stunt.on = now_.on;
        q.stunt.anchor = DancerRun::Anchor::Pelvis;
        q.stunt.at = now_.pel;
        q.stunt.yaw = now_.yaw;
        q.stunt.axis = {0, 0, float(-d)};
        q.stunt.spin = now_.th;
        q.facing = now_.yaw;
        const dance::DancePose pose = now_.pose;
        q.pose = [pose](double) { return pose; };
        // The crowd keeps out of the lane while the pass is on.
        laneX0_ = xs;
        laneX1_ = xs + d * len_;
    }

    void keepOuts(std::vector<KeepOut>& out) const override {
        if (S_ < 0) {
            out.push_back({x0_, z_, 0.4f});
            return;
        }
        // Balls of room along the lane.
        const float a = std::min(laneX0_, laneX1_), b = std::max(laneX0_, laneX1_);
        out.push_back({a - 0.25f, z_, 0.55f, b + 0.25f, z_});
    }

    // Probes (tests): 0 the center of mass (in the air: falling at g), 1 the ankles' middle (planted on the feet).
    void probe(std::vector<Probe>& out) const override {
        const DancerRun* run = runs.empty() ? nullptr : runs[0];
        if (!run || S_ < 0) return;
        const Geo g = geo(run->poseNow());
        const float gb = gravityPerBeat(spb_, k_);
        out.push_back({0, run->worldOf(g.com), now_.air, gb, false});
        out.push_back({1, run->worldOf((g.an[0] + g.an[1]) * 0.5f), false, gb, now_.on >= 0.999f && !now_.air});
    }

private:
    // The segments of a pass, in order: on the feet (the set, the rebounds, the landing) or in the air.
    enum Kind : int { kSet, kAirTuck, kRebound, kAirPike, kLand, kStand };
    struct Seg {
        int kind = kSet;
        double t0 = 0, t1 = 0;     // seconds from the set
        float th0 = 0, th1 = 0;    // the turn (about the lane's cross axis), steady through the segment
        float yaw = 0;             // facing (away from where they go)
        int nth = 0;               // which salto (0 first)
        V3 C;                      // on the feet: the ankles' middle (world, the pass starting at x 0)
        V3 A, V;                   // a flight: the center of mass and its speed leaving the ground (per second)
    };
    struct Now {
        bool air = false;
        float on = 0, th = 0, yaw = 0;
        V3 pel;
        dance::DancePose pose;
    };
    struct Geo {
        V3 pel, com, an[2];
    };
    static bool isAir(int k) { return k == kAirTuck || k == kAirPike; }

    // Character-space points of a pose (its bodyYaw the facing), as DancerRun::placeStunt finds them, and the center
    // of mass (the body's parts weighted roughly as a person's: head 8%, chest 30, pelvis 20, arms 10, thighs 20,
    // shins and feet 12).
    Geo geo(const dance::DancePose& p) const {
        Geo g;
        g.pel = dance::pelvisAt(sk_, p);
        const dance::Frame ch = dance::chestFrame(sk_, p), hd = dance::headFrame(sk_, p);
        const float cy = std::cos(p.bodyYaw), sy = std::sin(p.bodyYaw);
        V3 arms{}, thighs{}, shins{};
        for (int side = 0; side < 2; ++side) {
            const float sx = side == 0 ? 1.0f : -1.0f;
            const V3 sh = ch.point({sx * sk_.shoulderHalf, sk_.shoulderY, 0});
            V3 h = ch.point(side == 0 ? p.handL : p.handR);
            const float reach = 0.995f * (sk_.upperArm + sk_.forearm), dl = dance::length(h - sh);
            if (dl > reach) h = sh + (h - sh) * (reach / dl);
            const V3 f = (side == 0 ? p.footL : p.footR) + V3{0, sk_.ankleY, 0};
            g.an[side] = {p.bodyX + f.x * cy + f.z * sy, f.y, p.bodyZ - f.x * sy + f.z * cy};
            const V3 knee = dance::kneeAt(sk_, p, side);
            arms = arms + (sh + h) * 0.5f;
            thighs = thighs + (g.pel + knee) * 0.5f;
            shins = shins + (knee + g.an[side]) * 0.5f;
        }
        g.com = hd.o * 0.08f + ch.o * 0.30f + g.pel * 0.20f + arms * 0.05f + thighs * 0.10f + shins * 0.06f;
        return g;
    }
    // A character-space offset turned as the stunt turns the body (`th` about the lane's cross axis) and scaled.
    V3 turned(V3 v, float th, int d) const { return turn(v, V3{0, 0, float(-d)}, th) * k_; }
    // The ankles over the soles.
    float plantY() const { return sk_.ankleY * k_; }

    // The pose at `u` (0..1) through a segment, its bodyYaw the facing. Planted feet are kept flat on the floor
    // whatever the body's lean (the ankle bends), leave the floor flat and arrive flat.
    dance::DancePose poseOf(const Seg& s, float u, double beat) const {
        using namespace shape;
        const dance::Skeleton& sk = sk_;
        auto m = [](const dance::DancePose& a, const dance::DancePose& b, float t) { return dance::mix(a, b, smooth(t)); };
        dance::DancePose p;
        // (Deeper into the last spring: the highest salto.)
        const float deep = s.nth == 2 ? 0.13f : 0.1f;
        switch (s.kind) {
            case kSet: p = u < 0.55f ? m(ready(sk), crouch(sk, deep), u / 0.55f) : m(crouch(sk, deep), takeoff(sk), (u - 0.55f) / 0.45f); break;
            case kRebound: p = u < 0.45f ? m(landing(sk), crouch(sk, deep), u / 0.45f) : m(crouch(sk, deep), takeoff(sk), (u - 0.45f) / 0.55f); break;
            case kAirTuck:
            case kAirPike: {
                const dance::DancePose fold = s.kind == kAirTuck ? tuckPose(sk) : pike(sk);
                // Opened out for a landing, arms up for a rebound.
                const dance::DancePose out = s.nth == 2 ? opened(sk) : landing(sk);
                p = u < 0.22f ? m(takeoff(sk), fold, u / 0.22f) : u < 0.6f ? fold : m(fold, out, (u - 0.6f) / 0.3f);
                break;
            }
            case kLand:
            default: {
                p = u < 0.35f ? m(opened(sk), crouch(sk, 0.14f, true), u / 0.35f) : m(crouch(sk, 0.14f, true), finish(beat), (u - 0.35f) / 0.65f);
                break;
            }
        }
        p.bodyYaw = s.yaw;
        // (+ pitch tips the toes up. Facing away from where they go, the body's turn tips them up: tipped back down.)
        const float th = s.th0 + (s.th1 - s.th0) * u;
        auto flat = [](float t) { return -std::remainder(t, kTau); };
        if (!isAir(s.kind)) {
            p.footPitchL = p.footPitchR = flat(th);
        } else {
            const float a = 1 - smooth(u / 0.3f), b = smooth((u - 0.6f) / 0.4f);
            for (float* fp : {&p.footPitchL, &p.footPitchR}) {
                *fp += (flat(s.th0) - *fp) * a;
                *fp += (flat(s.th1) - *fp) * b;
            }
        }
        return p;
    }
    // The ta-da (the feet a little apart).
    dance::DancePose finish(double beat) const {
        dance::DancePose t = tadaPose(sk_, beat);
        t.footL = {sk_.footHalf * 1.1f, 0, 0};
        t.footR = {-sk_.footHalf * 1.1f, 0, 0};
        t.footYawL = t.footYawR = 0;
        return t;
    }
    // The pelvis (world, the pass starting at x 0) at `tau` seconds through segment `s`: on the feet from the planted
    // ankles, in the air from the center of mass's parabola.
    V3 pelvisOf(const Seg& s, double tau, double beat) const {
        const float u = float(std::clamp(tau / std::max(1e-9, s.t1 - s.t0), 0.0, 1.0));
        const Geo g = geo(poseOf(s, u, beat));
        const float th = s.th0 + (s.th1 - s.th0) * u;
        if (isAir(s.kind)) {
            const float t = float(tau);
            const V3 com = s.A + s.V * t - V3{0, 0.5f * kGravity * k_ * t * t, 0};
            return com - turned(g.com - g.pel, th, dirOf(s));
        }
        return s.C - turned((g.an[0] + g.an[1]) * 0.5f - g.pel, th, dirOf(s));
    }
    // The direction a segment's pass goes (from the facing: away from it).
    static int dirOf(const Seg& s) { return std::sin(s.yaw) < 0 ? 1 : -1; }

    std::vector<Seg> plan(int d) const {
        // Seconds and turns: whole turns from landing to landing; the feet come down a little short of upright,
        // leaning into the next spring, and leave a little past it.
        struct Spec {
            int kind;
            double dur;
            float th;
        };
        const float T = kTau;
        const Spec spec[] = {{kSet, 0.45, 0.15f},           {kAirTuck, 0.62, T - 0.3f},     {kRebound, 0.20, T + 0.15f},
                             {kAirPike, 0.64, 2 * T - 0.3f}, {kRebound, 0.22, 2 * T + 0.12f}, {kAirTuck, 0.70, 3 * T - 0.3f},
                             {kLand, 0.40, 3 * T}};
        const float back = -float(d) * kPi * 0.5f;
        std::vector<Seg> out;
        double t = 0;
        float th = 0;
        int nth = 0;
        for (const Spec& sp : spec) {
            Seg s;
            s.kind = sp.kind;
            s.t0 = t;
            s.t1 = t + sp.dur;
            s.th0 = th;
            s.th1 = sp.th;
            s.yaw = back;
            s.nth = nth;
            if (isAir(sp.kind)) ++nth;
            out.push_back(s);
            t = s.t1;
            th = sp.th;
        }
        // Standing ready at x 0, then each flight from where the feet left the floor to where its speed takes it.
        out[0].C = {0, plantY(), z_};
        auto comAt = [&](const Seg& s, double tau) {
            const float u = float(std::clamp(tau / (s.t1 - s.t0), 0.0, 1.0));
            const Geo g = geo(poseOf(s, u, 0.0));
            return pelvisOf(s, tau, 0.0) + turned(g.com - g.pel, s.th0 + (s.th1 - s.th0) * u, d);
        };
        for (std::size_t i = 1; i + 1 < out.size(); ++i) {
            Seg& s = out[i];
            if (!isAir(s.kind)) continue;
            const Seg& prev = out[i - 1];
            Seg& next = out[i + 1];
            const double end = prev.t1 - prev.t0;
            s.A = comAt(prev, end);
            const V3 v = (s.A - comAt(prev, end - 1e-3)) * 1000.0f;
            // Across: the speed it had, within what a tumbler carries (the push turns the rest upwards).
            const float across = std::clamp(v.x * float(d), 0.3f * k_, 0.65f * k_) * float(d);
            const float Tf = float(s.t1 - s.t0);
            const Geo g = geo(poseOf(next, 0, 0.0));
            const V3 off = turned(g.com - (g.an[0] + g.an[1]) * 0.5f, next.th0, d);
            V3 B = s.A + V3{across * Tf, 0, 0};
            next.C = {B.x - off.x, plantY(), z_};
            B = next.C + off;
            s.V = (B - s.A) * (1.0f / Tf) + V3{0, 0.5f * kGravity * k_ * Tf, 0};
        }
        return out;
    }

    // Where the pass is `r` beats from its start (a bar line): its pose, turn and the pelvis (the pass starting at x 0).
    Now at(double r, int pass, double beat) const {
        const std::vector<Seg>& P = plan_[pass];
        const int d = pass == 0 ? dir_ : -dir_;
        const float back = -float(d) * kPi * 0.5f;
        const double setAt = land_ - touch_ / spb_;
        Now n;
        n.on = smooth(span(r, 2.5, 3.0)) * (1 - smooth(span(r, land_ + 3.5, land_ + 4.0)));
        const double tau = (r - setAt) * spb_;
        auto standing = [&](const dance::DancePose& pose, V3 C) {
            const Geo g = geo(pose);
            n.pel = C - turned((g.an[0] + g.an[1]) * 0.5f - g.pel, 0, d);
            n.pose = pose;
            n.pose.bodyYaw = 0;
        };
        if (tau < 0) {
            // The salute, the turn (the back to the lane), arms up and ready.
            n.yaw = r < 2.0 ? 0.0f : back * smooth(span(r, 2.0, 2.6));
            dance::DancePose p = dance::mix(salutePose(sk_, beat), shape::ready(sk_), smooth(span(r, 2.2, 3.0)));
            p.bodyYaw = n.yaw;
            standing(p, P.front().C);
            return n;
        }
        if (tau >= P.back().t1) {
            // Landed: the ta-da (turned to the audience) and the bow, on the feet where they came down.
            n.yaw = back * (1 - smooth(span(r, land_ + 0.8, land_ + 1.6)));
            dance::DancePose p = dance::mix(finish(beat), bowPose(sk_, 1), std::sin(kPi * span(r, land_ + 2.0, land_ + 4.0)));
            p.bodyYaw = n.yaw;
            standing(p, P.back().C);
            return n;
        }
        std::size_t i = 0;
        while (i + 1 < P.size() && tau >= P[i].t1) ++i;
        const Seg& s = P[i];
        const float u = float(std::clamp((tau - s.t0) / (s.t1 - s.t0), 0.0, 1.0));
        n.air = isAir(s.kind);
        n.pose = poseOf(s, u, beat);
        n.yaw = n.pose.bodyYaw;
        // (The whole turns done, the last landing's turn counts from upright.)
        n.th = std::remainder(s.th0 + (s.th1 - s.th0) * u, kTau);
        n.pel = pelvisOf(s, tau - s.t0, beat);
        n.pose.bodyYaw = 0;
        return n;
    }

    dance::Skeleton sk_;
    float k_ = 1;
    double spb_ = 60.0 / 110.0;
    std::vector<Seg> plan_[2];
    float len_ = 0;
    double touch_ = 0, land_ = 8, passBeats_ = 16;
    int dir_ = 1;
    float x0_ = 0, z_ = 0;
    double S_ = -1, startT_ = 0;
    Now now_;
    float laneX0_ = 0, laneX1_ = 0;
};

}  // namespace

std::unique_ptr<Act> makeTumble(int id, const std::vector<Who>& who, const Ctx& c) {
    return std::make_unique<TumbleAct>(id, who, c);
}

}  // namespace reforce::engine::circus
