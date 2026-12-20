// Visualizer: winter and Christmas things on the dance floor (engine/Winter.hpp; docs/dancers-design.md "Winter and
// Christmas"). Peter 2026-12-18: "other winter and Christmas themed things we could do either with objects or with the
// dance floor. Go ahead and prototype several, then bring back for me to refine." All session only, off until asked
// for: beatset xmastree, stringlights, gifts, snowman, dancewinter.
#include "app/Visualizer.hpp"

#include <algorithm>
#include <cmath>

#include "engine/Log.hpp"

namespace reforce::app {

namespace winter = engine::winter;

namespace {
// The stage point at depth z that projects to screen (sx, sy) (as VisualizerDancers.cpp's stageAt).
bool stageAtZ(const engine::StageCamera& cam, double sx, double sy, float z, float& x, float& y) {
    for (int it = 0; it < 4; ++it) {
        const engine::dance::V3 p = engine::projectStage(cam, {x, y, z});
        const engine::dance::V3 px = engine::projectStage(cam, {x + 0.01f, y, z});
        const engine::dance::V3 py = engine::projectStage(cam, {x, y + 0.01f, z});
        const double a = (px.x - p.x) / 0.01, b = (py.x - p.x) / 0.01, c = (px.y - p.y) / 0.01, d = (py.y - p.y) / 0.01;
        const double det = a * d - b * c;
        if (!std::isfinite(det) || std::fabs(det) < 1e-12) return false;
        const double ex = sx - p.x, ey = sy - p.y;
        x += float((d * ex - b * ey) / det);
        y += float((a * ey - c * ex) / det);
    }
    return std::isfinite(x) && std::isfinite(y);
}
bool onOff(const std::string& v) { return v == "on" || v == "1"; }
}  // namespace

std::string Visualizer::winterCommand(const std::string& key, const std::string& value) {
    if (key == "xmastree" || key == "stringlights") {
        const bool tree = key == "xmastree";
        if (value == "multi" || value == "warm") {
            const winter::Bulbs b = value == "warm" ? winter::Bulbs::Warm : winter::Bulbs::Multi;
            if (tree) winterTree_.setBulbs(b);
            else winterGarland_.setBulbs(b);
            if (tree) winterTree_.set(true);
            else winterGarland_.set(true);
        } else if (tree) {
            winterTree_.set(onOff(value));
        } else {
            winterGarland_.set(onOff(value));
        }
        if (tree)
            rlog("[reforce] Christmas tree %s (%s bulbs)\n", winterTree_.wanted() ? "on" : "off",
                 std::string(winter::bulbsName(winterTree_.bulbs())).c_str());
        else
            rlog("[reforce] string lights %s (%s bulbs)\n", winterGarland_.wanted() ? "on" : "off",
                 std::string(winter::bulbsName(winterGarland_.bulbs())).c_str());
    } else if (key == "gifts") {
        if (value == "open") {
            if (!winterGifts_.wanted()) winterGifts_.set(true);
            winterGifts_.open();
            rlog("[reforce] presents: opening on the next beat\n");
        } else {
            winterGifts_.set(onOff(value));
            if (!winterGifts_.wanted()) winterGifts_.clear();
            rlog("[reforce] presents %s\n", winterGifts_.wanted() ? "on (a drop opens them)" : "off");
        }
    } else if (key == "snowman") {
        winterSnowman_.set(onOff(value));
        rlog("[reforce] snowman %s\n", winterSnowman_.wanted() ? "on" : "off");
    } else if (key == "dancewinter") {
        winterWardrobe_ = onOff(value);
        rlog("[reforce] winter wardrobe %s\n", winterWardrobe_ ? "on (Santa hats and scarves)" : "off");
    }
    return std::string();
}

void Visualizer::stepWinterWardrobe() {
    // On: everyone dancing gets a Santa hat and a scarf (their own kept); off: they get theirs back. A guest who changes
    // their look while it is on is dressed again on the next step (their new hat kept).
    static const engine::dance::Rgb kScarves[] = {{0.78f, 0.07f, 0.1f}, {0.08f, 0.42f, 0.2f}, {0.92f, 0.92f, 0.9f},
                                                  {0.12f, 0.22f, 0.6f}, {0.85f, 0.62f, 0.12f}};
    for (auto& d : liveDancers_) {
        const std::uint32_t id = d->seed();
        const auto worn = winterWorn_.find(id);
        if (winterWardrobe_ && !d->leaving()) {
            if (d->spec().look.hat == engine::dance::Hat::Santa && worn != winterWorn_.end()) continue;
            engine::DancerSpec spec = d->spec();
            winterWorn_[id] = {spec.look.hat, spec.look.scarf, spec.look.scarfColor};
            spec.look.hat = engine::dance::Hat::Santa;
            spec.look.scarf = true;
            spec.look.scarfColor = kScarves[id % 5u];
            spec.look.scarfStripes = (id / 5u) % 2u == 0u;
            d->restyle(std::move(spec));
        } else if (!winterWardrobe_ && worn != winterWorn_.end()) {
            engine::DancerSpec spec = d->spec();
            spec.look.hat = worn->second.hat;
            spec.look.scarf = worn->second.scarf;
            spec.look.scarfColor = worn->second.scarfColor;
            d->restyle(std::move(spec));
            winterWorn_.erase(worn);
        }
    }
    // (Those gone: forgotten.)
    for (auto it = winterWorn_.begin(); it != winterWorn_.end();) {
        const bool here = std::any_of(liveDancers_.begin(), liveDancers_.end(),
                                      [&](const auto& d) { return d->seed() == it->first; });
        it = here ? std::next(it) : winterWorn_.erase(it);
    }
}

void Visualizer::winterAroundToons(winter::Stage& ws) {
    // Peter 2026-12-19: "Adjust the christmas options so that they work well with the toons when they're out. Don't
    // mess with the toons". The toons stand at fixed spots (worked out on the kToonZoom stage, whoever is out); the
    // tree and the snowman, with their presents, take the place nearest their own corners where they neither stand in
    // a toon's room on the floor nor cover a toon in the picture (a toon in front of them covering a little of them
    // matters less), worked out once for all the toons, so who is out never moves them.
    if (!toonGang_.active() || toonGang_.clips().empty()) return;
    const float aspect = float(opts_.width) / float(opts_.height);
    const float vipW = vipRopes_.active() ? vipArea_.x1 - vipArea_.edgeX : engine::vip::kWidth;
    WinterSpots& c = winterSpots_;
    if (!c.set || c.clips != toonGang_.clips().size() || c.scale != toonFlatScale_ || c.aspect != aspect || c.vipX1 != vipW) {
        c.set = true;
        c.clips = toonGang_.clips().size();
        c.scale = toonFlatScale_;
        c.aspect = aspect;
        c.vipX1 = vipW;
        const engine::StageCamera cam = crowdCamera(double(aspect), kToonZoom);
        const auto places = toonGang_.places(cam, toonFlatScale_);
        const engine::vip::Area va = engine::vip::area(cam, vipW);
        engine::stagefx::Stage st;
        st.halfWidth = float(cam.halfWidth);
        st.eyeZ = cam.eye.z;
        st.eyeY = cam.eye.y;
        st.wallZ = -2.0f;
        struct Rect {
            float x0, y0, x1, y1;
        };
        auto rectOf = [&](float xl, float xr, float z, float h) {
            const engine::dance::V3 a = engine::projectStage(cam, {xl, 0.0f, z});
            const engine::dance::V3 b = engine::projectStage(cam, {xr, h, z});
            return Rect{std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
        };
        auto overlap = [](const Rect& a, const Rect& b) {
            return std::max(0.0f, std::min(a.x1, b.x1) - std::max(a.x0, b.x0)) *
                   std::max(0.0f, std::min(a.y1, b.y1) - std::max(a.y0, b.y0));
        };
        struct Thing {
            float x, z, l, r, h;  // the base, its room left and right (with its presents), its height
        };
        std::vector<Thing> taken;
        for (const auto& p : places) taken.push_back({p.feet.x, p.feet.z, -p.solidL, p.solidR, p.height});
        // The best spot for a thing `l` left and `r` right of its base, `h` tall, wanting to be at (wx, wz).
        auto best = [&](float wx, float wz, float l, float r, float h, float& ox, float& oz) {
            const float back = cam.floorBack + 0.25f;
            float bestS = 1e9f;
            ox = wx, oz = wz;
            for (float z = back; z <= 0.1f; z += 0.05f) {
                const float hw = 0.94f * st.halfWidthAt(z);
                for (float x = -hw + l; x <= hw - r; x += 0.05f) {
                    const Rect me = rectOf(x - l, x + r, z, h);
                    const float area = std::max(1e-6f, (me.x1 - me.x0) * (me.y1 - me.y0));
                    float score = 0.35f * std::hypot(x - wx, 1.5f * (z - wz));
                    for (const Thing& t : taken) {
                        // Standing in its room on the floor.
                        if (std::fabs(t.z - z) < 0.3f && x - l < t.x + t.r && x + r > t.x - t.l) score += 6.0f;
                        // Covering it in the picture (it behind), or covered by it (it in front).
                        const float o = overlap(me, rectOf(t.x - t.l, t.x + t.r, t.z, t.h)) / area;
                        score += o * (t.z < z ? 4.0f : 1.2f);
                    }
                    // Out of the VIP's corner.
                    if (x - l < va.x1 && z > va.z0 - 0.2f) score += 6.0f;
                    if (score < bestS) bestS = score, ox = x, oz = z;
                }
            }
        };
        const float tr = 0.36f * winter::kTreeScale;
        best(winter::kTreeSide * st.halfWidthAt(winter::kTreeZ), winter::kTreeZ, tr, tr, winter::kTreeHeight * winter::kTreeScale,
             c.treeX, c.treeZ);
        taken.push_back({c.treeX, c.treeZ, tr, tr, winter::kTreeHeight * winter::kTreeScale});
        const float ss = winter::kSnowmanScale;
        best(winter::kSnowmanSide * st.halfWidthAt(winter::kSnowmanZ), winter::kSnowmanZ, 0.25f * ss, 0.4f * ss, 0.72f * ss,
             c.snowmanX, c.snowmanZ);
        rlog("[reforce] winter: with the toons out, the tree at (%.2f, %.2f), the snowman at (%.2f, %.2f)\n", c.treeX,
             c.treeZ, c.snowmanX, c.snowmanZ);
    }
    ws.treeX = c.treeX;
    ws.treeZ = c.treeZ;
    ws.snowmanX = c.snowmanX;
    ws.snowmanZ = c.snowmanZ;
}

void Visualizer::stepWinter(double t) {
    const double dt = winterT_ < 0 ? 1.0 / 60.0 : std::clamp(t - winterT_, 0.0, 0.25);
    winterT_ = t;
    winterKeeps_.clear();
    if (!dancers_) return;
    stepWinterWardrobe();
    // Nobody dancing for half a second: the winter things go with the floor (as the floor's other effects).
    if (!stageUp() && noStageSince_ >= 0 && t - noStageSince_ >= 0.5) {
        if (winterTree_.wanted() || winterGarland_.wanted() || winterGifts_.wanted() || winterSnowman_.wanted())
            rlog("[reforce] the dancers are gone: the winter things cleared away\n");
        winterTree_.clear();
        winterGarland_.clear();
        winterGifts_.clear();
        winterSnowman_.clear();
    }
    if (!winterTree_.active() && !winterGarland_.active() && !winterGifts_.active() && !winterSnowman_.active())
        return;
    const scene::SyncInput s = syncInput();
    winter::Music m;
    m.beat = s.bpm > 0 ? s.beat : t * 110.0 / 60.0;
    m.bps = (s.bpm > 0 ? s.bpm : 110.0) / 60.0;
    m.drop = s.drop;
    m.build = s.bpm > 0 ? s.build : 0.0;
    winter::Stage ws;
    ws.st.halfWidth = float(stageLayout_.halfWidth);
    ws.st.eyeZ = stageLayout_.eye.z;
    ws.st.eyeY = stageLayout_.eye.y;
    ws.st.wallZ = -2.0f;
    float cx = 0.0f, cy = 2.4f;
    if (stageAtZ(stageLayout_, 0.5, 0.0, winter::kGarlandZ, cx, cy)) ws.topAtGarland = std::clamp(cy, 1.0f, 12.0f);

    winterAroundToons(ws);
    winterTree_.step(dt, m, ws);
    winterGarland_.step(dt, m, ws);
    winterSnowman_.step(dt, m, ws);
    winterGifts_.step(dt, m, ws, winterTree_.base(), winterSnowman_.base());

    render::StageFxView& fx = stage_.fx;
    winterTree_.parts(stage_.props);
    winterSnowman_.parts(stage_.props);
    winterGifts_.parts(stage_.props);
    winterGarland_.parts(stage_.props);
    winterTree_.streaks(fx.streaks);
    winterGarland_.streaks(fx.streaks);
    winterGifts_.streaks(fx.streaks);
    winterTree_.lights(fx.lights);
    winterGifts_.lights(fx.lights);
    if (fx.lights.size() > 16) fx.lights.resize(16);
    winterTree_.shadows(stage_.extraShadows);
    winterSnowman_.shadows(stage_.extraShadows);
    winterGifts_.shadows(stage_.extraShadows);
    if (winterTree_.keep().r > 0) winterKeeps_.push_back(winterTree_.keep());
    if (winterSnowman_.keep().r > 0) winterKeeps_.push_back(winterSnowman_.keep());
    winterGifts_.keeps(winterKeeps_);
}

}  // namespace reforce::app
