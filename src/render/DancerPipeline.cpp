#include "render/DancerPipeline.hpp"

#include "engine/DancerInstances.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "engine/Perf.hpp"
#include "render/GpuPoison.hpp"
#include "render/ShaderCompiler.hpp"
#include "engine/Snow.hpp"

namespace reforce::render {
namespace {

constexpr int kMaxShadows = 160;  // 4 a dancer: 32 on stage plus a few waving goodbye, and the guests' hearts (= StageU.shadows in the MSL)

constexpr const char* kDancerShaders = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct CapV { packed_float3 dir; float end; };
struct Inst {
    float4 m0, m1, m2, m3;   // model columns (scale folded into m0 / m2)
    float4 n0, n1, n2;       // normal matrix columns
    float4 c0;               // color0, material
    float4 c1;               // color1, split (local y)
    float4 geo;              // len, r0, r1, outline
    float4 clip;             // local plane: discard where dot(p, xyz) > w
    float4 face;             // mouth, blink, brow, strand look (hair)
    float4 eyes;             // eye color, parting (hair)
    float4 style;            // pattern0, pattern1, fabric0, fabric1 (Lens: shape, side, fabric, -)
    float4 ink;              // print color, repeat
    float4 faceA;            // eye shape, brows, mouth style, beard
    float4 faceB;            // lashes, freckles, blush, lipstick
    float4 lips;             // hair: the second clip plane
    float4 beard;
    float4 bend[6];          // long hair that bends: the columns' p2, p3; w y0 (> 0: bent), anchors (bendHair)
};
struct StageU {
    float4x4 viewProj;
    float4 eye;              // xyz, proj11
    float4 viewport;         // width, height, outline px, lighting
    float4 floorP;           // floor alpha, shadow strength, beat, -
    float4 misc;             // pulse, shadow count, horizon v, half width
    float4 floor2;           // -, wall z, reflection strength
    float4 vibe;             // floor vibe now, the one before, fade (0 before .. 1 now), floor lights
    float4 vibe2;            // the vibes' seeds (now, before), -, -
    float4x4 invViewProj;
    float4 ballP;            // the mirror ball: center xyz, radius (0: no ball)
    float4 ballX, ballY, ballZ;  // its axes (world; it turns)
    float4 ballL[2];         // towards each pin spot (unit), its level (0 off, 1 on, more in the flash)
    float4 ballK;            // spot half-angle (rad), spot rows, haze, its beams in the CO2 smoke
    float4 ballC[2];         // each pin spot's color, and how much it takes of the visuals' colors instead
    float4 ballW;            // wall spots, look rows, beams, glints
    float4 fogA;             // low fog: cover, density, -, time (s)
    float4 fogG;             // the stir grid's area: x0, x1, z0, z1
    float4 fogB;             // fog top, -, grid present, -
    float4 lights[16];       // the spark fountains' and the flames' warm light: position, level
    float4 lightsC[16];      // ... its color, falloff (level / (1 + falloff r^2))
    float4 lightsN;          // how many, -, -, -
    // The view being drawn: the stage camera's (0), or the camera drone's (1; the picture in picture). The frame of
    // visuals is always what the stage camera sees (frameViewProj): the light, the wall of visuals.
    float4x4 frameViewProj;
    float4 view;             // drone view (0 / 1), the stage camera's z, the room's half width, the room's top
    float4 room;             // the room's front z, the VIP carpet's side x, back z, shown (0: none)
    float4 smoke;            // the CO2 smoke full-size pixels per smoke pixel (x, y), the smoke
                             // view's share of its texture (x, y); 0: none
    float4 snowA;            // snow on the floor: shown (0: none), clock (s), deep (x a dusting's depth; 0: a dusting), deep surface drawn
    float4 snowG;            // the snow layer's area: x0, x1, z0, z1
    float4 shadows[160];     // x, z, radius, strength (kMaxShadows)
};

// Where a world point is in the frame of visuals (0..1, top left; the stage camera's view): the dancers' light, the
// wall of visuals. In the stage camera's own view, the pixel's position.
static float2 frameUV(float3 w, constant StageU& U) {
    const float4 c = U.frameViewProj * float4(w, 1.0f);
    const float iw = 1.0f / max(c.w, 1e-4f);
    return float2(c.x * iw * 0.5f + 0.5f, 0.5f - c.y * iw * 0.5f);
}

struct BodyOut {
    float4 position [[position]];
    float3 world;
    float3 n;
    float3 local;
    uint iid [[flat]];
};

static float3 capsuleLocal(CapV v, Inst I, thread float3& nl) {
    const float r = mix(I.geo.y, I.geo.z, v.end);
    const float3 d = float3(v.dir);
    if (int(I.c0.w + 0.5f) == 5) {
        // A rounded box (Material::Box, engine/Winter's presents): the unit sphere pushed out to a superellipsoid
        // |x|^6 + |y|^6 + |z|^6 = 1 (flat faces, rounded edges), its normal the gradient.
        const float3 a = abs(d);
        const float3 a6 = a * a * a * a * a * a;
        const float3 q = d / pow(a6.x + a6.y + a6.z, 1.0f / 6.0f);
        const float3 aq = abs(q);
        nl = normalize(sign(q) * aq * aq * aq * aq * aq + float3(1e-6f));
        return q * r;
    }
    if (abs(d.y) < 1e-4f) nl = normalize(float3(d.x, (I.geo.y - I.geo.z) / max(I.geo.x, 1e-4f), d.z));
    else nl = d;
    return float3(d.x * r, v.end * I.geo.x + d.y * r, d.z * r);
}

// Long hair that bends (engine/DancerRig HairBend and bendHairPoint: keep in step; drawn with the tube mesh): below
// y0 along its axis the part follows its columns' curves (the back, left, right), blended across the tube by its
// local x / radius; each point its column's anchor moved along the curve, its offset from the anchor turned as the
// curve turns. In the part's frame with x and z scaled (world units). w, n: the world point and normal.
static void bendHair(const Inst I, float3 local, float3 nl, float r, thread float3& w, thread float3& n) {
    const float sx = length(I.m0.xyz), sz = length(I.m2.xyz);
    const float3 fx = I.m0.xyz / sx, fy = I.m1.xyz, fz = I.m2.xyz / sz;
    const float3 q = float3(local.x * sx, local.y, local.z * sz);
    const float y0 = I.bend[0].w, span = I.geo.x - y0;
    if (q.y <= y0 || span < 1e-6f) return;
    const float t = min((q.y - y0) / span, 1.0f), extra = q.y - y0 - t * span, u = 1.0f - t;
    const float s = clamp(local.x / max(r, 1e-6f), -1.0f, 1.0f);
    const float3 p0 = float3(0.0f, y0, 0.0f), p1 = float3(0.0f, y0 + span / 3.0f, 0.0f);
    const float3 n0 = float3(nl.x / sx, nl.y, nl.z / sz);
    float3 P = float3(0.0f), N = float3(0.0f);
    for (int c = 0; c < 3; ++c) {
        const float wc = c == 0 ? 1.0f - abs(s) : c == 1 ? max(s, 0.0f) : max(-s, 0.0f);
        const float3 anchor = c == 0 ? float3(0.0f, 0.0f, I.bend[1].w)
                                     : float3(c == 1 ? I.bend[2].w : -I.bend[2].w, 0.0f, I.bend[3].w);
        const float3 p2 = I.bend[c * 2].xyz, p3 = I.bend[c * 2 + 1].xyz;
        const float3 B = p0 * (u * u * u) + p1 * (3.0f * u * u * t) + p2 * (3.0f * u * t * t) + p3 * (t * t * t);
        const float3 dB = (p1 - p0) * (3.0f * u * u) + (p2 - p1) * (6.0f * u * t) + (p3 - p2) * (3.0f * t * t);
        const float3 T = normalize(dB + float3(0.0f, 1e-7f, 0.0f));
        // The turn taking +y to T: v c + k x v + k (k . v) / (1 + c), k = y x T.
        const float3 k = float3(T.z, 0.0f, -T.x);
        const float c1 = max(1.0f + T.y, 1e-4f);
        const float3 off = float3(q.x, 0.0f, q.z) - anchor;
        P += wc * (B + anchor + off * T.y + cross(k, off) + k * (dot(k, off) / c1) + T * extra);
        N += wc * (n0 * T.y + cross(k, n0) + k * (dot(k, n0) / c1));
    }
    w = fx * P.x + fy * P.y + fz * P.z + I.m3.xyz;
    n = fx * N.x + fy * N.y + fz * N.z;
}

static BodyOut bodyVertex(uint vid, uint iid, const device CapV* mesh, const device Inst* inst, constant StageU& U) {
    const Inst I = inst[iid];
    float3 nl;
    const float3 local = capsuleLocal(mesh[vid], I, nl);
    float3 w = I.m0.xyz * local.x + I.m1.xyz * local.y + I.m2.xyz * local.z + I.m3.xyz;
    float3 n = I.n0.xyz * nl.x + I.n1.xyz * nl.y + I.n2.xyz * nl.z;
    if (I.bend[0].w > 0.0f) bendHair(I, local, nl, mix(I.geo.y, I.geo.z, mesh[vid].end), w, n);
    BodyOut o;
    o.position = U.viewProj * float4(w, 1.0f);
    o.world = w;
    o.n = n;
    o.local = local;
    o.iid = iid;
    return o;
}

vertex BodyOut body_vs(uint vid [[vertex_id]], uint iid [[instance_id]], const device CapV* mesh [[buffer(0)]],
                       const device Inst* inst [[buffer(1)]], constant StageU& U [[buffer(2)]]) {
    return bodyVertex(vid, iid, mesh, inst, U);
}

vertex BodyOut outline_vs(uint vid [[vertex_id]], uint iid [[instance_id]], const device CapV* mesh [[buffer(0)]],
                          const device Inst* inst [[buffer(1)]], constant StageU& U [[buffer(2)]]) {
    const Inst I = inst[iid];
    float3 nl;
    const float3 local = capsuleLocal(mesh[vid], I, nl);
    float3 w = I.m0.xyz * local.x + I.m1.xyz * local.y + I.m2.xyz * local.z + I.m3.xyz;
    float3 n = I.n0.xyz * nl.x + I.n1.xyz * nl.y + I.n2.xyz * nl.z;
    if (I.bend[0].w > 0.0f) bendHair(I, local, nl, mix(I.geo.y, I.geo.z, mesh[vid].end), w, n);
    n = normalize(n);
    const float4 c = U.viewProj * float4(w, 1.0f);
    w += n * (U.viewport.z * c.w * 2.0f / (U.viewport.y * U.eye.w));
    BodyOut o;
    o.position = I.geo.w > 0.5f ? U.viewProj * float4(w, 1.0f) : float4(0, 0, 2, 1);
    o.world = w;
    o.n = n;
    o.local = local;
    o.iid = iid;
    return o;
}

static float aaStep(float edge, float x, float w) { return smoothstep(edge - w, edge + w, x); }

static float hash21(float2 p) { return fract(sin(dot(p, float2(127.1f, 311.7f))) * 43758.5453f); }

// The face, drawn on the head (head-local direction d, unit sphere, +z forward). Variety (Look): eye shape, lashes,
// brows, mouth style, lipstick, freckles, blush, beard.
static float3 drawFace(float3 skin, float3 d, Inst I) {
    // The features are laid out in angles (u around, v up). Towards the sides of the head u changes very fast near
    // the crown and chin, so fwidth(u) (the antialiasing width) grew huge there and smeared the eyes' soft edges
    // into a dashed dark seam along the cut-off below (a vertical line from the crown past the ear to the chin).
    // So: the derivatives first, for every pixel (fwidth compares neighboring pixels); the width capped; and the
    // face faded out well before the cut-off (no feature reaches that far round).
    const float u = atan2(d.x, d.z), v = asin(clamp(d.y, -1.0f, 1.0f));
    const float aa = min(max(fwidth(u), fwidth(v)) * 0.9f, 0.1f) + 1e-4f;
    if (d.z < 0.1f) return skin;
    const float faceFade = smoothstep(0.1f, 0.3f, d.z);
    float3 col = skin;
    const float mouth = I.face.x, blink = I.face.y, brow = I.face.z;
    const float3 eyeC = I.eyes.rgb;
    const int eyeShape = int(I.faceA.x + 0.5f), browStyle = int(I.faceA.y + 0.5f);
    const int mouthStyle = int(I.faceA.z + 0.5f), beard = int(I.faceA.w + 0.5f);
    const bool lashes = I.faceB.x > 0.5f, freckles = I.faceB.y > 0.5f, lipstick = I.faceB.w > 0.5f;
    const float3 hairC = I.beard.rgb;
    // blush
    for (int s = -1; s <= 1; s += 2) {
        const float r = length(float2(u - s * 0.52f, (v + 0.17f) * 1.2f));
        col = mix(col, float3(1.0f, 0.55f, 0.55f), I.faceB.z * (1.0f - smoothstep(0.03f, 0.095f, r)));
    }
    // freckles: a few dots across the nose and cheeks
    if (freckles) {
        for (int k = 0; k < 14; ++k) {
            const float fk = float(k);
            const float2 c = float2((fract(fk * 0.618f) - 0.5f) * 1.05f, -0.1f - 0.11f * fract(fk * 0.377f + 0.2f));
            if (abs(c.x) < 0.1f) continue;
            const float r = length(float2(u, v) - c);
            col = mix(col, skin * 0.72f, 0.8f * (1.0f - aaStep(0.013f, r, aa)));
        }
    }
    // Stubble (the other beards are 3D, DancerRig buildBody): a speckled shadow where a full beard grows (below a
    // line from the sideburns down to under the mouth) and over the upper lip.
    if (beard == 1) {
        const float top = -0.52f + 0.25f * abs(d.x);
        const float jaw = smoothstep(0.03f, -0.03f, d.y - top) * smoothstep(0.1f, 0.2f, d.z);
        const float lip = (1.0f - smoothstep(0.035f, 0.06f, abs(v + 0.245f + 0.4f * u * u))) * (1.0f - smoothstep(0.28f, 0.34f, abs(u)));
        const float speck = step(0.45f, hash21(floor(float2(u, v) * 110.0f)));
        col = mix(col, mix(col, hairC, 0.55f), max(jaw, lip) * (0.3f + 0.4f * speck));
    }
    // Under a moustache the mouth sits a little lower, clear of it.
    const float mouthV = beard >= 2 && beard != 3 ? -0.35f : -0.30f;  // every beard but stubble and goatee
    // eyes
    for (int s = -1; s <= 1; s += 2) {
        const float2 e = float2(u - s * 0.34f, v - 0.05f);
        float rx = 0.095f, ry = 0.155f;
        if (eyeShape == 1) { rx = 0.11f; ry = 0.12f; }
        if (eyeShape == 4) { rx = 0.125f; ry = 0.18f; }
        if (eyeShape == 5) { rx = 0.05f; ry = 0.055f; }
        if (eyeShape == 3) {
            // happy: closed upward arcs ^ ^
            const float yc = 0.02f - 2.2f * e.x * e.x + 0.06f * (1.0f - blink);
            const float dd = abs(e.y - yc) + max(0.0f, abs(e.x) - 0.1f);
            col = mix(col, eyeC, 1.0f - aaStep(0.02f, dd, aa));
        } else {
            ry = ry * (1.0f - 0.93f * blink) + 0.008f;
            const float q = length(e / float2(rx, ry));
            float inside = 1.0f - aaStep(1.0f, q, aa / min(rx, ry));
            float lid = 0.0f;
            if (eyeShape == 2) {  // sleepy: the upper half under a lid
                lid = 1.0f - aaStep(0.015f, -e.y + ry * 0.1f, aa);
                inside *= 1.0f - lid;
            }
            col = mix(col, eyeC, inside);
            if (blink < 0.5f && eyeShape != 5) {
                const float hl = eyeShape == 4 ? 0.045f : 0.034f;
                const float h = length(e - float2(0.03f, eyeShape == 2 ? 0.0f : 0.06f));
                col = mix(col, float3(1.0f), (1.0f - aaStep(hl, h, aa)) * inside);
                if (eyeShape == 4) {
                    const float h2 = length(e - float2(-0.035f, -0.07f));
                    col = mix(col, float3(1.0f), (1.0f - aaStep(0.02f, h2, aa)) * inside);
                }
            }
            if (eyeShape == 2) {  // the lid line
                const float ll = abs(e.y - ry * 0.1f) + max(0.0f, abs(e.x) - rx);
                col = mix(col, eyeC * 0.8f, 1.0f - aaStep(0.012f, ll, aa));
            }
            if (lashes && blink < 0.5f) {  // three short flicks off the outer top of the eye, pointing outwards
                for (int k = 0; k < 3; ++k) {
                    const float th = 0.35f + 0.38f * float(k);  // from the outer corner up towards the top
                    float2 base = float2(s * rx * cos(th), ry * sin(th));
                    if (eyeShape == 2) base.y = min(base.y, ry * 0.1f);  // sleepy: from the lid
                    const float2 dir = normalize(float2(s * cos(th) / rx, sin(th) / ry) + float2(s * 0.6f, 0.0f) * 9.0f);
                    const float2 pq = e - base;
                    const float t = clamp(dot(pq, dir), 0.0f, 0.05f);
                    const float dl = length(pq - dir * t);
                    col = mix(col, eyeC * 0.7f, 1.0f - aaStep(0.008f, dl, aa));
                }
            }
        }
        // brows
        const float by = 0.29f + 0.05f * brow + (blink > 0.5f ? -0.02f : 0.0f) + (eyeShape == 4 ? 0.04f : 0.0f);
        float2 b = float2(u - s * 0.34f, v - by);
        b.y += (b.x * s) * (-0.25f * brow);
        if (browStyle == 3) b.y += 3.0f * b.x * b.x - 0.01f;  // arched
        const float bw = browStyle == 1 ? 0.03f : browStyle == 2 ? 0.009f : 0.017f;
        const float bl = browStyle == 1 ? 0.085f : 0.075f;
        const float2 bc = float2(clamp(b.x, -bl, bl), 0.0f);
        const float bd = length(b - bc);
        col = mix(col, (browStyle == 1 ? hairC : eyeC) * 0.8f, 1.0f - aaStep(bw, bd, aa));
    }
    // mouth
    const float3 lip = lipstick ? I.lips.rgb : float3(0.3f, 0.07f, 0.09f);
    const float width = mouthStyle == 1 ? 0.26f : mouthStyle == 2 ? 0.08f : 0.18f;
    if (mouth < 0.12f) {
        float yc = mouthV + (mouthStyle == 1 ? 1.6f : 1.3f) * u * u;
        if (mouthStyle == 3) yc += 0.35f * u * (u > 0.0f ? 1.0f : 0.15f);  // smirk: one corner up
        const float dd = abs(v - yc) + max(0.0f, abs(u) - width);
        col = mix(col, lip, 1.0f - aaStep(lipstick ? 0.032f : 0.024f, dd, aa));
        if (mouthStyle == 1) {  // grin: a row of teeth under the line
            const float t = (1.0f - aaStep(0.03f, abs(v - (yc - 0.035f)), aa)) * (1.0f - aaStep(width * 0.8f, abs(u), aa));
            col = mix(col, float3(1.0f), t * step(v, yc));
        }
    } else {
        const float m = clamp((mouth - 0.12f) / 0.88f, 0.0f, 1.0f);
        const float wk = width / 0.18f;
        const float rx = (0.13f + 0.05f * m) * wk, ry = 0.04f + 0.1f * m;
        float2 e = float2(u, v - mouthV);
        e.y = e.y > 0.0f ? e.y * 2.2f : e.y;  // flatter top: a D-shaped open smile
        const float q = length(e / float2(rx, ry));
        const float inside = 1.0f - aaStep(1.0f, q, aa / ry);
        float3 inner = float3(0.32f, 0.06f, 0.09f);
        const float tongue = 1.0f - smoothstep(0.5f, 0.7f, length((e + float2(0.0f, ry * 0.55f)) / float2(rx * 0.7f, ry * 0.5f)));
        inner = mix(inner, float3(0.92f, 0.45f, 0.5f), tongue);
        col = mix(col, inner, inside);
        if (lipstick) col = mix(col, lip, 1.0f - aaStep(0.02f, abs(q - 1.0f) * ry, aa));
    }
    return mix(skin, col, faceFade);
}

// A print on the cloth (Look patterns), in the part's own coordinates: around the axis (arc length) and along it.
static float printMask(int pattern, float3 local, float len, float period) {
    if (pattern <= 0 || period <= 0.0f) return 0.0f;
    const float r = max(length(local.xz), 1e-3f);
    const float2 p = float2(atan2(local.x, local.z) * r, local.y) / period;
    const float2 w = max(fwidth(p), float2(1e-4f));
    switch (pattern) {
        case 1: {  // stripes (bands around the body)
            const float f = abs(fract(p.y) - 0.5f);
            return smoothstep(0.25f + w.y, 0.25f - w.y, f);
        }
        case 2: {  // dots, offset every other row
            float2 q = p * 1.3f;
            q.x += 0.5f * fmod(floor(q.y), 2.0f);
            const float d = length(fract(q) - 0.5f);
            return smoothstep(0.24f + w.x * 1.3f, 0.24f - w.x * 1.3f, d);
        }
        case 3: {  // plaid: two crossing sets of bands, thin lines on top
            const float a = smoothstep(0.3f + w.y, 0.3f - w.y, abs(fract(p.y) - 0.5f));
            const float b = smoothstep(0.3f + w.x, 0.3f - w.x, abs(fract(p.x) - 0.5f));
            const float ln = smoothstep(0.06f + w.y, 0.06f - w.y, abs(fract(p.y * 2.0f + 0.25f) - 0.5f));
            return clamp(0.4f * a + 0.4f * b + 0.5f * ln * (1.0f - a), 0.0f, 1.0f);
        }
        case 4: {  // gradient: towards the ink along the part
            return smoothstep(0.0f, 1.0f, clamp(local.y / max(len, 0.05f), 0.0f, 1.0f)) * 0.85f;
        }
        case 5: {  // zigzag bands
            const float z = p.y + 0.6f * abs(fract(p.x * 0.8f) - 0.5f);
            const float f = abs(fract(z) - 0.5f);
            return smoothstep(0.2f + w.y * 1.5f, 0.2f - w.y * 1.5f, f);
        }
    }
    return 0.0f;
}

// Hair (material 4, BodyPart::strands): strands, a sheen band across them and a parting. 1D value noise, periodic
// over 60 cells (strands round an axis wrap without a seam).
static float strandNoise(float x) {
    const float i = floor(x), f = fract(x);
    const float a = hash21(float2(fmod(i + 600.0f, 60.0f), 0.37f));
    const float b = hash21(float2(fmod(i + 601.0f, 60.0f), 0.37f));
    return mix(a, b, f * f * (3.0f - 2.0f * f));
}
struct HairLook {
    float factor;   // on the albedo
    float v;        // this strand's random value (shifts the sheen)
    float3 T;       // the strand direction (world); zero: no sheen band
};
// q: the local point / r0; n: the world normal; ax, ay, az: the part's world axes.
static HairLook hairLook(int look, float3 q, float part, float3 n, float3 ax, float3 ay, float3 az) {
    HairLook h{1.0f, 0.5f, float3(0.0f)};
    const int mode = look & 7;
    if (mode <= 2) {
        float s, fw;
        if (mode == 1) {
            s = q.z * 11.0f;
            fw = fwidth(s);
            h.T = cross(n, az);
        } else if (mode == 2) {
            s = q.x * 11.0f;
            fw = fwidth(s);
            h.T = cross(n, ax);
        } else {
            s = atan2(q.x, q.z) * 9.5492966f;  // 60 strands round the axis
            fw = length(fwidth(q.xz)) / max(length(q.xz), 1e-3f) * 9.5492966f;
            h.T = ay - n * dot(n, ay);
        }
        const float v = 0.62f * strandNoise(s) + 0.38f * strandNoise(s * 2.7f + 13.0f);
        const float c = 1.0f - smoothstep(0.3f, 0.8f, fw);
        h.v = mix(0.5f, v, c);
        h.factor = 1.0f + (v - 0.5f) * 0.6f * c;
        h.T = normalize(h.T + 1e-5f);
        if (mode == 1 && part < 5.0f) {
            // The parting: a fine line of scalp from the forehead over the top.
            const float d = abs(q.x - part);
            const float m = (1.0f - smoothstep(0.02f, 0.02f + 1.5f * fwidth(q.x), d)) * smoothstep(0.25f, 0.5f, q.y) *
                            smoothstep(-0.55f, -0.05f, q.z);
            h.factor = mix(h.factor, -1.0f, m);  // < 0: scalp (shadeBody)
        }
    } else if (mode == 3) {
        // 360 waves: ripples in rings round the crown.
        const float ph = (q.y * 7.0f + 0.25f * sin(atan2(q.x, q.z) * 3.0f)) * 6.2831853f;
        const float c = 1.0f - smoothstep(0.25f, 0.6f, fwidth(q.y * 7.0f));
        h.factor = 1.0f + 0.28f * sin(ph) * c;
    } else if (mode == 4) {
        // Coils: a nubbly texture.
        const float3 p = q * 9.0f;
        const float k = sin(p.x + 2.0f * sin(p.y * 0.8f)) * sin(p.y + 2.0f * sin(p.z * 0.8f)) * sin(p.z + 2.0f * sin(p.x * 0.8f));
        const float c = 1.0f - smoothstep(0.35f, 0.9f, length(fwidth(p)));
        h.factor = 1.0f + 0.35f * k * c;
    }
    return h;
}

// Sunglasses lens shapes (q: the lens disc, about -1..1): < 0 inside.
static float lensShape(int shape, int side, float2 q) {
    switch (shape) {
        case 2: return length(float2(q.x * (1.0f + 0.2f * q.y), q.y * 1.05f + 0.12f * q.y * q.y)) - 1.0f;  // aviator
        case 3: case 8: return pow(pow(abs(q.x), 4.0f) + pow(abs(q.y), 4.0f), 0.25f) - 1.0f;           // visor
        case 4: {                                                                                      // heart
            float2 h = float2(abs(q.x), q.y * 1.1f + 0.55f) * 0.62f;
            if (h.y + h.x > 1.0f) return (length(h - float2(0.25f, 0.75f)) - 0.3536f) / 0.62f;
            const float a = dot(h - float2(0.0f, 1.0f), h - float2(0.0f, 1.0f));
            const float2 m = h - 0.5f * max(h.x + h.y, 0.0f);
            return sqrt(min(a, dot(m, m))) * sign(h.x - h.y) / 0.62f;
        }
        case 5: {                                                                                      // star
            const float2 k1 = float2(0.809016994f, -0.587785252f), k2 = float2(-k1.x, k1.y);
            float2 p = float2(abs(q.x), q.y * 1.05f + 0.08f);
            p -= 2.0f * max(dot(k1, p), 0.0f) * k1;
            p -= 2.0f * max(dot(k2, p), 0.0f) * k2;
            p.x = abs(p.x);
            p.y -= 1.0f;
            const float2 ba = 0.5f * float2(-k1.y, k1.x) - float2(0.0f, 1.0f);
            const float hh = clamp(dot(p, ba) / dot(ba, ba), 0.0f, 1.0f);
            return length(p - ba * hh) * sign(p.y * ba.x - p.x * ba.y);
        }
        case 6: {                                                                                      // cat-eye
            const float xo = side == 0 ? q.x : -q.x;
            return length(q) - 1.0f - 0.4f * smoothstep(0.1f, 1.0f, xo) * smoothstep(-0.1f, 0.9f, q.y);
        }
        case 7: return pow(pow(abs(q.x), 6.0f) + pow(abs(q.y), 6.0f), 1.0f / 6.0f) - 1.0f;               // square
    }
    return length(q) - 1.0f;                                                                            // round
}

// ---- the mirror ball (engine/StageFx; docs/dancers-design.md "Mirror ball, low fog and CO2")
// Its mirrors lie in `rows` bands of latitude, each band with as many as fit round it (about square), every band
// turned by its own offset. ballFacetCenter: the center (unit, ball space) of mirror `col` in band `row`.
static float3 ballFacetCenter(float row, float col, float rows) {
    const float pi = 3.14159265f;
    const float clat = -0.5f * pi + (row + 0.5f) * pi / rows;
    const float cnt = max(3.0f, round(2.0f * rows * cos(clat)));
    const float off = fract(row * 0.618034f);
    const float clon = ((col + 0.5f - off) / cnt - 0.5f) * 2.0f * pi;
    return float3(cos(clat) * sin(clon), sin(clat), cos(clat) * cos(clon));
}
// The mirror holding unit direction n (ball space): its center, its (band, index) and where n lies in it (0..1
// across the band, round it).
static float3 ballFacet(float3 n, float rows, thread float2& cell, thread float2& f) {
    const float pi = 3.14159265f;
    const float rf = (asin(clamp(n.y, -1.0f, 1.0f)) + 0.5f * pi) * rows / pi;
    const float row = clamp(floor(rf), 0.0f, rows - 1.0f);
    const float clat = -0.5f * pi + (row + 0.5f) * pi / rows;
    const float cnt = max(3.0f, round(2.0f * rows * cos(clat)));
    const float off = fract(row * 0.618034f);
    const float u = (atan2(n.x, n.z) / (2.0f * pi) + 0.5f) * cnt + off;
    const float col = floor(u);
    cell = float2(row, fmod(col, cnt));
    f = float2(rf - row, u - col);
    return ballFacetCenter(row, col, rows);
}
// Mirror number i: its band and index; false past the last.
static bool ballFacetAt(int i, float rows, thread float& row, thread float& col) {
    const float pi = 3.14159265f;
    int start = 0;
    for (int r = 0; r < int(rows); ++r) {
        const float clat = -0.5f * pi + (float(r) + 0.5f) * pi / rows;
        const int cnt = int(max(3.0f, round(2.0f * rows * cos(clat))));
        if (i < start + cnt) {
            row = float(r);
            col = float(i - start);
            return true;
        }
        start += cnt;
    }
    return false;
}
static float3 toBall(float3 w, constant StageU& U) { return float3(dot(w, U.ballX.xyz), dot(w, U.ballY.xyz), dot(w, U.ballZ.xyz)); }
static float3 fromBall(float3 b, constant StageU& U) { return U.ballX.xyz * b.x + U.ballY.xyz * b.y + U.ballZ.xyz * b.z; }

// A pin spot's color (ballC: its own, or towards the visuals' colors on its side of the frame).
static float3 ballColor(int k, texture2d<float> light, constant StageU& U) {
    const float4 c = U.ballC[k];
    if (c.w <= 0.0f) return c.rgb;
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    float3 v = light.sample(smp, float2(k == 0 ? 0.25f : 0.75f, 0.4f), level(5.5f)).rgb;
    v = v / max(max(v.r, max(v.g, v.b)), 0.05f);
    return mix(c.rgb, v, c.w);
}

// The light of the ball's spots on a world point P: the beam through P leaves the mirror whose normal lies halfway
// between the way to P and the way to the pin spot; P is lit while that mirror's beam (a cone of half-angle ballK.x)
// holds it. `toward`: from P to the ball.
static float3 ballSpots(float3 P, constant StageU& U, float3 c0, float3 c1, thread float3& toward) {
    toward = float3(0.0f, 1.0f, 0.0f);
    if (U.ballP.w <= 0.0f) return float3(0.0f);
    const float3 d = P - U.ballP.xyz;
    const float dist = max(length(d), 1e-3f);
    const float3 r = d / dist;
    toward = -r;
    float3 out = float3(0.0f);
    for (int k = 0; k < 2; ++k) {
        const float lv = U.ballL[k].w;
        if (lv <= 0.0f) continue;
        const float3 h = r + U.ballL[k].xyz;
        if (dot(h, h) < 1e-4f) continue;
        float2 cell, f;
        const float3 nb = toBall(normalize(h), U);
        const float3 c = ballFacet(nb, U.ballK.y, cell, f);
        const float ang = 2.0f * length(nb - c);  // the beam's angle off this mirror's (a mirror doubles a turn)
        float s = 1.0f - smoothstep(0.45f * U.ballK.x, U.ballK.x, ang);
        s *= 0.6f + 0.55f * hash21(cell + float(k) * 37.0f);  // each mirror a little different
        out += s * lv * (k == 0 ? c0 : c1);
    }
    return out * (3.5f / (2.0f + dist));  // further away: bigger spots, dimmer
}

// The spark fountains' and the flames' warm light at P (normal n; a zero normal: lit from every side, as fog).
static float3 sparkLight(float3 P, float3 n, constant StageU& U) {
    const int count = int(U.lightsN.x + 0.5f);
    float3 s = float3(0.0f);
    for (int i = 0; i < count; ++i) {
        const float3 d = U.lights[i].xyz - P;
        const float r2 = dot(d, d);
        const float facing = dot(n, n) > 0.5f ? saturate(dot(n, d * rsqrt(max(r2, 1e-6f))) * 1.2f + 0.1f) : 1.0f;
        s += U.lightsC[i].rgb * (U.lights[i].w * facing / (1.0f + U.lightsC[i].w * r2));
    }
    return s;
}

// ---- the lighting rig's beams (engine/StageRig; Peter 2026-12-11, a prototype): at most kRigBeams moving heads'
// cones. Per beam four float4s: its lens (xyz) and the cosine of its half-angle; its way (xyz, unit) and the tangent of
// its half-angle; its color times its level, and its reach; the first axis of its shadow map across the cone (xyz).
// n: how many, shadows present, how much it shows in the haze, -.
constant int kRigBeams = 12;
constant int kRigShadowRes = 24;  // (engine side: DancerPipeline kRigShadowRes) bins across each cone, both ways
struct RigU { float4 n; float4 b[kRigBeams * 4]; };

// How much of beam k reaches P (0 outside its cone; soft at the edge with a hotter core; fading out by its reach; dark
// past a dancer or balloon its light met first: the shadow map), how far along the beam P is (s) and the way from P to
// the lens (toL).
static float rigBeamAt(constant RigU& R, const device float* sh, int k, float3 P, thread float& s, thread float3& toL) {
    const float3 o = R.b[4 * k].xyz, d = R.b[4 * k + 1].xyz;
    const float3 v = P - o;
    s = dot(v, d);
    if (s <= 0.02f) return 0.0f;
    const float3 lat = v - d * s;
    const float rad = s * R.b[4 * k + 1].w;
    const float q2 = dot(lat, lat) / (rad * rad);
    if (q2 >= 1.0f) return 0.0f;
    float w = (1.0f - smoothstep(0.5f, 1.0f, q2)) * (0.6f + 0.4f * exp(-q2 * 5.0f));
    const float reach = R.b[4 * k + 2].w;
    w *= 1.0f - smoothstep(0.55f * reach, reach, s);
    if (R.n.y > 0.5f && w > 0.0f) {
        // The shadow map: across the cone (-1..1 each way), the nearest blocker's distance along the beam in each bin;
        // four bins blended (soft edges), each dark from 6 cm past its blocker.
        const float3 e1 = R.b[4 * k + 3].xyz, e2 = cross(d, e1);
        const float2 uv = float2(dot(lat, e1), dot(lat, e2)) / rad;
        const float2 q = clamp((uv * 0.5f + 0.5f) * float(kRigShadowRes) - 0.5f, float2(0.0f), float2(kRigShadowRes - 1));
        const int2 i0 = int2(q), i1 = min(i0 + 1, int2(kRigShadowRes - 1));
        const float2 f = q - float2(i0);
        const device float* m = sh + k * kRigShadowRes * kRigShadowRes;
        const float m00 = m[i0.y * kRigShadowRes + i0.x], m10 = m[i0.y * kRigShadowRes + i1.x];
        const float m01 = m[i1.y * kRigShadowRes + i0.x], m11 = m[i1.y * kRigShadowRes + i1.x];
        const float4 lit = 1.0f - smoothstep(float4(m00, m10, m01, m11), float4(m00, m10, m01, m11) + 0.06f, float4(s));
        w *= mix(mix(lit.x, lit.y, f.x), mix(lit.z, lit.w, f.x), f.y);
    }
    toL = normalize(o - P);
    return w;
}
// Where the ray E + t dir is inside beam k's cone (its forward half): [t0, t1] (false: nowhere in front of the eye).
static bool rigConeSpan(constant RigU& R, int k, float3 E, float3 dir, thread float& t0, thread float& t1) {
    const float3 o = R.b[4 * k].xyz, d = R.b[4 * k + 1].xyz;
    const float c2 = R.b[4 * k].w * R.b[4 * k].w;
    const float3 co = E - o;
    const float dv = dot(dir, d), cd = dot(co, d);
    const float a = dv * dv - c2, b = 2.0f * (dv * cd - c2 * dot(dir, co)), c = cd * cd - c2 * dot(co, co);
    const float disc = b * b - 4.0f * a * c;
    if (abs(a) < 1e-7f) return false;
    if (disc < 0.0f) {
        if (a < 0.0f || c < 0.0f) return false;
        t0 = -1e4f;  // (inside the double cone all along: only its forward half below)
        t1 = 1e4f;
    } else {
        const float sq = sqrt(disc);
        const float r0 = (-b - sq) / (2.0f * a), r1 = (-b + sq) / (2.0f * a);
        const float lo = min(r0, r1), hi = max(r0, r1);
        if (a < 0.0f) {
            t0 = lo;
            t1 = hi;
        } else {
            // Inside beyond the roots on both sides: the forward half is the side the ray goes along the beam.
            if (dv > 0.0f) { t0 = hi; t1 = 1e4f; }
            else { t0 = -1e4f; t1 = lo; }
        }
    }
    // Only the forward half (along the beam from the lens) and short of its reach.
    if (abs(dv) > 1e-6f) {
        const float tf = -cd / dv, tr = (R.b[4 * k + 2].w - cd) / dv;
        if (dv > 0.0f) { t0 = max(t0, tf); t1 = min(t1, tr); }
        else { t0 = max(t0, tr); t1 = min(t1, tf); }
    } else if (cd < 0.0f) {
        return false;
    }
    return t1 > t0;
}

// The rig's light on a surface at P: what reaches it (its color, brighter nearer the lens: the cone spreads), and the
// way it comes (summed over the beams: diffuse with normal n; and a sharp highlight towards V, `spec` the power).
static float3 rigLight(constant RigU& R, const device float* sh, float3 P, float3 n, float3 V, float power,
                       thread float3& spec) {
    spec = float3(0.0f);
    float3 diff = float3(0.0f);
    const int count = min(int(R.n.x + 0.5f), kRigBeams);
    for (int k = 0; k < count; ++k) {
        float s;
        float3 toL;
        const float w = rigBeamAt(R, sh, k, P, s, toL);
        if (w <= 0.0f) continue;
        const float3 c = R.b[4 * k + 2].rgb * (w * 1.4f / (0.5f + s));
        diff += c * (dot(n, n) > 0.5f ? saturate(dot(n, toL) * 0.85f + 0.15f) : 1.0f);
        if (power > 0.0f) spec += c * pow(saturate(dot(reflect(-toL, n), V)), power);
    }
    return diff;
}

// ---- low fog and CO2 (engine/StageFx)
// How much fog the dancers pushed away at a floor point (the grid, bilinear).
static float fogGrid(float2 xz, constant StageU& U, const device float* g) {
    if (U.fogB.z < 0.5f) return 0.0f;
    const float2 q = (xz - float2(U.fogG.x, U.fogG.z)) / float2(U.fogG.y - U.fogG.x, U.fogG.w - U.fogG.z) *
                     float2(64.0f, 32.0f) - 0.5f;
    const float2 b = floor(q), f = q - b;
    const int x0 = clamp(int(b.x), 0, 63), x1 = clamp(int(b.x) + 1, 0, 63);
    const int z0 = clamp(int(b.y), 0, 31), z1 = clamp(int(b.y) + 1, 0, 31);
    return mix(mix(g[z0 * 64 + x0], g[z0 * 64 + x1], f.x), mix(g[z1 * 64 + x0], g[z1 * 64 + x1], f.x), f.y);
}
// How thick the low fog is at P (0 .. about 1.6): a layer a little under knee height with a rolling top, drifting
// slowly, rolled in from the edges (cover), less where the dancers stir it.
static float fogDensity(float3 P, constant StageU& U, texture3d<float> noise, const device float* g) {
    const float top = U.fogB.x;
    if (P.y > top * 1.6f || P.y < 0.0f || U.fogA.y <= 0.0f) return 0.0f;
    constexpr sampler s3(filter::linear, address::repeat);
    const float t = U.fogA.w;
    // Drifting slowly across (the fine detail a different way: it churns as it goes).
    const float3 q = float3(P.x * 0.8f - 0.06f * t, P.y * 2.2f - 0.035f * t, P.z * 0.8f + 0.025f * t);
    const float3 q2 = float3(P.x * 0.8f + 0.05f * t, P.y * 2.2f, P.z * 0.8f - 0.04f * t);
    const float n = 0.65f * noise.sample(s3, q * 0.45f).r + 0.35f * noise.sample(s3, q2 * 1.3f + 0.37f).r;
    const float h = top * (0.5f + 0.95f * noise.sample(s3, float3(P.x * 0.22f + 0.012f * t, 0.37f, P.z * 0.22f - 0.01f * t)).r);
    // (Edges always low to high: smoothstep is undefined for edge0 >= edge1, and fast and safe math disagree on it.)
    float d = (1.0f - smoothstep(h * 0.15f, h, P.y)) * (0.12f + 1.5f * smoothstep(0.3f, 0.75f, n));
    const float hw = U.misc.w * max(0.5f, (U.view.y - P.z) / max(U.view.y, 0.1f)) * 1.35f;
    const float reach = saturate(abs(P.x) / hw);  // 0 the middle .. 1 the edges
    const float edge = 1.0f - U.fogA.x * 1.3f + (n - 0.5f) * 0.35f;
    d *= smoothstep(edge - 0.08f, edge + 0.2f, reach) * U.fogA.y;
    return d * (1.0f - 0.92f * fogGrid(P.xz, U, g));
}

// The stage pass has a second target: how much of the frame's Syphon alpha each pixel must keep opaque
// (reforce.Syphon.Alpha): 1 on the bodies, the floor's coverage on the floor (shadows included): the dancers and the
// disco floor are never keyed.
// Blended with max, resolved with the color, added to the frame's alpha by the composite.
// A third target holds each pixel's distance from the eye (bodies and props; the floor and what is see-through
// leave it far), for the low fog in front of them (fog_fs).
struct StageOut {
    float4 color [[color(0)]];
    float opaque [[color(1)]];
    float dist [[color(2)]];
};
constant float kFarDist = 60.0f;

// The dancers' color past kBodyKnee eases towards kBodyCeiling (its brightest channel; the color scaled as a whole,
// its hue kept) instead of clipping in the 8-bit stage (Peter 2026-12-05: bright visuals, with lasers or other light on
// top, blew the dancers out to flat white in places). Lit from bright visuals a surface takes up to about 2.4 times the
// studio light, plus the rim, the highlights and the stage's lights: over a white frame white shirts, skin and blond
// hair clipped to flat white, over a saturated one a channel clipped across the whole body (skin flat pink, hair a
// different color). Below the knee nothing changes (dark visuals: as before).
constant float kBodyKnee = 0.75f;
constant float kBodyCeiling = 1.0f;
static float3 bodyShoulder(float3 c) {
    const float m = max(c.r, max(c.g, c.b));
    if (m <= kBodyKnee) return c;
    const float over = m - kBodyKnee, room = kBodyCeiling - kBodyKnee;
    return c * ((kBodyKnee + over / (1.0f + over / room)) / m);
}

static StageOut shadeBody(BodyOut in, bool front, const device Inst* inst, constant StageU& U,
                          texture2d<float> light, bool spots, constant RigU& R, const device float* rsh) {
    const Inst I = inst[in.iid];
    const float camDist = length(in.world - U.eye.xyz);
    if (dot(in.local, I.clip.xyz) > I.clip.w) discard_fragment();
    const int material = int(I.c0.w + 0.5f);
    if (material == 4 && dot(in.local, I.lips.xyz) > I.lips.w) discard_fragment();
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    float3 n = normalize(in.n);
    const float split = I.c1.w;
    const float sw = max(fwidth(in.local.y), 1e-5f);
    const float region = material == 3 ? 0.0f : smoothstep(split - sw, split + sw, in.local.y);
    float3 albedo = mix(I.c0.rgb, I.c1.rgb, region);
    const int ri = region > 0.5f ? 1 : 0;
    int fabric = int((ri == 0 ? I.style.z : I.style.w) + 0.5f);
    const float beat = U.floorP.z;
    const float pulse = exp(-fract(beat) * 4.0f);

    float lensRim = 0.0f;
    if (material == 3) {
        // A lens: the disc cut to its shape, a frame rim along the edge.
        const float squash = max(I.c1.w, 0.3f);
        const float2 q = float2(in.local.x, in.local.y / squash) / max(I.geo.y, 1e-4f);
        const float d = lensShape(int(I.style.x + 0.5f), int(I.style.y + 0.5f), q);
        const float aa = max(fwidth(d), 1e-4f);
        if (d > aa) discard_fragment();
        const int kind = int(I.style.z + 0.5f);  // 0 dark glass, 1 mirrored, 2 clear: just the frame
        const float rimW = kind == 2 ? 0.26f : 0.2f;
        lensRim = smoothstep(-rimW - aa, -rimW + aa, d);
        if (kind == 2 && lensRim < 0.5f) discard_fragment();
        fabric = kind == 1 ? 1 : 0;
    } else if (material != 1) {
        const int pat = int((ri == 0 ? I.style.x : I.style.y) + 0.5f);
        const float ink = printMask(pat, in.local, I.geo.x, I.ink.w);
        albedo = mix(albedo, I.ink.rgb, ink);
    }
    if ((material == 2 || material == 4) && !front) {
        // The inside of a hair shell seen through its cut: shaded as solid hair, as if the cut were filled in (mostly
        // facing the viewer, a little of the shell's curve), not as a dark hollow.
        n = normalize(mix(-n, normalize(U.eye.xyz - in.world), 0.7f));
        albedo *= 0.85f;
    }
    if (fabric == 8 && !front) {
        // Snow cut open (a cap on a head or a balloon, seen past its rim): its inside shaded as packed snow.
        n = normalize(mix(-n, normalize(U.eye.xyz - in.world), 0.7f));
    }
    if (material == 5 && !front) {
        // An open present's inside (seen through its clip): the walls' far sides, in shadow.
        n = -n;
        albedo *= 0.45f;
    }
    if (material == 1) albedo = drawFace(albedo, normalize(in.local), I);
    HairLook hair{1.0f, 0.5f, float3(0.0f)};
    if (material == 4) {
        hair = hairLook(int(I.face.w + 0.5f), in.local / max(I.geo.y, 1e-4f), I.eyes.w, n, normalize(I.m0.xyz),
                        normalize(I.m1.xyz), normalize(I.m2.xyz));
        if (!front) hair.T = float3(0.0f);  // no sheen on the inside of a shell
        albedo = hair.factor < 0.0f ? mix(albedo, float3(0.42f, 0.31f, 0.26f), 0.7f) : albedo * hair.factor;
    }

    const float3 V = normalize(U.eye.xyz - in.world);
    const float2 uv = frameUV(in.world, U);
    const float2 ns = float2(n.x, -n.y);
    const float lighting = U.viewport.w;
    if (fabric == 7) {
        // The lighting rig's LED strips (engine/StageRig): their own light, as bright as the rig says (it chases and
        // pulses them), a little whiter in the middle.
        const float core = pow(saturate(dot(n, V)), 3.0f);
        return StageOut{float4(albedo * (0.75f + 0.45f * core) + core * 0.25f * saturate(dot(albedo, float3(0.6f))), 1.0f), 1.0f, camDist};
    }
    if (fabric == 4) {
        // Neon: glows by itself (bright on a black frame), a brighter core, pulsing on the beat.
        const float core = pow(saturate(dot(n, V)), 2.0f);
        const float3 hue = albedo / max(max(albedo.r, max(albedo.g, albedo.b)), 1e-3f);  // full-strength color
        float3 col = hue * (0.95f + 0.35f * pulse) * (0.75f + 0.35f * core) + float3(0.12f) * core * core;
        return StageOut{float4(col, 1.0f), 1.0f, camDist};
    }
    if (fabric == 6) {
        // The mirror ball: flat mirrors in rows (ballW.y), each reflecting the visuals round it at its own angle and
        // brightness, dark grout between them; a mirror turning a pin spot towards the camera blazes (and the glint
        // pass puts a star on it).
        float2 cell, f;
        const float3 cb = ballFacet(normalize(in.local), U.ballW.y, cell, f);
        const float3 nf = normalize(I.n0.xyz * cb.x + I.n1.xyz * cb.y + I.n2.xyz * cb.z);
        const float3 Vb = normalize(U.eye.xyz - in.world);
        const float3 Rr = reflect(-Vb, nf);
        const float2 uvb = frameUV(in.world, U);
        const float3 env = light.sample(smp, clamp(uvb + float2(Rr.x, -Rr.y) * 0.35f, 0.0f, 1.0f), level(2.0f)).rgb;
        const float3 studioEnv = mix(float3(0.08f, 0.08f, 0.1f), float3(0.95f, 0.95f, 1.0f), smoothstep(-0.2f, 0.7f, Rr.y));
        const float hv = hash21(cell + 0.5f);
        float3 col = (mix(studioEnv, 0.12f + 1.9f * env, U.viewport.w) + 0.2f * studioEnv) * (0.45f + 0.8f * hv) * albedo;
        for (int k = 0; k < 2; ++k)
            col += ballColor(k, light, U) * U.ballL[k].w * pow(saturate(dot(Rr, U.ballL[k].xyz)), 140.0f) * 3.0f;
        const float2 e = min(f, 1.0f - f);
        col *= mix(0.12f, 1.0f, smoothstep(0.03f, 0.11f, min(e.x, e.y)));
        return StageOut{float4(col, 1.0f), 1.0f, camDist};
    }
    // Light from the visuals: around this point of the screen, towards where the normal faces.
    const float3 lv = light.sample(smp, clamp(uv + ns * 0.16f, 0.0f, 1.0f), level(4.5f)).rgb;
    const float3 amb = light.sample(smp, float2(0.5f), level(9.0f)).rgb;
    // Studio key light (upper left, front), soft two-band toon ramp.
    const float3 Lk = normalize(float3(-0.45f, 0.75f, 0.55f));
    const float wrapL = saturate((dot(n, Lk) + 0.35f) / 1.35f);
    const float toon = mix(wrapL, smoothstep(0.4f, 0.52f, wrapL), 0.55f);
    const float3 hemi = mix(float3(0.30f, 0.28f, 0.36f), float3(0.55f, 0.56f, 0.64f), n.y * 0.5f + 0.5f);
    const float3 studio = hemi * 0.62f + float3(1.0f, 0.96f, 0.9f) * toon * 0.72f;
    const float3 visual = (0.14f + 1.7f * lv + 0.6f * amb) * (0.6f + 0.4f * toon);
    const float3 lit = max(mix(studio, visual, lighting), studio * 0.6f);
    const float fres = pow(1.0f - saturate(dot(n, V)), 3.0f);
    const float3 h = normalize(Lk + V);
    float3 col;
    if (fabric == 1 || fabric == 2) {
        // Metallic (lame, sequins, mirrored lenses): mostly a tinted reflection of the visuals around it.
        const float3 Rr = reflect(-V, n);
        const float3 env = light.sample(smp, clamp(uv + float2(Rr.x, -Rr.y) * 0.3f, 0.0f, 1.0f), level(2.5f)).rgb;
        const float3 studioEnv = mix(float3(0.12f, 0.11f, 0.14f), float3(1.1f, 1.05f, 1.0f), smoothstep(-0.3f, 0.6f, Rr.y));
        const float3 refl = mix(studioEnv, 0.25f + 2.2f * env, lighting);
        float3 base = albedo * (0.25f * lit + 0.95f * refl);
        float sparkle = 0.0f;
        if (fabric == 2) {
            // Sequins: little facets, each catching the light on its own beat.
            const float r = max(length(in.local.xz), 1e-3f);
            const float2 cp = float2(atan2(in.local.x, in.local.z) * r, in.local.y) / max(I.ink.w * 0.22f, 1e-4f);
            const float2 cell = floor(cp);
            const float hsh = hash21(cell);
            base *= 0.7f + 0.6f * hsh;
            const float tw = fract(hsh * 13.7f + floor(beat * 2.0f) * 0.618f);
            const float dot0 = 1.0f - smoothstep(0.15f, 0.42f, length(fract(cp) - 0.5f));
            sparkle = step(0.86f, tw) * dot0 * (0.6f + 0.8f * pulse);
        }
        col = base + pow(saturate(dot(n, h)), 70.0f) * 1.1f + sparkle * float3(1.6f) + fres * albedo * 0.6f;
    } else if (fabric == 5) {
        // Latex (the party's balloons): smooth light, no toon step (a hard band across a big round balloon read as
        // two spheres, Peter 2026-11-28); the color glows through the thin rubber at the edges (lit from behind by
        // the visuals); a small sharp window highlight with a soft halo, and a dimmer second one from the visuals.
        // (The visuals' light much blurrier than for a dancer: a sharp edge in the visuals behind would split a big
        // round balloon down the middle.)
        const float3 lvb = light.sample(smp, clamp(uv + ns * 0.22f, 0.0f, 1.0f), level(6.5f)).rgb;
        const float3 tint = mix(float3(1.0f), 0.4f + 1.6f * lvb, lighting);
        const float3 studioSoft = hemi * 0.55f + float3(1.0f, 0.96f, 0.9f) * wrapL * 0.75f;
        const float3 visualSoft = (0.14f + 1.7f * lvb + 0.6f * amb) * (0.65f + 0.35f * wrapL);
        const float3 litSoft = max(mix(studioSoft, visualSoft, lighting), studioSoft * 0.6f);
        const float edge = pow(1.0f - saturate(dot(n, V)), 2.0f);
        const float3 glow = albedo * (0.35f + 0.9f * lighting * (lvb.r + lvb.g + lvb.b) / 3.0f) * edge;
        const float nh = saturate(dot(n, h));
        const float3 Rr = reflect(-V, n);
        const float3 L2 = normalize(float3(0.55f, 0.35f, 0.75f));
        col = albedo * litSoft * 0.9f + glow + (pow(nh, 160.0f) * 1.6f + pow(nh, 18.0f) * 0.12f) * tint +
              pow(saturate(dot(Rr, L2)), 60.0f) * 0.35f * tint;
    } else if (fabric == 8) {
        // Snow (engine/Winter's snowman, the tree skirt's trim): soft white, a cool blue in the shade, glitter: tiny
        // facets catching the light, each on its own half beat.
        col = albedo * mix(lit * float3(0.86f, 0.92f, 1.04f), lit, toon);
        const float3 cp = in.local / max(0.0065f * I.ink.w / 0.05f, 1e-4f);
        const float3 cell = floor(cp);
        const float hsh = hash21(cell.xy + cell.z * 7.13f);
        const float tw = fract(hsh * 13.7f + floor(beat * 2.0f) * 0.618f);
        const float dot0 = 1.0f - smoothstep(0.12f, 0.45f, length(fract(cp) - 0.5f));
        col += step(0.9f, tw) * dot0 * (0.55f + 0.7f * pulse) * float3(1.0f, 1.0f, 1.06f) * saturate(dot(n, V) * 1.5f);
    } else if (fabric == 3) {
        // Velvet: darker where it faces you, a soft sheen in its own color at the edges.
        const float sheen = pow(1.0f - saturate(dot(n, V)), 1.6f);
        col = albedo * lit * 0.62f + albedo * sheen * (0.9f + 0.9f * lighting * (lv.r + lv.g + lv.b) / 1.5f);
    } else {
        col = albedo * lit;
        const float3 tint = mix(float3(1.0f), 0.4f + 1.6f * lv, lighting);
        if (material == 4 && length_squared(hair.T) > 0.5f) {
            // Hair sheen (Kajiya-Kay): a bright band across the strands, broken up strand by strand, and a broad
            // glow in the hair's own color.
            const float th = dot(hair.T, h) + (hair.v - 0.5f) * 0.35f - 0.1f;
            const float sn = sqrt(saturate(1.0f - th * th));
            col += (pow(sn, 90.0f) * 0.3f + pow(sn, 14.0f) * 0.2f * (albedo + 0.05f)) * tint * (0.35f + 0.65f * toon);
        } else {
            // Plastic highlight.
            const float spec = pow(saturate(dot(n, h)), 40.0f) * (material == 2 || material == 4 ? 0.12f : 0.28f);
            col += spec * tint;
        }
    }
    if (material == 3) {
        // Lens: dark glass with a strong highlight (a Shiny lens is mirrored: col above); the frame on the rim.
        if (fabric == 0) col = albedo * lit * 0.6f + pow(saturate(dot(n, h)), 30.0f) * 0.9f + fres * 0.3f;
        const float glint = smoothstep(0.75f, 1.0f, saturate(dot(normalize(float2(in.local.x, in.local.y) + 1e-5f), float2(-0.6f, 0.8f))));
        col += glint * 0.25f * (1.0f - lensRim);
        col = mix(col, I.c1.rgb * lit, lensRim);
        return StageOut{float4(col, 1.0f), 1.0f, camDist};
    }
    // The mirror ball's spots sweeping over it (not in the floor's reflection: they belong to the real surface).
    if (spots && U.lightsN.x > 0.5f) col += albedo * sparkLight(in.world, n, U) * 1.1f;
    if (spots && U.ballP.w > 0.0f) {
        float3 tb;
        const float3 sp = ballSpots(in.world, U, ballColor(0, light, U), ballColor(1, light, U), tb);
        const float facing = saturate(dot(n, tb) * 1.5f);
        col += sp * facing * (albedo * 0.85f + 0.12f + (fabric == 1 || fabric == 2 ? 0.6f : 0.0f));
    }
    // The lighting rig's beams (Peter 2026-12-11): a dancer or a prop in a beam lights up; metallic confetti and foil
    // flash as they tumble through one (a sharp highlight turned to the camera), a latex balloon glows all through.
    if (spots && R.n.x > 0.5f) {
        const bool metal = fabric == 1 || fabric == 2;
        float3 spec;
        const float3 rl = rigLight(R, rsh, in.world, n, V, metal ? 18.0f : fabric == 5 ? 90.0f : 24.0f, spec);
        col += rl * (albedo * 0.9f + (metal ? 0.25f : 0.04f)) + spec * (metal ? 7.0f : fabric == 5 ? 1.4f : 0.3f);
        if (fabric == 5 || (metal && I.geo.y > 0.05f)) {
            // A balloon: lit from inside where the beam passes through it (its middle's light, all over the rubber,
            // stronger at the edges where the light shows through).
            float3 sp;
            const float3 mid = I.m3.xyz + I.m1.xyz * (0.5f * I.geo.x);
            const float3 glow = rigLight(R, rsh, mid, float3(0.0f), V, 0.0f, sp);
            col += albedo * glow * (0.45f + 0.9f * pow(1.0f - saturate(dot(n, V)), 2.0f));
        }
    }
    // Rim: the frame around the silhouette (plus a little studio rim).
    const float3 rimC = light.sample(smp, clamp(uv + ns * 0.08f, 0.0f, 1.0f), level(2.0f)).rgb * 1.8f * lighting +
                        float3(0.3f) * (1.0f - lighting);
    col += fres * rimC * (fabric == 3 ? 0.25f : 0.7f);
    return StageOut{float4(bodyShoulder(col), 1.0f), 1.0f, camDist};
}

// Hair (and a skirt: the two-sided materials) never shows under the floor (y 0): in floor work hanging hair lies on it
// and big hair lags the head a little (2026-11-27). Standing, none reaches it.
static bool hairUnderFloor(const device Inst* inst, BodyOut in) {
    const int material = int(inst[in.iid].c0.w + 0.5f);
    return (material == 2 || material == 4) && in.world.y < 0.0f;
}

fragment StageOut body_fs(BodyOut in [[stage_in]], bool front [[front_facing]], const device Inst* inst [[buffer(0)]],
                        constant StageU& U [[buffer(1)]], constant RigU& R [[buffer(3)]],
                        const device float* rsh [[buffer(4)]], texture2d<float> light [[texture(0)]]) {
    if (hairUnderFloor(inst, in)) discard_fragment();
    return shadeBody(in, front, inst, U, light, true, R, rsh);
}

// Reflections in the floor (reforce.Dancer.Reflection): the bodies mirrored under the floor plane, drawn opaque with
// depth into their own half-size target first (only the nearest surface per pixel: no doubling where parts overlap),
// shaded like the bodies, a little darker, fading with depth below the floor. floor_fs blends that image in once.
vertex BodyOut body_reflect_vs(uint vid [[vertex_id]], uint iid [[instance_id]], const device CapV* mesh [[buffer(0)]],
                               const device Inst* inst [[buffer(1)]], constant StageU& U [[buffer(2)]]) {
    BodyOut o = bodyVertex(vid, iid, mesh, inst, U);
    o.world.y = -o.world.y;
    o.n.y = -o.n.y;
    o.position = U.viewProj * float4(o.world, 1.0f);
    return o;
}

fragment float4 body_reflect_fs(BodyOut in [[stage_in]], bool front [[front_facing]],
                                const device Inst* inst [[buffer(0)]], constant StageU& U [[buffer(1)]],
                                constant RigU& R [[buffer(3)]], const device float* rsh [[buffer(4)]],
                                texture2d<float> light [[texture(0)]]) {
    if (in.world.y > 0.0f) discard_fragment();  // a foot dipping under the floor would mirror above it
    const StageOut o = shadeBody(in, !front, inst, U, light, false, R, rsh);  // mirrored: the winding flips
    const float k = U.floor2.z * exp(-2.4f * -in.world.y);
    return float4(o.color.rgb * 0.85f * k, k);  // premultiplied
}

fragment StageOut outline_fs(BodyOut in [[stage_in]], const device Inst* inst [[buffer(0)]], constant StageU& U [[buffer(1)]]) {
    if (hairUnderFloor(inst, in)) discard_fragment();
    const Inst I = inst[in.iid];
    if (dot(in.local, I.clip.xyz) > I.clip.w) discard_fragment();
    if (int(I.c0.w + 0.5f) == 4 && dot(in.local, I.lips.xyz) > I.lips.w) discard_fragment();
    return StageOut{float4(I.c0.rgb * 0.18f + 0.01f, 1.0f), 1.0f, length(in.world - U.eye.xyz)};
}

// ---- floor
struct FloorOut { float4 position [[position]]; float2 xz; };

vertex FloorOut floor_vs(uint vid [[vertex_id]], constant StageU& U [[buffer(2)]]) {
    const float2 c[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1)};
    const float hw = U.misc.w * 1.6f;
    const float2 xz = float2(mix(-hw, hw, c[vid].x), mix(2.6f, -6.0f, c[vid].y));
    FloorOut o;
    o.position = U.viewProj * float4(xz.x, 0.0f, xz.y, 1.0f);
    o.xz = xz;
    return o;
}

static float3 hue(float h) { return saturate(abs(fract(h + float3(0.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f); }

// How lit a tile is (0..~1) in a floor vibe (engine::FloorVibe, the same order), and how much of its color is the
// floor-wide wash (0 = each tile its own color). `seed` 0..1 varies the vibe each time it comes up. Lit tiles flash on
// the beat and decay through it (`decay`), as the first floor's patterns did.
static float vibeLight(int v, float2 cell, float beat, float seed, constant StageU& U, thread float& wash) {
    const float bi = floor(beat), ph = fract(beat);
    const float decay = exp(-ph * 3.0f);
    const float2 c = (cell + 0.5f) * 0.5f;  // the tile's center (tiles are 0.5 wide)
    const float pi = 3.14159265f;
    wash = 0.0f;
    switch (v) {
    case 0: {  // Checker: alternate tiles flip on every beat
        const float on = fmod(abs(cell.x + cell.y + bi), 2.0f) < 0.5f ? 1.0f : 0.0f;
        return on * (0.3f + 0.7f * decay) + 0.08f;
    }
    case 1: {  // Chase: a lit stripe every 4 tiles runs a tile per beat; across or diagonal, either way (seed)
        const float dir = seed < 0.5f ? 1.0f : -1.0f;
        const float k = fract(seed * 3.7f) < 0.4f ? cell.x + cell.y : cell.x;
        const float on = fract((k * dir - bi) / 4.0f) < 0.26f ? 1.0f : 0.0f;
        return on * (0.3f + 0.7f * decay) + 0.08f;
    }
    case 2: {  // Ripple: a ring runs out every two beats, from a spot along the middle (seed)
        const float2 o = float2((seed - 0.5f) * 2.0f, 0.0f);
        const float on = abs(length(c - o) - fract(beat / 2.0f) * 4.5f) < 0.5f ? 1.0f : 0.0f;
        return on * (0.3f + 0.7f * decay) + 0.08f;
    }
    case 3: {  // Confetti: random tiles on every beat
        const float on = hash21(cell + bi * 17.0f + floor(seed * 64.0f)) > 0.62f ? 1.0f : 0.0f;
        return on * (0.3f + 0.7f * decay) + 0.08f;
    }
    case 4: {  // Twinkle: a fifth of the tiles glow up and fade, each on its own 4-bar clock; a few flash on the beat
        float glow = 0.0f;
        if (hash21(cell * 1.31f + floor(seed * 64.0f)) > 0.8f) {
            const float s = sin(2.0f * pi * (beat / 16.0f + hash21(cell + 5.3f)));
            glow = 0.8f * pow(max(s, 0.0f), 6.0f);
        }
        const float flash = hash21(cell + bi * 13.0f + 2.7f) > 0.95f ? 0.9f * decay : 0.0f;
        return max(glow, flash) + 0.04f;
    }
    case 5: {  // Wash: the whole floor in one slow color, a soft wave rolling through it, breathing on the beat
        wash = 1.0f;
        const float wave = 0.5f + 0.5f * sin(c.x * 0.9f - c.y * 0.5f + beat * pi / 8.0f);
        return 0.2f + 0.2f * wave + 0.22f * decay;
    }
    case 6: {  // Beams: two broad slanted beams sweep across and back every four bars, crossing
        const float hw = U.misc.w * 1.1f;
        const float a = beat * pi / 8.0f + seed * 2.0f * pi;
        const float b1 = 1.0f - smoothstep(0.25f, 0.7f, abs(c.x + 0.35f * c.y - sin(a) * hw));
        const float b2 = 1.0f - smoothstep(0.25f, 0.7f, abs(c.x - 0.35f * c.y + sin(a * 0.75f + 1.3f) * hw));
        return max(b1, b2) * (0.55f + 0.45f * decay) + 0.06f;
    }
    case 7: {  // Breathe: 2x2 blocks in a checker breathe in and out in turn, a breath a bar
        const float2 blk = floor(cell / 2.0f);
        const float par = fmod(abs(blk.x + blk.y), 2.0f) < 0.5f ? 0.0f : 1.0f;
        const float s = 0.5f + 0.5f * cos(pi * (beat / 2.0f + par));
        return 0.06f + s * s * (0.7f + 0.2f * decay);
    }
    case 8: {  // Chill: near dark, a faint glow drifting slowly across
        wash = 1.0f;
        const float d = 0.5f + 0.5f * sin(c.x * 0.6f + c.y * 0.4f - beat * pi / 16.0f);
        return 0.03f + 0.1f * d * d;
    }
    default: return 0.08f;
    }
}

// ---- value noise (the snow's surface)
static float vnoise(float2 p) {
    const float2 i = floor(p), f = p - i;
    const float2 u = f * f * (3.0f - 2.0f * f);
    return mix(mix(hash21(i), hash21(i + float2(1, 0)), u.x), mix(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), u.x), u.y);
}

// A tile's light at floor point xz: its color (rgb) and how lit it is (a).
// The VIP's carpet over the floor at xz (0..1, antialiased over `aa`; 0 without one): inside the ropes, as far as it
// has rolled out (engine/Vip; StageU.room.yzw).
static float vipCarpet(float2 xz, float2 aa, constant StageU& U) {
    if (U.room.w <= 0.0f) return 0.0f;
    const float x1 = U.room.y, z0 = U.room.z;
    const float roll = z0 + 0.03f + U.room.w * (2.7f - z0);  // (the floor quad ends at 2.6)
    const float inX = saturate((x1 - 0.03f - xz.x) / aa.x + 0.5f);
    const float inZ = saturate((xz.y - (z0 + 0.03f)) / aa.y + 0.5f);
    const float inR = saturate((roll - xz.y) / aa.y + 0.5f);
    return inX * inZ * inR;
}

static float4 floorTile(float2 xz, constant StageU& U, texture2d<float> light) {
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float2 cell = floor(xz / 0.5f);
    const float beat = U.floorP.z;
    const float bi = floor(beat);
    // The vibe (engine/FloorVibes), faded in over the one before for a beat or two after a change.
    float wash = 0.0f;
    float lit = vibeLight(int(U.vibe.x + 0.5f), cell, beat, U.vibe2.x, U, wash);
    if (U.vibe.z < 0.999f) {
        float washB = 0.0f;
        const float litB = vibeLight(int(U.vibe.y + 0.5f), cell, beat, U.vibe2.y, U, washB);
        lit = mix(litB, lit, U.vibe.z);
        wash = mix(washB, wash, U.vibe.z);
    }
    lit *= U.vibe.w;  // Floor lights (reforce.Dancer.FloorLights): 1 = full, lower = subtler
    const float lighting = U.viewport.w;
    // Tile colors from the visuals (a spot of the frame per tile), or a rainbow without them.
    float3 vc = light.sample(smp, float2(hash21(cell), hash21(cell + 3.1f)), level(4.0f)).rgb;
    vc = vc / max(max(vc.r, max(vc.g, vc.b)), 0.2f);
    float3 tc = mix(hue(hash21(cell * 1.7f + floor(bi / 4.0f))), vc, lighting);
    if (wash > 0.0f) {
        // A wash: one color drifting smoothly across the floor (the visuals straight above it, or a slow rainbow).
        float3 wc = light.sample(smp, float2(clamp(xz.x / (2.6f * U.misc.w) + 0.5f, 0.0f, 1.0f), 0.62f), level(5.0f)).rgb;
        wc = wc / max(max(wc.r, max(wc.g, wc.b)), 0.2f);
        const float3 wh = hue(fract(xz.x * 0.05f - xz.y * 0.03f + beat / 64.0f + U.vibe2.x));
        tc = mix(tc, mix(wh, wc, lighting), wash);
    }
    return float4(tc, lit);
}

// ---- snow on the dance floor (engine/Snow; docs/dancers-design.md "Snow on the dance floor")
// The layer's height at a floor point (stage units; 0 outside its area).
static float snowAt(texture2d<float> st, float2 xz, constant StageU& U) {
    constexpr sampler ls(filter::linear, address::clamp_to_zero);
    const float2 uv = (xz - float2(U.snowG.x, U.snowG.z)) / float2(U.snowG.y - U.snowG.x, U.snowG.w - U.snowG.z);
    return st.sample(ls, uv).r;
}
// The snow's color over the floor at P, and how much of the floor it covers there (cov). Soft white, shaded by the
// layer's slopes (footprints, ridges) from a key light up front on the left; darker and bluer down in hollows; lit by
// the visuals (the wall of visuals behind it, blurred) as much as Lighting says; thin snow lets the lit tiles glow
// through, and they light it from below; crystals glint.
static float3 snowFloor(float2 xz, float3 P, float3 tc, float lit, texture2d<float> light, texture2d<float> st,
                        constant StageU& U, thread float& cov) {
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float2 cell = float2(U.snowG.y - U.snowG.x, U.snowG.w - U.snowG.z) / float2(st.get_width(), st.get_height());
    const float h = snowAt(st, xz, U);
    cov = smoothstep(0.0015f, 0.009f, h);
    if (cov <= 0.0f) return float3(0.0f);
    const float2 fw = fwidth(xz);
    const float px = max(fw.x, fw.y);  // stage units a pixel here
    // Slopes from the layer, and a fine grain on top (gone where it is finer than the pixels).
    float hx = (snowAt(st, xz + float2(cell.x, 0.0f), U) - snowAt(st, xz - float2(cell.x, 0.0f), U)) / (2.0f * cell.x);
    float hz = (snowAt(st, xz + float2(0.0f, cell.y), U) - snowAt(st, xz - float2(0.0f, cell.y), U)) / (2.0f * cell.y);
    const float grain = (1.0f - smoothstep(0.004f, 0.01f, px)) * 0.5f * smoothstep(0.003f, 0.012f, h);
    {
        // Soft swells a hand or two across (fresh snow is never flat), where it is deep enough to have them.
        const float2 q = xz * 5.0f + float2(0.0f, 3.7f);
        const float n0 = vnoise(q), nx = vnoise(q + float2(0.1f, 0.0f)), nz = vnoise(q + float2(0.0f, 0.1f));
        const float deep = smoothstep(0.006f, 0.02f, h);
        hx += (nx - n0) * 1.4f * deep;
        hz += (nz - n0) * 1.4f * deep;
    }
    {
        const float2 q = xz * 55.0f;
        const float n0 = vnoise(q), nx = vnoise(q + float2(0.25f, 0.0f)), nz = vnoise(q + float2(0.0f, 0.25f));
        hx += (nx - n0) * 4.0f * grain;
        hz += (nz - n0) * 4.0f * grain;
    }
    // (Deep: the surface's own slopes, steep enough as they are.)
    const float tilt = U.snowA.z > 0.0f ? 1.0f : 1.3f;
    const float3 n = normalize(float3(-hx * tilt, 1.0f, -hz * tilt));
    const float3 key = normalize(float3(-0.45f, 0.8f, 0.5f));
    const float wrap = saturate((dot(n, key) + 0.3f) / 1.3f);
    // Hollows: lower than round about (inside a footprint, along a trail, the foot of a ridge).
    const float2 r = cell * 3.5f;
    const float around = 0.25f * (snowAt(st, xz + float2(r.x, 0.0f), U) + snowAt(st, xz - float2(r.x, 0.0f), U) +
                                  snowAt(st, xz + float2(0.0f, r.y), U) + snowAt(st, xz - float2(0.0f, r.y), U));
    const float cav = saturate((around - h) * 40.0f / max(1.0f, 0.6f * U.snowA.z));
    // The visuals' light on it: the wall of visuals behind it, much blurred (and their overall color).
    const float3 wallP = float3(P.x * 0.85f, 1.1f, U.floor2.y);
    const float3 vis = 0.7f * light.sample(smp, saturate(frameUV(wallP, U)), level(5.5f)).rgb +
                       0.3f * light.sample(smp, float2(0.5f), level(8.0f)).rgb;
    const float lighting = U.viewport.w;
    const float3 studio = float3(0.9f, 0.93f, 1.0f) * (0.38f + 0.6f * wrap);
    const float3 visL = (0.22f + 1.5f * vis) * (0.5f + 0.5f * wrap);
    float3 c = mix(studio, visL, lighting * 0.65f);
    c *= mix(float3(1.0f), float3(0.55f, 0.66f, 0.88f), cav * 0.85f);
    // Thin snow: the lit tiles glow through it (and light it from below a little where it is thick).
    const float thin = exp(-h / 0.007f);
    c += tc * lit * (0.06f + 0.8f * thin);
    // Crystals glinting: a few cells in a fine grid each twinkling on its own clock, brighter in bright light.
    {
        const float2 g = xz * 70.0f;
        const float2 gi = floor(g);
        const float s = hash21(gi + 17.3f);
        if (s > 0.93f) {
            const float2 o = float2(hash21(gi + 3.1f), hash21(gi + 7.7f)) * 0.6f + 0.2f;
            const float d = length(g - gi - o) * 70.0f / max(px * 70.0f, 1.0f);
            const float spot = exp(-d * d * 1.5f);
            const float tw = pow(saturate(sin(U.snowA.y * (1.5f + 2.5f * s) + s * 91.0f)), 16.0f);
            c += (0.8f + 1.2f * vis) * spot * tw * smoothstep(0.004f, 0.012f, h) * 1.4f;
        }
    }
    // Bright, but easing off towards white instead of clipping (its strongest channel past .8; the hue kept).
    c *= 1.25f;
    const float m = max(c.r, max(c.g, c.b));
    if (m > 0.8f) c *= (0.8f + 0.2f * (1.0f - exp(-(m - 0.8f) / 0.2f))) / m;
    return c;
}

// The floor at xz, `y` up (0: the floor; deep snow's surface over it: the same shading at its height, so where the
// snow is gone the two are one), at the pixel fragPos.
static StageOut floorShade(float2 xzIn, float yIn, float4 fragPos, constant StageU& U, constant RigU& R,
                           const device float* rsh, texture2d<float> light, texture2d<float> frame,
                           texture2d<float> dancers, texture2d<float> snow) {
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    // The dancers' reflection (body_reflect_fs, premultiplied), blended into the floor's surface once.
    float4 dref = float4(0.0f);
    if (U.floor2.z > 0.0f) {
        constexpr sampler rs(filter::linear, address::clamp_to_edge);
        dref = dancers.sample(rs, fragPos.xy / U.viewport.xy);
    }
    const float2 xz = xzIn;
    const float tile = 0.5f;
    const float2 f = fract(xz / tile);
    const float grout = min(min(f.x, 1.0f - f.x), min(f.y, 1.0f - f.y));
    const float gw = max(fwidth(xz.x / tile), fwidth(xz.y / tile));
    const float g = smoothstep(0.025f, 0.025f + gw * 1.5f + 0.02f, grout);
    const float4 tl = floorTile(xz, U, light);
    const float3 tc = tl.rgb;
    const float lit = tl.a;
    // A glossy opaque floor in front of a wall of visuals: the view ray reflects off the floor (from the eye's
    // mirror image below it) and meets the wall at z = wallZ; what the camera sees at that point of the wall is
    // what the floor shows there.
    const float3 E = U.eye.xyz;
    const float3 P = float3(xz.x, yIn, xz.y);
    const float3 Em = float3(E.x, -E.y, E.z);
    const float3 dr = P - Em;
    const float wallZ = U.floor2.y;
    float3 col = float3(0.025f, 0.025f, 0.035f);
    float reflW = 0.0f;
    float3 refl = float3(0.0f);
    if (dr.z < -1e-4f && P.z > wallZ) {
        const float3 W = P + dr * ((wallZ - P.z) / dr.z);
        float2 uvR = frameUV(W, U);
        const float edge = smoothstep(-0.02f, 0.03f, min(min(uvR.x, 1.0f - uvR.x), min(uvR.y, 1.0f - uvR.y)));
        uvR = clamp(uvR, 0.0f, 1.0f);
        constexpr sampler fs(filter::linear, address::clamp_to_edge);
        // Slightly glossy: the sharp frame with a little of its blurred copy.
        refl = mix(frame.sample(fs, uvR).rgb, light.sample(smp, uvR, level(1.0f)).rgb, 0.3f);
        // Fresnel: stronger at grazing angles (towards the back).
        const float3 V = normalize(E - P);
        // (From the drone: past the frame's edge the wall is dark, so is its reflection.)
        reflW = (0.4f + 0.5f * pow(1.0f - saturate(V.y), 3.0f)) * mix(U.view.x > 0.5f ? 0.0f : 0.55f, 1.0f, edge);
    }
    col += tc * lit * 0.85f + refl * reflW * mix(0.35f, 1.0f, g) * (1.0f - 0.45f * lit);
    // The VIP's carpet (engine/Vip; Peter 2026-12-03): deep red velvet inside the ropes with a gold trim along them,
    // rolled out from the back rope towards the camera as the area comes up, to the front of the floor (and rolled back
    // up as it goes). Velvet doesn't reflect (Peter 2026-12-03: "carpet is not reflective"): neither the wall nor the
    // dancers.
    float vip = 0.0f;
    if (U.room.w > 0.0f) {
        const float x1 = U.room.y, z0 = U.room.z;
        const float2 aa = max(fwidth(xz), float2(1e-4f));
        const float roll = z0 + 0.03f + U.room.w * (2.7f - z0);
        vip = vipCarpet(xz, aa, U);
        if (vip > 0.0f) {
            const float3 V = normalize(E - P);
            const float sheen = pow(1.0f - saturate(V.y), 2.0f);
            const float2 pile = floor(xz * 160.0f);
            const float n = fract(sin(dot(pile, float2(12.9898f, 78.233f))) * 43758.5453f);
            const float3 wash = light.sample(smp, frameUV(P, U), level(3.0f)).rgb;
            const float glow = 0.45f + 0.9f * dot(wash, float3(0.3f, 0.5f, 0.2f));
            float3 c = float3(0.26f, 0.014f, 0.045f) * (0.86f + 0.14f * n) * glow + float3(0.45f, 0.06f, 0.12f) * sheen * 0.5f;
            // The gold trim: a band along the side and back edges, a thin line inside it.
            const float dE = min(x1 - 0.03f - xz.x, xz.y - (z0 + 0.03f));
            const float w = max(aa.x, aa.y);
            const float band = 1.0f - smoothstep(0.045f, 0.045f + w, dE);
            const float line = smoothstep(0.075f - w, 0.075f, dE) * (1.0f - smoothstep(0.088f, 0.088f + w, dE));
            const float3 gold = float3(0.95f, 0.66f, 0.22f) * (0.55f + 0.6f * glow) * (0.9f + 0.1f * n);
            c = mix(c, gold, max(band, line));
            // The rolled-out edge: the roll itself, a brighter lip.
            const float lip = 1.0f - smoothstep(0.0f, 0.05f, roll - xz.y);
            c *= 1.0f + 0.5f * lip * (U.room.w < 1.0f ? 1.0f : 0.0f);
            col = mix(col, c, vip);
        }
    }
    col = col * (1.0f - dref.a * (1.0f - vip)) + dref.rgb * (1.0f - vip);
    // Snow lying on the floor (engine/Snow): over the tiles, the reflections and the carpet; cleared where the dancers
    // walked it away.
    float snowCov = 0.0f;
    if (U.snowA.x > 0.0f) {
        const float3 sc = snowFloor(xz, P, tc, lit, light, snow, U, snowCov);
        // (A soft sheen of the wall of visuals on it, at grazing angles.)
        col = mix(col, sc + refl * reflW * 0.12f, snowCov);
    }
    // The spark fountains' warm pools.
    if (U.lightsN.x > 0.5f) col += sparkLight(P, float3(0.0f, 1.0f, 0.0f), U) * 0.7f;
    // The flames mirrored in the glossy floor (not the carpet): each flame's light (the far-reaching ones) as a column
    // of fire from the floor to twice its height, where the view ray bounced off the floor passes it: a streak towards
    // the camera, blurred by the floor's gloss the further it goes.
    if (U.lightsN.x > 0.5f && vip < 1.0f) {
        const float3 V = normalize(E - P);
        const float2 Rh = float2(-V.x, -V.z);
        const float rh2 = max(dot(Rh, Rh), 1e-6f);
        const float fres = 0.4f + 0.5f * pow(1.0f - saturate(V.y), 3.0f);
        float3 glow = float3(0.0f);
        for (int i = 0; i < int(U.lightsN.x + 0.5f); ++i) {
            if (U.lightsC[i].w > 3.0f) continue;  // (the sparks: small and low)
            const float3 L = U.lights[i].xyz;
            const float s = dot(L.xz - P.xz, Rh) / rh2;
            if (s <= 0.0f) continue;
            const float d = length(P.xz + Rh * s - L.xz), y = s * V.y;
            const float w = 0.07f + 0.06f * s;
            glow += U.lightsC[i].rgb * U.lights[i].w * exp(-d * d / (w * w)) * (1.0f - smoothstep(1.2f * L.y, 2.2f * L.y, y)) /
                    (1.0f + 0.6f * s);
        }
        col += glow * fres * 0.35f * (1.0f - vip);
    }
    // The mirror ball's spots sweeping over the floor.
    if (U.ballP.w > 0.0f) {
        float3 tb;
        col += ballSpots(P, U, ballColor(0, light, U), ballColor(1, light, U), tb) * 0.6f * saturate(tb.y * 2.0f);
    }
    // The lighting rig's beams: bright pools, the dancers' shadows in them.
    if (R.n.x > 0.5f) {
        float3 sp;
        const float3 V = normalize(E - P);
        col += rigLight(R, rsh, P, float3(0.0f, 1.0f, 0.0f), V, 30.0f, sp) * 0.55f + sp * 0.35f * (1.0f - vip);
    }
    col *= mix(0.45f, 1.0f, mix(g, 1.0f, max(vip, snowCov)));  // (the carpet and the snow cover the grout)
    // The floor runs into the wall of visuals and stops there, on a tile line (Peter 2026-11-28: as though the visuals
    // were a wall standing on it; it used to fade out over the last tile): a hard edge, antialiased, and a little
    // darker in the last bit of floor, where the wall shades it.
    const float back = xz.y - wallZ;
    col *= mix(0.7f, 1.0f, smoothstep(0.0f, 0.4f, back));
    // Opaque to the frame's sides; meets the wall behind the dancers.
    const float hw = U.misc.w;
    const float ex = 1.0f - smoothstep(hw * 1.3f, hw * 1.55f, abs(xz.x));
    const float ez = saturate(back / max(fwidth(xz.y), 1e-5f) + 0.5f) * (1.0f - smoothstep(1.2f, 2.5f, xz.y));
    const float a = U.floorP.x * ex * ez;
    float s = 0.0f;
    const int count = int(U.misc.y + 0.5f);
    for (int i = 0; i < count; ++i) {
        const float4 sh = U.shadows[i];
        const float d = length(xz - sh.xy) / sh.z;
        s = max(s, (1.0f - smoothstep(0.25f, 1.0f, d)) * sh.w);
    }
    s *= U.floorP.y;
    const float alpha = max(a, s * 0.55f);
    return StageOut{float4(col * a * (1.0f - 0.8f * s), alpha), alpha, kFarDist};
}

fragment StageOut floor_fs(FloorOut in [[stage_in]], constant StageU& U [[buffer(1)]],
                         constant RigU& R [[buffer(3)]], const device float* rsh [[buffer(4)]],
                         texture2d<float> light [[texture(0)]], texture2d<float> frame [[texture(1)]],
                         texture2d<float> dancers [[texture(2)]], texture2d<float> snow [[texture(3)]]) {
    // Deep snow: its own surface (snow_vs) draws the floor over the snow's area, at the snow's height.
    if (U.snowA.w > 0.0f && in.xz.x > U.snowG.x && in.xz.x < U.snowG.y && in.xz.y > U.snowG.z && in.xz.y < U.snowG.w)
        discard_fragment();
    return floorShade(in.xz, 0.0f, in.position, U, R, rsh, light, frame, dancers, snow);
}

// ---- deep snow (engine/Snow deep): the layer as a surface over the floor, a vertex at every other corner of its
// cells (the mean of the four cells round it; 0 along the area's edge, so it comes down to the floor there; quads 2 x 2
// cells, 3 cm: smaller ones cost twice as much for little more, the shading has the layer's every cell anyway), drawn
// with depth so the dancers' feet sink into it and its drifts stand in front of what is behind them.
constant uint kSnowQuad = 2u;
struct SnowSurfOut { float4 position [[position]]; float2 xz; float y; };

vertex SnowSurfOut snow_vs(uint vid [[vertex_id]], constant StageU& U [[buffer(2)]], texture2d<float> st [[texture(0)]]) {
    const uint w = st.get_width(), h = st.get_height();
    const uint qw = w / kSnowQuad, qh = h / kSnowQuad;
    const uint cell = vid / 6u, corner = vid % 6u;
    const uint2 c = uint2(cell % qw, qh - 1u - cell / qw);  // (front rows first: what they hide is never shaded)
    const uint2 o[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(1, 0), uint2(1, 1), uint2(0, 1)};
    const uint2 k = (c + o[corner]) * kSnowQuad;
    const float2 uv = float2(k) / float2(w, h);
    float y = 0.0f;
    if (k.x > 0u && k.y > 0u && k.x < w && k.y < h) {
        constexpr sampler ls(filter::linear, address::clamp_to_edge);
        y = st.sample(ls, uv, level(0.0f)).r;
    }
    const float2 xz = float2(mix(U.snowG.x, U.snowG.y, uv.x), mix(U.snowG.z, U.snowG.w, uv.y));
    SnowSurfOut out;
    out.position = U.viewProj * float4(xz.x, y, xz.y, 1.0f);
    out.xz = xz;
    out.y = y;
    return out;
}

fragment StageOut snow_fs(SnowSurfOut in [[stage_in]], constant StageU& U [[buffer(1)]],
                          constant RigU& R [[buffer(3)]], const device float* rsh [[buffer(4)]],
                          texture2d<float> light [[texture(0)]], texture2d<float> frame [[texture(1)]],
                          texture2d<float> dancers [[texture(2)]], texture2d<float> snow [[texture(3)]]) {
    return floorShade(in.xz, in.y, in.position, U, R, rsh, light, frame, dancers, snow);
}

// ---- light texture and composite
struct QuadOut { float4 position [[position]]; float2 uv; };

vertex QuadOut quad_vs(uint vid [[vertex_id]]) {
    const float2 p = float2((vid << 1) & 2, vid & 2);
    QuadOut o;
    o.position = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    o.uv = float2(p.x, 1.0f - p.y);
    return o;
}

fragment float4 light_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]], constant float2& texel [[buffer(0)]]) {
    constexpr sampler smp(filter::linear, address::clamp_to_edge);
    const float2 d = texel * 0.25f;
    const float3 c = 0.25f * (src.sample(smp, in.uv + float2(-d.x, -d.y)).rgb + src.sample(smp, in.uv + float2(d.x, -d.y)).rgb +
                              src.sample(smp, in.uv + float2(-d.x, d.y)).rgb + src.sample(smp, in.uv + float2(d.x, d.y)).rgb);
    return float4(c, 1.0f);
}

