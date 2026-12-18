#include "milk/MilkNoise.hpp"

#include <algorithm>
#include <climits>
#include <random>

namespace reforce::milk {
namespace {

// MilkDrop's fCubicInterpolate / dwCubicInterpolate (vis_milk2 plugin.cpp): per 8-bit channel of a packed word, in
// 0..1, clamped, truncated back to 8 bits.
float cubic(float y0, float y1, float y2, float y3, float t)
{
    const float t2 = t * t;
    const float a0 = y3 - y2 - y0 + y1;
    const float a1 = y0 - y1 - a0;
    const float a2 = y2 - y0;
    const float a3 = y1;
    return a0 * t * t2 + a1 * t2 + a2 * t + a3;
}

std::uint32_t dwCubic(std::uint32_t y0, std::uint32_t y1, std::uint32_t y2, std::uint32_t y3, float t)
{
    std::uint32_t ret = 0;
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        float f = cubic(float((y0 >> shift) & 0xFF) / 255.0f, float((y1 >> shift) & 0xFF) / 255.0f,
                        float((y2 >> shift) & 0xFF) / 255.0f, float((y3 >> shift) & 0xFF) / 255.0f, t);
        f = std::clamp(f, 0.0f, 1.0f);
        ret |= std::uint32_t(f * 255) << shift;
    }
    return ret;
}

} // namespace

NoiseSpec noiseSpec(const std::string& n)
{
    if (n == "noise_lq") return {256, 1, false};
    if (n == "noise_lq_lite") return {32, 1, false};
    if (n == "noise_mq") return {256, 4, false};
    if (n == "noise_hq") return {256, 8, false};
    if (n == "noisevol_lq") return {32, 1, true};
    if (n == "noisevol_hq") return {32, 4, true};
    return {};
}

std::uint32_t noiseSeed(const NoiseSpec& spec, std::uint32_t base)
{
    return base + std::uint32_t(spec.size) * 31u + std::uint32_t(spec.zoom) + (spec.volume ? 1000u : 0u);
}

