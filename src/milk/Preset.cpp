// One MilkDrop preset, CPU side (see Preset.hpp). The formulas follow MilkDrop 2 as projectM implements it
// (PerPixelMesh, Waveform/Waveforms, CustomWaveform, CustomShape, Border, DarkenCenter, MotionVectors, VideoEcho).
#include "milk/Preset.hpp"

#include <algorithm>
#include <random>
#include <cmath>
#include <cstddef>

namespace reforce::milk {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kQ = 32;
constexpr int kT = 8;
constexpr int kWaveMaxPoints = 512;

// MilkDrop's float -> D3DCOLOR channel: (int)(x * 255) & 0xFF, the product at single precision (MilkDrop's FPU
// setting), truncated toward zero and wrapping around (x86: an out-of-range conversion gives 0x80000000, low byte 0).
float d3dColor(double x) {
    const float v = float(x * 255.0);
    if (!(std::fabs(v) < 2147483648.0f)) return 0.0f;
    return float(int(v) & 0xFF) / 255.0f;
}

// Wraps a color channel into [0, 256/255) (projectM's Color::Modulo, its take on the D3DCOLOR conversion).
float clampColor(double x) { return x > 0.0 ? float(std::min(x, 1.0)) : 0.0f; }
float wrapColor(double x) {
    const float m = 256.0f / 255.0f;
    return std::fmod(std::fmod(float(x), m) + m, m);
}

// The (x, y) cubic smoothing MilkDrop applies to waves: one extra point between every two (2n - 1 points).
template <class P>
void smoothWave(const std::vector<P>& in, std::vector<P>& out) {
    constexpr float c1 = -0.15f, c2 = 1.15f, c3 = 1.15f, c4 = -0.15f;
    constexpr float inv = 1.0f / (c1 + c2 + c3 + c4);
    out.clear();
    const std::size_t n = in.size();
    if (n == 0) return;
    out.reserve(n * 2 - 1);
    std::size_t below = 0, above2 = 1;
    for (std::size_t i = 0; i + 1 < n; ++i) {
        const std::size_t above = above2;
        above2 = std::min(n - 1, i + 2);
        out.push_back(in[i]);
        P mid = in[i];
        mid.x = (c1 * in[below].x + c2 * in[i].x + c3 * in[above].x + c4 * in[above2].x) * inv;
        mid.y = (c1 * in[below].y + c2 * in[i].y + c3 * in[above].y + c4 * in[above2].y) * inv;
        out.push_back(mid);
        below = i;
    }
    out.push_back(in[n - 1]);
}

struct Pt {
    float x, y;
    float r = 1, g = 1, b = 1, a = 1;
};

std::string qName(int i) { return "q" + std::to_string(i + 1); }
std::string tName(int i) { return "t" + std::to_string(i + 1); }

}  // namespace

// --- PresetBase -----------------------------------------------------------------------------------------------------

PresetBase PresetBase::from(const PresetFile& f) {
    PresetBase b;
    b.decay = f.getFloat("fDecay", b.decay);
    b.gammaAdj = f.getFloat("fGammaAdj", b.gammaAdj);
    b.videoEchoZoom = f.getFloat("fVideoEchoZoom", b.videoEchoZoom);
    b.videoEchoAlpha = f.getFloat("fVideoEchoAlpha", b.videoEchoAlpha);
    b.videoEchoOrientation = f.getInt("nVideoEchoOrientation", b.videoEchoOrientation);
    b.redBlueStereo = f.getBool("bRedBlueStereo", b.redBlueStereo);
    b.brighten = f.getBool("bBrighten", b.brighten);
    b.darken = f.getBool("bDarken", b.darken);
    b.solarize = f.getBool("bSolarize", b.solarize);
    b.invert = f.getBool("bInvert", b.invert);
    b.shader = f.getFloat("fShader", b.shader);
    b.blur1Min = f.getFloat("b1n", b.blur1Min);
    b.blur2Min = f.getFloat("b2n", b.blur2Min);
    b.blur3Min = f.getFloat("b3n", b.blur3Min);
    b.blur1Max = f.getFloat("b1x", b.blur1Max);
    b.blur2Max = f.getFloat("b2x", b.blur2Max);
    b.blur3Max = f.getFloat("b3x", b.blur3Max);
    b.blur1EdgeDarken = f.getFloat("b1ed", b.blur1EdgeDarken);
    b.waveMode = f.getInt("nWaveMode", b.waveMode);
    b.additiveWaves = f.getBool("bAdditiveWaves", b.additiveWaves);
    b.waveDots = f.getBool("bWaveDots", b.waveDots);
    b.waveThick = f.getBool("bWaveThick", b.waveThick);
    b.modWaveAlphaByVolume = f.getBool("bModWaveAlphaByVolume", b.modWaveAlphaByVolume);
    b.maximizeWaveColor = f.getBool("bMaximizeWaveColor", b.maximizeWaveColor);
    b.waveAlpha = f.getFloat("fWaveAlpha", b.waveAlpha);
    b.waveScale = f.getFloat("fWaveScale", b.waveScale);
    b.waveSmoothing = f.getFloat("fWaveSmoothing", b.waveSmoothing);
    b.waveParam = f.getFloat("fWaveParam", b.waveParam);
    b.modWaveAlphaStart = f.getFloat("fModWaveAlphaStart", b.modWaveAlphaStart);
    b.modWaveAlphaEnd = f.getFloat("fModWaveAlphaEnd", b.modWaveAlphaEnd);
    b.waveR = f.getFloat("wave_r", b.waveR);
    b.waveG = f.getFloat("wave_g", b.waveG);
    b.waveB = f.getFloat("wave_b", b.waveB);
    b.waveX = f.getFloat("wave_x", b.waveX);
    b.waveY = f.getFloat("wave_y", b.waveY);
    b.mvX = f.getFloat("nMotionVectorsX", b.mvX);
    b.mvY = f.getFloat("nMotionVectorsY", b.mvY);
    b.mvDX = f.getFloat("mv_dx", b.mvDX);
    b.mvDY = f.getFloat("mv_dy", b.mvDY);
    b.mvL = f.getFloat("mv_l", b.mvL);
    b.mvR = f.getFloat("mv_r", b.mvR);
    b.mvG = f.getFloat("mv_g", b.mvG);
    b.mvB = f.getFloat("mv_b", b.mvB);
    b.mvA = f.getBool("bMotionVectorsOn", false) ? 1.0f : 0.0f;
    b.mvA = f.getFloat("mv_a", b.mvA);
    b.zoom = f.getFloat("zoom", b.zoom);
    b.rot = f.getFloat("rot", b.rot);
    b.cx = f.getFloat("cx", b.cx);
    b.cy = f.getFloat("cy", b.cy);
    b.dx = f.getFloat("dx", b.dx);
    b.dy = f.getFloat("dy", b.dy);
    b.warp = f.getFloat("warp", b.warp);
    b.sx = f.getFloat("sx", b.sx);
    b.sy = f.getFloat("sy", b.sy);
    b.texWrap = f.getBool("bTexWrap", b.texWrap);
    b.darkenCenter = f.getBool("bDarkenCenter", b.darkenCenter);
    b.warpAnimSpeed = f.getFloat("fWarpAnimSpeed", b.warpAnimSpeed);
    b.warpScale = f.getFloat("fWarpScale", b.warpScale);
    b.zoomExponent = f.getFloat("fZoomExponent", b.zoomExponent);
    b.obSize = f.getFloat("ob_size", b.obSize);
    b.obR = f.getFloat("ob_r", b.obR);
    b.obG = f.getFloat("ob_g", b.obG);
    b.obB = f.getFloat("ob_b", b.obB);
    b.obA = f.getFloat("ob_a", b.obA);
    b.ibSize = f.getFloat("ib_size", b.ibSize);
    b.ibR = f.getFloat("ib_r", b.ibR);
    b.ibG = f.getFloat("ib_g", b.ibG);
    b.ibB = f.getFloat("ib_b", b.ibB);
    b.ibA = f.getFloat("ib_a", b.ibA);
    b.presetVersion = f.getInt("MILKDROP_PRESET_VERSION", b.presetVersion);
    if (b.presetVersion < 200) {
        b.warpShaderVersion = b.compShaderVersion = 0;
    } else if (b.presetVersion == 200) {
        b.warpShaderVersion = b.compShaderVersion = f.getInt("PSVERSION", b.warpShaderVersion);
    } else {
        b.warpShaderVersion = f.getInt("PSVERSION_WARP", b.warpShaderVersion);
        b.compShaderVersion = f.getInt("PSVERSION_COMP", b.compShaderVersion);
    }
    return b;
}

// --- Impl -----------------------------------------------------------------------------------------------------------