// The stage at half size (one bilinear tap: the mean of its 2 x 2), premultiplied, for the smoke to see behind it.
fragment float4 stagehalf_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]]) {
    constexpr sampler smp(filter::linear, address::clamp_to_edge);
    return src.sample(smp, in.uv);
}

// `opacity`: the whole stage fades (reforce: hiding the dancers, DancerStage::opacity).
fragment float4 composite_fs(QuadOut in [[stage_in]], texture2d<float> stage [[texture(0)]], constant float& opacity [[buffer(0)]]) {
    return stage.read(uint2(in.position.xy)) * opacity;
}

// The tracked Syphon alpha (alpha writes only): a' = opaque + (1 - opaque) * a.
fragment float4 composite_alpha_fs(QuadOut in [[stage_in]], texture2d<float> opaque [[texture(0)]],
                                   constant float& opacity [[buffer(0)]]) {
    return float4(0.0f, 0.0f, 0.0f, opaque.read(uint2(in.position.xy)).r * opacity);
}

// ---- the mirror ball's light in the room (drawn in the stage pass after the bodies: depth tested, nothing written
// but light; alpha 0 adds it to what is under it)
// Its spots on the wall of visuals: a plane at the wall, behind everything.
struct WallOut { float4 position [[position]]; float3 world; };

