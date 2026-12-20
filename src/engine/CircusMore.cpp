// reforce extension: more circus tricks (engine/Circus.hpp; docs/dancers-design.md "Circus tricks"; Peter
// 2026-12-19: "an overhead adagio lift, a cyr wheel, aerial silks, a teeterboard"): a German wheel (the cartoon's arms are too short to hold a
// cyr wheel round the whole body: measured, below), aerial silks, and a teeterboard (the adagio lift was dropped
// 2026-12-19). As elsewhere, bodies in the air
// are placed by the pelvis (DancerRun::Stunt, Anchor::Pelvis), worked out here from what they stand on or hold.
#include <algorithm>
#include <cmath>
#include <memory>

#include "engine/CircusAct.hpp"

namespace reforce::engine::circus {

namespace {

// A character-space vector as the stunt turns the body: the facing (yaw), then pitch about the body's left axis, roll
// about its front axis, then `spin` about a world axis (DancerRun::placeStunt's order).
V3 stuntDir(float yaw, float pitch, float roll, V3 v, V3 axis = {0, 1, 0}, float spin = 0) {
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const V3 left{cy, 0, -sy}, front{sy, 0, cy};
    V3 w = left * v.x + V3{0, v.y, 0} + front * v.z;
    w = turn(w, left, pitch);
    w = turn(w, front, roll);
    if (spin != 0) w = turn(w, dance::normalize(axis, V3{0, 1, 0}), spin);
    return w;
}

dance::DancePose bow(const dance::Skeleton& sk, float k) {
    dance::DancePose p = dance::restPose(sk);
    const float reach = sk.upperArm + sk.forearm, b = smooth(k);
    p.hipPitch = 0.45f * b;
    p.chestPitch = 0.25f * b;
    p.headPitch = 0.2f * b;
    p.handR = dance::lerp(p.handR, V3{0.02f, -0.22f, 0.12f}, b);
    p.handL = dance::lerp(p.handL, V3{sk.shoulderHalf + 0.6f * reach, sk.shoulderY - 0.2f * reach, -0.1f}, b);
    p.mouth = 0.4f;
    return p;
}

// A rounded box (Material::Box, as engine/Winter's presents): its center, width (frame x), height, depth, turned by f.
dance::BodyPart box(V3 center, float w, float h, float d, dance::Rgb c, std::uint8_t fabric, const dance::Frame& f = {}) {
    dance::BodyPart p;
    p.frame.o = center;
    p.frame.x = f.x;
    p.frame.y = f.y;
    p.frame.z = f.z;
    p.len = 0;
    p.r0 = p.r1 = 0.5f * h;
    p.scaleX = w / std::max(h, 1e-5f);
    p.scaleZ = d / std::max(h, 1e-5f);
    p.color0 = p.color1 = c;
    p.fabric[0] = p.fabric[1] = fabric;
    p.material = dance::Material::Box;
    return p;
}

// The end of a routine: ta-da from `at` (2 beats), a bow (2 beats).
dance::DancePose finish(const dance::Skeleton& sk, double rel, double at, double beat) {
    if (rel < at + 2.0) return tadaPose(sk, beat);
    return bow(sk, span(rel, at + 2.0, at + 2.6) - span(rel, at + 3.4, at + 4.0));
}


// ---- the German wheel
//
// A cyr wheel is one ring the performer stands in, hands and feet on it. The cartoon can't: its arms reach about
// .24 from the shoulder and straight up to .84, the head's top is at .97, so any ring round the whole body is
// .13 or more out of reach at the sides (measured; docs). A German wheel has two rings joined by bars, the hands on
// grips: here on short posts hung from the top bar by the rings, where the hands reach, out past the head.
//
// Real mechanics (Peter 2026-12-19, "the german wheel rolled right through the person"): it rolls without slipping
// (turned by distance over radius, about the point on the floor), the performer turns with it, the feet on the foot
// board, the hands on the grips, and nothing of the wheel passes through them: they step in sideways through a ring,
// ducking under the grips, and out the same way, and the wheel rolls in and off on the side away from them. In the
// spiral it leans on one ring, tipped about where that ring touches the floor, and rolls round on it in a circle
// (the tilt chosen so that two times round turn the wheel once in its own plane, rolling, not sliding).
class WheelAct final : public Act {
public:
    WheelAct(int id, const std::vector<Who>& who, const Ctx& c) : Act(Trick::Wheel, id) {
        floor.push_back(who[0].seed);
        name = "wheel (" + who[0].name + ")";
        sk_ = who[0].sk;
        s_ = who[0].size;
        z_ = std::clamp(0.18f, c.cam ? c.cam->floorBack + 0.3f : -0.5f, 0.2f);
        const float L = c.left ? c.left(z_) + 0.45f : -1.5f, R = c.right ? c.right(z_) - 0.45f : 1.5f;
        dir_ = who[0].x <= 0 ? 1 : -1;
        // Up to one turn of the wheel across (2 pi R), from the nearer side, centered.
        const float len = std::min(kTau * kR * s_, R - L);
        x0_ = 0.5f * (L + R) - dir_ * 0.5f * len;
        x1_ = x0_ + dir_ * len;
        // (In and off on the far side: never past the performer waiting beside it.)
        off_ = dir_ > 0 ? R + 1.2f : L - 1.2f;
        // Where they wait: beside the wheel in front of it (towards the audience), sideways on to it. The wheel's
        // own x (its axle) is the performer's left: in front of it is -dir.
        o0_ = -float(dir_) * kSide;
        // The grips: where the hands are in the wheel (the wheel's frame; character units).
        const dance::DancePose p = spread(sk_);
        for (int side = 0; side < 2; ++side) grip_[side] = wrist(p, side) - V3{0, kC, 0};
        // The spiral's tilt: so that the ring's contact runs round a circle half its radius (R sin t - W cos t =
        // R / 2), two times round roll the wheel once round in its own plane.
        float lo = 0.3f, hi = 1.4f;
        for (int i = 0; i < 40; ++i) {
            const float t = 0.5f * (lo + hi);
            (kR * std::sin(t) - kW * std::cos(t) < 0.5f * kR ? lo : hi) = t;
        }
        tilt_ = 0.5f * (lo + hi);
        stand_ = standAt(at(3.0), o0_);
        startT_ = c.t;
    }

    void step(const Ctx& c, const std::vector<const Who*>& who) override {
        if (!who[0]) {
            done = true;
            return;
        }
        const double beat = c.m.beat;
        Cue& q = cues[0];
        cueOn[0] = true;
        q.role = "german wheel";
        q.crowd = true;
        q.stunt = {};
        if (S_ < 0) {
            const V3 st = stand_;
            q.x = st.x;
            q.z = st.z;
            q.pose = nullptr;
            q.facing = std::nanf("");
            if (std::hypot(who[0]->x - st.x, who[0]->z - st.z) < 0.07f || c.t - startT_ > 6.0) S_ = nextBar(c.m, 1.0);
            st_ = at(-1.0);
            rel_ = -1.0;
            return;
        }
        const double rel = beat - S_;
        rel_ = rel;
        if (rel >= kEnd || (stopAsked < 1e17 && rel < 1.5)) {
            done = true;
            return;
        }
        st_ = at(rel);
        const State& s = st_;
        const Body b = body(rel, beat);
        // Placed by the pelvis, in the wheel's frame (the wheel stood still, upright, when they get in and out).
        const V3 pel = s.c + stuntDir(s.yaw, s.pitch, s.roll, (dance::pelvisAt(sk_, b.pose) + b.off - V3{0, kC, 0}) * s_, {0, 1, 0}, s.spin);
        const bool out = rel >= 31.0;
        const V3 st = stand_;
        q.x = rel < 1.6 || out ? st.x : pel.x;
        q.z = rel < 1.6 || out ? st.z : pel.z;
        q.facing = rel < 1.2 || rel >= 31.4 ? 0.0f : s.yaw;
        q.stunt.on = smooth(span(rel, 1.6, 2.0)) * (1 - smooth(span(rel, 31.0, 31.4)));
        q.stunt.anchor = DancerRun::Anchor::Pelvis;
        q.stunt.at = pel;
        q.stunt.yaw = s.yaw;
        // (Turned by whole turns of the wheel the same: given the short way, so a stunt eased off turns by nothing.)
        q.stunt.pitch = std::remainder(s.pitch, kTau);
        q.stunt.roll = s.roll;
        q.stunt.axis = {0, 1, 0};
        q.stunt.spin = std::remainder(s.spin, kTau);
        const dance::DancePose pose = b.pose;
        q.pose = [pose](double) { return pose; };
    }

