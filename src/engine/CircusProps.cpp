// reforce extension: circus tricks with props (engine/Circus.hpp; docs/dancers-design.md "Circus tricks"): LED and
// fire poi and a unicycle.
#include <algorithm>
#include <cmath>
#include <memory>

#include "engine/CircusAct.hpp"

namespace reforce::engine::circus {

namespace {

dance::Rgb hue(float h, float sat = 0.85f) {
    h = h - std::floor(h);
    const float r = clamp01(std::fabs(h * 6 - 3) - 1), g = clamp01(2 - std::fabs(h * 6 - 2)), b = clamp01(2 - std::fabs(h * 6 - 4));
    return {1 - sat + sat * r, 1 - sat + sat * g, 1 - sat + sat * b};
}

// ---- poi

class PoiAct final : public Act {
public:
    PoiAct(Trick t, int id, const std::vector<Who>& who, const Ctx& c) : Act(t, id) {
        floor.push_back(who[0].seed);
        name = std::string(t == Trick::Fire ? "fire poi" : "poi") + " (" + who[0].name + ")";
        x_ = who[0].x;
        z_ = who[0].z;
        S_ = nextBar(c.m, 1.0);
        seed_ = who[0].seed;
    }

    void step(const Ctx& c, const std::vector<const Who*>& who) override {
        if (!who[0]) {
            done = true;
            return;
        }
        const double beat = c.m.beat;
        if (stopAsked < 1e17 && end_ > stopAsked + 8) end_ = std::max(S_ + 8, std::ceil((stopAsked - S_) / 4.0) * 4.0 + S_ + 4);
        if (c.m.drop > 0.9 && lastDrop_ < 0.5 && beat > S_) dropAt_ = beat;  // a drop: flowers, fast, for 2 bars
        lastDrop_ = c.m.drop;
        if (beat >= end_ + 1.0) {
            done = true;
            return;
        }
        Cue& q = cues[0];
        cueOn[0] = true;
        q.x = x_;
        q.z = z_;
        q.facing = std::nanf("");
        q.role = trick == Trick::Fire ? "fire poi" : "poi";
        q.crowd = true;
        const dance::Skeleton sk = who[0]->sk;
        const double S = S_, E = end_, D = dropAt_;
        const std::uint32_t seed = seed_;
        q.pose = [sk, S, E, D, seed](double b) {
            dance::DancePose p = dance::restPose(sk);
            V3 h[2];
            float a[2];
            pattern(b, S, D, seed, h, a);
            const float k = smooth(span(b, S - 1.0, S)) * (1 - smooth(span(b, E, E + 1.0)));
            p.handL = dance::lerp(p.handL, h[0], k);
            p.handR = dance::lerp(p.handR, h[1], k);
            const double ph = b - std::floor(b);
            p.hip.y = -0.02f * float(0.5 + 0.5 * std::cos(kTau * ph)) * k;
            p.hipRoll = 0.04f * float(std::sin(kPi * b)) * k;
            p.chestRoll = -0.03f * float(std::sin(kPi * b)) * k;
            p.footL.x *= 1.3f;
            p.footR.x *= 1.3f;
            p.fist = 0.8f;
            p.mouth = 0.25f;
            p.headPitch = -0.05f;
            return p;
        };
    }

