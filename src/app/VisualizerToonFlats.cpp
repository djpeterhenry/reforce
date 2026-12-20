// Visualizer: flat toon dancers (engine/ToonFlats.hpp; docs/dancers-design.md "Flat toon dancers"). Peter 2026-12-19:
// "Carefully mask out the characters from the actual source video so I can try them out directly as dancers ... I
// think the flat cartoon look always facing the camera might be neat." The cutouts are local media (made by
// tools/toon_cutouts from a cartoon; never in the repo): reforce.Dancer.ToonFlatsDir, by default
// ~/reforce/toon_ref/cutouts, a subfolder per performer with its json and atlas. Session only, off until asked for.
#include "app/Visualizer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "engine/Log.hpp"
#include "render/DancerPipeline.hpp"

namespace reforce::app {

namespace {
// How far in front of and behind a toon's card the 3D dancers keep (the card is flat; their own body radius goes on top).
constexpr float kToonKeepDepth = 0.2f;
}  // namespace

namespace toonflat = engine::toonflat;
namespace fs = std::filesystem;

namespace {
std::string flatsDir(const std::string& pref) {
    if (!pref.empty() && pref.front() == '~') {
        const char* home = std::getenv("HOME");
        return std::string(home ? home : "") + pref.substr(1);
    }
    if (!pref.empty()) return pref;
    const char* home = std::getenv("HOME");
    return std::string(home ? home : "") + "/reforce/toon_ref/cutouts";
}

// The cutout called `name` in any case (commands come lowercased: "twinA" arrives as "twina"); none: as given.
std::string cutoutNamed(const std::vector<std::string>& names, const std::string& name) {
    auto lower = [](std::string t) {
        for (char& ch : t) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        return t;
    };
    for (const std::string& n : names)
        if (lower(n) == lower(name)) return n;
    return name;
}

std::vector<std::string> splitNames(const std::string& v) {
    std::vector<std::string> out;
    std::stringstream ss(v);
    std::string item;
    while (std::getline(ss, item, ','))
        if (!item.empty()) out.push_back(item);
    return out;
}
}  // namespace

std::string Visualizer::toonFlatsCommand(const std::string& key, const std::string& value) {
    if (key == "toonflatsize") {
        toonFlatScale_ = std::clamp(float(std::atof(value.c_str())), 0.3f, 3.0f);
        rlog("[reforce] toon flats: size %.2f\n", toonFlatScale_);
        return std::string();
    }
    if (key == "toonflatlight") {
        toonFlatLight_ = std::clamp(float(std::atof(value.c_str())), 0.0f, 1.0f);
        rlog("[reforce] toon flats: light from the visuals %.2f\n", toonFlatLight_);
        return std::string();
    }
    // toonflat NAME | -NAME: one performer out or off, the others left as they are (the panel's Each toon).
    if (key == "toonflat") {
        const bool drop = !value.empty() && value.front() == '-';
        std::string name = drop ? value.substr(1) : value;
        if (name.empty()) return "toonflat: NAME or -NAME";
        name = cutoutNamed(toonFlatNames(), name);
        if (toonFlatsUploaded_) {
            if (!toonGang_.setOne(name, !drop)) return "toonflat: no cutout \"" + name + "\" here";
            rlog("[reforce] toon flats: %s %s\n", name.c_str(), drop ? "off" : "on");
            return std::string();
        }
        if (toonFlatsAsked_) {  // still loading: change what was asked for
            std::vector<std::string> want = toonFlatsWant_.empty() ? toonFlatNames() : toonFlatsWant_;
            want.erase(std::remove(want.begin(), want.end(), name), want.end());
            if (!drop) {  // (one loop of a performer at a time)
                const auto names = toonFlatNames(), who = toonFlatPerformers();
                std::string mine = name;
                for (std::size_t k = 0; k < names.size() && k < who.size(); ++k)
                    if (names[k] == name) mine = who[k];
                for (std::size_t k = 0; k < names.size() && k < who.size(); ++k)
                    if (who[k] == mine) want.erase(std::remove(want.begin(), want.end(), names[k]), want.end());
                want.push_back(name);
            }
            if (want.empty()) return toonFlatsCommand("toonflats", "off");
            toonFlatsWant_ = want;
            return std::string();
        }
        if (drop) return std::string();  // (nobody out: nothing to send off)
        return toonFlatsCommand("toonflats", name);
    }
    // toonflats on | gang | off | NAME,NAME ...
    const bool off = value == "off" || value == "0";
    if (off) {
        toonFlatsAsked_ = false;
        toonGang_.set(false);
        rlog("[reforce] toon flats off\n");
        return std::string();
    }
    if (!dancers_) return "toonflats: no dance stage in this build";
    toonFlatsWant_ = value == "on" || value == "1" || value == "gang" || value == "all" ? std::vector<std::string>{}
                                                                                         : splitNames(value);
    for (std::string& n : toonFlatsWant_) n = cutoutNamed(toonFlatNames(), n);
    if (toonFlatsUploaded_) {
        const int n = toonGang_.set(true, toonFlatsWant_);
        if (n == 0) return "toonflats: none of \"" + value + "\" here";
        rlog("[reforce] toon flats: %d on the floor\n", n);
        return std::string();
    }
    const std::string dir = flatsDir(toonFlatsDir_);
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return "toonflats: nothing there (no folder " + dir + ")";
    toonFlatsAsked_ = true;
    if (!toonFlatsLoad_.valid()) {
        // The atlases decoded off the render thread; uploaded at the next step after they are in.
        // (Deterministic runs load in place: the next step has them, as offline renders need.)
        toonFlatsLoad_ = std::async(opts_.syncBuilds ? std::launch::deferred : std::launch::async, [dir]() {
            ToonFlatAtlases r;
            std::error_code ec2;
            std::vector<fs::path> jsons;
            for (const auto& e : fs::directory_iterator(dir, ec2)) {
                if (!e.is_directory(ec2)) continue;
                const fs::path j = e.path() / (e.path().filename().string() + ".json");
                if (fs::exists(j, ec2)) jsons.push_back(j);
            }
            std::sort(jsons.begin(), jsons.end());
            for (const auto& j : jsons) {
                std::ifstream in(j);
                std::stringstream text;
                text << in.rdbuf();
                toonflat::Clip c;
                const std::string err = toonflat::parseClip(text.str(), j.parent_path().string(), c);
                if (!err.empty()) {
                    r.error += j.string() + ": " + err + "; ";
                    continue;
                }
                if (c.name.empty()) c.name = j.parent_path().filename().string();
                render::ImageRgba8 img;
                if (!render::loadImageRgba8(c.atlas, img) || img.width != c.cols * c.cellW || img.height != c.rows * c.cellH) {
                    r.error += c.atlas + ": not loaded or not cols x rows cells; ";
                    continue;
                }
                toonflat::measureSolid(c, img.rgba.data(), img.width, img.height);
                r.clips.push_back(std::move(c));
                r.images.push_back(std::move(img));
            }
            return r;
        });
    }
    rlog("[reforce] toon flats: loading from %s\n", dir.c_str());
    return std::string();
}

std::vector<std::string> Visualizer::toonFlatNames() const {
    if (toonFlatsUploaded_) {
        std::vector<std::string> out;
        for (const auto& c : toonGang_.clips()) out.push_back(c.name);
        return out;
    }
    if (!toonFlatNamesRead_) {
        toonFlatNamesRead_ = true;
        const std::string dir = flatsDir(toonFlatsDir_);
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            if (!e.is_directory(ec)) continue;
            const std::string n = e.path().filename().string();
            if (fs::exists(e.path() / (n + ".json"), ec)) toonFlatNames_.push_back(n);
        }
        std::sort(toonFlatNames_.begin(), toonFlatNames_.end());
        for (const std::string& n : toonFlatNames_) {
            std::ifstream in(fs::path(dir) / n / (n + ".json"));
            std::stringstream text;
            text << in.rdbuf();
            toonflat::Clip c;
            toonflat::parseClip(text.str(), (fs::path(dir) / n).string(), c);
            toonFlatPerformers_.push_back(c.performer.empty() ? n : c.performer);
        }
    }
    return toonFlatNames_;
}

