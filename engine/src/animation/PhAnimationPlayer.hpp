#pragma once

#include "PhAnimationBinding.hpp"
#include "PhAnimationClip.hpp"
#include "PhApi.hpp"
#include <string>
#include <vector>

class PhScene;

// Scene-side playback core: owns a clip, a playhead, and a binding table (one
// binding per clip track, aligned by index). advance() moves the playhead;
// evaluate() samples the clip and writes each track's value onto its bound
// object via reflection. Not a component itself so 2D/3D/graph hosts can share
// it. A future PhSequence reuses the same binding + apply path.
class PH_API PhAnimationPlayer {
public:
  PhAnimationPlayer() = default;

  PhAnimationClip &clip() { return _clip; }
  const PhAnimationClip &clip() const { return _clip; }
  void setClip(PhAnimationClip clip);

  std::vector<PhAnimationBinding> &bindings() { return _bindings; }
  const std::vector<PhAnimationBinding> &bindings() const { return _bindings; }
  void setBindings(std::vector<PhAnimationBinding> bindings);
  // Bind a single track, or every track, to a target object id.
  void setTarget(size_t trackIndex, std::string objectId);
  void setTargetAll(const std::string &objectId);

  bool playing() const { return _playing; }
  void setPlaying(bool playing) { _playing = playing; }
  void play() { _playing = true; }
  void pause() { _playing = false; }
  void stop(); // pause and rewind to 0

  double time() const { return _time; }
  void setTime(double time) { _time = time; }
  double speed() const { return _speed; }
  void setSpeed(double speed) { _speed = speed; }
  double duration() const { return _clip.effectiveDuration(); }

  // Advance the playhead when playing; a non-looping clip stops at its end.
  void advance(double deltaTime);
  // Resolve every binding against the scene (sizes the table to the tracks).
  void resolve(PhScene *scene);
  // Sample at the current time and apply to bound objects (resolves first).
  void evaluate(PhScene *scene);

private:
  void syncBindings();

  PhAnimationClip _clip;
  std::vector<PhAnimationBinding> _bindings; // aligned to _clip.tracks()
  double _time = 0.0;
  double _speed = 1.0;
  bool _playing = false;
};
