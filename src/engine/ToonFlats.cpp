// engine/ToonFlats (docs/dancers-design.md "Flat toon dancers"): cartoon cutouts as flat dancers, locked to the beat.
#include "engine/ToonFlats.hpp"

#include <algorithm>
#include <cmath>

#include "engine/Dancers.hpp"
#include "json/Json.hpp"

namespace reforce::engine::toonflat {

namespace {
double num(const json::Value& o, std::string_view k, double fallback) {
    const json::Value* v = o.get(k);
    return v && v->isNumber() && std::isfinite(v->num) ? v->num : fallback;
}
float smooth(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3 - 2 * x);
}
}  // namespace

std::string parseClip(std::string_view text, const std::string& dir, Clip& c) {
    std::string err;
    const auto doc = json::parse(text, &err);
    if (!doc || !doc->isObject()) return "not a JSON object" + (err.empty() ? std::string() : ": " + err);
    const json::Value& o = *doc;
    c = Clip{};
    if (const auto* n = o.get("name"); n && n->isString()) c.name = n->str;
    const auto* atlas = o.get("atlas");
    if (!atlas || !atlas->isString() || atlas->str.empty()) return "no atlas";
    c.atlas = atlas->str.front() == '/' || dir.empty() ? atlas->str : dir + "/" + atlas->str;
    c.frames = int(num(o, "frames", 0));
    c.beats = num(o, "beats", 4);
    c.cols = int(num(o, "cols", 1));
    c.rows = int(num(o, "rows", 1));
    c.cellW = int(num(o, "cell_w", 0));
    c.cellH = int(num(o, "cell_h", 0));
    c.heightPx = float(num(o, "height_px", c.cellH));
    c.unitsPerPx = float(num(o, "units_per_px", 0.0035));
    if (c.frames < 1 || c.frames > 4096) return "frames out of range";
    if (!(c.beats > 0.0 && c.beats <= 64.0)) return "beats out of range";
    if (c.cols < 1 || c.rows < 1 || c.cellW < 1 || c.cellH < 1) return "bad atlas grid";
    if (!(c.unitsPerPx > 0.0f && c.unitsPerPx < 1.0f)) return "units_per_px out of range";
    const json::Value* cells = o.get("cells");
    if (cells && cells->isArray()) {
        for (const auto& v : cells->array) c.cells.push_back(v.isNumber() ? int(v.num) : 0);
    }
    if (c.cells.empty())
        for (int i = 0; i < c.frames; ++i) c.cells.push_back(i);
    if (int(c.cells.size()) != c.frames) return "cells: one per frame";
    for (int k : c.cells)
        if (k < 0 || k >= c.cols * c.rows) return "a cell outside the atlas";
    c.anchorX = float(c.cellW) * 0.5f;
    c.anchorY = float(c.cellH);
    if (const auto* a = o.get("anchor"); a && a->isArray() && a->array.size() == 2 && a->array[0].isNumber() &&
                                         a->array[1].isNumber()) {
        c.anchorX = float(a->array[0].num);
        c.anchorY = float(a->array[1].num);
    }
    if (const auto* s = o.get("scene"); s && s->isArray() && s->array.size() == 2 && s->array[0].isNumber() &&
                                        s->array[1].isNumber()) {
        c.sceneU = std::clamp(float(s->array[0].num), 0.0f, 1.0f);
        c.sceneD = std::clamp(float(s->array[1].num), 0.0f, 1.0f);
    }
    if (const auto* g = o.get("gang"); g && g->isBool()) c.inGang = g->b;
    if (const auto* w = o.get("performer"); w && w->isString()) c.performer = w->str;
    return std::string();
}

int loopFrame(const Clip& c, double beats) {
    if (c.frames <= 1 || !std::isfinite(beats)) return 0;
    double ph = beats / c.beats;
    ph -= std::floor(ph);
    const int f = int(std::floor(ph * c.frames + 1e-9));
    return std::clamp(f, 0, c.frames - 1);
}

