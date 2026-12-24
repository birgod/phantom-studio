#include "animation/PhAnimationChannel.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>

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

double PhAnimationChannel::autoSlope(size_t i) const {
  const auto slope = [&](size_t from, size_t to) {
    const double dt = _keys[to].time - _keys[from].time;
    return dt > 0.0 ? (_keys[to].value - _keys[from].value) / dt : 0.0;
  };
  const size_t last = _keys.size() - 1;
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

double PhAnimationChannel::evaluate(double time) const {
  const size_t n = _keys.size();
  if (n == 0)
    return 0.0;
  if (n == 1 || time <= _keys.front().time)
    return _keys.front().value;
  if (time >= _keys.back().time)
    return _keys.back().value;

  // Segment [i, i+1] with keys[i].time <= time < keys[i+1].time.
  size_t i = 0;
  while (i + 1 < n && _keys[i + 1].time <= time)
    ++i;

  const PhKeyframe &k0 = _keys[i];
  const PhKeyframe &k1 = _keys[i + 1];
  const double dt = k1.time - k0.time;
  if (dt <= 0.0)
    return k1.value;

  const double u = (time - k0.time) / dt;

  switch (k0.interp) {
  case PhKeyInterp::Constant:
    return k0.value;
  case PhKeyInterp::Linear:
    return k0.value + (k1.value - k0.value) * u;
  case PhKeyInterp::Bezier:
  case PhKeyInterp::Auto: {
    double m0, m1;
    if (k0.interp == PhKeyInterp::Bezier) {
      m0 = k0.outTangent;
      m1 = k1.inTangent;
    } else {
      m0 = autoSlope(i);
      m1 = autoSlope(i + 1);
    }
    // Hermite basis; tangents are value/sec so scale by the segment length.
    const double u2 = u * u;
    const double u3 = u2 * u;
    const double h00 = 2.0 * u3 - 3.0 * u2 + 1.0;
    const double h10 = u3 - 2.0 * u2 + u;
    const double h01 = -2.0 * u3 + 3.0 * u2;
    const double h11 = u3 - u2;
    return h00 * k0.value + h10 * (m0 * dt) + h01 * k1.value + h11 * (m1 * dt);
  }
  }
  return k0.value;
}

PH_REGISTRATION {
  PhEnum<PhKeyInterp>("KeyInterp")
      .module("Animation")
      .value("Constant", PhKeyInterp::Constant)
      .value("Linear", PhKeyInterp::Linear)
      .value("Bezier", PhKeyInterp::Bezier)
      .value("Auto", PhKeyInterp::Auto);
}

PH_REGISTRATION {
  PhType<PhKeyframe>("Keyframe")
      .module("Animation")
      .constructor<>()
      .property("time", &PhKeyframe::time)
      .property("value", &PhKeyframe::value)
      .property("inTangent", &PhKeyframe::inTangent)
      .property("outTangent", &PhKeyframe::outTangent)
      .property("interp", &PhKeyframe::interp);
}

PH_REGISTRATION {
  PhType<PhAnimationChannel>("AnimationChannel")
      .module("Animation")
      .constructor<>()
      .property("keys", &PhAnimationChannel::keys,
                &PhAnimationChannel::setKeys);
}
