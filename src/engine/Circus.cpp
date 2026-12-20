// reforce extension: circus tricks, the show and its common parts (engine/Circus.hpp; docs/dancers-design.md "Circus
// tricks"). The acts themselves are in CircusAcro.cpp, CircusProps.cpp and CircusAerial.cpp.
#include "engine/Circus.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>

#include "engine/CircusAct.hpp"

namespace reforce::engine::circus {

namespace {
struct TrickInfo {
    Trick t;
    const char* name;
    int performers;
};
constexpr TrickInfo kTricks[] = {
    {Trick::Tumble, "tumble", 1},     {Trick::Poi, "poi", 1},
    {Trick::Fire, "fire", 1},       {Trick::Unicycle, "unicycle", 1},
    {Trick::Hoop, "hoop", 0},       
    {Trick::Wheel, "wheel", 1},     {Trick::Silks, "silks", 0},       {Trick::Teeter, "teeter", 2},
};
}  // namespace

const char* trickName(Trick t) {
    for (const auto& k : kTricks)
        if (k.t == t) return k.name;
    return "?";
}

std::optional<Trick> parseTrick(std::string_view s) {
    std::string l;
    for (char ch : s) l.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
    for (const auto& k : kTricks)
        if (l == k.name) return k.t;
    if (l == "tumbling" || l == "flip" || l == "flips" || l == "acro") return Trick::Tumble;
    if (l == "firepoi" || l == "flames") return Trick::Fire;
    if (l == "ledpoi") return Trick::Poi;
    if (l == "lyra" || l == "aerial" || l == "hoops") return Trick::Hoop;
    if (l == "cyr" || l == "cyrwheel" || l == "germanwheel" || l == "rhoenrad") return Trick::Wheel;
    if (l == "silk" || l == "tissu" || l == "fabric") return Trick::Silks;
    if (l == "teeterboard" || l == "seesaw" || l == "board") return Trick::Teeter;
    return std::nullopt;
}

int trickPerformers(Trick t) {
    for (const auto& k : kTricks)
        if (k.t == t) return k.performers;
    return 1;
}

// ---- common parts

double nextBar(const dance::MusicState& m, double ahead) {
    // (The bar count runs with the beat: 4 beats a bar.)
    const double barAt = m.bar + ahead / 4.0;
    return m.beat + (std::ceil(barAt - 1e-9) - m.bar) * 4.0;
}

double nextEight(const dance::MusicState& m, double ahead) {
    const double ph = m.phrase - std::floor(m.phrase);  // 0..1 through a 16-bar phrase
    const double inPhrase = ph * 64.0 + ahead;
    return m.beat + (std::ceil(inPhrase / 32.0 - 1e-9) * 32.0 - ph * 64.0);
}

dance::BodyPart capsule(V3 a, V3 b, float r0, float r1, dance::Rgb c, std::uint8_t fabric, bool outline) {
    dance::BodyPart p;
    const V3 d = b - a;
    const float len = dance::length(d);
    const V3 axis = len > 1e-5f ? d * (1.0f / len) : V3{0, 1, 0};
    p.frame = dance::frameAlong(a, axis, std::fabs(axis.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0});
    p.len = len;
    p.r0 = r0;
    p.r1 = r1;
    p.color0 = p.color1 = c;
    p.fabric[0] = p.fabric[1] = fabric;
    p.outline = outline;
    return p;
}

dance::BodyPart ball(V3 at, float r, dance::Rgb c, std::uint8_t fabric, bool outline) {
    return capsule(at, at, r, r, c, fabric, outline);
}

V3 turn(V3 v, V3 n, float a) {
    const float c = std::cos(a), s = std::sin(a);
    return v * c + dance::cross(n, v) * s + n * (dance::dot(n, v) * (1 - c));
}

void routeAround(std::vector<V3>& path, V3 center, float r, V3 side) {
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        const V3 a = path[i], ab = path[i + 1] - a;
        const float ll = dance::dot(ab, ab);
        if (ll < 1e-10f) continue;
        const float u = std::clamp(dance::dot(center - a, ab) / ll, 0.0f, 1.0f);
        if (u <= 0.0f || u >= 1.0f) continue;  // (an end inside is held there: a hand, the hips)
        const V3 c = a + ab * u;
        V3 out = c - center;
        out = out - ab * (dance::dot(out, ab) / ll);  // (square to the leg)
        if (dance::length(out) < 0.2f * r) out = side;
        if (dance::length(c - center) >= r) continue;
        path.insert(path.begin() + std::ptrdiff_t(i + 1), center + dance::normalize(out) * r);
        ++i;
    }
}