vertex WallOut wall_vs(uint vid [[vertex_id]], constant StageU& U [[buffer(2)]]) {
    const float2 c[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1)};
    const float3 w = float3(mix(-14.0f, 14.0f, c[vid].x), mix(0.0f, 16.0f, c[vid].y), U.floor2.y);
    WallOut o;
    o.position = U.viewProj * float4(w, 1.0f);
    o.world = w;
    return o;
}

fragment StageOut wall_fs(WallOut in [[stage_in]], constant StageU& U [[buffer(1)]], constant RigU& R [[buffer(3)]],
                         const device float* rsh [[buffer(4)]], texture2d<float> light [[texture(0)]]) {
    float3 tb;
    float3 sp = ballSpots(in.world, U, ballColor(0, light, U), ballColor(1, light, U), tb) * saturate(tb.z * 1.5f) * U.ballW.x;
    // The lighting rig's beams landing on the wall of visuals.
    if (R.n.x > 0.5f) {
        float3 spec;
        sp += rigLight(R, rsh, in.world, float3(0.0f, 0.0f, 1.0f), float3(0.0f, 0.0f, 1.0f), 0.0f, spec) * 0.4f;
    }
    return StageOut{float4(sp, 0.0f), 0.0f, 0.0f};
}

// Its beams in the haze: one thin quad per mirror and pin spot (instance: pin spot k's mirrors k * facets ..,
// then the two pin spots' own beams), from the ball to where the beam lands (the floor, the wall, or out of the
// frame), as wide as the beam's cone there; a mirror facing away from its pin spot draws nothing.
struct BeamOut {
    float4 position [[position]];
    float3 world;
    float u;        // across: -1 .. 1
    float along;    // distance from the ball
    float bright;
    float3 color;
};

vertex BeamOut beam_vs(uint vid [[vertex_id]], uint iid [[instance_id]], constant StageU& U [[buffer(2)]],
                       constant int& facets [[buffer(3)]], texture2d<float> light [[texture(0)]]) {
    BeamOut o;
    o.position = float4(0.0f, 0.0f, 2.0f, 1.0f);  // culled
    o.world = float3(0.0f);
    o.u = 0.0f;
    o.along = 0.0f;
    o.bright = 0.0f;
    o.color = float3(0.0f);
    const float3 B = U.ballP.xyz;
    const float R = U.ballP.w;
    float3 A, Ep;
    float wA, wE, bright;
    int k;
    bool pin = false;
    if (int(iid) >= 2 * facets) {
        // A pin spot's own beam, from off the frame onto the ball.
        k = min(int(iid) - 2 * facets, 1);
        pin = true;
        const float3 l = U.ballL[k].xyz;
        A = B + l * 9.0f;
        Ep = B + l * (R * 0.9f);
        wA = 0.45f;
        wE = R * 1.7f;
        bright = U.ballL[k].w * 0.3f;
    } else {
        k = int(iid) / facets;
        float row, col;
        if (!ballFacetAt(int(iid) - k * facets, U.ballK.y, row, col)) return o;
        const float3 n = fromBall(ballFacetCenter(row, col, U.ballK.y), U);
        const float3 l = U.ballL[k].xyz;
        const float nl = dot(n, l);
        if (nl <= 0.05f || U.ballL[k].w <= 0.0f) return o;
        // Beams from half the mirrors (picked at random; every mirror still throws its spot): half the cost, and
        // less of a hedgehog.
        const float pick = hash21(float2(row, col) + float(k) * 37.0f);
        if (pick < 0.5f) return o;
        const float3 r = 2.0f * nl * n - l;
        A = B + r * (R * 1.02f);
        float t = 12.0f;
        if (r.y < -1e-4f) t = min(t, -B.y / r.y);
        if (r.z < -1e-4f) t = min(t, (U.floor2.y - B.z) / r.z);
        if (r.z > 1e-4f) t = min(t, (U.view.y - 2.5f - B.z) / r.z);  // never close past the stage camera
        Ep = B + r * t;
        wA = 0.015f;
        wE = 0.015f + 2.0f * U.ballK.x * t;
        bright = U.ballL[k].w * (0.6f + 0.55f * pick) * 1.5f;
    }
    const float4 cA = U.viewProj * float4(A, 1.0f), cE = U.viewProj * float4(Ep, 1.0f);
    if (cA.w < 0.05f || cE.w < 0.05f) return o;
    const float2 hv = U.viewport.xy * 0.5f;
    float2 d2 = cE.xy / cE.w * hv - cA.xy / cA.w * hv;
    const float l2 = length(d2);
    if (l2 < 0.5f) return o;
    d2 /= l2;
    const float2 perp = float2(-d2.y, d2.x);
    const bool end = (vid & 1u) != 0u;
    const float side = (vid & 2u) != 0u ? 1.0f : -1.0f;
    const float4 c = end ? cE : cA;
    const float px = 0.5f * (end ? wE : wA) * U.eye.w * hv.y / c.w;  // half its width, pixels
    const float hpx = max(px, 1.0f);
    o.position = c + float4(perp * side * hpx / hv * c.w, 0.0f, 0.0f);
    o.world = end ? Ep : A;
    o.u = side;
    o.along = pin ? 3.0f : length(o.world - B);
    o.bright = bright * (px / hpx);  // thinner than a pixel: dimmer instead
    o.color = ballColor(k, light, U);
    return o;
}

fragment StageOut beam_fs(BeamOut in [[stage_in]], constant StageU& U [[buffer(1)]],
                          const device float* grid [[buffer(2)]], texture3d<float> noise [[texture(1)]]) {
    constexpr sampler s3(filter::linear, address::repeat);
    const float3 P = in.world;
    const float t = U.fogA.w;
    // The haze it shows in: thin everywhere, patchy and slowly drifting; much thicker in the low fog.
    const float haze = U.ballK.z * (0.3f + 1.2f * noise.sample(s3, P * 0.25f + float3(0.02f * t, 0.012f * t, 0.0f)).r);
    const float fog = fogDensity(P, U, noise, grid) * 3.0f;
    const float near = smoothstep(0.0f, 0.7f, in.along) / (1.0f + 0.22f * in.along);
    const float3 col = in.color * in.bright * exp(-in.u * in.u * 2.5f) * (haze + fog) * near * U.ballW.z;
    return StageOut{float4(col, 0.0f), 0.0f, 0.0f};
}

// Glints: a star on each mirror of the ball that turns a pin spot right at the camera (instance: a look mirror).
struct GlintOut { float4 position [[position]]; float2 q; float3 color; };

vertex GlintOut glint_vs(uint vid [[vertex_id]], uint iid [[instance_id]], constant StageU& U [[buffer(2)]],
                         texture2d<float> light [[texture(0)]]) {
    GlintOut o;
    o.position = float4(0.0f, 0.0f, 2.0f, 1.0f);
    o.q = float2(0.0f);
    o.color = float3(0.0f);
    float row, col;
    if (!ballFacetAt(int(iid), U.ballW.y, row, col)) return o;
    const float3 n = fromBall(ballFacetCenter(row, col, U.ballW.y), U);
    const float3 Pf = U.ballP.xyz + n * U.ballP.w;
    const float3 e = normalize(U.eye.xyz - Pf);
    if (dot(n, e) < 0.15f) return o;
    float3 c = float3(0.0f);
    float g = 0.0f;
    for (int k = 0; k < 2; ++k) {
        const float3 l = U.ballL[k].xyz;
        const float nl = dot(n, l);
        if (nl <= 0.0f || U.ballL[k].w <= 0.0f) continue;
        const float gk = pow(saturate(dot(2.0f * nl * n - l, e)), 140.0f) * U.ballL[k].w;
        c += gk * ballColor(k, light, U);
        g += gk;
    }
    if (g < 0.12f) return o;
    const float4 cc = U.viewProj * float4(Pf + e * (U.ballP.w * 0.7f), 1.0f);
    const float size = U.viewport.y * (0.01f + 0.03f * min(g, 1.5f));  // half its size, pixels
    const float2 corner = float2((vid & 1u) != 0u ? 1.0f : -1.0f, (vid & 2u) != 0u ? 1.0f : -1.0f);
    o.position = cc + float4(corner * size / (U.viewport.xy * 0.5f) * cc.w, 0.0f, 0.0f);
    o.q = corner;
    o.color = c;
    return o;
}

fragment StageOut glint_fs(GlintOut in [[stage_in]], constant StageU& U [[buffer(1)]]) {
    const float2 q = in.q;
    const float core = exp(-dot(q, q) * 30.0f);
    const float star = exp(-abs(q.y) * 70.0f) * (1.0f - abs(q.x)) + exp(-abs(q.x) * 70.0f) * (1.0f - abs(q.y));
    return StageOut{float4(in.color * (core * 1.6f + star) * U.ballW.w, 0.0f), 0.0f, 0.0f};
}

// ---- snowflakes and kicked-up snow (engine/Snow): a soft round sprite each facing the camera, stretched along its
// motion over a 60th of a second, lit by the visuals behind it (or the studio light), in the stage pass (behind and in
// front of the dancers by their depth).
struct FlakeOut { float4 position [[position]]; float2 q; float3 color; float alpha; float stretch; };

vertex FlakeOut flake_vs(uint vid [[vertex_id]], uint iid [[instance_id]], constant StageU& U [[buffer(2)]],
                         const device float4* F [[buffer(3)]], texture2d<float> light [[texture(0)]]) {
    FlakeOut o;
    o.position = float4(0.0f, 0.0f, 2.0f, 1.0f);
    o.q = float2(0.0f);
    o.color = float3(0.0f);
    o.alpha = 0.0f;
    o.stretch = 0.0f;
    const float4 a = F[iid * 2], b = F[iid * 2 + 1];
    const float3 P = a.xyz;
    const bool dust = a.w < 0.0f;
    const float4 c = U.viewProj * float4(P, 1.0f);
    if (c.w < 0.2f) return o;
    const float ppu = U.eye.w * U.viewport.y * 0.5f / c.w;  // pixels a stage unit at its distance
    float rpx = 0.5f * abs(a.w) * ppu;
    float alpha = b.w * (dust ? 0.8f : 0.92f);
    const float minR = 1.1f * U.viewport.y / 1080.0f + 0.6f;  // (tiny ones bigger and fainter: no shimmer)
    if (rpx < minR) {
        alpha *= (rpx / minR) * (rpx / minR);
        rpx = minR;
    }
    const float4 c2 = U.viewProj * float4(P + b.xyz * (1.0f / 60.0f), 1.0f);
    const float2 sv = (c2.xy / max(c2.w, 1e-3f) - c.xy / c.w) * U.viewport.xy * 0.5f;
    const float sl = min(length(sv), 40.0f);
    const float2 ax = sl > 0.3f ? sv / max(length(sv), 1e-4f) : float2(0.0f, 1.0f);
    const float2 ay = float2(-ax.y, ax.x);
    const float2 corner = float2((vid & 1u) != 0u ? 1.0f : -1.0f, (vid & 2u) != 0u ? 1.0f : -1.0f);
    const float ext = rpx + 0.5f * sl;
    const float2 off = ax * corner.x * ext + ay * corner.y * rpx;
    o.position = c + float4(off / (U.viewport.xy * 0.5f) * c.w, 0.0f, 0.0f);
    o.q = float2(corner.x * ext / rpx, corner.y);
    o.stretch = 0.5f * sl / rpx;
    o.alpha = alpha / (1.0f + 0.6f * o.stretch);
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float3 vis = light.sample(smp, saturate(frameUV(P, U)), level(4.0f)).rgb;
    // (White first: a flake tinted like the visuals behind it vanishes into them.)
    o.color = mix(float3(0.96f, 0.97f, 1.0f), 0.6f + 0.8f * vis, U.viewport.w * 0.25f) * (dust ? 0.94f : 1.0f);
    return o;
}

fragment StageOut flake_fs(FlakeOut in [[stage_in]]) {
    const float qx = max(abs(in.q.x) - in.stretch, 0.0f);
    const float d = length(float2(qx, in.q.y));
    const float a = (1.0f - smoothstep(0.25f, 1.0f, d)) * in.alpha;
    return StageOut{float4(min(in.color, float3(1.0f)) * a, a), a * 0.7f, 0.0f};
}

// ---- flat toon dancers (engine/ToonFlats; Peter 2026-12-19, a prototype): a cartoon cutout on an upright card
// standing on its feet, turned round its upright axis to face the eye, its edges by alpha to coverage (depth written:
// sorted with the 3D dancers by the depth buffer). A little light from the visuals (FlatU misc.y); mirrored under
// the floor for the reflection.
struct FlatU {
    float4 feet;  // xyz, alpha
    float4 size;  // width, height, anchor x, anchor y (fractions from the top left)
    float4 uv;    // u0, v0, u1, v1
    float4 misc;  // mirror (1), light from the visuals (0..1), -, -
    float4 face;  // xyz: the eye the card turns to (the stage camera's, in the drone's view too)
};
struct FlatOut { float4 position [[position]]; float3 world; float2 uv; float3 tint; };

vertex FlatOut flat_vs(uint vid [[vertex_id]], constant StageU& U [[buffer(2)]], constant FlatU& F [[buffer(3)]],
                       constant float& mirrorY [[buffer(4)]], texture2d<float> light [[texture(0)]]) {
    const float2 c = float2(float(vid & 1u), float((vid >> 1) & 1u));  // 0..1 from the top left
    const float3 feet = F.feet.xyz;
    float3 d = F.face.xyz - feet;
    d.y = 0.0f;
    const float dl = length(d);
    const float3 right = dl > 1e-4f ? float3(d.z, 0.0f, -d.x) / dl : float3(1.0f, 0.0f, 0.0f);
    const float x = (c.x - F.size.z) * F.size.x;
    const float y = (F.size.w - c.y) * F.size.y;
    float3 w = feet + right * x + float3(0.0f, y, 0.0f);
    FlatOut o;
    o.world = w;
    w.y *= mirrorY;
    o.position = U.viewProj * float4(w, 1.0f);
    const float u = F.misc.x > 0.5f ? 1.0f - c.x : c.x;
    o.uv = float2(mix(F.uv.x, F.uv.z, u), mix(F.uv.y, F.uv.w, c.y));
    // The visuals' light round the card's middle (blurry), a little of it: the flat look kept.
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float3 mid = feet + float3(0.0f, 0.5f * F.size.y, 0.0f);
    const float3 vis = light.sample(smp, saturate(frameUV(mid, U)), level(5.0f)).rgb;
    o.tint = mix(float3(1.0f), 0.62f + 0.75f * vis, F.misc.y * U.viewport.w);
    return o;
}

fragment StageOut flat_fs(FlatOut in [[stage_in]], constant StageU& U [[buffer(1)]], constant FlatU& F [[buffer(3)]],
                          texture2d<float> atlas [[texture(0)]]) {
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge, max_anisotropy(4));
    const float4 t = atlas.sample(smp, in.uv);  // premultiplied
    const float a = t.a * F.feet.w;
    if (a < max(0.02f, F.misc.z)) discard_fragment();
    const float3 rgb = t.rgb / max(t.a, 1e-3f) * in.tint;
    // (Alpha to coverage, no blending: the color straight, its alpha the samples covered.)
    return StageOut{float4(min(rgb, float3(1.0f)), a), a, length(in.world - U.eye.xyz)};
}

fragment float4 flat_reflect_fs(FlatOut in [[stage_in]], constant StageU& U [[buffer(1)]],
                                constant FlatU& F [[buffer(3)]], texture2d<float> atlas [[texture(0)]]) {
    if (in.world.y < 0.0f) discard_fragment();  // (what hangs below the feet would mirror above the floor)
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float4 t = atlas.sample(smp, in.uv);
    if (t.a * F.feet.w < 0.5f) discard_fragment();
    const float k = U.floor2.z * exp(-2.4f * in.world.y);
    return float4(t.rgb / max(t.a, 1e-3f) * in.tint * 0.85f * k, k);  // premultiplied
}

// ---- low fog and CO2: raymarched per pixel after the stage pass and laid over it
// The floor's tile light seen from above (a small image over the stir grid's area, mipmapped: the fog takes the
// light of the tiles under it, blurrier the higher it is).
fragment float4 floorlight_fs(QuadOut in [[stage_in]], constant StageU& U [[buffer(0)]], texture2d<float> light [[texture(0)]]) {
    const float2 xz = float2(mix(U.fogG.x, U.fogG.y, in.uv.x), mix(U.fogG.z, U.fogG.w, in.uv.y));
    const float4 t = floorTile(xz, U, light);
    // (Not under the VIP's carpet: the tiles there are covered; Peter 2026-12-03: "The floor under the carpet should
    // not illuminate the fog above the carpet".)
    const float2 cell = float2(U.fogG.y - U.fogG.x, U.fogG.w - U.fogG.z) / float2(128.0f, 64.0f);
    const float covered = vipCarpet(xz, abs(cell), U);
    return float4(t.rgb * t.a * U.floorP.x * (1.0f - covered), 1.0f);
}

// The light a bit of fog at P gives back: a soft cool stage wash (so it reads over dark visuals too, as fog in a
// club does), the visuals behind it (vis: around the pixel; amb: the whole frame) or the studio light (lighting),
// and the tiles under it.
static float3 fogLight(float3 P, float3 vis, float3 amb, constant StageU& U, texture2d<float> floorLight) {
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float2 fu = (P.xz - float2(U.fogG.x, U.fogG.z)) / float2(U.fogG.y - U.fogG.x, U.fogG.w - U.fogG.z);
    const float3 fl = floorLight.sample(smp, fu, level(1.5f + max(P.y, 0.0f) * 6.0f)).rgb * exp(-max(P.y, 0.0f) * 3.0f);
    const float3 wash = float3(0.26f, 0.28f, 0.36f) * (0.75f + 0.5f * saturate(P.y / 0.4f));
    const float3 studio = float3(0.42f, 0.43f, 0.5f) * (0.6f + 0.5f * saturate(P.y));
    return wash + mix(studio, 0.05f + 0.45f * vis + 0.25f * amb, U.viewport.w) + 1.5f * fl +
           (U.lightsN.x > 0.5f ? sparkLight(P, float3(0.0f), U) * 1.4f : float3(0.0f));
}


// Laid over the stage (premultiplied color, alpha = how much it hides; the Syphon alpha's opaque target too).
struct FogOver { float4 color [[color(0)]]; float opaque [[color(1)]]; };

