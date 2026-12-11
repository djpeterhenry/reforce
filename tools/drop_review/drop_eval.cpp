// reforce-drop-eval: runs one song through the app's audio Analyzer, the BeatClock (Link fed from the song's beat
// grid, as rkbx_link does live) and one or more DropDetector configurations side by side, offline and deterministic.
// tools/drop_review/drop_review.py drives it.
//
//   reforce-drop-eval [--phrase BEAT[,SECONDS...]] [--starts] [--chorus SECONDS,...] [--warm LEVEL[,KICK[,HI,DRUMS]]] AUDIO MARKERS OUT.csv CONFIG...
//
// --phrase BEAT[,SECONDS...]: a phrase starts at this grid beat (the song's start cue, as deck starts set it live), and
//          again at each of these times (Peter's phrase restarts, snapped to the nearest bar).
// --starts: those times are the song's phrase starts (rekordbox): drops only on their bars (DropInput::startsOnly).
// --chorus SECONDS,...: the starts rekordbox calls a Chorus (DropInput::chorus).
//
// MARKERS: the beat grid, "sec:beat,sec:beat,..." (>= 2 points; piecewise linear, extended past both ends).
// CONFIG:  NAME:INPUT[:key=value,key=value]   INPUT = low (AudioFrame::low, what the app uses) | bass (BASS);
//          keys are DropConfig fields (breakdownLevel, dropFraction, peakMargin, minMissing, hitsBands, phraseBars, ...).
// --warm LEVEL[,KICK[,HI,DRUMS]]: first 64 beats at LEVEL with a kick of KICK a beat (and the high band at HI with
//          DRUMS of rises a beat; no clock) before the song, as if a mix were already playing at that level
//          (live, the previous song sets the usual level; a song run cold makes its own intro look like a breakdown).
//
// stdout: "EV NAME breakdown|drop SECONDS BEAT" per event, then "END SECONDS".
// OUT.csv: every 0.1 s: t, beat, bass, low, and per config bd_NAME (0/1), build_NAME.
// OUT.csv.beats: per beat of the grid: beat, start time, mean low, mean BASS, kick (the low end's rises), hi (mean
// amplitude above 5 kHz), hiflux (its rises): for labeling and for studying what makes a drop.
// The audio file is only read (ExtAudioFile).
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "audio/Analyzer.hpp"
#include "audio/AudioFileSource.hpp"
#include "sync/BeatClock.hpp"
#include "sync/DropDetector.hpp"

using namespace reforce;