void ring(std::vector<dance::BodyPart>& out, V3 center, V3 u, V3 v, float radius, float tube, dance::Rgb c,
          std::uint8_t fabric, int n, bool outline) {
    for (int i = 0; i < n; ++i) {
        const float a0 = kTau * float(i) / float(n), a1 = kTau * float(i + 1) / float(n);
        const V3 p0 = center + u * (radius * std::cos(a0)) + v * (radius * std::sin(a0));
        const V3 p1 = center + u * (radius * std::cos(a1)) + v * (radius * std::sin(a1));
        out.push_back(capsule(p0, p1, tube, tube, c, fabric, outline));
    }
}

void HandTrack::add(double beat, const dance::Frame& l, const dance::Frame& r, float size) {
    last_[0] = l;
    last_[1] = r;
    size_ = size;
    if (!hist_.empty() && beat <= hist_.back().beat + 1e-6) {
        hist_.back().f[0] = l;
        hist_.back().f[1] = r;
        return;
    }
    hist_.push_back({beat, {l, r}});
    while (hist_.size() > 2 && hist_.front().beat < beat - 6.0) hist_.pop_front();
}

dance::Frame HandTrack::at(double beat, int side) const {
    if (hist_.empty()) return last_[side & 1];
    if (beat <= hist_.front().beat) return hist_.front().f[side & 1];
    if (beat >= hist_.back().beat) return hist_.back().f[side & 1];
    std::size_t i = hist_.size() - 1;
    while (i > 0 && hist_[i - 1].beat > beat) --i;
    const Rec& a = hist_[i - 1];
    const Rec& b = hist_[i];
    const float t = float((beat - a.beat) / std::max(1e-9, b.beat - a.beat));
    dance::Frame f = a.f[side & 1];
    f.o = dance::lerp(a.f[side & 1].o, b.f[side & 1].o, t);
    return f;
}

void Trail::add(double beat, V3 p, float keepBeats) {
    keep_ = keepBeats;
    if (!pts_.empty() && beat <= pts_.back().beat + 1e-6) {
        pts_.back().p = p;
        return;
    }
    pts_.push_back({beat, p});
    while (!pts_.empty() && pts_.front().beat < beat - keepBeats) pts_.pop_front();
    if (pts_.size() > 96) pts_.pop_front();
}

void Trail::draw(std::vector<stagefx::Streak>& out, dance::Rgb color, float width, float bright) const {
    if (pts_.size() < 2) return;
    const double head = pts_.back().beat;
    for (std::size_t i = pts_.size() - 1; i > 0; --i) {
        const float a0 = 1.0f - float((head - pts_[i].beat) / keep_), a1 = 1.0f - float((head - pts_[i - 1].beat) / keep_);
        if (a1 <= 0) break;
        stagefx::Streak s;
        s.kind = stagefx::Streak::Spark;
        s.a = pts_[i - 1].p;
        s.b = pts_[i].p;
        s.widthA = width * (0.25f + 0.75f * std::max(0.0f, a1));
        s.widthB = width * (0.25f + 0.75f * std::max(0.0f, a0));
        s.color = color;
        s.bright = bright * std::max(0.0f, a0) * std::max(0.0f, a0);
        out.push_back(s);
    }
}

