#include "animation/PhAnimationChannel.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

void PhAnimationChannel::setKeys(std::vector<PhKeyframe> keys) {
  _keys = std::move(keys);
  sort();
}

void PhAnimationChannel::sort() {
  std::stable_sort(
      _keys.begin(), _keys.end(),
      [](const PhKeyframe &a, const PhKeyframe &b) { return a.time < b.time; });
}

double PhAnimationChannel::startTime() const {
  return _keys.empty() ? 0.0 : _keys.front().time;
}

double PhAnimationChannel::endTime() const {
  return _keys.empty() ? 0.0 : _keys.back().time;
}

size_t PhAnimationChannel::insertKey(const PhKeyframe &key) {
  // Replace a key sharing the same time (within epsilon).
  for (size_t i = 0; i < _keys.size(); ++i) {
    if (std::abs(_keys[i].time - key.time) < 1e-9) {
      _keys[i] = key;
      return i;
    }
  }
  auto it = std::upper_bound(
      _keys.begin(), _keys.end(), key.time,
      [](double t, const PhKeyframe &k) { return t < k.time; });
  auto pos = _keys.insert(it, key);
  return static_cast<size_t>(pos - _keys.begin());
}

void PhAnimationChannel::removeKey(size_t index) {
  if (index < _keys.size())
    _keys.erase(_keys.begin() + static_cast<std::ptrdiff_t>(index));
}

namespace {

// The slope (per second) Auto has at key i, of whatever each key stands for.
template <typename ValueOf>
double autoSlope(const std::vector<PhKeyframe> &keys, size_t i,
                 ValueOf &&valueOf) {
  const auto slope = [&](size_t from, size_t to) {
    const double dt = keys[to].time - keys[from].time;
    return dt > 0.0 ? (valueOf(to) - valueOf(from)) / dt : 0.0;
  };
  const size_t last = keys.size() - 1;
  if (last == 0)
    return 0.0;
  if (i == 0 || i == last)
    return i == 0 ? slope(0, 1) : slope(last - 1, last);
  const double before = slope(i - 1, i), after = slope(i, i + 1);
  // Level where it turns back or stays as it is. A cubic no steeper at its ends
  // than three times the way between them never goes past either (Fritsch and
  // Carlson).
  if (before * after <= 0.0)
    return 0.0;
  const double most = 3.0 * std::min(std::abs(before), std::abs(after));
  return std::clamp(slope(i - 1, i + 1), -most, most);
}

// From one value to the next, leaving and arriving at a slope of so much for
// all of the way.
double hermite(double from, double to, double leaving, double arriving,
               double u) {
  const double u2 = u * u;
  const double u3 = u2 * u;
  return (2.0 * u3 - 3.0 * u2 + 1.0) * from + (u3 - 2.0 * u2 + u) * leaving +
         (3.0 * u2 - 2.0 * u3) * to + (u3 - u2) * arriving;
}

} // namespace

// The key passed last and how much of the time to the next is over.
PhAnimationChannel::Place PhAnimationChannel::segmentAt(double time) const {
  const size_t n = _keys.size();
  if (n < 2 || time <= _keys.front().time)
    return {};
  if (time >= _keys.back().time)
    return {n - 1, 0.0, 0.0};
  size_t i = 0;
  while (i + 1 < n && _keys[i + 1].time <= time)
    ++i;
  const double dt = _keys[i + 1].time - _keys[i].time;
  if (dt <= 0.0)
    return {i + 1, 0.0, 0.0};
  const double part = (time - _keys[i].time) / dt;
  return {i, part, part};
}

PhAnimationChannel::Place PhAnimationChannel::placeAt(double time) const {
  Place place = segmentAt(time);
  if (place.part <= 0.0)
    return place;
  const size_t i = place.key;
  if (_keys[i].interp != PhKeyInterp::Auto) {
    place.progress = _keys[i].progress(place.part);
    return place;
  }
  // As fast as it comes to one key it leaves it.
  const double dt = _keys[i + 1].time - _keys[i].time;
  const auto count = [](size_t key) { return static_cast<double>(key); };
  place.progress = hermite(0.0, 1.0, autoSlope(_keys, i, count) * dt,
                           autoSlope(_keys, i + 1, count) * dt, place.part);
  return place;
}

double PhAnimationChannel::evaluate(double time) const {
  if (_keys.empty())
    return 0.0;
  const Place place = segmentAt(time);
  const size_t i = place.key;
  const PhKeyframe &k0 = _keys[i];
  if (place.part <= 0.0)
    return k0.value;
  const PhKeyframe &k1 = _keys[i + 1];

  if (k0.interp == PhKeyInterp::Bezier || k0.interp == PhKeyInterp::Auto) {
    const auto value = [this](size_t key) { return _keys[key].value; };
    const bool given = k0.interp == PhKeyInterp::Bezier;
    const double m0 = given ? k0.outTangent : autoSlope(_keys, i, value);
    const double m1 = given ? k1.inTangent : autoSlope(_keys, i + 1, value);
    const double dt = k1.time - k0.time;
    return hermite(k0.value, k1.value, m0 * dt, m1 * dt, place.part);
  }
  return k0.value + (k1.value - k0.value) * k0.progress(place.part);
}
PH_REGISTRATION {
  PhType<PhAnimationChannel>("AnimationChannel")
      .module("Animation")
      .constructor<>()
      .property("keys", &PhAnimationChannel::keys,
                &PhAnimationChannel::setKeys);
}
