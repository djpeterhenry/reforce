// reforce extension: an endless low-poly landscape (Mesh="terrain"). See Terrain.hpp and docs/terrain-design.md.
#include "engine/Terrain.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace reforce::engine::terrain {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTau = 2.0 * kPi;
constexpr double kDepth = 3.5;         // the river's depth at its middle (m)
constexpr double kBankRise = 0.10;     // the banks' slope at the water (m per m)
constexpr double kBankScale = 350.0;   // ... flattening out to kBankRise x this (35 m)
constexpr double kWaterMargin = 10.0;  // the main river's water reaches this far past its half width (into the banks)
constexpr double kTribMargin = 8.0;
constexpr double kTribDepth = 2.0;
constexpr double kTribWall = 0.34;     // a tributary's valley walls (m per m)
constexpr double kTribAlpha = 0.5;     // its level: this share of the main valley's bank rise ...
constexpr double kTribSigma = 0.35;    // ... over this share of the distance up it

inline std::uint64_t mix64(std::uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
inline std::uint64_t hash2(std::int64_t x, std::int64_t z, std::uint64_t seed) {
    return mix64(seed ^ (std::uint64_t(x) * 0x9E3779B97F4A7C15ull) ^ (std::uint64_t(z) * 0xC2B2AE3D27D4EB4Full));
}
inline double unit(std::uint64_t h) { return double(h >> 11) * (1.0 / 9007199254740992.0); }  // [0, 1)

constexpr double kGrad[16][2] = {
    {1.0, 0.0},       {0.92388, 0.38268},  {0.70711, 0.70711},  {0.38268, 0.92388},
    {0.0, 1.0},       {-0.38268, 0.92388}, {-0.70711, 0.70711}, {-0.92388, 0.38268},
    {-1.0, 0.0},      {-0.92388, -0.38268}, {-0.70711, -0.70711}, {-0.38268, -0.92388},
    {0.0, -1.0},      {0.38268, -0.92388}, {0.70711, -0.70711},  {0.92388, -0.38268}};

// Gradient noise, about -1..1.
double noise(double x, double z, std::uint64_t seed) {
    const double fx = std::floor(x), fz = std::floor(z);
    const std::int64_t ix = std::int64_t(fx), iz = std::int64_t(fz);
    const double dx = x - fx, dz = z - fz;
    auto g = [&](std::int64_t a, std::int64_t b, double px, double pz) {
        const double* v = kGrad[hash2(a, b, seed) & 15];
        return v[0] * px + v[1] * pz;
    };
    const double n00 = g(ix, iz, dx, dz), n10 = g(ix + 1, iz, dx - 1, dz);
    const double n01 = g(ix, iz + 1, dx, dz - 1), n11 = g(ix + 1, iz + 1, dx - 1, dz - 1);
    const double u = dx * dx * dx * (dx * (dx * 6 - 15) + 10), v = dz * dz * dz * (dz * (dz * 6 - 15) + 10);
    const double a = n00 + (n10 - n00) * u, b = n01 + (n11 - n01) * u;
    return 1.4 * (a + (b - a) * v);
}

// Fractal sums, each octave turned a little (no grid-aligned features).
double fbm(double x, double z, int octaves, std::uint64_t seed) {
    double sum = 0, amp = 1, norm = 0;
    for (int o = 0; o < octaves; ++o) {
        sum += amp * noise(x, z, seed + std::uint64_t(o) * 0x632BE59BD9B4E019ull);
        norm += amp;
        amp *= 0.5;
        const double nx = 1.6 * x - 1.2 * z, nz = 1.2 * x + 1.6 * z;  // x2, turned ~37 degrees
        x = nx + 17.3;
        z = nz - 5.1;
    }
    return sum / norm;
}

// Ridged multifractal, 0..1 (sharp crests).
double ridged(double x, double z, int octaves, std::uint64_t seed) {
    double sum = 0, amp = 1, norm = 0, w = 1;
    for (int o = 0; o < octaves; ++o) {
        double n = 1.0 - std::fabs(noise(x, z, seed + std::uint64_t(o) * 0x632BE59BD9B4E019ull));
        n *= n;
        n *= w;
        w = std::clamp(n * 1.8, 0.0, 1.0);
        sum += amp * n;
        norm += amp;
        amp *= 0.5;
        const double nx = 1.6 * x - 1.2 * z, nz = 1.2 * x + 1.6 * z;
        x = nx + 31.7;
        z = nz + 11.9;
    }
    return std::clamp(sum / norm, 0.0, 1.0);
}

inline double smoothstep(double e0, double e1, double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}
inline double smin(double a, double b, double k) {
    const double h = std::max(k - std::fabs(a - b), 0.0) / k;
    return std::min(a, b) - h * h * k * 0.25;
}
inline double bankRise(double d) { return kBankRise * kBankScale * std::tanh(std::max(0.0, d) / kBankScale); }

// Distance from p to segment ab, and the share t along it.
inline double segDistance(double px, double pz, const std::array<double, 2>& a, const std::array<double, 2>& b,
                          double& t) {
    const double ex = b[0] - a[0], ez = b[1] - a[1];
    const double l2 = ex * ex + ez * ez;
    t = l2 > 0 ? std::clamp(((px - a[0]) * ex + (pz - a[1]) * ez) / l2, 0.0, 1.0) : 0.0;
    const double dx = px - (a[0] + t * ex), dz = pz - (a[1] + t * ez);
    return std::sqrt(dx * dx + dz * dz);
}

std::string lower(const std::string& s) {
    std::string r;
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c))) r.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    return r;
}

}  // namespace

std::optional<Look> parseLook(const std::string& s) {
    const std::string n = lower(s);
    if (n.empty() || n == "natural") return Look::Natural;
    if (n == "neon" || n == "synthwave") return Look::Neon;
    if (n == "palette" || n == "colormap") return Look::Palette;
    return std::nullopt;
}
std::optional<Path> parsePath(const std::string& s) {
    const std::string n = lower(s);
    if (n.empty() || n == "flight") return Path::Flight;
    if (n == "river") return Path::River;
    if (n == "drift") return Path::Drift;
    return std::nullopt;
}
const char* lookName(Look l) {
    switch (l) {
        case Look::Natural: return "natural";
        case Look::Neon: return "neon";
        case Look::Palette: return "palette";
    }
    return "?";
}
const char* pathName(Path p) { return p == Path::River ? "river" : p == Path::Drift ? "drift" : "flight"; }

Settings clampSettings(Settings s) {
    auto c = [](double v, double lo, double hi, double fb) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fb; };
    s.mountains = c(s.mountains, 0.0, 2.0, 1.0);
    s.trees = c(s.trees, 0.0, 2.0, 1.0);
    s.lakes = c(s.lakes, 0.0, 1.0, 0.3);
    return s;
}

