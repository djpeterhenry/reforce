// reforce extension: the bubbles object's simulation. See Bubbles.hpp and docs/3d-design.md "Bubbles".
#include "engine/Bubbles.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace reforce::engine::bubbles {

namespace {

constexpr double kPi = 3.141592653589793;
constexpr double kPx = 1.0 / 1080.0;  // one pixel at 1080p, in frame heights

std::uint64_t mix64(std::uint64_t z) {
    z += 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

double clampFinite(double v, double lo, double hi, double fallback) {
    if (!std::isfinite(v)) return fallback;
    return std::clamp(v, lo, hi);
}

std::uint32_t lowbias32(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
double lattice(std::int32_t ix, std::int32_t iy, std::uint32_t seed) {
    const std::uint32_t h = lowbias32(std::uint32_t(ix) * 0x8da6b343u ^ std::uint32_t(iy) * 0xd8163841u ^ seed * 0xcb1ab31fu);
    return double(h) / 4294967296.0;
}
double valueNoise(double x, double y, std::uint32_t seed) {
    const double fx = std::floor(x), fy = std::floor(y);
    const auto ix = std::int32_t(fx), iy = std::int32_t(fy);
    double u = x - fx, v = y - fy;
    u = u * u * (3 - 2 * u);
    v = v * v * (3 - 2 * v);
    const double a = lattice(ix, iy, seed), b = lattice(ix + 1, iy, seed);
    const double c = lattice(ix, iy + 1, seed), d = lattice(ix + 1, iy + 1, seed);
    return (a + (b - a) * u) + ((c + (d - c) * u) - (a + (b - a) * u)) * v;
}
// One octave that changes over time: a crossfade from one seeded noise layer to the next every `period` seconds.
double drifting(double x, double y, double t, double period, std::uint32_t seed) {
    const double s = t / period, i = std::floor(s);
    double f = s - i;
    f = f * f * (3 - 2 * f);
    const auto layer = std::uint32_t(std::int32_t(std::fmod(i, 1e6)));
    const double a = valueNoise(x, y, seed + layer * 0x9e3779b9u);
    const double b = valueNoise(x, y, seed + (layer + 1u) * 0x9e3779b9u);
    return a + (b - a) * f;
}

// The n = 2 shape mode's frequency (Hz) of a bubble of drawn radius r (frame heights): bigger bubbles wobble slower
// (as r^-1.5); n = 3 rings 2.24 times faster.
double modeHz(double r) {
    const double rpx = std::max(4.0, r / kPx);
    return std::clamp(2.6 * std::pow(55.0 / rpx, 1.5), 0.7, 9.0);
}

}  // namespace

std::optional<Kind> parseKind(std::string_view s) {
    std::string t;
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c)) && c != '"') t += char(std::tolower(static_cast<unsigned char>(c)));
    if (t.empty() || t == "soap" || t == "0") return Kind::Soap;
    if (t == "ruby" || t == "1") return Kind::Ruby;
    return std::nullopt;
}

const char* kindName(Kind k) {
    switch (k) {
        case Kind::Ruby: return "ruby";
        case Kind::Soap: break;
    }
    return "soap";
}

namespace {
std::string lowerWord(std::string_view s) {
    std::string t;
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c)) && c != '"') t += char(std::tolower(static_cast<unsigned char>(c)));
    return t;
}
constexpr const char* kCutNames[] = {"heart", "round", "oval", "pear", "emerald", "marquise", "star", "mix"};
constexpr const char* kGemNames[] = {"ruby", "sapphire", "emerald", "amethyst", "citrine", "diamond", "mix"};
}  // namespace

std::optional<Cut> parseCut(std::string_view s) {
    const std::string t = lowerWord(s);
    if (t.empty()) return Cut::Heart;
    for (int i = 0; i < 8; ++i)
        if (t == kCutNames[i]) return Cut(i);
    return std::nullopt;
}

std::optional<Gem> parseGem(std::string_view s) {
    const std::string t = lowerWord(s);
    if (t.empty()) return Gem::Ruby;
    for (int i = 0; i < 7; ++i)
        if (t == kGemNames[i]) return Gem(i);
    return std::nullopt;
}

const char* cutName(Cut c) { return kCutNames[std::clamp(int(c), 0, 7)]; }
const char* gemName(Gem g) { return kGemNames[std::clamp(int(g), 0, 6)]; }

Cut cutOf(Cut setting, std::uint32_t id, std::uint64_t seed) {
    if (setting != Cut::Mix) return setting;
    return Cut(mix64(seed * 0x9e3779b97f4a7c15ull ^ (std::uint64_t(id) << 1) ^ 0x637574ull) % 7);
}

Gem gemOf(Gem setting, std::uint32_t id, std::uint64_t seed) {
    if (setting != Gem::Mix) return setting;
    return Gem(mix64(seed * 0x9e3779b97f4a7c15ull ^ (std::uint64_t(id) << 1) ^ 0x67656dull) % 6);
}

GemOptics gemOptics(Gem g) {
    switch (g) {
        case Gem::Sapphire: return {{0.10f, 0.24f, 0.86f}, 1.77f, 0.03f};
        case Gem::Emerald: return {{0.06f, 0.66f, 0.30f}, 1.58f, 0.025f};
        case Gem::Amethyst: return {{0.56f, 0.20f, 0.82f}, 1.54f, 0.025f};
        case Gem::Citrine: return {{0.96f, 0.62f, 0.10f}, 1.55f, 0.025f};
        case Gem::Diamond: return {{0.96f, 0.96f, 0.98f}, 2.42f, 0.07f};  // fire: dispersion over twice a ruby's
        case Gem::Ruby:
        case Gem::Mix: break;
    }
    return {{0.82f, 0.04f, 0.12f}, 1.76f, 0.03f};
}

std::optional<Source> parseSource(std::string_view s) {
    std::string t;
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c)) && c != '"') t += char(std::tolower(static_cast<unsigned char>(c)));
    if (t.empty() || t == "wand" || t == "0") return Source::Wand;
    if (t == "edge" || t == "1") return Source::Edge;
    if (t == "air" || t == "2") return Source::Air;
    if (t == "side" || t == "3") return Source::Side;
    if (t == "sides" || t == "4") return Source::Sides;
    return std::nullopt;
}

Preset guestHearts() {
    Preset p;
    Settings& s = p.settings;
    s.source = Source::Edge;  // no dancer: the corner's hearts come up from below the frame
    s.hearts = true;
    s.cluster = 0;
    s.maxBubbles = 80;  // 40 hearts on screen at most (Peter 2026-11-28)
    s.seed = 0x6865617274ull;
    s.reacts = {.dropPops = false,  // a viewer's heart lives its kHeartBeats, drop or not (Peter 2026-11-30)
                .dropBurst = false,  // only hearts someone sent
                .build = true,       // they tremble on a build (their pops: none planned but by age)
                .breakdown = true};  // and drift slower early in a breakdown
    Controls& c = p.controls;
    c.blow = 0;
    c.size = 45;
    c.pop = 0;
    c.life = kHeartBeats;
    c.air = 0.7;
    c.rise = 1.0;
    return p;
}

