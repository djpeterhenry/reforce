// reforce extension: circus aerials (engine/Circus.hpp; docs/dancers-design.md "Circus tricks"): an aerial hoop over
// the crowd (the flying trapeze was dropped 2026-12-19), by a visiting aerialist (the act's own cast, not a dancer
// off the floor). Every body
// is placed by its pelvis (DancerRun::Stunt, Anchor::Pelvis), worked out here from where it holds on (the bar, the
// knees over it, the hands in the catcher's), so moving from one hold to the next never jumps.
#include <algorithm>
#include <cmath>
#include <memory>

#include "engine/CircusAct.hpp"

namespace reforce::engine::circus {

float frameTop(const StageCamera* cam, float x, float z) {
    if (!cam) return 2.4f;
    float lo = 0.5f, hi = 8.0f;
    for (int i = 0; i < 24; ++i) {
        const float mid = 0.5f * (lo + hi);
        const V3 s = projectStage(*cam, {x, mid, z});
        if (!std::isfinite(s.y) || s.y < 0.0f) hi = mid;
        else lo = mid;
    }
    return lo;
}

namespace {

// Arms straight overhead holding a bar (chest frame), the hands a little apart.
void armsUp(dance::DancePose& p, const dance::Skeleton& sk, float apart = 0.07f) {
    const float reach = sk.upperArm + sk.forearm;
    p.handL = {apart, sk.shoulderY + 0.96f * reach, 0.0f};
    p.handR = {-apart, sk.shoulderY + 0.96f * reach, 0.0f};
    p.fist = 0.9f;
}
// Hanging from a bar by the hands: the bar in front of the face, the head back. (A cartoon's arms overhead don't
// reach past the top of its head: held straight up, the bar went through it; 2026-12-19.) The body hangs leaning
// back under the bar, by hangLean.
void barInFront(dance::DancePose& p, const dance::Skeleton& sk, float apart = 0.07f) {
    const float reach = sk.upperArm + sk.forearm;
    armsUp(p, sk, apart);
    p.handL.y = p.handR.y = sk.shoulderY + 0.5f * reach;
    p.handL.z = p.handR.z = 0.85f * reach;
    p.headPitch = -0.3f;
}
// ---- the aerial hoop
//
// A lyra routine (Peter 2026-12-19: "make the aerial hoop moves look more realistic", "longer routines with more
// tricks"). Each hold says which part of the body is on the bar (the hands, the seat, the feet, the lower back, the
// knees) and how the body is turned; the body is placed by that point, so going from one hold to the next turns the
// body about the bar (a pullover goes round it, a back balance rolls back into the knee hang) instead of sliding
// through it. The hoop hangs from a swivel: it spins up when the aerialist pushes it and runs down slowly; it sways on
// its rope when the body's weight moves, and bounces a little on a drop.

class HoopAct final : public Act {
public:
    HoopAct(int id, const Ctx& c, std::uint32_t seed) : Act(Trick::Hoop, id) {
        cast.push_back({seed, 0});
        name = "hoop";
        // Over the middle of the floor, a little back; its bottom just over the crowd's heads.
        z_ = std::clamp(-0.45f, c.cam ? c.cam->floorBack + 0.2f : -0.5f, 0.0f);
        x_ = 0;
        top_ = frameTop(c.cam, x_, z_);
        const float want = 1.2f;  // the bar's height
        sk_ = dance::makeSkeleton(castSpec(seed, 0).look);
        // Sized for the aerialist (as real hoops are): standing in it on the bottom bar, the top of the head clears
        // the top of the ring (at .5 a tall head went through it; 2026-12-19).
        R_ = std::max(0.5f, 0.5f * sk_.size * (sk_.hipY + sk_.spine + sk_.neck + 2 * sk_.headR) + 0.05f);
        bar_ = std::min(want, top_ - 2 * R_ - 0.12f);
        S_ = nextBar(c.m, 0.5);
        lift_ = 1;
    }

