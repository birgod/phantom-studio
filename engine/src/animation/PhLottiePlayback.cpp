#include "animation/PhLottiePlayback.hpp"

#include "PhEngine.hpp"
#include "animation/PhLottie.hpp"
#include "audio/device/PhAudioServer.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
std::optional<double> mixTime() {
  const auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  return server ? std::optional(server->mixTime()) : std::nullopt;
}
} // namespace

PhLottiePlayback::PhLottiePlayback() = default;
PhLottiePlayback::~PhLottiePlayback() = default;

void PhLottiePlayback::setAnimation(std::shared_ptr<PhLottie> animation) {
  _animation = std::move(animation);
}

void PhLottiePlayback::setPart(std::optional<Part> part) {
  if (_part == part)
    return;
  _part = part;
  if (const double length = duration(); length > 0.0 && _position > length) {
    _position = length;
    anchorHere();
  }
}

void PhLottiePlayback::restart() {
  if (_state == PhPlaybackState::Ended)
    _state = PhPlaybackState::Playing;
  _position =
      _rate < 0.0 && _state == PhPlaybackState::Playing ? duration() : 0.0;
  anchorHere();
}

double PhLottiePlayback::duration() const {
  if (!_animation)
    return 0.0;
  return _part ? _part->duration : _animation->duration();
}

float PhLottiePlayback::frame() const {
  if (!_animation)
    return 0.0f;
  const double rate = _animation->frameRate();
  double frame = _position * rate, last = _animation->frameCount();
  if (_part) {
    frame += _part->start * rate;
    // What is seen at its end is already the next part's beginning.
    last = std::min(last, (_part->start + _part->duration) * rate - 0.01);
  }
  return static_cast<float>(std::clamp(frame, 0.0, std::max(last, 0.0)));
}

bool PhLottiePlayback::isLive() const {
  return _state == PhPlaybackState::Playing && duration() > 0.0;
}

void PhLottiePlayback::advance(double seconds) {
  if (_state != PhPlaybackState::Playing)
    return;
  const auto now = _next || _anchor ? mixTime() : std::nullopt;
  if (now && _next && *now >= _next->clock) {
    _anchor = std::exchange(_next, std::nullopt);
    _waits = false;
  }
  if (_waits)
    return;
  if (now && _anchor)
    _position = _anchor->position + (*now - _anchor->clock) * _rate;
  else
    _position += seconds * _rate;
  settle();
}

void PhLottiePlayback::settle() {
  const double length = duration();
  // Not read yet: it cannot be over.
  if (length <= 0.0 || (_position >= 0.0 && _position < length))
    return;
  if (_loop) {
    _position -= std::floor(_position / length) * length;
    return;
  }
  _position = std::clamp(_position, 0.0, length);
  // The end it does not play towards is one it has only just begun at.
  if ((_rate >= 0.0) != (_position > 0.0))
    return;
  _anchor.reset();
  // Told to begin again, it does.
  if (!_next)
    _state = PhPlaybackState::Ended;
}

void PhLottiePlayback::anchorHere() {
  if (const auto now = _anchor ? mixTime() : std::nullopt)
    _anchor = Anchor{*now, _position};
}

void PhLottiePlayback::play() {
  if (_state == PhPlaybackState::Playing)
    return;
  const double length = duration();
  if (_state == PhPlaybackState::Ended ||
      (_rate < 0.0 && _state == PhPlaybackState::Stopped))
    _position = _rate < 0.0 ? length : 0.0;
  _state = PhPlaybackState::Playing;
}

void PhLottiePlayback::pause() {
  if (_state == PhPlaybackState::Playing)
    _state = PhPlaybackState::Paused;
  _anchor.reset();
  _next.reset();
  _waits = false;
}

void PhLottiePlayback::stop() {
  pause();
  _state = PhPlaybackState::Stopped;
  _position = 0.0;
}

void PhLottiePlayback::seek(double seconds) {
  const double length = duration();
  _position = std::max(seconds, 0.0);
  if (length > 0.0)
    _position = std::min(_position, length);
  anchorHere();
  // A moment asked for is a moment shown.
  if (_state == PhPlaybackState::Stopped || _state == PhPlaybackState::Ended)
    _state = PhPlaybackState::Paused;
}

void PhLottiePlayback::setRate(double rate) {
  if (!std::isfinite(rate))
    return;
  anchorHere();
  _rate = rate;
}

void PhLottiePlayback::playAt(double mixTime, double position) {
  if (!::mixTime()) {
    seek(position);
    play();
    return;
  }
  if (_state != PhPlaybackState::Playing) {
    _waits = true;
    _position = std::max(position, 0.0);
  }
  _next = Anchor{mixTime, std::max(position, 0.0)};
  _state = PhPlaybackState::Playing;
}

void PhLottiePlayback::nudge(double seconds) {
  if (_anchor)
    _anchor->position += seconds;
  if (_next)
    _next->position += seconds;
}