double treeScale(std::uint32_t attr) { return 0.7 + double((attr >> 1) & 255u) / 255.0; }

// ------------------------------------------------------------------------------------------------------- the world

World::World(const Settings& s) : s_(clampSettings(s)), seed_(mix64(s.seed ^ 0x7E44A1Bull)) {
    const double lo[3] = {2000, 900, 430}, hi[3] = {2800, 1300, 600};
    const double alo[3] = {150, 30, 6}, ahi[3] = {210, 55, 12};
    for (int i = 0; i < 3; ++i) {
        const std::uint64_t h = hash2(i, 1, seed_);
        wav_[i] = kTau / (lo[i] + (hi[i] - lo[i]) * unit(h));
        amp_[i] = alo[i] + (ahi[i] - alo[i]) * unit(mix64(h));
        phase_[i] = kTau * unit(mix64(h + 7));
    }
}

double World::riverX(double z) const {
    return amp_[0] * std::sin(wav_[0] * z + phase_[0]) + amp_[1] * std::sin(wav_[1] * z + phase_[1]) +
           amp_[2] * std::sin(wav_[2] * z + phase_[2]);
}
double World::riverSlope(double z) const {
    return amp_[0] * wav_[0] * std::cos(wav_[0] * z + phase_[0]) + amp_[1] * wav_[1] * std::cos(wav_[1] * z + phase_[1]) +
           amp_[2] * wav_[2] * std::cos(wav_[2] * z + phase_[2]);
}

bool World::lakeKnot(std::int64_t j) const { return unit(hash2(j, 91, seed_)) < s_.lakes; }

double World::profileE(double z) const {
    const double q = z / kKnot, jf = std::floor(q);
    const std::int64_t j = std::int64_t(jf);
    const double u = q - jf;
    const double lam = lakeKnot(j) || lakeKnot(j + 1) ? 1.0 : -0.6 + 1.2 * unit(hash2(j, 77, seed_));
    return kKnot * (jf + u - lam / kTau * std::sin(kTau * u));
}
double World::riverLevel(double z) const { return -kFall * profileE(z); }

double World::riverHalfWidth(double z) const {
    double w = 16.0 + 5.0 * noise(z / 650.0, 0.37, seed_ + 11);
    const std::int64_t j0 = std::int64_t(std::floor(z / kKnot + 0.5));
    for (std::int64_t j = j0 - 1; j <= j0 + 1; ++j) {
        if (!lakeKnot(j)) continue;
        const double lw = 60.0 + 90.0 * unit(hash2(j, 13, seed_));
        const double u = (z - double(j) * kKnot) / (0.26 * kKnot);
        w += lw * std::exp(-u * u);
    }
    return w;
}

World::Row World::row(double z) const {
    Row r;
    r.level = riverLevel(z);
    r.mx = riverX(z);
    r.slope = riverSlope(z);
    r.halfWidth = riverHalfWidth(z);
    r.valley = std::max(200.0 + 120.0 * noise(z / 1700.0, 4.21, seed_ + 12), 2.2 * r.halfWidth + 60.0);
    return r;
}

double World::snowLine(double x, double z) const {
    return (230.0 + 60.0 * noise(x / 800.0, z / 800.0, seed_ + 9)) * std::max(0.45, s_.mountains);
}

Tributary World::tributary(std::int64_t slot) const {
    Tributary t;
    auto draw = [&](std::int64_t k, bool& present, int& side) {
        const std::uint64_t h = hash2(k, 501, seed_);
        present = unit(h) < 0.6;
        side = (h >> 7) & 1 ? 1 : -1;
    };
    bool present = false, prevPresent = false;
    int side = 1, prevSide = 1;
    draw(slot, present, side);
    draw(slot - 1, prevPresent, prevSide);
    if (!present || (prevPresent && prevSide == side)) return t;  // never two in a row on one side
    const std::uint64_t h = hash2(slot, 502, seed_);
    const double zj = (double(slot) + 0.2 + 0.6 * unit(h)) * kTribSlot;
    // Not into a lake (its width would swallow the junction).
    const std::int64_t jk = std::int64_t(std::floor(zj / kKnot + 0.5));
    for (std::int64_t j = jk - 1; j <= jk + 1; ++j)
        if (lakeKnot(j) && std::fabs(zj - double(j) * kKnot) < 420.0) return t;
    const double mx = riverX(zj), sl = riverSlope(zj);
    const double fl = std::sqrt(1 + sl * sl);
    const double fx = sl / fl, fz = 1 / fl;                    // downstream
    const double ox = double(side) * fz, oz = -double(side) * fx;  // outward
    const double th1 = (55.0 + 20.0 * unit(mix64(h + 1))) * kPi / 180.0;
    const double th2 = (35.0 + 25.0 * unit(mix64(h + 2))) * kPi / 180.0;
    const double l1 = 300.0 + 250.0 * unit(mix64(h + 3)), l2 = 450.0 + 500.0 * unit(mix64(h + 4));
    t.side = side;
    t.zJunction = zj;
    t.p[0] = {mx, zj};
    t.p[1] = {mx + l1 * (std::sin(th1) * ox - std::cos(th1) * fx), zj + l1 * (std::sin(th1) * oz - std::cos(th1) * fz)};
    t.p[2] = {t.p[1][0] + l2 * (std::sin(th2) * ox - std::cos(th2) * fx),
              t.p[1][1] + l2 * (std::sin(th2) * oz - std::cos(th2) * fz)};
    t.length = l1 + l2;
    t.halfWidth = 7.0 + 4.0 * unit(mix64(h + 5));
    // It must keep away from the river (so its level stays under the main valley's banks) and run upstream.
    for (int k = 1; k <= 16; ++k) {
        const double u = t.length * double(k) / 16.0;
        double px, pz;
        if (u <= l1) {
            px = t.p[0][0] + (t.p[1][0] - t.p[0][0]) * u / l1;
            pz = t.p[0][1] + (t.p[1][1] - t.p[0][1]) * u / l1;
        } else {
            px = t.p[1][0] + (t.p[2][0] - t.p[1][0]) * (u - l1) / l2;
            pz = t.p[1][1] + (t.p[2][1] - t.p[1][1]) * (u - l1) / l2;
        }
        const double s2 = riverSlope(pz);
        const double d = std::fabs(px - riverX(pz)) / std::sqrt(1 + s2 * s2);
        if (d < kTribSigma * u + 15.0 + riverHalfWidth(pz) || pz > zj + 5.0) return t;
    }
    t.valid = true;
    return t;
}

double World::tributaryLevel(const Tributary& t, double u) const {
    return riverLevel(t.zJunction) + kTribAlpha * bankRise(kTribSigma * std::clamp(u, 0.0, t.length));
}