engine::FloorThing Visualizer::toonKeep(const engine::toonflat::Flat& f) {
    return {f.feet.x + 0.5f * (f.solidL + f.solidR), f.feet.z, kToonKeepDepth, 0.5f * std::max(0.0f, f.solidR - f.solidL)};
}

std::vector<std::string> Visualizer::toonFlatPerformers() const {
    if (toonFlatsUploaded_) {
        std::vector<std::string> out;
        for (const auto& c : toonGang_.clips()) out.push_back(c.who());
        return out;
    }
    toonFlatNames();
    return toonFlatPerformers_;
}

void Visualizer::stepToonFlats(double t) {
    const double dt = toonFlatsT_ < 0 ? 1.0 / 60.0 : std::clamp(t - toonFlatsT_, 0.0, 0.25);
    toonFlatsT_ = t;
    stage_.flats.clear();
    if (!dancers_) return;
    if (toonFlatsLoad_.valid() &&
        (opts_.syncBuilds || toonFlatsLoad_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
        ToonFlatAtlases r = toonFlatsLoad_.get();
        if (!r.error.empty()) rlog("[reforce] toon flats: %s\n", r.error.c_str());
        dancers_->clearFlatAtlases();
        for (std::size_t i = 0; i < r.images.size(); ++i)
            dancers_->setFlatAtlas(int(i), r.images[i].width, r.images[i].height, r.images[i].rgba.data());
        std::string names;
        for (const auto& c : r.clips) names += (names.empty() ? "" : ", ") + c.name;
        toonGang_.setClips(std::move(r.clips));
        toonFlatsUploaded_ = !toonGang_.clips().empty();
        if (!toonFlatsUploaded_) {
            rlog("[reforce] toon flats: nothing there (no cutouts in %s)\n", flatsDir(toonFlatsDir_).c_str());
            toonFlatsAsked_ = false;
        } else {
            rlog("[reforce] toon flats: %d cutouts (%s)\n", int(toonGang_.clips().size()), names.c_str());
            if (toonFlatsAsked_) {
                const int n = toonGang_.set(true, toonFlatsWant_);
                rlog("[reforce] toon flats: %d on the floor\n", n);
            }
        }
        toonFlatsAsked_ = false;
    }
    if (!toonGang_.active()) return;
    // The bar clock: frame 0 of every loop on the downbeat (no beat clock: a 110 BPM groove, as the dancers').
    const scene::SyncInput s = syncInput();
    const double beats = s.bpm > 0 ? (s.bar != 0 ? s.bar * 4.0 : s.beat) : t * 110.0 / 60.0;
    stage_.flatLight = toonFlatLight_;
    // Each toon's spot is fixed on the floor (Peter 2026-12-19: "I would think that they each have a fixed spot
    // independent of which ones are active"): worked out on the stage as the camera has it with the toons out
    // (kToonZoom: never less pulled back while any is out; a crowd pulls it back further), not the camera now (each
    // toon out used to pull it back further, which moved everyone). Never where the VIP area is, or would come up (at
    // its first size; as it grows with more VIPs, the toons in the way step aside with the rope, to the nearest place
    // clear of the others' spots): its corner on that same stage, which is where it reaches furthest right (pulled
    // back further, the frame's left edge and the corner with it go further left), so the toons stay clear and still.
    const engine::StageCamera fixedCam = crowdCamera(double(opts_.width) / double(opts_.height), kToonZoom);
    {
        const float w = vipRopes_.active() ? vipArea_.x1 - vipArea_.edgeX : engine::vip::kWidth;
        const engine::vip::Area va = engine::vip::area(fixedCam, w);
        toonGang_.setKeepOut(va.x1, va.z0);
    }
    toonGang_.step(dt, beats, fixedCam, toonFlatScale_, stage_.flats, &stage_.extraShadows);
    // The 3D dancers keep clear of them (as of the winter things: after stepWinter, which starts the list): the card is
    // flat and faces the camera, so a thin strip as wide as the solid drawing (every frame of its loop: the piano, the
    // bass's dust, the dog's guitar), from its left edge to its right.
    for (const auto& f : stage_.flats) {
        const engine::FloorThing k = toonKeep(f);
        winterKeeps_.push_back({k.x, k.z, k.r, k.hw});
    }
}

}  // namespace reforce::app
