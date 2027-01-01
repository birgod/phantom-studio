#include "scene/PhMovingDetail.hpp"

#include <algorithm>
#include <array>

namespace {
constexpr std::array kSteps = {1.0f, 1.5f, 2.0f, 3.0f,
                               PhMovingDetail::kCoarsest};
constexpr int kLast = static_cast<int>(kSteps.size()) - 1;
// So many late ones in a row are no hitch.
constexpr int kLate = 3;
// Those on their way when it changes are still as they were before.
constexpr int kOnTheirWay = 2;
} // namespace

float PhMovingDetail::next(bool isMoved, bool isLate, int64_t now,
                           int64_t period) {
  if (isMoved && isAtRest(now)) {
    // What was too much the last time need not be now.
    _step = std::max(_step - 1, 0);
    _late = 0;
  } else if (isMoved) {
    const int64_t took = now - _drawnAt;
    // No finer before it rests: it would go back and forth.
    if (isLate && took > period + period / 2)
      ++_late;
    else
      _late = std::max(_late - 1, std::min(_late, 0));
    if (_late >= kLate && _step < kLast) {
      _step = std::min(_step + (took > period * 5 / 2 ? 2 : 1), kLast);
      _late = -kOnTheirWay;
    }
  }
  if (isMoved)
    _movedAt = now;
  _drawnAt = now;
  _shown = isAtRest(now) ? 1.0f : kSteps[static_cast<size_t>(_step)];
  return _shown;
}