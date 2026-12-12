// The lighting rig's solid shape: engine/RigCollider.hpp.
#include "engine/RigCollider.hpp"

#include <algorithm>
#include <cmath>

namespace reforce::engine::stagefx {

using dance::V3;

float rigBoxDistance(const RigBox& b, V3 p, V3& n) {
    const V3 v = p - b.c;
    float q[3], d[3];
    for (int i = 0; i < 3; ++i) {
        q[i] = dance::dot(v, b.ax[i]);
        d[i] = std::fabs(q[i]) - b.h[i];
    }
    const float ox = std::max(d[0], 0.0f), oy = std::max(d[1], 0.0f), oz = std::max(d[2], 0.0f);
    const float out = std::sqrt(ox * ox + oy * oy + oz * oz);
    if (out > 0.0f) {
        // Outside: from the nearest point of the box.
        n = dance::normalize(b.ax[0] * (q[0] < 0 ? -ox : ox) + b.ax[1] * (q[1] < 0 ? -oy : oy) +
                                 b.ax[2] * (q[2] < 0 ? -oz : oz),
                             {0, 1, 0});
        return out;
    }
    // Inside: out through the nearest face.
    int k = 0;
    for (int i = 1; i < 3; ++i)
        if (d[i] > d[k]) k = i;
    n = b.ax[k] * (q[k] < 0 ? -1.0f : 1.0f);
    return d[k];
}

float rigCapsuleDistance(const RigCapsule& c, V3 p, V3& n) {
    const V3 ab = c.b - c.a;
    const float l2 = dance::dot(ab, ab);
    const float t = l2 > 1e-10f ? std::clamp(dance::dot(p - c.a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    const V3 d = p - (c.a + ab * t);
    const float dl = dance::length(d);
    if (dl > 1e-6f) {
        n = d * (1.0f / dl);
    } else {
        // On the axis: out sideways (any way across it).
        const V3 ax = l2 > 1e-10f ? ab * (1.0f / std::sqrt(l2)) : V3{0, 1, 0};
        n = dance::normalize(dance::cross(ax, std::fabs(ax.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0}), {1, 0, 0});
    }
    return dl - c.r;
}

void RigCollider::clear() {
    boxes.clear();
    capsules.clear();
    bounds_.clear();
    dt = 0;
}

void RigCollider::finish() {
    bounds_.clear();
    bounds_.reserve(boxes.size() + capsules.size());
    lo_ = {1e9f, 1e9f, 1e9f};
    hi_ = {-1e9f, -1e9f, -1e9f};
    auto grow = [&](V3 a, V3 b) {
        bounds_.push_back({a, b});
        lo_ = {std::min(lo_.x, a.x), std::min(lo_.y, a.y), std::min(lo_.z, a.z)};
        hi_ = {std::max(hi_.x, b.x), std::max(hi_.y, b.y), std::max(hi_.z, b.z)};
    };
    for (const RigBox& b : boxes) {
        V3 e{0, 0, 0};
        for (int i = 0; i < 3; ++i)
            e = e + V3{std::fabs(b.ax[i].x), std::fabs(b.ax[i].y), std::fabs(b.ax[i].z)} * b.h[i];
        grow(b.c - e, b.c + e);
    }
    for (const RigCapsule& c : capsules) {
        const V3 r{c.r, c.r, c.r};
        grow(V3{std::min(c.a.x, c.b.x), std::min(c.a.y, c.b.y), std::min(c.a.z, c.b.z)} - r,
             V3{std::max(c.a.x, c.b.x), std::max(c.a.y, c.b.y), std::max(c.a.z, c.b.z)} + r);
    }
    trussTop_ = -1e9f;
    trussBottom_ = 1e9f;
    for (std::size_t i = 0; i < boxes.size(); ++i) trussTop_ = std::max(trussTop_, bounds_[i][1].y);
    for (const auto& b : bounds_) trussBottom_ = std::min(trussBottom_, b[0].y);
    if (boxes.empty()) trussTop_ = hi_.y;
    if (empty()) {
        trussTop_ = trussBottom_ = 0;
        lo_ = hi_ = {0, 0, 0};
        gx_ = gz_ = 0;
        cellStart_.clear();
        cellShapes_.clear();
        return;
    }
    // The grid: each shape in the cells its bounds (and the margin) overlap.
    gx_ = std::clamp(int(std::ceil((hi_.x - lo_.x + 2 * kGridMargin) / kCell)), 1, 256);
    gz_ = std::clamp(int(std::ceil((hi_.z - lo_.z + 2 * kGridMargin) / kCell)), 1, 256);
    std::vector<int> count(std::size_t(gx_ * gz_), 0);
    auto cells = [&](std::size_t i, int& x0, int& x1, int& z0, int& z1) {
        const V3 a = bounds_[i][0], b = bounds_[i][1];
        x0 = std::clamp(int(std::floor((a.x - lo_.x) / kCell)), 0, gx_ - 1);
        x1 = std::clamp(int(std::floor((b.x - lo_.x + 2 * kGridMargin) / kCell)), 0, gx_ - 1);
        z0 = std::clamp(int(std::floor((a.z - lo_.z) / kCell)), 0, gz_ - 1);
        z1 = std::clamp(int(std::floor((b.z - lo_.z + 2 * kGridMargin) / kCell)), 0, gz_ - 1);
    };
    // (Cell (x, z) covers lo + margin offset: a point p is in cell floor((p - lo + margin) / kCell).)
    for (std::size_t i = 0; i < bounds_.size(); ++i) {
        int x0, x1, z0, z1;
        cells(i, x0, x1, z0, z1);
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) ++count[std::size_t(z * gx_ + x)];
    }
    cellStart_.assign(count.size() + 1, 0);
    for (std::size_t c = 0; c < count.size(); ++c) cellStart_[c + 1] = cellStart_[c] + count[c];
    cellShapes_.assign(std::size_t(cellStart_.back()), 0);
    std::vector<int> fill(cellStart_.begin(), cellStart_.end() - 1);
    for (std::size_t i = 0; i < bounds_.size(); ++i) {
        int x0, x1, z0, z1;
        cells(i, x0, x1, z0, z1);
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) cellShapes_[std::size_t(fill[std::size_t(z * gx_ + x)]++)] = std::uint16_t(i);
    }
}

float RigCollider::shapeDistance(std::size_t i, V3 p, V3& n) const {
    const std::size_t nb = boxes.size();
    return i < nb ? rigBoxDistance(boxes[i], p, n) : rigCapsuleDistance(capsules[i - nb], p, n);
}

float RigCollider::distance(V3 p, V3& n, float maxDist) const {
    bool moving;
    return distance(p, n, moving, maxDist);
}

float RigCollider::distance(V3 p, V3& n, bool& moving, float maxDist) const {
    float best = maxDist;
    moving = false;
    n = {0, 1, 0};
    if (!near(p, maxDist)) return best;
    const std::size_t nb = boxes.size();
    auto visit = [&](std::size_t i) {
        const V3 a = bounds_[i][0], b = bounds_[i][1];
        const float gx = std::max({a.x - p.x, 0.0f, p.x - b.x}), gy = std::max({a.y - p.y, 0.0f, p.y - b.y}),
                    gz = std::max({a.z - p.z, 0.0f, p.z - b.z});
        if (gx * gx + gy * gy + gz * gz >= best * best && best > 0.0f) return;
        V3 m;
        const float d = shapeDistance(i, p, m);
        if (d < best) {
            best = d;
            n = m;
            moving = i >= nb && capsules[i - nb].moving;
        }
    };
    if (maxDist <= kGridMargin && gx_ > 0) {
        const int x = int(std::floor((p.x - lo_.x + kGridMargin) / kCell)), z = int(std::floor((p.z - lo_.z + kGridMargin) / kCell));
        if (x < 0 || z < 0 || x >= gx_ || z >= gz_) return best;
        const std::size_t c = std::size_t(z * gx_ + x);
        for (int k = cellStart_[c]; k < cellStart_[c + 1]; ++k) visit(cellShapes_[std::size_t(k)]);
        return best;
    }
    // (Each shape skipped when its bounds are further than the best so far.)
    for (std::size_t i = 0; i < bounds_.size(); ++i) visit(i);
    return best;
}

V3 RigCollider::velocityAt(V3 p) const {
    if (!(dt > 1e-5f)) return {0, 0, 0};
    // Where p sits in the rig's frame now, and where that point was a step ago.
    const V3 v = p - now.o;
    const V3 local{dance::dot(v, now.x), dance::dot(v, now.y), dance::dot(v, now.z)};
    const V3 vel = (p - prev.point(local)) * (1.0f / dt);
    const float l = dance::length(vel);
    return l > 8.0f ? vel * (8.0f / l) : vel;  // (a jump, e.g. laid out again: not a hammer blow)
}

bool RigCollider::blocked(V3 a, V3 b, float r, float step) const {
    if (empty()) return false;
    // Quick reject: the segment's bounds against the rig's.
    const V3 slo{std::min(a.x, b.x) - r, std::min(a.y, b.y) - r, std::min(a.z, b.z) - r};
    const V3 shi{std::max(a.x, b.x) + r, std::max(a.y, b.y) + r, std::max(a.z, b.z) + r};
    if (shi.x < lo_.x || slo.x > hi_.x || shi.y < lo_.y || slo.y > hi_.y || shi.z < lo_.z || slo.z > hi_.z) return false;
    // Sphere-traced: never steps past a surface (each step at most the distance to the nearest one).
    const float len = dance::length(b - a);
    const V3 dir = len > 1e-6f ? (b - a) * (1.0f / len) : V3{0, 1, 0};
    float t = 0.0f;
    for (int it = 0; it < 512; ++it) {
        V3 n;
        const float d = distance(a + dir * t, n, 1.0f) - r;
        if (d <= 1e-4f) return true;
        if (t >= len) return false;
        t = std::min(len, t + std::max(std::min(d, std::max(step, 0.002f) * 8.0f), 0.002f));
    }
    return false;
}

}  // namespace reforce::engine::stagefx
