#pragma once

#include "animation/PhAnimationBinding.hpp"
#include "animation/PhTimeline.hpp"
#include "animation/PhTimelineTake.hpp"
#include "core/PhDrift.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhScenePlayer.hpp"

#include <compare>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class PhAnimationHost;
class PhTransportProvider;
class PhObject;
class PhScene;

/**
 * @brief Scene-side timeline playback core: the conductor
 *
 * Owns a PhTimeline and a playhead. evaluate() samples each Animation track
 * and writes its {path,value} pairs onto the track's target via reflection,
 * toggles Activation targets, and conducts the players that Audio / Media
 * clips name. Scene- and component-agnostic so 2D/3D/graph hosts share it.
 *
 * **Players are started on the clock, not told to play.** A playing timeline
 * reads its time off a clock (setClock; the hosts give it the mix clock) and
 * hands every clip a moment on that clock to start at (PhTransport::playAt), a
 * little ahead of when it is due -- so clips that start together start on the
 * same sample, whichever frame the timeline happened to notice them in.
 *
 * **Starting is cue, then go.** play() first cues the players the playhead is
 * over and waits until they are ready (or a timeout), then starts them all on
 * one moment. A timeline that is not playing keeps its players cued where the
 * playhead is, so a later play() has nothing to wait for.
 *
 * **Chasing.** Given a chase (setChase) -- where an outside clock, a timecode,
 * puts the timeline -- it follows that instead of its own commands: parked
 * where the code is while the code stands still, started on the moment the
 * code reaches its beginning, and started again where the code is when the two
 * drift further apart than the tolerance. Running the other way it parks too:
 * the players cannot play backwards.
 *
 * **Markers** fire when the playhead plays through them, loops included -- not
 * when it is put past them. Each is written to a log a reader asks for by
 * sequence number (markersSince), so one in another thread misses none. One
 * with a duration is a range: it fires as the playhead plays into it, also from
 * within, and again as it is no longer in there, however that came about.
 *
 * A marker may stop the timeline or have it go on from another (its action).
 * It does so when it is played up to: not where the timeline is started, so
 * that playing on from one that stopped it goes on, and not while chasing. No
 * clip past it is handed a start before.
 *
 * **Recording** takes down what is done to the properties its `record` tracks
 * key: one that something else than the timeline changes is let go -- its keys
 * do not play until the timeline jumps, loops or stops -- and what it does
 * until then is a take (PhTimelineTake), which plays from then on. The rest
 * play as they are. The takes are the host's to put into its timeline.
 *
 * **A timeline within a timeline.** A clip may name another timeline, which is
 * then played as a part of this one (Part): on this one's clock and at its
 * speed, from the clip's beginning to its end. Before, between and after its
 * parts it rests: it leaves the properties it keys to whoever sets them, so
 * parts that follow each other can animate the same objects. What it activates
 * is not active then. One that would play itself, through others, is not
 * played.
 *
 * **Clips of an Animation.** A track may have an Animation play its clips, at
 * the timeline's time and not its own, over what it does by itself
 * (PhAnimationHost::direct): so a timeline has a character wave that stands or
 * walks otherwise. It goes on by itself when the clip is over, or the timeline.
 *
 * **A scene within a timeline.** A clip may name another scene (its id), open
 * beside this one: it is started from its beginning where the clip begins, and
 * stopped where the clip ends. It runs by itself, on its own thread.
 *
 * Commands (play / pause / cue / playAt) say what is wanted; evaluate(), which
 * has the scene, does it. Players are looked up by object id on every evaluate
 * rather than held, so one deleted under the timeline is simply not there.
 */
class PH_API PhTimelinePlayer : public PhTransport {
public:
  // A clock in seconds. The timeline and the players it starts must share it.
  using Clock = std::function<double()>;
  // How many quarters the music has counted by a moment of that clock
  // (PhMusicalClock::counted).
  using Count = std::function<double(double)>;