// Each pixel's ray from the eye to the first thing it meets (the stage's distance target, the floor, the wall),
// through the low fog's layer and every CO2 jet.
fragment FogOver fog_fs(QuadOut in [[stage_in]], constant StageU& U [[buffer(0)]], const device float* grid [[buffer(1)]],
                       texture2d<float> dist [[texture(0)]], texture2d<float> light [[texture(1)]],
                       texture2d<float> floorLight [[texture(2)]], texture3d<float> noise [[texture(3)]]) {
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float d = dist.read(uint2(in.position.xy)).r;
    const float4 fp = U.invViewProj * float4(in.uv.x * 2.0f - 1.0f, 1.0f - in.uv.y * 2.0f, 1.0f, 1.0f);
    const float3 E = U.eye.xyz;
    const float3 dir = normalize(fp.xyz / fp.w - E);
    float tEnd = min(d, kFarDist);
    if (dir.y < -1e-5f) tEnd = min(tEnd, -E.y / dir.y);
    if (dir.z < -1e-5f) tEnd = min(tEnd, (U.floor2.y - E.z) / dir.z);
    // Lit from behind by the visuals: the wall just above the floor's back edge, in this column of the frame.
    const float2 vuv = U.view.x > 0.5f ? saturate(frameUV(E + dir * min(tEnd, 8.0f), U)) : in.uv;
    const float3 vis = light.sample(smp, float2(vuv.x, min(vuv.y, 0.6f)), level(5.0f)).rgb;
    const float3 amb = light.sample(smp, float2(0.5f), level(9.0f)).rgb;
    const float jitter = fract(52.9829189f * fract(dot(in.position.xy, float2(0.06711056f, 0.00583715f))));
    float T = 1.0f;
    float3 C = float3(0.0f);
    const float top = U.fogB.x * 1.6f;
    // The mirror ball's spots catch in the fog too.
    const bool spots = U.ballP.w > 0.0f && (U.ballL[0].w > 0.0f || U.ballL[1].w > 0.0f);
    bool surfHit = false;  // where the ray first meets thick fog: the spots land there (once a pixel: crisp, no grain)
    float3 surf = float3(0.0f);
    float surfT = 1.0f;
    if (dir.y < -1e-5f && U.fogA.y > 0.0f) {
        const float t0 = max(0.0f, (top - E.y) / dir.y);
        if (tEnd > t0) {
            const int N = 20;
            const float dt = (tEnd - t0) / float(N);
            for (int i = 0; i < N; ++i) {
                const float3 P = E + dir * (t0 + (float(i) + jitter) * dt);
                const float dens = fogDensity(P, U, noise, grid);
                if (dens <= 1e-4f) continue;
                const float a = 1.0f - exp(-dens * 3.0f * dt);
                // Billows: thicker fog a little brighter (lit on top), thin wisps darker.
                C += T * a * fogLight(P, vis, amb, U, floorLight) * (0.65f + 0.35f * min(dens, 1.2f));
                if (spots && !surfHit && dens > 0.35f) {
                    // The fog's surface: found between the last step and this one (a few halvings, so it is smooth).
                    float lo = max(t0, t0 + (float(i) + jitter - 1.0f) * dt), hi = t0 + (float(i) + jitter) * dt;
                    for (int b = 0; b < 5; ++b) {
                        const float mid = 0.5f * (lo + hi);
                        if (fogDensity(E + dir * mid, U, noise, grid) > 0.35f) hi = mid;
                        else lo = mid;
                    }
                    surfHit = true;
                    surf = E + dir * hi;
                    surfT = T;
                }
                T *= 1.0f - a;
            }
        }
    }
    if (spots && surfHit) {
        float3 tb;
        C += surfT * (1.0f - T) * ballSpots(surf, U, ballColor(0, light, U), ballColor(1, light, U), tb) * 0.8f;
    }
    const float a = saturate(1.0f - T);
    return FogOver{float4(max(C, float3(0.0f)), a), a};
}

// The smoke's own light (Peter 2026-12-01: "when this new CO2 descends on top of the disco floor ... it gets quite
// bright"; measured: the floor went from 52 to 164 of 255, 13 % blown out): the tiles' light from below at this
// strength, and all the light it scatters (room, tiles, sparks) leveling off softly towards kSmokeCeiling.
constant float kSmokeUnder = 0.8f;
constant float kLaserGlowKnee = 0.7f;     // a laser's glow in a puff (its strongest channel) passes unchanged to here
constant float kLaserGlowCeiling = 1.5f;  // ... and levels off towards this
constant float kSheetSmoke = 0.7f;        // how brightly a laser sheet lights its slice of the CO2 smoke
constant float kSheetFollow = 0.15f;      // how much of a puff's texture offset its slice follows (overlapping puffs'
                                          // offsets differ: the thin wisps would not line up, grain)
constant float kSmokeKnee = 0.4f;      // scattered light (luminance) passes unchanged up to here ...
constant float kSmokeCeiling = 0.75f;  // ... and levels off towards this
static float3 smokeShoulder(float3 c) {
    const float l = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    if (l <= kSmokeKnee) return c;
    const float over = l - kSmokeKnee, room = kSmokeCeiling - kSmokeKnee;
    return c * ((kSmokeKnee + over / (1.0f + over / room)) / l);
}

// ---- CO2 smoke puffs (engine/StageFx Puff): soft billowing blobs facing the camera, back to front,
// drawn at half size into their own target (premultiplied) and laid over the stage after the fog.
struct PuffIn { float4 a; float4 b; float4 c; float4 d; };  // a: center, radius; b: opacity, -, -, age; c: velocity,
                                                           // cold; d: texture offset, the smoke's clock
// The lasers lighting the smoke (engine/StageFx Lasers::streaks, kind Laser; at most kSmokeLasers): each beam's start
// (xyz) and how wide its glow is, its end (xyz) and whether it fades out towards it (ends in the air), its color times
// its brightness, and where it lies in the smoke's target (pixels: start xy, end xy; set per view).
constant int kSmokeLasers = 48;
struct SmokeLasers { float4 n; float4 seg[kSmokeLasers * 4]; };

// The laser sheets (engine/StageFx Sheet; at most kSheets): per sheet five float4s: its aperture (xyz) and thickness;
// its normal (xyz) and the cosine of its fan's half-angle; its middle direction (xyz) and reach; its color times its
// brightness; its blades (how many, how much of each is lit, where they are).
constant int kSheets = 6;
struct SheetsU { float4 n; float4 s[kSheets * 5]; };

// How much of sheet k's light reaches the point Q in its plane: none outside its fan (soft at the edges) or past its
// reach (fading over the last stretch), between its blades; brighter near the aperture (the fan's light spreads).
constant int kShadowBins = 256;  // (engine::stagefx::kSheetShadowBins)
static float sheetAt(constant SheetsU& S, const device float* shadow, int k, float3 Q) {
    const float3 v = Q - S.s[5 * k].xyz;
    const float d = length(v);
    if (d < 1e-3f) return 0.0f;
    const float3 mid = S.s[5 * k + 2].xyz;
    const float along = dot(v, mid);
    const float c = along / d, ch = S.s[5 * k + 1].w;
    if (c <= ch) return 0.0f;
    float w = smoothstep(ch, ch + (1.0f - ch) * 0.06f, c);
    const float reach = S.s[5 * k + 2].w;
    w *= 1.0f - smoothstep(0.55f * reach, reach, along);
    const float4 b = S.s[5 * k + 4];
    const bool blades = b.x > 0.5f && b.y < 0.999f;
    if (blades || S.n.y > 0.5f) {
        // Where across the fan (0 its left edge .. 1 its right).
        const float3 side = cross(mid, S.s[5 * k + 1].xyz);
        const float u = atan2(dot(v, side), along) / (2.0f * acos(ch)) + 0.5f;
        if (blades) {
            const float f = fract(u * b.x + b.z);
            const float e = 0.03f;
            w *= smoothstep(0.0f, e, f) * (1.0f - smoothstep(b.y - e, b.y, f));
        }
        if (S.n.y > 0.5f) {
            // In the shadow of what its light met first in that direction (soft: between two directions, and over
            // 12 cm past it).
            const float q = clamp(u * float(kShadowBins) - 0.5f, 0.0f, float(kShadowBins - 1));
            const int i0 = int(q), i1 = min(i0 + 1, kShadowBins - 1);
            const device float* sh = shadow + k * kShadowBins;
            const float l0 = 1.0f - smoothstep(sh[i0], sh[i0] + 0.12f, d), l1 = 1.0f - smoothstep(sh[i1], sh[i1] + 0.12f, d);
            w *= mix(l0, l1, q - float(i0));
        }
    }
    return w * 2.2f / (1.2f + d);
}

// The CO2 smoke's swirls where a sheet cuts it (a thin slice shows the smoke's inside: curling wisps, bright where it
// is dense, dark gaps between): the shared field at X (the point less the puff's texture offset: it moves with the
// smoke), turned into curls by a slow drifting warp, its middle crossings sharpened into filaments.
static float sheetSwirl(float3 X, float clock, texture3d<float> noise) {
    constexpr sampler s3(filter::linear, address::repeat);
    // (The volume's values sit about .125 either side of .5; one tile of it holds lumps about .2 across at scale .55.)
    const float3 warp = float3(noise.sample(s3, X * 0.23f + float3(0.0f, 0.011f * clock, 0.31f)).r,
                               noise.sample(s3, X * 0.23f + float3(0.47f, 0.0f, 0.009f * clock)).r,
                               noise.sample(s3, X * 0.23f + float3(0.19f, 0.73f - 0.01f * clock, 0.0f)).r) - 0.5f;
    const float3 Y = X + warp * 2.4f;
    const float n1 = noise.sample(s3, Y * 0.62f + float3(0.0f, 0.0f, 0.006f * clock)).r;
    const float n2 = noise.sample(s3, Y * 0.35f + 0.5f).r;
    const float ridge = pow(saturate(1.0f - abs(n1 - 0.5f) * 16.0f), 2.0f);  // wisps where the field crosses its middle
    const float body = saturate((n2 - 0.52f) * 5.0f);                        // denser pockets
    return 0.3f + 0.9f * ridge * (0.5f + body) + 0.6f * body;
}

// The light a puff gives back where the sheets cut it, along the view ray (from the eye E along dir) through its
// chord t0 .. t1: for each sheet whose slab (its thickness) the ray crosses inside the puff, the slice there, as the
// puff (a soft ball round C, radius r) holds smoke there: brighter seen at a glance along the sheet (a longer path in
// it), hidden behind what the stage has nearer (scene).
static float3 sheetSlices(constant SheetsU& S, const device float* shadow, uint bits, float3 E, float3 dir, float t0, float t1, float3 C, float r,
                          float3 tex, float clock, float scene, texture3d<float> noise) {
    float3 glow = float3(0.0f);
    while (bits != 0u) {
        const int k = ctz(bits);
        bits &= bits - 1u;
        const float3 o = S.s[5 * k].xyz, n = S.s[5 * k + 1].xyz;
        const float th = S.s[5 * k].w;
        const float den = dot(dir, n), s0 = dot(E - o, n);
        float a, b;
        if (abs(den) < 1e-5f) {
            if (abs(s0) > 0.5f * th) continue;
            a = t0;
            b = t1;
        } else {
            const float ta = (-0.5f * th - s0) / den, tb = (0.5f * th - s0) / den;
            a = max(min(ta, tb), t0);
            b = min(max(ta, tb), t1);
        }
        if (b <= a) continue;
        const float tm = 0.5f * (a + b);
        const float3 Q = E + dir * tm;
        const float w = sheetAt(S, shadow, k, Q);
        if (w <= 0.0f) continue;
        const float q = length(Q - C) / r;
        const float ball = saturate(1.0f - q * q);
        if (ball <= 0.0f) continue;
        const float path = min((b - a) / th, 8.0f);
        const float hid = saturate((scene - tm) / 0.05f);
        glow += S.s[5 * k + 3].rgb * (w * ball * path * hid) * sheetSwirl(Q - tex * kSheetFollow, clock, noise);
    }
    return glow;
}

// The lighting rig's beams in a puff (Peter 2026-12-11): along the view ray's chord t0 .. t1 through it, where the
// chord is inside a beam's cone (before the stage has something nearer), the light the puff's smoke scatters there: as
// much as it holds smoke at each point (a soft ball round its center C, radius r), in swirls (the slices' texture),
// brighter nearer the lens, dark in the dancers' shadows.
constant float kRigPuff = 9.0f;
static float3 rigPuffGlow(constant RigU& R, const device float* rsh, uint bits, float3 E, float3 dir, float t0, float t1,
                          float3 C, float r, float3 tex, float clock, float scene, texture3d<float> noise) {
    float3 glow = float3(0.0f);
    while (bits != 0u) {
        const int k = ctz(bits);
        bits &= bits - 1u;
        float a, b;
        if (!rigConeSpan(R, k, E, dir, a, b)) continue;
        a = max(a, t0);
        b = min(min(b, t1), scene);
        if (b <= a) continue;
        float acc = 0.0f;
        const float dt = (b - a) / 4.0f;
        for (int i = 0; i < 4; ++i) {
            const float3 P = E + dir * (a + (float(i) + 0.5f) * dt);
            float s;
            float3 toL;
            const float w = rigBeamAt(R, rsh, k, P, s, toL);
            if (w <= 0.0f) continue;
            const float q = length(P - C) / r;
            const float ball = saturate(1.0f - q * q);
            acc += w * ball * sheetSwirl(P - tex * kSheetFollow, clock, noise) * dt / (0.12f + 0.35f * s * s);
        }
        glow += R.b[4 * k + 2].rgb * acc;
    }
    return glow;
}

struct PuffOut {
    float4 position [[position]];
    uint rigs [[flat]];     // the rig's beams passing through it (bits)
    uint2 lasers [[flat]];  // the beams passing near this puff (bits)
    uint sheets [[flat]];   // the laser sheets cutting it (bits)
    float3 center [[flat]]; // its center (the sheets' slices through it)
    float2 ab;       // across the puff in radii: along its motion on screen (stretched: -(1 + l) .. 1 + l), across it
    float2 up;       // the screen's up in those terms (its light from above, the floor's from below)
    float3 world;    // this corner's point on the puff's plane (the ball's spots)
    float3 lit;      // the room's light on it (the wash, the visuals, the studio, the sparks)
    float3 under;    // the floor's tiles under it
    float3 back;     // the visuals right behind it (light through its thin edges)
    float3 tex;      // its texture offset in the shared field
    float4 p0;       // stretch l (radii), opacity, the smoke's clock, -
    float4 p1;       // age, cold, distance from the eye, radius
};

vertex PuffOut puff_vs(uint vid [[vertex_id]], uint iid [[instance_id]], constant StageU& U [[buffer(2)]],
                       const device PuffIn* puffs [[buffer(3)]], constant SmokeLasers& L [[buffer(4)]],
                       constant SheetsU& S [[buffer(5)]], constant RigU& G [[buffer(6)]],
                       texture2d<float> light [[texture(0)]], texture2d<float> floorLight [[texture(1)]]) {
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const PuffIn P = puffs[iid];
    PuffOut o;
    o.position = float4(0.0f, 0.0f, 2.0f, 1.0f);
    o.ab = o.up = float2(0.0f);
    o.world = o.lit = o.under = o.back = o.tex = float3(0.0f);
    o.lasers = uint2(0u);
    o.sheets = 0u;
    o.rigs = 0u;
    o.center = float3(0.0f);
    o.p0 = o.p1 = float4(0.0f);
    const float3 C = P.a.xyz;
    const float r = P.a.w;
    o.center = C;
    const float4 c = U.viewProj * float4(C, 1.0f);
    // (none where it would all fade out: round the eye; the drone in a cloud)
    if (c.w < 0.05f || length(C - U.eye.xyz) < r * 0.6f + 0.1f) return o;
    const float2 hv = U.viewport.xy * 0.5f;
    const float R = max(r * U.eye.w * hv.y / c.w, 1.0f);  // pixels
    // Stretched along its motion over a 30th of a second (a fast puff out of the jet is a streak reaching the next
    // one, not a bead).
    const float4 c2 = U.viewProj * float4(C + P.c.xyz * (1.0f / 30.0f), 1.0f);
    float2 d = c2.w > 0.05f ? (c2.xy / c2.w - c.xy / c.w) * hv : float2(0.0f);
    const float len = length(d);
    const float2 e = len > 1e-3f ? d / len : float2(1.0f, 0.0f), f = float2(-e.y, e.x);
    const float l = 0.5f * len / R;
    const float2 k = float2((vid & 2u) != 0u ? 1.0f : -1.0f, (vid & 1u) != 0u ? 1.0f : -1.0f);
    const float2 ab = float2(k.x * (1.0f + l), k.y);
    const float2 off = e * ab.x * R + f * ab.y * R;  // pixels, y up
    o.position = c + float4(off / hv * c.w, 0.0f, 0.0f);
    o.ab = ab;
    o.up = float2(e.y, f.y);
    const float3 fwd = normalize(C - U.eye.xyz);
    const float3 right = normalize(cross(fwd, float3(0.0f, 1.0f, 0.0f)));
    const float3 upW = cross(right, fwd);
    o.world = C + (right * off.x + upW * off.y) / R * r;
    // Its light, once a corner (it changes little across a puff): as the low fog's.
    const float2 suv = float2(c.x / c.w * 0.5f + 0.5f, 0.5f - c.y / c.w * 0.5f);
    const float2 vuv = U.view.x > 0.5f ? saturate(frameUV(C, U)) : saturate(suv);
    const float3 vis = light.sample(smp, float2(vuv.x, min(vuv.y, 0.6f)), level(5.0f)).rgb;
    const float3 amb = light.sample(smp, float2(0.5f), level(9.0f)).rgb;
    o.back = U.view.x > 0.5f ? vis : light.sample(smp, vuv, level(4.0f)).rgb;
    const float y = max(C.y - r * 0.5f, 0.0f);
    const float2 fu = (C.xz - float2(U.fogG.x, U.fogG.z)) / float2(U.fogG.y - U.fogG.x, U.fogG.w - U.fogG.z);
    // (Weaker than the low fog's 1.5 and gone sooner with height: over a lit floor the settled smoke went white,
    // Peter 2026-12-01; kSmokeUnder, and capped with the rest of its light in puff_fs.)
    o.under = kSmokeUnder * floorLight.sample(smp, fu, level(1.5f + y * 6.0f)).rgb * exp(-y * 3.0f);
    const float3 wash = float3(0.26f, 0.28f, 0.36f) * (0.4f + 0.3f * saturate(C.y / 0.4f));
    const float3 studio = float3(0.42f, 0.43f, 0.5f) * (0.6f + 0.5f * saturate(C.y));
    o.lit = wash + mix(studio, 0.03f + 0.5f * vis + 0.25f * amb, U.viewport.w) +
            (U.lightsN.x > 0.5f ? sparkLight(C, float3(0.0f), U) * 1.4f : float3(0.0f));
    o.tex = P.d.xyz;
    o.p0 = float4(l, P.b.x, P.d.w, 0.0f);
    o.p1 = float4(P.b.w, P.c.w, length(C - U.eye.xyz), r);
    // The beams that pass through it (or its halo).
    const int ln = min(int(L.n.x + 0.5f), kSmokeLasers);
    for (int k = 0; k < ln; ++k) {
        const float3 a = L.seg[4 * k].xyz, ab = L.seg[4 * k + 1].xyz - a;
        const float s = saturate(dot(C - a, ab) / max(dot(ab, ab), 1e-6f));
        if (length(C - (a + ab * s)) < 0.9f * r + 4.0f * L.seg[4 * k].w) o.lasers[k >> 5] |= 1u << (k & 31);
    }
    // The rig's beams whose cones pass through it.
    const int rn = min(int(G.n.x + 0.5f), kRigBeams);
    for (int k = 0; k < rn; ++k) {
        const float3 v = C - G.b[4 * k].xyz, d = G.b[4 * k + 1].xyz;
        const float sAlong = dot(v, d);
        if (sAlong < -r || sAlong > G.b[4 * k + 2].w + r) continue;
        if (length(v - d * sAlong) - max(sAlong, 0.0f) * G.b[4 * k + 1].w > r) continue;
        o.rigs |= 1u << k;
    }
    // The sheets whose plane passes through it, inside their fans (roughly: its center's way within the fan, with
    // room for its size).
    const int sn = min(int(S.n.x + 0.5f), kSheets);
    for (int k = 0; k < sn; ++k) {
        const float3 v = C - S.s[5 * k].xyz;
        if (abs(dot(v, S.s[5 * k + 1].xyz)) > r + S.s[5 * k].w) continue;
        const float d = max(length(v), 1e-3f);
        if (dot(v, S.s[5 * k + 2].xyz) / d < S.s[5 * k + 1].w - r / d) continue;
        o.sheets |= 1u << k;
    }
    return o;
}

// The smoke's detail: one noise field shared by every puff, in the room (world units), looked up at X = the point -
// the puff's texture offset (it moves with the smoke): two coarse octaves (its lumps) ...
static float smokeCoarse(float3 X, texture3d<float> noise) {
    constexpr sampler s3(filter::linear, address::repeat);
    return 0.5f * noise.sample(s3, X * 0.55f).r;
}
static float smokeLumps(float3 X, texture3d<float> noise) {
    constexpr sampler s3(filter::linear, address::repeat);
    return smokeCoarse(X, noise) + 0.32f * noise.sample(s3, X * 1.2f + 0.37f).r;
}
// ... and a fine one, following the smoke a little faster and drifting with the clock (the detail evolves).
static float smokeFine(float3 P, float3 tex, float clock, texture3d<float> noise) {
    constexpr sampler s3(filter::linear, address::repeat);
    return 0.18f * noise.sample(s3, (P - tex * 1.25f) * 2.6f + float3(0.013f, -0.021f, 0.017f) * clock).r;
}

// The smoke's color (premultiplied) and how far from the eye it is, weighted by how much it hides (smokeDepth_: the
// lasers, sparks and dots drawn after it are hidden only by smoke in front of them).
struct PuffOver { float4 color [[color(0)]]; float4 depth [[color(1)]]; };

// The light a laser beam scatters in the smoke along the view ray through a puff (from the eye E along dir, the
// puff's chord t0 .. t1): the beam's closest approach to that stretch of the ray: a bright core a few centimeters wide
// and a soft halo.
static float3 laserGlow(constant SmokeLasers& L, int k, float3 E, float3 dir, float t0, float t1) {
    const float3 a = L.seg[4 * k].xyz, ab = L.seg[4 * k + 1].xyz - a;
    // Closest points of the ray E + t dir and the line a + s ab, then held to the chord and the beam.
    const float aa = dot(ab, ab), bd = dot(ab, dir);
    const float3 w0 = E - a;
    const float den = max(aa - bd * bd, 1e-6f);
    float s = saturate((dot(ab, w0) - bd * dot(dir, w0)) / den);
    const float t = clamp(dot(a + ab * s - E, dir), t0, t1);
    s = saturate(dot(E + dir * t - a, ab) / max(aa, 1e-6f));
    const float3 d = E + dir * t - (a + ab * s);
    const float d2 = dot(d, d), w = L.seg[4 * k].w;
    if (d2 > 16.0f * w * w) return float3(0.0f);
    const float end = L.seg[4 * k + 1].w > 0.5f ? 1.0f - smoothstep(0.45f, 1.0f, s) : 1.0f;
    return L.seg[4 * k + 2].rgb * end * (exp(-d2 / (w * w)) * 1.6f + exp(-d2 / (9.0f * w * w)) * 0.2f);
}

// How far the pixel q is from beam k on screen (the smoke's target's pixels).
static float laserPixels(constant SmokeLasers& L, int k, float2 q) {
    const float4 e = L.seg[4 * k + 3];
    const float2 ab = e.zw - e.xy;
    const float s = saturate(dot(q - e.xy, ab) / max(dot(ab, ab), 1e-6f));
    return length(q - (e.xy + ab * s));
}

fragment PuffOver puff_fs(PuffOut in [[stage_in]], constant StageU& U [[buffer(1)]], constant SmokeLasers& L [[buffer(2)]],
                          constant SheetsU& S [[buffer(3)]], const device float* shadow [[buffer(4)]],
                          constant RigU& R [[buffer(5)]], const device float* rsh [[buffer(6)]],
                          texture2d<float> dist [[texture(0)]], texture3d<float> noise [[texture(1)]],
                          texture2d<float> light [[texture(2)]], texture2d<float> stage [[texture(3)]]) {
    const float l = in.p0.x, opac = in.p0.y, clock = in.p0.z;
    const float age = in.p1.x, cold = in.p1.y, dc = in.p1.z, r = in.p1.w;
    const float rad = length(float2(max(abs(in.ab.x) - l, 0.0f), in.ab.y));
    if (rad >= 0.915f) discard_fragment();  // (none there whatever the billows: dens below)
    // Billows from the shared field at this point of the puff (its front, as a ball seen from the eye): puffs that
    // overlap show one texture, moving with the smoke; sharpened into lumps, lit from above (the field's slope up).
    const float edge = 1.0f - rad * rad;
    const float3 P = in.world - normalize(in.world - U.eye.xyz) * (r * sqrt(max(edge, 0.0f)) * 0.35f);
    const float3 X = P - in.tex;
    const float lumpsHere = smokeLumps(X, noise);
    const float slope = smokeCoarse(X, noise) - smokeCoarse(X + float3(0.0f, 0.07f, 0.0f), noise);
    const float billow = saturate((lumpsHere + smokeFine(P, in.tex, clock, noise) - 0.5f) * 4.2f + 0.5f);
    // Round lumps with eaten-away edges: the noise pushes the edge in and out.
    const float dens = saturate((0.3f + billow) * edge * 1.7f - 0.36f);
    if (dens <= 0.0f && in.sheets == 0u && in.rigs == 0u) discard_fragment();
    // Soft where it meets the dancers and the floor (the stage's distance), and near the eye (the drone in it).
    const uint2 full = uint2(in.position.xy * U.smoke.xy);
    const float scene = dist.read(full).r;
    const float df = dc - r * sqrt(max(edge, 0.0f)) * 0.8f;
    const float nearEye = saturate((dc - r * 0.6f - 0.1f) / 0.5f);
    const float soft = saturate((scene - df) / (r * 0.7f + 0.03f)) * nearEye;
    const float a = (1.0f - exp(-dens * opac * 2.6f)) * soft;
    // The laser sheets cutting it light their slice of its smoke (Peter 2026-12-01: "swirling smoke when it
    // intersects the CO2 clouds"): light of its own, added whatever its outline here (a slice through its middle
    // shows where its front is thin), as much as the puff holds smoke, in the sheets' colors, never past them.
    float3 slice = float3(0.0f);
    if (in.sheets != 0u) {
        const float3 dir = normalize(in.world - U.eye.xyz);
        const float chord = r * sqrt(max(edge, 0.0f));
        const float tc = dot(in.world - U.eye.xyz, dir);
        slice = sheetSlices(S, shadow, in.sheets, U.eye.xyz, dir, tc - chord, tc + chord, in.center, r, in.tex, clock, scene,
                            noise);
        slice *= kSheetSmoke * (1.0f - exp(-opac * 2.2f)) * nearEye;
        const float sm = max(slice.r, max(slice.g, slice.b));
        if (sm > kLaserGlowKnee) {
            const float over = sm - kLaserGlowKnee, room = kLaserGlowCeiling - kLaserGlowKnee;
            slice *= (kLaserGlowKnee + over / (1.0f + over / room)) / sm;
        }
    }
    // The lighting rig's beams through it: bright swirling slices of the smoke, as the sheets' (its own light).
    if (in.rigs != 0u) {
        const float3 dir = normalize(in.world - U.eye.xyz);
        const float chord = r * sqrt(max(edge, 0.0f));
        const float tc = dot(in.world - U.eye.xyz, dir);
        float3 g = rigPuffGlow(R, rsh, in.rigs, U.eye.xyz, dir, tc - chord, tc + chord, in.center, r, in.tex, clock, scene,
                               noise) * (kRigPuff * (1.0f - exp(-opac * 2.2f)) * nearEye);
        slice += g;
        const float sm = max(slice.r, max(slice.g, slice.b));
        if (sm > kLaserGlowKnee) {
            const float over = sm - kLaserGlowKnee, room = kLaserGlowCeiling - kLaserGlowKnee;
            slice *= (kLaserGlowKnee + over / (1.0f + over / room)) / sm;
        }
    }
    if (a <= 1e-4f && max(slice.r, max(slice.g, slice.b)) <= 1e-4f) discard_fragment();
    // Lit like stage smoke: the room from above and around, the tiles from below, the visuals through its thin edges;
    // its thick cores a little shadowed, never darker than what lights it.
    const float sup = dot(in.ab / float2(1.0f + l, 1.0f), in.up);  // -1 bottom .. 1 top
    const float lump = saturate(0.5f + slope * 12.0f);              // a lump's lit top .. its shaded underside
    const float thick = saturate(dens * opac * 1.6f);
    // What is right behind it (the stage, or the visuals where the stage is empty; from the drone: the visuals
    // behind the puff), blurred by the smoke, shines through its thin parts: thin smoke never dims what is behind it.
    // (One trilinear tap of the stage at half size, mipmapped: until 2026-12-01 two taps a few pixels either side,
    // which showed a balloon behind thin smoke twice, Peter: "duplicate balloons behind smoke plumes".)
    float3 behind = in.back;
    if (U.view.x < 0.5f) {
        constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
        const float2 uv = in.position.xy / U.viewport.xy;
        const float4 st = stage.sample(smp, uv, level(0.6f + 1.6f * thick));
        behind = st.rgb + (1.0f - st.a) * light.sample(smp, uv, level(1.5f + 1.5f * thick)).rgb;
    }
    // A puff hides all it covers (a) and passes what is behind it on, blurred, through its thin parts: stacked
    // puffs settle at their own light instead of adding up past it (it hid only .55-1 of what it added over before:
    // dozens of puffs over a lit tile summed to nearly twice their light, Peter 2026-12-01). What it scatters
    // itself (the room, the tiles) levels off softly (smokeShoulder), so bright tiles color it without blowing out.
    const float3 scatter = smokeShoulder(in.lit * (0.42f + 0.5f * lump + 0.15f * sup) * (1.0f - 0.3f * thick) +
                                         in.under * (0.2f + 0.7f * saturate(-sup) + 0.25f * (1.0f - lump)));
    float3 col = scatter * (0.5f + 0.5f * thick) + behind * (1.0f - thick) * 0.95f;
    // Fresh out of the jet: cold and white, as the classic plume (for a few seconds).
    const float fresh = cold * exp(-age * 0.45f);
    col = mix(col, (float3(0.8f) + in.lit * 0.3f) * (0.72f + 0.38f * lump), fresh);
    // The mirror ball's spots catch in it.
    if (U.ballP.w > 0.0f && (U.ballL[0].w > 0.0f || U.ballL[1].w > 0.0f)) {
        float3 tb;
        col += ballSpots(in.world, U, ballColor(0, light, U), ballColor(1, light, U), tb) * (0.45f * thick * thick);
    }
    // Thin smoke glows more than it hides (light scattered towards the eye); thick smoke hides what is behind it.
    // The lasers going through it light it in their colors (the more, the thicker it is: it is drawn times a).
    if ((in.lasers.x | in.lasers.y) != 0u && a > 0.02f) {
        const float3 dir = normalize(in.world - U.eye.xyz);
        const float chord = r * sqrt(max(edge, 0.0f));
        const float tc = dot(in.world - U.eye.xyz, dir);
        // (only beams within reach on screen: their glow's reach at the puff's distance, in pixels)
        const float reach = 4.0f * L.seg[0].w * U.eye.w * U.viewport.y * 0.5f / max(dc - r, 0.1f);
        float3 glow = float3(0.0f);
        for (int h = 0; h < 2; ++h) {
            uint bits = in.lasers[h];
            while (bits != 0u) {
                const int k = ctz(bits);
                bits &= bits - 1u;
                if (laserPixels(L, h * 32 + k, in.position.xy) < reach)
                    glow += laserGlow(L, h * 32 + k, U.eye.xyz, dir, tc - chord, tc + chord);
            }
        }
        // In its own color however bright (Peter 2026-12-01: green beams went white): past kLaserGlowKnee the glow
        // levels off by its strongest channel towards kLaserGlowCeiling, so a green beam saturates green instead of
        // all three channels climbing.
        glow *= 0.6f + 1.4f * thick;
        const float gm = max(glow.r, max(glow.g, glow.b));
        if (gm > kLaserGlowKnee) {
            const float over = gm - kLaserGlowKnee, room = kLaserGlowCeiling - kLaserGlowKnee;
            glow *= (kLaserGlowKnee + over / (1.0f + over / room)) / gm;
        }
        // ... and where the beam is strong it outshines the room's light on the smoke: white smoke plus green light
        // read as white, so the smoke's own color steps back there and the beam's color carries it.
        const float strong = saturate(max(glow.r, max(glow.g, glow.b)) * 1.2f);
        col = col * (1.0f - 0.6f * strong) + glow;
    }
    // Where a sheet lights it strongly its own (room-lit) color steps back, as for the beams.
    col *= 1.0f - 0.6f * saturate(max(slice.r, max(slice.g, slice.b)) * 1.2f * saturate(a * 4.0f));
    // Never past white in any channel, the hue kept (stacked puffs settle at this color).
    col /= max(1.0f, max(col.r, max(col.g, col.b)));
    const float aOut = a;
    return PuffOver{float4(col * a + slice, aOut), float4(df * aOut, 0.0f, 0.0f, aOut)};
}

// The smoke laid over the stage (premultiplied; the Syphon alpha's opaque target too).
fragment FogOver smoke_fs(QuadOut in [[stage_in]], constant StageU& U [[buffer(0)]], texture2d<float> smoke [[texture(0)]]) {
    constexpr sampler sl(filter::linear, address::clamp_to_edge);
    const float4 c = smoke.sample(sl, in.uv * U.smoke.zw);
    return FogOver{c, c.a};
}


// ---- lasers, cold sparks and glow dots (engine/StageFx Streak): one quad each, added in the stage pass, depth tested
struct StreakIn { float4 a; float4 b; float4 color; float4 misc; };  // a.w, b.w: widths; color.w: brightness; misc.x: kind, misc.y: fade the end
struct StreakOut {
    float4 position [[position]];
    float3 world;
    float2 q;       // across (-1..1), along (0 at a .. 1 at b); a dot: its disc (-1..1)
    float bright;
    float3 color;
    float kind;
    float fadeEnd;
};

vertex StreakOut streak_vs(uint vid [[vertex_id]], uint iid [[instance_id]], constant StageU& U [[buffer(2)]],
                           const device StreakIn* streaks [[buffer(3)]]) {
    const StreakIn s = streaks[iid];
    StreakOut o;
    o.position = float4(0.0f, 0.0f, 2.0f, 1.0f);
    o.world = s.a.xyz;
    o.q = float2(0.0f);
    o.bright = 0.0f;
    o.color = s.color.rgb;
    o.kind = s.misc.x;
    o.fadeEnd = s.misc.y;
    const float2 hv = U.viewport.xy * 0.5f;
    const float2 corner = float2((vid & 2u) != 0u ? 1.0f : -1.0f, (vid & 1u) != 0u ? 1.0f : 0.0f);
    if (s.misc.x > 1.5f) {
        // A dot: a glow facing the camera, at least a few pixels.
        const float4 c = U.viewProj * float4(s.a.xyz, 1.0f);
        // (Not one right at the lens: the drone's view would be filled by the glint on the drone itself.)
        if (c.w < 0.25f) return o;
        const float px = max(s.a.w * U.eye.w * hv.y / c.w, 3.0f);
        const float2 k = float2(corner.x, corner.y * 2.0f - 1.0f);
        o.position = c + float4(k * px / hv * c.w, 0.0f, 0.0f);
        o.q = k;
        o.bright = s.color.w;
        return o;
    }
    const float4 cA = U.viewProj * float4(s.a.xyz, 1.0f), cB = U.viewProj * float4(s.b.xyz, 1.0f);
    if (cA.w < 0.05f || cB.w < 0.05f) return o;
    float2 d2 = cB.xy / cB.w * hv - cA.xy / cA.w * hv;
    const float l2 = length(d2);
    d2 = l2 > 1e-4f ? d2 / l2 : float2(1.0f, 0.0f);
    const float2 perp = float2(-d2.y, d2.x);
    const bool end = corner.y > 0.5f;
    const float4 c = end ? cB : cA;
    const float px = 0.5f * (end ? s.b.w : s.a.w) * U.eye.w * hv.y / c.w;
    const float hpx = max(px, 0.8f);
    // Along the line: half a pixel more at each end (a spark seen end on is still a dot).
    const float2 ext = d2 * (end ? 0.5f : -0.5f);
    o.position = c + float4((perp * corner.x * hpx + ext) / hv * c.w, 0.0f, 0.0f);
    o.world = end ? s.b.xyz : s.a.xyz;
    o.q = float2(corner.x, end ? 1.0f : 0.0f);
    o.bright = s.color.w * (px / hpx);
    return o;
}

