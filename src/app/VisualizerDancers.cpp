// Visualizer: dancers (PLAN 5P), stream guests and name tags.
#include "app/Visualizer.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <thread>

#include <pthread.h>

#include "audio/Analyzer.hpp"
#include "engine/DanceClips.hpp"
#include "engine/MediaOptions.hpp"
#include "engine/Log.hpp"
#include "engine/Perf.hpp"
#include "lights/LightsOutput.hpp"
#include "render/ImageFiles.hpp"
#include "render/LightsCapture.hpp"
#include "scene/SceneConfig.hpp"
#include "scene/SceneFile.hpp"

#include "app/VisualizerInternal.hpp"

namespace reforce::app {
using engine::Layer;
using namespace visdetail;

// ---------------------------------------------------------------- dancers (PLAN 5P)

bool Visualizer::startDancer(std::shared_ptr<const scene::CompiledConfig> cfg, const std::string& label, double t,
                             const FadeSpec& fade) {
    if (!cfg) return false;
    engine::DancerSpec spec = engine::dancerSpec(*cfg, label);
    for (const auto& w : spec.warnings) rlog("[reforce] Dancer \"%s\": %s\n", label.c_str(), w.c_str());
    // hold 0: never leaves by itself (Duration ∞ wins over the character's PDur).
    const double hold = fade.forever ? 0.0 : std::isnan(spec.duration) ? fade.defaultHold : spec.duration;
    return startDancerSpec(std::move(spec), t, hold);
}

bool Visualizer::dancerFileAllowed(const std::filesystem::path& path) {
    if (danceRandom_ == "all") return true;
    const std::string key = path.string();
    auto it = dancerFileStyle_.find(key);
    if (it == dancerFileStyle_.end()) {
        int style = -1;
        if (auto cfg = compileFile(path, scene::SceneType::Dancer)) {
            const engine::DancerSpec spec = engine::dancerSpec(*cfg, path.stem().string());
            if (spec.random) style = int(spec.style);
        }
        it = dancerFileStyle_.emplace(key, style).first;
    }
    return it->second < 0 || engine::randomStyleAllowed(danceRandom_, engine::dance::Style(it->second));
}

// The most dancers on stage at once, guests and characters together: the renderer's budget (DancerPipeline's
// shadows: up to 4 a dancer for 32, plus a few waving goodbye).
static constexpr int kStageCap = 32;

bool Visualizer::startDancerSpec(engine::DancerSpec spec, double t, double hold) {
    if (!dancers_) {
        rlog("[reforce] Dancer \"%s\": dancers are unavailable\n", spec.name.c_str());
        return false;
    }
    perf::tag(perf::TagDancerStart);
    // Max dancers (reforce.Dancer.MaxLive) counts the characters only: stream guests come and go regardless of it
    // (Peter, 2026-11-21). A new character sends the oldest character off; a guest sends nobody off, short of the
    // stage's hard limit (kStageCap, the renderer's budget), where characters make way first, then the oldest guest.
    const int maxLive = std::clamp(danceMaxLive_, 0, kStageCap);
    const bool guest = !spec.guestId.empty();
    // Max dancers 0 (Peter 2026-11-28): no characters at all, the floor is the stream guests' alone.
    if (!guest && maxLive == 0) {
        rlog("[reforce] Dancer \"%s\": Max dancers is 0 (stream guests only)\n", spec.name.c_str());
        return false;
    }
    auto count = [&](bool charactersOnly) {
        return int(std::count_if(liveDancers_.begin(), liveDancers_.end(), [&](const auto& d) {
            return !d->leaving() && (!charactersOnly || d->spec().guestId.empty());
        }));
    };
    if (!guest)
        for (auto& d : liveDancers_) {
            if (count(true) < maxLive) break;
            if (d->leaving() || !d->spec().guestId.empty()) continue;
            rlog("[reforce] Dancer \"%s\" makes way for \"%s\" (reforce.Dancer.MaxLive %d)\n", d->name().c_str(),
                 spec.name.c_str(), maxLive);
            d->leave(t, stage_.beat, 1.0);
        }
    for (int pass = 0; pass < 2; ++pass)
        for (auto& d : liveDancers_) {
            if (count(false) < kStageCap) break;
            if (d->leaving() || (pass == 0 && !d->spec().guestId.empty())) continue;
            rlog("[reforce] Dancer \"%s\" makes way for \"%s\" (the stage holds %d)\n", d->name().c_str(),
                 spec.name.c_str(), kStageCap);
            d->leave(t, stage_.beat, 1.0);
        }
    std::uint32_t seed = std::uint32_t(opts_.seed * 2654435761ULL) ^ (dancerSeed_++ * 0x9e3779b9U);
    seed ^= seed >> 15;
    if (spec.random) {
        // A new character each time, dressed for the style (keeps the file's Snap / Moves).
        engine::DancerSpec made = engine::generateDancer(spec.style, seed);
        rlog("[reforce] Dancer \"%s\": a new character, %s\n", spec.name.c_str(), made.name.c_str());
        made.snap = spec.snap;
        made.likes = spec.likes;
        made.tag = spec.tag;
        made.guestId = spec.guestId;
        spec = std::move(made);
    }
    if (hold > 0)
        rlog("[reforce] Dancer \"%s\" starts: %s, hold %.0f s\n", spec.name.c_str(),
             engine::dance::styleName(spec.style), hold);
    else
        rlog("[reforce] Dancer \"%s\" starts: %s, stays until cleared\n", spec.name.c_str(),
             engine::dance::styleName(spec.style));
    liveDancers_.push_back(std::make_unique<engine::DancerRun>(std::move(spec), seed, t, stage_.beat, hold));
    return true;
}

// A test family's member (bringTestFamily): a pretend guest, but Clear sends them off and they're never saved.
static bool testFamilyMember(const engine::DancerRun& d) { return d.spec().guestId.rfind("test-family-", 0) == 0; }

void Visualizer::killDancers(double t, double fade) {
    // The generated dancers only (Peter 2026-12-01: "confirm that clear for dancers only clears the generated
    // dancers, not the guest dancers"; it sent the stream guests off too): guests stay until their time is up, they
    // leave, or they are blocked.
    auto generated = [](const std::unique_ptr<engine::DancerRun>& d) { return d->spec().guestId.empty() || testFamilyMember(*d); };
    const auto n = std::count_if(liveDancers_.begin(), liveDancers_.end(), generated);
    if (n == 0) return;
    perf::tag(perf::TagKill);
    rlog("[reforce] %zu dancer(s) killed%s (stream guests stay)\n", std::size_t(n), fade > 0 ? ": waving goodbye" : "");
    if (fade <= 0) {
        std::erase_if(liveDancers_, generated);
        if (liveDancers_.empty()) stage_.bodyCount = 0;
        return;
    }
    for (auto& d : liveDancers_)
        if (generated(d)) d->leave(t, stage_.beat, fade);
}

std::vector<std::string> Visualizer::dancerNames() const {
    std::vector<std::string> n;
    for (const auto& d : liveDancers_)
        if (!d->leaving()) n.push_back(d->name());
    return n;
}

engine::dance::MusicState Visualizer::danceMusic(double t, const audio::AudioFrame* audio) {
    const scene::SyncInput s = syncInput();
    engine::dance::MusicState m;
    if (s.bpm > 0) {
        m.beat = s.beat;
        m.bar = s.bar != 0 ? s.bar : s.beat / 4;
        m.phrase = s.phrase != 0 ? s.phrase : m.bar / 16;
        m.locked = s.on > 0.5;
    } else {  // no beat clock: a gentle 110 BPM groove
        m.beat = t * 110.0 / 60.0;
        m.bar = m.beat / 4;
        m.phrase = m.bar / 16;
        m.locked = false;
    }
    m.build = s.build;
    m.drop = s.drop;
    const double bass = audio ? std::clamp(audio->bass * 0.5, 0.0, 1.0) : 0.0;
    danceBass_ += (bass - danceBass_) * 0.08;
    m.bass = danceBass_;
    return m;
}

void Visualizer::setGuestsBlocked(const std::string& list) {
    guestsBlocked_.clear();
    std::size_t at = 0;
    while (at <= list.size()) {
        const std::size_t comma = std::min(list.find(',', at), list.size());
        if (comma > at) guestsBlocked_.push_back(list.substr(at, comma - at));
        at = comma + 1;
    }
    // Blocked guests on stage now wave goodbye.
    for (auto& d : liveDancers_)
        if (!d->leaving() && !d->spec().guestId.empty() &&
            std::find(guestsBlocked_.begin(), guestsBlocked_.end(), d->spec().guestId) != guestsBlocked_.end()) {
            rlog("[reforce] guest \"%s\" blocked: leaves\n", d->name().c_str());
            d->leave(std::max(0.0, lastDanceT_), stage_.beat, 2.0);
        }
}

bool Visualizer::callGuest(const std::string& idOrLabel, double t) {
    if (!guestBook_) return false;
    const web::SavedGuest* g = guestBook_->find(idOrLabel);
    if (!g) return false;
    auto bringOn = [&](const web::SavedGuest& p) -> bool {
        if (std::find(guestsBlocked_.begin(), guestsBlocked_.end(), p.id) != guestsBlocked_.end()) return false;
        const bool here = std::any_of(liveDancers_.begin(), liveDancers_.end(), [&](const auto& d) {
            return !d->leaving() && d->spec().guestId == p.id;
        });
        if (here) {
            rlog("[reforce] past guest \"%s\" is on stage already\n", p.name.c_str());
            return true;
        }
        const auto text = guestBook_->sceneText(p.id);
        if (!text) return false;
        const scene::CompiledConfig cfg = scene::compileConfig(scene::parseSceneText(*text), scene::SceneType::Dancer);
        engine::DancerSpec spec = engine::dancerSpec(cfg, p.name);
        spec.guestId = p.id;
        spec.random = false;
        guestNames_[p.id] = p.name;
        rlog("[reforce] past guest \"%s\" brought on (stays until cleared)\n", p.name.c_str());
        return startDancerSpec(std::move(spec), t, 0.0);
    };
    // A family member: the whole family comes (docs/guests.md "Families"), the one asked for first.
    const std::string family = g->family;
    const std::string id = g->id;
    const bool ok = bringOn(*g);
    if (!family.empty()) {
        std::vector<std::string> others;
        for (const auto& p : guestBook_->guests())
            if (p.family == family && p.id != id) others.push_back(p.id);
        for (const auto& o : others)
            if (const web::SavedGuest* p = guestBook_->find(o)) bringOn(*p);
    }
    return ok;
}

// ---- shoulder rides (families; docs/dancers-design.md "Shoulder ride")

namespace {
bool isChild(const engine::DancerRun& d) { return d.spec().look.age > 0 && d.spec().look.age < 9; }
bool isGrownUp(const engine::DancerRun& d) { return !(d.spec().look.age > 0); }
}  // namespace

// A shoulder ride's beats (Peter 2026-12-17: "get up and down more naturally"), from r.start: the grown-up crouches
// (1 beat), the child climbs on (1), the grown-up stands up with them (1.5); from r.end: down into a crouch (1), the
// child slides off behind (1), the grown-up stands (1).
static float smooth01(double x) {
    const float v = float(std::clamp(x, 0.0, 1.0));
    return v * v * (3 - 2 * v);
}
static constexpr double kRideClimb = 3.5;  // beats from the start until they're up (crouch, climb on, stand up)
static constexpr double kRideOff = 3.0;    // beats from the end until it's over (crouch, slide off, stand up)
static constexpr float kRideClose = 0.24f;  // how close behind the grown-up the child climbs on and lands (stage units)
static float rideOn(double start, double end, double beat) {  // the child up there: 0 on the floor .. 1 seated
    return std::min(smooth01(beat - start - 1.0), 1 - smooth01(beat - end - 1.0));
}
static float rideCrouch(double start, double end, double beat) {  // the grown-up down for them: 0 .. 1
    const float upOn = std::min(smooth01(beat - start), 1 - smooth01((beat - start - 2.0) / 1.5));
    const float offOn = std::min(smooth01(beat - end), 1 - smooth01(beat - end - 2.0));
    return std::max(upOn, offOn);
}

void Visualizer::bringTestFamily(double t) {
    // Seeded from the run's dancer counter: a different family each press.
    std::uint32_t h = std::uint32_t(opts_.seed * 2654435761ULL) ^ (std::uint32_t(++testFamilies_) * 0x85ebca6bU);
    auto next = [&] { h ^= h << 13; h ^= h >> 17; h ^= h << 5; return h; };
    const std::string family = "test-family-" + std::to_string(testFamilies_);
    const int kids = 1 + int(next() % 2);
    for (int i = 0; i < 2 + kids; ++i) {
        const auto style = engine::dance::Style(next() % engine::dance::kStyleCount);
        engine::DancerSpec spec = engine::generateDancer(style, next());
        if (i >= 2) {
            spec.look.age = float(2 + next() % 7);  // 2..8: young enough to ride
            spec.look.beard = engine::dance::Beard::None;
            spec.name += " " + std::to_string(int(spec.look.age));
        }
        spec.family = family;
        spec.tag = spec.name;
        spec.guestId = family + "-" + std::to_string(i);  // (a pretend guest: a name tag, not in Max dancers)
        spec.random = false;
        startDancerSpec(std::move(spec), t, 0);
    }
    rlog("[reforce] A test family (%s): 2 grown-ups, %d %s\n", family.c_str(), kids, kids == 1 ? "child" : "children");
}

bool Visualizer::rideFor(std::uint32_t kid, std::uint32_t carrier, double beat, double t) {
    engine::DancerRun *k = nullptr, *c = nullptr;
    for (auto& d : liveDancers_) {
        if (d->leaving()) continue;
        if (d->seed() == kid) k = d.get();
        if (d->seed() == carrier) c = d.get();
    }
    if (!k || !c || k == c) return false;
    for (const DanceRide& r : rides_)
        if (r.kid == kid || r.carrier == kid || r.kid == carrier || r.carrier == carrier) return false;
    DanceRide r;
    r.kid = kid;
    r.carrier = carrier;
    r.asked = t;  // (start 0: walking over first, stepRides)
    r.gx = k->x();
    r.gz = k->z();
    r.cx = c->x();
    r.cz = c->z();
    rides_.push_back(r);
    if (!k->spec().family.empty()) rideLast_[k->spec().family] = t;
    rlog("[reforce] Dancer \"%s\" climbs up on \"%s\"\n", k->name().c_str(), c->name().c_str());
    return true;
}

std::string Visualizer::startRide(const std::string& who, double beat, double t) {
    engine::DancerRun* kid = nullptr;
    int n = 0;
    for (auto& d : liveDancers_) {
        if (d->leaving()) continue;
        ++n;
        if (who == "any") {
            if (isChild(*d) && (!kid || d->size() < kid->size())) kid = d.get();
        } else if (std::to_string(d->seed()) == who || d->name() == who || "#" + std::to_string(n) == who) {
            kid = d.get();
            break;
        }
    }
    if (!kid) return who == "any" ? "danceride: no child (Age 1-8) on stage" : "danceride: no dancer \"" + who + "\" on stage";
    if (!isChild(*kid)) return "danceride: \"" + kid->name() + "\" isn't a child (Age 1-8)";
    // The nearest grown-up of their family, else the nearest grown-up.
    engine::DancerRun* best = nullptr;
    float bestD = 1e9f;
    for (auto& d : liveDancers_) {
        if (d->leaving() || !isGrownUp(*d)) continue;
        const bool kin = !kid->spec().family.empty() && d->spec().family == kid->spec().family;
        const float dist = std::hypot(d->x() - kid->x(), d->z() - kid->z()) - (kin ? 100.0f : 0.0f);
        if (dist < bestD) bestD = dist, best = d.get();
    }
    if (!best) return "danceride: no grown-up on stage to ride on";
    if (!rideFor(kid->seed(), best->seed(), beat, t)) return "danceride: \"" + kid->name() + "\" is busy";
    return {};
}

void Visualizer::stepRides(const engine::dance::MusicState& m, double t) {
    // A drop: in each family on stage a child (the youngest, 1-8) up on a grown-up of theirs standing near (the one
    // who signed up first), at most once every 2 minutes per family.
    if (m.drop > 0.9 && rideDropLevel_ < 0.5) {
        std::map<std::string, std::pair<engine::DancerRun*, engine::DancerRun*>> pick;  // family -> kid, carrier
        auto free = [&](const engine::DancerRun& d) {
            return !d.leaving() && !d.inBustMove(m.beat) && d.poseNow().ground < 0.1f &&
                   std::none_of(rides_.begin(), rides_.end(),
                                [&](const DanceRide& r) { return r.kid == d.seed() || r.carrier == d.seed(); });
        };
        for (auto& d : liveDancers_) {
            const std::string& fam = d->spec().family;
            if (fam.empty() || !isChild(*d) || !free(*d)) continue;
            if (auto l = rideLast_.find(fam); l != rideLast_.end() && t - l->second < 120) continue;
            auto& [kid, carrier] = pick[fam];
            if (!kid || d->size() < kid->size()) kid = d.get();
        }
        for (auto& [fam, kc] : pick) {
            engine::DancerRun* kid = kc.first;
            for (auto& d : liveDancers_) {
                if (d->spec().family != fam || !isGrownUp(*d) || !free(*d)) continue;
                if (dancerVipState(*d) != dancerVipState(*kid)) continue;
                if (std::hypot(d->x() - kid->x(), d->z() - kid->z()) > 1.5f) continue;
                const bool owner = d->spec().guestId == fam;
                if (!kc.second || owner) kc.second = d.get();
                if (owner) break;
            }
            if (kc.second) rideFor(kid->seed(), kc.second->seed(), m.beat, t);
        }
    }
    rideDropLevel_ = m.drop;
    // Each ride: the child's hop up and down, and their seat on the grown-up's head as it bounces.
    for (std::size_t i = 0; i < rides_.size();) {
        DanceRide& r = rides_[i];
        engine::DancerRun *k = nullptr, *c = nullptr;
        for (auto& d : liveDancers_) {
            if (d->seed() == r.kid) k = d.get();
            if (d->seed() == r.carrier) c = d.get();
        }
        if (!k) {  // (gone)
            rides_.erase(rides_.begin() + std::ptrdiff_t(i));
            continue;
        }
        // Walking over first: behind the grown-up (just outside keepApart's spacing); the ride starts once there, on
        // the next beat. (The grown-up waits where they are, facing the audience.)
        const float yaw = c ? c->facing() : k->facing();
        if (r.start == 0) {
            const bool gone = !c || c->leaving() || k->leaving();
            if (gone || t - r.asked > 10) {
                rides_.erase(rides_.begin() + std::ptrdiff_t(i));
                continue;
            }
            // (Behind wherever the grown-up is now: the crowd may have nudged them. They wait there from the start.)
            r.cx = c->x();
            r.cz = c->z();
            const float d = engine::kMinApart + 0.04f;
            r.gx = r.cx - d * std::sin(yaw);
            r.gz = r.cz - d * std::cos(yaw);
            // (And the grown-up on their feet: a floor move or a bust finishes first; no new ones meanwhile.)
            if (std::hypot(k->x() - r.gx, k->z() - r.gz) < 0.15f && c->poseNow().ground < 0.1f &&
                !c->inBustMove(m.beat)) {
                r.start = std::ceil(m.beat + 0.25);
                r.end = r.start + kRideClimb + 32;  // 8 bars up there
            }
            ++i;
            continue;
        }
        // Up close behind them while they crouch (the child is out of the crowd from now: rideClose).
        r.gx = r.cx - kRideClose * std::sin(yaw);
        r.gz = r.cz - kRideClose * std::cos(yaw);
        // Either one leaving, or the grown-up gone: down from now.
        if ((k->leaving() || !c || c->leaving()) && r.end > m.beat) r.end = std::max(r.start + kRideClimb, m.beat);
        if (c && !c->leaving()) {
            r.seat = engine::rideSeat(c->headWorld(), c->headRadiusWorld(), yaw);
            r.seatSet = true;
        }
        if (m.beat >= r.end + kRideOff || !r.seatSet) {
            k->setRide({});
            rides_.erase(rides_.begin() + std::ptrdiff_t(i));
            continue;
        }
        if (!r.landSet && m.beat >= r.start + 1.0) {
            r.lx = k->x();
            r.lz = k->z();
            r.landSet = true;
        }
        engine::DancerRun::Ride ride;
        ride.on = r.landSet ? rideOn(r.start, r.end, m.beat) : 0.0f;
        ride.seat = r.seat;
        ride.ground = {r.lx, 0, r.lz};
        ride.yaw = yaw;
        k->setRide(ride);
        ++i;
    }
}

namespace {
std::int64_t wallMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}
}  // namespace