// ---- the cast

DancerSpec castSpec(std::uint32_t seed, int role) {
    DancerSpec s = generateDancer(dance::Style::Ballet, seed);
    s.name = role == 0 ? "Aerialist" : role == 1 ? "Flyer" : "Catcher";
    s.tag.clear();
    s.random = false;
    dance::Look& L = s.look;
    // A unitard (the jumpsuit) in sequins or a metallic sheen, in show colors; hair up, no hat, glasses or props.
    struct Scheme {
        dance::Rgb top, accent;
        dance::Fabric fabric;
    };
    static const Scheme kSchemes[] = {
        {{0.10f, 0.16f, 0.62f}, {0.95f, 0.78f, 0.30f}, dance::Fabric::Sequins},  // deep blue and gold
        {{0.72f, 0.06f, 0.16f}, {0.95f, 0.80f, 0.40f}, dance::Fabric::Sequins},  // crimson and gold
        {{0.92f, 0.92f, 0.96f}, {0.75f, 0.80f, 0.92f}, dance::Fabric::Shiny},    // white and silver
        {{0.42f, 0.10f, 0.55f}, {0.30f, 0.85f, 0.80f}, dance::Fabric::Sequins},  // violet and teal
        {{0.05f, 0.45f, 0.42f}, {0.95f, 0.70f, 0.25f}, dance::Fabric::Shiny},    // teal and amber
    };
    const Scheme& sc = kSchemes[(seed + std::uint32_t(role) * 2u) % 5u];
    L.outfit = dance::Outfit::Jumpsuit;
    L.top = sc.top;
    L.bottom = sc.top;
    L.accent = sc.accent;
    L.topFabric = L.bottomFabric = sc.fabric;
    L.topPattern = L.bottomPattern = dance::Pattern::None;
    L.shoes = {0.93f, 0.86f, 0.80f};  // ballet slippers
    L.hat = dance::Hat::None;
    L.glasses = dance::Glasses::None;
    L.glowSticks = false;
    L.belly = 0;
    L.build = std::clamp(L.build, 0.85f, 1.0f);
    // Hair up (a bun, a top knot, a ponytail, slicked back, short): nothing loose to tangle in a hoop.
    static const dance::HairStyle kUp[] = {dance::HairStyle::Bun, dance::HairStyle::TopKnot, dance::HairStyle::Ponytail,
                                           dance::HairStyle::SlickBack, dance::HairStyle::Short};
    L.hairStyle = kUp[(seed >> 3) % 5u];
    if (L.hairStyle == dance::HairStyle::Ponytail && !s.feminine) L.hairStyle = dance::HairStyle::SlickBack;
    return s;
}

// ---- the show

Show::Show() = default;
Show::~Show() = default;

std::string Show::start(Trick trick, const std::vector<Who>& who, const Ctx& c) {
    const int need = trickPerformers(trick);
    if (int(who.size()) < need)
        return std::string("circus ") + trickName(trick) + ": needs " + std::to_string(need) + " dancer" +
               (need == 1 ? "" : "s") + " free on the floor";
    // One aerial act of a kind at a time (they hang from the same place).
    if (need == 0)
        for (const auto& a : acts_)
            if (a->trick == trick && !a->done) return std::string("circus ") + trickName(trick) + ": already on";
    std::vector<Who> w(who.begin(), who.begin() + need);
    std::unique_ptr<Act> act;
    const int id = nextId_++;
    switch (trick) {
        case Trick::Poi:
        case Trick::Fire: act = makePoi(trick, id, w, c); break;
        case Trick::Tumble: act = makeTumble(id, w, c); break;
        case Trick::Unicycle: act = makeUnicycle(id, w, c); break;
        case Trick::Hoop: act = makeHoop(id, c, 0x40a1u + std::uint32_t(id) * 977u); break;
        case Trick::Wheel: act = makeWheel(id, w, c); break;
        case Trick::Silks: act = makeSilks(id, c, 0x51c5u + std::uint32_t(id) * 389u); break;
        case Trick::Teeter: act = makeTeeter(id, w, c); break;
        default: break;
    }
    if (!act) return std::string("circus ") + trickName(trick) + ": can't start";
    act->begin = c.m.beat;
    act->sizeRoles();
    acts_.push_back(std::move(act));
    return {};
}

