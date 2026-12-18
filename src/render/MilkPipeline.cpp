// MilkDrop on the GPU: see MilkPipeline.hpp.
#include "render/MilkPipeline.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>

#include "milk/CompareRandom.hpp"
#include "milk/MilkNoise.hpp"
#include "render/GpuPoison.hpp"
#include "render/ImageFiles.hpp"
#include "render/ShaderCompiler.hpp"

namespace reforce::render {
namespace {

constexpr NS::UInteger kRingBytes = 8u << 20;  // per slot: the warp mesh + the draws
constexpr float kPiF = 3.14159265358979323846f;

constexpr const char* kShaders = R"MSL(
#include <metal_stdlib>
using namespace metal;

constexpr sampler sRepeat(filter::linear, address::repeat);
constexpr sampler sClamp(filter::linear, address::clamp_to_edge);

// --- warp: the mesh samples the previous image at (u, v), times decay ---
struct WarpIn { float2 pos; float2 uv; };
struct WarpOut { float4 position [[position]]; float2 uv; };
struct WarpU { float decay; uint wrap; };

vertex WarpOut milk_warp_vs(uint vid [[vertex_id]], const device WarpIn* v [[buffer(0)]]) {
    WarpOut o;
    o.position = float4(v[vid].pos.x, -v[vid].pos.y, 0.0f, 1.0f);
    o.uv = v[vid].uv;
    return o;
}

fragment float4 milk_warp_fs(WarpOut in [[stage_in]], texture2d<float> prev [[texture(0)]],
                             constant WarpU& U [[buffer(0)]]) {
    const float4 c = U.wrap != 0 ? prev.sample(sRepeat, in.uv) : prev.sample(sClamp, in.uv);
    return float4(c.rgb * U.decay, 1.0f);
}

// --- draws: shapes, waves, borders (straight alpha; the blend state picks alpha or additive) ---
struct DrawIn { float2 pos; float2 uv; float4 color; };
struct DrawOut { float4 position [[position]]; float2 uv; float4 color; float size [[point_size]]; };

vertex DrawOut milk_draw_vs(uint vid [[vertex_id]], const device DrawIn* v [[buffer(0)]],
                            constant float& pointSize [[buffer(1)]]) {
    DrawOut o;
    o.position = float4(v[vid].pos.x, -v[vid].pos.y, 0.0f, 1.0f);
    o.uv = v[vid].uv;
    o.color = v[vid].color;
    o.size = pointSize;
    return o;
}

fragment float4 milk_draw_fs(DrawOut in [[stage_in]]) { return in.color; }

fragment float4 milk_draw_tex_fs(DrawOut in [[stage_in]], texture2d<float> prev [[texture(0)]],
                                 sampler edge [[sampler(0)]]) {  // repeat or clamp (MilkPipeline::Options::projectMEdges)
    return float4(in.color.rgb * prev.sample(edge, in.uv).rgb, in.color.a);
}

// --- full-screen passes ---
struct FsOut { float4 position [[position]]; float2 uv; };

vertex FsOut milk_fs_vs(uint vid [[vertex_id]]) {
    const float2 p = float2(float((vid << 1) & 2u), float(vid & 2u));
    FsOut o;
    o.position = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    o.uv = float2(p.x, 1.0f - p.y);
    return o;
}

fragment float4 milk_copy_fs(FsOut in [[stage_in]], texture2d<float> src [[texture(0)]]) {
    return float4(src.sample(sClamp, in.uv).rgb, 1.0f);
}

// An image mixed into the feedback by `weight` (alpha-blended over it): the melt from reforce's picture.
fragment float4 milk_mix_in_fs(FsOut in [[stage_in]], texture2d<float> src [[texture(0)]],
                               constant float& weight [[buffer(0)]]) {
    return float4(src.sample(sClamp, in.uv).rgb, weight);
}

// The tracked body painted into the feedback picture the next frame warps (docs/body.md, MilkDrop.Body): the
// silhouette as reforce.Body.Burn draws it into G-Force's trails (fill, outline, motion: body_burn_fs) and the hand
// trails as round-capped lines, mixed towards `color` by their coverage.
struct BodyU {
    float2 scale; float2 offset;   // picture uv -> camera / mask uv (the backdrop's fit)
    int mirror; int mode; float amount; float aspect;  // aspect: the output's width / height
    float2 texel;                  // one mask texel in uv
    float aa; int segments;        // aa: one canvas pixel in height units
    float4 color;
    float4 seg[8];                 // per hand line: (ax, ay, bx, by), then (radius, pen, 0, 0); x in height units
};

fragment float4 milk_body_fs(FsOut in [[stage_in]], texture2d<float> mask [[texture(0)]],
                             texture2d<float> prev [[texture(1)]], constant BodyU& U [[buffer(0)]]) {
    float x = 0.0f;
    if (U.mode > 0) {
        float2 uv = in.uv;
        if (U.mirror != 0) uv.x = 1.0f - uv.x;
        const float2 s = uv * U.scale + U.offset;
        if (all(s >= 0.0f) && all(s <= 1.0f)) {
            const float m = mask.sample(sClamp, s).r;
            x = m;
            if (U.mode == 2) {
                const float2 t = U.texel * 1.5f;
                const float gx = mask.sample(sClamp, s + float2(t.x, 0)).r - mask.sample(sClamp, s - float2(t.x, 0)).r;
                const float gy = mask.sample(sClamp, s + float2(0, t.y)).r - mask.sample(sClamp, s - float2(0, t.y)).r;
                x = saturate(length(float2(gx, gy)) * 1.5f);
            } else if (U.mode == 3) {
                x = saturate(abs(m - prev.sample(sClamp, s).r) * 3.0f);
            }
            x = saturate(U.amount * x);
        }
    }
    const float2 p = float2(in.uv.x * U.aspect, in.uv.y);
    for (int i = 0; i < U.segments; ++i) {
        const float2 a = U.seg[2 * i].xy, b = U.seg[2 * i].zw;
        const float2 ab = b - a;
        const float h = saturate(dot(p - a, ab) / max(dot(ab, ab), 1e-12f));
        const float d = length(p - a - ab * h);
        const float cov = saturate((U.seg[2 * i + 1].x - d) / U.aa + 0.5f);
        x = max(x, cov * U.seg[2 * i + 1].y);
    }
    return float4(U.color.rgb, x);
}

struct CompU {
    float4 a;          // gamma, echo zoom, echo alpha, echo orientation
    uint4 f;           // brighten, darken, solarize, invert
    float4 shade[4];   // corner tints, MilkDrop's order: top-right, top-left, bottom-right, bottom-left
    float4 shift;      // sampling at uv * zw + xy (projectM's slightly enlarged quad; Options::halfTexelComposite)
};

fragment float4 milk_comp_fs(FsOut in [[stage_in]], texture2d<float> img [[texture(0)]], constant CompU& U [[buffer(0)]],
                             sampler echo [[sampler(0)]]) {  // the echo's edge: repeat or clamp (Options::projectMEdges)
    const float2 uv = in.uv * U.shift.zw + U.shift.xy;
    const float x = in.uv.x, y = 1.0f - in.uv.y;
    const float3 shade = U.shade[0].rgb * x * y + U.shade[1].rgb * (1.0f - x) * y + U.shade[2].rgb * x * (1.0f - y) +
                         U.shade[3].rgb * (1.0f - x) * (1.0f - y);
    float3 c = img.sample(sClamp, uv).rgb;
    const float echoAlpha = U.a.z;
    if (echoAlpha > 0.001f) {
        float2 e = (uv - 0.5f) / U.a.y + 0.5f;
        const int orient = int(U.a.w);
        if (orient % 2 == 1) e.x = 1.0f - e.x;
        if (orient >= 2) e.y = 1.0f - e.y;
        c = c * (1.0f - echoAlpha) + img.sample(echo, e).rgb * echoAlpha;
    }
    c = saturate(c * shade * U.a.x);
    if (U.f.x != 0) c = 1.0f - (1.0f - c) * (1.0f - c);
    if (U.f.y != 0) c = c * c;
    if (U.f.z != 0) c = 2.0f * c * (1.0f - c);
    if (U.f.w != 0) c = 1.0f - c;
    return float4(c, 1.0f);
}

// --- the preset's own shaders: the vertex side (the fragment functions come from milk/MilkShader) ---
struct ShV { float2 pos; float2 radAng; float4 uv; };  // pos: clip, y up
struct ShU { float4 hue[4]; float4 color; uint useHue; float4 shift; };
struct ShOut {
    float4 position [[position]];
    float4 color [[user(locn0)]];
    float4 uv [[user(locn1)]];
    float2 radAng [[user(locn2)]];
};

vertex ShOut milk_shader_vs(uint vid [[vertex_id]], const device ShV* v [[buffer(0)]], constant ShU& U [[buffer(1)]]) {
    ShOut o;
    const float2 p = v[vid].pos;
    o.position = float4(p, 0.0f, 1.0f);
    o.uv = v[vid].uv;
    o.uv.xy += U.shift.xy;
    o.radAng = v[vid].radAng;
    if (U.useHue != 0) {
        const float x = p.x * 0.5f + 0.5f, y = p.y * 0.5f + 0.5f;
        o.color = float4(U.hue[0].rgb * x * y + U.hue[1].rgb * (1.0f - x) * y + U.hue[2].rgb * x * (1.0f - y) +
                         U.hue[3].rgb * (1.0f - x) * (1.0f - y), 1.0f);
    } else {
        o.color = U.color;
    }
    return o;
}

// --- blur levels: a long horizontal pass (8 taps a side, bilinear pairs) then a short vertical one ---
struct BlurU {
    float4 src;    // source size, 1/size
    float4 w;      // horizontal: w1..w4; vertical: w1, w2, d1, d2
    float4 d;      // horizontal: d1..d4
    float4 k;      // horizontal: scale, bias, w_div; vertical: w_div, edge darken c1, c2, c3
};

fragment float4 milk_blur_h_fs(FsOut in [[stage_in]], texture2d<float> t [[texture(0)]], constant BlurU& U [[buffer(0)]]) {
    const float2 uv = in.uv;
    const float dx = U.src.z;
    float3 b = (t.sample(sClamp, uv + float2(U.d.x * dx, 0)).rgb + t.sample(sClamp, uv - float2(U.d.x * dx, 0)).rgb) * U.w.x +
               (t.sample(sClamp, uv + float2(U.d.y * dx, 0)).rgb + t.sample(sClamp, uv - float2(U.d.y * dx, 0)).rgb) * U.w.y +
               (t.sample(sClamp, uv + float2(U.d.z * dx, 0)).rgb + t.sample(sClamp, uv - float2(U.d.z * dx, 0)).rgb) * U.w.z +
               (t.sample(sClamp, uv + float2(U.d.w * dx, 0)).rgb + t.sample(sClamp, uv - float2(U.d.w * dx, 0)).rgb) * U.w.w;
    b *= U.k.z;
    return float4(b * U.k.x + U.k.y, 1.0f);
}

fragment float4 milk_blur_v_fs(FsOut in [[stage_in]], texture2d<float> t [[texture(0)]], constant BlurU& U [[buffer(0)]]) {
    const float2 uv = in.uv;
    const float dy = U.src.w;
    float3 b = (t.sample(sClamp, uv + float2(0, U.w.z * dy)).rgb + t.sample(sClamp, uv - float2(0, U.w.z * dy)).rgb) * U.w.x +
               (t.sample(sClamp, uv + float2(0, U.w.w * dy)).rgb + t.sample(sClamp, uv - float2(0, U.w.w * dy)).rgb) * U.w.y;
    b *= U.k.x;
    // darker toward the edges (blur1 only: c1 = 1, c2 = 0 for the others)
    float e = sqrt(max(min(min(uv.x, uv.y), 1.0f - max(uv.x, uv.y)), 0.0f));
    b *= U.k.y + U.k.z * saturate(e * U.k.w);
    return float4(b, 1.0f);
}
)MSL";

struct ShV {
    float pos[2], radAng[2], uv[4];
};
static_assert(sizeof(ShV) == 32, "milk_shader_vs reads 32 bytes a vertex");

struct ShU {
    float hue[4][4];
    float color[4];
    std::uint32_t useHue;
    std::uint32_t pad[3];
    float shift[4];
};

struct BlurU {
    float src[4], w[4], d[4], k[4];
};

constexpr int kCompGridW = 32, kCompGridH = 24;  // MilkDrop's composite grid

// MilkDrop's aspect: the shorter side over the longer, on the shorter axis.
void aspectOf(std::uint32_t w, std::uint32_t h, float& ax, float& ay) {
    ax = h > w ? float(w) / float(h) : 1.0f;
    ay = w > h ? float(h) / float(w) : 1.0f;
}

float squishToCenter(float x, float e) {
    if (x > 0.5f) return std::pow(x * 2.0f - 1.0f, e) * 0.5f + 0.5f;
    return (1.0f - std::pow(1.0f - x * 2.0f, e)) * 0.5f;
}

// The composite grid as MilkDrop lays it out: denser toward the center, the middle row and column doubled so ang can
// jump there, and the triangles split along the diagonals that meet at the center.
std::vector<ShV> compositeGrid(std::uint32_t width, std::uint32_t height) {
    constexpr float kPi = 3.1415926535898f;
    constexpr int W = kCompGridW, H = kCompGridH;
    float ax = 1, ay = 1;
    aspectOf(width, height, ax, ay);
    std::vector<ShV> grid(std::size_t(W * H));
    for (int gy = 0; gy < H; ++gy) {
        const int gy2 = gy - gy / (H / 2);
        const float v = squishToCenter(float(gy2) / float(H - 2), 3.0f);
        for (int gx = 0; gx < W; ++gx) {
            const int gx2 = gx - gx / (W / 2);
            const float u = squishToCenter(float(gx2) / float(W - 2), 3.0f);
            const float px = (u * 2.0f - 1.0f) * ax, py = (v * 2.0f - 1.0f) * ay;
            const float rad = std::sqrt(px * px + py * py) / std::sqrt(ax * ax + ay * ay);
            float ang = std::atan2(py, px);
            if (ang < 0) ang += 2.0f * kPi;
            if (gx == W / 2 - 1) {
                ang = gy < H / 2 - 1 ? kPi * 1.5f : gy == H / 2 - 1 ? kPi * 1.25f : gy == H / 2 ? kPi * 0.75f : kPi * 0.5f;
            } else if (gx == W / 2) {
                ang = gy < H / 2 - 1 ? kPi * 1.5f : gy == H / 2 - 1 ? kPi * 1.75f : gy == H / 2 ? kPi * 0.25f : kPi * 0.5f;
            } else if (gy == H / 2 - 1) {
                ang = gx < W / 2 - 1 ? kPi : kPi * 2.0f;
            } else if (gy == H / 2) {
                ang = gx < W / 2 - 1 ? kPi : 0.0f;
            }
            grid[std::size_t(gy * W + gx)] = ShV{{u * 2.0f - 1.0f, -(v * 2.0f - 1.0f)}, {rad, ang}, {u, v, u, v}};
        }
    }
    std::vector<ShV> tris;
    tris.reserve(std::size_t((W - 2) * (H - 2) * 6));
    auto at = [&](int x, int y) { return grid[std::size_t(y * W + x)]; };
    for (int gy = 0; gy < H - 1; ++gy) {
        if (gy == H / 2 - 1) continue;
        for (int gx = 0; gx < W - 1; ++gx) {
            if (gx == W / 2 - 1) continue;
            const bool left = gx < W / 2, top = gy < H / 2, center4 = gx == W / 2 && gy == H / 2;
            if ((int(left) + int(top) + int(center4)) % 2 == 1) {
                for (const auto& [x, y] : {std::pair{gx, gy}, {gx + 1, gy}, {gx + 1, gy + 1}, {gx + 1, gy + 1}, {gx, gy + 1}, {gx, gy}})
                    tris.push_back(at(x, y));
            } else {
                for (const auto& [x, y] : {std::pair{gx, gy + 1}, {gx, gy}, {gx + 1, gy}, {gx + 1, gy}, {gx + 1, gy + 1}, {gx, gy + 1}})
                    tris.push_back(at(x, y));
            }
        }
    }
    return tris;
}

// 4x4 column-major matrices (m[column][row]), as the rot_* uniforms are built.
using Mat4 = std::array<std::array<float, 4>, 4>;
Mat4 identity() {
    Mat4 m{};
    for (int i = 0; i < 4; ++i) m[std::size_t(i)][std::size_t(i)] = 1.0f;
    return m;
}
Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (std::size_t c = 0; c < 4; ++c)
        for (std::size_t row = 0; row < 4; ++row) {
            float s = 0;
            for (std::size_t k = 0; k < 4; ++k) s += a[k][row] * b[c][k];
            r[c][row] = s;
        }
    return r;
}
Mat4 rotation(int axis, float a) {
    Mat4 m = identity();
    const float c = std::cos(a), s = std::sin(a);
    if (axis == 0) { m[1][1] = c; m[1][2] = s; m[2][1] = -s; m[2][2] = c; }
    if (axis == 1) { m[0][0] = c; m[0][2] = -s; m[2][0] = s; m[2][2] = c; }
    if (axis == 2) { m[0][0] = c; m[0][1] = s; m[1][0] = -s; m[1][1] = c; }
    return m;
}
Mat4 rotMatrix(const std::array<float, 3>& angles, const std::array<float, 3>& shift) {
    Mat4 t = identity();
    t[3][0] = shift[0];
    t[3][1] = shift[1];
    t[3][2] = shift[2];
    Mat4 m = mul(t, rotation(0, angles[0]));
    m = mul(rotation(2, angles[2]), m);
    return mul(rotation(1, angles[1]), m);
}