    void settle(double beat) override {
        beat_ = beat;
        const DancerRun* r = runs[0];
        if (!r || !hands[0].any()) return;
        V3 h[2];
        float a[2];
        pattern(beat, S_, dropAt_, seed_, h, a);
        const float yaw = r->facing(), size = hands[0].size();
        const V3 ex{std::cos(yaw), 0, -std::sin(yaw)}, ey{0, 1, 0};
        const float k = smooth(span(beat, S_ - 0.5, S_)) * (1 - smooth(span(beat, end_, end_ + 1.0)));
        const float longer = beat >= dropAt_ && beat < dropAt_ + 8.0 ? 1.6f : 1.0f;  // (a drop: long trails)
        const float keep = (trick == Trick::Fire ? 0.4f : 0.6f) * longer;
        auto headAt = [&](V3 palm, float ang) {
            const V3 hang{0, -1, 0};
            const V3 dir = dance::normalize(dance::lerp(hang, ex * std::cos(ang) + ey * std::sin(ang), k), hang);
            return palm + dir * (kTether * size);
        };
        for (int s = 0; s < 2; ++s) {
            // (Side 0 the body's left hand: palmsWorld[0].) The poi swings in the picture's plane; before and after,
            // it hangs.
            const V3 palm = hands[0].now(s).o;
            // In-between points since the last frame (the pattern's own angles, the palm moved straight): a frame
            // apart, a poi turns about 30 degrees, which drew the trail as a polygon.
            if (lastBeat_ > -1e8 && beat > lastBeat_ && beat - lastBeat_ < 0.25)
                for (int i = 1; i < kSub; ++i) {
                    const double b = lastBeat_ + (beat - lastBeat_) * i / kSub;
                    V3 hh[2];
                    float aa[2];
                    pattern(b, S_, dropAt_, seed_, hh, aa);
                    trail_[s].add(b, headAt(dance::lerp(palm_[s], palm, float(i) / kSub), aa[s]), keep);
                }
            palm_[s] = palm;
            head_[s] = headAt(palm, a[s]);
            trail_[s].add(beat, head_[s], keep);
        }
        lastBeat_ = beat;
        on_ = k;
    }

    void props(std::vector<dance::BodyPart>& out) const override {
        if (!runs[0]) return;
        const float size = hands[0].size(), gone = 1 - span(beat_, end_ + 0.5, end_ + 1.0);
        if (gone <= 0) return;
        for (int s = 0; s < 2; ++s) {
            out.push_back(capsule(palm_[s], head_[s], 0.004f * size, 0.004f * size, {0.15f, 0.15f, 0.17f}, kMatte, false));
            if (trick == Trick::Fire)
                out.push_back(ball(head_[s], 0.03f * size * gone, {0.12f, 0.1f, 0.09f}, kMatte));
            else
                out.push_back(ball(head_[s], 0.034f * size * gone, color(s), kLed, false));
        }
    }

    void fx(std::vector<stagefx::Streak>& streaks, std::vector<stagefx::SparkLight>& lights) const override {
        if (!runs[0] || on_ <= 0.01f) return;
        const float size = hands[0].size();
        for (int s = 0; s < 2; ++s) {
            if (trick == Trick::Fire) {
                // Flame: a white-hot core in a long orange tail; the wick's glow lights the dancer warm.
                trail_[s].draw(streaks, {1.0f, 0.42f, 0.08f}, 0.11f * size, 1.7f * on_);
                trail_[s].draw(streaks, {1.0f, 0.85f, 0.45f}, 0.045f * size, 1.5f * on_);
                stagefx::Streak d;
                d.kind = stagefx::Streak::Dot;
                d.a = d.b = head_[s];
                d.widthA = d.widthB = 0.06f * size;
                d.color = {1.0f, 0.7f, 0.3f};
                d.bright = 1.5f * on_;
                streaks.push_back(d);
                stagefx::SparkLight l;
                l.p = head_[s];
                l.level = 0.9f * on_;
                l.color = {1.0f, 0.55f, 0.2f};
                l.falloff = 8.0f;
                lights.push_back(l);
            } else {
                trail_[s].draw(streaks, color(s), 0.07f * size, 1.6f * on_);
                stagefx::SparkLight l;
                l.p = head_[s];
                l.level = 0.5f * on_;
                l.color = color(s);
                l.falloff = 20.0f;
                lights.push_back(l);
            }
        }
    }

    void keepOuts(std::vector<KeepOut>& out) const override { out.push_back({x_, z_, 0.55f}); }

private:
    static constexpr float kTether = 0.27f;
    static constexpr int kSub = 4;

