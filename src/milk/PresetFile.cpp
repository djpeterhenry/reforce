#include "milk/PresetFile.hpp"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace reforce::milk {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

}  // namespace

PresetFile PresetFile::parse(std::string_view text) {
    PresetFile f;
    std::size_t start = 0;
    auto line = [&](std::size_t end) {
        if (end <= start) return;
        const std::string_view l = text.substr(start, end - start);
        const std::size_t d = l.find_first_of(" =");
        if (d == std::string_view::npos || d == 0) return;
        f.values_.emplace(lower(l.substr(0, d)), std::string(l.substr(d + 1)));  // emplace keeps the first
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\r' || c == '\n') {
            line(i);
            start = i + 1;
        } else if (c == '\0') {
            break;
        }
    }
    line(text.size());
    return f;
}

std::optional<PresetFile> PresetFile::load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    if (text.size() > (1u << 20)) return std::nullopt;  // projectM's limit; no real preset is near it
    PresetFile f = parse(text);
    if (f.empty()) return std::nullopt;
    return f;
}

const std::string* PresetFile::raw(std::string_view key) const {
    const auto it = values_.find(lower(key));
    return it == values_.end() ? nullptr : &it->second;
}

bool PresetFile::has(std::string_view key) const { return raw(key) != nullptr; }

float PresetFile::getFloat(std::string_view key, float fallback) const {
    const std::string* v = raw(key);
    if (!v) return fallback;
    const char* s = v->c_str();
    char* end = nullptr;
    const double d = std::strtod(s, &end);
    return end == s ? fallback : float(d);
}

int PresetFile::getInt(std::string_view key, int fallback) const {
    const std::string* v = raw(key);
    if (!v) return fallback;
    const char* s = v->c_str();
    char* end = nullptr;
    const long n = std::strtol(s, &end, 10);
    return end == s ? fallback : int(n);
}

std::string PresetFile::getString(std::string_view key, const std::string& fallback) const {
    const std::string* v = raw(key);
    return v ? *v : fallback;
}

std::string PresetFile::code(std::string_view prefix, std::string_view separator) const {
    const std::string p = lower(prefix);
    std::string out;
    for (int i = 1; i <= 99999; ++i) {
        const auto it = values_.find(p + std::to_string(i));
        if (it == values_.end()) break;
        std::string_view l = it->second;
        if (!l.empty() && l.front() == '`') l.remove_prefix(1);
        out.append(l);
        out.append(separator);
    }
    return out;
}

}  // namespace reforce::milk
