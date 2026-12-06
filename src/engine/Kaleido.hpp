#pragma once
// reforce extension (docs/kaleidoscope.md, Peter 2026-12-05: "I'd also like to explore kaleidoscope rendering"): the
// visuals seen through a kaleidoscope (Mesh="kaleido"). The CPU side: the load-time settings and the motion (the
// turn, the beat's pump, the drop's burst, the drift of the part of the picture that is mirrored). The GPU side is
// render/KaleidoPipeline, laid over the colorized frame right after colorize (the color video layer and the color
// sprites are folded too; bubbles, the shatter pane, the dancers and the camera backdrop go on top, unfolded).
//
// Two kinds (`Kind`):
//   - mirror: a classic mirror kaleidoscope. Two mirrors (`Mirr` 2): `Segs` wedge pairs round the middle (2 Segs
//     pieces, each the next one's mirror image). Three mirrors (`Mirr` 3): the triangle tube of a toy kaleidoscope,
//     an equilateral triangle mirrored over the whole frame (no center).
//   - gem: the picture through the table of a giant round brilliant. `Cut` sectors (8: a standard brilliant). The
//     pavilion's facets underneath mirror the picture into 2 Cut wedges (its main facets) with an extra mirror in its
//     lower girdle facets near the rim; the crown's facets over it (the table in the middle, then the stars, the
//     kites and the upper girdle facets) each shift what they show a little their own way, so the copies break up into
//     facets. Facet edges catch the light, colors split at them (dispersion), facets flash as the stone turns and glint
//     on the beat. `Gem` colors the stone (clear, ruby, sapphire, emerald, amethyst).
// `Size` (frame heights; 0 = the whole frame) limits either to a round disc over the visuals: the eyepiece of a
// kaleidoscope, or the stone's girdle.
//
// Music (the beat clock's beats, else 120 BPM from the start):
//   - the turn: `Spin` rad/s, faster in a build (up to 3x); on each beat it clicks on by `Tick` rad (eased over the
//     first quarter beat), like a hand turning the tube; a drop kicks it round (2.4 rad over ~1.5 s, Brst);
//   - the pump: on each beat the copies swell by `Pump` and settle (a lub on the beat, decaying over the beat);
//   - a build pushes in (the copies grow up to 25 %) and ticks sparkles on the 16ths;
//   - a drop (SYNC_DROP, 1 at the drop and decaying over a bar) bursts the gem's facets apart (their shifts swell, so
//     the copies fly apart and settle back over the bar) and flares the edges and seams; Brst scales it.
// Deterministic: the frame is a function of the clock's beat, the drop and the seconds since the start (the turn is
// integrated step by step, the beat's click and the drop's kick are closed-form), so it hardly depends on the frame
// rate. No allocations.

#include <cstdint>
#include <optional>
#include <string>

namespace reforce::engine::kaleido {

enum class Kind { Mirror, Gem };
enum class Gem { Clear, Ruby, Sapphire, Emerald, Amethyst };

std::optional<Kind> parseKind(const std::string& s);  // "mirror" | "gem" ("" = mirror)
std::optional<Gem> parseGem(const std::string& s);    // "clear" | "diamond" | "ruby" | ... ("" = clear)
const char* kindName(Kind k);
const char* gemName(Gem g);

inline constexpr int kMinSegs = 2, kMaxSegs = 16;
inline constexpr int kMinCut = 5, kMaxCut = 16;

// Load time (the scene's Kind, Mirr, Segs, Cut, Gem, Seed).
struct Settings {
    Kind kind = Kind::Mirror;
    int mirrors = 2;   // mirror: 2 (wedges) or 3 (triangles)
    int segs = 6;      // mirror with 2 mirrors: wedge pairs
    int cut = 8;       // gem: sectors round the stone
    Gem gem = Gem::Clear;
    std::uint64_t seed = 0;
};
Settings clampSettings(Settings s);

// Per frame (the scene's keys).
struct Controls {
    double spin = 0.12;   // Spin: rad/s
    double tick = 0.05;   // Tick: rad turned on each beat
    double pump = 0.04;   // Pump: the copies swell this much on the beat
    double drift = 0.12;  // Drft: how far the mirrored part of the picture wanders (frame heights)
    double zoom = 1.0;    // Zoom: the copies' size (1: the visuals' own scale)
    double burst = 1.0;   // Brst: how hard a drop kicks the turn and bursts the facets (0..2)
};

struct Clock {
    bool on = false;
    double beat = 0, build = 0, drop = 0;
};

// What the pipeline draws this frame (the motion; the scene's look keys are added by SolidRun).
struct Frame {
    double angle = 0;          // the turn (radians)
    double cx = 0, cy = 0;     // the mirrored part's middle, frame heights from the frame's middle (y down)
    double zoom = 1;           // the copies' size, with the pump and a build's push
    double pump = 0;           // 0..1 the beat's swell (for the glints)
    double flare = 0;          // 0..1 a drop's flare
    double burst = 0;          // 0..2 a drop's burst of the facets
    double build = 0;          // 0..1
    double beat = 0;           // the clock's beat (or 120 BPM from the start)
    std::int64_t line16 = 0;   // the 16th line (a build's sparkle ticks)
};

// The look (the scene's per-frame keys and the object's fade), for the pipeline.
struct Look {
    Kind kind = Kind::Mirror;
    int mirrors = 2, segs = 6, cut = 8;
    Gem gem = Gem::Clear;
    float size = 0;      // Size: the disc's radius (frame heights); 0 = the whole frame
    float bend = 1;      // Bend: the gem's crown facets shift what they show (x this)
    float disp = 1;      // Disp: colors split at the facets (dispersion) x this
    float seam = 1;      // Seam: the mirrors' seams / the facets' edges x this
    float sparkle = 1;   // Sprk: the facets' flashes and glints x this
    float tint = 0;      // Tint: the stone's color pulled towards the ColorMap's (0..1)
    float tintColor[3] = {1, 1, 1};  // the ColorMap's color at .8 (set by the Visualizer)
    float opacity = 1;   // the object's fade: the picture folds in and out
    bool opaque = false; // ColorKey 0: opaque in the Syphon alpha inside the disc
};

class Player {
public:
    Player(const Settings& s, double startTime);
    // Steps to `t` (seconds). Junk (NaN, inf, huge) is clamped or read as no clock.
    const Frame& step(double t, const Clock& clk, const Controls& c);
    const Frame& frame() const { return f_; }
    const Settings& settings() const { return s_; }

private:
    Settings s_;
    double start_ = 0;
    double lastT_ = 0;
    bool first_ = true;
    double spun_ = 0;          // the integrated Spin
    double kickBase_ = 0;      // kicks of earlier drops, whole
    double kickAt_ = -1e9;     // seconds (since the start) of the drop kicking now
    double kickDir_ = 1;
    double kickAmp_ = 0;
    bool dropHigh_ = false;
    int drops_ = 0;
    double phase_[4] = {};
    Frame f_;
};

}  // namespace reforce::engine::kaleido
