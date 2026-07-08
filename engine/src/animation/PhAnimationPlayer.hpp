#pragma once

#include "PhAnimationBinding.hpp"
#include "PhAnimationClip.hpp"
#include "PhSequence.hpp"
#include "PhApi.hpp"
#include <string>
#include <vector>

class PhScene;

// Scene-side playback core: owns a source (an embedded clip or sequence), a
// playhead, and a path-keyed binding table. advance() moves the playhead;
// evaluate() samples the source into {path, value} pairs and writes each onto
// the object bound to that path via reflection. Source-agnostic (clip and
// sequence share the sampleAll contract) and component-agnostic so 2D/3D/graph
// hosts can share it.
class PH_API PhAnimationPlayer {
public:
  PhAnimationPlayer() = default;

  // ── Source: embedded clip (default) or sequence ──────────────────────────
  PhAnimationClip &clip() { return _clip; }
  const PhAnimationClip &clip() const { return _clip; }
  void setClip(PhAnimationClip clip);
  // Non-owning external clip (e.g. a resource's clip); overrides the embedded
  // clip while set. The caller keeps it alive.
  void setClipOverride(const PhAnimationClip *clip);
  const PhAnimationClip &activeClip() const {
    return _clipOverride ? *_clipOverride : _clip;
  }

  PhSequence &sequence() { return _sequence; }
  const PhSequence &sequence() const { return _sequence; }
  void setSequence(PhSequence sequence);
  bool useSequence() const { return _useSequence; }
  void setUseSequence(bool useSequence);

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
  double duration() const { return sourceDuration(); }

  void advance(double deltaTime);
  void resolve(PhScene *scene);
  void evaluate(PhScene *scene);

private:
  double sourceDuration() const;
  bool sourceLoops() const;
  std::vector<PhAnimationClip::Sample> sampleSource(double time) const;
  std::vector<std::string> sourcePaths() const;
  PhAnimationBinding *findBinding(const std::string &path);
  // Ensure a binding exists for every source path (default target applied).
  void syncBindings();

  PhAnimationClip _clip;
  const PhAnimationClip *_clipOverride = nullptr; // non-owning
  PhSequence _sequence;
  bool _useSequence = false;
  std::vector<PhAnimationBinding> _bindings; // keyed by path
  std::string _defaultTarget;
  double _time = 0.0;
  double _speed = 1.0;
  bool _playing = false;
};
