#include "animation/PhLottieValue.hpp"

#include "math/PhTween.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace {

using Key = PhLottieValue::Key;
using Numbers = std::vector<double>;

// Into how many pieces a curve is cut to measure it.
constexpr int kPieces = 64;
constexpr double kSame = 1e-9;

double numberOf(const PhArchive &value) {
  const double number = value.asDouble();
  return std::isfinite(number) ? number : 0.0;
}

Numbers numbersOf(const PhArchive &value, size_t count, double otherwise) {
  Numbers numbers;
  if (value.isNumber())
    numbers.push_back(numberOf(value));
  else if (value.isArray())
    for (const PhArchive &each : value.elements())
      numbers.push_back(numberOf(each));
  if (count > 0)
    numbers.resize(count, otherwise);
  return numbers;
}

// A handle: x and y are a number each, or a list of them.
std::vector<PhVector2f> handlesOf(const PhArchive &handle) {
  const Numbers x = numbersOf(handle["x"], 0, 0.0),
                y = numbersOf(handle["y"], 0, 0.0);
  std::vector<PhVector2f> handles;
  for (size_t i = 0; i < std::min(x.size(), y.size()); ++i)
    handles.emplace_back(static_cast<float>(x[i]), static_cast<float>(y[i]));
  return handles;
}

double lerp(double a, double b, double by) { return a + (b - a) * by; }

// The place on a curve, and which way it goes there.
struct Curve {
  std::array<std::array<double, 2>, 4> p{};

  std::array<double, 2> place(double s) const {
    const double r = 1.0 - s;
    std::array<double, 2> at{};
    for (size_t i = 0; i < 2; ++i)
      at[i] = r * r * r * p[0][i] + 3.0 * r * r * s * p[1][i] +
              3.0 * r * s * s * p[2][i] + s * s * s * p[3][i];
    return at;
  }
  std::array<double, 2> way(double s) const {
    const double r = 1.0 - s;
    std::array<double, 2> at{};
    for (size_t i = 0; i < 2; ++i)
      at[i] = 3.0 *
              (r * r * (p[1][i] - p[0][i]) + 2.0 * r * s * (p[2][i] - p[1][i]) +
               s * s * (p[3][i] - p[2][i]));
    return at;
  }
  // Where on it that part of its length is over. Beyond its ends it goes on.
  double after(double part) const {
    if (part <= 0.0 || part >= 1.0)
      return part;
    std::array<double, kPieces + 1> length{};
    auto before = place(0.0);
    for (int i = 1; i <= kPieces; ++i) {
      const auto now = place(static_cast<double>(i) / kPieces);
      length[static_cast<size_t>(i)] =
          length[static_cast<size_t>(i - 1)] +
          std::hypot(now[0] - before[0], now[1] - before[1]);
      before = now;
    }
    const double wanted = part * length.back();
    if (!(wanted > 0.0))
      return part;
    const auto next = std::ranges::lower_bound(length, wanted);
    const auto at = static_cast<size_t>(next - length.begin());
    const double from = length[at - 1], to = length[at];
    return (static_cast<double>(at - 1) +
            (to > from ? (wanted - from) / (to - from) : 0.0)) /
           kPieces;
  }
};

Curve curveOf(const Key &from, const Key &to) {
  Curve curve;
  for (size_t i = 0; i < 2; ++i)
    curve.p[0][i] = from.numbers[i], curve.p[3][i] = to.numbers[i],
    curve.p[1][i] = from.numbers[i] + (i < from.out.size() ? from.out[i] : 0.0),
    curve.p[2][i] = to.numbers[i] + (i < from.in.size() ? from.in[i] : 0.0);
  return curve;
}

double progressOf(const Key &from, const Key &to, double frame, size_t number) {
  const double part = (frame - from.at) / (to.at - from.at);
  return from.isEased()
             ? PhTween::bezier(part, from.leaves(number), from.arrives(number))
             : part;
}

} // namespace

PhVector2f Key::leaves(size_t number) const {
  return leave[std::min(number, leave.size() - 1)];
}
PhVector2f Key::arrives(size_t number) const {
  return arrive[std::min(number, arrive.size() - 1)];
}

PhLottieValue::PhLottieValue(std::vector<double> numbers)
    : _numbers(std::move(numbers)) {}

