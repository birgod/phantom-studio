#pragma once

#include "animation/PhAnimationBinding.hpp"
#include "animation/PhAnimationMix.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>

/**
 * @brief Plays a clip, or a mix of some, on what a host finds for its paths
 *
 * advance() moves the playhead, evaluate() writes what the clip has there. It
 * knows of no scene and no asset: PhAnimationHost is what a component is, and a
 * timeline arranges clips of its own (PhTimelinePlayer).
 */
class PH_API PhAnimationPlayer {
public:
  const PhAnimationMix &mix() const { return _mix; }
  // In place of the one there is, the playhead staying: another version of it,
  // as edited. Weighed otherwise, it is as far through it as it was, which is
  // another time.
  void setMix(PhAnimationMix mix);
  void setClip(PhAnimationClip clip);
  // Goes to another, from its beginning. The one before plays on under it for
  // `fade` seconds and gives way; what only the new one moves goes there from
  // where it is.
  void changeTo(PhAnimationMix mix, double fade = 0.0);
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
  double duration() const { return _mix.length(); }

  // True when that brought it to its end, where it stays.
  bool advance(double deltaTime);
  // `write` is told what goes where, in place of its being put there.
  using Write =
      std::function<void(const PhAnimationBinding &, const PhVariant &)>;
  void evaluate(const PhAnimationNodeFinder &findNode, const Write &write = {});
  // The same of any mix at a time, the playhead staying as it is.
  using Told = std::function<void(const PhAnimationBinding &,
                                  const PhAnimationTrack &, const PhVariant &)>;
  void sample(const PhAnimationMix &mix, double time,
              const PhAnimationNodeFinder &findNode, const Told &told);
  // What the binding of `track` has now, as its own copy.
  static PhVariant valueNow(const PhAnimationTrack &track,
                            const PhAnimationBinding &binding);

private:
  void endFade();
  PhAnimationBinding &bindingOf(const PhAnimationTrack &track,
                                const PhAnimationNodeFinder &findNode);

  PhAnimationMix _mix;
  std::map<std::string, PhAnimationBinding> _bindings; // by path
  double _time = 0.0;
  double _speed = 1.0;
  PhPlaybackState _state = PhPlaybackState::Stopped;

  // While one gives way to another.
  double _fade = 0.0; // how long that takes; 0 when none does
  double _faded = 0.0;
  PhAnimationMix _before; // empty when it was a fade itself that was left
  double _beforeTime = 0.0;
  // What each path had as the fade began, read by the evaluate after it.
  std::map<std::string, PhVariant> _held;
  bool _holds = false;
};
