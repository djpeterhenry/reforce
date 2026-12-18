// milk/MilkShader (HLSL -> MSL) and milk/MilkNoise.
#include <doctest/doctest.h>

#include <algorithm>
#include <string>

#include "milk/MilkNoise.hpp"
#include "milk/MilkShader.hpp"

namespace milk = reforce::milk;

namespace {
bool hasTexture(const milk::TranslatedShader& t, const std::string& base) {
    return std::any_of(t.textures.begin(), t.textures.end(), [&](const milk::ShaderTexture& x) { return x.baseName == base; });
}
bool hasUniform(const milk::TranslatedShader& t, const std::string& name) {
    return std::any_of(t.uniforms.begin(), t.uniforms.end(), [&](const milk::ShaderUniform& u) { return u.name == name; });
}
}  // namespace

TEST_CASE("milk shader: a warp shader translates to MSL with its textures and uniforms") {
    const auto t = milk::translateShader(
        "shader_body {\n  ret = tex2D(sampler_fc_main, uv).xyz * q1 + GetBlur2(uv_orig) * rad;\n"
        "  ret += (tex2D(sampler_noise_lq, uv * texsize_noise_lq.zw).xyz - 0.5) * 0.01;\n}\n",
        milk::ShaderKind::Warp);
    REQUIRE_MESSAGE(t.ok, t.error);
    CHECK(t.msl.find(t.entry) != std::string::npos);
    CHECK(t.blurLevel == 2);
    CHECK(hasTexture(t, "main"));
    CHECK(hasTexture(t, "blur1"));
    CHECK(hasTexture(t, "blur2"));
    CHECK(hasTexture(t, "noise_lq"));
    for (const auto& x : t.textures)
        if (x.name == "sampler_fc_main") CHECK(x.clamp);
    CHECK(hasUniform(t, "_qa"));
    CHECK(hasUniform(t, "texsize_noise_lq"));
    // every texture has its own index
    for (std::size_t i = 0; i < t.textures.size(); ++i) CHECK(t.textures[i].index == i);
}

TEST_CASE("milk shader: preset quirks that D3DX accepted") {
    // assigning to uv, text after the body, a variable named `sample`, all(), saturate(bool), C++ word `or`
    const auto t = milk::translateShader(
        "shader_body {\n  uv = uv * 0.5;\n  float3 sample = tex2D(sampler_main, uv).xyz;\n  float3 or = sample;\n"
        "  float s = saturate(or.x > 0.5);\n  if (all(uv)) ret = s * or;\n}\nwritten by someone\n",
        milk::ShaderKind::Comp);
    CHECK_MESSAGE(t.ok, t.error);
}

TEST_CASE("milk shader: no shader_body is an error, not a crash") {
    const auto t = milk::translateShader("float4 x;", milk::ShaderKind::Comp);
    CHECK_FALSE(t.ok);
    CHECK(t.error.find("shader_body") != std::string::npos);
}

TEST_CASE("milk noise: sizes and MilkDrop's value spread") {
    const auto spec = milk::noiseSpec("noise_hq");
    CHECK(spec.size == 256);
    CHECK(spec.zoom == 8);
    CHECK(milk::noiseSpec("noisevol_lq").volume);
    CHECK(milk::noiseSpec("clouds").size == 0);
    const auto a = milk::makeNoise(spec, 1u), b = milk::makeNoise(spec, 1u), c = milk::makeNoise(spec, 2u);
    CHECK(a.size() == 256u * 256u * 4u);
    CHECK(a == b);
    CHECK(a != c);
    double sum = 0;
    for (std::size_t i = 0; i < a.size(); i += 4) sum += a[i];
    const double mean = sum / double(a.size() / 4);
    CHECK(mean > 120);  // MilkDrop's carry pushes it a little above 127.5
    CHECK(mean < 150);
}