void Show::stopAll(double beat) {
    for (auto& a : acts_) a->stop(beat);
}

void Show::clear() { acts_.clear(); }

void Show::step(const Ctx& c0, const std::vector<Who>& floor) {
    // Seconds a beat, from the clock (eased: a tempo change bends a throw in the air only a little).
    if (lastT_ >= 0 && c0.t > lastT_ + 1e-6 && c0.m.beat > lastBeat_ + 1e-6) {
        const double now = std::clamp((c0.t - lastT_) / (c0.m.beat - lastBeat_), 60.0 / 200.0, 60.0 / 60.0);
        spb_ += (now - spb_) * (timed_ ? std::min(1.0, (c0.t - lastT_) * 0.5) : 1.0);
        timed_ = true;
    }
    lastT_ = c0.t;
    Ctx c = c0;
    c.spb = spb_;
    lastBeat_ = c.m.beat;
    for (auto& a : acts_) {
        std::vector<const Who*> who(a->floor.size(), nullptr);
        for (std::size_t i = 0; i < a->floor.size(); ++i)
            for (const Who& w : floor)
                if (w.seed == a->floor[i]) who[i] = &w;
        std::fill(a->cueOn.begin(), a->cueOn.end(), false);
        a->step(c, who);
    }
    std::erase_if(acts_, [](const auto& a) { return a->done; });
}

const Cue* Show::cueFor(std::uint32_t seed) const {
    for (const auto& a : acts_)
        for (std::size_t i = 0; i < a->floor.size(); ++i)
            if (a->floor[i] == seed && a->cueOn[i]) return &a->cues[i];
    return nullptr;
}

std::vector<Show::CastMember> Show::cast() const {
    std::vector<CastMember> out;
    for (const auto& a : acts_)
        for (const auto& m : a->cast) out.push_back(m);
    return out;
}

const Cue* Show::castCue(std::uint32_t seed) const {
    for (const auto& a : acts_)
        for (std::size_t i = 0; i < a->cast.size(); ++i)
            if (a->cast[i].seed == seed) {
                const std::size_t r = a->floor.size() + i;
                return a->cueOn[r] ? &a->cues[r] : nullptr;
            }
    return nullptr;
}

void Show::castRun(std::uint32_t seed, const DancerRun* run) {
    for (auto& a : acts_)
        for (std::size_t i = 0; i < a->cast.size(); ++i)
            if (a->cast[i].seed == seed) a->runs[a->floor.size() + i] = run;
}

void Show::built(std::uint32_t seed, const dance::BodyOut& body, const DancerRun& run) {
    for (auto& a : acts_) {
        for (std::size_t i = 0; i < a->floor.size(); ++i)
            if (a->floor[i] == seed) {
                a->runs[i] = &run;
                if (!body.parts.empty()) a->hands[i].add(lastBeat_, body.palmsWorld[0], body.palmsWorld[1], body.size);
                if (!body.parts.empty()) a->feet[i] = {body.feet[0], body.feet[1]};
            }
        for (std::size_t i = 0; i < a->cast.size(); ++i)
            if (a->cast[i].seed == seed) {
                const std::size_t r = a->floor.size() + i;
                a->runs[r] = &run;
                if (!body.parts.empty()) a->hands[r].add(lastBeat_, body.palmsWorld[0], body.palmsWorld[1], body.size);
                if (!body.parts.empty()) a->feet[r] = {body.feet[0], body.feet[1]};
            }
    }
}

