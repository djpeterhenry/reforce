#include "render/KaleidoPipeline.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "render/GpuPoison.hpp"
#include "render/ShaderCompiler.hpp"

namespace reforce::render {
namespace {

namespace ka = engine::kaleido;

// The per-frame uniforms (the layout of KU in the shader).
struct KU {
    float size[2];
    float H, s;  // s: H / 1080
    float amount, angle, zoom, lod;
    float center[2];
    float sizePx, bend;
    float disp, seam, sparkle, flare;
    float burst, pump, build, beat;
    int32_t line16, kind, mirrors, segs;
    int32_t cut, opaque;
    float pad0, pad1;
    float gem[4];  // the stone's filter (linear rgb) and how strongly it colors (w)
};
static_assert(sizeof(KU) == 128, "KU must match the shader");

constexpr const char* kShaders = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct FullOut { float4 position [[position]]; };
vertex FullOut ka_full_vs(uint vid [[vertex_id]]) {
    const float2 p = float2((vid << 1) & 2, vid & 2);
    FullOut o;
    o.position = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    return o;
}

struct KU {
    float2 size; float H; float s;
    float amount; float angle; float zoom; float lod;
    float2 center; float sizePx; float bend;
    float disp; float seam; float sparkle; float flare;
    float burst; float pump; float build; float beat;
    int line16; int kind; int mirrors; int segs;
    int cut; int opaque; float pad0; float pad1;
    float4 gem;
};

static float2 rot2(float2 v, float a) {
    const float c = cos(a), s = sin(a);
    return float2(c * v.x - s * v.y, s * v.x + c * v.y);
}
static uint ka_hash(uint x) {
    x ^= x >> 16u; x *= 0x7feb352du; x ^= x >> 15u; x *= 0x846ca68bu; x ^= x >> 16u;
    return x;
}
static float ka_rand(uint a, uint b) { return float(ka_hash(a * 0x9E3779B1u ^ b * 0x85EBCA77u ^ 0x2545F491u) >> 8u) / 16777216.0f; }

// The copy at a point given in frame heights from the frame's middle (y down); past the edges it is mirrored.
static float4 seeAt(texture2d<float> t, constant KU& U, float2 p) {
    constexpr sampler mir(filter::linear, mip_filter::linear, address::mirrored_repeat);
    return t.sample(mir, (U.size * 0.5f + p * U.H) / U.size, level(U.lod));
}
static float3 lin(float3 c) { return pow(max(c, 0.0f), 2.2f); }
static float3 enc(float3 c) { return pow(saturate(c), 1.0f / 2.2f); }

// Left (> 0) or right (< 0) of the line a -> b.
static float sideOf(float2 p, float2 a, float2 b) {
    const float2 d = b - a, q = p - a;
    return d.x * q.y - d.y * q.x;
}
static float segDist(float2 p, float2 a, float2 b) {
    const float2 d = b - a;
    const float h = saturate(dot(p - a, d) / max(dot(d, d), 1e-9f));
    return length(p - a - d * h);
}

// ---- the mirror kaleidoscope
fragment float4 ka_mirror_fs(FullOut in [[stage_in]], constant KU& U [[buffer(0)]], texture2d<float> frame [[texture(0)]]) {
    const float2 d = (in.position.xy - U.size * 0.5f) / U.H;  // frame heights from the middle, y down
    const float e = U.amount;
    // The disc (an eyepiece): outside it the frame stays as it is.
    float rimT = 0.0f, cov = 1.0f;
    if (U.sizePx > 0.0f) {
        const float rpx = length(d) * U.H;
        const float R = U.sizePx, rim = max(3.0f * U.s, 0.045f * R);
        if (rpx > R + rim + 1.0f) discard_fragment();
        cov = saturate(R - rpx + 0.5f);
        rimT = saturate(rpx - R + 0.5f) * saturate(R + rim - rpx + 0.5f);
    }
    const float A = U.angle;
    const float2 q = rot2(d, -0.3f * A);  // the mirrors turn slowly, the picture under them faster
    float2 f, g = float2(0.0f);
    float seamD, order;
    if (U.mirrors == 3) {
        // The triangle tube: the nearest point of the triangle lattice (spacing L sqrt 3), then the equilateral
        // triangle (side L) folded about the three mirrors through it.
        const float L = 0.42f, S = L * 1.7320508f, h = S * 0.8660254f;
        const float j = q.y / h, i = (q.x - j * S * 0.5f) / S;
        float2 best = float2(0.0f);
        float bd = 1e9f;
        for (int dj = 0; dj < 2; ++dj)
            for (int di = 0; di < 2; ++di) {
                const float ii = floor(i) + float(di), jj = floor(j) + float(dj);
                const float2 c = float2(ii * S + jj * S * 0.5f, jj * h);
                const float dd = length_squared(q - c);
                if (dd < bd) { bd = dd; best = c; }
            }
        const float2 l = q - best;
        const float third = 2.0943951f;
        float a = atan2(l.y, l.x) - 0.5235988f;
        a -= third * floor(a / third);
        if (a > 1.0471976f) a = third - a;
        f = length(l) * float2(cos(a), sin(a));
        seamD = min(min(f.y, abs(f.x * 0.8660254f - f.y * 0.5f)), S * 0.5f - dot(f, float2(0.8660254f, 0.5f)));
        g = float2(L * 0.5f, L * 0.2886751f);
        order = min(length(best) / S * 1.5f, 6.0f);
    } else {
        // Two mirrors: Segs wedge pairs round the middle.
        const float w = M_PI_F / float(U.segs);
        const float r = length(q);
        float a = atan2(q.y, q.x);
        float a2 = a - 2.0f * w * floor(a / (2.0f * w));
        const float n = floor(a / w);  // which piece (for the mirrors' darkening)
        if (a2 > w) a2 = 2.0f * w - a2;
        f = r * float2(cos(a2), sin(a2));
        seamD = r * sin(min(a2, w - a2));
        const float k = fmod(n + 2.0f * float(U.segs) * 64.0f, 2.0f * float(U.segs));
        order = min(k, 2.0f * float(U.segs) - k);
    }
    // Where the piece looks: the copy round the drifting middle, turned, at the copies' size. The fade moves each
    // pixel's view from where it is to there.
    const float2 src = U.center + rot2(f - g, A) / U.zoom;
    const float4 seen = seeAt(frame, U, mix(d, src, e));
    float3 col = lin(seen.rgb);
    // Each reflection loses a little (silvered mirrors), the seams where the mirrors meet show faintly.
    col *= mix(1.0f, pow(0.965f, order * U.seam), e);
    const float spx = seamD * U.H;
    col *= 1.0f - 0.3f * U.seam * e * exp(-(spx * spx) / (1.4f * U.s * U.s));
    // A drop's flare: the seams light up, the middle glows.
    col += (U.flare * e * U.seam) * (0.9f * exp(-spx / (5.0f * U.s)) + 0.25f * exp(-spx / (40.0f * U.s))) *
           float3(1.0f, 0.92f, 0.85f);
    // The eyepiece's rim: a dark tube with a faint highlight.
    if (U.sizePx > 0.0f) {
        const float rpx = length(d) * U.H;
        const float t = saturate((rpx - U.sizePx) / max(3.0f * U.s, 0.045f * U.sizePx));
        const float3 tube = float3(0.015f) + float3(0.12f) * exp(-pow((t - 0.3f) / 0.18f, 2.0f)) * saturate(-d.y * 2.0f + 0.6f);
        constexpr sampler px(filter::linear);
        const float3 under = lin(frame.sample(px, in.position.xy / U.size, level(0.0f)).rgb);
        col = mix(under, col, cov);
        col = mix(col, tube, rimT * e);
    }
    return float4(enc(col), U.opaque != 0 ? 1.0f : seen.a);
}

// ---- the gem: a round brilliant from above (Cut sectors; stone units: the girdle's radius 1)
static float3 spectral(float x) {  // a rainbow, 0..1
    return saturate(float3(1.5f - abs(4.0f * x - 1.0f), 1.5f - abs(4.0f * x - 2.0f), 1.5f - abs(4.0f * x - 3.0f)));
}

fragment float4 ka_gem_fs(FullOut in [[stage_in]], constant KU& U [[buffer(0)]], texture2d<float> frame [[texture(0)]]) {
    const float2 dpx = in.position.xy - U.size * 0.5f;
    const float2 d = dpx / U.H;
    const float e = U.amount;
    const bool disc = U.sizePx > 0.0f;
    const float R = disc ? U.sizePx : 1.06f * length(U.size * 0.5f);  // the girdle's radius (px)
    const float stoneA = 0.35f * U.angle;
    const float2 u = rot2(dpx, -stoneA) / R;
    const float r = length(u);
    // Outside the stone: the frame, with a soft shadow round the girdle.
    if (r > 1.0f + 1.5f / R) {
        if (!disc || r > 1.25f) discard_fragment();
        constexpr sampler px(filter::linear);
        const float4 under = frame.sample(px, in.position.xy / U.size, level(0.0f));
        const float sh = exp(-(r - 1.0f) * R / (0.05f * R + 6.0f * U.s));
        return float4(under.rgb * (1.0f - 0.45f * sh * e), U.opaque != 0 ? max(under.a, sh * e) : under.a);
    }
    const float w = 2.0f * M_PI_F / float(U.cut);
    const float a = atan2(u.y, u.x);
    const float k = floor(a / w + 0.5f);
    const float phi = a - k * w;
    const float side = phi >= 0.0f ? 1.0f : -1.0f;
    const float c2 = cos(0.5f * w), s2 = sin(0.5f * w);
    const float2 p = r * float2(cos(abs(phi)), sin(abs(phi)));  // the half sector (y >= 0)
    const float Tv = 0.56f, rs = 0.80f, rP = 0.78f;
    const float2 V = float2(Tv, 0.0f), M = Tv * c2 * float2(c2, s2), As = rs * float2(c2, s2), G = float2(1.0f, 0.0f),
                 E = float2(c2, s2), P = rP * float2(c2, s2);
    // The crown's facet: 0 the table, 1 a star, 2 a kite, 3 an upper girdle facet; its middle's angle and tilt.
    int ct;
    float th, tilt;
    if (sideOf(p, V, M) > 0.0f) { ct = 0; th = 0.0f; tilt = 0.0f; }
    else if (sideOf(p, V, As) > 0.0f) { ct = 1; th = 0.5f * w; tilt = 0.26f; }
    else if (sideOf(p, As, G) < 0.0f) { ct = 2; th = 0.0f; tilt = 0.59f; }
    else { ct = 3; th = 0.3f * w; tilt = 0.73f; }
    const float thC = k * w + side * th;
    // The pavilion's facet under it: 0 a main facet (the wedge as it is), 1 a lower girdle facet (mirrored again
    // about its edge).
    const bool lg = sideOf(p, P, G) > 0.0f;
    float2 f = p;
    if (lg) {
        const float2 nn = normalize(float2(-(G - P).y, (G - P).x));
        f = p - 2.0f * dot(p - P, nn) * nn;
    }
    const float thP = k * w + (lg ? side * 0.35f * w : 0.0f);
    // The view: the wedge's copy round the drifting middle (turned, at the copies' size), shifted by the crown
    // facet's tilt (Bend; a drop's burst swells it), each color a little further (Disp).
    const float2 dirC = rot2(float2(cos(thC), sin(thC)), stoneA);
    const float2 dirP = rot2(float2(cos(thP), sin(thP)), stoneA);
    const float burst = 1.0f + 1.5f * U.burst;
    const float2 dev = dirC * (0.075f * tilt * U.bend * burst) + (lg ? dirP * (0.03f * U.bend * burst) : float2(0.0f));
    const float2 src = U.center + rot2(f * (R / U.H), U.angle) / U.zoom + dev;
    const float2 view = mix(d, src, e);
    const float2 dv = (dev + dirC * 0.004f) * (0.10f * U.disp * e);
    const float4 sg = seeAt(frame, U, view);
    float3 col = lin(float3(seeAt(frame, U, view - dv).r, sg.g, seeAt(frame, U, view + dv).b));
    // The stone's color, absorbed along a path that is longer in the outer facets.
    const float path = 0.7f + 0.12f * float(ct) + (lg ? 0.35f : 0.0f);
    const float3 filt = pow(max(U.gem.rgb, float3(0.01f)), path * U.gem.w * e);
    col *= filt;
    col += U.gem.rgb * U.gem.w * 0.015f * e;  // a faint glow, so a colored stone reads over black
    // Each piece (crown facet x pavilion facet) a little brighter or darker: the stone's contrast pattern.
    const uint cid = uint(int(round(thC / (0.25f * w))) + 4 * U.cut * 8) % uint(4 * U.cut) + uint(ct) * 997u;
    const uint pid = uint(int(round(thP / (0.175f * w))) + 6 * U.cut * 8) % uint(6 * U.cut) + (lg ? 4099u : 0u);
    const uint piece = cid * 131u + pid;
    col *= mix(1.0f, 0.84f + 0.3f * ka_rand(piece, 7u), e);
    // Edges: the crown's catch the light (a fine bright line, a darker fringe, colors split near them); the
    // pavilion's show through the stone as soft dark lines.
    const float crownE = min(min(segDist(p, V, M), segDist(p, V, As)), min(segDist(p, As, G), segDist(p, As, E))) * R;
    const float pavE = min(segDist(p, P, G), r * sin(max(0.5f * w - abs(phi), 0.0f))) * R;
    const float ss = U.s * U.s;
    col *= 1.0f - 0.35f * U.seam * e * exp(-(pavE * pavE) / (4.0f * ss));
    col *= 1.0f - 0.3f * U.seam * e * exp(-(crownE * crownE) / (6.0f * ss));
    const float lineC = exp(-(crownE * crownE) / (0.8f * ss));
    const float along = fract(dot(p, float2(3.1f, 5.3f)) + 0.1f * U.beat);
    col += e * U.seam * lineC * 0.35f * float3(1.0f);
    col += e * U.disp * 0.22f * exp(-crownE / (3.0f * U.s)) * spectral(along) * (0.3f + 0.7f * U.flare);
    // Facets flash as the stone turns past three lights (screen: x right, y down, z to the viewer).
    const float3 n = float3(sin(tilt) * dirC, cos(tilt));
    const float3 Rv = float3(2.0f * n.z * n.xy, 2.0f * n.z * n.z - 1.0f);
    const float3 L1 = normalize(float3(-0.45f, -0.55f, 0.70f)), L2 = normalize(float3(0.6f, -0.2f, 0.78f)),
                 L3 = normalize(float3(0.05f, 0.7f, 0.72f));
    const float spec = pow(saturate(dot(Rv, L1)), 90.0f) * 1.1f + pow(saturate(dot(Rv, L2)), 60.0f) * 0.6f +
                       pow(saturate(dot(Rv, L3)), 70.0f) * 0.5f;
    const float3 glintCol = mix(float3(1.0f), max(U.gem.rgb, float3(0.35f)), 0.5f * U.gem.w);
    col += e * U.sparkle * spec * 0.5f * glintCol;
    // On each beat a few pieces glint (a build adds glints on the 16ths).
    const float fb = fract(U.beat);
    const float gl = (ka_rand(piece, uint(int(floor(U.beat)) & 0xffff) + 11u) < 0.07f * U.sparkle ? exp(-5.0f * fb) : 0.0f) +
                     (ka_rand(piece, uint(U.line16 & 0xffff) + 70001u) < 0.06f * U.build * U.sparkle
                          ? exp(-18.0f * fract(U.beat * 4.0f)) : 0.0f);
    col += e * gl * (0.35f * col + 0.18f * glintCol);
    // A drop's flare: the edges blaze, the stone lights up a little in its color.
    col += e * U.flare * (0.12f * glintCol + 1.2f * lineC * float3(1.0f) + 0.15f * glintCol * exp(-crownE / (8.0f * U.s)));
    // The girdle (a disc): a fine bright line and a dark outline, anti-aliased.
    float alpha = U.opaque != 0 ? 1.0f : sg.a;
    if (disc) {
        const float gpx = (1.0f - r) * R;
        col = mix(col, float3(0.02f), e * exp(-gpx * gpx / (3.0f * ss)) * 0.8f);
        col += e * float3(0.5f) * exp(-pow(gpx - 2.5f * U.s, 2.0f) / (0.8f * ss));
        const float cov = saturate(gpx + 0.5f);
        if (cov < 1.0f) {
            constexpr sampler px(filter::linear);
            const float4 under = frame.sample(px, in.position.xy / U.size, level(0.0f));
            col = mix(lin(under.rgb) * (1.0f - 0.45f * e), col, cov);
            alpha = mix(under.a, alpha, cov);
        }
    }
    return float4(enc(col), alpha);
}
)MSL";

MTL::RenderPipelineState* makePso(MTL::Device* dev, MTL::Library* lib, const char* fs, bool alpha, const char* label) {
    MTL::Function* v = loadFunction(lib, "ka_full_vs");
    MTL::Function* f = loadFunction(lib, fs);
    MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
    d->setLabel(NS::String::string(label, NS::UTF8StringEncoding));
    d->setVertexFunction(v);
    d->setFragmentFunction(f);
    auto* a = d->colorAttachments()->object(0);
    a->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
    if (!alpha) a->setWriteMask(MTL::ColorWriteMaskRed | MTL::ColorWriteMaskGreen | MTL::ColorWriteMaskBlue);
    NS::Error* e = nullptr;
    MTL::RenderPipelineState* p = dev->newRenderPipelineState(d, &e);
    d->release();
    v->release();
    f->release();
    if (!p)
        throw std::runtime_error(std::string("pipeline '") + label +
                                 "' failed: " + (e ? e->localizedDescription()->utf8String() : "?"));
    return p;
}

// The stone's filter (linear) and how strongly it colors: soft enough that the visuals still read through it.
void gemFilter(ka::Gem g, float out[4]) {
    float c[3] = {1, 1, 1}, w = 1;
    switch (g) {
        case ka::Gem::Clear: w = 0; break;
        case ka::Gem::Ruby: c[0] = 1.0f; c[1] = 0.12f; c[2] = 0.20f; break;
        case ka::Gem::Sapphire: c[0] = 0.25f; c[1] = 0.42f; c[2] = 1.0f; break;
        case ka::Gem::Emerald: c[0] = 0.22f; c[1] = 0.92f; c[2] = 0.48f; break;
        case ka::Gem::Amethyst: c[0] = 0.78f; c[1] = 0.32f; c[2] = 1.0f; break;
    }
    for (int i = 0; i < 3; ++i) out[i] = c[i];
    out[3] = w;
}

}  // namespace

