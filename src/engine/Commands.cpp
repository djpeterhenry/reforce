#include "engine/Commands.hpp"
#include "engine/Dancers.hpp"
#include "engine/FloorVibes.hpp"
#include "engine/StageFx.hpp"
#include "engine/StageRig.hpp"

#include "engine/Body.hpp"
#include "engine/LightsSettings.hpp"
#include "engine/Say.hpp"
#include "engine/BottleService.hpp"
#include "engine/Circus.hpp"
#include "engine/HeartMeter.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace reforce::engine {

Command Command::switchTo(Layer l, std::string name, bool quick) {
    Command c;
    c.type = CommandType::Switch;
    c.layer = l;
    c.target = SwitchTarget::Name;
    c.text = std::move(name);
    c.quick = quick;
    return c;
}
Command Command::morphTo(Layer l, std::string name, double seconds) {
    Command c = switchTo(l, std::move(name), true);
    c.seconds = seconds < 0 ? 0 : seconds;
    return c;
}
Command Command::next(Layer l, bool quick) {
    Command c;
    c.type = CommandType::Switch;
    c.layer = l;
    c.target = SwitchTarget::Next;
    c.quick = quick;
    return c;
}
Command Command::previous(Layer l, bool quick) {
    Command c = next(l, quick);
    c.target = SwitchTarget::Previous;
    return c;
}
Command Command::hold(Layer l, bool on) {
    Command c;
    c.type = CommandType::Hold;
    c.layer = l;
    c.flag = on;
    return c;
}
Command Command::holdAll(bool on) {
    Command c = hold(Layer::WaveShape, on);
    c.allLayers = true;
    return c;
}
Command Command::toggleHold(Layer l) {
    Command c;
    c.type = CommandType::ToggleHold;
    c.layer = l;
    return c;
}
Command Command::toggleHoldAll() {
    Command c = toggleHold(Layer::WaveShape);
    c.allLayers = true;
    return c;
}
Command Command::slideshow(Layer l, bool on) {
    Command c;
    c.type = CommandType::SetSlideshowEnabled;
    c.layer = l;
    c.flag = on;
    return c;
}
Command Command::slideshowAll(bool on) {
    Command c = slideshow(Layer::WaveShape, on);
    c.allLayers = true;
    return c;
}
Command Command::interval(Layer l, double seconds) {
    Command c;
    c.type = CommandType::SetSlideshowInterval;
    c.layer = l;
    c.value = seconds;
    return c;
}
Command Command::spawnDuration(Layer l, double seconds) {
    Command c;
    c.type = CommandType::SetSpawnDuration;
    c.layer = l;
    c.value = seconds;
    return c;
}
Command Command::movieInterval(double seconds) {
    Command c;
    c.type = CommandType::SetMovieInterval;
    c.layer = Layer::Sprite;
    c.value = seconds;
    return c;
}
Command Command::spriteMix(bool movie, double value, bool relative) {
    Command c;
    c.type = CommandType::SetSpriteMix;
    c.layer = Layer::Sprite;
    c.text = movie ? "movie" : "sprite";
    c.value = value;
    c.flag = relative;
    return c;
}
Command Command::transitionDuration(Layer l, double seconds) {
    Command c;
    c.type = CommandType::SetTransitionDuration;
    c.layer = l;
    c.value = seconds;
    return c;
}
Command Command::blendMode(Layer l, std::string mode) {
    Command c;
    c.type = CommandType::SetBlendMode;
    c.layer = l;
    c.text = std::move(mode);
    return c;
}
Command Command::theme(std::string name) {
    Command c;
    c.type = CommandType::SetTheme;
    c.text = std::move(name);
    return c;
}
Command Command::crossfader(Layer l, double weight) {
    Command c;
    c.type = CommandType::SetCrossfader;
    c.layer = l;
    c.value = weight;
    return c;
}
Command Command::releaseCrossfader(Layer l) {
    Command c;
    c.type = CommandType::ReleaseCrossfader;
    c.layer = l;
    return c;
}

Command Command::spriteHidden(std::string idList) {
    Command c;
    c.type = CommandType::SetSpriteHidden;
    c.layer = Layer::Sprite;
    c.text = std::move(idList);
    return c;
}

Command Command::kill(Layer l) {
    Command c;
    c.type = CommandType::Kill;
    c.layer = l;
    return c;
}

Command Command::videoStart(VideoTarget target, std::string source) {
    Command c;
    c.type = CommandType::VideoStart;
    c.layer = target == VideoTarget::Sprite ? Layer::Sprite : Layer::WaveShape;
    c.videoTarget = target;
    c.text = std::move(source);
    return c;
}
Command Command::videoStop(VideoTarget target) {
    Command c = videoStart(target, {});
    c.type = CommandType::VideoStop;
    return c;
}
Command Command::videoHold() {
    Command c = videoStart(VideoTarget::Sprite, {});
    c.type = CommandType::VideoHold;
    return c;
}
Command Command::objectParam(double value, bool sweep, double seconds) {
    Command c;
    c.type = CommandType::ObjectParam;
    c.value = value;
    c.flag = sweep;
    c.seconds = seconds;
    return c;
}
Command Command::videoSet(std::string key, std::string value) {
    Command c;
    c.type = CommandType::VideoSet;
    c.text = std::move(key);
    c.arg = std::move(value);
    return c;
}

Command Command::beatSet(std::string key, std::string value) {
    Command c;
    c.type = CommandType::BeatSet;
    for (char ch : key) c.text.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
    // Settings are case-insensitive; a dancer's name and the words of a speech bubble are not.
    if (c.text == "dancesay" || c.text == "dancetry" || c.text == "guestcall" || c.text == "dancebust" ||
        c.text == "danceheart" || c.text == "dancevip" || c.text == "dancebottle" || c.text == "danceride" || c.text == "circus" ||
        c.text == "say")
        c.arg = value;
    else
        for (char ch : value) c.arg.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
    return c;
}

Command Command::milkDrop(std::string op, std::string value) {
    Command c;
    c.type = CommandType::MilkDrop;
    for (char ch : op) c.text.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
    if (c.text == "prev") c.text = "previous";
    if (c.text == "stop") c.text = "off";
    c.arg = std::move(value);  // a preset name keeps its case
    if (c.text != "play" && c.text != "review" && c.text != "decide" && c.text != "keying")
        for (char& ch : c.arg) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return c;
}

