#pragma once
// reforce extension: the circus acts' common parts (engine/Circus.hpp; docs/dancers-design.md "Circus tricks").
// Internal to the engine's circus files.

#include <cmath>
#include <deque>
#include <string>
#include <vector>

#include "engine/Circus.hpp"

namespace reforce::engine::circus {

inline constexpr float kPi = 3.14159265f, kTau = 6.2831853f;

inline float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
inline float smooth(float x) {
    x = clamp01(x);
    return x * x * (3 - 2 * x);
}
inline float smoother(float x) {
    x = clamp01(x);
    return x * x * x * (x * (x * 6 - 15) + 10);
}
// 0..1 through [a, b] (clamped).
inline float span(double x, double a, double b) { return clamp01(float((x - a) / std::max(1e-9, b - a))); }
inline dance::Rgb rgb(float r, float g, float b) { return {r, g, b}; }

// The next bar line at or after `beat` (+ `ahead` beats), from the music's running bar count.
double nextBar(const dance::MusicState& m, double ahead = 0.25);
// The next 8-bar point of the phrase (16-bar phrases).
double nextEight(const dance::MusicState& m, double ahead = 0.25);

// A prop part (the dancers' rounded capsules): a segment a -> b of radius r (r1 at b), or a ball (a == b).
dance::BodyPart capsule(V3 a, V3 b, float r0, float r1, dance::Rgb c, std::uint8_t fabric = 0, bool outline = true);
dance::BodyPart ball(V3 at, float r, dance::Rgb c, std::uint8_t fabric = 0, bool outline = true);
// A ring (a torus of `n` short capsules) round `center` in the plane of unit vectors u, v.
void ring(std::vector<dance::BodyPart>& out, V3 center, V3 u, V3 v, float radius, float tube, dance::Rgb c,
          std::uint8_t fabric = 0, int n = 16, bool outline = true);
V3 turn(V3 v, V3 axis, float angle);  // Rodrigues (axis a unit vector)
// A rope or ribbon's path (points, world) drawn round a ball (center, radius: a head) it would pass through: each
// leg that cuts into it gets a point on its surface, out the nearer side (`side` when it goes through the middle).
void routeAround(std::vector<V3>& path, V3 center, float r, V3 side);
// The world height of the frame's top edge above stage point (x, z) (searched on the camera; CircusAerial.cpp).
float frameTop(const StageCamera* cam, float x, float z);

inline constexpr std::uint8_t kMatte = 0, kShiny = 1, kSequins = 2, kNeon = 4, kLed = 7;

// Where a performer's hands were (palms, world) over the last beats, so a throw can start where the hand was.
class HandTrack {
public:
    void add(double beat, const dance::Frame& l, const dance::Frame& r, float size);
    bool any() const { return !hist_.empty(); }
    // Side 0 left, 1 right (the body's), at `beat` (interpolated; before the record: its first).
    dance::Frame at(double beat, int side) const;
    dance::Frame now(int side) const { return side == 0 ? last_[0] : last_[1]; }
    float size() const { return size_; }

private:
    struct Rec {
        double beat;
        dance::Frame f[2];
    };
    std::deque<Rec> hist_;
    dance::Frame last_[2];
    float size_ = 1;
};

// An act: one trick with its performers. Floor performers are roles 0 .. floor.size() - 1, its own cast after them.
class Act {
public:
    Act(Trick t, int id) : trick(t), id(id) {}
    virtual ~Act() = default;
    Trick trick;
    int id;
    std::vector<std::uint32_t> floor;          // the floor performers' seeds, by role
    std::vector<Show::CastMember> cast;        // its own cast (seed, role)
    std::vector<Cue> cues;                     // per role: floor ones, then the cast's
    std::vector<bool> cueOn;                   // whether each role's cue is on this step
    std::vector<HandTrack> hands;              // per role
    std::vector<const DancerRun*> runs;        // per role, as last built (cast: set before their step)
    std::vector<std::array<V3, 2>> feet;       // per role: the ankles as last built (world; 0 left, 1 right)
    double begin = 0;                          // the beat the act was asked for
    double stopAsked = 1e18;                   // stopAll: wind down from here
    bool done = false;
    std::string name;                          // for the status ("poi (Dex)")

    int roles() const { return int(floor.size() + cast.size()); }
    void sizeRoles() {
        cues.resize(std::size_t(roles()));
        cueOn.assign(std::size_t(roles()), false);
        hands.resize(std::size_t(roles()));
        runs.assign(std::size_t(roles()), nullptr);
        feet.assign(std::size_t(roles()), {});
    }
    // One step: set cues / cueOn, `done` when finished. who[i]: floor role i now (null: gone from the stage).
    virtual void step(const Ctx& c, const std::vector<const Who*>& who) = 0;
    // After every performer is built this step (the hands where they are): props follow them.
    virtual void settle(double /*beat*/) {}
    virtual void props(std::vector<dance::BodyPart>&) const {}
    virtual void fx(std::vector<stagefx::Streak>&, std::vector<stagefx::SparkLight>&) const {}
    virtual void shadows(std::vector<std::array<float, 4>>&) const {}
    virtual void keepOuts(std::vector<KeepOut>&) const {}
    virtual void probe(std::vector<Probe>&) const {}
    virtual void stop(double beat) { stopAsked = std::min(stopAsked, beat); }
};

// The acts (CircusAcro.cpp, CircusProps.cpp, CircusAerial.cpp).
std::unique_ptr<Act> makePoi(Trick t, int id, const std::vector<Who>& who, const Ctx& c);
std::unique_ptr<Act> makeTumble(int id, const std::vector<Who>& who, const Ctx& c);
std::unique_ptr<Act> makeUnicycle(int id, const std::vector<Who>& who, const Ctx& c);
std::unique_ptr<Act> makeHoop(int id, const Ctx& c, std::uint32_t seed);
// (CircusMore.cpp, Peter 2026-12-19: "an overhead adagio lift, a cyr wheel, aerial silks, a teeterboard".)
std::unique_ptr<Act> makeWheel(int id, const std::vector<Who>& who, const Ctx& c);
std::unique_ptr<Act> makeSilks(int id, const Ctx& c, std::uint32_t seed);
std::unique_ptr<Act> makeTeeter(int id, const std::vector<Who>& who, const Ctx& c);

// A light trail: the last positions of a moving light, drawn as streaks fading towards the tail.
class Trail {
public:
    void add(double beat, V3 p, float keepBeats);
    void clear() { pts_.clear(); }
    // Streaks from the newest back (`width` at the head, thinner behind), in `color`.
    void draw(std::vector<stagefx::Streak>& out, dance::Rgb color, float width, float bright) const;

private:
    struct P {
        double beat;
        V3 p;
    };
    std::deque<P> pts_;
    float keep_ = 0.5f;
};

}  // namespace reforce::engine::circus