static float3 streakColor(StreakOut in, constant StageU& U, const device float* grid, texture3d<float> noise) {
    float3 col;
    if (in.kind > 1.5f) {
        const float r2 = dot(in.q, in.q);
        col = in.color * in.bright * (exp(-r2 * 14.0f) * 1.4f + exp(-r2 * 3.5f) * 0.25f);
    } else if (in.kind > 0.5f) {
        col = in.color * in.bright * exp(-in.q.x * in.q.x * 2.5f);
    } else {
        // A laser: a hard core, seen in the haze (patchy, drifting) and blazing in the low fog.
        constexpr sampler s3(filter::linear, address::repeat);
        const float3 P = in.world;
        const float t = U.fogA.w;
        const float haze = 0.22f * (0.3f + 1.2f * noise.sample(s3, P * 0.3f + float3(0.015f * t, 0.01f * t, 0.0f)).r);
        const float fog = fogDensity(P, U, noise, grid) * 4.0f;
        const float end = in.fadeEnd > 0.5f ? 1.0f - smoothstep(0.45f, 1.0f, in.q.y) : 1.0f;
        const float prof = exp(-in.q.x * in.q.x * 3.0f);
        col = in.color * in.bright * prof * (0.12f + haze + fog) * end * 2.6f;
    }
    return col;
}

fragment StageOut streak_fs(StreakOut in [[stage_in]], constant StageU& U [[buffer(1)]],
                            const device float* grid [[buffer(2)]], texture3d<float> noise [[texture(1)]]) {
    return StageOut{float4(streakColor(in, U, grid, noise), 0.0f), 0.0f, 0.0f};
}

// With the low fog: drawn after it (so a beam blazes in the fog instead of being hidden by it), hidden where the
// stage's distance target has something nearer (a dancer in front).
struct StreakOver { float4 color [[color(0)]]; float opaque [[color(1)]]; };

fragment StreakOver streak_post_fs(StreakOut in [[stage_in]], constant StageU& U [[buffer(1)]],
                                   const device float* grid [[buffer(2)]], texture3d<float> noise [[texture(1)]],
                                   texture2d<float> dist [[texture(2)]], texture2d<float> smoke [[texture(3)]],
                                   texture2d<float> smokeDepth [[texture(4)]]) {
    const float d = dist.read(uint2(in.position.xy)).r;
    if (d < length(in.world - U.eye.xyz) - 0.04f) discard_fragment();
    float3 col = streakColor(in, U, grid, noise);
    if (U.smoke.z > 0.0f) {
        // Hidden by the CO2 smoke in front of it (a beam's glow in the smoke is the smoke's own light).
        constexpr sampler sl(filter::linear, address::clamp_to_edge);
        const float2 uv = in.position.xy / U.viewport.xy * U.smoke.zw;
        const float sa = smoke.sample(sl, uv).a;
        if (sa > 1e-3f) {
            const float sd = smokeDepth.sample(sl, uv).r / sa;
            col *= 1.0f - sa * saturate((length(in.world - U.eye.xyz) - sd) / 0.4f + 0.5f);
        }
    }
    return StreakOver{float4(col, 0.0f), 0.0f};
}

// ---- laser sheets (engine/StageFx Sheet): per pixel after the stage, the low fog and the CO2 smoke (added; hidden by
// smoke in front). Each sheet where the pixel's ray crosses its plane before it meets anything: faint and patchy in
// the haze (brighter seen at a glance along it, a longer path through it), blazing in the low fog; and where it cuts
// what the ray meets (the dancers, the floor, the wall): a bright line. Its glow in the smoke itself is the smoke's
// own light (puff_fs).
constant float kSheetHaze = 0.035f;  // in clear air
constant float kSheetLine = 0.9f;   // where it cuts a dancer, the floor or the wall
// How much of light t from the eye shows through the CO2 smoke here (its alpha sa, its mean distance sd).
static float sheetHidden(float sa, float sd, float t) {
    return sa > 1e-3f ? 1.0f - sa * saturate((t - sd) / 0.4f + 0.5f) : 1.0f;
}

// Where pixel px's ray from the eye first meets something (the stage's distance target, the floor, the wall): its
// distance (kFarDist: nothing) and the way it goes.
static float sheetRayEnd(int2 px, constant StageU& U, texture2d<float> dist, thread float3& dir) {
    const int2 q = clamp(px, int2(0), int2(int(dist.get_width()) - 1, int(dist.get_height()) - 1));
    const float2 uv = (float2(q) + 0.5f) / float2(dist.get_width(), dist.get_height());
    const float4 fp = U.invViewProj * float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 1.0f, 1.0f);
    dir = normalize(fp.xyz / fp.w - U.eye.xyz);
    float t = min(dist.read(uint2(q)).r, kFarDist);
    if (dir.y < -1e-5f) t = min(t, -U.eye.y / dir.y);
    if (dir.z < -1e-5f) t = min(t, (U.floor2.y - U.eye.z) / dir.z);
    return t;
}

fragment StreakOver sheet_fs(QuadOut in [[stage_in]], constant StageU& U [[buffer(0)]], constant SheetsU& S [[buffer(1)]],
                             const device float* grid [[buffer(2)]], const device float* shadow [[buffer(3)]], texture2d<float> dist [[texture(0)]],
                             texture3d<float> noise [[texture(1)]], texture2d<float> smoke [[texture(2)]],
                             texture2d<float> smokeDepth [[texture(3)]]) {
    constexpr sampler s3(filter::linear, address::repeat);
    const int2 px = int2(in.position.xy);
    const float3 E = U.eye.xyz;
    float3 dir;
    const float tEnd = sheetRayEnd(px, U, dist, dir);
    const bool surface = tEnd < kFarDist - 1.0f;
    const float3 P = E + dir * tEnd;
    // The surface's normal there (from the neighbors' points: on each axis the nearer one, so not across a dancer's
    // outline), facing the eye: only a surface facing a sheet's aperture is lit by it (Peter 2026-12-01: lines on the
    // dancers' fronts from projectors behind them).
    float3 nrm = float3(0.0f, 1.0f, 0.0f);
    if (surface) {
        float3 dx0, dx1, dy0, dy1;
        const float tx0 = sheetRayEnd(px - int2(1, 0), U, dist, dx0), tx1 = sheetRayEnd(px + int2(1, 0), U, dist, dx1);
        const float ty0 = sheetRayEnd(px - int2(0, 1), U, dist, dy0), ty1 = sheetRayEnd(px + int2(0, 1), U, dist, dy1);
        const float3 ex = abs(tx1 - tEnd) < abs(tx0 - tEnd) ? (E + dx1 * tx1) - P : P - (E + dx0 * tx0);
        const float3 ey = abs(ty1 - tEnd) < abs(ty0 - tEnd) ? (E + dy1 * ty1) - P : P - (E + dy0 * ty0);
        const float3 cr = cross(ex, ey);
        if (dot(cr, cr) > 1e-12f) {
            nrm = normalize(cr);
            if (dot(nrm, dir) > 0.0f) nrm = -nrm;
        }
    }
    // A pixel's size at the surface (world units): a line at least a pixel and a half wide (its light spread out).
    const float pix = tEnd * 2.0f / (U.eye.w * U.viewport.y);
    // Smoke in front hides it (as the beams: streak_post_fs).
    float sa = 0.0f, sd = 0.0f;
    if (U.smoke.z > 0.0f) {
        constexpr sampler sl(filter::linear, address::clamp_to_edge);
        const float2 uv = in.uv * U.smoke.zw;
        sa = smoke.sample(sl, uv).a;
        if (sa > 1e-3f) sd = smokeDepth.sample(sl, uv).r / sa;
    }
    const float time = U.fogA.w;
    float3 col = float3(0.0f);
    const int sn = min(int(S.n.x + 0.5f), kSheets);
    for (int k = 0; k < sn; ++k) {
        const float3 o = S.s[5 * k].xyz, n = S.s[5 * k + 1].xyz;
        const float th = S.s[5 * k].w;
        const float3 c = S.s[5 * k + 3].rgb;
        const float den = dot(dir, n), s0 = dot(E - o, n);
        // In the air: where the ray crosses the plane.
        if (abs(den) > 1e-5f) {
            const float t = -s0 / den;
            if (t > 0.05f && t < tEnd) {
                const float3 Q = E + dir * t;
                const float w = sheetAt(S, shadow, k, Q);
                if (w > 0.0f) {
                    const float haze = 0.35f + 1.3f * noise.sample(s3, Q * 0.3f + float3(0.015f * time, 0.01f * time, 0.0f)).r;
                    const float fog = fogDensity(Q, U, noise, grid) * 3.0f;
                    // A thin sheet seen at a glance: a longer path through it (to a pixel or so wide edge on).
                    const float path = min(1.0f / abs(den), 14.0f);
                    col += c * (w * (kSheetHaze * haze + fog * 0.12f) * path * sheetHidden(sa, sd, t));
                }
            }
        }
        // On what the ray meets: within its thickness of the plane.
        if (surface) {
            const float sp = dot(P - o, n);
            const float wd = max(th, pix * 1.5f);
            if (abs(sp) < 2.0f * wd) {
                const float w = sheetAt(S, shadow, k, P - n * sp);
                const float line = exp(-sp * sp / (0.25f * wd * wd)) * (th / wd);
                const float facing = saturate(dot(nrm, normalize(o - P)) * 4.0f);  // turned towards the aperture
                col += c * (w * line * facing * kSheetLine * sheetHidden(sa, sd, tEnd));
            }
        }
    }
    return StreakOver{float4(col, 0.0f), 0.0f};
}

// ---- the mirror ball's beams through the CO2 smoke (Peter 2026-12-01: "Let's build 1")
// The smoke's density in the room on a coarse grid (DancerPipeline::encode splats the puffs each frame): a header
// (its origin xyz, cells per unit, cells across x, y, z) and the cells from index 8, x fastest. Trilinear; 0 outside.
static float smokeVolume(float3 P, const device float* v) {
    const int3 n = int3(int(v[4]), int(v[5]), int(v[6]));
    const float3 q = (P - float3(v[0], v[1], v[2])) * v[3] - 0.5f;
    if (any(q < float3(-0.5f)) || any(q > float3(n) - 0.5f)) return 0.0f;
    const float3 b = floor(q), f = q - b;
    const int3 i0 = clamp(int3(b), int3(0), n - 1), i1 = clamp(int3(b) + 1, int3(0), n - 1);
    const int r00 = 8 + (i0.z * n.y + i0.y) * n.x, r10 = 8 + (i0.z * n.y + i1.y) * n.x;
    const int r01 = 8 + (i1.z * n.y + i0.y) * n.x, r11 = 8 + (i1.z * n.y + i1.y) * n.x;
    return mix(mix(mix(v[r00 + i0.x], v[r00 + i1.x], f.x), mix(v[r10 + i0.x], v[r10 + i1.x], f.x), f.y),
               mix(mix(v[r01 + i0.x], v[r01 + i1.x], f.x), mix(v[r11 + i0.x], v[r11 + i1.x], f.x), f.y), f.z);
}


// Each beam again after the smoke: as bright as the smoke is thick where it passes (the grid, its billows from the
// smoke's shared field), so it shows as a shaft through the clouds; hidden behind the dancers and by smoke in front.
fragment StreakOver beam_smoke_fs(BeamOut in [[stage_in]], constant StageU& U [[buffer(1)]],
                                  const device float* vol [[buffer(2)]], texture3d<float> noise [[texture(1)]],
                                  texture2d<float> dist [[texture(2)]], texture2d<float> smoke [[texture(3)]],
                                  texture2d<float> smokeDepth [[texture(4)]]) {
    // (Cheapest first: no smoke on this pixel at all, most of a beam's length, then the dancers, then the grid.)
    constexpr sampler sl(filter::linear, address::clamp_to_edge);
    const float2 uv = in.position.xy / U.viewport.xy * U.smoke.zw;
    const float sa = smoke.sample(sl, uv).a;
    if (sa < 0.01f) discard_fragment();
    const float te = length(in.world - U.eye.xyz);
    if (dist.read(uint2(in.position.xy)).r < te - 0.04f) discard_fragment();
    const float rho = smokeVolume(in.world, vol);
    if (rho <= 1e-3f) discard_fragment();
    const float lumps = saturate((smokeLumps(in.world, noise) - 0.2f) * 2.5f);
    const float near = smoothstep(0.0f, 0.7f, in.along) / (1.0f + 0.22f * in.along);
    float3 col = in.color * in.bright * exp(-in.u * in.u * 2.5f) * near * U.ballW.z * U.ballK.w * min(rho, 2.5f) *
                 (0.35f + 0.9f * lumps);
    col *= sheetHidden(sa, sa > 1e-3f ? smokeDepth.sample(sl, uv).r / sa : 0.0f, te);
    return StreakOver{float4(col, 0.0f), 0.0f};
}

// ---- the lighting rig's beams in the air (engine/StageRig; Peter 2026-12-11: "the smoke with the lights"): per pixel
// after the stage, the low fog and the CO2 smoke (added; hidden by smoke in front, as the sheets are). For each beam the
// stretch of the pixel's ray inside its cone (before the ray meets a dancer, the floor or the wall) is marched: the
// light it scatters there from the haze (patchy, drifting) and the low fog (blazing), dark past what its light met
// first (the shadow map: the dancers' and the balloons' shadows stream through the haze). In the CO2 smoke each puff
// lights its own part of the beam (puff_fs, rigPuffGlow), so the smoke in front hides it as it should.
constant float kRigHaze = 1.0f;    // in clear air
constant float kRigFog = 5.0f;     // ... per unit of the low fog's density
constant float kRigVolKnee = 0.8f;      // a pixel's beam light (its strongest channel) passes unchanged to here ...
constant float kRigVolCeiling = 1.6f;   // ... and levels off towards this (the beam's color kept)

fragment StreakOver rig_fs(QuadOut in [[stage_in]], constant StageU& U [[buffer(0)]], constant RigU& R [[buffer(1)]],
                           const device float* grid [[buffer(2)]], const device float* rsh [[buffer(3)]],
                           texture2d<float> dist [[texture(0)]],
                           texture3d<float> noise [[texture(1)]], texture2d<float> smoke [[texture(2)]],
                           texture2d<float> smokeDepth [[texture(3)]]) {
    constexpr sampler s3(filter::linear, address::repeat);
    const int2 px = int2(in.position.xy);
    const float3 E = U.eye.xyz;
    float3 dir;
    const float tEnd = sheetRayEnd(px, U, dist, dir);
    float sa = 0.0f, sd = 0.0f;
    const bool smoked = U.smoke.z > 0.0f;
    if (smoked) {
        constexpr sampler sl(filter::linear, address::clamp_to_edge);
        const float2 uv = in.uv * U.smoke.zw;
        sa = smoke.sample(sl, uv).a;
        if (sa > 1e-3f) sd = smokeDepth.sample(sl, uv).r / sa;
    }
    const float time = U.fogA.w;
    const float jitter = fract(52.9829189f * fract(dot(in.position.xy, float2(0.06711056f, 0.00583715f))));
    float3 col = float3(0.0f);
    const int count = min(int(R.n.x + 0.5f), kRigBeams);
    for (int k = 0; k < count; ++k) {
        float t0, t1;
        if (!rigConeSpan(R, k, E, dir, t0, t1)) continue;
        t0 = max(t0, 0.05f);
        t1 = min(t1, tEnd);
        if (t1 <= t0) continue;
        const int N = clamp(int((t1 - t0) / 0.06f) + 2, 3, 10);  // (jittered: grain, not bands; 16 cost .4 ms more)
        const float dt = (t1 - t0) / float(N);
        float acc = 0.0f;
        for (int i = 0; i < N; ++i) {
            const float t = t0 + (float(i) + jitter) * dt;
            const float3 P = E + dir * t;
            float sAlong;
            float3 toL;
            const float w = rigBeamAt(R, rsh, k, P, sAlong, toL);
            if (w <= 0.0f) continue;
            float dens = kRigHaze * R.n.z * (0.35f + 1.3f * noise.sample(s3, P * 0.3f + float3(0.015f * time, 0.01f * time, 0.0f)).r);
            if (U.fogA.y > 0.0f) dens += kRigFog * fogDensity(P, U, noise, grid);
            // Brighter near the lens (the cone's light spread over less): the in-scattered light per unit of path.
            acc += w * dens * dt * (1.0f / (0.12f + 0.35f * sAlong * sAlong)) * (smoked ? sheetHidden(sa, sd, t) : 1.0f);
        }
        col += R.b[4 * k + 2].rgb * acc;
    }
    const float m = max(col.r, max(col.g, col.b));
    if (m > kRigVolKnee) {
        const float over = m - kRigVolKnee, room = kRigVolCeiling - kRigVolKnee;
        col *= (kRigVolKnee + over / (1.0f + over / room)) / m;
    }
    return StreakOver{float4(col, 0.0f), 0.0f};
}

// ---- flame pyro (engine/StageFx Flame; Peter 2026-12-05): each shot a volume of fire, marched per pixel at half size
// into its own target (premultiplied, HDR) within a screen rectangle round its box, then laid over the stage after the
// fog and smoke (pyro_over_fs).
constant int kFlames = 16;
// n: how many, -, -, -; v: full-size pixels per
// pyro pixel (x, y), the view's share of the target (x, y). Per flame three float4s: its nozzle (xyz) and age (s);
// its axis (xyz) and how long its valve is open (s); its full height, power, seed, -.
struct PyroU { float4 n; float4 v; float4 f[kFlames * 3]; };
constant float kPyroBurnS = 0.9f;  // (engine::stagefx::kPyroBurn)
constant float kFireEmit = 4.5f;  // the fire's light per unit of path (times its color)
constant float kFireSoot = 6.0f;   // how much it hides per unit of path (more where it is cooler: soot)
static float fireSigma(float T) { return kFireSoot * (0.03f + 1.3f * T * T); }  // (a cool fringe hides next to nothing)
// The fire's light leveled off per channel (the bright core goes yellow-white), linear up to .6.
static float3 fireTone(float3 c) { return select(0.6f + 0.4f * (1.0f - exp(-(c - 0.6f) / 0.4f)), c, c < 0.6f); }

// The fire's shape at its age (in its own frame: y up its axis from the nozzle; world units).
struct FlameShape {
    float yb, yf;   // the column's foot and head
    float R, yc;    // the head's fireball: radius, center
    float heat;     // 1 while fed .. towards 0 as it burns out
    float breakup;  // 0 whole .. 1 broken into licks, gone
    float flow;     // how far its texture has risen (it licks upward)
};
static FlameShape flameShape(float age, float open, float H) {
    FlameShape s;
    const float after = max(age - open, 0.0f);
    // The column's head shoots up (most of the way in about .2 s) and, once the valve closes, rises on, buoyant;
    // its foot stays on the nozzle while it is fed, then lets go and rises fast.
    s.yf = H * (1.0f - exp(-age / 0.07f)) + after * (0.7f + 1.2f * after);
    s.yb = after * (2.0f + 3.0f * after);
    // The head rolls out into a fireball as the column slows, and grows on as it rises.
    s.R = H * (0.07f + 0.09f * smoothstep(0.02f, 0.3f, age) + 0.1f * after);
    s.yc = max(s.yf - s.R * 0.9f, s.R * 0.5f);
    s.heat = 1.0f - 0.45f * smoothstep(0.0f, kPyroBurnS, after);  // what is left keeps burning, a little cooler
    s.breakup = smoothstep(0.0f, 0.75f * kPyroBurnS, after);
    s.flow = min(age, open) * 3.2f + after * 1.4f;
    return s;
}
// Its box (its own frame): half width, bottom, top.
static float3 flameBox(FlameShape s, float H) {
    // (Wide enough for the tongues: fireAt's reach, kFireReach. Its top leaves room for the wisps licking up off the
    // head: fireInside's plume. fireAt fades the fire out towards its sides, so it never ends on them.)
    return float3(max(s.R * 2.0f, H * 0.27f), max(s.yb - 0.15f, -0.02f), s.yf + s.R * 0.5f + 0.1f + 0.3f * H);
}
// The flame's frame: x and z across, y its axis.
static void flameFrame(float3 a, thread float3& ex, thread float3& ez) {
    ex = normalize(cross(a, float3(0.0f, 0.0f, 1.0f)));
    ez = cross(ex, a);
}

// The fire's turbulence: one shared noise field, rising with the flow, a gentle warp leaning and curling its big rolls.
// x: the big billows (two octaves); y: tongues (ridged, stretched up the flame, rising faster: the licks); z: a fine
// grain, stretched too. Each about -1 .. 1.
static float3 fireNoise(float3 q, float flow, float seed, texture3d<float> noise) {
    constexpr sampler s3(filter::linear, address::repeat);
    const float3 X = q + float3(seed * 5.3f, -flow, seed * 2.9f);
    const float2 w = float2(noise.sample(s3, X * 0.22f).r, noise.sample(s3, X * 0.22f + float3(0.31f, 0.53f, 0.17f)).r) - 0.5f;
    const float3 Y = X + float3(w.x, 0.0f, w.y) * 0.9f;
    const float big = 0.65f * noise.sample(s3, Y * 0.42f).r +
                      0.35f * noise.sample(s3, Y * 0.95f + float3(0.0f, -0.3f * flow, 0.0f)).r;
    // (Stretched up the flame: features about 2.5 times taller than wide.)
    const float3 S = float3(1.0f, 0.4f, 1.0f);
    const float m = noise.sample(s3, Y * S * 0.85f + float3(0.37f, -0.7f * flow, 0.11f)).r;
    const float tongue = 1.0f - abs(m - 0.5f) * 4.0f;  // ridges: thin bright sheets between the cells
    const float fine = noise.sample(s3, Y * S * 2.2f + float3(0.0f, -1.3f * flow, 0.0f)).r;
    return float3((big - 0.5f) * 4.0f, tongue, (fine - 0.5f) * 4.0f);
}

// How far inside the fire's envelope a point is (0 its middle, 1 its edge; more outside), before the turbulence.
static float fireInside(float3 q, FlameShape s, float H) {
    const float y = q.y;
    // The column: a cone from the nozzle, from its foot to just under its head.
    const float rc = H * (0.035f + 0.09f * saturate(y / H));
    const float m = smoothstep(s.yb - 0.02f, s.yb + 0.22f, y) * (1.0f - smoothstep(s.yf - 0.1f * H, s.yf, y));
    const float uc = length(q.xz) / rc / max(m, 1e-3f);
    // The head's fireball, a little wider than tall.
    const float3 d = q - float3(0.0f, s.yc, 0.0f);
    const float ub = length(float3(d.x, d.y * 0.8f, d.z)) / s.R;
    // (smooth union)
    const float k = 0.25f;
    const float h = saturate(0.5f + 0.5f * (ub - uc) / k);
    const float u = mix(ub, uc, h) - k * h * (1.0f - h);
    // Over the head, a narrow plume just outside the fire: only the strongest tongues reach into it (wisps licking up
    // off the fireball and tearing away).
    const float up = max(y - s.yc, 0.0f);
    const float up2 = length(q.xz) / (s.R * 0.7f) + up / (0.8f * H) + 0.22f;
    return min(u, mix(9.0f, up2, step(s.yc, y)));
}

// The fire's color at heat T (0..1): dark red, orange, yellow, nearly white, its light rising steeply with heat.
static float3 fireColor(float T) {
    float3 c = mix(float3(0.35f, 0.02f, 0.0f), float3(1.0f, 0.16f, 0.0f), smoothstep(0.0f, 0.35f, T));
    c = mix(c, float3(1.0f, 0.36f, 0.02f), smoothstep(0.35f, 0.6f, T));
    c = mix(c, float3(1.0f, 0.6f, 0.12f), smoothstep(0.6f, 0.85f, T));
    c = mix(c, float3(1.0f, 0.8f, 0.32f), smoothstep(0.85f, 1.0f, T));
    return c * (0.02f + 2.2f * pow(T, 3.0f));
}

// The fire at a point (its frame): how dense (0..1) and how hot.
// How far out (fireInside) the tongues and billows can push the fire; it fades out over the last .45 (no hard edge).
constant float kFireReach = 2.4f;
static float2 fireAt(float3 q, FlameShape s, float H, float seed, texture3d<float> noise, float3 box) {
    const float u = fireInside(q, s, H);
    if (u > kFireReach) return float2(0.0f);
    const float hy = saturate(q.y / H);
    const float3 n = fireNoise(q, s.flow, seed, noise);
    // The edge: rolled by the billows, torn into tongues (more higher up and as it burns out), a fine grain.
    const float tg = 0.15f + 0.45f * hy + 0.35f * s.breakup;
    const float un = u - n.x * (0.14f + 0.35f * hy * hy + 0.2f * s.breakup) - n.y * tg - n.z * 0.02f;
    // A crisp edge; breaking up into licks as it burns out (only the strongest of the turbulence left).
    const float e0 = mix(0.8f, -0.75f, s.breakup);
    float den = 1.0f - smoothstep(e0, e0 + 0.12f, un);
    // Inside, not solid: the burning sheets along the tongues dense, the gaps between them thin (see-through).
    den *= mix(0.12f, 1.0f, smoothstep(-0.3f, 0.7f, n.y + 0.35f * n.z + 0.4f * (1.0f - hy)));
    // Just over the nozzle the fuel has not caught yet: thin.
    den *= mix(1.0f, smoothstep(0.0f, 0.1f * H, q.y), step(q.y, s.yb + 0.3f)) * (1.0f - s.breakup * s.breakup * s.breakup);
    // Faded out towards the reach and the box's sides and top (the fire never ends on them in a straight line).
    const float side = box.x - max(abs(q.x), abs(q.z)), top = box.z - q.y;
    den *= (1.0f - smoothstep(kFireReach - 0.45f, kFireReach, u)) * smoothstep(0.0f, 0.3f * box.x, side) *
           smoothstep(0.0f, 0.2f * H, top);
    // Hot in the middle and along the tongues, the outer edge and the head cooler; cooling as it burns out.
    // (Strongly varied: bright sheets along the tongues, darker orange folds between the billows.)
    const float T = saturate(0.95f - 0.7f * un + 0.38f * n.y + (0.18f + 0.2f * hy) * n.x + 0.04f * n.z - 0.1f * hy) *
                    s.heat;
    return float2(den, T);
}
struct PyroOut {
    float4 position [[position]];
    uint k [[flat]];
};

// A rectangle on screen round flame k's box (the whole view when a corner is behind the eye: the drone close by).
vertex PyroOut pyro_vs(uint vid [[vertex_id]], uint iid [[instance_id]], constant StageU& U [[buffer(2)]],
                       constant PyroU& P [[buffer(3)]]) {
    PyroOut o;
    o.k = iid;
    const float4 f0 = P.f[3 * iid], f1 = P.f[3 * iid + 1], f2 = P.f[3 * iid + 2];
    const FlameShape s = flameShape(f0.w, f1.w, f2.x);
    const float3 b = flameBox(s, f2.x);
    float3 ex, ez;
    flameFrame(f1.xyz, ex, ez);
    float2 lo = float2(1e9f), hi = float2(-1e9f);
    bool behind = false;
    for (int c = 0; c < 8; ++c) {
        const float3 w = f0.xyz + ex * ((c & 1) ? b.x : -b.x) + f1.xyz * ((c & 2) ? b.z : b.y) + ez * ((c & 4) ? b.x : -b.x);
        const float4 p = U.viewProj * float4(w, 1.0f);
        if (p.w < 0.05f) {
            behind = true;
            break;
        }
        lo = min(lo, p.xy / p.w);
        hi = max(hi, p.xy / p.w);
    }
    if (behind) {
        lo = float2(-1.0f);
        hi = float2(1.0f);
    }
    lo = clamp(lo, -1.0f, 1.0f);
    hi = clamp(hi, -1.0f, 1.0f);
    const float2 k = float2((vid & 2u) != 0u ? 1.0f : 0.0f, (vid & 1u) != 0u ? 1.0f : 0.0f);
    o.position = float4(mix(lo, hi, k), 0.0f, 1.0f);
    return o;
}

// The fire (premultiplied: its light added, what it hides; HDR) and its distance from the eye weighted by its light.
struct PyroFrag { float4 color [[color(0)]]; float2 depth [[color(1)]]; };

fragment PyroFrag pyro_fs(PyroOut in [[stage_in]], constant StageU& U [[buffer(1)]], constant PyroU& P [[buffer(2)]],
                          texture2d<float> dist [[texture(0)]], texture3d<float> noise [[texture(1)]]) {
    const uint k = in.k;
    const float4 f0 = P.f[3 * k], f1 = P.f[3 * k + 1], f2 = P.f[3 * k + 2];
    const float H = f2.x;
    const FlameShape s = flameShape(f0.w, f1.w, H);
    const float3 b = flameBox(s, H);
    float3 ex, ez;
    flameFrame(f1.xyz, ex, ez);
    // This pixel's ray, in the flame's frame.
    const float2 uv = in.position.xy / U.viewport.xy;
    const float4 fp = U.invViewProj * float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 1.0f, 1.0f);
    const float3 E = U.eye.xyz, dir = normalize(fp.xyz / fp.w - E);
    const float3 oe = E - f0.xyz;
    const float3 ro = float3(dot(oe, ex), dot(oe, f1.xyz), dot(oe, ez)), rd = float3(dot(dir, ex), dot(dir, f1.xyz), dot(dir, ez));
    const float3 inv = 1.0f / (rd + float3(1e-7f));
    const float3 ta = (float3(-b.x, b.y, -b.x) - ro) * inv, tb = (float3(b.x, b.z, b.x) - ro) * inv;
    const float3 tn = min(ta, tb), tx = max(ta, tb);
    float t0 = max(max(max(tn.x, tn.y), tn.z), 0.0f), t1 = min(min(tx.x, tx.y), tx.z);
    // Up to what the stage has nearer (the farthest of the full-size pixels under this one: their own composite hides
    // the fire behind a dancer's edge).
    {
        const int2 q = int2(in.position.xy * P.v.xy);
        const int2 m = int2(int(dist.get_width()) - 1, int(dist.get_height()) - 1);
        float d = 0.0f;
        for (int j = 0; j < 4; ++j) d = max(d, dist.read(uint2(clamp(q + int2(j & 1, j >> 1), int2(0), m))).r);
        t1 = min(t1, d);
    }
    if (t1 <= t0) discard_fragment();
    // Only where the fire can reach (its envelope without the turbulence, cheap): a coarse look along the ray finds
    // where it goes in and comes out, so every step of the march falls on fire (the box is mostly air).
    {
        const int K = 16;
        const float ct = (t1 - t0) / float(K);
        float a = 1e9f, z = -1e9f;
        for (int i = 0; i <= K; ++i) {
            const float t = t0 + ct * float(i);
            if (fireInside(ro + rd * t, s, H) < kFireReach + 0.35f) {
                a = min(a, t);
                z = max(z, t);
            }
        }
        if (z < a) discard_fragment();
        t0 = max(t0, a - ct);
        t1 = min(t1, z + ct);
    }
    const float seed = f2.z, power = f2.y;
    float3 C = float3(0.0f);
    float Tr = 1.0f, dw = 0.0f, ww = 0.0f;
    // Marched front to back, the start jittered per pixel (no banding; interleaved gradient noise drew diagonal
    // hatching).
    const int N = 32;
    const float dt = (t1 - t0) / float(N);
    float t = t0 + dt * hash21(in.position.xy + float2(seed * 91.0f, 0.0f));
    for (int i = 0; i < N; ++i, t += dt) {
        const float3 q = ro + rd * t;
        const float2 f = fireAt(q, s, H, seed, noise, b);
        if (f.x < 0.003f) continue;
        const float3 e = fireColor(f.y) * (f.x * kFireEmit * power);
        const float a = 1.0f - exp(-f.x * fireSigma(f.y) * dt);
        const float3 add = Tr * e * dt;
        C += add;
        const float w = dot(add, float3(0.3f, 0.5f, 0.2f)) + Tr * a * 0.1f;
        dw += t * w;
        ww += w;
        Tr *= 1.0f - a;
        if (Tr < 0.01f) break;
    }
    if (ww <= 0.0f) discard_fragment();
    return PyroFrag{float4(C, 1.0f - Tr), float2(dw, ww)};
}
// The fire over the stage: its light leveled off softly (each channel: the bright core goes yellow-white), hidden where
// the stage (a dancer) is nearer than the fire and by the CO2 smoke in front of it.
fragment FogOver pyro_over_fs(QuadOut in [[stage_in]], constant StageU& U [[buffer(0)]], constant PyroU& P [[buffer(1)]],
                              texture2d<float> fire [[texture(0)]], texture2d<float> fireDepth [[texture(1)]],
                              texture2d<float> dist [[texture(2)]], texture2d<float> smoke [[texture(3)]],
                              texture2d<float> smokeDepth [[texture(4)]]) {
    constexpr sampler sl(filter::linear, address::clamp_to_edge);
    const float2 uv = in.uv * P.v.zw;
    float4 c = fire.sample(sl, uv);
    // Its glow: the fire's light spread round it (its mip levels: 8, 16 and 32 full-size pixels across, wider
    // fainter), as a bright flame blooms in a camera and lights the air round it.
    constexpr sampler sm(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float3 glow = fire.sample(sm, uv, level(2.0f)).rgb * 0.14f + fire.sample(sm, uv, level(3.3f)).rgb * 0.13f +
                        fire.sample(sm, uv, level(4.6f)).rgb * 0.11f;
    if (c.a < 1e-4f && max3(c.r, c.g, c.b) < 1e-4f && max3(glow.r, glow.g, glow.b) < 1e-4f) discard_fragment();
    // (Crisper than the half-size march stretched up: sharpened against its next level down.)
    // (Its light only: sharpening what it hides drew dark rims in the smoke; gently: more sharpened the march's
    // grain.)
    c.rgb = max(c.rgb + (c.rgb - fire.sample(sm, uv, level(1.0f)).rgb) * 0.1f, float3(0.0f));
    const float2 dd = fireDepth.sample(sl, uv).rg;
    const float fd = dd.x / max(dd.y, 1e-6f);
    const float d = dist.read(uint2(in.position.xy)).r;
    float keep = saturate((d - fd) / 0.25f + 0.5f);
    if (U.smoke.z > 0.0f) {
        const float2 su = in.position.xy / U.viewport.xy * U.smoke.zw;
        const float sa = smoke.sample(sl, su).a;
        // (A little of the fire's glare still shows through thick smoke: it is far brighter than what the smoke
        // scatters.)
        keep *= 1.0f - 0.8f * (1.0f - sheetHidden(sa, sa > 1e-3f ? smokeDepth.sample(sl, su).r / sa : 0.0f, fd));
    }
    const float3 col = (fireTone(c.rgb) + glow * float3(1.0f, 0.42f, 0.1f)) * keep;
    const float a = c.a * keep;
    return FogOver{float4(col, a), a};
}

// ---- the camera drone's view (engine/Drone; docs/dancers-design.md "Camera drone")
// The room round the stage, seen only from the drone: a dark box (instance: the floor under the disco floor, the
// wall of visuals, the left and right walls, the ceiling, the front), opaque, drawn first. The wall of visuals is a
// screen: what the stage camera sees there (the frame) where it lies inside the frame, LED pixels showing close up, a
// dark surround past its edges. The walls take the visuals' glow, uplights in the visuals' colors on each side, the
// mirror ball's spots and the sparks' light.
struct RoomOut { float4 position [[position]]; float3 world; float3 n [[flat]]; int face [[flat]]; };

vertex RoomOut room_vs(uint vid [[vertex_id]], uint iid [[instance_id]], constant StageU& U [[buffer(2)]]) {
    const float2 c[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1)};
    const float2 k = c[vid];
    const float W = U.view.z, H = U.view.w, zb = U.floor2.y, zf = U.room.x;
    float3 p, n;
    switch (iid) {
    case 0: p = float3(mix(-W, W, k.x), 0.0f, mix(zf, zb, k.y)); n = float3(0, 1, 0); break;
    case 1: p = float3(mix(-W, W, k.x), mix(0.0f, H, k.y), zb); n = float3(0, 0, 1); break;
    case 2: p = float3(-W, mix(0.0f, H, k.y), mix(zf, zb, k.x)); n = float3(1, 0, 0); break;
    case 3: p = float3(W, mix(0.0f, H, k.y), mix(zb, zf, k.x)); n = float3(-1, 0, 0); break;
    case 4: p = float3(mix(-W, W, k.x), H, mix(zb, zf, k.y)); n = float3(0, -1, 0); break;
    default: p = float3(mix(W, -W, k.x), mix(0.0f, H, k.y), zf); n = float3(0, 0, -1); break;
    }
    RoomOut o;
    o.position = U.viewProj * float4(p, 1.0f);
    o.world = p;
    o.n = n;
    o.face = int(iid);
    return o;
}

