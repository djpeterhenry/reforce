// Visualizer: the heart meter (engine/HeartMeter.hpp; docs/dancers-design.md "The heart meter"). Peter 2026-12-09:
// "the idea of a 'heart meter'. When enough guests do 'heart' in a short period of time, it can trigger the disco
// ball or the drone. Maybe start showing the meter in the lower right either always or every time there's a heart
// that starts it, I'm not sure."
#include "app/Visualizer.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <cmath>

#include "engine/Log.hpp"

namespace reforce::app {

namespace hm = engine::heartmeter;

void Visualizer::heartMeterAdd(const std::string& sender, double t) {
    // What it brings needs the dance floor (the ball and the drone are the floor's): with nobody dancing hearts still
    // float up, they just don't fill it.
    if (!heartMeterOn_ || !stageUp()) return;
    // One or two dancers can fill it too: the senders it takes follow the dancers on stage.
    heartMeter_.setCrowd(int(std::count_if(liveDancers_.begin(), liveDancers_.end(),
                                           [](const auto& d) { return d && !d->leaving(); })));
    const hm::Meter::Add a = heartMeter_.add(sender, t);
    if (a == hm::Meter::Add::Cooling || a == hm::Meter::Add::Capped) {
        // Cooling down, it still swells with the heart (silver): the heart got there, it just doesn't fill it yet.
        if (a == hm::Meter::Add::Cooling) heartMeterPopAt_ = t;
        rlog("[reforce] heart meter: not counted (%s)\n",
             a == hm::Meter::Add::Capped ? "that guest's hearts already count" : "cooling down");
        return;
    }
    heartMeterPopAt_ = t;
    if (a == hm::Meter::Add::Counted) {
        rlog("[reforce] heart meter: %.1f of %d\n", heartMeter_.hearts(), heartMeter_.need());
        return;
    }
    // Full: the ball comes down or the drone flies in (whichever isn't out; both out, a burst).
    const hm::Reward r = hm::rewardFor(heartMeterPick_, ball_.wanted(), drone_.wanted(), heartMeterLast_);
    switch (r) {
        case hm::Reward::Ball:
            ball_.set(true);
            heartBallUntil_ = t + hm::kRewardSeconds;
            break;
        case hm::Reward::Drone:
            drone_.set(true);
            heartDroneUntil_ = t + hm::kRewardSeconds;
            break;
        case hm::Reward::Burst:
            if (!party_) party_ = std::make_unique<engine::party::Party>(0x70617274ull);
            party_->dropConfetti(0);
            sparks_.fire(8.0);
            // What the meter brought stays longer.
            if (heartBallUntil_ >= 0) heartBallUntil_ = t + hm::kRewardSeconds;
            if (heartDroneUntil_ >= 0) heartDroneUntil_ = t + hm::kRewardSeconds;
            break;
    }
    if (r != hm::Reward::Burst) heartMeterLast_ = r;
    rlog("[reforce] heart meter full (%d hearts): %s for %.0f s; cooling down %.0f s\n", heartMeter_.need(),
         hm::rewardName(r), hm::kRewardSeconds, hm::kCooldownSeconds);
}

void Visualizer::stepHeartMeter(double t) {
    const double dt = heartMeterT_ < 0 ? 0.0 : std::clamp(t - heartMeterT_, 0.0, 0.25);
    heartMeterT_ = t;
    heartMeter_.step(t);
    // Ready again after the cooldown: a pop (with the rim back to pink).
    const bool cooling = heartMeter_.cooling(t);
    if (heartMeterWasCooling_ && !cooling) heartMeterPopAt_ = t;
    heartMeterWasCooling_ = cooling;
    // What it brought goes again after kRewardSeconds (unless gone already: with the floor, or turned off by hand).
    if (heartBallUntil_ >= 0 && !ball_.wanted()) heartBallUntil_ = -1;
    if (heartDroneUntil_ >= 0 && !drone_.wanted()) heartDroneUntil_ = -1;
    if (heartBallUntil_ >= 0 && t >= heartBallUntil_) {
        ball_.set(false);
        heartBallUntil_ = -1;
        rlog("[reforce] heart meter: the mirror ball goes back up\n");
    }
    if (heartDroneUntil_ >= 0 && t >= heartDroneUntil_) {
        drone_.set(false);
        heartDroneUntil_ = -1;
        rlog("[reforce] heart meter: the drone flies off\n");
    }
    // Shown: from the first heart until it has drained and cooled down (Fade), or while someone dances (Always); in
    // over .25 s, out over 1.2 s. It goes with Hide dancers (encodeHeartMeter).
    const bool want = heartMeterOn_ && (heartMeterShow_ == hm::Display::Always
                                            ? stageUp()
                                            : heartMeter_.level() > 0.001 || cooling);
    heartMeterAlpha_ = want ? std::min(1.0, heartMeterAlpha_ + dt / 0.25) : std::max(0.0, heartMeterAlpha_ - dt / 1.2);
    // Its place: lower right, or just above the drone's picture while that shows (eased up and back down).
    const float H = float(std::max(1u, opts_.height));
    const float size = kHeartMeterSize * H, margin = 0.03f * H;
    float y = H - margin - 0.62f * size;
    if (dancers_ && drone_.active() && drone_.feed() > 0.0f) y = dancers_->pipRect()[1] - 0.025f * H - 0.62f * size;
    heartMeterY_ = heartMeterY_ < 0 || heartMeterAlpha_ <= 0.0 ? y : heartMeterY_ + (y - heartMeterY_) * float(1.0 - std::exp(-dt * 6.0));
}

void Visualizer::encodeHeartMeter(MTL::CommandBuffer* cmd, MTL::Texture* output, bool trackAlpha) {
    if (!heartMeterPipe_ || !output || heartMeterAlpha_ <= 0.001 || heartMeterY_ < 0) return;
    const double t = std::max(0.0, heartMeterT_);
    const float W = float(output->width()), H = float(output->height());
    const float k = H / float(std::max(1u, opts_.height));  // (the step's px to the output's)
    render::HeartMeterLook l;
    l.size = kHeartMeterSize * H;
    l.x = W - 0.03f * H - 0.75f * l.size;
    l.y = heartMeterY_ * k;
    l.level = float(heartMeter_.level());
    l.opacity = float(heartMeterAlpha_) * std::clamp(stage_.opacity, 0.0f, 1.0f);
    l.time = float(std::fmod(t, 3600.0));
    // A heartbeat on the beat (lub-dub), as the ruby's.
    const scene::SyncInput s = syncInput();
    const double beat = s.bpm > 0 && std::isfinite(s.beat) ? s.beat : t * 110.0 / 60.0;
    const double ph = beat - std::floor(beat);
    l.beat = float(std::exp(-ph * 9.0) + (ph > 0.2 ? 0.6 * std::exp(-(ph - 0.2) * 9.0) : 0.0));
    l.flash = float(heartMeter_.burst(t));
    l.pop = float(std::exp(-std::max(0.0, t - heartMeterPopAt_) * 5.0));
    // Cooling down after the burst: 1 when the burst ends, down to 0 when it counts again (silver, recharging).
    l.cooling = l.flash > 0 ? 0.0f
                            : float(std::clamp(heartMeter_.cooldownLeft(t) /
                                                   std::max(0.5, hm::kCooldownSeconds - hm::kBurstSeconds),
                                               0.0, 1.0));
    heartMeterPipe_->encode(cmd, output, l, trackAlpha);
}

}  // namespace reforce::app
