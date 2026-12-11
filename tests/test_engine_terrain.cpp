// The low-poly landscape (engine/Terrain, engine/TerrainStream, docs/terrain-design.md):
//   - Kind and Path parse (and refuse junk); the settings are clamped
//   - a chunk is a pure function of the seed (built twice, on the streamer's workers or not: the same bytes); seeds
//     differ
//   - no seams, no holes: neighbors share their edge vertices bit for bit, and every point of the ground lies in
//     exactly one triangle of the chunks around it; the streamer brings in every chunk within reach and drops those
//     left behind
//   - rivers flow downhill: the river's level never rises downstream; tributaries rise away from their junctions, their
//     water sits in their channels below the banks; lakes and tributaries happen
//   - the camera never goes below the ground (both paths, minutes of flight through drops, builds and junk), moves
//     smoothly and banks within bounds
//   - the music: a drop rushes it, a build slows and lifts it, a new framing each phrase, the beat's pulse; 120 BPM
//     without a clock; nearly the same at 30 and 144 fps
//   - tree models, the view test, the content scenes
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <tuple>

#include "engine/ObjectBeat.hpp"
#include "engine/Solids.hpp"
#include "engine/Terrain.hpp"
#include "engine/TerrainStream.hpp"
#include "scene/SceneConfig.hpp"
#include "scene/SceneFile.hpp"
#include "scene/SceneType.hpp"

using namespace reforce::engine;
namespace tr = reforce::engine::terrain;

namespace {

std::shared_ptr<const tr::World> world(std::uint64_t seed, double lakes = 0.3) {
    tr::Settings s;
    s.seed = seed;
    s.lakes = lakes;
    return std::make_shared<const tr::World>(s);
}

bool sameMesh(const tr::ChunkMesh& a, const tr::ChunkMesh& b) {
    return a.vertices.size() == b.vertices.size() && a.trees.size() == b.trees.size() &&
           a.groundVertices == b.groundVertices &&
           std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(tr::Vertex)) == 0 &&
           std::memcmp(a.trees.data(), b.trees.data(), a.trees.size() * sizeof(tr::Tree)) == 0;
}

tr::FlightClock clockAt(double t, double bpm = 124) {
    tr::FlightClock c;
    c.on = true;
    c.beat = t * bpm / 60.0;
    c.bar = c.beat / 4;
    c.phrase = c.beat / 32;
    c.energy = 0.5 + 0.4 * std::sin(0.13 * t);
    return c;
}

}  // namespace

TEST_CASE("terrain: kinds, paths and clamped settings") {
    CHECK(tr::parseLook("") == tr::Look::Natural);
    CHECK(tr::parseLook(" Neon ") == tr::Look::Neon);
    CHECK(tr::parseLook("palette") == tr::Look::Palette);
    CHECK_FALSE(tr::parseLook("plaid").has_value());
    CHECK(tr::parsePath("") == tr::Path::Flight);
    CHECK(tr::parsePath("River") == tr::Path::River);
    CHECK_FALSE(tr::parsePath("orbit").has_value());
    tr::Settings s;
    s.mountains = 9;
    s.trees = -1;
    s.lakes = std::nan("");
    s = tr::clampSettings(s);
    CHECK(s.mountains == 2.0);
    CHECK(s.trees == 0.0);
    CHECK(s.lakes == doctest::Approx(0.3));
}

TEST_CASE("terrain: a chunk is a pure function of the seed") {
    const auto w = world(7);
    tr::ChunkMesh a, b, c;
    w->buildChunk({2, 5}, a);
    w->buildChunk({-3, 1}, c);  // something else in between
    w->buildChunk({2, 5}, b);
    CHECK(sameMesh(a, b));
    CHECK(a.groundVertices == std::uint32_t(tr::kChunkTriangles) * 3);
    CHECK(a.vertices.size() % 3 == 0);
    // A second world of the same seed agrees; another seed doesn't.
    tr::World w2(w->settings());
    w2.buildChunk({2, 5}, c);
    CHECK(sameMesh(a, c));
    world(8)->buildChunk({2, 5}, c);
    CHECK_FALSE(sameMesh(a, c));
    // The streamer's workers build the same bytes.
    tr::Streamer st(w, nullptr, 3, 600);
    REQUIRE(st.wait(2.5 * tr::kChunk, 5.5 * tr::kChunk, 300, 30));
    const auto* ch = st.find({2, 5});
    REQUIRE(ch);
    tr::ChunkMesh d;
    w->buildChunk({2, 5}, d);
    std::uint64_t h = 1469598103934665603ull;
    auto bytes = [&](const void* p, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) h = (h ^ static_cast<const unsigned char*>(p)[i]) * 1099511628211ull;
    };
    bytes(d.vertices.data(), d.vertices.size() * sizeof(tr::Vertex));
    bytes(d.trees.data(), d.trees.size() * sizeof(tr::Tree));
    CHECK(ch->checksum == h);
    CHECK(ch->groundVertices == d.groundVertices);
    CHECK(ch->trees == d.trees.size());
}