    void step(const Ctx& c, const std::vector<const Who*>&) override {
        const double beat = c.m.beat, rel = beat - S_;
        if (stopAsked < 1e17 && up_ > 1e17) up_ = std::max(12.0, std::ceil((stopAsked - S_) / 4.0) * 4.0);
        const double upAt = std::min(up_, kUpAt);
        if (rel >= upAt + 8.0) {
            done = true;
            return;
        }
        const float dt = float(std::clamp(c.dt, 0.0, 0.1)), spb = float(std::max(0.2, c.spb));
        // A drop: a push that spins the hoop faster, and from a seat with time to spare, the fall back into the
        // knee hang for two bars.
        if (c.m.drop > 0.9 && lastDrop_ < 0.5 && rel > 8.0 && rel < upAt - 4.0) {
            omega_ += kTau * 0.5f / (4.0f * spb);
            if (dropAt_ < -1e8 || rel > dropAt_ + 12.0) {
                if (dropOk(rel)) dropAt_ = rel;
            }
        }
        lastDrop_ = c.m.drop;
        const Hold h = holdAt(rel, dropAt_, upAt);
        // The swivel: towards the spin the hold asks for (pushed up quickly, running down slowly), a slow drift on
        // top when still.
        const float want = h.spin * kTau / (4.0f * spb);  // (turns a bar -> radians a second)
        const float tc = std::fabs(want) > std::fabs(omega_) ? 1.2f : 3.5f;
        omega_ += (want - omega_) * std::min(1.0f, dt / tc);
        spinA_ += omega_ * dt;
        yaw_ = spinA_ + 0.35f * std::sin(kTau * float(rel / 32.0));
        // The winch: up (clear of the heads) for the hangs under the bar, down for the rest.
        lift_ += (h.lift - lift_) * std::min(1.0f, dt / (1.6f * spb));
        // In from above (to 8), out (from upAt, 8 beats).
        const float in = smoother(span(rel, -1.0, 8.0)), out = smoother(span(rel, upAt, upAt + 8.0));
        const float H = bar_ + (1 - in) * (top_ - bar_ + 0.2f) + out * (top_ - bar_ + 0.2f) + lift_ * kLiftBy;

        // The body in the hoop's own frame, then the hoop on its rope.
        const dance::DancePose pose = posed(sk_, h, beat, R_);
        const Placed pl = place(sk_, pose, h, R_);
        const float cy = std::cos(yaw_), sy = std::sin(yaw_);
        auto toWorld = [&](V3 v) { return V3{v.x * cy + v.z * sy, v.y, -v.x * sy + v.z * cy}; };
        // The body's middle (between the pelvis and the chest) relative to the bar: its accelerations swing the
        // hoop the other way (the rope's pendulum, damped), and its falls bounce it on the rope's stretch.
        const V3 mid = toWorld(pl.pelvis + pl.chestOff * 0.5f);
        if (dt > 0) {
            if (midSet_ >= 2) {
                const V3 acc = (mid - mid1_ * 2.0f + mid2_) * (1.0f / (dt * dt));
                const float g = kGravity * sk_.size, L = std::max(1.0f, top_ + 2.5f - H);
                const float w = 0.55f, damp = 0.35f;
                for (int a = 0; a < 2; ++a) {
                    float& s = a == 0 ? swayX_ : swayZ_;
                    float& v = a == 0 ? swayVX_ : swayVZ_;
                    const float ac = a == 0 ? acc.x : acc.z;
                    v += (-(g / L) * s - damp * v - w * ac) * dt;
                    s = std::clamp(s + v * dt, -0.22f, 0.22f);
                }
                const float k = 140.0f, cb = 9.0f;
                bobV_ += (-k * bob_ - cb * bobV_ - 0.12f * acc.y) * dt;
                bob_ = std::clamp(bob_ + bobV_ * dt, -0.06f, 0.06f);
            }
            mid2_ = mid1_;
            mid1_ = mid;
            midSet_ = std::min(midSet_ + 1, 2);
        }
        barW_ = {x_ + swayX_, H + bob_, z_ + swayZ_};

        Cue& q = cues[0];
        cueOn[0] = true;
        q.role = "aerial hoop";
        q.crowd = false;
        q.x = x_;
        q.z = z_;
        q.facing = yaw_ + h.yawOff;
        q.stunt.on = 1;
        q.stunt.anchor = DancerRun::Anchor::Pelvis;
        q.stunt.at = barW_ + toWorld(pl.pelvis);
        q.stunt.yaw = yaw_ + h.yawOff;
        q.stunt.pitch = h.pitch;
        q.stunt.roll = 0;
        pelvis_ = q.stunt.at;
        const dance::Skeleton sk = sk_;
        const double S = S_, drop = dropAt_, ua = upAt;
        const float R = R_;
        q.pose = [sk, S, drop, ua, R](double bb) { return posed(sk, holdAt(bb - S, drop, ua), bb, R); };
    }