namespace {

// The variables every context reads (set from the frame before each run).
struct Common {
    double *time, *fps, *frame, *progress, *bass, *mid, *treb, *bassAtt, *midAtt, *trebAtt;
    void bind(eel::Context& c) {
        time = c.var("time");
        fps = c.var("fps");
        frame = c.var("frame");
        progress = c.var("progress");
        bass = c.var("bass");
        mid = c.var("mid");
        treb = c.var("treb");
        bassAtt = c.var("bass_att");
        midAtt = c.var("mid_att");
        trebAtt = c.var("treb_att");
    }
    void load(const FrameInput& in, const AudioData& a) const {
        *time = in.time;
        *fps = in.fps;
        *frame = in.frame;
        *progress = in.progress;
        *bass = a.bass;
        *mid = a.mid;
        *treb = a.treb;
        *bassAtt = a.bassAtt;
        *midAtt = a.midAtt;
        *trebAtt = a.trebAtt;
    }
};

// A named variable of the per-frame context tied to a float of the preset's state.
struct FrameVar {
    double* p;
    float PresetBase::*f;
};

struct CustomWave {
    // file values
    bool enabled = false;
    int samples = kWaveMaxPoints, sep = 0;
    float scaling = 1.0f, smoothing = 0.5f, r = 1, g = 1, b = 1, a = 1;
    bool spectrum = false, useDots = false, drawThick = false, additive = false;

    std::unique_ptr<eel::Context> pf, pp;
    eel::Program init, perFrame, perPoint;
    Common pfCommon{}, ppCommon{};
    std::array<double*, kQ> pfQ{}, ppQ{};
    std::array<double*, kT> pfT{}, ppT{};
    std::array<double, kT> tInit{};
    double *pfR{}, *pfG{}, *pfB{}, *pfA{}, *pfSamples{};
    double *ppSample{}, *ppV1{}, *ppV2{}, *ppX{}, *ppY{}, *ppR{}, *ppG{}, *ppB{}, *ppA{};
};

struct CustomShape {
    bool enabled = false;
    int sides = 4, instances = 1;
    bool additive = false, thickOutline = false, textured = false;
    float x = 0.5f, y = 0.5f, rad = 0.1f, ang = 0.0f, texAng = 0.0f, texZoom = 1.0f;
    float r = 1, g = 0, b = 0, a = 1, r2 = 0, g2 = 1, b2 = 0, a2 = 0;
    float borderR = 1, borderG = 1, borderB = 1, borderA = 0;

    std::unique_ptr<eel::Context> ctx;
    eel::Program init, perFrame;
    Common common{};
    std::array<double*, kQ> q{};
    std::array<double*, kT> t{};
    std::array<double, kT> tInit{};
    double *vx{}, *vy{}, *vrad{}, *vang{}, *vtexAng{}, *vtexZoom{}, *vsides{}, *vtextured{}, *vinstance{},
        *vnumInst{}, *vadditive{}, *vthick{}, *vr{}, *vg{}, *vb{}, *va{}, *vr2{}, *vg2{}, *vb2{}, *va2{},
        *vborderR{}, *vborderG{}, *vborderB{}, *vborderA{};
};

}  // namespace

struct Preset::Impl {
    eel::Globals globals;

    // per-frame
    eel::Context pf{&globals};
    eel::Program pfInit, pfCode;
    Common pfCommon{};
    std::vector<FrameVar> frameVars;  // base-state values, reset every frame
    double *b1n{}, *b2n{}, *b3n{}, *b1x{}, *b2x{}, *b3x{}, *b1ed{};
    double *zoomexp{}, *waveMode{}, *waveUseDots{}, *waveThick{}, *waveAdditive{}, *waveBrighten{}, *darkenCenter{},
        *wrap{}, *invert{}, *brighten{}, *darken{}, *solarize{}, *echoOrient{}, *meshx{}, *meshy{}, *pixelsx{},
        *pixelsy{}, *aspectx{}, *aspecty{};
    std::array<double*, kQ> pfQ{};
    std::array<double, kQ> qInit{};
    // read back after the per-frame code
    double *zoom{}, *rot{}, *warp{}, *cx{}, *cy{}, *dx{}, *dy{}, *sx{}, *sy{}, *decay{}, *waveA{}, *waveR{},
        *waveG{}, *waveB{}, *waveX{}, *waveY{}, *waveMystery{}, *obSize{}, *obR{}, *obG{}, *obB{}, *obA{}, *ibSize{},
        *ibR{}, *ibG{}, *ibB{}, *ibA{}, *mvX{}, *mvY{}, *mvDX{}, *mvDY{}, *mvL{}, *mvR{}, *mvG{}, *mvB{}, *mvA{},
        *echoZoom{}, *echoAlpha{}, *gamma{};

    // per-pixel (per-vertex)
    eel::Context pp{&globals};
    eel::Program ppCode;
    Common ppCommon{};
    std::array<double*, kQ> ppQ{};
    double *ppX{}, *ppY{}, *ppRad{}, *ppAng{}, *ppZoom{}, *ppZoomExp{}, *ppRot{}, *ppWarp{}, *ppCx{}, *ppCy{},
        *ppDx{}, *ppDy{}, *ppSx{}, *ppSy{}, *ppMeshx{}, *ppMeshy{}, *ppPixelsx{}, *ppPixelsy{}, *ppAspectx{},
        *ppAspecty{};

    std::array<CustomWave, 4> waves;
    std::array<CustomShape, 4> shapes;

    bool initialized = false;
    std::array<float, 4> hueOffsets{};
    // the previous frame's warp (motion vectors trace back through it)
    int prevMeshX = 0, prevMeshY = 0;
    std::vector<float> prevUV;

    // scratch
    std::vector<Pt> pts, smooth;
    std::array<float, kWaveMaxPoints + 64> pcmL{}, pcmR{};

    eel::Program compile(eel::Context& ctx, const PresetFile& file, const std::string& prefix,
                         std::vector<std::string>& diag) {
        const std::string code = file.code(prefix);
        if (code.empty()) return {};
        eel::Program p = eel::Program::compile(ctx, code);
        if (p.ok()) return p;
        eel::Program joined = eel::Program::compile(ctx, file.code(prefix, ""));  // a name split over two lines
        if (joined.ok()) return joined;
        diag.push_back(prefix + ": " + p.error());
        return {};
    }
};

// --- construction ---------------------------------------------------------------------------------------------------

