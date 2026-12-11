#pragma once
// reforce extension (docs/dancers-design.md "Bottle service"; Peter 2026-12-09: "something that guests can request
// once they're in VIP. It will be a bottle brought out by special feminine dancers, another carrying some sort of
// sparkler or fancy thing like they do. Maybe set down on a table off to the side in the VIP area? Maybe they can
// choose the type of alcohol and it changes the bottle? Vodka, tequila, scotch?"). Pure C++ (no Metal).
//
//   - Spirit: what a guest ordered (vodka, tequila, scotch), and its bottle, built from the dancers' rounded parts:
//     a tall frosted vodka bottle with a blue label and a silver cap, a squat amber tequila bottle with a cream label
//     and a cork, a flat-sided dark scotch decanter with a black and gold label and a crystal stopper.
//   - The table: a high cocktail table (black top, brass rim and pedestal) in the VIP's back left corner, by the
//     back rope where nobody's spot is planned; the bottles stay on it for kBottleStaySeconds.
//   - BottleService: the order of things. Two servers (feminine, in black cocktail dresses) walk in from the frame's
//     left edge (the VIP is open there: no gate), one holding the bottle high, the other a lit bottle sparkler;
//     they present it at the table, the first sets it down, the sparkler burns out, and they walk back off.
//   - Sparkler: a bottle sparkler's fountain of sparks (streaks, as the cold sparks) and its warm light.

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/DancerRig.hpp"
#include "engine/Dancers.hpp"
#include "engine/StageFx.hpp"
#include "engine/Vip.hpp"

namespace reforce::engine::vip {

// ---- what was ordered

enum class Spirit : std::uint8_t { Vodka, Tequila, Scotch };
inline constexpr int kSpiritCount = 3;
const char* spiritName(Spirit s);  // "vodka", "tequila", "scotch"
// Case-insensitive; nothing for an unknown name.
std::optional<Spirit> parseSpirit(std::string_view name);
// A guest request's kind (docs/guests.md "requests"): "bottle" (vodka, the first on the menu) or "bottle:SPIRIT"
// (an unknown spirit: vodka too, so a newer page never goes unserved). Nothing: not a bottle.
std::optional<Spirit> parseBottleRequest(std::string_view kind);

// ---- the bottles and the table (stage units; a dancer is about 1 tall)

// How tall each bottle is, its stopper or cap included (before `scale`).
float bottleHeight(Spirit s);
// The bottle standing on `base` (the middle of its bottom) along `up`, `scale` x its size, appended to `out`.
void bottleParts(Spirit s, dance::V3 base, dance::V3 up, float scale, std::vector<dance::BodyPart>& out);

inline constexpr float kTableTop = 0.5f;     // the table top's height (a high cocktail table: about bar height)
inline constexpr float kTableRadius = 0.17f;
inline constexpr int kTableBottles = 3;      // the most bottles on the table: a fourth takes the oldest one's place
// How long a bottle stays on the table once set down (Peter decides; 5 minutes: a song or two).
inline constexpr double kBottleStaySeconds = 300.0;
// Where the table stands in the area: the back left corner, by the back rope (spots inside keep kPlanIn from it,
// so nobody dances there).
dance::V3 tablePlace(const Area& a);
// Where bottle `slot` (0..kTableBottles-1) stands on a table at `table` (on its top).
dance::V3 tableSlot(dance::V3 table, int slot);
// The table at `table` (on the floor), `shown` 0..1 (it pops up and sinks away), appended to `out`.
void tableParts(dance::V3 table, float shown, std::vector<dance::BodyPart>& out);

// ---- the servers

// Each server's look: feminine (generateDancer's, its seed walked on until feminine), in a black cocktail dress,
// lipstick, no hat or glasses. `role` 0 carries the bottle, 1 a sparkler in each hand.
DancerSpec serverSpec(std::uint32_t seed, int role);
// Where a server's right arm is (each 0..1, blended in this order over her arm hanging at rest): `down` reaching
// forward and down to the table top, `up` held up high beside her head (the bottle, or the sparkler), `gesture` an
// open hand out to her right, palm up (the bottle on the table: "there you go"). `both`: her left arm mirrors the
// right's `up` (the sparkler server: a sparkler in each hand, both held up; Peter 2026-12-09).
struct ServerArm {
    float up = 0, down = 0, gesture = 0;
    bool both = false;
};
// A server's pose at the music's `beat`: her left hand on her hip (or up with the right, `both`), a small sway on the
// beat, a smile; her right arm as `arm` says.
dance::DancePose serverPose(double beat, const dance::Skeleton& sk, const ServerArm& arm);

// ---- the order of things

enum class Serve : std::uint8_t {
    None,      // nothing being served (the table may still hold bottles)
    WalkIn,    // the two walking in from the frame's left edge to the table
    Present,   // at the table, the bottle held high and the sparkler burning
    SetDown,   // the bottle lowered onto the table
    Burnout,   // the sparkler burning on over it, then going out
    WalkOut,   // walking back off
};
const char* serveName(Serve s);

inline constexpr double kWalkMaxSeconds = 9.0;   // a walk that doesn't arrive (a crowd in the way) moves on anyway
inline constexpr double kPresentSeconds = 4.0;   // showing the bottle
inline constexpr double kSetDownSeconds = 1.4;   // lowering it onto the table
inline constexpr double kSparklerAfter = 2.5;    // the sparkler burning on over the bottle on the table ...
inline constexpr double kSparklerOut = 1.5;      // ... then sputtering out
inline constexpr double kTableAppear = 0.5;      // the table pops up (and sinks away)
inline constexpr double kBottleGone = 0.5;       // a bottle whose time is up shrinks away
inline constexpr int kOrderQueue = 3;            // orders waiting while one is served; more are turned away

class BottleService {
public:
    // An order (`who`: for the log): served next when nothing is (WalkIn on the next step), else waits its turn. False:
    // turned away (kOrderQueue already waiting).
    bool order(Spirit s, std::string who);
    // One step. `a`: the VIP's area now; `up`: it is up (anything else: the servers leave, what was on the table goes
    // with the table, the waiting orders are dropped). `at[i]`: where server i is (stage x, z; 0 the bottle, 1 the
    // sparkler), as last stepped (ignored while nothing is served).
    void step(double dt, const Area& a, bool up, const std::array<std::pair<float, float>, 2>& at);
    void clear();  // all gone at once

