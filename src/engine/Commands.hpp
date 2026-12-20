#pragma once
// Engine command API: the one path by which hotkeys now (and the web UI in
// M5b, architecture §5b) change what plays. Producers on any thread push
// Commands; the render/sim thread drains the queue at the start of each
// simulation step and owns all engine state. Readers get an EngineState
// snapshot copied under a mutex.

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "engine/Look.hpp"
#include "engine/Transition.hpp"

namespace reforce::engine {

enum class CommandType {
    Switch,                 // layer, target (name/next/prev), quick
    Hold,                   // layer or all layers: flag = hold (true) / unhold
    ToggleHold,             // layer or all layers
    SetSlideshowEnabled,    // layer or all layers: flag
    SetSlideshowInterval,   // layer: value seconds (Particle/Sprite/Solid: 0 = the slideshow starts none)
    SetSpawnDuration,       // Particle / Sprite / Solid: value = seconds at full strength (<Type>.Duration)
    SetMovieInterval,       // Sprite: value = seconds between slideshow movie sprites (0 = none)
    SetSpriteMix,           // Sprite: text = "sprite" (image sprites) | "movie" (movie and live sprites),
                            // value = Mix 0..1 (flag: value is a nudge added to the current Mix)
    SetTransitionDuration,  // layer: value seconds (slideshow transitions)
    SetBlendMode,           // layer: text = mode name
    SetTheme,               // text = theme name ("(Standard)" = all)
    SetCrossfader,          // layer: value = weight 0..1 (holds the transition at that weight)
    ReleaseCrossfader,      // layer
    Kill,                   // Particle / Sprite / Solid layer: fade every live one out over Transition.Duration.Quick;
                            // Union: clear (Director::clearUnion)
    // Video (Phase 5F). `videoTarget` = the color layer or a sprite.
    VideoStart,             // text = source ("file:PATH", "camera[:ID]", "syphon:NAME", or a video library name)
    VideoStop,              // color layer: fade out over its crossfade; sprites: fade every video sprite out
    VideoSet,               // text = key (engine::applyVideoSetting), arg = value
    VideoHold,              // movie sprites: loop until stopped (session only)
    ObjectParam,            // value 0..1 (flag: sweep to the other end over `seconds`; < 0 the default)
    // Look (engine/Look.hpp): text = look key ("thinlines", ...) with arg = value, or an
    // operation: "ab" (A/B toggle), "preset" (arg gforce|right), "reset" (arg = key or "" for all),
    // "save" (arg = key or ""; handled by the web server, which writes settings.json),
    // "saved" (arg = KEY=VALUE: the value now in settings.json).
    Look,
    // Rhythm (PLAN 5O): text = key, arg = value. Keys (engine::validateBeatSetting):
    //   phrasenow (a phrase starts now), phrasenudge N (bars, +-), phrasebars N, phraseauto on|off,
    //   quantize / quantizemanual / quantizespawn off|beat|bar|phrase, kickzoom X, kickrotate DEG, kickdecay MS,
    //   dropswitch on|off.
    BeatSet,
    // Sprite: text = the hidden sprites (reforce.Sprite.Hidden, engine::parseIdList), the whole list.
    // Queued by the web server after the control panel's Review images saved it; not a text command.
    SetSpriteHidden,
    // MilkDrop presets (app/MilkLayer, docs/milkdrop-design.md): text = op, arg = value. Ops (engine::validateMilkDrop):
    //   play NAME (a preset by name: the first whose name contains NAME, case ignored), review NAME (as play, at once
    //   with a short crossfade: the panel's preset browser), decide keep|reject|clear:NAME (Peter's pass / fail, already
    //   saved to decisions.json by the web server: the layer's list follows), next, prev, random, off,
    //   opacity 0..1, fade SECONDS (preset crossfades), auto SECONDS (a random preset every so often; 0 = off),
    //   every SECONDS / for SECONDS (the Director brings MilkDrop about every so often, for so long; 0 = never),
    //   rescan (read the presets folder again), pick mine|passed|all (Peter's passes, the screening's, every one),
    //   and the choices where MilkDrop, projectM and reforce differ: hue fshader|full, halfpixel on|off,
    //   blurrange spread|flat, precision 8bit|16bit, wavealpha milkdrop|projectm, noisevol milkdrop|projectm,
    //   wrap milkdrop|projectm, dots milkdrop|projectm, vectors milkdrop|projectm, math fast|exact, clock global|preset,
    //   audio, code, decay, mesh, edges, waves, colors, vol milkdrop|projectm (saved: reforce.MilkDrop.*),
    //   key on|off (MilkDrop keyed over the camera backdrop and in the Syphon alpha), keying on|off:NAME (one preset
    //   keyed again or kept solid, already saved to keying.json by the web server), body white|wave|off (the tracked
    //   silhouette and hand trails painted into MilkDrop's picture), nanreset on|off (a NaN in a preset's variables
    //   back to 0: milk::FrameInput::nanReset).
    MilkDrop,
};

enum class VideoTarget { Layer, Sprite };

enum class SwitchTarget { Name, Next, Previous };

struct Command {
    CommandType type = CommandType::Switch;
    Layer layer = Layer::WaveShape;
    bool allLayers = false;
    SwitchTarget target = SwitchTarget::Next;
    std::string text;   // config name / blend mode / theme
    double value = 0;
    bool flag = false;
    bool quick = true;  // Switch: Transition.Duration.Quick (manual) vs the slideshow duration
    double seconds = -1;  // Switch: explicit morph duration (>= 0; 0 = cut) overriding `quick`; < 0 = unset
    VideoTarget videoTarget = VideoTarget::Layer;  // VideoStart / VideoStop
    std::string arg;      // VideoSet: value