TEST_CASE("terrain: neighboring chunks share their edges exactly, and the ground has no holes or overlaps") {
    const auto w = world(11);
    // A 3 x 3 block over the river (x near 0), in world coordinates (exact: chunk-local floats are 1/64 m steps).
    std::map<std::pair<int, int>, tr::ChunkMesh> m;
    for (int cz = 3; cz <= 5; ++cz)
        for (int cx = -1; cx <= 1; ++cx) w->buildChunk({cx, cz}, m[{cx, cz}]);
    struct Tri {
        double x[3], z[3];
        float y[3];
    };
    std::vector<Tri> tris;
    for (auto& [k, c] : m)
        for (std::uint32_t i = 0; i < c.groundVertices; i += 3) {
            Tri t;
            for (int j = 0; j < 3; ++j) {
                const tr::Vertex& v = c.vertices[i + std::uint32_t(j)];
                t.x[j] = double(v.x) + c.originX();
                t.z[j] = double(v.z) + c.originZ();
                t.y[j] = v.y;
            }
            tris.push_back(t);
        }
    // Shared edges: every vertex near a chunk's +x edge appears, at the same height, in its neighbor.
    auto keyOf = [](double x, double z) { return std::make_pair(std::llround(x * 64), std::llround(z * 64)); };
    std::map<std::pair<long long, long long>, float> heights;
    int shared = 0, mismatched = 0;
    for (const auto& t : tris)
        for (int j = 0; j < 3; ++j) {
            const auto key = keyOf(t.x[j], t.z[j]);
            auto it = heights.find(key);
            if (it == heights.end()) heights[key] = t.y[j];
            else if (it->second != t.y[j]) ++mismatched;
        }
    for (int cz = 3; cz <= 5; ++cz) {
        const tr::ChunkMesh& a = m[{0, cz}];
        const tr::ChunkMesh& b = m[{1, cz}];
        for (std::uint32_t i = 0; i < a.groundVertices; ++i) {
            const tr::Vertex& v = a.vertices[i];
            if (v.x < tr::kChunk - 4) continue;  // the edge's vertices (jittered up to 2.4 m)
            bool found = false;
            for (std::uint32_t k = 0; k < b.groundVertices && !found; ++k) {
                const tr::Vertex& u = b.vertices[k];
                found = double(u.x) + b.originX() == double(v.x) + a.originX() &&
                        double(u.z) + b.originZ() == double(v.z) + a.originZ() && u.y == v.y;
            }
            shared += found;
            CHECK(found);
        }
    }
    CHECK(shared > 3 * 33);
    CHECK(mismatched == 0);
    // Every point of the middle chunk lies in exactly one triangle (on the ground's projection to x, z).
    std::mt19937 rng(5);
    std::uniform_real_distribution<double> U(0.0, tr::kChunk);
    int bad = 0;
    for (int n = 0; n < 3000; ++n) {
        const double px = U(rng), pz = 4 * tr::kChunk + U(rng);
        int inside = 0;
        for (const auto& t : tris) {
            auto edge = [&](int a, int b) {
                return (t.x[b] - t.x[a]) * (pz - t.z[a]) - (t.z[b] - t.z[a]) * (px - t.x[a]);
            };
            const double e0 = edge(0, 1), e1 = edge(1, 2), e2 = edge(2, 0);
            inside += (e0 > 0 && e1 > 0 && e2 > 0) || (e0 < 0 && e1 < 0 && e2 < 0);
        }
        bad += inside != 1;
    }
    CHECK(bad == 0);
    // Water triangles always have some corner under the water; trees stand on dry ground.
    for (auto& [k, c] : m) {
        for (std::uint32_t i = c.groundVertices; i < c.vertices.size(); ++i) CHECK(tr::attrClass(c.vertices[i].attr) == tr::Water);
        for (const tr::Tree& t : c.trees) {
            const double x = double(t.x) + c.originX(), z = double(t.z) + c.originZ();
            CHECK(std::isnan(w->waterLevel(x, z)));
        }
    }
}