std::string validateMilkDrop(const std::string& op, const std::string& value) {
    auto number = [&](double lo, double hi, double& v) {
        char* end = nullptr;
        v = std::strtod(value.c_str(), &end);
        return !value.empty() && end != value.c_str() && *end == '\0' && std::isfinite(v) && v >= lo && v <= hi;
    };
    double v = 0;
    if (op == "play" || op == "review") return value.empty() ? "milkdrop " + op + " needs a preset name" : "";
    if (op == "decide")
        return (value.rfind("keep:", 0) == 0 && value.size() > 5) || (value.rfind("reject:", 0) == 0 && value.size() > 7) ||
                       (value.rfind("clear:", 0) == 0 && value.size() > 6)
                   ? ""
                   : "milkdrop decide: keep|reject|clear:PRESET";
    if (op == "keying")
        return (value.rfind("on:", 0) == 0 && value.size() > 3) || (value.rfind("off:", 0) == 0 && value.size() > 4)
                   ? ""
                   : "milkdrop keying: on|off:PRESET";
    if (op == "next" || op == "previous" || op == "random" || op == "off" || op == "rescan") return "";
    if (op == "opacity") return number(0, 1, v) ? "" : "milkdrop opacity: 0..1";
    if (op == "fade") return number(0, 60, v) ? "" : "milkdrop fade: 0..60 seconds";
    if (op == "auto") return number(0, 3600, v) ? "" : "milkdrop auto: 0..3600 seconds (0 = off)";
    if (op == "every") return number(0, 7200, v) ? "" : "milkdrop every: 0..7200 seconds (0 = the slideshow never brings MilkDrop)";
    if (op == "for") return number(10, 3600, v) ? "" : "milkdrop for: 10..3600 seconds";
    if (op == "fadebeats") return number(0, 32, v) ? "" : "milkdrop fadebeats: 0..32 beats (0 = the fade seconds)";
    std::string l;
    for (char ch : value) l.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
    if (op == "pick") return l == "mine" || l == "passed" || l == "all" ? "" : "milkdrop pick: mine | passed | all";
    if (op == "hue") return l == "fshader" || l == "full" ? "" : "milkdrop hue: fshader (MilkDrop) | full (projectM)";
    if (op == "halfpixel") return l == "on" || l == "off" ? "" : "milkdrop halfpixel: on (projectM) | off";
    if (op == "blurrange") return l == "spread" || l == "flat" ? "" : "milkdrop blurrange: spread | flat (MilkDrop)";
    if (op == "precision") return l == "8bit" || l == "16bit" ? "" : "milkdrop precision: 8bit (MilkDrop) | 16bit";
    if (op == "wavealpha") return l == "milkdrop" || l == "projectm" ? "" : "milkdrop wavealpha: milkdrop | projectm";
    if (op == "noisevol") return l == "milkdrop" || l == "projectm" ? "" : "milkdrop noisevol: milkdrop | projectm";
    if (op == "vectors") return l == "fixed" || l == "milkdrop" || l == "projectm" ? "" : "milkdrop vectors: fixed | milkdrop | projectm";
    if (op == "sync")
        return l == "time" || l == "beat" || l == "bar" || l == "4bars" || l == "8bars" || l == "phrase"
                   ? ""
                   : "milkdrop sync: time | beat | bar | 4bars | 8bars | phrase";
    if (op == "manualsync") return l == "now" || l == "beat" || l == "bar" ? "" : "milkdrop manualsync: now | beat | bar";
    if (op == "transition") return l == "melt" || l == "fade" ? "" : "milkdrop transition: melt | fade";
    if (op == "key") return l == "on" || l == "off" ? "" : "milkdrop key: on | off";
    if (op == "nanreset") return l == "on" || l == "off" ? "" : "milkdrop nanreset: on (reforce) | off (MilkDrop)";
    if (op == "body") return l == "white" || l == "wave" || l == "off" ? "" : "milkdrop body: white | wave | off";
    if (op == "ondrop") return l == "none" || l == "switch" ? "" : "milkdrop ondrop: none | switch";
    if (op == "wavemodes") return l == "bright" || l == "dimmed" ? "" : "milkdrop wavemodes: bright (MilkDrop) | dimmed";
    if (op == "dots") return l == "milkdrop" || l == "projectm" ? "" : "milkdrop dots: milkdrop | projectm";
    if (op == "wrap") return l == "milkdrop" || l == "projectm" ? "" : "milkdrop wrap: milkdrop | projectm";
    if (op == "math") return l == "fast" || l == "exact" ? "" : "milkdrop math: fast | exact";
    if (op == "clock") return l == "global" || l == "preset" ? "" : "milkdrop clock: global (MilkDrop) | preset";
    if (op == "audio" || op == "decay" || op == "colors")
        return l == "fixed" || l == "milkdrop" || l == "projectm" ? "" : "milkdrop " + op + ": fixed | milkdrop | projectm";
    if (op == "code" || op == "mesh" || op == "edges" || op == "waves" || op == "vol")
        return l == "milkdrop" || l == "projectm" ? "" : "milkdrop " + op + ": milkdrop | projectm";
    return "unknown milkdrop op \"" + op +
           "\" (play, review, decide, every, for, next, prev, random, off, opacity, fade, auto, rescan, pick, hue, halfpixel, blurrange, precision, "
           "wavealpha, noisevol, wrap, dots, vectors, math, clock, audio, code, decay, mesh, edges, waves, colors, vol)";
}

