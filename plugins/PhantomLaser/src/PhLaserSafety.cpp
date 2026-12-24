#include "PhLaserSafety.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
// The mirrors are behind what they are told: the beam is still in a zone for a
// few points after it was told to leave it.
constexpr int kBehind = 3;
} // namespace

bool PhLaserZone::touches(const PhVector2f &from, const PhVector2f &to) const {
  const float half[2] = {std::abs(size.x()) * 0.5f, std::abs(size.y()) * 0.5f};
  const float a[2] = {from.x() - position.x(), from.y() - position.y()};
  const float b[2] = {to.x() - position.x(), to.y() - position.y()};
  float first = 0.0f, last = 1.0f;
  for (int axis = 0; axis < 2; ++axis) {
    const float way = b[axis] - a[axis];
    if (way == 0.0f) {
      if (std::abs(a[axis]) > half[axis])
        return false;
      continue;
    }
    const float one = (-half[axis] - a[axis]) / way;
    const float other = (half[axis] - a[axis]) / way;
    first = std::max(first, std::min(one, other));
    last = std::min(last, std::max(one, other));
  }
  return first <= last;
}

void PhLaserSafety::setLimits(PhLaserLimits limits) {
  if (limits == _limits)
    return;
  const bool otherDelay = limits.colorDelay != _limits.colorDelay;
  _limits = std::move(limits);
  if (otherDelay) {
    _delayed.assign(static_cast<size_t>(std::max(_limits.colorDelay, 0)), {});
    _next = 0;
  }
}

void PhLaserSafety::restart() {
  std::ranges::fill(_delayed, PhLaserPoint{});
  _next = 0;
  _at = _stands = {0.0f, 0.0f};
  _standing = 0;
  _forbidden = 0;
  _stopped = 0;
}

PhLaserPoint PhLaserSafety::pass(const PhLaserPoint &point) {
  PhLaserPoint out = point;
  // Not a number is nowhere: it stays where it is, and dark.
  if (!std::isfinite(out.x) || !std::isfinite(out.y))
    out = {_at.x(), _at.y()};
  out.x = std::clamp(out.x, -1.0f, 1.0f);
  out.y = std::clamp(out.y, -1.0f, 1.0f);
  if (!_delayed.empty()) {
    PhLaserPoint &light = _delayed[_next];
    std::swap(light.r, out.r);
    std::swap(light.g, out.g);
    std::swap(light.b, out.b);
    _next = (_next + 1) % _delayed.size();
  }
  const auto capped = [&](float value) {
    return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) *
                                      std::clamp(_limits.brightness, 0.0f, 1.0f)
                                : 0.0f;
  };
  out.r = capped(out.r);
  out.g = capped(out.g);
  out.b = capped(out.b);

  const PhVector2f at{out.x, out.y};
  bool stop = false;
  if (std::ranges::any_of(_limits.zones, [&](const PhLaserZone &zone) {
        return zone.touches(_at, at);
      }))
    _forbidden = kBehind + static_cast<int>(_delayed.size()) + 1;
  if (_forbidden > 0) {
    --_forbidden;
    stop = true;
  }
  if (std::hypot(at.x() - _stands.x(), at.y() - _stands.y()) > Standing) {
    _stands = at;
    _standing = 0;
  }
  if (out.isLit() && !stop && _limits.mostStanding > 0 &&
      ++_standing > _limits.mostStanding) {
    stop = true;
    ++_stopped;
  }
  _at = at;
  if (stop)
    out.r = out.g = out.b = 0.0f;
  return out;
}