Preset::Preset(const PresetFile& file, std::uint64_t seed) : base_(PresetBase::from(file)), impl_(std::make_unique<Impl>()) {
    Impl& m = *impl_;
    if (base_.warpShaderVersion > 0) warpShader_ = file.code("warp_");
    if (base_.compShaderVersion > 0) compShader_ = file.code("comp_");

    // per-frame variables
    eel::Context& pf = m.pf;
    // rand(): MilkDrop's seed for a preset started fresh (comparisons with projectM), else a stream of its own.
    m.globals.rng.seed(seed == eel::kMilkDropRandSeed ? eel::kMilkDropRandSeed
                                                      : std::uint32_t(seed ^ (seed >> 32)) ^ 0x9E3779B9u);
    m.pfCommon.bind(pf);
    auto fv = [&](const char* name, float PresetBase::*f) {
        double* p = pf.var(name);
        m.frameVars.push_back({p, f});
        return p;
    };
    m.zoom = fv("zoom", &PresetBase::zoom);
    m.rot = fv("rot", &PresetBase::rot);
    m.warp = fv("warp", &PresetBase::warp);
    m.cx = fv("cx", &PresetBase::cx);
    m.cy = fv("cy", &PresetBase::cy);
    m.dx = fv("dx", &PresetBase::dx);
    m.dy = fv("dy", &PresetBase::dy);
    m.sx = fv("sx", &PresetBase::sx);
    m.sy = fv("sy", &PresetBase::sy);
    m.decay = fv("decay", &PresetBase::decay);
    m.waveA = fv("wave_a", &PresetBase::waveAlpha);
    m.waveR = fv("wave_r", &PresetBase::waveR);
    m.waveG = fv("wave_g", &PresetBase::waveG);
    m.waveB = fv("wave_b", &PresetBase::waveB);
    m.waveX = fv("wave_x", &PresetBase::waveX);
    m.waveY = fv("wave_y", &PresetBase::waveY);
    m.waveMystery = fv("wave_mystery", &PresetBase::waveParam);
    m.obSize = fv("ob_size", &PresetBase::obSize);
    m.obR = fv("ob_r", &PresetBase::obR);
    m.obG = fv("ob_g", &PresetBase::obG);
    m.obB = fv("ob_b", &PresetBase::obB);
    m.obA = fv("ob_a", &PresetBase::obA);
    m.ibSize = fv("ib_size", &PresetBase::ibSize);
    m.ibR = fv("ib_r", &PresetBase::ibR);
    m.ibG = fv("ib_g", &PresetBase::ibG);
    m.ibB = fv("ib_b", &PresetBase::ibB);
    m.ibA = fv("ib_a", &PresetBase::ibA);
    m.mvX = fv("mv_x", &PresetBase::mvX);
    m.mvY = fv("mv_y", &PresetBase::mvY);
    m.mvDX = fv("mv_dx", &PresetBase::mvDX);
    m.mvDY = fv("mv_dy", &PresetBase::mvDY);
    m.mvL = fv("mv_l", &PresetBase::mvL);
    m.mvR = fv("mv_r", &PresetBase::mvR);
    m.mvG = fv("mv_g", &PresetBase::mvG);
    m.mvB = fv("mv_b", &PresetBase::mvB);
    m.mvA = fv("mv_a", &PresetBase::mvA);
    m.echoZoom = fv("echo_zoom", &PresetBase::videoEchoZoom);
    m.echoAlpha = fv("echo_alpha", &PresetBase::videoEchoAlpha);
    m.gamma = fv("gamma", &PresetBase::gammaAdj);
    m.b1n = fv("blur1_min", &PresetBase::blur1Min);
    m.b2n = fv("blur2_min", &PresetBase::blur2Min);
    m.b3n = fv("blur3_min", &PresetBase::blur3Min);
    m.b1x = fv("blur1_max", &PresetBase::blur1Max);
    m.b2x = fv("blur2_max", &PresetBase::blur2Max);
    m.b3x = fv("blur3_max", &PresetBase::blur3Max);
    m.b1ed = fv("blur1_edge_darken", &PresetBase::blur1EdgeDarken);
    m.zoomexp = pf.var("zoomexp");
    m.waveMode = pf.var("wave_mode");
    m.waveUseDots = pf.var("wave_usedots");
    m.waveThick = pf.var("wave_thick");
    m.waveAdditive = pf.var("wave_additive");
    m.waveBrighten = pf.var("wave_brighten");
    m.darkenCenter = pf.var("darken_center");
    m.wrap = pf.var("wrap");
    m.invert = pf.var("invert");
    m.brighten = pf.var("brighten");
    m.darken = pf.var("darken");
    m.solarize = pf.var("solarize");
    m.echoOrient = pf.var("echo_orient");
    m.meshx = pf.var("meshx");
    m.meshy = pf.var("meshy");
    m.pixelsx = pf.var("pixelsx");
    m.pixelsy = pf.var("pixelsy");
    m.aspectx = pf.var("aspectx");
    m.aspecty = pf.var("aspecty");
    for (int i = 0; i < kQ; ++i) m.pfQ[std::size_t(i)] = pf.var(qName(i));
    m.pfInit = m.compile(pf, file, "per_frame_init_", diagnostics_);
    m.pfCode = m.compile(pf, file, "per_frame_", diagnostics_);

    // per-pixel variables
    eel::Context& pp = m.pp;
    m.ppCommon.bind(pp);
    m.ppX = pp.var("x");
    m.ppY = pp.var("y");
    m.ppRad = pp.var("rad");
    m.ppAng = pp.var("ang");
    m.ppZoom = pp.var("zoom");
    m.ppZoomExp = pp.var("zoomexp");
    m.ppRot = pp.var("rot");
    m.ppWarp = pp.var("warp");
    m.ppCx = pp.var("cx");
    m.ppCy = pp.var("cy");
    m.ppDx = pp.var("dx");
    m.ppDy = pp.var("dy");
    m.ppSx = pp.var("sx");
    m.ppSy = pp.var("sy");
    m.ppMeshx = pp.var("meshx");
    m.ppMeshy = pp.var("meshy");
    m.ppPixelsx = pp.var("pixelsx");
    m.ppPixelsy = pp.var("pixelsy");
    m.ppAspectx = pp.var("aspectx");
    m.ppAspecty = pp.var("aspecty");
    for (int i = 0; i < kQ; ++i) m.ppQ[std::size_t(i)] = pp.var(qName(i));
    m.ppCode = m.compile(pp, file, "per_pixel_", diagnostics_);

    // custom waves
    for (int i = 0; i < 4; ++i) {
        CustomWave& w = m.waves[std::size_t(i)];
        const std::string c = "wavecode_" + std::to_string(i) + "_";
        const std::string p = "wave_" + std::to_string(i) + "_";
        w.enabled = file.getBool(c + "enabled", w.enabled);
        w.samples = file.getInt(c + "samples", w.samples);
        w.sep = file.getInt(c + "sep", w.sep);
        w.spectrum = file.getBool(c + "bSpectrum", w.spectrum);
        w.useDots = file.getBool(c + "bUseDots", w.useDots);
        w.drawThick = file.getBool(c + "bDrawThick", w.drawThick);
        w.additive = file.getBool(c + "bAdditive", w.additive);
        w.scaling = file.getFloat(c + "scaling", w.scaling);
        w.smoothing = file.getFloat(c + "smoothing", w.smoothing);
        w.r = file.getFloat(c + "r", w.r);
        w.g = file.getFloat(c + "g", w.g);
        w.b = file.getFloat(c + "b", w.b);
        w.a = file.getFloat(c + "a", w.a);
        if (!w.enabled) continue;
        w.pf = std::make_unique<eel::Context>(&m.globals);
        w.pp = std::make_unique<eel::Context>(&m.globals);
        w.pfCommon.bind(*w.pf);
        w.ppCommon.bind(*w.pp);
        for (int k = 0; k < kQ; ++k) {
            w.pfQ[std::size_t(k)] = w.pf->var(qName(k));
            w.ppQ[std::size_t(k)] = w.pp->var(qName(k));
        }
        for (int k = 0; k < kT; ++k) {
            w.pfT[std::size_t(k)] = w.pf->var(tName(k));
            w.ppT[std::size_t(k)] = w.pp->var(tName(k));
        }
        w.pfR = w.pf->var("r");
        w.pfG = w.pf->var("g");
        w.pfB = w.pf->var("b");
        w.pfA = w.pf->var("a");
        w.pfSamples = w.pf->var("samples");
        w.ppSample = w.pp->var("sample");
        w.ppV1 = w.pp->var("value1");
        w.ppV2 = w.pp->var("value2");
        w.ppX = w.pp->var("x");
        w.ppY = w.pp->var("y");
        w.ppR = w.pp->var("r");
        w.ppG = w.pp->var("g");
        w.ppB = w.pp->var("b");
        w.ppA = w.pp->var("a");
        w.init = m.compile(*w.pf, file, p + "init", diagnostics_);
        w.perFrame = m.compile(*w.pf, file, p + "per_frame", diagnostics_);
        w.perPoint = m.compile(*w.pp, file, p + "per_point", diagnostics_);
    }

    // custom shapes
    for (int i = 0; i < 4; ++i) {
        CustomShape& s = m.shapes[std::size_t(i)];
        const std::string c = "shapecode_" + std::to_string(i) + "_";
        const std::string p = "shape_" + std::to_string(i) + "_";
        s.enabled = file.getBool(c + "enabled", s.enabled);
        s.sides = file.getInt(c + "sides", s.sides);
        s.additive = file.getBool(c + "additive", s.additive);
        s.thickOutline = file.getBool(c + "thickOutline", s.thickOutline);
        s.textured = file.getBool(c + "textured", s.textured);
        s.instances = file.getInt(c + "num_inst", s.instances);
        s.x = file.getFloat(c + "x", s.x);
        s.y = file.getFloat(c + "y", s.y);
        s.rad = file.getFloat(c + "rad", s.rad);
        s.ang = file.getFloat(c + "ang", s.ang);
        s.texAng = file.getFloat(c + "tex_ang", s.texAng);
        s.texZoom = file.getFloat(c + "tex_zoom", s.texZoom);
        s.r = file.getFloat(c + "r", s.r);
        s.g = file.getFloat(c + "g", s.g);
        s.b = file.getFloat(c + "b", s.b);
        s.a = file.getFloat(c + "a", s.a);
        s.r2 = file.getFloat(c + "r2", s.r2);
        s.g2 = file.getFloat(c + "g2", s.g2);
        s.b2 = file.getFloat(c + "b2", s.b2);
        s.a2 = file.getFloat(c + "a2", s.a2);
        s.borderR = file.getFloat(c + "border_r", s.borderR);
        s.borderG = file.getFloat(c + "border_g", s.borderG);
        s.borderB = file.getFloat(c + "border_b", s.borderB);
        s.borderA = file.getFloat(c + "border_a", s.borderA);
        if (!s.enabled) continue;
        s.ctx = std::make_unique<eel::Context>(&m.globals);
        eel::Context& x = *s.ctx;
        s.common.bind(x);
        for (int k = 0; k < kQ; ++k) s.q[std::size_t(k)] = x.var(qName(k));
        for (int k = 0; k < kT; ++k) s.t[std::size_t(k)] = x.var(tName(k));
        s.vx = x.var("x");
        s.vy = x.var("y");
        s.vrad = x.var("rad");
        s.vang = x.var("ang");
        s.vtexAng = x.var("tex_ang");
        s.vtexZoom = x.var("tex_zoom");
        s.vsides = x.var("sides");
        s.vtextured = x.var("textured");
        s.vinstance = x.var("instance");
        s.vnumInst = x.var("num_inst");
        s.vadditive = x.var("additive");
        s.vthick = x.var("thick");
        s.vr = x.var("r");
        s.vg = x.var("g");
        s.vb = x.var("b");
        s.va = x.var("a");
        s.vr2 = x.var("r2");
        s.vg2 = x.var("g2");
        s.vb2 = x.var("b2");
        s.va2 = x.var("a2");
        s.vborderR = x.var("border_r");
        s.vborderG = x.var("border_g");
        s.vborderB = x.var("border_b");
        s.vborderA = x.var("border_a");
        s.init = m.compile(x, file, p + "init", diagnostics_);
        s.perFrame = m.compile(x, file, p + "per_frame", diagnostics_);
    }

    // the video echo's tint wanders through hues from a random start (MilkDrop: per session)
    std::mt19937 rng(std::uint32_t(seed ^ (seed >> 32)) + 7u);
    m.hueOffsets = {float(rng() % 64841u) * 0.01f, float(rng() % 53751u) * 0.01f,
                    float(rng() % 42661u) * 0.01f, float(rng() % 31571u) * 0.01f};
}

