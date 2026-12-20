// Circus tricks (engine/Circus.hpp; docs/dancers-design.md "Circus tricks").
#include <doctest/doctest.h>

#include <cmath>

#include "engine/Circus.hpp"

using namespace reforce::engine;
using namespace reforce::engine::circus;

TEST_CASE("circus: trick names round trip") {
    for (int i = 0; i < kTrickCount; ++i) {
        const Trick t = Trick(i);
        REQUIRE(parseTrick(trickName(t)).has_value());
        CHECK(*parseTrick(trickName(t)) == t);
    }
    CHECK(!parseTrick("nope"));
}

#include <map>
#include <memory>

#include "engine/Dancers.hpp"

namespace {

using dance::V3;

// The lowest world point of a body part (its capsule's ends, each an ellipsoid r across scaled by scaleX / scaleZ).
// Sunglasses lenses (flat discs on the face) are left out.
float partLowest(const dance::BodyPart& p) {
    if (p.material == dance::Material::Lens) return 1e9f;
    const dance::Frame& f = p.frame;
    const float r = std::max(p.r0, p.r1);
    const float ext = r * std::sqrt(p.scaleX * f.x.y * p.scaleX * f.x.y + f.y.y * f.y.y + p.scaleZ * f.z.y * p.scaleZ * f.z.y);
    const float y1 = (f.o + f.y * p.len).y;
    return std::min(f.o.y, y1) - ext;
}

dance::MusicState musicAt(double beat) {
    dance::MusicState m;
    m.beat = beat;
    m.bar = beat / 4.0;
    m.phrase = m.bar / 16.0;
    return m;
}

// A small stage doing what the Visualizer does each frame: the show cues its floor performers and its cast, they
// step and are built, the show sees the bodies. Records the lowest point of every performer's body and a checksum.
struct MiniStage {
    std::vector<std::unique_ptr<DancerRun>> floor;
    std::map<std::uint32_t, std::unique_ptr<DancerRun>> cast;
    Show show;
    float lowest = 1e9f;          // the lowest any performer's body part reaches (world y)
    double lowestT = 0;           // when
    double sum = 0;               // positions summed (determinism)
    int steps = 0, castSeen = 0;
    bool nonFinite = false;
    // The physics probes (Show::probe) frame by frame: id -> (beat, probe).
    std::map<int, std::vector<std::pair<double, Probe>>> probes;
    std::map<int, std::vector<std::size_t>> probeFrames;  // (each record's frame: an index into heads)
    // Each frame's performers' heads (center, radius; world), for props passing through them.
    std::vector<std::vector<std::pair<V3, float>>> heads;
    // Each frame's performers' trunks (head, chest, pelvis: center, radius; world) and the props' capsules (ends,
    // radius), for props passing through bodies.
    struct Seg3 {
        V3 a, b;
        float r;
        float rim = 0;  // > 0: a dome (a ball's top half, clipped; the rim's radius): nothing below its center
    };
    std::vector<std::vector<std::pair<V3, float>>> trunks;
    std::vector<std::vector<Seg3>> propParts;

