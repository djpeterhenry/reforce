// Visualizer: beat clock, phrase lines from deck starts, kick zoom, beat settings, the now-playing overlay.
#include "app/Visualizer.hpp"

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <thread>

#include <pthread.h>

#include "audio/Analyzer.hpp"
#include "engine/DanceClips.hpp"
#include "engine/MediaOptions.hpp"
#include "engine/Log.hpp"
#include "engine/Perf.hpp"
#include "lights/LightsOutput.hpp"
#include "render/ImageFiles.hpp"
#include "render/LightsCapture.hpp"
#include "scene/SceneConfig.hpp"
#include "scene/SceneFile.hpp"

#include <limits>

#include "app/VisualizerInternal.hpp"

namespace reforce::app {
using engine::Layer;
using namespace visdetail;

void Visualizer::stepBeatClock(double t, const audio::AudioFrame* audio) {
    beatClockDt_ = beatClockT_ < 0 ? 0.0 : std::max(0.0, t - beatClockT_);
    beatClockT_ = t;
    sync::BeatClockConfig cfg = beatClock_.config();
    if (cfg.source != opts_.prefs.beatClockSource || cfg.audioOffsetMs != opts_.prefs.beatClockAudioOffsetMs ||
        cfg.steady != opts_.prefs.beatClockSteadyTempo || cfg.outputOffsetMs != beatOffsetMs()) {
        cfg.outputOffsetMs = beatOffsetMs();
        cfg.source = opts_.prefs.beatClockSource;
        cfg.audioOffsetMs = opts_.prefs.beatClockAudioOffsetMs;
        cfg.steady = opts_.prefs.beatClockSteadyTempo;
        beatClock_.setConfig(cfg);
    }
    sync::BeatClockInput in;
    if (audio) {
        in.linkOn = audio->linkOn;
        in.linkBpm = audio->linkBpm;
        in.linkBeat = audio->linkBeat;
        in.linkQuantum = audio->linkQuantum;
        // With a Link session BEAT/TEMPO may follow Link (reforce.Link.DriveBeat); the clock uses Link then anyway.
        in.audioTempo = audio->tempo;
        in.audioBeat = audio->beat;
        in.audioStrength = audio->beatStrength;
        in.audioLowShare = audio->beatLowShare;
        in.audioKick = audio->kickPresent;
        in.audioKickness = audio->beatKickness;
        in.audioBeatness = audio->beatBeatness;
        in.kickPhase = audio->kickPhase;
        in.kickPhaseLock = audio->kickPhaseLock;
        in.foldPhase = audio->beatFoldPhase;
        in.foldConf = audio->beatFoldConf;
        in.filterPhase = audio->beatFilterPhase;
        in.filterConf = audio->beatFilterConf;
        lastAudioTempo_ = audio->tempo;
        lastKick_ = audio->kickPresent;
        const bool changed = (lastAudioTempo_ > 0) != (loggedAudioTempo_ > 0) ||
                             (lastAudioTempo_ > 0 && std::abs(lastAudioTempo_ / loggedAudioTempo_ - 1.0) > 0.03);
        if (changed) {
            rlog("[reforce] audio tempo %.1f -> %.1f BPM%s\n", loggedAudioTempo_, lastAudioTempo_,
                 lastKick_ ? "" : " (no kick)");
            loggedAudioTempo_ = lastAudioTempo_;
        }
    }
    const sync::BeatSource before = beatClock_.state().source;
    const sync::BeatClockState& s = beatClock_.update(beatClockDt_, in);
    if (lightsOut_ && lights_.enabled && lights_.pulse > 0) lightsOut_->setBeat(s.beat, s.bpm, s.confident);
    if (s.source != before)
        rlog("[reforce] beat clock: %s%s\n", sync::beatSourceName(s.source),
             s.source == sync::BeatSource::None ? "" : (" at " + std::to_string(int(std::lround(s.bpm))) + " BPM").c_str());
    // Phrases (PLAN 5O.1): loudness = the mean of LEVEL and BASS (a drop is mostly bass).
    const std::string howBefore = phrase_.state().how;
    const double originBefore = phrase_.state().origin;
    const sync::PhraseState& ps = phrase_.update(s, audio ? 0.5 * (audio->level + audio->bass) : 0.0);
    if (ps.how == "auto" && (howBefore != "auto" || ps.origin != originBefore))
        rlog("[reforce] phrase: lines found at beat %.0f of %d (confidence %.2f)\n", ps.origin,
             int(std::lround(ps.bars * ps.quantum)), ps.confidence);
    stepDeckStarts(s);
    // Drops (PLAN 5O.5): from the raw low end (not BASS, which is auto-gained) and 8 band levels; with known phrase
    // lines (a deck start, set by hand, or found) drops land only on 4-bar lines. A drop most likely starts a phrase.
    sync::DropInput din;
    if (audio) {
        din.low = audio->low;
        din.bands = audio->bands.data();
        din.nbands = int(audio->bands.size());
    }
    if (ps.on && (ps.how == "deck" || ps.aligned)) din.phraseOrigin = ps.origin;
    din.gridOrigin = songGridOrigin(s, &din.startsOnly, &din.chorus);
    drop_.update(beatClockDt_, s, din);
    if (drop_.dropped() && drop_.byHand()) {
        // By hand: everything a heard drop does, but not a phrase hint (a tap is rarely on the line) and not in the
        // Rhythm card's list of detected drops (that is for calling the detector right or wrong).
        dropPending_ = milkDropPending_ = true;
        rlog("[reforce] drop #%d by hand (beat %.1f)\n", drop_.state().drops, drop_.state().lastDropBeat);
    } else if (drop_.dropped()) {
        dropPending_ = milkDropPending_ = true;
        phrase_.hint(drop_.state().lastDropBeat, 2.0);
        rlog("[reforce] drop #%d at %.1f s (beat %.1f)\n", drop_.state().drops, beatClockT_, drop_.state().lastDropBeat);
        // For the Rhythm card's list: the song and where in it.
        std::string artist, title;
        double pos = -1;
        if (const int d = songDeck(); d >= 0) {
            const sync::DeckTrack track = deckFeed_->track(d);
            artist = track.artist;
            title = track.title;
            pos = deckClocks_[std::size_t(d)].position(sync::DeckFeed::now());
        }
        const double epoch =
            std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        liveDrops_.add(artist, title, pos, epoch);
    }
    stepKick(audio);
}

void Visualizer::stepDeckStarts(const sync::BeatClockState& s) {
    // Deck starts (PLAN 5O.8): the song just brought in started on a phrase line.
    if (!deckFeed_) return;
    deckFeed_->drain(deckStarts_, [this](double now, const sync::DeckFrame& f) {
        if (f.deck >= 0 && f.deck < sync::DeckStarts::kDecks) {
            deckClocks_[std::size_t(f.deck)].frame(now, f);
            deckFrames_[std::size_t(f.deck)] = {f, now};
        }
    });
    // A jump moves the master deck's bar phase and rkbx_link then moves Link's timeline to match; that arrives
    // after the jump's frame, so a start is placed only once Link has settled.
    const double now = sync::DeckFeed::now();
    {
        std::array<sync::NowPlayingDeck, sync::NowPlaying::kDecks> decks;
        for (int i = 0; i < sync::NowPlaying::kDecks; ++i) {
            decks[std::size_t(i)].track = deckFeed_->track(i);
            decks[std::size_t(i)].level = deckStarts_.level(i);
            const sync::DeckFrame& f = deckFrames_[std::size_t(i)].first;
            const double level = deckStarts_.fadersSeen() ? decks[std::size_t(i)].level
                                 : deckStarts_.deck(i).playing  ? 1.0
                                                                : 0.0;
            goodMixPick_.update(now, i, decks[std::size_t(i)].track, level,
                                deckClocks_[std::size_t(i)].position(now), f.bpm);
        }
        const sync::NowPlayingText before = nowPlaying_.text();
        nowPlaying_.update(now, decks, deckFeed_->masterDeck(), deckStarts_.fadersSeen());
        const sync::NowPlayingText& t = nowPlaying_.text();
        if (!(t == before)) {
            if (t.show != before.show || t.artist != before.artist || t.title != before.title)
                rlog("[reforce] now playing: %s\n", t.show ? ("deck " + std::to_string(t.deck + 1) + " " + t.artist +
                                                             " - " + t.title + (t.year.empty() ? "" : " (" + t.year + ")"))
                                                                .c_str()
                                                       : "(none)");
            if (t.vocal != before.vocal || t.vocalTitle != before.vocalTitle)
                rlog("[reforce] now playing vocal: %s\n",
                     t.vocal ? ("deck " + std::to_string(t.vocalDeck + 1) + " " + t.vocalArtist + " - " + t.vocalTitle).c_str()
                             : "(none)");
        }
    }
    stepLyrics(now);
    for (const sync::DeckCommit& c : deckStarts_.take()) deckPending_.emplace_back(now + 0.4, c);
    std::vector<sync::DeckCommit> due;
    for (auto it = deckPending_.begin(); it != deckPending_.end();) {
        if (it->first <= now) {
            due.push_back(it->second);
            it = deckPending_.erase(it);
        } else {
            ++it;
        }
    }
    stepPhraseRestarts(s, now);
    for (const sync::DeckCommit& c : due) {
        if (!deckStartsOn_ || !phrase_.state().on) continue;
        // Beats since the start as of now (the commit is as of its last rkbx frame).
        const double elapsed = c.elapsed + std::max(0.0, sync::DeckFeed::now() - c.at) * c.bpm / 60.0;
        const double before = phrase_.state().origin;
        phrase_.startAt(s.beat - elapsed, c.deck);
        rlog("[reforce] phrase: deck %d %s, %.1f beats ago -> phrase line at beat %.0f of %d (was %.0f, %s)\n",
             c.deck + 1, c.why.c_str(), elapsed, phrase_.state().origin,
             int(std::lround(phrase_.state().bars * phrase_.state().quantum)), before,
             sync::beatSourceName(s.source));
    }
}

int Visualizer::songDeck() const {
    if (!deckFeed_ || !deckFeed_->rkbxActive()) return -1;
    const sync::PhraseState& ps = phrase_.state();
    const int d = ps.on && ps.how == "deck" && ps.deck >= 0 ? ps.deck : deckFeed_->masterDeck();
    if (d < 0 || d >= sync::DeckStarts::kDecks || !deckClocks_[std::size_t(d)].playing()) return -1;
    return d;
}

double Visualizer::songGridOrigin(const sync::BeatClockState& s, bool* startsOnly, bool* chorus) const {
    // The playing song's own 4-bar lines, as a beat-clock beat: the deck whose start set the phrase (else the master
    // deck), its grid beat now (rkbx_link; a multiple of 16 on every 4-bar line from hot cue 1, as djtools builds the
    // grid), shifted to the bar of the last marked phrase restart it has passed. NaN without a playing deck on a grid.
    // A song with rekordbox phrase starts (~/reforce/rekordbox-phrases.json): the bar of the last start or marked
    // restart it has passed (hot cue 1 before the first), and *startsOnly: drops land only there.
    if (startsOnly) *startsOnly = false;
    if (chorus) *chorus = false;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (!deckFeed_ || !deckFeed_->rkbxActive() || s.source == sync::BeatSource::None || !s.bars) return nan;
    const int d = songDeck();
    if (d < 0) return nan;
    const auto& [f, at] = deckFrames_[std::size_t(d)];
    const double now = sync::DeckFeed::now();
    if (!std::isfinite(f.gridBeat) || f.bpm <= 0 || now - at > 0.5) return nan;
    const double gridNow = f.gridBeat + (now - at) * f.bpm / 60.0;
    double anchor = 0;  // grid beat of the 4-bar line that counts: 0 (hot cue 1's lines), or the last restart's bar
    if (f.originalBpm > 0) {
        const sync::DeckTrack track = deckFeed_->track(d);
        const std::vector<double>* rs = phraseRestarts_ ? phraseRestarts_->find(track.artist, track.title) : nullptr;
        const std::vector<double>* ps =
            rekordboxPhrases_ ? rekordboxPhrases_->find(track.artist, track.title) : nullptr;
        const double pos = deckClocks_[std::size_t(d)].position(now);
        double last = -1e300;  // the latest restart or phrase start passed (s)
        for (const auto* list : {rs, ps})
            if (list)
                for (double r : *list)
                    if (r <= pos + 0.05) last = std::max(last, r);
        if (last > -1e300) anchor = 4.0 * std::round((gridNow - (pos - last) * f.originalBpm / 60.0) / 4.0);
        if (ps && startsOnly) *startsOnly = true;
        if (ps && chorus)
            if (const std::vector<double>* cs = rekordboxPhrases_->findChorus(track.artist, track.title))
                *chorus = std::any_of(cs->begin(), cs->end(), [&](double c) { return std::abs(c - last) < 1e-3; });
    }
    return std::round(s.beat - (gridNow - anchor));
}

void Visualizer::stepPhraseRestarts(const sync::BeatClockState& s, double now) {
    // Mid-song phrase restarts (tools/drop_review, Peter marks them): when the deck whose start set the phrase plays
    // through one of its song's restarts, a new phrase starts there, as at a deck start.
    if (!phraseRestarts_) {
        std::string path = opts_.prefs.phraseRestartsFile;
        const char* home = std::getenv("HOME");
        if (path.empty()) path = home && *home ? std::string(home) + "/reforce/phrases.json" : std::string();
        else if (path.rfind("~/", 0) == 0 && home && *home) path = std::string(home) + path.substr(1);
        phraseRestarts_ = std::make_unique<sync::PhraseRestarts>(path);
    }
    if (phraseRestarts_->poll(now)) {
        if (phraseRestarts_->error().empty())
            rlog("[reforce] phrase restarts: %zu songs in %s\n", phraseRestarts_->size(), phraseRestarts_->path().c_str());
        else
            rlog("[reforce] phrase restarts: %s: %s\n", phraseRestarts_->path().c_str(), phraseRestarts_->error().c_str());
    }
    if (!rekordboxPhrases_) {
        const char* home = std::getenv("HOME");
        rekordboxPhrases_ = std::make_unique<sync::PhraseRestarts>(
            home && *home ? std::string(home) + "/reforce/rekordbox-phrases.json" : std::string());
    }
    if (rekordboxPhrases_->poll(now)) {
        if (rekordboxPhrases_->error().empty())
            rlog("[reforce] rekordbox phrases: %zu songs in %s (drops on their phrase starts)\n",
                 rekordboxPhrases_->size(), rekordboxPhrases_->path().c_str());
        else
            rlog("[reforce] rekordbox phrases: %s: %s\n", rekordboxPhrases_->path().c_str(),
                 rekordboxPhrases_->error().c_str());
    }
    for (int d = 0; d < sync::DeckStarts::kDecks; ++d) {
        const double pos = deckClocks_[std::size_t(d)].position(now);
        const double prev = restartPos_[std::size_t(d)];
        restartPos_[std::size_t(d)] = pos;
        const sync::PhraseState& ps = phrase_.state();
        if (!deckStartsOn_ || !ps.on || ps.how != "deck" || ps.deck != d || !deckClocks_[std::size_t(d)].playing()) continue;
        const sync::DeckTrack track = deckFeed_->track(d);
        const std::vector<double>* rs = phraseRestarts_->find(track.artist, track.title);
        if (!rs) continue;
        const double r = sync::phraseRestartCrossed(*rs, prev, pos);
        if (!std::isfinite(r)) continue;
        const double elapsed = (pos - r) * s.bpm / 60.0;  // beats since the restart (a frame or so)
        const double before = ps.origin;
        phrase_.startAt(s.beat - elapsed, d);
        rlog("[reforce] phrase: deck %d restarts its phrase at %.1f s of %s - %s -> phrase line at beat %.0f (was %.0f)\n",
             d + 1, r, track.artist.c_str(), track.title.c_str(), phrase_.state().origin, before);
    }
}

void Visualizer::stepKick(const audio::AudioFrame* audio) {
    // Kick zoom (PLAN 5O.3): a pulse exp(-age / decay) after every beat of the beat clock when it is confident
    // (exactly on the grid, with the beat offset), else after every detected onset (BEAT).
    const sync::BeatClockState& s = beatClock_.state();
    const double decay = std::max(0.02, kickDecayMs_ / 1000.0);
    double pulse = 0;
    if (s.confident && s.bpm > 0) {
        const double age = (s.beat - std::floor(s.beat)) * 60.0 / s.bpm;
        pulse = std::exp(-age / decay);
    } else if (audio && audio->beat > 0) {
        pulse = std::pow(std::clamp(double(audio->beat), 0.0, 1.0), 0.12 / decay);  // BEAT decays over 0.12 s
    }
    kick_ = pulse;
    const double zoom = kickZoom_ * pulse;
    const double rot = kickRotateDeg_ * pulse * 3.141592653589793 / 180.0;
    pipeline_->setKick(float(zoom), float(rot));
}

std::string Visualizer::setBeatParam(const std::string& key, const std::string& value) {
    if (auto e = engine::validateBeatSetting(key, value); !e.empty()) return e;
    const double num = std::strtod(value.c_str(), nullptr);
    sync::PhraseConfig pc = phrase_.config();
    if (key == "drop") {  // a drop by hand (the panel's Drop!): on the next beat, as if heard
        drop_.trigger();
        rlog("[reforce] drop by hand: on the next beat\n");
    } else if (key == "phrasenow") {
        if (!phrase_.state().on) return "phrasenow: no beat clock";
        phrase_.startNow();
        rlog("[reforce] phrase: starts now (beat %.0f of the phrase)\n", phrase_.state().origin);
    } else if (key == "phrasenudge") {
        phrase_.nudge(int(std::lround(num)));
        rlog("[reforce] phrase: moved %+d bar(s)\n", int(std::lround(num)));
    } else if (key == "phrasebars") {
        pc.bars = int(std::lround(num));
        phrase_.setConfig(pc);
    } else if (key == "phrasedecks") {
        deckStartsOn_ = value == "on" || value == "1";
    } else if (key == "phraseauto") {
        pc.autoAlign = value == "on" || value == "1";
        phrase_.setConfig(pc);
    } else if (key == "kickzoom") {
        kickZoom_ = num;
    } else if (key == "kickrotate") {
        kickRotateDeg_ = num;
    } else if (key == "kickdecay") {
        kickDecayMs_ = num;
    } else if (key == "nowplaying") {
        nowPlayingOn_ = value == "on" || value == "1";
    } else if (key == "nowplayingsize") {
        nowPlayingSize_ = num;
    } else if (key == "nowplayingcorner") {
        nowPlayingCorner_ = value;
    } else if (key == "nowplayingshadow") {
        npShadow_.strength = num;
    } else if (key == "nowplayingshadowfrom") {
        npShadow_.from = num;
    } else if (key == "say") {
        say_ = value;
        sayStart_ = -1;
        if (!value.empty()) {
            sayShown_ = value;  // a new message replaces the one showing at once
            sayAlpha_ = 0;
        }
        rlog("[reforce] message to guests: %s\n", value.empty() ? "(cleared)" : value.c_str());
    } else if (key == "saystyle") {
        sayStyle_ = engine::say::parseStyle(value).value_or(engine::say::Style::Big);
    } else if (key == "saytime") {
        sayTime_ = value;
    } else if (key == "saysize") {
        saySize_ = num;
    } else if (key == "lyrics") {
        lyricsOn_ = value == "on" || value == "1";
    } else if (key == "lyricssize") {
        lyricsSize_ = num;
    } else if (key == "lyricsposition") {
        lyricsPosition_ = value;
    } else if (key == "lyricsoffset") {
        lyricsOffsetMs_ = num;
    } else if (key == "lyricsreviewed") {
        lyricsReviewedOnly_ = value == "on" || value == "1";
        for (DeckLyrics& d : deckLyrics_) d.version = ~std::uint64_t(0);  // look them up again
    } else if (key == "nowplayingswitch") {
        sync::NowPlayingConfig nc = nowPlaying_.config();
        nc.switchSeconds = num;
        nowPlaying_.setConfig(nc);
    } else if (key == "dancefloor") {
        danceFloor_ = value == "on" || value == "1";
    } else if (key == "guests") {
        guestsOn_ = value == "on" || value == "1";
        if (guestFeed_) guestFeed_->configure(guestsOn_, guestsUrl_, 1.0, guestsKey_);
        rlog("[reforce] stream guests %s\n", guestsOn_ ? (guestFeed_ ? "on" : "on (but not polling: offline / test instance)") : "off");
    } else if (key == "dancerleave") {
        for (auto& d : liveDancers_)
            if (d->seed() == std::uint32_t(num) && !d->leaving()) {
                rlog("[reforce] Dancer \"%s\" sent off\n", d->name().c_str());
                d->leave(std::max(0.0, lastDanceT_), stage_.beat, 2.0);
            }
    } else if (key == "dancevip") {  // ID (the panel), NAME or #N, then =on|off|auto: into the VIP or out (Vip.hpp)
        if (std::string err = setDancerVip(value); !err.empty()) return err;
    } else if (key == "dancebottle") {  // ID (the panel), NAME or #N, then =vodka|tequila|scotch: bottle service
        if (std::string err = orderBottle(value); !err.empty()) return err;
    } else if (key == "dancebust") {  // ID (the panel), NAME or #N: that dancer busts a move
        engine::DancerRun* who = nullptr;
        int n = 0;
        for (auto& d : liveDancers_) {
            if (d->leaving()) continue;
            ++n;
            if (std::to_string(d->seed()) == value || d->name() == value || "#" + std::to_string(n) == value) {
                who = d.get();
                break;
            }
        }
        if (!who) return "dancebust: no dancer \"" + value + "\" on stage";
        rlog("[reforce] Dancer \"%s\": bust a move\n", who->name().c_str());
        who->bustMove();
    } else if (key == "dancefamily") {
        bringTestFamily(lastDanceT_);
    } else if (key == "circus") {  // TRICK[=WHO,WHO...] | off | clear: circus tricks (VisualizerCircus.cpp)
        circusError_ = startCircus(value, lastDanceT_);
        if (!circusError_.empty()) return circusError_;
    } else if (key == "danceride") {  // ID, NAME, #N or "any": a child up on a grown-up's head (stepRides)
        if (const std::string err = startRide(value, stage_.beat, lastDanceT_); !err.empty()) return err;
    } else if (key == "danceheart") {  // ID (the panel), NAME, #N or "any": a guest's heart floats up (stepGuestHearts;
                                       // a VIP's a diamond when the hearts are gems)
        const engine::DancerRun* who = nullptr;
        if (value != "any") {
            int n = 0;
            for (auto& d : liveDancers_) {
                if (d->leaving()) continue;
                ++n;
                if (std::to_string(d->seed()) == value || d->name() == value || "#" + std::to_string(n) == value) {
                    who = d.get();
                    break;
                }
            }
            if (!who) return "danceheart: no dancer \"" + value + "\" on stage";
        }
        queueHearts(who, who && heartFromVip(who->spec().guestId, who));
        rigHeart(who);
        // The meter: the panel's ♥ by a dancer counts as that dancer's guest (or the dancer); "any" as the panel's.
        heartMeterAdd(!who ? std::string("panel") : !who->spec().guestId.empty() ? who->spec().guestId
                                                                                 : "dancer:" + std::to_string(who->seed()),
                      std::max(0.0, heartMeterT_));
    } else if (key == "guestqr") {
        guestQr_ = value == "on" || value == "1";
        rlog("[reforce] guest page QR code %s\n", guestQr_ ? "on" : "off");
    } else if (key == "heartmeter") {
        heartMeterOn_ = value == "on" || value == "1";
        if (!heartMeterOn_) heartMeter_.reset();
        rlog("[reforce] heart meter %s\n", heartMeterOn_ ? "on" : "off");
    } else if (key == "heartmetershow") {
        heartMeterShow_ = engine::heartmeter::parseDisplay(value).value_or(engine::heartmeter::Display::Fade);
        rlog("[reforce] heart meter shows %s\n",
             heartMeterShow_ == engine::heartmeter::Display::Always ? "always" : "from the first heart until empty");
    } else if (key == "heartmeterneed") {
        heartMeter_.setNeed(int(std::lround(num)));
        rlog("[reforce] heart meter: %d hearts fill it\n", heartMeter_.need());
    } else if (key == "heartmeterreward") {
        heartMeterBrings_ = engine::heartmeter::parseBrings(value).value_or(engine::heartmeter::Brings{});
        rlog("[reforce] heart meter brings: %s\n", engine::heartmeter::bringsName(heartMeterBrings_).c_str());
    } else if (key == "heartstyle") {  // gem | soap | random: what a guest's heart sends (saved; those in flight finish)
        heartStyle_ = value;
    } else if (key == "guestsblocked") {
        setGuestsBlocked(value == "none" ? std::string() : value);
    } else if (key == "dancesay") {  // NAME=TEXT: a speech bubble over that dancer, like a guest's message
        const auto eq = value.find('=');
        const std::string who = value.substr(0, eq), text = value.substr(eq + 1);
        for (auto& d : liveDancers_)
            if (!d->leaving() && d->name() == who) {
                const engine::DancerRun* r = d.get();
                guestBubbles_.erase(std::remove_if(guestBubbles_.begin(), guestBubbles_.end(),
                                                   [&](const GuestBubble& b) { return b.run == r; }),
                                    guestBubbles_.end());
                guestBubbles_.push_back({r, text, std::max(0.0, lastDanceT_)});
                break;
            }
    } else if (key == "guestcall") {  // ID or the saved name: a past guest on stage until cleared
        if (!callGuest(value, std::max(0.0, lastDanceT_))) return "guestcall: no past guest \"" + value + "\" here";
    } else if (key == "toonflats" || key == "toonflat" || key == "toonflatsize" || key == "toonflatlight") {
        return toonFlatsCommand(key, value);  // flat toon dancers (no dancers needed: they bring the floor)
    } else if (key == "christmas") {
        // Everything Christmas at once (Peter 2026-12-19: one switch): the tree, the string lights, the presents, the
        // snowman, Santa hats and snow; each keeps its own command. The snow is turned on for the session, not saved (reforce.Dancer.Snow is the Snow button's).
        const bool on = value == "on" || value == "1";
        if (on && !stageUp()) return "christmas: nobody on the floor (bring on a dancer or the toons first)";
        const std::string v = on ? "on" : "off";
        for (const char* k : {"xmastree", "stringlights", "gifts", "snowman", "dancewinter"}) winterCommand(k, v);
        setBeatParam("snow", v);
        rlog("[reforce] Christmas %s\n", on ? "on" : "off");
    } else if (key == "dancewinter") {
        return winterCommand(key, value);  // (no dancers needed: the next ones come dressed)
    } else if (!stageUp() && (key == "xmastree" || key == "stringlights" || key == "gifts" || key == "snowman") &&
               value != "off" && value != "0") {
        return key + ": nobody on the floor (bring on a dancer or the toons first)";
    } else if (key == "xmastree" || key == "stringlights" || key == "gifts" || key == "snowman") {
        return winterCommand(key, value);
    } else if (!stageUp() && (key == "confetti" || key == "balloons" || key == "co2" || key == "sparks" || key == "pyro" ||
                              ((key == "mirrorball" || key == "lasers" || key == "sheets" || key == "bubbles" ||
                                key == "drone" || key == "rig") &&
                               (value == "on" || value == "1")))) {
        // The floor's things need the dance floor: someone dancing.
        return key + ": nobody on the floor (bring on a dancer or the toons first)";
    } else if (key == "confetti" || key == "balloons" || key == "partyclear") {
        // Party props on the stage (engine/Party): dropped now, cleared now.
        if (!party_) party_ = std::make_unique<engine::party::Party>(0x70617274ull);
        const int n = value == "drop" ? 0 : int(num);
        if (key == "confetti") party_->dropConfetti(n);
        else if (key == "balloons") party_->dropBalloons(n);
        else {
            party_->clear();
            popMachineBubbles();
        }
        rlog("[reforce] %s\n", key == "partyclear" ? "party cleared" : key == "confetti" ? "confetti drop" : "balloon drop");
    } else if (key == "mirrorball") {
        // The floor's special moments (engine/StageFx): the mirror ball comes down / goes back up.
        ball_.set(value == "on" || value == "1");
        heartBallUntil_ = -1;  // (by hand: the DJ's, not the heart meter's)
        rlog("[reforce] mirror ball %s\n", ball_.wanted() ? "coming down" : "going up");
    } else if (key == "drone") {
        // The camera drone (engine/Drone): flies in / flies off.
        drone_.set(value == "on" || value == "1");
        heartDroneUntil_ = -1;  // (by hand: the DJ's, not the heart meter's)
        rlog("[reforce] drone %s\n", drone_.wanted() ? "taking off" : "flying off");
    } else if (key == "droneswap") {
        // Swap the views: the drone's view is the frame, the stage camera's in the picture (session only).
        droneSwap_ = value == "on" || value == "1";
        rlog("[reforce] drone views %s\n", droneSwap_ ? "swapped (its view is the frame)" : "as usual");
    } else if (key == "dronebust" || key == "droneheart") {
        // The drone's options (session only): follow a dancer busting a move; glance at whoever sends a heart.
        const bool on = value == "on" || value == "1";
        (key == "dronebust" ? droneBust_ : droneHearts_) = on;
        rlog("[reforce] drone %s %s\n", key == "dronebust" ? "follows busts:" : "looks at hearts:", on ? "on" : "off");
    } else if (key == "droneshot") {
        for (int k = 0; k < engine::drone::kShots; ++k)
            if (value == engine::drone::shotName(engine::drone::Shot(k))) drone_.setShot(engine::drone::Shot(k));
        rlog("[reforce] drone shot: %s\n", value.c_str());
    } else if (key == "fog") {
        // Saved (Peter 2026-12-07: "remember the Fog setting ... start on by default"): on, it rolls in whenever someone
        // is dancing (now, or with the next dancer); off, it thins away.
        fogPref_ = value == "on" || value == "1";
        if (stageUp() || !fogPref_) fog_.set(fogPref_);
        rlog("[reforce] low fog %s\n", !fogPref_ ? "off (thinning away)" : stageUp() ? "rolling in" : "on (with the next dancer)");
    } else if (key == "snowdepth") {
        // How deep the snow lies (saved, reforce.Dancer.SnowDepth): dusting (a few cm, the first look) or deep (piled
        // up to a dancer's shins, drifts against the wall and in the corners, trenches; Peter 2026-12-19).
        if (value != "dusting" && value != "deep") return "snowdepth: dusting | deep";
        snowDepth_ = value;
        rlog("[reforce] snow depth: %s\n", value.c_str());
    } else if (key == "snow") {
        // Snow on the dance floor (engine/Snow; a prototype). on / off saved (reforce.Dancer.Snow): on, it snows
        // whenever someone is dancing; off, the snow stops and what lies melts away. clear: the floor swept now;
        // gust: a gust now (as on a drop); fill: the floor snowed in at once (a look at it); light | normal | heavy:
        // how hard it snows (saved, reforce.Dancer.SnowRate).
        if (value == "on" || value == "1" || value == "off" || value == "0") {
            snowPref_ = value == "on" || value == "1";
            if (snowPref_ && stageUp() && !snow_) snow_ = std::make_unique<engine::snow::Snow>(0x736e6f77ull);
            rlog("[reforce] snow %s\n", !snowPref_ ? "off (melting away)" : stageUp() ? "falling" : "on (with the next dancer)");
        } else if (value == "light" || value == "normal" || value == "heavy") {
            snowRate_ = value;
            rlog("[reforce] snow: %s\n", value.c_str());
        } else if (!snow_) {
            return "snow: it isn't snowing";
        } else if (value == "clear") {
            snow_->clear();
            rlog("[reforce] snow swept away\n");
        } else if (value == "gust") {
            snow_->gust(1.0f);
            rlog("[reforce] a gust through the snow\n");
        } else if (value == "fill") {
            snow_->fill();
            rlog("[reforce] the floor snowed in\n");
        }
    } else if (key == "co2") {
        fog_.fireCo2(value == "chase", value == "fire" || value == "chase" ? engine::stagefx::kJetSeconds : num);
        rlog("[reforce] CO2 %s on the next beat\n", value == "chase" ? "chase" : "blast");
    } else if (key == "lasers") {
        lasers_.set(value == "on" || value == "1");
        laserByDrop_ = laserDropFade_ = false;  // by hand now: on stays on, off stays off (until the next drop)
        rlog("[reforce] lasers %s\n", lasers_.wanted() ? "on from the next beat" : "off");
    } else if (key == "sheets") {
        sheets_.set(value == "on" || value == "1");
        sheetByDrop_ = sheetDropFade_ = false;  // by hand now: on stays on, off stays off (until the next drop)
        rlog("[reforce] laser sheets %s\n", sheets_.wanted() ? "on from the next beat" : "off");
    } else if (key == "prism") {
        // Lasers through a prism (engine/StageFx Prism; Peter 2026-12-05), saved (2026-12-06): every drop the diamond
        // drops in, the lasers fan out through it and it goes back up; never waiting on stage between drops (Peter
        // 2026-12-06). Off: a moment running finishes.
        prismPref_ = value == "on" || value == "1";
        prism_.set(false);
        rlog("[reforce] prism %s\n", prismPref_ ? "on (every drop fires it)" : "off");
    } else if (key == "rig") {
        // The lighting rig (engine/StageRig; Peter 2026-12-11, a prototype): it comes down on its chains, a show of
        // moving heads, back up. Started just after a drop (the first beat or so of it), it comes down fast and the
        // hit is that drop; started before one, a drop while it is coming down is the hit (it lands within a bar).
        // Off: the beams close on the next bar line and it goes up.
        // Pressed while the heart meter's rig is out: it is the DJ's now (as the hold setting says), on or off.
        if (heartRig_ && rig_.active()) {
            heartRig_ = false;
            rig_.setTimed(false);
            if (value == "on" || value == "1") {
                rlog("[reforce] lighting rig: yours now (the heart meter's show, %s)\n",
                     rig_.hold() ? "until you turn it off" : "16 bars");
                return std::string();
            }
        }
        heartRig_ = false;
        if (value == "on" || value == "1") {
            const bool onDrop = fxDrop_ > 0.6;
            rig_.start(onDrop);
            rlog("[reforce] lighting rig coming down%s\n", onDrop ? " (on the drop)" : "");
        } else {
            rig_.stop();
            rlog("[reforce] lighting rig going up\n");
        }
    } else if (key == "righold") {
        // Until off (Peter 2026-12-11: "stay down until I ask them to go back up"), or 16 bars.
        rig_.setHold(value == "on" || value == "1");
        rlog("[reforce] lighting rig show: %s\n", rig_.hold() ? "until turned off" : "16 bars");
    } else if (key == "rigshape") {
        if (const auto sh = engine::stagefx::parseRigShape(value)) rig_.setShape(*sh);
        rlog("[reforce] lighting rig: %s truss\n", engine::stagefx::rigShapeName(rig_.shape()));
    } else if (key == "rigcolor") {
        if (engine::stagefx::rigColorKnown(value)) rigColor_ = engine::stagefx::canonicalRigColor(value);
        rlog("[reforce] lighting rig colors: %s\n", rigColor_.c_str());
    } else if (key == "lasercolor") {
        if (engine::stagefx::laserColorKnown(value)) laserColor_ = value;
        rlog("[reforce] lasers: %s\n", laserColor_.c_str());
    } else if (key == "sparks") {
        sparks_.fire(value == "fire" ? 8.0 : num);
        rlog("[reforce] cold sparks on the next beat\n");
    } else if (key == "pyro") {
        // Flame pyro (engine/StageFx Pyro; Peter 2026-12-05): every jet on the next beat, a chase or a wave.
        using engine::stagefx::PyroPattern;
        const PyroPattern pat = value == "chase" ? PyroPattern::Chase : value == "wave" ? PyroPattern::Wave : PyroPattern::Shot;
        pyro_.fire(pat, pat != PyroPattern::Shot || value == "fire" ? engine::stagefx::kPyroShot : num);
        rlog("[reforce] flames: %s on the next beat\n", value == "chase" ? "chase" : value == "wave" ? "wave" : "shot");
    } else if (key == "droplooks") {
        if (const auto m = engine::stagefx::parseDropLooks(value)) dropLooks_ = *m;
        rlog("[reforce] on drops: %s\n", engine::stagefx::dropLooksText(dropLooks_).c_str());
    } else if (key == "dropflames") {
        if (const auto f = engine::stagefx::parseDropFlames(value)) dropFlames_ = *f;
        rlog("[reforce] flames on drops: %s\n", engine::stagefx::dropFlamesName(dropFlames_));
    } else if (key == "bubbles") {
        bubbleMachine_ = value == "on" || value == "1";
        rlog("[reforce] bubble machine %s\n", bubbleMachine_ ? "on" : "off");
    } else if (key == "ballcolor") {
        if (engine::stagefx::spotColors(value)) ballColor_ = value;
        rlog("[reforce] mirror ball spots: %s\n", ballColor_.c_str());
    } else if (key == "goodmix") {  // the favorites bar's ♥ Good mix
        // (Commands are queued: a press that saves nothing says why beside the button, goodMixNote_.)
        const double epoch =
            std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        const auto refuse = [&](const std::string& why) {
            goodMixNote_ = {why, epoch};
            return "Good mix: " + why;
        };
        if (!deckFeed_) return refuse("no deck feed (needs rkbx_link)");
        sync::GoodMix m;
        m.songs = goodMixPick_.pick(sync::DeckFeed::now());
        if (m.songs.empty()) return refuse("not saved: no song playing that rkbx_link knows");
        if (m.songs.size() < 2)
            return refuse("not saved: only " + sync::mixText(m) + " in the mix, nothing faded out in the last " +
                          std::to_string(int(sync::GoodMixes::kRecentSeconds)) + " s");
        goodMixNote_ = {};
        m.epoch = epoch;
        m.id = "gm-" + std::to_string((long long)std::llround(m.epoch * 1000));
        const std::string path = goodMixesPath();
        if (path.empty()) return "Good mix: no home folder";
        fileJobs_->post([path, line = sync::goodMixLine(m)] {
            std::string err;
            if (!sync::appendLine(path, line, &err)) rlog("[reforce] good mix not saved: %s\n", err.c_str());
        });
        rlog("[reforce] good mix: %s\n", sync::mixText(m).c_str());
        goodMixes_.push_back(std::move(m));
    } else if (key == "goodmixundo") {
        auto it = std::find_if(goodMixes_.begin(), goodMixes_.end(), [&](const sync::GoodMix& m) { return m.id == value; });
        if (it == goodMixes_.end()) return "goodmixundo: no good mix " + value + " this session";
        if (!it->undone) {
            it->undone = true;
            const std::string path = goodMixesPath();
            const double epoch =
                std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
            fileJobs_->post([path, line = sync::goodMixUndoLine(value, epoch)] {
                std::string err;
                if (!sync::appendLine(path, line, &err)) rlog("[reforce] good mix undo not saved: %s\n", err.c_str());
            });
            rlog("[reforce] good mix taken back: %s\n", sync::mixText(*it).c_str());
        }
    } else if (key == "dropverdict") {  // ID=false|right|maybe|clear: a live drop called from the Rhythm card
        const auto eq = value.find('=');
        const int id = std::atoi(value.substr(0, eq).c_str());
        const std::string v = value.substr(eq + 1) == "clear" ? std::string() : value.substr(eq + 1);
        // Checked before the verdict is set: one that cannot be saved is not shown in the panel either.
        const auto& drops = liveDrops_.list();
        const auto found = std::find_if(drops.begin(), drops.end(), [&](const sync::LiveDrop& x) { return x.id == id; });
        if (found == drops.end()) return "dropverdict: that drop is no longer in the list";
        if (found->title.empty() || found->position < 0)
            return "dropverdict: no song known for that drop (needs rkbx_link)";
        const char* home = std::getenv("HOME");
        const std::string path = home && *home ? std::string(home) + "/reforce/drops/live.jsonl" : std::string();
        if (path.empty()) return "dropverdict: no home folder";
        const sync::LiveDrop* d = liveDrops_.setVerdict(id, v);
        if (!d) return "dropverdict: unknown verdict \"" + v + "\"";
        // Appended off the render thread, in order (a quick ✓ then ? lands as two lines, the last one counting).
        fileJobs_->post([path, line = sync::liveVerdictLine(*d)] {
            std::string err;
            if (!sync::appendLine(path, line, &err)) rlog("[reforce] dropverdict: %s\n", err.c_str());
        });
        rlog("[reforce] drop at %.1f s in %s - %s: %s\n", d->position, d->artist.c_str(), d->title.c_str(),
             v.empty() ? "verdict cleared" : v.c_str());
    } else if (key == "laserdrops") {
        laserDrops_ = value == "on" || value == "1";
        if (!laserDrops_ && laserByDrop_) {
            lasers_.set(false);
            laserByDrop_ = false;
            laserDropFade_ = true;  // fading out in the drop's color
        }
        if (!laserDrops_ && sheetByDrop_) {
            sheets_.set(false);
            sheetByDrop_ = false;
            sheetDropFade_ = true;
        }
        rlog("[reforce] lasers on drops %s\n", laserDrops_ ? "on" : "off");
    } else if (key == "dancehide") {
        danceHidden_ = value == "on" || value == "1";
        rlog("[reforce] dancers %s\n", danceHidden_ ? "hidden (still dancing behind the scenes)" : "shown");
    } else if (key == "guestminutes") {
        guestsMinutes_ = num;
    } else if (key == "dancerandom") {
        danceRandom_ = engine::normalizeRandomStyles(value).value_or("all");
    } else if (key == "dancelight") {
        danceLighting_ = num;
    } else if (key == "dancereflect") {
        danceReflection_ = num;
    } else if (key == "dancefloorlights") {
        danceFloorLights_ = num;
    } else if (key == "dancefloorhold") {
        floorVibes_.setHoldBars(int(std::lround(num)));
    } else if (key == "dancefloorvibes") {
        floorVibes_.setAllowed(engine::parseFloorVibeList(value).value_or(engine::kAllFloorVibes));
    } else if (key == "dancefloormusic") {
        floorVibes_.setMusicEvents(value == "on" || value == "1");
    } else if (key == "dancevibe") {  // NAME: show that vibe until auto (not saved)
        floorVibes_.force(value == "auto" ? std::nullopt : engine::parseFloorVibe(value));
        rlog("[reforce] disco floor: %s\n", value == "auto" ? "vibes change by themselves again" : ("held on " + value).c_str());
    } else if (key == "danceoutline") {
        danceOutline_ = num;
    } else if (key == "danceheight") {
        danceHeight_ = num;
    } else if (key == "dancehuman") {
        danceHuman_ = num;
    } else if (key == "dancemocap") {
        danceMocap_ = num;
    } else if (key == "dancehair") {
        danceHair_ = num;
    } else if (key == "dancelonghair") {
        danceLongHair_ = value == "on" || value == "1";
    } else if (key == "dancetry") {
        const int clip = value == "off" ? -1 : engine::dance::findClip(value);
        if (value != "off" && clip < 0) return "dancetry: no mocap move \"" + value + "\"";
        danceTry_ = clip < 0 ? -1 : engine::dance::clipInfo(clip).move;
        rlog("[reforce] dancers %s\n", clip < 0 ? "back to their own moves" : ("trying " + engine::dance::clipInfo(clip).label).c_str());
    } else if (key == "dancemax") {
        danceMaxLive_ = std::clamp(int(std::lround(num)), 0, 32);
    }
    return {};
}

void Visualizer::rhythmState(engine::RhythmState& r) const {
    const sync::PhraseState& p = phrase_.state();
    r.phraseOn = p.on;
    r.bars = p.bars;
    r.quantum = p.quantum;
    r.phrase = p.phrase;
    r.barInPhrase = p.barInPhrase;
    r.bpm = beatClock_.state().bpm;
    r.how = p.how;
    r.deck = p.deck;
    r.deckStarts = deckStartsOn_;
    if (deckFeed_) {
        const bool rkbx = deckFeed_->rkbxActive();
        const std::string midi = deckFeed_->midiSources();
        r.decks = rkbx ? deckStarts_.summary() : std::string();
        r.deckInputs = std::string(rkbx ? "rkbx_link ✓" : "no rkbx_link") + " · " +
                       (midi.empty() ? std::string("no controller MIDI") : "MIDI " + midi);
    }
    r.confidence = p.confidence;
    r.autoAlign = phrase_.config().autoAlign;
    r.kickZoom = kickZoom_;
    r.danceFloor = danceFloor_;
    r.danceRandom = danceRandom_;
    r.danceHidden = danceHidden_;
    r.danceBall = ball_.wanted();
    r.danceFog = fogPref_;
    r.danceSnow = snowPref_;
    r.danceSnowRate = snowRate_;
    r.danceSnowDepth = snowDepth_;
    r.danceDrone = drone_.wanted();
    r.danceDroneShot = drone_.active() ? engine::drone::shotName(drone_.shot()) : "";
    r.danceDroneBust = droneBust_;
    r.danceDroneHearts = droneHearts_;
    r.danceDroneSwap = droneSwap_;
    r.danceDropLooks = engine::stagefx::dropLooksText(dropLooks_);
    r.danceDropLook = dropLookNow_;
    r.danceDropFlames = engine::stagefx::dropFlamesName(dropFlames_);
    r.danceStage = stageUp();
    r.danceBallColor = ballColor_;
    // Lit whenever on, a drop's run too (Peter 2026-12-02: unlit during a run, pressing Sheets to turn them off turned
    // them on by hand, and they stayed on for 15 minutes); ...ByDrop marks a drop's run.
    r.danceLasers = lasers_.wanted();
    r.danceLasersByDrop = laserByDrop_;
    r.danceLaserColor = laserColor_;
    r.danceSheets = sheets_.wanted();
    r.danceSheetsByDrop = sheetByDrop_;
    r.danceLaserDrops = laserDrops_;
    r.dancePrism = prismPref_;
    r.dancePrismFiring = prism_.firing();
    r.danceRig = rig_.running();
    r.danceRigPhase = engine::stagefx::Rig::phaseName(rig_.phase());
    r.danceRigShape = engine::stagefx::rigShapeName(rig_.shape());
    r.danceRigColor = rigColor_;
    r.danceRigHold = rig_.hold();
    r.danceRigHeart = heartRig_ && rig_.active();
    r.danceLaserDropBars = laserByDrop_ || sheetByDrop_ ? std::max(1, int(std::ceil((laserDropUntil_ - laserDropBeat_) / 4.0 - 1e-6))) : 0;
    r.recentDrops.clear();
    for (const sync::LiveDrop& d : liveDrops_.list())
        r.recentDrops.push_back({d.id, d.artist, d.title, d.position, d.epoch, d.verdict});
    r.goodMixes.clear();
    for (auto it = goodMixes_.rbegin(); it != goodMixes_.rend(); ++it)
        r.goodMixes.push_back({it->id, it->epoch, sync::mixText(*it), it->undone});
    r.goodMixNote = goodMixNote_.first;
    r.goodMixNoteEpoch = goodMixNote_.second;
    r.hearts.clear();
    for (const sync::HeartGroup& g : sync::groupHearts(heartLog_, 120, 150))
        r.hearts.push_back({g.first, g.last, g.name, g.count, g.gems, g.vip, g.artist, g.title});
    r.danceBubbles = bubbleMachine_;
    r.danceTree = winterTree_.wanted();
    r.danceToonFlats = toonGang_.wanted() || toonFlatsAsked_;
    r.danceToonFlatNames = toonFlatNames();
    r.danceToonFlatPerformers = toonFlatPerformers();
    if (toonFlatsAsked_) r.danceToonFlatOn = toonFlatsWant_.empty() ? r.danceToonFlatNames : toonFlatsWant_;
    else r.danceToonFlatOn = toonGang_.wantedNames();
    r.danceStringLights = winterGarland_.wanted();
    r.danceGifts = winterGifts_.wanted();
    r.danceSnowman = winterSnowman_.wanted();
    r.danceWinterHats = winterWardrobe_;
    r.danceCircus = circus_.status();
    r.danceCircusError = circusError_;
    r.danceTreeBulbs = std::string(engine::winter::bulbsName(winterTree_.bulbs()));
    r.danceStringBulbs = std::string(engine::winter::bulbsName(winterGarland_.bulbs()));
    r.guests = guestsOn_;
    r.guestMinutes = guestsMinutes_;
    r.guestHeartStyle = heartStyle_;
    r.guestQr = guestQr_;
    r.heartMeter = heartMeterOn_;
    r.heartMeterShow = engine::heartmeter::displayName(heartMeterShow_);
    r.heartMeterNeed = heartMeter_.need();
    r.heartMeterReward = engine::heartmeter::bringsName(heartMeterBrings_);
    r.heartMeterHearts = heartMeter_.hearts();
    r.heartMeterCooldown = heartMeter_.cooldownLeft(std::max(0.0, heartMeterT_));
    r.guestStatus = !guestsOn_            ? std::string()
                    : guestsUrl_.empty()  ? "no guest service set (reforce.Guests.Url)"
                    : guestFeed_          ? guestFeed_->status()
                                          : "not here (offline / test copy)";
    r.guestArrivals = guestFeed_ ? guestFeed_->arrivals() : 0;
    r.danceLighting = danceLighting_;
    r.danceReflection = danceReflection_;
    r.danceFloorLights = danceFloorLights_;
    r.danceFloorHold = floorVibes_.holdBars();
    r.danceFloorVibes = engine::floorVibeListText(floorVibes_.allowed());
    r.danceFloorMusic = floorVibes_.musicEvents();
    r.danceVibe = engine::floorVibeName(floorVibes_.view().vibe);
    r.danceVibeForced = floorVibes_.forced().has_value();
    r.danceOutline = danceOutline_;
    r.danceHeight = danceHeight_;
    r.danceHuman = danceHuman_;
    r.danceMocap = danceMocap_;
    r.danceHair = danceHair_;
    r.danceLongHair = danceLongHair_;
    r.danceTry.clear();
    if (danceTry_ >= 0)
        for (int i = 0; i < engine::dance::clipCount(); ++i)
            if (engine::dance::clipInfo(i).move == danceTry_) r.danceTry = engine::dance::clipInfo(i).id;
    r.danceMax = danceMaxLive_;
    r.danceRuns.clear();
    for (const auto& d : liveDancers_) {
        const std::string& gid = d->spec().guestId;
        double tagged = 0;
        if (!gid.empty()) {
            if (auto it = guestTagged_.find(gid); it != guestTagged_.end()) tagged = double(it->second);
            else if (guestBook_)  // (back after a restart, or brought on by hand: their last check-in)
                for (const auto& g : guestBook_->guests())
                    if (g.id == gid) tagged = double(g.seen);
        }
        r.danceRuns.push_back({d->seed(), d->name(), gid, d->leaving(), d->inBustMove(stage_.beat), tagged,
                               dancerVipState(*d), d->spec().look.age > 0});
    }
    r.guestBook.clear();
    if (guestBook_)
        for (const auto& g : guestBook_->guests())
            if (std::find(guestsBlocked_.begin(), guestsBlocked_.end(), g.id) == guestsBlocked_.end())
                r.guestBook.push_back({g.id, g.label, g.style, double(g.seen), g.family});
    r.guestsBlocked.clear();
    for (const auto& id : guestsBlocked_) {
        auto it = guestNames_.find(id);
        r.guestsBlocked.emplace_back(id, it == guestNames_.end() ? std::string() : it->second);
    }
    r.dancing.clear();
    for (const auto& d : liveDancers_)
        r.dancing.push_back(d->name() + " (" + engine::dance::styleName(d->spec().style) + ")" +
                            (d->leaving() ? ": leaving" : ": " + d->describe(stage_.beat)));
    r.kickRotate = kickRotateDeg_;
    r.kickDecayMs = kickDecayMs_;
    r.nowPlaying = nowPlayingOn_;
    r.nowPlayingSize = nowPlayingSize_;
    r.nowPlayingCorner = nowPlayingCorner_;
    r.nowPlayingSwitch = nowPlaying_.config().switchSeconds;
    r.nowPlayingShadow = npShadow_.strength;
    r.nowPlayingShadowFrom = npShadow_.from;
    {
        const sync::NowPlayingText& t = nowPlaying_.text();
        std::string line;
        if (t.show) {
            line = "deck " + std::to_string(t.deck + 1) + " · " + t.artist + " – " + t.title;
            if (!t.year.empty()) line += " · " + t.year;
        }
        if (t.vocal)
            line += std::string(line.empty() ? "" : "  +  ") + "vocal: deck " + std::to_string(t.vocalDeck + 1) + " · " +
                    t.vocalArtist + " – " + t.vocalTitle;
        r.nowPlayingLine = line;
    }
    r.lyrics = lyricsOn_;
    r.lyricsSize = lyricsSize_;
    r.lyricsPosition = lyricsPosition_;
    r.lyricsOffsetMs = lyricsOffsetMs_;
    r.lyricsReviewedOnly = lyricsReviewedOnly_;
    r.lyricsLibrary = lyricsLib_ ? lyricsLib_->status() : std::string("needs rkbx_link (the deck feed)");
    {
        std::string line;
        if (lyricsDeck_ >= 0 && deckLyrics_[std::size_t(lyricsDeck_)].song) {
            const sync::LyricsSong& s = *deckLyrics_[std::size_t(lyricsDeck_)].song;
            line = "deck " + std::to_string(lyricsDeck_ + 1) + " · " + s.artist + " – " + s.title;
            if (lyricsLineNow_ >= 0)
                line += " · line " + std::to_string(lyricsLineNow_ + 1) + " of " + std::to_string(s.lines.size());
            if (!s.reviewed) line += " · not reviewed";
        } else {
            for (int i = 0; i < sync::DeckStarts::kDecks; ++i)
                if (deckLyrics_[std::size_t(i)].song)
                    line += std::string(line.empty() ? "" : ", ") + "deck " + std::to_string(i + 1);
            line = line.empty() ? std::string() : line + " has lyrics (not heard)";
        }
        r.lyricsLine = line;
    }
    r.say = say_;
    r.sayStyle = engine::say::styleName(sayStyle_);
    r.sayTime = sayTime_;
    r.saySize = saySize_;
    {
        std::string line;
        if (!say_.empty()) {
            const double left = engine::say::showSeconds(engine::say::parseTime(sayTime_).value_or(0), say_) -
                                (sayStart_ < 0 ? 0 : sync::DeckFeed::now() - sayStart_);
            const bool head = sayStyle_ == engine::say::Style::Head;
            if (head && sayHead_.found) line = "over your head";
            else if (head && !tracker_) line = "big: no head (turn on Body tracking)";
            else if (head) line = "big: no head in view";
            else line = "big";
            if (std::isfinite(left)) line += " · " + std::to_string(int(std::ceil(std::max(0.0, left)))) + " s left";
            else line += " · until cleared";
        }
        r.sayLine = line;
    }
    r.kick = kick_;
    r.breakdown = drop_.state().breakdown;
    r.build = drop_.state().build;
    r.drop = drop_.state().drop;
    r.drops = drop_.state().drops;
}

std::string Visualizer::beatSummary() const {
    const sync::BeatClockState& s = beatClock_.state();
    char b[160];
    std::snprintf(b, sizeof b, "%s %.1f BPM %s (lock %.2f), %s, TEMPO %.1f, offset %+.0f ms",
                  sync::beatSourceName(s.source), s.bpm, s.confident ? "locked" : "not locked", s.lock,
                  lastKick_ ? "kick" : "no kick", lastAudioTempo_, beatOffsetMs());
    return b;
}

void Visualizer::setObjectParam(double t, double value) {
    (void)t;
    objParam_ = objParamFrom_ = objParamTo_ = std::clamp(std::isfinite(value) ? value : 0.0, 0.0, 1.0);
    objParamT0_ = -1;
}

void Visualizer::sweepObjectParam(double t, double seconds) {
    // To the other end from where it is now (or where it is heading, mid-sweep: back the other way).
    objParamFrom_ = objParam_;
    objParamTo_ = objParamT0_ >= 0 ? (objParamTo_ < 0.5 ? 1.0 : 0.0) : (objParam_ < 0.5 ? 1.0 : 0.0);
    const double full = seconds >= 0 && std::isfinite(seconds) ? seconds : kObjectParamSweep;
    objParamDur_ = full * std::fabs(objParamTo_ - objParamFrom_);  // a part of the way takes a part of the time
    objParamT0_ = t;
    if (objParamDur_ <= 0) {
        objParam_ = objParamTo_;
        objParamT0_ = -1;
    }
}

void Visualizer::stepObjectParam(double t) {
    if (objParamT0_ < 0) return;
    const double p = std::clamp((t - objParamT0_) / objParamDur_, 0.0, 1.0);
    const double s = p * p * p * (p * (6 * p - 15) + 10);
    objParam_ = objParamFrom_ + (objParamTo_ - objParamFrom_) * s;
    if (p >= 1) objParamT0_ = -1;
}

scene::SyncInput Visualizer::syncInput() const {
    const sync::BeatClockState& s = beatClock_.state();
    scene::SyncInput in;
    // A drop without a beat clock too (Peter 2026-12-05: Drop! with rekordbox not playing yet set off nothing on the
    // stage): the drop detector keeps a clock of its own, and the Director's scene switch (takeDrop) already took
    // those drops; now the stage's drop looks, lasers on drops, the dancers and SYNC_DROP do as well.
    in.param = objParam_;
    if (s.source == sync::BeatSource::None) {
        in.drop = drop_.state().drop;
        return in;
    }
    in.on = s.confident ? 1.0 : 0.0;
    in.bpm = s.bpm;
    in.beat = s.beat;
    in.lock = s.lock;
    in.bar = phrase_.state().bar;
    in.phrase = phrase_.state().phrase;
    in.build = drop_.state().build;
    in.drop = drop_.state().drop;
    return in;
}

float Visualizer::beatFlashLevel() const {
    if (audioFlash_) return audioKicks_.level();
    const scene::SyncInput s = syncInput();
    if (!(s.on > 0) || !std::isfinite(s.beat)) return 0.15f;
    return s.beat - std::floor(s.beat) < 0.25 ? 1.0f : 0.0f;
}

void Visualizer::encodeNowPlaying(MTL::CommandBuffer* cmd, MTL::Texture* output) {
    // history_server's /now page, at 1920 x 1080: 48 px type, artist 1.2 em bold, title 1.1 em, year 0.9 em, all
    // uppercase, 20 px from the corner; a vocal above it, 40 px further in and 48 px up. Fades in over 0.5 s.
    // A soft dark shadow shows only where the picture behind the text is bright (TextOverlay::Shadow).
    if (!text_ || !output) return;
    const double now = sync::DeckFeed::now();
    const double dt = npLastT_ < 0 ? 0 : std::clamp(now - npLastT_, 0.0, 0.25);
    npLastT_ = now;
    const double H = double(output->height()), W = double(output->width());
    const double s = H / 1080.0 * nowPlayingSize_ / 100.0;
    const double em = 48 * s, pad = 20 * s;
    const sync::NowPlayingText& t = nowPlaying_.text();
    const bool live = nowPlayingOn_ && deckFeed_ != nullptr;
    auto spec = [&](std::vector<render::TextLine> lines) {
        render::TextBlockSpec b;
        b.lines = std::move(lines);
        b.maxWidth = std::max(100.0, W - 2 * pad - 40 * s);
        b.uppercase = true;
        return b;
    };
    auto step = [&](TextFade& f, int slot, bool on, const render::TextBlockSpec& want) {
        if (on && !(f.on && f.spec == want)) {
            f.alpha = 0;  // new text: in from nothing (history_server swaps, then fades in)
            f.spec = want;
            text_->set(slot, want);
        }
        f.on = on;
        const double rate = dt / 0.5;
        f.alpha = on ? std::min(1.0, f.alpha + rate) : std::max(0.0, f.alpha - rate);
    };
    step(npMain_, 0, live && t.show,
         spec({{t.artist, 1.2 * em, true, 0, 0}, {t.title, 1.1 * em, false, 4 * s, 4 * s},
               {t.year, 0.9 * em, false, 4 * s, 4 * s}}));
    step(npVocal_, 1, live && t.vocal,
         spec({{t.vocalArtist, 1.2 * em, true, 2 * s, 2 * s}, {t.vocalTitle, 1.1 * em, false, 2 * s, 2 * s}}));
    if (npMain_.alpha <= 0 && npVocal_.alpha <= 0) return;
    const bool right = nowPlayingCorner_ == "br" || nowPlayingCorner_ == "tr";
    const bool top = nowPlayingCorner_ == "tl" || nowPlayingCorner_ == "tr";
    const double mw = text_->width(0), mh = npMain_.alpha > 0 ? text_->height(0) : 0;
    const double vw = text_->width(1), vh = text_->height(1);
    render::TextOverlay::Draw d[2];
    d[0].slot = 0;
    d[0].opacity = npMain_.alpha;
    d[0].x = right ? W - pad - mw : pad;
    d[1].slot = 1;
    d[1].opacity = npVocal_.alpha;
    d[1].x = right ? W - pad - 40 * s - vw : pad + 40 * s;
    if (top) {  // vocal below the main block
        d[0].y = pad;
        d[1].y = pad + (mh > 0 ? mh + 48 * s : 0);
    } else {    // vocal above it
        d[0].y = H - pad - mh;
        d[1].y = H - pad - (mh > 0 ? mh + 48 * s : 0) - vh;
    }
    text_->encode(cmd, output, d, 2, npShadow_, dt);
}

void Visualizer::encodeGuestQr(MTL::CommandBuffer* cmd, MTL::Texture* output) {
    // Upper left, 20 px in at 1080p (below now playing when that is in the upper left too). The code about 17 % of the
    // frame's height (29 modules, 6 px each at 1080p: readable from a phone at a stream's size), whole px each so it
    // stays crisp; the address over it, bold.
    if (!qrText_ || !output || qrAlpha_ <= 0) return;  // (qrAlpha_: faded in and out by step)
    const double H = double(output->height());
    const int module = std::max(2, int(std::lround(H / 180.0)));
    render::TextBlockSpec spec;
    spec.qr = std::string("https://") + kGuestUrl;
    spec.qrModulePx = module;
    spec.lines = {{kGuestUrl, 3.4 * module, true, 0, 0}};
    qrText_->set(0, spec);
    qrText_->adoptReady();
    if (qrText_->width(0) <= 0) return;
    double y = std::round(20.0 * H / 1080.0);
    if (nowPlayingCorner_ == "tl" && npMain_.alpha > 0 && text_) y += text_->height(0) + std::round(24.0 * H / 1080.0);
    render::TextOverlay::Draw d;
    d.slot = 0;
    d.image = true;
    d.opacity = qrAlpha_;
    d.x = std::round(20.0 * H / 1080.0);
    d.y = y;
    qrText_->encode(cmd, output, &d, 1);
}

void Visualizer::setDeckFeed(sync::DeckFeed* feed) {
    deckFeed_ = feed;
    if (feed && !lyricsLib_) {
        std::string folder = opts_.prefs.lyricsFolder;
        if (folder.empty()) {
            const char* home = std::getenv("HOME");
            if (home && *home) folder = std::string(home) + "/Music/PioneerDJ/LocalSamples/Lyrics";
        } else if (folder.rfind("~/", 0) == 0) {
            const char* home = std::getenv("HOME");
            if (home && *home) folder = std::string(home) + folder.substr(1);
        }
        lyricsLib_ = std::make_unique<sync::LyricsLibrary>(folder);
        rlog("[reforce] lyrics: watching %s\n", folder.empty() ? "(no folder: HOME not set)" : folder.c_str());
    }
}

double Visualizer::lyricsSongTime(int deck, const sync::LyricsSong& song, double now) const {
    // The deck's position as heard now: ahead by the beat offset (display latency, as the beat clock), less the
    // lyrics' own nudge (+ = words later) and the song's offset (djtools' review page: + = words later).
    const double ahead = (beatOffsetMs() - lyricsOffsetMs_) / 1000.0;
    return deckClocks_[std::size_t(deck)].position(now + ahead) - song.offset;
}

void Visualizer::stepLyrics(double now) {
    if (!deckFeed_) return;
    const std::uint64_t version = lyricsLib_ ? lyricsLib_->version() : 0;
    bool has[sync::DeckStarts::kDecks] = {};
    double level[sync::DeckStarts::kDecks] = {};
    bool playing[sync::DeckStarts::kDecks] = {};
    for (int i = 0; i < sync::DeckStarts::kDecks; ++i) {
        DeckLyrics& d = deckLyrics_[std::size_t(i)];
        const sync::DeckTrack track = deckFeed_->track(i);
        if (track != d.track || version != d.version) {
            d.track = track;
            d.version = version;
            auto song = lyricsLib_ ? lyricsLib_->find(track.artist, track.title) : nullptr;
            if (song && lyricsReviewedOnly_ && !song->reviewed) song = nullptr;
            if (song != d.song && song && (!d.song || d.song->title != song->title))
                rlog("[reforce] lyrics: deck %d has lyrics for %s - %s (%zu lines%s)\n", i + 1, song->artist.c_str(),
                     song->title.c_str(), song->lines.size(), song->reviewed ? "" : ", not reviewed");
            d.song = std::move(song);
        }
        has[i] = d.song != nullptr;
        level[i] = deckStarts_.level(i);
        playing[i] = deckClocks_[std::size_t(i)].playing();
    }
    const int before = lyricsDeck_;
    lyricsDeck_ = karaokePick_.update(now, has, level, playing, deckFeed_->masterDeck(), deckStarts_.fadersSeen());
    if (lyricsDeck_ != before)
        rlog("[reforce] lyrics: %s\n", lyricsDeck_ < 0 ? "none heard"
                                                       : ("deck " + std::to_string(lyricsDeck_ + 1) + " " +
                                                          deckLyrics_[std::size_t(lyricsDeck_)].song->artist + " - " +
                                                          deckLyrics_[std::size_t(lyricsDeck_)].song->title)
                                                             .c_str());
    lyricsLineNow_ = -1;
    if (lyricsDeck_ >= 0) {
        const sync::LyricsSong& s = *deckLyrics_[std::size_t(lyricsDeck_)].song;
        const double t = lyricsSongTime(lyricsDeck_, s, now);
        auto it = std::lower_bound(s.lines.begin(), s.lines.end(), t,
                                   [](const sync::LyricLine& l, double x) { return l.t1 < x; });
        if (it != s.lines.end()) lyricsLineNow_ = int(it - s.lines.begin());
    }
}

void Visualizer::encodeLyrics(MTL::CommandBuffer* cmd, MTL::Texture* output) {
    // Two centered rows of bold white type (64 px at 1080 p and 100 %), the sung part full white, the rest dimmed;
    // line i in row i % 2 (sync/karaokeLines). A new song fades the old one out first.
    if (!lyricsText_ || !output) return;
    const double now = sync::DeckFeed::now();
    const double dt = lyricsLastT_ < 0 ? 0 : std::clamp(now - lyricsLastT_, 0.0, 0.25);
    lyricsLastT_ = now;
    std::shared_ptr<const sync::LyricsSong> want;
    if (lyricsOn_ && deckFeed_ && lyricsDeck_ >= 0) want = deckLyrics_[std::size_t(lyricsDeck_)].song;
    if (want != lyricsSong_ && (lyricsAlpha_ <= 0 || !lyricsSong_)) {
        lyricsSong_ = want;
        lyricsSongDeck_ = lyricsDeck_;
    }
    if (lyricsSong_ && lyricsSong_ == want) lyricsSongDeck_ = lyricsDeck_;
    const bool in = lyricsSong_ && lyricsSong_ == want;
    lyricsAlpha_ = in ? std::min(1.0, lyricsAlpha_ + dt / 0.3) : std::max(0.0, lyricsAlpha_ - dt / 0.3);
    if (!lyricsSong_ || lyricsAlpha_ <= 0 || lyricsSongDeck_ < 0) return;
    const sync::LyricsSong& song = *lyricsSong_;
    const double t = lyricsSongTime(lyricsSongDeck_, song, now);
    const std::vector<sync::KaraokeShown> shown = sync::karaokeLines(song, t);

    const double H = double(output->height()), W = double(output->width());
    const double s = H / 1080.0 * lyricsSize_ / 100.0;
    const double em = 64 * s, margin = 0.06 * W;
    auto spec = [&](int line) {
        render::TextBlockSpec b;
        b.lines = {{song.lines[std::size_t(line)].text(), em, true, 0, 0}};
        b.maxWidth = std::max(100.0, W - 2 * margin);
        b.fit = true;
        b.spans = true;
        return b;
    };
    int last = -1;
    for (const sync::KaraokeShown& k : shown) {
        lyricsText_->set(k.line % kLyricSlots, spec(k.line));
        last = std::max(last, k.line);
    }
    // The next line, laid out ahead so it is ready when it appears.
    if (last >= 0 && last + 1 < int(song.lines.size())) lyricsText_->set((last + 1) % kLyricSlots, spec(last + 1));
    lyricsText_->adoptReady();

    // Rows: each 1.2 em high, 0.25 em apart; bottom / top 7 % in, or around the middle.
    const double rowH = 1.2 * em, gap = 0.25 * em, pad = 0.07 * H;
    double top = H - pad - 2 * rowH - gap;
    if (lyricsPosition_ == "top") top = pad;
    if (lyricsPosition_ == "center") top = 0.5 * (H - 2 * rowH - gap);
    std::vector<render::TextOverlay::Draw> draws;
    for (const sync::KaraokeShown& k : shown) {
        const int slot = k.line % kLyricSlots;
        if (!lyricsText_->ready(slot)) continue;
        const double w = lyricsText_->width(slot), h = lyricsText_->height(slot);
        if (w <= 0) continue;
        render::TextOverlay::Draw d;
        d.slot = slot;
        d.x = 0.5 * (W - w);
        d.y = top + k.row * (rowH + gap) + 0.5 * (rowH - h);
        d.opacity = k.opacity * lyricsAlpha_;
        d.fillX = sync::karaokeFillX(song.lines[std::size_t(k.line)], t, lyricsText_->spans(slot));
        d.dim = 0.5;
        draws.push_back(d);
    }
    if (!draws.empty()) lyricsText_->encode(cmd, output, draws.data(), int(draws.size()), npShadow_, dt);
}

void Visualizer::encodeSay(MTL::CommandBuffer* cmd, MTL::Texture* output) {
    // A message to the guests (docs/say.md). Big: bold white type in the middle, up to three centered lines, popping
    // in and pulsing a little on the beat, with the name tags' soft shadow. Head: a speech bubble beside and above
    // the DJ's tracked head, its tail pointing at the head, following it (smoothed); while no head is tracked the
    // message shows big, crossfading when the head comes or goes.
    if (!sayText_ || !output) return;
    const double now = sync::DeckFeed::now();
    const double dt = sayLastT_ < 0 ? 0 : std::clamp(now - sayLastT_, 0.0, 0.25);
    sayLastT_ = now;
    if (!say_.empty() && sayStart_ < 0) sayStart_ = now;
    const double age = sayStart_ < 0 ? 0 : now - sayStart_;
    if (!say_.empty() && age > engine::say::showSeconds(engine::say::parseTime(sayTime_).value_or(0), say_)) {
        rlog("[reforce] message to guests: done\n");
        say_.clear();
    }
    const bool on = !say_.empty() && say_ == sayShown_;
    sayAlpha_ = on ? std::min(1.0, sayAlpha_ + dt / 0.2) : std::max(0.0, sayAlpha_ - dt / 0.5);
    if (sayAlpha_ <= 0 && !on) {
        sayShown_.clear();
        sayTip_.primed = false;
        sayHeadMix_ = sayStyle_ == engine::say::Style::Head && sayHead_.found ? 1 : 0;
        return;
    }
    if (sayShown_.empty()) return;
    const double H = double(output->height()), W = double(output->width());
    const double s = H / 1080.0 * saySize_ / 100.0, m = 12 * H / 1080.0;
    const bool head = sayStyle_ == engine::say::Style::Head && sayHead_.found;
    sayHeadMix_ = head ? std::min(1.0, sayHeadMix_ + dt / 0.3) : std::max(0.0, sayHeadMix_ - dt / 0.3);

    // Pop in: a little overshoot (easeOutBack); out: fades, growing a touch.
    const double in = std::clamp(age / 0.35, 0.0, 1.0), k = in - 1, c1 = 1.70158;
    const double pop = on ? 0.5 + 0.5 * (1 + (c1 + 1) * k * k * k + c1 * k * k) : 1 + 0.06 * (1 - sayAlpha_);
    const scene::SyncInput sync = syncInput();
    const double phase = sync.on > 0 && std::isfinite(sync.beat) ? sync.beat - std::floor(sync.beat) : 1.0;
    const double pulse = 1 + 0.03 * std::exp(-6 * phase);

    std::vector<render::TextOverlay::Draw> draws;
    if (sayHeadMix_ < 1) {
        render::TextBlockSpec b;
        const double em = std::round(96 * s);
        for (const std::string& l : engine::say::wrap(sayShown_, 22, 3)) b.lines.push_back({l, em, true, 0, 0});
        b.maxWidth = std::max(100.0, 0.86 * W);
        b.fit = true;
        b.center = true;
        sayText_->set(0, b);
    }
    if (sayStyle_ == engine::say::Style::Head) {
        // The bubble's side: kept while it fits beside the head (laid out again only when it flips).
        const double bw = sayText_->width(1) > 0 ? sayText_->width(1) : 400 * s;
        if (sayHead_.found) saySide_ = engine::say::pickSide(saySide_, sayHead_.x, bw, W, m);
        render::TextBlockSpec b;
        b.lines = {{sayShown_, std::round(48 * s), true, 0, 0}};
        b.maxWidth = std::round(600 * s);
        b.bubble = true;
        b.tail = saySide_ > 0 ? 0.15 : 0.85;
        sayText_->set(1, b);
    }
    sayText_->adoptReady();
    if (sayHeadMix_ < 1 && sayText_->ready(0) && sayText_->width(0) > 0) {
        const double w = sayText_->width(0), h = sayText_->height(0);
        render::TextOverlay::Draw d;
        d.slot = 0;
        d.x = 0.5 * (W - w);
        d.y = 0.5 * (H - h);
        d.scale = pop * pulse;
        d.opacity = sayAlpha_ * (1 - sayHeadMix_);
        draws.push_back(d);
    }
    if (sayHeadMix_ > 0 && sayText_->ready(1) && sayText_->width(1) > 0) {
        const double w = sayText_->width(1), h = sayText_->height(1);
        const std::vector<float>& tip = sayText_->spans(1);
        const double tipX = tip.empty() ? w / 2 : tip[0];
        // The tail's tip just above the head, a little towards the bubble's side.
        if (sayHead_.found)
            sayTip_.step(sayHead_.x + saySide_ * 0.2 * sayHead_.size, sayHead_.top - 0.05 * sayHead_.size, dt, 0.2);
        render::TextOverlay::Draw d;
        d.slot = 1;
        d.image = true;
        d.x = sayTip_.x - tipX;
        d.y = sayTip_.y - h;
        if (d.y < m) {
            // No room above the head: beside it instead, level with its top.
            d.y = m;
            d.x = saySide_ > 0 ? std::max(d.x, sayTip_.x + 0.45 * sayHead_.size)
                               : std::min(d.x, sayTip_.x - 0.45 * sayHead_.size - w);
        }
        d.x = std::clamp(d.x, m, std::max(m, W - w - m));
        d.y = std::clamp(d.y, m, std::max(m, H - h - m));
        d.scale = pop;
        d.opacity = sayAlpha_ * sayHeadMix_;
        draws.push_back(d);
    }
    render::TextOverlay::Shadow shadow;
    shadow.strength = 0.9;
    shadow.from = 0.0;
    if (!draws.empty()) sayText_->encode(cmd, output, draws.data(), int(draws.size()), shadow, dt);
}

}  // namespace reforce::app

namespace reforce::app {

std::string Visualizer::goodMixesPath() const {
    const char* home = std::getenv("HOME");
    return home && *home ? std::string(home) + "/reforce/mixes/good.jsonl" : std::string();
}

void Visualizer::logHeart(const std::string& guestId, const std::string& name, bool vip, bool gem) {
    sync::HeartMark h;
    h.epoch = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    h.guestId = guestId;
    h.name = name;
    h.vip = vip;
    h.gem = gem;
    const sync::NowPlayingText& t = nowPlaying_.text();
    if (t.show) {
        h.artist = t.artist;
        h.title = t.title;
    }
    heartLog_.push_back(h);
    if (heartLog_.size() > 2000) heartLog_.erase(heartLog_.begin(), heartLog_.begin() + 500);
    if (guestsTest_ || heartLogPath_.empty()) return;  // a test service: nothing saved
    fileJobs_->post([path = heartLogPath_, line = sync::heartLine(h)] {
        std::string err;
        if (!sync::appendLine(path, line, &err)) rlog("[reforce] heart not saved: %s\n", err.c_str());
    });
}

}  // namespace reforce::app
