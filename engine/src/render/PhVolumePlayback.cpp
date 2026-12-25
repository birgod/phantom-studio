#include "render/PhVolumePlayback.hpp"

#include "core/PhShowClock.hpp"

#include <algorithm>
#include <utility>

void PhVolumePlayback::advance(double seconds) {
  if (_state == PhPlaybackState::Playing)
    _position += std::max(0.0, seconds * _rate);
}

void PhVolumePlayback::prepare(const PhVolumeSolver::Settings &settings,
                               Around around) {
  if (_state == PhPlaybackState::Stopped) {
    _solver.clear();
    return;
  }
  const auto before = _solver.grid();
  _solver.setSettings(settings);
  // Other cells begin again, which is a jump from there to now.
  if (_solver.grid() != before)
    _makesUp = true;
  _solver.moveTo(_position);
  _solver.setForces(std::move(around.forces));
  _solver.setColliders(std::move(around.colliders));
  const auto &sources = around.sources;

  if (PhShowClock::isDriven()) {
    do
      _failed = !_solver.prepare(sources, 64);
    while (!_failed && _solver.behind() > 0);
    _makesUp = false;
    return;
  }
  _failed = !_solver.prepare(sources, _makesUp ? JumpSteps : LiveSteps);
  if (_solver.behind() == 0) {
    _makesUp = false;
  } else if (!_failed && !_makesUp) {
    _solver.skipBehind();
    _leftOutAt = _position;
  }
}

bool PhVolumePlayback::isLive() const {
  return _state == PhPlaybackState::Playing ||
         (_state == PhPlaybackState::Paused && !_failed &&
          _solver.behind() > 0);
}

PhDiagnostic PhVolumePlayback::diagnostic() const {
  if (_state == PhPlaybackState::Stopped)
    return PhDiagnostic::info("Stopped");
  if (_failed)
    return PhDiagnostic::error("The GPU could not run the smoke.");
  if (_makesUp && _solver.behind() > 0)
    return PhDiagnostic::info("Working out the smoke up to this moment");
  // For a while, or it would come and go.
  if (_leftOutAt >= 0.0 && _position - _leftOutAt < 1.0)
    return PhDiagnostic::warning(
        "The pictures come too slowly for the smoke to keep up, and it moves "
        "slower than it should. A movie render leaves nothing out.");
  return _state == PhPlaybackState::Playing ? PhDiagnostic::ok("Playing")
                                            : PhDiagnostic::info("Paused");
}

PhGpuTexture *PhVolumePlayback::smoke() const {
  return _state == PhPlaybackState::Stopped ? nullptr : _solver.smoke();
}

void PhVolumePlayback::release() { _solver.release(); }

void PhVolumePlayback::pause() {
  if (_state == PhPlaybackState::Playing)
    _state = PhPlaybackState::Paused;
}

void PhVolumePlayback::stop() {
  _state = PhPlaybackState::Stopped;
  _position = 0.0;
  _leftOutAt = -1.0;
  _makesUp = false;
}

void PhVolumePlayback::seek(double seconds) {
  _position = std::max(seconds, 0.0);
  _leftOutAt = -1.0;
  _makesUp = true;
  // A moment asked for is a moment shown.
  if (_state == PhPlaybackState::Stopped)
    _state = PhPlaybackState::Paused;
}

void PhVolumePlayback::setRate(double rate) { _rate = std::max(0.0, rate); }