void Visualizer::saveFloor(double t) {
    // Who is on the floor and when each one's stay ends (guests-floor.txt): a restart brings them back (restoreFloor).
    // Written when that changes, and once a minute while someone is on (keeps "saved" fresh for those brought on by
    // hand).
    if (floorPath_.empty() || !floorRestored_) return;
    std::string key;
    std::vector<std::pair<std::string, double>> on;  // id, leavesAt (scene time; < 0: until cleared)
    for (const auto& d : liveDancers_) {
        if (d->leaving() || d->spec().guestId.empty() || testFamilyMember(*d)) continue;
        on.push_back({d->spec().guestId, d->leavesAt()});
        key += d->spec().guestId + ":" + std::to_string(std::lround(d->leavesAt() * 10)) + ",";
    }
    const std::int64_t now = wallMs();
    if (key == floorSaved_ && (on.empty() || now - floorSavedAt_ < 60000)) return;
    std::vector<web::FloorGuest> guests;
    for (const auto& [id, at] : on)
        guests.push_back({id, at < 0 ? 0 : now + std::int64_t(std::llround((at - t) * 1000.0))});
    // Written off the render thread; a failure is logged and the next change or minute tries again.
    fileJobs_->post([path = floorPath_, text = web::floorText(now, guests)] {
        if (const std::string err = engine::writeFileAtomic(path, text); !err.empty())
            rlog("[reforce] guests: %s\n", err.c_str());
    });
    floorSaved_ = std::move(key);
    floorSavedAt_ = now;
}

void Visualizer::restoreFloor(double t) {
    // Once, on the first poll step: the guests who were on the floor when reforce last ran, back with the time they
    // had left (those brought on by hand: still until cleared, if reforce was gone only a few minutes).
    floorRestored_ = true;
    if (floorPath_.empty() || !guestsOn_ || !guestBook_) return;
    std::string text;
    if (FILE* f = std::fopen(floorPath_.c_str(), "rb")) {
        char buf[4096];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
        std::fclose(f);
    } else {
        return;
    }
    const auto file = web::parseFloorText(text);
    if (!file) {
        rlog("[reforce] guests: %s unreadable, nobody brought back\n", floorPath_.c_str());
        return;
    }
    for (const web::FloorReturn& r : web::floorReturns(*file, wallMs())) {
        if (std::find(guestsBlocked_.begin(), guestsBlocked_.end(), r.id) != guestsBlocked_.end()) continue;
        const web::SavedGuest* g = guestBook_->find(r.id);
        const auto scene = g ? guestBook_->sceneText(g->id) : std::nullopt;
        if (!g || !scene) continue;
        const scene::CompiledConfig cfg = scene::compileConfig(scene::parseSceneText(*scene), scene::SceneType::Dancer);
        engine::DancerSpec spec = engine::dancerSpec(cfg, g->name);
        spec.guestId = g->id;
        spec.random = false;
        guestNames_[g->id] = g->name;
        if (r.seconds > 0)
            rlog("[reforce] guest \"%s\" back after the restart (%.1f min left)\n", g->name.c_str(), r.seconds / 60.0);
        else
            rlog("[reforce] guest \"%s\" back after the restart (stays until cleared)\n", g->name.c_str());
        startDancerSpec(std::move(spec), t, r.seconds);
    }
}

void Visualizer::startGuests(double t) {
    if (!guestFeed_) return;
    if (!floorRestored_) restoreFloor(t);
    if (guestsMinutes_ != guestsMinutesSent_) {
        guestFeed_->setDefaultMinutes(guestsMinutes_);
        guestsMinutesSent_ = guestsMinutes_;
    }
    web::GuestFeed::Batch batch = guestFeed_->take();
    const std::int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::system_clock::now().time_since_epoch()).count();
    for (const web::GuestArrival& a : batch.arrivals) {
        if (!guestsOn_) continue;
        guestNames_[a.id] = a.name;
        guestTagged_[a.id] = nowMs;
        if (std::find(guestsBlocked_.begin(), guestsBlocked_.end(), a.id) != guestsBlocked_.end()) {
            rlog("[reforce] guest \"%s\" checked in (blocked: not shown)\n", a.name.c_str());
            continue;
        }
        if (guestBook_ && !guestsTest_) {
            const std::string err = guestBook_->save(a.id, a.name, a.sceneText, nowMs);
            if (!err.empty()) rlog("[reforce] guest \"%s\" not saved: %s\n", a.name.c_str(), err.c_str());
        }
        const scene::SceneFile file = scene::parseSceneText(a.sceneText);
        const scene::CompiledConfig cfg = scene::compileConfig(file, scene::SceneType::Dancer);
        engine::DancerSpec spec = engine::dancerSpec(cfg, a.name);
        for (const auto& w : spec.warnings) rlog("[reforce] guest \"%s\": %s\n", a.name.c_str(), w.c_str());
        spec.guestId = a.id;
        spec.random = false;
        auto here = std::find_if(liveDancers_.begin(), liveDancers_.end(), [&](const auto& d) {
            return !d->leaving() && d->spec().guestId == a.id;
        });
        // Their stay: what they picked on the page (Peter 2026-11-27: 30 min, 1 hour or until the end of the stream),
        // else reforce.Guests.Minutes. 0: until reforce quits or Clear.
        const bool picked = a.session || a.minutes > 0;
        const double stay = a.session ? 0.0 : (a.minutes > 0 ? std::clamp(a.minutes, 1.0, 240.0) : guestsMinutes_) * 60.0;
        char how[48];
        if (stay > 0) std::snprintf(how, sizeof how, "%.0f min", stay / 60.0);
        else std::snprintf(how, sizeof how, "until the end of the stream");
        if (here != liveDancers_.end()) {
            // Checked in again (or changed their dancer or stay on the page): the new look in place, and their stay
            // again from now (a picked one even for a guest brought on by hand).
            rlog("[reforce] guest \"%s\" checked in again (already dancing: look updated, %s%s)\n", a.name.c_str(), how,
                 stay > 0 ? " from now" : "");
            (*here)->restyle(std::move(spec));
            if (picked) (*here)->pickStay(t, stay);
            else (*here)->setStay(t, stay);
            continue;
        }
        rlog("[reforce] guest \"%s\" is here (%s)\n", a.name.c_str(), how);
        startDancerSpec(std::move(spec), t, stay);
    }
    // Social settings: the latest for everyone on the floor (the service sends them all with every poll).
    // A change from the last list is that guest's tap (the first list after a start is only what was set before).
    if (batch.hasSocial) {
        std::map<std::string, web::GuestSocial> next;
        for (const auto& s : batch.social) {
            if (guestSocialSeen_) {
                auto was = guestSocial_.find(s.id);
                if (was == guestSocial_.end() || was->second.vibe != s.vibe || was->second.with != s.with ||
                    was->second.vip != s.vip)
                    guestTagged_[s.id] = nowMs;
                // Their own VIP choice changed: it wins over beatset dancevip again.
                if (was != guestSocial_.end() && was->second.vip != s.vip)
                    for (const auto& d : liveDancers_)
                        if (d->spec().guestId == s.id) vipByHand_.erase(d->seed());
            }
            next[s.id] = s;
        }
        // A guest with nothing else set drops out of the list when they turn VIP off: their choice changed too (or
        // they left the floor: nothing to keep then either).
        if (guestSocialSeen_)
            for (const auto& [id, was] : guestSocial_)
                if (was.vip && !next.count(id))
                    for (const auto& d : liveDancers_)
                        if (d->spec().guestId == id) vipByHand_.erase(d->seed());
        guestSocial_ = std::move(next);
        guestSocialSeen_ = true;
    }
    // Messages: a speech bubble over the guest's dancer (who arrives in this batch or is on stage already).
    for (const web::GuestMessage& m : batch.messages) {
        if (!guestsOn_) continue;
        guestTagged_[m.id] = nowMs;
        if (std::find(guestsBlocked_.begin(), guestsBlocked_.end(), m.id) != guestsBlocked_.end()) continue;
        auto run = std::find_if(liveDancers_.begin(), liveDancers_.end(),
                                [&](const auto& d) { return !d->leaving() && d->spec().guestId == m.id; });
        if (run == liveDancers_.end()) {
            rlog("[reforce] guest \"%s\" says (not on stage): %s\n", m.name.c_str(), m.text.c_str());
            continue;
        }
        rlog("[reforce] guest \"%s\" says: %s\n", m.name.c_str(), m.text.c_str());
        const engine::DancerRun* r = run->get();
        guestBubbles_.erase(std::remove_if(guestBubbles_.begin(), guestBubbles_.end(),
                                           [&](const GuestBubble& b) { return b.run == r; }),
                            guestBubbles_.end());
        guestBubbles_.push_back({r, m.text, t});
    }
    // Requests (docs/guests.md): "bust" ("Bust a move") gives the guest's dancer two break routines with floor
    // work), ignored for a guest not on the floor; "heart" floats a ruby heart up, a VIP's a diamond one (or a bubble
    // heart: reforce.Guests.HeartStyle; stepGuestHearts); "leave" sends
    // their dancer off, waving (as Send off); "bottle:SPIRIT" brings a guest in the VIP a bottle (bottle service).
    // Other kinds are ignored.
    for (const web::GuestRequest& q : batch.requests) {
        if (guestsOn_) guestTagged_[q.id] = nowMs;
        if (guestsOn_ && q.kind == "leave") {
            for (auto& d : liveDancers_)
                if (!d->leaving() && d->spec().guestId == q.id) {
                    rlog("[reforce] guest \"%s\" leaves the floor (from the page)\n", d->name().c_str());
                    d->leave(std::max(0.0, lastDanceT_), stage_.beat, 2.0);
                }
            continue;
        }
        if (guestsOn_ && q.kind == "heart") {
            // A heart, from anyone signed up (on stage or not): over their dancer if they are on, else the corner.
            if (std::find(guestsBlocked_.begin(), guestsBlocked_.end(), q.id) != guestsBlocked_.end()) continue;
            auto on = std::find_if(liveDancers_.begin(), liveDancers_.end(),
                                   [&](const auto& d) { return !d->leaving() && d->spec().guestId == q.id; });
            const engine::DancerRun* run = on == liveDancers_.end() ? nullptr : on->get();
            const bool vip = heartFromVip(q.id, run);
            const bool gem = queueHearts(run, vip);
            std::string name = run ? run->name() : std::string();
            if (name.empty())
                if (auto it = guestNames_.find(q.id); it != guestNames_.end()) name = it->second;
            if (name.empty() && guestBook_)
                for (const auto& g : guestBook_->guests())
                    if (g.id == q.id) name = g.name;
            logHeart(q.id, name, vip, gem);
            rlog("[reforce] guest heart (%s%s%s)\n", run ? run->name().c_str() : "from the corner",
                 !run && !name.empty() ? (": " + name).c_str() : "", vip ? ", VIP" : "");
            heartMeterAdd(q.id, t);
            rigHeart(run);
            continue;
        }
        // Bottle service (Peter 2026-12-09): "bottle:SPIRIT" from a guest in the VIP (engine/BottleService).
        if (guestsOn_ && q.kind.rfind("bottle", 0) == 0) {
            const auto spirit = engine::vip::parseBottleRequest(q.kind);
            if (!spirit) continue;
            if (std::find(guestsBlocked_.begin(), guestsBlocked_.end(), q.id) != guestsBlocked_.end()) continue;
            auto on = std::find_if(liveDancers_.begin(), liveDancers_.end(),
                                   [&](const auto& d) { return !d->leaving() && d->spec().guestId == q.id; });
            if (on == liveDancers_.end()) {
                rlog("[reforce] guest bottle order ignored (not on stage)\n");
                continue;
            }
            if (const std::string err = orderBottleFor(**on, *spirit); !err.empty())
                rlog("[reforce] guest bottle order ignored: %s\n", err.c_str());
            continue;
        }
        if (!guestsOn_ || q.kind != "bust") continue;
        auto run = std::find_if(liveDancers_.begin(), liveDancers_.end(),
                                [&](const auto& d) { return !d->leaving() && d->spec().guestId == q.id; });
        if (run == liveDancers_.end()) continue;
        rlog("[reforce] guest \"%s\" asks to bust a move\n", (*run)->name().c_str());
        (*run)->bustMove();
    }
}

