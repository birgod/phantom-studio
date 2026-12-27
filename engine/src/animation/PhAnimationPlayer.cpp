#include "animation/PhAnimationPlayer.hpp"

#include "animation/PhAnimationValueAdapter.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <unordered_map>
#include <utility>

void PhAnimationPlayer::setMix(PhAnimationMix mix) {
  if (mix == _mix)
    return;
  if (const double length = duration();
      length > 0.0 && mix.isOfTheClipsOf(_mix))
    _time *= mix.length() / length;
  _mix = std::move(mix);
}

void PhAnimationPlayer::setClip(PhAnimationClip clip) {
  setMix(std::make_shared<const PhAnimationClip>(std::move(clip)));
}

void PhAnimationPlayer::changeTo(PhAnimationMix mix, double fade) {
  // Out of the middle of a fade there is no one clip to go on from, only where
  // everything is.
  const bool wasFading = isFading();
  endFade();
  if (fade > 0.0) {
    _fade = fade;
    if (!wasFading)
      _before = _mix;
    _beforeTime = _time;
  }
  _mix = std::move(mix);
  _time = _speed < 0.0 ? duration() : 0.0;
}

void PhAnimationPlayer::endFade() {
  _fade = _faded = 0.0;
  _before = {};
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
  if (_mix.loop() && length > 0.0) {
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
                                      const PhAnimationBinding &binding) {
  const PhAnimationValueAdapter *adapter = track.adapter();
  // What is read may be the object's own value, which goes on changing.
  const PhVariant value = binding.read();
  return value.isValid() && !adapter->isWhole()
             ? adapter->compose(adapter->numbersOf(value))
             : PhVariant();
}

PhAnimationBinding &
PhAnimationPlayer::bindingOf(const PhAnimationTrack &track,
                             const PhAnimationNodeFinder &findNode) {
  PhAnimationBinding &binding =
      _bindings.try_emplace(track.path(), track.path(), "").first->second;
  binding.resolve(nullptr, findNode);
  return binding;
}

void PhAnimationPlayer::sample(const PhAnimationMix &mix, double time,
                               const PhAnimationNodeFinder &findNode,
                               const Told &told) {
  for (const auto &[track, value] : mix.sample(time))
    if (const PhAnimationBinding &binding = bindingOf(*track, findNode);
        binding.valid() && value.isValid())
      told(binding, *track, value);
}

void PhAnimationPlayer::evaluate(const PhAnimationNodeFinder &findNode,
                                 const Write &write) {
  const double part = isFading() ? std::clamp(_faded / _fade, 0.0, 1.0) : 1.0;
  const bool isFirst = isFading() && !std::exchange(_holds, true);
  const auto before = _before.sample(_beforeTime);
  std::unordered_map<std::string_view, const PhAnimationMix::Sample *> beforeBy;
  for (const auto &each : before)
    beforeBy.emplace(each.track->path(), &each);
  sample(_mix, _time, findNode,
         [&](const PhAnimationBinding &binding, const PhAnimationTrack &track,
             PhVariant value) {
           if (isFading()) {
             if (isFirst)
               _held[track.path()] = valueNow(track, binding);
             PhVariant from;
             if (const auto it = beforeBy.find(track.path());
                 it != beforeBy.end() &&
                 it->second->track->typeName() == track.typeName())
               from = it->second->value;
             if (!from.isValid())
               from = _held[track.path()];
             if (from.isValid())
               value = track.adapter()->blend(from, value, part);
           }
           if (write)
             write(binding, value);
           else
             binding.apply(value);
         });
}
