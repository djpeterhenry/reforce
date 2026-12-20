// reforce extension: snow on the dance floor (engine/Snow.hpp).
#include "engine/Snow.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace reforce::engine::snow {

using dance::BodyOut;
using dance::BodyPart;
using dance::V3;

namespace {

constexpr float kPi = 3.14159265f;

std::uint64_t mix64(std::uint64_t z) {
    z += 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Snow that slumps: a step between neighbors steeper than this (height per cell width) slides down.
constexpr float kRepose = 1.4f;
// A part reaches into the snow when its lowest point is under the layer's top plus this.
constexpr float kReach = 0.004f;
// The ring round a part the snow it moves goes to (stage units, at a dancer's usual size).
constexpr float kRing = 0.035f;
// Of the snow moved, how much ends in the ring (the rest packed down).
constexpr float kKeep = 0.85f;

}  // namespace

std::uint16_t toHalf(float f) {
#if defined(__aarch64__)
    const __fp16 hf = __fp16(f);  // (the hardware's conversion, round to nearest even)
    std::uint16_t out;
    std::memcpy(&out, &hf, 2);
    return out;
#else
    std::uint32_t x;
    std::memcpy(&x, &f, 4);
    const std::uint32_t sign = (x >> 16) & 0x8000u;
    int e = int((x >> 23) & 0xffu) - 127 + 15;
    std::uint32_t m = x & 0x7fffffu;
    if (e <= 0) {
        if (e < -10) return std::uint16_t(sign);
        m |= 0x800000u;
        const int shift = 14 - e;
        std::uint32_t hm = m >> shift;
        if ((m >> (shift - 1)) & 1u) ++hm;  // round
        return std::uint16_t(sign | hm);
    }
    if (e >= 31) return std::uint16_t(sign | 0x7c00u);
    std::uint32_t h = sign | (std::uint32_t(e) << 10) | (m >> 13);
    if (m & 0x1000u) ++h;  // round (a carry into the exponent is right)
    return std::uint16_t(h);
#endif
}

Snow::Snow(std::uint64_t seed) : rng_(mix64(seed ^ 0x736e6f77ull)) {
    h_.assign(std::size_t(kW) * kH, 0.0f);
    capField_.assign(std::size_t(kW) * kH, kDepth);
    scratch_.assign(std::size_t(kW) * kH, 0.0f);
    packed_.assign(std::size_t(kW) * kH, 0.0f);
    flakes_.reserve(kMaxFlakesAll + kMaxDust + 64);
    for (auto& w : windWave_) {
        const float a = 2.0f * kPi * rand01();
        w[0] = std::cos(a);
        w[1] = std::sin(a);
        w[2] = 2.0f * kPi / (0.9f + 1.8f * rand01());  // eddies about a dancer across
        w[3] = (rand01() < 0.5f ? -1.0f : 1.0f) * (0.2f + 0.5f * rand01());
        w[4] = 2.0f * kPi * rand01();
    }
}

float Snow::rand01() {
    rng_ = mix64(rng_);
    return float(double(rng_ >> 11) * (1.0 / 9007199254740992.0));
}

void Snow::set(bool on) { on_ = on; }

void Snow::clear() { clearT_ = 2.2f; }

void Snow::gust(float strength) {
    gust_ = std::clamp(std::max(gust_, strength), 0.0f, 2.0f);
    gustAge_ = 0;
    gustDir_ = rand01() < 0.5f ? -1.0f : 1.0f;
}

float Snow::neededHalfWidth(const party::Stage& st) {
    // As wide as the disco floor is drawn (opaque out to 1.3 x the half width and gone by 1.55: floor_fs) with the
    // camera pulled back all the way for a crowd: one size from the start (Peter 2026-12-19, rather than growing with
    // the camera).
    return std::max(1.0f, std::max(st.floorHalfWidth, st.floorHalfWidthMax) / 1.3f * 1.56f);
}

void Snow::layout(const party::Stage& st) {
    // The whole floor as it is drawn (Peter 2026-12-19: the camera pulled back for a crowd showed floor past the snow;
    // "also consider the stage as seen by the drone"): side to side as wide as the floor gets (neededHalfWidth: the
    // camera pulled back all the way; grown, the snow lying kept, only if the frame's shape changes to a wider one:
    // step), from the wall of visuals to where the floor has faded out in front (floor_fs: from 1.2 to 2.5; the drone
    // sees that far, past the frame's bottom edge).
    const float hx = neededHalfWidth(st);
    x0_ = -hx;
    x1_ = hx;
    z0_ = st.wallZ;
    z1_ = std::max(kFloorFadeZ, z0_ + 1.0f);
    cw_ = (x1_ - x0_) / float(kW);
    ch_ = (z1_ - z0_) / float(kH);
    if (!laidOut_)  // (the drifts' swell: once, so it stays where it was when the area grows)
        for (auto& p : ph_) {
            const float a = 2.0f * kPi * rand01();
            p[0] = std::cos(a) * (1.3f + 1.6f * rand01());
            p[1] = std::sin(a) * (1.3f + 1.6f * rand01());
            p[2] = 2.0f * kPi * rand01();
        }
    const auto& ph = ph_;
    // How deep it gets (drifts): a slow swell across the floor, deeper against the wall of visuals and towards the
    // sides (where nobody walks it flat anyway).
    for (int j = 0; j < kH; ++j)
        for (int i = 0; i < kW; ++i) {
            const float x = x0_ + (float(i) + 0.5f) * cw_, z = z0_ + (float(j) + 0.5f) * ch_;
            float n = 0.0f;
            for (const auto& p : ph) n += std::sin(p[0] * x + p[1] * z + p[2]);  // (-4 .. 4)
            const float wall = 1.0f - smooth(0.0f, 0.45f, z - z0_);
            const float side = smooth(0.75f, 1.05f, std::fabs(x) / std::max(st.halfWidthAt(z), 0.5f));
            capField_[std::size_t(j) * kW + std::size_t(i)] = kDepth * (0.92f + 0.045f * n + 0.45f * wall + 0.2f * side);
        }
    // Deep: drifts banked high against the wall of visuals (deepest in its corners, at the sides), across the floor
    // low swells and wind ripples (sastrugi: ridges across the wind, a hand apart, wandering). Not from rng_ (a
    // dusting stays exactly as it was).
    capDeep_.assign(std::size_t(kW) * kH, 0.0f);
    across_.assign(std::size_t(kW) * kH, 0.0f);
    for (int j = 0; j < kH; ++j)
        for (int i = 0; i < kW; ++i) {
            const std::size_t k = std::size_t(j) * kW + std::size_t(i);
            const float x = x0_ + (float(i) + 0.5f) * cw_, z = z0_ + (float(j) + 0.5f) * ch_;
            float n = 0.0f;
            for (const auto& p : ph) n += std::sin(p[0] * x + p[1] * z + p[2]);
            const float d = z - z0_;
            const float wall = 1.0f - smooth(0.0f, 0.75f, d);
            const float bank = std::exp(-d / 0.16f);  // (the steep face of the bank against the wall)
            const float side = smooth(0.7f, 1.1f, std::fabs(x) / std::max(st.halfWidthAt(z), 0.5f));
            const float rip = std::sin(x * 21.0f + 2.2f * std::sin(z * 3.1f + 0.7f) + 1.4f * std::sin(x * 2.3f)) *
                              std::sin(z * 1.7f + x * 0.9f + 2.0f);
            capDeep_[k] = kDepth * kDeepScale *
                          (0.78f + 0.07f * n + 0.06f * rip + 0.65f * wall + 0.55f * bank + 0.5f * side + 0.9f * wall * side);
            across_[k] = std::clamp(x / std::max(st.halfWidthAt(z), 0.5f), -1.2f, 1.2f);
        }
    laidOut_ = true;
}

void Snow::grow(const party::Stage& st) {
    // The snow lying and how trodden it is, carried over to the wider area (bilinear; none outside the old one).
    const std::vector<float> oldH = h_, oldP = packed_;
    const float ox0 = x0_, oz0 = z0_, ocw = cw_, och = ch_;
    layout(st);
    auto sample = [&](const std::vector<float>& f, float x, float z) {
        const float u = (x - ox0) / ocw - 0.5f, v = (z - oz0) / och - 0.5f;
        if (u < -0.5f || v < -0.5f || u > float(kW) - 0.5f || v > float(kH) - 0.5f) return 0.0f;
        const int i0 = std::clamp(int(std::floor(u)), 0, kW - 1), j0 = std::clamp(int(std::floor(v)), 0, kH - 1);
        const int i1 = std::min(i0 + 1, kW - 1), j1 = std::min(j0 + 1, kH - 1);
        const float fu = std::clamp(u - float(i0), 0.0f, 1.0f), fv = std::clamp(v - float(j0), 0.0f, 1.0f);
        auto at = [&](int i, int j) { return f[std::size_t(j) * kW + std::size_t(i)]; };
        return (at(i0, j0) * (1 - fu) + at(i1, j0) * fu) * (1 - fv) + (at(i0, j1) * (1 - fu) + at(i1, j1) * fu) * fv;
    };
    for (int j = 0; j < kH; ++j)
        for (int i = 0; i < kW; ++i) {
            const float x = x0_ + (float(i) + 0.5f) * cw_, z = z0_ + (float(j) + 0.5f) * ch_;
            const std::size_t k = std::size_t(j) * kW + std::size_t(i);
            h_[k] = sample(oldH, x, z);
            packed_[k] = sample(oldP, x, z);
        }
    dirty_ = {0, kW - 1, 0, kH - 1};
}

float Snow::heightAt(float x, float z) const {
    if (!laidOut_) return 0.0f;
    const float u = (x - x0_) / cw_ - 0.5f, v = (z - z0_) / ch_ - 0.5f;
    if (u < -0.5f || v < -0.5f || u > float(kW) - 0.5f || v > float(kH) - 0.5f) return 0.0f;
    const int i0 = std::clamp(int(std::floor(u)), 0, kW - 1), j0 = std::clamp(int(std::floor(v)), 0, kH - 1);
    const int i1 = std::min(i0 + 1, kW - 1), j1 = std::min(j0 + 1, kH - 1);
    const float fu = std::clamp(u - float(i0), 0.0f, 1.0f), fv = std::clamp(v - float(j0), 0.0f, 1.0f);
    auto at = [&](int i, int j) { return h_[std::size_t(j) * kW + std::size_t(i)]; };
    return (at(i0, j0) * (1 - fu) + at(i1, j0) * fu) * (1 - fv) + (at(i0, j1) * (1 - fu) + at(i1, j1) * fu) * fv;
}

float Snow::coverage(float xa, float xb, float za, float zb, float thick) const {
    int n = 0, in = 0;
    for (int j = 0; j < kH; ++j) {
        const float z = z0_ + (float(j) + 0.5f) * ch_;
        if (z < za || z > zb) continue;
        for (int i = 0; i < kW; ++i) {
            const float x = x0_ + (float(i) + 0.5f) * cw_;
            if (x < xa || x > xb) continue;
            ++n;
            if (h_[std::size_t(j) * kW + std::size_t(i)] > thick) ++in;
        }
    }
    return n ? float(in) / float(n) : 0.0f;
}

void Snow::setDeep(bool deep) { deep_ = deep; }

void Snow::fill(float depth) {
    if (!laidOut_) layout(stage_);
    if (depth < 0.0f) depth = depthUnit();
    if (deep_)
        for (std::size_t k = 0; k < h_.size(); ++k)
            h_[k] = depth / (kDepth * kDeepScale) * capDeep_[k] * (1.0f + 0.6f * lean_ * across_[k]);
    else
        for (std::size_t k = 0; k < h_.size(); ++k) h_[k] = depth * capField_[k] / kDepth;
    maxHeight_ = *std::max_element(h_.begin(), h_.end());
}

void Snow::deposit(float x, float z, float m) {
    const float u = (x - x0_) / cw_ - 0.5f, v = (z - z0_) / ch_ - 0.5f;
    const int i0 = int(std::floor(u)), j0 = int(std::floor(v));
    const float fu = u - float(i0), fv = v - float(j0);
    const float w[4] = {(1 - fu) * (1 - fv), fu * (1 - fv), (1 - fu) * fv, fu * fv};
    const int di[4] = {0, 1, 0, 1}, dj[4] = {0, 0, 1, 1};
    for (int k = 0; k < 4; ++k) {
        const int i = i0 + di[k], j = j0 + dj[k];
        if (i < 0 || j < 0 || i >= kW || j >= kH) continue;
        h_[std::size_t(j) * kW + std::size_t(i)] += m * w[k];
        raiseTile(i, j, h_[std::size_t(j) * kW + std::size_t(i)]);
        markDirty(i, i, j, j);
    }
}

V3 Snow::windAt(V3 p) const {
    // A light swirling wind: the curl of a stream function of drifting plane waves (eddies a dancer across, no
    // sources or sinks), stronger when the music is loud; a slow drift across that turns now and then; the gust.
    const float t = float(time_);
    float wx = 0.0f, wz = 0.0f, wy = 0.0f;
    const float amp = (0.05f + 0.1f * mood_) * (1.0f + 2.5f * gust_);
    for (const auto& w : windWave_) {
        const float ph = w[2] * (w[0] * p.x + w[1] * (p.z + 0.5f * p.y)) + w[3] * t + w[4];
        const float c = amp * std::cos(ph);
        wx += c * w[1];
        wz -= c * w[0];
        wy += 0.25f * amp * std::sin(ph * 1.3f + 0.7f);
    }
    wx += windX_;
    return {wx, wy, wz * 0.6f};
}

float Snow::wideScale(const party::Stage& st) const {
    if (!st.wide || !laidOut_) return 1.0f;
    // The frame's view (as spawnFlake fills it) against the whole floor (the snow's area, to its front).
    const float zf = st.floorFront + 0.9f;
    float view = 0.0f;
    for (int k = 0; k < 16; ++k) view += 2.0f * st.halfWidthAt(z0_ + (zf - z0_) * (float(k) + 0.5f) / 16.0f) * 1.08f;
    view *= (zf - z0_) / 16.0f;
    const float all = (x1_ - x0_) * (std::max(z1_, zf) - z0_);
    return std::clamp(all / std::max(view, 1e-3f), 1.0f, kWideFlakes);
}

void Snow::spawnFlake(const party::Stage& st, bool anywhere) {
    if (float(int(flakes_.size()) - dustCount_) >= float(kMaxFlakes) * flakeScale_) return;
    Flake f;
    // Even over the floor's area in view (the back is wider: rejection sampling), from just above the frame's top edge
    // (or, filling the air at once, anywhere up to it). A few out in front of the floor, nearer the camera: bigger.
    // Wide (the drone up): even over the whole floor (as many more as it is bigger: the view as dense as ever).
    float z = 0.0f, x = 0.0f;
    const float zf = st.floorFront + 0.9f;
    const float wMax = st.halfWidthAt(z0_) * 1.08f;
    if (flakeScale_ > 1.0f) {
        x = x0_ + (x1_ - x0_) * rand01();
        z = z0_ + (std::max(z1_, zf) - z0_) * rand01();
    } else
    for (int it = 0; it < 8; ++it) {
        z = z0_ + (zf - z0_) * rand01();
        const float hw = st.halfWidthAt(z) * 1.08f;
        x = (2.0f * rand01() - 1.0f) * wMax;
        if (std::fabs(x) <= hw) break;
    }
    // Upwind a little, so the wind brings them across the frame instead of leaving a gap on its windward side.
    x -= windX_ * 1.5f;
    const float top = st.ceilingAt(z) + 0.08f;
    f.p = {x, anywhere ? top * rand01() : top + 0.1f * rand01(), z};
    // Quieter music: bigger, softer and slower flakes.
    const float big = 0.75f + 0.5f * (1.0f - mood_);
    const float r = rand01();
    f.size = (0.014f + 0.022f * r * r) * big;
    f.fall = (0.22f + 0.2f * rand01()) * (1.15f - 0.3f * (1.0f - mood_)) * (0.8f + 8.0f * f.size);
    f.sway = 0.04f + 0.08f * rand01();
    f.phase = 2.0f * kPi * rand01();
    f.v = {windX_, -f.fall, 0.0f};
    flakes_.push_back(f);
}

void Snow::spawnDust(V3 p, V3 v, float mass) {
    if (dustCount_ >= kMaxDust) return;
    Flake f;
    f.dust = true;
    f.p = p;
    f.p.y = std::max(p.y, heightAt(p.x, p.z) + 0.006f);  // (off the top of the snow round it)
    f.v = v;
    f.size = 0.012f + 0.016f * rand01();
    f.mass = mass;
    f.phase = 2.0f * kPi * rand01();
    f.fall = 0.35f + 0.25f * rand01();
    flakes_.push_back(f);
    ++dustCount_;
}

void Snow::placeFlake(V3 p) {
    Flake f;
    f.p = p;
    f.fall = 0.3f;
    flakes_.push_back(f);
}

void Snow::layer(double dtd) {
    const float dt = float(dtd);
    // Filling towards its drifts' depth (fast at first, slower as it fills), as long as it snows; melting when not;
    // swept away fast on clear.
    const float fill = level_ * rate_ * dt / (deep_ ? kFillSeconds * 1.4f : kFillSeconds);
    const float unit = depthUnit();
    const bool sweep = clearT_ > 0;
    float mx = 0.0f;
    double sum = 0.0;
    const float unpack = std::exp(-dt / 25.0f);
    for (std::size_t k = 0; k < h_.size(); ++k) {
        float h = h_[k];
        const float c = deep_ ? capDeep_[k] * (1.0f + 0.6f * lean_ * across_[k]) : capField_[k];
        float& pk = packed_[k];
        pk *= unpack;
        if (sweep) {
            h -= (unit * 0.55f + h * 1.6f) * dt;
        } else {
            if (fill > 0.0f && h < c) h += (c - h) * std::min(fill, 1.0f) * (1.0f - (deep_ ? 0.97f : 0.92f) * pk);
            // Melting: always a little (over-deep ridges settle towards the drifts' depth); with the snow stopped, the
            // whole layer gone in about ten seconds.
            if (h > c * 1.6f) h -= (h - c * 1.6f) * 0.08f * dt;
            if (level_ < 0.02f) h -= (0.004f + 0.12f * h) * dt;
        }
        h = std::max(h, 0.0f);
        h_[k] = h;
        mx = std::max(mx, h);
        sum += h;
    }
    maxHeight_ = mx;
    meanHeight_ = float(sum / double(h_.size()));
    std::fill(tileMax_.begin(), tileMax_.end(), 0.0f);
    if (mx > 1e-5f)
        for (int j = 0; j < kH; ++j) {
            const float* row = h_.data() + std::size_t(j) * kW;
            float* t = tileMax_.data() + std::size_t(j / kTile) * kTilesW;
            for (int ti = 0; ti < kTilesW; ++ti) {
                float m = t[ti];
                for (int i = ti * kTile, e = std::min(kW, i + kTile); i < e; ++i) m = std::max(m, row[i]);
                t[ti] = m;
            }
        }
    if (mx <= 1e-5f) return;
    // Slumping: a step steeper than kRepose slides a fifth of the excess down (along x, then z). Only where the snow
    // was moved in the last two steps (the rest never gets steep: filling and melting are smooth).
    const int i0 = std::max(0, std::min(dirty_[0], prevDirty_[0]) - 2), i1 = std::min(kW - 1, std::max(dirty_[1], prevDirty_[1]) + 2);
    const int j0 = std::max(0, std::min(dirty_[2], prevDirty_[2]) - 2), j1 = std::min(kH - 1, std::max(dirty_[3], prevDirty_[3]) + 2);
    prevDirty_ = dirty_;
    dirty_ = {kW, -1, kH, -1};
    if (i0 > i1 || j0 > j1) return;
    const float sx = kRepose * cw_, sz = kRepose * ch_;
    for (int j = j0; j <= j1; ++j) {
        float* row = h_.data() + std::size_t(j) * kW;
        for (int i = i0; i < i1; ++i) {
            const float d = row[i] - row[i + 1];
            if (d > sx) {
                const float m = 0.2f * (d - sx);
                row[i] -= m;
                row[i + 1] += m;
                raiseTile(i + 1, j, row[i + 1]);
            } else if (d < -sx) {
                const float m = 0.2f * (-d - sx);
                row[i] += m;
                row[i + 1] -= m;
                raiseTile(i, j, row[i]);
            }
        }
    }
    for (int j = j0; j < j1; ++j) {
        float* a = h_.data() + std::size_t(j) * kW;
        float* b = a + kW;
        for (int i = i0; i <= i1; ++i) {
            const float d = a[i] - b[i];
            if (d > sz) {
                const float m = 0.2f * (d - sz);
                a[i] -= m;
                b[i] += m;
                raiseTile(i, j + 1, b[i]);
            } else if (d < -sz) {
                const float m = 0.2f * (-d - sz);
                a[i] += m;
                b[i] -= m;
                raiseTile(i, j, a[i]);
            }
        }
    }
}

void Snow::markDirty(int i0, int i1, int j0, int j1) {
    dirty_[0] = std::min(dirty_[0], i0);
    dirty_[1] = std::max(dirty_[1], i1);
    dirty_[2] = std::min(dirty_[2], j0);
    dirty_[3] = std::max(dirty_[3], j1);
}

// One part against the layer: every cell whose column the part reaches into is cut down to the part's underside there;
// what it moved goes to the ring of cells just outside the part (more ahead of its motion), kKeep of it.
void Snow::carve(const BodyPart& part, V3 vel, bool tracked, float pressIn) {
    const float sx = std::max(part.scaleX, 0.05f), sz = std::max(part.scaleZ, 0.05f);
    const float rmax = std::max(part.r0, part.r1);
    const float reach = rmax * std::max(1.0f, std::max(sx, sz));
    const V3 a = part.frame.o, e = part.frame.o + part.frame.y * part.len;
    const float low = std::min(a.y, e.y) - reach;
    if (low > maxHeight_ + kReach) return;
    // (Deep: the snow thrown further aside, in tall ridges.)
    const float ring = kRing * std::clamp(rmax / 0.046f, 0.5f, 1.6f) * (deep_ ? 2.2f : 1.0f);
    const float bx0 = std::min(a.x, e.x) - reach - ring, bx1 = std::max(a.x, e.x) + reach + ring;
    const float bz0 = std::min(a.z, e.z) - reach - ring, bz1 = std::max(a.z, e.z) + reach + ring;
    const int i0 = std::max(0, int(std::floor((bx0 - x0_) / cw_))), i1 = std::min(kW - 1, int(std::floor((bx1 - x0_) / cw_)));
    const int j0 = std::max(0, int(std::floor((bz0 - z0_) / ch_))), j1 = std::min(kH - 1, int(std::floor((bz1 - z0_) / ch_)));
    if (i0 > i1 || j0 > j1) return;
    {
        // (Over all the snow under it, with room for what it would pack down: nothing to do.)
        float top = 0.0f;
        for (int tj = j0 / kTile; tj <= j1 / kTile; ++tj)
            for (int ti = i0 / kTile; ti <= i1 / kTile; ++ti) top = std::max(top, tileMax_[std::size_t(tj) * kTilesW + std::size_t(ti)]);
        if (low > top + std::max(pressIn, 0.0f) + 0.006f) return;
    }
    const dance::Frame& F = part.frame;
    // The vertical line through a cell, in the part's local space (x and z unscaled): A + B * y.
    const V3 B{F.x.y / sx, F.y.y, F.z.y / sz};
    const float bb = dot(B, B);
    const float len = part.len;
    const float speed = std::sqrt(vel.x * vel.x + vel.z * vel.z);
    const float vx = speed > 1e-4f ? vel.x / speed : 0.0f, vz = speed > 1e-4f ? vel.z / speed : 0.0f;
    const float push = tracked ? std::min(speed / 0.6f, 1.5f) : 0.0f;
    const float cx = 0.5f * (a.x + e.x), cz = 0.5f * (a.z + e.z);
    float moved = 0.0f, wsum = 0.0f;
    ring_.clear();
    for (int j = j0; j <= j1; ++j) {
        const float z = z0_ + (float(j) + 0.5f) * ch_;
        for (int i = i0; i <= i1; ++i) {
            const float x = x0_ + (float(i) + 0.5f) * cw_;
            float& h = h_[std::size_t(j) * kW + std::size_t(i)];
            const V3 d{x - F.o.x, -F.o.y, z - F.o.z};
            const V3 A{dot(d, F.x) / sx, dot(d, F.y), dot(d, F.z) / sz};
            // The axis point nearest the line (axis: (0, t, 0), t in 0 .. len).
            float t = 0.0f;
            if (len > 1e-6f) {
                const float den = bb - B.y * B.y;
                if (den > 1e-6f) t = (bb * A.y - B.y * dot(B, A)) / den;
                else t = F.y.y > 0.0f ? 0.0f : len;  // (upright: its lower end)
                t = std::clamp(t, 0.0f, len);
            }
            const float r = len > 1e-6f ? part.r0 + (part.r1 - part.r0) * (t / len) : part.r0;
            const V3 q{A.x, A.y - t, A.z};
            const float qb = dot(B, q), qq = dot(q, q);
            const float disc = qb * qb - bb * (qq - r * r);
            if (disc >= 0.0f) {
                const float yLow = (-qb - std::sqrt(disc)) / bb;
                // (Pressed a little further: the snow under a part packs down; shoes' undersides are round.)
                const float press = yLow - pressIn;
                if (press < h + 0.004f) packed_[std::size_t(j) * kW + std::size_t(i)] = 1.0f;
                if (press < h) {
                    const float to = std::max(press, 0.0f);
                    moved += h - to;
                    h = to;
                }
            } else {
                // Outside it: how far (local units, about world), for the ring.
                const float miss = std::sqrt(std::max(qq - qb * qb / bb, 0.0f)) - r;
                if (miss < ring) {
                    float w = 1.0f - miss / ring;
                    w *= w;
                    if (push > 0.0f) {
                        float ox = x - cx, oz = z - cz;
                        const float ol = std::sqrt(ox * ox + oz * oz);
                        if (ol > 1e-5f) {
                            ox /= ol;
                            oz /= ol;
                        }
                        const float ahead = ox * vx + oz * vz;
                        // Ahead of a moving part most, its sides next, none behind it (it is leaving that).
                        w *= std::max(0.0f, 1.0f + push * (1.2f * ahead + 0.3f * (1.0f - ahead * ahead) - 0.2f));
                    }
                    if (w > 0.0f) {
                        ring_.push_back({j * kW + i, w});
                        wsum += w;
                    }
                }
            }
        }
    }
    if (moved <= 0.0f) return;
    markDirty(i0, i1, j0, j1);
    if (wsum <= 0.0f) return;
    const float k = moved * kKeep / wsum;
    for (const auto& [idx, w] : ring_) {
        h_[std::size_t(idx)] += k * w;
        raiseTile(idx % kW, idx / kW, h_[std::size_t(idx)]);
    }
}

void Snow::touchBodies(const BodyOut* bodies, int bodyCount, double dt) {
    const float inv = dt > 1e-4 ? float(1.0 / dt) : 0.0f;
    if (int(prevParts_.size()) < bodyCount) prevParts_.resize(std::size_t(bodyCount));
    if (int(prevFeet_.size()) < bodyCount) prevFeet_.resize(std::size_t(bodyCount));
    if (int(footDown_.size()) < bodyCount) footDown_.resize(std::size_t(bodyCount), {0.0f, 0.0f});
    if (int(footSnow_.size()) < bodyCount) footSnow_.resize(std::size_t(bodyCount), {0.0f, 0.0f});
    for (int b = 0; b < bodyCount; ++b) {
        const BodyOut& body = bodies[b];
        auto& prev = prevParts_[std::size_t(b)];
        if (body.parts.empty()) {
            prev.clear();
            continue;
        }
        const bool track = prev.size() == body.parts.size() && inv > 0;
        // The snow under each foot before this step's parts cut it (what a foot landing now hits).
        const float size = std::max(body.size, 0.3f);
        float under[2];
        for (int s = 0; s < 2; ++s) under[s] = heightAt(body.feet[s].x, body.feet[s].z + 0.03f * size);
        if (maxHeight_ > 1e-4f)
            for (std::size_t i = 0; i < body.parts.size(); ++i) {
                const BodyPart& p = body.parts[i];
                V3 vel{0, 0, 0};
                if (track) {
                    const V3 e = p.frame.o + p.frame.y * p.len;
                    vel = ((p.frame.o - prev[i][0]) + (e - prev[i][1])) * (0.5f * inv);
                    const float vl = dance::length(vel);
                    if (vl > 6.0f) vel = vel * (6.0f / vl);
                }
                carve(p, vel, track);
            }
        // Feet: a stomp (coming down fast onto the floor) throws a puff; a fast kick low through the snow sprays it.
        const bool trackFeet = prevFeet_[std::size_t(b)][0].y != 0.0f && inv > 0;
        for (int s = 0; s < 2 && trackFeet; ++s) {
            const V3 ft = body.feet[s];
            const V3 fv = (ft - prevFeet_[std::size_t(b)][std::size_t(s)]) * inv;
            float& down = footDown_[std::size_t(b)][std::size_t(s)];
            float& seen = footSnow_[std::size_t(b)][std::size_t(s)];  // the deepest snow under it on its way down
            const float low = 0.1f * size;
            if (fv.y < -0.25f) {
                down = std::max(down, -fv.y);
                seen = std::max(seen, under[s]);
            }
            if (ft.y < low && down > 0.55f && fv.y > -0.25f) {
                // Landed: a puff as strong as the foot came down and as the snow it hit (packed or bare: none).
                const float hit = std::clamp((down - 0.4f) / 1.2f, 0.0f, 1.2f) *
                                  std::clamp(std::max(seen, under[s]) / depthUnit(), 0.0f, 1.2f);
                const int n = int(6.0f + 40.0f * hit);
                if (hit > 0.05f) {
                    ++stomps_;
                    for (int k = 0; k < n; ++k) {
                        const float ang = 2.0f * kPi * rand01();
                        const float out = (0.25f + 0.45f * rand01()) * (0.6f + 0.6f * hit);
                        spawnDust({ft.x + std::cos(ang) * 0.05f * size, 0.01f, ft.z + std::sin(ang) * 0.05f * size},
                                  {std::cos(ang) * out + fv.x * 0.3f, (0.35f + 0.6f * rand01()) * (0.6f + 0.5f * hit),
                                   std::sin(ang) * out + fv.z * 0.3f},
                                  0.0f);
                    }
                }
                down = 0.0f;
                seen = 0.0f;
            }
            if (ft.y > low * 2.0f) {
                down = std::max(0.0f, down - 2.0f * float(dt));
                if (fv.y >= -0.25f) seen = 0.0f;
            }
            const float hs = std::sqrt(fv.x * fv.x + fv.z * fv.z);
            if (ft.y < low * 1.4f && hs > 1.0f && hs < 8.0f && under[s] > 0.006f) {
                // A spray thrown ahead of the kick (each grain a little of the snow it took).
                const int n = int(std::min(6.0f, hs * 1.5f * under[s] / depthUnit() * float(dt) * 60.0f) + rand01());
                if (n > 0) ++kicks_;
                for (int k = 0; k < n; ++k) {
                    const float m = 0.0008f;
                    spawnDust({ft.x + (rand01() - 0.5f) * 0.06f, 0.015f, ft.z + (rand01() - 0.5f) * 0.06f},
                              {fv.x * (0.5f + 0.4f * rand01()) + (rand01() - 0.5f) * 0.3f, 0.3f + 0.7f * rand01(),
                               fv.z * (0.5f + 0.4f * rand01()) + (rand01() - 0.5f) * 0.3f},
                              m);
                    deposit(ft.x, ft.z, -m);
                }
            }
        }
        prev.resize(body.parts.size());
        for (std::size_t i = 0; i < body.parts.size(); ++i)
            prev[i] = {body.parts[i].frame.o, body.parts[i].frame.o + body.parts[i].frame.y * body.parts[i].len};
        prevFeet_[std::size_t(b)] = {body.feet[0], body.feet[1]};
    }
    for (int k = bodyCount; k < int(prevParts_.size()); ++k) {
        prevParts_[std::size_t(k)].clear();
        prevFeet_[std::size_t(k)] = {};
    }
}

// Deep: the wind shaping the drifts. A gust blows the loose top of the snow downwind (the part over 70 % of its drift's
// depth, along x: a few centimeters a second at its height), banking it up against the far side, and leans the drifts
// that way (they keep filling towards the lean after the gust is gone; the next gust may lean them back).
void Snow::windDrift(double dtd) {
    const float dt = float(dtd);
    const float g = std::max(0.0f, gust_ - 0.15f);
    if (g <= 0.0f || maxHeight_ < 0.01f) return;
    lean_ = std::clamp(lean_ + (gustDir_ - lean_) * std::min(1.0f, g * dt * 0.5f), -1.0f, 1.0f);
    const float c = std::min(0.35f, 0.1f * g * dt / cw_);  // (a share of a cell's loose snow a step)
    const int dir = gustDir_ > 0.0f ? 1 : -1;
    for (int j = 0; j < kH; ++j) {
        float* row = h_.data() + std::size_t(j) * kW;
        const float* cap = capDeep_.data() + std::size_t(j) * kW;
        // From the downwind end back (nothing moves twice in a step).
        for (int n = 1; n < kW; ++n) {
            const int i = dir > 0 ? kW - 1 - n : n, to = i + dir;
            const float loose = row[i] - 0.7f * cap[i];
            if (loose <= 0.0f) continue;
            const float m = loose * c;
            row[i] -= m;
            row[to] += m;
            raiseTile(to, j, row[to]);
        }
    }
    markDirty(0, kW - 1, 0, kH - 1);
}

void Snow::liftByWind(double dt) {
    // A gust lifts loose snow off the top of the layer in streamers: grains taken from random cells with snow,
    // carried on the wind low over the floor, settling again downwind.
    const float g = std::max(0.0f, gust_ - 0.15f);
    if (g <= 0.0f || maxHeight_ < 0.004f) return;
    int n = int(g * (deep_ ? 2200.0f : 900.0f) * float(dt) + rand01());
    for (int k = 0; k < n; ++k) {
        const int i = int(rand01() * kW), j = int(rand01() * kH);
        if (i >= kW || j >= kH) continue;
        float& h = h_[std::size_t(j) * kW + std::size_t(i)];
        if (h < 0.006f) continue;
        const float m = std::min(h * 0.15f, 0.0015f);
        h -= m;
        const float x = x0_ + (float(i) + rand01()) * cw_, z = z0_ + (float(j) + rand01()) * ch_;
        spawnDust({x, h + 0.005f, z}, {gustDir_ * (0.4f + 0.6f * rand01()) * g, 0.15f + 0.45f * rand01() * g, (rand01() - 0.5f) * 0.3f},
                  m);
        ++lifted_;
    }
}

void Snow::step(double dtIn, const party::Stage& st, const BodyOut* bodies, int bodyCount,
                const std::vector<BodyPart>* props, const std::uint64_t* ids) {
    const double dt = std::isfinite(dtIn) ? std::clamp(dtIn, 0.0, 0.25) : 0.0;
    stage_ = st;
    if (!laidOut_) layout(st);
    else if (neededHalfWidth(st) > x1_ + 0.02f) grow(st);  // (a wider frame: the floor wider)
    time_ += dt;
    const float h = float(dt);
    // The music's mood, slowly (a few seconds), and the snowfall following it and the switch.
    mood_ += (std::clamp(energy_, 0.0f, 1.0f) - mood_) * std::min(1.0f, h / 3.0f);
    const float target = on_ ? (0.75f + 0.6f * (1.0f - mood_)) : 0.0f;
    level_ += (target - level_) * std::min(1.0f, h / (on_ ? 2.5f : 0.8f));
    if (!on_ && level_ < 0.003f) level_ = 0.0f;
    if (clearT_ > 0) clearT_ = std::max(0.0f, clearT_ - h);
    // The gust: up fast, holding a moment, dying away over about four seconds; the slow drift across turning gently.
    if (gust_ > 0.0f) {
        gustAge_ += h;
        if (gustAge_ > 0.6f) gust_ = std::max(0.0f, gust_ - h * (0.25f + 0.2f * gust_));
    }
    const float drift = 0.06f * std::sin(float(time_) * 0.11f + 1.3f) + 0.03f * std::sin(float(time_) * 0.29f);
    const float gustWind = gustDir_ * gust_ * 2.0f * smooth(0.0f, 0.35f, gustAge_);
    windX_ += (drift + gustWind - windX_) * std::min(1.0f, h * 2.5f);

    layer(dt);
    if (bodies && bodyCount > 0) touchBodies(bodies, bodyCount, dt);
    else {
        prevParts_.clear();
        prevFeet_.clear();
    }
    if (props && maxHeight_ > 1e-4f)
        for (const BodyPart& p : *props)
            // (Deep: what rests on the snow, a balloon, sits on it (Party's ground) and drawn a little bigger than it
            // rests (the egg): only what reaches 2 cm into it is pushed aside, so it doesn't bore down to the floor.)
            if (std::max(p.r0, p.r1) * std::max(p.scaleX, p.scaleZ) >= 0.02f) carve(p, {0, 0, 0}, false, deep_ ? -0.02f : 0.006f);
    for (const auto& t : standing_) {  // (the flat toons: a capsule along the card's foot, down to the floor)
        BodyPart p;
        const float len = 2.0f * std::max(t[2], 0.0f);
        p.frame = dance::frameAlong(V3{t[0] - 0.5f * len, 0.0f, t[1]}, V3{1, 0, 0}, V3{0, 1, 0});
        p.len = len;
        p.r0 = p.r1 = t[3];
        carve(p, {0, 0, 0}, false, 0.006f);
    }
    liftByWind(dt);
    if (deep_) windDrift(dt);
    coatBodies(bodies, bodies ? bodyCount : 0, ids, dt);

    // New flakes: so many a second for the air over the floor to hold about kMaxFlakes * level at their speed. The
    // first time it starts, the air is filled at once (a third of it) so it doesn't take seconds to arrive.
    const float airTime = (st.ceiling + 0.2f) / 0.33f;
    flakeScale_ = wideScale(st);
    const double rate = double(kMaxFlakes) * flakeScale_ * 0.85 * std::min(level_ * rate_, 1.25f) / std::max(airTime, 1.0f);
    spawnCarry_ += rate * dt;
    while (spawnCarry_ >= 1.0) {
        spawnFlake(st, false);
        spawnCarry_ -= 1.0;
    }

    // Flakes and dust, in substeps. The wind each feels is looked up once in a few steps (a quarter of them each step,
    // and the dust each step; it changes over seconds), the sway once a step.
    const int subs = std::max(1, int(std::ceil(dt * 60.0)));
    const float hs = h / float(subs);
    const float kDust = std::min(1.0f, 2.2f * hs), kFlake = std::min(1.0f, 3.0f * hs), kFall = std::min(1.0f, 0.8f * hs);
    const float tf = float(time_);
    ++windTurn_;
    for (std::size_t k = 0; k < flakes_.size(); ++k) {
        Flake& f = flakes_[k];
        if (f.dust || f.age == 0.0f || ((k + std::size_t(windTurn_)) & 3u) == 0) f.wind = windAt(f.p);
        const V3 w = f.wind;
        if (f.dust) {
            for (int s = 0; s < subs; ++s) {
                // Thrown snow: falls under gravity against the air's drag, carried by the wind.
                f.v.y -= 2.6f * hs;
                f.v.x += (w.x - f.v.x) * kDust;
                f.v.z += (w.z - f.v.z) * kDust;
                if (f.v.y < -f.fall) f.v.y += (-f.fall - f.v.y) * kFall;
                f.p = f.p + f.v * hs;
            }
        } else {
            // A flake: drifting down at its own speed, swaying, carried by the wind.
            const float sw = std::sin(tf * 1.7f + f.phase) * f.sway;
            const float sw2 = std::sin(tf * 1.3f + f.phase * 1.7f + 1.5708f) * f.sway * 0.6f;
            const V3 want{w.x + sw, -f.fall + w.y, w.z + sw2};
            for (int s = 0; s < subs; ++s) {
                f.v = f.v + (want - f.v) * kFlake;
                f.p = f.p + f.v * hs;
            }
        }
        f.age += h;
    }
    // Landed, blown off the floor, or too many: gone (dust gives its snow back where it lands).
    std::size_t out = 0;
    dustCount_ = 0;
    const float xMax = std::max(std::fabs(x0_), std::fabs(x1_)) * 1.4f + 1.0f;
    for (std::size_t k = 0; k < flakes_.size(); ++k) {
        Flake& f = flakes_[k];
        const float under = heightAt(f.p.x, f.p.z);
        bool gone = false;
        if (f.p.y <= under) {
            if (f.dust && f.mass > 0.0f) deposit(f.p.x, f.p.z, f.mass);
            gone = true;
        } else if (std::fabs(f.p.x) > xMax || f.p.z < z0_ - 0.05f || f.age > 40.0f) {
            gone = true;
        }
        if (gone) continue;
        if (f.dust) ++dustCount_;
        flakes_[out++] = f;
    }
    flakes_.resize(out);
}

BodyPart snowCap(V3 center, V3 up, float r, float thick, float halfAngle) {
    BodyPart p;
    up = dance::normalize(up, {0, 1, 0});
    const V3 hint = std::fabs(up.x) < 0.9f ? V3{1, 0, 0} : V3{0, 0, 1};
    p.frame = dance::frameAlong(center + up * thick, up, hint);
    p.len = 0.0f;
    p.r0 = p.r1 = r;
    // Only the top: cut away below the ring halfAngle from the top (local y along `up`).
    p.clip = {0.0f, -1.0f, 0.0f, -r * std::cos(std::clamp(halfAngle, 0.05f, 1.4f))};
    p.color0 = p.color1 = {0.95f, 0.97f, 1.0f};
    p.fabric[0] = p.fabric[1] = kSnowFabric;
    p.period = 0.05f;
    return p;
}

float Snow::settling() const {
    if (level_ < 0.02f) return -1.0f / 8.0f;
    return level_ * rate_ / 30.0f;
}

float Snow::headSnow(std::uint64_t id) const {
    for (const Coat& c : coats_)
        if (c.id == id) return c.head;
    return 0.0f;
}

float Snow::shoulderSnow(std::uint64_t id) const {
    for (const Coat& c : coats_)
        if (c.id == id) return 0.5f * (c.shoulder[0] + c.shoulder[1]);
    return 0.0f;
}

void Snow::coatBodies(const BodyOut* bodies, int bodyCount, const std::uint64_t* ids, double dtd) {
    const float dt = float(dtd);
    coatParts_.clear();
    ++stamp_;
    const float grow = settling() * dt;
    for (int k = 0; k < bodyCount; ++k) {
        const BodyOut& b = bodies[k];
        if (b.headBegin == 0 || b.headBegin >= b.parts.size()) continue;  // (no head: a prop, a test's lone shoe)
        const std::uint64_t id = ids ? ids[k] : std::uint64_t(k + 1);
        Coat* c = nullptr;
        for (Coat& q : coats_)
            if (q.id == id) c = &q;
        if (!c) {
            if (grow <= 0.0f) continue;  // (nothing to melt on someone new)
            coats_.push_back({});
            c = &coats_.back();
            c->id = id;
        }
        c->stamp = stamp_;
        const BodyPart& head = b.parts[b.headBegin];
        const V3 u = dance::normalize(head.frame.y, {0, 1, 0});
        const V3 hc = b.headCenter;
        const V3 fwd = head.frame.z;
        // How the head moves: a hard landing or a stomp (a jolt up), a jump, a spin.
        float jolt = 0.0f, spin = 0.0f;
        if (c->seen && dt > 1e-4f) {
            const V3 vel = (hc - c->prevHead) * (1.0f / dt);
            const V3 acc = (vel - c->prevVel) * (1.0f / dt);
            jolt = std::max(acc.y, 0.0f) + std::max(vel.y - 1.0f, 0.0f) * 10.0f;
            const float a0 = std::atan2(c->prevFwd.x, c->prevFwd.z), a1 = std::atan2(fwd.x, fwd.z);
            float da = a1 - a0;
            while (da > kPi) da -= 2.0f * kPi;
            while (da < -kPi) da += 2.0f * kPi;
            spin = std::fabs(da) / dt;
            c->prevVel = vel;
        } else {
            c->prevVel = {0, 0, 0};
        }
        c->prevHead = hc;
        c->prevFwd = fwd;
        c->seen = true;
        const float size = std::max(b.size, 0.3f);
        // Lost this step (0..1 of it): a jolt over 20 units a second squared (a hard landing, a stomp; dancing's own
        // bounces reach 14-18) throws most of it off, a spin over 9 radians a second (turning moves reach 6-8) flings
        // it off over a few tenths of a second.
        float shake = 0.0f;
        if (jolt > 20.0f) shake = std::max(shake, std::min(0.85f, 0.45f + (jolt - 20.0f) * 0.02f));
        if (spin > 9.0f) shake = std::max(shake, 1.0f - std::exp(-dt * 6.0f));
        auto shed = [&](float& load, float lost, V3 at, V3 up) {
            const float m = load * lost;
            load -= m;
            const int n = int(m * 22.0f * size + rand01());
            for (int i = 0; i < n; ++i) {
                const float a = 2.0f * kPi * rand01();
                const V3 out{std::cos(a), 0.0f, std::sin(a)};
                spawnDust(at + out * (0.05f * size), c->prevVel * 0.5f + out * (0.3f + 0.4f * rand01()) + up * (0.2f + 0.4f * rand01()),
                          0.0f);
            }
        };
        // The head: grows while it snows on a head the right way up, slides off one tipped past about 60 degrees.
        const float upright = std::clamp((u.y - 0.5f) / 0.4f, 0.0f, 1.0f);
        const float R = head.r0;
        const V3 top = hc + u * R;
        if (grow > 0.0f) c->head = std::min(1.0f, c->head + grow * upright);
        else c->head = std::max(0.0f, c->head + grow);
        if (u.y < 0.5f) shed(c->head, 1.0f - std::exp(-dt * 14.0f), top, {0, 1, 0});
        if (shake > 0.0f) shed(c->head, shake, top, u);
        // The shoulders: on a chest the right way up; off an arm raised past level.
        const float chestUp = std::clamp((b.chestUp.y - 0.6f) / 0.3f, 0.0f, 1.0f);
        for (int s = 0; s < 2; ++s) {
            float& load = c->shoulder[s];
            if (grow > 0.0f) load = std::min(1.0f, load + grow * chestUp);
            else load = std::max(0.0f, load + grow);
            const bool raised = b.elbows[s].y > b.shoulders[s].y - 0.03f * size;
            if (raised || b.chestUp.y < 0.6f) shed(load, 1.0f - std::exp(-dt * 6.0f), b.shoulders[s], {0, 1, 0});
            if (shake > 0.0f) shed(load, shake, b.shoulders[s], b.chestUp);
        }
        // Drawn: a cap on whatever is on top of the head (the hair, the hat, the head itself), laid on that part's own
        // round top (its end sphere), so it follows an afro or a hat's crown instead of floating over them.
        if (c->head > 0.02f) {
            float dTop = R, rTop = R;
            V3 cTop = hc;
            for (std::size_t i = b.headBegin; i < b.parts.size(); ++i) {
                const BodyPart& p = b.parts[i];
                if (p.hangs) continue;
                const dance::Frame& f = p.frame;
                const float ext = std::sqrt(dot(f.x, u) * dot(f.x, u) * p.scaleX * p.scaleX + dot(f.y, u) * dot(f.y, u) +
                                            dot(f.z, u) * dot(f.z, u) * p.scaleZ * p.scaleZ);
                const V3 ends[2] = {f.o, f.o + f.y * p.len};
                const float rr[2] = {p.r0, p.r1};
                for (int e = 0; e < 2; ++e) {
                    if (rr[e] < 0.3f * R) continue;  // (a bobble, a pompom, a brim's edge: too small to hold a cap)
                    const V3 d = ends[e] - hc;
                    const float along = dot(d, u);
                    const V3 side = d - u * along;
                    if (dance::length(side) > 0.6f * R) continue;  // (off to the side: a bun, a ponytail)
                    const float t = along + rr[e] * ext;
                    if (t <= dTop) continue;
                    // (its top cut away by its clip planes: a curtain of hair, a brim; not what is on top)
                    const V3 q = ends[e] + u * rr[e] - f.o;
                    const V3 lq{dot(q, f.x) / p.scaleX, dot(q, f.y), dot(q, f.z) / p.scaleZ};
                    if (dot(lq, V3{p.clip[0], p.clip[1], p.clip[2]}) > p.clip[3] ||
                        dot(lq, V3{p.clip2[0], p.clip2[1], p.clip2[2]}) > p.clip2[3])
                        continue;
                    {
                        dTop = t;
                        rTop = rr[e] * ext;
                        cTop = ends[e];
                    }
                }
            }
            const float load = c->head;
            const float thick = R * (0.04f + 0.22f * load);
            const float angle = 0.45f + 0.45f * load;
            coatParts_.push_back(snowCap(cTop, u, rTop + thick * 0.4f, thick * 0.6f, angle));
        }
        for (int s = 0; s < 2; ++s) {
            const float load = c->shoulder[s];
            if (load <= 0.02f || b.chestUp.y < 0.6f) continue;
            const V3 up = dance::normalize(b.chestUp, {0, 1, 0});
            const V3 across = dance::normalize(b.shoulders[s] - b.shoulders[1 - s], {1, 0, 0});
            const float r = 0.05f * size * (0.75f + 0.35f * load);
            BodyPart p;
            p.frame = dance::frameAlong(b.shoulders[s] + up * (0.04f * size + r * 0.12f * load) + across * (0.012f * size), across,
                                        dance::cross(up, across));
            // (frameAlong: y across the shoulder, x forward, z up.)
            p.frame.z = up;
            p.frame.x = dance::normalize(dance::cross(p.frame.y, p.frame.z), {0, 0, 1});
            p.len = 0.0f;
            p.r0 = p.r1 = r;
            p.scaleX = 0.85f;
            p.scaleZ = 0.2f + 0.45f * load;
            p.color0 = p.color1 = {0.95f, 0.97f, 1.0f};
            p.fabric[0] = p.fabric[1] = kSnowFabric;
            p.period = 0.05f;
            coatParts_.push_back(p);
        }
    }
    // Gone from the stage (or melted away): forgotten.
    coats_.erase(std::remove_if(coats_.begin(), coats_.end(),
                                [&](const Coat& q) {
                                    return q.stamp != stamp_ || (q.head <= 0.0f && q.shoulder[0] <= 0.0f && q.shoulder[1] <= 0.0f && grow <= 0.0f);
                                }),
                 coats_.end());
}

void Snow::sprites(std::vector<float>& out) const {
    out.clear();
    out.reserve(flakes_.size() * 8);
    for (const Flake& f : flakes_) {
        // Fading in as it comes down from the frame's top (no pop); dust fades as it falls back.
        const float a = f.dust ? std::clamp(1.2f - f.age * 0.5f, 0.35f, 1.0f) : std::min(1.0f, f.age * 1.5f);
        out.insert(out.end(), {f.p.x, f.p.y, f.p.z, f.dust ? -f.size : f.size, f.v.x, f.v.y, f.v.z, a});
    }
}

}  // namespace reforce::engine::snow