    // The hands (chest frame) and the poi's angles in the picture's plane (0: out to the body's left, + up) at beat b.
    // A new pattern every two bars: wheels together, split time, butterfly, flowers (4 petals: the hand circles one
    // way, the poi three times as fast the other), then reels (one forward, one back); a drop: flowers, with long trails.
    static int patAt(double b, double S, double drop, std::uint32_t seed) {
        const double rel = std::max(0.0, b - S);
        int pat = int(rel / 8.0) % 5;
        if (int(rel / 8.0) >= 5) pat = int((seed >> 4) + std::uint32_t(rel / 8.0)) % 5;
        if (b >= drop && b < drop + 8.0) pat = 3;
        return pat;
    }
    // The pattern at beat b, eased over a beat from the one before when it has just changed (the hands from one
    // place to the next, each poi's angle the shorter way round: a jump drew a straight chord in the trail).
    static void pattern(double b, double S, double drop, std::uint32_t seed, V3 h[2], float a[2]) {
        const int now = patAt(b, S, drop, seed), before = patAt(b - 1.0, S, drop, seed);
        one(b, now, h, a);
        if (now == before) return;
        double lo = b - 1.0, hi = b;  // when it changed
        for (int i = 0; i < 12; ++i) {
            const double mid = 0.5 * (lo + hi);
            (patAt(mid, S, drop, seed) == now ? hi : lo) = mid;
        }
        const float w = smooth(float(b - hi));
        V3 h0[2];
        float a0[2];
        one(b, before, h0, a0);
        for (int s = 0; s < 2; ++s) {
            h[s] = dance::lerp(h0[s], h[s], w);
            const float d = std::remainder(a[s] - a0[s], kTau);
            a[s] = a0[s] + d * w;
        }
    }
    static void one(double b, int pat, V3 h[2], float a[2]) {
        const float th = kTau * float(b);  // a turn a beat
        const float sh = 0.15f;
        for (int s = 0; s < 2; ++s) {
            const float sx = s == 0 ? 1.0f : -1.0f;  // (s 0: the body's left, +x)
            V3 c{sx * (sh + 0.08f), -0.06f, 0.2f};
            float ang = th, hr = 0.035f;
            switch (pat) {
                case 0: ang = th; break;                              // wheels, together (both clockwise on screen)
                case 1: ang = th + (s == 0 ? 0.0f : kPi); break;      // split time
                case 2:                                               // butterfly: mirrored, hands together
                    c = {sx * 0.05f, -0.02f, 0.22f};
                    ang = s == 0 ? th : kPi - th;
                    hr = 0.015f;
                    break;
                case 3: {                                             // antispin flowers
                    // (Not faster on a drop: three poi turns a hand turn is already 2.75 turns a second at 110 BPM;
                    // twice that strobes into a polygon at 30 fps. The drop's trails are longer instead.)
                    const float hand = 0.5f * th * sx;
                    c = c + V3{0.09f * std::cos(hand), 0.09f * std::sin(hand), 0};
                    ang = -3.0f * hand + (s == 0 ? 0.0f : kPi);
                    hr = 0;
                    break;
                }
                default: ang = s == 0 ? th : -th + kPi; break;        // reels: one each way
            }
            h[s] = c + V3{hr * std::cos(ang), hr * std::sin(ang), 0};
            a[s] = ang;
        }
    }
    dance::Rgb color(int s) const { return hue(float(std::floor(beat_ / 4.0)) * 0.13f + (s ? 0.5f : 0.0f), 0.9f); }