std::uint32_t pcgNext(std::uint64_t& state) {
    const std::uint64_t old = state;
    state = old * 6364136223846793005ULL + 1442695040888963407ULL;
    const auto x = std::uint32_t(((old >> 18u) ^ old) >> 27u);
    const auto r = std::uint32_t(old >> 59u);
    return (x >> r) | (x << ((32u - r) & 31u));
}
float frand(std::uint64_t& state) { return float(pcgNext(state) % 7381u) / 7380.0f; }

std::string lowerCase(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

bool isImageFile(const std::filesystem::path& p) {
    const std::string e = lowerCase(p.extension().string());
    return e == ".jpg" || e == ".jpeg" || e == ".png" || e == ".tga" || e == ".bmp" || e == ".gif" || e == ".tif" ||
           e == ".tiff";
}

// Image files in `dir` by lowercase stem.
std::map<std::string, std::string> imagesIn(const std::string& dir) {
    std::map<std::string, std::string> out;
    if (dir.empty()) return out;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec) || !isImageFile(e.path())) continue;
        out.emplace(lowerCase(e.path().stem().string()), e.path().string());
    }
    return out;
}

MTL::Texture* textureFromImage(MTL::Device* device, const ImageRgba8& img) {
    MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(
        MTL::PixelFormatRGBA8Unorm, NS::UInteger(img.width), NS::UInteger(img.height), false);
    td->setUsage(MTL::TextureUsageShaderRead);
    td->setStorageMode(MTL::StorageModeShared);
    MTL::Texture* t = makeTexture(device, td);
    t->replaceRegion(MTL::Region(0, 0, NS::UInteger(img.width), NS::UInteger(img.height)), 0, img.rgba.data(),
                     NS::UInteger(img.width) * 4);
    return t;
}

