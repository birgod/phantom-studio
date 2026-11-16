#include "cv/PhBoxTracking.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"

#include <algorithm>
#include <cmath>

namespace {

std::shared_ptr<const PhImage>
rgbOf(const std::shared_ptr<const PhImage> &picture) {
  if (!picture || !picture->isValid())
    return nullptr;
  if (picture->format() == PhPixelFormat::RGB8)
    return picture;
  return PhImageOps::convert(*picture, PhPixelFormat::RGB8);
}

} // namespace

float phBoxOverlap(const PhRectf &a, const PhRectf &b) {
  const float x0 = std::max(a.x(), b.x()), y0 = std::max(a.y(), b.y());
  const float x1 = std::min(a.x() + a.width(), b.x() + b.width());
  const float y1 = std::min(a.y() + a.height(), b.y() + b.height());
  const float both = std::max(0.0f, x1 - x0) * std::max(0.0f, y1 - y0);
  const float either = a.area() + b.area() - both;
  return either > 0.0f ? both / either : 0.0f;
}

PhRectf phBoxWithin(const PhRectf &box, int width, int height) {
  const float x0 = std::clamp(box.x(), 0.0f, static_cast<float>(width));
  const float y0 = std::clamp(box.y(), 0.0f, static_cast<float>(height));
  const float x1 =
      std::clamp(box.x() + box.width(), 0.0f, static_cast<float>(width));
  const float y1 =
      std::clamp(box.y() + box.height(), 0.0f, static_cast<float>(height));
  return PhRectf(x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0));
}

struct PhBoxFollower::Impl {
  std::unique_ptr<PhBoxTrackerStep> step;
  float minScore = 0.3f;
  bool started = false;
  bool found = false;
  PhRectf box;
  float score = -1.0f;
  float milliseconds = 0.0f;
};

PhBoxFollower::PhBoxFollower(std::unique_ptr<PhBoxTrackerStep> step)
    : _impl(std::make_unique<Impl>()) {
  _impl->step = std::move(step);
}

PhBoxFollower::~PhBoxFollower() = default;

void PhBoxFollower::setMinScore(float score) {
  _impl->minScore = std::clamp(score, 0.0f, 1.0f);
}

bool PhBoxFollower::started() const { return _impl->started; }
bool PhBoxFollower::found() const { return _impl->found; }
const PhRectf &PhBoxFollower::box() const { return _impl->box; }
float PhBoxFollower::score() const { return _impl->score; }
float PhBoxFollower::milliseconds() const { return _impl->milliseconds; }

bool PhBoxFollower::start(const std::shared_ptr<const PhImage> &picture,
                          const PhRectf &box, std::string &error) {
  _impl->started = _impl->found = false;
  if (!_impl->step) {
    error = "No way of following a box.";
    return false;
  }
  const auto rgb = rgbOf(picture);
  if (!rgb) {
    error = "The picture cannot be read.";
    return false;
  }
  const PhRectf within = phBoxWithin(box, rgb->width(), rgb->height());
  // A tracker learns from what is inside: a box of a pixel or two has
  // nothing to learn.
  if (within.width() < 4.0f || within.height() < 4.0f) {
    error = "The box is not in the picture.";
    return false;
  }
  const int64_t begin = PhFrameStamp::now();
  if (!_impl->step->start(*rgb, within, error))
    return false;
  _impl->milliseconds = static_cast<float>(PhFrameStamp::now() - begin) * 1e-6f;
  _impl->started = _impl->found = true;
  _impl->box = within;
  _impl->score = -1.0f;
  return true;
}

bool PhBoxFollower::follow(const std::shared_ptr<const PhImage> &picture,
                           std::string &error) {
  if (!_impl->started)
    return true;
  const auto rgb = rgbOf(picture);
  if (!rgb) {
    error = "The picture cannot be read.";
    return false;
  }
  PhRectf box = _impl->box;
  float score = -1.0f;
  bool found = false;
  const int64_t begin = PhFrameStamp::now();
  if (!_impl->step->follow(*rgb, box, score, found, error))
    return false;
  _impl->milliseconds = static_cast<float>(PhFrameStamp::now() - begin) * 1e-6f;
  _impl->score = score;
  // A way that scores is lost when it is not sure; and a box gone out of
  // the picture is nothing to follow.
  if (found && score >= 0.0f && score < _impl->minScore)
    found = false;
  const PhRectf within = phBoxWithin(box, rgb->width(), rgb->height());
  if (found && (within.width() < 1.0f || within.height() < 1.0f))
    found = false;
  _impl->found = found;
  if (found)
    _impl->box = box;
  return true;
}