Preset guestGems() {
    Preset p;
    Settings& s = p.settings;
    s.kind = Kind::Ruby;
    s.cut = Cut::Heart;  // (each gem's own cut and stone: blowGem)
    s.gem = Gem::Ruby;
    s.leaves = true;
    s.source = Source::Edge;  // no dancer: the corner's gems come up from below the frame
    s.cluster = 0;
    s.maxBubbles = 40;  // 40 on screen at most, as the soap hearts (one stone each)
    s.seed = 0x67656d73ull;
    s.reacts = {.dropPops = false,  // (a gem never pops)
                .dropBurst = true,  // a drop flares them (the ruby blows no burst: only gems someone sent)
                .build = true,      // they turn quicker on a build
                .breakdown = true}; // and drift slower early in a breakdown
    Controls& c = p.controls;
    c.blow = 0;
    c.size = 45;
    c.pop = 0;
    c.life = kHeartBeats;
    c.air = 0.7;
    c.rise = 1.0;
    return p;
}

Preset bubbleMachine(bool on) {
    Preset p;
    Settings& s = p.settings;
    s.source = Source::Sides;  // a machine just off each side, low, blowing in
    s.cluster = 0.2;
    s.maxBubbles = 70;
    s.seed = 0x6d616368696e65ull;
    s.reacts = {.dropPops = true, .dropBurst = true, .build = true, .breakdown = true};  // (no burst while off)
    Controls& c = p.controls;
    c.blow = on ? 14.0 : 0.0;
    c.size = 30.0;
    c.pop = 0.0;  // they pop when touched, on the floor, or old
    c.life = 48.0;
    c.air = 0.8;
    c.rise = -0.35;  // sinking slowly
    return p;
}

const char* sourceName(Source s) {
    switch (s) {
        case Source::Edge: return "edge";
        case Source::Air: return "air";
        case Source::Side: return "side";
        case Source::Sides: return "sides";
        case Source::Wand: break;
    }
    return "wand";
}

void Sim::airAt(double x, double y, double t, std::uint32_t seed, double& vx, double& vy) {
    // psi = two drifting octaves; v = (d psi / dy, -d psi / dx) (y down): divergence free.
    auto psi = [&](double px, double py) {
        return (0.62 / 1.3) * drifting(px * 1.3 + 3.1, py * 1.3 + 7.7, t, 7.0, seed ^ 0x51ed270bu) +
               (0.30 / 3.1) * drifting(px * 3.1 + 11.3, py * 3.1 + 1.9, t, 3.7, seed ^ 0x2c1b3c6du);
    };
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(t)) {
        vx = vy = 0;
        return;
    }
    constexpr double e = 1e-3;
    vx = (psi(x, y + e) - psi(x, y - e)) / (2 * e);
    vy = -(psi(x + e, y) - psi(x - e, y)) / (2 * e);
}

double Sim::drawnRadius(const Bubble& b) {
    const double g = std::clamp(b.grow, 0.0, 1.0);
    const double e = 1.0 - (1.0 - g) * (1.0 - g);  // ease out: fast at first, settling
    return b.r * (0.12 + 0.88 * e);
}

Sim::Sim(const Settings& s, double aspect, double startTime) : settings_(s) {
    aspect_ = clampFinite(aspect, 0.2, 8.0, 16.0 / 9.0);
    start_ = std::isfinite(startTime) ? startTime : 0.0;
    settings_.maxBubbles = std::clamp(s.maxBubbles, 1, kMaxBubbles);
    settings_.cluster = clampFinite(s.cluster, 0.0, 1.0, 0.5);
    bubbles_.reserve(kMaxBubbles + kMaxPerLine);
    droplets_.reserve(kMaxDroplets);
    pops_.reserve(256);
    lines_.reserve(256);
    pick_.reserve(kMaxBubbles + kMaxPerLine);
    seed32_ = std::uint32_t(settings_.seed ^ (settings_.seed >> 32));
    // Src side: left or right, seeded, kept for the run (Peter 2026-11-28).
    side_ = (mix64(settings_.seed * 0x9e3779b97f4a7c15ull ^ 0x73696465ull) >> 17) & 1 ? 1 : -1;
}

double Sim::rand01(std::uint64_t& h) const {
    h = mix64(h);
    return double(h >> 11) * (1.0 / 9007199254740992.0);
}

Bubble* Sim::find(std::uint32_t id) {
    if (id == 0) return nullptr;
    for (Bubble& b : bubbles_)
        if (b.id == id) return &b;
    return nullptr;
}

const Bubble* Sim::find(std::uint32_t id) const {
    if (id == 0) return nullptr;
    for (const Bubble& b : bubbles_)
        if (b.id == id) return &b;
    return nullptr;
}

bool Sim::heartTip(const Bubble& b, double& tx, double& ty) const {
    tx = ty = 0;
    if (b.mate == 0) return false;
    const Bubble* o = find(b.mate);
    if (!o || (o->pop >= 0 && b.pop < 0)) return false;
    const double r = drawnRadius(b), ro = drawnRadius(*o);
    const double dx = o->x - b.x, dy = o->y - b.y, d = std::hypot(dx, dy);
    if (!(d > 1e-9) || d >= r + ro || d <= std::fabs(r - ro)) return false;
    const double wx = dx / d, wy = dy / d;
    const double a = (d * d + r * r - ro * ro) / (2.0 * d);
    const double rho = std::sqrt(std::max(0.0, r * r - a * a));
    // Down along the wall (the screen's down side of it); the point lies on the wall's line, below its lower end, so
    // both halves share it.
    double px = -wy, py = wx;
    if (py < 0 || (py == 0 && px < 0)) {
        px = -px;
        py = -py;
    }
    const double reach = rho + 0.9 * 0.5 * (r + ro);
    tx = a * wx + reach * px;
    ty = a * wy + reach * py;
    return true;
}

void Sim::unbond(Bubble& a, std::uint32_t other) {
    for (auto& b : a.bond)
        if (b == other && other != 0) {
            b = 0;
            ++tally_.unbonds;
        }
}

void Sim::sideWand(std::int64_t k, int side, double& x, double& y, double& aim) const {
    // Just off the left or right edge, low in the frame, blowing inward and a little up (Peter 2026-11-28: blown in
    // low, rising slowly); each bar's puff from a slightly different height (each side its own), swaying over the bar.
    const std::int64_t bar = k >= 0 ? k / 16 : -((-k + 15) / 16);
    std::uint64_t h = mix64(settings_.seed * 0x2545f4914f6cdd1dull ^ (side < 0 ? 0x73696465ull : 0x72696768ull) ^
                            (std::uint64_t(bar) * 0x9e3779b97f4a7c15ull));
    x = side < 0 ? -0.03 : aspect_ + 0.03;
    y = 0.72 + 0.18 * rand01(h);
    const double tilt = 0.06 + 0.14 * rand01(h);
    const double sway = 0.07 * std::sin(2 * kPi * double(((k % 16) + 16) % 16) / 16.0);
    aim = side < 0 ? -tilt + sway : kPi + tilt - sway;
}