    void props(std::vector<dance::BodyPart>& out) const override {
        const V3 ctr = barW_ + V3{0, R_, 0};
        const V3 u{std::cos(yaw_), 0, -std::sin(yaw_)};
        const dance::Rgb tape{0.92f, 0.9f, 0.86f}, steel{0.75f, 0.76f, 0.8f};
        ring(out, ctr, u, V3{0, 1, 0}, R_, 0.02f, tape, kShiny, 22);
        // The tab and swivel on top, and the rope up out of the frame to the rigging point (over the floor: the
        // hoop swinging hangs at an angle from it).
        const V3 top = ctr + V3{0, R_, 0};
        const V3 sw = top + V3{0, 0.12f, 0};
        out.push_back(capsule(top, sw, 0.008f, 0.008f, steel, kShiny));
        out.push_back(capsule(sw, sw + V3{0, 0.05f, 0}, 0.018f, 0.018f, steel, kShiny));  // (the swivel)
        const float ry = std::max(top_ + 2.5f, sw.y + 1.0f);
        out.push_back(capsule(sw + V3{0, 0.05f, 0}, V3{x_, ry, z_}, 0.007f, 0.007f, {0.2f, 0.2f, 0.22f}, kMatte, false));
    }

    void fx(std::vector<stagefx::Streak>&, std::vector<stagefx::SparkLight>& lights) const override {
        // A follow spot: white light on the aerialist.
        stagefx::SparkLight l;
        l.p = {pelvis_.x, pelvis_.y + 0.2f, z_ + 0.5f};
        l.level = 0.7f;
        l.color = {1.0f, 0.97f, 0.92f};
        l.falloff = 1.5f;
        lights.push_back(l);
    }