  // Where an outside clock puts the timeline: at `time` (seconds) on `clock`
  // (the timeline's own clock), moving at `speed`; or standing still.
  struct Chase {
    double time = 0.0;
    double clock = 0.0;
    double speed = 1.0;
    bool running = false;
  };
  // Asked on every evaluate; empty while there is no outside clock to follow,
  // and the timeline then stays as it is.
  using ChaseSource = std::function<std::optional<Chase>()>;

  struct Marker {
    uint64_t sequence = 0;
    std::string name;
    double time = 0.0; // on the timeline
    // Of a range, whose end this is when it `ends`.
    double duration = 0.0;
    bool ends = false;
  };

  PhTimelinePlayer() = default;

  PhTimeline &timeline() { return _timeline; }
  const PhTimeline &timeline() const { return _timeline; }
  void setTimeline(PhTimeline timeline);
  // Another's timeline (an asset's), played instead of its own while set.
  void setTimelineOverride(std::shared_ptr<const PhTimeline> timeline);
  const PhTimeline &activeTimeline() const {
    return _timelineOverride ? *_timelineOverride : _timeline;
  }

  // What a playing timeline counts on. Unset, it counts what advance() is
  // given -- enough for animation, but players started on it are started on a
  // clock they do not share.
  void setClock(Clock clock);
  // Moves the playhead only on a timeline that has no clock of its own.
  void advance(double deltaTime);

  double time() const { return _time; }
  void setTime(double time) { seek(time); }

  // Follow an outside clock. Null stops following (the timeline stays where it
  // got to). Drift up to `tolerance` seconds is let be.
  void setChase(ChaseSource chase, double tolerance = 0.1);
  bool chasing() const { return static_cast<bool>(_chase); }
  // What the chase is doing, for a status line.
  const std::string &chaseStatus() const { return _chaseStatus; }

  // The same timeline where it is played first, on another machine: this one is
  // where that one is. What is a little off is made up for without a break. A
  // chase of its own waits meanwhile, and markers that stop it or take it
  // elsewhere do so over there.
  struct Lead {
    PhPlaybackState state = PhPlaybackState::Stopped;
    double time = 0.0;  // at the moment `clock`; negative before it begins
    double clock = 0.0; // the player's own
    double speed = 1.0;
    bool loop = false;
  };
  // Null, or nothing of it: it is its own again, and goes on.
  using LeadSource = std::function<std::optional<Lead>()>;
  void setLead(LeadSource lead);
  bool isLed() const { return _isLed; }
  // Where it is itself, for the others to follow.
  Lead leads() const;
  // Told of every player it plays, those of timelines it plays among them.
  void eachPlayer(const std::function<void(const PhTransport &)> &told) const;

  // Markers fired after `sequence` (0: every one still kept), oldest first.
  std::vector<Marker> markersSince(uint64_t sequence) const;
  uint64_t markerSequence() const { return _markerSequence; }
  // How many have fired, and the last to: the end of a range is not one.
  uint64_t markerCount() const { return _markerCount; }
  const std::string &lastMarker() const { return _lastMarker; }
  // The names of the ranges the playhead has played into and is still in.
  std::vector<std::string> markersInside() const;
  // Called for each marker as it fires, on the thread that evaluates.
  void setMarkerListener(std::function<void(const Marker &)> listener) {
    _markerListener = std::move(listener);
  }

  // Not of a timeline that is another's (setTimelineOverride).
  void setRecording(bool recording);
  bool recording() const { return _recording; }
  // Whether what is done to it now is taken down.
  bool isRecorded(const PhObject &object, const std::string &property) const;
  bool hasRecorded() const { return !_takes.empty(); }
  // What has been taken down, oldest first. No longer the player's to play.
  std::vector<PhTimelineTake> takeRecorded();

  // A player for a clip reference that is not an object in the scene (a test,
  // a host that owns the player itself). Looked up before the scene is.
  void setTransport(const std::string &reference, PhTransport *transport);

