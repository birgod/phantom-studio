#include "timeline/PhKeyCuts.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>

namespace PhKeyCuts {

namespace {

constexpr double kKeyEpsilon = 1e-6;
// Of all of the way: half a pixel of a thousand.
constexpr double kTolerance = 5e-4;
constexpr int kMostHalvings = 7;

using Easing = PhTweenEasing;
// How much of the way is done by a part of the time.
using Progress = std::function<double(double)>;

// Time across, the way up.
struct Cubic {
  std::array<double, 4> x, y;
};
using Between = std::function<Cubic(double, double)>;

// The curve a key with handles has, from one place along it to another.
Cubic along(const PhKeyEase &ease, double from, double to) {
  const auto part = [&](double p1, double p2) {
    const std::array<double, 4> p{0.0, p1, p2, 1.0};
    // Its blossom: each of the two as often as it takes.
    const auto at = [&](double a, double b, double c) {
      const double ab = std::lerp(p[0], p[1], a), bc = std::lerp(p[1], p[2], a),
                   cd = std::lerp(p[2], p[3], a);
      return std::lerp(std::lerp(ab, bc, b), std::lerp(bc, cd, b), c);
    };
    return std::array<double, 4>{at(from, from, from), at(from, from, to),
                                 at(from, to, to), at(to, to, to)};
  };
  return {
      part(PhTween::clamp01(ease.leave.x()), PhTween::clamp01(ease.arrive.x())),
      part(ease.leave.y(), ease.arrive.y())};
}
double placeAlong(const PhKeyEase &ease, double time) {
  double low = 0.0, high = 1.0;
  for (int i = 0; i < 50; ++i) {
    const double middle = (low + high) / 2.0;
    (along(ease, 0.0, middle).x[3] < time ? low : high) = middle;
  }
  return (low + high) / 2.0;
}

// The cubic of the time that is where another curve is at both ends and at the
// thirds between them.
Cubic through(const Progress &progress, double from, double to) {
  const double third = (to - from) / 3.0;
  const std::array<double, 4> x{from, from + third, to - third, to};
  std::array<double, 4> y{};
  std::ranges::transform(x, y.begin(), progress);
  return {x,
          {y[0], (-5.0 * y[0] + 18.0 * y[1] - 9.0 * y[2] + 2.0 * y[3]) / 6.0,
           (2.0 * y[0] - 9.0 * y[1] + 18.0 * y[2] - 5.0 * y[3]) / 6.0, y[3]}};
}

// A part of a quarter of a circle, by the angle: from the level to the upright,
// or the other way.
Cubic arc(bool toUpright, double from, double to) {
  const double handle = 4.0 / 3.0 * std::tan((to - from) / 4.0);
  // Leaving along the level: as far across as up at the other end.
  const std::array<double, 4> level{
      std::sin(from), std::sin(from) + handle * std::cos(from),
      std::sin(to) - handle * std::cos(to), std::sin(to)};
  const std::array<double, 4> up{
      1.0 - std::cos(from), 1.0 - std::cos(from) + handle * std::sin(from),
      1.0 - std::cos(to) - handle * std::sin(to), 1.0 - std::cos(to)};
  return toUpright ? Cubic{level, up} : Cubic{up, level};
}

// Handles from the end of the one before it to its own.
struct Bit {
  double time, way;
  PhKeyEase ease;
};

double furthestOff(const Progress &progress, double from, double to,
                   const std::function<double(double)> &other) {
  double most = 0.0;
  for (int i = 1; i < 32; ++i) {
    const double part = i / 32.0;
    most = std::max(
        most, std::abs(progress(std::lerp(from, to, part)) - other(part)));
  }
  return most;
}

// `progress` is what it is held against, where the cubics are not the curve
// itself.
void take(std::vector<Bit> &bits, const Between &between,
          const Progress &progress, double from, double to, int halvings = 0) {
  const Cubic cubic = between(from, to);
  const auto &[x, y] = cubic;
  const double time = x[3] - x[0], way = y[3] - y[0];
  double span = 0.0;
  for (const double each : y)
    span = std::max(span, std::abs(each - y[0]));
  Bit bit{x[3], y[3], {}};
  // One that comes back to where it was has no way to be a part of.
  const bool comesBack = std::abs(way) <= 1e-3 * span;
  if (!comesBack && time > 0.0) {
    const auto handle = [&](size_t i) {
      return PhVector2f(static_cast<float>((x[i] - x[0]) / time),
                        static_cast<float>((y[i] - y[0]) / way));
    };
    bit.ease.leave = handle(1);
    bit.ease.arrive = handle(2);
  }
  const bool isLike =
      span < kTolerance / 2.0 ||
      (!comesBack &&
       (!progress || furthestOff(
                         progress, x[0], x[3],
                         [&](double part) {
                           return y[0] + way * PhTween::bezier(part,
                                                               bit.ease.leave,
                                                               bit.ease.arrive);
                         }) <= kTolerance));
  if (isLike || halvings >= kMostHalvings) {
    bits.push_back(bit);
    return;
  }
  // Not in the middle, for what is alike on both sides to come apart as well.
  const double middle = std::lerp(from, to, comesBack ? 0.4 : 0.5);
  take(bits, between, progress, from, middle, halvings + 1);
  take(bits, between, progress, middle, to, halvings + 1);
}

// ── Of the functions ─────────────────────────────────────────────────────────

// Where one bends at once.
std::span<const double> cornersOf(Easing easing) {
  static constexpr double kOut[] = {1.0 / 2.75, 2.0 / 2.75, 2.5 / 2.75};
  static constexpr double kIn[] = {1.0 - 2.5 / 2.75, 1.0 - 2.0 / 2.75,
                                   1.0 - 1.0 / 2.75};
  if (easing == Easing::EaseOutBounce)
    return kOut;
  if (easing == Easing::EaseInBounce)
    return kIn;
  return {};
}

// Those that ease in and out are one of each, half as large.
struct Halves {
  Easing in, out;
};
std::optional<Halves> halvesOf(Easing easing) {
  switch (easing) {
  case Easing::EaseInOutQuad:
    return Halves{Easing::EaseInQuad, Easing::EaseOutQuad};
  case Easing::EaseInOutCubic:
    return Halves{Easing::EaseInCubic, Easing::EaseOutCubic};
  case Easing::EaseInOutSine:
    return Halves{Easing::EaseInSine, Easing::EaseOutSine};
  case Easing::EaseInOutQuart:
    return Halves{Easing::EaseInQuart, Easing::EaseOutQuart};
  case Easing::EaseInOutQuint:
    return Halves{Easing::EaseInQuint, Easing::EaseOutQuint};
  case Easing::EaseInOutExpo:
    return Halves{Easing::EaseInExpo, Easing::EaseOutExpo};
  case Easing::EaseInOutCirc:
    return Halves{Easing::EaseInCirc, Easing::EaseOutCirc};
  case Easing::EaseInOutBack:
    return Halves{Easing::EaseInBack, Easing::EaseOutBack};
  case Easing::EaseInOutElastic:
    return Halves{Easing::EaseInElastic, Easing::EaseOutElastic};
  case Easing::EaseInOutBounce:
    return Halves{Easing::EaseInBounce, Easing::EaseOutBounce};
  default:
    return std::nullopt;
  }
}

std::vector<Bit> bitsOf(const PhKeyEase &handles, double until) {
  std::vector<Bit> bits;
  take(
      bits, [&](double a, double b) { return along(handles, a, b); }, {}, 0.0,
      placeAlong(handles, until));
  return bits;
}
std::vector<Bit> bitsOf(const Progress &progress, double until,
                        std::span<const double> bends = {}) {
  std::vector<Bit> bits;
  const auto between = [&](double a, double b) {
    return through(progress, a, b);
  };
  double from = 0.0;
  for (const double bend : bends)
    if (bend < until - kKeyEpsilon) {
      take(bits, between, progress, from, bend);
      from = bend;
    }
  take(bits, between, progress, from, until);
  return bits;
}
std::vector<Bit> bitsOf(Easing easing, double until) {
  if (const auto halves = halvesOf(easing)) {
    std::vector<Bit> bits = bitsOf(halves->in, std::min(until * 2.0, 1.0));
    for (Bit &bit : bits)
      bit = {bit.time / 2.0, bit.way / 2.0, bit.ease};
    if (until > 0.5 + kKeyEpsilon)
      for (const Bit &bit : bitsOf(halves->out, until * 2.0 - 1.0))
        bits.push_back({0.5 + bit.time / 2.0, 0.5 + bit.way / 2.0, bit.ease});
    return bits;
  }
  const Progress progress = [easing](double part) {
    return PhTween::ease(part, easing);
  };
  // A quarter of a circle is upright at one end, as no cubic of the time is.
  if (easing == Easing::EaseInCirc || easing == Easing::EaseOutCirc) {
    std::vector<Bit> bits;
    const bool isIn = easing == Easing::EaseInCirc;
    take(
        bits, [isIn](double a, double b) { return arc(isIn, a, b); }, progress,
        0.0, isIn ? std::asin(until) : std::acos(1.0 - until));
    return bits;
  }
  return bitsOf(progress, until, cornersOf(easing));
}

// ── Of the keys ──────────────────────────────────────────────────────────────

struct Way {
  const PhAnimationChannel &channel;
  const PhKeyframe &from, &to;

