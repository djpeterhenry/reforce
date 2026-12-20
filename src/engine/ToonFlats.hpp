#pragma once
// Flat toon dancers (Peter 2026-12-19, a prototype; docs/dancers-design.md "Flat toon dancers"): performers cut out of
// a cartoon as looped frame sequences, standing on the dance floor as flat cards that always face the camera, their
// loop locked to the beat (one loop per bar, or whatever span the clip says, phase-locked to the downbeat).
//
// The cutouts are local media, never in the repo: a folder (reforce.Dancer.ToonFlatsDir, by default
// ~/reforce/toon_ref/cutouts) with a subfolder per performer holding <name>.json and the atlas it names. Pure C++ (no
// Metal): the clip description, the beat lock, where the gang stands and what to draw each step.
//
// <name>.json (written by tools/toon_cutouts/matte.py):
//   { "name": "dog", "atlas": "dog_atlas.png", "frames": 36, "beats": 4, "cols": 6, "rows": 3,
//     "cell_w": 260, "cell_h": 330, "cells": [0, 0, 1, 1, ...],        // per loop frame: its drawing in the atlas
//     "anchor": [130, 318],                                             // the feet in the cell (px, from the top left)
//     "height_px": 290, "units_per_px": 0.0034,                         // size: px to stage units
//     "scene": [0.48, 0.95],                                            // where it stood: 0 left..1 right, 0 back..1 front
//     "gang": true }                                                    // false: only by name (an extra loop)                                           // where it stood: 0 left..1 right, 0 back..1 front

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/DancerRig.hpp"

namespace reforce::engine {
struct StageCamera;
}

