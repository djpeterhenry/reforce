#include "sync/LiveMarks.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <map>
#include <sstream>

#include "json/Json.hpp"

namespace reforce::sync {

namespace {
std::string localTime(double epoch) {
    char at[32] = "";
    const std::time_t secs = std::time_t(epoch);
    std::tm tm{};
    if (localtime_r(&secs, &tm)) std::strftime(at, sizeof at, "%Y-%m-%d %H:%M:%S", &tm);
    return at;
}
double round3(double x) { return std::round(x * 1000.0) / 1000.0; }
}  // namespace

void GoodMixes::update(double now, int deck, const DeckTrack& track, double level, double position, double bpm) {
    if (deck < 0 || deck >= kDecks) return;
    Deck& d = d_[std::size_t(deck)];
    const bool audible = level >= kMinLevel && !track.title.empty();
    if (audible) {
        // When it came into the mix (orders a good mix): a new song on the deck, or back after more than kRecentSeconds
        // out of it. Not a brief dip (Peter 2026-12-11: a mark came out in the wrong order: the outgoing song's fader
        // cut and back up after the incoming one came in made it the newer one).
        if (d.heard.track != track || now - d.lastAudible > kRecentSeconds) d.heard.inSince = now;
        d.heard.deck = deck;
        d.heard.track = track;
        d.heard.position = position;
        d.heard.bpm = bpm;
        d.lastAudible = now;
    }
    d.heard.level = audible ? level : 0;
    d.audible = audible;
}

std::vector<MixSong> GoodMixes::pick(double now) const {
    std::vector<MixSong> out;
    const auto has = [&](const DeckTrack& t) {
        return std::any_of(out.begin(), out.end(), [&](const MixSong& s) { return s.track == t; });
    };
    // The audible ones, loudest first (the same song twice: the louder).
    std::vector<const Deck*> on;
    for (const Deck& d : d_)
        if (d.audible) on.push_back(&d);
    std::sort(on.begin(), on.end(), [](const Deck* a, const Deck* b) { return a->heard.level > b->heard.level; });
    for (const Deck* d : on)
        if (!has(d->heard.track)) out.push_back(d->heard);
    // ... then the most recently faded out.
    std::vector<const Deck*> gone;
    for (const Deck& d : d_)
        if (!d.audible && !d.heard.track.title.empty() && now - d.lastAudible <= kRecentSeconds) gone.push_back(&d);
    std::sort(gone.begin(), gone.end(), [](const Deck* a, const Deck* b) { return a->lastAudible > b->lastAudible; });
    for (const Deck* d : gone) {
        if (out.size() >= 2) break;
        if (!has(d->heard.track)) out.push_back(d->heard);
    }
    std::stable_sort(out.begin(), out.end(), [](const MixSong& a, const MixSong& b) { return a.inSince < b.inSince; });
    return out;
}

std::string mixText(const GoodMix& m) {
    std::string s;
    for (const MixSong& x : m.songs) {
        if (!s.empty()) s += " → ";
        s += x.track.artist.empty() ? x.track.title : x.track.artist + " – " + x.track.title;
    }
    return s;
}

std::string goodMixLine(const GoodMix& m) {
    json::Writer w;
    w.beginObject().field("id", m.id).field("at", localTime(m.epoch)).field("epoch", round3(m.epoch));
    w.key("songs").beginArray();
    for (const MixSong& s : m.songs)
        w.beginObject()
            .field("deck", s.deck + 1)
            .field("artist", s.track.artist)
            .field("title", s.track.title)
            .field("tags", s.track.tags)
            .field("position", round3(s.position))
            .field("bpm", round3(s.bpm))
            .field("level", round3(s.level))
            .endObject();
    w.endArray().endObject();
    return w.take();
}

std::string goodMixUndoLine(const std::string& id, double epoch) {
    json::Writer w;
    w.beginObject().field("undo", id).field("at", localTime(epoch)).endObject();
    return w.take();
}

std::string heartLine(const HeartMark& h) {
    json::Writer w;
    w.beginObject()
        .field("at", localTime(h.epoch))
        .field("epoch", round3(h.epoch))
        .field("id", h.guestId)
        .field("name", h.name)
        .field("vip", h.vip)
        .field("gem", h.gem)
        .field("artist", h.artist)
        .field("title", h.title)
        .endObject();
    return w.take();
}

std::optional<HeartMark> parseHeartLine(std::string_view line) {
    auto j = json::parse(line);
    if (!j || !j->isObject()) return std::nullopt;
    const json::Value* e = j->get("epoch");
    if (!e || !e->isNumber()) return std::nullopt;
    HeartMark h;
    h.epoch = e->num;
    const auto str = [&](const char* k, std::string& out) {
        if (const json::Value* v = j->get(k); v && v->isString()) out = v->str;
    };
    const auto flag = [&](const char* k, bool& out) {
        if (const json::Value* v = j->get(k); v && v->isBool()) out = v->b;
    };
    str("id", h.guestId);
    str("name", h.name);
    str("artist", h.artist);
    str("title", h.title);
    flag("vip", h.vip);
    flag("gem", h.gem);
    return h;
}

std::vector<HeartMark> readHeartLog(const std::string& path, std::size_t keep) {
    std::vector<HeartMark> out;
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        if (auto h = parseHeartLine(line)) out.push_back(std::move(*h));
        if (out.size() > keep * 2) out.erase(out.begin(), out.end() - std::ptrdiff_t(keep));
    }
    if (out.size() > keep) out.erase(out.begin(), out.end() - std::ptrdiff_t(keep));
    return out;
}

std::vector<HeartGroup> groupHearts(const std::vector<HeartMark>& hearts, double gapSeconds, std::size_t maxGroups) {
    std::vector<HeartGroup> groups;  // oldest first while building
    std::map<std::string, std::size_t> open;  // guest (id, else name) -> their latest group
    for (const HeartMark& h : hearts) {
        const std::string who = h.guestId.empty() ? "name:" + h.name : h.guestId;
        auto it = open.find(who);
        if (it != open.end()) {
            HeartGroup& g = groups[it->second];
            if (h.epoch - g.last <= gapSeconds && h.artist == g.artist && h.title == g.title) {
                g.last = h.epoch;
                ++g.count;
                g.gems += h.gem ? 1 : 0;
                g.vip = g.vip || h.vip;
                if (g.name.empty()) g.name = h.name;
                continue;
            }
        }
        open[who] = groups.size();
        groups.push_back({h.epoch, h.epoch, h.guestId, h.name, 1, h.vip, h.gem ? 1 : 0, h.artist, h.title});
    }
    std::reverse(groups.begin(), groups.end());
    if (groups.size() > maxGroups) groups.resize(maxGroups);
    return groups;
}

}  // namespace reforce::sync
