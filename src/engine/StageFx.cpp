// reforce extension: the mirror ball, low fog and CO2 jets (engine/StageFx.hpp).
#include "engine/StageFx.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace reforce::engine::stagefx {

using dance::BodyOut;
using dance::BodyPart;
using dance::Frame;
using dance::V3;

namespace {

constexpr double kPi = 3.14159265358979;

float smoother(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

std::uint64_t mix64(std::uint64_t z) {
    z += 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

// The beat count crossed a multiple of `every` between a and b (a < b).
bool crossed(double a, double b, double every) { return std::floor(b / every) > std::floor(a / every); }

}  // namespace

float Stage::halfWidthAt(float z) const {
    const float e = std::max(eyeZ, 0.1f);
    return halfWidth * std::max(0.5f, (e - z) / e);
}

// ---- mirror ball

const std::vector<std::string>& spotColorNames() {
    static const std::vector<std::string> names{"white", "visuals", "red", "blue", "green", "purple", "pink", "amber",
                                                "redblue"};
    return names;
}

std::optional<SpotColors> spotColors(std::string_view name) {
    const dance::Rgb white{1.0f, 0.96f, 0.9f}, red{1.0f, 0.1f, 0.07f}, blue{0.12f, 0.32f, 1.0f};
    auto both = [](dance::Rgb c, float visuals = 0.0f) {
        SpotColors s;
        s.color = {c, c};
        s.visuals = {visuals, visuals};
        return s;
    };
    if (name == "white") return both(white, 0.25f);
    if (name == "visuals") return both(white, 1.0f);
    if (name == "red") return both(red);
    if (name == "blue") return both(blue);
    if (name == "green") return both({0.12f, 1.0f, 0.25f});
    if (name == "purple") return both({0.62f, 0.18f, 1.0f});
    if (name == "pink") return both({1.0f, 0.28f, 0.68f});
    if (name == "amber") return both({1.0f, 0.6f, 0.12f});
    if (name == "redblue") {
        SpotColors s;
        s.color = {red, blue};
        return s;
    }
    return std::nullopt;
}

float MirrorBall::light(int k) const {
    // The two pin spots come on together; the second a touch dimmer (it reads as two lamps, not one doubled).
    const float l = light_ * (1.0f + 0.8f * flash_);
    return k == 0 ? l : 0.85f * l;
}

void MirrorBall::step(double dt, double beat, double beatsPerSecond, const Stage& st) {
    dt = std::clamp(dt, 0.0, 0.25);
    const double bps = beatsPerSecond > 0 ? beatsPerSecond : 2.0;
    const bool barLine = beatSeen_ && crossed(lastBeat_, beat, 4.0);
    const bool beatLine = beatSeen_ && crossed(lastBeat_, beat, 1.0);
    lastBeat_ = beat;
    beatSeen_ = true;

    switch (phase_) {
    case Phase::Gone:
        if (want_) phase_ = Phase::Lowering;
        break;
    case Phase::Lowering:
        if (!want_) {
            phase_ = Phase::Raising;
            break;
        }
        drop_ = std::min(1.0f, drop_ + float(dt / 3.5));
        if (drop_ >= 1.0f) {
            phase_ = Phase::Waiting;
            // Stopping at the end of its cable: a little swing, mostly forward and back.
            swingXv_ += 0.16f;
            swingZv_ -= 0.07f;
        }
        break;
    case Phase::Waiting:
        if (!want_) phase_ = Phase::Raising;
        else if (barLine) {
            phase_ = Phase::Lit;
            lightTarget_ = 1;
            flash_ = 1;
        }
        break;
    case Phase::Lit:
        if (!want_) phase_ = Phase::Dimming;
        break;
    case Phase::Dimming:
        if (want_) {
            phase_ = Phase::Lit;
            lightTarget_ = 1;
        } else if (beatLine) {
            lightTarget_ = 0;
        }
        if (lightTarget_ == 0 && light_ < 0.01f) {
            light_ = 0;
            phase_ = Phase::Raising;
        }
        break;
    case Phase::Raising:
        if (want_) {
            phase_ = Phase::Lowering;
            break;
        }
        drop_ = std::max(0.0f, drop_ - float(dt / 2.5));
        if (drop_ <= 0.0f) {
            phase_ = Phase::Gone;
            spin_ = 0;
            swingX_ = swingXv_ = swingZ_ = swingZv_ = 0;
        }
        break;
    }

    // The pin spots: snap on (60 ms), the flash fades; off in a blink (120 ms).
    if (lightTarget_ > light_) light_ = std::min(lightTarget_, light_ + float(dt / 0.06));
    else light_ = std::max(lightTarget_, light_ - float(dt / 0.12));
    flash_ *= float(std::exp(-dt / 0.35));

    // Turning on its motor (one turn per kBallTurnBeats beats), easing up to speed once it's out.
    const double want = phase_ == Phase::Gone ? 0.0 : 2.0 * kPi * bps / kBallTurnBeats;
    spin_ += (want - spin_) * std::min(1.0, dt / 1.5);
    angle_ = std::fmod(angle_ + spin_ * dt, 2.0 * kPi);

    // The swing: a damped pendulum (about 0.45 s a swing, mostly gone after 4 s).
    for (int s = 0; s < 4; ++s) {
        const float h = float(dt / 4);
        const float w2 = 14.0f, damp = 0.9f;
        swingXv_ += (-w2 * swingX_ - damp * swingXv_) * h;
        swingZv_ += (-w2 * swingZ_ - damp * swingZv_) * h;
        swingX_ += swingXv_ * h;
        swingZ_ += swingZv_ * h;
    }

    // Hung from above the frame: hidden (drop 0) just above the frame's top edge, then down to its spot.
    const float top = st.ceiling + kBallRadius + 0.35f;
    const float hang = std::min(st.hangY, st.ceiling - kBallRadius - 0.05f);
    const float y = top + (hang - top) * smoother(drop_);
    cableTop_ = st.ceiling + 1.5f;
    const float len = std::max(0.1f, cableTop_ - y);
    Frame f;
    f.o = {0.0f, cableTop_, kBallZ};
    f = f.rotatedX(swingX_).rotatedZ(swingZ_);
    center_ = f.o - f.y * len;
    f.o = center_;
    frame_ = f.rotatedY(float(angle_));
}

void MirrorBall::parts(std::vector<BodyPart>& out) const {
    if (!active()) return;
    const dance::Rgb silver{0.82f, 0.84f, 0.88f}, dark{0.08f, 0.08f, 0.09f};
    BodyPart ball;
    ball.frame = frame_;
    ball.len = 0;
    ball.r0 = ball.r1 = kBallRadius;
    ball.color0 = ball.color1 = silver;
    ball.fabric[0] = ball.fabric[1] = 6;  // mirror facets (render/DancerPipeline)
    out.push_back(ball);
    // The cap the cable is fixed to, and the cable, straight up out of the frame.
    BodyPart cap;
    cap.frame = frame_;
    cap.frame.o = center_ + frame_.y * (kBallRadius * 0.93f);
    cap.len = 0.035f;
    cap.r0 = 0.045f;
    cap.r1 = 0.03f;
    cap.color0 = cap.color1 = {0.3f, 0.3f, 0.32f};
    cap.fabric[0] = cap.fabric[1] = 1;  // metal
    out.push_back(cap);
    BodyPart cable;
    cable.frame = frame_;
    cable.frame.o = cap.frame.o + frame_.y * cap.len;
    cable.len = std::max(0.0f, cableTop_ - cable.frame.o.y) / std::max(0.2f, frame_.y.y);
    cable.r0 = cable.r1 = 0.006f;
    cable.color0 = cable.color1 = dark;
    cable.outline = false;
    out.push_back(cable);
}

// ---- low fog and CO2

Fog::Fog() : grid_(std::size_t(kGridW * kGridH), 0.0f), scratch_(grid_.size(), 0.0f) {}

void Fog::fireCo2(bool chase, double seconds) {
    pending_ = true;
    pendingChase_ = chase;
    pendingFresh_ = true;
    pendingSeconds_ = std::clamp(seconds, 0.2, 8.0);
}

void Fog::openSweep(double bps) {
    // A chase's sweep: each jet left to right a sixteenth after the one before, open kJetChaseSeconds (in a free
    // window: the oldest finished one when all are used; sweeps kChaseSweepBeats apart overlap only at fast tempos).
    const double sixteenth = 0.25 / bps;
    for (int j = 0; j < jetCount_; ++j) {
        Jet& jt = jets_[std::size_t(j)];
        Jet::Window* slot = &jt.win[0];
        for (Jet::Window& w : jt.win)
            if (w.on < 0 || w.off < slot->off) slot = &w;
        slot->on = time_ + sixteenth * j;
        slot->off = slot->on + kJetChaseSeconds;
    }
    bursts_ += jetCount_;
}

bool Fog::active() const {
    if (density_ > 0.0f || pending_ || puffsActive()) return true;
    if (chaseLeft_ > 0) return true;
    for (int j = 0; j < jetCount_; ++j)
        for (const Jet::Window& w : jets_[std::size_t(j)].win)
            if (w.on >= 0 && time_ - w.off < 1.8) return true;
    return false;
}

void Fog::layoutJets(const Stage& st) {
    // Four along the back, in front of the wall of visuals, and one at each front corner leaning in; left to right.
    const float zb = st.wallZ + 0.2f, wb = st.halfWidthAt(zb) * 0.9f;
    const float zf = 0.5f, wf = st.halfWidthAt(zf) * 0.92f;
    jetCount_ = 6;
    jets_[0] = {-wf, zf, 0.16f};
    jets_[1] = {-0.75f * wb, zb, 0.0f};
    jets_[2] = {-0.28f * wb, zb, 0.0f};
    jets_[3] = {0.28f * wb, zb, 0.0f};
    jets_[4] = {0.75f * wb, zb, 0.0f};
    jets_[5] = {wf, zf, -0.16f};
}

void Fog::step(double dt, double beat, double beatsPerSecond, const Stage& st, const BodyOut* bodies,
               int bodyCount) {
    dt = std::clamp(dt, 0.0, 0.25);
    const double bps = beatsPerSecond > 0 ? beatsPerSecond : 2.0;
    const bool beatLine = beatSeen_ && crossed(lastBeat_, beat, 1.0);
    lastBeat_ = beat;
    beatSeen_ = true;
    if (!active() && !want_) {
        pendingFresh_ = false;
        blowCount_ = 0;
        return;
    }
    time_ += dt;

    // The fog machine: rolls in from the sides, thins away when off.
    if (want_) {
        density_ = std::min(1.0f, density_ + float(dt / 1.5));
        cover_ = std::min(1.0f, cover_ + float(dt / 8.0));
    } else {
        density_ = std::max(0.0f, density_ - float(dt / (quick_ ? 2.0 : 9.0)));
        if (density_ <= 0.0f) cover_ = 0;
    }

    // CO2: on the next beat, or now when the press came just after one.
    if (pending_) {
        const double ph = beat - std::floor(beat);
        if ((pendingFresh_ && ph < 1.0 / 6.0) || beatLine) {
            layoutJets(st);
            for (int j = 0; j < jetCount_; ++j) {
                Jet& jt = jets_[std::size_t(j)];
                jt.win = {};
                jt.power = 0.84f + 0.3f * rand01();
                jt.carry = 0;
                jt.count = 0;
            }
            if (pendingChase_) {
                openSweep(bps);
                chaseLeft_ = kChaseSweeps - 1;
                chaseBeats_ = kChaseSweepBeats;
            } else {
                for (int j = 0; j < jetCount_; ++j) jets_[std::size_t(j)].win[0] = {time_, time_ + pendingSeconds_};
                bursts_ += jetCount_;
                chaseLeft_ = 0;
            }
            pending_ = false;
            puffQuick_ = false;
        }
        pendingFresh_ = false;
    } else if (chaseLeft_ > 0 && beatLine && --chaseBeats_ <= 0) {
        // A chase's next sweep, on this beat (every kChaseSweepBeats: at 120 BPM each jet blows .55 s, pauses .45 s).
        openSweep(bps);
        --chaseLeft_;
        chaseBeats_ = kChaseSweepBeats;
    }
    // The grid covers the floor in front of the wall.
    gx1_ = st.halfWidth * 1.6f;
    gx0_ = -gx1_;
    gz0_ = st.wallZ;
    gz1_ = st.zFront;
    stir(st, bodies, bodyCount, dt);

    // The smoke puffs: stepped at most 1/60 s at a time.
    bool feeding = chaseLeft_ > 0;
    for (int j = 0; j < jetCount_; ++j)
        for (const Jet::Window& w : jets_[std::size_t(j)].win) feeding |= w.on >= 0 && time_ - dt < w.off;
    if (feeding || puffsActive()) {
        const int n = std::max(1, int(std::ceil(dt * 60.0 - 1e-6)));
        for (int i = 0; i < n; ++i) puffTick(float(dt / n), st, bodies, bodyCount, time_ - dt + dt * double(i + 1) / n);
    }
    blowCount_ = 0;
}

namespace {
// The puffs' turbulence: a divergence-free flow, the curl of a few drifting plane waves A_m = e_m sin(k_m . x + w_m t
// + p_m): v = sum a_m cos(k_m . x + w_m t + p_m) (k^_m x e_m). Big slow eddies (a dancer or two across) and smaller,
// quicker ones, mostly level (the smoke rolls and drifts more than it rises).
struct SwirlMode {
    float kx, ky, kz;  // wave vector (rad per unit)
    float ux, uy, uz;  // the flow's direction (unit, across k)
    float amp, w, phase;
};
constexpr int kSwirlModes = 10;
const std::array<SwirlMode, kSwirlModes>& swirlModes() {
    static const std::array<SwirlMode, kSwirlModes> modes = [] {
        std::array<SwirlMode, kSwirlModes> m{};
        std::uint64_t h = 0x70756666ull;
        auto rnd = [&h] {
            h = mix64(h);
            return float(h >> 40) / float(1u << 24);
        };
        for (int i = 0; i < kSwirlModes; ++i) {
            const bool big = i < 5;
            const float az = 2.0f * float(kPi) * rnd(), el = (rnd() - 0.5f) * 1.4f;
            const V3 kd{std::cos(el) * std::cos(az), std::sin(el), std::cos(el) * std::sin(az)};
            const float lambda = big ? 1.8f + 1.8f * rnd() : 0.7f + 0.6f * rnd();
            const float kn = 2.0f * float(kPi) / lambda;
            const V3 ref = std::fabs(kd.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0};
            const V3 e1 = dance::normalize(dance::cross(kd, ref));
            const V3 e2 = dance::normalize(dance::cross(kd, e1));
            const float tw = (rnd() - 0.5f) * 1.2f + (rnd() < 0.5f ? 0.0f : float(kPi));
            const V3 u = e1 * std::cos(tw) + e2 * std::sin(tw);
            m[std::size_t(i)] = {kd.x * kn, kd.y * kn, kd.z * kn, u.x, u.y, u.z, big ? 0.12f : 0.07f,
                                 2.0f * float(kPi) / (big ? 18.0f + 20.0f * rnd() : 6.0f + 6.0f * rnd()),
                                 2.0f * float(kPi) * rnd()};
        }
        return m;
    }();
    return modes;
}
V3 swirl(V3 p, double t) {
    V3 v{0, 0, 0};
    for (const SwirlMode& m : swirlModes()) {
        const double ph = double(m.kx * p.x + m.ky * p.y + m.kz * p.z) + std::fmod(double(m.w) * t, 2.0 * kPi) + m.phase;
        const float c = m.amp * float(std::cos(ph));
        v.x += c * m.ux;
        v.y += c * m.uy;
        v.z += c * m.uz;
    }
    return v;
}
}  // namespace

float puffShare(const Puff& p) {
    const float s = smoother((p.age - kPuffBrief0) / (kPuffBrief1 - kPuffBrief0));
    return p.brief ? 0.5f * (1.0f - s) : 0.5f * (1.0f + s);
}

float puffOpacity(const Puff& p) {
    const float k = kPuffRef / std::max(p.r, 1e-3f);
    return std::clamp(p.mass * k * k, 0.0f, kPuffMaxOpacity) * puffShare(p) * smoother(p.age / kPuffFadeIn);
}

float Fog::rand01() {
    rng_ = mix64(rng_);
    return float(rng_ >> 40) / float(1u << 24);
}

void Fog::puffTick(float h, const Stage& st, const BodyOut* bodies, int bodyCount, double now) {
    puffTime_ += h;
    // ---- blown out: each linger jet while it blows, along its axis (a little spread), fast; placed along the step
    // so they come out evenly, not in clumps a frame apart. (Every blast the same: with much smoke about, the old
    // goes faster, below.)
    for (int j = 0; j < jetCount_; ++j) {
        Jet& jt = jets_[std::size_t(j)];
        // How long it blew in this step: the union of its open windows here (a chase's sweeps overlap; a jet open
        // twice at once blows once), and the stretch of the step that spans.
        std::array<std::array<double, 2>, kChaseSweeps> iv{};
        int n = 0;
        for (const Jet::Window& w : jt.win)
            if (w.on >= 0 && now > w.on && now - h < w.off) iv[std::size_t(n++)] = {std::max(now - h, w.on), std::min(now, w.off)};
        if (n == 0) continue;
        std::sort(iv.begin(), iv.begin() + n);
        double open = 0, end = iv[0][0];
        for (int i = 0; i < n; ++i) {
            const double a = std::max(iv[std::size_t(i)][0], end), b = iv[std::size_t(i)][1];
            if (b > a) open += b - a;
            end = std::max(end, b);
        }
        const double from = iv[0][0], to = end;
        if (!(open > 0)) continue;
        jt.carry += open * double(2.0f * kPuffRate);  // every other one brief
        const V3 axis = dance::normalize(V3{jt.tilt, 1.0f, 0.0f});
        const V3 e1 = dance::normalize(dance::cross(axis, V3{0, 0, 1})), e2{0, 0, 1};
        while (jt.carry >= 1.0 && int(puffs_.size()) < kMaxPuffs) {
            jt.carry -= 1.0;
            Puff p;
            const float a = 2.0f * float(kPi) * rand01(), spread = 0.1f * std::sqrt(rand01());
            const V3 dir = dance::normalize(axis + (e1 * std::cos(a) + e2 * std::sin(a)) * spread);
            p.v = dir * (kPuffSpeed * jt.power * (0.88f + 0.24f * rand01()));
            p.r = kPuffR0 * (0.8f + 0.4f * rand01());
            p.brief = (jt.count++ & 1) != 0;
            p.seed = rand01();
            p.heavy = 0.55f + 0.9f * rand01();
            p.mass = 0.65f + 0.7f * rand01();  // some thicker, some thinner
            // When in this step it came out (the rest of the step it has already flown).
            const float late = float(to - from) * rand01();
            p.age = late;
            p.p = V3{jt.x, 0.06f, jt.z} + p.v * late;
            puffs_.push_back(p);
        }
        if (int(puffs_.size()) >= kMaxPuffs) jt.carry = 0;
    }

    // ---- the dancers (where they stand, how they move: they push the smoke aside and drag it along)
    struct Body {
        float x, z, r, top, vx, vz;
    };
    std::array<Body, 40> near{};
    int nb = 0;
    if (int(prevRoot_.size()) < bodyCount) prevRoot_.resize(std::size_t(bodyCount), V3{1e9f, 0, 0});
    for (int b = 0; b < bodyCount && nb < int(near.size()); ++b) {
        const BodyOut& body = bodies[b];
        if (body.parts.empty()) continue;
        const V3 c = body.rootFloor;
        V3& prev = prevRoot_[std::size_t(b)];
        float vx = 0, vz = 0;
        if (prev.x < 1e8f && h > 1e-5f) {
            vx = std::clamp((c.x - prev.x) / h, -3.0f, 3.0f);
            vz = std::clamp((c.z - prev.z) / h, -3.0f, 3.0f);
        }
        prev = c;
        near[std::size_t(nb++)] = {c.x, c.z, 0.2f * std::max(body.size, 0.3f) + 0.08f * body.ground,
                                   std::max(body.headCenter.y + 0.15f, 0.3f), vx, vz};
    }

    // ---- crowding: puffs overlapping push each other apart (the cloud billows out instead of piling up: a jet's
    // head mushrooms out and rolls over, a pile on the floor spreads). A hash of cells kPuffCell across.
    const int np = int(puffs_.size());
    crowd_.assign(std::size_t(np), V3{0, 0, 0});
    texSum_.assign(std::size_t(np), V3{0, 0, 0});
    texW_.assign(std::size_t(np), 0.0f);
    if (np > 1) {
        constexpr float cell = kPuffCell;
        auto key = [&](const V3& q) {
            const int cx = std::clamp(int(std::floor(q.x / cell)) + 64, 0, 127);
            const int cy = std::clamp(int(std::floor(q.y / cell)), 0, 15);
            const int cz = std::clamp(int(std::floor(q.z / cell)) + 32, 0, 63);
            return (cz * 16 + cy) * 128 + cx;
        };
        cellOf_.resize(std::size_t(np));
        order_.resize(std::size_t(np));
        for (int i = 0; i < np; ++i) {
            cellOf_[std::size_t(i)] = key(puffs_[std::size_t(i)].p);
            order_[std::size_t(i)] = i;
        }
        std::sort(order_.begin(), order_.end(), [&](int a, int b) {
            return cellOf_[std::size_t(a)] != cellOf_[std::size_t(b)] ? cellOf_[std::size_t(a)] < cellOf_[std::size_t(b)]
                                                                      : a < b;
        });
        auto range = [&](int k, int& lo, int& hi) {
            const auto lt = [&](int idx, int kk) { return cellOf_[std::size_t(idx)] < kk; };
            lo = int(std::lower_bound(order_.begin(), order_.end(), k, lt) - order_.begin());
            hi = lo;
            while (hi < np && cellOf_[std::size_t(order_[std::size_t(hi)])] == k) ++hi;
        };
        for (int i = 0; i < np; ++i) {
            const Puff& a = puffs_[std::size_t(i)];
            const int k = cellOf_[std::size_t(i)];
            for (int dz = -1; dz <= 1; ++dz)
                for (int dy = -1; dy <= 1; ++dy) {
                    const int cy = (k / 128) % 16 + dy;
                    if (cy < 0 || cy > 15) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int cx = k % 128 + dx, cz = k / (128 * 16) + dz;
                        if (cx < 0 || cx > 127 || cz < 0 || cz > 63) continue;
                        int lo, hi;
                        range((cz * 16 + cy) * 128 + cx, lo, hi);
                        for (int m = lo; m < hi; ++m) {
                            const int j = order_[std::size_t(m)];
                            if (j <= i) continue;
                            const Puff& b = puffs_[std::size_t(j)];
                            const V3 d = a.p - b.p;
                            const float reach = std::min(kPuffCrowdReach * (a.r + b.r), cell);
                            const float d2 = d.x * d.x + d.y * d.y + d.z * d.z;
                            if (d2 >= reach * reach) continue;
                            const float dl = std::sqrt(d2);
                            V3 u;
                            if (dl > 1e-4f) {
                                u = d * (1.0f / dl);
                            } else {
                                const float ang = float(i * 7 + j * 13) * 0.61803f * 2.0f * float(kPi);
                                u = V3{std::cos(ang), 0.0f, std::sin(ang)};
                            }
                            const float f = kPuffCrowd * (1.0f - dl / reach) * std::min(a.mass + b.mass, 1.0f);
                            // (each pushed as hard as the other holds smoke: a jet's puffs are half shares)
                            crowd_[std::size_t(i)] = crowd_[std::size_t(i)] + u * (f * puffShare(b));
                            crowd_[std::size_t(j)] = crowd_[std::size_t(j)] - u * (f * puffShare(a));
                            // Their textures settle towards each other's (one texture where they overlap).
                            const float w = 1.0f - dl / reach;
                            texSum_[std::size_t(i)] = texSum_[std::size_t(i)] + b.tex * w;
                            texSum_[std::size_t(j)] = texSum_[std::size_t(j)] + a.tex * w;
                            texW_[std::size_t(i)] += w;
                            texW_[std::size_t(j)] += w;
                        }
                    }
                }
        }
    }

    // ---- each puff: carried by the air (turbulence, the downwash, the dancers), taking it in (grows, slows), sinking
    const float drag = std::exp(-h * 0.9f);
    const float fade = std::exp(-h / (puffQuick_ ? 0.6f : kPuffFade));
    // With much smoke about (near kPuffMaxMass, or near the most puffs there may be), the old goes faster: room for
    // the next blast.
    const float full = std::max(std::clamp((puffMass_ / kPuffMaxMass - 0.8f) / 0.5f, 0.0f, 1.5f),
                                std::clamp((float(np) / float(kMaxPuffs) - 0.5f) / 0.4f, 0.0f, 1.5f));
    const float warm = std::exp(-h / kPuffWarm);
    float mass = 0;
    for (int i = 0; i < np; ++i) {
        Puff& p = puffs_[std::size_t(i)];
        p.v = p.v + crowd_[std::size_t(i)] * h;
        if (texW_[std::size_t(i)] > 0.0f) {
            const float w = texW_[std::size_t(i)];
            const V3 mean = texSum_[std::size_t(i)] * (1.0f / w);
            p.tex = p.tex + (mean - p.tex) * (std::min(1.0f, h * 2.5f) * w / (w + 0.5f));
        }
        V3 air = swirl(p.p, puffTime_);
        float pull = 0;  // how hard something blows it about (the dancers, the downwash)
        V3 push{0, 0, 0};
        for (int b = 0; b < blowCount_; ++b) {
            const Blow& bl = blows_[std::size_t(b)];
            const float dx = p.p.x - bl.x, dz = p.p.z - bl.z;
            const float q2 = (dx * dx + dz * dz) / (bl.radius * bl.radius);
            if (q2 >= 2.25f) continue;
            const float f = q2 < 1.0f ? (1.0f - q2) * (1.0f - q2) : 0.0f;
            const float q = std::sqrt(q2), rr = q * bl.radius + 1e-3f;
            const float ring = q2 < 1.0f ? q : (2.25f - q2) / 1.25f;
            const float out = bl.amount * 1.4f * std::max(0.0f, 1.0f - p.p.y / 1.0f) * ring;
            push = push + V3{out * dx / rr, -bl.amount * 1.8f * f, out * dz / rr};
            pull = std::max(pull, bl.amount * std::max(f, ring * 0.6f));
            p.mass *= std::exp(-h * bl.amount * 0.35f * f);
        }
        for (int b = 0; b < nb; ++b) {
            const Body& bd = near[std::size_t(b)];
            const float dx = p.p.x - bd.x, dz = p.p.z - bd.z;
            const float reach = bd.r + 0.55f * p.r;
            const float d2 = dx * dx + dz * dz;
            if (d2 >= reach * reach || p.p.y - 0.5f * p.r > bd.top) continue;
            const float d = std::sqrt(d2) + 1e-4f, w = 1.0f - d / reach;
            const float sp = 0.7f * w + 0.5f * std::sqrt(bd.vx * bd.vx + bd.vz * bd.vz) * w;
            push = push + V3{bd.vx * w + dx / d * sp, 0.0f, bd.vz * w + dz / d * sp};
            pull = std::max(pull, w);
        }
        air = air + push;
        V3 rel = p.v - air;
        const float sp = dance::length(rel);
        // Taking in air: it grows with the way it goes through it (and a little anyway), and slows as it does.
        if (p.r < kPuffMaxR) {
            const float dr = std::min(h * (kPuffEntrain * sp + 0.004f), kPuffMaxR - p.r);
            rel = rel * std::pow(p.r / (p.r + dr), kPuffKeep);
            p.r += dr;
        }
        rel = rel * (drag * (1.0f - std::min(1.0f, pull * h * 8.0f)));
        p.v = air + rel;
        p.v.y -= kPuffSink * p.heavy * p.cold * h;  // cold, heavy: it sinks
        p.p = p.p + p.v * h;
        p.tex = p.tex + p.v * (h * kPuffTexFollow);
        // The floor: it lands and spreads out along it (the way it was going, or its own way).
        const float bottom = 0.42f * p.r;
        if (p.p.y < bottom) {
            p.p.y = bottom;
            if (p.v.y < 0.0f) {
                float hx = p.v.x, hz = p.v.z;
                const float hl = std::sqrt(hx * hx + hz * hz);
                if (hl < 0.05f) {
                    const float a = p.seed * 2.0f * float(kPi) * 7.0f;
                    hx = std::cos(a);
                    hz = std::sin(a);
                } else {
                    hx /= hl;
                    hz /= hl;
                }
                const float s = -p.v.y * 0.75f;
                p.v.x += hx * s;
                p.v.z += hz * s;
                p.v.y = 0.0f;
            }
        }
        // The wall of visuals holds it.
        const float back = st.wallZ + 0.3f * p.r;
        if (p.p.z < back) {
            p.p.z = back;
            if (p.v.z < 0.0f) p.v.z = 0.0f;
        }
        p.cold *= warm;
        p.mass = p.mass * fade - h * kPuffThin * (0.6f + 0.8f * p.seed);  // (not all gone at once)
        if (full > 0.0f && p.age > 3.0f) p.mass *= std::exp(-h * full * 0.5f);
        p.age += h;
        mass += std::max(p.mass, 0.0f) * puffShare(p);
    }
    // Gone: faded, or out past the sides or the front of the stage.
    const float side = st.halfWidth * 2.2f, front = st.zFront + 1.5f;
    puffs_.erase(std::remove_if(puffs_.begin(), puffs_.end(),
                                [&](const Puff& p) {
                                    return p.mass <= 0.0f || (p.brief && p.age >= kPuffBrief1) ||
                                           (p.age > kPuffFadeIn && puffOpacity(p) < 0.002f) || std::fabs(p.p.x) > side ||
                                           p.p.z > front;
                                }),
                 puffs_.end());
    puffMass_ = mass;
}

void Fog::push(float px, float pz, float radius, float amount) {
    const float cw = (gx1_ - gx0_) / float(kGridW), ch = (gz1_ - gz0_) / float(kGridH);
    if (amount <= 0.0f) return;
    const int x0 = int(std::floor((px - radius - gx0_) / cw)), x1 = int(std::ceil((px + radius - gx0_) / cw));
    const int z0 = int(std::floor((pz - radius - gz0_) / ch)), z1 = int(std::ceil((pz + radius - gz0_) / ch));
    for (int z = std::max(0, z0); z <= std::min(kGridH - 1, z1); ++z)
        for (int x = std::max(0, x0); x <= std::min(kGridW - 1, x1); ++x) {
            const float cx = gx0_ + (float(x) + 0.5f) * cw, cz = gz0_ + (float(z) + 0.5f) * ch;
            const float d2 = ((cx - px) * (cx - px) + (cz - pz) * (cz - pz)) / (radius * radius);
            if (d2 >= 1.0f) continue;
            float& g = grid_[std::size_t(z * kGridW + x)];
            g = std::max(g, amount * (1.0f - d2) * (1.0f - d2));
        }
}

void Fog::blow(float x, float z, float radius, float amount) {
    if (radius > 0.0f) push(x, z, radius, std::clamp(amount, 0.0f, 1.0f));
    // The smoke puffs take it on their next steps.
    if (radius > 0.0f && amount > 0.0f && blowCount_ < int(blows_.size()))
        blows_[std::size_t(blowCount_++)] = {x, z, radius, std::clamp(amount, 0.0f, 1.0f)};
}

void Fog::stir(const Stage& st, const BodyOut* bodies, int bodyCount, double dt) {
    (void)st;
    // Fills back in (about 2 s) and spreads a little.
    const float keep = float(std::exp(-dt / 2.2));
    const float k = float(std::min(0.2, dt * 2.5));
    for (int z = 0; z < kGridH; ++z)
        for (int x = 0; x < kGridW; ++x) {
            const auto at = [&](int xx, int zz) {
                xx = std::clamp(xx, 0, kGridW - 1);
                zz = std::clamp(zz, 0, kGridH - 1);
                return grid_[std::size_t(zz * kGridW + xx)];
            };
            const float c = at(x, z);
            const float avg = 0.25f * (at(x - 1, z) + at(x + 1, z) + at(x, z - 1) + at(x, z + 1));
            scratch_[std::size_t(z * kGridW + x)] = (c + (avg - c) * k) * keep;
        }
    grid_.swap(scratch_);

    if (int(prevFeet_.size()) < bodyCount) prevFeet_.resize(std::size_t(bodyCount));
    for (int b = 0; b < bodyCount; ++b) {
        const BodyOut& body = bodies[b];
        if (body.parts.empty()) continue;
        // Legs stand in it (a little pushed aside); moving feet sweep it away, more the faster they go.
        push(body.rootFloor.x, body.rootFloor.z, 0.2f * std::max(body.size, 0.3f), 0.35f);
        for (int f = 0; f < 2; ++f) {
            const V3 p = body.feet[f];
            const V3 q = prevFeet_[std::size_t(b)][std::size_t(f)];
            const float speed = dt > 1e-4 ? dance::length(p - q) / float(dt) : 0.0f;
            if (p.y < 0.3f) push(p.x, p.z, 0.17f, std::clamp(0.3f + std::min(speed, 4.0f) * 0.35f, 0.0f, 0.95f));
            prevFeet_[std::size_t(b)][std::size_t(f)] = p;
        }
        // Floor work sweeps it aside.
        if (body.ground > 0.05f) {
            push(body.rootFloor.x, body.rootFloor.z, 0.42f, std::min(1.0f, body.ground * 1.2f));
            if (body.headCenter.y < 0.45f) push(body.headCenter.x, body.headCenter.z, 0.3f, std::min(1.0f, body.ground));
        }
    }
}

// ---- lasers

const std::vector<std::string>& laserColorNames() {
    static const std::vector<std::string> names{"green", "red", "blue", "cyan", "magenta", "rgb"};
    return names;
}

bool laserColorKnown(std::string_view name) {
    for (const std::string& n : laserColorNames())
        if (n == name) return true;
    return false;
}

dance::Rgb laserColor(std::string_view name, int p, double bar) {
    (void)bar;
    const dance::Rgb green{0.15f, 1.0f, 0.2f}, red{1.0f, 0.08f, 0.06f}, blue{0.15f, 0.3f, 1.0f},
        cyan{0.1f, 0.9f, 1.0f}, magenta{1.0f, 0.15f, 0.9f};
    if (name == "red") return red;
    if (name == "blue") return blue;
    if (name == "cyan") return cyan;
    if (name == "magenta") return magenta;
    if (name == "rgb") return p == 0 ? red : p == 1 ? green : blue;
    return green;
}

const char* Lasers::patternName(Pattern p) {
    switch (p) {
    case Pattern::Sweep: return "sweep";
    case Pattern::Scan: return "scan";
    case Pattern::Cross: return "cross";
    case Pattern::Tunnel: return "tunnel";
    case Pattern::Fan: return "fan";
    case Pattern::Chase: return "chase";
    case Pattern::Wave: return "wave";
    case Pattern::Burst: return "burst";
    case Pattern::Spin: return "spin";
    }
    return "?";
}

void LightShow::step(double dt, double beat, double drop) {
    dt = std::clamp(dt, 0.0, 0.25);
    const bool beatLine = beatSeen_ && crossed(lastBeat_, beat, 1.0);
    const bool fourBars = beatSeen_ && crossed(lastBeat_, beat, 16.0);
    const bool dropNow = drop > 0.5 && lastDrop_ <= 0.5;
    lastDrop_ = drop;
    lastBeat_ = beat;
    beatSeen_ = true;
    beat_ = beat;
    auto next = [&] {
        // The next pattern: seeded by how many came before, never the same twice.
        std::uint64_t h = mix64(salt_ + ++picks_);
        const int k = int(h % std::uint64_t(patterns_ - 1));
        pattern_ = (pattern_ + 1 + k) % patterns_;
        patternBar_ = std::floor(beat / 4.0);
    };
    if (want_ && level_ == 0.0f && !armed_) armed_ = true;  // on: from the next beat
    if (armed_ && (beatLine || !want_)) {
        armed_ = false;
        if (want_) {
            level_ = 1.0f;
            flash_ = 1.0f;
            patternBar_ = std::floor(beat / 4.0);
        }
    }
    if (!want_) level_ = std::max(0.0f, level_ - float(dt / 0.08));
    if (level_ > 0.0f) {
        if (fourBars && std::floor(beat / 4.0) - patternBar_ >= 3.5) next();  // a 4-bar line, held 4 bars
        if (dropNow) {
            next();
            flash_ = 1.6f;
        } else if (beatLine) {
            flash_ = std::max(flash_, 0.45f);
        }
    }
    flash_ *= float(std::exp(-dt / 0.12));
}

void Lasers::streaks(const Stage& st, std::string_view color, std::vector<Streak>& out) const {
    if (level_ <= 0.0f) return;
    constexpr double kPi2 = 2.0 * kPi;
    const double b = beat_;
    const double ph = b - std::floor(b);
    const float zp = st.wallZ + 0.3f;
    const float wp = st.halfWidthAt(zp) * 0.55f;
    const dance::V3 proj[3] = {{-wp, 1.55f, zp}, {0.0f, 1.85f, zp}, {wp, 1.55f, zp}};
    const float bright = level_ * (0.85f + 0.4f * flash_);
    const double bar = b / 4.0;
    auto beam = [&](int p, double yaw, double pitch, float k) {
        const dance::V3 o = proj[p];
        const dance::V3 d{float(std::sin(yaw) * std::cos(pitch)), float(std::sin(pitch)),
                          float(std::cos(yaw) * std::cos(pitch))};
        float t = 14.0f;
        bool hit = false;
        if (d.y < -1e-4f && -o.y / d.y < t) {
            t = -o.y / d.y;
            hit = true;
        }
        if (d.z < -1e-4f && (st.wallZ - o.z) / d.z < t) {
            t = (st.wallZ - o.z) / d.z;
            hit = true;
        }
        if (d.z > 1e-4f && (st.eyeZ - 2.5f - o.z) / d.z < t) {
            t = (st.eyeZ - 2.5f - o.z) / d.z;
            hit = false;
        }
        Streak s;
        s.kind = Streak::Laser;
        s.a = o;
        s.b = o + d * t;
        s.widthA = 0.006f;
        s.widthB = 0.006f + 0.004f * t;
        s.color = laserColor(color, p, bar);
        s.bright = bright * k;
        s.fadeEnd = !hit;
        out.push_back(s);
        if (hit) {
            Streak dot;
            dot.kind = Streak::Dot;
            dot.a = dot.b = s.b;
            dot.widthA = dot.widthB = 0.035f;
            dot.color = s.color;
            dot.bright = s.bright * 0.8f;
            out.push_back(dot);
        }
    };
    const double sweep = std::sin(kPi2 * b / 8.0);
    switch (pattern()) {
    case Pattern::Sweep:
        for (int p = 0; p < 3; ++p) {
            const double side = p - 1;
            const double centre = 0.45 * std::sin(kPi2 * b / 8.0 + side * 0.6) - side * 0.2;
            const double pitch = -0.1 + 0.05 * std::sin(kPi2 * b / 4.0);
            for (int i = 0; i < 9; ++i) beam(p, centre + 0.8 * (i / 8.0 - 0.5), pitch, 1.0f);
        }
        break;
    case Pattern::Scan: {
        // Tilting from the floor to over the camera on one beat, back on the next (eased: snaps then glides).
        const double e = 1.0 - std::pow(1.0 - ph, 3.0);
        const bool up = (std::int64_t(std::floor(b)) & 1) == 0;
        const double lo = -0.26, hi = 0.06;
        const double pitch = up ? lo + (hi - lo) * e : hi + (lo - hi) * e;
        for (int p = 0; p < 3; ++p)
            for (int i = 0; i < 7; ++i) beam(p, (p - 1) * 0.25 + 1.1 * (i / 6.0 - 0.5), pitch, 1.0f);
        break;
    }
    case Pattern::Cross:
        // Single beams from the outer projectors crossing over the middle, the middle one swinging the other way.
        for (int i = 0; i < 4; ++i) {
            const double w = std::sin(kPi2 * b / 4.0 + i * 0.9);
            beam(0, 0.25 + 0.35 * w, -0.12 - 0.03 * i, 1.0f);
            beam(2, -0.25 - 0.35 * w, -0.12 - 0.03 * i, 1.0f);
        }
        beam(1, -0.5 * sweep, -0.08, 1.0f);
        break;
    case Pattern::Tunnel: {
        // A cone of beams from the middle projector, aimed just above the camera, turning a quarter a bar.
        const double half = 0.11 + 0.03 * std::sin(kPi2 * b / 8.0);
        const double turn = kPi2 * b / 16.0;
        const double baseYaw = 0.0, basePitch = std::atan2(st.eyeZ * 0.18, st.eyeZ - zp) - 0.08;
        for (int i = 0; i < 14; ++i) {
            const double a = turn + kPi2 * i / 14.0;
            beam(1, baseYaw + half * std::cos(a), basePitch + half * std::sin(a), 0.85f);
        }
        break;
    }
    case Pattern::Fan: {
        // Each projector's fan snaps wide on the beat and closes in through it; the outer fans lean out.
        const double open = std::pow(1.0 - ph, 2.0);
        const double width = 0.12 + 1.05 * open;
        const double pitch = -0.07 - 0.05 * open;
        for (int p = 0; p < 3; ++p)
            for (int i = 0; i < 11; ++i) beam(p, (p - 1) * 0.3 + width * (i / 10.0 - 0.5), pitch, 1.0f);
        break;
    }
    case Pattern::Chase: {
        // 21 aims across the three projectors (7 each, left to right); two chasers step one aim a sixteenth, one from
        // each side, there and back (40 steps, 2.5 bars), crossing in the middle, each aim a tight bundle of 3 beams
        // and a tail of the 3 aims before it.
        constexpr int kAims = 21;
        auto aimAt = [&](int k, float bright) {
            const int p = k / 7, j = k % 7;
            const double yaw = (p - 1) * 0.42 + 0.6 * (j / 6.0 - 0.5);
            for (int t = -1; t <= 1; ++t) beam(p, yaw + 0.025 * t, -0.15 - 0.02 * std::abs(t), bright);
        };
        const std::int64_t step = std::int64_t(std::floor(b * 4.0));
        auto pos = [&](std::int64_t s) {
            const std::int64_t m = ((s % (2 * (kAims - 1))) + 2 * (kAims - 1)) % (2 * (kAims - 1));
            return int(m < kAims ? m : 2 * (kAims - 1) - m);
        };
        const float tail[4] = {1.0f, 0.6f, 0.35f, 0.18f};
        for (int k = 3; k >= 0; --k) {
            aimAt(pos(step - k), tail[k]);
            aimAt(kAims - 1 - pos(step - k), tail[k]);
        }
        break;
    }
    case Pattern::Wave: {
        // A broad sheet of 21 beams from the middle projector, its tilt rippling across with a wave that rolls once a
        // bar; the outer projectors' 7-beam fans ride the same wave at their place in it.
        auto wave = [&](double x) { return -0.07 + 0.06 * std::sin(kPi2 * (1.2 * x - bar)); };  // x: 0 left .. 1 right
        for (int i = 0; i < 21; ++i) {
            const double x = i / 20.0;
            beam(1, 1.6 * (x - 0.5), wave(x), 1.0f);
        }
        for (int p = 0; p < 3; p += 2)
            for (int i = 0; i < 7; ++i) {
                const double x = p == 0 ? i / 18.0 : 1.0 - i / 18.0;
                beam(p, (p - 1) * 0.3 + 0.5 * (i / 6.0 - 0.5), wave(x), 0.8f);
            }
        break;
    }
    case Pattern::Burst: {
        // On every eighth: 5 beams a projector in new scattered directions (hashed from the eighth, so the same music
        // gives the same burst), flashing on and dying over most of the eighth.
        const double e = b * 2.0;
        const std::int64_t n = std::int64_t(std::floor(e));
        const float k = float(std::max(0.0, 1.0 - (e - std::floor(e)) * 1.4));
        if (k > 0.0f)
            for (int p = 0; p < 3; ++p)
                for (int i = 0; i < 5; ++i) {
                    const std::uint64_t h = mix64(0x6275727374ull ^ (std::uint64_t(n) * 131 + std::uint64_t(p * 7 + i)));
                    const double u = double(h & 0xffff) / 65535.0, v = double((h >> 16) & 0xffff) / 65535.0;
                    beam(p, (p - 1) * 0.3 + 1.3 * (u - 0.5), -0.3 + 0.34 * v, k);
                }
        break;
    }
    case Pattern::Spin: {
        // Each projector turns four spokes round its aim (half a turn a bar), the outer two against the middle one.
        for (int p = 0; p < 3; ++p) {
            const double dir = p == 1 ? 1.0 : -1.0;
            const double turn = dir * kPi * bar + p * 0.4;
            const double r = 0.3 + 0.05 * std::sin(kPi2 * b / 2.0);
            for (int i = 0; i < 4; ++i) {
                const double a = turn + kPi2 * i / 4.0;
                beam(p, (p - 1) * 0.35 + r * std::cos(a), -0.1 + 0.75 * r * std::sin(a), 1.0f);
            }
        }
        break;
    }
    }
    // The apertures glow while they shine.
    for (int p = 0; p < 3; ++p) {
        Streak ap;
        ap.kind = Streak::Dot;
        ap.a = ap.b = proj[p];
        ap.widthA = ap.widthB = 0.05f;
        ap.color = laserColor(color, p, bar);
        ap.bright = bright * 0.6f;
        out.push_back(ap);
    }
}

// ---- laser sheets

const char* Sheets::patternName(Pattern p) {
    switch (p) {
    case Pattern::Ceiling: return "ceiling";
    case Pattern::Layers: return "layers";
    case Pattern::Lift: return "lift";
    case Pattern::Stairs: return "stairs";
    case Pattern::Rock: return "rock";
    case Pattern::Blades: return "blades";
    case Pattern::Cross: return "cross";
    }
    return "?";
}

void Sheets::sheets(const Stage& st, std::string_view color, std::vector<Sheet>& out, std::vector<Streak>& dots) const {
    if (level_ <= 0.0f) return;
    constexpr double kPi2 = 2.0 * kPi;
    const double b = beat_;
    const double ph = b - std::floor(b);
    const double bar = b / 4.0;
    const float zp = st.wallZ + 0.3f;
    const float wp = st.halfWidthAt(zp) * 0.55f;
    const float bright = level_ * (0.85f + 0.4f * flash_);
    const std::size_t first = out.size();
    // One sheet from aperture o (projector p's color): its middle direction turned by yaw and pitched, the plane
    // rolled about it.
    auto sheet = [&](dance::V3 o, int p, double yaw, double pitch, double roll, double half, float k) -> Sheet& {
        const float cy = float(std::cos(yaw)), sy = float(std::sin(yaw));
        const float cp = float(std::cos(pitch)), sp = float(std::sin(pitch));
        const dance::V3 mid{sy * cp, sp, cy * cp};
        const dance::V3 up{-sy * sp, cp, -cy * sp}, right{cy, 0.0f, -sy};
        Sheet s;
        s.o = o;
        s.mid = mid;
        s.n = up * float(std::cos(roll)) + right * float(std::sin(roll));
        s.half = float(half);
        s.reach = (st.eyeZ - 2.5f - o.z) / std::max(mid.z, 0.2f);
        s.color = laserColor(color, p, bar);
        s.bright = bright * k;
        out.push_back(s);
        return out.back();
    };
    const dance::V3 left{-wp, 1.55f, zp}, middle{0.0f, 1.85f, zp}, rightP{wp, 1.55f, zp};
    switch (pattern()) {
    case Pattern::Ceiling:
        // Just over the heads, rising a touch towards the camera, breathing over two bars.
        sheet(middle, 1, 0.0, 0.035 + 0.025 * std::sin(kPi2 * b / 8.0), 0.03 * std::sin(kPi2 * b / 16.0), 0.9, 1.0f);
        break;
    case Pattern::Layers: {
        // Three level sheets stacked at the back (knee, waist, over the heads); the beat's one blazes, the others glow
        // (low, middle, high, middle).
        static const int order[4] = {0, 1, 2, 1};
        const int lit = order[std::int64_t(std::floor(b)) & 3];
        const float hit = float(std::pow(1.0 - ph, 1.5));
        for (int i = 0; i < 3; ++i) {
            const float k = i == lit ? 0.55f + 0.6f * hit : 0.3f;
            sheet({0.0f, 0.5f + 0.62f * float(i), zp}, i, 0.0, 0.0, 0.0, 0.85, k);
        }
        break;
    }
    case Pattern::Lift: {
        // One level sheet gliding down to the floor over a bar and back up over the next (eased at the ends).
        const double u = 0.5 + 0.5 * std::cos(kPi2 * b / 8.0);
        sheet({0.0f, float(0.3 + 1.75 * u), zp}, 1, 0.0, 0.0, 0.0, 0.85, 1.0f);
        break;
    }
    case Pattern::Stairs: {
        // Down a level each beat (snapping, then still), from over the heads to the knees; up again on the next bar.
        const std::int64_t beatN = std::int64_t(std::floor(b));
        const int step = int(beatN & 3);
        const bool down = ((beatN >> 2) & 1) == 0;
        auto level = [&](int k) { return 1.95 - 0.5 * (down ? k : 3 - k); };
        const double e = std::min(1.0, ph / 0.12);
        const double from = step == 0 ? level(0) : level(step - 1);
        const double y = from + (level(step) - from) * (1.0 - std::pow(1.0 - e, 3.0));
        sheet({0.0f, float(y), zp}, 1, 0.0, 0.0, 0.0, 0.85, 0.8f + 0.35f * float(std::pow(1.0 - ph, 2.0)));
        break;
    }
    case Pattern::Rock:
        // Rolling side to side at head height, a swing a bar.
        sheet(middle, 1, 0.0, 0.0, 0.17 * std::sin(kPi2 * b / 8.0), 0.9, 1.0f);
        break;
    case Pattern::Blades: {
        // The ceiling chopped into ten blades sweeping across, half a blade a beat; they widen on the beat.
        Sheet& s = sheet(middle, 1, 0.0, 0.03, 0.0, 0.9, 1.1f);
        s.blades = 10.0f;
        s.duty = float(0.35 + 0.3 * std::pow(1.0 - ph, 2.0));
        s.phase = float(std::fmod(b * 0.5, 1.0));
        break;
    }
    case Pattern::Cross: {
        // From the outer projectors, rolled against each other (an X seen from the front), swapping every two beats.
        const double u = std::cos(kPi * b / 2.0);
        const double s = u * std::sqrt(std::abs(u));  // dwells at the ends a little longer
        sheet(left, 0, 0.12, -0.02, 0.2 * s, 0.75, 1.0f);
        sheet(rightP, 2, -0.12, -0.02, -0.2 * s, 0.75, 1.0f);
        break;
    }
    }
    if (out.size() - first > std::size_t(kMaxSheets)) out.resize(first + std::size_t(kMaxSheets));
    // The apertures glow while they shine.
    for (std::size_t i = first; i < out.size(); ++i) {
        Streak ap;
        ap.kind = Streak::Dot;
        ap.a = ap.b = out[i].o;
        ap.widthA = ap.widthB = 0.05f;
        ap.color = out[i].color;
        ap.bright = std::min(out[i].bright, bright) * 0.6f;
        dots.push_back(ap);
    }
}

void sheetShadow(const Sheet& s, const dance::BodyPart* parts, std::size_t count, float* bins) {
    const V3 side = dance::cross(s.mid, s.n);
    const float half = std::max(s.half, 0.01f);
    constexpr int N = kSheetShadowBins;
    for (std::size_t k = 0; k < count; ++k) {
        const dance::BodyPart& p = parts[k];
        const float grow = std::max(p.scaleX, p.scaleZ);
        const float rMax = std::max(p.r0, p.r1) * grow;
        if (rMax < 0.03f) continue;  // confetti, knots, eyes: too small to show
        const V3 a = p.frame.o, b = p.frame.o + p.frame.y * p.len;
        const float sa = dance::dot(a - s.o, s.n), sb = dance::dot(b - s.o, s.n);
        if (std::min(sa, sb) > rMax || std::max(sa, sb) < -rMax) continue;  // its plane misses it
        const int steps = std::clamp(int(std::ceil(p.len / (0.5f * rMax))), 1, 16);
        for (int i = 0; i <= steps; ++i) {
            const float t = float(i) / float(steps);
            const float r = (p.r0 + (p.r1 - p.r0) * t) * grow, sp = sa + (sb - sa) * t;
            if (std::fabs(sp) >= r) continue;
            const float rho = std::sqrt(r * r - sp * sp);  // the cut's radius
            const V3 c = a + (b - a) * t - s.n * sp;
            const V3 v = c - s.o;
            const float along = dance::dot(v, s.mid), across = dance::dot(v, side);
            const float d = std::sqrt(along * along + across * across);
            if (along <= 0.0f || d < rho + 0.05f) continue;
            const float th = std::atan2(across, along), al = std::asin(std::min(rho / d, 1.0f));
            const int b0 = std::max(0, int(std::floor(((th - al) / (2.0f * half) + 0.5f) * N)));
            const int b1 = std::min(N - 1, int(std::floor(((th + al) / (2.0f * half) + 0.5f) * N)));
            const float block = d + 0.6f * rho;
            for (int q = b0; q <= b1; ++q) bins[q] = std::min(bins[q], block);
        }
    }
}

// ---- cold sparks

Sparks::Sparks(std::uint64_t seed) : rng_(mix64(seed ^ 0x737061726bull)) { sparks_.reserve(kMaxSparks); }

float Sparks::rand01() {
    rng_ = mix64(rng_);
    return float(rng_ >> 40) / float(1u << 24);
}

void Sparks::fire(double beats) {
    pending_ = true;
    fresh_ = true;
    pendingBeats_ = std::clamp(beats, 1.0, 64.0);
}

void Sparks::clear() {
    pending_ = false;
    until_ = std::min(until_, time_);
}

void Sparks::layout(const Stage& st) {
    fountains_.clear();
    const float zb = st.wallZ + 0.12f, wb = st.halfWidthAt(zb) * 0.9f;
    for (float f : {-0.95f, -0.5f, 0.0f, 0.5f, 0.95f}) fountains_.push_back({f * wb, 0.0f, zb});
    const float zf = 0.55f, wf = st.halfWidthAt(zf) * 0.88f;
    fountains_.push_back({-wf, 0.0f, zf});
    fountains_.push_back({wf, 0.0f, zf});
}

void Sparks::step(double dt, double beat, double beatsPerSecond, const Stage& st) {
    dt = std::clamp(dt, 0.0, 0.25);
    const double bps = beatsPerSecond > 0 ? beatsPerSecond : 2.0;
    const bool beatLine = beatSeen_ && crossed(lastBeat_, beat, 1.0);
    lastBeat_ = beat;
    beatSeen_ = true;
    if (fountains_.empty()) layout(st);
    time_ += dt;
    if (pending_) {
        const double ph = beat - std::floor(beat);
        if ((fresh_ && ph < 1.0 / 6.0) || beatLine) {
            layout(st);
            start_ = time_;
            until_ = time_ + pendingBeats_ / bps;
            pending_ = false;
        }
        fresh_ = false;
    }
    // Emit: each fountain about 520 sparks a second, ramping up over the first tenth of a second.
    if (spraying()) {
        const double ramp = std::clamp((time_ - start_) / 0.1, 0.0, 1.0);
        carry_ += dt * 520.0 * ramp * double(fountains_.size());
        const int n = int(carry_);
        carry_ -= n;
        for (int i = 0; i < n; ++i) {
            if (int(sparks_.size()) >= kMaxSparks) break;
            const dance::V3 f = fountains_[std::size_t(i) % fountains_.size()];
            Spark s;
            const float a = 2.0f * float(kPi) * rand01(), c = 0.16f * std::sqrt(rand01());
            const float sp = 3.0f + 1.5f * rand01();
            s.v = {std::cos(a) * std::sin(c) * sp, std::cos(c) * sp, std::sin(a) * std::sin(c) * sp};
            s.p = f + dance::V3{0.0f, 0.03f, 0.0f} + s.v * float(dt * rand01());
            s.life = 0.7f + 0.7f * rand01();
            s.heat = 0.7f + 0.5f * rand01();
            sparks_.push_back(s);
            ++emitted_;
        }
    } else {
        carry_ = 0;
    }
    // Fly: gravity (a dancer is about 1.7 m: 5.8 units / s^2), a little drag; bounce low off the floor and skitter.
    const float h = float(dt);
    for (Spark& s : sparks_) {
        s.age += h;
        s.v.y -= 5.8f * h;
        const float drag = std::exp(-0.6f * h);
        s.v = s.v * drag;
        s.p = s.p + s.v * h;
        if (s.p.y < 0.0f) {
            s.p.y = 0.0f;
            if (s.v.y < -0.3f) ++bounces_;
            s.v.y = -s.v.y * 0.3f;
            s.v.x *= 0.7f;
            s.v.z *= 0.7f;
        }
    }
    sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(), [](const Spark& s) { return s.age >= s.life; }),
                  sparks_.end());
}

