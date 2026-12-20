#pragma once
// reforce extension: winter and Christmas things for the dance floor (Peter 2026-12-18, prototypes: "other winter and
// Christmas themed things we could do either with objects or with the dance floor"; docs/dancers-design.md "Winter and
// Christmas"). Each is off until asked for (beatset, session only):
//   - Tree: a Christmas tree in the back right corner, a garland of bulbs chasing the beat, a star on top; the bulbs
//     fill up the tree through a build and burst on the drop (beatset xmastree).
//   - Garland: swags of string lights across the top of the frame, chasing and pulsing with the music (stringlights).
//   - Gifts: wrapped presents under the tree and by the snowman; a drop (or beatset gifts open) pops their lids off
//     and a burst of confetti and sparkles comes out; 16 bars later new ones are wrapped (gifts).
//   - Snowman: a snowman in the back left corner bopping along, a jump and his hat flying up on drops (snowman).
// All pure and seeded (tests/test_engine_winter.cpp); drawn as the stage's props (engine/DancerRig BodyPart: the
// dancers' rounded parts, and Material::Box for the presents), the bulbs' glow as the streak pass's dots, a little
// warm light from the tree as a SparkLight.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "engine/DancerRig.hpp"
#include "engine/StageFx.hpp"

namespace reforce::engine::winter {

using dance::BodyPart;
using dance::Rgb;
using dance::V3;

// The music each step (the dancers' beat clock; drop and build from the drop detector, SYNC_DROP / SYNC_BUILD).
struct Music {
    double beat = 0;
    double bps = 2.0;
    double drop = 0;
    double build = 0;
};

// Where things go: the stage camera's floor (stagefx::Stage) and the frame's top edge at the garland's depth.
struct Stage {
    stagefx::Stage st;
    float topAtGarland = 2.4f;  // the frame's top edge's height at z = kGarlandZ
    // Where the tree and the snowman stand instead of their corners (NaN x: the corner): clear of the flat toons
    // when they are out (Peter 2026-12-19: "work well with the toons"). Moved, it pops out and back in there.
    float treeX = std::nanf(""), treeZ = 0, snowmanX = std::nanf(""), snowmanZ = 0;
};

// A spot on the floor the dancers keep clear of (Mingle's planned spots move off it): a circle, or with hw a stadium
// (the segment x - hw .. x + hw at z, r round it: a flat toon's card).
struct Keep {
    float x = 0, z = 0, r = 0;
    float hw = 0;
    // The point of it nearest (px, pz).
    float nearX(float px) const { return px < x - hw ? x - hw : (px > x + hw ? x + hw : px); }
};

// Bulb colors: classic multicolor or warm white (beatset xmastree / stringlights multi | warm).
enum class Bulbs : std::uint8_t { Multi, Warm };
std::string_view bulbsName(Bulbs b);
Rgb bulbColor(Bulbs b, int i);

// How lit bulb i of n is (0 .. ~2) in a chase pattern at `beat`: 0 spiral chase, 1 alternate, 2 twinkle, 3 fill
// (the order they take turns, 4 bars each). `build` 0..1 (a breakdown building) overrides: the bulbs fill up from the
// bottom as it rises, the top of the fill flickering; `burst` 1 .. 0 (just after a drop) blazes them all.
inline constexpr int kChasePatterns = 4;
float chase(int pattern, int i, int n, double beat, float build, float burst, std::uint32_t seed);

// A cartoon pop in (0..1 with an overshoot), and an ease.
float popIn(float t);
float ease(float t);

// ---- the tree

inline constexpr float kTreeZ = -1.3f;        // its trunk (stage z): the back right corner
inline constexpr float kTreeSide = 0.72f;     // x: this share of the frame's half width there
inline constexpr float kTreeScale = 1.6f;     // its size (the numbers below and in Winter.cpp are before it)
inline constexpr float kTreeHeight = 1.05f;   // to the top of the star
inline constexpr int kTreeBulbs = 64;
inline constexpr int kTreeOrnaments = 18;

class Tree {
public:
    explicit Tree(std::uint64_t seed = 0x74726565ull);
    void set(bool on) { want_ = on; }
    bool wanted() const { return want_; }
    bool active() const { return want_ || shown_ > 0.0f; }
    void setBulbs(Bulbs b) { bulbs_ = b; }
    Bulbs bulbs() const { return bulbs_; }
    void step(double dt, const Music& m, const Stage& s);
    void clear() { want_ = false; }
    void parts(std::vector<BodyPart>& out) const;
    void streaks(std::vector<stagefx::Streak>& out) const;
    void lights(std::vector<stagefx::SparkLight>& out) const;
    void shadows(std::vector<std::array<float, 4>>& out) const;
    Keep keep() const;
    // Tests.
    float shown() const { return shown_; }
    V3 base() const { return base_; }
    int pattern() const { return pattern_; }
    float burst() const { return burst_; }
    float bulb(int i) const { return level_[std::size_t(i)]; }
    V3 bulbAt(int i) const;
    V3 starAt() const;
    std::size_t sparks() const { return sparks_.size(); }
    // The tree's radius at height y (its tiers' outer surface; 0 above it), before the pop.
    static float radiusAt(float y);

private:
    struct Spark {
        V3 p, v;
        float age = 0, life = 1;
        Rgb c;
    };
    float rand01();
    std::uint64_t rng_;
    bool want_ = false;
    float shown_ = 0;
    Bulbs bulbs_ = Bulbs::Multi;
    V3 base_{1.2f, 0.0f, kTreeZ};
    double beat_ = 0, lastDrop_ = 0;
    float build_ = 0, burst_ = 0, starFlash_ = 0;
    int pattern_ = 0;
    std::int64_t patternBar_ = -1;
    std::uint32_t picks_ = 1;
    std::array<float, kTreeBulbs> level_{};
    std::vector<Spark> sparks_;
};

// ---- string lights across the top of the frame

inline constexpr float kGarlandZ = -1.0f;    // their depth (behind the mirror ball)
inline constexpr int kGarlandSwags = 4;
inline constexpr int kGarlandPerSwag = 11;

class Garland {
public:
    Garland() = default;
    void set(bool on) { want_ = on; }
    bool wanted() const { return want_; }
    bool active() const { return want_ || shown_ > 0.0f; }
    void setBulbs(Bulbs b) { bulbs_ = b; }
    Bulbs bulbs() const { return bulbs_; }
    void step(double dt, const Music& m, const Stage& s);
    void clear() { want_ = false; }
    void parts(std::vector<BodyPart>& out) const;
    void streaks(std::vector<stagefx::Streak>& out) const;
    // Tests.
    float shown() const { return shown_; }
    int pattern() const { return pattern_; }
    float bulb(int i) const { return level_[std::size_t(i)]; }
    V3 bulbAt(int i) const { return at_[std::size_t(i)]; }
    static constexpr int count() { return kGarlandSwags * kGarlandPerSwag; }

private:
    bool want_ = false;
    float shown_ = 0;
    Bulbs bulbs_ = Bulbs::Multi;
    float burst_ = 0, build_ = 0;
    double lastDrop_ = 0;
    int pattern_ = 0;
    std::int64_t patternBar_ = -1;
    std::uint32_t picks_ = 7;
    std::array<float, kGarlandSwags> swing_{}, swingV_{};
    std::array<V3, kGarlandSwags + 1> anchor_{};
    std::array<float, kGarlandSwags * kGarlandPerSwag> level_{};
    std::array<V3, kGarlandSwags * kGarlandPerSwag> at_{};
    std::array<V3, kGarlandSwags * kGarlandPerSwag> down_{};  // each bulb's hanging direction
    float sag_ = 0.2f;
    double time_ = 0;
};

// ---- presents

inline constexpr int kGifts = 6;
inline constexpr float kGiftScale = 1.45f;
inline constexpr int kGiftConfetti = 140;   // a box's burst
inline constexpr double kGiftRewrapBeats = 64;  // 16 bars after opening, new ones

class Gifts {
public:
    explicit Gifts(std::uint64_t seed = 0x67696674ull);
    void set(bool on) { want_ = on; }
    bool wanted() const { return want_; }
    bool active() const { return want_ || !boxes_.empty() || !confetti_.empty(); }
    // Opens them on the next beat (beatset gifts open); a drop opens them too.
    void open() { openAsked_ = true; }
    void step(double dt, const Music& m, const Stage& s, V3 tree, V3 snowman);
    void clear();
    void parts(std::vector<BodyPart>& out) const;
    void streaks(std::vector<stagefx::Streak>& out) const;
    void lights(std::vector<stagefx::SparkLight>& out) const;
    void shadows(std::vector<std::array<float, 4>>& out) const;
    void keeps(std::vector<Keep>& out) const;
    // Tests.
    int wrapped() const;  // boxes still closed
    int opened() const;
    std::size_t confetti() const { return confetti_.size(); }
    std::size_t boxes() const { return boxes_.size(); }

private:
    struct Box {
        V3 at;                  // the bottom's center on the floor
        V3 away{0, 0, 1};       // which way its lid flies (away from the tree or the snowman, towards the camera)
        float w = 0.16f, h = 0.12f, d = 0.16f, yaw = 0;
        Rgb paper, ribbon, ink;
        std::uint8_t pattern = 0;
        float born = 0;         // seconds alive
        float gone = -1;        // >= 0: shrinking away (seconds)
        bool open = false;
        float openAge = 0;
        V3 lid, lidV;           // the lid's center and velocity once off
        float lidSpin = 0, lidSpinV = 0, lidTilt = 0;
        bool lidDown = false;
    };
    struct Bit {
        V3 p, v, axis;
        float angle = 0, spin = 0, age = 0;
        Rgb c;
        float w = 0.03f, h = 0.016f;
        bool shiny = false, down = false;
        bool spark = false;     // a sparkle (a streak), not paper
        float life = 1;
    };
    float rand01();
    void wrap(const Stage& s, V3 tree, V3 snowman);
    void burstFrom(const Box& b);

