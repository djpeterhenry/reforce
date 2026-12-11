#pragma once
// reforce extension (PLAN 5O.5): breakdowns, build-ups and drops, from the low end on the beat clock.
//
//   breakdown  the low end averaged over the last `breakdownBeats` beats falls below `breakdownLevel` x its usual
//              level (a slow average over full stretches; an average, so a kick left on the one, as in 2-step garage
//              breakdowns, does not hide it)
//   build      during a breakdown: 0 at its start, rising to 1 over `buildBeats` beats (the tension a scene can use)
//   drop       during a breakdown, the low end (averaged over about half a beat, updated every step) comes back
//              `dropFraction` of the way from the breakdown's own level to the usual one, and above `peakMargin` x the
//              loudest moment of the breakdown so far (a kick left on the one inside a breakdown is not the drop), after
//              at least `minBreakdownBeats`, with at least `minMissing` beats' worth of energy missing over the last
//              `armBeats` (bar averages of the lower of low end and kick against usual: a shallow 2-bar dip inside a
//              full section is a break, not a drop) and, optionally, the kick hit this beat (`kickLevel`)
//   new hits   a drop also when hits are newly happening in many bands on the one: in at least `hitsBands` of the 8
//              band levels (AudioFrame::bands), the downbeat's hits (rises) at least `hitsRatio` x their rate over the
//              4 bars before (without the last 2 beats: a pickup) and `hitsFloor` x a usual beat's, judged once,
//              `hitsMinElapsed` into the beat, with the low end there (`hitsLowLevel` x usual), only on every
//              `hitsPhraseBars`-th bar (8) of the song's grid (else of the phrase). Drums, percussion and stabs
//              dropping on a bassline that came in first (Ruso "The Word" 0:31.5, 3:08.8). Not on 4-bar lines: new
//              hits are common, so at four times the downbeats it either fires falsely or misses Ruso
//   chorus     a drop also on a phrase start rekordbox calls a Chorus (DropInput::chorus) when the low end there is
//              back to `chorusLevel` x usual from a last `chorusBeats` at most `chorusFrom` x usual, and now
//              `chorusRatio` x that: a step that need not come back all the way, nor from as low
//   step       a drop also on a line when the low end is back to `stepLevel` x usual from a lower stretch (the last
//              `stepBeats` at most `stepFrom` x usual, and now `stepRatio` x that), breakdown or not: a rise in energy
//   timing     with bar lines (Link) a drop lands on a downbeat: within the first `barGate` beats of a bar; bass back
//              later in a bar (a pickup on beats 3-4) waits for the next downbeat. With the song's own grid (the deck's
//              beatgrid from rkbx_link; else the phrase lines: a deck start, set by hand or found: sync/PhraseClock)
//              only on every `phraseBars`-th bar: all of Peter's
//              reviewed drops are on 4-bar lines, 89 % on 8-bar lines. Off them, on a downbeat, only a deep breakdown's
//              unmistakable return drops (`offLineMissing`, `offLineMargin`): some songs drop on odd bars. A song
//              with trusted rekordbox phrases drops only on its phrase starts instead (DropInput::startsOnly). A return held for the line fires there only if it came
//              back in the bar before it (`maxHoldBeats`: a pickup); earlier, it has been back too long. Optionally (`offGridMargin`, off) an
//              unmistakable drop off those lines fires and the detector's own phrase lines follow from there. After a
//              drop it rests `restBeats`
//   no drop    a breakdown ends quietly when its last `breakdownBeats` beats average back above the drop level without
//              a drop (a short dip, or a return the drop tests rejected), when its last 8 beats average `endLevel` x
//              usual (a lighter section, not a breakdown), or after `maxBreakdownBeats` (the usual level was too high:
//              it takes the level it settled at). A lighter stretch inside it (>= 8 beats above `breakdownLevel`) and
//              quiet again: its level and loudest moment start over
// The input is AudioFrame::low, the raw amplitude of 20-150 Hz (kick and bass), not BASS: BASS is 4 x LEVEL, the
// whole spectrum after G-Force's per-band auto-gain (7.4 s release), which turns a breakdown's pads back up within
// seconds. The kick is the low end's rises within a beat. Tuned 2026-11-29 on Peter's reviews of 20 recently played
// songs in tools/drop_review (each started as if a mix were already playing at its level).
//
// Outputs SYNC_BUILD (0..1) and SYNC_DROP (1 at a drop, decaying over one bar). Without a beat clock the beats are
// counted at 120 BPM. Single-threaded (the render thread, once per sim step), pure (unit-tested without audio).