void Visualizer::stepDancers(double t, const audio::AudioFrame* audio) {
    if (!dancers_) return;
    startGuests(t);
    if (!dancerTestsPending_.empty()) {
        int i = 0;
        for (const auto& s1 : dancerTestsPending_) {
            // "...~FAMILY" (pop~a,pop+6~a): in that family (DancerSpec::family), like guests checked in as a family.
            const auto tilde = s1.find('~');
            const std::string s0 = s1.substr(0, tilde);
            const std::string family = tilde == std::string::npos ? std::string() : s1.substr(tilde + 1);
            // "random" / "random:STYLE": a generated character.
            const bool random = s0.rfind("random", 0) == 0;
            const std::string s = random ? (s0.size() > 7 ? s0.substr(7) : std::string()) : s0;
            if (random) {
                const auto st = engine::dance::parseStyle(s);
                engine::DancerSpec spec;
                spec.name = "random";
                spec.random = true;
                spec.style = st.value_or(engine::dance::Style(i % engine::dance::kStyleCount));
                spec.family = family;
                startDancerSpec(std::move(spec), t, 0);
                ++i;
                continue;
            }
            // "STYLE": a generated character (seeded by its place in the list: the same each run; no named characters
            // since 2026-11-21); "STYLE@HAIR" (e.g. pop@afro) with that hairstyle (and no hat); "STYLE@HAIR@HAT"
            // (pop@bob@cap) with that hat; "STYLE@HAIR@HAT@BEARD" (pop@short@none@full) with that beard.
            const auto at = s.find('@');
            const auto at2 = at == std::string::npos ? std::string::npos : s.find('@', at + 1);
            // "STYLE#SEED..." (house#12@short): that generated character instead of the list position's.
            std::string head0 = s.substr(0, at);
            // "STYLE+AGE..." (pop+6, pop#3+6@bob): a child of that age (Look::age).
            float age = 0;
            if (const auto plus = head0.find('+'); plus != std::string::npos) {
                age = float(std::atof(head0.c_str() + plus + 1));
                head0.erase(plus);
            }
            const auto hash = head0.find('#');
            const std::uint32_t seed = hash == std::string::npos ? std::uint32_t(i)
                                                                 : std::uint32_t(std::strtoul(head0.c_str() + hash + 1, nullptr, 10));
            const auto st = engine::dance::parseStyle(head0.substr(0, hash));
            if (!st) rlog("[reforce] --dancer-test: unknown style \"%s\" (a style per dancer: house, pop, lock, break, "
                          "disco, stomp, hiphop, jazz, ballet)\n", s.c_str());
            engine::DancerSpec spec = engine::generateDancer(
                st.value_or(engine::dance::Style(i % engine::dance::kStyleCount)), seed);
            if (at != std::string::npos) {
                const std::string hair = s.substr(at + 1, at2 == std::string::npos ? std::string::npos : at2 - at - 1);
                if (const auto h = engine::dance::parseHairStyle(hair)) {
                    spec.look.hairStyle = *h;
                    spec.look.hat = engine::dance::Hat::None;
                } else {
                    rlog("[reforce] --dancer-test: unknown hairstyle \"%s\"\n", hair.c_str());
                }
                if (at2 != std::string::npos) {
                    const auto at3 = s.find('@', at2 + 1);
                    const std::string hatName = s.substr(at2 + 1, at3 == std::string::npos ? std::string::npos : at3 - at2 - 1);
                    if (const auto hat = engine::dance::parseHat(hatName)) spec.look.hat = *hat;
                    else rlog("[reforce] --dancer-test: unknown hat \"%s\"\n", hatName.c_str());
                    if (at3 != std::string::npos) {  // "STYLE@HAIR@HAT@BEARD" (pop@short@none@full)
                        if (const auto b = engine::dance::parseBeard(s.substr(at3 + 1))) spec.look.beard = *b;
                        else rlog("[reforce] --dancer-test: unknown beard \"%s\"\n", s.substr(at3 + 1).c_str());
                    }
                }
            }
            if (age > 0) {
                spec.look.age = std::clamp(age, 1.0f, 17.0f);
                if (age < 13) spec.look.beard = engine::dance::Beard::None;
                spec.name += " " + std::to_string(int(spec.look.age));  // (--name-tags shows it)
            }
            spec.family = family;
            startDancerSpec(std::move(spec), t, 0);
            ++i;
        }
        dancerTestsPending_.clear();
    }
    const double dt = lastDanceT_ < 0 ? 1.0 / 60.0 : std::clamp(t - lastDanceT_, 0.0, 0.1);
    lastDanceT_ = t;
    // Max dancers lowered: the oldest characters wave goodbye until it fits (guests don't count against it).
    {
        int onStage = int(std::count_if(liveDancers_.begin(), liveDancers_.end(),
                                        [](const auto& d) { return !d->leaving() && d->spec().guestId.empty(); }));
        for (auto& d : liveDancers_) {
            if (onStage <= std::clamp(danceMaxLive_, 0, kStageCap)) break;
            if (d->leaving() || !d->spec().guestId.empty()) continue;
            rlog("[reforce] Dancer \"%s\" leaves (max dancers %d)\n", d->name().c_str(), danceMaxLive_);
            d->leave(t, stage_.beat, 2.0);
            --onStage;
        }
    }
    for (auto it = liveDancers_.begin(); it != liveDancers_.end();) {
        if ((*it)->expired(t)) {
            rlog("[reforce] Dancer \"%s\" left the stage\n", (*it)->name().c_str());
            it = liveDancers_.erase(it);
        } else {
            ++it;
        }
    }
    // The guests on stage, for the guest page's "on the floor" list (sent with the next poll).
    if (guestFeed_) {
        std::vector<std::string> floor;
        for (const auto& d : liveDancers_)
            if (!d->leaving() && !d->spec().guestId.empty()) floor.push_back(d->spec().guestId);
        if (floor != guestFloorSent_) {
            guestFeed_->setFloor(floor);
            guestFloorSent_ = std::move(floor);
        }
        // ... and where their "Bust a move" stands (docs/guests.md "bust"), so the guest page shows it (in whole
        // seconds: told again only when that changes).
        const scene::SyncInput sync = syncInput();
        const double bpm = sync.bpm > 0 ? sync.bpm : 110.0;
        const double beat = sync.bpm > 0 ? sync.beat : t * 110.0 / 60.0;  // (as danceMusic)
        std::vector<web::GuestBust> busts;
        for (const auto& d : liveDancers_) {
            if (d->leaving() || d->spec().guestId.empty()) continue;
            double beats = 0;
            using Phase = engine::dance::Choreographer::BustPhase;
            const Phase ph = d->bustPhase(beat, &beats);
            if (ph == Phase::None) continue;
            web::GuestBust b;
            b.id = d->spec().guestId;
            b.state = ph == Phase::On ? web::GuestBust::State::On
                      : ph == Phase::Room ? web::GuestBust::State::Room : web::GuestBust::State::Waiting;
            b.seconds = beats < 0 ? -1.0 : beats * 60.0 / bpm;
            busts.push_back(std::move(b));
        }
        std::string param = web::bustParam(busts);
        if (param != guestBustSent_) {
            guestFeed_->setBusts(busts);
            guestBustSent_ = std::move(param);
        }
        saveFloor(t);
    }
    const double aspect = double(opts_.width) / double(opts_.height);
    {
        const int onStage = int(std::count_if(liveDancers_.begin(), liveDancers_.end(), [](const auto& d) { return !d->leaving(); }));
        // Pulled back for a crowd: more than 14 on the floor. The VIP and the drone's picture take part of the floor
        // (Peter 2026-12-03: "When the drone is on and VIP is on, it does seem like people can get cramped. Would it
        // help to pull the camera back as though there were more people to give them room?"): the main floor's crowd
        // counts as many as would fill the whole floor as densely (those in the VIP have their own room), and the
        // camera may pull back further then (to .5 instead of .6, by how much is taken).
        int inVip = 0;
        for (const auto& d : liveDancers_)
            if (!d->leaving() && dancerVipState(*d) == "in") ++inVip;
        // (And the floor the flat toons take: their strips, where no dancer stands. Peter 2026-12-19: "The camera
        // should allow for the floor taken by the toons".)
        std::vector<engine::FloorThing> toonThings;
        for (const auto& f : stage_.flats) toonThings.push_back(toonKeep(f));
        const float share = std::max(0.35f, mingle_.floorShare(stageLayout_) - engine::floorTaken(stageLayout_, toonThings));
        const float crowd = std::max(float(onStage), float(onStage - inVip) / share);
        const float most = std::clamp(0.6f * std::sqrt(share), kCrowdZoomMin, 0.6f);
        float want = crowd > 14 ? std::max(most, std::sqrt(14.0f / crowd)) : 1.0f;
        // Any flat toon out (engine/ToonFlats): the camera pulled back at least as for the whole gang, so its rows
        // stand apart as in the cartoon. The same however many are out (Peter 2026-12-19: one coming or going used to
        // move the camera, and with it everyone's spot); their spots are worked out for this camera (stepToonFlats).
        if (toonGang_.active()) want = std::min(want, kToonZoom);
        danceZoom_ += (want - danceZoom_) * float(std::min(1.0, dt * 1.2));
    }
    // Pulled back for a crowd: the floor reaches further back too (zoom .5: about twice as deep).
    // ... and looks down more (zoom .5: from a little above head height to about a balcony), so the rows further back
    // rise up the frame instead of all standing along the bottom.
    stage_.cam = crowdCamera(aspect, danceZoom_);
    stage_.zoom = danceZoom_;
    stageLayout_ = stage_.cam;
    const float floorTarget = danceFloor_ && (!liveDancers_.empty() || toonGang_.active()) ? 1.0f : 0.0f;
    stage_.floor += (floorTarget - stage_.floor) * float(std::min(1.0, dt * 2.5));
    if (stage_.floor < 0.002f && floorTarget == 0) stage_.floor = 0;
    danceShow_ = danceHidden_ ? std::max(0.0f, danceShow_ - float(dt / 0.5)) : std::min(1.0f, danceShow_ + float(dt / 0.5));
    stage_.opacity = danceShow_ * danceShow_ * (3 - 2 * danceShow_);
    stage_.lighting = float(danceLighting_);
    stage_.reflection = float(danceReflection_);
    stage_.outline = float(danceOutline_);
    const int n = int(liveDancers_.size());
    stage_.bodyCount = 0;
    stepVipWays(t, dt);
    if (n == 0 && !vipBouncer_ && !vipRopes_.active() && !bottlesActive() && !circus_.any() && circusCast_.empty()) {
        nameTags_.clear();
        stage_.shadows = toonGang_.active() ? 1.0f : 0.0f;  // (the flat toon dancers' shadows)
        if (stage_.floor <= 0) return;
        const engine::dance::MusicState m = danceMusic(t, audio);
        stage_.beat = m.beat;
        stepFloorVibe(m);
        return;
    }
    const engine::dance::MusicState m = danceMusic(t, audio);
    // Who is on stage (leaving dancers keep their spot and face the audience while they wave goodbye).
    std::vector<int> act;
    for (int k = 0; k < n; ++k)
        if (!liveDancers_[std::size_t(k)]->leaving()) act.push_back(k);
    // Everyone mingles, each on their own clock (engine::Mingle keeps who is with whom). Mingle is the only social
    // mode (Peter, 2026-11-21: "make mingle the only social mode I do"; the crew-wide formations were removed
    // 2026-11-27).
    std::vector<engine::MinglePerson> people;
    std::map<std::string, std::uint64_t> guestSeed;  // guest id -> mingle id
    for (const int k : act) {
        const auto& d = liveDancers_[std::size_t(k)];
        if (!d->spec().guestId.empty()) guestSeed[d->spec().guestId] = std::uint64_t(d->seed());
    }
    // Families (docs/guests.md "Families"): everyone in a family on stage dances with its anchor, the one who signed
    // up for them (the family's id is theirs) or, while they aren't on, the first grown-up to come on (else the first
    // child), as a guest's `with` does. A pick of their own on the page comes first.
    std::map<std::string, std::uint64_t> familyAnchor;  // family id -> mingle id
    {
        std::map<std::string, std::pair<int, std::uint64_t>> best;  // family -> (rank, id): lower rank wins
        for (const int k : act) {
            const auto& d = liveDancers_[std::size_t(k)];
            const std::string& fam = d->spec().family;
            if (fam.empty()) continue;
            const int rank = d->spec().guestId == fam ? 0 : d->size() >= 0.999f ? 1 : 2;  // (act: oldest first)
            auto b = best.find(fam);
            if (b == best.end() || rank < b->second.first) best[fam] = {rank, std::uint64_t(d->seed())};
        }
        for (const auto& [fam, b] : best) familyAnchor[fam] = b.second;
    }
    for (const int k : act) {
        const auto& d = liveDancers_[std::size_t(k)];
        // The id is the dancer's seed: unique within a run (startDancerSpec derives it from a counter, one-to-one)
        // and the same in every run, so --deterministic renders repeat (a memory address did not).
        engine::MinglePerson p{std::uint64_t(d->seed()), d->x(), d->z(), d->facing(), d->placed()};
        for (const DanceRide& r : rides_)  // (up on someone: where they will come back down)
            if (r.kid == d->seed()) p.x = r.gx, p.z = r.gz;
        p.bustMove = d->inBustMove(m.beat);
        p.style = int(d->spec().style);  // (partners copy only within a style)
        d->floorInfo(p, m.beat);
        p.size = d->size();
        // A stream guest's choices on the guest page (Solo / Mingle / Crew, who to dance with).
        if (auto s = guestSocial_.find(d->spec().guestId); !d->spec().guestId.empty() && s != guestSocial_.end()) {
            p.vibe = engine::parseMingleVibe(s->second.vibe).value_or(engine::MingleVibe::Mingle);
            if (auto w = guestSeed.find(s->second.with); w != guestSeed.end()) p.with = w->second;
        }
        // Their family, unless they picked someone (a family member dancing Solo stays near the anchor, watching).
        if (auto f = familyAnchor.find(d->spec().family); !p.with && f != familyAnchor.end() && f->second != p.id)
            p.with = f->second;
        people.push_back(p);
    }
    // The VIP section: those inside mingle in it, the rest on the main floor round it (each its own Mingle); those
    // on their way in or out walk where the gate sends them (vipWaySpot).
    const bool vipUp = vipRopes_.active() || vipBouncer_;
    std::vector<std::size_t> mainOf, vipOf;  // indices into `act` / `people`
    std::vector<engine::StageSpot> spots(act.size());
    for (std::size_t a = 0; a < act.size(); ++a) {
        const engine::DancerRun& d = *liveDancers_[std::size_t(act[a])];
        if (vipWaySpot(d, spots[a])) continue;
        auto w = vipWay_.find(d.seed());
        // (Inside, and those waiting inside to go out who aren't first: vipWaySpot.)
        const bool in = w != vipWay_.end() && (w->second.phase == VipPhase::Inside || w->second.phase == VipPhase::ToGateOut);
        (in ? vipOf : mainOf).push_back(a);
    }
    // While the camera drone's picture shows (bottom right), nobody dances behind it (Peter 2026-11-30): the floor's
    // right side stops short of it, so Mingle plans spots, walks and spacing in the room left (they walk over).
    if (dancers_ && drone_.active() && drone_.feed() > 0.0f && !stage_.droneSwap) {
        const auto r = dancers_->pipRect();
        mingle_.setKeepOut(r[0] / float(std::max(1u, opts_.width)) - 0.015f, r[1] / float(std::max(1u, opts_.height)) - 0.02f);
    } else {
        mingle_.setKeepOut(2.0f, 2.0f);
    }
    const int vipLine = int(std::count_if(vipWay_.begin(), vipWay_.end(),
                                          [](const auto& kv) { return kv.second.phase == VipPhase::ToGate; }));
    mingle_.setZone(vipUp ? engine::vip::zone(vipArea_, false, vipLine) : engine::Mingle::Zone{});
    vipMingle_.setZone(engine::vip::zone(vipArea_, true));
    auto plan = [&](engine::Mingle& mg, const std::vector<std::size_t>& of, std::uint32_t seed) {
        if (of.empty()) return;
        std::vector<engine::MinglePerson> ps;
        for (const std::size_t a : of) ps.push_back(people[a]);
        for (auto& p : ps)  // (dancing with someone on the other side of the ropes: nobody in particular)
            if (p.with && std::none_of(ps.begin(), ps.end(), [&](const auto& o) { return o.id == p.with; })) p.with = 0;
        const std::vector<engine::StageSpot> got = mg.plan(ps, stageLayout_, m.beat, dt, seed);
        for (std::size_t i = 0; i < of.size(); ++i) {
            engine::StageSpot sp = got[i];
            sp.leader = sp.leader >= 0 ? int(of[std::size_t(sp.leader)]) : -1;
            sp.other = sp.other >= 0 ? int(of[std::size_t(sp.other)]) : -1;
            spots[of[i]] = sp;
        }
    };
    plan(mingle_, mainOf, std::uint32_t(opts_.seed) ^ 0x3141u);
    plan(vipMingle_, vipOf, std::uint32_t(opts_.seed) ^ 0x7195u);
    // Nobody plans to stand where the line waits, where someone is walking through the gate or where the bouncer
    // stands: those spots move off (to .6 away), so a crowded floor doesn't block the way (confineVip eases anyone
    // still in it aside).
    if (vipUp) {
        std::vector<std::pair<float, float>> held;
        for (std::size_t a = 0; a < act.size(); ++a)
            if (std::find(mainOf.begin(), mainOf.end(), a) == mainOf.end() &&
                std::find(vipOf.begin(), vipOf.end(), a) == vipOf.end()) {
                held.push_back({spots[a].x, spots[a].z});
                const engine::DancerRun& d = *liveDancers_[std::size_t(act[a])];
                held.push_back({d.x(), d.z()});
            }
        if (vipBouncer_ && !vipBouncer_->leaving()) held.push_back({vipGate_.spotX(), vipGate_.spotZ()});
        // Bottle service: the table, and the servers where they are going.
        if (bottles_.tableShown() > 0) held.push_back({bottles_.table().x, bottles_.table().z});
        for (int i = 0; i < 2; ++i)
            if (bottleServer_[i] && !bottleServer_[i]->leaving())
                held.push_back({bottles_.slotX(i), bottles_.slotZ(i)});
        for (const auto* of : {&mainOf, &vipOf})
            for (const std::size_t a : *of)
                for (const auto& [hx, hz] : held) {
                    engine::StageSpot& sp = spots[a];
                    const float dx = sp.x - hx, dz = sp.z - hz, d = std::hypot(dx, dz);
                    if (d >= 0.6f) continue;
                    // (Out sideways along x mostly: the floor is wider than it is deep.)
                    const float ux = d > 1e-3f ? dx / d : 1.0f, uz = d > 1e-3f ? dz / d : 0.0f;
                    sp.x = hx + ux * 0.6f;
                    sp.z = std::clamp(hz + uz * 0.6f, stageLayout_.floorBack, engine::kFloorZMax);
                }
    }
    // Winter things on the floor (engine/Winter: the tree, the snowman, the presents): nobody plans to stand in them.
    for (const engine::winter::Keep& k : winterKeeps_)
        for (engine::StageSpot& sp : spots) {
            const float nx = k.nearX(sp.x);  // (a toon's card: its nearest point)
            const float dx = sp.x - nx, dz = sp.z - k.z, d = std::hypot(dx, dz), r = k.r + 0.12f;
            if (d >= r) continue;
            const float ux = d > 1e-3f ? dx / d : (k.x > 0.0f ? -1.0f : 1.0f), uz = d > 1e-3f ? dz / d : 0.0f;
            sp.x = nx + ux * r;
            sp.z = std::clamp(k.z + uz * r, stageLayout_.floorBack, engine::kFloorZMax);
        }
    const float energy = m.locked ? 1.0f : 0.7f;  // unlocked: smaller, gentler moves
    // Circus tricks: the acts cue their performers; everyone else keeps out of the acts' room.
    stepCircus(t, dt, m);
    circusKeepOut(spots, act);
    stepRides(m, t);
    // Nobody walks through anybody (engine::avoidEachOther / keepApart): steer before the step, separate after. (A
    // child riding on someone is up off the floor: not in the crowd.)
    std::vector<engine::DancerRun*> crowd;
    for (auto& d : liveDancers_)
        if (!d->riding() && std::none_of(rides_.begin(), rides_.end(), [&](const DanceRide& r) {
                return r.kid == d->seed() && r.start > 0;  // (close behind the grown-up from the crouch on)
            })) {
            // (Circus performers up in the air, or on someone, are out of the crowd too.)
            if (const engine::circus::Cue* cue = circus_.cueFor(d->seed()); cue && !cue->crowd) continue;
            crowd.push_back(d.get());
        }
    if (vipBouncer_) crowd.push_back(vipBouncer_.get());
    for (auto& b : bottleServer_)
        if (b) crowd.push_back(b.get());
    engine::avoidEachOther(crowd);
    // Round the things standing on the floor (the flat toons, the tree, the snowman, the presents), not through them.
    std::vector<engine::FloorThing> floorThings;
    for (const engine::winter::Keep& k : winterKeeps_) floorThings.push_back({k.x, k.z, k.r, k.hw});
    engine::steerAround(crowd, floorThings);
    steerOffRopes();
    for (std::size_t a = 0; a < act.size(); ++a) {
        auto& run = *liveDancers_[std::size_t(act[a])];
        const engine::StageSpot& sp = spots[a];
        run.setSlot(sp.x, sp.z);
        engine::DanceDirection dir;
        // A circus trick: the act's pose, stunt and spot, exact (no humanising: hands meet props and partners).
        if (const engine::circus::Cue* cue = circus_.cueFor(run.seed())) {
            if (std::isfinite(cue->x)) run.setSlot(cue->x, cue->z);
            dir.pose = cue->pose;
            dir.facing = cue->facing;
            dir.role = cue->role;
            dir.floorRoom = -1.0f;
            run.setStunt(cue->stunt);
            run.setHuman(0);
            run.setHairMotion(float(danceHair_));
            run.setLongHair(danceLongHair_);
            run.step(t, dt, m, 1.0f, dir);
            continue;
        }
        if (run.inStunt()) run.setStunt({});
        // A shoulder ride: the child perched (until they start down), the grown-up holding still and bouncing.
        if (auto rd = std::find_if(rides_.begin(), rides_.end(),
                                   [&](const DanceRide& r) { return r.kid == run.seed() || r.carrier == run.seed(); });
            rd != rides_.end()) {
            const bool kid = rd->kid == run.seed();
            run.setSlot(kid ? rd->gx : rd->cx, kid ? rd->gz : rd->cz);
            if (rd->start > 0 && m.beat < (kid ? rd->end + 2.5 : rd->end + kRideOff)) {
                const engine::dance::Skeleton sk = run.skeleton();
                const double s0 = rd->start, e0 = rd->end;
                dir.pose = kid ? std::function<engine::dance::DancePose(double)>(
                                     [sk, s0, e0](double b) { return engine::perchPose(sk, b, rideOn(s0, e0, b)); })
                               : [sk, s0, e0](double b) { return engine::carryPose(sk, b, rideCrouch(s0, e0, b)); };
                dir.role = kid ? "on someone's shoulders" : "a shoulder ride";
            }
            dir.floorRoom = -1.0f;
            run.setHuman(float(danceHuman_));
            run.setHairMotion(float(danceHair_));
            run.setLongHair(danceLongHair_);
            run.choreographer().setMocap(float(danceMocap_));
            run.step(t, dt, m, energy, dir);
            continue;
        }
        if (sp.leader >= 0 && sp.leader != int(a))
            dir.leader = &liveDancers_[std::size_t(act[std::size_t(sp.leader)])]->choreographer();
        dir.mirror = sp.mirror;
        dir.react = sp.react;
        dir.facing = sp.facing;
        dir.look = sp.look;
        dir.floorRoom = sp.floorRoom;
        // No floor moves near the VIP's gate (a dancer down there holds their spot and clears room round them: the
        // line couldn't get to the rope), nor on the way in or out.
        if (vipUp) {
            const engine::vip::GateSpots gs = engine::vip::gateSpots(vipArea_);
            const bool way = std::find(mainOf.begin(), mainOf.end(), a) == mainOf.end() &&
                             std::find(vipOf.begin(), vipOf.end(), a) == vipOf.end();
            if (way || std::hypot(run.x() - gs.outX, run.z() - gs.outZ) < 1.6f ||
                std::hypot(run.x() - vipArea_.x1, run.z() - vipArea_.gateMid()) < 1.0f)
                dir.floorRoom = -1.0f;
        }
        if (*sp.role) {
            dir.role = sp.role;
            if (sp.other >= 0) dir.role += " " + liveDancers_[std::size_t(act[std::size_t(sp.other)])]->name();
            if (const std::string v = dancerVipState(run); v == "in") dir.role = "VIP, " + dir.role;
            else if (v == "waiting") dir.role = "waiting for the VIP, " + dir.role;
        }
        run.setHuman(float(danceHuman_));
        run.setHairMotion(float(danceHair_));
        run.setLongHair(danceLongHair_);
        run.choreographer().setMocap(float(danceMocap_));
        run.choreographer().tryMove(danceTry_);
        run.step(t, dt, m, energy * std::clamp(sp.effort, 0.3f, 1.0f), dir);
    }
    for (int k = 0; k < n; ++k)
        if (liveDancers_[std::size_t(k)]->leaving()) {
            liveDancers_[std::size_t(k)]->setHuman(float(danceHuman_));
            liveDancers_[std::size_t(k)]->setHairMotion(float(danceHair_));
            liveDancers_[std::size_t(k)]->setLongHair(danceLongHair_);
            if (liveDancers_[std::size_t(k)]->inStunt()) liveDancers_[std::size_t(k)]->setStunt({});
            liveDancers_[std::size_t(k)]->step(t, dt, m, energy);
        }
    stepVipBouncer(t, dt, m);
    stepBottleService(t, dt, m);
    stepCircusCast(t, dt, m);
    // (Servers come and go inside stepBottleService: the crowd as it is now.)
    std::erase_if(crowd, [&](const engine::DancerRun* r) {
        return r != vipBouncer_.get() && std::none_of(liveDancers_.begin(), liveDancers_.end(), [&](const auto& d) {
                   return d.get() == r;
               }) && r != bottleServer_[0].get() && r != bottleServer_[1].get();
    });
    for (auto& b : bottleServer_)
        if (b && std::find(crowd.begin(), crowd.end(), b.get()) == crowd.end()) crowd.push_back(b.get());
    engine::keepApart(crowd);
    engine::pushOutOf(crowd, floorThings, dt);
    confineVip(dt);
    // (The bouncer after the dancers, then the bottle service's servers: stage_.bodies[k] is still liveDancers_[k].)
    const int servers = (bottleServer_[0] ? 1 : 0) + (bottleServer_[1] ? 1 : 0);
    const int nb = n + (vipBouncer_ ? 1 : 0) + servers + int(circusCast_.size());
    if (int(stage_.bodies.size()) < nb) stage_.bodies.resize(std::size_t(nb));
    for (int k = 0; k < n; ++k) {
        auto& body = stage_.bodies[std::size_t(k)];
        body.parts.clear();
        liveDancers_[std::size_t(k)]->build(body);
    }
    if (vipBouncer_) {
        auto& body = stage_.bodies[std::size_t(n)];
        body.parts.clear();
        vipBouncer_->build(body);
        if (!body.parts.empty()) {
            vipHand_ = body.handsWorld[1];
            vipHandSet_ = true;
        }
    }
    {
        std::size_t k = std::size_t(n + (vipBouncer_ ? 1 : 0));
        const std::size_t first = k;
        for (auto& b : bottleServer_) {
            if (!b) continue;
            auto& body = stage_.bodies[k++];
            body.parts.clear();
            b->build(body);
        }
        bottleServersBuilt(first, dt);
        // (The circus cast after the servers.)
        const std::size_t firstCast = k;
        for (auto& [seed, run] : circusCast_) {
            auto& body = stage_.bodies[k++];
            body.parts.clear();
            run->build(body);
        }
        circusBuilt(firstCast);
    }
    stage_.bodyCount = nb;
    if (!opts_.dancerProbe.empty()) writeDancerProbe(t, m.beat);
    stepNameTags(dt);
    stage_.shadows = 1;
    stage_.beat = m.beat;
    stepFloorVibe(m);
}

