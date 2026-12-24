#include "render/PhSpriteSheet.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhSpriteFrames.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace {
// Steps of time add up to a little less than a whole part now and then.
constexpr double kNearly = 1e-6;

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
bool PhSpriteSheet::setMargin(int pixels) {
  return change(_margin, std::clamp(pixels, 0, kWidestGap));
}
bool PhSpriteSheet::setSpacing(int pixels) {
  return change(_spacing, std::clamp(pixels, 0, kWidestGap));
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

int PhSpriteSheet::round() const {
  return _playMode == PhSpritePlayMode::BackAndForth
             ? std::max(2 * (length() - 1), 1)
             : length();
}

bool PhSpriteSheet::isTimed() const {
  return _frameRate <= 0.0f && _frames && !_order.empty() &&
         std::ranges::any_of(_order, [&](int frame) {
           return _frames->frames[static_cast<size_t>(frame)].seconds > 0.0;
         });
}

double PhSpriteSheet::secondsAt(int step) const {
  const int part = _frame % all() + partAt(step);
  const double seconds =
      _frames->frames[static_cast<size_t>(_order[static_cast<size_t>(part)])]
          .seconds;
  return std::max(seconds, 1.0 / kFastest);
}

void PhSpriteSheet::pass(double seconds) {
  if (!_isPlaying || !(seconds > 0.0) || !std::isfinite(seconds))
    return;
  const int steps = round();
  const bool once = _playMode == PhSpritePlayMode::Once;
  if (!isTimed()) {
    _at += seconds * static_cast<double>(_frameRate);
  } else {
    if (!once) {
      double whole = 0.0;
      for (int step = 0; step < steps; ++step)
        whole += secondsAt(step);
      seconds = std::fmod(seconds, whole);
    }
    while (seconds > 0.0 && !(once && _at >= steps)) {
      const int step = static_cast<int>(_at + kNearly);
      const double length = secondsAt(step);
      const double left = std::max(step + 1.0 - _at, 0.0) * length;
      if (seconds < left) {
        _at += seconds / length;
        break;
      }
      seconds -= left;
      _at = step + 1.0;
    }
  }
  if (!once) {
    _at = std::fmod(_at, steps);
  } else if (_at >= steps) {
    _at = steps;
    _isPlaying = false;
  }
}

void PhSpriteSheet::setFrames(std::shared_ptr<const PhSpriteFrames> frames,
                              const std::string &animation) {
  if (_frames == frames && _animation == animation)
    return;
  if (_animation != animation || !_frames != !frames)
    _at = 0.0;
  _frames = std::move(frames);
  _animation = animation;
  _order.clear();
  if (!_frames)
    return;
  if (const auto *named = _frames->findAnimation(animation)) {
    _order = named->frames;
    return;
  }
  _order.resize(_frames->frames.size());
  std::iota(_order.begin(), _order.end(), 0);
}

int PhSpriteSheet::all() const {
  return _frames ? std::max(static_cast<int>(_order.size()), 1)
                 : _columns * _rows;
}

int PhSpriteSheet::length() const {
  const int left = all() - _frame % all();
  return _frameCount > 0 ? std::min(_frameCount, left) : left;
}

int PhSpriteSheet::partAt(int step) const {
  const int count = length();
  if (_playMode == PhSpritePlayMode::Once)
    return std::min(step, count - 1);
  const int at = step % round();
  return at < count ? at : 2 * (count - 1) - at;
}

int PhSpriteSheet::currentFrame() const {
  return _frame % all() + partAt(static_cast<int>(_at + kNearly));
}

PhRectf PhSpriteSheet::ofFile(const PhRectf &pixels,
                              const PhVector2i &picture) const {
  // By the size it was packed in: the picture may have been made smaller.
  const float width = _frames->size.x() > 0.0f
                          ? _frames->size.x()
                          : static_cast<float>(picture.x());
  const float height = _frames->size.y() > 0.0f
                           ? _frames->size.y()
                           : static_cast<float>(picture.y());
  if (width <= 0.0f || height <= 0.0f)
    return {0.0f, 0.0f, 0.0f, 0.0f};
  return {pixels.x() / width, pixels.y() / height, pixels.width() / width,
          pixels.height() / height};
}

PhRectf PhSpriteSheet::source(const PhVector2i &picture) const {
  const int part = currentFrame();
  if (_frames) {
    if (_order.empty())
      return {0.0f, 0.0f, 0.0f, 0.0f};
    return ofFile(
        _frames->frames[static_cast<size_t>(_order[static_cast<size_t>(part)])]
            .part,
        picture);
  }
  // From where to where along one side, in fractions of it.
  const auto along = [&](int index, int count, int pixels) {
    const float gaps =
        2.0f * static_cast<float>(_margin) +
        static_cast<float>(count - 1) * static_cast<float>(_spacing);
    const auto side = static_cast<float>(pixels);
    if (gaps <= 0.0f || side <= gaps) {
      const float length = 1.0f / static_cast<float>(count);
      return std::pair(static_cast<float>(index) * length, length);
    }
    const float length = (side - gaps) / static_cast<float>(count);
    const float from =
        static_cast<float>(_margin) +
        static_cast<float>(index) * (length + static_cast<float>(_spacing));
    return std::pair(from / side, length / side);
  };
  const auto [x, width] = along(part % _columns, _columns, picture.x());
  const auto [y, height] = along(part / _columns, _rows, picture.y());
  return {x, y, width, height};
}

PhRectf PhSpriteSheet::whole(const PhVector2i &picture) const {
  if (!_frames)
    return source(picture);
  if (_order.empty())
    return {0.0f, 0.0f, 0.0f, 0.0f};
  return ofFile(_frames
                    ->frames[static_cast<size_t>(
                        _order[static_cast<size_t>(currentFrame())])]
                    .whole,
                picture);
}

PH_REGISTRATION {
  PhEnum<PhSpritePlayMode>("SpritePlayMode")
      .module("Render")
      .value("Loop", PhSpritePlayMode::Loop)
      .value("Once", PhSpritePlayMode::Once)
      .value("BackAndForth", PhSpritePlayMode::BackAndForth);
}