fragment StageOut room_fs(RoomOut in [[stage_in]], constant StageU& U [[buffer(1)]],
                          texture2d<float> light [[texture(0)]], texture2d<float> frame [[texture(1)]]) {
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    constexpr sampler fs(filter::linear, address::clamp_to_edge);
    const float3 P = in.world;
    const float3 n = in.n;
    const float3 amb = light.sample(smp, float2(0.5f), level(9.0f)).rgb;
    float3 col = float3(0.016f, 0.016f, 0.022f);
    // The screen's glow on the room, fading away from it.
    const float fromWall = P.z - U.floor2.y;
    if (in.face != 1) col += amb * 0.14f * exp(-fromWall * 0.5f) * (in.face == 5 ? 0.3f : 1.0f);
    if (in.face == 1) {
        const float2 uv = frameUV(P, U);
        const float e = min(min(uv.x, 1.0f - uv.x), min(uv.y, 1.0f - uv.y));
        if (e > 0.0f) {
            float3 v = frame.sample(fs, uv).rgb;
            // LED pixels: a grid of round dots, seen close up only (faded out where they get smaller than a pixel).
            const float pitch = 0.016f;
            const float2 g = fract(P.xy / pitch) - 0.5f;
            const float fw = max(fwidth(P.x), fwidth(P.y)) / pitch;
            const float dots = 1.0f - smoothstep(0.3f, 0.5f, length(g));
            v *= mix(0.3f + 0.95f * dots, 1.0f, saturate((fw - 0.1f) * 6.0f));  // dots 4+ pixels apart only
            col = v * 1.05f;
        } else {
            // The screen's frame (a thin lit edge), then the dark wall round it.
            const float ew = max(fwidth(e), 1e-5f);
            col += float3(0.06f, 0.06f, 0.07f) * (1.0f - smoothstep(0.003f, 0.003f + ew * 2.0f, -e));
        }
    }
    if (in.face == 2 || in.face == 3) {
        // Uplights along the side walls, in the visuals' colors on that side.
        float3 c = light.sample(smp, float2(in.face == 2 ? 0.08f : 0.92f, 0.45f), level(6.0f)).rgb;
        c = c / max(max(c.r, max(c.g, c.b)), 0.2f);
        const float period = 1.2f;
        const float dz = P.z - (floor(P.z / period) + 0.5f) * period;
        const float spread = 0.07f + 0.14f * P.y;
        col += c * exp(-dz * dz / (spread * spread)) * exp(-P.y * 0.5f) * (0.08f / spread) * 0.35f;
    }
    if (in.face == 4) {
        // Truss lines across the ceiling, catching a little of the screen's light.
        const float t = abs(fract(P.z / 1.1f) - 0.5f);
        col += amb * 0.25f * (1.0f - smoothstep(0.02f, 0.04f + fwidth(P.z / 1.1f), t)) * exp(-fromWall * 0.4f);
    }
    if (U.lightsN.x > 0.5f) col += float3(0.05f) * sparkLight(P, n, U);
    if (U.ballP.w > 0.0f) {
        float3 tb;
        const float3 sp = ballSpots(P, U, ballColor(0, light, U), ballColor(1, light, U), tb);
        col += sp * saturate(dot(n, tb) * 1.5f) * (in.face == 1 ? U.ballW.x : 0.45f);
    }
    return StageOut{float4(col, 1.0f), 1.0f, length(P - U.eye.xyz)};
}

// The picture in picture: the drone's view in a rounded box (bottom right), a little barrel of a wide lens, a
// vignette, viewfinder corners, a blinking REC, a soft shadow; static and torn lines while the signal comes in.
struct PipU {
    float4 rect;   // x0, y0, x1, y1 (pixels of the frame)
    float4 p;      // feed (0..1), time (s), REC light on, opacity
    float4 q;      // pixel scale (frame height / 1080), frame width, frame height, -
};
struct PipOut { float4 position [[position]]; float2 px; };

vertex PipOut pip_vs(uint vid [[vertex_id]], constant PipU& P [[buffer(0)]]) {
    const float2 c = float2(float(vid & 1u), float((vid >> 1) & 1u));
    const float m = 16.0f * P.q.x;  // room for the shadow
    const float2 px = mix(P.rect.xy - m, P.rect.zw + m, c);
    PipOut o;
    o.position = float4(px.x / P.q.y * 2.0f - 1.0f, 1.0f - px.y / P.q.z * 2.0f, 0.0f, 1.0f);
    o.px = px;
    return o;
}

static float glyph(int bits, float2 q) {  // q: 0..3 across, 0..5 down
    if (q.x < 0.0f || q.y < 0.0f || q.x >= 3.0f || q.y >= 5.0f) return 0.0f;
    const int i = int(q.y) * 3 + int(q.x);
    return float((bits >> (14 - i)) & 1);
}

// P.q.w: 0 the drone's picture; 1 the stage camera's picture (swapped: no viewfinder marks); 2 the viewfinder marks
// alone over the whole frame (swapped: the drone's view is the frame).
fragment float4 pip_fs(PipOut in [[stage_in]], constant PipU& P [[buffer(0)]], texture2d<float> cam [[texture(0)]]) {
    // (mipmapped when it is the whole frame, swapped: drawn at a quarter of its size)
    constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
    const float s = P.q.x;
    const float2 px = in.px;
    const float2 c0 = P.rect.xy, c1 = P.rect.zw;
    const float2 mid = 0.5f * (c0 + c1), halfSize = 0.5f * (c1 - c0);
    const float rad = 9.0f * s;
    const float2 d = abs(px - mid) - (halfSize - rad);
    const float sd = length(max(d, 0.0f)) + min(max(d.x, d.y), 0.0f) - rad;
    const float inside = saturate(0.5f - sd);
    const float shadow = (1.0f - smoothstep(-2.0f * s, 15.0f * s, sd)) * 0.5f;
    const float feed = P.p.x, t = P.p.y;
    const float2 uv = (px - c0) / (c1 - c0);
    // A wide lens: the middle a little magnified, the corners where they are.
    const float2 cc = uv - 0.5f;
    const float k = 0.16f;
    float2 suv = 0.5f + cc * (1.0f + k * dot(cc, cc)) / (1.0f + k * 0.5f);
    // The signal coming in: lines torn sideways, static over it.
    const float glitch = 1.0f - smoothstep(0.55f, 1.0f, feed);
    const float line = hash21(float2(floor(px.y / (3.0f * s)), floor(t * 24.0f)));
    suv.x += (line - 0.5f) * 0.12f * glitch * step(0.6f, line);
    float3 col = cam.sample(smp, saturate(suv)).rgb;
    col *= 1.0f - 0.38f * smoothstep(0.12f, 0.5f, dot(cc, cc));
    const float stat = hash21(floor(px / (2.0f * s)) + float2(floor(t * 30.0f) * 7.13f, 3.1f));
    col = mix(col, float3(0.15f + 0.5f * stat), glitch * 0.85f);
    // Viewfinder corners (no cross in the middle: Peter 2026-11-30).
    const float2 e = min(px - c0, c1 - px);
    const float in1 = 12.0f * s, len = 22.0f * s, w = 2.0f * s;
    const bool bracket = P.q.w != 1.0f && ((e.x > in1 && e.x < in1 + w && e.y > in1 && e.y < in1 + len) ||
                                           (e.y > in1 && e.y < in1 + w && e.x > in1 && e.x < in1 + len));
    float3 ui = float3(0.0f);
    float ua = 0.0f;
    if (bracket) { ui = float3(1.0f); ua = 0.85f; }
    // REC: a blinking red dot and the letters, top left inside the corner (not on the stage camera's picture, swapped:
    // P.q.w).
    const float2 dotC = c0 + float2(in1 + 13.0f * s, in1 + 12.0f * s);
    if (P.p.z > 0.5f && P.q.w != 1.0f && length(px - dotC) < 4.5f * s) { ui = float3(1.0f, 0.15f, 0.12f); ua = 1.0f; }
    const float cell = 1.6f * s;
    const float2 tq = (px - (dotC + float2(8.0f * s, -4.0f * cell * 0.5f - 0.5f * cell))) / cell;
    const float txt = glyph(27565, tq) + glyph(31143, tq - float2(4.0f, 0.0f)) + glyph(14627, tq - float2(8.0f, 0.0f));
    if (txt > 0.5f && P.q.w != 1.0f) { ui = float3(1.0f); ua = max(ua, 0.9f); }
    if (P.q.w > 1.5f) return float4(ui * ua, ua) * P.p.w;  // the marks alone
    col = mix(col, ui, ua * (1.0f - glitch * 0.6f));
    // A thin light edge.
    col = mix(col, float3(0.92f), 0.55f * (1.0f - smoothstep(0.6f * s, 1.6f * s, abs(sd + 0.8f * s))));
    const float op = P.p.w * smoothstep(0.0f, 0.25f, feed);
    const float a = inside * op;
    const float sa = shadow * op * (1.0f - a);
    return float4(col * a, a + sa);
}
)MSL";

struct Inst {
    float m0[4], m1[4], m2[4], m3[4];
    float n0[4], n1[4], n2[4];
    float c0[4], c1[4];
    float geo[4];
    float clip[4];
    float face[4];
    float eyes[4];
    float style[4];   // pattern0, pattern1, fabric0, fabric1 (Lens: shape, side, fabric, -)
    float ink[4];     // print color, repeat (world units)
    float faceA[4];   // eye shape, brows, mouth style, beard
    float faceB[4];   // lashes, freckles, blush, lipstick
    float lips[4];
    float beard[4];
    float bend[6][4];  // long hair that bends (engine::packDancerPart)
};
static_assert(sizeof(Inst) == 400, "Inst must match the MSL struct");
static_assert(sizeof(Inst) == sizeof(float) * engine::kDancerInstFloats, "Inst is packed by engine::packDancerPart");

struct StageU {
    float viewProj[16];
    float eye[4];
    float viewport[4];
    float floorP[4];
    float misc[4];
    float floor2[4];
    float vibe[4];
    float vibe2[4];
    float invViewProj[16];
    float ballP[4];
    float ballX[4], ballY[4], ballZ[4];
    float ballL[2][4];
    float ballK[4];
    float ballC[2][4];
    float ballW[4];
    float fogA[4];
    float fogG[4];
    float fogB[4];
    float lights[16][4];
    float lightsC[16][4];
    float lightsN[4];
    float frameViewProj[16];
    float view[4];
    float room[4];
    float smoke[4];
    float snowA[4];
    float snowG[4];
    float shadows[kMaxShadows][4];
};
static_assert(sizeof(StageU) <= 4096, "StageU goes in with setBytes (4 KB at most)");

struct CapV {
    float dir[3];
    float end;
};
static_assert(sizeof(CapV) == 16);

// The capsule mesh: a unit sphere split at the equator, the lower half at end 0 and the upper half at end 1, joined
// by a band (the two equator rings; `bandRings` more rings between them for the tube mesh, which bends: long hair).
// Counter-clockwise from outside.
// Indexed: each ring's vertices once (the seam column s = segments is kept separate from s = 0, exactly as the
// triangles used it before indexing), triangles as 16-bit indices in the same order and winding.
struct CapMesh {
    std::vector<CapV> verts;
    std::vector<std::uint16_t> indices;
};
CapMesh capsuleMesh(int segments = 32, int rings = 12, int bandRings = 0) {
    struct Ring {
        float y, r, end;
    };
    std::vector<Ring> rs;
    const float pi = 3.14159265358979f;
    for (int i = 0; i <= rings; ++i) {  // bottom pole -> equator
        const float a = -pi / 2 + pi / 2 * float(i) / float(rings);
        rs.push_back({std::sin(a), std::cos(a), 0});
    }
    for (int i = 1; i <= bandRings; ++i) rs.push_back({0, 1, float(i) / float(bandRings + 1)});
    for (int i = 0; i <= rings; ++i) {  // equator -> top pole
        const float a = pi / 2 * float(i) / float(rings);
        rs.push_back({std::sin(a), std::cos(a), 1});
    }
    CapMesh m;
    auto at = [&](const Ring& r, int s) {
        const float t = 2 * pi * float(s) / float(segments);
        // +z at s = 0, going towards +x: seen from outside with y up, this winds counter-clockwise below.
        return CapV{{r.r * std::sin(t), r.y, r.r * std::cos(t)}, r.end};
    };
    const int cols = segments + 1;
    for (const Ring& r : rs)
        for (int s = 0; s < cols; ++s) m.verts.push_back(at(r, s));
    auto idx = [&](std::size_t ring, int s) { return std::uint16_t(int(ring) * cols + s); };
    for (std::size_t i = 0; i + 1 < rs.size(); ++i) {
        for (int s = 0; s < segments; ++s) {
            const auto a = idx(i, s), b = idx(i, s + 1), c = idx(i + 1, s + 1), d = idx(i + 1, s);
            // outward winding: (a, b, c), (a, c, d)
            m.indices.insert(m.indices.end(), {a, b, c, a, c, d});
        }
    }
    return m;
}

// stage: 0, or the stage pass's targets: 2 (and a second, R8 "opaque" target, blended with max), 3 (and a third,
// R16F distance from the eye, written as is when `dist`). mask: the color write mask. screen: light (alpha 0) added
// as a screen, dst + src x (1 - dst): the same over the clear target (the visuals behind), but never clipping what is
// already bright (a lit dancer).
MTL::RenderPipelineState* makePso(MTL::Device* dev, MTL::Library* lib, const char* vsName, const char* fsName,
                                  int samples, bool depth, bool blend, const char* label, int stage = 0,
                                  MTL::ColorWriteMask mask = MTL::ColorWriteMaskAll, bool dist = true,
                                  bool screen = false, bool alphaToCoverage = false) {
    MTL::Function* vs = loadFunction(lib, vsName);
    MTL::Function* fs = loadFunction(lib, fsName);
    MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
    d->setLabel(NS::String::string(label, NS::UTF8StringEncoding));
    d->setVertexFunction(vs);
    d->setFragmentFunction(fs);
    auto* ca = d->colorAttachments()->object(0);
    ca->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
    if (blend) {
        ca->setBlendingEnabled(true);
        ca->setRgbBlendOperation(MTL::BlendOperationAdd);
        ca->setAlphaBlendOperation(MTL::BlendOperationAdd);
        ca->setSourceRGBBlendFactor(screen ? MTL::BlendFactorOneMinusDestinationColor : MTL::BlendFactorOne);
        ca->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
        ca->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        ca->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
    }
    ca->setWriteMask(mask);
    if (stage >= 3) {
        auto* da = d->colorAttachments()->object(2);
        da->setPixelFormat(MTL::PixelFormatR16Float);
        da->setWriteMask(dist ? MTL::ColorWriteMaskRed : MTL::ColorWriteMaskNone);
    }
    if (stage >= 2) {
        auto* oa = d->colorAttachments()->object(1);
        oa->setPixelFormat(MTL::PixelFormatR8Unorm);
        oa->setBlendingEnabled(true);
        oa->setRgbBlendOperation(MTL::BlendOperationMax);
        oa->setAlphaBlendOperation(MTL::BlendOperationMax);
        oa->setSourceRGBBlendFactor(MTL::BlendFactorOne);
        oa->setDestinationRGBBlendFactor(MTL::BlendFactorOne);
        oa->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
        oa->setDestinationAlphaBlendFactor(MTL::BlendFactorOne);
    }
    if (depth) d->setDepthAttachmentPixelFormat(MTL::PixelFormatDepth32Float);
    d->setRasterSampleCount(NS::UInteger(samples));
    if (alphaToCoverage) d->setAlphaToCoverageEnabled(true);
    NS::Error* err = nullptr;
    MTL::RenderPipelineState* p = dev->newRenderPipelineState(d, &err);
    d->release();
    vs->release();
    fs->release();
    if (!p)
        throw std::runtime_error(std::string("pipeline '") + label +
                                 "' failed: " + (err ? err->localizedDescription()->utf8String() : "?"));
    return p;
}

// The mirror ball's mirrors (as ballFacetAt in the MSL counts them): `rows` bands, each with as many as fit round it.
int ballFacetCount(int rows) {
    int n = 0;
    const float pi = 3.14159265f;
    for (int r = 0; r < rows; ++r) {
        const float clat = -0.5f * pi + (float(r) + 0.5f) * pi / float(rows);
        n += int(std::max(3.0f, std::round(2.0f * float(rows) * std::cos(clat))));
    }
    return n;
}

// The look of the ball, its spots and beams, and the fog (Peter picks; docs/dancers-design.md).
constexpr int kSpotRows = 46;         // mirrors for the spots and beams (finer: more, smaller spots)
constexpr int kLookRows = 16;         // mirrors as drawn on the ball (big enough to see)
constexpr float kSpotAngle = 0.016f;  // a beam's half-angle (rad): spot size
constexpr float kHaze = 0.3f;         // how much the beams show in the air without fog
constexpr float kWallSpots = 0.5f;    // spots on the wall of visuals
constexpr float kBeams = 0.05f;       // beam brightness
constexpr float kBallSmoke = 10.0f;   // how brightly a beam shows in the CO2 smoke (times its density; Peter 2026-12-01)
constexpr float kGlints = 1.0f;       // stars on the ball
constexpr float kFogTop = 0.34f;
constexpr int kSmokeLasers = 48;            // laser beams lighting the CO2 smoke (= kSmokeLasers in the MSL)
constexpr float kLaserGlowWidth = 0.030f;   // a beam's glow in the smoke: its core (the halo three times as wide;
                                             // .035 until Peter 2026-12-01: "ever so slightly too big")
// The CO2 smoke's density grid (smokeVolume in the MSL): 20 cm cells over the floor's room, up to 4 units high.
constexpr int kVolX = 40, kVolY = 20, kVolZ = 26;
constexpr float kVolCell = 0.2f;
constexpr int kSheets = engine::stagefx::kMaxSheets;  // laser sheets (= kSheets in the MSL)
constexpr int kMaxStreaks = engine::stagefx::kMaxSparks + engine::stagefx::kMaxEmbers + 256;  // sparks, embers, beams, dots
constexpr int kMaxLights = 16;  // the spark fountains' and the flames' light (= StageU.lights in the MSL)
constexpr int kRigBeams = 12;   // the lighting rig's beams (= kRigBeams in the MSL)
static_assert(engine::stagefx::kRigHeads <= kRigBeams);
static_assert(engine::stagefx::kRigShadowRes == 24, "= kRigShadowRes in the MSL");
constexpr float kRigHazeLevel = 1.0f;  // (times StageFxView::rigHaze)
constexpr int kFlames = 16;     // flame pyro shots drawn at once (= kFlames in the MSL)

// A 4x4 inverse (column-major, as the MSL float4x4); false when singular.
bool invert4(const float m[16], float out[16]) {
    float inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    const float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (!std::isfinite(det) || std::fabs(det) < 1e-20f) return false;
    for (int i = 0; i < 16; ++i) out[i] = inv[i] / det;
    return true;
}

// A tiling 32^3 value-noise volume (smoothed random voxels, stretched to 0..1): the fog's and the smoke's texture.
// n: a power of two (the wrap is a mask).
std::vector<std::uint8_t> noiseVolume(int n) {
    const std::size_t N = std::size_t(n) * std::size_t(n) * std::size_t(n);
    const unsigned mask = unsigned(n) - 1u;
    std::vector<float> a(N), b(N);
    std::uint64_t z = 0x666f67ull;
    for (std::size_t i = 0; i < N; ++i) {
        z += 0x9e3779b97f4a7c15ull;
        std::uint64_t x = z;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        a[i] = float((x ^ (x >> 31)) >> 40) / float(1u << 24);
    }
    const auto index = [&](unsigned x, unsigned y, unsigned w) {
        return (std::size_t(w & mask) * unsigned(n) + (y & mask)) * unsigned(n) + (x & mask);
    };
    // (Not vectorized: the optimized build loaded four neighbors at a time straight across the wrap and read past the
    // end of the volume, so the fog's texture came out as garbage and changed from build to build; 2026-11-28.)
    for (int pass = 0; pass < 2; ++pass) {
        for (unsigned w = 0; w < unsigned(n); ++w)
            for (unsigned y = 0; y < unsigned(n); ++y)
#pragma clang loop vectorize(disable) interleave(disable)
                for (unsigned x = 0; x < unsigned(n); ++x) {
                    float sum = 0;
                    for (unsigned dw = 0; dw < 3; ++dw)
                        for (unsigned dy = 0; dy < 3; ++dy)
                            for (unsigned dx = 0; dx < 3; ++dx)
                                sum += a[index(x + unsigned(n) + dx - 1u, y + unsigned(n) + dy - 1u, w + unsigned(n) + dw - 1u)];
                    b[index(x, y, w)] = sum / 27.0f;
                }
        a.swap(b);
    }
    float lo = a[0], hi = a[0];
    for (const float v : a) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    std::vector<std::uint8_t> out(N);
    for (std::size_t i = 0; i < N; ++i)
        out[i] = std::uint8_t(std::lround(255.0f * (a[i] - lo) / std::max(hi - lo, 1e-6f)));
    return out;
}

void put3(float* d, engine::dance::V3 v, float w) {
    d[0] = v.x;
    d[1] = v.y;
    d[2] = v.z;
    d[3] = w;
}

// The camera drone's view and projection (its gimbal's eye, forward and up; fovY degrees); eye: its eye and the
// projection's y scale (StageU::eye).
engine::Mat4 droneViewProj(const DancerStage::DroneCam& c, double aspect, float* eye) {
    using engine::dance::V3;
    const V3 f = engine::dance::normalize(c.forward, {0, 0, -1});
    const V3 s = engine::dance::normalize(engine::dance::cross(f, c.up), {1, 0, 0});
    const V3 u = engine::dance::cross(s, f);
    engine::Mat4 view = engine::Mat4::identity();
    view.m[0] = s.x;
    view.m[4] = s.y;
    view.m[8] = s.z;
    view.m[1] = u.x;
    view.m[5] = u.y;
    view.m[9] = u.z;
    view.m[2] = -f.x;
    view.m[6] = -f.y;
    view.m[10] = -f.z;
    view.m[12] = -engine::dance::dot(s, c.eye);
    view.m[13] = -engine::dance::dot(u, c.eye);
    view.m[14] = engine::dance::dot(f, c.eye);
    const double half = std::tan(std::clamp(double(c.fovY), 20.0, 100.0) * 3.14159265358979 / 360.0);
    const double nearZ = 0.03, farZ = 40.0;
    engine::Mat4 proj{};
    const double k = 1.0 / half;
    proj.m[0] = float(k / aspect);
    proj.m[5] = float(k);
    proj.m[10] = float(farZ / (nearZ - farZ));
    proj.m[11] = -1.0f;
    proj.m[14] = float(nearZ * farZ / (nearZ - farZ));
    put3(eye, c.eye, float(k));
    return proj * view;
}

}  // namespace

DancerPipeline::DancerPipeline(MTL::Device* device, uint32_t width, uint32_t height, const DancerPipelineOptions& opts)
    : device_(device->retain()), width_(width), height_(height), maxParts_(std::clamp(opts.maxParts, 64, 8192)) {
    msaa_ = opts.msaa >= 4 ? 4 : 1;
    if (msaa_ > 1 && !device_->supportsTextureSampleCount(NS::UInteger(msaa_))) msaa_ = 1;
    const bool memoryless = device_->supportsFamily(MTL::GPUFamilyApple7);

    const CapMesh mesh = capsuleMesh();
    meshIndices_ = uint32_t(mesh.indices.size());
    mesh_ = device_->newBuffer(mesh.verts.data(), NS::UInteger(mesh.verts.size() * sizeof(CapV)),
                               MTL::ResourceStorageModeShared);
    meshIdx_ = device_->newBuffer(mesh.indices.data(), NS::UInteger(mesh.indices.size() * sizeof(std::uint16_t)),
                                  MTL::ResourceStorageModeShared);
    const CapMesh tube = capsuleMesh(32, 12, 24);
    tubeIndices_ = uint32_t(tube.indices.size());
    tube_ = device_->newBuffer(tube.verts.data(), NS::UInteger(tube.verts.size() * sizeof(CapV)),
                               MTL::ResourceStorageModeShared);
    tubeIdx_ = device_->newBuffer(tube.indices.data(), NS::UInteger(tube.indices.size() * sizeof(std::uint16_t)),
                                  MTL::ResourceStorageModeShared);
    if (!mesh_ || !meshIdx_ || !tube_ || !tubeIdx_) throw std::runtime_error("dancer mesh allocation failed");
    for (int i = 0; i < 8; ++i) {
        MTL::Buffer* b = makeBuffer(device_, NS::UInteger(maxParts_) * sizeof(Inst), MTL::ResourceStorageModeShared);
        if (!b) throw std::runtime_error("dancer instance buffer allocation failed");
        b->setLabel(NS::String::string("dancer instances", NS::UTF8StringEncoding));
        ring_.push_back(b);
    }

    MTL::Library* lib = compileLibrary(device_, kDancerShaders, "reforce.dancer");
    bodyPso_ = makePso(device_, lib, "body_vs", "body_fs", msaa_, true, true, "dancer body", 3);
    reflectPso_ = makePso(device_, lib, "body_reflect_vs", "body_reflect_fs", 1, true, false, "dancer reflection");
    outlinePso_ = makePso(device_, lib, "outline_vs", "outline_fs", msaa_, true, true, "dancer outline", 3);
    floorPso_ = makePso(device_, lib, "floor_vs", "floor_fs", msaa_, true, true, "dancer floor", 3);
    snowSurfPso_ = makePso(device_, lib, "snow_vs", "snow_fs", msaa_, true, true, "dancer deep snow", 3);
    // The mirror ball's light (added: alpha 0; the distance left as it is) and the fog.
    wallPso_ = makePso(device_, lib, "wall_vs", "wall_fs", msaa_, true, true, "dancer ball spots", 3,
                       MTL::ColorWriteMaskAll, false);
    // (The beams in the haze as a screen: one crossing in front of a dancer lit by bright visuals striped it white,
    // Peter 2026-12-05.)
    beamPso_ = makePso(device_, lib, "beam_vs", "beam_fs", msaa_, true, true, "dancer ball beams", 3,
                       MTL::ColorWriteMaskAll, false, true);
    glintPso_ = makePso(device_, lib, "glint_vs", "glint_fs", msaa_, true, true, "dancer ball glints", 3,
                        MTL::ColorWriteMaskAll, false);
    streakPso_ = makePso(device_, lib, "streak_vs", "streak_fs", msaa_, true, true, "dancer lasers and sparks", 3,
                         MTL::ColorWriteMaskAll, false);
    flakePso_ = makePso(device_, lib, "flake_vs", "flake_fs", msaa_, true, true, "dancer snowflakes", 3,
                        MTL::ColorWriteMaskAll, false);
    // Flat toon dancers: alpha to coverage with 4x MSAA (1x: a hard edge at half alpha), no blending.
    flatPso_ = makePso(device_, lib, "flat_vs", "flat_fs", msaa_, true, false, "dancer toon flats", 3,
                       MTL::ColorWriteMaskAll, true, false, msaa_ > 1);
    flatReflectPso_ = makePso(device_, lib, "flat_vs", "flat_reflect_fs", 1, true, false, "dancer toon flats reflection");
    streakPostPso_ = makePso(device_, lib, "streak_vs", "streak_post_fs", 1, false, true,
                             "dancer lasers and sparks (after the fog)", 2);
    floorLightPso_ = makePso(device_, lib, "quad_vs", "floorlight_fs", 1, false, false, "dancer floor light");
    fogPso_ = makePso(device_, lib, "quad_vs", "fog_fs", 1, false, true, "dancer fog", 2);
    smokePso_ = makePso(device_, lib, "quad_vs", "smoke_fs", 1, false, true, "dancer CO2 smoke", 2);
    beamSmokePso_ = makePso(device_, lib, "beam_vs", "beam_smoke_fs", 1, false, true,
                            "dancer ball beams in the CO2 smoke", 2);
    stageHalfPso_ = makePso(device_, lib, "quad_vs", "stagehalf_fs", 1, false, false, "dancer stage (half)");
    sheetPso_ = makePso(device_, lib, "quad_vs", "sheet_fs", 1, false, true, "dancer laser sheets", 2);
    rigPso_ = makePso(device_, lib, "quad_vs", "rig_fs", 1, false, true, "dancer lighting rig beams", 2);
    pyroOverPso_ = makePso(device_, lib, "quad_vs", "pyro_over_fs", 1, false, true, "dancer flame pyro", 2);
    {
        // The fire at half size: premultiplied (its light added, what it hides) and its distance times its light,
        // summed.
        MTL::Function* vs = loadFunction(lib, "pyro_vs");
        MTL::Function* fs = loadFunction(lib, "pyro_fs");
        MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
        d->setLabel(NS::String::string("dancer flame pyro (half)", NS::UTF8StringEncoding));
        d->setVertexFunction(vs);
        d->setFragmentFunction(fs);
        for (int k = 0; k < 2; ++k) {
            auto* ca = d->colorAttachments()->object(NS::UInteger(k));
            ca->setPixelFormat(k == 0 ? MTL::PixelFormatRGBA16Float : MTL::PixelFormatRG16Float);
            ca->setBlendingEnabled(true);
            ca->setRgbBlendOperation(MTL::BlendOperationAdd);
            ca->setAlphaBlendOperation(MTL::BlendOperationAdd);
            ca->setSourceRGBBlendFactor(MTL::BlendFactorOne);
            ca->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
            ca->setDestinationRGBBlendFactor(k == 0 ? MTL::BlendFactorOneMinusSourceAlpha : MTL::BlendFactorOne);
            ca->setDestinationAlphaBlendFactor(k == 0 ? MTL::BlendFactorOneMinusSourceAlpha : MTL::BlendFactorOne);
        }
        NS::Error* err = nullptr;
        pyroPso_ = device_->newRenderPipelineState(d, &err);
        d->release();
        vs->release();
        fs->release();
        if (!pyroPso_)
            throw std::runtime_error(std::string("pipeline 'dancer flame pyro' failed: ") +
                                     (err ? err->localizedDescription()->utf8String() : "?"));
    }
    {
        // The smoke puffs into their own half-size target (half floats, premultiplied, back to front).
        MTL::Function* vs = loadFunction(lib, "puff_vs");
        MTL::Function* fs = loadFunction(lib, "puff_fs");
        MTL::RenderPipelineDescriptor* d = MTL::RenderPipelineDescriptor::alloc()->init();
        d->setLabel(NS::String::string("dancer CO2 puffs", NS::UTF8StringEncoding));
        d->setVertexFunction(vs);
        d->setFragmentFunction(fs);
        for (int k = 0; k < 2; ++k) {
            // 0: the smoke (premultiplied); 1: its distance, weighted the same way.
            auto* ca = d->colorAttachments()->object(NS::UInteger(k));
            ca->setPixelFormat(k == 0 ? MTL::PixelFormatRGBA16Float : MTL::PixelFormatR16Float);
            ca->setBlendingEnabled(true);
            ca->setRgbBlendOperation(MTL::BlendOperationAdd);
            ca->setAlphaBlendOperation(MTL::BlendOperationAdd);
            ca->setSourceRGBBlendFactor(MTL::BlendFactorOne);
            ca->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
            ca->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
            ca->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        }
        NS::Error* err = nullptr;
        puffPso_ = device_->newRenderPipelineState(d, &err);
        d->release();
        vs->release();
        fs->release();
        if (!puffPso_)
            throw std::runtime_error(std::string("pipeline 'dancer CO2 puffs' failed: ") +
                                     (err ? err->localizedDescription()->utf8String() : "?"));
    }
    spotFacets_ = ballFacetCount(kSpotRows);
    lookFacets_ = ballFacetCount(kLookRows);
    lightPso_ = makePso(device_, lib, "quad_vs", "light_fs", 1, false, false, "dancer light");
    roomPso_ = makePso(device_, lib, "room_vs", "room_fs", msaa_, true, true, "dancer drone room", 3);
    pipPso_ = makePso(device_, lib, "pip_vs", "pip_fs", 1, false, true, "dancer drone picture", false,
                      MTL::ColorWriteMask(MTL::ColorWriteMaskRed | MTL::ColorWriteMaskGreen | MTL::ColorWriteMaskBlue));
    pipAlphaPso_ = makePso(device_, lib, "pip_vs", "pip_fs", 1, false, true, "dancer drone picture (Syphon alpha)",
                           false, MTL::ColorWriteMaskAlpha);
    // Color only: the frame's alpha is 1, or the tracked Syphon alpha (compositeAlphaPso_).
    compositePso_ = makePso(device_, lib, "quad_vs", "composite_fs", 1, false, true, "dancer composite", false,
                            MTL::ColorWriteMask(MTL::ColorWriteMaskRed | MTL::ColorWriteMaskGreen |
                                                MTL::ColorWriteMaskBlue));
    compositeAlphaPso_ = makePso(device_, lib, "quad_vs", "composite_alpha_fs", 1, false, true,
                                 "dancer composite (Syphon alpha)", false, MTL::ColorWriteMaskAlpha);
    lib->release();

    MTL::DepthStencilDescriptor* dd = MTL::DepthStencilDescriptor::alloc()->init();
    dd->setDepthCompareFunction(MTL::CompareFunctionLess);
    dd->setDepthWriteEnabled(true);
    depthWrite_ = device_->newDepthStencilState(dd);
    dd->setDepthCompareFunction(MTL::CompareFunctionAlways);
    depthFloor_ = device_->newDepthStencilState(dd);
    dd->setDepthCompareFunction(MTL::CompareFunctionLess);
    dd->setDepthWriteEnabled(false);
    depthTest_ = device_->newDepthStencilState(dd);
    dd->release();

    auto tex = [&](MTL::PixelFormat f, uint32_t w, uint32_t h, bool scratch, bool mips, const char* label) {
        MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(f, w, h, mips);
        if (scratch) {
            td->setUsage(MTL::TextureUsageRenderTarget);
            td->setStorageMode(memoryless ? MTL::StorageModeMemoryless : MTL::StorageModePrivate);
            if (msaa_ > 1) {
                td->setTextureType(MTL::TextureType2DMultisample);
                td->setSampleCount(NS::UInteger(msaa_));
            }
        } else {
            td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
            td->setStorageMode(MTL::StorageModePrivate);
        }
        MTL::Texture* t = makeTexture(device_, td);
        if (!t) throw std::runtime_error(std::string(label) + " allocation failed");
        t->setLabel(NS::String::string(label, NS::UTF8StringEncoding));
        return t;
    };
    target_ = tex(MTL::PixelFormatBGRA8Unorm, width_, height_, false, false, "dancer stage");
    if (msaa_ > 1) msaaColor_ = tex(MTL::PixelFormatBGRA8Unorm, width_, height_, true, false, "dancer MSAA color");
    opaque_ = tex(MTL::PixelFormatR8Unorm, width_, height_, false, false, "dancer opaque");
    if (msaa_ > 1) msaaOpaque_ = tex(MTL::PixelFormatR8Unorm, width_, height_, true, false, "dancer MSAA opaque");
    depth_ = tex(MTL::PixelFormatDepth32Float, width_, height_, true, false, "dancer depth");
    const uint32_t lw = 256, lh = std::max<uint32_t>(16, uint32_t(std::lround(256.0 * height_ / std::max(1u, width_))));
    light_ = tex(MTL::PixelFormatBGRA8Unorm, lw, lh, false, true, "dancer light");
    // The reflection at half size: cheap, and a little soft like a glossy floor.
    const uint32_t rw = std::max(1u, width_ / 2), rh = std::max(1u, height_ / 2);
    reflect_ = tex(MTL::PixelFormatBGRA8Unorm, rw, rh, false, false, "dancer reflection");
    {
        MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatDepth32Float, rw, rh,
                                                                                 false);
        td->setUsage(MTL::TextureUsageRenderTarget);
        td->setStorageMode(memoryless ? MTL::StorageModeMemoryless : MTL::StorageModePrivate);
        reflectDepth_ = makeTexture(device_, td);
        if (!reflectDepth_) throw std::runtime_error("dancer reflection depth allocation failed");
    }
    // The mirror ball and the fog.
    dist_ = tex(MTL::PixelFormatR16Float, width_, height_, false, false, "dancer distance");
    if (msaa_ > 1) msaaDist_ = tex(MTL::PixelFormatR16Float, width_, height_, true, false, "dancer MSAA distance");
    floorLight_ = tex(MTL::PixelFormatBGRA8Unorm, 128, 64, false, true, "dancer floor light");
    smoke_ = tex(MTL::PixelFormatRGBA16Float, (width_ + 1) / 2, (height_ + 1) / 2, false, false, "dancer CO2 smoke");
    smokeDepth_ = tex(MTL::PixelFormatR16Float, (width_ + 1) / 2, (height_ + 1) / 2, false, false,
                      "dancer CO2 smoke distance");
    stageHalf_[0] = tex(MTL::PixelFormatBGRA8Unorm, (width_ + 1) / 2, (height_ + 1) / 2, false, true,
                        "dancer stage (half, behind the smoke)");
    pyro_ = tex(MTL::PixelFormatRGBA16Float, (width_ + 1) / 2, (height_ + 1) / 2, false, true, "dancer flame pyro");
    pyroDepth_ = tex(MTL::PixelFormatRG16Float, (width_ + 1) / 2, (height_ + 1) / 2, false, false,
                     "dancer flame pyro distance");
    // The camera drone's view: a quarter of the frame's width, 16:9.
    droneW_ = std::max(64u, uint32_t(std::lround(double(width_) * 0.25)));
    droneH_ = std::max(36u, uint32_t(std::lround(double(droneW_) * 9.0 / 16.0)));
    droneTarget_ = tex(MTL::PixelFormatBGRA8Unorm, droneW_, droneH_, false, false, "dancer drone view");
    stageHalf_[1] = tex(MTL::PixelFormatBGRA8Unorm, (droneW_ + 1) / 2, (droneH_ + 1) / 2, false, true,
                        "dancer drone stage (half, behind the smoke)");
    droneOpaque_ = tex(MTL::PixelFormatR8Unorm, droneW_, droneH_, false, false, "dancer drone opaque");
    droneDepth_ = tex(MTL::PixelFormatDepth32Float, droneW_, droneH_, true, false, "dancer drone depth");
    droneDist_ = tex(MTL::PixelFormatR16Float, droneW_, droneH_, false, false, "dancer drone distance");
    {
        const uint32_t rw2 = std::max(1u, droneW_ / 2), rh2 = std::max(1u, droneH_ / 2);
        droneReflect_ = tex(MTL::PixelFormatBGRA8Unorm, rw2, rh2, false, false, "dancer drone reflection");
        MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatDepth32Float, rw2, rh2,
                                                                                 false);
        td->setUsage(MTL::TextureUsageRenderTarget);
        td->setStorageMode(memoryless ? MTL::StorageModeMemoryless : MTL::StorageModePrivate);
        droneReflectDepth_ = makeTexture(device_, td);
        if (!droneReflectDepth_) throw std::runtime_error("dancer drone reflection depth allocation failed");
    }
    if (msaa_ > 1) {
        droneMsaa_ = tex(MTL::PixelFormatBGRA8Unorm, droneW_, droneH_, true, false, "dancer drone MSAA color");
        droneMsaaOpaque_ = tex(MTL::PixelFormatR8Unorm, droneW_, droneH_, true, false, "dancer drone MSAA opaque");
        droneMsaaDist_ = tex(MTL::PixelFormatR16Float, droneW_, droneH_, true, false, "dancer drone MSAA distance");
    }
    // Swapped views: the drone's at the frame's size (its MSAA and depth memoryless where the GPU can), and the
    // finished frame's copy for the picture.
    droneFull_[0] = tex(MTL::PixelFormatBGRA8Unorm, width_, height_, false, false, "dancer drone full view");
    droneFull_[2] = tex(MTL::PixelFormatR8Unorm, width_, height_, false, false, "dancer drone full opaque");
    droneFull_[4] = tex(MTL::PixelFormatDepth32Float, width_, height_, true, false, "dancer drone full depth");
    droneFull_[5] = tex(MTL::PixelFormatR16Float, width_, height_, false, false, "dancer drone full distance");
    if (msaa_ > 1) {
        droneFull_[1] = tex(MTL::PixelFormatBGRA8Unorm, width_, height_, true, false, "dancer drone full MSAA color");
        droneFull_[3] = tex(MTL::PixelFormatR8Unorm, width_, height_, true, false, "dancer drone full MSAA opaque");
        droneFull_[6] = tex(MTL::PixelFormatR16Float, width_, height_, true, false, "dancer drone full MSAA distance");
    }
    frameCopy_ = tex(MTL::PixelFormatBGRA8Unorm, width_, height_, false, true, "dancer frame copy (swapped)");
    {
        constexpr int n = 32;
        MTL::TextureDescriptor* td = MTL::TextureDescriptor::alloc()->init();
        td->setTextureType(MTL::TextureType3D);
        td->setPixelFormat(MTL::PixelFormatR8Unorm);
        td->setWidth(n);
        td->setHeight(n);
        td->setDepth(n);
        td->setUsage(MTL::TextureUsageShaderRead);
        td->setStorageMode(MTL::StorageModeShared);
        noise_ = makeTexture(device_, td);
        td->release();
        if (!noise_) throw std::runtime_error("dancer noise allocation failed");
        const std::vector<std::uint8_t> v = noiseVolume(n);
        noise_->replaceRegion(MTL::Region(0, 0, 0, n, n, n), 0, 0, v.data(), n, n * n);
        noise_->setLabel(NS::String::string("dancer fog noise", NS::UTF8StringEncoding));
    }
    for (std::size_t i = 0; i < ring_.size(); ++i) {
        MTL::Buffer* b = makeBuffer(device_, NS::UInteger(engine::stagefx::kGridW * engine::stagefx::kGridH) * sizeof(float),
                                    MTL::ResourceStorageModeShared);
        if (!b) throw std::runtime_error("dancer fog grid allocation failed");
        std::memset(b->contents(), 0, b->length());
        gridRing_.push_back(b);
        MTL::Buffer* vb = makeBuffer(device_, NS::UInteger(8 + kVolX * kVolY * kVolZ) * sizeof(float),
                                     MTL::ResourceStorageModeShared);
        if (!vb) throw std::runtime_error("dancer smoke grid allocation failed");
        vb->setLabel(NS::String::string("dancer CO2 smoke grid", NS::UTF8StringEncoding));
        std::memset(vb->contents(), 0, vb->length());
        smokeVolRing_.push_back(vb);
        MTL::Buffer* hb = makeBuffer(device_, NS::UInteger(kSheets * engine::stagefx::kSheetShadowBins) * sizeof(float),
                                     MTL::ResourceStorageModeShared);
        if (!hb) throw std::runtime_error("dancer sheet shadow allocation failed");
        hb->setLabel(NS::String::string("dancer laser sheet shadows", NS::UTF8StringEncoding));
        sheetShadowRing_.push_back(hb);
        MTL::Buffer* rb = makeBuffer(device_, NS::UInteger(kRigBeams * engine::stagefx::kRigShadowRes *
                                                           engine::stagefx::kRigShadowRes) * sizeof(float),
                                     MTL::ResourceStorageModeShared);
        if (!rb) throw std::runtime_error("dancer rig shadow allocation failed");
        rb->setLabel(NS::String::string("dancer lighting rig shadows", NS::UTF8StringEncoding));
        rigShadowRing_.push_back(rb);
        MTL::Buffer* sb = makeBuffer(device_, NS::UInteger(kMaxStreaks) * 16 * sizeof(float), MTL::ResourceStorageModeShared);
        if (!sb) throw std::runtime_error("dancer streak allocation failed");
        sb->setLabel(NS::String::string("dancer lasers and sparks", NS::UTF8StringEncoding));
        streakRing_.push_back(sb);
        // The smoke puffs' instances: the stage camera's view, then the drone's.
        MTL::Buffer* pb = makeBuffer(device_, NS::UInteger(2 * engine::stagefx::kMaxPuffs) * 16 * sizeof(float),
                                     MTL::ResourceStorageModeShared);
        if (!pb) throw std::runtime_error("dancer CO2 puff allocation failed");
        pb->setLabel(NS::String::string("dancer CO2 puffs", NS::UTF8StringEncoding));
        puffRing_.push_back(pb);
    }
    puffOrder_.reserve(std::size_t(engine::stagefx::kMaxPuffs));
    // Snow: the layer (R16F heights, zero to start) and the flakes, a ring each.
    snowHalf_.assign(std::size_t(engine::snow::kW) * engine::snow::kH, 0);
    for (std::size_t i = 0; i < ring_.size(); ++i) {
        MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(
            MTL::PixelFormatR16Float, NS::UInteger(engine::snow::kW), NS::UInteger(engine::snow::kH), false);
        td->setUsage(MTL::TextureUsageShaderRead);
        td->setStorageMode(MTL::StorageModeShared);
        MTL::Texture* t = makeTexture(device_, td);
        if (!t) throw std::runtime_error("dancer snow layer allocation failed");
        t->setLabel(NS::String::string("dancer snow layer", NS::UTF8StringEncoding));
        t->replaceRegion(MTL::Region(0, 0, NS::UInteger(engine::snow::kW), NS::UInteger(engine::snow::kH)), 0,
                         snowHalf_.data(), NS::UInteger(engine::snow::kW) * 2);
        snowRing_.push_back(t);
        MTL::Buffer* fb = makeBuffer(device_, NS::UInteger(engine::snow::kMaxFlakesAll + engine::snow::kMaxDust + 64) * 8 * sizeof(float),
                                     MTL::ResourceStorageModeShared);
        if (!fb) throw std::runtime_error("dancer snowflake allocation failed");
        fb->setLabel(NS::String::string("dancer snowflakes", NS::UTF8StringEncoding));
        flakeRing_.push_back(fb);
    }
}

