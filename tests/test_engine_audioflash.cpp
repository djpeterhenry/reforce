// The audio sync test flash's kick detector (engine/AudioFlash.hpp, Peter 2026-12-01).
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include "engine/AudioFlash.hpp"

using reforce::engine::AudioFlash;

namespace {

constexpr double kRate = 44100.0;
constexpr double kBeat = 60.0 / 122.0;
constexpr double kPi = 3.141592653589793;

// A four-on-the-floor loop: a kick on every beat (a falling 50-110 Hz sine with a click, about 150 ms), a hat on every
// off-beat (seeded noise, short), a quiet pad underneath. `kickGain` 0: no kicks.
std::vector<float> track(double seconds, double kickGain = 1.0, double hatGain = 0.35) {
    const auto n = std::size_t(seconds * kRate);
    std::vector<float> s(n);
    std::uint32_t r = 12345;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = double(i) / kRate;
        const double inBeat = std::fmod(t, kBeat);
        double v = 0.05 * std::sin(2 * kPi * 220.0 * t) + 0.04 * std::sin(2 * kPi * 330.0 * t);
        if (kickGain > 0 && inBeat < 0.15) {
            const double f = 50.0 + 60.0 * std::exp(-inBeat / 0.03);
            v += kickGain * 0.8 * std::exp(-inBeat / 0.07) * std::sin(2 * kPi * f * inBeat);
            if (inBeat < 0.003) v += kickGain * 0.3;
        }
        const double off = std::fmod(t + 0.5 * kBeat, kBeat);
        if (off < 0.04) {
            r = r * 1664525u + 1013904223u;
            v += hatGain * std::exp(-off / 0.012) * (double(r >> 8) / double(1u << 24) - 0.5);
        }
        s[i] = float(v);
    }
    return s;
}

struct Run {
    std::vector<double> flashTimes;  // the frame time each flash started
    std::vector<float> levels;
};

// The device delivers 512-sample chunks as they fill; at 60 frames a second each frame takes what arrived since the
// last one (as the Analyzer does: AudioFrame::rms of those samples, peak 0 when none did).
Run feed(const std::vector<float>& s, AudioFlash& f) {
    Run out;
    std::size_t delivered = 0, consumed = 0;
    for (int frame = 0;; ++frame) {
        const double t = frame / 60.0;
        const auto avail = std::size_t(std::floor(t * kRate / 512.0)) * 512;
        if (avail > s.size()) break;
        delivered = avail;
        double sum = 0;
        const std::size_t n = delivered - consumed;
        for (std::size_t i = consumed; i < delivered; ++i) sum += double(s[i]) * s[i];
        consumed = delivered;
        const float rms = n ? float(std::sqrt(sum / double(n))) : 0.0f;
        if (f.step(t, rms, n > 0)) out.flashTimes.push_back(t);
        out.levels.push_back(f.level());
    }
    return out;
}

}  // namespace

TEST_CASE("audio flash: one flash per kick, in the first frame whose new samples hold it, never on the hats") {
    const auto s = track(20.0);
    AudioFlash f;
    const Run r = feed(s, f);
    // Kicks from 2 s on (the average settles first): each flashes once, within a frame of the first frame that
    // received the kick's first chunk.
    int matched = 0, kicks = 0;
    for (double k = std::ceil(2.0 / kBeat) * kBeat; k < 19.5; k += kBeat) {
        ++kicks;
        const double chunkIn = std::ceil(k * kRate / 512.0) * 512.0 / kRate;  // the kick's first sample delivered
        const double firstFrame = std::ceil(chunkIn * 60.0 - 1e-9) / 60.0;      // the first frame that takes it
        int here = 0;
        for (double ft : r.flashTimes)
            if (ft >= firstFrame - 1e-9 && ft <= firstFrame + 1.0 / 60.0 + 1e-9) ++here;
        matched += here == 1;
    }
    CHECK(kicks >= 35);
    CHECK(matched >= kicks - 1);
    // Nothing else: no flash on the hats (all flashes within a frame of a kick).
    for (double ft : r.flashTimes) {
        const double into = std::fmod(ft, kBeat);
        CHECK((into < 0.045 || into > kBeat - 0.005));
    }
    CHECK(f.flashes() == int(r.flashTimes.size()));
}

TEST_CASE("audio flash: white for its hold, black between, dark gray without audio") {
    AudioFlash f;
    CHECK(f.level() == doctest::Approx(0.15f));
    const auto quiet = std::vector<float>(std::size_t(3 * kRate), 0.0f);
    feed(quiet, f);
    CHECK(f.level() == doctest::Approx(0.15f));
    CHECK(f.flashes() == 0);
    AudioFlash g;
    const Run r = feed(track(6.0), g);
    REQUIRE(!r.flashTimes.empty());
    int white = 0, black = 0;
    for (float l : r.levels) {
        white += l == 1.0f;
        black += l == 0.0f;
    }
    // About a quarter of each beat white (.12 s of .49 s), the rest black (after the first frame or two).
    CHECK(double(white) / double(r.levels.size()) == doctest::Approx(0.24).epsilon(0.35));
    CHECK(white + black >= int(r.levels.size()) - 2);
}

TEST_CASE("audio flash: a steady pad never flashes; frames without new samples change nothing; deterministic; junk") {
    AudioFlash f;
    const Run r = feed(track(8.0, 0.0, 0.0), f);  // the pad alone (with the kicks gone the hats are what flashes)
    CHECK(r.flashTimes.empty());
    AudioFlash a, b;
    const auto s = track(5.0);
    const Run ra = feed(s, a), rb = feed(s, b);
    CHECK(ra.flashTimes == rb.flashTimes);
    // A frame with no new samples (rms of one stale sample can be anything) never flashes.
    AudioFlash c;
    for (int i = 0; i < 120; ++i) c.step(i / 60.0, 0.05f, true);
    CHECK_FALSE(c.step(2.01, 5.0f, false));
    CHECK(c.step(2.02, 5.0f, true));
    // Junk is ignored.
    AudioFlash d;
    CHECK_FALSE(d.step(std::nan(""), 1.0f, true));
    CHECK_FALSE(d.step(0.0, std::nanf(""), true));
    CHECK_FALSE(d.step(0.1, -3.0f, true));
    CHECK(std::isfinite(d.level()));
}