TEST_CASE("terrain: the streamer brings in everything within reach and drops what is left behind") {
    const auto w = world(3);
    std::atomic<int> uploads{0};
    tr::Streamer st(w, [&](const tr::ChunkMesh&) {
        ++uploads;
        return std::shared_ptr<void>(new int(1), [](void* p) { delete static_cast<int*>(p); });
    }, 3, 1200);
    double z = 0;
    REQUIRE(st.wait(0, z, 1000, 30));
    std::vector<const tr::Streamer::Chunk*> got;
    st.collect(0, z, 1000, got);
    std::vector<tr::ChunkKey> want;
    tr::chunksAround(0, z, 1000, want);
    CHECK(got.size() == want.size());
    for (const auto* c : got) CHECK(c->gpu);
    // Fly 3 km: each step, everything within 1 km is in once the workers catch up; the start is dropped.
    for (int k = 0; k < 30; ++k) {
        z += 100;
        REQUIRE(st.wait(w->riverX(z), z, 1000, 30));
    }
    CHECK_FALSE(st.find({0, 0}));
    CHECK(uploads.load() > int(want.size()));
}

TEST_CASE("terrain: rivers only flow downhill and their water stays in its channels") {
    const auto w = world(21, 0.45);
    // The main river: never rising downstream over 60 km; the banks just past the water rise above it.
    double last = w->riverLevel(-1000);
    int lakes = 0;
    for (double z = -1000; z < 60000; z += 5) {
        const double l = w->riverLevel(z);
        CHECK(l <= last + 1e-9);
        last = l;
    }
    for (std::int64_t j = 0; j < 80; ++j) lakes += w->lakeKnot(j);
    CHECK(lakes > 10);
    CHECK(w->riverLevel(60000) < w->riverLevel(0) - 300);
    for (double z = 0; z < 20000; z += 37) {
        const double hw = w->riverHalfWidth(z), x = w->riverX(z), s = w->riverSlope(z);
        const double nx = 1 / std::sqrt(1 + s * s), nz = -s / std::sqrt(1 + s * s);  // across the river
        CHECK(w->height(x, z) < w->riverLevel(z) - 1.0);                            // the middle is under water
        for (double side : {-1.0, 1.0}) {  // past the water (but not in a tributary's mouth): dry ground above it
            const double d = hw + 12.0, qx = x + side * d * nx, qz = z + side * d * nz;
            if (!std::isnan(w->waterLevel(qx, qz))) continue;
            CHECK(w->height(qx, qz) > w->riverLevel(qz) - 0.5);
        }
    }
    // Tributaries (the default lakes: fewer junctions go into a lake): rising away from the junction, their banks
    // above their water, their middle below it.
    const auto wt = world(21);
    int valid = 0;
    for (std::int64_t s = 0; s < 60; ++s) {
        const tr::Tributary t = wt->tributary(s);
        if (!t.valid) continue;
        ++valid;
        CAPTURE(s);
        double prev = wt->tributaryLevel(t, 0);
        CHECK(prev == doctest::Approx(wt->riverLevel(t.zJunction)));
        const double l1 = std::hypot(t.p[1][0] - t.p[0][0], t.p[1][1] - t.p[0][1]);
        for (double u = 40; u < t.length - 240; u += 20) {
            const double lv = wt->tributaryLevel(t, u);
            CHECK(lv >= prev);
            prev = lv;
            const int seg = u < l1 ? 0 : 1;
            const double f = seg == 0 ? u / l1 : (u - l1) / (t.length - l1);
            const auto& a = t.p[seg];
            const auto& b = t.p[seg + 1];
            const double px = a[0] + f * (b[0] - a[0]), pz = a[1] + f * (b[1] - a[1]);
            const double ex = b[0] - a[0], ez = b[1] - a[1], el = std::hypot(ex, ez);
            CHECK(wt->height(px, pz) < lv);  // water in the middle
            for (double side : {-1.0, 1.0}) {
                const double qx = px + side * (t.halfWidth + 10) * (-ez / el), qz = pz + side * (t.halfWidth + 10) * (ex / el);
                CHECK(wt->height(qx, qz) > lv - 1.5);  // banks above it (the smooth carve may dip a little)
            }
        }
    }
    MESSAGE("valid tributaries: ", valid);
    CHECK(valid >= 6);
}