Preset::~Preset() = default;

void Preset::setHueOffsets(const std::array<float, 4>& h) { impl_->hueOffsets = h; }
std::array<float, 4> Preset::hueOffsets() const { return impl_->hueOffsets; }

// --- per frame ------------------------------------------------------------------------------------------------------

namespace {

struct Aspect {
    float x = 1, y = 1, invX = 1, invY = 1;
    static Aspect of(int w, int h) {
        Aspect a;
        a.x = h > w ? float(w) / float(h) : 1.0f;
        a.y = w > h ? float(h) / float(w) : 1.0f;
        a.invX = 1.0f / a.x;
        a.invY = 1.0f / a.y;
        return a;
    }
};

void pushCall(DrawList& dl, Prim prim, Blend blend, std::size_t first, float pointSize = 1.0f, bool textured = false) {
    const auto count = std::uint32_t(dl.verts.size() - first);
    if (count == 0) return;
    // merge with the previous call when nothing changes (shapes, borders)
    if (!dl.calls.empty() && prim == Prim::Triangles) {
        DrawCall& last = dl.calls.back();
        if (last.prim == prim && last.blend == blend && last.textured == textured &&
            last.first + last.count == std::uint32_t(first)) {
            last.count += count;
            return;
        }
    }
    dl.calls.push_back({prim, blend, textured, std::uint32_t(first), count, pointSize});
}

void vert(DrawList& dl, float x, float y, float r, float g, float b, float a, float u = 0, float v = 0) {
    dl.verts.push_back({x, y, u, v, r, g, b, a});
}

}  // namespace