struct WarpU {
    float decay;
    std::uint32_t wrap;
};

struct CompU {
    float a[4];
    std::uint32_t f[4];
    float shade[4][4];
    float shift[4];
};

MTL::RenderPipelineState* makePso(MTL::Device* device, MTL::Library* lib, const char* label, const char* vs,
                                  const char* fs, MTL::PixelFormat format, int blend /* 0 none, 1 alpha, 2 add */,
                                  MTL::ColorWriteMask mask = MTL::ColorWriteMaskAll) {
    MTL::Function* v = loadFunction(lib, vs);
    MTL::Function* f = loadFunction(lib, fs);
    MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
    d->setLabel(NS::String::string(label, NS::UTF8StringEncoding));
    d->setVertexFunction(v);
    d->setFragmentFunction(f);
    auto* ca = d->colorAttachments()->object(0);
    ca->setPixelFormat(format);
    ca->setWriteMask(mask);
    if (blend != 0) {
        ca->setBlendingEnabled(true);
        ca->setRgbBlendOperation(MTL::BlendOperationAdd);
        ca->setAlphaBlendOperation(MTL::BlendOperationAdd);
        ca->setSourceRGBBlendFactor(MTL::BlendFactorSourceAlpha);
        ca->setDestinationRGBBlendFactor(blend == 2 ? MTL::BlendFactorOne : MTL::BlendFactorOneMinusSourceAlpha);
        ca->setSourceAlphaBlendFactor(MTL::BlendFactorZero);
        ca->setDestinationAlphaBlendFactor(MTL::BlendFactorOne);
    }
    NS::Error* e = nullptr;
    MTL::RenderPipelineState* pso = device->newRenderPipelineState(d, &e);
    d->release();
    v->release();
    f->release();
    if (!pso) {
        throw std::runtime_error(std::string("pipeline '") + label +
                                 "' failed: " + (e ? e->localizedDescription()->utf8String() : "?"));
    }
    return pso;
}

MTL::RenderCommandEncoder* pass(MTL::CommandBuffer* cmd, MTL::Texture* target, MTL::LoadAction load, const char* label) {
    MTL::RenderPassDescriptor* p = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* att = p->colorAttachments()->object(0);
    att->setTexture(target);
    att->setLoadAction(load);
    att->setClearColor(MTL::ClearColor(0, 0, 0, 1));
    att->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, p);
    enc->setLabel(NS::String::string(label, NS::UTF8StringEncoding));
    return enc;
}

MTL::PrimitiveType primType(milk::Prim p) {
    switch (p) {
        case milk::Prim::Lines: return MTL::PrimitiveTypeLine;
        case milk::Prim::LineStrip: return MTL::PrimitiveTypeLineStrip;
        case milk::Prim::Points: return MTL::PrimitiveTypePoint;
        default: return MTL::PrimitiveTypeTriangle;
    }
}


const char* const kNoiseNames[6] = {"noise_lq", "noise_lq_lite", "noise_mq", "noise_hq", "noisevol_lq", "noisevol_hq"};

// The blur ranges with at least 0.1 between min and max, each level inside the one before (MilkDrop's rule; MilkDrop
// and projectM set max to avg - 0.05 there, which leaves max = min and a division by zero: this uses avg + 0.05).
void safeBlurRange(const milk::FrameOut& f, std::array<float, 3>& mn, std::array<float, 3>& mx, bool flat) {
    mn = f.blurMin;
    mx = f.blurMax;
    constexpr float kMinDist = 0.1f;
    for (std::size_t i = 0; i < 3; ++i) {
        if (i > 0) {
            mx[i] = std::min(mx[i - 1], mx[i]);
            mn[i] = std::max(mn[i - 1], mn[i]);
        }
        if (mx[i] - mn[i] < kMinDist) {
            const float avg = (mn[i] + mx[i]) * 0.5f;
            mn[i] = avg - kMinDist * 0.5f;
            mx[i] = flat ? mn[i] : avg + kMinDist * 0.5f;  // flat: MilkDrop's and projectM's (Options::flatCloseBlur)
        }
    }
}

}  // namespace

struct MilkPipeline::Values {
    float c[14][4]{};
    float q[8][4]{};
    float rot[24][12]{};  // three float4 columns each
    float randFrame[4]{};
    float randPreset[4]{};
};

MilkShaders::~MilkShaders() {
    for (Stage* st : {&warp_, &comp_}) {
        if (st->pso) st->pso->release();
        for (auto* t : st->own) if (t) t->release();
    }
}

