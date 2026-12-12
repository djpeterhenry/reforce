// The lighting rig (engine/StageRig.hpp; Peter 2026-12-11, a prototype): a halo or a rectangle of box truss that comes
// down over the dancers for a big moment.
//   - hidden above the frame; started, it comes down over about 8 bars, hangs just over the dancers' heads, settles
//   - the first hit on the bar line after it lands (blinders, a real strobe: every sixteenth for two beats, then on two beats); a new move every
//     2 bars, never the same twice running, all of them come round; 16 bars of show, then the beams close and it goes
//     back up and is gone
//   - a drop while it comes down: the hit on the drop, down within a bar; started on a drop: the hit at once, down in
//     2 bars; a drop in the show: a hit and 8 more bars at least
//   - stop: closes on the next bar line; gone with the floor: the beams out at once, up in a few seconds
//   - the beams: from under the truss, never into the camera, all on one dancer in Converge; both shapes; the same
//     every run
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

#include "engine/StageRig.hpp"

using namespace reforce::engine;
using namespace reforce::engine::stagefx;
using dance::V3;

namespace {
Stage stage() {
    // As the stage camera puts it (engine::stageCamera at 16:9, dancers .42 of the frame's height).
    Stage s;
    s.halfWidth = 2.1f;
    s.eyeZ = 4.8f;
    s.eyeY = 1.4f;
    s.ceiling = 2.4f;
    s.hangY = 2.0f;
    return s;
}
struct Run {
    Rig rig;
    double beat = 0.5, drop = 0;
    std::vector<V3> targets{{-0.6f, 0.62f, -0.3f}, {0.5f, 0.62f, -0.9f}, {0.1f, 0.62f, 0.2f}};
    explicit Run(std::uint64_t seed = 1, bool hold = false) : rig(seed) { rig.setHold(hold); }  // (timed: 16 bars)
    // 120 BPM, 60 fps (or `fps`); `dropAt`: a drop on the first beat line at or after that many seconds in.
    void go(double seconds, double dropAt = -1, double fps = 60.0) {
        for (int i = 0; i < int(std::lround(seconds * fps)); ++i) {
            const double b0 = beat;
            beat += 2.0 / fps;
            if (dropAt >= 0 && i / fps >= dropAt && std::floor(beat) > std::floor(b0)) {
                drop = 1.0;
                dropAt = -1;
            } else {
                drop = std::max(0.0, drop - 0.5 / fps);  // (decaying over a bar)
            }
            rig.step(1.0 / fps, beat, 2.0, drop, stage(), targets);
        }
    }
};
float maxLevel(const Rig& r) {
    std::vector<RigBeam> b;
    r.beams(b);
    float m = 0;
    for (const auto& x : b) m = std::max(m, x.level);
    return m;
}
}  // namespace

TEST_CASE("rig: hidden; started it comes down over about 8 bars, hangs over the heads, settles") {
    Run r;
    r.go(1.0);
    CHECK(!r.rig.active());
    std::vector<dance::BodyPart> parts;
    r.rig.parts(parts);
    CHECK(parts.empty());
    r.rig.start();
    r.go(0.1);
    CHECK(r.rig.phase() == Rig::Phase::Lowering);
    CHECK(r.rig.center().y > stage().ceiling);  // above the frame
    CHECK(maxLevel(r.rig) == 0.0f);             // dark while it is up there
    r.go(8.0);                                  // half way (16 of 32 beats)
    CHECK(r.rig.phase() == Rig::Phase::Lowering);
    CHECK(r.rig.down() > 0.3f);
    CHECK(r.rig.down() < 0.7f);
    r.go(8.5);
    CHECK(r.rig.phase() == Rig::Phase::Show);
    CHECK(r.rig.down() == 1.0f);
    CHECK(std::fabs(r.rig.center().y - kRigHangY) < 0.06f);
    // The heads hang just over a dancer's head (about 1 tall), every one inside the frame's width.
    for (int i = 0; i < kRigHeads; ++i) {
        const V3 m = r.rig.headMount(i);
        CHECK(m.y > 1.25f);
        CHECK(m.y < 1.85f);
        CHECK(std::fabs(m.x) < stage().halfWidthAt(m.z));
    }
    // Settled after a few seconds (the bounce and swing gone).
    r.go(6.0);
    const float y0 = r.rig.center().y;
    r.go(0.3);
    CHECK(std::fabs(r.rig.center().y - y0) < 0.002f);
}