V3 sceneSpot(const StageCamera& cam, float u, float d, float spread) {
    const float back = std::min(cam.floorBack, kGangBackZ);
    const float z = back + std::clamp(d, 0.0f, 1.0f) * (kFloorZMax - back);
    const float half = float(cam.halfWidth) * floorWiden(cam, z) * spread;
    return {(std::clamp(u, 0.0f, 1.0f) - 0.5f) * 2.0f * half, 0.0f, z};
}

float popScale(float s) {
    // Out-back: up past 1 by about 8 % and settling (as the dancers' entrance pop).
    s = std::clamp(s, 0.0f, 1.0f);
    const float k = 1.70158f;
    const float t = s - 1.0f;
    return 1.0f + (k + 1.0f) * t * t * t + k * t * t;
}

void Gang::setClips(std::vector<Clip> clips) {
    clips_ = std::move(clips);
    members_.assign(clips_.size(), Member{});
}

int Gang::set(bool on, const std::vector<std::string>& names) {
    int out = 0, k = 0;
    // Staggered entrances: back to front, a tenth of a second apart (the back row first, so the front ones land last).
    std::vector<int> order(clips_.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = int(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return clips_[a].sceneD < clips_[b].sceneD; });
    for (int i : order) {
        Member& m = members_[std::size_t(i)];
        const bool named = names.empty() ? clips_[std::size_t(i)].inGang : std::find(names.begin(), names.end(), clips_[std::size_t(i)].name) != names.end();
        const bool want = on && named;
        if (want && !m.want) m.delay = 0.1f * float(k++);
        if (!want && m.want) m.delay = 0.0f;
        m.want = want;
        out += want;
    }
    return out;
}

bool Gang::setOne(const std::string& name, bool on) {
    for (std::size_t i = 0; i < clips_.size(); ++i) {
        if (clips_[i].name != name) continue;
        if (on)  // (one loop of a performer at a time: the other goes)
            for (std::size_t k = 0; k < clips_.size(); ++k)
                if (k != i && clips_[k].who() == clips_[i].who()) members_[k].want = false;
        Member& m = members_[i];
        if (on && !m.want) m.delay = 0.0f;
        m.want = on;
        return true;
    }
    return false;
}

std::vector<std::string> Gang::wantedNames() const {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < clips_.size() && i < members_.size(); ++i)
        if (members_[i].want) out.push_back(clips_[i].name);
    return out;
}

bool Gang::wanted() const {
    return std::any_of(members_.begin(), members_.end(), [](const Member& m) { return m.want; });
}

void measureSolid(Clip& c, const std::uint8_t* rgba, int width, int height) {
    if (!rgba || c.cellW <= 0 || c.cellH <= 0 || width < c.cols * c.cellW || height < c.rows * c.cellH) return;
    std::vector<bool> used(std::size_t(c.cols * c.rows), false);
    for (int cell : c.cells)
        if (cell >= 0 && cell < c.cols * c.rows) used[std::size_t(cell)] = true;
    constexpr float kFootPx = 18.0f;
    const int footTop = int(c.anchorY - kFootPx);
    c.footX0.assign(used.size(), std::nanf(""));
    c.footX1.assign(used.size(), std::nanf(""));
    int lo = c.cellW, hi = -1;
    for (int cell = 0; cell < c.cols * c.rows; ++cell) {
        if (!used[std::size_t(cell)]) continue;
        const int ox = (cell % c.cols) * c.cellW, oy = (cell / c.cols) * c.cellH;
        int flo = c.cellW, fhi = -1;
        for (int y = 0; y < c.cellH; ++y) {
            const std::uint8_t* row = rgba + (std::size_t(oy + y) * std::size_t(width) + std::size_t(ox)) * 4;
            for (int x = 0; x < c.cellW; ++x)
                if (row[std::size_t(x) * 4 + 3] > 128) {
                    lo = std::min(lo, x);
                    hi = std::max(hi, x);
                    if (y >= footTop) flo = std::min(flo, x), fhi = std::max(fhi, x);
                }
        }
        if (fhi >= flo) c.footX0[std::size_t(cell)] = float(flo), c.footX1[std::size_t(cell)] = float(fhi + 1);
    }
    if (hi >= lo) c.solidX0 = float(lo), c.solidX1 = float(hi + 1);
}