// --dancer-probe (measurements: tools/dancer_probe). Rows, tab-separated:
//   A  t  x1 z0 front edgeX widenK gateA gateB shown   (the VIP area, when it changes)
//   D  t beat id vip walk ground anchored x z bodyX bodyZ facing  lx ly lz rx ry rz  size desc
// id 0 is the bouncer; ankles (l*, r*) are world (stage units; y up from the floor), from BodyOut::feet.
void Visualizer::writeDancerProbe(double t, double beat) {
    if (!probe_) {
        probe_ = std::fopen(opts_.dancerProbe.c_str(), "w");
        if (!probe_) {
            rlog("[reforce] --dancer-probe: can't write %s\n", opts_.dancerProbe.c_str());
            opts_.dancerProbe.clear();
            return;
        }
        probeArea_.x1 = 1e9f;
    }
    const auto& a = vipArea_;
    const float shown = vipRopes_.shown();
    if (a.x1 != probeArea_.x1 || a.z0 != probeArea_.z0 || a.edgeX != probeArea_.edgeX || a.gateA != probeArea_.gateA ||
        a.front != probeArea_.front) {
        std::fprintf(probe_, "A\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.3f\n", t, a.x1, a.z0, a.front,
                     a.edgeX, a.widenK, a.gateA, a.gateB, shown);
        probeArea_ = a;
    }
    auto row = [&](const engine::DancerRun& d, std::uint32_t id, const engine::dance::BodyOut& body, const char* vip) {
        if (body.parts.empty()) return;
        std::string desc = d.describe(beat);
        for (char& c : desc)
            if (c == '\t' || c == '\n') c = ' ';
        std::fprintf(probe_,
                     "D\t%.4f\t%.4f\t%u\t%s\t%.3f\t%.3f\t%.3f\t%.4f\t%.4f\t%.4f\t%.4f\t%.3f\t%.4f\t%.4f\t%.4f\t%.4f\t"
                     "%.4f\t%.4f\t%.4f\t%s\n",
                     t, beat, id, *vip ? vip : "-", d.walking(), d.poseNow().ground, d.anchored(), d.x(), d.z(),
                     d.bodyX(), d.bodyZ(), d.facing(), body.feet[0].x, body.feet[0].y, body.feet[0].z, body.feet[1].x,
                     body.feet[1].y, body.feet[1].z, body.size, desc.c_str());
    };
    const std::size_t n = liveDancers_.size();
    for (std::size_t k = 0; k < n && k < stage_.bodies.size(); ++k) {
        const auto& d = *liveDancers_[k];
        if (d.leaving()) continue;
        const std::string vip = dancerVipState(d);
        row(d, d.seed(), stage_.bodies[k], vip.empty() ? "main" : vip.c_str());
    }
    if (vipBouncer_ && stage_.bodies.size() > n) row(*vipBouncer_, 0, stage_.bodies[n], "bouncer");
    std::fflush(probe_);
}

void Visualizer::stepFloorVibe(const engine::dance::MusicState& m) {
    // The floor's vibe holds for phrases and changes on phrase lines, breakdowns and drops (engine/FloorVibes).
    const engine::FloorVibe before = floorVibes_.view().vibe;
    const engine::FloorVibeView& v = floorVibes_.step(m.beat, m.bar, m.build, m.drop);
    if (v.vibe != before) rlog("[reforce] disco floor: %s (bar %.0f)\n", engine::floorVibeLabel(v.vibe), std::floor(m.bar));
    stage_.vibe = int(v.vibe);
    stage_.vibeFrom = int(v.from);
    stage_.vibeFade = v.fade;
    stage_.vibeSeed = v.seed;
    stage_.vibeFromSeed = v.fromSeed;
    stage_.floorLights = float(danceFloorLights_);
}

void Visualizer::stepNameTags(double dt) {
    // After the bodies are built: stage_.bodies[k] is liveDancers_[k].
    for (NameTag& g : nameTags_) g.seen = false;
    // Bubbles end after kBubbleSeconds, or with their dancer.
    const double now = std::max(0.0, lastDanceT_);
    guestBubbles_.erase(std::remove_if(guestBubbles_.begin(), guestBubbles_.end(),
                                       [&](const GuestBubble& b) {
                                           return now - b.start > kBubbleSeconds ||
                                                  std::none_of(liveDancers_.begin(), liveDancers_.end(),
                                                               [&](const auto& d) { return d.get() == b.run; });
                                       }),
                        guestBubbles_.end());
    {
        for (std::size_t k = 0; k < liveDancers_.size(); ++k) {
            const engine::DancerRun& d = *liveDancers_[k];
            // Name tags (Peter, 2026-11-21): stream guests always (their file sets Name), generated dancers never
            // (unless --name-tags: every dancer, for trying things).
            const std::string& text = d.spec().tag.empty() && opts_.nameTagsAll ? d.name() : d.spec().tag;
            auto bub = std::find_if(guestBubbles_.begin(), guestBubbles_.end(), [&](const GuestBubble& b) { return b.run == &d; });
            if (text.empty() && bub == guestBubbles_.end()) continue;
            auto it = std::find_if(nameTags_.begin(), nameTags_.end(), [&](const NameTag& g) { return g.run == &d; });
            if (it == nameTags_.end()) {
                NameTag g;
                g.run = &d;
                nameTags_.push_back(g);
                it = nameTags_.end() - 1;
            }
            NameTag& g = *it;
            g.seen = true;
            g.text = text;
            g.bubble = bub != guestBubbles_.end() ? bub->text : std::string();
            g.bubbleAge = bub != guestBubbles_.end() ? now - bub->start : 0.0;
            g.scale = d.scale();
            g.fade = 1;
            // Carrying a child on their head: their tag gives way to the child's (it would sit on the child).
            for (const DanceRide& r : rides_)
                if (r.carrier == d.seed() && r.start > 0) {
                    const float up = float(std::clamp((stage_.beat - r.start) / 1.5, 0.0, 1.0));
                    const float down = float(std::clamp((stage_.beat - r.end) / 1.5, 0.0, 1.0));
                    g.fade = 1 - std::min(up, 1 - down);
                }
            const engine::dance::BodyOut& body = stage_.bodies[k];
            // Not built this step (size 0: the first step of the entrance, the last of the exit): the slot still holds
            // whoever used it before, so its head says nothing about this dancer (Peter 2026-11-27: a guest's tag
            // stuck at the top of the screen, from another dancer's head divided by the 0.05 size floor below).
            if (body.parts.empty()) continue;
            // Just above the top of the head, hair or hat, at the dancer's full size (the pop scales the tag).
            const float k1 = std::max(d.scale(), 0.05f);
            float top = (body.headTop - body.rootFloor.y) / k1 + 0.07f;
            if (!std::isfinite(top)) continue;
            // In floor work the head goes down to the floor: the tag stays at least at about half the guest's
            // standing height (the highest it has been at full size: the pop in and out only scale the tag).
            if (d.scale() >= 0.9f && !d.leaving()) g.standTop = std::max(g.standTop, top);
            top = std::max(top, 0.55f * g.standTop);
            if (!g.placed) g.headY = top;
            g.headY += (top - g.headY) * float(1.0 - std::exp(-dt / 0.6));
            g.x = body.rootFloor.x;
            g.z = body.rootFloor.z;
            g.y = body.rootFloor.y + g.headY * std::min(k1, 1.0f);
            g.placed = true;
        }
    }
    nameTags_.erase(std::remove_if(nameTags_.begin(), nameTags_.end(), [](const NameTag& g) { return !g.seen; }),
                    nameTags_.end());
}

void Visualizer::encodeNameTags(MTL::CommandBuffer* cmd, MTL::Texture* output) {
    if (!tags_ || !output) return;
    const double now = sync::DeckFeed::now();
    const double dt = tagsLastT_ < 0 ? 0 : std::clamp(now - tagsLastT_, 0.0, 0.25);
    tagsLastT_ = now;
    const double W = double(output->width()), H = double(output->height());
    const double s = H / 1080.0;
    // One text slot per name: a name keeps its slot while it is on stage (laid out once).
    std::vector<int> slotOf(nameTags_.size(), -1);
    std::vector<bool> used(std::size_t(tags_->slots()), false);
    for (std::size_t i = 0; i < nameTags_.size(); ++i)
        for (int sl = 0; sl < tags_->slots() && !nameTags_[i].text.empty(); ++sl)
            if (!used[std::size_t(sl)] && tagSlotText_[std::size_t(sl)] == nameTags_[i].text) {
                slotOf[i] = sl;
                used[std::size_t(sl)] = true;
                break;
            }
    for (std::size_t i = 0; i < nameTags_.size(); ++i) {
        if (slotOf[i] >= 0 || nameTags_[i].text.empty()) continue;
        for (int sl = 0; sl < tags_->slots(); ++sl)
            if (!used[std::size_t(sl)]) {
                slotOf[i] = sl;
                used[std::size_t(sl)] = true;
                break;
            }
    }
    std::vector<render::TextOverlay::Draw> draws;
    std::vector<double> topOf(nameTags_.size(), -1);  // where each bubble's tail ends: the top of the tag (or the head)
    for (std::size_t i = 0; i < nameTags_.size(); ++i) {
        const NameTag& g = nameTags_[i];
        const int sl = slotOf[i];
        if (g.scale <= 0.02f) continue;
        const engine::dance::V3 head = engine::projectStage(stage_.cam, {g.x, g.y, g.z});
        if (std::isfinite(head.y)) topOf[i] = head.y * H;
        if (sl < 0) continue;
        {
            // A little smaller when the camera has pulled back for a crowd, in whole pixels: set() is a no-op while
            // the text and size stay the same, so a tag is laid out again only when either changes.
            render::TextBlockSpec spec;
            spec.lines = {{g.text, std::round(34 * s * (0.6 + 0.4 * stage_.zoom)), true, 0, 0}};
            spec.maxWidth = 420 * s;
            tags_->set(sl, spec);
            tagSlotText_[std::size_t(sl)] = g.text;
        }
        const double w = tags_->width(sl), h = tags_->height(sl);
        if (w <= 0) continue;  // still being laid out
        const engine::dance::V3 p = engine::projectStage(stage_.cam, {g.x, g.y, g.z});
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) continue;
        render::TextOverlay::Draw d;
        d.slot = sl;
        d.x = p.x * W - w / 2;
        d.y = std::max(4 * s, p.y * H - h);
        d.scale = std::clamp(double(g.scale), 0.0, 1.2);
        d.opacity = std::clamp(double(g.scale) * 1.5, 0.0, 1.0) * std::clamp(double(g.fade), 0.0, 1.0) * stage_.opacity;
        if (d.opacity > 0.004) draws.push_back(d);
        topOf[i] = d.y;
    }
    // Always a soft dark shadow behind the white letters (strongest over bright pictures).
    render::TextOverlay::Shadow shadow;
    shadow.strength = 0.9;
    shadow.from = 0.0;
    tags_->encode(cmd, output, draws.data(), int(draws.size()), shadow, dt);

    // Speech bubbles, above the tags: one slot per message text while it shows.
    if (!bubbles_) return;
    std::vector<int> bslot(nameTags_.size(), -1);
    std::vector<bool> bused(std::size_t(bubbles_->slots()), false);
    for (int pass = 0; pass < 2; ++pass)
        for (std::size_t i = 0; i < nameTags_.size(); ++i) {
            if (nameTags_[i].bubble.empty() || bslot[i] >= 0) continue;
            for (int sl = 0; sl < bubbles_->slots(); ++sl)
                if (!bused[std::size_t(sl)] && (pass == 1 || bubbleSlotText_[std::size_t(sl)] == nameTags_[i].bubble)) {
                    bslot[i] = sl;
                    bused[std::size_t(sl)] = true;
                    break;
                }
        }
    std::vector<render::TextOverlay::Draw> bdraws;
    for (std::size_t i = 0; i < nameTags_.size(); ++i) {
        const NameTag& g = nameTags_[i];
        const int sl = bslot[i];
        if (sl < 0 || topOf[i] < 0 || g.scale <= 0.02f) continue;
        render::TextBlockSpec spec;
        spec.lines = {{g.bubble, std::round(30 * s * (0.6 + 0.4 * stage_.zoom)), true, 0, 0}};
        spec.maxWidth = std::round(380 * s);
        spec.bubble = true;
        bubbles_->set(sl, spec);
        bubbleSlotText_[std::size_t(sl)] = g.bubble;
        const double w = bubbles_->width(sl), h = bubbles_->height(sl);
        if (w <= 0) continue;
        const engine::dance::V3 head = engine::projectStage(stage_.cam, {g.x, g.y, g.z});
        if (!std::isfinite(head.x)) continue;
        const double age = g.bubbleAge;
        render::TextOverlay::Draw d;
        d.slot = sl;
        d.image = true;
        d.x = std::clamp(head.x * W - w / 2, 6 * s, std::max(6 * s, W - w - 6 * s));
        d.y = std::max(4 * s, topOf[i] - h - 2 * s);
        // Pops in (a little overshoot), fades out over the last second.
        const double in = std::clamp(age / 0.3, 0.0, 1.0);
        const double c1 = 1.70158, c3 = c1 + 1, k = in - 1;
        d.scale = std::clamp(double(g.scale), 0.0, 1.0) * (0.4 + 0.6 * (1 + c3 * k * k * k + c1 * k * k));
        d.opacity = std::min(std::clamp(age / 0.15, 0.0, 1.0), std::clamp(kBubbleSeconds - age, 0.0, 1.0)) *
                    std::clamp(double(g.scale) * 1.5, 0.0, 1.0) * stage_.opacity;
        bdraws.push_back(d);
    }
    render::TextOverlay::Shadow none;
    bubbles_->encode(cmd, output, bdraws.data(), int(bdraws.size()), none, dt);
}