TEST_CASE("terrain: the camera never goes below the ground, moves smoothly and banks within bounds") {
    for (tr::Path path : {tr::Path::Flight, tr::Path::River, tr::Path::Drift}) {
        for (std::uint64_t seed : {1ull, 99ull}) {
            CAPTURE(int(path));
            CAPTURE(seed);
            const auto w = world(seed);
            tr::Flight f(w, tr::flightDefaults(path), 0.0);
            tr::FlightControls c;
            double minClear = 1e9;
            std::array<double, 3> last{};
            double lastV = 0, maxRise = 0;
            for (int i = 0; i < 60 * 300; ++i) {
                const double t = i / 60.0;
                tr::FlightClock clk = clockAt(t);
                const double ph = std::fmod(t, 40.0);
                clk.build = ph > 20 && ph < 30 ? (ph - 20) / 10 : 0;     // a build ...
                clk.drop = ph >= 30 ? std::exp(-(ph - 30) * 2) : 0;       // ... and its drop
                if (i % 997 == 0) clk.energy = std::nan("");             // junk now and then
                if (i == 5000) clk.beat = 1e300;
                CAPTURE(i);
                const tr::FlightFrame& fr = f.step(t, clk, c);
                REQUIRE(std::isfinite(fr.eye[0]));
                REQUIRE(std::isfinite(fr.eye[1]));
                const double g = w->surface(fr.eye[0], fr.eye[2]);
                minClear = std::min(minClear, fr.eye[1] - g);
                // Nothing within 10 m around the eye comes within 4 m of it from below.
                for (int a = 0; a < 8 && i % 30 == 0; ++a) {
                    const double x = fr.eye[0] + 10 * std::cos(a * 0.785), z = fr.eye[2] + 10 * std::sin(a * 0.785);
                    CHECK(w->surface(x, z) < fr.eye[1] - 4.0);
                }
                if (i > 0) {
                    const double step = std::hypot(fr.eye[0] - last[0], fr.eye[2] - last[2]);
                    CHECK(step <= std::max(lastV, fr.speed) / 60.0 * 2.5 + 0.3);  // no jumps along
                    maxRise = std::max(maxRise, std::fabs(fr.eye[1] - last[1]));
                }
                CHECK(std::fabs(fr.roll) <= 0.35 + 1e-9);
                CHECK(fr.fov >= 15);
                CHECK(fr.fov <= 120);
                last = fr.eye;
                lastV = fr.speed;
            }
            CHECK(minClear >= 0.75 * f.clearance());
            MESSAGE("min clearance ", minClear, " m, most up or down in a frame ", maxRise, " m");
            CHECK(maxRise < 3.5);  // nor up and down (a drop's dive is the fastest: ~ 100 m in a second)
        }
    }
}

