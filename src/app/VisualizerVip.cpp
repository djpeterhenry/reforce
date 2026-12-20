// Visualizer: the VIP section (engine/Vip.hpp; docs/dancers-design.md "VIP section"). Peter 2026-12-03: "A guest
// dancer can choose to enter (or exit) VIP. It should be a little section on the lower left side. There should be a
// bouncer character who mans the ropes and lets people in and out. The area and bouncer should appear when VIP is
// needed and go away when the last person leaves VIP."
#include "app/Visualizer.hpp"

#include <algorithm>
#include <cmath>

#include "engine/Log.hpp"

namespace reforce::app {

namespace {
using Phase = Visualizer::VipPhase;
bool onTheWay(Phase p) { return p == Phase::ToGate || p == Phase::Entering || p == Phase::ToGateOut || p == Phase::Leaving; }
float yawTo(float fx, float fz, float tx, float tz) { return std::atan2(tx - fx, tz - fz); }
}  // namespace

bool Visualizer::vipWanted(const engine::DancerRun& d) const {
    if (auto h = vipByHand_.find(d.seed()); h != vipByHand_.end()) return h->second;
    if (d.spec().guestId.empty()) return false;
    auto s = guestSocial_.find(d.spec().guestId);
    return s != guestSocial_.end() && s->second.vip;
}

// Each dancer's way in and out, then the gate. The VIP holds kCapacity: past that it is full, the bouncer keeps the
// rope closed, at most kLine wait at it and the rest who asked dance on the main floor (Waitlist) until there is room
// in the line. It grows from kWidth as people are let in (widthFor; eased, the ropes and the carpet with it). With a
// line, people go through about a second apart (not one at a time), never two ways at once.
void Visualizer::stepVipWays(double t, double dt) {
    namespace vip = engine::vip;
    auto here = [&](std::uint32_t seed) {
        return std::any_of(liveDancers_.begin(), liveDancers_.end(), [&](const auto& d) { return d->seed() == seed; });
    };
    std::erase_if(vipWay_, [&](const auto& kv) { return !here(kv.first); });
    std::erase_if(vipByHand_, [&](const auto& kv) { return !here(kv.first); });
    auto count = [&](std::initializer_list<Phase> ps) {
        return int(std::count_if(vipWay_.begin(), vipWay_.end(), [&](const auto& kv) {
            return std::find(ps.begin(), ps.end(), kv.second.phase) != ps.end();
        }));
    };
    // How many are in (or on their way in once let through), and so how big it is.
    {
        const int in = count({Phase::Entering, Phase::Inside, Phase::ToGateOut});
        const int room = std::max(0, vip::kCapacity - in);
        const float want = vip::widthFor(in + std::min(room, count({Phase::ToGate})));
        const float step = float(0.45 * dt);
        vipWidth_ = vipWidth_ < want ? std::min(want, vipWidth_ + step) : std::max(want, vipWidth_ - step);
        if (!vipRopes_.active()) vipWidth_ = want;  // (comes up at its size)
    }
    vipArea_ = vip::area(stageLayout_, vipWidth_);
    const vip::GateSpots g = vip::gateSpots(vipArea_);
    for (const auto& dp : liveDancers_) {
        const engine::DancerRun& d = *dp;
        VipWay& w = vipWay_[d.seed()];
        auto go = [&](Phase p, bool ask = false) {
            w.phase = p;
            w.since = t;
            if (ask) w.asked = t;
        };
        auto near = [&](float x, float z, float r) { return std::hypot(d.x() - x, d.z() - z) < r; };
        if (d.leaving()) {
            // Waving goodbye: where they are (on the main floor if they had not gone in yet, still inside if they had).
            if (w.phase == Phase::ToGate || w.phase == Phase::Waitlist) go(Phase::Main);
            else if (w.phase == Phase::ToGateOut) go(Phase::Inside);
            continue;
        }
        const bool want = vipWanted(d);
        switch (w.phase) {
            case Phase::Main:
                if (!want) break;
                if (!d.placed() && count({Phase::Entering, Phase::Inside, Phase::ToGateOut}) < vip::kCapacity) {
                    go(Phase::Inside);  // (just arriving, and there's room: they pop in inside)
                    rlog("[reforce] Dancer \"%s\" arrives in the VIP\n", d.name().c_str());
                } else if (d.placed() && count({Phase::ToGate}) < vip::kLine && count({Phase::Waitlist}) == 0) {
                    go(Phase::ToGate, true);
                    rlog("[reforce] Dancer \"%s\" heads to the VIP\n", d.name().c_str());
                } else {
                    go(Phase::Waitlist, true);
                    rlog("[reforce] Dancer \"%s\" waits for the VIP (the line is full)\n", d.name().c_str());
                }
                break;
            case Phase::Waitlist:
            case Phase::ToGate:
                if (!want) go(Phase::Main);
                break;
            case Phase::Entering:
                // In once past the ropes (others inside may stand on the spot itself).
                if (near(g.inX, g.inZ, 0.15f) || vipArea_.inside(d.x(), d.z(), 0.12f) || t - w.since > 6.0)
                    go(Phase::Inside);
                break;
            case Phase::Inside:
                if (!want) {
                    go(Phase::ToGateOut, true);
                    rlog("[reforce] Dancer \"%s\" leaves the VIP\n", d.name().c_str());
                }
                break;
            case Phase::ToGateOut:
                if (want) go(Phase::Inside);
                break;
            case Phase::Leaving:
                // Out once clear of the ropes (the main floor may be crowding the spot itself).
                if (near(g.exitX, g.exitZ, 0.2f) || d.x() > vipArea_.x1 + vip::kPadOut + 0.05f || t - w.since > 6.0)
                    go(Phase::Main);
                break;
        }
    }
    // Room in the line: the longest waiting on the floor walks over (keeping their place: asked stays).
    while (count({Phase::ToGate}) < vip::kLine) {
        VipWay* next = nullptr;
        for (auto& [seed, w] : vipWay_)
            if (w.phase == Phase::Waitlist && (!next || w.asked < next->asked)) next = &w;
        if (!next) break;
        next->phase = Phase::ToGate;
        next->since = t;
    }
    reportVipLine();
    // The gate: the first in either line, waiting at the rope, goes through once it is open (out before in: it makes
    // room; in only while there is room). A second follows the first about a second behind, the same way; never two
    // ways at once.
    if (!vipGate_.open() || !vipBouncer_ || vipBouncer_->leaving()) return;
    bool entering = false, leaving = false, recent = false;
    for (const auto& [seed, w] : vipWay_) {
        if (w.phase == Phase::Entering) entering = true;
        if (w.phase == Phase::Leaving) leaving = true;
        if ((w.phase == Phase::Entering || w.phase == Phase::Leaving) && t - w.since < 1.1) recent = true;
    }
    if (recent) return;
    const bool room = count({Phase::Entering, Phase::Inside, Phase::ToGateOut}) < vip::kCapacity;
    engine::DancerRun* next = nullptr;
    double first = 1e300;
    for (const auto& dp : liveDancers_) {
        if (dp->leaving()) continue;
        const VipWay& w = vipWay_[dp->seed()];
        const bool in = w.phase == Phase::ToGate;
        if (!in && w.phase != Phase::ToGateOut) continue;
        if (in ? (!room || leaving) : entering) continue;
        const float x = in ? g.outX : g.waitInX, z = in ? g.outZ : g.waitInZ;
        // (Out first: it makes room; then in the order they asked.)
        const double key = w.asked + (in ? 1e9 : 0.0);
        // (Near their spot at the rope; or, the crowd in the way, near enough after 10 s.)
        const float dist = std::hypot(dp->x() - x, dp->z() - z);
        if ((dist < 0.3f || (t - w.since > 10.0 && dist < 1.0f)) && key < first) {
            first = key;
            next = dp.get();
        }
    }
    if (next) {
        VipWay& w = vipWay_[next->seed()];
        w.phase = w.phase == Phase::ToGate ? Phase::Entering : Phase::Leaving;
        w.since = t;
        rlog("[reforce] VIP: the bouncer lets \"%s\" %s\n", next->name().c_str(), w.phase == Phase::Entering ? "in" : "out");
    }
}

// Where each stream guest who asked stands (the guest page: "The VIP is full right now: you're next in line"),
// sent with the polls when it changes.
void Visualizer::reportVipLine() {
    if (!guestFeed_) return;
    std::vector<std::pair<double, const engine::DancerRun*>> line, wait;
    std::vector<web::GuestVip> out;
    for (const auto& dp : liveDancers_) {
        if (dp->leaving() || dp->spec().guestId.empty()) continue;
        auto it = vipWay_.find(dp->seed());
        if (it == vipWay_.end()) continue;
        const Phase p = it->second.phase;
        if (p == Phase::Entering || p == Phase::Inside) out.push_back({dp->spec().guestId, web::GuestVip::State::In, 0});
    }
    for (const auto& dp : liveDancers_) {
        if (dp->leaving()) continue;
        auto it = vipWay_.find(dp->seed());
        if (it == vipWay_.end()) continue;
        if (it->second.phase == Phase::ToGate) line.push_back({it->second.asked, dp.get()});
        if (it->second.phase == Phase::Waitlist) wait.push_back({it->second.asked, dp.get()});
    }
    std::sort(line.begin(), line.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::sort(wait.begin(), wait.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const bool full = std::count_if(vipWay_.begin(), vipWay_.end(), [](const auto& kv) {
        return kv.second.phase == Phase::Entering || kv.second.phase == Phase::Inside || kv.second.phase == Phase::ToGateOut;
    }) >= engine::vip::kCapacity;
    for (std::size_t i = 0; i < line.size(); ++i)
        if (!line[i].second->spec().guestId.empty())
            out.push_back({line[i].second->spec().guestId, full ? web::GuestVip::State::Full : web::GuestVip::State::Line,
                           int(i) + 1});
    for (std::size_t i = 0; i < wait.size(); ++i)
        if (!wait[i].second->spec().guestId.empty())
            out.push_back({wait[i].second->spec().guestId, web::GuestVip::State::Full, int(line.size() + i) + 1});
    std::string param = web::vipParam(out);
    if (param != guestVipSent_) {
        guestFeed_->setVips(out);
        guestVipSent_ = std::move(param);
    }
}

bool Visualizer::vipWaySpot(const engine::DancerRun& d, engine::StageSpot& sp) const {
    auto it = vipWay_.find(d.seed());
    if (it == vipWay_.end() || !onTheWay(it->second.phase)) return false;
    const VipWay& w = it->second;
    const engine::vip::GateSpots g = engine::vip::gateSpots(vipArea_);
    // Their place in the queue: how many in the same queue asked before them.
    // (Someone down on the floor in a floor move can't walk until it ends: they drop behind the others.)
    auto down = [&](std::uint32_t seed) {
        for (const auto& r : liveDancers_)
            if (r->seed() == seed) return r->anchored() > 0.5f;
        return false;
    };
    const bool meDown = down(d.seed());
    int rank = 0;
    if (w.phase == Phase::ToGate || w.phase == Phase::ToGateOut)
        for (const auto& [seed, o] : vipWay_) {
            if (seed == d.seed() || o.phase != w.phase) continue;
            const bool oDown = down(seed);
            if (oDown != meDown) rank += oDown ? 0 : 1;
            else if (o.asked < w.asked || (o.asked == w.asked && seed < d.seed())) ++rank;
        }
    // On the way out, only the first walks to the rope; the rest dance on inside until it's their turn.
    if (w.phase == Phase::ToGateOut && rank > 0) return false;
    sp = {};
    sp.effort = 0.55f;  // (walking, waiting: taking it easy)
    const float gateX = vipArea_.x1, gateZ = vipArea_.gateMid();
    switch (w.phase) {
        case Phase::ToGate:
            sp.x = g.outX + 0.5f * float(rank);
            sp.z = g.outZ + 0.12f * float(rank);
            sp.role = rank == 0 && std::hypot(d.x() - sp.x, d.z() - sp.z) < 0.3f ? "waiting at the VIP rope"
                      : std::hypot(d.x() - sp.x, d.z() - sp.z) < 0.3f                ? "in line for the VIP"
                                                                                       : "heading to the VIP";
            if (std::hypot(d.x() - sp.x, d.z() - sp.z) < 0.4f) sp.facing = yawTo(sp.x, sp.z, gateX, gateZ);
            break;
        case Phase::Entering:
            sp.x = g.inX;
            sp.z = g.inZ;
            sp.role = "going into the VIP";
            sp.effort = 0.8f;
            break;
        case Phase::ToGateOut:
            sp.x = g.waitInX - 0.45f * float(rank);
            sp.z = g.waitInZ + 0.1f * float(rank);
            sp.role = "on the way out of the VIP";
            if (std::hypot(d.x() - sp.x, d.z() - sp.z) < 0.4f) sp.facing = yawTo(sp.x, sp.z, gateX + 1.0f, gateZ);
            break;
        case Phase::Leaving:
            sp.x = g.exitX;
            sp.z = g.exitZ;
            sp.role = "leaving the VIP";
            sp.effort = 0.8f;
            break;
        default: break;
    }
    return true;
}

void Visualizer::stepVipBouncer(double t, double dt, const engine::dance::MusicState& m) {
    // The area is wanted while anyone is in it or on their way in or out (waving goodbye inside counts).
    bool area = false, gate = false, passing = false, stop = false;
    const engine::vip::GateSpots g = engine::vip::gateSpots(vipArea_);
    const bool room = std::count_if(vipWay_.begin(), vipWay_.end(), [](const auto& kv) {
        return kv.second.phase == Phase::Entering || kv.second.phase == Phase::Inside || kv.second.phase == Phase::ToGateOut;
    }) < engine::vip::kCapacity;
    for (const auto& dp : liveDancers_) {
        auto it = vipWay_.find(dp->seed());
        if (it == vipWay_.end() || it->second.phase == Phase::Main || it->second.phase == Phase::Waitlist) continue;
        area = true;
        const Phase p = it->second.phase;
        if (p == Phase::Entering || p == Phase::Leaving) gate = passing = true;
        // Waiting at the rope, or nearly there: he opens it (not before: they see him do it). Full: he keeps it
        // closed and holds up a hand.
        const bool atRope = p == Phase::ToGate && std::hypot(dp->x() - g.outX, dp->z() - g.outZ) < 0.6f;
        if (!dp->leaving() && atRope) (room ? gate : stop) = true;
        if (!dp->leaving() && p == Phase::ToGateOut && std::hypot(dp->x() - g.waitInX, dp->z() - g.waitInZ) < 0.6f)
            gate = true;
        // ... and holds it open for anyone on their way to it.
        if (!dp->leaving() && vipGate_.open() && ((p == Phase::ToGate && room) || p == Phase::ToGateOut)) gate = true;
    }
    if (vipBouncer_ && vipBouncer_->expired(t)) {
        vipBouncer_.reset();
        vipHandSet_ = false;
    }
    if (area && !vipBouncer_) {
        engine::DancerSpec spec = engine::vip::bouncerSpec(vipBouncerSeed_);
        vipBouncerSk_ = engine::dance::makeSkeleton(spec.look);
        vipBouncer_ = std::make_unique<engine::DancerRun>(std::move(spec), vipBouncerSeed_, t, m.beat, 0.0);
        vipGate_.reset();
        vipWave_ = 0;
        rlog("[reforce] VIP: the bouncer is on the door\n");
    }
    const bool on = vipBouncer_ && !vipBouncer_->leaving();
    vipRopes_.step(dt, vipArea_, area || on, vipGate_.ropeEnd(), vipGate_.gate() != engine::vip::Gate::Guard, m.beat);
    stage_.vipX1 = vipArea_.x1;
    stage_.vipZ0 = vipArea_.z0;
    stage_.vipShown = vipRopes_.shown();
    if (!vipBouncer_) return;
    engine::DancerRun& b = *vipBouncer_;
    b.setHuman(float(danceHuman_));
    b.setHairMotion(float(danceHair_));
    b.setLongHair(danceLongHair_);
    if (b.leaving()) {
        b.step(t, dt, m, 1.0f);
        return;
    }
    const engine::dance::V3 hand = vipHandSet_ ? vipHand_ : engine::dance::V3{b.x() - 0.2f, 0.5f, b.z()};
    vipGate_.step(dt, vipArea_, gate, hand, b.x(), b.z());
    b.setSlot(vipGate_.spotX(), vipGate_.spotZ());
    vipWave_ = passing ? std::min(1.0f, vipWave_ + float(dt / 0.4)) : std::max(0.0f, vipWave_ - float(dt / 0.5));
    // (The hand up only while he stands guard, rope hooked.)
    const bool up = stop && vipGate_.gate() == engine::vip::Gate::Guard;
    vipStop_ = up ? std::min(1.0f, vipStop_ + float(dt / 0.35)) : std::max(0.0f, vipStop_ - float(dt / 0.5));
    engine::DanceDirection dir;
    dir.facing = vipGate_.facing();
    dir.role = engine::vip::gateName(vipGate_.gate());
    const engine::dance::Skeleton sk = vipBouncerSk_;
    const float hold = vipGate_.hold(), wave = vipWave_, palm = vipStop_;
    dir.pose = [sk, hold, wave, palm](double beat) { return engine::vip::bouncerPose(beat, sk, hold, wave, palm); };
    if (palm > 0.5f) dir.role = "the VIP is full";
    b.step(t, dt, m, 1.0f, dir);
    // Nobody left in the VIP and the rope hooked: he waves goodbye and goes (the ropes and sign with him).
    // (Nobody left on stage at all, after Clear: at once, the rope with him.)
    const bool empty = std::none_of(liveDancers_.begin(), liveDancers_.end(), [](const auto& d) { return !d->leaving(); });
    if (!area && (vipGate_.gate() == engine::vip::Gate::Guard || empty)) {
        rlog("[reforce] VIP: empty, the bouncer goes\n");
        b.leave(t, m.beat, 2.0);
    }
}

// The ropes push back softly (before the step, with avoidEachOther; Peter 2026-12-03: "it would be more natural for
// people to not just stay stuck up against the ropes, either inside or outside the VIP area"): a body within kPlanIn
// of a rope (inside) or kPadOut + .1 (outside) is steered off it as from a neighbor (engine::kBodyGain per unit
// closer), so a crowd pressing outwards gives way among itself instead of pinning whoever stands at the rope (confine,
// after the step, is the wall).
void Visualizer::steerOffRopes() {
    if (!vipRopes_.active()) return;
    const engine::vip::Area& a = vipArea_;
    for (auto& dp : liveDancers_) {
        if (dp->leaving() || !dp->placed()) continue;
        auto it = vipWay_.find(dp->seed());
        const Phase p = it == vipWay_.end() ? Phase::Main : it->second.phase;
        const float bx = dp->bodyX(), bz = dp->bodyZ();
        float ax = 0, az = 0;
        if (p == Phase::Inside || p == Phase::ToGateOut) {
            const float m = engine::vip::kPlanIn;
            if (a.x1 - bx < m) ax -= engine::kBodyGain * (m - std::max(0.0f, a.x1 - bx));
            if (bz - a.z0 < m) az += engine::kBodyGain * (m - std::max(0.0f, bz - a.z0));
        } else if (p == Phase::Main || p == Phase::Waitlist) {
            const float m = engine::vip::kPadOut + 0.1f;
            // Right of the side rope (along it) or behind the back rope (along it).
            if (bz > a.z0 - m && bx > a.x1 - 0.05f && bx - a.x1 < m) ax += engine::kBodyGain * (m - (bx - a.x1));
            if (bx < a.x1 + 0.05f && bz < a.z0 + 0.05f && a.z0 - bz < m) az -= engine::kBodyGain * (m - (a.z0 - bz));
        } else {
            continue;  // (on the way through the gate)
        }
        if (ax != 0 || az != 0) dp->steer(std::clamp(ax, -12.0f, 12.0f), std::clamp(az, -12.0f, 12.0f));
    }
}

// The backstop (after keepApart): everyone on their side of the ropes, the main floor out and the VIPs in. The ropes
// are a wall: their spot kPadIn / kPadOut from them and their body (where a move has carried it) kBodyPadIn /
// kBodyPadOut, put back at once (Peter 2026-12-03: someone in the VIP pushed against and through the ropes by another
// one going down to the floor: keepApart's push outran an eased one). Only someone well over (standing where the area
// comes up) walks out, at most 1.5 units/s. Those on their way through the gate go where they are going.
void Visualizer::confineVip(double dt) {
    if (!vipRopes_.active()) return;
    const float most = float(1.5 * dt);
    auto keep = [&](engine::DancerRun& d, bool inside) {
        float x = d.x(), z = d.z();
        float dx = 0, dz = 0;
        if (engine::vip::confine(vipArea_, x, z, inside)) dx = x - d.x(), dz = z - d.z();
        // The body, after the spot's correction.
        float bx = d.bodyX() + dx, bz = d.bodyZ() + dz;
        const float bx0 = bx, bz0 = bz;
        if (engine::vip::confine(vipArea_, bx, bz, inside, engine::vip::kBodyPadIn, engine::vip::kBodyPadOut))
            dx += bx - bx0, dz += bz - bz0;
        const float len = std::hypot(dx, dz);
        if (len <= 0) return;
        if (len > 0.15f && len > most) dx *= most / len, dz *= most / len;  // (well over: walks out)
        d.nudge(dx, dz);
    };
    for (auto& dp : liveDancers_) {
        if (dp->leaving() || !dp->placed()) continue;
        auto it = vipWay_.find(dp->seed());
        const Phase p = it == vipWay_.end() ? Phase::Main : it->second.phase;
        if (p == Phase::Main || p == Phase::Waitlist) keep(*dp, false);
        else if (p == Phase::Inside || p == Phase::ToGateOut) keep(*dp, true);
    }
    if (vipBouncer_ && !vipBouncer_->leaving() && vipBouncer_->placed()) keep(*vipBouncer_, false);
    // Making way: those in the line, going through the gate, and the bouncer keep their places; anyone else in their
    // way is eased aside (at most 2 units/s), so a crowded floor never blocks the gate.
    std::vector<engine::DancerRun*> way, rest;
    for (auto& dp : liveDancers_) {
        if (dp->leaving() || !dp->placed()) continue;
        auto it = vipWay_.find(dp->seed());
        (it != vipWay_.end() && onTheWay(it->second.phase) ? way : rest).push_back(dp.get());
    }
    if (vipBouncer_ && !vipBouncer_->leaving() && vipBouncer_->placed()) way.push_back(vipBouncer_.get());
    const float give = float(2.0 * dt), clear = engine::kMinApart + 0.04f;
    for (engine::DancerRun* o : rest)
        for (const engine::DancerRun* w : way) {
            const float dx = o->x() - w->x(), dz = o->z() - w->z(), d = std::hypot(dx, dz);
            if (d >= clear) continue;
            const float push = std::min(give, clear - d);
            if (d > 1e-4f) o->nudge(dx / d * push, dz / d * push);
            else o->nudge(push, 0.0f);
        }
}

std::string Visualizer::dancerVipState(const engine::DancerRun& d) const {
    auto it = vipWay_.find(d.seed());
    if (it == vipWay_.end()) return "";
    switch (it->second.phase) {
        case Phase::Inside: return "in";
        case Phase::ToGate:
        case Phase::Entering: return "going in";
        case Phase::ToGateOut:
        case Phase::Leaving: return "going out";
        case Phase::Waitlist: return "waiting";
        default: return "";
    }
}

std::string Visualizer::setDancerVip(const std::string& value) {
    const auto eq = value.rfind('=');
    std::string who = value, how;
    if (eq != std::string::npos) {
        who = value.substr(0, eq);
        how = value.substr(eq + 1);
        for (char& c : how) c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    engine::DancerRun* run = nullptr;
    int n = 0;
    for (auto& d : liveDancers_) {
        if (d->leaving()) continue;
        ++n;
        if (std::to_string(d->seed()) == who || d->spec().guestId == who || d->name() == who ||
            "#" + std::to_string(n) == who) {
            run = d.get();
            break;
        }
    }
    if (!run) return "dancevip: no dancer \"" + who + "\" on stage";
    // A family goes in and out together (Peter 2026-12-17: "Family members can enter and leave the VIP together"):
    // everyone of theirs on stage gets the same.
    const std::string& family = run->spec().family;
    const bool in = how.empty() ? !vipWanted(*run) : (how == "on" || how == "1");
    for (auto& d : liveDancers_) {
        if (d->leaving() || (d.get() != run && (family.empty() || d->spec().family != family))) continue;
        if (how == "auto") vipByHand_.erase(d->seed());
        else vipByHand_[d->seed()] = in;
    }
    rlog("[reforce] Dancer \"%s\"%s: VIP %s\n", run->name().c_str(), family.empty() ? "" : " and family",
         how == "auto" ? "as they chose" : vipWanted(*run) ? "in" : "out");
    return "";
}

}  // namespace reforce::app
