// reforce extension: the low-poly landscape on the GPU. See TerrainPipeline.hpp and docs/terrain-design.md.
#include "render/TerrainPipeline.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "render/GpuPoison.hpp"
#include "render/ShaderCompiler.hpp"

namespace reforce::render {
namespace tr = engine::terrain;
namespace {

constexpr const char* kTerrainShaders = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct TV { packed_float3 p; uint attr; };
struct TU {
    float4x4 vp;
    float4 eye;     // the eye relative to its chunk's corner (x, z), its height (y); w: seconds
    float4 sun;     // towards the sun; w: the sun's strength
    float4 fwd;     // camera forward; w: tan(fov / 2)
    float4 right;   // w: aspect
    float4 up;      // w: look (0 natural, 1 neon, 2 palette)
    float4 fog;     // x: 1 / fog distance, y: draw radius, z: own sky, w: glow
    float4 fx;      // x: beat pulse, y: drop, z: bob, w: build
    float4 sunCol, ambCol, zenith, horizon, neonA, neonB;
    float4 cls[10];
    float4 front;   // Styl's sweep: x the front's distance (m), y its half width, z on, w the sky's mix to the second look
};
constant int kWater = 6, kTrunk = 7, kConifer = 8, kLeafy = 9, kGrass = 0, kForest = 1, kSnow = 3;

struct Out {
    float4 position [[position]];
    float3 rel;
    float3 n [[flat]];
    uint attr [[flat]];
    float appear [[flat]];  // the chunk's fade-in (0 .. 1)
    float3 bary;
};

static float3 skyColor(float3 d, constant TU& U) {
    const int look = int(U.up.w + 0.5f);
    const float e = d.y;
    if (look == 1) {  // neon: a dark violet top, magenta to orange at the horizon
        const float t = pow(saturate(1.0f - max(e, 0.0f) * 3.0f), 2.2f);
        float3 c = mix(U.zenith.rgb, U.horizon.rgb, t);
        return c;
    }
    const float t = pow(saturate(1.0f - max(e, 0.0f)), 4.0f);
    float3 c = mix(U.zenith.rgb, U.horizon.rgb, t);
    const float s = max(dot(d, U.sun.xyz), 0.0f);
    c += U.sunCol.rgb * (0.10f * pow(s, 6.0f) + 0.25f * pow(s, 40.0f)) * U.sun.w;
    return c;
}
// The fog's color along a view direction: the sky just above the horizon there (so the land fades into the sky).
static float3 fogColor(float3 d, constant TU& U) {
    return skyColor(normalize(float3(d.x, 0.015f, d.z)), U);
}

// Sky 0: the haze's cover at an elevation (opaque below the horizon, gone 4 degrees above it).
static float skyHaze(float y) { return 1.0f - smoothstep(-0.004f, 0.07f, y); }
static float hash1(float2 p) { return fract(sin(dot(p, float2(127.1f, 311.7f))) * 43758.5453f); }

// The sky along a view direction: the gradient (with the sun's soft glow), and with sunDisc the sun's disc, (neon) the
// striped sun and the stars. The sky pass draws all of it; the distance fog fades the land into it without the disc
// and the stars (the haze: the land stays in front of the sun), and a chunk coming within the draw radius fades in
// from all of it (no mountain popping up on the horizon, Peter 2026-12-10).
static float3 skySample(float3 d, constant TU& U, bool sunDisc) {
    float3 c = skyColor(d, U);
    const int look = int(U.up.w + 0.5f);
    if (look == 1 && d.y > -0.05f) {  // (below that, no disc, glow or stars: most of the land, quickly)
        // The synthwave sun: a disc low over the horizon, yellow to magenta, cut by stripes in its lower half.
        const float3 s = U.sun.xyz;
        const float ang = acos(clamp(dot(d, s), -1.0f, 1.0f));
        const float r = 0.2f;
        const float3 sr = normalize(cross(float3(0, 1, 0), s));
        const float3 su = cross(s, sr);
        const float yv = dot(d - s * dot(d, s), su) / r;  // -1 .. 1 down the disc
        const float band = fract(yv * 7.0f - U.eye.w * 0.35f);
        const float cut = yv < 0.1f ? step(0.28f + 0.5f * saturate(-yv), band) : 1.0f;
        const float aa = 0.0016f;  // about a pixel at 1080p (fixed: skySample also runs in a per-pixel branch)
        // (only above the horizon: below it, it has set behind the world)
        const float disc = sunDisc ? (1.0f - smoothstep(r - aa, r + aa, ang)) * cut * smoothstep(-0.003f, 0.003f, d.y) : 0.0f;
        const float3 sc = mix(float3(1.0f, 0.2f, 0.65f), float3(1.0f, 0.86f, 0.3f), saturate(yv * 0.5f + 0.6f));
        c = mix(c, sc * (1.0f + 0.25f * U.fog.w * U.fx.x), disc);
        c += sc * 0.25f * exp(-max(ang - r, 0.0f) * 9.0f) * (1.0f - disc) * smoothstep(-0.05f, 0.02f, d.y);
        // Stars.
        const float2 g = float2(atan2(d.x, d.z), d.y) * 260.0f;
        const float st = hash1(floor(g));
        const float2 f = fract(g) - 0.5f;
        if (sunDisc)  // (not over the sun)
            c += float3(0.9f, 0.85f, 1.0f) * step(0.985f, st) * smoothstep(0.35f, 0.0f, length(f)) *
                 saturate(d.y * 6.0f - 0.3f) * (1.0f - disc);
    } else if (sunDisc) {
        const float s = max(dot(d, U.sun.xyz), 0.0f);
        c += U.sunCol.rgb * smoothstep(0.9992f, 0.9996f, s) * 2.0f * U.sun.w;  // the sun's disc
    }
    return c;
}

static float3 classColor(uint attr, constant TU& U) {
    const int c = int(attr & 15u);
    const float j = float((attr >> 4) & 255u) / 255.0f;
    const float aux = float((attr >> 12) & 255u) / 255.0f;
    float3 a = U.cls[c].rgb;
    if (c == kGrass || c == kForest) a = mix(a * float3(1.25f, 1.08f, 0.62f), a, aux);  // dry meadow .. lush
    if (c == kSnow) a = mix(a * 0.93f, a, aux);
    a *= 0.9f + 0.2f * j;  // each facet its own shade
    if (c == kWater) {
        // The water's variety (Peter 2026-12-10: "big patches look flat"), all per facet: lighter and a touch greener
        // where it is shallow, deeper blue over the channel's middle, and a wider spread of facet shades.
        const float deep = smoothstep(0.05f, 0.9f, aux);
        a = mix(min(a * 1.45f + float3(0.02f, 0.07f, 0.05f), float3(1.0f)), a * 0.7f, deep);
        a *= 0.92f + 0.22f * fract(j * 7.31f);
    }
    return a;
}

static float4 shade(float3 rel, float3 n, uint attr, float3 bary, float3 fw, float appear, constant TU& U) {
    const int c = int(attr & 15u);
    const int look = int(U.up.w + 0.5f);
    const float dist = length(rel);
    const float3 v = -rel / max(dist, 1e-3f);
    float3 albedo = classColor(attr, U);
    const float ndl = max(dot(n, U.sun.xyz), 0.0f);
    const float sunK = U.sun.w * (1.0f + 0.18f * U.fog.w * U.fx.x + 0.4f * U.fx.y);
    float3 lit = albedo * (U.sunCol.rgb * ndl * sunK + U.ambCol.rgb * (0.55f + 0.45f * n.y));
    if (c == kWater) {
        // Facet glints: the sun mirrored in each tilted facet (brighter on the beat), and the sky at grazing angles.
        const float3 h = normalize(U.sun.xyz + v);
        const float sp = pow(max(dot(n, h), 0.0f), 160.0f) * (0.45f + 0.8f * U.fog.w * U.fx.x);
        const float fres = 0.04f + 0.96f * pow(1.0f - saturate(dot(n, v)), 5.0f);
        float3 r = reflect(-v, n);
        r.y = abs(r.y);
        lit = mix(lit, skyColor(r, U) * 0.85f, 0.15f + 0.45f * fres) + U.sunCol.rgb * sp * U.sun.w;
    }
    float glint = 0.0f, foam = 0.0f;
    if (c == kWater) {
        // A slow shimmer: each facet brightens now and then at its own pace (a few at a time, never all at once).
        const float j = float((attr >> 4) & 255u) / 255.0f;
        const float ph = sin(U.eye.w * (0.6f + 1.4f * fract(j * 13.7f)) + j * 43.0f);
        glint = pow(max(ph, 0.0f), 14.0f);
        lit += (U.sunCol.rgb * 0.22f + 0.05f) * glint;
        // White water where the river falls fastest (the rapids at its knots): facets turning white in turn, drifting.
        const float rap = float((attr >> 20) & 15u) / 15.0f;
        const float aux = float((attr >> 12) & 255u) / 255.0f;
        const float k = rap * 0.35f + (aux < 0.1f ? 0.08f : 0.0f);  // and a little at the very edge
        foam = smoothstep(0.0f, 0.12f, k - fract(j * 5.17f + 0.23f * U.eye.w));
        lit = mix(lit, float3(0.92f, 0.95f, 0.97f) * (0.75f + 0.3f * ndl), foam * 0.85f);
    }
    if (look == 1) {
        // Neon: dark facets, glowing edges (fading with distance so far edges don't crowd into a haze).
        lit = albedo * (0.25f + 0.75f * ndl) * 0.35f;
        const float3 e3 = smoothstep(float3(0.0f), fw * 1.6f, bary);
        const float edge = 1.0f - min(min(e3.x, e3.y), e3.z);
        const float3 gc = (c == kWater || c >= kTrunk) ? U.neonB.rgb : U.neonA.rgb;
        const float near = exp(-dist / 1300.0f);
        lit += gc * edge * near * (0.8f + 0.9f * U.fog.w * U.fx.x + 0.8f * U.fx.y);
        if (c == kWater) {
            const float aux = float((attr >> 12) & 255u) / 255.0f;
            lit += U.neonB.rgb * (0.05f + 0.07f * (1.0f - smoothstep(0.05f, 0.9f, aux)) + 0.35f * glint + 0.5f * foam);
        }
    }
    // Distance fog (closed by the draw radius): into the haze right behind the point (the sky there without the sun's
    // disc and the stars: the land stays in front of the sun).
    const float f = 1.0f - exp(-pow(dist * U.fog.x, 3.0f));
    if (U.fog.z > 0.5f) {
        float3 col = f > 0.002f ? mix(lit, skySample(-v, U, false), f) : lit;
        if (appear < 1.0f) col = mix(skySample(-v, U, true), col, appear);
        return float4(col, 1.0f);
    }
    // Sky 0: the land stays opaque in front of the visuals (Peter 2026-12-10: far mountains let the visuals through,
    // the order looked broken), its far parts in the haze's color; only a chunk coming into reach fades in, from the
    // sky behind it as the sky pass draws it (the haze, thinning out above the horizon, over the visuals).
    const float3 hc = fogColor(-v, U);
    const float4 land = float4(mix(lit, hc, f), 1.0f);
    if (appear >= 1.0f) return land;
    const float ha = skyHaze(-v.y);
    return mix(float4(hc * ha, ha), land, appear);
}

vertex Out ground_vs(uint vid [[vertex_id]], const device TV* v [[buffer(0)]], constant TU& U [[buffer(1)]],
                     constant float4& off [[buffer(2)]]) {
    const uint t = vid / 3u * 3u;
    float3 p[3];
    const uint attr = v[t].attr;
    const bool water = int(attr & 15u) == kWater;
    for (uint k = 0; k < 3; ++k) {
        float3 q = float3(v[t + k].p);
        if (water) {  // waves repeating every chunk (256 m): neighbors agree on shared corners
            const float w = 6.2831853f / 256.0f;
            q.y += 0.22f * sin(w * (8.0f * q.x + 5.0f * q.z) + 1.7f * U.eye.w) +
                   0.14f * sin(w * (-6.0f * q.x + 11.0f * q.z) + 2.3f * U.eye.w);
        }
        p[k] = q + off.xyz - U.eye.xyz;
    }
    float3 n = normalize(cross(p[1] - p[0], p[2] - p[0]));
    if (n.y < 0.0f) n = -n;
    const uint k = vid - t;
    Out o;
    o.rel = p[k];
    o.position = U.vp * float4(p[k], 1.0f);
    o.n = n;
    o.attr = attr;
    o.appear = off.w;
    o.bary = float3(k == 0u, k == 1u, k == 2u);
    return o;
}

struct TreeI { packed_float3 p; uint attr; };
struct TreeP { packed_float3 p; uint part; };

vertex Out tree_vs(uint vid [[vertex_id]], uint iid [[instance_id]], const device TreeI* inst [[buffer(0)]],
                   constant TU& U [[buffer(1)]], constant float4& off [[buffer(2)]],
                   const device TreeP* proto [[buffer(3)]], constant uint& perTree [[buffer(4)]],
                   constant float4& lod [[buffer(5)]]) {
    const TreeI ti = inst[iid];
    // The near and far models overlap in a band (lod.y .. lod.z m): each tree there takes one of them by its own
    // distance and a random threshold, so they change one by one, not a whole chunk at once. The other model's
    // triangles collapse to a point (no area: nothing drawn).
    {
        const float3 at = float3(ti.p) + off.xyz - U.eye.xyz;
        const float t = saturate((length(at.xz) - lod.y) / max(lod.z - lod.y, 1.0f));
        const bool far = hash1(float2(ti.p[0], ti.p[2]) + off.xz * 0.37f) < t;
        if (far != (lod.x > 0.5f)) {
            Out o;
            o.position = float4(0.0f, 0.0f, 0.0f, 1.0f);
            o.rel = float3(0.0f);
            o.n = float3(0.0f, 1.0f, 0.0f);
            o.attr = 0u;
            o.appear = 1.0f;
            o.bary = float3(0.0f);
            return o;
        }
    }
    const bool leafy = (ti.attr & 1u) != 0u;
    const float scale = 0.7f + float((ti.attr >> 1) & 255u) / 255.0f;
    const float hue = float((ti.attr >> 9) & 255u) / 255.0f;
    const float phase = float((ti.attr >> 17) & 255u) / 255.0f * 6.2831853f;
    const uint base = leafy ? perTree : 0u;
    const uint t = (vid / 3u) * 3u;
    const float cs = cos(phase), sn = sin(phase);
    const float h = leafy ? 8.3f : 10.2f;
    const float pulse = U.fx.x;
    const float bob = U.fx.z * pulse;
    const float sway = 0.18f * sin(1.3f * U.eye.w + phase) + 0.08f * sin(2.9f * U.eye.w + 2.0f * phase);
    float3 p[3];
    uint part = 0;
    for (uint k = 0; k < 3; ++k) {
        const TreeP m = proto[base + t + k];
        float3 q = float3(m.p);
        part = max(part, m.part);
        q = float3(cs * q.x - sn * q.z, q.y, sn * q.x + cs * q.z);
        const float hf = saturate(q.y / h);
        q.y *= 1.0f + bob;                     // a squash-and-stretch bob on the beat
        q.xz *= 1.0f - 0.5f * bob;
        q.x += sway * hf * hf;                 // the wind
        q *= scale;
        p[k] = q + float3(ti.p) + off.xyz - U.eye.xyz;
    }
    const float3 n = normalize(cross(p[1] - p[0], p[2] - p[0]));
    const uint k = vid - t;
    Out o;
    o.rel = p[k];
    o.position = U.vp * float4(p[k], 1.0f);
    o.n = n;
    const int cls = part == 0u ? kTrunk : (leafy ? kLeafy : kConifer);
    o.attr = uint(cls) | (uint(hue * 255.0f) << 4) | (128u << 12);
    o.appear = off.w;
    o.bary = float3(k == 0u, k == 1u, k == 2u);
    return o;
}

fragment float4 terrain_fs(Out in [[stage_in]], constant TU& U [[buffer(0)]], constant TU& U2 [[buffer(1)]]) {
    const float3 fw = fwidth(in.bary);  // (outside the branches: the neon edges need it)
    if (U.front.z < 0.5f) return shade(in.rel, in.n, in.attr, in.bary, fw, in.appear, U);
    // Styl's sweep: the scene's look nearer than the front, the second look beyond it, a seam of light between.
    const float dist = length(in.rel);
    const float D = U.front.x, w = U.front.y;
    if (dist < D - w) return shade(in.rel, in.n, in.attr, in.bary, fw, in.appear, U);
    if (dist > D + w) return shade(in.rel, in.n, in.attr, in.bary, fw, in.appear, U2);
    const float t = smoothstep(D - w, D + w, dist);
    float4 c = mix(shade(in.rel, in.n, in.attr, in.bary, fw, in.appear, U),
                   shade(in.rel, in.n, in.attr, in.bary, fw, in.appear, U2), t);
    const float k = 1.0f - abs(dist - D) / w;
    const float3 seam = mix(U.neonA.rgb, U2.neonB.rgb, 0.5f) * 1.2f + 0.15f;
    c.rgb += seam * k * k * c.a * (1.0f - 0.6f * smoothstep(800.0f, 2300.0f, D));
    return c;
}

struct FullOut { float4 position [[position]]; float2 uv; };
vertex FullOut terrain_full_vs(uint vid [[vertex_id]]) {
    const float2 p = float2((vid << 1) & 2, vid & 2);
    FullOut o;
    o.position = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    o.uv = float2(p.x, 1.0f - p.y);
    return o;
}

static float4 skyOf(float3 d, constant TU& U) {
    if (U.fog.z < 0.5f) {
        // Sky 0: the visuals are the sky. The land's haze (opaque) fills in below the horizon, where the world ends
        // past the draw radius, and thins out over the first few degrees above it (premultiplied).
        const float a = skyHaze(d.y);
        return float4(fogColor(d, U) * a, a);
    }
    return float4(skySample(d, U, true), 1.0f);
}

fragment float4 terrain_sky_fs(FullOut in [[stage_in]], constant TU& U [[buffer(0)]], constant TU& U2 [[buffer(1)]]) {
    const float2 ndc = float2(in.uv.x * 2.0f - 1.0f, 1.0f - in.uv.y * 2.0f);
    const float3 d = normalize(U.fwd.xyz + ndc.x * U.fwd.w * U.right.w * U.right.xyz + ndc.y * U.fwd.w * U.up.xyz);
    const float4 a = skyOf(d, U);
    if (U.front.z < 0.5f || U.front.w <= 0.0f) return a;
    // (premultiplied: a palette sky's visuals fade in as the neon sky fades out, and the other way)
    const float m = U.front.w * U.front.w * (3.0f - 2.0f * U.front.w);
    return mix(a, skyOf(d, U2), m);
}

struct CompP { float opacity; float u1; float v1; float pad; };
fragment float4 terrain_composite_fs(FullOut in [[stage_in]], texture2d<float> src [[texture(0)]],
                                     constant CompP& P [[buffer(0)]]) {
    constexpr sampler smp(filter::linear, address::clamp_to_edge);
    const float4 c = src.sample(smp, in.uv * float2(P.u1, P.v1));
    return c * P.opacity;
}
)MSL";

struct TU {
    float vp[16];
    float eye[4], sun[4], fwd[4], right[4], up[4], fog[4], fx[4];
    float sunCol[4], ambCol[4], zenith[4], horizon[4], neonA[4], neonB[4];
    float cls[10][4];
    float front[4];
};
static_assert(sizeof(TU) == 64 + 7 * 16 + 6 * 16 + 160 + 16, "TU must match the MSL struct");

struct ChunkGpu {
    MTL::Buffer* buf = nullptr;
    ~ChunkGpu() {
        if (buf) buf->release();
    }
};

MTL::RenderPipelineState* makePso(MTL::Device* dev, MTL::Library* lib, const char* vs, const char* fs,
                                  MTL::PixelFormat fmt, bool depth, int samples, int blend, const char* label) {
    MTL::Function* v = loadFunction(lib, vs);
    MTL::Function* f = loadFunction(lib, fs);
    MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
    d->setLabel(NS::String::string(label, NS::UTF8StringEncoding));
    d->setVertexFunction(v);
    d->setFragmentFunction(f);
    auto* a = d->colorAttachments()->object(0);
    a->setPixelFormat(fmt);
    if (blend) {
        a->setBlendingEnabled(true);
        a->setRgbBlendOperation(MTL::BlendOperationAdd);
        a->setSourceRGBBlendFactor(MTL::BlendFactorOne);
        a->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        a->setAlphaBlendOperation(MTL::BlendOperationAdd);
        a->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
        a->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        if (blend == 1) a->setWriteMask(MTL::ColorWriteMaskRed | MTL::ColorWriteMaskGreen | MTL::ColorWriteMaskBlue);
    }
    if (depth) d->setDepthAttachmentPixelFormat(MTL::PixelFormatDepth32Float);
    d->setRasterSampleCount(NS::UInteger(samples));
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

using V3 = std::array<double, 3>;
V3 cross3(const V3& a, const V3& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
V3 norm3(const V3& a, const V3& fb) {
    const double l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    return l > 1e-12 ? V3{a[0] / l, a[1] / l, a[2] / l} : fb;
}
void put(float* dst, const V3& v, double w) {
    dst[0] = float(v[0]);
    dst[1] = float(v[1]);
    dst[2] = float(v[2]);
    dst[3] = float(w);
}
void putc(float* dst, std::array<float, 3> c, double w = 1) {
    dst[0] = c[0];
    dst[1] = c[1];
    dst[2] = c[2];
    dst[3] = float(w);
}
std::array<float, 3> rgb(float r, float g, float b) { return {r, g, b}; }
std::array<float, 3> mixc(const std::array<float, 3>& a, const std::array<float, 3>& b, float t) {
    return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
}
float luma(const std::array<float, 3>& c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }
// `c` recolored by `p` at c's own brightness.
std::array<float, 3> tinted(const std::array<float, 3>& c, const std::array<float, 3>& p) {
    const float k = luma(c) / std::max(0.05f, luma(p));
    return {std::min(1.5f, p[0] * k), std::min(1.5f, p[1] * k), std::min(1.5f, p[2] * k)};
}

}  // namespace

TerrainPipeline::TerrainPipeline(SolidPipeline& solids) : solids_(solids), width_(0), height_(0), msaa_(solids.msaa()) {
    if (solids.maxLive() < 1) throw std::runtime_error("no solid slots");
    MTL::Texture* t0 = solids.target(0);
    device_ = t0->device()->retain();
    width_ = std::uint32_t(t0->width());
    height_ = std::uint32_t(t0->height());
    MTL::Library* lib = compileLibrary(device_, kTerrainShaders, "reforce.terrain");
    groundPso_ = makePso(device_, lib, "ground_vs", "terrain_fs", MTL::PixelFormatRGBA8Unorm, true, msaa_, 0,
                         "terrain ground");
    treePso_ = makePso(device_, lib, "tree_vs", "terrain_fs", MTL::PixelFormatRGBA8Unorm, true, msaa_, 0, "terrain trees");
    skyPso_ = makePso(device_, lib, "terrain_full_vs", "terrain_sky_fs", MTL::PixelFormatRGBA8Unorm, true, msaa_, 0,
                      "terrain sky");
    compositePso_ = makePso(device_, lib, "terrain_full_vs", "terrain_composite_fs", MTL::PixelFormatBGRA8Unorm, false,
                            1, 1, "terrain composite");
    compositeOpaquePso_ = makePso(device_, lib, "terrain_full_vs", "terrain_composite_fs", MTL::PixelFormatBGRA8Unorm,
                                  false, 1, 2, "terrain composite (opaque alpha)");
    lib->release();
    MTL::DepthStencilDescriptor* dd = MTL::DepthStencilDescriptor::alloc()->init();
    dd->setDepthCompareFunction(MTL::CompareFunctionGreater);  // reversed depth: 1 near, 0 far
    dd->setDepthWriteEnabled(true);
    depth_ = device_->newDepthStencilState(dd);
    dd->setDepthCompareFunction(MTL::CompareFunctionEqual);  // the sky: only where nothing was drawn (still 0)
    dd->setDepthWriteEnabled(false);
    skyDepth_ = device_->newDepthStencilState(dd);
    dd->release();
    auto protos = [&](int lod) {
        std::vector<tr::TreeVertex> all = tr::treeModel(false, lod);
        const auto leafy = tr::treeModel(true, lod);
        all.insert(all.end(), leafy.begin(), leafy.end());
        MTL::Buffer* b = device_->newBuffer(all.data(), NS::UInteger(all.size() * sizeof(tr::TreeVertex)),
                                            MTL::ResourceStorageModeShared);
        if (!b) throw std::runtime_error("terrain tree buffer allocation failed");
        return b;
    };
    treeNear_ = protos(0);
    treeFar_ = protos(1);
    visible_.reserve(1024);
}

TerrainPipeline::~TerrainPipeline() {
    for (auto& s : streams_) s.streamer.reset();
    for (auto* p : {groundPso_, treePso_, skyPso_, compositePso_, compositeOpaquePso_})
        if (p) p->release();
    if (depth_) depth_->release();
    if (skyDepth_) skyDepth_->release();
    if (treeNear_) treeNear_->release();
    if (treeFar_) treeFar_->release();
    device_->release();
}

TerrainPipeline::Stream* TerrainPipeline::stream(const TerrainDraw& d, bool create) {
    if (!d.world) return nullptr;
    for (auto& s : streams_)
        if (s.world == d.world.get() && s.streamer) return &s;
    if (!create) return nullptr;
    Stream* slot = nullptr;
    for (auto& s : streams_)
        if (!s.streamer) slot = &s;
    if (!slot) slot = &streams_[0];
    slot->streamer.reset();
    MTL::Device* dev = device_;
    auto upload = [dev](const tr::ChunkMesh& m) -> std::shared_ptr<void> {
        const std::size_t vb = m.vertices.size() * sizeof(tr::Vertex), tb = m.trees.size() * sizeof(tr::Tree);
        auto g = std::make_shared<ChunkGpu>();
        g->buf = makeBuffer(dev, NS::UInteger(std::max<std::size_t>(16, vb + tb)), MTL::ResourceStorageModeShared);
        if (!g->buf) return nullptr;
        auto* p = static_cast<std::uint8_t*>(g->buf->contents());
        if (vb) std::memcpy(p, m.vertices.data(), vb);
        if (tb) std::memcpy(p + vb, m.trees.data(), tb);
        return g;
    };
    slot->world = d.world.get();
    slot->started = false;
    slot->drawnOnce = false;
    slot->streamer = std::make_unique<tr::Streamer>(d.world, upload, 3, kDrawRadius + 450.0);
    return slot;
}

void TerrainPipeline::retain(const tr::World* a, const tr::World* b) {
    for (auto& s : streams_)
        if (s.streamer && s.world != a && s.world != b) {
            s.streamer.reset();
            s.world = nullptr;
        }
}

void TerrainPipeline::prepare(const TerrainDraw& d) {
    Stream* s = stream(d, true);
    if (s) s->streamer->update(d.frame.eye[0], d.frame.eye[2]);
}

bool TerrainPipeline::waitReady(const TerrainDraw& d, double seconds) {
    Stream* s = stream(d, true);
    if (!s) return false;
    const bool ok = s->streamer->wait(d.frame.eye[0], d.frame.eye[2], kDrawRadius, seconds);
    s->started = s->started || ok;
    return ok;
}

void TerrainPipeline::encode(MTL::CommandBuffer* cmd, MTL::Texture* output, const TerrainDraw& d, bool trackAlpha) {
    stats_ = Stats{};
    if (!output || !d.world || d.slot < 0 || d.slot >= solids_.maxLive() || !(d.opacity > 0)) return;
    Stream* s = stream(d, false);
    if (!s) return;
    const tr::FlightFrame& f = d.frame;
    bool fresh = false;  // the first frame drawn: what is in reach is there already (no fade-in)
    if (!s->started) {
        // A new world: nothing until the chunks in reach are in (a few frames; the object is fading in).
        if (!s->streamer->ready(f.eye[0], f.eye[2], kDrawRadius)) return;
        s->started = true;
        fresh = true;
    }
    if (!s->drawnOnce) {
        s->drawnOnce = true;
        fresh = true;
    }
    const int W = int(width_), H = int(height_);
    const double res = std::clamp(double(d.res), 0.5, 1.0);
    const int rw = std::max(16, int(std::lround(W * res))), rh = std::max(16, int(std::lround(H * res)));
    const double aspect = double(W) / double(H);

    // The camera (relative to the eye: the eye at the origin).
    const V3 fwd = norm3({f.aim[0] - f.eye[0], f.aim[1] - f.eye[1], f.aim[2] - f.eye[2]}, {0, 0, 1});
    V3 right = norm3(cross3(fwd, {0, 1, 0}), {1, 0, 0});
    V3 up = cross3(right, fwd);
    const double cr = std::cos(f.roll), sr = std::sin(f.roll);
    const V3 r2{right[0] * cr + up[0] * sr, right[1] * cr + up[1] * sr, right[2] * cr + up[2] * sr};
    const V3 u2{up[0] * cr - right[0] * sr, up[1] * cr - right[1] * sr, up[2] * cr - right[2] * sr};
    right = r2;
    up = u2;
    const double fovY = std::clamp(f.fov, 15.0, 120.0) * 3.14159265358979 / 180.0;
    const double ty = std::tan(fovY * 0.5);
    const double sy = 1.0 / ty, sx = sy / aspect, nearZ = 0.8;
    // view: rows right, up, -fwd; projection: reversed infinite (depth = near / distance).
    float view[16] = {}, proj[16] = {};
    for (int k = 0; k < 3; ++k) {
        view[k * 4 + 0] = float(right[std::size_t(k)]);
        view[k * 4 + 1] = float(up[std::size_t(k)]);
        view[k * 4 + 2] = float(-fwd[std::size_t(k)]);
    }
    view[15] = 1;
    proj[0] = float(sx);
    proj[5] = float(sy);
    proj[11] = -1.0f;
    proj[14] = float(nearZ);
    TU u{};
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            double acc = 0;
            for (int k = 0; k < 4; ++k) acc += double(proj[k * 4 + r]) * double(view[c * 4 + k]);
            u.vp[c * 4 + r] = float(acc);
        }
    const tr::ChunkKey me = tr::chunkOf(f.eye[0], f.eye[2]);
    const double meX = double(me.x) * tr::kChunk, meZ = double(me.z) * tr::kChunk;
    u.eye[0] = float(f.eye[0] - meX);
    u.eye[1] = float(f.eye[1]);
    u.eye[2] = float(f.eye[2] - meZ);
    u.eye[3] = float(std::fmod(f.seconds, 3600.0));
    put(u.fwd, fwd, ty);
    put(u.right, right, aspect);
    const int look = int(d.look);
    put(u.up, up, look);
    const double fogReach = std::clamp(kDrawRadius * double(d.fog), 200.0, kDrawRadius);
    u.fog[0] = float(1.8 / fogReach);
    u.fog[1] = float(kDrawRadius);
    u.fog[3] = std::clamp(d.glow, 0.0f, 4.0f);
    u.fx[0] = float(std::clamp(f.pulse, 0.0, 1.0));
    u.fx[1] = float(std::clamp(f.drop, 0.0, 1.0));
    u.fx[2] = std::clamp(d.bob, 0.0f, 0.3f);
    u.fx[3] = float(std::clamp(f.build, 0.0, 1.0));

    // The look: colors (sRGB, the target is written as is), for the scene's look and (Kin2) its second look.
    auto fillLook = [&](TU& u, tr::Look lk, bool own) {
    u.up[3] = float(int(lk));
    u.fog[2] = own ? 1.0f : 0.0f;
    const auto& P = d.palette;
    auto pal = [&](float x) {
        const float q = std::clamp(x, 0.0f, 1.0f) * 7.0f;
        const int i = std::min(6, int(q));
        return mixc(P[std::size_t(i)], P[std::size_t(i + 1)], q - float(i));
    };
    std::array<std::array<float, 3>, 10> cls{};
    std::array<float, 3> sunCol, ambCol, zenith, horizon, neonA{1, 0.2f, 0.8f}, neonB{0.2f, 0.9f, 1.0f};
    V3 sun = norm3({0.55, 0.42, 0.72}, {0, 1, 0});
    double sunStrength = 1.0;
    if (lk == tr::Look::Neon) {
        cls = {rgb(0.20f, 0.07f, 0.30f), rgb(0.14f, 0.05f, 0.24f), rgb(0.16f, 0.08f, 0.26f), rgb(0.42f, 0.30f, 0.55f),
               rgb(0.22f, 0.10f, 0.32f), rgb(0.06f, 0.03f, 0.12f), rgb(0.05f, 0.04f, 0.16f), rgb(0.10f, 0.05f, 0.15f),
               rgb(0.08f, 0.10f, 0.25f), rgb(0.10f, 0.12f, 0.28f)};
        // The neon edges: a light and a mid color of the ColorMap, pushed to full saturation, half-way from the
        // classic magenta and cyan (the look stays synthwave on any map).
        auto vivid = [](std::array<float, 3> c) {
            const float mx = std::max({c[0], c[1], c[2], 1e-3f}), mn = std::min({c[0], c[1], c[2]});
            for (auto& k : c) k = std::clamp((k - mn) / std::max(mx - mn, 0.08f), 0.0f, 1.0f);
            return c;
        };
        neonA = mixc(neonA, vivid(pal(0.85f)), 0.5f * std::clamp(d.tint, 0.0f, 1.0f) + 0.15f);
        neonB = mixc(neonB, vivid(pal(0.55f)), 0.5f * std::clamp(d.tint, 0.0f, 1.0f) + 0.15f);
        sunCol = rgb(1.0f, 0.55f, 0.75f);
        ambCol = rgb(0.45f, 0.25f, 0.7f);
        zenith = rgb(0.04f, 0.01f, 0.10f);
        horizon = rgb(0.85f, 0.22f, 0.55f);
        // The sun low ahead, along the flight's general direction (+z).
        sun = norm3({0.0, 0.07, 1.0}, {0, 0, 1});
        sunStrength = 0.6;
    } else {
        cls = {rgb(0.44f, 0.58f, 0.27f), rgb(0.27f, 0.42f, 0.21f), rgb(0.50f, 0.46f, 0.42f), rgb(0.95f, 0.96f, 1.0f),
               rgb(0.80f, 0.72f, 0.52f), rgb(0.42f, 0.40f, 0.30f), rgb(0.16f, 0.42f, 0.55f), rgb(0.38f, 0.25f, 0.16f),
               rgb(0.16f, 0.36f, 0.20f), rgb(0.40f, 0.62f, 0.22f)};
        sunCol = rgb(1.0f, 0.88f, 0.68f);
        ambCol = rgb(0.34f, 0.42f, 0.55f);
        zenith = rgb(0.28f, 0.50f, 0.85f);
        horizon = rgb(0.85f, 0.86f, 0.84f);
        if (lk == tr::Look::Palette) {
            const float at[10] = {0.45f, 0.32f, 0.22f, 0.97f, 0.62f, 0.3f, 0.75f, 0.14f, 0.36f, 0.55f};
            // The map's hue, each class at its own brightness (so the land reads on a dark or a washed-out map too):
            // a near-black or gray map color keeps a trace of the natural color under it.
            const float want[10] = {0.42f, 0.30f, 0.36f, 0.85f, 0.58f, 0.26f, 0.40f, 0.18f, 0.28f, 0.48f};
            for (int i = 0; i < 10; ++i) {
                auto c = pal(at[i]);
                const float mx = std::max({c[0], c[1], c[2]}), mn = std::min({c[0], c[1], c[2]});
                const float sat = mx > 1e-3f ? (mx - mn) / mx : 0.0f;
                c = mixc(cls[std::size_t(i)], c, std::clamp(0.35f + 2.0f * sat, 0.0f, 1.0f));
                const float k = want[i] / std::max(luma(c), 0.02f);
                for (auto& x : c) x = std::min(1.0f, x * k);
                cls[std::size_t(i)] = c;
            }
            zenith = pal(0.2f);
            horizon = mixc(pal(0.8f), rgb(1, 1, 1), 0.25f);
            ambCol = mixc(ambCol, pal(0.6f), 0.4f);
        } else if (d.tint > 0) {
            const float tt = std::clamp(d.tint, 0.0f, 1.0f);
            const float at[10] = {0.45f, 0.32f, 0.22f, 0.97f, 0.62f, 0.3f, 0.75f, 0.14f, 0.36f, 0.55f};
            for (int i = 0; i < 10; ++i) cls[std::size_t(i)] = mixc(cls[std::size_t(i)], tinted(cls[std::size_t(i)], pal(at[i])), tt);
            horizon = mixc(horizon, tinted(horizon, pal(0.85f)), tt);
            zenith = mixc(zenith, tinted(zenith, pal(0.25f)), tt);
            sunCol = mixc(sunCol, tinted(sunCol, pal(0.9f)), 0.6f * tt);
        }
    }
    for (int i = 0; i < 10; ++i) putc(u.cls[i], cls[std::size_t(i)]);
    putc(u.sunCol, sunCol);
    putc(u.ambCol, ambCol);
    putc(u.zenith, zenith);
    putc(u.horizon, horizon);
    putc(u.neonA, neonA);
    putc(u.neonB, neonB);
    put(u.sun, sun, sunStrength);
    };
    fillLook(u, d.look, d.ownSky);
    // Styl: the second look sweeps in as a front from the horizon to the camera (look A nearer, B beyond it, a seam
    // of light along it), after the sky has changed over the first part of the sweep.
    TU uB = u;
    if (d.look2) {
        fillLook(uB, *d.look2, d.ownSky2);
        const double st = std::clamp(double(d.style), 0.0, 1.0);
        const double far = kDrawRadius + 250.0;  // (the sweep eases in time already: the Objects card's Sweep)
        const double D = (1.0 - st) * far;
        const float front[4] = {float(D), float(25.0 + 0.05 * D), st > 0.0 && st < 1.0 ? 1.0f : 0.0f,
                                float(std::clamp(st / 0.15, 0.0, 1.0))};
        if (st >= 1.0) u = uB;  // all the second look
        std::copy(front, front + 4, u.front);
        std::copy(front, front + 4, uB.front);
    }

    // The chunks in view.
    s->streamer->collect(f.eye[0], f.eye[2], kDrawRadius, visible_);
    MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* a = pass->colorAttachments()->object(0);
    a->setLoadAction(MTL::LoadActionClear);
    a->setClearColor(MTL::ClearColor(0, 0, 0, 0));
    if (msaa_ > 1) {
        a->setTexture(solids_.msaaColorTexture());
        a->setResolveTexture(solids_.target(d.slot));
        a->setStoreAction(MTL::StoreActionMultisampleResolve);
    } else {
        a->setTexture(solids_.target(d.slot));
        a->setStoreAction(MTL::StoreActionStore);
    }
    auto* da = pass->depthAttachment();
    da->setTexture(solids_.depthTexture());
    da->setLoadAction(MTL::LoadActionClear);
    da->setClearDepth(0.0);
    da->setStoreAction(MTL::StoreActionDontCare);
    pass->setRenderTargetWidth(NS::UInteger(rw));
    pass->setRenderTargetHeight(NS::UInteger(rh));
    MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
    enc->setLabel(NS::String::string("terrain", NS::UTF8StringEncoding));
    enc->setViewport(MTL::Viewport{0.0, 0.0, double(rw), double(rh), 0.0, 1.0});
    enc->setDepthStencilState(depth_);
    enc->setCullMode(MTL::CullModeNone);
    enc->setVertexBytes(&u, sizeof(u), 1);
    enc->setFragmentBytes(&u, sizeof(u), 0);
    enc->setFragmentBytes(&uB, sizeof(uB), 1);
    enc->setRenderPipelineState(groundPso_);
    // (visible_ is near first; the trees go after all ground, so that pass reuses the list.)
    int drawn = 0;
    // Each chunk fades in over kFadeIn seconds from when it first came within the draw radius (in view or not).
    const double now = f.seconds;
    auto appearOf = [&](const tr::Streamer::Chunk* c) {
        if (c->shownAt < 0 || c->shownAt > now) c->shownAt = fresh ? now - kFadeIn : now;
        return float(std::clamp((now - c->shownAt) / kFadeIn, 0.0, 1.0));
    };
    for (auto* c : visible_) appearOf(c);
    for (auto& c : visible_) {
        const double ox = double(c->key.x) * tr::kChunk, oz = double(c->key.z) * tr::kChunk;
        const V3 lo{ox - f.eye[0], double(c->yMin) - f.eye[1] - 1.0, oz - f.eye[2]};
        const V3 hi{ox + tr::kChunk - f.eye[0], double(c->yMax) - f.eye[1] + 1.0, oz + tr::kChunk - f.eye[2]};
        if (!tr::boxInView(lo, hi, fwd, up, fovY * 1.02, aspect)) {
            ++stats_.culled;
            c = nullptr;
            continue;
        }
        const auto* g = static_cast<const ChunkGpu*>(c->gpu.get());
        if (!g || !g->buf) {
            c = nullptr;
            continue;
        }
        const float off[4] = {float(double(c->key.x - me.x) * tr::kChunk), 0.0f, float(double(c->key.z - me.z) * tr::kChunk),
                              appearOf(c)};
        enc->setVertexBuffer(g->buf, 0, 0);
        enc->setVertexBytes(off, sizeof(off), 2);
        const std::uint32_t n = c->groundVertices + c->waterVertices;
        enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(n));
        stats_.triangles += n / 3;
        ++drawn;
    }
    enc->setRenderPipelineState(treePso_);
    for (int lod = 0; lod < 2; ++lod) {
        const std::uint32_t per = std::uint32_t(lod == 0 ? tr::kTreeTris : tr::kTreeFarTris) * 3;
        const float lodP[4] = {float(lod), float(kTreeBandNear), float(kTreeBandFar), 0};
        enc->setVertexBuffer(lod == 0 ? treeNear_ : treeFar_, 0, 3);
        enc->setVertexBytes(&per, sizeof(per), 4);
        enc->setVertexBytes(lodP, sizeof(lodP), 5);
        for (const auto* c : visible_) {
            if (!c || c->trees == 0) continue;
            // A chunk reaching into the band draws both models (each tree shows one); otherwise only its own.
            const double ox = double(c->key.x) * tr::kChunk, oz = double(c->key.z) * tr::kChunk;
            const double nx = std::clamp(f.eye[0], ox, ox + tr::kChunk) - f.eye[0];
            const double nz = std::clamp(f.eye[2], oz, oz + tr::kChunk) - f.eye[2];
            const double fx = std::max(std::abs(ox - f.eye[0]), std::abs(ox + tr::kChunk - f.eye[0]));
            const double fz = std::max(std::abs(oz - f.eye[2]), std::abs(oz + tr::kChunk - f.eye[2]));
            const bool needNear = nx * nx + nz * nz < kTreeBandFar * kTreeBandFar;
            const bool needFar = fx * fx + fz * fz > kTreeBandNear * kTreeBandNear;
            if (lod == 0 ? !needNear : !needFar) continue;
            const auto* g = static_cast<const ChunkGpu*>(c->gpu.get());
            const float off[4] = {float(double(c->key.x - me.x) * tr::kChunk), 0.0f,
                                  float(double(c->key.z - me.z) * tr::kChunk), appearOf(c)};
            enc->setVertexBuffer(g->buf, NS::UInteger((c->groundVertices + c->waterVertices) * sizeof(tr::Vertex)), 0);
            enc->setVertexBytes(off, sizeof(off), 2);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(per), NS::UInteger(c->trees));
            if (lod == 0 || !needNear) stats_.trees += int(c->trees);  // each tree once
            stats_.triangles += std::uint64_t(c->trees) * per / 3;
        }
    }
    // The sky where nothing was drawn (Sky 0: only the haze at the horizon).
    enc->setRenderPipelineState(skyPso_);
    enc->setDepthStencilState(skyDepth_);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    enc->endEncoding();
    stats_.chunks = drawn;

    MTL::RenderPassDescriptor* cp = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* ca = cp->colorAttachments()->object(0);
    ca->setTexture(output);
    ca->setLoadAction(MTL::LoadActionLoad);
    ca->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* ce = makeRenderEncoder(cmd, cp);
    ce->setLabel(NS::String::string("terrain composite", NS::UTF8StringEncoding));
    ce->setRenderPipelineState(trackAlpha && d.opaque ? compositeOpaquePso_ : compositePso_);
    ce->setFragmentTexture(solids_.target(d.slot), 0);
    const float cpp[4] = {std::clamp(d.opacity, 0.0f, 1.0f), float(rw) / float(W), float(rh) / float(H), 0};
    ce->setFragmentBytes(cpp, sizeof(cpp), 0);
    ce->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    ce->endEncoding();
}

}  // namespace reforce::render