    // The aerialist's middle (tests: never down in the crowd).
    void probe(std::vector<Probe>& out) const override { out.push_back({0, pelvis_, false, 0, false}); }

private:
    static constexpr float kLiftBy = 0.95f, kSurface = 0.13f;
    // Hanging by the hands with the bar in front of the face, the body leans back till the pelvis is under the hands
    // (barInFront's hands: about .2 in front of and .34 over the pelvis).
    static constexpr float kHangLean = 0.52f;
    static constexpr double kUpAt = 112.0;  // the routine's length (beats), then up and out
    // The holds.
    enum Kind : int {
        kHang,       // under the bar by the hands, the legs straddling slowly
        kTuck,       // still by the hands, upside down, knees to the chest (on the way over the bar)
        kSeat,       // sitting on the bar, a hand up the side, an arm sweeping out
        kMermaid,    // sitting sideways, leaning back against the side, a leg up along the ring, an arm overhead
        kStar,       // standing on the bar, the feet wide, the arms out: an X in the circle
        kArabesque,  // standing on one foot, leaning forward, the other leg up behind
        kBack,       // a back balance: lying back across the bar, no hands, arms and legs out
        kKnees,      // upside down by both knees, the arms opening and closing below
        kOneKnee,    // upside down by one knee, the other leg straight up, the arms out
        kSeatV,      // sitting, a hand on the side, the other arm out: spinning
        kBow,        // sitting, waving to the crowd, a bow (going up and out)
    };
    // What is on the bar.
    enum Contact : int { cHands, cSeat, cFeet, cFootL, cBack, cKnees, cKneeL };
    static int contactOf(int kind) {
        switch (kind) {
            case kHang:
            case kTuck: return cHands;
            case kStar: return cFeet;
            case kArabesque: return cFootL;
            case kBack: return cBack;
            case kKnees: return cKnees;
            case kOneKnee: return cKneeL;
            default: return cSeat;
        }
    }
    struct Key {
        double at;    // reached at this beat of the routine
        double move;  // over this many beats before it
        int kind;
        float pitch, yawOff, spin, lift;  // (spin: turns a bar the push asks for; lift 0..1: the winch)
        // Moving in: which side of the body passes the bar (+1 the front, -1 the back): the point on the bar between
        // the two holds' contacts is out on that surface, not inside the body.
        float side = 0;
    };
    // The routine (bars of 4 beats; 112 beats, about a minute at 120 BPM): down hanging by the hands, a pullover
    // into the seat; the mermaid, spinning; up to the star, an arabesque, the star again; down to the seat, the back
    // balance rolling back into the knee hang, one knee; down to the hands, a beat swing; a second pullover; the
    // spinning seat; the bow. The pitches add up (each turn round the bar goes on the same way: a pullover is a
    // whole turn back).
    static const std::vector<Key>& routine() {
        static const std::vector<Key> k = {
            {0, 0, kHang, -kHangLean, 0, 0, 1},
            {10, 2.5, kTuck, -kPi * 0.85f, 0, 0, 1, 0.0f},
            {12, 2.0, kSeat, -kTau, 0, 0, 0, 1.0f},
            {20, 2.5, kMermaid, -kTau - 0.35f, kPi * 0.5f, 0.45f, 0},
            {28, 0, kMermaid, -kTau - 0.35f, kPi * 0.5f, 0.2f, 0},
            {34, 3.0, kStar, -kTau, 0, 0, 0},
            {42, 2.5, kArabesque, -kTau, 0, 0.15f, 0},
            {50, 2.5, kStar, -kTau, 0, 0, 0},
            {54, 2.5, kSeat, -kTau, 0, 0, 0},
            {60, 3.0, kBack, -kTau - kPi * 0.5f, 0, 0.1f, 0},
            {68, 3.0, kKnees, -kTau - kPi, 0, 0, 0.75f, 0.0f},
            {74, 2.0, kOneKnee, -kTau - kPi, 0, 0.25f, 0.75f},
            {82, 3.0, kHang, -2 * kTau - kHangLean, 0, 0, 1, 1.0f},
            {90, 2.5, kTuck, -2 * kTau - kPi * 0.85f, 0, 0, 1, 0.0f},
            {92, 2.0, kSeat, -3 * kTau, 0, 0, 0, 1.5f},
            {94, 1.5, kSeatV, -3 * kTau, 0, 0.9f, 0},
            {106, 2.5, kBow, -3 * kTau, 0, 0, 0},
        };
        return k;
    }
    struct Hold {
        int a = kHang, b = kHang;
        float k = 0;
        float pitch = 0, yawOff = 0, spin = 0, lift = 1, side = 0;
        double rel = 0;
    };
    // Where the routine is at `rel` (a drop's knee hang over a seat: falling back in half a beat, two bars, sitting
    // back up over the last beat and a half).
    static Hold holdAt(double rel, double dropAt, double upAt) {
        const auto& ks = routine();
        Hold h;
        h.rel = rel;
        std::size_t i = 0;
        while (i + 1 < ks.size() && rel >= ks[i + 1].at - ks[i + 1].move) ++i;
        const Key& A = ks[i];
        h.a = h.b = A.kind;
        h.pitch = A.pitch;
        h.yawOff = A.yawOff;
        h.spin = A.spin;
        h.lift = A.lift;
        // Moving into A (from the key before it) over A.move beats before A.at.
        if (i > 0 && A.move > 0 && rel < A.at) {
            const Key& P = ks[i - 1];
            const float k = smoother(span(rel, A.at - A.move, A.at));
            h.a = P.kind;
            h.b = A.kind;
            h.k = k;
            h.pitch = P.pitch + (A.pitch - P.pitch) * k;
            h.yawOff = P.yawOff + (A.yawOff - P.yawOff) * k;
            h.spin = A.spin;
            h.lift = std::max(P.lift, A.lift);
            h.side = A.side;
        }
        if (h.a == h.b) h.k = 0;
        (void)upAt;
        // The drop.
        if (dropAt > -1e8 && rel >= dropAt && rel < dropAt + 8.0) {
            const float fall = smooth(float((rel - dropAt) / 0.5));
            const float up = smoother(span(rel, dropAt + 6.5, dropAt + 8.0));
            const float k = std::min(fall, 1 - up);
            const int base = h.b;
            h.a = base;
            h.b = kKnees;
            h.k = k;
            h.pitch = h.pitch - kPi * k;  // falling back (and sitting back up forwards)
            h.lift = std::max(h.lift, 0.75f * k);
        }
        return h;
    }
    // A drop's knee hang only from a seat held for the next two bars and a half.
    static bool dropOk(double rel) {
        auto seatAt = [](double r) {
            const Hold h = holdAt(r, -1e9, kUpAt);
            const bool seat = [](int k) { return k == kSeat || k == kSeatV || k == kBow; }(h.a);
            return seat && h.k == 0;
        };
        for (double r = rel; r <= rel + 8.5; r += 0.5)
            if (!seatAt(r)) return false;
        return true;
    }