    void props(std::vector<dance::BodyPart>& out) const override {
        if (S_ < 0) return;
        const State& s = st_;
        const float k = s_;
        const dance::Rgb steel{0.82f, 0.84f, 0.88f}, grip{0.12f, 0.12f, 0.14f}, pad{0.85f, 0.15f, 0.2f};
        auto W = [&](V3 v) { return s.c + stuntDir(s.yaw, s.pitch, s.roll, v * k, {0, 1, 0}, s.spin); };
        const V3 uy = stuntDir(s.yaw, s.pitch, s.roll, {0, 1, 0}, {0, 1, 0}, s.spin);
        const V3 uz = stuntDir(s.yaw, s.pitch, s.roll, {0, 0, 1}, {0, 1, 0}, s.spin);
        for (float sx : {-1.0f, 1.0f}) ring(out, W({sx * kW, 0, 0}), uy, uz, kR * k, kTube * k, steel, kShiny, 28);
        // Bars across between the rings, every 60 degrees (the bottom one the foot board, padded).
        for (int i = 0; i < 6; ++i) {
            const float a = kTau * float(i) / 6.0f;
            const V3 p{0, kR * std::cos(a), kR * std::sin(a)};
            out.push_back(capsule(W(p + V3{-kW, 0, 0}), W(p + V3{kW, 0, 0}), kBar * k, kBar * k, i == 3 ? pad : steel, kShiny));
        }
        // The grips: a short bar out from each hand to the ring's side, on a post down from the top bar (outside the
        // hand, clear of the head).
        for (int side = 0; side < 2; ++side) {
            const V3 g = grip_[side];
            const float sx = g.x > 0 ? 1.0f : -1.0f, post = sx * (kW - 0.01f);
            out.push_back(capsule(W({g.x - sx * 0.03f, g.y, g.z}), W({post, g.y, g.z}), 0.016f * k, 0.016f * k, grip, kMatte));
            out.push_back(capsule(W({post, g.y, g.z}), W({post, kR, 0}), 0.008f * k, 0.008f * k, steel, kShiny, false));
        }
    }

    void shadows(std::vector<std::array<float, 4>>& out) const override {
        if (S_ >= 0) out.push_back({st_.c.x, st_.c.z, 0.35f * s_, 0.45f});
    }

    void keepOuts(std::vector<KeepOut>& out) const override {
        // (Out to where it rolls in from and off to: nobody in its way.)
        const float a = std::min({x0_, x1_, off_}), b = std::max({x0_, x1_, off_});
        out.push_back({a - 0.5f, z_, 0.6f, b + 0.5f, z_});
    }

    // Probes (tests): 1 the wheel's contact with the floor: x the speed of the ring's point touching it (rolling: 0;
    // stage units a beat), y its gap to the floor.
    void probe(std::vector<Probe>& out) const override {
        if (S_ < 0) return;
        const double e = 1e-3;
        const V3 m = contactLocal(st_);
        const V3 a = worldOf(st_, m), b = worldOf(at(rel_ + e), m);
        out.push_back({1, V3{dance::length(b - a) / float(e), a.y - kTube * s_, 0}, false, 0, false});
    }

private:
    // The wheel (character units): ring radius, half the rings' spacing, its center over the soles (on the foot
    // board's top), the tubes, where they wait beside it.
    static constexpr float kR = 0.55f, kW = 0.3f, kTube = 0.022f, kBar = 0.013f, kC = kR - kBar, kSide = 0.68f;
    static constexpr double kEnd = 36.0;
    struct State {
        V3 c{};  // the wheel's center (world)
        float yaw = 0, pitch = 0, roll = 0, spin = 0;
    };
    struct Body {
        dance::DancePose pose;
        V3 off;  // the body's offset in the wheel's frame (character units): beside it, getting in and out
    };
    V3 worldOf(const State& s, V3 local) const { return s.c + stuntDir(s.yaw, s.pitch, s.roll, local * s_, {0, 1, 0}, s.spin); }
    // The ring point lowest down (the wheel's frame): on whichever ring is lower.
    V3 contactLocal(const State& s) const {
        V3 best{};
        float low = 1e9f;
        for (float sx : {-1.0f, 1.0f})
            for (int i = 0; i < 360; ++i) {
                const float a = kTau * float(i) / 360.0f;
                const V3 p{sx * kW, kR * std::cos(a), kR * std::sin(a)};
                const float y = stuntDir(s.yaw, s.pitch, s.roll, p, {0, 1, 0}, s.spin).y;
                if (y < low) {
                    low = y;
                    best = p;
                }
            }
        // (Refined: the lowest point of a tipped circle, exactly.)
        const V3 A = stuntDir(s.yaw, s.pitch, s.roll, {1, 0, 0}, {0, 1, 0}, s.spin);
        const V3 down = dance::normalize(V3{0, -1, 0} - A * (-A.y), V3{0, -1, 0});
        // (Back into the wheel's frame: the in-plane direction as a cos / sin of the ring's angle.)
        const V3 uy = stuntDir(s.yaw, s.pitch, s.roll, {0, 1, 0}, {0, 1, 0}, s.spin);
        const V3 uz = stuntDir(s.yaw, s.pitch, s.roll, {0, 0, 1}, {0, 1, 0}, s.spin);
        return {best.x, kR * dance::dot(down, uy), kR * dance::dot(down, uz)};
    }
    // Where a body standing beside the wheel (offset `o` along its axle) stands on the floor.
    V3 standAt(const State& s, float o) const { return worldOf(s, V3{o, 0, 0}); }