TEST_CASE("rig: the first hit on a bar line after it lands; a move every 2 bars; 16 bars; closes and goes up") {
    Run r;
    r.rig.start();
    r.go(16.2);  // landed (32 beats at 120 BPM: 16 s)
    REQUIRE(r.rig.phase() == Rig::Phase::Show);
    CHECK(r.rig.hits() == 0);
    CHECK(maxLevel(r.rig) > 0.1f);   // searching ...
    CHECK(maxLevel(r.rig) < 0.6f);   // ... dimmed
    int hitAt = -1;
    double hitBeat = 0;
    for (int i = 0; i < 300 && hitAt < 0; ++i) {
        r.go(1.0 / 60.0);
        if (r.rig.hits() == 1) {
            hitAt = i;
            hitBeat = r.beat;
        }
    }
    REQUIRE(hitAt >= 0);
    CHECK(std::fabs(hitBeat / 4.0 - std::round(hitBeat / 4.0)) < 0.05);  // on a bar line
    CHECK(r.rig.move() == Rig::Move::Fan);
    CHECK(r.rig.blinder() > 1.0f);
    // The strobe (Peter 2026-12-11: "don't worry about photosensitive viewers"): a flash every sixteenth through the
    // hit's first two beats, then one on each of the next two beats (counted finely: a flash is under 40 ms).
    int fast = 0, slow = 0;
    bool was = r.rig.strobe() > 0;
    fast += was;
    for (int i = 0; i < 960; ++i) {  // 4 beats at 240 steps a second
        r.go(1.0 / 240.0, -1, 240.0);
        const bool on = r.rig.strobe() > 0;
        if (on && !was) (r.beat - hitBeat < 2.0 ? fast : slow) += 1;
        was = on;
    }
    CHECK(fast == 8);
    CHECK(slow == 2);
    CHECK(maxLevel(r.rig) > 0.9f);  // full
    r.go(0.15);
    // Moves: a new one every 8 beats, never the same twice running.
    std::vector<Rig::Move> seen{r.rig.move()};
    for (int k = 0; k < 6; ++k) {
        const int before = r.rig.moves();
        r.go(4.0);  // 8 beats
        CHECK(r.rig.moves() == before + 1);
        CHECK(r.rig.move() != seen.back());
        seen.push_back(r.rig.move());
    }
    r.go(2.0);
    // 16 bars from the hit (64 beats; 60 so far): the beams close (straight down, going out) and it goes back up.
    r.go(1.6);
    CHECK(r.rig.phase() == Rig::Phase::Show);
    r.go(0.5);
    CHECK(r.rig.phase() == Rig::Phase::Closing);
    r.go(2.0);
    CHECK(r.rig.phase() == Rig::Phase::Raising);
    CHECK(maxLevel(r.rig) == 0.0f);
    r.go(8.2);  // 4 bars
    CHECK(!r.rig.active());
    std::vector<dance::BodyPart> parts;
    r.rig.parts(parts);
    CHECK(parts.empty());
}

TEST_CASE("rig: every move comes round over a few moments") {
    Run r(7);
    std::set<int> moves;
    for (int m = 0; m < 6; ++m) {
        r.rig.start();
        for (int i = 0; i < 60 * 70; ++i) {
            r.go(1.0 / 60.0);
            if (r.rig.phase() == Rig::Phase::Show && r.rig.hits() > 0) moves.insert(int(r.rig.move()));
            if (!r.rig.active()) break;
        }
    }
    CHECK(moves.size() == std::size_t(Rig::kMoves));
}

