#pragma once
// reforce extension (Peter 2026-12-18, a prototype; docs/dancers-design.md "Snow on the dance floor"): snow falling on
// the dance floor, settling into a layer over it, and the dancers clearing it: footprints where their feet plant,
// trails where they walk and shuffle, the snow pushed aside into little ridges, puffs kicked up on stomps and kicks,
// and the floor (its tiles and the reflected wall of visuals) showing through where it is cleared.
//
// In stage units (the dancers' world: x right, y up, z towards the camera, the floor at y = 0), like engine/Party.
//
//   - Flakes: soft flakes fall from above the frame over the floor that shows, drifting on a light wind that swirls
//     (curl noise); heavier while the music is quiet (setEnergy), a gust on a drop (gust) that sweeps them sideways and
//     lifts loose snow off the floor in streamers.
//   - The layer: a height field over the floor (kW x kH cells, row-major from the back), filling towards a depth
//     that drifts a little across the floor (deeper against the wall of visuals); snow too steep slumps. Off, it melts
//     away in about ten seconds; clear() sweeps it away in about two.
//   - The dancers: every body part low enough to reach into the layer (shoes, mostly; hands, knees and backs in floor
//     work; balloons rolling) cuts the snow under it down to where the part is, and the snow it moved goes to a ring
//     just outside it, more of it ahead of the part's motion: footprints with a rim, trails with ridges along them.
//     A foot coming down fast (a stomp, a jump's landing) throws up a puff; a fast kick low through the snow sprays it.
//     Kicked-up snow falls back and settles where it lands.
//
// Time: one step per sim step (dt clamped to a quarter second); the flakes and puffs in substeps of at most 1/60 s.
// Seeded: the same calls and bodies give the same snow.

#include <array>
#include <cstdint>
#include <vector>

#include "engine/DancerRig.hpp"
#include "engine/Party.hpp"

namespace reforce::engine::snow {

// The layer's grid (cells about 1.5 cm across on a 16:9 frame): x across, z from the wall of visuals forward.
inline constexpr int kW = 640, kH = 240;
// Where the disco floor has faded out in front (floor_fs): the snow's area reaches that far.
inline constexpr float kFloorFadeZ = 2.5f;
inline constexpr int kMaxFlakes = 2600;  // falling flakes at most
inline constexpr int kMaxDust = 2400;    // kicked-up and blown snow at most
// With the drone up (party::Stage::wide) the flakes fall over the whole floor, not only the frame's view, as densely:
// up to this many times as many.
inline constexpr float kWideFlakes = 2.5f;
inline constexpr int kMaxFlakesAll = int(kMaxFlakes * kWideFlakes);
// The layer's depth when it has filled (stage units: about a third of a shoe's height), before the drifts.
inline constexpr float kDepth = 0.032f;
// Seconds for a bare floor to fill to about two thirds of kDepth while it snows at the usual rate.
inline constexpr float kFillSeconds = 22.0f;
// Deep snow (reforce.Dancer.SnowDepth deep; Peter 2026-12-19, "an alternative where the snow piles up more"): this many
// times kDepth before the drifts (about 14 cm: over a dancer's ankles), the drifts against the wall of visuals and in
// its corners much bigger, shaped by the wind.
inline constexpr float kDeepScale = 4.5f;

// A falling flake or a grain of kicked-up snow.
struct Flake {
    dance::V3 p, v;
    float size = 0.02f;   // diameter (stage units)
    float phase = 0;      // its own sway
    float sway = 0.1f;    // how much it sways (stage units a second)
    float fall = 0.3f;    // its terminal speed
    float age = 0;
    dance::V3 wind;       // the wind it last looked up
    float mass = 0;       // dust: snow it carries back to the layer where it lands (height summed over cells)
    bool dust = false;
};

class Snow {
public:
    explicit Snow(std::uint64_t seed = 1);

    // Snowing (flakes falling, the layer filling) or not (no new flakes; the layer melts away).
    void set(bool on);
    bool wanted() const { return on_; }
    // The layer swept away in about two seconds (the flakes keep falling while on; it fills again after).
    void clear();
    // A gust (a drop): the wind sweeps across for a few seconds and lifts loose snow off the floor. strength 0..2.
    void gust(float strength = 1.0f);
    // How loud the music is now relative to the song (0 quiet .. 1 loud; 0.5 as usual): quieter, heavier snowfall
    // with bigger, slower flakes; louder, lighter and more swirly.
    void setEnergy(float e) { energy_ = e; }
    // The rate of snowfall (1 as designed; 0..3): the panel's "heavy" etc.
    void setRate(float r) { rate_ = r; }
    float rate() const { return rate_; }
    // How deep it lies: a dusting (kDepth, the first look; the default) or deep (kDeepScale times that, big drifts,
    // trenches with tall ridges; drawn as a surface the dancers' feet sink into). Changing it, what lies stays and
    // fills (or melts) towards the new depth.
    void setDeep(bool deep);
    bool deep() const { return deep_; }
    // The layer's depth before drifts (kDepth, or kDepth * kDeepScale deep).
    float depthUnit() const { return deep_ ? kDepth * kDeepScale : kDepth; }
    // The height of the snow's top at a floor point, for what rests on it (the balloons; 0 when not deep: a dusting
    // is too thin to lift anything).
    float groundAt(float x, float z) const { return deep_ ? heightAt(x, z) : 0.0f; }

