#pragma once
// One MilkDrop preset, CPU side (docs/milkdrop-design.md, route B). Each frame it runs the preset's code and returns
// what the GPU side (render/MilkPipeline) draws:
//   1. per-frame code (per_frame_init_ once at load): the frame's motion, wave, border, echo... values;
//   2. the warp mesh: per_pixel_ code at each mesh vertex -> where each vertex samples the previous frame (u, v);
//   3. the draws laid over the warped image, in MilkDrop's order: custom shapes (per instance), custom waves
//      (per_frame then per_point code), the main waveform (one of the 8 classic modes), darken-center, the borders;
//      motion vectors are drawn into the previous frame before the warp;
//   4. the composite values (gamma, video echo, brighten/darken/solarize/invert).
// Semantics follow MilkDrop 2 and projectM (the reference for parity, docs/milkdrop-design.md); where projectM ignores
// a per-frame value MilkDrop honors (wave_mode, wave_usedots, wave_thick, wave_additive), this follows MilkDrop.
//
// Coordinates: clip space x right, y DOWN, -1..1 (the GPU side flips y); image/texture space u right, v down, 0..1
// (0, 0 = top-left). Per-pixel x/y and cx/cy use image space (y = 0 at the top); waves, shapes and wave_y have y = 0 at
// the bottom, as MilkDrop documents.
//
// Shaders (warp_ / comp_ HLSL): warpShader()/compShader() hold the code; milk/MilkShader translates it to Metal and
// the GPU side runs it in place of the fixed-function warp and composite.

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "milk/Eel.hpp"
#include "milk/MilkAudio.hpp"
#include "milk/PresetFile.hpp"

