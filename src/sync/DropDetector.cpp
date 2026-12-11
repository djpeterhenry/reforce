#include "sync/DropDetector.hpp"

#include <algorithm>
#include <cmath>

namespace reforce::sync {

const DropState& DropDetector::update(double dt, const BeatClockState& clock, double low) {
    DropInput in;
    in.low = low;
    return update(dt, clock, in);
}

const DropState& DropDetector::update(double dt, const BeatClockState& clock, const DropInput& in) {
    fired_ = false;
    firedByHand_ = false;
    const double low = std::isfinite(in.low) && in.low > 0 ? in.low : 0.0;
    if (!(dt >= 0) || !std::isfinite(dt)) dt = 0;
    // The beat count: the clock's when it has a source, else our own at 120 BPM. A new source restarts the
    // per-beat bookkeeping (the usual levels carry over: it is the same music).
    if (clock.source != BeatSource::None) {
        if (clock.source != source_) have_ = false;
        beat_ = clock.beat;
        if (clock.bpm > 0) bpm_ = clock.bpm;
    } else {
        if (source_ != BeatSource::None) have_ = false;
        ownBeat_ += dt * 2.0;
        beat_ = ownBeat_;
        bpm_ = 120;
    }
    source_ = clock.source;
    // The drop pulse: down to 1/e over one bar.
    state_.drop *= std::exp(-dt / std::max(0.1, 4.0 * 60.0 / bpm_));

    const long long b = (long long)std::floor(beat_);
    bool newBeat = false;
    if (!have_) {
        curBeat_ = b;
        have_ = true;
        sum_ = kick_ = 0;
        count_ = 0;
    }
    if (b != curBeat_) {
        newBeat = true;
        if (count_ > 0 && b > curBeat_ && b - curBeat_ <= 8) endBeat(sum_ / count_, kick_);
        curBeat_ = b;
        sum_ = kick_ = 0;
        for (double& h : bandHits_) h = 0;
        count_ = 0;
        beatPeak_ = 0;
        heldByGate_ = false;
    }
    sum_ += low;
    ++count_;
    kick_ += std::max(0.0, low - prevLow_);  // the low end's rises this beat: the kick
    prevLow_ = low;
    const bool bands = in.bands && in.nbands >= kBands;
    if (bands) {
        for (int j = 0; j < kBands; ++j) {
            const double a = std::isfinite(in.bands[j]) ? std::max(0.0, double(in.bands[j])) : 0.0;
            if (haveBands_) bandHits_[j] += std::max(0.0, a - bandPrev_[j]);  // each band's rises: its hits
            bandPrev_[j] = a;
        }
        haveBands_ = true;
    }
    ema_ += (1.0 - std::exp(-2.0 * dt * bpm_ / 60.0)) * (low - ema_);  // time constant: half a beat

    // A drop by hand (trigger): on the beat line.
    if (triggerPending_ && newBeat) {
        triggerPending_ = false;
        firedByHand_ = true;
        fire();
        return state_;
    }

    // With bar lines (Link) a drop lands on a downbeat (the first barGate beats of a bar) and, with phrase lines, on
    // every phraseBars-th bar of the phrase.
    const double phraseOrigin = origin(in.phraseOrigin);
    // The lines drops land on: the song's own grid when known, else the phrase.
    const double lines = std::isfinite(in.gridOrigin) ? in.gridOrigin : phraseOrigin;
    // The song's phrase starts (rekordbox): only the bar of the last start passed is a line, not every phraseBars-th.
    const bool startsOnly = in.startsOnly && std::isfinite(in.gridOrigin);
    const bool onBar = onLine(clock, lines, startsOnly ? 1 << 30 : cfg_.phraseBars);
    const bool onDownbeat = onLine(clock, std::numeric_limits<double>::quiet_NaN(), 0);
    // New hits: once a beat, hitsMinElapsed into it, on every hitsPhraseBars-th bar.
    const double elapsed = beat_ - std::floor(beat_);
    if (bands && cfg_.hitsBands > 0 && elapsed >= cfg_.hitsMinElapsed && hitsChecked_ != curBeat_ &&
        onLine(clock, lines, cfg_.hitsPhraseBars)) {
        hitsChecked_ = curBeat_;
        if (newHits(elapsed)) {
            fire();
            return state_;
        }
    }
    // The low end now: the half-beat average, or (beatMean) the beat's mean so far once far enough into it.
    const double now = cfg_.beatMean > 0 && elapsed >= cfg_.beatMean && count_ > 0 ? std::max(ema_, sum_ / count_) : ema_;
    // A Chorus start (rekordbox): on its bar, the low end back near full and clearly up on the bars before it.
    if (cfg_.chorusLevel > 0 && startsOnly && in.chorus && onBar && beat_ >= restUntil_ &&
        state_.usual >= cfg_.minUsual && recentN_ >= std::clamp(cfg_.chorusBeats, 1, kRecent)) {
        const double before = ringMean(lowRing_, 1, std::clamp(cfg_.chorusBeats, 1, kRecent));
        if (before <= cfg_.chorusFrom * state_.usual && now >= cfg_.chorusLevel * state_.usual &&
            now >= cfg_.chorusRatio * before) {
            fire();
            return state_;
        }
    }
    // An energy step: on a line, the low end back near full from a clearly lower stretch, breakdown or not.
    if (cfg_.stepFrom > 0 && onBar && beat_ >= restUntil_ && state_.usual >= cfg_.minUsual &&
        recentN_ >= std::clamp(cfg_.stepBeats, 1, kRecent)) {
        const double before = ringMean(lowRing_, 1, std::clamp(cfg_.stepBeats, 1, kRecent));
        if (before <= cfg_.stepFrom * state_.usual && now >= cfg_.stepLevel * state_.usual &&
            now >= cfg_.stepRatio * before) {
            fire();
            return state_;
        }
    }
    if (state_.breakdown) {
        beatPeak_ = std::max(beatPeak_, now);
        state_.build = std::clamp((beat_ - breakdownStart_) / std::max(1.0, cfg_.buildBeats), 0.0, 1.0);
        const double level = bdCount_ > 0 ? bdSum_ / bdCount_ : cfg_.breakdownLevel * state_.usual;
        const double threshold = level + cfg_.dropFraction * (state_.usual - level);
        // Louder than any moment of the breakdown so far (its first beat aside): a kick left on the one inside a
        // breakdown is not the drop.
        const bool aboveBreakdown = cfg_.peakMargin <= 0 || now > cfg_.peakMargin * bdPeak_;
        // Enough energy missing over the last armBeats (a shallow dip inside a full section is a break, not a drop),
        // and (optionally) the kick has hit this beat.
        const bool deepEnough = cfg_.minMissing <= 0 || missing_ >= cfg_.minMissing;
        const bool kicked = cfg_.kickLevel <= 0 || usualKick_ <= 0 || kick_ >= cfg_.kickLevel * usualKick_;
        const bool ready = beat_ - breakdownStart_ >= cfg_.minBreakdownBeats && now > threshold && aboveBreakdown &&
                           deepEnough && kicked;
        // Off the phrase grid but on a downbeat: only an unmistakable drop, and then the phrase moved here.
        const bool offGrid = ready && !onBar && onDownbeat && cfg_.offGridMargin > 0 && std::isfinite(phraseOrigin) &&
                             missing_ >= cfg_.offGridMissing && now > cfg_.offGridMargin * bdPeak_;
        // Off the lines but on a downbeat, unmistakable: a drop there, the lines stay where they are.
        const bool offLine = ready && !onBar && !offGrid && onDownbeat && !startsOnly && cfg_.offLineMissing > 0 &&
                             missing_ >= cfg_.offLineMissing && now > cfg_.offLineMargin * bdPeak_;
        if (ready && !onBar && !offGrid && !offLine) {
            heldByGate_ = true;
            // A held return's run: it starts again after a gap longer than barGate + a beat.
            if (!std::isfinite(holdStart_) || beat_ - holdLast_ > std::max(1.0, cfg_.barGate) + 1.0) holdStart_ = beat_;
            holdLast_ = beat_;
        }
        // Held since before the bar before this line: the low end has been back too long for this to be the drop.
        const bool late = ready && onBar && !offGrid && cfg_.maxHoldBeats > 0 && clock.quantum > 0 &&
                          std::isfinite(holdStart_) && beat_ - holdLast_ <= std::max(1.0, cfg_.barGate) + 1.0 &&
                          clock.quantum * std::floor(beat_ / clock.quantum + 1e-6) - holdStart_ > cfg_.maxHoldBeats;
        if (late) {
            state_.breakdown = false;
            state_.build = 0;
            holdStart_ = std::numeric_limits<double>::quiet_NaN();
        } else if (ready && (onBar || offGrid || offLine)) {
            if (offGrid && clock.quantum > 0) {
                movedOrigin_ = clock.quantum * std::floor(beat_ / clock.quantum + 1e-6);
                movedFrom_ = in.phraseOrigin;
            }
            fire();
        }
    } else {
        state_.build = 0;
    }
    return state_;
}

bool DropDetector::onLine(const BeatClockState& clock, double phraseOrigin, int bars) const {
    if (cfg_.barGate > 0 && clock.bars && clock.quantum > 0 &&
        beat_ - clock.quantum * std::floor(beat_ / clock.quantum) >= cfg_.barGate)
        return false;
    if (bars <= 1 || !clock.bars || clock.quantum <= 0 || !std::isfinite(phraseOrigin)) return true;
    const double bar = std::floor((beat_ - phraseOrigin) / clock.quantum + 1e-6);
    return std::fmod(std::fmod(bar, double(bars)) + bars, double(bars)) < 0.5;
}

double DropDetector::origin(double input) const {
    // An off-grid drop moved the phrase: its bar, as long as the input still gives the origin it overrode.
    if (std::isfinite(movedOrigin_) && std::isfinite(input) && std::isfinite(movedFrom_) &&
        std::abs(input - movedFrom_) < 1e-6)
        return movedOrigin_;
    return input;
}

bool DropDetector::newHits(double elapsed) const {
    if (recentN_ < kRecent || bandBeats_ < kRecent || beat_ < restUntil_ || state_.usual < cfg_.minUsual ||
        ema_ < cfg_.hitsLowLevel * state_.usual)
        return false;
    int fresh = 0;
    for (int j = 0; j < kBands; ++j) {
        if (usualBandHits_[j] <= 0) continue;
        double before = 0;  // the 4 bars before, without the last 2 beats (a pickup)
        for (int i = 3; i <= kRecent; ++i) before += bandRing_[j][(recentIdx_ - i + kRecent) % kRecent];
        before /= kRecent - 2;
        const double rate = bandHits_[j] / std::max(elapsed, 1e-3);
        if (rate >= cfg_.hitsRatio * before && rate >= cfg_.hitsFloor * usualBandHits_[j]) ++fresh;
    }
    return fresh >= cfg_.hitsBands;
}

void DropDetector::fire() {
    state_.breakdown = false;
    state_.build = 0;
    state_.drop = 1;
    ++state_.drops;
    state_.lastDropBeat = beat_;
    restUntil_ = beat_ + cfg_.restBeats;
    recentN_ = 0;
    missing_ = 0;
    fired_ = true;
}

double DropDetector::ringMean(const double* ring, int from, int n) const {
    // The mean of n ring entries, from the from-th newest (1 = the newest) back; fewer if the ring is shorter.
    double m = 0;
    int c = 0;
    for (int i = from; i < from + n && i <= recentN_; ++i, ++c) m += ring[(recentIdx_ - i + kRecent) % kRecent];
    return c > 0 ? m / c : 0.0;
}

void DropDetector::endBeat(double e, double kick) {
    const double usual = state_.usual;
    lowRing_[recentIdx_] = e;
    kickRing_[recentIdx_] = kick;
    for (int j = 0; j < kBands; ++j) bandRing_[j][recentIdx_] = bandHits_[j];
    if (haveBands_) bandBeats_ = std::min(bandBeats_ + 1, 1 << 20);
    recentIdx_ = (recentIdx_ + 1) % kRecent;
    recentN_ = std::min(recentN_ + 1, kRecent);
    // The breakdown's window: the mean of the last breakdownBeats (a kick left on the one in a breakdown, as in 2-step
    // garage, does not break the run).
    const int n = std::clamp(cfg_.breakdownBeats, 1, kRecent);
    const double mean = ringMean(lowRing_, 1, n);
    // The energy missing over the last armBeats, in beats: per beat, 1 - the bar (4 beats) ending there against
    // usual, the lower of low end and kick. Bar averages, so an uneven groove (loud and quiet beats) is not "missing".
    missing_ = 0;
    if (usual > 0) {
        const int na = std::min(std::clamp(cfg_.armBeats, 1, kRecent - 3), recentN_);
        for (int i = 1; i <= na; ++i) {
            double en = ringMean(lowRing_, i, 4) / usual;
            if (usualKick_ > 0) en = std::min(en, ringMean(kickRing_, i, 4) / usualKick_);
            missing_ += std::max(0.0, 1.0 - en);
        }
    }
    if (!state_.breakdown) {
        // The usual levels follow full stretches only (a breakdown is not "usual").
        const double k = 1.0 - std::exp(-1.0 / std::max(1.0, cfg_.usualBeats));
        if (usual <= 0) {
            state_.usual = e;
            usualKick_ = kick;
        } else if (mean >= cfg_.breakdownLevel * usual) {
            state_.usual += k * (e - usual);
            usualKick_ += k * (kick - usualKick_);
        }
        if (haveBands_ && (usual <= 0 || mean >= cfg_.breakdownLevel * usual))
            for (int j = 0; j < kBands; ++j) {
                double& u = usualBandHits_[j];
                u = u <= 0 ? bandHits_[j] : u + k * (bandHits_[j] - u);
            }
        const bool quiet = usual >= cfg_.minUsual && recentN_ >= n && mean < cfg_.breakdownLevel * usual;
        if (quiet && beat_ >= restUntil_) {
            state_.breakdown = true;
            breakdownStart_ = double(curBeat_ - n + 1);
            bdSum_ = mean * n;
            bdCount_ = n;
            bdPeak_ = 0;
            lightBeats_ = 0;
            quietSince_ = -1e300;
            lastHeld_ = -1e300;
            holdStart_ = std::numeric_limits<double>::quiet_NaN();
            holdLast_ = -1e300;
        }
        return;
    }
    // Back to full for breakdownBeats without a drop (a short dip, or a return the drop tests reject): the breakdown
    // is over, quietly. (Not while barGate holds a drop for the next line: those loud beats are the drop arriving.)
    const double level = bdCount_ > 0 ? bdSum_ / bdCount_ : cfg_.breakdownLevel * usual;
    const double threshold = level + cfg_.dropFraction * (usual - level);
    if (heldByGate_) lastHeld_ = double(curBeat_);
    const bool holding = double(curBeat_) - lastHeld_ < std::max(1.0, cfg_.barGate) + 4.0;
    // A breakdown that never drops (the usual level was too high, e.g. after a much bassier song) ends after
    // maxBreakdownBeats and takes the level it settled at as usual.
    const bool tooLong =
        cfg_.maxBreakdownBeats > 0 && double(curBeat_) - breakdownStart_ >= double(cfg_.maxBreakdownBeats);
    if (tooLong) {
        const double settled = std::max(mean, level);
        if (usual > 0) usualKick_ *= settled / usual;
        state_.usual = settled;
    }
    // Or back above endLevel x usual over the last 8 beats: whatever this is, it is no longer a breakdown (a lighter
    // section between the breakdown level and the drop level would otherwise keep it).
    const bool over = cfg_.endLevel > 0 && recentN_ >= 8 && !holding && ringMean(lowRing_, 1, 8) >= cfg_.endLevel * usual;
    if ((recentN_ >= n && mean > threshold && !holding) || over || tooLong) {
        state_.breakdown = false;
        state_.build = 0;
        return;
    }
    // A lighter stretch inside the breakdown (>= 8 beats above breakdownLevel) and then quiet again: its level and
    // loudest moment start over, so the lighter stretch's peaks do not block the drop after the next quiet part.
    if (mean >= cfg_.breakdownLevel * usual) {
        ++lightBeats_;
    } else {
        if (lightBeats_ >= 8) {
            bdSum_ = 0;
            bdCount_ = 0;
            bdPeak_ = 0;
            quietSince_ = double(curBeat_);
        }
        lightBeats_ = 0;
    }
    bdSum_ += e;
    ++bdCount_;
    // The loudest moment of finished beats (after the first breakdownBeats), for peakMargin. A beat where only
    // barGate held the drop back is the drop arriving, not the breakdown.
    if (double(curBeat_) - std::max(breakdownStart_, quietSince_) >= double(n) && !heldByGate_)
        bdPeak_ = std::max(bdPeak_, beatPeak_);
}

}  // namespace reforce::sync
