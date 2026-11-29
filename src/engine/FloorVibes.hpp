#pragma once
// reforce extension (PLAN 5P, docs/dancers-design.md "Floor vibes"): which look the dancers' disco floor has.
//
// A vibe is one way of lighting the tiles (a chase, a slow color wash, sweeping beams, ...). Within a vibe the tiles
// stay lively on the beat; the vibe itself holds for `holdBars` (reforce.Dancer.FloorHold, 8) and changes only on a
// line of the phrase-aligned bar count (multiples of 16 bars for holds of 16 or more; shorter holds on their own grid
// of 1, 2, 4 or 8 bars: the default changes on 8-bar lines). The next vibe comes from a shuffled bag of the allowed
// ones (reforce.Dancer.FloorVibes) but Chill (picked by hand, or a breakdown's; in the bag only when it is the only one
// allowed), never the one just shown. Optionally (reforce.Dancer.FloorMusic, off by default: Peter 2026-11-28) the music steps in: a breakdown
// (build rising) dims the floor to Chill on the next bar line, and a drop cuts straight to a new vibe (after that
// Chill, or once the vibe has held 8 bars). Peter 2026-11-27: "make the dance floor less repetitive. Can stay on one
// vibe longer, and maybe make up some more vibes."
//
// Pure and deterministic (a seeded RNG, the music clock only): the render side (render/DancerPipeline floor_fs) draws
// the vibe and fades from the previous one.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace reforce::engine {

enum class FloorVibe : std::uint8_t {
    Checker,     // alternate tiles flip on every beat (the first floor's look)
    Chase,       // lit stripes run across the floor a tile per beat
    Ripple,      // rings of light run out from a point on the beat
    Confetti,    // random tiles light on every beat
    Twinkle,     // sparse tiles glow up and fade on their own slow clocks, a few flash on the beat
    Wash,        // the whole floor in one slow color wash that breathes with the beat
    Beams,       // two broad beams sweep across the floor, a sweep every two bars
    Breathe,     // 2x2 blocks of tiles breathe in and out in turn, once a bar
    Chill,       // near dark, a faint slow glow (by hand or for breakdowns; not in the rotation)
};
inline constexpr int kFloorVibeCount = 9;
inline constexpr std::uint32_t kAllFloorVibes = (1u << kFloorVibeCount) - 1;
// reforce.Dancer.FloorLights: how bright the lit tiles are, 1 = full (the floor before 2026-11-27), lower = subtler
// (the glossy reflection shows more). The default is the subtler look; 1 brings the old brightness back.
inline constexpr double kDefaultFloorLights = 0.9;
inline constexpr int kDefaultFloorHold = 8;  // reforce.Dancer.FloorHold: bars a vibe holds at least

const char* floorVibeName(FloorVibe v);   // "checker", for settings and commands
const char* floorVibeLabel(FloorVibe v);  // "Checker", for people
std::optional<FloorVibe> parseFloorVibe(std::string_view name);
// "all", or a comma list of vibe names (spaces and case ignored) -> a mask of FloorVibe bits; nullopt when a name is
// unknown or nothing is listed.
std::optional<std::uint32_t> parseFloorVibeList(std::string_view list);
std::string floorVibeListText(std::uint32_t mask);  // "all" or "checker,wash,..."
std::string floorVibeNames();  // "checker, chase, ...", for messages

// What the floor shows now: `vibe`, faded in over `from` (fade 0 = all `from` .. 1 = all `vibe`), each with its own
// variation seed 0..1 (a direction, a hue, a center: the same vibe looks a little different each time it comes up).
struct FloorVibeView {
    FloorVibe vibe = FloorVibe::Checker;
    FloorVibe from = FloorVibe::Checker;
    float fade = 1.0f;
    float seed = 0.0f;
    float fromSeed = 0.0f;
};

class FloorVibeScheduler {
public:
    static constexpr int kPhraseBars = 16;       // vibes change on these lines (holds of 16 bars or more)
    static constexpr double kDropHoldBars = 8;   // a drop changes a vibe that has held this long (a breakdown's Chill: any time)
    static constexpr double kBreakdownBuild = 0.1;  // in a breakdown once build reaches this (a few beats in)

    explicit FloorVibeScheduler(std::uint32_t seed = 1);

    void setHoldBars(int bars);         // 1..128 (reforce.Dancer.FloorHold)
    int holdBars() const { return hold_; }
    void setAllowed(std::uint32_t mask);  // FloorVibe bits; 0 = all (reforce.Dancer.FloorVibes)
    std::uint32_t allowed() const { return allowed_; }
    void setMusicEvents(bool on) { music_ = on; }  // breakdowns and drops change the vibe (default off)
    bool musicEvents() const { return music_; }
    // Show this vibe until auto again (beatset dancevibe NAME | auto): takes over at once, with a short fade.
    void force(std::optional<FloorVibe> v);
    std::optional<FloorVibe> forced() const { return forced_; }

    // Once per sim step: the running beat and bar counts (bar lines aligned to the phrase), and the drop detector's
    // build (0..1 through a breakdown) and drop (1 at a drop, decaying).
    const FloorVibeView& step(double beat, double bar, double build, double drop);
    const FloorVibeView& view() const { return view_; }
    // The bar the current vibe started on (for tests and the panel).
    double startBar() const { return startBar_; }
    // The grid vibes change on: kPhraseBars for holds of 16 bars or more, else the hold rounded down to 1, 2, 4 or 8.
    int gridBars() const;

private:
    FloorVibe pick();
    void change(FloorVibe v, double beat, double bar, double fadeBeats);
    float nextUnit();

    std::uint32_t rng_;
    int hold_ = kDefaultFloorHold;
    std::uint32_t allowed_ = kAllFloorVibes;
    bool music_ = false;
    std::optional<FloorVibe> forced_;
    bool started_ = false;
    double startBar_ = 0, startBeat_ = 0, fadeBeats_ = 2;
    long long lastCell_ = 0, lastBar_ = 0;
    double lastDrop_ = 0;
    FloorVibe beforeChill_ = FloorVibe::Checker;  // the vibe a breakdown interrupted (not picked right after)
    bool breakChill_ = false;  // Chill showing because of a breakdown (leaves on the next line once it is over)
    std::uint8_t bag_[kFloorVibeCount] = {};
    int bagN_ = 0, bagAt_ = 0;
    FloorVibeView view_;
};

}  // namespace reforce::engine