template <typename Read>
PhLottieValue PhLottieValue::read(const PhArchive &keys, const Read &numbers) {
  PhLottieValue made;
  Numbers last; // where the key before ended, in files that say so
  for (const PhArchive &each : keys.elements()) {
    if (!each.isObject())
      continue;
    Key key;
    key.at = numberOf(each["t"]);
    if (each.has("s"))
      key.numbers = numbers(each["s"]);
    else if (!last.empty())
      key.numbers = last;
    else if (!made._keys.empty())
      key.numbers = made._keys.back().numbers;
    if (key.numbers.empty())
      continue;
    last = each.has("e") ? numbers(each["e"]) : Numbers();
    key.holds = each["h"].asInt() != 0 || each["h"].asBool();
    if (each["o"].isObject() && each["i"].isObject()) {
      key.leave = handlesOf(each["o"]);
      key.arrive = handlesOf(each["i"]);
      if (key.leave.empty() || key.arrive.empty())
        key.leave = key.arrive = {};
    }
    key.out = numbersOf(each["to"], 0, 0.0);
    key.in = numbersOf(each["ti"], 0, 0.0);
    made._keys.push_back(std::move(key));
  }
  made.settle();
  return made;
}

PhLottieValue PhLottieValue::of(const PhArchive &property, size_t count,
                                double otherwise) {
  const PhArchive &value = property.isObject() ? property["k"] : property;
  const auto numbers = [&](const PhArchive &from) {
    return numbersOf(from, count, otherwise);
  };
  if (value.isArray() && value[size_t{0}].isObject()) {
    PhLottieValue made = read(value, numbers);
    if (made._numbers.empty())
      made._numbers.assign(count, otherwise);
    return made;
  }
  return PhLottieValue(numbers(value));
}

PhLottieValue PhLottieValue::pathOf(const PhArchive &property) {
  std::optional<bool> closed;
  const auto numbers = [&](const PhArchive &from) {
    const PhArchive &path = from.isArray() ? from[size_t{0}] : from;
    const PhArchive &points = path["v"], &ins = path["i"], &outs = path["o"];
    if (!closed)
      closed = path["c"].asBool() || path["c"].asInt() != 0;
    Numbers all;
    all.reserve(points.size() * kPoint);
    for (size_t i = 0; i < points.size(); ++i)
      for (const PhArchive *of : {&points, &ins, &outs}) {
        all.push_back(numberOf((*of)[i][size_t{0}]));
        all.push_back(numberOf((*of)[i][size_t{1}]));
      }
    return all;
  };
  const PhArchive &value = property["k"];
  PhLottieValue made = value.isArray() && value[size_t{0}].has("t")
                           ? read(value, numbers)
                           : PhLottieValue(numbers(value));
  made._closed = closed.value_or(false);
  return made;
}

void PhLottieValue::settle() {
  std::ranges::stable_sort(_keys, {}, &Key::at);
  // Of several at one time the last one is what comes after it.
  for (size_t i = 0; i + 1 < _keys.size();)
    if (_keys[i + 1].at - _keys[i].at < 1e-6)
      _keys.erase(_keys.begin() + static_cast<std::ptrdiff_t>(i));
    else
      ++i;
  if (_keys.empty())
    return;
  _numbers = _keys.front().numbers;
  bool isStill = true;
  for (size_t i = 0; i < _keys.size() && isStill; ++i) {
    isStill = _keys[i].numbers.size() == _numbers.size() &&
              std::ranges::equal(
                  _keys[i].numbers, _numbers,
                  [](double a, double b) { return std::abs(a - b) < kSame; }) &&
              !(i + 1 < _keys.size() && goesAlongACurve(i));
  }
  if (isStill)
    _keys.clear();
}

std::optional<size_t> PhLottieValue::keyBefore(double frame) const {
  if (_keys.empty() || frame < _keys.front().at || frame >= _keys.back().at)
    return std::nullopt;
  const auto next = std::ranges::upper_bound(_keys, frame, {}, &Key::at);
  return static_cast<size_t>(next - _keys.begin()) - 1;
}

bool PhLottieValue::goesAlongACurve(size_t key) const {
  if (key + 1 >= _keys.size())
    return false;
  const Key &from = _keys[key], &to = _keys[key + 1];
  if (from.holds || from.numbers.size() < 2 || to.numbers.size() < 2 ||
      (from.out.empty() && from.in.empty()))
    return false;
  // On the line between the two, one after the other, the handles do nothing.
  const Curve curve = curveOf(from, to);
  const double x = curve.p[3][0] - curve.p[0][0],
               y = curve.p[3][1] - curve.p[0][1], length = std::hypot(x, y);
  const double slack = 1e-4 * length + 1e-6;
  double before = 0.0;
  for (size_t i = 1; i < 3; ++i) {
    const double dx = curve.p[i][0] - curve.p[0][0],
                 dy = curve.p[i][1] - curve.p[0][1];
    if (!(length > 0.0)) {
      if (std::hypot(dx, dy) > slack)
        return true;
      continue;
    }
    const double along = (dx * x + dy * y) / length,
                 beside = (dx * y - dy * x) / length;
    if (std::abs(beside) > slack || along < before - slack ||
        along > length + slack)
      return true;
    before = along;
  }
  return false;
}

