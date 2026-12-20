#pragma once
// reforce extension (docs/dancers-design.md "Circus tricks"; Peter 2026-12-18: "prototype ideas around various tricks
// dancers could do. I'm thinking juggling, acrobatics, trapeze, classic circus stuff. Also cirque du soleil inspired
// stuff."). Pure C++ (no Metal). A prototype: nothing happens unless a trick is asked for (`beatset circus TRICK`).
//
//   - Trick: what can be asked for (a tumbling pass, LED or fire poi, a unicycle, a German wheel, a teeterboard,
//     an aerial hoop, aerial silks).
//   - Show: the acts running now. Each act has its performers (dancers on the floor, by seed, or its own cast: the
//     aerialists, who come down from above the frame), and says each step what each one does (a pose at a beat of
//     their clock, a stunt placing and turning the whole body, where to stand, which way to face), what it draws
//     (poi, a hoop, the silks ...), its light trails and lights, and where the crowd keeps out.
//     (The juggling acts, balls, clubs, LED balls and club passing, were dropped 2026-12-19, Peter: "remove all the
//     juggling ones"; the stilts, the adagio lift, the tightrope, the pyramid, the trapeze and the finale
//     the same day.)
//   - Everything runs on the beat: acts start on bar lines (the big ones on 8-bar points or a drop), throws land on
//     the 8ths, flips land on the bar line, swings take two bars.
//
// The props follow the hands as built (Show::built: the palms where buildBody put them), so a ball thrown lands in
// the hand that catches it wherever that hand really is.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/DanceMoves.hpp"
#include "engine/DancerRig.hpp"
#include "engine/Dancers.hpp"
#include "engine/StageFx.hpp"