void Sim::wand(std::int64_t k, double& x, double& y, double& aim) const {
    if (settings_.source == Source::Side || settings_.source == Source::Sides) {
        sideWand(k, side_, x, y, aim);
        return;
    }
    // Each bar's puff from a new seeded spot anywhere in the frame (Peter 2026-11-26: more random than one corner),
    // aimed towards a random point well inside the frame (so the puff stays in view), swaying a little over the bar.
    const std::int64_t bar = k >= 0 ? k / 16 : -((-k + 15) / 16);
    std::uint64_t h = mix64(settings_.seed * 0x2545f4914f6cdd1dull ^ 0x77616e64ull ^ (std::uint64_t(bar) * 0x9e3779b97f4a7c15ull));
    const double A = aspect_;
    x = (0.08 + 0.84 * rand01(h)) * A;
    y = 0.12 + 0.8 * rand01(h);
    double tx = (0.2 + 0.6 * rand01(h)) * A, ty = 0.15 + 0.6 * rand01(h);
    if (std::hypot(tx - x, ty - y) < 0.2) {  // too close to aim by: a random way, away from the nearer edge
        tx = x + (x < 0.5 * A ? 1.0 : -1.0) * (0.3 + 0.4 * rand01(h));
        ty = y + (rand01(h) - 0.7) * 0.6;
    }
    const double sway = 2 * kPi * double(((k % 16) + 16) % 16) / 16.0;
    aim = std::atan2(ty - y, tx - x) + 0.2 * std::sin(sway) + (rand01(h) - 0.5) * 0.5;
}

std::uint32_t Sim::place(double x, double y, double r) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(r) || !(r > 0)) return 0;
    if (int(bubbles_.size()) >= kMaxBubbles) return 0;
    Bubble b;
    b.id = nextId_++;
    b.x = std::clamp(x, 0.0, aspect_);
    b.y = std::clamp(y, 0.0, 1.0);
    b.r = std::clamp(r, 2.0 * kPx, 0.45);
    b.grow = 1;
    b.age = 1;
    b.film = double(b.id % 97) * 1.37;
    b.bornLine = nextLine_ - 1;
    bubbles_.push_back(b);
    ++tally_.blown;
    return b.id;
}

std::uint32_t Sim::blowHeart(double x, double y, double r, double vx, double vy, double tag) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(r) || !(r > 0) || !std::isfinite(vx) ||
        !std::isfinite(vy))
        return 0;
    int alive = 0;
    for (const Bubble& o : bubbles_) alive += o.pop < 0;
    if (alive + 2 > settings_.maxBubbles || int(bubbles_.size()) + 2 > kMaxBubbles) return 0;
    r = std::clamp(r, 4.0 * kPx, 0.3);
    Bubble b;
    b.id = nextId_++;
    b.r = r;
    b.x = std::clamp(x, -0.5, aspect_ + 0.5) - 0.5 * r;
    b.y = std::clamp(y, -0.5, 1.5);
    b.vx = std::clamp(vx, -2.0, 2.0);
    b.vy = std::clamp(vy, -2.0, 2.0);
    b.grow = 0;
    b.film = double(b.id % 97) * 1.37;
    b.bornLine = nextLine_ - 1;
    b.tag = std::isfinite(tag) ? tag : 0.0;
    Bubble o = b;
    o.id = nextId_++;
    o.x += r;
    o.film += 41.3;
    b.mate = o.id;
    o.mate = b.id;
    b.bond = {o.id, 0, 0};
    o.bond = {b.id, 0, 0};
    bubbles_.push_back(b);
    bubbles_.push_back(o);
    tally_.blown += 2;
    ++tally_.bonds;
    return b.id;
}

std::uint32_t Sim::blowGem(double x, double y, double r, double vx, double vy, Cut cut, Gem gem, double tag) {
    if (settings_.kind != Kind::Ruby || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(r) || !(r > 0) ||
        !std::isfinite(vx) || !std::isfinite(vy))
        return 0;
    int alive = 0;
    for (const Bubble& o : bubbles_) alive += o.pop < 0 && o.popLine == 0;  // (those fading out are on their way)
    if (alive + 1 > settings_.maxBubbles || int(bubbles_.size()) + 1 > kMaxBubbles) return 0;
    Bubble b;
    b.id = nextId_++;
    b.r = std::clamp(r, 4.0 * kPx, 0.3);
    b.x = std::clamp(x, -0.5, aspect_ + 0.5);
    b.y = std::clamp(y, -0.5, 1.5);
    b.vx = std::clamp(vx, -2.0, 2.0);
    b.vy = std::clamp(vy, -2.0, 2.0);
    b.grow = 0;
    b.film = double(b.id % 97) * 1.37;
    b.bornLine = nextLine_ - 1;
    b.tag = std::isfinite(tag) ? tag : 0.0;
    if (cut != Cut::Mix) b.cut = std::int8_t(cut);
    if (gem != Gem::Mix) b.gem = std::int8_t(gem);
    // Turning a little quicker than the objects' stone (it is small; the facets catch the light as it turns), each its
    // own way and start (seeded by its id).
    std::uint64_t h = mix64(settings_.seed ^ (std::uint64_t(b.id) * 0x9e3779b97f4a7c15ull));
    b.spin = 2 * kPi * rand01(h);
    b.spinV = (rand01(h) < 0.5 ? -1.0 : 1.0) * (1.1 + 0.4 * rand01(h));
    b.rollV = 2 * kPi * rand01(h);
    bubbles_.push_back(b);
    ++tally_.blown;
    return b.id;
}

Cut Sim::cutOfStone(const Bubble& b) const {
    return b.cut >= 0 && b.cut < std::int8_t(Cut::Mix) ? Cut(b.cut) : cutOf(settings_.cut, b.id, settings_.seed);
}

Gem Sim::gemOfStone(const Bubble& b) const {
    return b.gem >= 0 && b.gem < std::int8_t(Gem::Mix) ? Gem(b.gem) : gemOf(settings_.gem, b.id, settings_.seed);
}

double Sim::gemShown(const Bubble& b) const {
    if (!settings_.leaves || settings_.kind == Kind::Soap) return 1.0;
    const double f = std::clamp(std::isfinite(b.doom) ? b.doom : 1.0, 0.0, 1.0);
    return 1.0 - f * f * (3.0 - 2.0 * f);
}

bool Sim::moveHeart(std::uint32_t id, double x, double y, double r) {
    Bubble* a = find(id);
    if (!a || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(r) || !(r > 0)) return false;
    Bubble* b = a->mate ? find(a->mate) : nullptr;
    const double mx = b ? 0.5 * (a->x + b->x) : a->x, my = b ? 0.5 * (a->y + b->y) : a->y;
    const double dr = b ? 0.5 * (drawnRadius(*a) + drawnRadius(*b)) : drawnRadius(*a);
    if (!(dr > 0)) return false;
    const double k = r / dr;
    for (Bubble* h : {a, b})
        if (h) reposition(h->id, x + (h->x - mx) * k, y + (h->y - my) * k, h->r * k, h->tag);
    return true;
}

void Sim::reposition(std::uint32_t id, double x, double y, double r, double tag) {
    Bubble* b = find(id);
    if (!b || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(r) || !(r > 0) || !std::isfinite(tag)) return;
    b->x = std::clamp(x, -1.0, aspect_ + 1.0);
    b->y = std::clamp(y, -1.0, 2.0);
    b->r = std::clamp(r, 2.0 * kPx, 0.45);
    b->tag = tag;
}

