#include "milk/MilkAudio.hpp"

#include <algorithm>
#include <cmath>

namespace reforce::milk {

namespace {

constexpr int kFft = 1024;
constexpr float kPi = 3.14159265358979323846f;

// Per-frame smoothing `rate` as MilkDrop tuned it at 30 fps, adjusted to the actual frame time.
float rateForDt(float rate, double dt) { return std::pow(std::pow(rate, 30.0f), float(dt)); }

void fft(std::vector<float>& re, std::vector<float>& im) {
    const int n = int(re.size());
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(re[std::size_t(i)], re[std::size_t(j)]);
            std::swap(im[std::size_t(i)], im[std::size_t(j)]);
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const float ang = -2.0f * kPi / float(len);
        const float wr = std::cos(ang), wi = std::sin(ang);
        for (int i = 0; i < n; i += len) {
            float cr = 1.0f, ci = 0.0f;
            for (int k = 0; k < len / 2; ++k) {
                const auto a = std::size_t(i + k), b = std::size_t(i + k + len / 2);
                const float tr = re[b] * cr - im[b] * ci;
                const float ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
                const float ncr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = ncr;
            }
        }
    }
}

}  // namespace

MilkAudio::MilkAudio()
    : envelope480_(kWaveSamples), envelope576_(kAudioBuffer), equalize_(kSpectrumSamples), re_(kFft), im_(kFft) {
    for (std::vector<float>* env : {&envelope480_, &envelope576_}) {
        const float mult = 1.0f / float(env->size()) * 2.0f * kPi;
        for (std::size_t i = 0; i < env->size(); ++i) (*env)[i] = 0.5f + 0.5f * std::sin(float(i) * mult - kPi * 0.5f);
    }
    for (int i = 0; i < kSpectrumSamples; ++i) {
        equalize_[std::size_t(i)] = -0.02f * std::log(float(kSpectrumSamples - i) / float(kSpectrumSamples));
    }
}

void MilkAudio::pushMono(const float* samples, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        ringL_[head_] = ringR_[head_] = 128.0f * samples[i];
        head_ = (head_ + 1) % kAudioBuffer;
    }
}

void MilkAudio::pushStereo(const float* interleaved, std::size_t frames) {
    for (std::size_t i = 0; i < frames; ++i) {
        ringL_[head_] = 128.0f * interleaved[2 * i];
        ringR_[head_] = 128.0f * interleaved[2 * i + 1];
        head_ = (head_ + 1) % kAudioBuffer;
    }
}

// MilkDrop's FFT class: the first `count` samples (each averaged with the one before it when `damp`) times a
// raised-cosine window over them, zero-padded to 1024; magnitudes of the lower half, equalized.
void MilkAudio::spectrum(const std::array<float, kAudioBuffer>& wave, int count, bool damp,
                         std::array<float, kSpectrumSamples>& out) {
    const std::vector<float>& env = count == kWaveSamples ? envelope480_ : envelope576_;
    std::fill(re_.begin(), re_.end(), 0.0f);
    std::fill(im_.begin(), im_.end(), 0.0f);
    std::size_t prev = 0;
    for (std::size_t i = 0; i < std::size_t(count); ++i) {
        re_[i] = (damp ? 0.5f * (wave[i] + wave[prev]) : wave[i]) * env[i];
        prev = i;
    }
    fft(re_, im_);
    for (std::size_t i = 0; i < std::size_t(kSpectrumSamples); ++i) {
        out[i] = equalize_[i] * std::sqrt(re_[i] * re_[i] + im_[i] * im_[i]);
    }
}

void MilkAudio::updateBand(Band& b, int index, const std::array<float, kSpectrumSamples>& mono, double dt, float& rel,
                           float& att) {
    const int start = kSpectrumSamples * index / 6, end = kSpectrumSamples * (index + 1) / 6;
    b.current = 0.0f;
    for (int i = start; i < end; ++i) b.current += mono[std::size_t(i)];
    float rate = rateForDt(b.current > b.average ? 0.2f : 0.5f, dt);
    b.average = b.average * rate + b.current * (1.0f - rate);
    rate = rateForDt(frames_ < 50 ? 0.9f : 0.992f, dt);
    b.longAverage = b.longAverage * rate + b.current * (1.0f - rate);
    const bool quiet = std::fabs(b.longAverage) < 0.001f;
    rel = quiet ? 1.0f : b.current / b.longAverage;
    att = quiet ? 1.0f : b.average / b.longAverage;
}