std::vector<std::uint32_t> makeNoiseWords(const NoiseSpec& spec, std::uint32_t seed, bool projectMVolume)
{
    const int size = spec.size;
    if (size <= 0)
        return {};
    const int zoom = std::max(1, spec.zoom);
    const int slices = spec.volume ? size : 1;
    // MilkDrop draws with warand() reseeded from the clock; projectM with these (seeded from the clock). The same
    // engine and distribution as projectM, so a comparison run can seed both alike.
    std::default_random_engine engine(seed);
    std::uniform_int_distribution<int> dist(0, INT32_MAX);
    auto rnd = [&] { return dist(engine); };

    std::vector<std::uint32_t> t(std::size_t(size) * std::size_t(size) * std::size_t(slices));
    // The lattice values, bit for bit: four channels of (rand % RANGE) + RANGE / 2 shifted into one A8R8G8B8 word,
    // so values past 255 carry into the next channel up (and off the top). Presets were tuned on this distribution.
    const std::uint32_t range = zoom > 1 ? 216u : 256u;
    for (int z = 0; z < slices; ++z) {
        std::uint32_t* dst = t.data() + std::size_t(z) * std::size_t(size) * std::size_t(size);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                // One draw at a time, high channel first (MilkDrop's and projectM's order as compiled).
                const std::uint32_t a = std::uint32_t(rnd()) % range + range / 2;
                const std::uint32_t r = std::uint32_t(rnd()) % range + range / 2;
                const std::uint32_t g = std::uint32_t(rnd()) % range + range / 2;
                const std::uint32_t b = std::uint32_t(rnd()) % range + range / 2;
                dst[x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
            // "swap some pixels randomly, to improve 'randomness'"
            for (int x = 0; x < size; ++x) {
                const int x1 = rnd() % size;
                const int x2 = rnd() % size;
                std::swap(dst[x1], dst[x2]);
            }
            dst += size;
        }
    }
    if (zoom == 1)
        return t;

    const int line = size;
    // projectM's volume smoothing indexes a slice as `size` words instead of size * size (a projectM bug).
    const int slice = spec.volume && !projectMVolume ? size * size : size;
    const float fz = float(zoom);
    std::uint32_t* dst = t.data();
    auto at = [&](long i) -> std::uint32_t& { return dst[std::size_t(i)]; };
    if (!spec.volume) {
        // Across, on the main lines only; then down, on every line.
        for (int y = 0; y < size; y += zoom)
            for (int x = 0; x < size; ++x)
                if (x % zoom) {
                    const int bx = (x / zoom) * zoom + size;
                    const long by = long(y) * line;
                    at(by + x) = dwCubic(at(by + (bx - zoom) % size), at(by + bx % size), at(by + (bx + zoom) % size),
                                         at(by + (bx + zoom * 2) % size), float(x % zoom) / fz);
                }
        for (int x = 0; x < size; ++x)
            for (int y = 0; y < size; ++y)
                if (y % zoom) {
                    const int by = (y / zoom) * zoom + size;
                    at(long(y) * line + x) =
                        dwCubic(at(long((by - zoom) % size) * line + x), at(long(by % size) * line + x),
                                at(long((by + zoom) % size) * line + x), at(long((by + zoom * 2) % size) * line + x),
                                float(y % zoom) / fz);
                }
        return t;
    }
    // Volumes: across on the main lines of the main slices, down on the main slices, then through everywhere.
    for (int z = 0; z < size; z += zoom)
        for (int y = 0; y < size; y += zoom)
            for (int x = 0; x < size; ++x)
                if (x % zoom) {
                    const int bx = (x / zoom) * zoom + size;
                    const long by = long(z) * slice + long(y) * line;
                    at(by + x) = dwCubic(at(by + (bx - zoom) % size), at(by + bx % size), at(by + (bx + zoom) % size),
                                         at(by + (bx + zoom * 2) % size), float(x % zoom) / fz);
                }
    for (int z = 0; z < size; z += zoom)
        for (int x = 0; x < size; ++x)
            for (int y = 0; y < size; ++y)
                if (y % zoom) {
                    const int by = (y / zoom) * zoom + size;
                    const long bz = long(z) * slice;
                    at(long(y) * line + bz + x) =
                        dwCubic(at(long((by - zoom) % size) * line + bz + x), at(long(by % size) * line + bz + x),
                                at(long((by + zoom) % size) * line + bz + x),
                                at(long((by + zoom * 2) % size) * line + bz + x), float(y % zoom) / fz);
                }
    for (int x = 0; x < size; ++x)
        for (int y = 0; y < size; ++y)
            for (int z = 0; z < size; ++z)
                if (z % zoom) {
                    const long by = long(y) * line;
                    const int bz = (z / zoom) * zoom + size;
                    at(long(z) * slice + by + x) =
                        dwCubic(at(long((bz - zoom) % size) * slice + by + x), at(long(bz % size) * slice + by + x),
                                at(long((bz + zoom) % size) * slice + by + x),
                                at(long((bz + zoom * 2) % size) * slice + by + x), float(z % zoom) / fz);
                }
    return t;
}

std::vector<std::uint8_t> makeNoise(const NoiseSpec& spec, std::uint32_t seed, bool projectMVolume)
{
    const std::vector<std::uint32_t> w = makeNoiseWords(spec, seed, projectMVolume);
    std::vector<std::uint8_t> out(w.size() * 4);
    for (std::size_t i = 0; i < w.size(); ++i) {  // A8R8G8B8 -> RGBA
        out[i * 4 + 0] = std::uint8_t((w[i] >> 16) & 0xFF);
        out[i * 4 + 1] = std::uint8_t((w[i] >> 8) & 0xFF);
        out[i * 4 + 2] = std::uint8_t(w[i] & 0xFF);
        out[i * 4 + 3] = std::uint8_t(w[i] >> 24);
    }
    return out;
}

} // namespace reforce::milk