std::vector<double> PhLottieValue::at(double frame) const {
  if (_keys.empty())
    return _numbers;
  const auto key = keyBefore(frame);
  if (!key)
    return frame < _keys.front().at ? _numbers : _keys.back().numbers;
  const Key &from = _keys[*key], &to = _keys[*key + 1];
  if (from.holds || from.numbers.size() != to.numbers.size())
    return from.numbers;
  if (goesAlongACurve(*key)) {
    const Curve curve = curveOf(from, to);
    const auto at = curve.place(curve.after(progressOf(from, to, frame, 0)));
    Numbers numbers = from.numbers;
    numbers[0] = at[0];
    numbers[1] = at[1];
    return numbers;
  }
  Numbers numbers(from.numbers.size());
  const bool isOne = from.leave.size() < 2 && from.arrive.size() < 2;
  double progress = progressOf(from, to, frame, 0);
  for (size_t i = 0; i < numbers.size(); ++i) {
    if (!isOne && i > 0)
      progress = progressOf(from, to, frame, i);
    numbers[i] = lerp(from.numbers[i], to.numbers[i], progress);
  }
  return numbers;
}

double PhLottieValue::at(double frame, size_t number) const {
  const auto of = [number](const Numbers &numbers) {
    return number < numbers.size() ? numbers[number] : 0.0;
  };
  const auto key = keyBefore(frame);
  if (!key)
    return _keys.empty() || frame < _keys.front().at ? of(_numbers)
                                                     : of(_keys.back().numbers);
  const Key &from = _keys[*key], &to = _keys[*key + 1];
  if (from.holds || from.numbers.size() != to.numbers.size())
    return of(from.numbers);
  if (goesAlongACurve(*key))
    return of(at(frame));
  return lerp(of(from.numbers), of(to.numbers),
              progressOf(from, to, frame, number));
}

double PhLottieValue::direction(double frame) const {
  if (_keys.size() < 2)
    return 0.0;
  const size_t key = keyBefore(frame).value_or(
      frame < _keys.front().at ? 0 : _keys.size() - 2);
  const Key &from = _keys[key], &to = _keys[key + 1];
  if (from.numbers.size() < 2 || to.numbers.size() < 2)
    return 0.0;
  if (!goesAlongACurve(key))
    return std::atan2(to.numbers[1] - from.numbers[1],
                      to.numbers[0] - from.numbers[0]);
  const Curve curve = curveOf(from, to);
  const double part = std::clamp(
      progressOf(from, to, std::clamp(frame, from.at, to.at), 0), 0.0, 1.0);
  // At its very ends a handle may be on the point.
  const auto way = curve.way(std::clamp(curve.after(part), 0.01, 0.99));
  return std::atan2(way[1], way[0]);
}

std::vector<double> PhLottieValue::stopsOf(const std::vector<double> &from,
                                           size_t count) {
  if (count == 0 || count * 4 > from.size())
    count = from.size() / 4;
  struct Place {
    double at;
    size_t stop; // of the colours; `count` where only the opacity has one
  };
  std::vector<Place> places;
  for (size_t i = 0; i < count; ++i)
    places.push_back({from[i * 4], i});
  for (size_t i = count * 4; i + 1 < from.size(); i += 2)
    if (std::ranges::none_of(places, [&](const Place &place) {
          return std::abs(place.at - from[i]) < 1e-6;
        }))
      places.push_back({from[i], count});
  std::ranges::stable_sort(places, {}, &Place::at);
  const auto mix = [&](double at, size_t first, size_t end, size_t step,
                       size_t number) {
    for (size_t i = first; i + step <= end; i += step)
      if (from[i] >= at - 1e-9) {
        if (i == first || from[i] - from[i - step] < 1e-9)
          return from[i + number];
        const double part = (at - from[i - step]) / (from[i] - from[i - step]);
        const double a = from[i - step + number], b = from[i + number];
        return a + (b - a) * part;
      }
    return from[(end - first) / step * step + first - step + number];
  };
  Numbers made;
  for (const auto &[at, stop] : places) {
    made.push_back(at);
    // Two at one place are a hard edge: each has its own colour.
    for (size_t i = 1; i < 4; ++i)
      made.push_back(stop < count ? from[stop * 4 + i]
                                  : mix(at, 0, count * 4, 4, i));
    const size_t opacity = count * 4 + stop * 2;
    made.push_back(from.size() < count * 4 + 2 ? 1.0
                   : stop < count && opacity + 1 < from.size() &&
                           std::abs(from[opacity] - at) < 1e-6
                       ? from[opacity + 1]
                       : mix(at, count * 4, from.size(), 2, 1));
  }
  return made;
}