namespace {
// The stage point at depth z that projects to screen (sx, sy) (0..1, y down): Newton on projectStage (exact for the
// stage's plain perspective camera after a step or two). False when the camera can't see that depth.
bool stageAt(const engine::StageCamera& cam, double sx, double sy, float z, float& x, float& y) {
    for (int it = 0; it < 4; ++it) {
        const engine::dance::V3 p = engine::projectStage(cam, {x, y, z});
        const engine::dance::V3 px = engine::projectStage(cam, {x + 0.01f, y, z});
        const engine::dance::V3 py = engine::projectStage(cam, {x, y + 0.01f, z});
        const double a = (px.x - p.x) / 0.01, b = (py.x - p.x) / 0.01, c = (px.y - p.y) / 0.01, d = (py.y - p.y) / 0.01;
        const double det = a * d - b * c;
        if (!std::isfinite(det) || std::fabs(det) < 1e-12) return false;
        const double ex = sx - p.x, ey = sy - p.y;
        x += float((d * ex - b * ey) / det);
        y += float((a * ey - c * ex) / det);
    }
    return std::isfinite(x) && std::isfinite(y);
}
}  // namespace

bool Visualizer::heartFromVip(const std::string& guestId, const engine::DancerRun* run) const {
    if (run && vipWanted(*run)) return true;
    if (guestId.empty()) return false;
    auto s = guestSocial_.find(guestId);
    return s != guestSocial_.end() && s->second.vip;
}

void Visualizer::stepGuestHearts(double t) {
    heartWorld_.clear();
    if (heartQueue_.empty() && !guestHearts_ && !guestGems_) return;
    const double A = double(opts_.width) / double(std::max(1u, unsigned(opts_.height)));
    const engine::bubbles::Preset preset = engine::bubbles::guestHearts();  // (every setting and reaction)
    const engine::bubbles::Preset gemPreset = engine::bubbles::guestGems();
    // Where each comes from: just above its dancer, else the lower right corner (a little scattered). In the stage's
    // 3D space (Peter 2026-11-28: "in the same 3D space as the dancers"): a heart is its dancer's size on screen (one
    // at the back smaller, rising slower) and keeps that dancer's stage depth (Bubble::tag), so it goes behind the
    // dancers nearer the camera and in front of the others (colorize: two passes). From the corner: front of stage.
    // Due now: the first of a send at once, the others kHeartGap apart (their dancer looked up again when they blow:
    // gone from the stage by then, from the corner).
    struct Due {
        const engine::DancerRun* run;  // its dancer
        bool first, vip, gem;          // the first of its send; a VIP's; a gem
    };
    std::vector<Due> due;
    for (HeartDue& h : heartQueue_) {
        if (h.at < 0) h.at = t + h.nth * kHeartGap;
        if (h.at > t) continue;
        const bool here = h.run && std::any_of(liveDancers_.begin(), liveDancers_.end(),
                                               [&](const auto& d) { return d.get() == h.run; });
        due.push_back({here ? h.run : nullptr, h.nth == 0, h.vip, h.gem});
    }
    heartQueue_.erase(std::remove_if(heartQueue_.begin(), heartQueue_.end(), [&](const HeartDue& h) { return h.at <= t; }),
                      heartQueue_.end());
    for (const auto& [run, first, vip, gem] : due) {
        ++heartCount_;
        const double j = std::fmod(double(heartCount_) * 0.618034, 1.0);
        double x = A * (0.84 + 0.1 * j), y = 1.06;
        double depth = engine::kFloorZMax + 0.1, size = 1.15;  // (size: the dancer's height on screen over .42)
        // Just above the dancer's head (every dancer, tagged or not: Peter 2026-11-28, generated dancers have no tag),
        // above the name tag when there is one.
        for (std::size_t k = 0; run && k < liveDancers_.size() && k < stage_.bodies.size(); ++k) {
            if (liveDancers_[k].get() != run) continue;
            const engine::dance::BodyOut& body = stage_.bodies[k];
            if (body.parts.empty()) break;
            const bool tagged = std::any_of(nameTags_.begin(), nameTags_.end(),
                                            [&](const NameTag& g) { return g.run == run && g.placed && !g.text.empty(); });
            const engine::dance::V3 p = engine::projectStage(
                stage_.cam, {body.rootFloor.x, body.headTop + (tagged ? 0.22f : 0.08f), body.rootFloor.z});
            const engine::dance::V3 head = engine::projectStage(stage_.cam, {body.rootFloor.x, body.headTop, body.rootFloor.z});
            const engine::dance::V3 foot = engine::projectStage(stage_.cam, body.rootFloor);
            if (std::isfinite(p.x) && std::isfinite(p.y)) {
                x = std::clamp(p.x * A, 0.05, A - 0.05);
                y = std::clamp(p.y - 0.03, 0.05, 1.0);
                depth = body.rootFloor.z;
                if (std::isfinite(head.y) && std::isfinite(foot.y) && foot.y > head.y)
                    size = std::clamp((foot.y - head.y) / 0.42, 0.25, 2.0);
            }
            break;
        }
        const double r = (38.0 + 14.0 * j) / 1080.0 * size;
        const double vx = (j - 0.5) * 0.1 * size, vy = -(0.1 + 0.05 * j) * size;
        std::uint32_t id = 0;
        if (gem) {
            // A small ruby heart; a VIP's a diamond heart (Peter 2026-12-05).
            if (!guestGems_) guestGems_ = std::make_shared<engine::bubbles::Sim>(gemPreset.settings, A, t);
            id = guestGems_->blowGem(x, y, r * kGemScale, vx, vy, engine::bubbles::Cut::Heart,
                                     vip ? engine::bubbles::Gem::Diamond : engine::bubbles::Gem::Ruby, depth);
        } else {
            if (!guestHearts_) guestHearts_ = std::make_shared<engine::bubbles::Sim>(preset.settings, A, t);
            id = guestHearts_->blowHeart(x, y, r, vx, vy, depth);
        }
        // The drone turns to look (droneheart): at the newest send from someone on stage (its first heart), and them.
        if (droneHearts_ && first && run && id && drone_.active() && drone_.phase() != engine::drone::Drone::Phase::Leaving) {
            droneGlanceRun_ = run;
            droneGlanceHeart_ = id;
            droneGlanceGem_ = gem;
            droneGlancePrism_ = false;
            drone_.glance();
            rlog("[reforce] drone: a look at %s (%s)\n", run->name().c_str(), gem ? "gem" : "heart");
        }
    }
    const scene::SyncInput s = syncInput();
    engine::bubbles::Clock k;
    k.on = s.on > 0.5;
    k.beat = s.beat;
    k.bar = s.bar;
    k.phrase = s.phrase;
    k.build = s.build;
    k.drop = s.drop;
    if (guestHearts_) guestHearts_->step(t, preset.controls, k);
    if (guestGems_) guestGems_->step(t, gemPreset.controls, k);
    // Towards the camera (a heart blown to the audience): each half's place on stage at its depth, a little nearer,
    // back on screen at its new size; and a soft shadow on the floor under each heart (a gem's fading with it).
    auto onStage = [&](engine::bubbles::Sim& sim, bool gems) {
        const double dt = sim.lastDt();
        std::vector<std::array<double, 5>> moves;  // id, x, y, r, z
        std::vector<std::uint32_t> rigPops;
        std::vector<std::array<double, 3>> rigSteers;  // id, dvx, dvy
        const std::size_t first = heartWorld_.size();
        for (const engine::bubbles::Bubble& b : sim.bubbles()) {
            const float z0 = float(std::clamp(b.tag, -5.0, double(kHeartFront)));
            float xw = 0.0f, yw = 1.0f;
            if (!stageAt(stage_.cam, b.x / A, b.y, z0, xw, yw)) continue;
            // The lighting rig (Peter 2026-12-11): a heart (soap bubbles) touching it pops, both halves. A gem (a stone,
            // it never pops) glides round it (Peter: "The bouncing of the ruby hearts off the truss is unnatural...maybe
            // they can more gently maintain their same speed but just in a way that doesn't intersect?"; it was pushed
            // out and its rise stopped each frame): from kGemSteer before the surface its velocity (the sim's, in
            // stage units, and its drift towards the camera) turns along the surface, its speed kept, more the nearer
            // it is; heading straight in, it turns towards the camera (the way round a chord that a heart already
            // drifts). Pushed out only as a last resort.
            const double rw0 = engine::bubbles::Sim::drawnRadius(b) /
                               (std::max(1e-6, double(engine::projectStage(stage_.cam, {xw + 0.1f, yw, z0}).x -
                                                      engine::projectStage(stage_.cam, {xw, yw, z0}).x)) * A * 10.0);
            float vz = float(kHeartToward);
            constexpr float kGemSteer = 0.18f;  // stage units past its radius
            if (b.pop < 0 && rigCollider_.near({xw, yw, z0}, float(rw0) + kGemSteer)) {
                engine::dance::V3 n;
                const float d = rigCollider_.distance({xw, yw, z0}, n, float(rw0) + kGemSteer + 0.02f);
                if (d < float(rw0) + kGemSteer) {
                    if (!gems) {
                        if (d < float(rw0)) {
                            rigPops.push_back(b.id);
                            if (b.mate) rigPops.push_back(b.mate);
                            continue;
                        }
                    } else {
                        // Sim units (frame heights, y down) per stage unit here.
                        const double su = std::max(1e-6, double(engine::projectStage(stage_.cam, {xw + 0.1f, yw, z0}).x -
                                                               engine::projectStage(stage_.cam, {xw, yw, z0}).x)) *
                                          A * 10.0;
                        const engine::dance::V3 v{float(b.vx / su), float(-b.vy / su), vz};
                        const float speed = engine::dance::length(v);
                        const float into = engine::dance::dot(v, n);
                        if (into < 0.0f && speed > 1e-5f) {
                            engine::dance::V3 tng = v - n * into;
                            // Heading straight in: round it towards the camera.
                            const engine::dance::V3 front = engine::dance::V3{0, 0, 1} - n * n.z;
                            if (engine::dance::length(tng) < 0.3f * speed) tng = tng + front * (0.3f * speed);
                            const engine::dance::V3 along = engine::dance::normalize(tng, front) * speed;
                            const float k = std::clamp(1.0f - (d - float(rw0)) / kGemSteer, 0.0f, 1.0f);
                            const float w = k * k * (3.0f - 2.0f * k);  // (eased in from kGemSteer away)
                            const engine::dance::V3 out = engine::dance::normalize(v + (along - v) * w, along) * speed;
                            rigSteers.push_back({double(b.id), double(out.x) * su - b.vx, double(-out.y) * su - b.vy});
                            vz = out.z;
                        }
                        if (d < float(rw0)) {  // (the last resort)
                            xw += n.x * (float(rw0) - d);
                            yw += n.y * (float(rw0) - d);
                        }
                    }
                }
            }
            const float z1 = std::min(kHeartFront, z0 + vz * float(dt));
            auto widthAt = [&](float z) {
                return engine::projectStage(stage_.cam, {xw + 0.1f, yw, z}).x - engine::projectStage(stage_.cam, {xw, yw, z}).x;
            };
            const double w0 = widthAt(z0), w1 = widthAt(z1);
            const engine::dance::V3 p1 = engine::projectStage(stage_.cam, {xw, yw, z1});
            if (!(w0 > 1e-6) || !std::isfinite(w1) || !std::isfinite(p1.x) || !std::isfinite(p1.y)) continue;
            moves.push_back({double(b.id), p1.x * A, p1.y, b.r * w1 / w0, double(z1)});
            const double rw = engine::bubbles::Sim::drawnRadius(b) / (w0 * A * 10.0);  // world units
            // Where the heart is on stage (both halves averaged), for the drone.
            {
                const std::uint32_t key = b.mate ? std::min(b.id, b.mate) : b.id;
                auto hw = std::find_if(heartWorld_.begin() + std::ptrdiff_t(first), heartWorld_.end(),
                                       [&](const HeartWorld& h) { return h.id == key; });
                if (hw == heartWorld_.end())
                    hw = heartWorld_.insert(heartWorld_.end(), HeartWorld{key, {0, 0, 0}, 0.0f, 0, gems});
                hw->c = hw->c + engine::dance::V3{xw, yw, z0};
                hw->r += float(rw);
                ++hw->halves;
            }
            // One shadow per heart (the half with the lower id, nudged towards the other), fainter and wider higher up.
            if (b.pop < 0 && (b.mate == 0 || b.id < b.mate)) {
                const float h = std::max(0.0f, yw);
                const float shown = gems ? float(sim.gemShown(b) * std::clamp(b.grow, 0.0, 1.0)) : 1.0f;
                stage_.extraShadows.push_back({xw + float(b.mate ? 0.5 * rw : 0.0), z0, float(1.4 * rw + 0.08 * h),
                                               0.6f * shown * std::clamp(1.0f - h / 6.0f, 0.0f, 1.0f)});
            }
        }
        for (const auto& m : moves) sim.reposition(std::uint32_t(m[0]), m[1], m[2], m[3], m[4]);
        for (std::uint32_t id : rigPops) sim.popNow(id);
        for (const auto& st : rigSteers) sim.nudge(std::uint32_t(st[0]), st[1], st[2]);
    };
    if (guestHearts_) onStage(*guestHearts_, false);
    if (guestGems_) onStage(*guestGems_, true);
    for (HeartWorld& h : heartWorld_) {
        h.c = h.c * (1.0f / float(h.halves));
        h.r /= float(h.halves);
    }
    // Behind or in front of the dancers: a heart goes behind (drawn before the stage) when a dancer nearer the camera
    // covers it on screen; both halves of a heart go together.
    heartsShow_ = soap_ && guestHearts_ && !(guestHearts_->bubbles().empty() && guestHearts_->droplets().empty());
    gemsShow_ = soap_ && guestGems_ && !guestGems_->bubbles().empty();
    const auto col = engine::colorAt(palette_, lut_, 0.8f);
    if (heartsShow_) {
        stageDistances(*guestHearts_, heartsAt_);
        heartsLook_ = {};
        heartsLook_.tint = 0.15f;
        for (int i = 0; i < 3; ++i) heartsLook_.tintColor[i] = col[std::size_t(i)];
        heartsLook_.opacity = stage_.opacity;  // they fade with Hide dancers, as the machine's bubbles do (Peter 2026-12-01)
    }
    if (gemsShow_) {
        stageDistances(*guestGems_, gemsAt_);
        // The stones keep their own color (a touch of the ColorMap in the light and the stone), and fade with Hide
        // dancers like the hearts.
        gemsLook_ = {};
        gemsLook_.tint = 0.08f;
        for (int i = 0; i < 3; ++i) gemsLook_.tintColor[i] = col[std::size_t(i)];
        gemsLook_.opacity = stage_.opacity;
    }
}

engine::StageCamera Visualizer::crowdCamera(double aspect, float zoom) const {
    return engine::stageCamera(aspect, danceHeight_ * zoom,
                               engine::kFloorZMin - (1.0f / zoom - 1.0f) * (engine::kFloorZMax - engine::kFloorZMin),
                               0.29 + 0.6 * (1.0 - zoom));
}

