#include "engine/Say.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace reforce::engine::say {

const char* styleName(Style s) { return s == Style::Head ? "head" : "big"; }

std::optional<Style> parseStyle(const std::string& s) {
    if (s == "big") return Style::Big;
    if (s == "head") return Style::Head;
    return std::nullopt;
}

std::optional<double> parseTime(const std::string& s) {
    if (s == "auto") return 0.0;
    if (s == "hold") return -1.0;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (s.empty() || !end || *end || !std::isfinite(v) || v < 3 || v > 120) return std::nullopt;
    return v;
}

namespace {
// UTF-8 code points (continuation bytes not counted).
int chars(const std::string& s) {
    int n = 0;
    for (unsigned char c : s) n += (c & 0xC0) != 0x80;
    return n;
}
}  // namespace

double autoSeconds(const std::string& text) { return std::min(20.0, 5.0 + 0.08 * chars(text)); }

double showSeconds(double time, const std::string& text) {
    if (time < 0) return std::numeric_limits<double>::infinity();
    return time > 0 ? time : autoSeconds(text);
}

std::vector<std::string> wrap(const std::string& text, int maxChars, int maxLines) {
    std::vector<std::string> lines;
    std::string cur;
    auto flush = [&] {
        if (!cur.empty()) lines.push_back(cur);
        cur.clear();
    };
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '\n') {
            flush();
            ++i;
            continue;
        }
        if (text[i] == ' ') {
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\n') ++j;
        const std::string word = text.substr(i, j - i);
        i = j;
        if (!cur.empty() && chars(cur) + 1 + chars(word) > maxChars && int(lines.size()) + 1 < maxLines) flush();
        cur += (cur.empty() ? "" : " ") + word;
    }
    flush();
    // More lines than allowed (newlines): the rest joins the last one.
    while (maxLines > 0 && int(lines.size()) > maxLines) {
        lines[lines.size() - 2] += " " + lines.back();
        lines.pop_back();
    }
    return lines;
}

Head headFrom(const ScreenJoints& j, double W, double H) {
    Head h;
    auto seen = [&](int k) { return j[std::size_t(k)][2] >= 0.3; };
    auto px = [&](int k) { return std::array<double, 2>{j[std::size_t(k)][0] * W, j[std::size_t(k)][1] * H}; };
    auto dist = [&](int a, int b) { return std::hypot(px(a)[0] - px(b)[0], px(a)[1] - px(b)[1]); };
    double sx = 0, sw = 0, wmax = 0;
    for (int k : {JNose, JLeftEye, JRightEye, JLeftEar, JRightEar})
        if (seen(k)) {
            sx += px(k)[0] * j[std::size_t(k)][2];
            sw += j[std::size_t(k)][2];
            wmax = std::max(wmax, j[std::size_t(k)][2]);
        }
    if (sw <= 0) return h;
    // The eyes' height (or the nose's, or the ears').
    double ey = 0;
    if (seen(JLeftEye) || seen(JRightEye)) {
        int n = 0;
        for (int k : {JLeftEye, JRightEye})
            if (seen(k)) ey += px(k)[1], ++n;
        ey /= n;
    } else if (seen(JNose)) {
        ey = px(JNose)[1];
    } else {
        int n = 0;
        for (int k : {JLeftEar, JRightEar})
            if (seen(k)) ey += px(k)[1], ++n;
        ey /= n;
    }
    // Head width: from whichever spans are there (ears apart ~ the head; eyes apart ~ 0.4 of it; nose to the neck
    // point between the shoulders ~ the head's width too).
    double size = 0;
    if (seen(JLeftEar) && seen(JRightEar)) size = std::max(size, dist(JLeftEar, JRightEar));
    if (seen(JLeftEye) && seen(JRightEye)) size = std::max(size, 2.5 * dist(JLeftEye, JRightEye));
    if (seen(JNose) && seen(JNeck)) size = std::max(size, 1.0 * dist(JNose, JNeck));
    if (size <= 0) size = 0.08 * H;
    h.found = true;
    h.x = sx / sw;
    h.top = ey - 0.65 * size;
    h.size = size;
    h.weight = wmax;
    return h;
}

int pickSide(int side, double headX, double bubbleW, double W, double margin) {
    const double roomRight = W - margin - headX, roomLeft = headX - margin;
    // The bubble overhangs the head by about 80 % of its width on its side.
    const double need = 0.8 * bubbleW;
    if (side > 0 && roomRight >= need) return 1;
    if (side < 0 && roomLeft >= need) return -1;
    return roomRight >= roomLeft ? 1 : -1;
}

void Follow::step(double tx, double ty, double dt, double seconds) {
    if (!primed) {
        snap(tx, ty);
        return;
    }
    if (!(dt > 0)) return;
    // Critically damped: x'' = w^2 (t - x) - 2 w x'; settled in about 4 / w.
    const double w = 4.0 / std::max(0.02, seconds);
    const int n = std::max(1, int(std::ceil(dt / 0.004)));
    const double h = dt / n;
    for (int i = 0; i < n; ++i) {
        vx += (w * w * (tx - x) - 2 * w * vx) * h;
        vy += (w * w * (ty - y) - 2 * w * vy) * h;
        x += vx * h;
        y += vy * h;
    }
}

}  // namespace reforce::engine::say