void MilkAudio::update(double dt) {
    if (!(dt >= 0.0)) dt = 1.0 / 60.0;
    // Oldest first.
    for (std::size_t i = 0; i < std::size_t(kAudioBuffer); ++i) {
        data_.waveL[i] = ringL_[(head_ + i) % kAudioBuffer];
        data_.waveR[i] = ringR_[(head_ + i) % kAudioBuffer];
    }
    const int count = projectM_ ? kWaveSamples : kAudioBuffer;
    spectrum(data_.waveL, count, true, data_.specL);
    spectrum(data_.waveR, count, true, data_.specR);
    std::array<float, kSpectrumSamples> bands;
    if (!projectM_ && fixed_) {  // before the alignment
        std::array<float, kSpectrumSamples> right;
        spectrum(data_.waveL, kAudioBuffer, false, bands);
        spectrum(data_.waveR, kAudioBuffer, false, right);
        for (std::size_t i = 0; i < bands.size(); ++i) bands[i] = 0.5f * (bands[i] + right[i]);
    }
    alignWaves();
    if (projectM_) {
        for (std::size_t i = 0; i < bands.size(); ++i) bands[i] = 0.5f * (data_.specL[i] + data_.specR[i]);
    } else if (!fixed_) {
        spectrum(data_.waveL, kAudioBuffer, false, bands);
    }
    updateBand(bands_[0], 0, bands, dt, data_.bass, data_.bassAtt);
    updateBand(bands_[1], 1, bands, dt, data_.mid, data_.midAtt);
    updateBand(bands_[2], 2, bands, dt, data_.treb, data_.trebAtt);
    data_.trebRaw = bands_[2].current;
    data_.vol = (data_.bass + data_.mid + data_.treb) * 0.333f;
    data_.volAtt = (data_.bassAtt + data_.midAtt + data_.trebAtt) * 0.333f;
    ++frames_;
}

// MilkDrop's AlignWaves (pluginshell.cpp, 2.25c): pick where the 480 shown samples start inside the 576 so they line
// up with last frame's, by a coarse-to-fine least-error search over 2x-downsampled copies weighted toward the middle;
// shift them to the front and zero the rest. Keeps a steady tone's waveform from jittering frame to frame.
void MilkAudio::alignWaves() {
    constexpr int kSamples = kWaveSamples, kAll = kAudioBuffer, kMaxOctaves = 10;
    const int octaves = std::min(kMaxOctaves, int(std::floor(std::log(float(kAll - kSamples)) / std::log(2.0f))));
    if (octaves < 4) return;
    int spls[kMaxOctaves], space[kMaxOctaves];
    spls[0] = kAll;
    space[0] = kAll - kSamples;
    for (int o = 1; o < octaves; ++o) {
        spls[o] = spls[o - 1] / 2;
        space[o] = space[o - 1] / 2;
    }
    if (!alignWeightsReady_) {
        alignWeightsReady_ = true;
        alignWeights_.assign(std::size_t(kMaxOctaves) * kAll, 0.0f);
        for (int o = 0; o < octaves; ++o) {
            const int compare = spls[o] - space[o];
            float* w = &alignWeights_[std::size_t(o) * kAll];
            for (int n = 0; n < compare; ++n) {
                float x = n < compare / 2 ? float(n * 2) / float(compare) : float((compare - 1 - n) * 2) / float(compare);
                x = (x - 0.8f) * 5.0f + 0.8f;
                w[n] = std::clamp(x, 0.0f, 1.0f);
            }
            int n = 0;
            while (n < compare && w[n] == 0) ++n;
            firstWeight_[std::size_t(o)] = n;
            n = compare - 1;
            while (n >= 0 && w[n] == 0) --n;
            lastWeight_[std::size_t(o)] = n;
        }
    }
    std::array<float, kAudioBuffer>* waves[2] = {&data_.waveL, &data_.waveR};
    int offset[2] = {0, 0};
    static thread_local float tNew[kMaxOctaves][kAudioBuffer], tOld[kMaxOctaves][kAudioBuffer];
    for (int ch = 0; ch < 2; ++ch) {
        const std::array<float, kAudioBuffer>& wave = *waves[ch];
        std::copy(wave.begin(), wave.end(), tNew[0]);
        for (int i = 0; i < kSamples; ++i) tOld[0][i] = oldWave_[std::size_t(ch)][std::size_t(i + prevOffset_[std::size_t(ch)])];
        for (int o = 1; o < octaves; ++o) {
            for (int n = 0; n < spls[o]; ++n) {
                tNew[o][n] = 0.5f * (tNew[o - 1][n * 2] + tNew[o - 1][n * 2 + 1]);
                tOld[o][n] = 0.5f * (tOld[o - 1][n * 2] + tOld[o - 1][n * 2 + 1]);
            }
        }
        int n1 = 0, n2 = space[octaves - 1];
        for (int o = octaves - 1; o >= 0; --o) {
            const float* w = &alignWeights_[std::size_t(o) * kAll];
            int best = -1;
            float bestErr = 0;
            for (int n = n1; n < n2; ++n) {
                float err = 0;
                for (int i = firstWeight_[std::size_t(o)]; i <= lastWeight_[std::size_t(o)]; ++i)
                    err += std::fabs((tNew[o][i + n] - tOld[o][i]) * w[i]);
                if (best == -1 || err < bestErr) {
                    best = n;
                    bestErr = err;
                }
            }
            if (o > 0) {
                n1 = std::max(0, best * 2 - 1);
                n2 = std::min(space[o - 1], best * 2 + 2 + 1);
            } else {
                offset[ch] = std::max(0, best);
            }
        }
    }
    for (int ch = 0; ch < 2; ++ch) {
        std::array<float, kAudioBuffer>& wave = *waves[ch];
        oldWave_[std::size_t(ch)] = wave;
        prevOffset_[std::size_t(ch)] = offset[ch];
        if (offset[ch] > 0) {
            for (int i = 0; i < kSamples; ++i) wave[std::size_t(i)] = wave[std::size_t(i + offset[ch])];
            std::fill(wave.begin() + kSamples, wave.end(), 0.0f);
        }
    }
}

}  // namespace reforce::milk