int Gang::count() const {
    return int(std::count_if(members_.begin(), members_.end(), [](const Member& m) { return m.want; }));
}

bool Gang::active() const {
    return std::any_of(members_.begin(), members_.end(), [](const Member& m) { return m.want || m.shown > 0.0f; });
}

float Gang::shown(int clip) const {
    return clip >= 0 && clip < int(members_.size()) ? members_[std::size_t(clip)].shown : 0.0f;
}

std::pair<float, float> Gang::solidSpan(const Clip& c, float scale) {
    // The solid drawing either side of the feet (at full size: the pop only overshoots a little); not measured: about
    // the middle 60 % of the card.
    const bool solid = std::isfinite(c.solidX0) && std::isfinite(c.solidX1);
    const float k = c.unitsPerPx * scale;
    return {solid ? (c.solidX0 - c.anchorX) * k : -0.3f * c.width() * scale,
            solid ? (c.solidX1 - c.anchorX) * k : 0.3f * c.width() * scale};
}

std::vector<Gang::Place> Gang::places(const StageCamera& cam, float scale) const {
    const std::vector<V3> at = spots(cam, scale);
    std::vector<Place> out;
    for (std::size_t i = 0; i < clips_.size() && i < at.size(); ++i) {
        const auto [l, r] = solidSpan(clips_[i], scale);
        out.push_back({at[i], l, r, clips_[i].height() * scale});
    }
    return out;
}

std::vector<V3> Gang::spots(const StageCamera& cam, float scale) const {
    // Where every performer stands (out or not, so no spot depends on who else is out; Peter 2026-12-19: "I would
    // think that they each have a fixed spot independent of which ones are active"): its scene spot, or, if that is
    // in the VIP corner, out of it. Those that stay put first; then those stepping out of the corner, in clip order,
    // each to a place clear of where the others stand (those placed and those staying put).
    const std::size_t n = clips_.size();
    std::vector<V3> at(n);
    std::vector<bool> placed(n, false), pushed(n, false);
    constexpr float kGap = 0.3f;  // (its left edge right of the side rope, or its card behind the back rope)
    for (std::size_t i = 0; i < n; ++i) {
        at[i] = sceneSpot(cam, clips_[i].sceneU, clips_[i].sceneD);
        if (std::isfinite(keepX1_)) {
            const float L = solidSpan(clips_[i], scale).first;
            pushed[i] = keepX1_ + kGap - (at[i].x + L) > 0 && at[i].z - (keepZ0_ - kGap) > 0;
        }
        placed[i] = !pushed[i];
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!pushed[i]) continue;
        const Clip& c = clips_[i];
        const V3 p = at[i];
        const auto [L, R] = solidSpan(c, scale);
        const float right = keepX1_ + kGap - (p.x + L), back = p.z - (keepZ0_ - kGap);
        const V3 toRight{p.x + right, p.y, p.z}, toBack{p.x, p.y, p.z - back};
        // Drawings side by side may overlap a little, as in the cartoon, the nearer in front; more than a third of the
        // narrower one, about as deep, is a clash. (Not the other loops of its own performer: either/or.) Summed:
        auto clash = [&](const V3& q) {
            float sum = 0.0f;
            for (std::size_t j = 0; j < n; ++j) {
                if (j == i || !placed[j] || clips_[j].who() == c.who()) continue;
                const auto [oL, oR] = solidSpan(clips_[j], scale);
                const float over = std::min(q.x + R, at[j].x + oR) - std::max(q.x + L, at[j].x + oL);
                if (std::fabs(at[j].z - q.z) < 0.3f) sum += std::max(0.0f, over / std::min(R - L, oR - oL) - 0.33f);
            }
            return sum;
        };
        // Further along either way, a few cm at a time: the clear place nearest its scene spot (none clear: the one
        // clashing least).
        V3 best = right < back ? toRight : toBack;
        float bestClash = 1e9f, bestD = 1e9f;
        for (int step = 0; step <= 40; ++step) {
            const float d = 0.05f * float(step);
            const V3 cand[2] = {{toRight.x + d, p.y, p.z}, {p.x, p.y, std::max(toBack.z - d, kGangBackZ - 0.3f)}};
            for (const V3& q : cand) {
                const float dist = std::hypot(q.x - p.x, q.z - p.z), cl = clash(q);
                if (cl < bestClash - 1e-4f || (cl < bestClash + 1e-4f && dist < bestD)) best = q, bestClash = cl, bestD = dist;
            }
        }
        at[i] = best;
        placed[i] = true;
    }
    return at;
}