std::string validateBeatSetting(const std::string& key, const std::string& value) {
    auto number = [&](double lo, double hi, double& out) {
        char* end = nullptr;
        out = std::strtod(value.c_str(), &end);
        return !value.empty() && end && !*end && std::isfinite(out) && out >= lo && out <= hi;
    };
    double v = 0;
    if (key == "phrasenow" || key == "drop") return {};
    if (key == "goodmix") return {};  // the favorites bar's ♥ Good mix: save the songs in the mix now
    if (key == "goodmixundo")          // gm-<epoch ms>: take a good mix back
        return value.rfind("gm-", 0) == 0 && value.size() > 3 &&
                       value.find_first_not_of("0123456789", 3) == std::string::npos
                   ? std::string()
                   : "goodmixundo: gm-<number>";
    if (key == "dropverdict") {
        const auto eq = value.find('=');
        const std::string id = value.substr(0, eq), v = eq == std::string::npos ? std::string() : value.substr(eq + 1);
        const bool digits = !id.empty() && id.find_first_not_of("0123456789") == std::string::npos;
        return digits && (v == "false" || v == "right" || v == "maybe" || v == "clear")
                   ? std::string()
                   : "dropverdict: ID=false | right | maybe | clear";
    }
    if (key == "phrasenudge") return number(-64, 64, v) ? std::string() : "phrasenudge: bars, -64..64";
    if (key == "phrasebars") return number(1, 64, v) ? std::string() : "phrasebars: 1..64";
    if (key == "phraseauto" || key == "dropswitch" || key == "phrasedecks" || key == "nowplaying" || key == "lyrics" ||
        key == "lyricsreviewed")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "quantize" || key == "quantizemanual" || key == "quantizespawn")
        return value == "off" || value == "beat" || value == "bar" || value == "phrase"
                   ? std::string()
                   : key + ": off | beat | bar | phrase";
    if (key == "kickzoom") return number(-0.1, 0.1, v) ? std::string() : "kickzoom: -0.1..0.1";
    if (key == "kickrotate") return number(-10, 10, v) ? std::string() : "kickrotate: -10..10 degrees";
    if (key == "kickdecay") return number(20, 2000, v) ? std::string() : "kickdecay: 20..2000 ms";
    if (key == "nowplayingsize") return number(25, 300, v) ? std::string() : "nowplayingsize: 25..300 %";
    if (key == "nowplayingswitch") return number(0, 30, v) ? std::string() : "nowplayingswitch: 0..30 s";
    if (key == "nowplayingshadow" || key == "nowplayingshadowfrom")
        return number(0, 1, v) ? std::string() : key + ": 0..1";
    if (key == "lyricssize") return number(25, 300, v) ? std::string() : "lyricssize: 25..300 %";
    if (key == "lyricsoffset") return number(-1000, 1000, v) ? std::string() : "lyricsoffset: -1000..1000 ms";
    if (key == "lyricsposition")
        return value == "bottom" || value == "center" || value == "top" ? std::string()
                                                                         : "lyricsposition: bottom | center | top";
    // Messages to the guests (engine/Say, docs/say.md): the text itself ("" clears it) and how it shows.
    if (key == "say") return value.size() <= say::kMaxBytes ? std::string() : "say: at most 280 bytes";
    if (key == "saystyle") return say::parseStyle(value) ? std::string() : "saystyle: big | head";
    if (key == "saytime") return say::parseTime(value) ? std::string() : "saytime: auto | hold | 3..120 s";
    if (key == "saysize") return number(25, 300, v) ? std::string() : "saysize: 25..300 %";
    if (key == "nowplayingcorner")
        return value == "bl" || value == "br" || value == "tl" || value == "tr" ? std::string()
                                                                                 : "nowplayingcorner: bl | br | tl | tr";
    // Dancers (PLAN 5P): the Dancers card.
    if (key == "dancefloor")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "dancerleave") return number(0, 4294967295.0, v) ? std::string() : "dancerleave: a dancer's id";
    if (key == "guestsblocked") {
        for (char ch : value)
            if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == ',')) return "guestsblocked: guest ids, comma separated, or none";
        return std::string();
    }
    if (key == "dancesay")
        return value.find('=') != std::string::npos ? std::string() : "dancesay: NAME=TEXT (a speech bubble over that dancer)";
    if (key == "dancehide")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "confetti" || key == "balloons")
        return value == "drop" || number(1, 4000, v) ? std::string() : key + ": drop | a count";
    if (key == "partyclear") return std::string();
    if (key == "snow")
        return value == "on" || value == "off" || value == "1" || value == "0" || value == "clear" || value == "gust" ||
                       value == "fill" || value == "light" || value == "normal" || value == "heavy"
                   ? std::string()
                   : "snow: on | off | clear | gust | fill | light | normal | heavy";
    if (key == "snowdepth")
        return value == "dusting" || value == "deep" ? std::string() : "snowdepth: dusting | deep";
    if (key == "droneshot")
        return value == "overhead" || value == "fly-through" || value == "orbit" || value == "reveal" || value == "follow"
                   ? std::string()
                   : "droneshot: overhead | fly-through | orbit | reveal | follow";
    if (key == "droplooks")
        return stagefx::parseDropLooks(value) ? std::string()
                                              : "droplooks: none | all | a comma list of " + stagefx::dropLookNames();
    if (key == "dropflames")
        return stagefx::parseDropFlames(value) ? std::string() : "dropflames: off | sometimes | every";
    if (key == "mirrorball" || key == "fog" || key == "drone" || key == "dronebust" || key == "droneheart" ||
        key == "droneswap")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "lasers" || key == "sheets" || key == "bubbles" || key == "laserdrops" || key == "prism" || key == "rig" ||
        key == "righold")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    // Flat toon dancers (engine/ToonFlats; Peter 2026-12-19, a prototype): everyone, off, or some by name.
    if (key == "toonflats")
        return !value.empty() && value.find_first_of(" \t\"") == std::string::npos ? std::string()
                                                                                   : "toonflats: on | off | NAME,NAME...";
    if (key == "toonflat")  // one performer out (NAME) or off (-NAME)
        return !value.empty() && value != "-" && value.find_first_of(" \t\",") == std::string::npos ? std::string()
                                                                                                : "toonflat: NAME | -NAME";
    if (key == "toonflatsize") return number(0.3, 3, v) ? std::string() : "toonflatsize: 0.3 .. 3";
    if (key == "toonflatlight") return number(0, 1, v) ? std::string() : "toonflatlight: 0 .. 1";
    // Winter and Christmas (engine/Winter; Peter 2026-12-18, prototypes).
    if (key == "xmastree" || key == "stringlights")
        return value == "on" || value == "off" || value == "1" || value == "0" || value == "multi" || value == "warm"
                   ? std::string()
                   : key + ": on | off | multi | warm";
    if (key == "gifts")
        return value == "on" || value == "off" || value == "1" || value == "0" || value == "open" ? std::string()
                                                                                                  : "gifts: on | off | open";
    if (key == "snowman" || key == "dancewinter" || key == "christmas")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "pyro")
        return value == "fire" || value == "chase" || value == "wave" || number(0.1, 4, v) ? std::string()
                                                                                            : "pyro: fire | chase | wave | seconds";
    if (key == "sparks") return value == "fire" || number(1, 64, v) ? std::string() : "sparks: fire | beats";
    if (key == "lasercolor")
        return stagefx::laserColorKnown(value) ? std::string()
                                               : "lasercolor: green | red | blue | cyan | magenta | rgb";
    if (key == "rigshape") return stagefx::parseRigShape(value) ? std::string() : "rigshape: halo | rect";
    if (key == "rigcolor")
        return stagefx::rigColorKnown(value) ? std::string() : "rigcolor: mixed | white | lasers";
    if (key == "ballcolor")
        return stagefx::spotColors(value) ? std::string()
                                          : "ballcolor: white | visuals | red | blue | green | purple | pink | amber | redblue";
    if (key == "co2")
        return value == "fire" || value == "chase" || number(0.2, 8, v) ? std::string() : "co2: fire | chase | seconds";
    if (key == "guests")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "guestminutes") return number(1, 240, v) ? std::string() : "guestminutes: 1..240";
    if (key == "dancerandom")
        return normalizeRandomStyles(value) ? std::string()
                                            : "dancerandom: all | none | a comma list of styles (house, pop, lock, "
                                              "break, disco, stomp, hiphop, jazz, ballet)";
    if (key == "dancelight") return number(0, 1, v) ? std::string() : "dancelight: 0..1";
    if (key == "dancereflect") return number(0, 1, v) ? std::string() : "dancereflect: 0..1";
    if (key == "dancefloorlights") return number(0, 1, v) ? std::string() : "dancefloorlights: 0..1";
    if (key == "dancefloorhold") return number(1, 128, v) ? std::string() : "dancefloorhold: 1..128 bars";
    if (key == "dancefloorvibes")
        return parseFloorVibeList(value) ? std::string() : "dancefloorvibes: all | a comma list of " + floorVibeNames();
    if (key == "dancefloormusic")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "dancevibe")
        return value == "auto" || parseFloorVibe(value) ? std::string() : "dancevibe: auto | " + floorVibeNames();
    if (key == "danceoutline") return number(0, 8, v) ? std::string() : "danceoutline: 0..8 px";
    if (key == "danceheight") return number(0.15, 0.9, v) ? std::string() : "danceheight: 0.15..0.9";
    if (key == "dancehuman") return number(0, 2, v) ? std::string() : "dancehuman: 0..2";
    if (key == "dancemocap") return number(0, 1, v) ? std::string() : "dancemocap: 0..1";
    if (key == "dancehair") return number(0, 2, v) ? std::string() : "dancehair: 0..2";
    if (key == "dancelonghair")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "guestcall") return value.empty() ? "guestcall: a past guest's id or name" : std::string();
    if (key == "dancetry") return value.empty() ? "dancetry: a mocap move's id or label, or off" : std::string();
    if (key == "dancebust") return value.empty() ? "dancebust: a dancer's id, name or #N (on stage, 1 = first)" : std::string();
    if (key == "dancevip")
        return value.empty() || value.front() == '='
                   ? "dancevip: a dancer's id, name or #N (on stage, 1 = first), then =on, =off or =auto (none: toggle)"
                   : std::string();
    if (key == "danceheart")
        return value.empty() ? "danceheart: a dancer's id, name or #N (on stage, 1 = first), or any" : std::string();
    if (key == "danceride")
        return value.empty() ? "danceride: a child's id, name or #N (on stage, 1 = first), or any" : std::string();
    if (key == "dancefamily") return std::string();  // (any value: a test family comes on)
    if (key == "circus") {  // TRICK[=WHO,WHO...] | off | clear (engine/Circus.hpp)
        const std::string t = value.substr(0, value.find('='));
        if (t == "off" || t == "stop" || t == "clear" || circus::parseTrick(t)) return std::string();
        return "circus: tumble, poi, fire, unicycle, wheel, teeter, hoop, silks, off or clear";
    }
    if (key == "dancebottle") {  // WHO[=SPIRIT]: bottle service for a dancer in the VIP (engine/BottleService)
        const auto eq = value.rfind('=');
        if (value.empty() || eq == 0)
            return "dancebottle: a dancer's id, name or #N (in the VIP), then =vodka, =tequila or =scotch (none: vodka)";
        if (eq != std::string::npos && !vip::parseSpirit(value.substr(eq + 1)))
            return "dancebottle: vodka, tequila or scotch, not \"" + value.substr(eq + 1) + "\"";
        return std::string();
    }
    if (key == "heartstyle") return value == "gem" || value == "soap" || value == "random" ? std::string()
                                                                               : "heartstyle: gem | soap | random";
    if (key == "guestqr")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "heartmeter")
        return value == "on" || value == "off" || value == "1" || value == "0" ? std::string() : key + ": on | off";
    if (key == "heartmetershow") return heartmeter::parseDisplay(value) ? std::string() : "heartmetershow: fade | always";
    if (key == "heartmeterneed")
        return number(heartmeter::kNeedMin, heartmeter::kNeedMax, v) && v == std::floor(v)
                   ? std::string()
                   : "heartmeterneed: " + std::to_string(heartmeter::kNeedMin) + ".." +
                         std::to_string(heartmeter::kNeedMax) + " hearts";
    if (key == "heartmeterreward")
        return heartmeter::parseBrings(value) ? std::string()
                                              : "heartmeterreward: any of ball,drone,rig (a list), or auto";
    if (key == "dancemax") return number(0, 32, v) ? std::string() : "dancemax: 0..32 (0: stream guests only)";
    return "unknown rhythm setting \"" + key + "\"";
}

