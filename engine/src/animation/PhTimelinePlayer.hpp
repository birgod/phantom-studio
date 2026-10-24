#pragma once

#include "PhAnimationBinding.hpp"
#include "PhApi.hpp"
#include "PhTimeline.hpp"
#include "PhTransport.hpp"
#include <functional>
#include <map>
#include <string>
#include <vector>

class PhScene;

/**
 * @brief Scene-side timeline playback core: the conductor
 *
 * Owns a PhTimeline, a playhead and a path-keyed binding table. evaluate()
 * samples the animation tracks into {path,value} pairs and writes each onto the
 * bound object via reflection, toggles Activation targets, and conducts the
 * players that Audio / Media clips name. Scene- and component-agnostic so
 * 2D/3D/graph hosts share it.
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
 * Commands (play / pause / cue / playAt) say what is wanted; evaluate(), which
 * has the scene, does it. Players are looked up by object id on every evaluate
 * rather than held, so one deleted under the timeline is simply not there.
 */
class PH_API PhTimelinePlayer : public PhTransport {
public:
  // A clock in seconds. The timeline and the players it starts must share it.
  using Clock = std::function<double()>;

  PhTimelinePlayer() = default;

  PhTimeline &timeline() { return _timeline; }
  const PhTimeline &timeline() const { return _timeline; }
  void setTimeline(PhTimeline timeline);
  // Non-owning external timeline (e.g. a resource's); overrides the embedded
  // timeline while set. The caller keeps it alive.
  void setTimelineOverride(const PhTimeline *timeline);
  const PhTimeline &activeTimeline() const {
    return _timelineOverride ? *_timelineOverride : _timeline;
  }

  std::vector<PhAnimationBinding> &bindings() { return _bindings; }
  const std::vector<PhAnimationBinding> &bindings() const { return _bindings; }
  void setBindings(std::vector<PhAnimationBinding> bindings);
  // Bind one path, or every animated path, to a target object id.
  void setTarget(const std::string &path, const std::string &objectId);
  void setTargetAll(const std::string &objectId);

  // What a playing timeline counts on. Unset, it counts what advance() is
  // given -- enough for animation, but players started on it are started on a
  // clock they do not share.
  void setClock(Clock clock);
  // Moves the playhead only on a timeline that has no clock of its own.
  void advance(double deltaTime);

  double time() const { return _time; }
  void setTime(double time) { seek(time); }

  // A player for a clip reference that is not an object in the scene (a test,
  // a host that owns the player itself). Looked up before the scene is.
  void setTransport(const std::string &reference, PhTransport *transport);

  void resolve(PhScene *scene);
  void evaluate(PhScene *scene);

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override;
  void pause() override;
  void stop() override;
  void seek(double seconds) override;
  PhPlaybackState playbackState() const override;
  double position() const override { return _time; }
  double duration() const override {
    return activeTimeline().effectiveDuration();
  }
  void setLoop(bool loop) override;
  bool loop() const override { return _loop; }
  // The playhead's speed. Animation follows it; the players run at their own.
  void setRate(double rate) override;
  double rate() const override { return _rate; }
  // A timeline has no sound of its own.
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }
  void cue(double position) override;
  bool isCued() const override;
  void playAt(double mixTime, double position) override;

private:
  std::vector<std::string> sourcePaths() const;
  PhAnimationBinding *findBinding(const std::string &path);
  // Ensure a binding exists for every animated path (default target applied).
  void syncBindings();
  // Ensure a "active" binding exists per object referenced by Activation
  // tracks.
  void syncActivationBindings();
  void dispatchActivation();
  // Animation tracks with a target write their samples to it.
  void applyTargetedTracks(PhScene *scene);

  double now() const { return _clock ? _clock() : _ownClock; }
  PhTransport *transport(const std::string &reference) const;
  // Every Audio / Media clip that names a player, with that player.
  template <typename F> void forEachConducted(F &&f) const;

  // The timeline time `clock` falls on, unwrapped (past the end of a loop).
  double timeAt(double clock) const {
    return _anchorTime + (clock - _anchorClock) * _rate;
  }
  double clockAt(double time) const {
    return _anchorClock + (time - _anchorTime) / _rate;
  }
  double wrap(double time) const;

  void cueAt(double time);
  void go(double clock);
  void follow(double clock);
  void schedule(double until);
  void cueAhead(double until);
  void releaseFinished(double time);
  void joinNewcomers(const std::map<std::string, PhTransport *> &previous);
  void pauseAll();

  PhTimeline _timeline;
  const PhTimeline *_timelineOverride = nullptr;       // non-owning
  std::vector<PhAnimationBinding> _bindings;           // keyed by path
  std::vector<PhAnimationBinding> _activationBindings; // keyed by object id
  // Targeted Animation tracks' bindings, by {target id, path}: made as they
  // are first sampled, each resolving its object lazily as the others do.
  std::map<std::pair<std::string, std::string>, PhAnimationBinding>
      _trackBindings;
  std::string _defaultTarget;
  std::map<std::string, PhTransport *> _pinned;     // setTransport()
  std::map<std::string, PhTransport *> _transports; // resolved by evaluate

  Clock _clock;
  double _ownClock = 0.0;

  PhPlaybackState _state = PhPlaybackState::Stopped;
  double _time = 0.0;
  double _rate = 1.0;
  bool _loop = false;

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
  // Players started on the clock but whose clip has not begun yet, by
  // reference, with the unwrapped time it begins.
  std::map<std::string, double> _pending;
  std::vector<std::string> _engaged; // references playing a clip
};
