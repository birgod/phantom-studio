#include "animation/PhAnimationPlayer.hpp"

#include "animation/PhAnimationValueAdapter.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

PhAnimationPlayer::PhAnimationPlayer()
    : _clip(std::make_shared<const PhAnimationClip>()) {}

void PhAnimationPlayer::setClip(Clip clip) {
  _clip = clip ? std::move(clip) : std::make_shared<const PhAnimationClip>();
}

void PhAnimationPlayer::setClip(PhAnimationClip clip) {
  setClip(std::make_shared<const PhAnimationClip>(std::move(clip)));
}

void PhAnimationPlayer::changeTo(Clip clip, double fade) {
  // Out of the middle of a fade there is no one clip to go on from, only where
  // everything is.
  const bool wasFading = isFading();
  endFade();
  if (fade > 0.0) {
    _fade = fade;
    _before = wasFading ? nullptr : _clip;
    _beforeTime = _time;
  }
  setClip(std::move(clip));
  _time = _speed < 0.0 ? duration() : 0.0;
}

void PhAnimationPlayer::endFade() {
  _fade = _faded = 0.0;
  _before.reset();
  _held.clear();
  _holds = false;
}

void PhAnimationPlayer::play() {
  if (_state == PhPlaybackState::Ended)
    _time = _speed < 0.0 ? duration() : 0.0;
  _state = PhPlaybackState::Playing;
}

void PhAnimationPlayer::pause() {
  if (_state == PhPlaybackState::Playing)
    _state = PhPlaybackState::Paused;
}

void PhAnimationPlayer::stop() {
  _state = PhPlaybackState::Stopped;
  _time = 0.0;
  endFade();
}

bool PhAnimationPlayer::advance(double deltaTime) {
  // A short clip may end before the fade into it does.
  if (isFading() && (playing() || _state == PhPlaybackState::Ended)) {
    _faded += deltaTime;
    _beforeTime += deltaTime * _speed;
    if (_faded >= _fade)
      endFade();
  }
  if (!playing())
    return false;
  _time += deltaTime * _speed;
  const double length = duration();
  if (_clip->loop() && length > 0.0) {
    // Round within the clip, so time() says where in it the playhead is (as
    // a looping timeline's does), not how long it has played.
    _time = std::fmod(_time, length);
    if (_time < 0.0)
      _time += length;
    return false;
  }
  if (_speed < 0.0 ? _time > 0.0 : _time < length)
    return false;
  _time = std::clamp(_time, 0.0, length);
  _state = PhPlaybackState::Ended;
  return true;
}

PhVariant PhAnimationPlayer::valueNow(const PhAnimationTrack &track,
                                      const PhAnimationBinding &binding) const {
  const PhAnimationValueAdapter *adapter = track.adapter();
  // What is read may be the object's own value, which goes on changing.
  const PhVariant value = binding.read();
  return value.isValid() && !adapter->isWhole()
             ? adapter->compose(adapter->numbersOf(value))
             : PhVariant();
}

void PhAnimationPlayer::evaluate(const PhAnimationNodeFinder &findNode,
                                 const Write &write) {
  const double time = _clip->mapTime(_time);
  const double part = isFading() ? std::clamp(_faded / _fade, 0.0, 1.0) : 1.0;
  const bool isFirst = isFading() && !std::exchange(_holds, true);
  for (const PhAnimationTrack &track : _clip->tracks()) {
    if (track.empty())
      continue;
    PhAnimationBinding &binding =
        _bindings.try_emplace(track.path(), track.path(), "").first->second;
    binding.resolve(nullptr, findNode);
    if (!binding.valid())
      continue;
    PhVariant value = track.sample(time);
    if (isFading()) {
      if (isFirst)
        _held[track.path()] = valueNow(track, binding);
      PhVariant from;
      if (_before)
        if (const auto *before = _before->findTrack(track.path());
            before && before->typeName() == track.typeName())
          from = before->sample(_before->mapTime(_beforeTime));
      if (!from.isValid())
        from = _held[track.path()];
      if (from.isValid() && value.isValid())
        value = track.adapter()->blend(from, value, part);
    }
    if (!value.isValid())
      continue;
    if (write)
      write(binding, value);
    else
      binding.apply(value);
  }
}