    // The hoop's own frame: x along the bar (the hoop's plane), y up, z out of the plane; the bar's bottom at the
    // origin. The body: facing +z turned by yawOff, then pitched and rolled about its own axes (as DancerRun turns a
    // stunt), its unturned character space scaled by its size.
    static V3 turnBody(V3 v, float yawOff, float pitch, float roll) {
        auto turn = [](V3 a, V3 n, float ang) {
            const float c = std::cos(ang), s = std::sin(ang);
            return a * c + cross(n, a) * s + n * (dot(n, a) * (1 - c));
        };
        v = turn(turn(v, {1, 0, 0}, pitch), {0, 0, 1}, roll);
        const float cy = std::cos(yawOff), sy = std::sin(yawOff);
        return {v.x * cy + v.z * sy, v.y, -v.x * sy + v.z * cy};
    }
    static V3 unturnBody(V3 v, float yawOff, float pitch, float roll) {
        auto turn = [](V3 a, V3 n, float ang) {
            const float c = std::cos(ang), s = std::sin(ang);
            return a * c + cross(n, a) * s + n * (dot(n, a) * (1 - c));
        };
        const float cy = std::cos(yawOff), sy = std::sin(yawOff);
        v = {v.x * cy - v.z * sy, v.y, v.x * sy + v.z * cy};
        return turn(turn(v, {0, 0, 1}, -roll), {1, 0, 0}, -pitch);
    }
    // The point of a pose on the bar (character space) and where on the bar it goes (the hoop's frame).
    static V3 contactChar(const dance::Skeleton& sk, const dance::DancePose& p, int c) {
        const V3 pel = dance::pelvisAt(sk, p);
        auto wrist = [&](int side) {
            const dance::Frame chest = dance::chestFrame(sk, p);
            const float sx = side == 0 ? 1.0f : -1.0f;
            const V3 sh = chest.point({sx * sk.shoulderHalf, sk.shoulderY, 0});
            V3 w = chest.point(side == 0 ? p.handL : p.handR);
            const float reach = 0.995f * (sk.upperArm + sk.forearm), d = length(w - sh);
            if (d > reach) w = sh + (w - sh) * (reach / d);
            return w;
        };
        switch (c) {
            case cHands: return (wrist(0) + wrist(1)) * 0.5f;
            case cFeet: return (p.footL + p.footR) * 0.5f;  // (the soles' middle)
            case cFootL: return p.footL;
            case cBack: return pel + V3{0, 0.06f, -0.1f};  // (the small of the back)
            case cKnees: return (dance::kneeAt(sk, p, 0) + dance::kneeAt(sk, p, 1)) * 0.5f + V3{0, 0, -0.045f};
            case cKneeL: return dance::kneeAt(sk, p, 0) + V3{0, 0, -0.045f};
            default: return pel + V3{0, -0.085f, 0.03f};  // (under the thighs, behind the hip joints)
        }
    }
    static V3 contactBar(int c) {
        // The bar's tube is .02 thick: what sits or stands on it is on its top, a hand round it at its middle.
        switch (c) {
            case cHands: return {0, 0, 0};
            case cKnees:
            case cKneeL: return {0, -0.02f, 0};
            default: return {0, 0.02f, 0};
        }
    }
    struct Placed {
        V3 pelvis;    // the hoop's frame (from the bar's bottom)
        V3 chestOff;  // pelvis -> chest, the hoop's frame
    };
    // The body placed by what is on the bar (mixed between two holds' contacts as it moves from one to the next).
    static Placed place(const dance::Skeleton& sk, const dance::DancePose& p, const Hold& h, float /*R*/) {
        const int ca = contactOf(h.a), cb = contactOf(h.b);
        const V3 pel = dance::pelvisAt(sk, p);
        const V3 c = dance::lerp(contactChar(sk, p, ca), contactChar(sk, p, cb), h.k) +
                     V3{0, 0, h.side * kSurface * std::sin(kPi * h.k)};
        const V3 bar = dance::lerp(contactBar(ca), contactBar(cb), h.k);
        Placed out;
        out.pelvis = bar - turnBody(c - pel, h.yawOff, h.pitch, 0) * sk.size;
        out.chestOff = turnBody(V3{0, sk.spine, 0}, h.yawOff, h.pitch, 0) * sk.size;
        return out;
    }
    // A hand on the ring where it can reach: the nearest point of the ring to the shoulder, in the pose's chest
    // frame (the body placed as the hold places it). `w` how much.
    static void gripRing(const dance::Skeleton& sk, dance::DancePose& p, int side, float w, float yawOff, float pitch,
                         int contact, float R) {
        if (w <= 0) return;
        const V3 pel = dance::pelvisAt(sk, p);
        const V3 pelL = contactBar(contact) - turnBody(contactChar(sk, p, contact) - pel, yawOff, pitch, 0) * sk.size;
        const dance::Frame chest = dance::chestFrame(sk, p);
        const float sx = side == 0 ? 1.0f : -1.0f;
        const V3 sh = chest.point({sx * sk.shoulderHalf, sk.shoulderY, 0});
        const V3 shL = pelL + turnBody(sh - pel, yawOff, pitch, 0) * sk.size;
        V3 d{shL.x, shL.y - R, 0};
        const float n = length(d);
        if (n < 1e-4f) return;
        const V3 ringL = V3{0, R, 0} + d * (R / n);
        const V3 ch = pel + unturnBody(ringL - pelL, yawOff, pitch, 0) * (1.0f / sk.size);
        const V3 rel = ch - chest.o;
        const V3 inChest{dot(rel, chest.x), dot(rel, chest.y), dot(rel, chest.z)};
        V3& hand = side == 0 ? p.handL : p.handR;
        hand = dance::lerp(hand, inChest, w);
        p.fist = std::max(p.fist, 0.8f * w);
    }