    explicit MiniStage(int n) {
        static const dance::Style kStyles[] = {dance::Style::Jazz, dance::Style::House, dance::Style::Pop,
                                               dance::Style::Disco};
        for (int i = 0; i < n; ++i) {
            floor.push_back(std::make_unique<DancerRun>(generateDancer(kStyles[i % 4], std::uint32_t(i + 1)),
                                                        std::uint32_t(100 + i), 0.0, 0.0, 0.0));
            floor.back()->setSlot(-0.6f + 0.6f * float(i), -0.1f * float(i % 2));
        }
    }
    std::vector<Who> who() const {
        std::vector<Who> out;
        for (const auto& d : floor) {
            Who w;
            w.seed = d->seed();
            w.name = d->name();
            w.x = d->x();
            w.z = d->z();
            w.facing = d->facing();
            w.size = d->size();
            w.sk = d->skeleton();
            out.push_back(w);
        }
        return out;
    }
    Ctx ctx(double t, double dt) const {
        Ctx c;
        c.t = t;
        c.dt = dt;
        c.m = musicAt(t * 110.0 / 60.0);
        c.left = [](float) { return -1.8f; };
        c.right = [](float) { return 1.8f; };
        return c;
    }
    void frame(double t, double dt) {
        const Ctx c = ctx(t, dt);
        show.step(c, who());
        auto apply = [&](DancerRun& run, const Cue* cue) {
            DanceDirection dir;
            if (cue) {
                if (std::isfinite(cue->x)) run.setSlot(cue->x, cue->z);
                dir.pose = cue->pose;
                dir.facing = cue->facing;
                dir.floorRoom = -1.0f;
                run.setStunt(cue->stunt);
                run.setHuman(0);
            } else if (run.inStunt()) {
                run.setStunt({});
            }
            run.step(t, dt, c.m, 1.0f, dir);
        };
        for (auto& d : floor) apply(*d, show.cueFor(d->seed()));
        const auto want = show.cast();
        std::erase_if(cast, [&](const auto& kv) {
            return std::none_of(want.begin(), want.end(), [&](const auto& m) { return m.seed == kv.first; });
        });
        for (const auto& m : want) {
            auto& run = cast[m.seed];
            if (!run) run = std::make_unique<DancerRun>(castSpec(m.seed, m.role), m.seed, t, c.m.beat, 0.0);
            show.castRun(m.seed, run.get());
            apply(*run, show.castCue(m.seed));
        }
        castSeen = std::max(castSeen, int(cast.size()));
        auto look = [&](DancerRun& run, bool performing) {
            dance::BodyOut out;
            run.build(out);
            show.built(run.seed(), out, run);
            if (!performing) return;
            for (const auto& p : out.parts) {
                if (!std::isfinite(p.frame.o.y) || !std::isfinite(p.len)) nonFinite = true;
                if (partLowest(p) < lowest) {
                    lowest = partLowest(p);
                    lowestT = t;
                }
            }
            sum += out.rootFloor.x + out.rootFloor.z + out.headCenter.y;
            heads.back().push_back({out.headCenter, run.skeleton().headR * out.size});
            const dance::Skeleton& sk = run.skeleton();
            const dance::DancePose& pose = run.poseNow();
            trunks.back().push_back({out.headCenter, sk.headR * out.size});
            trunks.back().push_back({run.worldOf(dance::chestFrame(sk, pose).point({0, 0.5f * sk.shoulderY, 0})), 0.1f * out.size});
            trunks.back().push_back({run.worldOf(dance::pelvisAt(sk, pose)), 0.1f * out.size});
        };
        heads.emplace_back();
        trunks.emplace_back();
        for (auto& d : floor) look(*d, show.performing(d->seed()));
        for (auto& [seed, run] : cast) look(*run, true);
        show.settle(c.m.beat);
        std::vector<Probe> pr;
        show.probe(pr);
        for (const Probe& q : pr) {
            probes[q.id].push_back({c.m.beat, q});
            probeFrames[q.id].push_back(heads.size() - 1);
        }
        std::vector<dance::BodyPart> props;
        show.props(props);
        propParts.emplace_back();
        for (const auto& p : props) {
            if (!std::isfinite(p.frame.o.x) || !std::isfinite(p.frame.o.y)) nonFinite = true;
            if (p.material == dance::Material::Box) continue;
            const bool dome = p.len == 0 && p.clip[1] < 0 && p.clip[0] == 0 && p.clip[2] == 0 && p.clip[3] == 0;
            const float r = std::max(p.r0, p.r1);
            propParts.back().push_back({p.frame.o, p.frame.o + p.frame.y * p.len, r * (dome ? std::max(p.scaleX, p.scaleZ) : 1.0f),
                                        dome ? r * std::max(p.scaleX, p.scaleZ) : 0.0f});
        }
        ++steps;
    }
    // Runs until the show is over (or `maxSeconds`); false if it never ended.
    bool runTrick(const std::string& trick, double maxSeconds, double stopAt = 1e9) {
        const double dt = 1.0 / 30.0;
        double t = 0;
        for (; t < 1.0; t += dt) frame(t, dt);  // settle onto the floor
        const auto err = show.start(*parseTrick(trick), who(), ctx(t, dt));
        if (!err.empty()) {
            MESSAGE(err);
            return false;
        }
        for (; t < maxSeconds; t += dt) {
            if (t >= stopAt) {
                show.stopAll(ctx(t, dt).m.beat);
                stopAt = 1e9;
            }
            frame(t, dt);
            if (!show.any() && cast.empty()) return true;
        }
        return false;
    }
};

// The physics of what the probes saw: free flights fall at g (straight across, a parabola down), nothing jumps
// from one frame to the next, contacts stay put while planted.
struct Physics {
    float worstFall = 0;    // the largest error of a free flight's acceleration, as a share of g
    float worstStep = 0;    // the largest move of a probe in one frame (stage units)
    float worstSlide = 0;   // the largest slide of a planted contact
    int flights = 0;        // free flights seen (5 frames or longer)
    double airBeats = 0;
    int worstId = -1;       // where the worst fall error was
    double worstBeat = 0;
};
Physics physicsOf(const MiniStage& st) {
    Physics r;
    for (const auto& [id, recs] : st.probes) {
        V3 plantedAt{};
        bool wasPlanted = false;
        int run = 0;
        for (std::size_t k = 0; k < recs.size(); ++k) {
            const Probe& q = recs[k].second;
            if (k > 0) r.worstStep = std::max(r.worstStep, dance::length(q.p - recs[k - 1].second.p));
            if (q.planted) {
                if (!wasPlanted) plantedAt = q.p;
                r.worstSlide = std::max(r.worstSlide, dance::length(q.p - plantedAt));
            }
            wasPlanted = q.planted;
            run = q.air ? run + 1 : 0;
            if (run == 5) ++r.flights;
            if (q.air && k > 0 && recs[k - 1].second.air) r.airBeats += recs[k].first - recs[k - 1].first;
            // (Three frames in the same flight: the acceleration between them.)
            if (run >= 3) {
                const auto& a = recs[k - 2];
                const auto& b = recs[k - 1];
                const double d1 = b.first - a.first, d2 = recs[k].first - b.first;
                if (d1 < 1e-6 || d2 < 1e-6) continue;
                const V3 v1 = (b.second.p - a.second.p) * float(1.0 / d1), v2 = (q.p - b.second.p) * float(1.0 / d2);
                const V3 acc = (v2 - v1) * float(2.0 / (d1 + d2));
                const float err = dance::length(acc - V3{0, -q.g, 0}) / std::max(1e-6f, q.g);
                if (err > r.worstFall) {
                    r.worstFall = err;
                    r.worstId = id;
                    r.worstBeat = recs[k].first;
                }
            }
        }
    }
    return r;
}

// How deep any prop part goes into a performer's head, chest or pelvis (the worst over the run; < 0: clear by that
// much), and when.
struct Clearance {
    float worst = 1e9f;
    double t = 0;
    V3 at{}, a{}, b{};
    int part = 0;  // 0 head, 1 chest, 2 pelvis
    int dancer = 0;
};
Clearance propClearance(const MiniStage& st, double dt = 1.0 / 30.0, double from = 0, int parts = 7) {
    Clearance c;
    for (std::size_t f = std::size_t(from / dt); f < st.propParts.size() && f < st.trunks.size(); ++f)
        for (const auto& s : st.propParts[f])
            for (std::size_t k = 0; k < st.trunks[f].size(); ++k) {
                if (!(parts & (1 << (k % 3)))) continue;
                const auto& [p, r] = st.trunks[f][k];
                const V3 ab = s.b - s.a;
                const float ll = dance::dot(ab, ab);
                const float u = ll > 1e-9f ? std::clamp(dance::dot(p - s.a, ab) / ll, 0.0f, 1.0f) : 0.0f;
                float gap = dance::length(p - (s.a + ab * u)) - r - s.r;
                if (s.rim > 0 && p.y < s.a.y)  // (below a dome: as far as its rim's disk)
                    gap = std::hypot(std::max(0.0f, std::hypot(p.x - s.a.x, p.z - s.a.z) - s.rim), s.a.y - p.y) - r;
                if (gap < c.worst) {
                    c.worst = gap;
                    c.t = double(f) * dt;
                    c.at = p;
                    c.a = s.a;
                    c.b = s.b;
                    c.part = int(k % 3);
                    c.dancer = int(k / 3);
                }
            }
    return c;
}

// How far one performer's trunk (head, chest, pelvis) goes into another's (> 0: into).
}  // namespace