#include <limits>

#include "sync/BeatClock.hpp"

namespace reforce::sync {

struct DropConfig {
    double breakdownLevel = 0.45;  // the low end below this x usual ...
    int breakdownBeats = 4;        // ... averaged over this many beats (1..16): a breakdown
    double dropFraction = 0.7;     // the half-beat average back this far from the breakdown's level to the usual one
    int minBreakdownBeats = 8;     // a breakdown shorter than this cannot drop (the low end wobbling in a breakdown)
    double peakMargin = 1.3;       // the drop's half-beat average must also beat this x the loudest moment of the
                                   //   breakdown's finished beats (after the first breakdownBeats; 0 = off)
    int armBeats = 12;             // a drop needs, over this many beats (1..13) ...
    double minMissing = 4;         // ... at least this much missing energy, in beats (0 = off)
    double kickLevel = 0;          // a drop needs a kick this beat of at least this x a usual beat's (0 = off)
    int hitsBands = 2;             // new hits: a drop when at least this many bands (of 8) have new hits (0 = off):
    double hitsRatio = 4;          // ... this beat's hits at least this x their rate over the 4 bars before (without
                                   //   the last 2 beats: a pickup) ...
    double hitsFloor = 0.5;        // ... and at least this x a usual beat's hits in that band ...
    double hitsMinElapsed = 0.7;   // ... judged once, when this much of the downbeat's beat has passed ...
    int hitsPhraseBars = 8;        // ... only on every Nth bar of the song's grid (else the phrase) ...
    double hitsLowLevel = 0.6;     // ... with the low end there (half-beat average >= this x usual)
    double chorusLevel = 0.85;     // a Chorus start (rekordbox's phrase name; DropInput::chorus) drops also when the low
                                   //   end there is back to this x usual (0 = off; the energy step wants 1.0) ...
    double chorusFrom = 0.8;       // ... from a last chorusBeats that averaged at most this x usual (the step: .6) ...
    double chorusRatio = 2.0;      // ... and now this x their average (Peter 2026-12-09: "I like this chorus idea").
    int chorusBeats = 8;           //   52 of the 75 of Peter's drops on a phrase start are on a Chorus. Without
                                   //   chorusFrom every Chorus in a full section fired (a kick's half-beat average is
                                   //   well over its bar's); with it Nelly Furtado "Say It Right" 3:35.3 is found
    double stepFrom = 0.6;         // energy step: a drop also when, on a line (phraseBars), the low end of the last
                                   //   stepBeats averaged at most this x usual (0 = off) ...
    int stepBeats = 8;             // ... (1..16) ...
    double stepLevel = 1.0;        // ... and now (the half-beat average / beat mean) is back to this x usual ...
    double stepRatio = 1.5;        // ... and this x the last stepBeats' average; no breakdown needed (Peter 2026-12-08:
                                   //   "drops can be increases in sonic energy, not just following a breakdown").
                                   //   A half-energy section or a 1-bar gap into the full groove: Solomun "Around"
                                   //   2:55.3, Madonna "Like a Prayer" 3:52.3, Paul Kalkbrenner "Feed Your Head" 2:46.8.
                                   //   .5 found the same with fewer new drops, .7 one more with many more
    int phraseBars = 4;            // with phrase lines drops land only on every Nth bar of the phrase (0 = off) ...
    double offLineMissing = 6;     // > 0: a drop also on a downbeat off those lines (no line moves), when at least this
                                   //   much energy was missing, in beats ...
    double offLineMargin = 1.3;    // ... and the low end is back above this x the breakdown's loudest moment (Peter
                                   //   2026-12-08: "I want to move away from the 4-bar line restriction"; Pretty Pink,
                                   //   Gracie Thunder "Echo" drops on bars 73, 91 and 138 from hot cue 1; 8 / 1.6 missed
                                   //   bar 91; any downbeat at all nearly doubled the unmarked drops on reviewed songs)
    double offGridMissing = 10;    // ... unless (on a downbeat) at least this much energy was missing, in beats ...
    double offGridMargin = 0;      // ... and the low end is back above this x the breakdown's loudest moment: then the
                                   //   phrase moved (a song that drops a bar late and starts a new phrase there), and
                                   //   the detector's phrase lines follow from that bar. 0 = never off the grid (the
                                   //   default: Peter, 2026-11-29, would rather not have anything move his phrase on
                                   //   its own; marked phrase restarts do it instead; 1.6 tested well)
    double beatMean = 0.7;         // > 0: from this far into a beat, the beat's mean so far also counts as the low end
                                   //   (bass slamming back in reaches the drop level in the beat's mean before the
                                   //   half-beat average gets there, which is after barGate: then each loud beat raised
                                   //   the breakdown's loudest moment and the drop never fired; Paul Kalkbrenner "Feed
                                   //   Your Head (Robin Schulz Remix)" 4:19.7, Aphex Twin "Windowlicker (Run Jeremy XXX
                                   //   B1)" 0:54.6; 0 = off. 0.6 and 0.8 scored worse)
    double maxHoldBeats = 4;       // a return held for the next line (phraseBars) fires there only if it came back at most
                                   //   this many beats before that line's bar (the bar before: a pickup); earlier, the
                                   //   moment has passed and the breakdown ends quietly (it fired up to 2 bars late:
                                   //   The Chemical Brothers "Hey Boy Hey Girl (ARTBAT Edit)" 3:48.7; 0 = off)
    double barGate = 0.75;         // with bar lines (Link) a drop fires only this many beats into a bar; later (bass
                                   //   back on beat 3 or 4: a pickup) it waits for the next downbeat (0 = off)
    double endLevel = 0.75;        // a breakdown whose last 8 beats average this x usual without a drop ends (0 = off)
    int maxBreakdownBeats = 256;   // a breakdown this long without a drop ends and takes its level as usual (0 = never;
                                   //   the longest labeled breakdown was 46 bars)
    double buildBeats = 32;        // build rises 0 -> 1 over this many beats of breakdown
    double usualBeats = 32;        // time constant of the usual levels, beats (frozen during a breakdown)
    int restBeats = 8;             // no new breakdown this soon after a drop
    double minUsual = 0.001;       // below this (~-60 dBFS) the music is too quiet to judge
};

// One step's audio and phrase for update().
struct DropInput {
    double low = 0;                // AudioFrame::low
    const float* bands = nullptr;  // AudioFrame::bands (8 raw band amplitudes; null: none, no new-hits drops)
    int nbands = 0;
    double phraseOrigin = std::numeric_limits<double>::quiet_NaN();  // a beat where a phrase starts (NaN: unknown)
    // A beat where a 4-bar line of the playing song's own grid falls (rkbx_link: the deck's grid beat is a multiple of
    // 16 on every 4-bar line from hot cue 1, as djtools builds the grid, shifted by Peter's marked phrase restarts).
    // The phraseBars gate uses it rather than the phrase when known: right with any hot cue, through loops and jumps.
    double gridOrigin = std::numeric_limits<double>::quiet_NaN();
    // gridOrigin is the bar of the song's last phrase start (rekordbox's phrase analysis, tools/drop_review/
    // rekordbox_phrases.py): drops land only there (the phraseBars gate becomes that one bar; no off-line drops). On
    // Peter's reviewed songs 75 of 80 drops are rekordbox phrase starts, about 1 in 6 starts a drop.
    bool startsOnly = false;
    // With startsOnly: rekordbox calls the last phrase start passed a "Chorus" (chorusLevel, chorusRatio).
    bool chorus = false;
};

struct DropState {
    bool breakdown = false;
    double build = 0;          // 0..1
    double drop = 0;           // 1 at a drop, decaying over a bar
    int drops = 0;             // drops so far
    double lastDropBeat = -1;  // beat-clock beat of the last drop (-1: none)
    double usual = 0;          // the usual per-beat low end
};

class DropDetector {
public:
    explicit DropDetector(DropConfig cfg = {}) : cfg_(cfg) {}
    // One sim step of dt seconds: the beat clock's state after its update and this step's audio (and phrase).
    const DropState& update(double dt, const BeatClockState& clock, const DropInput& in);
    // The same with the low end only (AudioFrame::low).
    const DropState& update(double dt, const BeatClockState& clock, double low);
    const DropState& state() const { return state_; }
    // True on the step a drop fired.
    bool dropped() const { return fired_; }
    // A drop by hand (Peter 2026-12-03: the control panel's Drop button): fires on the next beat line, as if heard
    // (the pulse, the count, the rest after it). byHand(): the drop that just fired was one.
    void trigger() { triggerPending_ = true; }
    bool byHand() const { return fired_ && firedByHand_; }

private:
    static constexpr int kRecent = 16;  // beats of history (4 bars)
    static constexpr int kBands = 8;