    float x_ = 0, z_ = 0;
    double S_ = 0, end_ = 1e18, dropAt_ = -1e9, lastDrop_ = 0, beat_ = 0, lastBeat_ = -1e9;
    std::uint32_t seed_ = 0;
    V3 palm_[2]{}, head_[2]{};
    Trail trail_[2];
    float on_ = 0;

public:
    void setEnd() { end_ = S_ + 64.0; }
};

// ---- unicycle

class UnicycleAct final : public Act {
public:
    UnicycleAct(int id, const std::vector<Who>& who, const Ctx& c) : Act(Trick::Unicycle, id) {
        floor.push_back(who[0].seed);
        name = "unicycle (" + who[0].name + ")";
        z_ = 0.22f;
        L_ = c.left ? c.left(z_) + 0.3f : -1.5f;
        R_ = c.right ? c.right(z_) - 0.3f : 1.5f;
        dir_ = who[0].x <= 0 ? 1 : -1;
        x0_ = dir_ > 0 ? L_ : R_;
        sk_ = who[0].sk;
        size_ = who[0].size;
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
        q.role = "unicycle";
        q.crowd = true;
        q.facing = std::nanf("");
        q.stunt = {};
        if (S_ < 0) {  // to the end of the lane, then up on it on the bar line
            q.x = x0_;
            q.z = z_;
            q.pose = nullptr;
            if (std::hypot(w.x - x0_, w.z - z_) < 0.08f || c.t - startT_ > 6.0) S_ = nextBar(c.m, 1.0);
            return;
        }
        const double rel = beat - S_;
        const int crossings = 4;
        if (stopAsked < 1e17 && !stopped_) {
            stopped_ = true;
            last_ = std::min(last_, std::max(1, int(std::ceil((stopAsked - S_) / kCross))));
        }
        const int n = std::min(crossings, last_);
        if (rel >= n * kCross + 4.0) {
            done = true;
            return;
        }
        const State st = at(rel, n);
        x_ = st.x;
        yaw_ = st.yaw;
        wheel_ = st.wheel;
        on_ = st.on;
        q.x = st.x;
        q.z = z_;
        q.facing = st.yaw;
        const float seat = seatY(sk_);
        // A little wobble side to side: rider and unicycle lean together, about the tire's contact with the floor.
        roll_ = 0.05f * std::sin(float(beat) * kPi * 0.5f);
        const V3 fwd{std::sin(st.yaw), 0, std::cos(st.yaw)};
        q.stunt.on = st.on;
        q.stunt.anchor = DancerRun::Anchor::Pelvis;
        q.stunt.at = V3{st.x, 0, z_} + turn(V3{0, seat * w.size, 0}, fwd, roll_ * st.on);
        q.stunt.yaw = st.yaw;
        q.stunt.roll = roll_;
        // (No slip: the wheel turns by the distance rolled along the way it faces over its radius.)
        if (lastBeat_ > -1e8 && beat > lastBeat_) {
            const float along = (st.x - lastX_) * fwd.x, turned = -(st.wheel - lastWheel_) * kWheelR * size_;
            slip_ = std::fabs(along - turned) / float(beat - lastBeat_);
        }
        lastBeat_ = beat;
        lastX_ = st.x;
        lastWheel_ = st.wheel;
        const dance::Skeleton sk = sk_;
        const float wheel = st.wheel, look = st.look;
        const double S = S_;
        q.pose = [sk, wheel, look, S](double b) { return ridePose(sk, wheel, look, b, S); };
    }

    void props(std::vector<dance::BodyPart>& out) const override {
        if (S_ < 0 || on_ <= 0.01f) return;
        const std::size_t first = out.size();
        const float k = size_ * smooth(on_ * 1.5f);
        const V3 fwd{std::sin(yaw_), 0, std::cos(yaw_)}, side{std::cos(yaw_), 0, -std::sin(yaw_)};
        const V3 hub{x_, kWheelR * k, z_};
        const dance::Rgb tire{0.08f, 0.08f, 0.09f}, rim{0.85f, 0.86f, 0.9f}, frame{0.85f, 0.12f, 0.18f};
        ring(out, hub, fwd, V3{0, 1, 0}, kWheelR * k - 0.012f * k, 0.014f * k, tire, kMatte, 20);
        ring(out, hub, fwd, V3{0, 1, 0}, kWheelR * k - 0.03f * k, 0.006f * k, rim, kShiny, 20, false);
        for (int i = 0; i < 6; ++i) {  // spokes
            const float a = wheel_ + kPi * float(i) / 3.0f;
            const V3 e = fwd * std::cos(a) + V3{0, std::sin(a), 0};
            out.push_back(capsule(hub, hub + e * ((kWheelR - 0.03f) * k), 0.0025f * k, 0.0025f * k, rim, kShiny, false));
        }
        // The fork either side of the wheel up to the seat post and the saddle under the rider.
        const float seat = seatY(sk_) * k;
        const V3 crown = hub + V3{0, kWheelR * k + 0.03f * k, 0};
        for (float s : {-1.0f, 1.0f}) out.push_back(capsule(hub + side * (0.03f * k * s), crown + side * (0.025f * k * s), 0.009f * k, 0.009f * k, frame, kShiny));
        out.push_back(capsule(crown - side * (0.03f * k), crown + side * (0.03f * k), 0.011f * k, 0.011f * k, frame, kShiny));
        const V3 under{x_, seat - 0.07f * k, z_};
        out.push_back(capsule(crown, under, 0.011f * k, 0.011f * k, rim, kShiny));
        dance::BodyPart sad = capsule(under - fwd * (0.06f * k), under + fwd * (0.05f * k), 0.028f * k, 0.022f * k, {0.1f, 0.1f, 0.12f}, kMatte);
        sad.scaleZ = 1.4f;
        out.push_back(sad);
        // Cranks and pedals.
        for (int s = 0; s < 2; ++s) {
            const float a = wheel_ + (s == 0 ? 0.0f : kPi);
            const V3 pedal = hub + fwd * (kCrank * k * std::sin(a)) + V3{0, -kCrank * k * std::cos(a), 0} + side * ((s == 0 ? 1 : -1) * 0.06f * k);
            const V3 root = hub + side * ((s == 0 ? 1 : -1) * 0.035f * k);
            out.push_back(capsule(root, pedal, 0.006f * k, 0.006f * k, rim, kShiny, false));
            out.push_back(capsule(pedal - side * (0.02f * k), pedal + side * (0.02f * k), 0.01f * k, 0.01f * k, {0.15f, 0.15f, 0.15f}, kMatte));
        }
        // Leaning with the rider, about the contact.
        const V3 C{x_, 0, z_};
        const float a = roll_ * on_;
        for (std::size_t i = first; i < out.size(); ++i) {
            dance::Frame& f = out[i].frame;
            f.o = C + turn(f.o - C, fwd, a);
            f.x = turn(f.x, fwd, a);
            f.y = turn(f.y, fwd, a);
            f.z = turn(f.z, fwd, a);
        }
    }