Command Command::look(std::string keyOrOp, std::string value) {
    Command c;
    c.type = CommandType::Look;
    c.text = std::move(keyOrOp);
    c.arg = std::move(value);
    return c;
}

std::string validateLook(const Command& c) {
    const std::string& op = c.text;
    if (op == "ab") return {};
    if (op == "preset") return lookPreset(c.arg) ? std::string() : "look preset must be gforce or right, not \"" + c.arg + "\"";
    if (op == "reset" || op == "save") {
        if (c.arg.empty() || c.arg == "all" || parseLookKey(c.arg)) return {};
        return "look " + op + ": unknown key \"" + c.arg + "\"";
    }
    if (op == "saved") {
        const auto eq = c.arg.find('=');
        const auto k = eq == std::string::npos ? std::nullopt : parseLookKey(c.arg.substr(0, eq));
        if (!k || !normalizeLookValue(*k, c.arg.substr(eq + 1))) return "look saved needs KEY=VALUE";
        return {};
    }
    const auto k = parseLookKey(op);
    if (!k) return "unknown look key \"" + op + "\" (thinlines, intensity, flowrounding, flowprecision, aa, linescale, sprites)";
    if (!normalizeLookValue(*k, c.arg)) {
        std::string allowed;
        for (const char* x : lookInfo(*k).values) allowed += (allowed.empty() ? "" : " | ") + std::string(x);
        return std::string(lookInfo(*k).id) + ": \"" + c.arg + "\" is not one of " + allowed;
    }
    return {};
}