KaleidoPipeline::KaleidoPipeline(MTL::Device* device, uint32_t width, uint32_t height)
    : device_(device->retain()), width_(std::max(1u, width)), height_(std::max(1u, height)) {
    MTL::Library* lib = compileLibrary(device_, kShaders, "reforce.kaleido");
    try {
        for (int k = 0; k < 2; ++k) {
            pso_[k] = makePso(device_, lib, "ka_mirror_fs", k == 1, "kaleido mirror");
            gemPso_[k] = makePso(device_, lib, "ka_gem_fs", k == 1, "kaleido gem");
        }
    } catch (...) {
        lib->release();
        throw;
    }
    lib->release();
    MTL::TextureDescriptor* td =
        MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, width_, height_, true);
    td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    td->setStorageMode(MTL::StorageModePrivate);
    copy_ = makeTexture(device_, td);
    if (!copy_) throw std::runtime_error("kaleidoscope frame copy allocation failed");
    copy_->setLabel(NS::String::string("kaleidoscope frame copy", NS::UTF8StringEncoding));
}

KaleidoPipeline::~KaleidoPipeline() {
    for (auto* p : {pso_[0], pso_[1], gemPso_[0], gemPso_[1]})
        if (p) p->release();
    if (copy_) copy_->release();
    device_->release();
}