TEST_CASE("terrain: the camera's height follows the ground without steps (no jitter)") {
    // Peter 2026-12-10: "what looks like jitter in the camera pose". The height (and the aim's, ahead) is the ground's
    // maximum over a window of samples; samples entering and leaving the window made it jump by small steps many
    // times a second. Now a smooth curve: along the path its second difference over 0.5 m stays tiny, while the
    // clearance still holds (the test above).
    for (tr::Path path : {tr::Path::Flight, tr::Path::River, tr::Path::Drift}) {
        for (std::uint64_t seed : {1ull, 99ull, 7ull}) {
            CAPTURE(int(path));
            CAPTURE(seed);
            const auto w = world(seed);
            tr::Flight f(w, tr::flightDefaults(path), 0.0);
            const double base = tr::flightDefaults(path).height;
            const double dz = 0.5;
            double prev = f.cameraY(0, base, 0), prevD = 0, worst = 0, worstZ = 0;
            for (int i = 1; i < 20000; ++i) {
                const double z = i * dz;
                const double y = f.cameraY(z, base, 0);
                const double d = y - prev;
                if (i > 1 && std::fabs(d - prevD) > worst) {
                    worst = std::fabs(d - prevD);
                    worstZ = z;
                }
                prev = y;
                prevD = d;
            }
            MESSAGE("largest second difference ", worst, " m at z ", worstZ);
            CHECK(worst < 0.02);

            // The pose, frame by frame at 60 fps with a steady clock: the view direction turns, and the roll changes,
            // at rates that change little from frame to frame; the height's acceleration has no jumps (the phrases'
            // new framings swoop it up or down on purpose).
            tr::Flight g(w, tr::flightDefaults(path), 0.0);
            tr::FlightControls c;
            std::array<double, 3> d0{}, d1{};
            double ym = 0, y0 = 0, y1 = 0, r0 = 0, r1 = 0, worstA = 0, worstY = 0, worstR = 0;
            for (int i = 0; i < 60 * 120; ++i) {
                const double t = i / 60.0;
                tr::FlightClock clk = clockAt(t);
                clk.energy = 0.5;
                const tr::FlightFrame& fr = g.step(t, clk, c);
                std::array<double, 3> d{fr.aim[0] - fr.eye[0], fr.aim[1] - fr.eye[1], fr.aim[2] - fr.eye[2]};
                const double n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (auto& x : d) x /= n;
                if (i >= 2) {
                    double a2 = 0;
                    for (int k = 0; k < 3; ++k) a2 += (d[k] - 2 * d1[k] + d0[k]) * (d[k] - 2 * d1[k] + d0[k]);
                    worstA = std::max(worstA, std::sqrt(a2));
                    if (i >= 3) worstY = std::max(worstY, std::fabs(fr.eye[1] - 3 * y1 + 3 * y0 - ym));
                    worstR = std::max(worstR, std::fabs(fr.roll - 2 * r1 + r0));
                }
                d0 = d1;
                d1 = d;
                ym = y0;
                y0 = y1;
                y1 = fr.eye[1];
                r0 = r1;
                r1 = fr.roll;
            }
            MESSAGE("per frame: view (second difference) ", worstA, " rad, height (third) ", worstY, " m, roll ", worstR);
            CHECK(worstA < 2e-4);
            CHECK(worstY < 1e-3);
            CHECK(worstR < 2e-4);
        }
    }
}

TEST_CASE("terrain: Path drift goes from the overview down to the river and back, slowly") {
    // Peter 2026-12-10: "versions ... that have the viewpoint slowly and smoothly change between the two viewpoints".
    CHECK(tr::Flight::driftTarget(0) == 0.0);
    CHECK(tr::Flight::driftTarget(24) == doctest::Approx(0.5));
    CHECK(tr::Flight::driftTarget(40) == 1.0);
    CHECK(tr::Flight::driftTarget(56) == doctest::Approx(0.5));
    CHECK(tr::Flight::driftTarget(64) == 0.0);
    CHECK(tr::Flight::driftTarget(-24) == 1.0);  // (a 64-bar cycle)
    CHECK(*tr::parsePath("drift") == tr::Path::Drift);
    for (std::uint64_t seed : {1ull, 99ull}) {
        CAPTURE(seed);
        const auto w = world(seed);
        tr::Flight f(w, tr::flightDefaults(tr::Path::Drift), 0.0);
        tr::FlightControls c;
        double hiOver = 0, loRiver = 1e9, lastShare = 0;
        bool sawLow = false, sawHigh = false;
        for (int i = 0; i < 60 * 128; ++i) {  // 128 s at 120 BPM: 64 bars, one cycle
            const double t = i / 60.0;
            tr::FlightClock clk = clockAt(t, 120);
            clk.energy = 0.5;
            const tr::FlightFrame& fr = f.step(t, clk, c);
            const double share = f.riverShare();
            if (i > 0) CHECK(std::fabs(share - lastShare) < 0.01);  // slow: never more than 1% a frame
            lastShare = share;
            const double above = fr.eye[1] - w->riverLevel(fr.eye[2]);
            if (share < 0.01) {
                sawHigh = true;
                hiOver = std::max(hiOver, above);
            }
            if (share > 0.99) {
                sawLow = true;
                loRiver = std::min(loRiver, above);
            }
        }
        CHECK(sawHigh);
        CHECK(sawLow);
        MESSAGE("overview up to ", hiOver, " m over the river, river view down to ", loRiver, " m");
        CHECK(hiOver > 60);
        CHECK(loRiver < 30);
    }
}