engine::party::Stage Visualizer::floorStage() const {
    engine::party::Stage st;
    st.halfWidth = float(stageLayout_.halfWidth);
    st.eyeZ = stageLayout_.eye.z;
    st.zBack = stageLayout_.floorBack;
    st.zFront = engine::kFloorZMax;
    // The frame's top edge over the middle of the floor and over the wall: drops start just above it.
    float cx = 0.0f, cy = 1.0f;
    if (stageAt(stageLayout_, 0.5, 0.0, 0.0f, cx, cy)) st.ceiling = std::clamp(cy, 0.8f, 6.0f);
    st.wallZ = -2.0f;  // DancerPipeline's wall of visuals
    cx = 0.0f;
    float wy = st.ceiling;
    st.ceilingWall = stageAt(stageLayout_, 0.5, 0.0, st.wallZ, cx, wy) ? std::clamp(wy, st.ceiling, 12.0f) : st.ceiling;
    // The floor that shows (Peter 2026-11-30: "cover the entire dance floor"): to where the frame's bottom edge meets
    // it (the bottom edge's height grows towards the camera: bisected), as wide as the disco floor's opaque part.
    {
        float lo = st.wallZ, hi = std::min(2.0f, stageLayout_.eye.z - 0.5f);
        for (int it = 0; it < 20; ++it) {
            const float mid = 0.5f * (lo + hi);
            float x = 0.0f, y = 0.0f;
            if (!stageAt(stageLayout_, 0.5, 1.0, mid, x, y)) break;
            (y < 0.0f ? lo : hi) = mid;
        }
        st.floorFront = std::clamp(0.5f * (lo + hi), engine::kFloorZMax, 1.8f);
    }
    st.floorHalfWidth = float(stageLayout_.halfWidth) * 1.3f;  // (floor_fs: opaque to 1.3, gone by 1.55)
    // As wide as it gets: the camera pulled back all the way for a crowd (kCrowdZoomMin): the snow is laid out for it.
    st.floorHalfWidthMax = float(crowdCamera(double(opts_.width) / double(opts_.height), kCrowdZoomMin).halfWidth) * 1.3f;
    st.wide = drone_.active();  // (the drone sees the whole floor: snow falls over all of it)
    return st;
}

void Visualizer::stepParty(double t) {
    if (!party_) return;
    const double dt = partyT_ < 0 ? 1.0 / 60.0 : t - partyT_;
    partyT_ = t;
    const engine::party::Stage st = floorStage();
    party_->setRig(rigCollider_.empty() ? nullptr : &rigCollider_);
    party_->step(dt, st, stage_.bodies.data(), std::min<int>(stage_.bodyCount, int(stage_.bodies.size())));
    party_->parts(stage_.props);
    party_->shadows(stage_.extraShadows);
}

void Visualizer::stepSnow(double t, const audio::AudioFrame* audio) {
    // The music's loudness: over about a second against over about half a minute (no audio: as usual).
    {
        const double dt = snowT_ < 0 ? 1.0 / 60.0 : std::clamp(t - snowT_, 0.0, 0.25);
        const double rms = audio ? double(audio->rms) : 0.0;
        snowLoud_ += (rms - snowLoud_) * std::min(1.0, dt / 1.0);
        snowSlow_ += (rms - snowSlow_) * std::min(1.0, dt / 30.0);
    }
    if (snowPref_ && stageUp() && !snow_) snow_ = std::make_unique<engine::snow::Snow>(0x736e6f77ull);
    if (!snow_) {
        stage_.snowShow = 0;
        return;
    }
    const double dt = snowT_ < 0 ? 1.0 / 60.0 : t - snowT_;
    snowT_ = t;
    snow_->set(snowPref_ && stageUp());
    snow_->setRate(snowRate_ == "light" ? 0.5f : snowRate_ == "heavy" ? 1.8f : 1.0f);
    snow_->setDeep(snowDepth_ == "deep");
    snow_->setEnergy(snowSlow_ > 1e-4 ? float(std::clamp(0.5 * snowLoud_ / snowSlow_, 0.0, 1.0)) : 0.5f);
    const int nb = std::min<int>(stage_.bodyCount, int(stage_.bodies.size()));
    snowIds_.resize(std::size_t(std::max(nb, 0)));
    for (int k = 0; k < nb; ++k)  // (bodies[k] is liveDancers_[k], then the bouncer and the servers)
        snowIds_[std::size_t(k)] = k < int(liveDancers_.size()) ? std::uint64_t(liveDancers_[std::size_t(k)]->seed())
                                                                : (0xb0d1e5ull << 20) + std::uint64_t(k);
    {  // The flat toons clear the snow they stand on (Peter 2026-12-19): where each card's drawing touches the floor
       // (its feet, the piano's legs, the bass's endpin). (stage_.flats: as of the last step; stepToonFlats comes after.)
        std::vector<std::array<float, 4>> standing;
        for (const auto& f : stage_.flats)
            if (f.alpha > 0.5f && f.footR > f.footL && !f.moving)  // (stepping aside: no trail through the snow)
                standing.push_back({f.feet.x + 0.5f * (f.footL + f.footR), f.feet.z,
                                    std::max(0.0f, 0.5f * (f.footR - f.footL) - 0.05f), 0.07f});
        snow_->setStanding(std::move(standing));
    }
    snow_->step(dt, floorStage(), stage_.bodies.data(), nb, &stage_.props, snowIds_.data());
    // (Snow settled on the dancers isn't drawn: Peter 2026-12-19, "I don't like the snow collecting on the dancers, let's
    // stop doing that". Nor on the balloons: "Stop collecting snow on balloons"; any there melts off.)
    if (party_) {
        party_->setSnow(-0.5f);
        // (Deep: the balloons rest on top of the snow, next step.)
        if (snow_->deep()) party_->setGround([this](float x, float z) { return snow_ ? snow_->groundAt(x, z) : 0.0f; });
        else party_->setGround(nullptr);
    }
    // The low fog thins to about a third while snow lies on the floor (Peter 2026-12-19: it hid the footprints),
    // easing over a few seconds, and comes back as it melts or is cleared.
    {
        const float want = 1.0f - 0.67f * snow_->lying();
        snowFog_ += (want - snowFog_) * float(std::min(1.0, std::clamp(dt, 0.0, 0.25) / 2.5));
        stage_.fx.fogDensity *= snowFog_;
    }
    const auto& f = snow_->field();
    stage_.snowField.assign(f.begin(), f.end());
    stage_.snowArea = {snow_->x0(), snow_->x1(), snow_->z0(), snow_->z1()};
    stage_.snowShow = snow_->maxHeight() > 1e-4f ? 1.0f : 0.0f;
    stage_.snowDeep = snow_->deep() ? snow_->depthUnit() / engine::snow::kDepth : 0.0f;
    stage_.snowTime = float(std::fmod(t, 1000.0));
    snow_->sprites(stage_.snowSprites);
}

bool Visualizer::stageUp() const {
    // Someone on the floor: a dancer staying, or the flat toons out (Peter 2026-12-19: toons bring the floor, so all
    // the floor's controls work with them as with dancers).
    if (toonGang_.wanted()) return true;
    return std::any_of(liveDancers_.begin(), liveDancers_.end(), [](const auto& d) { return !d->leaving(); });
}

void Visualizer::stepStageFx(double t) {
    const double dt = fxT_ < 0 ? 1.0 / 60.0 : std::clamp(t - fxT_, 0.0, 0.25);
    fxT_ = t;
    // Nobody dancing for half a second (not just a swap): the floor's things go with the floor.
    if (stageUp()) {
        noStageSince_ = -1;
        stageGoneDone_ = false;
        if (fogPref_ && !fog_.wanted()) fog_.set(true);  // the saved Fog: in with the floor (Peter 2026-12-07)
    } else {
        if (noStageSince_ < 0) noStageSince_ = t;
        if (!stageGoneDone_ && t - noStageSince_ >= 0.5) {
            stageGoneDone_ = true;
            const bool any = ball_.wanted() || fog_.wanted() || (party_ && !party_->empty()) || lasers_.wanted() ||
                             sheets_.wanted() ||
                             bubbleMachine_ || sparks_.active() || pyro_.active() || drone_.wanted() || prism_.active() ||
                             rig_.running();
            ball_.set(false);
            drone_.clearAway();
            fog_.clearAway();
            if (party_) party_->clear();
            if (snow_ && snow_->active()) snow_->clear();
            lasers_.set(false);
            sheets_.set(false);
            laserByDrop_ = false;
            sheetByDrop_ = false;
            sparks_.clear();
            pyro_.clear();
            prism_.clear();
            rig_.clear();
            bubbleMachine_ = false;
            popMachineBubbles();
            if (any) rlog("[reforce] the dancers are gone: the floor's effects and party cleared away\n");
        }
    }
    render::StageFxView& fx = stage_.fx;
    fx.ballRadius = 0;
    fx.fogDensity = 0;
    fx.puffs.clear();
    fx.streaks.clear();
    fx.lights.clear();
    fx.sheets.clear();
    fx.flames.clear();
    fx.rigParts.clear();
    fx.rigBeams.clear();
    if (!rig_.active()) rigCollider_.clear();
    prismGem_ = {};
    if (!ball_.active() && !ball_.wanted() && !fog_.active() && !fog_.wanted() && !lasers_.active() && !sheets_.active() &&
        !sparks_.active() && !pyro_.active() && !prism_.active() && !rig_.active() && !dropLooks_ && !laserDrops_ &&
        !prismPref_) {
        fxDrop_ = 0;
        return;
    }
    // The beat (a gentle 110 BPM without a clock, as the dancers).
    const scene::SyncInput s = syncInput();
    const double beat = s.bpm > 0 ? s.beat : t * 110.0 / 60.0;
    const double bps = (s.bpm > 0 ? s.bpm : 110.0) / 60.0;
    engine::stagefx::Stage st;
    st.halfWidth = float(stageLayout_.halfWidth);
    st.eyeZ = stageLayout_.eye.z;
    st.wallZ = -2.0f;  // DancerPipeline's wall of visuals
    st.zFront = 2.0f;
    st.eyeY = stageLayout_.eye.y;
    // The frame's top edge over the ball's spot; the ball hangs a little under a fifth of the way down.
    float cx = 0.0f, cy = 3.0f;
    if (stageAt(stageLayout_, 0.5, 0.0, engine::stagefx::kBallZ, cx, cy)) st.ceiling = std::clamp(cy, 1.6f, 12.0f);
    cx = 0.0f;
    float hy = 2.5f;
    if (stageAt(stageLayout_, 0.5, 0.17, engine::stagefx::kBallZ, cx, hy)) st.hangY = std::clamp(hy, 1.4f, st.ceiling);

    if (s.drop > 0.9 && fxDrop_ < 0.5 && stageUp() && snow_ && snow_->wanted()) {
        snow_->gust(1.0f);  // the snow: a gust sweeps across and lifts the loose snow (engine/Snow)
        rlog("[reforce] on the drop: a gust through the snow\n");
    }
    // Each drop one of the ticked CO2 looks and, as often as dropflames says, one of the ticked flame looks on top
    // (Peter 2026-12-07): the drop is on a beat, so they fire at once.
    if (s.drop > 0.9 && fxDrop_ < 0.5 && stageUp()) {
        namespace sf = engine::stagefx;
        using sf::DropLook;
        dropLookNow_.clear();
        const int co2 = sf::pickDropLook(dropLooks_ & sf::kCo2DropLooks, dropCo2Look_, dropLookPicks_);
        if (co2 >= 0) {
            dropCo2Look_ = co2;
            fog_.fireCo2(DropLook(co2) == DropLook::Co2Chase);
            sparks_.fire(8.0);  // the chase too (2026-12-06)
            dropLookNow_ = sf::dropLookName(DropLook(co2));
        }
        // (Flames with the lighting rig down too: Peter 2026-12-11, "Flames and prism both allowed while the rig is
        // down", though the columns go up through its truss.)
        const std::uint32_t flameLooks = dropLooks_ & sf::kFlameDropLooks;
        dropFlamesLast_ = flameLooks && sf::dropFlamesFire(dropFlames_, dropFlamesLast_, dropLookPicks_);
        if (dropFlamesLast_) {
            const int f = sf::pickDropLook(flameLooks, dropFlameLook_, dropLookPicks_);
            dropFlameLook_ = f;
            const DropLook l = DropLook(f);
            pyro_.fire(l == DropLook::FlameChase  ? sf::PyroPattern::Chase
                       : l == DropLook::FlameWave ? sf::PyroPattern::Wave
                                                  : sf::PyroPattern::Shot);
            if (!dropLookNow_.empty()) dropLookNow_ += ',';
            dropLookNow_ += sf::dropLookName(l);
        }
        if (!dropLookNow_.empty()) rlog("[reforce] on the drop: %s\n", dropLookNow_.c_str());
        // The Lasers card's Prism (Peter 2026-12-06): every drop the diamond drops in, fires and goes back up.
        // (With the lighting rig down too: Peter 2026-12-11, "Flames and prism both allowed while the rig is down".)
        if (prismPref_ && !prism_.firing()) {
            prism_.fire();
            dronePrismGlance();
            rlog("[reforce] on the drop: the prism\n");
        }
        // Lasers on drops: on for kLaserDropBars from the drop in a random color (never the same twice running): the
        // beams, the sheets or both (never the same pick twice running either); lasers or sheets on by hand are left
        // alone.
        const bool beamsFree = laserByDrop_ || !lasers_.wanted(), sheetsFree = sheetByDrop_ || !sheets_.wanted();
        if (laserDrops_ && (beamsFree || sheetsFree)) {
            static const char* const kColors[] = {"green", "red", "blue", "cyan", "magenta", "rgb"};
            constexpr int n = int(sizeof kColors / sizeof *kColors);
            std::string pick;
            do {
                laserDropPicks_ = laserDropPicks_ * 1664525u + 1013904223u;
                pick = kColors[(laserDropPicks_ >> 16) % n];
            } while (pick == laserDropColor_);
            laserDropColor_ = pick;
            int kind;
            do {
                laserDropPicks_ = laserDropPicks_ * 1664525u + 1013904223u;
                kind = int((laserDropPicks_ >> 16) % 3u);
            } while (kind == laserDropKind_);
            if (!beamsFree) kind = 1;  // (the beams on by hand: the drop brings the sheets)
            if (!sheetsFree) kind = 0;
            laserDropKind_ = kind;
            laserDropUntil_ = beat + 4.0 * kLaserDropBars;
            // Each of the two: on for this run if picked and free; off (fading in the drop's color) if the last run had
            // it and this one does not.
            auto run = [&](engine::stagefx::LightShow& show, bool picked, bool free, bool& byDrop, bool& fade) {
                if (!free) return;
                if (picked) {
                    show.set(true);
                    byDrop = true;
                    fade = false;
                } else if (byDrop) {
                    show.set(false);
                    byDrop = false;
                    fade = true;
                }
            };
            run(lasers_, kind != 1, beamsFree, laserByDrop_, laserDropFade_);
            run(sheets_, kind != 0, sheetsFree, sheetByDrop_, sheetDropFade_);
            rlog("[reforce] lasers on the drop (%s, %s, %d bars)\n", kind == 0 ? "beams" : kind == 1 ? "sheets" : "both",
                 laserDropColor_.c_str(), kLaserDropBars);
        }
    }
    fxDrop_ = s.drop;
    laserDropBeat_ = beat;
    // Off at the end of their run, fading out in the drop's color.
    if (laserByDrop_ && beat >= laserDropUntil_) {
        laserByDrop_ = false;
        laserDropFade_ = true;
        lasers_.set(false);
        rlog("[reforce] lasers off: %d bars after the drop\n", kLaserDropBars);
    }
    if (sheetByDrop_ && beat >= laserDropUntil_) {
        sheetByDrop_ = false;
        sheetDropFade_ = true;
        sheets_.set(false);
        rlog("[reforce] laser sheets off: %d bars after the drop\n", kLaserDropBars);
    }

    ball_.step(dt, beat, bps, st);
    lasers_.step(dt, beat, s.drop);
    sheets_.step(dt, beat, s.drop);
    sparks_.step(dt, beat, bps, st);
    pyro_.step(dt, beat, bps, st);
    prism_.step(dt, beat, bps, s.bpm > 0 ? s.build : 0.0, st, ball_.active());
    if (!lasers_.active()) laserDropFade_ = false;
    if (!sheets_.active()) sheetDropFade_ = false;
    lasers_.streaks(st, laserByDrop_ || laserDropFade_ ? laserDropColor_ : laserColor_, fx.streaks);
    sheets_.sheets(st, sheetByDrop_ || sheetDropFade_ ? laserDropColor_ : laserColor_, fx.sheets, fx.streaks);
    sparks_.streaks(fx.streaks);
    sparks_.lights(fx.lights);
    pyro_.flames(fx.flames);
    pyro_.streaks(fx.streaks);
    pyro_.lights(fx.lights);
    if (prism_.active()) {
        prism_.streaks(st, fx.streaks);
        prism_.lights(fx.lights);
        prismGem_ = render::prismGemGpu(stage_.cam, prism_.gem(), double(opts_.width), double(opts_.height));
    }
    const int nb = std::min<int>(stage_.bodyCount, int(stage_.bodies.size()));
    fog_.step(dt, beat, bps, st, stage_.bodies.data(), nb);
    // The lighting rig: its beams may converge on a dancer's chest (the dancers alone, not the bouncer or servers).
    if (rig_.active()) {
        rigTargets_.clear();
        for (int b = 0; b < std::min(nb, int(liveDancers_.size())); ++b)
            rigTargets_.push_back(stage_.bodies[std::size_t(b)].headCenter - engine::dance::V3{0.0f, 0.3f, 0.0f});
        rig_.setColor(rigColor_, laserColor_);
        rig_.step(dt, beat, bps, s.drop, st, rigTargets_);
        rig_.parts(fx.rigParts);
        rig_.beams(fx.rigBeams);
        rig_.streaks(st, fx.streaks);
        rig_.lights(fx.lights);
        rig_.collider(rigCollider_);
    }

    if (ball_.active()) {
        ball_.parts(stage_.props);
        fx.ballCenter = ball_.center();
        fx.ballRadius = ball_.radius();
        const engine::dance::Frame& f = ball_.frame();
        fx.ballX = f.x;
        fx.ballY = f.y;
        fx.ballZ = f.z;
        fx.ballLight[0] = ball_.light(0);
        fx.ballLight[1] = ball_.light(1);
        const engine::stagefx::SpotColors sc =
            engine::stagefx::spotColors(ballColor_).value_or(*engine::stagefx::spotColors(engine::stagefx::kDefaultSpotColor));
        for (int k = 0; k < 2; ++k) {
            fx.ballColor[k] = sc.color[std::size_t(k)];
            fx.ballVisuals[k] = sc.visuals[std::size_t(k)];
        }
        // The floor's tiles step back while the spots are on (spots on a lit floor hardly show).
        stage_.floorLights = float(danceFloorLights_) * (1.0f - 0.55f * std::min(1.0f, fx.ballLight[0]));
    }
    // ... and while the rig hangs (its pools on the floor are the show).
    if (rig_.active())
        stage_.floorLights = std::min(stage_.floorLights, float(danceFloorLights_) * (1.0f - 0.45f * rig_.down()));
    if (fog_.active()) {
        fx.fogCover = fog_.cover();
        fx.fogDensity = fog_.density();
        fx.fogTime = float(fog_.time());
        fx.grid = fog_.cleared();
        fx.gridX0 = fog_.gridX0();
        fx.gridX1 = fog_.gridX1();
        fx.gridZ0 = fog_.gridZ0();
        fx.gridZ1 = fog_.gridZ1();
        // The CO2 smoke puffs.
        if (fog_.puffsActive()) {
            fx.puffs = fog_.puffs();
            fx.puffTime = float(std::fmod(fog_.puffTime(), 3600.0));
        }
    }
}