std::uint32_t Sim::placeHeart(double x, double y, double r) {
    if (int(bubbles_.size()) + 2 > kMaxBubbles) return 0;
    const std::uint32_t a = place(x - 0.5 * r, y, r);
    if (a == 0) return 0;
    const std::uint32_t b = place(x + 0.5 * r, y, r);
    if (b == 0) {
        bubbles_.pop_back();
        return 0;
    }
    Bubble& p = bubbles_[bubbles_.size() - 2];
    Bubble& q = bubbles_.back();
    p.mate = b;
    q.mate = a;
    p.bond = {b, 0, 0};
    q.bond = {a, 0, 0};
    ++tally_.bonds;
    return a;
}

void Sim::popNow(std::uint32_t id) {
    Bubble* b = find(id);
    if (!b || b->pop >= 0) return;
    // Counted as on the last beat line (not an off-beat pop: it was touched, not planned).
    std::int64_t line = nextLine_ - 1;
    line -= ((line % 4) + 4) % 4;
    ++tally_.touchPops;
    startPop(*b, line, curBeat_, false, mix64(settings_.seed ^ (std::uint64_t(id) * 0x9e3779b97f4a7c15ull) ^ std::uint64_t(done_)));
}

void Sim::nudge(std::uint32_t id, double dvx, double dvy) {
    Bubble* b = find(id);
    if (!b || b->pop >= 0 || !std::isfinite(dvx) || !std::isfinite(dvy)) return;
    b->vx = std::clamp(b->vx + dvx, -2.0, 2.0);
    b->vy = std::clamp(b->vy + dvy, -2.0, 2.0);
}

void Sim::planPop(std::uint32_t id) {
    Bubble* b = find(id);
    if (!b || b->pop >= 0) return;
    // The next beat line after the last visited line.
    const std::int64_t last = nextLine_ - 1;
    std::int64_t k = last + 1;
    while (((k % 4) + 4) % 4 != 0) ++k;
    b->popLine = k;
    b->planLine = last;
    if (Bubble* o = find(b->mate); o && o->pop < 0) {  // a heart pops as one
        o->popLine = k;
        o->planLine = last;
    }
}

void Sim::blow(std::int64_t k, int n, bool burst, const Controls& c, std::uint64_t& h) {
    int alive = 0;
    for (const Bubble& b : bubbles_) alive += b.pop < 0;
    const int cap = kMaxBubbles;
    const int limit = burst ? std::min(cap, settings_.maxBubbles + std::max(2, settings_.maxBubbles / 2))
                            : settings_.maxBubbles;
    const double rMean = clampFinite(c.size, 4.0, 400.0, 55.0) * kPx * (1.0 + 0.6 * calm_);
    const double A = aspect_;
    const Kind kind = settings_.kind;
    const bool hearts = settings_.hearts && kind == Kind::Soap;
    const int per = hearts ? 2 : 1;
    for (int i = 0; i < n && i < kMaxPerLine; ++i) {
        if (alive + per > limit || int(bubbles_.size()) + per > cap) break;
        // Lognormal sizes around the mean (Box-Muller).
        const double u1 = std::max(1e-12, rand01(h)), u2 = rand01(h);
        const double g = std::sqrt(-2.0 * std::log(u1)) * std::cos(2 * kPi * u2);
        const double r = std::clamp(rMean * std::exp(0.3 * g), 5.0 * kPx, 420.0 * kPx);
        Bubble b;
        b.id = nextId_++;
        b.r = r;
        b.film = rand01(h) * 100.0;
        b.bornLine = k;
        switch (settings_.source) {
            case Source::Wand: {
                double wx, wy, aim;
                wand(k, wx, wy, aim);
                aim += (rand01(h) - 0.5) * (burst ? 1.8 : 0.6);
                const double sp = burst ? 0.7 + 0.6 * rand01(h) : 0.45 + 0.35 * rand01(h);
                b.x = wx + std::cos(aim) * 0.3 * r;
                b.y = wy + std::sin(aim) * 0.3 * r;
                b.vx = std::cos(aim) * sp;
                b.vy = std::sin(aim) * sp;
                b.grow = 0;
                // Stretched along the way it is blown, then wobbling round.
                b.mode[0] = 0.07 * std::cos(2 * aim);
                b.mode[1] = 0.07 * std::sin(2 * aim);
                break;
            }
            case Source::Side:
            case Source::Sides: {
                // sides: the bubbles (a heart's halves together) alternate between the two wands
                const int sd = settings_.source == Source::Sides ? (nextSide_ = -nextSide_) : side_;
                double wx, wy, aim;
                sideWand(k, sd, wx, wy, aim);
                aim += (rand01(h) - 0.5) * (burst ? 0.9 : 0.35);
                const double sp = burst ? 0.8 + 0.5 * rand01(h) : 0.5 + 0.3 * rand01(h);
                b.x = wx + std::cos(aim) * 0.3 * r;
                b.y = wy + std::sin(aim) * 0.3 * r;
                b.vx = std::cos(aim) * sp;
                b.vy = std::sin(aim) * sp;
                b.grow = 0;
                b.mode[0] = 0.07 * std::cos(2 * aim);
                b.mode[1] = 0.07 * std::sin(2 * aim);
                break;
            }
            case Source::Edge: {
                b.x = r + rand01(h) * std::max(0.0, A - 2 * r);
                b.y = 1.0 + 1.05 * r;
                b.vx = (rand01(h) - 0.5) * 0.06;
                b.vy = burst ? -(0.25 + 0.3 * rand01(h)) : -(0.07 + 0.08 * rand01(h));
                b.grow = 1;
                break;
            }
            case Source::Air: {
                // In place, inflating: of a few seeded spots the one farthest from the others.
                double best = -1e9;
                for (int tries = 0; tries < 6; ++tries) {
                    const double x = r + rand01(h) * std::max(0.0, A - 2 * r);
                    const double y = r + rand01(h) * std::max(0.0, 0.92 - 2 * r);
                    double clear = 1e9;
                    for (const Bubble& o : bubbles_) clear = std::min(clear, std::hypot(o.x - x, o.y - y) - o.r - r);
                    if (clear > best) {
                        best = clear;
                        b.x = x;
                        b.y = y;
                    }
                }
                if (burst) {
                    const double a = rand01(h) * 2 * kPi;
                    b.vx = std::cos(a) * 0.3;
                    b.vy = std::sin(a) * 0.3;
                }
                b.grow = 0;
                break;
            }
        }
        b.mode[2] = 0.03 * (rand01(h) - 0.5);
        b.mode[3] = 0.03 * (rand01(h) - 0.5);
        b.age = 0;
        if (kind == Kind::Ruby) {
            // The gem keeps its shape (no wobble, nothing stretched) and grows in.
            b.mode = {0.0, 0.0, 0.0, 0.0};
            b.grow = 0;
            b.spin = 2 * kPi * rand01(h);
            b.spinV = (rand01(h) < 0.5 ? -1.0 : 1.0) * (0.3 + 0.15 * rand01(h));  // a slow turn (rad/s)
            b.roll = 0;
            b.rollV = 2 * kPi * rand01(h);  // the rock's phase
        }
        if (hearts) {
            // A heart: two equal halves side by side at the double-bubble distance (one radius), already sharing their
            // wall, calm (no stretch: the heart's outline is the shape).
            Bubble o = b;
            o.id = nextId_++;
            o.film = rand01(h) * 100.0;
            b.r = o.r = r * 0.85;
            b.x -= 0.5 * b.r;
            o.x += 0.5 * o.r;
            b.mode = {0.0, 0.0, b.mode[2] * 0.5, b.mode[3] * 0.5};
            o.mode = {0.0, 0.0, -b.mode[2], -b.mode[3]};
            b.mate = o.id;
            o.mate = b.id;
            b.bond = {o.id, 0, 0};
            o.bond = {b.id, 0, 0};
            bubbles_.push_back(b);
            bubbles_.push_back(o);
            alive += 2;
            tally_.blown += 2;
            ++tally_.bonds;
            continue;
        }
        bubbles_.push_back(b);
        ++alive;
        ++tally_.blown;
    }
}