MilkPipeline::MilkPipeline(MTL::Device* device, std::uint32_t width, std::uint32_t height, bool highPrecision,
                           std::uint64_t seed)
    : device_(device), width_(std::max(1u, width)), height_(std::max(1u, height)), highPrecision_(highPrecision),
      rng_(seed * 0x9e3779b97f4a7c15ULL + 7) {
    const MTL::PixelFormat fmt = highPrecision ? MTL::PixelFormatRGBA16Unorm : MTL::PixelFormatBGRA8Unorm;
    MTL::Library* lib = compileLibrary(device, kShaders, "reforce.milk");
    try {
        warpPso_ = makePso(device, lib, "milk warp", "milk_warp_vs", "milk_warp_fs", fmt, 0);
        const auto rgb = MTL::ColorWriteMask(MTL::ColorWriteMaskRed | MTL::ColorWriteMaskGreen | MTL::ColorWriteMaskBlue);
        for (int add = 0; add < 2; ++add) {
            for (int tex = 0; tex < 2; ++tex) {
                drawPso_[add][tex] = makePso(device, lib, add ? "milk draw (additive)" : "milk draw", "milk_draw_vs",
                                             tex ? "milk_draw_tex_fs" : "milk_draw_fs", fmt, add ? 2 : 1, rgb);
            }
        }
        compPso_ = makePso(device, lib, "milk composite", "milk_fs_vs", "milk_comp_fs", MTL::PixelFormatBGRA8Unorm, 0);
        copyPso_ = makePso(device, lib, "milk seed", "milk_fs_vs", "milk_copy_fs", fmt, 0);
        mixInPso_ = makePso(device, lib, "milk mix in", "milk_fs_vs", "milk_mix_in_fs", fmt, 1);
        bodyPso_ = makePso(device, lib, "milk body", "milk_fs_vs", "milk_body_fs", fmt, 1);
        blurPso_[0] = makePso(device, lib, "milk blur (horizontal)", "milk_fs_vs", "milk_blur_h_fs", fmt, 0);
        blurPso_[1] = makePso(device, lib, "milk blur (vertical)", "milk_fs_vs", "milk_blur_v_fs", fmt, 0);
        shaderVs_ = loadFunction(lib, "milk_shader_vs");
    } catch (...) {
        lib->release();
        throw;
    }
    lib->release();
    MTL::TextureDescriptor* td =
        MTL::TextureDescriptor::texture2DDescriptor(fmt, width_, height_, false);
    td->setUsage(MTL::TextureUsageShaderRead | MTL::TextureUsageRenderTarget);
    td->setStorageMode(MTL::StorageModePrivate);
    for (auto& t : feed_) t = makeTexture(device, td);
    for (auto& b : ring_) b = makeBuffer(device, kRingBytes, MTL::ResourceStorageModeShared);

    // Blur levels at MilkDrop's sizes: halved for the first pass, then per level; widths a multiple of 16.
    int bw = int(width_), bh = int(height_);
    for (int i = 0; i < 6; ++i) {
        if (!(i & 1) || i < 2) {
            bw = std::max(16, bw / 2);
            bh = std::max(16, bh / 2);
        }
        const int w2 = std::max(16, ((bw + 3) / 16) * 16), h2 = std::max(4, ((bh + 3) / 4) * 4);
        MTL::TextureDescriptor* bd = MTL::TextureDescriptor::texture2DDescriptor(fmt, NS::UInteger(w2), NS::UInteger(h2), false);
        bd->setUsage(MTL::TextureUsageShaderRead | MTL::TextureUsageRenderTarget);
        bd->setStorageMode(MTL::StorageModePrivate);
        blurTex_[i] = makeTexture(device, bd);
    }

    // Noise textures (deterministic from the seed: milk::noiseSeed, as a comparison run seeds projectM's).
    noiseBase_ = std::uint32_t(seed ^ (seed >> 32));
    for (int i = 0; i < 6; ++i) {
        const milk::NoiseSpec spec = milk::noiseSpec(kNoiseNames[i]);
        MTL::TextureDescriptor* nd = MTL::TextureDescriptor::alloc()->init();
        nd->setTextureType(spec.volume ? MTL::TextureType3D : MTL::TextureType2D);
        nd->setPixelFormat(MTL::PixelFormatRGBA8Unorm);
        nd->setWidth(NS::UInteger(spec.size));
        nd->setHeight(NS::UInteger(spec.size));
        nd->setDepth(spec.volume ? NS::UInteger(spec.size) : 1);
        nd->setUsage(MTL::TextureUsageShaderRead);
        nd->setStorageMode(MTL::StorageModeShared);
        noise_[i] = makeTexture(device, nd);
        nd->release();
        uploadNoise(i);
    }
    {
        MTL::TextureDescriptor* bd = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatRGBA8Unorm, 1, 1, false);
        bd->setUsage(MTL::TextureUsageShaderRead);
        bd->setStorageMode(MTL::StorageModeShared);
        blank_ = makeTexture(device, bd);
        const std::uint8_t black[4] = {0, 0, 0, 255};
        blank_->replaceRegion(MTL::Region(0, 0, 1, 1), 0, black, 4);
    }
    for (int k = 0; k < 4; ++k) {
        MTL::SamplerDescriptor* sd = MTL::SamplerDescriptor::alloc()->init();
        const MTL::SamplerMinMagFilter flt = (k & 2) ? MTL::SamplerMinMagFilterNearest : MTL::SamplerMinMagFilterLinear;
        const MTL::SamplerAddressMode addr = (k & 1) ? MTL::SamplerAddressModeClampToEdge : MTL::SamplerAddressModeRepeat;
        sd->setMinFilter(flt);
        sd->setMagFilter(flt);
        sd->setSAddressMode(addr);
        sd->setTAddressMode(addr);
        sd->setRAddressMode(addr);
        samplers_[k] = device->newSamplerState(sd);
        sd->release();
    }

    const std::vector<ShV> grid = compositeGrid(width_, height_);
    compGridVerts_ = std::uint32_t(grid.size());
    compGrid_ = makeBuffer(device, NS::UInteger(grid.size() * sizeof(ShV)), MTL::ResourceStorageModeShared);
    std::memcpy(compGrid_->contents(), grid.data(), grid.size() * sizeof(ShV));
}

MilkPipeline::~MilkPipeline() {
    for (auto* t : feed_) if (t) t->release();
    for (auto* t : blurTex_) if (t) t->release();
    for (auto* t : noise_) if (t) t->release();
    if (blank_) blank_->release();
    for (auto* s : samplers_) if (s) s->release();
    if (compGrid_) compGrid_->release();
    for (auto* b : ring_) if (b) b->release();
    if (warpPso_) warpPso_->release();
    for (auto& row : drawPso_) for (auto* p : row) if (p) p->release();
    if (compPso_) compPso_->release();
    if (copyPso_) copyPso_->release();
    if (mixInPso_) mixInPso_->release();
    if (bodyPso_) bodyPso_->release();
    for (auto* p : blurPso_) if (p) p->release();
    if (shaderVs_) shaderVs_->release();
}

