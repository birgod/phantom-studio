#include "scene/PhMovingDetail.hpp"

#include <algorithm>
#include <span>

namespace {
using Detail = PhMovingDetail::Detail;

// The first of each is how it is at rest. Half the pixels last: they show more
// than triangles do.
constexpr Detail kFull[] = {{}};
constexpr Detail kAuto[] = {{1.0f, 1.0f}, {1.5f, 1.0f}, {2.0f, 1.0f},
                            {3.0f, 1.0f}, {4.0f, 1.0f}, {4.0f, 0.5f}};
constexpr Detail kFast[] = {{2.0f, 0.5f}, {3.0f, 0.5f}, {4.0f, 0.5f}};

std::span<const Detail> stepsOf(PhViewQuality quality) {
  switch (quality) {
  case PhViewQuality::High:
    return kFull;
  case PhViewQuality::Fast:
    return kFast;
  case PhViewQuality::Auto:
    break;
  }
  return kAuto;
}

// So many late ones in a row are no hitch.
constexpr int kLate = 3;
// Those on their way when it changes are still as they were before.
constexpr int kOnTheirWay = 2;
} // namespace

Detail PhMovingDetail::atRest(PhViewQuality quality) {
  return stepsOf(quality).front();
}

Detail PhMovingDetail::next(PhViewQuality quality, bool isMoved, bool isLate,
                            int64_t now, int64_t period) {
  if (quality != _quality) {
    *this = {};
    _quality = quality;
  }
  const std::span<const Detail> steps = stepsOf(quality);
  const int last = static_cast<int>(steps.size()) - 1;
  if (isMoved && isAtRest(now)) {
    // What was too much the last time need not be now.
    if (_late < kLate)
      _step = std::max(_step - 1, 0);
    _late = 0;
  } else if (isMoved) {
    const int64_t took = now - _drawnAt;
    // No finer before it rests: it would go back and forth.
    if (isLate && took > period + period / 2)
      _late = std::min(_late + 1, kLate);
    else
      _late = std::max(_late - 1, std::min(_late, 0));
    if (_late >= kLate && _step < last) {
      _step = std::min(_step + (took > period * 5 / 2 ? 2 : 1), last);
      _late = -kOnTheirWay;
    }
  }
  if (isMoved)
    _movedAt = now;
  _drawnAt = now;
  _shown = steps[isAtRest(now) ? 0 : static_cast<size_t>(_step)];
  return _shown;
}