TEST_CASE("circus: the trick poses' hand targets are within arm's reach") {
    const dance::Skeleton sk = dance::makeSkeleton(generateDancer(dance::Style::Ballet, std::uint32_t(3)).look);
    const float reach = sk.upperArm + sk.forearm;
    for (const dance::DancePose& p : {tuckPose(sk), starPose(sk), archPose(sk), tadaPose(sk, 0.0), tablePose(sk)}) {
        const V3 sL{sk.shoulderHalf, sk.shoulderY, 0}, sR{-sk.shoulderHalf, sk.shoulderY, 0};
        CHECK(dance::length(p.handL - sL) <= reach * 1.02f);
        CHECK(dance::length(p.handR - sR) <= reach * 1.02f);
    }
}

TEST_CASE("circus: a stunt places its anchor point where asked, and the floor anchor keeps the body on the floor") {
    DancerRun run(generateDancer(dance::Style::Ballet, std::uint32_t(2)), 9, 0.0, 0.0, 0.0);
    double t = 0;
    for (; t < 1; t += 1.0 / 30) run.step(t, 1.0 / 30, musicAt(t * 2), 1.0f);
    const dance::Skeleton sk = run.skeleton();
    // Pelvis: the pelvis lands on `at` (turned upside down, too).
    DancerRun::Stunt s;
    s.on = 1;
    s.anchor = DancerRun::Anchor::Pelvis;
    s.at = {0.3f, 1.5f, -0.2f};
    s.pitch = 3.14159f;
    run.setStunt(s);
    DanceDirection dir;
    dir.pose = [sk](double) { return dance::restPose(sk); };
    for (int i = 0; i < 30; ++i, t += 1.0 / 30) run.step(t, 1.0 / 30, musicAt(t * 2), 1.0f, dir);
    const V3 pelvis = run.worldOf({0, sk.hipY, 0});
    CHECK(dance::length(pelvis - s.at) < 0.02f);
    // Floor: whatever the turn, the lowest point of the body rests on the floor (a handspring's quarter turn, a tuck
    // upside down).
    for (float pitch : {0.0f, 0.8f, 1.57f, 2.4f, 3.14f, -1.2f}) {
        DancerRun::Stunt f;
        f.on = 1;
        f.anchor = DancerRun::Anchor::Floor;
        f.at = {0, 0, 0};
        f.pitch = pitch;
        run.setStunt(f);
        for (int i = 0; i < 10; ++i, t += 1.0 / 30) run.step(t, 1.0 / 30, musicAt(t * 2), 1.0f, dir);
        dance::BodyOut out;
        run.build(out);
        float lowest = 1e9f;
        for (const auto& p : out.parts) lowest = std::min(lowest, partLowest(p));
        MESSAGE("pitch " << pitch << ": lowest " << lowest);
        CHECK(lowest > -0.04f);
        CHECK(lowest < 0.1f);
    }
}

