#pragma once
// A .milk preset file: "key=value" lines (MilkDrop 1.x/2.x, also the [preset00] header), read the way MilkDrop and
// projectM read them: keys are case-insensitive, the first occurrence of a key wins, lines without '=' (or a space)
// are ignored. Code lives in numbered keys (per_frame_1, per_frame_2, ...; warp_1=`...): code() joins them with
// newlines and drops the leading backtick of shader lines.

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace reforce::milk {

class PresetFile {
public:
    // Parses the text of a .milk file. Empty when nothing parses.
    static PresetFile parse(std::string_view text);
    // Reads and parses a file; nullopt when it cannot be read or holds nothing.
    static std::optional<PresetFile> load(const std::string& path);

    bool empty() const { return values_.empty(); }
    bool has(std::string_view key) const;
    const std::string* raw(std::string_view key) const;

    float getFloat(std::string_view key, float fallback) const;
    int getInt(std::string_view key, int fallback) const;
    bool getBool(std::string_view key, bool fallback) const { return getInt(key, fallback ? 1 : 0) > 0; }
    std::string getString(std::string_view key, const std::string& fallback = {}) const;

    // prefix1, prefix2, ... until the first missing number, joined by `separator` (a newline: what MilkDrop does
    // for line comments; some presets split a name over two lines and only compile joined without one).
    std::string code(std::string_view prefix, std::string_view separator = "\n") const;

    const std::unordered_map<std::string, std::string>& values() const { return values_; }

private:
    std::unordered_map<std::string, std::string> values_;
};

}  // namespace reforce::milk