void Sim::startPop(Bubble& b, std::int64_t line, double beat, bool planned, std::uint64_t h) {
    if (b.pop >= 0) return;
    b.pop = 0;
    b.doom = planned ? 1.0 : b.doom;
    b.popLine = 0;
    // The film tears somewhere on the face turned to us (a little more often higher up, where it is thinnest), so the
    // hole opens in the face and grows out over the sphere rather than sweeping down from the top edge (seeded).
    const double az = 2 * kPi * rand01(h), cz = 0.55 + 0.45 * rand01(h), sz = std::sqrt(1 - cz * cz);
    double tx = sz * std::cos(az), ty = sz * std::sin(az) - 0.15, tz = cz;
    const double len = std::sqrt(tx * tx + ty * ty + tz * tz);
    b.tear[0] = tx / len;
    b.tear[1] = ty / len;
    b.tear[2] = tz / len;
    // The rim breaks up into a spray of droplets as it runs round the shell: each appears when the rim reaches its spot.
    const double rd = drawnRadius(b);
    const int n = std::clamp(int(12 + rd / kPx / 3.0), 12, 60);
    for (int i = 0; i < n && int(droplets_.size()) < kMaxDroplets; ++i) {
        const double z = 2 * rand01(h) - 1, phi = 2 * kPi * rand01(h), s = std::sqrt(std::max(0.0, 1 - z * z));
        const double ux = s * std::cos(phi), uy = s * std::sin(phi), uz = z;
        const double cosA = std::clamp(ux * b.tear[0] + uy * b.tear[1] + uz * b.tear[2], -1.0, 1.0);
        const double delay = kPopSeconds * std::acos(cosA) / kPi;
        // Flung along the rim's travel (away from the tear), projected.
        double dx = ux - b.tear[0] * cosA, dy = uy - b.tear[1] * cosA;
        const double dl = std::hypot(dx, dy);
        if (dl > 1e-6) {
            dx /= dl;
            dy /= dl;
        }
        const double sp = 0.2 + 0.6 * rand01(h);
        Droplet d;
        d.x = b.x + ux * rd;
        d.y = b.y + uy * rd;
        d.vx = b.vx + dx * sp + ux * 0.3;
        d.vy = b.vy + dy * sp + uy * 0.3;
        d.r = (0.7 + 1.6 * rand01(h) * rand01(h)) * kPx * std::clamp(rd / (55.0 * kPx), 0.6, 1.8);
        d.age = -delay;
        d.life = 0.3 + 0.5 * rand01(h);
        droplets_.push_back(d);
    }
    for (auto& id : b.bond) {
        if (id != 0 && id == b.mate) continue;  // a heart's halves keep their wall while they pop together
        if (Bubble* o = find(id)) unbond(*o, b.id);
        id = 0;
    }
    ++tally_.popped;
    if (((line % 4) + 4) % 4 != 0) ++tally_.offBeatPops;
    if (pops_.size() >= 256) pops_.erase(pops_.begin(), pops_.begin() + 128);
    pops_.push_back({line, beat, b.id, planned});
    // A heart pops as one.
    if (Bubble* o = find(b.mate); o && o->pop < 0) startPop(*o, line, beat, planned, mix64(h ^ 0x6d617465ull));
}