TEST_CASE("circus: every trick plays through and ends, its performers above the floor, the same each time") {
    struct Case {
        const char* trick;
        int dancers;
        double seconds;
    };
    for (const Case& k : {Case{"tumble", 3, 40}, Case{"poi", 3, 60}, Case{"fire", 3, 60}, Case{"unicycle", 3, 60},
                          Case{"hoop", 1, 90}, Case{"wheel", 3, 40},
                          Case{"silks", 1, 90}, Case{"teeter", 3, 40}}) {
        CAPTURE(std::string(k.trick));
        double sums[2] = {0, 0};
        for (int run = 0; run < 2; ++run) {
            MiniStage st(k.dancers);
            REQUIRE(st.runTrick(k.trick, k.seconds));
            CHECK(!st.nonFinite);
            // (Feet on the floor reach a little below its plane: the soles' rounded capsules.)
            CHECK(st.lowest > -0.05f);
            sums[run] = st.sum;
            if (run == 0) MESSAGE(std::string(k.trick) << ": lowest " << st.lowest << " at " << st.lowestT << " s, " << st.steps << " frames");
            if (std::string(k.trick) == "hoop") CHECK(st.castSeen == 1);
            if (std::string(k.trick) == "silks") CHECK(st.castSeen == 1);
        }
        CHECK(sums[0] == doctest::Approx(sums[1]).epsilon(1e-9));
    }
}