    // Beats: the wheel rolls in 0-2; in 2-3.6 (sideways through the ring, ducking), the hands to the grips to 4.2; a
    // spiral 4.5-12.5 (tipped onto one ring and twice round on it); across 12.5-20; rocking 20-22; back 22-29; out
    // 29.4-31; ta-da 31-33, bow; the wheel rolls off 31.5-35.5.
    State at(double rel) const {
        State s;
        const float R = kR * s_;
        const float d = float(dir_);
        s.yaw = d * kPi * 0.5f;  // (the performer faces the way it rolls)
        float x = x0_;
        if (rel < 2.0) x = off_ + (x0_ - off_) * smoother(span(rel, -1.0, 2.0));
        else if (rel < 12.5) x = x0_;
        else if (rel < 20.0) x = x0_ + (x1_ - x0_) * smoother(span(rel, 12.5, 20.0));
        else if (rel < 22.0) x = x1_ + d * 0.35f * R * std::sin(kPi * float(rel - 20.0)) * std::sin(kPi * span(rel, 20.0, 22.0));
        else if (rel < 31.5) x = x1_ + (x0_ - x1_) * smoother(span(rel, 22.0, 29.0));
        else x = x0_ + (off_ - x0_) * smoother(span(rel, 31.5, 35.5));
        // Rolling: turned by the distance (forward when it goes the way the performer faces).
        s.pitch = d * (x - x0_) / R;
        // The spiral: tipped onto the ring nearer the audience, twice round on it (the wheel turning once in its own
        // plane meanwhile: rolling round its contact's circle, half its radius).
        const float tip = tilt_ * smooth(span(rel, 4.5, 5.5)) * (1 - smooth(span(rel, 11.5, 12.5)));
        s.roll = d * tip;
        s.spin = -d * kTau * 2.0f * smoother(span(rel, 5.5, 11.5));
        s.pitch += 0.5f * s.spin * kSpiralRoll;
        // Standing on the lower ring: the center as high as that ring's lowest point needs, and (tipping) across
        // from where that ring touches the floor, which stays put.
        const V3 A = stuntDir(s.yaw, s.pitch, s.roll, {1, 0, 0}, {0, 1, 0}, s.spin);
        const float up = R * std::sqrt(std::max(0.0f, 1 - A.y * A.y)) + kW * s_ * std::fabs(A.y) + kTube * s_;
        s.c = {x, up, z_};
        if (tip > 0) {
            State flat = s;
            flat.spin = 0;  // (the tip's offset as it is before going round: the center holds still while it does)
            flat.pitch = 0;
            flat.c = {x0_, 0, z_};
            State upright = flat;
            upright.roll = 0;
            const float side = d;  // (the lower ring: the dancer's right going right, their left going left)
            const V3 c0 = worldOf(upright, V3{-side * kW, -kR, 0});
            const V3 c1 = worldOf(flat, contactLocal(flat));
            s.c.x += c0.x - c1.x;
            s.c.z += c0.z - c1.z;
        }
        return s;
    }

    // The wrist (character space, facing +z) where the IK puts it.
    V3 wrist(const dance::DancePose& p, int side) const {
        const dance::Frame ch = dance::chestFrame(sk_, p);
        const float sx = side == 0 ? 1.0f : -1.0f;
        const V3 sh = ch.point({sx * sk_.shoulderHalf, sk_.shoulderY, 0});
        V3 h = ch.point(side == 0 ? p.handL : p.handR);
        const float reach = 0.995f * (sk_.upperArm + sk_.forearm), dl = dance::length(h - sh);
        if (dl > reach) h = sh + (h - sh) * (reach / dl);
        return h;
    }
    // Spread in the wheel: the feet apart on the foot board, the arms up and out to the grips (a V, the hands out
    // past the head).
    static dance::DancePose spread(const dance::Skeleton& sk) {
        dance::DancePose w = dance::restPose(sk);
        const float reach = sk.upperArm + sk.forearm;
        w.footL = {sk.hipHalf + 0.1f, 0, 0};
        w.footR = {-sk.hipHalf - 0.1f, 0, 0};
        w.footYawL = 0.3f;
        w.footYawR = -0.3f;
        w.handL = {sk.shoulderHalf + 0.5f * reach, sk.shoulderY + 0.84f * reach, 0.0f};
        w.handR = {-sk.shoulderHalf - 0.5f * reach, sk.shoulderY + 0.84f * reach, 0.0f};
        w.fist = 0.9f;
        w.headPitch = -0.1f;
        w.mouth = 0.35f;
        w.brow = 0.5f;
        return w;
    }
    // Getting in (`u` 0..1; out: backwards): crouched low under the grips, a side step in with the near foot, the
    // other after it over the ring. `o` the body's offset along the axle.
    dance::DancePose through(float u, float o) const {
        const dance::Skeleton& sk = sk_;
        dance::DancePose p = dance::restPose(sk);
        const float duck = smooth(u / 0.25f) * (1 - smooth((u - 0.8f) / 0.2f));
        p.hip.y = -0.15f * duck;
        p.hipPitch = 0.5f * duck;
        p.chestPitch = 0.3f * duck;
        p.headPitch = 0.35f * duck;
        p.handL = dance::lerp(p.handL, V3{0.12f, -0.05f, 0.16f}, duck);
        p.handR = dance::lerp(p.handR, V3{-0.12f, -0.05f, 0.16f}, duck);
        // The feet planted where they stand (the wheel's frame), stepped one then the other: the lead foot is the
        // one on the side they move to.
        const float lead = o0_ > 0 ? -1.0f : 1.0f;  // (+1: the left foot leads)
        const float wide = sk.hipHalf + 0.1f, near = 0.085f;
        const float a = smooth(span(u, 0.15, 0.5)), b = smooth(span(u, 0.5, 0.88));
        const float leadFrom = o0_ + lead * near, leadTo = lead * wide;
        const float trailFrom = o0_ - lead * near, trailTo = -lead * wide;
        const float leadX = leadFrom + (leadTo - leadFrom) * a, trailX = trailFrom + (trailTo - trailFrom) * b;
        V3& fl = lead > 0 ? p.footL : p.footR;
        V3& ft = lead > 0 ? p.footR : p.footL;
        fl = {leadX - o, 0.09f * std::sin(kPi * a), 0};
        ft = {trailX - o, 0.11f * std::sin(kPi * b), 0};
        p.mouth = 0.2f;
        return p;
    }
    // The body `rel` beats in: its pose and its offset beside / in the wheel.
    Body body(double rel, double beat) const {
        Body b;
        b.pose = dance::restPose(sk_);
        // (Beside it the soles are on the floor, in it on the foot board, a little higher.)
        const float floorDrop = -(kTube + kBar);
        auto beside = [&](float u) {  // u 0 beside, 1 in
            const float m = smooth(span(u, 0.2, 0.85));
            b.off = {o0_ * (1 - m), floorDrop * (1 - smooth(span(u, 0.5, 0.88))), 0};
            b.pose = through(u, b.off.x);
        };
        if (rel < 2.0) {
            beside(0);
            b.pose = dance::restPose(sk_);
            b.pose.footL = {0.085f, 0, 0};
            b.pose.footR = {-0.085f, 0, 0};
            return b;
        }
        if (rel < 3.6) {
            beside(span(rel, 2.0, 3.6));
            return b;
        }
        if (rel >= 29.4) {
            beside(1 - span(rel, 29.4, 31.0));
            if (rel >= 31.0) b.pose = finish(sk_, rel, 31.0, beat);
            return b;
        }
        dance::DancePose w = spread(sk_);
        // In the spiral, one hand off and out, waving to the audience.
        if (rel >= 7.0 && rel < 10.0) {
            const float reach = sk_.upperArm + sk_.forearm;
            const float k = smooth(span(rel, 7.0, 7.5)) * (1 - smooth(span(rel, 9.5, 10.0)));
            w.handR = dance::lerp(w.handR, V3{-sk_.shoulderHalf - 0.9f * reach, sk_.shoulderY + 0.2f * reach, 0.05f}, k);
        }
        const dance::DancePose in = through(1, 0);
        const float grab = smooth(span(rel, 3.6, 4.2)) * (1 - smooth(span(rel, 29.0, 29.4)));
        b.pose = dance::mix(in, w, grab);
        b.off = {};
        return b;
    }

    // Which way the ring rolls in the spiral against the turn round (+1 / -1: found by the no-slip test).
    static constexpr float kSpiralRoll = -1.0f;