TEST_CASE("terrain: the music moves the flight") {
    const auto w = world(5);
    tr::FlightControls c;
    // A drop rushes it (and widens the lens), a build slows it and lifts it.
    tr::Flight a(w, tr::flightDefaults(tr::Path::Flight), 0.0), b(w, tr::flightDefaults(tr::Path::Flight), 0.0);
    double vCalm = 0, vDrop = 0, yCalm = 0, yBuild = 0, fovDrop = 0;
    for (int i = 0; i <= 600; ++i) {
        const double t = i / 60.0;
        tr::FlightClock k = clockAt(t);
        k.energy = 0.5;
        const auto& fa = a.step(t, k, c);
        tr::FlightClock kd = k;
        if (t >= 8) kd.drop = std::exp(-(t - 8) * 2);
        const auto& fb = b.step(t, kd, c);
        if (i == 540) {
            vCalm = fa.speed;
            vDrop = fb.speed;
            fovDrop = fb.fov - fa.fov;
        }
    }
    CHECK(vDrop > 1.3 * vCalm);
    CHECK(fovDrop > 3);
    tr::Flight d(w, tr::flightDefaults(tr::Path::Flight), 0.0), e(w, tr::flightDefaults(tr::Path::Flight), 0.0);
    double vBuild = 0;
    for (int i = 0; i <= 600; ++i) {
        const double t = i / 60.0;
        tr::FlightClock k = clockAt(t);
        k.energy = 0.5;
        const auto& fd = d.step(t, k, c);
        k.build = std::min(1.0, t / 8);
        const auto& fe = e.step(t, k, c);
        if (i == 600) {
            vCalm = fd.speed;
            vBuild = fe.speed;
            yCalm = fd.eye[1] - w->riverLevel(fd.eye[2]);
            yBuild = fe.eye[1] - w->riverLevel(fe.eye[2]);
        }
    }
    CHECK(vBuild < 0.8 * vCalm);
    CHECK(yBuild > yCalm + 20);
    // Energy swells the speed.
    tr::Flight lo(w, tr::flightDefaults(tr::Path::River), 0.0), hi(w, tr::flightDefaults(tr::Path::River), 0.0);
    double vLo = 0, vHi = 0;
    for (int i = 0; i <= 600; ++i) {
        tr::FlightClock k = clockAt(i / 60.0);
        k.energy = 0.1;
        vLo = lo.step(i / 60.0, k, c).speed;
        k.energy = 1.0;
        vHi = hi.step(i / 60.0, k, c).speed;
    }
    CHECK(vHi > 1.2 * vLo);
    // A new framing each phrase (never the same twice running); the pulse is 1 on the beat and decays.
    tr::Flight p(w, tr::flightDefaults(tr::Path::Flight), 0.0);
    int changes = 0, lastFraming = -1;
    for (int i = 0; i <= 60 * 120; ++i) {
        const double t = i / 60.0;
        const tr::FlightClock k = clockAt(t, 120);  // a phrase every 16 s
        const auto& fr = p.step(t, k, c);
        if (lastFraming >= 0 && fr.framing != lastFraming) ++changes;
        lastFraming = fr.framing;
        const double beatFrac = k.beat - std::floor(k.beat);
        if (beatFrac < 1e-9) CHECK(fr.pulse == doctest::Approx(1.0));
        if (std::fabs(beatFrac - 0.5) < 1e-6) CHECK(fr.pulse < 0.2);
    }
    CHECK(changes == 7);  // 120 s = 7.5 phrases
    // Without the clock: no pulse, framings every 16 s (120 BPM from the start).
    tr::Flight q(w, tr::flightDefaults(tr::Path::Flight), 0.0);
    changes = 0;
    lastFraming = -1;
    for (int i = 0; i <= 60 * 64; ++i) {
        tr::FlightClock k;
        k.energy = 0.5;
        const auto& fr = q.step(i / 60.0, k, c);
        CHECK(fr.pulse == 0.0);
        if (lastFraming >= 0 && fr.framing != lastFraming) ++changes;
        lastFraming = fr.framing;
    }
    CHECK(changes == 4);
    // Nearly the same at 30 and 144 fps.
    tr::Flight s30(w, tr::flightDefaults(tr::Path::Flight), 0.0), s144(w, tr::flightDefaults(tr::Path::Flight), 0.0);
    tr::FlightFrame f30, f144;
    for (int i = 0; i <= 30 * 20; ++i) f30 = s30.step(i / 30.0, clockAt(i / 30.0), c);
    for (int i = 0; i <= 144 * 20; ++i) f144 = s144.step(i / 144.0, clockAt(i / 144.0), c);
    CHECK(std::fabs(f30.eye[2] - f144.eye[2]) < 0.01 * f144.eye[2]);
    CHECK(std::fabs(f30.eye[1] - f144.eye[1]) < 3.0);
}

