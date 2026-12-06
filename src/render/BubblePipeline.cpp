#include "render/BubblePipeline.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "render/GpuPoison.hpp"
#include "render/ShaderCompiler.hpp"
#include "render/SolidPipeline.hpp"

namespace reforce::render {
namespace {

constexpr const char* kBubbleShaders = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct FullOut { float4 position [[position]]; float2 uv; };
vertex FullOut bubble_full_vs(uint vid [[vertex_id]]) {
    const float2 p = float2((vid << 1) & 2, vid & 2);
    FullOut o;
    o.position = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    o.uv = float2(p.x, 1.0f - p.y);
    return o;
}
fragment float4 bubble_copy_fs(FullOut in [[stage_in]], texture2d<float> src [[texture(0)]]) {
    constexpr sampler s(filter::linear, address::clamp_to_edge);
    return src.sample(s, in.uv);
}

// ---- 3D value noise on the sphere (the film's swirl)
static uint lowbias32(uint x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
static float h3(int3 p) {
    return float(lowbias32(uint(p.x) * 0x8da6b343u ^ uint(p.y) * 0xd8163841u ^ uint(p.z) * 0xcb1ab31fu)) *
           (1.0f / 4294967296.0f);
}
static float sq(float x) { return x * x; }
static float vn3(float3 p) {
    const float3 f = floor(p);
    const int3 i = int3(f);
    float3 u = p - f;
    u = u * u * (3.0f - 2.0f * u);
    const float a = mix(h3(i), h3(i + int3(1, 0, 0)), u.x);
    const float b = mix(h3(i + int3(0, 1, 0)), h3(i + int3(1, 1, 0)), u.x);
    const float c = mix(h3(i + int3(0, 0, 1)), h3(i + int3(1, 0, 1)), u.x);
    const float d = mix(h3(i + int3(0, 1, 1)), h3(i + int3(1, 1, 1)), u.x);
    return mix(mix(a, b, u.y), mix(c, d, u.y), u.z);
}

// ---- thin-film interference (render::filmReflectance is the same on the CPU)
constant float kLambda[10] = {406.0f, 438.0f, 470.0f, 502.0f, 534.0f, 566.0f, 598.0f, 630.0f, 662.0f, 694.0f};
constant float3 kCmf[10] = {
    float3(0.0107f, -0.0103f, 0.0762f), float3(0.0497f, -0.0629f, 0.5459f), float3(-0.0381f, 0.0150f, 0.4333f),
    float3(-0.1638f, 0.2226f, 0.0704f), float3(-0.1664f, 0.4557f, -0.0418f), float3(0.1998f, 0.3508f, -0.0505f),
    float3(0.5712f, 0.0775f, -0.0255f), float3(0.4243f, -0.0385f, -0.0064f), float3(0.1041f, -0.0105f, -0.0014f),
    float3(0.0084f, 0.0006f, -0.0003f)};
static float3 filmRGB(float nm, float cosI) {
    const float n = 1.33f;
    cosI = clamp(cosI, 1e-4f, 1.0f);
    const float cosT = sqrt(1.0f - (1.0f - cosI * cosI) / (n * n));
    const float rs = (cosI - n * cosT) / (cosI + n * cosT), rp = (n * cosI - cosT) / (n * cosI + cosT);
    const float R0 = min(0.5f * (rs * rs + rp * rp), 0.9999f);
    const float F = 4.0f * R0 / ((1.0f - R0) * (1.0f - R0));
    const float opd = 2.0f * n * max(nm, 0.0f) * cosT;
    float3 rgb = 0.0f;
    for (int k = 0; k < 10; ++k) {
        const float s = sin(M_PI_F * opd / kLambda[k]);
        const float s2 = s * s;
        rgb += kCmf[k] * (F * s2 / (1.0f + F * s2));
    }
    return max(rgb, 0.0f);
}

struct BubI { float4 a; float4 m; float4 f; float4 p; float4 w[3]; float4 h; float4 o; };
struct BubP {
    float2 size;      // output px
    float iris, swirl, drain, bend, spec, rim, depthPx, opacity, popSec;
    int opaque;
    int kind;         // 0 soap bubbles, 1 the ruby glass heart
    int occlude;      // the stage's distance (texture 1) hides them where it is nearer (BubI.o)
    float4 light;     // linear RGB of the light the bubbles reflect (the ColorMap's tint)
};

// On stage: how much of the shell at this pixel is in front of the stage (0 hidden .. 1), the shell's point `nz` towards
// the viewer (1 its middle, 0 its rim) at the bubble's distance o.x, radius o.y (stage units).
static float unhidden(BubI b, float nz, float2 uv, constant BubP& P, texture2d<float> dist) {
    if (P.occlude == 0 || !(b.o.x > 0.0f)) return 1.0f;
    constexpr sampler near(filter::nearest, address::clamp_to_edge);
    const float stage = dist.sample(near, uv).r;
    const float d = b.o.x - b.o.y * nz;
    return saturate((stage - d) / max(0.03f * b.o.y, 0.004f) + 0.5f);
}

struct BubOut { float4 position [[position]]; float2 local; uint iid [[flat]]; };
vertex BubOut bubble_vs(uint vid [[vertex_id]], uint iid [[instance_id]], constant BubI* B [[buffer(0)]],
                        constant BubP& P [[buffer(1)]]) {
    const BubI b = B[iid];
    const float2 corner[6] = {float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1)};
    const float dev = abs(b.m.x) + abs(b.m.y) + abs(b.m.z) + abs(b.m.w);
    float ext = b.a.z * (1.0f + dev) + 2.0f;
    if (P.kind == 1) ext = b.a.z * (1.0f + 0.1f * b.m.z) * (b.h.w > 0.5f ? 1.4f : 1.25f) + 3.0f;  // a pavilion turned
    if (b.h.z > 0.0f) ext = max(ext, length(b.h.xy) + 2.0f);  // half of a heart reaches down to its point
    const float2 local = corner[vid] * ext;
    const float2 px = b.a.xy + local;
    BubOut o;
    o.position = float4(px.x / P.size.x * 2.0f - 1.0f, 1.0f - px.y / P.size.y * 2.0f, 0.0f, 1.0f);
    o.local = local;
    o.iid = iid;
    return o;
}

// The film's thickness (nm) at the shell's point N (unit; x right, y down, z towards the viewer).
static float filmAt(float3 N, BubI b, constant BubP& P) {
    const float t = b.f.w;
    const float s = clamp(P.swirl, 0.0f, 3.0f);
    // The film flows: each height circles the bubble at its own speed (faster near the top, against the turn lower
    // down), so the bands shear and wind into swirls instead of sliding past as a whole.
    const float spin = t * 0.22f * s * (0.35f - 0.95f * N.y) + b.f.z;
    const float cs = cos(spin), sn = sin(spin);
    const float3 Q = float3(cs * N.x - sn * N.z, N.y, sn * N.x + cs * N.z);
    float3 p = Q * 1.6f + float3(b.f.z, b.f.z * 0.7f, b.f.z * 1.3f);
    p.y -= t * 0.12f * P.drain;  // the bands flow down
    // Two levels of moving warp: the first churns, the second (warped by the first) curls it into eddies.
    const float3 w1 = float3(vn3(p * 1.1f + float3(0.0f, 0.0f, t * 0.31f)),
                             vn3(p * 1.1f + float3(5.2f, 1.3f, 2.8f - t * 0.27f)),
                             vn3(p * 1.1f + float3(1.7f, 9.2f, 4.1f + t * 0.23f)));
    const float3 q2 = p * 1.7f + s * 1.8f * (w1 - 0.5f);
    const float3 w = float3(vn3(q2 + float3(3.1f, 0.0f, t * 0.42f)), vn3(q2 + float3(0.0f, 7.4f, -t * 0.37f)),
                            vn3(q2 + float3(8.3f, 2.2f, t * 0.33f)));
    const float sw = vn3(p * 2.1f + s * 2.8f * (w - 0.5f));
    // Streaks (only where the bubble is big enough on screen to show them without grain), dragged along by the flow.
    const float fine = vn3(p * 6.3f + s * 4.0f * (w - 0.5f) + float3(0.0f, t * 0.18f, 0.0f));
    const float up = -N.y;  // +1 at the top
    float d = b.f.x * (1.0f - 0.42f * clamp(P.drain, 0.0f, 1.5f) * up);  // drained: thin on top, thick below
    const float streaks = 0.18f * smoothstep(12.0f, 50.0f, b.a.z);
    d *= max(0.05f, 1.0f + min(P.swirl, 2.0f) * (0.6f * (sw - 0.5f) + streaks * (fine - 0.5f)));
    // A coming pop: a black film (too thin to reflect) creeps down from the top.
    const float cap = 1.05f - 1.25f * b.f.y;
    d *= 1.0f - 0.95f * smoothstep(cap, cap + 0.3f, up);
    return d;
}

// The light along the reflected ray R (linear): the visuals Dpth behind (rays towards the screen), else the room in
// front (the visuals mirrored and soft, a sky above); `win` the window's light along it.
static float3 lightAlong(float3 R, float2 uv, constant BubP& P, texture2d<float> frame, thread float& win) {
    constexpr sampler tri(filter::linear, mip_filter::linear, address::clamp_to_edge);
    float3 behind = 0.0f, room = 0.0f;
    const float k = smoothstep(-0.25f, 0.2f, R.z);
    if (k < 1.0f) {
        float2 off = R.xy / max(-R.z, 0.3f) * P.depthPx;
        const float lo = length(off);
        if (lo > P.size.y) off *= P.size.y / lo;
        const float2 u = uv + off / P.size;
        const float beyond = max(max(-u.x, u.x - 1.0f), max(-u.y, u.y - 1.0f));
        behind = pow(frame.sample(tri, u, level(1.5f)).rgb, 2.2f) * mix(0.05f, 1.0f, 1.0f - smoothstep(0.0f, 0.1f, beyond));
        // (The space between the bubbles and the visuals is lit a little too, so rims read over black.)
        behind += P.light.rgb * (0.05f + 0.05f * P.rim);
    }
    if (k > 0.0f) {
        const float2 u = float2(0.5f - 0.48f * R.x, 0.5f + 0.48f * R.y);  // mirrored
        room = pow(frame.sample(tri, u, level(4.5f)).rgb, 2.2f) * 0.6f +
               P.light.rgb * (0.04f + 0.34f * smoothstep(-0.3f, 1.0f, -R.y));
    }
    // A soft, round light up and to the left, in front (no window panes: Peter 2026-11-26).
    win = 0.0f;
    const float3 W = normalize(float3(-0.45f, -0.52f, 0.73f));
    const float along = dot(R, W);
    if (along > 0.2f) {
        const float3 ex = normalize(float3(W.z, 0.0f, -W.x));
        const float3 ey = cross(W, ex);
        const float u = dot(R, ex) / along, v = dot(R, ey) / along;
        const float r = length(float2(u / 0.2f, v / 0.16f));
        win = ((1.0f - smoothstep(0.45f, 1.15f, r)) * 3.2f + 0.2f * exp(-(u * u + v * v) * 7.0f)) * P.spec;
    }
    return mix(behind, room, k);
}

// The heart (Inigo Quilez's exact distance): point at the origin, lobes up (y up), 1.1 high, 1.2 wide.
static float sdHeart(float2 p) {
    p.x = abs(p.x);
    if (p.y + p.x > 1.0f) return length(p - float2(0.25f, 0.75f)) - 0.35355339f;
    const float2 q = p - 0.5f * max(p.x + p.y, 0.0f);
    return sqrt(min(dot(p - float2(0.0f, 1.0f), p - float2(0.0f, 1.0f)), dot(q, q))) * sign(p.x - p.y);
}


// ---- the ruby heart (kind 1): a thick cushioned heart (the 2D heart extruded, thicker towards the middle, edges
// rounded), its normals snapped to 40 directions so it reads as a cut gem. Heart units: 1.1 high, centered.
static float sdRuby(float3 P) {
    const float sd2 = sdHeart(float2(P.x, P.y + 0.55f));
    const float h = 0.10f + 0.13f * saturate(-sd2 / 0.32f);
    const float2 w = float2(sd2 + 0.07f, abs(P.z) - h);
    return min(max(w.x, w.y), 0.0f) + length(max(w, 0.0f)) - 0.07f;
}

// ---- other cuts (Shape, engine::bubbles::Cut; Peter 2026-12-05): a 2D outline (y up, centered, about the heart's
// size) made into a stone with a shallow crown and a flat table in front and a deeper pavilion behind, pointed towards
// the middle (so light bounces round inside, as in a cut gem). Inigo Quilez's 2D distances.
static float sdUnevenCapsule(float2 p, float r1, float r2, float h) {
    p.x = abs(p.x);
    const float b = (r1 - r2) / h, a = sqrt(1.0f - b * b), k = dot(p, float2(-b, a));
    if (k < 0.0f) return length(p) - r1;
    if (k > a * h) return length(p - float2(0.0f, h)) - r2;
    return dot(p, float2(a, b)) - r1;
}
static float sdVesica(float2 p, float r, float d) {
    p = abs(p);
    const float b = sqrt(r * r - d * d);
    return ((p.y - b) * d > p.x * b) ? length(p - float2(0.0f, b)) : length(p - float2(-d, 0.0f)) - r;
}
static float sdStar5(float2 p, float r, float rf) {
    const float2 k1 = float2(0.809016994375f, -0.587785252292f), k2 = float2(-k1.x, k1.y);
    p.x = abs(p.x);
    p -= 2.0f * max(dot(k1, p), 0.0f) * k1;
    p -= 2.0f * max(dot(k2, p), 0.0f) * k2;
    p.x = abs(p.x);
    p.y -= r;
    const float2 ba = rf * float2(-k1.y, k1.x) - float2(0.0f, 1.0f);
    const float h = clamp(dot(p, ba) / dot(ba, ba), 0.0f, r);
    return length(p - ba * h) * sign(p.y * ba.x - p.x * ba.y);
}
// The outline of cut c (1 round, 2 oval, 3 pear, 4 emerald (a step cut's octagon), 5 marquise, 6 star).
static float sdOutline(float2 p, int c) {
    if (c == 2) {  // oval, upright: a scaled circle (close enough to a distance for a gem's rounded edge)
        const float2 ab = float2(0.47f, 0.64f);
        return (length(p / ab) - 1.0f) * min(ab.x, ab.y);
    }
    if (c == 3) return sdUnevenCapsule(p - float2(0.0f, -0.24f), 0.40f, 0.03f, 0.84f);  // pear, point up
    if (c == 4) {  // emerald cut: a rectangle with its corners cut off
        const float2 q = abs(p) - float2(0.42f, 0.58f);
        const float box = length(max(q, 0.0f)) + min(max(q.x, q.y), 0.0f);
        return max(box, (abs(p.x) + abs(p.y) - (0.42f + 0.58f - 0.17f)) * 0.70710678f);
    }
    if (c == 5) return sdVesica(p, 0.80f, 0.47f);  // marquise: pointed at both ends
    if (c == 6) return sdStar5(p - float2(0.0f, -0.04f), 0.64f, 0.52f);
    return length(p) - 0.58f;  // round
}
static float sdGem(float3 P, int c) {
    if (c <= 0) return sdRuby(P);
    const float sd2 = sdOutline(P.xy, c);
    const float in = saturate(-sd2);
    float hf, hb;
    if (c == 4) {
        // An emerald (step) cut: bands running round parallel to the outline, each flatter than the last (three on the
        // crown up to a wide table, three on the pavilion down to a keel); the outline's straight sides make each band
        // a flat facet.
        hf = min(0.03f + min(in, 0.05f) * 1.0f + clamp(in - 0.05f, 0.0f, 0.05f) * 0.6f +
                     clamp(in - 0.10f, 0.0f, 0.05f) * 0.3f, 0.125f);
        hb = 0.03f + min(in, 0.08f) * 1.2f + clamp(in - 0.08f, 0.0f, 0.10f) * 0.8f + max(in - 0.18f, 0.0f) * 0.5f;
    } else if (c == 6) {
        // A star: ridged arms (the outline's straight edges), a small table in the middle.
        hf = min(0.05f + 0.55f * in, 0.15f);
        hb = min(0.05f + 1.10f * in, 0.34f);
    } else {
        // Brilliants (round, oval, pear, marquise): a crown sloping up to a table about half the stone's width, a
        // deep pavilion to a point (or a keel), so light coming in through the table bounces round inside.
        hf = min(0.03f + 0.60f * in, 0.17f);
        hb = min(0.03f + 0.85f * in, 0.45f);
    }
    const float2 w = float2(sd2 + 0.04f, P.z > 0.0f ? P.z - hf : -P.z - hb);
    return (min(max(w.x, w.y), 0.0f) + length(max(w, 0.0f))) * 0.8f - 0.04f;
}
static float3 rubyNormal(float3 P, int c) {
    const float e = 0.002f;
    const float2 k = float2(1.0f, -1.0f);
    const float3 n = normalize(k.xyy * sdGem(P + k.xyy * e, c) + k.yyx * sdGem(P + k.yyx * e, c) +
                               k.yxy * sdGem(P + k.yxy * e, c) + k.xxx * sdGem(P + k.xxx * e, c));
    // A step cut: its facets are flat already.
    if (c == 4) return n;
    if (c > 0 && c != 6) {
        // Brilliants: the slopes broken into facets round the stone (16 on the crown, 8 wider ones on the pavilion,
        // turned half a facet), the table and the girdle as they are.
        const float sectors = n.z >= 0.0f ? 16.0f : 8.0f;
        const float step = 6.2831853f / sectors;
        const float off = n.z >= 0.0f ? 0.0f : 0.5f * step;
        const float rxy = length(n.xy);
        if (rxy < 0.05f || rxy > 0.97f) return n;
        const float a = (floor((atan2(n.y, n.x) - off) / step) + 0.5f) * step + off;
        return normalize(float3(rxy * cos(a), rxy * sin(a), n.z));
    }
    // The heart (and the star): facets, the nearest of 40 directions spread evenly over the sphere (a Fibonacci spiral).
    float best = -2.0f;
    float3 f = n;
    for (int i = 0; i < 40; ++i) {
        const float z = 1.0f - (float(i) + 0.5f) * (2.0f / 40.0f);
        const float r = sqrt(max(1.0f - z * z, 0.0f));
        const float a = float(i) * 2.39996323f;
        const float3 v = float3(r * cos(a), r * sin(a), z);
        const float dd = dot(n, v);
        if (dd > best) {
            best = dd;
            f = v;
        }
    }
    return normalize(mix(n, f, 0.9f));
}

// Screen (x right, y up, z to the viewer) to the heart's own frame and back: the rock in the picture, then the turn.
static float3 toHeart(float3 v, float4 c) {
    const float3 a = float3(c.z * v.x + c.w * v.y, -c.w * v.x + c.z * v.y, v.z);
    return float3(c.x * a.x - c.y * a.z, a.y, c.y * a.x + c.x * a.z);
}
static float3 toScreen(float3 v, float4 c) {
    const float3 a = float3(c.x * v.x + c.y * v.z, v.y, -c.y * v.x + c.x * v.z);
    return float3(c.z * a.x - c.w * a.y, c.w * a.x + c.z * a.y, a.z);
}
// Upright (o.z > .5: the stage's prism, a diamond hanging with its table up; o.w its tip towards the viewer): the
// stone's own axis (z, through the table) up the picture, tipped towards the viewer, turned about it by c.xy (the
// spin). Otherwise as above.
static float3 toGem(float3 v, float4 c, float4 o) {
    if (o.z < 0.5f) return toHeart(v, c);
    const float ct = cos(o.w), st = sin(o.w);
    const float3 ez = float3(0.0f, ct, st), ey = float3(0.0f, st, -ct);
    const float3 gx = c.x * float3(1.0f, 0.0f, 0.0f) + c.y * ey, gy = -c.y * float3(1.0f, 0.0f, 0.0f) + c.x * ey;
    return float3(dot(v, gx), dot(v, gy), dot(v, ez));
}
static float3 fromGem(float3 v, float4 c, float4 o) {
    if (o.z < 0.5f) return toScreen(v, c);
    const float ct = cos(o.w), st = sin(o.w);
    const float3 ez = float3(0.0f, ct, st), ey = float3(0.0f, st, -ct);
    const float3 gx = c.x * float3(1.0f, 0.0f, 0.0f) + c.y * ey, gy = -c.y * float3(1.0f, 0.0f, 0.0f) + c.x * ey;
    return v.x * gx + v.y * gy + v.z * ez;
}

static float4 rubyHeart(BubI b, float2 d, float2 uv, float4 dst, constant BubP& P, texture2d<float> frame,
                        texture2d<float> dist) {
    const float R = b.a.z * (1.0f + 0.07f * b.m.z);  // the heartbeat swells it
    const int cut = int(b.h.w + 0.5f);
    const float ior = b.f.x > 1.0f ? b.f.x : 1.76f, disp = b.f.y;
    // A pale stone (diamond) lets nearly everything through: little colored glow of its own.
    const float tinted = 1.0f - min(b.h.r, min(b.h.g, b.h.b));
    const float S = 1.8f * R;                         // px per heart unit
    const float alpha = b.a.w * P.opacity * unhidden(b, 0.0f, uv, P, dist);
    // The heart's turn (about its vertical axis) and rock (in the picture), applied to the ray (screen: x right, y up,
    // z towards the viewer; orthographic).
    const float cy = cos(b.m.x), sy = sin(b.m.x), cr = cos(b.m.y), sr = sin(b.m.y);
    const float4 rot = float4(cy, sy, cr, sr);
    float3 ro = toGem(float3(d.x / S, -d.y / S, 1.5f), rot, b.o);
    const float3 rd = toGem(float3(0.0f, 0.0f, -1.0f), rot, b.o);
    // To the surface (a little cautious: the thickness isn't an exact distance).
    float t = 0.0f, closest = 1e9f;
    bool hit = false;
    for (int i = 0; i < 64; ++i) {
        const float sd = sdGem(ro + rd * t, cut);
        closest = min(closest, sd);
        if (sd < 0.0005f) {
            hit = true;
            break;
        }
        t += sd * 0.8f;
        if (t > 3.0f) break;
    }
    const float cov = hit ? 1.0f : saturate(0.5f - closest * S);
    if (cov <= 0.0f || alpha <= 0.0f) discard_fragment();
    if (!hit) {
        // The antialiased edge: a dark rim.
        return float4(mix(dst.rgb, dst.rgb * 0.4f + b.h.rgb * 0.1f, cov * alpha), dst.a);
    }
    const float3 p0 = ro + rd * t;
    const float3 n0 = rubyNormal(p0, cut);
    const float eta = 1.0f / ior;
    // In: refract; through the stone to where it leaves; out (or a bounce inside, then out).
    float3 dir = refract(rd, n0, eta);
    if (dot(dir, dir) < 1e-6f) dir = reflect(rd, n0);
    float3 q = p0 + dir * 0.01f;
    float len = 0.0f;
    float3 outDir = dir;
    float inner = 0.0f;
    const float3 Lh = toGem(normalize(float3(-0.45f, 0.55f, 0.7f)), rot, b.o);
    for (int bounce = 0; bounce < 2; ++bounce) {
        float s = 0.0f;
        for (int i = 0; i < 40; ++i) {
            const float sd = sdGem(q + dir * s, cut);
            if (sd > -0.0005f && s > 0.02f) break;
            s += max(-sd * 0.8f, 0.006f);
            if (s > 2.0f) break;
        }
        q += dir * s;
        len += s;
        const float3 n1 = rubyNormal(q, cut);
        const float3 o = refract(dir, -n1, ior);
        inner += pow(saturate(dot(reflect(dir, -n1), Lh)), 30.0f);  // facets lit from inside
        if (dot(o, o) > 1e-6f) {
            outDir = o;
            break;
        }
        dir = reflect(dir, -n1);  // total internal reflection: once more round
        q += dir * 0.01f;
        outDir = dir;
    }
    // What it sees: the visuals behind, displaced by the ray's sideways travel and its way out (screen px), each color
    // a touch further than the last (dispersion).
    const float3 travel = fromGem(q - p0, rot, b.o) * S;
    const float3 os = fromGem(outDir, rot, b.o);
    const float2 shift = float2(travel.x, -travel.y) + float2(os.x, -os.y) * (P.depthPx * 0.6f + 0.5f * R) * P.bend;
    constexpr sampler lin(filter::linear, mip_filter::linear, address::clamp_to_edge);
    float3 seen;
    seen.r = frame.sample(lin, uv + shift * 1.00f / P.size, level(0.5f)).r;
    seen.g = frame.sample(lin, uv + shift * (1.0f + disp) / P.size, level(0.5f)).g;
    seen.b = frame.sample(lin, uv + shift * (1.0f + 2.0f * disp) / P.size, level(0.5f)).b;
    seen = pow(seen, 2.2f);
    // Ruby: absorbs green and blue along the path (h: the stone's color, linear), so thick parts are deep red.
    const float3 sigma = -log(max(b.h.rgb, float3(0.002f))) * 1.3f;
    // (lit through from behind as well: a ruby glows even over dark visuals)
    const float3 through = (seen * 1.5f + b.h.rgb * 0.22f * tinted) * exp(-sigma * len) +
                           b.h.rgb * (0.10f * tinted + 0.6f * inner) +
                           float3(1.0f, 0.75f, 0.78f) * 0.25f * inner * inner;
    // The surface: Fresnel (n 1.76: 7.6 % head on), the room and the soft light, and hard sparkles on the facets.
    const float3 nS = fromGem(n0, rot, b.o);
    const float3 Nsc = float3(nS.x, -nS.y, nS.z);  // y down, for the shared reflection
    const float3 Rv = float3(2.0f * Nsc.z * Nsc.xy, 2.0f * Nsc.z * Nsc.z - 1.0f);
    float win;
    const float3 env = lightAlong(Rv, uv, P, frame, win);
    const float cosI = saturate(nS.z);
    const float F0 = (ior - 1.0f) * (ior - 1.0f) / ((ior + 1.0f) * (ior + 1.0f));  // ruby 7.6 %, diamond 17 %
    const float F = F0 + (1.0f - F0) * pow(1.0f - cosI, 5.0f);
    const float3 L1 = normalize(float3(-0.45f, -0.55f, 0.7f)), L2 = normalize(float3(0.55f, -0.25f, 0.8f));
    const float3 L3 = normalize(float3(0.1f, 0.6f, 0.8f));
    const float spark = pow(saturate(dot(Rv, L1)), 70.0f) * 7.0f + pow(saturate(dot(Rv, L2)), 40.0f) * 2.0f +
                        pow(saturate(dot(Rv, L3)), 50.0f) * 1.2f;
    float3 col = through * (1.0f - F) + F * (env + P.light.rgb * win) * 1.2f + P.light.rgb * spark;
    if (b.o.z > 0.5f) {
        // The stage's prism, lit by the beams meeting in it: its fire, each facet flashing a color of the spectrum
        // (where the light leaves it, turning as it turns), over a soft white glow.
        const float hue = fract(dot(outDir, float3(2.1f, 1.3f, 1.7f)) * 1.3f + b.m.x * 0.5f);
        const float3 fire = saturate(abs(fmod(hue * 6.0f + float3(0.0f, 4.0f, 2.0f), 6.0f) - 3.0f) - 1.0f);
        const float flash = pow(0.5f + 0.5f * sin(dot(outDir, float3(9.0f, 7.0f, 5.0f)) + b.m.x * 3.0f), 4.0f);
        col += b.m.w * (fire * (0.35f + 2.2f * inner) * flash * 1.6f + float3(0.9f, 0.95f, 1.0f) * (0.12f + 0.5f * inner));
    } else {
        // The drop's flare: the stone lights up from inside.
        col += b.h.rgb * (1.3f * b.m.w) * (0.5f + inner) + float3(1.0f, 0.7f, 0.7f) * 0.6f * b.m.w * inner;
    }
    col = pow(max(col, 0.0f), 1.0f / 2.2f);
    const float k = cov * alpha;
    float a = dst.a;
    if (P.opaque != 0) a = max(a, k);
    return float4(mix(dst.rgb, saturate(col), k), a);
}

fragment float4 bubble_fs(BubOut in [[stage_in]], float4 dst [[color(0)]], constant BubI* B [[buffer(0)]],
                          constant BubP& P [[buffer(1)]], texture2d<float> frame [[texture(0)]],
                          texture2d<float> dist [[texture(1)]]) {
    const BubI b = B[in.iid];
    const float2 d = in.local;
    if (P.kind == 1) return rubyHeart(b, d, in.position.xy / P.size, dst, P, frame, dist);
    const float rho = length(d);
    const float th = atan2(d.y, d.x);
    // Shared walls: cut at the plane where the spheres meet; the owner draws the wall (the other gives it a pixel).
    // s[i]: pixels past wall i's plane; keep[i]: this bubble's side of it.
    float s[3] = {0.0f, 0.0f, 0.0f}, keep[3] = {1.0f, 1.0f, 1.0f};
    float modeK = 1.0f;
    for (int i = 0; i < 3; ++i) {
        const float4 w = b.w[i];
        if (w.w == 0.0f) continue;
        s[i] = dot(d, w.xy) - w.z;
        keep[i] = w.w > 0.0f ? saturate(0.5f - s[i]) : saturate(-0.5f - s[i]);
        // Near a wall the outline is the plain sphere, so both bubbles' edges meet the wall's ends at the same point.
        modeK = min(modeK, saturate(abs(s[i]) / (0.4f * b.a.z)));
    }
    const bool heart = b.h.z > 0.0f;
    if (heart) modeK *= 0.4f;  // a heart wobbles less, so its outline stays a heart
    const float R = b.a.z * (1.0f + modeK * (b.m.x * cos(2.0f * th) + b.m.y * sin(2.0f * th) +
                                             b.m.z * cos(3.0f * th) + b.m.w * sin(3.0f * th)));
    // Bray: the outline's distance from the center along this pixel's ray (the sphere: R); edge: pixels to the outline.
    float Bray = R, edge = R - rho;
    if (heart) {
        // Half of a heart: the sphere drawn out to the heart's point (the convex hull of the circle and the point: the
        // circle and its two tangents from the point), then cut at the wall like any cluster. Shaded as a sphere
        // stretched along each ray (normals radial, q = rho / Bray), so the film has no crease from the lobe to the point.
        const float2 T = b.h.xy;
        const float L = length(T);
        if (L > b.a.z * 1.02f && rho > 1e-4f) {
            const float phi = acos(clamp(b.a.z / L, 0.0f, 1.0f));  // the tangent points, either side of the point
            const float2 u = T / L;
            const float psi = atan2(u.x * d.y - u.y * d.x, dot(u, d));  // this ray's angle from the point's
            const float ap = sqrt(psi * psi + 0.0006f);              // |psi|, rounded so the point's ray has no kink
            if (ap < phi) {
                const float c = cos(phi - ap);
                Bray = R / max(c, 1e-3f);
                edge = (Bray - rho) * c;  // across the tangent line
            }
        }
    }
    const float depth = edge;
    float cov = saturate(depth + 0.5f) * keep[0] * keep[1] * keep[2];
    float wall = 0.0f, wallT = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float4 w = b.w[i];
        if (!(w.w > 0.0f)) continue;
        const float t = dot(d, float2(-w.y, w.x));
        float line = saturate(1.25f - abs(s[i])) * saturate(w.w - abs(t) + 0.5f);
        if (heart) {
            // A heart's wall runs from its top down to the point.
            const float tp = dot(b.h.xy, float2(-w.y, w.x));
            const float lo = min(-w.w, tp), hi = max(w.w, tp);
            line = saturate(1.25f - abs(s[i])) * saturate(min(t - lo, hi - t) + 0.5f) * saturate(edge + 1.0f);
        }
        // A wall ends where it meets this bubble's other walls (three walls meet at one point).
        for (int j = 0; j < 3; ++j)
            if (j != i) line *= keep[j];
        if (line > wall) {
            wall = line;
            wallT = t / w.w;
        }
    }
    if (cov <= 0.0f && wall <= 0.0f) discard_fragment();
    constexpr sampler lin(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float2 uv = in.position.xy / P.size;
    const float q = min(rho / max(Bray, 1e-3f), 0.9995f);
    const float2 dir = rho > 1e-4f ? d / rho : float2(0.0f);
    const float2 nxy = dir * q;
    const float nz = sqrt(max(1.0f - q * q, 0.0f));
    const float alpha = b.a.w * P.opacity * unhidden(b, nz, uv, P, dist);
    if (alpha <= 0.0f) discard_fragment();
    const float3 Nf = float3(nxy, nz), Nb = float3(nxy, -nz);
    // The films' thickness and their interference reflectance (Rim widens the Fresnel band at the edge).
    const float cosI = pow(max(nz, 1e-4f), 1.0f + 0.8f * P.rim);
    float3 Rf = filmRGB(filmAt(Nf, b, P), cosI), Rb = filmRGB(filmAt(Nb, b, P), cosI);
    const float3 grayF = (Rf.r + Rf.g + Rf.b) / 3.0f, grayB = (Rb.r + Rb.g + Rb.b) / 3.0f;
    Rf = max(grayF + (Rf - grayF) * P.iris * 1.6f, 0.0f);
    Rb = max(grayB + (Rb - grayB) * P.iris * 1.6f, 0.0f);
    // A pop: the film is gone within an angle of the tear that grows to pi (accelerating out of the tear, as the
    // hole's rim does); the hole's edge is ragged, its rim a band of gathered liquid breaking into beads, and a ripple
    // runs through the film just ahead of it (Peter 2026-11-26: a smooth cap read as a scroll through the bubble).
    float rimF = 0.0f, rimB = 0.0f;
    if (b.p.x >= 0.0f) {
        const float u = saturate(b.p.x / P.popSec);
        const float hole = M_PI_F * 1.12f * (0.25f * u + 0.75f * u * u * (3.0f - 2.0f * u));
        const float3 T = b.p.yzw;
        const float3 e1 = normalize(abs(T.z) < 0.9f ? cross(T, float3(0.0f, 0.0f, 1.0f)) : cross(T, float3(1.0f, 0.0f, 0.0f)));
        const float3 e2 = cross(T, e1);
        const float seed = b.f.z;
        float kk[2], rr[2];
        const float3 Ns[2] = {Nf, Nb};
        for (int side = 0; side < 2; ++side) {
            const float3 N = Ns[side];
            const float a = acos(clamp(dot(N, T), -1.0f, 1.0f));
            const float az = atan2(dot(N, e2), dot(N, e1));
            // Ragged: the edge runs ahead in irregular tongues and lags in flaps around the tear (noise round the tear,
            // the tongues shrinking again as the last of the film closes, so it never ends in a star).
            const float3 ring = float3(cos(az), sin(az), 0.0f) * 2.2f + float3(seed, seed * 0.7f, seed * 1.3f);
            const float rag = 2.0f * (0.65f * vn3(ring) + 0.35f * vn3(ring * 2.3f + 5.1f)) - 1.0f;
            const float h = hole + 0.22f * rag * sin(min(hole, M_PI_F));
            kk[side] = smoothstep(h - 0.02f, h + 0.04f, a);
            // The rim: thicker as it gathers liquid, beaded.
            const float wdt = 0.05f + 0.07f * u;
            const float beads = 0.8f + 0.2f * sin(23.0f * az + 3.7f * seed + 9.0f * a);
            rr[side] = exp(-sq((a - h) / wdt)) * beads * (1.15f - 0.55f * u);
            // A ripple in the film just ahead of the rim (the film shudders as the tension goes).
            const float ahead = a - h;
            const float rip = ahead > 0.0f ? exp(-ahead / 0.3f) * sin(ahead * 38.0f) : 0.0f;
            kk[side] *= 1.0f + 0.45f * rip;
        }
        Rf *= kk[0];
        Rb *= kk[1];
        rimF = rr[0];
        rimB = rr[1];
    }
    // What each film reflects: the front a convex mirror, the back (seen from inside) a concave one.
    const float3 RvF = float3(2.0f * nz * nxy, 2.0f * nz * nz - 1.0f);
    const float3 RvB = float3(-2.0f * nz * nxy, 2.0f * nz * nz - 1.0f);
    float winF, winB;
    const float3 LF = lightAlong(RvF, uv, P, frame, winF), LB = lightAlong(RvB, uv, P, frame, winB);
    // (The room's reflection fades a little towards the middle, which stays clear; the window does not.)
    const float fade = 0.4f + 0.6f * smoothstep(0.1f, 0.8f, q);
    const float gain = 2.0f;
    const float3 refl = gain * (Rf * (LF * fade + P.light.rgb * winF) +
                                0.75f * (1.0f - Rf) * Rb * (LB * fade + P.light.rgb * winB));
    const float3 T = saturate(1.0f - Rf) * saturate(1.0f - Rb);
    // Through the shell: the visuals shift a little, most at the rim (added to what is there, other bubbles included).
    const float2 off = dir * (P.bend * b.a.z * 0.045f * q * q * q * q);
    const float3 shifted = frame.sample(lin, uv + off / P.size, level(0.0f)).rgb;
    const float3 here = frame.sample(lin, uv, level(0.0f)).rgb;
    const float3 under = max(dst.rgb + (shifted - here) * saturate(cov), 0.0f);
    float3 col = pow(under, 2.2f) * T + refl;
    // The torn rim: a thick ring of liquid catching the light.
    const float3 rimLight = LF * 0.5f + P.light.rgb * (0.35f + 0.5f * winF);
    col += (rimF + 0.6f * rimB) * rimLight;
    // A cluster's wall seen edge-on: a film at grazing incidence, bright, its color from its thickness.
    if (wall > 0.0f) {
        const float wn = b.f.x * (0.75f + 0.25f * sin(wallT * 2.7f + b.f.z));
        const float3 rw = filmRGB(wn, 0.08f);
        float wwin;
        const float3 lw = lightAlong(float3(0.0f, 0.0f, -1.0f), uv, P, frame, wwin) * 0.8f + P.light.rgb * 0.18f;
        col = mix(col, pow(under, 2.2f) * 0.55f + rw * lw * 1.4f, wall * 0.9f);
    }
    col = pow(max(col, 0.0f), 1.0f / 2.2f);
    const float k = saturate(max(cov, wall)) * alpha;
    float a = dst.a;
    if (P.opaque != 0) a = max(a, k * saturate(0.15f + 2.0f * dot(refl, float3(0.33f))));
    return float4(mix(dst.rgb, saturate(col), k), a);
}

// ---- the spray: tiny lenses (the visuals upside down in each) with a glint
struct DropI { float cx, cy, r, alpha; };
struct DropOut { float4 position [[position]]; float2 local; float r [[flat]]; float alpha [[flat]]; };
vertex DropOut droplet_vs(uint vid [[vertex_id]], uint iid [[instance_id]], constant DropI* D [[buffer(0)]],
                          constant BubP& P [[buffer(1)]]) {
    const DropI d = D[iid];
    const float2 corner[6] = {float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1)};
    const float ext = d.r + 1.5f;
    const float2 local = corner[vid] * ext;
    const float2 px = float2(d.cx, d.cy) + local;
    DropOut o;
    o.position = float4(px.x / P.size.x * 2.0f - 1.0f, 1.0f - px.y / P.size.y * 2.0f, 0.0f, 1.0f);
    o.local = local;
    o.r = d.r;
    o.alpha = d.alpha;
    return o;
}
fragment float4 droplet_fs(DropOut in [[stage_in]], float4 dst [[color(0)]], constant BubP& P [[buffer(1)]],
                           texture2d<float> frame [[texture(0)]]) {
    constexpr sampler lin(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float rho = length(in.local);
    const float cov = saturate(in.r - rho + 0.5f) * in.alpha * P.opacity;
    if (cov <= 0.0f) discard_fragment();
    const float2 uv = in.position.xy / P.size;
    const float2 q = in.local / max(in.r, 0.5f);
    const float3 lens = frame.sample(lin, uv - q * in.r * 4.0f / P.size, level(1.0f)).rgb * 0.8f;
    const float glint = exp(-dot(q + 0.4f, q + 0.4f) * 5.0f);
    const float3 col = lens + P.light.rgb * glint * 0.9f;
    return float4(mix(dst.rgb, saturate(col), cov), dst.a);
}
)MSL";

struct BubP {
    float size[2];
    float iris, swirl, drain, bend, spec, rim, depthPx, opacity, popSec;
    int32_t opaque;
    int32_t kind;
    int32_t occlude;
    int32_t pad[2];  // light is a float4: 16-byte aligned in MSL
    float light[4];
};
static_assert(sizeof(BubP) == 80, "BubP must match the MSL struct");

// The CPU copy of the shader's tables.
constexpr double kLambda[10] = {406.0, 438.0, 470.0, 502.0, 534.0, 566.0, 598.0, 630.0, 662.0, 694.0};
constexpr double kCmf[10][3] = {{0.0107, -0.0103, 0.0762}, {0.0497, -0.0629, 0.5459}, {-0.0381, 0.0150, 0.4333},
                                {-0.1638, 0.2226, 0.0704}, {-0.1664, 0.4557, -0.0418}, {0.1998, 0.3508, -0.0505},
                                {0.5712, 0.0775, -0.0255}, {0.4243, -0.0385, -0.0064}, {0.1041, -0.0105, -0.0014},
                                {0.0084, 0.0006, -0.0003}};

MTL::RenderPipelineState* makePso(MTL::Device* dev, MTL::Library* lib, const char* vs, const char* fs, const char* label) {
    MTL::Function* v = loadFunction(lib, vs);
    MTL::Function* f = loadFunction(lib, fs);
    MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
    d->setLabel(NS::String::string(label, NS::UTF8StringEncoding));
    d->setVertexFunction(v);
    d->setFragmentFunction(f);
    d->colorAttachments()->object(0)->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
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

MTL::RenderCommandEncoder* pass(MTL::CommandBuffer* cmd, MTL::Texture* target, MTL::LoadAction load, const char* label) {
    MTL::RenderPassDescriptor* rp = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* a = rp->colorAttachments()->object(0);
    a->setTexture(target);
    a->setLevel(0);
    a->setLoadAction(load);
    a->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, rp);
    enc->setLabel(NS::String::string(label, NS::UTF8StringEncoding));
    return enc;
}

// The shader's parameters from a look (kind soap, nothing occluded).
BubP bubParams(const BubbleLook& look, bool trackAlpha, float W, float H) {
    auto fin = [](float v, float lo, float hi, float fb) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fb; };
    BubP p{};
    p.size[0] = W;
    p.size[1] = H;
    p.iris = fin(look.iris, 0.0f, 3.0f, 1.0f);
    p.swirl = fin(look.swirl, 0.0f, 3.0f, 1.0f);
    p.drain = fin(look.drain, 0.0f, 4.0f, 1.0f);
    p.bend = fin(look.bend, 0.0f, 4.0f, 1.0f);
    p.spec = fin(look.spec, 0.0f, 4.0f, 1.0f);
    p.rim = fin(look.rim, 0.0f, 3.0f, 1.0f);
    p.depthPx = fin(look.depth, 0.0f, 4.0f, 0.3f) * H;
    p.opacity = fin(look.opacity, 0.0f, 1.0f, 0.0f);
    p.popSec = float(engine::bubbles::kPopSeconds);
    p.opaque = trackAlpha && look.opaque ? 1 : 0;
    // The light: white, tinted a little towards the ColorMap's color (linear, kept about as bright).
    {
        const float tint = fin(look.tint, 0.0f, 1.0f, 0.2f);
        float c[3], mx = 1e-3f;
        for (int k = 0; k < 3; ++k) {
            c[k] = std::pow(fin(look.tintColor[k], 0.0f, 1.0f, 1.0f), 2.2f);
            mx = std::max(mx, c[k]);
        }
        for (int k = 0; k < 3; ++k) p.light[k] = 1.0f + (c[k] / mx - 1.0f) * tint;
        p.light[3] = 1.0f;
    }
    return p;
}

}  // namespace