    Serve phase() const { return phase_; }
    bool serving() const { return phase_ != Serve::None; }
    Spirit spirit() const { return spirit_; }
    const std::string& who() const { return who_; }
    std::size_t waiting() const { return queue_.size(); }
    // Server i's spot and facing (yaw, + to her left; NaN: the audience, turned where she walks).
    float slotX(int i) const { return slot_[std::size_t(i)].first; }
    float slotZ(int i) const { return slot_[std::size_t(i)].second; }
    float facing(int i) const { return facing_[std::size_t(i)]; }
    // Where the servers come in and go out (off the frame's left edge).
    std::pair<float, float> entry(int i) const;
    // The bottle: in her hand (from WalkIn until it is set down; also when the VIP goes while she carries it: she
    // takes it back), and how far it has moved from her hand onto its spot on the table (0..1, SetDown).
    bool bottleInHand() const { return carrying_; }
    float settle() const;
    // Server i's right arm now (eased; serverPose).
    ServerArm arm(int i) const {  // (the sparkler server holds both hands up)
        ServerArm a = arm_[std::size_t(i)];
        a.both = i == 1;
        return a;
    }
    int slot() const { return slotNo_; }  // the table slot the bottle in hand goes to
    // The sparkler: 0 out .. 1 burning (sputtering as it goes out), and how far it has burnt down (0..1).
    float sparkle() const { return sparkle_; }
    float burnt() const { return burnt_; }

    // The table and what's on it.
    dance::V3 table() const { return table_; }
    float tableShown() const { return tableShown_; }
    struct OnTable {
        Spirit spirit;
        int slot = 0;
        double since = 0;   // when it was set down (the service's clock)
        double gone = -1;   // when it started shrinking away (-1: not yet)
    };
    const std::vector<OnTable>& bottles() const { return bottles_; }
    // A bottle's size now (1 .. 0 as it goes).
    float bottleScale(const OnTable& b) const;
    double now() const { return time_; }

private:
    void begin();
    int freeSlot();

    struct Order {
        Spirit spirit;
        std::string who;
    };
    std::deque<Order> queue_;
    Serve phase_ = Serve::None;
    bool carrying_ = false;
    Spirit spirit_ = Spirit::Vodka;
    std::string who_;
    double time_ = 0, since_ = 0;
    int slotNo_ = 0;
    int leg_[2] = {0, 0};  // the walk's waypoint: 0 the approach (in front of the table), 1 the spot (or the exit)
    std::array<std::pair<float, float>, 2> slot_{};
    std::array<float, 2> facing_{};
    std::array<ServerArm, 2> arm_{};
    float sparkle_ = 0, burnt_ = 0;
    std::uint32_t rng_ = 0x5ba1u;
    Area area_;
    dance::V3 table_{};
    float tableShown_ = 0;
    std::vector<OnTable> bottles_;
};

// ---- the sparkler's fountain

inline constexpr int kMaxSparklerSparks = 900;

class Sparkler {
public:
    explicit Sparkler(std::uint32_t seed = 7) : rng_(seed) {}
    // One step: the tip at `tip` (world), burning `level` 0..1 (0: no new sparks; those in the air fly on).
    void step(double dt, dance::V3 tip, float level);
    void streaks(std::vector<stagefx::Streak>& out) const;
    void lights(std::vector<stagefx::SparkLight>& out) const;
    bool active() const { return !sparks_.empty() || level_ > 0; }
    std::size_t count() const { return sparks_.size(); }
    void clear() { sparks_.clear(), level_ = 0, carry_ = 0; }

private:
    float rand01();
    struct Spark {
        dance::V3 p, v;
        float age = 0, life = 0.5f, heat = 1;
    };
    std::vector<Spark> sparks_;
    std::uint32_t rng_;
    dance::V3 tip_{};
    float level_ = 0, flicker_ = 1;
    double carry_ = 0;
};

// The sparkler stick in a hand (world wrist `hand`, `scale` the dancer's size), burnt down as `burnt` 0..1 goes up;
// its tip (where the sparks come from) returned.
dance::V3 sparklerParts(dance::V3 hand, float scale, float sparkle, float burnt, std::vector<dance::BodyPart>& out);

}  // namespace reforce::engine::vip
