#include "render/PhWaterPlayback.hpp"

#include "core/PhShowClock.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "render/PhWaterStages.hpp"

#include <algorithm>
#include <limits>
#include <utility>

void PhWaterPlayback::advance(double seconds) {
  if (_state == PhPlaybackState::Playing)
    _position += std::max(0.0, seconds * _rate);
}

void PhWaterPlayback::prepare(const PhWaterRipples::Settings &ripples,
                              Around around) {
  _ripples.setSettings(ripples);
  PhGpuDevice *device = PhWaterStages::device();
  if (!device) {
    _failed = false; // there are no pictures of it either
    return;
  }
  const auto commands = device->acquireCommandBuffer();
  if (!commands) {
    _failed = true;
    return;
  }
  _failed = _waves.isAny() && !_waves.prepare(*commands, _position);
  if (_state == PhPlaybackState::Stopped) {
    _ripples.clear();
  } else {
    _ripples.moveTo(_position);
    _ripples.setColliders(std::move(around.colliders));
    _ripples.setPoints(around.points);
    const uint32_t most = PhShowClock::isDriven()
                              ? std::numeric_limits<uint32_t>::max()
                              : LiveSteps;
    if (!_ripples.prepare(*commands, most, _waves.isAny() ? &_waves : nullptr))
      _failed = true;
    _ripples.setPoints({});
  }
  if (!std::exchange(_isChurnAsked, false) ||
      _state == PhPlaybackState::Stopped)
    _churn.release();
  else if (!_churn.prepare(*commands, ripples.size, _waves, _ripples,
                           _position))
    _failed = true;
  if (!commands->submit(false))
    _failed = true;
}

bool PhWaterPlayback::isLive() const {
  return _state == PhPlaybackState::Playing && _rate > 0.0 &&
         (_waves.isAny() || !_ripples.isCalm());
}

PhDiagnostic PhWaterPlayback::diagnostic() const {
  if (_failed)
    return PhDiagnostic::error("The GPU could not work out the water.");
  if (_state == PhPlaybackState::Stopped)
    return PhDiagnostic::info("Stopped");
  return _state == PhPlaybackState::Playing ? PhDiagnostic::ok("Playing")
                                            : PhDiagnostic::info("Paused");
}

void PhWaterPlayback::add(const PhWaterRipples::Drop &drop) {
  if (_state != PhPlaybackState::Stopped)
    _ripples.add(drop);
}

const PhWaterChurn &PhWaterPlayback::churn() {
  _isChurnAsked = true;
  return _churn;
}

void PhWaterPlayback::release() {
  _churn.release();
  _waves.release();
  _ripples.release();
}

void PhWaterPlayback::pause() {
  if (_state == PhPlaybackState::Playing)
    _state = PhPlaybackState::Paused;
}

void PhWaterPlayback::stop() {
  _state = PhPlaybackState::Stopped;
  _position = 0.0;
}

void PhWaterPlayback::seek(double seconds) {
  _position = std::max(seconds, 0.0);
  _ripples.clear();
  // A moment asked for is a moment shown.
  if (_state == PhPlaybackState::Stopped)
    _state = PhPlaybackState::Paused;
}

void PhWaterPlayback::setRate(double rate) { _rate = std::max(0.0, rate); }
