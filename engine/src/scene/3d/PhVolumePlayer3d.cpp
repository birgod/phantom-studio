#include "scene/3d/PhVolumePlayer3d.hpp"

#include "core/PhString.hpp"
#include "resource/3d/PhVolumeResource.hpp"
#include "scene/PhScene.hpp"

#include <algorithm>
#include <cmath>

using Kind = PhVolumeContents::Channel::Kind;

PhVolumePlayer3d::PhVolumePlayer3d() = default;
PhVolumePlayer3d::~PhVolumePlayer3d() = default;

double PhVolumePlayer3d::duration() const {
  const auto *resource = source.get();
  return resource ? resource->duration() : 0.0;
}

size_t PhVolumePlayer3d::frameOf(size_t frames) const {
  const auto *resource = source.get();
  if (frames == 0 || !resource)
    return 0;
  // A moment that is a frame's own but for its rounding is that frame.
  const double frame = std::floor(_at * resource->frameRate() + 1e-4);
  return std::min(static_cast<size_t>(std::max(frame, 0.0)), frames - 1);
}

void PhVolumePlayer3d::advance(double seconds) {
  const double length = duration();
  if (!isPlaying() || !(length > 0.0))
    return;
  _at += seconds * _speed;
  if (_at >= 0.0 && _at < length)
    return;
  if (_loops) {
    _at = std::fmod(_at, length);
    if (_at < 0.0)
      _at += length;
  } else {
    _at = _at < 0.0 ? 0.0 : length;
    _state = PhPlaybackState::Ended;
  }
}

void PhVolumePlayer3d::follow(const PhScene &scene, bool isStarted) {
  const double now = scene.contentTime();
  if (_lastMoment && !isStarted)
    advance(now - *_lastMoment);
  _lastMoment = now;
}

void PhVolumePlayer3d::play() {
  if (_state == PhPlaybackState::Ended)
    _at = _speed < 0.0 ? duration() : 0.0;
  _state = PhPlaybackState::Playing;
}

void PhVolumePlayer3d::pause() {
  if (_state == PhPlaybackState::Playing)
    _state = PhPlaybackState::Paused;
}

void PhVolumePlayer3d::stop() {
  _state = PhPlaybackState::Stopped;
  _at = 0.0;
}

void PhVolumePlayer3d::seek(double seconds) {
  _at = std::max(seconds, 0.0);
  if (const double length = duration(); length > 0.0)
    _at = std::min(_at, length);
  if (_state == PhPlaybackState::Stopped || _state == PhPlaybackState::Ended)
    _state = PhPlaybackState::Paused;
}

void PhVolumePlayer3d::setRate(double rate) {
  _speed = std::isfinite(rate) ? rate : 1.0;
}

// ── Channels ─────────────────────────────────────────────────────────────────

const PhVolumeChannels3d::Channel *
PhVolumeChannels3d::named(const Channels &channels, std::string_view name) {
  const auto it = std::ranges::find(channels, name, &Channel::name);
  return it != channels.end() ? &*it : nullptr;
}

const PhVolumeChannels3d::Channel *
PhVolumeChannels3d::called(const Channels &channels,
                           std::initializer_list<std::string_view> names,
                           bool isColor) {
  for (const std::string_view name : names)
    for (const Channel &channel : channels)
      if ((channel.kind == Kind::Color) == isColor &&
          PhString::toLower(channel.name) == name)
        return &channel;
  return nullptr;
}

const PhVolumeChannels3d::Channel *
PhVolumeChannels3d::color(const Channels &channels, const std::string &name) {
  return name.empty() ? called(channels,
                               {"cd", "color", "colour", "albedo", "rgb"}, true)
                      : named(channels, name);
}

std::string PhVolumeChannels3d::options(const PhVolumeResource *volume,
                                        bool isColor) {
  std::string options = "\tAuto";
  if (volume)
    for (const Channel &channel : volume->film()->contents.channels)
      if ((channel.kind == Kind::Color) == isColor)
        options += "\n" + channel.name;
  return options;
}