const char* videoTargetName(VideoTarget t) { return t == VideoTarget::Sprite ? "sprite" : "layer"; }

std::string describe(const Command& c) {
    const std::string layer = c.allLayers ? std::string("all") : std::string(layerName(c.layer));
    char buf[64];
    switch (c.type) {
        case CommandType::Switch:
            if (c.seconds >= 0) std::snprintf(buf, sizeof buf, " (%.2f s)", c.seconds);
            return layer + " switch " +
                   (c.target == SwitchTarget::Name ? "\"" + c.text + "\""
                                                   : (c.target == SwitchTarget::Next ? (c.arg == "movie" ? "next movie" : "next")
                                                                                     : "previous")) +
                   (c.seconds >= 0 ? std::string(buf) : (c.quick ? " (quick)" : ""));
        case CommandType::Hold: return layer + (c.flag ? " hold" : " unhold");
        case CommandType::ToggleHold: return layer + " toggle hold";
        case CommandType::SetSlideshowEnabled: return layer + " slideshow " + (c.flag ? "on" : "off");
        case CommandType::SetSlideshowInterval:
            std::snprintf(buf, sizeof buf, " interval %.2f s", c.value);
            return layer + buf;
        case CommandType::SetTransitionDuration:
            std::snprintf(buf, sizeof buf, " transition %.2f s", c.value);
            return layer + buf;
        case CommandType::SetSpawnDuration:
            if (c.layer == Layer::Dancer && c.value == 0) return layer + " duration forever";
            std::snprintf(buf, sizeof buf, " duration %.2f s", c.value);
            return layer + buf;
        case CommandType::SetMovieInterval:
            std::snprintf(buf, sizeof buf, "movie sprite interval %.2f s", c.value);
            return buf;
        case CommandType::SetSpriteMix:
            std::snprintf(buf, sizeof buf, c.flag ? " sprite mix %+.2f" : " sprite mix %.2f", c.value);
            return (c.text == "movie" ? "movie" : "image") + std::string(buf);
        case CommandType::SetBlendMode: return layer + " blend " + c.text;
        case CommandType::SetTheme: return "theme \"" + c.text + "\"";
        case CommandType::SetCrossfader:
            std::snprintf(buf, sizeof buf, " crossfader %.3f", c.value);
            return layer + buf;
        case CommandType::ReleaseCrossfader: return layer + " crossfader release";
        case CommandType::Kill: return layer + " kill" + (c.text.empty() ? "" : " " + c.text);
        case CommandType::VideoStart:
            return std::string("video ") + videoTargetName(c.videoTarget) + " play \"" + c.text + "\"";
        case CommandType::VideoStop: return std::string("video ") + videoTargetName(c.videoTarget) + " stop";
        case CommandType::VideoSet: return "video set " + c.text + " = " + c.arg;
        case CommandType::VideoHold: return "video sprites loop until stopped";
        case CommandType::ObjectParam: {
            char v[64];
            if (c.flag) std::snprintf(v, sizeof v, "object parameter: sweep to the other end");
            else std::snprintf(v, sizeof v, "object parameter = %g", c.value);
            return v;
        }
        case CommandType::SetSpriteHidden: return "hidden sprites \"" + c.text + "\"";
        case CommandType::MilkDrop: return "milkdrop " + c.text + (c.arg.empty() ? std::string() : " " + c.arg);
        case CommandType::BeatSet: return "rhythm " + c.text + (c.arg.empty() ? std::string() : " = " + c.arg);
        case CommandType::Look:
            if (c.text == "ab") return "look A/B toggle";
            return "look " + c.text + (c.arg.empty() ? std::string() : (c.text == "saved" ? " " : " = ") + c.arg);
    }
    return "?";
}