    void endBeat(double low, double kick);
    void fire();
    double ringMean(const double* ring, int from, int n) const;
    bool onLine(const BeatClockState& clock, double phraseOrigin, int bars) const;
    double origin(double input) const;  // the phrase origin in use: the input's, or where an off-grid drop moved it
    bool newHits(double elapsed) const;

    DropConfig cfg_;
    DropState state_;
    BeatSource source_ = BeatSource::None;
    double beat_ = 0, ownBeat_ = 0, bpm_ = 120;
    long long curBeat_ = 0;
    bool have_ = false;
    bool fired_ = false;
    bool triggerPending_ = false, firedByHand_ = false;
    // This beat.
    double sum_ = 0, kick_ = 0, prevLow_ = 0;  // low end sum, kick (the low end's rises)
    int count_ = 0;
    double bandPrev_[kBands] = {}, bandHits_[kBands] = {};  // each band's hits (its rises)
    double beatPeak_ = 0;                                    // the loudest half-beat average
    bool heldByGate_ = false;                                // only barGate kept a drop back
    // The last beats (rings, newest at recentIdx_ - 1).
    double lowRing_[kRecent] = {}, kickRing_[kRecent] = {};
    double bandRing_[kBands][kRecent] = {};
    int recentIdx_ = 0, recentN_ = 0;
    bool haveBands_ = false;
    int bandBeats_ = 0;           // beats with band data so far (new hits need 4 bars of them)
    long long hitsChecked_ = -1;  // the beat the new-hits test last ran on (once a beat)
    // Usual levels (slow averages over full stretches).
    double usualKick_ = 0, usualBandHits_[kBands] = {};
    double missing_ = 0;  // energy missing over the last armBeats, in beats
    double ema_ = 0;      // low end averaged over about half a beat
    // The breakdown.
    double breakdownStart_ = 0;
    double restUntil_ = -1e300;
    double bdSum_ = 0;
    int bdCount_ = 0;             // per-beat low end during the breakdown
    double bdPeak_ = 0;           // the loudest half-beat average of its finished beats
    int lightBeats_ = 0;          // beats in a row above breakdownLevel inside it
    double quietSince_ = -1e300;  // where it last went quiet again after a lighter stretch
    double lastHeld_ = -1e300;    // the last beat where only barGate held a drop back
    double holdStart_ = std::numeric_limits<double>::quiet_NaN();  // where the current held return began (maxHoldBeats)
    double holdLast_ = -1e300;                                      // the last step it was held
    // An off-grid drop's phrase line, kept while the input's origin stays what it overrode (a new deck start wins).
    double movedOrigin_ = std::numeric_limits<double>::quiet_NaN(), movedFrom_ = std::numeric_limits<double>::quiet_NaN();
};

}  // namespace reforce::sync
