#pragma once

#include "animation/PhAnimationBinding.hpp"
#include "animation/PhAnimationClip.hpp"
#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

class PhScene;

// Scene-side playback core: owns a clip, a playhead, and a path-keyed binding
// table. advance() moves the playhead; evaluate() samples the clip into
// {path, value} pairs and writes each onto the object bound to that path via
// reflection. Component-agnostic so 2D/3D/graph hosts can share it. (Clips
// arranged in time are a timeline's: PhTimelinePlayer.)
class PH_API PhAnimationPlayer {
public:
  PhAnimationPlayer() = default;

  // ── Source: the embedded clip ────────────────────────────────────────────
  PhAnimationClip &clip() { return _clip; }
  const PhAnimationClip &clip() const { return _clip; }
  void setClip(PhAnimationClip clip);
  // Non-owning external clip (e.g. a resource's clip); overrides the embedded
  // clip while set. The caller keeps it alive.
  void setClipOverride(const PhAnimationClip *clip);
  const PhAnimationClip &activeClip() const {
    return _clipOverride ? *_clipOverride : _clip;
  }

  // ── Bindings (path -> object id) ─────────────────────────────────────────
  std::vector<PhAnimationBinding> &bindings() { return _bindings; }
  const std::vector<PhAnimationBinding> &bindings() const { return _bindings; }
  void setBindings(std::vector<PhAnimationBinding> bindings);
  // Bind one path, or every source path, to a target object id.
  void setTarget(const std::string &path, const std::string &objectId);
  void setTargetAll(const std::string &objectId);

  // ── Playback ─────────────────────────────────────────────────────────────
  bool playing() const { return _playing; }
  void setPlaying(bool playing) { _playing = playing; }
  void play() { _playing = true; }
  void pause() { _playing = false; }
  void stop();

  double time() const { return _time; }
  void setTime(double time) { _time = time; }
  double speed() const { return _speed; }
  void setSpeed(double speed) { _speed = speed; }
  double duration() const { return activeClip().effectiveDuration(); }

  void advance(double deltaTime);
  // `findNode` finds the nodes path-addressed tracks name, relative to the
  // host (see PhAnimationBinding).
  void resolve(PhScene *scene, const PhAnimationNodeFinder &findNode = {});
  void evaluate(PhScene *scene, const PhAnimationNodeFinder &findNode = {});

private:
  PhAnimationBinding *findBinding(const std::string &path);
  // Ensure a binding exists for every path the clip animates (default target
  // applied).
  void syncBindings();

  PhAnimationClip _clip;
  const PhAnimationClip *_clipOverride = nullptr; // non-owning
  std::vector<PhAnimationBinding> _bindings;      // keyed by path
  std::string _defaultTarget;
  double _time = 0.0;
  double _speed = 1.0;
  bool _playing = false;
};
