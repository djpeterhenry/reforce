#include "sync/LiveDrops.hpp"

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>

namespace reforce::sync {

const LiveDrop& LiveDrops::add(std::string artist, std::string title, double position, double epoch) {
    LiveDrop d;
    d.id = nextId_++;
    d.artist = std::move(artist);
    d.title = std::move(title);
    d.position = position;
    d.epoch = epoch;
    drops_.push_front(std::move(d));
    while (drops_.size() > kKeep) drops_.pop_back();
    return drops_.front();
}

const LiveDrop* LiveDrops::setVerdict(int id, const std::string& verdict) {
    if (!liveVerdictKnown(verdict)) return nullptr;
    for (LiveDrop& d : drops_)
        if (d.id == id) {
            d.verdict = verdict;
            return &d;
        }
    return nullptr;
}

bool liveVerdictKnown(const std::string& v) { return v.empty() || v == "false" || v == "right" || v == "maybe"; }

namespace {
std::string quoted(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += char(c);
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        } else {
            out += char(c);
        }
    }
    return out + "\"";
}
}  // namespace

std::string liveVerdictLine(const LiveDrop& d) {
    char t[32], at[32] = "";
    std::snprintf(t, sizeof t, "%.2f", d.position);
    const std::time_t secs = std::time_t(d.epoch);
    std::tm tm{};
    if (localtime_r(&secs, &tm)) std::strftime(at, sizeof at, "%Y-%m-%d %H:%M:%S", &tm);
    return "{\"artist\":" + quoted(d.artist) + ",\"title\":" + quoted(d.title) + ",\"t\":" + t +
           ",\"v\":" + quoted(d.verdict) + ",\"at\":" + quoted(at) + "}";
}

bool appendLine(const std::string& path, const std::string& line, std::string* error) {
    std::error_code ec;
    const std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::app);
    if (f) f << line << '\n';
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    return true;
}

}  // namespace reforce::sync