void filmReflectance(double nm, double cosI, double rgb[3]) {
    const double n = 1.33;
    cosI = std::isfinite(cosI) ? std::clamp(cosI, 1e-4, 1.0) : 1.0;
    nm = std::isfinite(nm) ? std::max(nm, 0.0) : 0.0;
    const double cosT = std::sqrt(1.0 - (1.0 - cosI * cosI) / (n * n));
    const double rs = (cosI - n * cosT) / (cosI + n * cosT), rp = (n * cosI - cosT) / (n * cosI + cosT);
    const double R0 = std::min(0.5 * (rs * rs + rp * rp), 0.9999);
    const double F = 4.0 * R0 / ((1.0 - R0) * (1.0 - R0));
    const double opd = 2.0 * n * nm * cosT;
    rgb[0] = rgb[1] = rgb[2] = 0;
    for (int k = 0; k < 10; ++k) {
        const double s = std::sin(3.141592653589793 * opd / kLambda[k]);
        const double R = F * s * s / (1.0 + F * s * s);
        for (int c = 0; c < 3; ++c) rgb[c] += kCmf[k][c] * R;
    }
    for (int c = 0; c < 3; ++c) rgb[c] = std::max(rgb[c], 0.0);
}

BubbleGpu bubbleGpu(const engine::bubbles::Sim& sim, std::size_t i, const BubbleLook& look, double H) {
    using engine::bubbles::Sim;
    const auto& all = sim.bubbles();
    const engine::bubbles::Bubble& b = all[i];
    BubbleGpu g{};
    const double r = Sim::drawnRadius(b);
    g.a[0] = float(b.x * H);
    g.a[1] = float(b.y * H);
    g.a[2] = float(std::max(0.5, r * H));
    const double grow = std::clamp(b.grow, 0.0, 1.0);
    g.a[3] = float(std::min(1.0, grow / 0.35));
    if (sim.settings().kind == engine::bubbles::Kind::Ruby) {
        // A gem: its stone's color (ruby: sRGB .82, .04, .12 deep red; Tint pulls it towards the ColorMap's color),
        // refractive index and dispersion; its cut in h.w (the cut's number, engine::bubbles::Cut).
        // A stone of its own (the guests' gems: blowGem) keeps its cut and gem; one that leaves fades out a little
        // smaller (Sim::gemShown).
        const engine::bubbles::GemOptics op = engine::bubbles::gemOptics(sim.gemOfStone(b));
        const float* base = op.rgb;
        g.h[3] = float(int(sim.cutOfStone(b)));
        const double shown = sim.gemShown(b);
        g.a[2] = float(std::max(0.5, r * H * (0.85 + 0.15 * shown)));
        g.a[3] *= float(shown);
        g.f[0] = op.ior;
        g.f[1] = op.dispersion;
        const float tint = std::isfinite(look.tint) ? std::clamp(look.tint, 0.0f, 1.0f) : 0.0f;
        for (int k = 0; k < 3; ++k) {
            const float tc = std::isfinite(look.tintColor[k]) ? std::clamp(look.tintColor[k], 0.0f, 1.0f) : 1.0f;
            g.h[k] = std::pow(base[k] + (tc - base[k]) * tint, 2.2f);
        }
        auto fin = [](double v, double lo, double hi) { return float(std::isfinite(v) ? std::clamp(v, lo, hi) : 0.0); };
        g.m[0] = fin(std::fmod(b.spin, 2 * M_PI), -7.0, 7.0);
        g.m[1] = fin(b.roll, -3.2, 3.2);
        g.m[2] = fin(sim.pulse(), 0.0, 2.0);
        g.m[3] = fin(sim.flare(), 0.0, 1.0);
        g.f[2] = float(std::fmod(std::fabs(b.film), 1000.0));
        return g;
    }
    for (int k = 0; k < 4; ++k) g.m[k] = float(std::clamp(b.mode[std::size_t(k)], -0.2, 0.2));
    const float film = std::isfinite(look.film) ? std::clamp(look.film, 0.0f, 3000.0f) : 520.0f;
    g.f[0] = float(film * (0.55 + 0.45 * std::exp(-std::max(0.0, b.age) / 25.0)));  // the film thins as it ages
    g.f[1] = float(std::clamp(b.doom, 0.0, 1.0));
    g.f[2] = float(std::fmod(std::fabs(b.film), 1000.0));
    g.f[3] = float(std::fmod(std::max(0.0, b.age), 4096.0));
    g.p[0] = float(b.pop);
    g.p[1] = float(b.tear[0]);
    g.p[2] = float(b.tear[1]);
    g.p[3] = float(b.tear[2]);
    // Walls: where this sphere meets each bonded one (the plane at a from its center, the circle of radius rho).
    int nw = 0;
    for (std::uint32_t id : b.bond) {
        if (id == 0 || nw >= 3) continue;
        const engine::bubbles::Bubble* o = nullptr;
        for (const auto& c : all)
            if (c.id == id) o = &c;
        if (!o || (o->pop >= 0 && !(b.mate == o->id && b.pop >= 0))) continue;  // a heart's halves pop together
        const double ro = Sim::drawnRadius(*o);
        const double dx = o->x - b.x, dy = o->y - b.y, dist = std::hypot(dx, dy);
        if (!(dist > 1e-9) || dist >= r + ro || dist <= std::fabs(r - ro)) continue;
        const double a = (dist * dist + r * r - ro * ro) / (2.0 * dist);
        const double rho = std::sqrt(std::max(0.0, r * r - a * a));
        float* w = g.w[nw++];
        w[0] = float(dx / dist);
        w[1] = float(dy / dist);
        w[2] = float(a * H);
        w[3] = float(std::max(0.5, rho * H)) * (b.id < o->id ? 1.0f : -1.0f);
    }
    if (double tx, ty; sim.heartTip(b, tx, ty)) {
        g.h[0] = float(tx * H);
        g.h[1] = float(ty * H);
        g.h[2] = 1.0f;
    }
    return g;
}