TEST_CASE("rig: a drop while it comes down lands the hit on the drop, down within a bar") {
    Run r;
    r.rig.start();
    r.go(10.0, 6.0);  // a drop 6 s in, at about 37 % of the way down
    CHECK(r.rig.hits() == 1);
    CHECK(r.rig.phase() == Rig::Phase::Show);  // down a bar after the drop
    CHECK(r.rig.down() == 1.0f);
    CHECK(maxLevel(r.rig) > 0.5f);
}

TEST_CASE("rig: started on a drop: the hit at once, down in 2 bars; a drop in the show: a hit, 8 more bars") {
    Run r;
    r.rig.start(true);
    r.go(0.05);
    CHECK(r.rig.hits() == 1);
    CHECK(r.rig.blinder() > 1.0f);
    r.go(4.2);
    CHECK(r.rig.phase() == Rig::Phase::Show);
    // 15 bars into the show (30 s), a drop: still showing 8 bars on (16 s) where it would have closed after 16.
    r.go(26.0);
    r.go(1.0, 0.0);
    CHECK(r.rig.hits() == 2);
    r.go(12.0);
    CHECK(r.rig.phase() == Rig::Phase::Show);
    r.go(6.0);
    CHECK(r.rig.phase() != Rig::Phase::Show);
}

TEST_CASE("rig: stop closes it on the next bar line; gone with the floor: dark at once, up in a few seconds") {
    Run r;
    r.rig.start(true);
    r.go(6.0);
    REQUIRE(r.rig.phase() == Rig::Phase::Show);
    r.rig.stop();
    r.go(2.1);
    CHECK(r.rig.phase() != Rig::Phase::Show);
    Run q;
    q.rig.start(true);
    q.go(6.0);
    q.rig.clear();
    q.go(1.0 / 60.0);
    CHECK(maxLevel(q.rig) == 0.0f);
    CHECK(q.rig.blinder() == 0.0f);
    q.go(2.6);
    CHECK(!q.rig.active());
    // Not lit yet (coming down, before any hit): stop sends it straight back up.
    Run s;
    s.rig.start();
    s.go(4.0);
    s.rig.stop();
    s.go(0.1);
    CHECK(s.rig.phase() == Rig::Phase::Raising);
}

TEST_CASE("rig: the beams leave the lenses under the truss, never into the camera; Converge all on one dancer") {
    for (RigShape shape : {RigShape::Halo, RigShape::Rect}) {
        Run r(3);
        r.rig.setShape(shape);
        r.rig.start(true);
        r.go(4.5);
        const V3 eye{0.0f, stage().eyeY, stage().eyeZ};
        for (int m = 0; m < Rig::kMoves; ++m) {
            r.rig.setMove(Rig::Move(m));
            for (int f = 0; f < 120; f += 7) {
                r.go(7.0 / 60.0);
                std::vector<RigBeam> beams;
                r.rig.beams(beams);
                for (const auto& b : beams) {
                    CHECK(b.o.y < r.rig.center().y);
                    CHECK(dance::dot(b.dir, dance::normalize(eye - b.o)) < std::cos(0.15f));  // not into the lens
                    CHECK(b.dir.y < 0.25f);                                                       // not up at the sky
                }
            }
        }
        r.rig.setMove(Rig::Move::Converge);
        r.go(2.0 / 60.0);
        // (Settled on the downbeat's closed shape: a beat after a bar line.)
        while (std::fmod(r.beat, 4.0) > 0.3 || std::fmod(r.beat, 4.0) < 0.2) r.go(1.0 / 60.0);
        std::vector<RigBeam> beams;
        r.rig.beams(beams);
        REQUIRE(beams.size() == std::size_t(kRigHeads));
        // All through the same point (one of the dancers): the closest approach of each to the first's target.
        int near = 0;
        for (const V3& t : r.targets) {
            int n = 0;
            for (const auto& b : beams) {
                const V3 v = t - b.o;
                const float along = dance::dot(v, b.dir);
                if (dance::length(v - b.dir * along) < 0.12f) ++n;
            }
            near = std::max(near, n);
        }
        CHECK(near == kRigHeads);
        // Its parts: the truss, the LED strips, the hoists, the heads, the blinders (well inside the stage's 8192).
        std::vector<dance::BodyPart> parts;
        r.rig.parts(parts);
        CHECK(parts.size() > 300);
        CHECK(parts.size() < 700);
    }
}