void Sparks::streaks(std::vector<Streak>& out) const {
    for (const Spark& s : sparks_) {
        const float t = s.age / s.life;
        // White hot, then gold, then orange, dimming.
        dance::Rgb c;
        if (t < 0.25f) {
            const float k = t / 0.25f;
            c = {1.0f, 0.95f - 0.2f * k, 0.8f - 0.5f * k};
        } else {
            const float k = std::min(1.0f, (t - 0.25f) / 0.75f);
            c = {1.0f, 0.75f - 0.4f * k, 0.3f - 0.24f * k};
        }
        Streak st;
        st.kind = Streak::Spark;
        st.b = s.p;
        st.a = s.p - s.v * 0.04f;  // a short streak along its motion
        st.widthA = 0.004f;
        st.widthB = 0.009f;
        st.color = c;
        st.bright = s.heat * std::pow(1.0f - t, 1.4f) * 1.5f;
        out.push_back(st);
    }
}

void Sparks::lights(std::vector<SparkLight>& out) const {
    if (!spraying()) return;
    const double ramp = std::clamp((time_ - start_) / 0.1, 0.0, 1.0);
    for (std::size_t i = 0; i < fountains_.size(); ++i) {
        // A quick seeded flicker per fountain.
        const double k = std::floor(time_ * 30.0);
        const float flick = 0.85f + 0.3f * float(mix64(std::uint64_t(k) * 31u + i) >> 40) / float(1u << 24);
        out.push_back({fountains_[i] + dance::V3{0.0f, 0.25f, 0.0f}, float(ramp) * flick});
    }
}