std::optional<Command> parseCommand(const std::string& text, std::string* error) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (int i = 0; i < 2; ++i) {  // action : layer : rest (the rest may contain ':')
        const auto colon = text.find(':', start);
        if (colon == std::string::npos) break;
        parts.push_back(text.substr(start, colon - start));
        start = colon + 1;
    }
    parts.push_back(text.substr(start));
    auto fail = [&](const std::string& m) -> std::optional<Command> {
        if (error) *error = m;
        return std::nullopt;
    };
    std::string action;
    for (char c : parts[0]) action.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    if (action == "video" || action == "videostop") {
        if (parts.size() < 2) return fail(action + " needs layer or sprite");
        std::string target;
        for (char c : parts[1]) target.push_back(char(std::tolower(static_cast<unsigned char>(c))));
        VideoTarget t;
        if (target == "layer" || target == "color") t = VideoTarget::Layer;
        else if (target == "sprite") t = VideoTarget::Sprite;
        else return fail(action + ": target must be layer or sprite, not \"" + parts[1] + "\"");
        if (action == "videostop") return Command::videoStop(t);
        if (parts.size() < 3 || parts[2].empty()) return fail("video needs a source");
        return Command::videoStart(t, parts[2]);
    }
    if (action == "videohold") return Command::videoHold();
    if (action == "objparam") {  // objparam:0.5 | objparam:sweep[:SECONDS]
        const std::string a = parts.size() > 1 ? parts[1] : std::string();
        std::string al;
        for (char c : a) al.push_back(char(std::tolower(static_cast<unsigned char>(c))));
        if (al == "sweep" || al == "flip") {
            double secs = -1;
            if (parts.size() > 2) {
                char* end = nullptr;
                secs = std::strtod(parts[2].c_str(), &end);
                if (end == parts[2].c_str() || !std::isfinite(secs) || secs < 0 || secs > 600)
                    return fail("objparam:sweep: seconds must be 0..600");
            }
            return Command::objectParam(0, true, secs);
        }
        char* end = nullptr;
        const double v = std::strtod(a.c_str(), &end);
        if (a.empty() || end == a.c_str() || *end != '\0' || !std::isfinite(v) || v < 0 || v > 1)
            return fail("objparam needs 0..1 or sweep (objparam:0.5, objparam:sweep)");
        return Command::objectParam(v, false);
    }
    if (action == "videoset") {
        if (parts.size() < 3 || parts[1].empty()) return fail("videoset needs KEY:VALUE");
        return Command::videoSet(parts[1], parts[2]);
    }
    if (action == "beatset") {
        if (parts.size() < 2 || parts[1].empty()) return fail("beatset needs KEY[:VALUE]");
        Command c = Command::beatSet(parts[1], parts.size() > 2 ? parts[2] : std::string());
        if (auto e = validateBeatSetting(c.text, c.arg); !e.empty()) return fail(e);
        return c;
    }
    if (action == "milkdrop" || action == "milk") {  // milkdrop:OP[:VALUE]
        if (parts.size() < 2 || parts[1].empty()) return fail("milkdrop needs an op (next, random, play:NAME, ...)");
        std::string value = parts.size() > 2 ? parts[2] : std::string();
        Command c = Command::milkDrop(parts[1], value);
        if (auto e = validateMilkDrop(c.text, c.arg); !e.empty()) return fail(e);
        return c;
    }
    if (action == "look") {
        if (parts.size() < 2 || parts[1].empty()) return fail("look needs KEY:VALUE, ab, preset:NAME, reset or save");
        std::string op;
        for (char c : parts[1]) op.push_back(char(std::tolower(static_cast<unsigned char>(c))));
        Command c = Command::look(op, parts.size() > 2 ? parts[2] : std::string());
        if (auto k = parseLookKey(op)) c.text = lookInfo(*k).id;
        if (auto e = validateLook(c); !e.empty()) return fail(e);
        return c;
    }
    if (action == "spritemix") {
        std::string kind;
        if (parts.size() > 1)
            for (char c : parts[1]) kind.push_back(char(std::tolower(static_cast<unsigned char>(c))));
        const bool movie = kind == "movie" || kind == "movies" || kind == "video";
        if (!movie && kind != "sprite" && kind != "image" && kind != "images")
            return fail("spritemix needs sprite or movie, then a value (spritemix:sprite:0.5)");
        const std::string v = parts.size() > 2 ? parts[2] : std::string();
        char* end = nullptr;
        const double w = std::strtod(v.c_str(), &end);
        if (v.empty() || end == v.c_str() || *end != '\0' || !std::isfinite(w)) return fail("spritemix: bad value \"" + v + "\"");
        const bool relative = v[0] == '+' || v[0] == '-';
        if (!relative && (w < 0 || w > 1)) return fail("spritemix: value must be 0..1 (or +/- a nudge)");
        return Command::spriteMix(movie, w, relative);
    }
    if (action == "theme") {
        if (parts.size() < 2) return fail("theme needs a name");
        std::string name = parts[1];
        if (parts.size() > 2) name += ":" + parts[2];
        return Command::theme(name);
    }
    if (parts.size() < 2) return fail("missing layer");
    const bool all = parts[1] == "all";
    const auto layer = parseLayer(parts[1]);
    if (!layer && !all) return fail("unknown layer \"" + parts[1] + "\"");
    const Layer l = layer.value_or(Layer::WaveShape);
    const std::string arg = parts.size() > 2 ? parts[2] : std::string();
    const double num = std::atof(arg.c_str());
    auto withAll = [&](Command c) {
        c.allLayers = all;
        return c;
    };
    if (action == "next") return Command::next(l);
    if (action == "prev" || action == "previous") return Command::previous(l);
    if (action == "kill") {
        Command c = Command::kill(l);
        if (l == Layer::Sprite && (arg == "images" || arg == "movies")) c.text = arg;  // one kind only
        else if (!arg.empty()) return fail("kill:sprite takes images or movies");
        return c;
    }
    if (action == "nextmovie") {  // the next slideshow movie sprite (movie shuffle)
        if (l != Layer::Sprite) return fail("nextmovie applies to sprite");
        Command c = Command::next(l);
        c.arg = "movie";
        return c;
    }
    // start = a scripted start (G-Force's StartParticle/StartSprite): like slide,
    // it uses the regular Transition.Duration, not .Quick (probe #19 fades).
    if (action == "switch" || action == "slide" || action == "start") {
        if (arg.empty()) return fail(action + " needs a name");
        return Command::switchTo(l, arg, action == "switch");
    }
    if (action == "morph") {
        const auto colon = arg.find(':');
        if (colon == std::string::npos || colon == 0 || colon + 1 >= arg.size())
            return fail("morph needs SECS:NAME");
        const std::string secs = arg.substr(0, colon);
        char* end = nullptr;
        const double v = std::strtod(secs.c_str(), &end);
        if (end == secs.c_str() || *end != '\0' || !(v >= 0)) return fail("morph: bad seconds \"" + secs + "\"");
        if (l == Layer::Union || isSpawnLayer(l))
            return fail("morph applies to waveshape, colormap and flowfield");
        return Command::morphTo(l, arg.substr(colon + 1), v);
    }
    if (action == "hold") return withAll(Command::hold(l, true));
    if (action == "unhold") return withAll(Command::hold(l, false));
    if (action == "togglehold") return withAll(Command::toggleHold(l));
    if (action == "slideshow") return withAll(Command::slideshow(l, arg != "off" && arg != "0"));
    if (action == "interval") return Command::interval(l, num);
    if (action == "duration") return Command::transitionDuration(l, num);
    if (action == "life") {
        if (!isSpawnLayer(l)) return fail("life applies to particle, sprite, solid, organic and dancer");
        return Command::spawnDuration(l, num);
    }
    if (action == "movieinterval") {
        if (l != Layer::Sprite) return fail("movieinterval applies to sprite");
        return Command::movieInterval(num);
    }
    if (action == "blend") return Command::blendMode(l, arg);
    if (action == "fader") return Command::crossfader(l, num);
    if (action == "release") return Command::releaseCrossfader(l);
    return fail("unknown action \"" + action + "\"");
}