World::Detail World::sampleRow(double x, double z, const Row& r) const {
    Detail o;
    o.level = r.level;
    const double d = std::fabs(x - r.mx) / std::sqrt(1 + r.slope * r.slope);
    const double w = r.halfWidth;
    const double bank = d < w ? -kDepth * (1 - (d / w) * (d / w)) : bankRise(d - w);
    const double hillsN = fbm(x / 320.0, z / 320.0, 4, seed_ + 1);
    const double hills = 30.0 * (0.5 + 0.5 * hillsN) * (0.5 + 0.5 * hillsN);
    const double valleyMask = smoothstep(w + 6.0, w + 70.0, d);
    const double open = smoothstep(0.0, r.valley, d);
    const double far = smoothstep(0.4 * r.valley, r.valley + 400.0, d);
    double relief = valleyMask * hills * (0.35 + 0.65 * open);
    if (far > 0 && s_.mountains > 0) {
        const double region = 0.3 + 0.7 * smoothstep(-0.35, 0.45, fbm(x / 2600.0, z / 2600.0, 2, seed_ + 2));
        const double ridge = ridged(x / 1000.0, z / 1000.0, 5, seed_ + 3);
        relief += valleyMask * s_.mountains * 480.0 * region * far * std::pow(ridge, 1.6);
    }
    double h = r.level + bank + relief;
    double water = d < w + kWaterMargin ? r.level : std::numeric_limits<double>::quiet_NaN();
    // Tributaries: those whose valleys may reach here (their paths run upstream from their junctions, at most
    // ~1.4 km; their walls steepen, so they carve nothing past ~350 m from the path: nothing is that high).
    const std::int64_t s0 = std::int64_t(std::floor((z - 450.0) / kTribSlot));
    const std::int64_t s1 = std::int64_t(std::floor((z + 1800.0) / kTribSlot));
    for (std::int64_t sl = s0; sl <= s1; ++sl) {
        const Tributary t = tributary(sl);
        if (!t.valid) continue;
        double t0 = 0, t1 = 0;
        const double d0 = segDistance(x, z, t.p[0], t.p[1], t0);
        const double d1 = segDistance(x, z, t.p[1], t.p[2], t1);
        const double l1 = std::hypot(t.p[1][0] - t.p[0][0], t.p[1][1] - t.p[0][1]);
        const double dt = std::min(d0, d1);
        const double u = d0 <= d1 ? t0 * l1 : l1 + t1 * (t.length - l1);
        const double level = tributaryLevel(t, u);
        const double wt = t.halfWidth * std::clamp((t.length - u) / 220.0, 0.2, 1.0);
        const double carve =
            level + (dt < wt ? -kTribDepth * (1 - (dt / wt) * (dt / wt)) : (dt - wt) * (kTribWall + 0.006 * (dt - wt)));
        if (carve < h + 3.0) h = smin(h, carve, 3.0);
        if (dt < wt + kTribMargin && std::isnan(water)) water = level;
    }
    o.h = h;
    o.water = water;
    o.alt = h - r.level;
    o.snow = snowLine(x, z);
    o.moisture = std::clamp(0.5 + 0.5 * fbm(x / 900.0, z / 900.0, 3, seed_ + 5) +
                                0.35 * (1 - smoothstep(w, w + 160.0, d)),
                            0.0, 1.0);
    o.forest = fbm(x / 420.0, z / 420.0, 3, seed_ + 6);
    return o;
}

World::Detail World::sample(double x, double z) const { return sampleRow(x, z, row(z)); }
double World::height(double x, double z) const { return sample(x, z).h; }
double World::waterLevel(double x, double z) const { return sample(x, z).water; }
double World::surface(double x, double z) const {
    const Detail d = sample(x, z);
    return std::isnan(d.water) ? d.h : std::max(d.h, d.water);
}

double World::pathX(Path p, double z) const {
    const double k1 = p == Path::River ? 0.8 : 0.35, k2 = p == Path::River ? 0.3 : 0.0;
    return amp_[0] * std::sin(wav_[0] * z + phase_[0]) + k1 * amp_[1] * std::sin(wav_[1] * z + phase_[1]) +
           k2 * amp_[2] * std::sin(wav_[2] * z + phase_[2]);
}
double World::pathSlope(Path p, double z) const {
    const double k1 = p == Path::River ? 0.8 : 0.35, k2 = p == Path::River ? 0.3 : 0.0;
    return amp_[0] * wav_[0] * std::cos(wav_[0] * z + phase_[0]) +
           k1 * amp_[1] * wav_[1] * std::cos(wav_[1] * z + phase_[1]) +
           k2 * amp_[2] * wav_[2] * std::cos(wav_[2] * z + phase_[2]);
}
double World::pathCurve(Path p, double z) const {
    const double k1 = p == Path::River ? 0.8 : 0.35, k2 = p == Path::River ? 0.3 : 0.0;
    return -(amp_[0] * wav_[0] * wav_[0] * std::sin(wav_[0] * z + phase_[0]) +
             k1 * amp_[1] * wav_[1] * wav_[1] * std::sin(wav_[1] * z + phase_[1]) +
             k2 * amp_[2] * wav_[2] * wav_[2] * std::sin(wav_[2] * z + phase_[2]));
}

std::array<double, 2> World::gridPoint(std::int64_t gx, std::int64_t gz) const {
    // Jittered up to .3 of a cell, in 1/64 m steps (so chunk-local coordinates are exact floats).
    const std::uint64_t h = hash2(gx, gz, seed_ + 21);
    const double jx = std::round((unit(h) - 0.5) * 0.6 * kGrid * 64.0) / 64.0;
    const double jz = std::round((unit(mix64(h)) - 0.5) * 0.6 * kGrid * 64.0) / 64.0;
    return {double(gx) * kGrid + jx, double(gz) * kGrid + jz};
}

