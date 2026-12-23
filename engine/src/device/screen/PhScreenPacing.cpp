#include "device/screen/PhScreenPacing.hpp"

#include "core/PhHostClock.hpp"

#include <algorithm>

void PhScreenPacing::holds() { _held = _fresh = true; }
void PhScreenPacing::holdsNone() { _held = _fresh = false; }

void PhScreenPacing::setCrop(const PhScreenCrop &crop) {
  if (_crop == crop)
    return;
  _crop = crop;
  _fresh = _held;
}

void PhScreenPacing::setMaxRate(double perSecond) {
  _apart = perSecond > 0.0 ? static_cast<int64_t>(1e9 / perSecond) : 0;
}

std::chrono::milliseconds
PhScreenPacing::wait(std::chrono::milliseconds budget) const {
  if (!_fresh)
    return budget;
  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::nanoseconds(_given + _apart - PhHostClock::now()));
  return std::clamp(left, std::chrono::milliseconds(0), budget);
}

bool PhScreenPacing::take() {
  const int64_t now = PhHostClock::now();
  if (!_fresh || now < _given + _apart)
    return false;
  _fresh = false;
  _given = now;
  return true;
}