    std::uint64_t rng_;
    bool want_ = false, openAsked_ = false, openNext_ = false;
    double lastDrop_ = 0, beat_ = 0, openedBeat_ = -1, openBeatAt_ = -1;
    float flash_ = 0;
    V3 flashAt_{};
    std::vector<Box> boxes_;
    std::vector<Bit> confetti_;
    std::uint32_t looks_ = 1;
    V3 wrapTree_{}, wrapSnowman_{};  // where the tree and the snowman stood when these were wrapped
};

// ---- the snowman

inline constexpr float kSnowmanZ = -1.25f;
inline constexpr float kSnowmanScale = 1.55f;  // his size (about a dancer's height)
inline constexpr float kSnowmanSide = -0.74f;  // x: this share of the frame's half width there (the left)

class Snowman {
public:
    explicit Snowman(std::uint64_t seed = 0x736e6f77ull);
    void set(bool on) { want_ = on; }
    bool wanted() const { return want_; }
    bool active() const { return want_ || shown_ > 0.0f; }
    void step(double dt, const Music& m, const Stage& s);
    void clear() { want_ = false; }
    void parts(std::vector<BodyPart>& out) const;
    void shadows(std::vector<std::array<float, 4>>& out) const;
    Keep keep() const;
    // Tests.
    float shown() const { return shown_; }
    V3 base() const { return base_; }
    float hop() const { return hop_; }
    float hatLift() const { return hatY_; }
    float lean() const { return lean_; }
    float armL() const { return arm_[0]; }
    float armR() const { return arm_[1]; }

private:
    bool want_ = false;
    float shown_ = 0;
    V3 base_{-1.2f, 0.0f, kSnowmanZ};
    double beat_ = 0, lastDrop_ = 0, jumpBeat_ = -100;
    float hop_ = 0, squash_ = 0, lean_ = 0, nod_ = 0, build_ = 0;
    std::array<float, 2> arm_{};
    float hatY_ = 0, hatV_ = 0, hatSpin_ = 0;
    bool hatFlying_ = false;
};


}  // namespace reforce::engine::winter
