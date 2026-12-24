#include "render/PhSpriteSheet.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

namespace {
template <typename T> bool change(T &field, T value) {
  if (field == value)
    return false;
  field = value;
  return true;
}
} // namespace

bool PhSpriteSheet::setColumns(int columns) {
  return change(_columns, std::clamp(columns, 1, kMostParts));
}
bool PhSpriteSheet::setRows(int rows) {
  return change(_rows, std::clamp(rows, 1, kMostParts));
}
bool PhSpriteSheet::setFrame(int frame) {
  return change(_frame, std::max(frame, 0));
}
bool PhSpriteSheet::setFrameCount(int count) {
  return change(_frameCount, std::max(count, 0));
}
bool PhSpriteSheet::setFrameRate(float framesPerSecond) {
  if (!std::isfinite(framesPerSecond))
    return false;
  return change(_frameRate, std::clamp(framesPerSecond, 0.0f, kFastest));
}
bool PhSpriteSheet::setPlayMode(PhSpritePlayMode mode) {
  return change(_playMode, mode);
}

void PhSpriteSheet::play() {
  if (_playMode == PhSpritePlayMode::Once && _at >= length())
    _at = 0.0;
  _isPlaying = true;
}
void PhSpriteSheet::stop() {
  _isPlaying = false;
  _at = 0.0;
}

void PhSpriteSheet::pass(double seconds) {
  if (!_isPlaying || !(seconds > 0.0))
    return;
  _at += seconds * static_cast<double>(_frameRate);
  const int count = length();
  switch (_playMode) {
  case PhSpritePlayMode::Loop:
    _at = std::fmod(_at, count);
    break;
  case PhSpritePlayMode::BackAndForth:
    _at = std::fmod(_at, std::max(2 * (count - 1), 1));
    break;
  case PhSpritePlayMode::Once:
    if (_at >= count) {
      _at = count;
      _isPlaying = false;
    }
    break;
  }
}

int PhSpriteSheet::length() const {
  const int all = _columns * _rows;
  const int left = all - _frame % all;
  return _frameCount > 0 ? std::min(_frameCount, left) : left;
}

int PhSpriteSheet::played() const {
  const int count = length();
  // Steps of time add up to a little less than a whole part now and then.
  const auto at = static_cast<int>(_at + 1e-6);
  switch (_playMode) {
  case PhSpritePlayMode::Loop:
    return at % count;
  case PhSpritePlayMode::BackAndForth: {
    const int round = at % std::max(2 * (count - 1), 1);
    return round < count ? round : 2 * (count - 1) - round;
  }
  case PhSpritePlayMode::Once:
    break;
  }
  return std::min(at, count - 1);
}

int PhSpriteSheet::currentFrame() const {
  return _frame % (_columns * _rows) + played();
}

PhRectf PhSpriteSheet::source() const {
  const int part = currentFrame();
  const float width = 1.0f / static_cast<float>(_columns);
  const float height = 1.0f / static_cast<float>(_rows);
  return {static_cast<float>(part % _columns) * width,
          static_cast<float>(part / _columns) * height, width, height};
}

PH_REGISTRATION {
  PhEnum<PhSpritePlayMode>("SpritePlayMode")
      .module("Render")
      .value("Loop", PhSpritePlayMode::Loop)
      .value("Once", PhSpritePlayMode::Once)
      .value("BackAndForth", PhSpritePlayMode::BackAndForth);
}