    dance::Skeleton sk_{};
    float s_ = 1, z_ = 0, x0_ = 0, x1_ = 1, off_ = -3, o0_ = 0, tilt_ = 0.95f;
    V3 grip_[2], stand_;
    int dir_ = 1;
    double S_ = -1, startT_ = 0, rel_ = 0;
    State st_{};
};

// ---- aerial silks
//
// A silks routine (Peter 2026-12-19: "longer routines with more tricks"): down upside down in a split, rolled up to
// a foot lock leaning out, a straddle up on the silks, a climb, an inversion into a straddle upside down (turning
// slowly as the fabric twists and untwists), back up to an arabesque in the foot lock, a climb, a roll-down (three
// somersaults down the fabric), an angel (arched back, arms open), a climb, the star drop (a free fall caught upside
// down), a split, and up and out. A drop in the music brings the star drop forward when a hold has time for it.

class SilksAct final : public Act {
public:
    SilksAct(int id, const Ctx& c, std::uint32_t seed) : Act(Trick::Silks, id) {
        cast.push_back({seed, 0});
        name = "silks";
        z_ = std::clamp(-0.4f, c.cam ? c.cam->floorBack + 0.2f : -0.5f, 0.0f);
        // Left of the middle (the hoop hangs in the middle).
        x_ = c.left ? 0.4f * c.left(z_) : -0.7f;
        sk_ = dance::makeSkeleton(castSpec(seed, 0).look);
        S_ = nextBar(c.m, 0.5);
        top_ = frameTop(c.cam, x_, z_) + 0.3f;
        // The holds' heights, over the crowd's heads (lowered to fit under a low frame top).
        lift_ = std::clamp(top_ - 0.3f - 2.35f, -0.4f, 0.35f);
    }

    void step(const Ctx& c, const std::vector<const Who*>&) override {
        const double beat = c.m.beat, rel = beat - S_;
        beat_ = beat;
        rel_ = rel;
        if (stopAsked < 1e17 && out_ > 1e17) out_ = std::max(10.0, std::ceil((stopAsked - S_) / 4.0) * 4.0);
        const double outAt = std::min(out_, kOutAt);
        if (rel >= outAt + 10.0) {
            done = true;
            return;
        }
        if (c.m.drop > 0.9 && lastDrop_ < 0.5 && dropAt_ < -1e8 && rel > 10.0 && rel < kStarAt - 8.0 && still(rel, rel + 7.0))
            dropAt_ = rel;
        lastDrop_ = c.m.drop;
        g_ = gravityPerBeat(c.spb, sk_.size);
        const float dt = float(std::clamp(c.dt, 0.0, 0.1)), spb = float(std::max(0.2, c.spb));
        // The silks fall from above (0-2), go back up after the aerialist (outAt + 6 on).
        hang_ = smooth(span(rel, -0.5, 2.0)) * (1 - smooth(span(rel, outAt + 6.0, outAt + 9.0)));
        const Hold h = hold(rel, outAt);
        // The fabric twisting: the hold's spin (turns a bar), wound up quickly and unwinding slowly.
        const float want = h.turn * kTau / (4.0f * spb);
        omega_ += (want - omega_) * std::min(1.0f, dt / (std::fabs(want) > std::fabs(omega_) ? 1.5f : 3.0f));
        twist_ += omega_ * dt;
        Cue& q = cues[0];
        cueOn[0] = true;
        q.role = "aerial silks";
        q.crowd = false;
        q.x = x_;
        q.z = z_;
        q.facing = 0;
        q.stunt.on = 1;
        q.stunt.anchor = DancerRun::Anchor::Pelvis;
        q.stunt.at = {x_, h.y, z_};
        q.stunt.yaw = h.spin + twist_;
        q.stunt.pitch = h.pitch;
        q.stunt.roll = h.roll;
        pelvis_ = q.stunt.at;
        {
            const double sd = dropAt_ > -1e8 ? dropAt_ : kStarAt;
            air_ = rel >= sd && rel < sd + std::sqrt(2.0 * kStarDrop / std::max(1e-3f, g_));
        }
        upside_ = std::cos(h.pitch) < 0;
        const dance::Skeleton sk = sk_;
        const double S = S_, drop = dropAt_, oa = outAt;
        q.pose = [sk, S, drop, oa](double bb) { return silksPose(sk, bb - S, bb, drop, oa); };
    }

    void props(std::vector<dance::BodyPart>& out) const override {
        if (hang_ <= 0.001f) return;
        const dance::Rgb red{0.72f, 0.05f, 0.12f};
        const float top = top_;
        // Two strands: from above the frame down to where they are held (the hands, or wrapped at the hips upside
        // down), on past the foot (the foot lock), and the tails down to the floor.
        for (int s = 0; s < 2; ++s) {
            const float sx = s == 0 ? -1.0f : 1.0f;
            const V3 hi{x_ + sx * 0.025f, top + 2.0f, z_};  // (from well above the frame: coming down from out of
                                                            // it, the body is over its top edge)
            const float bottom = top - hang_ * (top - 0.02f);
            std::vector<V3> path{hi};
            if (hands.size() && hands[0].any() && hang_ > 0.99f) {
                const V3 hand = hands[0].now(s == 0 ? 1 : 0).o;
                const V3 hip = pelvis_ + V3{sx * 0.07f, 0, 0.02f};
                if (!upside_ && hand.y > pelvis_.y) path.push_back(hand);
                path.push_back(hip);
                if (feet.size() && !upside_) path.push_back(feet[0][std::size_t(s == 0 ? 1 : 0)] + V3{0, -0.03f, 0});
            }
            // The tail: hanging straight down, swaying a little.
            const float sway = 0.04f * std::sin(float(beat_) * 1.3f + float(s));
            path.push_back(V3{x_ + sx * 0.06f + sway, std::max(bottom, 0.02f), z_ + 0.02f * sx});
            if (path.size() == 2) path.back().y = bottom;  // (still falling: one straight drop)
            // Round the head and chest, not through them (a cartoon's hands up a strand are still beside its head; upside
            // down the tails hang past it; 2026-12-19).
            if (runs.size() && runs[0]) {
                const DancerRun& r = *runs[0];
                const dance::Skeleton& sk = r.skeleton();
                const V3 head = r.worldOf(dance::headFrame(sk, r.poseNow()).o);
                const float k = r.scale() * sk.size;
                routeAround(path, head, sk.headR * k + 0.04f, V3{sx, 0, 0.3f});
                const V3 chest = r.worldOf(dance::chestFrame(sk, r.poseNow()).point({0, 0.5f * sk.shoulderY, 0}));
                routeAround(path, chest, 0.13f * k, V3{sx, 0, 0.3f});
            }
            for (std::size_t i = 0; i + 1 < path.size(); ++i) {
                dance::BodyPart p = capsule(path[i], path[i + 1], 0.012f, 0.012f, red, kShiny);
                p.scaleX = 2.4f;  // (flat: a ribbon of fabric)
                out.push_back(p);
            }
        }
    }

    // The pelvis, in the air through the star drop's fall (tests: a parabola under the one gravity).
    void probe(std::vector<Probe>& out) const override {
        if (rel_ > 2.0) out.push_back({0, pelvis_, air_, g_, false});
    }

    void keepOuts(std::vector<KeepOut>& out) const override {
        if (hang_ > 0.01f) out.push_back({x_, z_, 0.6f});
    }

