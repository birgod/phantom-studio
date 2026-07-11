#pragma once

#include "PhAnimationBinding.hpp"
#include "PhApi.hpp"
#include "PhTimeline.hpp"
#include "PhTransport.hpp"
#include <map>
#include <string>
#include <vector>

class PhScene;

/**
 * @brief Scene-side timeline playback core
 *
 * Owns a PhTimeline, a playhead and a path-keyed binding table. advance() moves
 * the playhead; evaluate() samples the timeline's animation tracks into
 * {path,value} pairs and writes each onto the bound object via reflection —
 * exactly like PhAnimationPlayer, but multi-track. Non-animation tracks
 * (audio / media / activation) are dispatched here in later phases. Scene- and
 * component-agnostic so 2D/3D/graph hosts can share it.
 */
class PH_API PhTimelinePlayer {
public:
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

  bool playing() const { return _playing; }
  void setPlaying(bool playing) { _playing = playing; }
  void play() { _playing = true; }
  void pause() { _playing = false; }
  void stop();

  double time() const { return _time; }
  void setTime(double time) { _time = time; }
  double speed() const { return _speed; }
  void setSpeed(double speed) { _speed = speed; }
  bool loop() const { return _loop; }
  void setLoop(bool loop) { _loop = loop; }
  double duration() const { return activeTimeline().effectiveDuration(); }

  // Register a sub-player for a Media/Audio clip reference. The owner (a scene
  // component) creates and owns the concrete PhMediaPlayer / PhAudioPlayer; the
  // timeline only drives it through the transport interface under its clock, so
  // the core stays free of decode threads and is unit-testable with a fake.
  void setTransport(const std::string &reference, PhTransport *transport);
  PhTransport *transport(const std::string &reference) const;

  void advance(double deltaTime);
  void resolve(PhScene *scene);
  void evaluate(PhScene *scene);

private:
  std::vector<std::string> sourcePaths() const;
  PhAnimationBinding *findBinding(const std::string &path);
  // Ensure a binding exists for every animated path (default target applied).
  void syncBindings();
  // Ensure a "active" binding exists per object referenced by Activation tracks.
  void syncActivationBindings();
  // Non-animation dispatch (called from evaluate, after property samples).
  void dispatchActivation();
  void dispatchTransports();

  PhTimeline _timeline;
  const PhTimeline *_timelineOverride = nullptr; // non-owning
  std::vector<PhAnimationBinding> _bindings; // keyed by path
  std::vector<PhAnimationBinding> _activationBindings; // keyed by object id
  std::map<std::string, PhTransport *> _transports; // keyed by clip reference
  std::vector<PhTransport *> _drivenLast; // transports driven last evaluate
  std::string _defaultTarget;
  double _time = 0.0;
  double _speed = 1.0;
  bool _playing = false;
  bool _loop = false;
};
