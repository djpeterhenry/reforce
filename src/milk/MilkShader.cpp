#include "milk/MilkShader.hpp"

#include <GLSLGenerator.h>
#include <HLSLParser.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <SPIRV/GlslangToSpv.h>
#include <spirv_msl.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <stdexcept>

namespace reforce::milk {
namespace {

// The MilkDrop 2 shader prelude (its include.fx), in the names presets use. HLSL; hlslparser reads it with the
// preset's code. _c0.._c13 and _qa.._qh are filled per frame by the caller (MilkPipeline).
const char* kPrelude = R"(
#define M_PI   3.14159265359
#define M_PI_2 6.28318530718
#define M_INV_PI_2 0.159154943091895
uniform float4 rand_frame;
uniform float4 rand_preset;
uniform float4 _c0;
uniform float4 _c1, _c2, _c3, _c4;
uniform float4 _c5;
uniform float4 _c6;
uniform float4 _c7;
uniform float4 _c8;
uniform float4 _c9;
uniform float4 _c10;
uniform float4 _c11;
uniform float4 _c12;
uniform float4 _c13;
uniform float4 _qa;
uniform float4 _qb;
uniform float4 _qc;
uniform float4 _qd;
uniform float4 _qe;
uniform float4 _qf;
uniform float4 _qg;
uniform float4 _qh;
uniform float4x3 rot_s1;
uniform float4x3 rot_s2;
uniform float4x3 rot_s3;
uniform float4x3 rot_s4;
uniform float4x3 rot_d1;
uniform float4x3 rot_d2;
uniform float4x3 rot_d3;
uniform float4x3 rot_d4;
uniform float4x3 rot_f1;
uniform float4x3 rot_f2;
uniform float4x3 rot_f3;
uniform float4x3 rot_f4;
uniform float4x3 rot_vf1;
uniform float4x3 rot_vf2;
uniform float4x3 rot_vf3;
uniform float4x3 rot_vf4;
uniform float4x3 rot_uf1;
uniform float4x3 rot_uf2;
uniform float4x3 rot_uf3;
uniform float4x3 rot_uf4;
uniform float4x3 rot_rand1;
uniform float4x3 rot_rand2;
uniform float4x3 rot_rand3;
uniform float4x3 rot_rand4;
#define time     _c2.x
#define fps      _c2.y
#define frame    _c2.z
#define progress _c2.w
#define bass     _c3.x
#define mid      _c3.y
#define treb     _c3.z
#define vol      _c3.w
#define bass_att _c4.x
#define mid_att  _c4.y
#define treb_att _c4.z
#define vol_att  _c4.w
#define q1 _qa.x
#define q2 _qa.y
#define q3 _qa.z
#define q4 _qa.w
#define q5 _qb.x
#define q6 _qb.y
#define q7 _qb.z
#define q8 _qb.w
#define q9 _qc.x
#define q10 _qc.y
#define q11 _qc.z
#define q12 _qc.w
#define q13 _qd.x
#define q14 _qd.y
#define q15 _qd.z
#define q16 _qd.w
#define q17 _qe.x
#define q18 _qe.y
#define q19 _qe.z
#define q20 _qe.w
#define q21 _qf.x
#define q22 _qf.y
#define q23 _qf.z
#define q24 _qf.w
#define q25 _qg.x
#define q26 _qg.y
#define q27 _qg.z
#define q28 _qg.w
#define q29 _qh.x
#define q30 _qh.y
#define q31 _qh.z
#define q32 _qh.w
#define aspect   _c0
#define texsize  _c7
#define roam_cos _c8
#define roam_sin _c9
#define slow_roam_cos _c10
#define slow_roam_sin _c11
#define mip_x   _c12.x
#define mip_y   _c12.y
#define mip_xy  _c12.xy
#define mip_avg _c12.z
#define blur1_min _c6.z
#define blur1_max _c6.w
#define blur2_min _c13.x
#define blur2_max _c13.y
#define blur3_min _c13.z
#define blur3_max _c13.w
#define sampler_FC_main sampler_fc_main
#define sampler_PC_main sampler_pc_main
#define sampler_FW_main sampler_fw_main
#define sampler_PW_main sampler_pw_main
#define GetMain(uv) (tex2D(sampler_main,uv).xyz)
#define GetPixel(uv) (tex2D(sampler_main,uv).xyz)
#define GetBlur1(uv) (tex2D(sampler_blur1,uv).xyz*_c5.x + _c5.y)
#define GetBlur2(uv) (tex2D(sampler_blur2,uv).xyz*_c5.z + _c5.w)
#define GetBlur3(uv) (tex2D(sampler_blur3,uv).xyz*_c6.x + _c6.y)
#define lum(x) (dot(x,float3(0.32,0.49,0.29)))
#define tex2d tex2D
#define tex3d tex3D
bool _milk_all(float v) { return v != 0; }
bool _milk_all(float2 v) { return v.x != 0 && v.y != 0; }
bool _milk_all(float3 v) { return v.x != 0 && v.y != 0 && v.z != 0; }
bool _milk_all(float4 v) { return v.x != 0 && v.y != 0 && v.z != 0 && v.w != 0; }
)";

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Comments become spaces, so offsets stay the same and line numbers in errors still match.
std::string stripComments(const std::string& src)
{
    std::string r = src;
    std::size_t i = 0;
    while (i < r.size()) {
        if (i + 1 < r.size() && r[i] == '/' && r[i + 1] == '/') {
            while (i < r.size() && r[i] != '\n' && r[i] != '\r')
                r[i++] = ' ';
        } else if (i + 1 < r.size() && r[i] == '/' && r[i + 1] == '*') {
            r[i] = r[i + 1] = ' ';
            i += 2;
            while (i < r.size()) {
                if (i + 1 < r.size() && r[i] == '*' && r[i + 1] == '/') {
                    r[i] = r[i + 1] = ' ';
                    i += 2;
                    break;
                }
                if (r[i] != '\n' && r[i] != '\r')
                    r[i] = ' ';
                ++i;
            }
        } else {
            ++i;
        }
    }
    return r;
}

void eraseRegexMatches(std::string& text, const std::string& prefix, const std::regex& pattern)
{
    std::smatch match;
    std::size_t pos = 0;
    while ((pos = text.find(prefix, pos)) != std::string::npos) {
        if (std::regex_search(text.cbegin() + static_cast<std::ptrdiff_t>(pos), text.cend(), match, pattern,
                              std::regex_constants::match_continuous)) {
            text.erase(pos, static_cast<std::size_t>(match.length()));
            pos = 0;
        } else {
            ++pos;
        }
    }
}

bool isRandName(const std::string& lowerName)
{
    return lowerName.size() >= 6 && lowerName.compare(0, 4, "rand") == 0 && std::isdigit(static_cast<unsigned char>(lowerName[4])) &&
           std::isdigit(static_cast<unsigned char>(lowerName[5]));
}

// "fc_main" -> base "main", clamp, bilinear. MilkDrop drops any 2-letter "XY_" prefix, known or not.
void samplerSettings(const std::string& name, std::string& base, bool& clamp, bool& point)
{
    clamp = false;
    point = false;
    if (name.size() <= 3 || name[2] != '_') {
        base = lower(name);
        return;
    }
    const std::string p = lower(name.substr(0, 2));
    base = lower(name.substr(3));
    if (p == "fc" || p == "cf")
        clamp = true;
    else if (p == "pc" || p == "cp")
        clamp = point = true;
    else if (p == "pw" || p == "wp")
        point = true;
}

struct References {
    std::set<std::string> samplers;   // after "sampler_"
    std::set<std::string> unprefixed; // declared as "sampler2D name;" without the sampler_ prefix
    std::set<std::string> texsizes;   // after "texsize_"
    int blurLevel = 0;
};

References findReferences(const std::string& code)
{
    References refs;
    refs.samplers.insert("main");
    std::string search = code;
    {
        M4::Allocator allocator;
        M4::HLSLTree tree(&allocator);
        M4::HLSLParser parser(&allocator, &tree);
        std::string expanded;
        if (parser.ApplyPreprocessor("", code.c_str(), code.size(), expanded))
            search.append("\n").append(expanded);
        M4::Log_TakeErrors();
    }
    const std::string s = stripComments(search);
    auto collect = [&s](const char* prefix, std::set<std::string>& out, const char* ends) {
        const std::size_t n = std::char_traits<char>::length(prefix);
        for (std::size_t f = s.find(prefix); f != std::string::npos; f = s.find(prefix, f)) {
            f += n;
            const std::size_t e = s.find_first_of(ends, f);
            if (e == std::string::npos)
                break;
            std::string name = s.substr(f, e - f);
            if (!name.empty() && name != "state")
                out.insert(name);
        }
    };
    collect("sampler_", refs.samplers, " ;,\n\r)\t");
    collect("texsize_", refs.texsizes, " ;,.\n\r)\t");

    static const std::regex unprefixedDecl(R"(\bsampler(?:2D|3D)?\s+([A-Za-z_][A-Za-z0-9_]*)\s*;)");
    for (auto m = std::sregex_iterator(s.begin(), s.end(), unprefixedDecl); m != std::sregex_iterator(); ++m) {
        std::string name = (*m)[1].str();
        if (name.compare(0, 8, "sampler_") == 0)
            continue;
        std::string base;
        bool c = false, p = false;
        samplerSettings(name, base, c, p);
        if (base != "main" && base != "blur1" && base != "blur2" && base != "blur3")
            refs.unprefixed.insert(name);
    }

    if (s.find("GetBlur3") != std::string::npos)
        refs.blurLevel = 3;
    else if (s.find("GetBlur2") != std::string::npos)
        refs.blurLevel = 2;
    else if (s.find("GetBlur1") != std::string::npos)
        refs.blurLevel = 1;
    for (const auto& name : refs.samplers) {
        std::string base;
        bool c = false, p = false;
        samplerSettings(name, base, c, p);
        if (base == "blur1")
            refs.blurLevel = std::max(refs.blurLevel, 1);
        else if (base == "blur2")
            refs.blurLevel = std::max(refs.blurLevel, 2);
        else if (base == "blur3")
            refs.blurLevel = std::max(refs.blurLevel, 3);
    }
    return refs;
}

ShaderTexture::Source sourceFor(const std::string& base)
{
    if (base == "main")
        return ShaderTexture::Source::Main;
    if (base == "blur1")
        return ShaderTexture::Source::Blur1;
    if (base == "blur2")
        return ShaderTexture::Source::Blur2;
    if (base == "blur3")
        return ShaderTexture::Source::Blur3;
    if (base == "noise_lq" || base == "noise_lq_lite" || base == "noise_mq" || base == "noise_hq" || base == "noisevol_lq" ||
        base == "noisevol_hq")
        return ShaderTexture::Source::Noise;
    if (isRandName(base))
        return ShaderTexture::Source::Random;
    return ShaderTexture::Source::File;
}

void initGlslangOnce()
{
    static std::once_flag once;
    std::call_once(once, [] { glslang::InitializeProcess(); });
}

// Fragment inputs at fixed locations, so the caller's vertex function can match them (see the header).
void pinLocations(std::string& glsl)
{
    static const std::regex in(R"((^|\n)in (vec[234]) frag_(COLOR|TEXCOORD0|TEXCOORD1);)");
    std::string out;
    std::size_t last = 0;
    for (auto m = std::sregex_iterator(glsl.begin(), glsl.end(), in); m != std::sregex_iterator(); ++m) {
        const std::string sem = (*m)[3].str();
        const int loc = sem == "COLOR" ? 0 : sem == "TEXCOORD0" ? 1 : 2;
        out.append(glsl, last, static_cast<std::size_t>(m->position()) - last);
        out += (*m)[1].str() + "layout(location = " + std::to_string(loc) + ") in " + (*m)[2].str() + " frag_" + sem + ";";
        last = static_cast<std::size_t>(m->position() + m->length());
    }
    out.append(glsl, last, std::string::npos);
    glsl = std::move(out);
    const std::string frag = "out vec4 rast_FragData[";
    const std::size_t at = glsl.find(frag);
    if (at != std::string::npos)
        glsl.insert(at, "layout(location = 0) ");
}

bool glslToSpirv(const std::string& glsl, std::vector<uint32_t>& spirv, std::string& error)
{
    initGlslangOnce();
    glslang::TShader shader(EShLangFragment);
    const char* text = glsl.c_str();
    shader.setStrings(&text, 1);
    shader.setEnvInput(glslang::EShSourceGlsl, EShLangFragment, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
    shader.setEnvInputVulkanRulesRelaxed();
    shader.setAutoMapLocations(true);
    shader.setAutoMapBindings(true);
    if (!shader.parse(GetDefaultResources(), 330, false, EShMsgDefault)) {
        error = std::string("glslang: ") + shader.getInfoLog();
        return false;
    }
    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(EShMsgDefault) || !program.mapIO()) {
        error = std::string("glslang link: ") + program.getInfoLog();
        return false;
    }
    glslang::SpvOptions opts;
    opts.disableOptimizer = true;
    glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment), spirv, &opts);
    return !spirv.empty();
}

} // namespace