    void fx(std::vector<stagefx::Streak>&, std::vector<stagefx::SparkLight>& lights) const override {
        if (hang_ <= 0.01f) return;
        stagefx::SparkLight l;
        l.p = {pelvis_.x, pelvis_.y + 0.2f, z_ + 0.6f};
        l.level = 0.6f;
        l.color = {1.0f, 0.9f, 0.88f};
        l.falloff = 1.5f;
        lights.push_back(l);
    }

private:
    enum Kind : int { kInv, kLock, kSplit, kClimb, kArab, kTuck, kAngel };
    struct Key {
        double at, move;  // reached at `at` (beats of the routine), moving in over `move` beats before it
        int kind;
        float y;          // the pelvis's height (over the lowest hold; lift_ added)
        float pitch, roll;
        float turn;       // the fabric's twist the hold asks for (turns a bar)
    };
    static constexpr double kStarAt = 76.0, kOutAt = 92.0;
    static const std::vector<Key>& keys() {
        static const std::vector<Key> k = {
            {0, 0, kInv, 2.2f, kPi, 0, 0},
            {8, 7.0, kInv, 1.45f, kPi, 0, 0},           // down from above, upside down in a split
            {9.5, 1.5, kLock, 1.05f, 0, 0, 0},           // rolled up into the foot lock
            {11, 1.0, kLock, 1.05f, 0, 0.35f, 0.15f},     // leaning out
            {15.5, 1.0, kLock, 1.05f, 0, 0, 0},
            {17, 1.5, kSplit, 1.4f, 0, 0, 0},            // a straddle up on the silks
            {22, 0, kSplit, 1.4f, 0, 0, 0},
            {25, 3.0, kClimb, 1.75f, 0, 0, 0},           // a climb
            {28, 2.0, kInv, 1.55f, kTau * 0.5f, 0, 0.3f},  // a hip key: over into a straddle upside down, turning
            {36, 0, kInv, 1.55f, kTau * 0.5f, 0, -0.2f},
            {38, 2.0, kArab, 1.25f, kTau - 0.45f, 0, 0.2f},  // back up: an arabesque in the foot lock
            {46, 0, kArab, 1.25f, kTau - 0.45f, 0, 0},
            {47.5, 1.5, kLock, 1.25f, kTau, 0, 0},
            {51, 3.5, kClimb, 1.9f, kTau, 0, 0},         // a climb
            {52, 1.0, kTuck, 1.85f, kTau, 0, 0},
            {58, 6.0, kTuck, 1.2f, kTau * 4, 0, 0.1f},   // the roll-down: three somersaults down the fabric
            {60, 2.0, kAngel, 1.15f, kTau * 4, 0, 0.25f},  // the angel: arched back, arms open
            {66, 0, kAngel, 1.15f, kTau * 4, 0, 0},
            {67, 1.0, kLock, 1.15f, kTau * 4, 0, 0},
            {72, 5.0, kClimb, 1.75f, kTau * 4, 0, 0},    // climbing for the drop
            {75, 0, kClimb, 1.75f, kTau * 4, 0, 0},      // (the star drop at 76)
            {84, 0, kSplit, 1.75f, kTau * 4, 0, 0},
            {86, 2.0, kSplit, 1.55f, kTau * 4, 0, 0},     // a split to finish
            {91.5, 0, kSplit, 1.55f, kTau * 4, 0, 0},
            {92, 0.5, kClimb, 1.55f, kTau * 4, 0, 0},
        };
        return k;
    }
    struct Hold {
        float y = 6, pitch = 0, roll = 0, spin = 0, turn = 0;
        int a = kInv, b = kInv;
        float k = 0;
    };
    // The keys at `rel`: which two and how far between.
    static Hold keyed(double rel) {
        const auto& ks = keys();
        std::size_t i = 0;
        while (i + 1 < ks.size() && rel >= ks[i + 1].at - ks[i + 1].move) ++i;
        const Key& A = ks[i];
        Hold h;
        h.a = h.b = A.kind;
        h.y = A.y;
        h.pitch = A.pitch;
        h.roll = A.roll;
        h.turn = A.turn;
        if (i > 0 && A.move > 0 && rel < A.at) {
            const Key& P = ks[i - 1];
            const float k = smoother(span(rel, A.at - A.move, A.at));
            h.a = P.kind;
            h.k = A.kind == P.kind ? 0 : k;
            h.y = P.y + (A.y - P.y) * k;
            h.pitch = P.pitch + (A.pitch - P.pitch) * k;
            h.roll = P.roll + (A.roll - P.roll) * k;
            // (The roll-down: the somersaults at an even pace, not eased.)
            if (A.kind == kTuck && P.kind == kTuck) {
                const float u = span(rel, A.at - A.move, A.at);
                h.pitch = P.pitch + (A.pitch - P.pitch) * u;
                h.y = P.y + (A.y - P.y) * u;
            }
        }
        if (h.a == h.b) h.k = 0;
        return h;
    }
    // Nothing moving from `a` to `b` (a hold the star drop can take over).
    static bool still(double a, double b) {
        const Hold h0 = keyed(a);
        for (double r = a; r <= b; r += 0.25) {
            const Hold h = keyed(r);
            if (h.k > 0 || std::fabs(h.y - h0.y) > 1e-4f || std::fabs(h.pitch - h0.pitch) > 1e-4f || h.a != h0.a) return false;
        }
        return true;
    }
    Hold hold(double rel, double outAt) const {
        Hold h = keyed(rel);
        const float base = h.y + lift_;
        float y = base;
        // Coming down from above the frame at the start.
        if (rel < 8.0) y = (top_ + 0.6f) + (1.45f + lift_ - (top_ + 0.6f)) * smoother(span(rel, 1.0, 8.0));
        // The star drop (at kStarAt or a music drop): a free fall of kStarDrop, caught upside down, two bars, back up.
        const double sd = dropAt_ > -1e8 ? dropAt_ : kStarAt;
        const double tf = std::sqrt(2.0 * kStarDrop / std::max(1e-3f, g_));
        const float fall = span(rel, sd, sd + tf);
        const float catchK = smooth(span(rel, sd + tf, sd + tf + 0.3));
        const float back = smoother(span(rel, sd + 4.0, sd + 6.0));
        if (rel >= sd && rel < sd + 6.0) {
            y -= kStarDrop * fall * fall - 0.05f * std::sin(kPi * catchK);
            y += kStarDrop * back;
            const float flip = smooth(span(rel, sd + 0.3, sd + 0.8)) * (1 - smoother(span(rel, sd + 4.0, sd + 5.5)));
            h.pitch += kPi * flip;
            h.spin = kTau * fall;
        }
        // Out: climbing up out of the frame.
        y += (top_ + 0.8f - base) * smoother(span(rel, outAt, outAt + 6.0));
        h.y = y;
        h.spin += 0.25f * std::sin(kTau * float(rel / 16.0));
        return h;
    }
    static dance::DancePose kindPose(const dance::Skeleton& sk, int kind, double beat) {
        const float reach = sk.upperArm + sk.forearm, legs = 0.97f * (sk.thigh + sk.shin);
        dance::DancePose p = dance::restPose(sk);
        switch (kind) {
            case kInv: {
                // Upside down in a split (the legs wide, the arms out).
                p = starPose(sk, 1);
                const float a = 1.2f;
                p.footL = {sk.hipHalf + legs * std::sin(a), sk.hipY - sk.ankleY - legs * std::cos(a), 0};
                p.footR = {-sk.hipHalf - legs * std::sin(a), sk.hipY - sk.ankleY - legs * std::cos(a), 0};
                p.handL = {sk.shoulderHalf + 0.7f * reach, sk.shoulderY + 0.6f * reach, 0.05f};
                p.handR = {-sk.shoulderHalf - 0.7f * reach, sk.shoulderY + 0.6f * reach, 0.05f};
                break;
            }
            case kLock: {
                // The foot lock: standing on the wrapped foot, the right hand up the silk, the left arm out.
                p.handR = {-0.04f, sk.shoulderY + 0.95f * reach, 0.02f};
                p.handL = {sk.shoulderHalf + 0.85f * reach, sk.shoulderY + 0.15f * reach, 0.1f};
                p.footL = {0.02f, 0.12f, 0.08f};
                p.footR = {-0.02f, 0, 0};
                p.headPitch = -0.15f;
                break;
            }
            case kSplit: {
                // The split: both hands up the silks, the legs in a wide straddle.
                p = starPose(sk, 1);
                const float a = 1.2f;
                p.handL = {0.05f, sk.shoulderY + 0.95f * reach, 0.0f};
                p.handR = {-0.05f, sk.shoulderY + 0.95f * reach, 0.0f};
                p.footL = {sk.hipHalf + legs * std::sin(a), sk.hipY - sk.ankleY - legs * std::cos(a), 0};
                p.footR = {-sk.hipHalf - legs * std::sin(a), sk.hipY - sk.ankleY - legs * std::cos(a), 0};
                break;
            }
            case kClimb: {
                // Hand over hand, a knee up each beat.
                const float c2 = std::sin(kPi * float(beat));
                p.handL = {0.05f, sk.shoulderY + (0.8f + 0.15f * c2) * reach, 0.03f};
                p.handR = {-0.05f, sk.shoulderY + (0.8f - 0.15f * c2) * reach, 0.03f};
                p.footL = {0.04f, 0.1f + 0.08f * clamp01(c2), 0.06f};
                p.footR = {-0.04f, 0.1f * clamp01(-c2), 0.06f};
                p.headPitch = -0.15f;
                break;
            }
            case kArab: {
                // In the foot lock, leaning forward from the hips, the free leg up behind, one hand on the silk, the
                // other arm reaching forward.
                p.footL = {0.02f, 0.1f, 0.06f};
                p.footR = {-sk.hipHalf, sk.hipY - sk.ankleY + 0.1f * legs, -0.9f * legs};
                p.footPitchR = -1.1f;
                p.kneeR = {0, -0.2f, -1};
                p.hipPitch = 0.3f;
                p.handR = {-0.04f, sk.shoulderY + 0.9f * reach, 0.1f * reach};
                p.handL = {sk.shoulderHalf + 0.3f * reach, sk.shoulderY + 0.3f * reach, 0.9f * reach};
                p.chestPitch = -0.2f;
                p.headPitch = -0.35f;
                break;
            }
            case kTuck: {
                // Rolling down: tucked, the hands on the silk over the head.
                p.handL = {0.05f, sk.shoulderY + 0.8f * reach, 0.05f};
                p.handR = {-0.05f, sk.shoulderY + 0.8f * reach, 0.05f};
                p.footL = {sk.hipHalf, sk.hipY - sk.ankleY + 0.2f * sk.thigh, 0.75f * sk.thigh};
                p.footR = {-sk.hipHalf, sk.hipY - sk.ankleY + 0.2f * sk.thigh, 0.75f * sk.thigh};
                p.kneeL = p.kneeR = {0, 0.3f, 1};
                p.footPitchL = p.footPitchR = -0.9f;
                p.chestPitch = 0.2f;
                break;
            }
            case kAngel: {
                // Wrapped at the waist, the back arched, the arms open wide and back, the legs long behind.
                p.footL = {sk.hipHalf * 0.5f, sk.hipY - sk.ankleY - legs * 0.95f, -0.3f * legs};
                p.footR = {-sk.hipHalf * 0.5f, sk.hipY - sk.ankleY - legs * 0.95f, -0.3f * legs};
                p.footPitchL = p.footPitchR = -1.0f;
                p.handL = {sk.shoulderHalf + 0.85f * reach, sk.shoulderY + 0.3f * reach, -0.3f * reach};
                p.handR = {-sk.shoulderHalf - 0.85f * reach, sk.shoulderY + 0.3f * reach, -0.3f * reach};
                p.chestPitch = -0.35f;
                p.hipPitch = -0.15f;
                p.headPitch = -0.45f;
                break;
            }
        }
        return p;
    }
    static dance::DancePose silksPose(const dance::Skeleton& sk, double rel, double beat, double drop, double outAt) {
        const Hold h = keyed(rel);
        dance::DancePose p = h.k > 0 ? dance::mix(kindPose(sk, h.a, beat), kindPose(sk, h.b, beat), h.k) : kindPose(sk, h.a, beat);
        // The star drop: the split upside down from the fall to two bars on.
        const double sd = drop > -1e8 ? drop : kStarAt;
        const float inv = smooth(span(rel, sd, sd + 0.5)) * (1 - smooth(span(rel, sd + 4.0, sd + 5.5)));
        if (inv > 0) p = dance::mix(p, kindPose(sk, kInv, beat), inv);
        if (rel >= outAt - 0.5) p = dance::mix(p, kindPose(sk, kClimb, beat), smooth(span(rel, outAt - 0.5, outAt)));
        p.mouth = 0.35f;
        p.brow = 0.5f;
        p.fist = 0.7f;
        return p;
    }