    static Command switchTo(Layer l, std::string name, bool quick = true);
    // Switch with an explicit morph duration (0 = cut), like G-Force's scripted
    // StartConfig(type, name, morphSecs) / SetFlowField(name, union, morphSecs).
    static Command morphTo(Layer l, std::string name, double seconds);
    static Command next(Layer l, bool quick = true);
    static Command previous(Layer l, bool quick = true);
    static Command hold(Layer l, bool on);
    static Command holdAll(bool on);
    static Command toggleHold(Layer l);
    static Command toggleHoldAll();
    static Command slideshow(Layer l, bool on);
    static Command slideshowAll(bool on);
    static Command interval(Layer l, double seconds);
    static Command transitionDuration(Layer l, double seconds);
    static Command spawnDuration(Layer l, double seconds);  // Particle / Sprite / Solid
    static Command movieInterval(double seconds);           // movie sprites
    static Command spriteMix(bool movie, double value, bool relative = false);  // PLAN 5K
    static Command blendMode(Layer l, std::string mode);
    static Command theme(std::string name);
    static Command crossfader(Layer l, double weight);
    static Command releaseCrossfader(Layer l);
    static Command kill(Layer l);  // Particle / Sprite / Solid
    static Command videoStart(VideoTarget target, std::string source);
    static Command videoStop(VideoTarget target);
    static Command videoSet(std::string key, std::string value);
    static Command beatSet(std::string key, std::string value);
    static Command milkDrop(std::string op, std::string value = {});
    static Command videoHold();
    // The objects' parameter (PARAM): value 0..1 at once, or flag: sweep to the other end over `seconds`.
    static Command objectParam(double value, bool sweep, double seconds = -1);
    static Command look(std::string keyOrOp, std::string value = {});
    static Command spriteHidden(std::string idList);
};

const char* videoTargetName(VideoTarget t);  // "layer" / "sprite"

std::string describe(const Command& c);
// settings.json entries that make a slideshow setting change permanent (interval,
// transition, Particle/Sprite duration, movie interval); empty for other
// commands and for values the engine would ignore. The web server saves these.
PrefsTable slideshowSaveEntries(const Command& c);
// Rhythm settings (CommandType::BeatSet): "" when `key` = `value` is valid, else why not.
std::string validateBeatSetting(const std::string& key, const std::string& value);
// MilkDrop (CommandType::MilkDrop): "" when `op` with `value` is valid, else why not.
std::string validateMilkDrop(const std::string& op, const std::string& value);
// "" when a Look command's key/value/operation is valid, else the error.
std::string validateLook(const Command& c);

// Text form (CLI scripting / debugging; the web UI will post JSON):
//   next:LAYER  prev:LAYER  switch:LAYER:NAME  slide:LAYER:NAME (slideshow duration)
//   morph:LAYER:SECS:NAME (explicit morph duration, 0 = cut; switch:union:NAME first to give the
//   next FlowField morph a Union)
//   hold:LAYER|all  unhold:LAYER|all  togglehold:LAYER|all  slideshow:LAYER|all:on|off
//   interval:LAYER:SEC  duration:LAYER:SEC  blend:LAYER:MODE  theme:NAME
//   kill:union (clear: no pending Union; a Union blend morphs to the plain field)
//   kill:sprite:images|movies (one kind only)  nextmovie:sprite (next from the movie shuffle)
//   life:particle|sprite|solid:SEC (seconds at full strength)  movieinterval:sprite:SEC (0 = no movie sprites)
//   spritemix:sprite|movie:W (sprite Mix 0..1 of image / movie+live sprites; +W / -W nudges the current one)
//   fader:LAYER:W  release:LAYER
//   Particles/Sprites: switch:particle:NAME starts one (manual: fade-in over
//   Transition.Duration.Quick), start:particle:NAME is a scripted start (like
//   G-Force's StartParticle: the regular Transition.Duration), next:particle
//   starts the next of the playlist (quick), kill:particle|sprite fades all out
//   over Transition.Duration.Quick. Solids (PLAN 5L.4) work like particles:
//   switch:object:NAME, next:object, kill:object (Objects: solids and organics).
//   Video (Phase 5F): video:layer:SOURCE plays SOURCE on the color video layer
//   (crossfade), video:sprite:SOURCE starts it as a movie/live sprite;
//   SOURCE = file:PATH | camera[:ID] | syphon:NAME | a name from the video
//   library. videostop:layer|sprite. videohold (movie sprites loop until stopped). videoset:KEY:VALUE (opacity, blend, fit,
//   order, key, keycolor, tolerance, softness, threshold, crossfade, loop,
//   rate, offset, syphon; engine/VideoComposite.hpp).
//   Look (engine/Look.hpp): look:KEY:VALUE (thinlines gforce|smooth, intensity gforce|hq,
//   flowrounding fixed16|nearest|floor|point|fixed256, flowprecision double|float32, aa on|off;
//   settings keys work too), look:ab, look:preset:gforce|right, look:reset[:KEY], look:save[:KEY].
std::optional<Command> parseCommand(const std::string& text, std::string* error = nullptr);

class CommandQueue {
public:
    void push(Command c) {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.push_back(std::move(c));
    }
    std::vector<Command> drain() {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Command> out;
        out.swap(queue_);
        return out;
    }

private:
    std::mutex mutex_;
    std::vector<Command> queue_;
};

struct LayerState {
    Layer layer = Layer::WaveShape;
    std::string current;      // config shown (the "from" side during a transition)
    std::string target;       // incoming config ("" when none)
    bool pending = false;     // incoming config still being prepared (FlowField build)
    bool transitioning = false;
    double progress = 0;      // 0..1 of the running transition
    double weight = 0;        // Transition.Function(progress), or the crossfader value
    bool crossfaderHeld = false;
    int morphDepth = 0;       // WaveShape: 1 = morph, 2 = morph from an interrupted morph
    bool slideshowEnabled = true;
    bool held = false;
    double interval = 0;            // Slideshow.Interval.Duration (s)
    double transitionDuration = 0;  // Transition.Duration (s)
    double nextSwitchIn = -1;       // seconds until the slideshow switches (-1: not scheduled)
    std::string blendMode;
    std::vector<std::string> blendModes;
    std::size_t playlistSize = 0;
    std::string unionName;    // FlowField: Union shaping the current transition
    bool unionDue = false;    // FlowField: next transition takes the next Union
    std::vector<std::string> alive;  // Particle / Sprite: live instances (spawn order)
    double spawnDuration = 0;        // Particle / Sprite: <Type>.Duration (s at full strength)
    double movieInterval = -1;       // Sprite: movie sprite interval (0 = none; -1 = n/a)
    double spriteMix = 0;            // Sprite: image sprites' Mix (reforce.Sprite.Mix)
    double movieSpriteMix = 0;       // Sprite: movie / live sprites' Mix (reforce.MovieSprite.Mix)
    double nextMovieIn = -1;         // Sprite: seconds until the next slideshow movie sprite (-1: none due)
    std::size_t moviePlaylistSize = 0;  // Sprite: movies in the movie shuffle (not in playlistSize)
};

// Frame-time stats for the web UI (Phase 5D; filled by the app, empty offline).
struct PerfState {
    bool valid = false;
    std::uint64_t frames = 0, hitches = 0, renderAllocs = 0;
    double workP50 = 0, workP99 = 0, workMax = 0;  // max(cpu, gpu) per frame, ms
    double gpuP99 = 0, budgetMs = 0, displayHz = 0;
    std::vector<double> histEdges;    // ms
    std::vector<std::uint32_t> hist;  // histEdges.size() + 1 counts
    std::string lastHitch;
};

// Audio meters for the web UI (Phase 5C.5): the analyzer's scalars at the last
// published step; valid = audio is being analyzed (false with --no-audio).
struct AudioState {
    bool valid = false;
    double level = 0, bass = 0, energy = 0;  // G-Force scene variables
    double mid = 0, treble = 0, beat = 0;    // reforce extensions (scene variables)
    double tempo = 0;                        // TEMPO, BPM (0 = unsure)
    // Ableton Link (Phase 5H).
    bool linkEnabled = false;                // Link running (reforce.Link.Enabled)
    bool linkListening = false, linkJoining = false;  // follow mode (sync::LinkSnapshot)
    int linkPeers = 0;
    bool linkOn = false;                     // >= 1 peer: LINK_* valid, BEAT/TEMPO may follow Link
    double linkBpm = 0, linkBeat = 0, linkPhase = 0, linkQuantum = 4;
};

// Video (Phase 5F) for the web UI: the color layer and the video sprites.
struct VideoState {
    bool layerActive = false;         // a source is shown (or fading in/out)
    std::string layerSource;          // label of the current (or outgoing) source
    std::string layerIncoming;        // label of the source fading in ("" = none / fading out)
    std::string layerPending;         // opened, waiting for its first frame (or a Syphon server)
    std::string layerWaiting;         // what a source that shows nothing waits for (camera permission, Syphon server, ...)
    std::string layerSpec;            // source spec of the shown source ("file:...", "camera:...", ...)
    double crossfade = -1;            // 0..1 while a crossfade runs, else -1
    int width = 0, height = 0;        // shown source
    double fps = 0, duration = 0;     // files
    double decodeMsAvg = 0, decodeMsMax = 0;
    std::uint64_t decoded = 0, dropped = 0;
    std::string blend = "normal", fit = "cover", order = "over", key = "none", keyColor = "#00ff00";
    double opacity = 1, threshold = 0.1, tolerance = 0.15, softness = 0.1, crossfadeSeconds = 1, rate = 1,
           offset = 0;
    bool loop = false, toSyphon = true;
    std::vector<std::string> sprites;  // video sprites alive (movie + live)
    bool spritesHeld = false;          // "loop until stopped" active
    bool beatSync = true;              // reforce.Video.BeatSync (videoset beatsync)
    std::string spriteColor = "off";  // reforce.MovieSprite.Color: off | over (videoset spritecolor)
    bool syphonAlpha = true;           // reforce.Syphon.Alpha (videoset syphonalpha)
    bool windowVisuals = false;        // reforce.Window.VisualsOnly (videoset windowvisuals)
    // Room lights (reforce.Lights.*, docs/lights.md; videoset lights / lightsbrightness / ...).
    bool lightsAvailable = false;      // this instance may drive them (not offline / a test instance without --lights)
    bool lightsOn = false;
    double lightsBrightness = 1, lightsSaturation = 1.3, lightsFloor = 0, lightsSmoothing = 0.3;
    std::string lightsState = "off";   // live: off | not paired | connecting | streaming | error
    std::string lightsMessage, lightsDevice;  // live
    int lightsPanels = 0;              // live
    double lightsHz = 0;               // live: packets a second
    double lightsPulse = 0, lightsPulseTiming = 40;
    bool lightsPulsing = false;        // live: the pulse runs (on, beat clock confident)
    double lightsSide = 150;           // the panels' side length (layout units)
    std::vector<double> lightsLayout;  // per panel x, y, o (layout units, y up; degrees)
    std::string lightsColors;         // live: per panel "rrggbb", as last sent
    double keySimilarity = 80, keySmoothness = 50;  // reforce.Syphon.KeySimilarity / KeySmoothness (OBS units)
    // Camera backdrop (reforce.Backdrop.*, docs/backdrop.md; videoset backdrop / backdropmirror / backdropfit /
    // backdropopacity).
    bool backdropOn = false;           // a source is set (the Syphon output is opaque)
    std::string backdropSpec;          // its source spec
    std::string backdropSource, backdropPending, backdropWaiting;  // shown / opening / waiting for (labels)
    double backdropLevel = 0;          // fade 0..1 (live)
    bool backdropMirror = false;
    std::string backdropFit = "cover";
    double backdropOpacity = 1;
    int backdropWidth = 0, backdropHeight = 0;
    // Body tracking (reforce.Body.*, docs/body.md; videoset body<key>).
    bool bodyTrack = false, bodyShow = false, bodySync = true;
    std::string bodyQuality = "balanced", bodyBurn = "off";
    double bodyFront = 0, bodyBurnAmount = 0.5, bodyTrails = 0, bodyTrailWidth = 8;
    bool bodyRunning = false, bodyMask = false;  // live: the tracker runs (tracking on and a backdrop) / a mask is in
    double bodyPresence = 0, bodyFps = 0, bodyMs = 0;  // live
    double bodyMaskMs = 0, bodyPoseMs = 0, bodyCamFps = 0;  // live: Vision time each, backdrop frames per second
    int bodyJoints = 0;                                // live: joints seen (smoothed weight > 0.5)
    std::string bodyError;
    std::string beatSource = "none";   // beat clock: link | audio | none (sync/BeatClock.hpp)
    bool beatConfident = false;
    double beatBpm = 0, beatLock = 0;
    double beatOffsetMs = 0;           // reforce.BeatClock.OffsetMs (videoset beatoffset): beats this much earlier
    bool beatFlash = false;            // sync test flash (videoset beatflash; not saved)
    bool audioFlash = false;           // ... on the kicks heard (videoset beatflash audio)
    std::vector<std::string> beatSprites;  // per synced movie: "name: rate 1.10x, phase +0.01 beat"
    std::string lastError;
};

// MilkDrop presets (app/MilkLayer) for the web UI.
struct MilkState {
    bool available = true;      // the layer could be made (Metal); false: `problem` says why
    bool on = false;            // a preset shows (or fades)
    std::string preset;         // the preset shown (the incoming one while a crossfade runs)
    std::string folder;         // its folder below the presets folder ("Drawing/Trails")
    std::string loading;        // a preset being prepared on the worker ("" = none)
    std::string problem;        // the last load's problem, shaders that stayed fixed-function, missing textures
    double crossfade = -1;      // 0..1 while a crossfade runs, else -1
    double opacity = 1, fade = 2.5, autoSeconds = 0, fadeBeats = 4;
    std::string sync = "phrase", manualSync = "beat", onDrop = "switch", transition = "melt";
    std::string key = "on", body = "white";  // reforce.MilkDrop.Key, .Body
    bool nanReset = true;                    // reforce.MilkDrop.NanReset
    std::string rel;            // the preset shown, below the presets folder ("" = none)
    bool noKey = false;         // ... kept out of the key (keying.json)
    double nextIn = -1;         // seconds to the next auto switch (-1 = none)
    int presets = -1;           // presets found (-1 = not scanned yet)
    std::string dir;            // the presets folder
    double cpuMs = 0, gpuMs = 0;  // last frame: preset code; Metal encode (CPU side)
    std::string pick = "mine", hue = "fshader", blurRange = "spread", precision = "16bit";
    std::string waveAlpha = "milkdrop", noiseVolume = "milkdrop", wrap = "milkdrop", dots = "milkdrop";
    std::string vectors = "fixed", math = "fast", clock = "preset", waveModes = "bright";
    std::string audio = "fixed", code = "milkdrop", decay = "fixed", mesh = "milkdrop", edges = "milkdrop", waves = "milkdrop", colors = "fixed", vol = "projectm";
    bool halfPixel = false;
    int passed = -1;              // presets Next / Random / Auto pick from (-1 = no screening file)
    int mine = 0;                 // presets Peter passed in the browser (decisions.json "keep")
    // The Director's stretches (Director::runMilk): every / for in seconds; directed: a stretch is on; showNextIn:
    // seconds to the next one (-1 = none armed), showEndsIn: to the end of this one (-1 = none).
    double every = 0, forSeconds = 120, showNextIn = -1, showEndsIn = -1;
    bool directed = false;
    std::string showWaits;        // why a due stretch waits ("" = it doesn't)
};

// Rhythm (PLAN 5O) for the web UI: phrases (sync/PhraseClock.hpp), quantize choices, kick zoom.
struct RhythmState {
    bool phraseOn = false;              // the beat clock has a source
    int bars = 16;                      // bars per phrase (reforce.Phrase.Bars)
    double quantum = 4;
    double phrase = 0;                  // running phrase count (live)
    int barInPhrase = 0;                // 0 .. bars-1 (live)
    double bpm = 0;                     // beat clock tempo (live; the panel runs the bar on between reports)
    std::string how = "none";           // where the phrase origin comes from: none | auto | manual | deck
    int deck = -1;                      // how == deck: rekordbox deck 0..3
    bool deckStarts = true;             // reforce.Phrase.DeckStarts
    std::string decks;                  // deck starts status line (live; "" = no rkbx_link data)
    std::string deckInputs;             // "rkbx_link ✓ · MIDI DDJ-1000" ("" = deck starts off)
    bool nowPlaying = false;            // reforce.NowPlaying.Show
    double nowPlayingSize = 100;        // reforce.NowPlaying.Size (%)
    std::string nowPlayingCorner = "bl";
    double nowPlayingSwitch = 3;        // reforce.NowPlaying.SwitchSeconds
    double nowPlayingShadow = 0.8, nowPlayingShadowFrom = 0.55;  // reforce.NowPlaying.Shadow / ShadowFrom
    std::string nowPlayingLine;         // what it shows (live): "deck 2 · ARTIST – TITLE · 2003 + vocal ..."
    bool lyrics = false;                // reforce.Lyrics.Show
    double lyricsSize = 100;            // reforce.Lyrics.Size (%)
    std::string lyricsPosition = "bottom";
    double lyricsOffsetMs = 0;          // reforce.Lyrics.OffsetMs
    bool lyricsReviewedOnly = false;    // reforce.Lyrics.ReviewedOnly
    std::string lyricsLine;             // live: "deck 2 · ARTIST – TITLE · line 12 of 38" / which decks have lyrics
    std::string lyricsLibrary;          // "12 songs in ..." / what went wrong
    std::string say;                    // the message showing ("" = none; engine/Say, docs/say.md)
    std::string sayStyle = "big";       // reforce.Say.Style
    std::string sayTime = "30";       // reforce.Say.Time
    double saySize = 100;               // reforce.Say.Size (%)
    std::string sayLine;                // live: "big, 6 s left" / "over your head" / "no head: shown big (...)"
    double confidence = 0;              // auto: how clear the peak is (live)
    bool autoAlign = true;              // reforce.Phrase.AutoAlign
    std::string quantize = "bar", quantizeManual = "beat", quantizeSpawn = "off";
    double kickZoom = 0, kickRotate = 0, kickDecayMs = 120;
    double kick = 0;                    // the kick pulse now, 0..1 (live)
    bool breakdown = false;             // drops (PLAN 5O.5, live)
    double build = 0, drop = 0;
    int drops = 0;
    bool dropSwitch = false;            // reforce.Drop.Switch
    // The last drops fired live, newest first (live; beatset dropverdict ID=...).
    struct RecentDrop {
        int id = 0;
        std::string artist, title;  // "" without rkbx_link
        double position = -1;       // seconds into the song (-1: unknown)
        double epoch = 0;           // when (wall clock, s since 1970)
        std::string verdict;        // "" | "false" | "right" | "maybe"
    };
    std::vector<RecentDrop> recentDrops;
    // Good mixes saved this session, newest first (the favorites bar's ♥ Good mix; beatset goodmix / goodmixundo ID).
    struct GoodMixRow {
        std::string id;
        double epoch = 0;
        std::string text;   // "Artist – Title → Artist – Title"
        bool undone = false;
    };
    std::vector<GoodMixRow> goodMixes;
    std::string goodMixNote;            // why the last press saved nothing ("" = it saved)
    double goodMixNoteEpoch = 0;
    // Guests' hearts (sync/LiveMarks hearts.jsonl, earlier nights too): one guest's hearts close together as one row,
    // newest first.
    struct HeartRow {
        double first = 0, last = 0;  // epochs
        std::string name;
        int count = 0, gems = 0;
        bool vip = false;
        std::string artist, title;
    };
    std::vector<HeartRow> hearts;
    // Dancers (PLAN 5P): the Dancers card's settings and who is dancing what (live).
    bool danceFloor = true;
    std::string danceRandom = "all";  // reforce.Dancer.RandomStyles (beatset dancerandom)
    bool guests = false;              // reforce.Guests.Enabled (beatset guests)
    double guestMinutes = 30;         // reforce.Guests.Minutes (beatset guestminutes)
    std::string guestHeartStyle = "gem";  // reforce.Guests.HeartStyle (beatset heartstyle): gem | soap | random
    bool guestQr = false;             // reforce.Guests.Qr (beatset guestqr): the QR code to the guest page, upper left
    // The heart meter (engine/HeartMeter.hpp; beatset heartmeter, heartmetershow, heartmeterneed, heartmeterreward):
    // its settings, and live: the hearts in it now, seconds of cooldown left (0: none).
    bool heartMeter = true;
    std::string heartMeterShow = "fade";
    int heartMeterNeed = 6;
    std::string heartMeterReward = "ball,drone";  // what it brings (heartmeter::bringsName)
    double heartMeterHearts = 0;
    double heartMeterCooldown = 0;
    bool danceHidden = false;         // beatset dancehide (session only)
    bool danceBall = false;           // beatset mirrorball (session only)
    bool danceFog = false;            // beatset fog (session only)
    bool danceSnow = false;           // beatset snow on|off (saved: reforce.Dancer.Snow)
    std::string danceSnowRate = "normal";  // beatset snow light|normal|heavy (saved: reforce.Dancer.SnowRate)
    std::string danceSnowDepth = "dusting";  // beatset snowdepth dusting|deep (saved: reforce.Dancer.SnowDepth)
    bool danceDrone = false;          // beatset drone (session only)
    std::string danceDroneShot;       // the drone's shot now ("" while it is not flying)
    bool danceDroneBust = false;      // beatset dronebust: it follows a dancer busting a move (session only)
    bool danceDroneHearts = false;    // beatset droneheart: it glances at whoever sends a heart (session only)
    bool danceDroneSwap = false;      // beatset droneswap: its view is the frame, the stage camera's in the picture
    std::string danceDropLooks = "co2sparks";  // reforce.Dancer.DropLooks (beatset droplooks): "none" or a comma list
    std::string danceDropLook;        // the last drop's looks, a comma list ("co2chase,flamewave"; "" none yet)
    std::string danceDropFlames = "off";  // reforce.Dancer.DropFlames (beatset dropflames): off | sometimes | every
    bool danceStage = false;          // someone is dancing (the floor's things work only then)
    std::string danceBallColor = "white";  // reforce.Dancer.BallColor (beatset ballcolor)
    bool danceLasers = false;         // beatset lasers (session only)
    bool danceSheets = false;         // beatset sheets (session only)
    bool danceLasersByDrop = false;   // ... on because of a drop (off at the end of its run)
    bool danceSheetsByDrop = false;
    bool dancePrism = false;          // beatset prism (reforce.Dancer.Prism): every drop fires the prism
    bool dancePrismFiring = false;    // ... its moment running
    bool danceRig = false;            // beatset rig: the lighting rig coming down or in its show (session only)
    std::string danceRigPhase;        // gone, lowering, show, closing, raising
    std::string danceRigShape;        // beatset rigshape (reforce.Dancer.RigShape): halo, rect
    std::string danceRigColor;        // beatset rigcolor (reforce.Dancer.RigColor): looks, white, lasers
    bool danceRigHold = true;         // beatset righold (reforce.Dancer.RigHold): its show until off (else 16 bars)
    bool danceRigHeart = false;       // the rig out now is the heart meter's (timed; pressing the button takes it over)
    std::string danceLaserColor = "green";  // reforce.Dancer.LaserColor (beatset lasercolor)
    bool danceLaserDrops = false;     // beatset laserdrops (session only)
    int danceLaserDropBars = 0;       // bars left of lasers a drop turned on (0: none running)
    bool danceBubbles = false;        // beatset bubbles (session only)
    // Winter and Christmas (engine/Winter; Peter 2026-12-18, prototypes; session only): beatset xmastree,
    // stringlights, gifts, snowman, dancewinter (on / off), the bulbs (multi | warm); christmas (on / off: all at once,
    // with snow; the panel's Christmas button is lit while they all are on).
    bool danceTree = false, danceStringLights = false, danceGifts = false, danceSnowman = false, danceWinterHats = false;
    std::string danceTreeBulbs = "multi", danceStringBulbs = "multi";
    std::vector<std::string> danceToonFlatNames;  // every cutout in the folder (the panel's Each toon)
    std::vector<std::string> danceToonFlatPerformers;  // whose loop each name is (loops of one: either/or)
    std::vector<std::string> danceToonFlatOn;     // those out (or asked for while loading)
    bool danceToonFlats = false;      // beatset toonflats: flat toon dancers out (or loading; a prototype, session only)
    // Circus tricks (engine/Circus; the panel's Circus card, Peter 2026-12-19): what runs ("poi (Dex), hoop"; "":
    // none) and why the last start failed ("" when it didn't).
    std::string danceCircus, danceCircusError;
    // Who is on stage, for the panel's Send off / Block buttons: id (beatset dancerleave ID), name, guest id.
    struct DanceRun {
        std::uint32_t id = 0;
        std::string name, guest;
        bool leaving = false;
        bool bustMove = false;  // busting a move (beatset dancebust), asked or on
        double tagged = 0;      // a guest's last tap on the page (check-in, message, request, social), ms since 1970; 0: none
        std::string vip;        // the VIP section (beatset dancevip): "in", "going in", "going out" or ""
        bool child = false;     // a child (Age): no bottle service
    };
    std::vector<DanceRun> danceRuns;
    // Past stream guests (web/GuestBook) for the Dancers card, newest first, blocked ones left out.
    struct PastGuest {
        std::string id, label, style;
        double seen = 0;  // ms since 1970
        std::string family;  // their family's id ("" = none): Bring on brings the whole family
    };
    std::vector<PastGuest> guestBook;
    // reforce.Guests.Blocked (beatset guestsblocked ID,ID,...): guests never put on stage; names where known.
    std::vector<std::pair<std::string, std::string>> guestsBlocked;
    std::string guestStatus;          // "" (off / not polled yet), "ok", or the last error
    int guestArrivals = 0;            // check-ins picked up since reforce started
    double danceLighting = 0.75, danceOutline = 2, danceHeight = 0.24, danceHuman = 1;
    double danceMocap = 1.0;   // reforce.Dancer.Mocap (beatset dancemocap)
    double danceHair = 1.0;    // reforce.Dancer.Hair (beatset dancehair)
    bool danceLongHair = true;  // reforce.Dancer.LongHair (beatset dancelonghair): long hair bends
    std::string danceTry;      // the mocap move being tried (beatset dancetry), its id; "" = none
    double danceReflection = 0.35;  // reforce.Dancer.Reflection (beatset dancereflect)
    // The disco floor's vibes (engine/FloorVibes): Floor lights, hold, the ones in rotation, music events, and the
    // vibe showing now (its name) and whether it was picked by hand (beatset dancevibe).
    double danceFloorLights = 0.9;    // reforce.Dancer.FloorLights (beatset dancefloorlights)
    int danceFloorHold = 8;           // reforce.Dancer.FloorHold (beatset dancefloorhold)
    std::string danceFloorVibes = "all";  // reforce.Dancer.FloorVibes (beatset dancefloorvibes)
    bool danceFloorMusic = false;      // reforce.Dancer.FloorMusic (beatset dancefloormusic)
    std::string danceVibe;            // the vibe now ("wash")
    bool danceVibeForced = false;     // picked by hand (beatset dancevibe NAME; auto = back to the rotation)
    int danceMax = 5;  // reforce.Dancer.MaxLive
    std::vector<std::string> dancing;   // "Name (style): routine"
};

struct EngineState {
    double simTime = 0;
    std::uint64_t simSteps = 0;
    double simRate = 60;
    double objectParam = 0, objectParamTarget = 0;  // PARAM now and where it is heading (the Objects card)
    double displayFps = 0;   // measured presented frames/s (filled by the app for the web UI; 0 = unknown)
    std::string theme = "(Standard)";
    std::vector<std::string> themes;
    std::vector<LayerState> layers;  // WaveShape, ColorMap, FlowField, Union
    std::vector<std::string> recentLog;  // last switches / messages
    PerfState perf;
    AudioState audio;
    VideoState video;
    LookState look;
    RhythmState rhythm;
    MilkState milk;
};

// Latest-snapshot holder shared between the sim thread and readers.
class StateBox {
public:
    void publish(const EngineState& s) {
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = s;
    }
    // Render thread (Phase 5D): never waits. Swaps `s` in when no reader holds
    // the lock (s then holds the previous state, to be refilled in place);
    // returns false (nothing published) when a reader is copying right now.
    bool tryPublish(EngineState& s) {
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) return false;
        std::swap(state_, s);
        return true;
    }
    EngineState snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return state_;
    }

private:
    mutable std::mutex mutex_;
    EngineState state_;
};

}  // namespace reforce::engine