  double seconds() const { return to.time - from.time; }
  bool isWhole() const { return !from.numbers.isEmpty(); }
  double at(double part) const { return from.time + seconds() * part; }
  bool isLevel() const { return !isWhole() && from.value == to.value; }
  // Of an Auto one, which depends on the keys around it.
  Progress progress() const {
    return [this](double part) {
      // The key itself is where the next way begins.
      if (part >= 1.0 - 1e-9)
        return 1.0;
      if (isWhole())
        return channel.placeAt(at(part)).progress;
      return (channel.evaluate(at(part)) - from.value) /
             (to.value - from.value);
    };
  }
  // How fast it goes there, of a number.
  double slopeAt(double part) const {
    const Cubic cubic = through(
        [this](double each) {
          return each >= 1.0 - 1e-9 ? to.value : channel.evaluate(at(each));
        },
        0.0, part);
    return 3.0 * (cubic.y[3] - cubic.y[2]) / (seconds() * part);
  }
};

void lead(PhKeyframe &key, const PhKeyEase &ease) {
  const PhKeyEase linear = PhKeyEase::like(Easing::Linear);
  key.ease = ease;
  key.interp = (ease.leave - linear.leave).norm() < 1e-5f &&
                       (ease.arrive - linear.arrive).norm() < 1e-5f
                   ? PhKeyInterp::Linear
                   : PhKeyInterp::Handles;
  if (key.interp == PhKeyInterp::Linear)
    key.ease = {};
}

} // namespace

Cut before(const PhAnimationChannel &channel, double time,
           const std::function<PhKeyframe(double)> &keyAt) {
  const std::vector<PhKeyframe> &all = channel.keys();
  const auto next = std::ranges::find_if(all, [&](const PhKeyframe &key) {
    return key.time > time - kKeyEpsilon;
  });
  Cut cut{{all.begin(), next}};
  if (cut.keys.empty())
    return cut;
  const size_t last = cut.keys.size() - 1;

  std::vector<PhKeyframe> between;
  if (next == all.end()) {
    // What it came to it stays at, and is not worked out on a way to itself.
    PhKeyframe &key = cut.keys.back();
    if (key.interp != PhKeyInterp::Eased && key.interp != PhKeyInterp::Handles)
      key.interp = PhKeyInterp::Constant;
  } else {
    const Way way{channel, all[last], *next};
    const bool isAll = next->time <= time + kKeyEpsilon;
    const double until = isAll ? 1.0 : (time - way.from.time) / way.seconds();
    std::vector<Bit> bits;
    switch (way.from.interp) {
    case PhKeyInterp::Constant:
    case PhKeyInterp::Linear:
      break;
    case PhKeyInterp::Bezier:
      if (!way.isWhole())
        cut.inTangent = isAll ? next->inTangent : way.slopeAt(until);
      break;
    case PhKeyInterp::Auto:
      if (!way.isLevel())
        bits = bitsOf(way.progress(), until);
      break;
    case PhKeyInterp::Eased:
      if (!isAll)
        bits = bitsOf(way.from.ease.easing, until);
      break;
    case PhKeyInterp::Handles:
      if (!isAll)
        bits = bitsOf(way.from.ease, until);
      break;
    }
    for (size_t i = 0; i < bits.size(); ++i) {
      if (i > 0)
        between.push_back(keyAt(way.at(bits[i - 1].time)));
      lead(i > 0 ? between.back() : cut.keys[last], bits[i].ease);
    }
  }

  // An Auto one before that came to its key as it was to go on from there.
  if (last > 0 && all[last - 1].interp == PhKeyInterp::Auto) {
    const Way way{channel, all[last - 1], all[last]};
    if (!way.isLevel())
      lead(cut.keys[last - 1], bitsOf(way.progress(), 1.0).front().ease);
  }
  cut.keys.insert(cut.keys.end(), between.begin(), between.end());
  return cut;
}

namespace {

void addAlong(std::vector<std::vector<PhKeyframe>> &keys,
              std::span<const Curve> curves, double from, double to,
              double tolerance, int halvings = 0) {
  std::vector<PhKeyframe> made;
  bool isLike = true, comesBack = false;
  for (const Curve &curve : curves) {
    const Cubic cubic = through(curve, from, to);
    const auto &y = cubic.y;
    const double way = y[3] - y[0];
    double span = 0.0;
    for (const double each : y)
      span = std::max(span, std::abs(each - y[0]));
    PhKeyframe &key = made.emplace_back(from, y[0], PhKeyInterp::Handles);
    const bool isBack = std::abs(way) <= 1e-3 * span;
    if (!isBack) {
      key.ease.leave = {1.0f / 3.0f, static_cast<float>((y[1] - y[0]) / way)};
      key.ease.arrive = {2.0f / 3.0f, static_cast<float>((y[2] - y[0]) / way)};
    }
    comesBack = comesBack || (isBack && span > tolerance);
    isLike = isLike && furthestOff(curve, from, to, [&](double part) {
                         return y[0] + way * key.progress(part);
                       }) <= tolerance;
  }
  if (!isLike && halvings < kMostHalvings) {
    const double middle = std::lerp(from, to, comesBack ? 0.4 : 0.5);
    addAlong(keys, curves, from, middle, tolerance, halvings + 1);
    addAlong(keys, curves, middle, to, tolerance, halvings + 1);
    return;
  }
  for (size_t c = 0; c < curves.size(); ++c)
    keys[c].push_back(made[c]);
}

} // namespace

std::vector<std::vector<PhKeyframe>> along(std::span<const Curve> curves,
                                           std::span<const double> times,
                                           double tolerance) {
  std::vector<std::vector<PhKeyframe>> keys(curves.size());
  for (size_t i = 1; i < times.size(); ++i)
    if (times[i] > times[i - 1] + kKeyEpsilon)
      addAlong(keys, curves, times[i - 1], times[i], tolerance);
  return keys;
}

std::vector<double> bendsOf(Easing easing) {
  if (easing == Easing::EaseInOutBounce) {
    std::vector<double> bends;
    for (const double bend : cornersOf(Easing::EaseInBounce))
      bends.push_back(bend / 2.0);
    for (const double bend : cornersOf(Easing::EaseOutBounce))
      bends.push_back(0.5 + bend / 2.0);
    return bends;
  }
  const auto corners = cornersOf(easing);
  return {corners.begin(), corners.end()};
}

void sayHow(PhAnimationChannel &channel) {
  const PhAnimationChannel was = channel;
  std::vector<PhKeyframe> keys;
  for (size_t i = 0; i < was.keyCount(); ++i) {
    PhKeyframe key = was.keys()[i];
    if (i + 1 < was.keyCount() && key.interp == PhKeyInterp::Linear) {
      key.interp = PhKeyInterp::Eased;
      key.ease = {};
      key.ease.easing = PhTweenEasing::Linear;
    } else if (i + 1 < was.keyCount() && (key.interp == PhKeyInterp::Auto ||
                                          key.interp == PhKeyInterp::Bezier)) {
      const PhKeyframe &next = was.keys()[i + 1];
      const Curve curves[] = {[&](double time) {
        return time < next.time - kKeyEpsilon ? was.evaluate(time) : next.value;
      }};
      const double times[] = {key.time, next.time};
      const auto between = along(curves, times, 5e-4);
      keys.insert(keys.end(), between[0].begin(), between[0].end());
      continue;
    }
    keys.push_back(key);
  }
  channel.setKeys(std::move(keys));
}

} // namespace PhKeyCuts