void Sim::visitLine(std::int64_t k, double beatAt, const Clock& clock, const Controls& c, double /*frac*/) {
    ++tally_.lines;
    if (lines_.size() >= 256) lines_.erase(lines_.begin(), lines_.begin() + 128);
    lines_.push_back(k);
    std::uint64_t h = mix64(settings_.seed * 0x9e3779b97f4a7c15ull ^ std::uint64_t(k) * 0xd6e8feb86659fd93ull);
    const double build = settings_.reacts.build ? clampFinite(clock.build, 0.0, 1.0, 0.0) : 0.0;
    const double drop = clampFinite(clock.drop, 0.0, 1.0, 0.0);
    const bool beatLine = ((k % 4) + 4) % 4 == 0;
    bool barLine = false;
    if (beatLine) {
        const double bar = clock.bar + (double(k) / 4.0 - beatAt) / 4.0;
        barLine = std::fabs(bar - std::round(bar)) < 0.02;
    }
    auto count = [&](double expected, double hi) {
        expected = clampFinite(expected, 0.0, hi, 0.0);
        const double f = std::floor(expected);
        return int(f) + (rand01(h) < expected - f ? 1 : 0);
    };
    if (drop > 0.5 && lastDrop_ <= 0.5) dropArmed_ = true;
    lastDrop_ = drop;
    // A bar's puff: Blow bubbles (more as a build rises), released over the bar's first 16ths. Blow 0 stops it at
    // once (the bubble machine switched off mid-puff blew on for a couple of beats).
    if (!(clampFinite(c.blow, 0.0, 64.0, 6.0) > 0)) queue_ = 0;
    if (barLine) queue_ = std::min(64, queue_ + count(clampFinite(c.blow, 0.0, 64.0, 6.0) * (1.0 + 2.0 * tremble_), 64.0));
    if (queue_ > 0) {
        const int n = std::min(queue_, 1 + queue_ / 6);
        blow(k, n, false, c, h);
        queue_ -= n;
    }
    if (!beatLine) return;
    if (settings_.kind != Kind::Soap) {
        // Gems that leave: those past their Life start fading out on this beat line.
        if (settings_.leaves) {
            const double life = clampFinite(c.life, 1.0, 4096.0, 32.0);
            for (Bubble& b : bubbles_)
                if (b.popLine == 0 && b.grow >= 1 && double(k - b.bornLine) / 4.0 >= life) b.popLine = b.planLine = k;
        }
        // The ruby never pops: a drop flares it and kicks its turn (no burst: there is one stone).
        if (dropArmed_) {
            dropArmed_ = false;
            if (!settings_.reacts.dropBurst) return;
            ++tally_.bursts;
            flare_ = 1.0;
            for (Bubble& b : bubbles_) b.spinV += (b.spinV < 0 ? -1.0 : 1.0) * 2.5;
        }
        return;
    }
    // 1. The pops planned for this line (and any overdue). A plan far ahead (the clock jumped back) is re-planned.
    for (Bubble& b : bubbles_) {
        if (b.pop >= 0 || b.popLine == 0) continue;
        if (b.popLine <= k) {
            startPop(b, k, curBeat_, true, mix64(h ^ b.id));
        } else if (b.popLine > k + 8) {
            b.popLine = k + 4;
            b.planLine = k;
        }
    }
    // 2. A drop: many pop at once (no warning) and a burst blows in.
    if (dropArmed_) {
        dropArmed_ = false;
        ++tally_.bursts;
        pick_.clear();
        for (std::size_t i = 0; settings_.reacts.dropPops && i < bubbles_.size(); ++i)
            if (bubbles_[i].pop < 0 && bubbles_[i].grow >= 1) pick_.push_back(std::uint32_t(i));
        const int n = int(std::ceil(0.6 * double(pick_.size())));
        for (int i = 0; i < n && !pick_.empty(); ++i) {
            const std::size_t j = std::size_t(rand01(h) * double(pick_.size())) % pick_.size();
            Bubble& b = bubbles_[pick_[j]];
            startPop(b, k, curBeat_, false, mix64(h ^ b.id));
            ++tally_.dropPops;
            pick_[j] = pick_.back();
            pick_.pop_back();
        }
        // The burst (Reactions::dropBurst), more of what is being blown: none while Blow is 0 (the bubble machine
        // switched off).
        if (const double blowRate = clampFinite(c.blow, 0.0, 64.0, 6.0); settings_.reacts.dropBurst && blowRate > 0)
            blow(k, count(2.0 * blowRate + 4.0, double(kMaxPerLine)), true, c, h);
    }
    // 3. Plan the next beat's pops: Pop of them (fewer while a build holds its breath), every bubble past its Life,
    //    and the extras over Max (a burst may overfill it), the oldest first with a seeded jitter.
    pick_.clear();
    int alive = 0, planned = 0;
    for (std::size_t i = 0; i < bubbles_.size(); ++i) {
        const Bubble& b = bubbles_[i];
        if (b.pop >= 0) continue;
        ++alive;
        if (b.popLine != 0) {
            ++planned;
            continue;
        }
        if (b.grow >= 1) pick_.push_back(std::uint32_t(i));
    }
    const double life = clampFinite(c.life, 1.0, 4096.0, 32.0);
    int want = count(clampFinite(c.pop, 0.0, 16.0, 1.0) * (1.0 - 0.6 * build), 16.0);
    want = std::max(want, alive - planned - settings_.maxBubbles);
    std::uint64_t jh = h;
    auto score = [&](const Bubble& b) {
        std::uint64_t q = mix64(jh ^ b.id);
        const double beats = double(k - b.bornLine) / 4.0;
        return beats * (0.6 + 0.8 * rand01(q));
    };
    for (std::uint32_t i : pick_) {
        Bubble& b = bubbles_[i];
        if (double(k - b.bornLine) / 4.0 >= life) {
            b.popLine = k + 4;
            b.planLine = k;
        }
    }
    std::sort(pick_.begin(), pick_.end(), [&](std::uint32_t a, std::uint32_t b) {
        const double sa = score(bubbles_[a]), sb = score(bubbles_[b]);
        return sa != sb ? sa > sb : bubbles_[a].id < bubbles_[b].id;
    });
    for (std::uint32_t i : pick_) {
        if (want <= 0) break;
        Bubble& b = bubbles_[i];
        if (b.popLine == 0) {
            b.popLine = k + 4;
            b.planLine = k;
        }
        --want;
    }
    // A heart's halves pop together: the other half drains with it.
    for (Bubble& b : bubbles_) {
        if (b.pop >= 0 || b.popLine == 0 || b.mate == 0) continue;
        Bubble* o = find(b.mate);
        if (o && o->pop < 0 && o->popLine == 0) {
            o->popLine = b.popLine;
            o->planLine = b.planLine;
        }
    }
}