namespace {

struct Variant {
    std::string name;
    bool low = true;
    std::unique_ptr<sync::DropDetector> det;
    bool inBreakdown = false;
};

bool setKey(sync::DropConfig& c, const std::string& k, double v) {
#define F(x)                          \
    if (k == #x) {                    \
        c.x = decltype(c.x)(v);       \
        return true;                  \
    }
    F(breakdownLevel) F(breakdownBeats) F(dropFraction) F(minBreakdownBeats) F(peakMargin) F(armBeats) F(minMissing)
    F(kickLevel) F(hitsBands) F(hitsRatio) F(hitsFloor) F(hitsMinElapsed) F(hitsPhraseBars) F(hitsLowLevel)
    F(phraseBars) F(offLineMissing) F(offLineMargin) F(offGridMissing) F(offGridMargin) F(beatMean) F(maxHoldBeats) F(chorusLevel) F(chorusFrom) F(chorusRatio) F(chorusBeats) F(stepFrom) F(stepBeats) F(stepLevel) F(stepRatio) F(barGate) F(endLevel) F(maxBreakdownBeats) F(buildBeats) F(usualBeats) F(restBeats) F(minUsual)
#undef F
    return false;
}

int usage() {
    std::fprintf(stderr, "usage: reforce-drop-eval [--warm LEVEL] AUDIO MARKERS OUT.csv NAME:low|bass[:k=v,...]...\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    int a = 1;
    double warm = -1, warmKick = 0, warmHi = 0, warmDrum = 0, phrase = std::nan("");
    std::vector<double> restarts;  // seconds where a new phrase starts (snapped to the nearest bar of the grid)
    if (a + 1 < argc && std::string(argv[a]) == "--phrase") {
        std::stringstream ps(argv[a + 1]);
        std::string tok;
        for (int k = 0; std::getline(ps, tok, ','); ++k) (k == 0 ? phrase : restarts.emplace_back()) = std::atof(tok.c_str());
        a += 2;
    }
    bool startsOnly = false;
    if (a < argc && std::string(argv[a]) == "--starts") {
        startsOnly = true;
        ++a;
    }
    std::vector<double> chorus;  // the phrase starts rekordbox calls a Chorus (seconds, as in --phrase)
    if (a + 1 < argc && std::string(argv[a]) == "--chorus") {
        std::stringstream cs(argv[a + 1]);
        std::string tok;
        while (std::getline(cs, tok, ',')) chorus.push_back(std::atof(tok.c_str()));
        a += 2;
    }
    if (a + 1 < argc && std::string(argv[a]) == "--warm") {
        std::stringstream ws(argv[a + 1]);
        std::string tok;
        double* dst[] = {&warm, &warmKick, &warmHi, &warmDrum};
        for (int k = 0; k < 4 && std::getline(ws, tok, ','); ++k) *dst[k] = std::atof(tok.c_str());
        a += 2;
    }
    if (argc - a < 4) return usage();
    const std::string audioPath = argv[a], markers = argv[a + 1], outPath = argv[a + 2];

    std::vector<std::pair<double, double>> m;  // (sec, beat)
    {
        std::stringstream ss(markers);
        std::string tok;
        while (std::getline(ss, tok, ',')) {
            const auto c = tok.find(':');
            if (c == std::string::npos) return usage();
            m.emplace_back(std::stod(tok.substr(0, c)), std::stod(tok.substr(c + 1)));
        }
    }
    if (m.size() < 2) return usage();
    auto seg = [&](double t) {
        std::size_t i = 0;
        while (i + 2 < m.size() && t >= m[i + 1].first) ++i;
        return i;
    };
    auto beatAt = [&](double t) {
        const std::size_t i = seg(t);
        return m[i].second + (t - m[i].first) * (m[i + 1].second - m[i].second) / (m[i + 1].first - m[i].first);
    };
    auto bpmAt = [&](double t) {
        const std::size_t i = seg(t);
        return 60.0 * (m[i + 1].second - m[i].second) / (m[i + 1].first - m[i].first);
    };

    std::vector<Variant> vs;
    for (int k = a + 3; k < argc; ++k) {
        const std::string s = argv[k];
        const auto c1 = s.find(':');
        if (c1 == std::string::npos) return usage();
        const auto c2 = s.find(':', c1 + 1);
        Variant v;
        v.name = s.substr(0, c1);
        const std::string input = s.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
        if (input != "low" && input != "bass") return usage();
        v.low = input == "low";
        sync::DropConfig cfg;
        std::stringstream ss(c2 == std::string::npos ? std::string() : s.substr(c2 + 1));
        std::string kv;
        while (std::getline(ss, kv, ',')) {
            const auto e = kv.find('=');
            if (e == std::string::npos || !setKey(cfg, kv.substr(0, e), std::stod(kv.substr(e + 1)))) {
                std::fprintf(stderr, "unknown setting: %s\n", kv.c_str());
                return 2;
            }
        }
        v.det = std::make_unique<sync::DropDetector>(cfg);
        vs.push_back(std::move(v));
    }

    if (warm >= 0) {
        // 64 beats at the detector's own 120 BPM, 60 steps a second: each beat jumps up by the kick and falls back
        // over the beat (mean = the level, rises = the kick).
        const sync::BeatClockState none;
        // Each beat's rises are spread over m small bumps (m x a sawtooth of rise/m), enough that the shape stays
        // above 0, so the mean stays exactly the level (a song's "kick" can be several times its mean level).
        auto bumps = [](double level, double rise) {
            return level > 0 ? std::clamp(int(std::ceil(1.2 * rise / level)), 1, 15) : 1;
        };
        const int mk = bumps(warm, warmKick), mh = bumps(warmHi, warmDrum);
        for (int k = 0; k < 64 * 30; ++k) {
            const double x = double(k % 30) / 30.0;
            const double xk = x * mk - std::floor(x * mk), xh = x * mh - std::floor(x * mh);
            const double v = std::max(0.0, warm + warmKick / mk * (0.5 - xk));
            const double h = std::max(0.0, warmHi + warmDrum / mh * (0.5 - xh));
            (void)h;
            for (auto& var : vs) var.det->update(1.0 / 60.0, none, var.low ? v : 1.3);
        }
    }

    audio::AudioFileSource src;
    audio::FileOptions fo;
    fo.path = audioPath;
    if (!src.open(fo)) {
        std::fprintf(stderr, "cannot open %s\n", audioPath.c_str());
        return 1;
    }
    const double sr = src.sampleRate();
    audio::Analyzer an({}, sr);
    const std::size_t block = std::size_t(std::lround(sr / 60.0));
    const double dt = double(block) / sr;
    sync::BeatClock clock;
    FILE* out = std::fopen(outPath.c_str(), "w");
    FILE* beats = std::fopen((outPath + ".beats").c_str(), "w");
    if (!out || !beats) {
        std::fprintf(stderr, "cannot write %s\n", outPath.c_str());
        return 1;
    }
    std::fprintf(out, "t,beat,bass,low");
    for (auto& v : vs) std::fprintf(out, ",bd_%s,build_%s", v.name.c_str(), v.name.c_str());
    std::fprintf(out, "\n");
    // Plus 8 bands (20-60, 60-150, 150-400, 400-1k, 1-2.5k, 2.5-5k, 5-10k, 10-20k Hz) from the raw band amplitudes
    // (AudioFrame::fftRaw): e0..e7 the mean level over the beat, f0..f7 its rises (hits) summed over the beat.
    constexpr int kBands = 8;
    const double edges[kBands + 1] = {20, 60, 150, 400, 1000, 2500, 5000, 10000, 20000};
    std::vector<int> bandOf(an.frame().fftRaw.size(), -1);
    for (std::size_t k = 0; k < bandOf.size(); ++k)
        for (int j = 0; j < kBands; ++j)
            if (an.binCenterHz(int(k)) >= edges[j] && an.binCenterHz(int(k)) < edges[j + 1]) bandOf[k] = j;
    double bandSum[kBands] = {}, bandFlux[kBands] = {}, bandPrev[kBands] = {};
    std::fprintf(beats, "beat,t,low,bass,kick,hi,hiflux");
    for (int j = 0; j < kBands; ++j) std::fprintf(beats, ",e%d", j);
    for (int j = 0; j < kBands; ++j) std::fprintf(beats, ",f%d", j);
    std::fprintf(beats, "\n");
    // Drum measures, as the detector sees them: kick = the low end's rises (summed over the beat), hi = AudioFrame::hi
    // (5-16 kHz: hats, cymbals, snare tops), hiflux = its rises.
    double prevLow = 0, prevHi = 0, kickSum = 0, hiSum = 0, hiFluxSum = 0;

    const double dur = src.durationSeconds();
    double t = 0, nextLog = 0, lowSum = 0, bassSum = 0, beatStart = 0;
    long long curBeat = LLONG_MIN;
    int n = 0;
    while (t < dur) {
        if (!src.advance(block)) break;
        an.consume(src.ring());
        const audio::AudioFrame& f = an.analyze(dt);
        t += dt;
        sync::BeatClockInput in;
        in.linkOn = true;
        in.linkBpm = bpmAt(t);
        in.linkBeat = beatAt(t);
        in.linkQuantum = 4;
        const sync::BeatClockState& clk = clock.update(dt, in);
        const long long gb = (long long)std::floor(beatAt(t));
        if (gb != curBeat) {
            if (n > 0) {
                std::fprintf(beats, "%lld,%.3f,%.6g,%.5g,%.6g,%.6g,%.6g", curBeat, beatStart, lowSum / n, bassSum / n,
                             kickSum, hiSum / n, hiFluxSum);
                for (int j = 0; j < kBands; ++j) std::fprintf(beats, ",%.5g", bandSum[j] / n);
                for (int j = 0; j < kBands; ++j) std::fprintf(beats, ",%.5g", bandFlux[j]);
                std::fprintf(beats, "\n");
            }
            for (int j = 0; j < kBands; ++j) bandSum[j] = bandFlux[j] = 0;
            curBeat = gb;
            beatStart = t;
            lowSum = bassSum = kickSum = hiSum = hiFluxSum = 0;
            n = 0;
        }
        lowSum += f.low;
        bassSum += f.bass;
        const double hi = f.hi;
        {
            double band[kBands] = {};
            int cnt[kBands] = {};
            for (std::size_t k = 0; k < bandOf.size(); ++k)
                if (bandOf[k] >= 0) {
                    band[bandOf[k]] += double(f.fftRaw[k]) * f.fftRaw[k];
                    ++cnt[bandOf[k]];
                }
            for (int j = 0; j < kBands; ++j) {
                const double a = cnt[j] ? std::sqrt(band[j] / cnt[j]) : 0.0;
                bandSum[j] += a;
                bandFlux[j] += std::max(0.0, a - bandPrev[j]);
                bandPrev[j] = a;
            }
        }
        kickSum += std::max(0.0, double(f.low) - prevLow);
        hiSum += hi;
        hiFluxSum += std::max(0.0, hi - prevHi);
        prevLow = f.low;
        prevHi = hi;
        ++n;
        for (auto& v : vs) {
            sync::DropInput din;
            din.low = v.low ? f.low : f.bass;
            if (v.low) {
                din.bands = f.bands.data();
                din.nbands = int(f.bands.size());
            }
            din.phraseOrigin = phrase;
            double lastStart = -1;
            for (double r : restarts)  // the last restart passed: a phrase starts on its bar
                if (t >= r) {
                    din.phraseOrigin = phrase + 4.0 * std::round((beatAt(r) - phrase) / 4.0);
                    lastStart = r;
                }
            din.chorus = std::any_of(chorus.begin(), chorus.end(), [&](double c) { return std::abs(c - lastStart) < 1e-3; });
            din.gridOrigin = din.phraseOrigin;  // the song's own 4-bar grid: from the start cue (rekordbox's grid
                                                // beats are multiples of 16 there), shifted by the restarts
            din.startsOnly = startsOnly;
            const sync::DropState& st = v.det->update(dt, clk, din);
            if (st.breakdown && !v.inBreakdown) std::printf("EV %s breakdown %.3f %.3f\n", v.name.c_str(), t, clk.beat);
            if (v.det->dropped()) std::printf("EV %s drop %.3f %.3f\n", v.name.c_str(), t, clk.beat);
            v.inBreakdown = st.breakdown;
        }
        if (t >= nextLog) {
            std::fprintf(out, "%.2f,%.3f,%.4f,%.5g", t, clk.beat, f.bass, f.low);
            for (auto& v : vs) std::fprintf(out, ",%d,%.3f", v.det->state().breakdown ? 1 : 0, v.det->state().build);
            std::fprintf(out, "\n");
            nextLog += 0.1;
        }
    }
    std::printf("END %.3f\n", t);
    std::fclose(out);
    std::fclose(beats);
    return 0;
}