TEST_CASE("terrain: tree models and the view test") {
    for (bool leafy : {false, true}) {
        const auto nearM = tr::treeModel(leafy, 0), farM = tr::treeModel(leafy, 1);
        CHECK(nearM.size() == std::size_t(tr::kTreeTris) * 3);
        CHECK(farM.size() == std::size_t(tr::kTreeFarTris) * 3);
        double top = 0;
        int foliage = 0;
        for (std::size_t i = 0; i < nearM.size(); i += 3) {
            for (int j = 0; j < 3; ++j) top = std::max(top, double(nearM[i + std::size_t(j)].y));
            foliage += nearM[i].part == 1;
            // Outward faces: away from the trunk's axis (or up / down for the caps).
            const auto& a = nearM[i];
            const auto& b = nearM[i + 1];
            const auto& c = nearM[i + 2];
            const double ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            if (nx * nx + ny * ny + nz * nz < 1e-12) continue;  // padding
            const double mx = (a.x + b.x + c.x) / 3, mz = (a.z + b.z + c.z) / 3;
            if (std::hypot(mx, mz) > 0.05) CHECK(nx * mx + nz * mz > -1e-6);
        }
        CHECK(top <= tr::treeHeight(leafy) + 0.2);
        CHECK(top >= tr::treeHeight(leafy) - 0.5);
        CHECK(foliage > 10);
    }
    const std::array<double, 3> fwd{0, 0, 1}, up{0, 1, 0};
    CHECK(tr::boxInView({-10, -10, 100}, {10, 10, 120}, fwd, up, 1.0, 1.78));     // ahead
    CHECK_FALSE(tr::boxInView({-10, -10, -120}, {10, 10, -100}, fwd, up, 1.0, 1.78));  // behind
    CHECK_FALSE(tr::boxInView({500, -10, 100}, {520, 10, 120}, fwd, up, 1.0, 1.78));   // far to the side
    CHECK(tr::boxInView({-300, -50, -300}, {300, 50, 300}, fwd, up, 1.0, 1.78));       // around the eye
}