TEST_CASE("rig: the same every run") {
    Run a(5), b(5);
    a.rig.start();
    b.rig.start();
    a.go(30.0, 20.0);
    b.go(30.0, 20.0);
    REQUIRE(a.rig.active());
    for (int i = 0; i < kRigHeads; ++i) {
        CHECK(a.rig.headDir(i).x == b.rig.headDir(i).x);
        CHECK(a.rig.headDir(i).z == b.rig.headDir(i).z);
        CHECK(a.rig.headLevel(i) == b.rig.headLevel(i));
    }
    CHECK(a.rig.move() == b.rig.move());
}

TEST_CASE("rig: shape and color names") {
    CHECK(parseRigShape("halo") == RigShape::Halo);
    CHECK(parseRigShape("rect") == RigShape::Rect);
    CHECK(!parseRigShape("triangle"));
    CHECK(std::string(rigShapeName(RigShape::Rect)) == "rect");
    CHECK(rigColorKnown("looks"));
    CHECK(rigColorKnown("white"));
    CHECK(rigColorKnown("lasers"));
    CHECK(!rigColorKnown("green"));
}

TEST_CASE("lighting rig held (the default): the show runs until stopped, a drop a new hit, then up") {
    CHECK(Rig().hold());  // Peter 2026-12-11: "stay down until I ask them to go back up"
    Run r(1, true);
    r.rig.start();
    r.go(18.0);  // down, the first hit
    REQUIRE(r.rig.phase() == Rig::Phase::Show);
    REQUIRE(r.rig.hits() == 1);
    // Far past 16 bars (two minutes): still showing, a new move every 2 bars.
    const int moves = r.rig.moves();
    r.go(120.0);
    CHECK(r.rig.phase() == Rig::Phase::Show);
    CHECK(r.rig.moves() >= moves + 28);
    // A drop: a new hit (blinders), nothing else changes.
    r.go(1.0, 0.0);
    CHECK(r.rig.hits() == 2);
    CHECK(r.rig.phase() == Rig::Phase::Show);
    r.go(60.0);
    CHECK(r.rig.phase() == Rig::Phase::Show);
    // Off: the beams close on the next bar line, then up over 4 bars, gone.
    r.rig.stop();
    r.go(2.1);
    CHECK(r.rig.phase() == Rig::Phase::Closing);
    r.go(2.0);
    CHECK(r.rig.phase() == Rig::Phase::Raising);
    r.go(8.2);
    CHECK(r.rig.phase() == Rig::Phase::Gone);
    // Switched to 16 bars during a long held show: it closes on the next bar line.
    Run t(2, true);
    t.rig.start();
    t.go(60.0);
    REQUIRE(t.rig.phase() == Rig::Phase::Show);
    t.rig.setHold(false);
    t.go(2.1);
    CHECK(t.rig.phase() == Rig::Phase::Closing);
}