DancerPipeline::~DancerPipeline() {
    for (auto* b : ring_) b->release();
    for (auto* b : gridRing_) b->release();
    for (auto* b : smokeVolRing_) b->release();
    for (auto* b : sheetShadowRing_) b->release();
    for (auto* b : rigShadowRing_) b->release();
    for (auto* b : streakRing_) b->release();
    for (auto* b : puffRing_) b->release();
    for (auto* b : flakeRing_) b->release();
    for (auto* t : snowRing_) t->release();
    for (auto* t : {target_, msaaColor_, opaque_, msaaOpaque_, depth_, light_, reflect_, reflectDepth_, dist_, msaaDist_,
                    floorLight_, noise_, smoke_, smokeDepth_, pyro_, pyroDepth_, stageHalf_[0], stageHalf_[1], droneTarget_, droneMsaa_, droneOpaque_, droneMsaaOpaque_, droneDepth_, droneDist_,
                    droneMsaaDist_, frameCopy_, droneReflect_, droneReflectDepth_})
        if (t) t->release();
    for (auto* t : droneFull_)
        if (t) t->release();
    for (auto* p : {lightPso_, floorPso_, snowSurfPso_, bodyPso_, reflectPso_, outlinePso_, compositePso_, compositeAlphaPso_, wallPso_,
                    beamPso_, glintPso_, floorLightPso_, fogPso_, smokePso_, puffPso_, streakPso_, streakPostPso_,
                    sheetPso_, pyroPso_, pyroOverPso_, stageHalfPso_, beamSmokePso_, rigPso_, roomPso_, pipPso_,
                    pipAlphaPso_, flakePso_, flatPso_, flatReflectPso_})
        if (p) p->release();
    for (auto* t : flatAtlas_)
        if (t) t->release();
    if (depthTest_) depthTest_->release();
    if (depthWrite_) depthWrite_->release();
    if (depthFloor_) depthFloor_->release();
    if (mesh_) mesh_->release();
    if (meshIdx_) meshIdx_->release();
    if (tube_) tube_->release();
    if (tubeIdx_) tubeIdx_->release();
    device_->release();
}

void DancerPipeline::setFlatAtlas(int slot, int width, int height, const std::uint8_t* rgba) {
    if (slot < 0 || slot > 255) return;
    if (int(flatAtlas_.size()) <= slot) flatAtlas_.resize(std::size_t(slot) + 1, nullptr);
    MTL::Texture*& t = flatAtlas_[std::size_t(slot)];
    if (t) t->release();
    t = nullptr;
    if (!rgba || width <= 0 || height <= 0 || width > 16384 || height > 16384) return;
    // A few mip levels (a box filter of the premultiplied pixels): the cards are drawn smaller than the cutouts.
    const int levels = std::max(1, std::min(4, int(std::floor(std::log2(double(std::min(width, height))))) + 1));
    MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatRGBA8Unorm, NS::UInteger(width),
                                                                             NS::UInteger(height), true);
    td->setMipmapLevelCount(NS::UInteger(levels));
    td->setUsage(MTL::TextureUsageShaderRead);
    td->setStorageMode(MTL::StorageModeShared);
    t = makeTexture(device_, td);
    if (!t) return;
    t->setLabel(NS::String::string("dancer toon flat atlas", NS::UTF8StringEncoding));
    std::vector<std::uint8_t> cur(std::size_t(width) * std::size_t(height) * 4);
    for (std::size_t i = 0; i < cur.size(); i += 4) {
        const unsigned a = rgba[i + 3];
        cur[i] = std::uint8_t((rgba[i] * a + 127) / 255);
        cur[i + 1] = std::uint8_t((rgba[i + 1] * a + 127) / 255);
        cur[i + 2] = std::uint8_t((rgba[i + 2] * a + 127) / 255);
        cur[i + 3] = std::uint8_t(a);
    }
    int w = width, h = height;
    for (int l = 0; l < levels; ++l) {
        t->replaceRegion(MTL::Region(0, 0, NS::UInteger(w), NS::UInteger(h)), NS::UInteger(l), cur.data(), NS::UInteger(w) * 4);
        if (l + 1 == levels) break;
        const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
        std::vector<std::uint8_t> next(std::size_t(nw) * std::size_t(nh) * 4);
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x)
                for (int c = 0; c < 4; ++c) {
                    const int x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1);
                    const int y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
                    const unsigned sum = cur[(std::size_t(y0) * w + x0) * 4 + c] + cur[(std::size_t(y0) * w + x1) * 4 + c] +
                                         cur[(std::size_t(y1) * w + x0) * 4 + c] + cur[(std::size_t(y1) * w + x1) * 4 + c];
                    next[(std::size_t(y) * nw + x) * 4 + c] = std::uint8_t((sum + 2) / 4);
                }
        cur.swap(next);
        w = nw;
        h = nh;
    }
}

void DancerPipeline::clearFlatAtlases() {
    for (auto* t : flatAtlas_)
        if (t) t->release();
    flatAtlas_.clear();
}