    // Advances by dt seconds. bodies[0 .. bodyCount): the dancers this step; props: the stage's other parts (balloons;
    // parts thinner than 2 cm are ignored).
    // ids[0 .. bodyCount): who each body is (its snow coat follows them when others come and go; null: the index).
    // Things standing in it that aren't parts (Peter 2026-12-19: "Maybe the toons should clear out the snow that
    // they're on?"): each a strip along x at floor level, x - hw .. x + hw at z, r round it, kept clear (pushed aside
    // to a rim, as round a dancer's foot) every step.
    void setStanding(std::vector<std::array<float, 4>> strips) { standing_ = std::move(strips); }
    void step(double dt, const party::Stage& stage, const dance::BodyOut* bodies, int bodyCount,
              const std::vector<dance::BodyPart>* props = nullptr, const std::uint64_t* ids = nullptr);

    // Anything to draw: flakes, puffs or snow on the floor.
    bool active() const { return level_ > 0.001f || !flakes_.empty() || maxHeight_ > 1e-4f || !coats_.empty(); }
    // The layer (kW x kH heights, stage units, row-major from the back) and its area.
    const std::vector<float>& field() const { return h_; }
    float x0() const { return x0_; }
    float x1() const { return x1_; }
    float z0() const { return z0_; }
    float z1() const { return z1_; }
    float maxHeight() const { return maxHeight_; }
    // The layer's height at a floor point (bilinear; 0 outside its area).
    float heightAt(float x, float z) const;
    // How much of the floor in [xa, xb] x [za, zb] has snow over `thick` (0..1; tests).
    float coverage(float xa, float xb, float za, float zb, float thick = 0.006f) const;
    // How the snow shows (render): 1 while it lies, easing out as the layer fades with the floor. The flakes' and
    // dust's sprites: 8 floats each, x y z size | vx vy vz alpha (size < 0: dust).
    void sprites(std::vector<float>& out) const;
    const std::vector<Flake>& flakes() const { return flakes_; }
    // Snow settled on the dancers (Peter 2026-12-19): a cap on each head (on the hair or the hat, whatever is on top)
    // and a little on each shoulder, building up while it snows (about half a minute to the full cap), shaken off by
    // jumps, stomps and spins, sliding off a head tipped over (a circus stunt) or a raised arm, melting when the snow
    // stops. The parts to draw this step (stage parts, white).
    const std::vector<dance::BodyPart>& coatParts() const { return coatParts_; }
    // How much snow the dancer `id` has on their head (0..1) and on their shoulders (tests).
    float headSnow(std::uint64_t id) const;
    float shoulderSnow(std::uint64_t id) const;
    // How much of the floor the snow covers, about (0..1: the layer's mean depth against a third of kDepth): the low
    // fog thins while it lies.
    float lying() const { return std::min(1.0f, meanHeight_ / (depthUnit() / 3.0f)); }
    // How fast the snow builds up on top of things now (the share of a full cap a second; < 0: melting): the
    // balloons' (Party).
    float settling() const;
    float level() const { return level_; }
    float wind() const { return windX_; }  // the wind across now (tests)
    // Counts (tests): stomps that threw a puff, kicks that sprayed snow, snow lifted by a gust (grains).
    std::int64_t stomps() const { return stomps_; }
    std::int64_t kicks() const { return kicks_; }
    std::int64_t lifted() const { return lifted_; }
    // Places a flake (tests).
    void placeFlake(dance::V3 p);
    // Fills the layer at once to `depth` (tests, and a look at a snowed-in floor; < 0: the full depth, deep or not).
    void fill(float depth = -1.0f);

private:
    void layout(const party::Stage& st);
    float cap(int i, int j) const { return capField_[std::size_t(j) * kW + std::size_t(i)]; }
    void spawnFlake(const party::Stage& st, bool anywhere);
    void spawnDust(dance::V3 p, dance::V3 v, float mass);
    void deposit(float x, float z, float m);
    dance::V3 windAt(dance::V3 p) const;
    void layer(double dt);
    void markDirty(int i0, int i1, int j0, int j1);
    void carve(const dance::BodyPart& part, dance::V3 vel, bool tracked, float press = 0.006f);
    void windDrift(double dt);
    void touchBodies(const dance::BodyOut* bodies, int bodyCount, double dt);
    void liftByWind(double dt);
    void coatBodies(const dance::BodyOut* bodies, int bodyCount, const std::uint64_t* ids, double dt);
    float rand01();