TEST_CASE("lighting rig from the heart meter: timed whatever the hold; more show and a fresh hit; taken over") {
    // Peter 2026-12-11: "the crowd starts it and the music lands it": down at once, the hit on the next drop (or the
    // bar line once it hangs), 16 bars, then up, even with Until off.
    Run r(1, true);
    r.rig.start();
    r.rig.setTimed(true);
    r.go(10.0, 8.0);  // a drop while it comes down: the hit
    CHECK(r.rig.hits() == 1);
    r.go(28.0);
    CHECK(r.rig.phase() == Rig::Phase::Show);
    r.go(4.5);  // 16 bars from the hit (32 s at 120 BPM)
    CHECK(r.rig.phase() != Rig::Phase::Show);
    r.go(12.0);
    CHECK(r.rig.phase() == Rig::Phase::Gone);
    CHECK_FALSE(r.rig.timed());  // (cleared once gone)

    // More: 8 bars from now and a fresh hit on the next bar line.
    Run m(2, true);
    m.rig.start();
    m.rig.setTimed(true);
    m.go(18.0);
    REQUIRE(m.rig.hits() == 1);
    m.go(25.0);  // (7 s left of the 16 bars)
    REQUIRE(m.rig.phase() == Rig::Phase::Show);
    m.rig.more(kRigHeartMoreBeats);
    m.go(2.1);
    CHECK(m.rig.hits() == 2);
    m.go(13.0);  // past where it would have closed
    CHECK(m.rig.phase() == Rig::Phase::Show);
    m.go(4.0);  // 16 beats from more: closes
    CHECK(m.rig.phase() != Rig::Phase::Show);
    // More while it closes or goes up: back to the show / down again.
    m.rig.more(kRigHeartMoreBeats);
    CHECK(m.rig.running());

    // Taken over (the DJ pressed its button): as the hold setting says (held: on and on).
    Run t(3, true);
    t.rig.start();
    t.rig.setTimed(true);
    t.go(18.0);
    t.rig.setTimed(false);
    t.go(60.0);
    CHECK(t.rig.phase() == Rig::Phase::Show);
}

TEST_CASE("lighting rig: a guest's heart turns beams onto their dancer for a beat, then they glide back") {
    Run r(4, true);
    r.rig.start(true);
    r.go(4.5);
    REQUIRE(r.rig.phase() == Rig::Phase::Show);
    r.rig.setMove(Rig::Move::Fan);
    auto onTarget = [&](int k) {
        std::vector<RigBeam> beams;
        r.rig.beams(beams);
        int n = 0;
        for (const auto& b : beams) {
            const V3 v = r.targets[std::size_t(k)] - b.o;
            const float along = dance::dot(v, b.dir);
            if (along > 0 && dance::length(v - b.dir * along) < 0.1f) ++n;
        }
        return n;
    };
    const int before = onTarget(1);
    CHECK(r.rig.heart(1) == kRigHeartHeads);
    r.go(0.3);
    CHECK(r.rig.heartHeads() == kRigHeartHeads);
    CHECK(onTarget(1) >= before + kRigHeartHeads - 1);
    CHECK(onTarget(1) >= kRigHeartHeads);
    // After the beat and the glide: back in the move.
    r.go(1.2);
    CHECK(r.rig.heartHeads() == 0);
    r.go(0.5);
    CHECK(onTarget(1) <= before + 1);
    // Rapid hearts from three dancers: split among them, never more than the cap (the move stays readable).
    CHECK(r.rig.heart(0) == 3);
    CHECK(r.rig.heart(1) == 3);
    CHECK(r.rig.heart(2) == 2);  // (at the cap: two, the oldest heart's)
    CHECK(r.rig.heartHeads() == kRigHeartCap);
    r.go(0.3);
    CHECK(onTarget(2) >= 2);
    CHECK(onTarget(1) >= 2);
    // Another heart from the same dancer: a new beat for theirs, no more heads.
    CHECK(r.rig.heart(2) == 2);
    CHECK(r.rig.heartHeads() == kRigHeartCap);
    // Not while it closes or is gone; an unknown dancer: dropped.
    r.rig.stop();
    r.go(2.1);
    CHECK(r.rig.heart(0) == 0);
    CHECK(r.rig.heartHeads() == 0);
}
