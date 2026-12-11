#pragma once
// reforce extension (docs/terrain-design.md, Peter 2026-12-09: "develop a new object. I want a generative low-polygon
// terrain with trees and rivers and mountains that you fly through"): an endless low-poly landscape (Mesh="terrain").
// The CPU side, pure C++: the world (heights, rivers, lakes, trees; a pure function of the seed), its chunks' meshes,
// the camera's flight through it and the tree models. render/TerrainPipeline draws it; engine/TerrainStream builds the
// chunks on worker threads.
//
// The world (meters; x right, y up, z the way the flight goes, downstream):
//   - A main river meanders along z (x = riverX(z), three sines of seeded wavelengths and phases). Its water level
//     riverLevel(z) only ever falls downstream: knots every kKnot m, each segment's fall eased by a seeded amount
//     (a calm stretch or rapids at the knots); at a lake knot both neighboring segments are flat at the knot, where the
//     river widens into a lake. So the whole world descends slowly along z (invisible: only relative heights show).
//   - The terrain is the water level, plus the river's channel (below the water) and its banks rising away from it,
//     plus relief that is never negative (rolling hills near the valley floor, ridged mountains further out, a slowly
//     varying "mountain region" so some stretches are gorges and others open plains). Never below the water outside
//     a channel, so there are no stray ponds.
//   - Tributaries join from either side every kTribSlot m (seeded, never two in a row on one side): a bent two-piece
//     path going upstream and away from the river, carving a V-shaped valley into the relief. Their water level rises
//     with the distance from the junction (half the main valley's bank rise over that distance), so they always run
//     downhill into the river and their water is always below the ground around them; a path that would come back
//     near the river or run downstream is dropped.
//   - Chunks: kChunk m squares of kCells x kCells grid cells (kGrid m), every vertex jittered a little sideways (by its
//     global grid index, so neighboring chunks share their edge vertices exactly: no seams), each cell two triangles,
//     each triangle one flat color (Class: grass, forest floor, rock, snow, shore (the bed too); plus water triangles over
//     the channels). Trees on a jittered grid, at most one per cell, sitting exactly on the facet below them: conifers
//     and round leafy trees by height, slope, moisture and seeded forest patches.
//
// The flight (Flight): the camera follows a smoothed copy of the river's course (it cuts the tight bends), at a height
// above the water (Hite) that rises over anything in its way: the ground in a window around and ahead of it, smoothed,
// so it climbs before a hill and never comes closer than a clearance (tested). It looks ahead along the path, banks
// into the turns (by the path's curvature x the speed squared, Bank), and moves with the music:
//   - speed: the cruise (Spd) swells with the music's energy (smoothed over ~2 s); a drop rushes it (x1.7, easing back
//     over two bars) with a wider lens; a build slows it and lifts the camera for a view over the land;
//   - every phrase (the clock's, else every 16 s) a new framing, eased in over the first two bars: left, middle or right
//     of the path, lower or higher, looking further or nearer; on every bar a gentle lean;
//   - beat: a pulse (1 on the beat, decaying over it) for the pipeline's light accents and the trees' bob.
// Without a confident clock: 120 BPM from the start. Deterministic: a function of the seed and the frame sequence;
// junk inputs are clamped.

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace reforce::engine::terrain {

inline constexpr double kGrid = 8.0;                 // meters between grid vertices
inline constexpr int kCells = 32;                    // cells per chunk side
inline constexpr double kChunk = kGrid * kCells;     // 256 m
inline constexpr int kChunkTriangles = 2 * kCells * kCells;
inline constexpr double kKnot = 700.0;               // the river profile's knots (m)
inline constexpr double kFall = 0.012;               // the river's mean fall (m per m)
inline constexpr double kTribSlot = 700.0;           // a tributary may join every this many m

// The look (Kind): natural greens under a low sun, synthwave neon, or the ColorMap's colors.
enum class Look { Natural, Neon, Palette };
// The flight (Path): high over the valleys and between the mountains, low along the river, or drifting slowly from one
// to the other and back (Peter 2026-12-10).
enum class Path { Flight, River, Drift };
std::optional<Look> parseLook(const std::string& s);  // "natural" | "neon" | "palette" ("" = natural)
std::optional<Path> parsePath(const std::string& s);  // "flight" | "river" | "drift" ("" = flight)
const char* lookName(Look l);
const char* pathName(Path p);

// Triangle classes (the pipeline colors them by look).
enum Class : std::uint8_t {
    Grass = 0, Forest, Rock, Snow, Shore, Bed, Water, Trunk, Conifer, Leafy, kClassCount
};

// Load time (the scene's Seed, Mntn, Tree, Lake).
struct Settings {
    std::uint64_t seed = 1;
    double mountains = 1.0;  // Mntn: the mountains' height x this (0..2)
    double trees = 1.0;      // Tree: the forests' density x this (0..2)
    double lakes = 0.3;      // Lake: the chance a river knot is a lake (0..1)
};
Settings clampSettings(Settings s);

// A chunk vertex: x, z in meters from the chunk's corner (0..kChunk), y the world height. attr: class (bits 0-3),
// jitter (bits 4-11, a per-triangle random byte), aux (bits 12-19: grass moisture, snow / rock amount). All three
// vertices of a triangle carry the same attr.
struct Vertex {
    float x, y, z;
    std::uint32_t attr;
};
static_assert(sizeof(Vertex) == 16);
inline std::uint32_t packAttr(int cls, int jitter, int aux) {
    return std::uint32_t(cls & 15) | (std::uint32_t(jitter & 255) << 4) | (std::uint32_t(aux & 255) << 12);
}
inline int attrClass(std::uint32_t a) { return int(a & 15); }
// Water triangles: aux is the depth under them (0 at the bank .. 255 at the main river's full depth), and bits 20-23
// how fast the main river falls there (0 calm .. 15 the steepest rapids at a knot; 0 for side streams).
inline std::uint32_t withRapids(std::uint32_t attr, int rapids) { return attr | (std::uint32_t(rapids & 15) << 20); }

// A tree: its foot (chunk-local x, z; world y), attr: type (bit 0: 1 = leafy), scale byte (bits 1-8: .7 + 1.0 v/255),
// hue byte (bits 9-16), phase byte (bits 17-24: its turn about up and its sway phase).
struct Tree {
    float x, y, z;
    std::uint32_t attr;
};
static_assert(sizeof(Tree) == 16);
double treeScale(std::uint32_t attr);
inline bool treeLeafy(std::uint32_t attr) { return (attr & 1u) != 0; }

struct ChunkKey {
    std::int32_t x = 0, z = 0;
    bool operator==(const ChunkKey& o) const { return x == o.x && z == o.z; }
    bool operator!=(const ChunkKey& o) const { return !(*this == o); }
};

// One chunk: the ground triangles (kChunkTriangles x 3 vertices), then the water triangles, and its trees.
struct ChunkMesh {
    ChunkKey key;
    std::vector<Vertex> vertices;  // ground first, then water
    std::uint32_t groundVertices = 0, waterVertices = 0;
    std::vector<Tree> trees;
    float yMin = 0, yMax = 0;      // the vertices' and treetops' height range (culling)
    double originX() const { return double(key.x) * kChunk; }
    double originZ() const { return double(key.z) * kChunk; }
};

// A tributary (tests, and the height function's own use).
struct Tributary {
    bool valid = false;
    int side = 1;                         // +1: joins from +x, -1 from -x
    double zJunction = 0;                 // where it meets the river (on the river's course)
    std::array<double, 2> p[3]{};         // junction, bend, source (x, z)
    double length = 0;                    // along the path (m)
    double halfWidth = 7;                 // at the junction (narrowing towards the source)
};

class World {
public:
    explicit World(const Settings& s);
    const Settings& settings() const { return s_; }

    // The main river: course, water level (non-increasing in z), half width.
    double riverX(double z) const;
    double riverSlope(double z) const;  // d riverX / dz
    double riverLevel(double z) const;
    double riverHalfWidth(double z) const;
    bool lakeKnot(std::int64_t j) const;

    // The ground's height (the triangles interpolate it between grid vertices), the water level there (NaN: no
    // water channel there), and max(ground, water) for the camera.
    double height(double x, double z) const;
    double waterLevel(double x, double z) const;
    double surface(double x, double z) const;
    // Height above the river level at z (the "altitude" that snow, rock and trees go by).
    double snowLine(double x, double z) const;

    Tributary tributary(std::int64_t slot) const;
    double tributaryLevel(const Tributary& t, double u) const;  // water level u m upstream from the junction

    // The camera's course: the river's, smoothed (Path picks how much), and its first two derivatives.
    double pathX(Path p, double z) const;
    double pathSlope(Path p, double z) const;
    double pathCurve(Path p, double z) const;

    // A chunk's mesh (any thread; pure).
    void buildChunk(ChunkKey key, ChunkMesh& out) const;

    // The global grid vertex (gx, gz): its jittered position.
    std::array<double, 2> gridPoint(std::int64_t gx, std::int64_t gz) const;

    struct Detail {
        double h = 0;          // terrain height
        double water = 0;      // water level (NaN: none)
        double level = 0;      // the main river's level at z
        double moisture = 0;   // 0..1
        double forest = 0;     // -1..1 forest patches
        double alt = 0;        // h - level
        double snow = 0;       // the snow line here (altitude)
    };
    Detail sample(double x, double z) const;

private:
    struct Row {  // what depends on z only
        double level, mx, slope, halfWidth, valley;
    };
    Row row(double z) const;
    Detail sampleRow(double x, double z, const Row& r) const;
    double profileE(double z) const;  // the river's "effective distance": riverLevel = -kFall x this

    Settings s_;
    std::uint64_t seed_;
    double wav_[3]{}, amp_[3]{}, phase_[3]{};
};

// Chunks whose squares come within `radius` of (x, z), nearest first.
void chunksAround(double x, double z, double radius, std::vector<ChunkKey>& out);
inline ChunkKey chunkOf(double x, double z) {
    return {std::int32_t(std::floor(x / kChunk)), std::int32_t(std::floor(z / kChunk))};
}

// Tree models (flat-shaded triangles, the foot at the origin, up +y, about 10 m tall at scale 1). `lod` 0: near (kTreeTris
// triangles), 1: far (kTreeFarTris). Unused triangles are degenerate. part: 0 trunk, 1 foliage.
struct TreeVertex {
    float x, y, z;
    std::uint32_t part;
};
inline constexpr int kTreeTris = 32;
inline constexpr int kTreeFarTris = 8;
std::vector<TreeVertex> treeModel(bool leafy, int lod);
double treeHeight(bool leafy);  // at scale 1

// --------------------------------------------------------------------------------------------------------- the flight

struct FlightSettings {
    Path path = Path::Flight;
    double cruise = 45;     // m/s (Spd's default)
    double height = 85;     // m above the river (Hite's default)
    double clearance = 38;  // m above the ground at least
    double lateral = 110;   // the framings' sideways reach (m)
    double lookAhead = 260; // m
    double fov = 62;        // degrees
    double pitch = 0.16;    // radians down
};
FlightSettings flightDefaults(Path p);

struct FlightControls {
    double speed = std::nan("");   // Spd (m/s); NaN: the path's
    double height = std::nan("");  // Hite (m); NaN: the path's
    double fov = 0;                // Fov (degrees); 0: the path's
    double bank = 1;               // Bank: the turns' roll x this (0..3)
    double swell = 0.3;            // Swel: how much the energy swells the speed (0..1)
};

struct FlightClock {
    bool on = false;
    double beat = 0, bar = 0, phrase = 0, build = 0, drop = 0;
    double energy = 0;  // the music's energy (ENERGY; ~0..1)
};

struct FlightFrame {
    std::array<double, 3> eye{0, 0, 0};
    std::array<double, 3> aim{0, 0, 1};
    double roll = 0;     // radians (positive: banks left, the horizon turning clockwise)
    double fov = 62;     // degrees, vertical
    double speed = 0;    // m/s
    double pulse = 0;    // 1 on the beat, decaying over it
    double barPulse = 0; // 1 on the bar line, decaying over the bar
    double drop = 0;     // 0..1 a drop's rush
    double build = 0;    // 0..1
    double beat = 0;     // the clock's beat (or 120 BPM from the start)
    double seconds = 0;  // since the start
    int framing = 0;     // the phrase's framing (0..5)
};

class Flight {
public:
    Flight(std::shared_ptr<const World> world, const FlightSettings& fs, double startTime);
    const FlightFrame& step(double t, const FlightClock& clk, const FlightControls& c);
    const FlightFrame& frame() const { return f_; }
    const FlightSettings& settings() const { return fs_; }
    // The camera's height at path position z for a base height (above the river) and sideways offset: above the
    // ground everywhere near it (tested).
    double cameraY(double z, double base, double lateral) const;
    double clearance() const { return fs_.clearance; }
    // Path drift: how far it is from the overview (0) to the river (1) now.
    double riverShare() const { return m_; }
    // Path drift's schedule, in bars since the start: the overview for 16 bars, 16 bars easing down to the river, the
    // river for 16, 16 easing back up (a 64-bar cycle).
    static double driftTarget(double barsIn);

private:
    double groundMax(std::int64_t i) const;  // the ground's maximum across the path at sample i (z = i x kSample)
    double needAt(std::int64_t j) const;     // the height the camera needs at node j (z = j x kSample)
    // Path drift: the path is the flight's and the river's mixed by m_ (their x is linear in the mix). The ground to
    // clear, per node (cached, smooth along the path): around the flight path (its reach), around the river path, and
    // across both and everything between; at either end the matching one, between them easing into the one across
    // both (safe wherever the mixed path is), so the height is smooth in the path and in the mix.
    double px(double z) const;
    double pslope(double z) const;
    double pcurve(double z) const;
    double driftGround(int which, std::int64_t i) const;  // 0 flight, 1 river, 2 across both: the sample's max
    double driftNode(int which, std::int64_t j) const;    // the window average of driftGround (no clearance)
    double driftNeed(double z) const;
    static constexpr double kSample = 8.0;

    std::shared_ptr<const World> world_;
    FlightSettings fs_;
    double start_ = 0;
    double lastT_ = 0;
    bool first_ = true;
    double z_ = 0;                // along the path
    double energy_ = 0;           // smoothed
    double rush_ = 0;             // a drop's rush (decays)
    double rushS_ = 0;            // ... eased in (a third of a second), so the camera never jumps
    double beat_ = 0;             // the beat (the clock's; carried on at 120 BPM over frames without one)
    bool dropHigh_ = false;
    double build_ = 0;            // smoothed
    double lat_ = 0, latFrom_ = 0, latTo_ = 0;
    double lift_ = 0, liftFrom_ = 0, liftTo_ = 0;
    double ahead_ = 1, aheadFrom_ = 1, aheadTo_ = 1;
    std::int64_t phrase_ = -1;
    double phraseStart_ = 0;      // in beats
    double roll_ = 0;
    // The ground samples' cache (pure: a cache only).
    mutable std::vector<std::int64_t> cacheKey_;
    mutable std::vector<double> cacheVal_;
    mutable std::vector<std::int64_t> needKey_;
    mutable std::vector<double> needVal_;
    // Path drift.
    bool drift_ = false;
    FlightSettings fsF_, fsR_;     // the two ends
    double m_ = 0;                 // the river's share now (smoothed)
    double startBar_ = 0;
    mutable std::vector<std::int64_t> dgKey_[3], dnKey_[3];
    mutable std::vector<double> dgVal_[3], dnVal_[3];
    FlightFrame f_;
};

// Frustum test for culling: is the box [x0, x1] x [y0, y1] x [z0, z1] (relative to the eye) inside the view of a
// camera looking along `fwd` (unit) with `up`, vertical fov (radians) and aspect? Conservative.
bool boxInView(const std::array<double, 3>& lo, const std::array<double, 3>& hi, const std::array<double, 3>& fwd,
               const std::array<double, 3>& up, double fovY, double aspect);

}  // namespace reforce::engine::terrain