// ---- flame pyro

float flameGlow(float age, float open) {
    if (!flameBurning(age, open)) return 0.0f;
    // Up as the column shoots up (about a tenth of a second), held while the valve is open, then dying away as the fire
    // lets go, rises and breaks up.
    const float up = 1.0f - std::exp(-age / 0.05f);
    const float after = std::max(0.0f, age - open);
    const float down = std::exp(-after / 0.28f) * (1.0f - smoother(after / kPyroBurn));
    return up * down;
}

Pyro::Pyro(std::uint64_t seed) : rng_(mix64(seed ^ 0x7079726full)) {}

float Pyro::rand01() {
    rng_ = mix64(rng_);
    return float(rng_ >> 40) / float(1u << 24);
}

void Pyro::fire(PyroPattern pattern, double seconds, int repeats) {
    pending_ = true;
    pendingPattern_ = pattern;
    if (repeats <= 0) repeats = pattern == PyroPattern::Wave ? kPyroWaveRepeats : kPyroChaseRepeats;
    pendingRepeats_ = std::clamp(repeats, 1, kPyroMaxRepeats);
    fresh_ = true;
    pendingSeconds_ = std::clamp(seconds, 0.1, 4.0);
}

void Pyro::clear() {
    pending_ = false;
    chaseLeft_ = 0;
    wave_ = -1;
}