namespace reforce::milk {

struct FrameInput {
    double time = 0.0;       // seconds
    int frame = 0;
    double fps = 60.0;
    double progress = 0.0;   // 0..1 through the preset's time on screen
    int width = 1280, height = 720;  // the render size in pixels
    int meshX = 48, meshY = 36;      // warp mesh cells (MilkDrop's default)
    const AudioData* audio = nullptr;
    // The main wave's alpha (docs/milkdrop-design.md "Choices"). MilkDrop (default): mode 1 x1.25, mode 3's own
    // alpha replaces the preset's, and "modulate by volume" scales by (vol - start) / (end - start) uncapped before
    // the 0..1 clamp. projectM: none of the three, and modulating by volume drops the mode 2/3/5 factors.
    bool projectMWaveAlpha = false;
    // Custom wave dots. MilkDrop (default): 1 pixel, 2 from 1024 wide, one more when thick. projectM on desktop GL:
    // always 1 (it never turns on program point size, so its size 2 for thick is ignored).
    bool projectMDots = false;
    // Motion vectors. MilkDrop (default): the grid starts at the top and mv_dy moves it up; each line shows the
    // motion of the point mirrored top to bottom (MilkDrop reads its mesh bottom-up and draws top-down), at least
    // 1/width long, from mv_a 0.001. projectM: the grid starts at the bottom and mv_dy moves it down (the same lines
    // at the same places when mv_y and mv_dy put the grid symmetrically), at least hypot(1.25/width, 1.25/height),
    // from mv_a 0.0001.
    bool projectMVectors = false;
    // reforce's fix (default; projectMVectors wins when both are set): MilkDrop's grid, length and threshold, but each
    // line shows the motion at its own spot (MilkDrop's and projectM's show the motion of the spot mirrored top to
    // bottom, which only looks right when the warp is symmetric top to bottom).
    bool fixedVectors = true;
    // The fixed warp's decay. MilkDrop (default): an 8-bit vertex color, (int)(decay * 255) & 255, so 0.98 is 249/255
    // and anything from 256/255 up wraps around to dark; a warp shader's hue_shader is white. projectM: decay as is,
    // capped at 1; a warp shader's hue_shader is the decay.
    bool projectMDecay = false;
    // reforce's fix (default; projectMDecay wins when both are set): MilkDrop's 8-bit steps, but decay clamped to 0..1
    // first, so a decay above 1 keeps the picture instead of wrapping it to dark.
    bool fixedDecay = true;
    // The warp mesh. MilkDrop (default): a warp shader's ang runs counterclockwise (the per-pixel ang), ang is +pi
    // along the left half of the middle row (-pi for the cells below it), and each cell is split from top-left to
    // bottom-right. projectM: a warp shader's ang runs clockwise, -pi along that seam, cells split the other way.
    bool projectMMesh = false;
    // Custom waveform waves. MilkDrop (default): up to 512 points read from the middle of the 480 samples (centered,
    // past the ends reads 0), sep shifts the left channel back and the right forward by sep/2. projectM: read from
    // the start, stretched over the 480 samples past 480 points, sep ignored.
    bool projectMWaves = false;
    // Colors. MilkDrop (default): every color goes to the GPU as 8 bits, (int)(x * 255) & 255 (truncated, wrapping
    // around past 1 and below 0); the main wave's color is clamped to 0..1 before its brighten. projectM: shapes and
    // custom waves wrap the float (Color::Modulo), borders and motion vectors pass floats on (the GPU clamps), the
    // main wave's color is not clamped before its brighten.
    bool projectMColors = false;
    // reforce's fix (default; projectMColors wins when both are set): every color clamped to 0..1 (NaN 0), so a color
    // just past 1 stays bright instead of wrapping to dark; the main wave as MilkDrop's, without the 8-bit truncation.
    bool fixedColors = true;
    // Main wave modes 2, 3 and 5 as MilkDrop draws them on its default canvas (the exact window size): no dimming
    // by canvas size (MilkDrop dims only at exactly 256, 512, 1024 or 2048 wide), and mode 3's alpha from the raw
    // treble energy squared (full in practice). Off: dimmed by size buckets as projectM does (Peter 2026-12-16: on).
    bool waveWindowCanvas = true;
    // The shaders' vol and vol_att (_c3.w, _c4.w). MilkDrop (default): a third of treb and treb_att (a slip in
    // MilkDrop: 0.3333f*(bass, mid, treb) is a comma expression). projectM: the real vol and vol_att.
    bool projectMVol = true;
    // Preset code arithmetic (eel::Globals::projectM). MilkDrop (default): ns-eel2 on the x87 with MilkDrop's FPU
    // settings: + - * / to single precision, truncated; x/0 = inf; % on the magnitudes. projectM (projectm-eval):
    // double precision, x/0 = 0, signed %.
    bool projectMCode = false;
    // reforce's fix (default on, Peter 2026-12-17): a NaN in the preset's own variables (and reg00-99) goes back to 0
    // before each frame's code, and in the per-frame variables right after it (before the q values go out). With
    // MilkDrop's math a 0/0 once (flexi - grind my glitch up: (bb-mn)/(mx-mn) on a first frame with level bass, mid
    // and treble) otherwise poisons a running sum for good and the picture stays black. Infinity is left alone.
    bool nanReset = true;
};

struct DrawVertex {
    float x, y;        // clip, y down
    float u, v;        // texture (textured shapes)
    float r, g, b, a;
};

enum class Prim : std::uint8_t { Triangles, Lines, LineStrip, Points };
enum class Blend : std::uint8_t { Alpha, Additive };

struct DrawCall {
    Prim prim = Prim::Triangles;
    Blend blend = Blend::Alpha;
    bool textured = false;  // samples the previous frame (custom shapes with textured=1)
    std::uint32_t first = 0, count = 0;
    float pointSize = 1.0f;  // pixels
};

struct DrawList {
    std::vector<DrawVertex> verts;
    std::vector<DrawCall> calls;
    void clear() {
        verts.clear();
        calls.clear();
    }
};

struct Composite {
    float gamma = 2.0f;
    float echoZoom = 2.0f, echoAlpha = 0.0f;
    int echoOrient = 0;
    bool brighten = false, darken = false, solarize = false, invert = false;
    // Per-corner tint (fShader): 1 = none. MilkDrop's corner order: top-right, top-left, bottom-right, bottom-left.
    std::array<std::array<float, 3>, 4> shade{{{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}}};
    // The same corner hues at full strength, whatever fShader says: a composite shader's hue_shader.
    std::array<std::array<float, 3>, 4> hue{{{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}}};
};

struct FrameOut {
    // The warp: (meshX + 1) x (meshY + 1) vertices, row by row from the top.
    int meshX = 0, meshY = 0;
    std::vector<float> warpPos;  // clip x, y per vertex
    std::vector<float> warpUV;   // where it samples the previous frame
    // A warp shader's rad and ang at each vertex: rad as per-pixel code sees it; ang counterclockwise on screen as
    // per-pixel code sees it (MilkDrop), or clockwise (projectM: FrameInput::projectMMesh).
    std::vector<float> warpRadAng;
    float decay = 0.98f;       // the fixed warp's
    float warpShaderColor = 1.0f;  // a warp shader's hue_shader (gray)
    bool milkdropMesh = true;  // MilkDrop's cell diagonals and ang seam (FrameInput::projectMMesh)
    bool wrap = true;          // MilkDrop: on above 0.5 (its snap point)
    bool wrapLoose = true;     // projectM: on above 0.0001 (the `wrap` choice)