BubblePipeline::BubblePipeline(SolidPipeline& solids) {
    MTL::Texture* half = solids.halfSharp();
    if (!half) throw std::runtime_error("no glass frost textures");
    device_ = half->device()->retain();
    width_ = std::max<uint32_t>(1, uint32_t(half->width()) * 2);
    height_ = std::max<uint32_t>(1, uint32_t(half->height()) * 2);
    if (solids.maxLive() > 0) {
        width_ = uint32_t(solids.target(0)->width());
        height_ = uint32_t(solids.target(0)->height());
    }
    init();
}

BubblePipeline::BubblePipeline(MTL::Device* device, uint32_t width, uint32_t height) {
    if (!device) throw std::runtime_error("no device");
    device_ = device->retain();
    width_ = std::max<uint32_t>(1, width);
    height_ = std::max<uint32_t>(1, height);
    init();
}

void BubblePipeline::init() {
    MTL::Library* lib = compileLibrary(device_, kBubbleShaders, "reforce.bubbles");
    copyPso_ = makePso(device_, lib, "bubble_full_vs", "bubble_copy_fs", "bubbles copy");
    bubblePso_ = makePso(device_, lib, "bubble_vs", "bubble_fs", "bubbles");
    dropletPso_ = makePso(device_, lib, "droplet_vs", "droplet_fs", "bubble spray");
    lib->release();
    MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, width_, height_, true);
    td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    td->setStorageMode(MTL::StorageModePrivate);
    copy_ = makeTexture(device_, td);
    if (!copy_) throw std::runtime_error("bubbles frame copy allocation failed");
    copy_->setLabel(NS::String::string("bubbles frame copy", NS::UTF8StringEncoding));
}