bool DancerPipeline::encode(MTL::CommandBuffer* cmd, MTL::Texture* output, const DancerStage& st, bool trackAlpha) {
    lastParts_ = 0;
    lastDistance_ = false;
    lastDroneView_ = false;
    lastDroneSwap_ = false;
    lastFlats_ = 0;
    if (st.bodyCount <= 0 && st.floor <= 0.001f && st.props.empty() && st.drone.empty() && !st.fx.any() &&
        st.snowSprites.empty() && st.flats.empty())
        return false;

    // ---- instances
    MTL::Buffer* buf = ring_[ringNext_];
    MTL::Buffer* gridBuf = gridRing_[ringNext_];
    MTL::Buffer* volBuf = smokeVolRing_[ringNext_];
    MTL::Buffer* shadowBuf = sheetShadowRing_[ringNext_];
    MTL::Buffer* rigShadowBuf = rigShadowRing_[ringNext_];
    MTL::Buffer* streakBuf = streakRing_[ringNext_];
    MTL::Buffer* puffBuf = puffRing_[ringNext_];
    MTL::Texture* snowTex = snowRing_[ringNext_];
    MTL::Buffer* flakeBuf = flakeRing_[ringNext_];
    ringNext_ = (ringNext_ + 1) % ring_.size();
    Inst* inst = static_cast<Inst*>(buf->contents());
    int n = 0;
    StageU U{};
    int shadows = 0;
    auto addShadow = [&](engine::dance::V3 p, float r, float s) {
        if (shadows >= kMaxShadows) return;
        U.shadows[shadows][0] = p.x;
        U.shadows[shadows][1] = p.z;
        U.shadows[shadows][2] = r;
        U.shadows[shadows][3] = s;
        ++shadows;
    };
    bool anyBent = false;
    for (int b = 0; b < st.bodyCount && b < int(st.bodies.size()); ++b) {
        const auto& body = st.bodies[std::size_t(b)];
        if (body.parts.empty()) continue;  // not built this step (size 0): the rest is whoever had the slot before
        for (const auto& p : body.parts) {
            if (n >= maxParts_) break;
            if (p.bent) {
                anyBent = true;
                continue;
            }
            engine::packDancerPart(p, body, reinterpret_cast<float*>(&inst[n++]));
        }
        // The body's blob: smaller while the dancer pops in (its head lower); in floor work as big as the body (a
        // body lying down has its head low too), and one more under the head while it is near the floor.
        const float scale = std::max(std::max(0.0f, body.headCenter.y) / 0.82f, body.ground * body.size);
        addShadow(body.rootFloor, 0.24f * std::min(1.0f, scale), 0.75f);
        for (const auto& ft : body.feet) addShadow(ft, 0.1f, 0.7f * std::clamp(1.0f - (ft.y - 0.05f) / 0.3f, 0.0f, 1.0f));
        if (body.ground > 0.01f)
            addShadow(body.headCenter, 0.16f * std::min(1.0f, body.size),
                      0.7f * body.ground * std::clamp(1.0f - body.headCenter.y / (0.5f * std::max(body.size, 0.05f)), 0.0f, 1.0f));
    }
    // The party's props (engine/Party): confetti and balloons, drawn like body parts (no face).
    {
        static const engine::dance::BodyOut kNoBody{};
        for (const auto& p : st.props) {
            if (n >= maxParts_) break;
            engine::packDancerPart(p, kNoBody, reinterpret_cast<float*>(&inst[n++]));
        }
    }
    // The lighting rig's truss and fixtures (engine/StageRig): drawn like props (no shadows of their own).
    {
        static const engine::dance::BodyOut kNoBody{};
        for (const auto& p : st.fx.rigParts) {
            if (n >= maxParts_) break;
            engine::packDancerPart(p, kNoBody, reinterpret_cast<float*>(&inst[n++]));
        }
    }
    // The camera drone (engine/Drone): after the rest, so its own view can leave it out (it would fill the lens).
    const int droneFirst = n;
    {
        static const engine::dance::BodyOut kNoBody{};
        for (const auto& p : st.drone) {
            if (n >= maxParts_) break;
            engine::packDancerPart(p, kNoBody, reinterpret_cast<float*>(&inst[n++]));
        }
    }
    // The guests' hearts and the balloons (Visualizer::stepGuestHearts, stepParty): a soft blob each, after the dancers'.
    for (const auto& h : st.extraShadows) addShadow({h[0], 0.0f, h[1]}, h[2], h[3]);
    // Long hair that bends: after the rest, drawn with the tube mesh (bentFirst .. n).
    const int bentFirst = n;
    if (anyBent)
        for (int b = 0; b < st.bodyCount && b < int(st.bodies.size()); ++b) {
            const auto& body = st.bodies[std::size_t(b)];
            for (const auto& p : body.parts)
                if (p.bent && n < maxParts_) engine::packDancerPart(p, body, reinterpret_cast<float*>(&inst[n++]));
        }
    lastParts_ = n;
    // Draws the bodies' parts (the encoder's buffers set: the mesh at vertex 0, the instances at vertex 1 and
    // fragment 0): capsules, then bent tubes. withDrone false: all but the drone's parts (its own view).
    auto drawParts = [&](MTL::RenderCommandEncoder* enc, bool withDrone = true) {
        const int capsules = withDrone ? bentFirst : droneFirst;
        if (capsules > 0)
            enc->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(meshIndices_), MTL::IndexTypeUInt16,
                                       meshIdx_, NS::UInteger(0), NS::UInteger(capsules));
        if (n > bentFirst) {
            const NS::UInteger off = NS::UInteger(bentFirst) * sizeof(Inst);
            enc->setVertexBuffer(tube_, 0, 0);
            enc->setVertexBufferOffset(off, 1);
            enc->setFragmentBufferOffset(off, 0);
            enc->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(tubeIndices_), MTL::IndexTypeUInt16,
                                       tubeIdx_, NS::UInteger(0), NS::UInteger(n - bentFirst));
            enc->setVertexBuffer(mesh_, 0, 0);
            enc->setVertexBufferOffset(0, 1);
            enc->setFragmentBufferOffset(0, 0);
        }
    };

    std::memcpy(U.viewProj, st.cam.viewProj.m, sizeof(U.viewProj));
    put3(U.eye, st.cam.eye, st.cam.proj11);
    U.viewport[0] = float(width_);
    U.viewport[1] = float(height_);
    U.viewport[2] = st.outline * float(height_) / 1080.0f;
    U.viewport[3] = std::clamp(st.lighting, 0.0f, 1.0f);
    U.floorP[0] = std::clamp(st.floor, 0.0f, 1.0f);
    U.floorP[1] = std::clamp(st.shadows, 0.0f, 1.0f);
    U.floorP[2] = float(std::fmod(st.beat, 4096.0));
    U.floorP[3] = 0;
    U.vibe[0] = float(st.vibe);
    U.vibe[1] = float(st.vibeFrom);
    U.vibe[2] = std::clamp(st.vibeFade, 0.0f, 1.0f);
    U.vibe[3] = std::clamp(st.floorLights, 0.0f, 1.0f);
    U.vibe2[0] = st.vibeSeed;
    U.vibe2[1] = st.vibeFromSeed;
    U.misc[0] = st.pulse;
    U.misc[1] = float(shadows);
    const engine::dance::V3 hz = engine::projectStage(st.cam, {0, 0, -6.0f});
    U.misc[2] = std::isfinite(hz.y) ? hz.y : 0.5f;
    U.misc[3] = float(st.cam.halfWidth);
    U.floor2[1] = -2.0f;  // the wall of visuals: the floor stops at it, on a tile line (tiles .5; the crowd's back row
                          // stands at -1.45 at most)
    U.floor2[2] = std::clamp(st.reflection, 0.0f, 1.0f);
    if (!invert4(U.viewProj, U.invViewProj)) std::memset(U.invViewProj, 0, sizeof(U.invViewProj));
    std::memcpy(U.frameViewProj, st.cam.viewProj.m, sizeof(U.frameViewProj));
    U.view[0] = 0;
    U.view[1] = st.cam.eye.z;
    U.view[2] = st.droneCam.roomHalfWidth;
    U.view[3] = st.droneCam.roomTop;
    U.room[0] = st.droneCam.roomFront;
    U.room[1] = st.vipX1;
    U.room[2] = st.vipZ0;
    U.room[3] = std::clamp(st.vipShown, 0.0f, 1.0f);
    // Snow (engine/Snow): the layer into this frame's texture; the flakes into this frame's buffer.
    constexpr std::size_t kSnowCells = std::size_t(engine::snow::kW) * engine::snow::kH;
    if (st.snowShow > 0.0f && st.snowField.size() == kSnowCells && st.snowArea[1] > st.snowArea[0] &&
        st.snowArea[3] > st.snowArea[2]) {
        for (std::size_t k = 0; k < kSnowCells; ++k) snowHalf_[k] = engine::snow::toHalf(st.snowField[k]);
        snowTex->replaceRegion(MTL::Region(0, 0, NS::UInteger(engine::snow::kW), NS::UInteger(engine::snow::kH)), 0,
                               snowHalf_.data(), NS::UInteger(engine::snow::kW) * 2);
        U.snowA[0] = std::clamp(st.snowShow, 0.0f, 1.0f);
        U.snowA[1] = st.snowTime;
        U.snowA[2] = std::max(st.snowDeep, 0.0f);
        U.snowA[3] = st.snowDeep > 0.0f ? 1.0f : 0.0f;
        for (int k = 0; k < 4; ++k) U.snowG[k] = st.snowArea[std::size_t(k)];
    }
    const int flakes = std::min<int>(int(st.snowSprites.size() / 8), engine::snow::kMaxFlakesAll + engine::snow::kMaxDust + 64);
    if (flakes > 0) std::memcpy(flakeBuf->contents(), st.snowSprites.data(), std::size_t(flakes) * 8 * sizeof(float));

    // The mirror ball and the fog (engine/StageFx).
    const StageFxView& fx = st.fx;
    const bool ball = fx.ball();
    const bool fog = fx.fog();
    // The laser sheets (SheetsU in the MSL): drawn per pixel after the stage (and the fog and smoke), so they need the
    // distance target too.
    const bool sheets = !fx.sheets.empty();
    struct {
        float n[4];
        float s[kSheets * 5][4];
    } sheetsU{};
    if (sheets) {
        int sn = 0;
        for (const auto& sh : fx.sheets) {
            if (sn >= kSheets) break;
            float(*q)[4] = sheetsU.s + 5 * sn;
            put3(q[0], sh.o, std::max(sh.thick, 0.002f));
            put3(q[1], engine::dance::normalize(sh.n), float(std::cos(std::clamp(double(sh.half), 0.01, 1.5))));
            put3(q[2], engine::dance::normalize(sh.mid), std::max(sh.reach, 0.1f));
            put3(q[3], {sh.color.r * sh.bright, sh.color.g * sh.bright, sh.color.b * sh.bright}, 0.0f);
            q[4][0] = sh.blades;
            q[4][1] = sh.duty;
            q[4][2] = sh.phase;
            ++sn;
        }
        sheetsU.n[0] = float(sn);
        // Their shadows: the dancers (live this frame) and the props (balloons, the mirror ball) their planes cut.
        float* bins = static_cast<float*>(shadowBuf->contents());
        constexpr int nb = engine::stagefx::kSheetShadowBins;
        std::fill(bins, bins + kSheets * nb, engine::stagefx::kSheetOpen);
        for (int k = 0; k < sn; ++k) {
            const auto& sh = fx.sheets[std::size_t(k)];
            for (int b = 0; b < st.bodyCount && b < int(st.bodies.size()); ++b) {
                const auto& parts = st.bodies[std::size_t(b)].parts;
                engine::stagefx::sheetShadow(sh, parts.data(), parts.size(), bins + k * nb);
            }
            engine::stagefx::sheetShadow(sh, st.props.data(), st.props.size(), bins + k * nb);
        }
        sheetsU.n[1] = 1.0f;  // (shadows present)
    }
    // The lighting rig's beams (RigU in the MSL): their cones and their shadow maps (the dancers live this frame and
    // the props: balloons, the mirror ball; confetti is too small).
    struct {
        float n[4];
        float b[kRigBeams * 4][4];
    } rigU{};
    const bool rig = !fx.rigBeams.empty();
    if (rig) {
        int rn = 0;
        float* bins = static_cast<float*>(rigShadowBuf->contents());
        constexpr int nb = engine::stagefx::kRigShadowRes * engine::stagefx::kRigShadowRes;
        std::fill(bins, bins + kRigBeams * nb, engine::stagefx::kSheetOpen);
        for (const auto& b : fx.rigBeams) {
            if (rn >= kRigBeams) break;
            const engine::dance::V3 d = engine::dance::normalize(b.dir, {0, -1, 0});
            const float half = std::clamp(b.half, 0.005f, 0.6f);
            float(*q)[4] = rigU.b + 4 * rn;
            put3(q[0], b.o, std::cos(half));
            put3(q[1], d, std::tan(half));
            put3(q[2], {b.color.r * b.level, b.color.g * b.level, b.color.b * b.level}, std::max(b.reach, 0.5f));
            const engine::dance::V3 e1 = engine::stagefx::rigShadowAxis(d);
            put3(q[3], e1, 0.0f);
            engine::stagefx::RigBeam beam = b;
            beam.dir = d;
            beam.half = half;
            for (int k = 0; k < st.bodyCount && k < int(st.bodies.size()); ++k) {
                const auto& parts = st.bodies[std::size_t(k)].parts;
                engine::stagefx::rigShadow(beam, e1, parts.data(), parts.size(), bins + rn * nb);
            }
            engine::stagefx::rigShadow(beam, e1, st.props.data(), st.props.size(), bins + rn * nb);
            // (The camera drone too: it shadows the beams like the dancers and balloons.)
            engine::stagefx::rigShadow(beam, e1, st.drone.data(), st.drone.size(), bins + rn * nb);
            ++rn;
        }
        rigU.n[0] = float(rn);
        rigU.n[1] = 1.0f;  // (shadows present)
        rigU.n[2] = kRigHazeLevel * std::max(0.0f, fx.rigHaze);
        rigU.n[3] = std::fmod(fx.puffTime, 1000.0f);  // (the smoke's clock: its swirls in the beams)
    }
    const bool pyro = !fx.flames.empty();
    const bool keepDist = fog || sheets || pyro || rig || keepDistance_;
    if (ball) {
        put3(U.ballP, fx.ballCenter, fx.ballRadius);
        put3(U.ballX, fx.ballX, 0);
        put3(U.ballY, fx.ballY, 0);
        put3(U.ballZ, fx.ballZ, 0);
        // The pin spots: upper left and upper right, in front.
        put3(U.ballL[0], engine::dance::normalize({-0.72f, 0.55f, 0.55f}), std::max(0.0f, fx.ballLight[0]));
        put3(U.ballL[1], engine::dance::normalize({0.78f, 0.5f, 0.5f}), std::max(0.0f, fx.ballLight[1]));
        for (int k = 0; k < 2; ++k) {
            // A colored spot about as bright as a white one (pure red or blue carries much less light), at most 2.2x.
            const auto& c = fx.ballColor[k];
            const float lum = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
            const float boost = std::clamp(0.75f / std::max(lum, 1e-3f), 1.0f, 2.2f);
            U.ballC[k][0] = c.r * boost;
            U.ballC[k][1] = c.g * boost;
            U.ballC[k][2] = c.b * boost;
            U.ballC[k][3] = std::clamp(fx.ballVisuals[k], 0.0f, 1.0f);
        }
    }
    U.ballK[0] = kSpotAngle;
    U.ballK[1] = float(kSpotRows);
    U.ballK[2] = kHaze;
    U.ballK[3] = kBallSmoke * std::max(0.0f, fx.ballSmoke);
    U.ballW[0] = kWallSpots;
    U.ballW[1] = float(kLookRows);
    U.ballW[2] = kBeams;
    U.ballW[3] = kGlints;
    if (fog) {
        U.fogA[0] = std::clamp(fx.fogCover, 0.0f, 1.0f);
        U.fogA[1] = std::clamp(fx.fogDensity, 0.0f, 1.0f);
        U.fogA[3] = float(std::fmod(double(fx.fogTime), 3600.0));
    }
    U.fogB[0] = kFogTop;
    {
        const int nl = std::min<int>(int(fx.lights.size()), kMaxLights);
        for (int i = 0; i < nl; ++i) {
            const auto& l = fx.lights[std::size_t(i)];
            put3(U.lights[i], l.p, l.level);
            put3(U.lightsC[i], {l.color.r, l.color.g, l.color.b}, l.falloff);
        }
        U.lightsN[0] = float(nl);
    }
    int streaks = 0;
    {
        float* d = static_cast<float*>(streakBuf->contents());
        for (const auto& s : fx.streaks) {
            if (streaks >= kMaxStreaks) break;
            float* o = d + std::size_t(streaks) * 16;
            put3(o, s.a, s.widthA);
            put3(o + 4, s.b, s.widthB);
            o[8] = s.color.r;
            o[9] = s.color.g;
            o[10] = s.color.b;
            o[11] = s.bright;
            o[12] = float(int(s.kind));
            o[13] = s.fadeEnd ? 1.0f : 0.0f;
            o[14] = o[15] = 0.0f;
            ++streaks;
        }
    }
    const std::size_t cells = std::size_t(engine::stagefx::kGridW * engine::stagefx::kGridH);
    if (fog && fx.grid.size() == cells && fx.gridX1 > fx.gridX0 && fx.gridZ1 > fx.gridZ0) {
        std::memcpy(gridBuf->contents(), fx.grid.data(), cells * sizeof(float));
        U.fogB[2] = 1;
        U.fogG[0] = fx.gridX0;
        U.fogG[1] = fx.gridX1;
        U.fogG[2] = fx.gridZ0;
        U.fogG[3] = fx.gridZ1;
    } else {
        // (the floor light still needs an area)
        U.fogG[0] = -float(st.cam.halfWidth) * 1.6f;
        U.fogG[1] = float(st.cam.halfWidth) * 1.6f;
        U.fogG[2] = U.floor2[1];
        U.fogG[3] = 2.0f;
    }

    // ---- 1. light texture from the finished frame
    {
        MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
        auto* att = pass->colorAttachments()->object(0);
        att->setTexture(light_);
        att->setLoadAction(MTL::LoadActionDontCare);
        att->setStoreAction(MTL::StoreActionStore);
        MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
        enc->setLabel(NS::String::string("dancer light", NS::UTF8StringEncoding));
        enc->setRenderPipelineState(lightPso_);
        enc->setFragmentTexture(output, 0);
        const float texel[2] = {1.0f / float(light_->width()), 1.0f / float(light_->height())};
        enc->setFragmentBytes(texel, sizeof(texel), 0);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        enc->endEncoding();
        MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
        blit->generateMipmaps(light_);
        blit->endEncoding();
    }

    // Flat toon dancers (engine/ToonFlats): a card each, its atlas bound (mirrorY -1: under the floor, the reflection).
    struct FlatU {
        float feet[4], size[4], uv[4], misc[4], face[4];
    };
    // The cards always face the stage camera: in the drone's view too (Peter 2026-12-19: "draw the toons in the drone
    // camera too. It's fine if they appear flat and disappear from the side"), so they are flat cutouts from there.
    const float faceEye[4] = {U.eye[0], U.eye[1], U.eye[2], 0.0f};
    auto drawFlats = [&](MTL::RenderCommandEncoder* enc, const StageU& U, float mirrorY) {
        int drawn = 0;
        enc->setCullMode(MTL::CullModeNone);
        enc->setVertexBytes(&U, sizeof(U), 2);
        enc->setFragmentBytes(&U, sizeof(U), 1);
        enc->setVertexBytes(&mirrorY, sizeof mirrorY, 4);
        enc->setVertexTexture(light_, 0);
        for (const auto& f : st.flats) {
            if (f.clip < 0 || f.clip >= int(flatAtlas_.size()) || !flatAtlas_[std::size_t(f.clip)] || f.alpha <= 0.001f)
                continue;
            FlatU fu{{f.feet.x, f.feet.y, f.feet.z, f.alpha},
                     {f.width, f.height, f.anchorX, f.anchorY},
                     {f.uv[0], f.uv[1], f.uv[2], f.uv[3]},
                     {f.mirror ? 1.0f : 0.0f, st.flatLight, msaa_ > 1 ? 0.02f : 0.5f, 0.0f},
                     {faceEye[0], faceEye[1], faceEye[2], 0.0f}};
            enc->setVertexBytes(&fu, sizeof fu, 3);
            enc->setFragmentBytes(&fu, sizeof fu, 3);
            enc->setFragmentTexture(flatAtlas_[std::size_t(f.clip)], 0);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4));
            ++drawn;
        }
        return drawn;
    };
    // ---- 1b. the dancers' reflection (opaque, nearest surface only), for the floor to blend in. A view's: the stage
    // camera's here, the drone's in 2c (DancerStage::droneReflections; withDrone false: not its own parts).
    auto reflectPass = [&](MTL::Texture* rtex, MTL::Texture* rdepth, const StageU& U, bool withDrone) {
        MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
        auto* att = pass->colorAttachments()->object(0);
        att->setTexture(rtex);
        att->setLoadAction(MTL::LoadActionClear);
        att->setClearColor(MTL::ClearColor(0, 0, 0, 0));
        att->setStoreAction(MTL::StoreActionStore);
        auto* da = pass->depthAttachment();
        da->setTexture(rdepth);
        da->setLoadAction(MTL::LoadActionClear);
        da->setClearDepth(1.0);
        da->setStoreAction(MTL::StoreActionDontCare);
        MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
        enc->setLabel(NS::String::string("dancer reflection", NS::UTF8StringEncoding));
        enc->setFrontFacingWinding(MTL::WindingCounterClockwise);
        enc->setRenderPipelineState(reflectPso_);
        enc->setDepthStencilState(depthWrite_);
        enc->setCullMode(MTL::CullModeNone);
        enc->setVertexBuffer(mesh_, 0, 0);
        enc->setVertexBuffer(buf, 0, 1);
        enc->setVertexBytes(&U, sizeof(U), 2);
        enc->setFragmentBuffer(buf, 0, 0);
        enc->setFragmentBytes(&U, sizeof(U), 1);
        enc->setFragmentBytes(&rigU, sizeof(rigU), 3);
        enc->setFragmentBuffer(rigShadowBuf, 0, 4);
        enc->setFragmentTexture(light_, 0);
        if (n > 0) drawParts(enc, withDrone);
        if (!st.flats.empty()) {
            enc->setRenderPipelineState(flatReflectPso_);
            drawFlats(enc, U, -1.0f);
        }
        enc->endEncoding();
    };
    const bool reflections = U.floor2[2] > 0.001f && U.floorP[0] > 0.001f && (n > 0 || !st.flats.empty());
    if (reflections) {
        reflectPass(reflect_, reflectDepth_, U, true);
    } else {
        U.floor2[2] = 0;  // floor_fs: no reflection to blend
    }

    // ---- 2. stage (a view: the stage camera's into the frame-size targets, or the drone's into its own)
    struct ViewTargets {
        MTL::Texture *color, *msaaColor, *opaque, *msaaOpaque, *depth, *dist, *msaaDist;
    };
    auto stagePass = [&](const ViewTargets& T, const StageU& U, bool droneView, MTL::Texture* refl) {
        MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
        auto* att = pass->colorAttachments()->object(0);
        att->setLoadAction(MTL::LoadActionClear);
        att->setClearColor(MTL::ClearColor(0, 0, 0, 0));
        if (msaa_ > 1) {
            att->setTexture(T.msaaColor);
            att->setResolveTexture(T.color);
            att->setStoreAction(MTL::StoreActionMultisampleResolve);
        } else {
            att->setTexture(T.color);
            att->setStoreAction(MTL::StoreActionStore);
        }
        auto* oa = pass->colorAttachments()->object(1);
        oa->setLoadAction(MTL::LoadActionClear);
        oa->setClearColor(MTL::ClearColor(0, 0, 0, 0));
        if (msaa_ > 1) {
            oa->setTexture(T.msaaOpaque);
            oa->setResolveTexture(T.opaque);
            oa->setStoreAction(MTL::StoreActionMultisampleResolve);
        } else {
            oa->setTexture(T.opaque);
            oa->setStoreAction(MTL::StoreActionStore);
        }
        // Each pixel's distance from the eye, kept for the fog.
        auto* xa = pass->colorAttachments()->object(2);
        xa->setLoadAction(MTL::LoadActionClear);
        xa->setClearColor(MTL::ClearColor(60.0, 0, 0, 0));  // kFarDist
        if (msaa_ > 1) {
            xa->setTexture(T.msaaDist);
            if (keepDist) {
                xa->setResolveTexture(T.dist);
                xa->setStoreAction(MTL::StoreActionMultisampleResolve);
            } else {
                xa->setStoreAction(MTL::StoreActionDontCare);
            }
        } else {
            xa->setTexture(T.dist);
            xa->setStoreAction(keepDist ? MTL::StoreActionStore : MTL::StoreActionDontCare);
        }
        auto* da = pass->depthAttachment();
        da->setTexture(T.depth);
        da->setLoadAction(MTL::LoadActionClear);
        da->setClearDepth(1.0);
        da->setStoreAction(MTL::StoreActionDontCare);
        MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
        enc->setLabel(NS::String::string(droneView ? "dancers (drone view)" : "dancers", NS::UTF8StringEncoding));
        enc->setFrontFacingWinding(MTL::WindingCounterClockwise);
        // From the drone: the room round the stage first (opaque, behind everything).
        if (droneView) {
            enc->setRenderPipelineState(roomPso_);
            enc->setDepthStencilState(depthWrite_);
            enc->setCullMode(MTL::CullModeNone);
            enc->setVertexBytes(&U, sizeof(U), 2);
            enc->setFragmentBytes(&U, sizeof(U), 1);
            enc->setFragmentTexture(light_, 0);
            enc->setFragmentTexture(output, 1);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(6), NS::UInteger(6));
        }
        // Floor and shadows (no depth: everything else stands on it).
        if (shadows > 0 || U.floorP[0] > 0.001f) {
            enc->setRenderPipelineState(floorPso_);
            enc->setDepthStencilState(depthFloor_);
            enc->setCullMode(MTL::CullModeNone);
            enc->setVertexBytes(&U, sizeof(U), 2);
            enc->setFragmentBytes(&U, sizeof(U), 1);
            enc->setFragmentBytes(&rigU, sizeof(rigU), 3);
            enc->setFragmentBuffer(rigShadowBuf, 0, 4);
            enc->setFragmentTexture(light_, 0);
            enc->setFragmentTexture(output, 1);
            enc->setFragmentTexture(refl, 2);
            enc->setFragmentTexture(snowTex, 3);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(6));
            // Deep snow: its surface over the floor (the floor left it the snow's area), with depth.
            if (U.snowA[3] > 0.0f) {
                enc->setRenderPipelineState(snowSurfPso_);
                enc->setDepthStencilState(depthWrite_);
                enc->setVertexTexture(snowTex, 0);
                enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0),
                                    NS::UInteger(std::size_t(engine::snow::kW / 2) * (engine::snow::kH / 2) * 6));
            }
        }
        if (n > 0) {
            enc->setDepthStencilState(depthWrite_);
            enc->setVertexBuffer(mesh_, 0, 0);
            enc->setVertexBuffer(buf, 0, 1);
            enc->setVertexBytes(&U, sizeof(U), 2);
            enc->setFragmentBuffer(buf, 0, 0);
            enc->setFragmentBytes(&U, sizeof(U), 1);
            enc->setFragmentBytes(&rigU, sizeof(rigU), 3);
            enc->setFragmentBuffer(rigShadowBuf, 0, 4);
            enc->setFragmentTexture(light_, 0);
            // Bodies: hair shells and the skirt are two-sided (their cut-open insides show), the rest culled.
            enc->setRenderPipelineState(bodyPso_);
            enc->setCullMode(MTL::CullModeNone);
            drawParts(enc, !droneView);
            if (U.viewport[2] > 0.01f) {
                enc->setRenderPipelineState(outlinePso_);
                enc->setCullMode(MTL::CullModeFront);
                drawParts(enc, !droneView);
            }
        }
        // Flat toon dancers: depth written, so the 3D dancers and they hide each other where they should. (In the
        // drone's view too, still facing the stage camera: flat from there, gone edge on.)
        if (!st.flats.empty()) {
            enc->setDepthStencilState(depthWrite_);
            enc->setRenderPipelineState(flatPso_);
            const int drawn = drawFlats(enc, U, 1.0f);
            if (!droneView) lastFlats_ = drawn;
        }
        // Snowflakes and kicked-up snow (engine/Snow): behind and in front of the dancers by their depth.
        if (flakes > 0) {
            enc->setDepthStencilState(depthTest_);
            enc->setCullMode(MTL::CullModeNone);
            enc->setVertexBytes(&U, sizeof(U), 2);
            enc->setVertexBuffer(flakeBuf, 0, 3);
            enc->setVertexTexture(light_, 0);
            enc->setRenderPipelineState(flakePso_);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4), NS::UInteger(flakes));
        }
        // The mirror ball's light: its spots on the wall of visuals, its beams in the haze, stars on its mirrors.
        const bool ballLit = ball && (U.ballL[0][3] > 0.0f || U.ballL[1][3] > 0.0f);
        if (ballLit || rig) {
            // The spots on the wall of visuals: the ball's, the rig's beams landing there.
            enc->setDepthStencilState(depthTest_);
            enc->setCullMode(MTL::CullModeNone);
            enc->setVertexBytes(&U, sizeof(U), 2);
            enc->setFragmentBytes(&U, sizeof(U), 1);
            enc->setFragmentBytes(&rigU, sizeof(rigU), 3);
            enc->setFragmentBuffer(rigShadowBuf, 0, 4);
            enc->setFragmentTexture(light_, 0);
            enc->setRenderPipelineState(wallPso_);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(6));
        }
        if (ballLit) {
            enc->setDepthStencilState(depthTest_);
            enc->setCullMode(MTL::CullModeNone);
            enc->setVertexBytes(&U, sizeof(U), 2);
            enc->setFragmentBytes(&U, sizeof(U), 1);
            enc->setVertexTexture(light_, 0);
            enc->setFragmentTexture(light_, 0);
            enc->setFragmentTexture(noise_, 1);
            enc->setFragmentBuffer(gridBuf, 0, 2);
            const int facets = spotFacets_;
            enc->setVertexBytes(&facets, sizeof facets, 3);
            enc->setRenderPipelineState(beamPso_);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4),
                                NS::UInteger(2 * facets + 2));
            enc->setRenderPipelineState(glintPso_);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4),
                                NS::UInteger(lookFacets_));
        }
        // Lasers, sparks and glow dots, added (with the fog: after it, below).
        if (streaks > 0 && !fog) {
            enc->setDepthStencilState(depthTest_);
            enc->setCullMode(MTL::CullModeNone);
            enc->setVertexBytes(&U, sizeof(U), 2);
            enc->setVertexBuffer(streakBuf, 0, 3);
            enc->setFragmentBytes(&U, sizeof(U), 1);
            enc->setFragmentBuffer(gridBuf, 0, 2);
            enc->setFragmentTexture(noise_, 1);
            enc->setRenderPipelineState(streakPso_);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4), NS::UInteger(streaks));
        }
        enc->endEncoding();
    };
    stagePass({target_, msaaColor_, opaque_, msaaOpaque_, depth_, dist_, msaaDist_}, U, false, reflect_);
    lastDistance_ = keepDist;

    // ---- 2b. low fog and CO2: the floor's light from above (once), then the fog marched per pixel and laid over
    // the stage
    if (fog) {
        {
            MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
            auto* att = pass->colorAttachments()->object(0);
            att->setTexture(floorLight_);
            att->setLoadAction(MTL::LoadActionDontCare);
            att->setStoreAction(MTL::StoreActionStore);
            MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
            enc->setLabel(NS::String::string("dancer floor light", NS::UTF8StringEncoding));
            enc->setRenderPipelineState(floorLightPso_);
            enc->setFragmentBytes(&U, sizeof(U), 0);
            enc->setFragmentTexture(light_, 0);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            enc->endEncoding();
            MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
            blit->generateMipmaps(floorLight_);
            blit->endEncoding();
        }
    }
    // ---- 2b'. the CO2 smoke puffs: sorted back to front from this view's eye, drawn at half size
    // into smoke_ (laid over the stage by the fog pass). `first`: where this view's instances go in the frame's buffer.
    const bool puffs = !fx.puffs.empty();
    // The mirror ball's beams through it (lit spots, smoke about): its density splatted on the coarse grid, each puff
    // a soft ball as thick as it shows (its opacity over its width).
    const bool ballSmoke = puffs && ball && (fx.ballLight[0] > 0.0f || fx.ballLight[1] > 0.0f) && U.ballK[3] > 0.0f;
    if (ballSmoke) {
        float* v = static_cast<float*>(volBuf->contents());
        const float x0 = -float(st.cam.halfWidth) * 2.0f, y0 = 0.0f, z0 = U.floor2[1];
        v[0] = x0;
        v[1] = y0;
        v[2] = z0;
        v[3] = 1.0f / kVolCell;
        v[4] = float(kVolX);
        v[5] = float(kVolY);
        v[6] = float(kVolZ);
        v[7] = 0.0f;
        float* g = v + 8;
        std::fill(g, g + kVolX * kVolY * kVolZ, 0.0f);
        for (const auto& p : fx.puffs) {
            const float r = std::max(p.r, 0.05f);
            const float rho = engine::stagefx::puffOpacity(p) / (2.0f * r);
            if (rho < 1e-3f) continue;
            const float cx = (p.p.x - x0) / kVolCell - 0.5f, cy = (p.p.y - y0) / kVolCell - 0.5f,
                        cz = (p.p.z - z0) / kVolCell - 0.5f, rc = r / kVolCell;
            const int ax = std::max(0, int(std::ceil(cx - rc))), bx = std::min(kVolX - 1, int(std::floor(cx + rc)));
            const int ay = std::max(0, int(std::ceil(cy - rc))), by = std::min(kVolY - 1, int(std::floor(cy + rc)));
            const int az = std::max(0, int(std::ceil(cz - rc))), bz = std::min(kVolZ - 1, int(std::floor(cz + rc)));
            const float inv = 1.0f / (rc * rc);
            for (int z = az; z <= bz; ++z)
                for (int y = ay; y <= by; ++y) {
                    float* row = g + (z * kVolY + y) * kVolX;
                    const float dyz = ((float(y) - cy) * (float(y) - cy) + (float(z) - cz) * (float(z) - cz)) * inv;
                    if (dyz >= 1.0f) continue;
                    for (int x = ax; x <= bx; ++x) {
                        const float d2 = dyz + (float(x) - cx) * (float(x) - cx) * inv;
                        if (d2 < 1.0f) row[x] += rho * (1.0f - d2) * (1.0f - d2);
                    }
                }
        }
    }
    // The lasers lighting it (SmokeLasers in the MSL).
    struct {
        float n[4];
        float seg[kSmokeLasers * 4][4];
    } smokeLasers{};
    if (puffs) {
        int ln = 0;
        for (const auto& s : fx.streaks) {
            if (s.kind != engine::stagefx::Streak::Laser || ln >= kSmokeLasers) continue;
            put3(smokeLasers.seg[4 * ln], s.a, kLaserGlowWidth);
            put3(smokeLasers.seg[4 * ln + 1], s.b, s.fadeEnd ? 1.0f : 0.0f);
            const engine::dance::V3 c{s.color.r * s.bright, s.color.g * s.bright, s.color.b * s.bright};
            put3(smokeLasers.seg[4 * ln + 2], c, 0.0f);
            ++ln;
        }
        smokeLasers.n[0] = float(ln);
    }
    auto smokePass = [&](const ViewTargets& T, StageU& V, uint32_t vw, uint32_t vh, int first) {
        const engine::dance::V3 E{V.eye[0], V.eye[1], V.eye[2]};
        puffOrder_.clear();
        for (std::size_t i = 0; i < fx.puffs.size() && puffOrder_.size() < std::size_t(engine::stagefx::kMaxPuffs); ++i) {
            const auto& p = fx.puffs[i];
            const engine::dance::V3 d = p.p - E;
            puffOrder_.emplace_back(-(d.x * d.x + d.y * d.y + d.z * d.z), int(i));
        }
        std::sort(puffOrder_.begin(), puffOrder_.end());
        float* o = static_cast<float*>(puffBuf->contents()) + std::size_t(first) * 16;
        const float clock = std::fmod(fx.puffTime, 1000.0f);
        for (const auto& [key, i] : puffOrder_) {
            (void)key;
            const auto& p = fx.puffs[std::size_t(i)];
            put3(o, p.p, p.r);
            o[4] = engine::stagefx::puffOpacity(p);
            o[5] = o[6] = 0.0f;
            o[7] = std::min(p.age, 3000.0f);
            put3(o + 8, p.v, p.cold);
            put3(o + 12, p.tex, clock);
            o += 16;
        }
        const uint32_t hw = std::max(1u, (vw + 1) / 2), hh = std::max(1u, (vh + 1) / 2);
        // What it sees behind it: the stage at half size, mipmapped (the drone's small view has its own).
        MTL::Texture* half = T.color == droneTarget_ ? stageHalf_[1] : stageHalf_[0];
        {
            MTL::RenderPassDescriptor* hp = MTL::RenderPassDescriptor::renderPassDescriptor();
            auto* ha = hp->colorAttachments()->object(0);
            ha->setTexture(half);
            ha->setLoadAction(MTL::LoadActionDontCare);
            ha->setStoreAction(MTL::StoreActionStore);
            MTL::RenderCommandEncoder* he = makeRenderEncoder(cmd, hp);
            he->setLabel(NS::String::string("dancer stage (half, behind the smoke)", NS::UTF8StringEncoding));
            he->setRenderPipelineState(stageHalfPso_);
            he->setFragmentTexture(T.color, 0);
            he->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            he->endEncoding();
            MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
            blit->generateMipmaps(half);
            blit->endEncoding();
        }
        V.smoke[0] = float(vw) / float(hw);
        V.smoke[1] = float(vh) / float(hh);
        V.smoke[2] = float(hw) / float(smoke_->width());
        V.smoke[3] = float(hh) / float(smoke_->height());
        StageU H = V;
        H.viewport[0] = float(hw);
        H.viewport[1] = float(hh);
        MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
        auto* att = pass->colorAttachments()->object(0);
        att->setTexture(smoke_);
        att->setLoadAction(MTL::LoadActionClear);
        att->setClearColor(MTL::ClearColor(0, 0, 0, 0));
        att->setStoreAction(MTL::StoreActionStore);
        auto* da = pass->colorAttachments()->object(1);
        da->setTexture(smokeDepth_);
        da->setLoadAction(MTL::LoadActionClear);
        da->setClearColor(MTL::ClearColor(0, 0, 0, 0));
        da->setStoreAction(MTL::StoreActionStore);
        MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
        enc->setLabel(NS::String::string("dancer CO2 puffs", NS::UTF8StringEncoding));
        enc->setViewport(MTL::Viewport{0.0, 0.0, double(hw), double(hh), 0.0, 1.0});
        enc->setRenderPipelineState(puffPso_);
        enc->setVertexBytes(&H, sizeof(H), 2);
        enc->setVertexBuffer(puffBuf, NS::UInteger(first) * 16 * sizeof(float), 3);
        // Where the beams lie in this view's smoke target (pixels; the part in front of the eye).
        for (int k = 0; k < int(smokeLasers.n[0]); ++k) {
            const engine::dance::V3 a{smokeLasers.seg[4 * k][0], smokeLasers.seg[4 * k][1], smokeLasers.seg[4 * k][2]};
            const engine::dance::V3 b{smokeLasers.seg[4 * k + 1][0], smokeLasers.seg[4 * k + 1][1],
                                      smokeLasers.seg[4 * k + 1][2]};
            auto clip = [&](engine::dance::V3 w, float c[4]) {
                for (int i = 0; i < 4; ++i)
                    c[i] = H.viewProj[i] * w.x + H.viewProj[4 + i] * w.y + H.viewProj[8 + i] * w.z + H.viewProj[12 + i];
            };
            float ca[4], cb[4];
            clip(a, ca);
            clip(b, cb);
            constexpr float kNear = 0.05f;
            float* e = smokeLasers.seg[4 * k + 3];
            if (ca[3] < kNear && cb[3] < kNear) {
                e[0] = e[1] = e[2] = e[3] = -1e6f;  // all behind the eye
                continue;
            }
            auto toNear = [&](float* p, const float* q) {
                const float t = (kNear - p[3]) / (q[3] - p[3]);
                for (int i = 0; i < 4; ++i) p[i] += (q[i] - p[i]) * t;
            };
            if (ca[3] < kNear) toNear(ca, cb);
            if (cb[3] < kNear) toNear(cb, ca);
            auto px = [&](const float* c, float* o) {
                o[0] = (c[0] / c[3] * 0.5f + 0.5f) * H.viewport[0];
                o[1] = (0.5f - c[1] / c[3] * 0.5f) * H.viewport[1];
            };
            px(ca, e);
            px(cb, e + 2);
        }
        enc->setVertexBytes(&smokeLasers, sizeof(smokeLasers), 4);
        enc->setFragmentBytes(&smokeLasers, sizeof(smokeLasers), 2);
        enc->setVertexBytes(&sheetsU, sizeof(sheetsU), 5);
        enc->setFragmentBytes(&sheetsU, sizeof(sheetsU), 3);
        enc->setFragmentBuffer(shadowBuf, 0, 4);
        enc->setVertexBytes(&rigU, sizeof(rigU), 6);
        enc->setFragmentBytes(&rigU, sizeof(rigU), 5);
        enc->setFragmentBuffer(rigShadowBuf, 0, 6);
        enc->setVertexTexture(light_, 0);
        enc->setVertexTexture(floorLight_, 1);
        enc->setFragmentBytes(&H, sizeof(H), 1);
        enc->setFragmentTexture(T.dist, 0);
        enc->setFragmentTexture(noise_, 1);
        enc->setFragmentTexture(light_, 2);
        enc->setFragmentTexture(half, 3);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4),
                            NS::UInteger(puffOrder_.size()));
        enc->endEncoding();
    };
    // ---- 2b''. flame pyro: each shot marched at half size into pyro_ (back to front from this view's eye, within a
    // rectangle round its box), laid over the stage by the fog pass.
    struct {
        float n[4];
        float v[4];
        float f[kFlames * 3][4];
    } pyroU{};
    auto pyroPass = [&](const ViewTargets& T, const StageU& V, uint32_t vw, uint32_t vh) {
        const engine::dance::V3 E{V.eye[0], V.eye[1], V.eye[2]};
        flameOrder_.clear();
        for (std::size_t i = 0; i < fx.flames.size(); ++i) {
            const auto& f = fx.flames[i];
            const engine::dance::V3 d = f.base + f.axis * (0.5f * f.height) - E;
            flameOrder_.emplace_back(-(d.x * d.x + d.y * d.y + d.z * d.z), int(i));
        }
        std::sort(flameOrder_.begin(), flameOrder_.end());
        // (More than kFlames: the nearest kFlames.)
        const int skip = std::max(0, int(flameOrder_.size()) - kFlames);
        int fn = 0;
        for (int i = skip; i < int(flameOrder_.size()); ++i) {
            const auto& f = fx.flames[std::size_t(flameOrder_[std::size_t(i)].second)];
            put3(pyroU.f[3 * fn], f.base, f.age);
            put3(pyroU.f[3 * fn + 1], engine::dance::normalize(f.axis), f.open);
            put3(pyroU.f[3 * fn + 2], {f.height, f.power, f.seed}, 0.0f);
            ++fn;
        }
        const uint32_t hw = std::max(1u, (vw + 1) / 2), hh = std::max(1u, (vh + 1) / 2);
        pyroU.n[0] = float(fn);
        pyroU.v[0] = float(vw) / float(hw);
        pyroU.v[1] = float(vh) / float(hh);
        pyroU.v[2] = float(hw) / float(pyro_->width());
        pyroU.v[3] = float(hh) / float(pyro_->height());
        StageU H = V;
        H.viewport[0] = float(hw);
        H.viewport[1] = float(hh);
        MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
        auto* att = pass->colorAttachments()->object(0);
        att->setTexture(pyro_);
        att->setLoadAction(MTL::LoadActionClear);
        att->setClearColor(MTL::ClearColor(0, 0, 0, 0));
        att->setStoreAction(MTL::StoreActionStore);
        auto* da = pass->colorAttachments()->object(1);
        da->setTexture(pyroDepth_);
        da->setLoadAction(MTL::LoadActionClear);
        da->setClearColor(MTL::ClearColor(0, 0, 0, 0));
        da->setStoreAction(MTL::StoreActionStore);
        MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
        enc->setLabel(NS::String::string("dancer flame pyro (half)", NS::UTF8StringEncoding));
        enc->setViewport(MTL::Viewport{0.0, 0.0, double(hw), double(hh), 0.0, 1.0});
        enc->setRenderPipelineState(pyroPso_);
        enc->setVertexBytes(&H, sizeof(H), 2);
        enc->setVertexBytes(&pyroU, sizeof(pyroU), 3);
        enc->setFragmentBytes(&H, sizeof(H), 1);
        enc->setFragmentBytes(&pyroU, sizeof(pyroU), 2);
        enc->setFragmentTexture(T.dist, 0);
        enc->setFragmentTexture(noise_, 1);
        if (fn > 0)
            enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4),
                                NS::UInteger(fn));
        enc->endEncoding();
        // (Its mip levels: the fire's glow, pyro_over_fs.)
        MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
        blit->generateMipmaps(pyro_);
        blit->endEncoding();
    };
    auto fogPass = [&](const ViewTargets& T, const StageU& U, bool smoked) {
        {
            MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
            auto* c0 = pass->colorAttachments()->object(0);
            c0->setTexture(T.color);
            c0->setLoadAction(MTL::LoadActionLoad);
            c0->setStoreAction(MTL::StoreActionStore);
            auto* c1 = pass->colorAttachments()->object(1);
            c1->setTexture(T.opaque);
            c1->setLoadAction(MTL::LoadActionLoad);
            c1->setStoreAction(MTL::StoreActionStore);
            MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
            enc->setLabel(NS::String::string("dancer fog", NS::UTF8StringEncoding));
            if (smoked) {
                // The CO2 smoke first, the low fog over it (the lower layer, glowing over the smoke's foot: drawn
                // under it, the smoke, which now hides what it covers, hid the fog's glow; Peter 2026-12-01).
                enc->setRenderPipelineState(smokePso_);
                enc->setFragmentBytes(&U, sizeof(U), 0);
                enc->setFragmentTexture(smoke_, 0);
                enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            }
            if (fx.fogMarch()) {
                enc->setRenderPipelineState(fogPso_);
                enc->setFragmentBytes(&U, sizeof(U), 0);
                enc->setFragmentBuffer(gridBuf, 0, 1);
                enc->setFragmentTexture(T.dist, 0);
                enc->setFragmentTexture(light_, 1);
                enc->setFragmentTexture(floorLight_, 2);
                enc->setFragmentTexture(noise_, 3);
                enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            }
            if (pyro) {
                // The fire, over the smoke and the fog (hidden by the smoke in front of it).
                enc->setRenderPipelineState(pyroOverPso_);
                enc->setFragmentBytes(&U, sizeof(U), 0);
                enc->setFragmentBytes(&pyroU, sizeof(pyroU), 1);
                enc->setFragmentTexture(pyro_, 0);
                enc->setFragmentTexture(pyroDepth_, 1);
                enc->setFragmentTexture(T.dist, 2);
                enc->setFragmentTexture(smoke_, 3);  // (read only with the smoke: U.smoke)
                enc->setFragmentTexture(smokeDepth_, 4);
                enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            }
            if (streaks > 0 && fog) {
                // Lasers, sparks and glow dots over the fog (without it they were drawn in the stage pass).
                enc->setRenderPipelineState(streakPostPso_);
                enc->setVertexBytes(&U, sizeof(U), 2);
                enc->setVertexBuffer(streakBuf, 0, 3);
                enc->setFragmentBytes(&U, sizeof(U), 1);
                enc->setFragmentBuffer(gridBuf, 0, 2);
                enc->setFragmentTexture(noise_, 1);
                enc->setFragmentTexture(T.dist, 2);
                enc->setFragmentTexture(smoke_, 3);  // (read only with the smoke: U.smoke)
                enc->setFragmentTexture(smokeDepth_, 4);
                enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4),
                                    NS::UInteger(streaks));
            }
            if (ballSmoke && smoked) {
                // The mirror ball's beams through the smoke: each again, lit by the smoke where it passes.
                const int facets = spotFacets_;
                enc->setRenderPipelineState(beamSmokePso_);
                enc->setVertexBytes(&U, sizeof(U), 2);
                enc->setVertexBytes(&facets, sizeof facets, 3);
                enc->setVertexTexture(light_, 0);
                enc->setFragmentBytes(&U, sizeof(U), 1);
                enc->setFragmentBuffer(volBuf, 0, 2);
                enc->setFragmentTexture(noise_, 1);
                enc->setFragmentTexture(T.dist, 2);
                enc->setFragmentTexture(smoke_, 3);
                enc->setFragmentTexture(smokeDepth_, 4);
                enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4),
                                    NS::UInteger(2 * facets + 2));
            }
            if (sheets) {
                // The laser sheets: in the haze and the fog, on what they cut, hidden by smoke in front.
                enc->setRenderPipelineState(sheetPso_);
                enc->setFragmentBytes(&U, sizeof(U), 0);
                enc->setFragmentBytes(&sheetsU, sizeof(sheetsU), 1);
                enc->setFragmentBuffer(gridBuf, 0, 2);
                enc->setFragmentBuffer(shadowBuf, 0, 3);
                enc->setFragmentTexture(T.dist, 0);
                enc->setFragmentTexture(noise_, 1);
                enc->setFragmentTexture(smoke_, 2);  // (read only with the smoke: U.smoke)
                enc->setFragmentTexture(smokeDepth_, 3);
                enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            }
            if (rig) {
                // The lighting rig's beams: in the haze, the low fog and the smoke, hidden by smoke in front.
                enc->setRenderPipelineState(rigPso_);
                enc->setFragmentBytes(&U, sizeof(U), 0);
                enc->setFragmentBytes(&rigU, sizeof(rigU), 1);
                enc->setFragmentBuffer(gridBuf, 0, 2);
                enc->setFragmentBuffer(rigShadowBuf, 0, 3);
                enc->setFragmentTexture(T.dist, 0);
                enc->setFragmentTexture(noise_, 1);
                enc->setFragmentTexture(smoke_, 2);  // (read only with the smoke: U.smoke)
                enc->setFragmentTexture(smokeDepth_, 3);
                enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            }
            enc->endEncoding();
        }
    };
    if (fog || sheets || pyro || rig) {
        const ViewTargets T{target_, msaaColor_, opaque_, msaaOpaque_, depth_, dist_, msaaDist_};
        if (puffs) smokePass(T, U, width_, height_, 0);
        if (pyro) pyroPass(T, U, width_, height_);
        fogPass(T, U, puffs);
    }


    // ---- 2c. the camera drone's view (its picture in picture, composited after the stage, below): the same stage
    // from its camera into its own small targets, the room round it first; no reflections of the dancers (the floor
    // still mirrors the wall of visuals), the drone itself left out. Drawn before the composite: `output` is still the
    // visuals alone, the wall of visuals the room shows.
    const DancerStage::DroneCam& dc = st.droneCam;
    const bool pending = dc.feed > 0.001f && droneTarget_ != nullptr;
    if (pending) {
        // Swapped (DancerStage::droneSwap): at the frame's size, into its own full-size targets (it becomes the frame
        // in encodeDronePicture).
        const bool swap = st.droneSwap && droneFull_[0] && frameCopy_;
        const uint32_t vw = swap ? width_ : droneW_, vh = swap ? height_ : droneH_;
        const ViewTargets T = swap ? ViewTargets{droneFull_[0], droneFull_[1], droneFull_[2], droneFull_[3], droneFull_[4],
                                                 droneFull_[5], droneFull_[6]}
                                   : ViewTargets{droneTarget_, droneMsaa_, droneOpaque_, droneMsaaOpaque_, droneDepth_,
                                                 droneDist_, droneMsaaDist_};
        StageU D = U;
        const engine::Mat4 vp = droneViewProj(dc, double(vw) / double(vh), D.eye);
        std::memcpy(D.viewProj, vp.m, sizeof(D.viewProj));
        if (!invert4(D.viewProj, D.invViewProj)) std::memset(D.invViewProj, 0, sizeof(D.invViewProj));
        D.viewport[0] = float(vw);
        D.viewport[1] = float(vh);
        // (a bit bolder in the small picture)
        D.viewport[2] = st.outline * float(vh) / 1080.0f * (swap ? 1.0f : 1.6f);
        D.view[0] = 1;
        // The dancers' reflections in its view too (DancerStage::droneReflections, on: Peter 2026-12-06,
        // about +.07 ms GPU in the picture in picture, +.13 swapped): at half its view's size (swapped: the stage camera's, which is done with by now).
        MTL::Texture* drefl = swap ? reflect_ : droneReflect_;
        MTL::Texture* dreflDepth = swap ? reflectDepth_ : droneReflectDepth_;
        if (st.droneReflections && reflections && drefl && dreflDepth) {
            reflectPass(drefl, dreflDepth, D, false);
        } else {
            D.floor2[2] = 0;  // no reflections of the dancers
        }
        stagePass(T, D, true, drefl ? drefl : reflect_);
        if (fog || sheets || pyro || rig) {
            if (puffs) smokePass(T, D, vw, vh, engine::stagefx::kMaxPuffs);
            if (pyro) pyroPass(T, D, vw, vh);
            fogPass(T, D, puffs);
        }
        // What goes over its view (the guests' soap hearts), before it goes into the picture.
        if (st.droneOverlay) st.droneOverlay(cmd, T.color, keepDist ? T.dist : nullptr);
        lastDroneView_ = true;
        lastDroneSwap_ = swap;
    }

    // ---- 3. composite over the frame
    {
        MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
        auto* att = pass->colorAttachments()->object(0);
        att->setTexture(output);
        att->setLoadAction(MTL::LoadActionLoad);
        att->setStoreAction(MTL::StoreActionStore);
        MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
        enc->setLabel(NS::String::string("dancer composite", NS::UTF8StringEncoding));
        const float opacity = std::clamp(st.opacity, 0.0f, 1.0f);
        enc->setRenderPipelineState(compositePso_);
        enc->setFragmentTexture(target_, 0);
        enc->setFragmentBytes(&opacity, sizeof opacity, 0);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        if (trackAlpha) {
            enc->setRenderPipelineState(compositeAlphaPso_);
            enc->setFragmentTexture(opaque_, 0);
            enc->setFragmentBytes(&opacity, sizeof opacity, 0);
            enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        }
        enc->endEncoding();
    }
    if (pending && !st.dronePictureLater) encodeDroneComposite(cmd, output, st, trackAlpha);
    return true;
}

std::array<float, 4> DancerPipeline::pipRect() const {
    // A quarter of the frame's width, 16:9, in the bottom right corner a little in from the edges.
    const float margin = 0.03f * float(height_);
    const float w = float(width_) * 0.25f, h = w * 9.0f / 16.0f;
    const float x1 = float(width_) - margin, y1 = float(height_) - margin;
    return {x1 - w, y1 - h, x1, y1};
}

void DancerPipeline::encodeDronePicture(MTL::CommandBuffer* cmd, MTL::Texture* output, const DancerStage& st,
                                        bool trackAlpha) {
    if (!lastDroneView_) return;
    if (!lastDroneSwap_) {
        encodeDroneComposite(cmd, output, st, trackAlpha);
        return;
    }
    // Swapped: the finished frame copied (mipmapped: it is drawn at a quarter of its size), the drone's view copied in
    // as the frame, the copy into the picture.
    MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
    blit->copyFromTexture(output, 0, 0, frameCopy_, 0, 0, 1, 1);
    blit->generateMipmaps(frameCopy_);
    blit->copyFromTexture(droneFull_[0], 0, 0, output, 0, 0, 1, 1);
    blit->endEncoding();
    // The drone's viewfinder marks (corners, REC) over the frame, which is its view now; then the picture over them
    // (its corner covers the frame's bottom right mark).
    encodeDroneComposite(cmd, output, st, false, nullptr, true);
    encodeDroneComposite(cmd, output, st, trackAlpha, frameCopy_);
}

void DancerPipeline::encodeDroneComposite(MTL::CommandBuffer* cmd, MTL::Texture* output, const DancerStage& st,
                                          bool trackAlpha, MTL::Texture* picture, bool marks) {
    struct PipU {
        float rect[4], p[4], q[4];
    } P{};
    const auto r = marks ? std::array<float, 4>{0.0f, 0.0f, float(width_), float(height_)} : pipRect();
    std::copy(r.begin(), r.end(), P.rect);
    const DancerStage::DroneCam& dc = st.droneCam;
    P.p[0] = std::clamp(dc.feed, 0.0f, 1.0f);
    P.p[1] = float(std::fmod(dc.time, 3600.0));
    P.p[2] = dc.rec ? 1.0f : 0.0f;
    P.q[3] = marks ? 2.0f : picture ? 1.0f : 0.0f;
    P.p[3] = std::clamp(st.opacity, 0.0f, 1.0f);
    P.q[0] = float(height_) / 1080.0f * (marks ? 2.0f : 1.0f);  // (the frame's marks twice the picture's size)
    P.q[1] = float(width_);
    P.q[2] = float(height_);
    MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    auto* att = pass->colorAttachments()->object(0);
    att->setTexture(output);
    att->setLoadAction(MTL::LoadActionLoad);
    att->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* enc = makeRenderEncoder(cmd, pass);
    enc->setLabel(NS::String::string("dancer drone picture", NS::UTF8StringEncoding));
    enc->setVertexBytes(&P, sizeof P, 0);
    enc->setFragmentBytes(&P, sizeof P, 0);
    enc->setFragmentTexture(picture ? picture : droneTarget_, 0);
    enc->setRenderPipelineState(pipPso_);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4));
    if (trackAlpha) {
        enc->setRenderPipelineState(pipAlphaPso_);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4));
    }
    enc->endEncoding();
}

bool projectDroneView(const DancerStage::DroneCam& c, double aspect, engine::dance::V3 p, double& u, double& v,
                      double& heightsPerUnit) {
    // As droneViewProj (below): right = forward x up, up' = right x forward.
    using engine::dance::V3;
    const V3 f = engine::dance::normalize(c.forward, {0, 0, -1});
    const V3 s = engine::dance::normalize(engine::dance::cross(f, c.up), {1, 0, 0});
    const V3 up = engine::dance::cross(s, f);
    const V3 rel = p - c.eye;
    const double z = engine::dance::dot(rel, f);
    if (!(z > 0.03)) return false;
    const double half = std::tan(std::clamp(double(c.fovY), 20.0, 100.0) * 3.14159265358979 / 360.0);
    u = 0.5 + 0.5 * engine::dance::dot(rel, s) / (z * half * aspect);
    v = 0.5 - 0.5 * engine::dance::dot(rel, up) / (z * half);
    heightsPerUnit = 1.0 / (2.0 * z * half);
    return std::isfinite(u) && std::isfinite(v);
}

}  // namespace reforce::render