void Gang::step(double dt, double beats, const StageCamera& cam, float scale, std::vector<Flat>& out,
                std::vector<std::array<float, 4>>* shadows) {
    out.clear();
    const float fdt = float(std::clamp(dt, 0.0, 0.25));
    const std::vector<V3> spot = spots(cam, scale);
    for (std::size_t i = 0; i < clips_.size(); ++i) {
        Member& m = members_[i];
        if (m.want) {
            if (m.delay > 0.0f) m.delay = std::max(0.0f, m.delay - fdt);
            else m.shown = std::min(1.0f, m.shown + fdt / 0.45f);
        } else {
            m.shown = std::max(0.0f, m.shown - fdt / 0.3f);
        }
        if (m.shown <= 0.0f) continue;
        const Clip& c = clips_[i];
        const float pop = m.want ? popScale(m.shown) : smooth(m.shown);
        Flat f;
        f.clip = int(i);
        const float k = c.unitsPerPx * scale;
        const auto [solidL, solidR] = solidSpan(c, scale);
        f.feet = spot[i];
        if (!m.placed || m.shown < 0.05f) {  // (popping in: at its spot at once)
            m.x = f.feet.x, m.z = f.feet.z;
            m.placed = true;
        } else {  // stepping aside: at most 1 unit/s
            const float dx = f.feet.x - m.x, dz = f.feet.z - m.z, d = std::hypot(dx, dz), most = 1.0f * fdt;
            f.moving = d > 1e-3f;
            if (d > most) m.x += dx / d * most, m.z += dz / d * most;
            else m.x = f.feet.x, m.z = f.feet.z;
        }
        f.feet.x = m.x, f.feet.z = m.z;
        f.width = c.width() * scale * pop;
        f.height = c.height() * scale * pop;
        f.solidL = solidL * pop;
        f.solidR = solidR * pop;
        f.anchorX = c.anchorX / float(c.cellW);
        f.anchorY = c.anchorY / float(c.cellH);
        const int cell = c.cells[std::size_t(loopFrame(c, beats))];
        {  // (this drawing's foot; none measured or off the floor: nothing)
            const std::size_t ci = std::size_t(cell);
            const bool foot = ci < c.footX0.size() && std::isfinite(c.footX0[ci]);
            f.footL = foot ? (c.footX0[ci] - c.anchorX) * k * pop : 0.0f;
            f.footR = foot ? (c.footX1[ci] - c.anchorX) * k * pop : 0.0f;
        }
        const int cx = cell % c.cols, cy = cell / c.cols;
        f.uv[0] = float(cx) / float(c.cols);
        f.uv[1] = float(cy) / float(c.rows);
        f.uv[2] = float(cx + 1) / float(c.cols);
        f.uv[3] = float(cy + 1) / float(c.rows);
        f.alpha = smooth(m.shown * 2.0f);
        out.push_back(f);
        if (shadows) {
            // A soft blob under the feet, as wide as the performer's footing (about a third of the card).
            const float r = std::clamp(0.3f * c.width() * scale, 0.14f, 0.5f) * pop;
            shadows->push_back({f.feet.x, f.feet.z, r, 0.7f * f.alpha});
        }
    }
    // Back to front (the depth buffer sorts them against the 3D dancers; this keeps their soft edges right among
    // themselves).
    std::stable_sort(out.begin(), out.end(), [](const Flat& a, const Flat& b) { return a.feet.z < b.feet.z; });
}

}  // namespace reforce::engine::toonflat