bool Pyro::active() const {
    if (pending_ || chaseLeft_ > 0 || wave_ >= 0 || !embers_.empty()) return true;
    for (const auto& j : shot_)
        for (const Shot& s : j)
            if (s.on >= 0 && flameBurning(float(time_ - s.on), s.open)) return true;
    return false;
}

void Pyro::layout(const Stage& st) {
    // Six along the back in front of the visuals, left to right, straight up. (Front corners, as the CO2's, sat on the
    // frame's bottom corners, over the back row's outer ones.)
    jets_.clear();
    axes_.clear();
    const float zb = st.wallZ + 0.3f, wb = st.halfWidthAt(zb) * 0.9f;
    for (float f : {-0.9f, -0.54f, -0.18f, 0.18f, 0.54f, 0.9f}) {
        jets_.push_back({f * wb, 0.0f, zb});
        axes_.push_back({0.0f, 1.0f, 0.0f});
    }
}

void Pyro::shoot(int jet, double on, double open) {
    // In the slot that burned out first (or is free).
    auto& slots = shot_[std::size_t(jet)];
    Shot* slot = &slots[0];
    for (Shot& s : slots)
        if (s.on < 0 || s.on < slot->on) slot = &s;
    slot->on = on;
    slot->open = float(open);
    slot->power = 0.88f + 0.24f * rand01();
    slot->seed = rand01();
    ++shots_;
}