void Visualizer::stepDrone(double t) {
    const double dt = droneT_ < 0 ? 1.0 / 60.0 : std::clamp(t - droneT_, 0.0, 0.25);
    droneT_ = t;
    stage_.drone.clear();
    stage_.dronePictureLater = true;  // (colorize: over the stage's front layers)
    stage_.droneSwap = false;
    stage_.droneCam.feed = 0;
    if (!drone_.active()) {
        droneBustRun_ = droneGlanceRun_ = nullptr;
        droneGlanceHeart_ = 0;
        return;
    }
    const scene::SyncInput s = syncInput();
    const double beat = s.bpm > 0 ? s.beat : t * 110.0 / 60.0;
    const double bps = (s.bpm > 0 ? s.bpm : 110.0) / 60.0;
    const engine::StageCamera& cam = stageLayout_;
    engine::drone::Stage st;
    st.halfWidth = float(cam.halfWidth);
    st.eyeZ = cam.eye.z;
    st.wallZ = -2.0f;  // DancerPipeline's wall of visuals
    st.floorBack = cam.floorBack;
    st.floorFront = engine::kFloorZMax;
    float cx = 0.0f, cy = 3.0f;
    if (stageAt(cam, 0.5, 0.0, 0.0f, cx, cy)) st.ceiling = std::clamp(cy, 1.6f, 8.0f);
    if (ball_.active()) {
        st.ball = ball_.center();
        st.ballRadius = ball_.radius();
    }
    // The lighting rig (stepped before the drone: its collider is this frame's): never touched.
    if (!rigCollider_.empty()) st.rig = &rigCollider_;
    // The VIP sign's cables: kept clear of.
    {
        std::array<std::pair<float, float>, 2> xz;
        float bottom = 0;
        if (vipRopes_.active() && vipRopes_.signCables(xz, bottom))
            for (const auto& c : xz) st.cables.push_back({c.first, c.second, bottom});
    }
    // Its crowd is the dancers alone: the VIP bouncer is the body after them, and it never films the bouncer (Peter
    // 2026-12-09: "The drone should only focus specifically on dancers, not on the bouncer"). After him come the bottle
    // service's servers: it follows the one with the bottle from the moment they come out until they head back (Peter
    // 2026-12-09: "The drone should focus on the bottle service ladies when they come out").
    const int all = std::min(stage_.bodyCount, int(stage_.bodies.size()));
    const int nb = std::min(all, int(liveDancers_.size()));
    int serverAt = -1;
    if (bottleServer_[0] && !bottleServer_[0]->leaving() && bottles_.serving() &&
        bottles_.phase() != engine::vip::Serve::WalkOut) {
        const int k = nb + (vipBouncer_ ? 1 : 0);  // (server 0 is the first after the bouncer)
        if (k < all) serverAt = k;
    }
    // Who it films (stage_.bodies[k] is liveDancers_[k]): a dancer busting a move (dronebust: from a bar before it
    // starts to its end; the one it is on keeps it while busting), the sender of the last heart (droneheart).
    int follow = -1, glanceAt = -1;
    {
        using Phase = engine::dance::Choreographer::BustPhase;
        auto busting = [&](const engine::DancerRun& d) {
            double beats = 0;
            const Phase ph = d.bustPhase(beat, &beats);
            return ph == Phase::On || ((ph == Phase::Waiting || ph == Phase::Room) && beats >= 0 && beats <= 4.0);
        };
        const int n = std::min<int>(nb, int(liveDancers_.size()));
        for (int k = 0; k < n && droneBust_; ++k) {
            const engine::DancerRun& d = *liveDancers_[std::size_t(k)];
            if (d.leaving() || !busting(d)) continue;
            if (follow < 0 || &d == droneBustRun_) follow = k;
        }
        if (serverAt >= 0) follow = serverAt;  // (ahead of a bust: bottle service is the rarer sight)
        const engine::DancerRun* now = serverAt >= 0 ? bottleServer_[0].get()
                                       : follow >= 0 ? liveDancers_[std::size_t(follow)].get()
                                                     : nullptr;
        if (now != droneBustRun_) {
            if (now) rlog("[reforce] drone: following %s (%s)\n", now->name().c_str(), serverAt >= 0 ? "bottle service" : "bust a move");
            else rlog("[reforce] drone: back to its shots (done following)\n");
            droneBustRun_ = now;
        }
        if (droneGlanceRun_)
            for (int k = 0; k < n; ++k)
                if (liveDancers_[std::size_t(k)].get() == droneGlanceRun_ && !liveDancers_[std::size_t(k)]->leaving()) glanceAt = k;
    }
    // The heart it looks at, while it is still there (popped: the sender alone).
    const HeartWorld* glanceHeart = nullptr;
    for (const HeartWorld& h : heartWorld_)
        if (droneGlanceHeart_ && h.id == droneGlanceHeart_ && h.gem == droneGlanceGem_) glanceHeart = &h;
    if (droneGlancePrism_ && prism_.active()) {
        const engine::dance::V3 c = prism_.gem().center;
        drone_.aim(follow, -1, &c);
    } else {
        drone_.aim(follow, glanceAt, glanceHeart ? &glanceHeart->c : nullptr);
    }
    const engine::drone::Shot before = drone_.shot();
    const bool was = drone_.active();
    drone_.step(dt, beat, bps, st, stage_.bodies.data(), serverAt >= 0 ? serverAt + 1 : nb, nb);
    if (drone_.shot() != before) rlog("[reforce] drone: %s\n", engine::drone::shotName(drone_.shot()));
    if (!drone_.active()) {
        if (was) rlog("[reforce] drone landed (gone)\n");
        return;
    }
    drone_.parts(stage_.drone);
    const engine::dance::V3 p = drone_.position();
    // In the lighting rig's beams it lights up like the dancers (the renderer) and glints as a beam crosses it (Peter
    // 2026-12-11: the 3D space physically plausible). (Its own view leaves the dot out: too near its lens.)
    if (!stage_.fx.rigBeams.empty()) {
        engine::stagefx::Streak g;
        if (engine::stagefx::rigGlint(stage_.fx.rigBeams, p, 0.12f * engine::drone::kSize, cam.eye, g))
            stage_.fx.streaks.push_back(g);
    }
    // Its shadow, soft and faint from up there.
    stage_.extraShadows.push_back({p.x, p.z, 0.16f + 0.06f * p.y, 0.45f * std::clamp(1.0f - (p.y - 1.2f) / 2.6f, 0.0f, 1.0f)});
    // The downwash: the fog pushed away under it, the balloons and confetti blown about.
    const float w = drone_.wash();
    fog_.blow(p.x, p.z, 0.3f + 0.12f * p.y, w);
    if (party_) party_->blow(p, w, dt);
    // Its camera, and the room round the stage it sees: as wide as the disco floor reaches, its top over the frame's
    // top edge at the wall and the mirror ball's cable, its front behind the stage camera.
    const engine::drone::View v = drone_.view();
    render::DancerStage::DroneCam& dc = stage_.droneCam;
    dc.feed = drone_.feed();
    dc.eye = v.eye;
    dc.forward = v.forward;
    dc.up = v.up;
    dc.fovY = v.fovY;
    dc.roomHalfWidth = float(cam.halfWidth) * 1.6f;
    float wx = 0.0f, wy = 3.0f;
    if (!stageAt(cam, 0.5, 0.0, st.wallZ, wx, wy)) wy = st.ceiling;
    dc.roomTop = std::max(wy, st.ceiling) + 1.7f;
    dc.roomFront = cam.eye.z + 0.8f;
    dc.rec = std::fmod(t, 1.0) < 0.6;
    dc.time = t;
    // Swapped views: once its picture is fully in (a cut, as a director would), until it starts to leave.
    stage_.droneSwap = droneSwap_ && droneSoapFull_ && drone_.feed() >= 0.999f &&
                       drone_.phase() != engine::drone::Drone::Phase::Leaving;
}

namespace {
// Bubbles stuck together (a cluster's walls, a heart's halves) take their mean distance, so a pair near a dancer is
// hidden together instead of one going behind while the other stays (Peter 2026-12-01).
void shareClusterDistance(const engine::bubbles::Sim& sim, std::vector<std::array<float, 2>>& at) {
    const auto& bs = sim.bubbles();
    const std::size_t n = bs.size();
    if (at.size() != n) return;
    std::array<std::uint16_t, engine::bubbles::kMaxBubbles * 2> comp{};
    if (n > comp.size()) return;
    auto index = [&](std::uint32_t id) -> int {
        if (id == 0) return -1;
        for (std::size_t k = 0; k < n; ++k)
            if (bs[k].id == id) return int(k);
        return -1;
    };
    for (std::size_t i = 0; i < n; ++i) comp[i] = std::uint16_t(i);
    for (bool changed = true; changed;) {
        changed = false;
        for (std::size_t i = 0; i < n; ++i) {
            auto join = [&](std::uint32_t id) {
                const int j = index(id);
                if (j < 0 || !(at[std::size_t(j)][0] > 0.0f) || !(at[i][0] > 0.0f)) return;
                const std::uint16_t m = std::min(comp[i], comp[std::size_t(j)]);
                if (comp[i] != m || comp[std::size_t(j)] != m) {
                    comp[i] = comp[std::size_t(j)] = m;
                    changed = true;
                }
            };
            for (std::uint32_t id : bs[i].bond) join(id);
            join(bs[i].mate);
        }
    }
    for (std::size_t c = 0; c < n; ++c) {
        double sum = 0;
        int count = 0;
        for (std::size_t i = 0; i < n; ++i)
            if (comp[i] == c && at[i][0] > 0.0f) {
                sum += at[i][0];
                ++count;
            }
        if (count > 1)
            for (std::size_t i = 0; i < n; ++i)
                if (comp[i] == c && at[i][0] > 0.0f) at[i][0] = float(sum / count);
    }
}
}  // namespace

void Visualizer::stageDistances(const engine::bubbles::Sim& sim, std::vector<std::array<float, 2>>& at) const {
    const double A = double(opts_.width) / double(std::max(1u, unsigned(opts_.height)));
    const engine::StageCamera& cam = stage_.cam;
    const double D = std::max(1.0, double(cam.eye.z));
    const double halfTan = std::tan(cam.fovY * 3.14159265358979 / 360.0);
    const auto& bs = sim.bubbles();
    at.assign(bs.size(), {0.0f, 0.0f});
    for (std::size_t i = 0; i < bs.size(); ++i) {
        const engine::bubbles::Bubble& b = bs[i];
        const float z = float(b.tag);
        float xw = 0.0f, yw = 1.0f;
        if (!stageAt(cam, b.x / A, b.y, z, xw, yw)) continue;
        const double rw = engine::bubbles::Sim::drawnRadius(b) * 2.0 * halfTan * (D - z);
        const float d = engine::dance::length(engine::dance::V3{xw, yw, z} - cam.eye);
        if (std::isfinite(d) && d > 0.0f && std::isfinite(rw)) at[i] = {d, float(rw)};
    }
    shareClusterDistance(sim, at);
}

void Visualizer::popMachineBubbles() {
    if (!machineBubbles_) return;
    for (const auto& b : machineBubbles_->bubbles())
        if (b.pop < 0) machineBubbles_->popNow(b.id);
}

void Visualizer::soapOnStage(engine::bubbles::Sim& sim, bool stageUp, bool objects, std::vector<BubbleWorld>* world,
                             float opacity) {
    const double A = double(opts_.width) / double(std::max(1u, unsigned(opts_.height)));
    const engine::StageCamera& cam = stage_.cam;
    const double D = std::max(1.0, double(cam.eye.z));
    const double halfTan = std::tan(cam.fovY * 3.14159265358979 / 360.0);
    const bool ruby = sim.settings().kind == engine::bubbles::Kind::Ruby;
    const engine::bubbles::Source src = sim.settings().source;
    const bool puffs = objects && (src == engine::bubbles::Source::Wand || src == engine::bubbles::Source::Side ||
                                   src == engine::bubbles::Source::Sides);
    const bool fromFloor = objects && src == engine::bubbles::Source::Edge;
    const auto& bs = sim.bubbles();
    std::vector<std::array<double, 5>> moves;  // id, x, y, r, tag
    std::vector<std::uint32_t> pops;
    // 1. New bubbles (tag 0): on stage while it is up, each at a seeded depth over the floor where the dancers are and
    //    sized for it; a heart's halves together (the heart scaled about its middle). Objects' puffs from a wand share
    //    their bar's depth; from the bottom edge they come up off the floor at theirs (Peter 2026-12-01: "Do A").
    //    Off stage: flat (kFlatTag), and they stay so.
    for (const engine::bubbles::Bubble& b : bs) {
        if (b.tag != 0.0) continue;
        if (!stageUp) {
            moves.push_back({double(b.id), b.x, b.y, b.r, kFlatTag});
            continue;
        }
        const engine::bubbles::Bubble* mate = nullptr;
        if (b.mate)
            for (const engine::bubbles::Bubble& o : bs)
                if (o.id == b.mate) mate = &o;
        const std::uint32_t key = mate ? std::min(b.id, b.mate) : b.id;
        const double j = puffs ? std::fmod(double(b.bornLine / 16 + 1) * 0.618034 + double(sim.settings().seed % 97) * 0.1, 1.0)
                               : std::fmod(double(key) * 0.618034, 1.0);
        double z = double(cam.floorBack) + 0.1 + std::fabs(j) * (double(engine::kFloorZMax) + 0.25 - double(cam.floorBack));
        // The ruby heart: big, so always at the back, behind the dancers' back row and clear of the wall of visuals
        // (z -2; Peter 2026-12-01: "keep it big but always at the back").
        if (ruby) z = std::max(double(cam.floorBack) - 0.45, -1.55);
        if (z == 0.0) z = 0.001;
        const double scale = D / (D - z);
        double mx = b.x, my = b.y;  // the heart's middle (or the bubble)
        if (mate) {
            mx = 0.5 * (b.x + mate->x);
            my = 0.5 * (b.y + mate->y);
        }
        double nx = mx, ny = my;
        if (fromFloor) {
            float xw = 0.0f, yw = 1.0f;
            if (stageAt(cam, mx / A, 0.95, float(z), xw, yw)) {
                const double rw = engine::bubbles::Sim::drawnRadius(b) * scale * 2.0 * halfTan * (D - z);
                const engine::dance::V3 p = engine::projectStage(cam, {xw, float(rw * (mate ? 1.6 : 1.0) + 0.02), float(z)});
                if (std::isfinite(p.x) && std::isfinite(p.y)) {
                    nx = p.x * A;
                    ny = p.y;
                }
            }
        }
        moves.push_back({double(b.id), nx + (b.x - mx) * scale, ny + (b.y - my) * scale, b.r * scale, z});
    }
    // 2. On stage: where each is (for the drone's view), and the pops: on the floor (sinking), a dancer's hand, head or
    //    foot, the drone flown into; the drone's downwash pushes them down and out from under it (the cone Party::blow
    //    uses, as hard as it blows there: up to 5 stage units a second squared down, 4 out; Peter 2026-11-30). The ruby
    //    never pops.
    const bool drone = drone_.active() && drone_.flown() > 0.0;
    const engine::dance::V3 dp = drone_.position();
    const float wash = drone ? drone_.wash() : 0.0f;
    const double bdt = std::clamp(sim.lastDt(), 0.0, 0.25);
    std::vector<std::array<double, 3>> nudges;  // id, dvx, dvy
    for (const engine::bubbles::Bubble& b : bs) {
        if (b.tag == 0.0 || b.tag == kFlatTag) continue;
        const float z = float(b.tag);
        float xw = 0.0f, yw = 1.0f;
        if (!stageAt(cam, b.x / A, b.y, z, xw, yw)) continue;
        const double rw = engine::bubbles::Sim::drawnRadius(b) * 2.0 * halfTan * (D - z);
        if (world) world->push_back({b.id, {xw, yw, z}, float(rw)});
        // The lighting rig (Peter 2026-12-11): a soap bubble touching it pops; the ruby heart (which never pops) glides
        // round it, its speed kept, from kRubySteer before the surface (as the guests' gems; at its own depth, so
        // round it in the picture's plane: heading straight in, the way it already drifts sideways). Pushed out only
        // as a last resort.
        constexpr float kRubySteer = 0.18f;
        const float reach = ruby ? float(rw) + kRubySteer : float(rw);
        if (b.pop < 0 && rigCollider_.near({xw, yw, z}, reach)) {
            engine::dance::V3 n;
            const float d = rigCollider_.distance({xw, yw, z}, n, reach + 0.02f);
            if (!ruby && d < float(rw)) {
                pops.push_back(b.id);
                continue;
            }
            if (ruby && d < reach) {
                const double su = std::max(1e-6, double(engine::projectStage(cam, {xw + 0.1f, yw, z}).x -
                                                       engine::projectStage(cam, {xw, yw, z}).x)) *
                                  A * 10.0;
                const float vx = float(b.vx / su), vy = float(-b.vy / su);
                const float speed = std::hypot(vx, vy);
                const float nl = std::hypot(n.x, n.y);
                const float into = nl > 1e-4f ? (vx * n.x + vy * n.y) / nl : 0.0f;
                if (into < 0.0f && speed > 1e-5f) {
                    const float nx = n.x / nl, ny = n.y / nl;
                    float tx = vx - nx * into, ty = vy - ny * into;
                    if (std::hypot(tx, ty) < 0.3f * speed) {  // straight in: round it the way it drifts sideways
                        const float side = (vx * -ny + vy * nx) >= 0.0f ? 1.0f : -1.0f;
                        tx += -ny * side * 0.3f * speed;
                        ty += nx * side * 0.3f * speed;
                    }
                    const float tl = std::max(1e-6f, std::hypot(tx, ty));
                    const float ax = tx / tl * speed, ay = ty / tl * speed;
                    const float k = std::clamp(1.0f - (d - float(rw)) / kRubySteer, 0.0f, 1.0f);
                    const float w = k * k * (3.0f - 2.0f * k);
                    float ox = vx + (ax - vx) * w, oy = vy + (ay - vy) * w;
                    const float ol = std::max(1e-6f, std::hypot(ox, oy));
                    ox *= speed / ol;
                    oy *= speed / ol;
                    nudges.push_back({double(b.id), double(ox) * su - b.vx, double(-oy) * su - b.vy});
                }
                if (d < float(rw)) {  // (the last resort)
                    const engine::dance::V3 out = engine::dance::V3{xw, yw, z} + n * (float(rw) - d);
                    const engine::dance::V3 q = engine::projectStage(cam, out);
                    if (std::isfinite(q.x) && std::isfinite(q.y)) {
                        moves.push_back({double(b.id), q.x * A, q.y, b.r, double(z)});
                        xw = out.x;
                        yw = out.y;
                    }
                }
            }
        }
        if (ruby && b.pop < 0) {
            // The ruby heart stays above the floor (its point about a radius below its middle; Peter 2026-12-01: "keep
            // the ruby heart above the floor"): lifted back to it, its fall stopped; and a soft shadow under it, wider
            // and fainter higher up, faded with the object.
            const double lowest = 0.08 + 1.05 * rw;
            if (yw < lowest) {
                const engine::dance::V3 q = engine::projectStage(cam, {xw, float(lowest), z});
                if (std::isfinite(q.y)) {
                    moves.push_back({double(b.id), b.x, q.y, b.r, double(z)});
                    if (b.vy > 0) nudges.push_back({double(b.id), 0.0, -b.vy});
                    yw = float(lowest);
                }
            }
            const float h = std::max(0.0f, float(yw - rw));
            if (opacity > 0.0f)
                stage_.extraShadows.push_back({xw, z, float(1.3 * rw + 0.08 * h),
                                               0.55f * opacity * std::clamp(1.0f - h / 6.0f, 0.0f, 1.0f)});
        }
        if (b.pop >= 0 || ruby || b.grow < 0.6) continue;
        if (yw - rw < 0.01 && b.vy > -0.02) {  // on the floor (one rising out of it from below goes on)
            pops.push_back(b.id);
            continue;
        }
        const engine::dance::V3 p{xw, yw, z};
        if (drone) {
            const engine::dance::V3 rel = p - dp;
            if (engine::dance::length(rel) < rw + 0.25) {  // flown into
                pops.push_back(b.id);
                continue;
            }
            // Under it: down and out, in stage units a second squared, turned into frame heights (y down) at its depth.
            const float below = dp.y - p.y;
            const float reach = 0.22f + 0.32f * below;
            const float hd = std::sqrt(rel.x * rel.x + rel.z * rel.z);
            if (below > 0.0f && hd < reach && wash > 0.0f) {
                const float k = 1.0f - hd / reach;
                const float f = wash * k * k;
                const double perUnit = 1.0 / (2.0 * halfTan * (D - z));  // frame heights per stage unit
                const double ox = hd > 1e-4f ? rel.x / hd : 1.0;
                // (Soap bubbles are light: much harder than on a balloon. Each push fades into the bubble's own drift in
                // under a second, so this is about the speed it gains while under it.)
                nudges.push_back({double(b.id), ox * 4.0 * f * perUnit * bdt, 5.0 * f * perUnit * bdt});
            }
        }
        for (int d = 0; d < stage_.bodyCount && std::size_t(d) < stage_.bodies.size(); ++d) {
            const engine::dance::BodyOut& body = stage_.bodies[std::size_t(d)];
            if (body.parts.empty()) continue;
            auto near = [&](engine::dance::V3 q, double reach) { return engine::dance::length(q - p) < rw + reach; };
            if (near(body.handsWorld[0], 0.07) || near(body.handsWorld[1], 0.07) || near(body.headCenter, 0.15) ||
                near(body.feet[0], 0.07) || near(body.feet[1], 0.07)) {
                pops.push_back(b.id);
                break;
            }
        }
    }
    for (const auto& m : moves) sim.reposition(std::uint32_t(m[0]), m[1], m[2], m[3], m[4]);
    for (std::uint32_t id : pops) sim.popNow(id);
    for (const auto& n : nudges) sim.nudge(std::uint32_t(n[0]), n[1], n[2]);
}