    static dance::DancePose kindPose(const dance::Skeleton& sk, int kind, double beat, float R) {
        dance::DancePose p = dance::restPose(sk);
        const float reach = sk.upperArm + sk.forearm, legs = 0.97f * (sk.thigh + sk.shin);
        const float slow = std::sin(kPi * float(beat) * 0.25f);  // (a breath every 8 beats)
        auto seatedLegs = [&](float tuckR) {
            p.footL = {sk.hipHalf + 0.02f, sk.hipY - sk.ankleY - 0.95f * sk.shin, 0.9f * sk.thigh};
            p.footR = {-sk.hipHalf, sk.hipY - sk.ankleY - (0.95f - 0.5f * tuckR) * sk.shin, (0.9f - 0.35f * tuckR) * sk.thigh};
            p.footPitchL = p.footPitchR = -0.8f;
            p.kneeL = {0.05f, 0.2f, 1};
            p.kneeR = {-0.1f, 0.3f, 1};
        };
        switch (kind) {
            case kHang: {
                // By both hands, the bar in front of the face; the legs together, opening into a straddle and
                // closing, toes pointed.
                barInFront(p, sk, 0.08f);
                const float strad = 0.5f - 0.5f * std::cos(kPi * float(beat) * 0.25f), a = 0.55f * strad;
                p.footL = {sk.hipHalf + legs * std::sin(a), sk.hipY - sk.ankleY - legs * std::cos(a), 0.06f};
                p.footR = {-sk.hipHalf - legs * std::sin(a), sk.hipY - sk.ankleY - legs * std::cos(a), 0.06f};
                p.footPitchL = p.footPitchR = -0.9f;
                break;
            }
            case kTuck: {
                // Knees to the chest, the hands on the bar overhead (the body upside down under it).
                barInFront(p, sk, 0.08f);
                p.footL = {sk.hipHalf, sk.hipY - sk.ankleY + 0.2f * sk.thigh, 0.75f * sk.thigh};
                p.footR = {-sk.hipHalf, sk.hipY - sk.ankleY + 0.2f * sk.thigh, 0.75f * sk.thigh};
                p.kneeL = p.kneeR = {0, 0.3f, 1};
                p.footPitchL = p.footPitchR = -0.9f;
                p.chestPitch = -0.05f;
                p.headPitch = -0.3f;  // (the head back, clear of the bar)
                break;
            }
            case kSeat:
            case kSeatV:
            case kBow: {
                seatedLegs(kind == kSeatV ? 1.0f : 0.6f);
                // The right hand up on the side of the hoop; the left arm out.
                p.handL = {sk.shoulderHalf + 0.85f * reach, sk.shoulderY + (0.25f + 0.15f * slow) * reach, 0.2f * reach};
                p.handR = {-sk.shoulderHalf - 0.3f * reach, sk.shoulderY + 0.8f * reach, 0.0f};
                p.chestRoll = 0.08f;  // (leaning towards the side it holds)
                p.chestPitch = -0.08f;
                p.headPitch = -0.1f;
                if (kind == kSeatV) {
                    // Spinning: leaning out from the hand on the hoop, the free arm and leg out long.
                    p.handL = {sk.shoulderHalf + 0.95f * reach, sk.shoulderY + 0.1f * reach, 0.05f};
                    p.footL = {sk.hipHalf + 0.6f * legs, sk.hipY - sk.ankleY - 0.75f * legs, 0.25f * legs};
                    p.chestRoll = 0.18f;
                    p.headRoll = 0.15f;
                }
                if (kind == kBow) {
                    // Waving with the free hand (a wave a beat), a nod.
                    const float wave = std::sin(kTau * float(beat));
                    p.handL = {sk.shoulderHalf + (0.55f + 0.15f * wave) * reach, sk.shoulderY + 0.85f * reach, 0.15f * reach};
                    p.headPitch = 0.15f + 0.1f * std::max(0.0f, wave);
                    p.mouth = 0.6f;
                }
                break;
            }
            case kMermaid: {
                // Sideways on the bar, the back against the hoop's side behind: the near leg along the ring ahead,
                // toes pointed up it, the other knee bent with the foot on the bar; one hand overhead on the ring,
                // the other arm floating out.
                p.footL = {sk.hipHalf, sk.hipY - sk.ankleY + 0.35f * legs, 0.85f * legs};
                p.footPitchL = -1.0f;
                p.footR = {-sk.hipHalf, sk.hipY - sk.ankleY - 0.75f * sk.shin, 0.55f * sk.thigh};
                p.footPitchR = -0.8f;
                p.kneeL = {0, 1, 0.2f};
                p.kneeR = {-0.1f, 0.4f, 1};
                p.handR = {-0.05f, sk.shoulderY + 0.95f * reach, -0.1f * reach};
                p.handL = {sk.shoulderHalf + (0.7f + 0.1f * slow) * reach, sk.shoulderY + 0.35f * reach, 0.35f * reach};
                p.chestPitch = -0.2f;
                p.headPitch = -0.25f;
                p.headRoll = -0.15f;
                break;
            }
            case kStar: {
                // Standing on the bottom bar, the feet wide, the arms out reaching for the sides: an X in the circle.
                p = starPose(sk, 0.8f);
                p.footL = {sk.hipHalf + 0.1f, 0, 0};
                p.footR = {-sk.hipHalf - 0.1f, 0, 0};
                p.hip.y = -0.04f;
                p.handL = {sk.shoulderHalf + 0.8f * reach, sk.shoulderY + (0.45f + 0.08f * slow) * reach, 0};
                p.handR = {-sk.shoulderHalf - 0.8f * reach, sk.shoulderY + (0.45f - 0.08f * slow) * reach, 0};
                p.headPitch = -0.2f;
                break;
            }
            case kArabesque: {
                // On the left foot on the bar, leaning forward, the right leg up behind, the right hand on the side.
                p.footL = {0.02f, 0, 0};
                p.footR = {-sk.hipHalf, sk.hipY - sk.ankleY + 0.15f * legs, -0.9f * legs};
                p.footPitchR = -1.1f;
                p.kneeR = {0, -0.2f, -1};
                // (The lean from the hips: the standing leg stays upright over the foot on the bar.)
                p.hipPitch = 0.7f;
                p.hip.z = -0.04f;
                p.handR = {-sk.shoulderHalf - 0.75f * reach, sk.shoulderY + 0.45f * reach, -0.1f * reach};
                p.handL = {sk.shoulderHalf + 0.4f * reach, sk.shoulderY + 0.85f * reach, 0.5f * reach};
                p.chestPitch = -0.15f;  // (the chest up a little against the lean)
                p.headPitch = -0.5f;
                break;
            }
            case kBack: {
                // Lying back across the bar, no hands: the arms out past the head, the legs long, a little arched.
                p.footL = {sk.hipHalf + 0.03f, sk.hipY - sk.ankleY - legs, 0.1f * legs};
                p.footR = {-sk.hipHalf - 0.03f, sk.hipY - sk.ankleY - legs, 0.1f * legs};
                p.footPitchL = p.footPitchR = -1.0f;
                p.handL = {sk.shoulderHalf + (0.35f + 0.1f * slow) * reach, sk.shoulderY + 0.8f * reach, -0.3f * reach};
                p.handR = {-sk.shoulderHalf - (0.35f + 0.1f * slow) * reach, sk.shoulderY + 0.8f * reach, -0.3f * reach};
                p.chestPitch = -0.25f;
                p.hipPitch = -0.1f;
                p.headPitch = -0.35f;
                break;
            }
            case kKnees:
            case kOneKnee: {
                // Upside down by the knees: the shins folded back over the bar, the arms reaching down (overhead),
                // opening and closing slowly.
                const V3 hook{sk.hipHalf, sk.hipY - sk.thigh - sk.ankleY + 0.55f * sk.shin, -0.7f * sk.shin};
                p.footL = hook;
                p.footR = {-hook.x, hook.y, hook.z};
                p.kneeL = p.kneeR = {0, 0, 1};
                p.footPitchL = p.footPitchR = 0.6f;
                const float open = 0.5f + 0.5f * std::sin(kPi * float(beat) * 0.5f);
                p.handL = {sk.shoulderHalf + (0.15f + 0.5f * open) * reach, sk.shoulderY + (0.9f - 0.3f * open) * reach, 0.05f};
                p.handR = {-sk.shoulderHalf - (0.15f + 0.5f * open) * reach, sk.shoulderY + (0.9f - 0.3f * open) * reach, 0.05f};
                p.chestPitch = -0.15f;
                p.headPitch = -0.3f;
                if (kind == kOneKnee) {
                    // The right leg straight on up past the bar (down the body: it is upside down), toes pointed; the
                    // arms out wide.
                    p.footR = {-sk.hipHalf - 0.05f, sk.hipY - sk.ankleY - legs, -0.05f};
                    p.footPitchR = -1.0f;
                    p.kneeR = {};
                    p.handL = {sk.shoulderHalf + 0.9f * reach, sk.shoulderY + 0.3f * reach, 0.05f};
                    p.handR = {-sk.shoulderHalf - 0.9f * reach, sk.shoulderY + 0.3f * reach, 0.05f};
                }
                break;
            }
        }
        p.mouth = std::max(p.mouth, 0.3f);
        p.brow = 0.4f;
        (void)R;
        return p;
    }
    // Which hands take the ring in each hold (left, right).
    static void grips(int kind, float& l, float& r) {
        l = r = 0;
        switch (kind) {
            case kSeat:
            case kBow: r = 1; break;
            case kSeatV: r = 1; break;
            case kMermaid: r = 1; break;
            case kStar: l = r = 0.7f; break;
            case kArabesque: r = 1; break;
            default: break;
        }
    }
    static dance::DancePose posed(const dance::Skeleton& sk, const Hold& h, double beat, float R) {
        auto one = [&](int kind) {
            dance::DancePose p = kindPose(sk, kind, beat, R);
            // Its own hold's placement for the grips (the key's pitch and turn).
            const auto& ks = routine();
            float pitch = h.pitch, yawOff = h.yawOff;
            for (const Key& k : ks)
                if (k.kind == kind) {
                    pitch = k.pitch;
                    yawOff = k.yawOff;
                    break;
                }
            float gl = 0, gr = 0;
            grips(kind, gl, gr);
            gripRing(sk, p, 0, gl, yawOff, pitch, contactOf(kind), R);
            gripRing(sk, p, 1, gr, yawOff, pitch, contactOf(kind), R);
            return p;
        };
        if (h.k <= 0) return one(h.a);
        return dance::mix(one(h.a), one(h.b), h.k);
    }

    float x_ = 0, z_ = 0, R_ = 0.5f, top_ = 2.4f, bar_ = 1.2f, yaw_ = 0, lift_ = 1;
    float spinA_ = 0, omega_ = 0, swayX_ = 0, swayZ_ = 0, swayVX_ = 0, swayVZ_ = 0, bob_ = 0, bobV_ = 0;
    V3 barW_{0, 5, 0}, pelvis_{0, 5, 0}, mid1_{}, mid2_{};
    int midSet_ = 0;
    double S_ = 0, up_ = 1e18, dropAt_ = -1e9, lastDrop_ = 0;
    dance::Skeleton sk_{};
};

}  // namespace

std::unique_ptr<Act> makeHoop(int id, const Ctx& c, std::uint32_t seed) { return std::make_unique<HoopAct>(id, c, seed); }

}  // namespace reforce::engine::circus