void World::buildChunk(ChunkKey key, ChunkMesh& out) const {
    constexpr int N = kCells + 1;
    out.key = key;
    out.vertices.clear();
    out.trees.clear();
    out.vertices.reserve(std::size_t(kChunkTriangles) * 3 + 1024);
    const std::int64_t gx0 = std::int64_t(key.x) * kCells, gz0 = std::int64_t(key.z) * kCells;
    const double ox = out.originX(), oz = out.originZ();
    struct P {
        double x, z;
        Detail d;
    };
    std::vector<P> g(std::size_t(N) * N);
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const auto p = gridPoint(gx0 + i, gz0 + j);
            g[std::size_t(j * N + i)] = {p[0], p[1], sample(p[0], p[1])};
        }
    float yMin = std::numeric_limits<float>::max(), yMax = -std::numeric_limits<float>::max();
    auto vtx = [&](const P& p, double y, std::uint32_t attr) {
        Vertex v{float(p.x - ox), float(y), float(p.z - oz), attr};
        yMin = std::min(yMin, v.y);
        yMax = std::max(yMax, v.y);
        out.vertices.push_back(v);
    };
    // Each cell's two triangles (the diagonal alternates in a checkerboard), as corner indices into g.
    struct Tri {
        int a, b, c;
        int cls;
        double ny;
    };
    std::vector<Tri> tris;
    tris.reserve(std::size_t(kChunkTriangles));
    for (int j = 0; j < kCells; ++j)
        for (int i = 0; i < kCells; ++i) {
            const int a = j * N + i, b = a + 1, c = a + N, d = c + 1;
            const bool flip = ((gx0 + i + gz0 + j) & 1) != 0;
            const int t[2][3] = {{a, flip ? c : d, b}, {flip ? b : a, c, d}};
            // Winding: counter-clockwise seen from above (+y): (a, d, b) and (a, c, d), or (a, c, b) and (b, c, d).
            for (int k = 0; k < 2; ++k) tris.push_back({t[k][0], t[k][1], t[k][2], 0, 1});
        }
    for (std::size_t ti = 0; ti < tris.size(); ++ti) {
        Tri& t = tris[ti];
        const P &A = g[std::size_t(t.a)], &B = g[std::size_t(t.b)], &C = g[std::size_t(t.c)];
        const double ux = B.x - A.x, uy = B.d.h - A.d.h, uz = B.z - A.z;
        const double vx = C.x - A.x, vy = C.d.h - A.d.h, vz = C.z - A.z;
        double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        const double nl = std::sqrt(nx * nx + ny * ny + nz * nz);
        ny = nl > 0 ? std::fabs(ny) / nl : 1;
        (void)nx;
        (void)nz;
        t.ny = ny;
        const double meanH = (A.d.h + B.d.h + C.d.h) / 3;
        int wet = 0;
        double wl = 0;
        for (const P* p : {&A, &B, &C})
            if (!std::isnan(p->d.water)) {
                ++wet;
                wl += p->d.water;
            }
        if (wet) wl /= wet;
        const double alt = (A.d.alt + B.d.alt + C.d.alt) / 3, snow = (A.d.snow + B.d.snow + C.d.snow) / 3;
        const double forest = (A.d.forest + B.d.forest + C.d.forest) / 3;
        const double moist = (A.d.moisture + B.d.moisture + C.d.moisture) / 3;
        const std::uint64_t h = hash2(gx0 * 2 + std::int64_t(ti % (2 * kCells)), gz0 + std::int64_t(ti / (2 * kCells)),
                                      seed_ + 31);
        const int jitter = int(h & 255);
        int cls = Grass, aux = int(std::clamp(moist, 0.0, 1.0) * 255.0);
        if (wet && meanH < wl + 1.2) {
            // The river's bed and banks one sand color (Peter 2026-12-10: a darker bed peeking out beside the water
            // was distracting; Bed is no longer used).
            cls = Shore;
        } else if (alt > snow + 14.0 * (double(jitter) / 255.0 - 0.5) && ny > 0.55) {
            cls = Snow;
            aux = int(std::clamp((alt - snow) / 120.0, 0.0, 1.0) * 255.0);
        } else if (ny < 0.72 || alt > snow - 35.0) {
            cls = Rock;
            aux = int(std::clamp(alt / 400.0, 0.0, 1.0) * 255.0);
        } else if (forest > 0.12 + 0.3 * (0.5 - moist)) {
            cls = Forest;
        }
        // Alpine meadows: the grass dries out towards the rock.
        if (cls == Grass || cls == Forest) aux = int(std::clamp(moist - 0.5 * smoothstep(snow - 160.0, snow - 40.0, alt), 0.0, 1.0) * 255.0);
        t.cls = cls;
        const std::uint32_t attr = packAttr(cls, jitter, aux);
        vtx(A, A.d.h, attr);
        vtx(B, B.d.h, attr);
        vtx(C, C.d.h, attr);
    }
    out.groundVertices = std::uint32_t(out.vertices.size());
    // Water: over every triangle whose three corners are in a channel, where some of it is under the water.
    for (std::size_t ti = 0; ti < tris.size(); ++ti) {
        const Tri& t = tris[ti];
        const P &A = g[std::size_t(t.a)], &B = g[std::size_t(t.b)], &C = g[std::size_t(t.c)];
        if (std::isnan(A.d.water) || std::isnan(B.d.water) || std::isnan(C.d.water)) continue;
        const double lo = std::min({A.d.h, B.d.h, C.d.h});
        const double top = std::max({A.d.water, B.d.water, C.d.water});
        if (!(lo < top)) continue;
        const std::uint64_t h = hash2(std::int64_t(ti), gz0 * 7 + gx0, seed_ + 41);
        // For the water's variety (render/TerrainPipeline): the depth under the triangle and, on the main river, how
        // fast it falls there (its level eases between knots: steeper than the mean is rapids).
        const double wl = (A.d.water + B.d.water + C.d.water) / 3, gh = (A.d.h + B.d.h + C.d.h) / 3;
        const int depth = int(std::clamp((wl - gh) / kDepth, 0.0, 1.0) * 255.0);
        const double zc = (A.z + B.z + C.z) / 3;
        int rapids = 0;
        if (std::fabs(wl - riverLevel(zc)) < 0.3) {
            const double fall = (riverLevel(zc - 2.0) - riverLevel(zc + 2.0)) / (4.0 * kFall);  // 1: the mean
            rapids = int(std::clamp((fall - 1.3) / 0.3, 0.0, 1.0) * 15.0 + 0.5);
        }
        const std::uint32_t attr = withRapids(packAttr(Water, int(h & 255), depth), rapids);
        vtx(A, A.d.water, attr);
        vtx(B, B.d.water, attr);
        vtx(C, C.d.water, attr);
    }
    out.waterVertices = std::uint32_t(out.vertices.size()) - out.groundVertices;
    // Trees: one candidate per cell, on one of its triangles.
    const double density = s_.trees;
    for (int j = 0; j < kCells && density > 0; ++j)
        for (int i = 0; i < kCells; ++i) {
            const std::uint64_t h = hash2(gx0 + i, gz0 + j, seed_ + 51);
            const Tri& t = tris[std::size_t((j * kCells + i) * 2 + int(h & 1))];
            if (t.cls != Grass && t.cls != Forest) continue;
            const P &A = g[std::size_t(t.a)], &B = g[std::size_t(t.b)], &C = g[std::size_t(t.c)];
            if (!std::isnan(A.d.water) || !std::isnan(B.d.water) || !std::isnan(C.d.water)) continue;
            double r1 = 0.1 + 0.8 * unit(mix64(h + 1)), r2 = 0.1 + 0.8 * unit(mix64(h + 2));
            if (r1 + r2 > 1) {
                r1 = 1 - r1;
                r2 = 1 - r2;
            }
            const double r0 = 1 - r1 - r2;
            auto lerp3 = [&](double a, double b, double c) { return r0 * a + r1 * b + r2 * c; };
            const double alt = lerp3(A.d.alt, B.d.alt, C.d.alt), snow = lerp3(A.d.snow, B.d.snow, C.d.snow);
            const double forest = lerp3(A.d.forest, B.d.forest, C.d.forest);
            const double moist = lerp3(A.d.moisture, B.d.moisture, C.d.moisture);
            double p = smoothstep(-0.15, 0.35, forest + 0.4 * (moist - 0.5));
            p = 0.05 + 0.85 * p;
            p *= 1 - smoothstep(snow - 120.0, snow - 55.0, alt);
            p *= smoothstep(0.74, 0.86, t.ny);
            p = std::min(0.92, p * density);
            if (!(unit(mix64(h + 3)) < p)) continue;
            const bool leafy = unit(mix64(h + 4)) < smoothstep(170.0, 40.0, alt) * (0.25 + 0.6 * moist);
            const double x = lerp3(A.x, B.x, C.x), z = lerp3(A.z, B.z, C.z), y = lerp3(A.d.h, B.d.h, C.d.h) - 0.3;
            const std::uint64_t q = mix64(h + 5);
            const std::uint32_t attr = (leafy ? 1u : 0u) | (std::uint32_t(q & 255) << 1) |
                                       (std::uint32_t((q >> 8) & 255) << 9) | (std::uint32_t((q >> 16) & 255) << 17);
            Tree tr{float(x - ox), float(y), float(z - oz), attr};
            out.trees.push_back(tr);
            yMax = std::max(yMax, float(y + treeHeight(leafy) * treeScale(attr)));
        }
    out.yMin = yMin;
    out.yMax = yMax;
}

