#pragma once
// reforce extension (Peter 2026-11-28, docs/dancers-design.md "Mirror ball, low fog and CO2"): special moments for the
// dance floor, set off by hand (the Dancers card; beatset mirrorball, fog, co2, co2drops). Pure C++ (no Metal),
// seeded by nothing (no randomness), unit-tested (tests/test_engine_stagefx.cpp). The stage pass draws them
// (render/DancerPipeline): this module only decides where things are and when.
//
//   - MirrorBall: a mirror ball lowers on its cable from above the frame (about 3.5 s), swings a little as it stops,
//     and on the next bar line two pin spots click on (a flash). The ball turns (one turn per 64 beats) and throws
//     spots over the floor, the dancers and the wall of visuals, its beams showing in the haze. Off: the spots click
//     off on the next beat and the ball goes back up.
//   - Fog: low fog rolls in from the sides of the floor (8 s) and lies around the dancers' shins; their feet stir it
//     (a small grid of how much fog was pushed away, which slowly fills back in); floor work sweeps it aside. Off: it
//     thins away (9 s).
//   - CO2: cryo jets (four along the back, in front of the visuals, and one at each front corner, leaning in) blast
//     up for 1.6 s from the next beat (all at once), or one after another a sixteenth apart (chase). What they leave
//     sinks to the floor as a little fog for a while, with or without the fog machine.
//
// Stage units: the dancers' world (x right, y up, z towards the camera, the floor at y = 0, a dancer about 1 tall).

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/DancerRig.hpp"

namespace reforce::engine::stagefx {

// Where things are (from the stage camera; Visualizer::stepStageFx).
struct Stage {
    float halfWidth = 1.6f;  // half the visible width at z = 0
    float eyeZ = 8.0f;       // the camera's z (the visible width grows towards the back as (eyeZ - z) / eyeZ)
    float wallZ = -2.0f;     // the wall of visuals (the floor stops there)
    float zFront = 2.0f;     // the front of the fog's grid
    float ceiling = 3.8f;    // world height of the frame's top edge above the ball's spot (z = kBallZ)
    float hangY = 3.0f;      // where the ball's center hangs
    float halfWidthAt(float z) const;
};

// ---- mirror ball

// The pin spots' colors (reforce.Dancer.BallColor, the Dancers card's Spots; Peter 2026-11-28): each spot's color and
// how much it takes of the visuals' colors on its side of the frame instead (0..1).
struct SpotColors {
    std::array<dance::Rgb, 2> color;
    std::array<float, 2> visuals{0, 0};
};
// The names, in the order the card lists them: white (warm white, a quarter from the visuals; the default), visuals,
// red, blue, green, purple, pink, amber, redblue (the left spot red, the right one blue).
const std::vector<std::string>& spotColorNames();
std::optional<SpotColors> spotColors(std::string_view name);
inline constexpr const char* kDefaultSpotColor = "white";

inline constexpr float kBallZ = -0.9f;       // over the back half of the floor
inline constexpr float kBallRadius = 0.2f;
inline constexpr double kBallTurnBeats = 64; // one turn per 16 bars

class MirrorBall {
public:
    enum class Phase { Gone, Lowering, Waiting, Lit, Dimming, Raising };

    void set(bool on) { want_ = on; }
    bool wanted() const { return want_; }
    bool active() const { return phase_ != Phase::Gone; }
    Phase phase() const { return phase_; }

    // beat: the running beat count; beatsPerSecond: the tempo (<= 0: 2).
    void step(double dt, double beat, double beatsPerSecond, const Stage& st);