void KaleidoPipeline::encode(MTL::CommandBuffer* cmd, MTL::Texture* output, const ka::Frame& f, const ka::Look& look,
                             bool trackAlpha) {
    if (!output || !(look.opacity > 0)) return;
    if (output->width() != width_ || output->height() != height_) return;
    auto fin = [](double v, double lo, double hi, double fb) {
        return float(std::isfinite(v) ? std::clamp(v, lo, hi) : fb);
    };
    const float W = float(width_), H = float(height_);
    {
        MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
        blit->copyFromTexture(output, 0, 0, copy_, 0, 0, 1, 1);
        blit->generateMipmaps(copy_);
        blit->endEncoding();
    }
    KU u{};
    u.size[0] = W;
    u.size[1] = H;
    u.H = H;
    u.s = H / 1080.0f;
    // The fold eases in and out with the object's fade.
    const float o = fin(look.opacity, 0.0, 1.0, 0.0);
    u.amount = o * o * (3.0f - 2.0f * o);
    u.angle = fin(f.angle, -1e4, 1e4, 0.0);
    u.zoom = fin(f.zoom, 0.05, 16.0, 1.0);
    u.lod = std::max(0.0f, std::log2(1.0f / u.zoom));
    u.center[0] = fin(f.cx, -2.0, 2.0, 0.0);
    u.center[1] = fin(f.cy, -2.0, 2.0, 0.0);
    u.sizePx = fin(look.size, 0.0, 4.0, 0.0) * H;
    u.bend = fin(look.bend, 0.0, 4.0, 1.0);
    u.disp = fin(look.disp, 0.0, 4.0, 1.0);
    u.seam = fin(look.seam, 0.0, 4.0, 1.0);
    u.sparkle = fin(look.sparkle, 0.0, 8.0, 1.0);
    u.flare = fin(f.flare, 0.0, 1.0, 0.0);
    u.burst = fin(f.burst, 0.0, 2.0, 0.0);
    u.pump = fin(f.pump, 0.0, 1.0, 0.0);
    u.build = fin(f.build, 0.0, 1.0, 0.0);
    u.beat = fin(f.beat, -1e5, 1e5, 0.0);
    u.line16 = int32_t(f.line16 & 0x7fffffff);
    u.kind = look.kind == ka::Kind::Gem ? 1 : 0;
    u.mirrors = look.mirrors >= 3 ? 3 : 2;
    u.segs = std::clamp(look.segs, ka::kMinSegs, ka::kMaxSegs);
    u.cut = std::clamp(look.cut, ka::kMinCut, ka::kMaxCut);
    const bool alpha = trackAlpha;
    u.opaque = trackAlpha && look.opaque ? 1 : 0;
    gemFilter(look.gem, u.gem);
    // Tint: the stone's color towards the ColorMap's (a clear stone takes it on as it is pulled).
    const float tint = fin(look.tint, 0.0, 1.0, 0.0);
    if (u.kind == 1 && tint > 0) {
        for (int i = 0; i < 3; ++i) {
            const float c = fin(look.tintColor[i], 0.0, 1.0, 1.0);
            const float lc = std::pow(c, 2.2f);
            const float m = std::max({std::pow(fin(look.tintColor[0], 0, 1, 1), 2.2f),
                                      std::pow(fin(look.tintColor[1], 0, 1, 1), 2.2f),
                                      std::pow(fin(look.tintColor[2], 0, 1, 1), 2.2f), 1e-3f});
            u.gem[i] = u.gem[i] + (std::clamp(lc / m, 0.05f, 1.0f) - u.gem[i]) * tint;
        }
        u.gem[3] = u.gem[3] + (1.0f - u.gem[3]) * tint;
    }
    MTL::RenderPassDescriptor* rp = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* a = rp->colorAttachments()->object(0);
    a->setTexture(output);
    a->setLoadAction(MTL::LoadActionLoad);
    a->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, rp);
    enc->setLabel(NS::String::string("kaleidoscope", NS::UTF8StringEncoding));
    enc->setRenderPipelineState(u.kind == 1 ? gemPso_[alpha ? 1 : 0] : pso_[alpha ? 1 : 0]);
    enc->setFragmentBytes(&u, sizeof(u), 0);
    enc->setFragmentTexture(copy_, 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    enc->endEncoding();
}

}  // namespace reforce::render