std::unique_ptr<MilkShaders> MilkPipeline::makeShaders(const milk::TranslatedShader* warp,
                                                       const milk::TranslatedShader* comp, const TextureDirs& dirs,
                                                       std::uint64_t seed) const {
    std::unique_ptr<MilkShaders> sh(new MilkShaders());
    std::uint64_t rng = seed * 0xd1b54a32d192ed03ULL + 3;
    for (float& r : sh->randPreset_) r = frand(rng);
    for (std::size_t i = 0; i < 20; ++i) {
        const float mult = 0.9f * std::pow(float(i) / 8.0f, 3.2f);
        for (std::size_t k = 0; k < 3; ++k) {
            sh->rotShift_[i][k] = frand(rng) * 2 - 1;
            sh->rotCenter_[i][k] = frand(rng) * 6.28f;
            sh->rotSpeed_[i][k] = (frand(rng) * 2 - 1) * mult;
        }
    }
    if (compare_) {
        namespace cmp = milk::compare;
        auto at = [&](std::uint64_t n) { return cmp::frand(compareSeed_, cmp::PresetValues, n); };
        for (std::size_t k = 0; k < 4; ++k) sh->randPreset_[k] = at(k);
        for (std::size_t i = 0; i < 20; ++i) {
            const float mult = 0.9f * std::pow(float(i) / 8.0f, 3.2f);
            for (std::size_t k = 0; k < 3; ++k) {
                sh->rotShift_[i][k] = at(4 + 9 * i + k) * 2 - 1;
                sh->rotCenter_[i][k] = at(4 + 9 * i + 3 + k) * 6.28f;
                sh->rotSpeed_[i][k] = (at(4 + 9 * i + 6 + k) * 2 - 1) * mult;
            }
        }
    }

    const std::map<std::string, std::string> presetImages = imagesIn(dirs.presetDir);
    const std::map<std::string, std::string> sharedImages = imagesIn(dirs.texturesDir);
    std::map<std::string, std::string> randomPick;          // randNN -> file, shared by both stages
    std::map<std::string, MTL::Texture*> loaded;            // file -> texture (owned by the first stage using it)
    auto sizeOf = [](MTL::Texture* t) {
        return std::array<float, 4>{float(t->width()), float(t->height()), 1.0f / float(t->width()), 1.0f / float(t->height())};
    };
    const MTL::PixelFormat fmt = highPrecision_ ? MTL::PixelFormatRGBA16Unorm : MTL::PixelFormatBGRA8Unorm;

    auto build = [&](const milk::TranslatedShader* t, MilkShaders::Stage& st, const char* what, MTL::PixelFormat target) {
        if (!t) return;
        if (!t->ok) {
            sh->problems_ += std::string(what) + " shader: " + t->error + "\n";
            return;
        }
        MTL::Library* lib = nullptr;
        try {
            lib = compileLibrary(device_, t->msl, std::string("milk preset ") + what, !exactMath_);
        } catch (const std::exception& e) {
            sh->problems_ += std::string(what) + " shader (Metal): " + e.what() + "\n";
            return;
        }
        MTL::Function* fs = lib->newFunction(NS::String::string(t->entry.c_str(), NS::UTF8StringEncoding));
        lib->release();
        if (!fs) {
            sh->problems_ += std::string(what) + " shader: no entry point\n";
            return;
        }
        MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
        d->setVertexFunction(shaderVs_);
        d->setFragmentFunction(fs);
        d->colorAttachments()->object(0)->setPixelFormat(target);
        NS::Error* e = nullptr;
        st.pso = device_->newRenderPipelineState(d, &e);
        d->release();
        fs->release();
        if (!st.pso) {
            sh->problems_ += std::string(what) + " shader (pipeline): " +
                             (e ? e->localizedDescription()->utf8String() : "?") + "\n";
            return;
        }
        st.textures = t->textures;
        st.own.assign(st.textures.size(), nullptr);
        st.uniformBytes = t->uniformBytes;
        sh->blurLevel_ = std::max(sh->blurLevel_, t->blurLevel);
        for (std::size_t i = 0; i < st.textures.size(); ++i) {
            const milk::ShaderTexture& tx = st.textures[i];
            std::string file;
            if (tx.source == milk::ShaderTexture::Source::File) {
                if (auto it = presetImages.find(tx.baseName); it != presetImages.end()) file = it->second;
                else if (auto jt = sharedImages.find(tx.baseName); jt != sharedImages.end()) file = jt->second;
            } else if (tx.source == milk::ShaderTexture::Source::Random) {
                const std::string slot = tx.baseName.substr(0, 6);
                auto known = randomPick.find(slot);
                if (known != randomPick.end()) {
                    file = known->second;
                } else {
                    const std::string prefix = tx.baseName.size() > 7 ? tx.baseName.substr(7) : std::string();
                    std::vector<std::string> pool;
                    for (const auto& [stem, path] : sharedImages)
                        if (stem.compare(0, prefix.size(), prefix) == 0) pool.push_back(path);
                    if (!pool.empty()) {
                        const std::size_t n = std::size_t(std::atoi(slot.c_str() + 4));
                        file = compare_ ? pool[milk::compare::draw(compareSeed_, milk::compare::TexturePick, n) % pool.size()]
                                        : pool[pcgNext(rng) % pool.size()];
                    }
                    randomPick[slot] = file;
                }
            } else {
                continue;
            }
            if (file.empty()) {
                sh->problems_ += std::string("texture not found: ") + tx.baseName + "\n";
                continue;
            }
            auto have = loaded.find(file);
            if (have != loaded.end()) {
                st.own[i] = have->second;
                st.own[i]->retain();
                continue;
            }
            ImageRgba8 img;
            if (!loadImageRgba8(file, img, true) || img.width <= 0 || img.height <= 0) {
                sh->problems_ += "texture unreadable: " + file + "\n";
                continue;
            }
            st.own[i] = textureFromImage(device_, img);
            loaded[file] = st.own[i];
        }
        // Uniform slots, by name.
        static const char* const kRot[] = {"rot_s1", "rot_s2", "rot_s3", "rot_s4", "rot_d1", "rot_d2", "rot_d3", "rot_d4",
                                           "rot_f1", "rot_f2", "rot_f3", "rot_f4", "rot_vf1", "rot_vf2", "rot_vf3", "rot_vf4",
                                           "rot_uf1", "rot_uf2", "rot_uf3", "rot_uf4", "rot_rand1", "rot_rand2",
                                           "rot_rand3", "rot_rand4"};
        for (const milk::ShaderUniform& u : t->uniforms) {
            MilkShaders::Slot slot;
            slot.offset = u.offset;
            slot.size = u.size;
            const std::string& n = u.name;
            if (n == "rand_frame") {
                slot.kind = MilkShaders::Slot::RandFrame;
            } else if (n == "rand_preset") {
                slot.kind = MilkShaders::Slot::RandPreset;
            } else if (n.size() >= 3 && n[0] == '_' && n[1] == 'c' && std::isdigit(static_cast<unsigned char>(n[2]))) {
                slot.kind = MilkShaders::Slot::C;
                slot.index = std::uint8_t(std::min(13, std::atoi(n.c_str() + 2)));
            } else if (n.size() == 3 && n[0] == '_' && n[1] == 'q' && n[2] >= 'a' && n[2] <= 'h') {
                slot.kind = MilkShaders::Slot::Q;
                slot.index = std::uint8_t(n[2] - 'a');
            } else if (n.compare(0, 4, "rot_") == 0) {
                slot.kind = MilkShaders::Slot::Rot;
                for (std::uint8_t k = 0; k < 24; ++k)
                    if (n == kRot[k]) slot.index = k;
            } else if (n.compare(0, 8, "texsize_") == 0) {
                const std::string name = lowerCase(n.substr(8));
                std::string base = name;
                if (base.size() > 3 && base[2] == '_') base = base.substr(3);
                slot.value = {0, 0, 0, 0};
                if (base == "main") {
                    slot.value = sizeOf(feed_[0]);
                } else if (base == "blur1" || base == "blur2" || base == "blur3") {
                    slot.value = sizeOf(blurTex_[(base[4] - '1') * 2 + 1]);
                } else if (milk::noiseSpec(base).size > 0) {
                    const float n2 = float(milk::noiseSpec(base).size);
                    slot.value = {n2, n2, 1.0f / n2, 1.0f / n2};
                } else {
                    for (std::size_t i = 0; i < st.textures.size(); ++i) {
                        const std::string& b = st.textures[i].baseName;
                        if ((b == base || b.substr(0, 6) == base) && st.own[i]) slot.value = sizeOf(st.own[i]);
                    }
                }
            } else {
                continue;
            }
            st.slots.push_back(slot);
        }
    };
    build(warp, sh->warp_, "warp", fmt);
    build(comp, sh->comp_, "composite", MTL::PixelFormatBGRA8Unorm);
    return sh;
}

void MilkPipeline::clear(MTL::CommandBuffer* cmd) {
    for (auto* t : feed_) pass(cmd, t, MTL::LoadActionClear, "milk clear")->endEncoding();
    clearBlurs(cmd);
}

// The blur images start black, as MilkDrop's do: the first frame's shaders read them before any blur pass ran
// (new Metal textures hold whatever was in that memory).
void MilkPipeline::clearBlurs(MTL::CommandBuffer* cmd) {
    for (auto* t : blurTex_) if (t) pass(cmd, t, MTL::LoadActionClear, "milk clear blur")->endEncoding();
    blursCleared_ = true;
}

