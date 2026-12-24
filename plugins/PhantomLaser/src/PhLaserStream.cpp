#include "PhLaserStream.hpp"

#include <algorithm>

namespace {
// How long it is dark at a time while there is nothing to draw, and before it
// begins.
constexpr size_t kDark = 24;
} // namespace

void PhLaserStream::restart() {
  _safety.restart();
  _at = {0.0f, 0.0f};
  _ahead.assign(kDark, {});
  _taken = 0;
  _round = 0;
}

void PhLaserStream::refill() {
  _ahead.clear();
  _taken = 0;
  const auto plan = _picture ? _picture() : nullptr;
  if (!plan || plan->empty()) {
    phLaserJump(_ahead, _at, {0.0f, 0.0f}, _jumpStep);
    _ahead.resize(_ahead.size() + kDark);
    _round = 0;
  } else {
    const PhLaserPoint &first = plan->points.front();
    phLaserJump(_ahead, _at, {first.x, first.y}, _jumpStep);
    _ahead.insert(_ahead.end(), plan->points.begin(), plan->points.end());
    _round = _ahead.size();
  }
  _at = {_ahead.back().x, _ahead.back().y};
}

void PhLaserStream::take(size_t count, std::vector<PhLaserPoint> &out) {
  out.reserve(out.size() + count);
  while (count > 0) {
    if (_taken == _ahead.size())
      refill();
    const size_t some = std::min(count, _ahead.size() - _taken);
    for (size_t i = 0; i < some; ++i)
      out.push_back(_safety.pass(_ahead[_taken + i]));
    _taken += some;
    count -= some;
  }
}