void Visualizer::stepBubbleMachine(double t) {
    machineShow_ = false;
    machineWorld_.clear();
    if (!bubbleMachine_ && !machineBubbles_) return;
    const double A = double(opts_.width) / double(std::max(1u, unsigned(opts_.height)));
    const engine::bubbles::Preset preset = engine::bubbles::bubbleMachine(bubbleMachine_);  // (every setting and reaction)
    if (!machineBubbles_) machineBubbles_ = std::make_shared<engine::bubbles::Sim>(preset.settings, A, t);
    const engine::bubbles::Controls& c = preset.controls;
    const scene::SyncInput s = syncInput();
    engine::bubbles::Clock k;
    k.on = s.on > 0.5;
    k.beat = s.beat;
    k.bar = s.bar;
    k.phrase = s.phrase;
    k.build = s.build;
    k.drop = s.drop;
    machineBubbles_->step(t, c, k);
    // Each new bubble on stage at its own depth; popped by touch, the floor or the drone (soapOnStage).
    soapOnStage(*machineBubbles_, true, false, &machineWorld_);
    machineShow_ = soap_ && !(machineBubbles_->bubbles().empty() && machineBubbles_->droplets().empty());
    if (!machineShow_) {
        if (!bubbleMachine_) machineBubbles_.reset();
        return;
    }
    stageDistances(*machineBubbles_, machineAt_);
    machineLook_ = {};
    machineLook_.tint = 0.15f;
    const auto col = engine::colorAt(palette_, lut_, 0.8f);
    for (int i = 0; i < 3; ++i) machineLook_.tintColor[i] = col[std::size_t(i)];
    machineLook_.opacity = stage_.opacity;
}

void Visualizer::stepSoapOnStage() {
    // Bubbles objects while the dance floor is up (Peter 2026-12-01: "when there is a dance floor, having bubbles as 2D
    // overlay on the screen is a bit weird when there's also 3D bubbles"; "Do A"): their new bubbles go on stage like
    // the bubble machine's (a depth, perspective, behind the dancers where they are nearer, popped by touch, the floor
    // and the drone); those already flat when it came up finish flat. Faded with the stage (Hide dancers).
    const bool stageUp = dancers_ && soap_ && stage_.floor > 0.001f && stage_.opacity > 0.001f;
    if (soapStage_.size() < soapDraws_.size()) soapStage_.resize(soapDraws_.size());
    if (soapWorld_.size() < soapDraws_.size()) soapWorld_.resize(soapDraws_.size());
    for (auto& w : soapWorld_) w.clear();
    for (std::size_t i = 0; i < soapDraws_.size(); ++i) {
        BubbleDraw& d = soapDraws_[i];
        SoapStage& st = soapStage_[i];
        st.anyFlat = true;
        st.anyStage = false;
        if (!d.stageSim) continue;
        soapOnStage(*d.stageSim, stageUp, true, &soapWorld_[i], d.look.opacity * stage_.opacity);
        const auto& bs = d.stageSim->bubbles();
        st.flat.assign(bs.size(), 1);
        st.onStage.assign(bs.size(), 0);
        st.anyFlat = false;
        for (std::size_t k = 0; k < bs.size(); ++k)
            if (bs[k].tag != 0.0 && bs[k].tag != kFlatTag) {
                st.flat[k] = 0;
                st.onStage[k] = 1;
                st.anyStage = true;
            } else {
                st.anyFlat = true;
            }
        if (!st.anyStage) continue;
        stageDistances(*d.stageSim, st.at);
        for (std::size_t k = 0; k < bs.size(); ++k)
            if (!st.onStage[k]) st.at[k] = {0.0f, 0.0f};
        st.look = d.look;
        st.look.opacity *= stage_.opacity;
    }
}

// The drone turns to the prism's diamond as it fires (Peter 2026-12-06: "fix whether the diamond shows in the drone's
// view"; it filmed the dancers from above and the diamond hangs over them, so it never had it in its picture).
void Visualizer::dronePrismGlance() {
    if (!drone_.active() || drone_.phase() == engine::drone::Drone::Phase::Leaving) return;
    droneGlancePrism_ = true;
    droneGlanceRun_ = nullptr;
    droneGlanceHeart_ = 0;
    drone_.glance(6.0);
    rlog("[reforce] drone: a look at the prism\n");
}

void Visualizer::stepDroneSoap() {
    // The soap over the drone's picture (Peter 2026-11-30): the guests' hearts and the bubble machine's bubbles are
    // laid over the frame (the soap composite), not in the stage it draws again. Each step a copy of each sim, every
    // heart / bubble moved to where its camera sees it on stage (render::projectDroneView; a heart keeps its shape,
    // Sim::moveHeart), composited over its view before the picture (droneSoap_, sized to it). Over the dancers in it,
    // hidden where they are nearer; the pops' spray left out (its droplets are in the frame's places).
    const render::DancerStage::DroneCam& dc = stage_.droneCam;
    if (!droneSoap_ || !dancers_ || !(dc.feed > 0.0f) || !drone_.active()) return;
    MTL::Texture* viewTex = stage_.droneSwap ? dancers_->droneFullView() : dancers_->droneView();
    render::BubblePipeline* soap = stage_.droneSwap ? droneSoapFull_.get() : droneSoap_.get();
    if (!viewTex || !soap) return;
    const double VA = double(viewTex->width()) / double(std::max<NS::UInteger>(1, viewTex->height()));
    auto inView = [&](engine::dance::V3 p, float r, double& u, double& v, double& hpu) {
        if (!(r > 0.0f) || !render::projectDroneView(dc, VA, p, u, v, hpu)) return false;
        const double span = 3.0 * r * hpu;  // about a heart's width, in view heights
        return u * VA > -span && u * VA < VA + span && v > -span && v < 1.0 + span;
    };
    bool hearts = false, machine = false, gems = false;
    if (heartsShow_ && guestHearts_ && !heartWorld_.empty()) {
        droneHeartSim_ = *guestHearts_;
        engine::bubbles::Sim& hs = *droneHeartSim_;
        const auto& hb = hs.bubbles();
        droneHeartsOnly_.assign(hb.size(), 0);
        droneHeartsAt_.assign(hb.size(), {0.0f, 0.0f});
        for (const HeartWorld& h : heartWorld_) {
            if (h.gem) continue;
            double u = 0, v = 0, hpu = 0;
            if (!inView(h.c, h.r, u, v, hpu) || !hs.moveHeart(h.id, u * VA, v, h.r * hpu)) continue;
            const float d = engine::dance::length(h.c - dc.eye);  // (both halves: the heart's middle)
            for (std::size_t i = 0; i < hb.size(); ++i)
                if ((hb[i].mate ? std::min(hb[i].id, hb[i].mate) : hb[i].id) == h.id) {
                    droneHeartsOnly_[i] = 1;
                    droneHeartsAt_[i] = {d, h.r};
                }
            hearts = true;
        }
    }
    // The guests' gems: each stone where the drone's camera sees it (one stone: moveHeart moves and scales it alone).
    if (gemsShow_ && guestGems_ && !heartWorld_.empty()) {
        droneGemSim_ = *guestGems_;
        engine::bubbles::Sim& gs = *droneGemSim_;
        const auto& gb = gs.bubbles();
        droneGemsOnly_.assign(gb.size(), 0);
        droneGemsAt_.assign(gb.size(), {0.0f, 0.0f});
        for (const HeartWorld& h : heartWorld_) {
            double u = 0, v = 0, hpu = 0;
            if (!h.gem || !inView(h.c, h.r, u, v, hpu) || !gs.moveHeart(h.id, u * VA, v, h.r * hpu)) continue;
            for (std::size_t i = 0; i < gb.size(); ++i)
                if (gb[i].id == h.id) {
                    droneGemsOnly_[i] = 1;
                    droneGemsAt_[i] = {engine::dance::length(h.c - dc.eye), h.r};
                }
            gems = true;
        }
    }
    if (machineShow_ && machineBubbles_ && !machineWorld_.empty()) {
        droneMachineSim_ = *machineBubbles_;
        engine::bubbles::Sim& ms = *droneMachineSim_;
        const auto& mb = ms.bubbles();
        droneMachineOnly_.assign(mb.size(), 0);
        droneMachineAt_.assign(mb.size(), {0.0f, 0.0f});
        for (const BubbleWorld& w : machineWorld_) {
            double u = 0, v = 0, hpu = 0;
            if (!inView(w.p, w.r, u, v, hpu)) continue;
            for (std::size_t i = 0; i < mb.size(); ++i) {
                if (mb[i].id != w.id) continue;
                const double dr = engine::bubbles::Sim::drawnRadius(mb[i]);
                if (dr > 0) {
                    ms.reposition(w.id, u * VA, v, mb[i].r * (w.r * hpu / dr), mb[i].tag);
                    droneMachineOnly_[i] = 1;
                    droneMachineAt_[i] = {engine::dance::length(w.p - dc.eye), w.r};
                    machine = true;
                }
                break;
            }
        }
    }
    if (machine) shareClusterDistance(*droneMachineSim_, droneMachineAt_);
    // Bubbles objects' bubbles on stage (Peter 2026-12-06), as the machine's.
    bool objects = false;
    if (droneObjects_.size() < soapDraws_.size()) droneObjects_.resize(soapDraws_.size());
    for (auto& o : droneObjects_) o.any = false;
    for (std::size_t i = 0; i < soapDraws_.size() && i < soapStage_.size() && i < soapWorld_.size(); ++i) {
        if (!soapStage_[i].anyStage || soapWorld_[i].empty() || !soapDraws_[i].sim) continue;
        DroneObjects& o = droneObjects_[i];
        o.sim = *soapDraws_[i].sim;
        engine::bubbles::Sim& os = *o.sim;
        const auto& ob = os.bubbles();
        o.only.assign(ob.size(), 0);
        o.at.assign(ob.size(), {0.0f, 0.0f});
        for (const BubbleWorld& w : soapWorld_[i]) {
            double u = 0, v = 0, hpu = 0;
            if (!inView(w.p, w.r, u, v, hpu)) continue;
            for (std::size_t k = 0; k < ob.size(); ++k) {
                if (ob[k].id != w.id) continue;
                const double dr = engine::bubbles::Sim::drawnRadius(ob[k]);
                if (dr > 0) {
                    os.reposition(w.id, u * VA, v, ob[k].r * (w.r * hpu / dr), ob[k].tag);
                    o.only[k] = 1;
                    o.at[k] = {engine::dance::length(w.p - dc.eye), w.r};
                    o.any = true;
                }
                break;
            }
        }
        if (!o.any) continue;
        shareClusterDistance(os, o.at);
        o.look = soapStage_[i].look;
        objects = true;
    }
    // The prism's diamond (Peter 2026-12-06: it was missing from the drone's picture): where its camera sees it.
    bool prism = false;
    droneGem_ = {};
    if (prism_.active() && stage_.opacity > 0.001f) {
        const engine::stagefx::PrismGem g = prism_.gem();
        double u = 0, v = 0, hpu = 0;
        if (inView(g.center, g.radius, u, v, hpu)) {
            const double H = double(viewTex->height());
            droneGem_ = render::prismGemGpuAt(g, u * double(viewTex->width()), v * H, g.radius * hpu * H,
                                              engine::dance::length(g.center - dc.eye));
            // (Not when the drone is right by it: up against the lens it would fill the view as a flat disc.)
            prism = droneGem_.a[2] > 0.0f && droneGem_.a[2] < 0.5 * H;
        }
    }
    if (!hearts && !machine && !gems && !prism && !objects) return;
    // (Hidden where the stage is nearer the drone's eye, like in the stage camera's view.)
    stage_.droneOverlay = [this, hearts, machine, gems, prism, objects, soap](MTL::CommandBuffer* cmd, MTL::Texture* view,
                                                                              MTL::Texture* dist) {
        for (std::size_t i = 0; objects && i < droneObjects_.size(); ++i) {
            const DroneObjects& o = droneObjects_[i];
            if (!o.any || !o.sim) continue;
            const render::BubbleOcclusion occ{dist, &o.at};
            soap->encodeComposite(cmd, view, *o.sim, o.look, false, &o.only, false, dist ? &occ : nullptr);
        }
        if (prism) {
            render::BubbleLook gl;
            gl.tint = 0.0f;
            gl.opacity = stage_.opacity;
            soap->encodeGems(cmd, view, &droneGem_, 1, gl, false, dist);
        }
        const render::BubbleOcclusion machineOcc{dist, &droneMachineAt_}, heartsOcc{dist, &droneHeartsAt_},
            gemsOcc{dist, &droneGemsAt_};
        if (machine && droneMachineSim_)
            soap->encodeComposite(cmd, view, *droneMachineSim_, machineLook_, false, &droneMachineOnly_, false,
                                  dist ? &machineOcc : nullptr);
        if (hearts && droneHeartSim_)
            soap->encodeComposite(cmd, view, *droneHeartSim_, heartsLook_, false, &droneHeartsOnly_, false,
                                  dist ? &heartsOcc : nullptr);
        if (gems && droneGemSim_)
            soap->encodeComposite(cmd, view, *droneGemSim_, gemsLook_, false, &droneGemsOnly_, false,
                                  dist ? &gemsOcc : nullptr);
    };
}

}  // namespace reforce::app