    // Probe 0: (how far the left ankle is from where its pedal puts it, the contact's slip per beat, 0).
    void probe(std::vector<Probe>& out) const override {
        if (S_ < 0 || on_ < 0.999f || feet.empty()) return;
        const V3 fwd{std::sin(yaw_), 0, std::cos(yaw_)}, side{std::cos(yaw_), 0, -std::sin(yaw_)};
        const float k = size_;
        const V3 hub{x_, kWheelR * k, z_};
        const float a = wheel_;
        const V3 pedal = hub + fwd * (kCrank * k * std::sin(a)) + V3{0, -kCrank * k * std::cos(a), 0} + side * (0.065f * k);
        const V3 C{x_, 0, z_};
        const V3 ankle = C + turn(pedal + V3{0, sk_.ankleY * k, 0} - C, fwd, roll_);
        out.push_back({0, V3{dance::length(feet[0][0] - ankle), slip_, 0}, false, 0, false});
    }

    void shadows(std::vector<std::array<float, 4>>& out) const override {
        if (S_ >= 0 && on_ > 0.01f) out.push_back({x_, z_, 0.08f * size_, 0.5f * on_});
    }

    void keepOuts(std::vector<KeepOut>& out) const override {
        if (S_ < 0) return;
        out.push_back({L_, z_, 0.45f, R_, z_});
    }

private:
    static constexpr float kWheelR = 0.19f, kCrank = 0.07f;
    static constexpr double kCross = 16.0;  // a crossing of the lane, 4 bars (riding 12 beats, a turn on the spot 4)
    static float seatY(const dance::Skeleton& sk) {
        return kWheelR - kCrank + sk.ankleY + 0.93f * (sk.thigh + sk.shin) + 0.01f;
    }
    struct State {
        float x = 0, yaw = 0, wheel = 0, on = 0, look = 0;
    };
    State at(double rel, int n) const {
        State s;
        const int i = std::clamp(int(rel / kCross), 0, n - 1);
        const double r = rel - i * kCross;
        const int d = (i % 2 == 0) ? dir_ : -dir_;
        const float a = d > 0 ? L_ : R_, b = d > 0 ? R_ : L_, len = std::fabs(b - a);
        s.on = smooth(span(rel, -1.0, 0.0)) * (1 - smooth(span(rel, n * kCross + 1.0, n * kCross + 2.0)));
        const float yawGo = float(d) * kPi * 0.5f;
        if (rel >= n * kCross) {  // off at the far end: hop down, face the audience
            s.x = b;
            s.yaw = float(-d) * kPi * 0.5f * (1 - smooth(span(rel, n * kCross, n * kCross + 1.0)));
            s.wheel = -float(n) * len / (kWheelR * size_);  // (where it stopped: no snap)
            return s;
        }
        if (r < 12.0) {
            const float u = float(r / 12.0);
            const float e = u < 0.1f ? u * u / 0.2f : u > 0.9f ? 1 - (1 - u) * (1 - u) / 0.2f - 0.1f + 0.1f : u - 0.05f;
            const float f = clamp01(e / 0.9f);
            s.x = a + (b - a) * f;
            s.yaw = yawGo;
            // (Rolling forwards: the front of the wheel goes down; - in the spokes' and cranks' angle.)
            s.wheel = -(std::fabs(s.x - a) + float(i) * len) / (kWheelR * size_);
            s.look = -float(d) * 0.6f;  // (the head to the audience)
        } else {
            // Idling at the end: rocking back and forth, turning round to go back.
            // (Rocking before and after the turn, not through it; the wheel rolls with it, either way round.)
            const float u = float((r - 12.0) / 4.0);
            const float rock = u < 0.25f || u > 0.75f ? 0.03f * size_ * std::sin(kTau * u * 2) : 0.0f;
            const float heading = u < 0.5f ? 1.0f : -1.0f;
            s.x = b + float(d) * rock;
            s.yaw = yawGo + kPi * smooth((u - 0.25f) / 0.5f) * (d > 0 ? 1.0f : -1.0f);
            s.wheel = -(float(i + 1) * len + heading * rock) / (kWheelR * size_);
            s.look = 0;
        }
        return s;
    }
    static dance::DancePose ridePose(const dance::Skeleton& sk, float wheel, float look, double b, double S) {
        dance::DancePose p = dance::restPose(sk);
        // The pelvis up on the saddle, the feet on the pedals (the wheel turns them), body frame: forward +z.
        const float seat = seatY(sk);
        p.hip.y = seat - sk.hipY;
        for (int s = 0; s < 2; ++s) {
            const float a = wheel + (s == 0 ? 0.0f : kPi), sx = s == 0 ? 1.0f : -1.0f;
            V3& f = s == 0 ? p.footL : p.footR;
            f = {sx * 0.065f, kWheelR - kCrank * std::cos(a), kCrank * std::sin(a)};
            (s == 0 ? p.kneeL : p.kneeR) = {sx * 0.15f, 0, 1};
        }
        // Arms out for balance, flapping a little; every other bar a wave to the crowd with the outside arm.
        const float reach = sk.upperArm + sk.forearm;
        const float flap = 0.08f * std::sin(float(b) * kPi);
        const bool wave = std::fmod(std::floor((b - S) / 4.0), 2.0) == 1.0;
        // (Forward and back, a little out: the act is seen side on, where arms straight out to the sides would point
        // at the camera and vanish.)
        p.handL = {sk.shoulderHalf + 0.35f * reach, sk.shoulderY + (0.3f + flap) * reach, 0.75f * reach};
        p.handR = {-sk.shoulderHalf - 0.35f * reach, sk.shoulderY + (0.2f - flap) * reach, -0.7f * reach};
        if (wave) {
            const float w = std::sin(float(b) * kTau);
            V3& h = look < 0 ? p.handL : p.handR;
            const float sx = look < 0 ? 1.0f : -1.0f;
            h = {sx * (sk.shoulderHalf + (0.35f + 0.12f * w) * reach), sk.shoulderY + 0.8f * reach, 0.15f * reach};
        }
        p.hipPitch = 0.04f;
        p.headYaw = look;
        p.mouth = 0.35f;
        p.brow = 0.4f;
        p.fist = 0.1f;
        return p;
    }

    float z_ = 0, L_ = -1, R_ = 1, x0_ = 0, x_ = 0, yaw_ = 0, wheel_ = 0, on_ = 0, size_ = 1, roll_ = 0;
    float lastX_ = 0, lastWheel_ = 0, slip_ = 0;
    double lastBeat_ = -1e9;
    int dir_ = 1, last_ = 99;
    bool stopped_ = false;
    double S_ = -1, startT_ = 0;
    dance::Skeleton sk_{};
};

}  // namespace

std::unique_ptr<Act> makePoi(Trick t, int id, const std::vector<Who>& who, const Ctx& c) {
    auto a = std::make_unique<PoiAct>(t, id, who, c);
    a->setEnd();
    return a;
}
std::unique_ptr<Act> makeUnicycle(int id, const std::vector<Who>& who, const Ctx& c) {
    return std::make_unique<UnicycleAct>(id, who, c);
}

}  // namespace reforce::engine::circus