    static constexpr float kStarDrop = 0.5f;
    float x_ = -0.8f, z_ = 0, top_ = 6, hang_ = 0, lift_ = 0, g_ = 1.4f, omega_ = 0, twist_ = 0;
    V3 pelvis_{};
    bool upside_ = true, air_ = false;
    double S_ = 0, out_ = 1e18, dropAt_ = -1e9, lastDrop_ = 0, beat_ = 0, rel_ = 0;
    dance::Skeleton sk_{};
};

// ---- the teeterboard
//
// Two dancers, two towers, one board. One stands on the board's low end; the other jumps from their tower onto the
// high end (landing on the bar line), which throws the first up into a back somersault onto their own tower behind
// them. Then the other way round: four times (a tuck, a tuck with a full twist, a layout, a double; a drop makes the
// next one a double), then down from the tower, ta-da.

class TeeterAct final : public Act {
public:
    TeeterAct(int id, const std::vector<Who>& who, const Ctx& c) : Act(Trick::Teeter, id) {
        // Role 0 on the left (starts on the board), 1 on the right (starts on the tower).
        const int a = who[0].x <= who[1].x ? 0 : 1;
        for (int i : {a, 1 - a}) {
            floor.push_back(who[std::size_t(i)].seed);
            sk_[floor.size() - 1] = who[std::size_t(i)].sk;
            size_[floor.size() - 1] = who[std::size_t(i)].size;
        }
        name = "teeter (" + who[std::size_t(a)].name + " and " + who[std::size_t(1 - a)].name + ")";
        bx_ = std::clamp(0.5f * (who[0].x + who[1].x), -0.4f, 0.4f);
        z_ = std::clamp(0.05f, c.cam ? c.cam->floorBack + 0.4f : -0.4f, 0.1f);
        startT_ = c.t;
        ang_ = kTilt;  // the left end down
        top_ = frameTop(c.cam, bx_, z_);
    }