void chunksAround(double x, double z, double radius, std::vector<ChunkKey>& out) {
    out.clear();
    const ChunkKey c = chunkOf(x, z);
    const int r = int(std::ceil(radius / kChunk)) + 1;
    for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx) {
            const ChunkKey k{c.x + dx, c.z + dz};
            const double x0 = double(k.x) * kChunk, z0 = double(k.z) * kChunk;
            const double nx = std::clamp(x, x0, x0 + kChunk) - x, nz = std::clamp(z, z0, z0 + kChunk) - z;
            if (nx * nx + nz * nz <= radius * radius) out.push_back(k);
        }
    auto dist = [&](const ChunkKey& k) {
        const double cx = (double(k.x) + 0.5) * kChunk - x, cz = (double(k.z) + 0.5) * kChunk - z;
        return cx * cx + cz * cz;
    };
    std::sort(out.begin(), out.end(), [&](const ChunkKey& a, const ChunkKey& b) {
        const double da = dist(a), db = dist(b);
        return da != db ? da < db : (a.z != b.z ? a.z < b.z : a.x < b.x);
    });
}

// --------------------------------------------------------------------------------------------------------- the trees

double treeHeight(bool leafy) { return leafy ? 8.3 : 10.2; }

std::vector<TreeVertex> treeModel(bool leafy, int lod) {
    std::vector<TreeVertex> v;
    using V3 = std::array<double, 3>;
    auto tri = [&](V3 a, V3 b, V3 c, std::uint32_t part, const V3& inside) {
        // Outward: the normal points away from `inside`.
        const V3 u{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const V3 n{u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
        const V3 m{(a[0] + b[0] + c[0]) / 3 - inside[0], (a[1] + b[1] + c[1]) / 3 - inside[1],
                   (a[2] + b[2] + c[2]) / 3 - inside[2]};
        if (n[0] * m[0] + n[1] * m[1] + n[2] * m[2] < 0) std::swap(b, c);
        for (const V3& p : {a, b, c}) v.push_back({float(p[0]), float(p[1]), float(p[2]), part});
    };
    auto trunk = [&](double top, double r) {
        for (int k = 0; k < 4; ++k) {
            const double a0 = kPi / 4 + k * kPi / 2, a1 = a0 + kPi / 2;
            const V3 p0{r * std::cos(a0), 0, r * std::sin(a0)}, p1{r * std::cos(a1), 0, r * std::sin(a1)};
            const V3 q0{p0[0], top, p0[2]}, q1{p1[0], top, p1[2]};
            tri(p0, p1, q1, 0, {0, top / 2, 0});
            tri(p0, q1, q0, 0, {0, top / 2, 0});
        }
    };
    auto cone = [&](double y0, double y1, double r, int sides, bool cap, double turn) {
        const V3 apex{0, y1, 0};
        for (int k = 0; k < sides; ++k) {
            const double a0 = turn + kTau * k / sides, a1 = turn + kTau * (k + 1) / sides;
            const V3 p0{r * std::cos(a0), y0, r * std::sin(a0)}, p1{r * std::cos(a1), y0, r * std::sin(a1)};
            tri(p0, p1, apex, 1, {0, y0 + 0.3 * (y1 - y0), 0});
            if (cap) tri(p0, p1, {0, y0, 0}, 1, {0, y0 + 1.0, 0});
        }
    };
    auto blob = [&](double cy, double r, double sy, bool ico) {
        if (!ico) {  // octahedron
            const V3 c{0, cy, 0};
            const V3 px{r, cy, 0}, nx{-r, cy, 0}, pz{0, cy, r}, nz{0, cy, -r}, py{0, cy + r * sy, 0}, ny{0, cy - r * sy, 0};
            for (const V3& pole : {py, ny}) {
                tri(px, pz, pole, 1, c);
                tri(pz, nx, pole, 1, c);
                tri(nx, nz, pole, 1, c);
                tri(nz, px, pole, 1, c);
            }
            return;
        }
        const double t = (1.0 + std::sqrt(5.0)) / 2.0, s = r / std::sqrt(1 + t * t);
        const double P[12][3] = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                                 {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
        const int F[20][3] = {{0, 11, 5}, {0, 5, 1},  {0, 1, 7},   {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
                              {11, 10, 2}, {10, 7, 6}, {7, 1, 8},   {3, 9, 4},  {3, 4, 2},   {3, 2, 6}, {3, 6, 8},
                              {3, 8, 9},  {4, 9, 5},  {2, 4, 11},  {6, 2, 10}, {8, 6, 7},   {9, 8, 1}};
        auto at = [&](int i) { return V3{P[i][0] * s, cy + P[i][1] * s * sy, P[i][2] * s}; };
        for (const auto& f : F) tri(at(f[0]), at(f[1]), at(f[2]), 1, {0, cy, 0});
    };
    if (lod == 0) {
        if (leafy) {
            trunk(3.4, 0.32);
            blob(5.6, 3.1, 0.85, true);
        } else {
            trunk(2.4, 0.3);
            for (int k = 0; k < 3; ++k) cone(1.8 + 2.5 * k, 1.8 + 2.5 * k + 4.4 - 0.5 * k, 2.7 - 0.7 * k, 6, k == 0, 0.5 * k);
        }
        while (v.size() < std::size_t(kTreeTris) * 3) v.push_back({0, 0, 0, 1});
        v.resize(std::size_t(kTreeTris) * 3);
    } else {
        if (leafy) blob(5.6, 3.1, 0.85, false);
        else cone(1.2, 10.2, 2.6, 5, false, 0.0);
        while (v.size() < std::size_t(kTreeFarTris) * 3) v.push_back({0, 0, 0, 1});
        v.resize(std::size_t(kTreeFarTris) * 3);
    }
    return v;
}

// --------------------------------------------------------------------------------------------------------- the flight

FlightSettings flightDefaults(Path p) {
    FlightSettings f;
    f.path = p;
    if (p == Path::River) {
        f.cruise = 30;
        f.height = 15;
        f.clearance = 11;
        f.lateral = 18;
        f.lookAhead = 170;
        f.fov = 66;
        f.pitch = 0.09;
    }
    return f;
}

Flight::Flight(std::shared_ptr<const World> world, const FlightSettings& fs, double startTime)
    : world_(std::move(world)), fs_(fs), start_(startTime), lastT_(startTime) {
    if (fs_.path == Path::Drift) {
        drift_ = true;
        fsF_ = flightDefaults(Path::Flight);
        fsR_ = flightDefaults(Path::River);
        for (int w = 0; w < 3; ++w) {
            dgKey_[w].assign(1024, std::numeric_limits<std::int64_t>::min());
            dgVal_[w].assign(1024, 0.0);
            dnKey_[w].assign(256, std::numeric_limits<std::int64_t>::min());
            dnVal_[w].assign(256, 0.0);
        }
    }
    cacheKey_.assign(1024, std::numeric_limits<std::int64_t>::min());
    cacheVal_.assign(1024, 0.0);
    needKey_.assign(256, std::numeric_limits<std::int64_t>::min());
    needVal_.assign(256, 0.0);
    // Start a little way in, at a seeded place along the river.
    z_ = 0;
}

double Flight::groundMax(std::int64_t i) const {
    const std::size_t k = std::size_t(i & 1023);
    if (cacheKey_[k] == i) return cacheVal_[k];
    const double z = double(i) * kSample;
    const double cx = px(z);
    const double reach = fs_.lateral + 30.0;
    const int n = std::max(3, int(std::ceil(2 * reach / 16.0)) + 1);
    double m = -1e30;
    for (int dz = 0; dz < 2; ++dz)
        for (int a = 0; a < n; ++a) {
            const double x = cx - reach + 2 * reach * double(a) / double(n - 1);
            m = std::max(m, world_->surface(x, z + 4.0 * dz - 2.0));
        }
    cacheKey_[k] = i;
    cacheVal_[k] = m;
    return m;
}

double Flight::px(double z) const {
    if (!drift_) return world_->pathX(fs_.path, z);
    return world_->pathX(Path::Flight, z) + (world_->pathX(Path::River, z) - world_->pathX(Path::Flight, z)) * m_;
}
double Flight::pslope(double z) const {
    if (!drift_) return world_->pathSlope(fs_.path, z);
    return world_->pathSlope(Path::Flight, z) + (world_->pathSlope(Path::River, z) - world_->pathSlope(Path::Flight, z)) * m_;
}
double Flight::pcurve(double z) const {
    if (!drift_) return world_->pathCurve(fs_.path, z);
    return world_->pathCurve(Path::Flight, z) + (world_->pathCurve(Path::River, z) - world_->pathCurve(Path::Flight, z)) * m_;
}

double Flight::driftTarget(double barsIn) {
    if (!std::isfinite(barsIn)) return 0.0;
    const double c = barsIn - 64.0 * std::floor(barsIn / 64.0);
    auto ease = [](double p) {
        p = std::clamp(p, 0.0, 1.0);
        return p * p * p * (p * (6 * p - 15) + 10);
    };
    if (c < 16) return 0.0;
    if (c < 32) return ease((c - 16) / 16);
    if (c < 48) return 1.0;
    return 1.0 - ease((c - 48) / 16);
}

double Flight::driftGround(int which, std::int64_t i) const {
    const std::size_t k = std::size_t(i & 1023);
    if (dgKey_[which][k] == i) return dgVal_[which][k];
    const double z = double(i) * kSample;
    const double xf = world_->pathX(Path::Flight, z), xr = world_->pathX(Path::River, z);
    const double rf = fsF_.lateral + 30.0, rr = fsR_.lateral + 30.0;
    double a, b;
    if (which == 0) a = xf - rf, b = xf + rf;
    else if (which == 1) a = xr - rr, b = xr + rr;
    else a = std::min(xf - rf, xr - rr), b = std::max(xf + rf, xr + rr);
    const int n = std::max(3, int(std::ceil((b - a) / 16.0)) + 1);  // every 16 m at most, as groundMax
    double m = -1e30;
    for (int dz = 0; dz < 2; ++dz)
        for (int p = 0; p < n; ++p) m = std::max(m, world_->surface(a + (b - a) * double(p) / double(n - 1), z + 4.0 * dz - 2.0));
    dgKey_[which][k] = i;
    dgVal_[which][k] = m;
    return m;
}

double Flight::driftNode(int which, std::int64_t j) const {
    const std::size_t slot = std::size_t(j & 255);
    if (dnKey_[which][slot] == j) return dnVal_[which][slot];
    const double z = double(j) * kSample;
    constexpr double kBack = 120.0, kAhead = 220.0, kSmooth = 80.0;
    constexpr int kTaps = 11;
    double sum = 0;
    for (int k = 0; k < kTaps; ++k) {
        const double zc = z + kSmooth * (2.0 * double(k) / double(kTaps - 1) - 1.0);
        const std::int64_t i0 = std::int64_t(std::floor((zc - kBack) / kSample));
        const std::int64_t i1 = std::int64_t(std::ceil((zc + kAhead) / kSample));
        double m = -1e30;
        for (std::int64_t i = i0; i <= i1; ++i) m = std::max(m, driftGround(which, i));
        sum += m;
    }
    dnKey_[which][slot] = j;
    dnVal_[which][slot] = sum / kTaps;
    return dnVal_[which][slot];
}

double Flight::driftNeed(double z) const {
    // Each of the three as a B-spline over its nodes (as cameraY), then mixed: at the ends the flight's or the river's
    // (with its own clearance), easing into the one across both (with the mixed clearance) over the first and last
    // 15% of the mix. Within that, the mixed path is still within the end's reach (that reach is 30 m wider than the
    // framings), and the slight shortfall of the straight mix there is a small part of the clearance.
    auto spline = [&](int which) {
        const double s = z / kSample;
        const double fl = std::floor(std::clamp(s, -1e15, 1e15));
        const std::int64_t j = std::int64_t(fl);
        const double u = s - fl, u2 = u * u, u3 = u2 * u;
        return (driftNode(which, j - 1) * (1 - u) * (1 - u) * (1 - u) + driftNode(which, j) * (3 * u3 - 6 * u2 + 4) +
                driftNode(which, j + 1) * (-3 * u3 + 3 * u2 + 3 * u + 1) + driftNode(which, j + 2) * u3) / 6.0;
    };
    const double m = std::clamp(m_, 0.0, 1.0);
    auto sm = [](double e0, double e1, double x) {  // smootherstep: no jolt
        const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
        return t * t * t * (t * (6 * t - 15) + 10);
    };
    const double nf = spline(0) + fsF_.clearance, nr = spline(1) + fsR_.clearance;
    const double ends = nf + (nr - nf) * m;
    const double b = sm(0.0, 0.15, m) * sm(0.0, 0.15, 1.0 - m);
    if (b <= 0) return ends;
    const double across = spline(2) + fs_.clearance;
    // (a log-sum-exp soft maximum, never below either: smooth where they cross)
    const double hi = std::max(across, ends), lo = std::min(across, ends);
    const double soft = hi + 5.0 * std::log1p(std::exp((lo - hi) / 5.0));
    return ends + (soft - ends) * b;
}

double Flight::needAt(std::int64_t j) const {
    const std::size_t slot = std::size_t(j & 255);
    if (needKey_[slot] == j) return needVal_[slot];
    // The ground's maximum over a window around and ahead of the node, averaged over +-80 m: every window of the
    // average reaches from 40 m behind the node to 140 m ahead, so it clears the ground there by the clearance.
    const double z = double(j) * kSample;
    constexpr double kBack = 120.0, kAhead = 220.0, kSmooth = 80.0;
    constexpr int kTaps = 11;
    double sum = 0;
    for (int k = 0; k < kTaps; ++k) {
        const double zc = z + kSmooth * (2.0 * double(k) / double(kTaps - 1) - 1.0);
        const std::int64_t i0 = std::int64_t(std::floor((zc - kBack) / kSample));
        const std::int64_t i1 = std::int64_t(std::ceil((zc + kAhead) / kSample));
        double m = -1e30;
        for (std::int64_t i = i0; i <= i1; ++i) m = std::max(m, groundMax(i));
        sum += m;
    }
    needKey_[slot] = j;
    needVal_[slot] = sum / kTaps + fs_.clearance;
    return needVal_[slot];
}

double Flight::cameraY(double z, double base, double /*lateral*/) const {
    // The nodes' needs (every kSample) joined by a cubic B-spline: smooth (Peter 2026-12-10: the windows' maxima
    // taken at z itself stepped as samples came and went, a jitter), and a weighted average of nodes within 16 m of z,
    // each of which clears the ground at z (40 m behind to 140 m ahead of it), so the curve does too.
    auto spline = [](double z, double spacing, auto&& at) {
        const double s = z / spacing;
        const double fl = std::floor(std::clamp(s, -1e15, 1e15));
        const std::int64_t j = std::int64_t(fl);
        const double u = s - fl, u2 = u * u, u3 = u2 * u;
        return (at(j - 1) * (1 - u) * (1 - u) * (1 - u) + at(j) * (3 * u3 - 6 * u2 + 4) +
                at(j + 1) * (-3 * u3 + 3 * u2 + 3 * u + 1) + at(j + 2) * u3) / 6.0;
    };
    const double need = drift_ ? driftNeed(z) : spline(z, kSample, [this](std::int64_t j) { return needAt(j); });
    // The height it would like, over the river: a smoothed copy of the river's level (it changes its slope at each
    // knot, the rapids; followed as is, a small bump in the flight every 700 m).
    constexpr double kLevelNodes = 64.0;
    const double want =
        spline(z, kLevelNodes, [this](std::int64_t j) { return world_->riverLevel(double(j) * kLevelNodes); }) + base;
    // A soft maximum, never below `need`: log-sum-exp (k 5 m; at most k ln 2 above the larger where they cross), smooth
    // in its slope and its curvature, so passing from following the river to clearing the ground has no jolt.
    const double kk = 5.0;
    const double hi = std::max(want, need), lo = std::min(want, need);
    return hi + kk * std::log1p(std::exp((lo - hi) / kk));
}

const FlightFrame& Flight::step(double t, const FlightClock& clk, const FlightControls& c) {
    auto fin = [](double v, double fb) { return std::isfinite(v) ? v : fb; };
    if (!std::isfinite(t)) t = lastT_;
    const double dt = first_ ? 0.0 : std::clamp(t - lastT_, 0.0, 0.25);
    lastT_ = t;
    const double seconds = std::max(0.0, t - start_);
    const bool on = clk.on && std::isfinite(clk.beat) && std::fabs(clk.beat) < 1e9;
    // Without the clock (or a junk frame of it): carried on at 120 BPM, so nothing jumps.
    beat_ = on ? clk.beat : (first_ ? seconds * 2.0 : beat_ + 2.0 * dt);
    const double beat = beat_;
    const double bar = on && std::isfinite(clk.bar) && std::fabs(clk.bar) < 1e9 ? clk.bar : beat / 4.0;
    const double phrase = on && std::isfinite(clk.phrase) && std::fabs(clk.phrase) < 1e9 ? clk.phrase : beat / 32.0;
    // The music, smoothed.
    const double e = std::clamp(fin(clk.energy, 0.0), 0.0, 2.0);
    if (first_) energy_ = e;
    energy_ += (e - energy_) * (1.0 - std::exp(-dt / 1.8));
    const double drop = std::clamp(fin(clk.drop, 0.0), 0.0, 1.0);
    if (drop > 0.8 && !dropHigh_) rush_ = 1.0;
    dropHigh_ = drop > 0.5;
    rush_ *= std::exp(-dt / 2.6);
    rushS_ += (rush_ - rushS_) * (1.0 - std::exp(-dt / 0.35));
    const double build = std::clamp(fin(clk.build, 0.0), 0.0, 1.0);
    build_ += (build - build_) * (1.0 - std::exp(-dt / (build > build_ ? 0.8 : 1.4)));  // let go slower
    // Phrase framings: a new one on each phrase line, eased in over four bars (16 beats; Peter 2026-12-10: over two
    // bars the biggest changes, high and centered to low and aside, swung the camera sharply).
    static constexpr double kFramings[6][3] = {
        {-0.8, 0.0, 1.0}, {0.8, 0.0, 1.0}, {0.0, 0.55, 1.3}, {-0.45, -0.35, 0.8}, {0.45, -0.35, 0.8}, {0.0, 0.15, 1.1}};
    const std::int64_t pi = std::int64_t(std::floor(std::clamp(phrase, -1e12, 1e12)));
    if (pi != phrase_) {
        const bool firstPhrase = phrase_ == -1 && first_;
        int pick = int(mix64(std::uint64_t(pi) ^ (world_->settings().seed * 0x2545F4914F6CDD1Dull)) % 6);
        if (!firstPhrase && pick == f_.framing) pick = (pick + 1 + int(mix64(std::uint64_t(pi)) % 5)) % 6;
        phrase_ = pi;
        phraseStart_ = beat;
        latFrom_ = firstPhrase ? kFramings[pick][0] : lat_;
        liftFrom_ = firstPhrase ? kFramings[pick][1] : lift_;
        aheadFrom_ = firstPhrase ? kFramings[pick][2] : ahead_;
        latTo_ = kFramings[pick][0];
        liftTo_ = kFramings[pick][1];
        aheadTo_ = kFramings[pick][2];
        f_.framing = pick;
    }
    {
        const double p = std::clamp((beat - phraseStart_) / 16.0, 0.0, 1.0);
        const double s = p * p * p * (p * (6 * p - 15) + 10);  // smootherstep: no jolt as it starts or settles
        lat_ = latFrom_ + (latTo_ - latFrom_) * s;
        lift_ = liftFrom_ + (liftTo_ - liftFrom_) * s;
        ahead_ = aheadFrom_ + (aheadTo_ - aheadFrom_) * s;
    }
    // Path drift: the river's share by the schedule (bars since the start), smoothed over a second and a half so a jump
    // of the clock never jumps the camera; the settings mixed to match.
    if (drift_) {
        if (first_) startBar_ = bar;
        const double target = driftTarget(bar - startBar_);
        if (first_) m_ = target;
        m_ += (target - m_) * (1.0 - std::exp(-dt / 1.5));
        auto mix = [&](double a, double b) { return a + (b - a) * m_; };
        fs_.cruise = mix(fsF_.cruise, fsR_.cruise);
        fs_.height = mix(fsF_.height, fsR_.height);
        fs_.clearance = mix(fsF_.clearance, fsR_.clearance);
        fs_.lateral = mix(fsF_.lateral, fsR_.lateral);
        fs_.lookAhead = mix(fsF_.lookAhead, fsR_.lookAhead);
        fs_.fov = mix(fsF_.fov, fsR_.fov);
        fs_.pitch = mix(fsF_.pitch, fsR_.pitch);
    }
    // Speed.
    const double cruise = std::isfinite(c.speed) ? std::clamp(c.speed, 0.0, 400.0) : fs_.cruise;
    const double swell = std::clamp(fin(c.swell, 0.3), 0.0, 1.0);
    double v = cruise * (1.0 + swell * std::clamp(energy_ - 0.45, -0.45, 0.55));
    v *= (1.0 + 0.7 * rushS_) * (1.0 - 0.35 * build_);
    const double slope = pslope(z_);
    z_ += v * dt / std::sqrt(1.0 + slope * slope);
    // Where the camera is.
    double base = (std::isfinite(c.height) ? std::clamp(c.height, 2.0, 3000.0) : fs_.height) * (1.0 + lift_);
    base += build_ * (drift_ ? 70.0 + (25.0 - 70.0) * m_ : fs_.path == Path::River ? 25.0 : 70.0);
    base *= 1.0 - 0.25 * rushS_;
    const double lateral = lat_ * fs_.lateral;
    f_.eye = {px(z_) + lateral, cameraY(z_, base, lateral), z_};
    // Where it looks: along the path ahead, a little down, leaning on the bars.
    const double ahead = fs_.lookAhead * ahead_;
    const double za = z_ + ahead;
    const double bf = bar - std::floor(bar);
    const double lean = 0.035 * std::sin(kPi * bf) * ((std::int64_t(std::floor(bar)) & 1) ? 1.0 : -1.0);
    const double ay = cameraY(za, base, lateral) - ahead * std::tan(fs_.pitch);
    f_.aim = {px(za) + 0.6 * lateral + lean * ahead, ay, za};
    // Banking: into the turn, by the sideways acceleration (anticipated half a second).
    const double zk = z_ + 0.5 * v;
    const double sk = pslope(zk);
    const double curv = pcurve(zk) / std::pow(1.0 + sk * sk, 1.5);
    const double bankGain = std::clamp(fin(c.bank, 1.0), 0.0, 3.0);
    // (+x is the screen's left: a path curving towards +x turns left, banking left, a positive roll.)
    const double target = std::clamp(bankGain * 0.8 * std::atan(v * v * curv / 9.81), -0.35, 0.35);
    roll_ += (target - roll_) * (1.0 - std::exp(-dt / 0.7));
    if (first_) roll_ = target;
    f_.roll = roll_;
    const double fov = c.fov > 0 && std::isfinite(c.fov) ? c.fov : fs_.fov;
    f_.fov = std::clamp(fov + 8.0 * rushS_, 15.0, 120.0);
    f_.speed = v;
    f_.beat = beat;
    f_.seconds = seconds;
    const double frac = beat - std::floor(beat);
    f_.pulse = on ? std::exp(-4.5 * frac) : 0.0;
    f_.barPulse = on ? std::exp(-2.5 * bf) : 0.0;
    f_.drop = rushS_;
    f_.build = build_;
    first_ = false;
    return f_;
}

bool boxInView(const std::array<double, 3>& lo, const std::array<double, 3>& hi, const std::array<double, 3>& fwd,
               const std::array<double, 3>& up, double fovY, double aspect) {
    // Camera axes.
    const std::array<double, 3> right{fwd[1] * up[2] - fwd[2] * up[1], fwd[2] * up[0] - fwd[0] * up[2],
                                      fwd[0] * up[1] - fwd[1] * up[0]};
    const double rl = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
    if (!(rl > 1e-9)) return true;
    const std::array<double, 3> r{right[0] / rl, right[1] / rl, right[2] / rl};
    const std::array<double, 3> u{r[1] * fwd[2] - r[2] * fwd[1], r[2] * fwd[0] - r[0] * fwd[2], r[0] * fwd[1] - r[1] * fwd[0]};
    const double ty = std::tan(fovY * 0.5) * 1.05, tx = ty * aspect;
    int outL = 0, outR = 0, outT = 0, outB = 0, outN = 0;
    for (int k = 0; k < 8; ++k) {
        const std::array<double, 3> p{k & 1 ? hi[0] : lo[0], k & 2 ? hi[1] : lo[1], k & 4 ? hi[2] : lo[2]};
        const double cz = p[0] * fwd[0] + p[1] * fwd[1] + p[2] * fwd[2];
        const double cx = p[0] * r[0] + p[1] * r[1] + p[2] * r[2];
        const double cy = p[0] * u[0] + p[1] * u[1] + p[2] * u[2];
        outN += cz < 0.5;
        outL += cx < -tx * cz;
        outR += cx > tx * cz;
        outB += cy < -ty * cz;
        outT += cy > ty * cz;
    }
    return !(outN == 8 || outL == 8 || outR == 8 || outB == 8 || outT == 8);
}

}  // namespace reforce::engine::terrain