void MilkPipeline::mixIn(MTL::CommandBuffer* cmd, MTL::Texture* image, float weight) {
    if (!image || !(weight > 0.0f)) return;
    if (weight >= 1.0f) {
        seed(cmd, image);
        return;
    }
    MTL::RenderCommandEncoder* enc = pass(cmd, feed_[cur_], MTL::LoadActionLoad, "milk mix in");
    enc->setRenderPipelineState(mixInPso_);
    enc->setFragmentTexture(image, 0);
    enc->setFragmentBytes(&weight, sizeof(weight), 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    enc->endEncoding();
}

void MilkPipeline::paintBody(MTL::CommandBuffer* cmd, const BodyPaint& b, const std::array<float, 3>& color) {
    paintBodyInto(cmd, feed_[cur_], b, color);
}

void MilkPipeline::paintBodyInto(MTL::CommandBuffer* cmd, MTL::Texture* target, const BodyPaint& b,
                                 const std::array<float, 3>& color) {
    const bool burn = b.mask && b.mode > 0 && b.amount > 0;
    const int segs = std::clamp(b.segments, 0, BodyPaint::kMaxSegments);
    if ((!burn && segs == 0) || !bodyPso_) return;
    struct {
        float scale[2], offset[2];
        int32_t mirror, mode;
        float amount, aspect;
        float texel[2];
        float aa;
        int32_t segments;
        float color[4];
        float seg[8][4];
    } u{};
    u.scale[0] = b.scale[0];
    u.scale[1] = b.scale[1];
    u.offset[0] = b.offset[0];
    u.offset[1] = b.offset[1];
    u.mirror = b.mirror ? 1 : 0;
    u.mode = burn ? b.mode : 0;
    u.amount = b.amount;
    u.aspect = b.aspect > 0 ? b.aspect : float(width_) / float(height_);
    if (b.mask) {
        u.texel[0] = 1.0f / float(b.mask->width());
        u.texel[1] = 1.0f / float(b.mask->height());
    }
    u.aa = 1.0f / float(height_);
    u.segments = segs;
    u.color[0] = color[0];
    u.color[1] = color[1];
    u.color[2] = color[2];
    u.color[3] = 1.0f;
    for (int i = 0; i < segs; ++i) {
        const auto& g = b.seg[std::size_t(i)];
        u.seg[2 * i][0] = g[0] * u.aspect;
        u.seg[2 * i][1] = g[1];
        u.seg[2 * i][2] = g[2] * u.aspect;
        u.seg[2 * i][3] = g[3];
        u.seg[2 * i + 1][0] = g[4];
        u.seg[2 * i + 1][1] = g[5];
    }
    MTL::RenderCommandEncoder* enc = pass(cmd, target, MTL::LoadActionLoad, "milk body");
    enc->setRenderPipelineState(bodyPso_);
    enc->setFragmentTexture(b.mask ? b.mask : blank_, 0);
    enc->setFragmentTexture(b.prevMask ? b.prevMask : (b.mask ? b.mask : blank_), 1);
    enc->setFragmentBytes(&u, sizeof(u), 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    enc->endEncoding();
}

void MilkPipeline::seed(MTL::CommandBuffer* cmd, MTL::Texture* image) {
    if (!image) return;
    MTL::RenderCommandEncoder* enc = pass(cmd, feed_[cur_], MTL::LoadActionDontCare, "milk seed");
    enc->setRenderPipelineState(copyPso_);
    enc->setFragmentTexture(image, 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    enc->endEncoding();
}

void MilkPipeline::bindStage(MTL::RenderCommandEncoder* enc, const MilkShaders::Stage& st, const Values& v,
                             MTL::Texture* main, int wrap) const {
    for (std::size_t i = 0; i < st.textures.size(); ++i) {
        const milk::ShaderTexture& t = st.textures[i];
        MTL::Texture* tex = blank_;
        switch (t.source) {
            case milk::ShaderTexture::Source::Main: tex = main; break;
            case milk::ShaderTexture::Source::Blur1: tex = blurTex_[1]; break;
            case milk::ShaderTexture::Source::Blur2: tex = blurTex_[3]; break;
            case milk::ShaderTexture::Source::Blur3: tex = blurTex_[5]; break;
            case milk::ShaderTexture::Source::Noise:
                for (int k = 0; k < 6; ++k)
                    if (t.baseName == kNoiseNames[k]) tex = noise_[k];
                break;
            default:
                if (st.own[i]) tex = st.own[i];
                break;
        }
        // A 2D texture where the shader wants a volume (or the reverse) would be a Metal error: use noise instead.
        if (t.volume != (tex->textureType() == MTL::TextureType3D)) tex = t.volume ? noise_[4] : blank_;
        enc->setFragmentTexture(tex, NS::UInteger(t.index));
        if (t.runtimeSampler) {
            const bool clamp = options_.projectMWarpWrap && wrap >= 0 && !t.point ? wrap == 0 : t.clamp;
            enc->setFragmentSamplerState(samplers_[(t.point ? 2 : 0) + (clamp ? 1 : 0)], NS::UInteger(t.index));
        }
    }
    if (st.uniformBytes == 0) return;
    alignas(16) std::uint8_t bytes[4096] = {};
    const std::uint32_t total = std::min<std::uint32_t>(st.uniformBytes, sizeof bytes);
    for (const MilkShaders::Slot& s : st.slots) {
        const float* src = nullptr;
        std::uint32_t n = 16;
        switch (s.kind) {
            case MilkShaders::Slot::RandFrame: src = v.randFrame; break;
            case MilkShaders::Slot::RandPreset: src = v.randPreset; break;
            case MilkShaders::Slot::C: src = v.c[s.index]; break;
            case MilkShaders::Slot::Q: src = v.q[s.index]; break;
            case MilkShaders::Slot::Rot: src = v.rot[s.index]; n = 48; break;
            case MilkShaders::Slot::Const: src = s.value.data(); break;
        }
        n = std::min(n, s.size);
        if (s.offset + n <= total) std::memcpy(bytes + s.offset, src, n);
    }
    enc->setFragmentBytes(bytes, total, 0);
}

void MilkPipeline::blur(MTL::CommandBuffer* cmd, MTL::Texture* src, const Values& v, float edgeDarken, int level) {
    // v.c[5], v.c[6], v.c[13] hold the safe ranges: min/max per level.
    const float mn[3] = {v.c[5][1], v.c[5][3], v.c[6][1]};
    const float mx[3] = {v.c[5][1] + v.c[5][0], v.c[5][3] + v.c[5][2], v.c[6][1] + v.c[6][0]};
    float scale[3], bias[3];
    // A flat range (Options::flatCloseBlur) divides by zero, as in MilkDrop: a huge scale (stored values 0 or 1),
    // and the shaders read the level back as the range's one value.
    auto nz = [](float d) { return std::fabs(d) < 1e-6f ? 1e-6f : d; };
    scale[0] = 1.0f / nz(mx[0] - mn[0]);
    bias[0] = -mn[0] * scale[0];
    for (int i = 1; i < 3; ++i) {
        const float lo = (mn[i] - mn[i - 1]) / nz(mx[i - 1] - mn[i - 1]);
        const float hi = (mx[i] - mn[i - 1]) / nz(mx[i - 1] - mn[i - 1]);
        scale[i] = 1.0f / nz(hi - lo);
        bias[i] = -lo * scale[i];
    }
    const float w[8] = {4.0f, 3.8f, 3.5f, 2.9f, 1.9f, 1.2f, 0.7f, 0.3f};
    for (int p = 0; p < level * 2; ++p) {
        MTL::Texture* in = p == 0 ? src : blurTex_[p - 1];
        MTL::Texture* out = blurTex_[p];
        BlurU u{};
        u.src[0] = float(in->width());
        u.src[1] = float(in->height());
        u.src[2] = 1.0f / u.src[0];
        u.src[3] = 1.0f / u.src[1];
        if (p % 2 == 0) {
            const float w1 = w[0] + w[1], w2 = w[2] + w[3], w3 = w[4] + w[5], w4 = w[6] + w[7];
            u.w[0] = w1; u.w[1] = w2; u.w[2] = w3; u.w[3] = w4;
            u.d[0] = 0 + 2 * w[1] / w1;
            u.d[1] = 2 + 2 * w[3] / w2;
            u.d[2] = 4 + 2 * w[5] / w3;
            u.d[3] = 6 + 2 * w[7] / w4;
            u.k[0] = scale[p / 2];
            u.k[1] = bias[p / 2];
            u.k[2] = 0.5f / (w1 + w2 + w3 + w4);
        } else {
            const float w1 = w[0] + w[1] + w[2] + w[3], w2 = w[4] + w[5] + w[6] + w[7];
            u.w[0] = w1;
            u.w[1] = w2;
            u.w[2] = 0 + 2 * ((w[2] + w[3]) / w1);
            u.w[3] = 2 + 2 * ((w[6] + w[7]) / w2);
            u.k[0] = 1.0f / ((w1 + w2) * 2);
            u.k[1] = p == 1 ? 1.0f - edgeDarken : 1.0f;
            u.k[2] = p == 1 ? edgeDarken : 0.0f;
            u.k[3] = 5.0f;
        }
        MTL::RenderCommandEncoder* enc = pass(cmd, out, MTL::LoadActionDontCare, "milk blur");
        enc->setRenderPipelineState(blurPso_[p % 2]);
        enc->setFragmentTexture(in, 0);
        enc->setFragmentBytes(&u, sizeof u, 0);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        enc->endEncoding();
    }
}

void MilkPipeline::uploadNoise(int i) {
    const milk::NoiseSpec spec = milk::noiseSpec(kNoiseNames[i]);
    const std::vector<std::uint8_t> px =
        milk::makeNoise(spec, milk::noiseSeed(spec, noiseBase_), options_.projectMNoiseVolume);
    const NS::UInteger row = NS::UInteger(spec.size) * 4;
    noise_[i]->replaceRegion(
        MTL::Region(0, 0, 0, NS::UInteger(spec.size), NS::UInteger(spec.size), spec.volume ? NS::UInteger(spec.size) : 1),
        0, 0, px.data(), row, row * NS::UInteger(spec.size));
}

void MilkPipeline::setOptions(const Options& o) {
    const bool volumeChanged = o.projectMNoiseVolume != options_.projectMNoiseVolume;
    options_ = o;
    if (volumeChanged) uploadNoise(5);  // noisevol_hq, the one projectM smooths differently
}

void MilkPipeline::encode(MTL::CommandBuffer* cmd, const milk::FrameOut& f, MTL::Texture* output,
                          const MilkShaders* shaders, const BodyPaint* body, const std::array<float, 3>& bodyColor) {
    if (!blursCleared_) clearBlurs(cmd);
    MTL::Buffer* ring = ring_[slot_];
    slot_ = (slot_ + 1) % 3;
    auto* base = static_cast<std::uint8_t*>(ring->contents());
    NS::UInteger used = 0;
    // Copies `bytes` into the ring; returns its offset, or -1 when it does not fit.
    auto put = [&](const void* data, std::size_t bytes) -> long {
        used = (used + 15) & ~NS::UInteger(15);
        if (used + bytes > kRingBytes) return -1;
        std::memcpy(base + used, data, bytes);
        const long off = long(used);
        used += bytes;
        return off;
    };
    std::uint32_t texWrap = 1;  // textured shapes: repeat (set below, once the warp's edge mode is known)
    auto drawList = [&](MTL::RenderCommandEncoder* enc, const milk::DrawList& dl, MTL::Texture* tex) {
        if (dl.calls.empty()) return;
        const long off = put(dl.verts.data(), dl.verts.size() * sizeof(milk::DrawVertex));
        if (off < 0) return;
        enc->setVertexBuffer(ring, NS::UInteger(off), 0);
        enc->setFragmentTexture(tex, 0);
        enc->setFragmentSamplerState(samplers_[texWrap != 0 ? 0 : 1], 0);
        for (const milk::DrawCall& c : dl.calls) {
            enc->setRenderPipelineState(drawPso_[c.blend == milk::Blend::Additive ? 1 : 0][c.textured ? 1 : 0]);
            enc->setVertexBytes(&c.pointSize, sizeof c.pointSize, 1);
            enc->drawPrimitives(primType(c.prim), NS::UInteger(c.first), NS::UInteger(c.count));
        }
    };
    static_assert(sizeof(milk::DrawVertex) == 32, "milk_draw_vs reads 8 floats a vertex");

    const bool warpShader = shaders && shaders->hasWarp();
    const bool compShader = shaders && shaders->hasComp();
    const int blurLevel = shaders ? shaders->blurLevel() : 0;

    // The shaders' uniform values for this frame.
    Values v;
    if (shaders) {
        float ax = 1, ay = 1;
        aspectOf(width_, height_, ax, ay);
        const float t = f.time;
        const float tw = t - float(int(t / 10000.0f)) * 10000.0f;
        auto set = [&](int i, float a, float b, float c, float d) {
            v.c[i][0] = a; v.c[i][1] = b; v.c[i][2] = c; v.c[i][3] = d;
        };
        std::array<float, 3> mn{}, mx{};
        safeBlurRange(f, mn, mx, options_.flatCloseBlur);
        set(0, ax, ay, 1.0f / ax, 1.0f / ay);
        set(2, tw, f.fps, f.frame, f.progress);
        set(3, f.audio[0], f.audio[1], f.audio[2], f.audio[3]);
        set(4, f.audio[4], f.audio[5], f.audio[6], f.audio[7]);
        set(5, mx[0] - mn[0], mn[0], mx[1] - mn[1], mn[1]);
        set(6, mx[2] - mn[2], mn[2], mn[0], mx[0]);
        set(7, float(width_), float(height_), 1.0f / float(width_), 1.0f / float(height_));
        set(8, 0.5f + 0.5f * std::cos(t * 0.329f + 1.2f), 0.5f + 0.5f * std::cos(t * 1.293f + 3.9f),
            0.5f + 0.5f * std::cos(t * 5.070f + 2.5f), 0.5f + 0.5f * std::cos(t * 20.051f + 5.4f));
        set(9, 0.5f + 0.5f * std::sin(t * 0.329f + 1.2f), 0.5f + 0.5f * std::sin(t * 1.293f + 3.9f),
            0.5f + 0.5f * std::sin(t * 5.070f + 2.5f), 0.5f + 0.5f * std::sin(t * 20.051f + 5.4f));
        set(10, 0.5f + 0.5f * std::cos(t * 0.0050f + 2.7f), 0.5f + 0.5f * std::cos(t * 0.0085f + 5.3f),
            0.5f + 0.5f * std::cos(t * 0.0133f + 4.5f), 0.5f + 0.5f * std::cos(t * 0.0217f + 3.8f));
        set(11, 0.5f + 0.5f * std::sin(t * 0.0050f + 2.7f), 0.5f + 0.5f * std::sin(t * 0.0085f + 5.3f),
            0.5f + 0.5f * std::sin(t * 0.0133f + 4.5f), 0.5f + 0.5f * std::sin(t * 0.0217f + 3.8f));
        const float mipX = std::log2(float(width_)), mipY = std::log2(float(height_));
        set(12, mipX, mipY, 0.5f * (mipX + mipY), 0);
        set(13, mn[1], mx[1], mn[2], mx[2]);
        for (int i = 0; i < 32; ++i) v.q[i / 4][i % 4] = float(f.q[std::size_t(i)]);
        for (int i = 0; i < 4; ++i) {
            v.randFrame[i] = frand(rng_);
            v.randPreset[i] = shaders->randPreset_[std::size_t(i)];
        }
        auto store = [&](int i, const Mat4& m) {
            for (std::size_t c = 0; c < 3; ++c)
                for (std::size_t r = 0; r < 4; ++r) v.rot[i][c * 4 + r] = m[c][r];
        };
        for (std::size_t i = 0; i < 20; ++i) {
            std::array<float, 3> a{};
            for (std::size_t k = 0; k < 3; ++k) a[k] = shaders->rotCenter_[i][k] + shaders->rotSpeed_[i][k] * t;
            store(int(i), rotMatrix(a, shaders->rotShift_[i]));
        }
        for (int i = 20; i < 24; ++i) {
            const std::array<float, 3> a{frand(rng_) * 6.28f, frand(rng_) * 6.28f, frand(rng_) * 6.28f};
            const std::array<float, 3> sh{frand(rng_), frand(rng_), frand(rng_)};
            store(i, rotMatrix(a, sh));
        }
        if (compare_) {
            namespace cmp = milk::compare;
            const std::uint64_t n0 = frameCount_ * cmp::kFrameDraws;
            auto at = [&](std::uint64_t k) { return cmp::frand(compareSeed_, cmp::FrameValues, n0 + k); };
            for (int i = 0; i < 4; ++i) v.randFrame[i] = at(std::uint64_t(i));
            for (int i = 20; i < 24; ++i) {
                const std::uint64_t b = 4 + 6 * std::uint64_t(i - 20);
                const std::array<float, 3> a{at(b) * 6.28f, at(b + 1) * 6.28f, at(b + 2) * 6.28f};
                const std::array<float, 3> sh{at(b + 3), at(b + 4), at(b + 5)};
                store(i, rotMatrix(a, sh));
            }
        }
        ++frameCount_;
    }

    MTL::Texture* prev = feed_[cur_];
    const bool wrapOn = options_.projectMWarpWrap ? f.wrapLoose : f.wrap;
    MTL::Texture* next = feed_[1 - cur_];
    // MilkDrop's textured shapes and video echo sample with texture stage 0's edge mode as the warp left it: the
    // fixed warp's (wrap), or a warp shader's first sampler's. projectM: shapes repeat, the echo clamps.
    bool stage0Wrap = wrapOn;
    if (warpShader) {
        stage0Wrap = false;
        for (const milk::ShaderTexture& t : shaders->warp_.textures)
            if (t.index == 0) stage0Wrap = !(options_.projectMWarpWrap && !t.point ? !wrapOn : t.clamp);
    }
    texWrap = options_.projectMEdges || stage0Wrap ? 1u : 0u;
    const bool echoWrap = !options_.projectMEdges && stage0Wrap;

    // 1. motion vectors into the previous image
    if (!f.preWarp.calls.empty()) {
        MTL::RenderCommandEncoder* enc = pass(cmd, prev, MTL::LoadActionLoad, "milk motion vectors");
        drawList(enc, f.preWarp, prev);
        enc->endEncoding();
    }

    // 2. warp (the mesh as a triangle list)
    MTL::RenderCommandEncoder* enc = pass(cmd, next, MTL::LoadActionClear, "milk warp + draws");
    const int mx = f.meshX, my = f.meshY;
    const std::size_t nv = std::size_t(mx + 1) * std::size_t(my + 1);
    if (mx > 0 && my > 0 && f.warpUV.size() >= nv * 2 && f.warpPos.size() >= nv * 2) {
        used = (used + 15) & ~NS::UInteger(15);
        const std::size_t perVertex = warpShader ? sizeof(ShV) : 4 * sizeof(float);
        const std::size_t bytes = std::size_t(mx) * std::size_t(my) * 6 * perVertex;
        const bool radAng = f.warpRadAng.size() >= nv * 2;
        if (used + bytes <= kRingBytes) {
            auto* out = reinterpret_cast<float*>(base + used);
            const NS::UInteger off = used;
            used += bytes;
            // MilkDrop draws the lower half of the mesh first with ang -pi along the left half of the middle row
            // (the seam where atan2 wraps), then the upper half with +pi (FrameOut::warpRadAng holds +pi).
            const bool md = f.milkdropMesh;
            const int seamRow = my - my / 2;
            bool lowerHalf = false;
            auto vtx = [&](int i, int j) {
                const std::size_t k = (std::size_t(j) * std::size_t(mx + 1) + std::size_t(i)) * 2;
                if (warpShader) {
                    const bool seam = md && lowerHalf && j == seamRow && i < mx / 2;
                    *out++ = f.warpPos[k];
                    *out++ = -f.warpPos[k + 1];  // clip y up
                    *out++ = radAng ? f.warpRadAng[k] : 0.0f;
                    *out++ = seam ? -kPiF : radAng ? f.warpRadAng[k + 1] : 0.0f;
                    *out++ = f.warpUV[k];
                    *out++ = f.warpUV[k + 1];
                    *out++ = f.warpPos[k] * 0.5f + 0.5f;  // uv_orig
                    *out++ = f.warpPos[k + 1] * 0.5f + 0.5f;
                } else {
                    *out++ = f.warpPos[k];
                    *out++ = f.warpPos[k + 1];
                    *out++ = f.warpUV[k];
                    *out++ = f.warpUV[k + 1];
                }
            };
            for (int j = 0; j < my; ++j) {
                lowerHalf = j >= seamRow;
                for (int i = 0; i < mx; ++i) {
                    if (md) {  // MilkDrop: each cell split from its top-left to its bottom-right corner
                        vtx(i, j);
                        vtx(i + 1, j);
                        vtx(i + 1, j + 1);
                        vtx(i, j);
                        vtx(i + 1, j + 1);
                        vtx(i, j + 1);
                    } else {
                        vtx(i, j);
                        vtx(i + 1, j);
                        vtx(i, j + 1);
                        vtx(i + 1, j);
                        vtx(i + 1, j + 1);
                        vtx(i, j + 1);
                    }
                }
            }
            if (warpShader) {
                ShU su{};
                su.color[0] = su.color[1] = su.color[2] = f.warpShaderColor;
                su.color[3] = 1.0f;
                enc->setRenderPipelineState(shaders->warp_.pso);
                enc->setVertexBuffer(ring, off, 0);
                enc->setVertexBytes(&su, sizeof su, 1);
                bindStage(enc, shaders->warp_, v, prev, wrapOn ? 1 : 0);
            } else {
                const WarpU wu{f.decay, wrapOn ? 1u : 0u};
                enc->setRenderPipelineState(warpPso_);
                enc->setVertexBuffer(ring, off, 0);
                enc->setFragmentTexture(prev, 0);
                enc->setFragmentBytes(&wu, sizeof wu, 0);
            }
            enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(mx * my * 6));
        }
    }
    // 3. blur levels for the shaders, from the PREVIOUS image (with its motion vectors), once the warp has read the
    //    old levels: MilkDrop's order ("blur passes vs0 -> blur123", milkdropfs.cpp), and projectM's. The warp shader
    //    thus sees blur levels one frame older than sampler_main, which presets' feedback is tuned on.
    if (blurLevel > 0) {
        enc->endEncoding();
        blur(cmd, prev, v, f.blur1EdgeDarken, std::min(blurLevel, 3));
        enc = pass(cmd, next, MTL::LoadActionLoad, "milk draws");
    }
    // 4. shapes, waves, darken center, borders
    drawList(enc, f.draws, prev);
    enc->endEncoding();
    // The tracked body after this frame's warp (as G-Force burns it after its step): the composite shows it where the
    // camera has it, and the next frames' warps carry it away.
    if (body) paintBodyInto(cmd, next, *body, bodyColor);
    cur_ = 1 - cur_;

    // 5. composite
    if (!output) return;
    if (compShader) {
        ShU su{};
        for (std::size_t i = 0; i < 4; ++i) {
            for (std::size_t k = 0; k < 3; ++k) su.hue[i][k] = f.comp.hue[i][k];
            su.hue[i][3] = 1.0f;
        }
        su.useHue = 1;
        if (options_.halfTexelComposite) {
            su.shift[0] = 0.5f / float(width_);
            su.shift[1] = 0.5f / float(height_);  // half a pixel right and down (measured against projectM)
        }
        MTL::RenderCommandEncoder* c = pass(cmd, output, MTL::LoadActionClear, "milk composite (preset shader)");
        c->setRenderPipelineState(shaders->comp_.pso);
        c->setVertexBuffer(compGrid_, 0, 0);
        c->setVertexBytes(&su, sizeof su, 1);
        bindStage(c, shaders->comp_, v, next, -1);
        c->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(compGridVerts_));
        c->endEncoding();
        return;
    }
    CompU cu{};
    cu.a[0] = f.comp.gamma;
    cu.a[1] = f.comp.echoZoom;
    cu.a[2] = f.comp.echoAlpha;
    cu.a[3] = float(f.comp.echoOrient);
    cu.f[0] = f.comp.brighten;
    cu.f[1] = f.comp.darken;
    cu.f[2] = f.comp.solarize;
    cu.f[3] = f.comp.invert;
    for (int i = 0; i < 4; ++i) {
        for (int k = 0; k < 3; ++k)
            cu.shade[i][k] = options_.fullHueShade ? f.comp.hue[std::size_t(i)][std::size_t(k)]
                                                   : f.comp.shade[std::size_t(i)][std::size_t(k)];
        cu.shade[i][3] = 1.0f;
    }
    // projectM (as MilkDrop for Direct3D 9) draws this quad one pixel larger than the screen, so the picture samples
    // a little inward: u * (1 - 1/W) + 0.5/W, roughly (measured against projectM).
    cu.shift[2] = cu.shift[3] = 1.0f;
    if (options_.halfTexelComposite) {
        const float kx = 1.0f / (1.0f + 1.0f / float(width_)), ky = 1.0f / (1.0f + 1.0f / float(height_));
        cu.shift[0] = 0.5f * (1.0f - kx);
        cu.shift[1] = 0.5f * (1.0f - ky);
        cu.shift[2] = kx;
        cu.shift[3] = ky;
    }
    MTL::RenderCommandEncoder* c = pass(cmd, output, MTL::LoadActionDontCare, "milk composite");
    c->setRenderPipelineState(compPso_);
    c->setFragmentTexture(next, 0);
    c->setFragmentBytes(&cu, sizeof cu, 0);
    c->setFragmentSamplerState(samplers_[echoWrap ? 0 : 1], 0);
    c->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    c->endEncoding();
}

}  // namespace reforce::render