    DrawList preWarp;  // motion vectors, drawn into the previous frame
    DrawList draws;    // shapes, waves, darken center, borders
    Composite comp;
    std::array<double, 32> q{};

    // What the warp and composite shaders read (MilkShader's _c2.._c6, _c13).
    float time = 0, fps = 60, frame = 0, progress = 0;
    std::array<float, 8> audio{1, 1, 1, 1, 1, 1, 1, 1};  // bass, mid, treb, vol, then the _att four
    std::array<float, 3> blurMin{0, 0, 0}, blurMax{1, 1, 1};
    float blur1EdgeDarken = 0.25f;
    // The main wave's color this frame (wave_r/g/b after the per-frame code, clamped, maximized when the preset says
    // so), drawn or not: what reforce paints the tracked body in (MilkDrop.Body wave).
    std::array<float, 3> waveColor{1, 1, 1};
};

// The preset's starting values (the file's base values over MilkDrop's defaults).
struct PresetBase {
    float gammaAdj = 2.0f, videoEchoZoom = 2.0f, videoEchoAlpha = 0.0f;
    int videoEchoOrientation = 0;
    float decay = 0.98f;
    int waveMode = 0;
    bool additiveWaves = false;
    float waveAlpha = 0.8f, waveScale = 1.0f, waveSmoothing = 0.75f;
    bool waveDots = false, waveThick = false;
    float waveParam = 0.0f;
    bool modWaveAlphaByVolume = false;
    float modWaveAlphaStart = 0.75f, modWaveAlphaEnd = 0.95f;
    float warpAnimSpeed = 1.0f, warpScale = 1.0f, zoomExponent = 1.0f, shader = 0.0f;
    bool maximizeWaveColor = true, texWrap = true, darkenCenter = false, redBlueStereo = false;
    bool brighten = false, darken = false, solarize = false, invert = false;
    float zoom = 1.0f, rot = 0.0f, cx = 0.5f, cy = 0.5f, dx = 0.0f, dy = 0.0f, warp = 1.0f, sx = 1.0f, sy = 1.0f;
    float waveR = 1.0f, waveG = 1.0f, waveB = 1.0f, waveX = 0.5f, waveY = 0.5f;
    float obSize = 0.01f, obR = 0, obG = 0, obB = 0, obA = 0;
    float ibSize = 0.01f, ibR = 0.25f, ibG = 0.25f, ibB = 0.25f, ibA = 0;
    float mvX = 12.0f, mvY = 9.0f, mvDX = 0.0f, mvDY = 0.0f, mvL = 0.9f, mvR = 1, mvG = 1, mvB = 1, mvA = 0;
    float blur1Min = 0, blur2Min = 0, blur3Min = 0, blur1Max = 1, blur2Max = 1, blur3Max = 1, blur1EdgeDarken = 0.25f;
    int presetVersion = 100, warpShaderVersion = 2, compShaderVersion = 2;

    static PresetBase from(const PresetFile& f);
};

class Preset {
public:
    // `seed`: the rand() streams (deterministic renders).
    explicit Preset(const PresetFile& file, std::uint64_t seed = 1);
    ~Preset();
    Preset(const Preset&) = delete;
    Preset& operator=(const Preset&) = delete;

    // Runs one frame. The first call also runs the init code (it needs the render size and audio).
    void frame(const FrameInput& in, FrameOut& out);

    const PresetBase& base() const { return base_; }
    bool hasWarpShader() const { return !warpShader_.empty(); }
    bool hasCompShader() const { return !compShader_.empty(); }
    const std::string& warpShader() const { return warpShader_; }
    const std::string& compShader() const { return compShader_; }
    // Code blocks that did not compile (MilkDrop skips them too).
    const std::vector<std::string>& diagnostics() const { return diagnostics_; }
    // The video echo tint's random phase (projectM and MilkDrop draw it per preset / per session);
    // settable so a comparison run can give both programs the same one.
    void setHueOffsets(const std::array<float, 4>& h);
    std::array<float, 4> hueOffsets() const;

    struct Impl;

private:
    PresetBase base_;
    std::string warpShader_, compShader_;
    std::vector<std::string> diagnostics_;
    std::unique_ptr<Impl> impl_;
};

}  // namespace reforce::milk