    void step(const Ctx& c, const std::vector<const Who*>& who) override {
        if (!who[0] || !who[1]) {
            done = true;
            return;
        }
        const double beat = c.m.beat;
        beat_ = beat;
        for (int r = 0; r < 2; ++r) {
            cueOn[std::size_t(r)] = true;
            cues[std::size_t(r)].stunt = {};
            cues[std::size_t(r)].crowd = true;
            cues[std::size_t(r)].role = "teeterboard";
            cues[std::size_t(r)].facing = r == 0 ? kPi * 0.5f : -kPi * 0.5f;
        }
        const V3 spot[2] = {{bx_ - kHalf, 0, z_}, {towerX(1) + 0.3f, 0, z_ + 0.25f}};
        if (S_ < 0) {
            bool there = true;
            for (int r = 0; r < 2; ++r) {
                cues[std::size_t(r)].x = spot[r].x;
                cues[std::size_t(r)].z = spot[r].z;
                cues[std::size_t(r)].pose = nullptr;
                there = there && std::hypot(who[std::size_t(r)]->x - spot[r].x, who[std::size_t(r)]->z - spot[r].z) < 0.08f;
            }
            if (there || c.t - startT_ > 6.0) S_ = nextBar(c.m, 1.0);
            return;
        }
        const double rel = beat - S_;
        rel_ = rel;
        if (rel >= kEnd || (stopAsked < 1e17 && rel < 3.0)) {
            done = true;
            return;
        }
        if (c.m.drop > 0.9 && lastDrop_ < 0.5) dropAt_ = rel;
        lastDrop_ = c.m.drop;
        // Each throw's flight: as long as the frame's height lets it be (the pelvis rises g T^2 / 8 over the line
        // from the board to the tower), up to the next jumper's landing two beats on. Set at each throw.
        for (int k = 0; k < kLaunches; ++k) {
            const double hit = 4.0 + 4.0 * k;
            if (rel >= hit) continue;
            const float s = size_[k % 2 == 0 ? 0 : 1];
            const float room = std::max(0.2f * s, top_ - 0.12f - 1.0f * s - towerTop(0).y);
            const double tMax = std::sqrt(8.0 * room / gravityPerBeat(c.spb, s));
            landAt_[k] = hit + kKick + std::clamp(tMax, 1.0, 2.0 - kKick);
            spb_ = c.spb;
        }
        // The board: tipped at each landing (4, 8, 12, 16), fast.
        ang_ = kTilt;
        for (int k = 0; k < kLaunches; ++k) {
            const double hit = 4.0 + 4.0 * k;
            if (rel >= hit) ang_ = (k % 2 == 0) ? -kTilt : kTilt;
            // (Pushed down by the jumper's landing at about the speed they land with: steadily, a fifth of a beat.)
            if (rel >= hit && rel < hit + kKick) {
                const float u = span(rel, hit, hit + kKick);
                const float from = (k % 2 == 0) ? kTilt : -kTilt;
                ang_ = from + (-from - from) * u;
            }
        }
        for (int r = 0; r < 2; ++r) place(r, rel, beat);
    }

    void props(std::vector<dance::BodyPart>& out) const override {
        if (S_ < 0) return;
        const float k = 0.5f * (size_[0] + size_[1]);
        const dance::Rgb wood{0.62f, 0.38f, 0.18f}, red{0.8f, 0.12f, 0.15f}, gold{0.9f, 0.7f, 0.25f}, dark{0.15f, 0.15f, 0.18f};
        // The fulcrum (a red A-frame) and the board (a plank, padded ends).
        const V3 piv{bx_, kPivot * k, z_};
        for (float sx : {-1.0f, 1.0f})
            for (float dz : {-0.1f, 0.1f})
                out.push_back(capsule(V3{bx_ + sx * 0.1f * k, 0, z_ + dz * k}, piv + V3{0, 0, dz * k}, 0.016f * k, 0.016f * k, red, kShiny));
        out.push_back(capsule(piv + V3{0, 0, -0.11f * k}, piv + V3{0, 0, 0.11f * k}, 0.022f * k, 0.022f * k, gold, kShiny));
        const V3 e0 = endAt(0), e1 = endAt(1);
        const V3 along = dance::normalize(e1 - e0, V3{1, 0, 0});
        dance::Frame f;
        f.x = along;
        f.y = {-along.y, along.x, 0};
        f.z = {0, 0, 1};
        const float th = 0.04f * k;
        out.push_back(box((e0 + e1) * 0.5f - f.y * (0.5f * th), dance::length(e1 - e0) + 0.04f * k, th, 0.24f * k, wood, kMatte, f));
        for (const V3& e : {e0, e1}) out.push_back(box(e + along * ((e.x < bx_ ? 1.0f : -1.0f) * 0.07f * k) + f.y * 0.004f, 0.13f * k, 0.012f * k, 0.22f * k, red, kMatte, f));
        // The towers: a column with a round padded top, gold bands.
        for (int s = 0; s < 2; ++s) {
            const float x = towerX(s), h = kTower * k;
            out.push_back(box({x, 0.5f * (h - 0.04f * k), z_}, 0.16f * k, h - 0.04f * k, 0.16f * k, dark, kMatte));
            out.push_back(box({x, h - 0.02f * k, z_}, 0.26f * k, 0.04f * k, 0.26f * k, red, kMatte));
            for (int i = 1; i < 4; ++i) out.push_back(box({x, h * float(i) / 4.0f, z_}, 0.17f * k, 0.015f * k, 0.17f * k, gold, kShiny));
        }
    }

    void keepOuts(std::vector<KeepOut>& out) const override {
        out.push_back({towerX(0) - 0.2f, z_, 0.55f, towerX(1) + 0.4f, z_});
    }

    // Probes (tests): each performer's pelvis (in the air: falling at g).
    void probe(std::vector<Probe>& out) const override {
        if (!placed_) return;
        for (int r = 0; r < 2; ++r) out.push_back({r, pel_[r], air_[r], gravityPerBeat(spb_, size_[r]), false});
    }

private:
    static constexpr float kHalf = 0.55f, kPivot = 0.14f, kTower = 0.5f;
    static constexpr float kTilt = 0.23f;  // the board's tilt (radians; + the left end down)
    static constexpr int kLaunches = 4;
    static constexpr double kEnd = 25.0;
    static constexpr double kKick = 0.2;  // beats the board takes to tip, throwing the flyer

    float towerX(int s) const { return bx_ + (s == 0 ? -1.0f : 1.0f) * (kHalf + 0.36f) * 0.5f * (size_[0] + size_[1]); }
    // The top of the board's end (world), side 0 left.
    V3 endAt(int s) const {
        const float k = 0.5f * (size_[0] + size_[1]);
        const float sx = s == 0 ? -1.0f : 1.0f;
        return {bx_ + sx * kHalf * k * std::cos(ang_), kPivot * k + 0.01f * k + sx * kHalf * k * std::sin(ang_), z_};
    }
    V3 towerTop(int s) const {
        const float k = 0.5f * (size_[0] + size_[1]);
        return {towerX(s), kTower * k, z_};
    }