void Pyro::sweep(double bps, bool leftToRight) {
    const double sixteenth = 0.25 / bps;
    const int n = int(jets_.size());
    for (int k = 0; k < n; ++k) shoot(leftToRight ? k : n - 1 - k, time_ + sixteenth * k, kPyroChaseShot);
}

void Pyro::waveStep() {
    const std::uint8_t jets = kPyroWave[std::size_t(wave_) % kPyroWave.size()];
    for (int j = 0; j < int(jets_.size()); ++j)
        if (jets & (1u << j)) shoot(j, time_, kPyroWaveShot);
    if (++wave_ >= waveSteps_) wave_ = -1;
}

void Pyro::step(double dt, double beat, double beatsPerSecond, const Stage& st) {
    dt = std::clamp(dt, 0.0, 0.25);
    const double bps = beatsPerSecond > 0 ? beatsPerSecond : 2.0;
    const bool beatLine = beatSeen_ && crossed(lastBeat_, beat, 1.0);
    lastBeat_ = beat;
    beatSeen_ = true;
    if (jets_.empty()) layout(st);
    time_ += dt;
    if (pending_) {
        const double ph = beat - std::floor(beat);
        if ((fresh_ && ph < 1.0 / 6.0) || beatLine) {
            layout(st);
            chaseLeft_ = 0;
            wave_ = -1;
            if (pendingPattern_ == PyroPattern::Chase) {
                sweep(bps, true);
                chaseRight_ = false;
                chaseLeft_ = kPyroChaseSweeps * pendingRepeats_ - 1;
            } else if (pendingPattern_ == PyroPattern::Wave) {
                wave_ = 0;
                waveSteps_ = int(kPyroWave.size()) * pendingRepeats_;
                waveStep();
            } else {
                for (int j = 0; j < int(jets_.size()); ++j) shoot(j, time_, pendingSeconds_);
            }
            pending_ = false;
        }
        fresh_ = false;
    } else if (chaseLeft_ > 0 && beatLine) {
        sweep(bps, chaseRight_);
        chaseRight_ = !chaseRight_;
        --chaseLeft_;
    } else if (wave_ >= 0 && beatLine) {
        waveStep();
    }
    emitEmbers(dt);
}