    dance::V3 center() const { return center_; }
    float radius() const { return kBallRadius; }
    // The ball's frame (origin at its center): turning about its cable, tilted by the swing.
    const dance::Frame& frame() const { return frame_; }
    // How bright each pin spot is: 0 off, 1 on, up to ~1.8 in the flash as they come on.
    float light(int k) const;
    double angle() const { return angle_; }
    float cableTop() const { return cableTop_; }
    // The ball, its cap and its cable as stage parts (fabric 6: the mirror facets, drawn by the stage pass).
    void parts(std::vector<dance::BodyPart>& out) const;

private:
    Phase phase_ = Phase::Gone;
    bool want_ = false;
    float drop_ = 0;           // 0 above the frame .. 1 hanging
    double angle_ = 0, spin_ = 0;  // rad, rad / s
    float swingX_ = 0, swingXv_ = 0, swingZ_ = 0, swingZv_ = 0;  // tilt about x (forward / back) and z (sideways)
    float light_ = 0, flash_ = 0, lightTarget_ = 0;
    double lastBeat_ = -1;
    bool beatSeen_ = false;
    dance::V3 center_{0, 5, kBallZ};
    dance::Frame frame_;
    float cableTop_ = 6;
};

// ---- low fog and CO2

inline constexpr int kGridW = 64, kGridH = 32;  // how much fog was pushed away, over the floor
inline constexpr int kMaxJets = 8;
inline constexpr double kJetSeconds = 1.6;      // one blast (all jets at once)
inline constexpr double kJetChaseSeconds = 0.55;

struct JetView {
    float x = 0, z = 0;
    float tilt = 0;    // x per unit height (front jets lean in)
    float ageOn = 0;   // seconds since it opened
    float ageOff = -1; // seconds since it closed (< 0: still blowing)
};

class Fog {
public:
    Fog();
    void set(bool on) {
        want_ = on;
        if (on) quick_ = false;
    }
    bool wanted() const { return want_; }
    // Gone with the dance floor: off, and everything (the fog, what CO2 left) thins away in about 2 s.
    void clearAway() {
        want_ = false;
        quick_ = true;
        pending_ = false;
    }
    // CO2 from the next beat (now when the last one was under a sixth of a beat ago): all jets for `seconds`, or a
    // chase (left to right, a sixteenth apart, each kJetChaseSeconds).
    void fireCo2(bool chase = false, double seconds = kJetSeconds);

    void step(double dt, double beat, double beatsPerSecond, const Stage& st, const dance::BodyOut* bodies,
              int bodyCount);

    bool active() const;          // anything to draw
    float cover() const { return cover_; }      // 0..1 how far it has rolled in from the sides
    float density() const { return density_; }  // 0..1 (thins away when turned off)
    float linger() const { return linger_; }    // 0..1 what the CO2 left on the floor
    double time() const { return time_; }       // seconds the fog has been running (its drift)
    // The grid (kGridW x kGridH, row-major from the back, 0 = untouched .. 1 = pushed away) and its area.
    const std::vector<float>& cleared() const { return grid_; }
    float gridX0() const { return gx0_; }
    float gridX1() const { return gx1_; }
    float gridZ0() const { return gz0_; }
    float gridZ1() const { return gz1_; }
    // The jets still showing (opened, or closed less than ~1.8 s ago).
    void jets(std::vector<JetView>& out) const;
    int bursts() const { return bursts_; }  // jets opened so far (tests)

private:
    struct Jet {
        float x = 0, z = 0, tilt = 0;
        double on = -1, off = -1;  // time_ when it opens / closes (< 0: never)
    };
    void layoutJets(const Stage& st);
    void stir(const Stage& st, const dance::BodyOut* bodies, int bodyCount, double dt);

    bool want_ = false, quick_ = false;
    float cover_ = 0, density_ = 0, linger_ = 0;
    double time_ = 0;
    std::vector<float> grid_, scratch_;
    float gx0_ = -2.6f, gx1_ = 2.6f, gz0_ = -2.0f, gz1_ = 2.0f;
    std::array<Jet, kMaxJets> jets_{};
    int jetCount_ = 0;
    bool pending_ = false, pendingChase_ = false, pendingFresh_ = false;
    double pendingSeconds_ = kJetSeconds;
    double lastBeat_ = -1;
    bool beatSeen_ = false;
    int bursts_ = 0;
    std::vector<std::array<dance::V3, 2>> prevFeet_;
};

}  // namespace reforce::engine::stagefx