BubblePipeline::~BubblePipeline() {
    for (auto* p : {copyPso_, bubblePso_, dropletPso_})
        if (p) p->release();
    if (copy_) copy_->release();
    if (device_) device_->release();
}

void BubblePipeline::encodeComposite(MTL::CommandBuffer* cmd, MTL::Texture* output, const engine::bubbles::Sim& sim,
                                     const BubbleLook& look, bool trackAlpha, const std::vector<std::uint8_t>* only,
                                     bool spray, const BubbleOcclusion* occlusion) {
    if (!output || !(look.opacity > 0)) return;
    // Out of date (not one entry per bubble): draw none. Drawing them all would put the drone's hearts where its
    // camera does not see them, and draw the hearts in both the behind and the in-front pass.
    if (only && only->size() != sim.bubbles().size()) return;
    auto drawn = [&](std::size_t i) { return !only || (*only)[i] != 0; };
    bool any = spray && !sim.droplets().empty();
    for (std::size_t i = 0; i < sim.bubbles().size() && !any; ++i) any = drawn(i);
    if (!any) return;
    const float H = float(height_);
    // 1. The frame, copied with mips (the shift through the shell, the reflections).
    copyFrame(cmd, output);
    BubP p = bubParams(look, trackAlpha, float(width_), H);
    p.kind = int(sim.settings().kind);
    const bool occlude = occlusion && occlusion->dist && occlusion->at && occlusion->at->size() == sim.bubbles().size();
    p.occlude = occlude ? 1 : 0;
    // 2. The bubbles straight over the frame (each reads what is under it), then the spray.
    MTL::RenderCommandEncoder* enc = pass(cmd, output, MTL::LoadActionLoad, "bubbles");
    enc->setRenderPipelineState(bubblePso_);
    enc->setVertexBytes(&p, sizeof(p), 1);
    enc->setFragmentBytes(&p, sizeof(p), 1);
    enc->setFragmentTexture(copy_, 0);
    enc->setFragmentTexture(occlude ? occlusion->dist : copy_, 1);  // (copy_: bound, never read)
    {
        constexpr std::size_t kChunk = 4096 / sizeof(BubbleGpu);
        BubbleGpu chunk[kChunk];
        std::size_t n = 0;
        auto flush = [&]() {
            if (n == 0) return;
            enc->setVertexBytes(chunk, n * sizeof(BubbleGpu), 0);
            enc->setFragmentBytes(chunk, n * sizeof(BubbleGpu), 0);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(6), NS::UInteger(n));
            n = 0;
        };
        for (std::size_t i = 0; i < sim.bubbles().size(); ++i) {
            if (!drawn(i)) continue;
            chunk[n] = bubbleGpu(sim, i, look, double(H));
            if (occlude) {
                const auto& o = (*occlusion->at)[i];
                chunk[n].o[0] = std::isfinite(o[0]) ? std::max(0.0f, o[0]) : 0.0f;
                chunk[n].o[1] = std::isfinite(o[1]) ? std::clamp(o[1], 0.0f, 100.0f) : 0.0f;
            }
            ++n;
            if (n == kChunk) flush();
        }
        flush();
    }
    if (spray && !sim.droplets().empty()) {
        enc->setRenderPipelineState(dropletPso_);
        constexpr std::size_t kChunk = 4096 / sizeof(DropletGpu);
        DropletGpu chunk[kChunk];
        std::size_t n = 0;
        auto flush = [&]() {
            if (n == 0) return;
            enc->setVertexBytes(chunk, n * sizeof(DropletGpu), 0);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(6), NS::UInteger(n));
            n = 0;
        };
        for (const auto& d : sim.droplets()) {
            if (d.age <= 0) continue;  // the rim has not reached it yet
            const double life = std::max(1e-3, d.life);
            chunk[n++] = {float(d.x * H), float(d.y * H), float(std::max(0.6, d.r * H)),
                          float(std::clamp(1.0 - d.age / life, 0.0, 1.0))};
            if (n == kChunk) flush();
        }
        flush();
    }
    enc->endEncoding();
}

