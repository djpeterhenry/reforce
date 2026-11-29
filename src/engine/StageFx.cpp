// reforce extension: the mirror ball, low fog and CO2 jets (engine/StageFx.hpp).
#include "engine/StageFx.hpp"

#include <algorithm>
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

bool Fog::active() const {
    if (density_ > 0.0f || linger_ > 0.002f || pending_) return true;
    for (int j = 0; j < jetCount_; ++j)
        if (jets_[std::size_t(j)].on >= 0 && (jets_[std::size_t(j)].off < 0 || time_ - jets_[std::size_t(j)].off < 1.8))
            return true;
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
            const double sixteenth = 0.25 / bps;
            for (int j = 0; j < jetCount_; ++j) {
                Jet& jt = jets_[std::size_t(j)];
                jt.on = time_ + (pendingChase_ ? sixteenth * j : 0.0);
                jt.off = jt.on + (pendingChase_ ? kJetChaseSeconds : pendingSeconds_);
            }
            bursts_ += jetCount_;
            pending_ = false;
        }
        pendingFresh_ = false;
    }
    // What the jets leave sinks to the floor (more the longer they blow), then fades.
    int blowing = 0;
    for (int j = 0; j < jetCount_; ++j) {
        const Jet& jt = jets_[std::size_t(j)];
        if (jt.on >= 0 && time_ >= jt.on && time_ < jt.off) ++blowing;
    }
    linger_ = std::min(1.0f, linger_ + float(dt) * 0.09f * float(blowing));
    if (blowing == 0) linger_ *= float(std::exp(-dt / (quick_ ? 0.6 : 7.0)));
    if (linger_ < 0.002f && blowing == 0) linger_ = 0;

    // The grid covers the floor in front of the wall.
    gx1_ = st.halfWidth * 1.6f;
    gx0_ = -gx1_;
    gz0_ = st.wallZ;
    gz1_ = st.zFront;
    stir(st, bodies, bodyCount, dt);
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

    const float cw = (gx1_ - gx0_) / float(kGridW), ch = (gz1_ - gz0_) / float(kGridH);
    auto push = [&](float px, float pz, float radius, float amount) {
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
    };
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

void Fog::jets(std::vector<JetView>& out) const {
    out.clear();
    for (int j = 0; j < jetCount_; ++j) {
        const Jet& jt = jets_[std::size_t(j)];
        if (jt.on < 0 || time_ < jt.on) continue;
        if (jt.off >= 0 && time_ - jt.off >= 1.8) continue;
        JetView v;
        v.x = jt.x;
        v.z = jt.z;
        v.tilt = jt.tilt;
        v.ageOn = float(time_ - jt.on);
        v.ageOff = time_ >= jt.off ? float(time_ - jt.off) : -1.0f;
        out.push_back(v);
    }
}

}  // namespace reforce::engine::stagefx