namespace reforce::engine::toonflat {

using dance::V3;

struct Clip {
    std::string name;
    std::string atlas;       // the atlas image's path (the json's folder joined)
    int frames = 0;          // frames in one loop
    double beats = 4;        // beats one loop spans (a bar: 4)
    int cols = 1, rows = 1;  // the atlas grid
    int cellW = 0, cellH = 0;
    std::vector<int> cells;  // per loop frame: its cell
    float anchorX = 0, anchorY = 0;
    float heightPx = 0;
    float unitsPerPx = 0.0035f;
    float sceneU = 0.5f, sceneD = 0.5f;
    bool inGang = true;      // "gang": false: an extra loop of a performer, only out by name (never with the gang)
    // "performer": whose loop it is ("" or absent: its own name). Loops of one performer are either/or: bringing one
    // out sends the other off (the dog strumming, or with the guitar stood on the floor).
    std::string performer;
    const std::string& who() const { return performer.empty() ? name : performer; }
    // Where the drawing is solid across the cell (px, the opaque columns of every loop drawing together; measured from
    // the atlas by measureSolid; NaN: not measured, about the middle 60 % of the card then): the room it takes on the floor.
    float solidX0 = std::nanf(""), solidX1 = std::nanf("");
    // Each drawing's foot (by cell; NaN: none): its solid columns within kFootPx above the anchor's line (feet, the
    // piano's legs, the bass's endpin), where it touches the floor this frame (the snow it clears).
    std::vector<float> footX0, footX1;
    // Derived: the card's size in stage units and the anchor as a fraction of the cell.
    float width() const { return float(cellW) * unitsPerPx; }
    float height() const { return float(cellH) * unitsPerPx; }
};

// Parses a clip's json; `dir` is its folder (the atlas path is joined to it). Returns "" or what is wrong.
std::string parseClip(std::string_view json, const std::string& dir, Clip& out);

// Measures clip.solidX0/X1 from its atlas (rgba8, cols*cellW x rows*cellH): the columns where any of the loop's
// drawings has alpha over half. Peter 2026-12-19: "make sure they each carve out the right amount of space so that the
// 3D dancers won't intersect them" (the piano, the bass's dust and the dog's guitar reach well past the middle).
void measureSolid(Clip& c, const std::uint8_t* rgba, int width, int height);

// The loop frame showing `beats` beats after a downbeat (any count of beats, negative too): one loop every
// clip.beats beats, frame 0 on the downbeat (beats 0, clip.beats, 2 clip.beats ...).
int loopFrame(const Clip& c, double beats);

// How far back the gang's back row stands (stage z): deeper than the dancers' floor (the cartoon looks down on a deep
// stage; on reforce's shallow floor eleven of them stood in each other's way), still well in front of the wall of
// visuals (z -2).
inline constexpr float kGangBackZ = -1.55f;
// Where a performer who stood at (u, d) in the cartoon's scene (u: 0 left .. 1 right; d: 0 back .. 1 front) stands on
// the stage: z from the gang's back row (kGangBackZ, or the floor's back if that is further) to the floor's front, x
// across the floor's width there (a little in from the edges: `spread` of it).
V3 sceneSpot(const StageCamera& cam, float u, float d, float spread = 0.9f);

// One card to draw this step.
struct Flat {
    int clip = 0;            // index into the gang's clips (the atlas)
    V3 feet;                 // stage point the anchor stands on
    float width = 0, height = 0;  // the card (stage units)
    float anchorX = 0.5f, anchorY = 1.0f;  // the anchor in the card (fractions, from the top left)
    float uv[4] = {0, 0, 1, 1};            // the drawing in the atlas: u0, v0, u1, v1
    float alpha = 1;
    bool mirror = false;
    float solidL = 0, solidR = 0;  // the solid drawing from feet.x (stage units: its room on the floor)
    float footL = 0, footR = 0;    // where it touches the floor, from feet.x (stage units)
    bool moving = false;           // stepping aside (the VIP's rope): its feet clear no snow on the way
};

// The gang: performers brought out (all, or a few by name), each at its scene spot, popping in staggered and out.
class Gang {
public:
    void setClips(std::vector<Clip> clips);
    const std::vector<Clip>& clips() const { return clips_; }
    // Brings out `names` (empty: everyone in the gang, the extra loops left out) or sends everyone off (on false). Unknown names are skipped; returns how
    // many are out (or coming).
    int set(bool on, const std::vector<std::string>& names = {});
    // One performer out or off by name, the rest left as they are (the panel's Each toon); false: no such name.
    bool setOne(const std::string& name, bool on);
    // A corner nobody stands in (the VIP area, Peter 2026-12-19: "never spawn the toons inside where the VIP area could
    // be"): x left of x1 and z in front of z0, with room for the card; a toon whose scene spot falls in it stands just
    // outside instead, right of the side rope or behind the back rope, whichever is nearer. x1 NaN: none.
    void setKeepOut(float x1, float z0) { keepX1_ = x1, keepZ0_ = z0; }
    bool wanted() const;
    std::vector<std::string> wantedNames() const;  // the names wanted out, in clip order
    int count() const;    // how many are wanted out
    bool active() const;  // anyone shown at all (popping out too)
    // Advances by dt and fills `out` (back to front) and `shadows` (x, z, radius, strength) for this step at running
    // beat `beats` (counted from a downbeat: the bar clock times 4).
    void step(double dt, double beats, const StageCamera& cam, float scale, std::vector<Flat>& out,
              std::vector<std::array<float, 4>>* shadows = nullptr);
    // How far in each performer is (0..1), by clip.
    float shown(int clip) const;
    // Where every performer stands, out or not (their fixed spots), with the room its drawing takes: for placing
    // other things round them (the Christmas tree and snowman). Read only: nothing about the toons changes.
    struct Place {
        V3 feet;
        float solidL = 0, solidR = 0;  // the solid drawing from feet.x (stage units)
        float height = 0;              // the card's height (stage units)
    };
    std::vector<Place> places(const StageCamera& cam, float scale) const;

private:
    static std::pair<float, float> solidSpan(const Clip& c, float scale);
    std::vector<V3> spots(const StageCamera& cam, float scale) const;
    struct Member {
        bool want = false;
        float shown = 0;   // 0 .. 1
        float delay = 0;   // s before it starts popping in (the stagger)
        float x = 0, z = 0;  // where it stands (eased towards its spot: stepping aside for the VIP's rope)
        bool placed = false;
    };
    std::vector<Clip> clips_;
    std::vector<Member> members_;
    float keepX1_ = std::nanf(""), keepZ0_ = 0;
};

// The pop: a card's scale for how far in it is (0..1): overshoots a little, as the dancers' entrance.
float popScale(float shown);

}  // namespace reforce::engine::toonflat