    std::uint64_t rng_;
    bool on_ = false;
    bool laidOut_ = false;
    float level_ = 0;          // the snowfall now (0 .. 1+, eased)
    float energy_ = 0.5f, mood_ = 0.5f;
    float rate_ = 1.0f;
    float clearT_ = 0;         // seconds of sweeping left
    float gust_ = 0, gustDir_ = 1, gustAge_ = 0;
    float windX_ = 0;
    double time_ = 0, spawnCarry_ = 0;
    std::uint32_t windTurn_ = 0;
    float x0_ = -2.5f, x1_ = 2.5f, z0_ = -2.0f, z1_ = 1.0f;
    float cw_ = 0, ch_ = 0;    // a cell's size
    float ph_[4][3] = {};      // the drifts' swell (layout)
    std::vector<std::array<float, 4>> standing_;  // setStanding: x, z, hw, r
    float flakeScale_ = 1;     // the flakes' area against the frame's view (wide: the whole floor)
    static float neededHalfWidth(const party::Stage& st);
    void grow(const party::Stage& st);
    float wideScale(const party::Stage& st) const;
    std::vector<float> h_, capField_, scratch_;
    // Deep: its drifts' depth (before the wind's lean) and each cell's x across the area (-1 .. 1); the drifts' lean
    // downwind (-1 .. 1: the last gusts' way).
    std::vector<float> capDeep_, across_;
    // The highest snow in each tile of kTile x kTile cells (this step's, raised where snow is added): a part over all
    // of it under its footprint is passed over (deep snow's bank at the wall makes the highest of all no use there).
    static constexpr int kTile = 8, kTilesW = (kW + kTile - 1) / kTile, kTilesH = (kH + kTile - 1) / kTile;
    std::vector<float> tileMax_ = std::vector<float>(std::size_t(kTilesW) * kTilesH, 0.0f);
    void raiseTile(int i, int j, float h) {
        float& t = tileMax_[std::size_t(j / kTile) * kTilesW + std::size_t(i / kTile)];
        t = std::max(t, h);
    }
    bool deep_ = false;
    float lean_ = 0;
    // How trodden each cell is (1 just walked on, fading over about half a minute): new snow settles there slowly, so
    // paths stay open while the dancers keep using them.
    std::vector<float> packed_;
    // Where the snow was moved this step and the last (cells: i0, i1, j0, j1; empty: i0 > i1): slumping looks only there.
    std::array<int, 4> dirty_{kW, -1, kH, -1}, prevDirty_{kW, -1, kH, -1};
    float maxHeight_ = 0, meanHeight_ = 0;
    struct Coat {
        std::uint64_t id = 0;
        float head = 0, shoulder[2] = {0, 0};
        dance::V3 prevHead, prevVel, prevFwd;
        bool seen = false;
        std::uint32_t stamp = 0;
    };
    std::vector<Coat> coats_;
    std::vector<dance::BodyPart> coatParts_;
    std::uint32_t stamp_ = 0;
    std::vector<Flake> flakes_;
    int dustCount_ = 0;
    // The bodies' parts (segment ends) and feet at the last step, for their velocities; each foot's last speed down.
    std::vector<std::vector<std::array<dance::V3, 2>>> prevParts_;
    std::vector<std::array<dance::V3, 2>> prevFeet_;
    std::vector<std::array<float, 2>> footDown_, footSnow_;  // its fastest speed down, the snow under it on the way
    std::vector<std::pair<int, float>> ring_;  // carve's scratch: ring cells and their weights
    std::int64_t stomps_ = 0, kicks_ = 0, lifted_ = 0;
    static constexpr int kWindWaves = 6;
    float windWave_[kWindWaves][5] = {};
    party::Stage stage_;
};

// The stage shader's snow (soft white, blue in the shade, glitter; engine/Winter's snowman).
inline constexpr std::uint8_t kSnowFabric = 8;

// Snow lying on top of a round thing (a head, a hat, a balloon): a cap of the sphere about `center` of radius `r`
// whose top faces `up`, raised `thick` off it, out to `halfAngle` (radians) from the top. White, outlined.
dance::BodyPart snowCap(dance::V3 center, dance::V3 up, float r, float thick, float halfAngle);

// A float as IEEE half (the layer's texture, R16Float).
std::uint16_t toHalf(float f);

}  // namespace reforce::engine::snow