void Preset::frame(const FrameInput& in, FrameOut& out) {
    Impl& m = *impl_;
    static const AudioData kSilence{};
    const AudioData& audio = in.audio ? *in.audio : kSilence;
    const Aspect asp = Aspect::of(std::max(1, in.width), std::max(1, in.height));
    const int meshX = std::clamp(in.meshX, 2, 256) & ~1, meshY = std::clamp(in.meshY, 2, 192) & ~1;
    m.globals.projectM = in.projectMCode;
    auto clearNaN = [](eel::Context& c) {
        for (const auto& kv : c.vars())
            if (std::isnan(*kv.second)) *kv.second = 0.0;
    };
    if (in.nanReset) {  // FrameInput::nanReset
        clearNaN(m.pf);
        clearNaN(m.pp);
        for (CustomWave& w : m.waves) {
            if (w.pf) clearNaN(*w.pf);
            if (w.pp) clearNaN(*w.pp);
        }
        for (CustomShape& s : m.shapes)
            if (s.ctx) clearNaN(*s.ctx);
        for (double& r : m.globals.reg)
            if (std::isnan(r)) r = 0.0;
    }

    // ---- per-frame code ----
    auto loadFrame = [&] {
        for (const FrameVar& v : m.frameVars) *v.p = double(base_.*(v.f));
        *m.zoomexp = base_.zoomExponent;
        *m.waveMode = base_.waveMode;
        *m.waveUseDots = base_.waveDots;
        *m.waveThick = base_.waveThick;
        *m.waveAdditive = base_.additiveWaves;
        *m.waveBrighten = base_.maximizeWaveColor;
        *m.darkenCenter = base_.darkenCenter;
        *m.wrap = base_.texWrap;
        *m.invert = base_.invert;
        *m.brighten = base_.brighten;
        *m.darken = base_.darken;
        *m.solarize = base_.solarize;
        *m.echoOrient = base_.videoEchoOrientation;
        *m.meshx = meshX;
        *m.meshy = meshY;
        *m.pixelsx = in.width;
        *m.pixelsy = in.height;
        *m.aspectx = asp.invX;  // as MilkDrop: the per-frame aspectx/y are the inverse ratios
        *m.aspecty = asp.invY;
        m.pfCommon.load(in, audio);
    };
    loadFrame();
    if (!m.initialized) {
        m.pfInit.run();
        for (int i = 0; i < kQ; ++i) m.qInit[std::size_t(i)] = *m.pfQ[std::size_t(i)];
        // custom waves and shapes run their init code with the q values from the per-frame init
        for (CustomWave& w : m.waves) {
            if (!w.pf) continue;
            w.pfCommon.load(in, audio);
            for (int k = 0; k < kQ; ++k) *w.pfQ[std::size_t(k)] = m.qInit[std::size_t(k)];
            *w.pfR = w.r;
            *w.pfG = w.g;
            *w.pfB = w.b;
            *w.pfA = w.a;
            *w.pfSamples = w.samples;
            w.init.run();
            for (int k = 0; k < kT; ++k) w.tInit[std::size_t(k)] = *w.pfT[std::size_t(k)];
        }
        for (CustomShape& s : m.shapes) {
            if (!s.ctx) continue;
            s.common.load(in, audio);
            for (int k = 0; k < kQ; ++k) *s.q[std::size_t(k)] = m.qInit[std::size_t(k)];
            *s.vx = s.x;
            *s.vy = s.y;
            *s.vrad = s.rad;
            *s.vang = s.ang;
            *s.vtexAng = s.texAng;
            *s.vtexZoom = s.texZoom;
            *s.vsides = s.sides;
            *s.vadditive = s.additive;
            *s.vtextured = s.textured;
            *s.vnumInst = s.instances;
            *s.vinstance = 0;
            *s.vthick = s.thickOutline;
            *s.vr = s.r;
            *s.vg = s.g;
            *s.vb = s.b;
            *s.va = s.a;
            *s.vr2 = s.r2;
            *s.vg2 = s.g2;
            *s.vb2 = s.b2;
            *s.va2 = s.a2;
            *s.vborderR = s.borderR;
            *s.vborderG = s.borderG;
            *s.vborderB = s.borderB;
            *s.vborderA = s.borderA;
            s.init.run();
            for (int k = 0; k < kT; ++k) s.tInit[std::size_t(k)] = *s.t[std::size_t(k)];
        }
        m.initialized = true;
        loadFrame();
    }
    for (int i = 0; i < kQ; ++i) *m.pfQ[std::size_t(i)] = m.qInit[std::size_t(i)];
    m.pfCode.run();
    if (in.nanReset) clearNaN(m.pf);
    *m.gamma = std::clamp(*m.gamma, 0.0, 8.0);
    *m.echoZoom = std::clamp(*m.echoZoom, 0.001, 1000.0);
    for (int i = 0; i < kQ; ++i) out.q[std::size_t(i)] = *m.pfQ[std::size_t(i)];

    // ---- the warp mesh ----
    out.meshX = meshX;
    out.meshY = meshY;
    const std::size_t nv = std::size_t(meshX + 1) * std::size_t(meshY + 1);
    out.warpPos.resize(nv * 2);
    out.warpUV.resize(nv * 2);
    out.warpRadAng.resize(nv * 2);
    const bool perPixel = !m.ppCode.empty();
    if (perPixel) {
        m.ppCommon.load(in, audio);
        *m.ppMeshx = meshX;
        *m.ppMeshy = meshY;
        *m.ppPixelsx = in.width;
        *m.ppPixelsy = in.height;
        *m.ppAspectx = asp.x;
        *m.ppAspecty = asp.y;
        for (int i = 0; i < kQ; ++i) *m.ppQ[std::size_t(i)] = out.q[std::size_t(i)];
    }
    const float warpTime = float(in.time) * base_.warpAnimSpeed;
    const float warpScaleInv = 1.0f / (base_.warpScale != 0.0f ? base_.warpScale : 1.0f);
    const float f0 = 11.68f + 4.0f * std::cos(warpTime * 1.413f + 10);
    const float f1 = 8.77f + 3.0f * std::cos(warpTime * 1.113f + 7);
    const float f2 = 10.54f + 3.0f * std::cos(warpTime * 1.233f + 3);
    const float f3 = 11.49f + 4.0f * std::cos(warpTime * 0.933f + 5);
    // MilkDrop numbers its mesh rows from the bottom (row meshY - j here) and measures ang counterclockwise; its warp
    // shader sees ang +pi along the left half of the middle row (the pipeline makes it -pi for the cells below).
    const bool mdMesh = !in.projectMMesh;
    out.milkdropMesh = mdMesh;
    const int seamRow = meshY - meshY / 2;
    std::size_t vi = 0;
    for (int j = 0; j <= meshY; ++j) {
        for (int i = 0; i <= meshX; ++i, ++vi) {
            const float X = float(i) / float(meshX) * 2.0f - 1.0f;
            float Y, ang, ppAng;  // Y down; ang as a warp shader sees it, ppAng as per-pixel code does
            if (mdMesh) {
                const float yUp = float(meshY - j) / float(meshY) * 2.0f - 1.0f;
                Y = -yUp;
                ang = ppAng = (i == meshX / 2 && meshY - j == meshY / 2) ? 0.0f : std::atan2(yUp * asp.y, X * asp.x);
            } else {
                Y = float(j) / float(meshY) * 2.0f - 1.0f;
                ang = (i == meshX / 2 && j == meshY / 2) ? 0.0f : std::atan2(Y * asp.y, X * asp.x);
                ppAng = -ang;
            }
            const float rad = std::hypot(X * asp.x, Y * asp.y);
            double zoom = *m.zoom, zoomExp = *m.zoomexp, rot = *m.rot, warp = *m.warp, cx = *m.cx, cy = *m.cy,
                   dx = *m.dx, dy = *m.dy, sx = *m.sx, sy = *m.sy;
            if (perPixel) {
                *m.ppX = X * 0.5 * asp.x + 0.5;
                *m.ppY = Y * 0.5 * asp.y + 0.5;
                *m.ppRad = rad;
                *m.ppAng = ppAng;
                *m.ppZoom = zoom;
                *m.ppZoomExp = zoomExp;
                *m.ppRot = rot;
                *m.ppWarp = warp;
                *m.ppCx = cx;
                *m.ppCy = cy;
                *m.ppDx = dx;
                *m.ppDy = dy;
                *m.ppSx = sx;
                *m.ppSy = sy;
                m.ppCode.run();
                zoom = *m.ppZoom;
                zoomExp = *m.ppZoomExp;
                rot = *m.ppRot;
                warp = *m.ppWarp;
                cx = *m.ppCx;
                cy = *m.ppCy;
                dx = *m.ppDx;
                dy = *m.ppDy;
                sx = *m.ppSx;
                sy = *m.ppSy;
            }
            const float zoom2 = std::pow(float(zoom), std::pow(float(zoomExp), rad * 2.0f - 1.0f));
            const float zoom2Inv = zoom2 != 0.0f ? 1.0f / zoom2 : 0.0f;
            float u = X * asp.x * 0.5f * zoom2Inv + 0.5f;
            float v = Y * asp.y * 0.5f * zoom2Inv + 0.5f;
            u = (u - float(cx)) / float(sx) + float(cx);
            v = (v - float(cy)) / float(sy) + float(cy);
            if (warp != 0.0) {
                const float w = float(warp) * 0.0035f;
                u += w * std::sin(warpTime * 0.333f + warpScaleInv * (X * f0 - Y * f3));
                v += w * std::cos(warpTime * 0.375f - warpScaleInv * (X * f2 + Y * f1));
                u += w * std::cos(warpTime * 0.753f - warpScaleInv * (X * f1 - Y * f2));
                v += w * std::sin(warpTime * 0.825f + warpScaleInv * (X * f0 + Y * f3));
            }
            const float u2 = u - float(cx), v2 = v - float(cy);
            const float cr = std::cos(float(rot)), sr = std::sin(float(rot));
            u = u2 * cr - v2 * sr + float(cx);
            v = u2 * sr + v2 * cr + float(cy);
            u -= float(dx);
            v -= float(dy);
            u = (u - 0.5f) * asp.invX + 0.5f;
            v = (v - 0.5f) * asp.invY + 0.5f;
            out.warpPos[vi * 2] = X;
            out.warpPos[vi * 2 + 1] = Y;
            out.warpUV[vi * 2] = u;
            out.warpUV[vi * 2 + 1] = v;
            out.warpRadAng[vi * 2] = rad;
            out.warpRadAng[vi * 2 + 1] = mdMesh && j == seamRow && i < meshX / 2 ? kPi : ang;
        }
    }
    if (in.projectMDecay) {
        out.decay = out.warpShaderColor = float(std::min(*m.decay, 1.0));
    } else {
        out.decay = d3dColor(in.fixedDecay ? std::clamp(float(*m.decay), 0.0f, 1.0f) : float(*m.decay));
        out.warpShaderColor = 1.0f;
    }
    out.blurMin = {float(*m.b1n), float(*m.b2n), float(*m.b3n)};
    out.blurMax = {float(*m.b1x), float(*m.b2x), float(*m.b3x)};
    out.blur1EdgeDarken = float(*m.b1ed);
    out.time = float(in.time);
    out.fps = float(in.fps);
    out.frame = float(in.frame);
    out.progress = float(in.progress);
    if (in.audio) {
        const AudioData& a = *in.audio;
        out.audio = {a.bass, a.mid, a.treb, a.vol, a.bassAtt, a.midAtt, a.trebAtt, a.volAtt};
        if (!in.projectMVol) {  // MilkDrop's 0.3333f*(bass, mid, treb): a comma expression, so a third of treb
            out.audio[3] = 0.3333f * a.treb;
            out.audio[7] = 0.3333f * a.trebAtt;
        }
    }
    out.wrap = *m.wrap > 0.5;
    out.wrapLoose = *m.wrap > 0.0001;

    // ---- motion vectors (into the previous frame, through the previous frame's warp) ----
    out.preWarp.clear();
    if (float(*m.mvA) >= (in.projectMVectors ? 0.0001f : 0.001f) && !m.prevUV.empty()) {
        int countX = int(*m.mvX), countY = int(*m.mvY);
        float divX = float(*m.mvX) - float(countX), divY = float(*m.mvY) - float(countY);
        if (countX > 64) {
            countX = 64;
            divX = 0;
        }
        if (countY > 48) {
            countY = 48;
            divY = 0;
        }
        divX = std::clamp(divX, 0.0f, 1.0f);
        divY = std::clamp(divY, 0.0f, 1.0f);
        const float minLen = in.projectMVectors ? std::hypot(1.25f / float(in.width), 1.25f / float(in.height))
                                                : 1.0f / float(in.width);
        const float l = float(*m.mvL);
        auto uvAt = [&](float px, float py, float& ou, float& ov) {  // bilinear in the previous mesh
            const float gx = std::clamp(px, 0.0f, 1.0f) * float(m.prevMeshX);
            const float gy = std::clamp(py, 0.0f, 1.0f) * float(m.prevMeshY);
            const int ix = std::min(int(gx), m.prevMeshX - 1), iy = std::min(int(gy), m.prevMeshY - 1);
            const float fx = gx - float(ix), fy = gy - float(iy);
            auto at = [&](int x, int y, int c) {
                return m.prevUV[(std::size_t(y) * std::size_t(m.prevMeshX + 1) + std::size_t(x)) * 2 + std::size_t(c)];
            };
            for (int c = 0; c < 2; ++c) {
                const float top = at(ix, iy, c) * (1 - fx) + at(ix + 1, iy, c) * fx;
                const float bot = at(ix, iy + 1, c) * (1 - fx) + at(ix + 1, iy + 1, c) * fx;
                (c == 0 ? ou : ov) = top * (1 - fy) + bot * fy;
            }
        };
        const std::size_t first = out.preWarp.verts.size();
        const bool md = !in.projectMVectors && !in.fixedVectors;
        const bool fixedMv = !in.projectMVectors && in.fixedVectors;
        auto mvColor = [&](double c) { return in.projectMColors ? float(c) : in.fixedColors ? clampColor(c) : d3dColor(c); };
        const float r = mvColor(*m.mvR), g = mvColor(*m.mvG), b = mvColor(*m.mvB), a = mvColor(*m.mvA);
        if (countX > 0 && countY > 0) {
            // fy is measured from the bottom where the motion is read (MilkDrop's mesh row 0 and fy2 = 1 - tv are
            // the bottom) and from the top where MilkDrop draws (its 2D space has y = -1 at the top), so its picture
            // is mirrored top to bottom. projectM reads the motion at the mirrored row and draws from the bottom:
            // the same lines, the grid placed from the other edge.
            for (int y = 0; y < countY; ++y) {
                const float fy = (float(y) + 0.25f) / (float(countY) + divY + 0.25f - 1.0f) - float(*m.mvDY);
                if (!(fy > 0.0001f && fy < 0.9999f)) continue;
                for (int x = 0; x < countX; ++x) {
                    const float px = (float(x) + 0.25f) / (float(countX) + divX + 0.25f - 1.0f) + float(*m.mvDX);
                    if (!(px > 0.0001f && px < 0.9999f)) continue;
                    float ou, ov;
                    uvAt(px, md ? 1.0f - fy : fy, ou, ov);
                    float ddx = (ou - px) * l, ddy = ((md ? 1.0f - ov : ov) - fy) * l;  // fixed: both from the top
                    const float len = std::hypot(ddx, ddy);
                    if (!(len > minLen)) {
                        if (len > 1e-8f) {
                            ddx *= minLen / len;
                            ddy *= minLen / len;
                        } else {
                            ddx = ddy = minLen;
                        }
                    }
                    const bool top = md || fixedMv;  // drawn with fy from the top (MilkDrop's grid)
                    const float y0 = top ? fy : 1.0f - fy, y1 = top ? fy + ddy : 1.0f - fy - ddy;  // from the top
                    vert(out.preWarp, px * 2 - 1, y0 * 2 - 1, r, g, b, a);
                    vert(out.preWarp, (px + ddx) * 2 - 1, y1 * 2 - 1, r, g, b, a);
                }
            }
        }
        pushCall(out.preWarp, Prim::Lines, Blend::Alpha, first);
    }
    m.prevMeshX = meshX;
    m.prevMeshY = meshY;
    m.prevUV = out.warpUV;

    DrawList& dl = out.draws;
    dl.clear();
    auto color = [&](double c) { return in.projectMColors ? wrapColor(c) : in.fixedColors ? clampColor(c) : d3dColor(c); };
    const float pxX = 2.0f / float(in.width), pxY = 2.0f / float(in.height);  // one pixel in clip units
    const float offX[4] = {0, pxX, pxX, 0}, offY[4] = {0, 0, pxY, pxY};

    // ---- custom shapes ----
    for (CustomShape& s : m.shapes) {
        if (!s.ctx) continue;
        for (int inst = 0; inst < std::max(0, s.instances); ++inst) {
            s.common.load(in, audio);
            for (int k = 0; k < kQ; ++k) *s.q[std::size_t(k)] = out.q[std::size_t(k)];
            for (int k = 0; k < kT; ++k) *s.t[std::size_t(k)] = s.tInit[std::size_t(k)];
            *s.vx = s.x;
            *s.vy = s.y;
            *s.vrad = s.rad;
            *s.vang = s.ang;
            *s.vtexAng = s.texAng;
            *s.vtexZoom = s.texZoom;
            *s.vsides = s.sides;
            *s.vadditive = s.additive;
            *s.vtextured = s.textured;
            *s.vnumInst = s.instances;
            *s.vinstance = inst;
            *s.vthick = s.thickOutline;
            *s.vr = s.r;
            *s.vg = s.g;
            *s.vb = s.b;
            *s.va = s.a;
            *s.vr2 = s.r2;
            *s.vg2 = s.g2;
            *s.vb2 = s.b2;
            *s.va2 = s.a2;
            *s.vborderR = s.borderR;
            *s.vborderG = s.borderG;
            *s.vborderB = s.borderB;
            *s.vborderA = s.borderA;
            s.perFrame.run();
            const int sides = std::clamp(int(*s.vsides), 3, 100);
            const Blend blend = int(*s.vadditive) != 0 ? Blend::Additive : Blend::Alpha;
            const bool textured = int(*s.vtextured) != 0;
            const float cxp = float(*s.vx * 2.0 - 1.0), cyp = float(*s.vy * -2.0 + 1.0);
            const float rad = float(*s.vrad), ang = float(*s.vang);
            const float texAng = float(*s.vtexAng), texZoom = float(*s.vtexZoom);
            const float cr = color(*s.vr), cg = color(*s.vg), cb = color(*s.vb), ca = color(*s.va);
            const float er = color(*s.vr2), eg = color(*s.vg2), eb = color(*s.vb2), ea = color(*s.va2);
            std::array<float, 200> edge{};
            for (int k = 0; k < sides; ++k) {
                const float a = float(k) / float(sides) * kPi * 2.0f + ang + kPi * 0.25f;
                edge[std::size_t(k) * 2] = cxp + rad * std::cos(a) * asp.y;
                edge[std::size_t(k) * 2 + 1] = cyp + rad * std::sin(a);
            }
            auto texUV = [&](int k, float& u, float& v) {
                const float a = float(k) / float(sides) * kPi * 2.0f + texAng + kPi * 0.25f;
                const float z = texZoom != 0.0f ? texZoom : 1.0f;
                u = 0.5f + 0.5f * std::cos(a) / z * asp.y;
                v = 0.5f + 0.5f * std::sin(a) / z;
            };
            const std::size_t first = dl.verts.size();
            for (int k = 0; k < sides; ++k) {
                const int k2 = (k + 1) % sides;
                float u1 = 0, v1 = 0, u2 = 0, v2 = 0;
                if (textured) {
                    texUV(k, u1, v1);
                    texUV(k2, u2, v2);
                }
                vert(dl, cxp, cyp, cr, cg, cb, ca, 0.5f, 0.5f);
                vert(dl, edge[std::size_t(k) * 2], edge[std::size_t(k) * 2 + 1], er, eg, eb, ea, u1, v1);
                vert(dl, edge[std::size_t(k2) * 2], edge[std::size_t(k2) * 2 + 1], er, eg, eb, ea, u2, v2);
            }
            pushCall(dl, Prim::Triangles, blend, first, 1.0f, textured);
            if (*s.vborderA > (in.projectMColors ? 0.0001 : 0.0)) {
                auto bc = [&](double c) { return in.projectMColors ? float(c) : in.fixedColors ? clampColor(c) : d3dColor(c); };
                const float br = bc(*s.vborderR), bg = bc(*s.vborderG), bb = bc(*s.vborderB), ba = bc(*s.vborderA);
                const int passes = int(*s.vthick) != 0 ? 4 : 1;
                for (int pass = 0; pass < passes; ++pass) {
                    const std::size_t f = dl.verts.size();
                    for (int k = 0; k <= sides; ++k) {
                        const int kk = k % sides;
                        vert(dl, edge[std::size_t(kk) * 2] + offX[pass], edge[std::size_t(kk) * 2 + 1] + offY[pass], br, bg,
                             bb, ba);
                    }
                    pushCall(dl, Prim::LineStrip, blend, f);
                }
            }
        }
    }

    // ---- custom waves ----
    for (CustomWave& w : m.waves) {
        if (!w.pf) continue;
        w.pfCommon.load(in, audio);
        for (int k = 0; k < kQ; ++k) *w.pfQ[std::size_t(k)] = out.q[std::size_t(k)];
        for (int k = 0; k < kT; ++k) *w.pfT[std::size_t(k)] = w.tInit[std::size_t(k)];
        *w.pfR = w.r;
        *w.pfG = w.g;
        *w.pfB = w.b;
        *w.pfA = w.a;
        *w.pfSamples = w.samples;
        w.perFrame.run();
        const int maxIn = w.spectrum ? kSpectrumSamples : kWaveSamples;
        const float* srcL = w.spectrum ? audio.specL.data() : audio.waveL.data();
        const float* srcR = w.spectrum ? audio.specR.data() : audio.waveR.data();
        const float mult = w.scaling * base_.waveScale * (w.spectrum ? 0.15f : 0.004f);
        const float mix1 = std::sqrt(std::max(0.0f, w.smoothing * 0.98f)), mix2 = 1.0f - mix1;
        std::array<float, kWaveMaxPoints> dl0{}, dr0{};
        int n = 0;
        if (in.projectMWaves) {
            n = std::min(kWaveMaxPoints, std::max(0, int(*w.pfSamples)));
            const int sep = std::min(n - 1, std::max(0, w.sep));
            if ((w.useDots && n < 1) || n < 2) continue;
            float scale = 1.0f;
            if (w.spectrum) scale = float(maxIn - sep) / float(n);
            else if (n > maxIn) scale = float(maxIn) / float(n);
            dl0[0] = srcL[0];
            dr0[0] = srcR[0];
            for (int i = 1; i < n; ++i) {
                const int k = std::min(maxIn - 1, int(float(i) * scale));
                dl0[std::size_t(i)] = srcL[k] * mix2 + dl0[std::size_t(i - 1)] * mix1;
                dr0[std::size_t(i)] = srcR[k] * mix2 + dr0[std::size_t(i - 1)] * mix1;
            }
        } else {
            // MilkDrop: waveform points come from the middle of the 480 samples, one per sample, the left channel
            // sep/2 earlier and the right sep/2 later (past the ends: 0); spectrum points spread over 512 - sep bins.
            n = std::min(kWaveMaxPoints, int(*w.pfSamples));
            if (!(n >= 2 || (w.useDots && n >= 1))) continue;
            const int size = w.spectrum ? kSpectrumSamples : kAudioBuffer;
            const int j0 = w.spectrum ? 0 : (maxIn - n) / 2 - w.sep / 2;
            const int j1 = w.spectrum ? 0 : (maxIn - n) / 2 + w.sep / 2;
            const float step = w.spectrum ? float(maxIn - w.sep) / float(n) : 1.0f;
            auto at = [&](const float* src, int k) { return k >= 0 && k < size ? src[k] : 0.0f; };
            dl0[0] = at(srcL, j0);
            dr0[0] = at(srcR, j1);
            for (int i = 1; i < n; ++i) {
                const int k = int(float(i) * step);
                dl0[std::size_t(i)] = at(srcL, k + j0) * mix2 + dl0[std::size_t(i - 1)] * mix1;
                dr0[std::size_t(i)] = at(srcR, k + j1) * mix2 + dr0[std::size_t(i - 1)] * mix1;
            }
        }
        for (int i = n - 2; i >= 0; --i) {
            dl0[std::size_t(i)] = dl0[std::size_t(i)] * mix2 + dl0[std::size_t(i + 1)] * mix1;
            dr0[std::size_t(i)] = dr0[std::size_t(i)] * mix2 + dr0[std::size_t(i + 1)] * mix1;
        }
        w.ppCommon.load(in, audio);
        for (int k = 0; k < kQ; ++k) *w.ppQ[std::size_t(k)] = *w.pfQ[std::size_t(k)];
        for (int k = 0; k < kT; ++k) *w.ppT[std::size_t(k)] = *w.pfT[std::size_t(k)];
        m.pts.resize(std::size_t(n));
        const float inv = 1.0f / float(n - 1);
        for (int i = 0; i < n; ++i) {
            const float v1 = dl0[std::size_t(i)] * mult, v2 = dr0[std::size_t(i)] * mult;
            *w.ppSample = float(i) * inv;
            *w.ppV1 = v1;
            *w.ppV2 = v2;
            *w.ppX = 0.5f + v1;
            *w.ppY = 0.5f + v2;
            *w.ppR = *w.pfR;
            *w.ppG = *w.pfG;
            *w.ppB = *w.pfB;
            *w.ppA = *w.pfA;
            w.perPoint.run();
            Pt& p = m.pts[std::size_t(i)];
            p.x = float((*w.ppX * 2.0 - 1.0) * asp.invX);
            p.y = float((*w.ppY * -2.0 + 1.0) * asp.invY);
            p.r = color(*w.ppR);
            p.g = color(*w.ppG);
            p.b = color(*w.ppB);
            p.a = color(*w.ppA);
        }
        smoothWave(m.pts, m.smooth);
        const Blend blend = w.additive ? Blend::Additive : Blend::Alpha;
        const int passes = (w.drawThick && !w.useDots) ? 4 : 1;
        for (int pass = 0; pass < passes; ++pass) {
            const std::size_t first = dl.verts.size();
            for (const Pt& p : m.smooth) vert(dl, p.x + offX[pass], p.y + offY[pass], p.r, p.g, p.b, p.a);
            const float dot = in.projectMDots ? 1.0f : float((in.width >= 1024 ? 2 : 1) + (w.drawThick ? 1 : 0));
            pushCall(dl, w.useDots ? Prim::Points : Prim::LineStrip, blend, first, dot);
        }
    }

    // ---- the main waveform ----
    {
        const int mode = ((int(*m.waveMode) % 8) + 8) % 8;  // MilkDrop 2's 8 modes (MilkDrop 3 adds more)
        const float* srcL = audio.waveL.data();
        const float* srcR = audio.waveR.data();
        std::fill(m.pcmL.begin(), m.pcmL.end(), 0.0f);
        std::fill(m.pcmR.begin(), m.pcmR.end(), 0.0f);
        std::copy(srcL, srcL + kWaveSamples, m.pcmL.begin());
        std::copy(srcR, srcR + kWaveSamples, m.pcmR.begin());
        const float scale = base_.waveScale / 128.0f;
        m.pcmL[0] *= scale;
        m.pcmR[0] *= scale;
        const float mixPrev = base_.waveSmoothing, mixCur = scale * (1.0f - mixPrev);
        for (std::size_t i = 1; i < std::size_t(kWaveMaxPoints); ++i) {
            m.pcmL[i] = m.pcmL[i] * mixCur + m.pcmL[i - 1] * mixPrev;
            m.pcmR[i] = m.pcmR[i] * mixCur + m.pcmR[i - 1] * mixPrev;
        }
        float aspX = 1.0f, aspY = 1.0f;  // MilkDrop's waveform aspect (one of them stays 1)
        if (in.width > in.height) aspY = float(in.height) / float(in.width);
        else aspX = float(in.width) / float(in.height);
        float mystery = float(*m.waveMystery);
        if ((mode == 0 || mode == 1 || mode == 4) && (mystery < -1.0f || mystery > 1.0f)) {
            mystery = mystery * 0.5f + 0.5f;
            mystery -= std::floor(mystery);
            mystery = std::fabs(mystery);
            mystery = mystery * 2 - 1;
        }
        const float wx = 2.0f * float(*m.waveX) - 1.0f, wy = 2.0f * float(*m.waveY) - 1.0f;  // y up
        const float t = float(in.time);
        std::vector<Pt> wave1, wave2;
        int samples = 0;
        bool loop = false;
        // the line modes: a line at angle `ang` through the wave position, clipped to the screen
        float edgeX = 0, edgeY = 0, distX = 0, distY = 0, perpX = 0, perpY = 0;
        int sampleOffset = 0;
        auto clipEdges = [&](float angle) {
            distX = std::cos(angle);
            distY = std::sin(angle);
            float ex[2] = {wx * std::cos(angle + 1.57f) - distX * 3.0f, wx * std::cos(angle + 1.57f) + distX * 3.0f};
            float ey[2] = {wx * std::sin(angle + 1.57f) - distY * 3.0f, wx * std::sin(angle + 1.57f) + distY * 3.0f};
            for (int i = 0; i < 2; ++i) {
                for (int j = 0; j < 4; ++j) {
                    float tt = 0;
                    bool clip = false;
                    switch (j) {
                        case 0: if (ex[i] > 1.1f) { tt = (1.1f - ex[1 - i]) / (ex[i] - ex[1 - i]); clip = true; } break;
                        case 1: if (ex[i] < -1.1f) { tt = (-1.1f - ex[1 - i]) / (ex[i] - ex[1 - i]); clip = true; } break;
                        case 2: if (ey[i] > 1.1f) { tt = (1.1f - ey[1 - i]) / (ey[i] - ey[1 - i]); clip = true; } break;
                        default: if (ey[i] < -1.1f) { tt = (-1.1f - ey[1 - i]) / (ey[i] - ey[1 - i]); clip = true; } break;
                    }
                    if (clip) {
                        const float ddx = ex[i] - ex[1 - i], ddy = ey[i] - ey[1 - i];
                        ex[i] = ex[1 - i] + ddx * tt;
                        ey[i] = ey[1 - i] + ddy * tt;
                    }
                }
            }
            sampleOffset = (kWaveSamples - samples) / 2;
            distX = (ex[1] - ex[0]) / float(samples);
            distY = (ey[1] - ey[0]) / float(samples);
            edgeX = ex[0];
            edgeY = ey[0];
            const float a2 = std::atan2(distY, distX);
            perpX = std::cos(a2 + 1.57f);
            perpY = std::sin(a2 + 1.57f);
        };
        const auto& L = m.pcmL;
        const auto& R = m.pcmR;
        switch (mode) {
            case 0: {  // circle
                loop = true;
                samples = kWaveSamples / 2;
                const int off = (kWaveSamples - samples) / 2;
                const float invN = 1.0f / float(samples);
                for (int i = 0; i < samples; ++i) {
                    float radius = 0.5f + 0.4f * R[std::size_t(i + off)] + mystery;
                    const float a = float(i) * invN * 6.28f + t * 0.2f;
                    if (i < samples / 10) {
                        float mix = float(i) / (float(samples) * 0.1f);
                        mix = 0.5f - 0.5f * std::cos(mix * 3.1416f);
                        const float radius2 = 0.5f + 0.4f * R[std::size_t(i + samples + off)] + mystery;
                        radius = radius2 * (1.0f - mix) + radius * mix;
                    }
                    wave1.push_back({radius * std::cos(a) * aspY + wx, radius * std::sin(a) * aspX + wy});
                }
                break;
            }
            case 1: {  // x-y oscillation spiral
                loop = true;
                samples = kWaveSamples / 2;
                for (int i = 0; i < samples; ++i) {
                    const float radius = 0.53f + 0.43f * R[std::size_t(i)] + mystery;
                    const float a = L[std::size_t(i + 32)] * 1.57f + t * 2.3f;
                    wave1.push_back({radius * std::cos(a) * aspY + wx, radius * std::sin(a) * aspX + wy});
                }
                break;
            }
            case 2:
            case 3: {  // centered spiro
                samples = kWaveSamples;
                for (int i = 0; i < samples; ++i) {
                    wave1.push_back({R[std::size_t(i)] * aspY + wx, L[std::size_t(i + 32)] * aspX + wy});
                }
                break;
            }
            case 4: {  // derivative line
                samples = kWaveSamples;
                if (samples > in.width / 3) samples /= 3;
                const int off = (kWaveSamples - samples) / 2;
                const float w1 = 0.45f + 0.5f * (mystery * 0.5f + 0.5f), w2 = 1.0f - w1;
                const float invN = 1.0f / float(samples);
                for (int i = 0; i < samples; ++i) {
                    float x = -1.0f + 2.0f * (float(i) * invN) + wx + R[std::size_t(i + 25 + off)] * 0.44f;
                    float y = L[std::size_t(i + off)] * 0.47f + wy;
                    if (i > 1) {
                        x = x * w2 + w1 * (wave1[std::size_t(i - 1)].x * 2.0f - wave1[std::size_t(i - 2)].x);
                        y = y * w2 + w1 * (wave1[std::size_t(i - 1)].y * 2.0f - wave1[std::size_t(i - 2)].y);
                    }
                    wave1.push_back({x, y});
                }
                break;
            }
            case 5: {  // explosive hash
                samples = kWaveSamples;
                const float c = std::cos(t * 0.3f), s = std::sin(t * 0.3f);
                for (int i = 0; i < samples; ++i) {
                    const auto k = std::size_t(i);
                    const float x0 = R[k] * L[k + 32] + L[k] * R[k + 32];
                    const float y0 = R[k] * R[k] - L[k + 32] * L[k + 32];
                    wave1.push_back({(x0 * c - y0 * s) * aspY + wx, (x0 * s + y0 * c) * aspX + wy});
                }
                break;
            }
            case 6: {  // line
                samples = kWaveSamples / 2;
                if (samples > in.width / 3) samples /= 3;
                clipEdges(1.57f * mystery);
                for (int i = 0; i < samples; ++i) {
                    const float d = 0.25f * L[std::size_t(i + sampleOffset)];
                    wave1.push_back({edgeX + distX * float(i) + perpX * d, edgeY + distY * float(i) + perpY * d});
                }
                break;
            }
            default: {  // 7: double line
                samples = kWaveSamples / 2;
                if (samples > in.width / 3) samples /= 3;
                clipEdges(1.57f * mystery);
                const float separation = std::pow(wy * 0.5f + 0.5f, 2.0f);
                for (int i = 0; i < samples; ++i) {
                    const float d1 = 0.25f * L[std::size_t(i + sampleOffset)] + separation;
                    const float d2 = 0.25f * R[std::size_t(i + sampleOffset)] - separation;
                    wave1.push_back({edgeX + distX * float(i) + perpX * d1, edgeY + distY * float(i) + perpY * d1});
                    wave2.push_back({edgeX + distX * float(i) + perpX * d2, edgeY + distY * float(i) + perpY * d2});
                }
                break;
            }
        }
        // alpha and color
        float alpha = float(*m.waveA);
        const int texsize = std::max(in.width, in.height);
        auto bySize = [&](const float (&k)[5]) {
            return texsize <= 256 ? k[0] : texsize <= 512 ? k[1] : texsize <= 1024 ? k[2] : texsize <= 2048 ? k[3] : k[4];
        };
        const bool pm = in.projectMWaveAlpha;
        if (mode == 1 && !pm) {
            alpha *= 1.25f;
        } else if (mode == 2 || mode == 5) {
            static constexpr float k[5] = {0.07f, 0.09f, 0.11f, 0.13f, 0.15f};
            if (!in.waveWindowCanvas) alpha *= bySize(k);
        } else if (mode == 3 && !pm && in.waveWindowCanvas) {
            alpha = std::min(alpha * 1.3f * audio.trebRaw * audio.trebRaw, 1.0f);
        } else if (mode == 3) {
            static constexpr float k[5] = {0.075f, 0.15f, 0.22f, 0.33f, 0.44f};
            alpha = (pm ? alpha : 1.0f) * bySize(k) * 1.3f * std::pow(audio.treb, 2.0f);
        }
        if (base_.modWaveAlphaByVolume) {
            const float a = float(*m.waveA), s = base_.modWaveAlphaStart, e = base_.modWaveAlphaEnd;
            if (!pm) {
                // (equal ends: a step at `start`, where MilkDrop divides by zero)
                alpha = e != s ? alpha * (audio.vol - s) / (e - s) : (audio.vol > s ? 1.0f : 0.0f);
            } else if (audio.vol <= s) {
                alpha = 0.0f;
            } else {
                alpha = audio.vol >= e ? a : a * (audio.vol - s) / (e - s);
            }
        }
        alpha = std::clamp(alpha, 0.0f, 1.0f);
        float wr = float(*m.waveR), wg = float(*m.waveG), wb = float(*m.waveB);
        if (!in.projectMColors) {
            wr = std::clamp(wr, 0.0f, 1.0f);
            wg = std::clamp(wg, 0.0f, 1.0f);
            wb = std::clamp(wb, 0.0f, 1.0f);
        }
        if (*m.waveBrighten > 0) {
            const float mx = std::max({wr, wg, wb});
            if (mx > 0.01f) {
                wr /= mx;
                wg /= mx;
                wb /= mx;
            }
        }
        out.waveColor = {std::clamp(wr, 0.0f, 1.0f), std::clamp(wg, 0.0f, 1.0f), std::clamp(wb, 0.0f, 1.0f)};
        if (!in.projectMColors && !in.fixedColors) {
            wr = d3dColor(wr);
            wg = d3dColor(wg);
            wb = d3dColor(wb);
            alpha = d3dColor(alpha);
        }
        const bool dots = std::fabs(*m.waveUseDots) > 0.0001;
        const bool thick = std::fabs(*m.waveThick) > 0.0001;
        const Blend blend = std::fabs(*m.waveAdditive) > 0.0001 ? Blend::Additive : Blend::Alpha;
        const int passes = (thick || dots) ? 4 : 1;
        for (std::vector<Pt>* wv : {&wave1, &wave2}) {
            if (wv->empty() || !(alpha > 0.0f)) continue;  // alpha 0 draws nothing in either blend
            smoothWave(*wv, m.smooth);
            if (loop && !dots) m.smooth.push_back(m.smooth.front());
            for (int pass = 0; pass < passes; ++pass) {
                const std::size_t first = dl.verts.size();
                for (const Pt& p : m.smooth) vert(dl, p.x + offX[pass], -p.y + offY[pass], wr, wg, wb, alpha);
                pushCall(dl, dots ? Prim::Points : Prim::LineStrip, blend, first);
            }
        }
    }

    // ---- darken center ----
    if (*m.darkenCenter > 0) {
        const float h = 0.05f;
        const std::size_t first = dl.verts.size();
        const float px[4] = {-h * asp.y, 0, h * asp.y, 0}, py[4] = {0, -h, 0, h};
        for (int k = 0; k < 4; ++k) {
            const int k2 = (k + 1) % 4;
            vert(dl, 0, 0, 0, 0, 0, in.projectMColors ? 3.0f / 32.0f : d3dColor(3.0 / 32.0));
            vert(dl, px[k], py[k], 0, 0, 0, 0);
            vert(dl, px[k2], py[k2], 0, 0, 0, 0);
        }
        pushCall(dl, Prim::Triangles, Blend::Alpha, first);
    }

    // ---- borders ----
    for (int border = 0; border < 2; ++border) {
        const float a0 = float(border == 0 ? *m.obA : *m.ibA);
        if (!(a0 > 0.001f)) continue;
        auto bc = [&](double c) { return in.projectMColors ? float(c) : in.fixedColors ? clampColor(c) : d3dColor(c); };
        const float r = bc(border == 0 ? *m.obR : *m.ibR), g = bc(border == 0 ? *m.obG : *m.ibG),
                    b = bc(border == 0 ? *m.obB : *m.ibB), a = bc(a0);
        const float ob = float(*m.obSize), ib = float(*m.ibSize);
        const float inner = border == 0 ? 1.0f - ob : 1.0f - ob - ib;
        const float outer = border == 0 ? 1.0f : 1.0f - ob;
        const float vx[8] = {outer, outer, -outer, -outer, inner, inner, -inner, -inner};
        const float vy[8] = {outer, -outer, outer, -outer, inner, -inner, inner, -inner};
        static constexpr int idx[24] = {0, 1, 4, 1, 4, 5, 2, 3, 6, 3, 7, 6, 2, 0, 6, 0, 4, 6, 3, 7, 5, 1, 3, 5};
        const std::size_t first = dl.verts.size();
        for (int k : idx) vert(dl, vx[k], vy[k], r, g, b, a);
        pushCall(dl, Prim::Triangles, Blend::Alpha, first);
    }

    // ---- composite ----
    Composite& c = out.comp;
    c.gamma = float(*m.gamma);
    c.echoZoom = float(*m.echoZoom);
    c.echoAlpha = float(*m.echoAlpha);
    c.echoOrient = ((int(*m.echoOrient) % 4) + 4) % 4;
    c.brighten = std::fabs(*m.brighten) > 0.0001;
    c.darken = std::fabs(*m.darken) > 0.0001;
    c.solarize = std::fabs(*m.solarize) > 0.0001;
    c.invert = std::fabs(*m.invert) > 0.0001;
    const float shaderAmount = base_.shader;
    for (int i = 0; i < 4; ++i) {
        const float fi = float(i);
        const float tt = float(in.time) * 30.0f;
        float sh[3] = {0.6f + 0.3f * std::sin(tt * 0.0143f + 3 + fi * 21 + m.hueOffsets[3]),
                       0.6f + 0.3f * std::sin(tt * 0.0107f + 1 + fi * 13 + m.hueOffsets[1]),
                       0.6f + 0.3f * std::sin(tt * 0.0129f + 6 + fi * 9 + m.hueOffsets[2])};
        const float mx = std::max({sh[0], sh[1], sh[2]});
        for (float& v : sh) v = 0.5f + 0.5f * (v / mx);
        c.hue[std::size_t(i)] = {sh[0], sh[1], sh[2]};
        if (!(shaderAmount > 0.001f)) {
            c.shade[std::size_t(i)] = {1, 1, 1};
            continue;
        }
        for (float& v : sh) v = v * shaderAmount + (1.0f - shaderAmount);
        c.shade[std::size_t(i)] = {sh[0], sh[1], sh[2]};
    }
}

}  // namespace reforce::milk
