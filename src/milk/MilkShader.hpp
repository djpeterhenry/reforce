#pragma once
// MilkDrop warp and composite shaders: the preset's HLSL (Direct3D 9 style) -> Metal Shading Language.
//
// Route (docs/milkdrop-design.md): the MilkDrop prelude (uniforms _c0.._c13, q1..q32, rot_* matrices, GetBlur*)
// is put in front of the preset's code, then hlslparser (MIT, third_party/hlslparser, as projectM uses it) turns it
// into GLSL 330, glslang compiles that to SPIR-V and SPIRV-Cross writes MSL. Pure C++, no Metal: the caller compiles
// the MSL into a library. Slow enough (a few ms) that it belongs on a worker thread at preset load.

#include <cstdint>
#include <string>
#include <vector>

namespace reforce::milk {

enum class ShaderKind { Warp, Comp };

// One texture the shader samples, in the order of its [[texture(n)]] index.
struct ShaderTexture {
    enum class Source {
        Main,   // the feedback image (sampler_main, sampler_fc_main, ...)
        Blur1,
        Blur2,
        Blur3,
        Noise,  // noise_lq, noise_lq_lite, noise_mq, noise_hq, noisevol_lq, noisevol_hq
        Random, // randNN[_prefix]: a random image file (placeholder when there are none)
        File    // any other name: an image file next to the preset or in the textures folder
    };
    std::string name;     // as in the code after "sampler_", e.g. "fc_main", "noise_lq", "rand00_smalltiled"
    std::string baseName; // without the 2-letter sampler prefix, lowercase: "main", "noise_lq", "rand00_smalltiled"
    Source source = Source::File;
    bool clamp = false;   // wrap (repeat) unless fc_/pc_
    bool point = false;   // bilinear unless pw_/pc_
    bool volume = false;  // a 3D texture (noisevol_*)
    // The caller binds a sampler at [[sampler(index)]] (the warp shader's main image, whose wrap mode is a choice:
    // MilkDrop goes by the name, projectM by the per-frame `wrap`); otherwise the mode is fixed in the shader.
    bool runtimeSampler = false;
    uint32_t index = 0;   // [[texture(index)]]
};

// One uniform in the shader's buffer (buffer(0)); the caller fills the bytes by name.
struct ShaderUniform {
    std::string name;     // rand_frame, _c0.._c13, _qa.._qh, rot_s1.., texsize_<name>
    uint32_t offset = 0;
    uint32_t size = 0;    // 16 for float4, 48 for float4x3 (three float4 columns)
};

struct TranslatedShader {
    bool ok = false;
    std::string error;          // which stage failed and why
    std::string msl;
    std::string entry;          // fragment function name in msl
    std::vector<ShaderTexture> textures;
    std::vector<ShaderUniform> uniforms;
    uint32_t uniformBytes = 0;  // size of buffer(0); 0 when the shader reads no uniforms
    int blurLevel = 0;          // 0..3: the blur textures the shader reads
    std::string glsl;           // the intermediate GLSL, for diagnostics
};

// Fragment inputs, in the vertex output the caller writes (MSL attribute user(locnN)):
//   locn0 float4 color   (warp: decay,decay,decay,1; comp: the hue_shader corner colors)
//   locn1 float4 uv      (warp: .xy warped uv, .zw uv_orig; comp: .xy uv)
//   locn2 float2 rad_ang (rad, ang)
// Output: color(0), float4 (ret, 1).
TranslatedShader translateShader(const std::string& hlsl, ShaderKind kind);

// The preset code with the prelude and the entry point, as handed to hlslparser (exposed for tests).
std::string preprocessShader(const std::string& hlsl, ShaderKind kind, std::string* error = nullptr);

} // namespace reforce::milk