void BubblePipeline::copyFrame(MTL::CommandBuffer* cmd, MTL::Texture* output) {
    MTL::RenderCommandEncoder* enc = pass(cmd, copy_, MTL::LoadActionDontCare, "bubbles copy");
    enc->setRenderPipelineState(copyPso_);
    enc->setFragmentTexture(output, 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    enc->endEncoding();
    MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
    blit->generateMipmaps(copy_);
    blit->endEncoding();
}

BubbleGpu prismGemGpu(const engine::StageCamera& cam, const engine::stagefx::PrismGem& g, double W, double H) {
    const engine::dance::V3 s = engine::projectStage(cam, g.center);
    if (!std::isfinite(s.x) || !std::isfinite(s.y)) return {};
    // Its radius in pixels: the projection of a radius straight up at its center (the eye is about level with it).
    const engine::dance::V3 up = engine::projectStage(cam, g.center + engine::dance::V3{0.0f, g.radius, 0.0f});
    const double r = std::hypot((up.x - s.x) * W, (up.y - s.y) * H);
    return prismGemGpuAt(g, s.x * W, s.y * H, r, engine::dance::length(g.center - cam.eye));
}

BubbleGpu prismGemGpuAt(const engine::stagefx::PrismGem& g, double x, double y, double r, float d) {
    BubbleGpu b{};
    if (!std::isfinite(x) || !std::isfinite(y) || !(g.opacity > 0.0f) || !(g.radius > 0.0f)) return b;
    if (!std::isfinite(r) || r < 0.5) return b;
    const engine::bubbles::GemOptics op = engine::bubbles::gemOptics(engine::bubbles::Gem::Diamond);
    b.a[0] = float(x);
    b.a[1] = float(y);
    b.a[2] = float(r);
    b.a[3] = std::clamp(g.opacity, 0.0f, 1.0f);
    b.m[0] = std::isfinite(g.spin) ? std::fmod(g.spin, 6.2831853f) : 0.0f;
    b.m[3] = std::isfinite(g.flare) ? std::clamp(g.flare, 0.0f, 1.5f) : 0.0f;
    b.f[0] = op.ior;
    b.f[1] = op.dispersion;
    for (int k = 0; k < 3; ++k) b.h[k] = std::pow(op.rgb[k], 2.2f);
    b.h[3] = float(int(engine::bubbles::Cut::Round));
    b.o[0] = std::isfinite(d) ? d : 0.0f;
    b.o[1] = g.radius;
    b.o[2] = 1.0f;  // upright
    b.o[3] = std::isfinite(g.tilt) ? std::clamp(g.tilt, -1.5f, 1.5f) : 0.0f;
    return b;
}

void BubblePipeline::encodeGems(MTL::CommandBuffer* cmd, MTL::Texture* output, const BubbleGpu* gems, std::size_t count,
                                const BubbleLook& look, bool trackAlpha, MTL::Texture* dist) {
    if (!output || !gems || !(look.opacity > 0)) return;
    std::size_t n = 0;
    BubbleGpu chunk[8];
    for (std::size_t i = 0; i < count && n < 8; ++i)
        if (gems[i].a[2] > 0.0f && gems[i].a[3] > 0.0f) chunk[n++] = gems[i];
    if (n == 0) return;
    copyFrame(cmd, output);
    BubP p = bubParams(look, trackAlpha, float(width_), float(height_));
    p.kind = int(engine::bubbles::Kind::Ruby);
    p.occlude = dist ? 1 : 0;
    MTL::RenderCommandEncoder* enc = pass(cmd, output, MTL::LoadActionLoad, "stage gems");
    enc->setRenderPipelineState(bubblePso_);
    enc->setVertexBytes(&p, sizeof(p), 1);
    enc->setFragmentBytes(&p, sizeof(p), 1);
    enc->setFragmentTexture(copy_, 0);
    enc->setFragmentTexture(dist ? dist : copy_, 1);  // (copy_: bound, never read)
    enc->setVertexBytes(chunk, n * sizeof(BubbleGpu), 0);
    enc->setFragmentBytes(chunk, n * sizeof(BubbleGpu), 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(6), NS::UInteger(n));
    enc->endEncoding();
}

}  // namespace reforce::render
