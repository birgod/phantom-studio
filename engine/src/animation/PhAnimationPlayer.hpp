#pragma once

#include "animation/PhAnimationBinding.hpp"
#include "animation/PhAnimationClip.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>

/**
 * @brief Plays a clip on what a host finds for its paths
 *
 * advance() moves the playhead, evaluate() writes what the clip has there. It
 * knows of no scene and no asset: PhAnimationHost is what a component is, and a
 * timeline arranges clips of its own (PhTimelinePlayer).
 */
class PH_API PhAnimationPlayer {
public:
  using Clip = std::shared_ptr<const PhAnimationClip>;

  PhAnimationPlayer();

  // Never null.
  const Clip &clip() const { return _clip; }
  // In place of the one there is, the playhead staying: another version of it,
  // as edited.
  void setClip(Clip clip);
  void setClip(PhAnimationClip clip);
  // Goes to another, from its beginning. The one before plays on under it for
  // `fade` seconds and gives way; what only the new one moves goes there from
  // where it is.
  void changeTo(Clip clip, double fade = 0.0);
  bool isFading() const { return _fade > 0.0; }

  // One that ended begins again.
  void play();
  void pause();
  void stop();
  PhPlaybackState state() const { return _state; }
  bool playing() const { return _state == PhPlaybackState::Playing; }

  double time() const { return _time; }
  void setTime(double time) { _time = time; }
  double speed() const { return _speed; }
  void setSpeed(double speed) { _speed = speed; }
  double duration() const { return _clip->effectiveDuration(); }

  // True when that brought it to its end, where it stays.
  bool advance(double deltaTime);
  // `write` is told what goes where, in place of its being put there.
  using Write =
      std::function<void(const PhAnimationBinding &, const PhVariant &)>;
  void evaluate(const PhAnimationNodeFinder &findNode, const Write &write = {});

private:
  void endFade();
  // What the binding of `path` has now, as its own copy.
  PhVariant valueNow(const PhAnimationTrack &track,
                     const PhAnimationBinding &binding) const;

  Clip _clip;
  std::map<std::string, PhAnimationBinding> _bindings; // by path
  double _time = 0.0;
  double _speed = 1.0;
  PhPlaybackState _state = PhPlaybackState::Stopped;

  // While one gives way to another.
  double _fade = 0.0; // how long that takes; 0 when none does
  double _faded = 0.0;
  Clip _before; // null when it was a fade itself that was left
  double _beforeTime = 0.0;
  // What each path had as the fade began, read by the evaluate after it.
  std::map<std::string, PhVariant> _held;
  bool _holds = false;
};
