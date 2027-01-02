#include "scene/PhScenePlayer.hpp"

#include "core/PhLog.hpp"
#include "core/PhShowClock.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
// How long what is stopped may still be heard, in seconds.
constexpr double kLetOut = 0.1;
} // namespace

void PhScenePlayer::order(Order order) {
  std::lock_guard lock(_mutex);
  _order = order;
}

void PhScenePlayer::play() { order({.kind = Order::Kind::Play}); }
void PhScenePlayer::pause() { order({.kind = Order::Kind::Pause}); }
void PhScenePlayer::pauseAtPosition(double position) {
  order({.kind = Order::Kind::Pause, .position = position});
}
void PhScenePlayer::stop() { order({.kind = Order::Kind::Stop}); }
void PhScenePlayer::cue(double position) {
  order({.kind = Order::Kind::Cue, .position = position});
}
void PhScenePlayer::playAt(double mixTime, double position) {
  order(
      {.kind = Order::Kind::PlayAt, .mixTime = mixTime, .position = position});
}

void PhScenePlayer::playAt(double mixTime, double position, const Span &span) {
  order({.kind = Order::Kind::PlayAt,
         .mixTime = mixTime,
         .position = position,
         .span = span});
}

void PhScenePlayer::setSpan(const Span &span) {
  std::lock_guard lock(_mutex);
  _span = span;
}

void PhScenePlayer::setFade(const std::optional<PhAudioStem::Fade> &fade) {
  std::lock_guard lock(_mutex);
  _isFadeOver = !fade && (_fade || _isFadeOver);
  _fade = fade;
}

void PhScenePlayer::applySpan(double mixTime) {
  std::optional<Span> span;
  std::optional<PhAudioStem::Fade> own;
  bool isFadeOver = false;
  {
    std::lock_guard lock(_mutex);
    span = _span;
    own = _fade;
    isFadeOver = std::exchange(_isFadeOver, false);
  }
  if (!_isPlayers) {
    if (own) {
      _sound->setFade(*own);
    } else if (isFadeOver) {
      // Not at once either: see stopped().
      PhAudioStem::Fade open = _sound->fade();
      open.open = std::min(open.open, mixTime + kLetOut);
      _sound->setFade(open);
    }
    return;
  }
  PhAudioStem::Fade fade;
  if (span)
    fade = {.begin = span->begin,
            .fadeIn = span->fadeIn,
            .end = span->isHeld && span->fadeOut <= 0.0 ? PhAudioStem::kNever
                                                        : span->end,
            .fadeOut = std::max(span->fadeOut, PhAudioStem::kCut)};
  _sound->setFade(fade);
}

bool PhScenePlayer::isCued() const {
  // ⚠️ Driven, the scenes step one after another on one thread: one that waited
  // here for another's step would wait for ever.
  if (PhShowClock::isDriven())
    return true;
  std::lock_guard lock(_mutex);
  return !_order || (_order->kind != Order::Kind::Cue &&
                     _order->kind != Order::Kind::Stop);
}

PhScenePlayer::Step PhScenePlayer::take(PhScene::SceneState state,
                                        double mixTime) {
  using State = PhScene::SceneState;
  _state = state == State::Running  ? PhPlaybackState::Playing
           : state == State::Paused ? PhPlaybackState::Paused
                                    : PhPlaybackState::Stopped;
  applySpan(mixTime);
  if (state == State::Running) {
    std::lock_guard lock(_mutex);
    // Held at the end, it is there, however late that is seen.
    const double until = _isPlayers && _span && _span->isHeld
                             ? std::min(mixTime, _span->end)
                             : mixTime;
    _position = until - _zero;
  } else if (state == State::Paused)
    _zero = mixTime - _position;
  Order order;
  {
    std::lock_guard lock(_mutex);
    // One for a moment to come: until then it does what it did.
    if (!_order || (_order->kind == Order::Kind::PlayAt &&
                    mixTime < _order->mixTime - 1e-6)) {
      // An end before it began is that of the run before it.
      const bool isOver = _isPlayers && state == State::Running && _span &&
                          !_span->isHeld && _span->end > _began + 1e-3 &&
                          mixTime >= _span->end - 1e-6;
      return {isOver ? Action::Stop : Action::None};
    }
    order = *_order;
    _order.reset();
    if (order.kind == Order::Kind::PlayAt)
      _span = order.span;
  }
  const double asked = order.position.value_or(_position);
  const auto isAt = [&](double position) {
    return _isPlayers && state != State::Stopped &&
           std::abs(_position - position) <= kSamePlace;
  };
  switch (order.kind) {
  case Order::Kind::Play:
    return {state == State::Stopped  ? Action::Start
            : state == State::Paused ? Action::Resume
                                     : Action::None};
  case Order::Kind::Pause:
    if (state != State::Stopped)
      _position = asked;
    return {state == State::Running ? Action::Pause : Action::None};
  case Order::Kind::Stop:
    return {state != State::Stopped ? Action::Stop : Action::None};
  case Order::Kind::Cue:
    if (isAt(asked))
      return {state == State::Running ? Action::Pause : Action::None};
    return {state != State::Stopped ? Action::Stop : Action::None};
  case Order::Kind::PlayAt:
    break;
  }
  const double position = asked + std::max(mixTime - order.mixTime, 0.0);
  if (isAt(position)) {
    applySpan(mixTime);
    if (state == State::Paused)
      _zero = mixTime - position;
    return {state == State::Paused ? Action::Resume : Action::None};
  }
  const bool isFar = position > kMakesUpFor;
  if (isFar)
    PH_LOG_WARN("A timeline plays a scene from {:.2f} s in: a scene plays from "
                "its beginning, so it starts there instead",
                position);
  return {state == State::Stopped ? Action::Start : Action::Restart,
          isFar ? 0.0 : position};
}

void PhScenePlayer::started(bool byPlayer, double mixTime) {
  _isPlayers = byPlayer;
  if (byPlayer) {
    applySpan(mixTime);
  } else {
    std::lock_guard lock(_mutex);
    _isFadeOver = false;
    _sound->setFade(_fade.value_or(PhAudioStem::Fade{}));
  }
  _began = mixTime;
  _zero = mixTime;
  _origin.reset();
  _position = 0.0;
  _state = PhPlaybackState::Playing;
}

void PhScenePlayer::stopped(double mixTime) {
  // ⚠️ Not open at once: what plays is let out over a moment as it stops, and
  // that would be heard after the clip has faded out.
  if (_isPlayers) {
    PhAudioStem::Fade fade = _sound->fade();
    fade.open = mixTime + kLetOut;
    _sound->setFade(fade);
  }
  _isPlayers = false;
  _origin.reset();
  _position = 0.0;
  _state = PhPlaybackState::Stopped;
}

double PhScenePlayer::contentTime(double shared, double step,
                                  PhScene::SceneState state) {
  if (!_isPlayers || state == PhScene::SceneState::Stopped)
    return shared;
  if (!_origin)
    _origin = shared - step;
  else if (state != PhScene::SceneState::Running)
    *_origin += shared - _shared;
  _shared = shared;
  return shared - *_origin;
}