void Show::settle(double beat) {
    for (auto& a : acts_) a->settle(beat);
}

void Show::props(std::vector<dance::BodyPart>& out) const {
    for (const auto& a : acts_) a->props(out);
}

void Show::fx(std::vector<stagefx::Streak>& streaks, std::vector<stagefx::SparkLight>& lights) const {
    for (const auto& a : acts_) a->fx(streaks, lights);
}

void Show::shadows(std::vector<std::array<float, 4>>& out) const {
    for (const auto& a : acts_) a->shadows(out);
}

void Show::keepOuts(std::vector<KeepOut>& out) const {
    for (const auto& a : acts_) a->keepOuts(out);
}

bool Show::any() const { return !acts_.empty(); }

std::vector<Trick> Show::running() const {
    std::vector<Trick> out;
    for (const auto& a : acts_) out.push_back(a->trick);
    return out;
}

void Show::probe(std::vector<Probe>& out) const {
    for (const auto& a : acts_) {
        const std::size_t from = out.size();
        a->probe(out);
        for (std::size_t i = from; i < out.size(); ++i) out[i].id += a->id * 1000;
    }
}

std::string Show::status() const {
    std::string s;
    for (const auto& a : acts_) {
        if (!s.empty()) s += ", ";
        s += a->name.empty() ? trickName(a->trick) : a->name;
    }
    return s;
}

// ---- poses

dance::DancePose tuckPose(const dance::Skeleton& sk, float tight) {
    // Knees pulled to the chest, the hands on the knees (character space, before any stunt turn).
    dance::DancePose p = dance::restPose(sk);
    const float t = clamp01(tight);
    const float legs = sk.thigh + sk.shin;
    for (int side = 0; side < 2; ++side) {
        const float sx = side == 0 ? 1.0f : -1.0f;
        // The feet up under the seat, the knees up by the chest.
        V3& f = side == 0 ? p.footL : p.footR;
        f = dance::lerp(V3{sx * sk.footHalf, 0, 0}, V3{sx * 0.07f, sk.hipY - 0.12f * legs, -0.02f}, t);
        (side == 0 ? p.kneeL : p.kneeR) = dance::lerp(V3{}, V3{sx * 0.2f, 0.3f, 1.0f}, t);
        (side == 0 ? p.footPitchL : p.footPitchR) = -0.6f * t;
        V3& h = side == 0 ? p.handL : p.handR;
        // (Hands on the knees: the cartoon's short arms reach no further; IK-checked in the tests.)
        h = dance::lerp(h, V3{sx * 0.12f, -0.12f, 0.15f}, t);
    }
    p.hip.y = -0.0f;
    p.hipPitch = 0.25f * t;
    p.chestPitch = 0.35f * t;
    p.headPitch = 0.2f * t;
    p.fist = 0.7f * t;
    p.mouth = 0.3f;
    p.brow = 0.5f;
    return p;
}

dance::DancePose starPose(const dance::Skeleton& sk, float open) {
    // A cartwheel's X: arms up and out in a wide V, legs straddled wide.
    dance::DancePose p = dance::restPose(sk);
    const float o = clamp01(open), reach = sk.upperArm + sk.forearm;
    for (int side = 0; side < 2; ++side) {
        const float sx = side == 0 ? 1.0f : -1.0f;
        V3& h = side == 0 ? p.handL : p.handR;
        h = dance::lerp(h, V3{sx * (sk.shoulderHalf + 0.55f * reach), sk.shoulderY + 0.8f * reach, 0.02f}, o);
        V3& f = side == 0 ? p.footL : p.footR;
        // (Straddled: the ankle out to the side and up, the leg straight.)
        const float legs = 0.97f * (sk.thigh + sk.shin), a = 0.55f * o;
        f = {sx * (sk.hipHalf + legs * std::sin(a)), sk.hipY - sk.ankleY - legs * std::cos(a), 0};
        (side == 0 ? p.footPitchL : p.footPitchR) = -0.3f * o;
    }
    p.fist = 0;
    p.mouth = 0.35f;
    p.brow = 0.4f;
    return p;
}