void Pyro::emitEmbers(double dt) {
    // Thrown up out of each burning shot: most while it roars (the valve open), a burst as the fire lets go of the
    // nozzle, fewer as it burns out; from inside the fire, the head most, as the shader's flameShape grows it.
    const float H = kPyroHeight;
    for (std::size_t j = 0; j < jets_.size() && j < shot_.size(); ++j)
        for (const Shot& s : shot_[j]) {
            if (s.on < 0) continue;
            const float age = float(time_ - s.on);
            if (age < 0.05f || !flameBurning(age, s.open)) continue;
            const float after = std::max(0.0f, age - s.open);
            const float rate = (age < s.open ? 140.0f : 260.0f * std::exp(-after / 0.25f)) * s.power;
            emberCarry_ += dt * rate;
            const int n = int(emberCarry_);
            emberCarry_ -= n;
            const float yf = H * (1.0f - std::exp(-age / 0.07f)) + after * (0.7f + 1.2f * after);
            const float yb = after * (2.0f + 3.0f * after);
            const float R = H * (0.07f + 0.09f * std::min(1.0f, age / 0.3f) + 0.1f * after);
            for (int i = 0; i < n && int(embers_.size()) < kMaxEmbers; ++i) {
                Ember e;
                const float head = rand01();
                const float y = head < 0.6f ? yf - R * (0.2f + 1.4f * rand01())  // from the head
                                            : yb + (yf - yb) * rand01();        // ... or up the column
                const float a = 2.0f * float(kPi) * rand01(), r = R * (head < 0.6f ? 0.9f : 0.4f) * std::sqrt(rand01());
                e.p = jets_[j] + axes_[j] * std::max(y, 0.05f) + dance::V3{std::cos(a) * r, 0.0f, std::sin(a) * r};
                const float up = 1.2f + 2.4f * rand01() + (age < s.open ? 1.0f : 0.0f);
                e.v = dance::V3{std::cos(a) * 0.5f * rand01(), up, std::sin(a) * 0.5f * rand01()};
                e.life = 0.45f + 1.1f * rand01() * rand01();
                e.heat = 0.6f + 0.6f * rand01();
                e.phase = 6.2832f * rand01();
                embers_.push_back(e);
            }
        }
    // Fly: carried up on the hot air (slowing as it cools), drag, a wobble in the turbulence; gone when burned out.
    const float h = float(dt);
    for (Ember& e : embers_) {
        e.age += h;
        const float lift = 1.6f * std::max(0.0f, 1.0f - e.age / e.life) - 0.25f;
        e.v.y += lift * h;
        e.v = e.v * std::exp(-1.1f * h);
        e.v.x += std::sin(e.phase + e.age * 9.0f) * 2.2f * h;
        e.v.z += std::cos(e.phase * 1.7f + e.age * 7.0f) * 1.6f * h;
        e.p = e.p + e.v * h;
    }
    embers_.erase(std::remove_if(embers_.begin(), embers_.end(), [](const Ember& e) { return e.age >= e.life; }),
                  embers_.end());
}

