#pragma once
// reforce extension (Peter 2026-12-01: "lines up with the visual response to processed audio"): the audio sync test
// flash (videoset beatflash audio). Like the beat flash (docs/usage.md "Sync test flash") the whole frame goes white,
// but on each kick reforce hears in its audio input instead of on the beat clock: white from the first frame whose new
// samples hold the kick, the same frame the waveforms first show it. Recorded in OBS, scripts/av-sync-check.py then
// gives how late reforce's audio-reactive visuals are against the audio OBS records (docs/usage.md).
//
// The detector: each frame's RMS of the samples that arrived since the last frame (AudioFrame::rms; frames with no
// new samples are skipped: AudioFrame::peak is 0 then) against a slow average of it. A kick is a frame well above the
// average and above the frame before, at least kRefractory after the last one (so the off-beat hats and the kick's own
// tail never flash). Pure and deterministic.

#include <algorithm>
#include <cmath>

namespace reforce::engine {

class AudioFlash {
public:
    static constexpr double kHold = 0.12;        // seconds white after a kick (about a quarter beat at 122 BPM)
    static constexpr double kRefractory = 0.3;   // seconds before the next kick may flash
    static constexpr double kAverageTau = 1.5;   // seconds: the slow average's time constant
    static constexpr float kOver = 1.4f;         // a kick: this many times the average ...
    static constexpr float kRise = 1.2f;         // ... and the frame before
    static constexpr float kSilence = 1e-4f;     // average RMS below this: no audio (dark gray)

    // One frame at time t (seconds): `rms` of the samples that arrived since the last frame, `fresh` whether any
    // did. Returns true when this frame starts a flash.
    bool step(double t, float rms, bool fresh) {
        if (!std::isfinite(t)) return false;
        if (!std::isfinite(rms) || rms < 0.0f) rms = 0.0f;
        const double dt = lastT_ < 0.0 ? 0.0 : std::clamp(t - lastT_, 0.0, 0.25);
        lastT_ = t;
        now_ = t;
        if (!fresh) return false;
        if (!primed_) {
            avg_ = rms;
            prev_ = rms;
            primed_ = true;
            return false;
        }
        const bool kick = avg_ > kSilence && rms > kOver * avg_ && rms > kRise * prev_ &&
                          (last_ < 0.0 || t - last_ >= kRefractory);
        if (kick) {
            last_ = t;
            ++count_;
        }
        const double k = dt > 0.0 ? 1.0 - std::exp(-dt / kAverageTau) : 0.0;
        avg_ += float((double(rms) - double(avg_)) * k);
        prev_ = rms;
        return kick;
    }

    // The flash's gray for the last frame stepped: 1 white while a kick's flash holds, 0 black, .15 dark gray while
    // there is no audio (as the beat flash shows while its clock is not locked).
    float level() const {
        if (!primed_ || !(avg_ > kSilence)) return 0.15f;
        return last_ >= 0.0 && now_ - last_ < kHold ? 1.0f : 0.0f;
    }
    int flashes() const { return count_; }
    void reset() { *this = AudioFlash{}; }

private:
    double lastT_ = -1.0, now_ = 0.0, last_ = -1.0;
    float avg_ = 0.0f, prev_ = 0.0f;
    bool primed_ = false;
    int count_ = 0;
};

}  // namespace reforce::engine
