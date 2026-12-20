// Visualizer: circus tricks on the dance floor (engine/Circus.hpp; docs/dancers-design.md "Circus tricks"). Peter
// 2026-12-18: "prototype ideas around various tricks dancers could do. I'm thinking juggling, acrobatics, trapeze,
// classic circus stuff. Also cirque du soleil inspired stuff." A prototype: nothing happens unless asked for with
// beatset circus TRICK[=WHO,WHO...].
#include "app/Visualizer.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

#include "engine/Log.hpp"

namespace reforce::app {

namespace circus = engine::circus;

circus::Ctx Visualizer::circusCtx(double t, double dt, const engine::dance::MusicState& m) const {
    circus::Ctx c;
    c.t = t;
    c.dt = dt;
    c.m = m;
    c.cam = &stageLayout_;
    const engine::StageCamera cam = stageLayout_;
    // (Mingle's floor: .92 of the visible half width at each depth.)
    c.left = [cam](float z) { return -0.92f * float(cam.halfWidth) * engine::floorWiden(cam, z); };
    c.right = [cam](float z) { return 0.92f * float(cam.halfWidth) * engine::floorWiden(cam, z); };
    return c;
}

std::string Visualizer::startCircus(const std::string& value, double t) {
    const auto eq = value.find('=');
    const std::string name = value.substr(0, eq);
    if (name == "off" || name == "stop") {
        circus_.stopAll(circusMusic_.beat);
        rlog("[reforce] Circus: winding down\n");
        return {};
    }
    if (name == "clear") {
        circus_.clear();
        circusCast_.clear();
        return {};
    }
    const auto trick = circus::parseTrick(name);
    if (!trick)
        return "circus: tumble, poi, fire, unicycle, wheel, teeter, hoop, silks or off, not \"" + name + "\"";
    // Who: named (an id, name or #N, comma separated) or the free dancers nearest the front middle.
    std::vector<circus::Who> who;
    auto whoOf = [&](const engine::DancerRun& d) {
        circus::Who w;
        w.seed = d.seed();
        w.name = d.name();
        w.x = d.x();
        w.z = d.z();
        w.facing = d.facing();
        w.size = d.size();
        w.sk = d.skeleton();
        return w;
    };
    auto free = [&](const engine::DancerRun& d) {
        if (d.leaving() || d.riding() || d.inBustMove(circusMusic_.beat) || d.poseNow().ground > 0.1f) return false;
        if (circus_.performing(d.seed())) return false;
        for (const DanceRide& r : rides_)
            if (r.kid == d.seed() || r.carrier == d.seed()) return false;
        if (auto w = vipWay_.find(d.seed()); w != vipWay_.end() && w->second.phase != VipPhase::Inside && w->second.phase != VipPhase::Main) return false;
        return true;
    };
    if (eq != std::string::npos) {
        std::stringstream ss(value.substr(eq + 1));
        std::string one;
        while (std::getline(ss, one, ',')) {
            int n = 0;
            const engine::DancerRun* found = nullptr;
            for (auto& d : liveDancers_) {
                if (d->leaving()) continue;
                ++n;
                if (std::to_string(d->seed()) == one || d->name() == one || "#" + std::to_string(n) == one) {
                    found = d.get();
                    break;
                }
            }
            if (!found) return "circus: no dancer \"" + one + "\" on stage";
            if (!free(*found)) return "circus: \"" + found->name() + "\" is busy";
            who.push_back(whoOf(*found));
        }
    }
    std::vector<const engine::DancerRun*> pool;
    for (auto& d : liveDancers_)
        if (free(*d) && std::none_of(who.begin(), who.end(), [&](const circus::Who& w) { return w.seed == d->seed(); }))
            pool.push_back(d.get());
    std::sort(pool.begin(), pool.end(), [](const engine::DancerRun* a, const engine::DancerRun* b) {
        return std::hypot(a->x(), a->z() - 0.1f) < std::hypot(b->x(), b->z() - 0.1f);
    });
    const int need = circus::trickPerformers(*trick);
    for (const auto* d : pool) {
        if (int(who.size()) >= need) break;
        who.push_back(whoOf(*d));
    }
    if (liveDancers_.empty()) return "circus: nobody on the dance floor";
    const std::string err = circus_.start(*trick, who, circusCtx(t, 0, circusMusic_));
    if (!err.empty()) return err;
    rlog("[reforce] Circus: %s\n", circus_.status().c_str());
    return {};
}

void Visualizer::stepCircus(double t, double dt, const engine::dance::MusicState& m) {
    circusMusic_ = m;
    if (!circus_.any()) return;
    std::vector<circus::Who> floor;
    for (auto& d : liveDancers_) {
        if (d->leaving()) continue;
        circus::Who w;
        w.seed = d->seed();
        w.name = d->name();
        w.x = d->x();
        w.z = d->z();
        w.facing = d->facing();
        w.size = d->size();
        w.sk = d->skeleton();
        floor.push_back(w);
    }
    circus_.step(circusCtx(t, dt, m), floor);
}

void Visualizer::stepCircusCast(double t, double dt, const engine::dance::MusicState& m) {
    const auto want = circus_.cast();
    for (auto it = circusCast_.begin(); it != circusCast_.end();) {
        if (std::none_of(want.begin(), want.end(), [&](const auto& c) { return c.seed == it->first; }))
            it = circusCast_.erase(it);
        else
            ++it;
    }
    for (const auto& c : want) {
        auto& run = circusCast_[c.seed];
        const circus::Cue* cue = circus_.castCue(c.seed);
        if (!run) {
            run = std::make_unique<engine::DancerRun>(circus::castSpec(c.seed, c.role), c.seed, t, m.beat, 0.0);
            if (cue && std::isfinite(cue->x)) run->setSlot(cue->x, cue->z);
        }
        circus_.castRun(c.seed, run.get());
        run->setHuman(0);
        run->setHairMotion(float(danceHair_));
        run->setLongHair(danceLongHair_);
        engine::DanceDirection dir;
        dir.floorRoom = -1.0f;
        if (cue) {
            if (std::isfinite(cue->x)) run->setSlot(cue->x, cue->z);
            dir.pose = cue->pose;
            dir.facing = cue->facing;
            dir.role = cue->role;
            run->setStunt(cue->stunt);
            if (cue->leave && !run->leaving()) run->leave(t, m.beat, 2.0);
        }
        run->step(t, dt, m, 1.0f, dir);
    }
}

void Visualizer::circusKeepOut(std::vector<engine::StageSpot>& spots, const std::vector<int>& act) const {
    std::vector<circus::KeepOut> ko;
    circus_.keepOuts(ko);
    if (ko.empty()) return;
    for (std::size_t a = 0; a < act.size() && a < spots.size(); ++a) {
        const engine::DancerRun& d = *liveDancers_[std::size_t(act[a])];
        if (circus_.performing(d.seed())) continue;
        engine::StageSpot& sp = spots[a];
        for (const auto& k : ko) {
            // The nearest point of the room's segment, then straight out from it (a lane: out sideways or back).
            float cx = k.x, cz = k.z;
            if (std::isfinite(k.x2)) {
                const float ex = k.x2 - k.x, ez = k.z2 - k.z, ll = ex * ex + ez * ez;
                const float u = ll > 1e-6f ? std::clamp(((sp.x - k.x) * ex + (sp.z - k.z) * ez) / ll, 0.0f, 1.0f) : 0.0f;
                cx = k.x + ex * u;
                cz = k.z + ez * u;
            }
            const float dx = sp.x - cx, dz = sp.z - cz, dist = std::hypot(dx, dz);
            if (dist >= k.r) continue;
            float ux = dx / std::max(dist, 1e-3f), uz = dz / std::max(dist, 1e-3f);
            if (dist <= 1e-3f) {
                ux = std::isfinite(k.x2) ? 0.0f : (sp.x < 0 ? -1.0f : 1.0f);
                uz = std::isfinite(k.x2) ? -1.0f : 0.0f;
            }
            // (Pushed past the floor's back: the other side instead.)
            float nz = cz + uz * k.r;
            if (nz < stageLayout_.floorBack || nz > engine::kFloorZMax) {
                uz = -uz;
                nz = std::clamp(cz + uz * k.r, stageLayout_.floorBack, engine::kFloorZMax);
            }
            sp.x = cx + ux * k.r;
            sp.z = nz;
        }
    }
}

void Visualizer::circusBuilt(std::size_t firstCast) {
    if (!circus_.any() && circusCast_.empty()) return;
    for (std::size_t k = 0; k < liveDancers_.size() && k < stage_.bodies.size(); ++k)
        if (circus_.performing(liveDancers_[k]->seed())) circus_.built(liveDancers_[k]->seed(), stage_.bodies[k], *liveDancers_[k]);
    std::size_t k = firstCast;
    for (auto& [seed, run] : circusCast_) {
        if (k >= stage_.bodies.size()) break;
        circus_.built(seed, stage_.bodies[k++], *run);
    }
    circus_.settle(circusMusic_.beat);
}

void Visualizer::circusProps() {
    if (!circus_.any()) return;
    circus_.props(stage_.props);
    circus_.shadows(stage_.extraShadows);
}

void Visualizer::circusFx() {
    if (!circus_.any()) return;
    circus_.fx(stage_.fx.streaks, stage_.fx.lights);
}

}  // namespace reforce::app