void Pyro::streaks(std::vector<Streak>& out) const {
    for (const Ember& e : embers_) {
        const float t = e.age / e.life;
        // Yellow-hot, orange, then a deep red ember winking out.
        dance::Rgb c;
        if (t < 0.3f) {
            const float k = t / 0.3f;
            c = {1.0f, 0.85f - 0.3f * k, 0.45f - 0.35f * k};
        } else {
            const float k = std::min(1.0f, (t - 0.3f) / 0.7f);
            c = {1.0f, 0.55f - 0.35f * k, 0.1f - 0.08f * k};
        }
        // (A twinkle: embers tumble.)
        const float tw = 0.75f + 0.25f * std::sin(e.phase * 3.0f + e.age * 31.0f);
        Streak st;
        st.kind = Streak::Spark;
        st.b = e.p;
        st.a = e.p - e.v * 0.022f;
        st.widthA = 0.007f;
        st.widthB = 0.013f;
        st.color = c;
        st.bright = e.heat * std::pow(1.0f - t, 1.1f) * tw * 2.4f;
        out.push_back(st);
    }
}

void Pyro::flames(std::vector<Flame>& out) const {
    for (std::size_t j = 0; j < jets_.size() && j < shot_.size(); ++j)
        for (const Shot& s : shot_[j]) {
            if (s.on < 0) continue;
            const float age = float(time_ - s.on);
            if (!flameBurning(age, s.open)) continue;
            Flame f;
            f.base = jets_[j];
            f.axis = axes_[j];
            f.age = age;
            f.open = s.open;
            f.power = s.power;
            f.seed = s.seed;
            out.push_back(f);
        }
}

void Pyro::lights(std::vector<SparkLight>& out) const {
    for (std::size_t j = 0; j < jets_.size() && j < shot_.size(); ++j) {
        // The jet's fire (its shots together), from about the middle of the brightest one; a quick seeded flicker.
        float level = 0.0f, best = 0.0f, y = 0.0f;
        for (const Shot& s : shot_[j]) {
            if (s.on < 0) continue;
            const float age = float(time_ - s.on), g = flameGlow(age, s.open) * s.power;
            level += g;
            if (g > best) {
                best = g;
                const float after = std::max(0.0f, age - s.open);
                y = kPyroHeight * (0.45f + 0.5f * after);
            }
        }
        if (level <= 0.002f) continue;
        const double k = std::floor(time_ * 24.0);
        const float flick = 0.85f + 0.3f * float(mix64(std::uint64_t(k) * 37u + j) >> 40) / float(1u << 24);
        SparkLight l;
        l.p = jets_[j] + axes_[j] * y;
        l.level = std::min(level, 1.6f) * flick * 1.4f;
        l.color = {1.0f, 0.5f, 0.17f};
        l.falloff = 1.6f;
        out.push_back(l);
    }
}

// ---- lasers through a prism (Peter 2026-12-05)

dance::Rgb spectral(float u) {
    // Seven laser-like stops, red to violet, each about as bright to the eye as the next (green and yellow a little
    // held back, blue and violet a little pushed: they read dim next to the rest).
    static const dance::Rgb kStops[kPrismColors] = {{1.0f, 0.06f, 0.04f}, {1.0f, 0.42f, 0.0f}, {0.95f, 0.88f, 0.0f},
                                                    {0.1f, 1.0f, 0.12f},  {0.0f, 0.8f, 1.0f},  {0.12f, 0.28f, 1.0f},
                                                    {0.62f, 0.12f, 1.0f}};
    if (!std::isfinite(u)) u = 0.0f;
    const float x = std::clamp(u, 0.0f, 1.0f) * float(kPrismColors - 1);
    const int i = std::min(int(x), kPrismColors - 2);
    const float f = x - float(i);
    const dance::Rgb a = kStops[i], b = kStops[i + 1];
    return {a.r + (b.r - a.r) * f, a.g + (b.g - a.g) * f, a.b + (b.b - a.b) * f};
}

void Prism::fire() {
    if (!run_) ++fired_;
    run_ = true;
    runStart_ = beat_;
    flash_ = 1.0f;
    if (!want_) byDrop_ = true;
    // Not there yet: it drops in fast, the beams finding it on the way down.
    if (down_ < 0.95f) fast_ = true;
    // The drop spins it up (step: a turn every kPrismDropTurnBeats, easing back to its quiet turn).
    pendingSpin_ = true;
}

void Prism::clear() {
    want_ = false;
    byDrop_ = false;
    run_ = false;
}

void Prism::step(double dt, double beat, double beatsPerSecond, double build, const Stage& st, bool ballUp) {
    dt = std::clamp(dt, 0.0, 0.25);
    const double bps = beatsPerSecond > 0 ? beatsPerSecond : 2.0;
    const bool beatLine = beatSeen_ && crossed(lastBeat_, beat, 1.0);
    lastBeat_ = beat;
    beatSeen_ = true;
    beat_ = beat;
    time_ += dt;
    if (pendingSpin_) {
        spinRate_ = std::max(spinRate_, 2.0 * kPi * bps / kPrismDropTurnBeats);
        pendingSpin_ = false;
    }

    // The moment: full for kPrismFullBeats, then fading out by kPrismBeats; a punch on every beat.
    if (run_ && beat - runStart_ >= kPrismBeats) {
        run_ = false;
        if (!want_) byDrop_ = false;
    }
    float target = 0.0f;
    if (run_) {
        const double e = std::max(0.0, beat - runStart_);
        const float env = e < kPrismFullBeats ? 1.0f
                                              : 1.0f - smoother(float((e - kPrismFullBeats) / (kPrismBeats - kPrismFullBeats)));
        const double ph = beat - std::floor(beat);
        target = env * (0.72f + 0.4f * float(std::exp(-ph * 5.0)));
    }
    if (beatLine && run_) flash_ = std::max(flash_, 0.25f);
    // Snaps on (60 ms), fades out quicker than it builds (a cut moment's beams go in a quarter second).
    if (target > blaze_) blaze_ = std::min(target, blaze_ + float(dt / 0.06));
    else blaze_ = std::max(target, blaze_ - float(dt / (run_ ? 0.18 : 0.25)));
    flash_ *= float(std::exp(-dt / 0.35));

    // Down while on, firing or brought in by a drop; up after.
    const bool down = want_ || byDrop_ || run_;
    if (down) down_ = std::min(1.0f, down_ + float(dt / (fast_ ? 0.45 : 2.8)));
    else {
        down_ = std::max(0.0f, down_ - float(dt / 2.5));
        fast_ = false;
    }
    if (down_ >= 1.0f) fast_ = false;

    // A build: a single beam from the middle projector hunting for it, finding it at the top of the build (only while
    // it hangs there and is not firing).
    build_ = float(std::clamp(std::isfinite(build) ? build : 0.0, 0.0, 1.0));
    const float searchTo = (!run_ && down_ >= 0.99f && build_ > 0.02f) ? smoother(std::min(1.0f, build_ / 0.95f)) : 0.0f;
    if (searchTo > search_) search_ = std::min(searchTo, search_ + float(dt / 0.4));
    else search_ = std::max(searchTo, search_ - float(dt / (run_ ? 0.05 : 0.6)));

    // Turning: one turn every kPrismTurnBeats quiet; the drop's fast spin eases back over about two bars.
    const double quiet = 2.0 * kPi * bps / kPrismTurnBeats;
    spinRate_ += (quiet - spinRate_) * std::min(1.0, dt / 2.2);
    spin_ = std::fmod(spin_ + spinRate_ * dt, 2.0 * kPi);

    // Where it hangs: over the back of the floor, in the middle (to the right while the mirror ball hangs there).
    const float top = st.ceiling + kPrismRadius + 0.4f;
    const float hang = std::min(st.hangY - 0.2f, st.ceiling - kPrismRadius - 0.3f);
    float e = smoother(down_);
    if (fast_) e = 1.0f - (1.0f - down_) * (1.0f - down_) * (1.0f - down_);  // drops in, slowing as it arrives
    const float wantX = ballUp ? 0.58f * st.halfWidthAt(kPrismZ) : 0.0f;
    if (down_ <= 0.0f) center_.x = wantX;
    else center_.x += (wantX - center_.x) * float(std::min(1.0, dt / 1.2));
    const float bob = 0.025f * float(std::sin(2.0 * kPi * beat / 8.0));
    center_.y = top + (hang - top) * e + bob * e;
    center_.z = kPrismZ;

    // Where the beams come from: the lasers' three projectors at the back, two low at the front corners and two out at
    // the sides, level with it.
    const float zp = st.wallZ + 0.3f;
    const float wp = st.halfWidthAt(zp) * 0.55f;
    proj_[0] = {-wp, 1.55f, zp};
    proj_[1] = {0.0f, 1.85f, zp};
    proj_[2] = {wp, 1.55f, zp};
    const float zf = 1.3f, wf = st.halfWidthAt(zf) * 0.98f;
    proj_[3] = {-wf, 0.04f, zf};
    proj_[4] = {wf, 0.04f, zf};
    const float ws = st.halfWidthAt(kPrismZ) * 1.05f;
    proj_[5] = {-ws, center_.y - 0.25f, kPrismZ + 0.2f};
    proj_[6] = {ws, center_.y - 0.25f, kPrismZ + 0.2f};
}

