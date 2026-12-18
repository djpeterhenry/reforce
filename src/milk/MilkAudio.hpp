#pragma once
// The audio values a MilkDrop preset reads, computed the way MilkDrop (and projectM's PCM/Loudness) compute them:
//   - waveform: the newest 576 samples per channel at MilkDrop's scale (+-128 for a full-scale signal); presets see 480,
//     aligned with the last frame's as MilkDrop's AlignWaves does (the rest zeroed);
//   - spectrum (custom waves): 512 magnitudes per channel from a 1024-point FFT of the 576 newest samples, lightly
//     smoothed, before the alignment, with a raised-cosine window and MilkDrop's gentle high-frequency equalization;
//   - bass / mid / treb: the energy in the first three sixths of a second spectrum, relative to its long-term average
//     (1 = normal, ~0.7 quiet, ~1.3 loud), and the *_att versions smoothed over a few frames; vol = their mean.
//     MilkDrop's second spectrum (DoCustomSoundAnalysis) is of the left channel only, after the alignment, unsmoothed.
// projectM's way (setProjectM): both spectra from the oldest 480 samples (window over 480), the bands from the mean of
// the left and right spectra.
// reforce's fix (setFixed, the default; projectM wins when both are set): MilkDrop's band spectrum (576 samples,
// unsmoothed), but of both channels (the mean of the two spectra) and before the alignment. MilkDrop's alignment
// zeroes the last 96 samples whenever it moves the wave, which makes bass jump between about 0.6 and 1.7 from one
// frame to the next on a steady tone.
// The averaging rates are scaled to the frame time, so they behave the same at any frame rate.

#include <array>
#include <cstdint>
#include <vector>

namespace reforce::milk {

inline constexpr int kWaveSamples = 480;      // samples a preset sees
inline constexpr int kAudioBuffer = 576;      // samples kept
inline constexpr int kSpectrumSamples = 512;

struct AudioData {
    std::array<float, kAudioBuffer> waveL{}, waveR{};
    std::array<float, kSpectrumSamples> specL{}, specR{};
    float bass = 1, mid = 1, treb = 1;
    float bassAtt = 1, midAtt = 1, trebAtt = 1;
    float trebRaw = 0;  // the treble band's energy itself (MilkDrop's imm[2]: wave mode 3's alpha reads it)
    float vol = 1, volAtt = 1;
};

class MilkAudio {
public:
    MilkAudio();

    // Appends samples in [-1, 1]: mono (right = left) or interleaved stereo.
    void pushMono(const float* samples, std::size_t count);
    void pushStereo(const float* interleaved, std::size_t frames);

    // Computes this frame's values from the newest samples. `dt`: seconds since the last frame.
    void update(double dt);
    // projectM's analysis instead of MilkDrop's (the `audio` choice).
    void setProjectM(bool on) { projectM_ = on; }
    bool projectM() const { return projectM_; }
    // reforce's fixed MilkDrop analysis (see above).
    void setFixed(bool on) { fixed_ = on; }
    bool fixed() const { return fixed_; }
    const AudioData& data() const { return data_; }

private:
    struct Band {
        float current = 0, average = 0, longAverage = 0;
    };
    void spectrum(const std::array<float, kAudioBuffer>& wave, int count, bool damp,
                  std::array<float, kSpectrumSamples>& out);
    void updateBand(Band& b, int index, const std::array<float, kSpectrumSamples>& mono, double dt, float& rel,
                    float& att);

    void alignWaves();

    std::array<float, kAudioBuffer> ringL_{}, ringR_{};
    std::array<std::array<float, kAudioBuffer>, 2> oldWave_{};
    std::array<int, 2> prevOffset_{};
    bool alignWeightsReady_ = false;
    std::vector<float> alignWeights_;
    std::array<int, 10> firstWeight_{}, lastWeight_{};
    std::size_t head_ = 0;
    std::uint64_t frames_ = 0;
    std::array<Band, 3> bands_{};
    AudioData data_;
    std::vector<float> envelope480_, envelope576_, equalize_;
    bool projectM_ = false;
    bool fixed_ = true;
    std::vector<float> re_, im_;
};

}  // namespace reforce::milk