namespace reforce::engine::circus {

using dance::V3;

enum class Trick : std::uint8_t {
    Tumble,     // a tumbling pass across the front: salute, run, round-off, back handsprings, back tuck, ta-da
    Poi,        // LED poi spinning in the picture's plane: circles, butterflies, flowers, light trails
    Fire,       // the same, burning: flame trails, warm light
    Unicycle,   // riding a unicycle back and forth across the front, rocking and turning at the ends
    Hoop,       // an aerialist on an aerial hoop coming down from above: slow poses, turning (breakdowns)
    Wheel,      // a German wheel (two rings joined by bars, the cartoon's arms can't hold a cyr wheel): rolling
                // across, rocking, a spiral on one ring, rolling back
    Silks,      // aerial silks: an aerialist comes down two long red silks: a foot lock, a split, upside down, a
                // star drop (on a drop), climbing back out
    Teeter,     // a teeterboard: two dancers taking turns jumping from a tower onto the board, launching the
                // other into a somersault onto the other tower
    Count
};
inline constexpr int kTrickCount = int(Trick::Count);
const char* trickName(Trick t);
std::optional<Trick> parseTrick(std::string_view s);
// How many dancers from the floor a trick needs (the aerial acts bring their own cast: 0).
int trickPerformers(Trick t);

// A dancer on the floor, as the show sees them each step.
struct Who {
    std::uint32_t seed = 0;
    std::string name;
    float x = 0, z = 0, facing = 0, size = 1;
    dance::Skeleton sk{};
    bool free = true;  // not leaving, not riding, not in a bust or floor move: can be asked
};

// What the show asks of a performer this step.
struct Cue {
    std::function<dance::DancePose(double)> pose;  // at a beat of their clock (DanceDirection::pose)
    DancerRun::Stunt stunt;                       // on 0: none
    float x = std::nanf(""), z = std::nanf("");    // where to stand (NaN: where they are)
    float facing = std::nanf("");                  // NaN: the audience
    std::string role;
    bool crowd = true;  // in the crowd's steering (avoidEachOther / keepApart); false while up in the air
    bool leave = false; // a cast member done: waves goodbye and goes (DancerRun::leave)
};

// Room an act needs: everyone else's spot is kept r away from the segment (x, z) - (x2, z2) (a circle when x2 is NaN).
// One gravity for everything airborne (Peter 2026-12-19: "realistic physics"): a dancer 1 tall is 1.7 m, so g is
// 9.81 / 1.7 dancer heights a second squared (times the dancer's size: a child's world is the same, smaller).
inline constexpr float kGravity = 9.81f / 1.7f;
// Gravity in stage units a beat squared, at `spb` seconds a beat.
inline float gravityPerBeat(double spb, float size = 1.0f) { return float(kGravity * size * spb * spb); }
// How high a throw `beats` in the air rises over where it was thrown from (to the same height): g t^2 / 8.
inline float hangHeight(double beats, double spb, float size = 1.0f) {
    return gravityPerBeat(spb, size) * float(beats * beats) / 8.0f;
}
// The point of a free flight from A (u 0) to B (u 1), `beats` long, at u: straight across, a parabola up and down.
inline V3 ballisticAt(V3 A, V3 B, double beats, float u, float gBeat) {
    V3 p{A.x + (B.x - A.x) * u, A.y + (B.y - A.y) * u, A.z + (B.z - A.z) * u};
    p.y += 0.5f * gBeat * float(beats * beats) * u * (1 - u);
    return p;
}

// What the physics tests look at (Show::probe): a thrown thing or a performer's middle (id), where it is, whether
// it flies free now (then it must fall at `g`, stage units a beat squared), and a contact that must stay put while
// `planted` (a foot or hand on the floor, a wheel's ground point).
struct Probe {
    int id = 0;
    V3 p;
    bool air = false;
    float g = 0;
    bool planted = false;
};

struct KeepOut {
    float x = 0, z = 0, r = 0;
    float x2 = std::nanf(""), z2 = 0;
};

// The music and the stage this step.
struct Ctx {
    double t = 0, dt = 0;
    dance::MusicState m;
    // Seconds a beat (Show::step measures it from the clock: gravity works in seconds, the tricks are timed in beats).
    double spb = 60.0 / 110.0;
    const StageCamera* cam = nullptr;
    // Where the floor is (stage x at depth z: Mingle's left / right ends), for laying acts out.
    std::function<float(float z)> left, right;
};

// ---- the cast (the aerialists: not dancers from the floor)

// A costumed aerialist (generateDancer's look in a sequined or shiny unitard, hair up, no hat or glasses). `role`
// picks the colors.
DancerSpec castSpec(std::uint32_t seed, int role);

class Act;

class Show {
public:
    Show();
    ~Show();
    // Starts `trick` with `who` (dancers on the floor, as many as trickPerformers needs; more ignored; fewer: an error
    // message). `at`: the music's beat now. "" when started.
    std::string start(Trick trick, const std::vector<Who>& who, const Ctx& c);
    void stopAll(double beat);  // everyone winds down (the acts finish their current move and end)
    void clear();               // all gone at once
    void step(const Ctx& c, const std::vector<Who>& floor);
    // The cue for a dancer on the floor (by seed), or null: not performing.
    const Cue* cueFor(std::uint32_t seed) const;
    bool performing(std::uint32_t seed) const { return cueFor(seed) != nullptr; }
    // The cast the acts want on now (seed, role, its spec): the stage keeps a DancerRun for each, steps it with
    // castCue, and drops it once it isn't listed.
    struct CastMember {
        std::uint32_t seed = 0;
        int role = 0;
    };
    std::vector<CastMember> cast() const;
    const Cue* castCue(std::uint32_t seed) const;
    // A performer's body as built (floor dancers and cast): where the hands really are.
    void built(std::uint32_t seed, const dance::BodyOut& body, const DancerRun& run);
    // A cast member's run (stepped first: an act may place one performer by another, the flyer by the catcher's hands).
    void castRun(std::uint32_t seed, const DancerRun* run);
    // Once every performer is built this step: the props catch up with the hands.
    void settle(double beat);
    // What the acts draw: props (poi, the unicycle, the wheel, the hoop, the
    // silks), light trails and lights, and the floor's shadows (x, z, radius, strength).
    void props(std::vector<dance::BodyPart>& out) const;
    void fx(std::vector<stagefx::Streak>& streaks, std::vector<stagefx::SparkLight>& lights) const;
    void shadows(std::vector<std::array<float, 4>>& out) const;
    void keepOuts(std::vector<KeepOut>& out) const;
    bool any() const;
    std::string status() const;  // "poi (Dex), hoop" (the panel, logs)
    void probe(std::vector<Probe>& out) const;  // (tests: each act's ids offset by its id * 1000)
    double spb() const { return spb_; }
    std::vector<Trick> running() const;

private:
    std::vector<std::unique_ptr<Act>> acts_;
    int nextId_ = 1;
    double lastBeat_ = 0, lastT_ = -1, spb_ = 60.0 / 110.0;
    bool timed_ = false;
};

// ---- poses (character space; the tests check them)

dance::DancePose tuckPose(const dance::Skeleton& sk, float tight = 1);       // knees to the chest, hands on the knees
dance::DancePose starPose(const dance::Skeleton& sk, float open = 1);        // a cartwheel's X: arms up, legs wide
dance::DancePose archPose(const dance::Skeleton& sk, float reach = 1);       // a handspring: arms overhead, arched
dance::DancePose tadaPose(const dance::Skeleton& sk, double beat);           // arms up in a V, chest out (a finish)
dance::DancePose tablePose(const dance::Skeleton& sk);                      // on all fours (turned forward a quarter)

}  // namespace reforce::engine::circus