void Sim::substep(const Controls& c) {
    const double h = kSubstep;
    const double t = double(done_) * kSubstep;
    const double air = 0.15 * clampFinite(c.air, 0.0, 8.0, 1.0) * (1.0 - 0.6 * calm_);
    const double rise = 0.04 * clampFinite(c.rise, -4.0, 8.0, 1.0) * (1.0 - 0.5 * calm_);
    // Wind: a breeze whose heading and strength wander slowly (seeded), so the drift is not always up.
    double wx = 0, wy = 0;
    if (const double wind = clampFinite(c.wind, 0.0, 4.0, 0.0); wind > 0) {
        const double s = double(seed32_ % 1000u) * 0.0137;
        const double head = s * 7.0 + 2.1 * std::sin(t * 0.043 + s) + 1.3 * std::sin(t * 0.027 + 2.0 * s);
        const double gust = 0.65 + 0.35 * std::sin(t * 0.11 + 3.0 * s);
        wx = 0.07 * wind * gust * std::cos(head);
        wy = 0.07 * wind * gust * std::sin(head);
    }
    const double A = aspect_;
    const bool edge = settings_.source == Source::Edge;
    const bool side = settings_.source == Source::Side || settings_.source == Source::Sides;
    const Kind kind = settings_.kind;
    // How far each planned pop is (its film drains black from the top over the beat before it).
    const double lineF = curBeat_ * 4.0;
    for (Bubble& b : bubbles_) {
        if (b.pop >= 0 || (settings_.leaves && kind != Kind::Soap)) continue;  // (a leaving gem's doom: its fade)
        if (b.popLine == 0) {
            b.doom = 0;
            continue;
        }
        const double span = std::max(1.0, double(b.popLine - b.planLine));
        b.doom = clampFinite((lineF - double(b.planLine)) / span, 0.0, 1.0, 0.0);
    }
    for (Bubble& b : bubbles_) {
        b.age += h;
        if (b.grow < 1) b.grow = std::min(1.0, b.grow + h / kInflateSeconds);
        b.x += b.vx * h;
        b.y += b.vy * h;
        if (b.pop >= 0) {
            b.pop += h;
            continue;
        }
        if (kind == Kind::Ruby && settings_.leaves) {
            // A gem that leaves (the guests'): rises on the air like a soap bubble of its size, soft walls at the
            // sides only; once its fade has started it fades out over kGemFadeSeconds, rising a little quicker.
            if (b.popLine != 0) b.doom = std::min(1.0, b.doom + h / kGemFadeSeconds);
            double ax, ay;
            airAt(b.x, b.y, t, seed32_, ax, ay);
            const double size = std::clamp(b.r / (55.0 * kPx), 0.2, 8.0);
            const double tx = ax * air * 0.6 + wx,
                         ty = ay * air * 0.6 + wy - rise * (0.8 + 0.2 * std::min(size, 2.0)) * (1.0 + 0.5 * b.doom);
            const double k = 1.0 - std::exp(-h / std::clamp(std::sqrt(size), 0.3, 3.0));
            b.vx += (tx - b.vx) * k;
            b.vy += (ty - b.vy) * k;
            const double rd = drawnRadius(b);
            if (b.x < rd) b.vx += (rd - b.x) * 8.0 * h;
            if (b.x > A - rd) b.vx -= (b.x - (A - rd)) * 8.0 * h;
        } else if (kind == Kind::Ruby) {
            // The gem: drifts slowly on the air, kept well inside the frame, turning (a kick from a drop settles back
            // over a few seconds) and rocking a little.
            double ax, ay;
            airAt(b.x, b.y, t, seed32_, ax, ay);
            const double tx = ax * air * 0.35 + wx * 0.5, ty = ay * air * 0.35 + wy * 0.5;
            const double k = 1.0 - std::exp(-h / 2.0);
            b.vx += (tx - b.vx) * k;
            b.vy += (ty - b.vy) * k;
            const double m = drawnRadius(b) * 1.25;
            if (b.x < m) b.vx += (m - b.x) * 4.0 * h;
            if (b.x > A - m) b.vx -= (b.x - (A - m)) * 4.0 * h;
            if (b.y < m) b.vy += (m - b.y) * 4.0 * h;
            if (b.y > 1.0 - m) b.vy -= (b.y - (1.0 - m)) * 4.0 * h;
        }
        if (kind == Kind::Ruby) {
            const double base = (b.spinV < 0 ? -1.0 : 1.0) * (settings_.leaves ? 1.1 : 0.38);
            b.spinV += (base - b.spinV) * (1.0 - std::exp(-h / 2.5));
            b.spin = std::fmod(b.spin + b.spinV * h * (1.0 + 0.6 * tremble_), 2 * kPi);
            b.roll = 0.14 * std::sin(0.45 * t + b.rollV) + 0.05 * std::sin(1.1 * t + 2.0 * b.rollV);
            continue;
        }
        const double rd = drawnRadius(b);
        double ax, ay;
        airAt(b.x, b.y, t, seed32_, ax, ay);
        const double size = std::clamp(b.r / (55.0 * kPx), 0.2, 8.0);
        const double tx = ax * air + wx, ty = ay * air + wy - rise * (0.8 + 0.2 * std::min(size, 2.0));
        const double tau = std::clamp(1.0 * std::sqrt(size), 0.3, 3.0);
        const double k = 1.0 - std::exp(-h / tau);
        b.vx += (tx - b.vx) * k;
        b.vy += (ty - b.vy) * k;
        // Soft walls at the sides and the bottom (the edge source's bubbles come up from below it); the top is open.
        if (b.x < rd) b.vx += (rd - b.x) * 8.0 * h;
        if (b.x > A - rd) b.vx -= (b.x - (A - rd)) * 8.0 * h;
        if (!edge && b.y > 1.0 - rd) b.vy -= (b.y - (1.0 - rd)) * 8.0 * h;
        // Shape modes: damped oscillators kicked by the air, a build's tremble and a coming pop.
        const double f2 = modeHz(rd);
        const double base = 0.012 * clampFinite(c.air, 0.0, 8.0, 1.0) + 0.05 * tremble_ + 0.025 * b.doom;
        for (int m = 0; m < 4; ++m) {
            const double f = m < 2 ? f2 : std::min(14.0, f2 * 2.24);
            const double w = 2 * kPi * f, zeta = 0.12;
            const double rate = m < 2 ? 1.7 : 2.9;
            const double drive = base * (m < 2 ? 1.0 : 0.6) *
                                 (2.0 * valueNoise(t * rate * (1.0 + 2.0 * tremble_), double(b.id % 4093) * 3.7 + m * 11.0,
                                                   seed32_ ^ 0x6d6f6465u) -
                                  1.0);
            b.modeV[std::size_t(m)] += h * (-w * w * (b.mode[std::size_t(m)] - drive) - 2 * zeta * w * b.modeV[std::size_t(m)]);
            b.mode[std::size_t(m)] = std::clamp(b.mode[std::size_t(m)] + h * b.modeV[std::size_t(m)], -0.12, 0.12);
        }
    }
    // Contacts: bonded pairs settle where their films meet at 120 degrees; others bounce softly (or stick, seeded).
    const std::size_t n = bubbles_.size();
    for (std::size_t i = 0; i < n; ++i) {
        Bubble& a = bubbles_[i];
        if (a.pop >= 0) continue;
        const double ra = drawnRadius(a);
        for (std::size_t j = i + 1; j < n; ++j) {
            Bubble& b = bubbles_[j];
            if (b.pop >= 0) continue;
            const double rb = drawnRadius(b);
            double dx = b.x - a.x, dy = b.y - a.y;
            const double d2 = dx * dx + dy * dy;
            const double reach = ra + rb;
            if (d2 >= reach * reach * 1.44 && a.mate != b.id) continue;  // a heart's halves are always held
            double d = std::sqrt(d2);
            if (d < 1e-9) {
                dx = 1;
                dy = 0;
                d = 1e-9;
            } else {
                dx /= d;
                dy /= d;
            }
            const double ma = ra * ra, mb = rb * rb, wa = mb / (ma + mb), wb = ma / (ma + mb);
            const double dv = (b.vx - a.vx) * dx + (b.vy - a.vy) * dy;
            bool bonded = false;
            for (auto id : a.bond) bonded = bonded || id == b.id;
            if (bonded) {
                const double target = std::sqrt(std::max(ra * ra + rb * rb - ra * rb, 1e-12));
                const double err = d - target;
                if (d > 1.05 * (ra + rb) && a.mate != b.id) {  // torn apart by the air (a heart holds: it inflates as one)
                    unbond(a, b.id);
                    unbond(b, a.id);
                    continue;
                }
                const double imp = (40.0 * err + 6.0 * dv) * h;
                a.vx += dx * imp * wa;
                a.vy += dy * imp * wa;
                b.vx -= dx * imp * wb;
                b.vy -= dy * imp * wb;
                if (a.mate == b.id) {
                    // A heart stays nearly upright: its halves level, swaying a little (seeded, slow).
                    const double tilt = 0.16 * std::sin(t * 0.55 + double(std::min(a.id, b.id) % 97) * 1.7);
                    double ang = std::atan2(dy, dx);
                    if (ang > 0.5 * kPi) ang -= kPi;
                    if (ang < -0.5 * kPi) ang += kPi;
                    const double px = -dy, py = dx;  // the way b moves to turn the pair (y down: clockwise on screen)
                    const double vt = (b.vx - a.vx) * px + (b.vy - a.vy) * py;
                    const double turn = (-160.0 * (ang - tilt) * d - 10.0 * vt) * h;
                    a.vx -= px * turn * wa;
                    a.vy -= py * turn * wa;
                    b.vx += px * turn * wb;
                    b.vy += py * turn * wb;
                }
                continue;
            }
            if (d >= reach) continue;
            // Stick? Once per pair (seeded), only when they meet gently and both have room for another wall.
            if (kind == Kind::Soap && a.mate == 0 && b.mate == 0 && a.grow >= 1 && b.grow >= 1 && a.bonds() < kMaxBonds && b.bonds() < kMaxBonds && std::fabs(dv) < 0.2) {
                std::uint64_t ph = mix64(settings_.seed ^ (std::uint64_t(std::min(a.id, b.id)) << 32 | std::max(a.id, b.id)));
                if (rand01(ph) < settings_.cluster) {
                    for (auto& s : a.bond)
                        if (s == 0) {
                            s = b.id;
                            break;
                        }
                    for (auto& s : b.bond)
                        if (s == 0) {
                            s = a.id;
                            break;
                        }
                    ++tally_.bonds;
                    continue;
                }
            }
            // A soft bounce: push apart by the overlap, lose most of the approach.
            const double o = reach - d;
            double imp = o * 30.0 * h;
            if (dv < 0) imp += -dv * 0.6;
            a.vx -= dx * imp * wa;
            a.vy -= dy * imp * wa;
            b.vx += dx * imp * wb;
            b.vy += dy * imp * wb;
            if (kind != Kind::Soap) continue;  // a gem keeps its shape
            // Both squash along the contact (n = 2 mode).
            const double phi = std::atan2(dy, dx);
            // (A force towards a squash of a quarter of the overlap: the mode's spring, so it holds while they touch and rings
            // when they part.)
            for (Bubble* p : {&a, &b}) {
                const double rp = p == &a ? ra : rb;
                const double w = 2 * kPi * modeHz(rp);
                const double sq = 0.25 * std::min(0.2, o / std::max(1e-6, rp));
                p->modeV[0] -= h * w * w * sq * std::cos(2 * phi);
                p->modeV[1] -= h * w * w * sq * std::sin(2 * phi);
            }
        }
    }
    // Droplets: fly, fall, fade.
    for (Droplet& d : droplets_) {
        d.age += h;
        if (d.age <= 0) continue;
        d.vy += 1.4 * h;
        const double drag = std::exp(-1.5 * h);
        d.vx *= drag;
        d.vy *= drag;
        d.x += d.vx * h;
        d.y += d.vy * h;
    }
    droplets_.erase(std::remove_if(droplets_.begin(), droplets_.end(),
                                   [&](const Droplet& d) {
                                       return d.age > d.life || d.y > 1.05 || d.x < -0.05 || d.x > A + 0.05 ||
                                              !std::isfinite(d.x) || !std::isfinite(d.y);
                                   }),
                    droplets_.end());
    // Gone: popped, or drifted out of the frame.
    bool any = false;
    for (Bubble& b : bubbles_) {
        const double rd = drawnRadius(b);
        // Src side: new bubbles come in from off their side of the frame.
        const bool entering = side && b.age < 2.0;
        const bool out = b.y + rd < -0.01 ||
                         (!entering && (b.x + rd < -0.02 || b.x - rd > A + 0.02)) ||
                         b.y - rd > (edge ? 1.0 + 3.0 * b.r : 1.02) || !std::isfinite(b.x) || !std::isfinite(b.y);
        const bool faded = settings_.leaves && kind != Kind::Soap && b.popLine != 0 && b.doom >= 1.0;
        if (b.pop >= kPopSeconds || out || faded) {
            if (out && b.pop < 0) ++tally_.exited;
            else if (faded) ++tally_.faded;
            b.r = 0;
            any = true;
        }
    }
    if (any) {
        bubbles_.erase(std::remove_if(bubbles_.begin(), bubbles_.end(), [](const Bubble& b) { return !(b.r > 0); }),
                       bubbles_.end());
        for (Bubble& b : bubbles_)
            for (auto& id : b.bond)
                if (id != 0) {
                    const Bubble* o = find(id);
                    if (!o || (o->pop >= 0 && b.pop < 0)) {
                        id = 0;
                        ++tally_.unbonds;
                    }
                }
        for (Bubble& b : bubbles_)
            if (b.mate != 0 && !find(b.mate)) b.mate = 0;
    }
}

