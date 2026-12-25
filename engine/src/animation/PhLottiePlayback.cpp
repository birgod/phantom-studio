#include "animation/PhLottiePlayback.hpp"

#include "PhEngine.hpp"
#include "animation/PhLottie.hpp"
#include "audio/device/PhAudioServer.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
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
  _isBack = false;
  _done = 0;
  anchorHere();
}

void PhLottiePlayback::take(const Course &course, bool fromStart) {
  double at = _position + (_part ? _part->start : 0.0);
  pause();
  _part = course.part;
  _rate = course.rate;
  _loop = course.isLooping;
  _rounds = course.rounds;
  _isBouncing = course.isBouncing;
  _isBack = false;
  _done = 0;
  _played = {};
  at -= _part ? _part->start : 0.0;
  const double length = duration(), start = _rate < 0.0 ? length : 0.0;
  constexpr double kNothing = 1e-6; // seconds
  const bool isIn = at >= -kNothing && at <= length + kNothing;
  // On its last picture it is held, but not played.
  const bool isOver = course.isPlaying && !course.isBouncing &&
                      std::abs(at - (length - start)) <= kNothing;
  _position =
      fromStart || !isIn || isOver ? start : std::clamp(at, 0.0, length);
  _state =
      course.isPlaying ? PhPlaybackState::Playing : PhPlaybackState::Paused;
}

double PhLottiePlayback::duration() const {
  if (!_animation)
    return 0.0;
  return _part ? _part->duration : _animation->duration();
}

float PhLottiePlayback::frame() const { return frameAt(_part, _position); }

float PhLottiePlayback::firstFrame(const Course &course) const {
  return frameAt(course.part,
                 course.rate < 0.0 ? std::numeric_limits<double>::max() : 0.0);
}

float PhLottiePlayback::frameAt(const std::optional<Part> &part,
                                double position) const {
  if (!_animation)
    return 0.0f;
  const double rate = _animation->frameRate();
  double frame = position * rate, last = _animation->frameCount();
  if (part) {
    frame += part->start * rate;
    // What is seen at its end is already the next part's beginning.
    last = std::min(last, (part->start + part->duration) * rate - 0.01);
  }
  return static_cast<float>(std::clamp(frame, 0.0, std::max(last, 0.0)));
}

PhLottiePlayback::Played PhLottiePlayback::takePlayed() {
  return std::exchange(_played, {});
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
  if (_isBouncing)
    return bounce(seconds);
  if (now && _anchor)
    _position = _anchor->position + (*now - _anchor->clock) * _rate;
  else
    _position += seconds * _rate;
  settle();
}

void PhLottiePlayback::settle() {
  const double length = duration();
  // Not read yet: it cannot be over.
  if (length <= 0.0 || (_position >= 0.0 && _position < length) ||
      (_rate < 0.0 && _position == length)) // where it begins
    return;
  const double rounds = std::floor(_position / length);
  // The end it does not play towards is one it has only just begun at.
  const bool isAtStart = _rate < 0.0 ? _position >= length : _position <= 0.0;
  if (_loop) {
    if (isAtStart || !isOverAfter(std::abs(rounds))) {
      _position -= rounds * length;
      return;
    }
    _position = _rate < 0.0 ? 0.0 : length;
  } else {
    _position = std::clamp(_position, 0.0, length);
    if (isAtStart)
      return;
    _played.isOver = true;
  }
  _anchor.reset();
  // Told to begin again, it does.
  if (!_next)
    _state = PhPlaybackState::Ended;
}

bool PhLottiePlayback::isOverAfter(double rounds) {
  if (_rounds > 0)
    rounds = std::min<double>(rounds, _rounds - _done);
  constexpr double kMost = 16.0; // nobody counts more of them at once
  _played.rounds = static_cast<int>(std::min(_played.rounds + rounds, kMost));
  if (_rounds <= 0)
    return false;
  _done += static_cast<int>(rounds);
  _played.isOver |= _done >= _rounds;
  return _done >= _rounds;
}

void PhLottiePlayback::bounce(double seconds) {
  const double length = duration();
  if (length <= 0.0)
    return;
  const double start = _rate < 0.0 ? length : 0.0;
  // How far it has come of the way there and back.
  double way = std::abs(_position - start);
  if (_isBack)
    way = 2.0 * length - way;
  way = std::max(way + seconds * std::abs(_rate), 0.0);
  const double rounds = std::floor(way / (2.0 * length));
  if (rounds > 0.0 && (!_loop || isOverAfter(rounds))) {
    _played.isOver = true;
    _position = start;
    _isBack = false;
    _state = PhPlaybackState::Ended;
    return;
  }
  way -= rounds * 2.0 * length;
  _isBack = way > length;
  _position = std::abs(start - (_isBack ? 2.0 * length - way : way));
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
  if (_state == PhPlaybackState::Ended)
    _done = 0;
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
  _isBack = false;
  _done = 0;
  _position = 0.0;
}

void PhLottiePlayback::seek(double seconds) {
  const double length = duration();
  _position = std::max(seconds, 0.0);
  if (length > 0.0)
    _position = std::min(_position, length);
  _isBack = false;
  anchorHere();
  // A moment asked for is a moment shown.
  if (_state == PhPlaybackState::Stopped || _state == PhPlaybackState::Ended)
    _state = PhPlaybackState::Paused;
}

void PhLottiePlayback::seekFrame(double frame) {
  const double rate = _animation ? _animation->frameRate() : 0.0;
  if (rate > 0.0)
    seek(frame / rate - (_part ? _part->start : 0.0));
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