  // What a Music track conducts: the musical clock, as a player
  // (PhMusicalTransport). Unset, such a track does nothing.
  void setMusic(std::shared_ptr<PhTransport> music);

  // As fast as the music, which is then to be at the tempo the timeline is
  // arranged to for it to go at its rate. Null leaves it be; so does a chase,
  // and a timeline arranged to no tempo.
  void setMusicCount(Count count);

  // Told what goes where, in place of its being put there.
  using Write =
      std::function<void(const PhAnimationBinding &, const PhVariant &)>;
  void setWrite(Write write) { _write = std::move(write); }

  void resolve(PhScene *scene);
  void evaluate(PhScene *scene);
  // What is over by now is no longer as it was left: the next look has it so
  // again.
  void passAnew();

  // A stretch of this timeline that is a clip of another.
  struct Part {
    double clock = 0.0;    // the moment it begins
    double position = 0.0; // where in this timeline
    double rate = 1.0;     // instead of its own
    double until = 0.0;    // the moment it is over; it then rests
    bool turns = true;     // whether its markers stop it or take it elsewhere
  };
  void playPart(const Part &part);
  // Ready to play from there; only a `shown` one sets what it keys.
  void cuePart(double position, bool shown);
  // No part of it is due: it plays nothing and sets nothing, until it is told
  // to do something.
  void rest();
  bool resting() const { return _resting; }

  // Whether `timeline` plays `other`, itself or through those it plays, by what
  // its clips name in `scene`.
  static bool conducts(PhScene *scene, const PhTimelinePlayer &timeline,
                       const PhTimelinePlayer &other);
  // Whether one of the timelines in `scene` plays it.
  static bool isConducted(PhScene *scene, const PhTimelinePlayer &timeline);

  // What of `scene` has something that plays, in the order of its objects, and
  // the timelines among what that has now.
  static std::vector<PhTransportProvider *> providersIn(const PhScene &scene);
  static std::vector<const PhTimelinePlayer *>
  timelinesOf(const std::vector<PhTransportProvider *> &providers);
  // The scenes its clips play, by id, and those all timelines in `scene` do.
  std::vector<std::string> scenesPlayed() const;
  static std::vector<std::string> scenesPlayedIn(const PhScene &scene);
  // How long the longest timeline in `scene` is, in seconds; 0 for none.
  static double longestIn(const PhScene &scene);
  // Plays, for the scene it is in begins: as if it had with the scene, when
  // that begins late (PhShowClock::headStart).
  void playWithScene();

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override;
  void pause() override;
  void stop() override;
  void seek(double seconds) override;
  PhPlaybackState playbackState() const override;
  double position() const override { return _time; }
  // None while it records onto nothing but what it records: it goes on for as
  // long as that takes.
  double duration() const override;
  void setLoop(bool loop) override;
  bool loop() const override { return _loop; }
  // The playhead's speed. Animation follows it; the players run at their own.
  void setRate(double rate) override;
  double rate() const override { return _rate; }
  double speed() const override { return _part ? _part->rate : _rate * _pace; }
  // A timeline has no sound of its own.
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }
  void cue(double position) override;
  bool isCued() const override;
  void playAt(double mixTime, double position) override;
  void nudge(double seconds) override;