TEST_CASE("circus: off winds every act down soon") {
    for (const char* trick : {"poi", "unicycle", "hoop", "tumble", 
                              "wheel", "silks", "teeter"}) {
        CAPTURE(trick);
        MiniStage st(3);
        // Asked to stop 6 s in: over within about 8 bars of it.
        REQUIRE(st.runTrick(trick, 6.0 + 8 * 4 * 60.0 / 110.0 + 4.0, 6.0));
    }
}

TEST_CASE("circus physics: a tumbling pass flies parabolas between planted feet") {
    MiniStage st(3);
    REQUIRE(st.runTrick("tumble", 40));
    const Physics ph = physicsOf(st);
    MESSAGE("tumble: " << ph.flights << " flights (" << ph.airBeats << " beats in the air), fall error " << ph.worstFall
                       << " g (beat " << ph.worstBeat << "), step " << ph.worstStep << ", slide " << ph.worstSlide
                       << ", lowest " << st.lowest << " at " << st.lowestT << " s");
    // Two passes of three saltos.
    CHECK(ph.flights == 6);
    CHECK(ph.worstFall < 0.05f);
    CHECK(ph.worstSlide < 0.01f);
    // The center of mass never jumps (the limbs swing faster).
    float step = 0;
    for (const auto& [id, recs] : st.probes)
        if (id % 1000 == 0)
            for (std::size_t k = 1; k < recs.size(); ++k) step = std::max(step, dance::length(recs[k].second.p - recs[k - 1].second.p));
    MESSAGE("tumble: the center of mass moves at most " << step << " a frame");
    CHECK(step < 0.08f);
    CHECK(st.lowest > -0.05f);
}

TEST_CASE("circus physics: the German wheel rolls without slipping, round the performer, never through them") {
    MiniStage st(3);
    REQUIRE(st.runTrick("wheel", 50));
    float slip = 0, gap = 0, maxGap = -1e9f;
    double slipBeat = 0;
    int n = 0;
    for (const auto& [id, recs] : st.probes)
        if (id % 1000 == 1)
            for (const auto& [b, q] : recs) {
                ++n;
                if (q.p.x > slip) {
                    slip = q.p.x;
                    slipBeat = b;
                }
                gap = std::min(gap, q.p.y);
                maxGap = std::max(maxGap, q.p.y);
            }
    const Clearance cl = propClearance(st);
    MESSAGE("wheel: " << n << " frames, the contact slips at most " << slip << " a beat (beat " << slipBeat << "), floor gap "
                      << gap << " .. " << maxGap << ", props into a trunk " << -cl.worst << " at " << cl.t << " s (part "
                      << cl.part << " at " << cl.at.x << " " << cl.at.y << " " << cl.at.z << "; prop " << cl.a.x << " " << cl.a.y << " "
                      << cl.a.z << " - " << cl.b.x << " " << cl.b.y << " " << cl.b.z << ")");
    REQUIRE(n > 100);
    CHECK(slip < 0.02f);  // (rolling across it goes up to ~.8 a beat)
    CHECK(gap > -0.003f);
    CHECK(maxGap < 0.003f);
    CHECK(cl.worst > -0.01f);
}

