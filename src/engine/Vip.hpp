#pragma once
// reforce extension (docs/dancers-design.md "VIP section"; Peter 2026-12-03: "A guest dancer can choose to enter (or
// exit) VIP. It should be a little section on the lower left side. There should be a bouncer character who mans the
// ropes and lets people in and out. The area and bouncer should appear when VIP is needed and go away when the last
// person leaves VIP."). Pure C++ (no Metal).
//
//   - Area: the corner of the floor at the front left, roped off along its right side and its back (open to the
//     camera and the frame's left edge), with a gate in the side rope near the back corner, hinged on the corner post.
//   - confine: keeps someone on their side of the ropes (inside, or out on the main floor).
//   - Ropes: the brass posts, the velvet ropes (one of them the gate, which the bouncer unhooks and swings open), the
//     neon VIP sign over the back rope, and how they come and go (posts popping up one by one, the ropes stretching
//     between them, the sign flickering on; the same backwards).
//   - Bouncer: where the bouncer stands and what he does with the gate (guarding it, arms crossed; walking over and
//     unhooking it; swinging it open and holding it while people pass; hooking it back), and his poses.

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include "engine/DancerRig.hpp"
#include "engine/Dancers.hpp"

namespace reforce::engine::vip {

// The roped-off corner, in stage units (x right, z towards the camera).
struct Area {
    float x1 = -1.6f;    // the side rope (the area's right edge)
    float z0 = -0.45f;   // the back rope (the area's back edge)
    float front = kFloorZMax;
    float edgeX = -3.4f;   // the floor's left edge at z 0 (Mingle's; it widens further back: edgeAt)
    float widenK = 0.0f;   // edgeAt(z) = edgeX * (1 + widenK * -z) (the floor's perspective widening)
    float gateA = -0.45f;  // the gate in the side rope: from its hinge (the corner post) ...
    float gateB = 0.1f;    // ... to the post it hooks onto
    float frontPost = 0.45f;  // the side rope's front post (just past the front of the floor, at the frame's bottom)
    // The ropes run on to the edges of the stage (Peter 2026-12-03: "fully block off" the VIP, from the stage camera
    // with any crowd and from the drone): the back rope from the room's left wall, the side rope on towards the
    // camera, its next post at hideZ (the first depth where a whole post is below the stage camera's frame: none
    // looming up at its bottom edge), then about .6 apart to endZ (the front of the floor).
    float wallX = -5.0f;
    float hideZ = 1.9f, endZ = 2.45f;
    float gateMid() const { return 0.5f * (gateA + gateB); }
    float edgeAt(float z) const { return edgeX * (1.0f + widenK * -z); }
    // Inside the ropes, at least `pad` from them and from the floor's left edge.
    bool inside(float x, float z, float pad = 0.0f) const {
        return x < x1 - pad && z > z0 + pad && x > edgeAt(z) + pad;
    }
};
// How big it gets (Peter 2026-12-03, "What happens when too many dancers go in the VIP area?"): kWidth wide (at z 0)
// for up to kRoomy people, growing by kPerPerson for each one more up to kCapacity (kWidthMax; and deeper, area);
// then it is full
// (the bouncer keeps the rope closed; a short line waits at it, at most kLine, the rest dance on the main floor
// until someone comes out).
inline constexpr float kWidth = 1.8f;
inline constexpr int kRoomy = 2, kCapacity = 9, kLine = 3;
inline constexpr float kWidthMax = 3.6f;
inline constexpr float kPerPerson = (kWidthMax - kWidth) / float(kCapacity - kRoomy);
// The width for `people` inside or let in.
inline float widthFor(int people) {
    return kWidth + kPerPerson * float(std::clamp(people - kRoomy, 0, kCapacity - kRoomy));
}
// The area for the stage camera now (it follows the camera as a crowd pulls it back, a little each frame), `width`
// wide at z 0 (widthFor, eased).
Area area(const StageCamera& cam, float width = kWidth);

// How far dancers keep from the ropes (stage units): inside (they are in the corner, arms over the rope now and then
// is fine) and outside (the main floor keeps clear of the area).
inline constexpr float kPadIn = 0.2f, kPadOut = 0.3f;
// Where the VIPs' spots are planned (Mingle's zone inside): further from the ropes than confine holds them, as a move
// carries the body up to about .3 from its spot (Peter 2026-12-03: "a guy still seems jammed by himself against the
// ropes"); the floor's left edge (the frame's, no rope) kPadIn as before.
inline constexpr float kPlanIn = 0.35f;
// Moves (x, z) the shortest way onto its side of the ropes: `inside` within the area (kPadIn from the ropes and the
// floor's left edge), else out of it (kPadOut from the ropes). Returns whether it moved.
// `padIn` / `padOut` other pads (a dancer's body: kBodyPadIn / kBodyPadOut).
bool confine(const Area& a, float& x, float& z, bool inside, float padIn = kPadIn, float padOut = kPadOut);
// How far a dancer's body (DancerRun::bodyX / bodyZ, where a move has carried it) keeps from the ropes.
inline constexpr float kBodyPadIn = 0.14f, kBodyPadOut = 0.2f;
// The Mingle zone for the main floor (the area cut out of it) or the VIP area.
// `line`: people in the line at the rope (the main floor then keeps clear of its front too).
Mingle::Zone zone(const Area& a, bool inside, int line = 0);

// Where people wait and walk through the gate: outside it (in front of the bouncer) and inside it, and where they
// go once through.
struct GateSpots {
    float outX, outZ;    // waiting to go in
    float inX, inZ;      // through, going in: the first spot inside
    float waitInX, waitInZ;   // waiting to go out (inside)
    float exitX, exitZ;       // through, going out: the first spot out on the floor
};
GateSpots gateSpots(const Area& a);

// ---- the bouncer and the gate

// What the bouncer is doing with the gate.
enum class Gate : std::uint8_t {
    Guard,    // closed, standing in front of it, arms crossed
    Grab,     // walking over to unhook it (the rope's end at the post)
    Swing,    // swinging it open, the rope's end in his hand
    Open,     // holding it open while people pass
    Return,   // swinging it back to the post
    Hook,     // hooking it on again
};
const char* gateName(Gate g);

class Bouncer {
public:
    // One step: `want` whether anyone is waiting to pass or passing now. `hand` where the bouncer's rope hand is
    // (world, his last built body), `at` where he is now (stage x, z).
    void step(double dt, const Area& a, bool want, dance::V3 hand, float atX, float atZ);
    Gate gate() const { return gate_; }
    // 0 closed .. 1 wide open (the rope's end out of the way): people may pass at 1.
    bool open() const { return gate_ == Gate::Open; }
    // Where he should stand and face (stage x, z, yaw: + turns to his left, 0 the audience).
    float spotX() const { return sx_; }
    float spotZ() const { return sz_; }
    float facing() const { return facing_; }
    // How much his rope hand is out holding the rope (0 arms crossed .. 1 holding it).
    float hold() const { return hold_; }
    // Where the gate rope's free end is (world): on its post, in his hand, or between them as he takes or lets go.
    dance::V3 ropeEnd() const { return end_; }
    void reset() { *this = Bouncer(); }

private:
    Gate gate_ = Gate::Guard;
    double inState_ = 0, idle_ = 0;
    float sx_ = 0, sz_ = 0, facing_ = 0.5f, hold_ = 0;
    float attach_ = 0;  // 0 on the post .. 1 in his hand
    dance::V3 end_{};
    bool started_ = false;
};

// The bouncer's pose at the music's `beat`: arms crossed, feet planted wide, a small nod on the beat and a slow look
// round the room; `hold` 0..1 blends in his right hand out in front holding the rope (and the left one waving people
// through, `wave` 0..1); `stop` 0..1 his left hand up, palm out, to whoever is first at the rope (the VIP is full).
dance::DancePose bouncerPose(double beat, const dance::Skeleton& sk, float hold, float wave, float stop = 0);
// The bouncer's look (seeded skin, beard, shades): a big guy in a black suit.
DancerSpec bouncerSpec(std::uint32_t seed);

// ---- the ropes, posts and sign

class Ropes {
public:
    // One step: `want` the area up; `gateEnd` the gate rope's free end (Bouncer::ropeEnd; ignored while the gate is
    // on its post); `beat` for the sign's pulse.
    void step(double dt, const Area& a, bool want, dance::V3 gateEnd, bool gateLoose, double beat);
    // 0 gone .. 1 all up (the carpet fades with it).
    float shown() const { return shown_; }
    bool active() const { return shown_ > 0.0f || want_; }
    bool up() const { return shown_ >= 1.0f; }
    void parts(std::vector<dance::BodyPart>& out) const;
    // The sign's two cables (each stage x, z; straight up from the sign's top, `bottom`, out of the frame), for the
    // camera drone to keep clear of (Peter 2026-12-11: "Have the drone keep clear of the VIP cables"). False while
    // the sign isn't there.
    bool signCables(std::array<std::pair<float, float>, 2>& xz, float& bottom) const;
    // Floor shadows under the posts (x, z, radius, strength).
    void shadows(std::vector<std::array<float, 4>>& out) const;
    // For tests: the posts (stage x, z) and the gate's hook post index.
    const std::vector<std::pair<float, float>>& posts() const { return posts_; }

private:
    void layoutPosts(const Area& a);
    void signPlace(float& x, float& y, float& z, float& scale) const;  // the sign's middle, and its pop-in
    float postScale(std::size_t i) const;
    float postGrow(std::size_t i) const;  // a back post the corner has just passed: coming up (0..1)
    float ropeExtent(std::size_t i) const;

    std::vector<std::pair<float, float>> posts_;  // stage (x, z), from the back left along the back rope to the corner,
                                                  // then down the side rope
    std::size_t corner_ = 0, hook_ = 0;           // the corner post (the gate's hinge) and the post it hooks onto
    Area area_;
    bool want_ = false;
    float shown_ = 0;   // 0..1 over kAppear seconds
    double beat_ = 0, t_ = 0;
    dance::V3 gateEnd_{};
    bool gateLoose_ = false;
};

inline constexpr float kPostHeight = 0.42f;  // the rope's hooks (stage units; dancers are about 1 tall)
inline constexpr float kAppear = 1.6f;       // seconds for the area to come up (and to go)

}  // namespace reforce::engine::vip