std::string preprocessShader(const std::string& hlsl, ShaderKind kind, std::string* error)
{
    auto fail = [error](const char* why) {
        if (error)
            *error = why;
        return std::string();
    };
    std::string program = stripComments(hlsl);
    if (program.find_first_not_of(" \t\r\n") == std::string::npos)
        return fail("empty shader");

    // sampler_state blocks ("sampler2D s = sampler_state { ... };"): drop the initializer.
    for (std::size_t f = program.find("sampler_state"); f != std::string::npos; f = program.find("sampler_state")) {
        const std::size_t eq = program.rfind('=', f);
        std::size_t end = program.find('}', f);
        if (end != std::string::npos)
            end = program.find(';', end);
        if (eq == std::string::npos || end == std::string::npos)
            break;
        program.erase(eq, end - eq);
    }

    std::size_t body = program.find("shader_body");
    if (body == std::string::npos)
        return fail("no shader_body");
    program.replace(body, 11,
                    kind == ShaderKind::Warp
                        ? "\nvoid PS(float4 _vDiffuse : COLOR, float4 _uv : TEXCOORD0, float2 _rad_ang : TEXCOORD1,\n"
                          "        out float4 _return_value : COLOR0)\n"
                        : "\nvoid PS(float4 _vDiffuse : COLOR, float4 _uv : TEXCOORD0, float2 _rad_ang : TEXCOORD1,\n"
                          "        out float4 _return_value : COLOR0)\n");
    const std::size_t open = program.find('{', body);
    if (open == std::string::npos)
        return fail("no opening brace");
    // The body ends at its matching brace; some presets carry text after it ("written by ...") that the D3DX
    // compiler never saw.
    int depth = 0;
    std::size_t close = std::string::npos;
    for (std::size_t i = open; i < program.size(); ++i) {
        if (program[i] == '{')
            ++depth;
        else if (program[i] == '}' && --depth == 0) {
            close = i;
            break;
        }
    }
    if (close == std::string::npos)
        close = program.rfind('}');
    if (close == std::string::npos || close < open)
        return fail("no closing brace");
    program.resize(close);
    program += "_return_value = float4(ret.xyz, 1.0);\n}\n";
    // uv, uv_orig, rad, ang and hue_shader as locals rather than MilkDrop's #defines: hlslparser's preprocessor puts
    // macro expansions in parentheses, and "(_uv.xy) = ..." does not parse, while presets do assign to uv.
    program.replace(open, 1,
                    kind == ShaderKind::Warp
                        ? "{\nfloat3 ret = 0;\nfloat2 uv = _uv.xy;\nfloat2 uv_orig = _uv.zw;\nfloat rad = _rad_ang.x;\n"
                          "float ang = _rad_ang.y;\n"
                        : "{\nfloat3 ret = 0;\nfloat2 uv = _uv.xy;\nfloat2 uv_orig = _uv.xy;\nfloat rad = _rad_ang.x;\n"
                          "float ang = _rad_ang.y;\nfloat3 hue_shader = _vDiffuse.xyz;\n");

    // Words hlslparser or GLSL reserve that presets use as names, and HLSL's all(), which hlslparser lacks.
    static const std::regex sampleWord(R"(\bsample\b)");
    static const std::regex allCall(R"(\ball\s*\()");
    program = std::regex_replace(program, sampleWord, "_milk_sample");
    // C++'s alternative operator spellings are reserved in MSL, and SPIRV-Cross keeps the names.
    static const std::regex cppAltWord(R"(\b(and|or|not|xor|bitand|bitor|compl|and_eq|or_eq|xor_eq|not_eq)\b)");
    program = std::regex_replace(program, cppAltWord, "_milk_$1");
    program = std::regex_replace(program, allCall, "_milk_all(");

    std::string full = kPrelude;
    full += program;
    return full;
}