TEST_CASE("circus physics: teeterboard jumps and somersaults fly parabolas under one gravity") {
    MiniStage st(3);
    REQUIRE(st.runTrick("teeter", 40));
    const Physics ph = physicsOf(st);
    MESSAGE("teeter: " << ph.flights << " flights (" << ph.airBeats << " beats in the air), fall error " << ph.worstFall
                       << " g (beat " << ph.worstBeat << "), step " << ph.worstStep << ", lowest " << st.lowest);
    CHECK(ph.flights >= 11);  // the climb, four jumps down, four throws, two hops down
    CHECK(ph.worstFall < 0.05f);
    CHECK(ph.worstStep < 0.12f);
}

TEST_CASE("circus physics: the silks' star drop falls freely, the strands round the body") {
    MiniStage st(1);
    REQUIRE(st.runTrick("silks", 90));
    const Physics ph = physicsOf(st);
    MESSAGE("silks: " << ph.flights << " flights, fall error " << ph.worstFall << " g, step " << ph.worstStep);
    CHECK(ph.flights == 1);
    CHECK(ph.worstFall < 0.05f);
    // The strands pass the head and chest, never through them (wrapped round the hips, they touch the pelvis). From
    // 2.5 s: coming down from above the frame, the body turns upside down out of sight.
    const Clearance cl = propClearance(st, 1.0 / 30.0, 2.5, 3);
    MESSAGE("silks: strands into the head or chest " << -cl.worst << " at " << cl.t << " s");
    CHECK(cl.worst > -0.01f);
}

TEST_CASE("circus physics: the unicycle rolls without slipping, the feet on its pedals") {
    MiniStage st(3);
    REQUIRE(st.runTrick("unicycle", 80));
    float slip = 0, foot = 0;
    int n = 0;
    for (const auto& [id, recs] : st.probes)
        if (id % 1000 == 0)
            for (const auto& [beat, q] : recs) {
                ++n;
                foot = std::max(foot, q.p.x);
                slip = std::max(slip, q.p.y);
            }
    MESSAGE("unicycle: " << n << " frames, slip " << slip << " per beat, ankle off its pedal " << foot);
    CHECK(n > 100);
    CHECK(slip < 0.01f);
    CHECK(foot < 0.02f);
}

TEST_CASE("circus physics: no prop passes through a performer's head or chest") {
    // (The pelvis is left out: sitting on a saddle or a bar, or wrapped in silks, it touches by design, and its ball
    // is wider than the hips.)
    struct Case {
        const char* trick;
        int dancers;
    };
    for (const Case& k : {Case{"poi", 3}, Case{"fire", 3},
                          Case{"unicycle", 3}, Case{"hoop", 1}, 
                          Case{"teeter", 3}, Case{"wheel", 3}}) {
        CAPTURE(std::string(k.trick));
        MiniStage st(k.dancers);
        REQUIRE(st.runTrick(k.trick, std::string(k.trick) == "hoop" || std::string(k.trick) == "silks" ? 90 : 60));
        const Clearance cl = propClearance(st, 1.0 / 30.0, 0.0, 3);
        MESSAGE(std::string(k.trick) << ": props into a head or chest " << -cl.worst << " at " << cl.t << " s");
        CHECK(cl.worst > -0.01f);
    }
}
