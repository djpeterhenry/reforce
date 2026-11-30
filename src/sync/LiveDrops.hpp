#pragma once
// reforce extension (PLAN 5O.5): the last few drops the detector fired live, with the song and the position in it, so
// Peter can call one false (or right) from the Rhythm card while he plays. Verdicts are appended to a JSON Lines file
// (~/reforce/drops/live.jsonl) that tools/drop_review merges into its feedback, as if marked on the review page.
// Single-threaded (the render thread), pure apart from appendVerdict's file write.

#include <cstdint>
#include <deque>
#include <string>

namespace reforce::sync {

struct LiveDrop {
    int id = 0;                // for beatset dropverdict ID=...
    std::string artist, title; // as rkbx_link reports them ("" without a playing deck)
    double position = -1;      // seconds into the song (-1: unknown)
    double epoch = 0;          // wall clock, seconds since 1970
    std::string verdict;       // "" | "false" | "right" | "maybe"
};

class LiveDrops {
public:
    static constexpr std::size_t kKeep = 6;
    const LiveDrop& add(std::string artist, std::string title, double position, double epoch);
    const std::deque<LiveDrop>& list() const { return drops_; }  // newest first
    // Sets the verdict on drop `id` ("" clears it); nullptr if it is no longer in the list or the verdict is unknown.
    const LiveDrop* setVerdict(int id, const std::string& verdict);

private:
    std::deque<LiveDrop> drops_;
    int nextId_ = 1;
};

bool liveVerdictKnown(const std::string& v);  // "", "false", "right", "maybe"
// One JSON line: {"artist":..,"title":..,"t":12.34,"v":"false","at":"2026-11-29 21:04:05"} (`at`: local time of the drop).
std::string liveVerdictLine(const LiveDrop& d);
// Appends the line (and a newline) to `path`, creating its folder; false with `error` set when it cannot.
bool appendLine(const std::string& path, const std::string& line, std::string* error = nullptr);

}  // namespace reforce::sync
