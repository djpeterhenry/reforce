#pragma once
// Comparison runs against projectM (docs/milkdrop-design.md, "Comparing with projectM"): every random value MilkDrop
// draws once per preset or once per frame comes from this stateless function of (seed, stream, index) instead, and a
// patched projectM uses the same function, so the two programs render the same random choices. Normal rendering never
// uses it.
#include <cstdint>

namespace reforce::milk::compare {

enum Stream : std::uint32_t {
    PresetValues = 1,  // rand_preset (0..3), then per rot_* matrix i: translation xyz, centers xyz, speeds xyz (4+9i..)
    FrameValues = 2,   // per frame n: rand_frame (28n..28n+3), then rot_rand1..4: angles xyz, translation xyz
    HueOffsets = 3,    // the video echo tint's 4 phases
    TexturePick = 4,   // randNN: index NN into the sorted candidates
};
inline constexpr std::uint32_t kFrameDraws = 28;

inline std::uint64_t mix(std::uint64_t z) {
    z += 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
// 31 bits, like C rand().
inline std::uint32_t draw(std::uint32_t seed, std::uint32_t stream, std::uint64_t n) {
    return std::uint32_t(mix(((std::uint64_t(seed) << 32) | stream) ^ mix(n)) >> 33);
}
// MilkDrop's FRAND: rand() % 7381 / 7380.
inline float frand(std::uint32_t seed, std::uint32_t stream, std::uint64_t n) {
    return float(draw(seed, stream, n) % 7381u) / 7380.0f;
}
inline float hueOffset(std::uint32_t seed, int i) {
    static const std::uint32_t kMod[4] = {64841u, 53751u, 42661u, 31571u};
    return float(draw(seed, HueOffsets, std::uint64_t(i)) % kMod[i]) * 0.01f;
}

}  // namespace reforce::milk::compare
