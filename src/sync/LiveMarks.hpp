#pragma once
// reforce extension: marks made live, for later.
//
//   Good mixes: the favorites bar's "♥ Good mix" saves the songs in the mix right now (from rkbx_link's deck tracks and
//   how loud each deck is: DeckStarts::level). Pressed a little late, when only one deck is still up, the deck that
//   faded out in the last kRecentSeconds counts too. One JSON line per mix, appended to ~/reforce/mixes/good.jsonl,
//   which djtools' good_mixes.py reads (artist / title as rkbx_link reports them = djtools' export names):
//       {"id":"gm-1765170000123","at":"2026-12-07 21:04:05","epoch":1765170000.123,
//        "songs":[{"deck":1,"artist":..,"title":..,"tags":..,"position":312.5,"bpm":124.0,"level":0.0}, ...]}
//   songs in the order they came into the mix (the outgoing song first). An undo appends {"undo":"gm-...","at":..}.
//
//   Guests' hearts: every "Send a heart" (docs/guests.md), who sent it and the song playing, appended to
//   <settings folder>/Guests/hearts.jsonl and read back on launch, so the favorites bar's ♥ list shows hearts missed
//   live, earlier nights too:
//       {"at":"2026-12-07 21:04:05","epoch":1765170000.1,"id":<guest id>,"name":..,"vip":false,"gem":true,
//        "artist":..,"title":..}
//
// Pure and single-threaded (the render thread) apart from readHeartLog's file read.

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "sync/NowPlaying.hpp"

namespace reforce::sync {

struct MixSong {
    int deck = 0;            // 0..3
    DeckTrack track;
    double position = -1;    // s into the song when marked (a faded-out one: when it was last heard)
    double bpm = 0;
    double level = 0;        // in the mix when marked (0: had faded out)
    double inSince = 0;      // local time it came into the mix (orders them)
};

struct GoodMix {
    std::string id;          // "gm-<epoch ms>"
    double epoch = 0;        // wall clock, s since 1970
    std::vector<MixSong> songs;
    bool undone = false;
};

class GoodMixes {
public:
    static constexpr int kDecks = 4;
    static constexpr double kRecentSeconds = 90;  // a song faded out this recently is still part of the mix
    static constexpr double kMinLevel = 0.05;     // quieter than this in the mix: not heard

    // Every frame, per deck: what is loaded, how loud it is in the mix (0..1; without the controller's faders, 1 while
    // playing), where it is.
    void update(double now, int deck, const DeckTrack& track, double level, double position, double bpm);
    // The songs in the mix now: the audible ones, and while fewer than two, the most recently faded out (within
    // kRecentSeconds); one per song (the same song on two decks once); in the order they came in.
    std::vector<MixSong> pick(double now) const;

private:
    struct Deck {
        MixSong heard;           // as last heard (its track while audible)
        bool audible = false;
        double lastAudible = -1e9;
    };
    std::array<Deck, kDecks> d_{};
};

// "Artist A – Title → Artist B – Title" for the panel.
std::string mixText(const GoodMix& m);
std::string goodMixLine(const GoodMix& m);
std::string goodMixUndoLine(const std::string& id, double epoch);

struct HeartMark {
    double epoch = 0;
    std::string guestId, name;
    bool vip = false, gem = true;
    std::string artist, title;   // the song playing (now playing's cleaned title; "" unknown)
};

std::string heartLine(const HeartMark& h);
std::optional<HeartMark> parseHeartLine(std::string_view line);
// The last `keep` hearts of a hearts.jsonl (none when missing; bad lines skipped).
std::vector<HeartMark> readHeartLog(const std::string& path, std::size_t keep);

// Hearts from one guest close together (each within `gapSeconds` of the one before, during one song) as one row.
struct HeartGroup {
    double first = 0, last = 0;  // epochs
    std::string guestId, name;
    int count = 0;
    bool vip = false;
    int gems = 0;                // of count
    std::string artist, title;
};
// `hearts` oldest first; groups newest first, at most `maxGroups`.
std::vector<HeartGroup> groupHearts(const std::vector<HeartMark>& hearts, double gapSeconds, std::size_t maxGroups);

}  // namespace reforce::sync