dance::DancePose archPose(const dance::Skeleton& sk, float reach) {
    // A handspring: the arms straight overhead (by the ears), the body arched back, the legs together.
    dance::DancePose p = dance::restPose(sk);
    const float r = clamp01(reach), arm = sk.upperArm + sk.forearm;
    for (int side = 0; side < 2; ++side) {
        const float sx = side == 0 ? 1.0f : -1.0f;
        V3& h = side == 0 ? p.handL : p.handR;
        h = dance::lerp(h, V3{sx * (sk.shoulderHalf + 0.12f * arm), sk.shoulderY + 0.95f * arm, -0.1f * arm}, r);
        V3& f = side == 0 ? p.footL : p.footR;
        f = {sx * 0.05f, 0, -0.06f * r};
        (side == 0 ? p.footPitchL : p.footPitchR) = -0.5f * r;
    }
    p.hipPitch = -0.12f * r;
    p.chestPitch = -0.25f * r;
    p.headPitch = -0.3f * r;
    p.fist = 0;
    p.mouth = 0.3f;
    return p;
}

dance::DancePose tadaPose(const dance::Skeleton& sk, double beat) {
    // The finish: arms up in a wide V, chest out, a smile; a little bounce on the beat.
    dance::DancePose p = dance::restPose(sk);
    const float reach = sk.upperArm + sk.forearm;
    const double ph = beat - std::floor(beat);
    const float hit = float(std::exp(-ph * 5.0));
    for (int side = 0; side < 2; ++side) {
        const float sx = side == 0 ? 1.0f : -1.0f;
        V3& h = side == 0 ? p.handL : p.handR;
        h = {sx * (sk.shoulderHalf + 0.6f * reach), sk.shoulderY + (0.72f + 0.04f * hit) * reach, 0.08f * reach};
        V3& f = side == 0 ? p.footL : p.footR;
        f = {sx * sk.footHalf * 1.2f, 0, side == 0 ? 0.03f : -0.02f};
        (side == 0 ? p.footYawL : p.footYawR) = sx * 0.35f;
    }
    p.chestPitch = -0.12f;
    p.headPitch = -0.15f;
    p.hip.y = -0.01f * hit;
    p.fist = 0;
    p.mouth = 0.65f;
    p.brow = 0.7f;
    return p;
}

dance::DancePose tablePose(const dance::Skeleton& sk) {
    // On all fours, designed as if seated in the air (the stunt turns it forward a quarter): the thighs straight out
    // in front, the shins straight down, the arms straight forward. The chest arched up, the head up.
    dance::DancePose p = dance::restPose(sk);
    const float legs = sk.thigh, arm = sk.upperArm + sk.forearm;
    for (int side = 0; side < 2; ++side) {
        const float sx = side == 0 ? 1.0f : -1.0f;
        V3& f = side == 0 ? p.footL : p.footR;
        f = {sx * (sk.hipHalf + 0.01f), sk.hipY - sk.ankleY - 0.97f * sk.shin, 0.98f * legs};
        (side == 0 ? p.kneeL : p.kneeR) = {sx * 0.05f, 1.0f, 0.2f};
        (side == 0 ? p.footPitchL : p.footPitchR) = 1.2f;  // the toes along the floor (pointing back)
        V3& h = side == 0 ? p.handL : p.handR;
        h = {sx * sk.shoulderHalf * 0.95f, sk.shoulderY - 0.02f, 0.96f * arm};
    }
    p.chestPitch = -0.05f;
    p.headPitch = -0.35f;
    p.fist = 0;
    p.mouth = 0.2f;
    return p;
}

}  // namespace reforce::engine::circus
