#pragma once
// Messages to the guests (docs/say.md): text typed in the control panel, shown over the output either as big type in
// the middle of the picture or as a speech bubble following the DJ's tracked head (engine/Body's pose). Pure C++,
// unit-tested (tests/test_engine_say.cpp); drawn by app::Visualizer::encodeSay with render/TextOverlay.

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "engine/Body.hpp"

namespace reforce::engine::say {

enum class Style : int { Big = 0, Head = 1 };
const char* styleName(Style s);
std::optional<Style> parseStyle(const std::string& s);

constexpr std::size_t kMaxBytes = 280;   // a message's longest text (UTF-8 bytes)

// How long a message shows: "auto" (by its length), "hold" (until cleared) or seconds 3..120. -1 = hold.
std::optional<double> parseTime(const std::string& s);   // auto -> 0, hold -> -1, seconds
double autoSeconds(const std::string& text);             // 5 s + 0.08 s a character, at most 20 s
double showSeconds(double time, const std::string& text);  // time 0 = auto; -1 = hold (infinity)

// Big type: the text wrapped on spaces into lines of at most `maxChars` characters (code points; a newline always
// breaks), at most `maxLines` (the last one keeps the rest; the layout shrinks it to fit).
std::vector<std::string> wrap(const std::string& text, int maxChars, int maxLines);

// Where the head is, from the smoothed pose's joints mapped to the output (uv 0..1, top-left; [2] = weight 0..1).
struct Head {
    bool found = false;
    double x = 0, top = 0;   // px: the head's middle and the top of the head (estimated above the eyes)
    double size = 0;         // px: about the head's width
    double weight = 0;       // 0..1: how sure (the face joints' weight)
};
using ScreenJoints = std::array<std::array<double, 3>, kPoseJoints>;
Head headFrom(const ScreenJoints& j, double W, double H);

// The bubble beside the head: which side it goes (+1 = to the right of the head, -1 = left). Keeps `side` while the
// bubble still fits there; otherwise the side with more room.
int pickSide(int side, double headX, double bubbleW, double W, double margin);

// A point that follows its target smoothly (a critically damped spring, ~`seconds` to settle).
struct Follow {
    double x = 0, y = 0, vx = 0, vy = 0;
    bool primed = false;
    void step(double tx, double ty, double dt, double seconds = 0.25);
    void snap(double tx, double ty) { x = tx; y = ty; vx = vy = 0; primed = true; }
};

}  // namespace reforce::engine::say
