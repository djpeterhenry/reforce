#include "engine/MilkCatalog.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>

#include "json/Json.hpp"

namespace reforce::engine {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string keyOf(std::string rel) {  // as the screening writes it (tools/milk_screen clean())
    for (char& c : rel)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    while (!rel.empty() && rel.back() == ' ') rel.pop_back();
    return rel;
}

std::vector<std::string> splitTabs(const std::string& line) {
    std::vector<std::string> f;
    std::size_t start = 0;
    for (;;) {
        const auto t = line.find('\t', start);
        f.push_back(line.substr(start, t == std::string::npos ? std::string::npos : t - start));
        if (t == std::string::npos) return f;
        start = t + 1;
    }
}

std::mutex& decisionsMutex() {  // the panel and the layer's rescan may touch the file at once
    static std::mutex m;
    return m;
}

}  // namespace

bool milkPickable(const MilkPreset& p, const std::string& pick, bool screened, int mine) {
    if (pick == "all") return true;
    if (pick == "mine" && mine > 0) return p.decision == "keep";
    if (p.decision == "keep") return true;
    if (p.decision == "reject") return false;
    return !screened || p.verdict.empty() || p.verdict == "pass";
}

std::filesystem::path milkScreenDir(const std::filesystem::path& presetsDir) { return presetsDir / "screen"; }

std::map<std::string, std::string> readMilkDecisions(const std::filesystem::path& presetsDir) {
    std::map<std::string, std::string> out;
    std::lock_guard<std::mutex> lock(decisionsMutex());
    std::ifstream in(milkScreenDir(presetsDir) / "decisions.json");
    if (!in) return out;
    std::stringstream ss;
    ss << in.rdbuf();
    if (auto v = json::parse(ss.str()); v && v->isObject())
        for (const auto& [rel, d] : v->object)
            if (d.isString() && (d.str == "keep" || d.str == "reject")) out[rel] = d.str;
    return out;
}

std::string setMilkDecision(const std::filesystem::path& presetsDir, const std::string& rel, const std::string& decision) {
    const std::string key = keyOf(rel);
    if (key.empty()) return "no preset";
    if (!decision.empty() && decision != "keep" && decision != "reject") return "decision: keep | reject | (empty)";
    std::map<std::string, std::string> d = readMilkDecisions(presetsDir);
    if (decision.empty()) d.erase(key);
    else d[key] = decision;
    std::lock_guard<std::mutex> lock(decisionsMutex());
    const std::filesystem::path dir = milkScreenDir(presetsDir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    json::Writer w;
    w.beginObject();
    for (const auto& [k, v] : d) w.field(k, v);
    w.endObject();
    const std::filesystem::path tmp = dir / "decisions.json.tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return "cannot write " + tmp.string();
        out << w.str() << "\n";
        if (!out) return "cannot write " + tmp.string();
    }
    std::filesystem::rename(tmp, dir / "decisions.json", ec);
    return ec ? "cannot save decisions.json: " + ec.message() : std::string();
}

std::vector<MilkPreset> scanMilkPresets(const std::filesystem::path& dir) {
    std::vector<MilkPreset> list;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return list;
    for (auto it = std::filesystem::recursive_directory_iterator(
             dir,
             std::filesystem::directory_options::skip_permission_denied |
                 std::filesystem::directory_options::follow_directory_symlink,  // a linked presets folder too
             ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        const auto& p = it->path();
        if (!it->is_regular_file(ec) || lower(p.extension().string()) != ".milk") continue;
        MilkPreset e;
        e.path = p.string();
        std::filesystem::path rel = p.lexically_relative(dir);
        rel.replace_extension();
        e.rel = rel.generic_string();
        e.key = keyOf(e.rel);
        list.push_back(std::move(e));
    }
    std::sort(list.begin(), list.end(),
              [](const MilkPreset& a, const MilkPreset& b) { return lower(a.rel) < lower(b.rel); });
    // The screening: rel, verdict, warnings, ..., thumb (by the header's names).
    struct Screened {
        std::string verdict, warnings, thumb;
    };
    std::map<std::string, Screened> screened;
    {
        std::ifstream in(milkScreenDir(dir) / "screen.tsv");
        std::string line;
        int cVerdict = 1, cWarnings = 2, cThumb = -1;
        bool header = true;
        while (std::getline(in, line)) {
            const auto f = splitTabs(line);
            if (header) {
                header = false;
                if (!f.empty() && f[0] == "rel") {
                    for (int i = 0; i < int(f.size()); ++i) {
                        if (f[std::size_t(i)] == "verdict") cVerdict = i;
                        if (f[std::size_t(i)] == "warnings") cWarnings = i;
                        if (f[std::size_t(i)] == "thumb") cThumb = i;
                    }
                    continue;
                }
            }
            if (f.size() < 2) continue;
            auto at = [&](int i) { return i >= 0 && std::size_t(i) < f.size() ? f[std::size_t(i)] : std::string(); };
            screened[f[0]] = {at(cVerdict), at(cWarnings), at(cThumb)};
        }
    }
    // Picks by others: rel, tier, source.
    std::map<std::string, std::pair<int, std::string>> picks;
    {
        std::ifstream in(milkScreenDir(dir) / "picks.tsv");
        std::string line;
        while (std::getline(in, line)) {
            const auto f = splitTabs(line);
            if (f.size() < 3 || f[0] == "rel") continue;
            const int tier = std::atoi(f[1].c_str());
            if (tier > 0) picks[f[0]] = {tier, f[2]};
        }
    }
    const auto decisions = readMilkDecisions(dir);
    for (MilkPreset& e : list) {
        if (auto it = screened.find(e.key); it != screened.end()) {
            e.verdict = it->second.verdict;
            e.warnings = it->second.warnings;
            e.thumb = it->second.thumb;
        }
        if (auto it = decisions.find(e.key); it != decisions.end()) e.decision = it->second;
        if (auto it = picks.find(e.rel); it != picks.end()) {
            e.tier = it->second.first;
            e.source = it->second.second;
        }
    }
    return list;
}

std::string milkPresetsJson(const std::filesystem::path& presetsDir, const std::vector<MilkPreset>& list) {
    bool screened = false;
    for (const auto& p : list) screened = screened || !p.verdict.empty();
    json::Writer w;
    w.beginObject().field("dir", presetsDir.string()).field("screened", screened);
    w.key("presets").beginArray();
    for (const auto& p : list) {
        w.beginArray();
        w.value(p.rel).value(p.verdict).value(p.warnings).value(p.decision).value(p.thumb).value(p.tier).value(p.source);
        w.endArray();
    }
    w.endArray().endObject();
    return w.take();
}

}  // namespace reforce::engine