TranslatedShader translateShader(const std::string& hlsl, ShaderKind kind)
{
    TranslatedShader out;
    const References refs = findReferences(hlsl);
    std::string err;
    std::string program = preprocessShader(hlsl, kind, &err);
    if (program.empty()) {
        out.error = "preprocess: " + err;
        return out;
    }
    out.blurLevel = refs.blurLevel;

    // The textures, in [[texture(n)]] order, and their declarations.
    std::set<std::string> names = refs.samplers;
    for (const auto& n : refs.samplers) {
        const std::string l = lower(n);
        if (isRandName(l) && l.size() > 7 && l[6] == '_')
            names.insert(n.substr(0, 6)); // sampler_rand00 as well as sampler_rand00_smalltiled
    }
    for (int b = 1; b <= refs.blurLevel; ++b)
        names.insert("blur" + std::to_string(b));
    std::string decls;
    auto add = [&](const std::string& name, bool prefixed) {
        ShaderTexture t;
        t.name = prefixed ? "sampler_" + name : name;
        samplerSettings(name, t.baseName, t.clamp, t.point);
        t.source = sourceFor(t.baseName);
        if (t.source == ShaderTexture::Source::Blur1 || t.source == ShaderTexture::Source::Blur2 ||
            t.source == ShaderTexture::Source::Blur3)
            t.clamp = true;
        t.volume = t.baseName.compare(0, 8, "noisevol") == 0;
        t.runtimeSampler = kind == ShaderKind::Warp && t.source == ShaderTexture::Source::Main;
        t.index = static_cast<uint32_t>(out.textures.size());
        decls += std::string("uniform ") + (t.volume ? "sampler3D " : "sampler2D ") + t.name + ";\n";
        out.textures.push_back(std::move(t));
    };
    for (const auto& n : names)
        add(n, true);
    for (const auto& n : refs.unprefixed)
        if (!names.count(n))
            add(n, false);
    std::set<std::string> texsizes;
    for (const auto& n : refs.texsizes)
        texsizes.insert(n);
    for (const auto& n : texsizes)
        decls += "uniform float4 texsize_" + n + ";\n";

    // hlslparser: preprocess, swap the preset's own sampler/texsize declarations for ours, parse, write GLSL.
    {
        M4::Allocator allocator;
        M4::HLSLTree tree(&allocator);
        M4::HLSLParser parser(&allocator, &tree);
        std::string src;
        if (!parser.ApplyPreprocessor("", program.c_str(), program.size(), src)) {
            out.error = "hlsl preprocess: " + M4::Log_TakeErrors();
            return out;
        }
        static const std::regex samplerDecl("sampler(2D|3D|)(\\s+|\\().*");
        static const std::regex texSizeDecl("float4\\s+texsize_.*");
        eraseRegexMatches(src, "sampler", samplerDecl);
        eraseRegexMatches(src, "float4", texSizeDecl);
        src.insert(0, decls);
        if (!parser.Parse("", src.c_str(), src.size())) {
            out.error = "hlsl parse: " + M4::Log_TakeErrors();
            // Quote the line: the numbers count the prelude, not the preset's lines.
            const std::size_t open = out.error.find('('), close = out.error.find(')');
            if (open != std::string::npos && close != std::string::npos && close > open) {
                const int line = std::atoi(out.error.c_str() + open + 1);
                std::size_t at = 0;
                for (int n = 1; n < line && at != std::string::npos; ++n)
                    at = src.find('\n', at) == std::string::npos ? std::string::npos : src.find('\n', at) + 1;
                if (at != std::string::npos)
                    out.error += "  in: " + src.substr(at, std::min<std::size_t>(src.find('\n', at) - at, 200));
            }
            out.glsl = src;
            return out;
        }
        M4::GLSLGenerator gen;
        if (!gen.Generate(&tree, M4::GLSLGenerator::Target_FragmentShader, M4::GLSLGenerator::Version_330, "PS",
                          M4::GLSLGenerator::Options(M4::GLSLGenerator::Flag_AlternateNanPropagation))) {
            out.error = "glsl generate: " + M4::Log_TakeErrors();
            return out;
        }
        out.glsl = gen.GetResult();
        M4::Log_TakeErrors();
    }
    pinLocations(out.glsl);

    std::vector<uint32_t> spirv;
    if (!glslToSpirv(out.glsl, spirv, err)) {
        // projectM's fallback: some drivers reject the branchy NaN-safe multiply; the select form is equivalent.
        static const std::string branch = "if (x == 0.0 || y == 0.0) { return 0.0; } else { return (x * y); }";
        static const std::string select = "return (x == 0.0 || y == 0.0) ? 0.0 : (x * y);";
        std::string alt = out.glsl;
        bool replaced = false;
        for (auto p = alt.find(branch); p != std::string::npos; p = alt.find(branch, p + select.size())) {
            alt.replace(p, branch.size(), select);
            replaced = true;
        }
        std::string err2;
        if (!replaced || !glslToSpirv(alt, spirv, err2)) {
            out.error = err;
            return out;
        }
        out.glsl = std::move(alt);
    }

    try {
        spirv_cross::CompilerMSL msl(std::move(spirv));
        spirv_cross::CompilerMSL::Options mo;
        mo.platform = spirv_cross::CompilerMSL::Options::macOS;
        mo.set_msl_version(2, 3);
        mo.pad_fragment_output_components = true;
        msl.set_msl_options(mo);
        out.entry = kind == ShaderKind::Warp ? "milk_warp_ps" : "milk_comp_ps";
        msl.rename_entry_point("main", out.entry, spv::ExecutionModelFragment);

        const spirv_cross::ShaderResources res = msl.get_shader_resources();
        std::map<std::string, const ShaderTexture*> byName;
        for (const auto& t : out.textures)
            byName[t.name] = &t;
        for (const auto& r : res.sampled_images) {
            const std::string name = msl.get_name(r.id);
            const auto it = byName.find(name);
            if (it == byName.end())
                throw std::runtime_error("sampler " + name + " has no texture slot");
            const ShaderTexture& t = *it->second;
            // glslang's automatic bindings can give a sampler and the uniform block the same number; give each
            // resource its own (set 0, binding = texture index; the block 1000) before mapping them to Metal.
            msl.set_decoration(r.id, spv::DecorationDescriptorSet, 0);
            msl.set_decoration(r.id, spv::DecorationBinding, t.index);
            spirv_cross::MSLResourceBinding b;
            b.stage = spv::ExecutionModelFragment;
            b.desc_set = 0;
            b.binding = t.index;
            b.msl_texture = t.index;
            b.msl_sampler = t.index;
            msl.add_msl_resource_binding(b);
            if (t.runtimeSampler) continue;
            spirv_cross::MSLConstexprSampler cs;
            cs.min_filter = cs.mag_filter = t.point ? spirv_cross::MSL_SAMPLER_FILTER_NEAREST : spirv_cross::MSL_SAMPLER_FILTER_LINEAR;
            const auto addr = t.clamp ? spirv_cross::MSL_SAMPLER_ADDRESS_CLAMP_TO_EDGE : spirv_cross::MSL_SAMPLER_ADDRESS_REPEAT;
            cs.s_address = cs.t_address = cs.r_address = addr;
            msl.remap_constexpr_sampler(r.id, cs);
        }
        for (const auto& r : res.uniform_buffers) {
            msl.set_decoration(r.id, spv::DecorationDescriptorSet, 0);
            msl.set_decoration(r.id, spv::DecorationBinding, 1000);
            spirv_cross::MSLResourceBinding b;
            b.stage = spv::ExecutionModelFragment;
            b.desc_set = 0;
            b.binding = 1000;
            b.msl_buffer = 0;
            msl.add_msl_resource_binding(b);
            const spirv_cross::SPIRType& type = msl.get_type(r.base_type_id);
            out.uniformBytes = static_cast<uint32_t>(msl.get_declared_struct_size(type));
            for (uint32_t i = 0; i < type.member_types.size(); ++i) {
                ShaderUniform u;
                u.name = msl.get_member_name(r.base_type_id, i);
                u.offset = msl.type_struct_member_offset(type, i);
                u.size = static_cast<uint32_t>(msl.get_declared_struct_member_size(type, i));
                out.uniforms.push_back(std::move(u));
            }
        }
        out.msl = msl.compile();
    } catch (const std::exception& e) {
        out.error = std::string("spirv-cross: ") + e.what();
        return out;
    }
    out.ok = true;
    return out;
}

} // namespace reforce::milk