TEST_CASE("terrain: the content scenes") {
    namespace fs = std::filesystem;
    const fs::path pkg = fs::path(REFORCE_SOURCE_DIR) / "content/Packages/reforce.Solid.package";
    struct Want {
        const char* name;
        tr::Look look;
        tr::Path path;
        bool sky;
    };
    for (const Want wnt : {Want{"(Terrain Flight)", tr::Look::Natural, tr::Path::Flight, true},
                           Want{"(Terrain River Run)", tr::Look::Natural, tr::Path::River, true},
                           Want{"(Terrain River Neon)", tr::Look::Neon, tr::Path::River, true},
                           Want{"(Terrain River Palette)", tr::Look::Palette, tr::Path::River, false},
                           Want{"Terrain Drift Neon", tr::Look::Neon, tr::Path::Drift, true},
                           Want{"Terrain Drift Palette", tr::Look::Palette, tr::Path::Drift, false},
                           Want{"(Terrain Neon)", tr::Look::Neon, tr::Path::Flight, true},
                           Want{"(Terrain Palette)", tr::Look::Palette, tr::Path::Flight, false}}) {
        CAPTURE(wnt.name);
        std::ifstream in(pkg / (std::string(wnt.name) + ".txt"));
        REQUIRE(in);
        std::stringstream ss;
        ss << in.rdbuf();
        auto file = reforce::scene::parseSceneText(ss.str(), wnt.name);
        auto cfg = std::make_shared<reforce::scene::CompiledConfig>(
            reforce::scene::compileConfig(file, reforce::scene::SceneType::Solid));
        for (const auto& d : cfg->diags.items()) {
            CAPTURE(d.message);
            CHECK(false);
        }
        REQUIRE(solidMesh(*cfg) == MeshKind::Terrain);
        CHECK(objectFollowsBeat(reforce::scene::SceneType::Solid, *cfg));
        reforce::scene::Environment env;
        env.seed = 9;
        SolidRun r(cfg, env, wnt.name, MeshKind::Terrain, 0.0, 1.0, 60.0, nullptr);
        const TerrainSettings& ts = r.terrain();
        CHECK(ts.error.empty());
        CHECK(ts.look == wnt.look);
        CHECK(ts.path == wnt.path);
        CHECK(ts.ownSky == wnt.sky);
        REQUIRE(ts.world);
        SpriteAudio a;
        a.sync.on = 1;
        double z0 = 0;
        for (int i = 0; i <= 240; ++i) {
            a.sync.beat = i / 30.0;
            a.sync.bar = a.sync.beat / 4;
            a.sync.phrase = a.sync.beat / 32;
            const SolidSpec sp = r.evaluate(i / 60.0, a);
            REQUIRE(sp.mesh == MeshKind::Terrain);
            REQUIRE(std::isfinite(sp.terrainFrame.eye[1]));
            if (i == 0) z0 = sp.terrainFrame.eye[2];
            if (i == 240) {
                CHECK(sp.terrainFrame.eye[2] > z0 + 50);  // it flies
                CHECK(sp.opacity == doctest::Approx(1.0));
            }
        }
        // The drift scenes sweep to the other look by the Objects card's Param (Kin2, Styl "PARAM"); the others
        // have no second look.
        const bool drift = wnt.path == tr::Path::Drift;
        CHECK(ts.look2.has_value() == drift);
        if (drift) {
            CHECK(*ts.look2 == (wnt.look == tr::Look::Neon ? tr::Look::Palette : tr::Look::Neon));
            CHECK(ts.ownSky2 == (*ts.look2 != tr::Look::Palette));
            a.sync.param = 0.3;
            CHECK(r.evaluate(4.1, a).style == doctest::Approx(0.3));
            a.sync.param = 0;
            CHECK(r.evaluate(4.2, a).style == doctest::Approx(0.0));
        }
    }
}

TEST_CASE("terrain: no sharp camera motions over ten minutes (the phrases' new framings ease in gently)") {
    // Peter 2026-12-10: "a few sporadic sharp camera motions". They were the phrase framings eased over two bars
    // (turns to 13 deg/s, vertical accelerations to 60 m/s^2 in the flight); over four bars about 9 and 15.
    for (tr::Path path : {tr::Path::Flight, tr::Path::River, tr::Path::Drift})
        for (std::uint64_t seed : {1ull, 99ull, 7ull, 1234ull}) {
            CAPTURE(int(path));
            CAPTURE(seed);
            const auto w = world(seed);
            tr::Flight g(w, tr::flightDefaults(path), 0.0);
            tr::FlightControls c;
            std::array<double, 3> pd{}, pe{};
            double pvy = 0, worstTurn = 0, worstAcc = 0;
            for (int i = 0; i < 60 * 600; ++i) {
                const double t = i / 60.0;
                tr::FlightClock clk = clockAt(t, 120);
                clk.energy = 0.5;
                const tr::FlightFrame& fr = g.step(t, clk, c);
                std::array<double, 3> d{fr.aim[0] - fr.eye[0], fr.aim[1] - fr.eye[1], fr.aim[2] - fr.eye[2]};
                const double n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (auto& x : d) x /= n;
                const double vy = (fr.eye[1] - pe[1]) * 60;
                if (i > 2) {
                    const double dot = std::clamp(d[0] * pd[0] + d[1] * pd[1] + d[2] * pd[2], -1.0, 1.0);
                    worstTurn = std::max(worstTurn, std::acos(dot) * 60 * 57.2958);  // deg/s
                    worstAcc = std::max(worstAcc, std::fabs((vy - pvy) * 60));      // m/s^2
                }
                pd = d;
                pe = fr.eye;
                pvy = vy;
            }
            MESSAGE("fastest turn ", worstTurn, " deg/s, largest vertical acceleration ", worstAcc, " m/s^2");
            CHECK(worstTurn < 11.0);
            CHECK(worstAcc < 22.0);
        }
}