PrefsTable slideshowSaveEntries(const Command& c) {
    PrefsTable t;
    if (c.type == CommandType::MilkDrop) {  // the MilkDrop card's settings (not the preset picks)
        if (!validateMilkDrop(c.text, c.arg).empty()) return t;
        if (c.text == "opacity") t.set("reforce.MilkDrop.Opacity", c.arg, false);
        if (c.text == "fade") t.set("reforce.MilkDrop.Fade", c.arg, false);
        if (c.text == "auto") t.set("reforce.MilkDrop.Auto", c.arg, false);
        if (c.text == "every") t.set("reforce.MilkDrop.Slideshow.Interval", c.arg, false);
        if (c.text == "for") t.set("reforce.MilkDrop.Slideshow.Duration", c.arg, false);
        if (c.text == "fadebeats") t.set("reforce.MilkDrop.FadeBeats", c.arg, false);
        if (c.text == "sync") t.set("reforce.MilkDrop.Sync", c.arg, true);
        if (c.text == "manualsync") t.set("reforce.MilkDrop.ManualSync", c.arg, true);
        if (c.text == "ondrop") t.set("reforce.MilkDrop.OnDrop", c.arg, true);
        if (c.text == "transition") t.set("reforce.MilkDrop.Transition", c.arg, true);
        if (c.text == "key") t.set("reforce.MilkDrop.Key", c.arg, true);
        if (c.text == "body") t.set("reforce.MilkDrop.Body", c.arg, true);
        if (c.text == "pick") t.set("reforce.MilkDrop.Pick", c.arg, true);
        if (c.text == "hue") t.set("reforce.MilkDrop.Hue", c.arg, true);
        if (c.text == "halfpixel") t.set("reforce.MilkDrop.HalfPixel", c.arg == "on" ? "1" : "0", false);
        if (c.text == "blurrange") t.set("reforce.MilkDrop.BlurRange", c.arg, true);
        if (c.text == "precision") t.set("reforce.MilkDrop.Precision", c.arg, true);
        if (c.text == "wavealpha") t.set("reforce.MilkDrop.WaveAlpha", c.arg, true);
        if (c.text == "noisevol") t.set("reforce.MilkDrop.NoiseVolume", c.arg, true);
        if (c.text == "wrap") t.set("reforce.MilkDrop.Wrap", c.arg, true);
        if (c.text == "dots") t.set("reforce.MilkDrop.Dots", c.arg, true);
        if (c.text == "vectors") t.set("reforce.MilkDrop.Vectors", c.arg, true);
        if (c.text == "wavemodes") t.set("reforce.MilkDrop.WaveModes", c.arg, true);
        if (c.text == "math") t.set("reforce.MilkDrop.Math", c.arg, true);
        if (c.text == "clock") t.set("reforce.MilkDrop.Clock", c.arg, true);
        if (c.text == "audio") t.set("reforce.MilkDrop.Audio", c.arg, true);
        if (c.text == "code") t.set("reforce.MilkDrop.Code", c.arg, true);
        if (c.text == "nanreset") t.set("reforce.MilkDrop.NanReset", c.arg == "on" ? "1" : "0", false);
        if (c.text == "decay") t.set("reforce.MilkDrop.Decay", c.arg, true);
        if (c.text == "mesh") t.set("reforce.MilkDrop.Mesh", c.arg, true);
        if (c.text == "edges") t.set("reforce.MilkDrop.Edges", c.arg, true);
        if (c.text == "waves") t.set("reforce.MilkDrop.Waves", c.arg, true);
        if (c.text == "colors") t.set("reforce.MilkDrop.Colors", c.arg, true);
        if (c.text == "vol") t.set("reforce.MilkDrop.Vol", c.arg, true);
        return t;
    }
    if (c.type == CommandType::BeatSet) {  // rhythm panel settings (actions like phrasenow are not saved)
        if (!validateBeatSetting(c.text, c.arg).empty()) return t;
        const std::string& v = c.arg;
        if (c.text == "phrasebars") t.set("reforce.Phrase.Bars", v, false);
        if (c.text == "phraseauto") t.set("reforce.Phrase.AutoAlign", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "phrasedecks") t.set("reforce.Phrase.DeckStarts", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "quantize") t.set("reforce.Link.Quantize", v, true);
        if (c.text == "quantizemanual") t.set("reforce.Link.QuantizeManual", v, true);
        if (c.text == "quantizespawn") t.set("reforce.Quantize.Spawn", v, true);
        if (c.text == "kickzoom") t.set("reforce.Kick.Zoom", v, false);
        if (c.text == "kickrotate") t.set("reforce.Kick.Rotate", v, false);
        if (c.text == "kickdecay") t.set("reforce.Kick.DecayMs", v, false);
        if (c.text == "dropswitch") t.set("reforce.Drop.Switch", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "dancefloor") t.set("reforce.Dancer.Floor", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "guests") t.set("reforce.Guests.Enabled", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "guestminutes") t.set("reforce.Guests.Minutes", v, false);
        if (c.text == "heartstyle") t.set("reforce.Guests.HeartStyle", v, true);
        if (c.text == "guestqr") t.set("reforce.Guests.Qr", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "heartmeter") t.set("reforce.Guests.HeartMeter", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "heartmetershow") t.set("reforce.Guests.HeartMeterShow", v, true);
        if (c.text == "heartmeterneed") t.set("reforce.Guests.HeartMeterNeed", v, false);
        if (c.text == "heartmeterreward")
            t.set("reforce.Guests.HeartMeterReward", heartmeter::bringsName(heartmeter::parseBrings(v).value_or(heartmeter::Brings{})), true);
        if (c.text == "guestsblocked") t.set("reforce.Guests.Blocked", v == "none" ? std::string() : v, true);
        if (c.text == "dancerandom") t.set("reforce.Dancer.RandomStyles", normalizeRandomStyles(v).value_or("all"), true);
        if (c.text == "dancelight") t.set("reforce.Dancer.Lighting", v, false);
        if (c.text == "dancereflect") t.set("reforce.Dancer.Reflection", v, false);
        if (c.text == "dancefloorlights") t.set("reforce.Dancer.FloorLights", v, false);
        if (c.text == "ballcolor") t.set("reforce.Dancer.BallColor", v, true);
        if (c.text == "lasercolor") t.set("reforce.Dancer.LaserColor", v, true);
        if (c.text == "rigshape") t.set("reforce.Dancer.RigShape", stagefx::rigShapeName(*stagefx::parseRigShape(v)), true);
        if (c.text == "rigcolor") t.set("reforce.Dancer.RigColor", stagefx::canonicalRigColor(v), true);
        if (c.text == "righold") t.set("reforce.Dancer.RigHold", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "prism") t.set("reforce.Dancer.Prism", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "fog") t.set("reforce.Dancer.Fog", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "snow" && (v == "on" || v == "1" || v == "off" || v == "0"))
            t.set("reforce.Dancer.Snow", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "snow" && (v == "light" || v == "normal" || v == "heavy")) t.set("reforce.Dancer.SnowRate", v, true);
        if (c.text == "snowdepth" && (v == "dusting" || v == "deep")) t.set("reforce.Dancer.SnowDepth", v, true);
        if (c.text == "droplooks") t.set("reforce.Dancer.DropLooks", stagefx::dropLooksText(*stagefx::parseDropLooks(v)), true);
        if (c.text == "dropflames")
            if (const auto f = stagefx::parseDropFlames(v)) t.set("reforce.Dancer.DropFlames", stagefx::dropFlamesName(*f), true);
        if (c.text == "dancefloorhold") t.set("reforce.Dancer.FloorHold", v, false);
        if (c.text == "dancefloorvibes")
            t.set("reforce.Dancer.FloorVibes", floorVibeListText(parseFloorVibeList(v).value_or(kAllFloorVibes)), true);
        if (c.text == "dancefloormusic") t.set("reforce.Dancer.FloorMusic", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "danceoutline") t.set("reforce.Dancer.Outline", v, false);
        if (c.text == "danceheight") t.set("reforce.Dancer.Height", v, false);
        if (c.text == "dancehuman") t.set("reforce.Dancer.Human", v, false);
        if (c.text == "dancemocap") t.set("reforce.Dancer.Mocap", v, false);
        if (c.text == "dancehair") t.set("reforce.Dancer.Hair", v, false);
        if (c.text == "dancelonghair") t.set("reforce.Dancer.LongHair", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "dancemax") t.set("reforce.Dancer.MaxLive", v, false);
        if (c.text == "nowplaying") t.set("reforce.NowPlaying.Show", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "nowplayingsize") t.set("reforce.NowPlaying.Size", v, false);
        if (c.text == "nowplayingcorner") t.set("reforce.NowPlaying.Corner", v, true);
        if (c.text == "nowplayingswitch") t.set("reforce.NowPlaying.SwitchSeconds", v, false);
        if (c.text == "nowplayingshadow") t.set("reforce.NowPlaying.Shadow", v, false);
        if (c.text == "nowplayingshadowfrom") t.set("reforce.NowPlaying.ShadowFrom", v, false);
        if (c.text == "lyrics") t.set("reforce.Lyrics.Show", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "lyricssize") t.set("reforce.Lyrics.Size", v, false);
        if (c.text == "lyricsposition") t.set("reforce.Lyrics.Position", v, true);
        if (c.text == "lyricsoffset") t.set("reforce.Lyrics.OffsetMs", v, false);
        if (c.text == "lyricsreviewed") t.set("reforce.Lyrics.ReviewedOnly", v == "on" || v == "1" ? "1" : "0", false);
        if (c.text == "saystyle") t.set("reforce.Say.Style", v, true);
        if (c.text == "saytime") t.set("reforce.Say.Time", v, true);
        if (c.text == "saysize") t.set("reforce.Say.Size", v, false);
        return t;
    }
    if (c.type == CommandType::VideoSet) {  // panel toggles saved like the slideshow sliders
        std::string key, val;
        for (char ch : c.text) key.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
        for (char ch : c.arg) val.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
        const bool on = val == "1" || val == "on" || val == "true" || val == "yes";
        const bool off = val == "0" || val == "off" || val == "false" || val == "no";
        if (key == "beatsync" && (on || off)) t.set("reforce.Video.BeatSync", on ? "1" : "0", false);
        if (key == "beatoffset") {
            char* end = nullptr;
            const double ms = std::strtod(val.c_str(), &end);
            if (!val.empty() && !*end && ms >= -200.0 && ms <= 500.0) {
                char b[32];
                std::snprintf(b, sizeof b, "%g", ms);
                t.set("reforce.BeatClock.OffsetMs", b, false);
            }
        }
        if (key == "syphonalpha" && (on || off)) t.set("reforce.Syphon.Alpha", on ? "1" : "0", false);
        if (key == "windowvisuals" && (on || off)) t.set("reforce.Window.VisualsOnly", on ? "1" : "0", false);
        if (key.rfind("lights", 0) == 0)  // room lights (docs/lights.md)
            if (auto e = lightsSettingEntry(key.substr(6), c.arg)) t.set(e->first, e->second, false);
        if (key == "keysimilarity" || key == "keysmoothness") {
            char* end = nullptr;
            const double x = std::strtod(val.c_str(), &end);
            if (!val.empty() && !*end && x >= 1 && x <= 1000) {
                char b[32];
                std::snprintf(b, sizeof b, "%g", x);
                t.set(key == "keysimilarity" ? "reforce.Syphon.KeySimilarity" : "reforce.Syphon.KeySmoothness", b,
                      false);
            }
        }
        if (key.size() > 4 && key.rfind("body", 0) == 0) {  // body tracking (docs/body.md)
            const std::string name = bodySettingKey(key.substr(4));
            if (auto v = bodySettingValue(key.substr(4), c.arg); v && !name.empty())
                t.set(name, *v, key == "bodyquality" || key == "bodyburn");
        }
        if (key == "backdrop") t.set("reforce.Backdrop.Source", off ? std::string() : c.arg, true);
        if (key == "backdropmirror" && (on || off)) t.set("reforce.Backdrop.Mirror", on ? "1" : "0", false);
        if (key == "backdropfit" && (val == "cover" || val == "contain" || val == "stretch"))
            t.set("reforce.Backdrop.Fit", val, true);
        if (key == "backdropopacity") {
            char* end = nullptr;
            const double x = std::strtod(val.c_str(), &end);
            if (!val.empty() && !*end && x >= 0 && x <= 1) {
                char b[32];
                std::snprintf(b, sizeof b, "%g", x);
                t.set("reforce.Backdrop.Opacity", b, false);
            }
        }
        if (key == "spritecolor") {
            if (val == "over" || on) t.set("reforce.MovieSprite.Color", "over", true);
            else if (off) t.set("reforce.MovieSprite.Color", "off", true);
        }
        return t;
    }
    if (c.allLayers || !std::isfinite(c.value)) return t;
    const bool spawner = isSpawnLayer(c.layer);
    char v[32];
    std::snprintf(v, sizeof v, "%g", c.value);
    const std::string prefix = layerName(c.layer);
    switch (c.type) {
        case CommandType::SetSlideshowInterval:
            if (c.value > 0 || (spawner && c.value == 0)) t.set(prefix + ".Slideshow.Interval.Duration", v, false);
            break;
        case CommandType::SetTransitionDuration:
            if (c.value >= 0) t.set(prefix + ".Transition.Duration", v, false);
            break;
        case CommandType::SetSpawnDuration:
            // Dancers: 0 = forever (∞ on the card).
            if (spawner && (c.value > 0 || (c.value == 0 && c.layer == Layer::Dancer))) t.set(prefix + ".Duration", v, false);
            break;
        case CommandType::SetMovieInterval:
            if (c.value >= 0) t.set("reforce.MovieSprite.Slideshow.Interval.Duration", v, false);
            break;
        case CommandType::SetSpriteMix:
            if (!c.flag && c.value >= 0 && c.value <= 1)
                t.set(c.text == "movie" ? "reforce.MovieSprite.Mix" : "reforce.Sprite.Mix", v, false);
            break;
        default: break;
    }
    return t;
}

}  // namespace reforce::engine