PrismGem Prism::gem() const {
    PrismGem g;
    g.center = center_;
    g.spin = float(spin_);
    const float hit = search_ > 0.92f ? (search_ - 0.92f) / 0.08f : 0.0f;
    g.flare = std::min(1.4f, 0.1f + blaze_ * 0.6f + flash_ * 0.4f + 0.3f * hit);
    g.opacity = std::clamp(down_ * 6.0f, 0.0f, 1.0f);
    return g;
}

namespace {
// Where a beam from o along unit d ends: on the floor or the wall of visuals (hit), else in the air short of the
// camera (faded out there).
float beamEnd(const Stage& st, const V3& o, const V3& d, bool& hit) {
    float t = 14.0f;
    hit = false;
    if (d.y < -1e-4f && -o.y / d.y < t) {
        t = -o.y / d.y;
        hit = true;
    }
    if (d.z < -1e-4f && (st.wallZ - o.z) / d.z < t) {
        t = (st.wallZ - o.z) / d.z;
        hit = true;
    }
    if (d.z > 1e-4f && (st.eyeZ - 2.5f - o.z) / d.z < t) {
        t = (st.eyeZ - 2.5f - o.z) / d.z;
        hit = false;
    }
    return t;
}
}  // namespace

void Prism::streaks(const Stage& st, std::vector<Streak>& out) const {
    if (down_ <= 0.0f) return;
    const V3 c = center_;
    const float R = kPrismRadius;
    const dance::Rgb white{0.86f, 0.93f, 1.0f};
    auto line = [&](V3 a, V3 b, dance::Rgb col, float bright, bool fade, float w0, float w1) {
        Streak s;
        s.kind = Streak::Laser;
        s.a = a;
        s.b = b;
        s.widthA = w0;
        s.widthB = w1;
        s.color = col;
        s.bright = bright;
        s.fadeEnd = fade;
        out.push_back(s);
    };
    auto dot = [&](V3 p, dance::Rgb col, float bright, float w) {
        Streak s;
        s.kind = Streak::Dot;
        s.a = s.b = p;
        s.widthA = s.widthB = w;
        s.color = col;
        s.bright = bright;
        out.push_back(s);
    };
    // The fans of rainbow beams: each leaves the diamond split into the spectrum, the colors spreading apart; the
    // fans turn with it. `level`: how bright; `fans`: how many.
    auto fans = [&](float level, int count) {
        const float spread = 0.075f + 0.045f * std::min(1.0f, level);
        for (int k = 0; k < count; ++k) {
            const std::uint64_t h = mix64(0x707269736dull + std::uint64_t(k));
            const float r0 = float(h >> 40) / float(1u << 24), r1 = float((h >> 16) & 0xffffff) / float(1u << 24);
            const double yaw = spin_ + 2.0 * kPi * (k + 0.35 * r0) / kPrismBundles;
            // Mostly down onto the floor and the wall, every third out over the heads.
            const double pitch = k % 3 == 2 ? 0.05 + 0.3 * r1 : -0.85 + 0.6 * r1;
            const float kb = level * (1.0f + 0.45f * r0);
            for (int i = 0; i < kPrismColors; ++i) {
                const float u = float(i) / float(kPrismColors - 1);
                const double dy = (u - 0.5f) * spread;
                const double p = pitch + 0.3 * dy;
                const V3 d{float(std::sin(yaw + dy) * std::cos(p)), float(std::sin(p)), float(std::cos(yaw + dy) * std::cos(p))};
                const V3 o = c + d * (R * 0.75f);
                bool hit = false;
                const float t = beamEnd(st, o, d, hit);
                const dance::Rgb col = spectral(u);
                line(o, o + d * t, col, kb, !hit, 0.007f, 0.007f + 0.0025f * t);
                if (hit) dot(o + d * t, col, kb * 0.75f, 0.03f);
            }
        }
    };
    // Quiet: a faint light inside it (the gem drawn over it makes it glint as it turns).
    dot(c, white, 0.18f, R * 1.2f);
    if (blaze_ > 0.001f) {
        // In: white beams from every projector, converging on it (ending at its surface).
        for (int p = 0; p < kPrismSources; ++p) {
            const V3 to = c - proj_[p];
            const float len = dance::length(to);
            if (len < R) continue;
            const V3 d = to * (1.0f / len);
            const float k = blaze_ * (p == 1 ? 1.8f : 1.6f);
            line(proj_[p], proj_[p] + d * (len - R * 0.6f), white, k, false, 0.012f, 0.012f);
            if (p < 3) dot(proj_[p], white, k * 0.7f, 0.03f);  // the aperture (the others out of the picture)
        }
        // Where they meet: a white blaze (the gem drawn over it refracts it).
        dot(c, white, blaze_ * 1.3f + flash_ * 0.6f, R * 1.6f);
        dot(c, white, blaze_ * 0.35f, R * 5.0f);
        fans(blaze_, kPrismBundles);
    }
    if (search_ > 0.001f) {
        // The build's beam: hunting round it, closing in as the build rises; found, one faint fan leaves it.
        const V3 to = c - proj_[1];
        const float len = dance::length(to);
        V3 d = to * (1.0f / std::max(len, 1e-3f));
        const float miss = std::pow(1.0f - search_, 1.6f) * 0.9f;
        const double a = time_ * 2.3;
        // (circling round it, never across it until found)
        const float yaw = std::atan2(d.x, d.z) + miss * float(std::cos(a));
        const float pitch = std::asin(std::clamp(d.y, -1.0f, 1.0f)) + 0.8f * miss * float(std::sin(a));
        d = {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
        const float k = 0.45f + 0.55f * search_;
        if (miss < 0.02f) {
            line(proj_[1], proj_[1] + d * (len - R * 0.6f), white, k, false, 0.008f, 0.008f);
            dot(c, white, 0.7f * k, R * 1.4f);
            fans(0.4f * (1.0f - miss / 0.02f), 3);
        } else {
            bool hit = false;
            const float t = beamEnd(st, proj_[1], d, hit);
            line(proj_[1], proj_[1] + d * t, white, k, !hit, 0.008f, 0.008f + 0.004f * t);
            if (hit) dot(proj_[1] + d * t, white, 0.7f * k, 0.035f);
        }
        dot(proj_[1], white, 0.6f * k, 0.03f);
    }
}

void Prism::lights(std::vector<SparkLight>& out) const {
    if (blaze_ <= 0.002f) return;
    // White from the diamond, washing slowly through the spectrum as it turns.
    SparkLight l;
    l.p = center_;
    l.level = std::min(1.5f, blaze_ * 1.1f + flash_ * 0.4f);
    const dance::Rgb h = spectral(float(std::fmod(spin_ / (2.0 * kPi) * 2.0, 1.0)));
    l.color = {0.55f + 0.45f * h.r, 0.55f + 0.45f * h.g, 0.55f + 0.45f * h.b};
    l.falloff = 0.9f;
    out.push_back(l);
}

// ---- drop looks
namespace {
constexpr const char* kDropLookNames[kDropLookCount] = {"co2sparks", "co2chase", "flames", "flamechase",
                                                             "flamewave"};
}  // namespace

const char* dropLookName(DropLook l) {
    const int i = int(l);
    return i >= 0 && i < kDropLookCount ? kDropLookNames[i] : "";
}

std::string dropLookNames() {
    std::string s;
    for (int i = 0; i < kDropLookCount; ++i) {
        if (i) s += ", ";
        s += kDropLookNames[i];
    }
    return s;
}

std::optional<std::uint32_t> parseDropLooks(std::string_view list) {
    std::string all;
    for (char c : list)
        if (!std::isspace(static_cast<unsigned char>(c))) all.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    if (all == "none") return 0u;
    if (all == "all") return kAllDropLooks;
    if (all.empty()) return std::nullopt;
    std::uint32_t mask = 0;
    std::size_t at = 0;
    while (at <= all.size()) {
        const std::size_t comma = std::min(all.find(',', at), all.size());
        if (comma > at) {
            const std::string_view name = std::string_view(all).substr(at, comma - at);
            int found = -1;
            for (int i = 0; i < kDropLookCount; ++i)
                if (name == kDropLookNames[i]) found = i;
            if (found >= 0) mask |= 1u << found;
            else if (name != "prism" && name != "co2" && name != "sparks") return std::nullopt;  // old looks (2026-12-06)
        }
        at = comma + 1;
    }
    return mask;
}

std::string dropLooksText(std::uint32_t mask) {
    mask &= kAllDropLooks;
    if (!mask) return "none";
    std::string s;
    for (int i = 0; i < kDropLookCount; ++i)
        if (mask & (1u << i)) {
            if (!s.empty()) s += ',';
            s += kDropLookNames[i];
        }
    return s;
}

int pickDropLook(std::uint32_t mask, int last, std::uint32_t& rng) {
    mask &= kAllDropLooks;
    if (!mask) return -1;
    std::uint32_t from = mask;
    if (last >= 0 && last < kDropLookCount && (mask & ~(1u << last))) from &= ~(1u << last);
    int n = 0;
    for (int i = 0; i < kDropLookCount; ++i) n += (from >> i) & 1u;
    rng = rng * 1664525u + 1013904223u;
    int k = int((rng >> 16) % std::uint32_t(n));
    for (int i = 0; i < kDropLookCount; ++i)
        if ((from >> i) & 1u) {
            if (k == 0) return i;
            --k;
        }
    return -1;
}

const char* dropFlamesName(DropFlames f) {
    return f == DropFlames::Every ? "every" : f == DropFlames::Sometimes ? "sometimes" : "off";
}

std::optional<DropFlames> parseDropFlames(std::string_view s) {
    std::string v;
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c))) v.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    if (v == "off" || v == "0" || v == "none") return DropFlames::Off;
    if (v == "sometimes") return DropFlames::Sometimes;
    if (v == "every" || v == "on" || v == "1") return DropFlames::Every;
    return std::nullopt;
}

bool dropFlamesFire(DropFlames f, bool firedLast, std::uint32_t& rng) {
    if (f == DropFlames::Every) return true;
    if (f == DropFlames::Off || firedLast) return false;
    // After a drop without: even odds. The share p of drops with flames: p = (1 - p) / 2, so p = 1/3.
    rng = rng * 1664525u + 1013904223u;
    return ((rng >> 16) & 1u) != 0;
}

}  // namespace reforce::engine::stagefx