void Sim::step(double t, const Controls& c, const Clock& clock) {
    lastDt_ = 0;
    controls_.blow = clampFinite(c.blow, 0.0, 64.0, 6.0);
    controls_.size = clampFinite(c.size, 4.0, 400.0, 55.0);
    controls_.pop = clampFinite(c.pop, 0.0, 16.0, 1.0);
    controls_.life = clampFinite(c.life, 1.0, 4096.0, 32.0);
    controls_.air = clampFinite(c.air, 0.0, 8.0, 1.0);
    controls_.rise = clampFinite(c.rise, -4.0, 8.0, 1.0);
    controls_.wind = clampFinite(c.wind, 0.0, 4.0, 0.0);
    // The beat: the clock while it is on (junk clamped), else 120 BPM from the start.
    const double age = std::isfinite(t) ? std::clamp(t - start_, 0.0, 1e8) : simTime();
    const bool on = clock.on && std::isfinite(clock.beat) && std::fabs(clock.beat) < 1e9;
    Clock clk = clock;
    if (!on) {
        clk.beat = 2.0 * age;
        clk.bar = clk.beat / 4.0;
        clk.phrase = clk.bar / 16.0;
    } else {
        clk.bar = clampFinite(clock.bar, -1e9, 1e9, clock.beat / 4.0);
        clk.phrase = clampFinite(clock.phrase, -1e9, 1e9, clk.bar / 16.0);
    }
    clk.build = clampFinite(clock.build, 0.0, 1.0, 0.0);
    clk.drop = clampFinite(clock.drop, 0.0, 1.0, 0.0);
    // A build: more bubbles, trembling (rising with it); a breakdown's start: slow and big.
    tremble_ = settings_.reacts.build ? clk.build * clk.build : 0.0;
    calm_ = settings_.reacts.breakdown ? std::min(1.0, 4.0 * clk.build) * (1.0 - clk.build * clk.build) : 0.0;
    const double beatNow = clk.beat;
    const auto target = std::int64_t(std::floor(age / kSubstep));
    const auto lineNow = std::int64_t(std::floor(beatNow * 4.0));
    if (first_) {
        first_ = false;
        done_ = target;
        lastBeat_ = beatNow;
        nextLine_ = lineNow + 1;
        lastDrop_ = clk.drop;
    }
    // Lines: bounded catch-up; a clock that jumped back (or far ahead) re-bases.
    if (lineNow < nextLine_ - 8) nextLine_ = lineNow + 1;
    if (lineNow - nextLine_ + 1 > kMaxLines) nextLine_ = lineNow - kMaxLines + 1;
    std::int64_t n = target - done_;
    if (n < 0) {
        done_ = target;
        n = 0;
    }
    if (n > kMaxCatchUp) {
        done_ = target - kMaxCatchUp;
        n = kMaxCatchUp;
    }
    const double b0 = std::fabs(beatNow - lastBeat_) < 64.0 ? lastBeat_ : beatNow;
    for (std::int64_t i = 1; i <= n; ++i) {
        // Without a clock the beat is a function of the substep alone (the same at any frame rate).
        const double b = on ? b0 + (beatNow - b0) * double(i) / double(n) : 2.0 * double(done_ + 1) * kSubstep;
        curBeat_ = b;
        const auto upTo = std::int64_t(std::floor(b * 4.0));
        while (nextLine_ <= upTo) {
            visitLine(nextLine_, b, clk, controls_, 0.0);
            ++nextLine_;
        }
        substep(controls_);
        ++done_;
    }
    lastBeat_ = beatNow;
    lastDt_ = double(n) * kSubstep;
    // Ruby: the heartbeat on the beat clock (lub on the beat, dub .2 beat later) and the flare's fade.
    {
        const double f = beatNow - std::floor(beatNow);
        pulse_ = std::exp(-f * 12.0) + (f > 0.2 ? 0.6 * std::exp(-(f - 0.2) * 12.0) : 0.0);
        if (!std::isfinite(pulse_)) pulse_ = 0;
        flare_ *= std::exp(-lastDt_ / 0.45);
    }
}

}  // namespace reforce::engine::bubbles