    // Where performer r is: on their tower, jumping onto their end of the board, standing on it, flying. Every jump
    // and flight is a parabola of the pelvis under the act's gravity (kGravity times their size; Peter 2026-12-19,
    // "the physics should be realistic"), turning at a steady rate: the somersaults off the board take what time the
    // frame's height allows (up to the two beats to the next landing), the board tipping up under them first.
    void place(int r, double rel, double beat) {
        Cue& q = cues[std::size_t(r)];
        const float s = size_[r];
        const dance::Skeleton sk = sk_[r];
        const float yaw = r == 0 ? kPi * 0.5f : -kPi * 0.5f;
        const float g = gravityPerBeat(spb_, s);
        q.facing = yaw;
        // The pelvis over a sole (standing, the knees as the pose bends them).
        auto over = [&](V3 sole, double at) { return sole + V3{0, (sk.hipY + teeterPose(sk, at, beat, r, landAt_).hip.y) * s, 0}; };
        // A jump from sole a (leaving at t0) to sole b (landing at t1), at `rel`.
        auto jump = [&](V3 a, V3 b, double t0, double t1) {
            const float u = span(rel, t0, t1);
            return ballisticAt(over(a, t0), over(b, t1), t1 - t0, u, g);
        };
        V3 pel{};
        float pitch = 0, twist = 0;
        air_[r] = false;
        // Setup: role 0 steps onto the left end (0-1); role 1 jumps up onto the right tower (1-2.5).
        const V3 groundR{towerX(1) + 0.3f, 0, z_ + 0.25f};
        if (r == 0) pel = over(dance::lerp(V3{bx_ - kHalf * s, 0, z_}, endAt(0), smooth(span(rel, 0.0, 1.0))), rel);
        else if (rel < 1.0) pel = over(groundR, rel);
        else if (rel < 2.5) {
            pel = jump(groundR, towerTop(1), 1.0, 2.5);
            air_[r] = true;
        } else pel = over(towerTop(1), rel);
        // Launches: k even: role 1 jumps down (3 -> 4), role 0 flies to tower 0; odd: the other way round.
        for (int k = 0; k < kLaunches; ++k) {
            const double hit = 4.0 + 4.0 * k;
            const int jumper = k % 2 == 0 ? 1 : 0, flyer = 1 - jumper;
            if (rel < hit - 1.0) break;
            if (r == jumper) {
                if (rel < hit) {
                    pel = jump(towerTop(r), endAt(r), hit - 1.0, hit);
                    air_[r] = true;
                } else {
                    pel = over(endAt(r), rel);
                    air_[r] = false;
                }
            } else if (r == flyer) {
                const double up = hit + kKick, land = landAt_[k];
                if (rel < up) {
                    pel = over(endAt(r), rel);  // (riding the board's end up)
                    air_[r] = false;
                } else if (rel < land) {
                    const bool dbl = (k == 3) || (dropAt_ > hit - 4.0 && dropAt_ <= hit);
                    pel = jump(endAt(r), towerTop(r), up, land);
                    air_[r] = true;
                    // Back somersaults (backwards: they fly back to the tower behind them), at a steady rate.
                    const float u = span(rel, up, land);
                    pitch = -kTau * (dbl ? 2.0f : 1.0f) * u;
                    if (k == 1) twist = kTau * u;
                } else {
                    // Landed: whole turns, back to none (a stunt eased off turns by a share of its pitch).
                    pel = over(towerTop(r), rel);
                    air_[r] = false;
                }
            }
        }
        // Down: from the tower (or the board) to the floor in front, on the bar line 20; ta-da, bow.
        const int onTower = (kLaunches - 1) % 2 == 0 ? 0 : 1;  // (the last flyer: it teleported, flyer and jumper mixed up, before 2026-12-19)
        if (rel >= 18.0) {
            const V3 from = r == onTower ? towerTop(r) : endAt(r);
            const V3 to{r == 0 ? bx_ - 0.45f : bx_ + 0.45f, 0, z_ + 0.4f};
            if (rel < 19.0) pel = over(from, rel);
            else if (rel < 20.0) {
                pel = jump(from, to, 19.0, 20.0);
                air_[r] = true;
            } else {
                pel = over(to, rel);
                air_[r] = false;
            }
            q.x = to.x;
            q.z = to.z;
        } else {
            q.x = r == 0 ? bx_ - kHalf : towerX(1);
            q.z = z_;
        }
        const dance::DancePose pose = teeterPose(sk, rel, beat, r, landAt_);
        pel_[r] = pel;
        placed_ = true;
        q.crowd = !(rel >= 0.5 && rel < 20.0);
        q.stunt.on = rel < 20.5 ? smooth(span(rel, 0.0, 0.3)) : 1 - smooth(span(rel, 20.5, 21.0));
        q.stunt.anchor = DancerRun::Anchor::Pelvis;
        q.stunt.at = pel;
        q.stunt.yaw = rel >= 20.0 ? yaw * (1 - smooth(span(rel, 20.0, 20.8))) : yaw + twist;
        q.stunt.pitch = pitch;
        if (rel >= 20.0) q.facing = q.stunt.yaw;
        q.pose = [pose](double) { return pose; };
    }

    static dance::DancePose teeterPose(const dance::Skeleton& sk, double rel, double beat, int r, const double* landAt) {
        dance::DancePose p = dance::restPose(sk);
        const float reach = sk.upperArm + sk.forearm;
        if (rel >= 20.0) return finish(sk, rel, 20.0, beat);
        // Waiting on the board: arms up ready, knees soft; on the tower: arms back, then up for the jump.
        const V3 upL{sk.shoulderHalf + 0.3f * reach, sk.shoulderY + 0.85f * reach, 0.05f};
        p.handL = upL;
        p.handR = {-upL.x, upL.y, upL.z};
        p.hip.y = -0.02f;
        for (int k = 0; k < kLaunches; ++k) {
            const double hit = 4.0 + 4.0 * k;
            const int jumper = k % 2 == 0 ? 1 : 0;
            if (r == jumper) {
                // The jump down onto the board: arms swing up, knees up, landing deep.
                const float land = std::sin(kPi * span(rel, hit, hit + 0.6));
                p.hip.y -= 0.1f * land;
                const float tuck = std::sin(kPi * span(rel, hit - 0.9, hit - 0.1));
                if (tuck > 0) p = dance::mix(p, tuckPose(sk, 0.5f), tuck * 0.6f);
            } else {
                // Thrown: tight tuck in the air (the layout, k 2, straight, arms out), landing on the tower.
                const double up = hit + kKick, land = landAt[k];
                const float u = span(rel, up, land);
                if (rel >= up && rel < land) {
                    if (k == 2) {
                        p = starPose(sk, 0.35f);
                    } else {
                        p = tuckPose(sk, std::sin(kPi * span(u, 0.05f, 0.95f)));
                    }
                }
                const float dip = std::sin(kPi * span(rel, land, land + 0.6));
                p.hip.y -= 0.09f * dip;
            }
        }
        if (rel >= 18.0 && rel < 20.0) p = dance::mix(p, starPose(sk, 0.8f), std::sin(kPi * span(rel, 19.0, 20.0)));
        p.mouth = 0.4f;
        p.brow = 0.5f;
        return p;
    }

    dance::Skeleton sk_[2]{};
    float size_[2] = {1, 1};
    float bx_ = 0, z_ = 0, ang_ = 0.23f, top_ = 2.4f;
    double S_ = -1, startT_ = 0, beat_ = 0, rel_ = 0, dropAt_ = -1e9, lastDrop_ = 0, spb_ = 60.0 / 110.0;
    double landAt_[kLaunches] = {6, 10, 14, 18};
    V3 pel_[2];
    bool air_[2] = {false, false}, placed_ = false;
};

}  // namespace

std::unique_ptr<Act> makeWheel(int id, const std::vector<Who>& who, const Ctx& c) { return std::make_unique<WheelAct>(id, who, c); }
std::unique_ptr<Act> makeSilks(int id, const Ctx& c, std::uint32_t seed) { return std::make_unique<SilksAct>(id, c, seed); }
std::unique_ptr<Act> makeTeeter(int id, const std::vector<Who>& who, const Ctx& c) { return std::make_unique<TeeterAct>(id, who, c); }

}  // namespace reforce::engine::circus
