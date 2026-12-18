// Visualizer: bottle service in the VIP (engine/BottleService.hpp; docs/dancers-design.md "Bottle service"). Peter
// 2026-12-09: "something that guests can request once they're in VIP. It will be a bottle brought out by special
// feminine dancers, another carrying some sort of sparkler or fancy thing like they do. Maybe set down on a table off
// to the side in the VIP area? Maybe they can choose the type of alcohol and it changes the bottle? Vodka, tequila,
// scotch?"
#include "app/Visualizer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "engine/Log.hpp"

namespace reforce::app {

namespace vip = engine::vip;
using engine::dance::V3;

std::string Visualizer::orderBottleFor(const engine::DancerRun& d, vip::Spirit s) {
    if (d.leaving()) return "\"" + d.name() + "\" is leaving";
    // (Peter 2026-12-17: "Children cannot order bottles".)
    if (d.spec().look.age > 0) return "\"" + d.name() + "\" is a child: no bottles";
    // Inside, or going through the gate (the polls' &vip= already says "in" then: the page offers it).
    const auto w = vipWay_.find(d.seed());
    if (w == vipWay_.end() || (w->second.phase != VipPhase::Inside && w->second.phase != VipPhase::Entering))
        return "\"" + d.name() + "\" isn't in the VIP";
    if (!bottles_.order(s, d.name()))
        return "the bar is busy (" + std::to_string(bottles_.waiting()) + " bottles waiting already)";
    rlog("[reforce] VIP: \"%s\" orders a bottle of %s%s\n", d.name().c_str(), vip::spiritName(s),
         bottles_.serving() ? " (waits its turn)" : "");
    return "";
}

std::string Visualizer::orderBottle(const std::string& value) {
    const auto eq = value.rfind('=');
    const std::string who = eq == std::string::npos ? value : value.substr(0, eq);
    vip::Spirit spirit = vip::Spirit::Vodka;
    if (eq != std::string::npos) {
        const auto s = vip::parseSpirit(value.substr(eq + 1));
        if (!s) return "dancebottle: vodka, tequila or scotch, not \"" + value.substr(eq + 1) + "\"";
        spirit = *s;
    }
    int n = 0;
    for (auto& d : liveDancers_) {
        if (d->leaving()) continue;
        ++n;
        if (std::to_string(d->seed()) == who || d->spec().guestId == who || d->name() == who ||
            "#" + std::to_string(n) == who) {
            const std::string err = orderBottleFor(*d, spirit);
            return err.empty() ? err : "dancebottle: " + err;
        }
    }
    return "dancebottle: no dancer \"" + who + "\" on stage";
}

void Visualizer::stepBottleService(double t, double dt, const engine::dance::MusicState& m) {
    // The VIP is up while the bouncer is on the door (waving goodbye: it is going, and the bottles with it).
    const bool up = vipBouncer_ && !vipBouncer_->leaving();
    std::array<std::pair<float, float>, 2> at;
    for (int i = 0; i < 2; ++i) {
        const auto& r = bottleServer_[i];
        at[std::size_t(i)] = r ? std::pair{r->x(), r->z()} : bottles_.entry(i);
    }
    const vip::Serve before = bottles_.phase();
    bottles_.step(dt, vipArea_, up, at);
    const vip::Serve now = bottles_.phase();
    if (now != before) {
        if (now == vip::Serve::WalkIn)
            rlog("[reforce] VIP: bottle service: a bottle of %s for \"%s\"\n", vip::spiritName(bottles_.spirit()),
                 bottles_.who().c_str());
        else if (now == vip::Serve::None)
            rlog("[reforce] VIP: bottle service done\n");
        else if (now == vip::Serve::WalkOut && before != vip::Serve::Burnout)
            rlog("[reforce] VIP: bottle service called off (the VIP closed)\n");
        else
            rlog("[reforce] VIP: bottle service: %s\n", vip::serveName(now));
    }
    for (int i = 0; i < 2; ++i) {
        auto& run = bottleServer_[i];
        // New servers for each order (they come on off the frame's left edge); gone again when it's done (off the
        // frame by then; one held up somewhere in sight shrinks away instead).
        if (bottles_.serving() && run && run->leaving()) run.reset();
        if (bottles_.serving() && !run) {
            const std::uint32_t seed = bottleServerSeed_ + std::uint32_t(i);
            engine::DancerSpec spec = vip::serverSpec(seed, i);
            bottleServerSk_[i] = engine::dance::makeSkeleton(spec.look);
            run = std::make_unique<engine::DancerRun>(std::move(spec), seed, t, m.beat, 0.0);
            const auto e = bottles_.entry(i);
            run->setSlot(e.first, e.second);
            bottleHandSet_[i] = false;
            if (i == 1) bottleServerSeed_ += 2;
        }
        if (!run) continue;
        run->setHuman(float(danceHuman_));
        run->setHairMotion(float(danceHair_));
        run->setLongHair(danceLongHair_);
        if (!bottles_.serving()) {
            if (!run->leaving()) {
                if (run->x() < bottles_.entry(i).first + 0.3f) {
                    run.reset();
                    bottleHandSet_[i] = false;
                    continue;
                }
                run->leave(t, m.beat, 0.6);
            }
            run->step(t, dt, m, 1.0f);
            if (run->expired(t)) {
                run.reset();
                bottleHandSet_[i] = false;
            }
            continue;
        }
        run->setSlot(bottles_.slotX(i), bottles_.slotZ(i));
        engine::DanceDirection dir;
        dir.facing = bottles_.facing(i);
        dir.role = vip::serveName(bottles_.phase());
        dir.floorRoom = -1.0f;
        const engine::dance::Skeleton sk = bottleServerSk_[i];
        const vip::ServerArm arm = bottles_.arm(i);
        dir.pose = [sk, arm](double beat) { return vip::serverPose(beat, sk, arm); };
        run->step(t, dt, m, 1.0f, dir);
    }
}

void Visualizer::bottleServersBuilt(std::size_t first, double dt) {
    std::size_t k = first;
    for (int i = 0; i < 2; ++i) {
        if (!bottleServer_[i]) continue;
        const engine::dance::BodyOut& body = stage_.bodies[k++];
        if (body.parts.empty()) continue;
        bottleHand_[i] = body.handsWorld[1];  // (her right hand)
        if (i == 1) sparklerHandL_ = body.handsWorld[0];
        bottleHandSize_[i] = body.size;
        bottleHandSet_[i] = true;
    }
    // The sparklers' fountains from their burning ends (one in each of her hands).
    float level = 0;
    V3 tip{}, tipL{};
    if (bottleServer_[1] && bottleHandSet_[1] && !bottleServer_[1]->leaving()) {
        std::vector<engine::dance::BodyPart> scratch;
        tip = vip::sparklerParts(bottleHand_[1], bottleHandSize_[1], bottles_.sparkle(), bottles_.burnt(), scratch);
        tipL = vip::sparklerParts(sparklerHandL_, bottleHandSize_[1], bottles_.sparkle(), bottles_.burnt(), scratch);
        level = bottles_.sparkle() * std::clamp(bottleHandSize_[1], 0.0f, 1.0f);
    }
    bottleSparkler_.step(dt, tip, level);
    bottleSparklerL_.step(dt, tipL, level);
}

void Visualizer::bottleProps() {
    const float shown = bottles_.tableShown();
    const V3 table = bottles_.table();
    if (shown > 0) {
        vip::tableParts(table, shown, stage_.props);
        const float k = std::clamp(shown, 0.0f, 1.0f);
        for (const auto& b : bottles_.bottles()) {
            V3 at = vip::tableSlot(table, b.slot);
            at.y *= k;
            vip::bottleParts(b.spirit, at, {0, 1, 0}, kBottleScale * std::min(k, bottles_.bottleScale(b)), stage_.props);
        }
        stage_.extraShadows.push_back({table.x, table.z, 0.22f * k, 0.5f * k});
    }
    // The bottle in her hand (its bottom in her palm), moving onto its spot on the table as she sets it down.
    if (bottles_.bottleInHand() && bottleServer_[0] && bottleHandSet_[0]) {
        const float size = std::clamp(bottleHandSize_[0], 0.0f, 1.5f);
        V3 base = bottleHand_[0] + V3{0.0f, -0.035f * size, 0.0f};
        const float settle = bottles_.settle();
        float scale = kBottleScale * size;
        if (settle > 0) {
            base = engine::dance::lerp(base, vip::tableSlot(table, bottles_.slot()), settle);
            scale += (kBottleScale - scale) * settle;
        }
        vip::bottleParts(bottles_.spirit(), base, {0, 1, 0}, scale, stage_.props);
    }
    if (bottleServer_[1] && bottleHandSet_[1] && bottles_.serving()) {
        vip::sparklerParts(bottleHand_[1], bottleHandSize_[1], bottles_.sparkle(), bottles_.burnt(), stage_.props);
        vip::sparklerParts(sparklerHandL_, bottleHandSize_[1], bottles_.sparkle(), bottles_.burnt(), stage_.props);
    }
}

void Visualizer::bottleSparks() {
    for (const vip::Sparkler* s : {&bottleSparkler_, &bottleSparklerL_}) {
        if (!s->active()) continue;
        s->streaks(stage_.fx.streaks);
        s->lights(stage_.fx.lights);
    }
}

}  // namespace reforce::app
