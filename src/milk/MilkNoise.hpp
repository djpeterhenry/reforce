#pragma once
// MilkDrop's noise textures, which shaders read as sampler_noise_lq, _lq_lite, _mq, _hq, noisevol_lq and _hq:
// random RGBA bytes, the smoother ones being a coarse random lattice (every `zoom` texels) filled in with cubic
// interpolation. A port of MilkDrop's AddNoiseTex / AddNoiseVol (sizes, lattices, value distribution with its channel
// carry, the per-row pixel swaps, the 8-bit cubic smoothing), drawing from the random engine projectM uses: seeded
// alike (noiseSeed), reforce and a patched projectM make the same bits. MilkDrop reseeds from the clock.

#include <cstdint>
#include <string>
#include <vector>

namespace reforce::milk {

struct NoiseSpec {
    int size = 0;     // texels a side
    int zoom = 1;     // lattice spacing
    bool volume = false;
};

// The spec for a noise texture's base name ("noise_mq", "noisevol_hq"); size 0 when it is not one.
NoiseSpec noiseSpec(const std::string& baseName);

// The seed of one noise texture from a base seed (comparison runs seed projectM's the same way).
std::uint32_t noiseSeed(const NoiseSpec& spec, std::uint32_t base);

// size*size (or size^3) packed A8R8G8B8 words, rows from the top (then slices). `projectMVolume`: projectM's volume
// smoothing (it indexes slices wrongly, so noisevol_hq is smoothed differently); MilkDrop's otherwise.
std::vector<std::uint32_t> makeNoiseWords(const NoiseSpec& spec, std::uint32_t seed, bool projectMVolume = false);
// The same as RGBA8 bytes.
std::vector<std::uint8_t> makeNoise(const NoiseSpec& spec, std::uint32_t seed, bool projectMVolume = false);

} // namespace reforce::milk