private:
  // Ensure a "active" binding exists per object referenced by Activation
  // tracks.
  void syncActivationBindings();
  void dispatchActivation();
  // Each Animation track writes its samples to its target (one without a
  // target animates nothing).
  void applyAnimationTracks(PhScene *scene);
  // What was passed since the last look leaves its targets as it ends, once:
  // whoever sets them after that has them. Its clips do, and `withParts` the
  // timelines it plays.
  void leave(PhScene *scene, double since, double time, bool withParts);
  // As leave() has a part of another: nothing but what it sets, had it played
  // to there.
  void showLeft(PhScene *scene, double time);
  // Where that was, and is now; put back, it passes all before it anew.
  double writtenTo(double time);
  void put(PhScene *scene, const std::string &target,
           const PhTimeline::Sample &sample);
  // Has the Animations of its tracks of clips play what they do at `time`.
  void directClips(PhScene *scene, double time);
  // The same of one, by all of the tracks that name it.
  void direct(PhScene *scene, const std::string &target, double time);
  // Calls `f(timeline, track, target)`.
  template <typename F> void forEachAnimated(F &&f) const;
  void write(const PhAnimationBinding &binding, const PhVariant &value) const;

  double now() const { return _clock ? _clock() : _ownClock; }
  PhTransport *transport(const std::string &reference) const;
  // Every Audio / Media clip that names a player, with that player, and every
  // Music clip with the clock.
  template <typename F> void forEachConducted(F &&f) const;

  // The timeline time `clock` falls on, unwrapped (past the end of a loop).
  double timeAt(double clock) const {
    return _anchorTime + (clock - _anchorClock) * speed();
  }
  double clockAt(double time) const {
    return _anchorClock + (time - _anchorTime) / speed();
  }
  double wrap(double time) const;

  void cueAt(double time);
  void go(double clock);
  void follow(double clock);
  void schedule(double until);
  void cueAhead(double until);
  void releaseFinished(double time, double clock);
  void tellSpans(double time);
  PhScenePlayer::Span spanOf(const PhTimelineClip &clip, double begin) const;
  void joinNewcomers(const std::map<std::string, PhTransport *> &previous);
  void pauseAll();
  void chase(double clock);
  void follow(const Lead &lead, double clock);
  bool isBusy(const std::string &reference) const;

  void keepPace(double clock);
  // Where in what it plays `clip` is at `time`.
  double placeIn(const PhTimelineClip &clip, PhTransport &transport,
                 double time) const;
  // Starts `clip` at `position` of what it plays on the moment `clock`.
  void start(const PhTimelineClip &clip, PhTransport &transport, double clock,
             double position);
  // Nobody's to command any more but whoever does now.
  void release();
  bool isOver(double clock) const { return _part && clock >= _part->until; }
  void retime(double rate, double until);
  void retimeParts(double clock);
  // Every player it plays, those of the timelines it plays among them.
  void collectPlayers(std::set<const void *> &players) const;
  // Whether a timeline plays with a player that something else that plays now
  // has, and so must not touch it before that is over.
  bool sharesBusy(const std::string &reference,
                  const PhTransport &transport) const;
  void deactivateLeft(double clock);
  // The timelines it plays, and those they do.
  void eachPart(std::set<const PhTimelinePlayer *> &seen,
                const std::function<void(PhTimelinePlayer &)> &told) const;

  // A property that is recorded, by its target and path.
  using Watched = std::pair<std::string, std::string>;
  struct Watch {
    PhTimelineTake take;         // begun as soon as it is touched
    PhTimelineTake::Sample last; // as the timeline left it
    bool touched = false;
    bool wanted = false;
  };
  bool records() const { return _recording && !_timelineOverride; }
  std::vector<double> numbersOf(const Watched &key, const Watch &watch) const;
  using Readings = std::map<Watched, std::vector<double>>;
  Readings readWatched() const;
  void record(const Readings &readings);
  void watch(PhScene *scene);
  void endTakes();
  void overlayTakes();

  // A marker that stops the timeline or takes it elsewhere.
  struct Turn {
    double at = 0.0; // unwrapped
    std::optional<double> to;
  };
  // The first one played up to in (from, to].
  std::optional<Turn> nextTurn(double from, double to) const;
  void holdAt(double at);
  void jump(const Turn &turn);
  void cueJump(const Turn &turn, double time);

  void fireMarkers(double from, double to);
  void fire(const std::string &name, double time, double duration, bool ends);
  // The ranges the playhead is no longer in, and with `enters` those it is in.
  void updateRanges(bool enters);
  void endRanges();

  PhTimeline _timeline;
  std::shared_ptr<const PhTimeline> _timelineOverride;
  std::vector<PhAnimationBinding> _activationBindings; // keyed by object id
  // Animation tracks' bindings, by {target id, path}: made as they are first
  // sampled, each resolving its object lazily as the others do.
  std::map<std::pair<std::string, std::string>, PhAnimationBinding>
      _trackBindings;
  Write _write;
  std::shared_ptr<PhTransport> _music;
  std::map<std::string, PhTransport *> _pinned;     // setTransport()
  std::map<std::string, PhTransport *> _transports; // resolved by evaluate
  // Those of them that are scenes, which may be closed meanwhile.
  std::map<std::string, std::shared_ptr<PhScenePlayer>> _scenes;

  Clock _clock;
  double _ownClock = 0.0;

  PhPlaybackState _state = PhPlaybackState::Stopped;
  double _time = 0.0;
  double _rate = 1.0;
  bool _loop = false;

  Count _count;
  double _pace = 1.0;   // of the music, against the timeline's tempo
  double _looked = 0.0; // when that was last asked, and what it was then
  double _counted = 0.0;

  // Starting: cueing for a play() until ready, or the moment playAt() gave.
  bool _starting = false;
  bool _startAtGiven = false;
  double _startAt = 0.0;
  double _startAsked = 0.0;
  // Where the players were last cued while not playing, if anywhere.
  bool _cueValid = false;
  double _cuedAt = 0.0;
  std::vector<std::string> _cueing; // references cued for the coming start

  // Playing: timeline time `_anchorTime` is clock `_anchorClock`, and clip
  // starts are handed out up to `_scheduledTo` / cued up to `_cuedTo`
  // (unwrapped timeline time).
  double _anchorClock = 0.0;
  double _anchorTime = 0.0;
  double _scheduledTo = 0.0;
  double _cuedTo = 0.0;
  // The part of another timeline it is playing, if it is.
  std::optional<Part> _part;
  bool _resting = false;     // sets nothing
  bool _idle = false;        // nor touches its players
  bool _left = false;        // what it activated is still to be let go of
  PhScene *_scene = nullptr; // while it evaluates
  // Timelines that could not be handed their start ahead, by reference.
  struct Deferred {
    PhTimelineClip clip;
    double start = 0.0; // unwrapped
  };
  std::map<std::string, Deferred> _deferred;

  // Players started on the clock but whose clip has not begun yet, by
  // reference, with the unwrapped time it begins.
  std::map<std::string, double> _pending;
  std::vector<std::string> _engaged; // references playing a clip

  ChaseSource _chase;
  LeadSource _lead;
  bool _isLed = false; // by it, as of the last look
  double _ledAt = 0.0;
  PhDrift _drift;
  double _chaseTolerance = 0.1;
  std::string _chaseStatus;

  bool _recording = false;
  bool _moved = false; // put somewhere since the last look
  std::map<Watched, Watch> _watched;
  std::vector<PhTimelineTake> _takes;
  std::optional<PhTimeline> _overlay; // the timeline with the takes in it
  // Where the tracks were written last; none yet of this timeline.
  std::optional<double> _written;

  // Markers: the unwrapped time the last look reached, and where it was
  // started: one there turns nothing.
  double _markerFrom = 0.0;
  double _startedAt = 0.0;
  // Where a marker stopped it. Playing on from there does not fire it again.
  std::optional<double> _heldAt;
  // The jump each player was last cued for.
  std::map<std::string, double> _jumpCued;
  struct Range {
    std::string name;
    double start = 0.0;
    double duration = 0.0;
    auto operator<=>(const Range &) const = default;
    bool holds(double time) const {
      return time >= start - 1e-9 && time < start + duration - 1e-9;
    }
    // Its beginning itself is played through, as any marker is.
    bool isPast(double time) const { return time > start + 1e-9; }
  };
  std::set<Range> _inside;
  uint64_t _markerCount = 0;
  std::string _lastMarker;
  uint64_t _markerSequence = 0;
  std::deque<Marker> _markers;
  std::function<void(const Marker &)> _markerListener;
};
